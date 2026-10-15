#pragma once

#include <cstdint>
#include <functional>

/**
    PedalGesture - the three gestures a single momentary footswitch button
    can produce, once PedalGestureRecognizer has disambiguated raw
    press/release timing.
*/
enum class PedalGesture
{
    Tap,
    Hold,
    DoubleTap
};

/**
    PedalGestureRecognizer - turns raw press/release events for ONE button
    into Tap / Hold / DoubleTap gestures, ACT-ON-PRESS (Boss RC style):

      - Every press dispatches Tap immediately (no waiting for release or for
        a possible second press).
      - A second press whose press-to-press interval is <= doubleTapWindowMs
        dispatches DoubleTap INSTEAD of a second Tap. The first Tap has
        already fired, so the owner must undo/adapt its effect (see
        MainComponent::onPedalDoubleTap). A third quick press starts afresh
        with a Tap.
      - A press held for >= holdThresholdMs dispatches Hold (from poll()). The
        press's Tap already fired; Hold is expected to be destructive (clear).
      - Release dispatches nothing; it only ends the press.

    Pure timing/state logic: no MIDI, no JUCE Timer, no wall-clock access.
    The owner supplies "now" (milliseconds, any monotonic origin, ideally taken
    at MIDI arrival) to every call, and must call poll() periodically so a
    held press can resolve to Hold without a new event arriving.

    Not thread-safe. All methods must be called from the same thread
    (intended: the message thread).
*/
class PedalGestureRecognizer
{
public:
    using GestureCallback = std::function<void (PedalGesture)>;

    /**
        holdThresholdMs: how long a press must be held before Hold fires.
        doubleTapWindowMs: max press-to-press interval for DoubleTap.
    */
    PedalGestureRecognizer (int64_t holdThresholdMs, int64_t doubleTapWindowMs);

    void setGestureCallback (GestureCallback callback) { onGesture = std::move (callback); }

    /** Call when the pedal button goes down (fires Tap or DoubleTap now). */
    void onPress (int64_t nowMs);

    /** Call when the pedal button is released (dispatches nothing). */
    void onRelease (int64_t nowMs);

    /** Call periodically so a held press can resolve to Hold. buttonStillDown
        is the button's true physical state (known earlier than onRelease,
        which may be queued); Hold is suppressed once it is false. */
    void poll (int64_t nowMs, bool buttonStillDown = true);

    /** Drop any in-flight press and forget the last tap without dispatching
        anything (e.g. the pedal vanished mid-hold, so no release will arrive). */
    void reset();

private:
    void dispatch (PedalGesture gesture);

    int64_t holdThresholdMs;
    int64_t doubleTapWindowMs;
    GestureCallback onGesture;

    bool isDown = false;
    bool holdFired = false;
    int64_t pressStartMs = 0;
    bool lastPressCanPair = false;   // last press fired a plain Tap and no Hold/reset since
    int64_t lastPressMs = 0;
};
