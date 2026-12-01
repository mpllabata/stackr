// End-to-end group tests through the REAL AudioEngine callback (no audio device):
//  - an exclusive change lands exactly on the outgoing group's loop-end sample, for several block sizes
//  - "let it finish" with unequal loop lengths: each outgoing track plays to its OWN loop end, then stops
//  - step sequence: repeat counting + automatic advance + stop at the end, sample-accurate
//  - an overdub in progress when a change is queued is not cut mid-layer
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/SampleSanitize.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

using namespace groups;

namespace
{
constexpr double SR = 48000.0;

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
    int bs;
    int64_t pos = 0;                 // absolute sample index of the next block
    float inputValue = 0.0f;
    std::vector<float> in, outL, outR;
    std::vector<float> outputAll;    // left output, every sample

    explicit Rig (int blockSize) : bs (blockSize)
    {
        eng.getTempo().metronomeOn.store (false);
        eng.getTempo().publishShape ({});
        eng.getAudioState().measuredLatencySamples.store (-1);
        eng.getAudioState().latencyMeasureRequested.store (false);
        for (int t = 0; t < AudioEngine::NUM_TRACKS; ++t)
        {
            eng.getTrackState (t).volume.store (1.0f);
            eng.getTrackState (t).muted.store (false);
            eng.getTrackState (t).soloed.store (false);
        }
        eng.prepareForTesting (SR, bs);                       // clears loops and rt clocks
        eng.getAudioState().roundTripLatencyMs.store (0.0);
        eng.getAudioState().monitorGain.store (0.0f);
        eng.getGroups().publish (GroupsConfig::makeDefault());
        eng.getGroups().setCurrent (-1);
        in.resize ((size_t) bs); outL.resize ((size_t) bs); outR.resize ((size_t) bs);
    }

    void block()
    {
        for (int i = 0; i < bs; ++i) in[(size_t) i] = inputValue;
        const float* ins[1] = { in.data() };
        float* outs[2] = { outL.data(), outR.data() };
        eng.audioDeviceIOCallbackWithContext (ins, 1, outs, 2, bs, {});
        for (int i = 0; i < bs; ++i)
            outputAll.push_back (outL[(size_t) i]);
        pos += bs;
    }
    void run (int64_t samples)
    {
        for (int64_t done = 0; done < samples; done += bs) block();
    }
    LoopEngine& le (int t) { return eng.getLoopEngine (t); }
    LoopState state (int t) { return le (t).getState(); }
    int64_t playPos (int t) { return eng.getTrackState (t).playbackPos.load(); }

    //--------------------------------------------------------------------------
    int64_t M = 0;                                            // master length
    int64_t S = 0;                                            // absolute sample at which the master loop (track `masterT`) is at position 0
    int masterT = 0;

    /** First loop: records `blocks` blocks, closes it and publishes the master length. */
    void recordMaster (int t, int blocks, float value)
    {
        inputValue = value;
        le (t).startRecording();
        run ((int64_t) blocks * bs);
        le (t).stopRecordingAndPlay();
        M = le (t).getLoopLengthSamples();
        masterT = t;
        S = pos;                                              // the loop plays from position 0 in the next block
        eng.setMasterLength (M, t);
    }

    /** Synced loop of `loops` x master length (queued start at the next master boundary, quantized stop). */
    void recordSynced (int t, int loops, float value)
    {
        inputValue = value;
        le (t).armRecordingAtBoundary();
        int guard = 0;
        while (state (t) != LoopState::Recording && guard++ < 100000) block();
        assert (state (t) == LoopState::Recording);
        while (eng.getTrackState (t).recordPos.load() < (int64_t) loops * M) block();
        le (t).stopRecordingQuantized (M, 8);
        assert (le (t).getLoopLengthSamples() == (int64_t) loops * M);
    }

    /** Absolute sample at which track t's playhead was at position 0 most recently before the next block (from its published pos). */
    int64_t lastWrapOf (int t) { return pos - playPos (t); }
};

GroupsConfig exclusiveAB()
{
    GroupsConfig c;
    c.groupOf = { 0, 0, 1, 2 };            // track 3 = free "drums" group C
    c.g[0].mode = Mode::Exclusive;
    c.g[1].mode = Mode::Exclusive;
    return c;
}

/** ~1.5 s: much longer than the 80 ms grace window, like a real loop. */
int masterBlocks (int blockSize) { return (int) (72000 / blockSize) + 1; }

/** Sets up: track 3 (Free) defines the master (4 blocks), tracks 0/1/2 recorded as multiples. Returns after all play. */
void setupLoops (Rig& r, int len0, int len1, int len2)
{
    r.recordMaster (3, masterBlocks (r.bs), 0.08f);
    r.recordSynced (0, len0, 0.01f);
    if (len1 > 0) r.recordSynced (1, len1, 0.02f);
    if (len2 > 0) r.recordSynced (2, len2, 0.04f);
    for (int t = 0; t < 3; ++t)
        if (r.state (t) != LoopState::Empty && r.state (t) != LoopState::Stopped)
            r.le (t).stop();
}

//==============================================================================
// Muted drums (the master) keep the timeline running without adding to the output, so the output is exactly
// the sum of tracks 0/1/2 (0.01 / 0.02 / 0.04).
void muteDrums (Rig& r) { r.eng.getTrackState (3).muted.store (true); }

float outAt (Rig& r, int64_t x) { return r.outputAll[(size_t) x]; }
bool near (float a, float b, float tol = 0.0021f) { return std::fabs (a - b) <= tol; }

void exclusiveBoundaryScenario (int blockSize, int64_t requestAfter)
{
    Rig r (blockSize);
    setupLoops (r, 1, 0, 1);
    muteDrums (r);
    r.eng.getGroups().publish (exclusiveAB());
    r.eng.getGroups().setCurrent (0);
    r.le (0).resume();
    r.run (3 * blockSize);
    assert (r.state (0) == LoopState::Playing && r.state (2) == LoopState::Stopped);
    const int64_t settledAt = r.pos;                          // drums muted and track 0 playing from here

    r.run (requestAfter);
    const int64_t p0 = r.playPos (0);                         // track 0's next sample position at the request
    const int64_t seen = r.pos;                               // the next block sees the request
    r.eng.getGroups().requestSwitch (1);                      // group B, Loop end timing
    assert (r.eng.getGroups().queued() == 1);

    // Expected change: track 0's next wrap (track 0 is the live group's cycle track)
    const int64_t grace = rcsync::graceSamples (SR);
    const int64_t change = seen + ((p0 == 0 || p0 <= grace) ? 0 : r.M - p0);     // a wrap within the grace window counts as now

    int64_t start2 = -1;
    while (r.pos < seen + 3 * r.M)
    {
        r.block();
        if (start2 < 0 && r.state (2) == LoopState::Playing)
            start2 = r.pos - r.playPos (2);                  // the sample where track 2's playhead was 0
    }
    if (start2 != change) std::printf ("bs %d after %lld: p0 %lld seen %lld M %lld change %lld start2 %lld\n", blockSize, (long long) requestAfter, (long long) p0, (long long) seen, (long long) r.M, (long long) change, (long long) start2);
    assert (start2 == change);                                // sample-exact: not a sample early or late
    assert (r.eng.getGroups().current() == 1 && r.eng.getGroups().queued() == -1);
    assert (r.state (0) == LoopState::Stopped);               // faded out and stopped

    // No click at the change: the sum is continuous (30 ms fade out / 10 ms fade in)
    float prev = outAt (r, change - 1);
    for (int64_t i = change; i < change + 2500; ++i)
    {
        const float v = outAt (r, i);
        assert (std::fabs (v - prev) < 0.004f);
        prev = v;
    }
    if (change - 4000 > settledAt)
        assert (near (outAt (r, change - 4000), 0.01f));      // track 0 alone before (its last 30 ms fade out to the wrap)
    if (change > seen)                                         // (a press inside the grace window is a late "now": no wrap fade possible)
        assert (std::fabs (outAt (r, change - 1)) < 0.0005f);      // ...and the loop end is silent: nothing of the outgoing downbeat follows
    assert (near (outAt (r, change + 2000), 0.04f));          // track 2 alone after (track 0 faded out)
}

void letFinishScenario (int blockSize)
{
    for (int64_t delayLoops : { 0, 1 })
    {
        Rig r (blockSize);
        r.recordMaster (3, masterBlocks (blockSize), 0.08f);
        r.recordSynced (0, 3, 0.01f);
        r.run (delayLoops * r.M);                              // shifts track 1's phase relative to track 0
        r.recordSynced (1, 2, 0.02f);
        r.recordSynced (2, 1, 0.04f);
        for (int t = 0; t < 3; ++t) r.le (t).stop();
        muteDrums (r);
        auto c = exclusiveAB();
        c.g[0].outgoing = Outgoing::LetFinish;
        r.eng.getGroups().publish (c);
        r.eng.getGroups().setCurrent (0);
        r.le (0).resume();
        r.le (1).resume();
        r.run (2 * blockSize);
        r.run (r.M / 2);

        const int64_t p0 = r.playPos (0), p1 = r.playPos (1);
        const int64_t seen = r.pos;
        r.eng.getGroups().requestSwitch (1);
        const int64_t L0 = 3 * r.M, L1 = 2 * r.M;
        const int64_t grace = rcsync::graceSamples (SR);
        const int64_t change = seen + ((p0 == 0 || p0 <= grace) ? 0 : L0 - p0);   // track 0 = the longest = the cycle track
        const int64_t p1AtChange = (p1 + (change - seen)) % L1;
        const int64_t end1 = change + (p1AtChange == 0 ? 0 : L1 - p1AtChange); // track 1's OWN loop end at/after the change
        if (end1 == change)
            continue;                                                          // aligned phases: not the unequal case, retry shifted
        assert (end1 > change && end1 - change < L1);

        int64_t start2 = -1;
        while (r.pos < change + 4 * r.M + 4000)
        {
            r.block();
            if (start2 < 0 && r.state (2) == LoopState::Playing)
                start2 = r.pos - r.playPos (2);
        }
        assert (start2 == change);
        assert (r.eng.getGroups().current() == 1);
        assert (r.state (0) == LoopState::Stopped && r.state (1) == LoopState::Stopped);

        // before the change: tracks 0 + 1 sound; between the change and track 1's own end: only track 1 (+ the new track 2);
        // after track 1's end: only track 2. Probes stay clear of loop-seam ramps and fades.
        assert (near (outAt (r, change - 1000), 0.01f + 0.02f));
        assert (near (outAt (r, change + 1800), 0.02f + 0.04f));              // track 0 gone, track 1 still playing
        assert (near (outAt (r, end1 - 1000), 0.02f + 0.04f));
        assert (near (outAt (r, end1 + 1000), 0.04f));                        // track 1 finished at ITS wrap
        return;
    }
    assert (false && "could not produce unequal phases");
}

void stepSequenceScenario (int blockSize)
{
    Rig r (blockSize);
    r.recordMaster (0, masterBlocks (blockSize), 0.01f);                              // track 0 = group A, defines the master
    r.recordSynced (1, 1, 0.04f);                              // group B
    r.le (0).stop();
    r.le (1).stop();

    GroupsConfig c;
    c.groupOf = { 0, 1, 2, 3 };
    c.g[0].mode = Mode::Step; c.g[1].mode = Mode::Step;
    c.g[0].repeats = 1; c.g[1].repeats = 1;                    // 2 repeats each
    c.g[0].after = AfterRepeats::NextStep; c.g[1].after = AfterRepeats::NextStep;
    c.advance = Advance::Auto;
    c.endOfList = EndOfList::Stop;
    r.eng.getGroups().publish (c);
    r.eng.getGroups().setCurrent (0);
    r.le (0).resume();
    r.block();                                                 // track 0 rejoins the master timeline
    const int64_t w1 = r.pos + (r.playPos (0) == 0 ? 0 : r.M - r.playPos (0));   // its first wrap = repeat 1
    // (the very first pass may be partial: the count starts at the first wrap)
    const int64_t expectB = w1 + r.M;                          // repeat 2 completes -> step B
    const int64_t expectStop = expectB + 2 * r.M;              // B: 2 repeats -> end of list = Stop

    int64_t startB = -1, stopBlock = -1;
    while (r.pos < expectStop + 3 * r.M)
    {
        r.block();
        if (startB < 0 && r.state (1) == LoopState::Playing)
            startB = r.pos - r.playPos (1);
        if (stopBlock < 0 && r.eng.getGroups().current() == -1)
            stopBlock = r.pos;
    }
    assert (startB == expectB);                                // sample-exact automatic advance
    assert (stopBlock > expectStop && stopBlock - r.bs <= expectStop);   // the block containing the stop point
    for (int t = 0; t < 4; ++t) assert (r.state (t) != LoopState::Playing);
}

void overdubWhileQueuedScenario (int blockSize)
{
    Rig r (blockSize);
    setupLoops (r, 1, 0, 1);
    auto c = exclusiveAB();
    c.g[1].timing = Timing::Immediate;                         // would cut the overdub if it were not promoted
    r.eng.getGroups().publish (c);
    r.eng.getGroups().setCurrent (0);
    r.le (0).resume();
    r.run (blockSize);
    r.inputValue = 0.1f;
    r.le (0).startOverdub();
    r.run (r.M / 3);
    assert (r.state (0) == LoopState::Overdubbing);
    r.eng.getGroups().requestSwitch (1);
    r.run (r.M / 3);
    assert (r.state (0) == LoopState::Overdubbing && r.eng.getGroups().current() == 0);   // still overdubbing mid-loop
    r.run (2 * r.M);
    assert (r.eng.getGroups().current() == 1 && r.state (2) == LoopState::Playing);
    assert (r.state (0) == LoopState::Stopped);
    assert (r.eng.getTrackState (0).overdubEndedByAudio.exchange (false));                // the layer was closed by the audio thread
}
} // namespace


//==============================================================================
// B1 engine-safety regressions (audio engine audit 2026-12). Driven through the real AudioEngine callback.

/** One callback with an arbitrary block size (may exceed the prepared size), zero or ramp input. */
struct BigBlock
{
    std::vector<float> in, l, r;
    explicit BigBlock (int n, bool ramp) : in ((size_t) n, 0.0f), l ((size_t) n, 9.0f), r ((size_t) n, 9.0f)
    {
        if (ramp)
            for (int i = 0; i < n; ++i) in[(size_t) i] = 0.001f * (float) (i + 1);
    }
    void run (AudioEngine& eng)
    {
        const float* ins[1] = { in.data() };
        float* outs[2] = { l.data(), r.data() };
        eng.audioDeviceIOCallbackWithContext (ins, 1, outs, 2, (int) in.size(), {});
    }
};

// AUD-H1: the device delivers a block larger than the prepared size. A muted track's output goes to a scratch buffer
// sized for the prepared block: it used to be written past its end. Now the callback runs in prepared-size chunks.
void oversizeBlockScenario()
{
    const int bs = 64, big = 5 * bs + 17;       // 337 samples through a 64-sample prepared engine
    Rig r (bs);
    // Track 0: free loop of 0.2 (will be muted). Track 1: master loop of 0.05 (audible).
    r.inputValue = 0.2f;
    r.le (0).startRecording();
    r.run (4000);
    r.le (0).stopRecordingAndPlay();
    r.recordMaster (1, masterBlocks (bs), 0.05f);
    r.inputValue = 0.0f;
    r.run (3000);                                // seam fade-in of both loops is over
    r.eng.getTrackState (0).muted.store (true);

    const int64_t p1 = r.playPos (1), p0 = r.playPos (0);
    BigBlock b (big, false);
    b.run (r.eng);
    for (int i = 0; i < big; ++i)
    {
        assert (near (b.l[(size_t) i], 0.05f));  // every sample processed (not left at the 9.0 canary), muted track absent
        assert (near (b.r[(size_t) i], 0.05f));
    }
    assert (r.playPos (1) == (p1 + big) % r.le (1).getLoopLengthSamples());          // both tracks advanced by the full block
    assert (r.playPos (0) == (p0 + big) % r.le (0).getLoopLengthSamples());

    // Recording through an oversize block keeps the input aligned across chunk boundaries.
    r.eng.getTrackState (0).muted.store (false);
    r.le (2).startRecording();
    BigBlock rb (big, true);
    rb.run (r.eng);
    assert (r.eng.getTrackState (2).recordPos.load() == big);
    const float g = r.eng.getAudioState().inputGain.load();
    for (int i : { 0, 63, 64, 65, 127, 128, 200, big - 1 })
        assert (near (r.le (2).getLoopBuffer().getSample (0, i), 0.001f * (float) (i + 1) * g, 1e-5f));
}

// AUD-M6: muting the last audible track must not change the monitored guitar level (the fallback used to apply the
// input trim on top of the monitor gain).
void monitorLevelScenario()
{
    Rig r (128);
    r.eng.getAudioState().monitorGain.store (0.5f);
    r.eng.getAudioState().inputGain.store (0.5f);
    r.inputValue = 0.4f;
    r.run (256);
    const float before = r.outL[0];
    assert (near (before, 0.2f));                // input * monitorGain, no trim
    for (int t = 0; t < AudioEngine::NUM_TRACKS; ++t)
        r.eng.getTrackState (t).muted.store (true);
    r.run (256);
    assert (near (r.outL[0], before));           // all muted: same level (was 0.1: trim applied twice)
    r.eng.getAudioState().inputGain.store (1.0f);
}

/** Stand-in for a misbehaving hosted plugin: writes NaN / Inf into its output. */
class NaNProcessor : public juce::AudioProcessor
{
public:
    NaNProcessor() : AudioProcessor (BusesProperties()
                                         .withInput  ("in",  juce::AudioChannelSet::stereo(), true)
                                         .withOutput ("out", juce::AudioChannelSet::stereo(), true)) {}
    const juce::String getName() const override { return "TestNaN"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (ch, i, (i & 1) ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity());
    }
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
};

// AUD-L7: NaN/Inf coming out of the tone chain never reaches the loop buffer.
void nanFromPluginScenario()
{
    Rig r (128);
    r.eng.getInputPluginChain().addProcessorForTesting (std::make_unique<NaNProcessor>());
    r.eng.getInputPluginChain().setTargetGainForTesting (1.0f);
    r.eng.setToneChainEnabled (true);
    r.inputValue = 0.1f;
    r.le (0).startRecording();
    r.run (128 * 40);
    r.le (0).stopRecordingAndPlay();
    r.eng.setToneChainEnabled (false);
    const auto len = r.le (0).getLoopLengthSamples();
    assert (len > 0);
    const float* d = r.le (0).getLoopBuffer().getReadPointer (0);
    for (int64_t i = 0; i < len; ++i)
        assert (std::isfinite (d[i]));
    assert (r.state (0) == LoopState::Playing);
}

// AUD-L5: a changed master length must not take the clock from a Stopped master track's stale playhead while
// another track keeps the timeline running (the boundary countdown would jump away from that track's phase).
void clockResyncStoppedMasterScenario()
{
    const int bs = 256;
    Rig r (bs);
    r.recordMaster (0, masterBlocks (bs), 0.01f);
    r.recordSynced (1, 1, 0.02f);
    r.run (r.M / 3 + 77);
    r.le (0).stop();                                          // master stopped: its published playhead goes stale
    r.run (3 * bs);
    r.eng.setMasterLength (2 * r.M, 0);                       // length changes while master 0 is Stopped, track 1 runs
    r.run (bs);
    const int64_t toBoundary = r.eng.getMasterSamplesToBoundary();
    assert (toBoundary > 0);
    // Track 1 is on the master timeline (its phase origin is a multiple of M): clock % M == its playhead.
    assert (((2 * r.M - toBoundary) % r.M) == r.playPos (1) % r.M);
    r.eng.setMasterLength (r.M, 0);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    for (int bs : { 256, 480, 1024 })
        for (int64_t after : { 5, 1777, 4000, 70000 })
        {
            exclusiveBoundaryScenario (bs, after);
            std::fprintf (stderr, "exclusive bs=%d after=%lld ok\n", bs, (long long) after);
        }
    for (int bs : { 256, 480, 1024 })
    {
        letFinishScenario (bs);
        std::fprintf (stderr, "letFinish bs=%d ok\n", bs);
    }
    for (int bs : { 256, 480 })
    {
        stepSequenceScenario (bs);
        std::fprintf (stderr, "steps bs=%d ok\n", bs);
    }
    overdubWhileQueuedScenario (480);
    std::fprintf (stderr, "overdub ok\n");
    oversizeBlockScenario();
    std::fprintf (stderr, "oversize block ok\n");
    monitorLevelScenario();
    std::fprintf (stderr, "monitor level ok\n");
    nanFromPluginScenario();
    std::fprintf (stderr, "nan from plugin ok\n");
    clockResyncStoppedMasterScenario();
    std::fprintf (stderr, "clock resync ok\n");
    enginePtr().reset();   // before the JUCE initialiser goes away
    std::puts ("GroupsEngineTests passed");
    return 0;
}
