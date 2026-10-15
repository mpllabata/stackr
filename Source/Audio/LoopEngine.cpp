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
void LoopEngine::prepare (double sampleRate, int /*maxBufferSize*/)
{
    currentSampleRate = sampleRate;

    // Pre-allocate all buffers for the maximum loop duration.
    // setSize args: (numChannels, numSamples, keepExistingContent, clearExtraSpace, avoidReallocating)
    maxLoopSamples = static_cast<int64_t> (sampleRate * 60.0 * MAX_LOOP_MINUTES);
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

    declickSamples     = juce::jmax (1, juce::roundToInt (sampleRate * DECLICK_MS / 1000.0));
    overdubEnvelope    = 0.0f;
    lastProcessedState = LoopState::Empty;

    // Reset all loop-related atomics
    trackState.loopState.store   (static_cast<int> (LoopState::Empty), std::memory_order_relaxed);
    trackState.playbackPos.store (0, std::memory_order_relaxed);
    trackState.loopLength.store  (0, std::memory_order_relaxed);
    trackState.recordPos.store   (0, std::memory_order_relaxed);
    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
    trackState.layerCount.store  (0,     std::memory_order_relaxed);
    trackState.hasPendingPlayPos.store (false, std::memory_order_relaxed);
}

//==============================================================================
void LoopEngine::releaseResources()
{
    // Nothing to release -- buffers remain allocated for fast re-prepare.
    // The audio callback will not be called after this.
}

//==============================================================================
// REAL-TIME SAFE: zero alloc, zero locks (except SpinLock ScopedTryLockType)
void LoopEngine::processBlock (const float* input,
                               float* const* outputChannelData,
                               int           numOutputChannels,
                               int           numSamples,
                               float         inputGain,
                               float         playbackGain,
                               float         monitorGain)
{
    // Check for pending position update from message thread (resume/clear).
    // This must be checked before we use currentPlayPos.
    if (trackState.hasPendingPlayPos.load (std::memory_order_acquire))
    {
        currentPlayPos = trackState.pendingPlayPos.load (std::memory_order_relaxed);
        trackState.hasPendingPlayPos.store (false, std::memory_order_release);
    }

    // Try to acquire the buffer swap lock.
    // If message thread holds it (undo/redo in progress), we gracefully skip
    // the lock-protected section and play whatever is in loopBuf currently.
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

    // A recording just closed into a loop: fade its head and tail so the
    // wrap-around seam never jumps. Retried next block if undo/redo holds the lock.
    const bool recordingJustClosed = lastProcessedState == LoopState::Recording
                                     && (state == LoopState::Playing || state == LoopState::Overdubbing);
    if (recordingJustClosed && tryLock.isLocked())
        applySeamFades();
    if (! recordingJustClosed || tryLock.isLocked())
        lastProcessedState = state;

    // Get pointer to the live loop buffer's channel data (mono, channel 0)
    const float* loopData  = loopBuf.getReadPointer (0);
    float*       loopWrite = loopBuf.getWritePointer (0);

    switch (state)
    {
        //----------------------------------------------------------------------
        case LoopState::Recording:
        {
            overdubEnvelope = 0.0f;
            const int64_t remaining  = maxLoopSamples - recordedSamples;
            const int     writeCount = static_cast<int> (
                std::min (static_cast<int64_t> (numSamples), remaining));

            if (writeCount > 0 && input != nullptr)
            {
                // Copy input * inputGain into loopBuf at current record position
                juce::FloatVectorOperations::copyWithMultiply (
                    loopWrite + recordedSamples, input, inputGain, writeCount);
            }
            else if (writeCount > 0)
            {
                // No input: write silence into loopBuf for this region
                juce::FloatVectorOperations::clear (loopWrite + recordedSamples, writeCount);
            }

            recordedSamples += writeCount;
            trackState.recordPos.store (recordedSamples, std::memory_order_release);

            // Auto-stop at limit: transition to PLAYING without gap
            if (recordedSamples >= maxLoopSamples)
            {
                loopLengthSamples = recordedSamples;
                trackState.loopLength.store (loopLengthSamples, std::memory_order_relaxed);
                currentPlayPos = 0;
                trackState.playbackPos.store (0, std::memory_order_relaxed);
                // Release store on loopState ensures preceding stores are visible
                trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                            std::memory_order_release);
            }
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
            overdubEnvelope = 0.0f;
            // Output is already cleared by AudioEngine before calling processBlock.
            break;
        }
    }

    mixMonitorInput (input, outputChannelData, numOutputChannels, numSamples, monitorGain);

    // Peak metering moved to AudioEngine (done once, not per-track)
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
            mixOverdubInput (loopWrite + currentPlayPos, input != nullptr ? input + outOffset : nullptr,
                             chunk, inputGain, 1.0f);
        else if (overdubEnvelope > 0.0f && canWriteLoop)
            mixOverdubInput (loopWrite + currentPlayPos, input != nullptr ? input + outOffset : nullptr,
                             chunk, inputGain, 0.0f);

        for (int ch = 0; ch < numOutputChannels; ++ch)
        {
            if (outputChannelData[ch] != nullptr)
            {
                juce::FloatVectorOperations::addWithMultiply (
                    outputChannelData[ch] + outOffset,
                    loopData + currentPlayPos,
                    playbackGain,
                    chunk);
            }
        }

        currentPlayPos += chunk;
        outOffset      += chunk;
        remaining      -= chunk;

        if (currentPlayPos >= loopLengthSamples)
            currentPlayPos = 0;
    }

    trackState.playbackPos.store (currentPlayPos, std::memory_order_relaxed);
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
    const int64_t audibleEnd = std::min (recordedSamples, loopLengthSamples);
    const int fade = static_cast<int> (std::min<int64_t> (declickSamples, audibleEnd / 4));
    if (fade < 2)
        return;

    float* data = loopBuf.getWritePointer (0);
    for (int i = 0; i < fade; ++i)
    {
        const float g = static_cast<float> (i) / static_cast<float> (fade);
        data[i] *= g;
        data[audibleEnd - 1 - i] *= g;
    }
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
    const auto previousUsedSamples = std::max (usedSamples,
                                               std::max (loopLengthSamples, recordedSamples));

    // Clear only the previously used loop region; recording overwrites from sample 0.
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        clearBufferPrefix (loopBuf, previousUsedSamples);
    }

    // Override maxLoopSamples with the target length so processBlock auto-stops
    // at exactly targetLength samples (used for quantized multi-track recording).
    maxLoopSamples = targetLength;

    recordedSamples = 0;
    usedSamples = 0;
    layerSnapshots.clear();

    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
    trackState.layerCount.store    (0,     std::memory_order_relaxed);
    trackState.recordPos.store     (0,     std::memory_order_relaxed);

    // Release store ensures preceding relaxed stores are visible before state change
    trackState.loopState.store (static_cast<int> (LoopState::Recording),
                                std::memory_order_release);
}

void LoopEngine::stopRecordingAndPlay()
{
    loopLengthSamples = recordedSamples;
    usedSamples = std::max (loopLengthSamples, recordedSamples);

    // Store loopLength BEFORE loopState (correct ordering: audio thread reads loopLength
    // after seeing loopState == Playing)
    trackState.loopLength.store (loopLengthSamples, std::memory_order_relaxed);

    // Set playback to start from beginning
    currentPlayPos = 0;
    trackState.pendingPlayPos.store (0, std::memory_order_relaxed);
    trackState.hasPendingPlayPos.store (true, std::memory_order_release);

    // Release store on loopState ensures loopLength store is visible
    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);

    captureBaseLayerSnapshot();
}

void LoopEngine::stopRecordingQuantized (int64_t masterLength, int maxMultiplier)
{
    loopLengthSamples = masterLength * quantizedMultiplier (recordedSamples, masterLength, maxMultiplier);

    // Clamp to what we actually have buffer space for
    if (loopLengthSamples > static_cast<int64_t> (loopBuf.getNumSamples()))
        loopLengthSamples = static_cast<int64_t> (loopBuf.getNumSamples());

    // Zero-fill any gap between what was recorded and the quantized length
    if (recordedSamples < loopLengthSamples)
    {
        loopBuf.clear (0, static_cast<int> (recordedSamples),
                       static_cast<int> (loopLengthSamples - recordedSamples));
    }

    usedSamples = std::max (loopLengthSamples, recordedSamples);

    trackState.loopLength.store (loopLengthSamples, std::memory_order_relaxed);

    currentPlayPos = 0;
    trackState.pendingPlayPos.store (0, std::memory_order_relaxed);
    trackState.hasPendingPlayPos.store (true, std::memory_order_release);

    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);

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
    // Snapshot current loopBuf into undoBuf (message thread holds lock during copy)
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        undoBuf.copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    trackState.undoAvailable.store (true,  std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);

    trackState.loopState.store (static_cast<int> (LoopState::Overdubbing),
                                std::memory_order_release);
}

void LoopEngine::stopOverdub()
{
    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);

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

    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);
    trackState.discardOverdubRamp.store (true, std::memory_order_release);

    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        loopBuf.copyFrom (0, 0, undoBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    // layerSnapshots is untouched: the overdub layer is only captured by
    // stopOverdub(), and any older layer[1] already equals the restored loop.
    trackState.undoAvailable.store (false, std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
}

void LoopEngine::stop()
{
    trackState.loopState.store (static_cast<int> (LoopState::Stopped),
                                std::memory_order_release);
}

void LoopEngine::resume()
{
    if (stopBehavior == StopBehavior::ResetToStart)
    {
        // Signal audio thread to reset position to start
        trackState.pendingPlayPos.store (0, std::memory_order_relaxed);
        trackState.hasPendingPlayPos.store (true, std::memory_order_release);
    }
    // If ResumeFromPosition, currentPlayPos is unchanged -- audio thread continues from where it left off

    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);
}

void LoopEngine::clear()
{
    const auto previousUsedSamples = std::max (usedSamples,
                                               std::max (loopLengthSamples, recordedSamples));

    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        clearBufferPrefix (loopBuf, previousUsedSamples);
        clearBufferPrefix (undoBuf, previousUsedSamples);
        clearBufferPrefix (redoBuf, previousUsedSamples);
    }

    layerSnapshots.clear();

    loopLengthSamples = 0;
    recordedSamples   = 0;
    usedSamples       = 0;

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
    const bool wasOverdubbing = getState() == LoopState::Overdubbing;
    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);
    if (wasOverdubbing)
        trackState.discardOverdubRamp.store (true, std::memory_order_release);

    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        // Save current post-overdub state to redoBuf
        redoBuf.copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
        // Restore pre-overdub state from undoBuf
        loopBuf.copyFrom (0, 0, undoBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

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
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        // Restore post-overdub state from redoBuf
        loopBuf.copyFrom (0, 0, redoBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    // redoBuf == loopBuf at this point; snapshot from loopBuf
    captureOverdubLayerSnapshot();

    trackState.undoAvailable.store (true,  std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);

    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);
}
