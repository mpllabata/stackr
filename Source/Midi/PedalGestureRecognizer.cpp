#include "PedalGestureRecognizer.h"

PedalGestureRecognizer::PedalGestureRecognizer (int64_t holdThresholdMsIn,
                                                int64_t doubleTapWindowMsIn)
    : holdThresholdMs (holdThresholdMsIn),
      doubleTapWindowMs (doubleTapWindowMsIn)
{
}

void PedalGestureRecognizer::reset()
{
    isDown = false;
    holdFired = false;
    lastPressCanPair = false;
}

void PedalGestureRecognizer::dispatch (PedalGesture gesture)
{
    if (onGesture)
        onGesture (gesture);
}

void PedalGestureRecognizer::onPress (int64_t nowMs)
{
    isDown = true;
    holdFired = false;
    pressStartMs = nowMs;

    if (lastPressCanPair && (nowMs - lastPressMs) <= doubleTapWindowMs)
    {
        // Second press in time: DoubleTap replaces the second Tap. Consume the
        // pairing so a third quick press is a fresh Tap.
        lastPressCanPair = false;
        dispatch (PedalGesture::DoubleTap);
        return;
    }

    lastPressCanPair = true;
    lastPressMs = nowMs;
    dispatch (PedalGesture::Tap);
}

void PedalGestureRecognizer::onRelease (int64_t)
{
    isDown = false;   // act-on-press: nothing to dispatch
}

void PedalGestureRecognizer::poll (int64_t nowMs, bool buttonStillDown)
{
    if (isDown && buttonStillDown && ! holdFired && (nowMs - pressStartMs) >= holdThresholdMs)
    {
        holdFired = true;
        lastPressCanPair = false;   // a Hold must not pair with the next press
        dispatch (PedalGesture::Hold);
    }
}
