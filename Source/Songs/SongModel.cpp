#include "SongModel.h"

#include <algorithm>

namespace songs
{
namespace
{
    const char* kSongKind    = "stackr-song";
    const char* kSetListKind = "stackr-setlist";

    juce::Array<juce::var> idsToVar (const std::vector<juce::String>& ids)
    {
        juce::Array<juce::var> a;
        for (const auto& id : ids)
            a.add (id);
        return a;
    }

    /** Reads an array of non-empty strings; anything else in the array is skipped. Duplicates dropped. */
    std::vector<juce::String> varToIds (const juce::var& v)
    {
        std::vector<juce::String> out;
        if (const auto* a = v.getArray())
            for (const auto& e : *a)
                if (e.isString() && e.toString().isNotEmpty()
                    && std::find (out.begin(), out.end(), e.toString()) == out.end())
                    out.push_back (e.toString());
        return out;
    }

    /** Parses text into the root object; checks kind + version. */
    juce::DynamicObject* parseRoot (const juce::String& text, const char* kind, juce::var& holder)
    {
        holder = juce::JSON::parse (text);
        auto* o = holder.getDynamicObject();
        if (o == nullptr || o->getProperty ("kind").toString() != kind)
            return nullptr;
        const auto version = o->getProperty ("version");
        if (! (version.isInt() || version.isInt64() || version.isDouble()) || (int) version < 1 || (int) version > formatVersion)
            return nullptr;
        return o;
    }

    juce::var optObject (const juce::var& v) { return v.isObject() ? v : juce::var(); }
}

juce::String newId() { return juce::Uuid().toDashedString(); }

//==============================================================================
int SetList::indexOf (const juce::String& songId) const
{
    for (size_t i = 0; i < songIds.size(); ++i)
        if (songIds[i] == songId)
            return (int) i;
    return -1;
}

bool SetList::add (const juce::String& songId)
{
    if (songId.isEmpty() || contains (songId))
        return false;
    songIds.push_back (songId);
    return true;
}

void SetList::remove (const juce::String& songId)
{
    songIds.erase (std::remove (songIds.begin(), songIds.end(), songId), songIds.end());
}

bool SetList::move (int from, int to)
{
    const int n = (int) songIds.size();
    if (from < 0 || from >= n)
        return false;
    to = juce::jlimit (0, n - 1, to);
    if (from == to)
        return false;
    auto moved = songIds[(size_t) from];
    songIds.erase (songIds.begin() + from);
    songIds.insert (songIds.begin() + to, std::move (moved));
    return true;
}

void SetList::prune (const std::vector<juce::String>& known)
{
    songIds.erase (std::remove_if (songIds.begin(), songIds.end(), [&known] (const juce::String& sid)
                                   { return std::find (known.begin(), known.end(), sid) == known.end(); }),
                   songIds.end());
}

juce::String SetList::neighbour (const juce::String& currentSongId, int dir) const
{
    if (songIds.empty() || dir == 0)
        return {};
    const int cur = indexOf (currentSongId);
    if (cur < 0)
        return dir > 0 ? songIds.front() : juce::String();
    const int target = cur + (dir > 0 ? 1 : -1);
    return target >= 0 && target < (int) songIds.size() ? songIds[(size_t) target] : juce::String();
}

//==============================================================================
juce::String toJson (const Song& s)
{
    auto* o = new juce::DynamicObject();
    juce::var root (o);
    o->setProperty ("kind", kSongKind);
    o->setProperty ("version", formatVersion);
    o->setProperty ("id", s.id);
    o->setProperty ("name", s.name);
    o->setProperty ("order", s.order);
    o->setProperty ("created", juce::String (s.createdMs));
    o->setProperty ("toneIds", idsToVar (s.toneIds));
    o->setProperty ("groups", optObject (s.groups));
    o->setProperty ("pedalLayout", optObject (s.pedal));
    o->setProperty ("tempo", optObject (s.tempo));
    o->setProperty ("drums", optObject (s.drums));
    o->setProperty ("sessionPath", s.sessionPath.isEmpty() ? juce::var() : juce::var (s.sessionPath));
    return juce::JSON::toString (root, false);
}

bool fromJson (const juce::String& text, Song& out)
{
    juce::var holder;
    auto* o = parseRoot (text, kSongKind, holder);
    if (o == nullptr)
        return false;

    Song s;
    s.id = o->getProperty ("id").toString();
    s.name = o->getProperty ("name").toString().trim();
    if (s.id.isEmpty() || s.name.isEmpty())
        return false;

    s.order = (int) o->getProperty ("order");
    s.createdMs = o->getProperty ("created").toString().getLargeIntValue();
    s.toneIds = varToIds (o->getProperty ("toneIds"));
    s.groups = optObject (o->getProperty ("groups"));
    if (! s.groups.isObject())                          // songs saved before M12 (sections): GroupsConfig::fromJson migrates it
        s.groups = optObject (o->getProperty ("sections"));
    s.pedal = optObject (o->getProperty ("pedalLayout"));
    s.tempo = optObject (o->getProperty ("tempo"));
    s.drums = optObject (o->getProperty ("drums"));
    const auto path = o->getProperty ("sessionPath");
    s.sessionPath = path.isString() ? path.toString() : juce::String();
    out = std::move (s);
    return true;
}

juce::String toJson (const SetList& s)
{
    auto* o = new juce::DynamicObject();
    juce::var root (o);
    o->setProperty ("kind", kSetListKind);
    o->setProperty ("version", formatVersion);
    o->setProperty ("id", s.id);
    o->setProperty ("name", s.name);
    o->setProperty ("created", juce::String (s.createdMs));
    o->setProperty ("songIds", idsToVar (s.songIds));
    return juce::JSON::toString (root, false);
}

bool fromJson (const juce::String& text, SetList& out)
{
    juce::var holder;
    auto* o = parseRoot (text, kSetListKind, holder);
    if (o == nullptr)
        return false;

    SetList s;
    s.id = o->getProperty ("id").toString();
    s.name = o->getProperty ("name").toString().trim();
    if (s.id.isEmpty() || s.name.isEmpty())
        return false;
    s.createdMs = o->getProperty ("created").toString().getLargeIntValue();
    s.songIds = varToIds (o->getProperty ("songIds"));
    out = std::move (s);
    return true;
}
}
