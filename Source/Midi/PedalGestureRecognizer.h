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
    into Tap / Hold / DoubleTap gestures.

    Pure timing/state logic: no MIDI, no JUCE Timer, no wall-clock access.
    The owner supplies "now" (milliseconds, any monotonic origin) to every
    call, and must call poll() periodically (e.g. from its own Timer) so
    pending hold/double-tap windows can resolve even without a new
    press/release event arriving.

    Not thread-safe. All methods must be called from the same thread
    (intended: the message thread).
*/
class PedalGestureRecognizer
{
public:
    using StateQuery = std::function<bool()>;
    using GestureCallback = std::function<void (PedalGesture)>;

    /**
        holdThresholdMs: how long a press must be held before it resolves
            to Hold instead of Tap.
        doubleTapWindowMs: after a short release, how long to wait for a
            second press before resolving to Tap instead of DoubleTap.
        shouldDisambiguate: called on release to decide whether a tap needs
            the double-tap disambiguation delay at all. Returning false
            makes every short press resolve to Tap immediately.
    */
    PedalGestureRecognizer (int64_t holdThresholdMs,
                            int64_t doubleTapWindowMs,
                            StateQuery shouldDisambiguate);

    void setGestureCallback (GestureCallback callback) { onGesture = std::move (callback); }

    /** Call when the pedal button goes down. */
    void onPress (int64_t nowMs);

    /** Call when the pedal button is released. */
    void onRelease (int64_t nowMs);

    /**
        Call periodically (e.g. every 30-60Hz timer tick) so a pending
        hold threshold or double-tap window can resolve without waiting
        for the next press/release event.
    */
    void poll (int64_t nowMs);

    /** Drop any in-flight press / pending tap without dispatching anything
        (e.g. the pedal vanished mid-hold, so no release will ever arrive). */
    void reset();

private:
    enum class Phase { Idle, Down, AwaitingSecondPress };

    void dispatch (PedalGesture gesture);

    int64_t holdThresholdMs;
    int64_t doubleTapWindowMs;
    StateQuery shouldDisambiguate;
    GestureCallback onGesture;

    Phase phase = Phase::Idle;
    int64_t pressStartMs = 0;
    int64_t firstReleaseMs = 0;
    bool holdFired = false;
    bool suppressNextRelease = false;
};
