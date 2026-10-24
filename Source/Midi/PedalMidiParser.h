#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <optional>

#include "PedalLayout.h"

/**
    Normalise a MIDI message into a PedalRawMessage. Handles Control Change,
    Note On/Off (note-on with velocity 0 counts as off) and Program Change;
    returns std::nullopt for everything else (clock, pitch bend, sysex, ...).

    timeMs is left at 0; the caller stamps arrival time.

    Pure function, no JUCE Timer/thread dependency -- safe to call from the
    MIDI callback thread. Matching a raw message to a button is
    PedalLayout::match.
*/
std::optional<PedalRawMessage> parsePedalMidiMessage (const juce::MidiMessage& message);
