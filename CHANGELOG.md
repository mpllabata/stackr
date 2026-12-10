# Changelog

All notable changes to Stackr are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses
[Semantic Versioning](https://semver.org/) (pre-1.0: minor versions may change behaviour).

## [Unreleased]

## [0.1.1] - 2026-12-10

### Fixed
- **Tone switching race:** an in-place tone switch could load the new preset while the hosted plug-in was still
  processing audio (a stale "graph idle" flag), which could click or upset the plug-in. The audio thread now numbers
  its blocks and the switch only proceeds once a block that started after the mute has skipped the plug-in.
  If audio had stalled, the next block is now hard-muted instead of running the plug-in un-ramped.
- **Stop during an overdub** baked a click into the loop (no punch-out ramp); it now ramps out like a normal
  overdub end.
- **Closing a synced recording** could cut or overwrite the last block the audio thread was still recording, and
  fade the seam in the wrong place; the take now ends and is faded exactly where it was closed.
- **Cancel/undo during an overdub** could restart a track that a group change had just stopped.
- **Step groups on Auto** skipped ahead and dropped a record press armed in the live step near its last repeat.

### Added
- Release workflow: tagging `v*` builds a Universal (Apple silicon + Intel) app in CI and attaches it to a GitHub
  Release; the bundle is now ad-hoc signed as a whole.
- ThreadSanitizer CI job also runs the tone-switching tests.

## [0.1.0] - first public release

First public release. Developed privately from February to December 2026; the milestones below are the
development history, condensed.

### Added
- **Loop engine:** 4 tracks with record / play / overdub / undo / redo / clear, per-track volume, mute and solo,
  up to 5 minutes per loop, loop-seam fades and overdub punch ramps.
- **Boss RC-style sync:** later loops start and stop on the master loop's boundary (any whole multiple, including
  long loops over a short master), with an 80 ms late-press grace window and latency compensation.
- **Tempo grid:** set or tap tempo, metronome that is never recorded, count-in (also from the drums).
- **Groups:** tracks in groups A-D that are Free, Exclusive (switch at loop end, next bar or instantly; cut, fade
  or let ring) or Step (play N times, then hand over).
- **Drums:** sample-based drum machine with 54 grooves (rock, indie, blues, jazz and more), fills, drum bus,
  four acoustic kits plus a synthesised kit; optionally play through your own drum plug-in.
- **MIDI pedal:** MIDI-learn for any pedal (CC / note / program change), tap / hold / double-tap gestures per
  button, hot-plug for audio and MIDI devices.
- **Tone chain:** host an AU or VST3 plug-in (for example Guitar Rig 7) before the loopers so loops record what
  you hear; save tones and switch between them from the pedal; out-of-process plug-in scanning with a crash blacklist.
- **Sessions, songs and set lists:** `.stackr` session bundles with one WAV per track; songs carry tones, groups,
  drums, tempo and pedal layout.
- **"Tape deck" stage UI** with sidebar, Groups, Drums, Tones, Songs, Pedal and Audio pages, and a Tone guides tab.
- **Virtual-gig test harness** that plays whole gigs through the real audio engine offline (63 scenarios).

### Changed (pre-release hardening, batches B1-B6)
- **B1 Audio engine safety:** the audio callback chunks oversized device blocks instead of overflowing a scratch
  buffer; state transitions use compare-and-swap from the expected state, closing races between the UI and the
  audio thread; zero-length and over-length guards; loop lengths are atomic; NaN/Inf from plug-ins is flushed.
- **B2 Never lose the user's work:** confirm before a device or buffer change that would discard loops; loops are
  kept across restarts at an unchanged sample rate; clear-track is confirmed or undoable; faithful session
  round trip (master, drums, groups); songs without groups no longer reset the layout; side-effect-free dirty check.
- **B3 Works on anyone's setup:** input/output channel picker; microphone-permission detection with a link to
  System Settings; the default pedal layout is unbound until learned; no absolute source paths in release builds;
  demo/perf hooks are debug-only.
- **B4 Tone chain beyond Guitar Rig:** a picker over scanned AU/VST3 effects replaces hard-coded paths; crash
  guard around plug-in load/restore; mono-output plug-ins feed both channels without a level drop; unfed
  sidechain/aux buses are disabled; a missing plug-in keeps the saved chain; ramped bypass; scanner reports
  timeouts and Intel-only plug-ins as such instead of "crashed".
- **B5 Timing accuracy:** overdubs and the tone chain's reported latency are included in latency compensation;
  ramped mute/solo/volume (no zipper noise); output soft-clip safety.
- **B6 Cleanup:** removed the legacy row UI and other dead code; corrected stale comments and docs; the virtual-gig
  controller mirror was resynchronised with the app.

### Known limitations
- macOS only (developed and tested on Apple Silicon); the app is ad-hoc signed and not notarized, see the README for first launch.
- Only Guitar Rig 7 has been tested as a hosted plug-in; others should work but are untested.
- Hosted plug-in code runs inside the audio callback and cannot be made real-time safe by Stackr.

[Unreleased]: https://github.com/mpllabata/stackr/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/mpllabata/stackr/releases/tag/v0.1.0
