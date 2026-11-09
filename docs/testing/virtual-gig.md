# Virtual gig — automated end-to-end tests

`VirtualGigTests` plays a whole gig through the **real** `AudioEngine` (4 `LoopEngine`s, RC-sync master clock,
groups, tempo/metronome/count-in, `InputPluginChain` with a fake plugin) offline at 48 kHz, feeds it a synthetic
guitar, drives it with the same pedal/keyboard logic the app uses, and runs checkers on every rendered block.
It exists because hardware time is scarce: it catches clicks, dropouts, timing drift and stuck states without a guitar.

## Run

```bash
cmake -B build -G Xcode                       # after adding files
cmake --build build --config Debug --target VirtualGigTests -- -jobs 4
cd build
ctest -C Debug -R VirtualGig --output-on-failure      # every scenario (one ctest case each; add -j4 to go faster)
./Debug/VirtualGigTests --list                        # scenario names
./Debug/VirtualGigTests rc_sync_early_late_1x_2x_3x   # one scenario, full log
```

Whole suite: ~30 s serial, ~15 s with `-j4` (the 10-minute runs dominate). The target is built with `-O2` even in the Debug configuration (asserts stay live).

## Reading a failure

```
  FAIL [click] scenario=sweep_block_256 t=11568.0ms track=-: output jumps by 0.4977 in one sample (limit 0.2486) at +0 of a 256-sample block; sources=3
       last actions:  [7632 ms tap track 3 (was Empty)]  [11568 ms tap track 3 (was Recording)]
  wrote .../build/virtual-gig-failures/sweep_block_256_click_t11568ms_trkall.wav  (0.25 s before the failure, 0.25 s after)
```

* **scenario / time** — simulated time (ms from scenario start) of the block where the checker fired.
* **checker** — `click`, `dropout`, `output-mismatch`, `phase`, `stuck`, `level`, `click-in-recording`, `state`, `expect` (a scenario's own assertion), `session`, `tone`.
* **track** — 1-based track, `-` when the problem is in the mixed output.
* **last actions** — the last pedal/keyboard actions and group changes before the failure, with simulated times.
* **WAV** — 16-bit mono, 0.25 s before and 0.25 s after the failing block, in `build/virtual-gig-failures/` (relative to the directory you ran from; ctest runs in `build/`). Open it in any audio editor.
* The same scenario is exactly reproducible (seeded RNG, no wall-clock dependence except the tone-switch pacing); re-run it by name.
* Every scenario prints a `coverage:` line (how many blocks each checker really looked at) — if a number is 0 the checker was not exercising anything there.

## What is checked on every block

| Checker | What it flags |
|---|---|
| **click** | Sample-to-sample jump of the output larger than the synthetic guitar can produce (`Guitar::maxStep() x number of playing sources`). Covers loop seams, group changes, tone switches, steady playback. |
| **dropout / output-mismatch** | With only steady loops playing, the output must equal `sum(volume x loop[playhead]) + monitor x input` within 2e-3. Silence where loops should sound = `dropout`; anything else (wrong phase, wrong gain, glitch) = `output-mismatch`. Skipped for tone-chain scenarios (monitored signal is the plug-in output) and while the metronome is audible. |
| **phase** | (1) each playhead advances exactly the block size (mod its length) — drift/skip; (2) all steady tracks have the same CLOCK phase inside the master bar (playhead + `getPhaseOrigin()`); (3) every loop length is a multiple of the master length. Downbeat alignment of later loops is checked in the RC-sync scenarios by a marker note (loop onset sample vs the master's). |
| **stuck** | Armed longer than a master loop (or the count-in), Recording longer than a scenario allows, a group change queued longer than 8 master loops (Loop end = the live group's longest loop). `expectSettled()` also checks end states and that the controller's master length agrees with the engine. |
| **level** | NaN/inf, L != R, peak > 8. |
| **click-in-recording** | Goertzel energy at the metronome frequencies (1200/1800 Hz) inside every recorded loop. The synthetic guitar has no energy there. |

`checker_positive_controls` corrupts the output on purpose (step, silence, NaN, runaway gain, clicks in a buffer, 15 ms-late player) and
fails if a checker does **not** fire — green means the checkers can see.

## Scenarios

| ctest case | What it plays |
|---|---|
| `basic_record_overdub_undo_redo` | record, overdub, undo/redo (bit-exact), 2 more tracks, stop/resume all, hold-to-clear |
| `pedal_gestures` | double-tap on empty/playing/armed tracks, resume, cancel queued start |
| `rc_sync_early_late_1x_2x_3x`, `rc_sync_with_latency_compensation` | later loops with early / inside-grace / past-grace presses, 1x/2x/3x, early/late stops, marker-note downbeat alignment (0 and 10 ms round trip) |
| `long_loop_over_short_master_{early,ontime,late}` | F1: 1-bar master, track 2 = 16 bars of notes + 1 silent bar, stop 300 ms early / on time / 200 ms late: loop is exactly 17x, silent bar kept, playhead in phase |
| `count_in_first_loop` (+ `_odd_block`) | Set-tempo count-in, record starts on the exact downbeat sample, snap to bars, click audible but never recorded |
| `drums_count_in_first_loop` (+ `_odd_block`) | drums replace the click count-in, loop starts on their downbeat sample, snap to 2 bars, later loop, drums audible, tonal test kit (1200/1800 Hz) never found in a loop by the click-in-recording checker |
| `drums_locked_fills` | silent guitar: every output sample is a groove hit at its exact position across loop wraps, fill every 4 bars counted from the loop's bar 0, recorded loop exactly silent |
| `drums_tempo_lock` | BPM change refused while loops exist, drums keep the loops' bar, 3/4 groove refused against 4/4 loops, tempo + signature follow after clear-all |
| `drums_join_and_fill` | On-pedal start with loops playing lands on a master bar line, a fill requested mid-bar replaces the next bar |
| `groups_exclusive_switching`, `groups_rapid_toggle` | exclusive switching on the boundary with fades, queue-and-record, re-queue mid-fade, switches faster than the fade |
| `groups_exclusive_{loop_end,next_bar,immediate}_{cut,fade,finish}` | the timing x outgoing-transition matrix (tempo grid for Next bar): 6 back-and-forth changes each, a cancelling second press, all checkers on |
| `groups_let_finish_unequal` | 1x + 3x tracks in the outgoing group with Let it finish: change at the longest loop's end, the others end on their own wraps |
| `groups_step_sequence` | auto-advance after 2 repeats, end of list = Stop, repeat counter, manual next/previous step overriding the countdown |
| `groups_double_tap_immediate` | pedal double-tap switches at once, single tap waits |
| `groups_record_inactive` | arm into an inactive group (playing group untouched, cancel leaves it alone), then record it: the change lands with the record start |
| `groups_handoff_{first_loop,first_loop_keyboard,overdub,later_loop_trim,later_loop_pad}`, `groups_free_sibling_hint` | F3: record pressed on track 2 (group B) while track 1 (group A) is RECORDING its first loop / overdubbing / recording a later loop (2.3x -> 2x, 2.7x -> 3x): the old loop closes at the press, A stopped, B recording from the press, stop = 2x master, downbeat on press + k x length, phase origin matches; pedal and keyboard entry points; A Free + B Exclusive: A keeps playing and the hint flag is set |
| `groups_instant_record_{alone,free_track,drums}` | F2, the user's case: track 1 loops in exclusive group A, record pressed on track 2 (group B) mid-loop: A stops within the fade, B live at once, recording starts at the press (10 ms comp, marker at loop start), stop 120 ms early = 2x master, downbeat lands on press + k x length; grid re-anchors only when alone (Free track / drums: boundaries and drum bars unmoved, Free track keeps playing) |
| `groups_instant_record_play_press_unchanged`, `groups_instant_record_off` | play presses still follow the group timing; setting off = old boundary-queued record |
| `groups_overdub_while_queued` | change queued during an overdub (Immediate promoted to loop end): layer not cut |
| `tone_switch_playback_overdub`, `tone_switch_quantized` | tone switch deferred while recording, during playback, during overdub, coalesced bursts, quantized to the loop boundary |
| `session_save_while_playing_then_load` | save (worker thread) while everything plays, refuse while recording, clear, open, bit-identical loops, resume in phase |
| `song_switch_arm_confirm` | pedal next-song arm / stale arm after loops changed / confirm / expiry, tone list applied, loops cleared |
| `device_restart_mid_gig` | `prepareForTesting` again during an overdub with a queued switch: everything resets, tone chain survives, gig continues |
| `sweep_block_{64,128,256,512,1024,97_odd,333_odd,jitter_256}` | the same compact gig at each callback size (jitter = random sizes <= prepared size) |
| `drift_10min_odd_block` | 4 synced loops playing for 10 simulated minutes, exact-output + phase checks the whole time |
| `stress_10min_seed1`, `stress_10min_seed2_odd` | 10 minutes of seeded random but valid pedal presses (taps, double-taps, holds, undo/redo, space, switch/step groups, tone next/prev) with all checkers on |
| `checker_positive_controls` | see above |
| `transitions_click_free` | undo/redo, stop/resume (space), late loop close, hold-to-clear while playing: all must be click-free |

## Adding a scenario

1. Write a function in `Tests/gig/VirtualGigTests.cpp` that builds a `GigRig r ("name", cfg)`, drives it, and ends with `return r.finish();`.
   * `r.run (ms)` / `r.runUntil (absMs)` advance simulated time (whole blocks); `r.at (ms, "label", fn)` schedules an action on the timeline.
   * `r.tap (button)`, `r.doubleTap (button)`, `r.hold (button)` are real footswitch gestures (through `PedalGestureRecognizer` and the default `PedalLayout`).
     Other entry points are on `r.ctl` (`spaceBar`, `undoActiveTrack`, `switchToGroup` / `stepGroups`, `clearAllTracks`, `onNextTone`, ...).
   * `r.guitar.setPhrase (id)` / `.silence()` / `.noise()` / `.pluck (freq, amp)` choose what is played; `r.guitarAt (sample, fn)` changes it at an exact input sample.
   * Tone chain: `GigConfig::tones = true` then `r.setupTones (n, quantize)`. Anything that blocks the message thread (tone switch, session save/load) goes through `r.onMessageThread (fn)`, which keeps rendering audio while `fn` runs.
   * Assertions: `r.expectState`, `r.expectNear`, `r.expectTrue`, `r.expectSettled`. The checkers run by themselves.
2. Add the name to `kScenarios` (bottom of the file) **and** to `VIRTUAL_GIG_SCENARIOS` in `CMakeLists.txt`. `cmake -B build -G Xcode`.
3. Keep it fast (well under 10 s wall); the engine renders ~100x real time.

## Click-free transitions (module M15)

Scenario `transitions_click_free` covers every user-initiated transition that used to step the output (undo/redo/cancel-overdub swaps,
stop/clear hard cuts, resume and off-the-bar loop close starting mid-waveform). They are now faded (`Source/Audio/Declick.h` + minimal hooks
in `LoopEngine`), and the click detector has no tolerance for them any more.

## What this does not cover (hardware only)

Real interface timing and jitter, driver glitches/xruns, actual latency measurement (`MEASURE`), Guitar Rig / real plug-in behaviour
(a fake gain plug-in stands in), MIDI hot-plug and real pedal debounce, the UI, and how any of it *sounds*.

## Fidelity note: `GigController` mirrors `MainComponent`

`MainComponent` interleaves its decision logic with ~40 widgets, so it could not be extracted into a testable controller without a large
refactor. `Tests/gig/GigController.h` is a line-for-line mirror of `handleMainButtonTap`, the pedal action handlers, the group/tempo helpers,
space-bar transport, session-apply and the functional half of `timerCallback`. Everything it *calls* is the real code (engine, `GroupControl`,
`TempoControl`, `PedalGestureRecognizer`, `PedalLayout`, `PedalDoubleTapPlan`, `ToneSwitcher`, `SongController`, `SessionIO`). If you change one of those
`MainComponent` functions, change the mirror too (the header lists them).
