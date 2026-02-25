#pragma once

// CMake builds include JUCE module headers directly (no JuceHeader.h needed)
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>

//==============================================================================
/*
    Top-level component for Miggy Loops.
    In Phase 1, this is a minimal shell that shows the app is alive.
    Full UI (device selectors, meters, controls) comes in 01-03-PLAN.
*/
class MainComponent final : public juce::Component
{
public:
    //==========================================================================
    MainComponent();
    ~MainComponent() override;

    //==========================================================================
    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    //==========================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
