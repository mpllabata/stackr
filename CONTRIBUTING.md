# Contributing to Stackr

Stackr is a personal project, published as a portfolio piece and for anyone who finds it useful. Issues
and pull requests are welcome, but there is no promised response time and I may decline changes that do not
fit the project's direction (see the roadmap in the README). For anything large, please open an issue first.

## Ground rules

1. **Read [ARCHITECTURE.md](ARCHITECTURE.md)** (and [CODEMAP.md](CODEMAP.md) for file-level wiring, especially
   section 5, the concurrency contract).
2. **The audio callback is real-time safe.** No allocation, locks, syscalls, logging or `juce::String` inside
   `processBlock` / the audio IO callback. Cross-thread state goes through the atomics in `AudioState` /
   `TrackState` (acquire/release on `loopState` is deliberate).
3. **Wiring changes update CODEMAP.md in the same commit.**
4. **Pure logic gets unit tests** (`Tests/`, run with `ctest`). Behaviour that needs a guitar, interface or pedal
   to judge gets an entry in [docs/testing/manual-qa.md](docs/testing/manual-qa.md). If you change decision logic
   in `MainComponent`, mirror it in `Tests/gig/GigController.h`.
5. Keep features modular and commits focused; match the surrounding style.

## Build and test

```bash
git clone --recurse-submodules <repo-url>
cd stackr
cmake -B build -G Xcode
cmake --build build --config Debug --target StackrTests
HOME="$(mktemp -d)" ctest --test-dir build -C Debug --output-on-failure
```

Run tests with a throwaway `HOME` so they never touch your real Stackr settings. Open a pull request against
`main` describing what changed and how you tested it. CI runs the tests plus AddressSanitizer/UBSan builds.

## Reporting bugs

Include your macOS version, audio interface, buffer size, sample rate and (if relevant) MIDI pedal model and the
plug-in you were hosting. For audio glitches, note what the glitch indicator showed.

## Licence

By contributing you agree that your contribution is licensed under the [AGPL v3](LICENSE), like the rest of the project.
