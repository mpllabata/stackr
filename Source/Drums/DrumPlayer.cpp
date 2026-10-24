#include "DrumPlayer.h"

#include <algorithm>

namespace drums
{
void DrumPatternPlayer::process (int blockOffset, int count, int64_t barSamples, TriggerSink& sink) noexcept
{
    if (! running || count <= 0 || barSamples <= 0)
        return;

    // Tempo (bar length) changed: keep the phase inside the bar and the bar count.
    if (lastBarSamples > 0 && lastBarSamples != barSamples)
    {
        const int64_t bar = pos / lastBarSamples;
        const int64_t inBar = pos % lastBarSamples;
        pos = bar * barSamples + (int64_t) ((double) inBar * (double) barSamples / (double) lastBarSamples);
    }
    lastBarSamples = barSamples;

    const Groove* g = groove;
    int remaining = count;
    int offset = blockOffset;
    while (remaining > 0)
    {
        const int64_t bar = pos / barSamples;
        const int64_t barStart = bar * barSamples;
        const int64_t inBar = pos - barStart;
        const int64_t segLen64 = std::min<int64_t> (remaining, barSamples - inBar);
        const int segLen = (int) segLen64;

        bool justEntered = false;
        if (bar != curBar)
        {
            justEntered = true;
            curBar = bar;
            curIsFill = false;
            if (g != nullptr && g->hasFill)
            {
                const bool auto_ = fillEvery > 0 && (bar % fillEvery) == fillEvery - 1;
                if (fillPending || auto_)
                {
                    curIsFill = true;
                    fillIndex = fillCounter++ % g->numFills();
                }
            }
            fillPending = false;   // consumed (a request on a fill-less groove is dropped)
        }

        if (g != nullptr && inBar == 0)
        {
            // Pre-downbeat hits that have no previous bar: the very first pass of the groove, and a fill bar
            // (the groove's last bar already ended before the fill started).
            if (curIsFill)
            {
                if (justEntered)
                    for (const auto& e : g->fillAt (fillIndex).pickups)
                        sink.trigger (offset, e.note, e.velocity);
            }
            else if (pickupsPending)
            {
                for (const auto& e : g->beat.pickups)
                    sink.trigger (offset, e.note, e.velocity);
            }
        }
        if (inBar == 0 || pos > 0)
            pickupsPending = false;

        if (g != nullptr)
        {
            const bool useVariation = ! curIsFill && g->hasVariation && g->variation.numBars() == g->beat.numBars()
                                      && g->beat.numBars() > 0 && ((bar / g->beat.numBars()) & 1) == 1;
            const Pattern& pat = curIsFill ? g->fillAt (fillIndex) : (useVariation ? g->variation : g->beat);
            if (pat.numBars() > 0)
            {
                const auto& events = pat.bars[(size_t) (curIsFill ? 0 : bar % pat.numBars())];
                const int barTicks = g->barTicks();
                const int64_t lo = inBar, hi = inBar + segLen;
                auto first = std::partition_point (events.begin(), events.end(), [&] (const Event& e)
                                                   { return tickToSample (e.tick, barSamples, barTicks) < lo; });
                for (auto it = first; it != events.end(); ++it)
                {
                    const int64_t s = tickToSample (it->tick, barSamples, barTicks);
                    if (s >= hi)
                        break;
                    sink.trigger (offset + (int) (s - lo), it->note, it->velocity);
                }
            }
        }

        pos += segLen;
        offset += segLen;
        remaining -= segLen;
    }
}
} // namespace drums
