#include "MainButton.h"

//==============================================================================
MainButton::MainButton()
{
    setWantsKeyboardFocus (false); // key events come via keyStateChanged from parent
}

//==============================================================================
void MainButton::setLoopState (LoopState state)
{
    displayState = state;
    repaint();
}

//==============================================================================
bool MainButton::keyPressed (const juce::KeyPress& /*key*/, juce::Component* /*originatingComponent*/)
{
    return false; // handled in keyStateChanged
}

//==============================================================================
bool MainButton::keyStateChanged (bool /*isKeyDown*/, juce::Component* /*originatingComponent*/)
{
    bool rDown = juce::KeyPress::isKeyCurrentlyDown ('r')
              || juce::KeyPress::isKeyCurrentlyDown ('R');

    if (rDown && !isHeld)
    {
        // Key just pressed
        keyDownTime = juce::Time::currentTimeMillis();
        isHeld = true;
    }
    else if (!rDown && isHeld)
    {
        // Key just released
        isHeld = false;
        int64_t now = juce::Time::currentTimeMillis();
        int64_t holdMs = now - keyDownTime;

        if (holdMs >= LONG_PRESS_MS)
        {
            if (onLongPress)
                onLongPress();
        }
        else
        {
            // Check for double-tap
            if (lastTapTime > 0 && (now - lastTapTime) <= DOUBLE_TAP_MS)
            {
                // Double-tap detected
                lastTapTime = 0;
                stopTimer();
                if (onDoubleTap)
                    onDoubleTap();
            }
            else
            {
                // Possible single tap -- wait to see if a second tap comes
                lastTapTime = now;
                startTimer (DOUBLE_TAP_MS + 10);
            }
        }
    }

    return false; // don't consume key events globally
}

//==============================================================================
void MainButton::timerCallback()
{
    stopTimer();
    if (lastTapTime > 0)
    {
        lastTapTime = 0;
        if (onSingleTap)
            onSingleTap();
    }
}

//==============================================================================
void MainButton::mouseDown (const juce::MouseEvent& /*event*/)
{
    if (onSingleTap)
        onSingleTap();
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
