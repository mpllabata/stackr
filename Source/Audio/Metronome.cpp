#include "Metronome.h"

#include <algorithm>
#include <cmath>

namespace
{
std::vector<float> makeClick (double sampleRate, double freq, float amp)
{
    const int n = std::max (8, (int) std::lround (sampleRate * Metronome::CLICK_MS / 1000.0));
    const int attack = std::max (1, (int) std::lround (sampleRate * 0.0005));   // 0.5 ms: no hard step
    const double tau = sampleRate * 0.006;                                      // 6 ms decay
    std::vector<float> b ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        const double env = std::exp (-(double) i / tau) * std::min (1.0, (i + 1.0) / attack);
        const double fade = i > n - 16 ? (double) (n - i) / 16.0 : 1.0;          // end exactly at zero
        b[(size_t) i] = (float) (amp * env * fade * std::sin (2.0 * 3.14159265358979323846 * freq * (i + 0.5) / sampleRate));
    }
    return b;
}
} // namespace

void Metronome::prepare (double sampleRate)
{
    reset();
    const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    accentBuf = makeClick (sr, 1800.0, 1.0f);
    normalBuf = makeClick (sr, 1200.0, 0.7f);
}

void Metronome::render (float* const* out, int numChannels, int n,
                        bool hasBase, int64_t base, const tempo::GridShape& shape, float gain) noexcept
{
    if (out == nullptr || n <= 0)
        return;

    int cursor = 0;
    const auto flush = [&] (int upTo)
    {
        while (cursor < upTo && current != nullptr)
        {
            const int c = std::min (upTo - cursor, len - pos);
            for (int ch = 0; ch < numChannels; ++ch)
                if (out[ch] != nullptr)
                {
                    float* dst = out[ch] + cursor;
                    const float* src = current + pos;
                    for (int i = 0; i < c; ++i)
                        dst[i] += gain * src[i];
                }
            cursor += c;
            pos += c;
            if (pos >= len)
                current = nullptr;
        }
        cursor = std::max (cursor, upTo);
    };

    if (hasBase && ! accentBuf.empty())
        tempo::forEachBeat (shape, base, n, [&] (int offset, int beatInBar)
        {
            flush (offset);
            const auto& b = beatInBar == 0 ? accentBuf : normalBuf;
            current = b.data();
            len = (int) b.size();
            pos = 0;
        });

    flush (n);
}
