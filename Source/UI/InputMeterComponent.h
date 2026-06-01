#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

//==============================================================================
/**
    InputMeterComponent - VU-style vertical input level meter.

    Call setPeak() from a Timer callback to update the displayed level.
    Maintains a smoothed displayLevel with exponential decay so the bar
    falls gracefully when the signal drops.

    Color zones:
      0 - 70%:  green  (normal signal)
      70 - 90%: yellow (moderate level)
      90 - 100%: red   (near clipping)

    Fulfilled requirement: AUDIO-04 "Input level meter displays signal presence
    and level (VU-style)".
*/
class InputMeterComponent final : public juce::Component
{
public:
    //==========================================================================
    InputMeterComponent();
    ~InputMeterComponent() override = default;

    //==========================================================================
    /**
        Update the peak level and trigger a repaint.
        @param peak  Linear peak amplitude [0.0, 1.0+].
        Call from a Timer on the message thread.
    */
    void setPeak (float peak, double nowMs);

    //==========================================================================
    void paint (juce::Graphics& g) override;
    void resized() override {}

private:
    //==========================================================================
    /** Smoothed display level -- decays at the old 30 fps rate using elapsed time. */
    float displayLevel { 0.0f };
    double lastUpdateMs { 0.0 };

    /** Peak hold level (cosmetic -- resets after ~1 s if not exceeded). */
    float peakHold     { 0.0f };
    double peakHoldUntilMs { 0.0 };

    static constexpr float kDecayAt30Fps = 0.92f;  // old per-frame decay at 30 fps
    static constexpr double kReferenceFrameMs = 1000.0 / 30.0;
    static constexpr double kPeakHoldMs = 1000.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InputMeterComponent)
};
