# Manual QA checklist

Automated tests (`ctest`, including the 63 virtual-gig scenarios, see [virtual-gig.md](virtual-gig.md)) cover timing, state machines and
file formats. This checklist is for what only a human with a guitar, an audio interface and a MIDI pedal can judge: feel, sound,
hardware behaviour and the UI. Run `ctest -C Debug -R VirtualGig` (about 30 s) first.

Mark each item: `[ ]` untested, `[x]` passed, `[!]` failed (add a note).

Suggested order for a first session (about 1 h): Baseline, Loop sync, Click-free transitions, Plugin safety (core looping must be solid),
then the UI, groups, tempo, drums, pedal setup, tones, sessions and songs. Stop at the first failure in the first four sections.

---

## Baseline (tone chain + act-on-press pedal)

- [ ] Tap a pedal button → the action fires on the **press**, not the release.
- [ ] Double-tap within ~300 ms → acts as a double-tap and the first tap is reverted cleanly (no stray
      record start).
- [ ] Hold ~0.6 s → hold action fires; it never fires on a normal tap.
- [ ] Tone strip: Load Guitar Rig 7, open its editor, bypass on/off. Recorded loops sound like the
      live tone.
- [ ] Quit and relaunch → the Guitar Rig plugin and its state come back.

## RC-style loop sync

Needs a guitar/interface (or the keyboard: `R` = record button, `1`-`4` select track). Use a
metronome or a simple rhythm so you can hear alignment. Loop 1 defines the "bar".

- [ ] Track 1: record a ~2 s rhythm and press again to close it. It records and loops exactly as
      before (no waiting, no new states).
- [ ] Track 2: press record **mid-loop**. The lane shows a yellow pulsing **WAITING** and the big
      button says **CANCEL**. Nothing is recorded yet. Recording turns red exactly when track 1
      wraps to its start.
- [ ] Play a part that starts on the downbeat, then press again near the end of the bar. The loop
      closes on the master boundary and plays back with its downbeat on track 1's downbeat (no
      flam/offset between the two when both play).
- [ ] Press stop **slightly late** (up to ~25 % of the bar after the boundary): the loop still
      closes on the boundary (snaps down), and keeps playing in time with track 1.
- [ ] Press stop **early** (before the boundary): it rounds up to the boundary; the missing end is
      silence, still in time.
- [ ] Track 3: press record, then press the same button again before the bar wraps. WAITING
      disappears and the track is empty again; no recording starts at the wrap.
- [ ] Pedal: with a footswitch, tap track 2 a few ms **after** track 1 wraps (up to ~80 ms late).
      It should still start recording from that downbeat; the first notes are not clipped.
- [ ] Pedal: tap, then double-tap quickly on an empty track: it ends up empty (not armed, not
      recording).
- [ ] Stop track 2 (or Space for all), then resume: tracks come back together and stay aligned.
      Resume track 2 alone while track 1 plays: it joins in time with the bar (may start mid-loop).
- [ ] Latency feel: with the round-trip estimate shown at the top (or after MEASURE), a note you
      play dead on the beat lands on the beat in the loop. If it is consistently early or late,
      note by how many ms (compensation follow-up).
- [ ] Record track 2 as a 2x loop (hold two bars), starting it on the master's second pass. Both stay
      in time on every pass, and after Space stop/resume.
- [ ] While a track is WAITING, press Space or STOP: it cancels (back to empty).
- [ ] Clear all tracks, record a new first loop at a different length: sync follows the new master.

## Pedal Setup page

Needs the MIDI pedal. Open it with the **PEDAL** button in the top strip.

- [ ] (Fresh settings: no saved layout.) Click **Use CC 32-35 preset**: with 4 buttons shown (CC 32-35, ch 1, momentary), the pedal behaves
      as it did before the unbound default: tap = record/play/overdub on press, hold ~0.6 s = clear, double-tap = stop
      (first tap reverted). Check all four buttons/tracks.
- [ ] Learn each of your 4 buttons: click **Learn**, follow the prompt (press and hold ~1 s, release).
      The row shows the learned message and behaviour (expected: momentary). Note anything else it reports.
- [ ] While the prompt is showing, press the pedal: nothing records/plays/clears (learning fires no actions).
- [ ] Learn a button that sends one message per press: after ~3 s it asks to press again; confirm it ends
      up "single press" or "latching" as appropriate, and **Hold** is greyed out.
- [ ] Remap: set button 1 Tap to "Undo" and button 2 Double tap to "Stop all"; confirm they work. Set
      Tap to "Select next track" and confirm the active track moves.
- [ ] A "(coming soon)" action (e.g. Next tone) does nothing when triggered and doesn't break anything.
- [ ] Change **Buttons** to 2 then 6: extra buttons show "not learned" and do nothing until learned.
- [ ] Try to learn a message already used by another button: it is refused with a message.
- [ ] Quit and relaunch: the layout (count, learned messages, actions) is still there.
- [ ] **Use CC 32-35 preset** brings back CC 32-35 behaviour immediately.
- [ ] Unplug the pedal **during** a Learn: the prompt switches to "MIDI device disconnected". Replug,
      Learn again, it works. Pedal buttons also work again after replug outside Learn.
- [ ] Close the Pedal Setup window mid-Learn, then use the pedal: it controls the looper normally.

## Session save/load

Needs guitar/interface. Shortcuts: Cmd+N new, Cmd+O open, Cmd+S save,
Cmd+Shift+S save as; also the **File** menu in the macOS menu bar and the **FILE** button in the top strip.
A session is a folder `<name>.stackr/` (see `docs/session-format.md`).

- [ ] Record a master loop on track 1 and a 2x loop on track 2, overdub track 1 once, set track 2 volume to ~50% and mute it, split sections ({1,2} {3,4}). Press Cmd+S: a save dialog appears (native, no beachball); choose Desktop / `test`. Notice "Saved test"; title bar reads "Stackr - test". **Audio keeps playing without any glitch while saving.**
- [ ] In Finder: `test.stackr` contains `session.json`, `track1.wav`, `track1-undo.wav`, `track2.wav`. Drag `track1.wav` into any audio app: it is your loop (32-bit float mono).
- [ ] Make a change (record or move a fader): title shows " *". Cmd+S again saves to the same place with no dialog; the " *" disappears.
- [ ] Cmd+N with unsaved changes: Save / Don't Save / Cancel sheet. Cancel keeps everything; Don't Save clears all tracks and resets faders, title "Untitled".
- [ ] Cmd+O, choose `test.stackr` (select the folder and press Open): tracks come up **Stopped** with waveforms, mixer settings (volume, mute) and section layout as saved. Press Space: loops start together and **in sync** (track 2 locks to track 1). Undo on track 1 still removes the overdub layer.
- [ ] Open while loops are playing and nothing changed: "Loops are running" confirmation before they are replaced.
- [ ] Cmd+S while a track is Recording: notice "Finish recording before saving", nothing written. While Overdubbing: saves (captures the layers up to now), audio unaffected.
- [ ] Save As over an existing session: macOS asks to replace; afterwards the old content is fully replaced and no `.saving` / `.replaced` folders are left next to it.
- [ ] Quit (Cmd+Q) with unsaved changes: Save / Don't Save / Cancel. Cancel stays in the app. Quit with no changes: quits at once.
- [ ] Relaunch: "Reopen last session?" appears; Not now leaves everything empty and silent; Open loads it Stopped.
- [ ] Sample-rate mismatch: save at 48 kHz, switch the interface to 44.1 kHz (the app clears loops), open the session: loops load with a "Resampled" note, play at the right pitch and speed and stay aligned with each other.
- [ ] Degraded folder: quit, delete `track2.wav` from `test.stackr`, open it: a warning lists "Track 2 ... missing" and the other tracks load. Corrupt `session.json` (type junk): "Could not open session" and the running state is untouched. Set `"version": 99`: refused with an "update Stackr" message.
- [ ] Open a session folder while no audio device is connected: notice "Start an audio device before opening a session" (nothing breaks).
- [ ] A long loop (about 2 minutes, 1-2 tracks) saves/loads without freezing the UI or glitching playing audio (the copy is a brief message-thread stall only).

## Tone snapshots

Needs the real rig (Guitar Rig 7, guitar, headphones) and the pedal for the pedal steps.

- [ ] Load Guitar Rig 7. Dial in a clean sound in its editor, press **Save tone**, name it "Clean". The strip shows `Tone 1/1: Clean`. Repeat for "Crunch" and "Lead" (change the GR7 preset/amp each time): `Tone 3/3: Lead`.
- [ ] A file per tone exists in `~/Library/Application Support/Stackr/Tones/` (3 `.stackrtone` files).
- [ ] **Tones** menu: all three listed and ticked; untick one and re-tick it: the list order/label follows.
- [ ] Map pedal buttons to **Next tone**, **Previous tone**, **First tone** (Pedal setup). Step through with the pedal: each press changes the sound to the saved tone; label updates immediately. At the last tone Next does nothing (no wrap); First returns to Clean.
- [ ] Audible gap: switch while playing a sustained chord/palm mutes; note how long the sound drops out (rough ms; the strip label tooltip shows the measured silent time, also in the log). Record: _____ ms. It must be click-free (no pop at the start/end of the dip). Mash Next 4 times quickly: it lands on the final tone without piling up or hanging.
- [ ] Switch while recording a loop: the loop keeps its length and keeps playing; the recording contains a short dip where the switch happened, nothing else is broken. Same while overdubbing, and while other tracks play back (their playback is unaffected).
- [ ] Menu -> **Switch on the loop boundary** ON, with a master loop playing: press Next mid-loop, the tone changes at the loop boundary (not before). Press Next twice before the boundary: only the last one is applied. With no loop running it switches immediately. Turn it OFF again (default).
- [ ] **Update** a tone with the live sound (tweak GR7, Tones -> Update "Crunch"), switch away and back: the tweak is recalled. **Delete** a tone: file gone, list shrinks, current tone moves sensibly.
- [ ] Quit and relaunch: tone list, position label and quantize setting are restored; sound is the last live sound; pedal Next/Prev still work (first switch after launch may be slower if the chain was still restoring).
- [ ] Corrupt file: put garbage into a copy (`echo junk > ~/Library/Application\ Support/Stackr/Tones/bad.stackrtone`), relaunch: the app starts, shows "1 tone file(s) skipped (unreadable): bad.stackrtone", other tones work. Remove it afterwards.
- [ ] Remove the plugin (x) then press Next: the tone's plugin reloads (slower, seconds) and the sound returns; no crash.
- [ ] Tails: with a long delay/reverb tone active, switch to a dry tone and back: no echo/reverb from the previous tone bleeds in right after the switch (relies on the plugin's reset()). Note result: _____
- [ ] Open the Guitar Rig editor window, then switch to a tone needing a reload (e.g. after removing the plugin): no crash, window closes.
- [ ] Uninstall/rename a plugin a tone needs (or edit a tone file to point at a missing one), switch to it: error shown, previous sound keeps playing, pedal still works afterwards.
- [ ] Watch CPU (Activity Monitor) while switching repeatedly: no growth, no memory growth after 20 switches.

## Tempo, metronome, count-in

Needs the interface, guitar and headphones; the pedal for the tap/record steps. Unit/engine tests cover the sample math; this checks how it feels.

- [ ] Launch: a new **tempo strip** sits under the tone strip (FREE, BPM `--`, TAP, 4/4, CLICK, level). Readable at stage distance? Note: _____
- [ ] **Free mode, as before**: record a loop, stop. The strip shows a BPM and `N BARS`; the number is plausible for what you played. `/2` and `x2` change the BPM (and nothing else). Turn CLICK on: it ticks in time with your loop's start (beat 1 accent on the loop start). Does it feel locked over 5+ minutes of looping (no drift)? _____
- [ ] CLICK on/off (button and key `M`), level slider (silent at 0, comfortable mid-way). Click is on both headphone sides (main outputs 1-2 only).
- [ ] **Click never recorded**: CLICK on, level up, record a loop with the guitar muted/unplugged or just palm-muted: playback has NO click in it. (Headphones, not speakers beside the guitar.) Also record a 2nd track with the click on.
- [ ] **Set tempo**: choose SET TEMPO, set 100 BPM with `-`/`+`, by typing (double-click the number) and with TAP (tap 5 times at ~100: BPM settles within a few BPM; wait 3 s and tap again: it starts over). Pedal: map a button to **Tap tempo** in Pedal Setup and tap with the foot. Key `T` too.
- [ ] CLICK on in Set tempo before recording: free-running click at the set BPM, beat 1 accented, 3/4 and 5/4 via the signature chip.
- [ ] **Count-in 1 bar**: press record: one bar of clicks, the recording starts exactly on the next downbeat (play a note ON the downbeat: it must land at the very start of the loop, not late/early). Record/judge latency feel: _____ ms off? Count-in 2 bars and OFF work too.
- [ ] Press record again during the count-in: it cancels (clicks stop, track empty). Press STOP / CLEAR during it: same.
- [ ] Stop the first loop in Set tempo: loop length is a whole number of bars; stop slightly LATE (< quarter bar) snaps back, stop early rounds up (silence at the end). Click and loop stay locked afterwards (let it run 2 min).
- [ ] Second track: still starts on the loop boundary (RC sync) and stays on the click.
- [ ] While any loop exists: mode / BPM / tap / signature / count-in chips are dimmed and tap shows a notice; **Clear all** unlocks them.
- [ ] Quit and relaunch: mode, BPM, signature, count-in, click on/off and level come back; no loop BPM is restored.
- [ ] Free mode ignores the count-in setting (starts on the press) and shows no click before the first loop.
- [ ] Bar:beat readout and beat dots follow the click without visible lag; `COUNT-IN` shows during the count-in.

## Songs, set lists, sidebar

Needs the real rig + MIDI pedal for the pedal items. Unit tests (`SongsTests`) cover the models, library files and controller logic; the UI below is unverified on hardware.

- [ ] Launch: the left sidebar shows Play, Songs & Set Lists, Tones, Pedal Setup, Audio, and a greyed "Drums (soon)". Play looks like before but without the device/buffer selectors and the PEDAL button. The `<<` button collapses the sidebar to initials; relaunch remembers it.
- [ ] Audio page: input/output device, buffer size and MEASURE work as before; unplug the interface: Play shows "Connect an audio interface to get started (Audio page)".
- [ ] Pedal Setup page: same panel as before (learn, actions, button count) inside the window. Leave the page while learning: learn mode ends and the pedal works again. The old PEDAL window is gone.
- [ ] Tones page: lists the tone library; rename, delete (confirm), add/remove from the active list, "Switch to" changes the sound. Play's Tones menu still works and the Tones page follows it.
- [ ] Songs page: create 3 songs, rename, reorder (Up/Down), delete one (confirm). Select a song: the status line on Play shows `Song: <name> · Tone n/m: <tone>`.
- [ ] Song tones: add 3 saved tones to a song (Add tone), reorder, remove. Select the song: its first tone is applied (sound changes) and the pedal Next/Prev tone steps through the song's list only.
- [ ] Capture: set sections (2 sections) and customise the pedal layout, press "Capture sections + pedal" on song A. Select song B (no capture): sections and pedal return to defaults. Select A again: sections and pedal layout come back. On the Pedal Setup page the header says "Editing the layout of song A"; edits there stay with A, not the default. "Remove song override" falls back to the default layout.
- [ ] Set lists: create a set list, add 3 songs, reorder, remove, "Make active". Status line shows `Set 1/3` etc.
- [ ] Pedal: map Next song / Prev song (Pedal Setup). With NO loops: one press switches song and the tone list/sections/pedal layout follow, no screen needed. At the first/last song nothing wraps and a notice explains.
- [ ] Pedal with loops: record a loop, press Next song: notice "Next: <song> - press again to confirm (clears loops)", loops keep playing. Press again within 5 s: loops are cleared and the song switches. Wait >5 s and press again: it re-arms instead of switching.
- [ ] UI select with loops: record a loop, select another song on the Songs page: dialog "Clear loops and switch to ...?" (async, the window stays responsive). Cancel keeps everything; confirm clears and switches.
- [ ] Quit and relaunch: the active set list and song are restored (status line, tone list, sections, pedal layout). No tone is loaded/switched at launch; the saved chain state is what you hear. Delete a song's tone from the library: the song shows "(missing tone)" and the pedal skips it.
- [ ] Corrupt a file in ~/Library/Application Support/Stackr/Songs (e.g. truncate it): the app starts, shows "1 song/set list file(s) skipped", other songs work.
- [ ] Keys: on the Songs/Tones pages, pressing R, space or 1-4 does not start recording or stop loops. Back on Play they work again.

## Plugin safety + undo click

Needs the real rig (Guitar Rig 7 installed, guitar, headphones).

- [ ] Launch Stackr, press "Load Guitar Rig 7": status shows "Scanning Guitar Rig 7 (safe mode)..." (a few seconds, UI stays responsive, no beachball), then it loads and sounds normal. No second Dock icon lingers after the scan.
- [ ] While scanning, the looper UI still responds (hover/move the window). Quit and relaunch: the saved tone chain restores as before.
- [ ] In Terminal run `Stackr.app/Contents/MacOS/Stackr --scan-plugin VST3 "/Library/Audio/Plug-Ins/VST3/Guitar Rig 7.vst3" --scan-out /tmp/gr7.xml`: it exits 0 and /tmp/gr7.xml contains a Guitar Rig PLUGIN entry. Same with the AU: `--scan-plugin AudioUnit "<AU identifier or .component path>"` (note whether AU probing works from the child).
- [ ] Bad plugin: copy a corrupt file `Broken.vst3` (e.g. an empty folder named that) into ~/Library/Audio/Plug-Ins/VST3, trigger a scan: the app does NOT crash or hang; it keeps running. (Remove the file afterwards.)
- [ ] Blacklist retry: put "Guitar Rig 7" in the blacklist (add its path to ~/Library/Application Support/Stackr/PluginBlacklist.xml as `<PLUGIN path="..." reason="test"/>` inside `<BLACKLIST>`), relaunch, press Load: strip shows "blocked" + a Retry button. Press Retry: it re-probes and loads, and the entry is gone from the XML.
- [ ] Hang case: attach a debugger or `kill -STOP` the child `Stackr --scan-plugin` process during a scan; after ~120 s the plugin is blacklisted and the app is unaffected.
- [ ] After undo there is no click at the loop point: record a loop (sustained chord or a held note, ending mid-note), immediately (within ~50 ms) press the track button to start an overdub, play something, stop the overdub, then undo. Listen at the loop point on headphones with the volume up: no tick/pop. Redo and undo again: same.
- [ ] Normal case too: record, wait a few seconds, overdub, undo: no click at the loop point.

## Integration fixes

- [ ] Pedal Undo/Redo edge cases: with an empty track, during recording, and on a loop with no overdub, press the pedal Undo and Redo: nothing changes, no playback starts, loop is not wiped.
- [ ] Overdub, then Stop the track, then pedal Undo: the loop reverts but stays stopped. Redo: stays stopped. Resume plays the redone layer.
- [ ] Record a loop with loops playing, change the buffer size in Audio: the loops clear, the notice "Audio device restarted - loops cleared" shows, tempo unlocks, and the next first loop is free-length (no phantom master).
- [ ] Tone switch during recording: start recording, press the next-tone pedal: the strip shows "queued - recording", the sound does not change; stop recording: the tone switches and the loop has no mute dip.
- [ ] Switch tone while overdubbing: switches immediately, the dip is barely audible in the layer.
- [ ] Same with RC sync armed (quantized start): switching while Armed waits too.
- [ ] Rapid tone switching on the pedal feels immediate (no stalls from settings saves); after 2 s idle the chain state is saved (relaunch restores it).
- [ ] Double count-in: set tempo with a count-in, press track 1 (count-in running), then press track 2: notice "Finish the current count-in / recording first", track 1 still starts recording on the downbeat.
- [ ] Switch songs: the global section layout (Pedal/sections settings) is unchanged after relaunching without a song.
- [ ] Clear a loop that was stopped and resumed, then record a new first loop with align-to-recorded: playback starts aligned (no stale offset).

## Drums

Needs the interface + headphones (a guitar for the loop steps). Spec:
`docs/superpowers/specs/2026-10-24-drums-design.md`. Automated tests cover timing; this list is for sound, feel and
latency. Start with the Audio page working and Set tempo selected.

**Browser and sound**
- [ ] Sidebar > Drums opens the page: genres on the left (Rock first, with counts), groove cards, IN THIS SONG panel on
      the right, kit pills (Studio kit / Electro kit) in the header.
- [ ] Click a card: it previews at the groove's own BPM; the KICK / SNR / HAT cells pulse in time with what you hear
      (no stutter while the window is idle or while scrolling). Click again: stops. Switching pages stops the preview.
- [ ] Listen to a few grooves in each genre: hi-hat open/closed chokes cleanly (no ringing open hat after a closed
      hit), nothing clicks or clips, velocities sound human (ghost notes quieter than backbeats). Drum level slider
      works; the Electro kit is plainer but in time.
- [ ] Hit Studio kit <-> Electro kit while a preview plays: the sound changes within a second without a glitch.
- [ ] Right-click a card: Preview / Use in this song / Use only as count-in / Add to favourites. Favourites genre lists it.
- [ ] Search box filters by name/genre.

**Song + tempo**
- [ ] Drag a card onto IN THIS SONG (dashed box turns amber while hovering): groove shows there, the card gets the
      IN SONG tag, the tempo strip switches to SET TEMPO at the groove's BPM and the time signature follows (3/4 grooves
      too). FREE mode is refused while a groove is selected ("Drums drive the tempo").
- [ ] Change BPM with -/+ or tap tempo (`T`) with no loops: the drums follow smoothly.
- [ ] Create two songs with different grooves: switching songs stops the drums and loads the new groove; a song with
      none clears it. Quit and relaunch: the active song's groove is remembered, but nothing plays by itself.

**Start modes** (right panel)
- [ ] After count-in: press record on track 1 (count-in 1 bar): the drums play as the count-in (no click) and the loop
      starts exactly on the drums' downbeat. Play along in time; the loop plays back locked to the drums for 8+ loops.
- [ ] Drums not in the loop: record a loop with the drums loud, then drag the drum level slider to 0 (or stop the
      drums): only the guitar remains in the loop (drums are never recorded).
- [ ] With first loop: the click counts in, the drums come in when the recording starts.
- [ ] On pedal: record works exactly as before; start the drums with the pedal or START DRUMS mid-song: they come in on
      the next bar line of the loops (never mid-bar).
- [ ] Drums already playing, press record on an empty track: it waits for their next downbeat (no extra count-in bar).
- [ ] "Use only as count-in": the drums stop as soon as the loop starts.
- [ ] Stop and resume the loops with the drums running: after Resume the drums sit on the loop's bars again (a brief
      re-sync is fine, no double kicks).

**Fills**
- [ ] FILL NOW (or pedal `Drums fill`) while playing: the NEXT bar is a fill, then the groove returns. Grooves marked
      "+ FILL" have one; others ignore it.
- [ ] Every 4 bars / Every 8 bars: the last bar of each group is a fill.

**Pedal + play screen**
- [ ] Pedal Setup: "Drums start / stop" and "Drums fill (next bar)" are assignable and work from the pedal.
- [ ] Play screen top strip: the drum indicator shows the groove name, DRUMS/STOP and FILL; clicking the name opens the
      Drums page.
- [ ] Tempo lock: with loops recorded, BPM +/-/tap are refused; selecting a 3/4 groove against 4/4 loops is refused.
- [ ] Session: save a session with drums selected, new session, open it: the groove, start mode, fills, kit and level are back.
- [ ] Latency feel: record against the drums with a metronome-like part; if the loop sits a few ms early/late against
      the drums, note the buffer size (compensation is the same estimate the click uses).

## Drums through your own drum plugin

Needs an installed drum instrument (for example NI Abbey Road Drummer / Studio Drummer / Battery, or the free MT Power Drum Kit).

- [ ] Drums page > `Scan`: your drum plugins appear in the picker (effects such as Guitar Rig do not). A plugin that crashes the probe is skipped, not offered.
- [ ] Pick the plugin: status shows "Loading...", the built-in kit keeps playing until it is ready; then `Drum plugin` is lit and the kit pills grey out.
- [ ] `Open plugin`: the plugin's window opens; choose a kit / preset; close it. Quit and relaunch: the same kit comes back. Save the song, load another song and back: its kit is restored.
- [ ] `Test hits`: kick, snare, hats, cross-stick, toms, crash, ride all play the RIGHT pieces. If one is wrong: `Note map` > pick GM / the variants, or edit the number (click the name to hear it). Note which plugin needed what (the doc lists only verified maps).
- [ ] Start drums with a groove: sound is the plugin's. Hits feel on the click/loops (compare with the built-in kit): no flam or drag. If the plugin reports latency, the status line shows it.
- [ ] Record a first loop with drums as the count-in, play guitar: the loop contains only guitar (mute the drums: nothing of them left in the loop). Fills (`FILL NOW`, every 4 bars) and the groove preview cards work with the plugin.
- [ ] Switch back to `Built-in kit` while drums run: the plugin goes quiet, the kit takes over, no hang. Stop the drums: Activity Monitor shows the app's CPU back to idle after a few seconds.
- [ ] Remove/rename the plugin file and relaunch with a song that used it: the app starts, says the plugin is missing and uses the built-in kit.

## Groups

Spec `docs/superpowers/specs/2026-10-24-groups-design.md`. Keyboard twins: `N` next step, `B` previous step.
Setup: record a ~2 s loop on track 1 (master), then tracks 2-4 (RC sync). Open the Groups page for the editor.

- [ ] Default (all tracks in A, Free): looper behaves as before, no group headers.
- [ ] Drag track 3's grip (left dots) down onto the dashed "+ New group" zone: rows slide (~150 ms), headers A and B appear, both EXCLUSIVE. Right-click a row: Move to group, Clear, Undo/Redo, Track settings.
- [ ] Preset "Verse / chorus" (Groups page): tracks 1-2 = Verse, 3-4 = Chorus. Record verse loops, press chorus: header shows NEXT (pulsing); at the verse loop end Chorus goes LIVE (header flash, rows dim/brighten) and the verse tracks play out their own loops (Let it finish). Press a chorus track again before the end: NEXT cancels.
- [ ] Pedal double-tap on a verse/chorus track while NEXT: switches immediately.
- [ ] Right-click a group header: Mode / Switch timing / Outgoing / Rename / "Switch to this group now" work and persist after relaunch.
- [ ] Change timing "Next bar" with a tempo grid: the switch lands on the bar line; with Free tempo it falls back to loop end.
- [ ] Outgoing "Fade out" (fade time Auto = one beat) and incoming "Fade in": no clicks; "Cut" has a quick 30 ms fade only.
- [ ] Unequal lengths: tracks of 1x and 2x in the outgoing group with Let it finish: each stops at its OWN loop end.
- [ ] Preset "Song in steps": 4 tracks = steps A-D, Auto, 4 repeats, Stop at end. Start on A: header shows STEP 1/4 · REPEAT k/4; after 4 loops it moves on by itself on the loop boundary; after D everything stops.
- [ ] Manual advance: pedal Next step / Previous step move through steps (empty groups skipped); a manual press during an auto countdown wins and the repeat counter restarts.
- [ ] End of list: Start over / Stop / Keep last each behave as labelled (Groups page, Sequence).
- [ ] Recording into a non-live group: the playing group keeps playing until the new loop's start boundary, then switches. Cancel the arm before the boundary: nothing is silenced.
- [ ] Switch (pedal Switch to group) to an EMPTY group: notice "is empty", current group keeps playing.
- [ ] Overdub on the live group, queue another group (even "Immediately"): overdub is not cut mid-layer; the change lands at the loop end and the layer is kept.
- [ ] Old files: a pedal layout / settings / song / session saved by an older version with sections loads (sections become groups, switching = Exclusive).
- [ ] Load a song with a groups config: header/modes restore; global config unchanged after leaving the song.

## Click-free transitions

Undo/redo/cancel-overdub, stop, clear, resume and an off-the-bar loop close now fade over ~5 ms instead of stepping
(automated: `VirtualGig.transitions_click_free`). Listen on the real rig, with a sustained chord ringing through the loop:

- [ ] Overdub a note, then Undo / Redo several times while the loop plays: no tick at the swap; the overdub fades out/in smoothly.
- [ ] Stop (Space / pedal double-tap) and Resume a loud loop: no click at either. Stop still feels instant (the loop rings out for ~5 ms).
- [ ] Hold-to-clear a playing track and a track that is overdubbing: no pop; the sound just ends.
- [ ] Close a later loop a bit late and a bit early (off the bar): no tick when it joins.
- [ ] Double-tap on a stopped track in another section after its first tap queued a switch: the NEXT > indicator goes away and nothing switches.

## UI rebuild

Automated: `DeckMotionTests` (animated values, playhead interpolation at 64-1024-sample blocks). Everything else is visual; run the app
(`open build/MiggyLoops_artefacts/Debug/Stackr.app`; `STACKR_DEMO=1` fills the engine with synthetic loops, `STACKR_PERF=1` prints frame cost).

Look and feel
- [ ] Window opens 1280x800, resizes (min ~1000x660): lanes stretch, header/footer stay fixed. Fonts are Barlow / Barlow Condensed / JetBrains Mono everywhere (check Songs, Tones, Pedal, Audio pages too).
- [ ] Sidebar: logo tile, 6 icons + Audio at the bottom, active = amber icon on `#241D16`, hover lightens, tooltips appear after ~0.5 s.
- [ ] Empty app: lanes "Track 1-4", EMPTY, one group block ("Group A", FREE, PLAYS THROUGH), header "No song", tempo "Free", bar.beat dashes, footer "No tone".
- [ ] Record a loop: circle fills with state colour (150 ms crossfade), waveform grows bar by bar, playhead sits at the right edge; close it: played bars amber, cream playhead moves smoothly.
- [ ] Armed track pulses ("WAITING FOR BAR 1"). A group switch shows NEXT (pulsing border) then LIVE; the leaving group dims.

Animation smoothness (use the smallest buffer, 64 samples, and then 512)
- [ ] Playhead moves without stutter or jumps at 64 and 512; beat dots and BAR.BEAT stay in step with the click.
- [ ] `STACKR_PERF=1`: tick avg well under 0.5 ms, no growth in "late frames" while 4 lanes play; Activity Monitor CPU of the UI thread stays low (no whole-window repaint).

Interactions
- [ ] Right-click a lane: menu (record/overdub..., stop, undo/redo, clear, mute, solo, volume, move to group, track settings, rename). Rename persists after relaunch.
- [ ] Right-click / click the mode chip of a group header: group menu. Click the letter: queue / cancel a switch.
- [ ] Drag a lane by its body: lifted copy with shadow follows, target block outlines amber, dashed "+ NEW GROUP" zone appears when possible; drop moves the track; dropping on its own block does nothing.
- [ ] Every shortcut still works with the new UI (Space, 1-4, arrows, Cmd+Z/Shift+Z, Delete, Cmd+Shift+Delete, R, N/B, T, M, Cmd+N/O/S) -- also right after clicking a button or lane.
- [ ] Header TEMPO opens the tempo drawer; footer tone name opens the Guitar Rig strip; CLICK toggles the metronome; tone prev/next switch tones.
- [ ] Groups page: matches the design (tracks->letters, group cards, behaviour boxes, sequence); every control edits the live config. Drums page pills/header consistent.

## Groove library: rock / indie / blues / jazz

Needs the interface + headphones; a guitar for the loop steps. Spec:
`docs/superpowers/specs/2026-10-25-groove-library-design.md`. Timing is covered by automated tests; this list is for how it
sounds and feels. These patterns are new and unheard: please note anything that sounds wrong (id + tempo) so the tables in
`tools/drums/author_patterns.py` can be tuned.

- [ ] Drums page: genres Favourites / Rock / Indie rock / Blues / Jazz / More with counts (11 / 10 / 10 / 11 / 12). Feel chips (All /
      Straight / Shuffle / Swing / Half-time) filter the cards; cards show `BPM . signature . feel` and "(GMD)" on dataset-derived ones.
- [ ] Rock: preview driving 16ths, half-time, four-on-the-floor, tom groove, 6/8 ballad and the live 8ths: each sounds like what its name
      says, nothing sloppy-random (humanisation should feel like a person, not a bug). The 6/8 ballad counts in 2 beats per bar.
- [ ] Indie: motorik (steady, hat 8ths with an open hat at the end of the bar), floor-tom drive, dance-punk (open hats on the off-beats),
      indie shuffle, half-time, sparse ride, the live indie takes.
- [ ] Blues: slow 12/8 (and the ghost-note and ballad versions) feels like a slow blues at 40-60 BPM; Texas / Chicago / boogie shuffles swing
      (long-short), the live blues shuffles too. Check the tempo field shows the dotted-quarter BPM and the signature chip says 12/8.
- [ ] Jazz: medium and up-tempo swing (ride with the skip note, pedal hat on 2 and 4, feathered kick), brushes-style ballad (soft), waltz
      in 3/4, bossa nova, latin jazz (side-stick clave), the live swing takes.
- [ ] Variation: let a 2-bar groove run 6+ bars: every other pass sounds slightly different (variation) - not a glitch.
- [ ] Fills: FILL NOW on several grooves repeatedly: the fills rotate (not always the same one) and fit the feel (triplet fills on shuffles
      and 12/8, no straight-16th fill over a shuffle).
- [ ] 12/8 end to end: pick "Slow blues 12/8": the tempo strip switches to SET TEMPO, signature 12/8, BPM 54. Record a first loop with the
      drums counting in (one 12/8 bar = 4 beats): the loop starts exactly on the drums' downbeat and closes on a whole 12/8 bar; the loop
      stays in time with the drums for 8+ loops; fills every 4 bars land on the loop's bar line. Cycle the signature chip: 2/4 ... 7/4, 6/8,
      9/8, 12/8.
- [ ] Tempo range: change BPM within the groove's range with -/+ before recording: the groove still feels right; far outside (e.g. a
      swing groove at 60 BPM) sounds wrong - note how far is too far.
- [ ] Old songs/sessions load: a song that used one of the previous grooves (e.g. funk-01) still has it; one that used a removed groove shows
      "Groove unavailable" and no drums, nothing crashes.

## Long loops over a short master (16+ bars)

- [ ] Two tracks in the default Free group (not exclusive). Track 1: a one-bar shuffle loop (slap the guitar). Track 2: loop a much longer
      part, about 16 bars, with a one-bar pause at the end (only the drums/backing audible). Stop it near the end of that pause.
      Expect: track 2 keeps all 17 bars (lane shows "17x"), the silent bar is still there, and when you close it, it starts again from
      its beginning immediately (no jump to the middle, no missing pause). Repeat stopping a little early and a little late.

## Better drum kits + drum mix

Needs the interface + headphones. Spec: `docs/superpowers/specs/2026-11-09-drum-sound-design.md`.
Automated: `DrumSoundTests` (round-robin, layer cross-fade, humanise bounds, hat/crash release, kit loudness, bus stability,
kit hand-off under load, zero allocations in the audio path), `DrumTests`, `DrumEngineTests`, virtual-gig `drums_*`.
This list is for how it sounds.

- [ ] Drums page: KIT pills Studio / Rock / Vintage / Jazz / Electro. Switching kit while a groove plays: a short gap while the new kit
      loads (a second or two), then the new kit; no click, no hang, the app stays responsive. Kits sound equally loud.
- [ ] Rock and Vintage kits are the multi-mic ones: kick/snare have body and a real room, hats are not machine-gunned (repeated hits
      differ slightly), soft hits sound soft (not just quieter). Compare with the old Studio kit.
- [ ] Jazz kit: soft, brush-like "whisker" hits (the kit author's jazz variant); say if it sounds like brushes or not.
- [ ] DRUM MIX knobs ROOM / PUNCH / TONE: ROOM adds ambience (tail after the hits), PUNCH glues/thickens the kit, TONE goes dark to bright.
      Moving them while playing is smooth (no zipper noise). Each kit starts at its own preset; the knobs are remembered per song.
- [ ] HUMANISE: 0 = identical every bar (robotic), 0.3 default = subtle, 1 = visibly loose but never sloppy. Timing stays on the beat feel.
- [ ] Open hat closed by a hat chick / closed hat: the open hat closes naturally (not cut); a new crash grabs the previous crash.
- [ ] Level: hot grooves (rock with crashes + open hats) never harshly clip; the LEVEL slider still behaves.
- [ ] Drums are never in the loops: record a loop with drums playing, mute the drums: the loop contains guitar only.
- [ ] CPU: Activity Monitor with drums + room + punch at max, 128-sample buffer: no extra crackle versus the drums with Studio defaults.

## Exclusive groups: instant record switch

- [ ] Groups page: put track 1 and track 2 in separate groups (or drag track 2 to "+ New group" on the Play screen: both become Exclusive).
      Loop and play on track 1. Mid-loop press record on track 2. Expect: track 1 stops at once (a tiny fade, no click, no waiting
      for the loop end), track 2 records from the press, the new group goes LIVE. Stop track 2 near a whole number of loops:
      its length snaps to whole loops of track 1's length, and it plays in time.
- [ ] Same with a track in a Free group playing, and with drums running: they keep playing without any jump or restart; the new
      loop starts at your press (not on the bar) and stays in phase with them.
- [ ] Press PLAY (not record) on a loop in the other exclusive group: it is still queued (NEXT) and switches at the group's timing.
- [ ] Groups page > selected exclusive group > "Record on an empty track switches": "Like a normal press" restores the old behaviour
      (the record start waits for the next loop boundary).

## Exclusive: record hands over from a recording track

- [ ] Put track 1 and track 2 in separate groups, both Exclusive (drag track 2 to "+ New group": both become Exclusive).
      Press record on track 1 (empty project) and loop. While track 1 is STILL RECORDING, press record on track 2. Expect, from that
      ONE press: track 1 closes right there (its length = exactly press-to-press, it becomes the master) and stops sounding
      with a tiny fade (no click); track 2 records from the same press. Stop track 2 near a whole number of loops: it plays in
      time with track 1 (press track 1 later: it comes back from the top of the same grid).
- [ ] Same, but track 1 is a finished loop that you are overdubbing: the layer is kept (undo/redo still work) and track 1 stops.
- [ ] Same, but track 1 is a LATER loop still recording against an existing master: it closes at the press at the NEAREST whole
      number of master loops (2.3 -> 2, 2.7 -> 3), then stops.
- [ ] Set track 1's group to Free and track 2's to Exclusive: track 1 keeps playing (Free never stops). A one-line hint appears on
      the Play screen ("Track 1's group is Free, so it keeps playing - make it Exclusive too?") with a "Make Exclusive" button.
- [ ] Press record on track 2 while track 1 plays in the Exclusive group and track 2's "Record on an empty track switches" is
      "Like a normal press": still "Finish recording before switching groups" when track 1 is recording.

## Tone guides tab

Automated: `ToneGuidesTests` (JSON parse robustness, search, shipped `guides.json` sanity: all asked-for artists present,
every guide has gear/chain/tips/sources and ends in a cabinet). This list is for the page itself. Draft content to read first:
`Assets/ToneGuides/guides.json` (settings are starting points, not gospel).

- [ ] Sidebar: a new book icon "Tone guides" under Tones. Click: page with TONE GUIDES header, artist list on the left (Clapton, Pink Floyd,
      Dire Straits, Hendrix, Mac DeMarco, Strokes, Bee Gees, then YOU MIGHT ALSO LIKE: Mayer, Arctic Monkeys, B.B. King, Wes Montgomery).
- [ ] Click an artist: only their sounds show. Search "wah" / "Plex" / "1979" / "Last Nite": cards filter, the list counts update. Pills
      Clean / Crunch / Fuzz / Lead filter as well; "All" resets. Empty result shows a message, no crash.
- [ ] Each card: gear text, a row of blocks (pedals rust strip, amps amber, cabinet grey) with their settings in order and arrows, playing tips,
      "guitar you own" and small source links. Resize the window: blocks wrap, nothing overlaps; the list and the cards scroll.
- [ ] Do the Guitar Rig component names exist (open Guitar Rig and search the component browser for e.g. "Hot Plex", "Big Fuzz", "Twang Reverb", "Tape Echo")?
- [ ] "Open Guitar Rig" with GR7 loaded (Play screen): its window opens/raises. Without GR7: a notice says to load it first.
- [ ] "Save as tone...": Save tone dialog opens with the name pre-filled ("Pink Floyd (Gilmour) - Comfortably Numb solo"); save adds it to
      the Tones page. Without GR7 loaded: the same notice, nothing else happens.
- [ ] Other pages (Play, Tones, Drums, Groups, Audio) look and behave as before; the sidebar still fits at your usual window height.

## Audio engine safety

Automated: `LoopEngineTests`, `GroupsEngineTests` (oversize block, monitor level, NaN from plugin, clock resync). Hardware / feel:

- [ ] While a loop plays (one track muted), raise the interface buffer size from Audio MIDI Setup or another app. No crash, no burst of noise;
      Stackr may announce a device restart.
- [ ] Arm a track to record on the next loop boundary, then press Stop (pedal/space/menu) right as it starts: the track must either cancel or
      keep recording. Never an empty "Stopped" track you cannot play.
- [ ] Open a track's right-click menu on an Armed track, wait for it to start recording, then choose Stop: the recording is NOT stopped.
- [ ] Mute every track: the guitar you hear does not change level (with the input-trim knob away from 1.0).
- [ ] Load a plugin that can glitch (or a very high-gain chain), record and overdub: no sudden silence or hanging DC after a glitch.

## Never lose the user's work

Automated: `LoopEngineTests`, `ProtectLoopsTests`, `SessionTests`, `VirtualGig`. Hardware / feel:

- [ ] Record 2-3 loops, then change the buffer size on the Audio page: the loops are still there, Stopped, with the notice "loops kept
      (stopped)". Resume them and they play from the top, in sync, no noise.
- [ ] Same with another app (or Audio MIDI Setup) changing the buffer size while Stackr runs.
- [ ] With loops recorded, pick another input/output device on the Audio page: a "Change audio device?" prompt appears. "Keep loops" leaves the
      old device selected. "Change anyway" at another sample rate clears the loops with a notice; at the same rate they stay.
- [ ] Press Delete on a playing track, then Cmd+Z (or the Undo pedal): the track comes back (Stopped). After recording something new, the
      undo no longer restores it. Also try it on the master track when it is the only loop (tempo/master come back too).
- [ ] Song A with captured groups, song B without: selecting B shows your own layout (not the factory one). Relaunch with B active: same.
- [ ] Select songs with a tempo, restart the app: the app-default tempo is the one you set by hand, not the last song's.
- [ ] Open a drum plug-in editor, leave Stackr idle: the song file is not rewritten (no "saved" flicker, Songs page does not refresh).
- [ ] Record 2 tracks (T1 master, T2 same length), clear T1, save, reopen: no "master loop was unavailable" notice, same bars.
- [ ] Open a session saved without drums/groups after one with a groove: the groove and group layout reset.
- [ ] First run, no song: pick a groove, quit and relaunch: the groove is still selected.
- [ ] Load a saved session, start an overdub immediately: no UI hitch.

## Works on anyone's setup

Automated: `NewcomerTests` (channel mapping + engine records the chosen channel, mic decision, unbound first-run pedal layout, release drum path). Hardware:

- [ ] Multi-input interface (Scarlett/Volt etc.): plug the guitar into **input 2**. Audio page > "Guitar input channel" > Input 2: the input meter moves
      and a recorded loop contains the guitar. Quit and relaunch: Input 2 is still selected and still works. Pick Input 1 again: back to channel 1.
- [ ] Audio page > "Output channels": pick another pair (interfaces with 4+ outputs): sound moves to those outputs. Loops are kept (same rate).
- [ ] Existing settings file (from before this change): launches on input 1, outputs 1/2, as before.
- [ ] Pick a device that cannot open (e.g. a busy/aggregate device): a notice with the error appears instead of silence with no explanation.
- [ ] Microphone permission: System Settings > Privacy & Security > Microphone > turn Stackr OFF (macOS may quit the app), relaunch. The Play screen
      says "Microphone access is off for Stackr" and the Audio page shows the message with **Open System Settings**, which opens that exact pane.
      Turn it back on, restart: banner and row are gone, the meter moves.
- [ ] Built-in mic/speakers (no interface): the meter, latency readout and MEASURE button are shown; no "Connect an audio interface" banner while audio runs.
- [ ] Fresh-user pedal page (rename `~/Library/Application Support/MiggyLoops/MiggyLoops.settings` away to simulate): Pedal Setup shows 4 buttons
      "not learned" and the status line explains how to Learn. A pedal sending CC 32-35 does nothing until learned. "Use CC 32-35 preset" binds them.
- [ ] A settings file that already has a saved pedal layout: unchanged after the update.
- [ ] Release build only (when you make one): `strings Stackr.app/Contents/MacOS/Stackr | grep Assets/Drums` finds no source path; drum kits still load; the
      `STACKR_DEMO=1` / `STACKR_PERF=1` env vars do nothing.
- [ ] Startup device error: save a device state for an interface, unplug it / make it fail to open, launch: the "Audio device problem" notice is visible at startup.
- [ ] Stale pick: select Input 2 on a 2-in interface, then launch with a 1-input device: the meter works on input 1 and the picker shows Input 1.
- [ ] Existing install with no saved pedal layout (settings file present): CC 32-35 pedal still works on first launch and the layout is then saved.

## Open the tone chain beyond Guitar Rig

Automated: `InputPluginChainTests` (mono-output plugin reaches both channels at unity, only main buses enabled, picker lists effects only + persists by id, legacy
GR7 settings migrate, crash-guard marker, missing plugin keeps the saved chain, bypass crossfade has no step), `PluginScanTests` (timeout vs crash vs Intel-only),
`ToneTests` (watchdog gives up after N retries, tone for a missing plugin is named), `DrumPluginTests` (AU and VST3 of one name selected by id).

Hardware / real plugins. For each: tone strip > "Choose plugin..." > pick it (first time it scans; a plugin with a licence dialog may take up to 40 s, then is
reported as timed out, not crashed). Play the guitar: it is processed and loops record the processed sound. Open the editor, change something, quit, relaunch:
the plugin and sound come back. Toggle Bypass while playing: no click, a delay/reverb tail fades instead of chopping. Save a tone, change the sound, switch
back to the tone.

- [ ] **Blue Cat's Free Amp** (AU + VST3; light, no login) https://bluecataudio.com/Products/Product_FreeAmp/ - the baseline. Pick the AU, then the VST3
      version of the same plugin: both appear as separate entries.
- [ ] **Neural Amp Modeler** (AU + VST3; mono layout; load a .nam model from https://www.tone3000.com) https://github.com/sdatkinson/NeuralAmpModelerPlugin/releases
      - level of the loops is the same as the amp's own output (no 6 dB drop), sound is centred in the monitor; after relaunch the model is still loaded.
- [ ] **AmpliTube 5 CS** (free IK account + Authorization Manager) https://www.ikmultimedia.com/products/amplitube5cs/ - a licence dialog during the scan
      must not hang the app for minutes; if the scan reports it timed out, authorise it once and press Retry.
- [ ] **Guitar Rig 7 Player** (regression; NI Native Access) https://www.native-instruments.com/en/products/komplete/guitar/guitar-rig-7-player/ - appears as the
      "Guitar Rig 7 (quick pick)" entry; an existing install with GR7 saved from before this change restores exactly as before (same sound, same bypass state).
- [ ] **Sitala** (drum plugin; Drums page) https://decomposer.de/sitala/ - listed on the Drums page, selected by identifier (AU and VST3 both installed: the one
      you picked stays selected after restart).
- [ ] **MT Power Drum Kit 2** (drum plugin) https://www.manda-audio.com/mtpowerdrumkit2 - same check; sound plays and loops record.
- [ ] Crash guard: with a plugin loaded, force-quit Stackr while it is loading (or use a plugin that crashes on load), relaunch: the chain starts bypassed with a
      message naming the plugin; Retry loads it again; x removes the saved chain.
- [ ] Missing plugin: move a plugin's bundle out of Plug-Ins, relaunch: the button reads "missing: <name>", the saved chain is kept (toggle bypass, relaunch with the
      plugin back: sound restored). x forgets it.
- [ ] Tone made with another plugin: switch to a tone whose plugin is not installed: message names the plugin; the current sound keeps playing.
- [ ] Pedal tone switch with a plugin that hangs (rare): after a couple of retries ONE message "did not apply", not an endless stream of toasts.
- [ ] Intel-only plugin on Apple Silicon: scan summary counts it as skipped; it is not offered and is not reported as a crash.

## Timing accuracy

Automated: `LoopEngineTests` (overdub written at playhead minus latency incl. seam wrap + ramps + undo ghost, gain ramps for mute/volume, output ceiling,
compensation incl. plugin latency), `GroupsEngineTests` (end-to-end overdub alignment with simulated round trip R and plugin latency P, synced start with
chain on/off, mute/volume have no step, four hot tracks stay below 0 dBFS, chain latency republished, drum bus clipped once), `VirtualGigTests` (output model
now includes the ceiling).

Hardware (interface with real round-trip latency; the latency readout should show a sensible value, optionally run MEASURE with a loopback cable):

- [ ] Overdub a rhythmic part (e.g. 8th-note chugs against the click/drums) on top of a first loop played to the click. Play it as tight as you can; after
      the overdub, the layers sit on the same grid (no flam / "slapback" that grows with each layer). Repeat 3 layers: they stay aligned with each other.
- [ ] Same with an amp-sim / lookahead-limiter / oversampled plugin loaded and ON (tone strip shows its latency in the readout): new loops and overdubs still land
      on the beat. Bypass the plugin, record another layer: it also lines up (compensation follows the bypass).
- [ ] Change a latency-reporting plugin setting (oversampling / quality) then overdub: still aligned (the readout updates).
- [ ] Toggle the tone-chain bypass while playing sustained notes: no click and no phasey/comb "whoosh" during the 10 ms crossfade.
- [ ] Mute and unmute a playing loop (button and pedal): no click or pop. Drag a track volume fader while it plays: smooth, no zipper noise.
- [ ] Overdub several dense layers + drums + click until the sum would be hot: no harsh digital clipping at the output; a quiet mix sounds exactly as before.
- [ ] Solo a track then release: no clicks on the other tracks.

## Cleanup

No behaviour change intended; these cover the code that moved (R key handling, ToneStrip menu, removed length-multiplier click).

- [ ] On the Play page press R: the active track records / plays / overdubs once. Holding R does not retrigger (no repeat); releasing and pressing again does.
- [ ] Open Songs / Tones / Drums, press R: nothing happens (and no system beep loop). Back on Play, R works again.
- [ ] Click a lane (not the number circle): selects it; the circle / lane press still records. A 1x/2x/4x label is no longer clickable on empty lanes; a recorded loop still shows its length ("2x") on the lane.
- [ ] Tones menu (the "Tones" button): ticking / unticking a tone in the active list and "Delete ... from library" behave like the Tones page (the label follows the sound; the Tones page list updates). "Update ... with the live sound" still saves.
- [ ] Rename a track, change groups / tempo / pedal layout, quit and relaunch: names, groups, tempo and pedal layout are restored (settings helper).
- [ ] Input meter on a device whose buffer was raised by another app mid-session: it still shows peaks (no flicker to zero between chunks).
