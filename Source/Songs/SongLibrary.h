#pragma once

#include "SongModel.h"

#include <map>

//==============================================================================
/**
    SongLibrary -- one JSON file per song / set list.
      ~/Library/Application Support/Stackr/Songs/<id>.stackrsong
      ~/Library/Application Support/Stackr/SetLists/<id>.stackrsetlist
    Writes are atomic (temp + rename via replaceWithText). Unreadable / invalid files are skipped and
    their names reported in `problems`, never fatal.

    The id comes from the file CONTENT, so a renamed/copied file may have any name: load remembers each
    item's source File and save/remove go through it (no orphan duplicates, no undeletable songs). Two
    files with the same id (a copied file): the id-named file keeps the id, the other gets a fresh id and
    its own <newid> file (the old copy is deleted once the new one is written). Message thread only.
*/
class SongLibrary
{
public:
    SongLibrary (juce::File songsFolder, juce::File setListsFolder)
        : songsDir (std::move (songsFolder)), setListsDir (std::move (setListsFolder)) {}

    static juce::File defaultSongsFolder();
    static juce::File defaultSetListsFolder();
    static constexpr const char* songExtension = ".stackrsong";
    static constexpr const char* setListExtension = ".stackrsetlist";

    /** Sorted by (order, created, name). */
    std::vector<songs::Song> loadSongs (juce::StringArray* problems = nullptr);
    /** Sorted by (created, name). */
    std::vector<songs::SetList> loadSetLists (juce::StringArray* problems = nullptr);

    /** Assign id / createdMs when empty. */
    bool save (songs::Song& song);
    bool save (songs::SetList& setList);
    bool removeSong (const juce::String& id);
    bool removeSetList (const juce::String& id);

    /** The file an id is stored in (tests / diagnostics). */
    juce::File fileOfSong (const juce::String& id) const { return songFile (id); }
    juce::File fileOfSetList (const juce::String& id) const { return setListFile (id); }

private:
    juce::File songFile (const juce::String& id) const;
    juce::File setListFile (const juce::String& id) const;

    juce::File songsDir, setListsDir;
    std::map<juce::String, juce::File> songSources, setListSources;
};
