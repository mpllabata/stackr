#pragma once
// Shared visual vocabulary of design A, so the Groups and Drums pages can match the Play screen:
// pill / segmented buttons, cards, section labels, page headers, round icon buttons, chips.
#include <juce_gui_basics/juce_gui_basics.h>
#include "../Theme.h"
#include "Icons.h"
#include "Motion.h"

namespace miggy::deck
{

//==============================================================================
/** Section label: 13 px, bold, letter-spaced, secondary colour ("HOW THIS GROUP BEHAVES"). */
inline void drawSectionLabel (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text,
                              juce::Justification j = juce::Justification::centredLeft)
{
    g.setColour (theme::fgSecondary);
    g.setFont (Fonts::make (Face::Barlow, 13.0f, 700, 1.4f));
    g.drawText (text, r, j, false);
}

/** Card: rounded 16, #1A1511 on #2A2119 hairline (Groups/Drums panels). */
inline void drawCard (juce::Graphics& g, juce::Rectangle<float> r, float radius = 16.0f)
{
    g.setColour (theme::bgBlock);
    g.fillRoundedRectangle (r, radius);
    g.setColour (theme::lineHairline);
    g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
}

/** Page header strip: 84 px tall, condensed bold title (+ tracking) and a secondary subtitle, hairline below. */
inline void drawPageHeader (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& title,
                            const juce::String& subtitle, float trackingPx = 2.0f)
{
    g.setColour (theme::fgPrimary);
    g.setFont (Fonts::make (Face::BarlowCondensed, 30.0f, 700, trackingPx));
    g.drawText (title, r.withHeight (44).withY (r.getY() + 12), juce::Justification::bottomLeft, false);
    g.setColour (theme::fgSecondary);
    g.setFont (Fonts::make (Face::Barlow, 13.0f, 400));
    g.drawText (subtitle, r.withHeight (18).withY (r.getY() + 12 + 44 + 2), juce::Justification::topLeft, false);
    g.setColour (theme::lineHairline);
    g.fillRect (r.getX(), r.getBottom() - 1, r.getWidth(), 1);
}

//==============================================================================
/** Pill / segmented option button (Groups: "Free / Exclusive / Step", timing options, presets...).
    44 px tall, radius 10, selected = amber fill with dark text. Set selected via setToggleState. */
class PillButton : public juce::Button
{
public:
    explicit PillButton (const juce::String& text) : juce::Button (text) { setWantsKeyboardFocus (false); setMouseCursor (juce::MouseCursor::PointingHandCursor); }

    int getBestWidth() const
    {
        return juce::roundToInt (Fonts::make (Face::Barlow, 15.0f, 700).getStringWidthFloat (getButtonText())) + 28;
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const bool on = getToggleState();
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        auto fill = on ? theme::statePlay : theme::bgLaneElevated;
        auto edge = on ? theme::statePlay : theme::lineBorder;
        if (! on && (over || down))
        {
            fill = fill.brighter (0.12f);
            edge = edge.brighter (0.3f);
        }
        if (on && down)
            fill = fill.darker (0.1f);
        g.setColour (fill);
        g.fillRoundedRectangle (r, 10.0f);
        g.setColour (edge);
        g.drawRoundedRectangle (r, 10.0f, 1.0f);
        g.setColour (on ? theme::bgApp : theme::fgSoft);
        g.setFont (Fonts::make (Face::Barlow, 15.0f, 700));
        g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred, false);
    }
};

/** Round 44 px icon button (tone prev/next): hairline-bordered circle, hover brightens. */
class RoundIconButton : public juce::Button
{
public:
    explicit RoundIconButton (Icon i) : juce::Button (""), icon (i) { setWantsKeyboardFocus (false); setMouseCursor (juce::MouseCursor::PointingHandCursor); }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        if (over || down)
        {
            g.setColour (theme::bgLaneElevated.withAlpha (down ? 1.0f : 0.7f));
            g.fillEllipse (r);
        }
        g.setColour (over ? theme::lineBorder.brighter (0.3f) : theme::lineBorder);
        g.drawEllipse (r, 1.0f);
        drawIcon (g, icon, r.withSizeKeepingCentre (18.0f, 18.0f), isEnabled() ? theme::fgPrimary : theme::fgDisabled, 2.0f);
    }

private:
    Icon icon;
};

/** Chip toggle (CLICK): condensed bold 16, letter-spaced; on = amber outline + text. */
class ChipToggle : public juce::Button
{
public:
    explicit ChipToggle (const juce::String& text) : juce::Button (text) { setWantsKeyboardFocus (false); setClickingTogglesState (false); setMouseCursor (juce::MouseCursor::PointingHandCursor); }

    int getBestWidth() const
    {
        return juce::roundToInt (Fonts::make (Face::BarlowCondensed, 16.0f, 700, 1.5f).getStringWidthFloat (getButtonText())) + 32;
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const bool on = getToggleState();
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        if (over || down)
        {
            g.setColour ((on ? theme::statePlay : theme::fgSecondary).withAlpha (down ? 0.18f : 0.09f));
            g.fillRoundedRectangle (r, 8.0f);
        }
        g.setColour (on ? theme::statePlay : (over ? theme::lineBorder.brighter (0.3f) : theme::lineBorder));
        g.drawRoundedRectangle (r, 8.0f, 1.0f);
        g.setColour (on ? theme::statePlay : (over ? theme::fgSecondary : theme::fgTertiary));
        g.setFont (Fonts::make (Face::BarlowCondensed, 16.0f, 700, 1.5f));
        g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred, false);
    }
};

} // namespace miggy::deck
