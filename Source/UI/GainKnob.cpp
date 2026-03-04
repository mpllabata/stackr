#include "GainKnob.h"

//==============================================================================
GainKnob::GainKnob (const juce::String& labelText, std::atomic<float>* target)
    : atomicTarget (target)
{
    // Label
    label.setText (labelText, juce::dontSendNotification);
    label.setColour (juce::Label::textColourId, juce::Colour (0xffb0bec5));
    label.setFont (juce::FontOptions (13.0f));
    label.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (label);

    // Rotary slider
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 18);
    slider.setRange (0.0, 2.0, 0.01);
    slider.setValue (1.0, juce::dontSendNotification);

    // Skew toward centre-feeling (linear is fine for Phase 1; skew in Phase 6)
    slider.setSkewFactorFromMidPoint (1.0);

    // Dark rotary colours
    slider.setColour (juce::Slider::rotarySliderFillColourId,    juce::Colour (0xff00e5ff));  // cyan fill
    slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff263238));  // dark track
    slider.setColour (juce::Slider::thumbColourId,               juce::Colour (0xff00e5ff));  // cyan thumb
    slider.setColour (juce::Slider::textBoxTextColourId,         juce::Colours::white);
    slider.setColour (juce::Slider::textBoxBackgroundColourId,   juce::Colour (0xff0d0d1a));
    slider.setColour (juce::Slider::textBoxOutlineColourId,      juce::Colour (0xff37374a));

    slider.onValueChange = [this]
    {
        if (atomicTarget != nullptr)
            atomicTarget->store (static_cast<float> (slider.getValue()),
                                 std::memory_order_relaxed);
    };

    addAndMakeVisible (slider);
}

//==============================================================================
void GainKnob::resized()
{
    const int w      = getWidth();
    const int h      = getHeight();
    const int labelH = 18;

    label .setBounds (0, 0,          w, labelH);
    slider.setBounds (0, labelH,     w, h - labelH);
}

void GainKnob::paint (juce::Graphics& /*g*/)
{
    // Transparent
}
