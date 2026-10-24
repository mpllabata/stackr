#pragma once
// Pure motion helpers for the deck UI (no JUCE): easing, timed animated values and the playhead
// interpolator. Everything here is driven by the display-refresh clock (juce::VBlankAttachment) --
// never by a Timer -- and is allocation free after construction.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace miggy::deck
{

/** The display-refresh time of the frame being prepared (seconds). Written by the PlayView's VBlankAttachment,
    read by anything that starts an animation outside a frame callback, so all motion shares one time base. */
struct FrameClock
{
    static double now() noexcept { return current; }
    static void set (double t) noexcept { current = t; }
    inline static double current = 0.0;
};

inline float easeOutCubic (float t) noexcept
{
    t = std::clamp (t, 0.0f, 1.0f);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

/** A float that glides to a target over `durationSec` (ease-out). Time comes from the caller's frame clock. */
class AnimatedValue
{
public:
    explicit AnimatedValue (float initial = 0.0f) noexcept : from (initial), to (initial), cur (initial) {}

    /** Jump without animating. */
    void snap (float v) noexcept { from = to = cur = v; running = false; }

    /** Start (or retarget) a glide. Retargeting continues from the current value, so it never jumps. */
    void setTarget (float target, double nowSec, double durationSec = 0.15) noexcept
    {
        if (target == to)
            return;
        from = cur;
        to = target;
        t0 = nowSec;
        dur = durationSec;
        running = durationSec > 0.0;
        if (! running)
            cur = target;
    }

    /** Advance to `nowSec`; returns true when the value changed this call. */
    bool update (double nowSec) noexcept
    {
        if (! running)
            return false;
        const float k = (float) ((nowSec - t0) / dur);
        if (k >= 1.0f)
        {
            cur = to;
            running = false;
            return true;
        }
        cur = from + (to - from) * easeOutCubic (k);
        return true;
    }

    float value() const noexcept { return cur; }
    float target() const noexcept { return to; }
    bool isRunning() const noexcept { return running; }

private:
    float from, to, cur;
    double t0 = 0.0, dur = 0.15;
    bool running = false;
};

/** 0..1..0 triangle-smoothed pulse (sin based) at `hz`. */
inline float pulse01 (double nowSec, double hz) noexcept
{
    return 0.5f + 0.5f * (float) std::sin (nowSec * hz * 6.283185307179586);
}

//==============================================================================
/** Smooth playhead position from the audio thread's block-quantised position.

    The audio thread publishes `playbackPos` once per audio block (a relaxed atomic) so, read directly, a
    playhead would step in block-sized jumps and beat against the display refresh. Instead the UI runs a
    tiny phase-locked loop: every frame the position is advanced by (frame dt * sampleRate) and, ONLY when a
    NEW observation arrived, pulled toward it with a first-order filter. Jitter from block size and frame
    timing is thereby averaged out while the long-term rate is locked to the audio clock.

    `length > 0` wraps positions into [0, length); `length == 0` means unbounded (recording).
    No allocation, no locks, no JUCE.                                                                   */
class PositionInterpolator
{
public:
    void reset() noexcept { valid = false; }

    /** @param observed   latest position read from the atomic (samples)
        @param length     loop length in samples (0 = unbounded)
        @param sampleRate audio sample rate
        @param nowSec     display-refresh timestamp, seconds, monotonic
        @param advancing  false while the transport is not moving (position is snapped, never extrapolated)
        @return           smoothed position in samples                                              */
    double update (std::int64_t observed, std::int64_t length, double sampleRate, double nowSec, bool advancing) noexcept
    {
        const double len = (double) length;
        if (! valid || ! advancing || length != lastLength || std::abs (nowSec - lastNow) > 0.5)
        {
            phase = (double) observed;
            lastObserved = observed;
            lastNow = nowSec;
            lastLength = length;
            valid = true;
            return phase;
        }

        const double dt = std::max (0.0, nowSec - lastNow);
        lastNow = nowSec;
        phase += dt * sampleRate;
        if (length > 0)
            phase = wrap (phase, len);

        if (observed != lastObserved)
        {
            lastObserved = observed;
            double err = (double) observed - phase;
            if (length > 0)
            {
                if (err > len * 0.5) err -= len;
                else if (err < -len * 0.5) err += len;
            }

            if (std::abs (err) > 0.25 * sampleRate)      // seek / restart: follow immediately
                phase = (double) observed;
            else
                phase += err * kGain;
            if (length > 0)
                phase = wrap (phase, len);
        }
        return phase;
    }

    /** Correction applied per new observation (0..1). ~0.25 settles within a few blocks without visible wobble. */
    static constexpr double kGain = 0.25;

private:
    static double wrap (double v, double len) noexcept
    {
        v = std::fmod (v, len);
        return v < 0.0 ? v + len : v;
    }

    bool valid = false;
    double phase = 0.0, lastNow = 0.0;
    std::int64_t lastObserved = 0, lastLength = 0;
};

} // namespace miggy::deck
