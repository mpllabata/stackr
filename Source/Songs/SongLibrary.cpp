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
    return songsDir.getChildFile (juce::File::createLegalFileName (id) + songExtension);
}

juce::File SongLibrary::setListFile (const juce::String& id) const
{
    return setListsDir.getChildFile (juce::File::createLegalFileName (id) + setListExtension);
}

namespace
{
    template <class T, class Fn>
    std::vector<T> loadFolder (const juce::File& dir, const juce::String& ext, juce::StringArray* problems, Fn&& parse)
    {
        std::vector<T> out;
        auto files = dir.findChildFiles (juce::File::findFiles, false, "*" + ext);
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
                   { return a.getFileName() < b.getFileName(); });

        for (const auto& f : files)
        {
            T item;
            if (! parse (f.loadFileAsString(), item))
            {
                if (problems != nullptr)
                    problems->add (f.getFileName());
                continue;
            }
            if (std::any_of (out.begin(), out.end(), [&item] (const T& o) { return o.id == item.id; }))
            {
                if (problems != nullptr)
                    problems->add (f.getFileName() + " (duplicate id)");
                continue;
            }
            out.push_back (std::move (item));
        }
        return out;
    }
}

std::vector<songs::Song> SongLibrary::loadSongs (juce::StringArray* problems)
{
    auto out = loadFolder<songs::Song> (songsDir, songExtension, problems,
                                        [] (const juce::String& t, songs::Song& s) { return songs::fromJson (t, s); });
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
    auto out = loadFolder<songs::SetList> (setListsDir, setListExtension, problems,
                                           [] (const juce::String& t, songs::SetList& s) { return songs::fromJson (t, s); });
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
    return songsDir.createDirectory().wasOk() && songFile (song.id).replaceWithText (songs::toJson (song));
}

bool SongLibrary::save (songs::SetList& setList)
{
    if (setList.id.isEmpty()) setList.id = songs::newId();
    if (setList.createdMs == 0) setList.createdMs = juce::Time::currentTimeMillis();
    return setListsDir.createDirectory().wasOk() && setListFile (setList.id).replaceWithText (songs::toJson (setList));
}

bool SongLibrary::removeSong (const juce::String& id)    { return songFile (id).deleteFile(); }
bool SongLibrary::removeSetList (const juce::String& id) { return setListFile (id).deleteFile(); }
