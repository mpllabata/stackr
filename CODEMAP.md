# Miggy Loops — Code Map

> **Purpose.** This is the canonical wiring reference for Miggy Loops. Any AI engine
> (Codex, Claude, Gemini, Kimi) or human touching this codebase should read this FIRST
> to understand how the pieces connect, what runs on which thread, and which invariants
> must never be broken. Keep it accurate: if you change wiring, update this file in the
> same change.
>
> **Last verified against source:** 2026-09-07 (commit `b1032ac`, ui-tape-deck worktree); M14 (drums) section/rows
> added 2026-10-24 on `mod/drums`. ~4,300 LOC across 30 files at the original verification.

---

## 1. What this app is

Native **macOS guitar looper** built on **JUCE 8** (C++17, CMake). Plug a guitar in via an
audio interface; record/play/overdub loops on **4 fixed tracks** with per-track
volume/mute/solo, ultra-low-latency wet monitoring, and a single-button workflow.

- **v1 scope:** pure looper. No plugin hosting, no effects, no MIDI (all deferred); session save/load landed with M6.
- **Current status:** Phase 3 of 7 (audio/looping roadmap). Audio backend + functional multi-track
  UI exist. A "Tape Deck" visual redesign (`Theme.h` / `MiggyLookAndFeel` / `ReelPlayhead` / fluid
  `FlexBox` layout — see §4) has since been applied on top of the Phase 3 UI, but it was a
  visual/layout-only pass with no functional changes — it does not itself constitute completing the
  full Phase 6 "User Interface" roadmap scope (e.g. a CPU meter is still not built).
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
#   build/MiggyLoops_artefacts/Debug/Stackr.app
open "build/MiggyLoops_artefacts/Debug/Stackr.app"
# The app ships as "Stackr" (PRODUCT_NAME). Internals keep the old name on purpose: CMake target
# `MiggyLoops`, BUNDLE_ID com.miggyloops.app and the "MiggyLoops" settings folder (preserves
# saved device/gain settings and the mic permission).
```

- JUCE is vendored as a git submodule at `external/JUCE` (see `.gitmodules`).
- Build config & module links: `CMakeLists.txt`. JUCE modules linked are listed there; `juce_animation`
  is now **linked and used** (Tape Deck UI redesign) -- see §4 `ReelPlayhead`/`TrackRowComponent` for
  the two `juce::Animator`-driven motions.
- **Dev-only hooks (APP-L10/L13):** `STACKR_DEMO` / `STACKR_PERF` env vars are compiled only under `JUCE_DEBUG`; the app target defines `STACKR_DRUMS_DIR` (source-tree drum fallback) only for Debug (`STACKR_RELEASE_BUILD=1` otherwise), so Release carries no absolute source path and drum kits come from `Contents/Resources/Drums`. `NewcomerTests` covers channel selection, mic-permission decisions, first-run pedal layout and the release asset path.
- Code signing: ad-hoc only (`--sign "-"`). No Developer ID cert → **notarization is blocked**.
- ⚠️ **`build/` must be regenerated if the repo is moved** — the CMake cache hard-codes the source
  path. If `cmake -B build` errors about a path mismatch: `rm -rf build && cmake -B build -G Xcode`.
- ⚠️ **Xcode 26.3 build-service flakiness (this machine):** `cmake --build` may print
  `** BUILD FAILED **` during *post-link* phases (`Ld` DB lock, `RegisterWithLaunchServices`) even
  when compile+link+sign actually succeeded. **Trust the artifact, not the exit code:** a fresh
  timestamp on `build/MiggyLoops_artefacts/Debug/Stackr.app/Contents/MacOS/Stackr` +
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
- `PluginScanTests` covers scan args/result XML/blacklist persistence and real child-process failure handling.
- `LoopEngineTests` also covers playback gain (scales output, not recorded content), loop-seam fades
  (no jump at the wrap) and overdub punch-in/out ramps. `MidiPedalTests` covers the pedal gesture/default-layout/parser; `PedalLayoutTests` covers layout JSON, matching and the learner
  logic. Run both with `ctest --test-dir build -C Debug --output-on-failure`.

**Virtual gig (end-to-end, offline).** `Tests/gig/` + `docs/testing/virtual-gig.md`: `VirtualGigTests` runs the REAL `AudioEngine`
(via `audioDeviceIOCallbackWithContext`, no device) at 48 kHz with configurable block sizes, a synthetic guitar (`GigSignal.h`), a fake
plug-in in the real `InputPluginChain`, and `GigController.h` -- a **line-for-line mirror of the `MainComponent` decision logic**
(`handleMainButtonTap`, pedal action handlers, section/tempo helpers, space transport, session apply, the functional half of
`timerCallback`). `MainComponent` could not be extracted without a large refactor, so **if you change any of those functions, change the
mirror in `Tests/gig/GigController.h` in the same commit** (the header lists them). Checkers (`GigRig.h`) run on every block: click,
dropout/exact-output model, phase/drift, stuck states, level, click-in-recording. One ctest case per scenario (`ctest -R VirtualGig`).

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
| `AudioEngine.h/.cpp` | Owns `AudioDeviceManager`, the IOProc callback, 4×`LoopEngine`, device persistence. Does the **4-track mix + solo/mute routing + input monitoring + peak metering** in `audioDeviceIOCallbackWithContext`. | IOProc = RT; rest = msg | `NUM_TRACKS = 4`. **B5:** every track writes straight to the main output; mute/solo is a gain target of 0 (`trackGain = contributes ? volume : 0`) that `LoopEngine` ramps linearly across the block together with volume changes (AUD-L1; `gainFrom/gainTo`, the first block after prepare snaps; `scratchOutput` now only sizes the prepared block). After click + drums are added, `OutputSafety.h` (`outputsafety::apply`, AUD-L8) soft-ceilings the sum: bit-exact below -1 dBFS, tanh above, never > 1.0 (the drum bus clips itself; `DrumEngine::busToOutput` no longer clips a processed bus sample a second time, AUD-L11). **Latency compensation:** `rcsync::compensationSamples(measured, estimateMs, sr, chainLatency)` = device round trip + the tone chain's latency while the chain is in the path (`AudioState::toneChainLatencySamples`, published by `AudioEngine::refreshToneChainLatency()` on the message thread from `setToneChainEnabled` and the MainComponent 60 fps poll; `InputPluginChain::getLatencySamples()` sums the plugins' CURRENT latencies), clamped to `MAX_COMP_MS`. It shifts synced record starts (`MasterTimeline::compensationSamples`) AND overdub writes (`MasterTimeline::overdubShift`, always set; `LoopEngine::mixOverdubShifted` writes input at `playPos - shift` mod length, punch ramps run in write order; the declick ghost drops its live-input term when shifted) (AUD-M3/M7). The bypass crossfade's dry leg is delayed by the chain latency (`tonechain::DryDelay`) so the two legs do not comb. A device block larger than the prepared size is processed in prepared-size chunks (`audioDeviceIOCallbackWithContext` → `processChunk`; no scratch/tone-chain/drum overflow). The tone-chain mono output is NaN/Inf-flushed (`SampleSanitize.h`) before it can reach a loop. The master clock only resyncs to the master track's playhead while that track is running. Monitoring added exactly once per block (`monitorDone`). Solo overrides mute (Boss RC behavior). Detects device sample-rate changes while loops exist and raises `AudioState::sampleRateChanged` for UI cleanup. Also supports optional RT-safe loopback latency measurement via pre-existing output/input buffers and `AudioState` atomics. **Device persistence/hot-plug (message thread only):** `deviceConnected` is set from `isLikelyBuiltInDevice` (name-based; MacBook/iMac/etc.) in `initialise()`/`changeListenerCallback()` — NOT in `audioDeviceAboutToStart` (String work off the msg thread). `saveDeviceState()` refuses to persist a built-in/no-device state, so a launch without the USB interface never overwrites the saved interface; non-built-in picks are saved on each change. `handleDeviceListChange()` re-opens the saved interface only on an absent→present transition (`preferredWasAvailable`) while on built-in/none, guarded by `reopeningPreferred`; a deliberate built-in pick while the interface is present is left alone. |
| `LoopEngine.h/.cpp` | Per-track loop **state machine** + RT `processBlock` (record/play/overdub) + undo/redo + waveform layer snapshots. | `processBlock` = RT; transitions = msg | Buffers pre-allocated in `prepare()` for `MAX_LOOP_MINUTES = 5`. `SpinLock` guards buffer swaps; RT uses `ScopedTryLockType` (never blocks). `layerSnapshots` is **message-thread-only**. `processBlock(input, out, nCh, n, inputGain, playbackGain, monitorGain)`: `inputGain` scales what is recorded/overdubbed into the loop; `playbackGain` (per-track volume, 0-2.0) scales only loop playback output. Playing/Overdubbing share the private RT helper `mixLoopSection` (wrap-around chunking, `playbackGain`, overdub write); `mixMonitorInput` adds the monitor once after the state switch. De-click (audio thread, `DECLICK_MS = 5`): `applySeamFades()` fades the loop head/tail on the first block after Recording→Playing (tracked via `lastProcessedState`); `mixOverdubInput()` ramps `overdubEnvelope` on overdub punch-in/out. |
| `RcSync.h` | Pure header: `MasterTimeline`, boundary/grace/compensation math, aligned playheads for RC-style sync. | shared (pure) | No atomics, no JUCE. |
| `Groups.h/.cpp` | **Track groups (M12, replaces M4 sections).** Pure: `GroupsConfig` (track->group A-D, per group Mode Free/Exclusive/Step, timing, outgoing Cut/Fade/Let-finish, incoming, repeats, after-repeats; sequence advance/end-of-list; fade time; `pack()` to ONE 64-bit word; JSON v2 + legacy `sections` migration; presets), `planChange`, `changeOffset`, `planPress`, `nextStep/prevStep/autoAdvance`, `recordMayReanchor`, `TIMING_RECORD_NOW` (F2 instant record switch: Change at offset 0, outgoing = 10 ms cut; `GroupSettings::instantRecord` is NOT packed), `GroupControl` (atomics: packed config, `current`, `queued` word, `repeatsDone`, `changeSerial`) and `GroupRuntime::plan()` (audio thread: per block returns a fixed-size `BlockPlan` of events - queued change, auto-advance at a cycle wrap, let-it-finish stops - and commits shared state). `runBlockWithEvents` splits a block around several events. | shared (pure + atomics) | Tests: `Tests/GroupsTests.cpp` (pure), `Tests/GroupsEngineTests.cpp` (real AudioEngine callback). |
| `TempoGrid.h/.cpp` | **Tempo grid (M8).** Pure: `TempoState` (mode Free/SetTempo, bpm, beatsPerBar, countInBars, metronome on/level; JSON), `GridShape` (periodic beat lattice, packed into ONE 64-bit word), bpm<->length, `inferBars`, `forEachBeat`/`barBeatAt` (negative positions = count-in), `TapTempo`. | shared (pure) | A future drum clock drives the grid by publishing its own `GridShape`. Tests: `Tests/TempoTests.cpp`. |
| `Metronome.h/.cpp`, `TempoControl.h` | Synthesised click voice (buffers built in `prepare()`, RT only schedules + adds into the OUTPUT) and the message<->audio atomics (`shape`, `metronomeOn`, `clickLevel`, `idleResetSerial`, count-in request, `displayPos`). | RT (render) / msg (prepare, writes) | `AudioEngine::renderClick` runs AFTER all tracks consumed the input, so the click can never be recorded. Count-in: `LoopEngine::armRecordingForCountIn` (holdArm) + `requestCountIn`; engine releases the hold and feeds `MasterTimeline::forcedStartIn`. First loop in Set mode closes with `stopRecordingToGrid` (`TrackState::alignToRecorded`). See `docs/superpowers/specs/2026-10-24-tempo-design.md`. Tests: `Tests/TempoEngineTests.cpp` (real callback). |
| `Drums/*` (M14) | **Drum machine.** `DrumPattern` (groove JSON -> per-bar event lists; robust parser), `DrumSampler` (24 preloaded one-shot voices, velocity layers with equal-power cross-fade, no-repeat random round-robin, humanise, hat/crash choke with per-piece release, `Kit` + `normaliseKit` loudness), `DrumBus` (M18: drum mix AFTER the source(s): low cut, tone, glue + parallel punch, room reverb, level, soft clip; macros room/punch/tone smoothed, all state preallocated), `RtHandoff<T>` (publish immutable kits/grooves to the audio thread; retired objects are freed by the message thread only), `DrumPlayer` (`DrumPatternPlayer`: sample-accurate scheduling of a groove against a bar length, fills), `DrumEngine` (+ `DrumControl` atomics: sampler + song player + preview player; start timing against the loop lattice), `DrumSettings` (Song/Session JSON), `DrumLibrary` (assets, kit loader), `DrumController` (message thread: settings, kit load worker, start/stop/fill/preview, favourites; talks to the app via `DrumHost`). | RT (`DrumEngine::prepareBlock/render`) / msg (rest) | `AudioEngine::drumEngine` is called from `renderClick` (`prepareBlock`: commands + lattice) and right after it (`render`): drums are ADDED to the OUTPUT after every track consumed the input, so they are never recorded. The drum clock reads the same published `GridShape` as the loops (see Drums below). Spec `docs/superpowers/specs/2026-10-24-drums-design.md`; tests `Tests/DrumTests.cpp`, `Tests/DrumEngineTests.cpp`, `Tests/DrumSoundTests.cpp`. **M17 drum plugin:** `DrumInstrument` (`InstrumentSource`: hosts an AU/VST3 instrument as an alternative drum SOURCE; fixed-size MIDI/note-off arrays, idle skip, `RtHandoff<Slot>`) and `DrumNoteMap` (Stackr GM note -> plugin note, presets + custom). `DrumEngine::SourceSink` routes hits to the sampler OR the instrument; both ADD into the same drum bus; plugin latency is compensated by running the players ahead (`mainAhead/previewAhead`; position outputs subtract it; pre-armed starts, re-alignment on latency change). `DrumController` loads the plugin (per-plugin crash marker + strikes, AU setState on a worker, state flush timer). Tests also `Tests/DrumControllerTests.cpp`. Spec `docs/superpowers/specs/2026-11-09-drum-plugin-design.md`; tests `Tests/DrumPluginTests.cpp`, `Tests/FakeDrumInstrument.h`. |
| `Declick.h` | **Click-free transitions (M15).** `DeclickGhost`: the message thread snapshots the audio a stop/clear/undo/redo/cancel-overdub is about to remove (`LoopEngine::captureGhostIfSounding`, published before the state change for stop/clear, after the swap for undo/redo/cancel); the audio thread (`LoopEngine::processBlock` top: `ghost.activate`; `mixLoopSection`/after-switch: `ghost.apply`) cross-fades it out over `declickSamples` (5 ms). Zero added latency: the old loop rings out for 5 ms. Resume and a loop closed off the bar (playhead != 0) fade IN through the existing `sectionGain` ramp. Preallocated (fade + 16384 samples), no locks; a second capture while one is pending/fading is skipped. | RT (activate/apply) / msg (capture/publish) | Mirrors in `Tests/gig`: scenario `transitions_click_free`. |
| `TrackState.h` | Per-track atomic comms struct (vol/mute/solo in; state/pos/loopLen/flags out; pending-pos handoff; RC sync flags). | shared | One per track. `loopState` uses acquire/release; everything else relaxed. |
| `AudioState.h` | Device/monitoring-level atomics (peak, gains, estimated latency, loopback latency measurement request/status/result, sample rate, `sampleRateChanged`, buffer size, device connected, glitch flag). | shared | All relaxed. `prepareEpoch` (release-bumped by every `prepareAudio`, i.e. ANY device restart; the master clock always restarts) is compared by `MainComponent::timerCallback` (`lastPrepareEpoch`). **AUD-M5/APP-H1:** a restart at an UNCHANGED sample rate KEEPS finished loops (`LoopEngine::prepare(sr, bs, keep=true)`: same capacity, Playing/Overdubbing/Stopped -> parked Stopped at 0, buffers/undo/layers untouched; Empty/Armed/Recording tracks reset; master length survives) and sets `loopsKeptOnPrepare` -> notice "loops kept (stopped)"; a sample-rate change or first start clears everything (`clearAllTracks()` + notice). `prepareForTesting(sr, bs, keepLoops=false)` keeps the old full-reset behaviour for test rigs. `DeviceSelector` asks first (`hasLoops`) before a device switch while loops exist; a buffer-size change at the same rate needs no prompt. An Overdubbing track at a keep-restart gets `cancelOverdub` semantics (pre-overdub loop, no undo). `sampleRateChanged` is set by device callbacks and consumed by `MainComponent::timerCallback` via `exchange(false)` before clearing tracks on the message thread. |
| `PluginScan.h/.cpp` | **B4:** a probe timeout (`licenceDialogWaitMs` = 40 s, usually a licence dialog) is `timedOut`, not `crashed`; Intel-only bundles in an arm64 host (`isIntelOnlyForHost`, Mach-O header check) are `intelOnly`, never spawned or blacklisted. `ToneSwitcher` watchdog gives up after `maxWatchdogRetries` (onGaveUp). Crash-safe plugin discovery. `ChildScanner` runs one probe by relaunching THIS executable (`ChildProcess`) with `--scan-plugin <format> <path> --scan-out <tmp.xml>`; parent polls with a timeout (120 s); only crash/hang blacklists, exit 3/4/5/255 are transient, kills on hang, parses `<STACKR_SCAN>` PluginDescription XML. `Scanner` (a `juce::Thread`) walks each format's default locations (skips already-known), probes each file in a child, adds results to the `KnownPluginList` via `MessageManager::callAsync`; failures/timeouts go to `Blacklist` (XML, persisted by `ToneStrip` at `~/Library/Application Support/Stackr/PluginBlacklist.xml`; `remove()`/`clear()` = retry). Child side = `runScanChild`, dispatched from `Source/Main.cpp` `initialise()` (message thread, since AudioUnit probing may need it) BEFORE any window/audio device exists; `moreThanOneInstanceAllowed()` returns true for scan args so the child isn't forwarded to the running app. Tests: `Tests/PluginScanTests.cpp` (args/result/blacklist, real child = the test exe, crash/hang/missing-exe stubs). | scan thread + msg (callbacks) | Probing never happens in-process; LOADING a chosen plugin still does (latency). Don't call `findAllTypesForFile` from the app process. |
| `InputPluginChain.h/.cpp` | **B4:** `configureBuses()` enables the main buses only (sidechain/aux off) and negotiates stereo/stereo, mono/mono, mono/stereo, stereo/mono; `connectChainInOrder` feeds a mono output to both channels of the next stage (no -6 dB), a mono input takes ch 0; `firstUnavailablePlugin()` names a missing plugin for a tone. `AudioEngine::processChunk` crossfades raw <-> chain over 10 ms (`tonechain::BypassCrossfade`; the chain keeps running while fading out). Hosts an ordered chain of AU/VST3 plugins (`AudioPluginFormatManager` + `AudioProcessorGraph`) ahead of the 4 `LoopEngine`s — see `.planning/TONE-CHAIN-ARCHITECTURE.md`. `AudioEngine` owns one instance; disabled by default (`toneChainEnabled`, off until real-guitar-verified — Phase 8, 08-02). When enabled, `AudioEngine` feeds the chain's mono-summed (L+R)/2 wet output to every `LoopEngine::processBlock` as the loop input (inputGain/playbackGain/monitor unchanged); numSamples > prepared size falls back to the raw input. Persistence: `saveState()`/`restoreState()`/`restoreStateAsync()` (ValueTree → MemoryBlock of plugin descriptions + state blobs; missing plugins skipped). Tests: `Tests/InputPluginChainTests.cpp` (in-process stand-in plugin). | `processBlock` = RT; scan/addPlugin/removePlugin/loadPreset/save/restore = msg | **Deliberate exception to §5**: hosted third-party plugin code runs inside `processBlock` — Miggy Loops does not control its RT behavior (accepted, not a bug). Our own code there is allocation/lock/log-free, `ScopedNoDenormals`, chunks numSamples > prepared block, null input = silence. JUCE 8 graph rebuilds on the calling thread and swaps render sequences via a lock-free exchange (old sequence ref-holds nodes); we batch edits (`UpdateKind::none` + one `rebuild()`) so no half-wired topology is ever published. Mute-swap-unmute = atomic `targetGain` → audio-thread linear ramp → `publishedGain`; `rampAndWait` is bounded (≤200 ms, gives up after 40 ms if no audio callback). AUv3 must be created via `createPluginInstanceAsync` (`loadPresetAsync`/`restoreStateAsync`). Scanning is **out-of-process** (see `PluginScan.h/.cpp` row): `scanForPluginsAsync`/`scanFileAsync` (message-thread API, background thread inside) feed `knownPluginList`; blacklisted plugins are refused by `addPlugin*`/preset load. `findPluginTypesInFile` was removed (it probed in-process). |

**Tones (M5)** — `Source/Tone/` (message-thread only, spec `docs/superpowers/specs/2026-10-24-tone-snapshots-design.md`): `Tone.h` (id/name/bypassed + `InputPluginChain::Preset`), `ToneLibrary` (one `.stackrtone` XML file per tone in `~/Library/Application Support/Stackr/Tones`, atomic writes, corrupt files skipped + reported), `ToneList` (ordered ids + index, no wrap by default; the future per-Song object; persisted in settings `toneListState`), `ToneSwitcher` (sequencing: one apply at a time, last request wins, optional loop-boundary quantize via `ToneSwitchBackend`). Switches are held while any track is Armed/Recording, not Overdubbing (`ToneSwitchBackend::recordingActive`, strip shows "queued - recording") so the mute dip is never recorded; the settings save after a tone apply is debounced (2 s, `ToneStrip::scheduleSave`), never synchronous. `ToneStrip` owns all of them (+ `ChainBackend` adapter, 5 ms timer only while a switch is pending) and exposes `nextTone/prevTone/firstTone` for the pedal (`PedalActionId::NextTone/PrevTone/FirstTone`, dispatched in `MainComponent::onPedalAction`). Switching = `InputPluginChain::switchToPreset`: in-place fast path (mute ramp -> wait `graphIdle` -> `setStateInformation` -> unmute) when the plugins match, else `loadPresetAsync`. **Contract addition:** when `currentGain` and `targetGain` are both 0 the audio thread skips `graph.processBlock` and publishes `graphIdle` (release); the message thread may only change plugin state after seeing it. `AudioEngine::getMasterSamplesToBoundary()` (audio thread -> relaxed atomic, -1 = none) feeds quantize. Tests: `Tests/ToneTests.cpp`.

**Songs (M7)** — `Source/Songs/` (message-thread only, spec `docs/superpowers/specs/2026-10-24-songs-design.md`): `SongModel` (pure JSON: `Song` = name + ordered tone ids + opaque `groups`/`pedal`/`tempo` JSON (legacy `sections` key read as groups) + `sessionPath`; `SetList` = ordered song ids with non-wrapping `neighbour()`; format version 1, newer/corrupt rejected), `SongLibrary` (one `.stackrsong` / `.stackrsetlist` JSON file each in `~/Library/Application Support/Stackr/Songs` / `SetLists`, atomic writes, bad files skipped + reported), `SongController` (owns the loaded data + active set list/song; applies a song through the narrow `SongHost` interface: groups, pedal, tempo, tone list, loops; `selectSong` asks to clear loops, `stepSong` (pedal next/prev) arms-then-confirms when loops exist). `MainComponent` implements `SongHost`. A song only OWNS groups/tempo it captured: no groups -> the user's own layout (`loadUserGroupsLayout`, settings `groupsConfig`), never a reset; song tempo / groove tempo is applied with persist=false (APP-M1/M2). With no active song the drum groove is saved in the app-default `drumSettings` and restored at launch only when the `drumGrooveRestore` marker key is present (`DrumController::restoreDefaultGroove`, APP-M7). Settings keys: `activeSetListId`, `activeSongId`, `sidebarCollapsed`; `pedalLayout` stays the DEFAULT layout (a song's override lives in its file).

**RC sync (M2):** with a master loop, a later track's record start is queued (`Empty → Armed →
Recording`) and begins at the exact master-loop boundary sample inside `processBlock`; see
`docs/superpowers/specs/2026-10-24-rc-sync-design.md`. `AudioEngine` owns the audio-thread master
clock (`rtClock`, parked at 0 when nothing plays; synced to the master track's `playbackPos` when
`setMasterLength()` is called from `MainComponent`) and passes a `MasterTimeline` snapshot to every
`LoopEngine::processBlock`. `Source/Audio/RcSync.h` holds the pure math (`planStart`, grace,
latency compensation, aligned playheads; tests in `Tests/RcSyncTests.cpp`). `LoopEngine` keeps a
200 ms raw-input ring (`history`, allocated in `prepare()`) while Empty/Armed for the 80 ms
late-press backfill. Cross-thread flags in `TrackState`: `armSerial`, `alignAfterRecord` (synced
recording closed -> playhead = recordedSamples % length), `alignOnResume` (resume -> clock % length).
`cancelArm()` and the audio thread's Armed→Recording both use compare-exchange on `loopState`.

**Groups (M12):** see `docs/superpowers/specs/2026-10-24-groups-design.md`. `MainComponent` owns the
message-thread `GroupsConfig` (settings key `groupsConfig`; the old `sectionLayout` key is migrated on load) and publishes it via
`AudioEngine::getGroups()` (`GroupControl`; was `getSections()`). The exclusive set = Exclusive + Step groups, exactly one is live
(`current`). Pressing a track in a non-live set group only **queues** a change (`planPress`, NEXT in the header); a second press cancels;
a quick pedal double-tap re-queues it as Immediate. Each block `AudioEngine` builds a `BlockCtx` (track states/lengths/playheads, master
timeline, bar/beat length) and calls `GroupRuntime::plan`; the block runs in parts around the planned events via
`runBlockWithEvents` -> `executeGroupEvent` (FadeOut = `sectionFadeOutAndStop`, StartTop = `sectionStartFromTop`, rejoin/resume =
`sectionResume`, Let-it-finish = `sectionEndOverdub` + a `TrackStop` event at the track's own wrap, CancelArm). Step repeat counting
and Auto advance run from the live group's cycle-track wraps in `plan()`. All RT-safe (atomics + audio-owned fields; `BlockPlan` is a
POD). Pedal `SwitchGroup`/`NextStep`/`PrevStep` (old `switch_section`/`next_section` names load as the new ones), keys `N`/`B`.
UI: `GroupHeader` strips, `GroupsPage`, drag a row by its grip (`TrackRowComponent::GroupGrip`) onto another block or the `GroupDropZone`,
right-click menus (`showTrackMenu`/`showGroupMenu`), animated lane layout (`layoutLanes`, `juce::ComponentAnimator`).

**Sessions (M6):** see `docs/superpowers/specs/2026-10-24-sessions-design.md` and `docs/session-format.md`.
`Source/Session/`: `SessionModel` (pure JSON <-> struct, graceful degradation), `SessionIO` (bundle folder + 32-bit float
WAV + `resampleLoop`; background-thread safe, atomic folder swap), `SessionController` (message thread; New/Open/Save/Save As,
dirty signature, async dialogs, one `ThreadPool` worker; talks to `MainComponent` through `SessionController::Host`).
`LoopEngine::captureForSave` copies loop/undo under `bufferSwapLock` (audio only tryLocks, same pattern as undo/redo; refuses
while Recording) and `LoopEngine::installLoop` fills an **Empty** track and leaves it Stopped at 0 (state store is release, so
the audio thread sees consistent buffers; `phaseOrigin` is now a relaxed atomic because the message thread reads/writes it
for sessions). Loading: worker decodes + resamples, then message thread `clearAll` -> `installLoop` per track -> `applyLoadedSession`.
`MainComponent` owns the controller, the File menu (`juce::MenuBarModel`, macOS main menu + FILE button), Cmd+N/O/S/Shift+S, and
gates quit via `requestQuit()` (called from `Main.cpp::systemRequestedQuit`). APP-M3: `Host::captureUi` is polled at 4 Hz for the dirty signature and must be side-effect free; plug-in state is flushed only by `Host::prepareForSave` (called from `saveTo`). APP-M4: `session::pickMasterTrack` (master track cleared on purpose -> the loader keeps the master bar). APP-M5: a session without drums/groups resets them (`songapply::resolveDrums/resolveGroups`, `Source/Songs/SongApply.h`). Tests: `SessionTests`, `SessionEngineTests`, `ProtectLoopsTests`.

**LoopEngine state machine:** `Empty → (Armed →) Recording → Playing ⇄ Overdubbing`, `Playing/Overdubbing → Stopped → (resume) Playing`, `any → Empty (clear)`.
Quantized multi-track recording: first track defines `masterLoopLength`; later tracks snap to
a whole number N ≥ 1 of master loops (no fixed cap; only what fits the 5-minute buffer, and a take that
auto-closes at the buffer limit is rounded down to a master multiple too) via `stopRecordingQuantized` →
`quantizedMultiplier`: a stop less than 25% of the master past a multiple snaps down (late press), otherwise
rounds up; silence at the end of the take is kept. Playback then continues on the master timeline
(`alignAfterRecord`). Bug F1 (fixed): the cap was 8, so a 17-bar take was truncated to 8 bars with the playhead
mid-loop. The track's multiplier label mirrors the recorded length ("17×"); `session::MAX_MULTIPLIER` is only a sanity bound.

**Tempo (M8):** `MainComponent` owns the message-thread `TempoState` (settings key `tempoState`), `masterBars`,
`TapTempo` and the `TempoStrip` (`Source/UI/TempoStrip.h`, hand-drawn chips + BPM field), and publishes the
`GridShape` via `publishTempoShape()` (timer + on master change). Tempo is locked while loops exist. Pedal
Sessions store `tempo` (TempoState + masterBars) and `applyLoadedSession` re-runs `applyTempoState/onMasterChanged`. Count-in recordings are latency-compensated like later loops (`alignComp`, `rtFirstLoopComp`); the click is muted during a loopback measurement. `TapTempo` and key `T` call `tapTempoPressed()`, key `M` toggles the click. Spec: `docs/superpowers/specs/2026-10-24-tempo-design.md`.

**Drums (M14, library M16):** assets in `Assets/Drums` (54 grooves as JSON: 24 authored + 30 GMD-derived, ordered Rock/Indie/Blues/Jazz/More, with `compound`/`feel`/tempo range/variation/fills metadata; see `docs/superpowers/specs/2026-10-25-groove-library-design.md`; 5 kits (M18: Studio, Rock, Vintage, Jazz, Electro; multi-layer round-robin 24-bit FLAC + `kit.json` with `bus` preset, `order`, per-piece `releaseMs`/`chokeGroup`), `CREDITS.md`, `LICENSES/`), built by
`tools/drums/*.py`, bundled into `Stackr.app/Contents/Resources/Drums` by CMake (`MACOSX_PACKAGE_LOCATION`); `DrumLibrary::findAssetsRoot` falls
back to `STACKR_DRUMS_DIR` (source tree). **Compound meters (M16):** `TempoState::compound` + `tempo::signatureText/cycleSignature/beatTicks/quarterBpm`: the grid still counts FELT beats (12/8 = 4 dotted-quarter beats, BPM = dotted quarters), so bars, loop snapping, click and count-in are unchanged; `Groove::beatTicks()/barTicks()` carry the 720-tick beat. **The drum clock owns the grid:** while `DrumController::hasGroove()` the app is forced into Set tempo at
the groove's BPM/signature (`MainComponent::setDrumTempo`, `applyTempoState`, `changeMode` refuses Free); the audio thread reads the same
`TempoControl::shape` (bar = `shape.barSamples()`), drums and loops both advance by integer samples. In `AudioEngine::renderClick` the loop lattice
position (count-in = negative, master clock, first-loop `recordPos`) is handed to `DrumEngine::prepareBlock` (`BlockInfo`), which decides when a
requested start takes effect (`StartKind::Immediate / AtBoundary / AtLoopStart`), re-syncs running drums onto the lattice after a master-clock restart
(tolerance 4096 samples) and stops "count-in only" drums. With drums running, the first-loop count-in is the drums' next downbeat (count-in block in
the IOProc) and the click is suppressed; when no loop lattice exists the drum position drives the click phase and the bar:beat display. Message ->
audio commands are serial counters in `DrumControl` (start/stop/fill/preview); audio -> message state is relaxed atomics (`running`, `armed`, `pos`,
`previewPos`...). Kits/grooves go through `RtHandoff` (never freed on the audio thread). UI: `Source/UI/DrumsPage.*` (browser, drag onto the IN THIS
SONG drop zone, `VBlankAttachment` step animation), `DrumIndicator.h` (Play top strip), `DrumWidgets.h` (`PillButton`). `MainComponent` owns the
`DrumController`; it implements `drums::DrumHost` and `SongHost::applyDrums`. Songs/sessions carry an opaque `drums` JSON object
(`drums::DrumSettings`). Pedal `DrumsStartStop` / `DrumsFill`. Dev tools `DrumsPageSnapshot` (page to PNG) and `DrumDemo` (renders demo WAVs per kit). **Drum bus (M18):** `DrumEngine::render` sums the source(s) into `busL/busR` (sampler at gain 1; a hosted drum plugin must sum there too), then `DrumBus::process` applies EQ/glue/punch/room/level/soft-clip; macros `room/punch/tone` (<0 = the kit's `bus` preset) and `humanise` are `DrumControl` atomics pushed by `DrumController::pushMix` and applied at the top of `render`; `busBypass` exists for tests (exact onsets). Kits load lazily: only the selected kit is decoded (worker thread, `RtHandoff`); `buildKit` runs `normaliseKit` so every kit plays at the same loudness. Spec `docs/superpowers/specs/2026-11-09-drum-sound-design.md`. The record-press drum logic is `drums::planFirstLoop` (DrumEngine.h), shared with `Tests/gig/GigController.h` (virtual-gig mirror of `handleMainButtonTap`; keep both in sync); gig scenarios `drums_*` run it end to end.

### MIDI layer — `Source/Midi/`

| File | Role | Thread | Notes |
|------|------|--------|-------|
| `PedalGestureRecognizer.h/.cpp` | Per-button Tap/Hold/DoubleTap timing state machine, **act-on-press** (Boss RC style): every press fires Tap immediately; a 2nd press within `DOUBLE_TAP_WINDOW_MS` (300 ms, press-to-press) fires DoubleTap *instead of* a 2nd Tap; held ≥ `HOLD_THRESHOLD_MS` (600) fires Hold (from `poll()`); release dispatches nothing. Pure logic — no MIDI, no JUCE Timer, no wall-clock access; the owner passes `nowMs` into every call. `poll(now, buttonStillDown)` only fires Hold while the MIDI-thread `physicallyDown` atomic says the button is down (a release is queued behind `callAsync`). | message (driven by `MidiPedalController`'s `Timer`, `POLL_HZ` = 100) | The first Tap has already taken effect when DoubleTap arrives, so the listener must revert it — see `PedalDoubleTapPlan.h`. Timestamps are taken on the MIDI thread at arrival (`getMillisecondCounterHiRes`), not after the `callAsync` hop. |
| `PedalDoubleTapPlan.h` | Pure table: track state *before* the first tap → `{revert, stopAfter}`. Empty: cancel recording, no stop (→ Empty). Recording: keep the closed loop, no stop (→ Playing; ambiguous, least destructive). Playing: `cancelOverdub()` then `stop()` (→ Stopped, layer discarded). Overdubbing: keep layer, `stop()` (→ Stopped). Stopped: `stop()` (→ Stopped). End result always equals the old DoubleTap = "stop". | message | `MainComponent` stores each track's pre-tap state in `stateBeforeLastPedalTap` (set by `pedalTrackCycle`) and applies the plan in `pedalTrackStop` when it runs as a DoubleTap right after that track's cycle tap (`lastPedalCycle`: same button, within the double-tap window); otherwise Stop is a plain stop. Skips reverts if the live state changed meanwhile. |
| `PedalMidiParser.h/.cpp` | Pure function: raw `juce::MidiMessage` → `PedalRawMessage` (CC / Note on-off / Program Change, normalised: note-off and note-on vel 0 → value 0; PC → 127). Does not know about buttons — `PedalLayout::match` does. | any (called from the MIDI thread) | No state, no allocation beyond `std::optional`'s return. |
| `PedalActions.h`, `PedalLayout.h/.cpp` | **The pedal mapping (M3).** `PedalActionId` vocabulary (track cycle/stop/clear, undo, redo, stop/resume all, select next/prev track, sections, tones, songs, drums start/stop + fill (M14), tap tempo; `pedalActionIsPlaceholder` is now always false). `PedalLayout` = 1–8 `PedalButtonConfig` (learned `PedalBinding` {CC/Note/PC, number, channel}, `PedalBehaviour` {Momentary, SinglePerPress, LatchingToggle}, an action per Tap/Hold/DoubleTap). `match(PedalRawMessage)` → `PedalButtonEvent` {button, isDown, oneShot}: momentary uses value >0/0; non-momentary = one message is a whole press (`oneShot` → controller synthesises the release). Hold only for Momentary. JSON (de)serialisation with stable string names; `makeDefault()` = old hardcoded CC 32+N/ch 1 behaviour (now only the Pedal Setup "Use CC 32-35 preset" button); **`makeUnbound()` / `initialFromSaved(json)` (APP-L12) = what a first-run user (no saved `pedalLayout`) and `MidiPedalController`'s null default get: 4 unbound buttons with default actions, matching nothing until learned; a saved layout is loaded unchanged.** Pure (juce_core JSON only). | any (value type; immutable once published) | Persisted by `MainComponent` as the string `pedalLayout` in the app `PropertiesFile`. Placeholders must keep dispatching as no-ops until their module lands. |
| `PedalLearner.h/.cpp` | Pure state machine behind Pedal Setup's **Learn**: feed raw messages + `tick(now)`; infers binding + behaviour (down/up pair = Momentary; Note-on only / PC = SinglePerPress; lone CC → asks for a 2nd press: alternating 127/0 = LatchingToggle, same = SinglePerPress, timeout = SinglePerPress). Timeouts/cancel/`abort` (device lost). | message | Never touches the looper; the controller routes MIDI here only while in learn mode. |
| `PedalConfig.h` | Timing constants (hold/double-tap thresholds, poll rate) + the values of the DEFAULT layout (channel, CC base, button count). | — | Header-only. |
| `MidiPedalController.h/.cpp` | Owns 8 `PedalGestureRecognizer`s (only the layout's button count is used) + the active layout, an immutable `std::shared_ptr<const PedalLayout>` swapped with `setLayout()` (message thread; `std::atomic_load/store`; MIDI thread snapshots per message; a `layoutGeneration` counter makes events queued under an older layout drop on the message thread). Resolves gesture → layout action (a DoubleTap mapped to nothing falls back to the Tap action so the 2nd press isn't swallowed); non-momentary buttons get a synthetic release. **Learn mode** (`startLearning/stopLearning`): MIDI thread forwards raw messages to the learn callback instead of the gesture path, so learning fires no actions; `onDeviceLost` fires if an input vanishes mid-learn. Implements `juce::MidiInputCallback` (via the shared `AudioDeviceManager`) and `juce::Timer` (100Hz poll, for Hold only). Reports `onPedalAction(PedalActionRef, PedalGesture)` to its `Listener` (`MainComponent`). | MIDI thread (raw message in) → message thread (everything else, via `callAsync`) | `start()` syncs MIDI inputs and a `MidiDeviceListConnection` (message thread) re-syncs on every device-list change (add new, remove vanished, no duplicate callbacks) — so a re-enumerating pedal recovers without restart. Vanished devices are disabled in the `AudioDeviceManager` and gesture recognizers are `reset()`; it also listens to `deviceManager` changes to re-enable inputs closed by `AudioEngine`'s hot-plug re-open Only closed inputs are enabled (enabling sends a change message even on failure); inputs that fail to open are skipped until the next MIDI device-list change, so a busy device can't cause a change-message loop. Filters only by the layout's bindings, not device identity — CC 32-35 collide with standardized Bank Select/Mod/Breath/Foot-controller LSB, so a second MIDI device on channel 1 could unintentionally trigger pedal actions. |

MIDI pedal control design: `docs/superpowers/specs/2026-09-10-midi-pedal-control-design.md`.

### UI layer — `Source/UI/` (all message-thread)

**Design A "deck" UI (M13, `docs/superpowers/specs/2026-10-24-ui-deck-design.md`).** `Theme.h` holds the tokens and returns the bundled
fonts (Barlow, Barlow Condensed, JetBrains Mono; `Assets/Fonts`, embedded as target `StackrFonts`, registered by `deck/Fonts.cpp`).
The Play screen is `deck::PlayView` (`playContainer`): header + `GroupsView` (one `GroupBlock` per used group, each holding the real
`TrackLane`s) + footer + tone/tempo drawers. **All motion is driven by one `juce::VBlankAttachment` in `PlayView`** (timestamp =
`FrameClock::now()`); `TrackLane::frame()` reads `TrackState` atomics (no audio-thread change), smooths the position with
`PositionInterpolator` and repaints only dirty rectangles. `MainComponent`'s 60 Hz timer is logic only and never repaints. `MainComponent`
wiring for the deck is in `Source/MainComponentDeck.cpp` (`setupDeck`, `refreshDeckBlocks`, `updateDeckChrome`, track/group menus, rename,
`STACKR_DEMO`). Foreign widgets (tempo strip, tone strip, meter, knobs, latency, glitch LED, FILE, drum indicator) stay owned by
`MainComponent` and are placed by `PlayView::Slots`. Keyboard focus: deck widgets never take it; lanes call `grabKeyboardFocus()`.
`TrackRowComponent`, `LoopTrackComponent`, `ReelPlayhead`, `GroupHeader`, `SectionHeader` are legacy (no longer instantiated).

| File | Role | Notes |
|------|------|-------|
| `deck/Fonts.*`, `Icons.*`, `Logo.h`, `Widgets.h`, `PillRow.h`, `Motion.h`, `Perf.h` | Typefaces, sidebar/footer icon paths, logo, shared pill/round/chip widgets + card/section-label/page-header helpers, `AnimatedValue` / `PositionInterpolator` / `FrameClock` (pure, tested), opt-in frame-cost probe (`STACKR_PERF=1`). | `Motion.h` has no JUCE dependency. |
| `deck/TrackLane.*`, `GroupBlock.*` (+`GroupsView`), `DeckChrome.*`, `PlayView.*` | The Play screen components (see above). | Lane waveform = `AudioThumbnail` layers -> min/max bars. |
| `GroupsPage.*` | Groups page, mockup layout, M12 logic. | Edits call `onChanged(config)`. |
| `ToneGuidesPage.*` + `Source/ToneGuides/ToneGuides.*` | M19 "Tone guides" sidebar page (`Page::ToneGuides`, `dk::Icon::Guides`, own 76 px header like Drums). Left: artist list + search + clean/crunch/fuzz/lead pills; right: one card per sound (original gear, Guitar Rig 7 chain drawn as pedal/amp/cab blocks, playing tips, "guitar you own", sources). Content = `Assets/ToneGuides/guides.json`, embedded as binary data target `StackrToneGuides` (`StackrToneGuideData::guides_json`); `toneguides::parse` is tolerant (JUCE-core only, tested by `ToneGuidesTests`). Pure display: actions go through `onOpenGuitarRig` / `onSaveAsTone(name)`, wired in `MainComponent` to `ToneStrip::showPluginEditor()` / `promptSaveToneAs(name)` (the normal Save tone dialog, name pre-filled). Dev tool `ToneGuidesSnapshot` renders the page to PNG. | Edit the JSON to add guides; GR7 component names must match the manual's Components Reference. |

| File | Role | Notes |
|------|------|-------|
| `Theme.h` | Header-only `miggy::theme` namespace: "Tape Deck" colour tokens (surfaces/lines/fg/state colours), spacing/radius constants, 3 font helpers (`displayFont` = system serif "New York" for wordmark/track numbers/section labels, `labelFont` = system grotesk for body text, `numericFont` = monospaced for live readouts so digits don't jitter), `stateColour(LoopState)`, and `interpolate()` for colour-crossfade animations. | Intended single source of truth — every file this redesign touched includes this instead of hard-coding a `juce::Colour`/`juce::Font` literal. One holdout: `InputMeterComponent` (see its row) does not include `Theme.h` and still has hard-coded hex literals — this plan never touched that file. |
| `MiggyLookAndFeel.h/.cpp` | Custom `juce::LookAndFeel_V4` subclass. Overrides `drawRotarySlider` (thin ring + value arc + pointer, used by `GainKnob`), `drawLinearSlider` (vertical-fader-only: slim track + filled portion + horizontal cap thumb, used by `TrackRowComponent`'s volume slider — falls back to the base-class implementation for any other slider style), `drawButtonBackground` (flat outlined rounded-rect, used by the transport `TextButton`s), and the combo-box/label font getters. All colours pulled from `Theme.h`. | Constructed once as a `MainComponent` member and installed via `setLookAndFeel(&lookAndFeel)` in its constructor, cleared (`setLookAndFeel(nullptr)`) in its destructor. No per-component `setColour()` calls for anything this class owns. |
| `ReelPlayhead.h/.cpp` | Per-track circular reel playhead — Tape Deck's signature element (one per `TrackRowComponent`). Paints: centred track number (New York), a state-coloured outline (thicker while Recording), a dim segmented inner ring ("reel spokes"), and — for Playing/Overdubbing — a stroked sweep arc showing *that track's own* position, independent of every other track's reel/loop-length multiple. | State-colour changes crossfade over 150ms (`ValueAnimatorBuilder` + `Easings::createEaseInOut()`), advanced by a `juce::VBlankAnimatorUpdater` member. The position sweep itself isn't animated — it just repaints from `progress`, already refreshed at 60fps by `MainComponent::timerCallback`. `setState()` is the only public entry point, called from `TrackRowComponent::updateLoopState`. |
| `MainComponent.h/.cpp` | Top-level component. Owns `AudioEngine`, the one `MiggyLookAndFeel` instance, all widgets, and the `MidiPedalController` (implements its `Listener.onPedalAction` to dispatch pedal actions to the same per-track actions mouse/keyboard use; loads/saves the `pedalLayout` setting; hosts the `Sidebar` + pages; the Play view lives in `playContainer`; implements `SongHost`; the status line `Song: <name> · Tone n/m: <tone> · Set k/N` sits in the top strip). 60fps `Timer` poll loop. Keyboard handling. `resized()` slices off the sidebar, then builds several independent `FlexBox`es (top strip / transport row / 4 track lanes; the latter two in `playContainer` coordinates), each laid into a rectangle sliced off the content area via `removeFromTop`/`removeFromBottom` — JUCE `FlexBox::items` wrap `Component`s, not other `FlexBox` objects, so composing multiple flex regions in one `resized()` means one `FlexBox` per region rather than a single nested tree. Below a 650px window-width threshold ("iconOnly"), the gain-knob widths shrink and the `MEASURE` latency button is hidden. | The hub — read this to see how everything is wired. Delete/Backspace clears the active track (APP-M8: instantly, but `ClearUndo` (`Audio/ClearUndo.h`, copy taken by `LoopEngine::clear(&keep)` after the track is Empty, outside the spinlock) keeps that loop for 30 s; Cmd+Z / pedal Undo on a track with nothing to undo restores it Stopped, `undoClearTrack`; dropped when another track arms/records/overdubs, on group/song/tempo change, clear-all, restart or session load); Cmd+Shift+Backspace clears all. |
| `MainButton.h/.cpp` | Big circular loop control (label "CANCEL" while the active track is Armed). Fires `onSingleTap` immediately on first **R key-down** or mouse-down, then polls keyboard release at 16ms only to re-arm after macOS key-repeat. | Self-painted (not routed through `MiggyLookAndFeel`); colour comes from `miggy::theme::stateColour()`. No double-tap or long-press gesture. |
| `GroupHeader.h`, `GroupsPage.h/.cpp` | M12. `GroupHeader`: strip above each group block (letter, name, mode/step/repeat chips, pulsing NEXT, LIVE flash, drop highlight; click/right-click = group menu) + `GroupDropZone` ("+ new group" while dragging). `GroupsPage`: full editor (track->group, mode, timing, transitions, repeats, sequence, fade, presets, plain-English `describeGroup` summary). | Driven by `MainComponent::refreshGroupUi()` (60 fps) / `applyGroupsConfig`. |
| `TrackRowComponent.h/.cpp` | (M12: left `GroupGrip` drag handle -> `onGripGesture`; right-click -> `onContextMenu`; animated `setGroupDimmed`/`setLifted`.) One track row = `ReelPlayhead` + `LoopTrackComponent` (waveform) + vertical `juce::Slider` volume fader (0–2.0, skewed so unity sits at 75% travel, double-click → unity) + `MuteIconButton`/`SoloIconButton` (inner `juce::Button` subclasses) + multiplier button, composed via one `FlexBox` per row in `resized()`. Reel/fader/toggle sizes scale fluidly with the row's own height (clamped to readability floors/ceilings, since row height itself is fluid via `MainComponent`'s lane `FlexBox`); multiplier-button width and an `iconOnly` mode below 420px row width. Active row's background/border crossfades to an elevated "selected" look. Callbacks set by `MainComponent` → write `TrackState` atomics. | Mute/Solo icons are now simple rounded-rect toggle buttons with a single-letter "M"/"S" glyph (styled from `Theme.h`), not hand-drawn speaker/headphone `juce::Path`s. The active-row highlight glide (120ms, `Easings::createEaseOut()`) uses the same `juce::Animator`/`juce::VBlankAnimatorUpdater` pattern as `ReelPlayhead`. The volume fader's visual rendering itself comes from `MiggyLookAndFeel::drawLinearSlider`. |
| `ToneStrip.h/.cpp` | Slim row between the setup strip and Track 1 hosting ONE guitar plugin in `InputPluginChain` (B4): "Choose plugin..." opens a menu over the scanned, non-blacklisted AU/VST3 **effects** (`tonechain::pickableEffects`, `Audio/ToneChainPlugins.h`; first use scans out-of-process, list shared with the drums page via `drumKnownPlugins`) with Guitar Rig 7 (Pro/Player, same bundle name) as a quick pick; the button then shows the plugin name. The plugin is remembered by `createIdentifierString()` (`toneChainPluginId`; old GR7-only settings derive it from the state blob). **Crash guard** (`tonechain::LoadGuard`, key `toneChainLoading`): armed before load/restore, cleared when up; a stale marker at start = chain NOT loaded, saved chain held, message + Retry/x. **Missing/blocked plugin** at start keeps the saved chain in settings (`heldSaved`, "missing: <name>"); only x (removePlugin, guarded by `switchInFlight`) drops it. (Older description follows:) "Load Guitar Rig 7" (becomes the plugin name), Open (plugin editor in a separate `DocumentWindow`, one at a time), Bypass (drives `AudioEngine::setToneChainEnabled`; loops then record dry), × (unload). Probes GR7 by file in a child process (`InputPluginChain::scanFileAsync`; blacklisted → inline message + Retry button that clears the blacklist entry): `/Library/Audio/Plug-Ins/Components/Guitar Rig 7.component` (prefers the effect type, then music-effect, never instrument), fallback `/Library/Audio/Plug-Ins/VST3/Guitar Rig 7.vst3`, then `addPluginAsync`. Missing/failed → inline message. Loading turns the chain ON. | Message thread only. Owned by `MainComponent` (`toneStrip`); `MainComponent::~MainComponent` calls `toneStrip->shutdown()` (closes editor window, saves) BEFORE `audioEngine.shutdown()` — the editor must die before its processor. Persistence in `AudioEngine::getUserSettings()` (MiggyLoops.settings): `toneChainState` = base64 of `InputPluginChain::saveState()`, `toneChainBypassed` = bool. Saved on load/remove/bypass/editor-close/quit; restored on launch with `restoreStateAsync` (missing plugin → strip shows Load again; `toneChainEnabled` set only after restore completes). `getChainLatencyMs()` (graph latency) is added to the est. latency in `LatencyDisplay`. Entitlement `com.apple.security.cs.disable-library-validation` is in CMake `HARDENED_RUNTIME_OPTIONS`. `audioDeviceAboutToStart` actually runs on the message thread on CoreAudio; `InputPluginChain::prepare` keeps output muted while an async load is in flight (`loadInFlight`). |
| `Sidebar.h/.cpp` | Left navigation (M7): Play · Songs & Set Lists · Tones · Pedal Setup · Audio · Drums (M14). Collapsible to initials. | `MainComponent::showPage` swaps pages. R-key listener is removed while off the Play page. |
| `SongsPage`, `TonesPage`, `PedalSetupPage`, `AudioPage` (+ `ListEditor.h`, `Dialogs.h`) | M7 pages. `SongsPage`: songs / song detail (tone list, capture groups+pedal) / set lists. `TonesPage`: tone library via `ToneStrip` API. `PedalSetupPage`: hosts `PedalSetupPanel` (the old separate window was removed) and shows whether the default or the active song's layout is edited. `AudioPage`: re-parents `DeviceSelector`, `BufferSizeSelector`, MEASURE button from the Play top strip. | Pages are views over `SongController` / `ToneStrip`; they refresh on `onChanged` / `onLibraryChanged`. Dialogs are async only (`Dialogs.h`). |
| `LoopTrackComponent.h/.cpp` | Waveform/loop visualization: layered thumbnails (base 40% / overdub 75% opacity), progress bar, state-coloured border, recording pulse, clear flash. | Uses `juce::AudioThumbnail`. **No live waveform during first recording** (red pulse only — design decision 02-02). Colours now sourced from `Theme.h` (`bgLane`/`stateColour()`/`fgPrimary`/`lineHairline`) instead of literals; still a single hand-painted canvas (no `FlexBox` — nothing to lay out). |
| `GainKnob.h/.cpp` | Rotary slider bound to a `std::atomic<float>*` (input gain / monitor). | Writes target on drag (relaxed store). `persistTo()` restores/saves the value in the user settings file (keys `inputGain`, `monitorGain`; `PropertiesFile` auto-saves after 500ms). Rotary fill/arc/pointer rendering now comes entirely from `MiggyLookAndFeel::drawRotarySlider`; `GainKnob` itself only sets label/textbox colours (from `Theme.h`) and positions the label/slider. |
| `InputMeterComponent.h/.cpp` | VU-style vertical meter with smoothed decay + peak-hold. Green/yellow/red zones. | Fed by `setPeak()` from timer. **Not touched by the Tape Deck redesign** — colours are unchanged from before it (still hard-coded hex literals: `0xff1a1f2e`, `0xff37374a`, `0xff00c853`, `0xffffab40`, `0xffff5252`, `0xff00e676`; no `Theme.h` include, no `miggy::theme` reference). No task in this plan targeted this file; converting it to `Theme.h` is still open work. |
| `DeviceSelector.h/.cpp` | Separate input + output device `ComboBox`es. `ChangeListener` auto-refresh. | No `AudioDeviceSelectorComponent` (decision 01-03). Colours (`applyDarkStyle`) and label fonts now come from `Theme.h`; internal `resized()` is still hand-coded pixel math (splits its own bounds into two label+combo halves) — `MainComponent` places the whole component as a single `FlexBox` item. |
| `ChannelSelector.h/.cpp` + `Audio/ChannelSelect.h` | **APP-H2:** "Guitar input channel" + "Output channels" (stereo pairs) combos on the Audio page. A pick rewrites the `AudioDeviceSetup` (`inputChannels` = ONLY the chosen device channel, `useDefaultInputChannels=false`; outputs = one pair) and goes through `setAudioDeviceSetup`, so it is persisted in `audioDeviceState`. The engine is unchanged: JUCE's CoreAudio callback delivers only the active channels compacted, so `inputChannelData[0]` IS the chosen channel (no RT index to publish). Old settings (default channels) = input 1, outputs 1/2. `ChannelSelect.h` = the pure mapping (tested in `NewcomerTests`). All device selectors report `setAudioDeviceSetup` errors via `onError` -> `showNotice`; `AudioEngine::takeDeviceError()` surfaces the startup `initialise` error. | msg | |
| `Audio/MicPermission.h/.mm` | **APP-M6:** `micpermission::current()` (AVCaptureDevice authorization; JUCE `RuntimePermissions` is a no-op on macOS) + `openSystemSettings()` (Privacy_Microphone). `MainComponent::updateMicPermission` (~2 Hz) swaps the Play "no device" banner and shows a row with an "Open System Settings" button on the Audio page. `deviceConnected` now means "a device is open" (built-in counts); the built-in check only drives hot-plug recovery. | msg | |
| `BufferSizeSelector.h/.cpp` | Buffer-size combo filtered to {32,64,128,256,512} ∩ device-supported. | Colours/fonts now come from `Theme.h`; internal `resized()` remains hand-coded pixel math, same pattern as `DeviceSelector`. |
| `LatencyDisplay.h` | Label for estimated latency plus optional measured loopback latency. | Estimate = (inLatency + bufferSize + outLatency)/sr. The `MEASURE` button arms an optional loopback test that emits a short pulse on output and reports the detected input return when the user has physically routed output to input. Colours/fonts from `Theme.h`. |
| `GlitchIndicator.h` | LED dot; flashes red ~200ms when CPU > 0.85 or `glitchDetected`. | Colours from `Theme.h`. |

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
   (`startRecording`, `startOverdub`, `cancelOverdub`, `undo`, `redo`, `clear`). The *audio thread* only ever
   `tryLock`s — if it can't get the lock it still plays whatever is in `loopBuf` (and keeps recording /
   overdubbing: those paths are ordered by the state/flag stores instead), but it does not write the loop
   (Playing's `canWriteLoop` is false) and defers the post-record seam fades and `lastProcessedState` update to
   the next block that gets the lock. Never make the audio thread block on this lock. `cancelOverdub` (pedal double-tap revert) stores Playing, then sets `TrackState.discardOverdubRamp` (as does `undoOverdub` out of an overdub; `processBlock` reads the flag and `loopState` *after* its try-lock and zeroes the punch-out envelope), then restores `undoBuf` → `loopBuf` under the lock; `undoOverdub`/`redoOverdub` are no-ops unless `undoAvailable`/`redoAvailable` is set and the state is Playing/Overdubbing/Stopped (redo: Playing/Stopped) and they never change Playing/Stopped (undo never starts playback); the audio thread holds the lock for a whole block, so no block is mid-write when the copy runs.
   Seam fades: `stopRecording*` sets `seamFadesPending` before the Playing store; whoever runs first applies the fades exactly once under `bufferSwapLock` — the audio thread's first post-record block, or `startOverdub()` (so `undoBuf` always snapshots the FADED loop; otherwise an overdub started before that block made undo restore an unfaded, clicking seam).
4. **`layerSnapshots` (LoopEngine) is message-thread-only.** Never touch it from `processBlock`.
5. **`currentPlayPos` is owned by the audio thread** (plain int64). Message→audio position
   changes go through `pendingPlayPos` + `hasPendingPlayPos`, adopted at the top of `processBlock`.
   The message thread never writes it (the `stopRecording*` methods only set `pendingPlayPos`). `loopLengthSamples` /
   `recordedSamples` / `maxLoopSamples` are `RelaxedInt64` (relaxed atomics; ordering comes from the `loopState` release/acquire).
   **State transitions are compare-exchange from their source state**: `stop()` (Playing/Overdubbing → Stopped; Armed → Empty via
   `cancelArm`), `resume()` (Stopped → Playing), `startOverdub()` (Playing → Overdubbing), `stopOverdub()` (Overdubbing → Playing) — any other
   state is a no-op, so a stale click or the audio thread's Armed → Recording flip can never be overwritten. A take that closes with
   length 0 returns to Empty (`abortZeroLengthTake`). Declick ghosts are published AFTER the state store (`stop`, `clear`).
6. **`InputPluginChain` is a named, deliberate exception to rule 1** (Phase 8, disabled by
   default): hosted third-party AU/VST3 plugin code runs inside its `processBlock`, and Miggy
   Loops does not control what that code does — this is accepted, not a bug to fix. Everything
   else about it still obeys the contract: topology changes are message-thread-only, the audio
   thread never mutates the graph, and preset switches use a single-writer/single-reader atomic
   gain ramp instead of a lock. See `.planning/TONE-CHAIN-ARCHITECTURE.md` §5.

7. **Drums (M14):** `DrumEngine` is audio-thread code under rule 1 (no allocation/locks/IO; kits and grooves are preloaded
   immutable objects published through `RtHandoff`, whose retired objects are freed only by the message thread via
   `collectGarbage()`). Drums are mixed into the OUTPUT after the tracks consumed the input and must never reach a loop buffer.
8. **Drum plugin (M17):** `InstrumentSource` is the same kind of named exception as rule 6 (hosted third-party `processBlock` on the audio thread) but everything around it is RT-safe: fixed event/note-off arrays, pre-sized `MidiBuffer`/channel buffer, plugin handed over via `RtHandoff` and destroyed only by the message thread (close its editor first via `onBeforeInstrumentUnload`), plugin run only while hits/tail are pending. Latency is compensated in `DrumEngine`, never by delaying other audio.

---

## 6. Key data flows

- **Record press in an inactive exclusive group (F2):** `handleMainButtonTap` (planPress = QueueThenProceed, master exists, target group `instantRecord`) -> `LoopEngine::armRecordingInstant(master, reanchor)` (`TrackState::armMode` 1/2, set before `armSerial`) + `requestSwitch(grp, TIMING_RECORD_NOW)`. Audio thread: `GroupRuntime::plan` fires the Change at block offset 0 (outgoing forced to a 10 ms cut); the Armed track plans start = latency compensation, phase origin = `timeline.clock` (not a boundary); `AudioEngine` counts an instant Armed track as "timeline running" and, for armMode 2 with no drums running, resets `rtClock` to 0 (re-anchor). Mirror: `Tests/gig/GigController.h`. Spec: groups design, "Recording into an inactive group".
- **Record handoff (F3):** same entry, but another set group has a track RECORDING (`otherSetGroupRecording`): `planPress` returns `HandoffThenProceed` (Empty target + `instantRecord`; else still `Refuse`). `MainComponent::handOffRecordingTracks(grp)` closes those recordings via `closeRecording(track, nearest=true)` (first loop: sets the master like a normal stop; later loop: `LoopEngine::stopRecordingQuantized(master, max, nearest)` = nearest multiple) and `stopOverdub()`s overdubbing ones, then falls through into the F2 path (master now exists -> `armRecordingInstant` + `TIMING_RECORD_NOW`). Also `groups::freeSiblingHint` + `MainComponent::exclusiveHintGroup/updateExclusiveHint` (Free-next-to-lone-Exclusive hint with a one-click button). Mirrored in `GigController.h` (`closeRecording`, `handOffRecordingTracks`, `exclusiveHintGroup`).

- **Audio in → out (every block):** `AudioEngine` clears outputs → solo-detect pass → for each of
  4 tracks, route all to the real output (mute/solo = ramped gain 0, B5) and call `LoopEngine::processBlock` with
  `inputGain` (record/overdub level), the track `volume` as playback gain (scales the loop on
  output only, never what gets recorded), and a once-only monitor gain → compute input peak → store to `AudioState`.
- **User action (R key):** `MainButton` first key-down → `onSingleTap` → `MainComponent::handleMainButtonTap`
  → `LoopEngine` transition (e.g. `startRecording`) → flips `TrackState.loopState`.
- **User action (pedal tap/hold/double-tap):** `MidiPedalController::handleIncomingMidiMessage` (MIDI thread)
  → `parsePedalMidiMessage` → `PedalLayout::match` (atomic layout snapshot) → `callAsync` to the message
  thread → the matching button's `PedalGestureRecognizer` resolves Tap/Hold/DoubleTap → the layout's
  action for that gesture → `MainComponent::onPedalAction` → `handleMainButtonTap(trackIndex)` /
  `clearTrack` / `stop()` + DoubleTap revert (see `PedalDoubleTapPlan.h`) / undo / stop-all / select track …
  → flips `TrackState.loopState`, same as mouse/keyboard.
- **Pedal Setup (M3, page in M7):** sidebar → `PedalSetupPage` hosting `PedalSetupPanel` (`Source/UI/`) edits a `PedalLayout`
  copy; each edit → `MainComponent::onPedalPageEdited`: default layout → `applyPedalLayout` (saves JSON to `PropertiesFile`
  key `pedalLayout`, then `MidiPedalController::setLayout`); if the active song has a pedal override the edit is saved into
  the song instead. `syncPedalLayout()` picks override vs default whenever the song changes. Learn: panel → `startLearning` → raw MIDI → `PedalLearner`. Spec:
  `docs/superpowers/specs/2026-10-24-pedal-setup-design.md`.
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
6. **MOSTLY FIXED: no design system.** The "Tape Deck" design system now exists: `Theme.h` is the
   colour/type/spacing token source for every component this redesign touched, `MiggyLookAndFeel` is
   a custom `LookAndFeel_V4` subclass set once on `MainComponent`, and top-level/per-row layout uses
   fluid `FlexBox` instead of hand-coded pixel math (see §4). Two things not converted: `DeviceSelector`/
   `BufferSizeSelector` still do internal pixel-math layout of their own label+combo pairs (only their
   colours were restyled), and `InputMeterComponent` was not touched at all — it still has its
   original hard-coded hex literals (see its §4 row). Not a fully closed item.
7. **FIXED: `juce_animation` is now linked and used.** `CMakeLists.txt` links `juce::juce_animation`.
   `ReelPlayhead` (state-colour crossfade) and `TrackRowComponent` (lane-select highlight glide) each
   drive a `juce::Animator` (via `ValueAnimatorBuilder` + `Easings`) with a `juce::VBlankAnimatorUpdater`.
   The pre-existing recording pulse / clear flash / input meter decay remain the older manually-coded,
   time-based-in-the-60fps-timer style — they were not converted to `juce_animation`.
8. **ADDRESSED (visual pass): Tape Deck aesthetic built.** Warm oxide/amber palette, a per-track
   circular `ReelPlayhead` (state-coloured outline + segmented spokes + independent position sweep),
   vertical faders, and deck-style mute/solo toggles all exist now (see §4). This was a visual/layout
   redesign only — no functional change — and does not close out every REQUIREMENTS.md UI-* item for
   the full Phase 6 scope (e.g. no CPU meter).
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

**Built:** RC-style phase-aligned later loops (queued start on master boundary), device I/O + persistence, lock-free passthrough monitoring, 1–4 track record/play/
overdub/undo/redo, per-track vol/mute/solo, quantized multi-track lengths, input meter, latency
estimate, glitch indicator, 4-track UI styled with the "Tape Deck" design system (`Theme.h` /
`MiggyLookAndFeel` / `ReelPlayhead` / fluid `FlexBox` layout — see §4).

**Not built (see REQUIREMENTS.md / ROADMAP.md):** MIDI control
& mapping (Phase 5), CPU meter and any remaining Phase 6 "User Interface" items beyond the Tape
Deck visual/layout pass, stem export and autosave/crash recovery (rest of Phase 7; save/load is M6, see §4), AU/VST plugin hosting &
per-track FX (deferred to v2).

---

## 10. Where to look first (by task)

- **Changing audio behavior / latency:** `Source/Audio/AudioEngine.cpp` (mix loop),
  `Source/Audio/LoopEngine.cpp` (per-track DSP + state). Respect §5.
- **Changing controls / timing of actions:** `Source/UI/MainButton.cpp` + `MainComponent::keyPressed`
  / `handleMainButtonTap`.
- **Adding/debugging pedal input:** `Source/Midi/MidiPedalController.cpp` (MIDI thread → message thread
  hop, device enable), `Source/Midi/PedalGestureRecognizer.cpp` (tap/hold/double-tap timing),
  `PedalLayout.cpp` (mapping/matching/JSON), `PedalLearner.cpp`, `MainComponent::onPedalAction` (action dispatch), `Source/UI/PedalSetupPanel.cpp`. Respect §5.
- **Restyling / animations / dashboard:** `Source/UI/*` paint methods; colours/fonts come from
  `Theme.h`, shared widget chrome from `MiggyLookAndFeel` (already set on `MainComponent`), and
  `juce_animation` is already linked in `CMakeLists.txt` (see `ReelPlayhead`/`TrackRowComponent`
  for the existing `juce::Animator` usage pattern).
- **Tones / tone switching:** `Source/Tone/*`, `ToneStrip.cpp` (UI + persistence), `InputPluginChain::switchToPreset` (§4 Tones). Respect the `graphIdle` rule in §5.
- **Groups / switching:** `Source/Audio/Groups.h` (pure logic), `AudioEngine::executeGroupEvent` + the
  `runBlockWithEvents` split in the IOProc, `LoopEngine::section*`, `MainComponent::{handleMainButtonTap,applyGroupsConfig,switchToGroup,stepGroups}`.
- **Songs / set lists / sidebar:** `Source/Songs/*` (pure + tests in `Tests/SongsTests.cpp`), `MainComponent::{setupSongs,showPage,syncPedalLayout}` + the `SongHost` overrides, `Source/UI/{Sidebar,SongsPage,TonesPage,PedalSetupPage,AudioPage}`. Pedal `NextSong`/`PrevSong` → `SongController::stepSong`.
- **Tempo / metronome / count-in:** `Source/Audio/TempoGrid.h` (math), `AudioEngine::renderClick` + count-in block at the top of the IOProc, `LoopEngine` Armed `holdArm`/`forcedStartIn` and `stopRecordingToGrid`, `MainComponent` (Tempo section), `Source/UI/TempoStrip.h`.
- **Drums:** `Source/Drums/*` (engine/sampler/player), `AudioEngine::renderClick` + count-in block (grid hook), `MainComponent::{setupDrums,setDrumTempo,handleMainButtonTap}` (record press path), `Source/UI/DrumsPage.*`, `tools/drums/*` (content pipeline), `Tests/Drum*Tests.cpp`. Drum plugin source (M17): `Source/Drums/DrumInstrument.*`, `DrumNoteMap.*`, `DrumController::{syncInstrument,loadInstrumentAsync}`.
- **Tone guides (M19):** `Assets/ToneGuides/guides.json`, `Source/ToneGuides/*`, `Source/UI/ToneGuidesPage.*`, `Tests/ToneGuidesTests.cpp`; wiring in `MainComponent::setupDrums` (`toneGuidesPage`) and `showPage`.
- **Sessions:** `Source/Session/*`, `LoopEngine::{captureForSave,installLoop,getContentRevision}`, `MainComponent::{setupSessions,applyLoadedSession}`.
- **Adding a feature:** check `.planning/ROADMAP.md` for the phase, then the matching
  `.planning/phases/NN-*/` for plans, context, and research.
