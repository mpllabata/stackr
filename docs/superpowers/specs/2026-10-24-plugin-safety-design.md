# Plugin safety + undo click (M10) — design

Date: 2026-10-24. Branch `mod/plugin-safety`.

## A. Crash-safe plugin scanning

Problem: probing a plugin (`findAllTypesForFile`) runs third-party init code. A crash there killed the
whole looper (in-process `PluginDirectoryScanner` and `findPluginTypesInFile`).

Design (`Source/Audio/PluginScan.*`):
- The app relaunches its own executable: `Stackr --scan-plugin <format> <path> --scan-out <tmp.xml>`.
  Child writes `<STACKR_SCAN>` + PluginDescription XML to the file (stdout if no `--scan-out`), exit 0.
  A file (not a pipe) is used because a blocking pipe read cannot be timed out.
- `Main.cpp` `initialise()` detects the args first: no window, no `MainComponent`, no audio device;
  dock icon hidden. It runs on the message thread, which AU probing may require, then `quit()`s.
  `moreThanOneInstanceAllowed()` is true for scan args (otherwise JUCE would forward the child's command
  line to the running app and exit silently).
- Parent: `ChildScanner` polls the child, 45 s timeout, kills on hang or cancel. Any non-zero exit, timeout,
  missing/garbled result => failure. `Scanner` is a background thread (UI never blocks); results reach the
  `KnownPluginList` and callbacks on the message thread.
- `Blacklist`: path + reason, XML at `~/Library/Application Support/Stackr/PluginBlacklist.xml`.
  Failures are added automatically. Retry = `remove(path)` / `clear()` (`scanForPluginsAsync(true)`;
  ToneStrip shows a Retry button when Guitar Rig is blocked).
- Loading stays in-process (latency). `addPlugin*`, preset load and state restore refuse blacklisted plugins.
  `findPluginTypesInFile` (in-process probe) removed; ToneStrip probes GR7 via `scanFileAsync`
  (.component first, .vst3 fallback).

Decisions (conservative / stage-safe):
- A failed probe blacklists immediately, no automatic retry; the user retries explicitly.
- Already-known plugins are not re-probed on a scan (a rescan only looks for new ones). Blacklist by path.
- Zero types with a clean exit is NOT blacklisted (not a plugin of that format).
- Per-plugin timeout 120 s (GR7 probes in ~8 s warm; cold may be slower).
- Only crash/hang/garbage (signal => exit 0 with no result; JUCE hides the signal) or unexpected exit codes blacklist. Exit 3/4/5 and exec failure (255) are transient: reported, never persisted.
- Blacklist entries carry aliases (AU identifiers whose name matches the bundle) so `fileOrIdentifier` checks match path-blacklisted AUs.
- Restore at launch with a blacklisted plugin shows the blocked message + Retry.

Follow-ups: a full "Plugins" UI page listing the blacklist and a scan-all button (API
`InputPluginChain::scanForPluginsAsync` exists, only ToneStrip's single-file path is wired);
rescan when a file's mtime changes; a crash during *loading* (not probing) is still in-process; AU
child behaviour must be checked on hardware (see TESTING.md M10). JUCE leak-detector asserts at child exit
are debug-only noise.

## B. Click after undo

Real, but narrow. The seam fades (`applySeamFades`) are applied by the audio thread on the first block
after Recording -> Playing. `startOverdub()` snapshots `loopBuf` into `undoBuf` on the message thread. If
the overdub starts before that block ran (or the block's try-lock was held), `undoBuf` captured the UNFADED
loop; the audio thread then faded `loopBuf` only, so undo restored a loop with a hard seam (click).
The window is about one audio block (a few ms) so a foot press rarely hits it, but a fast double action
(pedal/MIDI) can. The UI base-layer waveform snapshot (`captureBaseLayerSnapshot`) is also pre-fade, but
it is display-only.

Fix (RT-safe, no new locks): `seamFadesPending` atomic set by `stopRecording*` before the Playing store.
Whoever acts first clears it with `exchange(false)` and applies the fades under `bufferSwapLock`: the audio
thread (try-lock, unchanged behaviour) or `startOverdub()` before copying into `undoBuf`. The audio thread
adds one atomic exchange only in the one block after a recording closes.
Test: `LoopEngineTests` "Undo seam continuity" (stop recording, overdub with no audio block in between,
undo, assert loop head/tail are faded); fails without the fix.
