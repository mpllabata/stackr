# M8 — Tempo grid, metronome, count-in (design)

Branch `mod/tempo`. Roadmap Phase 4 (TRNS-02/05/06/07). Builds on M2 (RC sync master clock) and M3 (reserved
`TapTempo` pedal action).

## Model

`Source/Audio/TempoGrid.h/.cpp` (pure, tested in `Tests/TempoTests.cpp`):

- **GridShape** = a periodic beat lattice: `beatsPerPeriod` beats over `periodSamples` samples; beat k sits at
  `floor(k * period / beats)`, so a non-integer beat length never drifts. It is packed in ONE 64-bit atomic
  (`TempoControl::shape`) so the audio thread never sees a torn shape.
  - **Set tempo**: period = one bar = `round(60/bpm * beatsPerBar * sr)`, beats = beatsPerBar.
  - **Free** (today's behaviour): no grid until the first loop exists; then period = master loop length,
    beats = `bars * beatsPerBar`; BPM is derived (`bpmFromLoop`).
- **Drum hook**: a future drum clock only has to publish its own `GridShape` (and tell the audio thread where its
  position is). Nothing else in the module assumes the grid comes from a loop or the BPM field.
- **TempoState** (mode, bpm, beatsPerBar, countInBars 0/1/2, metronomeOn, clickLevel): self-contained, with
  `toJson/fromJson` (validating + clamping; malformed -> false, untouched). Persisted in the app settings under
  `tempoState`; sessions can embed the same JSON. Never stores the BPM of existing loops.
- **Time signature**: numerator only (2..7); the beat is a quarter note.

## Free mode

First loop = press-to-press as before. When it closes, bars-per-loop is inferred: candidates 1,2,4,..,64 bars, the
BPM nearest the 80-160 window wins (inside the window: nearest 120). The strip shows `N BARS` with `/2` and `x2`
chips that reinterpret the loop (BPM changes accordingly; the loop itself is untouched). No loop yet = no tempo, so
**no click in Free mode before the first loop** (silent, the strip shows `--`).

## Set-tempo mode

BPM by `-`/`+` (1 BPM), typing in the field (double-click), tap tempo (key `T`, pedal action `TapTempo`, TAP chip),
range 40-240, 0.1 resolution. Tap = average of the intervals of the last 4 taps; a gap over 2 s starts over.

First loop:
- **Stop snaps to whole bars**, rounded like later loops (`LoopEngine::quantizedMultiplier`: up to 25 % of a bar
  late snaps DOWN, otherwise rounds UP; the remainder of an up-rounded last bar is silence), 1..64 bars
  (`LoopEngine::stopRecordingToGrid`). The playhead continues from `recordedSamples % length`, computed by the audio
  thread from its own sample count (`TrackState::alignToRecorded`), so recording -> playback is one continuous
  stream and the click, which keeps running on the same lattice, stays phase-locked.
- **Start**: count-in 0 = starts on the press (beat 1 = the press; no waiting for a bar - conservative, a
  free-running click would otherwise make the first loop wait up to a bar). Count-in 1/2 = see below.
- Later loops: unchanged M2 behaviour (armed, start on the master boundary, any whole N x master up to the max loop length).

## Count-in (Set tempo, first loop only)

1. Message thread: `LoopEngine::armRecordingForCountIn()` (track -> Armed, `holdArm` = true: it waits and does not
   plan a start) then `TempoControl::requestCountIn(track, bars)`.
2. Audio thread, top of the next block: sees the request, sets `rtCountInRemaining = bars * barSamples`, clears
   `holdArm`, and passes `MasterTimeline::forcedStartIn = remaining` to the track; the Armed track counts down from
   the same block start and flips to Recording at exactly that sample (existing RC mechanics: block split inside
   `processBlock`). Engine and track therefore agree to the sample; there is no race between "armed" and "request seen".
3. Count-in clicks always sound (even with the metronome off); the downbeat click marks the start.
4. Any cancel (second press, STOP, clear, section switch) leaves the track neither Armed nor Recording; the engine
   notices at the top of the next block and drops the count-in. Press during count-in = cancel (Armed press rule).
5. Count-in is not used for later loops (they start on the master boundary as before) or in Free mode.

## Metronome click

`Source/Audio/Metronome.h/.cpp`: synthesised, no files. Two 35 ms decaying sine bursts (accent 1800 Hz for beat 1,
1200 Hz at 70 % for the others), rendered into preallocated buffers in `prepare()` (device start); `render()` only
schedules/copies. Click gain = `0.8 * level^2`. **Routed to the main output pair (channels 1-2) only.** "Click to
outputs 3-4" was NOT built (optional; adds UI and untestable routing).

The click is **added to the output buffers after every track has consumed the input** (`AudioEngine::renderClick`),
so it can never be recorded: the loop engines record `input`/tone-chain output, which the click never touches.
Verified end to end in `Tests/TempoEngineTests.cpp` (recorded loop == raw input sample for sample while the click plays).
Caveat: if the user physically loops output back into the input, or monitors on speakers into the guitar mic, the
click is acoustically recorded - not something software can fix.

Lattice position of sample 0 of each block (`renderClick`, first match wins):
1. count-in running -> `-(samples left)` (negative: beats counted back from the recording start);
2. master loop playing -> master clock (`rtClock`, shared with loop sync);
3. first loop recording (no master yet) -> that track's `recordPos` (beat 1 = recorded sample 0, with or without count-in);
4. otherwise a free-running idle clock, only while the metronome is on (restarts on beat 1 when enabled or when the
   grid changes).
When the master length is first published the clock is re-read from the master playhead AFTER that block
(`rtClockResync`), because a grid-snapped first loop starts at `recorded % length`, which the track publishes only
after it ran.

## UI (`Source/UI/TempoStrip.h`)

One 44 px strip under the tone strip: `[FREE|SET TEMPO] [-] bpm [+] [TAP] [4/4] [N BARS /2 x2 | COUNT-IN n] [CLICK] [level]`
and on the right `bar : beat` plus one dot per beat (beat 1 rust, others amber), `COUNT-IN` while counting in.
Chips for mode/BPM/tap/signature/count-in are dimmed while loops exist; pressing them shows a notice instead.
Keys: `T` tap, `M` metronome. Window is 44 px taller. Chips that don't fit are dropped (level, signature) on narrow windows.

## Decisions (conservative, stage-safe)

- Tempo is **locked while any loop exists** (mode, BPM, tap, signature, count-in). Tap while locked or in Free mode =
  ignored with a notice (no silent mode switch). Bars `/2 x2` in Free mode stays available.
- Default `countInBars = 1`, metronome off, level 0.6, mode Free (current behaviour out of the box).
- No "wait for the next bar" start without a count-in.
- Up-rounded first loops are padded with silence (RC-style "finish the bar" recording is a possible follow-up).
- Time-signature denominator is fixed at 4.

## Tests

`Tests/TempoTests.cpp`: bpm<->length, bar snapping, bars inference, shape packing, beat lattice across block
boundaries (incl. negative/count-in positions), click onsets sample-accurate over odd block sizes, tap averaging /
reset / clamp, JSON, LoopEngine hold/forcedStartIn. `Tests/TempoEngineTests.cpp` (real `AudioEngine` callback, no
device): count-in recording starts on the exact downbeat sample for three block sizes, click never in the recorded
buffer, first loop snaps to 3/2/1 bars, playhead continuity and click phase-lock after the master is published,
count-in cancel, Free mode silence.
