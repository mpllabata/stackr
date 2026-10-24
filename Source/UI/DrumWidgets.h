#pragma once

#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace miggy
{
//==============================================================================
/** Rounded "pill" toggle used by the Drums page and the Play header: amber fill when on. */
class PillButton final : public juce::Button
{
public:
    explicit PillButton (const juce::String& text) : juce::Button (text) { setClickingTogglesState (false); }

    void setAccent (juce::Colour c) { accent = c; repaint(); }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        namespace th = miggy::theme;
        const auto b = getLocalBounds().toFloat().reduced (0.5f);
        const bool on = getToggleState();
        const bool dis = ! isEnabled();
        // design A pill (see deck/Widgets.h PillButton): radius 10, #241D16 idle, amber when on, Barlow 700
        const float radius = getHeight() >= 34 ? 10.0f : 8.0f;
        g.setColour (on ? accent : (highlighted || down ? th::bgLaneElevated.brighter (0.12f) : th::bgLaneElevated));
        g.fillRoundedRectangle (b, radius);
        g.setColour (on ? accent : (highlighted ? th::lineBorder.brighter (0.3f) : th::lineBorder));
        g.drawRoundedRectangle (b, radius, 1.0f);
        g.setColour (dis ? th::fgDisabled : (on ? th::bgApp : th::fgSoft));
        g.setFont (miggy::deck::Fonts::make (miggy::deck::Face::Barlow, 14.0f, 700));
        g.drawText (getButtonText(), getLocalBounds().reduced (6, 0), juce::Justification::centred, true);
    }

private:
    juce::Colour accent = miggy::theme::statePlay;
};
} // namespace miggy
