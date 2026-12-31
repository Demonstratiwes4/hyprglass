#!/usr/bin/env bash
# Builds dist/hyprglass-<version>-x86_64.AppImage from the release binary.
#
# Requirements on the build machine: cargo (Rust), curl, and FUSE or the
# --appimage-extract-and-run fallback (used automatically below).
#
# Environment overrides:
#   SKIP_CARGO=1   reuse an existing target/release/hyprglass binary
#   APPIMAGETOOL=/path/to/appimagetool   use a local copy instead of downloading
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

VERSION="$(sed -n 's/^version = "\(.*\)"/\1/p' Cargo.toml | head -n1)"
ARCH=x86_64
APPDIR="$ROOT/packaging/build/AppDir"
DIST="$ROOT/dist"
TOOL_URL="https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-${ARCH}.AppImage"

if [[ "${SKIP_CARGO:-0}" != "1" ]]; then
    cargo build --release
fi
BIN="$ROOT/target/release/hyprglass"
[[ -x "$BIN" ]] || { echo "error: $BIN not found" >&2; exit 1; }

# Fresh AppDir layout (AppImage spec: AppRun, .desktop and icon at the root).
rm -rf "$APPDIR"
install -d "$APPDIR/usr/bin" \
           "$APPDIR/usr/share/applications" \
           "$APPDIR/usr/share/icons/hicolor/scalable/apps"
install -m 755 "$BIN" "$APPDIR/usr/bin/hyprglass"
install -m 755 packaging/appimage/AppRun "$APPDIR/AppRun"
install -m 644 packaging/appimage/hyprglass.desktop "$APPDIR/usr/share/applications/hyprglass.desktop"
install -m 644 packaging/appimage/hyprglass.desktop "$APPDIR/hyprglass.desktop"
install -m 644 packaging/appimage/hyprglass.svg "$APPDIR/usr/share/icons/hicolor/scalable/apps/hyprglass.svg"
install -m 644 packaging/appimage/hyprglass.svg "$APPDIR/hyprglass.svg"
install -m 644 examples/hyprglass.conf "$APPDIR/usr/share/hyprglass.conf"

# Locate or download appimagetool.
TOOL="${APPIMAGETOOL:-}"
if [[ -z "$TOOL" ]]; then
    mkdir -p "$ROOT/packaging/build"
    TOOL="$ROOT/packaging/build/appimagetool-${ARCH}.AppImage"
    if [[ ! -x "$TOOL" ]]; then
        echo "downloading appimagetool..."
        curl -fL --retry 3 -o "$TOOL" "$TOOL_URL"
        chmod +x "$TOOL"
    fi
fi

mkdir -p "$DIST"
OUT="$DIST/hyprglass-${VERSION}-${ARCH}.AppImage"
# Extract-and-run avoids needing FUSE on the build machine.
ARCH="$ARCH" APPIMAGE_EXTRACT_AND_RUN=1 "$TOOL" "$APPDIR" "$OUT"
echo "built $OUT"
