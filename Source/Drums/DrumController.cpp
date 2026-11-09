#include "DrumController.h"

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
    current.room = s.room; current.punch = s.punch; current.tone = s.tone; current.humanise = s.humanise;
    pushMix();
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

void DrumController::pushMix()
{
    auto& c = engine.getDrums().control();
    c.level.store (current.level);
    c.room.store (current.room);
    c.punch.store (current.punch);
    c.tone.store (current.tone);
    c.humanise.store (current.humanise);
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
    engine.getDrums().collectGarbage();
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
} // namespace drums
