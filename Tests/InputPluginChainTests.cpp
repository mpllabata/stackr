// InputPluginChain tests -- plain asserts, no real third-party plugins.
// A tiny in-process juce::AudioProcessor stands in for a hosted plugin.

#include "InputPluginChain.h"
#include "ToneChainPlugins.h"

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
//==============================================================================
// B4 -- fake hosted effects (AudioPluginInstance, like a scanned plug-in) and settings helpers.

// An effect whose main output is MONO (many amp sims / NAM builds) and that also exposes a sidechain input + an aux
// output that are enabled by default. Passes input channel 0 through at unity.
class FakeMonoOutEffect : public juce::AudioPluginInstance
{
public:
    FakeMonoOutEffect()
        : AudioPluginInstance (BusesProperties()
                                   .withInput  ("in",  juce::AudioChannelSet::stereo(), true)
                                   .withInput  ("sidechain", juce::AudioChannelSet::stereo(), true)
                                   .withOutput ("out", juce::AudioChannelSet::mono(), true)
                                   .withOutput ("aux", juce::AudioChannelSet::stereo(), true)) {}

    const juce::String getName() const override { return "FakeMonoOut"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name = "FakeMonoOut"; d.pluginFormatName = "Fake"; d.fileOrIdentifier = "fake:monoout"; d.uniqueId = 77;
        d.isInstrument = false; d.numInputChannels = 2; d.numOutputChannels = 1; d.manufacturerName = "Test";
    }
    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto out = l.getMainOutputChannelSet();
        const auto in  = l.getMainInputChannelSet();
        return out == juce::AudioChannelSet::mono() && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
    }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        // Output is mono: whatever is on channel 0 is the plug-in's one output channel. Any other channel is left alone.
        sidechainChannels = getBus (true, 1) != nullptr && getBus (true, 1)->isEnabled() ? getBus (true, 1)->getNumberOfChannels() : 0;
        (void) b;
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

    int sidechainChannels = -1;
};

juce::PluginDescription makeDesc (const juce::String& name, const juce::String& format, const juce::String& file,
                                  int uid, bool instrument)
{
    juce::PluginDescription d;
    d.name = name; d.pluginFormatName = format; d.fileOrIdentifier = file; d.uniqueId = uid;
    d.isInstrument = instrument; d.manufacturerName = "Test"; d.numInputChannels = instrument ? 0 : 2; d.numOutputChannels = 2;
    return d;
}

std::unique_ptr<juce::PropertiesFile> makeSettings (const juce::File& file)
{
    juce::PropertiesFile::Options o;
    o.filenameSuffix = ".settings";
    o.storageFormat = juce::PropertiesFile::storeAsXML;
    return std::make_unique<juce::PropertiesFile> (file, o);
}

// PLG-H3: a plug-in with a MONO output must reach both channels at the right level (was: R silent, L-only).
void testMonoOutputPluginFeedsBothChannelsAtUnity()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    chain.addInstanceForTesting (std::make_unique<FakeMonoOutEffect>());

    std::vector<float> in (kBlock, 0.5f);
    Out out (kBlock);
    for (int pass = 0; pass < 2; ++pass)   // 2nd block: past any graph start-up
        chain.processBlock (in.data(), out.p, kBlock);

    // The fake leaves its (mono) buffer as the input it was given: 0.5 on channel 0 -> both outputs 0.5.
    for (int i = 0; i < kBlock; ++i)
        assert (near (out.l[(size_t) i], 0.5f) && near (out.r[(size_t) i], 0.5f));
    // The engine folds (L+R)/2 into the loop: still 0.5, not 0.25.
    assert (near ((out.l[10] + out.r[10]) * 0.5f, 0.5f));
}

// PLG-M2: only the main buses are enabled; sidechain / aux are off. PLG-H3: the layout is negotiated mono-out.
void testOnlyMainBusesEnabled()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    auto id = chain.addInstanceForTesting (std::make_unique<FakeMonoOutEffect>());
    auto* p = chain.getProcessorForNode (id);
    assert (p != nullptr);

    assert (p->getBus (true, 0)->isEnabled() && p->getBus (false, 0)->isEnabled());
    assert (! p->getBus (true, 1)->isEnabled());    // sidechain: never fed, so off
    assert (! p->getBus (false, 1)->isEnabled());   // aux out: off
    assert (p->getBus (false, 0)->getNumberOfChannels() == 1);   // mono out kept
    assert (p->getTotalNumInputChannels() <= 2 && p->getTotalNumOutputChannels() == 1);

    // A plain stereo plug-in is still negotiated stereo/stereo.
    GainProcessor g (1.0f);
    InputPluginChain::configureBuses (g);
    assert (g.getTotalNumInputChannels() == 2 && g.getTotalNumOutputChannels() == 2);
}

// PLG-H1/APP-H3: the picker lists effects only (no instruments, no blocked plug-ins); the choice persists by id.
void testPickerListsEffectsOnlyAndPersistsById()
{
    juce::KnownPluginList known;
    pluginscan::Blacklist bl;
    known.addType (makeDesc ("Amp", "AudioUnit", "AudioUnit:Amp", 1, false));
    known.addType (makeDesc ("Amp", "VST3", "/p/Amp.vst3", 1, false));       // same name, other format
    known.addType (makeDesc ("Sitala", "VST3", "/p/Sitala.vst3", 2, true));   // instrument
    known.addType (makeDesc ("Broken", "VST3", "/p/Broken.vst3", 3, false));
    known.addType (makeDesc ("Guitar Rig 7", "VST3", "/p/Guitar Rig 7.vst3", 4, false));
    known.addType (makeDesc ("Guitar Rig 7", "AudioUnit", "AudioUnit:GR7", 4, false));
    bl.add ("/p/Broken.vst3", "crashed");

    const auto effects = tonechain::pickableEffects (known, bl);
    assert (effects.size() == 4);
    for (const auto& d : effects)
        assert (! d.isInstrument && d.name != "Sitala" && d.name != "Broken");

    const auto* gr7 = tonechain::findGuitarRig (effects);
    assert (gr7 != nullptr && gr7->pluginFormatName == "AudioUnit");   // the quick pick

    // Identity is the identifier, not the name: AU and VST3 "Amp" are two entries with different ids.
    const auto amps = [&] { std::vector<juce::PluginDescription> v; for (auto& d : effects) if (d.name == "Amp") v.push_back (d); return v; }();
    assert (amps.size() == 2 && tonechain::pluginId (amps[0]) != tonechain::pluginId (amps[1]));
    assert (tonechain::indexOfId (effects, tonechain::pluginId (amps[1])) >= 0
            && effects[(size_t) tonechain::indexOfId (effects, tonechain::pluginId (amps[1]))].pluginFormatName == amps[1].pluginFormatName);
    assert (tonechain::indexOfId (effects, "nope") == -1 && tonechain::indexOfId (effects, {}) == -1);

    // Persist by id and read it back from a fresh settings file.
    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("stackr-b4", ".settings", false);
    {
        auto s = makeSettings (file);
        tonechain::saveChain (*s, true, juce::MemoryBlock ("abc", 3), tonechain::pluginId (amps[1]), false, false);
    }
    {
        auto s = makeSettings (file);
        assert (tonechain::savedPluginId (*s) == tonechain::pluginId (amps[1]));
    }
    file.deleteFile();
}

// PLG-H1 migration: settings from before the picker (GR7 state blob only) restore exactly as before.
void testLegacyGuitarRigSettingsMigrate()
{
    auto gr7 = makeDesc ("Guitar Rig 7", "AudioUnit", "AudioUnit:Effects/aufx,GR7_,-NI-", 99, false);
    InputPluginChain::Preset preset;
    preset.name = "Current";
    InputPluginChain::PluginSlotState slot;
    slot.description = gr7;
    slot.state.append ("state", 5);
    preset.slots.push_back (slot);
    const auto blob = InputPluginChain::presetToMemoryBlock (preset);

    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("stackr-b4-legacy", ".settings", false);
    {
        auto s = makeSettings (file);
        s->setValue (tonechain::keyState, blob.toBase64Encoding());   // what the old build wrote: no plug-in id key
        s->setValue (tonechain::keyBypassed, true);
        s->saveIfNeeded();
    }
    {
        auto s = makeSettings (file);
        assert (s->getValue (tonechain::keyPluginId).isEmpty());
        const auto id = tonechain::savedPluginId (*s);
        assert (id == tonechain::pluginId (gr7));                          // derived from the stored description
        assert (s->getValue (tonechain::keyPluginId) == id);               // and written back
        assert (tonechain::savedPluginName (*s) == "Guitar Rig 7");
        const auto restored = tonechain::savedPreset (*s);                 // the chain restores from the same blob
        assert (restored.slots.size() == 1 && restored.slots[0].description.isDuplicateOf (gr7)
                && restored.slots[0].state == slot.state);
        assert (s->getBoolValue (tonechain::keyBypassed, false));
    }
    file.deleteFile();
}

// PLG-H2: a marker left behind (app died while the plug-in loaded) makes the next start bypass the chain.
void testCrashGuardMarker()
{
    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("stackr-b4-guard", ".settings", false);
    {
        auto s = makeSettings (file);
        tonechain::LoadGuard g (s.get());
        g.arm ("Neural Amp Modeler");              // ... and then the process dies: no disarm()
    }
    {
        auto s = makeSettings (file);              // next launch
        assert (tonechain::LoadGuard::takeStale (*s) == "Neural Amp Modeler");
        assert (tonechain::LoadGuard::takeStale (*s).isEmpty());   // consumed: only the one bypassed start
    }
    {
        auto s = makeSettings (file);
        tonechain::LoadGuard g (s.get());
        g.arm ("Blue Cat's Free Amp");
        g.disarm();                                // loaded fine
    }
    {
        auto s = makeSettings (file);
        assert (tonechain::LoadGuard::takeStale (*s).isEmpty());
    }
    file.deleteFile();
}

// PLG-M4: a missing plug-in must not lose the saved chain when something else saves settings.
void testMissingPluginKeepsSavedChain()
{
    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("stackr-b4-missing", ".settings", false);
    const auto missing = makeMissingPreset();
    const auto blob = InputPluginChain::presetToMemoryBlock (missing);

    {
        auto s = makeSettings (file);
        tonechain::saveChain (*s, true, blob, "id", true, false);
    }
    {
        // Next launch: the plug-in is gone (restore loads 0), then an unrelated save runs (bypass toggle, editor close...).
        InputPluginChain chain;
        chain.prepare (kSampleRate, kBlock);
        auto s = makeSettings (file);
        chain.restoreState (blob.getData(), blob.getSize());
        assert (chain.getChainOrder().empty());
        tonechain::saveChain (*s, ! chain.getChainOrder().empty(), {}, {}, false, /*keepSavedWhenEmpty*/ true);
    }
    {
        auto s = makeSettings (file);
        const auto back = tonechain::savedPreset (*s);
        assert (back.slots.size() == 2 && back.slots[0].description.name == "DoesNotExist");
        assert (tonechain::savedPluginName (*s) == "DoesNotExist");
        assert (s->getBoolValue (tonechain::keyBypassed, false));
        // The user pressing "x" (remove) is the only thing that drops it.
        tonechain::saveChain (*s, false, {}, {}, false, /*keepSavedWhenEmpty*/ false);
        assert (tonechain::savedPreset (*s).slots.empty() && s->getValue (tonechain::keyPluginId).isEmpty());
    }
    file.deleteFile();
}

// PLG-M1: toggling bypass crossfades raw <-> chain: no step in the signal (hard switching jumps by the full difference).
void testBypassCrossfadeHasNoDiscontinuity()
{
    tonechain::BypassCrossfade fade;
    fade.prepare (kSampleRate);
    assert (fade.isDry (false) && ! fade.needsChain (false));

    constexpr int n = 4096;
    std::vector<float> dry ((size_t) n, 0.5f), wet ((size_t) n, -0.5f), out ((size_t) n);

    // Bypass -> engage at sample 1000, engage -> bypass at sample 3000, one continuous stream.
    float maxStep = 0.0f, prev = 0.5f;
    bool wantWet = false;
    for (int start = 0; start < n; start += 64)
    {
        if (start == 1024) wantWet = true;
        if (start == 3008) wantWet = false;
        std::vector<float> w (wet.begin() + start, wet.begin() + start + 64);
        fade.apply (dry.data() + start, w.data(), 64, wantWet);
        for (int i = 0; i < 64; ++i)
        {
            maxStep = std::max (maxStep, std::fabs (w[(size_t) i] - prev));
            prev = w[(size_t) i];
            out[(size_t) (start + i)] = prev;
        }
        assert (wantWet || fade.needsChain (false) == (fade.getMix() > 0.0f));   // chain keeps running while fading out
    }

    assert (maxStep < 0.01f);                       // hard switching would be 1.0
    assert (near (out[2000], -0.5f, 1e-4f));        // fully wet in the middle
    assert (near (out[4000], 0.5f, 1e-4f));         // fully raw again at the end
    assert (fade.isDry (false) && fade.getMix() == 0.0f);

    // No input device (null dry) fades to silence, not to garbage.
    tonechain::BypassCrossfade f2;
    f2.prepare (kSampleRate, true);
    std::vector<float> w2 (1000, 1.0f);
    f2.apply (nullptr, w2.data(), 1000, false);
    assert (near (w2.back(), 0.0f));
}
// PLG-H2 review: tone-switch loads are covered by the crash marker, begin/end balanced even when the plug-in is missing.
void testLoadHooksBalancedAroundAsyncLoad()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    int begins = 0, ends = 0, depth = 0;
    juce::String lastName;
    chain.onPluginLoadBegin = [&] (const juce::String& n) { ++begins; ++depth; lastName = n; assert (depth == 1); };
    chain.onPluginLoadEnd   = [&] { ++ends; --depth; };

    bool done = false;
    chain.loadPresetAsync (makeMissingPreset(), [&] (int, int) { done = true; });
    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
    assert (done && begins == 2 && ends == 2 && depth == 0 && lastName == "DoesNotExist");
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
    testMonoOutputPluginFeedsBothChannelsAtUnity();
    testOnlyMainBusesEnabled();
    testPickerListsEffectsOnlyAndPersistsById();
    testLegacyGuitarRigSettingsMigrate();
    testCrashGuardMarker();
    testMissingPluginKeepsSavedChain();
    testBypassCrossfadeHasNoDiscontinuity();
    testLoadHooksBalancedAroundAsyncLoad();

    std::printf ("InputPluginChainTests: all passed\n");
    return 0;
}
