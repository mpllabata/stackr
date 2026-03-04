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
#include "UI/LoopTrackComponent.h"
#include "UI/MainButton.h"

#include <memory>

//==============================================================================
/*
    Top-level component for Miggy Loops.

    Phase 2 Plan 02: Full loop UI -- LoopTrackComponent showing stacked per-layer
    waveforms, progress bar, and state colors. MainButton detecting tap/double-tap/
    long-press on the R key. Full wiring to LoopEngine state transitions.

    Inherits juce::Timer to poll audio state at 30 fps for UI updates.
*/
class MainComponent final : public juce::Component,
                            public juce::Timer,
                            public juce::KeyListener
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

    // Expose Component's overloads to avoid [-Woverloaded-virtual] warnings
    using juce::Component::keyPressed;
    using juce::Component::keyStateChanged;

    // juce::KeyListener -- handles Cmd+Z (undo) and Cmd+Shift+Z (redo)
    bool keyPressed (const juce::KeyPress& key, juce::Component* originatingComponent) override;
    bool keyStateChanged (bool isKeyDown, juce::Component* originatingComponent) override;

private:
    //==========================================================================
    // Loop control helpers (called from MainButton callbacks)
    void handleMainButtonTap();
    void handleMainButtonDoubleTap();
    void handleMainButtonLongPress();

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
    // Phase 2 Plan 02: Loop track visualization and control

    /** Loop track visualization: per-layer waveforms, progress bar, state colors. */
    LoopTrackComponent loopTrack;

    /** Main control button (R key / click). */
    MainButton mainButton;

    /** Control buttons. */
    juce::TextButton clearButton { "CLEAR" };
    juce::TextButton undoButton  { "UNDO" };
    juce::TextButton redoButton  { "REDO" };
    juce::TextButton stopButton  { "STOP" };

    /** Tracks the last sample position fed to the waveform thumbnail during recording. */
    int64_t lastThumbnailFeedPos = 0;

    //==========================================================================
    // Local copies read from AudioState on the message thread
    float   displayPeakLevel     { 0.0f };
    double  displayLatencyMs     { 0.0 };
    bool    displayConnected     { false };

    //==========================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
