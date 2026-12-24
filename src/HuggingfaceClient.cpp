/**
 * @file HuggingfaceClient.cpp
 * @brief Hugging Face Serverless Inference API Client.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Implements `IApiClient` for the Hugging Face Serverless Inference API
 *   (`https://api-inference.huggingface.co/models/<model_id>`).
 *   Provides direct access to open models hosted on the Hugging Face Hub (e.g. `mistralai/Mistral-7B-Instruct-v0.2`).
 *
 * PROTOCOL DETAILS:
 *   - Authenticates via `Authorization: Bearer <HF_TOKEN>`.
 *   - Formats multi-turn chat history into standard Hugging Face conversation/prompt payload structures.
 *   - Handles Hugging Face JSON response formats (generated text array or conversation format).
 *   - Simulates streaming callback delivery for consistent user experience.
 */

#include "ulwai/HuggingfaceClient.hpp"
#include "ulwai/Utils.hpp"
#include "ulwai/CurlRaii.hpp"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <sstream>
#include <iostream>

namespace ulwai {

using json = nlohmann::json;

HuggingfaceClient::HuggingfaceClient(std::string api_key,
                                     std::string model,
                                     std::string endpoint,
                                     double temperature,
                                     int max_tokens)
    : api_key_(std::move(api_key)),
      model_(std::move(model)),
      endpoint_(std::move(endpoint)),
      temperature_(temperature),
      max_tokens_(max_tokens)
{
    if (endpoint_.empty()) {
        endpoint_ = "https://api-inference.huggingface.co/models/";
    }
    if (model_.empty()) {
        model_ = "mistralai/Mistral-7B-Instruct-v0.2";
    }
}

std::string HuggingfaceClient::chat(
    const std::vector<ChatMessage>& messages,
    const std::string& system_prompt,
    StreamCallback onToken)
{
    if (api_key_.empty()) {
        std::string err = "Hugging Face API token required. Set it in Settings or via --api-key";
        if (onToken) onToken(err);
        return err;
    }

    net::UniqueCurl curl(curl_easy_init());
    if (!curl) return "Error: Failed to initialize CURL";

    std::string fullUrl = endpoint_;
    if (!fullUrl.empty() && fullUrl.back() != '/') fullUrl += '/';
    fullUrl += model_;

    std::string formattedInput;
    if (!system_prompt.empty()) {
        formattedInput = "System: " + system_prompt + "\n\n";
    }
    for (const auto& msg : messages) {
        if (msg.role == Role::User) {
            formattedInput += "User: " + msg.content + "\n\n";
        } else if (msg.role == Role::Assistant) {
            formattedInput += "Assistant: " + msg.content + "\n\n";
        } else {
            formattedInput += "System: " + msg.content + "\n\n";
        }
    }
    formattedInput += "Assistant:";

    json req;
    req["inputs"] = formattedInput;
    if (max_tokens_ > 0) {
        req["parameters"]["max_new_tokens"] = max_tokens_;
    }
    req["parameters"]["temperature"] = temperature_;

    std::string payload = req.dump();
    std::string rawResponse;

    net::UniqueCurlSlist headers;
    net::appendHeader(headers, "Content-Type: application/json");
    std::string auth = "Authorization: Bearer " + api_key_;
    net::appendHeader(headers, auth.c_str());

    curl_easy_setopt(curl.get(), CURLOPT_URL, fullUrl.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, utils::curlWriteCallback);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &rawResponse);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 60L);
    net::configureCurlCancellation(curl.get(), cancel_flag_);

    CURLcode res = curl_easy_perform(curl.get());

    if (res == CURLE_ABORTED_BY_CALLBACK) {
        return "";
    }

    if (res != CURLE_OK) {
        std::string err = std::string("Network Error (CURL): ") + curl_easy_strerror(res);
        if (onToken) onToken(err);
        return err;
    }

    long httpCode = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &httpCode);

    std::string result;
    try {
        auto j = json::parse(rawResponse);
        if (httpCode < 400 && j.is_array() && !j.empty() && j[0].is_object() &&
            j[0].contains("generated_text") && j[0]["generated_text"].is_string()) {
            result = j[0]["generated_text"].get<std::string>();
            if (result.starts_with(formattedInput)) {
                result = result.substr(formattedInput.size());
            }
        } else if (j.is_object() && j.contains("error")) {
            result = "Hugging Face Error: " + (j["error"].is_string() ? j["error"].get<std::string>() : j["error"].dump());
        } else if (httpCode >= 400) {
            result = "Hugging Face Error: HTTP " + std::to_string(httpCode) + (rawResponse.empty() ? "" : (": " + rawResponse.substr(0, std::min<size_t>(rawResponse.size(), 512))));
        } else {
            result = rawResponse;
        }
    } catch (...) {
        if (httpCode >= 400) {
            result = "Hugging Face Error: HTTP " + std::to_string(httpCode);
        } else {
            result = rawResponse;
        }
    }

    if (onToken) {
        onToken(result);
    }
    return result;
}

} // namespace ulwai
