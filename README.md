# Stackr

A native macOS live looper for guitarists. Plug into an audio interface, stomp a MIDI pedal, and
stack loops on four tracks with ultra-low-latency monitoring. Stage smoothness comes first:
nothing that risks a glitch in the record/play/overdub path ships.

> Status: **early, pre-release.** It is used live by its author but has rough edges.
> See [TESTING.md](TESTING.md) for what is built and what still needs hardware verification.

## Features

- 4 loop tracks: record, play, overdub, undo/redo, clear; per-track volume, mute, solo
- Boss RC-style sync: later loops start and stop on the first loop's boundary (1–8× multiples)
- Tempo grid: set or tap a BPM, metronome click (never recorded), count-in
- Drums: 54 grooves (rock, indie, blues, jazz + more; dataset-derived and self-authored, incl. 12/8 and shuffle) on a sample-based kit, preview and drag-to-song browser, count-in from the drums, fills on the pedal (never recorded into loops)
- Groups (Boss RC-style): put tracks in groups A–D — Free, Exclusive (verse/chorus switch at loop end, bar or instantly; cut, fade or let ring) or Step (play N times, then hand over, manual or automatic)
- Sub-5 ms round-trip monitoring on Core Audio (64-sample buffers)
- MIDI foot pedal: learn any pedal (CC / note / program change), map tap / hold / double-tap per
  button; hot-plug for audio and MIDI devices
- Input tone chain: host an AU / VST3 plugin (e.g. Guitar Rig 7) so loops record exactly what you
  hear; save tones and step through them from the pedal; crash-safe out-of-process plugin scanning
- Songs and set lists: each song carries its tones, groups, drums, tempo and pedal layout
- Session save/load (`.stackr` bundles with WAV per track — see [docs/session-format.md](docs/session-format.md))
- "Tape deck" stage UI with a sidebar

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

## Build

Requirements: macOS 13+, Xcode 15+, CMake 3.25+.

```bash
git clone --recurse-submodules <this repo>
cd stackr
cmake -B build -G Xcode
cmake --build build --config Debug
open "build/MiggyLoops_artefacts/Debug/Stackr.app"
```

Tests:

```bash
cd build && ctest -C Debug --output-on-failure
```

The internal target/project name is still `MiggyLoops`; the shipped app is `Stackr.app`.

## Architecture

[CODEMAP.md](CODEMAP.md) is the wiring reference: threads, the real-time concurrency contract,
module map and danger zones. Read it before touching the audio path.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

Stackr is licensed under the [GNU AGPL v3](LICENSE). It is built on [JUCE](https://juce.com),
used under JUCE's AGPLv3 licence option. Third-party plugins you load (e.g. Guitar Rig) are
your own and are not distributed with Stackr.

## Third-party content (drums)

The drum patterns are derived from the **Groove MIDI Dataset** (Google LLC, CC BY 4.0) and the Studio, Rock, Vintage and Jazz kits
are **MuldjordKit**, **CrocellKit** and **DRSKit** from DrumGizmo.org (CC BY 4.0). Drum samples provided by
DrumGizmo.org. Full credits, the changes made and licence texts: `Assets/Drums/CREDITS.md` and `Assets/Drums/LICENSES/`.

