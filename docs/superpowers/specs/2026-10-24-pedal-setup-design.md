# Pedal Setup page (MIDI learn) - design

Module M3, branch `mod/pedal-setup`. Replaces the hardcoded CC 32+N mapping with a user-editable,
persisted `PedalLayout`. Builds on the act-on-press recognizer (see
`2026-09-10-midi-pedal-control-design.md`) and RC sync (`PedalDoubleTapPlan` unchanged).

## Model (`Source/Midi/PedalLayout.*`, `PedalActions.h`)
- `PedalLayout`: 1-8 buttons. Button = learned binding (CC / Note / Program Change, number, channel),
  behaviour (Momentary / SinglePerPress / LatchingToggle), action per gesture (Tap / Hold / DoubleTap).
- Dispatch: Momentary uses value >0 = down, 0 = up. SinglePerPress and LatchingToggle treat every
  matching message as a complete press (synthetic release) - they dispatch identically; the difference is
  informational. Note-offs on single-press notes are ignored.
- Gestures: Tap and DoubleTap work from press timing, so they are offered for every behaviour. Hold needs
  a release, so only Momentary offers it (layout clears Hold on non-momentary buttons).
- Actions: track cycle (record/play/overdub), stop, clear (per track); undo, redo (active track); stop all,
  resume all; select next/prev track; reserved no-ops: next/prev tone, next/prev song, switch section,
  drums start/stop, tap tempo (labelled "coming soon"). Persisted by stable string names; unknown names
  load as "nothing", so newer layouts degrade safely.
- Default layout = old behaviour: 4 buttons, CC 32+N, ch 1, momentary, Tap = cycle track N, Hold = clear N,
  DoubleTap = stop N (with the existing revert-first-tap plan).
- DoubleTap-Stop reverts the first tap only when the same track's previous pedal action was a cycle tap;
  otherwise Stop is a plain stop.

## Learn (`PedalLearner`)
Press and hold ~1 s, release. First message locks the binding. Down/up pair = Momentary; Program Change or
note-on only = SinglePerPress; a lone CC after 3 s asks for a second press (127 then 0 = LatchingToggle,
same value = SinglePerPress). 10 s of silence fails; cancel and device-loss supported. Learning routes MIDI
away from the gesture path, so it can never fire looper actions.

## Wiring / threading
- Layout shared as immutable `shared_ptr<const PedalLayout>`, swapped with `atomic_store` on the message
  thread; MIDI thread `atomic_load`s a snapshot per message. A generation counter drops events queued under
  an older layout. Nothing runs on the audio thread.
- Persisted as JSON in the app `PropertiesFile` key `pedalLayout`; load failure falls back to default.
- UI: `PEDAL` button in the top strip opens a `PedalSetupWindow` (Play screen unchanged).

## Decisions (conservative, open to change)
- Duplicate bindings across buttons are refused at learn time.
- Raising the button count adds unbound buttons that do nothing until learned.
- A DoubleTap mapped to "nothing" falls back to the Tap action so a quick second press is not swallowed.
- Lone-message CC with no second press = SinglePerPress (dispatches the same as latching).
- A lone CC after 3 s asks for extra presses: a late release (0) needs one more press; a release after it means a slow-held Momentary, no release means LatchingToggle. Silence there fails (retry).
- Load validates: version must be 1, out-of-range tracks become "nothing", later duplicate bindings become unbound.
- Undo/redo/select act on the active track. Resume all resumes every stopped track.
- Out of scope: per-song overrides (layout is a plain value, so a song can later carry its own copy),
  placeholder action behaviour.
