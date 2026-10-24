# M16 - Groove library: rock / indie / blues / jazz (design)

Branch `mod/drums-library`, on top of M14 (`2026-10-24-drums-design.md`). The user asked for "more rock beats, blues beats,
jazz beats, indie rock beats", so the library was rebuilt around those styles and the engine learned compound meters.

## Library (54 grooves, browser order Rock, Indie rock, Blues, Jazz, More)

| Group | Grooves | Authored | Mined (GMD) |
|---|---|---|---|
| Rock (11) | straight 8ths x2, slow groove, half-time (live), shuffle, 6/8 ballad (live); driving 16ths, half-time, four-on-the-floor, tom groove, 6/8 ballad | 5 | 6 |
| Indie rock (10) | indie rock x3, garage 8ths; motorik, floor-tom drive, dance-punk, indie shuffle, half-time indie, sparse ride | 6 | 4 |
| Blues (10) | blues shuffle (live) x3; slow 12/8, slow 12/8 ghost notes, Texas shuffle, Chicago shuffle, boogie, 12/8 ballad, minor slow drag | 7 | 3 |
| Jazz (11) | swing (live) x2, medium-fast swing, fusion, waltz (live); medium swing, up-tempo swing, brushes-style ballad, waltz, bossa nova, latin jazz | 6 | 5 |
| More (12) | funk, soul, pop, hip-hop, reggae, latin x2 each (the previous library, same ids) | 0 | 12 |

Every groove has a 2-bar beat, >= 1 one-bar fill (rotated when there are several), a tempo range (`bpmMin..bpmMax`), feel tags
(`straight`, `shuffle`, `swing`, `half-time`) and, for 40 of them, a 2-bar variation played on every other pass of the beat.
Provenance is per groove (`source.authored` / `source.dataset+file+drummer`, `authored` in the index) and in
`Assets/Drums/CREDITS.md`. GMD-derived grooves keep CC BY 4.0 attribution; authored ones are under the project licence.
Songs that referenced a removed M14 groove id (rock-01..05, jazz-01..03, funk-03, soul-03, hiphop-03, latin-03) lose the groove
with a notice; the 12 "More" ids funk-01/02, soul-01/02, pop-01/02, hiphop-01/02, reggae-01/02, latin-01/02 are unchanged.

### Mining (`tools/drums/build_patterns.py`)
GMD labels style and sub-style (`rock/indie`, `rock/shuffle`, `rock/halftime`, `blues/shuffle`, `jazz/swing`, `punk`, 6-8 takes...).
`MINED` lists genre, style filter, signature, tempo window, count, feel and where the fills come from. The deterministic greedy pick
favours new drummers and spread-out tempos. Window choice ranks every 2-bar window of the take (density near the median, no
crash/tom activity, no sparse bars); the best is the beat, the next non-overlapping one is the variation. 6/8 takes: GMD's BPM counts
quarters, so the stored felt-beat BPM is bpm / 1.5 and beats per bar = 2. E-GMD was not used (same MIDI performances).
GMD has no blues/shuffle/6-8/3-4 fill takes, so those grooves get authored fills of the matching grid.

### Authoring (`tools/drums/author_patterns.py`)
Step grids per instrument and bar (`steps` = 16 straight 16ths, 12 triplet/12-8/6-8-16ths, 9 waltz triplets; X accent, x normal,
o soft, g ghost). Rendering adds seeded humanisation: velocity jitter, a per-instrument push/pull profile (snare lays back in
`laid`, hats lean ahead in `rock`, `push` for motorik...), timing jitter and ghost notes. A first-beat hit may lead the downbeat
slightly (a pickup, see M14). Fill banks per grid (straight, triplet/compound, waltz, jazz comping).

## Engine: time signatures and feel

The grid only ever counts FELT beats, so compound meters need no special bar maths:

- `TempoState::compound` (JSON `compound`, omitted for simple meters so old files are identical). Simple: `beatsPerBar` quarter
  notes. Compound: `beatsPerBar` dotted-quarter beats of three eighths (6/8 = 2, 9/8 = 3, 12/8 = 4, capped at 4). BPM is the felt-beat
  BPM ("54 BPM" slow 12/8 = 54 dotted quarters/min; `tempo::quarterBpm` gives x1.5).
- Bar length, loop snapping to whole bars, bar:beat display, beat dots, click (one click per felt beat, accent on 1) and the
  count-in all run on that lattice: a 12/8 count-in is 4 felt-beat clicks per bar (or the drums themselves). Tested in `TempoTests`
  (12/8 lattice, count-in positions, bars inference, JSON, UI cycle 2/4..7/4, 6/8, 9/8, 12/8) and end to end in the gig.
- `Groove::compound` + `beatTicks()` (720 for compound) + `barTicks()`; groove files carry `compound` and felt `beatsPerBar`.
  The player and `tickToSample` already worked on `barTicks`, so 12/8 hits land at tick/2880 of the bar.
- Shuffle / swing need no engine support: they are explicit triplet-positioned notes (ticks 160 apart in 4/4, 240 in 12/8)
  plus the `feel` tag. The metronome stays straight on the beats.
- `DrumHost::setDrumTempo(bpm, beatsPerBar, compound)`: choosing a 12/8 groove puts the app in compound Set tempo. With loops the
  groove must match the felt-beat count only (tempo lock as before).
- Player: a groove's `variation` (same bar count as the beat) plays on every other pass of the beat; a groove with several fills
  rotates through them (fill counter resets at start).
- Tempo strip / deck header show the signature via `tempo::signatureText` ("12/8"); the signature chip cycles through the compound meters.

## UI

Genre list order comes from the index (`genres`), Favourites first. Cards: meta line `BPM . signature . feel (GMD)`, step rows on a
16th grid for straight feels and a triplet/eighth grid for shuffle, swing and compound meters (grouped per felt beat). A feel filter
row (All / Straight / Shuffle / Swing / Half-time) sits above the cards. Search still spans all genres.

## Tests

`DrumTests`: shipped library (40-60 grooves, order, per-genre minimums, every requested archetype by id, fills/variations/feels/
ranges/provenance, notes and ticks in range), compound timing across block sizes against the lattice, 12/8 fill replacement,
variation alternation, fill rotation, new-field parsing and robustness, index fields. `TempoTests`: compound lattice/JSON/cycle.
Virtual gig `drums_12_8_count_in_fills`: a 12/8 groove at 54 BPM through the real engine - drums count in one 12/8 bar, the loop starts
on their downbeat, snaps to 2 whole bars, every eighth lands on its sample, the every-4-bars fill replaces a whole bar, the loop is drum-free.

## Not done / risks

- Authored patterns are written from convention, untested by ear (the user can't be asked every time): tempo ranges and the
  "tasteful" humanisation amounts are the first thing to tweak after listening.
- No brush/bell/cowbell samples: the brushes-style ballad is ghost snare + pedal hat, latin patterns use the side stick.
- The count-in click in 12/8 sounds on felt beats only (no eighth-note subdivision click).
- Intro bars are not implemented (variation + multiple fills instead).
