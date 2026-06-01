#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../Audio/AudioState.h"

#include <cmath>

//==============================================================================
/**
    LatencyDisplay - Simple label showing estimated and measured round-trip latency.

    Call setLatency() from a Timer callback to update the display.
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
    void setLatency (double estimatedMs,
                     int measuredSamples,
                     int measureStatus,
                     double sampleRate)
    {
        if (std::abs (estimatedMs - lastEstimatedMs) <= 0.05
            && measuredSamples == lastMeasuredSamples
            && measureStatus == lastMeasureStatus
            && std::abs (sampleRate - lastSampleRate) <= 0.5)
            return;

        lastEstimatedMs = estimatedMs;
        lastMeasuredSamples = measuredSamples;
        lastMeasureStatus = measureStatus;
        lastSampleRate = sampleRate;

        juce::String text = "Latency: est ~" + juce::String (estimatedMs, 1) + " ms";

        const auto status = static_cast<LatencyMeasureStatus> (measureStatus);
        if (status == LatencyMeasureStatus::Measuring)
        {
            text += " | measuring...";
        }
        else if (status == LatencyMeasureStatus::Measured
                 && measuredSamples >= 0
                 && sampleRate > 0.0)
        {
            const double measuredMs = (static_cast<double> (measuredSamples) / sampleRate) * 1000.0;
            text += " | measured " + juce::String (measuredMs, 1) + " ms";
        }
        else if (status == LatencyMeasureStatus::Timeout)
        {
            text += " | loopback not detected";
        }
        else if (status == LatencyMeasureStatus::Unavailable)
        {
            text += " | measurement unavailable";
        }

        label.setText (text, juce::dontSendNotification);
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
    double      lastEstimatedMs { -1.0 };
    int         lastMeasuredSamples { -2 };
    int         lastMeasureStatus { -1 };
    double      lastSampleRate { -1.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LatencyDisplay)
};
