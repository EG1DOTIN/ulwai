/**
 * @file LocalQuerySolver.hpp
 * @brief Cross-platform, offline, read-only Live Local Query Solver with consent metadata.
 *
 * Provides a two-step API so callers can ALWAYS display the exact `commandPreview`
 * and ask user consent (`local_query_policy == "ask"`) before running anything:
 *   1. `matchLocalQuery(prompt, bypassExact)` -> `LocalMatch` (zero side effects)
 *   2. `executeLocalTask(match)` -> `LocalQueryResult`
 *
 * Only strictly read-only allow-listed tasks exist here. Write/delete/sudo/arbitrary
 * commands are never handled here (those belong in Shell Mode with confirmation).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulwai::local {

enum class LocalQueryPolicy {
    Ask,
    Auto,
    Off
};

[[nodiscard]] LocalQueryPolicy parseLocalQueryPolicy(std::string_view value) noexcept;
[[nodiscard]] std::string_view localQueryPolicyToId(LocalQueryPolicy policy) noexcept;

enum class MatchKind {
    None,
    Exact,
    ContextOnly
};

enum class LocalTaskId {
    None,
    // Phase 1: Date, Time & Pure C++ Utilities
    CurrentTimeDate,
    WorldClock,
    UnixTimestamp,
    DaysUntilDate,
    Calculate,
    ConvertBase,
    ConvertUnits,
    TextStats,
    Base64Encode,
    Base64Decode,
    GenerateUuid,
    FormatJson,
    Sha256Hash,
    // Phase 2: Read-Only System & Hardware Snapshots
    RamUsage,
    CpuInfo,
    DiskSpace,
    OsUptime,
    BatteryStatus,
    Temperatures,
    // Phase 3: Read-Only Network, Developer & Process Info
    LocalIp,
    DnsLookup,
    OnlineCheck,
    ListeningPorts,
    FolderSummary,
    LargestFiles,
    ProjectStats,
    ToolVersions,
    GitSummary,
    TopProcesses,
    // Phase 4: Path-Based File Inspection & Checksum
    FileInfo,
    FileSha256,
    RecentFiles,
    // Phase 5: GPU/VRAM, Tiered System Details & Extra Utilities
    GpuInfo,
    SystemDetailsSmall,
    SystemDetailsMedium,
    SystemDetailsFull,
    AllDisks,
    TopRamProcesses,
    HostUserInfo,
    PcHealth,
    ActiveConnections,
    DnsServers,
    GitLog,
    GitBranches,
    DateDiff,
    UrlEncode,
    UrlDecode,
    GeneratePassword,
    CompareHash,
    InstalledApps
};

enum class PathPickerKind {
    None,
    Directory,
    File
};

struct LocalTaskSpec {
    LocalTaskId id{LocalTaskId::None};
    std::string_view category;
    std::string_view label;
    std::string_view samplePrompt;
    std::string_view commandPreview;
    bool needsInput{false};
    PathPickerKind pickerKind{PathPickerKind::None};
    std::string_view promptPrefix;
};

struct LocalMatch {
    MatchKind kind{MatchKind::None};
    LocalTaskId taskId{LocalTaskId::None};
    std::string label;
    std::string commandPreview;
    std::string argument;
};

struct LocalQueryResult {
    bool ok{false};
    std::string output;
    std::string commandPreview;
    std::string contextSnippet;
};

/**
 * @brief Returns the predefined Quick Tasks catalog (single source of truth for GUI & CLI).
 */
[[nodiscard]] const std::vector<LocalTaskSpec>& getPredefinedLocalTasks();

struct AiShellTaskSpec {
    std::string_view category;
    std::string_view label;
    std::string_view templatePrompt;
    std::string_view hint;
    bool needsInput{true};
    bool prefersTerminal{false};
};

/**
 * @brief Returns curated AI Shell Mode Quick Tasks (always require user confirmation; never auto-run).
 */
[[nodiscard]] const std::vector<AiShellTaskSpec>& getAiShellTasks();

enum class PromptTargetMode {
    Chat,
    Code,
    Shell
};

struct AiPythonPromptSpec {
    std::string_view category;
    std::string_view label;
    std::string_view templatePrompt;
    std::string_view hint;
    PathPickerKind pickerKind{PathPickerKind::None};
    std::string_view promptPrefix;
    PromptTargetMode targetMode{PromptTargetMode::Code};
};

/**
 * @brief Returns curated cross-platform, stdlib-only Python 3 quick prompts (defaults to Code Mode;
 *        ULWAI never executes AI-generated Python automatically).
 */
[[nodiscard]] const std::vector<AiPythonPromptSpec>& getAiPythonPrompts();

struct AiPromptSpec {
    std::string_view category;
    std::string_view label;
    std::string_view templatePrompt;
    std::string_view hint;
    PromptTargetMode targetMode{PromptTargetMode::Chat};
};

/**
 * @brief Returns curated ready-made AI prompts for daily routines, engineering, life, and
 *        hard-to-write reasoning tasks (switches to Chat/Code/Shell mode automatically).
 */
[[nodiscard]] const std::vector<AiPromptSpec>& getReadyMadeAiPrompts();

/**
 * @brief Finds a task spec by ID (returns nullptr if not found).
 */
[[nodiscard]] const LocalTaskSpec* findLocalTaskSpec(LocalTaskId id) noexcept;

/**
 * @brief Classifies a prompt with zero side effects (no OS queries or subprocesses executed).
 * @param prompt User prompt text.
 * @param bypassExact True in Code/Shell modes so generation prompts are never intercepted.
 */
[[nodiscard]] LocalMatch matchLocalQuery(std::string_view prompt, bool bypassExact = false);

/**
 * @brief Executes an allow-listed read-only task after policy/consent check.
 */
[[nodiscard]] LocalQueryResult executeLocalTask(const LocalMatch& match);

/**
 * @brief Pure C++ helpers exposed for unit tests and reuse.
 */
[[nodiscard]] std::string computeSha256Hex(std::string_view data);
[[nodiscard]] bool computeFileSha256Hex(const std::filesystem::path& path,
                                        std::string& outHex,
                                        std::string& outError,
                                        uint64_t maxBytes = 256ULL * 1024ULL * 1024ULL);
[[nodiscard]] std::filesystem::path normalizeUserPath(std::string_view raw);
[[nodiscard]] std::string base64Encode(std::string_view input);
[[nodiscard]] bool base64Decode(std::string_view input, std::string& out);
[[nodiscard]] std::string generateUuidV4();
[[nodiscard]] bool evaluateArithmetic(std::string_view expr, double& outValue, std::string& outError);
[[nodiscard]] bool isValidHostname(std::string_view hostname) noexcept;
[[nodiscard]] bool isAllowListedTool(std::string_view toolName) noexcept;

} // namespace ulwai::local
