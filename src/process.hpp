#ifndef CHAPTER_EDITOR_PROCESS_HPP
#define CHAPTER_EDITOR_PROCESS_HPP

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

struct ProcessResult {
    bool launched = false;
    bool cancelled = false;  // The child was terminated because the cancel flag was raised.
    int exitCode = -1;
};

// Converts a UTF-8 string to a filesystem path (correct for non-ASCII names on Windows too).
std::filesystem::path pathFromUtf8(const std::string& utf8);

// Converts a filesystem path to a UTF-8 string.
std::string pathToUtf8(const std::filesystem::path& path);

// Receives one line of child output (stdout and stderr merged). Lines are split on '\n' and on
// '\r' (MKVToolNix redraws its progress line with '\r'); `endedWithCR` reports which one ended it.
using OutputLineCallback = std::function<void(const std::string& line, bool endedWithCR)>;

// Returns the directory containing the running executable, or empty path on failure.
std::filesystem::path getExecutableDir();

// Executes a command directly without invoking a shell (safe against spaces and metacharacters).
// If `onOutputLine` is set, the child's stdout/stderr are captured and delivered line by line
// (on the calling thread) instead of being inherited; `suppressOutput` is then ignored.
// While output is captured, raising `*cancelFlag` terminates the child.
ProcessResult runProcess(const std::vector<std::string>& args,
                         bool suppressOutput = false,
                         const OutputLineCallback& onOutputLine = {},
                         const std::atomic<bool>* cancelFlag = nullptr);

// Searches for a tool executable alongside the current binary, then on PATH, then (Windows) in
// the default MKVToolNix installation folders.
std::optional<std::string> findToolExecutable(const std::string& toolName);

// Parses MKVToolNix-style progress lines ("Progress: 42%", also localized variants) into 0..100.
bool parseProgressPercent(const std::string& line, int& outPercent);

// Returns a random 16-hex-digit token for building unpredictable temporary file names.
std::string randomToken();

// Returns true if both UTF-8 paths refer to the same file (existing or not yet created).
bool pathsReferToSameFile(const std::string& a, const std::string& b);

// Builds an unpredictable path in the system temp directory (falls back to the current directory).
std::filesystem::path makeTempFilePath(const std::string& prefix, const std::string& extension);

#endif // CHAPTER_EDITOR_PROCESS_HPP
