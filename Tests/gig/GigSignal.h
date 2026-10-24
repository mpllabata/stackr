// Synthetic "guitar" for the virtual gig harness: deterministic, stateful, one sample at a time.
//  - Phrase(id): a plucked note every 187 ms, pitches picked from a set that depends on the phrase id, so
//    each recorded loop is identifiable by ear / by its spectrum. Notes ring (decay 250 ms), up to 8 overlap.
//  - Silence: exact zero (plus a -80 dB dither so "silence" is not literally digital zero).
//  - Noise: low-passed noise (bounded slope, so the click detector's bound stays meaningful).
//  - pluck(): one explicit marker note (used to check that a loop's downbeat lines up with the master bar).
// Highest partial is ~650 Hz, well below the metronome click (1200 / 1800 Hz), so the "click leaked into a
// recorded buffer" detector can look for those frequencies.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gig
{
constexpr double SR = 48000.0;
constexpr double kTwoPi = 6.283185307179586;

class Guitar
{
public:
    enum class Mode { Silence, Phrase, Noise };

    void setPhrase (int id)
    {
        mode = Mode::Phrase;
        phrase = id;
        noteIdx = 0;
        sinceNote = kNoteGap - 1;   // first note on the very next sample
    }
    void silence() { mode = Mode::Silence; }
    void noise()   { mode = Mode::Noise; }
    Mode getMode() const { return mode; }
    int  getPhrase() const { return phrase; }

    /** Explicit note (marker). Same envelope as a phrase note. */
    void pluck (double freq, float amp)
    {
        auto& v = voices[nextVoice];
        nextVoice = (nextVoice + 1) % kVoices;
        v.on = true; v.c = 1.0; v.s = 0.0; v.age = 0; v.amp = amp; v.env = 1.0;
        v.cw = std::cos (kTwoPi * freq / SR); v.sw = std::sin (kTwoPi * freq / SR);
    }

    float next()
    {
        if (mode == Mode::Phrase && ++sinceNote >= kNoteGap)
        {
            sinceNote = 0;
            static const double base[6]   = { 110.0, 130.8, 146.8, 164.8, 196.0, 123.5 };
            static const double ratio[4]  = { 1.0, 1.25, 1.5, 1.667 };
            pluck (base[(unsigned) phrase % 6u] * ratio[(unsigned) noteIdx % 4u] * (1.0 + 0.5 * (double) ((unsigned) phrase / 6u % 2u)),
                   0.22f);
            ++noteIdx;
        }

        float s = 0.0f;
        for (auto& v : voices)
        {
            if (! v.on) continue;
            const double env = std::min (1.0, (double) (v.age + 1) / 144.0) * v.env;   // 3 ms attack: no hard step
            s += (float) (v.amp * env * (v.s + 0.8 * v.s * v.c));                      // sin(x) + 0.4 sin(2x)
            const double c2 = v.c * v.cw - v.s * v.sw;                                 // rotate the oscillator
            v.s = v.s * v.cw + v.c * v.sw;
            v.c = c2;
            v.env *= kDecay;                                                           // tau = 250 ms
            if (++v.age > (int64_t) (1.6 * SR)) v.on = false;
        }

        if (mode == Mode::Noise)
        {
            lp += 0.02f * (0.5f * rnd() - lp);
            s += lp;
        }
        return s + 1e-4f * rnd();
    }

    /** Largest |s[i] - s[i-1]| the generator can produce over a long mixed run (phrases, noise, markers, silence).
        This is the bound the click detector scales from. Computed once. */
    static float maxStep()
    {
        static const float m = []
        {
            Guitar g;
            float last = 0.0f, mx = 0.0f;
            const int total = (int) (24.0 * SR);
            for (int i = 0; i < total; ++i)
            {
                if (i % (int) (4 * SR) == 0)
                {
                    const int k = i / (int) (4 * SR);
                    if (k % 5 == 3)      g.noise();
                    else if (k % 5 == 4) g.silence();
                    else                 g.setPhrase (k);
                }
                if (i % (int) (3.1 * SR) == 0) g.pluck (440.0, 0.5f);
                const float s = g.next();
                mx = std::max (mx, std::fabs (s - last));
                last = s;
            }
            return mx;
        }();
        return m;
    }

private:
    static constexpr int kVoices = 8;
    static constexpr int kNoteGap = 9000;   // 187.5 ms

    struct Voice { bool on = false; double c = 1, s = 0, cw = 1, sw = 0, env = 1; int64_t age = 0; float amp = 0; };
    static inline const double kDecay = std::exp (-1.0 / (0.25 * SR));

    float rnd()   // [-1, 1)
    {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        return (float) ((double) (seed >> 11) / 9007199254740992.0 * 2.0 - 1.0);
    }

    Voice voices[kVoices];
    int nextVoice = 0;
    Mode mode = Mode::Silence;
    int phrase = 0, noteIdx = 0, sinceNote = 0;
    float lp = 0.0f;
    uint64_t seed = 0x9E3779B97F4A7C15ull;
};
} // namespace gig
