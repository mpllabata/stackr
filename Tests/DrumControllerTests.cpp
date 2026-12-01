// DrumController + hosted drum plugin (M17): startup sync, async load (message-thread and worker-thread formats),
// fallbacks, the per-plugin crash marker with strikes, and state flushing. Fake instrument, no real plugin, no audio device.
#include "FakeDrumInstrument.h"

#include "../Source/Drums/DrumController.h"

#include <cstdio>

using namespace drums;

#define CHECK(c) do { if (! (c)) { std::printf ("CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

namespace
{
struct FakeHost final : DrumHost
{
    bool tempoLocked() override { return false; }
    int gridBeatsPerBar() override { return 4; }
    bool gridCompound() override { return false; }
    int64_t gridBarSamples() override { return 96000; }
    double sampleRate() override { return 48000.0; }
    void setDrumTempo (double, int, bool) override {}
    void notice (const juce::String& t) override { notices.add (t); }
    juce::StringArray notices;
};

void pump (int ms)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    while (juce::Time::getMillisecondCounter() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
}

juce::PluginDescription fakeDesc (const juce::String& format = "Fake")
{
    juce::PluginDescription d;
    FakeDrumInstrument f;
    f.fillInPluginDescription (d);
    d.pluginFormatName = format;
    return d;
}

juce::String descXml (const juce::PluginDescription& d)
{
    return d.createXml()->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
}

struct Rig
{
    juce::TemporaryFile tmp { ".settings" };
    juce::PropertiesFile::Options opts;
    std::unique_ptr<juce::PropertiesFile> props;
    std::unique_ptr<AudioEngine> eng;
    FakeHost host;
    std::unique_ptr<DrumController> ctl;
    int factoryCalls = 0;
    bool failLoad = false;
    bool markerSeenDuringLoad = false;
    FakeDrumInstrument* lastFake = nullptr;
    juce::String format = "Fake";

    explicit Rig (std::unique_ptr<juce::PropertiesFile> existing = nullptr, const juce::String& savedSettings = {})
    {
        opts.filenameSuffix = ".settings";
        if (existing != nullptr)
            props = std::move (existing);
        else
            props = std::make_unique<juce::PropertiesFile> (tmp.getFile(), opts);
        if (savedSettings.isNotEmpty())
            props->setValue ("drumSettings", savedSettings);
        eng = std::make_unique<AudioEngine>();
        eng->prepareForTesting (48000.0, 512);
        ctl = std::make_unique<DrumController> (*eng, host, props.get());
        ctl->instanceFactory = [this] (const juce::PluginDescription&, double, int, DrumController::InstanceCallback cb)
        {
            ++factoryCalls;
            for (const auto& k : props->getAllProperties().getAllKeys())
                if (k.startsWith ("drumLoading_")) markerSeenDuringLoad = true;
            juce::MessageManager::callAsync ([this, cb = std::move (cb)]() mutable
            {
                if (failLoad)
                {
                    cb (nullptr, "boom");
                    return;
                }
                auto f = std::make_unique<FakeDrumInstrument> (5);
                lastFake = f.get();
                cb (std::move (f), {});
            });
        };
    }
    ~Rig()
    {
        ctl.reset();
        eng.reset();
    }
    static juce::String settingsWithPlugin (const juce::String& format, bool use = true)
    {
        DrumSettings s;
        s.instrument.use = use;
        s.instrument.pluginXml = descXml (fakeDesc (format));
        return juce::JSON::toString (s.toVar());
    }
};

// 1. Relaunch: the saved "use plugin" selection loads on the first ticks (UI and sound must agree).
void startupLoadsSavedPlugin (const juce::String& format)
{
    Rig r ({}, Rig::settingsWithPlugin (format));
    CHECK (r.ctl->instrumentSelected());
    CHECK (! r.ctl->instrumentActive());                       // nothing loaded yet: built-in plays
    r.ctl->tick();
    CHECK (r.ctl->instrumentLoading());
    CHECK (r.markerSeenDuringLoad);                       // per-plugin marker is written before the load starts
    for (int i = 0; i < 100 && r.ctl->instrumentLoading(); ++i) { pump (20); r.ctl->tick(); }
    CHECK (r.factoryCalls == 1);
    CHECK (r.ctl->instrumentProcessor() != nullptr);
    CHECK (r.ctl->instrumentActive());                         // the audio thread now routes to the plugin
    CHECK (r.ctl->instrumentStatus().isEmpty());
    for (const auto& k : r.props->getAllProperties().getAllKeys())
        CHECK (! k.startsWith ("drumLoading_"));               // marker removed once installed
    r.ctl->tick(); pump (10); r.ctl->tick();
    CHECK (r.factoryCalls == 1);                               // and not loaded again
}

// 2. A failing load falls back to the built-in kit with a message, and is not retried every tick.
void failedLoadFallsBack()
{
    Rig r ({}, Rig::settingsWithPlugin ("Fake"));
    r.failLoad = true;
    r.ctl->tick();
    for (int i = 0; i < 50; ++i) { pump (10); r.ctl->tick(); }
    CHECK (r.factoryCalls == 1);
    CHECK (! r.ctl->instrumentActive() && ! r.ctl->instrumentSelected());
    CHECK (r.ctl->instrumentStatus().contains ("built-in kit"));
    for (const auto& k : r.props->getAllProperties().getAllKeys())
        CHECK (! k.startsWith ("drumLoading_"));
}

// 3. A blacklisted plugin is refused without ever being loaded.
void blacklistedIsRefused()
{
    Rig r ({}, Rig::settingsWithPlugin ("Fake"));
    r.eng->getInputPluginChain().getBlacklist().add ("fake:drums", "test");
    r.ctl->tick();
    pump (30);
    CHECK (r.factoryCalls == 0);
    CHECK (! r.ctl->instrumentActive());
    CHECK (r.ctl->instrumentStatus().contains ("blacklisted"));
}

// 4. Crash marker: first strike skips the plugin, second blacklists it; a clean load forgets the strikes.
void crashMarkerStrikes()
{
    juce::TemporaryFile tmp (".settings");
    juce::PropertiesFile::Options opts;
    opts.filenameSuffix = ".settings";
    const auto saved = Rig::settingsWithPlugin ("Fake");
    const juce::String id = "fake:drums";
    const auto key = "drumLoading_" + juce::String (id.hashCode64());
    {
        auto p = std::make_unique<juce::PropertiesFile> (tmp.getFile(), opts);
        p->setValue (key, id);                                  // the previous run ended while loading
        Rig r (std::move (p), saved);
        r.ctl->tick();
        pump (30);
        CHECK (r.factoryCalls == 0);                            // skipped
        CHECK (! r.ctl->instrumentSelected());
        CHECK (r.ctl->instrumentStatus().contains ("closed while loading"));
        CHECK (! r.eng->getInputPluginChain().getBlacklist().contains (id));   // one strike is not a blacklisting
        CHECK (r.props->getIntValue ("drumStrikes_" + juce::String (id.hashCode64())) == 1);
        r.props->saveIfNeeded();
        // the user picks it again and it loads fine: strikes are forgotten
        auto d = fakeDesc();
        r.ctl->chooseInstrument (d);
        for (int i = 0; i < 100 && r.ctl->instrumentLoading(); ++i) { pump (10); r.ctl->tick(); }
        CHECK (r.ctl->instrumentActive());
        CHECK (r.props->getIntValue ("drumStrikes_" + juce::String (id.hashCode64())) == 0);
    }
    {
        // two strikes in a row -> blacklisted
        auto p = std::make_unique<juce::PropertiesFile> (tmp.getFile(), opts);
        p->setValue (key, id);
        p->setValue ("drumStrikes_" + juce::String (id.hashCode64()), 1);
        Rig r (std::move (p), saved);
        r.ctl->tick();
        pump (30);
        CHECK (r.eng->getInputPluginChain().getBlacklist().contains (id));
        CHECK (r.ctl->instrumentStatus().contains ("blacklisted"));
        CHECK (r.factoryCalls == 0);
    }
}

// 5. Plugin state: captured on flush (persisted through onEdited), reloaded plugin gets the saved blob.
void stateFlush()
{
    Rig r;
    int edits = 0;
    r.ctl->onEdited = [&] (const DrumSettings&) { ++edits; };
    r.ctl->chooseInstrument (fakeDesc());
    for (int i = 0; i < 100 && r.ctl->instrumentLoading(); ++i) { pump (10); r.ctl->tick(); }
    CHECK (r.ctl->instrumentActive() && r.lastFake != nullptr);
    const int before = edits;
    r.ctl->flushInstrumentState();
    CHECK (edits == before);                                    // unchanged state: nothing to persist
    const char blob[] = "kit=Rock";
    r.lastFake->setStateInformation (blob, 8);                  // the user picked a kit in the plugin's window
    r.ctl->setEditorOpen (true);
    r.ctl->flushInstrumentState();
    CHECK (edits == before + 1);
    CHECK (r.ctl->settings().instrument.stateBase64.isNotEmpty());
    juce::MemoryBlock mb;
    mb.fromBase64Encoding (r.ctl->settings().instrument.stateBase64);
    CHECK (mb.getSize() == 8 && std::memcmp (mb.getData(), blob, 8) == 0);

    // the same settings applied again (e.g. song reload) must not reload the live plugin
    const auto calls = r.factoryCalls;
    r.ctl->applySettings (r.ctl->settings(), false);
    pump (30);
    CHECK (r.factoryCalls == calls);

    // quitting flushes too
    r.lastFake->setStateInformation ("x", 1);
    r.ctl->shutdown();
    CHECK (r.ctl->settings().instrument.stateBase64 != "");
}

// 6. Built-in kit again: the engine goes back to the sampler; plugin selection survives for "Drum plugin".
void backToBuiltIn()
{
    Rig r;
    r.ctl->chooseInstrument (fakeDesc());
    for (int i = 0; i < 100 && r.ctl->instrumentLoading(); ++i) { pump (10); r.ctl->tick(); }
    CHECK (r.ctl->instrumentActive());
    r.ctl->useBuiltInKit();
    CHECK (! r.ctl->instrumentActive() && ! r.ctl->instrumentSelected());
    CHECK (r.ctl->instrumentName() == "FakeDrums");
    r.ctl->usePluginAgain();
    CHECK (r.ctl->instrumentActive());                          // still loaded: instant
    CHECK (r.factoryCalls == 1);
}
} // namespace

// APP-M7: the default groove is restored at launch only from settings written by a build that carries the marker key.
void restoreDefaultGrooveNeedsMarker()
{
    juce::String id;
    {
        Rig probe;
        if (probe.ctl->library().grooves().empty()) return;     // assets not found: nothing to test
        id = probe.ctl->library().grooves().front().id;
    }
    DrumSettings s;
    s.grooveId = id;
    const auto json = juce::JSON::toString (s.toVar(), true);

    Rig oldSettings (nullptr, json);                            // old file: groove saved, no marker
    oldSettings.ctl->restoreDefaultGroove();
    CHECK (! oldSettings.ctl->hasGroove());

    Rig fresh;
    fresh.props->setValue ("drumSettings", json);
    fresh.props->setValue ("drumGrooveRestore", 1);
    fresh.ctl->restoreDefaultGroove();                          // ctl was built before the keys: it starts groove-less
    CHECK (fresh.ctl->hasGroove() && fresh.ctl->settings().grooveId == id);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    startupLoadsSavedPlugin ("Fake");            // message-thread build
    startupLoadsSavedPlugin ("AudioUnit");       // worker-thread build (setState + prepareToPlay off the UI thread)
    failedLoadFallsBack();
    blacklistedIsRefused();
    crashMarkerStrikes();
    stateFlush();
    backToBuiltIn();
    restoreDefaultGrooveNeedsMarker();
    std::puts ("DrumControllerTests passed");
    return 0;
}
