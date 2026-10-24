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
      2. "Now press the same button once more." (ConfirmPress)
           - second CC value differs from the first and one is 0 (127 then 0)
                                                  -> LatchingToggle
           - same value again                     -> SinglePerPress
           - no second press within CONFIRM_TIMEOUT_MS -> SinglePerPress (conservative;
             both dispatch identically, only Hold availability is unaffected)
      Nothing at all within NO_MESSAGE_TIMEOUT_MS fails the attempt.

    Caveat: a momentary pedal held for longer than CAPTURE_WINDOW_MS is seen as a
    lone message and its late release as a "second press" (-> LatchingToggle); the
    user can simply Learn again and release sooner.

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
    int64_t phaseStartMs = 0;
    PedalRawMessage first;
    std::optional<Result> resultValue;
    std::string failure;
};
