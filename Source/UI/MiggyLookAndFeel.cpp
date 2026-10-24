#include "MiggyLookAndFeel.h"
#include "Theme.h"

//==============================================================================
MiggyLookAndFeel::MiggyLookAndFeel()
{
    setColour (juce::ComboBox::backgroundColourId, miggy::theme::bgLane);
    setColour (juce::ComboBox::outlineColourId, miggy::theme::lineHairline);
    setColour (juce::ComboBox::textColourId, miggy::theme::fgPrimary);
    setColour (juce::ComboBox::arrowColourId, miggy::theme::fgSecondary);

    // alpha 0xFE keeps the popup window non-opaque so the rounded corners are see-through
    setColour (juce::PopupMenu::backgroundColourId, miggy::theme::bgLaneElevated.withAlpha ((juce::uint8) 0xFE));
    setColour (juce::PopupMenu::textColourId, miggy::theme::fgPrimary);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xFF33291D));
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
    g.setColour (miggy::theme::lineBorder.brighter (shouldDrawButtonAsHighlighted ? 0.25f : 0.0f));
    g.drawRoundedRectangle (bounds, miggy::theme::radius8, 1.0f);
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

juce::Font MiggyLookAndFeel::getTextButtonFont (juce::TextButton&, int)
{
    return miggy::theme::labelFont (13.0f, true);
}

juce::Font MiggyLookAndFeel::getPopupMenuFont()
{
    return miggy::theme::labelFont (14.0f);
}

//==============================================================================
void MiggyLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    auto b = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height);
    g.setColour (miggy::theme::bgLaneElevated);
    g.fillRoundedRectangle (b, 10.0f);
    g.setColour (miggy::theme::lineBorder);
    g.drawRoundedRectangle (b.reduced (0.5f), 10.0f, 1.0f);
}

void MiggyLookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int /*standardMenuItemHeight*/,
                                                  int& idealWidth, int& idealHeight)
{
    if (isSeparator)
    {
        idealWidth = 50;
        idealHeight = 9;
        return;
    }
    idealHeight = 38;
    idealWidth = juce::roundToInt (getPopupMenuFont().getStringWidthFloat (text)) + 14 + 14 + 24;
    idealWidth = juce::jmax (idealWidth, 200);
}

void MiggyLookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator,
                                          bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                                          const juce::String& text, const juce::String& shortcutKeyText,
                                          const juce::Drawable*, const juce::Colour* textColour)
{
    namespace th = miggy::theme;
    if (isSeparator)
    {
        g.setColour (th::lineHairline);
        g.fillRect (area.reduced (8, 0).withHeight (1).withCentre (area.getCentre()));
        return;
    }

    auto r = area.toFloat();
    if (isHighlighted && isActive)
    {
        g.setColour (findColour (juce::PopupMenu::highlightedBackgroundColourId));
        g.fillRoundedRectangle (r, 6.0f);
    }

    auto colour = textColour != nullptr ? *textColour : th::fgPrimary;
    if (! isActive)
        colour = th::fgTertiary;
    g.setColour (colour);
    g.setFont (getPopupMenuFont());

    auto textArea = area.reduced (14, 0);
    if (isTicked)
    {
        g.setColour (th::statePlay);
        g.fillEllipse (r.getX() + 5.0f, r.getCentreY() - 2.5f, 5.0f, 5.0f);
        g.setColour (colour);
    }
    if (hasSubMenu)
    {
        g.setColour (th::fgSecondary);
        juce::Path chev;
        const float cx = r.getRight() - 14.0f, cy = r.getCentreY();
        chev.startNewSubPath (cx - 2.0f, cy - 4.0f);
        chev.lineTo (cx + 2.0f, cy);
        chev.lineTo (cx - 2.0f, cy + 4.0f);
        g.strokePath (chev, juce::PathStrokeType (1.5f));
        g.setColour (colour);
        textArea.removeFromRight (14);
    }
    g.drawText (text, textArea, juce::Justification::centredLeft, true);
    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour (th::fgTertiary);
        g.setFont (th::numericFont (12.0f));
        g.drawText (shortcutKeyText, textArea, juce::Justification::centredRight, true);
    }
}
