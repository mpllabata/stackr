#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>

#include "../Midi/MidiPedalController.h"
#include "../Midi/PedalLayout.h"
#include "../Midi/PedalLearner.h"

//==============================================================================
/**
    PedalSetupPanel -- edits the PedalLayout: number of buttons (1-8), and per
    button a Learn control (drives PedalLearner while the controller is in learn
    mode, so learning never fires looper actions) plus an action dropdown per
    gesture (Hold only enabled for momentary buttons).

    Message thread only. Every edit calls onLayoutChanged with the new layout;
    the owner persists it and hands it to MidiPedalController::setLayout.
    See docs/superpowers/specs/2026-10-24-pedal-setup-design.md.
*/
class PedalSetupPanel final : public juce::Component,
                              private juce::Timer
{
public:
    PedalSetupPanel (MidiPedalController& controller,
                     PedalLayout initialLayout,
                     std::function<void (const PedalLayout&)> onLayoutChanged);
    ~PedalSetupPanel() override;

    /** Abort any learn in progress (call when the window is hidden). */
    void cancelLearning();

    void paint (juce::Graphics& g) override;
    void resized() override;

    static constexpr int preferredWidth  = 960;
    static constexpr int rowHeight       = 40;
    static constexpr int headerHeight    = 84;
    static constexpr int statusHeight    = 36;
    static int preferredHeight() { return headerHeight + PedalLayout::MAX_BUTTONS * rowHeight + statusHeight; }

private:
    struct Row
    {
        juce::Label number, binding;
        juce::TextButton learn { "Learn" };
        juce::ComboBox tap, hold, doubleTap;
    };

    void populateActionBox (juce::ComboBox& box);
    void refreshRows();
    void commit();
    void startLearn (int row);
    void learnTick();
    void applyLearnResult();
    void setStatus (const juce::String& text, bool isError = false);
    void timerCallback() override;
    static int64_t nowMs();

    MidiPedalController& controller;
    PedalLayout layout;
    std::function<void (const PedalLayout&)> onLayoutChanged;
    std::vector<PedalActionRef> catalog;

    juce::Label titleLabel, countLabel, statusLabel;
    juce::ComboBox countBox;
    juce::TextButton resetButton { "Reset to default layout" };
    juce::Label colBinding, colTap, colHold, colDouble;
    std::array<Row, PedalLayout::MAX_BUTTONS> rows;

    PedalLearner learner;
    int learningRow = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PedalSetupPanel)
};

//==============================================================================
/** Plain document window hosting the panel. Close hides (the owner keeps it). */
class PedalSetupWindow final : public juce::DocumentWindow
{
public:
    PedalSetupWindow (MidiPedalController& controller,
                      PedalLayout initialLayout,
                      std::function<void (const PedalLayout&)> onLayoutChanged);

    void closeButtonPressed() override;

private:
    PedalSetupPanel panel;
};
