#include "chapters.hpp"
#include "cli.hpp"
#include "process.hpp"

#include <mpv/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

constexpr double kRemoveToleranceSec = 0.5;
constexpr size_t kMaxTitleBytes = 200;

std::atomic<bool> g_interrupted{false};

extern "C" void handleSignal(int /*sig*/) {
    g_interrupted.store(true);
}

struct KeyBinding {
    const char* key;
    const char* cmd;
};

// Note: mpv normalizes Shift+<letter> to the uppercase letter, so "Ctrl+Shift+z" arrives as
// "Ctrl+Z". It must therefore map to redo (binding both would make the shortcut ambiguous).
constexpr KeyBinding kNormalBindings[] = {
    {"RIGHT", "frame-step"},
    {"LEFT", "frame-back-step"},
    {"UP", "script-message jump-keyframe 1"},
    {"DOWN", "script-message jump-keyframe -1"},
    {"Alt+RIGHT", "script-message jump-frames 100 exact"},
    {"Shift+RIGHT", "script-message jump-frames 1000 exact"},
    {"Alt+LEFT", "script-message jump-frames -100 exact"},
    {"Shift+LEFT", "script-message jump-frames -1000 exact"},
    {"Alt+UP", "script-message jump-frames 100 keyframes"},
    {"Shift+UP", "script-message jump-frames 1000 keyframes"},
    {"Alt+DOWN", "script-message jump-frames -100 keyframes"},
    {"Shift+DOWN", "script-message jump-frames -1000 keyframes"},
    {"SPACE", "cycle pause"},
    {"f", "cycle fullscreen"},
    {"F", "cycle fullscreen"},
    {"m", "cycle mute"},
    {"M", "cycle mute"},
    {"9", "add volume -5"},
    {"0", "add volume 5"},
    {"[", "multiply speed 0.9090909"},
    {"]", "multiply speed 1.1"},
    {"BS", "set speed 1.0"},
    {"c", "script-message add-chapter"},
    {"C", "script-message add-chapter"},
    {"INS", "script-message add-chapter"},
    {"d", "script-message remove-chapter"},
    {"D", "script-message remove-chapter"},
    {"DEL", "script-message remove-chapter"},
    {"u", "script-message move-chapter"},
    {"U", "script-message move-chapter"},
    {"r", "script-message rename-chapter"},
    {"R", "script-message rename-chapter"},
    {"z", "script-message undo"},
    {"Z", "script-message undo"},
    {"Ctrl+z", "script-message undo"},
    {"y", "script-message redo"},
    {"Y", "script-message redo"},
    {"Ctrl+y", "script-message redo"},
    {"Ctrl+Y", "script-message redo"},
    {"Ctrl+Z", "script-message redo"},  // = Ctrl+Shift+z
    {"PGUP", "script-message next-chapter"},
    {"PGDWN", "script-message prev-chapter"},
    {"s", "script-message save-chapters"},
    {"S", "script-message save-chapters"},
    {"l", "script-message load-chapters"},
    {"L", "script-message load-chapters"},
    {"x", "script-message export-and-remux"},
    {"X", "script-message export-and-remux"},
    {"p", "script-message patch-inplace"},
    {"P", "script-message patch-inplace"},
    {"t", "script-message toggle-list"},
    {"T", "script-message toggle-list"},
    {"TAB", "script-message toggle-list"},
    {"h", "script-message toggle-help"},
    {"H", "script-message toggle-help"},
    {"?", "script-message toggle-help"},
    {"q", "script-message quit-app"},
    {"Q", "script-message quit-app"},
    {"ESC", "script-message dismiss"},
    // Route the window close button through the unsaved-changes prompt.
    {"CLOSE_WIN", "script-message quit-app"},
};

constexpr const char* kNormalSection = "chapter-editor-normal";
constexpr const char* kRenameSection = "chapter-editor-rename";
constexpr const char* kRenameTextBinding = "chapter-editor-rename-text";

std::string buildNormalSectionContents() {
    std::string contents;
    for (const auto& kb : kNormalBindings) {
        contents += std::string(kb.key) + " " + kb.cmd + "\n";
    }
    return contents;
}

// Rename mode is an exclusive input section stacked on top of the normal one. ANY_UNICODE
// captures every printable key (any script/language, incl. dead keys and AltGr combos) and mpv
// delivers the produced text with the script-binding message, so no per-character table is needed.
std::string buildRenameSectionContents() {
    std::string contents = std::string("ANY_UNICODE script-binding ") + kRenameTextBinding + "\n";
    // Keypad keys are not unicode key codes, so map them explicitly.
    for (char d = '0'; d <= '9'; ++d) {
        contents += std::string("KP") + d + " script-message rename-insert " + d + "\n";
    }
    contents +=
        "KP_ADD script-message rename-insert +\n"
        "KP_SUBTRACT script-message rename-insert -\n"
        "KP_MULTIPLY script-message rename-insert *\n"
        "KP_DIVIDE script-message rename-insert /\n"
        "KP_DEC script-message rename-insert .\n"
        "BS script-message rename-backspace\n"
        "Ctrl+u script-message rename-clear\n"
        "ENTER script-message rename-commit\n"
        "KP_ENTER script-message rename-commit\n"
        "ESC script-message rename-cancel\n"
        "CLOSE_WIN script-message quit-app\n";
    return contents;
}

bool runMpvCommand(mpv_handle* ctx, std::initializer_list<const char*> args) {
    std::vector<const char*> argv(args);
    argv.push_back(nullptr);
    return mpv_command(ctx, argv.data()) >= 0;
}

bool installInputSections(mpv_handle* ctx) {
    const std::string normal = buildNormalSectionContents();
    const std::string rename = buildRenameSectionContents();
    return runMpvCommand(ctx, {"define-section", kNormalSection, normal.c_str(), "force"}) &&
           runMpvCommand(ctx, {"define-section", kRenameSection, rename.c_str(), "force"}) &&
           runMpvCommand(ctx, {"enable-section", kNormalSection}) &&
           runMpvCommand(ctx, {"disable-section", kRenameSection});
}

void setRenameInputActive(mpv_handle* ctx, bool active) {
    if (active) {
        runMpvCommand(ctx, {"enable-section", kRenameSection, "exclusive"});
    } else {
        runMpvCommand(ctx, {"disable-section", kRenameSection});
    }
}

// Appends typed text to the rename buffer, dropping control characters and respecting the size cap.
bool appendRenameText(std::string& buffer, const std::string& text) {
    std::string clean;
    for (char c : text) {
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) clean.push_back(c);
    }
    if (clean.empty() || buffer.size() + clean.size() > kMaxTitleBytes) {
        return false;
    }
    buffer += clean;
    return true;
}

void syncChaptersToMpv(mpv_handle* ctx, const ChapterManager& manager) {
    const auto& chapters = manager.chapters();
    mpv_node_list array{};
    array.num = static_cast<int>(chapters.size());
    array.keys = nullptr;

    std::vector<mpv_node> mapNodes(chapters.size());
    std::vector<mpv_node_list> mapLists(chapters.size());
    std::vector<mpv_node> titleNodes(chapters.size());
    std::vector<mpv_node> timeNodes(chapters.size());
    std::vector<std::string> titleStrs(chapters.size());
    std::vector<char*> mapKeys(chapters.size() * 2);
    std::vector<mpv_node> mapValues(chapters.size() * 2);

    for (size_t i = 0; i < chapters.size(); ++i) {
        titleStrs[i] = manager.displayTitle(i);

        titleNodes[i].format = MPV_FORMAT_STRING;
        titleNodes[i].u.string = const_cast<char*>(titleStrs[i].c_str());

        timeNodes[i].format = MPV_FORMAT_DOUBLE;
        timeNodes[i].u.double_ = chapters[i].time;

        size_t idx = i * 2;
        mapKeys[idx] = const_cast<char*>("title");
        mapKeys[idx + 1] = const_cast<char*>("time");

        mapValues[idx] = titleNodes[i];
        mapValues[idx + 1] = timeNodes[i];

        mapLists[i].num = 2;
        mapLists[i].keys = &mapKeys[idx];
        mapLists[i].values = &mapValues[idx];

        mapNodes[i].format = MPV_FORMAT_NODE_MAP;
        mapNodes[i].u.list = &mapLists[i];
    }

    array.values = mapNodes.empty() ? nullptr : mapNodes.data();

    mpv_node root{};
    root.format = MPV_FORMAT_NODE_ARRAY;
    root.u.list = &array;
    mpv_set_property(ctx, "chapter-list", MPV_FORMAT_NODE, &root);
}

enum class NotifyLevel {
    Info,
    Success,
    Warning,
    Error
};

struct Notification {
    bool active = false;
    NotifyLevel level = NotifyLevel::Info;
    std::string text;
    std::chrono::steady_clock::time_point expiresAt;
};

enum class ConfirmAction {
    None,
    Quit,
    OverwriteXml,
    OverwriteMkv,
    PatchInPlace
};

struct KeyframeSearch {
    bool active = false;
    int direction = 1;
    double originPos = 0.0;
    double duration = 0.0;
    double lastTarget = -1.0;
    size_t stepIndex = 0;
    static constexpr std::array<double, 6> kSteps = {0.5, 1.5, 3.5, 7.5, 15.5, 30.0};
};

struct RenameState {
    bool active = false;
    int targetIndex = -1;
    std::string buffer;
};

enum class JobKind {
    Remux,
    Patch
};

struct JobCompletion {
    JobKind kind = JobKind::Remux;
    ProcessResult proc;
    std::string outputTarget;
    bool zeroChapters = false;
    std::filesystem::path tempXmlToClean;
    uint64_t chapterRevision = 0;  // Chapter state the job wrote.
    std::string diagnostic;        // Last "Error:"/"Warning:" line printed by the tool.
    std::string lastOutputLine;    // Fallback when the tool's messages are localized.
};

bool startsWithNoCase(const std::string& s, const char* prefix) {
    size_t i = 0;
    for (; prefix[i] != '\0'; ++i) {
        if (i >= s.size() ||
            std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

class AsyncJob {
public:
    ~AsyncJob() { joinIfDoneOrWait(); }

    bool isRunning() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return running_;
    }

    JobKind activeKind() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return activeKind_;
    }

    // Asks the running tool to stop (it is terminated); the completion reports `cancelled`.
    void cancel() { cancel_.store(true); }

    // Last progress percentage reported by the tool, or -1 if none yet.
    int progressPercent() const { return progress_.load(); }

    bool start(mpv_handle* ctx,
               JobKind kind,
               std::vector<std::string> cmdArgs,
               std::string outputTarget,
               bool zeroChapters,
               uint64_t chapterRevision,
               std::filesystem::path tempXmlToClean = {}) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (running_) return false;
        if (worker_.joinable()) {
            worker_.join();
        }
        running_ = true;
        finishedReady_ = false;
        activeKind_ = kind;
        progress_.store(-1);
        cancel_.store(false);

        worker_ = std::thread([this, ctx, kind, args = std::move(cmdArgs),
                               target = std::move(outputTarget), zeroChapters, chapterRevision,
                               tmpXml = std::move(tempXmlToClean)]() {
            std::string diagnostic;
            std::string lastLine;
            bool progressLineOpen = false;
            // Mirror the tool's output to the terminal while remembering progress and errors.
            auto onLine = [&](const std::string& line, bool /*endedWithCR*/) {
                int pct = 0;
                if (parseProgressPercent(line, pct)) {
                    if (pct != progress_.load()) {
                        progress_.store(pct);
                        std::cout << "\r" << line << std::flush;
                        progressLineOpen = true;
                    }
                    return;
                }
                if (progressLineOpen) {
                    std::cout << "\n";
                    progressLineOpen = false;
                }
                std::cout << line << "\n";
                lastLine = line;
                if (startsWithNoCase(line, "error") || startsWithNoCase(line, "warning")) {
                    diagnostic = line;
                }
            };
            ProcessResult res = runProcess(args, false, onLine, &cancel_);
            if (progressLineOpen) std::cout << "\n";
            std::cout.flush();
            {
                std::lock_guard<std::mutex> doneLock(mutex_);
                completion_.kind = kind;
                completion_.proc = res;
                completion_.outputTarget = target;
                completion_.zeroChapters = zeroChapters;
                completion_.tempXmlToClean = tmpXml;
                completion_.chapterRevision = chapterRevision;
                completion_.diagnostic = diagnostic;
                completion_.lastOutputLine = lastLine;
                running_ = false;
                finishedReady_ = true;
            }
            if (ctx) {
                mpv_wakeup(ctx);
            }
        });
        return true;
    }

    bool checkFinished(JobCompletion& out) {
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (finishedReady_) {
                out = std::move(completion_);
                finishedReady_ = false;
                ready = true;
            }
        }
        if (ready && worker_.joinable()) {
            worker_.join();
        }
        return ready;
    }

    void joinIfDoneOrWait() {
        if (worker_.joinable()) {
            worker_.join();
        }
    }

private:
    mutable std::mutex mutex_;
    std::thread worker_;
    bool running_ = false;
    bool finishedReady_ = false;
    JobKind activeKind_ = JobKind::Remux;
    JobCompletion completion_;
    std::atomic<int> progress_{-1};
    std::atomic<bool> cancel_{false};
};

std::string assColorWrap(const char* bgrHex, const std::string& safeEscapedText) {
    return std::string("${osd-ass-cc/0}{\\\\c&H") + bgrHex + "&}${osd-ass-cc/1}" +
           safeEscapedText + "${osd-ass-cc/0}{\\\\r}${osd-ass-cc/1}";
}

const char* notifyColorHex(NotifyLevel lvl) {
    switch (lvl) {
        case NotifyLevel::Success: return "66EE66";
        case NotifyLevel::Warning: return "44CCFF";
        case NotifyLevel::Error:   return "5555FF";
        case NotifyLevel::Info:
        default:                   return "FFDD66";
    }
}

// File name part of a UTF-8 path, as UTF-8.
std::string fileNameOf(const std::string& utf8Path) {
    return pathToUtf8(pathFromUtf8(utf8Path).filename());
}

bool hasMatroskaExtension(const std::string& pathStr) {
    std::string ext = pathToUtf8(pathFromUtf8(pathStr).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext == ".mkv" || ext == ".mka" || ext == ".mks" || ext == ".mk3d";
}

bool getCurrentTimePos(mpv_handle* ctx, double& outPos) {
    double pos = 0.0;
    if (mpv_get_property(ctx, "time-pos", MPV_FORMAT_DOUBLE, &pos) >= 0 && std::isfinite(pos)) {
        outPos = std::max(0.0, pos);
        return true;
    }
    return false;
}

std::string buildOsdMessage(const ChapterManager& manager,
                            int activeMpvChapter,
                            bool unsavedChanges,
                            bool isMuted,
                            double speed,
                            const AsyncJob& job,
                            const Notification& notify,
                            ConfirmAction confirmAction,
                            const std::string& confirmTarget,
                            const RenameState& renameState,
                            bool showHelp,
                            bool showList) {
    std::ostringstream osd;
    osd << "Frame: ${estimated-frame-number} / ${estimated-frame-count}\\n"
        << "Time:  ${playback-time} / ${duration}\\n";

    // Chapter summary + status badges.
    const size_t totalChapters = manager.chapters().size();
    osd << "Chapters: " << totalChapters << (unsavedChanges ? " (unsaved*)" : "");
    if (activeMpvChapter >= 0 && static_cast<size_t>(activeMpvChapter) < totalChapters) {
        osd << "  |  Current: #" << (activeMpvChapter + 1) << " \""
            << escapeMpvOsdText(manager.displayTitle(static_cast<size_t>(activeMpvChapter))) << "\"";
    }
    if (isMuted) {
        osd << "  |  " << assColorWrap("44CCFF", "[MUTED]");
    }
    if (std::abs(speed - 1.0) > 0.01) {
        char spdBuf[32];
        std::snprintf(spdBuf, sizeof(spdBuf), "[%.2fx]", speed);
        osd << "  |  " << assColorWrap("FFDD66", spdBuf);
    }
    if (job.isRunning()) {
        std::string badge = (job.activeKind() == JobKind::Patch) ? "[Patching" : "[Remuxing";
        const int pct = job.progressPercent();
        badge += (pct >= 0) ? (" " + std::to_string(pct) + "%]") : "...]";
        osd << "  |  " << assColorWrap("44CCFF", badge);
    }

    if (notify.active) {
        osd << "\\n" << assColorWrap(notifyColorHex(notify.level), escapeMpvOsdText(notify.text));
    }

    if (renameState.active) {
        osd << "\\n\\n"
            << assColorWrap("FFDD66", "Rename Chapter #" + std::to_string(renameState.targetIndex + 1) + ":")
            << "\\n> " << escapeMpvOsdText(renameState.buffer) << "_"
            << "\\n[ENTER] Save  |  [ESC] Cancel  |  [Ctrl+U] Clear (auto-name)";
        return osd.str();
    }

    if (confirmAction != ConfirmAction::None) {
        std::string warning;
        switch (confirmAction) {
            case ConfirmAction::Quit:
                warning = "WARNING: Unsaved edits! Press Q (or close the window) again to quit, "
                          "S/X/P to save, ESC to stay.";
                break;
            case ConfirmAction::OverwriteXml:
                warning = "WARNING: " + confirmTarget + " already exists! Press S again to overwrite.";
                break;
            case ConfirmAction::OverwriteMkv:
                warning = "WARNING: " + confirmTarget + " already exists! Press X again to overwrite.";
                break;
            case ConfirmAction::PatchInPlace:
                warning = "WARNING: Modify source file IN-PLACE via mkvpropedit? Press P again to confirm.";
                break;
            case ConfirmAction::None:
                break;
        }
        osd << "\\n\\n" << assColorWrap("5555FF", escapeMpvOsdText(warning));
        return osd.str();
    }

    if (showHelp) {
        osd << "\\n\\nMKV Chapter Editor Help\\n"
            << "[H]/[?]     Toggle Help    | [T]/[TAB] Chapter List\\n"
            << "[SPACE]     Play / Pause   | [F]       Fullscreen\\n"
            << "[LEFT/RIGHT] Step 1 Frame  (+Alt: 100 | +Shift: 1000)\\n"
            << "[UP/DOWN]   Next/Prev Keyframe (+Alt/Shift: ~100/1000)\\n"
            << "[PGUP/PGDN] Next / Prev Chapter\\n"
            << "[C]/[INS]   Create Chapter | [D]/[DEL] Remove (0.5s)\\n"
            << "[U]         Move Chapter   | [R]       Rename Chapter\\n"
            << "[Z]/[Y]     Undo / Redo    | [M]/[9/0] Mute / Volume\\n"
            << "[[ / ] / BS] Speed -/+/1x  | [L]       Load XML\\n"
            << "[S]         Save XML       | [X]       Save & Remux MKV\\n"
            << "[P]         Patch In-Place | [Q]       Quit\n"
            << "[ESC]       Close overlay / cancel prompt";
        return osd.str();
    }

    if (showList) {
        osd << "\\n\\nChapter List (" << totalChapters << "):\\n";
        if (totalChapters == 0) {
            osd << "  (no chapters yet - press C or INS to add)";
        } else {
            constexpr size_t kMaxVisible = 15;
            size_t startIdx = 0;
            if (totalChapters > kMaxVisible && activeMpvChapter > 0) {
                size_t half = kMaxVisible / 2;
                size_t active = static_cast<size_t>(activeMpvChapter);
                if (active > half) {
                    startIdx = std::min(active - half, totalChapters - kMaxVisible);
                }
            }
            size_t endIdx = std::min(totalChapters, startIdx + kMaxVisible);
            if (startIdx > 0) {
                osd << "  ... (" << startIdx << " earlier)\\n";
            }
            for (size_t i = startIdx; i < endIdx; ++i) {
                bool isCurrent = (static_cast<int>(i) == activeMpvChapter);
                std::ostringstream line;
                line << (isCurrent ? "> " : "  ")
                     << "#" << (i + 1) << "  "
                     << formatTimeDisplay(manager.chapters()[i].time) << "  "
                     << manager.displayTitle(i);
                std::string escapedLine = escapeMpvOsdText(line.str());
                if (isCurrent) {
                    osd << assColorWrap("FFDD66", escapedLine);
                } else {
                    osd << escapedLine;
                }
                if (i + 1 < endIdx) osd << "\\n";
            }
            if (endIdx < totalChapters) {
                osd << "\\n  ... (" << (totalChapters - endIdx) << " more)";
            }
        }
        return osd.str();
    }

    osd << "\\n\\nPress 'h' for help  |  't' for chapter list";
    return osd.str();
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // The narrow argv uses the ANSI code page and mangles non-ASCII file names; rebuild it as UTF-8
    // from the wide command line. Console output is switched to UTF-8 to match.
    std::vector<std::string> utf8Args;
    std::vector<char*> utf8Argv;
    {
        int wargc = 0;
        if (LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
            for (int i = 0; i < wargc; ++i) {
                const int len = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
                std::string arg(len > 0 ? static_cast<size_t>(len - 1) : 0, '\0');
                if (len > 1) WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, arg.data(), len, nullptr, nullptr);
                utf8Args.push_back(std::move(arg));
            }
            LocalFree(wargv);
            for (std::string& a : utf8Args) utf8Argv.push_back(a.data());
            utf8Argv.push_back(nullptr);
            argc = wargc;
            argv = utf8Argv.data();
        }
    }
    SetConsoleOutputCP(CP_UTF8);
#endif
    CliOptions opts;
    std::string argError;
    if (!parseArgs(argc, argv, opts, argError)) {
        std::cerr << "Error: " << argError << "\n\n";
        printUsage(argv[0]);
        return 1;
    }
    if (opts.showHelp) {
        printUsage(argv[0]);
        return 0;
    }
    if (opts.showVersion) {
        std::cout << "MKV Chapter Editor " << kAppVersion << "\n";
        return 0;
    }
    if (!validateOutputPaths(opts, argError)) {
        std::cerr << "Error: " << argError << "\n";
        return 1;
    }

    std::error_code fsEc;
    const std::filesystem::path inPath = pathFromUtf8(opts.inputFile);
    if (!std::filesystem::exists(inPath, fsEc)) {
        std::cerr << "Error: File does not exist: " << opts.inputFile << "\n";
        return 1;
    }
    if (std::filesystem::is_directory(inPath, fsEc)) {
        std::cerr << "Error: Input path is a directory, not a video file: " << opts.inputFile << "\n";
        return 1;
    }
    if (!std::filesystem::is_regular_file(inPath, fsEc)) {
        std::cerr << "Error: Input path is not a regular file: " << opts.inputFile << "\n";
        return 1;
    }
    {
        std::ifstream fileCheck(inPath, std::ios::binary);
        if (!fileCheck.good()) {
            std::cerr << "Error: Could not read file: " << opts.inputFile << "\n";
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    const std::optional<std::string> mkvmergeExec = findToolExecutable("mkvmerge");
    const std::optional<std::string> mkvpropeditExec = findToolExecutable("mkvpropedit");
    const std::optional<std::string> mkvextractExec = findToolExecutable("mkvextract");
    if (!mkvmergeExec) {
        std::cerr << "Warning: 'mkvmerge' not found in executable directory or PATH.\n"
                  << "  Editing and XML export (S) will work, but remuxing (X) is unavailable.\n";
    }
    if (!mkvpropeditExec) {
        std::cerr << "Info: 'mkvpropedit' not found; in-place chapter patching (P) is unavailable.\n";
    }

    mpv_handle* ctx = mpv_create();
    if (!ctx) {
        std::cerr << "Fatal: Failed to create mpv context.\n";
        return 1;
    }

    mpv_set_option_string(ctx, "input-default-bindings", "no");
    mpv_set_option_string(ctx, "input-vo-keyboard", "yes");
    mpv_set_option_string(ctx, "pause", "yes");
    mpv_set_option_string(ctx, "sid", "no");
    mpv_set_option_string(ctx, "osd-level", "3");
    mpv_set_option_string(ctx, "osd-font-size", "24");
    mpv_set_option_string(ctx, "osd-align-x", "left");
    mpv_set_option_string(ctx, "osd-align-y", "top");
    mpv_set_option_string(ctx, "osd-margin-x", "10");
    mpv_set_option_string(ctx, "osd-margin-y", "10");
    mpv_set_option_string(ctx, "keep-open", "yes");
    mpv_set_option_string(ctx, "hwdec", opts.hwdec.c_str());

    if (mpv_initialize(ctx) < 0) {
        std::cerr << "Fatal: mpv initialization failed.\n";
        mpv_terminate_destroy(ctx);
        return 1;
    }

    if (!installInputSections(ctx)) {
        std::cerr << "Fatal: Could not install mpv key bindings.\n";
        mpv_terminate_destroy(ctx);
        return 1;
    }

    mpv_observe_property(ctx, 1, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(ctx, 2, "mute", MPV_FORMAT_FLAG);
    mpv_observe_property(ctx, 3, "speed", MPV_FORMAT_DOUBLE);
    mpv_observe_property(ctx, 4, "chapter", MPV_FORMAT_INT64);
    mpv_observe_property(ctx, 5, "volume", MPV_FORMAT_DOUBLE);

    std::cout << "MKV Chapter Editor v" << kAppVersion << " | Loading: " << opts.inputFile << "\n"
              << "XML target: " << opts.chaptersXml << "\n"
              << "MKV target: " << opts.outputMkv << "\n"
              << "Press 'H' in the video window for full controls.\n";

    const char* loadCmd[] = {"loadfile", opts.inputFile.c_str(), nullptr};
    mpv_command(ctx, loadCmd);

    ChapterManager manager;
    AsyncJob job;
    Notification notify;
    KeyframeSearch kfSearch;
    RenameState renameState;

    bool running = true;
    int exitCode = 0;
    bool initialLoadCompleted = false;
    bool fileLoaded = false;
    bool showHelp = false;
    bool showList = false;
    // Chapter revision last written to the XML / an MKV; differs from manager.revision() when unsaved.
    uint64_t savedRevision = manager.revision();
    ConfirmAction confirmAction = ConfirmAction::None;
    std::string confirmTarget;  // Quoted file name(s) shown in the overwrite prompt.
    bool xmlOwnedBySession = false;
    bool mkvOwnedBySession = false;

    bool isPaused = true;
    bool isMuted = false;
    double playbackSpeed = 1.0;
    int activeMpvChapter = -1;
    std::optional<double> lastVolume;  // Unset until mpv reports the initial volume.
    int shownJobProgress = -1;
    bool osdDirty = true;

    auto lastProgressPing = std::chrono::steady_clock::now() - std::chrono::seconds(1);

    auto setNotify = [&](NotifyLevel level, const std::string& text) {
        notify.active = true;
        notify.level = level;
        notify.text = text;
        notify.expiresAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(3500);
        osdDirty = true;
    };

    auto hasUnsavedChanges = [&]() { return manager.revision() != savedRevision; };

    auto quoteFileName = [](const std::string& path) {
        return "'" + fileNameOf(path) + "'";
    };

    auto resolveChapterTargetIndex = [&](double timeSec) -> int {
        int idx = manager.findNearestChapterIndex(timeSec, kRemoveToleranceSec);
        if (idx >= 0) return idx;
        return manager.findActiveChapterIndex(timeSec);
    };

    auto performSaveXml = [&](bool notifyOnSuccess) -> bool {
        if (manager.chapters().empty()) {
            setNotify(NotifyLevel::Warning, "No chapters present. Nothing to save.");
            return false;
        }
        std::string err;
        if (!exportXML(manager.chapters(), opts.chaptersXml, opts.defaultLang, err)) {
            std::cerr << "Error: " << err << "\n";
            setNotify(NotifyLevel::Error, err);
            return false;
        }
        xmlOwnedBySession = true;
        savedRevision = manager.revision();
        std::cout << "Saved " << manager.chapters().size() << " chapter(s) to " << opts.chaptersXml << "\n";
        if (notifyOnSuccess) {
            setNotify(NotifyLevel::Success,
                      "Saved " + std::to_string(manager.chapters().size()) + " chapters to " +
                          fileNameOf(opts.chaptersXml));
        }
        return true;
    };

    auto handleJobResult = [&](const JobCompletion& done) {
        if (!done.tempXmlToClean.empty()) {
            std::error_code ec;
            std::filesystem::remove(done.tempXmlToClean, ec);
        }

        const char* opName = (done.kind == JobKind::Patch) ? "In-place patch" : "Remux";
        const bool failed = !done.proc.launched || done.proc.cancelled || done.proc.exitCode > 1;
        if (failed && done.kind == JobKind::Remux) {
            // Never leave a truncated MKV behind (the output is never the input, see validateOutputPaths).
            std::error_code ec;
            if (std::filesystem::remove(pathFromUtf8(done.outputTarget), ec)) {
                std::cerr << "Removed incomplete output " << done.outputTarget << "\n";
            }
        }
        if (done.proc.cancelled) {
            std::cerr << opName << " cancelled.\n";
            setNotify(NotifyLevel::Warning, std::string(opName) + " cancelled.");
            return;
        }
        if (!done.proc.launched) {
            std::cerr << "Error: Failed to launch MKVToolNix tool for " << opName << ".\n";
            setNotify(NotifyLevel::Error, std::string(opName) + " failed: could not launch executable.");
            return;
        }

        const bool succeeded = (done.proc.exitCode == 0 || done.proc.exitCode == 1);
        if (succeeded) {
            // Only mark clean if nothing was edited while the job ran.
            if (done.chapterRevision == manager.revision()) {
                savedRevision = done.chapterRevision;
            }
            if (done.kind == JobKind::Remux) {
                mkvOwnedBySession = true;
            }
        }

        if (done.proc.exitCode == 0) {
            std::cout << "SUCCESS: " << opName << " completed (" << done.outputTarget << ")\n";
            std::string msg = std::string(opName) + " complete";
            if (done.zeroChapters) msg += " (0 chapters)";
            msg += ": " + fileNameOf(done.outputTarget);
            setNotify(NotifyLevel::Success, msg);
        } else if (done.proc.exitCode == 1) {
            // mkvmerge and mkvpropedit use exit code 1 for success with warnings.
            std::cout << "WARNING: " << opName << " finished with warnings (exit code 1).\n";
            setNotify(NotifyLevel::Warning,
                      std::string(opName) + " finished with warnings: " +
                          (done.diagnostic.empty() ? "check terminal." : done.diagnostic));
        } else {
            std::cerr << "Error: " << opName << " failed with exit code " << done.proc.exitCode << ".\n";
            const std::string& detail = !done.diagnostic.empty() ? done.diagnostic : done.lastOutputLine;
            setNotify(NotifyLevel::Error,
                      std::string(opName) + " failed (exit code " + std::to_string(done.proc.exitCode) + ")" +
                          (detail.empty() ? "." : ": " + detail));
        }
    };

    while (running && !g_interrupted.load()) {
        const auto now = std::chrono::steady_clock::now();

        if (notify.active && now >= notify.expiresAt) {
            notify.active = false;
            osdDirty = true;
        }

        JobCompletion done;
        if (job.checkFinished(done)) {
            handleJobResult(done);
            osdDirty = true;
        }

        if (job.isRunning() && job.progressPercent() != shownJobProgress) {
            shownJobProgress = job.progressPercent();
            osdDirty = true;
        }

        if (osdDirty) {
            std::string msg = buildOsdMessage(manager,
                                              activeMpvChapter,
                                              hasUnsavedChanges(),
                                              isMuted,
                                              playbackSpeed,
                                              job,
                                              notify,
                                              confirmAction,
                                              confirmTarget,
                                              renameState,
                                              showHelp,
                                              showList);
            mpv_set_property_string(ctx, "osd-status-msg", msg.c_str());
            osdDirty = false;
        }

        if (fileLoaded && now - lastProgressPing >= std::chrono::milliseconds(450)) {
            const char* progCmd[] = {"show-progress", nullptr};
            mpv_command(ctx, progCmd);
            lastProgressPing = now;
        }

        double waitSec = 0.45;
        if (notify.active) {
            double rem = std::chrono::duration<double>(notify.expiresAt - now).count();
            waitSec = std::clamp(rem, 0.05, 0.25);
        } else if (job.isRunning()) {
            waitSec = 0.25;
        }

        mpv_event* event = mpv_wait_event(ctx, waitSec);

        if (event->event_id == MPV_EVENT_SHUTDOWN) {
            running = false;
        } else if (event->event_id == MPV_EVENT_END_FILE) {
            auto* ef = static_cast<mpv_event_end_file*>(event->data);
            if (ef && ef->reason == MPV_END_FILE_REASON_ERROR) {
                std::cerr << "Error loading/playing '" << opts.inputFile << "': "
                          << mpv_error_string(ef->error) << "\n";
                if (!initialLoadCompleted) {
                    exitCode = 1;
                    running = false;
                } else {
                    setNotify(NotifyLevel::Error,
                              std::string("Playback error: ") + mpv_error_string(ef->error));
                }
            }
        } else if (event->event_id == MPV_EVENT_FILE_LOADED) {
            initialLoadCompleted = true;
            fileLoaded = true;
            osdDirty = true;

            std::vector<Chapter> loaded;
            // mkvextract keeps the chapter languages (mpv only exposes times and titles), so an
            // export does not silently replace them with --lang.
            bool loadedViaMkvextract = false;
            if (mkvextractExec && hasMatroskaExtension(opts.inputFile)) {
                const std::filesystem::path tmp = makeTempFilePath("chapter_editor_extract_", ".xml");
                const ProcessResult res =
                    runProcess({*mkvextractExec, opts.inputFile, "chapters", pathToUtf8(tmp)}, true);
                std::error_code ec;
                if (res.launched && res.exitCode <= 1) {
                    if (std::filesystem::exists(tmp, ec) && std::filesystem::file_size(tmp, ec) > 0) {
                        int xmlCount = 0;
                        std::string err;
                        loadedViaMkvextract = loadXML(loaded, pathToUtf8(tmp), xmlCount, err);
                        if (!loadedViaMkvextract) loaded.clear();
                    } else {
                        loadedViaMkvextract = true;  // The file has no chapters.
                    }
                }
                std::filesystem::remove(tmp, ec);
            }
            double count = 0;
            if (!loadedViaMkvextract && mpv_get_property(ctx, "chapter-list/count", MPV_FORMAT_DOUBLE, &count) >= 0) {
                int n = static_cast<int>(count);
                for (int i = 0; i < n; ++i) {
                    std::string timeProp = "chapter-list/" + std::to_string(i) + "/time";
                    std::string titleProp = "chapter-list/" + std::to_string(i) + "/title";
                    double timeSec = 0.0;
                    if (mpv_get_property(ctx, timeProp.c_str(), MPV_FORMAT_DOUBLE, &timeSec) >= 0) {
                        char* titleStr = mpv_get_property_string(ctx, titleProp.c_str());
                        std::string title = titleStr ? titleStr : "";
                        if (titleStr) mpv_free(titleStr);
                        if (isGenericChapterTitle(title)) title.clear();
                        loaded.push_back({timeSec, title, ""});
                    }
                }
            }

            if (!loaded.empty()) {
                manager.replaceAll(std::move(loaded), false);
                savedRevision = manager.revision();
                std::cout << "Auto-loaded " << manager.chapters().size()
                          << " existing chapter(s) from source video.\n";
            }

            if (!opts.loadXml.empty()) {
                int xmlCount = 0;
                std::string err;
                if (manager.mergeFromXML(opts.loadXml, xmlCount, err)) {
                    std::cout << "Loaded " << xmlCount << " chapter(s) from " << opts.loadXml << "\n";
                    if (xmlCount > 0) {
                        setNotify(NotifyLevel::Info,
                                  "Loaded " + std::to_string(xmlCount) + " chapters from XML");
                    }
                } else {
                    std::cerr << "Warning: " << err << "\n";
                    setNotify(NotifyLevel::Warning, err);
                }
            }

            syncChaptersToMpv(ctx, manager);
            double pos = 0.0;
            if (getCurrentTimePos(ctx, pos)) {
                activeMpvChapter = manager.findActiveChapterIndex(pos);
            }
        } else if (event->event_id == MPV_EVENT_SEEK) {
            if (!kfSearch.active && confirmAction != ConfirmAction::None) {
                confirmAction = ConfirmAction::None;
                osdDirty = true;
            }
        } else if (event->event_id == MPV_EVENT_PLAYBACK_RESTART) {
            double pos = 0.0;
            if (getCurrentTimePos(ctx, pos)) {
                if (kfSearch.active) {
                    bool moved = (kfSearch.direction > 0)
                                     ? (pos > kfSearch.originPos + 0.02)
                                     : (pos < kfSearch.originPos - 0.02);
                    bool hitBoundary = (kfSearch.direction < 0 && kfSearch.lastTarget <= 0.001) ||
                                       (kfSearch.direction > 0 && kfSearch.duration > 0.0 &&
                                        kfSearch.lastTarget >= kfSearch.duration - 0.01);
                    if (moved || hitBoundary || kfSearch.stepIndex + 1 >= KeyframeSearch::kSteps.size()) {
                        kfSearch.active = false;
                    } else {
                        ++kfSearch.stepIndex;
                        double target = kfSearch.originPos +
                                        kfSearch.direction * KeyframeSearch::kSteps[kfSearch.stepIndex];
                        target = std::max(0.0, target);
                        if (kfSearch.duration > 0.0) {
                            target = std::min(target, kfSearch.duration);
                        }
                        kfSearch.lastTarget = target;
                        std::string targetStr = std::to_string(target);
                        const char* seekArgs[] = {"seek", targetStr.c_str(), "absolute", "keyframes", nullptr};
                        mpv_command(ctx, seekArgs);
                    }
                }
                int idx = manager.findActiveChapterIndex(pos);
                if (idx != activeMpvChapter) {
                    activeMpvChapter = idx;
                }
            }
            osdDirty = true;
        } else if (event->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto* prop = static_cast<mpv_event_property*>(event->data);
            if (prop && prop->format != MPV_FORMAT_NONE && prop->data != nullptr) {
                std::string name = prop->name ? prop->name : "";
                if (name == "pause" && prop->format == MPV_FORMAT_FLAG) {
                    bool nextPaused = (*static_cast<int*>(prop->data) != 0);
                    if (nextPaused != isPaused) {
                        isPaused = nextPaused;
                        if (confirmAction != ConfirmAction::None) {
                            confirmAction = ConfirmAction::None;
                        }
                        osdDirty = true;
                    }
                } else if (name == "mute" && prop->format == MPV_FORMAT_FLAG) {
                    isMuted = (*static_cast<int*>(prop->data) != 0);
                    osdDirty = true;
                } else if (name == "speed" && prop->format == MPV_FORMAT_DOUBLE) {
                    playbackSpeed = *static_cast<double*>(prop->data);
                    osdDirty = true;
                } else if (name == "chapter" && prop->format == MPV_FORMAT_INT64) {
                    activeMpvChapter = static_cast<int>(*static_cast<int64_t*>(prop->data));
                    osdDirty = true;
                } else if (name == "volume" && prop->format == MPV_FORMAT_DOUBLE) {
                    // mpv reports the initial value right after observing; only toast real changes.
                    double vol = *static_cast<double*>(prop->data);
                    if (lastVolume && std::abs(*lastVolume - vol) > 0.01) {
                        char vbuf[48];
                        std::snprintf(vbuf, sizeof(vbuf), "Volume: %.0f%%", vol);
                        setNotify(NotifyLevel::Info, vbuf);
                    }
                    lastVolume = vol;
                }
            }
        } else if (event->event_id == MPV_EVENT_CLIENT_MESSAGE) {
            auto* msg = static_cast<mpv_event_client_message*>(event->data);
            if (!msg || msg->num_args <= 0) continue;

            std::string action = msg->args[0];

            // Handle in-window rename input messages first.
            if (renameState.active) {
                if (action == "key-binding" && msg->num_args >= 5 &&
                    std::string(msg->args[1]) == kRenameTextBinding) {
                    // args: key-binding <name> <state> <key-name> <key-text> ...; ignore key-up events.
                    if (msg->args[2][0] != 'u' && appendRenameText(renameState.buffer, msg->args[4])) {
                        osdDirty = true;
                    }
                } else if (action == "rename-insert" && msg->num_args >= 2) {
                    if (appendRenameText(renameState.buffer, msg->args[1])) {
                        osdDirty = true;
                    }
                } else if (action == "rename-backspace") {
                    popLastUtf8Codepoint(renameState.buffer);
                    osdDirty = true;
                } else if (action == "rename-clear") {
                    renameState.buffer.clear();
                    osdDirty = true;
                } else if (action == "rename-commit") {
                    if (manager.renameChapter(renameState.targetIndex, renameState.buffer)) {
                        syncChaptersToMpv(ctx, manager);
                        std::string finalTitle = manager.displayTitle(static_cast<size_t>(renameState.targetIndex));
                        std::cout << "Renamed chapter #" << (renameState.targetIndex + 1)
                                  << " to \"" << finalTitle << "\"\n";
                        setNotify(NotifyLevel::Success, "Renamed: \"" + finalTitle + "\"");
                    } else {
                        setNotify(NotifyLevel::Info, "Title unchanged.");
                    }
                    renameState.active = false;
                    setRenameInputActive(ctx, false);
                    osdDirty = true;
                } else if (action == "rename-cancel" || action == "quit-app") {
                    renameState.active = false;
                    setRenameInputActive(ctx, false);
                    setNotify(NotifyLevel::Info, "Rename cancelled.");
                    osdDirty = true;
                }
                // A window-close request falls through to the normal quit handling below.
                if (action != "quit-app") continue;
            }

            if (action != "jump-keyframe") {
                kfSearch.active = false;
            }

            // Clear pending confirmations if user triggers any unrelated action.
            if (action != "quit-app" && confirmAction == ConfirmAction::Quit) {
                confirmAction = ConfirmAction::None;
                osdDirty = true;
            } else if (action != "save-chapters" && confirmAction == ConfirmAction::OverwriteXml) {
                confirmAction = ConfirmAction::None;
                osdDirty = true;
            } else if (action != "export-and-remux" && confirmAction == ConfirmAction::OverwriteMkv) {
                confirmAction = ConfirmAction::None;
                osdDirty = true;
            } else if (action != "patch-inplace" && confirmAction == ConfirmAction::PatchInPlace) {
                confirmAction = ConfirmAction::None;
                osdDirty = true;
            }

            if (action == "dismiss") {
                if (confirmAction != ConfirmAction::None || showHelp || showList) {
                    confirmAction = ConfirmAction::None;
                    showHelp = false;
                    showList = false;
                    osdDirty = true;
                }
            } else if (action == "toggle-help") {
                showHelp = !showHelp;
                if (showHelp) showList = false;
                osdDirty = true;
            } else if (action == "toggle-list") {
                showList = !showList;
                if (showList) showHelp = false;
                osdDirty = true;
            } else if (action == "jump-keyframe" && msg->num_args >= 2) {
                int dir = (std::atoi(msg->args[1]) >= 0) ? 1 : -1;
                double pos = 0.0;
                if (!getCurrentTimePos(ctx, pos)) {
                    setNotify(NotifyLevel::Warning, "Video position not ready yet.");
                    continue;
                }
                double dur = 0.0;
                mpv_get_property(ctx, "duration", MPV_FORMAT_DOUBLE, &dur);
                if (dir < 0 && pos <= 0.02) continue;
                if (dir > 0 && dur > 0.0 && pos >= dur - 0.02) continue;

                kfSearch.active = true;
                kfSearch.direction = dir;
                kfSearch.originPos = pos;
                kfSearch.duration = dur;
                kfSearch.stepIndex = 0;

                double target = std::max(0.0, pos + dir * KeyframeSearch::kSteps[0]);
                if (dur > 0.0) target = std::min(target, dur);
                kfSearch.lastTarget = target;
                std::string targetStr = std::to_string(target);
                const char* seekArgs[] = {"seek", targetStr.c_str(), "absolute", "keyframes", nullptr};
                mpv_command(ctx, seekArgs);
            } else if (action == "jump-frames" && msg->num_args >= 3) {
                int frames = std::atoi(msg->args[1]);
                std::string mode = msg->args[2];

                double fps = 24.0;
                if (mpv_get_property(ctx, "estimated-vf-fps", MPV_FORMAT_DOUBLE, &fps) < 0 || fps <= 0.0) {
                    if (mpv_get_property(ctx, "container-fps", MPV_FORMAT_DOUBLE, &fps) < 0 || fps <= 0.0) {
                        fps = 24.0;
                    }
                }
                double jumpSec = static_cast<double>(frames) / fps;
                std::string jumpStr = std::to_string(jumpSec);
                const char* cmdArgs[] = {"seek", jumpStr.c_str(), "relative", mode.c_str(), nullptr};
                mpv_command(ctx, cmdArgs);
            } else if (action == "quit-app") {
                if (job.isRunning()) {
                    setNotify(NotifyLevel::Warning, "Wait for remux/patch job to finish before quitting.");
                    continue;
                }
                if (hasUnsavedChanges() && confirmAction != ConfirmAction::Quit) {
                    confirmAction = ConfirmAction::Quit;
                    osdDirty = true;
                    std::cout << "\nWARNING: Unsaved chapter edits! Press Q again to quit, or S/X/P to save.\n";
                } else {
                    running = false;
                }
            } else if (action == "add-chapter") {
                double pos = 0.0;
                if (!getCurrentTimePos(ctx, pos)) {
                    setNotify(NotifyLevel::Warning, "Wait until the video finishes loading.");
                    continue;
                }
                if (!manager.addChapter(pos)) {
                    setNotify(NotifyLevel::Info, "A chapter already exists at " + formatTimeDisplay(pos) + ".");
                    continue;
                }
                syncChaptersToMpv(ctx, manager);
                activeMpvChapter = manager.findActiveChapterIndex(pos);
                osdDirty = true;
                std::cout << "Chapter created at " << formatTimeDisplay(pos)
                          << " (Total: " << manager.chapters().size() << ")\n";
                setNotify(NotifyLevel::Success,
                          "Added chapter at " + formatTimeDisplay(pos) +
                              " (Total: " + std::to_string(manager.chapters().size()) + ")");
            } else if (action == "remove-chapter") {
                double pos = 0.0;
                if (!getCurrentTimePos(ctx, pos)) {
                    setNotify(NotifyLevel::Warning, "Wait until the video finishes loading.");
                    continue;
                }
                if (manager.chapters().empty()) {
                    setNotify(NotifyLevel::Info, "No chapters to remove.");
                    continue;
                }
                Chapter removed;
                if (manager.removeNearestChapter(pos, kRemoveToleranceSec, removed)) {
                    syncChaptersToMpv(ctx, manager);
                    activeMpvChapter = manager.findActiveChapterIndex(pos);
                    osdDirty = true;
                    std::cout << "Removed chapter at " << formatTimeDisplay(removed.time) << "\n";
                    setNotify(NotifyLevel::Success,
                              "Removed chapter at " + formatTimeDisplay(removed.time));
                } else {
                    setNotify(NotifyLevel::Warning, "No chapter within 0.5s of current position.");
                }
            } else if (action == "move-chapter") {
                double pos = 0.0;
                if (!getCurrentTimePos(ctx, pos)) {
                    setNotify(NotifyLevel::Warning, "Wait until the video finishes loading.");
                    continue;
                }
                int idx = resolveChapterTargetIndex(pos);
                if (idx < 0) {
                    setNotify(NotifyLevel::Warning, "No chapter available to move.");
                    continue;
                }
                std::string label = manager.displayTitle(static_cast<size_t>(idx));
                switch (manager.moveChapter(idx, pos)) {
                    case ChapterManager::MoveResult::Moved:
                        syncChaptersToMpv(ctx, manager);
                        activeMpvChapter = manager.findActiveChapterIndex(pos);
                        osdDirty = true;
                        std::cout << "Moved \"" << label << "\" to " << formatTimeDisplay(pos) << "\n";
                        setNotify(NotifyLevel::Success,
                                  "Moved \"" + label + "\" to " + formatTimeDisplay(pos));
                        break;
                    case ChapterManager::MoveResult::Unchanged:
                        setNotify(NotifyLevel::Info, "\"" + label + "\" is already at this position.");
                        break;
                    case ChapterManager::MoveResult::Collision:
                        setNotify(NotifyLevel::Warning,
                                  "Another chapter already exists at " + formatTimeDisplay(pos) + ".");
                        break;
                    case ChapterManager::MoveResult::InvalidIndex:
                        break;
                }
            } else if (action == "rename-chapter") {
                double pos = 0.0;
                if (!getCurrentTimePos(ctx, pos)) {
                    setNotify(NotifyLevel::Warning, "Wait until the video finishes loading.");
                    continue;
                }
                int idx = resolveChapterTargetIndex(pos);
                if (idx < 0) {
                    setNotify(NotifyLevel::Warning, "No chapter selected/nearby to rename.");
                    continue;
                }
                int pauseVal = 1;
                mpv_set_property(ctx, "pause", MPV_FORMAT_FLAG, &pauseVal);
                renameState.active = true;
                renameState.targetIndex = idx;
                renameState.buffer = manager.chapters()[static_cast<size_t>(idx)].title;
                setRenameInputActive(ctx, true);
                osdDirty = true;
            } else if (action == "undo") {
                if (manager.undo()) {
                    syncChaptersToMpv(ctx, manager);
                    double pos = 0.0;
                    if (getCurrentTimePos(ctx, pos)) {
                        activeMpvChapter = manager.findActiveChapterIndex(pos);
                    }
                    setNotify(NotifyLevel::Info, "Undid last chapter edit.");
                } else {
                    setNotify(NotifyLevel::Info, "Nothing to undo.");
                }
            } else if (action == "redo") {
                if (manager.redo()) {
                    syncChaptersToMpv(ctx, manager);
                    double pos = 0.0;
                    if (getCurrentTimePos(ctx, pos)) {
                        activeMpvChapter = manager.findActiveChapterIndex(pos);
                    }
                    setNotify(NotifyLevel::Info, "Redid chapter edit.");
                } else {
                    setNotify(NotifyLevel::Info, "Nothing to redo.");
                }
            } else if (action == "next-chapter") {
                double pos = 0.0;
                if (!getCurrentTimePos(ctx, pos)) continue;
                const auto& chaps = manager.chapters();
                auto it = std::upper_bound(chaps.begin(), chaps.end(), pos + 0.1,
                    [](double val, const Chapter& c) { return val < c.time; });
                if (it != chaps.end()) {
                    std::string target = std::to_string(it->time);
                    const char* seekArgs[] = {"seek", target.c_str(), "absolute", "exact", nullptr};
                    mpv_command(ctx, seekArgs);
                } else {
                    setNotify(NotifyLevel::Info, "Already at last chapter.");
                }
            } else if (action == "prev-chapter") {
                double pos = 0.0;
                if (!getCurrentTimePos(ctx, pos)) continue;
                const auto& chaps = manager.chapters();
                bool jumped = false;
                for (auto rit = chaps.rbegin(); rit != chaps.rend(); ++rit) {
                    if (rit->time < pos - 0.1) {
                        std::string target = std::to_string(rit->time);
                        const char* seekArgs[] = {"seek", target.c_str(), "absolute", "exact", nullptr};
                        mpv_command(ctx, seekArgs);
                        jumped = true;
                        break;
                    }
                }
                if (!jumped) {
                    setNotify(NotifyLevel::Info, "No earlier chapter.");
                }
            } else if (action == "save-chapters") {
                if (manager.chapters().empty()) {
                    setNotify(NotifyLevel::Warning, "No chapters present. Nothing to save.");
                    continue;
                }
                std::error_code ec;
                bool exists = std::filesystem::exists(pathFromUtf8(opts.chaptersXml), ec);
                if (exists && !opts.overwrite && !xmlOwnedBySession &&
                    confirmAction != ConfirmAction::OverwriteXml) {
                    confirmAction = ConfirmAction::OverwriteXml;
                    confirmTarget = quoteFileName(opts.chaptersXml);
                    osdDirty = true;
                    continue;
                }
                confirmAction = ConfirmAction::None;
                performSaveXml(true);
            } else if (action == "load-chapters") {
                std::string sourceXml = opts.chaptersXml;
                std::error_code ec;
                if (!std::filesystem::exists(pathFromUtf8(sourceXml), ec) && !opts.explicitChaptersXml &&
                    std::filesystem::exists("chapters.xml", ec)) {
                    sourceXml = "chapters.xml";
                }
                int loadedCount = 0;
                std::string err;
                const uint64_t revisionBefore = manager.revision();
                if (!manager.mergeFromXML(sourceXml, loadedCount, err)) {
                    std::cerr << "Error: " << err << "\n";
                    setNotify(NotifyLevel::Error, err);
                    continue;
                }
                syncChaptersToMpv(ctx, manager);
                double pos = 0.0;
                if (getCurrentTimePos(ctx, pos)) {
                    activeMpvChapter = manager.findActiveChapterIndex(pos);
                }
                std::cout << "Merged " << loadedCount << " chapter(s) from " << sourceXml << "\n";
                if (manager.revision() == revisionBefore) {
                    setNotify(NotifyLevel::Info,
                              loadedCount > 0 ? "All chapters from " + quoteFileName(sourceXml) + " already present."
                                              : "No chapters found in " + quoteFileName(sourceXml) + ".");
                } else {
                    setNotify(NotifyLevel::Success,
                              "Merged " + std::to_string(loadedCount) + " chapters from " +
                                  fileNameOf(sourceXml));
                }
            } else if (action == "export-and-remux") {
                if (!mkvmergeExec) {
                    setNotify(NotifyLevel::Error, "mkvmerge not found! Install MKVToolNix or press S for XML.");
                    continue;
                }
                if (job.isRunning()) {
                    setNotify(NotifyLevel::Warning, "A remux/patch operation is already running.");
                    continue;
                }

                const bool zeroChapters = manager.chapters().empty();
                std::error_code ec;
                const bool mkvNeedsConfirm = std::filesystem::exists(pathFromUtf8(opts.outputMkv), ec) &&
                                             !opts.overwrite && !mkvOwnedBySession;
                // X also saves the XML, so an existing foreign XML needs the same confirmation as S.
                const bool xmlNeedsConfirm = !zeroChapters && std::filesystem::exists(pathFromUtf8(opts.chaptersXml), ec) &&
                                             !opts.overwrite && !xmlOwnedBySession;
                if ((mkvNeedsConfirm || xmlNeedsConfirm) && confirmAction != ConfirmAction::OverwriteMkv) {
                    confirmAction = ConfirmAction::OverwriteMkv;
                    if (mkvNeedsConfirm && xmlNeedsConfirm) {
                        confirmTarget = quoteFileName(opts.outputMkv) + " and " + quoteFileName(opts.chaptersXml);
                    } else {
                        confirmTarget = quoteFileName(mkvNeedsConfirm ? opts.outputMkv : opts.chaptersXml);
                    }
                    osdDirty = true;
                    continue;
                }
                confirmAction = ConfirmAction::None;

                std::vector<std::string> cmd;
                std::filesystem::path snapshotXml;
                if (zeroChapters) {
                    cmd = {*mkvmergeExec, "-o", opts.outputMkv, "--no-chapters", opts.inputFile};
                } else {
                    if (!performSaveXml(false)) {
                        continue;
                    }
                    // mkvmerge reads a private snapshot, so pressing S during the remux can't
                    // change or truncate the file it is reading.
                    snapshotXml = makeTempFilePath("chapter_editor_remux_", ".xml");
                    std::string err;
                    if (!exportXML(manager.chapters(), pathToUtf8(snapshotXml), opts.defaultLang, err)) {
                        setNotify(NotifyLevel::Error, err);
                        continue;
                    }
                    cmd = {*mkvmergeExec, "-o", opts.outputMkv,
                           "--chapters", pathToUtf8(snapshotXml),
                           "--no-chapters", opts.inputFile};
                }

                std::cout << "Starting background remux to '" << opts.outputMkv << "'...\n";
                if (job.start(ctx, JobKind::Remux, std::move(cmd), opts.outputMkv, zeroChapters,
                              manager.revision(), snapshotXml)) {
                    setNotify(NotifyLevel::Info,
                              zeroChapters ? "Remuxing chapter-free MKV..."
                                           : "Remuxing MKV in background...");
                }
            } else if (action == "patch-inplace") {
                if (!mkvpropeditExec) {
                    setNotify(NotifyLevel::Error, "mkvpropedit not found! Install MKVToolNix.");
                    continue;
                }
                if (!hasMatroskaExtension(opts.inputFile)) {
                    setNotify(NotifyLevel::Error, "In-place patch only supports Matroska (.mkv/.mka/.mks/.mk3d).");
                    continue;
                }
                if (job.isRunning()) {
                    setNotify(NotifyLevel::Warning, "A remux/patch operation is already running.");
                    continue;
                }
                if (confirmAction != ConfirmAction::PatchInPlace) {
                    confirmAction = ConfirmAction::PatchInPlace;
                    osdDirty = true;
                    continue;
                }
                confirmAction = ConfirmAction::None;

                const bool zeroChapters = manager.chapters().empty();
                std::vector<std::string> cmd;
                std::filesystem::path tmpXml;
                if (zeroChapters) {
                    cmd = {*mkvpropeditExec, opts.inputFile, "--chapters", ""};
                } else {
                    tmpXml = makeTempFilePath("chapter_editor_patch_", ".xml");
                    std::string err;
                    if (!exportXML(manager.chapters(), pathToUtf8(tmpXml), opts.defaultLang, err)) {
                        setNotify(NotifyLevel::Error, err);
                        continue;
                    }
                    cmd = {*mkvpropeditExec, opts.inputFile, "--chapters", pathToUtf8(tmpXml)};
                }

                std::cout << "Starting background in-place patch on '" << opts.inputFile << "'...\n";
                if (job.start(ctx, JobKind::Patch, std::move(cmd), opts.inputFile, zeroChapters,
                              manager.revision(), tmpXml)) {
                    setNotify(NotifyLevel::Info,
                              zeroChapters ? "Removing chapters in-place..."
                                           : "Patching chapters in-place...");
                }
            }
        }
    }

    if (g_interrupted.load() && job.isRunning()) {
        if (job.activeKind() == JobKind::Remux) {
            std::cerr << "\nInterrupted: stopping the running remux...\n";
            job.cancel();
        } else {
            // Killing mkvpropedit mid-write could damage the source file.
            std::cerr << "\nInterrupted: waiting for the in-place patch to finish...\n";
        }
    }
    job.joinIfDoneOrWait();
    JobCompletion trailing;
    if (job.checkFinished(trailing)) {
        handleJobResult(trailing);
    }

    mpv_terminate_destroy(ctx);
    if (hasUnsavedChanges()) {
        std::cerr << "Warning: Exiting with unsaved chapter edits (" << manager.chapters().size()
                  << " chapter(s) not written to disk).\n";
    }
    std::cout << "Exiting Chapter Editor cleanly.\n";
    return exitCode;
}
