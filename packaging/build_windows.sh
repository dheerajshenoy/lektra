#!/bin/sh
# Cross-compiles Lektra for 64-bit Windows with MinGW-w64 and packs it into an
# NSIS installer, dist/lektra-<version>-win64.exe. Runs on Linux.
#
# Needs the MinGW-w64 compiler with its CMake wrapper, Qt 6 (base and svg) built
# for MinGW, the Qt 6 tools of the host, and NSIS.
set -eu

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
BUILD_DIR="$ROOT_DIR/build-win"
OUT_DIR="$ROOT_DIR/dist"

APP_NAME="lektra"
# CPack takes the version from CMakeLists.txt as well, so it can't be overridden.
APP_VERSION=$(sed -n 's/^[[:space:]]*project(lektra VERSION \([0-9.]*\).*/\1/p' "$ROOT_DIR/CMakeLists.txt" | head -n 1)
if [ -z "$APP_VERSION" ]; then
    echo "Error: no version found in CMakeLists.txt" >&2
    exit 1
fi

MINGW_TARGET=${MINGW_TARGET:-x86_64-w64-mingw32}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)}
BUILD_TYPE=${BUILD_TYPE:-Release}
WITH_SYNCTEX=${WITH_SYNCTEX:-ON}
WITH_LLM_SUPPORT=${WITH_LLM_SUPPORT:-ON}
WITH_LUA=${WITH_LUA:-ON}

CLEAN_BUILD=${CLEAN_BUILD:-0}

need() {
    command -v "$1" >/dev/null 2>&1 || {
        echo "Error: missing required tool: $1" >&2
        exit 1
    }
}

need cmake
need cpack
need make
need makensis
need "$MINGW_TARGET-gcc"
need "$MINGW_TARGET-g++"
need "$MINGW_TARGET-objdump"
need "$MINGW_TARGET-cmake"

if [ "$CLEAN_BUILD" -eq 1 ]; then
    rm -rf "$BUILD_DIR"
fi

"$MINGW_TARGET-cmake" -S "$ROOT_DIR" -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DWITH_SYNCTEX="$WITH_SYNCTEX" \
    -DWITH_LLM_SUPPORT="$WITH_LLM_SUPPORT" \
    -DWITH_LUA="$WITH_LUA"
cmake --build "$BUILD_DIR" -j"$JOBS"

# Name set by CPACK_PACKAGE_FILE_NAME in CMakeLists.txt
PKG_NAME="$APP_NAME-$APP_VERSION-win64"
STAGE_DIR="$BUILD_DIR/_CPack_Packages"

rm -rf "$STAGE_DIR" "$BUILD_DIR/$PKG_NAME.exe"
(cd "$BUILD_DIR" && cpack -G NSIS)

# Copying the DLLs only warns when something is missing, so check what was
# packed: without these files the installed program does not start.
PKG_BIN="$STAGE_DIR/win64/NSIS/$PKG_NAME/bin"
for file in "$APP_NAME.exe" Qt6Core.dll Qt6Gui.dll Qt6Widgets.dll \
    Qt6Svg.dll platforms/qwindows.dll; do
    if [ ! -f "$PKG_BIN/$file" ]; then
        echo "Error: missing from the installer: bin/$file" >&2
        exit 1
    fi
done

mkdir -p "$OUT_DIR"
OUT_FILE="$OUT_DIR/$PKG_NAME.exe"
mv -f "$BUILD_DIR/$PKG_NAME.exe" "$OUT_FILE"

echo "Built: $OUT_FILE"
