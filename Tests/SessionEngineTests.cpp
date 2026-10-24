#include "LoopEngine.h"
#include "SessionIO.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <atomic>
#include <thread>
#include <vector>

namespace
{
constexpr double SR = 8000.0;

struct Rig
{
    TrackState ts;
    LoopEngine e { ts };
    Rig() { e.prepare (SR, 256); }

    void process (const std::vector<float>& in, std::vector<float>& outL)
    {
        outL.assign (in.size(), 0.0f);
        std::vector<float> outR (in.size(), 0.0f);
        float* outs[2] = { outL.data(), outR.data() };
        e.processBlock (in.data(), outs, 2, (int) in.size(), 1.0f, 1.0f, 0.0f);
    }
};
}

int main()
{
    // Record a loop, overdub it (so undo exists), capture for save.
    Rig a;
    std::vector<float> out;
    std::vector<float> in (800);
    for (size_t i = 0; i < in.size(); ++i) in[i] = 0.25f * (float) std::sin (0.05 * (double) i);

    a.e.startRecording();
    a.process (in, out);
    a.e.stopRecordingAndPlay();
    std::vector<float> silence (800, 0.0f);
    a.process (silence, out);                        // lets the audio thread apply the seam fades

    LoopEngine::SaveSnapshot snap;
    assert (a.e.captureForSave (snap));
    assert (snap.loop.size() == 800 && snap.undo.empty());

    const auto baseLoop = snap.loop;
    const auto revisionBefore = a.e.getContentRevision();
    a.e.startOverdub();
    a.process (in, out);
    a.e.stopOverdub();
    assert (a.e.getContentRevision() != revisionBefore);          // overdub changes the signature

    LoopEngine::SaveSnapshot snap2;
    assert (a.e.captureForSave (snap2));
    assert (snap2.loop.size() == 800 && snap2.undo.size() == 800);
    assert (snap2.undo == baseLoop);                            // undo layer == pre-overdub loop

    // Recording state is refused
    Rig r;
    r.e.startRecording();
    assert (! r.e.captureForSave (snap));

    // Empty track => empty snapshot
    Rig empty;
    assert (empty.e.captureForSave (snap) && snap.loop.empty());

    // Install into a fresh engine: Stopped at 0, undo available, 2 layers, content intact
    Rig b;
    const auto rev0 = b.e.getContentRevision();
    assert (b.e.installLoop (snap2.loop.data(), 800, snap2.undo.data(), 12345));
    assert (b.e.getState() == LoopState::Stopped);
    assert (b.ts.loopLength.load() == 800 && b.ts.undoAvailable.load() && b.ts.layerCount.load() == 2);
    assert (b.e.getLoopLengthSamples() == 800 && b.e.getContentRevision() != rev0);
    LoopEngine::SaveSnapshot snap3;
    assert (b.e.captureForSave (snap3));
    assert (snap3.loop == snap2.loop && snap3.undo == snap2.undo && snap3.phaseOrigin == 12345 % 800);

    // Refuses a non-empty track, bad length, oversize
    assert (! b.e.installLoop (snap2.loop.data(), 800, nullptr, 0));
    Rig c;
    assert (! c.e.installLoop (snap2.loop.data(), 0, nullptr, 0));
    assert (! c.e.installLoop (snap2.loop.data(), c.e.getBufferCapacity() + 1, nullptr, 0));
    assert (c.e.getState() == LoopState::Empty);

    // Resume plays the installed audio from the start; undo restores the pre-overdub loop.
    b.e.resume();
    std::vector<float> silent (800, 0.0f);
    b.process (silent, out);
    float peak = 0; for (float v : out) peak = std::max (peak, std::abs (v));
    assert (peak > 0.05f);
    b.e.undoOverdub();
    LoopEngine::SaveSnapshot snap4;
    b.e.captureForSave (snap4);
    assert (snap4.loop == baseLoop);

    // Install without undo
    Rig d;
    assert (d.e.installLoop (baseLoop.data(), 800, nullptr, 0));
    assert (! d.ts.undoAvailable.load() && d.ts.layerCount.load() == 1);

    //---- Armed track at save: no content, snapshot is empty and saving is allowed
    {
        Rig armed;
        armed.e.armRecordingAtBoundary();
        assert (armed.e.getState() == LoopState::Armed);
        LoopEngine::SaveSnapshot s;
        assert (armed.e.captureForSave (s) && s.loop.empty());
    }

    //---- phaseOrigin survives install and is honoured on resume with an active timeline
    {
        Rig p;
        std::vector<float> ramp (800);
        for (size_t i = 0; i < ramp.size(); ++i) ramp[i] = (float) i / 1000.0f;
        assert (p.e.installLoop (ramp.data(), 800, nullptr, 300));
        p.e.resume();
        MasterTimeline tl;
        tl.masterLength = 800; tl.clock = 1000; tl.running = true;
        std::vector<float> one (1, 0.0f), o (1, 0.0f), o2 (1, 0.0f);
        float* outs[2] = { o.data(), o2.data() };
        p.e.processBlock (one.data(), outs, 2, 1, 1.0f, 1.0f, 0.0f, tl);
        // clock 1000, origin 300, length 800 -> loop index 700
        assert (std::abs (o[0] - ramp[700]) < 1e-5f);
        LoopEngine::SaveSnapshot s;
        p.e.captureForSave (s);
        assert (s.phaseOrigin == 300);
    }

    //---- Capturing while the audio thread runs processBlock: output never drops out
    {
        Rig live;
        std::vector<float> in (64, 0.5f), o;
        live.e.startRecording();
        for (int i = 0; i < 40; ++i) live.process (in, o);              // 2560 samples
        live.e.stopRecordingAndPlay();
        std::vector<float> quiet (64, 0.0f);
        live.process (quiet, o);

        std::atomic<bool> stop { false };
        std::atomic<int> dropouts { 0 }, blocks { 0 };
        std::thread audio ([&]
        {
            std::vector<float> l (64), r (64), inp (64, 0.0f);
            while (! stop.load())
            {
                std::fill (l.begin(), l.end(), 0.0f);
                std::fill (r.begin(), r.end(), 0.0f);
                float* outs[2] = { l.data(), r.data() };
                live.e.processBlock (inp.data(), outs, 2, 64, 1.0f, 1.0f, 0.0f);
                float peak = 0; for (float v : l) peak = std::max (peak, std::abs (v));
                if (peak < 0.01f) ++dropouts;
                ++blocks;
            }
        });
        for (int i = 0; i < 300; ++i)
        {
            LoopEngine::SaveSnapshot s;
            assert (live.e.captureForSave (s) && s.loop.size() == 2560);
            std::this_thread::sleep_for (std::chrono::microseconds (200));
        }
        stop = true;
        audio.join();
        assert (blocks.load() > 100);
        assert (dropouts.load() == 0);
    }

    std::printf ("SessionEngineTests: all passed\n");
    return 0;
}
