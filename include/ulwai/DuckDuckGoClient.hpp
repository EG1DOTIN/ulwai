/**
 * @file DuckDuckGoClient.hpp
 * @brief Free Instant Search, Wikipedia Abstract & Math Client Interface.
 */

#pragma once

#include "ulwai/IApiClient.hpp"
#include <atomic>
#include <string>

namespace ulwai {

class DuckDuckGoClient : public IApiClient {
public:
    explicit DuckDuckGoClient(std::string endpoint = "https://api.duckduckgo.com/");

    [[nodiscard]] std::string chat(
        const std::vector<ChatMessage>& messages,
        const std::string& system_prompt = "",
        StreamCallback onToken = nullptr) override;

    [[nodiscard]] std::string name() const noexcept override {
        return "DuckDuckGo";
    }

    void setCancelFlag(const std::atomic<bool>* flag) noexcept override {
        cancel_flag_ = flag;
    }

private:
    std::string endpoint_;
    const std::atomic<bool>* cancel_flag_{nullptr};
};

} // namespace ulwai
