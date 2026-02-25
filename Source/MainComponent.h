#pragma once

// CMake builds include JUCE module headers directly (no JuceHeader.h needed)
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>

#include "Audio/AudioEngine.h"

//==============================================================================
/*
    Top-level component for Miggy Loops.

    Phase 1 Plan 02: Functional audio passthrough with device status display.
    The polished UI (custom dropdowns, meter component, styled controls) comes
    in 01-03-PLAN.

    Inherits juce::Timer to poll audio state at 30 fps for UI updates.
*/
class MainComponent final : public juce::Component,
                            public juce::Timer
{
public:
    //==========================================================================
    MainComponent();
    ~MainComponent() override;

    //==========================================================================
    void paint (juce::Graphics& g) override;
    void resized() override;

    // juce::Timer callback -- polls AudioState and triggers repaint
    void timerCallback() override;

private:
    //==========================================================================
    AudioEngine audioEngine;

    // Local copies read from AudioState on the message thread
    float   displayPeakLevel     { 0.0f };
    double  displayLatencyMs     { 0.0 };
    double  displaySampleRate    { 0.0 };
    int     displayBufferSize    { 0 };
    bool    displayConnected     { false };
    bool    displayGlitch        { false };
    double  displayCpuUsage      { 0.0 };
    juce::String displayDeviceName;

    //==========================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
