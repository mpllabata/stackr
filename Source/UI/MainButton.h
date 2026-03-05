#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include "../Audio/LoopEngine.h"

//==============================================================================
/**
    MainButton - Large circular button that serves as the main loop control.

    Detects three gestures on the R key (or mouse click on the button):
      - Single tap: press and release R within LONG_PRESS_MS, no second tap within DOUBLE_TAP_MS
      - Double tap: two taps within DOUBLE_TAP_MS of each other
      - Long press: hold R (or mouse button) for >= LONG_PRESS_MS

    Keyboard detection uses a 50ms polling timer to avoid macOS key-repeat
    interference with release detection.
*/
class MainButton : public juce::Component,
                   public juce::KeyListener,
                   public juce::Timer
{
public:
    MainButton();

    void paint (juce::Graphics& g) override;
    void resized() override;

    // Mouse gesture support (tap + long press)
    void mouseDown (const juce::MouseEvent& event) override;
    void mouseUp (const juce::MouseEvent& event) override;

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
    void handleQuickRelease();  // shared tap/double-tap logic for key and mouse

    LoopState displayState = LoopState::Empty;

    // Keyboard gesture state
    int64_t keyDownTime = 0;
    int64_t lastTapTime = 0;
    bool isKeyHeld = false;
    bool keyLongPressFired = false;

    // Mouse gesture state
    int64_t mouseDownTime = 0;
    bool isMouseHeld = false;
    bool mouseLongPressFired = false;

    enum class TimerMode { None, KeyHeldPoll, MouseHeldPoll, DoubleTapWait };
    TimerMode timerMode = TimerMode::None;

    static constexpr int LONG_PRESS_MS  = 500;
    static constexpr int DOUBLE_TAP_MS  = 350;
    static constexpr int POLL_INTERVAL_MS = 50;

    juce::Colour getButtonColour() const;
    juce::String getButtonLabel() const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainButton)
};
