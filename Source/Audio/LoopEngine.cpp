#include "LoopEngine.h"
#include <algorithm>

namespace
{
int getClampedSampleCount (const juce::AudioBuffer<float>& buffer, int64_t requestedSamples)
{
    const auto clampedSamples = std::min (std::max<int64_t> (requestedSamples, 0),
                                          static_cast<int64_t> (buffer.getNumSamples()));
    return static_cast<int> (clampedSamples);
}

void clearBufferPrefix (juce::AudioBuffer<float>& buffer, int64_t samplesToClear)
{
    const auto clampedSamples = getClampedSampleCount (buffer, samplesToClear);

    if (clampedSamples > 0)
        buffer.clear (0, 0, clampedSamples);
}
}

//==============================================================================
LoopEngine::LoopEngine (TrackState& state)
    : trackState (state)
{
}

//==============================================================================
bool LoopEngine::prepare (double sampleRate, bool keepLoopContent)
{
    // AUD-M5 / APP-H1: a restart at the SAME sample rate (buffer-size change, hot-plug, another app) does not touch the
    // loop content: same capacity, same rate -> the buffers stay valid. Only history/ghost/declick are re-prepared and a
    // running track is parked Stopped at 0 (like a freshly loaded session; the master clock restarts too).
    const auto newMaxLoopSamples = static_cast<int64_t> (sampleRate * 60.0 * MAX_LOOP_MINUTES);
    const auto previousState = getState();
    const bool keep = keepLoopContent
                      && std::abs (sampleRate - currentSampleRate) < 0.5
                      && loopBuf.getNumSamples() == static_cast<int> (newMaxLoopSamples)
                      && loopLengthSamples > 0
                      && (previousState == LoopState::Playing || previousState == LoopState::Overdubbing
                          || previousState == LoopState::Stopped);

    currentSampleRate = sampleRate;

    if (keep)
    {
        trackState.loopState.store (static_cast<int> (LoopState::Stopped), std::memory_order_release);
        if (previousState == LoopState::Overdubbing)
        {
            // cancelOverdub semantics: the half-written layer is dropped, the loop returns to its pre-overdub content
            // (device is stopped, so no audio thread is writing; the lock keeps it consistent anyway).
            juce::SpinLock::ScopedLockType lock (bufferSwapLock);
            loopBuf.copyFrom (0, 0, undoBuf, 0, 0, static_cast<int> (loopLengthSamples));
            trackState.undoAvailable.store (false, std::memory_order_relaxed);
            trackState.redoAvailable.store (false, std::memory_order_relaxed);
        }

        currentPlayPos = 0;
        trackState.playbackPos.store (0, std::memory_order_relaxed);
        trackState.hasPendingPlayPos.store (false, std::memory_order_relaxed);
        trackState.discardOverdubRamp.store (false, std::memory_order_relaxed);
        seamFadesPending.store (false, std::memory_order_relaxed);
    }
    else
    {
        // Pre-allocate all buffers for the maximum loop duration.
        // setSize args: (numChannels, numSamples, keepExistingContent, clearExtraSpace, avoidReallocating)
        maxLoopSamples = newMaxLoopSamples;
        const int maxSamplesInt = static_cast<int> (maxLoopSamples);

        loopBuf.setSize  (1, maxSamplesInt, false, true, false);
        undoBuf.setSize  (1, maxSamplesInt, false, true, false);
        redoBuf.setSize  (1, maxSamplesInt, false, true, false);

        loopBuf.clear();
        undoBuf.clear();
        redoBuf.clear();

        layerSnapshots.clear();

        loopLengthSamples = 0;
        recordedSamples   = 0;
        usedSamples       = 0;
        currentPlayPos    = 0;
    }

    history.assign (static_cast<size_t> (sampleRate * 0.2), 0.0f);   // 200 ms >= rcsync::GRACE_MS
    historyWrite  = 0;
    historyValid  = 0;
    lastArmSerial = trackState.armSerial.load (std::memory_order_relaxed);
    armedStartIn  = 0;
    syncedRecording = false;
    trackState.alignAfterRecord.store (false, std::memory_order_relaxed);
    trackState.alignOnResume.store    (false, std::memory_order_relaxed);
    trackState.alignToRecorded.store  (false, std::memory_order_relaxed);
    trackState.holdArm.store          (false, std::memory_order_relaxed);
    armedByCountIn = false;

    declickSamples     = juce::jmax (1, juce::roundToInt (sampleRate * DECLICK_MS / 1000.0));
    ghost.prepare (declickSamples, 16384);   // fade + room for the audio thread to start it a few blocks late
    overdubEnvelope    = 0.0f;
    gainKnown = false;   // AUD-L1: the first block after a (re)start snaps to its gain
    wasOverdubbing = false;
    overdubShift = 0;
    lastProcessedState = LoopState::Empty;

    // The audio thread writes the loop through this cached pointer instead of loopBuf.getWritePointer(), which also
    // writes AudioBuffer's internal "isClear" flag every block -- a data race with the message thread's
    // clear()/copyFrom() calls, which read it (found by ThreadSanitizer). Taking the pointer here, on the message thread
    // with the device stopped, also leaves isClear false for good, so those region clears/copies always run.
    liveLoop = loopBuf.getWritePointer (0);
    undoBuf.getWritePointer (0);
    redoBuf.getWritePointer (0);

    if (keep)
        return true;

    // Reset all loop-related atomics
    trackState.loopState.store   (static_cast<int> (LoopState::Empty), std::memory_order_relaxed);
    trackState.playbackPos.store (0, std::memory_order_relaxed);
    trackState.loopLength.store  (0, std::memory_order_relaxed);
    trackState.recordPos.store   (0, std::memory_order_relaxed);
    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
    trackState.layerCount.store  (0,     std::memory_order_relaxed);
    trackState.hasPendingPlayPos.store (false, std::memory_order_relaxed);
    return false;
}

//==============================================================================
// REAL-TIME SAFE: zero alloc, never blocks (SpinLock ScopedTryLockType only)
void LoopEngine::processBlock (const float* input,
                               float* const* outputChannelData,
                               int           numOutputChannels,
                               int           numSamples,
                               float         inputGain,
                               float         playbackGain,
                               float         monitorGain,
                               const MasterTimeline& timeline)
{
    // Declick: a stop/clear/undo/redo/cancel published the outgoing audio; start fading it out from the playhead
    // as it is NOW (before any pending-position adoption below).
    ghost.activate (currentPlayPos);
    const int ghostBefore = ghost.remaining();

    // AUD-L1: smoothed output gain for this block (see gainFrom/gainTo). Tracked in every state, so a ramp never
    // lingers into the block where playback starts.
    gainFrom  = gainKnown ? gainLast : playbackGain;
    gainTo    = playbackGain;
    gainLast  = playbackGain;
    gainKnown = true;
    gainBlock = std::max (numSamples, 1);

    // Check for pending position update from message thread (resume/clear).
    // This must be checked before we use currentPlayPos.
    if (trackState.hasPendingPlayPos.load (std::memory_order_acquire))
    {
        currentPlayPos = trackState.pendingPlayPos.load (std::memory_order_relaxed);
        trackState.hasPendingPlayPos.store (false, std::memory_order_release);
    }

    // Try to acquire the buffer swap lock. If the message thread holds it (undo/redo/clear in progress) we still
    // play whatever is in loopBuf, but write nothing into it and defer the seam fades to the next block.
    juce::SpinLock::ScopedTryLockType tryLock (bufferSwapLock);

    // State and the cancel flag are read AFTER the try-lock on purpose. The
    // message thread (cancelOverdub / undoOverdub out of an overdub) stores
    // Playing + flag BEFORE taking the lock, so: if we got the lock first, this
    // whole block finishes before the copy; if the lock is held, we already see
    // Playing here and never write the loop. Either way no live input or ramp
    // lands in the restored loop.
    if (trackState.discardOverdubRamp.load (std::memory_order_acquire))
    {
        overdubEnvelope = 0.0f;
        trackState.discardOverdubRamp.store (false, std::memory_order_relaxed);
    }

    // Acquire current state with acquire semantics so all preceding message-thread
    // stores (loopLength, pendingPlayPos, etc.) are visible.
    const auto state = static_cast<LoopState> (
        trackState.loopState.load (std::memory_order_acquire));

    // AUD-M3: where overdub input lands relative to the playhead. Latched when the overdub starts (a latency poll or a
    // bypass toggle mid-overdub must not move the write head); the next overdub picks up the new value. The punch-out
    // ramp keeps the latched value.
    if (state == LoopState::Overdubbing && ! wasOverdubbing)
        overdubShift = loopLengthSamples > 0 ? std::max<int64_t> (timeline.overdubShift, 0) % loopLengthSamples : 0;
    wasOverdubbing = state == LoopState::Overdubbing;

    // RC sync: rejoin the master timeline. Consumed only once the state is Playing/Overdubbing
    // (the flag is set before the state store), at the very block where playback begins.
    if (state == LoopState::Playing || state == LoopState::Overdubbing)
    {
        if (trackState.alignAfterRecord.load (std::memory_order_acquire))
        {
            // A synced recording began on a master boundary: continue on the timeline.
            currentPlayPos = timeline.isActive()
                                 ? rcsync::phasedPlayPos (timeline.clock, phaseOrigin.load (std::memory_order_relaxed), loopLengthSamples) : 0;
            trackState.alignAfterRecord.store (false, std::memory_order_relaxed);
        }
        if (trackState.alignToRecorded.load (std::memory_order_acquire))
        {
            // First loop on a tempo grid: recording and playback are one continuous stream, so the
            // playhead is simply the number of samples this thread recorded (mod the loop length).
            currentPlayPos = loopLengthSamples > 0 ? (recordedSamples + alignComp.load (std::memory_order_relaxed)) % loopLengthSamples : 0;
            alignComp.store (0, std::memory_order_relaxed);
            trackState.alignToRecorded.store (false, std::memory_order_relaxed);
        }
        if (trackState.alignOnResume.load (std::memory_order_acquire))
        {
            if (timeline.isActive())
                currentPlayPos = rcsync::phasedPlayPos (timeline.clock, phaseOrigin.load (std::memory_order_relaxed), loopLengthSamples);
            else if (stopBehavior == StopBehavior::ResetToStart)
                currentPlayPos = 0;
            trackState.alignOnResume.store (false, std::memory_order_relaxed);
        }
    }

    // Declick: playback that starts mid-waveform (resume, or a loop closed off the bar) fades in over a few ms.
    // (Section resumes set up their own, longer fade.)
    if ((state == LoopState::Playing || state == LoopState::Overdubbing) && loopLengthSamples > 0
        && sectionGain == 1.0f && sectionTarget == 1.0f
        && (lastProcessedState == LoopState::Stopped
            || (lastProcessedState == LoopState::Recording && currentPlayPos != 0)))
    {
        sectionGain   = 0.0f;
        sectionTarget = 1.0f;
        sectionStep   = 1.0f / static_cast<float> (declickSamples);
    }

    // A recording just closed into a loop: fade its head and tail so the
    // wrap-around seam never jumps. Retried next block if undo/redo holds the lock.
    const LoopState previousState = lastProcessedState;
    const bool recordingJustClosed = lastProcessedState == LoopState::Recording
                                     && (state == LoopState::Playing || state == LoopState::Overdubbing);
    if (recordingJustClosed && tryLock.isLocked()
        && seamFadesPending.exchange (false, std::memory_order_acq_rel))
        applySeamFades();
    if (! recordingJustClosed || tryLock.isLocked())
        lastProcessedState = state;

    // Get pointer to the live loop buffer's channel data (mono, channel 0)
    const float* loopData  = liveLoop;
    float*       loopWrite = liveLoop;

    switch (state)
    {
        //----------------------------------------------------------------------
        case LoopState::Recording:
        {
            overdubEnvelope = 0.0f;
            recordInto (input, numSamples, inputGain);
            break;
        }

        //----------------------------------------------------------------------
        // Queued record start (RC sync): wait for the master boundary, then flip to
        // Recording at the exact sample and record the rest of this block.
        case LoopState::Armed:
        {
            overdubEnvelope = 0.0f;

            // Count-in arm: wait until the audio engine releases us (it starts the count-in clicks in
            // the same block it clears this flag, so both count from the same sample).
            if (trackState.holdArm.load (std::memory_order_acquire))
                break;

            const int serial = trackState.armSerial.load (std::memory_order_acquire);
            if (serial != lastArmSerial)
            {
                lastArmSerial = serial;
                armedByCountIn = timeline.forcedStartIn >= 0;
                const bool instant = ! armedByCountIn && trackState.armMode.load (std::memory_order_relaxed) >= 1;
                if (instant)
                {
                    // Record press that switched an exclusive group: start NOW (plus the usual latency compensation);
                    // the press clock is the loop's phase origin.
                    armedStartIn = timeline.compensationSamples;
                    armedBoundary = timeline.clock;
                }
                else
                {
                    armedStartIn = armedByCountIn ? timeline.forcedStartIn + timeline.compensationSamples   // compensated like later loops
                                                  : rcsync::planStart (timeline, rcsync::graceSamples (currentSampleRate), historyValid);
                    armedBoundary = rcsync::nominalBoundary (timeline, armedStartIn);
                }
            }
            else if (! armedByCountIn && ! (timeline.isActive() && timeline.running))
            {
                // The timeline stopped (or the master vanished) while waiting: the queued
                // countdown is stale. Start now; this recording defines its own origin.
                armedStartIn = 0;
                armedBoundary = timeline.clock;
            }

            if (armedStartIn >= numSamples)
            {
                armedStartIn -= numSamples;   // boundary is in a later block
                break;
            }

            // Lose the race to a cancel -> stay out of Recording.
            int expected = static_cast<int> (LoopState::Armed);
            if (! trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Recording),
                                                                std::memory_order_acq_rel, std::memory_order_acquire))
                break;

            lastProcessedState = LoopState::Recording;
            // A count-in recording is not on a master boundary: its loop starts at clock 0 of the grid.
            phaseOrigin.store (armedByCountIn ? 0 : armedBoundary, std::memory_order_relaxed);
            syncedPhase = ! armedByCountIn;
            alignComp.store (armedByCountIn ? timeline.compensationSamples : 0, std::memory_order_relaxed);
            const int offset = static_cast<int> (std::max<int64_t> (armedStartIn, 0));

            if (armedStartIn < 0)
                copyHistoryTail (std::min<int64_t> (-armedStartIn, maxLoopSamples), inputGain);

            recordInto (input != nullptr ? input + offset : nullptr, numSamples - offset, inputGain);
            break;
        }

        //----------------------------------------------------------------------
        case LoopState::Playing:
        {
            mixLoopSection (input, outputChannelData, numOutputChannels, numSamples,
                           inputGain, playbackGain, /*overdub*/false,
                           /*canWriteLoop*/tryLock.isLocked(), loopWrite, loopData);
            break;
        }

        //----------------------------------------------------------------------
        case LoopState::Overdubbing:
        {
            mixLoopSection (input, outputChannelData, numOutputChannels, numSamples,
                           inputGain, playbackGain, /*overdub*/true,
                           /*canWriteLoop*/true, loopWrite, loopData);
            break;
        }

        //----------------------------------------------------------------------
        case LoopState::Empty:
        case LoopState::Stopped:
        default:
        {
            // Stopped straight out of an overdub (Space / stop-all): there is no Playing block to run the
            // punch-out ramp, so write a short one here, or the layer would end in a step (a click every pass).
            if (state == LoopState::Stopped && previousState == LoopState::Overdubbing && overdubEnvelope > 0.0f
                && tryLock.isLocked() && input != nullptr && loopLengthSamples > 0)
            {
                const int64_t len = loopLengthSamples;
                const int n = static_cast<int> (std::min<int64_t> ({ static_cast<int64_t> (numSamples),
                                                                     static_cast<int64_t> (declickSamples), len }));
                int64_t w = currentPlayPos - overdubShift;
                if (w < 0)
                    w += len;
                const float start = overdubEnvelope;
                for (int i = 0; i < n; ++i)
                {
                    const float g = start * (1.0f - static_cast<float> (i + 1) / static_cast<float> (n));
                    loopWrite[w] += input[i] * inputGain * g;
                    if (++w >= len)
                        w = 0;
                }
            }
            overdubEnvelope = 0.0f;
            sectionGain = sectionTarget = 1.0f;   // no fade can be pending while not playing
            wrapFade = 0;
            // Output is already cleared by AudioEngine before calling processBlock.
            break;
        }
    }

    // Declick: a fade-out tail with nothing playing underneath (stop, clear) -- the playing path consumed its own.
    if (ghost.active() && ghost.remaining() == ghostBefore)
        ghost.apply (outputChannelData, numOutputChannels, 0, numSamples, nullptr, playbackGain,
                     overdubShift == 0 ? input : nullptr, inputGain);   // AUD-M3: see mixLoopSection

    mixMonitorInput (input, outputChannelData, numOutputChannels, numSamples, monitorGain);

    // Keep a short raw-input history while Empty/Armed so a press just after a boundary can be backfilled.
    if (state == LoopState::Empty || state == LoopState::Armed)
        pushHistory (input, numSamples);
    else
        historyValid = 0;

    // Peak metering moved to AudioEngine (done once, not per-track)
}

//==============================================================================
// REAL-TIME SAFE. Appends numSamples of input*gain at recordedSamples (silence if no input),
// publishes recordPos and auto-closes at maxLoopSamples.
void LoopEngine::recordInto (const float* input, int numSamples, float inputGain)
{
    const int64_t remaining  = maxLoopSamples - recordedSamples;
    const int     writeCount = static_cast<int> (
        std::min (static_cast<int64_t> (std::max (numSamples, 0)), remaining));
    float* loopWrite = liveLoop;

    if (writeCount > 0 && input != nullptr)
        juce::FloatVectorOperations::copyWithMultiply (loopWrite + recordedSamples, input, inputGain, writeCount);
    else if (writeCount > 0)
        juce::FloatVectorOperations::clear (loopWrite + recordedSamples, writeCount);

    recordedSamples += writeCount;
    trackState.recordPos.store (recordedSamples, std::memory_order_release);

    // Auto-stop at limit: transition to PLAYING without gap
    if (recordedSamples >= maxLoopSamples)
    {
        loopLengthSamples = recordedSamples;
        trackState.loopLength.store (loopLengthSamples, std::memory_order_relaxed);
        currentPlayPos = 0;
        trackState.playbackPos.store (0, std::memory_order_relaxed);
        // A synced recording keeps its timeline phase: next block aligns the playhead.
        if (syncedPhase)
            trackState.alignAfterRecord.store (true, std::memory_order_release);
        // Auto-close also needs its seam fades (applied on the next block / by startOverdub).
        seamFadesPending.store (true, std::memory_order_release);
        trackState.loopState.store (static_cast<int> (LoopState::Playing), std::memory_order_release);
    }
}

// REAL-TIME SAFE. Ring-buffer write of raw input (zeros when there is none).
void LoopEngine::pushHistory (const float* input, int numSamples)
{
    const int64_t size = static_cast<int64_t> (history.size());
    if (size == 0 || numSamples <= 0)
        return;

    int64_t count = numSamples;
    if (count > size)
    {
        if (input != nullptr)
            input += count - size;
        count = size;
    }

    float* ring = history.data();
    const int64_t first = std::min (count, size - historyWrite);

    if (input != nullptr)
    {
        juce::FloatVectorOperations::copy (ring + historyWrite, input, static_cast<int> (first));
        if (count > first)
            juce::FloatVectorOperations::copy (ring, input + first, static_cast<int> (count - first));
    }
    else
    {
        juce::FloatVectorOperations::clear (ring + historyWrite, static_cast<int> (first));
        if (count > first)
            juce::FloatVectorOperations::clear (ring, static_cast<int> (count - first));
    }

    historyWrite = (historyWrite + count) % size;
    historyValid = std::min (size, historyValid + static_cast<int64_t> (numSamples));
}

// REAL-TIME SAFE. Writes the newest `count` history samples * gain to loopBuf[0..count)
// and sets recordedSamples = count. Caller guarantees count <= historyValid.
void LoopEngine::copyHistoryTail (int64_t count, float inputGain)
{
    const int64_t size = static_cast<int64_t> (history.size());
    count = std::min<int64_t> ({ count, historyValid, size, maxLoopSamples });
    if (count <= 0)
        return;

    float* dst = liveLoop;
    const int64_t start = ((historyWrite - count) % size + size) % size;
    const int64_t first = std::min (count, size - start);

    juce::FloatVectorOperations::copyWithMultiply (dst, history.data() + start, inputGain, static_cast<int> (first));
    if (count > first)
        juce::FloatVectorOperations::copyWithMultiply (dst + first, history.data(), inputGain, static_cast<int> (count - first));

    recordedSamples = count;
    trackState.recordPos.store (recordedSamples, std::memory_order_release);
}

//==============================================================================
// REAL-TIME SAFE: zero alloc, zero locks. Shared wrap-around chunking logic
// for Playing and Overdubbing -- see LoopEngine.h for the contract.
void LoopEngine::mixLoopSection (const float* input, float* const* outputChannelData,
                                 int numOutputChannels, int numSamples,
                                 float inputGain, float playbackGain, bool overdub,
                                 bool canWriteLoop, float* loopWrite, const float* loopData)
{
    if (loopLengthSamples <= 0)
        return;

    int remaining = numSamples;
    int outOffset = 0;

    while (remaining > 0)
    {
        const int64_t samplesUntilWrap = loopLengthSamples - currentPlayPos;
        const int     chunk = static_cast<int> (
            std::min (static_cast<int64_t> (remaining), samplesUntilWrap));

        // Overdub: input * inputGain (record gain, NOT playbackGain) goes into the
        // loop, ramped in on punch-in. If an overdub just ended, ramp it out over a
        // few ms instead of stepping (only when we hold the swap lock, as we write loopBuf).
        if (overdub)
            mixOverdubShifted (loopWrite, currentPlayPos, input != nullptr ? input + outOffset : nullptr,
                               chunk, inputGain, 1.0f);
        else if (overdubEnvelope > 0.0f && canWriteLoop)
            mixOverdubShifted (loopWrite, currentPlayPos, input != nullptr ? input + outOffset : nullptr,
                               chunk, inputGain, 0.0f);

        const bool fading = sectionGain != sectionTarget;
        const bool wrapRamp = wrapFade > 0 && currentPlayPos + chunk > loopLengthSamples - wrapFade;
        // AUD-L1: playback gain ramps from gainFrom to gainTo across the whole block; sample i of this chunk is block sample outOffset + i.
        const bool gainRamp = gainFrom != gainTo;
        const float gStep = gainRamp ? (gainTo - gainFrom) / static_cast<float> (gainBlock) : 0.0f;
        const float gBase = gainFrom + gStep * static_cast<float> (outOffset + 1);
        for (int ch = 0; ch < numOutputChannels; ++ch)
        {
            if (outputChannelData[ch] == nullptr)
                continue;

            if (wrapRamp)
            {
                // Group change at the loop end: ramp to 0 over the last wrapFade samples (combined with any section fade).
                float*       out = outputChannelData[ch] + outOffset;
                const float* src = loopData + currentPlayPos;
                const float  dir = sectionTarget > sectionGain ? sectionStep : -sectionStep;
                float g = sectionGain;
                for (int i = 0; i < chunk; ++i)
                {
                    if (fading)
                    {
                        g += dir;
                        g = dir > 0.0f ? std::min (g, sectionTarget) : std::max (g, sectionTarget);
                    }
                    const int64_t left = loopLengthSamples - (currentPlayPos + i);
                    const float w = left >= wrapFade ? 1.0f : static_cast<float> (left) / static_cast<float> (wrapFade);
                    out[i] += src[i] * (gainRamp ? gBase + gStep * static_cast<float> (i) : playbackGain) * g * w;
                }
            }
            else if (! fading && ! gainRamp)
            {
                juce::FloatVectorOperations::addWithMultiply (
                    outputChannelData[ch] + outOffset,
                    loopData + currentPlayPos,
                    playbackGain,
                    chunk);
            }
            else
            {
                // Section switch fade and/or volume/mute ramp: linear per-sample gain (click-free in/out).
                float*       out = outputChannelData[ch] + outOffset;
                const float* src = loopData + currentPlayPos;
                const float  dir = sectionTarget > sectionGain ? sectionStep : -sectionStep;
                float g = sectionGain;
                for (int i = 0; i < chunk; ++i)
                {
                    if (fading)
                    {
                        g += dir;
                        g = dir > 0.0f ? std::min (g, sectionTarget) : std::max (g, sectionTarget);
                    }
                    out[i] += src[i] * (gainRamp ? gBase + gStep * static_cast<float> (i) : playbackGain) * g;
                }
            }
        }

        if (fading)
        {
            const float dir = sectionTarget > sectionGain ? sectionStep : -sectionStep;
            sectionGain += dir * static_cast<float> (chunk);
            sectionGain = dir > 0.0f ? std::min (sectionGain, sectionTarget) : std::max (sectionGain, sectionTarget);
        }

        if (ghost.active())
            ghost.apply (outputChannelData, numOutputChannels, outOffset, chunk, loopData + currentPlayPos, playbackGain,
                         input != nullptr && overdubShift == 0 ? input + outOffset : nullptr, inputGain);   // AUD-M3: a shifted overdub never put the live input into the output

        currentPlayPos += chunk;
        outOffset      += chunk;
        remaining      -= chunk;

        if (currentPlayPos >= loopLengthSamples)
            currentPlayPos = 0;
    }

    trackState.playbackPos.store (currentPlayPos, std::memory_order_relaxed);
    finishSectionFadeIfDone();
}

//==============================================================================
// Section switching -- AUDIO THREAD ONLY (see Sections.h / AudioEngine).

// A completed fade-out stops the track; the gain is reset so any later resume() is at full level.
void LoopEngine::finishSectionFadeIfDone() noexcept
{
    if (sectionTarget > 0.0f || sectionGain > 0.0f)
        return;

    for (auto s : { LoopState::Playing, LoopState::Overdubbing })
    {
        int expected = static_cast<int> (s);
        if (trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Stopped),
                                                          std::memory_order_acq_rel, std::memory_order_acquire))
            break;
    }
    sectionGain = sectionTarget = 1.0f;
    sectionStep = 0.0f;
}

void LoopEngine::sectionFadeOutAndStop (int fadeSamples) noexcept
{
    auto state = getState();
    if (state == LoopState::Overdubbing)
    {
        // End the overdub here; the usual punch-out ramp (mixLoopSection) closes it cleanly.
        int expected = static_cast<int> (LoopState::Overdubbing);
        if (trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                          std::memory_order_acq_rel, std::memory_order_acquire))
            trackState.overdubEndedByAudio.store (true, std::memory_order_release);
        state = getState();
    }
    if (state != LoopState::Playing)
        return;

    sectionTarget = 0.0f;
    sectionStep   = 1.0f / static_cast<float> (std::max (fadeSamples, 1));
}

void LoopEngine::sectionResume (int fadeSamples) noexcept
{
    wrapFade = 0;
    const auto state = getState();
    sectionStep = 1.0f / static_cast<float> (std::max (fadeSamples, 1));

    if (state == LoopState::Stopped)
    {
        sectionGain   = 0.0f;
        sectionTarget = 1.0f;
        trackState.alignOnResume.store (true, std::memory_order_release);
        // CAS: a concurrent clear() (-> Empty) must not be overwritten by Playing.
        int expected = static_cast<int> (LoopState::Stopped);
        if (! trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                            std::memory_order_acq_rel, std::memory_order_acquire))
            trackState.alignOnResume.store (false, std::memory_order_relaxed);
    }
    else if (state == LoopState::Playing && sectionTarget < 1.0f)
    {
        sectionTarget = 1.0f;     // a pending fade-out is cancelled: ramp back up from where it is
    }
}

void LoopEngine::sectionStartFromTop (int fadeSamples, int64_t clock, bool timelineActive) noexcept
{
    wrapFade = 0;
    const auto state = getState();
    sectionStep = 1.0f / static_cast<float> (std::max (fadeSamples, 1));

    if (state == LoopState::Stopped)
    {
        if (loopLengthSamples <= 0)
            return;
        sectionGain   = 0.0f;
        sectionTarget = 1.0f;
        currentPlayPos = 0;
        phaseOrigin.store (timelineActive ? ((clock % loopLengthSamples) + loopLengthSamples) % loopLengthSamples : 0,
                           std::memory_order_relaxed);
        trackState.alignOnResume.store (false, std::memory_order_relaxed);
        // CAS: a concurrent clear() (-> Empty) must not be overwritten by Playing.
        int expected = static_cast<int> (LoopState::Stopped);
        trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                      std::memory_order_acq_rel, std::memory_order_acquire);
    }
    else if (state == LoopState::Playing && sectionTarget < 1.0f)
    {
        sectionTarget = 1.0f;
    }
}

void LoopEngine::sectionEndOverdub() noexcept
{
    int expected = static_cast<int> (LoopState::Overdubbing);
    if (trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                      std::memory_order_acq_rel, std::memory_order_acquire))
        trackState.overdubEndedByAudio.store (true, std::memory_order_release);
}

void LoopEngine::sectionStopNow() noexcept
{
    sectionEndOverdub();
    int expected = static_cast<int> (LoopState::Playing);
    trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Stopped),
                                                  std::memory_order_acq_rel, std::memory_order_acquire);
    sectionGain = sectionTarget = 1.0f;
    sectionStep = 0.0f;
    wrapFade = 0;
}

void LoopEngine::sectionCancelArm() noexcept
{
    int expected = static_cast<int> (LoopState::Armed);
    trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Empty),
                                                  std::memory_order_acq_rel, std::memory_order_acquire);
    trackState.holdArm.store (false, std::memory_order_relaxed);
}

//==============================================================================
// REAL-TIME SAFE: zero alloc, zero locks.
void LoopEngine::mixMonitorInput (const float* input, float* const* outputChannelData,
                                  int numOutputChannels, int numSamples, float monitorGain)
{
    if (input == nullptr)
        return;

    for (int ch = 0; ch < numOutputChannels; ++ch)
    {
        if (outputChannelData[ch] != nullptr)
        {
            juce::FloatVectorOperations::addWithMultiply (
                outputChannelData[ch], input, monitorGain, numSamples);
        }
    }
}

//==============================================================================
// REAL-TIME SAFE. Called once, on the first block after Recording -> Playing.
void LoopEngine::applySeamFades()
{
    // Fade the tail of what was actually recorded (a quantized loop may be
    // padded with silence after it, or truncated before it).
    int64_t audibleEnd = std::min (recordedSamples, loopLengthSamples);
    if (closedAt >= 0 && closedAt < audibleEnd)
    {
        // The audio thread recorded past the point where the message thread closed the take (and possibly after
        // it zero-filled from there). Drop the overrun -- at most a block or two -- so the take ends at the close.
        juce::FloatVectorOperations::clear (liveLoop + closedAt, static_cast<int> (audibleEnd - closedAt));
        audibleEnd = closedAt;
    }
    const int fade = static_cast<int> (std::min<int64_t> (declickSamples, audibleEnd / 4));
    if (fade < 2)
        return;

    float* data = liveLoop;
    for (int i = 0; i < fade; ++i)
    {
        const float g = static_cast<float> (i) / static_cast<float> (fade);
        data[i] *= g;
        data[audibleEnd - 1 - i] *= g;
    }
}

// REAL-TIME SAFE. AUD-M3: the player plays against what they HEAR, and the input arrives one round-trip latency after
// the loop sample that was audible when they played it, so the input belongs `overdubShift` samples behind the playhead
// (the same shift synced recordings get). The envelope (punch in/out ramp) runs in write order, so it stays continuous
// across the wrap split.
void LoopEngine::mixOverdubShifted (float* loopWrite, int64_t playPos, const float* src, int numSamples,
                                    float inputGain, float targetEnvelope)
{
    if (numSamples <= 0 || loopLengthSamples <= 0)
        return;
    int64_t w = playPos - overdubShift;
    if (w < 0)
        w += loopLengthSamples;
    const int first = static_cast<int> (std::min<int64_t> (numSamples, loopLengthSamples - w));
    mixOverdubInput (loopWrite + w, src, first, inputGain, targetEnvelope);
    if (first < numSamples)
        mixOverdubInput (loopWrite, src != nullptr ? src + first : nullptr, numSamples - first, inputGain, targetEnvelope);
}

// REAL-TIME SAFE. Adds src * inputGain into dest while moving overdubEnvelope
// linearly towards targetEnvelope (0 or 1) over declickSamples.
void LoopEngine::mixOverdubInput (float* dest, const float* src, int numSamples,
                                  float inputGain, float targetEnvelope)
{
    if (src == nullptr)
    {
        overdubEnvelope = targetEnvelope;
        return;
    }

    if (overdubEnvelope == targetEnvelope)
    {
        if (targetEnvelope > 0.0f)
            juce::FloatVectorOperations::addWithMultiply (dest, src, inputGain * targetEnvelope, numSamples);
        return;
    }

    const float step = 1.0f / static_cast<float> (declickSamples);
    for (int i = 0; i < numSamples; ++i)
    {
        overdubEnvelope = targetEnvelope > overdubEnvelope
                              ? std::min (targetEnvelope, overdubEnvelope + step)
                              : std::max (targetEnvelope, overdubEnvelope - step);
        dest[i] += src[i] * inputGain * overdubEnvelope;
    }
}

//==============================================================================
// --- State transitions (ALL called from message thread) ---

LoopState LoopEngine::getState() const
{
    return static_cast<LoopState> (trackState.loopState.load (std::memory_order_acquire));
}

void LoopEngine::startRecording()
{
    // Default 5-minute limit; startRecordingWithLength does everything else.
    startRecordingWithLength (static_cast<int64_t> (currentSampleRate * 60.0 * MAX_LOOP_MINUTES));
}

void LoopEngine::startRecordingWithLength (int64_t targetLength)
{
    if (targetLength <= 0 || loopBuf.getNumSamples() <= 0)
        return;     // AUD-L2: nothing to record into (unprepared engine / bad length)
    prepareRecording (targetLength);
    syncedRecording = false;
    syncedPhase = false;
    phaseOrigin.store (0, std::memory_order_relaxed);
    seamFadesPending.store (false, std::memory_order_relaxed);
    alignComp.store (0, std::memory_order_relaxed);

    // Release store ensures preceding relaxed stores are visible before state change
    trackState.loopState.store (static_cast<int> (LoopState::Recording),
                                std::memory_order_release);
}

void LoopEngine::armRecordingAtBoundary (int64_t masterLength)
{
    armRecordingWithMode (masterLength, 0);
}

void LoopEngine::armRecordingInstant (int64_t masterLength, bool reanchor)
{
    armRecordingWithMode (masterLength, reanchor ? 2 : 1);
}

void LoopEngine::armRecordingWithMode (int64_t masterLength, int mode)
{
    // If the take runs into the buffer limit it auto-closes: make that a whole number of master loops too.
    int64_t target = static_cast<int64_t> (currentSampleRate * 60.0 * MAX_LOOP_MINUTES);
    if (masterLength > 0 && target >= masterLength)
        target -= target % masterLength;
    prepareRecording (target);
    syncedRecording = true;
    trackState.holdArm.store (false, std::memory_order_relaxed);
    trackState.armMode.store (mode, std::memory_order_relaxed);
    trackState.armSerial.fetch_add (1, std::memory_order_release);

    trackState.loopState.store (static_cast<int> (LoopState::Armed),
                                std::memory_order_release);
}

void LoopEngine::armRecordingForCountIn()
{
    prepareRecording (static_cast<int64_t> (currentSampleRate * 60.0 * MAX_LOOP_MINUTES));
    syncedRecording = false;      // the loop is closed with stopRecordingToGrid, not the master-timeline path
    trackState.holdArm.store (true, std::memory_order_release);
    trackState.armMode.store (0, std::memory_order_relaxed);
    trackState.armSerial.fetch_add (1, std::memory_order_release);

    trackState.loopState.store (static_cast<int> (LoopState::Armed),
                                std::memory_order_release);
}

bool LoopEngine::cancelArm()
{
    int expected = static_cast<int> (LoopState::Armed);
    const bool cancelled = trackState.loopState.compare_exchange_strong (
        expected, static_cast<int> (LoopState::Empty),
        std::memory_order_acq_rel, std::memory_order_acquire);
    if (cancelled)
    {
        syncedRecording = false;
        trackState.holdArm.store (false, std::memory_order_relaxed);
    }
    return cancelled;
}

// Message thread. Everything record-start needs except the final state store.
void LoopEngine::prepareRecording (int64_t targetLength)
{
    const auto previousUsedSamples = std::max (usedSamples,
                                               std::max<int64_t> (loopLengthSamples, recordedSamples));

    // Clear only the previously used loop region; recording overwrites from sample 0.
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        clearBufferPrefix (loopBuf, previousUsedSamples);
    }

    // Override maxLoopSamples with the target length so processBlock auto-stops
    // at exactly targetLength samples (used for quantized multi-track recording).
    // AUD-L2: never trust a caller past the buffer (recordInto writes up to maxLoopSamples).
    maxLoopSamples = std::clamp<int64_t> (targetLength, 0, static_cast<int64_t> (loopBuf.getNumSamples()));

    recordedSamples = 0;
    closedAt = -1;
    usedSamples = 0;
    layerSnapshots.clear();

    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
    trackState.layerCount.store    (0,     std::memory_order_relaxed);
    trackState.recordPos.store     (0,     std::memory_order_relaxed);
}

// AUD-L3: a take that closes with zero length must never become a Playing track (silent zombie): back to Empty.
bool LoopEngine::abortZeroLengthTake()
{
    if (static_cast<int64_t> (loopLengthSamples) > 0)
        return false;
    clear();
    return true;
}

void LoopEngine::stopRecordingAndPlay (bool captureSnapshot)
{
    closedAt = recordedSamples;
    loopLengthSamples = closedAt;
    if (abortZeroLengthTake())
        return;
    usedSamples = loopLengthSamples;   // loopLengthSamples == closedAt here

    // Store loopLength BEFORE loopState (correct ordering: audio thread reads loopLength
    // after seeing loopState == Playing)
    trackState.loopLength.store (loopLengthSamples, std::memory_order_relaxed);

    // Set playback to start from beginning (the audio thread adopts it; it alone owns currentPlayPos)
    trackState.pendingPlayPos.store (0, std::memory_order_relaxed);
    trackState.hasPendingPlayPos.store (true, std::memory_order_release);

    seamFadesPending.store (true, std::memory_order_release);

    // Release store on loopState ensures loopLength store is visible
    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);

    if (captureSnapshot)
        captureBaseLayerSnapshot();
}

void LoopEngine::stopRecordingQuantized (int64_t masterLength, int maxMultiplier, bool nearest)
{
    if (masterLength <= 0)      // AUD-L3: no grid to snap to
    {
        stopRecordingAndPlay();
        return;
    }
    // Read the audio thread's count ONCE: it keeps recording until it sees the state change below.
    const int64_t recorded = recordedSamples;
    closedAt = recorded;
    // Any whole number of master loops that fits the buffer (no fixed multiplier cap).
    const int64_t fits = masterLength > 0 ? static_cast<int64_t> (loopBuf.getNumSamples()) / masterLength : 1;
    const int cap = static_cast<int> (std::clamp<int64_t> (std::min<int64_t> (fits, maxMultiplier), 1, std::numeric_limits<int>::max()));
    const int64_t mult = nearest && masterLength > 0
                             ? std::clamp<int64_t> ((recorded + masterLength / 2) / masterLength, 1, cap)
                             : quantizedMultiplier (recorded, masterLength, cap);
    loopLengthSamples = masterLength * mult;

    // Clamp to what we actually have buffer space for
    if (loopLengthSamples > static_cast<int64_t> (loopBuf.getNumSamples()))
        loopLengthSamples = static_cast<int64_t> (loopBuf.getNumSamples());
    if (abortZeroLengthTake())
        return;

    // Zero-fill any gap between what was recorded and the quantized length. A block the audio thread is still
    // recording may land in [recorded, ...) meanwhile; applySeamFades() re-clears that overrun on the audio thread.
    if (recorded < loopLengthSamples)
    {
        loopBuf.clear (0, static_cast<int> (recorded),
                       static_cast<int> (loopLengthSamples - recorded));
    }

    usedSamples = std::max<int64_t> (loopLengthSamples, recorded);

    trackState.loopLength.store (loopLengthSamples, std::memory_order_relaxed);

    if (syncedRecording)
    {
        // Queued-start recording: it began on a master boundary, so playback must continue
        // on the master timeline (the audio thread derives the position with rcsync::phasedPlayPos from the
        // timeline clock and the phase origin), not restart from 0 at the press.
        trackState.alignAfterRecord.store (true, std::memory_order_release);
    }
    else
    {
        trackState.pendingPlayPos.store (0, std::memory_order_relaxed);
        trackState.hasPendingPlayPos.store (true, std::memory_order_release);
    }

    seamFadesPending.store (true, std::memory_order_release);
    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);

    captureBaseLayerSnapshot();
}

void LoopEngine::stopRecordingToGrid (int64_t unitSamples, int maxUnits)
{
    if (unitSamples <= 0)       // AUD-L3: no grid unit
    {
        stopRecordingAndPlay (false);
        return;
    }
    const auto bufCap = static_cast<int64_t> (loopBuf.getNumSamples());
    const int64_t cappedUnits = unitSamples > 0 ? std::max<int64_t> (1, std::min<int64_t> (maxUnits, bufCap / unitSamples)) : 1;
    const int64_t recorded = recordedSamples;   // read once (see stopRecordingQuantized)
    closedAt = recorded;
    loopLengthSamples = unitSamples * quantizedMultiplier (recorded, unitSamples, (int) cappedUnits);
    if (loopLengthSamples > bufCap)
        loopLengthSamples = bufCap;
    if (abortZeroLengthTake())
        return;

    // Stopped early: the rest of the last bar is silence.
    if (recorded < loopLengthSamples)
        loopBuf.clear (0, static_cast<int> (recorded),
                       static_cast<int> (loopLengthSamples - recorded));

    usedSamples = std::max<int64_t> (loopLengthSamples, recorded);
    trackState.loopLength.store (loopLengthSamples, std::memory_order_relaxed);

    trackState.alignToRecorded.store (true, std::memory_order_release);
    seamFadesPending.store (true, std::memory_order_release);
    trackState.loopState.store (static_cast<int> (LoopState::Playing), std::memory_order_release);
    // The caller publishes the master length FIRST, then calls captureSnapshotAfterGridStop()
    // (the snapshot allocates and copies: do not let that sit between "Playing" and the master).
}

void LoopEngine::captureSnapshotAfterGridStop()
{
    captureBaseLayerSnapshot();
}

int64_t LoopEngine::quantizedMultiplier (int64_t recordedSamples, int64_t masterLength, int maxMultiplier) noexcept
{
    if (masterLength <= 0)
        return 1;

    const int64_t whole     = recordedSamples / masterLength;
    const int64_t overshoot = recordedSamples % masterLength;

    // A late stop just past a multiple snaps back down; otherwise round up.
    int64_t multiplier = whole;
    if (whole == 0 || static_cast<double> (overshoot) >= SNAP_DOWN_FRACTION * static_cast<double> (masterLength))
        ++multiplier;

    return std::clamp<int64_t> (multiplier, 1, maxMultiplier);
}

//==============================================================================
// Message-thread only -- safe to allocate here.
void LoopEngine::captureBaseLayerSnapshot()
{
    ++contentRevision;
    if (loopLengthSamples > 0)
    {
        layerSnapshots.resize (1);
        layerSnapshots[0].setSize (1, static_cast<int> (loopLengthSamples), false, true, false);
        layerSnapshots[0].copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    trackState.layerCount.store (static_cast<int> (layerSnapshots.size()),
                                 std::memory_order_relaxed);
}

//==============================================================================
// Message-thread only -- safe to allocate here.
void LoopEngine::captureOverdubLayerSnapshot()
{
    ++contentRevision;
    if (loopLengthSamples > 0)
    {
        if (static_cast<int> (layerSnapshots.size()) < 2)
            layerSnapshots.push_back (juce::AudioBuffer<float>());

        layerSnapshots[1].setSize (1, static_cast<int> (loopLengthSamples), false, true, false);
        layerSnapshots[1].copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    trackState.layerCount.store (static_cast<int> (layerSnapshots.size()),
                                 std::memory_order_relaxed);
}

void LoopEngine::startOverdub()
{
    if (getState() != LoopState::Playing || static_cast<int64_t> (loopLengthSamples) <= 0)
        return;     // AUD-M1: only Playing -> Overdubbing

    // Snapshot current loopBuf into undoBuf (message thread holds lock during copy)
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        // The audio thread may not have run its first post-record block yet; apply the
        // seam fades now so the undo snapshot is the faded loop (else undo clicks at the seam).
        // This writes loopBuf from the message thread. Under bufferSwapLock the audio thread's
        // try-lock fails this block and it plays loopBuf lock-free while we write: a benign,
        // one-time race (a few samples at the very head/tail of a loop that was just closed),
        // same trade-off as the undo/redo copies below.
        if (seamFadesPending.exchange (false, std::memory_order_acq_rel))
            applySeamFades();
        undoBuf.copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    // The state may have moved while we copied (a group switch / stop): only Playing -> Overdubbing.
    int expected = static_cast<int> (LoopState::Playing);
    if (! trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Overdubbing),
                                                        std::memory_order_acq_rel, std::memory_order_acquire))
        return;

    trackState.undoAvailable.store (true,  std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
}

void LoopEngine::stopOverdub()
{
    int expected = static_cast<int> (LoopState::Overdubbing);
    if (! trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                        std::memory_order_acq_rel, std::memory_order_acquire))
        return;     // AUD-M1: only Overdubbing -> Playing

    captureOverdubLayerSnapshot();
}

// Message thread. Discards an overdub that is still in progress (e.g. a pedal
// tap that started it turned out to be the first half of a double-tap): the
// loop returns to its exact pre-overdub content, with nothing to redo.
// Order matters: (1) leave Overdubbing, (2) tell the audio thread to drop its
// punch-out ramp, (3) restore under bufferSwapLock. The audio thread holds the
// lock for a whole block, so by the time (3) acquires it no block is still
// writing; later blocks see Playing + no ramp and never touch loopBuf.
void LoopEngine::cancelOverdub()
{
    if (getState() != LoopState::Overdubbing)
        return;

    const bool ghosted = captureGhostIfSounding();   // declick: the discarded layer fades out instead of vanishing
    // CAS, not a store: a group change on the audio thread may have just stopped this track (Overdubbing ->
    // Stopped), and the cancel must not start it again. The layer is discarded either way.
    int expected = static_cast<int> (LoopState::Overdubbing);
    trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                  std::memory_order_acq_rel, std::memory_order_acquire);
    trackState.discardOverdubRamp.store (true, std::memory_order_release);

    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        loopBuf.copyFrom (0, 0, undoBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }
    if (ghosted)
        ghost.publish();

    // layerSnapshots is untouched: the overdub layer is only captured by
    // stopOverdub(), and any older layer[1] already equals the restored loop.
    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
}

bool LoopEngine::captureGhostIfSounding()
{
    const auto st = getState();
    if ((st != LoopState::Playing && st != LoopState::Overdubbing) || loopLengthSamples <= 0)
        return false;
    return ghost.capture (loopBuf.getReadPointer (0), loopLengthSamples, trackState.playbackPos.load (std::memory_order_relaxed),
                          st == LoopState::Overdubbing);
}

void LoopEngine::stop()
{
    if (cancelArm())    // Stop/Space also drops a queued record start
        return;

    // AUD-M1: only Playing/Overdubbing stop. Empty, Recording (e.g. Armed that just lost the race to the audio
    // thread's Armed -> Recording), Stopped: no-op. Never a zero-length "Stopped" zombie.
    // Declick: the audio thread fades the loop out over ~5 ms instead of cutting it. The ghost snapshot is taken
    // first and published only AFTER the state store (AUD-L4), so a block in between cannot half-consume it.
    const bool ghosted = captureGhostIfSounding();
    for (auto from : { LoopState::Playing, LoopState::Overdubbing })
    {
        int expected = static_cast<int> (from);
        if (trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Stopped),
                                                          std::memory_order_acq_rel, std::memory_order_acquire))
        {
            if (ghosted)
                ghost.publish();
            return;
        }
    }
}

void LoopEngine::resume()
{
    // AUD-M1: only Stopped -> Playing, and only a track that has a loop (Empty/Recording/Playing: no-op).
    if (getState() != LoopState::Stopped || static_cast<int64_t> (loopLengthSamples) <= 0)
        return;

    // Audio thread rejoins the master timeline (phased by the loop's origin) when one is
    // running, in either stop mode, so a resumed track stays aligned. Without a timeline:
    // ResetToStart -> 0, ResumeFromPosition -> keep the position.
    trackState.alignOnResume.store (true, std::memory_order_release);
    // If ResumeFromPosition, currentPlayPos is unchanged -- audio thread continues from where it left off

    int expected = static_cast<int> (LoopState::Stopped);
    if (! trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                        std::memory_order_acq_rel, std::memory_order_acquire))
        trackState.alignOnResume.store (false, std::memory_order_relaxed);   // lost a race: do not leave the flag armed
}

void LoopEngine::clear (SaveSnapshot* keep)
{
    // APP-M8: the caller wants the loop back later (ClearUndo). Allocate BEFORE the state change; the copy itself happens
    // after the track is Empty, outside the spinlock (see below), never under the lock the audio thread tries.
    const auto keepLen = (keep != nullptr && loopLengthSamples > 0 && getState() != LoopState::Empty
                          && getState() != LoopState::Armed && getState() != LoopState::Recording)
                             ? static_cast<int> (loopLengthSamples) : 0;
    if (keep != nullptr)
    {
        *keep = {};
        if (keepLen > 0)
        {
            keep->loop.resize (static_cast<size_t> (keepLen));
            if (trackState.undoAvailable.load (std::memory_order_relaxed))
                keep->undo.resize (static_cast<size_t> (keepLen));
        }
    }

    const bool ghosted = captureGhostIfSounding();   // declick: fade the old loop out instead of cutting it

    // The audio thread must stop reading loopBuf BEFORE it is zeroed (however long that takes for a multi-minute
    // loop): leave Playing/Overdubbing now. The ghost holds its own copy of the audible tail. A block already
    // running holds bufferSwapLock, so the zeroing below waits for it.
    trackState.loopState.store (static_cast<int> (LoopState::Empty), std::memory_order_release);
    if (ghosted)
        ghost.publish();      // AUD-L4: published after the state change

    const auto previousUsedSamples = std::max (usedSamples,
                                               std::max<int64_t> (loopLengthSamples, recordedSamples));

    if (keepLen > 0)
    {
        { juce::SpinLock::ScopedLockType barrier (bufferSwapLock); }   // waits out a block that started before Empty
        // Empty now: later blocks never touch loopBuf, so the big copy needs no lock (the audio thread keeps its tryLock).
        std::copy (loopBuf.getReadPointer (0), loopBuf.getReadPointer (0) + keepLen, keep->loop.begin());
        if (! keep->undo.empty())
            std::copy (undoBuf.getReadPointer (0), undoBuf.getReadPointer (0) + keepLen, keep->undo.begin());
        keep->phaseOrigin = phaseOrigin.load (std::memory_order_relaxed) % keepLen;
        if (keep->phaseOrigin < 0) keep->phaseOrigin += keepLen;
    }

    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        clearBufferPrefix (loopBuf, previousUsedSamples);
        clearBufferPrefix (undoBuf, previousUsedSamples);
        clearBufferPrefix (redoBuf, previousUsedSamples);
        seamFadesPending.store (false, std::memory_order_relaxed);
    }

    layerSnapshots.clear();
    ++contentRevision;

    loopLengthSamples = 0;
    recordedSamples   = 0;
    usedSamples       = 0;
    syncedRecording   = false;
    trackState.holdArm.store (false, std::memory_order_relaxed);
    trackState.alignToRecorded.store (false, std::memory_order_relaxed);
    trackState.alignOnResume.store   (false, std::memory_order_relaxed);

    // Signal audio thread to reset position
    trackState.pendingPlayPos.store (0, std::memory_order_relaxed);
    trackState.hasPendingPlayPos.store (true, std::memory_order_release);

    trackState.layerCount.store    (0,     std::memory_order_relaxed);
    trackState.loopLength.store    (0,     std::memory_order_relaxed);
    trackState.playbackPos.store   (0,     std::memory_order_relaxed);
    trackState.recordPos.store     (0,     std::memory_order_relaxed);
    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);

    trackState.loopState.store (static_cast<int> (LoopState::Empty),
                                std::memory_order_release);
}

void LoopEngine::undoOverdub()
{
    // Leave Overdubbing (and drop its punch-out ramp) BEFORE taking the lock, as
    // in cancelOverdub, so the audio thread cannot write into the restored loop.
    const auto st = getState();
    if (! trackState.undoAvailable.load (std::memory_order_relaxed) || loopLengthSamples <= 0
        || (st != LoopState::Playing && st != LoopState::Overdubbing && st != LoopState::Stopped))
        return;                                  // nothing to undo / state can't take it

    const bool ghosted = captureGhostIfSounding();   // declick: cross-fade from what is playing now
    const bool wasOverdubbing = st == LoopState::Overdubbing;
    if (wasOverdubbing)
    {
        // CAS, not a store (see cancelOverdub): never restart a track the audio thread has just stopped.
        int expected = static_cast<int> (LoopState::Overdubbing);
        trackState.loopState.compare_exchange_strong (expected, static_cast<int> (LoopState::Playing),
                                                      std::memory_order_acq_rel, std::memory_order_acquire);
        trackState.discardOverdubRamp.store (true, std::memory_order_release);
    }
    // Playing stays Playing, Stopped stays Stopped (undo never starts playback).

    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        // Save current post-overdub state to redoBuf
        redoBuf.copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
        // Restore pre-overdub state from undoBuf
        loopBuf.copyFrom (0, 0, undoBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }
    if (ghosted)
        ghost.publish();

    ++contentRevision;
    // Pop overdub layer snapshot: keep only the base recording (index 0)
    if (layerSnapshots.size() > 1)
        layerSnapshots.resize (1);

    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (true,  std::memory_order_relaxed);
    trackState.layerCount.store (static_cast<int> (layerSnapshots.size()),
                                 std::memory_order_relaxed);
}

void LoopEngine::redoOverdub()
{
    const auto st = getState();
    if (! trackState.redoAvailable.load (std::memory_order_relaxed) || loopLengthSamples <= 0
        || (st != LoopState::Playing && st != LoopState::Stopped))
        return;                                  // no redo history / state can't take it

    const bool ghosted = captureGhostIfSounding();
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        // Restore post-overdub state from redoBuf
        loopBuf.copyFrom (0, 0, redoBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }
    if (ghosted)
        ghost.publish();

    // redoBuf == loopBuf at this point; snapshot from loopBuf
    captureOverdubLayerSnapshot();

    trackState.undoAvailable.store (true,  std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
    // State unchanged: redo never starts playback.
}

//==============================================================================
// Session save / load (M6) -- message thread.
bool LoopEngine::captureForSave (SaveSnapshot& out)
{
    out = {};
    const auto st = getState();
    if (st == LoopState::Recording)
        return false;
    if (loopLengthSamples <= 0 || st == LoopState::Empty || st == LoopState::Armed)
        return true;

    const auto len = static_cast<int> (loopLengthSamples);
    const bool wantUndo = trackState.undoAvailable.load (std::memory_order_relaxed);
    out.loop.resize (static_cast<size_t> (len));          // allocate BEFORE taking the lock
    if (wantUndo)
        out.undo.resize (static_cast<size_t> (len));

    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        // Same as startOverdub(): a just-closed loop may not have had its seam fades applied yet.
        if (seamFadesPending.exchange (false, std::memory_order_acq_rel))
            applySeamFades();
        std::copy (loopBuf.getReadPointer (0), loopBuf.getReadPointer (0) + len, out.loop.begin());
        if (wantUndo)
            std::copy (undoBuf.getReadPointer (0), undoBuf.getReadPointer (0) + len, out.undo.begin());
    }

    out.phaseOrigin = phaseOrigin.load (std::memory_order_relaxed) % loopLengthSamples;
    if (out.phaseOrigin < 0) out.phaseOrigin += loopLengthSamples;
    return true;
}

bool LoopEngine::installLoop (const float* loop, int64_t length, const float* undo, int64_t phaseOriginIn)
{
    if (loop == nullptr || length <= 0 || length > static_cast<int64_t> (loopBuf.getNumSamples())
        || getState() != LoopState::Empty)
        return false;

    const auto len = static_cast<int> (length);
    {
        // State is Empty, so the audio thread never reads loopBuf; the lock keeps this consistent
        // with every other message-thread copy.
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        loopBuf.copyFrom (0, 0, loop, len);
        if (undo != nullptr)
            undoBuf.copyFrom (0, 0, undo, len);
        seamFadesPending.store (false, std::memory_order_relaxed);
    }

    loopLengthSamples = length;
    recordedSamples   = length;
    usedSamples       = length;
    syncedRecording   = false;
    phaseOrigin.store (((phaseOriginIn % length) + length) % length, std::memory_order_relaxed);

    layerSnapshots.clear();
    if (undo != nullptr)
    {
        layerSnapshots.emplace_back (1, len);
        layerSnapshots.back().copyFrom (0, 0, undo, len);
    }
    layerSnapshots.emplace_back (1, len);
    layerSnapshots.back().copyFrom (0, 0, loop, len);
    ++contentRevision;

    trackState.loopLength.store    (length, std::memory_order_relaxed);
    trackState.playbackPos.store   (0,      std::memory_order_relaxed);
    trackState.recordPos.store     (length, std::memory_order_relaxed);
    trackState.undoAvailable.store (undo != nullptr, std::memory_order_relaxed);
    trackState.redoAvailable.store (false,  std::memory_order_relaxed);
    trackState.layerCount.store    (static_cast<int> (layerSnapshots.size()), std::memory_order_relaxed);
    trackState.pendingPlayPos.store (0, std::memory_order_relaxed);
    trackState.hasPendingPlayPos.store (true, std::memory_order_release);

    // Release store: everything above is visible to the audio thread once it sees Stopped.
    trackState.loopState.store (static_cast<int> (LoopState::Stopped), std::memory_order_release);
    return true;
}
