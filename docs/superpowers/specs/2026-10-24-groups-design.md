# M12 - Groups (replaces M4 sections)

Research: `docs/research/2026-10-24-looper-groups.md`. Code: `Source/Audio/Groups.h/.cpp`, `AudioEngine::executeGroupEvent`, `Source/UI/GroupHeader.h`, `GroupsPage`.

## Model
- 4 tracks, each in exactly one of groups A-D (default: all in A, Free = plain looper).
- Mode: **Free** (independent), **Exclusive**, **Step**. The *exclusive set* = Exclusive + Step groups; exactly one is LIVE (`current`, may be none). Free groups are never touched. Step groups also form the **sequence** in A-D order.
- Per set group: change timing (Immediate / Loop end / Next bar), outgoing (Cut / Fade out / Let it finish), incoming (Start now / Fade in). Step only: repeats (1,2,4,8,endless), after repeats (Keep looping / Next step / Back to first). Global: sequence advance (Manual / Auto), end of list (Start over / Stop / Keep last), fade time (auto = one beat, 250 ms without a grid; 100/250/500/1000 ms).
- Defaults (stage-safe): timing Loop end, outgoing Cut (30 ms de-click fade, never a hard cut), incoming Start now (10 ms), repeats endless, keep looping, Manual, Start over.

## Precise definitions
- *Timing belongs to the group being entered; outgoing to the group being left; incoming to the group entered.*
- **Cycle track** = longest sounding track of the live group (lowest index on ties). **Repeat** = one pass (wrap) of the cycle track. **Loop end** = next wrap of the live group's cycle track (a wrap passed within 80 ms counts as now); with nothing sounding in it, the next master boundary (now if no master). **Next bar** = next bar line of the tempo grid on the master clock; no grid or no running master -> Loop end.
- Incoming tracks start from the **top** of their loop when the change is at a boundary (Loop end/Next bar/auto); for **Immediate** they rejoin the master phase (stay in time with free drums). The loop's phase origin becomes the start clock, so later rejoins stay consistent.
- **Let it finish**: each outgoing sounding track plays to its own next loop end (a 3 ms micro fade), then stops; an overdub is ended at the change. Going back to the group cancels it.
- Counter: first pass after a change starts at 0; each cycle wrap increments; with Advance=Auto and finite repeats, completion at the wrap performs *After repeats* at that exact sample. Manual advance: counter runs, nothing moves. Auto is suppressed while a track of the live group is Recording or while any manual request is pending (manual wins; the new group resets the counter).
- Sequence nav (pedal Next/Prev step, N/B): next non-empty Step after the live (or queued) group; past the last step -> End of list; Prev never wraps. From a non-step group, Next enters at the next/first step.

## Pedal / press behaviour
- Pressing a track of a non-live set group queues that group (NEXT); pressing again cancels; pedal double-tap right after the queuing tap = switch Immediately. Pressing a live-group track while a change is pending cancels it. A recording in progress in another set group makes the press refuse.
- Actions: Switch to group N, Next step, Previous step (old `switch_section`/`next_section` names load as SwitchGroup/NextStep).

## Tricky cases (decisions)
- **Recording into an inactive group** (per-group setting `instantRecord`, "Record on an empty track switches": **Right away** = default, or **Like a normal press**):
  - *Right away* (F2): the press switches NOW. The old exclusive group stops with a 10 ms fade (`RECORD_CUT_MS`, always a Cut, whatever its Outgoing setting; an overdub is ended; Free groups are never touched) via the queue timing `TIMING_RECORD_NOW`; the pressed track is armed in `armMode` instant: the audio thread starts recording at the press block plus the latency compensation, with the **loop's phase origin = the press clock** (no waiting for a boundary). Stop = the usual quantized stop (any N x master). With no master yet, the old immediate path is used.
  - *Grid*: new recording is anchored to the CURRENT master grid (its downbeat is at the press, off the bar), so Free tracks, drums and the click never jump. Only when nothing else plays (`recordMayReanchor`: no Free track sounding/armed, no other content in the target group, and the engine sees no drums running) the master clock restarts at 0 at the press, so the new recording starts on the grid's bar 1 and later switches/loops stay on its beat. The master length is unchanged. The clock does not park while the instant start is Armed.
  - *Like a normal press*: the old behaviour: arm for the master boundary, change queued with timing = master boundary (the playing group is not touched until then). If the target is empty at fire time (arm cancelled) the change is dropped.
  - PLAY presses on existing loops always follow the group's change timing; only record presses are instant. `instantRecord` is message-thread-only (not in the packed word); JSON key `instantRecord` (missing = true).
- **Empty groups**: skipped in sequences; switching to an empty group is refused (notice) and a queued change to one is dropped - the live group is never silenced. Armed counts as content (user is recording there).
- **Overdub while a change is queued**: allowed; any timing except Loop end is promoted to Loop end while an outgoing track overdubs, so the layer commits at the loop end.
- **Unequal lengths**: Loop end follows the outgoing cycle track; Let it finish lets shorter/longer tracks end on their own wraps.
- Loops shorter than one audio block are not supported for repeat counting (one wrap per block counted).
- Editing groups while loops play: tracks that end up in a non-live set group are stopped; splitting a Free group via drag/menu makes both halves Exclusive; new groups inherit their source's settings (including `instantRecord`); a group set Exclusive next to a Free one only affects its own tracks; emptied groups reset.

## Engine
`GroupRuntime::plan` (audio thread, no alloc) per block -> POD `BlockPlan` (<= 8 events: Change / TrackStop). `runBlockWithEvents` splits the block at each event offset (`runBlockWithSwitch` replaced). State: `GroupControl` atomics (packed 64-bit config, `current`, queue word, `repeatDone`, `changeSerial`). Public renames: `AudioEngine::getSections()` -> `getGroups()` (`groups::GroupControl`: `publish(GroupsConfig)`, `current()`, `queued()`, `requestSwitch(group, timingOverride)`, `cancelSwitch()`, `setCurrent()`); `LoopEngine::section*` fade methods unchanged, added `sectionStartFromTop`, `sectionEndOverdub`.

## Persistence / migration
Settings key `groupsConfig` (JSON v2: `groups[{name,tracks,mode,timing,outgoing,incoming,repeats,afterRepeats}]`, `sequence{advance,endOfList}`, `fadeMs`); old `sectionLayout` setting, song `sections`, session `sections` and the legacy JSON load through `GroupsConfig::fromJson` (sections -> groups in order, switching -> Exclusive, free -> Free, tail > 50 ms -> Fade out + fade time; a lone switching section -> Free). Songs/sessions now write `groups`.

## UI (minimal; full redesign is next)
Play: group headers (letter, name, mode, STEP x/n, REPEAT k/N, NEXT pulse, LIVE flash); drag a row by its grip to another group or the "+ New group" zone (~150 ms slide); right-click rows (Move to group, Clear, Undo/Redo, Track settings) and headers (Mode, timing, outgoing, Rename, Switch now, Group settings). Groups page (sidebar): assignment, all settings, presets (All free / Verse / chorus / Song in steps), plain-English summary.

## Tests
`GroupsTests` (pure: packing, JSON/migration, timing, exclusive, let-finish, fades, steps, end-of-list, cancel/immediate, empty, recording-inactive, overdub, block splitting, engine fades), `GroupsTests.testInstantRecord` (F2: quick-cut change, reanchor rule, setting/JSON, drag-split defaults), `GroupsEngineTests` (real callback, boundary-sample exactness for several block sizes, unequal let-finish, auto step sequence, overdub), plus Pedal/Songs/Session migration tests.

## Review fixes (after adb8adf)
- **Wrap-ending fades**: a track that stops exactly at its loop end (Cut / Let it finish) gets a positional gain ramp over its last 30 ms (10 ms for Let it finish), armed by `GroupRuntime` as soon as a change to loop end is pending (`LoopEngine::sectionArmWrapFade`), then stops at the wrap sample (`sectionStopNow`): nothing of the outgoing downbeat plays under the new group, even for overdub layers that are not seam-faded. A press inside the 80 ms grace after a wrap is a late "now" and uses the normal fade. Fade out keeps its fade starting at the change (a deliberate cross-fade).
- **Config hand-over**: edits go through `GroupControl::applyConfig` (old->new group remap + fallback + reset flag), applied by the audio thread at the start of its next block, so an automatic advance is never overwritten. Only membership/mode changes reset the queue/counter/marks; strays are faded by a `Reconcile` event (no hard stop). `setCurrent`/prepare bump `resetSerial` so stale "let it finish" marks are dropped.
- Next bar rejoins the master phase (only Loop end starts from the top); with no Step groups next/prev step cycle through Exclusive groups (migrated pedals); Let-it-finish stops at the same offset as a change back into the group do not fire; every wrap in a block is counted (tiny loops).
- Loop end = the live group's LONGEST loop (any N x master): a 4x lead track makes the change wait for it. Use Immediate / Next bar if that is too long.
