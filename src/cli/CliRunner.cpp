/**
 * @file CliRunner.cpp
 * @brief Terminal Command-Line Interface, REPL, and Shell Mode Execution.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Manages all terminal interactions for `ulwai`, `ulw-ai-assistant`, and `ulwai-cli`.
 *   Provides sub-second, zero-Qt command line execution, including one-shot queries,
 *   code extraction, safe interactive shell command execution, file context ingestion,
 *   and full interactive multi-turn REPL sessions.
 *
 * KEY MODES & CAPABILITIES:
 *   1. One-Shot Query Execution:
 *      - Direct prompt passed as argument: streams tokens live to `stdout` with ANSI styling.
 *   2. Code-Only Mode (`-c`, `--code`):
 *      - Pre-conditions the system prompt and filters output to emit raw, executable code
 *        without chatty narrative or markdown boilerplate.
 *   3. Shell Mode (`-s`, `--shell`):
 *      - Instructs the AI model to generate a precise shell command for the user's intent.
 *      - Parses and displays the proposed command in bright ANSI cyan.
 *      - Pauses for explicit user confirmation (`[y/N]`).
 *      - If approved, executes safely via `platform::executeCommand`, capturing stdout/stderr
 *        and displaying the output.
 *   4. File Attachment Context (`-f <path>`):
 *      - Loads local file contents and injects them alongside the user's question into the context.
 *   5. Interactive REPL (`--cli`):
 *      - Persistent terminal conversation session supporting slash commands:
 *        `/new`, `/engine <name>`, `/model <name>`, `/clear`, `/exit`.
 */

#include "ulwai/cli/CliRunner.hpp"
#include "ulwai/LocalQuerySolver.hpp"
#include "ulwai/WebSearchRag.hpp"
#include "ulwai/Platform.hpp"
#include "ulwai/Utils.hpp"
#include "ulwai/Version.hpp"
#include <iostream>
#include <filesystem>

namespace ulwai::cli {

CliRunner::CliRunner(Config& config, ConversationManager& conversation)
    : config_(config), conversation_(conversation) {
    platform::initConsole();
}

void CliRunner::printVersion() const {
    std::cout << config_.app_name << " v" << ulwai::getVersion() << " (C++20 Ultra-Lightweight AI Assistant)\n";
}

void CliRunner::printHelp() const {
    std::cout << "\033[1;36mulwai / " << config_.app_name << " v" << ulwai::getVersion() << "\033[0m – Ultra-Lightweight AI Assistant (CLI & Desktop UI)\n\n"
              << "\033[1mUSAGE:\033[0m\n"
              << "  ulwai [OPTIONS] [\"prompt\"]          (or ulw-ai-assistant / ulwai-cli)\n"
              << "  ulwai --gui                         Launch Desktop Chat Interface\n"
              << "  ulwai --cli                         Launch Interactive Terminal Chat REPL\n\n"
              << "\033[1mOPTIONS:\033[0m\n"
              << "  -m <engine>           AI engine (pollinations, duckduckgo, ollama, openai, openrouter, gemini, groq)\n"
              << "  --model <name>        Model name (for pollinations: openai, openai-fast, gpt-oss)\n"
              << "  -s, --shell           Shell mode: generates command and prompts to execute\n"
              << "  -c, --code            Code mode: output code only, minimal explanations\n"
              << "  -w, --web             Web Search RAG: retrieve live sources with BM25 citations\n"
              << "  --web-source <src>    Search source (auto, duckduckgo, wikipedia, stackoverflow, tavily, searxng)\n"
              << "  --local-policy <mode> Offline local query policy: ask (default), auto, or off\n"
              << "  -f <file>             Attach file content as context with your query\n"
              << "  --system <prompt>     Custom system prompt / instructions\n"
              << "  --api-key <key>       API key (overrides saved config)\n"
              << "  --config [path]       Open config file in default editor (or use specified path)\n"
              << "  -h, --help            Show this help manual\n"
              << "  -v, --version         Show application version\n\n"
              << "\033[1mSUPPORTED ENGINES:\033[0m\n"
              << "  pollinations          Free generative conversational AI (No API key required, Default)\n"
              << "  duckduckgo            Instant search answers & definitions (Free, No API key)\n"
              << "  ollama                Local Ollama / llama.cpp models on localhost:11434 (Free, Offline)\n"
              << "  openai                OpenAI API or any OpenAI-compatible server (vLLM, LM Studio, etc.)\n"
              << "  openrouter            OpenRouter multi-model aggregator (free :free tier models available)\n"
              << "  gemini                Google Gemini API (AI Studio, free tier available)\n"
              << "  groq                  Groq Cloud API (fast free rate-limited tier)\n\n"
              << "\033[1mEXAMPLES:\033[0m\n"
              << "  " << config_.app_name << " \"Explain quantum computing in simple terms\"\n"
              << "  " << config_.app_name << " -m pollinations --model mistral \"Write a sorting algorithm in C++\"\n"
              << "  " << config_.app_name << " -c \"Write a modern C++20 thread-safe queue\"\n"
              << "  " << config_.app_name << " -s \"find all files larger than 100MB in current dir\"\n"
              << "  " << config_.app_name << " -f CMakeLists.txt \"Explain what this CMake configuration does\"\n"
              << "  " << config_.app_name << " -m ollama --model llama3 \"Hello from local AI\"\n"
              << "  " << config_.app_name << " --cli\n";
}

int CliRunner::run(int argc, char* argv[]) {
    std::string engine = config_.default_engine;
    std::string model;
    std::string apiKey;
    std::string systemPrompt = config_.system_prompt;
    std::string filePath;
    bool isShellMode = false;
    bool isCodeMode = false;
    bool webSearch = false;
    bool openConfig = false;
    std::string customConfigPath;
    std::string userPrompt;
    bool launchInteractive = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if (arg == "-h" || arg == "--help") {
            printHelp();
            return 0;
        } else if (arg == "-v" || arg == "--version") {
            printVersion();
            return 0;
        } else if (arg == "--cli") {
            launchInteractive = true;
        } else if (arg == "-m" && i + 1 < argc) {
            engine = argv[++i];
        } else if (arg == "--model" && i + 1 < argc) {
            model = argv[++i];
        } else if (arg == "--api-key" && i + 1 < argc) {
            apiKey = argv[++i];
        } else if (arg == "-s" || arg == "--shell") {
            isShellMode = true;
        } else if (arg == "-c" || arg == "--code") {
            isCodeMode = true;
        } else if (arg == "-w" || arg == "--web") {
            webSearch = true;
        } else if (arg == "--web-source" && i + 1 < argc) {
            config_.web_search_provider = std::string(rag::searchProviderToId(rag::parseSearchProvider(argv[++i])));
            webSearch = true;
        } else if (arg == "--local-policy" && i + 1 < argc) {
            config_.local_query_policy = std::string(local::localQueryPolicyToId(local::parseLocalQueryPolicy(argv[++i])));
        } else if (arg == "-f" && i + 1 < argc) {
            filePath = argv[++i];
        } else if (arg == "--system" && i + 1 < argc) {
            systemPrompt = argv[++i];
        } else if (arg == "--config") {
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                customConfigPath = argv[++i];
                (void)config_.load(customConfigPath);
            } else {
                openConfig = true;
            }
        } else if (!arg.empty() && arg[0] == '-' && arg != "-") {
            std::cerr << "Error: Unknown option '" << arg << "'. Use --help for usage.\n";
            return 1;
        } else if (arg[0] != '-') {
            if (!userPrompt.empty()) userPrompt += " ";
            userPrompt += arg;
        }
    }

    if (openConfig) {
        auto cfgPath = config_.getCurrentLoadedPath();
        if (cfgPath.empty()) cfgPath = platform::getDefaultConfigFilePath();
        std::cout << "Opening config: " << cfgPath << "\n";
        platform::openFileInDefaultEditor(cfgPath);
        return 0;
    }

    if (!apiKey.empty()) {
        if (engine == "openai") config_.openai.api_key = apiKey;
        else if (engine == "openrouter") config_.openrouter.api_key = apiKey;
        else if (engine == "gemini") config_.gemini.api_key = apiKey;
        else if (engine == "groq") config_.groq.api_key = apiKey;
    }
    if (!model.empty()) {
        if (engine == "pollinations" || engine == "free") config_.pollinations.model = model;
        else if (engine == "openai") config_.openai.model = model;
        else if (engine == "ollama") config_.ollama.model = model;
        else if (engine == "openrouter") config_.openrouter.model = model;
        else if (engine == "gemini") config_.gemini.model = model;
        else if (engine == "groq") config_.groq.model = model;
    }

    if (launchInteractive) {
        return runInteractive();
    }

    const std::string rawWebQuery = userPrompt;
    if (!filePath.empty()) {
        bool readOk = false;
        std::string content = utils::readFileContents(filePath, utils::kDefaultMaxFileReadBytes, &readOk);
        if (!readOk) {
            std::cerr << "Error: Could not read file '" << filePath << "' (missing, unreadable, or exceeds 16 MB limit)\n";
            return 1;
        }
        std::string fname = std::filesystem::path(filePath).filename().string();
        userPrompt = "[File Attached: " + fname + "]\n" + content + "\n\nQuery: " + userPrompt;
    }

    if (userPrompt.empty()) {
        printHelp();
        return 0;
    }

    return executeSinglePrompt(userPrompt, engine, systemPrompt, isShellMode, isCodeMode, webSearch, rawWebQuery);
}

int CliRunner::executeSinglePrompt(
    const std::string& prompt,
    const std::string& engine,
    const std::string& systemPrompt,
    bool isShellMode,
    bool isCodeMode,
    bool webSearch,
    const std::string& webQuery)
{
    std::string sys = systemPrompt;
    const auto localPolicy = local::parseLocalQueryPolicy(config_.local_query_policy);
    if (localPolicy != local::LocalQueryPolicy::Off) {
        const std::string& matchText = webQuery.empty() ? prompt : webQuery;
        auto localMatch = local::matchLocalQuery(matchText, isShellMode || isCodeMode);
        if (localMatch.kind != local::MatchKind::None) {
            bool approved = (localPolicy == local::LocalQueryPolicy::Auto);
            if (!approved) {
                std::cout << "\033[1;36m[Local Task]\033[0m " << localMatch.label << "\n"
                          << "Will execute: \033[1;37m" << localMatch.commandPreview << "\033[0m\n"
                          << "Execute? [y=Allow / s=Forward to AI Shell Mode / N=Cancel]: " << std::flush;
                std::string ans;
                std::getline(std::cin, ans);
                if (!ans.empty() && (ans[0] == 'y' || ans[0] == 'Y')) {
                    approved = true;
                } else if (!ans.empty() && (ans[0] == 's' || ans[0] == 'S')) {
                    isShellMode = true;
                    isCodeMode = false;
                } else {
                    std::cout << "Local task cancelled.\n";
                    return 0;
                }
            }
            if (approved) {
                auto localRes = local::executeLocalTask(localMatch);
                if (localMatch.kind == local::MatchKind::Exact) {
                    const std::string header = "Local System · " + localRes.commandPreview;
                    std::cout << "\033[1;32m[" << header << "]\033[0m\n" << localRes.output << "\n";
                    conversation_.addMessage(Role::User, prompt);
                    conversation_.addMessage(Role::Assistant, localRes.output, false, "", false, "local", localRes.commandPreview);
                    return localRes.ok ? 0 : 1;
                }
                if (localRes.ok && !localRes.contextSnippet.empty()) {
                    if (!sys.empty()) sys += "\n\n";
                    sys += "[Live Local Context]\n" + localRes.contextSnippet + "\n[/Live Local Context]";
                }
            }
        }
    }

    if (isShellMode) {
        sys = "You are a shell command expert. User environment: " + platform::getSystemEnvironmentSummary() +
              ". Respond with ONLY the exact single-line raw shell command that works on this system. "
              "Prefer non-interactive flags when appropriate. No explanations, no markdown fences, no formatting.";
    } else if (isCodeMode && sys.empty()) {
        sys = "You are an expert programmer. Provide ONLY the code without explanations or prose.";
    }

    std::string sourcesFooter;
    if (webSearch) {
        rag::WebSearchOptions webOpts;
        webOpts.provider = rag::parseSearchProvider(config_.web_search_provider);
        std::cout << "\033[1;34m[Web Search]\033[0m Searching via "
                  << rag::searchProviderLabel(webOpts.provider) << "...\r" << std::flush;
        auto ragRes = rag::runWebSearchRag(webQuery.empty() ? prompt : webQuery, webOpts);
        std::cout << "\r\033[K";
        if (ragRes.ok) {
            if (!sys.empty()) sys += "\n\n";
            sys += ragRes.contextPrompt;
            if (!isShellMode) {
                sourcesFooter = ragRes.sourcesMarkdown;
            }
        } else {
            std::cerr << "\033[1;33m[Web Search Warning]\033[0m " << ragRes.error << "\n";
        }
    }

    auto client = ConversationManager::createClient(engine, config_);
    if (!client) {
        std::cerr << "Error: Unable to instantiate client for engine '" << engine << "'\n";
        return 1;
    }

    std::cout << "\033[1;32m[" << client->name() << "]\033[0m Processing...\r" << std::flush;

    std::vector<ChatMessage> msgs;
    msgs.push_back({Role::User, prompt, "", {}, isShellMode, "", isCodeMode, "", ""});

    std::string result;
    if (isShellMode) {
        // Collect full response without streaming to parse command safely
        result = client->chat(msgs, sys, nullptr);
        std::cout << "\r\033[K"; // Clear line

        std::string cmd = utils::stripShellMarkdown(result);
        const auto riskInfo = utils::classifyShellCommandRisk(cmd);
        std::cout << "\n\033[1;33mSuggested Command:\033[0m\n  \033[1;37m" << cmd << "\033[0m\n\n";

        if (riskInfo.risk == utils::ShellCommandRisk::HighRisk ||
            riskInfo.risk == utils::ShellCommandRisk::ElevatedOrInteractive) {
            if (riskInfo.risk == utils::ShellCommandRisk::HighRisk) {
                std::cout << "\033[1;31m[HIGH RISK]\033[0m " << riskInfo.reason << "\n";
            } else {
                std::cout << "\033[1;36m[Terminal Only]\033[0m " << riskInfo.reason << "\n";
            }
            std::cout << "Open in system terminal? [t=Open in Terminal / N=Cancel]: " << std::flush;
            std::string ans;
            std::getline(std::cin, ans);
            if (!ans.empty() && (ans[0] == 't' || ans[0] == 'T')) {
                const bool launched = platform::openCommandInTerminal(cmd);
                const std::string statusMsg = launched ? "[Opened in system terminal]" : "Failed to launch system terminal.";
                std::cout << statusMsg << "\n";
                conversation_.addMessage(Role::User, prompt, true);
                conversation_.addMessage(Role::Assistant, result, true, statusMsg, false, engine, config_.resolveModel(engine));
            } else {
                std::cout << "Execution cancelled.\n";
                conversation_.addMessage(Role::User, prompt, true);
                conversation_.addMessage(Role::Assistant, result, true, "Cancelled by user", false, engine, config_.resolveModel(engine));
            }
        } else {
            std::cout << "Execute this command? [y/N]: " << std::flush;
            std::string ans;
            std::getline(std::cin, ans);
            if (!ans.empty() && (ans[0] == 'y' || ans[0] == 'Y')) {
                std::cout << "\n\033[1;36m[Executing...]\033[0m\n";
                std::string output;
                int ret = platform::executeCommand(cmd, output);
                std::cout << output;
                if (ret != 0) {
                    std::cout << "\n\033[1;31m[Exit code: " << ret << "]\033[0m\n";
                }
                conversation_.addMessage(Role::User, prompt, true);
                conversation_.addMessage(Role::Assistant, result, true, output, false, engine, config_.resolveModel(engine));
            } else {
                std::cout << "Execution cancelled.\n";
                conversation_.addMessage(Role::User, prompt, true);
                conversation_.addMessage(Role::Assistant, result, true, "Cancelled by user", false, engine, config_.resolveModel(engine));
            }
        }
    } else {
        std::cout << "\r\033[K";
        if (config_.stream_output) {
            auto onToken = [](std::string_view token) {
                std::cout << token << std::flush;
            };
            result = client->chat(msgs, sys, onToken);
        } else {
            result = client->chat(msgs, sys, nullptr);
            std::cout << result;
        }
        if (!sourcesFooter.empty()) {
            std::cout << sourcesFooter;
            result += sourcesFooter;
        }
        std::cout << "\n";

        conversation_.addMessage(Role::User, prompt);
        conversation_.addMessage(Role::Assistant, result, false, "", isCodeMode, engine, config_.resolveModel(engine));
    }

    return 0;
}

int CliRunner::runInteractive() {
    std::cout << "\033[1;36m=== " << config_.app_name << " Interactive Terminal Session ===\033[0m\n"
              << "Type your prompt and press Enter.\n"
              << "Commands: /new, /engine <name>, /model <name>, /web [on|off|<src>], /local [ask|auto|off], /tasks, /clear, /exit\n\n";

    conversation_.newSession("Terminal Session");
    std::string currentEngine = config_.default_engine;
    bool webSearchEnabled = false;

    while (true) {
        std::string currentModel = config_.resolveModel(currentEngine);
        std::cout << "\033[1;32mULWAI [" << currentEngine << ":" << currentModel << "] > \033[0m" << std::flush;

        std::string line;
        if (!std::getline(std::cin, line)) break;

        auto trimStart = line.find_first_not_of(" \t");
        if (trimStart == std::string::npos) continue;
        line = line.substr(trimStart);

        if (line == "/exit" || line == "/quit") {
            std::cout << "Goodbye!\n";
            break;
        }
        if (line == "/new" || line == "/reset") {
            conversation_.newSession("Terminal Session");
            std::cout << "\033[1;33mNew conversation session started.\033[0m\n\n";
            continue;
        }
        if (line == "/clear") {
            conversation_.clearCurrentMessages();
            std::cout << "\033[1;33mChat history cleared.\033[0m\n\n";
            continue;
        }
        if (line.starts_with("/engine ")) {
            std::string eng = line.substr(8);
            auto start = eng.find_first_not_of(" \t\r\n");
            auto end = eng.find_last_not_of(" \t\r\n");
            eng = (start == std::string::npos) ? "" : eng.substr(start, end - start + 1);
            if (eng == "pollinations" || eng == "free" || eng == "duckduckgo" || eng == "duck" ||
                eng == "ollama" || eng == "openai" || eng == "openrouter" ||
                eng == "gemini" || eng == "groq") {
                currentEngine = (eng == "free") ? "pollinations" : ((eng == "duck") ? "duckduckgo" : eng);
                std::cout << "Engine switched to: " << currentEngine << "\n\n";
            } else {
                std::cout << "\033[1;31mUnknown engine: " << eng << "\033[0m\n"
                          << "Available: pollinations, duckduckgo, ollama, openai, openrouter, gemini, groq\n\n";
            }
            continue;
        }
        if (line.starts_with("/model ")) {
            std::string newModel = line.substr(7);
            auto start = newModel.find_first_not_of(" \t\r\n");
            auto end = newModel.find_last_not_of(" \t\r\n");
            newModel = (start == std::string::npos) ? "" : newModel.substr(start, end - start + 1);
            if (newModel.empty()) {
                std::cout << "Model name cannot be empty.\n\n";
                continue;
            }
            if (currentEngine == "pollinations" || currentEngine == "free") config_.pollinations.model = newModel;
            else if (currentEngine == "openai") config_.openai.model = newModel;
            else if (currentEngine == "ollama") config_.ollama.model = newModel;
            else if (currentEngine == "openrouter") config_.openrouter.model = newModel;
            else if (currentEngine == "gemini") config_.gemini.model = newModel;
            else if (currentEngine == "groq") config_.groq.model = newModel;
            std::cout << "Model set to: " << newModel << "\n\n";
            continue;
        }

        if (line == "/web" || line.starts_with("/web ")) {
            std::string arg = (line.size() > 5) ? line.substr(5) : "";
            auto s = arg.find_first_not_of(" \t\r\n");
            auto e = arg.find_last_not_of(" \t\r\n");
            arg = (s == std::string::npos) ? "" : arg.substr(s, e - s + 1);
            if (arg == "on" || arg == "1" || arg == "true") {
                webSearchEnabled = true;
            } else if (arg == "off" || arg == "0" || arg == "false") {
                webSearchEnabled = false;
            } else if (!arg.empty()) {
                auto sp = rag::parseSearchProvider(arg);
                config_.web_search_provider = std::string(rag::searchProviderToId(sp));
                webSearchEnabled = true;
            } else {
                webSearchEnabled = !webSearchEnabled;
            }
            std::cout << "Web Search RAG: " << (webSearchEnabled ? "ON" : "OFF")
                      << " (source: " << config_.web_search_provider << ")\n\n";
            continue;
        }
        if (line == "/tasks") {
            std::string_view lastCat;
            std::cout << "\033[1;36mPredefined Offline Local Tasks (read-only):\033[0m\n";
            for (const auto& t : local::getPredefinedLocalTasks()) {
                if (t.category != lastCat) {
                    lastCat = t.category;
                    std::cout << "\n  \033[1m" << t.category << "\033[0m\n";
                }
                std::cout << "    • " << t.label << "  →  \"" << t.samplePrompt << "\"\n"
                          << "      \033[2m(" << t.commandPreview << ")\033[0m\n";
            }
            std::cout << "\n\033[1;33mAI Shell Tasks (Shell Mode — always confirm first):\033[0m\n";
            lastCat = {};
            for (const auto& st : local::getAiShellTasks()) {
                if (st.category != lastCat) {
                    lastCat = st.category;
                    std::cout << "\n  \033[1m" << st.category << "\033[0m\n";
                }
                std::cout << "    • " << st.label << "  →  \"" << st.templatePrompt << "\"\n"
                          << "      \033[2m(" << st.hint << ")\033[0m\n";
            }
            std::cout << "\n\033[1;35mAI Python Prompts (Stdlib Only — Chat Mode, copy & review script):\033[0m\n";
            lastCat = {};
            for (const auto& py : local::getAiPythonPrompts()) {
                if (py.category != lastCat) {
                    lastCat = py.category;
                    std::cout << "\n  \033[1m" << py.category << "\033[0m\n";
                }
                std::cout << "    • " << py.label << "  \033[2m(" << py.hint << ")\033[0m\n";
            }
            std::cout << "\n\033[1;34mReady-Made AI Prompts (" << local::getReadyMadeAiPrompts().size() << " — Chat Mode templates):\033[0m\n";
            lastCat = {};
            for (const auto& rp : local::getReadyMadeAiPrompts()) {
                if (rp.category != lastCat) {
                    lastCat = rp.category;
                    std::cout << "\n  \033[1m" << rp.category << "\033[0m\n";
                }
                std::cout << "    • " << rp.label << "  \033[2m(" << rp.hint << ")\033[0m\n";
            }
            std::cout << "\n";
            continue;
        }
        if (line == "/local" || line.starts_with("/local ")) {
            std::string arg = (line.size() > 7) ? line.substr(7) : "";
            auto s = arg.find_first_not_of(" \t\r\n");
            auto e = arg.find_last_not_of(" \t\r\n");
            arg = (s == std::string::npos) ? "" : arg.substr(s, e - s + 1);
            if (!arg.empty()) {
                auto pol = local::parseLocalQueryPolicy(arg);
                config_.local_query_policy = std::string(local::localQueryPolicyToId(pol));
                (void)config_.save();
            }
            std::cout << "Local query policy: " << config_.local_query_policy << "\n\n";
            continue;
        }

        std::string sys = config_.system_prompt;
        bool forwardShellMode = false;
        const auto localPolicy = local::parseLocalQueryPolicy(config_.local_query_policy);
        if (localPolicy != local::LocalQueryPolicy::Off) {
            auto localMatch = local::matchLocalQuery(line, false);
            if (localMatch.kind != local::MatchKind::None) {
                bool approved = (localPolicy == local::LocalQueryPolicy::Auto);
                if (!approved) {
                    std::cout << "\033[1;36m[Local Task]\033[0m " << localMatch.label << "\n"
                              << "Will execute: \033[1;37m" << localMatch.commandPreview << "\033[0m\n"
                              << "Execute? [y=Allow / s=Forward to AI Shell Mode / N=Cancel]: " << std::flush;
                    std::string ans;
                    std::getline(std::cin, ans);
                    if (!ans.empty() && (ans[0] == 'y' || ans[0] == 'Y')) {
                        approved = true;
                    } else if (!ans.empty() && (ans[0] == 's' || ans[0] == 'S')) {
                        forwardShellMode = true;
                    } else {
                        std::cout << "Local task cancelled.\n\n";
                        continue;
                    }
                }
                if (approved) {
                    auto localRes = local::executeLocalTask(localMatch);
                    if (localMatch.kind == local::MatchKind::Exact) {
                        std::cout << "\033[1;32m[Local System · " << localRes.commandPreview << "]\033[0m\n"
                                  << localRes.output << "\n\n";
                        conversation_.addMessage(Role::User, line);
                        conversation_.addMessage(Role::Assistant, localRes.output, false, "", false, "local", localRes.commandPreview);
                        continue;
                    }
                    if (localRes.ok && !localRes.contextSnippet.empty()) {
                        if (!sys.empty()) sys += "\n\n";
                        sys += "[Live Local Context]\n" + localRes.contextSnippet + "\n[/Live Local Context]";
                    }
                }
            }
        }

        if (forwardShellMode) {
            (void)executeSinglePrompt(line, currentEngine, sys, true, false, webSearchEnabled, line);
            std::cout << "\n";
            continue;
        }

        conversation_.addMessage(Role::User, line);
        auto client = ConversationManager::createClient(currentEngine, config_);
        if (!client) {
            std::cout << "\033[1;31mError creating client for " << currentEngine << "\033[0m\n\n";
            continue;
        }

        std::string sourcesFooter;
        if (webSearchEnabled) {
            rag::WebSearchOptions webOpts;
            webOpts.provider = rag::parseSearchProvider(config_.web_search_provider);
            std::cout << "\033[1;34m[Web Search]\033[0m Searching via "
                      << rag::searchProviderLabel(webOpts.provider) << "...\r" << std::flush;
            auto ragRes = rag::runWebSearchRag(line, webOpts);
            std::cout << "\r\033[K";
            if (ragRes.ok) {
                if (!sys.empty()) sys += "\n\n";
                sys += ragRes.contextPrompt;
                sourcesFooter = ragRes.sourcesMarkdown;
            } else {
                std::cout << "\033[1;33m[Web Search Warning]\033[0m " << ragRes.error << "\n";
            }
        }

        std::cout << "\033[1;35mAI: \033[0m";
        auto msgs = conversation_.getContextMessages();
        std::string response;
        if (config_.stream_output) {
            auto onToken = [](std::string_view token) {
                std::cout << token << std::flush;
            };
            response = client->chat(msgs, sys, onToken);
        } else {
            response = client->chat(msgs, sys, nullptr);
            std::cout << response;
        }
        if (!sourcesFooter.empty()) {
            std::cout << sourcesFooter;
            response += sourcesFooter;
        }
        std::cout << "\n\n";
        conversation_.addMessage(Role::Assistant, response, false, "", false, currentEngine, config_.resolveModel(currentEngine));
    }

    return 0;
}

} // namespace ulwai::cli
