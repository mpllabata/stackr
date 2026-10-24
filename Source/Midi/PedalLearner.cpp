#include "PedalLearner.h"

void PedalLearner::start (int64_t nowMs)
{
    currentPhase = Phase::WaitingForPress;
    confirmStep = 0;
    phaseStartMs = nowMs;
    resultValue.reset();
    failure.clear();
}

void PedalLearner::cancel()
{
    currentPhase = Phase::Idle;
    resultValue.reset();
    failure.clear();
}

void PedalLearner::abort (const std::string& reason)
{
    if (! isActive())
        return;
    currentPhase = Phase::Failed;
    failure = reason;
}

bool PedalLearner::sameKey (const PedalRawMessage& m) const noexcept
{
    return m.type == first.type && m.number == first.number && m.channel == first.channel;
}

void PedalLearner::finish (PedalBehaviour behaviour)
{
    Result r;
    r.binding = { first.type, first.number, first.channel };
    r.behaviour = behaviour;
    resultValue = r;
    currentPhase = Phase::Done;
}

void PedalLearner::feed (const PedalRawMessage& m)
{
    switch (currentPhase)
    {
        case Phase::WaitingForPress:
        {
            if (m.type == PedalMsgType::Note && m.value == 0)
                return;   // stray note-off before any note-on

            first = m;
            if (m.type == PedalMsgType::ProgramChange)
            {
                finish (PedalBehaviour::SinglePerPress);
                return;
            }
            currentPhase = Phase::Capturing;
            phaseStartMs = m.timeMs;
            return;
        }

        case Phase::Capturing:
        {
            if (! sameKey (m))
                return;
            // Down then up within the window = a momentary button.
            if (first.value > 0 && m.value == 0)
                finish (PedalBehaviour::Momentary);
            return;
        }

        case Phase::ConfirmPress:
        {
            if (! sameKey (m))
                return;

            if (confirmStep == 0)
            {
                if (m.value == first.value)            // same value again: one message per press
                    finish (PedalBehaviour::SinglePerPress);
                else if (m.value == 0 && first.value > 0)
                {
                    // Either the late release of a slow-held momentary button, or the
                    // second press of a latching one. Needs one more press to tell.
                    confirmStep = 1;
                    phaseStartMs = m.timeMs;
                }
                else
                    finish (PedalBehaviour::SinglePerPress);
                return;
            }

            if (confirmStep == 1)
            {
                if (m.value > 0)                       // third press (or momentary's next press)
                {
                    confirmStep = 2;
                    phaseStartMs = m.timeMs;
                }
                return;
            }

            // confirmStep == 2: a release (value 0) soon after means momentary.
            if (m.value == 0)
                finish (PedalBehaviour::Momentary);
            return;
        }

        case Phase::Idle: case Phase::Done: case Phase::Failed:
            return;
    }
}

void PedalLearner::tick (int64_t nowMs)
{
    switch (currentPhase)
    {
        case Phase::WaitingForPress:
            if (nowMs - phaseStartMs >= NO_MESSAGE_TIMEOUT_MS)
            {
                currentPhase = Phase::Failed;
                failure = "No MIDI message received. Check the pedal is connected and try again.";
            }
            break;

        case Phase::Capturing:
            if (nowMs - phaseStartMs >= CAPTURE_WINDOW_MS)
            {
                if (first.type == PedalMsgType::Note)
                    finish (PedalBehaviour::SinglePerPress);   // note-on, never a note-off
                else
                {
                    currentPhase = Phase::ConfirmPress;        // lone CC: momentary or latching?
                    confirmStep = 0;
                    phaseStartMs = nowMs;
                }
            }
            break;

        case Phase::ConfirmPress:
            if (confirmStep == 2)
            {
                // Pressed again and no release followed: values alternate, no release = latching.
                if (nowMs - phaseStartMs >= RELEASE_WINDOW_MS)
                    finish (PedalBehaviour::LatchingToggle);
            }
            else if (nowMs - phaseStartMs >= CONFIRM_TIMEOUT_MS)
            {
                if (confirmStep == 0)
                    finish (PedalBehaviour::SinglePerPress);
                else
                {
                    currentPhase = Phase::Failed;
                    failure = "Couldn't tell how this button behaves. Please try again.";
                }
            }
            break;

        case Phase::Idle: case Phase::Done: case Phase::Failed:
            break;
    }
}

std::string PedalLearner::prompt() const
{
    switch (currentPhase)
    {
        case Phase::Idle:            return "";
        case Phase::WaitingForPress: return "Press and hold the pedal button for about a second, then release.";
        case Phase::Capturing:       return "Got it - keep holding, then release...";
        case Phase::ConfirmPress:
            if (confirmStep == 0) return "Release the button, then press the same button once more.";
            if (confirmStep == 1) return "Once more: press the button and release it.";
            return "Checking...";
        case Phase::Done:            return "Learned.";
        case Phase::Failed:          return failure;
    }
    return "";
}
