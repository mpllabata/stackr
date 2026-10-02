#include "MiggyLookAndFeel.h"
#include "Theme.h"

//==============================================================================
MiggyLookAndFeel::MiggyLookAndFeel()
{
    setColour (juce::ComboBox::backgroundColourId, miggy::theme::bgLane);
    setColour (juce::ComboBox::outlineColourId, miggy::theme::lineHairline);
    setColour (juce::ComboBox::textColourId, miggy::theme::fgPrimary);
    setColour (juce::ComboBox::arrowColourId, miggy::theme::fgSecondary);

    setColour (juce::PopupMenu::backgroundColourId, miggy::theme::bgLaneElevated);
    setColour (juce::PopupMenu::textColourId, miggy::theme::fgPrimary);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, miggy::theme::stateOverdub.withAlpha (0.3f));
    setColour (juce::PopupMenu::highlightedTextColourId, miggy::theme::fgPrimary);

    setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    setColour (juce::TextButton::textColourOffId, miggy::theme::fgSecondary);
    setColour (juce::TextButton::textColourOnId, miggy::theme::stateOverdub);

    setColour (juce::Label::textColourId, miggy::theme::fgSecondary);

    setColour (juce::Slider::thumbColourId, miggy::theme::fgKnobIndicator);
    setColour (juce::Slider::trackColourId, miggy::theme::lineHairline);
    setColour (juce::Slider::backgroundColourId, miggy::theme::bgLane);
}

//==============================================================================
void MiggyLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPosProportional, float rotaryStartAngle,
                                         float rotaryEndAngle, juce::Slider& /*slider*/)
{
    auto bounds = juce::Rectangle<float> (static_cast<float> (x), static_cast<float> (y),
                                          static_cast<float> (width), static_cast<float> (height)).reduced (4.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

    // Thin outer ring
    g.setColour (miggy::theme::lineHairline);
    g.drawEllipse (centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f, 1.5f);

    // Value arc
    juce::Path arc;
    arc.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, rotaryStartAngle, angle, true);
    g.setColour (miggy::theme::statePlay);
    g.strokePath (arc, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Pointer
    juce::Point<float> tip (centre.x + radius * 0.75f * std::sin (angle),
                            centre.y - radius * 0.75f * std::cos (angle));
    g.setColour (miggy::theme::fgKnobIndicator);
    g.drawLine (centre.x, centre.y, tip.x, tip.y, 2.0f);
}

//==============================================================================
void MiggyLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPos, float minSliderPos, float maxSliderPos,
                                         const juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos,
                                          minSliderPos, maxSliderPos, style, slider);
        return;
    }

    // Vertical fader: a slim track with a filled portion below the thumb and a
    // small horizontal cap thumb -- mixing-console vernacular, not a rotary knob.
    const float trackW = 4.0f;
    const float cx = static_cast<float> (x) + static_cast<float> (width) * 0.5f;
    const auto trackBounds = juce::Rectangle<float> (cx - trackW * 0.5f, static_cast<float> (y),
                                                      trackW, static_cast<float> (height));

    g.setColour (miggy::theme::lineHairline);
    g.fillRoundedRectangle (trackBounds, trackW * 0.5f);

    g.setColour (miggy::theme::stateOverdub.withAlpha (0.85f));
    auto filled = trackBounds.withTop (sliderPos);
    g.fillRoundedRectangle (filled, trackW * 0.5f);

    const float thumbW = static_cast<float> (width) * 0.7f;
    const float thumbH = 6.0f;
    g.setColour (miggy::theme::fgKnobIndicator);
    g.fillRoundedRectangle (cx - thumbW * 0.5f, sliderPos - thumbH * 0.5f, thumbW, thumbH, 2.0f);
}

//==============================================================================
void MiggyLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button,
                                             const juce::Colour& /*backgroundColour*/,
                                             bool shouldDrawButtonAsHighlighted,
                                             bool /*shouldDrawButtonAsDown*/)
{
    auto bounds = button.getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (miggy::theme::lineHairline.withAlpha (shouldDrawButtonAsHighlighted ? 0.9f : 0.6f));
    g.drawRoundedRectangle (bounds, miggy::theme::radius4, 1.0f);
}

//==============================================================================
juce::Font MiggyLookAndFeel::getComboBoxFont (juce::ComboBox&)
{
    return miggy::theme::labelFont (13.0f);
}

juce::Font MiggyLookAndFeel::getLabelFont (juce::Label&)
{
    return miggy::theme::labelFont (12.0f);
}
