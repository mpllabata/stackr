#pragma once

#include "ListEditor.h"
#include "ToneStrip.h"

//==============================================================================
/** TonesPage -- the tone library: rename / delete, add or remove from the active tone list, switch to a
    tone. Saving a new tone stays on the Play screen's ToneStrip (it needs the live sound). */
class TonesPage final : public juce::Component
{
public:
    explicit TonesPage (ToneStrip& strip);

    void refresh();
    void resized() override;
    void visibilityChanged() override { if (isVisible()) refresh(); }

private:
    juce::String selectedId() const;

    ToneStrip& toneStrip;
    ListEditor list { "TONE LIBRARY" };
    juce::Label hint;
    juce::TextButton renameButton { "Rename" }, deleteButton { "Delete" },
                     listButton { "Add to active list" }, switchButton { "Switch to" };
    std::vector<juce::String> rowIds;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TonesPage)
};
