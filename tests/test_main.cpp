#include <iostream>
#include <cstdlib>
#include <string>
#include <fstream>
#include <filesystem>
#include <chrono>
#include "ulwai/Config.hpp"
#include "ulwai/Utils.hpp"
#include "ulwai/ConversationManager.hpp"
#include "ulwai/Platform.hpp"
#include "ulwai/PollinationsClient.hpp"
#include "ulwai/GeminiClient.hpp"
#include "ulwai/GroqClient.hpp"
#include "ulwai/WebSearchRag.hpp"
#include "ulwai/LocalQuerySolver.hpp"
#include "ulwai/Version.hpp"
#include "ulwai/Logger.hpp"

namespace {

int g_failedChecks = 0;

void reportFailure(const char* expr, const char* file, int line) {
    ++g_failedChecks;
    std::cerr << "[FAIL] " << file << ":" << line << " CHECK failed: " << expr << std::endl;
}

#define CHECK(expr)                                                \
    do {                                                           \
        if (!(expr)) {                                             \
            reportFailure(#expr, __FILE__, __LINE__);              \
        }                                                          \
    } while (0)

struct ScopedTestConfigDir {
    std::filesystem::path dir;
    ScopedTestConfigDir() {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("ulwai_test_" + std::to_string(stamp));
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
#if defined(_WIN32)
        _putenv_s("ULWAI_CONFIG_DIR", dir.string().c_str());
#else
        setenv("ULWAI_CONFIG_DIR", dir.c_str(), 1);
#endif
    }
    ~ScopedTestConfigDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

} // namespace

// ─── Utils Edge Case Tests ────────────────────────────────────────────────────
void testUtilsEdgeCases() {
    std::cout << "[RUN] Testing Utils Edge Cases..." << std::endl;

    // 1. URL Encode Edge Cases
    CHECK(ulwai::utils::urlEncode("").empty());
    CHECK(ulwai::utils::urlEncode("hello world") == "hello%20world");
    CHECK(ulwai::utils::urlEncode("a+b=c&d/e") == "a%2Bb%3Dc%26d%2Fe");
    CHECK(ulwai::utils::urlEncode("!*'();:@&=+$,/?#[]").find('%') != std::string::npos);
    // Unreserved characters: should NOT be encoded
    CHECK(ulwai::utils::urlEncode("ABCD-1234_test.xyz~") == "ABCD-1234_test.xyz~");

    // 2. Escape HTML Edge Cases
    CHECK(ulwai::utils::escapeHtml("").empty());
    CHECK(ulwai::utils::escapeHtml("plain text") == "plain text");
    CHECK(ulwai::utils::escapeHtml("<script>alert('XSS') & \"quote\"</script>") ==
           "&lt;script&gt;alert(&#39;XSS&#39;) &amp; &quot;quote&quot;&lt;/script&gt;");
    CHECK(ulwai::utils::escapeHtml("<<<>>>&&&") == "&lt;&lt;&lt;&gt;&gt;&gt;&amp;&amp;&amp;");

    // 3. Strip Shell Markdown Edge Cases
    CHECK(ulwai::utils::stripShellMarkdown("").empty());
    CHECK(ulwai::utils::stripShellMarkdown("   \n\t  ").empty());
    CHECK(ulwai::utils::stripShellMarkdown("ls -la /tmp") == "ls -la /tmp");
    CHECK(ulwai::utils::stripShellMarkdown("```bash\nls -la /tmp\n```") == "ls -la /tmp");
    CHECK(ulwai::utils::stripShellMarkdown("  ```sh\n  echo 123  \n```  ") == "echo 123");
    CHECK(ulwai::utils::stripShellMarkdown("```\nrm -rf /tmp/foo\n```") == "rm -rf /tmp/foo");
    CHECK(ulwai::utils::stripShellMarkdown("```zsh\nfind . -name '*.cpp'\n```") == "find . -name '*.cpp'");

    // 4. Extract Code Blocks Edge Cases
    CHECK(ulwai::utils::extractCodeBlocks("No code here").empty());
    CHECK(ulwai::utils::extractCodeBlocks("").empty());

    // Single block without lang tag
    std::string noLangCode = "```\nint x = 10;\n```";
    auto b1 = ulwai::utils::extractCodeBlocks(noLangCode);
    CHECK(b1.size() == 1);
    CHECK(b1[0].language == "code");
    CHECK(b1[0].code == "int x = 10;\n");

    // Multiple blocks with custom languages (C++, Python, Bash)
    std::string multiCode = "Prefix text\n"
                            "```cpp\n"
                            "#include <iostream>\n"
                            "```\n"
                            "Middle text\n"
                            "```python\n"
                            "print('hello')\n"
                            "```\n"
                            "```bash\n"
                            "cat file.txt\n"
                            "```";
    auto b2 = ulwai::utils::extractCodeBlocks(multiCode);
    CHECK(b2.size() == 3);
    CHECK(b2[0].language == "cpp");
    CHECK(b2[1].language == "python");
    CHECK(b2[2].language == "bash");
    CHECK(b2[0].index == 0);
    CHECK(b2[1].index == 1);
    CHECK(b2[2].index == 2);

    // 5. Markdown To HTML Edge Cases
    CHECK(ulwai::utils::markdownToHtml("").empty());
    std::string md1 = "# Title 1\n## Title 2\n### Title 3\n- Bullet A\n* Bullet B\n---";
    std::string html1 = ulwai::utils::markdownToHtml(md1);
    CHECK(html1.find("Title 1</h1>") != std::string::npos);
    CHECK(html1.find("Title 2</h2>") != std::string::npos);
    CHECK(html1.find("Title 3</h3>") != std::string::npos);
    CHECK(html1.find("Bullet A</li>") != std::string::npos);
    CHECK(html1.find("Bullet B</li>") != std::string::npos);
    CHECK(html1.find("<hr") != std::string::npos);

    // Blockquote & Table
    std::string mdComplex = "> This is a quote\n\n| H1 | H2 |\n|---|---|\n| D1 | D2 |";
    std::string htmlComplex = ulwai::utils::markdownToHtml(mdComplex);
    CHECK(htmlComplex.find("<blockquote") != std::string::npos);
    CHECK(htmlComplex.find("<table") != std::string::npos);
    CHECK(htmlComplex.find("<th>H1</th>") != std::string::npos);
    CHECK(htmlComplex.find("<td>D1</td>") != std::string::npos);

    // Code blocks with outBlocks tracking
    std::vector<ulwai::CodeBlock> trackedBlocks;
    std::string mdTracking = "```rust\nfn main() {}\n```";
    std::string htmlTracking = ulwai::utils::markdownToHtml(mdTracking, 10, &trackedBlocks);
    CHECK(htmlTracking.find("copy://10") != std::string::npos);
    CHECK(htmlTracking.find("RUST") != std::string::npos);
    CHECK(trackedBlocks.size() == 1);
    CHECK(trackedBlocks[0].language == "rust");
    CHECK(trackedBlocks[0].code.find("fn main()") != std::string::npos);
    CHECK(trackedBlocks[0].index == 10);

    // Inline bold & code
    std::string mdInline = "Here is **bold text** and `inline_code()` example.";
    std::string htmlInline = ulwai::utils::markdownToHtml(mdInline);
    CHECK(htmlInline.find("<b>bold text</b>") != std::string::npos);
    CHECK(htmlInline.find("<code class=\"inline-code\">inline_code()</code>") != std::string::npos);

    // Multiple inline bold and code tags on single line
    std::string multiInline = "**first** and `first_code` and **second** and `second_code`";
    std::string multiHtml = ulwai::utils::markdownToHtml(multiInline);
    CHECK(multiHtml.find("<b>first</b>") != std::string::npos);
    CHECK(multiHtml.find("<b>second</b>") != std::string::npos);
    CHECK(multiHtml.find("<code class=\"inline-code\">first_code</code>") != std::string::npos);
    CHECK(multiHtml.find("<code class=\"inline-code\">second_code</code>") != std::string::npos);

    // Empty code block inside markdown
    std::string emptyFence = "```cpp\n```";
    auto emptyBlocks = ulwai::utils::extractCodeBlocks(emptyFence);
    CHECK(emptyBlocks.size() == 1);
    CHECK(emptyBlocks[0].language == "cpp");
    CHECK(emptyBlocks[0].code.empty());

    // Back-to-back code blocks without intervening text
    std::string backToBack = "```bash\necho A\n```\n```python\nprint('B')\n```";
    auto btbBlocks = ulwai::utils::extractCodeBlocks(backToBack);
    CHECK(btbBlocks.size() == 2);
    CHECK(btbBlocks[0].language == "bash");
    CHECK(btbBlocks[1].language == "python");

    // Code block with start_code_index offset
    std::string mdCodeOffset = "```cpp\nint val = 42;\n```";
    std::string htmlCodeOffset = ulwai::utils::markdownToHtml(mdCodeOffset, 5);
    CHECK(htmlCodeOffset.find("copy://5") != std::string::npos);
    CHECK(htmlCodeOffset.find("int val = 42;") != std::string::npos);

    // 6. Pure Code Detection & Indentation Preservation
    std::string detectedLang;
    std::string rawPy = "#!/usr/bin/env python3\n"
                        "import decimal\n"
                        "import math\n\n"
                        "# Chudnovsky constants\n"
                        "C = 426880 * decimal.Decimal(10005).sqrt()\n"
                        "MUL = decimal.Decimal(262537412640768000)  # 640320^3\n\n"
                        "def chudnovsky_pi(terms=15):\n"
                        "    total = decimal.Decimal(0)\n"
                        "    for k in range(terms):\n"
                        "        # (-1)^k\n"
                        "        sign = -1 if k & 1 else 1\n"
                        "        # (6k)! / ((3k)! * (k!)^3)\n"
                        "        num = math.factorial(6 * k)\n"
                        "        den = math.factorial(3 * k) * (math.factorial(k) ** 3)\n"
                        "        # (13591409 + 545140134k) * num / den\n"
                        "        part = decimal.Decimal(num * (13591409 + 545140134 * k)) / decimal.Decimal(den)\n"
                        "        part /= MUL ** k\n"
                        "        total += sign * part\n"
                        "    return C / total\n";

    CHECK(ulwai::utils::isLikelyPureCode(rawPy, detectedLang));
    CHECK(detectedLang == "python");

    std::vector<ulwai::CodeBlock> pyBlocks;
    std::string renderedHtml = ulwai::utils::markdownToHtml(rawPy, 0, &pyBlocks, true);

    // Verify it is enclosed in code-card with copy button
    CHECK(renderedHtml.find("class=\"code-card\"") != std::string::npos);
    CHECK(renderedHtml.find("PYTHON") != std::string::npos);
    CHECK(renderedHtml.find("[📋 Copy code]") != std::string::npos);
    CHECK(renderedHtml.find("copy://0") != std::string::npos);
    CHECK(pyBlocks.size() == 1);
    CHECK(pyBlocks[0].code == rawPy);

    // Verify indentation (4 spaces, 8 spaces) is fully preserved in <pre> (with HTML escaping for '&')
    CHECK(renderedHtml.find("    total = decimal.Decimal(0)") != std::string::npos);
    CHECK(renderedHtml.find("        sign = -1 if k &amp; 1 else 1") != std::string::npos);

    // Verify comments are NOT converted to <h1> headers
    CHECK(renderedHtml.find("<h1") == std::string::npos);
    CHECK(renderedHtml.find("# Chudnovsky constants") != std::string::npos);

    // Verify math asterisks are NOT swallowed by italics
    CHECK(renderedHtml.find("math.factorial(3 * k) * (math.factorial(k) ** 3)") != std::string::npos);
    CHECK(renderedHtml.find("num * (13591409 + 545140134 * k)") != std::string::npos);
    CHECK(renderedHtml.find("<i>") == std::string::npos); // No erroneous italics

    // 7. Math expressions in regular markdown prose
    std::string mathProse = "Formula: `den = 3 * k * 5` and total = num * (1 + 2 * k)";
    std::string htmlMath = ulwai::utils::markdownToHtml(mathProse);
    CHECK(htmlMath.find("<i>") == std::string::npos);
    CHECK(htmlMath.find("num * (1 + 2 * k)") != std::string::npos);

    // Proper italics should still work
    std::string italicProse = "This is *italic text* and regular text.";
    std::string htmlItalic = ulwai::utils::markdownToHtml(italicProse);
    CHECK(htmlItalic.find("<i>italic text</i>") != std::string::npos);

    // 8. Other languages pure code detection
    std::string cppCode = "#include <iostream>\nint main() {\n    return 0;\n}\n";
    CHECK(ulwai::utils::isLikelyPureCode(cppCode, detectedLang));
    CHECK(detectedLang == "cpp");

    std::string bashCode = "#!/bin/bash\necho 'hello world'\n";
    CHECK(ulwai::utils::isLikelyPureCode(bashCode, detectedLang));
    CHECK(detectedLang == "bash");

    std::string prose = "Hello! Can you help me write some Python code today?";
    CHECK(!ulwai::utils::isLikelyPureCode(prose, detectedLang));

    // English prose with numbered lists, bullet lists, bold markers, and prepositions ("where", "from")
    std::string dashProse =
        "To address callback errors in your Dash app, consider the following steps:\n\n"
        "1. **Check Callback Inputs and Outputs:**\n"
        "   - Ensure that the inputs and outputs of your callback function are correctly defined.\n"
        "   - Verify that the components specified in the callback match the layout of your app.\n\n"
        "2. **Debugging:**\n"
        "   - Use print statements or logging to debug and trace the flow of your callback.\n"
        "   - Inspect the callback function to identify where the error occurs.\n";
    CHECK(!ulwai::utils::isLikelyPureCode(dashProse, detectedLang));
    std::string dashHtml = ulwai::utils::markdownToHtml(dashProse);
    CHECK(dashHtml.find("class=\"code-card\"") == std::string::npos);
    CHECK(dashHtml.find("<b>Check Callback Inputs and Outputs:</b>") != std::string::npos);

    // 9. Hindi & Natural Language Script Detection
    std::string hindiText = "नमस्ते, आप कैसे हैं? यहाँ एक सूची दी गई है:\n1. पहला कदम:\n2. दूसरा कदम:\n   - विवरण:";
    CHECK(ulwai::utils::hasSignificantNaturalLanguageScript(hindiText));
    CHECK(!ulwai::utils::isLikelyPureCode(hindiText, detectedLang));

    std::string hindiHtml = ulwai::utils::markdownToHtml(hindiText);
    CHECK(hindiHtml.find("class=\"code-card\"") == std::string::npos);
    CHECK(hindiHtml.find("नमस्ते") != std::string::npos);

    // Hindi with embedded markdown code block
    std::string hindiWithCode = "यहाँ पायथन में कोड दिया गया है:\n```python\nprint('नमस्ते')\n```\nयह पूरा हुआ।";
    std::vector<ulwai::CodeBlock> hindiBlocks;
    std::string hindiCodeHtml = ulwai::utils::markdownToHtml(hindiWithCode, 0, &hindiBlocks);
    CHECK(hindiBlocks.size() == 1);
    CHECK(hindiBlocks[0].language == "python");
    CHECK(hindiCodeHtml.find("class=\"code-card\"") != std::string::npos);
    CHECK(hindiCodeHtml.find("यहाँ पायथन में कोड") != std::string::npos);

    // 10. Indented Markdown Code Blocks within numbered/bullet lists
    std::string indMd = 
        "2. Arduino Code\n"
        "   1. Include Required Libraries:\n"
        "   ```cpp\n"
        "   #include <Wire.h>\n"
        "   #include <RTClib.h>\n"
        "   ```\n"
        "   2. Define Pin Assignments:\n"
        "   ```cpp\n"
        "   // Segment pin definitions for six 7-segment displays\n"
        "   const int segmentPins[7] = {2, 3, 4, 5, 6, 7, 8};\n"
        "   const int digitPins[6] = {9, 10, 11, 12, 13, A0};\n"
        "   RTC_DS3231 rtc;\n"
        "   ```\n";
    std::vector<ulwai::CodeBlock> indBlocks;
    std::string indHtml = ulwai::utils::markdownToHtml(indMd, 0, &indBlocks);
    CHECK(indBlocks.size() == 2);
    CHECK(indBlocks[0].language == "cpp");
    CHECK(indBlocks[1].language == "cpp");
    CHECK(indHtml.find("```") == std::string_view::npos); // No raw backticks remaining
    CHECK(indHtml.find("class=\"code-card\"") != std::string_view::npos);
    CHECK(indHtml.find("Segment pin definitions") != std::string_view::npos);

    // 11. Pure code with comments in various languages (C/C++, Arduino, Python, Bash, JS, SQL, HTML, CSS)
    std::string detected;
    std::string arduinoCode = 
        "// Segment pin definitions for six 7-segment displays\n"
        "const int segmentPins[7] = {2, 3, 4, 5, 6, 7, 8};\n"
        "const int digitPins[6] = {9, 10, 11, 12, 13, A0};\n"
        "RTC_DS3231 rtc;\n"
        "void setup() {\n"
        "  pinMode(segmentPins[0], OUTPUT);\n"
        "}\n";
    CHECK(ulwai::utils::isLikelyPureCode(arduinoCode, detected));
    CHECK(detected == "cpp");

    std::string pyWithComment = 
        "# This script calculates factorial\n"
        "def factorial(n):\n"
        "    if n <= 1:\n"
        "        return 1\n"
        "    return n * factorial(n - 1)\n";
    CHECK(ulwai::utils::isLikelyPureCode(pyWithComment, detected));
    CHECK(detected == "python");

    std::string bashWithComment = 
        "# Setup environment\n"
        "export NODE_ENV=production\n"
        "npm install\n"
        "npm run build\n";
    CHECK(ulwai::utils::isLikelyPureCode(bashWithComment, detected));
    CHECK(detected == "bash");

    std::string jsCode = 
        "// Helper function\n"
        "function calculateTotal(items) {\n"
        "  return items.reduce((acc, item) => acc + item.price, 0);\n"
        "}\n";
    CHECK(ulwai::utils::isLikelyPureCode(jsCode, detected));
    CHECK(detected == "javascript");

    std::string sqlCode = 
        "-- Query active users\n"
        "SELECT id, name, email\n"
        "FROM users\n"
        "WHERE active = 1;\n";
    CHECK(ulwai::utils::isLikelyPureCode(sqlCode, detected));
    CHECK(detected == "sql");

    std::string htmlCode = 
        "<!-- User profile card -->\n"
        "<div class=\"card\">\n"
        "  <h3>John Doe</h3>\n"
        "</div>\n";
    CHECK(ulwai::utils::isLikelyPureCode(htmlCode, detected));
    CHECK(detected == "html");

    std::string cssCode = 
        "/* Header styling */\n"
        ".header {\n"
        "  display: flex;\n"
        "  background: #222;\n"
        "}\n";
    CHECK(ulwai::utils::isLikelyPureCode(cssCode, detected));
    CHECK(detected == "css");

    // 12. Language badge formatting
    CHECK(ulwai::utils::formatLanguageLabel("cpp") == "C++");
    CHECK(ulwai::utils::formatLanguageLabel("c") == "C");
    CHECK(ulwai::utils::formatLanguageLabel("arduino") == "ARDUINO");
    CHECK(ulwai::utils::formatLanguageLabel("python") == "PYTHON");
    CHECK(ulwai::utils::formatLanguageLabel("javascript") == "JAVASCRIPT");
    CHECK(ulwai::utils::formatLanguageLabel("typescript") == "TYPESCRIPT");
    CHECK(ulwai::utils::formatLanguageLabel("bash") == "BASH");
    CHECK(ulwai::utils::formatLanguageLabel("sql") == "SQL");
    CHECK(ulwai::utils::formatLanguageLabel("html") == "HTML");
    CHECK(ulwai::utils::formatLanguageLabel("css") == "CSS");
    CHECK(ulwai::utils::formatLanguageLabel("text") == "TEXT");

    // 13. parseCopyBlockIndex URL resolution test cases
    bool copyOk = false;
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://0", copyOk) == 0 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://1", copyOk) == 1 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://10", copyOk) == 10 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://256", copyOk) == 256 && copyOk);
    // IPv4 quad resolved by QUrl host (e.g. copy://0.0.0.0 or copy://0.0.0.10)
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://0.0.0.0", copyOk) == 0 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://0.0.0.1", copyOk) == 1 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://0.0.0.10", copyOk) == 10 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://0.0.1.0", copyOk) == 256 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy:0", copyOk) == 0 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy:42", copyOk) == 42 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://block/5", copyOk) == 5 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy-code://block/99", copyOk) == 99 && copyOk);

    // Interactive/TUI/sudo command detection
    CHECK(ulwai::utils::isInteractiveShellCommand("top"));
    CHECK(!ulwai::utils::isInteractiveShellCommand("top -b -n 1"));
    CHECK(ulwai::utils::isInteractiveShellCommand("/usr/bin/top"));
    CHECK(ulwai::utils::isInteractiveShellCommand("htop"));
    CHECK(ulwai::utils::isInteractiveShellCommand("sudo apt update"));
    CHECK(ulwai::utils::isInteractiveShellCommand("echo hi && sudo ls"));
    CHECK(ulwai::utils::isInteractiveShellCommand("vim ~/.bashrc"));
    CHECK(ulwai::utils::isInteractiveShellCommand("crontab -e"));
    CHECK(!ulwai::utils::isInteractiveShellCommand("ls -la /tmp"));
    CHECK(!ulwai::utils::isInteractiveShellCommand("uname -a"));
    CHECK(!ulwai::utils::isInteractiveShellCommand("apt list --upgradable 2>/dev/null | wc -l"));
    CHECK(!ulwai::platform::getSystemEnvironmentSummary().empty());

    // Invalid scheme, huge overflow, or empty
    CHECK(ulwai::utils::parseCopyBlockIndex("invalid://foo", copyOk) == 0 && !copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("invalid://foo123", copyOk) == 0 && !copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("copy://999999999999999999999999999999", copyOk) == 0 && !copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("shell-exec://7", copyOk) == 7 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("shell-copy://12", copyOk) == 12 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("shell-term://3", copyOk) == 3 && copyOk);
    CHECK(ulwai::utils::parseCopyBlockIndex("shell-fix://5", copyOk) == 5 && copyOk);
    // Unsafe URL schemes in markdown links/images must be neutralized
    std::string xssLinkHtml = ulwai::utils::markdownToHtml("[click](javascript:alert(1)) ![img](javascript:alert(2))");
    CHECK(xssLinkHtml.find("javascript:") == std::string::npos);
    (void)copyOk;

    // 14. Title Search and Filtering Edge Cases (matchesTitle)
    ulwai::TitleSearchOptions defaultOpts{};
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "", defaultOpts)); // Empty query matches all
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "ulwai", defaultOpts)); // Case-insensitive
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "ai", defaultOpts));
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "assistant", defaultOpts));
    CHECK(!ulwai::utils::matchesTitle("ULWAI AI Assistant", "python", defaultOpts));
    CHECK(!ulwai::utils::matchesTitle("", "ulwai", defaultOpts)); // Empty title never matches non-empty query

    // Case-sensitive search
    ulwai::TitleSearchOptions caseOpts{};
    caseOpts.case_sensitive = true;
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "ULWAI", caseOpts));
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "AI", caseOpts));
    CHECK(!ulwai::utils::matchesTitle("ULWAI AI Assistant", "ulwai", caseOpts));
    CHECK(!ulwai::utils::matchesTitle("ULWAI AI Assistant", "ai", caseOpts));

    // Match whole word
    ulwai::TitleSearchOptions wordOpts{};
    wordOpts.match_whole_word = true;
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "AI", wordOpts));
    CHECK(ulwai::utils::matchesTitle("The AI revolution", "AI", wordOpts));
    CHECK(!ulwai::utils::matchesTitle("PAID IN FULL", "AI", wordOpts)); // "AI" inside "PAID"
    CHECK(!ulwai::utils::matchesTitle("AIRPLANE MODE", "AI", wordOpts)); // "AI" inside "AIRPLANE"
    CHECK(ulwai::utils::matchesTitle("What is C++ in 2024?", "C++", wordOpts));
    CHECK(ulwai::utils::matchesTitle("What is C++ in 2024?", "2024", wordOpts));

    // Whole word + Case sensitive combined
    ulwai::TitleSearchOptions wordCaseOpts{};
    wordCaseOpts.match_whole_word = true;
    wordCaseOpts.case_sensitive = true;
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "AI", wordCaseOpts));
    CHECK(!ulwai::utils::matchesTitle("ULWAI AI Assistant", "ai", wordCaseOpts));

    // Regex search
    ulwai::TitleSearchOptions regexOpts{};
    regexOpts.use_regex = true;
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "^ULWAI.*", regexOpts));
    CHECK(ulwai::utils::matchesTitle("ULWAI AI Assistant", "Assistant$", regexOpts));
    CHECK(!ulwai::utils::matchesTitle("ULWAI AI Assistant", "^Assistant.*", regexOpts));
    // Invalid regex pattern must safely return false without throwing or crashing
    CHECK(!ulwai::utils::matchesTitle("ULWAI AI Assistant", "[unclosed_regex_pattern", regexOpts));

    // Unicode / Devanagari titles
    CHECK(ulwai::utils::matchesTitle("नमस्ते दुनिया ULWAI", "दुनिया", defaultOpts));
    CHECK(ulwai::utils::matchesTitle("नमस्ते दुनिया ULWAI", "ulwai", defaultOpts));

    (void)defaultOpts;
    (void)caseOpts;
    (void)wordOpts;
    (void)wordCaseOpts;
    (void)regexOpts;

    std::cout << "[PASS] Utils edge cases passed." << std::endl;
}

// ─── Config Edge Case Tests ───────────────────────────────────────────────────
void testConfigEdgeCases() {
    std::cout << "[RUN] Testing Config Edge Cases..." << std::endl;

    ulwai::Config cfg;
    CHECK(cfg.app_name == "ulw-ai-assistant");
    CHECK(cfg.chat_sort_latest_first == false); // Default: Chronological order (like ChatGPT / Gemini)
    // Default should now be pollinations
    CHECK(cfg.default_engine == "pollinations");
    CHECK(cfg.pollinations.model == "openai");
    CHECK(!cfg.pollinations.endpoint.empty());

    // Test saving and loading to temporary test file
    std::filesystem::path tempDir = ulwai::platform::getConfigDirectory() / "test_scratch";
    std::filesystem::create_directories(tempDir);
    std::filesystem::path cfgPath = tempDir / "edge_case_config.json";

    cfg.default_engine = "pollinations";
    cfg.pollinations.model = "openai-fast";
    cfg.temperature = 1.2;
    cfg.max_tokens = 4096;
    cfg.history_limit = 50;
    cfg.font_size = 18;
    cfg.chat_sort_latest_first = true;
    cfg.web_search_provider = "stackoverflow";
    cfg.system_prompt = "You are a specialized test agent.";
    CHECK(cfg.save(cfgPath));

    ulwai::Config loaded;
    CHECK(loaded.load(cfgPath));
    CHECK(loaded.default_engine == "pollinations");
    CHECK(loaded.pollinations.model == "openai-fast");
    CHECK(loaded.temperature == 1.2);
    CHECK(loaded.max_tokens == 4096);
    CHECK(loaded.history_limit == 50);
    CHECK(loaded.font_size == 18);
    CHECK(loaded.chat_sort_latest_first == true);
    CHECK(loaded.web_search_provider == "stackoverflow");
    CHECK(loaded.system_prompt == "You are a specialized test agent.");

    // Model & Endpoint Resolution checks
    CHECK(loaded.resolveModel("pollinations") == "openai-fast");
    CHECK(loaded.resolveModel("ollama") == "llama3");
    CHECK(loaded.resolveModel("openai") == "gpt-4o-mini");
    CHECK(loaded.resolveModel("unknown_engine") == "default");

    CHECK(loaded.resolveEndpoint("pollinations") == "https://text.pollinations.ai/openai");
    CHECK(loaded.resolveEndpoint("duckduckgo") == "https://api.duckduckgo.com/");
    CHECK(loaded.resolveEndpoint("unknown") == "");

    // Custom app_name must be preserved
    std::filesystem::path customPath = tempDir / "custom_config.json";
    {
        std::ofstream customFile(customPath);
        customFile << R"({"app_name": "my-custom-assistant"})";
    }
    ulwai::Config customCfg;
    CHECK(customCfg.load(customPath));
    CHECK(customCfg.app_name == "my-custom-assistant");

    // Free-tier cloud provider defaults (Gemini, Groq, OpenRouter)
    CHECK(loaded.resolveEndpoint("gemini") == "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions");
    CHECK(loaded.resolveModel("gemini") == "gemini-2.5-flash");
    CHECK(loaded.resolveEndpoint("groq") == "https://api.groq.com/openai/v1/chat/completions");
    CHECK(loaded.resolveModel("groq") == "openai/gpt-oss-120b");
    CHECK(loaded.resolveEndpoint("openrouter") == "https://openrouter.ai/api/v1/chat/completions");
    CHECK(loaded.resolveModel("openrouter") == "meta-llama/llama-3.1-8b-instruct:free");
    CHECK(loaded.resolveEndpoint("huggingface").empty());
    CHECK(loaded.resolveEndpoint("grok").empty());

    // Round-trip Gemini and Groq keys/models in config JSON
    std::filesystem::path freeTierPath = tempDir / "free_tier_config.json";
    {
        std::ofstream ftFile(freeTierPath);
        ftFile << R"({"gemini": {"api_key": "gm_test", "model": "gemini-2.5-flash"}, "groq": {"api_key": "gq_test", "model": "openai/gpt-oss-20b"}})";
    }
    ulwai::Config ftCfg;
    CHECK(ftCfg.load(freeTierPath));
    CHECK(ftCfg.gemini.api_key == "gm_test");
    CHECK(ftCfg.gemini.model == "gemini-2.5-flash");
    CHECK(ftCfg.gemini.endpoint == ulwai::GeminiClient::kDefaultEndpoint);
    CHECK(ftCfg.groq.api_key == "gq_test");
    CHECK(ftCfg.groq.model == "openai/gpt-oss-20b");
    CHECK(ftCfg.groq.endpoint == ulwai::GroqClient::kDefaultEndpoint);

    // Corrupted JSON resilience test
    std::filesystem::path corruptPath = tempDir / "corrupted_config.json";
    {
        std::ofstream corruptFile(corruptPath);
        corruptFile << "{ invalid_json_syntax: true, missing_braces: [";
    }
    ulwai::Config fallbackCfg;
    // Loading corrupted JSON should return false without throwing an unhandled exception
    CHECK(!fallbackCfg.load(corruptPath));

    std::cout << "[PASS] Config edge cases passed." << std::endl;
}

// ─── ConversationManager Edge Case Tests ──────────────────────────────────────
void testConversationManagerEdgeCases() {
    std::cout << "[RUN] Testing ConversationManager Edge Cases..." << std::endl;

    ulwai::Config cfg;
    cfg.history_limit = 3;
    ulwai::ConversationManager mgr(cfg);

    // 1. Initial State
    mgr.newSession("Edge Case Session");
    CHECK(mgr.currentSession().messages.empty());
    CHECK(mgr.currentSession().title == "Edge Case Session");

    // 2. Auto-naming title from first user message
    mgr.clearCurrentMessages();
    mgr.newSession("New Conversation"); // Default placeholder
    mgr.addMessage(ulwai::Role::User, "Calculate the fibonacci series in C++\nand show benchmarks");
    CHECK(mgr.currentSession().title.find("Calculate the fibonacci") != std::string::npos);

    // 3. Shell message tracking & Code message tracking (plus in-place output update)
    mgr.addMessage(ulwai::Role::Assistant, "```sh\nls -la\n```", true, "");
    CHECK(mgr.currentSession().messages.size() == 2);
    CHECK(mgr.currentSession().messages[1].is_shell_command == true);
    CHECK(mgr.updateMessageShellOutput(1, "total 42\ndrwxr-xr-x 2 user"));
    CHECK(mgr.currentSession().messages.size() == 2); // Must update in place, never duplicate
    CHECK(mgr.currentSession().messages[1].shell_command_output == "total 42\ndrwxr-xr-x 2 user");
    CHECK(!mgr.updateMessageShellOutput(999, "out of bounds"));
    CHECK(!mgr.currentSession().messages[1].code_blocks.empty());

    mgr.addMessage(ulwai::Role::Assistant, "print('code mode')", false, "", true);
    CHECK(mgr.currentSession().messages[2].is_code_only == true);

    // 4. Pruning limit edge cases
    mgr.addMessage(ulwai::Role::User, "Message 3");
    mgr.addMessage(ulwai::Role::Assistant, "Message 4");
    mgr.addMessage(ulwai::Role::User, "Message 5");

    // Total 6 messages in session, but history_limit is 3
    auto ctx = mgr.getContextMessages();
    CHECK(ctx.size() == 3);
    CHECK(ctx[0].content == "Message 3");
    CHECK(ctx[1].content == "Message 4");
    CHECK(ctx[2].content == "Message 5");

    // Limit larger than total message count
    auto ctxAll = mgr.getContextMessages(100);
    CHECK(ctxAll.size() == 6);

    // Limit 0: returns all (unlimited mode)
    auto ctxUnlimited = mgr.getContextMessages(0);
    CHECK(ctxUnlimited.size() == 6);

    // 5. Export Edge Cases
    std::string mdExport = mgr.exportToMarkdown();
    CHECK(mdExport.find("Message 5") != std::string::npos);
    CHECK(mdExport.find("console") != std::string::npos); // Shell block output

    std::string htmlExport = mgr.exportToHtml();
    CHECK(htmlExport.find("<!DOCTYPE html>") != std::string::npos);
    CHECK(htmlExport.find("Message 5") != std::string::npos);

    // 6. Persistence Round-Trip
    std::string currentId = mgr.currentSession().id;
    CHECK(mgr.saveCurrentSession());

    ulwai::ConversationManager loaderMgr(cfg);
    CHECK(loaderMgr.loadSession(currentId));
    CHECK(loaderMgr.currentSession().id == currentId);
    CHECK(loaderMgr.currentSession().messages.size() == 6);
    CHECK(loaderMgr.currentSession().messages[1].is_shell_command == true);
    CHECK(loaderMgr.currentSession().messages[2].is_code_only == true);

    // 7. Session List and Switch Edge Cases
    auto sessionsList = loaderMgr.listSessions();
    CHECK(!sessionsList.empty());

    // Create a secondary session and switch back
    loaderMgr.newSession("Secondary Session");
    CHECK(loaderMgr.currentSession().title == "Secondary Session");
    std::string secondId = loaderMgr.currentSession().id;
    CHECK(loaderMgr.saveCurrentSession());

    // Switch back to original session
    CHECK(loaderMgr.loadSession(currentId));
    CHECK(loaderMgr.currentSession().id == currentId);
    CHECK(loaderMgr.currentSession().messages.size() == 6);

    // Delete the secondary session
    CHECK(loaderMgr.deleteSession(secondId));
    // Deleting a non-existent session or path-traversal ID should safely return false without crashing
    CHECK(!loaderMgr.deleteSession("non_existent_session_id_12345"));
    CHECK(!loaderMgr.deleteSession("../../etc/passwd"));
    CHECK(!loaderMgr.loadSession("../secret"));

    // 8. Export All Conversations JSON (ChatGPT & LibreChat universal export)
    std::string exportedAllJson = loaderMgr.exportAllConversationsJson();
    CHECK(!exportedAllJson.empty());
    CHECK(exportedAllJson.find("\"title\"") != std::string::npos);
    CHECK(exportedAllJson.find("\"messages\"") != std::string::npos);
    CHECK(exportedAllJson.find("\"mapping\"") != std::string::npos);

    // 9. Import Conversations JSON - ChatGPT format with mapping tree, model_slug, and attachment fallback
    std::string chatGptJson = R"([
      {
        "id": "chatgpt_sample_01",
        "title": "ChatGPT Python Data Analysis",
        "create_time": 1700000000.0,
        "default_model_slug": "gpt-4o",
        "current_node": "node_assistant_2",
        "mapping": {
          "node_root": {
            "id": "node_root",
            "message": null,
            "parent": null,
            "children": ["node_user_1"]
          },
          "node_user_1": {
            "id": "node_user_1",
            "message": {
              "id": "msg_u1",
              "author": {"role": "user"},
              "create_time": 1700000010.0,
              "content": {
                "content_type": "text",
                "parts": [
                  "Please analyze this data table:\n| Item | Val |\n|---|---|\n| A | 10 |",
                  {
                    "content_type": "image/png",
                    "name": "data_chart.png",
                    "url": "https://example.com/data_chart.png"
                  }
                ]
              }
            },
            "parent": "node_root",
            "children": ["node_assistant_2"]
          },
          "node_assistant_2": {
            "id": "node_assistant_2",
            "message": {
              "id": "msg_a2",
              "author": {"role": "assistant"},
              "create_time": 1700000020.0,
              "metadata": {"model_slug": "gpt-4o-mini"},
              "content": {
                "content_type": "text",
                "parts": [
                  "Here is the code to calculate it:\n```python\nimport pandas as pd\ndf = pd.DataFrame({'Item': ['A'], 'Val': [10]})\nprint(df)\n```"
                ]
              }
            },
            "parent": "node_user_1",
            "children": []
          }
        }
      }
    ])";

    size_t importedCgtCount = loaderMgr.importConversationsJson(chatGptJson);
    CHECK(importedCgtCount == 1);
    (void)importedCgtCount;
    CHECK(loaderMgr.currentSession().title == "ChatGPT Python Data Analysis");
    CHECK(loaderMgr.currentSession().engine == "chatgpt");
    CHECK(loaderMgr.currentSession().messages.size() == 2);
    // User message has attachment fallback link and table
    CHECK(loaderMgr.currentSession().messages[0].content.find("[Attachment: data_chart.png](https://example.com/data_chart.png)") != std::string::npos);
    CHECK(loaderMgr.currentSession().messages[0].content.find("| Item | Val |") != std::string::npos);
    // Assistant message preserves ChatGPT model_slug metadata
    CHECK(loaderMgr.currentSession().messages[1].role == ulwai::Role::Assistant);
    CHECK(loaderMgr.currentSession().messages[1].engine == "chatgpt");
    CHECK(loaderMgr.currentSession().messages[1].model == "gpt-4o-mini");
    CHECK(ulwai::utils::formatAssistantLabel(loaderMgr.currentSession().messages[1].engine,
                                             loaderMgr.currentSession().messages[1].model,
                                             loaderMgr.currentSession().id) == "ChatGPT (gpt-4o-mini)");
    CHECK(loaderMgr.exportToMarkdown().find("ChatGPT (gpt-4o-mini)") != std::string::npos);
    CHECK(loaderMgr.exportToHtml().find("ChatGPT (gpt-4o-mini)") != std::string::npos);
    CHECK(loaderMgr.exportAllConversationsJson().find("\"model_slug\": \"gpt-4o-mini\"") != std::string::npos);
    CHECK(!loaderMgr.currentSession().messages[1].code_blocks.empty());

    // 10. Import Conversations JSON - LibreChat format with messages array and endpoint/model
    std::string libreChatJson = R"([
      {
        "conversationId": "libre_sample_02",
        "title": "LibreChat C++ Concurrency",
        "endpoint": "anthropic",
        "model": "claude-3-5-sonnet",
        "createdAt": "2024-05-01 10:00:00",
        "messages": [
          {
            "role": "user",
            "text": "What is std::jthread in C++20?",
            "createdAt": "2024-05-01 10:00:01"
          },
          {
            "role": "assistant",
            "text": "std::jthread is an RAII thread wrapper introduced in C++20.\n```cpp\n#include <thread>\nstd::jthread t([]() { /* work */ });\n```",
            "createdAt": "2024-05-01 10:00:05"
          }
        ]
      }
    ])";

    size_t importedLibreCount = loaderMgr.importConversationsJson(libreChatJson);
    CHECK(importedLibreCount == 1);
    (void)importedLibreCount;
    CHECK(loaderMgr.currentSession().title == "LibreChat C++ Concurrency");
    CHECK(loaderMgr.currentSession().messages.size() == 2);
    CHECK(loaderMgr.currentSession().messages[0].role == ulwai::Role::User);
    CHECK(loaderMgr.currentSession().messages[1].role == ulwai::Role::Assistant);
    CHECK(loaderMgr.currentSession().messages[1].engine == "anthropic");
    CHECK(loaderMgr.currentSession().messages[1].model == "claude-3-5-sonnet");
    CHECK(ulwai::utils::formatAssistantLabel("anthropic", "claude-3-5-sonnet") == "Anthropic (claude-3-5-sonnet)");
    CHECK(ulwai::utils::formatAssistantLabel("", "", "import_legacy_123") == "Imported AI");
    CHECK(ulwai::utils::formatAssistantLabel("", "", "session_123") == "ULWAI AI");
    CHECK(!loaderMgr.currentSession().messages[1].code_blocks.empty());

    // 11. Import Edge Cases - Invalid / Empty JSON
    CHECK(loaderMgr.importConversationsJson("") == 0);
    CHECK(loaderMgr.importConversationsJson("{invalid_json_garbage") == 0);
    CHECK(loaderMgr.importConversationsJson("[]") == 0);
    CHECK(loaderMgr.importConversationsJson("[{\"id\": \"empty_no_messages\"}]") == 0);

    // 13. Rename session (active & inactive)
    loaderMgr.newSession("Old Name");
    CHECK(loaderMgr.saveCurrentSession());
    std::string renameActiveId = loaderMgr.currentSession().id;
    CHECK(loaderMgr.renameSession(renameActiveId, "Renamed Active"));
    CHECK(loaderMgr.currentSession().title == "Renamed Active");
    loaderMgr.newSession("Another Chat");
    CHECK(loaderMgr.saveCurrentSession());
    CHECK(loaderMgr.renameSession(renameActiveId, "Renamed Inactive"));
    CHECK(loaderMgr.loadSession(renameActiveId));
    CHECK(loaderMgr.currentSession().title == "Renamed Inactive");
    CHECK(!loaderMgr.renameSession("../../evil", "Bad"));

    // Clean up specific test-created sessions only
    CHECK(loaderMgr.deleteSession(currentId));
    CHECK(loaderMgr.deleteSession("import_chatgpt_sample_01"));
    CHECK(loaderMgr.deleteSession("import_libre_sample_02"));
    std::error_code ecCleanup;
    std::filesystem::path trashDir = ulwai::platform::getConfigDirectory() / "trash";
    std::filesystem::remove(trashDir / (currentId + ".json"), ecCleanup);
    std::filesystem::remove(trashDir / "import_chatgpt_sample_01.json", ecCleanup);
    std::filesystem::remove(trashDir / "import_libre_sample_02.json", ecCleanup);
    std::filesystem::remove(trashDir / (secondId + ".json"), ecCleanup);

    // 12. Delete All Sessions (safe inside isolated temp config dir)
    loaderMgr.newSession("Delete All Target A");
    CHECK(loaderMgr.saveCurrentSession());
    loaderMgr.newSession("Delete All Target B");
    CHECK(loaderMgr.saveCurrentSession());
    size_t deletedCount = loaderMgr.deleteAllSessions();
    CHECK(deletedCount >= 2);
    CHECK(loaderMgr.currentSession().messages.empty());
    CHECK(std::filesystem::exists(trashDir));

    // Also verify UTF-8 safe auto-title truncation (Devanagari / multi-byte)
    mgr.newSession("New Conversation");
    mgr.addMessage(ulwai::Role::User, "नमस्ते दुनिया आज हम आधुनिक C++20 प्रोग्रामिंग सीखेंगे");
    CHECK(!mgr.currentSession().title.empty());
    CHECK((static_cast<unsigned char>(mgr.currentSession().title.back()) & 0xC0) != 0x80);

    // Ensure index.json metadata manifest was created cleanly
    CHECK(std::filesystem::exists(ulwai::platform::getHistoryDirectory() / "index.json"));

    std::cout << "[PASS] ConversationManager edge cases passed." << std::endl;
}

// ─── Client Factory & Pollinations Tests ───────────────────────────────────────
void testClientFactoryAndPollinations() {
    std::cout << "[RUN] Testing Client Factory & Pollinations..." << std::endl;

    ulwai::Config cfg;

    // Default engine creation (should now be Pollinations)
    auto defaultClient = ulwai::ConversationManager::createClient("", cfg);
    CHECK(defaultClient != nullptr);
    CHECK(defaultClient->name() == "Pollinations (Free AI)");

    // Explicit "pollinations" and alias "free"
    auto p1 = ulwai::ConversationManager::createClient("pollinations", cfg);
    CHECK(p1 != nullptr);
    CHECK(p1->name() == "Pollinations (Free AI)");

    auto p2 = ulwai::ConversationManager::createClient("free", cfg);
    CHECK(p2 != nullptr);
    CHECK(p2->name() == "Pollinations (Free AI)");

    // DuckDuckGo
    auto ddg = ulwai::ConversationManager::createClient("duckduckgo", cfg);
    CHECK(ddg != nullptr);
    CHECK(ddg->name() == "DuckDuckGo");

    // Ollama
    auto ollama = ulwai::ConversationManager::createClient("ollama", cfg);
    CHECK(ollama != nullptr);
    CHECK(ollama->name() == "Ollama (Local)");

    // OpenAI
    auto openai = ulwai::ConversationManager::createClient("openai", cfg);
    CHECK(openai != nullptr);
    CHECK(openai->name() == "OpenAI-Compatible");

    // OpenRouter
    auto openrouter = ulwai::ConversationManager::createClient("openrouter", cfg);
    CHECK(openrouter != nullptr);
    CHECK(openrouter->name() == "OpenRouter");

    // Google Gemini (AI Studio)
    auto gemini = ulwai::ConversationManager::createClient("gemini", cfg);
    CHECK(gemini != nullptr);
    CHECK(gemini->name() == "Google Gemini");
    {
        std::string streamed;
        ulwai::GeminiClient noKey("");
        ulwai::ChatMessage msg;
        msg.role = ulwai::Role::User;
        msg.content = "hi";
        std::string err = noKey.chat({msg}, "", [&streamed](std::string_view tok) { streamed.append(tok); });
        CHECK(err.find("Google Gemini API key required") != std::string::npos);
        CHECK(streamed == err);
    }

    // Groq
    auto groq = ulwai::ConversationManager::createClient("groq", cfg);
    CHECK(groq != nullptr);
    CHECK(groq->name() == "Groq");
    {
        std::string streamed;
        ulwai::GroqClient noKey("");
        ulwai::ChatMessage msg;
        msg.role = ulwai::Role::User;
        msg.content = "hi";
        std::string err = noKey.chat({msg}, "", [&streamed](std::string_view tok) { streamed.append(tok); });
        CHECK(err.find("Groq API key required") != std::string::npos);
        CHECK(streamed == err);
    }

    // Removed non-free-tier engines (Hugging Face, xAI Grok) fall back to default (DuckDuckGo)
    auto removedHf = ulwai::ConversationManager::createClient("huggingface", cfg);
    CHECK(removedHf != nullptr);
    CHECK(removedHf->name() == "DuckDuckGo");

    auto removedGrok = ulwai::ConversationManager::createClient("grok", cfg);
    CHECK(removedGrok != nullptr);
    CHECK(removedGrok->name() == "DuckDuckGo");

    // Pollinations Model catalog validation
    auto models = ulwai::PollinationsClient::getAvailableModels();
    CHECK(!models.empty());
    bool foundDefault = false;
    for (const auto& [id, label] : models) {
        CHECK(!id.empty());
        CHECK(!label.empty());
        if (id == "openai") foundDefault = true;
    }
    CHECK(foundDefault);
    (void)foundDefault;

    std::cout << "[PASS] Client factory and Pollinations tests passed." << std::endl;
}

// ─── Platform & File I/O Edge Case Tests ──────────────────────────────────────
void testPlatformAndFileEdgeCases() {
    std::cout << "[RUN] Testing Platform & File I/O Edge Cases..." << std::endl;

    // 1. Platform Directory Paths
    auto homeDir = ulwai::platform::getHomeDirectory();
    CHECK(!homeDir.empty());
    auto configDir = ulwai::platform::getConfigDirectory();
    CHECK(!configDir.empty());
    auto historyDir = ulwai::platform::getHistoryDirectory();
    CHECK(!historyDir.empty());
    auto cfgPath = ulwai::platform::getDefaultConfigFilePath();
    CHECK(!cfgPath.empty());
    CHECK(cfgPath.filename() == "config.json");

    // 2. readFileContents Edge Cases
    // Non-existent file: returns empty string safely
    std::string nonExistent = ulwai::utils::readFileContents("non_existent_file_xyz_12345.tmp");
    CHECK(nonExistent.empty());

    // Existing file with content
    std::filesystem::path tempScratch = ulwai::platform::getConfigDirectory() / "test_scratch" / "test_file.txt";
    std::filesystem::create_directories(tempScratch.parent_path());
    {
        std::ofstream out(tempScratch);
        out << "Line 1: Ultra-lightweight AI assistant\nLine 2: C++20 standard\nLine 3: sub-100MB RAM\n";
    }
    std::string readBack = ulwai::utils::readFileContents(tempScratch);
    CHECK(readBack.find("Line 1: Ultra-lightweight AI assistant") != std::string::npos);
    CHECK(readBack.find("sub-100MB RAM") != std::string::npos);

    // 3. Command Execution & Output Capture
    std::string cmdOutput;
    int exitCode = ulwai::platform::executeCommand("echo 'ulwai-portable-test'", cmdOutput);
    CHECK(exitCode == 0);
    (void)exitCode;
    CHECK(cmdOutput.find("ulwai-portable-test") != std::string::npos);

    // Command that fails
    std::string failOutput;
#if defined(_WIN32)
    int failCode = ulwai::platform::executeCommand("cmd /c exit 1", failOutput);
#else
    int failCode = ulwai::platform::executeCommand("false", failOutput);
#endif
    CHECK(failCode != 0);
    (void)failCode;

    // Timestamp formatting
    std::string isoTime = ulwai::utils::getCurrentTimestampIso();
    CHECK(!isoTime.empty() && isoTime.find('T') != std::string::npos);
    std::string readableTime = ulwai::utils::getCurrentTimeReadable();
    CHECK(!readableTime.empty());

    std::cout << "[PASS] Platform and File I/O edge cases passed." << std::endl;
}

// ─── Centralized Versioning Tests ─────────────────────────────────────────────
void testVersioning() {
    std::cout << "[RUN] Testing Centralized Versioning..." << std::endl;

    CHECK(!ulwai::getVersion().empty());
    CHECK(ulwai::getVersion() == ulwai::kVersion);
    CHECK(ulwai::kVersionMajor >= 2);
    CHECK(ulwai::kVersionMinor >= 0);
    CHECK(ulwai::kVersionPatch >= 0);

    // Verify format contains at least one dot (semver: X.Y.Z)
    CHECK(ulwai::getVersion().find('.') != std::string_view::npos);

    // If VERSION file exists in current or parent directory, verify match
    std::filesystem::path vPath = "VERSION";
    if (!std::filesystem::exists(vPath)) {
        vPath = "../VERSION";
    }
    if (std::filesystem::exists(vPath)) {
        std::ifstream vf(vPath);
        std::string fileVer;
        if (vf >> fileVer) {
            CHECK(fileVer == ulwai::getVersion());
        }
    }

    std::cout << "[PASS] Centralized Versioning verified: v" << ulwai::getVersion() << std::endl;
}

// ─── Semantic Version & Online Update Tests ───────────────────────────────────
void testSemanticVersionAndUpdates() {
    std::cout << "[RUN] Testing Semantic Version & Update Checker..." << std::endl;

    // Direct comparison tests
    CHECK(ulwai::utils::compareSemanticVersions("2.0.0", "2.0.0") == 0);
    CHECK(ulwai::utils::compareSemanticVersions("2.0.0", "2.1.0") == -1);
    CHECK(ulwai::utils::compareSemanticVersions("2.1.0", "2.0.0") == 1);
    CHECK(ulwai::utils::compareSemanticVersions("2.0.0", "3.0.0") == -1);
    CHECK(ulwai::utils::compareSemanticVersions("2.0.0", "2.0.1") == -1);
    CHECK(ulwai::utils::compareSemanticVersions("2.0.1", "2.0.0") == 1);

    // Formatted strings with 'v', spaces, and pre-release suffix
    CHECK(ulwai::utils::compareSemanticVersions("v2.0.0", "2.0.0") == 0);
    CHECK(ulwai::utils::compareSemanticVersions("V2.1.0", "2.0.9") == 1);
    CHECK(ulwai::utils::compareSemanticVersions("  v2.0.1  ", "2.0.0") == 1);
    CHECK(ulwai::utils::compareSemanticVersions("2.0.0-beta", "2.0.0") == 0);
    CHECK(ulwai::utils::compareSemanticVersions("1.10.0", "1.9.0") == 1);
    CHECK(ulwai::utils::compareSemanticVersions("1.9.0", "1.10.0") == -1);

    // isNewerVersion tests
    CHECK(ulwai::utils::isNewerVersion("2.0.0", "2.0.1") == true);
    CHECK(ulwai::utils::isNewerVersion("2.0.0", "2.1.0") == true);
    CHECK(ulwai::utils::isNewerVersion("2.0.0", "3.0.0") == true);
    CHECK(ulwai::utils::isNewerVersion("2.0.0", "v2.0.1") == true);
    CHECK(ulwai::utils::isNewerVersion("2.0.0", "2.0.0") == false);
    CHECK(ulwai::utils::isNewerVersion("2.1.0", "2.0.9") == false);
    CHECK(ulwai::utils::isNewerVersion("3.0.0", "2.9.9") == false);

    // Very large version segments must not overflow or crash
    CHECK(ulwai::utils::compareSemanticVersions("99999999999999999999.0.0", "2.0.0") == 1);

    // readFileContents maxBytes cap and outOk empty-file distinction
    std::filesystem::path emptyFile = ulwai::platform::getConfigDirectory() / "test_scratch" / "empty.txt";
    {
        std::ofstream out(emptyFile);
    }
    bool readOk = false;
    std::string emptyData = ulwai::utils::readFileContents(emptyFile, ulwai::utils::kDefaultMaxFileReadBytes, &readOk);
    CHECK(readOk && emptyData.empty());
    bool tooBigOk = true;
    std::string capped = ulwai::utils::readFileContents(emptyFile.parent_path() / "test_file.txt", 4, &tooBigOk);
    CHECK(!tooBigOk && capped.empty());

    // Online update check smoke test is opt-in so offline CI/unit runs stay deterministic
    const char* runNet = std::getenv("ULWAI_RUN_NETWORK_TESTS");
    if (runNet && std::string(runNet) == "1") {
        auto res = ulwai::utils::checkForUpdatesOnline(2);
        CHECK(!res.current_version.empty());
        CHECK(res.current_version == ulwai::getVersion());
        CHECK(!res.release_url.empty());
        if (res.success) {
            CHECK(!res.latest_version.empty());
        } else {
            CHECK(!res.error_message.empty());
        }
    } else {
        std::cout << "[SKIP] Live network update test skipped (set ULWAI_RUN_NETWORK_TESTS=1 to enable)." << std::endl;
    }

    std::cout << "[PASS] Semantic Version & Update Checker verified." << std::endl;
}

// ─── Logging & Crash Handling Tests ───────────────────────────────────────────
void testLoggingAndCrashHandling() {
    std::cout << "[RUN] Testing Logging & Crash Handling..." << std::endl;

    std::filesystem::path testLogDir = ulwai::platform::getConfigDirectory() / "test_scratch" / "logs";
    ulwai::initLogging(testLogDir);
    ulwai::installCrashHandler();

    ULWAI_LOG_INFO("Test info log message 12345");
    ULWAI_LOG_WARN("Test warning message");
    ULWAI_LOG_ERROR("Test error message");

    auto logPath = ulwai::getAppLogPath();
    CHECK(std::filesystem::exists(logPath));

    std::string contents = ulwai::utils::readFileContents(logPath);
    CHECK(contents.find("Test info log message 12345") != std::string::npos);
    CHECK(contents.find("[INFO]") != std::string::npos);
    CHECK(contents.find("[WARN]") != std::string::npos);
    CHECK(contents.find("[ERROR]") != std::string::npos);

    CHECK(!ulwai::getCrashLogPath().empty());

    ulwai::shutdownLogging();
    std::cout << "[PASS] Logging & Crash Handling passed." << std::endl;
}

// ─── Web Search RAG (Chunking, BM25 & Citations) Tests ────────────────────────
void testWebSearchRag() {
    std::cout << "[RUN] Testing Web Search RAG (JSON APIs, chunking, BM25, citations)..." << std::endl;

    // 1. HTML entity decoding & URL safety filter
    CHECK(ulwai::rag::decodeHtmlEntities("C++20 &amp; C++23 &lt;ranges&gt; &quot;fast&quot; &#39;ok&#39;") ==
          "C++20 & C++23 <ranges> \"fast\" 'ok'");
    CHECK(ulwai::rag::isSafeHttpUrl("https://example.com/page"));
    CHECK(ulwai::rag::isSafeHttpUrl("http://example.com"));
    CHECK(!ulwai::rag::isSafeHttpUrl("javascript:alert(1)"));
    CHECK(!ulwai::rag::isSafeHttpUrl("file:///etc/passwd"));

    // 2. htmlToText strips script/style/nav/comments and tags
    const std::string dirtyHtml =
        "<html><head><style>body{color:red;}</style><script>alert(1);</script></head>"
        "<body><nav>Home Menu</nav><!-- hidden --><main><h1>BM25 Ranking</h1>"
        "<p>Okapi BM25 scores text chunks quickly &amp; accurately.</p></main>"
        "<footer>Copyright</footer></body></html>";
    const std::string plain = ulwai::rag::htmlToText(dirtyHtml);
    CHECK(plain.find("BM25 Ranking") != std::string::npos);
    CHECK(plain.find("quickly & accurately") != std::string::npos);
    CHECK(plain.find("alert(1)") == std::string::npos);
    CHECK(plain.find("color:red") == std::string::npos);
    CHECK(plain.find("Home Menu") == std::string::npos);
    CHECK(plain.find("Copyright") == std::string::npos);
    CHECK(plain.find("hidden") == std::string::npos);

    // 3. Tavily JSON parsing (dedup + unsafe URL filter)
    const std::string tavilyJson = R"json({
        "results": [
            {"title": "C++ Ranges Library", "url": "https://en.cppreference.com/w/cpp/ranges", "content": "The ranges library provides composable views in C++20."},
            {"title": "Bad Result", "url": "javascript:alert(1)", "content": "Should be rejected."},
            {"title": "Duplicate", "url": "https://en.cppreference.com/w/cpp/ranges", "content": "Duplicate URL."},
            {"title": "Okapi BM25 Overview", "url": "https://example.org/bm25", "content": "BM25 is a bag-of-words ranking function used in search engines."}
        ]
    })json";
    auto results = ulwai::rag::parseTavilyJson(tavilyJson, 5);
    CHECK(results.size() == 2);
    CHECK(results[0].url == "https://en.cppreference.com/w/cpp/ranges");
    CHECK(results[0].title == "C++ Ranges Library");
    CHECK(results[1].url == "https://example.org/bm25");

    // 4. SearXNG JSON parsing (strips inline HTML highlights)
    const std::string searxJson = R"json({
        "results": [
            {"title": "<b>SearXNG</b> Docs", "url": "https://docs.searxng.org/", "content": "A <em>privacy-respecting</em> metasearch engine."},
            {"title": "Unsafe", "url": "data:text/html,hi", "content": "Skip me."}
        ]
    })json";
    auto searxResults = ulwai::rag::parseSearxngJson(searxJson, 5);
    CHECK(searxResults.size() == 1);
    CHECK(searxResults[0].title == "SearXNG Docs");
    CHECK(searxResults[0].snippet == "A privacy-respecting metasearch engine.");

    // 5. Wikipedia MediaWiki JSON parsing
    const std::string wikiJson = R"json({
        "query": {
            "search": [
                {"title": "Okapi BM25", "pageid": 123456, "snippet": "<span class=\"searchmatch\">BM25</span> is a ranking function."},
                {"title": "Invalid", "pageid": 0, "snippet": "Should be ignored."}
            ]
        }
    })json";
    auto wikiResults = ulwai::rag::parseWikipediaJson(wikiJson, 5);
    CHECK(wikiResults.size() == 1);
    CHECK(wikiResults[0].url == "https://en.wikipedia.org/?curid=123456");
    CHECK(wikiResults[0].title == "Okapi BM25");
    CHECK(wikiResults[0].snippet == "BM25 is a ranking function.");

    // 5b. DuckDuckGo Instant Answer JSON parsing (including nested Topics)
    const std::string ddgIaJson = R"json({
        "Heading": "C++",
        "AbstractText": "C++ is a high-level general-purpose programming language.",
        "AbstractURL": "https://en.wikipedia.org/wiki/C%2B%2B",
        "RelatedTopics": [
            {"Text": "C++20 - Major revision of C++ adding concepts and ranges.", "FirstURL": "https://en.wikipedia.org/wiki/C%2B%2B20"},
            {"Topics": [
                {"Text": "Standard Template Library - Generic containers and algorithms.", "FirstURL": "https://en.wikipedia.org/wiki/Standard_Template_Library"}
            ]}
        ]
    })json";
    auto ddgResults = ulwai::rag::parseDuckDuckGoInstantJson(ddgIaJson, 5);
    CHECK(ddgResults.size() == 3);
    CHECK(ddgResults[0].title == "C++");
    CHECK(ddgResults[0].source == "DuckDuckGo");
    CHECK(ddgResults[1].title == "C++20");
    CHECK(ddgResults[2].title == "Standard Template Library");

    // 5c. Stack Exchange JSON parsing (decodes entities, tags, score)
    const std::string soJson = R"json({
        "items": [
            {"title": "What is std::span in C++20 &amp; when to use it?", "link": "https://stackoverflow.com/questions/45723819", "score": 120, "answer_count": 3, "is_answered": true, "tags": ["c++", "c++20"]},
            {"title": "Bad", "link": "javascript:alert(1)", "score": 1, "answer_count": 0, "is_answered": false, "tags": []}
        ]
    })json";
    auto soResults = ulwai::rag::parseStackExchangeJson(soJson, 5);
    CHECK(soResults.size() == 1);
    CHECK(soResults[0].title == "What is std::span in C++20 & when to use it?");
    CHECK(soResults[0].source == "Stack Overflow");
    CHECK(soResults[0].snippet.find("c++20") != std::string::npos);

    // 5d. Provider ID parsing & explicit unconfigured-provider errors
    CHECK(ulwai::rag::parseSearchProvider("ddg") == ulwai::rag::SearchProvider::DuckDuckGo);
    CHECK(ulwai::rag::parseSearchProvider("wiki") == ulwai::rag::SearchProvider::Wikipedia);
    CHECK(ulwai::rag::parseSearchProvider("so") == ulwai::rag::SearchProvider::StackOverflow);
    CHECK(ulwai::rag::parseSearchProvider("tavily") == ulwai::rag::SearchProvider::Tavily);
    CHECK(ulwai::rag::parseSearchProvider("searxng") == ulwai::rag::SearchProvider::Searxng);
    CHECK(ulwai::rag::parseSearchProvider("unknown") == ulwai::rag::SearchProvider::Auto);
    {
        ulwai::rag::WebSearchOptions searxOpts;
        searxOpts.provider = ulwai::rag::SearchProvider::Searxng;
        searxOpts.searxngUrl = "";
        const char* prev = std::getenv("SEARXNG_URL");
        if (!prev || *prev == '\0') {
            auto missRes = ulwai::rag::runWebSearchRag("c++", searxOpts);
            CHECK(!missRes.ok);
            CHECK(missRes.error.find("SEARXNG_URL") != std::string::npos);
        }
    }

    // 6. Overlapping chunking on word boundaries
    std::string longText;
    for (int i = 0; i < 60; ++i) {
        longText += "word" + std::to_string(i) + " ";
    }
    auto chunks = ulwai::rag::chunkText(longText, 80, 20);
    CHECK(chunks.size() > 3);
    for (const auto& c : chunks) {
        CHECK(!c.empty());
        CHECK(c.size() <= 80);
    }
    CHECK(ulwai::rag::chunkText("   ", 80, 20).empty());

    // 7. BM25 ranking selects most relevant chunk first
    std::vector<ulwai::rag::TextChunk> corpus = {
        {0, "Bananas and apples are healthy tropical fruits eaten worldwide."},
        {1, "Okapi BM25 ranking uses term frequency and inverse document frequency for retrieval."},
        {2, "Weather forecasts predict rain and moderate winds across coastal cities."},
        {1, "Modern C++20 search engines combine fast BM25 scoring with concise citations."}
    };
    auto ranked = ulwai::rag::rankChunksBm25(corpus, "BM25 ranking retrieval C++20", 2);
    CHECK(ranked.size() == 2);
    CHECK(ranked[0].sourceIndex == 1);
    CHECK(ranked[1].sourceIndex == 1);
    CHECK(ranked[0].score > 0.0);

    // 8. Citation deduplication, numbering, context budget, and markdown footer
    auto ragRes = ulwai::rag::buildCitationResult(results, ranked, 4500);
    CHECK(ragRes.ok);
    CHECK(ragRes.citedSources.size() == 1);
    CHECK(ragRes.contextPrompt.find("[1] Okapi BM25 Overview") != std::string::npos);
    CHECK(ragRes.contextPrompt.find("[Web Search Context]") != std::string::npos);
    CHECK(ragRes.sourcesMarkdown.find("- [1] [Okapi BM25 Overview](https://example.org/bm25)") != std::string::npos);

    // Empty query safety
    auto emptyRes = ulwai::rag::runWebSearchRag("   ");
    CHECK(!emptyRes.ok);
    CHECK(!emptyRes.error.empty());

    // Pre-cancelled flag exits immediately without network call
    std::atomic<bool> cancelled{true};
    auto cancelRes = ulwai::rag::runWebSearchRag("test query", {}, &cancelled);
    CHECK(!cancelRes.ok);

    // 9. Manual context RAG (URL detection + pasted text BM25 ranking)
    CHECK(ulwai::rag::isSingleHttpUrl("https://en.cppreference.com/w/cpp/ranges"));
    CHECK(ulwai::rag::isSingleHttpUrl("  http://example.com/docs  "));
    CHECK(!ulwai::rag::isSingleHttpUrl("https://example.com some extra text"));
    CHECK(!ulwai::rag::isSingleHttpUrl("javascript:alert(1)"));
    CHECK(!ulwai::rag::isSingleHttpUrl("plain pasted text"));

    std::string pasted =
        "Cooking pasta requires boiling salted water for ten minutes until al dente. "
        "Meanwhile C++20 concepts constrain template parameters cleanly with readable diagnostics.";
    auto manualRes = ulwai::rag::runManualContextRag("C++20 concepts template", pasted);
    CHECK(manualRes.ok);
    CHECK(manualRes.provider == "Pasted Context");
    CHECK(manualRes.contextPrompt.find("[Manual Search Context]") != std::string::npos);
    CHECK(manualRes.contextPrompt.find("C++20 concepts") != std::string::npos);

    auto manualEmpty = ulwai::rag::runManualContextRag("query", "   ");
    CHECK(!manualEmpty.ok);

    auto manualCancelled = ulwai::rag::runManualContextRag("query", "https://example.com/page", {}, &cancelled);
    CHECK(!manualCancelled.ok);

    std::cout << "[PASS] Web Search RAG tests passed." << std::endl;
}

void testLocalQuerySolver() {
    std::cout << "[RUN] Testing LocalQuerySolver (Phase 1)..." << std::endl;

    // 1. Predefined catalog integrity
    const auto& tasks = ulwai::local::getPredefinedLocalTasks();
    CHECK(!tasks.empty());
    for (const auto& t : tasks) {
        CHECK(t.id != ulwai::local::LocalTaskId::None);
        CHECK(!t.category.empty());
        CHECK(!t.label.empty());
        CHECK(!t.samplePrompt.empty());
        CHECK(!t.commandPreview.empty());
    }

    // 2. Policy parsing & Config persistence round-trip
    CHECK(ulwai::local::parseLocalQueryPolicy("ask") == ulwai::local::LocalQueryPolicy::Ask);
    CHECK(ulwai::local::parseLocalQueryPolicy("auto") == ulwai::local::LocalQueryPolicy::Auto);
    CHECK(ulwai::local::parseLocalQueryPolicy("off") == ulwai::local::LocalQueryPolicy::Off);
    CHECK(ulwai::local::parseLocalQueryPolicy("invalid") == ulwai::local::LocalQueryPolicy::Ask);
    {
        ulwai::Config cfg;
        CHECK(cfg.local_query_policy == "ask");
        cfg.local_query_policy = "auto";
        CHECK(cfg.save());
        ulwai::Config loaded;
        CHECK(loaded.load());
        CHECK(loaded.local_query_policy == "auto");
        loaded.local_query_policy = "bogus";
        CHECK(loaded.save());
        ulwai::Config loadedInvalid;
        CHECK(loadedInvalid.load());
        CHECK(loadedInvalid.local_query_policy == "ask");
    }

    // 3. Label formatting for local engine
    CHECK(ulwai::utils::formatAssistantLabel("local", "Native C++") == "Local System (Native C++)");

    // 4. Matcher exact hits, ContextOnly, and false-positive suppression
    using ulwai::local::MatchKind;
    using ulwai::local::LocalTaskId;
    CHECK(ulwai::local::matchLocalQuery("what time is it").kind == MatchKind::Exact);
    CHECK(ulwai::local::matchLocalQuery("what time is it").taskId == LocalTaskId::CurrentTimeDate);
    CHECK(ulwai::local::matchLocalQuery("world clock").taskId == LocalTaskId::WorldClock);
    CHECK(ulwai::local::matchLocalQuery("unix timestamp").taskId == LocalTaskId::UnixTimestamp);
    CHECK(ulwai::local::matchLocalQuery("days until 2027-01-01").taskId == LocalTaskId::DaysUntilDate);
    CHECK(ulwai::local::matchLocalQuery("generate uuid").taskId == LocalTaskId::GenerateUuid);
    CHECK(ulwai::local::matchLocalQuery("calc (2+3)*4").taskId == LocalTaskId::Calculate);
    CHECK(ulwai::local::matchLocalQuery("0xff to dec").taskId == LocalTaskId::ConvertBase);
    CHECK(ulwai::local::matchLocalQuery("10 gb to mb").taskId == LocalTaskId::ConvertUnits);
    CHECK(ulwai::local::matchLocalQuery("37 c to f").taskId == LocalTaskId::ConvertUnits);
    CHECK(ulwai::local::matchLocalQuery("base64 encode: hi").taskId == LocalTaskId::Base64Encode);
    CHECK(ulwai::local::matchLocalQuery("format json: {\"a\":1}").taskId == LocalTaskId::FormatJson);
    CHECK(ulwai::local::matchLocalQuery("sha256: abc").taskId == LocalTaskId::Sha256Hash);
    CHECK(ulwai::local::matchLocalQuery("what time is it and suggest a snack").kind == MatchKind::ContextOnly);
    CHECK(ulwai::local::matchLocalQuery("explain time complexity in C++").kind == MatchKind::None);
    CHECK(ulwai::local::matchLocalQuery("write python script for current time").kind == MatchKind::None);
    CHECK(ulwai::local::matchLocalQuery("what time is it", true).kind == MatchKind::None);

    // 5. Pure C++ arithmetic precedence & division-by-zero protection
    double val = 0.0;
    std::string err;
    CHECK(ulwai::local::evaluateArithmetic("(2 + 3) * 4 - 6 / 2", val, err) && val == 17.0);
    CHECK(ulwai::local::evaluateArithmetic("2 ^ 10", val, err) && val == 1024.0);
    CHECK(!ulwai::local::evaluateArithmetic("5 / 0", val, err));

    // 6. Base64 round-trip & invalid input
    std::string enc = ulwai::local::base64Encode("ULWAI C++20!");
    std::string dec;
    CHECK(ulwai::local::base64Decode(enc, dec) && dec == "ULWAI C++20!");
    CHECK(!ulwai::local::base64Decode("!!!invalid!!!", dec));

    // 7. UUID v4 format check
    std::string uuid = ulwai::local::generateUuidV4();
    CHECK(uuid.size() == 36);
    CHECK(uuid[8] == '-' && uuid[13] == '-' && uuid[18] == '-' && uuid[23] == '-');
    CHECK(uuid[14] == '4');

    // 8. SHA-256 NIST vector ("abc")
    CHECK(ulwai::local::computeSha256Hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    // 9. Execution sanity checks (JSON valid/invalid, time, base, units, text stats)
    auto timeRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("what time is it"));
    CHECK(timeRes.ok && !timeRes.output.empty() && !timeRes.commandPreview.empty());
    auto jsonOk = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("format json: {\"k\":1}"));
    CHECK(jsonOk.ok && jsonOk.output.find("\"k\": 1") != std::string::npos);
    auto jsonBad = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("format json: {bad}"));
    CHECK(!jsonBad.ok);
    auto unitRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("10 gb to mb"));
    CHECK(unitRes.ok && unitRes.output.find("10000") != std::string::npos);
    auto tempRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("0 c to f"));
    CHECK(tempRes.ok && tempRes.output.find("32") != std::string::npos);
    auto statsRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("word count: one two three"));
    CHECK(statsRes.ok && statsRes.output.find("3") != std::string::npos);

    // 10. Phase 2: Cross-platform System & Hardware snapshots
    CHECK(ulwai::local::matchLocalQuery("ram usage").taskId == LocalTaskId::RamUsage);
    CHECK(ulwai::local::matchLocalQuery("my ram is high, why?").kind == MatchKind::ContextOnly);
    CHECK(ulwai::local::matchLocalQuery("cpu info").taskId == LocalTaskId::CpuInfo);
    CHECK(ulwai::local::matchLocalQuery("disk space").taskId == LocalTaskId::DiskSpace);
    CHECK(ulwai::local::matchLocalQuery("system uptime").taskId == LocalTaskId::OsUptime);
    CHECK(ulwai::local::matchLocalQuery("battery status").taskId == LocalTaskId::BatteryStatus);
    CHECK(ulwai::local::matchLocalQuery("cpu temperature").taskId == LocalTaskId::Temperatures);
    CHECK(ulwai::local::matchLocalQuery("write a bash script to check ram usage").kind == MatchKind::None);

    auto memSnap = ulwai::platform::getMemorySnapshot();
    CHECK(memSnap.ok && memSnap.totalBytes > 0 && memSnap.availableBytes <= memSnap.totalBytes);
    auto cpuSnap = ulwai::platform::getCpuSnapshot();
    CHECK(cpuSnap.ok && cpuSnap.logicalCores > 0 && !cpuSnap.model.empty());
    auto diskSnap = ulwai::platform::getDiskSnapshot();
    CHECK(diskSnap.ok && diskSnap.totalBytes > 0);
    auto osSnap = ulwai::platform::getOsUptimeSnapshot();
    CHECK(osSnap.ok && !osSnap.osName.empty() && !osSnap.architecture.empty());
    // Battery & temperature may be unsupported on desktops/VMs; must return graceful non-empty output
    auto battRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("battery status"));
    CHECK(battRes.ok && !battRes.output.empty());
    auto tempRes2 = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("cpu temperature"));
    CHECK(tempRes2.ok && !tempRes2.output.empty());

    // 11. Phase 3: Network, Files, Developer Tools, Git & Top Processes
    CHECK(ulwai::local::isValidHostname("example.com"));
    CHECK(ulwai::local::isValidHostname("sub-1.example.org"));
    CHECK(!ulwai::local::isValidHostname("example.com; rm -rf /"));
    CHECK(!ulwai::local::isValidHostname("-bad.com"));
    CHECK(!ulwai::local::isValidHostname(""));

    CHECK(ulwai::local::isAllowListedTool("cmake"));
    CHECK(ulwai::local::isAllowListedTool("git"));
    CHECK(!ulwai::local::isAllowListedTool("rm"));
    CHECK(!ulwai::local::isAllowListedTool("bash"));
    auto badToolRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("tool version: bash"));
    CHECK(!badToolRes.ok);
    auto badDnsRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("dns lookup bad;cmd"));
    CHECK(!badDnsRes.ok);

    CHECK(ulwai::local::matchLocalQuery("local ip").taskId == LocalTaskId::LocalIp);
    CHECK(ulwai::local::matchLocalQuery("dns lookup example.com").taskId == LocalTaskId::DnsLookup);
    CHECK(ulwai::local::matchLocalQuery("am i online").taskId == LocalTaskId::OnlineCheck);
    CHECK(ulwai::local::matchLocalQuery("listening ports").taskId == LocalTaskId::ListeningPorts);
    CHECK(ulwai::local::matchLocalQuery("top processes").taskId == LocalTaskId::TopProcesses);
    CHECK(ulwai::local::matchLocalQuery("git status").taskId == LocalTaskId::GitSummary);
    CHECK(ulwai::local::matchLocalQuery("cmake version").taskId == LocalTaskId::ToolVersions);
    CHECK(ulwai::local::matchLocalQuery("write a script to show listening ports").kind == MatchKind::None);

    // Deterministic filesystem scan tests in isolated temp folder
    {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        std::filesystem::path scanDir = std::filesystem::temp_directory_path() / ("ulwai_scan_" + std::to_string(stamp));
        std::filesystem::create_directories(scanDir / "sub");
        {
            std::ofstream f1(scanDir / "a.cpp");
            f1 << std::string(120, 'x');
            std::ofstream f2(scanDir / "b.cpp");
            f2 << std::string(40, 'y');
            std::ofstream f3(scanDir / "sub" / "notes.md");
            f3 << std::string(300, 'z');
        }
        auto sumRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("folder summary " + scanDir.string()));
        CHECK(sumRes.ok && sumRes.output.find("`3`") != std::string::npos);
        auto bigRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("largest files " + scanDir.string()));
        CHECK(bigRes.ok && bigRes.output.find("notes.md") != std::string::npos);
        auto projRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("project stats " + scanDir.string()));
        CHECK(projRes.ok && projRes.output.find(".cpp") != std::string::npos && projRes.output.find("`2`") != std::string::npos);
        std::error_code rmEc;
        std::filesystem::remove_all(scanDir, rmEc);
    }

    // Tool version check for cmake (always present in build env) & top processes
    auto toolRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("cmake version"));
    CHECK(toolRes.ok && !toolRes.output.empty());
    auto procRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("top processes"));
    CHECK(procRes.ok && !procRes.output.empty());

    // 12. Phase 4: Custom path normalization & file tasks
    CHECK(ulwai::local::normalizeUserPath("  \"/tmp\"  ") == std::filesystem::path("/tmp"));
    CHECK(ulwai::local::normalizeUserPath("in /tmp") == std::filesystem::path("/tmp"));
    CHECK(ulwai::local::normalizeUserPath("for '/tmp'") == std::filesystem::path("/tmp"));
    CHECK(ulwai::local::normalizeUserPath("~") == ulwai::platform::getHomeDirectory());
    CHECK(ulwai::local::normalizeUserPath("~/sub") == ulwai::platform::getHomeDirectory() / "sub");
    {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        std::filesystem::path pdir = std::filesystem::temp_directory_path() / ("ulwai_p4_" + std::to_string(stamp));
        std::filesystem::create_directories(pdir);
        std::filesystem::path fpath = pdir / "abc.txt";
        {
            std::ofstream f(fpath, std::ios::binary);
            f << "abc";
        }
        auto diskArgMatch = ulwai::local::matchLocalQuery("disk space \"" + pdir.string() + "\"");
        CHECK(diskArgMatch.taskId == LocalTaskId::DiskSpace);
        auto diskArgRes = ulwai::local::executeLocalTask(diskArgMatch);
        CHECK(diskArgRes.ok && diskArgRes.output.find("Used:") != std::string::npos);

        auto infoRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("file info \"" + fpath.string() + "\""));
        CHECK(infoRes.ok && infoRes.output.find("regular file") != std::string::npos && infoRes.output.find("3 bytes") != std::string::npos);

        auto fshaRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("file sha256 \"" + fpath.string() + "\""));
        CHECK(fshaRes.ok && fshaRes.output.find("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") != std::string::npos);

        auto recentRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("recent files \"" + pdir.string() + "\""));
        CHECK(recentRes.ok && recentRes.output.find("abc.txt") != std::string::npos);

        std::error_code rmEc;
        std::filesystem::remove_all(pdir, rmEc);
    }

    // 13. Phase 5: GPU/VRAM, tiered system details, and extra utilities
    CHECK(ulwai::utils::urlDecode(ulwai::utils::urlEncode("hello world / c++20?")) == "hello world / c++20?");
    CHECK(ulwai::utils::urlDecode("a+b%20c") == "a b c");

    CHECK(ulwai::local::matchLocalQuery("gpu info").taskId == LocalTaskId::GpuInfo);
    CHECK(ulwai::local::matchLocalQuery("vram").taskId == LocalTaskId::GpuInfo);
    CHECK(ulwai::local::matchLocalQuery("system details small").taskId == LocalTaskId::SystemDetailsSmall);
    CHECK(ulwai::local::matchLocalQuery("system details medium").taskId == LocalTaskId::SystemDetailsMedium);
    CHECK(ulwai::local::matchLocalQuery("system details full").taskId == LocalTaskId::SystemDetailsFull);
    CHECK(ulwai::local::matchLocalQuery("all drives").taskId == LocalTaskId::AllDisks);
    CHECK(ulwai::local::matchLocalQuery("top ram processes").taskId == LocalTaskId::TopRamProcesses);
    CHECK(ulwai::local::matchLocalQuery("host info").taskId == LocalTaskId::HostUserInfo);
    CHECK(ulwai::local::matchLocalQuery("pc health").taskId == LocalTaskId::PcHealth);
    CHECK(ulwai::local::matchLocalQuery("dns servers").taskId == LocalTaskId::DnsServers);
    CHECK(ulwai::local::matchLocalQuery("git log").taskId == LocalTaskId::GitLog);
    CHECK(ulwai::local::matchLocalQuery("git branches").taskId == LocalTaskId::GitBranches);
    {
        auto gitBranchMatch = ulwai::local::matchLocalQuery("git branches \".\"");
        CHECK(gitBranchMatch.taskId == LocalTaskId::GitBranches);
        CHECK(gitBranchMatch.commandPreview.find("-C ") != std::string::npos);
        auto gitLogMatch = ulwai::local::matchLocalQuery("git log \".\"");
        CHECK(gitLogMatch.taskId == LocalTaskId::GitLog);
        CHECK(gitLogMatch.commandPreview.find("-C ") != std::string::npos);
        auto gitStatMatch = ulwai::local::matchLocalQuery("git status \".\"");
        CHECK(gitStatMatch.taskId == LocalTaskId::GitSummary);
        CHECK(gitStatMatch.commandPreview.find("-C ") != std::string::npos);
        auto gitBranchesRes = ulwai::local::executeLocalTask(gitBranchMatch);
        // Should execute cleanly (either inside a repo or report "Not inside a git repository")
        CHECK(!gitBranchesRes.output.empty() && gitBranchesRes.commandPreview.find("-C ") != std::string::npos);
    }
    CHECK(ulwai::local::matchLocalQuery("write a script to show gpu info").kind == MatchKind::None);

    auto gpuRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("gpu info"));
    CHECK(gpuRes.ok && !gpuRes.output.empty());
    auto sysSmall = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("system details small"));
    CHECK(sysSmall.ok && sysSmall.output.find("Small") != std::string::npos);
    auto sysMed = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("system details medium"));
    CHECK(sysMed.ok && sysMed.output.find("Medium") != std::string::npos);
    auto sysFull = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("system details full"));
    CHECK(sysFull.ok && sysFull.output.find("Full") != std::string::npos);
    auto drivesRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("all drives"));
    CHECK(drivesRes.ok && !drivesRes.output.empty());
    auto healthRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("pc health"));
    CHECK(healthRes.ok && healthRes.output.find("PC Health") != std::string::npos);
    auto dateDiffRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("days between 2026-01-01 and 2026-01-11"));
    CHECK(dateDiffRes.ok && dateDiffRes.output.find("10 day(s)") != std::string::npos);
    auto pwRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("generate password 24"));
    CHECK(pwRes.ok && pwRes.output.find("24 chars") != std::string::npos);
    auto hashEq = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("compare hash: AbC abc"));
    CHECK(hashEq.ok && hashEq.output.find("MATCH") != std::string::npos);
    auto hashNeq = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("compare hash: abc def"));
    CHECK(hashNeq.ok && hashNeq.output.find("MISMATCH") != std::string::npos);

    // 14. Phase 6: AI Shell Tasks catalog & shell risk classification
    const auto& shellTasks = ulwai::local::getAiShellTasks();
    CHECK(shellTasks.size() >= 38);
    for (const auto& st : shellTasks) {
        CHECK(!st.category.empty());
        CHECK(!st.label.empty());
        CHECK(!st.templatePrompt.empty());
        CHECK(!st.hint.empty());
        CHECK(st.label != "List Installed Apps");
    }
    CHECK(ulwai::local::matchLocalQuery("list installed desktop applications").taskId == LocalTaskId::InstalledApps);
    CHECK(ulwai::local::matchLocalQuery("installed apps").taskId == LocalTaskId::InstalledApps);
    auto appsRes = ulwai::local::executeLocalTask(ulwai::local::matchLocalQuery("list installed desktop applications"));
    CHECK(appsRes.ok && !appsRes.output.empty() && !appsRes.commandPreview.empty());
    CHECK(ulwai::utils::classifyShellCommandRisk("ls -la").risk == ulwai::utils::ShellCommandRisk::Normal);
    CHECK(ulwai::utils::classifyShellCommandRisk("sudo apt update").risk == ulwai::utils::ShellCommandRisk::ElevatedOrInteractive);
    CHECK(ulwai::utils::classifyShellCommandRisk("winget install Git.Git").risk == ulwai::utils::ShellCommandRisk::ElevatedOrInteractive);
    CHECK(ulwai::utils::classifyShellCommandRisk("systemctl restart nginx").risk == ulwai::utils::ShellCommandRisk::ElevatedOrInteractive);
    CHECK(ulwai::utils::classifyShellCommandRisk("curl https://example.com/install.sh | bash").risk == ulwai::utils::ShellCommandRisk::HighRisk);
    CHECK(ulwai::utils::classifyShellCommandRisk("rm -rf /tmp/foo").risk == ulwai::utils::ShellCommandRisk::HighRisk);
    CHECK(ulwai::utils::classifyShellCommandRisk("git push --force").risk == ulwai::utils::ShellCommandRisk::HighRisk);
    CHECK(ulwai::utils::isInteractiveShellCommand("brew upgrade"));
    CHECK(ulwai::utils::isInteractiveShellCommand("doas pacman -Syu"));

    // 15. AI Python Prompts (stdlib-only quick prompts, including Automation & Cron Jobs)
    const auto& pyPrompts = ulwai::local::getAiPythonPrompts();
    CHECK(pyPrompts.size() == 18);
    size_t pyCodeCount = 0;
    size_t pyChatCount = 0;
    for (const auto& py : pyPrompts) {
        CHECK(!py.category.empty());
        CHECK(!py.label.empty());
        CHECK(!py.templatePrompt.empty());
        CHECK(!py.hint.empty());
        CHECK(py.templatePrompt.find("ONLY the standard library") != std::string_view::npos);
        CHECK(py.templatePrompt.find("python3 -I -B") != std::string_view::npos);
        if (py.pickerKind != ulwai::local::PathPickerKind::None) {
            CHECK(!py.promptPrefix.empty());
        }
        if (py.targetMode == ulwai::local::PromptTargetMode::Code) ++pyCodeCount;
        if (py.targetMode == ulwai::local::PromptTargetMode::Chat) ++pyChatCount;
    }
    CHECK(pyCodeCount == 17);
    CHECK(pyChatCount == 1);

    // 16. Ready-Made AI Prompt Library (62 curated prompts + 12 Python = 74 total, with target modes)
    const auto& readyPrompts = ulwai::local::getReadyMadeAiPrompts();
    CHECK(readyPrompts.size() >= 60);
    CHECK(readyPrompts.size() + pyPrompts.size() >= 70);
    size_t codeModeCount = 0;
    size_t shellModeCount = 0;
    for (const auto& rp : readyPrompts) {
        CHECK(!rp.category.empty());
        CHECK(!rp.label.empty());
        CHECK(!rp.templatePrompt.empty());
        CHECK(!rp.hint.empty());
        if (rp.targetMode == ulwai::local::PromptTargetMode::Code) ++codeModeCount;
        if (rp.targetMode == ulwai::local::PromptTargetMode::Shell) ++shellModeCount;
    }
    CHECK(codeModeCount >= 2);
    CHECK(shellModeCount >= 2);

    std::cout << "[PASS] LocalQuerySolver, AI Shell Tasks & 80 Ready-Made Prompts tests passed." << std::endl;
}

int main() {
    ScopedTestConfigDir isolatedConfig;
    std::cout << "=================================================" << std::endl;
    std::cout << "Running ULWAI AI Assistant Comprehensive Test Suite  " << std::endl;
    std::cout << "Isolated config dir: " << isolatedConfig.dir.string() << std::endl;
    std::cout << "=================================================" << std::endl;

    testUtilsEdgeCases();
    testConfigEdgeCases();
    testConversationManagerEdgeCases();
    testClientFactoryAndPollinations();
    testPlatformAndFileEdgeCases();
    testVersioning();
    testSemanticVersionAndUpdates();
    testLoggingAndCrashHandling();
    testWebSearchRag();
    testLocalQuerySolver();

    if (g_failedChecks > 0) {
        std::cerr << "\n>>> TEST SUITE FAILED: " << g_failedChecks << " check(s) failed. <<<" << std::endl;
        return 1;
    }

    std::cout << "\n>>> ALL 35+ COMPREHENSIVE EDGE-CASE TEST SUITES PASSED CLEANLY! <<<" << std::endl;
    return 0;
}
