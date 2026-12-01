#pragma once
#include <cmath>

//==============================================================================
/**
    OutputSafety -- final soft ceiling on the summed output (AUD-L8). Tracks, overdub layers, click and drums are added
    together with no headroom management; a dense overdub or four hot tracks would hard-clip at the DAC. Below the knee
    (-1 dBFS) the signal passes through bit-exact; above it the excess is rounded off with a tanh that has the same
    slope at the knee (no kink) and approaches, but never exceeds, 1.0. Pure, allocation-free, RT-safe.
*/
namespace outputsafety
{
constexpr float knee = 0.891f;   // ~ -1 dBFS

inline float softCeiling (float x) noexcept
{
    const float a = std::fabs (x);
    if (a <= knee)
        return x;
    if (! (a < 1.0e6f))          // NaN / Inf / absurd: never forward garbage to the device
        return a != a ? 0.0f : (x < 0.0f ? -1.0f : 1.0f);
    const float y = knee + (1.0f - knee) * std::tanh ((a - knee) / (1.0f - knee));
    return x < 0.0f ? -y : y;
}

inline void apply (float* const* out, int numChannels, int numSamples) noexcept
{
    for (int ch = 0; ch < numChannels; ++ch)
    {
        float* o = out[ch];
        if (o == nullptr)
            continue;
        for (int i = 0; i < numSamples; ++i)
            o[i] = softCeiling (o[i]);
    }
}
}
