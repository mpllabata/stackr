#include "SongLibrary.h"

#include <algorithm>

juce::File SongLibrary::defaultSongsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Stackr").getChildFile ("Songs");
}

juce::File SongLibrary::defaultSetListsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Stackr").getChildFile ("SetLists");
}

juce::File SongLibrary::songFile (const juce::String& id) const
{
    const auto it = songSources.find (id);
    if (it != songSources.end())
        return it->second;
    return songsDir.getChildFile (juce::File::createLegalFileName (id) + songExtension);
}

juce::File SongLibrary::setListFile (const juce::String& id) const
{
    const auto it = setListSources.find (id);
    if (it != setListSources.end())
        return it->second;
    return setListsDir.getChildFile (juce::File::createLegalFileName (id) + setListExtension);
}

namespace
{
    /** Parses every file; id-named files first so they win a duplicate-id tie; a duplicate gets a fresh id
        and its own file (old file removed after the new one is written). Fills `sources`. */
    template <class T, class Parse, class ToJson>
    std::vector<T> loadFolder (const juce::File& dir, const juce::String& ext, juce::StringArray* problems,
                               std::map<juce::String, juce::File>& sources, Parse&& parse, ToJson&& toJson)
    {
        sources.clear();
        auto files = dir.findChildFiles (juce::File::findFiles, false, "*" + ext);
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
                   { return a.getFileName() < b.getFileName(); });

        struct Entry { T item; juce::File file; bool idNamed; };
        std::vector<Entry> entries;
        for (const auto& f : files)
        {
            T item;
            if (! parse (f.loadFileAsString(), item))
            {
                if (problems != nullptr)
                    problems->add (f.getFileName());
                continue;
            }
            const bool idNamed = f.getFileNameWithoutExtension() == juce::File::createLegalFileName (item.id);
            entries.push_back ({ std::move (item), f, idNamed });
        }
        std::stable_sort (entries.begin(), entries.end(), [] (const Entry& a, const Entry& b)
                          { return a.idNamed > b.idNamed; });

        std::vector<T> out;
        for (auto& e : entries)
        {
            if (sources.count (e.item.id) != 0)
            {
                // Duplicate id (a copied file): give this one its own identity and file.
                auto fresh = e.item;
                fresh.id = songs::newId();
                const auto target = dir.getChildFile (juce::File::createLegalFileName (fresh.id) + ext);
                if (! target.replaceWithText (toJson (fresh)))
                {
                    if (problems != nullptr)
                        problems->add (e.file.getFileName() + " (duplicate id)");
                    continue;
                }
                e.file.deleteFile();
                e.item = std::move (fresh);
                e.file = target;
            }
            sources[e.item.id] = e.file;
            out.push_back (std::move (e.item));
        }
        return out;
    }
}

std::vector<songs::Song> SongLibrary::loadSongs (juce::StringArray* problems)
{
    auto out = loadFolder<songs::Song> (songsDir, songExtension, problems, songSources,
                                        [] (const juce::String& t, songs::Song& s) { return songs::fromJson (t, s); },
                                        [] (const songs::Song& s) { return songs::toJson (s); });
    std::stable_sort (out.begin(), out.end(), [] (const songs::Song& a, const songs::Song& b)
    {
        if (a.order != b.order) return a.order < b.order;
        if (a.createdMs != b.createdMs) return a.createdMs < b.createdMs;
        return a.name < b.name;
    });
    return out;
}

std::vector<songs::SetList> SongLibrary::loadSetLists (juce::StringArray* problems)
{
    auto out = loadFolder<songs::SetList> (setListsDir, setListExtension, problems, setListSources,
                                           [] (const juce::String& t, songs::SetList& s) { return songs::fromJson (t, s); },
                                           [] (const songs::SetList& s) { return songs::toJson (s); });
    std::stable_sort (out.begin(), out.end(), [] (const songs::SetList& a, const songs::SetList& b)
    {
        return a.createdMs != b.createdMs ? a.createdMs < b.createdMs : a.name < b.name;
    });
    return out;
}

bool SongLibrary::save (songs::Song& song)
{
    if (song.id.isEmpty()) song.id = songs::newId();
    if (song.createdMs == 0) song.createdMs = juce::Time::currentTimeMillis();
    const auto f = songFile (song.id);
    if (! f.getParentDirectory().createDirectory().wasOk() || ! f.replaceWithText (songs::toJson (song)))
        return false;
    songSources[song.id] = f;
    return true;
}

bool SongLibrary::save (songs::SetList& setList)
{
    if (setList.id.isEmpty()) setList.id = songs::newId();
    if (setList.createdMs == 0) setList.createdMs = juce::Time::currentTimeMillis();
    const auto f = setListFile (setList.id);
    if (! f.getParentDirectory().createDirectory().wasOk() || ! f.replaceWithText (songs::toJson (setList)))
        return false;
    setListSources[setList.id] = f;
    return true;
}

bool SongLibrary::removeSong (const juce::String& id)
{
    const auto f = songFile (id);
    if (f.existsAsFile() && ! f.deleteFile())
        return false;
    songSources.erase (id);
    return true;
}

bool SongLibrary::removeSetList (const juce::String& id)
{
    const auto f = setListFile (id);
    if (f.existsAsFile() && ! f.deleteFile())
        return false;
    setListSources.erase (id);
    return true;
}
