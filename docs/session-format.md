# Stackr session format (version 1)

A session is a **folder bundle** named `<name>.stackr/`:

```
MySong.stackr/
  session.json        written last; a bundle without it is not a session
  track1.wav          one per non-empty track: mono, 32-bit float, the loop buffer exactly
  track1-undo.wav     optional: the single undo layer (pre-overdub loop) when undo was available
  track2.wav ...
```

WAVs hold exactly `length` samples at the session `sampleRate`. They are bit-exact copies of the loop buffer
(seam fades already applied). The redo layer is not saved.

## session.json

```json
{
  "format": "stackr-session",
  "version": 1,
  "appVersion": "0.1.0",
  "savedAt": "2026-10-24T10:00:00.000Z",
  "sampleRate": 48000,
  "masterLoopLength": 96000,
  "masterTrack": 0,
  "toneId": "optional-opaque-string",
  "sections": { "version": 1, "sections": [ { "tracks": [0,1], "mode": "switching", "tailMs": 30 } ] },
  "tempo": { "state": { "version": 1, "mode": "set", "bpm": 120, "beatsPerBar": 4, "countInBars": 1,
                         "metronomeOn": false, "clickLevel": 0.6 }, "masterBars": 1 },
  "tracks": [
    { "index": 0, "length": 96000, "multiplier": 1, "volume": 1.0, "muted": false, "soloed": false,
      "state": "stopped", "phaseOrigin": 0, "audio": "track1.wav", "undo": "track1-undo.wav" }
  ]
}
```

| Field | Meaning |
|---|---|
| `format` | must be `"stackr-session"` |
| `version` | integer; this build writes/reads 1 and **refuses** anything higher |
| `sampleRate` | rate of the WAVs and all sample counts (required, 8k-384k) |
| `masterLoopLength` / `masterTrack` | RC-sync master bar (samples) and the track that defined it; 0 = none |
| `toneId` | optional opaque tone reference; the tones module owns its meaning. Preserved on save, ignored by sessions |
| `sections` | the `SectionLayout` JSON used by Track sections (M4); absent = keep the current layout |
| `tempo` | optional (M8): `state` = the `TempoState` JSON (mode `free`/`set`, bpm, beatsPerBar, countInBars, metronomeOn, clickLevel; values are clamped on load) and `masterBars` (bars the master loop holds, 1-64). Absent in older sessions: a loaded master is then shown in Free mode with inferred bars. Loading restores the settings and rebuilds the tempo grid from the loaded master, exactly like a freshly recorded first loop |
| `tracks[]` | up to 4 entries keyed by `index` (0-3); missing entries are empty tracks |
| `length` | loop length in samples; 0 or absent = empty track |
| `multiplier` | length / master (1-8), informational |
| `volume` `muted` `soloed` | mixer state (volume clamped to 0-2) |
| `state` | state to restore; always `"stopped"` today (loops never auto-start on load) |
| `phaseOrigin` | RC-sync phase origin (loop index 0 plays at master clock == origin), reduced modulo `length` |
| `audio` / `undo` | file names inside the bundle (plain names only; anything with `/`, `\`, `:` or a leading `.` is ignored) |

## Compatibility and degradation

- Unknown fields (top level or per track) are ignored. New optional fields keep `version` unchanged; a change that
  older builds cannot honour bumps `version`.
- Refused with a message: not JSON, wrong `format`, missing/invalid `version`, `version` newer than the build,
  missing/invalid `sampleRate`, missing `session.json`.
- Loaded with a notice: missing/unreadable WAV (track left empty); WAV shorter than `length` (padded with silence)
  or longer (truncated); unreadable undo WAV (loaded without undo); loop longer than the target loop buffer
  (track left empty); invalid numeric fields (clamped/ignored); duplicate or malformed track entries.
- Sample-rate mismatch: every loop is resampled (4-point Lagrange, wrapped at the loop seam) to the running device
  rate with a "Resampled" notice. Master and track lengths keep their exact master multiples; `phaseOrigin` scales too.
- If the master track is missing, the master moves to the first surviving track; if none survive there is no master.

## Saving atomically

Files are written to `<name>.stackr.saving`, then swapped in (`<name>.stackr.replaced` holds the previous bundle until the
swap succeeded and is restored on failure). A crash mid-save leaves the previous bundle intact.

## Hardening notes (review fixes)

- Lengths are validated before any allocation (nothing above INT32_MAX samples, nothing above the loop buffer); WAV reads are capped at the declared length.
- Saving refuses to touch a destination that exists and is neither a session bundle nor an empty folder.
- If `<name>.stackr` is missing but `<name>.stackr.replaced` exists (crash mid-swap), the previous bundle is restored before the next save/reopen.
- After loading, the master must be a bar that the surviving loops are whole multiples of (and the master track one of them); otherwise the shortest survivor becomes the master, with a notice.
- `toneId` = the active tone id; on load the tone is selected through the tone system, or a notice is shown if it no longer exists. The tone is not part of "unsaved changes".
