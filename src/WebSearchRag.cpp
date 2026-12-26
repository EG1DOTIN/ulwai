/**
 * @file WebSearchRag.cpp
 * @brief Fast, zero-scraping Web Search RAG implementation (parallel keyless JSON APIs + Tavily/SearXNG).
 */

#include "ulwai/WebSearchRag.hpp"
#include "ulwai/CurlRaii.hpp"
#include "ulwai/Utils.hpp"
#include "ulwai/Version.hpp"
#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <future>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace ulwai::rag {

namespace {

using json = nlohmann::json;

constexpr const char* kDefaultTavilyEndpoint = "https://api.tavily.com/search";
constexpr const char* kDefaultDdgIaEndpoint = "https://api.duckduckgo.com/";
constexpr const char* kDefaultWikipediaEndpoint =
    "https://en.wikipedia.org/w/api.php?action=query&list=search&format=json&utf8=1";
constexpr const char* kDefaultStackExchangeEndpoint =
    "https://api.stackexchange.com/2.3/search/advanced";

struct BoundedBuffer {
    std::string data;
    size_t maxBytes{256ULL * 1024ULL};
    bool truncated{false};
};

struct ProviderFetchOutcome {
    std::string name;
    std::vector<SearchResult> results;
    std::string error;
    bool skipPageFetch{false};
};

size_t boundedWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    auto* buf = static_cast<BoundedBuffer*>(userp);
    const size_t incoming = size * nmemb;
    if (buf->data.size() >= buf->maxBytes) {
        buf->truncated = true;
        return 0;
    }
    const size_t remaining = buf->maxBytes - buf->data.size();
    const size_t toCopy = std::min(incoming, remaining);
    buf->data.append(static_cast<const char*>(contents), toCopy);
    if (toCopy < incoming) {
        buf->truncated = true;
        return 0;
    }
    return incoming;
}

std::string buildUserAgent() {
    return std::string("ULWAI/") + std::string(ulwai::getVersion()) + " (https://github.com/EG1DOTIN/ulwai)";
}

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool startsWithCaseInsensitive(std::string_view s, std::string_view prefix) noexcept {
    if (s.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

size_t findCaseInsensitive(std::string_view haystack, std::string_view needle, size_t pos = 0) noexcept {
    if (needle.empty()) return pos;
    if (pos >= haystack.size() || needle.size() > haystack.size() - pos) return std::string_view::npos;
    auto it = std::search(
        haystack.begin() + static_cast<std::ptrdiff_t>(pos),
        haystack.end(),
        needle.begin(),
        needle.end(),
        [](unsigned char a, unsigned char b) {
            return std::tolower(a) == std::tolower(b);
        });
    return it == haystack.end() ? std::string_view::npos : static_cast<size_t>(it - haystack.begin());
}

void appendUtf8(std::string& out, unsigned long cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string trimWhitespace(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

std::string collapseWhitespace(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    bool inSpace = true;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            if (!inSpace) {
                out.push_back(' ');
                inSpace = true;
            }
        } else {
            out.push_back(static_cast<char>(c));
            inSpace = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

int hexVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

const std::unordered_set<std::string_view>& stopWords() {
    static const std::unordered_set<std::string_view> kStops = {
        "a", "an", "and", "are", "as", "at", "be", "but", "by", "can", "did", "do", "does",
        "for", "from", "had", "has", "have", "he", "her", "him", "his", "how", "i", "if",
        "in", "into", "is", "it", "its", "just", "me", "my", "no", "not", "of", "on", "or",
        "our", "she", "so", "that", "the", "their", "them", "then", "there", "these", "they",
        "this", "to", "too", "us", "was", "we", "were", "what", "when", "where", "which",
        "who", "why", "will", "with", "would", "you", "your"
    };
    return kStops;
}

std::vector<std::string> tokenize(std::string_view text) {
    std::vector<std::string> tokens;
    std::string cur;
    cur.reserve(24);
    const auto& stops = stopWords();

    auto flush = [&]() {
        if (cur.size() >= 2 && !stops.contains(cur)) {
            tokens.push_back(std::move(cur));
        }
        cur.clear();
    };

    for (unsigned char c : text) {
        if (std::isalnum(c)) {
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else {
            flush();
        }
    }
    flush();
    return tokens;
}

std::string httpRequest(
    const std::string& url,
    const std::string* jsonPostBody,
    long connectTimeoutMs,
    long totalTimeoutMs,
    size_t maxBytes,
    bool requireHtmlContentType,
    const std::atomic<bool>* cancelFlag,
    std::string* outError = nullptr)
{
    if (!isSafeHttpUrl(url)) {
        if (outError) *outError = "Blocked non-HTTP(S) URL";
        return "";
    }

    net::UniqueCurl curl(curl_easy_init());
    if (!curl) {
        if (outError) *outError = "Failed to initialize CURL";
        return "";
    }

    BoundedBuffer buf;
    buf.maxBytes = maxBytes;
    const std::string ua = buildUserAgent();

    net::UniqueCurlSlist headers;
    if (jsonPostBody) {
        net::appendHeader(headers, "Content-Type: application/json");
        net::appendHeader(headers, "Accept: application/json");
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, jsonPostBody->c_str());
    } else if (requireHtmlContentType) {
        net::appendHeader(headers, "Accept: text/html,application/xhtml+xml;q=0.9,*/*;q=0.1");
    } else {
        net::appendHeader(headers, "Accept: application/json");
    }

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, ua.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, ""); // Enable gzip/deflate
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, connectTimeoutMs);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, totalTimeoutMs);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, boundedWriteCallback);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &buf);
    net::configureCurlCancellation(curl.get(), cancelFlag);

    CURLcode res = curl_easy_perform(curl.get());

    if (res == CURLE_ABORTED_BY_CALLBACK) {
        if (outError) *outError = "Cancelled";
        return "";
    }
    if (res != CURLE_OK && !(res == CURLE_WRITE_ERROR && buf.truncated)) {
        if (outError) *outError = curl_easy_strerror(res);
        return "";
    }

    long httpCode = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &httpCode);
    if (httpCode >= 400) {
        if (outError) *outError = "HTTP " + std::to_string(httpCode);
        return "";
    }

    if (requireHtmlContentType) {
        char* ct = nullptr;
        if (curl_easy_getinfo(curl.get(), CURLINFO_CONTENT_TYPE, &ct) == CURLE_OK && ct != nullptr) {
            std::string_view ctView(ct);
            if (!startsWithCaseInsensitive(ctView, "text/") &&
                findCaseInsensitive(ctView, "xhtml") == std::string_view::npos) {
                if (outError) *outError = "Non-text content type";
                return "";
            }
        }
    }

    return std::move(buf.data);
}

std::string sanitizeLinkText(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '[' || c == ']' || c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return collapseWhitespace(out);
}

std::string resolveConfigValue(const std::string& explicitValue, const char* envName, const char* fallback = "") {
    if (!explicitValue.empty()) return explicitValue;
    const char* val = std::getenv(envName);
    if (val && *val != '\0') return std::string(val);
    return fallback ? std::string(fallback) : std::string();
}

std::string buildSearxngUrl(std::string baseUrl, std::string_view query) {
    while (!baseUrl.empty() && baseUrl.back() == '/') {
        baseUrl.pop_back();
    }
    if (!baseUrl.ends_with("/search")) {
        baseUrl += "/search";
    }
    return baseUrl + "?format=json&q=" + utils::urlEncode(query);
}

std::string appendQueryParam(std::string url, std::string_view kv) {
    url.push_back(url.find('?') == std::string::npos ? '?' : '&');
    url.append(kv);
    return url;
}

ProviderFetchOutcome fetchTavily(
    const std::string& query,
    const WebSearchOptions& options,
    const std::atomic<bool>* cancelFlag)
{
    ProviderFetchOutcome out;
    out.name = "Tavily";
    const std::string key = resolveConfigValue(options.tavilyApiKey, "TAVILY_API_KEY");
    if (key.empty()) {
        out.error = "TAVILY_API_KEY not set (free 1,000/mo at app.tavily.com)";
        return out;
    }
    const std::string endpoint = resolveConfigValue(options.tavilyEndpoint, "TAVILY_ENDPOINT", kDefaultTavilyEndpoint);
    json req;
    req["api_key"] = key;
    req["query"] = query;
    req["search_depth"] = "basic";
    req["max_results"] = options.maxResults;
    std::string payload = req.dump();

    const long connectMs = std::min(options.searchTimeoutMs, 2000L);
    std::string body = httpRequest(endpoint, &payload, connectMs, options.searchTimeoutMs,
                                   options.maxPageBytes, false, cancelFlag, &out.error);
    if (!body.empty()) {
        out.results = parseTavilyJson(body, options.maxResults);
        out.skipPageFetch = true;
        if (out.results.empty() && out.error.empty()) {
            out.error = "0 results";
        }
    }
    return out;
}

ProviderFetchOutcome fetchSearxng(
    const std::string& query,
    const WebSearchOptions& options,
    const std::atomic<bool>* cancelFlag)
{
    ProviderFetchOutcome out;
    out.name = "SearXNG";
    const std::string base = resolveConfigValue(options.searxngUrl, "SEARXNG_URL");
    if (base.empty()) {
        out.error = "SEARXNG_URL not set";
        return out;
    }
    const std::string url = buildSearxngUrl(base, query);
    const long connectMs = std::min(options.searchTimeoutMs, 2000L);
    std::string body = httpRequest(url, nullptr, connectMs, options.searchTimeoutMs,
                                   options.maxPageBytes, false, cancelFlag, &out.error);
    if (!body.empty()) {
        out.results = parseSearxngJson(body, options.maxResults);
        if (out.results.empty() && out.error.empty()) {
            out.error = "0 results";
        }
    }
    return out;
}

ProviderFetchOutcome fetchDuckDuckGoIa(
    const std::string& query,
    const WebSearchOptions& options,
    const std::atomic<bool>* cancelFlag)
{
    ProviderFetchOutcome out;
    out.name = "DuckDuckGo";
    std::string base = resolveConfigValue(options.duckDuckGoEndpoint, "DDG_IA_ENDPOINT", kDefaultDdgIaEndpoint);
    std::string url = appendQueryParam(std::move(base), "q=" + utils::urlEncode(query));
    url = appendQueryParam(std::move(url), "format=json");
    url = appendQueryParam(std::move(url), "no_html=1");
    url = appendQueryParam(std::move(url), "skip_disambig=1");

    const long connectMs = std::min(options.searchTimeoutMs, 2000L);
    std::string body = httpRequest(url, nullptr, connectMs, options.searchTimeoutMs,
                                   options.maxPageBytes, false, cancelFlag, &out.error);
    if (!body.empty()) {
        out.results = parseDuckDuckGoInstantJson(body, options.maxResults);
        if (out.results.empty() && out.error.empty()) {
            out.error = "0 instant results";
        }
    }
    return out;
}

ProviderFetchOutcome fetchWikipedia(
    const std::string& query,
    const WebSearchOptions& options,
    const std::atomic<bool>* cancelFlag)
{
    ProviderFetchOutcome out;
    out.name = "Wikipedia";
    std::string base = resolveConfigValue(options.wikipediaEndpoint, "WIKIPEDIA_API_ENDPOINT", kDefaultWikipediaEndpoint);
    std::string url = appendQueryParam(std::move(base), "srlimit=" + std::to_string(options.maxResults));
    url = appendQueryParam(std::move(url), "srsearch=" + utils::urlEncode(query));

    const long connectMs = std::min(options.searchTimeoutMs, 2000L);
    std::string body = httpRequest(url, nullptr, connectMs, options.searchTimeoutMs,
                                   options.maxPageBytes, false, cancelFlag, &out.error);
    if (!body.empty()) {
        out.results = parseWikipediaJson(body, options.maxResults);
        if (out.results.empty() && out.error.empty()) {
            out.error = "0 results";
        }
    }
    return out;
}

ProviderFetchOutcome fetchStackOverflow(
    const std::string& query,
    const WebSearchOptions& options,
    const std::atomic<bool>* cancelFlag)
{
    ProviderFetchOutcome out;
    out.name = "Stack Overflow";
    std::string base = resolveConfigValue(
        options.stackExchangeEndpoint, "STACKEXCHANGE_API_ENDPOINT", kDefaultStackExchangeEndpoint);
    std::string url = appendQueryParam(std::move(base), "order=desc");
    url = appendQueryParam(std::move(url), "sort=relevance");
    url = appendQueryParam(std::move(url), "site=stackoverflow");
    url = appendQueryParam(std::move(url), "pagesize=" + std::to_string(options.maxResults));
    url = appendQueryParam(std::move(url), "q=" + utils::urlEncode(query));

    const long connectMs = std::min(options.searchTimeoutMs, 2000L);
    std::string body = httpRequest(url, nullptr, connectMs, options.searchTimeoutMs,
                                   options.maxPageBytes, false, cancelFlag, &out.error);
    if (!body.empty()) {
        out.results = parseStackExchangeJson(body, options.maxResults);
        out.skipPageFetch = true; // Stack Overflow pages are large; concise metadata stays fast
        if (out.results.empty() && out.error.empty()) {
            out.error = "0 results";
        }
    }
    return out;
}

} // namespace

SearchProvider parseSearchProvider(std::string_view id) noexcept {
    std::string lower = toLowerAscii(trimWhitespace(id));
    if (lower == "duckduckgo" || lower == "ddg") return SearchProvider::DuckDuckGo;
    if (lower == "wikipedia" || lower == "wiki") return SearchProvider::Wikipedia;
    if (lower == "stackoverflow" || lower == "so" || lower == "stackexchange") return SearchProvider::StackOverflow;
    if (lower == "tavily") return SearchProvider::Tavily;
    if (lower == "searxng" || lower == "searx") return SearchProvider::Searxng;
    return SearchProvider::Auto;
}

std::string_view searchProviderToId(SearchProvider provider) noexcept {
    switch (provider) {
        case SearchProvider::DuckDuckGo:    return "duckduckgo";
        case SearchProvider::Wikipedia:     return "wikipedia";
        case SearchProvider::StackOverflow: return "stackoverflow";
        case SearchProvider::Tavily:        return "tavily";
        case SearchProvider::Searxng:       return "searxng";
        case SearchProvider::Auto:          return "auto";
    }
    return "auto";
}

std::string_view searchProviderLabel(SearchProvider provider) noexcept {
    switch (provider) {
        case SearchProvider::DuckDuckGo:    return "DuckDuckGo (Instant)";
        case SearchProvider::Wikipedia:     return "Wikipedia";
        case SearchProvider::StackOverflow: return "Stack Overflow";
        case SearchProvider::Tavily:        return "Tavily (Web)";
        case SearchProvider::Searxng:       return "SearXNG (Local)";
        case SearchProvider::Auto:          return "Auto (All Free)";
    }
    return "Auto (All Free)";
}

std::string decodeHtmlEntities(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        if (input[i] != '&') {
            out.push_back(input[i++]);
            continue;
        }
        size_t semi = input.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 10) {
            out.push_back(input[i++]);
            continue;
        }
        std::string_view entity = input.substr(i + 1, semi - i - 1);
        if (entity == "amp") out.push_back('&');
        else if (entity == "lt") out.push_back('<');
        else if (entity == "gt") out.push_back('>');
        else if (entity == "quot") out.push_back('"');
        else if (entity == "apos" || entity == "#39" || entity == "#x27" || entity == "#X27") out.push_back('\'');
        else if (entity == "nbsp" || entity == "#160") out.push_back(' ');
        else if (entity.starts_with("#x") || entity.starts_with("#X")) {
            unsigned long cp = 0;
            bool valid = entity.size() > 2;
            for (size_t k = 2; k < entity.size(); ++k) {
                int v = hexVal(entity[k]);
                if (v < 0) { valid = false; break; }
                cp = (cp << 4) | static_cast<unsigned long>(v);
            }
            if (valid && cp > 0 && cp <= 0x10FFFF) appendUtf8(out, cp);
            else out.append(input.substr(i, semi - i + 1));
        } else if (entity.starts_with('#')) {
            unsigned long cp = 0;
            bool valid = entity.size() > 1;
            for (size_t k = 1; k < entity.size(); ++k) {
                if (!std::isdigit(static_cast<unsigned char>(entity[k]))) { valid = false; break; }
                cp = cp * 10 + static_cast<unsigned long>(entity[k] - '0');
            }
            if (valid && cp > 0 && cp <= 0x10FFFF) appendUtf8(out, cp);
            else out.append(input.substr(i, semi - i + 1));
        } else {
            out.append(input.substr(i, semi - i + 1));
        }
        i = semi + 1;
    }
    return out;
}

bool isSafeHttpUrl(std::string_view url) noexcept {
    return startsWithCaseInsensitive(url, "https://") ||
           startsWithCaseInsensitive(url, "http://");
}

bool isSingleHttpUrl(std::string_view text) noexcept {
    const std::string trimmed = trimWhitespace(text);
    if (!isSafeHttpUrl(trimmed)) return false;
    for (unsigned char c : trimmed) {
        if (std::isspace(c)) return false;
    }
    return trimmed.size() > 10;
}

std::string htmlToText(std::string_view html) {
    std::string raw;
    raw.reserve(std::min<size_t>(html.size(), 65536));

    static constexpr std::string_view kSkipTags[] = {
        "script", "style", "noscript", "svg", "nav", "footer", "header", "aside"
    };

    size_t i = 0;
    while (i < html.size()) {
        if (html[i] != '<') {
            raw.push_back(html[i++]);
            continue;
        }
        if (html.substr(i, 4) == "<!--") {
            size_t endComment = html.find("-->", i + 4);
            if (endComment == std::string_view::npos) break;
            i = endComment + 3;
            raw.push_back(' ');
            continue;
        }
        size_t tagEnd = html.find('>', i + 1);
        if (tagEnd == std::string_view::npos) break;

        std::string_view inside = html.substr(i + 1, tagEnd - i - 1);
        bool skippedBlock = false;
        if (!inside.empty() && inside[0] != '/') {
            size_t nameEnd = 0;
            while (nameEnd < inside.size() &&
                   (std::isalnum(static_cast<unsigned char>(inside[nameEnd])) || inside[nameEnd] == '-')) {
                ++nameEnd;
            }
            std::string_view tagName = inside.substr(0, nameEnd);
            bool selfClosing = (!inside.empty() && inside.back() == '/');
            if (!selfClosing) {
                for (std::string_view skip : kSkipTags) {
                    if (tagName.size() == skip.size() && startsWithCaseInsensitive(tagName, skip)) {
                        std::string closeNeedle = "</";
                        closeNeedle.append(skip);
                        size_t closePos = findCaseInsensitive(html, closeNeedle, tagEnd + 1);
                        if (closePos != std::string_view::npos) {
                            size_t closeGt = html.find('>', closePos + closeNeedle.size());
                            i = (closeGt == std::string_view::npos) ? html.size() : closeGt + 1;
                        } else {
                            i = html.size();
                        }
                        raw.push_back(' ');
                        skippedBlock = true;
                        break;
                    }
                }
            }
        }
        if (!skippedBlock) {
            i = tagEnd + 1;
            raw.push_back(' ');
        }
    }

    return collapseWhitespace(decodeHtmlEntities(raw));
}

std::vector<SearchResult> parseTavilyJson(std::string_view jsonBody, size_t maxResults) {
    std::vector<SearchResult> results;
    if (jsonBody.empty() || maxResults == 0) return results;

    auto j = json::parse(jsonBody, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("results") || !j["results"].is_array()) {
        return results;
    }

    std::unordered_set<std::string> seenUrls;
    for (const auto& item : j["results"]) {
        if (results.size() >= maxResults) break;
        if (!item.is_object()) continue;
        std::string url = item.value("url", "");
        std::string title = collapseWhitespace(item.value("title", ""));
        std::string content = collapseWhitespace(item.value("content", ""));
        if (!isSafeHttpUrl(url) || title.empty() || seenUrls.contains(url)) continue;
        seenUrls.insert(url);
        results.push_back({std::move(title), std::move(url), std::move(content), "Tavily"});
    }
    return results;
}

std::vector<SearchResult> parseSearxngJson(std::string_view jsonBody, size_t maxResults) {
    std::vector<SearchResult> results;
    if (jsonBody.empty() || maxResults == 0) return results;

    auto j = json::parse(jsonBody, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("results") || !j["results"].is_array()) {
        return results;
    }

    std::unordered_set<std::string> seenUrls;
    for (const auto& item : j["results"]) {
        if (results.size() >= maxResults) break;
        if (!item.is_object()) continue;
        std::string url = item.value("url", "");
        std::string title = htmlToText(item.value("title", ""));
        std::string content = htmlToText(item.value("content", ""));
        if (!isSafeHttpUrl(url) || title.empty() || seenUrls.contains(url)) continue;
        seenUrls.insert(url);
        results.push_back({std::move(title), std::move(url), std::move(content), "SearXNG"});
    }
    return results;
}

std::vector<SearchResult> parseWikipediaJson(std::string_view jsonBody, size_t maxResults) {
    std::vector<SearchResult> results;
    if (jsonBody.empty() || maxResults == 0) return results;

    auto j = json::parse(jsonBody, nullptr, false);
    if (j.is_discarded() || !j.is_object() ||
        !j.contains("query") || !j["query"].is_object() ||
        !j["query"].contains("search") || !j["query"]["search"].is_array()) {
        return results;
    }

    std::unordered_set<std::string> seenUrls;
    for (const auto& item : j["query"]["search"]) {
        if (results.size() >= maxResults) break;
        if (!item.is_object()) continue;
        if (!item.contains("pageid") || !item["pageid"].is_number_integer()) continue;
        const auto pageId = item["pageid"].get<long long>();
        if (pageId <= 0) continue;
        std::string url = "https://en.wikipedia.org/?curid=" + std::to_string(pageId);
        std::string title = collapseWhitespace(item.value("title", ""));
        std::string snippet = htmlToText(item.value("snippet", ""));
        if (title.empty() || seenUrls.contains(url)) continue;
        seenUrls.insert(url);
        results.push_back({std::move(title), std::move(url), std::move(snippet), "Wikipedia"});
    }
    return results;
}

std::vector<SearchResult> parseDuckDuckGoInstantJson(std::string_view jsonBody, size_t maxResults) {
    std::vector<SearchResult> results;
    if (jsonBody.empty() || maxResults == 0) return results;

    auto j = json::parse(jsonBody, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return results;

    std::unordered_set<std::string> seenUrls;
    auto pushUnique = [&](std::string title, std::string url, std::string snippet) {
        if (results.size() >= maxResults) return;
        title = collapseWhitespace(decodeHtmlEntities(title));
        snippet = collapseWhitespace(decodeHtmlEntities(snippet));
        if (snippet.empty() || !isSafeHttpUrl(url) || seenUrls.contains(url)) return;
        if (title.empty()) title = url;
        seenUrls.insert(url);
        results.push_back({std::move(title), std::move(url), std::move(snippet), "DuckDuckGo"});
    };

    const std::string heading = j.value("Heading", "");
    const std::string abstractText = j.value("AbstractText", "");
    const std::string abstractUrl = j.value("AbstractURL", "");
    if (!abstractText.empty() && !abstractUrl.empty()) {
        pushUnique(heading.empty() ? "DuckDuckGo Summary" : heading, abstractUrl, abstractText);
    }

    const std::string defText = j.value("Definition", "");
    const std::string defUrl = j.value("DefinitionURL", "");
    if (!defText.empty() && !defUrl.empty()) {
        pushUnique(heading.empty() ? "Definition" : (heading + " (Definition)"), defUrl, defText);
    }

    if (j.contains("RelatedTopics") && j["RelatedTopics"].is_array()) {
        auto readTopic = [&](const json& topic) {
            if (!topic.is_object()) return;
            const std::string text = topic.value("Text", "");
            const std::string firstUrl = topic.value("FirstURL", "");
            if (text.empty() || firstUrl.empty()) return;
            // Use short prefix before " - " as title when available
            std::string title = text;
            size_t dash = text.find(" - ");
            if (dash != std::string::npos && dash > 0 && dash <= 80) {
                title = text.substr(0, dash);
            } else if (title.size() > 72) {
                title = title.substr(0, 72) + "...";
            }
            pushUnique(std::move(title), firstUrl, text);
        };

        for (const auto& entry : j["RelatedTopics"]) {
            if (results.size() >= maxResults) break;
            if (!entry.is_object()) continue;
            if (entry.contains("Topics") && entry["Topics"].is_array()) {
                for (const auto& nested : entry["Topics"]) {
                    if (results.size() >= maxResults) break;
                    readTopic(nested);
                }
            } else {
                readTopic(entry);
            }
        }
    }

    return results;
}

std::vector<SearchResult> parseStackExchangeJson(std::string_view jsonBody, size_t maxResults) {
    std::vector<SearchResult> results;
    if (jsonBody.empty() || maxResults == 0) return results;

    auto j = json::parse(jsonBody, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("items") || !j["items"].is_array()) {
        return results;
    }

    std::unordered_set<std::string> seenUrls;
    for (const auto& item : j["items"]) {
        if (results.size() >= maxResults) break;
        if (!item.is_object()) continue;
        std::string url = item.value("link", "");
        std::string title = collapseWhitespace(decodeHtmlEntities(item.value("title", "")));
        if (!isSafeHttpUrl(url) || title.empty() || seenUrls.contains(url)) continue;

        std::ostringstream snip;
        snip << title;
        if (item.contains("score") && item["score"].is_number_integer()) {
            snip << " (score: " << item["score"].get<long long>();
            if (item.contains("answer_count") && item["answer_count"].is_number_integer()) {
                snip << ", answers: " << item["answer_count"].get<long long>();
            }
            if (item.value("is_answered", false)) {
                snip << ", answered";
            }
            snip << ")";
        }
        if (item.contains("tags") && item["tags"].is_array() && !item["tags"].empty()) {
            snip << " — Tags: ";
            bool first = true;
            for (const auto& t : item["tags"]) {
                if (!t.is_string()) continue;
                if (!first) snip << ", ";
                snip << t.get<std::string>();
                first = false;
            }
        }

        seenUrls.insert(url);
        results.push_back({std::move(title), std::move(url), snip.str(), "Stack Overflow"});
    }
    return results;
}

std::vector<std::string> chunkText(std::string_view text, size_t chunkSize, size_t chunkOverlap) {
    std::vector<std::string> chunks;
    std::string cleaned = trimWhitespace(text);
    if (cleaned.empty() || chunkSize == 0) return chunks;

    if (chunkOverlap >= chunkSize) {
        chunkOverlap = chunkSize / 4;
    }

    size_t start = 0;
    const size_t n = cleaned.size();
    while (start < n) {
        size_t end = std::min(start + chunkSize, n);
        if (end < n) {
            size_t back = end;
            size_t minBack = start + (chunkSize / 2);
            while (back > minBack && !std::isspace(static_cast<unsigned char>(cleaned[back]))) {
                --back;
            }
            if (back > minBack) {
                end = back;
            }
        }

        std::string piece = trimWhitespace(std::string_view(cleaned).substr(start, end - start));
        if (!piece.empty()) {
            chunks.push_back(std::move(piece));
        }
        if (end >= n) break;

        size_t nextStart = (end > chunkOverlap) ? (end - chunkOverlap) : end;
        if (nextStart > start && nextStart < n &&
            !std::isspace(static_cast<unsigned char>(cleaned[nextStart]))) {
            size_t ws = cleaned.find_first_of(" \t\r\n", nextStart);
            if (ws != std::string::npos && ws < end) {
                nextStart = ws + 1;
            }
        }
        if (nextStart <= start) nextStart = end;
        start = nextStart;
    }

    return chunks;
}

std::vector<RankedChunk> rankChunksBm25(
    const std::vector<TextChunk>& chunks,
    std::string_view query,
    size_t topK)
{
    std::vector<RankedChunk> ranked;
    if (chunks.empty() || topK == 0) return ranked;

    const std::vector<std::string> queryTerms = tokenize(query);
    if (queryTerms.empty()) {
        const size_t count = std::min(topK, chunks.size());
        ranked.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            ranked.push_back({chunks[i].sourceIndex, 0.0, chunks[i].text});
        }
        return ranked;
    }

    std::vector<std::string> uniqueQueryTerms;
    uniqueQueryTerms.reserve(queryTerms.size());
    std::unordered_set<std::string_view> seenQ;
    for (const auto& t : queryTerms) {
        if (seenQ.insert(t).second) {
            uniqueQueryTerms.push_back(t);
        }
    }

    const size_t numDocs = chunks.size();
    std::vector<std::unordered_map<std::string, size_t>> docTermFreqs(numDocs);
    std::vector<size_t> docLengths(numDocs, 0);
    std::unordered_map<std::string, size_t> docFreq;

    size_t totalLength = 0;
    for (size_t i = 0; i < numDocs; ++i) {
        auto tokens = tokenize(chunks[i].text);
        docLengths[i] = tokens.size();
        totalLength += tokens.size();
        auto& tf = docTermFreqs[i];
        for (auto& tok : tokens) {
            if (tf[tok]++ == 0) {
                ++docFreq[tok];
            }
        }
    }

    const double avgdl = (numDocs > 0 && totalLength > 0)
        ? (static_cast<double>(totalLength) / static_cast<double>(numDocs))
        : 1.0;

    constexpr double kK1 = 1.5;
    constexpr double kB = 0.75;

    std::vector<RankedChunk> scored;
    scored.reserve(numDocs);
    for (size_t i = 0; i < numDocs; ++i) {
        double score = 0.0;
        const auto& tfMap = docTermFreqs[i];
        const double dl = static_cast<double>(docLengths[i]);
        const double norm = kK1 * (1.0 - kB + kB * (dl / avgdl));

        for (const auto& term : uniqueQueryTerms) {
            auto tfIt = tfMap.find(term);
            if (tfIt == tfMap.end()) continue;
            const double tf = static_cast<double>(tfIt->second);
            const double df = static_cast<double>(docFreq[term]);
            const double idf = std::log(((static_cast<double>(numDocs) - df + 0.5) / (df + 0.5)) + 1.0);
            score += idf * ((tf * (kK1 + 1.0)) / (tf + norm));
        }
        scored.push_back({chunks[i].sourceIndex, score, chunks[i].text});
    }

    std::stable_sort(scored.begin(), scored.end(), [](const RankedChunk& a, const RankedChunk& b) {
        return a.score > b.score;
    });

    const size_t limit = std::min(topK, scored.size());
    scored.resize(limit);
    return scored;
}

std::string formatSourcesMarkdown(const std::vector<SearchResult>& citedSources) {
    if (citedSources.empty()) return "";
    std::ostringstream out;
    out << "\n\n---\n**Sources:**\n";
    for (size_t i = 0; i < citedSources.size(); ++i) {
        const auto& s = citedSources[i];
        if (!isSafeHttpUrl(s.url)) continue;
        std::string safeTitle = sanitizeLinkText(s.title.empty() ? s.url : s.title);
        out << "- [" << (i + 1) << "] [" << safeTitle << "](" << s.url << ")";
        if (!s.source.empty()) {
            out << " · *" << s.source << "*";
        }
        out << "\n";
    }
    return out.str();
}

WebRagResult buildCitationResult(
    const std::vector<SearchResult>& allResults,
    const std::vector<RankedChunk>& rankedChunks,
    size_t maxContextChars)
{
    WebRagResult res;
    if (allResults.empty()) {
        res.error = "No web search results found.";
        return res;
    }

    std::unordered_map<size_t, size_t> sourceToCitation;
    std::ostringstream ctx;
    ctx << "You have live search results below. Use them to answer accurately and cite "
           "sources inline using bracketed numbers like [1], [2]. Do not fabricate URLs or "
           "claims not supported by the sources.\n\n[Web Search Context]\n";

    size_t usedChars = 0;
    auto appendChunk = [&](size_t srcIdx, std::string_view text) -> bool {
        if (srcIdx >= allResults.size() || text.empty()) return false;
        const auto& src = allResults[srcIdx];
        if (!isSafeHttpUrl(src.url)) return false;

        const size_t approxAdd = text.size() + src.title.size() + src.url.size() + 32;
        if (usedChars > 0 && usedChars + approxAdd > maxContextChars) {
            return false;
        }

        size_t citationNum = 0;
        auto it = sourceToCitation.find(srcIdx);
        if (it == sourceToCitation.end()) {
            res.citedSources.push_back(src);
            citationNum = res.citedSources.size();
            sourceToCitation[srcIdx] = citationNum;
        } else {
            citationNum = it->second;
        }

        ctx << "[" << citationNum << "] " << sanitizeLinkText(src.title)
            << " (" << src.url << ")\n"
            << text << "\n\n";
        usedChars += approxAdd;
        return true;
    };

    for (const auto& rc : rankedChunks) {
        if (usedChars >= maxContextChars) break;
        (void)appendChunk(rc.sourceIndex, rc.text);
    }

    if (res.citedSources.empty()) {
        for (size_t i = 0; i < allResults.size() && usedChars < maxContextChars; ++i) {
            std::string_view text = allResults[i].snippet.empty()
                ? std::string_view(allResults[i].title)
                : std::string_view(allResults[i].snippet);
            (void)appendChunk(i, text);
        }
    }

    if (res.citedSources.empty()) {
        res.error = "No usable web sources retrieved.";
        return res;
    }

    ctx << "[/Web Search Context]";
    res.ok = true;
    res.contextPrompt = ctx.str();
    res.sourcesMarkdown = formatSourcesMarkdown(res.citedSources);
    return res;
}

WebRagResult runWebSearchRag(
    std::string_view query,
    const WebSearchOptions& options,
    const std::atomic<bool>* cancelFlag)
{
    WebRagResult out;
    std::string trimmed = trimWhitespace(query);
    if (trimmed.empty()) {
        out.error = "Empty search query.";
        return out;
    }
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        out.error = "Cancelled.";
        return out;
    }

    std::vector<ProviderFetchOutcome> outcomes;

    switch (options.provider) {
        case SearchProvider::Tavily:
            outcomes.push_back(fetchTavily(trimmed, options, cancelFlag));
            break;
        case SearchProvider::Searxng:
            outcomes.push_back(fetchSearxng(trimmed, options, cancelFlag));
            break;
        case SearchProvider::DuckDuckGo:
            outcomes.push_back(fetchDuckDuckGoIa(trimmed, options, cancelFlag));
            break;
        case SearchProvider::Wikipedia:
            outcomes.push_back(fetchWikipedia(trimmed, options, cancelFlag));
            break;
        case SearchProvider::StackOverflow:
            outcomes.push_back(fetchStackOverflow(trimmed, options, cancelFlag));
            break;
        case SearchProvider::Auto: {
            const std::string tavilyKey = resolveConfigValue(options.tavilyApiKey, "TAVILY_API_KEY");
            const std::string searxngBase = resolveConfigValue(options.searxngUrl, "SEARXNG_URL");
            if (!tavilyKey.empty()) {
                auto tav = fetchTavily(trimmed, options, cancelFlag);
                if (!tav.results.empty()) {
                    outcomes.push_back(std::move(tav));
                    break;
                }
                outcomes.push_back(std::move(tav));
            }
            if (!searxngBase.empty()) {
                auto sx = fetchSearxng(trimmed, options, cancelFlag);
                if (!sx.results.empty()) {
                    outcomes.push_back(std::move(sx));
                    break;
                }
                outcomes.push_back(std::move(sx));
            }
            if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
                out.error = "Cancelled.";
                return out;
            }
            // Parallel keyless official JSON fan-out: DuckDuckGo IA + Wikipedia + Stack Overflow
            auto fDdg = std::async(std::launch::async, [&]() { return fetchDuckDuckGoIa(trimmed, options, cancelFlag); });
            auto fWiki = std::async(std::launch::async, [&]() { return fetchWikipedia(trimmed, options, cancelFlag); });
            auto fSo = std::async(std::launch::async, [&]() { return fetchStackOverflow(trimmed, options, cancelFlag); });
            outcomes.push_back(fDdg.get());
            outcomes.push_back(fWiki.get());
            outcomes.push_back(fSo.get());
            break;
        }
    }

    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        out.error = "Cancelled.";
        return out;
    }

    std::vector<SearchResult> results;
    std::vector<bool> skipPageForResult;
    std::unordered_set<std::string> seenUrls;
    std::vector<std::string> activeProviders;
    std::ostringstream errors;

    for (auto& outcome : outcomes) {
        if (outcome.results.empty()) {
            if (!outcome.error.empty()) {
                if (errors.tellp() > 0) errors << "; ";
                errors << outcome.name << ": " << outcome.error;
            }
            continue;
        }
        bool addedAny = false;
        for (auto& r : outcome.results) {
            if (seenUrls.contains(r.url)) continue;
            seenUrls.insert(r.url);
            results.push_back(std::move(r));
            skipPageForResult.push_back(outcome.skipPageFetch);
            addedAny = true;
        }
        if (addedAny) {
            activeProviders.push_back(outcome.name);
        }
    }

    if (results.empty()) {
        out.error = errors.str().empty() ? "No search results returned." : errors.str();
        return out;
    }

    std::vector<TextChunk> chunks;
    chunks.reserve(results.size() * 6);
    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i].snippet.empty()) continue;
        if (results[i].snippet.size() > options.chunkSize) {
            auto parts = chunkText(results[i].snippet, options.chunkSize, options.chunkOverlap);
            for (auto& p : parts) {
                chunks.push_back({i, std::move(p)});
            }
        } else {
            chunks.push_back({i, results[i].snippet});
        }
    }

    // Optional fast parallel page fetch only for short non-Tavily/non-SO snippets
    if (options.fetchPages && options.maxPagesToFetch > 0 &&
        !(cancelFlag && cancelFlag->load(std::memory_order_relaxed))) {
        std::vector<std::pair<size_t, std::future<std::string>>> futures;
        futures.reserve(options.maxPagesToFetch);

        for (size_t i = 0; i < results.size() && futures.size() < options.maxPagesToFetch; ++i) {
            if (skipPageForResult[i] || results[i].snippet.size() >= 180) continue;
            const std::string url = results[i].url;
            futures.emplace_back(i, std::async(std::launch::async, [url, &options, cancelFlag]() {
                return httpRequest(
                    url, nullptr,
                    options.pageConnectTimeoutMs,
                    options.pageTimeoutMs,
                    options.maxPageBytes,
                    true,
                    cancelFlag,
                    nullptr);
            }));
        }

        for (auto& [srcIdx, fut] : futures) {
            std::string pageHtml = fut.get();
            if (pageHtml.empty()) continue;
            std::string pageText = htmlToText(pageHtml);
            if (pageText.size() < 80) continue;
            auto pageChunks = chunkText(pageText, options.chunkSize, options.chunkOverlap);
            for (auto& c : pageChunks) {
                chunks.push_back({srcIdx, std::move(c)});
            }
        }
    }

    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        out.error = "Cancelled.";
        return out;
    }

    auto ranked = rankChunksBm25(chunks, trimmed, options.topK);
    out = buildCitationResult(results, ranked, options.maxContextChars);
    if (out.ok) {
        std::ostringstream prov;
        for (size_t i = 0; i < activeProviders.size(); ++i) {
            if (i > 0) prov << " + ";
            prov << activeProviders[i];
        }
        out.provider = prov.str();
    }
    return out;
}

WebRagResult runManualContextRag(
    std::string_view query,
    std::string_view pastedTextOrUrl,
    const WebSearchOptions& options,
    const std::atomic<bool>* cancelFlag)
{
    WebRagResult out;
    std::string trimmedCtx = trimWhitespace(pastedTextOrUrl);
    if (trimmedCtx.empty()) {
        out.error = "Manual context is empty.";
        return out;
    }
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        out.error = "Cancelled.";
        return out;
    }

    if (trimmedCtx.size() > options.maxPageBytes) {
        trimmedCtx.resize(options.maxPageBytes);
    }

    if (isSingleHttpUrl(trimmedCtx)) {
        std::string fetchErr;
        std::string html = httpRequest(
            trimmedCtx, nullptr,
            options.pageConnectTimeoutMs,
            options.pageTimeoutMs,
            options.maxPageBytes,
            true,
            cancelFlag,
            &fetchErr);
        if (html.empty()) {
            out.error = fetchErr.empty() ? "Failed to fetch URL." : ("URL fetch failed: " + fetchErr);
            return out;
        }
        std::string pageText = htmlToText(html);
        if (pageText.empty()) {
            out.error = "No readable text found at URL.";
            return out;
        }
        std::vector<SearchResult> sources = {{trimmedCtx, trimmedCtx, "", "Browser URL"}};
        auto pieces = chunkText(pageText, options.chunkSize, options.chunkOverlap);
        std::vector<TextChunk> chunks;
        chunks.reserve(pieces.size());
        for (auto& p : pieces) {
            chunks.push_back({0, std::move(p)});
        }
        auto ranked = rankChunksBm25(chunks, trimWhitespace(query), options.topK);
        out = buildCitationResult(sources, ranked, options.maxContextChars);
        if (out.ok) {
            out.provider = "Browser URL";
        }
        return out;
    }

    // Plain pasted search text / article snippet: chunk + BM25 rank in memory
    auto pieces = chunkText(trimmedCtx, options.chunkSize, options.chunkOverlap);
    if (pieces.empty()) {
        out.error = "No readable text in pasted context.";
        return out;
    }
    std::vector<TextChunk> chunks;
    chunks.reserve(pieces.size());
    for (auto& p : pieces) {
        chunks.push_back({0, std::move(p)});
    }
    auto ranked = rankChunksBm25(chunks, trimWhitespace(query), options.topK);

    std::ostringstream ctx;
    ctx << "Use the user-provided context below (copied from their browser) to answer "
           "accurately. Only state claims supported by this context or clearly note what "
           "is missing.\n\n[Manual Search Context]\n";
    size_t usedChars = 0;
    for (const auto& rc : ranked) {
        if (usedChars > 0 && usedChars + rc.text.size() + 2 > options.maxContextChars) break;
        ctx << rc.text << "\n\n";
        usedChars += rc.text.size() + 2;
    }
    ctx << "[/Manual Search Context]";

    out.ok = true;
    out.provider = "Pasted Context";
    out.contextPrompt = ctx.str();
    return out;
}

} // namespace ulwai::rag
