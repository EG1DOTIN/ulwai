/**
 * @file GeminiClient.hpp
 * @brief Google Gemini API (AI Studio) Client Interface.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Specialization of `OpenAIClient` configured for Google AI Studio's
 *   OpenAI-compatible endpoint (`https://generativelanguage.googleapis.com/v1beta/openai/chat/completions`).
 *   Offers free-tier access for select models (e.g., `gemini-2.5-flash`) without a billing card.
 */

#pragma once

#include "ulwai/OpenAIClient.hpp"
#include <string>

namespace ulwai {

class GeminiClient : public OpenAIClient {
public:
    static constexpr const char* kDefaultModel = "gemini-2.5-flash";
    static constexpr const char* kDefaultEndpoint =
        "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions";

    explicit GeminiClient(std::string api_key,
                          std::string model = kDefaultModel,
                          std::string endpoint = kDefaultEndpoint,
                          double temperature = 0.7,
                          int max_tokens = 2048)
        : OpenAIClient(std::move(api_key),
                       model.empty() ? std::string(kDefaultModel) : std::move(model),
                       endpoint.empty() ? std::string(kDefaultEndpoint) : std::move(endpoint),
                       temperature,
                       max_tokens)
    {
        setErrorPrefix("Gemini Error: ");
        setRequireApiKey(true, "Google Gemini API key required. Set it in Settings, GEMINI_API_KEY, or via --api-key");
    }

    [[nodiscard]] std::string name() const noexcept override {
        return "Google Gemini";
    }
};

} // namespace ulwai
