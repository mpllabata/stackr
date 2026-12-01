#pragma once

#include <cmath>

/** APP-H1: when does a device / buffer-size change made from Stackr's own UI need a confirmation?
    Pure decision logic (no JUCE), used by DeviceSelector / BufferSizeSelector and tested in LoopEngineTests. */
namespace devicechange
{
    enum class Kind { BufferSize, Device };

    /** requestedRate <= 0 = unknown (a different device: the rate it opens at is not known beforehand).
        Loops are kept across a restart at an unchanged sample rate (AUD-M5), so a buffer-size change never needs a prompt
        unless the rate would change. A device switch might change the rate -> ask while loops exist. */
    inline bool needsConfirmation (bool hasLoops, Kind kind, double currentRate, double requestedRate) noexcept
    {
        if (! hasLoops)
            return false;
        if (kind == Kind::Device)
            return requestedRate <= 0.0 || std::abs (requestedRate - currentRate) >= 0.5;
        return requestedRate > 0.0 && std::abs (requestedRate - currentRate) >= 0.5;
    }
}
