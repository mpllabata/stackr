// InputPluginChain tests -- plain asserts, no real third-party plugins.
// A tiny in-process juce::AudioProcessor stands in for a hosted plugin.

#include "InputPluginChain.h"

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

namespace
{
constexpr double kSampleRate = 48000.0;
constexpr int    kBlock      = 128;

// Stand-in for a hosted plugin: multiplies both channels by `gain`.
class GainProcessor : public juce::AudioProcessor
{
public:
    explicit GainProcessor (float g)
        : AudioProcessor (BusesProperties()
                              .withInput  ("in",  juce::AudioChannelSet::stereo(), true)
                              .withOutput ("out", juce::AudioChannelSet::stereo(), true)),
          gain (g) {}

    const juce::String getName() const override { return "TestGain"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { b.applyGain (gain); }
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
    float gain;
};

struct Out
{
    explicit Out (int n, float fillValue = 7.0f) : l ((size_t) n, fillValue), r ((size_t) n, fillValue)
    { p[0] = l.data(); p[1] = r.data(); }
    std::vector<float> l, r;
    float* p[2];
};

bool near (float a, float b, float eps = 1e-5f) { return std::fabs (a - b) <= eps; }

void testUnpreparedIsSilent()
{
    InputPluginChain chain;
    std::vector<float> in (kBlock, 1.0f);
    Out out (kBlock);
    chain.processBlock (in.data(), out.p, kBlock);
    for (int i = 0; i < kBlock; ++i)
        assert (out.l[(size_t) i] == 0.0f && out.r[(size_t) i] == 0.0f);
}

void testZeroPluginsPassThrough()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    std::vector<float> in (kBlock);
    for (int i = 0; i < kBlock; ++i) in[(size_t) i] = 0.01f * (float) i - 0.5f;

    Out out (kBlock);
    chain.processBlock (in.data(), out.p, kBlock);

    for (int i = 0; i < kBlock; ++i)
    {
        assert (near (out.l[(size_t) i], in[(size_t) i]));
        assert (near (out.r[(size_t) i], in[(size_t) i]));   // mono duplicated to both channels
    }

    // Smaller-than-prepared block is fine too.
    Out small (17);
    chain.processBlock (in.data(), small.p, 17);
    for (int i = 0; i < 17; ++i) assert (near (small.l[(size_t) i], in[(size_t) i]));
}

void testNullInputAndNullOutputs()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    Out out (kBlock);
    chain.processBlock (nullptr, out.p, kBlock);
    for (int i = 0; i < kBlock; ++i)
        assert (out.l[(size_t) i] == 0.0f && out.r[(size_t) i] == 0.0f);

    std::vector<float> in (kBlock, 0.5f);
    float* onlyLeft[2] = { out.l.data(), nullptr };
    chain.processBlock (in.data(), onlyLeft, kBlock);
    assert (near (out.l[0], 0.5f));
    chain.processBlock (in.data(), nullptr, kBlock); // must not crash
    chain.processBlock (in.data(), out.p, 0);        // must not crash
}

void testOversizedBlockIsChunked()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    const int n = kBlock * 3 + 5;
    std::vector<float> in ((size_t) n);
    for (int i = 0; i < n; ++i) in[(size_t) i] = (float) i / (float) n;

    Out out (n);
    chain.processBlock (in.data(), out.p, n);
    for (int i = 0; i < n; ++i)
        assert (near (out.l[(size_t) i], in[(size_t) i]) && near (out.r[(size_t) i], in[(size_t) i]));
}

void testHostedProcessorRunsAndTopologyEdits()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    auto a = chain.addProcessorForTesting (std::make_unique<GainProcessor> (0.5f));
    auto b = chain.addProcessorForTesting (std::make_unique<GainProcessor> (0.5f));
    assert (chain.getChainOrder().size() == 2);

    std::vector<float> in (kBlock, 1.0f);
    Out out (kBlock);
    chain.processBlock (in.data(), out.p, kBlock);
    assert (near (out.l[10], 0.25f) && near (out.r[10], 0.25f));

    chain.removePlugin (a);
    chain.processBlock (in.data(), out.p, kBlock);
    assert (near (out.l[10], 0.5f));

    chain.moveUp (b); // no-op on a one-element chain
    chain.removePlugin (b);
    chain.processBlock (in.data(), out.p, kBlock);
    assert (near (out.l[10], 1.0f));

    // Re-prepare at a different rate / block size keeps hosted nodes working.
    chain.addProcessorForTesting (std::make_unique<GainProcessor> (0.5f));
    chain.prepare (44100.0, 64);
    Out o2 (200);
    std::vector<float> in2 (200, 1.0f);
    chain.processBlock (in2.data(), o2.p, 200); // > new block size -> chunked
    assert (near (o2.l[199], 0.5f) && near (o2.r[0], 0.5f));
}

void testGainRampIsContinuousAndReachesTarget()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    const float maxStep = 1.0f / (0.010f * (float) kSampleRate) + 1e-6f; // 10 ms linear ramp
    std::vector<float> in (kBlock, 1.0f);
    Out out (kBlock);

    float last = 1.0f;

    auto run = [&] (float target, int blocks)
    {
        chain.setTargetGainForTesting (target);
        for (int b = 0; b < blocks; ++b)
        {
            chain.processBlock (in.data(), out.p, kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                assert (std::fabs (out.l[(size_t) i] - last) <= maxStep);   // no discontinuity
                assert (out.l[(size_t) i] == out.r[(size_t) i]);
                last = out.l[(size_t) i];
            }
        }
    };

    run (0.0f, 6);                       // 768 samples > 480-sample ramp
    assert (last == 0.0f && chain.getPublishedGain() == 0.0f);
    run (1.0f, 6);
    assert (last == 1.0f && chain.getPublishedGain() == 1.0f);
}

void testLoadPresetDoesNotBlockWithoutAudio()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    const auto t0 = juce::Time::getMillisecondCounter();
    chain.loadPreset ({}); // audio never runs: the mute wait must give up, not hang
    const auto ms = juce::Time::getMillisecondCounter() - t0;
    assert (ms < 400);
}

void testLoadPresetWithAudioRunningMutesAndUnmutes()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    std::atomic<bool> stop { false };
    std::atomic<int> discontinuities { 0 };

    std::thread audio ([&]
    {
        std::vector<float> in (kBlock, 1.0f);
        Out out (kBlock);
        float last = 1.0f;
        const float maxStep = 1.0f / (0.010f * (float) kSampleRate) + 1e-6f;

        while (! stop.load())
        {
            chain.processBlock (in.data(), out.p, kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                if (std::fabs (out.l[(size_t) i] - last) > maxStep) ++discontinuities;
                last = out.l[(size_t) i];
            }
            juce::Thread::sleep (2); // roughly real-time pacing
        }
    });

    for (int i = 0; i < 10; ++i)
    {
        chain.loadPreset ({});
        chain.addProcessorForTesting (std::make_unique<GainProcessor> (1.0f)); // topology churn mid-stream
    }

    juce::Thread::sleep (60);
    stop = true;
    audio.join();

    assert (discontinuities.load() == 0);
    assert (chain.getPublishedGain() == 1.0f);
}

InputPluginChain::Preset makeMissingPreset()
{
    InputPluginChain::Preset p;
    p.name = "Missing";

    InputPluginChain::PluginSlotState s;
    s.description.name = "DoesNotExist";
    s.description.pluginFormatName = "VST3";
    s.description.fileOrIdentifier = "/nonexistent/DoesNotExist.vst3";
    s.description.uniqueId = 1234;
    s.description.manufacturerName = "Nobody";
    s.description.numInputChannels = 2;
    s.description.numOutputChannels = 2;
    const char blob[] = { 1, 2, 3, 4, 5, 0, 9 };
    s.state.append (blob, sizeof (blob));
    p.slots.push_back (s);
    p.slots.push_back (s);
    return p;
}

void testStateRoundTrip()
{
    // Empty chain.
    {
        InputPluginChain chain;
        chain.prepare (kSampleRate, kBlock);
        auto blob = chain.saveState ("Empty");
        assert (blob.getSize() > 0);
        auto preset = InputPluginChain::presetFromMemoryBlock (blob.getData(), blob.getSize());
        assert (preset.name == "Empty" && preset.slots.empty());
        chain.restoreState (blob.getData(), blob.getSize());
        assert (chain.getChainOrder().empty());
    }

    // Descriptions + state blobs survive serialisation.
    {
        auto src = makeMissingPreset();
        auto block = InputPluginChain::presetToMemoryBlock (src);
        auto back = InputPluginChain::presetFromMemoryBlock (block.getData(), block.getSize());
        assert (back.name == "Missing" && back.slots.size() == 2);
        assert (back.slots[0].description.isDuplicateOf (src.slots[0].description));
        assert (back.slots[0].description.name == "DoesNotExist");
        assert (back.slots[1].state == src.slots[1].state);
    }

    // Missing plugins on restore are skipped, not fatal; chain keeps working.
    {
        InputPluginChain chain;
        chain.prepare (kSampleRate, kBlock);
        auto block = InputPluginChain::presetToMemoryBlock (makeMissingPreset());
        chain.restoreState (block.getData(), block.getSize());
        assert (chain.getChainOrder().empty());

        std::vector<float> in (kBlock, 0.25f);
        Out out (kBlock);
        chain.processBlock (in.data(), out.p, kBlock);
        assert (near (out.l[5], 0.25f));
    }

    // Corrupt / empty / null data never crashes and yields an empty chain.
    {
        InputPluginChain chain;
        chain.prepare (kSampleRate, kBlock);
        const char junk[] = "this is not a ValueTree";
        chain.restoreState (junk, sizeof (junk));
        chain.restoreState (nullptr, 0);
        assert (chain.getChainOrder().empty());
    }
}

void testAsyncRestoreSkipsMissing()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    bool called = false;
    int loaded = -1, skipped = -1;
    auto block = InputPluginChain::presetToMemoryBlock (makeMissingPreset());
    chain.restoreStateAsync (block.getData(), block.getSize(), [&] (int l, int s)
    {
        called = true; loaded = l; skipped = s;
    });

    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
    assert (called && loaded == 0 && skipped == 2);
    assert (chain.getChainOrder().empty());
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    testUnpreparedIsSilent();
    testZeroPluginsPassThrough();
    testNullInputAndNullOutputs();
    testOversizedBlockIsChunked();
    testHostedProcessorRunsAndTopologyEdits();
    testGainRampIsContinuousAndReachesTarget();
    testLoadPresetDoesNotBlockWithoutAudio();
    testLoadPresetWithAudioRunningMutesAndUnmutes();
    testStateRoundTrip();
    testAsyncRestoreSkipsMissing();

    std::printf ("InputPluginChainTests: all passed\n");
    return 0;
}
