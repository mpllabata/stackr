#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

//==============================================================================
/**
    ListEditor -- a titled, single-selection list in the Tape Deck style, used by the Songs / Tones pages.
    It only displays and reports selection; the owner puts buttons next to it and calls setItems() again
    after any change (the selected row is kept when still in range).
*/
class ListEditor final : public juce::Component,
                         private juce::ListBoxModel
{
public:
    struct Item
    {
        juce::String text;
        bool dim = false;        ///< greyed (e.g. a missing tone)
        bool marked = false;     ///< accent colour (e.g. the active song)
    };

    explicit ListEditor (const juce::String& title);

    void setItems (std::vector<Item> newItems);
    int getNumItems() const noexcept { return (int) items.size(); }
    int getSelectedRow() const { return list.getSelectedRow(); }
    void setSelectedRow (int row);

    std::function<void()> onSelectionChanged;
    std::function<void (int)> onDoubleClicked;

    void setTitle (const juce::String& t) { titleLabel.setText (t, juce::dontSendNotification); }
    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    int getNumRows() override { return (int) items.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override;
    void selectedRowsChanged (int) override { if (! updating && onSelectionChanged) onSelectionChanged(); }
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override { if (onDoubleClicked) onDoubleClicked (row); }

    juce::Label titleLabel;
    juce::ListBox list { {}, this };
    std::vector<Item> items;
    bool updating = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ListEditor)
};
