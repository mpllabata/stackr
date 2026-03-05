#include "MainButton.h"

//==============================================================================
MainButton::MainButton()
{
    setWantsKeyboardFocus (false); // key events come via KeyListener from parent
}

//==============================================================================
void MainButton::setLoopState (LoopState state)
{
    displayState = state;
    repaint();
}

//==============================================================================
// Keyboard: keyPressed fires on initial press AND every key repeat.
// We use this as the reliable trigger for "R is being pressed" and start
// a polling timer to detect long-press and release (since keyStateChanged
// release events are unreliable with macOS key repeat).
bool MainButton::keyPressed (const juce::KeyPress& key, juce::Component* /*originatingComponent*/)
{
    auto kc = key.getKeyCode();
    if (kc == 'r' || kc == 'R')
    {
        if (! isKeyHeld)
        {
            // First press — begin tracking
            isKeyHeld = true;
            keyDownTime = juce::Time::currentTimeMillis();
            keyLongPressFired = false;

            // Start polling at 50ms to detect hold duration + release
            timerMode = TimerMode::KeyHeldPoll;
            startTimer (POLL_INTERVAL_MS);
        }
        // Return true on all R events (initial + repeat) to suppress macOS bonk
        return true;
    }
    return false;
}

//==============================================================================
// keyStateChanged: MUST return false so that keyPressed is called afterwards.
// On macOS, JUCE calls keyStateChanged BEFORE keyPressed. If we return true
// here, keyPressed is never reached and gesture detection breaks.
bool MainButton::keyStateChanged (bool /*isKeyDown*/, juce::Component* /*originatingComponent*/)
{
    return false;
}

//==============================================================================
// Mouse: mouseDown starts hold tracking, mouseUp resolves the gesture.
// Mouse events are reliable on macOS (unlike keyboard release), so no polling needed.
void MainButton::mouseDown (const juce::MouseEvent& /*event*/)
{
    mouseDownTime = juce::Time::currentTimeMillis();
    isMouseHeld = true;
    mouseLongPressFired = false;

    // Start polling timer for mouse long-press detection
    // (only if keyboard isn't already being tracked)
    if (timerMode == TimerMode::None || timerMode == TimerMode::DoubleTapWait)
    {
        // If waiting for double-tap, cancel it — mouse click overrides
        if (timerMode == TimerMode::DoubleTapWait)
        {
            stopTimer();
            lastTapTime = 0;
        }
        timerMode = TimerMode::MouseHeldPoll;
        startTimer (POLL_INTERVAL_MS);
    }
}

void MainButton::mouseUp (const juce::MouseEvent& /*event*/)
{
    isMouseHeld = false;

    if (timerMode == TimerMode::MouseHeldPoll)
    {
        stopTimer();
        timerMode = TimerMode::None;
    }

    if (mouseLongPressFired)
    {
        mouseLongPressFired = false;
        return;  // already handled
    }

    // Quick click = single tap
    if (onSingleTap)
        onSingleTap();
}

//==============================================================================
void MainButton::timerCallback()
{
    if (timerMode == TimerMode::KeyHeldPoll)
    {
        // Poll whether R is still physically held
        bool stillDown = juce::KeyPress::isKeyCurrentlyDown ('r')
                      || juce::KeyPress::isKeyCurrentlyDown ('R');

        if (stillDown)
        {
            // Key still held — check for long-press threshold
            int64_t holdMs = juce::Time::currentTimeMillis() - keyDownTime;
            if (holdMs >= LONG_PRESS_MS && ! keyLongPressFired)
            {
                keyLongPressFired = true;
                if (onLongPress)
                    onLongPress();
            }
            // Keep polling
        }
        else
        {
            // Key released (detected by poll)
            stopTimer();
            isKeyHeld = false;
            timerMode = TimerMode::None;

            if (keyLongPressFired)
                return;  // long press already handled

            // Quick tap — run shared tap/double-tap logic
            handleQuickRelease();
        }
    }
    else if (timerMode == TimerMode::MouseHeldPoll)
    {
        // Check for mouse long-press threshold
        if (isMouseHeld)
        {
            int64_t holdMs = juce::Time::currentTimeMillis() - mouseDownTime;
            if (holdMs >= LONG_PRESS_MS && ! mouseLongPressFired)
            {
                mouseLongPressFired = true;
                if (onLongPress)
                    onLongPress();
            }
        }
        // mouseUp handles stopping the timer
    }
    else if (timerMode == TimerMode::DoubleTapWait)
    {
        // No second tap arrived within the window — single tap confirmed
        stopTimer();
        timerMode = TimerMode::None;
        if (lastTapTime > 0)
        {
            lastTapTime = 0;
            if (onSingleTap)
                onSingleTap();
        }
    }
}

//==============================================================================
// Shared logic for when a quick tap ends (key released quickly).
// Handles single-tap vs double-tap detection.
void MainButton::handleQuickRelease()
{
    int64_t now = juce::Time::currentTimeMillis();

    if (lastTapTime > 0 && (now - lastTapTime) <= DOUBLE_TAP_MS)
    {
        // Second tap within window — double-tap detected
        lastTapTime = 0;
        if (onDoubleTap)
            onDoubleTap();
    }
    else
    {
        // First tap — wait for possible second tap
        lastTapTime = now;
        timerMode = TimerMode::DoubleTapWait;
        startTimer (DOUBLE_TAP_MS + 10);
    }
}

//==============================================================================
juce::Colour MainButton::getButtonColour() const
{
    switch (displayState)
    {
        case LoopState::Empty:       return juce::Colour (0xff0088cc); // cyan/blue
        case LoopState::Recording:   return juce::Colour (0xffdd2222); // red
        case LoopState::Playing:     return juce::Colour (0xff22aa22); // green
        case LoopState::Overdubbing: return juce::Colour (0xffdd8800); // amber
        case LoopState::Stopped:     return juce::Colour (0xff555555); // dim grey
        default:                     return juce::Colour (0xff555555);
    }
}

juce::String MainButton::getButtonLabel() const
{
    switch (displayState)
    {
        case LoopState::Empty:       return "REC";
        case LoopState::Recording:   return "PLAY";
        case LoopState::Playing:     return "OVERDUB";
        case LoopState::Overdubbing: return "PLAY";
        case LoopState::Stopped:     return "PLAY";
        default:                     return "REC";
    }
}

//==============================================================================
void MainButton::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat().reduced (4.0f);
    juce::Colour col = getButtonColour();

    // Outer glow/shadow effect
    g.setColour (col.withAlpha (0.3f));
    g.fillEllipse (bounds.expanded (4.0f));

    // Main circle fill
    g.setColour (col);
    g.fillEllipse (bounds);

    // Subtle inner highlight
    g.setColour (juce::Colours::white.withAlpha (0.15f));
    g.fillEllipse (bounds.reduced (4.0f, 4.0f).withY (bounds.getY() + 2.0f)
                       .withHeight (bounds.getHeight() * 0.4f));

    // Button label text
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    g.drawText (getButtonLabel(), bounds.toNearestInt(), juce::Justification::centred, false);
}

//==============================================================================
void MainButton::resized() {}
