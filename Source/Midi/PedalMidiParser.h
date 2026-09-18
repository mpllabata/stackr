#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <optional>

/**
    PedalButtonEvent - a raw press/release event for one mapped pedal
    button, extracted from an incoming MIDI Control Change message.
*/
struct PedalButtonEvent
{
    int buttonIndex;
    bool isDown;
};

/**
    Parse an incoming MIDI message into a PedalButtonEvent, using the
    channel/CC mapping in PedalConfig. Returns std::nullopt for anything
    that isn't a Control Change on the configured channel/CC range (other
    message types, other channels, unmapped CC numbers).

    Pure function, no JUCE Timer/thread dependency -- safe to call from
    any thread, including the MIDI callback thread.
*/
std::optional<PedalButtonEvent> parsePedalMidiMessage (const juce::MidiMessage& message);
