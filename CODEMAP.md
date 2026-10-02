# Miggy Loops — Code Map

> **Purpose.** This is the canonical wiring reference for Miggy Loops. Any AI engine
> (Codex, Claude, Gemini, Kimi) or human touching this codebase should read this FIRST
> to understand how the pieces connect, what runs on which thread, and which invariants
> must never be broken. Keep it accurate: if you change wiring, update this file in the
> same change.
>
> **Last verified against source:** 2026-05-31 (commit `ece570a`). ~3,800 LOC across 24 files.

---

## 1. What this app is

Native **macOS guitar looper** built on **JUCE 8** (C++17, CMake). Plug a guitar in via an
audio interface; record/play/overdub loops on **4 fixed tracks** with per-track
volume/mute/solo, ultra-low-latency wet monitoring, and a single-button workflow.

- **v1 scope:** pure looper. No plugin hosting, no effects, no MIDI, no session save (all deferred).
- **Current status:** Phase 3 of 7. Audio backend + functional multi-track UI exist. The UI is a
  *functional placeholder*, not a designed product (Phase 6 "User Interface" has not started).
- **Planning lives in** `.planning/` (GSD/tri workflow). Source of truth for roadmap/status:
  `.planning/ROADMAP.md`, `.planning/STATE.md`, `.planning/PROJECT.md`, `.planning/REQUIREMENTS.md`.

---

## 2. Build & run

```bash
# Configure (Xcode generator — required; see decision log in STATE.md)
cmake -B build -G Xcode

# Build — use serial jobs (see build-service note below); -jobs 1 builds clean here
cmake --build build --config Debug -- -jobs 1

# Product bundle (ad-hoc signed with Hardened Runtime via POST_BUILD step):
#   build/MiggyLoops_artefacts/Debug/Miggy Loops.app
open "build/MiggyLoops_artefacts/Debug/Miggy Loops.app"
```

- JUCE is vendored as a git submodule at `external/JUCE` (see `.gitmodules`).
- Build config & module links: `CMakeLists.txt`. JUCE modules linked are listed there; note
  `juce_animation` is **available in the tree but NOT linked** (see §8 Danger Zones / opportunities).
- Code signing: ad-hoc only (`--sign "-"`). No Developer ID cert → **notarization is blocked**.
- ⚠️ **`build/` must be regenerated if the repo is moved** — the CMake cache hard-codes the source
  path. If `cmake -B build` errors about a path mismatch: `rm -rf build && cmake -B build -G Xcode`.
- ⚠️ **Xcode 26.3 build-service flakiness (this machine):** `cmake --build` may print
  `** BUILD FAILED **` during *post-link* phases (`Ld` DB lock, `RegisterWithLaunchServices`) even
  when compile+link+sign actually succeeded. **Trust the artifact, not the exit code:** a fresh
  timestamp on `build/MiggyLoops_artefacts/Debug/Miggy Loops.app/Contents/MacOS/Miggy Loops` +
  `codesign -dv` showing `adhoc,runtime` = success. **Reliable fix: build with serial jobs —
  `cmake --build build --config Debug -- -jobs 1`** — the crashes are parallel targets racing on the
  build database, so one job avoids them and gives a clean `** BUILD SUCCEEDED **`. (`-G Ninja` also
  works; signing is a generator-agnostic POST_BUILD step.) A real compile error is a `clang`
  diagnostic with file:line — distinguish it from the build-service crash.

**Unit tests.** `Tests/LoopEngineTests.cpp` is a standalone `assert()`-based executable exercising
`LoopEngine` directly (no JUCE app/GUI needed), wired via CMake's `enable_testing()`/`add_test()`:

```bash
cmake --build build --config Debug --target LoopEngineTests -- -jobs 1
./build/Debug/LoopEngineTests
```

- ⚠️ The `LoopEngineTests` target forces `-UNDEBUG` (see `CMakeLists.txt`) so its assertions stay
  live even in Release/RelWithDebInfo/MinSizeRel builds, which otherwise define `NDEBUG` and would
  compile every `assert()` out silently.

---

## 3. Architecture at a glance (ACTUAL, as built)

```
                          MESSAGE THREAD (JUCE)                 │   REAL-TIME AUDIO THREAD
                                                                │   (Core Audio IOProc)
  Main.cpp                                                      │
   └─ MiggyLoopsApplication → MainWindow → MainComponent        │
                                                                │
  MainComponent  (Timer @ 60fps, KeyListener)                   │
   ├─ owns AudioEngine ───────────────────────────────────────────┐
   ├─ UI widgets (see §4)                                       │  │
   ├─ keyPressed(): R/Delete/space/1-4/arrows/Cmd+Z → LoopEngine│  │
   └─ timerCallback(): polls atomics → pushes to widgets        │  │
                                                                │  │
  AudioEngine  (AudioIODeviceCallback, ChangeListener)          │  │
   ├─ AudioDeviceManager (device select, persistence)           │  │
   ├─ AudioState  (atomics: meters, latency, gains, device)  ◄──┼──┤ writes meters/latency
   ├─ TrackState[4]  (atomics: per-track state/pos/flags)    ◄──┼──┤ writes pos, reads vol/mute/solo
   └─ LoopEngine[4]  (one per track)                            │  │
        ├─ state transitions (startRecording, stop, …)  ◄───────┘  │  called from MSG thread
        └─ processBlock(input,out,…)  ───────────────────────────────► RT: record/play/overdub/mix
                                                                │
  ════════════════════════ LOCK-FREE BOUNDARY (atomics + SpinLock tryLock) ════════════════════════
```

**Control path:** UI thread calls `LoopEngine` state-transition methods **directly** (synchronous),
which flip atomics in `TrackState`. There is **no command queue**. The audio thread reads those
atomics each `processBlock`.

**State-out path:** audio thread writes atomics in `AudioState` / `TrackState`; the UI `Timer`
polls them at 60fps. There is **no triple buffer** — plain atomics only.

> ⚠️ This is a *deliberate simplification* of the design in `.planning/research/ARCHITECTURE.md`,
> which specifies an `AudioProcessorGraph` + per-track `AudioProcessor` nodes + SPSC command queues
> + triple-buffered state. The simpler design is fine for a v1 pure looper but will need revisiting
> before plugin hosting (v2). See §7 Divergences.

---

## 4. Module map

### Audio layer — `Source/Audio/`

| File | Role | Thread | Notes |
|------|------|--------|-------|
| `AudioEngine.h/.cpp` | Owns `AudioDeviceManager`, the IOProc callback, 4×`LoopEngine`, device persistence. Does the **4-track mix + solo/mute routing + input monitoring + peak metering** in `audioDeviceIOCallbackWithContext`. | IOProc = RT; rest = msg | `NUM_TRACKS = 4`. Scratch buffer pre-allocated in `audioDeviceAboutToStart` for muted/suppressed tracks (zero-alloc RT). Monitoring added exactly once per block (`monitorDone`). Solo overrides mute (Boss RC behavior). Detects device sample-rate changes while loops exist and raises `AudioState::sampleRateChanged` for UI cleanup. Also supports optional RT-safe loopback latency measurement via pre-existing output/input buffers and `AudioState` atomics. |
| `LoopEngine.h/.cpp` | Per-track loop **state machine** + RT `processBlock` (record/play/overdub) + undo/redo + waveform layer snapshots. | `processBlock` = RT; transitions = msg | Buffers pre-allocated in `prepare()` for `MAX_LOOP_MINUTES = 5`. `SpinLock` guards buffer swaps; RT uses `ScopedTryLockType` (never blocks). `layerSnapshots` is **message-thread-only**. |
| `TrackState.h` | Per-track atomic comms struct (vol/mute/solo in; state/pos/loopLen/flags out; pending-pos handoff). | shared | One per track. `loopState` uses acquire/release; everything else relaxed. |
| `AudioState.h` | Device/monitoring-level atomics (peak, gains, estimated latency, loopback latency measurement request/status/result, sample rate, `sampleRateChanged`, buffer size, device connected, glitch flag). | shared | All relaxed. `sampleRateChanged` is set by device callbacks and consumed by `MainComponent::timerCallback` via `exchange(false)` before clearing tracks on the message thread. |

**LoopEngine state machine:** `Empty → Recording → Playing ⇄ Overdubbing`, `Playing/Overdubbing → Stopped → (resume) Playing`, `any → Empty (clear)`.
Quantized multi-track recording: first track defines `masterLoopLength`; later tracks snap to
nearest multiple (1×–8×) via `stopRecordingQuantized`.

### UI layer — `Source/UI/` (all message-thread)

| File | Role | Notes |
|------|------|-------|
| `MainComponent.h/.cpp` | Top-level component. Owns `AudioEngine` + all widgets. 60fps `Timer` poll loop. Keyboard handling. Layout (hand-coded pixel math in `resized()`). | The hub — read this to see how everything is wired. Delete/Backspace clears the active track; Cmd+Shift+Backspace clears all. |
| `MainButton.h/.cpp` | Big circular loop control. Fires `onSingleTap` immediately on first **R key-down** or mouse-down, then polls keyboard release at 16ms only to re-arm after macOS key-repeat. | Renders state color/label. No double-tap or long-press gesture. |
| `TrackRowComponent.h/.cpp` | One track row = `LoopTrackComponent` + volume slider + mute/solo icon buttons + label + multiplier button. Active row gets cyan border. | Mute/Solo icons are hand-drawn `juce::Path` (speaker / headphone). Callbacks set by `MainComponent` → write `TrackState` atomics. |
| `LoopTrackComponent.h/.cpp` | Waveform/loop visualization: layered thumbnails (base 40% / overdub 75% opacity), progress bar, state-colored border, recording pulse, clear flash. | Uses `juce::AudioThumbnail`. **No live waveform during first recording** (red pulse only — design decision 02-02). |
| `GainKnob.h/.cpp` | Rotary slider bound to a `std::atomic<float>*` (input gain / monitor). | Writes target on drag (relaxed store). |
| `InputMeterComponent.h/.cpp` | VU-style vertical meter with smoothed decay + peak-hold. Green/yellow/red zones. | Fed by `setPeak()` from timer. |
| `DeviceSelector.h/.cpp` | Separate input + output device `ComboBox`es. `ChangeListener` auto-refresh. | No `AudioDeviceSelectorComponent` (decision 01-03). |
| `BufferSizeSelector.h/.cpp` | Buffer-size combo filtered to {32,64,128,256,512} ∩ device-supported. | |
| `LatencyDisplay.h` | Label for estimated latency plus optional measured loopback latency. | Estimate = (inLatency + bufferSize + outLatency)/sr. The `MEASURE` button arms an optional loopback test that emits a short pulse on output and reports the detected input return when the user has physically routed output to input. |
| `GlitchIndicator.h` | LED dot; flashes red ~200ms when CPU > 0.85 or `glitchDetected`. | |

### Entry point — `Source/`

| File | Role |
|------|------|
| `Main.cpp` | `JUCEApplication` + `DocumentWindow`. `moreThanOneInstanceAllowed()` returns **false** so a second app instance cannot also grab the audio device. |
| `MainComponent.*` | (listed above) |

---

## 5. The concurrency contract (DO NOT BREAK)

This is the single most important section. The audio engine is genuinely RT-safe today;
keep it that way.

1. **`processBlock` / `audioDeviceIOCallbackWithContext` are real-time.** Zero allocation,
   zero locks, zero syscalls, zero `juce::String`/logging. First line is `ScopedNoDenormals`.
2. **Cross-thread state travels only through atomics** in `AudioState` / `TrackState`.
   `loopState` is the one field with acquire/release ordering — it gates visibility of the
   other (relaxed) fields written before a transition. Preserve that ordering when editing
   transition methods. During recording, `recordPos` is also release/acquire: the audio thread
   publishes it after writing samples, and the UI acquires it before reading `loopBuf` for the
   live waveform.
3. **`SpinLock bufferSwapLock`**: the *message thread* holds it during buffer copies
   (`startRecording`, `startOverdub`, `undo`, `redo`, `clear`). The *audio thread* only ever
   `tryLock`s — if it can't get the lock it plays the current buffer and skips the swap. Never
   make the audio thread block on this lock.
4. **`layerSnapshots` (LoopEngine) is message-thread-only.** Never touch it from `processBlock`.
5. **`currentPlayPos` is owned by the audio thread** (plain int64). Message→audio position
   changes go through `pendingPlayPos` + `hasPendingPlayPos`, adopted at the top of `processBlock`.

---

## 6. Key data flows

- **Audio in → out (every block):** `AudioEngine` clears outputs → solo-detect pass → for each of
  4 tracks, route to real output or scratch (mute/solo) and call `LoopEngine::processBlock` with
  `inputGain*volume` and a once-only monitor gain → compute input peak → store to `AudioState`.
- **User action (R key):** `MainButton` first key-down → `onSingleTap` → `MainComponent::handleMainButtonTap`
  → `LoopEngine` transition (e.g. `startRecording`) → flips `TrackState.loopState`.
- **UI refresh (60fps):** `MainComponent::timerCallback` reads `AudioState`/`TrackState` atomics →
  updates meter, latency, glitch, each `TrackRowComponent` (state + progress fraction), feeds new
  recorded samples to the waveform thumbnail, sets `MainButton` display state and control-button enables.
  `timerCallback` captures one monotonic `juce::Time::getMillisecondCounterHiRes()` timestamp and
  passes it to time-based UI animations/decay so visual durations do not depend on timer cadence.

---

## 7. Divergences from the documented architecture

`.planning/research/ARCHITECTURE.md` is the aspirational design. The implementation differs:

| Spec says | Implementation does | Why it matters |
|-----------|---------------------|----------------|
| `AudioProcessorGraph` of nodes | Hand-written 4-track sum in one IOProc | Simpler & arguably lower-latency for a pure looper; **blocks plugin hosting (v2)** which assumes the graph. |
| SPSC command queue (UI→audio) | Direct synchronous method calls that flip atomics | Works for v1; record-start now clears only the previously used loop region on the message thread under the SpinLock (see §8). |
| Triple-buffered UI state | Plain atomics polled at 60fps | Fine for scalars; recording waveform visibility is gated by `recordPos` release/acquire (see §8). |
| Stereo loop buffers | **Mono** loop buffers (guitar is mono in) | Output is mono-summed to both channels. Revisit if stereo FX arrive. |

---

## 8. Danger zones & known weak spots (audit, 2026-05-31)

Ordered by impact. Items marked fixed are retained here as recent audit context.

1. **FIXED: R-key interaction latency.** The primary loop action now fires on first R key-down
   (`MainButton::keyPressed`) and mouse-down. The old double-tap wait and long-press gesture were
   removed; the remaining 16ms keyboard poll only detects release so the next press can fire.
   Stop remains available via spacebar/STOP, and active-track clear is on Delete/Backspace/CLEAR.
2. **FIXED: `startRecording` memset cost.** Loop buffers are sized for 5 min (≈57.6MB mono @48k
   each), but record-start no longer clears the full allocation. `LoopEngine` tracks the prior
   used extent and `startRecording`/`startRecordingWithLength` clear only that prefix of `loopBuf`
   under the message-thread SpinLock before recording overwrites from sample 0. `clear()` also
   limits loop/undo/redo zeroing to the current used prefix before resetting state.
3. **RAM footprint / sample-rate sensitivity.** 3 buffers (loop/undo/redo) × 4 tracks × ~57.6MB
   ≈ **~690MB @48k**, ~1.4GB @96k. In line with the research estimate but worth knowing.
   Sample-rate changes while loops exist now set `AudioState::sampleRateChanged`; the UI timer
   clears all tracks, resets `masterLoopLength`, and shows a brief notice instead of allowing
   wrong-speed playback/master-length mismatch.
4. **FIXED: recording waveform visibility.** `processBlock` publishes `recordPos` with release
   ordering after writing recorded samples, and `timerCallback` acquires `recordPos` before feeding
   `[lastThumbnailFeedPos, recordPos)` from `loopBuf` into the thumbnail. This keeps the live
   recording waveform read race-free without changing playback/overdub position atomics.
5. **FIXED: UI refresh = 60fps.** Playhead, meters, and waveform now update at ~16.7ms
   granularity. `LoopTrackComponent` pulse/flash and `InputMeterComponent` decay use elapsed
   message-thread time, preserving the old wall-clock timings instead of speeding up with the
   higher timer rate.
6. **No design system.** No `LookAndFeel`; all widgets are default JUCE chrome. ≥4 inconsistent
   "navy" backgrounds (`0xff1a1a2e`, `0xff1a1f2e`, `0xff0d0d1a`, `0xff22223a`) used ad hoc. No
   gradients/shadows/blur; "glow" is a translucent oversized shape; layout is fragile pixel math.
7. **`juce_animation` is available but unused.** The existing recording pulse, clear flash, and
   input meter decay are now time-based in the 60fps timer, but animation is still manually coded.
   No LookAndFeel, easing, or spring animation system exists yet.
8. **Required aesthetic not built.** Hardware/rack/pedal look, rotating/circular playhead, true
   state LEDs (REQUIREMENTS.md UI-*) — none exist yet (Phase 6 not started).
9. **FIXED: single-instance guard.** `moreThanOneInstanceAllowed()` now returns false in `Main.cpp`,
   preventing a second app instance from grabbing the audio device.
10. **PARTIALLY ADDRESSED: optional loopback latency measurement exists.** The top latency row has
    a `MEASURE` action for developer hardware testing: the audio callback emits a short pulse,
    detects its return on input, and publishes measured samples through `AudioState` atomics without
    allocation/locks. This still does **not** replace plans 02-03 and 03-03 (human audio
    verification), which were never run; musical timing with a real guitar/interface remains
    unverified until those plans are completed.
11. **FIXED: dead field.** Removed the unused `MainComponent::displayPeakLevel` member.

---

## 9. What exists vs what's promised

**Built:** device I/O + persistence, lock-free passthrough monitoring, 1–4 track record/play/
overdub/undo/redo, per-track vol/mute/solo, quantized multi-track lengths, input meter, latency
estimate, glitch indicator, functional 4-track UI.

**Not built (see REQUIREMENTS.md / ROADMAP.md):** BPM/transport/metronome (Phase 4), MIDI control
& mapping (Phase 5), designed stage UI / LEDs / circular playhead / CPU meter (Phase 6), session
save/load & stem export (Phase 7), AU/VST plugin hosting & per-track FX (deferred to v2).

---

## 10. Where to look first (by task)

- **Changing audio behavior / latency:** `Source/Audio/AudioEngine.cpp` (mix loop),
  `Source/Audio/LoopEngine.cpp` (per-track DSP + state). Respect §5.
- **Changing controls / timing of actions:** `Source/UI/MainButton.cpp` + `MainComponent::keyPressed`
  / `handleMainButtonTap`.
- **Restyling / animations / dashboard:** `Source/UI/*` paint methods; introduce a `LookAndFeel`
  and link `juce_animation` in `CMakeLists.txt`.
- **Adding a feature:** check `.planning/ROADMAP.md` for the phase, then the matching
  `.planning/phases/NN-*/` for plans, context, and research.
