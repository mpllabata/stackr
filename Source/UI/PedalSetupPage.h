#pragma once

#include "PedalSetupPanel.h"

//==============================================================================
/** PedalSetupPage -- hosts the PedalSetupPanel inside the main window. Shows which layout is being edited
    (the default layout, or the active song's override) and can drop the override. setLayout() rebuilds the
    panel (used when a song switch changes the live layout); the panel's own edits go through
    onLayoutChanged without a rebuild. */
class PedalSetupPage final : public juce::Component
{
public:
    PedalSetupPage (MidiPedalController& controller,
                    std::function<void (const PedalLayout&)> onLayoutChanged,
                    std::function<void()> onUseDefault);
    ~PedalSetupPage() override;

    /** Rebuilds the panel for `layout` (a song switch changed the live layout). */
    void setLayout (const PedalLayout& layout, const juce::String& editingLabel = {}, bool songOverride = false);
    /** Header only, no rebuild: e.g. "Editing the layout of song X" + the remove-override button. */
    void setEditingInfo (const juce::String& label, bool songOverride);

    void resized() override;
    void visibilityChanged() override;

private:
    void rebuildPanel (const PedalLayout& layout);

    MidiPedalController& controller;
    std::function<void (const PedalLayout&)> onLayoutChanged;
    juce::Label editingLabel;
    juce::TextButton useDefaultButton { "Remove song override (use default layout)" };
    juce::Viewport viewport;
    std::unique_ptr<PedalSetupPanel> panel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PedalSetupPage)
};
