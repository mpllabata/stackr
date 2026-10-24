#include "PedalLearner.h"

void PedalLearner::start (int64_t nowMs)
{
    currentPhase = Phase::WaitingForPress;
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
            const bool alternates = m.value != first.value && (m.value == 0 || first.value == 0);
            finish (alternates ? PedalBehaviour::LatchingToggle : PedalBehaviour::SinglePerPress);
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
                    phaseStartMs = nowMs;
                }
            }
            break;

        case Phase::ConfirmPress:
            if (nowMs - phaseStartMs >= CONFIRM_TIMEOUT_MS)
                finish (PedalBehaviour::SinglePerPress);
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
        case Phase::ConfirmPress:    return "Now press the same button once more.";
        case Phase::Done:            return "Learned.";
        case Phase::Failed:          return failure;
    }
    return "";
}
