#include "DrumEngine.h"

#include <algorithm>

namespace drums
{
namespace
{
    constexpr int64_t kFollowTolerance = 4096;   // samples (~85 ms @ 48 kHz)

    inline int64_t floorMod (int64_t a, int64_t b) noexcept
    {
        const int64_t r = a % b;
        return r < 0 ? r + b : r;
    }
}

void DrumEngine::prepare (double sampleRate)
{
    sampler_.prepare (sampleRate);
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

    sampler_.pollKit();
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
        if (ctl.previewOn.load (std::memory_order_relaxed) != 0 && previews.get() != nullptr)
        {
            previewBar = std::max<int64_t> (1, ctl.previewBarSamples.load (std::memory_order_relaxed));
            preview.setGroove (previews.get());
            preview.start (0);
        }
        else
        {
            preview.stop();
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
    if (waiting && g != nullptr && grooveBar > 0)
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
                    }
                }
                break;   // no lattice yet: stay armed
        }
        if (off >= 0 && off < numSamples)
        {
            startOffset = (int) off;
            waiting = false;
            main.start (startPos);
        }
    }
    else if (main.isRunning() && info.latticeValid && info.latticeBase >= 0 && grooveBar == info.barSamples)
    {
        // The loops define the grid: stay on their bar lines (e.g. after Resume-all restarted the master clock).
        // Only a real mismatch is corrected: a few ms of latency-compensation offset must not skip or
        // double a hit at the seam.
        const int64_t bar = grooveBar;
        const int64_t d = floorMod (info.latticeBase - main.position(), bar);
        if (std::min (d, bar - d) > kFollowTolerance)
            main.setPosition (info.latticeBase);
    }
}

void DrumEngine::render (float* const* out, int nCh, int n) noexcept
{
    if (out == nullptr || nCh < 1 || n <= 0)
        return;

    if (! silent)
    {
        sink.s = &sampler_;
        if (main.isRunning() && grooveBar > 0)
        {
            const int begin = std::max (0, startOffset);
            if (begin < n)
                main.process (begin, n - begin, grooveBar, previewActive ? static_cast<TriggerSink&> (nullSink) : sink);
        }
        if (previewActive)
            preview.process (0, n, previewBar, sink);

        const float level = ctl.level.load (std::memory_order_relaxed);
        const float gain = std::clamp (level, 0.0f, 1.0f) * 1.2f;
        sampler_.render (out[0], nCh > 1 ? out[1] : nullptr, n, gain);
    }
    else
    {
        sampler_.allNotesOff();
        if (main.isRunning() && grooveBar > 0)
            main.process (std::max (0, startOffset), n - std::max (0, startOffset), grooveBar, nullSink);
    }

    ctl.running.store (main.isRunning(), std::memory_order_relaxed);
    ctl.armed.store (waiting, std::memory_order_relaxed);
    ctl.fillPlaying.store (main.isRunning() && main.fillPlayingNow(), std::memory_order_relaxed);
    ctl.pos.store (main.isRunning() ? main.position() : -1, std::memory_order_relaxed);
    ctl.barSamples.store (grooveBar, std::memory_order_relaxed);
    ctl.previewRunning.store (preview.isRunning(), std::memory_order_relaxed);
    ctl.previewPos.store (preview.isRunning() ? preview.position() : -1, std::memory_order_relaxed);
    ctl.previewBar.store (previewBar, std::memory_order_relaxed);
    ctl.voices.store (sampler_.activeVoices(), std::memory_order_relaxed);
}
} // namespace drums
