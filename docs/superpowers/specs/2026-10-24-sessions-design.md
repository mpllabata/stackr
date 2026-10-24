# M6 — Session save / load (design)

Branch `mod/sessions`. Format reference: `docs/session-format.md`.

## Goals
Save and reopen the four loops with their mixer state, master bar, RC-sync phase and section layout, without ever
glitching the audio thread. Stage-safe: nothing starts playing by itself, nothing is replaced without a chance to cancel.

## Modules (`Source/Session/`)
- **SessionModel** - pure struct + JSON (de)serialisation with graceful degradation. Unit tested.
- **SessionIO** - bundle folder, 32-bit float WAV read/write, `resampleLoop`, atomic folder swap. No engine/UI; background-thread safe.
- **SessionController** - message-thread orchestration (New/Open/Save/Save As, dirty tracking, quit gate, reopen-last).
  Talks to `MainComponent` via a `Host` struct of callbacks (clear all, apply loaded state, notices, title).
- **LoopEngine** additions: `captureForSave`, `installLoop`, `getContentRevision`, `getBufferCapacity`; `phaseOrigin` became a relaxed atomic.

## Threading
- **Save.** Message thread snapshots each track with `captureForSave`: allocate vectors first, then copy `loopBuf`/`undoBuf`
  under `bufferSwapLock` - the same pattern as undo/redo (the audio thread only `tryLock`s and keeps playing; it never waits).
  A just-closed loop gets its seam fades applied first (as `startOverdub` does) so the file equals what is heard. WAV encoding
  and the folder swap run on a one-thread `juce::ThreadPool`; completion hops back with `MessageManager::callAsync` guarded by
  a `WeakReference`. Cost on the message thread is one memcpy of the loops (a few ms for typical loops, tens of ms for 5-minute ones).
- **Load.** Worker decodes, validates and resamples. On the message thread: re-check the device rate, `clearAll`
  (every engine Empty), `installLoop` per track (copy under the lock into an Empty engine, then a release store of
  `Stopped`, position 0), apply mixer/master/sections. A block that was in flight during `clear()` may play stale
  samples once - the same exposure as the existing clear.
- No locks, allocation or I/O were added to `processBlock`; `phaseOrigin` reads there are relaxed atomic loads.

## Behaviour
- Loaded tracks are **Stopped**; Space/pedal resume rejoins the master timeline using the saved `phaseOrigin`
  (alignOnResume), so relative phase and multiples are preserved.
- The master track defines the clock, so `masterTrack` is saved; `setMasterLength` is called after install.
- Undo layer saved as `trackN-undo.wav` (cheap: the engine already keeps it) and restored with undo available.
- Unsaved changes: a signature of per-engine content revision, transient (Recording/Overdubbing) state, volumes, mute/solo, master and
  section layout is compared with the one captured at the last save/load/new (polled ~4 Hz). Title shows " *".
- New/Open/Quit with unsaved changes -> async Save / Don't Save / Cancel. Open/New with loops running (not dirty) -> async "Replace?" confirm.
  Quit is not blocked by running loops.
- Section layout from a session is applied for the session only (not written to the app settings).
- Last session path is remembered (`lastSessionPath` setting); on launch an async prompt offers to reopen it. Nothing loads without consent.

## Decisions (conservative, recorded)
- **Resample on load** rather than refuse (preferred by the brief); lengths keep exact master multiples; a notice is shown.
- **Refuse to save while a track is Recording** (loop not final). Overdubbing is allowed: the file holds the layers up to that moment.
- **Save never auto-overwrites a different bundle silently**: Save As uses the native replace confirmation.
- **Redo layer not saved**; **section current position / queued switch not saved** (come up on the first switching section).
- **toneId** is an opaque string; the host hooks `getToneId`/`applyToneId` are empty until the tones module wires them. The controller preserves a loaded `toneId` across re-saves.
- Folder bundles are plain folders (no macOS package UTI), so the open dialog selects the folder like any directory.

## Follow-ups (not done)
- Autosave / crash recovery snapshots; stem export; recent-sessions menu; macOS package UTI so Finder shows `.stackr` as one file;
  saving the pre-record multiplier UI choice (currently informational and derived); wiring the tones module.

## Tests
`Tests/SessionTests.cpp`: model round trip, unknown fields, too-new/invalid versions, clamping and unsafe file names, resampling accuracy,
bit-exact WAV bundle round trip, overwrite swap, rate-mismatch load, missing/corrupt/short WAVs, refusal cases.
`Tests/SessionEngineTests.cpp`: `captureForSave`/`installLoop` against a real `LoopEngine` (undo layer, Stopped state, refusal rules, playback after install).
