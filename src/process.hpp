#ifndef CHAPTER_EDITOR_PROCESS_HPP
#define CHAPTER_EDITOR_PROCESS_HPP

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

struct ProcessResult {
    bool launched = false;
    int exitCode = -1;
};

// Receives one line of child output (stdout and stderr merged). Lines are split on '\n' and on
// '\r' (MKVToolNix redraws its progress line with '\r'); `endedWithCR` reports which one ended it.
using OutputLineCallback = std::function<void(const std::string& line, bool endedWithCR)>;

// Returns the directory containing the running executable, or empty path on failure.
std::filesystem::path getExecutableDir();

// Executes a command directly without invoking a shell (safe against spaces and metacharacters).
// If `onOutputLine` is set, the child's stdout/stderr are captured and delivered line by line
// (on the calling thread) instead of being inherited; `suppressOutput` is then ignored.
ProcessResult runProcess(const std::vector<std::string>& args,
                         bool suppressOutput = false,
                         const OutputLineCallback& onOutputLine = {});

// Searches for a tool executable alongside the current binary first, then on PATH.
std::optional<std::string> findToolExecutable(const std::string& toolName);

// Parses MKVToolNix-style progress lines ("Progress: 42%", also localized variants) into 0..100.
bool parseProgressPercent(const std::string& line, int& outPercent);

// Returns a random 16-hex-digit token for building unpredictable temporary file names.
std::string randomToken();

// Builds an unpredictable path in the system temp directory (falls back to the current directory).
std::filesystem::path makeTempFilePath(const std::string& prefix, const std::string& extension);

#endif // CHAPTER_EDITOR_PROCESS_HPP
