#pragma once
#include <cstdint>
#include <cstring>

/** Replaces NaN / +-Inf with silence, in place. Real-time safe (no allocation, no branches on float compares, so it
    also holds under -ffast-math: the test is on the IEEE exponent bits). AUD-L7: the tone chain hosts third-party
    code, and one NaN written into a loop is accumulated by every later overdub and survives a single undo level. */
inline void flushNonFinite (float* data, int numSamples) noexcept
{
    for (int i = 0; i < numSamples; ++i)
    {
        std::uint32_t bits;
        std::memcpy (&bits, data + i, sizeof (bits));
        if ((bits & 0x7f800000u) == 0x7f800000u)
            data[i] = 0.0f;
    }
}
