#pragma once

#include <cstdint>

/**
    PedalConfig - every tunable constant for MIDI pedal control, in one
    place. Hardcoded for v1 (see
    docs/superpowers/specs/2026-09-10-midi-pedal-control-design.md); moving
    these into AudioEngine's existing PropertiesFile later (for a remap UI)
    only touches this file's producer, not its consumers.
*/
struct PedalConfig
{
    /** Number of physical pedal buttons this app listens for. */
    static constexpr int NUM_BUTTONS = 4;

    /** MIDI channel the pedal sends on (1-16, matches juce::MidiMessage::getChannel()). */
    static constexpr int MIDI_CHANNEL = 1;

    /** Button N sends Control Change number (CC_BASE + N). */
    static constexpr int CC_BASE = 32;

    /** How long a press must be held to resolve as Hold instead of Tap. */
    static constexpr int64_t HOLD_THRESHOLD_MS = 600;

    /** Act-on-press: every press fires Tap immediately. A second press whose
        PRESS-TO-PRESS interval (measured at MIDI arrival) is within this window
        fires DoubleTap instead of a second Tap. Comfortable for a foot double
        stomp without making two deliberate taps (e.g. overdub in, overdub out
        a beat later) read as a double. */
    static constexpr int64_t DOUBLE_TAP_WINDOW_MS = 300;

    /** Hold/clear poll rate. Only affects how late a Hold fires after
        HOLD_THRESHOLD_MS (<= 10 ms at 100 Hz); taps are never polled. */
    static constexpr int POLL_HZ = 100;
};
