#include "process.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace {

// Splits a byte stream into lines on '\n' or '\r' and forwards non-empty lines.
class LineSplitter {
public:
    explicit LineSplitter(const OutputLineCallback& cb) : cb_(cb) {}

    void feed(const char* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            const char c = data[i];
            if (c == '\n' || c == '\r') {
                emit(c == '\r');
            } else {
                pending_.push_back(c);
            }
        }
    }

    void finish() { emit(false); }

private:
    void emit(bool endedWithCR) {
        if (!pending_.empty()) {
            cb_(pending_, endedWithCR);
            pending_.clear();
        }
    }

    const OutputLineCallback& cb_;
    std::string pending_;
};

#ifdef _WIN32
std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), wide.data(), needed);
    return wide;
}

// Follows Windows CommandLineToArgvW quoting rules.
std::wstring quoteWindowsArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }

    std::wstring quoted;
    quoted.push_back(L'"');
    for (auto it = arg.begin(); ; ++it) {
        size_t numBackslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++numBackslashes;
        }

        if (it == arg.end()) {
            quoted.append(numBackslashes * 2, L'\\');
            break;
        } else if (*it == L'"') {
            quoted.append(numBackslashes * 2 + 1, L'\\');
            quoted.push_back(L'"');
        } else {
            quoted.append(numBackslashes, L'\\');
            quoted.push_back(*it);
        }
    }
    quoted.push_back(L'"');
    return quoted;
}
#endif

} // namespace

std::filesystem::path pathFromUtf8(const std::string& utf8) {
    return std::filesystem::u8path(utf8);
}

std::string pathToUtf8(const std::filesystem::path& path) {
    return path.u8string();
}

std::filesystem::path getExecutableDir() {
    std::error_code ec;
#ifdef _WIN32
    std::vector<wchar_t> buf(MAX_PATH);
    while (true) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size()) {
            return std::filesystem::path(std::wstring(buf.data(), len)).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) return {};
    std::vector<char> buf(size);
    if (_NSGetExecutablePath(buf.data(), &size) != 0) {
        return {};
    }
    auto canonical = std::filesystem::weakly_canonical(std::filesystem::path(buf.data()), ec);
    return ec ? std::filesystem::path(buf.data()).parent_path() : canonical.parent_path();
#else
    std::vector<char> buf(PATH_MAX);
    while (true) {
        ssize_t len = readlink("/proc/self/exe", buf.data(), buf.size());
        if (len < 0) {
            return {};
        }
        if (static_cast<size_t>(len) < buf.size()) {
            return std::filesystem::path(std::string(buf.data(), static_cast<size_t>(len))).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
#endif
}

ProcessResult runProcess(const std::vector<std::string>& args,
                         bool suppressOutput,
                         const OutputLineCallback& onOutputLine,
                         const std::atomic<bool>* cancelFlag) {
    ProcessResult result;
    if (args.empty() || args[0].empty()) {
        return result;
    }
    const bool capture = static_cast<bool>(onOutputLine);

#ifdef _WIN32
    std::wstring cmdLine;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) cmdLine.push_back(L' ');
        cmdLine += quoteWindowsArg(utf8ToWide(args[i]));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    HANDLE childOut = INVALID_HANDLE_VALUE;  // Inheritable handle given to the child as stdout/stderr.
    HANDLE readPipe = INVALID_HANDLE_VALUE;  // Our end of the capture pipe.

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (capture) {
        HANDLE writePipe = INVALID_HANDLE_VALUE;
        if (CreatePipe(&readPipe, &writePipe, &sa, 0)) {
            SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
            childOut = writePipe;
        } else {
            readPipe = INVALID_HANDLE_VALUE;
        }
    } else if (suppressOutput) {
        childOut = CreateFileW(L"NUL",
                               GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               &sa,
                               OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL,
                               nullptr);
    }
    if (childOut != INVALID_HANDLE_VALUE) {
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = childOut;
        si.hStdError = childOut;
    }

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    BOOL ok = CreateProcessW(nullptr,
                             mutableCmd.data(),
                             nullptr,
                             nullptr,
                             childOut != INVALID_HANDLE_VALUE ? TRUE : FALSE,
                             0,
                             nullptr,
                             nullptr,
                             &si,
                             &pi);

    // Close our copy of the child's write end so ReadFile sees EOF once the child exits.
    if (childOut != INVALID_HANDLE_VALUE) {
        CloseHandle(childOut);
    }

    if (!ok) {
        if (readPipe != INVALID_HANDLE_VALUE) CloseHandle(readPipe);
        return result;
    }

    result.launched = true;
    if (readPipe != INVALID_HANDLE_VALUE) {
        LineSplitter splitter(onOutputLine);
        char buf[4096];
        bool killed = false;
        while (true) {
            DWORD avail = 0;
            if (!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr)) {
                break;  // Broken pipe: the child exited and everything was read.
            }
            if (avail > 0) {
                DWORD n = 0;
                DWORD toRead = avail < sizeof(buf) ? avail : static_cast<DWORD>(sizeof(buf));
                if (!ReadFile(readPipe, buf, toRead, &n, nullptr) || n == 0) break;
                splitter.feed(buf, n);
                continue;
            }
            if (cancelFlag && cancelFlag->load() && !killed) {
                TerminateProcess(pi.hProcess, 1);
                killed = true;
                result.cancelled = true;
            }
            WaitForSingleObject(pi.hProcess, 50);
        }
        splitter.finish();
        CloseHandle(readPipe);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 0;
    if (GetExitCodeProcess(pi.hProcess, &exitCode)) {
        result.exitCode = static_cast<int>(exitCode);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return result;
#else
    // Build argv before spawning. posix_spawn (unlike fork+exec in a multithreaded process)
    // never runs our allocator in the child, and avoids copying mpv's large address space.
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& a : args) {
        argv.push_back(const_cast<char*>(a.c_str()));
    }
    argv.push_back(nullptr);

    int outPipe[2] = {-1, -1};
    if (capture) {
#ifdef __linux__
        if (pipe2(outPipe, O_CLOEXEC) != 0) return result;
#else
        if (pipe(outPipe) != 0) return result;
        fcntl(outPipe[0], F_SETFD, FD_CLOEXEC);
        fcntl(outPipe[1], F_SETFD, FD_CLOEXEC);
#endif
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (capture) {
        // dup2 clears FD_CLOEXEC on the target descriptors, so the child keeps them.
        posix_spawn_file_actions_adddup2(&actions, outPipe[1], STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, outPipe[1], STDERR_FILENO);
    } else if (suppressOutput) {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    }

    pid_t pid = -1;
    // Own process group: a Ctrl+C in the terminal must not reach the tool directly. The editor
    // decides what to stop (a remux may be cancelled; an in-place patch is always allowed to finish).
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attr, 0);
    const int spawnErr = posix_spawnp(&pid, argv[0], &actions, &attr, argv.data(), environ);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);

    if (outPipe[1] >= 0) {
        close(outPipe[1]);
    }
    if (spawnErr != 0) {
        if (outPipe[0] >= 0) close(outPipe[0]);
        return result;
    }

    if (outPipe[0] >= 0) {
        LineSplitter splitter(onOutputLine);
        char buf[4096];
        bool killed = false;
        while (true) {
            if (cancelFlag && cancelFlag->load() && !killed) {
                kill(pid, SIGTERM);
                killed = true;
                result.cancelled = true;
            }
            struct pollfd pfd{};
            pfd.fd = outPipe[0];
            pfd.events = POLLIN;
            const int pr = poll(&pfd, 1, 200);
            if (pr < 0 && errno == EINTR) continue;
            if (pr < 0) break;
            if (pr == 0) continue;
            ssize_t n = read(outPipe[0], buf, sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            splitter.feed(buf, static_cast<size_t>(n));
        }
        splitter.finish();
        close(outPipe[0]);
    }

    int status = 0;
    pid_t waited = -1;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    result.launched = true;
    if (waited == pid && WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else {
        result.exitCode = -1;
    }
    return result;
#endif
}

std::optional<std::string> findToolExecutable(const std::string& toolName) {
    std::error_code ec;
    const std::filesystem::path exeDir = getExecutableDir();

#ifdef _WIN32
    const std::string localName = toolName + ".exe";
#else
    const std::string localName = toolName;
#endif

    if (!exeDir.empty()) {
        const std::filesystem::path candidate = exeDir / localName;
        if (std::filesystem::is_regular_file(candidate, ec)) {
#ifndef _WIN32
            if (access(candidate.c_str(), X_OK) == 0)
#endif
            {
                ProcessResult res = runProcess({pathToUtf8(candidate), "--version"}, true);
                if (res.launched && res.exitCode == 0) {
                    return pathToUtf8(candidate);
                }
            }
        }
    }

    ProcessResult globalRes = runProcess({toolName, "--version"}, true);
    if (globalRes.launched && globalRes.exitCode == 0) {
        return toolName;
    }

#ifdef _WIN32
    // MKVToolNix's installer does not add itself to PATH.
    for (const wchar_t* envName : {L"ProgramFiles", L"ProgramFiles(x86)", L"LOCALAPPDATA"}) {
        DWORD len = GetEnvironmentVariableW(envName, nullptr, 0);
        if (len == 0) continue;
        std::wstring value(len, L'\0');
        len = GetEnvironmentVariableW(envName, value.data(), len);
        value.resize(len);
        std::filesystem::path base(value);
        for (const auto& sub : {std::filesystem::path(L"MKVToolNix"),
                                std::filesystem::path(L"Programs") / L"MKVToolNix"}) {
            const std::filesystem::path candidate = base / sub / localName;
            if (std::filesystem::is_regular_file(candidate, ec)) {
                ProcessResult res = runProcess({pathToUtf8(candidate), "--version"}, true);
                if (res.launched && res.exitCode == 0) {
                    return pathToUtf8(candidate);
                }
            }
        }
    }
#endif

    return std::nullopt;
}

bool parseProgressPercent(const std::string& line, int& outPercent) {
    size_t end = line.size();
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t')) --end;
    if (end == 0 || line[end - 1] != '%') return false;
    size_t digitsEnd = end - 1;
    size_t digitsStart = digitsEnd;
    while (digitsStart > 0 && line[digitsStart - 1] >= '0' && line[digitsStart - 1] <= '9') {
        --digitsStart;
    }
    if (digitsStart == digitsEnd || digitsEnd - digitsStart > 3) return false;
    // Require "Label: NN%" so arbitrary text ending in a percentage isn't mistaken for progress.
    if (digitsStart < 2 || line[digitsStart - 1] != ' ' || line[digitsStart - 2] != ':') return false;
    int value = std::stoi(line.substr(digitsStart, digitsEnd - digitsStart));
    if (value > 100) return false;
    outPercent = value;
    return true;
}

std::string randomToken() {
    static std::atomic<uint64_t> counter{0};
    std::random_device rd;
    uint64_t value = (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
    value ^= counter.fetch_add(1) * 0x9E3779B97F4A7C15ULL;
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(value));
    return std::string(buf);
}

bool pathsReferToSameFile(const std::string& a, const std::string& b) {
    std::error_code ec;
    const std::filesystem::path pa = pathFromUtf8(a);
    const std::filesystem::path pb = pathFromUtf8(b);
    if (std::filesystem::exists(pa, ec) && std::filesystem::exists(pb, ec)) {
        // Handles hard links, symlinks and case-insensitive filesystems.
        bool same = std::filesystem::equivalent(pa, pb, ec);
        if (!ec) return same;
    }
    std::error_code ecA;
    std::error_code ecB;
    const std::filesystem::path ca = std::filesystem::weakly_canonical(pa, ecA);
    const std::filesystem::path cb = std::filesystem::weakly_canonical(pb, ecB);
    if (ecA || ecB) {
        return pa.lexically_normal() == pb.lexically_normal();
    }
    return ca == cb;
}

std::filesystem::path makeTempFilePath(const std::string& prefix, const std::string& extension) {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    if (ec || dir.empty()) {
        dir = std::filesystem::current_path(ec);
    }
    return dir / (prefix + randomToken() + extension);
}
