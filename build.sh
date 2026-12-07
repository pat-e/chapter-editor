#!/usr/bin/env bash

# MKV Chapter Editor - Automated Build Script (Linux & macOS)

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

echo ""
echo "==========================================="
echo "  MKV Chapter Editor - Build Script"
echo "==========================================="
echo ""

deps_satisfied() {
    command -v cmake >/dev/null 2>&1 &&
    (command -v c++ >/dev/null 2>&1 || command -v g++ >/dev/null 2>&1 || command -v clang++ >/dev/null 2>&1) &&
    command -v pkg-config >/dev/null 2>&1 &&
    pkg-config --exists mpv libavformat libavcodec libavutil >/dev/null 2>&1 &&
    qt6_available
}

qt6_available() {
    # Qt6 ships CMake packages, not necessarily pkg-config files; probe the common locations.
    pkg-config --exists Qt6Widgets Qt6OpenGLWidgets >/dev/null 2>&1 && return 0
    for dir in /usr/lib/cmake /usr/lib64/cmake /usr/lib/*-linux-gnu/cmake /usr/local/lib/cmake \
               "$(brew --prefix qt 2>/dev/null || echo /nonexistent)/lib/cmake"; do
        [ -f "$dir/Qt6OpenGLWidgets/Qt6OpenGLWidgetsConfig.cmake" ] && return 0
    done
    return 1
}

if [ "$SKIP_DEPS" -eq 1 ]; then
    echo "Skipping dependency installation (--skip-deps)."
elif deps_satisfied; then
    echo "All build dependencies already satisfied; skipping package installation."
else
    OS_NAME="$(uname -s)"
    case "$OS_NAME" in
        Darwin*)
            echo "Detected macOS."
            if ! command -v brew >/dev/null 2>&1; then
                echo "Error: Homebrew is required to install dependencies on macOS."
                echo "Please install it from https://brew.sh and run this script again."
                exit 1
            fi
            echo "Installing dependencies via Homebrew..."
            brew install cmake pkg-config qt ffmpeg mpv mkvtoolnix
            ;;
        Linux*)
            echo "Detected Linux."
            if command -v apt-get >/dev/null 2>&1; then
                echo "Debian/Ubuntu system detected. Installing dependencies via APT..."
                sudo apt-get update
                sudo apt-get install -y cmake g++ pkg-config qt6-base-dev libqt6opengl6-dev libgl-dev \
                    libmpv-dev libavformat-dev libavcodec-dev libavutil-dev mkvtoolnix
            elif command -v pacman >/dev/null 2>&1; then
                echo "Arch Linux system detected. Installing dependencies via Pacman..."
                sudo pacman -S --needed --noconfirm cmake gcc pkgconf qt6-base qt6-svg mpv ffmpeg mkvtoolnix-cli
            elif command -v dnf >/dev/null 2>&1; then
                echo "Fedora system detected. Installing dependencies via DNF..."
                echo "Note: 'mpv-devel' requires RPM Fusion Free enabled on Fedora."
                sudo dnf install -y cmake gcc-c++ pkgconf qt6-qtbase-devel qt6-qtsvg mpv-devel \
                    'pkgconfig(libavformat)' 'pkgconfig(libavcodec)' 'pkgconfig(libavutil)' mkvtoolnix
            elif command -v zypper >/dev/null 2>&1; then
                echo "openSUSE system detected. Installing dependencies via Zypper..."
                sudo zypper install -y cmake gcc-c++ pkg-config qt6-base-devel qt6-openglwidgets-devel qt6-svg mpv-devel \
                    'pkgconfig(libavformat)' 'pkgconfig(libavcodec)' 'pkgconfig(libavutil)' mkvtoolnix
            else
                echo "Warning: Could not auto-detect package manager."
                echo "Please install cmake, a C++17 compiler, pkg-config, Qt 6 (Widgets/OpenGLWidgets),"
                echo "libmpv and FFmpeg (libavformat/libavcodec/libavutil) development files."
            fi
            ;;
        *)
            echo "Unsupported OS ($OS_NAME) for automated dependency install. Please compile manually."
            exit 1
            ;;
    esac
fi

if ! command -v mkvmerge >/dev/null 2>&1; then
    echo "Warning: 'mkvmerge' not found. Editing and XML export will work, but exporting MKV files requires MKVToolNix."
fi

echo ""
echo "Configuring and compiling project..."
echo ""

CMAKE_ARGS=(-DCMAKE_BUILD_TYPE=Release)
if [ "$(uname -s)" = "Darwin" ] && command -v brew >/dev/null 2>&1; then
    CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=$(brew --prefix qt)")
fi
cmake -S . -B build "${CMAKE_ARGS[@]}"
cmake --build build --parallel

echo ""
echo "Running unit tests..."
ctest --test-dir build --output-on-failure

cp build/chapter-editor ./chapter-editor

echo ""
echo "==========================================="
echo "  SUCCESS! Build complete."
echo "==========================================="
echo ""
echo "Run the application:"
echo "  ./chapter-editor                      (then open or drag & drop a video)"
echo "  ./chapter-editor /path/to/video.mkv"
echo ""
echo "Add it to your desktop menu (KDE, GNOME, XFCE, ...):"
echo "  cmake --install build --prefix ~/.local"
echo ""
