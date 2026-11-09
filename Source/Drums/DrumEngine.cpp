#include "DrumEngine.h"

#include <algorithm>
#include <cmath>

namespace drums
{
namespace
{
    constexpr int64_t kFollowTolerance = 4096;   // samples (~85 ms @ 48 kHz)

    /** Transparent below 0.8, then a tanh knee that approaches (never exceeds) 1.0. */
    inline float softClip (float x) noexcept
    {
        const float a = std::fabs (x);
        if (a <= 0.8f)
            return x;
        const float y = 0.8f + 0.2f * std::tanh ((a - 0.8f) / 0.2f);
        return x < 0.0f ? -y : y;
    }

    inline int64_t floorMod (int64_t a, int64_t b) noexcept
    {
        const int64_t r = a % b;
        return r < 0 ? r + b : r;
    }
}

void DrumEngine::prepare (double sampleRate, int maxBlock, int deviceBlock)
{
    sampler_.prepare (sampleRate);
    instrument_.prepare (sampleRate, deviceBlock);
    deviceBlock_ = deviceBlock;
    mainAhead = previewAhead = 0;
    primeMain = primePreview = false;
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
    latticeSeen = info.latticeValid;
    latticeBaseSeen = info.latticeBase;

    sampler_.pollKit();
    instrument_.poll();
    usePlugin = ctl.useInstrument.load (std::memory_order_relaxed) && instrument_.ready();
    effLatency = usePlugin ? std::clamp (instrument_.latencySamples(), 0, 8192) : 0;
    // The running players follow a changed latency / source: shift them instead of re-timing (no skipped bar).
    if (main.isRunning() && ! primeMain && mainAhead != effLatency)
    {
        main.setPosition (main.position() + (effLatency - mainAhead));
        mainAhead = effLatency;
    }
    if (preview.isRunning() && ! primePreview && previewAhead != effLatency)
    {
        preview.setPosition (preview.position() + (effLatency - previewAhead));
        previewAhead = effLatency;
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
            main.requestFill();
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
            primePreview = true;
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
            startOffset = (int) off;
            waiting = false;
            main.start (startPos);
            mainAhead = 0;
            primeMain = true;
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

        if (testNote >= 0)
        {
            sink.trigger (0, testNote, 100);
            testNote = -1;
        }
        TriggerSink& mainSink = previewActive ? static_cast<TriggerSink&> (nullSink) : static_cast<TriggerSink&> (sink);
        if (main.isRunning() && grooveBar > 0)
        {
            const int begin = std::max (0, startOffset);
            if (begin < n)
            {
                if (primeMain)
                {
                    primeMain = false;
                    if (effLatency > 0)
                    {
                        clampSink.inner = &mainSink;
                        clampSink.at = begin;
                        main.process (begin, effLatency, grooveBar, clampSink);
                        mainAhead = effLatency;
                    }
                }
                main.process (begin, n - begin, grooveBar, mainSink);
            }
        }
        if (previewActive)
        {
            if (primePreview)
            {
                primePreview = false;
                if (effLatency > 0)
                {
                    clampSink.inner = &sink;
                    clampSink.at = 0;
                    preview.process (0, effLatency, previewBar, clampSink);
                    previewAhead = effLatency;
                }
            }
            preview.process (0, n, previewBar, sink);
        }

        const float level = ctl.level.load (std::memory_order_relaxed);
        const float gain = std::clamp (level, 0.0f, 1.0f) * 1.2f;
        if (n <= (int) busL.size())
        {
            // Drum bus: rendered on its own, soft-limited (can never exceed +/-1 by itself, whatever the level),
            // then ADDED to the output. A mono output gets L+R summed (-6 dB).
            std::fill (busL.begin(), busL.begin() + n, 0.0f);
            std::fill (busR.begin(), busR.begin() + n, 0.0f);
            sampler_.render (busL.data(), busR.data(), n, gain);
            instrument_.render (busL.data(), busR.data(), n, gain);   // idle = no plugin call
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
        primeMain = primePreview = false;
        if (main.isRunning() && grooveBar > 0)
            main.process (std::max (0, startOffset), n - std::max (0, startOffset), grooveBar, nullSink);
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
