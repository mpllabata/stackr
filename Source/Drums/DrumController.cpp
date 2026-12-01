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
    pushMix();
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
    loadPool.removeAllJobs (true, 20000);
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
    current.room = s.room; current.punch = s.punch; current.tone = s.tone; current.humanise = s.humanise;
    current.busBypass = s.busBypass;
    pushMix();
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

void DrumController::restoreDefaultGroove()
{
    // Only settings written by a build that keeps the groove here (marker key) may restore one: an older file holds
    // whatever groove was last in use, possibly a song's.
    if (props == nullptr || current.hasGroove() || ! props->containsKey ("drumGrooveRestore"))
        return;
    DrumSettings saved;
    if (! DrumSettings::fromVar (juce::JSON::parse (props->getValue ("drumSettings")), saved) || ! saved.hasGroove())
        return;
    auto s = current;                 // keep the already-loaded preferences
    s.grooveId = saved.grooveId;
    applySettings (s, false, false);  // the persisted BPM stays; a groove that no longer exists is dropped silently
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

void DrumController::pushMix()
{
    auto& c = engine.getDrums().control();
    c.level.store (current.level);
    c.room.store (current.room);
    c.punch.store (current.punch);
    c.tone.store (current.tone);
    c.humanise.store (current.humanise);
    c.busBypass.store (current.busBypass);
}

void DrumController::setMix (float room, float punch, float tone)
{
    current.room = room < 0.0f ? -1.0f : juce::jlimit (0.0f, 1.0f, room);
    current.punch = punch < 0.0f ? -1.0f : juce::jlimit (0.0f, 1.0f, punch);
    current.tone = tone < 0.0f ? -1.0f : juce::jlimit (0.0f, 1.0f, tone);
    pushMix();
    edited();
}

void DrumController::setHumanise (float amount)
{
    current.humanise = juce::jlimit (0.0f, 1.0f, amount);
    pushMix();
    edited();
}

void DrumController::setBusBypass (bool bypass)
{
    current.busBypass = bypass;
    pushMix();
    edited();
}

BusPreset DrumController::effectiveMix() const
{
    BusPreset b;
    if (const auto* k = lib.findKit (lib.resolveKitId (current.kitId)))
        b = k->bus;
    if (current.room >= 0.0f)  b.room = current.room;
    if (current.punch >= 0.0f) b.punch = current.punch;
    if (current.tone >= 0.0f)  b.tone = current.tone;
    return b;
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
    {
        const auto now = juce::Time::getMillisecondCounter();
        // The chosen plugin is not loaded (first tick after launch, or a song switch that hasn't loaded it yet): load it.
        if (current.instrument.use && current.instrument.hasPlugin() && ! instrumentLoadingNow && instrument().plugin() == nullptr)
            syncInstrument();
        if (now - lastLatencyPollMs > 1000)
        {
            lastLatencyPollMs = now;
            instrument().refreshLatency();       // plugins may change their latency after a preset / mode change
        }
        if (editorOpen && now - lastStateFlushMs > 5000)
        {
            lastStateFlushMs = now;
            flushInstrumentState();
        }
    }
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

juce::String DrumController::instrumentId() const
{
    juce::PluginDescription d;
    return parseDescription (current.instrument.pluginXml, d) ? d.createIdentifierString() : juce::String();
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

namespace
{
    juce::String markerKey (const juce::String& id)  { return "drumLoading_" + juce::String (id.hashCode64()); }
    juce::String strikeKey (const juce::String& id)  { return "drumStrikes_" + juce::String (id.hashCode64()); }
}

void DrumController::loadInstrumentAsync()
{
    juce::PluginDescription desc;
    auto fail = [this] (const juce::String& msg)
    {
        instrumentMessage = msg;
        current.instrument.use = false;
        engine.getDrums().control().useInstrument.store (false);
        changed();
    };
    if (! parseDescription (current.instrument.pluginXml, desc))
    {
        fail ("Drum plugin description is unreadable");
        return;
    }
    if (engine.getInputPluginChain().getBlacklist().contains (desc.fileOrIdentifier))
    {
        fail (desc.name + " is blacklisted (it crashed the scanner): using the built-in kit");
        return;
    }
    if (! instanceFactory && ! formats.doesPluginStillExist (desc))
    {
        fail (desc.name + " is not installed: using the built-in kit");
        return;
    }

    const unsigned gen = ++loadGeneration;
    instrumentLoadingNow = true;
    instrumentMessage = "Loading " + desc.name + "...";
    // Crash guard: a per-plugin marker lives from here until the plugin is installed (state restore and prepare included).
    // If the app dies in between, the next launch skips that plugin (and blacklists it on a second strike).
    if (props != nullptr)
    {
        props->setValue (markerKey (desc.fileOrIdentifier), desc.fileOrIdentifier);
        props->saveIfNeeded();
    }
    auto clearMarker = [this, id = desc.fileOrIdentifier]
    {
        if (props != nullptr)
        {
            props->removeValue (markerKey (id));
            props->saveIfNeeded();
        }
    };
    juce::MemoryBlock state;
    state.fromBase64Encoding (current.instrument.stateBase64);
    const auto xml = current.instrument.pluginXml;
    const auto stateText = current.instrument.stateBase64;
    const auto token = alive;
    auto& src = engine.getDrums().instrument();
    const double rate = src.sampleRate() > 0.0 ? src.sampleRate() : host.sampleRate();
    const int block = src.blockSize();

    // Final step (message thread): publish the prepared plugin to the audio thread.
    auto finish = [this, token, gen, desc, xml, stateText, clearMarker, fail] (std::unique_ptr<InstrumentSource::Slot> slot, const juce::String& error)
    {
        if (! token->load())
            return;
        clearMarker();
        if (gen != loadGeneration)
            return;                                     // superseded: the newer request owns the status
        instrumentLoadingNow = false;
        if (slot == nullptr)
        {
            fail ((error.isEmpty() ? "Could not load " + desc.name : error) + " - using the built-in kit");
            return;
        }
        if (onBeforeInstrumentUnload)
            onBeforeInstrumentUnload();
        engine.getDrums().collectGarbage();
        engine.getDrums().instrument().publishSlot (std::move (slot));
        loadedPluginXml = xml;
        loadedStateB64 = stateText;
        instrumentMessage = {};
        if (props != nullptr)
            props->removeValue (strikeKey (desc.fileOrIdentifier));   // it loads fine: forget earlier strikes
        engine.getDrums().control().useInstrument.store (current.instrument.use);
        changed();
    };

    // setStateInformation + prepareToPlay can take seconds for a big kit. AudioUnits are created and driven off the
    // message thread safely (JUCE's AU hosting doesn't need it), so that part runs on a worker; VST3 plugins commonly
    // require the message thread for state/prepare, so those stay on it (the UI shows "Loading..." meanwhile).
    const bool background = desc.pluginFormatName == "AudioUnit";
    auto created = [this, token, gen, state, rate, block, background, finish, clearMarker]
        (std::unique_ptr<juce::AudioPluginInstance> inst, const juce::String& error) mutable
    {
        if (! token->load())
            return;
        if (inst == nullptr || gen != loadGeneration)
        {
            finish (nullptr, error);     // clears the marker; reports a failure only if this load is still the current one
            return;
        }
        if (! background)
        {
            juce::String err;
            auto slot = InstrumentSource::buildSlot (std::move (inst), state, rate, block, err);
            finish (std::move (slot), err);
            return;
        }
        auto holder = std::make_shared<std::unique_ptr<juce::AudioPluginInstance>> (std::move (inst));
        loadPool.addJob ([this, token, holder, state, rate, block, finish]() mutable
        {
            juce::String err;
            auto slot = InstrumentSource::buildSlot (std::move (*holder), state, rate, block, err);
            if (! token->load())
                return;                                  // shutting down: the plugin is dropped with the pool
            auto shared = std::make_shared<std::unique_ptr<InstrumentSource::Slot>> (std::move (slot));
            juce::MessageManager::callAsync ([finish, shared, err]() mutable { finish (std::move (*shared), err); });
        });
    };

    if (instanceFactory)
        instanceFactory (desc, rate, block, std::move (created));
    else
        formats.createPluginInstanceAsync (desc, rate, block, std::move (created));
    changed();
}

void DrumController::startupSafetyCheck()
{
    if (props == nullptr)
        return;
    // A marker that is still there means the app ended while that plugin was loading: a crash in the plugin, or the user
    // quit/force-quit mid-load. First time: skip it (built-in kit) and say so; the second strike blacklists it.
    juce::StringArray stale;
    const auto keys = props->getAllProperties().getAllKeys();
    for (const auto& k : keys)
        if (k.startsWith ("drumLoading_"))
            stale.add (props->getValue (k));
    for (const auto& k : keys)
        if (k.startsWith ("drumLoading_"))
            props->removeValue (k);
    if (stale.isEmpty())
        return;
    juce::String msg;
    for (const auto& id : stale)
    {
        const int strikes = props->getIntValue (strikeKey (id), 0) + 1;
        props->setValue (strikeKey (id), strikes);
        juce::PluginDescription d;
        const bool isCurrent = parseDescription (current.instrument.pluginXml, d) && d.fileOrIdentifier == id;
        const auto name = isCurrent ? d.name : juce::File (id).getFileNameWithoutExtension();
        if (strikes >= 2)
        {
            engine.getInputPluginChain().getBlacklist().add (id, "the app ended while loading it as a drum instrument (twice)");
            msg = name + " ended the app while loading twice: it is blacklisted, using the built-in kit";
        }
        else
            msg = "Stackr closed while loading " + name + ": skipped, using the built-in kit (pick it again to retry)";
        if (isCurrent)
            current.instrument.use = false;
    }
    props->saveIfNeeded();
    syncInstrument();
    instrumentMessage = msg;
    changed();
}

void DrumController::shutdown()
{
    flushInstrumentState();
    if (props != nullptr)
        props->saveIfNeeded();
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
    instrument().refreshLatency();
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
