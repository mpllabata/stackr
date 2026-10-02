#include "PedalMidiParser.h"
#include "PedalConfig.h"

std::optional<PedalButtonEvent> parsePedalMidiMessage (const juce::MidiMessage& message)
{
    if (! message.isController())
        return std::nullopt;

    if (message.getChannel() != PedalConfig::MIDI_CHANNEL)
        return std::nullopt;

    const int buttonIndex = message.getControllerNumber() - PedalConfig::CC_BASE;
    if (buttonIndex < 0 || buttonIndex >= PedalConfig::NUM_BUTTONS)
        return std::nullopt;

    return PedalButtonEvent { buttonIndex, message.getControllerValue() > 0 };
}
