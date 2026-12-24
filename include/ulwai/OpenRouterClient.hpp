/**
 * @file OpenRouterClient.hpp
 * @brief Multi-Model Gateway Aggregator Client Interface.
 */

#pragma once

#include "ulwai/OpenAIClient.hpp"
#include <string>

namespace ulwai {

class OpenRouterClient : public OpenAIClient {
public:
    explicit OpenRouterClient(std::string api_key,
                     std::string model = "meta-llama/llama-3.1-8b-instruct:free",
                     std::string endpoint = "https://openrouter.ai/api/v1/chat/completions",
                     std::string referer = "https://github.com/EG1DOTIN/ulwai",
                     double temperature = 0.7,
                     int max_tokens = 2048);

    [[nodiscard]] std::string name() const noexcept override {
        return "OpenRouter";
    }
};

} // namespace ulwai
