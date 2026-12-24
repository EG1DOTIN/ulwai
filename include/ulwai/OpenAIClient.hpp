/**
 * @file OpenAIClient.hpp
 * @brief OpenAI & OpenAI-Compatible REST/SSE Streaming Engine Interface.
 */

#pragma once

#include "ulwai/IApiClient.hpp"
#include <atomic>
#include <string>
#include <utility>
#include <vector>

namespace ulwai {

class OpenAIClient : public IApiClient {
public:
    OpenAIClient(std::string api_key,
                 std::string model = "gpt-4o-mini",
                 std::string endpoint = "https://api.openai.com/v1/chat/completions",
                 double temperature = 0.7,
                 int max_tokens = 2048);

    [[nodiscard]] std::string chat(
        const std::vector<ChatMessage>& messages,
        const std::string& system_prompt = "",
        StreamCallback onToken = nullptr) override;

    [[nodiscard]] std::string name() const noexcept override {
        return "OpenAI-Compatible";
    }

    void setCancelFlag(const std::atomic<bool>* flag) noexcept override {
        cancel_flag_ = flag;
    }

protected:
    void setExtraHeaders(std::vector<std::string> headers) {
        extra_headers_ = std::move(headers);
    }
    void setErrorPrefix(std::string prefix) {
        error_prefix_ = std::move(prefix);
    }
    void setRequireApiKey(bool require, std::string missingMessage = "") {
        require_api_key_ = require;
        missing_key_message_ = std::move(missingMessage);
    }

private:
    std::string api_key_;
    std::string model_;
    std::string endpoint_;
    double temperature_{0.7};
    int max_tokens_{2048};
    std::vector<std::string> extra_headers_;
    std::string error_prefix_{"API Error: "};
    bool require_api_key_{false};
    std::string missing_key_message_;
    const std::atomic<bool>* cancel_flag_{nullptr};
};

} // namespace ulwai
