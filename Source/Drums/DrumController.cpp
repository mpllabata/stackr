#include "DrumController.h"

#include <algorithm>
#include <cmath>

namespace drums
{
DrumController::DrumController (AudioEngine& e, DrumHost& h, juce::PropertiesFile* settings)
    : engine (e), host (h), props (settings), lib (DrumLibrary::findAssetsRoot())
{
    juce::String err;
    if (! lib.reload (&err))
        kitMessage = "Drum assets missing: " + err;

    if (props != nullptr)
    {
        favourites.addTokens (props->getValue ("drumFavourites"), ",", "");
        favourites.removeEmptyStrings();
        favourites.removeDuplicates (false);
        DrumSettings saved;
        if (DrumSettings::fromVar (juce::JSON::parse (props->getValue ("drumSettings")), saved))
        {
            current = saved;
            current.grooveId = {};     // the app default keeps preferences (kit, level, fills), never a groove
        }
    }
    engine.getDrums().control().level.store (current.level);
    engine.getDrums().control().fillEvery.store (current.fillEvery);

    juce::addDefaultFormatsToManager (formats);
    if (props != nullptr)
        if (auto xml = juce::parseXML (props->getValue ("drumKnownPlugins")))
            engine.getInputPluginChain().restoreKnownPlugins (*xml);
    engine.getDrums().instrument().noteMap().setRoles (current.instrument.map.effective());
}

DrumController::~DrumController()
{
    alive->store (false);
    pool.removeAllJobs (true, 5000);
}

//==============================================================================
void DrumController::applySettings (const DrumSettings& sIn, bool fromUser, bool adoptGrooveBpm)
{
    DrumSettings s = sIn;
    const bool grooveChanged = s.grooveId != current.grooveId;
    const bool kitChanged = s.kitId != current.kitId;
    if (grooveChanged && ! fromUser && isRunning())
        stop();     // a song change never carries running drums along (explicit start per song)

    current.start = s.start;
    current.countInOnly = s.countInOnly;
    current.fillEvery = sanitiseFillEvery (s.fillEvery);
    current.level = juce::jlimit (0.0f, 1.0f, s.level);
    current.kitId = s.kitId;
    const bool instrumentChanged = ! (s.instrument == current.instrument);
    current.instrument = s.instrument;
    engine.getDrums().control().level.store (current.level);
    engine.getDrums().control().fillEvery.store (current.fillEvery);

    if (grooveChanged)
    {
        if (s.hasGroove())
        {
            if (! setGroove (s.grooveId, adoptGrooveBpm) && ! fromUser)
            {
                current.grooveId = {};
                changed();
            }
            // setGroove already reported edits when called from the UI path below
        }
        else
        {
            current.grooveId = {};
            stop();
        }
    }
    if (kitChanged || loadedKitId.isEmpty())
        loadKitIfNeeded();
    if (instrumentChanged)
        syncInstrument();
    if (fromUser)
        edited();
    else
        changed();
}

bool DrumController::setGroove (const juce::String& id, bool adoptGrooveBpm)
{
    juce::String err;
    auto g = lib.loadGroove (id, &err);
    if (g == nullptr)
    {
        host.notice ("Groove unavailable: " + err);
        return false;
    }
    if (host.tempoLocked())
    {
        if (! grooveFitsGrid (*g, host.gridBeatsPerBar(), host.gridCompound()))
        {
            host.notice (juce::String (tempo::signatureText (g->beatsPerBar, g->compound)) + " groove doesn't fit the loops ("
                         + juce::String (tempo::signatureText (host.gridBeatsPerBar(), host.gridCompound())) + ") - clear all first");
            return false;
        }
    }
    else
    {
        host.setDrumTempo (adoptGrooveBpm ? (double) g->bpm : 0.0, g->beatsPerBar, g->compound);   // the drum clock owns the grid
    }
    publishGrooveToEngine (*g);
    current.grooveId = id;
    return true;
}

void DrumController::clearGroove()
{
    stop();
    current.grooveId = {};
    edited();
}

void DrumController::publishGrooveToEngine (const Groove& g)
{
    engine.getDrums().collectGarbage();
    engine.getDrums().publishGroove (std::make_unique<Groove> (g));
}

void DrumController::setStartMode (StartMode m, bool countInOnly)
{
    current.start = m;
    current.countInOnly = countInOnly && m == StartMode::AfterCountIn;
    edited();
}

void DrumController::setFillEvery (int bars)
{
    current.fillEvery = sanitiseFillEvery (bars);
    engine.getDrums().control().fillEvery.store (current.fillEvery);
    edited();
}

void DrumController::setLevel (float level)
{
    current.level = juce::jlimit (0.0f, 1.0f, level);
    engine.getDrums().control().level.store (current.level);
    edited();
}

void DrumController::setKit (const juce::String& kitId)
{
    current.kitId = kitId;
    loadKitIfNeeded();
    edited();
}

//==============================================================================
void DrumController::start()
{
    if (! hasGroove())
    {
        host.notice ("Pick a groove on the Drums page first");
        return;
    }
    if (host.gridBarSamples() <= 0)
    {
        host.notice ("Drums need a tempo - choose SET TEMPO");
        return;
    }
    if (isPreviewing())
        stopPreview();
    engine.getDrums().control().stopAtLoopStart.store (false);
    engine.getDrums().control().requestStart (StartKind::AtBoundary);
    changed();
}

void DrumController::stop()
{
    engine.getDrums().control().requestStop();
    changed();
}

void DrumController::toggleStartStop()
{
    if (isRunning() || isArmed())
        stop();
    else
        start();
}

void DrumController::playFill()
{
    if (! hasGroove() || ! isRunning())
        return;
    engine.getDrums().control().requestFill();
}

DrumController::RecordPlan DrumController::planFirstLoop (int configuredCountInBars)
{
    if (! hasGroove() || host.gridBarSamples() <= 0)
        return {};
    if (isPreviewing())
        stopPreview();
    return drums::planFirstLoop (engine.getDrums().control(), current.start, current.countInOnly, isRunning(), configuredCountInBars);
}

//==============================================================================
int64_t DrumController::previewBarFor (const Groove& g)
{
    if (host.tempoLocked() && host.gridBarSamples() > 0)
        return std::max<int64_t> (1, host.gridBarSamples() * g.beatsPerBar / std::max (1, host.gridBeatsPerBar()));
    return std::max<int64_t> (1, tempo::barSamplesForBpm (g.bpm, g.beatsPerBar, host.sampleRate()));
}

void DrumController::startPreview (const juce::String& id)
{
    auto g = lib.loadGroove (id);
    if (g == nullptr)
        return;
    engine.getDrums().collectGarbage();
    engine.getDrums().publishPreview (std::make_unique<Groove> (*g));
    engine.getDrums().control().startPreview (previewBarFor (*g));
    previewGrooveId = id;
    lastPreviewing = true;
    changed();
}

void DrumController::stopPreview()
{
    engine.getDrums().control().stopPreview();
    previewGrooveId = {};
    changed();
}

//==============================================================================
void DrumController::toggleFavourite (const juce::String& id)
{
    if (favourites.contains (id))
        favourites.removeString (id);
    else
        favourites.add (id);
    if (props != nullptr)
    {
        props->setValue ("drumFavourites", favourites.joinIntoString (","));
        props->saveIfNeeded();
    }
    changed();
}

//==============================================================================
void DrumController::loadKitIfNeeded()
{
    const double rate = host.sampleRate();
    const auto kitId = lib.resolveKitId (current.kitId);
    if (kitId.isEmpty() || rate < 8000.0)
        return;
    if (kitId == loadedKitId && std::abs (rate - loadedKitRate) < 0.5)
        return;
    if (loadInFlight.exchange (true))
        return;                                      // tick() retries once the running load is done

    const auto token = alive;
    pool.addJob ([this, kitId, rate, token]
    {
        juce::String err;
        auto kit = lib.loadKit (kitId, rate, &err);
        if (! token->load())
            return;
        if (kit != nullptr)
            engine.getDrums().publishKit (std::move (kit));
        juce::MessageManager::callAsync ([this, token, kitId, rate, err]
        {
            if (! token->load())
                return;
            loadInFlight.store (false);
            if (err.isEmpty())
            {
                loadedKitId = kitId;
                loadedKitRate = rate;
                kitMessage = {};
            }
            else
            {
                kitMessage = "Kit not loaded: " + err;
                loadedKitId = kitId;      // don't retry a broken kit every frame
                loadedKitRate = rate;
            }
            changed();
        });
    });
}

void DrumController::tick()
{
    if (! startupChecked)
    {
        startupChecked = true;
        startupSafetyCheck();
    }
    engine.getDrums().collectGarbage();
    if (testStep >= 0 && (juce::int32) (juce::Time::getMillisecondCounter() - testNextMs) >= 0)
    {
        static const Role seq[] = { Role::Kick, Role::Snare, Role::HatClosed, Role::HatClosed, Role::HatPedal, Role::HatOpen,
                                    Role::CrossStick, Role::TomHigh, Role::TomMid, Role::TomLow, Role::Crash, Role::Ride };
        if (testStep < (int) (sizeof (seq) / sizeof (seq[0])))
        {
            testHit (seq[testStep++]);
            testNextMs = juce::Time::getMillisecondCounter() + 260;
        }
        else
            testStep = -1;
    }
    if (! loadInFlight.load())
        loadKitIfNeeded();                           // also follows device sample-rate changes

    const bool pv = isPreviewing();
    if (lastPreviewing && ! pv && previewGrooveId.isNotEmpty())
    {
        previewGrooveId = {};
        changed();
    }
    lastPreviewing = pv;
}

//==============================================================================
// Drum source (M17)
namespace
{
    bool parseDescription (const juce::String& xml, juce::PluginDescription& out)
    {
        if (auto e = juce::parseXML (xml))
            return out.loadFromXml (*e);
        return false;
    }
    juce::String stateToBase64 (const juce::MemoryBlock& mb) { return mb.getSize() > 0 ? mb.toBase64Encoding() : juce::String(); }
}

std::vector<juce::PluginDescription> DrumController::availableInstruments() const
{
    std::vector<juce::PluginDescription> out;
    auto& chain = engine.getInputPluginChain();
    for (const auto& d : chain.getKnownPlugins().getTypes())
        if (d.isInstrument && ! chain.getBlacklist().contains (d.fileOrIdentifier))
            out.push_back (d);
    std::sort (out.begin(), out.end(), [] (const auto& a, const auto& b)
               { return a.name.compareIgnoreCase (b.name) < 0 || (a.name.equalsIgnoreCase (b.name) && a.pluginFormatName < b.pluginFormatName); });
    return out;
}

void DrumController::scanInstruments()
{
    if (isScanningPlugins())
        return;
    const auto token = alive;
    scanText = "Scanning...";
    changed();
    engine.getInputPluginChain().scanForPluginsAsync (false,
        [this, token] (const juce::String& p)
        {
            if (! token->load()) return;
            scanText = "Scanning " + juce::File (p).getFileNameWithoutExtension();
            changed();
        },
        [this, token] (int added, int blacklisted)
        {
            if (! token->load()) return;
            scanText = juce::String (added) + " found" + (blacklisted > 0 ? ", " + juce::String (blacklisted) + " skipped" : juce::String());
            saveKnownPlugins();
            changed();
        });
}

void DrumController::saveKnownPlugins()
{
    if (props == nullptr)
        return;
    if (auto xml = engine.getInputPluginChain().knownPluginsToXml())
        props->setValue ("drumKnownPlugins", xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()));
    props->saveIfNeeded();
}

juce::String DrumController::instrumentName() const
{
    juce::PluginDescription d;
    return parseDescription (current.instrument.pluginXml, d) ? d.name : juce::String();
}

double DrumController::instrumentLatencyMs() const
{
    const double sr = engine.getDrums().instrument().sampleRate();
    return sr > 0.0 ? 1000.0 * engine.getDrums().instrument().latencySamples() / sr : 0.0;
}

void DrumController::useBuiltInKit()
{
    ++loadGeneration;
    current.instrument.use = false;
    instrumentLoadingNow = false;
    instrumentMessage = {};
    syncInstrument();
    edited();
}

void DrumController::usePluginAgain()
{
    if (! current.instrument.hasPlugin())
        return;
    current.instrument.use = true;
    syncInstrument();
    edited();
}

void DrumController::chooseInstrument (const juce::PluginDescription& d)
{
    auto xml = d.createXml();
    if (xml == nullptr)
        return;
    const auto text = xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
    if (text != current.instrument.pluginXml)
        current.instrument.stateBase64 = {};          // a different plugin: its own default sound
    current.instrument.pluginXml = text;
    current.instrument.use = true;
    syncInstrument();
    edited();
}

void DrumController::unloadInstrument()
{
    if (onBeforeInstrumentUnload)
        onBeforeInstrumentUnload();
    engine.getDrums().control().useInstrument.store (false);
    engine.getDrums().collectGarbage();
    engine.getDrums().instrument().uninstall();
    loadedPluginXml = {};
    loadedStateB64 = {};
}

void DrumController::syncInstrument()
{
    auto& ins = current.instrument;
    ins.map.id = ins.map.id.isEmpty() ? juce::String ("gm") : ins.map.id;
    engine.getDrums().instrument().noteMap().setRoles (ins.map.effective());
    if (! ins.hasPlugin())
    {
        if (loadedPluginXml.isNotEmpty() || instrument().plugin() != nullptr)
            unloadInstrument();
        engine.getDrums().control().useInstrument.store (false);
        return;
    }
    if (! ins.use)
    {
        engine.getDrums().control().useInstrument.store (false);   // plugin stays loaded (idle = no CPU) for a quick switch back
        return;
    }
    if (loadedPluginXml == ins.pluginXml && loadedStateB64 == ins.stateBase64 && instrument().plugin() != nullptr)
    {
        engine.getDrums().control().useInstrument.store (true);
        return;
    }
    loadInstrumentAsync();
}

void DrumController::loadInstrumentAsync()
{
    juce::PluginDescription desc;
    if (! parseDescription (current.instrument.pluginXml, desc))
    {
        instrumentMessage = "Drum plugin description is unreadable";
        current.instrument.use = false;
        return;
    }
    auto& chain = engine.getInputPluginChain();
    if (chain.getBlacklist().contains (desc.fileOrIdentifier))
    {
        instrumentMessage = desc.name + " is blacklisted (it crashed the scanner): using the built-in kit";
        current.instrument.use = false;
        engine.getDrums().control().useInstrument.store (false);
        return;
    }
    if (! formats.doesPluginStillExist (desc))
    {
        instrumentMessage = desc.name + " is not installed: using the built-in kit";
        current.instrument.use = false;
        engine.getDrums().control().useInstrument.store (false);
        return;
    }

    const unsigned gen = ++loadGeneration;
    instrumentLoadingNow = true;
    instrumentMessage = "Loading " + desc.name + "...";
    // Crash guard: a plugin that takes the app down while loading is blacklisted at the next launch.
    if (props != nullptr)
    {
        props->setValue ("drumPluginLoading", desc.fileOrIdentifier);
        props->saveIfNeeded();
    }
    juce::MemoryBlock state;
    state.fromBase64Encoding (current.instrument.stateBase64);
    const auto xml = current.instrument.pluginXml;
    const auto stateText = current.instrument.stateBase64;
    const auto token = alive;
    auto& src = engine.getDrums().instrument();
    const double rate = src.sampleRate() > 0.0 ? src.sampleRate() : host.sampleRate();
    const int block = src.blockSize();

    formats.createPluginInstanceAsync (desc, rate, block,
        [this, token, gen, desc, state, xml, stateText] (std::unique_ptr<juce::AudioPluginInstance> inst, const juce::String& error)
        {
            if (! token->load())
                return;
            if (props != nullptr)
            {
                props->removeValue ("drumPluginLoading");
                props->saveIfNeeded();
            }
            if (gen != loadGeneration)
                return;                                     // superseded: the newer request owns the status
            instrumentLoadingNow = false;
            if (inst == nullptr)
            {
                instrumentMessage = (error.isEmpty() ? "Could not load " + desc.name : error) + " - using the built-in kit";
                current.instrument.use = false;
                engine.getDrums().control().useInstrument.store (false);
                changed();
                return;
            }
            if (onBeforeInstrumentUnload)
                onBeforeInstrumentUnload();
            engine.getDrums().collectGarbage();
            const auto err = engine.getDrums().instrument().install (std::move (inst), state);
            if (err.isNotEmpty())
            {
                instrumentMessage = err + " - using the built-in kit";
                current.instrument.use = false;
                engine.getDrums().control().useInstrument.store (false);
                changed();
                return;
            }
            loadedPluginXml = xml;
            loadedStateB64 = stateText;
            instrumentMessage = {};
            engine.getDrums().control().useInstrument.store (current.instrument.use);
            changed();
        });
    changed();
}

void DrumController::startupSafetyCheck()
{
    if (props == nullptr)
        return;
    const auto crashed = props->getValue ("drumPluginLoading");
    if (crashed.isEmpty())
        return;
    props->removeValue ("drumPluginLoading");
    props->saveIfNeeded();
    engine.getInputPluginChain().getBlacklist().add (crashed, "crashed the app while loading as a drum instrument");
    juce::PluginDescription d;
    if (parseDescription (current.instrument.pluginXml, d) && d.fileOrIdentifier == crashed)
        current.instrument.use = false;
    syncInstrument();
    instrumentMessage = "A drum plugin crashed the app last time: it is blacklisted, using the built-in kit";
    changed();
}

void DrumController::setNoteMapPreset (const juce::String& id)
{
    if (id == "custom")
        current.instrument.map.custom = current.instrument.map.effective();   // start from what is playing now
    current.instrument.map.id = (id == "custom" || findNoteMapPreset (id) != nullptr) ? id : juce::String ("gm");
    engine.getDrums().instrument().noteMap().setRoles (current.instrument.map.effective());
    edited();
}

void DrumController::setCustomNote (Role r, int note)
{
    auto& m = current.instrument.map;
    if (m.id != "custom")
    {
        m.custom = m.effective();
        m.id = "custom";
    }
    m.custom[(size_t) r] = juce::jlimit (-1, 127, note);
    engine.getDrums().instrument().noteMap().setRoles (m.effective());
    edited();
}

void DrumController::flushInstrumentState()
{
    if (instrument().plugin() == nullptr || loadedPluginXml.isEmpty() || loadedPluginXml != current.instrument.pluginXml)
        return;
    const auto b64 = stateToBase64 (instrument().getState());
    if (b64 == loadedStateB64)
        return;
    loadedStateB64 = b64;                    // the live plugin already has this state: no reload
    current.instrument.stateBase64 = b64;
    edited();
}

void DrumController::testHit (Role r)
{
    engine.getDrums().playTestHit (stackrNote (r));
}

void DrumController::testHits()
{
    testStep = 0;
    testNextMs = juce::Time::getMillisecondCounter();
}
} // namespace drums
