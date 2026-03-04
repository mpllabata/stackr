#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

//==============================================================================
/**
    LatencyDisplay - Simple label showing round-trip latency in milliseconds.

    Call setLatencyMs() from a Timer callback to update the display.
    Text format: "Latency: ~X.X ms"
*/
class LatencyDisplay final : public juce::Component
{
public:
    //==========================================================================
    LatencyDisplay()
    {
        label.setColour (juce::Label::textColourId, juce::Colour (0xffb0bec5));
        label.setFont (juce::FontOptions (14.0f));
        label.setJustificationType (juce::Justification::centredLeft);
        label.setText ("Latency: -- ms", juce::dontSendNotification);
        addAndMakeVisible (label);
    }

    ~LatencyDisplay() override = default;

    //==========================================================================
    /** Update the displayed latency. Call from message thread (e.g. Timer). */
    void setLatencyMs (double ms)
    {
        if (std::abs (ms - lastMs) > 0.05)  // avoid redundant repaints
        {
            lastMs = ms;
            label.setText ("Latency: ~" + juce::String (ms, 1) + " ms",
                           juce::dontSendNotification);
        }
    }

    //==========================================================================
    void resized() override
    {
        label.setBounds (getLocalBounds());
    }

    void paint (juce::Graphics& /*g*/) override {}

private:
    //==========================================================================
    juce::Label label;
    double      lastMs { -1.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LatencyDisplay)
};
