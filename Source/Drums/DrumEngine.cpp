#include "DrumEngine.h"

#include <algorithm>
#include <cmath>

namespace drums
{
namespace
{
    constexpr int64_t kFollowTolerance = 4096;   // samples (~85 ms @ 48 kHz)

    inline float softClip (float x) noexcept { return DrumBus::softClip (x); }

    inline int64_t floorMod (int64_t a, int64_t b) noexcept
    {
        const int64_t r = a % b;
        return r < 0 ? r + b : r;
    }
}

void DrumEngine::prepare (double sampleRate, int maxBlock, int deviceBlock)
{
    sampler_.prepare (sampleRate);
    bus_.prepare (sampleRate);
    instrument_.prepare (sampleRate, deviceBlock);
    deviceBlock_ = deviceBlock;
    mainAhead = previewAhead = 0;
    primeMain = primePreview = 0;
    muteMain = mutePreview = 0;
    fillReplay = 0;
    effLatency = 0;
    wasPlugin = false;
    seenTest = ctl.testHit.load();
    testNote = -1;
    busL.assign ((size_t) std::max (64, maxBlock), 0.0f);
    busR.assign ((size_t) std::max (64, maxBlock), 0.0f);
    previewWanted = false;
    prevLatticeValid = false;
    seenCancel = ctl.cancelArmSerial.load();
    main.stop();
    preview.stop();
    waiting = false;
    startOffset = -1;
    previewActive = false;
    seenStart = ctl.startSerial.load();
    seenStop = ctl.stopSerial.load();
    seenFill = ctl.fillSerial.load();
    seenPreview = ctl.previewSerial.load();
    ctl.running.store (false);
    ctl.armed.store (false);
    ctl.pos.store (-1);
    ctl.previewRunning.store (false);
    ctl.previewPos.store (-1);
}

void DrumEngine::prepareBlock (const BlockInfo& info, int numSamples) noexcept
{
    silent = info.silent;
    startOffset = -1;
    renderBegin = 0;
    latticeSeen = info.latticeValid;
    latticeBaseSeen = info.latticeBase;

    sampler_.pollKit();
    instrument_.poll();
    usePlugin = ctl.useInstrument.load (std::memory_order_relaxed) && instrument_.ready();
    effLatency = usePlugin ? std::clamp (instrument_.latencySamples(), 0, 8192) : 0;
    // The running players follow a changed latency / source: shift them instead of re-timing (no skipped bar).
    // A changed latency / source re-aligns the running players WITHOUT skipping or doubling a hit:
    //  longer lead  -> the extra window is run at once (primeX: its hits go out together, a few ms late at worst)
    //  shorter lead -> the player steps back and the replayed window is muted (muteX).
    if (main.isRunning() && primeMain == 0 && mainAhead != effLatency)
    {
        if (effLatency > mainAhead)
            primeMain = effLatency - mainAhead;
        else
        {
            main.setPosition (main.position() - (mainAhead - effLatency));
            muteMain += mainAhead - effLatency;
            mainAhead = effLatency;
        }
    }
    if (preview.isRunning() && primePreview == 0 && previewAhead != effLatency)
    {
        if (effLatency > previewAhead)
            primePreview = effLatency - previewAhead;
        else
        {
            preview.setPosition (preview.position() - (previewAhead - effLatency));
            mutePreview += previewAhead - effLatency;
            previewAhead = effLatency;
        }
    }
    const int testS = ctl.testHit.load (std::memory_order_acquire);
    if (testS != seenTest)
    {
        seenTest = testS;
        testNote = testS & 127;
    }
    if (grooves.poll())
        main.setGroove (grooves.get());
    if (previews.poll())
        preview.setGroove (previews.get());

    // Song groove bar = the grid's beat length * the groove's beats per bar (equal bars unless the
    // groove's signature differs from the grid's, which the UI refuses while loops exist).
    const Groove* g = main.getGroove();
    grooveBar = (g != nullptr && info.barSamples > 0 && info.beatsPerBar > 0)
                    ? info.barSamples * g->beatsPerBar / info.beatsPerBar
                    : 0;

    // ---- commands -------------------------------------------------------------------------
    const int stopS = ctl.stopSerial.load (std::memory_order_acquire);
    if (stopS != seenStop)
    {
        seenStop = stopS;
        main.stop();
        waiting = false;
        ctl.stopAtLoopStart.store (false, std::memory_order_relaxed);
    }
    const int cancelS = ctl.cancelArmSerial.load (std::memory_order_acquire);
    if (cancelS != seenCancel)
    {
        seenCancel = cancelS;
        cancelWaiting();
    }
    const int startS = ctl.startSerial.load (std::memory_order_acquire);
    if (startS != seenStart)
    {
        seenStart = startS;
        waitKind = (StartKind) std::clamp (ctl.startKind.load (std::memory_order_relaxed), 0, 2);
        waiting = true;
    }
    const int fillS = ctl.fillSerial.load (std::memory_order_acquire);
    if (fillS != seenFill)
    {
        seenFill = fillS;
        if (main.isRunning())
        {
            // The player runs `mainAhead` samples ahead of the musician: a press just before a bar line finds the next bar
            // already begun. Turn that bar into the fill and replay its elapsed part so the fill still lands on that bar.
            const int64_t inBar = grooveBar > 0 ? floorMod (main.position(), grooveBar) : 0;
            if (mainAhead > 0 && grooveBar > 0 && inBar < mainAhead && primeMain == 0 && main.promoteCurrentBarToFill())
            {
                main.setPosition (main.position() - inBar);
                fillReplay = (int) inBar;
            }
            else
                main.requestFill();
        }
    }
    main.setFillEvery (ctl.fillEvery.load (std::memory_order_relaxed));

    const int prevS = ctl.previewSerial.load (std::memory_order_acquire);
    if (prevS != seenPreview)
    {
        seenPreview = prevS;
        if (ctl.previewOn.load (std::memory_order_relaxed) != 0)
        {
            previewBar = std::max<int64_t> (1, ctl.previewBarSamples.load (std::memory_order_relaxed));
            previewWanted = true;
        }
        else
        {
            previewWanted = false;
            preview.stop();
        }
    }
    // The preview starts only once ITS groove has been adopted (never the previous groove for a block or more).
    if (previewWanted && ! previews.hasPending())
    {
        previewWanted = false;
        if (previews.get() != nullptr)
        {
            preview.setGroove (previews.get());
            preview.start (0);
            previewAhead = 0;
            mutePreview = 0;
            primePreview = effLatency;
        }
    }
    previewActive = preview.isRunning();

    if (main.isRunning() && info.latticeValid && info.latticeBase >= 0
        && ctl.stopAtLoopStart.exchange (false, std::memory_order_relaxed))
    {
        main.stop();   // the count-in is over: the first loop is recording (voices ring out)
        waiting = false;
    }

    // ---- start timing ---------------------------------------------------------------------
    bool startedNow = false;
    if (waiting && g != nullptr && grooveBar > 0 && ! grooves.hasPending())
    {
        const int64_t bar = info.barSamples;
        int64_t off = -1;
        int64_t startPos = 0;
        switch (waitKind)
        {
            case StartKind::Immediate:
                off = 0;
                break;
            case StartKind::AtBoundary:
                if (info.latticeValid && bar > 0)
                {
                    const int64_t m = floorMod (info.latticeBase, bar);
                    off = m == 0 ? 0 : bar - m;
                    // Count bars from the loops' bar 0 (fills, groove bar parity); a count-in (negative) is pre-roll.
                    if (info.latticeBase >= 0 && grooveBar == bar)
                        startPos = info.latticeBase + off;
                }
                else
                    off = 0;
                break;
            case StartKind::AtLoopStart:
                if (info.latticeValid && bar > 0)
                {
                    if (info.latticeBase <= 0)
                        off = -info.latticeBase;
                    else if (info.latticeBase <= kFollowTolerance)
                    {
                        off = 0;                          // the recording started a moment ago: join it where it is
                        startPos = info.latticeBase;
                    }
                    else
                    {
                        const int64_t m = floorMod (info.latticeBase, bar);
                        off = m == 0 ? 0 : bar - m;
                        if (grooveBar == bar)
                            startPos = info.latticeBase + off;
                    }
                }
                break;   // no lattice yet: stay armed
        }
        if (off >= 0 && off < numSamples)
        {
            // Pre-arm: with a plugin latency L the player starts min(L, off) samples BEFORE the boundary, so the first
            // downbeat is sent early and lands on time (only the part of L that doesn't fit in this block is sent at once).
            const int lead = (int) std::min<int64_t> (effLatency, off);
            startOffset = (int) off;
            renderBegin = (int) off - lead;
            waiting = false;
            main.start (startPos);
            mainAhead = lead;
            muteMain = 0;
            primeMain = effLatency - lead;
            startedNow = true;
        }
    }
    if (! startedNow && main.isRunning() && info.latticeValid && info.latticeBase >= 0 && grooveBar == info.barSamples)
    {
        const bool loopStarted = ! prevLatticeValid || prevLatticeBase < 0;
        // The loops define the grid: stay on their bar lines (e.g. after Resume-all restarted the master clock).
        // Only a real mismatch is corrected: a few ms of latency-compensation offset must not skip or
        // double a hit at the seam.
        // The loop just started (end of a count-in, first block of a recording, resume after a stop): drum bar 0
        // is the loop's bar 0, unconditionally, so fills and bar parity count from the loop.
        const int64_t bar = grooveBar;
        const int64_t d = floorMod (info.latticeBase - mainPos(), bar);
        if (loopStarted || std::min (d, bar - d) > kFollowTolerance)
            main.setPosition (info.latticeBase + mainAhead);
    }
}

void DrumEngine::applyBusSettings (float level) noexcept
{
    const Kit* kit = sampler_.currentKit();
    const BusPreset preset = kit != nullptr ? kit->bus : BusPreset {};
    auto pick = [] (float user, float fallback) { return user >= 0.0f ? std::min (1.0f, user) : fallback; };
    DrumBus::Macros m;
    m.room = pick (ctl.room.load (std::memory_order_relaxed), preset.room);
    m.punch = pick (ctl.punch.load (std::memory_order_relaxed), preset.punch);
    m.tone = pick (ctl.tone.load (std::memory_order_relaxed), preset.tone);
    m.level = std::clamp (level, 0.0f, 1.0f) * 0.73f;    // headroom: typical grooves peak <= -3 dBFS at LEVEL 0.7 (the soft clip is a safety only)
    bus_.setMacros (m);
    sampler_.setHumanise (ctl.humanise.load (std::memory_order_relaxed));
}

void DrumEngine::render (float* const* out, int nCh, int n) noexcept
{
    if (out == nullptr || nCh < 1 || n <= 0)
        return;

    if (! silent)
    {
        sink.sampler = &sampler_;
        sink.instrument = &instrument_;
        sink.usePlugin = usePlugin;
        if (wasPlugin && ! usePlugin)
            instrument_.allNotesOff();   // switched back to the built-in kit: release whatever the plugin was playing
        wasPlugin = usePlugin;
        applyBusSettings (ctl.level.load (std::memory_order_relaxed));   // humanise etc. must be current before the hits trigger

        if (testNote >= 0)
        {
            sink.humanise = false;
            sink.trigger (0, testNote, 100);
            testNote = -1;
        }
        sink.humanise = main.isRunning() && mainPos() >= grooveBar;   // the first bar after a start (and the count-in) stays on the grid
        TriggerSink& mainSink = previewActive ? static_cast<TriggerSink&> (nullSink) : static_cast<TriggerSink&> (sink);
        if (main.isRunning() && grooveBar > 0)
        {
            const int begin = renderBegin;
            if (begin < n)
            {
                if (fillReplay > 0)
                {
                    clampSink.inner = &mainSink;      // the fill's first part, already elapsed: send it now
                    clampSink.at = begin;
                    main.process (begin, fillReplay, grooveBar, clampSink);
                    fillReplay = 0;
                }
                if (primeMain > 0)
                {
                    clampSink.inner = &mainSink;
                    clampSink.at = begin;
                    main.process (begin, primeMain, grooveBar, clampSink);
                    mainAhead += primeMain;
                    primeMain = 0;
                }
                if (muteMain > 0)
                {
                    muteSink.inner = &mainSink;
                    muteSink.cutoff = begin + muteMain;
                    main.process (begin, n - begin, grooveBar, muteSink);
                    muteMain = std::max (0, muteMain - (n - begin));
                }
                else
                    main.process (begin, n - begin, grooveBar, mainSink);
            }
        }
        sink.humanise = false;
        if (previewActive)
        {
            if (primePreview > 0)
            {
                clampSink.inner = &sink;
                clampSink.at = 0;
                preview.process (0, primePreview, previewBar, clampSink);
                previewAhead += primePreview;
                primePreview = 0;
            }
            if (mutePreview > 0)
            {
                muteSink.inner = &sink;
                muteSink.cutoff = mutePreview;
                preview.process (0, n, previewBar, muteSink);
                mutePreview = std::max (0, mutePreview - n);
            }
            else
                preview.process (0, n, previewBar, sink);
        }

        const float level = ctl.level.load (std::memory_order_relaxed);
        const float gain = std::clamp (level, 0.0f, 1.0f) * 1.2f;     // oversized-block path only
        if (n <= (int) busL.size())
        {
            // Drum bus: rendered on its own, soft-limited (can never exceed +/-1 by itself, whatever the level),
            // then ADDED to the output. A mono output gets L+R summed (-6 dB).
            std::fill (busL.begin(), busL.begin() + n, 0.0f);
            std::fill (busR.begin(), busR.begin() + n, 0.0f);
            const bool bypass = ctl.busBypass.load (std::memory_order_relaxed);
            // Drum SOURCES: the built-in sampler and/or the hosted instrument plugin sum into busL / busR ...
            sampler_.render (busL.data(), busR.data(), n, bypass ? gain : 1.0f);
            instrument_.render (busL.data(), busR.data(), n, bypass ? gain : 1.0f);   // idle = no plugin call
            // ... then the drum BUS (it processes whichever source played): EQ, glue + punch, room, level, soft clip.
            if (! bypass)
                bus_.process (busL.data(), busR.data(), n);
            if (nCh > 1 && out[1] != nullptr)
            {
                for (int i = 0; i < n; ++i)
                {
                    if (out[0] != nullptr) out[0][i] += softClip (busL[(size_t) i]);
                    out[1][i] += softClip (busR[(size_t) i]);
                }
            }
            else if (out[0] != nullptr)
            {
                for (int i = 0; i < n; ++i)
                    out[0][i] += softClip (0.5f * (busL[(size_t) i] + busR[(size_t) i]));
            }
        }
        else
        {
            sampler_.render (out[0], nCh > 1 ? out[1] : nullptr, n, gain);   // oversized block (device misbehaving): sampler only
        }
    }
    else
    {
        sampler_.allNotesOff();
        if (wasPlugin)
        {
            instrument_.allNotesOff();
            wasPlugin = false;
        }
        primeMain = primePreview = 0;
        fillReplay = 0;
        if (main.isRunning() && grooveBar > 0)
            main.process (renderBegin, n - renderBegin, grooveBar, nullSink);
    }

    prevLatticeValid = latticeSeen;
    prevLatticeBase = latticeBaseSeen;
    ctl.running.store (main.isRunning(), std::memory_order_relaxed);
    ctl.armed.store (waiting, std::memory_order_relaxed);
    ctl.fillPlaying.store (main.isRunning() && main.fillPlayingNow(), std::memory_order_relaxed);
    ctl.pos.store (main.isRunning() ? mainPos() : -1, std::memory_order_relaxed);
    ctl.barSamples.store (grooveBar, std::memory_order_relaxed);
    ctl.previewRunning.store (preview.isRunning(), std::memory_order_relaxed);
    ctl.previewPos.store (preview.isRunning() ? preview.position() - previewAhead : -1, std::memory_order_relaxed);
    ctl.previewBar.store (previewBar, std::memory_order_relaxed);
    ctl.voices.store (sampler_.activeVoices(), std::memory_order_relaxed);
}
} // namespace drums
