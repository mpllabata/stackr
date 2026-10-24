# M2 — Boss RC-style loop sync (design)

Branch `mod/rc-sync`. Fixes the Timing gap in `.planning/FEATURE-VISION.md`: later loops had the
right length but started at the press, so their bar 1 was offset from the master's bar 1.

## Behaviour

- **First loop** (no master): unchanged. Free start, free stop, plays from sample 0.
- **Later loops** (a master loop exists): the first press does not start recording; it *arms* the
  track (`LoopState::Armed`, shown as "WAITING", button label "CANCEL", brass-yellow pulse). The
  audio thread flips to Recording at the exact master-boundary sample, in the middle of a block if
  need be.
- **Press while armed** cancels the arm (back to Empty). If the audio thread already started
  recording in that instant, the press is treated as the stop it now is.
- **Stop** uses the existing `stopRecordingQuantized` rule (< 25 % of the master past a multiple
  snaps down, else up), so the loop ends on a master boundary.
- **Playback after stop** continues on the master timeline instead of restarting at 0: the audio
  thread sets the playhead to `recordedSamples % loopLength` (snap-down: a few ms into the loop;
  snap-up: the silent tail still plays out). So the loop's bar 1 always lines up with the master's.
- **Resume** of a stopped track (`ResetToStart`, the only mode the app uses) rejoins the master
  timeline at `clock % loopLength` rather than sample 0. Resuming everything with Space restarts
  all tracks together from the top (see "Master clock").
- Double-tap on an Empty track whose first tap armed it clears it (same as cancelling a recording).

## Master clock

`AudioEngine` owns an audio-thread-only sample clock (`rtClock`). It runs while any track is
Playing/Overdubbing/Recording and is parked at 0 otherwise (Armed does not count). When the master
length is published (`setMasterLength`, message thread) the clock syncs to the master track's
`playbackPos`, so `clock % masterLength` equals the master loop's playhead. A per-block
`MasterTimeline {masterLength, clock, running, compensationSamples}` snapshot goes to every
`LoopEngine::processBlock`. All math lives in `Source/Audio/RcSync.h` (pure, unit-tested).

## Decisions

1. **New `LoopState::Armed = 5`** (every switch updated; `Theme::stateArmed` already existed).
2. **Latency compensation.** The engine did not actually compensate recordings; only an estimate was
   displayed. A queued start is delayed by the round-trip latency (loopback measurement if taken,
   else the device estimate; capped at 40 ms) so notes the player hears on the beat land on the
   beat. Tone-chain latency is not included yet (follow-up).
3. **Early-press grace.** A press up to 80 ms *after* a boundary starts at that boundary, backfilled
   from a 200 ms raw-input ring kept per track while Empty/Armed (pre-allocated in `prepare()`;
   one memcpy per block). Not enough history -> wait for the next boundary. The grace is measured
   at the first block that sees the arm, so message-thread latency (a few ms) is absorbed by it.
4. **Nothing playing** (all tracks stopped, master still defined): the start is immediate; the
   timeline restarts from that moment.
5. **Cancel race** is resolved with compare-exchange on `loopState` on both sides (Armed->Empty /
   Armed->Recording); `loopState` keeps acquire/release.
6. **Resume while others play** joins at the running clock (phase-aligned, may start mid-loop, like
   un-muting). `StopBehavior::ResumeFromPosition` (unused by the app) is not re-aligned.
7. 2x/4x loops are aligned to the master *bar*; which master cycle they restart in after a resume is
   `clock % loopLength`, not remembered from before the stop.

## Real-time notes

No allocation/locks/logging in the new audio path. New cross-thread state: `TrackState::armSerial`,
`alignAfterRecord`, `alignOnResume` (release/acquire, consumed once the state is Playing), and
`AudioEngine::masterLength/masterTrack`.

## Follow-ups

- Include tone-chain latency in the compensation.
- Verify the compensation sign/size by ear and with the loopback MEASURE tool; add a UI toggle if needed.
- Visual countdown to the boundary while armed (progress of the master loop).
- Sections / drum tempo grid will reuse `MasterTimeline`.
