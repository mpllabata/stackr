// End-to-end drum tests through the REAL AudioEngine callback (no audio device):
//  - drums are never in a recorded loop (they are added to the output after the tracks consumed the input)
//  - count-in from the drums: loop starts exactly on the drums' downbeat, no click while drums play
//  - "with first loop": drums start on the recording's first sample
//  - drums already running: the first loop waits for their next downbeat
//  - drums started while loops play land on a bar line of the master clock; drums stay locked over loop wraps
//  - "count-in only" stops the drums when the loop starts
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Drums/DrumPattern.h"
#include "FakeDrumInstrument.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <set>
#include <vector>

using namespace drums;

#define CHECK(c) do { if (! (c)) { std::printf ("CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

namespace
{
constexpr double SR = 48000.0;
constexpr int64_t BAR = 96000;   // 120 bpm, 4/4

float inputAt (int64_t i) { return 0.3f * std::sin ((float) (i % 4800) * 2.0f * 3.14159265f / 4800.0f * 7.0f) + 0.001f; }

std::unique_ptr<AudioEngine>& enginePtr()
{
    static std::unique_ptr<AudioEngine> e;
    return e;
}
AudioEngine& sharedEngine()
{
    if (! enginePtr())
        enginePtr() = std::make_unique<AudioEngine>();
    return *enginePtr();
}

Event ev (int tick, int note, int vel = 100)
{
    Event e;
    e.tick = tick; e.note = (uint8_t) note; e.velocity = (uint8_t) vel;
    return e;
}

std::unique_ptr<Groove> testGroove()
{
    auto g = std::make_unique<Groove>();
    g->id = "t-1"; g->name = "Test"; g->beatsPerBar = 4; g->bpm = 120;
    g->beat.bars = { { ev (0, 36), ev (480, 38), ev (1000, 42, 70), ev (1913, 42, 40) },
                     { ev (0, 36), ev (700, 43), ev (1440, 38) } };
    g->hasFill = true;
    g->fill.bars = { { ev (0, 43), ev (240, 43), ev (1700, 43) } };
    return g;
}

std::unique_ptr<Kit> impulseKit()
{
    auto k = std::make_unique<Kit>();
    k->sampleRate = SR;
    Sample s;
    s.left.assign (32, 0.0f);
    s.right.assign (32, 0.0f);
    s.left[0] = s.right[0] = 1.0f;
    const int imp = k->addSample (std::move (s));
    for (int note : { 36, 37, 38, 42, 43, 44, 46, 47, 49, 50, 51 })
    {
        Piece p;
        p.note = note;
        Layer l;
        l.samples = { imp };
        p.layers.push_back (l);
        k->addPiece (std::move (p));
    }
    return k;
}

/** Absolute sample positions of every groove event for drums whose bar index `firstBar` starts at `startAbs`,
    until `endAbs`. fillEvery > 0: bars with index % fillEvery == fillEvery - 1 play the fill. */
std::set<int64_t> expectedHits (const Groove& g, int64_t startAbs, int64_t endAbs, int firstBar = 0, int fillEvery = 0)
{
    std::set<int64_t> out;
    for (int64_t k = 0; startAbs + k * BAR < endAbs; ++k)
    {
        const int64_t bar = firstBar + k;
        const bool fill = fillEvery > 0 && g.hasFill && bar % fillEvery == fillEvery - 1;
        const auto& evs = fill ? g.fill.bars[0] : g.beat.bars[(size_t) (bar % g.beat.numBars())];
        for (const auto& e : evs)
        {
            const int64_t h = startAbs + k * BAR + tickToSample (e.tick, BAR, g.barTicks());
            if (h < endAbs)
                out.insert (h);
        }
    }
    return out;
}

/** Drums that played one pre-roll bar (count-in / waiting) from `preStart` and whose bar 0 is the loop's bar 0 at `loopStart`. */
std::set<int64_t> expectedWithPreroll (const Groove& g, int64_t preStart, int64_t loopStart, int64_t endAbs, int fillEvery = 0)
{
    auto a = expectedHits (g, preStart, loopStart);
    const auto b = expectedHits (g, loopStart, endAbs, 0, fillEvery);
    a.insert (b.begin(), b.end());
    return a;
}

struct Rig
{
    AudioEngine& eng = sharedEngine();
    int64_t pos = 0;
    std::vector<float> in, outL, outR;
    std::set<int64_t> nonZero;            // every output sample position (left) that is not exactly 0
    std::unique_ptr<Groove> groove;
    bool silentInput = false;

    Rig()
    {
        eng.getTempo().metronomeOn.store (false);
        eng.getTempo().publishShape ({});
        eng.getTempo().clickLevel.store (0.6f);
        eng.getAudioState().measuredLatencySamples.store (-1);
        eng.getAudioState().latencyMeasureRequested.store (false);
        for (int t = 0; t < AudioEngine::NUM_TRACKS; ++t) eng.getTrackState (t).volume.store (1.0f);
        eng.prepareForTesting (SR, 1024);
        eng.getAudioState().roundTripLatencyMs.store (0.0);
        eng.getAudioState().monitorGain.store (0.0f);   // output = loops + click + drums only
        in.resize (1024); outL.resize (1024); outR.resize (1024);

        tempo::GridShape s;
        s.periodSamples = BAR; s.beatsPerPeriod = 4; s.beatsPerBar = 4;
        eng.getTempo().publishShape (s);

        auto g = testGroove();
        groove = testGroove();
        eng.getDrums().collectGarbage();     // the shared engine's retired objects from the previous scenario
        eng.getDrums().publishKit (impulseKit());
        eng.getDrums().publishGroove (std::move (g));
        eng.getDrums().control().level.store (1.0f);
        eng.getDrums().control().humanise.store (0.0f);
        eng.getDrums().control().busBypass.store (true);   // exact onsets (the bus has its own tests)
        eng.getDrums().control().fillEvery.store (0);
    }

    void block (int n)
    {
        for (int i = 0; i < n; ++i) in[(size_t) i] = silentInput ? 0.0f : inputAt (pos + i);
        const float* ins[1] = { in.data() };
        float* outs[2] = { outL.data(), outR.data() };
        eng.getDrums().collectGarbage();     // the message thread's 60 Hz tick
        eng.audioDeviceIOCallbackWithContext (ins, 1, outs, 2, n, {});
        for (int i = 0; i < n; ++i)
            if (outL[(size_t) i] != 0.0f)
                nonZero.insert (pos + i);
        pos += n;
    }
    void run (int64_t samples, int blockSize)
    {
        while (samples > 0)
        {
            const int n = (int) std::min<int64_t> (blockSize, samples);
            block (n);
            samples -= n;
        }
    }
    LoopState state (int t) { return eng.getLoopEngine (t).getState(); }
    drums::DrumControl& ctl() { return eng.getDrums().control(); }

    /** What the UI does when a count-in recording is requested. */
    void pressRecordWithCountIn (int bars = 1)
    {
        eng.getLoopEngine (0).armRecordingForCountIn();
        eng.getTempo().requestCountIn (0, bars);
    }
};

bool onlyHits (const std::set<int64_t>& got, const std::set<int64_t>& hits, int64_t from, int64_t to, int64_t* firstBad = nullptr)
{
    for (auto s : got)
        if (s >= from && s < to && hits.count (s) == 0)
        {
            if (firstBad != nullptr) *firstBad = s;
            return false;
        }
    return true;
}

// 1. After-count-in: drums ARE the count-in; the loop starts on their downbeat; the recording has no drums.
void afterCountIn (int blockSize)
{
    Rig r;
    r.run (3 * 777, blockSize);
    const int64_t press = r.pos;
    r.pressRecordWithCountIn (1);
    r.ctl().requestStart (StartKind::AtBoundary);
    r.run (BAR + blockSize * 4, blockSize);
    CHECK (r.state (0) == LoopState::Recording);
    r.run (BAR, blockSize);                      // one recorded bar
    const int64_t recorded = r.eng.getTrackState (0).recordPos.load();
    CHECK (recorded == r.pos - (press + BAR));   // started on the exact downbeat of the drums

    // drums started on the first sample of the press block and every output sample is a groove hit
    const auto hits = expectedWithPreroll (*r.groove, press, press + BAR, r.pos);
    CHECK (r.nonZero.count (press) == 1);        // kick on the downbeat (the press block)
    CHECK (r.nonZero.count (press + BAR) == 1);  // bar 2 of the groove = the recording's downbeat
    int64_t bad = -1;
    if (! onlyHits (r.nonZero, hits, 0, r.pos, &bad))
    {
        std::printf ("block %d: unexpected output sample at %lld (rel %lld)\n", blockSize, (long long) bad, (long long) (bad - press));
    }
    CHECK (onlyHits (r.nonZero, hits, 0, r.pos, &bad));   // no click: the drums replace the count-in
    for (auto h : hits) CHECK (r.nonZero.count (h) == 1);

    // drums are not in the recorded loop: it is the raw input, sample for sample
    const auto& buf = r.eng.getLoopEngine (0).getLoopBuffer();
    for (int64_t i = 0; i < recorded; ++i)
        CHECK (buf.getSample (0, (int) i) == inputAt (press + BAR + i));
}

// 1b. Same count-in, but the drums are played by a hosted instrument plugin with `latency` samples of look-ahead:
// the loop still starts on the drums' downbeat, the recording is still the raw input (no drums), and what you
// HEAR from the plugin lands on the groove grid (the very first downbeat can't be sent early: `latency` late).
void afterCountInPlugin (int blockSize, int latency)
{
    Rig r;
    auto fake = std::make_unique<FakeDrumInstrument> (latency);
    auto* f = fake.get();
    CHECK (r.eng.getDrums().instrument().install (std::move (fake), {}).isEmpty());
    r.ctl().useInstrument.store (true);

    r.run (3 * 777, blockSize);
    const int64_t press = r.pos;
    r.pressRecordWithCountIn (1);
    r.ctl().requestStart (StartKind::AtBoundary);
    r.run (BAR + blockSize * 4, blockSize);
    CHECK (r.state (0) == LoopState::Recording);
    r.run (BAR, blockSize);
    const int64_t recorded = r.eng.getTrackState (0).recordPos.load();
    CHECK (recorded == r.pos - (press + BAR));                  // started on the exact downbeat of the drums

    const auto hits = expectedWithPreroll (*r.groove, press, press + BAR, r.pos);
    std::set<int64_t> heard;
    for (auto h : hits) heard.insert (h == press ? h + latency : h);
    CHECK (f->blocks.load() > 0 && ! f->noteOns.empty());
    for (auto h : heard)
        if (h < r.pos - 1) CHECK (r.nonZero.count (h) == 1);     // every hit heard exactly on the grid
    for (auto s : r.nonZero) CHECK (heard.count (s) == 1);       // nothing else is audible (no click, no kit)
    const auto& buf = r.eng.getLoopEngine (0).getLoopBuffer();
    for (int64_t i = 0; i < recorded; ++i)
        CHECK (buf.getSample (0, (int) i) == inputAt (press + BAR + i));   // the plugin never reaches the loop

    r.ctl().useInstrument.store (false);
    r.eng.getDrums().instrument().uninstall();
    r.run (blockSize * 2, blockSize);
    r.eng.getDrums().collectGarbage();
}

// 2. Two bars recorded to the grid, then the loop plays: drums stay locked to the loop bars all the way.
void lockedOverLoopWraps()
{
    Rig r;
    r.silentInput = true;      // loop playback is silent: output = drums only
    r.run (5000, 480);
    const int64_t press = r.pos;
    r.pressRecordWithCountIn (1);
    r.ctl().requestStart (StartKind::AtBoundary);
    r.run (BAR + 480, 480);
    CHECK (r.state (0) == LoopState::Recording);
    const int64_t recStart = press + BAR;
    r.run (2 * BAR + 3000 - 480, 480);           // 2 bars + a late press
    auto& le = r.eng.getLoopEngine (0);
    le.stopRecordingToGrid (BAR, 64);
    CHECK (le.getLoopLengthSamples() == 2 * BAR);
    r.eng.setMasterLength (le.getLoopLengthSamples(), 0);
    le.captureSnapshotAfterGridStop();
    r.run (6 * BAR, 700);
    const int64_t end = r.pos;

    // The drum phase never moved: every output sample over the whole run is a groove hit of the continuous pattern
    const auto hits = expectedWithPreroll (*r.groove, press, recStart, end);
    int64_t bad = -1;
    if (! onlyHits (r.nonZero, hits, 0, end, &bad))
        std::printf("locked: bad sample rel %lld\n", (long long) (bad - press));
    CHECK (onlyHits (r.nonZero, hits, 0, end, &bad));
    for (auto h : hits)
        if (h < end - 2000) CHECK (r.nonZero.count (h) == 1);
    CHECK (recStart == press + BAR);
    CHECK (r.ctl().running.load());
}

// 3. "With first loop": the count-in is the click, the drums start with the recording.
void withFirstLoop()
{
    Rig r;
    r.eng.getTempo().clickLevel.store (1.0f);
    r.run (4096, 512);
    const int64_t press = r.pos;
    r.ctl().requestStart (StartKind::AtLoopStart);
    r.pressRecordWithCountIn (1);
    r.run (BAR - 1024, 512);
    CHECK (r.ctl().armed.load() && ! r.ctl().running.load());
    CHECK (r.nonZero.size() > 100);                    // the count-in click sounds
    r.run (4096, 512);
    CHECK (r.ctl().running.load() && ! r.ctl().armed.load());
    const int64_t recStart = press + BAR;
    const auto hits = expectedHits (*r.groove, recStart, r.pos);
    for (auto h : hits) { if (r.nonZero.count (h) != 1) std::printf ("missing hit rel %lld (recStart rel 0), pos rel %lld\n", (long long) (h - recStart), (long long) (r.pos - recStart)); CHECK (r.nonZero.count (h) == 1); }       // drums on the recording's first sample onwards
    CHECK (r.nonZero.count (recStart) == 1);
    // and nothing from the drums before the recording starts (the count-in clicks are not drum hits: all of them
    // sit before the recording start)
    CHECK (r.nonZero.upper_bound (recStart - 1) != r.nonZero.end() && *r.nonZero.lower_bound (recStart) == recStart);
    CHECK (r.eng.getTrackState (0).recordPos.load() == r.pos - recStart);
}

// 4. Drums already running: the first loop waits for the next downbeat (no extra count-in bar).
void loopWaitsForRunningDrums()
{
    Rig r;
    r.silentInput = false;
    r.run (2000, 512);
    const int64_t drumStart = r.pos;
    r.ctl().requestStart (StartKind::Immediate);
    r.run (BAR * 3 / 10, 512);                         // 0.3 bar in
    const int64_t press = r.pos;
    r.pressRecordWithCountIn (2);                      // 2 bars of count-in configured: the running drums win
    r.run (BAR, 512);
    const int64_t recStart = drumStart + BAR;
    CHECK (r.state (0) == LoopState::Recording);
    CHECK (r.eng.getTrackState (0).recordPos.load() == r.pos - recStart);
    CHECK (recStart > press && recStart - press < BAR);
    // the click never sounded: only drum hits in the output
    const auto hits = expectedWithPreroll (*r.groove, drumStart, recStart, r.pos);
    CHECK (onlyHits (r.nonZero, hits, 0, r.pos));
}

// 5. Loops playing: starting the drums lands on a bar line of the master clock.
void drumsJoinPlayingLoops()
{
    Rig r;
    r.run (3000, 512);
    r.eng.getLoopEngine (0).startRecording();
    const int64_t recStart = r.pos;
    r.run (2 * BAR + 1000, 512);
    auto& le = r.eng.getLoopEngine (0);
    le.stopRecordingToGrid (BAR, 64);
    r.eng.setMasterLength (le.getLoopLengthSamples(), 0);
    le.captureSnapshotAfterGridStop();
    r.eng.getTrackState (0).volume.store (0.0f);       // keep the loop out of the output
    r.run (BAR / 3, 512);
    r.nonZero.clear();
    r.ctl().requestStart (StartKind::AtBoundary);
    r.run (4 * BAR, 333);
    // first drum hit = the next bar line of the master clock (recorded start + k * BAR)
    CHECK (! r.nonZero.empty());
    const int64_t first = *r.nonZero.begin();
    CHECK ((first - recStart) % BAR == 0);
    CHECK (first > recStart + 2 * BAR);
    const auto hits = expectedHits (*r.groove, first, r.pos, (int) ((first - recStart) / BAR));   // bars count from the loop's bar 0
    CHECK (onlyHits (r.nonZero, hits, 0, r.pos));
}

// 6. Pause/resume of the loops resets the master clock: drums pull back onto the loop's bar lines.
void drumsFollowResumedLoop()
{
    Rig r;
    r.silentInput = true;
    r.run (3000, 512);
    r.eng.getLoopEngine (0).startRecording();
    r.ctl().requestStart (StartKind::Immediate);
    r.run (BAR + 5000, 512);
    auto& le = r.eng.getLoopEngine (0);
    le.stopRecordingToGrid (BAR, 64);
    r.eng.setMasterLength (le.getLoopLengthSamples(), 0);
    le.captureSnapshotAfterGridStop();
    r.run (BAR, 512);
    le.stop();                                         // timeline parks at 0 ...
    r.run (BAR / 2 + 12345, 512);                      // ... while the drums keep going
    le.resume();
    r.run (512, 512);
    // after the first resumed block the drums sit on the master clock again: position == clock (+ nothing)
    const int64_t drumPos = r.ctl().pos.load();
    const int64_t loopPos = r.eng.getTrackState (0).playbackPos.load();
    CHECK (drumPos % BAR == loopPos % BAR);
}

// 7. Count-in only: the drums stop when the loop starts.
void countInOnly()
{
    Rig r;
    r.run (1500, 500);
    const int64_t press = r.pos;
    r.ctl().stopAtLoopStart.store (true);
    r.pressRecordWithCountIn (1);
    r.ctl().requestStart (StartKind::AtBoundary);
    r.run (BAR + 3000, 500);
    CHECK (r.state (0) == LoopState::Recording);
    CHECK (! r.ctl().running.load());
    r.nonZero.clear();
    r.run (2 * BAR, 500);
    CHECK (r.nonZero.empty());                         // silent after the count-in
    CHECK (press >= 0);
}

// 7b. Fills every 4 bars count from the LOOP's bar 0, not from the drum start (1 bar of count-in pre-roll).
void fillsCountFromLoop()
{
    Rig r;
    r.silentInput = true;
    r.ctl().fillEvery.store (4);
    r.run (3000, 480);
    const int64_t press = r.pos;
    r.pressRecordWithCountIn (1);
    r.ctl().requestStart (StartKind::AtBoundary);
    r.run (BAR + 480, 480);
    CHECK (r.state (0) == LoopState::Recording);
    const int64_t recStart = press + BAR;
    r.run (6 * BAR, 480);
    const auto hits = expectedWithPreroll (*r.groove, press, recStart, r.pos, 4);
    int64_t bad = -1;
    if (! onlyHits (r.nonZero, hits, 0, r.pos, &bad))
        std::printf ("fills: bad sample rel loop %lld\n", (long long) (bad - recStart));
    CHECK (onlyHits (r.nonZero, hits, 0, r.pos, &bad));
    // loop bar 3 is the fill (tom at tick 240), loop bar 2 is not
    CHECK (r.nonZero.count (recStart + 3 * BAR + tickToSample (240, BAR, 1920)) == 1);
    CHECK (r.nonZero.count (recStart + 2 * BAR + tickToSample (240, BAR, 1920)) == 0);
    CHECK (r.nonZero.count (recStart + 4 * BAR + tickToSample (240, BAR, 1920)) == 0);
}

// 7c. A cancelled count-in / clear-all leaves no armed drums behind.
void cancelledCountInDisarms()
{
    Rig r;
    r.run (2048, 512);
    r.ctl().requestStart (StartKind::AtLoopStart);
    r.pressRecordWithCountIn (1);
    r.run (BAR / 2, 512);
    CHECK (r.ctl().armed.load());
    CHECK (r.eng.getLoopEngine (0).cancelArm());       // second press during the count-in
    r.run (2048, 512);                                 // let a ringing click finish
    const size_t quiet = r.nonZero.size();
    r.run (3 * BAR, 512);
    CHECK (! r.ctl().armed.load() && ! r.ctl().running.load());
    CHECK (r.nonZero.size() == quiet);                 // nothing played afterwards: the drums never came in

    // clear-all path (message thread request)
    Rig q;
    q.ctl().requestStart (StartKind::AtLoopStart);
    q.run (1024, 512);
    CHECK (q.ctl().armed.load());
    q.ctl().requestCancelArm();
    q.run (512, 512);
    CHECK (! q.ctl().armed.load());
}

// 8. Preview needs no grid and never touches the loops.
void previewInFreeMode()
{
    Rig r;
    r.eng.getTempo().publishShape ({});                // Free mode, no loop
    r.eng.getDrums().publishPreview (testGroove());
    r.run (2048, 512);
    r.ctl().startPreview (BAR / 2);
    r.run (BAR, 512);
    CHECK (r.ctl().previewRunning.load());
    CHECK (r.nonZero.count (2048) == 1);
    CHECK (r.state (0) == LoopState::Empty);
}

// 9. The drum level scales the output; latency measurement mutes the drums.
void levelAndLatencyMeasure()
{
    Rig r;
    r.ctl().level.store (0.0f);
    r.ctl().requestStart (StartKind::Immediate);
    r.run (BAR, 512);
    CHECK (r.nonZero.empty());
    r.ctl().level.store (1.0f);
    r.eng.getAudioState().latencyMeasureRequested.store (true);
    r.block (512);                                     // output = the 8-sample pulse only
    for (int i = 8; i < 512; ++i)
        CHECK (r.outL[(size_t) i] == 0.0f);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    afterCountIn (480);
    afterCountIn (512);
    afterCountIn (97);
    afterCountInPlugin (480, 0);
    afterCountInPlugin (512, 240);
    afterCountInPlugin (97, 1000);
    lockedOverLoopWraps();
    withFirstLoop();
    loopWaitsForRunningDrums();
    drumsJoinPlayingLoops();
    drumsFollowResumedLoop();
    countInOnly();
    fillsCountFromLoop();
    cancelledCountInDisarms();
    previewInFreeMode();
    levelAndLatencyMeasure();
    enginePtr().reset();
    std::puts ("DrumEngineTests passed");
    return 0;
}
