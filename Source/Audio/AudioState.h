#pragma once

#include <atomic>

enum class LatencyMeasureStatus : int
{
    Idle        = 0,
    Measuring   = 1,
    Measured    = 2,
    Timeout     = 3,
    Unavailable = 4
};

//==============================================================================
/**
    AudioState - Plain struct with atomic fields for device/monitoring-level
    audio-to-UI communication.

    Written by the audio callback on the real-time thread (single producer).
    Read by the UI/message thread (single consumer).

    Independent value fields use memory_order_relaxed (single-producer-single-consumer, no ordering
    dependencies between them). The one exception is prepareEpoch, bumped with release after
    loopsKeptOnPrepare is written.

    Per-track loop state (loopState, playbackPos, loopLength, etc.) has moved
    to TrackState. AudioState retains only device and monitoring-level fields.
*/
struct AudioState
{
    // Peak level from audio callback; read by UI for metering
    std::atomic<float> inputPeakLevel { 0.0f };

    // Monitor volume (0.0 - 1.0+); written by UI, read by audio callback
    std::atomic<float> monitorGain { 1.0f };

    // Input gain/trim; written by UI, read by audio callback
    std::atomic<float> inputGain { 1.0f };

    // Set by audio callback or error handler; cleared by UI via exchange(false)
    std::atomic<bool> glitchDetected { false };

    // Updated in audioDeviceAboutToStart
    std::atomic<double> currentSampleRate { 44100.0 };

    // Set by device callbacks when a sample-rate change invalidates existing loops;
    // cleared by UI via exchange(false) before it clears tracks on the message thread.
    std::atomic<bool> sampleRateChanged { false };

    // Bumped by AudioEngine::prepareAudio on every device (re)start. prepareAudio clears all loops (unless the
    // rate is unchanged, see loopsKeptOnPrepare) and the
    // master clock, so the UI compares this against its last-seen value and resets its own state.
    std::atomic<unsigned> prepareEpoch { 0 };
    // Set (before prepareEpoch is bumped) when that restart KEPT the finished loops (same sample rate: they are parked
    // Stopped at 0 and the master length survives); false = everything was cleared.
    std::atomic<bool> loopsKeptOnPrepare { false };

    // Computed from device properties: (inLatency + bufferSize + outLatency) / sampleRate * 1000
    std::atomic<double> roundTripLatencyMs { 0.0 };

    // Optional loopback latency measurement: UI sets request, audio callback publishes status/result
    std::atomic<bool> latencyMeasureRequested { false };
    std::atomic<int> latencyMeasureStatus { static_cast<int> (LatencyMeasureStatus::Idle) };
    std::atomic<int> measuredLatencySamples { -1 };

    // Latency the hosted tone chain adds (samples). Message thread publishes it (AudioEngine::refreshToneChainLatency);
    // the audio thread adds it to the loop compensation only while the chain is in the signal path (AUD-M7).
    std::atomic<int> toneChainLatencySamples { 0 };

    // True when an audio device is active and streaming
    std::atomic<bool> deviceConnected { false };

    // Non-copyable (atomics are not copyable)
    AudioState() = default;
    AudioState (const AudioState&) = delete;
    AudioState& operator= (const AudioState&) = delete;
};
