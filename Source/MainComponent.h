#pragma once

// CMake builds include JUCE module headers directly (no JuceHeader.h needed)
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>

#include "Audio/AudioEngine.h"
#include "UI/DeviceSelector.h"
#include "UI/BufferSizeSelector.h"
#include "UI/GainKnob.h"
#include "UI/InputMeterComponent.h"
#include "UI/LatencyDisplay.h"
#include "UI/GlitchIndicator.h"

#include <memory>

//==============================================================================
/*
    Top-level component for Miggy Loops.

    Phase 1 Plan 03: Complete UI shell -- custom device selectors, input level
    meter, gain and monitor volume knobs, buffer size selector, latency display,
    glitch indicator, and "no device" message. All on a dark-themed layout.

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
    // Audio engine (owns AudioDeviceManager and AudioState)
    AudioEngine audioEngine;

    //==========================================================================
    // UI components -- Phase 1 minimal shell

    /** Input and output device dropdowns (separate, always visible). */
    DeviceSelector deviceSelector;

    /** Buffer size dropdown filtered by device capabilities. */
    BufferSizeSelector bufferSizeSelector;

    /** Rotary knob for input gain/trim (writes to audioState.inputGain).
        Heap-allocated because GainKnob constructor requires atomic target
        which is owned by audioEngine (must be constructed first). */
    std::unique_ptr<GainKnob> inputGainKnob;

    /** Rotary knob for monitor volume (writes to audioState.monitorGain). */
    std::unique_ptr<GainKnob> monitorVolumeKnob;

    /** VU-style vertical level meter. */
    InputMeterComponent inputMeter;

    /** Round-trip latency label. */
    LatencyDisplay latencyDisplay;

    /** Glitch flash indicator (LED-style, upper area). */
    GlitchIndicator glitchIndicator;

    /** Label shown when no audio interface is connected. */
    juce::Label noDeviceLabel;

    /** Title label: "Miggy Loops". */
    juce::Label titleLabel;

    //==========================================================================
    // Local copies read from AudioState on the message thread
    float   displayPeakLevel     { 0.0f };
    double  displayLatencyMs     { 0.0 };
    bool    displayConnected     { false };

    //==========================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
