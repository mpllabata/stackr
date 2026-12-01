#pragma once

#include <atomic>

//==============================================================================
/**
    TrackState - Per-track atomic communication struct for multi-track looping.

    Written by the audio callback on the real-time thread (audio -> UI fields).
    Written by the message thread (UI -> audio fields).

    Independent value fields use memory_order_relaxed. Fields that publish or hand off other data use
    acquire/release: loopState (state transitions), hasPendingPlayPos, armSerial and the align* fields,
    discardOverdubRamp, holdArm and overdubEndedByAudio.

    One TrackState instance per track. AudioEngine holds an array of NUM_TRACKS.
*/
struct TrackState
{
    // =========================================================================
    // Message thread -> audio thread

    // Per-track volume scalar (0.0 - 1.0+); written by UI, read by audio callback
    std::atomic<float> volume { 1.0f };

    // Mute flag; if true, track output is routed to scratch buffer (not main output)
    std::atomic<bool> muted { false };

    // Solo flag; if any track is soloed, only soloed tracks contribute to output
    std::atomic<bool> soloed { false };

    // =========================================================================
    // Audio thread -> UI

    // Loop engine state: written by the message thread via the LoopEngine API (and by the audio thread
    // for audio-side transitions such as an armed start firing); read by both. acquire/release.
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

    // Message thread -> audio thread: "an overdub was just cancelled, drop the
    // punch-out ramp" (LoopEngine::cancelOverdub). Stops the ramp from writing a
    // few ms of live input into the buffer that was just restored.
    std::atomic<bool> discardOverdubRamp { false };

    // Message thread -> audio thread (RC sync, see RcSync.h).
    // armSerial bumps on every queued record start so the audio thread resolves it exactly once.
    std::atomic<int>  armSerial { 0 };
    // How the Armed start is planned (set BEFORE armSerial bumps): 0 = next master boundary (RC sync),
    // 1 = at the press (record press that switches an exclusive group instantly), 2 = at the press and the
    // master clock restarts at the recording's start (when nothing else - no Free track, no drums - plays).
    std::atomic<int>  armMode { 0 };
    // Set when a synced (queued-start) recording closes: audio thread sets the playhead to
    // recordedSamples % loopLength instead of 0, keeping the loop on the master timeline.
    std::atomic<bool> alignAfterRecord { false };
    // Count-in (M8). Set BEFORE arming: the Armed track waits (does not plan its start) until the audio
    // engine releases it by clearing this flag at the start of the count-in.
    std::atomic<bool> holdArm { false };
    // Set when a first loop in Set-tempo mode closes (stopRecordingToGrid): the audio thread sets the
    // playhead to recordedSamples % loopLength (its own exact sample count) instead of 0.
    std::atomic<bool> alignToRecorded { false };
    // Set by resume(): audio thread rejoins the master timeline (clock % loopLength).
    std::atomic<bool> alignOnResume { false };

    // Audio thread -> message thread (sections): a section switch ended this track's overdub on the
    // audio thread; the message thread should refresh the layer snapshot and clear the flag.
    std::atomic<bool> overdubEndedByAudio { false };

    // Layer count for UI (written by message thread; read by UI)
    std::atomic<int> layerCount { 0 };

    // =========================================================================
    // Pending position handoff (message thread writes; audio thread adopts on next callback)

    std::atomic<int64_t> pendingPlayPos { 0 };
    std::atomic<bool> hasPendingPlayPos { false };

    // Non-copyable (atomics are not copyable)
    TrackState() = default;
    TrackState (const TrackState&) = delete;
    TrackState& operator= (const TrackState&) = delete;
};
