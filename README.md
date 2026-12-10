# Stackr

[![CI](https://github.com/mpllabata/stackr/actions/workflows/ci.yml/badge.svg)](https://github.com/mpllabata/stackr/actions/workflows/ci.yml)
[![License: AGPL v3](https://img.shields.io/badge/license-AGPL--3.0-blue.svg)](LICENSE)
![Platform: macOS](https://img.shields.io/badge/platform-macOS%2014%2B-lightgrey)
![C++17 · JUCE 8](https://img.shields.io/badge/C%2B%2B17-JUCE%208-orange)

**A native macOS live looper for guitarists, written in C++17 with JUCE: four synced loop tracks, a hosted amp-sim
plug-in chain, a MIDI foot-pedal workflow and a drum machine, built around a real-time-safe audio engine.**

[![Stackr explainer: how it works in 66 seconds](docs/media/explainer.gif)](docs/media/stackr-explainer.mp4)

*A 66-second animated explainer of how Stackr works ([full video, MP4](docs/media/stackr-explainer.mp4)).
A live playing demo with guitar audio is still to come.*

| Play screen | Groups | Drums |
|---|---|---|
| ![Play screen](docs/screenshots/play-screen.png) | ![Groups](docs/screenshots/groups-page.png) | ![Drums](docs/screenshots/drums-page.png) |

> **Status:** v0.1.1, a personal project. It is used live by its author but has rough edges, and it has been
> tested on one machine and one audio interface. macOS only. See [CHANGELOG.md](CHANGELOG.md).

## How it works

Stackr is a looper pedal that lives in your Mac. You plug your guitar into an audio interface, play a phrase, and
Stackr repeats it while you play over the top. Each new layer locks in time with the first one.

```mermaid
flowchart LR
    G["Guitar"] --> IO["Audio interface<br/>(Core Audio, 64-sample buffers)"]
    IO --> TONE["Tone chain<br/>your AU / VST3 amp sim"]
    TONE --> L1["Track 1"] & L2["Track 2"] & L3["Track 3"] & L4["Track 4"]
    L1 & L2 & L3 & L4 --> MIX["Mix<br/>volume · mute · solo"]
    DR["Drums + click"] -. "added after the loopers,<br/>never recorded" .-> MIX
    MIX --> OUT["Speakers / headphones"]
```

1. **Your tone first.** The guitar goes through the amp-sim plug-in you pick (e.g. Guitar Rig 7) *before* the
   loopers, so every loop sounds exactly like what you heard while playing it.
2. **The first loop sets the length.** Tap a pedal to record, tap again to close the loop. That length becomes the
   master loop that everything else follows.
3. **Every other layer snaps to it.** Press a bit early and the track waits (*armed*) and starts exactly on the next
   loop point. Press up to 80 ms late and it still starts on the beat: Stackr keeps a short buffer of what you just
   played and fills in the start. Stops snap to a whole number of master loops, and the interface and plug-in
   latency is compensated so layers line up with what you heard.
4. **Overdub, undo, redo.** Tap a playing track to overdub on top of it; undo removes the last layer.
5. **Arrange songs with groups.** Put tracks in groups A-D:

   | Mode | What it does | Typical use |
   |---|---|---|
   | **Free** | Plays alongside everything, never stopped by other groups | A bass line or pad under the whole song |
   | **Exclusive** | One exclusive group at a time; starting one hands over from the other | Verse ↔ chorus |
   | **Step** | Plays its turn (N times), then hands over to the next step, by pedal or automatically | Intro → verse → chorus → outro |

   Changes happen at the loop end, on the next bar or instantly, and the outgoing loops can cut, fade or ring out.
6. **Drums and click stay out of your loops.** The metronome, count-in and drum machine are mixed in *after* the
   loopers have taken the input, so they can never be recorded by accident.
7. **Play hands-free.** Learn any MIDI foot controller by pressing a button. Each button gets three gestures
   (tap, hold, double-tap), each mapped to any action. Devices can be unplugged and plugged back in mid-set.
8. **Save it as a song.** A song keeps its tones, groups, drums, tempo and pedal layout; sessions save as `.stackr`
   bundles with one WAV per track.

Behind the stage view, the audio engine follows strict real-time rules: no allocation, no locks and no system calls
in the audio callback, with threads talking through lock-free atomics. Plug-ins are scanned in a separate process,
so one that crashes can't take the app down. See [Engineering highlights](#engineering-highlights) below and
[ARCHITECTURE.md](ARCHITECTURE.md) for the details.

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

v0.1 works on stage today, but there is plenty of room left. The engine was built so that new plug-ins and systems
plug in around the real-time core without changing it: the tone chain, drum machine and group logic are each
separate modules behind narrow interfaces.

| Milestone | Scope |
|---|---|
| v0.2 Plugin breadth | Verified compatibility list of free plug-ins; host playhead/tempo/MIDI to plug-ins; optional stereo looping; off-thread plug-in loading |
| v0.3 First-run experience | Setup wizard, splash and safe mode, unified Settings |
| v0.4 Robustness | Double-buffered undo/redo, smaller loop memory footprint, interface hot-plug recovery, session autosave and crash restore |
| v0.5 Tone without plug-ins | Built-in Neural Amp Modeler support |
| Later | Track sections (drag a loop to split it into song parts), loop FX (reverse, one-shot, per-track effects), Developer ID signing and notarization, auto-updates |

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
