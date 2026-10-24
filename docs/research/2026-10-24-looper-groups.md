# Looper groups / exclusive / serial: research and proposal for Stackr

Confidence key: [V] read from the primary source this session; [R] recalled or secondary, verify before relying on it.

## 1. How other loopers do it

### Boss RC-500 / RC-600 / RC-505mk2 (same engine) [V]
Sources: RC-600 Parameter Guide https://static.roland.com/assets/media/pdf/RC-600_Parameter_eng02_W.pdf ; RC-505mk2 Parameter Guide https://static.roland.com/assets/media/pdf/RC-505mk2_Parameter_eng02_W.pdf ; owner's manual https://static.roland.com/assets/media/pdf/RC-600_eng02_W.pdf

There are no named groups. Exclusivity is a per-track flag, saved per memory (a "memory" is a song slot).
- **PLAY MODE** (per track, in LOOP > TRACK): `MULTI` (default; all tracks play) or `SINGLE` ("The currently-playing track stops when the other track starts playing"). Tracks set to SINGLE form one implicit exclusive set.
- **S.TRK CHANGE** (RC-505mk2 and RC-600 label it "SINGL CHNGE" in one place): `IMMEDIATE` or `LOOP END`. This is global per memory, in LOOP > PLAY. "If SINGL CHNGE is set to LOOP END, the track will change at the end of the loop."
- The switch is triggered by pressing REC/PLAY on the other track. The old track stops (cut at IMMEDIATE, or at the loop boundary). Its own STOP MODE is not mentioned for this case, so treat it as a plain stop.
- **START MODE** (per track): `IMMEDIATE` or `FADE` (fade-in).
- **STOP MODE** (per track): `IMMEDIATE`, `FADE`, or `LOOP` (continue to end of loop, then stop). A second STOP press during the wait stops immediately, and the REC/PLAY LED blinks while waiting.
- **FADE TIME IN / OUT** (memory-wide): `1/32 note` up to `64 MEAS`, default 2 MEAS.
- **1SHOT** (per track): `OFF` / `ON`. On = plays once and stops; pressing REC/PLAY again retriggers; no overdub.
- **REVERSE** (per track): `OFF` / `ON`. Cannot overdub after recording if on.
- **DUB MODE**: `OVERDUB`, `REPLACE1` (replace while hearing old), `REPLACE2` (replace silently).
- **REC ACTION**: `REC->DUB` or `REC->PLAY` (order of the press cycle).
- **LOOP SYNC** (per track): ON aligns the track start to the master loop. A track started mid-loop joins at the current position. OFF means it free-runs at its own length and always starts from its beginning. **MEASURE**: `AUTO`, `FREE`, or a fixed number of measures.
- **QUANTIZE**: `OFF` or `MEASURE`. Applies to recording only. **LOOP LENGTH**: `AUTO` or a number of measures.
- **TEMPO SYNC** SW / MODE (`PITCH`, `XFADE`) / SPEED (`HALF`, `NORMAL`, `DOUBLE`), with **SPEED CHANGE** `IMMEDIATE` or `LOOP END`.
- **Sequencing across memories**: the Parameter Guide lists only memory step controls (`MEMORY INC1/INC2/DEC`). Memory changes are manual (pedal press), so there is no auto-advance after N loops. The RC-300 has a separate "play tracks sequentially" feature, but the Roland support page was blocked, so [R] only.
- **Pedal gestures**: tap REC/PLAY cycles rec, dub, play. Tap STOP stops; a second tap stops immediately. Hold REC/PLAY or STOP is assignable (undo, clear). A MEMORY INC hold can be assigned to DEC.

### HeadRush Looperboard / Sheeran Looper X (same firmware family) [V]
Source: Looperboard User Guide https://cdn.inmusicbrands.com/HeadRush/looperboard/Looperboard-User-Guide-v2_0_0%5B0805%5D.pdf ; Looper X FAQ https://support.headrushfx.com/en/support/solutions/articles/69000852044-sheeran-looper-x-frequently-asked-questions

The global **Looper Mode** is chosen before recording and cannot always be changed afterward:
- **Fixed**: all tracks the same length, immediate actions.
- **Serial**: one track plays at a time, each a different length. This is the song-section mode ("verse, chorus, bridge and outro"). A stopped track set to play or rec/dub is armed (the LED flashes green or red) and starts "as soon as the currently playing track reaches its end and stops". Overdub on the playing track is immediate.
- **Sync**: multiple tracks, lengths must be multiples of the primary track.
- **Serial-Sync**: one primary track (drums) always plays, and one other track at a time is switched aligned to the primary.
- **Free**: all tracks, any lengths, immediate.

Per-track settings (Sync and Serial-Sync only):
- **Track Stop**: `NOW`, `FADE`, `END`. Serial-Sync allows only NOW or END.
- **Track Start**: `NOW` or `ALIGNED`. In Serial-Sync, NOW also sends the primary back to bar 1.
- **One Shot**: per track.
- **Feedback (Decay)**: per track.
- **Quantize**: on/off, with 1 bar, 1/2, 1/4, 1/8 or 1/16 grid.

Footswitch settings:
- **Rec/Play/Dub After Record**: `Play` / `Overdub`.
- **Rec/Play/Dub After Stop**: `Play` / `Overdub`.
- **Hold function** (1.5 s): Peel or Clear.
- **Stop/Undo Hold**: Undo/Redo or Clear.
- **Start/Stop All After Stop**: `Return` (restart from the top) or `Pause` (resume).
- **Fixed Mode Recording**: `All` / `Solo`.
- **Record/Dub**: `One` / `Multi`.

Switching is by pressing the other track's footswitch. There is no auto-advance after N loops. Each track plays to its end, and the user advances by arming the next one.

### TC Electronic Ditto X4 [R, secondary: https://guitar.com/review/tc-electronic-ditto-x4-looper-review/ ]
Two loops with a **Serial / Sync** toggle. Serial keeps the two loops independent (verse/chorus) and switches between them seamlessly. Sync plays both, the second at a multiple of the first's length. A press on a track's footswitch switches at the loop end. Decay is a master knob. There is no auto-advance.

### Loopy Pro (iOS) [V via docs summary: https://www.loopypro.com/manual ]
- **Groups**: clips can sit in an exclusive ("radio") group, so only one plays at a time.
- **Follow Actions**: triggers are Play / Stop / Record / Record Stop. Actions include "Record then play", "Overdub", "Play once" and a target. There is an **"After N repeats"** option.
- **Quantization**: None / Beat / Bar / "Loop end".
- **Fade** is available on start and stop.
- This is the richest model and the best fit for the serial/auto-advance requirement. It is configured per clip, colour or project.

### EHX 95000 / 45000, Pigtronix Infinity 3, Boomerang III [R, not verified]
The EHX manual URL returned 404 and searches did not reach the Pigtronix or Boomerang manuals.
- **EHX 95000**: 8 tracks with per-track sync, quantize and reverse. It has a "song" structure that switches at loop end [R].
- **Infinity 3**: 3 loop slots with a chain function and per-loop "next" behavior [R].
- **Boomerang III**: 4 tracks with a Sync/Sequential toggle; it can chain loops with "Next" [R].
Do not cite specifics without checking the manuals.

## 2. Proposed Stackr model

### Concepts
- **Track**: one of the 4 existing tracks. It is a member of exactly one Group. Default: all four in Group A, mode Free.
- **Group**: an ordered set of tracks, up to 4 groups in total (a group may be empty).
- **Group mode**:
  - **Free**: tracks play independently (RC `MULTI`).
  - **Exclusive**: starting any track or group in the exclusive set stops the others (RC `SINGLE`, Looperboard Serial).
  - **Step**: the group is one step of a **Sequence** (Ditto X4 / Looperboard Serial plus Loopy follow actions).
- **Scope of exclusivity**: Exclusive acts between Groups, not within one. A Group is the unit that plays or stops. Free groups are unaffected.
- **Sequence**: an ordered list of Groups (e.g. A, B, C, A), with a per-step repeat count and a loop-back setting.

### Settings table

| Setting | Options | Default | Borrowed from |
|---|---|---|---|
| Track > Group | A / B / C / D | A | Loopy groups |
| Group > Mode | Free / Exclusive / Step | Free | RC PLAY MODE, Looperboard modes |
| Group > Change timing | Immediate / Loop end / Bar | Loop end | RC S.TRK CHANGE, Loopy quantization |
| Group > Outgoing transition | Cut / Fade / Let ring to end | Let ring to end | RC STOP MODE, Looperboard Track Stop |
| Group > Incoming transition | Immediate / Fade-in | Immediate | RC START MODE |
| Group > Fade time | 1/4 beat to 8 bars | 1 bar | RC FADE TIME |
| Group > Repeats | 1 to 8 / infinite | Infinite | Loopy "after N repeats" |
| Group > After repeats | Hold / Stop / Go to next step / Go to step X | Hold | Loopy follow actions |
| Group > Return to | None / First step / Last-played group | None | Stackr-specific |
| Sequence > Advance | Manual (pedal) / Auto after N repeats | Manual | Looperboard (manual) vs Loopy (auto) |
| Sequence > End of list | Stop / Loop / Hold last | Loop | new |
| Track > Play once (one-shot) | Off / On | Off | RC 1SHOT, Looperboard One Shot |
| Track > Direction | Forward / Reverse | Forward | RC REVERSE |
| Track > Dub mode | Overdub / Replace | Overdub | RC DUB MODE |
| Track > Rec action | Rec to Dub / Rec to Play | Rec to Play | RC REC ACTION, Looperboard After Record |
| Track > Stopped-press action | Play / Overdub | Play | Looperboard After Stop |
| Track > Sync | Master-aligned / Free-run | Master-aligned | RC LOOP SYNC |
| Global > Quantize | Off / Bar / Beat | Bar | RC QUANTIZE, Looperboard Quantize |
| Global > Start/Stop All after stop | Restart / Resume | Restart | Looperboard |

Pedal gestures to keep: tap = state cycle, hold = undo or clear, double-tap on stop = force an immediate cut (RC second-STOP).

### Example setups
1. **Verse/chorus exclusive, free drums**: Group A = tracks 1-2 (verse), Group B = track 3 (chorus), both Exclusive with Loop end timing and Let ring. Group C = track 4 (drums), Free. Pressing B arms it, A rings to its end, then B starts. Drums are untouched. This matches RC SINGLE plus LOOP END, and Looperboard Serial-Sync with the primary track as drums.
2. **Serial song with auto-advance**: Groups Intro, Verse, Chorus, Outro are all Step. Intro repeats 1 then goes to next. Verse repeats 2 then next. Chorus repeats 4 then next. Outro stops after 1. Advance is Auto, and one pedal press skips ahead early. (Loopy-style; no hardware looper here does it.)
3. **Manual serial with return**: Verse and Chorus are Step with Hold. Chorus has Return to First step after 1 repeat, so each chorus falls back to the verse automatically.
4. **One-shot ending**: Group Outro has Play once, Fade out on the outgoing transition, and End of list = Stop. Pressing the Outro pedal arms it at the next loop end, plays once, fades and stops.

### Tricky live interactions
- **Recording into an inactive group**: Looperboard Serial requires the recording track to be armed and waits for the active loop's end. Stackr should let it arm and show a flashing LED, and must not stop the playing group until the change fires. Decide whether the first recording defines the group's length.
- **Empty groups**: skip them in a sequence. Switching to an empty exclusive group should not silence the current one. Show a warning instead of an empty cut.
- **Overdub while a change is queued**: Looperboard allows immediate overdub on the playing track while another is armed. The overdub must keep running, and the pending change should either wait for the overdub to finish or cancel it. Pick one and document it. Safest: allow, and apply the change at the loop end after the overdub layer commits.
- **Cancel an armed change**: a second press on the same pedal should cancel it (RC double-stop analogue).
- **Different loop lengths**: Exclusive groups with unequal lengths need Loop-end timing relative to the outgoing group. Bar timing only makes sense with a shared master.
- **Auto-advance versus manual presses**: a manual press during a countdown should win and reset the repeat counter.
- **Real-time safety**: group switching, repeat counting and arming must be driven by atomics in AudioState/TrackState evaluated at loop boundaries inside processBlock (no allocation, no locks), per CODEMAP.md section 5.
