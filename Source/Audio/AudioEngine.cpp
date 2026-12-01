#include "AudioEngine.h"
#include "OutputSafety.h"
#include "ChannelSelect.h"
#include "SampleSanitize.h"

static_assert (AudioEngine::NUM_TRACKS == groups::MAX_TRACKS, "groups assume 4 tracks");

#include <cmath>

namespace
{
    constexpr int   latencyMeasurePulseSamples = 8;
    constexpr float latencyMeasurePulseLevel = 0.75f;
    constexpr float latencyMeasureDetectThreshold = 0.25f;
    constexpr double latencyMeasureTimeoutSeconds = 3.0;

    bool hasWritableOutput (float* const* outputChannelData, int numOutputChannels) noexcept
    {
        if (outputChannelData == nullptr)
            return false;

        for (int ch = 0; ch < numOutputChannels; ++ch)
            if (outputChannelData[ch] != nullptr)
                return true;

        return false;
    }

    void storeLatencyMeasureStatus (AudioState& audioState, LatencyMeasureStatus status) noexcept
    {
        audioState.latencyMeasureStatus.store (static_cast<int> (status),
                                               std::memory_order_relaxed);
    }

    // True if the device name looks like Apple built-in audio (speakers/mic)
    // rather than a dedicated interface. Name-based: CoreAudio has no portable
    // "is built-in" flag. Covers Apple Silicon names ("MacBook Pro Speakers").
    // The high-latency warning (LatencyDisplay) backstops unrecognised names.
    bool isLikelyBuiltInDevice (const juce::String& name)
    {
        if (name.isEmpty())
            return false;

        static const char* const markers[] = {
            "built-in", "built in",
            "macbook", "imac", "mac mini", "mac studio", "mac pro",
            "studio display"
        };

        for (auto* marker : markers)
            if (name.containsIgnoreCase (marker))
                return true;

        return false;
    }

    // Round-trip latency in milliseconds: input latency + one buffer + output
    // latency, converted via the device's sample rate. Caller is responsible
    // for guarding against sampleRate <= 0 if that's a real possibility at
    // the call site (changeListenerCallback does; audioDeviceAboutToStart
    // trusts the device to report a valid rate, matching prior behavior).
    double computeRoundTripLatencyMs (int inputLatencySamples, int bufferSize,
                                      int outputLatencySamples, double sampleRate) noexcept
    {
        return ((inputLatencySamples + bufferSize + outputLatencySamples) / sampleRate) * 1000.0;
    }
}

//==============================================================================
AudioEngine::AudioEngine()
{
    // Configure application properties for device state persistence.
    // Settings file: ~/Library/Application Support/MiggyLoops/MiggyLoops.settings
    juce::PropertiesFile::Options options;
    options.applicationName  = "MiggyLoops";
    options.folderName       = "MiggyLoops";
    options.filenameSuffix   = ".settings";
    options.osxLibrarySubFolder = "Application Support";
    options.millisecondsBeforeSaving = 500; // GainKnob values persist via setValue()
    appProperties.setStorageParameters (options);
    // Decided BEFORE anything can write a key (gain knobs setValue() during startup): did a settings file exist already?
    if (auto* s = appProperties.getUserSettings())
        existingInstall = s->getFile().existsAsFile();

    // Create 4 LoopEngine instances, each bound to its own TrackState
    for (int t = 0; t < NUM_TRACKS; ++t)
        loopEngines[t] = std::make_unique<LoopEngine> (trackStates[t]);

    inputPluginChain = std::make_unique<InputPluginChain>();
}

AudioEngine::~AudioEngine()
{
    // Ensure shutdown is called before destruction.
    // If the owner forgot, do a best-effort cleanup to avoid dangling callbacks.
    deviceManager.removeAudioCallback (this);
    deviceManager.removeChangeListener (this);
}

//==============================================================================
bool AudioEngine::hasAnyTrackContent() const
{
    for (const auto& state : trackStates)
    {
        const auto loopState = state.loopState.load (std::memory_order_acquire);

        if (loopState != static_cast<int> (LoopState::Empty))
            return true;

        if (state.loopLength.load (std::memory_order_relaxed) > 0
            || state.recordPos.load (std::memory_order_relaxed) > 0)
            return true;
    }

    return false;
}

void AudioEngine::flagSampleRateChangeIfNeeded (double newSampleRate)
{
    const auto previousSampleRate = lastPreparedSampleRate.load (std::memory_order_relaxed);

    if (previousSampleRate <= 0.0)
        return;

    if (std::abs (newSampleRate - previousSampleRate) < 0.5)
        return;

    if (hasAnyTrackContent())
        audioState.sampleRateChanged.store (true, std::memory_order_relaxed);
}

//==============================================================================
void AudioEngine::initialise()
{
    // Attempt to restore previously saved device state
    std::unique_ptr<juce::XmlElement> savedXml;

    if (auto* settings = appProperties.getUserSettings())
    {
        savedXml = settings->getXmlValue ("audioDeviceState");
    }

    // initialise(numInputChannels, numOutputChannels, savedState, selectDefaultDeviceOnFailure)
    // 1 input channel (guitar mono), 2 output channels (stereo monitoring)
    // APP-H2: the saved XML carries the user's input/output channel picks (absent in older settings = first input, outs 1/2).
    // A failure is non-fatal (continue with no device) but is kept so the UI can tell the user (takeDeviceError).
    juce::String initError = deviceManager.initialise (1, 2, savedXml.get(), true);

    if (initError.isNotEmpty())
        deviceError = initError;

    sanitiseChannelSetup();

    // Determine initial connection state
    auto* currentDevice = deviceManager.getCurrentAudioDevice();

    if (currentDevice == nullptr)
    {
        audioState.deviceConnected.store (false, std::memory_order_relaxed);
    }
    else
    {
        updateDeviceConnectedFlag();
    }

    preferredWasAvailable = isPreferredDeviceAvailable();

    // Register as the audio I/O callback
    deviceManager.addAudioCallback (this);

    // Register to be notified of device list and selection changes
    deviceManager.addChangeListener (this);
}

//==============================================================================
void AudioEngine::shutdown()
{
    deviceManager.removeAudioCallback (this);
    deviceManager.removeChangeListener (this);

    saveDeviceState();
}

//==============================================================================
// Real-time thread -- ZERO allocations, ZERO locks, ZERO system calls
void AudioEngine::audioDeviceIOCallbackWithContext (
    const float* const* inputChannelData,
    int                 numInputChannels,
    float* const*       outputChannelData,
    int                 numOutputChannels,
    int                 numSamples,
    const juce::AudioIODeviceCallbackContext& /*context*/)
{
    // Disable denormal floating-point numbers to prevent CPU spikes.
    // This MUST be the first line.
    juce::ScopedNoDenormals noDenormals;

    // Get input pointer (mono input channel 0)
    const float* input = (numInputChannels > 0) ? inputChannelData[0] : nullptr;

    // AUD-H1: scratch/tone-chain/drum buffers are sized for the PREPARED block. A device can deliver a bigger block
    // (buffer size raised by another app) before JUCE restarts us: process it in prepared-size chunks, so nothing
    // below ever writes past those buffers. No allocation: chunk pointers live in a small fixed array.
    const int maxChunk = scratchOutput.getNumSamples();
    if (numSamples <= maxChunk)
    {
        processChunk (input, outputChannelData, numOutputChannels, numSamples);
        return;
    }

    constexpr int kMaxChunkCh = 32;
    for (int ch = 0; ch < numOutputChannels; ++ch)           // not prepared at all (maxChunk == 0), or channels we can't chunk
        if (outputChannelData[ch] != nullptr && (maxChunk <= 0 || ch >= kMaxChunkCh))
            juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);
    if (maxChunk <= 0)
        return;

    float* chunkOut[kMaxChunkCh] = {};
    const int chunkCh = std::min (numOutputChannels, kMaxChunkCh);
    for (int done = 0; done < numSamples; done += maxChunk)
    {
        const int n = std::min (maxChunk, numSamples - done);
        for (int ch = 0; ch < chunkCh; ++ch)
            chunkOut[ch] = outputChannelData[ch] != nullptr ? outputChannelData[ch] + done : nullptr;
        processChunk (input != nullptr ? input + done : nullptr, chunkOut, chunkCh, n);
    }
}

//==============================================================================
void AudioEngine::processChunk (const float* input, float* const* outputChannelData, int numOutputChannels, int numSamples)
{
    // Read gain values (written by UI thread) -- relaxed: no ordering needed
    const float inputGainValue   = audioState.inputGain.load   (std::memory_order_relaxed);
    const float monitorGainValue = audioState.monitorGain.load (std::memory_order_relaxed);

    // Tone Chain (see .planning/TONE-CHAIN-ARCHITECTURE.md): when enabled, every loop
    // track records/monitors the chain's wet output instead of the raw guitar signal.
    // Off by default -- disabled path below is byte-for-byte the pre-existing behavior.
    const float* loopInput = input;

    // numSamples > prepared size (device misbehaving) falls back to the raw input.
    // PLG-M1: bypass is a short crossfade raw <-> chain (the chain keeps running while the fade is audible), so
    // toggling it mid-play neither clicks nor chops a tail; fully bypassed = the raw input untouched.
    const bool wantChain = toneChainEnabled.load (std::memory_order_acquire);

    // B5: the chain's reported latency delays everything recorded through it. It joins the loop compensation only
    // while the chain is in the signal path (bypassed = raw input, no extra delay), and the dry leg of the bypass
    // crossfade is delayed by the same amount so the two legs do not comb against each other.
    const bool chainBlockFits = numSamples <= toneChainMono.getNumSamples()
                                && numSamples <= toneChainOutput.getNumSamples();
    const int64_t chainLatency = (wantChain && chainBlockFits)
        ? (int64_t) audioState.toneChainLatencySamples.load (std::memory_order_relaxed) : 0;
    if (chainBlockFits)
        toneChainDryDelay.push (input, numSamples);

    const bool runChain = toneChainFade.needsChain (wantChain);
    if (chainBlockFits && (runChain || toneChainFade.isAligning()))
    {
        auto* mono = toneChainMono.getWritePointer (0);
        if (runChain)
        {
            if (! toneChainRanLastBlock)
            {
                // A freshly reset plugin outputs nothing real for its latency: run it that long BEFORE the fade-in starts
                // (the dry path stays raw meanwhile), or the first real samples would step in at a fraction of full level.
                // (A device restart with the chain on starts fully wet: no priming.)
                toneChainPrime = toneChainFade.getMix() > 0.0f ? 0
                    : std::min (audioState.toneChainLatencySamples.load (std::memory_order_relaxed), 24000);
            }
            inputPluginChain->processBlock (input, toneChainOutputPtrs, numSamples);
            juce::FloatVectorOperations::copy (mono, toneChainOutputPtrs[0], numSamples);
            juce::FloatVectorOperations::add  (mono, toneChainOutputPtrs[1], numSamples);
            juce::FloatVectorOperations::multiply (mono, 0.5f, numSamples);
            flushNonFinite (mono, numSamples);   // AUD-L7: a misbehaving hosted plugin must not write NaN/Inf into a loop
        }
        auto* dry = toneChainDry.getWritePointer (0);
        toneChainDryDelay.read (dry, numSamples, audioState.toneChainLatencySamples.load (std::memory_order_relaxed));
        // The dry leg is the latency-delayed raw input while the chain is (fading) in, and fades back to raw after the
        // chain has faded out (second ramp): no waveform step at either end of a bypass toggle.
        toneChainFade.applyAligned (input, dry, runChain ? mono : nullptr, mono, numSamples, wantChain && toneChainPrime <= 0);
        toneChainPrime = std::max (0, toneChainPrime - numSamples);

        loopInput = mono;
    }
    toneChainRanLastBlock = runChain && chainBlockFits;
    toneChainIdle.store (! toneChainRanLastBlock, std::memory_order_release);

    // Clear all output channels -- engines add to output (do not overwrite)
    for (int ch = 0; ch < numOutputChannels; ++ch)
    {
        if (outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);
    }

    // Solo detection pass: if any track is soloed, only soloed tracks contribute audio
    bool anySoloed = false;
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        if (trackStates[t].soloed.load (std::memory_order_relaxed))
        {
            anySoloed = true;
            break;
        }
    }

    // RC sync master timeline: resync the clock to the master track's playhead when the master
    // length changes, park it at 0 while nothing is playing, and hand a snapshot to each track.
    const int64_t masterLen = masterLength.load (std::memory_order_acquire);
    if (masterLen != rtMasterLength)
    {
        rtMasterLength = masterLen;
        const int mt = juce::jlimit (0, NUM_TRACKS - 1, masterTrack.load (std::memory_order_relaxed));
        // AUD-L5: take the clock from the master track only while it is actually running; a Stopped master's
        // playbackPos is stale, and another track may be keeping the timeline alive: keep the running clock then.
        const auto mst = static_cast<LoopState> (trackStates[mt].loopState.load (std::memory_order_acquire));
        const bool masterRunning = mst == LoopState::Playing || mst == LoopState::Overdubbing || mst == LoopState::Recording;
        if (masterLen <= 0)
            rtClock = 0;
        else if (masterRunning)
            rtClock = trackStates[mt].playbackPos.load (std::memory_order_relaxed);
        rtClockResync = masterLen > 0 && masterRunning;   // re-read the playhead AFTER this block (see below)
    }

    const auto timelineRunning = [this]
    {
        for (int t = 0; t < NUM_TRACKS; ++t)
        {
            const auto st = static_cast<LoopState> (trackStates[t].loopState.load (std::memory_order_acquire));
            if (st == LoopState::Playing || st == LoopState::Overdubbing || st == LoopState::Recording)
                return true;
            // An instant record start (exclusive-group record press) is Armed for up to one latency compensation: the
            // clock must not park (and lose the phase origin) while the old group fades out in the meantime.
            if (st == LoopState::Armed && trackStates[t].armMode.load (std::memory_order_relaxed) >= 1
                && ! trackStates[t].holdArm.load (std::memory_order_relaxed))
                return true;
        }
        return false;
    };

    // Instant record start that may re-anchor the grid (nothing else plays): the master clock restarts at 0 at this
    // block, which is the recording's phase origin. Drums follow the master clock, so they veto it (their phase must not jump).
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        auto& ts = trackStates[t];
        if (static_cast<LoopState> (ts.loopState.load (std::memory_order_acquire)) != LoopState::Armed
            || ts.holdArm.load (std::memory_order_relaxed) || ts.armMode.load (std::memory_order_relaxed) < 1)
            continue;
        const int serial = ts.armSerial.load (std::memory_order_acquire);
        if (serial == rtInstantSeen[t])
            continue;
        rtInstantSeen[t] = serial;
        if (ts.armMode.load (std::memory_order_relaxed) >= 2 && masterLen > 0 && ! drumEngine.isRunning())
            rtClock = 0;
    }

    // Count-in (M8): a request arrives AFTER the track is armed-and-held. Starting it here and
    // releasing the hold in the same block means the engine's click countdown and the track's start
    // sample (MasterTimeline::forcedStartIn) count from the same sample.
    {
        const int ciSerial = tempoControl.countInSerial.load (std::memory_order_acquire);
        if (ciSerial != rtSeenCountInSerial)
        {
            rtSeenCountInSerial = ciSerial;
            const int bars = tempoControl.countInBars.load (std::memory_order_relaxed);
            const int tr = juce::jlimit (0, NUM_TRACKS - 1, tempoControl.countInTrack.load (std::memory_order_relaxed));
            const auto shape = tempoControl.loadShape();
            if (bars > 0 && shape.valid())
            {
                rtCountInActive = true;
                rtCountInRemaining = shape.barSamples() * bars;
                rtCountInComp = rcsync::compensationSamples (audioState.measuredLatencySamples.load (std::memory_order_relaxed),
                                                             audioState.roundTripLatencyMs.load (std::memory_order_relaxed),
                                                             audioState.currentSampleRate.load (std::memory_order_relaxed),
                                                             chainLatency);
                if (drumEngine.isRunning())
                {
                    // Drums already playing: they ARE the count-in. Start the loop on their next downbeat
                    // (not earlier than the latency compensation / 50 ms away).
                    const double srNow = audioState.currentSampleRate.load (std::memory_order_relaxed);
                    int64_t toNext = drumEngine.samplesToNextBar();
                    const int64_t lead = std::max<int64_t> (rtCountInComp, (int64_t) (0.05 * srNow));
                    if (toNext < lead)
                        toNext += shape.barSamples();
                    rtCountInRemaining = toNext;
                }
                rtCountInTrack = tr;
                trackStates[tr].holdArm.store (false, std::memory_order_release);
            }
            else
            {
                rtCountInActive = false;   // cancelled (the message thread already cancelled the arm)
                if (bars > 0)              // no grid: nothing to count, release the track to start now
                    trackStates[tr].holdArm.store (false, std::memory_order_release);
            }
        }
    }

    // Any cancel path (second press, STOP, clear, section switch) leaves the track neither Armed nor
    // Recording: drop the count-in so the clicks stop with it.
    // Once the track is Recording (seen at the top of a block) the first-loop clock takes over.
    if (rtCountInActive)
    {
        const auto st = static_cast<LoopState> (trackStates[rtCountInTrack].loopState.load (std::memory_order_acquire));
        if (st == LoopState::Recording)
        {
            rtFirstLoopComp = rtCountInComp;
            rtCountInActive = false;
        }
        else if (st != LoopState::Armed)
        {
            rtCountInActive = false;
            drumEngine.cancelWaiting();   // cancelled count-in: a drum start waiting for this loop must not linger
        }
    }

    const double sampleRateNow = audioState.currentSampleRate.load (std::memory_order_relaxed);
    const int64_t fullCompensation = rcsync::compensationSamples (audioState.measuredLatencySamples.load (std::memory_order_relaxed),
                                                                  audioState.roundTripLatencyMs.load (std::memory_order_relaxed),
                                                                  sampleRateNow, chainLatency);
    const int64_t compensation = masterLen > 0 ? fullCompensation : 0;

    const auto makeTimeline = [&] (int64_t clockOffset)
    {
        MasterTimeline tl;
        tl.masterLength = masterLen;
        tl.running = masterLen > 0 && timelineRunning();
        if (! tl.running)
            rtClock = 0;
        tl.clock = rtClock + (tl.running ? clockOffset : 0);
        tl.compensationSamples = rtCountInActive ? rtCountInComp : compensation;
        tl.overdubShift = fullCompensation;   // AUD-M3
        tl.forcedStartIn = rtCountInActive && rtCountInRemaining >= clockOffset ? rtCountInRemaining - clockOffset : -1;
        return tl;
    };

    // Track groups (M12): queued changes, repeat counting, auto-advance and "let it finish" stops are planned
    // per block (pure logic in Groups.h) and executed sample-accurately: the block is processed in parts
    // around the planned events.
    groups::BlockPlan groupPlan;
    {
        groups::BlockCtx gctx;
        gctx.numSamples = numSamples;
        gctx.tl = makeTimeline (0);
        gctx.grace = rcsync::graceSamples (sampleRateNow);
        gctx.sampleRate = sampleRateNow;
        const auto shape = tempoControl.loadShape();
        gctx.barSamples = shape.barSamples();
        gctx.beatSamples = shape.valid() ? shape.periodSamples / shape.beatsPerPeriod : 0;
        for (int t = 0; t < NUM_TRACKS; ++t)
        {
            auto& v = gctx.tracks[(size_t) t];
            v.state = static_cast<LoopState> (trackStates[t].loopState.load (std::memory_order_acquire));
            v.length = trackStates[t].loopLength.load (std::memory_order_relaxed);
            v.pos = trackStates[t].playbackPos.load (std::memory_order_relaxed);
        }
        groupPlan = groupRuntime.plan (groupControl, gctx);
    }
    int64_t groupOffsets[groups::MAX_EVENTS];
    for (int i = 0; i < groupPlan.count; ++i)
        groupOffsets[i] = groupPlan.ev[(size_t) i].offset;

    constexpr int kMaxCh = groups::MAX_SPLIT_CHANNELS;

    // Mixes samples [offset, offset + count) of the block through all tracks.
    // Monitoring is heard exactly once (not 4x): the first contributing track
    // gets the real monitorGain; all others get 0.0f.
    const auto runTracks = [&] (int offset, int count, const MasterTimeline& timeline)
    {
        float* offOut[kMaxCh] = {};
        // Unsplit block: use the device's own channel array (any channel count). A split part
        // (offset > 0) needs offset pointers; runBlockWithEvents only splits when <= kMaxCh channels.
        const int nCh = offset == 0 ? numOutputChannels : std::min (numOutputChannels, kMaxCh);
        for (int ch = 0; ch < std::min (nCh, kMaxCh); ++ch)
            offOut[ch] = outputChannelData[ch] != nullptr ? outputChannelData[ch] + offset : nullptr;
        float* const* mainOut = offset == 0 ? outputChannelData : offOut;
        const float* offInput = loopInput != nullptr ? loopInput + offset : nullptr;

        bool monitorDone = false;

        for (int t = 0; t < NUM_TRACKS; ++t)
        {
            const bool muted  = trackStates[t].muted.load  (std::memory_order_relaxed);
            const bool soloed = trackStates[t].soloed.load (std::memory_order_relaxed);
            const float vol   = trackStates[t].volume.load (std::memory_order_relaxed);

            // Solo overrides mute (Boss RC behavior): if soloed, always contribute.
            // If no track is soloed: contribute unless muted.
            const bool contributes = soloed || (!muted && !anySoloed);

            // AUD-L1: every track writes straight to the main output; mute/solo is a gain target of 0 that the
            // track ramps to across the block (with the volume), instead of a hard switch to a scratch buffer.
            const float trackGain = contributes ? vol : 0.0f;

            // First contributing track gets real monitoring; all others get 0
            const float thisMonitorGain = (contributes && !monitorDone) ? monitorGainValue : 0.0f;
            if (contributes && !monitorDone)
                monitorDone = true;

            loopEngines[t]->processBlock (offInput, mainOut, nCh,
                                          count, inputGainValue, trackGain, thisMonitorGain, timeline);
        }

        // If NO track contributed (all muted, no solo), add input monitoring manually
        // so the player always hears themselves.
        if (offInput != nullptr && !monitorDone)
        {
            for (int ch = 0; ch < nCh; ++ch)
            {
                if (mainOut[ch] != nullptr)
                    juce::FloatVectorOperations::addWithMultiply (
                        mainOut[ch], offInput, monitorGainValue, count);   // AUD-M6: same level as the contributing path (no input trim)
            }
        }
    };

    const auto fullTimeline = [&] (int offset) { return makeTimeline (offset); };
    groups::runBlockWithEvents (
        numSamples, numOutputChannels, groupOffsets, groupPlan.count,
        [&] (int offset, int count) { runTracks (offset, count, fullTimeline (offset)); },
        [&] (int i)
        {
            const auto& ev = groupPlan.ev[(size_t) i];
            const auto tl = makeTimeline (ev.offset);
            executeGroupEvent (ev, tl.clock, tl.isActive() && tl.running);
        });

    // Advance the master clock by this block (evaluated after the tracks ran, so a
    // recording that just started from an idle timeline counts).
    const bool timelineRan = masterLen > 0 && timelineRunning();
    int64_t clockAtStart = rtClock;
    if (timelineRan)
    {
        if (rtClockResync)
        {
            // The master length was published since the last block. A first loop on a tempo grid
            // starts playing at recordedSamples % length (LoopEngine::alignToRecorded), a position the
            // track only publishes once it has run: take the clock from the playhead after this block.
            const int mt = juce::jlimit (0, NUM_TRACKS - 1, masterTrack.load (std::memory_order_relaxed));
            rtClock = trackStates[mt].playbackPos.load (std::memory_order_relaxed);
            clockAtStart = rtClock - numSamples;
        }
        else
        {
            rtClock += numSamples;
        }
    }
    else
    {
        rtClock = 0;
    }
    rtClockResync = false;
    masterSamplesToBoundary.store (masterLen > 0 && rtClock > 0 ? rcsync::samplesToNextBoundary (rtClock, masterLen) : -1,
                                   std::memory_order_relaxed);

    // Metronome / count-in clicks go to the OUTPUT only, after every track has consumed the input.
    renderClick (outputChannelData, numOutputChannels, numSamples, masterLen, timelineRan, clockAtStart);

    // Drums (M14): added to the OUTPUT after every track consumed the input -- never recorded.
    drumEngine.render (outputChannelData, std::min (numOutputChannels, 2), numSamples);

    // AUD-L8: everything is summed now (tracks + overdubs + click + drums): soft-limit before the device, below the
    // knee untouched. After this, only the latency-measurement pulse (own level) is added.
    outputsafety::apply (outputChannelData, numOutputChannels, numSamples);

    handleLatencyMeasurement (input, outputChannelData, numOutputChannels, numSamples);

    // Peak metering: compute peak from input and store for UI
    // (done once here, not per-track)
    if (input != nullptr)
    {
        float peak = 0.0f;
        for (int i = 0; i < numSamples; ++i)
            peak = std::max (peak, std::abs (input[i]));

        audioState.inputPeakLevel.store (peak, std::memory_order_relaxed);
    }
    else
    {
        audioState.inputPeakLevel.store (0.0f, std::memory_order_relaxed);
    }
}

//==============================================================================
// Audio thread. Adds the metronome / count-in click to the main output pair (never the input, so it
// can never be recorded) and publishes the lattice position for the bar:beat display.
//
// Where the beat lattice position of sample 0 comes from (first match wins):
//   1. count-in running           -> minus the samples left until the recording starts (negative)
//   2. master loop playing        -> the master clock (loops and click share one timeline)
//   3. first loop recording       -> samples that loop has recorded so far (recordPos), so beat 1 is
//                                    exactly recorded sample 0 whether or not there was a count-in
//   4. otherwise                  -> a free-running clock, only while the metronome is on
void AudioEngine::renderClick (float* const* out, int numOutputChannels, int numSamples,
                               int64_t masterLen, bool timelineRan, int64_t clockAtStart) noexcept
{
    const int idleSerial = tempoControl.idleResetSerial.load (std::memory_order_relaxed);
    if (idleSerial != rtSeenIdleSerial)
    {
        rtSeenIdleSerial = idleSerial;
        rtIdleClock = 0;
    }

    const auto shape = tempoControl.loadShape();
    const bool metroOn = tempoControl.metronomeOn.load (std::memory_order_relaxed);
    const bool countIn = rtCountInActive;

    bool havePos = false, emit = false, usedIdle = false, drumsPrepared = false;
    int64_t base = 0;

    if (shape.valid())
    {
        if (countIn)
        {
            base = -rtCountInRemaining;
            havePos = emit = true;                      // count-in clicks play even with the metronome off
        }
        else if (masterLen > 0 && timelineRan)
        {
            base = clockAtStart;
            havePos = true;
            emit = metroOn;
        }
        else if (masterLen == 0)
        {
            bool anyPlaying = false;
            for (int t = 0; t < NUM_TRACKS; ++t)
            {
                const auto st = static_cast<LoopState> (trackStates[t].loopState.load (std::memory_order_acquire));
                if (st == LoopState::Recording && ! havePos)
                {
                    base = trackStates[t].recordPos.load (std::memory_order_acquire) - numSamples + rtFirstLoopComp;
                    havePos = true;
                    emit = metroOn;
                }
                anyPlaying = anyPlaying || st == LoopState::Playing || st == LoopState::Overdubbing;
            }
            if (! havePos)
            {
                rtFirstLoopComp = 0;
                // A first loop just closed but its master length is not published yet: stay silent for
                // that block instead of restarting the idle click on beat 1.
                if (anyPlaying)
                    return renderClickTail (out, numOutputChannels, numSamples);
            }
        }

        // Drums (M14): they follow the loop lattice when there is one (count-in / master / first loop) and
        // otherwise run on their own clock, which then also drives the click and the bar:beat display.
        drumsPrepared = true;
        {
            drums::BlockInfo bi;
            bi.barSamples = shape.barSamples();
            bi.beatsPerBar = shape.beatsPerBar;
            bi.latticeValid = havePos;
            bi.latticeBase = base;
            bi.silent = latencyMeasureActive || audioState.latencyMeasureRequested.load (std::memory_order_relaxed);
            drumEngine.prepareBlock (bi, numSamples);
            if (countIn && drumEngine.isRunning())
                emit = false;   // the drums are the count-in
        }

        if (! havePos)
        {
            const int64_t dp = drumEngine.positionNow();
            if (dp != INT64_MIN)
            {
                base = dp;
                havePos = true;
                emit = metroOn;
            }
            else if (metroOn)
            {
                base = rtIdleClock;
                rtIdleClock += numSamples;
                usedIdle = havePos = emit = true;
            }
        }
    }
    if (! drumsPrepared)
    {
        drums::BlockInfo bi;   // no grid: the drums can't run, but commands/kits must still be serviced
        bi.silent = latencyMeasureActive || audioState.latencyMeasureRequested.load (std::memory_order_relaxed);
        drumEngine.prepareBlock (bi, numSamples);
    }
    if (! usedIdle)
        rtIdleClock = 0;

    if (countIn)
    {
        rtCountInRemaining -= numSamples;
        if (rtCountInRemaining < -(int64_t) audioState.currentSampleRate.load (std::memory_order_relaxed))
            rtCountInActive = false;   // safety: the track never started
    }

    // A loopback latency measurement listens for its own pulse: keep the click out of it.
    if (latencyMeasureActive || audioState.latencyMeasureRequested.load (std::memory_order_relaxed))
    {
        metronome.reset();
        emit = false;
    }

    const int nCh = std::min (numOutputChannels, 2);
    metronome.render (out, nCh, numSamples, emit, base, shape,
                      Metronome::levelToGain (tempoControl.clickLevel.load (std::memory_order_relaxed)));
    tempoControl.displayPos.store (havePos ? base + numSamples : TempoControl::kNoPos,
                                   std::memory_order_relaxed);
}

// Gap block (first loop closed, master not published yet): let a ringing click finish, add nothing new.
void AudioEngine::renderClickTail (float* const* out, int numOutputChannels, int numSamples) noexcept
{
    rtIdleClock = 0;
    {
        drums::BlockInfo bi;   // gap block: keep the drums running on their own clock
        bi.silent = false;
        const auto shape = tempoControl.loadShape();
        bi.barSamples = shape.barSamples();
        bi.beatsPerBar = shape.beatsPerBar;
        drumEngine.prepareBlock (bi, numSamples);
    }
    metronome.render (out, std::min (numOutputChannels, 2), numSamples, false, 0, tempo::GridShape {},
                      Metronome::levelToGain (tempoControl.clickLevel.load (std::memory_order_relaxed)));
    tempoControl.displayPos.store (TempoControl::kNoPos, std::memory_order_relaxed);
}

//==============================================================================
// Audio thread. Applies one planned group event at (or right before) the sample where it is due.
void AudioEngine::executeGroupEvent (const groups::Event& e, int64_t clockAt, bool timelineActive) noexcept
{
    if (e.kind == groups::Event::Kind::TrackStop)
    {
        loopEngines[e.track]->sectionStopNow();     // at its own loop end: the seam fade already silenced the tail
        return;
    }

    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        const auto& cmd = e.cmd[(size_t) t];
        switch (cmd.action)
        {
            case groups::TrackAction::FadeOut:     loopEngines[t]->sectionFadeOutAndStop (cmd.fade); break;
            case groups::TrackAction::LetFinish:   loopEngines[t]->sectionEndOverdub(); break;
            case groups::TrackAction::StartTop:    loopEngines[t]->sectionStartFromTop (cmd.fade, clockAt, timelineActive); break;
            case groups::TrackAction::StartRejoin:
            case groups::TrackAction::Resume:      loopEngines[t]->sectionResume (cmd.fade); break;
            case groups::TrackAction::CancelArm:   loopEngines[t]->sectionCancelArm(); break;
            case groups::TrackAction::StopNow:     loopEngines[t]->sectionStopNow(); break;
            case groups::TrackAction::ArmWrapFade: loopEngines[t]->sectionArmWrapFade (cmd.fade); break;
            case groups::TrackAction::None:        break;
        }
    }
}

//==============================================================================
// Called just before streaming begins. On CoreAudio this runs on the MESSAGE thread (JUCE
// opens/restarts devices there), NOT the audio thread. InputPluginChain::prepare() (and the
// hosted plugins' prepareToPlay) relies on that: it is message-thread-only and may allocate.
void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    if (device == nullptr)
        return;

    const double sampleRate  = device->getCurrentSampleRate();
    const int    bufferSize  = device->getCurrentBufferSizeSamples();
    const int    inLatency   = device->getInputLatencyInSamples();
    const int    outLatency  = device->getOutputLatencyInSamples();

    flagSampleRateChangeIfNeeded (sampleRate);
    prepareAudio (sampleRate, bufferSize, inLatency, outLatency, true);
}

void AudioEngine::prepareForTesting (double sampleRate, int bufferSize, bool keepLoops)
{
    prepareAudio (sampleRate, bufferSize, 0, 0, keepLoops);
}

void AudioEngine::prepareAudio (double sampleRate, int bufferSize, int inLatency, int outLatency, bool allowKeepLoops)
{
    // AUD-M5 / APP-H1: a restart at an unchanged sample rate keeps the finished loops (buffer-size change, hot-plug, another
    // app). Only a rate change (or a first start) clears them. Decided BEFORE anything is reset.
    const auto previousRate = lastPreparedSampleRate.load (std::memory_order_relaxed);
    const bool sameRate = allowKeepLoops && previousRate > 0.0 && std::abs (sampleRate - previousRate) < 0.5;
    const auto keptMasterLength = masterLength.load (std::memory_order_relaxed);
    const auto keptMasterTrack  = masterTrack.load (std::memory_order_relaxed);

    groupControl.requestRuntimeReset();   // the audio thread forgets any "let it finish" marks

    audioState.currentSampleRate.store  (sampleRate,  std::memory_order_relaxed);
    audioState.currentBufferSize.store  (bufferSize,  std::memory_order_relaxed);

    // Round-trip latency: input latency + one buffer + output latency, in ms
    audioState.roundTripLatencyMs.store (
        computeRoundTripLatencyMs (inLatency, bufferSize, outLatency, sampleRate),
        std::memory_order_relaxed);

    // deviceConnected is NOT touched here: the built-in check does juce::String
    // work, which does not belong on the device/audio thread. It is evaluated on
    // the message thread (initialise() / changeListenerCallback(), which JUCE
    // fires after every device open).
    audioState.latencyMeasureRequested.store (false, std::memory_order_relaxed);
    audioState.measuredLatencySamples.store (-1, std::memory_order_relaxed);
    storeLatencyMeasureStatus (audioState, LatencyMeasureStatus::Idle);
    latencyMeasureActive = false;

    // 96 kHz warning: LoopEngine buffers handle this via maxLoopSamples math,
    // but log a note for developer awareness.
    if (sampleRate > 50000.0)
    {
        juce::Logger::writeToLog ("AudioEngine: sample rate " +
                                  juce::String (sampleRate) +
                                  " Hz -- buffers will be larger than at 44.1/48 kHz");
    }

    // Allocate scratch buffer (2 channels, current buffer size)
    scratchOutput.setSize (2, bufferSize);
    scratchPtrs[0] = scratchOutput.getWritePointer (0);
    scratchPtrs[1] = scratchOutput.getWritePointer (1);

    drumEngine.prepare (sampleRate, 16384, bufferSize);

    // Prepare all 4 LoopEngine instances
    bool anyKept = false;
    for (int t = 0; t < NUM_TRACKS; ++t)
        anyKept = loopEngines[t]->prepare (sampleRate, bufferSize, sameRate) || anyKept;

    // Tone Chain buffers (allocated regardless of toneChainEnabled -- cheap, and
    // avoids ever allocating on the audio thread if it's switched on at runtime).
    toneChainOutput.setSize (2, bufferSize);
    toneChainOutputPtrs[0] = toneChainOutput.getWritePointer (0);
    toneChainOutputPtrs[1] = toneChainOutput.getWritePointer (1);
    toneChainMono.setSize (1, bufferSize);
    toneChainDry.setSize (1, bufferSize);
    toneChainDryDelay.prepare ((int) (sampleRate * 0.5), bufferSize);   // 500 ms: far above any sane plugin latency (compensation is capped at 40 ms); more is clamped
    inputPluginChain->prepare (sampleRate, bufferSize);
    toneChainFade.prepare (sampleRate, toneChainEnabled.load (std::memory_order_relaxed));

    // Metronome click voices + reset of the count-in / free-running click state.
    metronome.prepare (sampleRate);
    rtCountInActive = false;
    rtFirstLoopComp = 0;
    rtIdleClock = 0;
    rtSeenCountInSerial = tempoControl.countInSerial.load (std::memory_order_relaxed);
    rtMasterLength = 0;   // fresh timeline (device restart / test rigs)
    rtClock = 0;
    rtClockResync = false;
    rtInstantSeen = {};
    // Kept loops keep their master length (the UI mirror survives); the clock itself restarts parked at 0.
    masterLength.store (anyKept ? keptMasterLength : 0, std::memory_order_relaxed);
    masterTrack.store (anyKept ? keptMasterTrack : 0, std::memory_order_relaxed);

    lastPreparedSampleRate.store (sampleRate, std::memory_order_relaxed);
    audioState.loopsKeptOnPrepare.store (anyKept, std::memory_order_relaxed);
    audioState.prepareEpoch.fetch_add (1, std::memory_order_release);
}

//==============================================================================
void AudioEngine::setToneChainEnabled (bool enabled)
{
    // Stale delay/reverb content from before the bypass must not fade back in. Plugin reset() is not RT-safe (VST3
    // reset re-activates the component), so it runs here on the message thread -- only while the audio thread is not
    // running the chain (it stays idle until the flag below turns on). Enabling mid fade-out needs no reset.
    if (enabled && ! toneChainEnabled.load (std::memory_order_relaxed)
        && toneChainIdle.load (std::memory_order_acquire))
        inputPluginChain->resetPlugins();

    refreshToneChainLatency();   // publish BEFORE the flag: the audio thread never sees "enabled" with a stale latency
    toneChainEnabled.store (enabled, std::memory_order_release);
}

void AudioEngine::refreshToneChainLatency()
{
    audioState.toneChainLatencySamples.store (std::max (0, inputPluginChain->getLatencySamples()), std::memory_order_relaxed);
}

//==============================================================================
void AudioEngine::audioDeviceStopped()
{
    for (int t = 0; t < NUM_TRACKS; ++t)
        loopEngines[t]->releaseResources();

    if (latencyMeasureActive
        || audioState.latencyMeasureStatus.load (std::memory_order_relaxed)
              == static_cast<int> (LatencyMeasureStatus::Measuring))
        storeLatencyMeasureStatus (audioState, LatencyMeasureStatus::Unavailable);

    latencyMeasureActive = false;
    audioState.deviceConnected.store (false, std::memory_order_relaxed);
}

//==============================================================================
// Can be called from any thread -- only set the atomic flag, nothing else
void AudioEngine::audioDeviceError (const juce::String& /*errorMessage*/)
{
    // Store-only: no allocation, no logging, no locks
    audioState.glitchDetected.store (true, std::memory_order_relaxed);
}

//==============================================================================
// Called on the message thread when the device list or selection changes
void AudioEngine::changeListenerCallback (juce::ChangeBroadcaster* /*source*/)
{
    auto* currentDevice = deviceManager.getCurrentAudioDevice();

    if (currentDevice == nullptr)
    {
        audioState.deviceConnected.store (false, std::memory_order_relaxed);
        handleDeviceListChange();
        return;
    }

    // Update latency info now that the device may have changed
    const double sampleRate  = currentDevice->getCurrentSampleRate();
    const int    bufferSize  = currentDevice->getCurrentBufferSizeSamples();
    const int    inLatency   = currentDevice->getInputLatencyInSamples();
    const int    outLatency  = currentDevice->getOutputLatencyInSamples();

    if (sampleRate > 0.0)
    {
        flagSampleRateChangeIfNeeded (sampleRate);

        audioState.currentSampleRate.store  (sampleRate, std::memory_order_relaxed);
        audioState.currentBufferSize.store  (bufferSize, std::memory_order_relaxed);

        audioState.roundTripLatencyMs.store (
            computeRoundTripLatencyMs (inLatency, bufferSize, outLatency, sampleRate),
            std::memory_order_relaxed);
    }

    sanitiseChannelSetup();
    updateDeviceConnectedFlag();
    handleDeviceListChange();

    // Persist user picks immediately (non-built-in only; see saveDeviceState).
    saveDeviceState();
}

// A saved pick beyond the device's channel count (other interface in the same slot, hot-plug) would leave zero active
// inputs = silence while the UI shows "Input 1". Re-apply a valid setup (message thread).
void AudioEngine::sanitiseChannelSetup()
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr)
        return;
    auto setup = deviceManager.getAudioDeviceSetup();
    if (channelselect::clampToDevice (setup, device->getInputChannelNames().size(), device->getOutputChannelNames().size()))
    {
        const auto err = deviceManager.setAudioDeviceSetup (setup, true);
        if (err.isNotEmpty())
            deviceError = err;
    }
}

//==============================================================================
bool AudioEngine::currentDeviceIsBuiltIn() const
{
    auto* currentDevice = deviceManager.getCurrentAudioDevice();
    if (currentDevice == nullptr)
        return false;

    const auto setup = deviceManager.getAudioDeviceSetup();
    return isLikelyBuiltInDevice (currentDevice->getName())
        || isLikelyBuiltInDevice (setup.inputDeviceName)
        || isLikelyBuiltInDevice (setup.outputDeviceName);
}

void AudioEngine::updateDeviceConnectedFlag()
{
    // APP-M6: "connected" = a device is open and streaming. The built-in mic/speakers count (audio is running); whether
    // it is a guitar interface only matters for hot-plug recovery (currentDeviceIsBuiltIn), not for the UI.
    const bool connected = deviceManager.getCurrentAudioDevice() != nullptr;
    audioState.deviceConnected.store (connected, std::memory_order_relaxed);
}

// Reads the saved preferred (non-built-in) interface names from settings.
// Message thread only.
bool AudioEngine::isPreferredDeviceAvailable() const
{
    auto* settings = const_cast<juce::ApplicationProperties&> (appProperties).getUserSettings();
    if (settings == nullptr)
        return false;

    auto xml = settings->getXmlValue ("audioDeviceState");
    if (xml == nullptr)
        return false;

    const auto outName = xml->getStringAttribute ("audioOutputDeviceName");
    const auto inName  = xml->getStringAttribute ("audioInputDeviceName");

    if (isLikelyBuiltInDevice (outName) || isLikelyBuiltInDevice (inName))
        return false;
    if (outName.isEmpty() && inName.isEmpty())
        return false;

    auto* type = deviceManager.getCurrentDeviceTypeObject();
    if (type == nullptr)
        return false;

    return (outName.isEmpty() || type->getDeviceNames (false).contains (outName))
        && (inName.isEmpty()  || type->getDeviceNames (true).contains (inName));
}

// Hot-plug recovery. Re-opens the saved interface only on an absent -> present
// transition while we are on built-in/no device. A user who deliberately picks
// built-in while the interface is already present sees no transition, so is
// not overridden. Re-entrancy: setting up the device broadcasts another change
// message (asynchronously), by which time we are on the interface and/or the
// transition flag is already consumed, so it cannot loop.
void AudioEngine::handleDeviceListChange()
{
    const bool available = isPreferredDeviceAvailable();
    const bool justAppeared = available && ! preferredWasAvailable;
    preferredWasAvailable = available;

    if (! justAppeared || reopeningPreferred)
        return;

    if (deviceManager.getCurrentAudioDevice() != nullptr && ! currentDeviceIsBuiltIn())
        return;

    auto* settings = appProperties.getUserSettings();
    if (settings == nullptr)
        return;

    auto savedXml = settings->getXmlValue ("audioDeviceState");
    if (savedXml == nullptr)
        return;

    const juce::ScopedValueSetter<bool> guard (reopeningPreferred, true);
    const auto reopenError = deviceManager.initialise (1, 2, savedXml.get(), true);
    if (reopenError.isNotEmpty())
        deviceError = reopenError;
    updateDeviceConnectedFlag();
}

//==============================================================================
void AudioEngine::handleLatencyMeasurement (const float* input,
                                            float* const* outputChannelData,
                                            int numOutputChannels,
                                            int numSamples)
{
    if (audioState.latencyMeasureRequested.exchange (false, std::memory_order_relaxed))
    {
        audioState.measuredLatencySamples.store (-1, std::memory_order_relaxed);

        if (input == nullptr || !hasWritableOutput (outputChannelData, numOutputChannels))
        {
            latencyMeasureActive = false;
            storeLatencyMeasureStatus (audioState, LatencyMeasureStatus::Unavailable);
        }
        else
        {
            const double sampleRate = audioState.currentSampleRate.load (std::memory_order_relaxed);
            latencyMeasureActive = true;
            latencyMeasurePulseSamplesRemaining = latencyMeasurePulseSamples;
            latencyMeasureSamplesElapsed = 0;
            latencyMeasureIgnoreSamples = numSamples;
            latencyMeasureTimeoutSamples = static_cast<int> (
                (sampleRate > 0.0 ? sampleRate : 44100.0) * latencyMeasureTimeoutSeconds);
            storeLatencyMeasureStatus (audioState, LatencyMeasureStatus::Measuring);
        }
    }

    if (!latencyMeasureActive)
        return;

    if (input == nullptr || !hasWritableOutput (outputChannelData, numOutputChannels))
    {
        latencyMeasureActive = false;
        storeLatencyMeasureStatus (audioState, LatencyMeasureStatus::Unavailable);
        return;
    }

    for (int i = 0; i < numSamples; ++i)
    {
        if (latencyMeasurePulseSamplesRemaining > 0)
        {
            for (int ch = 0; ch < numOutputChannels; ++ch)
                if (outputChannelData[ch] != nullptr)
                    outputChannelData[ch][i] += latencyMeasurePulseLevel;

            --latencyMeasurePulseSamplesRemaining;
        }

        if (latencyMeasureSamplesElapsed >= latencyMeasureIgnoreSamples
            && std::abs (input[i]) >= latencyMeasureDetectThreshold)
        {
            audioState.measuredLatencySamples.store (latencyMeasureSamplesElapsed,
                                                     std::memory_order_relaxed);
            storeLatencyMeasureStatus (audioState, LatencyMeasureStatus::Measured);
            latencyMeasureActive = false;
            return;
        }

        ++latencyMeasureSamplesElapsed;

        if (latencyMeasureSamplesElapsed >= latencyMeasureTimeoutSamples)
        {
            storeLatencyMeasureStatus (audioState, LatencyMeasureStatus::Timeout);
            latencyMeasureActive = false;
            return;
        }
    }
}

//==============================================================================
void AudioEngine::saveDeviceState()
{
    // Never overwrite the saved interface with a built-in fallback (e.g. app
    // launched while the USB interface was unplugged). Also skips "no device".
    if (deviceManager.getCurrentAudioDevice() == nullptr || currentDeviceIsBuiltIn())
        return;

    if (auto* settings = appProperties.getUserSettings())
    {
        if (auto xml = deviceManager.createStateXml())
        {
            settings->setValue ("audioDeviceState", xml.get());
            settings->saveIfNeeded();
        }
    }
}
