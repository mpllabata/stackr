#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

//==============================================================================
/**
    GlitchIndicator - Small circular LED-style indicator for audio glitches.

    Normal state: dim dark circle
    Flash state:  bright red circle (persists for ~200 ms)

    Call flash() from the message thread when a glitch is detected.
    Uses a juce::Timer internally to reset after the flash duration.
*/
class GlitchIndicator final : public juce::Component,
                               private juce::Timer
{
public:
    //==========================================================================
    GlitchIndicator()
    {
        setOpaque (false);
    }

    ~GlitchIndicator() override
    {
        stopTimer();
    }

    //==========================================================================
    /** Trigger a brief red flash. Safe to call repeatedly; extends duration. */
    void flash()
    {
        flashing = true;
        startTimer (200);  // reset after 200 ms
        repaint();
    }

    //==========================================================================
    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (2.0f);

        if (flashing)
        {
            // Bright red with glow effect
            g.setColour (juce::Colour (0xffff5252).withAlpha (0.3f));
            g.fillEllipse (bounds.expanded (3.0f));
            g.setColour (juce::Colour (0xffff5252));
            g.fillEllipse (bounds);
        }
        else
        {
            // Dim dark circle (inactive state)
            g.setColour (juce::Colour (0xff263238));
            g.fillEllipse (bounds);
            g.setColour (juce::Colour (0xff37474f));
            g.drawEllipse (bounds.reduced (0.5f), 1.0f);
        }
    }

    void resized() override {}

private:
    //==========================================================================
    void timerCallback() override
    {
        flashing = false;
        stopTimer();
        repaint();
    }

    //==========================================================================
    bool flashing { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlitchIndicator)
};
