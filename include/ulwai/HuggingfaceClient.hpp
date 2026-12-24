/**
 * @file HuggingfaceClient.hpp
 * @brief Hugging Face Serverless Inference API Client Interface.
 */

#pragma once

#include "ulwai/IApiClient.hpp"
#include <atomic>
#include <string>

namespace ulwai {

class HuggingfaceClient : public IApiClient {
public:
    HuggingfaceClient(std::string api_key,
                      std::string model = "mistralai/Mistral-7B-Instruct-v0.2",
                      std::string endpoint = "https://api-inference.huggingface.co/models/",
                      double temperature = 0.7,
                      int max_tokens = 2048);

    [[nodiscard]] std::string chat(
        const std::vector<ChatMessage>& messages,
        const std::string& system_prompt = "",
        StreamCallback onToken = nullptr) override;

    [[nodiscard]] std::string name() const noexcept override {
        return "Hugging Face";
    }

    void setCancelFlag(const std::atomic<bool>* flag) noexcept override {
        cancel_flag_ = flag;
    }

private:
    std::string api_key_;
    std::string model_;
    std::string endpoint_;
    double temperature_{0.7};
    int max_tokens_{2048};
    const std::atomic<bool>* cancel_flag_{nullptr};
};

} // namespace ulwai
