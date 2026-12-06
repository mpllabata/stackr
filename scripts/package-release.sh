#!/usr/bin/env bash
# Build a Release Stackr.app and zip it for distribution.
#
# The app is ad-hoc signed only (no Developer ID certificate, not notarized), so macOS Gatekeeper
# will warn on first launch: right-click the app > Open, or System Settings > Privacy & Security >
# "Open Anyway". Say so in the release notes.
#
# Usage: scripts/package-release.sh [version]     (default: version from CMakeLists.txt)
set -euo pipefail

cd "$(dirname "$0")/.."

VERSION="${1:-$(sed -n 's/^project(MiggyLoops VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)}"
BUILD_DIR="build-release"
APP="$BUILD_DIR/MiggyLoops_artefacts/Release/Stackr.app"
OUT_DIR="dist"
ZIP="$OUT_DIR/Stackr-$VERSION-macos-unsigned.zip"

# CMAKE_EXTRA_ARGS lets CI add e.g. -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" for a Universal build.
# shellcheck disable=SC2086
cmake -B "$BUILD_DIR" -G Xcode ${CMAKE_EXTRA_ARGS:-}
cmake --build "$BUILD_DIR" --config Release --target MiggyLoops

[ -d "$APP" ] || { echo "error: $APP not found" >&2; exit 1; }

# The Xcode project has signing disabled; ad-hoc sign the whole bundle so a downloaded copy gets the
# normal "unidentified developer" Gatekeeper prompt instead of "damaged".
codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

mkdir -p "$OUT_DIR"
rm -f "$ZIP"
ditto -c -k --keepParent "$APP" "$ZIP"

echo
echo "Wrote $ZIP"
shasum -a 256 "$ZIP"
echo "(unsigned / ad-hoc signed: see the note at the top of this script)"
