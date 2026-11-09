# Drums through your own drum plugin (M17)

Branch `mod/drum-plugin`. User feedback: the built-in kits sound basic. Stackr's groove player can now drive a hosted AU/VST3
**instrument** (Abbey Road Drummer, Studio Drummer, Battery, EZdrummer, Superior Drummer, Addictive Drums, MODO DRUM, MT Power
Drum Kit, ...) instead of the built-in sampler. One source at a time (selectable); both feed the same drum bus.

## Architecture: the "drum source" seam

```
DrumPatternPlayer (main / preview)  --TriggerSink-->  SourceSink --+--> DrumSampler (built-in kit)  --+
   sample-accurate (offset, note, vel)                             +--> InstrumentSource (plugin)  ---+--> drum bus (busL/busR)
                                                                                                        --> soft clip --> output
```

- `DrumControl::useInstrument` (atomic) selects the source per block. `SourceSink` (DrumEngine.h) routes `trigger(offset,note,vel)`.
- Both sources **add** into `busL/busR` (`sampler_.render` then `instrument_.render`; each is a no-op when idle). Anything that
  post-processes the drum bus (the parallel drum-FX chain work: reverb / comp / EQ) goes AFTER these two calls and therefore
  applies to either source. Nothing here touches the bus after that point.
- Drums are still ADDED to the output after the tracks consumed the input: never recorded, for either source.
- Files: `Source/Drums/DrumInstrument.*` (`InstrumentSource`), `DrumNoteMap.*`, `DrumEngine.*` (routing, latency),
  `DrumController.*` (load, scan, persistence glue), `UI/DrumsPage.*` (source row, editor window, map panel),
  `Tests/FakeDrumInstrument.h`, `Tests/DrumPluginTests.cpp`.

## Behaviour

Drums page, new row above the feel filters: `[Built-in kit] [Drum plugin] [plugin picker] [Open plugin] [Note map] [Test hits] [Scan]` + status.

- **Picker** lists only plugins the out-of-process scanner found with `isInstrument` and that are not blacklisted. `Scan` runs the
  existing M10 scanner (`InputPluginChain::scanForPluginsAsync`, child process, blacklist). The scanned list is now persisted in the
  app settings (`drumKnownPlugins`) so a relaunch does not re-probe everything.
- Choosing a plugin loads it **asynchronously** (`createPluginInstanceAsync`); the built-in kit keeps playing until the plugin is
  ready, then `useInstrument` flips. If the load fails (missing, blacklisted, not an instrument, no audio out) the app falls back to
  the built-in kit with a message. Built-in kit pills are disabled while the plugin is the source.
- **Open plugin** opens the plugin's own editor in a native window (pick its kit / preset). On close, the plugin state is captured
  (`DrumController::flushInstrumentState`) into the settings and persisted. State is also captured on leaving the Drums page and
  before a session is saved.
- **Test hits** plays kick, snare, hats, cross-stick, toms, crash, ride through the active source and the note map (also works with
  the built-in kit). Clicking a piece name in the Note map panel plays that piece.
- Preview (groove cards) works with the plugin; fills, variations, count-in, "drums are the count-in", tempo lock are unchanged
  (the player is the same).

### Persistence

`DrumSettings.instrument = { use, plugin (PluginDescription XML), state (base64 of getStateInformation), map: "gm"|presets|"custom",
notes: [11 ints] }` inside the existing `drums` object: app default (`drumSettings`), per song, per session. Old files load as built-in.
The `instrument` key is only written when a plugin was chosen. Loading a song with a different plugin/state reloads the plugin
(async); with the same plugin and state nothing is reloaded. Songs store `drums` only when they have a groove (unchanged rule):
a song without a groove keeps the app default instrument. State blobs can be large (Kontakt kits): they are bounded at 24 M characters.

## GM drum map and note-map presets

Stackr's grooves use fixed GM notes: kick 36, cross-stick 37, snare 38, closed hat 42, pedal hat 44, open hat 46, toms 43/47/50
(floor / mid / high), crash 49, ride 51 (only these occur in the shipped grooves). `NoteMap` translates each of the 11 pieces to
the plugin's note (or drops it); other notes pass through. Presets: **General MIDI** (identity, default), **GM, cross-stick on snare**
(kits without 37), **GM, wide tom spread** (41/45/48). **Custom**: an editable table (-1 = silent), saved with the settings.

Sources checked (web, 2026-11-09), and how that shaped the presets:
- Toontrack EZdrummer 2/3 and Superior Drummer 3: an *extended General MIDI* mapping, so GM works out of the box. Superior can also remap.
- NI Abbey Road Drummer / Studio Drummer (Kontakt): ship a General MIDI mapping template (Studio Drummer loops are converted into GM). The
  template must be selected inside the instrument's MIDI-mapping tab.
- Addictive Drums 2 (XLN): its own mapping (more articulations than GM) with a MIDI Mapping window; core pieces are GM-like. No
  complete public per-piece table was verified.
- Battery 4: cell/pad based, per kit; "GM" kits exist but there is no single fixed map I could verify.
- MODO DRUM, MT Power Drum Kit: not verified from vendor docs. MODO DRUM was loaded and played here with GM notes.

So only GM (+ two variants) are shipped as presets, with per-plugin advice text (`mappingHintFor`) in the map panel; the editable
table covers everything else. No vendor-specific preset was invented.

## Realtime design (CODEMAP section 5, rule 8)

- `InstrumentSource` audio side (`poll/noteOn/allNotesOff/render`) never allocates, locks or logs. Fixed arrays: 256 note messages per
  block, 128 pending note-offs; a pre-sized `MidiBuffer` (`ensureSize(4096)`) and channel buffer; `AudioBuffer` views over
  existing memory. Extra hits beyond the caps are dropped. Blocks bigger than the prepared size are processed in chunks.
- The plugin's `processBlock` is third-party code on the audio thread: a named exception exactly like `InputPluginChain` (rule 6).
- Handoff: the plugin instance travels in a `Slot` through `RtHandoff` (adopted at a block boundary, retired slot freed only by
  `collectGarbage()` on the message thread). The editor window is closed (`onBeforeInstrumentUnload`) before any plugin is replaced.
  Replacement cuts the old plugin's tail (no cross-fade); on install the old voices are gone by construction.
- Source switch while running: the plugin gets all-notes-off; the sampler's voices ring out as before.
- Note-off: each hit sends note-on and a note-off 200 ms later (`kNoteLengthMs`), a retrigger of the same note replaces the pending
  off. One-shot drum plugins ignore it; gated ones get a sensible length.
- **CPU:** the plugin is run only while it has events to deliver or a tail to ring out: tail = max(3 s, plugin tail, capped 10 s)
  after the last hit. Idle (drums stopped, tail over) = zero plugin calls. After switching to the built-in kit the plugin idles after
  0.5 s. A loaded-but-unused plugin costs memory only.
- **Latency compensation:** `InstrumentSource::latencySamples()` (plugin-reported, re-read at load/device start; message thread writes,
  atomic) -> `effLatency` (clamped 0..8192). The pattern players run `latency` samples **ahead** of real time (`mainAhead`,
  `previewAhead`), so hits reach the plugin `latency` earlier and its sound lands on the grid. Position outputs (`ctl.pos`,
  `previewPos`, `samplesToNextBar`, lattice follow, `positionNow`) subtract the look-ahead, so the loops/count-in logic is unchanged.
  Limit: the first `latency` samples of a fresh start cannot be sent early; their hits are sent together at the start (first downbeat
  up to `latency` late; typically 0 to 10 ms, MODO DRUM reports 7 samples). A changed latency or source on a running player shifts the
  player position (no skipped bar).
- Silent mode (latency measurement) sends nothing and flushes the plugin once.

### Crash / hang safety

Probing stays out-of-process (M10). Loading the chosen plugin is in-process, but only after it passed the scan; blacklisted or missing
plugins are refused with a fall back to the built-in kit. A "loading" marker (`drumPluginLoading`) is written before every load and
removed after it: if the app dies during a load, the next launch blacklists that plugin, falls back to the built-in kit and says why.
A plugin that hangs in `createPluginInstanceAsync` on the message thread would still freeze the UI (inherent to in-process hosting;
the same exposure as the Tone chain). A plugin that crashes in `processBlock` later takes the app with it (also as for tones).

## Tests

`DrumPluginTests` (fake instrument `AudioProcessor`, `Tests/FakeDrumInstrument.h`: logs MIDI with absolute times, answers note-ons with an
impulse `latency` samples later): note-map translation (presets, custom, drops, pass-through); settings round trip + lenient loading;
MIDI offsets across odd block sizes and 64-sample chunks; note-off timing and retrigger; unmapped pieces; idle skip (zero plugin
calls after the tail); non-instrument refused; state round trip; engine with latency 0/240/1000 at block sizes 64..1024: the plugin
receives every hit `latency` early AND the audible impulses land exactly on the grid, reported position unaffected; source switch,
test hits, silent mode, preview + idle. `DrumEngineTests::afterCountInPlugin` and gig scenarios `drums_plugin_count_in(_odd_block)`:
count-in through the real AudioEngine, recording equals raw input (no drums), loop starts on the drums' downbeat.
Manual: `STACKR_REAL_DRUM_PLUGIN="/Library/Audio/Plug-Ins/Components/MODO DRUM.component" build/Debug/DrumPluginTests` loads a real
plugin, plays three hits and prints latency and peak (MODO DRUM here: loaded, 7 samples, sound).

## Risks / not done

- Note-map presets beyond GM are unverified for Addictive Drums, Battery, MODO, MT Power Drum Kit: use the table.
- Hardware listening of the NI plugins (Abbey Road / Battery) is the user's M17 test; only MODO DRUM was loaded here (offscreen).
- Kontakt-based plugins load samples after `createPluginInstance`; the first hits may be silent for a few seconds after "ready".
- Plugin state changed inside the editor is captured on close / page leave / session save, not continuously.
- A multi-output plugin has its aux outputs disabled (everything mixes to the main stereo out; no per-piece routing).
