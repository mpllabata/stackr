#include "../Source/Audio/Metronome.h"
#include "../Source/Audio/TempoGrid.h"
#include "../Source/Audio/LoopEngine.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace tempo;

namespace
{
bool near (double a, double b, double eps = 1e-6) { return std::fabs (a - b) < eps; }

// Absolute sample positions of every click onset when `total` samples are rendered in blocks of `sizes`.
std::vector<int64_t> renderOnsets (const GridShape& shape, int64_t startPos, int64_t total,
                                   const std::vector<int>& sizes)
{
    Metronome m;
    m.prepare (48000.0);
    std::vector<int64_t> onsets;
    int64_t done = 0;
    int64_t lastNonZero = -100000;
    size_t si = 0;
    std::vector<float> buf (65536);
    while (done < total)
    {
        const int n = (int) std::min<int64_t> (sizes[si++ % sizes.size()], total - done);
        std::fill (buf.begin(), buf.begin() + n, 0.0f);
        float* ch[1] = { buf.data() };
        m.render (ch, 1, n, true, startPos + done, shape, 1.0f);
        for (int i = 0; i < n; ++i)
            if (std::fabs (buf[(size_t) i]) > 1e-9f)
            {
                if (done + i - lastNonZero > 200)
                    onsets.push_back (done + i);
                lastNonZero = done + i;
            }
        done += n;
    }
    return onsets;
}
} // namespace

int main()
{
    // ---- bpm <-> length ----
    assert (barSamplesForBpm (120.0, 4, 48000.0) == 96000);
    assert (barSamplesForBpm (60.0, 3, 44100.0) == 132300);
    assert (near (bpmFromLoop (96000, 1, 4, 48000.0), 120.0));
    assert (near (bpmFromLoop (192000, 2, 4, 48000.0), 120.0));
    assert (bpmFromLoop (0, 1, 4, 48000.0) == 0.0);
    assert (clampBpm (10.0) == MIN_BPM && clampBpm (999.0) == MAX_BPM && clampBpm (100.04) == 100.0);

    // ---- bars-per-loop inference (4/4, 48k) ----
    assert (inferBars (4 * 48000, 4, 48000.0) == 2);          // 4 s  -> 2 bars = 120 bpm
    assert (inferBars (2 * 48000, 4, 48000.0) == 1);          // 2 s  -> 1 bar  = 120
    assert (inferBars (8 * 48000, 4, 48000.0) == 4);          // 8 s  -> 4 bars = 120 (8 bars = 240 out of window)
    assert (inferBars (16 * 48000, 4, 48000.0) == 8);         // 16 s -> 8 bars = 120
    assert (inferBars (96000 * 3 / 2, 4, 48000.0) == 2);      // 3 s: 1 bar = 80 and 2 bars = 160 both fit; 160 is nearer 120 in log terms
    {
        const double b1 = bpmFromLoop (96000 * 3 / 2, 1, 4, 48000.0), b2 = bpmFromLoop (96000 * 3 / 2, 2, 4, 48000.0);
        assert (near (b1, 80.0) && near (b2, 160.0));
    }
    assert (inferBars (10 * 48000, 4, 48000.0) == 4);         // 10 s: 4 bars = 96 bpm
    assert (inferBars (3 * 48000, 3, 48000.0) == 2);          // 3/4: 2 bars of 3 beats in 3 s = 120 bpm
    assert (inferBars (1, 4, 48000.0) >= 1);                  // degenerate lengths never crash
    assert (inferBars (0, 4, 48000.0) == 1);

    // ---- shapes ----
    TempoState st;
    st.mode = Mode::SetTempo;
    st.bpm = 120.0;
    auto sh = makeShape (st, 0, 0, 48000.0);
    assert (sh.valid() && sh.periodSamples == 96000 && sh.beatsPerPeriod == 4 && sh.barSamples() == 96000);
    assert (near (sh.bpm (48000.0), 120.0));
    st.mode = Mode::Free;
    assert (! makeShape (st, 0, 0, 48000.0).valid());             // Free, no loop: no grid
    sh = makeShape (st, 4 * 96000, 4, 48000.0);                   // 4 bars
    assert (sh.valid() && sh.beatsPerPeriod == 16 && sh.barSamples() == 96000 && near (sh.bpm (48000.0), 120.0));
    {
        const auto packed = packShape (sh);
        assert (unpackShape (packed) == sh);
        assert (! unpackShape (0).valid());
        GridShape bad;
        assert (packShape (bad) == 0);
    }

    // ---- beat positions / bar:beat ----
    GridShape g3;                    // 3 beats over 100 samples -> beats at 0, 33, 66 (non-integer beat length)
    g3.periodSamples = 100; g3.beatsPerPeriod = 3; g3.beatsPerBar = 3;
    assert (beatPos (g3, 0) == 0 && beatPos (g3, 1) == 33 && beatPos (g3, 2) == 66 && beatPos (g3, 3) == 100);
    {
        std::vector<std::pair<int, int>> beats;
        forEachBeat (g3, 0, 250, [&] (int off, int b) { beats.push_back ({ off, b }); });
        const std::vector<std::pair<int, int>> want = { { 0, 0 }, { 33, 1 }, { 66, 2 }, { 100, 0 }, { 133, 1 }, { 166, 2 }, { 200, 0 }, { 233, 1 } };
        assert (beats == want);
        // block boundaries never lose / duplicate a beat
        std::vector<int64_t> abs;
        int64_t pos = 0;
        for (int n : { 7, 33, 1, 60, 99, 50 })
        {
            forEachBeat (g3, pos, n, [&] (int off, int) { abs.push_back (pos + off); });
            pos += n;
        }
        assert ((abs == std::vector<int64_t> { 0, 33, 66, 100, 133, 166, 200, 233 }));
        // negative positions (count-in): beat lands exactly where the period says
        std::vector<int> offs;
        forEachBeat (g3, -100, 100, [&] (int off, int) { offs.push_back (off); });
        assert ((offs == std::vector<int> { 0, 33, 66 }));
        offs.clear();
        forEachBeat (g3, -10, 20, [&] (int off, int) { offs.push_back (off); });
        assert ((offs == std::vector<int> { 10 }));
    }
    {
        GridShape g4; g4.periodSamples = 400; g4.beatsPerPeriod = 8; g4.beatsPerBar = 4;   // 2 bars of 4 beats, 50/beat
        auto bb = barBeatAt (g4, 0);   assert (bb.bar == 0 && bb.beat == 0);
        bb = barBeatAt (g4, 49);       assert (bb.bar == 0 && bb.beat == 0);
        bb = barBeatAt (g4, 50);       assert (bb.bar == 0 && bb.beat == 1);
        bb = barBeatAt (g4, 200);      assert (bb.bar == 1 && bb.beat == 0);
        bb = barBeatAt (g4, 399);      assert (bb.bar == 1 && bb.beat == 3);
        bb = barBeatAt (g4, 400);      assert (bb.bar == 2 && bb.beat == 0);
        bb = barBeatAt (g4, -1);       assert (bb.bar == -1 && bb.beat == 3);    // last beat of the count-in bar
        bb = barBeatAt (g4, -200);     assert (bb.bar == -1 && bb.beat == 0);
        // accent: beat 1 of every bar, also across period wraps
        std::vector<int> acc;
        forEachBeat (g4, 0, 800, [&] (int, int b) { acc.push_back (b); });
        assert ((acc == std::vector<int> { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 }));
    }

    // ---- click scheduling: sample-accurate across block boundaries ----
    {
        GridShape bar;                 // 120 bpm 4/4 at 48k
        bar.periodSamples = 96000; bar.beatsPerPeriod = 4; bar.beatsPerBar = 4;
        std::vector<int64_t> want;
        for (int64_t k = 0; k < 16; ++k) want.push_back (k * 24000);
        const auto a = renderOnsets (bar, 0, 16 * 24000 - 1, { 512 });
        const auto b = renderOnsets (bar, 0, 16 * 24000 - 1, { 1, 977, 64, 4096, 333 });
        const auto c = renderOnsets (bar, 0, 16 * 24000 - 1, { 24000 });          // block == beat
        assert (a == want && b == want && c == want);
        // starting mid-bar on an odd phase
        const auto d = renderOnsets (bar, 30001, 100000, { 480, 481, 1000 });
        std::vector<int64_t> wantD;
        for (int64_t p = 48000; p < 30001 + 100000; p += 24000) wantD.push_back (p - 30001);
        assert (d == wantD);
        // a click rings across a block boundary without a gap and without restarting
        Metronome m; m.prepare (48000.0);
        std::vector<float> whole (2000), parts (2000);
        float* w[1] = { whole.data() };
        m.render (w, 1, 2000, true, 0, bar, 1.0f);
        Metronome m2; m2.prepare (48000.0);
        float* p1[1] = { parts.data() }; float* p2[1] = { parts.data() + 700 };
        m2.render (p1, 1, 700, true, 0, bar, 1.0f);
        m2.render (p2, 1, 1300, true, 700, bar, 1.0f);
        assert (whole == parts);
        // accent is louder than a normal beat; level 0 is silent
        std::vector<float> acc (4000, 0.0f), nrm (4000, 0.0f);
        float* ca[1] = { acc.data() }; float* cn[1] = { nrm.data() };
        Metronome m3; m3.prepare (48000.0);
        m3.render (ca, 1, 4000, true, 0, bar, 1.0f);
        Metronome m4; m4.prepare (48000.0);
        m4.render (cn, 1, 4000, true, 24000, bar, 1.0f);
        float pa = 0, pn = 0;
        for (int i = 0; i < 4000; ++i) { pa = std::max (pa, std::fabs (acc[(size_t) i])); pn = std::max (pn, std::fabs (nrm[(size_t) i])); }
        assert (pa > pn && pn > 0.05f);
        assert (Metronome::levelToGain (0.0f) == 0.0f && Metronome::levelToGain (1.0f) <= 0.81f);
        // hasBase=false (not emitting): nothing new, no crash
        std::vector<float> silent (512, 0.0f);
        float* cs[1] = { silent.data() };
        Metronome m5; m5.prepare (48000.0);
        m5.render (cs, 1, 512, false, 0, bar, 1.0f);
        for (float v : silent) assert (v == 0.0f);
    }

    // ---- count-in start sample (pure arithmetic the engine uses): clicks at -total.., record at 0 ----
    {
        GridShape bar;
        bar.periodSamples = 96000; bar.beatsPerPeriod = 4; bar.beatsPerBar = 4;
        const auto onsets = renderOnsets (bar, -96000, 96000 + 100, { 512 });
        assert ((onsets == std::vector<int64_t> { 0, 24000, 48000, 72000, 96000 }));   // 4 count-in beats + the downbeat
    }

    // ---- first-loop snapping to whole bars (same rounding as later loops) ----
    {
        const int64_t bar = 96000;
        assert (LoopEngine::quantizedMultiplier (2 * bar + 100, bar, 64) == 2);        // slightly late: snaps down
        assert (LoopEngine::quantizedMultiplier (2 * bar + bar / 2, bar, 64) == 3);    // clearly into bar 3: rounds up
        assert (LoopEngine::quantizedMultiplier (bar - 5, bar, 64) == 1);
        assert (LoopEngine::quantizedMultiplier (10, bar, 64) == 1);                   // never zero bars
        assert (LoopEngine::quantizedMultiplier (100 * bar, bar, 64) == 64);           // capped
    }

    // ---- tap tempo ----
    {
        TapTempo t;
        assert (t.tap (0.0) == 0.0);                                    // one tap: nothing yet
        assert (near (t.tap (500.0), 120.0));
        assert (near (t.tap (1000.0), 120.0));
        assert (near (t.tap (1500.0), 120.0));
        // average over the LAST 4 taps only: the slow first interval has dropped out
        TapTempo u;
        u.tap (0.0); u.tap (1000.0);                                    // 60
        u.tap (1500.0); u.tap (2000.0); u.tap (2500.0);                 // window now 1000,1500,2000,2500 -> 500 ms
        assert (near (u.tap (3000.0), 120.0));
        // uneven taps average out: intervals 480, 520 -> 500 ms -> 120
        TapTempo v;
        v.tap (0.0); v.tap (480.0);
        assert (near (v.tap (1000.0), 120.0));
        // a gap > 2 s starts over
        TapTempo w;
        w.tap (0.0); w.tap (500.0);
        assert (w.tap (3000.0) == 0.0);                                 // 2.5 s gap: restart, single tap
        assert (near (w.tap (3400.0), 150.0));
        TapTempo e;
        e.tap (0.0);
        assert (near (e.tap (2000.0), MIN_BPM));                        // exactly 2 s is not a gap; 30 bpm clamps to 40
        TapTempo f;
        f.tap (0.0);
        assert (near (f.tap (100.0), MAX_BPM));                         // 600 bpm clamps
    }

    // ---- compound meters (6/8, 9/8, 12/8): the grid counts FELT beats ----
    {
        // 12/8 slow blues at 54 dotted quarters per minute: 4 felt beats, bar = 4 x 60/54 s
        const int64_t bar = barSamplesForBpm (54.0, 4, 48000.0);
        assert (bar == 213333);
        GridShape s;
        s.periodSamples = bar; s.beatsPerPeriod = 4; s.beatsPerBar = 4;
        int n = 0;
        int64_t last = -1;
        forEachBeat (s, 0, (int) bar, [&] (int off, int beatInBar)
        {
            assert (beatInBar == n);
            assert (off > last);
            last = off;
            ++n;
        });
        assert (n == 4);                                              // 4 clicks per 12/8 bar, not 12
        assert (std::fabs (s.bpm (48000.0) - 54.0) < 0.01);          // the grid's BPM is the felt-beat BPM
        assert (std::fabs (quarterBpm (54.0, true) - 81.0) < 1e-9);
        assert (signatureText (4, true) == "12/8" && signatureText (2, true) == "6/8" && signatureText (3, true) == "9/8");
        assert (displayNumerator (4, true) == 12 && displayDenominator (true) == 8 && displayDenominator (false) == 4);
        // loop snapping works on the same bar: a 2-bar first loop in 12/8 infers 2 bars at the same BPM
        assert (bpmFromLoop (2 * bar, 2, 4, 48000.0) > 53.99 && bpmFromLoop (2 * bar, 2, 4, 48000.0) < 54.01);
        // 6/8 at 60 dotted quarters: bar = 2 s
        assert (barSamplesForBpm (60.0, 2, 48000.0) == 96000);
        // beat lattice across blocks for a compound bar (count-in positions are negative)
        int clicks = 0;
        for (int64_t base = -bar; base < bar; base += 1000)
            forEachBeat (s, base, (int) std::min<int64_t> (1000, bar - base), [&] (int, int) { ++clicks; });
        assert (clicks == 8);                                        // 1 bar of count-in + 1 bar = 8 felt beats

        // state: JSON round trip, old files (no field) load as simple meters, compound caps at 4 beats
        TempoState t;
        t.mode = Mode::SetTempo; t.bpm = 54.0; t.beatsPerBar = 4; t.compound = true;
        TempoState r;
        assert (TempoState::fromJson (t.toJson(), r) && r == t && r.compound);
        TempoState simple;
        assert (TempoState::fromJson ("{\"mode\":\"set\",\"bpm\":100,\"beatsPerBar\":3}", simple) && ! simple.compound);
        assert (simple.toJson().find ("compound") == std::string::npos);   // simple meters keep the old file shape
        TempoState big;
        assert (TempoState::fromJson ("{\"mode\":\"set\",\"beatsPerBar\":7,\"compound\":true}", big) && big.compound && big.beatsPerBar == 4);
        TempoState bad;
        assert (TempoState::fromJson ("{\"mode\":\"set\",\"compound\":\"yes\"}", bad) && ! bad.compound);
        TempoState a = t, b = t;
        b.compound = false;
        assert (! (a == b));
        // UI cycle
        int bpb = 7; bool comp = false;
        cycleSignature (bpb, comp);
        assert (bpb == 2 && comp);       // 7/4 -> 6/8
        cycleSignature (bpb, comp); cycleSignature (bpb, comp);
        assert (bpb == 4 && comp);       // 12/8
        cycleSignature (bpb, comp);
        assert (bpb == 2 && ! comp);     // back to 2/4
    }

    // ---- TempoState JSON ----
    {
        TempoState s;
        s.mode = Mode::SetTempo; s.bpm = 97.5; s.beatsPerBar = 3; s.countInBars = 2; s.metronomeOn = true; s.clickLevel = 0.25f;
        TempoState r;
        assert (TempoState::fromJson (s.toJson(), r) && r == s);
        TempoState keep = s;
        assert (! TempoState::fromJson ("not json", keep) && keep == s);
        assert (! TempoState::fromJson ("{\"mode\":\"weird\"}", keep));
        TempoState c;
        assert (TempoState::fromJson ("{\"mode\":\"set\",\"bpm\":9999,\"beatsPerBar\":50,\"countInBars\":9,\"clickLevel\":7}", c));
        assert (c.bpm == MAX_BPM && c.beatsPerBar == MAX_BEATS_PER_BAR && c.countInBars == MAX_COUNT_IN_BARS && c.clickLevel == 1.0f);
        TempoState d;
        assert (TempoState::fromJson ("{\"mode\":\"free\"}", d) && d.bpm == DEFAULT_BPM && d.beatsPerBar == 4);   // missing fields keep defaults
    }

    // ---- LoopEngine: count-in arm is held until released, then starts exactly at forcedStartIn ----
    {
        TrackState ts;
        LoopEngine e (ts);
        e.prepare (48000.0, 512);
        std::vector<float> in (512), out0 (512), out1 (512);
        for (size_t i = 0; i < in.size(); ++i) in[i] = 0.5f;
        float* outs[2] = { out0.data(), out1.data() };
        e.armRecordingForCountIn();
        assert (e.getState() == LoopState::Armed);
        MasterTimeline tl;
        for (int b = 0; b < 4; ++b)                                    // held: never starts, whatever the timeline says
            e.processBlock (in.data(), outs, 2, 512, 1.0f, 1.0f, 0.0f, tl);
        assert (e.getState() == LoopState::Armed);
        ts.holdArm.store (false);                                      // engine releases: 700 samples to go
        tl.forcedStartIn = 700;
        e.processBlock (in.data(), outs, 2, 512, 1.0f, 1.0f, 0.0f, tl);
        assert (e.getState() == LoopState::Armed);
        tl.forcedStartIn = 188;                                        // the engine keeps passing the remaining count (ignored after planning)
        e.processBlock (in.data(), outs, 2, 512, 1.0f, 1.0f, 0.0f, tl);
        assert (e.getState() == LoopState::Recording);
        assert (ts.recordPos.load() == 512 - 188);                     // started at sample 188 of the second block
        assert (e.cancelArm() == false);
    }

    std::puts ("TempoTests passed");
    return 0;
}
