#pragma once

#include "DrumPattern.h"

#include <cstdint>

namespace drums
{
/** Receives the hits a player schedules. `offset` is the sample inside the current block. */
class TriggerSink
{
public:
    virtual ~TriggerSink() = default;
    virtual void trigger (int offset, int note, int velocity) noexcept = 0;
};

//==============================================================================
/**
    DrumPatternPlayer -- sample-accurate scheduling of a Groove against a bar length in samples.

    Pure and allocation-free: the audio thread owns it, tests drive it directly. The position `pos` counts
    samples since the start (bar index = pos / barSamples). For every bar it plays either the groove's bar
    (index % bars, so a 2-bar beat loops; a groove with a `variation` plays it on every other pass of the beat)
    or a one-bar FILL (a groove with several fills rotates through them): on request (requestFill(): the fill replaces
    the NEXT bar to begin) or automatically every `fillEvery` bars (the fill replaces the last bar of each
    group of N, counted from the start). A groove without a fill ignores fill requests.
    Event time inside a bar = tickToSample(tick), so human microtiming survives and a tempo change only
    changes barSamples (positions are re-scaled so the bar phase is kept).
    A bar's events are found by binary search, not a cursor: the player carries no per-event state, so
    block sizes, mid-bar starts and tempo changes can't desynchronise it.
*/
class DrumPatternPlayer
{
public:
    void setGroove (const Groove* g) noexcept { groove = g; curBar = -1; }
    const Groove* getGroove() const noexcept { return groove; }

    /** Start with `pos` samples already elapsed (0 = on the downbeat). */
    void start (int64_t startPos = 0) noexcept
    {
        running = true; pos = startPos; curBar = -1; lastBarSamples = 0; fillCounter = 0;
        pickupsPending = startPos == 0;   // first pass: no previous bar to carry the early downbeat hits
    }
    void stop() noexcept { running = false; curBar = -1; }
    bool isRunning() const noexcept { return running; }

    int64_t position() const noexcept { return pos; }
    void setPosition (int64_t p) noexcept { pos = p; }
    int64_t barIndex (int64_t barSamples) const noexcept { return barSamples > 0 ? pos / barSamples : 0; }
    bool fillPlayingNow() const noexcept { return curIsFill; }

    void setFillEvery (int bars) noexcept { fillEvery = bars < 0 ? 0 : bars; }
    void requestFill() noexcept { fillPending = true; }
    bool isFillPending() const noexcept { return fillPending; }
    /** Turns the bar being played into the fill (a request that arrived after the bar had already begun, e.g. inside the
        plugin-latency look-ahead). The caller replays the bar's elapsed part. False if there is no fill to use. */
    bool promoteCurrentBarToFill() noexcept
    {
        if (! running || groove == nullptr || ! groove->hasFill || curIsFill || curBar < 0)
            return false;
        curIsFill = true;
        fillIndex = fillCounter++ % groove->numFills();
        fillPending = false;
        return true;
    }

    /** Advance by `count` samples that start at `blockOffset` inside the block and schedule the hits.
        `barSamples` is the length of ONE bar of the groove in samples (0 = no grid: just stops advancing). */
    void process (int blockOffset, int count, int64_t barSamples, TriggerSink& sink) noexcept;

    /** Samples from the current position to the next downbeat (1..barSamples). */
    int64_t samplesToNextBar (int64_t barSamples) const noexcept
    {
        return barSamples > 0 ? barSamples - (pos % barSamples) : 0;
    }

private:
    const Groove* groove = nullptr;
    bool running = false;
    int64_t pos = 0;
    int64_t lastBarSamples = 0;
    int64_t curBar = -1;
    bool curIsFill = false;
    bool fillPending = false;
    bool pickupsPending = false;
    int fillEvery = 0;
    int fillCounter = 0;       ///< fills played since start: the groove's fills are used in rotation
    int fillIndex = 0;         ///< the fill of the bar being played
};
} // namespace drums
