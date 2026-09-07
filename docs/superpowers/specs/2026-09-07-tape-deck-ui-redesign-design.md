# Miggy Loops — "Tape Deck" UI Redesign Design Contract

**Date:** 2026-09-07
**Status:** Approved design (brainstorm, including a browser mockup comparison). Next: implementation plan.
**Scope:** Visual + interaction redesign of the 4-track looper window (Phase 6, pulled forward). Backend is a separate workstream (`backend/loop-engine-cleanup`); this is presentation only.
**Read alongside:** `CODEMAP.md` (wiring, threading, the do-not-break concurrency contract).
**Supersedes:** `docs/superpowers/specs/2026-06-01-ui-overhaul-design.md` ("Minimal Pro"). That direction's uncommitted implementation (`Theme.h`, `MiggyLookAndFeel.*`, `RingPlayhead.*`, `SetupStrip.*`, the rewritten `TrackRowComponent`/`MainComponent`) sits parked, uncommitted, in the main checkout. This spec was deliberately produced as a **fresh critical pass** — the prior direction was explicitly reopened for reinvention, not resumed. Treat the parked code as reference for what's already been explored, not a foundation.

This is the shared reference every engine builds against (the visual equivalent of CODEMAP). Decisions here were validated through an interactive browser mockup comparison; they are locked unless explicitly revised.

---

## 1. Intent & north star

The prior "Minimal Pro" pass, and the discarded direction it produced, read as a generic dark-mode audio-plugin template — near-black background, neon traffic-light accents, isolated per-track rings. That combination (near-black + a single bright accent hue) is, near-verbatim, one of the default patterns AI-assisted design tools reach for regardless of subject — which is exactly why it read as templated rather than considered.

This redesign is grounded instead in what a looper *actually is*: a descendant of the tape machine (Echoplex, reel-to-reel, four-track cassette). The chosen visual language is **"Tape Deck"** — warm, analog-adjacent, oxide and amber tones, a reel-shaped playhead, without lapsing into literal skeuomorphism (no fake wood grain, no chrome bezels). Quiet confidence with genuine warmth, not a cold engineering tool.

Success = readable at a glance from **3–5 ft on a dark stage**, distinctive enough that a screenshot couldn't be mistaken for a generic synth/plugin UI, and the loop state of all 4 tracks legible in under a second — **at both full window width and macOS half-split-view width (~600–750px)**, via continuous fluid scaling, not a separate cramped layout bolted on afterward.

---

## 2. Visual language (locked decisions)

| Decision | Choice |
|----------|--------|
| Aesthetic direction | **Tape Deck** — warm oxide/amber palette, reel-shaped playhead, tape-counter typography |
| Track / playhead layout | Reel playhead + linear "tape" waveform per lane, each lane's position marker independent of the others |
| State palette | Warm/analog reinterpretation of state semantics (rust for recording, amber for playing, deeper amber for overdub) — not literal traffic-light red/green (see §11 acceptance criteria note on UI-02) |
| Chrome | Warm dark (oxide-brown-black), not blue-black or pure neutral grey — state colors and the palette itself do the work of feeling designed |
| Typography | macOS system serif ("New York") for wordmark/track numbers/counter digits, system sans (SF Pro) for secondary labels, SF Mono for the live tabular counter |

Validated via an interactive browser mockup comparing this direction against a cooler "Signal/Scope" (oscilloscope/phosphor-green test-bench) alternative — Tape Deck was chosen specifically for its warmth and its "instrument you'd trust on stage" feel; Signal/Scope read as more clinical/engineering-tool.

---

## 3. Design tokens

Single source of truth in `Theme.h`, replacing whatever token set (if any) survives from the discarded Minimal Pro pass.

### Color — surfaces
| Token | Hex | Use |
|-------|-----|-----|
| `bg.app` | `#14100D` | Window background (darkest) |
| `bg.lane` | `#1C1712` | Track lane surface |
| `bg.laneElevated` | `#241D16` | Active/selected lane |
| `line.hairline` | `#2A2119` | Lane borders, dividers |
| `line.border` | `#2A2119` | Panel/window borders |

### Color — neutral chrome (text/icons)
| Token | Hex | Use |
|-------|-----|-----|
| `fg.primary` | `#E8DDC9` | Wordmark, key labels (parchment) |
| `fg.secondary` | `#9A8F7A` | Secondary labels, setup values |
| `fg.tertiary` | `#6B5F4E` | Meta (units, hints) |
| `fg.disabled` | `#4A4038` | Empty-track number, inactive |
| `fg.knobIndicator` | `#CFC3AC` | Fader/knob pointers, focus marks |

### Color — state
| State | Token | Hex |
|-------|-------|-----|
| Recording | `state.rec` | `#D4674A` (rust/oxide) |
| Playing | `state.play` | `#E0A349` (warm amber) |
| Overdubbing | `state.overdub` | `#C98A34` (deeper amber) |
| Armed | `state.armed` | `#E0C23F` (brass yellow) |
| Stopped | `state.stopped` | `#6B5F4E` (muted warm grey) |
| Empty | `state.empty` | `#4A4038` (dim oxide-brown) |

Meter zones reuse `state.play` → `state.armed` → `state.rec` bottom-to-top, matching the prior spec's convention.

### Spacing / radius / elevation
- Spacing scale: **4 · 8 · 12 · 16 · 22 px** (unchanged from prior spec — no reason to depart).
- Radii: `4` (chips/meter), `8` (lanes), `10–12` (panels/window).
- Elevation: flat by default; active lane = `bg.laneElevated` + 1px inset border `#332920` + faint glow in the lane's own state color. Window shadow only.

---

## 4. Typography

- **Display/label face:** macOS system serif, "New York" — used for the wordmark, track numbers inside the reel, and section labels. Zero font-embedding or licensing overhead (system font, always available), and its warmth pairs naturally with the oxide palette in a way a grotesk sans could not.
- **Secondary face:** system sans (SF Pro) for setup-strip values and any dense secondary text.
- **Tabular/monospaced numerals:** SF Mono for the live tape-counter readout only (position/time) — digits must not reflow or jitter as values change.
- High contrast is mandatory (stage). `fg.primary` on `bg.app`/`bg.lane` is the baseline for anything live-critical; never drop to `fg.tertiary` for state-critical text.
- Roles (baseline sizes, to be validated at 3–5 ft during implementation):
  - Wordmark "MIGGY LOOPS": ~15px, New York, weight 600–700, letter-spacing `.16em`, `fg.primary`.
  - Track number (inside reel): ~13–14px, New York, weight 700.
  - State label: ~9px, uppercase, SF Pro, letter-spacing `.14em`, colored by state.
  - Tape counter: ~15–20px depending on width, SF Mono, weight 700, tabular, `fg.primary`.

---

## 5. Layout & composition

Single resizable window, top-to-bottom:

1. **Top strip** — wordmark left (New York); quiet setup readout right (IN device · OUT device · BUF size · status LED), same low-emphasis treatment as the prior spec.
2. **Hairline rule.**
3. **Four track lanes** (always visible, fluid height — see §7).
4. **Transport row** — large circular **REC** control (state-colored outline, label reflects next action), and the tape-counter readout (position/time), right-aligned, tabular.

Per-track volume/mute/solo controls live **inside each lane**, not the transport row (unlike the prior spec, which put them in a separate zone within the row but conceptually similar — this is a placement continuity, not a new decision).

Layout uses JUCE **FlexBox/Grid** with proportional (flex-grow/shrink) sizing and min/max clamps per element — no hand-coded pixel math, and no discrete breakpoint swap (see §7).

---

## 6. Component specs

### Track lane
Left→right: **reel playhead · waveform · volume fader · mute/solo · state label**.
- **Reel playhead** (26–40px depending on available width): circular, a segmented/dashed inner ring suggesting reel spokes, track number centered in New York. **Each lane's position indicator is independent** — it moves at that track's own loop-length pace and does not attempt to represent a single literal cursor shared across lanes of different lengths (a 1×/2×/4×/8× quantized multiplier is common per CODEMAP §4's "Quantized multi-track recording"; a single shared ruler-line would require nontrivial per-track segment math to stay honest, and was explicitly rejected in favor of simplicity — see decision log). During Recording, the reel is solid/pulsing (no position yet, matching prior spec's precedent).
- **Waveform**: linear, filled in the lane's current state color (an oxide-tinted fill, not stark white-on-black), baseline `line.hairline`. Layered overdub opacity preserved from backend (base vs overdub, as today). The lane's own position marker rides along it.
- **Volume**: a **slim vertical fader** (mixing-console vernacular — a genuine departure from both the prior spec's horizontal slider and a generic rotary knob), compact enough to fit the lane height.
- **Mute / Solo**: small toggle switches styled like deck buttons (a filled/lit look when active, using `state.overdub`-family warm tones rather than the prior spec's hand-drawn speaker/headphone icons) — simpler to render crisply at small sizes and more in keeping with the hardware vernacular.
- **State label**: short uppercase word (SF Pro) in the state color.
- **Active/selected lane**: `bg.laneElevated` + inset border + faint state-color glow (unchanged principle from prior spec).

### Transport & controls
- **REC button**: large circle, outlined in the active track's state color; label reflects next action (REC/PLAY/OVERDUB). Fires instantly (backend already RT-safe for this). Mouse + R key — control semantics are unchanged from today (§9 constraints).
- **Tape counter**: SF Mono, tabular, styled to suggest an analog tape-counter readout (a recessed/inset panel treatment, not a literal odometer skeuomorph).

### Top setup strip
- Compact, low-emphasis device/buffer/status readout, unchanged in spirit from the prior spec: status LED dim when OK, flashes `state.rec` on glitch/overload (reuse existing `glitchDetected`/CPU signal).

---

## 7. Fluid half-screen strategy (new hard requirement)

The window must read well at both full screen and macOS split-view width (~600–750px). This is **not** a discrete breakpoint swap to a different layout — it's continuous proportional scaling baked into the layout contract itself:

- Reel size, waveform height, fader height, and the type scale all shrink together as available width drops, via FlexBox proportional sizing with **min/max clamps per element** (never smaller than a stage-readability floor, never larger than looks proportionate at full width).
- Below a fluid width threshold, the fader and mute/solo controls degrade from labeled to **icon-only** (dropping their text labels, not their function) — a continuous simplification driven by available space, not a hard-coded "if width < X px, switch to layout B" branch.
- The reel playhead and waveform are the last elements to shrink (they carry the most state information at a glance); the setup strip and secondary labels are the first to compress or truncate.
- Test at both extremes during implementation: full-screen on a large display, and a genuine macOS split-view window (~650px), not just a resized window at an arbitrary width.

---

## 8. State model → visual mapping

Maps to backend `LoopState` and requirements TRNS-04/UI-02 (see §11 for a note on the color-naming departure).

| State | Reel | Waveform | Label | 
|-------|------|----------|-------|
| Empty | dim outline (`state.empty`) | empty strip | "EMPTY" `fg.disabled` |
| Recording | solid + pulse `state.rec` | building, rust-tinted | "REC" |
| Playing | independent position sweep `state.play` | amber-tinted | "PLAYING" |
| Overdubbing | independent position sweep `state.overdub` | deeper-amber-tinted | "OVERDUB" |
| Stopped | static `state.stopped` | dim | "STOPPED" |
| Armed* | outline pulse `state.armed` | — | "ARMED" |

\*Armed is reserved for when transport/quantize arming lands (Phase 4); include the token now, as the prior spec did.

---

## 9. Motion spec

Implemented natively via JUCE 8's `juce_animation` module (link it in `CMakeLists.txt` if not already present from other work). Same restraint principle as the prior spec — purposeful, eased, nothing that distracts mid-performance:

| Element | Motion | Duration / curve |
|---------|--------|------------------|
| Reel | gentle rotation during Playing/Overdubbing, tied to that track's own playback position (Recording has no position yet — see the separate Recording pulse row below) | continuous, tied to position, not wall-clock |
| State change | color crossfade between states | ~150ms ease-in-out |
| Recording | gentle alpha pulse on reel/active lane | ~1s sine, low amplitude |
| Fader / meter | attack fast, decay eased | attack ~immediate, decay ~250ms |
| Lane select | active-lane highlight glides in | ~120ms ease-out |
| Clear | brief flash then fade | ~200ms |

All animation is message-thread, driven off the existing 60fps timer/`Animator`; must not touch the audio thread and must not allocate per-frame in hot paths (CODEMAP §5).

---

## 10. Reserved for v2 (do not build now, do not design out)

Unchanged from the prior spec: plugin hosting (ToneX/IK/NI etc.) is a separate v2 milestone (REQUIREMENTS.md PLUG-01…08). Reserve a per-track "tone" affordance — layout room only, no visible control — inside the lane so v2 drops in without re-layout. Plugin hosting also requires the engine to move to an `AudioProcessorGraph` (CODEMAP §7); that refactor is part of v2, not this redesign.

---

## 11. Constraints (non-negotiable)

- **All UI is message-thread.** Never call into or block the audio thread; read state only via the existing `AudioState`/`TrackState` atomics (CODEMAP §5). No per-frame allocation in hot paths.
- Preserve current control semantics (instant R-key, spacebar transport, 1–4/arrows, Delete=clear active, Cmd+Shift+Backspace=clear all).
- One `Theme.h` is the only source of color/spacing/type values — no hard-coded colors in components.
- Keep `CODEMAP.md` accurate in the same change.
- **Fluid, not breakpoint-based**, half-screen support is part of the contract, not an afterthought pass (§7).
- **Note on requirement UI-02:** REQUIREMENTS.md's UI-02 parenthetically names "recording (red), playing (green), stopped (dim), armed (yellow)" as example colors. This redesign deliberately uses a warm rust/amber palette instead (rust for recording, amber for playing) rather than literal red/green, per the explicit brainstorming decision that the state-color convention itself was open for reinvention. The requirement's actual intent — distinct, instantly-recognizable per-state colors — is still satisfied; the specific hues are not literal red/green. Flagging this explicitly so it isn't mistaken for an oversight during requirement verification.

---

## 12. Acceptance criteria

Satisfies these requirements (REQUIREMENTS.md), with the UI-02 color-naming caveat above:
- **UI-01** readable at 3–5 ft (large type, high contrast, clear state colors) — validate physically, at both full screen and split-view width.
- **UI-02 / TRNS-04** per-track state indicators with distinct colors — §8.
- **UI-03** per-track volume/mute/solo visible per track — §6.
- **UI-04** input meter visible — carried over from existing input meter component, restyled to the new tokens.
- **UI-05** CPU/overload warning — status LED in setup strip (reuse glitch/CPU signal).
- **TRNS-03** play-position indicator per track — the independent reel position marker — §6.

Done = the window matches this contract, builds clean (`-jobs 1`), all 4 track states render correctly, motion is smooth at 60fps, no audio-thread interaction, legible on a dark screen from across a room, **and both full-screen and macOS split-view widths look like a considered design, not a cramped afterthought.**

---

## 13. Out of scope (this redesign)

Unchanged from the prior spec: plugin hosting/FX chains/plugin UIs (v2), BPM detection & metronome (Phase 4), MIDI (Phase 5), session save/load (Phase 7), the `AudioProcessorGraph` engine refactor (v2).
