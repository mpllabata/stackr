#include "LoopEngine.h"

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
                               float         monitorGain)
{
    // Acquire current state with acquire semantics so all preceding message-thread
    // stores (loopLength, pendingPlayPos, etc.) are visible.
    const auto state = static_cast<LoopState> (
        trackState.loopState.load (std::memory_order_acquire));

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

    // Get pointer to the live loop buffer's channel data (mono, channel 0)
    const float* loopData  = loopBuf.getReadPointer (0);
    float*       loopWrite = loopBuf.getWritePointer (0);

    switch (state)
    {
        //----------------------------------------------------------------------
        case LoopState::Recording:
        {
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

            // Monitor: ADD input through to all output channels (multi-track safe)
            if (input != nullptr)
            {
                for (int ch = 0; ch < numOutputChannels; ++ch)
                {
                    if (outputChannelData[ch] != nullptr)
                    {
                        juce::FloatVectorOperations::addWithMultiply (
                            outputChannelData[ch], input, monitorGain, numSamples);
                    }
                }
            }
            break;
        }

        //----------------------------------------------------------------------
        case LoopState::Playing:
        {
            if (loopLengthSamples > 0)
            {
                // Handle wrap-around within the block
                int remaining = numSamples;
                int outOffset = 0;

                while (remaining > 0)
                {
                    const int64_t samplesUntilWrap = loopLengthSamples - currentPlayPos;
                    const int     chunk = static_cast<int> (
                        std::min (static_cast<int64_t> (remaining), samplesUntilWrap));

                    // Mix loop into each output channel
                    for (int ch = 0; ch < numOutputChannels; ++ch)
                    {
                        if (outputChannelData[ch] != nullptr)
                        {
                            juce::FloatVectorOperations::add (
                                outputChannelData[ch] + outOffset,
                                loopData + currentPlayPos,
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

            // Monitor: add input * monitorGain onto output
            if (input != nullptr)
            {
                for (int ch = 0; ch < numOutputChannels; ++ch)
                {
                    if (outputChannelData[ch] != nullptr)
                    {
                        juce::FloatVectorOperations::addWithMultiply (
                            outputChannelData[ch], input, monitorGain, numSamples);
                    }
                }
            }
            break;
        }

        //----------------------------------------------------------------------
        case LoopState::Overdubbing:
        {
            if (loopLengthSamples > 0)
            {
                // Handle wrap-around within the block
                int remaining = numSamples;
                int outOffset = 0;

                while (remaining > 0)
                {
                    const int64_t samplesUntilWrap = loopLengthSamples - currentPlayPos;
                    const int     chunk = static_cast<int> (
                        std::min (static_cast<int64_t> (remaining), samplesUntilWrap));

                    // Mix input * inputGain additively INTO loopBuf
                    if (input != nullptr)
                    {
                        for (int i = 0; i < chunk; ++i)
                        {
                            loopWrite[currentPlayPos + i] += input[outOffset + i] * inputGain;
                        }
                    }

                    // Output = loop contents (now includes overdub)
                    for (int ch = 0; ch < numOutputChannels; ++ch)
                    {
                        if (outputChannelData[ch] != nullptr)
                        {
                            juce::FloatVectorOperations::add (
                                outputChannelData[ch] + outOffset,
                                loopData + currentPlayPos,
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

            // Monitor: add input * monitorGain onto output
            if (input != nullptr)
            {
                for (int ch = 0; ch < numOutputChannels; ++ch)
                {
                    if (outputChannelData[ch] != nullptr)
                    {
                        juce::FloatVectorOperations::addWithMultiply (
                            outputChannelData[ch], input, monitorGain, numSamples);
                    }
                }
            }
            break;
        }

        //----------------------------------------------------------------------
        case LoopState::Empty:
        case LoopState::Stopped:
        default:
        {
            // Output is already cleared by AudioEngine before calling processBlock.
            // Monitor: ADD input through to all output channels (multi-track safe)
            if (input != nullptr)
            {
                for (int ch = 0; ch < numOutputChannels; ++ch)
                {
                    if (outputChannelData[ch] != nullptr)
                    {
                        juce::FloatVectorOperations::addWithMultiply (
                            outputChannelData[ch], input, monitorGain, numSamples);
                    }
                }
            }
            break;
        }
    }

    // Peak metering moved to AudioEngine (done once, not per-track)
}

//==============================================================================
// --- State transitions (ALL called from message thread) ---

LoopState LoopEngine::getState() const
{
    return static_cast<LoopState> (trackState.loopState.load (std::memory_order_acquire));
}

void LoopEngine::startRecording()
{
    const auto previousUsedSamples = std::max (usedSamples,
                                               std::max (loopLengthSamples, recordedSamples));

    // Clear only the previously used loop region; recording overwrites from sample 0.
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        clearBufferPrefix (loopBuf, previousUsedSamples);
    }

    // Reset maxLoopSamples to default 5-minute limit
    maxLoopSamples = static_cast<int64_t> (currentSampleRate * 60.0 * MAX_LOOP_MINUTES);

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

    // Capture base layer snapshot (message thread only -- safe to allocate here)
    if (loopLengthSamples > 0)
    {
        layerSnapshots.resize (1);
        layerSnapshots[0].setSize (1, static_cast<int> (loopLengthSamples), false, true, false);
        layerSnapshots[0].copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    trackState.layerCount.store (static_cast<int> (layerSnapshots.size()),
                                 std::memory_order_relaxed);
}

void LoopEngine::stopRecordingQuantized (int64_t masterLength, int maxMultiplier)
{
    // Snap recordedSamples to nearest multiple of masterLength (round up, min 1x)
    int64_t multiplier = (recordedSamples + masterLength - 1) / masterLength; // ceil division
    if (multiplier < 1) multiplier = 1;
    if (multiplier > maxMultiplier) multiplier = maxMultiplier;

    loopLengthSamples = masterLength * multiplier;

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

    // Capture base layer snapshot
    if (loopLengthSamples > 0)
    {
        layerSnapshots.resize (1);
        layerSnapshots[0].setSize (1, static_cast<int> (loopLengthSamples), false, true, false);
        layerSnapshots[0].copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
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

    // Capture overdub layer snapshot (message thread only -- safe to allocate here)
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

    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);
}

void LoopEngine::redoOverdub()
{
    {
        juce::SpinLock::ScopedLockType lock (bufferSwapLock);
        // Restore post-overdub state from redoBuf
        loopBuf.copyFrom (0, 0, redoBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    // Restore overdub layer snapshot from loopBuf (which now equals redoBuf)
    if (loopLengthSamples > 0)
    {
        if (static_cast<int> (layerSnapshots.size()) < 2)
            layerSnapshots.push_back (juce::AudioBuffer<float>());

        layerSnapshots[1].setSize (1, static_cast<int> (loopLengthSamples), false, true, false);
        // redoBuf == loopBuf at this point; snapshot from loopBuf
        layerSnapshots[1].copyFrom (0, 0, loopBuf, 0, 0, static_cast<int> (loopLengthSamples));
    }

    trackState.undoAvailable.store (true,  std::memory_order_relaxed);
    trackState.redoAvailable.store (false, std::memory_order_relaxed);
    trackState.layerCount.store (static_cast<int> (layerSnapshots.size()),
                                 std::memory_order_relaxed);

    trackState.loopState.store (static_cast<int> (LoopState::Playing),
                                std::memory_order_release);
}
