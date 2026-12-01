// End-to-end tempo tests through the REAL AudioEngine callback (no audio device):
//  - count-in: click for N bars, the first loop starts on the downbeat sample, exactly
//  - the click is never in a recorded loop (it is mixed into the output after the tracks ran)
//  - the first loop in Set-tempo mode snaps to whole bars and the click/loop stay phase-locked
#include "../Source/Audio/AudioEngine.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace
{
constexpr double SR = 48000.0;
constexpr int64_t BAR = 96000;   // 120 bpm, 4/4

float inputAt (int64_t i) { return 0.3f * std::sin ((float) (i % 4800) * 2.0f * 3.14159265f / 4800.0f * 7.0f) + 0.001f; }

// One engine for the whole file (its loop buffers are ~700 MB); each case resets it.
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

struct Rig
{
    AudioEngine& eng = sharedEngine();
    int64_t pos = 0;                       // absolute sample index of the next block
    std::vector<float> in, outL, outR;
    std::vector<float> outputAll;          // left output, every sample rendered
    std::vector<int64_t> onsets;           // click onsets in the output (absolute)
    int64_t lastNonZero = -100000;

    Rig()
    {
        eng.getTempo().metronomeOn.store (false);
        eng.getTempo().publishShape ({});
        eng.getTempo().clickLevel.store (0.6f);
        eng.getAudioState().measuredLatencySamples.store (-1);
        eng.getAudioState().latencyMeasureRequested.store (false);
        for (int t = 0; t < AudioEngine::NUM_TRACKS; ++t) eng.getTrackState (t).volume.store (1.0f);
        eng.prepareForTesting (SR, 1024);   // clears loops, rt clocks and count-in state
        eng.getAudioState().roundTripLatencyMs.store (0.0);   // (prepare derives it from the buffer size)
        eng.getAudioState().monitorGain.store (0.0f);   // output = loops + click only
        in.resize (1024); outL.resize (1024); outR.resize (1024);
    }

    void block (int n)
    {
        for (int i = 0; i < n; ++i) in[(size_t) i] = inputAt (pos + i);
        const float* ins[1] = { in.data() };
        float* outs[2] = { outL.data(), outR.data() };
        eng.audioDeviceIOCallbackWithContext (ins, 1, outs, 2, n, {});
        for (int i = 0; i < n; ++i)
        {
            outputAll.push_back (outL[(size_t) i]);
            if (std::fabs (outL[(size_t) i]) > 1e-9f)
            {
                if (pos + i - lastNonZero > 200)
                    onsets.push_back (pos + i);
                lastNonZero = pos + i;
            }
        }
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
};

void setSetTempo (Rig& r, bool metronome, float level = 1.0f)
{
    tempo::GridShape s;
    s.periodSamples = BAR; s.beatsPerPeriod = 4; s.beatsPerBar = 4;
    r.eng.getTempo().publishShape (s);
    r.eng.getTempo().metronomeOn.store (metronome);
    r.eng.getTempo().clickLevel.store (level);
}

void countInScenario (int blockSize, bool metronomeOn)
{
    Rig r;
    setSetTempo (r, metronomeOn);
    r.run (3 * 777, blockSize);            // idle for a while so the press lands mid-buffer

    // "Press record": arm-and-hold, then the count-in request (the order MainComponent uses).
    const int64_t pressBlockStart = r.pos;
    r.onsets.clear();
    r.eng.getLoopEngine (0).armRecordingForCountIn();
    r.eng.getTempo().requestCountIn (0, 1);

    // Count in; recording must begin at exactly pressBlockStart + BAR.
    int64_t startSample = -1;
    while (r.pos < pressBlockStart + BAR + 4 * blockSize && startSample < 0)
    {
        const int64_t before = r.pos;
        r.block (blockSize);
        if (r.state (0) == LoopState::Recording)
            startSample = pressBlockStart + BAR;   // verified through recordPos below
        (void) before;
    }
    assert (startSample >= 0);
    r.run (BAR / 2, blockSize);                  // half a bar of recording

    const int64_t recorded = r.eng.getTrackState (0).recordPos.load();
    assert (recorded == r.pos - (pressBlockStart + BAR));          // started on the exact downbeat sample

    // The recorded loop is the raw input from the downbeat on -- no click in it.
    const auto& buf = r.eng.getLoopEngine (0).getLoopBuffer();
    for (int64_t i = 0; i < recorded; ++i)
        assert (buf.getSample (0, (int) i) == inputAt (pressBlockStart + BAR + i));

    // Count-in clicks sit on the beats: 4 count-in beats + the downbeat; the click that follows
    // (metronome on) keeps the beat grid anchored at recorded sample 0.
    std::vector<int64_t> want;
    for (int k = 0; k <= 4; ++k) want.push_back (pressBlockStart + k * 24000);
    if (metronomeOn)
        for (int k = 5; pressBlockStart + k * 24000 < r.pos; ++k) want.push_back (pressBlockStart + k * 24000);
    if (r.onsets != want)
    {
        std::printf ("block %d metro %d press %lld\n got:", blockSize, (int) metronomeOn, (long long) pressBlockStart);
        for (auto o : r.onsets) std::printf (" %lld", (long long) (o - pressBlockStart));
        std::printf ("\n want:");
        for (auto o : want) std::printf (" %lld", (long long) (o - pressBlockStart));
        std::printf ("\n");
    }
    assert (r.onsets == want);
}

void firstLoopScenario (int64_t recordLength, int64_t expectedBars)
{
    Rig r;
    setSetTempo (r, true);
    r.run (5000, 480);

    r.eng.getLoopEngine (0).startRecording();
    const int64_t recStart = r.pos;
    r.onsets.clear();
    r.run (recordLength, 480);

    // Metronome beat 1 is exactly recorded sample 0, and the click plays during the recording.
    assert (! r.onsets.empty() && r.onsets.front() == recStart);

    const int64_t recorded = r.eng.getTrackState (0).recordPos.load();
    auto& le = r.eng.getLoopEngine (0);
    le.stopRecordingToGrid (BAR, 64);
    const int64_t len = le.getLoopLengthSamples();
    assert (len == expectedBars * BAR);
    r.eng.setMasterLength (len, 0);
    r.eng.getTrackState (0).volume.store (0.0f);   // keep the loop out of the output so only clicks are visible

    r.run (333, 333);                              // AUD-L1: the volume ramps to 0 across a block; let it finish before listening for clicks
    r.onsets.clear();
    const int64_t afterStop = r.pos;
    r.run (3 * len, 333);

    // Playhead continuity: the loop continues from recordedSamples % length.
    const int64_t expectPos = (recorded + 333 + 3 * len) % len;
    assert (r.eng.getTrackState (0).playbackPos.load() == expectPos);

    // Click stays on the beat lattice anchored at the recording start, with no gap or double beat.
    assert (! r.onsets.empty());
    int64_t k = (afterStop - recStart + 23999) / 24000;       // first beat at or after the stop
    for (auto o : r.onsets)
    {
        if (o != recStart + k * 24000) std::printf ("len %lld recorded %lld afterStop-recStart %lld: onset-recStart %lld expected %lld\n", (long long) len, (long long) recorded, (long long) (afterStop - recStart), (long long) (o - recStart), (long long) (k * 24000));
        assert (o == recStart + k * 24000);
        ++k;
    }
    assert ((int64_t) r.onsets.size() >= 3 * len / 24000 - 1);
}


// Compound meters through the real callback. The grid counts FELT beats: a 12/8 bar is 4 dotted-quarter beats, a 6/8 bar 2.
// `bar` = samples per bar, `beats` = felt beats per bar. Click = one per felt beat (accent on beat 1), count-in = one bar of those
// clicks, the first loop snaps to whole bars.
void compoundMeterScenario (int64_t bar, int beats, double feltBpm)
{
    const int64_t beatLen = bar / beats;
    assert (std::llabs (bar - (int64_t) std::llround (60.0 / feltBpm * beats * SR)) <= 1);   // bar length from the felt-beat BPM

    auto setShape = [&] (Rig& r, bool metronome)
    {
        tempo::GridShape s;
        s.periodSamples = bar; s.beatsPerPeriod = beats; s.beatsPerBar = beats;
        r.eng.getTempo().publishShape (s);
        r.eng.getTempo().metronomeOn.store (metronome);
        r.eng.getTempo().clickLevel.store (1.0f);
    };
    auto peakAfter = [] (const Rig& r, int64_t onset)
    {
        float p = 0.0f;
        for (int64_t i = onset; i < onset + 1200 && i < (int64_t) r.outputAll.size(); ++i)
            p = std::max (p, std::fabs (r.outputAll[(size_t) i]));
        return p;
    };

    // idle click: `beats` clicks per bar, evenly spaced on the felt beats, beat 1 accented, no subdivision clicks
    {
        Rig r;
        setShape (r, true);
        r.run (2 * bar, 480);
        assert ((int) r.onsets.size() == 2 * beats);
        for (size_t i = 1; i < r.onsets.size(); ++i)
            assert (std::llabs ((r.onsets[i] - r.onsets[i - 1]) - beatLen) <= 1);
        const float accent = peakAfter (r, r.onsets[0]), normal = peakAfter (r, r.onsets[1]);
        assert (accent > normal * 1.2f);                                         // beat 1 louder than the others
        for (int b = 0; b < 2; ++b)
            assert (peakAfter (r, r.onsets[(size_t) (b * beats)]) > normal * 1.2f);   // and again on the next bar's beat 1
        for (int k = 1; k < beats; ++k)
            assert (std::fabs (peakAfter (r, r.onsets[(size_t) k]) - normal) < 0.05f);
    }

    // count-in: one bar = `beats` clicks plus the downbeat, the loop starts exactly one bar after the press
    {
        Rig r;
        setShape (r, false);
        r.run (3 * 777, 512);
        const int64_t press = r.pos;
        r.onsets.clear();
        r.eng.getLoopEngine (0).armRecordingForCountIn();
        r.eng.getTempo().requestCountIn (0, 1);
        r.run (bar + 3000, 512);
        assert (r.state (0) == LoopState::Recording);
        assert (r.eng.getTrackState (0).recordPos.load() == r.pos - (press + bar));
        assert ((int) r.onsets.size() >= beats + 1);
        for (int k = 0; k <= beats; ++k)
            assert (std::llabs (r.onsets[(size_t) k] - (press + k * beatLen)) <= 1);
    }

    // first loop snaps to whole bars: 2.4 bars -> 3, 2.1 bars -> 2, a short one -> 1
    for (auto [len, want] : { std::pair<int64_t, int64_t> { bar * 24 / 10, 3 }, { bar * 21 / 10, 2 }, { bar / 3, 1 } })
    {
        Rig r;
        setShape (r, false);
        r.run (5000, 480);
        r.eng.getLoopEngine (0).startRecording();
        r.run (len, 480);
        auto& le = r.eng.getLoopEngine (0);
        le.stopRecordingToGrid (bar, 64);
        assert (le.getLoopLengthSamples() == want * bar);
    }
}

// Any device restart (prepareAudio) must bump prepareEpoch so the UI resets its mirror of the cleared loops.
void prepareEpochScenario()
{
    Rig r;
    auto& st = sharedEngine().getAudioState();
    const auto before = st.prepareEpoch.load();
    sharedEngine().prepareForTesting (SR, 256);   // same rate, new buffer size
    assert (st.prepareEpoch.load() != before);
    assert (sharedEngine().getMasterSamplesToBoundary() < 0);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    prepareEpochScenario();
    compoundMeterScenario (213333, 4, 54.0);   // 12/8 slow blues: 4 dotted-quarter beats at 54/min
    compoundMeterScenario (96000, 2, 60.0);    // 6/8 at 60 dotted quarters: 2 beats
    // Count-in: a block size that divides the bar, one that does not, and a tiny one.
    countInScenario (480, false);
    countInScenario (512, true);
    countInScenario (97, true);

    // First loop on the grid: 2.4 bars rounds up to 3, 2.1 bars snaps down to 2, a short one is 1 bar.
    firstLoopScenario (BAR * 24 / 10, 3);
    firstLoopScenario (BAR * 21 / 10, 2);
    firstLoopScenario (BAR / 3, 1);

    // Cancel: dropping the armed track stops the count-in clicks within a block.
    {
        Rig r;
        setSetTempo (r, false);
        r.run (1024, 256);
        r.eng.getLoopEngine (0).armRecordingForCountIn();
        r.eng.getTempo().requestCountIn (0, 2);
        r.run (30000, 256);                                      // first count-in beat has sounded
        assert (r.state (0) == LoopState::Armed);
        const bool cancelled = r.eng.getLoopEngine (0).cancelArm();
        assert (cancelled);
        r.onsets.clear();
        r.run (3 * BAR, 256);
        assert (r.onsets.empty() && r.state (0) == LoopState::Empty);   // no more clicks, nothing recorded
    }

    // Count-in recording is latency-compensated like later loops: it starts comp samples after the
    // nominal downbeat, the click grid stays on the nominal beats, and the first loop's playhead
    // includes the compensation. Resume after a stop must come back in phase with the clock.
    {
        Rig r;
        r.eng.getAudioState().roundTripLatencyMs.store (10.0);   // 480 samples
        setSetTempo (r, true);
        r.run (5000, 512);
        const int64_t press = r.pos;
        r.eng.getLoopEngine (0).armRecordingForCountIn();
        r.eng.getTempo().requestCountIn (0, 1);
        r.run (BAR + 480 + 700, 512);
        const int64_t recorded = r.eng.getTrackState (0).recordPos.load();
        assert (recorded == r.pos - (press + BAR + 480));              // started 480 samples after the downbeat
        r.eng.getTrackState (0).volume.store (0.0f);   // AUD-L1: volume ramps, so silence the track while it still records
        r.run (BAR * 24 / 10, 512);
        auto& le = r.eng.getLoopEngine (0);
        le.stopRecordingToGrid (BAR, 64);
        r.eng.setMasterLength (le.getLoopLengthSamples(), 0);
        le.captureSnapshotAfterGridStop();
        const int64_t R = r.eng.getTrackState (0).recordPos.load();
        const int64_t len = le.getLoopLengthSamples();
        assert (len == 3 * BAR);
        r.onsets.clear();
        const int64_t afterStop = r.pos;
        r.run (BAR, 256);
        assert (r.eng.getTrackState (0).playbackPos.load() == (R + 480 + BAR) % len);
        int64_t k = (afterStop - press + 23999) / 24000;
        for (auto o : r.onsets) { assert (o == press + k * 24000); ++k; }
        assert (r.onsets.size() >= 3);

        // Stop and resume: the playhead restarts on the master clock (origin 0), not shifted by the count-in.
        le.stop();
        r.run (2000, 256);
        le.resume();
        r.run (256, 256);
        assert (r.eng.getTrackState (0).playbackPos.load() == 256);
    }

    // Gap between the first loop going Playing and its master length being published: no stray accent click.
    {
        Rig r;
        setSetTempo (r, true);
        r.run (5000, 512);
        r.eng.getLoopEngine (0).startRecording();
        r.eng.getTrackState (0).volume.store (0.0f);   // AUD-L1: volume ramps, so silence the track while it still records
        r.run (BAR * 2 + 7777, 512);
        r.eng.getLoopEngine (0).stopRecordingToGrid (BAR, 64);
        r.onsets.clear();
        r.block (512);                                   // master not published yet
        assert (r.onsets.empty());
        r.eng.setMasterLength (r.eng.getLoopEngine (0).getLoopLengthSamples(), 0);
        r.eng.getLoopEngine (0).captureSnapshotAfterGridStop();
        r.run (BAR, 512);
        assert (! r.onsets.empty());                     // clicking resumes on the lattice
    }

    // A running loopback latency measurement is not contaminated by the click.
    {
        Rig r;
        setSetTempo (r, true);
        r.eng.getAudioState().latencyMeasureRequested.store (true);
        r.block (512);                                   // output = the 8-sample pulse only
        for (int i = 8; i < 512; ++i)
            assert (r.outputAll[(size_t) i] == 0.0f);
    }

    // Free mode (no grid): nothing clicks, nothing breaks.
    {
        Rig r;
        r.eng.getTempo().metronomeOn.store (true);
        r.eng.getLoopEngine (0).startRecording();
        r.run (BAR, 512);
        assert (r.onsets.empty());
        assert (r.eng.getTempo().displayPos.load() == TempoControl::kNoPos);
    }

    enginePtr().reset();   // before the JUCE initialiser goes away
    std::puts ("TempoEngineTests passed");
    return 0;
}
