/**
 * @file IApiClient.hpp
 * @brief Abstract Base Interface for all AI Model & Search Providers.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Defines the polymorphic contract for executing chat completions and streaming tokens.
 *   All 7 AI backends (Pollinations, DuckDuckGo, Ollama, OpenAI-Compatible, OpenRouter, Google Gemini, Groq)
 *   implement this interface.
 *
 * DESIGN PATTERNS:
 *   - Strategy Pattern: `ConversationManager` and `AiWorker` operate entirely on `IApiClient`
 *     pointers without knowing the underlying transport, protocol, or provider specifics.
 *   - Observer / Callback: Token streaming is handled via optional `StreamCallback` lambdas.
 */

#pragma once

#include "ulwai/Types.hpp"
#include <atomic>
#include <string>
#include <vector>

namespace ulwai {

class IApiClient {
public:
    virtual ~IApiClient() = default;

    [[nodiscard]] virtual std::string chat(
        const std::vector<ChatMessage>& messages,
        const std::string& system_prompt = "",
        StreamCallback onToken = nullptr) = 0;

    [[nodiscard]] std::string chatSingle(
        const std::string& prompt,
        const std::string& system_prompt = "",
        StreamCallback onToken = nullptr)
    {
        std::vector<ChatMessage> msgs;
        msgs.push_back({Role::User, prompt, "", {}, false, "", false, "", ""});
        return chat(msgs, system_prompt, onToken);
    }

    [[nodiscard]] virtual std::string name() const noexcept = 0;

    /**
     * @brief Optional cooperative cancellation flag checked during in-flight network requests.
     *        Caller owns the pointed-to atomic and must keep it alive until chat() returns
     *        (or reset it to nullptr).
     */
    virtual void setCancelFlag(const std::atomic<bool>* /*flag*/) noexcept {}
};

} // namespace ulwai
