#pragma once

#include <cstdint>

/**
    PedalConfig - timing constants for MIDI pedal control, plus the values of
    the DEFAULT layout (PedalLayout::makeDefault: CC 32+N on channel 1). The
    live button mapping is the user's PedalLayout (Pedal Setup page); see
    docs/superpowers/specs/2026-10-24-pedal-setup-design.md.
*/
struct PedalConfig
{
    /** Number of buttons in the DEFAULT layout. */
    static constexpr int NUM_BUTTONS = 4;

    /** Default layout: MIDI channel the pedal sends on (1-16, matches juce::MidiMessage::getChannel()). */
    static constexpr int MIDI_CHANNEL = 1;

    /** Default layout: button N sends Control Change number (CC_BASE + N). */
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
