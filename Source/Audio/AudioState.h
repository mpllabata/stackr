#pragma once

#include <atomic>

//==============================================================================
/**
    AudioState - Plain struct with atomic fields for thread-safe audio-to-UI
    communication.

    Written by the audio callback on the real-time thread (single producer).
    Read by the UI/message thread (single consumer).

    All atomics use memory_order_relaxed: single-producer-single-consumer with
    no ordering dependencies between fields.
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

    // =========================================================================
    // Loop engine state

    // Loop engine state (written by message thread via LoopEngine API; read by audio thread)
    std::atomic<int> loopState { 0 };           // cast to LoopState enum

    // Playback position in samples (written by audio thread; read by UI for progress bar)
    std::atomic<int64_t> playbackPos { 0 };

    // Loop length in samples (written by message thread when recording stops; read by audio thread)
    std::atomic<int64_t> loopLength { 0 };

    // Recording position in samples (written by audio thread during recording; read by UI for waveform)
    std::atomic<int64_t> recordPos { 0 };

    // Flags for UI: has undo available, has redo available
    std::atomic<bool> undoAvailable { false };
    std::atomic<bool> redoAvailable { false };

    // Layer count for UI (written by message thread; read by UI)
    std::atomic<int> layerCount { 0 };

    // Pending playback position (message thread writes; audio thread adopts on next callback)
    std::atomic<int64_t> pendingPlayPos { 0 };
    std::atomic<bool> hasPendingPlayPos { false };

    // Non-copyable (atomics are not copyable)
    AudioState() = default;
    AudioState (const AudioState&) = delete;
    AudioState& operator= (const AudioState&) = delete;
};
