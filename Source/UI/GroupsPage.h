#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include "Theme.h"
#include "../Audio/Groups.h"

//==============================================================================
/**
    GroupsPage (M12) - the full editor for track groups: track -> group assignment, the selected group's
    mode / change timing / transitions / repeats, the sequence (advance, end of list), the fade time,
    three presets and a plain-English summary of what the selected group does.

    It owns a copy of the config; every edit calls onChanged(config) (MainComponent applies + persists it and
    pushes the normalised result back through setConfig()). Message thread only.
*/
class GroupsPage final : public juce::Component
{
public:
    GroupsPage();

    void setConfig (const groups::GroupsConfig& c);
    const groups::GroupsConfig& getConfig() const noexcept { return config; }
    void selectGroup (int group);
    int  getSelectedGroup() const noexcept { return selected; }

    std::function<void (const groups::GroupsConfig&)> onChanged;

    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    void edit (const std::function<void (groups::GroupsConfig&)>& fn);
    void refresh();                       ///< pushes config -> widgets (no callbacks)

    groups::GroupsConfig config;
    int selected = 0;
    bool updating = false;

    juce::Label title, trackHeading, groupHeading, sequenceHeading, summary, presetHeading;
    std::array<juce::TextButton, groups::MAX_GROUPS> groupTabs;
    std::array<juce::Label, groups::MAX_TRACKS> trackLabels;
    std::array<juce::ComboBox, groups::MAX_TRACKS> trackBoxes;
    juce::TextEditor nameEditor;
    juce::Label nameLabel, modeLabel, timingLabel, outgoingLabel, incomingLabel, repeatsLabel, afterLabel,
                advanceLabel, endLabel, fadeLabel;
    juce::ComboBox modeBox, timingBox, outgoingBox, incomingBox, repeatsBox, afterBox, advanceBox, endBox, fadeBox;
    juce::TextButton presetFree { "All free" }, presetVerse { "Verse / chorus" }, presetSong { "Song in steps" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupsPage)
};
