# MKV Chapter Editor

A small desktop app for one job: **placing, moving and naming Matroska chapters while you watch the video**, then either
remuxing a *new* MKV with those chapters or exporting a chapter XML that MKVToolNix GUI can import.

The layout borrows from LosslessCut: the video is on the left, the chapter list is on the right, and a zoomable
timeline at the bottom shows every chapter as a colored segment with draggable markers.

The opened video file is **never modified**. Exporting always writes a new file, and the app refuses to save over the
file you opened.

## Features

* **Open by dialog, drag & drop, or command line.** Drop a video onto the window to open it, or drop a `.xml` file to
  import chapters. Matroska is the main target, but anything `mkvmerge` can read (MP4, MOV, TS, AVI, WebM…) also works
  as a source.
* **Full playback.** Video, audio and subtitles are played through libmpv. Audio and subtitle tracks can be switched
  from the transport bar.
* **Hardware decoding** with VA-API (Intel / AMD), NVDEC (NVIDIA), Vulkan Video, D3D11VA (Windows) and VideoToolbox
  (macOS). This keeps scrubbing smooth even with 4K AV1/HEVC (see [Hardware decoding](#hardware-decoding)).
* **Timeline editing**:
  * Drag a marker to move a chapter. With **Snap to keyframes** on (`K`), dragged markers land exactly on a keyframe.
    Hold `Shift` while dragging to invert snapping for that drag.
  * Click or drag on the timeline to scrub (fast keyframe seeks while dragging, frame-exact on release).
  * Mouse wheel zooms around the cursor. `Shift`+wheel or middle-drag pans.
  * Right-click for *Add chapter here*, *Rename*, *Delete* and *Zoom to fit*.
  * Keyframes are drawn as ticks under the chapters. They are read from the container index (instant), or from a
    background scan of the file when there is no index.
* **Chapter list**: one card per chapter with start, end, duration and language. Double-click a title (or press
  `F2`) to rename it inline. Titles can use any script (日本語, Ελληνικά, …), and an empty title falls back to
  `Chapter NN`.
* **Existing chapters are loaded** from the source file with their titles and languages kept.
* **Undo / redo** for every chapter edit, plus an unsaved-changes prompt on open/close.
* **Export MKV**: remux via `mkvmerge` into a new file with all tracks, attachments and tags. Progress and Cancel
  are shown in the status bar, and partial output is removed if the export fails or is cancelled.
* **Save Chapters XML**: Matroska chapter XML (UTF-8, atomic write) that can be imported in MKVToolNix GUI
  (*Output → Chapters*) or used with `mkvmerge --chapters`.
* **Import Chapters XML**: replace the current chapters or merge with them.

## Controls

| Key | Action |
| --- | --- |
| `Space` | Play / pause |
| `←` / `→` | Previous / next frame |
| `↓` / `↑` | Previous / next keyframe |
| `Shift`+`←`/`→` | Back / forward 1 second |
| `Ctrl`+`←`/`→` | Back / forward 10 seconds |
| `Page Down` / `Page Up` | Previous / next chapter |
| `Home` / `End` | Start / end of the video |
| `C` or `Insert` | Add a chapter at the playhead |
| `Delete` | Delete the selected chapter |
| `F2` or `R` | Rename the selected chapter |
| `U` | Move the selected chapter to the playhead |
| `K` | Toggle *Snap to keyframes* |
| `Ctrl+Z` / `Ctrl+Shift+Z` or `Ctrl+Y` | Undo / redo |
| `Ctrl+O` | Open video |
| `Ctrl+I` | Import chapters XML |
| `Ctrl+S` | Save chapters XML |
| `Ctrl+E` | Export MKV with chapters |
| `M`, `9` / `0` | Mute, volume down / up |
| `F` or `F11`, `Esc` | Fullscreen, leave fullscreen |
| `Ctrl` + `+` / `-` / `0` | Zoom timeline in / out / fit |
| `F1` | Show the shortcut overview |

Mouse:
* Click a chapter card or a timeline segment to select it and jump there.
* Double-click the video to toggle fullscreen.

## Hardware decoding

Pick the mode under **Settings → Hardware Decoding**. The current decoder is shown in the status bar (`HW: vaapi`,
`HW: nvdec`, `SW decoding`, …), and the tooltip explains any fallback.

| Mode | Use it for |
| --- | --- |
| **Automatic** (default, `auto-safe`) | Picks the best working decoder for the GPU: VA-API on Intel/AMD, NVDEC on NVIDIA, D3D11VA on Windows, VideoToolbox on macOS. Falls back to software if needed. |
| **Automatic, copy-back** | Same, but frames are copied back to system memory. Use this if Automatic shows a black or corrupted picture. |
| **VA-API (Intel / AMD)** | Mesa's `radeonsi` / Intel `iHD` drivers. Zero-copy, the usual best choice on Linux with AMD or Intel. |
| **NVDEC (NVIDIA)** | NVIDIA's proprietary driver. |
| **Vulkan Video (AMD / Intel / NVIDIA)** | The Vulkan video decoding extensions (RADV, ANV, NVIDIA). No ROCm needed. Runs as copy-back because the video is drawn through OpenGL inside the Qt window. Needs a recent Mesa/driver; AV1/HEVC support depends on the GPU. |
| **Direct3D 11** (Windows) | Copy-back decoding for any GPU vendor on Windows. |
| **VideoToolbox** (macOS) | Apple's decoder. |
| **Off (software decoding)** | No GPU decoding. |

If a mode doesn't work on your system, the app falls back to software decoding and shows
`SW decoding (<mode> unavailable)`.

> **Note for AMD users:** ROCm plays no part in video decoding. On Linux, AMD video decoding runs through Mesa,
> using either VA-API or Vulkan Video, so both work without ROCm.

## Building

The build scripts install the dependencies (unless you pass `--skip-deps`), build in Release mode and run the unit
tests.

### Linux (Arch/CachyOS, Debian/Ubuntu, Fedora, openSUSE) and macOS

```bash
./build.sh
./chapter-editor                 # or: ./chapter-editor /path/to/video.mkv
```

To add a start-menu entry with an icon in KDE, GNOME, XFCE, …:

```bash
cmake --install build --prefix ~/.local
```

This installs `~/.local/bin/chapter-editor`, the `.desktop` file and the icon. Make sure `~/.local/bin` is on your
`PATH`, or use `--prefix /usr/local` with `sudo`.

### Windows 10 / 11 (MSYS2)

1. Install [MSYS2](https://www.msys2.org/).
2. Open the **MSYS2 CLANG64** terminal and go to the project folder.
3. Run `./build_win.sh`.

The script creates a self-contained `dist/` folder that holds `chapter-editor.exe`, the Qt runtime and all needed DLLs.
You can copy that folder anywhere and start the `.exe` from Explorer. For exporting, MKVToolNix must be installed.
Its default install location is found automatically, or you can put `mkvmerge.exe` / `mkvextract.exe` next to the
`.exe` or on `PATH`.

### Manual build

Requirements:
* C++17 compiler, CMake ≥ 3.16, pkg-config
* Qt 6.2+ (`Widgets`, `OpenGL`, `OpenGLWidgets`)
* libmpv development files
* FFmpeg development files (`libavformat`, `libavcodec`, `libavutil`), used for the keyframe index
* Runtime: MKVToolNix (`mkvmerge` for exporting MKV, `mkvextract` for loading existing chapter languages). Without
  it the app still plays files and can save/import XML.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The former terminal-only version is kept on the `old_version_only_cli` branch.

## Acknowledgements

* **[mpv (libmpv)](https://mpv.io/)**: playback, rendering and hardware decoding.
* **[FFmpeg](https://ffmpeg.org/)**: keyframe index.
* **[MKVToolNix](https://mkvtoolnix.download/)**: remuxing and chapter extraction.
* **[Qt](https://www.qt.io/)**: user interface.
* **[LosslessCut](https://github.com/mifi/lossless-cut)**: inspiration for the layout.

## License

This project is released under the MIT License. It dynamically links to Qt (LGPLv3), libmpv (LGPLv2.1+ / GPL
depending on the build) and FFmpeg (LGPLv2.1+ / GPL depending on the build). See [LICENSE](LICENSE).
