#include "PedalGestureRecognizer.h"

PedalGestureRecognizer::PedalGestureRecognizer (int64_t holdThresholdMsIn,
                                                int64_t doubleTapWindowMsIn,
                                                StateQuery shouldDisambiguateIn)
    : holdThresholdMs (holdThresholdMsIn),
      doubleTapWindowMs (doubleTapWindowMsIn),
      shouldDisambiguate (std::move (shouldDisambiguateIn))
{
}

void PedalGestureRecognizer::reset()
{
    phase = Phase::Idle;
    holdFired = false;
    suppressNextRelease = false;
}

void PedalGestureRecognizer::dispatch (PedalGesture gesture)
{
    if (onGesture)
        onGesture (gesture);
}

void PedalGestureRecognizer::onPress (int64_t nowMs)
{
    if (phase == Phase::AwaitingSecondPress)
    {
        if ((nowMs - firstReleaseMs) <= doubleTapWindowMs)
        {
            // Second press arrived in time: this is a double-tap, resolved now
            // (on press-down) for responsiveness rather than waiting for release.
            phase = Phase::Down;
            pressStartMs = nowMs;
            holdFired = false;
            suppressNextRelease = true;
            dispatch (PedalGesture::DoubleTap);
            return;
        }

        // The double-tap window already expired (poll() hasn't run since --
        // e.g. a message-thread stall) -- flush the tap that was waiting
        // before starting this new press, so it isn't silently dropped.
        dispatch (PedalGesture::Tap);
    }

    phase = Phase::Down;
    pressStartMs = nowMs;
    holdFired = false;
    suppressNextRelease = false;
}

void PedalGestureRecognizer::onRelease (int64_t nowMs)
{
    if (phase != Phase::Down)
        return; // stray release (e.g. after a window already expired), ignore

    if (holdFired)
    {
        phase = Phase::Idle;
        return; // already dispatched Hold from poll(); this release does nothing
    }

    if (suppressNextRelease)
    {
        phase = Phase::Idle;
        suppressNextRelease = false;
        return; // this release belongs to the press that already fired DoubleTap
    }

    if (shouldDisambiguate())
    {
        phase = Phase::AwaitingSecondPress;
        firstReleaseMs = nowMs;
    }
    else
    {
        phase = Phase::Idle;
        dispatch (PedalGesture::Tap);
    }
}

void PedalGestureRecognizer::poll (int64_t nowMs)
{
    if (phase == Phase::Down && ! holdFired && (nowMs - pressStartMs) >= holdThresholdMs)
    {
        holdFired = true;
        dispatch (PedalGesture::Hold);
    }
    else if (phase == Phase::AwaitingSecondPress
             && (nowMs - firstReleaseMs) > doubleTapWindowMs)
    {
        phase = Phase::Idle;
        dispatch (PedalGesture::Tap);
    }
}
