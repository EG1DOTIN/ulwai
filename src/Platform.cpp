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
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <pwd.h>
#include <fcntl.h>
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

} // namespace ulwai::platform
