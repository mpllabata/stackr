#pragma once
#include "TempoGrid.h"

#include <atomic>
#include <cstdint>

//==============================================================================
/**
    TempoControl - the atomics shared between the message thread and the audio thread for the
    tempo grid, metronome and count-in (M8). Owned by AudioEngine.

    Message -> audio: `shape` (packed GridShape, ONE word so it can never tear), `metronomeOn`,
    `clickLevel`, `idleResetSerial` (restart the free-running click), and the count-in request
    (`countInTrack`/`countInBars` are written before `countInSerial` is bumped with release).
    Audio -> message: `displayPos` (lattice position at the end of the last block, kNoPos = none).
*/
struct TempoControl
{
    static constexpr int64_t kNoPos = INT64_MIN;

    std::atomic<uint64_t> shape { 0 };
    std::atomic<bool>     metronomeOn { false };
    std::atomic<float>    clickLevel { 0.6f };
    std::atomic<int>      idleResetSerial { 0 };

    std::atomic<int> countInTrack { 0 };
    std::atomic<int> countInBars { 0 };       ///< 0 = cancel
    std::atomic<int> countInSerial { 0 };

    std::atomic<int64_t> displayPos { kNoPos };

    void publishShape (const tempo::GridShape& s) noexcept { shape.store (tempo::packShape (s), std::memory_order_release); }
    tempo::GridShape loadShape() const noexcept { return tempo::unpackShape (shape.load (std::memory_order_acquire)); }

    /** Start (bars > 0) or cancel (bars == 0) a count-in that releases `track`'s armed recording.
        Call AFTER the track is armed (LoopEngine::armRecordingForCountIn). */
    void requestCountIn (int track, int bars) noexcept
    {
        countInTrack.store (track, std::memory_order_relaxed);
        countInBars.store (bars, std::memory_order_relaxed);
        countInSerial.fetch_add (1, std::memory_order_release);
    }

    TempoControl() = default;
    TempoControl (const TempoControl&) = delete;
    TempoControl& operator= (const TempoControl&) = delete;
};
