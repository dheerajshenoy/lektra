#!/usr/bin/env bash
# Build lektra.icns from resources/hicolor. macOS only (needs iconutil + sips).
#
#   packaging/make_icns.sh <output.icns>
set -euo pipefail

OUT="${1:?usage: make_icns.sh <output.icns>}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT_DIR/resources/hicolor"

for tool in iconutil sips; do
    command -v "$tool" >/dev/null || { echo "make_icns.sh: $tool not found (macOS only)" >&2; exit 1; }
done

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
ICONSET="$WORK/lektra.iconset"
mkdir -p "$ICONSET"

icon() { echo "$SRC/$1/apps/lektra.png"; }

cp "$(icon 16x16)"   "$ICONSET/icon_16x16.png"
cp "$(icon 32x32)"   "$ICONSET/icon_16x16@2x.png"
cp "$(icon 32x32)"   "$ICONSET/icon_32x32.png"
cp "$(icon 64x64)"   "$ICONSET/icon_32x32@2x.png"
cp "$(icon 128x128)" "$ICONSET/icon_128x128.png"
cp "$(icon 256x256)" "$ICONSET/icon_128x128@2x.png"
cp "$(icon 256x256)" "$ICONSET/icon_256x256.png"
cp "$(icon 512x512)" "$ICONSET/icon_256x256@2x.png"
cp "$(icon 512x512)" "$ICONSET/icon_512x512.png"
sips -z 1024 1024 "$(icon 512x512)" --out "$ICONSET/icon_512x512@2x.png" >/dev/null

mkdir -p "$(dirname "$OUT")"
iconutil -c icns "$ICONSET" -o "$OUT"
