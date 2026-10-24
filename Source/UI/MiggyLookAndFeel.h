#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

//==============================================================================
/**
    MiggyLookAndFeel - "Tape Deck" custom styling for JUCE's built-in widgets.

    Set once on MainComponent via setLookAndFeel(); no per-component setColour()
    for anything this class owns (rotary/linear slider fill, combo/popup chrome,
    flat outlined text buttons). All colours come from miggy::theme -- see
    Theme.h for the single source of truth.
*/
class MiggyLookAndFeel : public juce::LookAndFeel_V4
{
public:
    MiggyLookAndFeel();

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPosProportional, float rotaryStartAngle,
                           float rotaryEndAngle, juce::Slider& slider) override;

    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           const juce::Slider::SliderStyle style, juce::Slider& slider) override;

    void drawButtonBackground (juce::Graphics& g, juce::Button& button,
                               const juce::Colour& backgroundColour,
                               bool shouldDrawButtonAsHighlighted,
                               bool shouldDrawButtonAsDown) override;

    // Context / popup menus (design A: rounded #241D16 card, 38 px rows, 6 px padding)
    void drawPopupMenuBackground (juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                            bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                            const juce::String& shortcutKeyText, const juce::Drawable* icon,
                            const juce::Colour* textColour) override;
    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                    int& idealWidth, int& idealHeight) override;
    int getPopupMenuBorderSize() override { return 6; }
    juce::Font getPopupMenuFont() override;

    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    juce::Font getLabelFont (juce::Label&) override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MiggyLookAndFeel)
};
