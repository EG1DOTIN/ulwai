# ULWAI v2.3.0 — Live Local Query Solver, AI Shell Tasks & 80 Ready-Made Prompts

**ULWAI v2.3.0** introduces a cross-platform, offline, consent-first **Live Local Query Solver** (`<1 ms`, `0` API tokens), terminal-only risk routing for elevated/high-risk shell commands, a **4-section Quick Tasks** hub with **42 AI Shell Tasks**, **18 stdlib-only Python prompts** (including **Automation & Cron Jobs**), **62 ready-made AI prompts**, automatic `Chat`/`Code`/`Shell` mode switching, a centered welcome hero, and a vertical prompt expander.

## New Features

### Live Local Query Solver (Offline, Read-Only, Consent-First)
- Added `include/ulwai/LocalQuerySolver.hpp` and `src/LocalQuerySolver.cpp` with strictly read-only, allow-listed tasks and zero shell interpolation.
- **Consent Policy (default: `ask`):** Displays the exact command/API preview (including resolved file/folder/repo path) with **Allow Once**, **Always Allow**, **Forward to AI (Shell Mode)**, and **Cancel**. Configurable in **Settings → Parameters**, CLI `--local-policy <ask|auto|off>`, and REPL `/local [ask|auto|off]`.
- **Date, Time & Pure C++ Utilities:** Current date/time, world clock, Unix timestamp, days until / days between two dates, safe recursive-descent calculator, base/unit conversions (including `c`/`f`), text stats, Base64 encode/decode, URL encode/decode, UUID v4, password generator (`std::random_device`), JSON validator/formatter, pure C++ FIPS 180-4 SHA-256 (in-memory & streaming file up to 256 MB), and constant-time hash comparison.
- **Cross-Platform System & Hardware Snapshots:** RAM/swap, CPU model/cores/load, **GPU / VRAM** (`nvidia-smi` → Linux `/sys/class/drm`+`lspci` / macOS `system_profiler` / Windows native **DXGI**), tiered **System Details (`small` / `medium` / `full`)**, disk space & all mounted drives, OS/kernel/uptime, host/user/env, PC health check, battery, Linux thermal zones (with graceful fallbacks), **List Installed Desktop Apps** (XDG `.desktop` / `/Applications` / Win32 Uninstall Registry), and top 5 CPU/RAM processes.
- **Network, Files & Developer Tasks:** Local IPs, validated DNS lookup & configured DNS servers, bounded 1.5s TCP connectivity check, listening ports, active connections, custom-path (`~`, quotes, prepositions + GUI **Browse File/Folder...**) `disk space`, `folder summary`, `largest files`, `project stats`, `recent files`, `file info`, `file sha256`, allow-listed tool versions (`cmake`, `g++`, `gcc`, `clang`, `python3`, `node`, `git`, `rustc`, `go`), and repo-selectable `git status` / `git log` / `git branches` (`git -C <repo>`).

### AI Shell Tasks & Terminal-Only Risk Routing
- Added `getAiShellTasks()` across 8 categories (apps, packages, downloads, archives, services/logs, network diagnostics, dev/Git/Docker, media) — always switches to **Shell Mode** and never auto-runs.
- Added `utils::classifyShellCommandRisk()` (`Normal`, `ElevatedOrInteractive`, `HighRisk`) and subcommand-aware package-manager checks in `include/ulwai/Utils.hpp` and `src/Utils.cpp`:
  - Read-only queries (e.g., `apt list`, `brew search`) remain inline.
  - Root/elevated/mutating package-manager/service/interactive commands and high-risk commands (`rm -rf`, `curl/wget | sh`, `git push --force`, etc.) are routed to **Open in Terminal only** (zero password handling inside ULWAI).

### Ready-Made Prompt Libraries (80 Prompts)
- **18 AI Python Prompts (Stdlib Only):** Data/configs (CSV/TSV, read-only SQLite, JSON diff, cleanup), files/logs (log analysis, archive preview, folder diff, SHA-256 duplicates, dry-run bulk rename), dev/utilities (regex extractor, AST outline, DST `zoneinfo`), and **Automation & Cron Jobs** (scheduled backup, cleanup, HTTP health monitor, daily digest, auto-organizer, cron/`launchd`/`schtasks` schedule builder).
- **62 Ready-Made AI Prompts** across 8 categories (writing, coding, architecture/DevOps, learning, planning, data/career, everyday life, extraordinary/meta-prompts).

### Desktop UI & UX Improvements
- **Centered Welcome Hero:** Moved **`Quick Tasks ▾`** into a centered 2-page `QStackedWidget` welcome screen (`chatStack_`) with 4 compact top-level submenus and zoom scaling.
- **Vertical Prompt Expander:** Added drag-to-resize grip bar (`PromptResizeHandle`), `34×34px` expand/collapse toggle button, and auto-fit expansion when inserting long prompt templates.
- **Automatic Mode Switching:** Selecting a Quick Task / Python / Ready-Made prompt automatically switches to the matching `Chat`, `Code`, or `Shell` mode.

## Cross-Platform & Safety Polish
- Added `ws2_32`, `iphlpapi`, `advapi32`, and `dxgi` to `WIN32` link libraries in `CMakeLists.txt`.
- Added explicit `#include <cwchar>` in `src/Platform.cpp` for strict MinGW/MSVC portability.
- Added `testLocalQuerySolver()` covering all phases, path normalization, streaming file SHA-256, GPU/system tiers, installed apps, `git -C` previews, risk classification, and prompt catalog integrity.

## Verification
- Built all targets cleanly with zero compiler errors or warnings.
- `ctest --test-dir build --output-on-failure` passed 100%.
- `git diff --check main...HEAD` clean.
