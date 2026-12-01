# M4 - Track sections (groups / scenes) - design

Branch `mod/sections`. Builds on RC sync (M2: master clock / boundaries) and Pedal Setup (M3: reserved
"switch section" action). Vision: the feature vision notes (not published) section 2 incl. the drag-to-split idea.

## Model
- The 4 tracks are partitioned into **ordered, contiguous sections** (a section = a run of adjacent rows).
  Default: one section with all 4 tracks, Switching - behaviour identical to before.
- Each section has a **mode**: *Switching* (mutually exclusive with the other switching sections; exactly one is
  *current* and sounds) or *Free* (ignores switching entirely) and an **outgoing fade** (30 / 100 / 250 ms,
  default 30 ms = short de-click).
- `SectionLayout` (`Source/Audio/Sections.h`) is a value type edited on the message thread, packed into **one
  32-bit atomic word** (count, free flags, tail, track masks) published to the audio thread.

## Switching
- Activating a track in a switching section that is not current (record on an empty track, play/resume a stopped
  one) **queues** a switch (`SectionControl::queued`). Stopped tracks are started by the switch itself, empty
  tracks run the normal queued record start (M2) which lands on the same boundary.
- In the audio callback (`AudioEngine`), with the M2 `MasterTimeline`, a due switch executes at the **master-loop
  boundary sample**: if the boundary is inside the block, the block is processed in two parts around it.
  No master / nothing playing: executes immediately. A request within the M2 grace (80 ms after a boundary) executes
  at that boundary, like a queued record start.
- Execution (`planSwitch`): tracks of other switching sections: Playing/Overdubbing -> fade out then Stopped
  (an overdub is ended first), Armed -> cancelled; tracks of the target section: Stopped -> resume on the master
  timeline with fade-in (Playing but fading out -> fade back up). Recording tracks and free sections are untouched.
- Fades are audio-thread linear gain ramps inside `LoopEngine::mixLoopSection`; only atomic stores and audio-owned
  fields - RT-safe. The loop length stays the master length (recording into a new section uses M2 logic).
- Second press on a queued section's stopped track, or any press in the current section while one is pending,
  **cancels** the pending switch; re-queueing replaces it.
- Clear-all resets the queue and current section; the section layout itself is kept.

## UI
- Play screen: with >1 section, a `SectionHeader` strip sits above each block: `SECTION n`, mode chip (click
  toggles Switching/Free), fade chip (click cycles 30/100/250 ms), status `NEXT >` (queued) or `LIVE`.
  Non-live switching sections are dimmed.
- **Drag-to-split**: each row has a grip on its left. Drag down ~0.6 row height: if the row has a divider below it,
  it moves into the next section; otherwise it (and rows under it in its block) split off into a new section.
  Drag up: merges into the section above. Click on the grip opens the same two choices as a menu (fallback).
  New sections inherit mode/fade of the section they split from; merging keeps the destination's.
- Keyboard: `N` = next section.

## Pedal
- `SwitchSection` (section index 1-4 stored in the action's `track` field, persisted) and new `NextSection`
  ("next_section") are real actions; "switch_section" keeps its stored name. Both move the selected track to the
  first track of the target section. Pressing the action for the current/queued section cancels the pending switch.

## Persistence
Settings key `sectionLayout` (JSON `{"version":1,"sections":[{"tracks":[0,1],"mode":"switching","tailMs":30},...]}`).
Any malformed data (bad JSON, non-contiguous/duplicate tracks, unknown mode) is rejected -> default layout.

## Decisions (undecided questions -> conservative, stage-safe)
- Sections are contiguous runs of adjacent rows; tracks are never reordered.
- New/split sections default to Switching (inherit); a single section never shows headers.
- Switching resumes **all** stopped, non-empty tracks of the target section (the section is the unit).
- A switch is **refused** (with a notice) while a track in an outgoing switching section is Recording - finishing a
  recording needs message-thread work, so we never cut one on the audio thread.
- A switch ending an overdub keeps the layer (audio thread ends the overdub; UI refreshes the snapshot).
- Fade lengths are fixed ms choices (no tempo tracking); tail applies to the *outgoing* section; fade-in uses the target's.
- Editing the layout while playing does not stop anything; the "current" section becomes the one with playing
  tracks (else the previous/first switching one) and any queued switch is dropped.
- Stop/resume-all (Space, pedal) only resume tracks that may sound now (current section + free sections).

## Tests
`Tests/SectionsTests.cpp`: default layout unchanged, split/merge ops, pack/unpack, JSON round trip + malformed,
switch plan (incl. free sections, armed/empty targets), switch lands exactly on the boundary sample (several
block sizes/request times), grace, cancel/re-queue/stale, no-master immediate, press planning, engine fade
(monotone, no step above the ramp slope, Stopped at the end, resume at full level, fade back in, overdub ended,
arm cancelled), clear-all reset. `PedalLayoutTests`: section action persistence/catalog.
