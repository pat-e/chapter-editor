#!/usr/bin/env bash

# MKV Chapter Editor - Automated Build Script for Windows (MSYS2 Clang64)

set -euo pipefail

SKIP_DEPS=0
for arg in "$@"; do
    case "$arg" in
        --skip-deps)
            SKIP_DEPS=1
            ;;
        -h|--help)
            echo "Usage: $0 [--skip-deps]"
            exit 0
            ;;
        *)
            echo "Unknown option: $arg"
            echo "Usage: $0 [--skip-deps]"
            exit 1
            ;;
    esac
done

echo "=================================================="
echo "  MKV Chapter Editor - Windows Build (Clang64)"
echo "=================================================="
echo ""

if [ "${MSYSTEM:-}" != "CLANG64" ]; then
    echo "ERROR: Incorrect environment detected."
    echo "This script must be run from the 'MSYS2 Clang64' terminal."
    echo "Please open your Start Menu, search for 'MSYS2 Clang64', launch it,"
    echo "navigate to this directory, and run the script again."
    exit 1
fi

deps_satisfied() {
    command -v cmake >/dev/null 2>&1 &&
    command -v ninja >/dev/null 2>&1 &&
    command -v clang++ >/dev/null 2>&1 &&
    command -v pkg-config >/dev/null 2>&1 &&
    pkg-config --exists mpv libavformat libavcodec libavutil >/dev/null 2>&1 &&
    [ -f /clang64/lib/cmake/Qt6OpenGLWidgets/Qt6OpenGLWidgetsConfig.cmake ]
}

if [ "$SKIP_DEPS" -eq 1 ]; then
    echo "Skipping dependency installation (--skip-deps)."
elif deps_satisfied; then
    echo "All build dependencies already satisfied; skipping pacman."
else
    echo "Updating MSYS2 package database and installing dependencies..."
    pacman -S --needed --noconfirm \
        mingw-w64-clang-x86_64-toolchain \
        mingw-w64-clang-x86_64-cmake \
        mingw-w64-clang-x86_64-ninja \
        mingw-w64-clang-x86_64-pkgconf \
        mingw-w64-clang-x86_64-qt6-base \
        mingw-w64-clang-x86_64-qt6-tools \
        mingw-w64-clang-x86_64-qt6-svg \
        mingw-w64-clang-x86_64-ffmpeg \
        mingw-w64-clang-x86_64-mpv
fi

echo ""
echo "Configuring and compiling project..."
echo ""

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel

echo ""
echo "Running unit tests..."
ctest --test-dir build --output-on-failure

echo ""
echo "Creating self-contained dist/ folder..."
rm -rf dist
mkdir -p dist
cp build/chapter-editor.exe dist/

# Qt plugins (platforms, styles, image formats) and Qt DLLs.
WINDEPLOYQT=""
for candidate in windeployqt6 windeployqt-qt6 windeployqt; do
    if command -v "$candidate" >/dev/null 2>&1; then
        WINDEPLOYQT="$candidate"
        break
    fi
done
if [ -n "$WINDEPLOYQT" ]; then
    "$WINDEPLOYQT" --release --no-translations --no-system-d3d-compiler --no-opengl-sw dist/chapter-editor.exe
else
    echo "Warning: windeployqt not found; Qt plugins were not copied. Install mingw-w64-clang-x86_64-qt6-tools."
fi

# Every other DLL from the MSYS2 prefix (libmpv, FFmpeg and their dependencies).
copy_deps() {
    ldd "$1" | awk '{print $3}' | grep -i '^/clang64/' | while read -r dll; do
        local name
        name="$(basename "$dll")"
        if [ ! -f "dist/$name" ]; then
            cp "$dll" dist/
            copy_deps "$dll"
        fi
    done
}
copy_deps dist/chapter-editor.exe
for plugin in dist/*/*.dll; do
    [ -f "$plugin" ] && copy_deps "$plugin"
done

echo ""
echo "=================================================="
echo "  SUCCESS! Build complete."
echo "=================================================="
echo ""
echo "The dist/ folder is self-contained: copy it anywhere and start"
echo "dist/chapter-editor.exe from Explorer, or drag a video onto it."
echo ""
if ! command -v mkvmerge >/dev/null 2>&1 &&
   [ ! -f "/c/Program Files/MKVToolNix/mkvmerge.exe" ]; then
    echo "Note: MKVToolNix was not found. Install it from https://mkvtoolnix.download/"
    echo "to export MKV files (saving chapter XML works without it)."
    echo ""
fi
