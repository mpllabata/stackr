#pragma once
#include "TempoGrid.h"

#include <cstdint>
#include <vector>

//==============================================================================
/**
    Metronome - synthesised click voice (M8). No sample files.

    `prepare()` (message thread / device start, may allocate) renders two short decaying-sine bursts:
    a higher, louder ACCENT for beat 1 and a normal one for the other beats. `render()` (audio
    thread) only schedules them on the tempo lattice and ADDS them into the caller's OUTPUT buffers:
    it never sees the input, so a click can never reach a recording. A click that is still ringing
    when a block ends continues in the next block.
*/
class Metronome
{
public:
    static constexpr double CLICK_MS = 35.0;

    /** Allocates the two click buffers. Call while the audio callback is not running. */
    void prepare (double sampleRate);

    /** RT-safe. Adds clicks for the beats in lattice positions [base, base + n) to channels
        [0, numChannels) of `out` (null channels skipped). `hasBase` false = no new clicks, only the
        tail of a click already ringing. `gain` is the linear click gain (level curve applied by the caller). */
    void render (float* const* out, int numChannels, int n,
                 bool hasBase, int64_t base, const tempo::GridShape& shape, float gain) noexcept;

    /** Cut a ringing click (e.g. device restart). */
    void reset() noexcept { current = nullptr; pos = 0; len = 0; }

    /** Gain curve for the 0..1 level control. */
    static float levelToGain (float level) noexcept
    {
        const float l = level < 0.0f ? 0.0f : (level > 1.0f ? 1.0f : level);
        return l * l * 0.8f;
    }

private:
    std::vector<float> accentBuf, normalBuf;
    const float* current = nullptr;
    int pos = 0;
    int len = 0;
};
