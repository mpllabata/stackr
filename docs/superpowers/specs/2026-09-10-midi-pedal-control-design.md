# MIDI Pedal Control — Design

**Status:** Approved in brainstorming, pending implementation plan.
**Date:** 2026-09-10

## Goal

Let the user's 4-button MIDI foot pedal control the 4 loop tracks hands-free:
tap to advance a track's record → play → overdub cycle, hold to delete it,
double-tap to stop it (pause, keep the recorded content). Built so a
different pedal-to-action mapping can be swapped in later without touching
the MIDI parsing or gesture-timing code.

## Hardware facts

Measured with the ad-hoc MIDI Pedal Reader page. The pedal is a plain
4-button momentary footswitch controller — no built-in tap/hold/double-tap
distinction, just Control Change press/release per button:

| Button | CC | Channel | Press | Release |
|---|---|---|---|---|
| 1 | 32 | 1 | value 127 | value 0 |
| 2 | 33 | 1 | value 127 | value 0 |
| 3 | 34 | 1 | value 127 | value 0 |
| 4 | 35 | 1 | value 127 | value 0 |

All gesture recognition (tap vs. hold vs. double-tap) has to happen in
Miggy Loops — the pedal itself only reports down/up.

## Non-goals (v1)

- Configurable mapping / remap UI
- Multiple simultaneous pedal devices
- Adjustable hold/double-tap thresholds via UI (constants for now)
- Alternate pedal schemes (only the one described below ships)
- Track-grouping / exclusivity rules (e.g. starting track 3 auto-pauses
  tracks 1 and 2) — this is an audio-engine-level concern, not a MIDI one;
  separate future spec
- Preset/tone cycling — depends on a presets system that doesn't exist in
  this codebase yet (separate NAM/amp-sim effort)

## Architecture

### Components

- **`Source/Midi/MidiPedalController.h/.cpp`** — new subsystem, alongside
  the existing `Source/Audio` and `Source/UI` split.
  - Implements `juce::MidiInputCallback`.
  - Auto-opens all available MIDI input devices (no device-picker UI in
    v1 — matches how the diagnostic reader worked, and the user has one
    pedal).
  - Owns four `PedalGestureRecognizer` instances, one per mapped button.
  - Exposes a `Listener` interface: `onPedalTap(int trackIndex)`,
    `onPedalHold(int trackIndex)`, `onPedalDoubleTap(int trackIndex)`.
- **`PedalGestureRecognizer`** — per-button `juce::Timer` subclass. Pure
  timing/state logic; knows nothing about MIDI or audio. Takes an
  injectable clock so it can be unit tested without real sleeps.
- **`PedalScheme`** — thin interface translating `(button index, gesture)`
  into a `PedalAction`. V1 ships exactly one implementation,
  `PerTrackScheme`, where every gesture on button N targets track N.
- **`MainComponent`** implements `MidiPedalController::Listener`, receives
  resolved gestures, and — via the active `PedalScheme` — turns them into
  calls on the existing `handleMainButtonTap(int)`, `clearTrack(int)`, and
  `LoopEngine::stop()` / `resume()`.

### Data flow

1. MIDI thread: `handleIncomingMidiMessage` extracts channel/CC/value
   cheaply, then `MessageManager::callAsync`s onto the message thread.
2. Message thread: the mapped CC resolves to a button index, forwarded to
   that button's `PedalGestureRecognizer::onPress()` / `onRelease()`.
3. The recognizer resolves press/release timing into Tap / Hold /
   DoubleTap (rule below) and invokes the corresponding `Listener`
   callback.
4. `MainComponent`, via the active `PedalScheme`, maps `(button, gesture)`
   to a concrete track action and calls the existing entry point.

## Threading / concurrency

`handleIncomingMidiMessage` fires on JUCE's MIDI thread. It does the
minimum there — grab three bytes — then hops to the message thread via
`MessageManager::callAsync`. Every other part of this feature (timers,
`LoopState` reads, calling into the loop engine) runs entirely on the
message thread, the same thread mouse and keyboard input already use.
Nothing here adds new contact with the audio thread, so the existing
concurrency contract (CODEMAP.md §5 — no allocation/locks/syscalls in
`processBlock`, cross-thread state only through atomics) is unaffected.

## Gesture recognition

Per button, on press: start a 600ms hold timer.

- If it fires while still held → fire **Hold** immediately; the eventual
  release is then ignored (already handled).
- If released first: check that track's current `LoopState`.
  - **Playing / Overdubbing** — hold the tap for a 250ms window to see if
    a second press arrives. A second press within the window → **DoubleTap**
    (cancels the pending single tap). No second press → ordinary **Tap**.
  - **Empty / Recording / Stopped** — fire **Tap** immediately, no delay.

Rationale: a tap and a double-tap only diverge in meaning while a track is
Playing or Overdubbing (there's nothing to "stop" otherwise). Scoping the
250ms disambiguation delay to only that state keeps the two
timing-critical taps — starting a recording and closing it into a loop —
completely latency-free, since those never need to wait and see.

## Wiring into existing code

Small, targeted refactor, no behavior change for existing input paths:

- `MainComponent::handleMainButtonTap()` (currently no-arg,
  `MainComponent.cpp:174`, operates on `activeTrack`) becomes a wrapper
  calling a new `handleMainButtonTap(int trackIndex)`. Existing mouse/
  keyboard call sites are untouched.
- `MainComponent::clearActiveTrack()` (`MainComponent.cpp:327`) becomes a
  wrapper around a new `clearTrack(int trackIndex)`.
- DoubleTap/stop calls `audioEngine.getLoopEngine(trackIndex).stop()`
  directly — the same per-track call the spacebar master-transport
  handler already makes (`MainComponent.cpp:292-304`). Resuming a stopped
  track is just an ordinary Tap, which `handleMainButtonTap` already
  handles via the existing `Stopped → resume()` transition — no new logic
  needed there.
- By default, a pedal press also calls `setActiveTrack(trackIndex)` first,
  so the on-screen selection follows the pedal — cheap visual confirmation
  of which track just responded. Easy to drop later if it's distracting.

## Mapping & config (v1 defaults)

- CC 32 / 33 / 34 / 35, channel 1 → track 0 / 1 / 2 / 3 (`PerTrackScheme`).
- Hold threshold: 600ms. Double-tap window: 250ms. Starting points, tuned
  by feel after real use.
- All of the above live as named constants in one place (a small
  `PedalConfig` struct), not scattered through the controller — so moving
  them into the existing `PropertiesFile` (`AudioEngine.cpp:60-66`, already
  used for `audioDeviceState`) later is a small change, not a rewrite.

## Extensibility

The `PedalScheme` seam exists specifically so a different mapping —
sketched during design but explicitly not built now — can be added later
without touching MIDI parsing or gesture timing. Example of what a second
scheme could look like: button 1 dedicated to record/stop/hold-delete on
one track; button 2 advances to the next track (optionally instant-record
on arrival); button 3 only selects a track up/down without changing
playback; button 4 cycles a preset/tone forward, hold to go back. None of
that is part of this design — it's the shape a future `PedalScheme`
implementation would take, selected via a settings choice once that's
worth building.

Track-grouping (some tracks playing together, others pausing each other)
is a separate, audio-engine-level feature, not a MIDI one. Because pedal
actions already funnel through the same entry points mouse and keyboard
use (`handleMainButtonTap`, `LoopEngine::stop/resume`), whenever
track-grouping rules get built centrally, pedal-triggered actions inherit
them automatically — no pedal-specific work required then or now.

## Error handling

- No pedal connected, or disconnected mid-session: `MidiPedalController`
  simply receives nothing; silent no-op, no crash.
- CC message on an unmapped number/channel: ignored.
- Hold (delete) or resume triggered on an already-empty track: relies on
  the existing `LoopEngine::clear()` / state-machine behavior already
  reachable via the Delete key today — no new edge case introduced.

## Testing

- `PedalGestureRecognizer` is pure timing/state logic with no audio-thread
  involvement, so it's unit-testable in isolation. Give it an injectable
  clock so tests simulate the 600ms/250ms windows without real sleeps,
  following the existing assert-based pattern in `Tests/LoopEngineTests.cpp`.
- Manual verification: use the MIDI Pedal Reader page to reconfirm the raw
  CC/channel mapping is unchanged, then real pedal-in-app testing against
  the acceptance gestures (tap/hold/double-tap on each of the 4 buttons).

## Open questions for implementation planning

- Confirm whether `AudioEngine`'s existing `AudioDeviceManager` (if any)
  already surfaces MIDI input devices, or whether `MidiPedalController`
  needs to enumerate `juce::MidiInput::getAvailableDevices()` and open
  them directly.
- Confirm `LoopEngine::clear()` is safe to call on an already-`Empty`
  track (expected to be, since the existing Delete-key path already
  allows this) — verify rather than assume during implementation.
