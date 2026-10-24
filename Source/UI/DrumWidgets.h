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
        g.setColour (on ? accent : (highlighted || down ? th::bgLaneElevated : th::bgLane));
        g.fillRoundedRectangle (b, 8.0f);
        g.setColour (on ? accent : th::lineStrong);
        g.drawRoundedRectangle (b, 8.0f, 1.0f);
        g.setColour (dis ? th::fgDisabled : (on ? th::bgApp : th::drumHat));
        g.setFont (th::labelFont (13.0f, true));
        g.drawText (getButtonText(), getLocalBounds().reduced (6, 0), juce::Justification::centred, true);
    }

private:
    juce::Colour accent = miggy::theme::statePlay;
};
} // namespace miggy
