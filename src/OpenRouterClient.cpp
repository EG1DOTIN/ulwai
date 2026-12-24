/**
 * @file OpenRouterClient.cpp
 * @brief OpenRouter Multi-Model Aggregator API Client.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Implements `IApiClient` for the OpenRouter aggregation service (`https://openrouter.ai`).
 *   Provides a single unified interface to hundreds of top open-weights (Llama 3, Mistral,
 *   Qwen, Gemma, DeepSeek) and proprietary AI models (Claude, Gemini, GPT-4), including
 *   completely free tier models like `meta-llama/llama-3.1-8b-instruct:free`.
 *
 * IMPLEMENTATION DETAILS:
 *   - Attaches OpenRouter-specific ranking headers: `HTTP-Referer` and `X-Title: ULWAI AI Assistant`.
 *   - Parses standard SSE streaming responses (`openRouterStreamCallback`).
 *   - Fallback error extraction with clean user messaging when quotas or invalid keys are detected.
 */

#include "ulwai/OpenRouterClient.hpp"
#include <vector>

namespace ulwai {

OpenRouterClient::OpenRouterClient(std::string api_key,
                                   std::string model,
                                   std::string endpoint,
                                   std::string referer,
                                   double temperature,
                                   int max_tokens)
    : OpenAIClient(std::move(api_key),
                   model.empty() ? "meta-llama/llama-3.1-8b-instruct:free" : std::move(model),
                   endpoint.empty() ? "https://openrouter.ai/api/v1/chat/completions" : std::move(endpoint),
                   temperature,
                   max_tokens)
{
    std::vector<std::string> headers;
    if (!referer.empty()) {
        headers.push_back("HTTP-Referer: " + referer);
    }
    headers.push_back("X-Title: ULWAI-AI-Assistant");
    setExtraHeaders(std::move(headers));
    setErrorPrefix("OpenRouter Error: ");
    setRequireApiKey(true, "OpenRouter API Key required. Set it in Settings or via --api-key");
}

} // namespace ulwai
