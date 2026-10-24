#include "SongController.h"

#include <algorithm>

SongController::SongController (SongLibrary& lib, SongHost& h) : library (lib), host (h) {}
SongController::~SongController() { *alive = false; }

void SongController::reload (juce::StringArray* problems)
{
    songList = library.loadSongs (problems);
    setLists = library.loadSetLists (problems);

    // Set lists keep ids of songs that failed to load: an unreadable song file must not be erased from
    // the set list the next time it is saved. They are only skipped for navigation/display.
    if (findSong (activeSongId) == nullptr) activeSongId = {};
    if (findSetList (activeSetListId) == nullptr) activeSetListId = {};
    armedId = {};
    changed();
}

const songs::Song* SongController::findSong (const juce::String& id) const
{
    for (const auto& s : songList)
        if (s.id == id && id.isNotEmpty())
            return &s;
    return nullptr;
}

const songs::SetList* SongController::findSetList (const juce::String& id) const
{
    for (const auto& s : setLists)
        if (s.id == id && id.isNotEmpty())
            return &s;
    return nullptr;
}

songs::Song* SongController::mutableSong (const juce::String& id)
{
    return const_cast<songs::Song*> (findSong (id));
}

songs::SetList* SongController::mutableSetList (const juce::String& id)
{
    return const_cast<songs::SetList*> (findSetList (id));
}

bool SongController::saveSong (songs::Song& s)
{
    if (library.save (s))
        return true;
    host.notice ("Could not write the song file for \"" + s.name + "\"");
    return false;
}

bool SongController::saveSetList (songs::SetList& s)
{
    if (library.save (s))
        return true;
    host.notice ("Could not write the set list file for \"" + s.name + "\"");
    return false;
}

//==============================================================================
juce::String SongController::createSong (const juce::String& nameIn)
{
    const auto name = nameIn.trim();
    if (name.isEmpty())
        return {};

    songs::Song s;
    s.id = songs::newId();
    s.name = name;
    s.order = 0;
    for (const auto& o : songList)
        s.order = std::max (s.order, o.order + 1);
    if (! saveSong (s))
        return {};
    songList.push_back (s);
    changed();
    return s.id;
}

bool SongController::renameSong (const juce::String& id, const juce::String& name)
{
    auto* s = mutableSong (id);
    if (s == nullptr || name.trim().isEmpty())
        return false;
    s->name = name.trim();
    const bool ok = saveSong (*s);
    changed();
    return ok;
}

bool SongController::deleteSong (const juce::String& id)
{
    if (findSong (id) == nullptr)
        return false;
    if (! library.removeSong (id))
    {
        host.notice ("Could not delete the song file");
        return false;
    }
    songList.erase (std::remove_if (songList.begin(), songList.end(), [&id] (const songs::Song& s) { return s.id == id; }),
                    songList.end());
    for (auto& l : setLists)
        if (l.contains (id))
        {
            l.remove (id);
            saveSetList (l);
        }
    if (activeSongId == id)
        activeSongId = {};
    if (armedId == id)
        armedId = {};
    changed();
    return true;
}

bool SongController::moveSong (const juce::String& id, int direction)
{
    int idx = -1;
    for (size_t i = 0; i < songList.size(); ++i)
        if (songList[i].id == id)
            idx = (int) i;
    const int to = idx + (direction > 0 ? 1 : -1);
    if (idx < 0 || to < 0 || to >= (int) songList.size())
        return false;

    std::swap (songList[(size_t) idx], songList[(size_t) to]);
    for (size_t i = 0; i < songList.size(); ++i)
        if (songList[i].order != (int) i)
        {
            songList[i].order = (int) i;
            saveSong (songList[i]);
        }
    changed();
    return true;
}

bool SongController::setSongToneIds (const juce::String& id, const std::vector<juce::String>& ids)
{
    auto* s = mutableSong (id);
    if (s == nullptr)
        return false;
    s->toneIds = ids;
    const bool ok = saveSong (*s);
    if (id == activeSongId)
        host.applyToneList (s->toneIds, false);   // keep the sound; just make the pedal navigate the new list
    changed();
    return ok;
}

bool SongController::captureLayout (const juce::String& id, const juce::var& sections, const juce::var& pedal)
{
    auto* s = mutableSong (id);
    if (s == nullptr)
        return false;
    s->sections = sections.isObject() ? sections : juce::var();
    s->pedal = pedal.isObject() ? pedal : juce::var();
    const bool ok = saveSong (*s);
    changed();
    return ok;
}

bool SongController::setSongPedal (const juce::String& id, const juce::var& pedalOrVoid)
{
    auto* s = mutableSong (id);
    if (s == nullptr)
        return false;
    s->pedal = pedalOrVoid.isObject() ? pedalOrVoid : juce::var();
    const bool ok = saveSong (*s);
    changed();
    return ok;
}

bool SongController::setSongTempo (const juce::String& id, const juce::var& tempoOrVoid)
{
    auto* s = mutableSong (id);
    if (s == nullptr)
        return false;
    s->tempo = tempoOrVoid.isObject() ? tempoOrVoid : juce::var();
    const bool ok = saveSong (*s);
    changed();
    return ok;
}

bool SongController::setSongDrums (const juce::String& id, const juce::var& drumsOrVoid)
{
    auto* s = mutableSong (id);
    if (s == nullptr)
        return false;
    s->drums = drumsOrVoid.isObject() ? drumsOrVoid : juce::var();
    const bool ok = saveSong (*s);
    changed();
    return ok;
}

//==============================================================================
juce::String SongController::createSetList (const juce::String& nameIn)
{
    const auto name = nameIn.trim();
    if (name.isEmpty())
        return {};
    songs::SetList l;
    l.id = songs::newId();
    l.name = name;
    if (! saveSetList (l))
        return {};
    setLists.push_back (l);
    changed();
    return l.id;
}

bool SongController::renameSetList (const juce::String& id, const juce::String& name)
{
    auto* l = mutableSetList (id);
    if (l == nullptr || name.trim().isEmpty())
        return false;
    l->name = name.trim();
    const bool ok = saveSetList (*l);
    changed();
    return ok;
}

bool SongController::deleteSetList (const juce::String& id)
{
    if (findSetList (id) == nullptr)
        return false;
    if (! library.removeSetList (id))
    {
        host.notice ("Could not delete the set list file");
        return false;
    }
    setLists.erase (std::remove_if (setLists.begin(), setLists.end(), [&id] (const songs::SetList& l) { return l.id == id; }),
                    setLists.end());
    if (activeSetListId == id)
    {
        activeSetListId = {};
        armedId = {};
    }
    changed();
    return true;
}

bool SongController::addToSetList (const juce::String& setListId, const juce::String& songId)
{
    auto* l = mutableSetList (setListId);
    if (l == nullptr || findSong (songId) == nullptr || ! l->add (songId))
        return false;
    const bool ok = saveSetList (*l);
    armedId = {};
    changed();
    return ok;
}

bool SongController::removeFromSetList (const juce::String& setListId, const juce::String& songId)
{
    auto* l = mutableSetList (setListId);
    if (l == nullptr || ! l->contains (songId))
        return false;
    l->remove (songId);
    const bool ok = saveSetList (*l);
    armedId = {};
    changed();
    return ok;
}

bool SongController::moveInSetList (const juce::String& setListId, int from, int to)
{
    auto* l = mutableSetList (setListId);
    if (l == nullptr || ! l->move (from, to))
        return false;
    const bool ok = saveSetList (*l);
    armedId = {};
    changed();
    return ok;
}

//==============================================================================
void SongController::applySong (const songs::Song& songIn, bool passive)
{
    const auto song = songIn;   // copy: host callbacks may reach back into the controller
    armedId = {};
    activeSongId = song.id;
    host.applySections (song.sections);
    host.applyPedal (song.pedal);
    host.applyTempo (song.tempo);
    host.applyDrums (song.drums);
    host.applyToneList (song.toneIds, ! passive);
    changed();
}

SongController::SelectResult SongController::selectSong (const juce::String& id)
{
    const auto* song = findSong (id);
    if (song == nullptr)
        return SelectResult::NotFound;

    if (! host.hasLoops())
    {
        applySong (*song, false);
        return SelectResult::Applied;
    }

    if (id == activeSongId)
        return SelectResult::NoChange;   // already on this song; never ask to wipe loops for a no-op

    std::weak_ptr<bool> weak = alive;
    const auto activeAtOpen = activeSongId;
    const auto epochAtOpen = host.loopEpoch();
    host.confirmClearLoops (song->name, [this, weak, id, activeAtOpen, epochAtOpen] (bool ok)
    {
        auto strong = weak.lock();
        if (strong == nullptr || ! *strong || ! ok)
            return;
        // Stale dialog: the song was switched (e.g. by the pedal) or the loops were cleared/re-recorded
        // while it was open. Applying now would wipe loops the player never agreed to lose.
        if (activeSongId != activeAtOpen || host.loopEpoch() != epochAtOpen)
            return;
        if (const auto* s = findSong (id))
        {
            host.clearLoops();
            applySong (*s, false);
        }
    });
    return SelectResult::AwaitingConfirm;
}

SongController::StepResult SongController::stepSong (int direction)
{
    const auto* list = getActiveSetList();
    if (list == nullptr)
    {
        host.notice ("No active set list - pick one on the Songs page");
        return StepResult::NoSetList;
    }

    const auto targetId = navigable (*list).neighbour (activeSongId, direction);
    const auto* target = findSong (targetId);
    if (target == nullptr)
    {
        host.notice (direction > 0 ? "Last song in the set list" : "First song in the set list");
        return StepResult::NoTarget;
    }

    if (! host.hasLoops())
    {
        applySong (*target, false);
        return StepResult::Applied;
    }

    const double now = clockMs();
    if (armedId == targetId && armedDir == direction && now - armedAtMs <= confirmWindowMs
        && armedEpoch == host.loopEpoch())
    {
        host.clearLoops();
        applySong (*target, false);
        return StepResult::Applied;
    }

    armedId = targetId;
    armedDir = direction;
    armedAtMs = now;
    armedEpoch = host.loopEpoch();
    host.notice ((direction > 0 ? "Next: " : "Previous: ") + target->name
                 + " - press again to confirm (clears loops)");
    return StepResult::Armed;
}

void SongController::restore (const juce::String& setListId, const juce::String& songId)
{
    if (findSetList (setListId) != nullptr)
        activeSetListId = setListId;
    if (const auto* s = findSong (songId))
        applySong (*s, true);
    else
        changed();
}

bool SongController::setActiveSetList (const juce::String& id)
{
    if (id.isNotEmpty() && findSetList (id) == nullptr)
        return false;
    activeSetListId = id;
    armedId = {};
    changed();
    return true;
}

juce::String SongController::positionText() const
{
    const auto* raw = getActiveSetList();
    if (raw == nullptr || activeSongId.isEmpty())
        return {};
    const auto l = navigable (*raw);
    const int i = l.indexOf (activeSongId);
    return i < 0 ? juce::String() : juce::String (i + 1) + "/" + juce::String ((int) l.songIds.size());
}

juce::String SongController::getArmedSongName() const
{
    if (armedId.isEmpty() || clockMs() - armedAtMs > confirmWindowMs)
        return {};
    const auto* s = findSong (armedId);
    return s != nullptr ? s->name : juce::String();
}

songs::SetList SongController::navigable (const songs::SetList& l) const
{
    songs::SetList out = l;
    out.songIds.clear();
    for (const auto& id : l.songIds)
        if (findSong (id) != nullptr)
            out.songIds.push_back (id);
    return out;
}
