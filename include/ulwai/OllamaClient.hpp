/**
 * @file OllamaClient.hpp
 * @brief Local Offline Inference Client for Ollama & llama.cpp.
 */

#pragma once

#include "ulwai/IApiClient.hpp"
#include <atomic>
#include <string>

namespace ulwai {

class OllamaClient : public IApiClient {
public:
    explicit OllamaClient(std::string endpoint = "http://localhost:11434/api/chat",
                          std::string model = "llama3",
                          double temperature = 0.7,
                          int max_tokens = 2048);

    [[nodiscard]] std::string chat(
        const std::vector<ChatMessage>& messages,
        const std::string& system_prompt = "",
        StreamCallback onToken = nullptr) override;

    [[nodiscard]] std::string name() const noexcept override {
        return "Ollama (Local)";
    }

    void setCancelFlag(const std::atomic<bool>* flag) noexcept override {
        cancel_flag_ = flag;
    }

private:
    std::string endpoint_;
    std::string model_;
    double temperature_{0.7};
    int max_tokens_{2048};
    const std::atomic<bool>* cancel_flag_{nullptr};
};

} // namespace ulwai
