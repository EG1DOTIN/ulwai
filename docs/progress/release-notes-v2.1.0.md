# ULWAI v2.1.0 — Ultra-Lightweight AI Assistant

**ULWAI** is now officially **Ultra-Lightweight AI Assistant** (`ulw-ai-assistant`, with `ulwai` as the canonical command). This release delivers major stability, security, streaming, Shell Mode, and UI improvements while keeping typical desktop usage around **~40–90 MB RAM** (CLI **<15 MB**).

## ✨ New Features
- **Live Shell Mode Streaming:** Commands execute asynchronously via `QProcess` with real-time merged stdout/stderr output updated **in place** on the same command card (no duplicate cards), Stop/`Esc` cancellation, and no double confirmation for normal commands.
- **Smart Shell Assistance:** Automatically passes OS/distro/desktop/shell context to the AI, adds **`[Open in Terminal]`** on every command card, detects interactive/TUI/`sudo` commands (`top`, `htop`, `vim`, `nano`, `ssh`, `sudo`, etc.), and shows one-click **`[Fix with AI]`** when a command fails.
- **Per-Message AI Model Attribution:** Tracks and displays the exact provider/model on every assistant reply (e.g., `ChatGPT (gpt-4o-mini)`, `Anthropic (claude-3-5-sonnet)`, `Ollama (llama3)`), preserved across ChatGPT/LibreChat/ULWAI imports and exports (`model_slug` in JSON, plus Markdown/HTML labels).
- **Full-App Proportional Zoom:** `Ctrl+Scroll` / `Ctrl++` / `Ctrl+-` / `Ctrl+0` now scales the entire UI proportionally — header, logo, search bar, buttons, dropdowns, sidebar, chat, Settings, and About dialog — and persists your zoom setting.
- **Usability & Accessibility:** Added sidebar right-click **Rename Chat**, standard shortcuts (`Ctrl+N`, `Ctrl+F`, `Ctrl+,`, `Esc`), keyboard Tab navigation, editable model dropdown for OpenAI/Ollama, and fixed icon/logo loading when launched from any directory.

## 🛠️ Fixes & Security Hardening
- Fixed startup/shutdown race conditions, raw-`this` detached update thread crash, and stale-worker races on Stop; added cooperative `libcurl` cancellation and `curl_global_init` guard.
- Added HTTP error status checks, connection timeouts, newline-terminated streaming error preservation, and unified `OpenRouterClient` onto `OpenAIClient`.
- Hardened session IDs against path traversal, replaced shell-quoted editor launch with `fork`/`execvp`, enforced `0600` permissions on `config.json`, capped file attachments at 16 MB, sanitized Markdown link/image URL schemes, and added thread-safe timestamps & 5 MB log rotation.
- Fixed Windows clipboard UTF-8 support (`CF_UNICODETEXT`), `OLLAMA_HOST` slash normalization, UTF-8-safe auto-title truncation, atomic session saves, `index.json` metadata caching, Python `**` code detection, and `deleteSession()` return value.
- Updated `VERSION` to a strict single source of truth across CMake, C++, scripts, CI, and NSIS installers, and updated RAM messaging from strict `<100 MB` to accurate `~40–90 MB` typical desktop usage (large JSON imports may spike higher during parsing).

## 🧪 Testing & CI
- Converted test assertions to non-strippable `CHECK()` macros so Release builds actually validate them.
- Isolated unit tests from `~/.config/ulwai/` via `ULWAI_CONFIG_DIR` and made live network tests opt-in (`ULWAI_RUN_NETWORK_TESTS=1`).
- Enabled `ctest` across Linux, Windows, and macOS CI jobs with least-privilege permissions.

## Upgrade Notes
- **Canonical binary:** `ulwai` (secondary binary renamed from the old name to `ulw-ai-assistant`; CLI-only remains `ulwai-cli`).
- **Existing config:** If your `~/.config/ulwai/config.json` still has the old `app_name`, update it to `"ulw-ai-assistant"` to update the window title bar.
- **Previously imported chats:** Legacy imports show `Imported AI` — re-import your original ChatGPT `conversations.json` to display exact model names.