#include "ListEditor.h"
#include "Theme.h"

namespace th = miggy::theme;

ListEditor::ListEditor (const juce::String& title)
{
    titleLabel.setText (title, juce::dontSendNotification);
    titleLabel.setFont (th::labelFont (11.0f, true));
    titleLabel.setColour (juce::Label::textColourId, th::fgTertiary);
    addAndMakeVisible (titleLabel);

    list.setRowHeight (30);
    list.setColour (juce::ListBox::backgroundColourId, th::bgLane);
    list.setColour (juce::ListBox::outlineColourId, th::lineHairline);
    list.setOutlineThickness (1);
    addAndMakeVisible (list);
}

void ListEditor::setItems (std::vector<Item> newItems)
{
    const int keep = list.getSelectedRow();
    updating = true;
    items = std::move (newItems);
    list.updateContent();
    if (keep >= 0 && keep < (int) items.size())
        list.selectRow (keep, true, true);
    else
        list.deselectAllRows();
    updating = false;
    list.repaint();
}

void ListEditor::setSelectedRow (int row)
{
    if (row >= 0 && row < (int) items.size())
        list.selectRow (row);
}

void ListEditor::resized()
{
    auto r = getLocalBounds();
    titleLabel.setBounds (r.removeFromTop (18));
    list.setBounds (r);
}

void ListEditor::paint (juce::Graphics&) {}

void ListEditor::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (row < 0 || row >= (int) items.size())
        return;
    const auto& it = items[(size_t) row];
    if (selected)
    {
        g.setColour (th::bgLaneElevated);
        g.fillRect (0, 0, width, height);
        g.setColour (th::stateOverdub);
        g.fillRect (0, 0, 3, height);
    }
    g.setColour (it.marked ? th::statePlay : it.dim ? th::fgDisabled : th::fgPrimary);
    g.setFont (th::labelFont (14.0f, it.marked));
    g.drawText (it.text, 12, 0, width - 16, height, juce::Justification::centredLeft, true);
    g.setColour (th::lineHairline);
    g.drawHorizontalLine (height - 1, 0.0f, (float) width);
}
