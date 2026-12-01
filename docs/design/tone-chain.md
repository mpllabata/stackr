# Tone Chain: Plugin-Hosted Input FX — Architecture

> **Status:** Approved design, v2-scope work pulled forward ahead of Phases 4-7.
> **Supersedes:** `.planning/SOUND-SELECTOR-ARCHITECTURE.md` (a different branch's built-in-NAM-engine
> proposal — rejected; see "Why not a built-in engine" below).
> **Canonical wiring reference:** `CODEMAP.md`. Update it in the same change that lands this.

## 1. Decision: host real plugins, don't build a tone engine

A prior research pass (`SOUND-SELECTOR-ARCHITECTURE.md`, a different branch) proposed building a
native NAM-based amp/cab/effects engine as the default tone source, with AU/VST hosting demoted to
a later "Pro" bolt-on. That inverts an existing project decision on record in `PROJECT.md`:

> Out of Scope: "Built-in effects — relying on third-party VST/AU plugins"
> Key Decision: "AU/VST plugin hosting (not built-in effects) — Leverage existing plugin ecosystem"

It was also solving the wrong problem for this specific user: the target user already owns
commercial tone plugins (IK Multimedia TONEX, Native Instruments Guitar Rig 7 — both confirmed
installed at `/Library/Audio/Plug-Ins/{Components,VST3}/`). Building an in-house amp/cab/reverb/
delay stack would mean re-deriving, at lower quality, DSP the user already has better versions of.

**Decision: build generic AU/VST3 plugin hosting**, one small ordered chain, not a per-track
effects rack, not a custom DSP engine.

## 2. Validated by hands-on spike (2026-09-10 through 2026-09-16)

Before committing to this, the following was tested against a throwaway build of JUCE's own
`extras/AudioPluginHost` example (never shipped, not part of the app):

- **In-process hosting works at real buffer sizes.** TONEX + Guitar Rig 7 MFX loaded
  simultaneously, wired in series (Audio In → TONEX → Guitar Rig 7 MFX → Audio Out), at the
  project's target 64-sample buffer. Ran over a minute with no crash, no xrun, CPU 3-18% of one
  core (unoptimized Debug build of the *host*, not release Miggy Loops).
  Scanning must be resilient to a crashing plugin (see §5); once known-good, run in-process for
  latency.
- **No preset/program list available via the standard host API for either plugin.**
  Guitar Rig 7 MFX's "Show all programs" returned no entries. Both plugins manage tone selection
  entirely through their own custom in-app browser, not JUCE's `getNumPrograms`/`getProgramName`
  mechanism. **Consequence:** Miggy Loops cannot enumerate "what presets does Guitar Rig 7 have"
  natively, and a raw MIDI Program Change message cannot select a plugin's internal patch. The
  preset system (§4) is therefore built on full-state save/restore, not program indices — this
  also means it is completely plugin-agnostic and doesn't depend on program-list support at all.
- **A hosted plugin's own preset name is visible in its own editor UI.** Opening Guitar Rig 7's
  editor shows the current patch name at the top (e.g. "Funky Auto-Wah") with its own prev/next
  browsing. This is the only reliable way to know "what's loaded" for a plugin that doesn't expose
  programs to the host — see §4's two-tier naming.
- **The connected MIDI footswitch ("SINCO") sends momentary Control Change pairs**, not Program
  Change: e.g. CC 32/33/34/35 on channel 1, value 127 on press / 0 on release (confirmed via direct
  CoreMIDI capture, bypassing any host). This is the message shape any future MIDI-learn mapping
  (Phase 5, and this feature's hands-free recall) must handle — a momentary on/off pair per
  footswitch, not a single trigger value.

## 3. Signal placement: one Input FX chain, not per-track

Placed at the head of `AudioEngine::audioDeviceIOCallbackWithContext`, before any `LoopEngine`,
exactly like a hardware looper's "amp and print" pattern (Boss RC-505, Line 6 Helix, Quad Cortex
Looper X): guitar in → chain → wet signal feeds all 4 `LoopEngine`s and monitoring.

- **O(1) CPU**: exactly one instance of each hosted plugin, not one per track.
- **No intermodulation**: each track's tone is baked in at record time; overdubbing a different
  tone over an old track never mixes the two chains' non-linear stages together.
- **Changing the chain live never touches existing loops** — they already have their tone printed
  into their buffer.

```
[Guitar In] → [InputPluginChain: ordered AudioProcessorGraph of hosted AU/VST3] → [wet signal]
                                                                                       │
                                                    ┌──────────────────────────────────┼───────────────┐
                                                    ▼                                  ▼               ▼
                                          LoopEngine[0..3].processBlock      AudioState peak meter   monitor out
```

### Mono vs. stereo loop buffers

Current loop buffers are mono (`CODEMAP.md` §7 divergence). TONEX/Guitar Rig 7 output stereo.
**Decision: sum L+R to mono before the loop engines, for the first build.** Keeps the existing
~690MB@48k RAM footprint; upgrading to stereo loops (~1.4GB@48k) is a real jump that should be
decided *after* hearing the difference with an actual guitar through the actual chain, not on
paper. Revisit once Plan 1 (below) is verified with real hardware.

## 4. Presets: whole-chain state, not per-plugin programs

Two-tier naming, because §2 ruled out a native per-plugin preset list:

1. **The Miggy Loops preset name** — human-authored, at "Save as Preset…" time. Describes the
   chain's musical role ("Rock Rhythm"), not what's technically inside it.
2. **Each plugin's own patch name** — lives inside that plugin, visible only by opening its editor
   (§2). Miggy Loops does not try to mirror or describe it.

A **preset** is: an ordered list of `{pluginDescription, stateBlock}` pairs, where `stateBlock` is
exactly what `AudioProcessor::getStateInformation` / `setStateInformation` produce — the same
mechanism any DAW's own preset system is built on. Saving/loading a Miggy Loops preset never asks
a plugin "what are your programs"; it just serializes/restores its entire state, so it works
identically regardless of whether that plugin exposes a program list.

### Preset groups (per-song sets)

Not all songs want the same tones available. A **Preset Group** is a named, ordered subset of
presets (e.g. "Setlist: Show A" → [Rock Rhythm, Clean Chime, Lead Boost, Bass Sim]). One group is
"active" at a time; footswitch-driven stepping (§6) cycles within the active group's list, not the
entire global preset library — this is what makes a 4-button pedal usable regardless of how many
presets exist overall. Groups and presets are both simple JSON documents; a group just references
preset IDs, it doesn't duplicate their content.

## 5. Concurrency & failure handling (CODEMAP §5 compliance)

This is the one place this feature knowingly steps outside the project's normal RT guarantee:
hosting third-party plugin code on the audio thread means code Miggy Loops doesn't control now
runs inside `processBlock`. That's an accepted, deliberate exception — not something "fixed later."

- **Scanning**: out-of-process (JUCE's `-scan` child-process mode), so a plugin that crashes on
  *scan* doesn't take the whole app down before it's even been used. Runtime hosting stays
  in-process — out-of-process runtime adds IPC latency that fights the <5ms round-trip goal, and
  the spike (§2) showed in-process is stable for these two plugins.
- **Chain topology changes** (add/remove/reorder plugin, load a preset) happen only on the message
  thread, via `juce::AudioProcessorGraph`'s own topology-swap mechanism — the audio thread only
  ever reads the currently-active render sequence, never mutates the graph. This mirrors the
  existing `SpinLock`/`tryLock` discipline in `LoopEngine` (CODEMAP §5.3): the message thread does
  the heavy lifting, the audio thread never blocks on it.
- **Pop-free switching**: a raw graph swap clicks (outgoing plugin's tail cut, incoming plugin
  starts cold — confirmed by inspection, not yet audibly verified). Fix: **mute the chain's output
  for ~10-15ms, perform the swap, unmute** — cheap, generic, works for any hosted plugin. This is
  simpler than a dual-slot equal-power crossfade (which the rejected NAM proposal used) because we
  are not trying to blend two arbitrary third-party plugins running simultaneously; muting a single
  discontinuity is enough to make a preset switch inaudible as a click.
- **Switching mid-recording is allowed and intentional**: whatever the chain outputs at any moment
  is what's being printed to the currently-recording track. A switch takes effect only for audio
  from that point forward in the same take — permanently baked in. This can be a deliberate live
  effect (tone shift mid-phrase) or an accidental foot-fault; the switch action itself must be a
  clear, deliberate UI/MIDI trigger, not something easy to hit by accident.
- **Missing plugin on load**: a saved preset/session referencing an uninstalled plugin must skip
  that slot (log + continue), never crash on load.

## 6. MIDI control (hands-free recall)

Not built in this pass (Phase 5, MIDI Control, is separate/not started) but the mapping shape is
now known from real hardware (§2): a **MIDI-learn** system — user presses "learn," then presses a
footswitch, Miggy Loops remembers "CC 33 → recall preset at position N in the active group" — must
treat the footswitch's momentary on/off CC pair as a single trigger (act on value==127, ignore
value==0), not assume a Program Change number. This is the same mapping primitive the core-looper
MIDI control (record/play/overdub per track) will need — build one MIDI-learn system, not two.

## 7. UI

Two-tier, matching the Tape Deck chrome.

- **Always-visible top strip**, between `SetupStrip` and Track 1: a preset picker (dropdown,
  favoring the "Option A" mockup direction over the chip-row alternative — it hides the chain
  behind one name and scales better as the chain grows) + one "Edit / New" button + a bypass
  toggle. Recalling a preset from the picker performs the mute-swap-unmute (§5), live.
- **Edit / New opens a window**: ordered plugin slot list (reorder, per-slot bypass, "Open" to
  launch that plugin's real editor, remove), an "+ Add Plugin" affordance (opens the scanned-plugin
  picker), and "Save as Preset…" (names + serializes the current chain).
- No custom knobs, no built-in tone-shaping UI — the hosted plugin's own editor *is* the tone UI.

## 8. Implementation order

1. `Source/Audio/InputPluginChain.h/.cpp` — `AudioPluginFormatManager` + `AudioProcessorGraph`
   wrapper, out-of-process scan, mute-swap-unmute topology changes, preset
   serialize/deserialize (`getStateInformation`/`setStateInformation` + JSON manifest).
2. Wire into `AudioEngine::audioDeviceIOCallbackWithContext`, ahead of the 4 `LoopEngine`s
   (mono-summed output per §3), behind a feature flag until real-guitar-verified.
3. Minimal UI: top-strip preset picker + Edit window (§7). Reuses `Theme.h` tokens.
4. Real-guitar verification: xrun-free at 64 and 32 samples, missing-plugin-on-load doesn't crash,
   mute-swap-unmute is inaudible as a click, decide mono-vs-stereo loops (§3) by ear.
