# Stackr drum machine: research spike

Note: sections 3 and 4 are engineering judgement. Only the licence and dataset facts were checked against fetched sources.

## 1. Pattern sources

**Groove MIDI Dataset (GMD)** - https://magenta.tensorflow.org/datasets/groove
- Licence: CC BY 4.0 (stated on the page).
- Contents: 13.6 h, 1,150 MIDI files, 22,214 measures, 10 drummers, recorded to a metronome (tempo-aligned).
- 18 genres: afrobeat, afrocuban, blues, country, dance, funk, gospel, highlife, hiphop, jazz, latin, middleeastern, neworleans, pop, punk, reggae, rock, soul.
- Mostly 4/4, with a few other time signatures.
- The metadata labels each file "beat" or "fill". Each row also has bpm, style, time_signature and kit.
- Performances are human, so they carry real microtiming and velocity. They are one-to-several bars long.
- Redistribution: allowed with attribution. You must credit, link the licence and mark any changes (trimming and quantising count). The cite request is Gillick et al., "Learning to Groove with Inverse Sequence Transformations", ICML 2019.
- CC BY 4.0 data is compatible with shipping inside an AGPLv3 app. The patterns are data, not linked code. Ship a NOTICE/credits screen plus a `LICENSES/` folder.

**Expanded GMD (E-GMD)** - https://magenta.tensorflow.org/datasets/e-gmd
- CC BY 4.0. It is 444.5 h of audio across 43 e-kits (90 GB). A MIDI-only package is 103 MB.
- The MIDI is the same performances as GMD (1,059 unique sequences). It adds nothing for us. Use GMD MIDI only and ignore the audio.

**Alternatives**
- GrooveSteps drum patterns, CC0: https://huggingface.co/datasets/Janady07/groovesteps-drum-patterns. These are 16-step grids. They are rigid and have no velocity, but there are no attribution duties and they are good for fallback straight grooves.
- dmp_midi, https://github.com/gvellut/dmp_midi. These are MIDI files of "200/260 Drum Machine Patterns". The pattern content comes from a book, so the licence is unclear and I do not recommend using it.
- Hand-written patterns by us, licensed AGPLv3 or CC0. This is zero risk and about 10 patterns is a few hours of work.
- Hydrogen's bundled patterns are GPL-ish (per kit/author, unverified). Skip them.

## 2. Sample kits (verified from the Debian hydrogen-drumkits copyright file, https://metadata.ftp-master.debian.org/changelogs/main/h/hydrogen-drumkits/stable_copyright)

| Kit | Licence |
|---|---|
| GMRockKit (Glen MacArthur) | GPL (drumkit.xml, GitHub hydrogen-music/hydrogen) |
| The Black Pearl, Gimme A Hand | GPL-2 |
| Electric Empire, HardElectro1, VariBreaks (Artemio) | GPL-2+ |
| Millo kits (Emillo) | GPL-2 |
| ColomboAcoustic | GPL-2+ with composition exception |
| circAfrique | CC-BY-SA-3.0 |
| BJA_Pacific | CC-BY-SA-3.0-us |
| rumpf_kit_z01, belofilms_GuitarStrums | CC-BY-3.0 |
| Audiophob | **CC0** |
| ForzeeStereo | GPL-2 |

- The official Hydrogen feed also lists kits with non-commercial clauses, so never pull from it blindly. The Debian package is the DFSG-filtered subset.
- A GPL-2-only kit (Black Pearl, Millo) is not safe for AGPLv3. GPLv2-only is incompatible with v3 as a combined work. Samples are arguably separate data, but avoid them anyway. GPL-2+ is fine.

**Other sources**
- MuldjordKit, FreePats, **CC BY 4.0** (https://freepats.zenvoid.org/Percussion/acoustic-drum-kit.html). It has velocity layers and round-robins. FLAC SFZ is 157 MiB, which is too big as is. Trim it to ~25-40 MB.
- Salamander Drumkit (https://github.com/endolith/Salamander-Drumkit) and AVL Drumkits (https://www.bandshed.net/avldrumkits/) are both CC BY-SA 3.0. Only 2 velocity layers, but many round-robins. CC BY-SA 3.0 is not formally one-way compatible with GPLv3 (4.0 is). Treat them as a possible option, not a safe one.
- Audiophob (CC0) from Hydrogen, for an electronic kit.

**Safe to bundle in AGPLv3:** CC0, CC BY 4.0 (MuldjordKit), CC BY 3.0, GPL-2+/GPL-3. Avoid GPL-2-only, anything NC, and BY-SA 3.0 unless counsel agrees. Verify each kit's own README/xml at download. The Debian summary is secondary.

## 3. Sampler approach

Recommend a **custom one-shot voice player** (about 200 lines).
- `juce::Synthesiser` + `SamplerSound` is possible. `SamplerSound` is designed for pitched notes. It has no choke groups and no layers, and it loads via `AudioFormatReader` on the message thread. `noteOn` also searches the sounds and may reallocate when voices are stolen. It is doable but you fight it.
- Custom design:
  - Decode every sample at load time on a background thread into `std::vector<float>`, stereo or mono, 44.1/48 kHz. After loading, publish the immutable `Kit` struct to the audio thread with an atomic `shared_ptr` swap or a pointer swap with deferred free. That is how kit-swap works.
  - Map: `note -> {layers[velocity range] -> sample, rr index, chokeGroup}`.
  - Fixed array of 24-32 voices `{const float* data; int pos, len; float gain; int chokeGroup}`.
  - `trigger()` picks a free voice, or steals the oldest one. Mixing is just adding into the output buffer. The audio thread allocates nothing.
  - Choke groups: when an event with a choke group triggers, fade every active voice in that group over about 5 ms. Hi-hat open (46) is choked by closed (42) and pedal (44).
  - Velocity layers: 3-4 per piece with round-robin counters. Add a small velocity-to-gain curve.
- Memory: 16 pieces x about 4 layers x about 1 s mono at 44.1 kHz is ~11 MB of float. Use 16-bit storage if you want half of that. Budget 30-60 MB per kit.
- Ship samples as FLAC or WAV inside the app bundle (or BinaryData for a tiny kit).

## 4. Playback against the tempo clock

- Pre-parse the MIDI at load into a flat `std::vector<Event>` with `{tickPos, note, vel, lengthTicks}`, sorted. Store the PPQ and the pattern length in ticks. Never touch the `juce::MidiFile` object on the audio thread.
- The master clock is a double `beatPos` accumulated per block: `beatPos += numSamples * bpm / (60 * sr)`. For each block, compute `[beatStart, beatEnd)`, handle the wrap at the loop point, and for each event with `tick` in range emit `offset = round((evBeat - beatStart) / beatsPerSample)`. Call `voice.trigger` at that offset by splitting the render loop at event offsets (or schedule the sample start offset). That is sample-accurate. Keep the next event index as state. A tempo change takes effect on the next block, and each event's absolute time is just recomputed.
- **Swing**: delay events on off-beat 8th/16th positions by `swing * gridSpacing` before conversion. GMD's human feel already includes microtiming, so offer a swing control only for quantised patterns. A "humanise" amount can add a small seeded offset.
- **Fills on demand**: the UI sets an atomic `fillRequested`. At the next bar boundary the scheduler switches to the fill pattern (labelled "fill" in GMD, ideally 1 bar), and then returns to the groove. For patterns from GMD, trim fills to exact bar lengths.
- **Tempo ownership**: the drum clock owns `bpm`, `beatPos`, and the bar/beat counters, written to atomics (with the same acquire/release rules as `loopState`). The looper reads the bar length in samples, so `recordStart` and `stop` snap to bar boundaries (the existing "snaps down to the master multiple" logic fits). A count-in is N beats of the clock with a click before arming. Section switches fire at `beatPos % beatsPerBar == 0`.
- Caveat: GMD files were recorded at one fixed BPM each. Because patterns are note-position based, they re-time to any tempo. Very fast or very slow tempos will sound artificial (the kit samples are not time-stretched).
- Drum output should go through the looper's input bus only if post-FX recording is wanted. That is a separate design question (see the existing post-FX recording note).

## 5. Recommended v1

- **Patterns**: about 12 grooves from GMD, picking one 2- or 4-bar beat and one 1-bar fill per style: rock, pop, funk, hiphop, jazz/swing, reggae, latin, punk, plus 4 fallback CC0/hand-written grids. 4/4 only in v1, and a 6/8 or 3/4 can come later. Use a hand-picked list recorded in a manifest.
- **Format to ship**: preprocess offline with a script into one JSON per style (or one binary file) of `{ppq, bars, events: [tick, note, vel]}` with notes mapped to GM drum notes and the fill linked to its groove. Alternatively ship the trimmed `.mid` files. The JSON route avoids runtime MIDI parsing and keeps attribution metadata (source file, drummer) in the data.
- **Kits**: two. MuldjordKit (CC BY 4.0), trimmed to about 8 pieces (kick, snare, rim, closed hat, open hat, 2 toms, crash, ride) with 3 layers, as the acoustic default. Audiophob (CC0) or a hand-built synth/808 kit as the electronic alternative. Both are low risk.
- **Effort**: about 6 modules.
  1. `DrumKit` loader and sample store.
  2. `DrumVoicePool` (one-shot, choke, layers).
  3. `PatternBank` (JSON loader, manifest).
  4. `DrumClock`/`PatternPlayer` (tempo, swing, fill, sample-accurate scheduling).
  5. Looper integration (bar snap, count-in, downbeat section switches), which needs a CODEMAP.md update.
  6. UI (pattern list, tempo, fill button, kit selector).
  Roughly 2-3 weeks for one developer, with 5 the riskiest.
- **Risks**
  - Licence slip, e.g. a GPL-2-only or NC kit sneaking in. Mitigation: a licence audit step and a credits screen.
  - Tempo change mid-loop breaks existing loops that were recorded at another tempo, so lock the tempo while loops exist.
  - App size and load time from samples.
  - GMD fills do not always end exactly on a bar line.
  - Latency from the drum clock to the looper input relative to audio buffer and hardware latency, so compensate.
  - Real-time safety of the kit swap (free the old kit off the audio thread).

## Sources
- https://magenta.tensorflow.org/datasets/groove
- https://magenta.tensorflow.org/datasets/e-gmd
- https://metadata.ftp-master.debian.org/changelogs/main/h/hydrogen-drumkits/stable_copyright
- https://raw.githubusercontent.com/hydrogen-music/hydrogen/main/data/drumkits/GMRockKit/drumkit.xml
- https://freepats.zenvoid.org/Percussion/acoustic-drum-kit.html
- https://github.com/endolith/Salamander-Drumkit
- https://www.bandshed.net/avldrumkits/
- https://huggingface.co/datasets/Janady07/groovesteps-drum-patterns
