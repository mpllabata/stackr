#pragma once

#include "SongModel.h"

//==============================================================================
/**
    SongLibrary -- one JSON file per song / set list.
      ~/Library/Application Support/Stackr/Songs/<id>.stackrsong
      ~/Library/Application Support/Stackr/SetLists/<id>.stackrsetlist
    Writes are atomic (temp + rename via replaceWithText). Unreadable / invalid files are skipped and
    their names reported in `problems`, never fatal. Duplicate ids: the first file wins, the rest are
    reported. Message thread only.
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

private:
    juce::File songFile (const juce::String& id) const;
    juce::File setListFile (const juce::String& id) const;

    juce::File songsDir, setListsDir;
};
