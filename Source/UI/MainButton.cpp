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
// Keyboard: keyPressed fires on initial press AND every key repeat. Fire the
// loop action on the first key-down only, then poll release to re-arm.
bool MainButton::keyPressed (const juce::KeyPress& key, juce::Component* /*originatingComponent*/)
{
    auto kc = key.getKeyCode();
    if (kc == 'r' || kc == 'R')
    {
        if (! isKeyHeld)
        {
            isKeyHeld = true;

            if (onSingleTap)
                onSingleTap();

            timerMode = TimerMode::KeyReleasePoll;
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
// Mouse: same timing as the keyboard path -- button-down is the loop event.
void MainButton::mouseDown (const juce::MouseEvent& /*event*/)
{
    if (onSingleTap)
        onSingleTap();
}

void MainButton::mouseUp (const juce::MouseEvent& /*event*/)
{
}

//==============================================================================
void MainButton::timerCallback()
{
    if (timerMode == TimerMode::KeyReleasePoll)
    {
        // Poll whether R is still physically held
        bool stillDown = juce::KeyPress::isKeyCurrentlyDown ('r')
                      || juce::KeyPress::isKeyCurrentlyDown ('R');

        if (! stillDown)
        {
            stopTimer();
            isKeyHeld = false;
            timerMode = TimerMode::None;
        }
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
