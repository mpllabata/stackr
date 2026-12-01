#pragma once
#include <algorithm>
#include <cstdint>

//==============================================================================
/**
    RcSync - pure, allocation-free math for Boss RC-style loop phase alignment.

    The "master timeline" is a sample clock owned by AudioEngine (audio thread).
    It runs while any track is playing/overdubbing/recording and is held at 0
    otherwise. `masterLength` is the length of the first loop; every later loop
    is a multiple of it, so `clock % masterLength` is the position inside the
    master bar. Nothing here touches atomics, JUCE or the heap.
*/
struct MasterTimeline
{
    int64_t masterLength = 0;        ///< 0 = no master loop yet (free recording)
    int64_t clock = 0;               ///< samples since the timeline started, at the START of this block
    bool    running = false;         ///< false = nothing is playing; clock is parked at 0
    int64_t compensationSamples = 0; ///< round-trip latency to shift a synced recording start by
    int64_t overdubShift = 0;        ///< same latency (incl. tone-chain latency), always published: an overdub writes this far behind the playhead (AUD-M3)
    int64_t forcedStartIn = -1;      ///< >= 0: a count-in is running; an Armed track starts exactly this many samples after the START of this block (M8)

    bool isActive() const noexcept { return masterLength > 0; }
};

namespace rcsync
{
constexpr double GRACE_MS    = 80.0;  ///< a press this soon AFTER a boundary still starts at that boundary
constexpr double MAX_COMP_MS = 40.0;  ///< cap on latency compensation (a bad estimate must not wreck timing)

inline int64_t phaseOf (int64_t clock, int64_t masterLength) noexcept
{
    return masterLength > 0 ? clock % masterLength : 0;
}

/** Samples from `clock` to the next master boundary (0 when exactly on one). */
inline int64_t samplesToNextBoundary (int64_t clock, int64_t masterLength) noexcept
{
    if (masterLength <= 0)
        return 0;
    const auto phase = phaseOf (clock, masterLength);
    return phase == 0 ? 0 : masterLength - phase;
}

inline int64_t graceSamples (double sampleRate) noexcept
{
    return static_cast<int64_t> (sampleRate * GRACE_MS / 1000.0);
}

/** Latency to compensate: a loopback measurement if there is one, else the device estimate, plus the latency of the
    hosted tone chain while it is in the signal path (AUD-M7: the loopback measures the raw input, the plugin delays the
    recorded signal on top of that). Each component is clamped to [0, MAX_COMP_MS] SEPARATELY, so a huge plugin latency
    never swallows the device part (and a bad device estimate never swallows the plugin part). */
inline int64_t compensationSamples (int64_t measuredSamples, double estimatedMs, double sampleRate,
                                    int64_t pluginLatencySamples = 0) noexcept
{
    const auto device = measuredSamples > 0 ? measuredSamples
                                            : static_cast<int64_t> (estimatedMs * sampleRate / 1000.0);
    const auto cap = static_cast<int64_t> (sampleRate * MAX_COMP_MS / 1000.0);
    return std::clamp<int64_t> (device, 0, cap) + std::clamp<int64_t> (pluginLatencySamples, 0, cap);
}

/** Where a queued record start lands, in samples relative to the START of the
    block in which the arm is first seen. Negative = the start is already in
    the past, so that many samples must be backfilled from the input history.

    - No master / timeline not running: start immediately (0).
    - Press within GRACE after a boundary and enough history: start at that
      (past) boundary, i.e. `comp - phase`.
    - Otherwise: the next boundary, plus compensation. A recording shifted by
      the round-trip latency lines the player's *heard-on-the-beat* notes up
      with the timeline. */
inline int64_t planStart (const MasterTimeline& tl, int64_t grace, int64_t historyAvailable) noexcept
{
    if (! tl.isActive() || ! tl.running)
        return 0;

    const auto phase = phaseOf (tl.clock, tl.masterLength);

    if (phase > 0 && phase <= grace)
    {
        const auto startIn = tl.compensationSamples - phase;
        if (startIn >= 0 || -startIn <= historyAvailable)
            return startIn;
    }

    return samplesToNextBoundary (tl.clock, tl.masterLength) + tl.compensationSamples;
}

/** Playhead of a loop on the timeline: loop index i plays at clock == origin + i
    (mod loopLength). `origin` is the NOMINAL master boundary the recording was
    queued for (not boundary + latency compensation); free/master loops use 0.
    Used for the first block after a synced recording closes and for resume, so
    both agree even for 2x/4x loops that started on an odd master cycle. */
inline int64_t phasedPlayPos (int64_t clock, int64_t origin, int64_t loopLength) noexcept
{
    if (loopLength <= 0)
        return 0;
    const auto p = (clock - origin) % loopLength;
    return p < 0 ? p + loopLength : p;
}

/** Nominal boundary clock a start plan refers to (see planStart). */
inline int64_t nominalBoundary (const MasterTimeline& tl, int64_t startIn) noexcept
{
    return (tl.isActive() && tl.running) ? tl.clock + startIn - tl.compensationSamples
                                         : tl.clock + startIn;
}
}
