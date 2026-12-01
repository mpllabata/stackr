#pragma once

#include <cstdint>

/** APP-L1: how much of the loop buffer the live-waveform feed may push to the thumbnail this frame.
    Pure; used by MainComponent::timerCallback and tested in LoopEngineTests. */
namespace thumbfeed
{
    struct Range { int64_t from = 0; int64_t count = 0; };

    /** `overdubbing`: recordPos is the (constant) loop length there, so the base layer already holds it all - a feed
        position left at 0 by clearAll/load must NOT turn into "feed the whole loop in one frame" (up to 5 min of audio,
        racing the audio thread's overdub writes). Returns the range to feed and updates `lastFed`. */
    inline Range next (bool overdubbing, int64_t recPos, int64_t& lastFed) noexcept
    {
        if (overdubbing)
        {
            lastFed = recPos;
            return {};
        }
        if (recPos <= lastFed)
            return {};
        Range r { lastFed, recPos - lastFed };
        lastFed = recPos;
        return r;
    }
}
