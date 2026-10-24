# Stackr drums - credits and licences

Everything in this folder is third-party or generated content bundled with Stackr (AGPLv3). Each item keeps
its own licence; the full texts are in `LICENSES/`.

## Grooves (Assets/Drums/Patterns)

**Groove MIDI Dataset** (GMD) v1.0.0, (c) Google LLC, licensed under
[Creative Commons Attribution 4.0 International (CC BY 4.0)](https://creativecommons.org/licenses/by/4.0/).
Source: https://magenta.tensorflow.org/datasets/groove - recorded by professional drummers on a Roland TD-11.
Please cite: Jon Gillick, Adam Roberts, Jesse Engel, Douglas Eck, David Bamman, "Learning to Groove with Inverse
Sequence Transformations", ICML 2019.

**Changes made by Stackr** (CC BY 4.0 section 3(a)(1)(B)): 24 takes were selected; each beat was trimmed to two whole
bars (the most typical window of the take), each fill to one bar taken from a fill take of the same genre and
drummer; the Roland note numbers were reduced to an 11-piece General MIDI map (kick 36, side stick 37, snare 38,
closed hat 42, low tom 43, pedal hat 44, open hat 46, mid tom 47, crash 49, high tom 50, ride 51); percussion
without a matching sample was dropped; ticks were rebased to 480 per quarter note and stored as JSON. Timing and
velocities of the remaining notes are the drummers' own (no quantisation). Each groove file names its source
take and drummer (`source` field). Script: `tools/drums/build_patterns.py`. The dataset's own licence note is
`LICENSES/GMD-LICENSE.txt`.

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
