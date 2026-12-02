# Stackr

**A native macOS live looper for guitarists, written in C++17 with JUCE: four synced loop tracks, a hosted amp-sim
plug-in chain, a MIDI foot-pedal workflow and a drum machine, built around a real-time-safe audio engine.**

<!-- TODO(demo): record a 20-40 s screen capture with guitar audio (building a loop, adding a layer, switching a
     group, a drum fill) and save it as docs/media/demo.gif (keep it under ~10 MB), or upload a video to the
     GitHub release and link it here. Remove this comment and the "coming soon" line when done. -->
![Stackr demo](docs/media/demo.gif)

*Demo clip coming soon.*

| Play screen | Groups | Drums |
|---|---|---|
| ![Play screen](docs/screenshots/play-screen.png) | ![Groups](docs/screenshots/groups-page.png) | ![Drums](docs/screenshots/drums-page.png) |

> **Status:** v0.1.0, a personal project. It is used live by its author but has rough edges, and it has been
> tested on one machine and one audio interface. macOS only. See [CHANGELOG.md](CHANGELOG.md).

## Features

- 4 loop tracks: record, play, overdub, undo/redo, clear; per-track volume, mute, solo
- Boss RC-style sync: later loops start and stop on the first loop's boundary (any whole multiple of it)
- Tempo grid: set or tap a BPM, metronome click (never recorded), count-in
- Groups A-D: Free, Exclusive (verse/chorus switching at loop end, next bar or instantly; cut, fade or let ring) or
  Step (play N times, then hand over, manual or automatic)
- Drums: 54 grooves (rock, indie, blues, jazz and more) on sampled kits, fills on the pedal, count-in from the drums;
  drums are never recorded into loops. Can also drive your own drum plug-in.
- Low-latency monitoring: sub-5 ms round trip on Core Audio with 64-sample buffers (measured on the author's interface)
- MIDI foot pedal: learn any pedal (CC / note / program change), map tap / hold / double-tap per button; hot-plug
  for audio and MIDI devices
- Input tone chain: host an AU or VST3 plug-in (e.g. Guitar Rig 7) so loops record exactly what you hear; save tones
  and step through them from the pedal
- Songs and set lists: each song carries its tones, groups, drums, tempo and pedal layout
- Session save/load as `.stackr` bundles with one WAV per track ([format](docs/session-format.md))
- "Tape deck" stage UI

## Engineering highlights

- **Real-time-safe audio path.** No allocation, locks, syscalls or logging in the audio callback; buffers are
  pre-allocated, and the one lock the audio thread touches is only ever *tried*. A test counts `operator new` on the
  audio thread to prove the drum render path allocates nothing
  ([`Tests/DrumSoundTests.cpp`](Tests/DrumSoundTests.cpp)).
- **Lock-free cross-thread state.** Per-track atomics with deliberate memory ordering (acquire/release only where a
  value publishes other data) in [`TrackState.h`](Source/Audio/TrackState.h) and
  [`AudioState.h`](Source/Audio/AudioState.h); an RT hand-off primitive that never frees on the audio thread
  ([`RtHandoff.h`](Source/Drums/RtHandoff.h)).
- **Sample-accurate loop sync.** Pure, unit-tested timing math ([`RcSync.h`](Source/Audio/RcSync.h)): starts land on
  the exact master-boundary sample, late presses are back-filled from a raw-input history ring, and round-trip plus
  plug-in latency is compensated.
- **Crash-proof plug-in scanning.** Plug-ins are probed in a child process (the app re-launching itself), so a
  plug-in that crashes during scanning never takes the app down: crashers are blacklisted, while hangs (e.g. licence
  dialogs) and Intel-only binaries are reported and retried on the next scan
  ([`PluginScan.h`](Source/Audio/PluginScan.h)). Loading and state restore of the chosen plug-in are guarded too: if
  the app dies mid-load, the next launch starts without that plug-in and says which one it was.
- **A virtual-gig test harness.** Whole performances are played through the real `AudioEngine` offline, and per-block
  checkers look for clicks, dropouts, drift and stuck states ([`Tests/gig/`](Tests/gig),
  [docs](docs/testing/virtual-gig.md)).
- **Pure logic split from the engine.** Groups, tempo, pedal layouts, sessions and sync math are JUCE-free and tested
  in isolation.
- **CI with sanitizers.** Every push builds the tests and runs them under ASan + UBSan
  ([`ci.yml`](.github/workflows/ci.yml)).

## Architecture

Threads, lock-free state, the real-time rules, loop timing and plug-in safety are described in
[ARCHITECTURE.md](ARCHITECTURE.md). [CODEMAP.md](CODEMAP.md) is the detailed file-by-file wiring reference.

## Testing

- **23 unit/integration suites** (CTest, one executable per module) plus the **virtual-gig harness with 63 scenarios**:
  86 CTest cases in total.
- Run them:

```bash
cmake --build build --config Debug --target StackrTests
HOME="$(mktemp -d)" ctest --test-dir build -C Debug --output-on-failure -j4
```

  (`HOME` points at a temp folder so tests never touch real Stackr settings. The virtual-gig scenarios take about 30 s.)
- Things only a human can judge (feel, sound, hardware): [docs/testing/manual-qa.md](docs/testing/manual-qa.md).

## Keyboard

| Key | Action |
|-----|--------|
| `1`–`4`, `↑`/`↓` | Select track |
| `←`/`→` | Track volume |
| `Space` | Stop all / resume all |
| `⌘Z` / `⌘⇧Z` | Undo / redo overdub |
| `⌫` | Clear track |
| `⌘⇧⌫` | Clear all tracks |
| `N` | Next section |
| `T` / `M` | Tap tempo / metronome on-off |
| `⌘N` `⌘O` `⌘S` `⌘⇧S` | New / open / save / save as session |

## Install

**Easiest:** download `Stackr.zip` from the [latest release](https://github.com/mpllabata/stackr/releases/latest),
unzip, and drag `Stackr.app` into Applications (then see *First launch on macOS* below).

**From source, one command** (builds Release and installs to `/Applications/Stackr.app`):

```bash
git clone https://github.com/mpllabata/stackr.git && cd stackr && scripts/install.sh
```

## Build (development)

Requirements: macOS 14+, Xcode 15+, CMake 3.25+. JUCE is a git submodule.

```bash
git clone --recurse-submodules https://github.com/mpllabata/stackr.git
cd stackr
# already cloned without submodules?  git submodule update --init --recursive
cmake -B build -G Xcode
cmake --build build --config Debug
open "build/MiggyLoops_artefacts/Debug/Stackr.app"
```

The internal target/project name is still `MiggyLoops`; the shipped app is `Stackr.app`.
`scripts/package-release.sh` builds a Release app and zips it.

## First launch on macOS

Release builds are **ad-hoc signed, not notarized** (there is no paid Apple Developer ID behind this project), so
Gatekeeper will block the first launch of a downloaded copy:

1. Unzip and move `Stackr.app` to `/Applications`.
2. Right-click (or Control-click) the app, choose **Open**, then **Open** again in the dialog; or
3. try to open it once, then go to **System Settings > Privacy & Security** and click **Open Anyway**.

Stackr will ask for microphone access (that is how macOS gates audio-interface input).
Building from source avoids the Gatekeeper prompt.

## Compatibility

- **Tested:** Guitar Rig 7 (AU/VST3) as the hosted tone plug-in, on macOS with a Core Audio interface and a
  MIDI foot controller.
- **Should work, untested:** Blue Cat's Free Amp, Neural Amp Modeler (AU/VST3), AmpliTube 5 CS; drum instruments
  Sitala, MT Power Drum Kit 2 and Steven Slate Drums Free. Plug-ins that need a licence/login dialog on first load
  may time out during scanning. Intel-only (Rosetta) plug-ins cannot load in the arm64 app; the scanner reports them as such.

## Roadmap

| Milestone | Scope |
|---|---|
| v0.2 Plugin breadth | Verified compatibility list of free plug-ins; host playhead/tempo/MIDI to plug-ins; optional stereo looping; off-thread plug-in loading |
| v0.3 First-run experience | Setup wizard, splash and safe mode, unified Settings |
| v0.4 Robustness | Double-buffered undo/redo, smaller loop memory footprint, interface hot-plug recovery, session autosave and crash restore |
| v0.5 Tone without plug-ins | Built-in Neural Amp Modeler support |
| Later | Developer ID signing and notarization, auto-updates, track sections |

## How it was built

Designed, directed and play-tested by me on my own rig; much of the implementation, code review and test writing
was done with AI coding assistants (Claude, Codex, Gemini) working to the architecture and real-time rules in
[ARCHITECTURE.md](ARCHITECTURE.md). Every change went through review and the automated test suite.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence and credits

Stackr is licensed under the [GNU AGPL v3](LICENSE). It is built on [JUCE](https://juce.com), used under JUCE's AGPLv3
licence option. Third-party plug-ins you load (e.g. Guitar Rig) are your own and are not distributed with Stackr.

- **Drum patterns:** derived from the **Groove MIDI Dataset** (Google LLC, CC BY 4.0); 24 grooves are self-authored.
- **Drum kits:** **MuldjordKit**, **CrocellKit** and **DRSKit** from [DrumGizmo.org](https://drumgizmo.org) (CC BY 4.0);
  the Electro kit is synthesised for Stackr (no third-party audio). Drum samples provided by DrumGizmo.org.
  Full credits, the changes made and licence texts: [`Assets/Drums/CREDITS.md`](Assets/Drums/CREDITS.md) and
  [`Assets/Drums/LICENSES/`](Assets/Drums/LICENSES).
- **Fonts:** Barlow, Barlow Condensed and JetBrains Mono, SIL Open Font License 1.1
  ([`Assets/Fonts/`](Assets/Fonts) includes the licence texts).
