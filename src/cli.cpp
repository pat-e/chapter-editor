#include "cli.hpp"
#include "process.hpp"

#include <filesystem>
#include <iostream>
#include <system_error>

void printUsage(const char* argv0) {
    std::cout << "MKV Chapter Editor v" << kAppVersion << "\n\n"
              << "Usage:\n"
              << "  " << argv0 << " [options] <video_file>\n\n"
              << "Options:\n"
              << "  -o, --output <file>     Output MKV path (default: <video>_chaptered.mkv)\n"
              << "  -c, --chapters <file>   Chapters XML path (default: <video>_chapters.xml)\n"
              << "      --load-xml <file>   Auto-load & merge chapters from XML on startup\n"
              << "      --lang <code>       Default ISO 639-2 language code (default: eng)\n"
              << "      --overwrite         Overwrite existing XML / output MKV without asking\n"
              << "      --hwdec <mode>      Hardware decoding (default: auto-safe). Examples:\n"
              << "                            auto-safe, auto-copy-safe, vaapi (Intel/AMD),\n"
              << "                            nvdec (NVIDIA), vulkan (Vulkan Video, any GPU),\n"
              << "                            d3d11va (Windows), videotoolbox (macOS), no\n"
              << "  -h, --help              Show this help message and exit\n"
              << "  -v, --version           Show version and exit\n\n"
              << "Controls (in mpv window):\n"
              << "  SPACE                   Play / Pause\n"
              << "  LEFT / RIGHT            Step 1 frame (+Alt: 100, +Shift: 1000)\n"
              << "  UP / DOWN               Jump to next / previous keyframe (+Alt/Shift: ~100/1000)\n"
              << "  PGUP / PGDOWN           Jump to next / previous chapter\n"
              << "  C / INS                 Create chapter at current frame\n"
              << "  D / DEL                 Remove nearest chapter (within 0.5s)\n"
              << "  U                       Move nearest/active chapter to current frame\n"
              << "  R                       Rename nearest/active chapter title\n"
              << "  Z / Ctrl+Z              Undo last chapter edit\n"
              << "  Y / Ctrl+Y / Ctrl+Sh+Z  Redo chapter edit\n"
              << "  T / TAB                 Toggle chapter list overlay\n"
              << "  H / ?                   Toggle on-screen help\n"
              << "  ESC                     Close overlay / cancel pending confirmation\n"
              << "  F                       Toggle fullscreen\n"
              << "  M / 9 / 0               Mute / Volume down / Volume up\n"
              << "  [ / ] / Backspace       Playback speed down / up / reset (1.0x)\n"
              << "  S                       Save chapters XML\n"
              << "  L                       Load & merge chapters XML\n"
              << "  X                       Save XML & remux to output MKV (mkvmerge)\n"
              << "  P                       Patch chapters in-place in source MKV (mkvpropedit)\n"
              << "  Q                       Quit (prompts if unsaved edits exist)\n";
}

bool parseArgs(int argc, char* argv[], CliOptions& opts, std::string& errorMsg) {
    bool stopFlags = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (!stopFlags && arg == "--") {
            stopFlags = true;
            continue;
        }
        if (!stopFlags && (arg == "-h" || arg == "--help")) {
            opts.showHelp = true;
            return true;
        }
        if (!stopFlags && (arg == "-v" || arg == "--version")) {
            opts.showVersion = true;
            return true;
        }
        if (!stopFlags && (arg == "-o" || arg == "--output")) {
            if (i + 1 >= argc) {
                errorMsg = "Missing argument after " + arg;
                return false;
            }
            opts.outputMkv = argv[++i];
            continue;
        }
        if (!stopFlags && (arg == "-c" || arg == "--chapters")) {
            if (i + 1 >= argc) {
                errorMsg = "Missing argument after " + arg;
                return false;
            }
            opts.chaptersXml = argv[++i];
            opts.explicitChaptersXml = true;
            continue;
        }
        if (!stopFlags && arg == "--load-xml") {
            if (i + 1 >= argc) {
                errorMsg = "Missing argument after --load-xml";
                return false;
            }
            opts.loadXml = argv[++i];
            continue;
        }
        if (!stopFlags && arg == "--lang") {
            if (i + 1 >= argc) {
                errorMsg = "Missing argument after --lang";
                return false;
            }
            opts.defaultLang = argv[++i];
            if (opts.defaultLang.empty()) {
                errorMsg = "Language code cannot be empty.";
                return false;
            }
            continue;
        }
        if (!stopFlags && arg == "--hwdec") {
            if (i + 1 >= argc) {
                errorMsg = "Missing argument after --hwdec";
                return false;
            }
            opts.hwdec = argv[++i];
            if (opts.hwdec.empty()) {
                errorMsg = "Hardware decoding mode cannot be empty (use 'no' to disable it).";
                return false;
            }
            continue;
        }
        if (!stopFlags && arg == "--overwrite") {
            opts.overwrite = true;
            continue;
        }
        if (!stopFlags && !arg.empty() && arg[0] == '-') {
            errorMsg = "Unknown option: " + arg;
            return false;
        }
        if (!opts.inputFile.empty()) {
            errorMsg = "Unexpected extra positional argument: " + arg;
            return false;
        }
        opts.inputFile = arg;
    }

    if (opts.inputFile.empty()) {
        errorMsg = "Please specify a video file.";
        return false;
    }

    // Paths are UTF-8 throughout (also on Windows, see main()), so convert explicitly.
    std::filesystem::path inPath = pathFromUtf8(opts.inputFile);
    std::filesystem::path parent = inPath.parent_path();
    std::string stem = pathToUtf8(inPath.stem());
    if (stem.empty()) stem = "video";

    if (opts.outputMkv.empty()) {
        std::filesystem::path defOut = pathFromUtf8(stem + "_chaptered.mkv");
        opts.outputMkv = pathToUtf8(parent.empty() ? defOut : (parent / defOut));
    }
    if (opts.chaptersXml.empty()) {
        std::filesystem::path defXml = pathFromUtf8(stem + "_chapters.xml");
        opts.chaptersXml = pathToUtf8(parent.empty() ? defXml : (parent / defXml));
    }
    return true;
}

bool validateOutputPaths(const CliOptions& opts, std::string& errorMsg) {
    if (pathsReferToSameFile(opts.inputFile, opts.chaptersXml)) {
        errorMsg = "Chapters XML path must not be the input video itself: " + opts.chaptersXml;
        return false;
    }
    if (pathsReferToSameFile(opts.inputFile, opts.outputMkv)) {
        errorMsg = "Output MKV path must differ from the input video (use P to patch in-place): " +
                   opts.outputMkv;
        return false;
    }
    if (pathsReferToSameFile(opts.chaptersXml, opts.outputMkv)) {
        errorMsg = "Chapters XML and output MKV must be different files: " + opts.outputMkv;
        return false;
    }
    return true;
}
