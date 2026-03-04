#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include "../Audio/LoopEngine.h"

//==============================================================================
/**
    MainButton - Large circular button that serves as the main loop control.

    Detects three gestures on the R key:
      - Single tap: press and release R within LONG_PRESS_MS, no second tap within DOUBLE_TAP_MS
      - Double tap: two taps within DOUBLE_TAP_MS of each other
      - Long press: hold R for >= LONG_PRESS_MS

    Also renders as a large circular button in the UI (clickable as well as
    keyboard-triggered).
*/
class MainButton : public juce::Component,
                   public juce::KeyListener,
                   public juce::Timer
{
public:
    MainButton();

    void paint (juce::Graphics& g) override;
    void resized() override;

    // Mouse click support (same as single tap)
    void mouseDown (const juce::MouseEvent& event) override;

    // Expose Component's overloads to avoid [-Woverloaded-virtual] warnings
    using juce::Component::keyPressed;
    using juce::Component::keyStateChanged;

    // juce::KeyListener -- keyboard gesture detection (2-arg versions)
    bool keyPressed (const juce::KeyPress& key, juce::Component* originatingComponent) override;
    bool keyStateChanged (bool isKeyDown, juce::Component* originatingComponent) override;

    // Set current state for visual rendering
    void setLoopState (LoopState state);

    // Callbacks (set by MainComponent)
    std::function<void()> onSingleTap;
    std::function<void()> onDoubleTap;
    std::function<void()> onLongPress;

private:
    void timerCallback() override;

    LoopState displayState = LoopState::Empty;

    int64_t keyDownTime = 0;
    int64_t lastTapTime = 0;
    bool isHeld = false;

    static constexpr int LONG_PRESS_MS  = 500;
    static constexpr int DOUBLE_TAP_MS  = 350;

    juce::Colour getButtonColour() const;
    juce::String getButtonLabel() const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainButton)
};
