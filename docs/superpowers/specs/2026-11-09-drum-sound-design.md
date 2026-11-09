# M18 - Better drum kits + drum mix (design)

Branch `mod/drum-sound`. Hardware feedback on M14/M16: "the sound is a bit basic and not high quality enough". Chosen: better
built-in kits and a drum mix stage (a hosted-plugin route is `mod/drum-plugin`, separate).

## 1. Kits

Licence rule: CC0 / CC BY 4.0 / permissive only (AGPLv3 app). NOT CC BY-SA, NC, GPL-2-only.

| id | pill | source | licence (verified from) | role |
|---|---|---|---|---|
| `muldjord` | Studio | MuldjordKit, FreePats stereo build 2020-10-18 | CC BY 4.0 (kit README + LICENSE, github.com/freepats/muldjordkit) | default, upgraded to 3-6 layers x 2-3 takes |
| `crocell` | Rock | CrocellKit 1.1 (DrumGizmo.org; Muldjord, JBOSound, Crocell), 15 mics | CC BY 4.0 (kit README.md inside the zip + drumgizmo.org kit page) | tight modern rock/metal kit |
| `drs` | Vintage | DRSKit 2.1 (DRSDrums / Jes Eiler; Deva, Muldjord), 13 mics | CC BY 4.0 (kit README.md + kit page) | open, roomy jazz-to-rock kit |
| `jazz` | Jazz | the same DRSKit recordings, the author's "whiskers" hits | as above | soft jazz kit |
| `electro` | Electro | synthesised by `tools/drums/build_kits.py` | CC0 | kept; now 3-5 layers x 2-3 jittered takes |

Considered and not used: DrumGizmo's other kits are either on the old fixed-velocity format or have no licence we could
confirm; `colomboADK` (FreePats) is GPL-2.0 (rejected); Hydrogen kits are GPL / CC BY-SA (rejected, see the drums research doc).
There is no verified CC0/CC BY brush multisample, so the Jazz kit uses DRSKit's *whisker* hits (the README describes
`whiskers_only` as "jazz it up a bit"); it is not claimed to be brushes.

Multi-mic: per hit the 13/15 channels are mixed to stereo with a fixed channel strip (overheads hard L/R, room L/R, kick in/out,
snare top + bottom (polarity auto-matched), hat mic left, ride mic right, toms panned left to right), 25 Hz high-pass, tail
trim with a cosine fade, one scale per kit (peak -1 dBFS), 24-bit FLAC at the kit's native rate (the loader resamples to the
device rate). Velocity layers and takes come from the recordings' own loudness ranking (`power`): the samples are sorted, split into
N rank groups (the layers) and up to R evenly spaced members of each group are the round-robin takes. The Jazz kit is also levelled per
piece (whisker hits are recorded much quieter). `tools/drums/build_kits.py` reproduces everything (DrumGizmo zips are read with HTTP
range requests: only the needed prefix of each hit is fetched; `--cache` keeps the mixed hits).

Sizes: Studio 16.6 MB, Rock 24.6, Vintage 22.4, Jazz 16.8, Electro 4.6 (total 83 MB of the 150 MB budget). Kits load lazily: `DrumController` decodes only the
selected kit on its worker thread; `kMaxKitFrames` is 128 MB of float stereo.

## 2. Sampler (`DrumSampler`)

* Round-robin: random, never the same take twice in a row (per note and layer); deterministic when seeded.
* Velocity layers: a velocity between two layer centres plays both with equal-power weights (no steps); inside a layer the gain is
  `sqrt(v / centre)` (cap 1.6): the layers carry the dynamics.
* Humanise (`DrumSettings::humanise`, default 0.3): +/-10 velocity and 0..5 ms lateness per hit at 1.0 (never early). Late starts carry across blocks.
* Choke with a per-piece `releaseMs`: closed/pedal hat cut the open hat (open hat 70 ms natural release, closed 18 ms); a new crash grabs
  the previous crash (`CRASH_GROUP`, 300 ms); stolen voices still fade in 8 ms. Fades are quadratic.
* Gain staging: `normaliseKit` (called by `buildKit`) measures the mean RMS (first 200 ms, velocity 100) of kick, snare, hat and a tom and sets
  `Kit::normGain` so every kit sits at `KIT_TARGET_RMS_DB` (-22 dBFS); kits switch at matching level.

## 3. Drum bus (`DrumBus`, after the source)

`low cut 38 Hz -> low shelf / high shelf / presence peak (TONE) -> glue compressor (2:1..3.5:1, soft knee, 25/180 ms) + parallel fast
compressor (12:1, 2/80 ms) mixed by PUNCH + room reverb send (`juce::Reverb`, wet only) mixed by ROOM -> master level (LEVEL x 0.9; x1.2 with the bus bypassed) -> soft clip`.
The sampler renders at gain 1 into `busL/busR`; a hosted drum plugin must sum into the same buffers so the bus processes both.
Macros 0..1 (`room`, `punch`, `tone`) are smoothed (~50 ms, once per 256-sample chunk) and a negative value means "the kit's `bus` preset"
(each `kit.json` has one). `DrumSettings` persists them (+ `humanise`) only when the user changed them (old files load unchanged).
Real-time: everything is allocated in `prepare()`; filter state is double and flushed, `ScopedNoDenormals`, non-finite input becomes 0, a
tail gate skips all processing (and outputs exact silence) 5 s after the input went quiet, output is soft-clipped to < 1.
UI: DRUM MIX (ROOM / PUNCH / TONE knobs) and HUMANISE on the Drums page right panel.
`DrumControl::busBypass` (`DrumSettings::busBypass`, the BUS ON/OFF pill on the Drums page) skips the bus - for drum plugins with their own mixer; LEVEL and the safety soft clip still apply. Tests also use it to read exact onsets.
With M17 the bus sits after `SourceSink`: the sampler and the hosted instrument both sum into `busL/busR` before it, so ROOM / PUNCH / TONE work for plugin drums too.

## 4. Tests

`Tests/DrumSoundTests.cpp`: no-repeat round-robin and full take coverage; velocity cross-fade continuity (in `DrumTests`); humanise bounds;
hat / crash release; kit loudness normalisation (synthetic and every shipped kit within 4 dB); bus stability (hot noise, DC, impulses, NaN/inf/1e30
input, vanishing signal, all macro corners: finite, |y| <= 1, no subnormals, tail ends in exact silence); macros audibly act; kit hand-off with a
running audio thread and 400 kit swaps; the whole engine path (`prepareBlock`, `noteOn`, `render`, bus) performs zero `operator new`.
Virtual-gig `drums_*` scenarios and `DrumEngineTests` run with `busBypass` + `humanise = 0` (they assert exact onsets).

## 5. Risks

* Kit size on disk and RAM (each kit decodes to roughly 50-90 MB of float); a switch takes a second or two on the worker thread.
* Mixes are tuned by numbers, not by ear: balance and bus presets need a listening pass (TESTING M18).
* The Jazz kit's "whiskers" are unverified as brushes.

## 6. Review fixes

* Humanise timing is centred: +/-3 ms around a fixed 3 ms x amount delay (zero mean, no drift); never applied to the first bar after a start / count-in, previews or test hits.
* Kit loading decodes straight into the final vectors; Rock / Vintage / Jazz tails are trimmed (crash 3.2 s, ride 2.6 s, open hat 1.8 s, toms 1.4-1.6 s): 73 MB on disk.
* Attribution: the active kit's credit line and a Credits button on the Drums page; clicking the sidebar logo opens About / credits (JUCE, OFL fonts, GMD, DrumGizmo kits, `CREDITS.md`, which ships in `Resources/Drums`).
* Headroom: `normGain` is capped by the kit's loudest sample, all round-robin takes feed the loudness measure, bus level x 0.73 and a firmer glue compressor: demo peaks <= -3.6 dBFS (soft clip is a safety only). Jazz is softer by design.
* DrumBus: dB thresholds precomputed, fast log2/exp2 in the compressors.
