#include "GainKnob.h"
#include "Theme.h"

//==============================================================================
GainKnob::GainKnob (const juce::String& labelText, std::atomic<float>* target)
    : atomicTarget (target)
{
    // Label
    label.setText (labelText, juce::dontSendNotification);
    label.setColour (juce::Label::textColourId, miggy::theme::fgTertiary);
    label.setFont (miggy::theme::labelFont(10.0f));
    label.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (label);

    // Rotary slider
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 18);
    slider.setRange (0.0, 2.0, 0.01);
    slider.setValue (1.0, juce::dontSendNotification);

    // Skew toward centre-feeling (linear is fine for Phase 1; skew in Phase 6)
    slider.setSkewFactorFromMidPoint (1.0);

    // Textbox styling (rotary fill/outline are rendered by MiggyLookAndFeel, not via colour IDs)
    slider.setColour (juce::Slider::textBoxTextColourId,       miggy::theme::fgPrimary);
    slider.setColour (juce::Slider::textBoxBackgroundColourId, miggy::theme::bgApp);
    slider.setColour (juce::Slider::textBoxOutlineColourId,    miggy::theme::lineHairline);

    slider.onValueChange = [this]
    {
        if (atomicTarget != nullptr)
            atomicTarget->store (static_cast<float> (slider.getValue()),
                                 std::memory_order_relaxed);

        if (persistSettings != nullptr)
            persistSettings->setValue (persistKey, slider.getValue());
    };

    addAndMakeVisible (slider);
}

//==============================================================================
void GainKnob::persistTo (juce::PropertiesFile* settings, const juce::String& key)
{
    if (settings != nullptr && settings->containsKey (key))
        slider.setValue (settings->getDoubleValue (key, slider.getValue()), juce::sendNotificationSync);

    persistSettings = settings;
    persistKey = key;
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
