# UI rebuild -- design A ("deck") -- M13

Branch `mod/ui-deck`. Target: the chosen mockups `Main.dc.html` (Play), `Groups.dc.html`, `Drums.dc.html`
(1280x800 Play screen; 76 px sidebar, 84 px header, 64 px lanes, 92 px footer). Everything on screen is bound to
REAL app state: nothing is placeholder copy. The only synthetic thing is the optional `STACKR_DEMO` audio.

## Tokens (`Source/UI/Theme.h`)

bg `#14100D`, lane `#1C1712`, block `#1A1511` (idle `#16120E`), sidebar/footer `#0F0C0A`, hairline `#2A2119`, border `#3A2E22`,
text `#E8DDC9`, secondary `#9A8F7A`, tertiary `#6B5F4E`, amber `#E0A349` (playing), rust `#D4674A` (recording), overdub `#C98A34`,
armed `#E0C23F`, stopped `#6B5F4E`, empty `#4A4038`, playhead `#F3E6CC`. Fonts (bundled, SIL OFL, `Assets/Fonts`, embedded with
`juce_add_binary_data` target `StackrFonts`, registered in `deck/Fonts.cpp`): Barlow (body), Barlow Condensed (wordmark, group names,
tone name, big labels), JetBrains Mono (numbers). `theme::displayFont/labelFont/numericFont` now return these, so every older page picks
them up. `Fonts::make(face, cssPx, weight, letterSpacingPx)` maps CSS sizes 1:1 (point height).

## Component map (`Source/UI/deck/` unless noted)

| Piece | File | Notes |
|---|---|---|
| Sidebar | `UI/Sidebar.*`, `Icons.*`, `Logo.h` | 76 px rail, 52 px buttons, mockup SVG icons as `juce::Path` (parseSVGPath), active = `#241D16` + amber, hover, disabled, tooltips, logo tile (native redraw of `Assets/icon.svg`). |
| Play screen | `PlayView.*` | Owns header, `GroupsView`, footer, tone/tempo drawers and the ONE display-refresh clock. |
| Header / footer | `DeckChrome.*` | Wordmark, song subtitle, TEMPO, BAR.BEAT, beat dots; footer tone prev/next, TONE n/N + name, pedal hint, CLICK. |
| Group block | `GroupBlock.*` | Generic: `GroupInfo{letter,name,mode,badge,chips,status}` + a list of lanes. Filled from the real groups (A-D, Free/Exclusive/Step, LIVE / NEXT / STEP k/n / REPEAT k/N). `GroupsView` stacks blocks, owns lane drag-and-drop (lift shadow, drop highlight, "+ new group" zone). |
| Track lane | `TrackLane.*` | Number circle, name + state label, real min/max waveform bars (from the lane's `AudioThumbnail` layers), played portion + playhead, multiplier, M/S. |
| Shared widgets | `Widgets.h`, `PillRow.h`, `MiggyLookAndFeel` | Pill / round / chip buttons, card, section label, page header, option rows; popup menu look (rounded `#241D16` card, 38 px rows). Used by the Groups page; `DrumWidgets.h` pills follow the same look. |
| Groups page | `UI/GroupsPage.*` | Mockup layout: tracks -> group letters, group cards, selected-group settings, sequence column, presets. Same logic/callbacks as M12. |
| Wiring | `Source/MainComponentDeck.cpp` | `setupDeck`, `refreshDeckBlocks`, `updateDeckChrome`, menus, rename, demo. `MainComponent.cpp` only lost the old row/header layout code. |

## Motion: display-refresh driven, dirty-rect repaints

* One `juce::VBlankAttachment` (in `PlayView`) ticks at the display rate. Its timestamp is published as `FrameClock::now()` so every
  animation shares one time base. No `juce::Timer` is used for motion; `MainComponent`'s 60 Hz timer only does logic (state polling,
  thumbnails, status) and never repaints the window.
* Lanes read the audio-thread atomics themselves (`TrackState::loopState/playbackPos/recordPos/loopLength`, acquire/relaxed -- no
  audio-thread change at all). The block-quantised position is smoothed by `PositionInterpolator` (`Motion.h`): advance by frame dt,
  and pull toward each NEW observation with gain 0.25 (a tiny PLL). Worst step deviation 0.3-0.45 px/frame at 64-1024-sample buffers
  (`Tests/DeckMotionTests.cpp`).
* Per frame a lane repaints only: the strip the playhead swept (old..new x +- one bar), the number circle + label while a colour
  crossfades (150 ms ease-out) or the ARMED pulse runs, the wave on a colour change. Group blocks animate live/idle (200 ms), NEXT
  border/badge pulse (1.2 Hz) and lane dimming. Header repaints only the counter/dots, only when the beat changes.
* `paint()` allocates nothing: strings, fonts, bar heights live in members and are rebuilt only when their inputs change
  (`rebuildBars` at <= 15 Hz while recording).
* Measure: `STACKR_PERF=1` prints `[deck-perf]` every 5 s. Debug build, 4 playing lanes: tick avg ~25 us (max < 200 us), lane/block
  paint avg ~100-250 us per paint call, late frames ~0-2 per 300.

## Interactions

Lane: press circle = record/play/overdub (real `handleMainButtonTap`), click body = select (accent bar + ring), double-click name =
rename (persisted in settings `trackNames`), M/S, multiplier click (empty track + master), right-click menu (press action, stop,
undo/redo, clear, mute, solo, volume %, move to group, track settings, rename), drag body onto another block = `moveTrackToGroup`.
Group header: letter = switch (`switchToGroup`), mode chip / right-click = M12 group menu. Header TEMPO click toggles the tempo drawer,
footer tone name toggles the tone drawer (tone plug-in strip: load/open/save). Widgets never take keyboard focus; lanes re-grab it, so
all shortcuts keep working.

### Control -> action checklist (verified by driving the launched app, STACKR_DEMO=1/2, Quartz events)

| Control | Action | Verified |
|---|---|---|
| Sidebar Play/Songs/Tones/Drums/Groups/Pedal/Audio | `showPage` | Songs, Groups, Drums verified; others by code |
| Lane circle | record/play/overdub cycle on that track | armed (t4), recording via R |
| M / S | mute / solo atomics | mute verified |
| CLICK | metronome toggle | yes |
| Group letter | `switchToGroup` (NEXT, then LIVE at the loop end) | yes |
| Group mode chip / right-click header | group menu | menu shown |
| Lane drag | `moveTrackToGroup` | yes (track 4 -> group B) |
| Lane right-click | track menu | menu shown |
| Tone prev/next | `ToneStrip::prevTone/nextTone` | click only (no tones in test env) |
| Header TEMPO | tempo drawer | yes |
| Space / 1-4 / R / Delete / Cmd+Shift+Delete / M | stop-resume all / select / record / clear / clear all / metronome | yes |
| Up/Down, Left/Right, Cmd+Z, Cmd+Shift+Z, N/B, T, Cmd+N/O/S | unchanged handlers | by code (handlers untouched) |

## Deliberate deviations

* Per-track volume fader is gone from the lane (mockup has none): volume is in the lane menu (150..25 %) and Left/Right arrows.
* Input meter / gain knobs sit in the footer (hidden when the window is narrow); latency, glitch LED, FILE and the drum indicator in
  the header extras. Tempo and tone plug-in strips live in drawers.
* The active track is shown with an amber accent bar + ring (the mockup has no selection concept).
* The logo glow is a radial gradient (SVG filters are not drawn by JUCE).
* The Groups/Drums pages hide the slim top strip (they draw their own header); FILE is then reachable through the File menu.

## Demo mode

`STACKR_DEMO=1` installs three synthetic 4-bar loops into the REAL engine (`LoopEngine::installLoop`, the session-load path),
sets three real groups and resumes playback (volume 6 %); `=2` also queues a real group change. Default off.
