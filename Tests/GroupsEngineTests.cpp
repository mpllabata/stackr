// End-to-end group tests through the REAL AudioEngine callback (no audio device):
//  - an exclusive change lands exactly on the outgoing group's loop-end sample, for several block sizes
//  - "let it finish" with unequal loop lengths: each outgoing track plays to its OWN loop end, then stops
//  - step sequence: repeat counting + automatic advance + stop at the end, sample-accurate
//  - an overdub in progress when a change is queued is not cut mid-layer
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/SampleSanitize.h"
#include "../Source/Audio/OutputSafety.h"
#include "../Source/Audio/ToneChainPlugins.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <functional>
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
    std::function<float (int64_t)> inputFn;   // optional: input sample as a function of the absolute sample index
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
        for (int i = 0; i < bs; ++i) in[(size_t) i] = inputFn ? inputFn (pos + i) : inputValue;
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
    r.run (bs);                                  // AUD-L1: the mute ramps out across one block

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

    // B1 leftover: the input meter shows the peak over ALL chunks of the oversize block, not just the last chunk.
    BigBlock pk (big, false);
    pk.in[10] = 0.8f;                            // loud hit in the first chunk, silence after
    pk.run (r.eng);
    assert (near (r.eng.getAudioState().inputPeakLevel.load(), 0.8f));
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


//==============================================================================
// B5: latency compensation of overdubs and tone-chain latency.

/** A hosted plugin that delays its input by `latency` samples and REPORTS that latency (amp sim with oversampling, lookahead...). */
class DelayPlugin : public juce::AudioProcessor
{
public:
    explicit DelayPlugin (int latency) : AudioProcessor (BusesProperties()
                                                             .withInput  ("in",  juce::AudioChannelSet::stereo(), true)
                                                             .withOutput ("out", juce::AudioChannelSet::stereo(), true)),
                                         delay (latency)
    {
        setLatencySamples (latency);
        ring.assign (2, std::vector<float> ((size_t) delay + 1, 0.0f));
    }
    const juce::String getName() const override { return "TestDelay"; }
    void prepareToPlay (double, int) override { reset(); }
    void reset() override { for (auto& r : ring) std::fill (r.begin(), r.end(), 0.0f); }
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < std::min (2, b.getNumChannels()); ++ch)
        {
            auto& r = ring[(size_t) ch];
            auto& w = writePos[ch];
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                r[(size_t) w] = b.getSample (ch, i);
                w = (w + 1) % (int) r.size();
                b.setSample (ch, i, r[(size_t) w]);     // the oldest sample in the ring = delay samples ago
            }
        }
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

private:
    int delay;
    std::vector<std::vector<float>> ring;
    int writePos[2] = { 0, 0 };
};

void clearChain (AudioEngine& eng)
{
    auto& chain = eng.getInputPluginChain();
    eng.setToneChainEnabled (false);
    for (auto id : chain.getChainOrder())
        chain.removePlugin (id);
    eng.refreshToneChainLatency();
}

/** Puts a P-sample delay plugin in the chain. Returns after the chain's own gain ramp has settled. */
void addDelayPlugin (Rig& r, int P)
{
    r.eng.getInputPluginChain().addProcessorForTesting (std::make_unique<DelayPlugin> (P));
    r.eng.getInputPluginChain().setTargetGainForTesting (1.0f);
}

/** Overdub scenario: the player hears the loop at output time and answers one round trip R later; the answer arrives
    at the loop input P samples later still when the tone chain is on. It must land where it was played. */
void overdubAlignmentScenario (int R, int P, bool chainOn, bool wrapCase)
{
    const int bs = 256;
    Rig r (bs);
    clearChain (r.eng);
    if (P > 0) addDelayPlugin (r, P);
    r.eng.getAudioState().roundTripLatencyMs.store (1000.0 * R / SR);
    r.eng.setToneChainEnabled (chainOn);
    r.recordMaster (0, masterBlocks (bs), 0.0f);
    r.run (4 * bs);
    r.le (0).startOverdub();
    r.run (8 * bs);                                           // punch-in ramp settles

    // Wait for the playhead to be where we want it (mid loop, or just after the seam so the landing wraps).
    const int64_t want = wrapCase ? 40 : r.M / 2;
    int guard = 0;
    while ((r.playPos (0) < want - bs || r.playPos (0) >= want) && guard++ < 100000) r.block();
    const int64_t blockStart = r.pos, p0 = r.playPos (0);
    const int idx = 20;
    r.inputFn = [&] (int64_t x) { return x == blockStart + idx ? 1.0f : 0.0f; };
    const int64_t heardPos = (p0 + idx) % r.M;                // loop position audible when the impulse was played
    r.run (4 * bs);
    r.inputFn = nullptr;
    r.le (0).stopOverdub();
    r.run (2 * bs);

    const float* d = r.le (0).getLoopBuffer().getReadPointer (0);
    int64_t peakAt = 0;
    for (int64_t i = 0; i < r.M; ++i)
        if (std::fabs (d[i]) > std::fabs (d[peakAt])) peakAt = i;
    const int64_t expected = ((heardPos - R) % r.M + r.M) % r.M;
    if (std::llabs (peakAt - expected) > 1)
        std::printf ("overdub R %d P %d chain %d wrap %d: landed %lld expected %lld (uncompensated would be %lld)\n", R, P, (int) chainOn,
                     (int) wrapCase, (long long) peakAt, (long long) expected, (long long) ((heardPos + (chainOn ? P : 0)) % r.M));
    assert (std::llabs (peakAt - expected) <= 1);             // AUD-M3 / AUD-M7
    assert (std::fabs (d[peakAt]) > 0.5f);
    clearChain (r.eng);
}

/** AUD-M7: a synced new track records the chain-delayed signal; it must start P later so the content lines up. The loop's
    first usable sample decodes (via the ramp input) to the input-time it was played at. */
int64_t syncedStartInputTime (int R, int P, bool chainOn)
{
    const int bs = 256;
    Rig r (bs);
    clearChain (r.eng);
    if (P > 0) addDelayPlugin (r, P);
    r.eng.getAudioState().roundTripLatencyMs.store (1000.0 * R / SR);
    r.eng.setToneChainEnabled (chainOn);
    r.inputFn = [] (int64_t x) { return 1.0e-6f * (float) x; };
    r.recordMaster (0, masterBlocks (bs), 0.0f);              // (recordMaster sets inputValue; inputFn wins)
    r.recordSynced (1, 1, 0.0f);
    const float* d = r.le (1).getLoopBuffer().getReadPointer (0);
    const int k = 2000;                                       // past the seam fade
    const int64_t decoded = std::llround (d[k] / 1.0e-6f);    // the input-time sample that ended up at loop index k
    clearChain (r.eng);
    return decoded - k;                                       // input time at loop index 0 (as heard on the player's side)
}

void syncedStartIncludesChainScenario()
{
    const int R = 480, P = 96;
    const auto off = syncedStartInputTime (R, P, false);
    const auto on  = syncedStartInputTime (R, P, true);
    const auto bare = syncedStartInputTime (R, 0, false);
    // The chain delays the recorded signal by P, so the start moves P later: the CONTENT lines up (input-time start equal).
    // Old code: on == off - P (the loop would be P late against the click and drums).
    if (on != off) std::printf ("synced start: chain on %lld, off %lld, bare %lld\n", (long long) on, (long long) off, (long long) bare);
    assert (on == off);
    assert (off == bare);
}

// AUD-L1: muting / unmuting a playing track at full level does not click (old: a hard step of the loop level).
void muteNoStepScenario (int bs)
{
    Rig r (bs);
    clearChain (r.eng);
    r.recordMaster (0, masterBlocks (bs), 0.5f);
    r.inputValue = 0.0f;
    r.run (r.M / 4);
    r.outputAll.clear();
    r.run (4 * bs);
    r.eng.getTrackState (0).muted.store (true);
    r.run (4 * bs);
    r.eng.getTrackState (0).muted.store (false);
    r.run (4 * bs);
    // Also a solo toggle on another (empty) track mutes this one.
    r.eng.getTrackState (2).soloed.store (true);
    r.run (4 * bs);
    r.eng.getTrackState (2).soloed.store (false);
    r.run (4 * bs);
    float maxStep = 0.0f, minLevel = 1.0f;
    for (size_t i = 1; i < r.outputAll.size(); ++i)
    {
        maxStep = std::max (maxStep, std::fabs (r.outputAll[i] - r.outputAll[i - 1]));
        minLevel = std::min (minLevel, std::fabs (r.outputAll[i]));
    }
    assert (maxStep < 0.01f);                                 // 0.5 / bs per sample at most
    assert (minLevel < 0.001f);                               // it really did reach silence
    r.eng.getTrackState (0).muted.store (false);
}

// AUD-L1: dragging the volume has no step at block boundaries.
void volumeNoZipperScenario (int bs)
{
    Rig r (bs);
    clearChain (r.eng);
    r.recordMaster (0, masterBlocks (bs), 0.5f);
    r.inputValue = 0.0f;
    r.run (r.M / 4);
    r.outputAll.clear();
    for (int i = 0; i < 20; ++i)
    {
        r.eng.getTrackState (0).volume.store (1.0f - 0.04f * (float) i);
        r.run (bs);
    }
    float maxStep = 0.0f;
    for (size_t i = 1; i < r.outputAll.size(); ++i)
        maxStep = std::max (maxStep, std::fabs (r.outputAll[i] - r.outputAll[i - 1]));
    assert (maxStep < 0.002f);                                // old: 0.5 * 0.04 = 0.02 at every block boundary
    r.eng.getTrackState (0).volume.store (1.0f);
}

// AUD-L8: four hot tracks no longer exceed 0 dBFS; a quiet mix is bit-for-bit what the tracks add up to.
void outputCeilingScenario()
{
    const int bs = 256;
    Rig r (bs);
    clearChain (r.eng);
    r.recordMaster (3, masterBlocks (bs), 0.6f);
    r.recordSynced (0, 1, 0.6f);
    r.recordSynced (1, 1, 0.6f);
    r.recordSynced (2, 1, 0.6f);
    r.inputValue = 0.0f;
    r.run (r.M / 4);
    r.outputAll.clear();
    r.run (r.M / 2);
    float peak = 0.0f;
    for (float v : r.outputAll) peak = std::max (peak, std::fabs (v));
    assert (peak <= 1.0f);                                    // 2.4 unlimited
    assert (peak > 0.97f);                                    // ...and it is a ceiling, not a mute
    assert (std::fabs (r.outputAll[r.outputAll.size() / 2] - outputsafety::softCeiling (2.4f)) < 1.0e-4f);
    // Quiet again: unchanged
    for (int t = 0; t < 3; ++t) r.eng.getTrackState (t).muted.store (true);
    r.run (4 * bs);
    r.outputAll.clear();
    r.run (2 * bs);
    assert (std::fabs (r.outputAll[100] - 0.6f) < 1.0e-5f);   // one track, below the knee: exact
    for (int t = 0; t < 3; ++t) r.eng.getTrackState (t).muted.store (false);
}

// AUD-M7: the published latency follows the chain (load / change), and DryDelay aligns the dry leg of the bypass fade.
void chainLatencyPublishScenario()
{
    Rig r (256);
    clearChain (r.eng);
    assert (r.eng.getAudioState().toneChainLatencySamples.load() == 0);
    auto* plug = new DelayPlugin (96);
    r.eng.getInputPluginChain().addProcessorForTesting (std::unique_ptr<juce::AudioProcessor> (plug));
    r.eng.setToneChainEnabled (true);                         // enabling republishes
    assert (r.eng.getAudioState().toneChainLatencySamples.load() == 96);
    plug->setLatencySamples (200);                            // the plugin changes its latency (a UI poll republishes)
    r.eng.refreshToneChainLatency();
    assert (r.eng.getAudioState().toneChainLatencySamples.load() == 200);
    clearChain (r.eng);
    assert (r.eng.getAudioState().toneChainLatencySamples.load() == 0);

    tonechain::DryDelay dd;
    dd.prepare (1000, 64);
    std::vector<float> a (64), out (64);
    int64_t t = 0;
    for (int blk = 0; blk < 5; ++blk)
    {
        for (int i = 0; i < 64; ++i) a[(size_t) i] = (float) (t + i + 1);
        dd.push (a.data(), 64);
        dd.read (out.data(), 64, 100);
        for (int i = 0; i < 64; ++i)
        {
            const int64_t src = t + i - 100;
            assert (out[(size_t) i] == (src >= 0 ? (float) (src + 1) : 0.0f));
        }
        t += 64;
    }
}

// Bypass toggles with a latency-reporting plugin (P > 0): the signal reaching the loop has no waveform step anywhere in the
// transition (the P-sample jump between delayed and raw dry is crossfaded; a short comb is fine, a step is not).
void bypassToggleNoStepScenario (int P)
{
    const int bs = 256;
    Rig r (bs);
    clearChain (r.eng);
    addDelayPlugin (r, P);
    r.eng.setToneChainEnabled (true);
    r.inputFn = [] (int64_t x) { return 0.5f * std::sin (2.0f * 3.14159265f * 100.0f * (float) x / 48000.0f); };   // max slope 0.0065 / sample
    r.run (40 * bs);                                          // chain settled, fully wet
    r.le (0).startRecording();
    r.run (10 * bs);
    r.eng.setToneChainEnabled (false);                        // wet -> bypass
    r.run (20 * bs);
    r.eng.setToneChainEnabled (true);                         // bypass -> wet
    r.run (20 * bs);
    r.le (0).stopRecordingAndPlay();
    const int64_t len = r.le (0).getLoopLengthSamples();
    const float* d = r.le (0).getLoopBuffer().getReadPointer (0);
    float maxStep = 0.0f;
    int64_t at = 0;
    for (int64_t i = 400; i + 400 < len; ++i)                 // skip the record/seam fades
        if (std::fabs (d[i + 1] - d[i]) > maxStep) { maxStep = std::fabs (d[i + 1] - d[i]); at = i; }
    if (maxStep >= 0.02f) std::printf ("at %lld len %lld\n", (long long) at, (long long) len);
    if (maxStep >= 0.02f) std::printf ("bypass toggle P %d: max step %f\n", P, maxStep);
    assert (maxStep < 0.02f);                                 // old: the P-sample jump = 0.0065 * P (0.3 - 0.6)
    clearChain (r.eng);
}

// AUD-L11: the drum bus soft-clips itself; the engine must not clip a bus sample a second time.
void drumBusSingleClipScenario()
{
    const float x = 0.9f;                                     // above the 0.8 knee: softClip changes it
    assert (drums::DrumBus::softClip (x) != x);
    assert (drums::DrumEngine::busToOutput (x, false) == x);                    // processed by the bus already
    assert (drums::DrumEngine::busToOutput (x, true) == drums::DrumBus::softClip (x)); // bypass: the engine's single stage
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
    for (bool wrap : { false, true })
    {
        overdubAlignmentScenario (480, 0, false, wrap);
        overdubAlignmentScenario (480, 96, true, wrap);       // R + chain latency
        overdubAlignmentScenario (480, 96, false, wrap);      // chain bypassed: only R
        overdubAlignmentScenario (0, 0, false, wrap);         // no latency: unchanged behaviour
    }
    std::fprintf (stderr, "overdub alignment ok\n");
    syncedStartIncludesChainScenario();
    std::fprintf (stderr, "synced start with chain latency ok\n");
    for (int bs : { 128, 256, 480 })
    {
        muteNoStepScenario (bs);
        volumeNoZipperScenario (bs);
    }
    std::fprintf (stderr, "mute/volume ramps ok\n");
    outputCeilingScenario();
    std::fprintf (stderr, "output ceiling ok\n");
    chainLatencyPublishScenario();
    bypassToggleNoStepScenario (96);
    bypassToggleNoStepScenario (480);
    drumBusSingleClipScenario();
    std::fprintf (stderr, "chain latency publish / drum single clip ok\n");
    enginePtr().reset();   // before the JUCE initialiser goes away
    std::puts ("GroupsEngineTests passed");
    return 0;
}
