# M14 - Drums (design)

Branch `mod/drums`. Builds on the research spike (`2026-10-24-drums-research.md`) and the tempo grid (M8,
`2026-10-24-tempo-design.md`). The user can rarely hardware-test, so everything with timing is covered by tests
that drive the real audio callback; the hardware checklist is in `TESTING.md` (M14).

## What ships

- **24 grooves** from the Groove MIDI Dataset (CC BY 4.0): rock 5 (one 3/4), funk 3, hip-hop 3, jazz 3 (one 3/4),
  latin 3 (one 3/4), reggae 2, soul 3, pop 2. Each is 2 bars, human timing and velocities kept. 21 have a 1-bar fill
  taken from a fill take of the same genre/drummer (the 3/4 grooves have none: GMD has no 3/4 fills).
- **2 kits**: *Studio kit* (MuldjordKit, FreePats build, CC BY 4.0, 2.6 MB of 16-bit FLAC) and *Electro kit*
  (synthesised by `tools/drums/build_kits.py`, CC0, 1.1 MB). Audiophob (CC0) was dropped: its licence could not be
  verified from a first-party source in this build.
- Total assets: ~4 MB. Licence texts and attribution: `Assets/Drums/CREDITS.md`, `Assets/Drums/LICENSES/`.

## Content pipeline (`tools/drums/`)

`build_patterns.py` (stdlib only) downloads `groove-v1.0.0-midionly.zip`, refuses to continue unless the dataset's own
`LICENSE` says CC BY 4.0, copies it plus the CC legal code, picks the curated subset (`PLAN` table: genre, signature,
count; deterministic greedy pick favouring new drummers and spread-out tempos), trims each beat to the most typical
2-bar window, extracts a 1-bar fill, maps the Roland TD-11 notes to 11 GM pieces and writes
`Assets/Drums/Patterns/<id>.json` + `index.json`. Pickups just before a downbeat (< 0.12 beat) belong to the next bar
and are stored as late ticks of the previous bar / wrap to the end of the pattern. Nothing is quantised.

`build_kits.py` (numpy + ffmpeg) trims MuldjordKit to 3 velocity layers per piece, fades tails, level-matches, derives
side stick and pedal hat, and synthesises the electro kit. Both scripts are re-runnable and the outputs are committed.

Formats: groove JSON `stackr-groove` v1 (ppq 480, ticks relative to the pattern start, per-bar split at load), kit
`kit.json` `stackr-kit` v1 (pieces -> velocity layers -> round-robin file lists, choke group). Parsers
(`DrumPattern.cpp`, `DrumLibrary::buildKit`) never throw, cap sizes, wrap/clamp values and reject path traversal.

## Engine (`Source/Drums/`)

| Piece | Role |
|---|---|
| `RtHandoff<T>` | Publishes immutable objects (kits, grooves) to the audio thread: `publish()` (msg) -> `poll()` (audio, adopts; the old object goes to a `retired` slot and is NEVER freed on the audio thread) -> `collect()` (msg frees). Adoption waits while the retired slot is occupied. |
| `DrumSampler` | Custom one-shot voices (24, preallocated). Velocity layers + round robin, per-note gain table, hi-hat choke group (closed/pedal fade the open hat over 8 ms; an open hat retriggers itself), oldest-voice steal that FADES (CHOKE_MS; 8 spare slots so the new note is never delayed), a kit built for another rate than the device's is ignored (silent, never wrong-pitched) until the controller publishes a matching one, sample-offset starts inside the block. Kits are preloaded float stereo at the device rate (resampled at load: zero-padded input, 4-pole low-pass when downsampling). A kit swap silences voices (they point into the old kit). |
| `DrumPatternPlayer` | Pure scheduler. `pos` = samples since start, bar index = pos / barSamples. Each bar's events found by binary search (no cursor state: block sizes, mid-bar starts and tempo changes can't desync). Groove bar = bar `index % bars`; fill replaces a whole bar (see below). Tempo change re-scales `pos` so the bar phase is kept. |
| `DrumEngine` | Sampler + song player + preview player, the audio-thread commands (serial counters in `DrumControl`), start timing and lattice following. |
| `DrumController` | Message thread: current `DrumSettings`, groove/kit publication, kit (re)load on a worker (also after a device sample-rate change), start/stop/fill/preview, favourites. |
| `DrumLibrary` | Asset discovery (bundle `Resources/Drums`, else `STACKR_DRUMS_DIR`), index, groove cache, kit loader. |

### The drum clock owns the tempo grid

There is still ONE published `GridShape` (`TempoControl::shape`); loops, click and drums all read it. "Drums own
the grid" means: while a groove is selected the app is forced into **Set tempo** at the groove's BPM and signature
(`MainComponent::setDrumTempo`, via the `DrumHost` interface), BPM edits / tap tempo change the drum tempo, and Free
mode is refused ("choose NO DRUMS"). Once loops exist the tempo is locked (M8): a groove then adopts the loops' tempo
and must match their signature (a 3/4 groove is refused against 4/4 loops, with a notice). The drum bar length is
`shape.barSamples * groove.beatsPerBar / shape.beatsPerBar` so the beat length is always the grid's.

Position/phase: drum `pos` is integer samples, loops are whole bars of the same integer bar, so both advance in
lock-step with zero drift. The engine ties them together at the moments that matter:

1. **Count-in from the drums.** *After count-in* start: the controller arms a count-in (>= 1 bar) and requests
   `StartKind::AtBoundary`. The audio thread sees lattice position `-remaining` (a multiple of the bar), starts the
   drums on that very sample, and suppresses the click (the drums are the count-in). The loop starts exactly on the
   drums' next downbeat (`recordPos == pos - (press + bar)`, tested for 3 block sizes).
2. **Drums already running** when a first loop is requested: the count-in is replaced by "wait for the next drum
   downbeat" (at least 50 ms / the latency compensation away, else one more bar), so the loop is bar-aligned.
3. **With first loop** (`AtLoopStart`): the drums wait armed until the lattice reaches position 0 (count-in clicks
   still sound), then start on the recording's first sample. A start requested a moment after the recording began
   joins at the recording's position (within 4096 samples).
4. **Start with loops playing** (pedal / button, `AtBoundary`): the drums start on the next bar line of the master
   clock, computed from the lattice position of the block.
5. **Following.** The moment the loop starts (end of a count-in, first block of a recording, resume after a stop) the
   drum position is set to the lattice position unconditionally, so drum bar 0 = the loop's bar 0 and fills / groove
   bar parity count from the loop (the count-in is pre-roll). Afterwards a mismatch larger than 4096 samples snaps the
   drums back; a smaller offset (latency compensation) is left alone so a hit is never skipped or doubled. A start
   with loops playing begins at the lattice position (bar-aligned), not at 0.
6. **Count-in only** (`stopAtLoopStart`): the drums stop on the first block after the count-in ends.

"Loops snap to bars" is the existing M8 `stopRecordingToGrid`; "groups switch on the downbeat" (M13 groups) uses
the master boundary which is a bar line, so it needs no drum-specific code.

### Fills

`requestFill()` (pedal `DrumsFill`, FILL button) makes the NEXT bar to begin the fill: the whole bar is replaced by
the fill pattern, then the groove resumes. *Every N bars* (4 or 8): in each group of N bars (counted from the drum
start / lattice bar index) the LAST bar is the fill. A groove without a fill ignores requests. Ringing voices of the
replaced bar are not cut.

### Waiting commands

A start or preview requested while its groove is still waiting in the hand-off (retired slot not yet collected) is deferred
until it is adopted, so the previous groove never plays. A cancelled count-in / recording, a second press on an armed track,
a track clear and clear-all drop a waiting `AtLoopStart` (`DrumControl::requestCancelArm`, and the engine does it itself when
it sees a count-in cancelled).

### Pre-downbeat hits

GMD hits slightly before the downbeat keep a NEGATIVE tick in the JSON. They play at the end of the pattern when it loops
(as before) and, new, at the very start on the first pass and at the start of a fill bar, so the first kick is not lost.

### Output / recording

Drums are added to the OUTPUT after every track consumed the input (`AudioEngine::audioDeviceIOCallbackWithContext`,
after `renderClick`). Loops record `input` / tone-chain output only, so drums can never be recorded (tested sample for
sample). Post-FX/drum recording stays a separate open question. Level: `DrumControl::level` (0..1, x1.2 gain). The drum bus is rendered on its own, soft-limited (transparent below 0.8,
never above 1.0) and then added, so full level can't clip by itself; a mono output gets (L+R)/2.
Muted during a loopback latency measurement.

### Preview

A second pattern player free-runs on its own bar length (`DrumControl::previewBarSamples`): the groove's BPM when no
loops exist, else the grid's tempo. It does not need a published grid (Free mode works). While a preview plays the
song's drums keep their clock but are silent. Leaving the page stops the preview. The audio thread publishes
`previewPos`/`previewBar`; the page extrapolates between blocks (max 60 ms) so the step animation is smooth.

## Song / session

`drums::DrumSettings` = `{grooveId, start: countin|first|pedal, fillEvery: 0|4|8, level, kit, countInOnly}` with a
lenient parser (bad fields -> defaults, ranges clamped, traversal ids dropped). `Song.drums` and
`SessionModel.drums` are opaque `juce::var` objects (void = none), so old files load unchanged; a non-object `drums`
is ignored. Edits on the Drums page go to the active song (`SongController::setSongDrums`) or, with no song, the app
default (`drumSettings` key: kit/level/fill/start preferences only - a groove is never restored from the default, so
launching never changes the tempo). `SongHost::applyDrums` is called after `applyTempo`: if the song carried a tempo
its BPM wins over the groove's. Switching to a song without drums clears the groove (keeps kit/level) and stops the
drums. A song change never carries running drums over.

## UI

`Source/UI/DrumsPage.*` (sidebar page "Drums", enabled): header (title, search, kit pills), genre list with counts +
Favourites, groove cards (play disc, name, `bpm - sig - bars`, `+ FILL` / `IN SONG` / star tags, KICK/SNR/HAT step
rows), right panel (IN THIS SONG drop zone, START DRUMS: After count-in / With first loop / On pedal, PLAY A FILL:
Only on pedal / Every 4 / Every 8, level, START/STOP, FILL NOW, NO DRUMS). Click = preview, double-click = use,
drag a card onto the drop zone (dashed border -> amber with a slight grow while hovering), right-click menu
(Preview / Use in this song / Use only as count-in / favourites). The step rows pulse (decay ~85 ms, wider and
brighter at the playhead) via a `VBlankAttachment`; only the playing card repaints. Fonts: the app's Theme fonts
(system serif / grotesk / mono) - Barlow is not bundled. The Play top strip gets `DrumIndicator`
([DRUMS/STOP/ARMED] groove name [FILL]; clicking the name opens the page; hidden below 650 px).

Pedal: `DrumsStartStop` (was reserved) and new `DrumsFill`; `TapTempo` already existed and obeys the M8 lock.

## Decisions (stage-safe defaults)

- Tempo while drums play: BPM/tap changes allowed only while no loops exist (M8 lock); drums rescale smoothly.
- Fill on a groove without one: ignored silently. Drums never start themselves without an explicit start/record action.
- Pressing record with drums not running and *On pedal* start mode behaves exactly like before (count-in clicks).
- The synthesised Electro kit replaces Audiophob; swapping in a verified CC0 kit later only needs a new `kit.json`.

## Risks / not verified on hardware

- Latency compensation between the drum output and a recorded loop is the same as for the click (round-trip estimate);
  with large buffers a recorded loop may sit a few ms from the drum grid.
- GMD fills were cut to one bar; some end abruptly (no crash). 3/4 grooves have no fill.
- Kit sound/balance (per-piece peak trim + velocity layers) is untested by ear. The synthesised kit is deliberately plain.
- JUCE Debug builds assert on JSON with empty keys (only malformed files); release builds ignore it.

## Tests

`Tests/DrumTests.cpp` (no device): sampler start offsets, layers, round robin, voice steal, hat choke (same/later
block, retrigger, non-hat), kit hand-off + `RtHandoff` lifetime, pattern scheduling positions for 11 block sizes
(incl. 1 and 250000), mid-block and mid-bar starts, tempo change phase, fills (request, every 2/4, no fill, stopped,
no grid), engine start kinds against the lattice, following with tolerance, preview without a grid, level, count-in
only, signature handling, groove/index/kit JSON robustness (explicit cases + 3000-iteration mutation fuzz), the
shipped assets (all 24 grooves + both kits at 44.1/48 kHz), `DrumSettings`, Song and Session round-trips and old files.
`Tests/DrumEngineTests.cpp` (real `AudioEngine` callback): drums replace the count-in and the loop starts on their
downbeat (3 block sizes), recorded loop == raw input, drums locked over loop wraps and after stop/resume, *with first
loop*, running drums, joining playing loops on a bar line, count-in only, preview in Free mode, level and latency
measurement mute.
