/**
 * @file Platform.cpp
 * @brief Cross-Platform Operating System Abstraction Layer for ULWAI.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Provides clean, isolated, cross-platform OS abstractions across Linux, macOS, and Windows.
 *   Ensures that business logic, UI code, and CLI runners never make direct platform-dependent
 *   system calls or assume hardcoded filesystem paths.
 *
 * RESPONSIBILITIES:
 *   1. Standard Directory Resolution:
 *      - Config directory: `~/.config/ulwai` (Linux/macOS respecting `$XDG_CONFIG_HOME`), or `%APPDATA%\ulwai` (Windows).
 *      - History directory: `<config_dir>/history/`.
 *      - User home directory: `$HOME` / `getpwuid` (Unix) or `%USERPROFILE%` / `%HOMEDRIVE%%HOMEPATH%` (Windows).
 *   2. Command Pipe Execution (`executeCommand`):
 *      - Spawns child subshells via POSIX `popen` or Win32 `_popen`.
 *      - Intercepts and merges `stdout` and `stderr` (`2>&1`) to capture all command output.
 *      - Retrieves accurate process exit codes via `pclose` and `WEXITSTATUS`.
 *   3. Clipboard Access (`copyToClipboard`):
 *      - Linux: Tries `wl-copy` (Wayland), falling back to `xclip` or `xsel` (X11).
 *      - macOS: Pipes directly into `pbcopy`.
 *      - Windows: Uses Win32 Clipboard APIs (`OpenClipboard`, `EmptyClipboard`, `SetClipboardData`).
 *   4. Default Text Editor Spawning (`openFileInDefaultEditor`):
 *      - Unix: Respects `$VISUAL` and `$EDITOR`, falling back to `xdg-open`, `nano`, or `vim`.
 *      - macOS: Launches via `open -t`.
 *      - Windows: Launches via `notepad.exe`.
 *   5. Console UTF-8 & ANSI Initialization (`initConsole`):
 *      - Configures Windows conhost for UTF-8 code page (65001) and enables `ENABLE_VIRTUAL_TERMINAL_PROCESSING`
 *        for full ANSI 256-color support.
 */

#include "ulwai/Platform.hpp"
#include <cstdlib>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <dxgi.h>
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/utsname.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <errno.h>
#include <pwd.h>
#include <fcntl.h>
#endif
#if defined(__APPLE__)
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#endif

namespace ulwai::platform {

std::filesystem::path getHomeDirectory() {
#if defined(_WIN32)
    const char* userProfile = std::getenv("USERPROFILE");
    if (userProfile && *userProfile != '\0') {
        return std::filesystem::path(userProfile);
    }
    const char* homeDrive = std::getenv("HOMEDRIVE");
    const char* homePath = std::getenv("HOMEPATH");
    if (homeDrive && homePath) {
        return std::filesystem::path(std::string(homeDrive) + homePath);
    }
    return std::filesystem::current_path();
#else
    const char* home = std::getenv("HOME");
    if (home && *home != '\0') {
        return std::filesystem::path(home);
    }
    struct passwd* pw = getpwuid(getuid());
    if (pw && pw->pw_dir) {
        return std::filesystem::path(pw->pw_dir);
    }
    return std::filesystem::current_path();
#endif
}

std::filesystem::path getConfigDirectory() {
    if (const char* overrideDir = std::getenv("ULWAI_CONFIG_DIR"); overrideDir && *overrideDir != '\0') {
        return std::filesystem::path(overrideDir);
    }
#if defined(_WIN32)
    const char* appData = std::getenv("APPDATA");
    if (appData && *appData != '\0') {
        return std::filesystem::path(appData) / "ulwai";
    }
    return getHomeDirectory() / ".ulwai";
#else
    const char* xdgConfig = std::getenv("XDG_CONFIG_HOME");
    std::filesystem::path base = (xdgConfig && *xdgConfig != '\0')
                                     ? std::filesystem::path(xdgConfig)
                                     : (getHomeDirectory() / ".config");
    return base / "ulwai";
#endif
}

std::filesystem::path getHistoryDirectory() {
    return getConfigDirectory() / "history";
}

std::filesystem::path getDefaultConfigFilePath() {
    return getConfigDirectory() / "config.json";
}

int executeCommand(const std::string& command, std::string& output) {
    output.clear();
    // Redirect stderr to stdout so we capture all command output and diagnostics
    std::string fullCmd = command + " 2>&1";
#if defined(_WIN32)
    FILE* pipe = _popen(fullCmd.c_str(), "r");
#else
    FILE* pipe = popen(fullCmd.c_str(), "r");
#endif

    if (!pipe) {
        output = "Failed to spawn command pipe";
        return -1;
    }

    std::array<char, 4096> buffer{};
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        output.append(buffer.data());
    }

#if defined(_WIN32)
    int status = _pclose(pipe);
#else
    int status = pclose(pipe);
    if (WIFEXITED(status)) {
        status = WEXITSTATUS(status);
    }
#endif

    return status;
}

#if defined(_WIN32)
namespace {
std::wstring utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int wideLen = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wideLen <= 0) return {};
    std::wstring wide(static_cast<size_t>(wideLen), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), wideLen);
    return wide;
}
} // namespace
#endif

void copyToClipboard(const std::string& text) {
#if defined(_WIN32)
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    const std::wstring wide = utf8ToWide(text);
    if (!wide.empty()) {
        HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
        if (hGlob) {
            auto* pGlob = static_cast<wchar_t*>(GlobalLock(hGlob));
            if (pGlob) {
                std::memcpy(pGlob, wide.data(), wide.size() * sizeof(wchar_t));
                pGlob[wide.size()] = L'\0';
                GlobalUnlock(hGlob);
                if (!SetClipboardData(CF_UNICODETEXT, hGlob)) {
                    GlobalFree(hGlob);
                }
            } else {
                GlobalFree(hGlob);
            }
        }
    }
    CloseClipboard();
#elif defined(__APPLE__)
    FILE* pipe = popen("pbcopy", "w");
    if (pipe) {
        std::fwrite(text.data(), 1, text.size(), pipe);
        pclose(pipe);
    }
#else
    // Linux: try wl-copy (Wayland), then xclip, then xsel
    FILE* pipe = popen("wl-copy 2>/dev/null || xclip -selection clipboard 2>/dev/null || xsel --clipboard --input 2>/dev/null", "w");
    if (pipe) {
        std::fwrite(text.data(), 1, text.size(), pipe);
        pclose(pipe);
    }
#endif
}

#if !defined(_WIN32)
namespace {
bool findExecutableInPath(const std::string& name) {
    if (name.empty()) return false;
    if (name.find('/') != std::string::npos) {
        return access(name.c_str(), X_OK) == 0;
    }
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv || *pathEnv == '\0') return false;
    std::string_view sv(pathEnv);
    size_t pos = 0;
    while (pos <= sv.size()) {
        size_t sep = sv.find(':', pos);
        std::string_view dir = (sep == std::string_view::npos) ? sv.substr(pos) : sv.substr(pos, sep - pos);
        if (!dir.empty()) {
            std::filesystem::path candidate = std::filesystem::path(dir) / name;
            if (access(candidate.c_str(), X_OK) == 0) {
                return true;
            }
        }
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return false;
}

bool spawnDetached(std::vector<std::string> args) {
    if (args.empty()) return false;
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDIN_FILENO);
            dup2(devNull, STDOUT_FILENO);
            dup2(devNull, STDERR_FILENO);
            close(devNull);
        }
        execvp(argv[0], argv.data());
        _exit(127);
    }
    return true;
}

bool spawnAndWait(std::vector<std::string> args) {
    if (args.empty()) return false;
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        int devNull = open("/dev/null", O_WRONLY);
        if (devNull >= 0) {
            dup2(devNull, STDERR_FILENO);
            close(devNull);
        }
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
} // namespace
#endif

bool openCommandInTerminal(const std::string& command) {
#if defined(_WIN32)
    std::string wrapped = "/k " + command;
    std::wstring wargs = utf8ToWide(wrapped);
    auto res = reinterpret_cast<intptr_t>(
        ShellExecuteW(nullptr, L"open", L"cmd.exe", wargs.c_str(), nullptr, SW_SHOWNORMAL));
    return res > 32;
#elif defined(__APPLE__)
    // Run command via osascript in Terminal.app (escape backslashes and quotes for AppleScript)
    std::string escaped;
    escaped.reserve(command.size() + 16);
    for (char c : command) {
        if (c == '\\' || c == '"') escaped.push_back('\\');
        escaped.push_back(c);
    }
    std::string script = "tell application \"Terminal\" to do script \"" + escaped + "\"";
    if (!spawnDetached({"osascript", "-e", script})) return false;
    (void)spawnDetached({"osascript", "-e", "tell application \"Terminal\" to activate"});
    return true;
#else
    // Wrap command so the terminal stays open after exit so users can inspect output
    std::string wrapped = command + "; printf '\\n[Exit code: %s] Press Enter to close... ' \"$?\"; read -r _";

    const char* envTerm = std::getenv("TERMINAL");
    std::vector<std::string> candidates;
    if (envTerm && *envTerm != '\0') {
        candidates.emplace_back(envTerm);
    }
    candidates.insert(candidates.end(), {
        "x-terminal-emulator",
        "gnome-terminal",
        "konsole",
        "xfce4-terminal",
        "mate-terminal",
        "lxterminal",
        "tilix",
        "kitty",
        "alacritty",
        "xterm"
    });

    for (const auto& term : candidates) {
        if (!findExecutableInPath(term)) continue;
        if (term == "gnome-terminal" || term == "mate-terminal" || term == "tilix") {
            if (spawnDetached({term, "--", "/bin/sh", "-c", wrapped})) return true;
        } else if (term == "xfce4-terminal" || term == "lxterminal") {
            if (spawnDetached({term, "-x", "/bin/sh", "-c", wrapped})) return true;
        } else if (term == "kitty" || term == "alacritty" || term == "konsole" ||
                   term == "x-terminal-emulator" || term == "xterm") {
            if (spawnDetached({term, "-e", "/bin/sh", "-c", wrapped})) return true;
        } else {
            if (spawnDetached({term, "-e", "/bin/sh", "-c", wrapped})) return true;
        }
    }
    return false;
#endif
}

std::string getSystemEnvironmentSummary() {
    std::string summary;
#if defined(_WIN32)
    summary = "OS: Windows; Shell: cmd.exe";
#elif defined(__APPLE__)
    summary = "OS: macOS";
    if (const char* sh = std::getenv("SHELL"); sh && *sh != '\0') {
        summary += std::string("; Shell: ") + sh;
    }
#else
    summary = "OS: Linux";
    std::ifstream osRelease("/etc/os-release");
    if (osRelease.is_open()) {
        std::string line;
        while (std::getline(osRelease, line)) {
            if (line.starts_with("PRETTY_NAME=")) {
                std::string val = line.substr(12);
                if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                    val = val.substr(1, val.size() - 2);
                }
                if (!val.empty()) {
                    summary = "OS: " + val;
                }
                break;
            }
        }
    }
    if (const char* de = std::getenv("XDG_CURRENT_DESKTOP"); de && *de != '\0') {
        summary += std::string("; Desktop: ") + de;
    } else if (const char* disp = std::getenv("DISPLAY"); !disp || *disp == '\0') {
        if (const char* way = std::getenv("WAYLAND_DISPLAY"); !way || *way == '\0') {
            summary += "; Desktop: headless (no GUI display)";
        }
    }
    if (const char* sh = std::getenv("SHELL"); sh && *sh != '\0') {
        summary += std::string("; Shell: ") + sh;
    }
    if (const char* term = std::getenv("TERM"); term && *term != '\0') {
        summary += std::string("; TERM: ") + term;
    }
#endif
    return summary;
}

void openFileInDefaultEditor(const std::filesystem::path& path) {
#if defined(_WIN32)
    std::wstring wp = path.wstring();
    ShellExecuteW(nullptr, L"open", L"notepad.exe", wp.c_str(), nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    (void)spawnAndWait({"open", "-t", path.string()});
#else
    const char* visual = std::getenv("VISUAL");
    const char* editor = std::getenv("EDITOR");
    std::string ed = (visual && *visual != '\0') ? visual : ((editor && *editor != '\0') ? editor : "");
    std::string p = path.string();

    if (!ed.empty()) {
        // Split editor string on spaces (e.g., "code --wait") without invoking a shell
        std::vector<std::string> args;
        size_t pos = 0;
        while (pos < ed.size()) {
            size_t start = ed.find_first_not_of(" \t", pos);
            if (start == std::string::npos) break;
            size_t end = ed.find_first_of(" \t", start);
            args.push_back(ed.substr(start, end == std::string::npos ? ed.size() - start : end - start));
            pos = (end == std::string::npos) ? ed.size() : end;
        }
        if (!args.empty()) {
            args.push_back(p);
            (void)spawnAndWait(std::move(args));
            return;
        }
    }

    if (spawnAndWait({"xdg-open", p})) return;
    if (spawnAndWait({"nano", p})) return;
    if (spawnAndWait({"vim", p})) return;
    (void)spawnAndWait({"vi", p});
#endif
}

void initConsole() {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != INVALID_HANDLE_VALUE) {
        DWORD dwMode = 0;
        if (GetConsoleMode(hOut, &dwMode)) {
            #ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
            #define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
            #endif
            dwMode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
            (void)SetConsoleMode(hOut, dwMode);
        }
    }
#endif
}

namespace {

std::string trimAsciiLocal(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == ' ' || sv[end - 1] == '\t' || sv[end - 1] == '\r' || sv[end - 1] == '\n')) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

#if defined(_WIN32)
std::wstring quoteWinArg(const std::string& arg) {
    const std::wstring w = utf8ToWide(arg);
    if (w.empty()) return L"\"\"";
    if (w.find_first_of(L" \t\n\v\"") == std::wstring::npos) return w;
    std::wstring out;
    out.push_back(L'"');
    for (size_t i = 0; i < w.size(); ++i) {
        size_t backslashes = 0;
        while (i < w.size() && w[i] == L'\\') {
            ++backslashes;
            ++i;
        }
        if (i == w.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (w[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(w[i]);
        }
    }
    out.push_back(L'"');
    return out;
}
#endif

std::string detectArchString() {
#if defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm";
#else
    return "unknown";
#endif
}

} // namespace

int executeReadOnlyArgv(const std::vector<std::string>& args,
                        std::string& output,
                        int timeoutMs,
                        size_t maxBytes) {
    output.clear();
    if (args.empty() || args[0].empty()) {
        output = "No command specified.";
        return -1;
    }
    if (timeoutMs <= 0) timeoutMs = 3000;

#if defined(_WIN32)
    std::wstring cmdLine;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) cmdLine.push_back(L' ');
        cmdLine += quoteWinArg(args[i]);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hRead = nullptr;
    HANDLE hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        output = "Failed to create pipe.";
        return -1;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(
        nullptr, cmdLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (!created) {
        CloseHandle(hRead);
        output = "Failed to launch process.";
        return -1;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    bool timedOut = false;
    bool truncated = false;
    std::array<char, 4096> buf{};

    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD bytesRead = 0;
            const DWORD want = static_cast<DWORD>(std::min<size_t>(buf.size(), avail));
            if (ReadFile(hRead, buf.data(), want, &bytesRead, nullptr) && bytesRead > 0) {
                if (!truncated) {
                    const size_t rem = (maxBytes > output.size()) ? (maxBytes - output.size()) : 0;
                    const size_t take = std::min<size_t>(bytesRead, rem);
                    output.append(buf.data(), take);
                    if (take < bytesRead) truncated = true;
                }
            }
            continue;
        }
        const DWORD waitRes = WaitForSingleObject(pi.hProcess, 20);
        if (waitRes == WAIT_OBJECT_0) {
            // Drain any remaining bytes
            while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD bytesRead = 0;
                const DWORD want = static_cast<DWORD>(std::min<size_t>(buf.size(), avail));
                if (!ReadFile(hRead, buf.data(), want, &bytesRead, nullptr) || bytesRead == 0) break;
                if (!truncated) {
                    const size_t rem = (maxBytes > output.size()) ? (maxBytes - output.size()) : 0;
                    const size_t take = std::min<size_t>(bytesRead, rem);
                    output.append(buf.data(), take);
                    if (take < bytesRead) truncated = true;
                }
            }
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 124);
            WaitForSingleObject(pi.hProcess, 500);
            break;
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(hRead);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (truncated) output += "\n...[truncated]";
    if (timedOut) {
        output += "\n[Timed out]";
        return 124;
    }
    return static_cast<int>(exitCode);
#else
    int pipefd[2]{-1, -1};
    if (pipe(pipefd) != 0) {
        output = "Failed to create pipe.";
        return -1;
    }

    std::vector<std::string> argsCopy = args;
    std::vector<char*> argv;
    argv.reserve(argsCopy.size() + 1);
    for (auto& a : argsCopy) argv.push_back(a.data());
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        output = "Failed to fork process.";
        return -1;
    }

    if (pid == 0) {
        close(pipefd[0]);
        int devNull = open("/dev/null", O_RDONLY);
        if (devNull >= 0) {
            dup2(devNull, STDIN_FILENO);
            close(devNull);
        }
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execvp(argv[0], argv.data());
        _exit(127);
    }

    close(pipefd[1]);
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    bool eof = false;
    bool timedOut = false;
    bool truncated = false;
    std::array<char, 4096> buf{};

    while (!eof) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timedOut = true;
            kill(pid, SIGKILL);
            break;
        }
        const int waitMs = static_cast<int>(std::min<int64_t>(
            100, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()));
        struct pollfd pfd{};
        pfd.fd = pipefd[0];
        pfd.events = POLLIN;
        const int pr = poll(&pfd, 1, std::max(1, waitMs));
        if (pr > 0) {
            while (true) {
                const ssize_t n = read(pipefd[0], buf.data(), buf.size());
                if (n > 0) {
                    if (!truncated) {
                        const size_t rem = (maxBytes > output.size()) ? (maxBytes - output.size()) : 0;
                        const size_t take = std::min<size_t>(static_cast<size_t>(n), rem);
                        output.append(buf.data(), take);
                        if (take < static_cast<size_t>(n)) truncated = true;
                    }
                } else if (n == 0) {
                    eof = true;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    eof = true;
                    break;
                }
            }
        } else if (pr < 0 && errno != EINTR) {
            break;
        }
    }

    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (truncated) output += "\n...[truncated]";
    if (timedOut) {
        output += "\n[Timed out]";
        return 124;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
#endif
}

MemorySnapshot getMemorySnapshot() {
    MemorySnapshot snap;
#if defined(__linux__)
    std::ifstream in("/proc/meminfo");
    if (!in.is_open()) return snap;
    uint64_t memTotalKb = 0;
    uint64_t memAvailKb = 0;
    uint64_t memFreeKb = 0;
    uint64_t swapTotalKb = 0;
    uint64_t swapFreeKb = 0;
    bool hasAvail = false;
    std::string key;
    uint64_t val = 0;
    std::string unit;
    while (in >> key >> val) {
        std::getline(in, unit);
        if (key == "MemTotal:") memTotalKb = val;
        else if (key == "MemAvailable:") { memAvailKb = val; hasAvail = true; }
        else if (key == "MemFree:") memFreeKb = val;
        else if (key == "SwapTotal:") swapTotalKb = val;
        else if (key == "SwapFree:") swapFreeKb = val;
    }
    if (memTotalKb > 0) {
        snap.ok = true;
        snap.totalBytes = memTotalKb * 1024ULL;
        const uint64_t effAvailKb = hasAvail ? memAvailKb : memFreeKb;
        snap.availableBytes = effAvailKb * 1024ULL;
        snap.usedBytes = (snap.totalBytes >= snap.availableBytes) ? (snap.totalBytes - snap.availableBytes) : 0;
        snap.swapTotalBytes = swapTotalKb * 1024ULL;
        const uint64_t swapFreeBytes = swapFreeKb * 1024ULL;
        snap.swapUsedBytes = (snap.swapTotalBytes >= swapFreeBytes) ? (snap.swapTotalBytes - swapFreeBytes) : 0;
    }
#elif defined(__APPLE__)
    uint64_t memSize = 0;
    size_t sz = sizeof(memSize);
    if (sysctlbyname("hw.memsize", &memSize, &sz, nullptr, 0) == 0 && memSize > 0) {
        snap.ok = true;
        snap.totalBytes = memSize;
        vm_size_t pageSize = 0;
        host_page_size(mach_host_self(), &pageSize);
        vm_statistics64_data_t vm{};
        mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
        if (host_statistics64(mach_host_self(), HOST_VM_INFO64,
                              reinterpret_cast<host_info64_t>(&vm), &count) == KERN_SUCCESS) {
            const uint64_t availPages = static_cast<uint64_t>(vm.free_count) + static_cast<uint64_t>(vm.inactive_count);
            snap.availableBytes = std::min(snap.totalBytes, availPages * static_cast<uint64_t>(pageSize));
            snap.usedBytes = snap.totalBytes - snap.availableBytes;
        }
    }
    struct xsw_usage xsw{};
    size_t xswSz = sizeof(xsw);
    if (sysctlbyname("vm.swapusage", &xsw, &xswSz, nullptr, 0) == 0) {
        snap.swapTotalBytes = static_cast<uint64_t>(xsw.xsu_total);
        snap.swapUsedBytes = static_cast<uint64_t>(xsw.xsu_used);
    }
#elif defined(_WIN32)
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        snap.ok = true;
        snap.totalBytes = ms.ullTotalPhys;
        snap.availableBytes = ms.ullAvailPhys;
        snap.usedBytes = (snap.totalBytes >= snap.availableBytes) ? (snap.totalBytes - snap.availableBytes) : 0;
        snap.swapTotalBytes = (ms.ullTotalPageFile >= ms.ullTotalPhys) ? (ms.ullTotalPageFile - ms.ullTotalPhys) : 0;
        const uint64_t swapAvail = (ms.ullAvailPageFile >= ms.ullAvailPhys) ? (ms.ullAvailPageFile - ms.ullAvailPhys) : 0;
        snap.swapUsedBytes = (snap.swapTotalBytes >= swapAvail) ? (snap.swapTotalBytes - swapAvail) : 0;
    }
#endif
    return snap;
}

CpuSnapshot getCpuSnapshot() {
    CpuSnapshot snap;
    snap.logicalCores = std::thread::hardware_concurrency();
#if defined(__linux__)
    std::ifstream cpuInfo("/proc/cpuinfo");
    std::string line;
    while (std::getline(cpuInfo, line)) {
        if (line.starts_with("model name") || line.starts_with("Hardware") || line.starts_with("Processor")) {
            auto colon = line.find(':');
            if (colon != std::string::npos) {
                snap.model = trimAsciiLocal(line.substr(colon + 1));
                if (!snap.model.empty()) break;
            }
        }
    }
    std::ifstream loadIn("/proc/loadavg");
    if (loadIn >> snap.load1 >> snap.load5 >> snap.load15) {
        snap.hasLoadAvg = true;
    }
    snap.ok = (snap.logicalCores > 0 || !snap.model.empty() || snap.hasLoadAvg);
#elif defined(__APPLE__)
    char buf[256]{};
    size_t sz = sizeof(buf);
    if (sysctlbyname("machdep.cpu.brand_string", buf, &sz, nullptr, 0) == 0 && buf[0] != '\0') {
        snap.model = buf;
    } else if (sysctlbyname("hw.model", buf, &sz, nullptr, 0) == 0 && buf[0] != '\0') {
        snap.model = buf;
    }
    double loads[3]{};
    if (getloadavg(loads, 3) == 3) {
        snap.hasLoadAvg = true;
        snap.load1 = loads[0];
        snap.load5 = loads[1];
        snap.load15 = loads[2];
    }
    snap.ok = (snap.logicalCores > 0 || !snap.model.empty());
#elif defined(_WIN32)
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t buf[256]{};
        DWORD bufSz = sizeof(buf);
        if (RegQueryValueExW(hKey, L"ProcessorNameString", nullptr, nullptr,
                             reinterpret_cast<LPBYTE>(buf), &bufSz) == ERROR_SUCCESS) {
            const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
            if (utf8Len > 1) {
                std::string s(static_cast<size_t>(utf8Len - 1), '\0');
                WideCharToMultiByte(CP_UTF8, 0, buf, -1, s.data(), utf8Len - 1, nullptr, nullptr);
                snap.model = trimAsciiLocal(s);
            }
        }
        RegCloseKey(hKey);
    }
    if (snap.logicalCores == 0) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        snap.logicalCores = si.dwNumberOfProcessors;
    }
    snap.ok = (snap.logicalCores > 0 || !snap.model.empty());
#endif
    if (snap.model.empty()) snap.model = "Unknown CPU";
    return snap;
}

DiskSnapshot getDiskSnapshot(const std::filesystem::path& path) {
    DiskSnapshot snap;
    std::filesystem::path target = path;
    std::error_code ec;
    if (target.empty()) {
        target = std::filesystem::current_path(ec);
        if (ec || target.empty()) target = getHomeDirectory();
    }
    ec.clear();
    const auto sp = std::filesystem::space(target, ec);
    if (!ec && sp.capacity > 0) {
        snap.ok = true;
        snap.path = target.string();
        snap.totalBytes = sp.capacity;
        snap.availableBytes = sp.available;
        snap.usedBytes = (sp.capacity >= sp.free) ? (sp.capacity - sp.free) : 0;
    }
    return snap;
}

OsUptimeSnapshot getOsUptimeSnapshot() {
    OsUptimeSnapshot snap;
    snap.architecture = detectArchString();
#if defined(__linux__)
    snap.osName = "Linux";
    std::ifstream osRelease("/etc/os-release");
    std::string line;
    while (std::getline(osRelease, line)) {
        if (line.starts_with("PRETTY_NAME=")) {
            std::string val = trimAsciiLocal(line.substr(12));
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            if (!val.empty()) snap.osName = val;
            break;
        }
    }
    struct utsname uts{};
    if (uname(&uts) == 0) {
        snap.kernel = std::string(uts.sysname) + " " + uts.release;
        snap.architecture = uts.machine;
    }
    std::ifstream up("/proc/uptime");
    double upSec = 0.0;
    if (up >> upSec && upSec >= 0.0) {
        snap.hasUptime = true;
        snap.uptimeSeconds = static_cast<uint64_t>(upSec);
    }
    snap.ok = true;
#elif defined(__APPLE__)
    snap.osName = "macOS";
    struct utsname uts{};
    if (uname(&uts) == 0) {
        snap.kernel = std::string(uts.sysname) + " " + uts.release;
        snap.architecture = uts.machine;
    }
    struct timeval boottime{};
    size_t sz = sizeof(boottime);
    if (sysctlbyname("kern.boottime", &boottime, &sz, nullptr, 0) == 0) {
        const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        if (now >= boottime.tv_sec) {
            snap.hasUptime = true;
            snap.uptimeSeconds = static_cast<uint64_t>(now - boottime.tv_sec);
        }
    }
    snap.ok = true;
#elif defined(_WIN32)
    snap.osName = "Windows";
    snap.kernel = "Win32 NT";
    snap.hasUptime = true;
    snap.uptimeSeconds = static_cast<uint64_t>(GetTickCount64() / 1000ULL);
    snap.ok = true;
#endif
    return snap;
}

BatterySnapshot getBatterySnapshot() {
    BatterySnapshot snap;
#if defined(__linux__)
    std::error_code ec;
    const std::filesystem::path psDir("/sys/class/power_supply");
    if (!std::filesystem::exists(psDir, ec)) {
        snap.statusText = "No battery detected (desktop/VM)";
        return snap;
    }
    for (const auto& entry : std::filesystem::directory_iterator(psDir, ec)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("BAT")) continue;
        std::ifstream capFile(entry.path() / "capacity");
        std::ifstream stFile(entry.path() / "status");
        int pct = -1;
        if (capFile >> pct) {
            snap.supported = true;
            snap.percent = pct;
            std::string st;
            if (std::getline(stFile, st)) {
                snap.statusText = trimAsciiLocal(st);
                snap.charging = (snap.statusText == "Charging");
            } else {
                snap.statusText = "Unknown";
            }
            return snap;
        }
    }
    snap.statusText = "No battery detected (AC / desktop / VM)";
#elif defined(__APPLE__)
    std::string out;
    if (executeReadOnlyArgv({"pmset", "-g", "batt"}, out, 2000, 8192) == 0 && !out.empty()) {
        auto pctPos = out.find('%');
        if (pctPos != std::string::npos) {
            size_t start = pctPos;
            while (start > 0 && std::isdigit(static_cast<unsigned char>(out[start - 1]))) --start;
            if (start < pctPos) {
                snap.supported = true;
                snap.percent = std::stoi(out.substr(start, pctPos - start));
                snap.charging = (out.find("charging;") != std::string::npos && out.find("discharging") == std::string::npos);
                snap.statusText = snap.charging ? "Charging" : (out.find("discharging") != std::string::npos ? "Discharging" : "Charged / AC");
                return snap;
            }
        }
    }
    snap.statusText = "No battery detected or unavailable";
#elif defined(_WIN32)
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) && sps.BatteryLifePercent != 255 && (sps.BatteryFlag & 128) == 0) {
        snap.supported = true;
        snap.percent = static_cast<int>(sps.BatteryLifePercent);
        snap.charging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
        snap.statusText = snap.charging ? "Charging / AC" : "Discharging";
        return snap;
    }
    snap.statusText = "No battery detected (AC / desktop / VM)";
#endif
    return snap;
}

TemperatureSnapshot getTemperatureSnapshot() {
    TemperatureSnapshot snap;
#if defined(__linux__)
    std::error_code ec;
    const std::filesystem::path tzDir("/sys/class/thermal");
    if (!std::filesystem::exists(tzDir, ec)) {
        snap.note = "No thermal sensors exposed on this system.";
        return snap;
    }
    for (const auto& entry : std::filesystem::directory_iterator(tzDir, ec)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("thermal_zone")) continue;
        std::ifstream tempIn(entry.path() / "temp");
        long milliC = 0;
        if (!(tempIn >> milliC) || milliC <= -10000 || milliC >= 150000) continue;
        std::string label = name;
        std::ifstream typeIn(entry.path() / "type");
        std::string t;
        if (std::getline(typeIn, t)) {
            t = trimAsciiLocal(t);
            if (!t.empty()) label = t;
        }
        snap.readings.push_back({label, static_cast<double>(milliC) / 1000.0});
        if (snap.readings.size() >= 12) break;
    }
    if (!snap.readings.empty()) {
        snap.supported = true;
    } else {
        snap.note = "No readable thermal zones found (common in VMs/containers).";
    }
#elif defined(__APPLE__)
    snap.note = "CPU temperature reading requires platform SMC tools (not bundled to stay zero-dependency).";
#elif defined(_WIN32)
    snap.note = "CPU temperature reading requires privileged WMI/vendor drivers (not bundled to stay read-only and zero-dependency).";
#endif
    return snap;
}

namespace {

bool isSafeHostnameInternal(std::string_view host) noexcept {
    if (host.empty() || host.size() > 253) return false;
    if (host.front() == '-' || host.back() == '-' || host.front() == '.') return false;
    for (unsigned char c : host) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

#if defined(_WIN32)
struct ScopedWinsock {
    bool ok{false};
    ScopedWinsock() {
        WSADATA wsa{};
        ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    }
    ~ScopedWinsock() {
        if (ok) WSACleanup();
    }
};
#endif

} // namespace

std::vector<LocalIpEntry> getLocalIpAddresses() {
    std::vector<LocalIpEntry> entries;
#if defined(_WIN32)
    ScopedWinsock wsa;
    if (!wsa.ok) return entries;
    ULONG bufLen = 15000;
    std::vector<unsigned char> buffer(bufLen);
    auto* addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
    ULONG ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr, addrs, &bufLen);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(bufLen);
        addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
        ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr, addrs, &bufLen);
    }
    if (ret != NO_ERROR) return entries;
    for (auto* cur = addrs; cur != nullptr; cur = cur->Next) {
        if (cur->OperStatus != IfOperStatusUp || cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        std::string iface = cur->AdapterName ? cur->AdapterName : "adapter";
        for (auto* ua = cur->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
            if (!ua->Address.lpSockaddr) continue;
            char ipBuf[INET6_ADDRSTRLEN]{};
            const int fam = ua->Address.lpSockaddr->sa_family;
            if (fam == AF_INET) {
                auto* sin = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
                if (inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) {
                    entries.push_back({iface, "IPv4", ipBuf});
                }
            } else if (fam == AF_INET6) {
                auto* sin6 = reinterpret_cast<sockaddr_in6*>(ua->Address.lpSockaddr);
                if (IN6_IS_ADDR_LINKLOCAL(&sin6->sin6_addr)) continue;
                if (inet_ntop(AF_INET6, &sin6->sin6_addr, ipBuf, sizeof(ipBuf))) {
                    entries.push_back({iface, "IPv6", ipBuf});
                }
            }
        }
    }
#else
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) != 0 || !ifaddr) return entries;
    for (auto* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr) continue;
        const std::string iface = ifa->ifa_name ? ifa->ifa_name : "";
        if (iface == "lo" || iface == "lo0") continue;
        char ipBuf[INET6_ADDRSTRLEN]{};
        const int fam = ifa->ifa_addr->sa_family;
        if (fam == AF_INET) {
            auto* sin = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
            if (inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) {
                entries.push_back({iface, "IPv4", ipBuf});
            }
        } else if (fam == AF_INET6) {
            auto* sin6 = reinterpret_cast<sockaddr_in6*>(ifa->ifa_addr);
            if (IN6_IS_ADDR_LINKLOCAL(&sin6->sin6_addr)) continue;
            if (inet_ntop(AF_INET6, &sin6->sin6_addr, ipBuf, sizeof(ipBuf))) {
                entries.push_back({iface, "IPv6", ipBuf});
            }
        }
    }
    freeifaddrs(ifaddr);
#endif
    return entries;
}

DnsLookupResult resolveDnsHostname(const std::string& hostname) {
    DnsLookupResult res;
    res.host = trimAsciiLocal(hostname);
    if (!isSafeHostnameInternal(res.host)) {
        res.error = "Invalid hostname. Only letters, digits, '.', and '-' are allowed.";
        return res;
    }
#if defined(_WIN32)
    ScopedWinsock wsa;
    if (!wsa.ok) {
        res.error = "WSAStartup failed.";
        return res;
    }
#endif
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* info = nullptr;
    const int gai = getaddrinfo(res.host.c_str(), nullptr, &hints, &info);
    if (gai != 0) {
        res.error = gai_strerror(gai);
        return res;
    }
    for (auto* p = info; p != nullptr; p = p->ai_next) {
        char ipBuf[INET6_ADDRSTRLEN]{};
        const char* conv = nullptr;
        if (p->ai_family == AF_INET) {
            auto* sin = reinterpret_cast<sockaddr_in*>(p->ai_addr);
            conv = inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf));
        } else if (p->ai_family == AF_INET6) {
            auto* sin6 = reinterpret_cast<sockaddr_in6*>(p->ai_addr);
            conv = inet_ntop(AF_INET6, &sin6->sin6_addr, ipBuf, sizeof(ipBuf));
        }
        if (conv) {
            std::string addr(conv);
            bool seen = false;
            for (const auto& existing : res.addresses) {
                if (existing == addr) { seen = true; break; }
            }
            if (!seen) res.addresses.push_back(std::move(addr));
        }
        if (res.addresses.size() >= 12) break;
    }
    freeaddrinfo(info);
    res.ok = !res.addresses.empty();
    if (!res.ok) res.error = "No addresses returned.";
    return res;
}

ConnectivityResult checkInternetConnectivity(int timeoutMs) {
    ConnectivityResult res;
    if (timeoutMs <= 0) timeoutMs = 1500;
#if defined(_WIN32)
    ScopedWinsock wsa;
    if (!wsa.ok) {
        res.detail = "Winsock initialization failed.";
        return res;
    }
#endif
    struct Target { const char* ip; uint16_t port; const char* label; };
    static constexpr Target kTargets[] = {
        {"1.1.1.1", 443, "1.1.1.1:443"},
        {"8.8.8.8", 53, "8.8.8.8:53"}
    };

    for (const auto& t : kTargets) {
        const auto start = std::chrono::steady_clock::now();
        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(t.port);
        if (inet_pton(AF_INET, t.ip, &addr.sin_addr) != 1) continue;

#if defined(_WIN32)
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) continue;
        u_long nonBlocking = 1;
        ioctlsocket(s, FIONBIO, &nonBlocking);
        int rc = connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        bool connected = (rc == 0);
        if (!connected && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            timeval tv{};
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            if (select(0, nullptr, &wfds, nullptr, &tv) > 0) {
                int soErr = 0;
                int soLen = sizeof(soErr);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &soLen) == 0 && soErr == 0) {
                    connected = true;
                }
            }
        }
        closesocket(s);
#else
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) continue;
        int flags = fcntl(s, F_GETFL, 0);
        if (flags >= 0) (void)fcntl(s, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        bool connected = (rc == 0);
        if (!connected && errno == EINPROGRESS) {
            struct pollfd pfd{};
            pfd.fd = s;
            pfd.events = POLLOUT;
            if (poll(&pfd, 1, timeoutMs) > 0) {
                int soErr = 0;
                socklen_t soLen = sizeof(soErr);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, &soErr, &soLen) == 0 && soErr == 0) {
                    connected = true;
                }
            }
        }
        close(s);
#endif
        if (connected) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
            res.online = true;
            res.target = t.label;
            res.latencyMs = static_cast<long>(elapsed);
            res.detail = "TCP reachability confirmed";
            return res;
        }
    }
    res.detail = "Could not reach public TCP endpoints within timeout (offline or firewalled).";
    return res;
}

bool getListeningPortsSnapshot(std::string& output, std::string& sourceCmd) {
    output.clear();
#if defined(_WIN32)
    sourceCmd = "netstat -ano";
    if (executeReadOnlyArgv({"netstat", "-ano"}, output, 3000, 32768) == 0 && !output.empty()) {
        std::istringstream iss(output);
        std::string line;
        std::ostringstream filtered;
        int count = 0;
        while (std::getline(iss, line) && count < 30) {
            if (line.find("LISTENING") != std::string::npos || line.find("Proto") != std::string::npos) {
                filtered << line << "\n";
                ++count;
            }
        }
        if (!filtered.str().empty()) output = filtered.str();
        return true;
    }
    return false;
#elif defined(__APPLE__)
    sourceCmd = "lsof -iTCP -sTCP:LISTEN -P -n";
    return executeReadOnlyArgv({"lsof", "-iTCP", "-sTCP:LISTEN", "-P", "-n"}, output, 3000, 32768) == 0 && !output.empty();
#else
    if (findExecutableInPath("ss")) {
        sourceCmd = "ss -tln";
        if (executeReadOnlyArgv({"ss", "-tln"}, output, 3000, 32768) == 0 && !output.empty()) return true;
    }
    if (findExecutableInPath("lsof")) {
        sourceCmd = "lsof -iTCP -sTCP:LISTEN -P -n";
        if (executeReadOnlyArgv({"lsof", "-iTCP", "-sTCP:LISTEN", "-P", "-n"}, output, 3000, 32768) == 0 && !output.empty()) return true;
    }
    sourceCmd = "ss -tln | lsof -iTCP -sTCP:LISTEN -P -n";
    output = "Neither `ss` nor `lsof` is available on this system.";
    return false;
#endif
}

bool getTopProcessesSnapshot(std::string& output, std::string& sourceCmd, size_t limit) {
    output.clear();
    if (limit == 0) limit = 5;
#if defined(_WIN32)
    sourceCmd = "tasklist /FO CSV /NH";
    std::string raw;
    if (executeReadOnlyArgv({"tasklist", "/FO", "CSV", "/NH"}, raw, 3000, 65536) == 0 && !raw.empty()) {
        std::istringstream iss(raw);
        std::string line;
        std::ostringstream out;
        size_t count = 0;
        while (std::getline(iss, line) && count < limit) {
            if (!trimAsciiLocal(line).empty()) {
                out << line << "\n";
                ++count;
            }
        }
        output = out.str();
        return !output.empty();
    }
    return false;
#elif defined(__APPLE__)
    sourceCmd = "ps -Ao pid,comm,pcpu,pmem -r";
    std::string raw;
    if (executeReadOnlyArgv({"ps", "-Ao", "pid,comm,pcpu,pmem", "-r"}, raw, 3000, 32768) == 0 && !raw.empty()) {
        std::istringstream iss(raw);
        std::string line;
        std::ostringstream out;
        size_t lines = 0;
        while (std::getline(iss, line) && lines <= limit) {
            out << line << "\n";
            ++lines;
        }
        output = out.str();
        return true;
    }
    return false;
#else
    sourceCmd = "ps -eo pid,comm,pcpu,pmem --sort=-pcpu";
    std::string raw;
    if (executeReadOnlyArgv({"ps", "-eo", "pid,comm,pcpu,pmem", "--sort=-pcpu"}, raw, 3000, 32768) == 0 && !raw.empty()) {
        std::istringstream iss(raw);
        std::string line;
        std::ostringstream out;
        size_t lines = 0;
        while (std::getline(iss, line) && lines <= limit) {
            out << line << "\n";
            ++lines;
        }
        output = out.str();
        return true;
    }
    return false;
#endif
}

bool getTopProcessesByRamSnapshot(std::string& output, std::string& sourceCmd, size_t limit) {
    output.clear();
    if (limit == 0) limit = 5;
#if defined(_WIN32)
    sourceCmd = "tasklist /FO CSV /NH (sorted by memory)";
    std::string raw;
    if (executeReadOnlyArgv({"tasklist", "/FO", "CSV", "/NH"}, raw, 3000, 65536) == 0 && !raw.empty()) {
        struct ProcRow { uint64_t kb{0}; std::string line; };
        std::vector<ProcRow> rows;
        std::istringstream iss(raw);
        std::string line;
        while (std::getline(iss, line)) {
            line = trimAsciiLocal(line);
            if (line.empty()) continue;
            // Last quoted CSV column is memory usage e.g. "123,456 K"
            uint64_t kb = 0;
            const auto lastQuote = line.rfind('"');
            if (lastQuote != std::string::npos && lastQuote > 0) {
                const auto prevQuote = line.rfind('"', lastQuote - 1);
                if (prevQuote != std::string::npos) {
                    std::string memCol = line.substr(prevQuote + 1, lastQuote - prevQuote - 1);
                    std::string digits;
                    for (char ch : memCol) {
                        if (ch >= '0' && ch <= '9') digits.push_back(ch);
                    }
                    if (!digits.empty()) {
                        try { kb = std::stoull(digits); } catch (...) { kb = 0; }
                    }
                }
            }
            rows.push_back({kb, line});
        }
        std::sort(rows.begin(), rows.end(), [](const ProcRow& a, const ProcRow& b) { return a.kb > b.kb; });
        if (rows.size() > limit) rows.resize(limit);
        std::ostringstream out;
        for (const auto& r : rows) out << r.line << "\n";
        output = out.str();
        return !output.empty();
    }
    return false;
#elif defined(__APPLE__)
    sourceCmd = "ps -Ao pid,comm,pmem,pcpu -m";
    std::string raw;
    if (executeReadOnlyArgv({"ps", "-Ao", "pid,comm,pmem,pcpu", "-m"}, raw, 3000, 32768) == 0 && !raw.empty()) {
        std::istringstream iss(raw);
        std::string line;
        std::ostringstream out;
        size_t lines = 0;
        while (std::getline(iss, line) && lines <= limit) {
            out << line << "\n";
            ++lines;
        }
        output = out.str();
        return true;
    }
    return false;
#else
    sourceCmd = "ps -eo pid,comm,pmem,pcpu --sort=-pmem";
    std::string raw;
    if (executeReadOnlyArgv({"ps", "-eo", "pid,comm,pmem,pcpu", "--sort=-pmem"}, raw, 3000, 32768) == 0 && !raw.empty()) {
        std::istringstream iss(raw);
        std::string line;
        std::ostringstream out;
        size_t lines = 0;
        while (std::getline(iss, line) && lines <= limit) {
            out << line << "\n";
            ++lines;
        }
        output = out.str();
        return true;
    }
    return false;
#endif
}

GpuSnapshot getGpuSnapshot() {
    GpuSnapshot snap;

    // 1. Try NVIDIA SMI first on all platforms (exact VRAM, driver, temp)
    std::string nvsmiOut;
#if defined(_WIN32)
    const bool hasNvSmi = (executeReadOnlyArgv(
        {"nvidia-smi",
         "--query-gpu=name,memory.total,memory.used,memory.free,driver_version,temperature.gpu",
         "--format=csv,noheader,nounits"},
        nvsmiOut, 2000, 16384) == 0);
#else
    const bool hasNvSmi = findExecutableInPath("nvidia-smi") &&
        (executeReadOnlyArgv(
            {"nvidia-smi",
             "--query-gpu=name,memory.total,memory.used,memory.free,driver_version,temperature.gpu",
             "--format=csv,noheader,nounits"},
            nvsmiOut, 2000, 16384) == 0);
#endif
    if (hasNvSmi && !trimAsciiLocal(nvsmiOut).empty()) {
        snap.sourceCmd = "nvidia-smi --query-gpu=name,memory.total,memory.used,memory.free,driver_version,temperature.gpu --format=csv,noheader,nounits";
        std::istringstream iss(nvsmiOut);
        std::string line;
        while (std::getline(iss, line)) {
            line = trimAsciiLocal(line);
            if (line.empty()) continue;
            std::vector<std::string> cols;
            std::istringstream ls(line);
            std::string col;
            while (std::getline(ls, col, ',')) cols.push_back(trimAsciiLocal(col));
            if (cols.empty()) continue;
            GpuEntry e;
            e.name = cols[0];
            auto parseMb = [](const std::string& s, bool& has, uint64_t& outBytes) {
                try {
                    const uint64_t mb = std::stoull(s);
                    has = true;
                    outBytes = mb * 1024ULL * 1024ULL;
                } catch (...) {}
            };
            if (cols.size() > 1) parseMb(cols[1], e.hasVramTotal, e.vramTotalBytes);
            if (cols.size() > 2) parseMb(cols[2], e.hasVramUsed, e.vramUsedBytes);
            if (cols.size() > 3) parseMb(cols[3], e.hasVramFree, e.vramFreeBytes);
            if (cols.size() > 4 && cols[4] != "[N/A]") e.driverVersion = cols[4];
            if (cols.size() > 5) {
                try { e.tempC = std::stoi(cols[5]); e.hasTempC = true; } catch (...) {}
            }
            snap.gpus.push_back(std::move(e));
        }
        if (!snap.gpus.empty()) {
            snap.supported = true;
            return snap;
        }
    }

#if defined(_WIN32)
    snap.sourceCmd = "Native DXGI: CreateDXGIFactory1 / EnumAdapters1";
    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
        IDXGIAdapter1* adapter = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                GpuEntry e;
                const int len = WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nullptr, 0, nullptr, nullptr);
                if (len > 1) {
                    e.name.resize(static_cast<size_t>(len - 1));
                    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, e.name.data(), len - 1, nullptr, nullptr);
                } else {
                    e.name = "Unknown GPU";
                }
                if (desc.DedicatedVideoMemory > 0) {
                    e.hasVramTotal = true;
                    e.vramTotalBytes = static_cast<uint64_t>(desc.DedicatedVideoMemory);
                } else if (desc.SharedSystemMemory > 0) {
                    e.hasVramTotal = true;
                    e.vramTotalBytes = static_cast<uint64_t>(desc.SharedSystemMemory);
                    e.driverVersion = "Shared system memory";
                }
                snap.gpus.push_back(std::move(e));
            }
            adapter->Release();
        }
        factory->Release();
        if (!snap.gpus.empty()) {
            snap.supported = true;
            return snap;
        }
    }
    snap.note = "No hardware GPU adapters reported by DXGI.";
#elif defined(__APPLE__)
    snap.sourceCmd = "system_profiler SPDisplaysDataType";
    std::string raw;
    if (executeReadOnlyArgv({"system_profiler", "SPDisplaysDataType"}, raw, 3000, 32768) == 0 && !raw.empty()) {
        std::istringstream iss(raw);
        std::string line;
        GpuEntry current;
        bool inEntry = false;
        while (std::getline(iss, line)) {
            const std::string t = trimAsciiLocal(line);
            if (t.starts_with("Chipset Model:")) {
                if (inEntry) snap.gpus.push_back(std::move(current));
                current = GpuEntry{};
                current.name = trimAsciiLocal(t.substr(14));
                inEntry = true;
            } else if (inEntry && (t.starts_with("VRAM (Total):") || t.starts_with("VRAM (Dynamic, Max):"))) {
                const auto colon = t.find(':');
                if (colon != std::string::npos) {
                    current.driverVersion = trimAsciiLocal(t.substr(colon + 1));
                }
            }
        }
        if (inEntry) snap.gpus.push_back(std::move(current));
        if (!snap.gpus.empty()) {
            snap.supported = true;
            return snap;
        }
    }
    snap.note = "Could not query GPU info via system_profiler.";
#else
    snap.sourceCmd = "Native Linux: /sys/class/drm + lspci";
    std::error_code ec;
    const std::filesystem::path drmDir("/sys/class/drm");
    if (std::filesystem::exists(drmDir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(drmDir, ec)) {
            const std::string name = entry.path().filename().string();
            if (!name.starts_with("card") || name.find('-') != std::string::npos) continue;
            const auto devDir = entry.path() / "device";
            if (!std::filesystem::exists(devDir, ec)) continue;
            GpuEntry g;
            g.name = name;
            std::ifstream uevent(devDir / "uevent");
            std::string uline;
            while (std::getline(uevent, uline)) {
                if (uline.starts_with("DRIVER=")) {
                    g.driverVersion = trimAsciiLocal(uline.substr(7));
                } else if (uline.starts_with("PCI_SLOT_NAME=")) {
                    g.name = trimAsciiLocal(uline.substr(14));
                }
            }
            std::ifstream vramTotal(devDir / "mem_info_vram_total");
            uint64_t vt = 0;
            if (vramTotal >> vt && vt > 0) {
                g.hasVramTotal = true;
                g.vramTotalBytes = vt;
            }
            std::ifstream vramUsed(devDir / "mem_info_vram_used");
            uint64_t vu = 0;
            if (vramUsed >> vu) {
                g.hasVramUsed = true;
                g.vramUsedBytes = vu;
                if (g.hasVramTotal && g.vramTotalBytes >= vu) {
                    g.hasVramFree = true;
                    g.vramFreeBytes = g.vramTotalBytes - vu;
                }
            }
            snap.gpus.push_back(std::move(g));
        }
    }

    // Enrich or replace generic DRM slot names using lspci if available
    if (findExecutableInPath("lspci")) {
        std::string pciOut;
        if (executeReadOnlyArgv({"lspci"}, pciOut, 2000, 32768) == 0 && !pciOut.empty()) {
            std::vector<std::string> gpuLines;
            std::istringstream iss(pciOut);
            std::string line;
            while (std::getline(iss, line)) {
                if (line.find("VGA compatible controller") != std::string::npos ||
                    line.find("3D controller") != std::string::npos ||
                    line.find("Display controller") != std::string::npos) {
                    const auto pos = line.find(": ");
                    gpuLines.push_back(trimAsciiLocal(pos == std::string::npos ? line : line.substr(pos + 2)));
                }
            }
            if (!gpuLines.empty()) {
                if (snap.gpus.empty()) {
                    for (const auto& name : gpuLines) {
                        GpuEntry e;
                        e.name = name;
                        snap.gpus.push_back(std::move(e));
                    }
                } else {
                    for (size_t i = 0; i < snap.gpus.size() && i < gpuLines.size(); ++i) {
                        snap.gpus[i].name = gpuLines[i];
                    }
                }
            }
        }
    }

    if (!snap.gpus.empty()) {
        snap.supported = true;
    } else {
        snap.note = "No GPU information exposed via nvidia-smi, /sys/class/drm, or lspci.";
    }
#endif
    return snap;
}

std::vector<DiskSnapshot> getAllDisksSnapshot() {
    std::vector<DiskSnapshot> disks;
#if defined(_WIN32)
    DWORD needed = GetLogicalDriveStringsW(0, nullptr);
    if (needed > 0) {
        std::wstring buf(static_cast<size_t>(needed) + 1, L'\0');
        DWORD got = GetLogicalDriveStringsW(needed, buf.data());
        const wchar_t* p = buf.c_str();
        while (got > 0 && *p != L'\0') {
            auto snap = getDiskSnapshot(std::filesystem::path(p));
            if (snap.ok && snap.totalBytes > 0) disks.push_back(std::move(snap));
            p += std::wcslen(p) + 1;
        }
    }
#elif defined(__APPLE__)
    struct statfs* mounts = nullptr;
    const int count = getmntinfo(&mounts, MNT_NOWAIT);
    for (int i = 0; i < count; ++i) {
        const std::string fsType = mounts[i].f_fstypename;
        const std::string mnt = mounts[i].f_mntonname;
        if (fsType == "devfs" || fsType == "autofs" || mnt.starts_with("/System/Volumes/VM")) continue;
        auto snap = getDiskSnapshot(mnt);
        if (snap.ok && snap.totalBytes > 0) {
            bool dup = false;
            for (const auto& d : disks) {
                if (d.path == snap.path) { dup = true; break; }
            }
            if (!dup) disks.push_back(std::move(snap));
        }
        if (disks.size() >= 12) break;
    }
#else
    std::ifstream in("/proc/mounts");
    std::string dev, mnt, fstype;
    std::string rest;
    while (in >> dev >> mnt >> fstype) {
        std::getline(in, rest);
        if (!dev.starts_with("/dev/")) continue;
        if (mnt.starts_with("/snap/") || fstype == "squashfs" || fstype == "tmpfs" || fstype == "devtmpfs") continue;
        auto snap = getDiskSnapshot(mnt);
        if (!snap.ok || snap.totalBytes == 0) continue;
        bool dup = false;
        for (const auto& d : disks) {
            if (d.path == snap.path) { dup = true; break; }
        }
        if (!dup) disks.push_back(std::move(snap));
        if (disks.size() >= 12) break;
    }
#endif
    if (disks.empty()) {
        auto fallback = getDiskSnapshot();
        if (fallback.ok) disks.push_back(std::move(fallback));
    }
    return disks;
}

HostUserSnapshot getHostUserSnapshot() {
    HostUserSnapshot snap;
#if defined(_WIN32)
    char hostBuf[256]{};
    DWORD hostLen = sizeof(hostBuf);
    if (GetComputerNameA(hostBuf, &hostLen)) snap.hostname = hostBuf;
    if (const char* u = std::getenv("USERNAME"); u && *u) snap.username = u;
    if (const char* s = std::getenv("COMSPEC"); s && *s) snap.shell = s;
    snap.desktop = "Windows Desktop";
#else
    char hostBuf[256]{};
    if (gethostname(hostBuf, sizeof(hostBuf) - 1) == 0) {
        hostBuf[sizeof(hostBuf) - 1] = '\0';
        snap.hostname = hostBuf;
    }
    if (const char* u = std::getenv("USER"); u && *u) {
        snap.username = u;
    } else if (struct passwd* pw = getpwuid(getuid()); pw && pw->pw_name) {
        snap.username = pw->pw_name;
    }
    if (const char* s = std::getenv("SHELL"); s && *s) snap.shell = s;
    if (const char* d = std::getenv("XDG_CURRENT_DESKTOP"); d && *d) snap.desktop = d;
#if defined(__APPLE__)
    if (snap.desktop.empty()) snap.desktop = "macOS Aqua";
#endif
    if (const char* t = std::getenv("TERM"); t && *t) snap.term = t;
#endif
    if (snap.hostname.empty()) snap.hostname = "unknown";
    if (snap.username.empty()) snap.username = "unknown";
    return snap;
}

bool getActiveConnectionsSnapshot(std::string& output, std::string& sourceCmd) {
    output.clear();
#if defined(_WIN32)
    sourceCmd = "netstat -an";
    if (executeReadOnlyArgv({"netstat", "-an"}, output, 3000, 32768) == 0 && !output.empty()) {
        std::istringstream iss(output);
        std::string line;
        std::ostringstream filtered;
        int count = 0;
        while (std::getline(iss, line) && count < 30) {
            if (line.find("ESTABLISHED") != std::string::npos || line.find("Proto") != std::string::npos) {
                filtered << line << "\n";
                ++count;
            }
        }
        output = filtered.str().empty() ? output.substr(0, 2000) : filtered.str();
        return true;
    }
    return false;
#elif defined(__APPLE__)
    sourceCmd = "lsof -i -P -n";
    return executeReadOnlyArgv({"lsof", "-i", "-P", "-n"}, output, 3000, 32768) == 0 && !output.empty();
#else
    if (findExecutableInPath("ss")) {
        sourceCmd = "ss -tun state established";
        if (executeReadOnlyArgv({"ss", "-tun", "state", "established"}, output, 3000, 32768) == 0) {
            if (trimAsciiLocal(output).empty()) output = "(No established connections)";
            return true;
        }
    }
    if (findExecutableInPath("lsof")) {
        sourceCmd = "lsof -i -P -n";
        if (executeReadOnlyArgv({"lsof", "-i", "-P", "-n"}, output, 3000, 32768) == 0) return true;
    }
    sourceCmd = "ss -tun | lsof -i -P -n";
    output = "Neither `ss` nor `lsof` is available.";
    return false;
#endif
}

std::vector<std::string> getDnsServersSnapshot(std::string& sourceCmd) {
    std::vector<std::string> servers;
#if defined(_WIN32)
    sourceCmd = "Native Win32: GetNetworkParams";
    ULONG bufLen = sizeof(FIXED_INFO);
    std::vector<unsigned char> buf(bufLen);
    auto* fi = reinterpret_cast<PFIXED_INFO>(buf.data());
    if (GetNetworkParams(fi, &bufLen) == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufLen);
        fi = reinterpret_cast<PFIXED_INFO>(buf.data());
    }
    if (GetNetworkParams(fi, &bufLen) == NO_ERROR) {
        for (IP_ADDR_STRING* ip = &fi->DnsServerList; ip != nullptr; ip = ip->Next) {
            std::string addr = trimAsciiLocal(ip->IpAddress.String);
            if (!addr.empty() && addr != "0.0.0.0") servers.push_back(std::move(addr));
        }
    }
#elif defined(__APPLE__)
    sourceCmd = "scutil --dns";
    std::string raw;
    if (executeReadOnlyArgv({"scutil", "--dns"}, raw, 2000, 16384) == 0) {
        std::istringstream iss(raw);
        std::string line;
        while (std::getline(iss, line)) {
            const std::string t = trimAsciiLocal(line);
            if (t.starts_with("nameserver[")) {
                const auto colon = t.find(':');
                if (colon != std::string::npos) {
                    std::string ns = trimAsciiLocal(t.substr(colon + 1));
                    bool seen = false;
                    for (const auto& s : servers) if (s == ns) { seen = true; break; }
                    if (!seen && !ns.empty()) servers.push_back(std::move(ns));
                }
            }
        }
    }
#else
    sourceCmd = "Native Linux: /etc/resolv.conf";
    std::ifstream in("/etc/resolv.conf");
    std::string line;
    while (std::getline(in, line)) {
        const std::string t = trimAsciiLocal(line);
        if (t.starts_with("nameserver ")) {
            std::string ns = trimAsciiLocal(t.substr(11));
            if (!ns.empty()) servers.push_back(std::move(ns));
        }
    }
#endif
    return servers;
}

std::vector<std::string> getInstalledDesktopAppsSnapshot(std::string& sourceCmd, size_t& outTotalCount, size_t maxDisplay) {
    outTotalCount = 0;
    std::vector<std::string> apps;
    std::set<std::string> seenLower;

    auto addUnique = [&](std::string name) {
        name = trimAsciiLocal(name);
        if (name.empty()) return;
        std::string lower = name;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (seenLower.insert(std::move(lower)).second) {
            apps.push_back(std::move(name));
        }
    };

#if defined(_WIN32)
    sourceCmd = "Native Win32 Registry: Uninstall keys (HKLM/HKCU)";
    auto scanUninstallKey = [&](HKEY root, const wchar_t* subKey) {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return;
        DWORD index = 0;
        wchar_t nameBuf[256]{};
        while (true) {
            DWORD nameLen = 256;
            if (RegEnumKeyExW(hKey, index++, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            HKEY hSub = nullptr;
            if (RegOpenKeyExW(hKey, nameBuf, 0, KEY_READ, &hSub) == ERROR_SUCCESS) {
                wchar_t valBuf[512]{};
                DWORD valSz = sizeof(valBuf);
                DWORD type = 0;
                if (RegQueryValueExW(hSub, L"DisplayName", nullptr, &type, reinterpret_cast<LPBYTE>(valBuf), &valSz) == ERROR_SUCCESS &&
                    (type == REG_SZ || type == REG_EXPAND_SZ) && valBuf[0] != L'\0') {
                    const int len = WideCharToMultiByte(CP_UTF8, 0, valBuf, -1, nullptr, 0, nullptr, nullptr);
                    if (len > 1) {
                        std::string utf8(static_cast<size_t>(len - 1), '\0');
                        WideCharToMultiByte(CP_UTF8, 0, valBuf, -1, utf8.data(), len - 1, nullptr, nullptr);
                        addUnique(std::move(utf8));
                    }
                }
                RegCloseKey(hSub);
            }
        }
        RegCloseKey(hKey);
    };
    scanUninstallKey(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall");
    scanUninstallKey(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall");
    scanUninstallKey(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall");
#elif defined(__APPLE__)
    sourceCmd = "Native C++: /Applications, /System/Applications, ~/Applications";
    const std::vector<std::filesystem::path> dirs = {
        "/Applications",
        "/System/Applications",
        getHomeDirectory() / "Applications"
    };
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (entry.path().extension() == ".app") {
                addUnique(entry.path().stem().string());
            }
        }
    }
#else
    sourceCmd = "Native C++: XDG .desktop entries (/usr/share, ~/.local/share, flatpak, snap)";
    const std::vector<std::filesystem::path> dirs = {
        "/usr/share/applications",
        "/usr/local/share/applications",
        getHomeDirectory() / ".local/share/applications",
        "/var/lib/flatpak/exports/share/applications",
        getHomeDirectory() / ".local/share/flatpak/exports/share/applications",
        "/var/lib/snapd/desktop/applications"
    };
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (entry.path().extension() != ".desktop") continue;
            std::ifstream in(entry.path());
            if (!in.is_open()) continue;
            bool inDesktopEntry = false;
            bool hidden = false;
            bool isApp = true;
            std::string appName;
            std::string line;
            while (std::getline(in, line)) {
                const std::string t = trimAsciiLocal(line);
                if (t.empty() || t[0] == '#') continue;
                if (t.front() == '[') {
                    if (inDesktopEntry) break;
                    inDesktopEntry = (t == "[Desktop Entry]");
                    continue;
                }
                if (!inDesktopEntry) continue;
                if (t.starts_with("Name=") && appName.empty()) {
                    appName = trimAsciiLocal(t.substr(5));
                } else if (t == "NoDisplay=true" || t == "Hidden=true") {
                    hidden = true;
                } else if (t.starts_with("Type=")) {
                    isApp = (trimAsciiLocal(t.substr(5)) == "Application");
                }
            }
            if (!hidden && isApp && !appName.empty()) {
                addUnique(std::move(appName));
            }
        }
    }
#endif

    std::sort(apps.begin(), apps.end(), [](const std::string& a, const std::string& b) {
        std::string la = a, lb = b;
        for (char& c : la) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (char& c : lb) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return la < lb;
    });
    outTotalCount = apps.size();
    if (maxDisplay > 0 && apps.size() > maxDisplay) {
        apps.resize(maxDisplay);
    }
    return apps;
}

} // namespace ulwai::platform
