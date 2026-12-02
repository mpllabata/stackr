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

    {   // "unloaded" list: ids kept, no current tone; Next lands on the first tone
        ToneList u; u.add ("a"); u.add ("b"); u.goTo (1);
        u.clearCurrent();
        assert (u.size() == 2 && u.getIndex() == -1 && u.getCurrentId().isEmpty());
        auto rt = ToneList::deserialise (u.serialise());
        assert (rt.size() == 2 && rt.getIndex() == -1);
        rt.prune ({ "a", "b" });
        assert (rt.getIndex() == -1);
        assert (rt.next() && rt.getIndex() == 0);
        assert (! u.prev());
        assert (u.first() && u.getIndex() == 0);
    }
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
    bool recording = false;
    bool recordingActive() const override { return recording; }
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
    void reset() override { ++resets; }
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override
    {
        if (stallMs.exchange (0) > 0) { inProcess = true; juce::Thread::sleep (stallMsValue); inProcess = false; return; }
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
    std::atomic<int> overlaps { 0 }, setCalls { 0 }, resets { 0 };
    std::atomic<int> stallMs { 0 };
    int stallMsValue = 700;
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
    // 30 ms fake plugin load + ramps. Wall-clock: the upper bound is only a sanity check, loose enough for a slow
    // shared CI runner (it measured >150 ms on GitHub's macOS runners while ~40 ms locally).
    assert (res.silentMs >= 30.0 && res.silentMs < 2000.0);
    assert (((const char*) raw->state.getData())[0] == 14);
    std::printf ("  in-place switch silent time: %.1f ms (fake plugin load 30 ms)\n", res.silentMs);
}

juce::File makeBogusPluginFile()
{
    auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stackr-bogus-" + juce::Uuid().toString() + ".vst3");
    f.replaceWithText ("not a plugin");
    return f;
}

InputPluginChain::Preset presetWithExistingBogusFile (const juce::File& f, int slots = 1)
{
    auto p = makePreset ("Bogus", slots, 1);
    for (auto& s : p.slots) s.description.fileOrIdentifier = f.getFullPathName();
    return p;
}

void pump (const std::function<bool()>& until, int maxMs = 3000)
{
    for (int i = 0; i < maxMs / 20 && ! until(); ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

void testChainSwitchUnavailablePluginKeepsOldChain()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    auto fake = std::make_unique<FakeInstance>();
    auto* raw = fake.get();
    chain.addInstanceForTesting (std::move (fake));

    int closed = 0;
    chain.onBeforeTeardown = [&] { ++closed; };

    bool called = false;
    InputPluginChain::SwitchResult res;
    chain.switchToPreset (makePreset ("Missing", 2, 1), [&] (const InputPluginChain::SwitchResult& r) { called = true; res = r; });

    // Missing plugins are detected BEFORE any teardown: synchronous failure, old chain untouched and audible.
    assert (called && ! res.ok && ! res.superseded && res.skipped == 2 && res.error.isNotEmpty());
    assert (chain.getChainOrder().size() == 1 && chain.getProcessorForNode (chain.getChainOrder()[0]) == raw);
    assert (closed == 0);
    juce::Thread::sleep (30);
    assert (chain.getPublishedGain() == 1.0f);
}

void testChainSwitchPartialLoadRollsBack()
{
    auto bogus = makeBogusPluginFile();
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    int closed = 0;
    chain.onBeforeTeardown = [&] { ++closed; };

    bool called = false; int calls = 0;
    InputPluginChain::SwitchResult res;
    bool unmuteHook = false;
    // File exists (passes the pre-check) but is not a plugin: instantiation fails -> partial -> rollback.
    chain.switchToPreset (presetWithExistingBogusFile (bogus), [&] (const InputPluginChain::SwitchResult& r)
                          { called = true; ++calls; res = r; }, [&] { unmuteHook = true; });
    pump ([&] { return called; });
    assert (calls == 1 && ! res.ok && res.restored && res.skipped >= 1);
    assert (! unmuteHook);                         // never "unmuted into" a failed tone
    assert (chain.getChainOrder().empty());
    chain.prepare (kSampleRate, kBlock);           // restarting audio must come up unmuted (rollback released the mute)
    assert (chain.getPublishedGain() == 1.0f);
    bogus.deleteFile();
}

void testChainSwitchSupersededStillCallsDone()
{
    auto bogus = makeBogusPluginFile();
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);

    int first = 0, second = 0;
    InputPluginChain::SwitchResult r1, r2;
    chain.switchToPreset (presetWithExistingBogusFile (bogus), [&] (const InputPluginChain::SwitchResult& r) { ++first; r1 = r; });
    chain.switchToPreset ({}, [&] (const InputPluginChain::SwitchResult& r) { ++second; r2 = r; }); // newer switch wins
    pump ([&] { return first > 0; });
    assert (first == 1 && r1.superseded && ! r1.ok);
    assert (second == 1 && r2.ok);
    bogus.deleteFile();
}

void testChainTeardownHookAndReset()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    int closed = 0;
    chain.onBeforeTeardown = [&] { ++closed; };

    auto fake = std::make_unique<FakeInstance>();
    auto* raw = fake.get();
    auto id = chain.addInstanceForTesting (std::move (fake));

    // Audio not running: in-place switch must still succeed quickly, flush tails, and not tear down.
    const auto t0 = juce::Time::getMillisecondCounter();
    bool called = false;
    chain.switchToPreset (makePreset ("T", 1, 3), [&] (const InputPluginChain::SwitchResult& r) { called = r.ok && r.inPlace; });
    assert (called && juce::Time::getMillisecondCounter() - t0 < 500);
    assert (raw->setCalls.load() == 1 && raw->resets.load() == 1 && closed == 0);

    chain.loadPreset ({});                       // any teardown path announces itself first (editor close)
    assert (closed == 1 && chain.getChainOrder().empty());

    auto fake2 = std::make_unique<FakeInstance>();
    auto id2 = chain.addInstanceForTesting (std::move (fake2));
    chain.removePlugin (id2);
    assert (closed == 2);
    (void) id;
}

void testChainSwitchTimeoutDoesNotTouchState()
{
    InputPluginChain chain;
    chain.prepare (kSampleRate, kBlock);
    auto fake = std::make_unique<FakeInstance>();
    auto* raw = fake.get();
    chain.addInstanceForTesting (std::move (fake));

    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        std::vector<float> in (kBlock, 1.0f), l (kBlock), r (kBlock);
        float* p[2] = { l.data(), r.data() };
        while (! stop.load()) { chain.processBlock (in.data(), p, kBlock); juce::Thread::sleep (2); }
    });
    juce::Thread::sleep (20);

    raw->stallMsValue = 900;
    raw->stallMs = 1;                            // the audio thread gets stuck inside the plugin
    juce::Thread::sleep (10);
    InputPluginChain::SwitchResult res; bool called = false;
    chain.switchToPreset (makePreset ("T", 1, 5), [&] (const InputPluginChain::SwitchResult& r) { called = true; res = r; });
    assert (called && ! res.ok && res.inPlace);
    assert (raw->setCalls.load() == 0 && raw->overlaps.load() == 0);   // never touched state while it was running

    juce::Thread::sleep (1000);                  // stall ends, audio recovers, gain restored
    stop = true; audio.join();
    assert (chain.getPublishedGain() == 1.0f);
}

void testChainSwitchLargeBlockSize()
{
    constexpr int bigBlock = 2048;
    constexpr double sr = 44100.0;               // 46 ms per callback: longer than the old fixed 40 ms grace
    InputPluginChain chain;
    chain.prepare (sr, bigBlock);
    auto fake = std::make_unique<FakeInstance>();
    auto* raw = fake.get();
    chain.addInstanceForTesting (std::move (fake));

    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        std::vector<float> in (bigBlock, 1.0f), l (bigBlock), r (bigBlock);
        float* p[2] = { l.data(), r.data() };
        while (! stop.load()) { chain.processBlock (in.data(), p, bigBlock); juce::Thread::sleep (46); }
    });
    juce::Thread::sleep (100);
    for (int i = 0; i < 3; ++i)
    {
        InputPluginChain::SwitchResult res;
        chain.switchToPreset (makePreset ("T", 1, (char) i), [&] (const InputPluginChain::SwitchResult& r) { res = r; });
        assert (res.ok && res.inPlace);
        juce::Thread::sleep (60);
    }
    stop = true; audio.join();
    assert (raw->setCalls.load() == 3 && raw->overlaps.load() == 0);
    assert (chain.getPublishedGain() == 1.0f);
}

void testLibraryDuplicateIdsGetFreshIds()
{
    auto dir = tempDir();
    ToneLibrary lib (dir);
    auto a = makeTone ("Orig");
    assert (lib.save (a));
    dir.getChildFile (a.id + ".stackrtone").copyFileTo (dir.getChildFile ("Copy of Orig.stackrtone"));

    auto tones = lib.loadAll();
    assert (tones.size() == 2 && tones[0].id != tones[1].id);
    assert (tones[0].id == a.id || tones[1].id == a.id);          // the id-named original keeps its id
    auto again = lib.loadAll();                                    // stable on the next launch
    assert (again.size() == 2 && ((again[0].id == tones[0].id && again[1].id == tones[1].id)
                                  || (again[0].id == tones[1].id && again[1].id == tones[0].id)));
    dir.deleteRecursively();
}

void testSwitcherSupersededFailureNeverStaysBusy()
{
    SwitcherFixture f;
    struct DropBackend : FakeBackend
    {
        void applyTone (const Tone& t, std::function<void (bool, double)> d) override { applied.push_back (t.name); d (false, 0.0); }
    } drop;
    ToneSwitcher sw (drop, f.list, [&f] (const juce::String& id) -> const Tone* { for (auto& t : f.tones) if (t.id == id) return &t; return nullptr; });
    sw.setApplied ("One");
    sw.next();
    assert (! sw.isBusy());
    sw.next();
    assert (! sw.isBusy() && drop.applied.size() == 2);
}

void testSwitcherWatchdogUnblocks()
{
    SwitcherFixture f;
    f.backend.manual = true;
    double now = 0.0;
    f.sw.clockMs = [&] { return now; };
    f.sw.watchdogMs = 1000.0;
    int failures = 0;
    f.sw.onApplied = [&] (const Tone&, bool ok, double) { if (! ok) ++failures; };

    f.sw.next();                                   // completion never arrives
    assert (f.sw.isBusy());
    auto lost = std::move (f.backend.pendingDone);
    now = 1500.0;
    f.sw.tick();                                   // watchdog: abandons it and re-applies the requested tone
    assert (failures == 1 && f.backend.applied.size() == 2);   // Two (lost) then Two again
    lost (true, 10.0);                             // the late completion is ignored
    assert (f.sw.getAppliedId().isEmpty() && f.sw.isBusy());
    auto fresh = std::move (f.backend.pendingDone);
    fresh (true, 12.0);
    assert (! f.sw.isBusy() && f.sw.getAppliedId() == "Two");
}

// APP-L5: a switch that never completes is retried a bounded number of times, then given up on with ONE message.
void testSwitcherWatchdogGivesUpAfterBoundedRetries()
{
    SwitcherFixture f;
    f.backend.manual = true;
    double now = 0.0;
    f.sw.clockMs = [&] { return now; };
    f.sw.watchdogMs = 1000.0;
    f.sw.maxWatchdogRetries = 2;
    int failures = 0, gaveUp = 0;
    f.sw.onApplied = [&] (const Tone&, bool ok, double) { if (! ok) ++failures; };
    f.sw.onGaveUp = [&] (const Tone& t) { ++gaveUp; assert (t.id == "Two"); };

    f.sw.next();                                   // never completes
    for (int round = 0; round < 10; ++round)
    {
        now += 1500.0;
        f.sw.tick();                               // watchdog fires each time the retry also hangs
    }

    assert (gaveUp == 1);                          // exactly one clear message...
    assert (failures == 2);                        // ...after the bounded retries, not a toast per timeout
    assert (! f.sw.isBusy() && ! f.sw.hasPending() && f.sw.hasGivenUp());
    assert (f.backend.applied.size() == 3);        // original + 2 retries, then it stopped

    // The next pedal press is a fresh request: it tries again (and success clears the state).
    f.backend.pendingDone = nullptr;
    f.sw.next();
    assert (f.sw.isBusy() && ! f.sw.hasGivenUp());
    auto fresh = std::move (f.backend.pendingDone);
    fresh (true, 5.0);
    assert (! f.sw.isBusy() && f.sw.getAppliedId() == "Three");
}

// B4: a tone made with a different plug-in that is not installed is reported by name (never "could not be applied").
void testToneForMissingPluginIsNamed()
{
    InputPluginChain chain;
    chain.prepare (48000.0, 128);
    const auto tone = makeTone ("Other amp");
    assert (chain.firstUnavailablePlugin (tone.preset) == "Plug0");
    assert (chain.firstUnavailablePlugin ({}) .isEmpty());

    bool done = false;
    InputPluginChain::SwitchResult res;
    chain.switchToPreset (tone.preset, [&] (const InputPluginChain::SwitchResult& r) { done = true; res = r; });
    assert (done && ! res.ok && res.error.contains ("Plug0"));
    assert (chain.getChainOrder().empty());
}

void testSwitcherQuantizeMissedBoundaryFiresAfterWrap()
{
    SwitcherFixture f;
    f.sw.quantizeToLoop = true;
    f.backend.boundaryMs = 500.0;
    f.sw.next();
    f.backend.boundaryMs = 120.0; f.sw.tick();
    assert (f.backend.applied.empty());
    f.backend.boundaryMs = 1900.0;                 // poll stalled across the boundary: ms jumped up
    f.sw.tick();
    assert (f.backend.applied == std::vector<juce::String> { "Two" });
}

void testToneDeletionFollowsWithSwitch()
{
    SwitcherFixture f;
    f.sw.goTo (1);                                 // on "Two"
    assert (f.sw.getAppliedId() == "Two");
    f.list.remove ("Two");                         // menu delete of the current tone: index now points at "Three"
    assert (f.list.getCurrentId() == "Three");
    f.sw.requestCurrent();
    assert (f.backend.applied.back() == "Three" && f.sw.getAppliedId() == "Three");
    f.list.clear();
    f.sw.requestCurrent();                         // empty list: nothing to apply, not stuck
    assert (! f.sw.isBusy() && ! f.sw.hasPending());
}

void testSwitcherDefersWhileRecording()
{
    SwitcherFixture f;
    f.backend.recording = true;
    f.sw.next();
    assert (f.backend.applied.empty() && f.sw.hasPending() && f.sw.isDeferred());
    f.sw.tick();
    assert (f.backend.applied.empty());            // still held
    f.backend.recording = false;
    f.sw.tick();
    assert (f.backend.applied == std::vector<juce::String> { "Two" } && ! f.sw.isDeferred() && ! f.sw.hasPending());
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
    testChainSwitchUnavailablePluginKeepsOldChain();
    testChainSwitchPartialLoadRollsBack();
    testChainSwitchSupersededStillCallsDone();
    testChainTeardownHookAndReset();
    testChainSwitchTimeoutDoesNotTouchState();
    testChainSwitchLargeBlockSize();
    testLibraryDuplicateIdsGetFreshIds();
    testSwitcherSupersededFailureNeverStaysBusy();
    testSwitcherWatchdogUnblocks();
    testSwitcherWatchdogGivesUpAfterBoundedRetries();
    testToneForMissingPluginIsNamed();
    testSwitcherQuantizeMissedBoundaryFiresAfterWrap();
    testToneDeletionFollowsWithSwitch();
    testSwitcherDefersWhileRecording();

    std::printf ("ToneTests: all passed\n");
    return 0;
}
