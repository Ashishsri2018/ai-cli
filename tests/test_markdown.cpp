#include "test_runner.hpp"
#include "ai/markdown.hpp"

#include <sstream>

using namespace ai;

AI_TEST(MarkdownHeadingsAndEmphasis) {
    md::Options options;
    options.width = 20;
    std::string out = md::render("# Title\n\n**bold** and *italic* and `code` and ~~gone~~\n", options);
    ASSERT_TRUE(out.find("# ") == std::string::npos);
    ASSERT_TRUE(out.find("Title") != std::string::npos);
    ASSERT_TRUE(out.find("**") == std::string::npos);
    ASSERT_TRUE(out.find("bold and italic and code and gone") != std::string::npos);
}

AI_TEST(MarkdownListsAndQuotes) {
    std::string out = md::render("1. first\n2. second\n\n- alpha\n- beta\n\n> quoted\n", {});
    ASSERT_TRUE(out.find("1. first") != std::string::npos);
    ASSERT_TRUE(out.find("2. second") != std::string::npos);
    ASSERT_TRUE(out.find("\u2022 alpha") != std::string::npos);
    ASSERT_TRUE(out.find("\u2022 beta") != std::string::npos);
    ASSERT_TRUE(out.find("| quoted") != std::string::npos);
    ASSERT_TRUE(out.find("- alpha") == std::string::npos);
}

AI_TEST(MarkdownCodeFence) {
    std::string out = md::render("```cpp\nint x = 1;\n```\n", {});
    ASSERT_TRUE(out.find("```") == std::string::npos);
    ASSERT_TRUE(out.find("  int x = 1;") != std::string::npos);
}

AI_TEST(MarkdownUnclosedCodeFence) {
    std::string out = md::render("```\ncode\n", {});
    ASSERT_TRUE(out.find("```") == std::string::npos);
    ASSERT_TRUE(out.find("  code") != std::string::npos);
}

AI_TEST(MarkdownHeadingClosingHashes) {
    std::string out = md::render("## Title ##\n", {});
    ASSERT_TRUE(out.find("##") == std::string::npos);
    ASSERT_TRUE(out.find("Title") != std::string::npos);
}

AI_TEST(MarkdownHorizontalRule) {
    md::Options options;
    options.width = 12;
    std::string out = md::render("---\n", options);
    ASSERT_TRUE(out.find("\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500") != std::string::npos);
    ASSERT_TRUE(out.find("-") == std::string::npos);
}

AI_TEST(MarkdownColorAndLinks) {
    md::Options options;
    options.color = true;
    std::string out = md::render("**bold** `code` [site](https://example.com)\n", options);
    ASSERT_TRUE(out.find("\033[1m") != std::string::npos);
    ASSERT_TRUE(out.find("\033[1;36m") != std::string::npos);
    ASSERT_TRUE(out.find("\033[4") != std::string::npos);
    ASSERT_TRUE(out.find("\033]8;;https://example.com\033\\") != std::string::npos);
    ASSERT_TRUE(out.find("**") == std::string::npos);
    ASSERT_TRUE(out.find("`") == std::string::npos);
}

AI_TEST(MarkdownLinkWithoutColor) {
    std::string out = md::render("[docs](https://example.com)\n", {});
    ASSERT_TRUE(out.find("docs (https://example.com)") != std::string::npos);
    ASSERT_TRUE(out.find("\033") == std::string::npos);
}

AI_TEST(MarkdownSanitizesTerminalEscapes) {
    std::string out = md::render("hello \033[31mred\033[0m & \033]0;pwn\a\n", {});
    ASSERT_TRUE(out.find("\033") == std::string::npos);
    ASSERT_TRUE(out.find("[31m") == std::string::npos);
    ASSERT_TRUE(out.find("]0;pwn") == std::string::npos);
    ASSERT_TRUE(out.find("hello red &") != std::string::npos);
}

AI_TEST(MarkdownStreamingMatchesWholeRender) {
    md::Options options;
    options.color = true;
    std::string text = "# Heading\n\nSome **bold** text and a `span`.\n\n- one\n- two\n\n```\ncode\n```\n";
    std::string expected = md::render(text, options);

    std::ostringstream stream;
    md::Renderer renderer(stream, options);
    for (char c : text) renderer.feed(std::string(1, c));
    renderer.finish();
    ASSERT_STREQ(stream.str(), expected);
}
