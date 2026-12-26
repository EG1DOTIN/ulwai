/**
 * @file GroqClient.hpp
 * @brief Groq Cloud API Client Interface.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Specialization of `OpenAIClient` configured for Groq's OpenAI-compatible
 *   endpoint (`https://api.groq.com/openai/v1/chat/completions`).
 *   Provides fast, free rate-limited inference for eligible open-weight models.
 */

#pragma once

#include "ulwai/OpenAIClient.hpp"
#include <string>

namespace ulwai {

class GroqClient : public OpenAIClient {
public:
    static constexpr const char* kDefaultModel = "openai/gpt-oss-120b";
    static constexpr const char* kDefaultEndpoint = "https://api.groq.com/openai/v1/chat/completions";

    explicit GroqClient(std::string api_key,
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
        setErrorPrefix("Groq Error: ");
        setRequireApiKey(true, "Groq API key required. Set it in Settings, GROQ_API_KEY, or via --api-key");
    }

    [[nodiscard]] std::string name() const noexcept override {
        return "Groq";
    }
};

} // namespace ulwai
