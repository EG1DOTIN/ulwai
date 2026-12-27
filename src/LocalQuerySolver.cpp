/**
 * @file LocalQuerySolver.cpp
 * @brief Cross-platform offline read-only local query solver, consent catalog, AI Shell tasks,
 *        stdlib-only Python quick prompts, and ready-made AI prompt library.
 */

#include "ulwai/LocalQuerySolver.hpp"
#include "ulwai/Platform.hpp"
#include "ulwai/Utils.hpp"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <random>
#include <sstream>
#include <string>

namespace ulwai::local {

namespace {

using json = nlohmann::json;

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string trim(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

bool containsWord(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || needle.size() > haystack.size()) return false;
    size_t pos = 0;
    auto isWordChar = [](char ch) noexcept {
        const unsigned char uc = static_cast<unsigned char>(ch);
        return std::isalnum(uc) != 0 || uc == '_';
    };
    while ((pos = haystack.find(needle, pos)) != std::string_view::npos) {
        const bool leftOk = (pos == 0) || !isWordChar(haystack[pos - 1]);
        const size_t rightIdx = pos + needle.size();
        const bool rightOk = (rightIdx >= haystack.size()) || !isWordChar(haystack[rightIdx]);
        if (leftOk && rightOk) return true;
        pos += 1;
    }
    return false;
}

bool hasCodeOrExplainIntent(std::string_view lower) noexcept {
    static constexpr std::string_view kSuppress[] = {
        "write", "script", "code", "implement", "function", "program", "class",
        "explain", "how to", "tutorial", "difference between", "example of",
        "time complexity", "space complexity", "algorithm", "regex"
    };
    for (std::string_view kw : kSuppress) {
        if (containsWord(lower, kw)) return true;
    }
    return false;
}

bool hasMixedQuestionTail(std::string_view lower) noexcept {
    static constexpr std::string_view kMixed[] = {
        "suggest", "recommend", "plan", "write an email", "draft", "recipe",
        "why is", "why am", "why", "should i", "tell me a", "and also", "and tell me",
        "and help", "and suggest"
    };
    for (std::string_view kw : kMixed) {
        if (containsWord(lower, kw)) return true;
    }
    return false;
}

bool safeLocalTime(std::time_t t, std::tm& out) noexcept {
#if defined(_WIN32)
    return localtime_s(&out, &t) == 0;
#else
    return localtime_r(&t, &out) != nullptr;
#endif
}

bool safeGmTime(std::time_t t, std::tm& out) noexcept {
#if defined(_WIN32)
    return gmtime_s(&out, &t) == 0;
#else
    return gmtime_r(&t, &out) != nullptr;
#endif
}

std::string formatIso(const std::tm& tmBuf) {
    std::ostringstream ss;
    ss << std::put_time(&tmBuf, "%Y-%m-%d %H:%M:%S");
    return ss.str();
}

std::string formatNumberClean(double v) {
    if (!std::isfinite(v)) return "NaN";
    if (std::fabs(v - std::round(v)) < 1e-12 && std::fabs(v) < 1e15) {
        return std::to_string(static_cast<long long>(std::llround(v)));
    }
    std::ostringstream ss;
    ss << std::setprecision(12) << v;
    return ss.str();
}

std::string extractAfterPrefix(std::string_view orig, std::string_view lower, std::string_view prefix) {
    size_t pos = lower.find(prefix);
    if (pos == std::string_view::npos) return "";
    return trim(orig.substr(pos + prefix.size()));
}

// ─── Safe Recursive-Descent Arithmetic Parser ─────────────────────────────────
class ExprParser {
public:
    explicit ExprParser(std::string_view src) : src_(src) {}

    bool parse(double& out, std::string& err) {
        skipWs();
        if (pos_ >= src_.size()) {
            err = "Empty expression";
            return false;
        }
        if (!parseAddSub(out, err)) return false;
        skipWs();
        if (pos_ != src_.size()) {
            err = "Unexpected character near '" + std::string(src_.substr(pos_, 12)) + "'";
            return false;
        }
        if (!std::isfinite(out)) {
            err = "Result is not finite (overflow or invalid operation)";
            return false;
        }
        return true;
    }

private:
    std::string_view src_;
    size_t pos_{0};
    int depth_{0};
    static constexpr int kMaxDepth = 64;

    void skipWs() noexcept {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
    }

    bool parseAddSub(double& val, std::string& err) {
        if (!parseMulDiv(val, err)) return false;
        while (true) {
            skipWs();
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) {
                char op = src_[pos_++];
                double rhs = 0.0;
                if (!parseMulDiv(rhs, err)) return false;
                val = (op == '+') ? (val + rhs) : (val - rhs);
            } else {
                break;
            }
        }
        return true;
    }

    bool parseMulDiv(double& val, std::string& err) {
        if (!parsePower(val, err)) return false;
        while (true) {
            skipWs();
            if (pos_ < src_.size() && (src_[pos_] == '*' || src_[pos_] == '/' || src_[pos_] == '%')) {
                char op = src_[pos_++];
                double rhs = 0.0;
                if (!parsePower(rhs, err)) return false;
                if (op == '*') {
                    val *= rhs;
                } else if (op == '/') {
                    if (std::fabs(rhs) < 1e-18) {
                        err = "Division by zero";
                        return false;
                    }
                    val /= rhs;
                } else {
                    if (std::fabs(rhs) < 1e-18) {
                        err = "Modulo by zero";
                        return false;
                    }
                    val = std::fmod(val, rhs);
                }
            } else {
                break;
            }
        }
        return true;
    }

    bool parsePower(double& val, std::string& err) {
        if (!parseUnary(val, err)) return false;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '^') {
            ++pos_;
            double exp = 0.0;
            if (!parsePower(exp, err)) return false; // right-associative
            val = std::pow(val, exp);
        }
        return true;
    }

    bool parseUnary(double& val, std::string& err) {
        if (++depth_ > kMaxDepth) {
            err = "Expression nesting too deep";
            return false;
        }
        skipWs();
        bool ok = false;
        if (pos_ < src_.size() && src_[pos_] == '+') {
            ++pos_;
            ok = parseUnary(val, err);
        } else if (pos_ < src_.size() && src_[pos_] == '-') {
            ++pos_;
            if (parseUnary(val, err)) {
                val = -val;
                ok = true;
            }
        } else {
            ok = parsePrimary(val, err);
        }
        --depth_;
        return ok;
    }

    bool parsePrimary(double& val, std::string& err) {
        skipWs();
        if (pos_ >= src_.size()) {
            err = "Unexpected end of expression";
            return false;
        }
        if (src_[pos_] == '(') {
            ++pos_;
            if (!parseAddSub(val, err)) return false;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ')') {
                err = "Missing closing parenthesis ')'";
                return false;
            }
            ++pos_;
            return true;
        }
        size_t start = pos_;
        bool hasDigit = false;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            hasDigit = true;
            ++pos_;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                hasDigit = true;
                ++pos_;
            }
        }
        if (!hasDigit) {
            err = "Expected number near '" + std::string(src_.substr(start, 10)) + "'";
            return false;
        }
        std::string numStr(src_.substr(start, pos_ - start));
        try {
            val = std::stod(numStr);
        } catch (...) {
            err = "Invalid number: " + numStr;
            return false;
        }
        return true;
    }
};

// ─── Pure C++ FIPS 180-4 SHA-256 ──────────────────────────────────────────────
inline uint32_t rotr(uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32 - n));
}

// ─── Phase 1 Handlers ─────────────────────────────────────────────────────────
LocalQueryResult handleCurrentTimeDate() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm localTm{};
    std::tm utcTm{};
    if (!safeLocalTime(t, localTm) || !safeGmTime(t, utcTm)) {
        return {false, "Failed to read system clock.", "", ""};
    }

    std::ostringstream out;
    out << "**Current Local Time:** " << std::put_time(&localTm, "%A, %Y-%m-%d %H:%M:%S") << "\n"
        << "**UTC Time:** " << std::put_time(&utcTm, "%Y-%m-%d %H:%M:%S UTC") << "\n"
        << "**ISO Week:** " << std::put_time(&localTm, "%V") << "\n"
        << "**Unix Timestamp:** `" << static_cast<long long>(t) << "`";

    std::ostringstream ctx;
    ctx << "Local time: " << formatIso(localTm) << " | UTC: " << formatIso(utcTm)
        << " | Epoch: " << static_cast<long long>(t);

    return {true, out.str(), "Native C++: <chrono> system_clock + localtime/gmtime", ctx.str()};
}

LocalQueryResult handleWorldClock() {
    struct ZoneInfo { const char* label; int offsetMinutes; };
    static constexpr ZoneInfo kZones[] = {
        {"UTC / GMT",             0},
        {"London (GMT, base)",    0},
        {"Berlin / Paris (CET)",  60},
        {"India (IST)",           330},
        {"Singapore (SGT)",       480},
        {"Tokyo (JST)",           540},
        {"Sydney (AEST)",         600},
        {"New York (EST, base)", -300},
        {"Los Angeles (PST, base)", -480},
    };
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::ostringstream out;
    out << "**World Clock** *(fixed standard UTC offsets — DST not applied)*:\n\n";
    out << "| Zone | Date & Time | Offset |\n| :--- | :--- | :---: |\n";
    for (const auto& z : kZones) {
        std::time_t shifted = now + static_cast<std::time_t>(z.offsetMinutes * 60);
        std::tm tmBuf{};
        if (!safeGmTime(shifted, tmBuf)) continue;
        const int sign = z.offsetMinutes >= 0 ? 1 : -1;
        const int absM = std::abs(z.offsetMinutes);
        std::ostringstream off;
        off << "UTC" << (sign >= 0 ? "+" : "-")
            << std::setw(2) << std::setfill('0') << (absM / 60) << ":"
            << std::setw(2) << std::setfill('0') << (absM % 60);
        out << "| " << z.label << " | " << formatIso(tmBuf) << " | `" << off.str() << "` |\n";
    }
    return {true, out.str(), "Native C++: <chrono> UTC offset math (no shell)", out.str()};
}

LocalQueryResult handleUnixTimestamp(const std::string& arg) {
    const std::string trimmed = trim(arg);
    if (trimmed.empty()) {
        const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm utcTm{};
        (void)safeGmTime(now, utcTm);
        std::ostringstream out;
        out << "**Current Unix Timestamp:** `" << static_cast<long long>(now) << "`\n"
            << "**UTC:** " << formatIso(utcTm) << " UTC";
        return {true, out.str(), "Native C++: <chrono> system_clock epoch", out.str()};
    }
    // Check if numeric epoch
    bool isDigits = true;
    for (size_t i = 0; i < trimmed.size(); ++i) {
        if (i == 0 && trimmed[i] == '-') continue;
        if (!std::isdigit(static_cast<unsigned char>(trimmed[i]))) {
            isDigits = false;
            break;
        }
    }
    if (isDigits) {
        try {
            long long val = std::stoll(trimmed);
            // Auto-detect milliseconds
            bool isMs = (std::llabs(val) > 100000000000LL);
            std::time_t secs = static_cast<std::time_t>(isMs ? val / 1000LL : val);
            std::tm utcTm{};
            std::tm locTm{};
            if (!safeGmTime(secs, utcTm) || !safeLocalTime(secs, locTm)) {
                return {false, "Timestamp out of supported range.", "", ""};
            }
            std::ostringstream out;
            out << "**Epoch:** `" << val << "`" << (isMs ? " *(ms)*" : " *(seconds)*") << "\n"
                << "**UTC:** " << formatIso(utcTm) << " UTC\n"
                << "**Local:** " << formatIso(locTm);
            return {true, out.str(), "Native C++: gmtime/localtime conversion", out.str()};
        } catch (...) {
            return {false, "Invalid epoch timestamp.", "", ""};
        }
    }
    return {false, "Pass a Unix timestamp integer (seconds or ms), or leave empty for current epoch.", "", ""};
}

int parseMonthName(std::string_view m) noexcept {
    std::string l = toLowerAscii(m);
    static constexpr const char* kShort[] = {
        "jan", "feb", "mar", "apr", "may", "jun",
        "jul", "aug", "sep", "oct", "nov", "dec"
    };
    for (int i = 0; i < 12; ++i) {
        if (l.starts_with(kShort[i])) return i + 1;
    }
    return 0;
}

LocalQueryResult handleDaysUntil(const std::string& arg) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tNow = std::chrono::system_clock::to_time_t(now);
    std::tm curTm{};
    if (!safeLocalTime(tNow, curTm)) {
        return {false, "Failed to read local date.", "", ""};
    }
    curTm.tm_hour = 0; curTm.tm_min = 0; curTm.tm_sec = 0; curTm.tm_isdst = -1;
    const std::time_t todayStart = std::mktime(&curTm);

    std::tm targetTm{};
    targetTm.tm_hour = 0; targetTm.tm_min = 0; targetTm.tm_sec = 0; targetTm.tm_isdst = -1;

    std::string lower = toLowerAscii(trim(arg));
    bool parsed = false;

    if (lower.empty() || lower.find("new year") != std::string::npos) {
        targetTm.tm_year = curTm.tm_year + 1;
        targetTm.tm_mon = 0;
        targetTm.tm_mday = 1;
        parsed = true;
    } else if (lower.size() >= 10 && lower[4] == '-' && lower[7] == '-') {
        try {
            int y = std::stoi(lower.substr(0, 4));
            int m = std::stoi(lower.substr(5, 2));
            int d = std::stoi(lower.substr(8, 2));
            if (m >= 1 && m <= 12 && d >= 1 && d <= 31) {
                targetTm.tm_year = y - 1900;
                targetTm.tm_mon = m - 1;
                targetTm.tm_mday = d;
                parsed = true;
            }
        } catch (...) {}
    } else {
        std::istringstream iss(lower);
        std::string tok1, tok2, tok3;
        if (iss >> tok1 >> tok2) {
            int m = parseMonthName(tok1);
            int d = 0;
            try { d = std::stoi(tok2); } catch (...) {}
            if (m >= 1 && d >= 1 && d <= 31) {
                targetTm.tm_mon = m - 1;
                targetTm.tm_mday = d;
                if (iss >> tok3) {
                    try { targetTm.tm_year = std::stoi(tok3) - 1900; } catch (...) { targetTm.tm_year = curTm.tm_year; }
                } else {
                    targetTm.tm_year = curTm.tm_year;
                    std::time_t cand = std::mktime(&targetTm);
                    if (cand < todayStart) targetTm.tm_year += 1;
                }
                parsed = true;
            }
        }
    }

    if (!parsed) {
        return {false, "Use format `YYYY-MM-DD`, `Dec 31`, or `new year`.", "", ""};
    }

    const std::time_t targetTime = std::mktime(&targetTm);
    const long long diffDays = std::llround(std::difftime(targetTime, todayStart) / 86400.0);
    std::ostringstream targetStr;
    targetStr << std::put_time(&targetTm, "%Y-%m-%d (%A)");

    std::ostringstream out;
    if (diffDays > 0) {
        out << "**" << diffDays << " day" << (diffDays == 1 ? "" : "s") << "** until **" << targetStr.str() << "**.";
    } else if (diffDays == 0) {
        out << "**" << targetStr.str() << "** is **today**!";
    } else {
        out << "**" << targetStr.str() << "** was **" << (-diffDays) << " day" << ((-diffDays) == 1 ? "" : "s") << " ago**.";
    }
    return {true, out.str(), "Native C++: <chrono>/<ctime> calendar diff", out.str()};
}

LocalQueryResult handleCalculate(const std::string& arg) {
    double val = 0.0;
    std::string err;
    if (!evaluateArithmetic(arg, val, err)) {
        return {false, "Calculation error: " + err, "Native C++: recursive-descent math parser", ""};
    }
    std::ostringstream out;
    out << "`" << trim(arg) << "` = **`" << formatNumberClean(val) << "`**";
    return {true, out.str(), "Native C++: safe recursive-descent parser (no eval/shell)", out.str()};
}

LocalQueryResult handleConvertBase(const std::string& arg) {
    std::string lower = toLowerAscii(trim(arg));
    // Extract value token and target base
    std::istringstream iss(lower);
    std::string numTok, prep, targetTok;
    if (!(iss >> numTok)) {
        return {false, "Example: `0xff to dec`, `255 to hex`, `255 to bin`, `0b1010 to dec`.", "", ""};
    }
    iss >> prep;
    if (!(iss >> targetTok)) {
        targetTok = prep;
    }

    int srcBase = 10;
    std::string digits = numTok;
    if (digits.starts_with("0x")) { srcBase = 16; digits = digits.substr(2); }
    else if (digits.starts_with("0b")) { srcBase = 2; digits = digits.substr(2); }
    else if (digits.starts_with("0o")) { srcBase = 8; digits = digits.substr(2); }

    unsigned long long value = 0;
    try {
        size_t consumed = 0;
        value = std::stoull(digits, &consumed, srcBase);
        if (consumed != digits.size()) {
            return {false, "Invalid digits for detected base in `" + numTok + "`.", "", ""};
        }
    } catch (...) {
        return {false, "Could not parse integer `" + numTok + "`.", "", ""};
    }

    std::string binStr;
    if (value == 0) {
        binStr = "0";
    } else {
        unsigned long long tmp = value;
        while (tmp > 0) {
            binStr.push_back((tmp & 1ULL) ? '1' : '0');
            tmp >>= 1ULL;
        }
        std::reverse(binStr.begin(), binStr.end());
    }

    std::ostringstream hexSs, octSs;
    hexSs << "0x" << std::uppercase << std::hex << value;
    octSs << "0o" << std::oct << value;

    std::ostringstream out;
    out << "**Base Conversion** for `" << numTok << "`:\n"
        << "- **Decimal:** `" << value << "`\n"
        << "- **Hex:** `" << hexSs.str() << "`\n"
        << "- **Binary:** `0b" << binStr << "`\n"
        << "- **Octal:** `" << octSs.str() << "`";
    return {true, out.str(), "Native C++: integer base conversion", out.str()};
}

LocalQueryResult handleConvertUnits(const std::string& arg) {
    std::string lower = toLowerAscii(trim(arg));
    std::istringstream iss(lower);
    double val = 0.0;
    std::string fromUnit, sep, toUnit;
    if (!(iss >> val >> fromUnit)) {
        return {false, "Example: `10 gb to mb`, `500 mb to gib`, `100 km to mi`, `37 c to f`.", "", ""};
    }
    if (iss >> sep) {
        if (!(iss >> toUnit)) toUnit = sep;
    }

    auto byteScale = [](std::string_view u) -> double {
        if (u == "b" || u == "byte" || u == "bytes") return 1.0;
        if (u == "kb") return 1e3;
        if (u == "mb") return 1e6;
        if (u == "gb") return 1e9;
        if (u == "tb") return 1e12;
        if (u == "kib") return 1024.0;
        if (u == "mib") return 1024.0 * 1024.0;
        if (u == "gib") return 1024.0 * 1024.0 * 1024.0;
        if (u == "tib") return 1024.0 * 1024.0 * 1024.0 * 1024.0;
        return 0.0;
    };

    double fromB = byteScale(fromUnit);
    double toB = byteScale(toUnit);
    if (fromB > 0.0 && toB > 0.0) {
        double res = (val * fromB) / toB;
        std::ostringstream out;
        out << "`" << formatNumberClean(val) << " " << fromUnit << "` = **`"
            << formatNumberClean(res) << " " << toUnit << "`**";
        return {true, out.str(), "Native C++: unit conversion", out.str()};
    }

    double res = 0.0;
    bool ok = true;
    if ((fromUnit == "km" || fromUnit == "kilometers") && (toUnit == "mi" || toUnit == "miles")) res = val * 0.621371;
    else if ((fromUnit == "mi" || fromUnit == "miles") && (toUnit == "km" || toUnit == "kilometers")) res = val * 1.60934;
    else if ((fromUnit == "kg") && (toUnit == "lb" || toUnit == "lbs")) res = val * 2.20462;
    else if ((fromUnit == "lb" || fromUnit == "lbs") && (toUnit == "kg")) res = val / 2.20462;
    else if ((fromUnit == "c" || fromUnit == "celsius") && (toUnit == "f" || toUnit == "fahrenheit")) res = val * 9.0 / 5.0 + 32.0;
    else if ((fromUnit == "f" || fromUnit == "fahrenheit") && (toUnit == "c" || toUnit == "celsius")) res = (val - 32.0) * 5.0 / 9.0;
    else ok = false;

    if (!ok) {
        return {false, "Supported units: bytes (`b/kb/mb/gb/tb/kib/mib/gib/tib`), `km`↔`mi`, `kg`↔`lb`, `c`↔`f`.", "", ""};
    }
    std::ostringstream out;
    out << "`" << formatNumberClean(val) << " " << fromUnit << "` = **`"
        << formatNumberClean(res) << " " << toUnit << "`**";
    return {true, out.str(), "Native C++: unit conversion", out.str()};
}

LocalQueryResult handleTextStats(const std::string& arg) {
    size_t chars = arg.size();
    size_t lines = arg.empty() ? 0 : 1;
    size_t words = 0;
    bool inWord = false;
    for (unsigned char c : arg) {
        if (c == '\n') ++lines;
        if (std::isspace(c)) {
            inWord = false;
        } else if (!inWord) {
            inWord = true;
            ++words;
        }
    }
    std::ostringstream out;
    out << "**Text Statistics:**\n"
        << "- **Characters:** `" << chars << "`\n"
        << "- **Words:** `" << words << "`\n"
        << "- **Lines:** `" << lines << "`";
    return {true, out.str(), "Native C++: linear text scan", out.str()};
}

LocalQueryResult handleFormatJson(const std::string& arg) {
    auto j = json::parse(arg, nullptr, false);
    if (j.is_discarded()) {
        return {false, "**Invalid JSON:** failed to parse input.", "Native C++: nlohmann/json parser", ""};
    }
    std::ostringstream out;
    out << "**Valid JSON:**\n```json\n" << j.dump(2) << "\n```";
    return {true, out.str(), "Native C++: nlohmann/json validate & pretty-print", ""};
}

std::string formatBytesHuman(uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double val = static_cast<double>(bytes);
    size_t idx = 0;
    while (val >= 1024.0 && idx < 4) {
        val /= 1024.0;
        ++idx;
    }
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(idx >= 2 ? 2 : 0) << val << " " << kUnits[idx];
    return ss.str();
}

std::string formatDurationHuman(uint64_t totalSeconds) {
    const uint64_t days = totalSeconds / 86400ULL;
    const uint64_t hours = (totalSeconds % 86400ULL) / 3600ULL;
    const uint64_t mins = (totalSeconds % 3600ULL) / 60ULL;
    const uint64_t secs = totalSeconds % 60ULL;
    std::ostringstream ss;
    if (days > 0) ss << days << "d ";
    if (days > 0 || hours > 0) ss << hours << "h ";
    if (days > 0 || hours > 0 || mins > 0) ss << mins << "m ";
    ss << secs << "s";
    return ss.str();
}

LocalQueryResult handleRamUsage() {
    auto snap = platform::getMemorySnapshot();
    const std::string cmd = "Native OS API: /proc/meminfo | sysctl+vm_stat | GlobalMemoryStatusEx";
    if (!snap.ok) {
        return {false, "Unable to read memory usage on this platform.", cmd, ""};
    }
    const double pct = snap.totalBytes > 0
        ? (static_cast<double>(snap.usedBytes) * 100.0 / static_cast<double>(snap.totalBytes))
        : 0.0;
    std::ostringstream out;
    out << std::fixed << std::setprecision(1)
        << "**RAM & Swap Usage:**\n"
        << "- **Used:** `" << formatBytesHuman(snap.usedBytes) << "` / `" << formatBytesHuman(snap.totalBytes)
        << "` (" << pct << "%)\n"
        << "- **Available:** `" << formatBytesHuman(snap.availableBytes) << "`";
    if (snap.swapTotalBytes > 0) {
        out << "\n- **Swap:** `" << formatBytesHuman(snap.swapUsedBytes) << "` / `"
            << formatBytesHuman(snap.swapTotalBytes) << "`";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleCpuInfo() {
    auto snap = platform::getCpuSnapshot();
    const std::string cmd = "Native OS API: /proc/cpuinfo+/proc/loadavg | sysctl | Registry+GetSystemInfo";
    if (!snap.ok) {
        return {false, "Unable to read CPU information on this platform.", cmd, ""};
    }
    std::ostringstream out;
    out << "**CPU Information:**\n"
        << "- **Model:** `" << snap.model << "`\n"
        << "- **Logical Cores:** `" << snap.logicalCores << "`";
    if (snap.hasLoadAvg) {
        out << std::fixed << std::setprecision(2)
            << "\n- **Load Average (1m / 5m / 15m):** `"
            << snap.load1 << "` / `" << snap.load5 << "` / `" << snap.load15 << "`";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleDiskSpace(const std::string& arg) {
    const std::filesystem::path target = normalizeUserPath(arg);
    auto snap = platform::getDiskSnapshot(target);
    const std::string cmd = "Native C++: std::filesystem::space(\"" + target.string() + "\")";
    if (!snap.ok) {
        return {false, "Unable to read disk space for `" + target.string() + "`.", cmd, ""};
    }
    const double pct = snap.totalBytes > 0
        ? (static_cast<double>(snap.usedBytes) * 100.0 / static_cast<double>(snap.totalBytes))
        : 0.0;
    std::ostringstream out;
    out << std::fixed << std::setprecision(1)
        << "**Disk Space (`" << snap.path << "`):**\n"
        << "- **Used:** `" << formatBytesHuman(snap.usedBytes) << "` / `" << formatBytesHuman(snap.totalBytes)
        << "` (" << pct << "%)\n"
        << "- **Available:** `" << formatBytesHuman(snap.availableBytes) << "`";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleOsUptime() {
    auto snap = platform::getOsUptimeSnapshot();
    const std::string cmd = "Native OS API: /etc/os-release+uname+/proc/uptime | sysctl | GetTickCount64";
    if (!snap.ok) {
        return {false, "Unable to read OS/uptime info on this platform.", cmd, ""};
    }
    std::ostringstream out;
    out << "**OS & Uptime:**\n"
        << "- **OS:** `" << snap.osName << "`";
    if (!snap.kernel.empty()) out << "\n- **Kernel:** `" << snap.kernel << "`";
    out << "\n- **Architecture:** `" << snap.architecture << "`";
    if (snap.hasUptime) {
        out << "\n- **Uptime:** `" << formatDurationHuman(snap.uptimeSeconds) << "`";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleBatteryStatus() {
    auto snap = platform::getBatterySnapshot();
    const std::string cmd = "Native OS API: /sys/class/power_supply | pmset -g batt | GetSystemPowerStatus";
    std::ostringstream out;
    if (!snap.supported) {
        out << "**Battery Status:** " << (snap.statusText.empty() ? "No battery detected." : snap.statusText);
        return {true, out.str(), cmd, out.str()};
    }
    out << "**Battery Status:**\n"
        << "- **Charge:** `" << snap.percent << "%`\n"
        << "- **State:** `" << snap.statusText << "`";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleTemperatures() {
    auto snap = platform::getTemperatureSnapshot();
    const std::string cmd = "Native OS API: /sys/class/thermal/thermal_zone*/temp";
    std::ostringstream out;
    if (!snap.supported) {
        out << "**System Temperatures:** " << (snap.note.empty() ? "Not supported on this platform." : snap.note);
        return {true, out.str(), cmd, out.str()};
    }
    out << std::fixed << std::setprecision(1) << "**System Temperatures:**\n";
    for (const auto& r : snap.readings) {
        out << "- **" << r.label << ":** `" << r.celsius << " °C`\n";
    }
    return {true, out.str(), cmd, out.str()};
}

constexpr size_t kMaxFsEntriesScan = 5000;

std::filesystem::path resolveTargetDirectory(const std::string& arg) {
    return normalizeUserPath(arg);
}

std::string formatFileTime(std::filesystem::file_time_type ft) {
    const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    const std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
    std::tm tmBuf{};
    if (!safeLocalTime(tt, tmBuf)) return "unknown";
    std::ostringstream ss;
    ss << std::put_time(&tmBuf, "%Y-%m-%d %H:%M:%S");
    return ss.str();
}

std::string formatPermissions(std::filesystem::perms p) {
    using P = std::filesystem::perms;
    std::string s(9, '-');
    if ((p & P::owner_read) != P::none) s[0] = 'r';
    if ((p & P::owner_write) != P::none) s[1] = 'w';
    if ((p & P::owner_exec) != P::none) s[2] = 'x';
    if ((p & P::group_read) != P::none) s[3] = 'r';
    if ((p & P::group_write) != P::none) s[4] = 'w';
    if ((p & P::group_exec) != P::none) s[5] = 'x';
    if ((p & P::others_read) != P::none) s[6] = 'r';
    if ((p & P::others_write) != P::none) s[7] = 'w';
    if ((p & P::others_exec) != P::none) s[8] = 'x';
    return s;
}

LocalQueryResult handleFileInfo(const std::string& arg) {
    const std::filesystem::path target = normalizeUserPath(arg);
    const std::string cmd = "Native C++: std::filesystem::status / file_size / last_write_time";
    std::error_code ec;
    if (trim(arg).empty()) {
        return {false, "Please provide a file or folder path (e.g. `file info CMakeLists.txt`).", cmd, ""};
    }
    const auto st = std::filesystem::symlink_status(target, ec);
    if (ec || !std::filesystem::exists(st)) {
        return {false, "Path not found: `" + target.string() + "`", cmd, ""};
    }
    std::string kind = "other";
    if (std::filesystem::is_regular_file(st)) kind = "regular file";
    else if (std::filesystem::is_directory(st)) kind = "directory";
    else if (std::filesystem::is_symlink(st)) kind = "symlink";

    std::ostringstream out;
    out << "**File Info (`" << target.string() << "`):**\n"
        << "- **Type:** `" << kind << "`\n"
        << "- **Permissions:** `" << formatPermissions(st.permissions()) << "`";
    if (std::filesystem::is_regular_file(st)) {
        std::error_code szEc;
        const auto sz = std::filesystem::file_size(target, szEc);
        if (!szEc) {
            out << "\n- **Size:** `" << formatBytesHuman(static_cast<uint64_t>(sz))
                << "` (" << static_cast<uint64_t>(sz) << " bytes)";
        }
    }
    std::error_code tmEc;
    const auto mtime = std::filesystem::last_write_time(target, tmEc);
    if (!tmEc) {
        out << "\n- **Modified:** `" << formatFileTime(mtime) << "`";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleFileSha256(const std::string& arg) {
    const std::filesystem::path target = normalizeUserPath(arg);
    const std::string cmd = "Native C++: streaming FIPS 180-4 SHA-256 (64 KB buffer, max 256 MB)";
    if (trim(arg).empty()) {
        return {false, "Please provide a file path (e.g. `file sha256 README.md`).", cmd, ""};
    }
    std::string hex;
    std::string err;
    if (!computeFileSha256Hex(target, hex, err)) {
        return {false, "**File SHA-256 failed:** " + err, cmd, ""};
    }
    std::ostringstream out;
    out << "**File SHA-256 (`" << target.string() << "`):**\n`" << hex << "`";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleRecentFiles(const std::string& arg) {
    const std::filesystem::path dir = normalizeUserPath(arg);
    const std::string cmd = "Native C++: std::filesystem scan for top 10 recent files (max 5,000 entries)";
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return {false, "Directory not found: `" + dir.string() + "`", cmd, ""};
    }

    struct RecentEntry {
        std::filesystem::file_time_type mtime;
        uint64_t size{0};
        std::string relPath;
    };
    std::vector<RecentEntry> entriesList;
    size_t scanned = 0;
    bool capped = false;

    std::filesystem::recursive_directory_iterator it(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code stEc;
        const std::string fname = it->path().filename().string();
        if (it->is_directory(stEc) && !stEc && (fname == ".git" || fname == "node_modules")) {
            it.disable_recursion_pending();
            continue;
        }
        if (++scanned > kMaxFsEntriesScan) {
            capped = true;
            break;
        }
        if (it->is_symlink(stEc) || !it->is_regular_file(stEc) || stEc) continue;
        std::error_code tmEc, szEc, relEc;
        const auto mtime = it->last_write_time(tmEc);
        if (tmEc) continue;
        const auto sz = it->file_size(szEc);
        const auto rel = std::filesystem::relative(it->path(), dir, relEc);
        entriesList.push_back({mtime, szEc ? 0ULL : static_cast<uint64_t>(sz),
                               relEc ? it->path().filename().string() : rel.string()});
    }

    std::sort(entriesList.begin(), entriesList.end(), [](const RecentEntry& a, const RecentEntry& b) {
        return a.mtime > b.mtime;
    });
    if (entriesList.size() > 10) entriesList.resize(10);

    std::ostringstream out;
    out << "**Most Recently Modified Files in `" << dir.string() << "`:**\n";
    if (entriesList.empty()) {
        out << "- *(No regular files found)*";
    } else {
        for (const auto& e : entriesList) {
            out << "- `" << formatFileTime(e.mtime) << "` · `" << formatBytesHuman(e.size)
                << "` — `" << e.relPath << "`\n";
        }
    }
    if (capped) out << "\n*(Scan capped at 5,000 entries)*";
    return {true, out.str(), cmd, out.str()};
}

std::string firstLineTrimmed(std::string_view text) {
    size_t nl = text.find('\n');
    std::string_view line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
    return trim(line);
}

LocalQueryResult handleLocalIp() {
    const std::string cmd = "Native OS API: getifaddrs | GetAdaptersAddresses";
    auto entries = platform::getLocalIpAddresses();
    if (entries.empty()) {
        return {false, "No active non-loopback network interfaces found.", cmd, ""};
    }
    std::ostringstream out;
    out << "**Local IP Addresses:**\n";
    for (const auto& e : entries) {
        out << "- **" << e.interfaceName << "** (" << e.family << "): `" << e.address << "`\n";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleDnsLookup(const std::string& arg) {
    std::string host = trim(arg);
    const std::string cmd = "Native OS API: getaddrinfo(\"" + host + "\")";
    if (!isValidHostname(host)) {
        return {false, "Invalid hostname. Example: `dns lookup example.com` (letters, digits, '.', '-' only).", cmd, ""};
    }
    auto res = platform::resolveDnsHostname(host);
    if (!res.ok) {
        return {false, "**DNS Lookup Failed** for `" + host + "`: " + res.error, cmd, ""};
    }
    std::ostringstream out;
    out << "**DNS Lookup for `" << res.host << "`:**\n";
    for (const auto& ip : res.addresses) {
        out << "- `" << ip << "`\n";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleOnlineCheck() {
    const std::string cmd = "Native OS TCP check: 1.1.1.1:443 / 8.8.8.8:53 (1.5s timeout)";
    auto res = platform::checkInternetConnectivity(1500);
    std::ostringstream out;
    if (res.online) {
        out << "**Online:** Yes — reached `" << res.target << "` in `" << res.latencyMs << " ms`.";
    } else {
        out << "**Online:** No — " << res.detail;
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleListeningPorts() {
    std::string raw;
    std::string srcCmd;
    if (!platform::getListeningPortsSnapshot(raw, srcCmd)) {
        return {false, "**Listening Ports:** " + raw, srcCmd, ""};
    }
    std::ostringstream out;
    out << "**Listening Ports** (`" << srcCmd << "`):\n```text\n" << raw << "\n```";
    return {true, out.str(), srcCmd, ""};
}

LocalQueryResult handleFolderSummary(const std::string& arg) {
    const std::filesystem::path dir = resolveTargetDirectory(arg);
    const std::string cmd = "Native C++: std::filesystem::recursive_directory_iterator (max 5,000 entries)";
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return {false, "Directory not found: `" + dir.string() + "`", cmd, ""};
    }

    size_t entries = 0;
    size_t files = 0;
    size_t dirs = 0;
    uint64_t totalBytes = 0;
    bool capped = false;

    std::filesystem::recursive_directory_iterator it(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        if (++entries > kMaxFsEntriesScan) {
            capped = true;
            break;
        }
        std::error_code stEc;
        if (it->is_symlink(stEc)) continue;
        if (it->is_directory(stEc) && !stEc) {
            ++dirs;
        } else if (it->is_regular_file(stEc) && !stEc) {
            ++files;
            const auto sz = it->file_size(stEc);
            if (!stEc) totalBytes += static_cast<uint64_t>(sz);
        }
    }

    std::ostringstream out;
    out << "**Folder Summary (`" << dir.string() << "`):**\n"
        << "- **Files:** `" << files << "`\n"
        << "- **Subfolders:** `" << dirs << "`\n"
        << "- **Total Size:** `" << formatBytesHuman(totalBytes) << "`";
    if (capped) out << "\n- *(Scan capped at 5,000 entries to stay fast)*";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleLargestFiles(const std::string& arg) {
    const std::filesystem::path dir = resolveTargetDirectory(arg);
    const std::string cmd = "Native C++: std::filesystem scan for top 5 largest files (max 5,000 entries)";
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return {false, "Directory not found: `" + dir.string() + "`", cmd, ""};
    }

    struct FileInfo { uint64_t size; std::string relPath; };
    std::vector<FileInfo> files;
    size_t entries = 0;
    bool capped = false;

    std::filesystem::recursive_directory_iterator it(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        if (++entries > kMaxFsEntriesScan) {
            capped = true;
            break;
        }
        std::error_code stEc;
        if (it->is_symlink(stEc) || !it->is_regular_file(stEc) || stEc) continue;
        const uint64_t sz = static_cast<uint64_t>(it->file_size(stEc));
        if (stEc) continue;
        std::error_code relEc;
        auto rel = std::filesystem::relative(it->path(), dir, relEc);
        files.push_back({sz, relEc ? it->path().filename().string() : rel.string()});
    }

    std::sort(files.begin(), files.end(), [](const FileInfo& a, const FileInfo& b) {
        return a.size > b.size;
    });
    if (files.size() > 5) files.resize(5);

    std::ostringstream out;
    out << "**Largest Files in `" << dir.string() << "`:**\n";
    if (files.empty()) {
        out << "- *(No regular files found)*";
    } else {
        for (const auto& f : files) {
            out << "- `" << formatBytesHuman(f.size) << "` — `" << f.relPath << "`\n";
        }
    }
    if (capped) out << "\n*(Scan capped at 5,000 entries)*";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleProjectStats(const std::string& arg) {
    const std::filesystem::path dir = resolveTargetDirectory(arg);
    const std::string cmd = "Native C++: std::filesystem extension counts (max 5,000 entries, skips .git)";
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return {false, "Directory not found: `" + dir.string() + "`", cmd, ""};
    }

    std::map<std::string, size_t> extCounts;
    size_t entries = 0;
    size_t totalFiles = 0;
    bool capped = false;

    std::filesystem::recursive_directory_iterator it(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code stEc;
        const std::string fname = it->path().filename().string();
        if (it->is_directory(stEc) && !stEc && (fname == ".git" || fname == "node_modules")) {
            it.disable_recursion_pending();
            continue;
        }
        if (++entries > kMaxFsEntriesScan) {
            capped = true;
            break;
        }
        if (it->is_symlink(stEc) || !it->is_regular_file(stEc) || stEc) continue;
        ++totalFiles;
        std::string ext = toLowerAscii(it->path().extension().string());
        if (ext.empty()) ext = "(no ext)";
        ++extCounts[ext];
    }

    std::vector<std::pair<std::string, size_t>> sorted(extCounts.begin(), extCounts.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    if (sorted.size() > 10) sorted.resize(10);

    std::ostringstream out;
    out << "**Project Stats (`" << dir.string() << "` — " << totalFiles << " files):**\n";
    for (const auto& [ext, count] : sorted) {
        out << "- `" << ext << "`: `" << count << "`\n";
    }
    if (capped) out << "\n*(Scan capped at 5,000 entries)*";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleToolVersions(const std::string& arg) {
    static constexpr const char* kAllTools[] = {
        "cmake", "g++", "gcc", "clang", "python3", "node", "git", "rustc", "go"
    };
    const std::string requested = toLowerAscii(trim(arg));
    std::vector<std::string> toolsToCheck;
    if (!requested.empty() && requested != "all") {
        if (!isAllowListedTool(requested)) {
            return {false,
                    "Tool `" + requested + "` is not in the read-only allow-list "
                    "(allowed: `cmake`, `g++`, `gcc`, `clang`, `python3`, `node`, `git`, `rustc`, `go`).",
                    "Allow-list validation rejected executable", ""};
        }
        toolsToCheck.push_back(requested);
    } else {
        for (const char* t : kAllTools) toolsToCheck.emplace_back(t);
    }

    const std::string cmd = "argv-only read-only: <tool> --version (allow-listed)";
    std::ostringstream out;
    out << "**Developer Tool Versions:**\n";
    size_t found = 0;
    for (const auto& tool : toolsToCheck) {
        std::string verOut;
        const std::vector<std::string> argv = (tool == "go")
            ? std::vector<std::string>{"go", "version"}
            : std::vector<std::string>{tool, "--version"};
        const int rc = platform::executeReadOnlyArgv(argv, verOut, 1500, 4096);
        if (rc == 0 && !verOut.empty()) {
            out << "- **" << tool << ":** `" << firstLineTrimmed(verOut) << "`\n";
            ++found;
        } else if (toolsToCheck.size() == 1) {
            out << "- **" << tool << ":** not installed or not in PATH\n";
        }
    }
    if (found == 0 && toolsToCheck.size() > 1) {
        out << "- *(None of the allow-listed tools were found in PATH)*";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleGitSummary(const std::string& arg) {
    const std::filesystem::path repo = normalizeUserPath(arg);
    const std::string cmd = "argv-only: git -C \"" + repo.string() + "\" rev-parse / status --short / log -1 --oneline";
    std::string branchOut;
    if (platform::executeReadOnlyArgv({"git", "-C", repo.string(), "rev-parse", "--abbrev-ref", "HEAD"}, branchOut, 2000, 4096) != 0) {
        return {false, "**Git Summary (`" + repo.string() + "`):** Not inside a git repository (or `git` is not installed).", cmd, ""};
    }
    std::string statusOut;
    (void)platform::executeReadOnlyArgv({"git", "-C", repo.string(), "status", "--short"}, statusOut, 2000, 16384);
    std::string logOut;
    (void)platform::executeReadOnlyArgv({"git", "-C", repo.string(), "log", "-1", "--oneline"}, logOut, 2000, 4096);

    size_t changedCount = 0;
    std::istringstream iss(statusOut);
    std::string line;
    while (std::getline(iss, line)) {
        if (!trim(line).empty()) ++changedCount;
    }

    std::ostringstream out;
    out << "**Git Summary (`" << repo.string() << "`):**\n"
        << "- **Branch:** `" << firstLineTrimmed(branchOut) << "`\n"
        << "- **Last Commit:** `" << (logOut.empty() ? "(none)" : firstLineTrimmed(logOut)) << "`\n"
        << "- **Modified / Untracked Files:** `" << changedCount << "`";
    if (!trim(statusOut).empty()) {
        std::string preview = statusOut;
        if (preview.size() > 1200) preview = preview.substr(0, 1200) + "\n...[truncated]";
        out << "\n```text\n" << trim(preview) << "\n```";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleTopProcesses() {
    std::string raw;
    std::string srcCmd;
    if (!platform::getTopProcessesSnapshot(raw, srcCmd, 5)) {
        return {false, "Unable to read process list on this platform.", srcCmd, ""};
    }
    std::ostringstream out;
    out << "**Top 5 Processes** (`" << srcCmd << "`):\n```text\n" << trim(raw) << "\n```";
    return {true, out.str(), srcCmd, ""};
}

LocalQueryResult handleTopRamProcesses() {
    std::string raw;
    std::string srcCmd;
    if (!platform::getTopProcessesByRamSnapshot(raw, srcCmd, 5)) {
        return {false, "Unable to read memory-sorted process list on this platform.", srcCmd, ""};
    }
    std::ostringstream out;
    out << "**Top 5 Processes by RAM** (`" << srcCmd << "`):\n```text\n" << trim(raw) << "\n```";
    return {true, out.str(), srcCmd, ""};
}

LocalQueryResult handleGpuInfo() {
    auto snap = platform::getGpuSnapshot();
    const std::string cmd = snap.sourceCmd.empty()
        ? "nvidia-smi | /sys/class/drm+lspci | system_profiler | DXGI"
        : snap.sourceCmd;
    if (!snap.supported || snap.gpus.empty()) {
        return {true, "**GPU / VRAM Info:** " + (snap.note.empty() ? "No GPU details available." : snap.note), cmd, ""};
    }
    std::ostringstream out;
    out << "**GPU / VRAM Information:**\n";
    for (size_t i = 0; i < snap.gpus.size(); ++i) {
        const auto& g = snap.gpus[i];
        out << "- **GPU " << i << ":** `" << g.name << "`";
        if (g.hasVramTotal) {
            out << " — VRAM: `" << formatBytesHuman(g.vramTotalBytes) << "`";
            if (g.hasVramUsed) out << " (used: `" << formatBytesHuman(g.vramUsedBytes) << "`)";
        }
        if (!g.driverVersion.empty()) out << " · Driver/Info: `" << g.driverVersion << "`";
        if (g.hasTempC) out << " · Temp: `" << g.tempC << " °C`";
        out << "\n";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleAllDisks() {
    auto disks = platform::getAllDisksSnapshot();
    const std::string cmd = "Native OS API: /proc/mounts | getmntinfo | GetLogicalDriveStringsW + filesystem::space";
    if (disks.empty()) {
        return {false, "No mounted drives detected.", cmd, ""};
    }
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << "**Mounted Drives:**\n";
    for (const auto& d : disks) {
        const double pct = d.totalBytes > 0
            ? (static_cast<double>(d.usedBytes) * 100.0 / static_cast<double>(d.totalBytes))
            : 0.0;
        out << "- **`" << d.path << "`:** `" << formatBytesHuman(d.usedBytes) << "` / `"
            << formatBytesHuman(d.totalBytes) << "` (" << pct << "% used, `"
            << formatBytesHuman(d.availableBytes) << "` free)\n";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleHostUserInfo() {
    auto snap = platform::getHostUserSnapshot();
    const std::string cmd = "Native OS API: gethostname/GetComputerNameA + environment";
    std::ostringstream out;
    out << "**Host & User Info:**\n"
        << "- **Hostname:** `" << snap.hostname << "`\n"
        << "- **User:** `" << snap.username << "`";
    if (!snap.shell.empty()) out << "\n- **Shell:** `" << snap.shell << "`";
    if (!snap.desktop.empty()) out << "\n- **Desktop:** `" << snap.desktop << "`";
    if (!snap.term.empty()) out << "\n- **TERM:** `" << snap.term << "`";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handlePcHealth() {
    const auto mem = platform::getMemorySnapshot();
    const auto cpu = platform::getCpuSnapshot();
    const auto disk = platform::getDiskSnapshot();
    const auto batt = platform::getBatterySnapshot();
    const auto temps = platform::getTemperatureSnapshot();
    const std::string cmd = "Native OS API: aggregated RAM/CPU/disk/battery/temp health snapshot";

    auto statusTag = [](bool warn, bool crit) -> const char* {
        if (crit) return "CRIT";
        if (warn) return "WARN";
        return "OK";
    };

    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << "**PC Health Check:**\n";
    if (mem.ok && mem.totalBytes > 0) {
        const double pct = static_cast<double>(mem.usedBytes) * 100.0 / static_cast<double>(mem.totalBytes);
        out << "- **[" << statusTag(pct >= 80.0, pct >= 92.0) << "] RAM:** `"
            << formatBytesHuman(mem.usedBytes) << "` / `" << formatBytesHuman(mem.totalBytes) << "` (" << pct << "%)\n";
    }
    if (disk.ok && disk.totalBytes > 0) {
        const double pct = static_cast<double>(disk.usedBytes) * 100.0 / static_cast<double>(disk.totalBytes);
        out << "- **[" << statusTag(pct >= 85.0, pct >= 95.0) << "] Disk (`" << disk.path << "`):** `"
            << formatBytesHuman(disk.availableBytes) << "` free (" << pct << "% used)\n";
    }
    if (cpu.ok && cpu.hasLoadAvg && cpu.logicalCores > 0) {
        const double ratio = cpu.load1 / static_cast<double>(cpu.logicalCores);
        out << "- **[" << statusTag(ratio >= 1.0, ratio >= 2.0) << "] CPU Load (1m):** `"
            << cpu.load1 << "` across `" << cpu.logicalCores << "` cores\n";
    }
    if (temps.supported && !temps.readings.empty()) {
        double maxC = temps.readings[0].celsius;
        for (const auto& r : temps.readings) maxC = std::max(maxC, r.celsius);
        out << "- **[" << statusTag(maxC >= 75.0, maxC >= 90.0) << "] Peak Temp:** `" << maxC << " °C`\n";
    }
    if (batt.supported) {
        out << "- **[" << statusTag(!batt.charging && batt.percent <= 20, !batt.charging && batt.percent <= 10)
            << "] Battery:** `" << batt.percent << "%` (" << batt.statusText << ")\n";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleSystemDetails(int tier) {
    // tier: 1 = small, 2 = medium, 3 = full
    const char* tierName = (tier >= 3) ? "Full" : (tier == 2 ? "Medium" : "Small");
    const std::string cmd = std::string("Native OS API: aggregated ") + tierName + " system profile";

    std::ostringstream out;
    out << "## System Details (" << tierName << ")\n\n";
    out << handleOsUptime().output << "\n\n";
    if (tier >= 2) {
        out << handleHostUserInfo().output << "\n\n";
    }
    out << handleCpuInfo().output << "\n\n";
    out << handleRamUsage().output << "\n\n";
    out << handleGpuInfo().output << "\n\n";
    if (tier >= 2) {
        out << handleAllDisks().output << "\n\n";
        auto ips = platform::getLocalIpAddresses();
        if (!ips.empty()) out << handleLocalIp().output << "\n\n";
        out << handleBatteryStatus().output << "\n\n";
        out << handleTemperatures().output << "\n\n";
    } else {
        out << handleDiskSpace("").output << "\n";
    }
    if (tier >= 3) {
        out << handleListeningPorts().output << "\n\n";
        out << handleTopProcesses().output << "\n\n";
        out << handleTopRamProcesses().output << "\n\n";
        out << handleToolVersions("").output << "\n\n";
        auto git = handleGitSummary("");
        if (git.ok) out << git.output << "\n";
    }
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleActiveConnections() {
    std::string raw;
    std::string srcCmd;
    if (!platform::getActiveConnectionsSnapshot(raw, srcCmd)) {
        return {false, "**Active Connections:** " + raw, srcCmd, ""};
    }
    std::ostringstream out;
    out << "**Active Network Connections** (`" << srcCmd << "`):\n```text\n" << trim(raw) << "\n```";
    return {true, out.str(), srcCmd, ""};
}

LocalQueryResult handleDnsServers() {
    std::string srcCmd;
    auto servers = platform::getDnsServersSnapshot(srcCmd);
    if (servers.empty()) {
        return {false, "No configured DNS servers detected.", srcCmd, ""};
    }
    std::ostringstream out;
    out << "**Configured DNS Servers** (`" << srcCmd << "`):\n";
    for (const auto& s : servers) out << "- `" << s << "`\n";
    return {true, out.str(), srcCmd, out.str()};
}

LocalQueryResult handleGitLog(const std::string& arg) {
    const std::filesystem::path repo = normalizeUserPath(arg);
    const std::string cmd = "argv-only: git -C \"" + repo.string() + "\" log -10 --oneline --decorate";
    std::string raw;
    if (platform::executeReadOnlyArgv({"git", "-C", repo.string(), "log", "-10", "--oneline", "--decorate"}, raw, 2000, 16384) != 0) {
        return {false, "**Git Log (`" + repo.string() + "`):** Not inside a git repository (or `git` unavailable).", cmd, ""};
    }
    return {true, "**Recent Git Commits (`" + repo.string() + "`):**\n```text\n" + trim(raw) + "\n```", cmd, ""};
}

LocalQueryResult handleGitBranches(const std::string& arg) {
    const std::filesystem::path repo = normalizeUserPath(arg);
    const std::string cmd = "argv-only: git -C \"" + repo.string() + "\" branch -a";
    std::string raw;
    if (platform::executeReadOnlyArgv({"git", "-C", repo.string(), "branch", "-a"}, raw, 2000, 16384) != 0) {
        return {false, "**Git Branches (`" + repo.string() + "`):** Not inside a git repository (or `git` unavailable).", cmd, ""};
    }
    return {true, "**Git Branches (`" + repo.string() + "`):**\n```text\n" + trim(raw) + "\n```", cmd, ""};
}

bool parseIsoDateToUtcTime(std::string_view s, std::time_t& out) {
    int y = 0, m = 0, d = 0;
    char sep1 = 0, sep2 = 0;
    std::istringstream iss{std::string(trim(s))};
    if (!(iss >> y >> sep1 >> m >> sep2 >> d) || sep1 != '-' || sep2 != '-' ||
        m < 1 || m > 12 || d < 1 || d > 31) {
        return false;
    }
    std::tm tmVal{};
    tmVal.tm_year = y - 1900;
    tmVal.tm_mon = m - 1;
    tmVal.tm_mday = d;
    tmVal.tm_hour = 12;
#if defined(_WIN32)
    out = _mkgmtime(&tmVal);
#else
    out = timegm(&tmVal);
#endif
    return out != static_cast<std::time_t>(-1);
}

LocalQueryResult handleDateDiff(const std::string& arg) {
    const std::string cmd = "Native C++: UTC calendar day difference";
    std::string lower = toLowerAscii(trim(arg));
    size_t sepPos = lower.find(" and ");
    size_t sepLen = 5;
    if (sepPos == std::string::npos) {
        sepPos = lower.find(" to ");
        sepLen = 4;
    }
    if (sepPos == std::string::npos) {
        return {false, "Example: `days between 2026-01-01 and 2026-12-31`", cmd, ""};
    }
    std::time_t t1 = 0, t2 = 0;
    const std::string d1 = trim(arg.substr(0, sepPos));
    const std::string d2 = trim(arg.substr(sepPos + sepLen));
    if (!parseIsoDateToUtcTime(d1, t1) || !parseIsoDateToUtcTime(d2, t2)) {
        return {false, "Use `YYYY-MM-DD` format (e.g. `days between 2026-01-01 and 2026-12-31`).", cmd, ""};
    }
    const long long diffDays = static_cast<long long>(std::llround(std::difftime(t2, t1) / 86400.0));
    std::ostringstream out;
    out << "**Date Difference:** `" << d1 << "` → `" << d2 << "` = **`" << diffDays << " day(s)`**"
        << " (`" << std::llabs(diffDays) << "` absolute)";
    return {true, out.str(), cmd, out.str()};
}

LocalQueryResult handleGeneratePassword(const std::string& arg) {
    const std::string cmd = "Native C++: std::random_device entropy (length 8–128)";
    int len = 20;
    const std::string t = trim(arg);
    if (!t.empty()) {
        try {
            len = std::stoi(t);
        } catch (...) {
            len = 20;
        }
    }
    len = std::clamp(len, 8, 128);
    static constexpr std::string_view kCharset =
        "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789!@#$%^&*-_=+";
    std::random_device rd;
    std::string pw;
    pw.reserve(static_cast<size_t>(len));
    for (int i = 0; i < len; ++i) {
        pw.push_back(kCharset[rd() % kCharset.size()]);
    }
    return {true, "**Generated Password (" + std::to_string(len) + " chars):**\n```\n" + pw + "\n```", cmd, ""};
}

LocalQueryResult handleCompareHash(const std::string& arg) {
    const std::string cmd = "Native C++: constant-time hex hash comparison";
    std::istringstream iss(arg);
    std::string a, b;
    if (!(iss >> a >> b)) {
        return {false, "Example: `compare hash: <hash1> <hash2>`", cmd, ""};
    }
    a = toLowerAscii(a);
    b = toLowerAscii(b);
    unsigned char diff = (a.size() == b.size()) ? 0 : 1;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    const bool match = (diff == 0);
    return {true,
            match ? "**Hash Comparison:** MATCH (identical)." : "**Hash Comparison:** MISMATCH (different).",
            cmd, ""};
}

LocalQueryResult handleInstalledApps() {
    std::string srcCmd;
    size_t total = 0;
    const auto apps = platform::getInstalledDesktopAppsSnapshot(srcCmd, total, 200);
    if (apps.empty()) {
        return {true, "**Installed Desktop Applications:** None detected in standard OS locations.", srcCmd, ""};
    }
    std::ostringstream out;
    out << "**Installed Desktop Applications (" << total << " found):**\n";
    for (const auto& name : apps) {
        out << "- `" << name << "`\n";
    }
    if (total > apps.size()) {
        out << "\n*(Showing first " << apps.size() << " of " << total << ")*";
    }
    return {true, out.str(), srcCmd, ""};
}

} // namespace

// ─── Public Policy Helpers ────────────────────────────────────────────────────
LocalQueryPolicy parseLocalQueryPolicy(std::string_view value) noexcept {
    std::string l = toLowerAscii(trim(value));
    if (l == "auto") return LocalQueryPolicy::Auto;
    if (l == "off" || l == "disabled" || l == "false") return LocalQueryPolicy::Off;
    return LocalQueryPolicy::Ask;
}

std::string_view localQueryPolicyToId(LocalQueryPolicy policy) noexcept {
    switch (policy) {
        case LocalQueryPolicy::Auto: return "auto";
        case LocalQueryPolicy::Off:  return "off";
        case LocalQueryPolicy::Ask:  return "ask";
    }
    return "ask";
}

// ─── Predefined Quick Tasks Catalog ───────────────────────────────────────────
const std::vector<LocalTaskSpec>& getPredefinedLocalTasks() {
    static const std::vector<LocalTaskSpec> kTasks = {
        {LocalTaskId::CurrentTimeDate, "Date & Time", "Current Time & Date",
         "what time is it", "Native C++: <chrono> system_clock + localtime/gmtime", false, PathPickerKind::None, ""},
        {LocalTaskId::WorldClock, "Date & Time", "World Clock (UTC/IST/EST/JST)",
         "world clock", "Native C++: <chrono> fixed UTC offsets", false, PathPickerKind::None, ""},
        {LocalTaskId::UnixTimestamp, "Date & Time", "Unix Timestamp Now",
         "unix timestamp", "Native C++: <chrono> system_clock epoch", false, PathPickerKind::None, ""},
        {LocalTaskId::DaysUntilDate, "Date & Time", "Days Until Date...",
         "days until 2027-01-01", "Native C++: <chrono>/<ctime> calendar diff", true, PathPickerKind::None, ""},
        {LocalTaskId::DateDiff, "Date & Time", "Days Between Two Dates...",
         "days between 2026-01-01 and 2026-12-31", "Native C++: UTC calendar day difference", true, PathPickerKind::None, ""},

        {LocalTaskId::GenerateUuid, "Utilities", "Generate UUID v4",
         "generate uuid", "Native C++: std::random_device + mt19937_64", false, PathPickerKind::None, ""},
        {LocalTaskId::GeneratePassword, "Utilities", "Generate Password (20 chars)",
         "generate password 20", "Native C++: std::random_device entropy (length 8–128)", false, PathPickerKind::None, ""},
        {LocalTaskId::Calculate, "Utilities", "Calculate Expression...",
         "calc (12 + 8) * 3.5", "Native C++: safe recursive-descent math parser", true, PathPickerKind::None, ""},
        {LocalTaskId::ConvertBase, "Utilities", "Convert Base (hex/bin/dec)...",
         "0xff to dec", "Native C++: integer base conversion", true, PathPickerKind::None, ""},
        {LocalTaskId::ConvertUnits, "Utilities", "Convert Units (GB/km/°C)...",
         "10 gb to mb", "Native C++: unit conversion", true, PathPickerKind::None, ""},
        {LocalTaskId::TextStats, "Utilities", "Count Words / Chars...",
         "word count: ", "Native C++: linear text scan", true, PathPickerKind::None, ""},
        {LocalTaskId::Base64Encode, "Utilities", "Base64 Encode...",
         "base64 encode: ", "Native C++: RFC 4648 Base64 encoder", true, PathPickerKind::None, ""},
        {LocalTaskId::Base64Decode, "Utilities", "Base64 Decode...",
         "base64 decode: ", "Native C++: RFC 4648 Base64 decoder", true, PathPickerKind::None, ""},
        {LocalTaskId::UrlEncode, "Utilities", "URL Encode...",
         "url encode: hello world", "Native C++: RFC 3986 percent-encoding", true, PathPickerKind::None, ""},
        {LocalTaskId::UrlDecode, "Utilities", "URL Decode...",
         "url decode: hello%20world", "Native C++: RFC 3986 percent-decoding", true, PathPickerKind::None, ""},
        {LocalTaskId::FormatJson, "Utilities", "Format / Validate JSON...",
         "format json: {\"a\":1}", "Native C++: nlohmann/json validate & pretty-print", true, PathPickerKind::None, ""},
        {LocalTaskId::Sha256Hash, "Utilities", "SHA-256 Hash...",
         "sha256: ", "Native C++: FIPS 180-4 SHA-256", true, PathPickerKind::None, ""},
        {LocalTaskId::CompareHash, "Utilities", "Compare Two Hashes...",
         "compare hash: ", "Native C++: constant-time hex hash comparison", true, PathPickerKind::None, ""},

        {LocalTaskId::SystemDetailsSmall, "System & Hardware", "System Details (Small)",
         "system details small", "Native OS API: aggregated Small system profile", false, PathPickerKind::None, ""},
        {LocalTaskId::SystemDetailsMedium, "System & Hardware", "System Details (Medium)",
         "system details medium", "Native OS API: aggregated Medium system profile", false, PathPickerKind::None, ""},
        {LocalTaskId::SystemDetailsFull, "System & Hardware", "System Details (Full)",
         "system details full", "Native OS API: aggregated Full system profile", false, PathPickerKind::None, ""},
        {LocalTaskId::PcHealth, "System & Hardware", "PC Health Quick Check",
         "pc health", "Native OS API: RAM/CPU/disk/battery/temp health snapshot", false, PathPickerKind::None, ""},
        {LocalTaskId::GpuInfo, "System & Hardware", "GPU / VRAM Info",
         "gpu info", "nvidia-smi | /sys/class/drm+lspci | system_profiler | DXGI", false, PathPickerKind::None, ""},
        {LocalTaskId::RamUsage, "System & Hardware", "RAM & Swap Usage",
         "ram usage", "Native OS API: /proc/meminfo | sysctl+vm_stat | GlobalMemoryStatusEx", false, PathPickerKind::None, ""},
        {LocalTaskId::CpuInfo, "System & Hardware", "CPU Model, Cores & Load",
         "cpu info", "Native OS API: /proc/cpuinfo+/proc/loadavg | sysctl | Registry+GetSystemInfo", false, PathPickerKind::None, ""},
        {LocalTaskId::DiskSpace, "System & Hardware", "Disk Space...",
         "disk space .", "Native C++: std::filesystem::space(path)", true, PathPickerKind::Directory, "disk space"},
        {LocalTaskId::AllDisks, "System & Hardware", "All Mounted Drives",
         "all drives", "Native OS API: /proc/mounts | getmntinfo | GetLogicalDriveStringsW", false, PathPickerKind::None, ""},
        {LocalTaskId::OsUptime, "System & Hardware", "OS, Kernel & Uptime",
         "system uptime", "Native OS API: /etc/os-release+uname+/proc/uptime | sysctl | GetTickCount64", false, PathPickerKind::None, ""},
        {LocalTaskId::HostUserInfo, "System & Hardware", "Host, User & Environment",
         "host info", "Native OS API: gethostname/GetComputerNameA + environment", false, PathPickerKind::None, ""},
        {LocalTaskId::BatteryStatus, "System & Hardware", "Battery Status",
         "battery status", "Native OS API: /sys/class/power_supply | pmset -g batt | GetSystemPowerStatus", false, PathPickerKind::None, ""},
        {LocalTaskId::Temperatures, "System & Hardware", "System Temperatures",
         "cpu temperature", "Native OS API: /sys/class/thermal/thermal_zone*/temp", false, PathPickerKind::None, ""},
        {LocalTaskId::TopProcesses, "System & Hardware", "Top 5 Processes (CPU)",
         "top processes", "argv-only: ps (POSIX) | tasklist /FO CSV /NH (Windows)", false, PathPickerKind::None, ""},
        {LocalTaskId::TopRamProcesses, "System & Hardware", "Top 5 Processes (RAM)",
         "top ram processes", "argv-only: ps --sort=-pmem | ps -m | tasklist", false, PathPickerKind::None, ""},
        {LocalTaskId::InstalledApps, "System & Hardware", "List Installed Apps",
         "list installed desktop applications", "Native C++: XDG .desktop | /Applications | Win32 Uninstall Registry", false, PathPickerKind::None, ""},

        {LocalTaskId::LocalIp, "Network", "Local IP Addresses",
         "local ip", "Native OS API: getifaddrs | GetAdaptersAddresses", false, PathPickerKind::None, ""},
        {LocalTaskId::DnsLookup, "Network", "DNS Lookup...",
         "dns lookup example.com", "Native OS API: getaddrinfo", true, PathPickerKind::None, ""},
        {LocalTaskId::DnsServers, "Network", "Configured DNS Servers",
         "dns servers", "Native OS: /etc/resolv.conf | scutil --dns | GetNetworkParams", false, PathPickerKind::None, ""},
        {LocalTaskId::OnlineCheck, "Network", "Internet Connectivity Check",
         "am i online", "Native OS TCP check: 1.1.1.1:443 / 8.8.8.8:53 (1.5s timeout)", false, PathPickerKind::None, ""},
        {LocalTaskId::ListeningPorts, "Network", "Listening TCP Ports",
         "listening ports", "argv-only: ss -tln | lsof -iTCP -sTCP:LISTEN -P -n | netstat -ano", false, PathPickerKind::None, ""},
        {LocalTaskId::ActiveConnections, "Network", "Active Network Connections",
         "active connections", "argv-only: ss -tun | lsof -i -P -n | netstat -an", false, PathPickerKind::None, ""},

        {LocalTaskId::FolderSummary, "Files & Developer", "Folder Summary...",
         "folder summary .", "Native C++: std::filesystem scan (max 5,000 entries)", true, PathPickerKind::Directory, "folder summary"},
        {LocalTaskId::LargestFiles, "Files & Developer", "Top 5 Largest Files...",
         "largest files .", "Native C++: std::filesystem scan (max 5,000 entries)", true, PathPickerKind::Directory, "largest files"},
        {LocalTaskId::ProjectStats, "Files & Developer", "Project File Stats...",
         "project stats .", "Native C++: std::filesystem extension counts (max 5,000 entries)", true, PathPickerKind::Directory, "project stats"},
        {LocalTaskId::RecentFiles, "Files & Developer", "Recent Files (Top 10)...",
         "recent files .", "Native C++: std::filesystem scan sorted by mtime (max 5,000 entries)", true, PathPickerKind::Directory, "recent files"},
        {LocalTaskId::FileInfo, "Files & Developer", "File / Folder Info...",
         "file info ", "Native C++: std::filesystem metadata", true, PathPickerKind::File, "file info"},
        {LocalTaskId::FileSha256, "Files & Developer", "File SHA-256 Checksum...",
         "file sha256 ", "Native C++: streaming FIPS 180-4 SHA-256 (max 256 MB)", true, PathPickerKind::File, "file sha256"},
        {LocalTaskId::ToolVersions, "Files & Developer", "Developer Tool Versions",
         "tool versions", "argv-only read-only: <tool> --version (allow-listed)", false, PathPickerKind::None, ""},
        {LocalTaskId::GitSummary, "Files & Developer", "Git Repository Summary...",
         "git status .", "argv-only: git -C <repo> rev-parse / status --short / log -1 --oneline", true, PathPickerKind::Directory, "git status"},
        {LocalTaskId::GitLog, "Files & Developer", "Git Recent Commits (10)...",
         "git log .", "argv-only: git -C <repo> log -10 --oneline --decorate", true, PathPickerKind::Directory, "git log"},
        {LocalTaskId::GitBranches, "Files & Developer", "Git Branches...",
         "git branches .", "argv-only: git -C <repo> branch -a", true, PathPickerKind::Directory, "git branches"},
    };
    return kTasks;
}

const LocalTaskSpec* findLocalTaskSpec(LocalTaskId id) noexcept {
    for (const auto& t : getPredefinedLocalTasks()) {
        if (t.id == id) return &t;
    }
    return nullptr;
}

const std::vector<AiShellTaskSpec>& getAiShellTasks() {
    static const std::vector<AiShellTaskSpec> kShellTasks = {
        // 1. Apps & Desktop
        {"Apps & Desktop", "Open Installed App...", "open installed application: ", "gtk-launch / open -a / start", true, false},
        {"Apps & Desktop", "Find App / Binary Path...", "find where executable is installed: ", "which / command -v / where", true, false},
        {"Apps & Desktop", "Close App Gracefully...", "close running application gracefully: ", "pkill -TERM / osascript / taskkill", true, false},
        {"Apps & Desktop", "Open Folder in File Manager...", "open folder in file manager: ", "xdg-open / open / explorer", true, false},

        // 2. Packages & Installs (Terminal only for elevated/interactive safety)
        {"Packages & Installs", "Install Package...", "install package using official package manager: ", "apt / dnf / pacman / brew / winget", true, true},
        {"Packages & Installs", "Remove Package...", "uninstall package using official package manager: ", "Opens in terminal for confirmation", true, true},
        {"Packages & Installs", "Search Package...", "search available package: ", "apt search / brew search / winget search", true, true},
        {"Packages & Installs", "Update System Packages", "update and upgrade all system packages", "Opens in terminal for progress & password", false, true},
        {"Packages & Installs", "Clean Package Cache", "clean unused package cache safely", "apt autoremove / brew cleanup", false, true},

        // 3. Downloads & Transfers
        {"Downloads & Transfers", "Download File (URL)...", "download file from URL (and target folder): ", "curl -fLO / wget", true, false},
        {"Downloads & Transfers", "Resume Download (URL)...", "resume interrupted file download from URL: ", "curl -C - -fLO / wget -c", true, false},
        {"Downloads & Transfers", "Verify File Checksum...", "verify SHA-256 checksum of downloaded file against expected hash: ", "sha256sum / shasum / certutil", true, false},
        {"Downloads & Transfers", "Copy File via SSH (scp)...", "copy file over SSH using scp: ", "Opens in terminal for password/SSH prompt", true, true},

        // 4. Files, Search & Archives
        {"Files, Search & Archives", "Find Files Larger Than X MB...", "find files larger than 100MB in path: ", "find -size / PowerShell", true, false},
        {"Files, Search & Archives", "Find Recently Modified Files...", "find files modified in the last 7 days in path: ", "find -mtime / PowerShell", true, false},
        {"Files, Search & Archives", "Folder Sizes by Subfolder...", "show disk usage of each subfolder in: ", "du -sh * | sort -h", true, false},
        {"Files, Search & Archives", "Compress Folder (.zip/.tar.gz)...", "compress folder into archive: ", "tar -czf / zip -r / Compress-Archive", true, false},
        {"Files, Search & Archives", "Extract Archive...", "extract archive file: ", "tar -xf / unzip / Expand-Archive", true, false},
        {"Files, Search & Archives", "Sync / Backup Folder (Dry-Run)...", "show dry-run command to sync/backup source folder to destination: ", "rsync -avhn / robocopy /L", true, false},
        {"Files, Search & Archives", "Preview Bulk Rename...", "preview command to bulk rename files matching pattern: ", "Dry-run preview before renaming", true, false},

        // 5. Processes, Services & Logs
        {"Processes, Services & Logs", "Find Process Using Port...", "find which process is using TCP port: ", "ss -tulpn / lsof / netstat", true, false},
        {"Processes, Services & Logs", "Stop Process Using Port...", "stop process listening on TCP port: ", "Review PID before confirming", true, false},
        {"Processes, Services & Logs", "Service Status...", "check status of system service: ", "systemctl status / launchctl / sc query", true, false},
        {"Processes, Services & Logs", "Restart Service...", "restart system service: ", "Opens in terminal if elevated", true, true},
        {"Processes, Services & Logs", "View Recent System Error Logs", "show last 50 system error log entries", "journalctl -p err -n 50 / Event Log", false, false},
        {"Processes, Services & Logs", "View Service Logs...", "show recent logs for service: ", "journalctl -u <svc> -n 50", true, false},

        // 6. Network & Diagnostics
        {"Network & Diagnostics", "Ping Host...", "ping host 4 times: ", "ping -c 4 / ping -n 4", true, false},
        {"Network & Diagnostics", "Traceroute Host...", "run traceroute to host: ", "traceroute / tracert", true, false},
        {"Network & Diagnostics", "Test TCP Port...", "test if remote TCP host and port are reachable: ", "nc -zv / Test-NetConnection", true, false},
        {"Network & Diagnostics", "Firewall Status", "check system firewall status", "ufw status / pfctl / netsh", false, true},
        {"Network & Diagnostics", "Flush DNS Cache", "flush local DNS resolver cache", "resolvectl / dscacheutil / ipconfig", false, false},
        {"Network & Diagnostics", "Wi-Fi Signal & SSID", "show current Wi-Fi network name and signal strength", "nmcli / iwconfig / netsh wlan", false, false},

        // 7. Developer, Git & Containers
        {"Developer, Git & Containers", "Search Text in Project...", "search for text pattern in folder <path>: ", "rg / grep -rn / findstr", true, false},
        {"Developer, Git & Containers", "Create Python venv...", "create Python virtual environment in folder: ", "python3 -m venv", true, false},
        {"Developer, Git & Containers", "Clean & Rebuild CMake...", "clean and rebuild CMake project in folder: ", "cmake --build build --clean-first -j", true, false},
        {"Developer, Git & Containers", "Git Undo Last Commit (Soft)...", "undo last git commit (soft) in repo: ", "git reset --soft HEAD~1", true, false},
        {"Developer, Git & Containers", "List Running Docker Containers", "list running Docker containers", "docker ps", false, false},
        {"Developer, Git & Containers", "Generate SSH Key Pair...", "generate ed25519 SSH key pair with comment: ", "Opens in terminal for passphrase", true, true},

        // 8. Media & Documents
        {"Media & Documents", "Convert Video / Audio (ffmpeg)...", "convert media file using ffmpeg: ", "ffmpeg -i input output", true, false},
        {"Media & Documents", "Compress / Resize Image...", "resize or compress image file: ", "magick / convert", true, false},
        {"Media & Documents", "Merge / Split PDF...", "merge or split PDF files: ", "pdfunite / qpdf", true, false},
        {"Media & Documents", "Inspect Media Info (ffprobe)...", "show codec, resolution and duration of media file: ", "ffprobe -hide_banner", true, false},
    };
    return kShellTasks;
}

const std::vector<AiPythonPromptSpec>& getAiPythonPrompts() {
    static const std::vector<AiPythonPromptSpec> kPyPrompts = {
        // Data & Configs
        {"Data & Configs", "Summarize CSV / TSV...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: summarize columns, inferred types, null counts, basic stats (min/max/mean/median), and top 5 values for CSV/TSV file: ",
         "csv + statistics (read-only summary)", PathPickerKind::File,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: summarize columns, inferred types, null counts, basic stats (min/max/mean/median), and top 5 values for CSV/TSV file:"},
        {"Data & Configs", "Inspect SQLite DB Schema...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: open the SQLite database strictly read-only (`?mode=ro`), list tables, schemas, row counts, and first 5 rows per table for: ",
         "sqlite3 read-only inspector", PathPickerKind::File,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: open the SQLite database strictly read-only (`?mode=ro`), list tables, schemas, row counts, and first 5 rows per table for:"},
        {"Data & Configs", "Compare Two JSON / Config Files...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: compare two JSON/TOML/config files and print added, removed, and changed keys cleanly for: ",
         "json / tomllib + difflib", PathPickerKind::None, ""},
        {"Data & Configs", "Clean / Reformat Pasted Data...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: normalize, deduplicate, and reformat the following CSV/JSON/text data: ",
         "csv / json / re cleanup", PathPickerKind::None, ""},

        // Files & Logs
        {"Files & Logs", "Analyze Log File...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: count ERROR/WARN lines by hour/day and list the top 10 recurring messages in log file: ",
         "re + collections log parser", PathPickerKind::File,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: count ERROR/WARN lines by hour/day and list the top 10 recurring messages in log file:"},
        {"Files & Logs", "Preview Archive Contents...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: list files, compressed/uncompressed sizes, and total count WITHOUT extracting archive: ",
         "zipfile / tarfile (no extract)", PathPickerKind::File,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: list files, compressed/uncompressed sizes, and total count WITHOUT extracting archive:"},
        {"Files & Logs", "Compare Two Folders (Dry-Run)...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: compare two folders by relative path and file size/hash and report missing, added, and modified files: ",
         "pathlib + hashlib diff", PathPickerKind::Directory,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: compare two folders (missing, added, modified files) starting with:"},
        {"Files & Logs", "Find Duplicate Files (SHA-256)...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: find duplicate files by size then SHA-256 (report only, never delete) inside folder: ",
         "hashlib + pathlib (read-only)", PathPickerKind::Directory,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: find duplicate files by size then SHA-256 (report only, never delete) inside folder:"},
        {"Files & Logs", "Preview Bulk Rename Table...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: print a safe dry-run table of old -> new filenames (do NOT rename on disk unless `--apply` is passed) for folder: ",
         "pathlib dry-run preview", PathPickerKind::Directory,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: print a safe dry-run table of old -> new filenames (do NOT rename on disk unless `--apply` is passed) for folder:"},

        // Dev & Utilities
        {"Dev & Utilities", "Extract URLs / Emails / IPs...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: extract deduplicated URLs, email addresses, and IPv4 addresses from file: ",
         "re extractor (read-only)", PathPickerKind::File,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: extract deduplicated URLs, email addresses, and IPv4 addresses from file:"},
        {"Dev & Utilities", "Outline Python File (AST)...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: parse syntax using `ast` (without executing the file) and list imports, classes, and functions with line numbers for: ",
         "ast static outline", PathPickerKind::File,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: parse syntax using `ast` (without executing the file) and list imports, classes, and functions with line numbers for:"},
        {"Dev & Utilities", "DST-Aware Timezone Converter...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: convert times accurately with daylight saving time using `zoneinfo` between timezones: ",
         "datetime + zoneinfo (DST)", PathPickerKind::None, ""},

        // Automation & Cron Jobs
        {"Automation & Cron Jobs", "Scheduled Folder Backup Script...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: create a timestamped `.zip` backup with retention count (keep last N backups, require `--apply` to write), plus header comments showing the exact Linux/macOS `crontab`, macOS `launchd`, and Windows `schtasks` schedule lines for folder: ",
         "zipfile + retention + cron/schtasks", PathPickerKind::Directory,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: create a timestamped `.zip` backup with retention count (keep last N backups, require `--apply` to write), plus header comments showing the exact Linux/macOS `crontab`, macOS `launchd`, and Windows `schtasks` schedule lines for folder:"},
        {"Automation & Cron Jobs", "Old Temp / Log Cleanup Scheduler...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: list files older than N days (default 30) and total reclaimable bytes, deleting ONLY when `--apply` is explicitly passed, plus header comments with `crontab` / `schtasks` lines for folder: ",
         "pathlib age cleanup (dry-run first)", PathPickerKind::Directory,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: list files older than N days (default 30) and total reclaimable bytes, deleting ONLY when `--apply` is explicitly passed, plus header comments with `crontab` / `schtasks` lines for folder:"},
        {"Automation & Cron Jobs", "Website / API Health Monitor...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: check HTTP status code and latency with a short timeout using `urllib.request`, append one timestamped line to a log file (or stdout in dry-run), and include header comments showing `crontab` (every 5 min) / `schtasks` lines for URL(s): ",
         "urllib.request uptime check + cron", PathPickerKind::None, ""},
        {"Automation & Cron Jobs", "Daily Folder / Log Digest...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: summarize files added/modified in the last 24 hours (count, sizes, top extensions, any ERROR lines in logs) as a clean daily digest, plus `crontab` / `schtasks` daily schedule comments for folder: ",
         "24h summary digest + cron", PathPickerKind::Directory,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: summarize files added/modified in the last 24 hours (count, sizes, top extensions, any ERROR lines in logs) as a clean daily digest, plus `crontab` / `schtasks` daily schedule comments for folder:"},
        {"Automation & Cron Jobs", "File Watcher / Auto-Organizer...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: sort files by extension into subfolders (print a dry-run move table by default, move ONLY with `--apply`, optional `--watch` polling loop with `time.sleep` — no `watchdog`), plus `crontab` / `schtasks` comments for folder: ",
         "pathlib organizer (no watchdog)", PathPickerKind::Directory,
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: sort files by extension into subfolders (print a dry-run move table by default, move ONLY with `--apply`, optional `--watch` polling loop with `time.sleep` — no `watchdog`), plus `crontab` / `schtasks` comments for folder:"},
        {"Automation & Cron Jobs", "Cron Expression & Schedule Builder...",
         "Write a short, cross-platform Python 3 script using ONLY the standard library (no pandas, no numpy, no pip installs). Keep it read-only/dry-run by default and show the exact `python3 -I -B` command to run it. Task: explain the matching 5-field cron expression, print the next 5 scheduled run timestamps, and show ready-to-paste Linux/macOS `crontab -e`, macOS `launchd`, and Windows `schtasks` lines (do NOT install automatically) for schedule: ",
         "Cron + launchd + schtasks guide", PathPickerKind::None, "", PromptTargetMode::Chat},
    };
    return kPyPrompts;
}

const std::vector<AiPromptSpec>& getReadyMadeAiPrompts() {
    static const std::vector<AiPromptSpec> kPrompts = {
        // 1. Writing & Communication (8)
        {"Writing & Communication", "Rewrite Email (Clear & Concise)",
         "Rewrite the email below to be clear, polite, warm, and concise (under 150 words). Keep the exact ask and deadline obvious, remove filler phrases, and suggest 2 strong subject lines. Email:\n",
         "Tight email + 2 subject lines"},
        {"Writing & Communication", "Difficult / Sensitive Reply",
         "Draft a calm, respectful, non-defensive reply to the message below. Acknowledge their concern without conceding facts I haven't agreed to, set clear boundaries, and propose a constructive next step. Offer 2 tones: (1) Firm & Professional, (2) Warm & Collaborative. Message:\n",
         "2-tone boundary-setting reply"},
        {"Writing & Communication", "Executive Summary",
         "Summarize the text below for a busy decision-maker using: (1) One-sentence TL;DR, (2) 3 key takeaways, (3) Risks or open questions, (4) Recommended next action. Do not invent facts not in the text. Text:\n",
         "TL;DR + takeaways + risks + action"},
        {"Writing & Communication", "Rough Notes → Structured Memo",
         "Turn the rough notes below into a clean, well-structured memo with headings: Context, Key Points, Decisions Made, Open Questions, and Action Items (with owner/date placeholders). Preserve every factual detail. Notes:\n",
         "Messy notes to clean memo"},
        {"Writing & Communication", "Proofread (Keep My Voice)",
         "Proofread the text below for grammar, clarity, flow, and awkward phrasing while preserving my natural voice and intent. Output: (1) Revised version, (2) Short bullet list of the most important changes made. Text:\n",
         "Fix grammar without sounding robotic"},
        {"Writing & Communication", "Write Clear Bug Report",
         "Turn the rough description below into a crisp, reproducible bug report with: Title, Environment, Steps to Reproduce, Expected Behavior, Actual Behavior, Severity, and Possible Clues. Ask up to 3 clarifying questions for any missing details. Description:\n",
         "Structured GitHub/Jira bug report"},
        {"Writing & Communication", "Natural Nuanced Translation",
         "Translate the text below into [TARGET LANGUAGE] so it reads naturally to a native speaker (not literal word-for-word). Keep tone and formality appropriate, and briefly note any idioms or phrases where you adapted the wording. Text:\n",
         "Idiomatic translation + notes"},
        {"Writing & Communication", "Condense to 100 Words",
         "Compress the text below to strictly under 100 words without losing any critical number, decision, or constraint. Cut repetition, fluff, and throat-clearing. Text:\n",
         "Ultra-tight <100-word rewrite"},

        // 2. Coding & Engineering (8)
        {"Coding & Engineering", "Deep Code Review",
         "Review the code below like a strict senior engineer. Prioritize real issues only—skip nitpicks. Organize findings by severity (Critical / High / Medium / Low) covering: bugs, edge cases, lifetime/memory risks, concurrency hazards, security flaws, and performance bottlenecks. Show minimal drop-in fixes. Code:\n",
         "Bugs, security, memory, perf"},
        {"Coding & Engineering", "Explain Unfamiliar Code",
         "Explain the code below clearly: (1) What problem it solves in 2 sentences, (2) Step-by-step execution flow, (3) Key invariants or subtle tricks, (4) Potential gotchas or hidden assumptions, (5) One concrete input/output trace. Code:\n",
         "Flow + invariants + trace"},
        {"Coding & Engineering", "Debug Root Cause",
         "Help me isolate the root cause (not a band-aid) of this bug. Given the symptoms, logs, and code below: (1) List the top 3 ranked hypotheses, (2) Specify the single fastest test/log/debugger step to confirm or rule out each, (3) Explain the likely root cause and clean fix. Details:\n",
         "Ranked hypotheses + isolation tests"},
        {"Coding & Engineering", "Refactor (Minimal Diff)",
         "Refactor the code below for readability and maintainability while keeping behavior 100% identical. Avoid unnecessary abstractions, avoid touching unrelated logic, and show: (1) Refactored code, (2) Short rationale for each change, (3) Any subtle edge case to re-test. Code:\n",
         "Behavior-preserving cleanup"},
        {"Coding & Engineering", "Write Edge-Case Unit Tests",
         "Write comprehensive unit tests for the function/module below using [FRAMEWORK]. Focus on boundary values, empty/null inputs, malformed data, error paths, concurrency/ordering if relevant, and regression traps. Avoid trivial duplicate tests. Code:\n",
         "Boundaries, errors & regressions", PromptTargetMode::Code},
        {"Coding & Engineering", "Performance & Memory Audit",
         "Audit the code below for CPU, allocation, I/O, and cache/memory efficiency. Estimate time and space complexity, pinpoint the top 3 bottlenecks (in order of real-world impact), and propose concrete optimizations with tradeoffs. Code:\n",
         "Complexity + alloc + bottleneck audit"},
        {"Coding & Engineering", "Compare Two Designs",
         "Compare Option A vs Option B objectively using a markdown table covering: Complexity, Performance, Maintainability, Failure Modes, Extensibility, and Long-Term Cost. Finish with a clear recommendation based on my constraints. Context:\n",
         "Structured tradeoff matrix"},
        {"Coding & Engineering", "Write Clean Docs / README",
         "Write crisp, practical documentation for the code/tool below: Purpose, Quick Start (copy-pasteable), API/CLI Reference, Common Pitfalls, and a Minimal Example. Keep it concise and avoid marketing fluff. Source:\n",
         "Practical README/API docs", PromptTargetMode::Chat},
        {"Coding & Engineering", "Exact One-Line Shell Command",
         "Return the exact single-line shell command for my OS to accomplish: ",
         "Single-line command (Shell Mode)", PromptTargetMode::Shell},

        // 3. Architecture & DevOps (7)
        {"Architecture & DevOps", "System Design Critique",
         "Critique the system design below as a principal architect. Look for single points of failure, scaling cliffs, data-consistency hazards, observability blind spots, and operational burdens. List the top 5 flaws and the smallest change that mitigates each. Design:\n",
         "SPOFs, scaling & consistency"},
        {"Architecture & DevOps", "Threat Model & Security Review",
         "Perform a practical threat model (STRIDE-style) on the feature below: assets, trust boundaries, attacker goals, top 5 realistic attack paths, and concrete mitigations ranked by impact vs effort. Feature:\n",
         "Trust boundaries + attack paths"},
        {"Architecture & DevOps", "Rollout Plan with Rollback",
         "Create a safe step-by-step migration/rollout plan for the change below, including: Pre-flight Checks, Feature Flags / Phased Rollout, Verification Signals, Explicit Rollback Trigger, Exact Rollback Steps, and Cleanup. Change:\n",
         "Zero-surprise deploy & rollback"},
        {"Architecture & DevOps", "Blameless Postmortem",
         "Draft a blameless incident postmortem from the raw timeline below using: Summary, Impact, Root Cause(s), Contributing Factors, Timeline, What Went Well, What Got Lucky, and Concrete Action Items (prevent/detect/mitigate). Timeline:\n",
         "Structured SRE postmortem"},
        {"Architecture & DevOps", "CI/CD Pipeline Audit",
         "Review the CI/CD workflow below for build speed, caching gaps, flaky tests, security risks (secrets, pinned actions, permissions), and unnecessary jobs. Suggest the highest-ROI improvements first. Workflow:\n",
         "Speed, caching & CI security"},
        {"Architecture & DevOps", "Database Schema & Index Review",
         "Review this database schema and common queries. Identify missing or redundant indexes, N+1 patterns, normalization tradeoffs, lock/migration risks, and data-integrity constraints (NOT NULL, FK, CHECK). Schema & Queries:\n",
         "Indexes, locks & query plans"},
        {"Architecture & DevOps", "Regex Builder + Test Cases",
         "Build a safe, readable regular expression for the requirement below (avoid catastrophic backtracking/ReDoS). Specify the flavor ([PCRE/ECMAScript/Python]), explain each token, and provide 5 matching + 5 non-matching edge-case test strings. Requirement:\n",
         "ReDoS-safe regex + test cases", PromptTargetMode::Chat},
        {"Architecture & DevOps", "Git Command Helper",
         "Return the exact single-line git command (safe, prefer non-destructive flags) to: ",
         "Single-line git command (Shell Mode)", PromptTargetMode::Shell},

        // 4. Learning & Deep Research (8)
        {"Learning & Deep Research", "Explain at 3 Depth Levels",
         "Explain [TOPIC] at 3 escalating levels: (1) Like I'm 12 using an everyday analogy, (2) Practical working knowledge for a smart adult/builder, (3) Deep technical nuance including edge cases and common misconceptions.\n",
         "Simple → Practical → Expert"},
        {"Learning & Deep Research", "Socratic Tutor (Quiz Me)",
         "Act as a patient Socratic tutor for [TOPIC]. Do NOT lecture or give full answers upfront. Ask me one diagnostic question at a time, wait for my reply, gently correct misconceptions, and gradually increase difficulty based on my answers.\n",
         "Interactive Q&A mastery"},
        {"Learning & Deep Research", "First-Principles Breakdown",
         "Break down [TOPIC] from first principles: (1) Strip away jargon and dogma, (2) Identify the irreducible facts/constraints, (3) Rebuild the solution logically from them, (4) Show where conventional wisdom gets it wrong.\n",
         "Irreducible truths → rebuild"},
        {"Learning & Deep Research", "Mental Model & Analogy Builder",
         "Give me 3 distinct mental models/analogies for understanding [TOPIC]. For each, state: (1) How the analogy maps cleanly, (2) Where the analogy breaks down (crucial so I don't form wrong intuitions).\n",
         "Analogies + where they break"},
        {"Learning & Deep Research", "7-Day Study Roadmap",
         "Design a realistic 7-day learning roadmap for [TOPIC] assuming [X HOURS/DAY] and starting level [BEGINNER/INTERMEDIATE]. Each day must have: One Core Concept, One Tiny Hands-On Exercise, One Self-Check Question. Avoid bloated resource lists.\n",
         "Focused daily hands-on plan"},
        {"Learning & Deep Research", "Steelman Both Sides",
         "Present the strongest, most intellectually honest arguments (steelman, never strawman) for BOTH sides of [DEBATE/CHOICE]. Highlight the core value tradeoff, what evidence would change each side's mind, and a balanced synthesis.\n",
         "Best arguments for both sides"},
        {"Learning & Deep Research", "Fact-Check & Assumptions",
         "Critically examine the claim/article below: (1) List verifiable factual claims separately from opinions, (2) Flag unstated assumptions or logical leaps, (3) Identify missing context or alternative explanations, (4) Suggest exact queries to verify key facts. Text:\n",
         "Separate facts, leaps & bias"},
        {"Learning & Deep Research", "Research Brief + Open Questions",
         "Create a structured research brief on [TOPIC]: What We Know Solidly, What Is Contested/Uncertain, Key Terms, Common Myths, Practical Implications, and the Top 5 Open Questions worth investigating next.\n",
         "Solid vs uncertain synthesis"},

        // 5. Productivity & Planning (8)
        {"Productivity & Planning", "Goal → Today's Next Steps",
         "I feel stuck or overwhelmed by this goal. Break it into: (1) The smallest possible 15-minute first step I can do right now, (2) Milestones for this week, (3) Things I can deliberately ignore for now. Goal:\n",
         "Cut overwhelm to 15-min action"},
        {"Productivity & Planning", "Weekly Review & Priority Reset",
         "Run a crisp weekly review from my dump below: (1) Wins to keep doing, (2) Drains/bottlenecks to cut or delegate, (3) Top 3 non-negotiable outcomes for next week, (4) One concrete adjustment to make next week easier. Dump:\n",
         "Wins, drains & top 3 outcomes"},
        {"Productivity & Planning", "Time-Boxed Meeting Agenda",
         "Turn the meeting goal below into a tight [30/45]-minute agenda with time boxes, owner per topic, required pre-read, explicit decisions needed, and a clear 'Does this even need a meeting?' check. Goal:\n",
         "Decision-focused agenda"},
        {"Productivity & Planning", "Transcript → Action Items Table",
         "Convert this meeting transcript/notes into: (1) 3-bullet summary, (2) Decisions made, (3) Markdown Action Items table (Task | Owner | Due Date | Blockers), (4) Unresolved questions. Transcript:\n",
         "Summary + decisions + action table"},
        {"Productivity & Planning", "Weighted Decision Matrix",
         "Help me decide between these options using a weighted decision matrix. Propose 5–6 criteria with weights totaling 100%, score each option 1–5 with brief justification, show weighted totals, and note the biggest sensitivity/risk. Options:\n",
         "Objective weighted scoring"},
        {"Productivity & Planning", "Pre-Mortem (Why It Fails)",
         "Imagine it is 6 months from now and this plan failed completely. Do a brutally honest pre-mortem: (1) List the 6 most likely reasons it failed, (2) Rank by likelihood × damage, (3) Give one early warning sign and preventive action for each. Plan:\n",
         "Find failure modes before launch"},
        {"Productivity & Planning", "Automate Repetitive Routine",
         "I keep doing the repetitive task below manually. Suggest 3 automation options from simplest to most powerful (e.g., shortcut/alias, script, scheduled job), comparing setup time, maintenance risk, and expected time saved. Task:\n",
         "3-tier automation options"},
        {"Productivity & Planning", "Foolproof Checklist Builder",
         "Create a concise, verifiable pre-flight checklist for [PROCESS/EVENT]. Group items chronologically, keep each item binary (done/not done), highlight high-stakes steps that must never be skipped, and keep it under 20 items.\n",
         "Binary, high-stakes checklist"},

        // 6. Data, Analysis & Career (7)
        {"Data, Analysis & Career", "Interpret Metrics & Outliers",
         "Analyze the numbers/metrics below: (1) Key trends and meaningful changes (ignore noise), (2) Outliers or anomalies, (3) Possible explanations (correlation ≠ causation), (4) What extra metric or slice I should check next. Data:\n",
         "Trends, anomalies & next cuts"},
        {"Data, Analysis & Career", "Raw Table → Insights",
         "Given the raw table below, give me: (1) 5 concrete insights backed by numbers, (2) Surprises or contradictions, (3) 3 follow-up questions worth asking the data owner. Table:\n",
         "Number-backed takeaways"},
        {"Data, Analysis & Career", "Tailor Resume Bullets",
         "Rewrite my resume bullets below to match the target role while staying 100% truthful (do NOT invent metrics). Use strong action verbs, impact-first phrasing (Action + Context + Result), and highlight keywords I'm genuinely missing. Bullets + Role:\n",
         "Truthful impact-first bullets"},
        {"Data, Analysis & Career", "Realistic Mock Interviewer",
         "Conduct a realistic [TECHNICAL/BEHAVIORAL] mock interview for [ROLE]. Ask ONE question at a time, wait for my answer, then give honest feedback (score 1–5, what landed, what was weak, and a stronger framing) before asking the next question.\n",
         "1-on-1 feedback interview"},
        {"Data, Analysis & Career", "Offer / Rate Negotiation",
         "Help me negotiate the offer/rate below calmly and professionally without risking goodwill. Give me: (1) Realistic leverage points, (2) Word-for-word email/call script, (3) Responses to 2 likely pushbacks. Situation:\n",
         "Calm scripts + pushback replies"},
        {"Data, Analysis & Career", "Job Description Gap Plan",
         "Analyze this job description and my background: (1) Top 5 must-have skills, (2) Exact gaps between my profile and the role, (3) Fastest credible proof/project to close each gap in 2–4 weeks, (4) Interview themes to prepare. JD + Background:\n",
         "Skills, gaps & 2-week proof"},
        {"Data, Analysis & Career", "Project Proposal / Pitch",
         "Turn the rough idea below into a concise 1-page proposal: Problem, Why Now, Proposed Approach, Scope (In vs Out), Key Risks & Mitigations, Success Metrics, and Effort Estimate. Idea:\n",
         "Crisp 1-page pitch"},

        // 7. Everyday Life & Personal (7)
        {"Everyday Life & Personal", "Meal Plan + Grocery List",
         "Create a realistic [5/7]-day meal plan for [X PEOPLE] matching constraints: [DIET/BUDGET/COOKING TIME]. Reuse ingredients across meals to cut waste, and output a single grocery list grouped by store aisle (Produce, Protein, Pantry, Dairy, Spices).\n",
         "Low-waste plan + aisle list"},
        {"Everyday Life & Personal", "Realistic Trip Itinerary",
         "Plan a [N]-day itinerary for [DESTINATION] with budget [RANGE] and style [RELAXED/PACKED/FOOD/NATURE]. Group stops geographically to avoid backtracking, include realistic transit buffers, rainy-day backups, and 1–2 local tips to avoid tourist traps.\n",
         "Geo-grouped, realistic pacing"},
        {"Everyday Life & Personal", "Compare Products (No Hype)",
         "Compare [PRODUCT A] vs [PRODUCT B] objectively for my use case ([USE CASE & BUDGET]): real-world pros/cons, hidden ownership costs (consumables, repairs, subscriptions), dealbreakers, and a blunt verdict on who should buy each.\n",
         "No-hype verdict + hidden costs"},
        {"Everyday Life & Personal", "Contract / Terms Red Flags",
         "Review the contract/terms text below in plain English (note: not legal advice). Highlight: (1) Automatic renewals/penalties, (2) Liability/IP/privacy clauses, (3) Unusually one-sided terms, (4) Exact questions to ask or negotiate before signing. Text:\n",
         "Plain-English red-flag scan"},
        {"Everyday Life & Personal", "Troubleshoot Home / Tech Issue",
         "Walk me through troubleshooting the problem below safely, starting from the easiest zero-cost checks before anything invasive. Ask 2–3 diagnostic questions if needed, and flag when it's safer to call a professional. Issue:\n",
         "Safe step-by-step diagnosis"},
        {"Everyday Life & Personal", "Formal Complaint / Refund Letter",
         "Draft a firm, polite, factual complaint/refund letter based on the details below. Cite dates, order/reference numbers, the exact remedy requested, a reasonable response deadline, and calm mention of next escalation steps if unresolved. Details:\n",
         "Firm, factual escalation letter"},
        {"Everyday Life & Personal", "Explain Legal / Medical Jargon",
         "Translate the text below into plain, calm everyday English (not professional legal/medical advice). Define technical terms, summarize what it actually means for me, and list 5 smart questions to ask my doctor/lawyer/advisor. Text:\n",
         "Plain language + smart questions"},

        // 8. Extraordinary & Meta-Prompts (7)
        {"Extraordinary & Meta-Prompts", "Devil's Advocate Stress Test",
         "Tear apart my idea below without being polite. Expose the weakest links, unrealistic assumptions, edge cases, and blind spots. Then tell me what would have to be true for this idea to succeed anyway. Idea:\n",
         "Brutal stress test + fix path"},
        {"Extraordinary & Meta-Prompts", "Upgrade My Rough Prompt",
         "Act as a prompt engineer. Rewrite my rough prompt below into a crystal-clear, high-signal prompt specifying role, context, constraints, output format, and quality bar. Also ask up to 3 questions that would make it even sharper. Rough prompt:\n",
         "Turn vague prompt into pro prompt"},
        {"Extraordinary & Meta-Prompts", "Hidden Assumptions Finder",
         "Identify every hidden or unstated assumption baked into my plan/question below. Categorize them as (1) Probably Safe, (2) Risky / Needs Testing, (3) Potentially Fatal, and give the cheapest test for each risky assumption. Plan:\n",
         "Expose blind spots & cheap tests"},
        {"Extraordinary & Meta-Prompts", "Inversion Thinking",
         "Apply inversion thinking to my goal: (1) First list 8 reliable ways to GUARANTEE total failure, (2) Convert each failure mode into a concrete anti-rule / guardrail, (3) Highlight the single habit that eliminates the most failure modes. Goal:\n",
         "Avoid failure → clear guardrails"},
        {"Extraordinary & Meta-Prompts", "Second-Order Consequences",
         "Analyze the first-, second-, and third-order consequences of the decision below over 1 week, 6 months, and 3 years. Explicitly look for perverse incentives, unintended side effects, and irreversible lock-in. Decision:\n",
         "1w / 6m / 3y ripple analysis"},
        {"Extraordinary & Meta-Prompts", "10 Non-Obvious Contrarian Ideas",
         "Give me 10 genuinely non-obvious, unconventional ideas for [PROBLEM/GOAL]. Skip cliché top-10 advice. For each idea, include: (1) The core insight, (2) Why most people miss it, (3) A tiny weekend experiment to test it.\n",
         "Skip clichés → testable bets"},
        {"Extraordinary & Meta-Prompts", "Concept → Pseudocode",
         "Explain [SYSTEM/PROCESS/CONCEPT] by translating it into crisp, readable pseudocode (with edge cases, loops, failure branches, and state invariants) plus a brief walkthrough of the trickiest line.\n",
         "Model anything as logic", PromptTargetMode::Code},
    };
    return kPrompts;
}

// ─── Pure C++ Public Utilities ────────────────────────────────────────────────
bool evaluateArithmetic(std::string_view expr, double& outValue, std::string& outError) {
    ExprParser parser(expr);
    return parser.parse(outValue, outError);
}

std::string base64Encode(std::string_view input) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i < input.size()) {
        uint32_t a = static_cast<unsigned char>(input[i++]);
        uint32_t b = (i < input.size()) ? static_cast<unsigned char>(input[i++]) : 0;
        uint32_t c = (i < input.size()) ? static_cast<unsigned char>(input[i++]) : 0;
        uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(kAlphabet[(triple >> 18) & 0x3F]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3F]);
        out.push_back(kAlphabet[(triple >> 6) & 0x3F]);
        out.push_back(kAlphabet[triple & 0x3F]);
    }
    const size_t mod = input.size() % 3;
    if (mod == 1) {
        out[out.size() - 1] = '=';
        out[out.size() - 2] = '=';
    } else if (mod == 2) {
        out[out.size() - 1] = '=';
    }
    return out;
}

bool base64Decode(std::string_view input, std::string& out) {
    out.clear();
    auto decVal = [](unsigned char c) noexcept -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
        if (c >= '0' && c <= '9') return 52 + (c - '0');
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };

    std::array<int, 4> buf{};
    int count = 0;
    for (unsigned char c : input) {
        if (std::isspace(c)) continue;
        if (c == '=') {
            if (count == 2) {
                out.push_back(static_cast<char>((buf[0] << 2) | (buf[1] >> 4)));
            } else if (count == 3) {
                out.push_back(static_cast<char>((buf[0] << 2) | (buf[1] >> 4)));
                out.push_back(static_cast<char>(((buf[1] & 0xF) << 4) | (buf[2] >> 2)));
            }
            return true;
        }
        int v = decVal(c);
        if (v < 0) {
            out.clear();
            return false;
        }
        buf[static_cast<size_t>(count++)] = v;
        if (count == 4) {
            out.push_back(static_cast<char>((buf[0] << 2) | (buf[1] >> 4)));
            out.push_back(static_cast<char>(((buf[1] & 0xF) << 4) | (buf[2] >> 2)));
            out.push_back(static_cast<char>(((buf[2] & 0x3) << 6) | buf[3]));
            count = 0;
        }
    }
    if (count == 2) {
        out.push_back(static_cast<char>((buf[0] << 2) | (buf[1] >> 4)));
    } else if (count == 3) {
        out.push_back(static_cast<char>((buf[0] << 2) | (buf[1] >> 4)));
        out.push_back(static_cast<char>(((buf[1] & 0xF) << 4) | (buf[2] >> 2)));
    } else if (count == 1) {
        out.clear();
        return false;
    }
    return true;
}

std::string generateUuidV4() {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    std::array<uint8_t, 16> bytes{};
    uint64_t hi = rng();
    uint64_t lo = rng();
    for (int i = 0; i < 8; ++i) {
        bytes[static_cast<size_t>(i)] = static_cast<uint8_t>((hi >> (i * 8)) & 0xFF);
        bytes[static_cast<size_t>(i + 8)] = static_cast<uint8_t>((lo >> (i * 8)) & 0xFF);
    }
    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40); // Version 4
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80); // Variant 10xx

    std::ostringstream ss;
    ss << std::hex << std::setfill('0');
    for (size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) ss << '-';
        ss << std::setw(2) << static_cast<int>(bytes[i]);
    }
    return ss.str();
}

std::filesystem::path normalizeUserPath(std::string_view raw) {
    std::string t = trim(raw);
    const std::string lower = toLowerAscii(t);
    for (std::string_view prep : {"in ", "of ", "for ", "at "}) {
        if (lower.starts_with(prep)) {
            t = trim(t.substr(prep.size()));
            break;
        }
    }
    if (t.size() >= 2 &&
        ((t.front() == '"' && t.back() == '"') || (t.front() == '\'' && t.back() == '\''))) {
        t = t.substr(1, t.size() - 2);
    }
    t = trim(t);
    if (t.empty() || t == "." || t == "here" || t == "this folder" || t == "current folder") {
        std::error_code ec;
        auto cwd = std::filesystem::current_path(ec);
        return ec ? std::filesystem::path(".") : cwd;
    }
    if (t == "~") {
        return platform::getHomeDirectory();
    }
    if (t.starts_with("~/") || t.starts_with("~\\")) {
        return platform::getHomeDirectory() / t.substr(2);
    }
    return std::filesystem::path(t);
}

namespace {
class Sha256Hasher {
public:
    void update(const uint8_t* data, size_t len) noexcept {
        totalBits_ += static_cast<uint64_t>(len) * 8ULL;
        for (size_t i = 0; i < len; ++i) {
            block_[blockLen_++] = data[i];
            if (blockLen_ == 64) {
                compressBlock(block_.data());
                blockLen_ = 0;
            }
        }
    }

    [[nodiscard]] std::string finalHex() {
        block_[blockLen_++] = 0x80u;
        if (blockLen_ > 56) {
            while (blockLen_ < 64) block_[blockLen_++] = 0x00u;
            compressBlock(block_.data());
            blockLen_ = 0;
        }
        while (blockLen_ < 56) block_[blockLen_++] = 0x00u;
        for (int i = 7; i >= 0; --i) {
            block_[blockLen_++] = static_cast<uint8_t>((totalBits_ >> (i * 8)) & 0xFFu);
        }
        compressBlock(block_.data());
        std::ostringstream ss;
        ss << std::hex << std::setfill('0');
        for (uint32_t word : h_) {
            ss << std::setw(8) << word;
        }
        return ss.str();
    }

private:
    void compressBlock(const uint8_t* chunk) noexcept {
        static constexpr uint32_t kK[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            size_t j = static_cast<size_t>(i * 4);
            w[i] = (static_cast<uint32_t>(chunk[j]) << 24) |
                   (static_cast<uint32_t>(chunk[j + 1]) << 16) |
                   (static_cast<uint32_t>(chunk[j + 2]) << 8) |
                   static_cast<uint32_t>(chunk[j + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        uint32_t e = h_[4], f = h_[5], g = h_[6], hh = h_[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
        h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += hh;
    }

    uint32_t h_[8]{
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    std::array<uint8_t, 64> block_{};
    size_t blockLen_{0};
    uint64_t totalBits_{0};
};
} // namespace

std::string computeSha256Hex(std::string_view data) {
    Sha256Hasher hasher;
    hasher.update(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    return hasher.finalHex();
}

bool computeFileSha256Hex(const std::filesystem::path& path,
                          std::string& outHex,
                          std::string& outError,
                          uint64_t maxBytes) {
    outHex.clear();
    outError.clear();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        outError = "Regular file not found: `" + path.string() + "`";
        return false;
    }
    const uint64_t sz = static_cast<uint64_t>(std::filesystem::file_size(path, ec));
    if (ec) {
        outError = "Cannot read file size: `" + path.string() + "`";
        return false;
    }
    if (sz > maxBytes) {
        outError = "File exceeds safety cap of " + formatBytesHuman(maxBytes) + ".";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        outError = "Cannot open file for reading: `" + path.string() + "`";
        return false;
    }
    Sha256Hasher hasher;
    std::array<char, 65536> buf{};
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto got = in.gcount();
        if (got > 0) {
            hasher.update(reinterpret_cast<const uint8_t*>(buf.data()), static_cast<size_t>(got));
        }
    }
    if (in.bad()) {
        outError = "I/O error while reading `" + path.string() + "`";
        return false;
    }
    outHex = hasher.finalHex();
    return true;
}

bool isValidHostname(std::string_view hostname) noexcept {
    if (hostname.empty() || hostname.size() > 253) return false;
    if (hostname.front() == '-' || hostname.back() == '-' || hostname.front() == '.') return false;
    for (unsigned char c : hostname) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool isAllowListedTool(std::string_view toolName) noexcept {
    static constexpr std::string_view kAllowed[] = {
        "cmake", "g++", "gcc", "clang", "python3", "node", "git", "rustc", "go"
    };
    const std::string lower = toLowerAscii(trim(toolName));
    for (std::string_view a : kAllowed) {
        if (lower == a) return true;
    }
    return false;
}

// ─── Matcher (Zero Side Effects) ──────────────────────────────────────────────
LocalMatch matchLocalQuery(std::string_view prompt, bool bypassExact) {
    LocalMatch none;
    if (bypassExact) return none;

    const std::string trimmed = trim(prompt);
    if (trimmed.empty()) return none;
    const std::string lower = toLowerAscii(trimmed);

    auto makeMatch = [&](LocalTaskId id, MatchKind kind, std::string arg = "") -> LocalMatch {
        LocalMatch m;
        m.kind = kind;
        m.taskId = id;
        m.argument = std::move(arg);
        if (const auto* spec = findLocalTaskSpec(id)) {
            m.label = std::string(spec->label);
            m.commandPreview = std::string(spec->commandPreview);
            if (id == LocalTaskId::GitBranches) {
                m.commandPreview = "argv-only: git -C \"" + normalizeUserPath(m.argument).string() + "\" branch -a";
            } else if (id == LocalTaskId::GitLog) {
                m.commandPreview = "argv-only: git -C \"" + normalizeUserPath(m.argument).string() + "\" log -10 --oneline --decorate";
            } else if (id == LocalTaskId::GitSummary) {
                m.commandPreview = "argv-only: git -C \"" + normalizeUserPath(m.argument).string() + "\" rev-parse / status --short / log -1 --oneline";
            } else if (id == LocalTaskId::DiskSpace) {
                m.commandPreview = "Native C++: std::filesystem::space(\"" + normalizeUserPath(m.argument).string() + "\")";
            } else if (id == LocalTaskId::FolderSummary || id == LocalTaskId::LargestFiles ||
                       id == LocalTaskId::ProjectStats || id == LocalTaskId::RecentFiles) {
                m.commandPreview = "Native C++: std::filesystem scan \"" + normalizeUserPath(m.argument).string() + "\" (max 5,000 entries)";
            } else if (id == LocalTaskId::FileInfo && !m.argument.empty()) {
                m.commandPreview = "Native C++: std::filesystem metadata \"" + normalizeUserPath(m.argument).string() + "\"";
            } else if (id == LocalTaskId::FileSha256 && !m.argument.empty()) {
                m.commandPreview = "Native C++: streaming SHA-256 \"" + normalizeUserPath(m.argument).string() + "\"";
            }
        }
        return m;
    };

    // Explicit command-style prefixes bypass suppression safely
    if (lower.starts_with("base64 encode:") || lower.starts_with("base64 encode ")) {
        std::string arg = lower.starts_with("base64 encode:")
            ? trim(trimmed.substr(14)) : trim(trimmed.substr(14));
        return makeMatch(LocalTaskId::Base64Encode, MatchKind::Exact, std::move(arg));
    }
    if (lower.starts_with("base64 decode:") || lower.starts_with("base64 decode ")) {
        std::string arg = trim(trimmed.substr(14));
        return makeMatch(LocalTaskId::Base64Decode, MatchKind::Exact, std::move(arg));
    }
    if (lower.starts_with("url encode:") || lower.starts_with("url encode ")) {
        return makeMatch(LocalTaskId::UrlEncode, MatchKind::Exact, trim(trimmed.substr(11)));
    }
    if (lower.starts_with("url decode:") || lower.starts_with("url decode ")) {
        return makeMatch(LocalTaskId::UrlDecode, MatchKind::Exact, trim(trimmed.substr(11)));
    }
    if (lower.starts_with("compare hash:") || lower.starts_with("compare hash ")) {
        return makeMatch(LocalTaskId::CompareHash, MatchKind::Exact, trim(trimmed.substr(13)));
    }
    if (lower.starts_with("days between ")) {
        return makeMatch(LocalTaskId::DateDiff, MatchKind::Exact, trim(trimmed.substr(13)));
    }
    if (lower.starts_with("sha256:") || lower.starts_with("sha256 ")) {
        return makeMatch(LocalTaskId::Sha256Hash, MatchKind::Exact, trim(trimmed.substr(7)));
    }
    if (lower.starts_with("format json:") || lower.starts_with("validate json:") || lower.starts_with("pretty json:")) {
        size_t colon = trimmed.find(':');
        return makeMatch(LocalTaskId::FormatJson, MatchKind::Exact, trim(trimmed.substr(colon + 1)));
    }
    if (lower.starts_with("word count:") || lower.starts_with("text stats:")) {
        size_t colon = trimmed.find(':');
        return makeMatch(LocalTaskId::TextStats, MatchKind::Exact, trim(trimmed.substr(colon + 1)));
    }
    if (lower.starts_with("calc ") || lower.starts_with("calculate ") || lower.starts_with("math ")) {
        size_t sp = trimmed.find(' ');
        return makeMatch(LocalTaskId::Calculate, MatchKind::Exact, trim(trimmed.substr(sp + 1)));
    }
    if (lower == "dns servers" || lower == "nameservers" || lower == "configured dns servers") {
        return makeMatch(LocalTaskId::DnsServers, MatchKind::Exact);
    }
    if (lower.starts_with("dns lookup ") || lower.starts_with("dns ") || lower.starts_with("nslookup ")) {
        const size_t sp = trimmed.rfind(' ');
        return makeMatch(LocalTaskId::DnsLookup, MatchKind::Exact, trim(trimmed.substr(sp + 1)));
    }
    if (lower.starts_with("tool version:") || lower.starts_with("check tool ")) {
        const size_t pos = lower.starts_with("tool version:") ? 13 : 11;
        return makeMatch(LocalTaskId::ToolVersions, MatchKind::Exact, trim(trimmed.substr(pos)));
    }

    // Suppress natural-language matches when user clearly wants explanation/code generation
    if (hasCodeOrExplainIntent(lower)) {
        return none;
    }

    // World clock
    if (containsWord(lower, "world clock") || containsWord(lower, "world time")) {
        return makeMatch(LocalTaskId::WorldClock, MatchKind::Exact);
    }

    // UUID
    if (containsWord(lower, "uuid") &&
        (containsWord(lower, "generate") || containsWord(lower, "new") || containsWord(lower, "random") || lower == "uuid" || lower == "uuid v4")) {
        return makeMatch(LocalTaskId::GenerateUuid, MatchKind::Exact);
    }

    // Unix timestamp
    if (containsWord(lower, "unix timestamp") || containsWord(lower, "epoch time") || lower.starts_with("epoch ") || lower == "epoch") {
        std::string arg;
        if (lower.starts_with("epoch ")) arg = trim(trimmed.substr(6));
        else if (lower.find("unix timestamp ") != std::string::npos) arg = extractAfterPrefix(trimmed, lower, "unix timestamp ");
        return makeMatch(LocalTaskId::UnixTimestamp, MatchKind::Exact, std::move(arg));
    }

    // Days until
    if (lower.starts_with("days until ") || lower.find("days until ") != std::string::npos) {
        std::string arg = extractAfterPrefix(trimmed, lower, "days until ");
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::DaysUntilDate, kind, std::move(arg));
    }

    // Base conversion (e.g., "0xff to dec", "255 to hex", "0b1010 in dec")
    if ((lower.starts_with("0x") || lower.starts_with("0b") || lower.starts_with("0o") ||
         std::isdigit(static_cast<unsigned char>(lower[0]))) &&
        (containsWord(lower, "to") || containsWord(lower, "in")) &&
        (containsWord(lower, "hex") || containsWord(lower, "dec") || containsWord(lower, "decimal") ||
         containsWord(lower, "bin") || containsWord(lower, "binary") || containsWord(lower, "oct") || containsWord(lower, "octal"))) {
        return makeMatch(LocalTaskId::ConvertBase, MatchKind::Exact, trimmed);
    }

    // Unit conversion (e.g., "10 gb to mb", "100 km to mi", "37 c to f")
    if (std::isdigit(static_cast<unsigned char>(lower[0])) &&
        (containsWord(lower, "to") || containsWord(lower, "in")) &&
        (containsWord(lower, "gb") || containsWord(lower, "mb") || containsWord(lower, "kb") ||
         containsWord(lower, "tb") || containsWord(lower, "gib") || containsWord(lower, "mib") ||
         containsWord(lower, "kib") || containsWord(lower, "km") || containsWord(lower, "mi") ||
         containsWord(lower, "miles") || containsWord(lower, "kilometers") ||
         containsWord(lower, "kg") || containsWord(lower, "lb") || containsWord(lower, "lbs") ||
         containsWord(lower, "celsius") || containsWord(lower, "fahrenheit") ||
         lower.find(" c to f") != std::string::npos || lower.find(" f to c") != std::string::npos ||
         lower.find(" c in f") != std::string::npos || lower.find(" f in c") != std::string::npos)) {
        return makeMatch(LocalTaskId::ConvertUnits, MatchKind::Exact, trimmed);
    }

    // Current date / time
    const bool asksTime =
        containsWord(lower, "current time") || containsWord(lower, "time now") ||
        containsWord(lower, "what time is it") || containsWord(lower, "what's the time") ||
        containsWord(lower, "whats the time") || lower == "time" || lower == "now" ||
        containsWord(lower, "current date") || containsWord(lower, "date today") ||
        containsWord(lower, "today's date") || containsWord(lower, "todays date") ||
        containsWord(lower, "what date is it") || containsWord(lower, "what day is today") ||
        containsWord(lower, "what is today") || containsWord(lower, "datetime now") ||
        containsWord(lower, "current datetime") || lower == "date" || lower == "datetime";
    if (asksTime) {
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::CurrentTimeDate, kind);
    }

    // Phase 2: Read-only System & Hardware snapshots
    if (containsWord(lower, "ram usage") || containsWord(lower, "memory usage") ||
        containsWord(lower, "free ram") || containsWord(lower, "how much ram") ||
        containsWord(lower, "my ram") || containsWord(lower, "swap usage") ||
        containsWord(lower, "free memory") || lower == "ram" || lower == "memory") {
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::RamUsage, kind);
    }
    if (containsWord(lower, "cpu info") || containsWord(lower, "cpu usage") ||
        containsWord(lower, "cpu load") || containsWord(lower, "cpu cores") ||
        containsWord(lower, "how many cores") || containsWord(lower, "load average") ||
        containsWord(lower, "my cpu") || lower == "cpu" || lower == "processor") {
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::CpuInfo, kind);
    }
    if (lower.starts_with("file sha256 ") || lower.starts_with("file sha256:")) {
        const size_t pos = lower.starts_with("file sha256:") ? 12 : 12;
        return makeMatch(LocalTaskId::FileSha256, MatchKind::Exact, trim(trimmed.substr(pos)));
    }
    if (lower.starts_with("file info ") || lower.starts_with("file info:")) {
        return makeMatch(LocalTaskId::FileInfo, MatchKind::Exact, trim(trimmed.substr(10)));
    }
    if (lower.starts_with("disk space ") || lower.starts_with("free disk ")) {
        const size_t pos = lower.starts_with("disk space ") ? 11 : 10;
        return makeMatch(LocalTaskId::DiskSpace, MatchKind::Exact, trim(trimmed.substr(pos)));
    }
    if (lower.starts_with("folder summary ") || lower.starts_with("directory summary ") || lower.starts_with("folder size ")) {
        const size_t sp = lower.starts_with("directory summary ") ? 18 : (lower.starts_with("folder summary ") ? 15 : 12);
        return makeMatch(LocalTaskId::FolderSummary, MatchKind::Exact, trim(trimmed.substr(sp)));
    }
    if (lower.starts_with("largest files ") || lower.starts_with("biggest files ")) {
        return makeMatch(LocalTaskId::LargestFiles, MatchKind::Exact, trim(trimmed.substr(14)));
    }
    if (lower.starts_with("project stats ") || lower.starts_with("file stats ")) {
        const size_t sp = lower.starts_with("project stats ") ? 14 : 11;
        return makeMatch(LocalTaskId::ProjectStats, MatchKind::Exact, trim(trimmed.substr(sp)));
    }
    if (lower.starts_with("recent files ") || lower.starts_with("recently modified ")) {
        const size_t sp = lower.starts_with("recent files ") ? 13 : 18;
        return makeMatch(LocalTaskId::RecentFiles, MatchKind::Exact, trim(trimmed.substr(sp)));
    }
    if (lower.starts_with("git branches ") || lower.starts_with("git branch ")) {
        const size_t sp = lower.starts_with("git branches ") ? 13 : 11;
        return makeMatch(LocalTaskId::GitBranches, MatchKind::Exact, trim(trimmed.substr(sp)));
    }
    if (lower.starts_with("git log ") || lower.starts_with("recent commits ")) {
        const size_t sp = lower.starts_with("git log ") ? 8 : 15;
        return makeMatch(LocalTaskId::GitLog, MatchKind::Exact, trim(trimmed.substr(sp)));
    }
    if (lower.starts_with("git status ") || lower.starts_with("git summary ")) {
        const size_t sp = lower.starts_with("git status ") ? 11 : 12;
        return makeMatch(LocalTaskId::GitSummary, MatchKind::Exact, trim(trimmed.substr(sp)));
    }

    if (containsWord(lower, "recent files") || containsWord(lower, "recently modified")) {
        return makeMatch(LocalTaskId::RecentFiles, MatchKind::Exact);
    }
    if (containsWord(lower, "disk space") || containsWord(lower, "free disk") ||
        containsWord(lower, "disk usage") || containsWord(lower, "storage left") ||
        containsWord(lower, "how much disk") || containsWord(lower, "free space") ||
        containsWord(lower, "my disk") || lower == "disk" || lower == "storage") {
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::DiskSpace, kind);
    }
    if (containsWord(lower, "uptime") || containsWord(lower, "os info") ||
        containsWord(lower, "system info") || containsWord(lower, "os version") ||
        containsWord(lower, "kernel version") || containsWord(lower, "what os") ||
        containsWord(lower, "system uptime") || containsWord(lower, "os uptime")) {
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::OsUptime, kind);
    }
    if (containsWord(lower, "battery")) {
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::BatteryStatus, kind);
    }
    if (containsWord(lower, "cpu temp") || containsWord(lower, "cpu temperature") ||
        containsWord(lower, "system temp") || containsWord(lower, "system temperature") ||
        containsWord(lower, "thermal") || containsWord(lower, "overheating") ||
        lower == "temperature" || lower == "temperatures" || lower == "temps") {
        MatchKind kind = hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact;
        return makeMatch(LocalTaskId::Temperatures, kind);
    }

    // Phase 3: Network, Developer, Files & Process tasks
    if (containsWord(lower, "local ip") || containsWord(lower, "my ip") ||
        containsWord(lower, "ip address") || containsWord(lower, "lan ip") || lower == "ip") {
        return makeMatch(LocalTaskId::LocalIp, hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact);
    }
    if (containsWord(lower, "am i online") || containsWord(lower, "internet check") ||
        containsWord(lower, "check internet") || containsWord(lower, "online check") ||
        containsWord(lower, "check connectivity")) {
        return makeMatch(LocalTaskId::OnlineCheck, hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact);
    }
    if (containsWord(lower, "listening ports") || containsWord(lower, "open ports") ||
        containsWord(lower, "active ports") || lower == "ports") {
        return makeMatch(LocalTaskId::ListeningPorts, MatchKind::Exact);
    }
    if (containsWord(lower, "top processes") || containsWord(lower, "running processes") ||
        containsWord(lower, "heavy processes") || containsWord(lower, "top 5 processes")) {
        return makeMatch(LocalTaskId::TopProcesses, hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact);
    }
    if (containsWord(lower, "folder summary") || containsWord(lower, "directory summary") ||
        containsWord(lower, "dir summary") || containsWord(lower, "folder size")) {
        std::string arg;
        if (lower.starts_with("folder summary ")) arg = trim(trimmed.substr(15));
        return makeMatch(LocalTaskId::FolderSummary, MatchKind::Exact, std::move(arg));
    }
    if (containsWord(lower, "largest files") || containsWord(lower, "biggest files")) {
        std::string arg;
        if (lower.starts_with("largest files ")) arg = trim(trimmed.substr(14));
        return makeMatch(LocalTaskId::LargestFiles, MatchKind::Exact, std::move(arg));
    }
    if (containsWord(lower, "project stats") || containsWord(lower, "file stats") ||
        containsWord(lower, "code stats") || containsWord(lower, "extension counts")) {
        std::string arg;
        if (lower.starts_with("project stats ")) arg = trim(trimmed.substr(14));
        return makeMatch(LocalTaskId::ProjectStats, MatchKind::Exact, std::move(arg));
    }
    if (containsWord(lower, "tool versions") || containsWord(lower, "dev tools") ||
        containsWord(lower, "compiler versions")) {
        return makeMatch(LocalTaskId::ToolVersions, MatchKind::Exact);
    }
    if (lower == "cmake version" || lower == "gcc version" || lower == "g++ version" ||
        lower == "clang version" || lower == "python3 version" || lower == "node version" ||
        lower == "git version" || lower == "rustc version" || lower == "go version") {
        const size_t sp = lower.find(' ');
        return makeMatch(LocalTaskId::ToolVersions, MatchKind::Exact, lower.substr(0, sp));
    }
    if (containsWord(lower, "git summary") || containsWord(lower, "git status") ||
        containsWord(lower, "git branch") || containsWord(lower, "last git commit")) {
        if (containsWord(lower, "git branches")) return makeMatch(LocalTaskId::GitBranches, MatchKind::Exact);
        return makeMatch(LocalTaskId::GitSummary, MatchKind::Exact);
    }

    // Phase 5: GPU/VRAM, Tiered System Details & Extras
    if (containsWord(lower, "system details full") || containsWord(lower, "full system info") ||
        containsWord(lower, "full specs") || containsWord(lower, "sysinfo full")) {
        return makeMatch(LocalTaskId::SystemDetailsFull, MatchKind::Exact);
    }
    if (containsWord(lower, "system details medium") || containsWord(lower, "medium system info") ||
        containsWord(lower, "sysinfo medium")) {
        return makeMatch(LocalTaskId::SystemDetailsMedium, MatchKind::Exact);
    }
    if (containsWord(lower, "system details small") || containsWord(lower, "system details") ||
        containsWord(lower, "sysinfo") || lower == "specs" || lower == "pc specs") {
        return makeMatch(LocalTaskId::SystemDetailsSmall, MatchKind::Exact);
    }
    if (containsWord(lower, "gpu info") || containsWord(lower, "gpu") ||
        containsWord(lower, "vram") || containsWord(lower, "graphics card") ||
        containsWord(lower, "video card") || containsWord(lower, "graphics info")) {
        return makeMatch(LocalTaskId::GpuInfo, hasMixedQuestionTail(lower) ? MatchKind::ContextOnly : MatchKind::Exact);
    }
    if (containsWord(lower, "all drives") || containsWord(lower, "all disks") ||
        containsWord(lower, "mounted drives") || containsWord(lower, "mounted disks")) {
        return makeMatch(LocalTaskId::AllDisks, MatchKind::Exact);
    }
    if (containsWord(lower, "top ram processes") || containsWord(lower, "top memory processes") ||
        containsWord(lower, "highest memory processes")) {
        return makeMatch(LocalTaskId::TopRamProcesses, MatchKind::Exact);
    }
    if (containsWord(lower, "host info") || containsWord(lower, "hostname") ||
        lower == "whoami" || containsWord(lower, "who am i")) {
        return makeMatch(LocalTaskId::HostUserInfo, MatchKind::Exact);
    }
    if (containsWord(lower, "pc health") || containsWord(lower, "system health")) {
        return makeMatch(LocalTaskId::PcHealth, MatchKind::Exact);
    }
    if (containsWord(lower, "active connections") || containsWord(lower, "established connections")) {
        return makeMatch(LocalTaskId::ActiveConnections, MatchKind::Exact);
    }
    if (containsWord(lower, "dns servers") || containsWord(lower, "nameservers")) {
        return makeMatch(LocalTaskId::DnsServers, MatchKind::Exact);
    }
    if (containsWord(lower, "git log") || containsWord(lower, "recent commits")) {
        return makeMatch(LocalTaskId::GitLog, MatchKind::Exact);
    }
    if (containsWord(lower, "git branches")) {
        return makeMatch(LocalTaskId::GitBranches, MatchKind::Exact);
    }
    if (containsWord(lower, "list installed desktop applications") ||
        containsWord(lower, "list installed apps") ||
        containsWord(lower, "installed desktop apps") ||
        containsWord(lower, "installed apps") ||
        containsWord(lower, "installed applications") ||
        containsWord(lower, "what apps are installed") ||
        lower == "my apps") {
        return makeMatch(LocalTaskId::InstalledApps, MatchKind::Exact);
    }
    if (lower.starts_with("generate password") || lower == "password" || lower == "random password") {
        std::string arg;
        if (lower.starts_with("generate password ")) arg = trim(trimmed.substr(18));
        return makeMatch(LocalTaskId::GeneratePassword, MatchKind::Exact, std::move(arg));
    }

    return none;
}

// ─── Execution Dispatcher ─────────────────────────────────────────────────────
LocalQueryResult executeLocalTask(const LocalMatch& match) {
    switch (match.taskId) {
        case LocalTaskId::CurrentTimeDate: return handleCurrentTimeDate();
        case LocalTaskId::WorldClock:      return handleWorldClock();
        case LocalTaskId::UnixTimestamp:   return handleUnixTimestamp(match.argument);
        case LocalTaskId::DaysUntilDate:   return handleDaysUntil(match.argument);
        case LocalTaskId::Calculate:       return handleCalculate(match.argument);
        case LocalTaskId::ConvertBase:     return handleConvertBase(match.argument);
        case LocalTaskId::ConvertUnits:    return handleConvertUnits(match.argument);
        case LocalTaskId::TextStats:       return handleTextStats(match.argument);
        case LocalTaskId::Base64Encode: {
            std::string enc = base64Encode(match.argument);
            return {true, "**Base64 Encoded:**\n```\n" + enc + "\n```",
                    "Native C++: RFC 4648 Base64 encoder", enc};
        }
        case LocalTaskId::Base64Decode: {
            std::string dec;
            if (!base64Decode(match.argument, dec)) {
                return {false, "Invalid Base64 input.", "Native C++: RFC 4648 Base64 decoder", ""};
            }
            return {true, "**Base64 Decoded:**\n```\n" + dec + "\n```",
                    "Native C++: RFC 4648 Base64 decoder", dec};
        }
        case LocalTaskId::GenerateUuid: {
            std::string id = generateUuidV4();
            return {true, "**UUID v4:** `" + id + "`",
                    "Native C++: std::random_device + mt19937_64", id};
        }
        case LocalTaskId::FormatJson: return handleFormatJson(match.argument);
        case LocalTaskId::Sha256Hash: {
            std::string hash = computeSha256Hex(match.argument);
            return {true, "**SHA-256:** `" + hash + "`",
                    "Native C++: FIPS 180-4 SHA-256", hash};
        }
        case LocalTaskId::RamUsage:       return handleRamUsage();
        case LocalTaskId::CpuInfo:        return handleCpuInfo();
        case LocalTaskId::DiskSpace:      return handleDiskSpace(match.argument);
        case LocalTaskId::OsUptime:       return handleOsUptime();
        case LocalTaskId::BatteryStatus:  return handleBatteryStatus();
        case LocalTaskId::Temperatures:   return handleTemperatures();
        case LocalTaskId::LocalIp:        return handleLocalIp();
        case LocalTaskId::DnsLookup:      return handleDnsLookup(match.argument);
        case LocalTaskId::OnlineCheck:    return handleOnlineCheck();
        case LocalTaskId::ListeningPorts: return handleListeningPorts();
        case LocalTaskId::FolderSummary:  return handleFolderSummary(match.argument);
        case LocalTaskId::LargestFiles:   return handleLargestFiles(match.argument);
        case LocalTaskId::ProjectStats:   return handleProjectStats(match.argument);
        case LocalTaskId::RecentFiles:    return handleRecentFiles(match.argument);
        case LocalTaskId::FileInfo:       return handleFileInfo(match.argument);
        case LocalTaskId::FileSha256:     return handleFileSha256(match.argument);
        case LocalTaskId::ToolVersions:   return handleToolVersions(match.argument);
        case LocalTaskId::GitSummary:          return handleGitSummary(match.argument);
        case LocalTaskId::TopProcesses:        return handleTopProcesses();
        case LocalTaskId::TopRamProcesses:     return handleTopRamProcesses();
        case LocalTaskId::GpuInfo:             return handleGpuInfo();
        case LocalTaskId::SystemDetailsSmall:  return handleSystemDetails(1);
        case LocalTaskId::SystemDetailsMedium: return handleSystemDetails(2);
        case LocalTaskId::SystemDetailsFull:   return handleSystemDetails(3);
        case LocalTaskId::AllDisks:            return handleAllDisks();
        case LocalTaskId::HostUserInfo:        return handleHostUserInfo();
        case LocalTaskId::PcHealth:            return handlePcHealth();
        case LocalTaskId::ActiveConnections:   return handleActiveConnections();
        case LocalTaskId::DnsServers:          return handleDnsServers();
        case LocalTaskId::GitLog:              return handleGitLog(match.argument);
        case LocalTaskId::GitBranches:         return handleGitBranches(match.argument);
        case LocalTaskId::DateDiff:            return handleDateDiff(match.argument);
        case LocalTaskId::UrlEncode: {
            std::string enc = utils::urlEncode(match.argument);
            return {true, "**URL Encoded:**\n```\n" + enc + "\n```", "Native C++: RFC 3986 percent-encoding", enc};
        }
        case LocalTaskId::UrlDecode: {
            std::string dec = utils::urlDecode(match.argument);
            return {true, "**URL Decoded:**\n```\n" + dec + "\n```", "Native C++: RFC 3986 percent-decoding", dec};
        }
        case LocalTaskId::GeneratePassword:    return handleGeneratePassword(match.argument);
        case LocalTaskId::CompareHash:         return handleCompareHash(match.argument);
        case LocalTaskId::InstalledApps:       return handleInstalledApps();
        default:
            return {false, "Local task is not implemented in this phase.", "", ""};
    }
}

} // namespace ulwai::local
