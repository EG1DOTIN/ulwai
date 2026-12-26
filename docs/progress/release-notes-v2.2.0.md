# ULWAI v2.2.0 — Free-Tier Cloud Providers, Web Search RAG & Dark UI Polish

**ULWAI v2.2.0** transitions cloud provider defaults to card-free tiers, introduces zero-dependency **Web Search RAG** with BM25 ranking and source citations, adds a **0 MB extra RAM** manual browser/clipboard context workflow, and completes dark-theme consistency across all Qt dialogs, menus, and popups.

## New Features

### Free-Tier Cloud Providers
- **Added Google Gemini (AI Studio) (`gemini`):** OpenAI-compatible endpoint (`generativelanguage.googleapis.com/v1beta/openai/chat/completions`), default `gemini-2.5-flash`, `GEMINI_API_KEY` (fallback `GOOGLE_API_KEY`).
- **Added Groq Cloud (`groq`):** OpenAI-compatible endpoint (`api.groq.com/openai/v1/chat/completions`), default `openai/gpt-oss-120b`, `GROQ_API_KEY`.
- **Kept OpenRouter (`:free` pool):** `meta-llama/llama-3.1-8b-instruct:free` (plus `openrouter/free`), Pollinations, DuckDuckGo, Ollama, and the custom OpenAI-compatible slot (LM Studio, vLLM, llama.cpp server, GitHub Models).
- **Removed non-free providers:** Removed **Hugging Face** (retired `api-inference.huggingface.co`; new router requires a verified payment card or prepaid credits) and **xAI Grok** (no permanent card-free API tier).
- Updated `./docs/ENGINE_GUIDE.md` with step-by-step API key generation guides and free-tier quotas.

### Lightweight Web Search RAG (Zero New Dependencies)
- Implemented `include/ulwai/WebSearchRag.hpp` and `src/WebSearchRag.cpp` using `libcurl`, overlapping word-boundary chunking, Okapi BM25 ranking (`k1=1.5`, `b=0.75`), and clickable `[1]`/`[2]` source citations.
- **Official JSON search backends (no HTML scraping or anti-bot failures):**
  - `auto` (default): Uses `Tavily` if `TAVILY_API_KEY` is set, then `SearXNG` if `SEARXNG_URL` is set, otherwise runs **DuckDuckGo Instant Answer + Wikipedia + Stack Overflow** in parallel.
  - Configurable endpoints via env vars: `TAVILY_ENDPOINT`, `SEARXNG_URL`, `DDG_IA_ENDPOINT`, `WIKIPEDIA_API_ENDPOINT`, `STACKEXCHANGE_API_ENDPOINT`.
- **CLI & GUI integration:**
  - CLI: `-w` / `--web`, `--web-source <src>`, and REPL `/web [on|off|<src>]`.
  - GUI: Compact `🌐` toggle (lights up `#10a37f` green when active), source selector dropdown (persisted in `config.json` as `web_search_provider`), **`↗`** Open in Browser button, and **`📋`** Paste Context button (supports both pasted search text and single `http(s)://` URLs with `256 KB` cap and `2.2s` timeout).
- Zero latency and zero RAM overhead when Web Search is disabled.

### Desktop UI & Dark Theme Fixes
- Applied `Fusion` style and a complete global dark `QPalette` in `src/main.cpp` so no right-click context menu, dialog, tooltip, or native sub-widget ever renders white-on-white.
- Styled `QMenu`, `QInputDialog`, `QFileDialog` (including compact `QToolButton` navigation icons and scrollbar corners), `QMessageBox`, `QToolTip`, `QScrollBar`, and `QCheckBox::indicator` consistently in `include/ulwai/ui/UiStyles.hpp`.
- Replaced inconsistent emoji glyphs with crisp `QPainter` vector icons (`↻`, `i`, globe, external link, clipboard, paperclip) sized uniformly at `34×34px` (`20×20px` glyphs, scaling with zoom).
- Added **`↻` Refresh Layout** button and `refreshUiLayout()` helper, `QFontMetrics`-based `fitComboBoxWidth()` sizing, editable top-bar model dropdown for `openrouter`/`gemini`/`groq`, and compact `RAM: XX MB` badge.
- Fixed `QComboBox::down-arrow` rendering by removing invalid CSS border triangles and using native Fusion arrows tinted via `QPalette::ButtonText`.
- Fixed `SessionSidebar::updateFontSize()` to call `doItemsLayout()` and refresh nested layouts on zoom.

## Bug Fixes & Safety
- Added `-w`, `--web`, `--web-source`, `--model`, and `--api-key` to `hasCliFlags` in `src/main.cpp`.
- Updated `MainWindow::onAttachFileClicked()` to validate `readOk` (warning on unreadable or >16 MB files) and clear any stale pasted browser context.
- Escaped `msg.timestamp` in user message headers in `src/ui/ChatBubbleView.cpp` and scaled the welcome-screen zoom tip with `fontSize_`.
- Deduplicated `.agent/rules.md` and `.agent/SKILL/{cpp,git,markdown}.md`.

## Verification
- Built all targets (`ulwai_core`, `ulwai_gui`, `ulwai`, `ulwai-cli`, `ulw-ai-assistant`, `ulwai_tests`) cleanly with zero errors or warnings.
- Added `testWebSearchRag()` covering HTML stripping, Tavily/SearXNG/Wikipedia/DuckDuckGo IA/Stack Exchange JSON parsing, chunking, BM25 ranking, citation deduplication, manual context RAG, and cancellation.
- Full test suite (`ctest --test-dir build --output-on-failure`) passed cleanly.
