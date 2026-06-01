#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include "../Audio/LoopEngine.h"

//==============================================================================
/**
    MainButton - Large circular button that serves as the main loop control.

    Fires the primary loop action immediately on R key-down or mouse-down.
    Keyboard release is polled only to reset the held flag after macOS key-repeat.
*/
class MainButton : public juce::Component,
                   public juce::KeyListener,
                   public juce::Timer
{
public:
    MainButton();

    void paint (juce::Graphics& g) override;
    void resized() override;

    // Mouse support: primary loop action fires on button-down.
    void mouseDown (const juce::MouseEvent& event) override;
    void mouseUp (const juce::MouseEvent& event) override;

    // Expose Component's overloads to avoid [-Woverloaded-virtual] warnings
    using juce::Component::keyPressed;
    using juce::Component::keyStateChanged;

    // juce::KeyListener -- immediate R key-down trigger (2-arg versions)
    bool keyPressed (const juce::KeyPress& key, juce::Component* originatingComponent) override;
    bool keyStateChanged (bool isKeyDown, juce::Component* originatingComponent) override;

    // Set current state for visual rendering
    void setLoopState (LoopState state);

    // Callbacks (set by MainComponent)
    std::function<void()> onSingleTap;

private:
    void timerCallback() override;

    LoopState displayState = LoopState::Empty;

    // Keyboard repeat/release state
    bool isKeyHeld = false;

    enum class TimerMode { None, KeyReleasePoll };
    TimerMode timerMode = TimerMode::None;

    static constexpr int POLL_INTERVAL_MS = 16;

    juce::Colour getButtonColour() const;
    juce::String getButtonLabel() const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainButton)
};
