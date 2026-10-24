# Stackr drums - credits and licences

Everything in this folder is third-party or generated content bundled with Stackr (AGPLv3). Each item keeps
its own licence; the full texts are in `LICENSES/`.

## Grooves (Assets/Drums/Patterns)

54 grooves in five browser groups (Rock, Indie rock, Blues, Jazz, More). Every groove file and every row of `index.json`
records its provenance: `authored: true` (written for Stackr) or a `source` naming the dataset file and drummer.

**Self-authored (24 grooves, project licence AGPL-3.0-or-later):** written as step grids in `tools/drums/author_patterns.py`
and rendered with seeded humanisation (velocity variation, per-instrument push/pull, ghost notes, small timing jitter):
Rock (driving 16ths, half-time, four-on-the-floor, tom groove, 6/8 ballad), Indie rock (motorik, floor-tom drive, dance-punk,
indie shuffle, half-time indie, sparse ride), Blues (slow 12/8 x2, Texas shuffle, Chicago shuffle, boogie, 12/8 ballad,
slow drag), Jazz (medium and up-tempo swing, brushes-style ballad, waltz, bossa nova, latin jazz). The fills and variations of
these grooves are authored too.

**Groove MIDI Dataset** (GMD) v1.0.0, (c) Google LLC, licensed under
[Creative Commons Attribution 4.0 International (CC BY 4.0)](https://creativecommons.org/licenses/by/4.0/) - 30 grooves.
Source: https://magenta.tensorflow.org/datasets/groove - recorded by professional drummers on a Roland TD-11.
Please cite: Jon Gillick, Adam Roberts, Jesse Engel, Douglas Eck, David Bamman, "Learning to Groove with Inverse
Sequence Transformations", ICML 2019. E-GMD (CC BY 4.0) was considered and not used: its MIDI is the same performances.

**Changes made by Stackr to the GMD material** (CC BY 4.0 section 3(a)(1)(B)): takes were selected by their style labels
(rock, rock/halftime, rock/groove8, rock/shuffle, rock 6/8, rock/indie, punk, blues/shuffle, jazz/swing, jazz/mediumfast,
jazz/fusion, jazz 3/4, funk, soul, pop, reggae, hip-hop, latin); each beat was trimmed to the two most typical whole bars
of its take and a second, non-overlapping window of the same take is stored as its variation; fills are single bars taken from
fill takes of the same style (same drummer first), up to two per groove - where GMD has no fill takes for the style (shuffle,
blues, 6/8, 3/4) authored fills of the matching grid are used; the Roland note numbers were reduced to an 11-piece General MIDI
map (kick 36, side stick 37, snare 38, closed hat 42, low tom 43, pedal hat 44, open hat 46, mid tom 47, crash 49, high tom 50,
ride 51); percussion without a matching sample was dropped; 6/8 takes are stored with felt (dotted-quarter) beats and their
BPM converted accordingly; ticks were rebased to 480 per quarter note and stored as JSON. Timing and velocities of the remaining
notes are the drummers' own (no quantisation). Each GMD-derived groove names its source take and drummer (`source`). Script:
`tools/drums/build_patterns.py`. The dataset's own licence note is `LICENSES/GMD-LICENSE.txt`.

## Kits (Assets/Drums/Kits)

**Studio kit** - *MuldjordKit* by Lars Muldjord (DrumGizmo), FreePats build 2020-10-18
(https://github.com/freepats/muldjordkit), licensed under CC BY 4.0
(`LICENSES/CC-BY-4.0.txt`; the kit's README is `LICENSES/MuldjordKit-README.txt`).
**Drum samples provided by DrumGizmo.org.** (Attribution text requested by the kit author.)
Changes made by Stackr: three velocity layers per piece selected, tails trimmed with a fade, converted from 24-bit to
16-bit FLAC, level-matched per piece; the side stick and pedal hat are derived from the snare and closed-hat samples.
Script: `tools/drums/build_kits.py`.

**Electro kit** - synthesised by `tools/drums/build_kits.py` (no third-party audio). CC0 / public domain.

## Not bundled

Audiophob (CC0) was considered as the second kit; its licence could not be verified from a first-party source in
this build, so the synthesised Electro kit is used instead.
