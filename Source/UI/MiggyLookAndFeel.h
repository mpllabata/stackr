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

    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getLabelFont (juce::Label&) override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MiggyLookAndFeel)
};
