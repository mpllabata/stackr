#include "PedalMidiParser.h"

#include <algorithm>

std::optional<PedalRawMessage> parsePedalMidiMessage (const juce::MidiMessage& message)
{
    PedalRawMessage m;
    m.channel = message.getChannel();
    if (m.channel < 1 || m.channel > 16)
        return std::nullopt;

    if (message.isController())
    {
        m.type = PedalMsgType::ControlChange;
        m.number = message.getControllerNumber();
        m.value = message.getControllerValue();
        return m;
    }

    if (message.isNoteOn())            // velocity > 0
    {
        m.type = PedalMsgType::Note;
        m.number = message.getNoteNumber();
        m.value = std::max (1, (int) message.getVelocity());
        return m;
    }

    if (message.isNoteOff())           // includes note-on with velocity 0
    {
        m.type = PedalMsgType::Note;
        m.number = message.getNoteNumber();
        m.value = 0;
        return m;
    }

    if (message.isProgramChange())
    {
        m.type = PedalMsgType::ProgramChange;
        m.number = message.getProgramChangeNumber();
        m.value = 127;
        return m;
    }

    return std::nullopt;
}
