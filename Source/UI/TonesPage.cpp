#include "TonesPage.h"
#include "Dialogs.h"
#include "Theme.h"

namespace th = miggy::theme;

TonesPage::TonesPage (ToneStrip& strip) : toneStrip (strip)
{
    addAndMakeVisible (list);
    hint.setText ("Dial in a sound in Guitar Rig, then use Save tone on the Play screen to add it here. "
                  "A tone is marked when it is in the active tone list (the one the pedal steps through).",
                  juce::dontSendNotification);
    hint.setFont (th::labelFont (12.0f));
    hint.setColour (juce::Label::textColourId, th::fgTertiary);
    hint.setJustificationType (juce::Justification::topLeft);
    addAndMakeVisible (hint);

    for (auto* b : { &renameButton, &deleteButton, &listButton, &switchButton })
        addAndMakeVisible (*b);

    list.onSelectionChanged = [this] { refresh(); };
    list.onDoubleClicked = [this] (int) { switchButton.triggerClick(); };

    renameButton.onClick = [this]
    {
        const auto id = selectedId();
        if (id.isEmpty())
            return;
        const auto* t = [&]() -> const Tone* { for (auto& x : toneStrip.getTones()) if (x.id == id) return &x; return nullptr; }();
        miggy::dialogs::promptText ("Rename tone", "New name:", t != nullptr ? t->name : juce::String(),
                                    [this, id] (const juce::String& name) { toneStrip.renameTone (id, name); });
    };
    deleteButton.onClick = [this]
    {
        const auto id = selectedId();
        if (id.isEmpty())
            return;
        miggy::dialogs::confirm ("Delete tone", "Delete this tone from the library? Songs that use it will show it as missing.",
                                 "Delete", [this, id] { toneStrip.deleteTone (id); });
    };
    listButton.onClick = [this]
    {
        const auto id = selectedId();
        if (id.isNotEmpty())
            toneStrip.toggleInActiveList (id);
    };
    switchButton.onClick = [this]
    {
        const auto id = selectedId();
        if (id.isNotEmpty())
            toneStrip.switchToToneId (id);
    };
    refresh();
}

juce::String TonesPage::selectedId() const
{
    const int row = list.getSelectedRow();
    return row >= 0 && row < (int) rowIds.size() ? rowIds[(size_t) row] : juce::String();
}

void TonesPage::refresh()
{
    const auto selected = selectedId();
    rowIds.clear();
    std::vector<ListEditor::Item> items;
    int selRow = -1;
    for (const auto& t : toneStrip.getTones())
    {
        const bool inList = toneStrip.getToneList().contains (t.id);
        items.push_back ({ t.name + (inList ? "   (in active list)" : ""), false, inList });
        if (t.id == selected)
            selRow = (int) rowIds.size();
        rowIds.push_back (t.id);
    }
    list.setItems (std::move (items));
    if (selRow >= 0 && list.getSelectedRow() != selRow)
        list.setSelectedRow (selRow);

    const auto id = selectedId();
    const bool any = id.isNotEmpty();
    for (auto* b : { &renameButton, &deleteButton, &listButton, &switchButton })
        b->setEnabled (any);
    listButton.setButtonText (any && toneStrip.getToneList().contains (id) ? "Remove from active list" : "Add to active list");
}

void TonesPage::resized()
{
    auto r = getLocalBounds().reduced (16);
    hint.setBounds (r.removeFromTop (36));
    r.removeFromTop (6);
    auto buttons = r.removeFromBottom (34);
    r.removeFromBottom (6);
    list.setBounds (r);
    const int w = 150;
    renameButton.setBounds (buttons.removeFromLeft (90));
    buttons.removeFromLeft (8);
    deleteButton.setBounds (buttons.removeFromLeft (90));
    buttons.removeFromLeft (8);
    listButton.setBounds (buttons.removeFromLeft (w + 30));
    buttons.removeFromLeft (8);
    switchButton.setBounds (buttons.removeFromLeft (110));
}
