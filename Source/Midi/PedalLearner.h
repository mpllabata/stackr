#pragma once

#include <optional>
#include <string>
#include <vector>

#include "PedalLayout.h"

/**
    PedalLearner - pure state machine behind the Pedal Setup "Learn" button.
    Infers a button's binding AND behaviour from a short window of raw MIDI.

    Protocol shown to the user:
      1. "Press and hold the button for about a second, then release."
         The first message locks the binding (type, number, channel); messages
         for anything else are ignored. Then:
           - Program Change                       -> SinglePerPress (no release exists)
           - CC/Note value >0 followed by 0 (a down/up pair within CAPTURE_WINDOW_MS)
                                                  -> Momentary
           - Note-on only, no note-off            -> SinglePerPress
           - Lone CC message (nothing more after CAPTURE_WINDOW_MS)
                                                  -> ambiguous: step 2
      2. ConfirmPress (lone CC), three sub-steps:
           0. extra message with the same value -> SinglePerPress. A value of 0 is
              ambiguous (late release of a slow-held momentary button, or the 2nd
              press of a latching one) -> step 1. Silence -> SinglePerPress.
           1. "press once more": a value >0 -> step 2.
           2. a release (0) within RELEASE_WINDOW_MS -> Momentary (a slow hold);
              none -> LatchingToggle (alternating, no release in between).
           Silence in step 1 fails the attempt (retry).
      Nothing at all within NO_MESSAGE_TIMEOUT_MS fails the attempt.

    A down->up pair is Momentary however slowly the button is held.

    No MIDI, no clocks: the owner feeds raw messages (with arrival timestamps) and
    calls tick(now) periodically. Not thread-safe (message thread only). The
    learner never touches the looper; while it is active the controller routes
    MIDI here instead of to the gesture recognizers.
*/
class PedalLearner
{
public:
    enum class Phase { Idle, WaitingForPress, Capturing, ConfirmPress, Done, Failed };

    struct Result
    {
        PedalBinding binding;
        PedalBehaviour behaviour = PedalBehaviour::Momentary;
    };

    static constexpr int64_t NO_MESSAGE_TIMEOUT_MS = 10000;
    static constexpr int64_t CAPTURE_WINDOW_MS     = 3000;
    static constexpr int64_t CONFIRM_TIMEOUT_MS    = 6000;
    static constexpr int64_t RELEASE_WINDOW_MS     = 1500;

    void start (int64_t nowMs);
    void cancel();                              // -> Idle
    void abort (const std::string& reason);     // -> Failed (e.g. device unplugged)
    void feed (const PedalRawMessage& message); // uses message.timeMs
    void tick (int64_t nowMs);

    Phase phase() const noexcept { return currentPhase; }
    bool isActive() const noexcept
    {
        return currentPhase == Phase::WaitingForPress || currentPhase == Phase::Capturing
            || currentPhase == Phase::ConfirmPress;
    }
    std::optional<Result> result() const { return currentPhase == Phase::Done ? resultValue : std::nullopt; }
    const std::string& failureReason() const noexcept { return failure; }

    /** Text for the user in the current phase. */
    std::string prompt() const;

private:
    void finish (PedalBehaviour behaviour);
    bool sameKey (const PedalRawMessage& m) const noexcept;

    Phase currentPhase = Phase::Idle;
    int confirmStep = 0;   // ConfirmPress sub-step: 0 first extra press, 1 another press, 2 waiting for a release
    int64_t phaseStartMs = 0;
    PedalRawMessage first;
    std::optional<Result> resultValue;
    std::string failure;
};
