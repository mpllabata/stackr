#pragma once

#include "SongLibrary.h"

#include <functional>
#include <memory>

//==============================================================================
/**
    SongHost -- the narrow interface SongController uses to touch the rest of the app. The app adapts
    ToneStrip / sections / pedal / loops / dialogs; tests fake it. Message thread only.
*/
class SongHost
{
public:
    virtual ~SongHost() = default;
    virtual bool hasLoops() const = 0;
    virtual void clearLoops() = 0;
    /** Changes whenever the loop content was cleared (any path). An arm / dialog is only valid for the
        epoch it was created in: fresh loops recorded afterwards must never be wiped by a stale confirmation. */
    virtual unsigned loopEpoch() const = 0;
    /** Make `ids` the active tone list. applyFirst: also switch the sound to its first tone; otherwise the
        list's current tone is kept when it is still in `ids` and nothing is loaded. */
    virtual void applyToneList (const std::vector<juce::String>& ids, bool applyFirst) = 0;
    virtual void applySections (const juce::var& sections) = 0;   ///< void = default layout
    virtual void applyPedal (const juce::var& pedal) = 0;         ///< void = the default pedal layout
    virtual void applyTempo (const juce::var& tempo) = 0;         ///< void = none (wired by the tempo module)
    virtual void applyDrums (const juce::var& drums) { juce::ignoreUnused (drums); }   ///< void = no drums (M14)
    /** Async "Clear loops and switch song?" -- answer(true) to proceed. May answer synchronously. */
    virtual void confirmClearLoops (const juce::String& songName, std::function<void (bool)> answer) = 0;
    virtual void notice (const juce::String& text) = 0;
};

//==============================================================================
/**
    SongController -- owns the song / set-list data (via SongLibrary), the active set list + song, and the
    rules for switching songs:
      - selectSong (UI): if loops exist, ask first (host.confirmClearLoops), then clear loops and apply.
      - stepSong (pedal next/prev): loops exist -> the first press only ARMS ("Next: X - press again to
        confirm (clears loops)"); a second press of the same direction on the same target within
        confirmWindowMs clears the loops and switches. A press in the other direction re-arms for that
        target. No loops -> switches immediately (no screen needed). Never wraps at the ends.
      - restore (launch): applies the song's layouts and tone list but loads nothing audible.
    The active set list / song ids are exposed for persistence (onChanged fires on any change).
*/
class SongController
{
public:
    SongController (SongLibrary& lib, SongHost& h);
    ~SongController();

    std::function<double()> clockMs = [] { return juce::Time::getMillisecondCounterHiRes(); };
    double confirmWindowMs = 5000.0;
    std::function<void()> onChanged;

    void reload (juce::StringArray* problems = nullptr);

    const std::vector<songs::Song>& getSongs() const noexcept { return songList; }
    const std::vector<songs::SetList>& getSetLists() const noexcept { return setLists; }
    const songs::Song* findSong (const juce::String& id) const;
    const songs::SetList* findSetList (const juce::String& id) const;

    //==========================================================================
    // Song editing (each saves its file; false = unknown id or write failure, with a host notice)
    juce::String createSong (const juce::String& name);
    bool renameSong (const juce::String& id, const juce::String& name);
    bool deleteSong (const juce::String& id);
    bool moveSong (const juce::String& id, int direction);              ///< -1 up / +1 down
    bool setSongToneIds (const juce::String& id, const std::vector<juce::String>& ids);
    bool captureLayout (const juce::String& id, const juce::var& sections, const juce::var& pedal);
    bool setSongPedal (const juce::String& id, const juce::var& pedalOrVoid);
    bool setSongTempo (const juce::String& id, const juce::var& tempoOrVoid);
    bool setSongDrums (const juce::String& id, const juce::var& drumsOrVoid);   ///< M14

    // Set list editing
    juce::String createSetList (const juce::String& name);
    bool renameSetList (const juce::String& id, const juce::String& name);
    bool deleteSetList (const juce::String& id);
    bool addToSetList (const juce::String& setListId, const juce::String& songId);
    bool removeFromSetList (const juce::String& setListId, const juce::String& songId);
    bool moveInSetList (const juce::String& setListId, int from, int to);

    //==========================================================================
    // Selection / navigation
    enum class SelectResult { Applied, AwaitingConfirm, NoChange, NotFound };
    SelectResult selectSong (const juce::String& id);

    enum class StepResult { Applied, Armed, NoSetList, NoTarget };
    StepResult stepSong (int direction);

    /** Re-applies the saved selection at launch without loading anything audible. Unknown ids are ignored. */
    void restore (const juce::String& setListId, const juce::String& songId);

    bool setActiveSetList (const juce::String& id);   ///< "" clears
    const juce::String& getActiveSongId() const noexcept { return activeSongId; }
    const juce::String& getActiveSetListId() const noexcept { return activeSetListId; }
    const songs::Song* getActiveSong() const { return findSong (activeSongId); }
    const songs::SetList* getActiveSetList() const { return findSetList (activeSetListId); }
    /** "3/8" (1-based position of the active song in the active set list), "" if not applicable. */
    juce::String positionText() const;
    /** Name of the song a pedal press armed (and is waiting to confirm), "" if none/expired. */
    juce::String getArmedSongName() const;

private:
    void applySong (const songs::Song& song, bool passive);
    bool saveSong (songs::Song& s);
    bool saveSetList (songs::SetList& s);
    songs::Song* mutableSong (const juce::String& id);
    songs::SetList* mutableSetList (const juce::String& id);
    void changed() { if (onChanged) onChanged(); }
    /** The set list minus songs that do not exist (kept in the data, skipped for navigation/position). */
    songs::SetList navigable (const songs::SetList& l) const;

    SongLibrary& library;
    SongHost& host;
    std::vector<songs::Song> songList;
    std::vector<songs::SetList> setLists;
    juce::String activeSongId, activeSetListId;
    juce::String armedId;
    int armedDir = 0;
    double armedAtMs = 0.0;
    unsigned armedEpoch = 0;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};
