#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>

//==============================================================================
/**
    GainKnob - Rotary slider bound to a std::atomic<float> target.

    Constructed with a display label (e.g. "Input Gain" or "Monitor") and a
    pointer to the atomic float it controls. On drag, writes the new value to
    the atomic via relaxed store -- safe to call on the message thread while
    the audio callback reads on the RT thread.

    Range: 0.0 to 2.0, default 1.0.
    Style: RotaryHorizontalVerticalDrag with dark background and cyan accent.
*/
class GainKnob final : public juce::Component
{
public:
    //==========================================================================
    /**
        @param labelText   Display text shown above the knob.
        @param target      Pointer to the atomic float to write on value change.
                           Must outlive this component (typically owned by AudioState).
    */
    GainKnob (const juce::String& labelText, std::atomic<float>* target);
    ~GainKnob() override = default;

    /** Restores the saved value under key (if any) and saves every later change. */
    void persistTo (juce::PropertiesFile* settings, const juce::String& key);

    //==========================================================================
    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    //==========================================================================
    std::atomic<float>* atomicTarget { nullptr };
    juce::PropertiesFile* persistSettings { nullptr };
    juce::String persistKey;

    juce::Label  label;
    juce::Slider slider;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GainKnob)
};
