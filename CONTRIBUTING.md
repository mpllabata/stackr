# Contributing to Stackr

Thanks for helping. A few rules keep a live looper trustworthy:

1. **Read [CODEMAP.md](CODEMAP.md) first**, especially §5 (the concurrency contract).
2. **The audio callback is real-time-safe.** No allocation, locks, syscalls, logging or
   `juce::String` inside `processBlock` / the audio IO callback. Cross-thread state goes through
   the atomics in `AudioState` / `TrackState`.
3. **Wiring changes update CODEMAP.md in the same commit.**
4. **Pure logic gets unit tests** (`Tests/`, run with `ctest`). Anything that needs a guitar,
   interface or pedal to verify gets an entry in [TESTING.md](TESTING.md).
5. Keep features modular: one branch per feature, isolated behind its own class where possible,
   so a broken feature can be reverted on its own.

## Workflow

```bash
git checkout -b feature/<name>
cmake -B build -G Xcode && cmake --build build --config Debug
cd build && ctest -C Debug --output-on-failure
```

Open a pull request against `main` describing what changed and how you tested it.

## Reporting bugs

Include your macOS version, audio interface, buffer size, sample rate and (if relevant) MIDI
pedal model. Audio glitches: note what the glitch indicator showed.
