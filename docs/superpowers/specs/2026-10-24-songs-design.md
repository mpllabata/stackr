# M7 — Songs, set lists, sidebar (design)

Status: implemented on `mod/songs`. Builds on M3 (PedalLayout), M4 (sections), M5 (tone list/switcher), M6 (sessions).

## Model
- **Song** (`Source/Songs/SongModel.h`): `id` (Uuid), `name`, `order`, `createdMs`, `toneIds[]` (references into the tone library), `sections` (SectionLayout JSON object or null = default layout), `pedalLayout` (PedalLayout JSON object or null = use the default pedal layout), `tempo` (opaque JSON object or null; the tempo module owns its shape and wires it later via `SongHost::applyTempo`), `sessionPath` (linked session, or null; stored, not yet used by the UI).
- **SetList**: `id`, `name`, `songIds[]` (no duplicates). Navigation never wraps.
- Files: `~/Library/Application Support/Stackr/Songs/<id>.stackrsong`, `.../SetLists/<id>.stackrsetlist`. JSON with `kind` and `version` (1). Atomic writes. Unknown fields ignored, wrong-typed optionals dropped, invalid/newer-version files skipped and reported (never fatal, never rewritten). Duplicate ids: first file wins.

## Behaviour
- **Applying a song** (`SongController::applySong` through `SongHost`): sections (default if none) → pedal (override or default) → tempo → tone list (first tone applied via ToneSwitcher). Deterministic: a song without a captured layout resets to defaults so nothing leaks from the previous song.
- **Select from the UI**: no loops → apply. Loops exist → async "Clear loops and switch to X?"; OK clears loops then applies, Cancel changes nothing. Re-selecting the active song with loops is a no-op.
- **Pedal Next/Prev song** (`stepSong`): steps through the active set list, no wrap (notice at the ends); if the active song is not in the list, Next goes to the first entry, Prev does nothing. No loops → switches immediately (no screen needed). Loops exist (decision, conservative) → the first press only **arms**: notice "Next: X - press again to confirm (clears loops)"; the same direction on the same target within 5 s clears loops and switches; the other direction re-arms for that target; the window expiring re-arms. Editing the set list disarms. Loops are never cleared by a single press.
- **Restore on launch**: `activeSetListId` / `activeSongId` in settings. The song's sections, pedal layout and tone list are applied, but no tone is loaded and nothing is cleared: the persisted chain state is still the last live sound (the tone list's current tone is whatever the list holds; if it differs from the live sound the first Next/First tone press corrects it).
- **Editing the active song** keeps the sound: changing its tone list re-applies the list passively (current tone kept if still present).
- **Pedal layout ownership**: the `pedalLayout` setting stays the default layout. If the active song has an override, edits on the Pedal Setup page are saved into the song; otherwise into the default. "Remove song override" drops it. "Capture sections + pedal" stores the current live sections and live pedal layout (as an override) into the selected song.

## Review fixes (after 5d5ec07)
- Arm and dialog confirmations are tied to a **loop epoch** (`SongHost::loopEpoch`, bumped whenever loops are cleared) and, for dialogs, to the active song at open time; stale ones are dropped.
- Set lists keep ids of songs that failed to load (shown as "(missing song)", skipped for navigation/position), so an edit never erases them from disk.
- `SongLibrary` remembers each item's source file (save/delete go through it); a duplicate id gets a fresh id and its own file (the id-named file keeps the original).
- An unparsable song pedal override counts as no override (notice; file untouched). After a tone-list switch where the live sound is not in the new list, the list has no current tone (`Tone -/N`) and Next lands on tone 1.

## UI
- **Sidebar** (`Sidebar`): Play, Songs & Set Lists, Tones, Pedal Setup, Audio, Drums (disabled, "soon"); collapsible to initials; state persisted (`sidebarCollapsed`).
- **Play**: unchanged lanes/transport/ToneStrip; the device and buffer selectors, MEASURE button and PEDAL button left the top strip (Audio page / Pedal Setup page). Top strip shows `Song: <name> · Tone 2/4: Crunch · Set 3/8` (or `No song selected`). Looper keys only act on Play (the R-key listener is removed on other pages). Pedal control works on every page.
- **Songs & Set Lists page**: songs (new/rename/delete/reorder/select), song detail (tone list from the library with add/remove/reorder, "Use active tone list", capture, clear pedal override, info line), set lists (combo, new/rename/delete, make active, songs with add/remove/reorder).
- **Tones page**: library list, rename, delete (confirm), add/remove from the active list, switch to. Saving a tone stays on Play (needs the live sound). Deleted tones show as "(missing tone)" in songs and are skipped.
- **Pedal Setup page**: `PedalSetupPanel` hosted in a viewport; the old `PedalSetupWindow` was removed. Leaving the page cancels learn mode.
- **Audio page**: re-parents `DeviceSelector`, `BufferSizeSelector`, MEASURE. Gain knobs stay on Play.
- All prompts are async (`Dialogs.h`); no modal loops.

## Module split
`SongModel` (data/JSON) · `SongLibrary` (files) · `SongController` + `SongHost` (rules, narrow interface; `MainComponent` is the host) · UI pages as separate components. Tests: `Tests/SongsTests.cpp` (round-trip, corruption, library, set-list navigation, apply hooks via a fake host, loop confirmation, pedal arm/confirm, ordering/deletion, late dialog answer after destruction).

## Not done / follow-ups
- Tempo is carried, not interpreted. Linked session path has no UI.
- A song's tone list and the Play "Tones" menu list are separate working copies: toggling tones in the Play menu does not edit the song (use "Use active tone list").
- Not visually verified on screen; see TESTING.md M7.
