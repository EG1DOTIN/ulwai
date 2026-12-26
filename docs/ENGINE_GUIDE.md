# ULWAI AI Assistant — Free-Tier Engine & Provider Setup Guide

> **Complete setup instructions, API key generation walkthroughs, free-tier limits, and troubleshooting for all 7 supported backends.**

ULWAI focuses on **free-to-use AI providers that do not require a billing card**, plus local offline and custom OpenAI-compatible servers. All engines implement the polymorphic `IApiClient` C++20 interface ([`include/ulwai/IApiClient.hpp`](../include/ulwai/IApiClient.hpp)).

---

## 1. Provider Comparison Matrix

| Engine ID | Provider | API Key? | Card Required? | Free-Tier Limits (Typical) | Streaming | Default Model |
| :--- | :--- | :---: | :---: | :--- | :---: | :--- |
| **`pollinations`** | [Pollinations.ai](https://pollinations.ai) | ❌ No | ❌ No | Best-effort public pool (rate-limited by IP) | SSE | `openai` |
| **`duckduckgo`** | DuckDuckGo Instant Answer | ❌ No | ❌ No | Public factual/search API (no chat history) | Word burst | `default` |
| **`ollama`** | Local [Ollama](https://ollama.com) / llama.cpp | ❌ No | ❌ No | Unlimited (runs on your hardware) | NDJSON | `llama3` |
| **`gemini`** | [Google AI Studio (Gemini)](https://aistudio.google.com/apikey) | ✔ Yes | ❌ **No** | Free daily/minute quotas on select Gemini models | SSE | `gemini-2.5-flash` |
| **`groq`** | [GroqCloud](https://console.groq.com/keys) | ✔ Yes | ❌ **No** | ~10 RPM / 100 RPD / 8K TPM / 200K TPD (varies by model) | SSE | `openai/gpt-oss-120b` |
| **`openrouter`** | [OpenRouter](https://openrouter.ai/keys) | ✔ Yes | ❌ **No** | 20 RPM / **50 req/day** shared across `:free` models (UTC reset) | SSE | `meta-llama/llama-3.1-8b-instruct:free` |
| **`openai`** | OpenAI-Compatible (Custom / Local) | Optional | ❌ For local / GitHub Models | Depends on target server (**official `api.openai.com` is paid**) | SSE | `gpt-4o-mini` |

> **Free-tier limits change periodically.** Always check the provider's console dashboard for current quotas and active model IDs.

---

## 2. How to Configure Keys in ULWAI (4 Options)

You can supply an API key for `gemini`, `groq`, `openrouter`, or a custom `openai`-compatible endpoint in any of these ways:

1. **Environment variables (recommended — keeps keys off disk):**
   ```bash
   export GEMINI_API_KEY="AIza..."      # fallback: GOOGLE_API_KEY
   export GROQ_API_KEY="gsk_..."
   export OPENROUTER_API_KEY="sk-or-..."
   export OPENAI_API_KEY="..."          # for custom OpenAI-compatible servers (e.g., GitHub Models)
   ```
   Add these to `~/.bashrc`, `~/.zshrc`, or your Windows User Environment Variables to persist them.
2. **Desktop GUI Settings dialog:**
   Launch `./build/ulwai --gui` → open **Settings** → **Providers** tab → paste your key and model → click **Save Settings**.
3. **One-off CLI override:**
   ```bash
   ./build/ulwai-cli -m gemini --api-key "AIza..." --model "gemini-2.5-flash" "Hello"
   ```
4. **Configuration file (`~/.config/ulwai/config.json` on Linux/macOS, `%APPDATA%\ulwai\config.json` on Windows):**
   Open it directly with `./build/ulwai --config`. On Linux/macOS, ULWAI restricts file permissions to owner read/write (`0600`).

---

## 3. Cloud Free-Tier Providers (Step-by-Step API Key Setup)

### A. Google Gemini API (Google AI Studio) — `gemini`

- **Endpoint:** `https://generativelanguage.googleapis.com/v1beta/openai/chat/completions`
- **Default Model:** `gemini-2.5-flash`
- **Env Vars:** `GEMINI_API_KEY` (fallback: `GOOGLE_API_KEY`)
- **Card Required?** **No** (no auto-charging when quota is hit — returns HTTP `429` instead).

#### Step-by-Step: Generate Your API Key
1. Open **[aistudio.google.com/apikey](https://aistudio.google.com/apikey)** in your browser.
2. Sign in with any standard Google / Gmail account (must be 18+).
3. Review and accept the **Google AI Studio Terms of Service** on first login. A default lightweight project is provisioned automatically for free-tier usage.
   > **Tip:** You can ignore banners/popups prompting you to start a Google Cloud free trial or attach billing—no card is needed for the free tier.
4. Click **Get API key** (left sidebar) → **Create API key**.
5. Choose the default project (or an existing project).
6. Copy the key immediately (starts with `AIza...`, ~39 characters).

#### Configure & Run
```bash
export GEMINI_API_KEY="AIza..."
./build/ulwai-cli -m gemini --model "gemini-2.5-flash" "Explain RAII in C++20"
```

In `config.json`:
```json
"gemini": {
  "api_key": "AIza...",
  "endpoint": "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions",
  "model": "gemini-2.5-flash"
}
```

#### Free-Tier & Privacy Notes
- Inputs on the free tier may be reviewed by Google to improve models—avoid sending secrets or private credentials.
- Check exact RPM/RPD limits per model in Google AI Studio under **Rate limits / Usage**.

---

### B. Groq Cloud API — `groq`

- **Endpoint:** `https://api.groq.com/openai/v1/chat/completions`
- **Default Model:** `openai/gpt-oss-120b`
- **Env Var:** `GROQ_API_KEY`
- **Card Required?** **No** (fast rate-limited free tier; never auto-charged).

#### Step-by-Step: Generate Your API Key
1. Open **[console.groq.com](https://console.groq.com)**.
2. Click **Create Account** / **Log In** and sign in with **Google**, **GitHub**, or **Email**. No billing info is requested.
3. Navigate to **[console.groq.com/keys](https://console.groq.com/keys)** (or click **API Keys** in the dashboard menu).
4. Click **Create API Key**.
5. Enter an optional label (e.g., `ulwai-desktop`) and confirm.
6. **Copy the key immediately** (starts with `gsk_...`). Groq only displays the key once when created.

#### Choosing a Free-Tier Model
- Default in ULWAI: `openai/gpt-oss-120b` (eligible on Groq's free tier; `openai/gpt-oss-20b` is also available and lighter on token quotas).
- Meta Llama 3.1/3.3 models (`llama-3.1-8b-instant`, `llama-3.3-70b-versatile`) have shifted off the free tier onto paid/enterprise plans.
- Check the live list of active models and per-org limits in the Groq Console under **Models** and **Limits**.

#### Configure & Run
```bash
export GROQ_API_KEY="gsk_..."
./build/ulwai-cli -m groq --model "openai/gpt-oss-120b" "Write a binary search in C++20"
```

In `config.json`:
```json
"groq": {
  "api_key": "gsk_...",
  "endpoint": "https://api.groq.com/openai/v1/chat/completions",
  "model": "openai/gpt-oss-120b"
}
```

#### Free-Tier Notes
- Rate limits apply per **organization**, not per API key.
- Typical free-plan caps are around 10 RPM / 100 RPD / 8K TPM / 200K TPD (subject to change per model).

---

### C. OpenRouter (`:free` Model Pool) — `openrouter`

- **Endpoint:** `https://openrouter.ai/api/v1/chat/completions`
- **Default Model:** `meta-llama/llama-3.1-8b-instruct:free`
- **Env Var:** `OPENROUTER_API_KEY`
- **Card Required?** **No** (for models tagged `:free` and the `openrouter/free` auto-router).

#### Step-by-Step: Generate Your API Key
1. Open **[openrouter.ai](https://openrouter.ai)** and click **Sign In** / **Sign Up**.
2. Sign in with **Google** or **GitHub** (no card or deposit required).
3. Go to **[openrouter.ai/keys](https://openrouter.ai/keys)**.
4. Click **Create Key**.
5. Give it a name (e.g., `ulwai-free`). Credit limit can be left unset for `:free`-only use.
6. Confirm and **copy the key immediately** (starts with `sk-or-...`). OpenRouter only shows it once.

#### Using Only Free Models
- Always choose a model ID ending in **`:free`** (e.g., browse free models at `openrouter.ai/models?max_price=0`), or use **`openrouter/free`** to let OpenRouter auto-route across available free models.
- Because the free model roster rotates frequently, swap `--model` if a `:free` model becomes unavailable.

#### Configure & Run
```bash
export OPENROUTER_API_KEY="sk-or-..."
./build/ulwai-cli -m openrouter --model "openrouter/free" "Explain coroutines in C++20"
```

In `config.json`:
```json
"openrouter": {
  "api_key": "sk-or-...",
  "endpoint": "https://openrouter.ai/api/v1/chat/completions",
  "model": "meta-llama/llama-3.1-8b-instruct:free"
}
```

#### Free-Tier Limits
- **Without a credit purchase:** 20 RPM and **50 requests/day** shared across all `:free` models (resets daily at UTC midnight).
- **After ≥ \$10 lifetime credits (optional):** Raises the `:free` daily limit to 1,000 requests/day.

---

## 4. Zero-Key & Local Free Providers

### D. Pollinations.ai (Default Free Engine) — `pollinations`

- **Endpoint:** `https://text.pollinations.ai/openai`
- **API Key / Card:** **Not required.**
- **How it works:** Public OpenAI-compatible SSE endpoint operated by Pollinations.ai. Works out of the box immediately after building ULWAI.
- **Built-in Models:**
  - `openai` — General reasoning model (default)
  - `openai-fast` — Lower-latency interactive variant
  - `gpt-oss` — Open-source transformer model

```bash
./build/ulwai-cli "Explain how virtual memory works"
./build/ulwai-cli -m pollinations --model openai-fast "Write a quicksort in C++"
```

> **Note:** As a shared public endpoint, Pollinations is best-effort and may rate-limit heavy bursts by IP.

---

### E. DuckDuckGo Instant Answer — `duckduckgo`

- **Endpoint:** `https://api.duckduckgo.com/`
- **API Key / Card:** **Not required.**
- **How it works:** Evaluates math and unit conversions locally via regex, then falls back to DuckDuckGo's Instant Answer JSON API (`Answer`, `AbstractText`, `Definition`, `RelatedTopics`). Best for quick facts—not multi-turn chat or code generation.

```bash
./build/ulwai-cli -m duckduckgo "100 miles in km"
./build/ulwai-cli -m duckduckgo "Alan Turing"
```

---

### F. Ollama / llama.cpp (100% Offline & Private) — `ollama`

- **Endpoint:** `http://localhost:11434/api/chat`
- **API Key / Card:** **Not required.** Zero network calls, unlimited local usage.

#### Setup Steps
1. Install Ollama from **[ollama.com](https://ollama.com)**:
   ```bash
   curl -fsSL https://ollama.com/install.sh | sh
   ```
2. Pull a model:
   ```bash
   ollama pull llama3
   # Coding models:
   ollama pull qwen2.5-coder:7b
   ollama pull deepseek-coder:6.7b
   ```
3. Run via ULWAI:
   ```bash
   ./build/ulwai-cli -m ollama --model llama3 "Explain move semantics in C++20"
   ```

To point at a remote LAN host, export `OLLAMA_HOST`:
```bash
export OLLAMA_HOST="http://192.168.1.50:11434"
./build/ulwai-cli -m ollama "Hello from LAN Ollama"
```

---

## 5. Custom OpenAI-Compatible Servers (`openai`)

> **Important:** Official **OpenAI (`https://api.openai.com`) does NOT offer a card-free API tier**—it requires prepaid credits. This engine slot is retained specifically so you can connect ULWAI to **free local OpenAI-compatible servers** or **free third-party OpenAI-compatible endpoints** (like GitHub Models).

### Option 1: Free Local Servers (No Key Required)
Configure the endpoint in **Settings → Providers → OpenAI / Custom Compatible Server** or in `~/.config/ulwai/config.json`:

| Local Server | Endpoint URL |
| :--- | :--- |
| **LM Studio** | `http://localhost:1234/v1/chat/completions` |
| **vLLM** | `http://localhost:8000/v1/chat/completions` |
| **llama.cpp server** | `http://localhost:8080/v1/chat/completions` |
| **LocalAI** | `http://localhost:8080/v1/chat/completions` |

Example `config.json`:
```json
"openai": {
  "api_key": "",
  "endpoint": "http://localhost:1234/v1/chat/completions",
  "model": "local-model"
}
```

### Option 2: GitHub Models (Free Card-Free Access to GPT-4o / GPT-4o-mini)
1. Sign in to a free **[GitHub](https://github.com)** account (no credit card required).
2. Go to **GitHub Settings → Developer settings → Personal access tokens → Tokens (classic)** (or **Fine-grained tokens**).
3. Create a token (no special repository scopes are needed for basic inference; if using fine-grained tokens, enable **Models → Read**).
4. Copy the token and configure ULWAI:
   ```json
   "openai": {
     "api_key": "ghp_...",
     "endpoint": "https://models.inference.ai.azure.com/chat/completions",
     "model": "gpt-4o-mini"
   }
   ```
   Or via CLI:
   ```bash
   export OPENAI_API_KEY="ghp_..."
   ./build/ulwai-cli -m openai --model "gpt-4o-mini" "Hello from GitHub Models"
   ```

---

## 6. Web Search RAG & Manual Context

ULWAI includes an opt-in, zero-dependency **Web Search RAG** module (`include/ulwai/WebSearchRag.hpp`) using `libcurl`, overlapping word-boundary chunking, Okapi BM25 ranking (`k1=1.5`, `b=0.75`), and clickable `[1]`/`[2]` source citations. It has **0 ms / 0 byte overhead** when disabled.

### Supported Search Sources

| Source ID | Endpoint / Env Override | Key Required? | Notes |
| :--- | :--- | :---: | :--- |
| **`auto`** (default) | — | No | Uses `Tavily` if `TAVILY_API_KEY` is set, else `SearXNG` if `SEARXNG_URL` is set, else runs **DuckDuckGo IA + Wikipedia + Stack Overflow** in parallel. |
| **`duckduckgo`** | `DDG_IA_ENDPOINT` (`https://api.duckduckgo.com/`) | No | Instant Answer summaries, definitions, and related topics. |
| **`wikipedia`** | `WIKIPEDIA_API_ENDPOINT` (`https://en.wikipedia.org/w/api.php`) | No | Official MediaWiki JSON search API. |
| **`stackoverflow`** | `STACKEXCHANGE_API_ENDPOINT` (`https://api.stackexchange.com/2.3/search/advanced`) | No | Programming Q&A search with score, answer count, and tags. |
| **`tavily`** | `TAVILY_API_KEY`, `TAVILY_ENDPOINT` (`https://api.tavily.com/search`) | Yes | 1,000 free credits/month, **no billing card** (`app.tavily.com`). |
| **`searxng`** | `SEARXNG_URL` (e.g., `http://localhost:8080`) | No | Self-hosted Docker metasearch (`format=json` enabled), free and unlimited. |

### CLI Usage

```bash
# Auto parallel keyless search
ulwai-cli --web -m gemini "c++20 ranges"

# Pin a specific source (aliases: ddg, wiki, so)
ulwai-cli --web-source stackoverflow "std::span usage"

# Optional: enable full live web search with Tavily (card-free)
export TAVILY_API_KEY="tvly-..."
ulwai-cli --web -m groq "Latest C++26 reflection status"

# Optional: use self-hosted SearXNG
export SEARXNG_URL="http://localhost:8080"
ulwai-cli --web -m openrouter "Linux kernel LTS release"
```

In REPL mode (`ulwai-cli --cli`), toggle or switch sources with `/web on`, `/web off`, or `/web <source>`.

### Desktop GUI & Zero-RAM Manual Browser Workflow

1. Toggle the **`🌐`** checkbox (turns green when enabled) and pick a source from the dropdown next to it.
2. For queries needing full JS/browser access, click **`↗`** (opens your prompt in your default system browser — 0 MB extra RAM), copy text or a page URL, click **`📋`** to attach it for BM25 RAG, and press **Send**.
3. Click **`↻`** in the top bar anytime to force a full layout refresh after large zoom changes.

---

## 7. Removed Non-Free Providers

The following providers were removed from ULWAI because they no longer offer card-free API access:

| Removed Provider | Reason |
| :--- | :--- |
| **Hugging Face (`huggingface`)** | Retired `api-inference.huggingface.co` (causes DNS failure). The replacement router (`router.huggingface.co`) requires adding a 3D-Secure-verified payment card or purchasing pre-paid credits. |
| **xAI Grok (`grok`)** | No permanent free API tier; requires a payment method / prepaid credits. |

If your existing `~/.config/ulwai/config.json` still contains `"huggingface"` or `"grok"` blocks, they are safely ignored on load and can be deleted whenever convenient.

---

## 8. Quick Troubleshooting

| Error / Status | Likely Cause | Fix |
| :--- | :--- | :--- |
| `API key required...` | Key env var or Settings field is empty | Set the provider env var (`GEMINI_API_KEY`, `GROQ_API_KEY`, `OPENROUTER_API_KEY`) or save it in **Settings → Providers**. |
| `HTTP 401` / Unauthorized | Invalid, revoked, or mistyped API key | Regenerate a key in the provider console and check for extra spaces or quotes. |
| `HTTP 402` / Payment Required | Non-free model selected (e.g., OpenRouter model missing `:free`) | Append `:free` (or use `openrouter/free`) on OpenRouter, or verify you selected a free-tier model. |
| `HTTP 404` / Model Not Found | Deprecated or rotated model ID | Check active free models in the provider's console and pass `--model <id>` or update Settings. |
| `HTTP 429` / Rate Limit Exceeded | Free-tier RPM/RPD/TPM quota hit | Wait for the window reset (minute or UTC day) or switch to another free provider (`pollinations`, `gemini`, `groq`, `openrouter`, or local `ollama`). |
| `Network Error (CURL): Could not resolve hostname` | Offline, DNS issue, or retired endpoint | Check internet/DNS and verify the endpoint URL in `~/.config/ulwai/config.json`. |

---

## 9. Polymorphic Architecture & Adding a New Engine

All engine clients inherit from `IApiClient` ([`include/ulwai/IApiClient.hpp`](../include/ulwai/IApiClient.hpp)):

```cpp
namespace ulwai {

class IApiClient {
public:
    virtual ~IApiClient() = default;

    [[nodiscard]] virtual std::string chat(
        const std::vector<ChatMessage>& messages,
        const std::string& system_prompt = "",
        StreamCallback onToken = nullptr) = 0;

    [[nodiscard]] virtual std::string name() const noexcept = 0;
};

} // namespace ulwai
```

### Adding an OpenAI-Compatible Free Provider
1. **Create a thin header** (see [`GeminiClient.hpp`](../include/ulwai/GeminiClient.hpp) or [`GroqClient.hpp`](../include/ulwai/GroqClient.hpp)):
   Inherit from `OpenAIClient`, define `kDefaultModel` and `kDefaultEndpoint`, call `setErrorPrefix(...)` and `setRequireApiKey(true, ...)`, and override `name()`.
2. **Register in CMake & Factory:**
   Add the header to `CORE_HEADERS` in [`CMakeLists.txt`](../CMakeLists.txt), add an `EngineConfig` member + env var lookup in `Config.hpp`/`Config.cpp`, and instantiate it in `ConversationManager::createClient()` ([`src/ConversationManager.cpp`](../src/ConversationManager.cpp)).
3. **Wire CLI & GUI:**
   Add the engine identifier to `CliRunner.cpp`, `Utils.cpp`, `MainWindow.cpp`, and `SettingsDialog.hpp`/`SettingsDialog.cpp`.
4. **Add Unit Tests:**
   Verify defaults, config JSON round-trip, factory resolution, and missing-key handling in [`tests/test_main.cpp`](../tests/test_main.cpp).
