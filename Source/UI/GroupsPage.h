#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>
#include "Theme.h"
#include "deck/PillRow.h"
#include "../Audio/Groups.h"

//==============================================================================
/**
    GroupsPage (M12 logic, design-A look = mockups/Groups.dc.html) - the full editor for track groups:
    "put each track in a group", the group cards, the selected group's name / mode / change timing / transitions /
    repeats, the sequence (advance, end of list), the fade time, three presets and a plain-English summary.

    Three columns: tracks + group cards | selected group settings | sequence. It owns a copy of the config; every
    edit calls onChanged(config) (MainComponent applies + persists it and pushes the normalised result back
    through setConfig()). Message thread only.
*/
class GroupsPage final : public juce::Component
{
public:
    GroupsPage();
    ~GroupsPage() override;

    void setConfig (const groups::GroupsConfig& c);
    const groups::GroupsConfig& getConfig() const noexcept { return config; }
    void selectGroup (int group);
    int  getSelectedGroup() const noexcept { return selected; }
    /** Subtitle: "Saved with the song <name>". */
    void setSongName (const juce::String& name);
    /** Track names shown in the left card (the Play screen's lane names). */
    void setTrackNames (const std::array<juce::String, groups::MAX_TRACKS>& names);

    std::function<void (const groups::GroupsConfig&)> onChanged;

    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    class GroupCard;
    class ModeBox;

    void edit (const std::function<void (groups::GroupsConfig&)>& fn);
    void refresh();                       ///< pushes config -> widgets (no callbacks)

    groups::GroupsConfig config;
    int selected = 0;
    bool updating = false;
    juce::String songName;
    std::array<juce::String, groups::MAX_TRACKS> trackNames;

    miggy::deck::PillRow presets;
    std::array<std::unique_ptr<miggy::deck::PillRow>, groups::MAX_TRACKS> trackLetters;
    std::array<std::unique_ptr<GroupCard>, groups::MAX_GROUPS> cards;
    std::array<std::unique_ptr<ModeBox>, 3> modeBoxes;
    juce::TextEditor nameEditor;
    miggy::deck::PillRow timing, outgoing, recordSwitch, incoming, repeats, after, advance, endOfList, fade;

    // layout (page coordinates), filled by resized()
    juce::Rectangle<int> headerArea, leftCard, tracksArea, middleCard, rightCard;
    juce::Rectangle<int> letterBox, sentenceBox;
    std::array<juce::Rectangle<int>, 9> labelAt;
    juce::Rectangle<int> fadeLabel, incomingLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupsPage)
};
