/**
 * @file Platform.hpp
 * @brief Cross-Platform OS Abstraction Layer Declarations.
 *
 * Provides platform-independent directory paths, subprocess execution pipes,
 * system clipboard access, console UTF-8 initialization, and text editor launching.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ulwai::platform {

struct MemorySnapshot {
    bool ok{false};
    uint64_t totalBytes{0};
    uint64_t availableBytes{0};
    uint64_t usedBytes{0};
    uint64_t swapTotalBytes{0};
    uint64_t swapUsedBytes{0};
};

struct CpuSnapshot {
    bool ok{false};
    std::string model;
    unsigned int logicalCores{0};
    bool hasLoadAvg{false};
    double load1{0.0};
    double load5{0.0};
    double load15{0.0};
};

struct DiskSnapshot {
    bool ok{false};
    std::string path;
    uint64_t totalBytes{0};
    uint64_t availableBytes{0};
    uint64_t usedBytes{0};
};

struct OsUptimeSnapshot {
    bool ok{false};
    std::string osName;
    std::string kernel;
    std::string architecture;
    bool hasUptime{false};
    uint64_t uptimeSeconds{0};
};

struct BatterySnapshot {
    bool supported{false};
    int percent{-1};
    bool charging{false};
    std::string statusText;
};

struct TempReading {
    std::string label;
    double celsius{0.0};
};

struct TemperatureSnapshot {
    bool supported{false};
    std::vector<TempReading> readings;
    std::string note;
};

struct LocalIpEntry {
    std::string interfaceName;
    std::string family;
    std::string address;
};

struct DnsLookupResult {
    bool ok{false};
    std::string host;
    std::vector<std::string> addresses;
    std::string error;
};

struct ConnectivityResult {
    bool online{false};
    std::string target;
    long latencyMs{-1};
    std::string detail;
};

struct GpuEntry {
    std::string name;
    bool hasVramTotal{false};
    uint64_t vramTotalBytes{0};
    bool hasVramUsed{false};
    uint64_t vramUsedBytes{0};
    bool hasVramFree{false};
    uint64_t vramFreeBytes{0};
    std::string driverVersion;
    bool hasTempC{false};
    int tempC{0};
};

struct GpuSnapshot {
    bool supported{false};
    std::vector<GpuEntry> gpus;
    std::string sourceCmd;
    std::string note;
};

struct HostUserSnapshot {
    std::string hostname;
    std::string username;
    std::string shell;
    std::string desktop;
    std::string term;
};

[[nodiscard]] std::filesystem::path getHomeDirectory();
[[nodiscard]] std::filesystem::path getConfigDirectory();
[[nodiscard]] std::filesystem::path getHistoryDirectory();
[[nodiscard]] std::filesystem::path getDefaultConfigFilePath();

[[nodiscard]] int executeCommand(const std::string& command, std::string& output);
/**
 * @brief Executes an executable directly via argv (NO shell interpolation) with timeout and byte cap.
 */
[[nodiscard]] int executeReadOnlyArgv(const std::vector<std::string>& args,
                                      std::string& output,
                                      int timeoutMs = 3000,
                                      size_t maxBytes = 65536);

[[nodiscard]] bool openCommandInTerminal(const std::string& command);
[[nodiscard]] std::string getSystemEnvironmentSummary();
[[nodiscard]] MemorySnapshot getMemorySnapshot();
[[nodiscard]] CpuSnapshot getCpuSnapshot();
[[nodiscard]] DiskSnapshot getDiskSnapshot(const std::filesystem::path& path = {});
[[nodiscard]] OsUptimeSnapshot getOsUptimeSnapshot();
[[nodiscard]] BatterySnapshot getBatterySnapshot();
[[nodiscard]] TemperatureSnapshot getTemperatureSnapshot();
[[nodiscard]] std::vector<LocalIpEntry> getLocalIpAddresses();
[[nodiscard]] DnsLookupResult resolveDnsHostname(const std::string& hostname);
[[nodiscard]] ConnectivityResult checkInternetConnectivity(int timeoutMs = 1500);
[[nodiscard]] bool getListeningPortsSnapshot(std::string& output, std::string& sourceCmd);
[[nodiscard]] bool getTopProcessesSnapshot(std::string& output, std::string& sourceCmd, size_t limit = 5);
[[nodiscard]] bool getTopProcessesByRamSnapshot(std::string& output, std::string& sourceCmd, size_t limit = 5);
[[nodiscard]] GpuSnapshot getGpuSnapshot();
[[nodiscard]] std::vector<DiskSnapshot> getAllDisksSnapshot();
[[nodiscard]] HostUserSnapshot getHostUserSnapshot();
[[nodiscard]] bool getActiveConnectionsSnapshot(std::string& output, std::string& sourceCmd);
[[nodiscard]] std::vector<std::string> getDnsServersSnapshot(std::string& sourceCmd);
[[nodiscard]] std::vector<std::string> getInstalledDesktopAppsSnapshot(std::string& sourceCmd, size_t& outTotalCount, size_t maxDisplay = 200);

void copyToClipboard(const std::string& text);
void openFileInDefaultEditor(const std::filesystem::path& path);
void initConsole();

} // namespace ulwai::platform
