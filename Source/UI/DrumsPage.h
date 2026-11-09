#pragma once

#include "DrumWidgets.h"
#include "../Drums/DrumController.h"
#include "../Audio/TempoGrid.h"

#include <memory>
#include <vector>

//==============================================================================
/**
    DrumsPage (M14) -- the groove browser, "Tape Deck" style (see docs/superpowers/specs/2026-10-24-drums-design.md).

      header   : title, search, kit pills
      left     : genre list (+ Favourites)
      centre   : groove cards (KICK / SNR / HAT step rows that animate while previewing); click = preview,
                 drag onto IN THIS SONG, right-click = menu
      right    : IN THIS SONG drop zone, START DRUMS / PLAY A FILL options, level, transport

    All widgets are message-thread. The step animation is driven by a VBlankAttachment (display-synced), reads the
    preview position the audio thread publishes in DrumControl and extrapolates between audio blocks so it is smooth
    even with large buffers.
*/
class DrumsPage final : public juce::Component,
                        public juce::DragAndDropContainer
{
public:
    explicit DrumsPage (drums::DrumController& controller);
    ~DrumsPage() override;

    /** Re-read controller state (settings, kits, favourites, preview). Cheap; called on every onChanged. */
    void refresh();

    void resized() override;
    void paint (juce::Graphics& g) override;
    void visibilityChanged() override;

private:
    class GenreList;
    class EditorWindow;
    class MapPanel;
    class GrooveGrid;
    class DropZone;
    struct Card;

    void rebuildCards();
    void frame();
    void updateButtons();
    void useGroove (const juce::String& id, bool countInOnly);
    void refreshSource();
    void openPluginEditor();
    void closePluginEditor();
    void showMapPanel();

    drums::DrumController& ctl;

    juce::Label title, subtitle, kitLabel, startLabel, fillLabel, levelLabel, hint, startNote, kitStatus;
    juce::TextEditor search;
    std::vector<std::unique_ptr<miggy::PillButton>> kitButtons;
    std::unique_ptr<GenreList> genres;
    std::unique_ptr<GrooveGrid> grid;
    juce::Viewport viewport;
    std::unique_ptr<DropZone> dropZone;
    miggy::PillButton startButtons[3] { miggy::PillButton ("After count-in"), miggy::PillButton ("With first loop"),
                                        miggy::PillButton ("On pedal") };
    miggy::PillButton fillButtons[3] { miggy::PillButton ("Only on pedal"), miggy::PillButton ("Every 4 bars"),
                                       miggy::PillButton ("Every 8 bars") };
    miggy::PillButton transportButton { "START DRUMS" }, fillNowButton { "FILL NOW" }, clearButton { "NO DRUMS" };
    juce::Slider levelSlider;
    juce::Slider roomKnob, punchKnob, toneKnob;     ///< drum bus macros
    juce::Slider humaniseSlider;
    juce::Label creditLabel;                  ///< the active kit's attribution line
    juce::TextButton creditsButton { "Credits" };
    miggy::PillButton busButton { "Bus on" };
    juce::Label mixLabel, roomLabel, punchLabel, toneLabel, humaniseLabel;

    // drum source (M17): built-in kit or a hosted drum plugin
    miggy::PillButton builtInButton { "Built-in kit" }, pluginButton { "Drum plugin" };
    miggy::PillButton openEditorButton { "Open plugin" }, mapButton { "Note map" }, testButton { "Test hits" }, scanButton { "Scan" };
    juce::ComboBox pluginBox;
    juce::Label sourceStatus;
    std::vector<juce::PluginDescription> instruments;
    std::unique_ptr<EditorWindow> editorWindow;

    std::unique_ptr<miggy::PillButton> feelButtons[5];   ///< All / Straight / Shuffle / Swing / Half-time
    unsigned feelFilter = 0;                              ///< Feel bit mask, 0 = all
    juce::String selectedGenre;     ///< genre key, "" = first, "*fav" = favourites
    juce::VBlankAttachment vblank;
    bool buildingUi = false;
    juce::Rectangle<int> rightPanel, genreColumn;
    int headerBottom = 0;
    int headerRight = 0;
    int64_t lastPos = -1;
    double lastPosMs = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumsPage)
};
