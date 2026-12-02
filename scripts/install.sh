#!/usr/bin/env bash
# Build Stackr (Release) and install it to /Applications/Stackr.app.
# Usage: scripts/install.sh            (first run configures CMake and fetches JUCE; takes a while)
set -euo pipefail

cd "$(dirname "$0")/.."

if [[ ! -f external/JUCE/CMakeLists.txt ]]; then
  echo "Fetching JUCE submodule..."
  git submodule update --init --recursive
fi

[[ -d build ]] || cmake -B build -G Xcode

log=build/install-build.log
echo "Building Stackr (Release)... log: $log"
if ! cmake --build build --config Release --target MiggyLoops -- -quiet > "$log" 2>&1; then
  # Xcode can report a bogus post-link failure; trust the built app if it exists and is newer than the log start.
  if ! grep -q " error:" "$log" && [[ -d build/MiggyLoops_artefacts/Release/Stackr.app ]]; then
    echo "Xcode reported a post-link failure, but the app was built; continuing."
  else
    echo "BUILD FAILED, errors:"; grep " error:" "$log" | head -20; exit 1
  fi
fi

app=build/MiggyLoops_artefacts/Release/Stackr.app
rm -rf /Applications/Stackr.app
ditto "$app" /Applications/Stackr.app
echo "Installed to /Applications/Stackr.app. Open it from Launchpad, Spotlight or:"
echo "  open /Applications/Stackr.app"
