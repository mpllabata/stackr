#pragma once

#include <atomic>

//==============================================================================
/**
    AudioState - Plain struct with atomic fields for device/monitoring-level
    audio-to-UI communication.

    Written by the audio callback on the real-time thread (single producer).
    Read by the UI/message thread (single consumer).

    All atomics use memory_order_relaxed: single-producer-single-consumer with
    no ordering dependencies between fields.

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

    // Updated in audioDeviceAboutToStart
    std::atomic<int> currentBufferSize { 128 };

    // Computed from device properties: (inLatency + bufferSize + outLatency) / sampleRate * 1000
    std::atomic<double> roundTripLatencyMs { 0.0 };

    // True when an audio device is active and streaming
    std::atomic<bool> deviceConnected { false };

    // Non-copyable (atomics are not copyable)
    AudioState() = default;
    AudioState (const AudioState&) = delete;
    AudioState& operator= (const AudioState&) = delete;
};
