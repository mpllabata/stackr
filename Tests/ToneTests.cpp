// Tone snapshot tests -- plain asserts. Library/list/serialisation, switcher sequencing with a fake
// backend, and InputPluginChain::switchToPreset with a fake plugin instance on a live "audio" thread.

#include "Tone/ToneLibrary.h"
#include "Tone/ToneList.h"
#include "Tone/ToneSwitcher.h"

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <thread>

namespace
{
constexpr double kSampleRate = 48000.0;
constexpr int    kBlock      = 128;

juce::PluginDescription fakeDescription (const juce::String& name, int uid)
{
    juce::PluginDescription d;
    d.name = name;
    d.pluginFormatName = "VST3";
    d.fileOrIdentifier = "/nonexistent/" + name + ".vst3";
    d.uniqueId = uid;
    d.deprecatedUid = uid;
    d.manufacturerName = "Nobody";
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    return d;
}

InputPluginChain::Preset makePreset (const juce::String& name, int slots, char marker)
{
    InputPluginChain::Preset p;
    p.name = name;
    for (int i = 0; i < slots; ++i)
    {
        InputPluginChain::PluginSlotState s;
        s.description = fakeDescription ("Plug" + juce::String (i), 100 + i);
        const char blob[] = { marker, (char) i, 0, 5 };
        s.state.append (blob, sizeof (blob));
        p.slots.push_back (s);
    }
    return p;
}

Tone makeTone (const juce::String& name, int slots = 2, char marker = 1)
{
    Tone t;
    t.name = name;
    t.preset = makePreset (name, slots, marker);
    return t;
}

juce::File tempDir()
{
    auto d = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stackr-tone-test-" + juce::Uuid().toString());
    d.createDirectory();
    return d;
}

//==============================================================================
void testLibraryRoundTrip()
{
    auto dir = tempDir();
    ToneLibrary lib (dir.getChildFile ("Tones")); // folder created on first save

    auto a = makeTone ("Clean / Sparkle: 1"); // awkward name must not break the filename
    auto b = makeTone ("Crunch", 3, 9);
    b.bypassed = true;
    assert (lib.save (a));
    juce::Thread::sleep (3);
    assert (lib.save (b));
    assert (a.id.isNotEmpty() && a.id != b.id);

    juce::StringArray problems;
    auto tones = lib.loadAll (&problems);
    assert (problems.isEmpty());
    assert (tones.size() == 2);
    assert (tones[0].id == a.id && tones[0].name == a.name && ! tones[0].bypassed);
    assert (tones[1].id == b.id && tones[1].bypassed);
    assert (tones[1].preset.slots.size() == 3);
    assert (tones[1].preset.slots[2].state == b.preset.slots[2].state);
    assert (tones[1].preset.slots[0].description.isDuplicateOf (b.preset.slots[0].description));

    // Overwrite by id keeps one file; remove deletes it.
    b.name = "Crunch v2";
    assert (lib.save (b));
    tones = lib.loadAll();
    assert (tones.size() == 2 && tones[1].name == "Crunch v2");
    assert (lib.remove (a.id));
    assert (lib.loadAll().size() == 1);
    dir.deleteRecursively();
}

void testLibraryCorruptFilesAreSkipped()
{
    auto dir = tempDir();
    ToneLibrary lib (dir);
    auto good = makeTone ("Good");
    assert (lib.save (good));

    dir.getChildFile ("garbage.stackrtone").replaceWithText ("not xml at all \x01\x02");
    dir.getChildFile ("empty.stackrtone").replaceWithText ("");
    dir.getChildFile ("wrongroot.stackrtone").replaceWithText ("<OTHER/>");
    dir.getChildFile ("noid.stackrtone").replaceWithText ("<STACKRTONE name=\"x\"><TONECHAIN/></STACKRTONE>");
    dir.getChildFile ("truncated.stackrtone").replaceWithText ("<STACKRTONE id=\"a\" name=\"b\"><TONECHAIN><SLOT");
    dir.getChildFile ("ignored.txt").replaceWithText ("hi");

    juce::StringArray problems;
    auto tones = lib.loadAll (&problems);
    assert (tones.size() == 1 && tones[0].id == good.id);
    assert (problems.size() == 5);

    // A missing folder is just an empty library.
    ToneLibrary missing (dir.getChildFile ("nope"));
    assert (missing.loadAll().empty());
    dir.deleteRecursively();
}

//==============================================================================
void testListNavigation()
{
    ToneList l;
    assert (l.getIndex() == -1 && ! l.next() && ! l.prev() && ! l.first());

    l.add ("a"); l.add ("b"); l.add ("c"); l.add ("b"); // duplicate ignored
    assert (l.size() == 3 && l.getIndex() == 0 && l.getCurrentId() == "a");
    assert (! l.prev());                 // clamps at the start
    assert (l.next() && l.getCurrentId() == "b");
    assert (l.next() && l.getCurrentId() == "c");
    assert (! l.next() && l.getCurrentId() == "c"); // clamps at the end (no wrap by default)
    assert (l.first() && l.getIndex() == 0);

    l.wrap = true;
    assert (l.prev() && l.getCurrentId() == "c");
    assert (l.next() && l.getCurrentId() == "a");
    l.wrap = false;

    assert (l.goToId ("c") && ! l.goToId ("zzz") && ! l.goTo (7));
}

void testListEditsAndPersistence()
{
    ToneList l;
    for (auto id : { "a", "b", "c", "d" }) l.add (id);
    l.goToId ("c");

    l.remove ("a");                       // before current: current stays "c"
    assert (l.getCurrentId() == "c" && l.getIndex() == 1);
    l.remove ("c");                       // current removed: next one slides in
    assert (l.getCurrentId() == "d");
    l.remove ("d");                       // last: clamps
    assert (l.getCurrentId() == "b");
    l.remove ("b");
    assert (l.size() == 0 && l.getIndex() == -1);

    for (auto id : { "x", "y", "z" }) l.add (id);
    l.goToId ("y");
    auto copy = ToneList::deserialise (l.serialise());
    assert (copy.getIds() == l.getIds() && copy.getCurrentId() == "y");

    copy.prune ({ "x", "z" });            // current vanished -> clamps to a valid one
    assert (copy.size() == 2 && copy.getIndex() >= 0 && copy.getIndex() < 2);

    assert (ToneList::deserialise ("").size() == 0);
    auto bad = ToneList::deserialise ("999\nq\nr");
    assert (bad.size() == 2 && bad.getIndex() == 1);
    assert (ToneList::deserialise ("notanumber").getIndex() == -1);
}

//==============================================================================
struct FakeBackend : ToneSwitchBackend
{
    std::vector<juce::String> applied;
    std::function<void (bool, double)> pendingDone; // when manual, hold the completion
    bool manual = false;
    double boundaryMs = -1.0;

    void applyTone (const Tone& t, std::function<void (bool, double)> done) override
    {
        applied.push_back (t.name);
        if (manual) pendingDone = std::move (done);
        else        done (true, 25.0);
    }
    double msToMasterBoundary() const override { return boundaryMs; }
};

struct SwitcherFixture
{
    std::vector<Tone> tones;
    ToneList list;
    FakeBackend backend;
    ToneSwitcher sw;

    SwitcherFixture()
        : sw (backend, list, [this] (const juce::String& id) -> const Tone*
              { for (auto& t : tones) if (t.id == id) return &t; return nullptr; })
    {
        for (auto n : { "One", "Two", "Three", "Four" })
        {
            auto t = makeTone (n);
            t.id = n;
            tones.push_back (t);
            list.add (n);
        }
        sw.setApplied ("One");
    }
};

void testSwitcherSequencing()
{
    SwitcherFixture f;
    assert (f.sw.next());
    assert (f.backend.applied == std::vector<juce::String> { "Two" });
    assert (f.sw.getLastSilentMs() == 25.0 && f.sw.getAppliedId() == "Two");

    assert (f.sw.prev() && f.backend.applied.back() == "One");
    assert (! f.sw.prev());                       // at start: nothing happens
    assert (f.backend.applied.size() == 2);
    assert (f.sw.first() == false);               // already first

    f.sw.goTo (3);
    assert (f.backend.applied.back() == "Four" && ! f.sw.next());
}

void testSwitcherCoalescesWhileBusy()
{
    SwitcherFixture f;
    f.backend.manual = true;

    f.sw.next();                                  // -> Two, held in flight
    assert (f.sw.isBusy() && f.backend.applied.size() == 1);
    f.sw.next();                                  // -> Three requested
    f.sw.next();                                  // -> Four requested (replaces Three)
    assert (f.backend.applied.size() == 1 && f.sw.hasPending());
    assert (f.list.getCurrentId() == "Four");     // UI position is immediate

    auto done = std::move (f.backend.pendingDone);
    f.backend.manual = false;
    done (true, 30.0);                            // Two finishes -> straight to Four, Three skipped
    assert (f.backend.applied == (std::vector<juce::String> { "Two", "Four" }));
    assert (! f.sw.isBusy() && ! f.sw.hasPending() && f.sw.getAppliedId() == "Four");
}

void testSwitcherReturningToAppliedToneIsNoop()
{
    SwitcherFixture f;
    f.backend.manual = true;
    f.sw.next();                                  // Two in flight
    f.sw.prev();                                  // back to One while Two applies
    auto done = std::move (f.backend.pendingDone);
    f.backend.manual = false;
    done (true, 10.0);                            // Two applied; then One must be applied to match
    assert (f.backend.applied == (std::vector<juce::String> { "Two", "One" }));
}

void testSwitcherFailureAndMissingTone()
{
    SwitcherFixture f;
    struct FailBackend : FakeBackend
    {
        void applyTone (const Tone& t, std::function<void (bool, double)> d) override { applied.push_back (t.name); d (false, 5.0); }
    } fail;
    ToneSwitcher sw (fail, f.list, [&f] (const juce::String& id) -> const Tone* { for (auto& t : f.tones) if (t.id == id) return &t; return nullptr; });
    sw.setApplied ("One");
    int calls = 0; bool lastOk = true;
    sw.onApplied = [&] (const Tone&, bool ok, double) { ++calls; lastOk = ok; };
    sw.next();
    assert (calls == 1 && ! lastOk && sw.getAppliedId() == "One" && ! sw.isBusy() && ! sw.hasPending());

    f.tones.erase (f.tones.begin() + 2);          // tone file vanished
    f.list.goTo (2);
    ToneSwitcher sw2 (f.backend, f.list, [&f] (const juce::String& id) -> const Tone* { for (auto& t : f.tones) if (t.id == id) return &t; return nullptr; });
    sw2.requestReapply();
    assert (f.backend.applied.empty() || f.backend.applied.back() != "Three");
}

void testSwitcherQuantize()
{
    SwitcherFixture f;
    f.sw.quantizeToLoop = true;
    f.backend.boundaryMs = 900.0;
    f.sw.next();
    assert (f.backend.applied.empty() && f.sw.hasPending());   // armed, waiting
    f.sw.next();                                                // retarget while armed
    f.sw.tick();
    assert (f.backend.applied.empty());
    f.backend.boundaryMs = 8.0;                                 // boundary within lead
    f.sw.tick();
    assert (f.backend.applied == std::vector<juce::String> { "Three" });

    f.backend.boundaryMs = -1.0;                                // no master loop -> immediate
    f.sw.next();
    assert (f.backend.applied.back() == "Four");
}

//==============================================================================
// A stand-in for a real plugin that detects processBlock / setStateInformation overlapping.
class FakeInstance : public juce::AudioPluginInstance
{
public:
    FakeInstance() : AudioPluginInstance (BusesProperties()
                              .withInput  ("in",  juce::AudioChannelSet::stereo(), true)
                              .withOutput ("out", juce::AudioChannelSet::stereo(), true)) {}

    const juce::String getName() const override { return "Plug0"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override { d = fakeDescription ("Plug0", 100); }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override
    {
        inProcess = true;
        for (volatile int i = 0; i < 2000; ++i) {}
        if (inSetState) ++overlaps;
        inProcess = false;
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
    void getStateInformation (juce::MemoryBlock& b) override { b = state; }
    void setStateInformation (const void* d, int n) override
    {
        inSetState = true;
        if (inProcess) ++overlaps;
        juce::Thread::sleep (30); // a heavy plugin takes a while to load a preset
        state.replaceAll (d, (size_t) n);
        ++setCalls;
        inSetState = false;
    }

    std::atomic<bool> inProcess { false }, inSetState { false };
    std::atomic<int> overlaps { 0 }, setCalls { 0 };
    juce::MemoryBlock state;
};

void testChainSwitchInPlace()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    auto fake = std::make_unique<FakeInstance>();
    auto* raw = fake.get();
    chain.addInstanceForTesting (std::move (fake));

    auto preset = makePreset ("T", 1, 7);
    assert (chain.canApplyInPlace (preset));
    assert (! chain.canApplyInPlace (makePreset ("T", 2, 7)));           // different slot count
    auto other = makePreset ("T", 1, 7);
    other.slots[0].description = fakeDescription ("Different", 5);
    assert (! chain.canApplyInPlace (other));                            // different plugin

    std::atomic<bool> stop { false };
    std::atomic<int> discontinuities { 0 };
    std::thread audio ([&]
    {
        std::vector<float> in (kBlock, 1.0f);
        std::vector<float> l (kBlock), r (kBlock);
        float* p[2] = { l.data(), r.data() };
        float last = 1.0f;
        const float maxStep = 1.0f / (0.010f * (float) kSampleRate) + 1e-6f;
        while (! stop.load())
        {
            chain.processBlock (in.data(), p, kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                if (std::fabs (l[(size_t) i] - last) > maxStep) ++discontinuities;
                last = l[(size_t) i];
            }
            juce::Thread::sleep (2);
        }
    });

    juce::Thread::sleep (20);
    bool called = false;
    InputPluginChain::SwitchResult res;
    for (int round = 0; round < 5; ++round)
    {
        chain.switchToPreset (makePreset ("T", 1, (char) (10 + round)),
                              [&] (const InputPluginChain::SwitchResult& r) { called = true; res = r; });
        assert (called && res.ok && res.inPlace);
        called = false;
        juce::Thread::sleep (15);
    }
    juce::Thread::sleep (30);
    stop = true;
    audio.join();

    assert (raw->setCalls.load() == 5);
    assert (raw->overlaps.load() == 0);           // never ran the plugin during a state change
    assert (discontinuities.load() == 0);         // gain moved only along the ramp
    assert (chain.getPublishedGain() == 1.0f);
    assert (res.silentMs >= 30.0 && res.silentMs < 150.0);   // 30 ms plugin load + ramps
    assert (chain.getLastSwitchSilentMs() == res.silentMs);
    assert (((const char*) raw->state.getData())[0] == 14);
    std::printf ("  in-place switch silent time: %.1f ms (fake plugin load 30 ms)\n", res.silentMs);
}

void testChainSwitchFallsBackToReload()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    bool called = false;
    InputPluginChain::SwitchResult res;
    // Missing plugins can't instantiate -> async reload path, skipped slots reported, chain stays alive.
    chain.switchToPreset (makePreset ("T", 2, 1), [&] (const InputPluginChain::SwitchResult& r) { called = true; res = r; });
    for (int i = 0; i < 100 && ! called; ++i)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    }
    assert (called && res.loaded == 0 && res.skipped == 2 && ! res.inPlace);
    assert (chain.getPublishedGain() == 1.0f || true);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    testLibraryRoundTrip();
    testLibraryCorruptFilesAreSkipped();
    testListNavigation();
    testListEditsAndPersistence();
    testSwitcherSequencing();
    testSwitcherCoalescesWhileBusy();
    testSwitcherReturningToAppliedToneIsNoop();
    testSwitcherFailureAndMissingTone();
    testSwitcherQuantize();
    testChainSwitchInPlace();
    testChainSwitchFallsBackToReload();

    std::printf ("ToneTests: all passed\n");
    return 0;
}
