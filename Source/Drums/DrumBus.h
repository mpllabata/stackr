#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cstdint>

namespace drums
{
//==============================================================================
/**
    DrumBus -- the drum mix, processed AFTER the drum source (the built-in sampler, or a hosted drum plugin):

        low cut -> tone (low shelf / high shelf / presence) -> glue compressor
                   + parallel "punch" compressor  + room reverb send  -> master level -> soft clip

    Three macros (0..1) drive it: room, punch, tone (0 dark, 0.5 neutral, 1 bright), plus the master level.
    Everything is allocated in prepare(); process() does no allocation, locking or I/O, works in fixed chunks,
    smooths every macro (no zipper noise), keeps filter state in double and flushes denormals. The output is
    finite and never exceeds +/-1 whatever comes in. Audio thread only, except prepare().
*/
class DrumBus
{
public:
    struct Macros
    {
        float room = 0.25f;
        float punch = 0.30f;
        float tone = 0.50f;
        float level = 0.84f;       ///< linear master gain
    };

    DrumBus();

    /** Not on the audio thread. */
    void prepare (double sampleRate);
    void reset() noexcept;

    /** Audio thread: new macro targets (smoothed towards inside process()). */
    void setMacros (const Macros& m) noexcept;
    /** Audio thread: jump to the targets (device start, tests). */
    void snapToTargets() noexcept;

    /** In place, stereo. `n` may be any size. */
    void process (float* l, float* r, int n) noexcept;

    /** Soft clip: transparent up to 0.8, then a tanh knee that approaches (never exceeds) 1.0. */
    static float softClip (float x) noexcept;

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z1[2] { 0, 0 }, z2[2] { 0, 0 };
        float run (int ch, float x) noexcept
        {
            const double in = (double) x;
            const double y = b0 * in + z1[ch];
            z1[ch] = b1 * in - a1 * y + z2[ch];
            z2[ch] = b2 * in - a2 * y;
            return (float) y;
        }
        void clear() noexcept { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
        void flush() noexcept
        {
            for (int c = 0; c < 2; ++c)
            {
                if (std::abs (z1[c]) < 1e-30) z1[c] = 0;
                if (std::abs (z2[c]) < 1e-30) z2[c] = 0;
            }
        }
    };
    struct Compressor
    {
        float threshold = 0.16f, ratio = 2.0f, kneeDb = 6.0f, attackMs = 20, releaseMs = 150, makeup = 1.0f;
        float thresholdDb = -16.0f;      ///< set by configure() (no log in the sample loop)
        float attackCoef = 0, releaseCoef = 0, env = 0;
        void configure (double sr) noexcept;
        /** Stereo-linked peak detector; returns the gain to apply. */
        float gainFor (float peak) noexcept;
    };

    static constexpr int kChunk = 256;

    void updateTone() noexcept;

    double sr = 44100.0;
    Macros target, cur;
    bool toneDirty = true;
    float appliedTone = -1.0f;

    Biquad lowCut, lowShelf, highShelf, presence;
    Compressor glue, punchComp;
    juce::Reverb reverb;
    std::array<float, kChunk> wetL {}, wetR {};
    std::array<float, kChunk> parL {}, parR {};
    int64_t quietSamples = 0;       ///< samples since the input was last non-silent (tail gate)
    int64_t tailSamples = 0;        ///< how long the reverb / compressors keep ringing after the input stops
    float smoothCoefPerSample = 0;
    bool idle = true;
};
} // namespace drums
