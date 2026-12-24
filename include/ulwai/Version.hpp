/**
 * @file Version.hpp
 * @brief Centralized Application Version Information for ULWAI.
 *
 * PURPOSE & USAGE:
 *   Exposes the centralized version constants defined by the single source of truth (`VERSION`).
 *   Can be included anywhere in the codebase to obtain the semantic version string,
 *   major, minor, and patch integer components at compile-time or runtime.
 */

#pragma once

#include <string_view>

namespace ulwai {

#ifndef ULWAI_VERSION_STRING
#error "ULWAI_VERSION_STRING must be defined by CMake from the root VERSION file"
#endif

#if !defined(ULWAI_VERSION_MAJOR) || !defined(ULWAI_VERSION_MINOR) || !defined(ULWAI_VERSION_PATCH)
#error "ULWAI_VERSION_MAJOR/MINOR/PATCH must be defined by CMake from the root VERSION file"
#endif

inline constexpr std::string_view kVersion = ULWAI_VERSION_STRING;
inline constexpr int kVersionMajor = ULWAI_VERSION_MAJOR;
inline constexpr int kVersionMinor = ULWAI_VERSION_MINOR;
inline constexpr int kVersionPatch = ULWAI_VERSION_PATCH;

[[nodiscard]] inline constexpr std::string_view getVersion() noexcept {
    return kVersion;
}

} // namespace ulwai
