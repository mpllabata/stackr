# Stackr architecture

Stackr is a native macOS live looper for guitarists (JUCE 8, C++17, CMake). This document explains how
it is put together and why. It is the short, public version of [CODEMAP.md](CODEMAP.md), which is the
file-by-file wiring reference used while developing.

Size: roughly 30k lines under `Source/`, 16k under `Tests/`.

## Design goals

1. **Never glitch on stage.** The record / play / overdub path must be real-time safe and must not
   depend on anything the UI, a plugin scanner or the disk is doing.
2. **Boss RC-style workflow.** One master loop defines the bar; later loops snap to it; groups
   switch between sections at loop end, on the bar or instantly.
3. **Hostable tone.** Loops record what the player hears, so a third-party AU/VST3 amp sim sits
   *before* the loopers, and a misbehaving plugin must not be able to take the app down at scan time.

## Threads

```mermaid
flowchart LR
    subgraph MSG["Message thread (JUCE UI)"]
        UI["MainComponent + UI pages<br/>60 fps Timer"]
        CTRL["Session / Song / Tone / Drum controllers"]
    end
    subgraph MIDI["MIDI thread"]
        PEDAL["MidiPedalController<br/>parse + gesture timing"]
    end
    subgraph RT["Audio thread (Core Audio IOProc)"]
        ENG["AudioEngine::audioDeviceIOCallback"]
        CHAIN["InputPluginChain (hosted AU/VST3)"]
        LOOPS["4 x LoopEngine"]
        DRUMS["DrumEngine / metronome"]
    end
    subgraph BG["Background workers"]
        POOL["ThreadPool: session WAV I/O,<br/>drum kit load, plugin load"]
        SCAN["Scanner thread"]
    end
    CHILD(["Child process:<br/>same executable, --scan-plugin"])

    UI -- "state transitions (atomics, short tryLock-guarded swaps)" --> LOOPS
    PEDAL -- "callAsync" --> UI
    LOOPS -- "TrackState / AudioState atomics" --> UI
    ENG --> CHAIN --> LOOPS
    ENG --> DRUMS
    CTRL -- "RtHandoff: publish immutable object" --> DRUMS
    CTRL --> POOL
    SCAN -- "spawns, polls with timeout" --> CHILD
    SCAN -- "results via callAsync" --> UI
```

| Thread | Owns | Rules |
|---|---|---|
| **Audio** (Core Audio IOProc) | `AudioEngine`'s callback, `LoopEngine::processBlock` x4, metronome/drum rendering, the hosted plugin chain | No allocation, locks, syscalls, logging or `juce::String`. Only atomics and `SpinLock::tryLock`. |
| **Message** (JUCE UI) | All UI, controllers (sessions, songs, tones, drums, groups), state transitions such as "start recording" | Calls `LoopEngine` transition methods directly; polls atomics at 60 fps for display. |
| **MIDI** | `MidiPedalController::handleIncomingMidiMessage` | Does the minimum (match a button, timestamp) and hops to the message thread with `callAsync`. Never touches the audio thread. |
| **Workers** | Session WAV encode/decode and resampling, drum kit loading, plugin-scan walker | Results are handed back through `callAsync`; the audio thread never waits for them. |
| **Scanner child process** | Probing one plugin's descriptions | A separate OS process (the app's own executable launched with `--scan-plugin`), so a crashing plugin cannot take Stackr down. |

## Lock-free state

There is deliberately **no command queue and no triple buffer**. The control path is: the message thread calls
a `LoopEngine` method, which flips atomics in that track's `TrackState`; the audio thread reads them on
the next block. The state-out path is the reverse: the audio thread writes `AudioState` / `TrackState`
atomics (meters, positions, latency, glitch flag) and the UI timer polls them.

- [`Source/Audio/TrackState.h`](Source/Audio/TrackState.h): one struct of atomics per track. Independent value
  fields (volume, mute, solo, positions) use `memory_order_relaxed`. Fields that *publish other data* use
  acquire/release: `loopState` (so the audio thread sees consistent buffers after a transition),
  `hasPendingPlayPos`, `armSerial` and the `align*` flags.
- [`Source/Audio/AudioState.h`](Source/Audio/AudioState.h): device-level atomics (peak, gains, latency,
  sample rate, buffer size, glitch flag, `prepareEpoch`).
- Buffer swaps for undo/redo/save use a `juce::SpinLock` that the message thread *takes* and the audio thread
  only *tries* (`ScopedTryLockType`): if the swap is in progress the audio thread keeps playing the old data
  instead of waiting.
- Large objects the audio thread needs (e.g. a new drum kit) are published with
  [`RtHandoff<T>`](Source/Drums/RtHandoff.h): the message thread publishes an immutable object, the audio
  thread adopts it at a block boundary and moves the previous one to a "retired" slot so it is never freed
  on the audio thread; the message thread collects it later.
- Compare-exchange on `loopState` resolves races where the audio thread arms-to-recording at the same moment
  the UI cancels.

## Real-time rules and how they are enforced

The rules (no allocation / locks / syscalls / logging in `processBlock`) are enforced by construction and by test:

- **Construction.** Loop buffers (`MAX_LOOP_MINUTES = 5`), the 200 ms raw-input history ring, metronome click
  buffers and drum voices are all allocated in `prepare()`, never in the callback. Plain-data plans (e.g.
  the group `BlockPlan`) are POD so the audio thread builds them without allocation.
- **Review contract.** Every RT entry point is commented "REAL-TIME SAFE" with what it may touch, and
  [CODEMAP.md section 5](CODEMAP.md) is the concurrency contract that contributions are reviewed against
  ([CONTRIBUTING.md](CONTRIBUTING.md)).
- **Tests.** `DrumSoundTests` installs an `operator new` counter and asserts the drum render path allocates nothing
  on the audio thread. The virtual-gig harness (below) drives the *real* `AudioEngine` callback with odd and
  jittering block sizes and checks every block for clicks, dropouts, drift and stuck states.
- **Sanitizers.** CI builds the tests with AddressSanitizer + UndefinedBehaviorSanitizer (see
  [.github/workflows/ci.yml](.github/workflows/ci.yml)).
- **One known, documented exception:** hosted third-party plugin code runs inside the audio callback. Stackr cannot
  control its real-time behaviour; that is inherent to hosting a plugin in the monitoring path.

## Module map

| Directory | Contents |
|---|---|
| `Source/Audio/` | `AudioEngine` (device, IOProc, mix, metering), `LoopEngine` (per-track state machine, record/play/overdub/undo), `RcSync.h` (pure sync math), `Groups` (pure group/section logic), `TempoGrid` + `Metronome`, `Declick` (fade "ghosts" for stop/clear/undo), `InputPluginChain` (plugin hosting), `PluginScan` (out-of-process probing) |
| `Source/Drums/` | Drum machine: pattern parser, sampler with velocity layers and round-robin, drum bus, optional third-party drum instrument |
| `Source/Midi/` | Pedal parser, gesture recognizer (tap / hold / double-tap), MIDI-learn, layouts |
| `Source/Session/` | `.stackr` bundles: JSON model + 32-bit float WAV per track ([format](docs/session-format.md)) |
| `Source/Songs/`, `Source/Tone/` | Songs, set lists, saved tones and tone switching |
| `Source/UI/` | The "tape deck" UI: `deck/` (lanes, group blocks, play view), pages, look and feel |
| `Tests/` | One executable per module, plus `Tests/gig/` (virtual gig) |
| `tools/` | Content pipeline for drum kits/grooves, screenshot helpers |

Pure logic (`RcSync`, `Groups`, `TempoGrid`, `PedalLayout`, `SessionModel`, ...) is kept free of JUCE audio
types and atomics so it is unit-testable in isolation; the engine classes are thin wrappers that apply it.

## Loop timing

- **Master loop.** The first loop recorded defines the master length. `AudioEngine` runs an audio-thread
  master clock; every `LoopEngine::processBlock` receives a `MasterTimeline` snapshot.
- **RC-style sync** ([`RcSync.h`](Source/Audio/RcSync.h)). Later loops are *armed* and begin recording on the
  exact master-boundary sample inside the block (`Empty -> Armed -> Recording`). A press up to 80 ms *after* a
  boundary still starts at that boundary, using the raw-input history ring to back-fill the audio. A stop is
  snapped to a whole multiple N of the master length: a stop less than 25% past a multiple snaps down
  (late press), otherwise up. There is no fixed cap on N beyond the 5-minute buffer.
- **Latency compensation.** The round-trip latency (a loopback measurement if available, else the device's
  estimate, plus the hosted plugin's reported latency, each clamped to 40 ms) shifts synced recording starts
  and the write position of overdubs so loops line up with what the player *heard on the beat*.
- **Tempo grid.** Optional set tempo, metronome and count-in are rendered *after* all tracks have consumed the
  input, so the click can never be recorded. Drums publish their own beat grid; the count-in can come from the drums.
- **Groups.** Tracks belong to groups A-D (Free, Exclusive or Step). Each block `AudioEngine` builds a context
  and plans changes; the block is rendered in parts around planned events (switch at loop end / next bar /
  immediate, with cut / fade / let-finish for the outgoing loops). Declick ghosts avoid clicks on every transition.

## Plugin hosting safety

The input chain hosts AU and VST3 plugins via JUCE's `AudioProcessorGraph`. Third-party plugins are the main
way a live app dies, so:

- **Out-of-process scanning.** A plugin is only *probed* in a child process: Stackr relaunches its own
  executable with `--scan-plugin <format> <path>`. `Source/Main.cpp` dispatches that before any window or audio
  device exists. The child writes the plugin description as XML and exits.
- **Crash guard and blacklist.** If the child crashes, hangs (bounded timeout, then killed) or writes garbage,
  the plugin goes into a persisted blacklist and is never offered again unless the user retries it. A timeout
  caused by a licence dialog is reported as such, not as a crash, and Intel-only bundles on an arm64 host are
  detected from the Mach-O header and never spawned.
- **Loading** a chosen plugin still happens in-process (it has to, for latency). Bus layouts are negotiated
  (mono / stereo combinations, sidechain off), tone switches use a mute-swap-unmute ramp, and a watchdog gives
  up after a bounded number of retries instead of looping forever.
- Details: [docs/superpowers/specs/2026-10-24-plugin-safety-design.md](docs/superpowers/specs/2026-10-24-plugin-safety-design.md),
  [docs/design/tone-chain.md](docs/design/tone-chain.md).

## Testing strategy

- **Unit suites.** 23 standalone `assert()`-based executables (one per module) registered with CTest; each target forces
  `-UNDEBUG` so asserts stay live in every build type. They cover the loop engine, sync math, groups, tempo,
  sessions, songs/tones, pedal parsing/gestures/layouts, drums, the plugin scanner (including real child processes
  that crash or hang) and the plugin chain.
- **Virtual gig.** `VirtualGigTests` plays whole gigs offline through the **real** `AudioEngine` callback at 48 kHz
  with a synthetic guitar and a fake plugin, driven by a mirror of the app's pedal/keyboard decision logic.
  63 scenarios (one CTest case each) cover sync, groups, drums, tones, sessions, device restarts, a block-size sweep
  (64 to 1024 plus odd and jittering sizes) and 10-minute drift/stress runs. Per-block checkers flag clicks,
  dropouts, output mismatch, drift, stuck states, level problems and the metronome leaking into a recording. A
  positive-control scenario corrupts the output on purpose and fails if a checker does *not* fire.
  See [docs/testing/virtual-gig.md](docs/testing/virtual-gig.md).
- **Manual QA.** Things only a human with a guitar can judge are in [docs/testing/manual-qa.md](docs/testing/manual-qa.md).

Known limitation: `Tests/gig/GigController.h` mirrors the decision logic in `MainComponent` rather than calling it
(extracting it would be a large refactor), so the two must be changed together.
