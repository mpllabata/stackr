# Miggy Loops — NAM (Neural Amp Modeler) Integration Design

**Date:** 2026-09-01
**Status:** Approved design (brainstorm). Next: implementation plan for Gate 1.
**Scope:** Adds guitar amp/tone modeling to the input signal path via Neural Amp Modeler (`.nam`
files, sourced from TONE3000). Two-gate rollout: Gate 1 proves the RT-safe engine works with a
bare-bones loader UI; Gate 2 adds the real preset-selector UI.
**Read alongside:** `CODEMAP.md` §5 (concurrency contract — this feature must not break it),
the NAM integration proposal (not published) (original technical proposal this design formalizes and narrows).
**Project scope note:** `.planning/PROJECT.md`/ROADMAP.md currently describe v1 as "a pure looper
without effects processing," with MIDI/tone-shaping work implied for later phases. This feature is
a deliberate, explicit reorder — not a scope drift — decided directly with the project owner. The
Phase 3 real-audio verification checkpoint (03-03) remains outstanding and is independent of this
work.

---

## 1. Intent

Guitarist wants to record and hear an *amped* tone (via a neural amp model, not a real amp/pedal),
using free `.nam` captures from TONE3000. The tone is chosen at record time; once a track is
recorded, that take's tone is permanent (baked into the loop buffer as regular samples) regardless
of what model is loaded afterward. Different tracks can end up with different tones simply because
a different model was selected when each was recorded — there is only ever one live amp instance.

---

## 2. Signal chain & architecture (locked)

```
input ──> [NAM] ──> namBuffer ──┬──> loopEngines[0..3].processBlock(namBuffer, ...)
                                 └──> peak metering
```

- **One NAM instance, on the input, before all 4 `LoopEngine`s.** Not per-track. Loop playback is
  untouched — existing recorded layers are never re-amped when the model changes.
- Rejected alternative: per-track NAM (4 instances). Genuinely different product (retroactive
  re-amping of existing layers, 4× CPU). Not what the guitarist wants; not pursued.

### RT-safety handoff (extends the existing `AudioState` pattern — CODEMAP §5)

1. **Off the audio thread** (message thread, or a background thread for large WaveNet loads):
   - `get_dsp(path)` → `std::unique_ptr<nam::DSP>`
   - `Reset(currentSampleRate, currentBlockSize)`
   - `prewarm()` (burst of silence so the first real block doesn't spike)
2. Publish via a single `std::atomic<nam::DSP*>`, release-store.
3. **Audio thread**: acquire-load once per block, call `process()` on whatever it gets. Null
   pointer = bypass (pass `input` straight to `namBuffer` unmodified).
4. **Never `delete` on the audio thread.** Retired models go on a deferred-delete slot; the message
   thread drains it on a timer after confirming at least one audio callback has completed with the
   new pointer.
5. **Buffer/sample-rate changes**: `AudioEngine::audioDeviceAboutToStart` already re-`prepare()`s
   the 4 `loopEngines` on every device (re)start — the NAM instance gets the same treatment,
   re-`Reset()`d off the audio thread. NAM is bypassed until the new instance publishes.

### Data types

- `NAM_SAMPLE` is `double` by default; our buffers are `float`. Compile NAM with `NAM_SAMPLE=float`
  if the build option exists; otherwise maintain a preallocated (in `prepare()`, not the callback)
  conversion buffer sized to `maxBufferSize`. Zero allocation in the callback either way.
- `process()` takes `NAM_SAMPLE**` (channel pointers) — needs a stable, preallocated member array,
  not a stack-built one.

### Sample rate mismatch

NAM models declare an expected rate (commonly 48kHz). If the device runs at a different rate, the
model still runs but won't sound as captured. **Gate 1 handles this by displaying the mismatch in
the UI only** (reusing the `SetupStrip` readout pattern) — no resampling. User switches their
device's sample rate if they want it exact.

### CPU budget

WaveNet-class NAM models are the most expensive thing in the signal path — this is the risk to the
latency work already done (7.7ms round-trip at a 64-sample buffer).

- Default state is **bypassed**; NAM is opt-in per session, not on by default.
- Feed NAM's per-block cost into the existing glitch/`SetupStrip.flash()` indicator path so overload
  is visible the same way other glitches are.
- Verify at the small buffer sizes this app is tuned for (64 samples), not just at safe defaults.

---

## 3. Gate 1 — prove the engine works

Goal: one `.nam` file loads, processes audio correctly, sounds right, doesn't glitch, and can be
bypassed. No preset browsing.

**Build order:**

1. Vendor `NeuralAmpModelerCore` + `Eigen` as git submodules under `external/`, matching the
   existing `external/JUCE` pattern (`.gitmodules` entry, `add_subdirectory` in `CMakeLists.txt`).
   Get it compiling and linking with a null model — no audio-path changes yet.
2. `NamProcessor` class: owns the atomic pointer swap, off-thread load, deferred delete (item 2 in
   §2's handoff list). Testable in isolation, without any live audio.
3. Wire into `AudioEngine::audioDeviceIOCallbackWithContext` on the input, ahead of the 4
   `loopEngines`, behind a bypass flag (default **on**/bypassed).
4. Minimal UI, parked in the `SetupStrip` area (consistent with how device/buffer readouts already
   live there):
   - "Load .nam…" button — native `juce::FileChooser`, browse to any file on disk (TONE3000
     downloads land wherever the user saves them; no assumed folder in Gate 1)
   - Model name readout (or "No model loaded" / "Bypassed")
   - Bypass toggle
   - Sample-rate-mismatch notice (reuses existing amber-warning visual pattern from
     `LatencyDisplay`)
5. CPU/glitch wiring per §2.

**Gate 1 is done when:** a `.nam` file loads without blocking the audio thread, processes cleanly
at a 64-sample buffer with no audible glitches or CPU warnings, bypass toggling is click-free, and
device sample-rate/buffer-size changes don't crash or leave NAM in a bad state.

---

## 4. Gate 2 — the preset-selector UI

Goal: fast, on-the-fly tone switching without repeated file-picker dialogs. Only starts once Gate 1
is verified stable — same underlying atomic-swap mechanism, no new RT plumbing.

- App-managed models folder: `~/Music/Miggy Loops/NAM Models/` (mirrors how a guitarist already
  thinks about TONE3000 downloads — drop files in, they show up).
- Selector UI scans that folder and presents a preset list/grid for quick switching, replacing the
  plain file-picker as the primary interaction (the file-picker can remain as a secondary
  "browse elsewhere" escape hatch).
- No new threading model — this is a UI layer over the same `NamProcessor` load/publish/retire path
  from Gate 1.
- Deferred out of Gate 2 unless requested later: IR loading, per-preset input gain compensation,
  favoriting/reordering presets.

---

## 5. Testing / verification

- `NamProcessor` handoff (load/publish/retire) is unit-testable without audio hardware — matches
  the existing project pattern of separating RT-safe mechanics from real-audio verification.
- Real-audio verification (does it actually sound right, does it glitch under sustained play at
  64-sample buffers) requires the human-in-the-loop checkpoint pattern already used for phases 2
  and 3 (`02-03`, `03-03`) — this is not something to claim done from code review alone.

---

## 6. Open items deferred, not blocking Gate 1

- Per-track NAM instances (rejected for now, see §2 — revisit only if the guitarist explicitly asks
  for independently-tonable tracks later).
- Resampling around sample-rate mismatch (Gate 1 just warns).
- IR loading, preset favoriting/reordering (Gate 2+).
