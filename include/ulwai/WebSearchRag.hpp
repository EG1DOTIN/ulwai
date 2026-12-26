/**
 * @file WebSearchRag.hpp
 * @brief Lightweight, zero-scraping Web Search RAG (libcurl + parallel JSON APIs + BM25 + citations).
 *
 * Supported official JSON search providers (configurable via options or environment variables):
 *   - Auto (`auto`): Tavily if `TAVILY_API_KEY` set -> SearXNG if `SEARXNG_URL` set ->
 *     parallel keyless fan-out across DuckDuckGo Instant Answer + Wikipedia + Stack Overflow.
 *   - DuckDuckGo Instant Answer (`duckduckgo`, env `DDG_IA_ENDPOINT`) — keyless summaries/topics.
 *   - Wikipedia MediaWiki API (`wikipedia`, env `WIKIPEDIA_API_ENDPOINT`) — keyless encyclopedia.
 *   - Stack Overflow API (`stackoverflow`, env `STACKEXCHANGE_API_ENDPOINT`) — keyless programming Q&A.
 *   - Tavily Search API (`tavily`, env `TAVILY_API_KEY`, `TAVILY_ENDPOINT`) — 1,000 free/mo, no card.
 *   - Self-hosted SearXNG (`searxng`, env `SEARXNG_URL`) — free, unlimited, no key.
 *
 * Designed for low latency and minimal memory footprint:
 *   - Runs only when explicitly toggled on (0 ms overhead when off).
 *   - Parallel queries with gzip compression, tight ms timeouts, and 256 KB per-page cap.
 *   - Chunks extracted text in memory and ranks chunks with Okapi BM25 (k1=1.5, b=0.75).
 *   - Produces a compact citation-numbered context block and markdown Sources footer.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ulwai::rag {

enum class SearchProvider {
    Auto,
    DuckDuckGo,
    Wikipedia,
    StackOverflow,
    Tavily,
    Searxng
};

[[nodiscard]] SearchProvider parseSearchProvider(std::string_view id) noexcept;
[[nodiscard]] std::string_view searchProviderToId(SearchProvider provider) noexcept;
[[nodiscard]] std::string_view searchProviderLabel(SearchProvider provider) noexcept;

struct SearchResult {
    std::string title;
    std::string url;
    std::string snippet;
    std::string source; // Optional short tag (e.g., "DuckDuckGo", "Wikipedia", "Stack Overflow")
};

struct TextChunk {
    size_t sourceIndex{0}; // 0-based index into SearchResult vector
    std::string text;
};

struct RankedChunk {
    size_t sourceIndex{0};
    double score{0.0};
    std::string text;
};

struct WebSearchOptions {
    SearchProvider provider{SearchProvider::Auto};
    size_t maxResults{5};
    size_t maxPagesToFetch{2};
    size_t topK{6};
    size_t chunkSize{500};
    size_t chunkOverlap{80};
    size_t maxContextChars{4500};
    long searchTimeoutMs{3500};
    long pageConnectTimeoutMs{1200};
    long pageTimeoutMs{2200};
    size_t maxPageBytes{256ULL * 1024ULL}; // 256 KB cap per page
    bool fetchPages{true};

    // Optional overrides (default to environment variables / built-in defaults)
    std::string tavilyApiKey;
    std::string tavilyEndpoint;
    std::string searxngUrl;
    std::string duckDuckGoEndpoint;
    std::string wikipediaEndpoint;
    std::string stackExchangeEndpoint;
};

struct WebRagResult {
    bool ok{false};
    std::string provider;         // Backend(s) that supplied results
    std::string contextPrompt;    // System prompt instruction + numbered [1]..[N] chunks
    std::string sourcesMarkdown;  // Compact markdown footer listing cited sources
    std::vector<SearchResult> citedSources;
    std::string error;            // Clear per-provider diagnostics if search failed
};

[[nodiscard]] std::string decodeHtmlEntities(std::string_view input);
[[nodiscard]] bool isSafeHttpUrl(std::string_view url) noexcept;
[[nodiscard]] bool isSingleHttpUrl(std::string_view text) noexcept;
[[nodiscard]] std::string htmlToText(std::string_view html);

[[nodiscard]] std::vector<SearchResult> parseTavilyJson(
    std::string_view jsonBody,
    size_t maxResults = 5);

[[nodiscard]] std::vector<SearchResult> parseSearxngJson(
    std::string_view jsonBody,
    size_t maxResults = 5);

[[nodiscard]] std::vector<SearchResult> parseWikipediaJson(
    std::string_view jsonBody,
    size_t maxResults = 5);

[[nodiscard]] std::vector<SearchResult> parseDuckDuckGoInstantJson(
    std::string_view jsonBody,
    size_t maxResults = 5);

[[nodiscard]] std::vector<SearchResult> parseStackExchangeJson(
    std::string_view jsonBody,
    size_t maxResults = 5);

[[nodiscard]] std::vector<std::string> chunkText(
    std::string_view text,
    size_t chunkSize = 500,
    size_t chunkOverlap = 80);

[[nodiscard]] std::vector<RankedChunk> rankChunksBm25(
    const std::vector<TextChunk>& chunks,
    std::string_view query,
    size_t topK = 6);

[[nodiscard]] WebRagResult buildCitationResult(
    const std::vector<SearchResult>& allResults,
    const std::vector<RankedChunk>& rankedChunks,
    size_t maxContextChars = 4500);

[[nodiscard]] std::string formatSourcesMarkdown(const std::vector<SearchResult>& citedSources);

[[nodiscard]] WebRagResult runWebSearchRag(
    std::string_view query,
    const WebSearchOptions& options = {},
    const std::atomic<bool>* cancelFlag = nullptr);

/**
 * @brief Runs chunking + BM25 RAG on user-supplied text or a single http(s):// URL
 *        (copied from the user's system browser). 0 extra background processes or RAM.
 */
[[nodiscard]] WebRagResult runManualContextRag(
    std::string_view query,
    std::string_view pastedTextOrUrl,
    const WebSearchOptions& options = {},
    const std::atomic<bool>* cancelFlag = nullptr);

} // namespace ulwai::rag
