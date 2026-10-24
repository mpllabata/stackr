#pragma once

#include "ListEditor.h"
#include "ToneStrip.h"
#include "../Songs/SongController.h"

#include <algorithm>

//==============================================================================
/**
    SongsPage -- three columns:
      SONGS (create / rename / delete / reorder / select)
      SONG DETAIL (tone list from the library, capture sections + pedal layout, use the active tone list)
      SET LISTS (pick / create / rename / delete, songs in the set list, make active)
    Pure view over SongController + ToneStrip; refresh() is called whenever either changes.
*/
class SongsPage final : public juce::Component
{
public:
    SongsPage (SongController& controller, ToneStrip& toneStrip);

    /** Called with the song id when the user presses "Capture sections + pedal layout". */
    std::function<void (const juce::String&)> onCaptureLayout;

    void refresh();
    void resized() override;
    void paint (juce::Graphics& g) override;
    void visibilityChanged() override { if (isVisible()) refresh(); }

private:
    juce::String selectedSongId() const;
    juce::String selectedSetListId() const;
    juce::String toneName (const juce::String& id) const;
    void layoutButtons (juce::Rectangle<int> area, std::initializer_list<juce::Component*> buttons, int buttonW);
    void showAddToneMenu();
    void showAddSongMenu();
    void moveTone (int dir);

    SongController& ctl;
    ToneStrip& toneStrip;

    // Column 1
    ListEditor songList { "SONGS" };
    juce::TextButton newSong { "New" }, renameSong { "Rename" }, deleteSong { "Delete" },
                     songUp { "Up" }, songDown { "Down" }, selectSong { "Select song" };
    // Column 2
    juce::Label detailTitle, detailInfo;
    ListEditor toneList { "TONES (pedal steps through these in order)" };
    juce::TextButton addTone { "Add tone" }, removeTone { "Remove" }, toneUp { "Up" }, toneDown { "Down" },
                     useActiveTones { "Use active tone list" }, captureLayout { "Capture sections + pedal" },
                     clearPedal { "Clear pedal override" };
    // Column 3
    juce::Label setListTitle { {}, "SET LISTS" };
    juce::ComboBox setListBox;
    juce::TextButton newSet { "New" }, renameSet { "Rename" }, deleteSet { "Delete" }, activateSet { "Make active" };
    ListEditor setSongs { "SONGS IN SET LIST" };
    juce::TextButton addSetSong { "Add song" }, removeSetSong { "Remove" }, setUp { "Up" }, setDown { "Down" };

    std::vector<juce::String> songRowIds, setListIds;
    juce::String currentSetListId, currentSongId;
    std::vector<int> dividers;
    bool refreshing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SongsPage)
};
