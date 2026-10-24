# M5 — Tone snapshots + switching (design)

Branch `mod/tone-snapshots`. Builds on the tone chain (`InputPluginChain`), RC sync master clock (M2) and
the pedal layout (M3, `NextTone`/`PrevTone` were reserved no-ops).

## Model
- **Tone** (`Source/Tone/Tone.h`): `id` (Uuid), `name`, `bypassed`, `createdMs`, and an
  `InputPluginChain::Preset` (per slot: `PluginDescription` + `getStateInformation` blob). Captured with
  `InputPluginChain::savePreset()` via the strip's **Save tone** button (Guitar Rig's editor stays the
  place where the sound is dialled in).
- **ToneLibrary**: one file per tone, `~/Library/Application Support/Stackr/Tones/<uuid>.stackrtone`
  (XML `<STACKRTONE version id name bypassed created><TONECHAIN>...`; state blobs base64). Written
  atomically (`replaceWithText`). `loadAll()` skips unreadable/malformed files and returns their names;
  the strip shows "N tone file(s) skipped (unreadable): ...". Never fatal.
- **ToneList**: ordered ids + current index. This is the object a Song owns later; today there is one
  global list, persisted in app settings (`toneListState`). Next/prev/first return whether the position
  changed. **Decision (stage-safe): no wrap at the ends** (stomping Next on the last tone does nothing
  rather than jumping to tone 1); a "Wrap around" menu option exists, default off.
- **ToneSwitcher**: sequencing. The list index is the *requested* tone and moves instantly (UI + rapid
  taps); the switcher applies it one at a time, coalescing requests made during a switch (last wins,
  intermediate tones are never loaded). Backend interface (`ToneSwitchBackend`) is faked in tests.

## Switching (baseline, implemented)
`InputPluginChain::switchToPreset()`:
1. If the loaded plugins match the tone's slots (same count/order/identity, `canApplyInPlace`):
   mute ramp (10 ms) -> wait until the audio thread reports it has stopped running the graph
   (`graphIdle`) -> `setStateInformation` on each plugin (message thread) -> unmute ramp.
   The audio thread is never blocked and **never runs a plugin during its state change**: at gain 0 with
   target 0 it skips `graph.processBlock` entirely and publishes `graphIdle`.
2. Otherwise (different plugins / empty chain) it falls back to `loadPresetAsync` (re-instantiates; slow,
   seconds for Guitar Rig; same mute-swap-unmute).
Silent time = 10 ms down + state load + 10 ms up; measured per switch (`SwitchResult::silentMs`,
`getLastSwitchSilentMs()`, logged, shown in the status label tooltip). Test with a 30 ms fake plugin load
measured ~53 ms. The real number is dominated by Guitar Rig's `setStateInformation` and must be measured
on hardware (TESTING.md M5).

## Hardening (review fixes)
- Slow path pre-checks every plugin (`doesPluginStillExist`, blacklist) BEFORE tearing anything down; an unavailable
  tone fails synchronously and the old chain keeps playing. A part-way load failure rolls back to the previous chain
  (`SwitchResult::restored`); partial = failure. `onBeforeTeardown` lets the UI close the plugin editor before any
  node is destroyed. A superseded/abandoned load always calls `done` (`superseded`); the switcher also has a 20 s watchdog.
- In-place path: `graphIdle`/`graphBusy` handshake with release/acquire on `targetGain`; if idle cannot be confirmed
  (stalled audio thread, timeout) state is NOT touched and the switch fails with the gain restored. Idle grace scales
  with the block size. `reset()` is called on each plugin after its state is set (tail flush); this relies on the plugin
  honouring reset (hardware check). The tone's bypass flag is applied before the unmute.
- Quantize also fires when the boundary just wrapped (poll stall). Menu delete/toggle of the current tone re-applies the
  new current one; save/update are refused while a switch is in flight; duplicate tone ids get fresh ids on load.

## Quantize to loop boundary (implemented, default off)
Menu option "Switch on the loop boundary". `AudioEngine` publishes `masterSamplesToBoundary` each block
(-1 when no running master loop). The switcher fires when the boundary is within `max(12 ms, last
silent time)` so the new tone is audible *at* the boundary; a 5 ms timer polls while a request is pending.
No master loop -> switches immediately. Re-targeting while armed just changes the target.

## What a recording captures during a switch
The loops record the chain's post-tone output (unchanged). During a switch that signal fades to silence
over 10 ms, stays silent while the state loads, and fades back in. A loop being recorded or overdubbed
at that moment therefore contains that dip (a short gap) — the loop itself keeps running and is not
glitched or shifted. Existing loops are unaffected (already-recorded audio). For clean takes use quantize
and switch at the boundary, or switch between takes.

## Upgrade path (not implemented — design)
Standby instances for next/prev tone with a crossfade would remove the state-load gap. Constraints:
two extra Guitar Rig instances; an unprocessed (not in graph) instance costs ~0 CPU but a "warm" one
(needed so amps/reverb tails don't pop in) costs a full instance each. Plan: `StandbyPool` holding
preloaded `AudioPluginInstance`s with the neighbouring tones' state applied off the audio path; on
switch, add the standby node to the graph in parallel and run a 20–40 ms equal-power crossfade in
`processChunk` between two graph outputs (needs a second scratch buffer + second sub-graph output),
then retire the old node on the message thread. Ship as a setting defaulting **off**, only after
measuring GR7 CPU. Risk: GR7 and AUv3 instance memory, plugin-licence/instance limits.

## Decisions (conservative)
- No wrap; no standby; quantize off; tone stores the chain bypass flag and re-applies it on recall.
- Save tone requires a loaded plugin; names are free text (duplicates allowed, ids are unique).
- Restoring the app does not re-apply the current tone: the chain restores its last live state (which may
  have been tweaked after the tone was recalled); the list position is restored as-is.
- "Update tone" overwrites the current tone with the live sound; "Delete" removes the file and list entry.

## Tests
`Tests/ToneTests.cpp`: library round-trip + corrupt files, list navigation/edit/persistence, switcher
sequencing/coalescing/failure/quantize with a fake backend, and `switchToPreset` with a fake
`AudioPluginInstance` on a live audio thread (no overlap between `processBlock` and `setStateInformation`,
no gain discontinuity, state applied), plus the reload fallback.

## Integration fixes (M11)

- A switch is deferred (stays pending, status "queued - recording") while any track is Armed or Recording, and applies once the recording closes; the mute dip is therefore never captured at a loop start/end seam. Overdubbing does NOT defer: players switch tone to overdub a lead, and a ~15 ms dip inside an overdub layer is acceptable (also avoids landing on RC-sync boundaries).
- The settings write after a tone apply is debounced (2 s idle) instead of synchronous, so pedal events do not queue behind chain-state serialisation.
