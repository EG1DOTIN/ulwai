/**
 * @file CurlRaii.hpp
 * @brief Zero-overhead RAII smart pointer wrappers for libcurl easy handles and header lists.
 *
 * Guarantees exception-safe and early-return cleanup of CURL* (`curl_easy_cleanup`)
 * and curl_slist* (`curl_slist_free_all`) without resource leakage.
 */

#pragma once

#include <curl/curl.h>
#include <atomic>
#include <memory>

namespace ulwai::net {

/**
 * @brief Process-wide RAII guard ensuring curl_global_init() runs once on the main thread
 *        before any worker threads invoke curl_easy_init().
 */
class CurlGlobalGuard {
public:
    CurlGlobalGuard() noexcept {
        curl_global_init(CURL_GLOBAL_DEFAULT);
    }
    ~CurlGlobalGuard() {
        curl_global_cleanup();
    }
    CurlGlobalGuard(const CurlGlobalGuard&) = delete;
    CurlGlobalGuard& operator=(const CurlGlobalGuard&) = delete;
};

/**
 * @brief libcurl progress callback that aborts an in-flight transfer when *flag is true.
 */
inline int curlCancelProgressCallback(void* clientp,
                                      curl_off_t /*dltotal*/,
                                      curl_off_t /*dlnow*/,
                                      curl_off_t /*ultotal*/,
                                      curl_off_t /*ulnow*/) noexcept {
    if (clientp) {
        const auto* cancelled = static_cast<const std::atomic<bool>*>(clientp);
        if (cancelled->load(std::memory_order_relaxed)) {
            return 1; // Non-zero aborts curl_easy_perform with CURLE_ABORTED_BY_CALLBACK
        }
    }
    return 0;
}

/**
 * @brief Configures thread-safe options (CURLOPT_NOSIGNAL and optional abort callback).
 */
inline void configureCurlCancellation(CURL* curl, const std::atomic<bool>* cancelFlag) noexcept {
    if (!curl) return;
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (cancelFlag) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlCancelProgressCallback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(cancelFlag));
    }
}

/**
 * @brief Custom deleter functor for CURL easy handles.
 */
struct CurlDeleter {
    void operator()(CURL* curl) const noexcept {
        if (curl) curl_easy_cleanup(curl);
    }
};

/**
 * @brief Custom deleter functor for curl_slist linked lists.
 */
struct CurlSlistDeleter {
    void operator()(curl_slist* list) const noexcept {
        if (list) curl_slist_free_all(list);
    }
};

/**
 * @brief RAII unique ownership wrapper for CURL easy handle.
 */
using UniqueCurl = std::unique_ptr<CURL, CurlDeleter>;

/**
 * @brief RAII unique ownership wrapper for curl_slist header list.
 */
using UniqueCurlSlist = std::unique_ptr<curl_slist, CurlSlistDeleter>;

/**
 * @brief Safely append an HTTP header to a UniqueCurlSlist without leaking memory on realloc.
 * @param list Reference to the unique pointer holding the list.
 * @param str Null-terminated header string (e.g., "Content-Type: application/json").
 */
inline void appendHeader(UniqueCurlSlist& list, const char* str) {
    curl_slist* raw = list.release();
    raw = curl_slist_append(raw, str);
    list.reset(raw);
}

} // namespace ulwai::net
