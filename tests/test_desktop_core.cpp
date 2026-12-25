// tests/test_desktop_core.cpp — Unit tests for pure desktop Markdown AST, UTF-8 TextEditor,
// and Parallel Run / CodingThread trace value models.

#define CATCH_CONFIG_MAIN

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include <oran/core/enum_names.hpp>

#include "doc/doc_text_util.hpp"
#include "doc/iui_ast.hpp"
#include "doc/iui_layout.hpp"
#include "doc/iui_rich_text.hpp"
#include "doc/markdown_ast.hpp"
#include "doc/markdown_layout.hpp"
#include "doc/math_ast.hpp"
#include "doc/math_layout.hpp"
#include "doc/mermaid_ast.hpp"
#include "doc/mermaid_layout.hpp"
#include "doc/scene_primitives.hpp"
#include "model/companion.hpp"
#include "model/intents.hpp"
#include "model/parallel_run_ops.hpp"
#include "model/prefs.hpp"
#include "model/renderer_info.hpp"
#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "text/text_shaping.hpp"
#include "ui/motion.hpp"
#include "ui/stream_reveal.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace iui = orangutan::vkui::iui;
namespace md = orangutan::vkui::md;
using orangutan::vkui::ByteRange;
using orangutan::vkui::LineCol;
using orangutan::vkui::TextEditor;

namespace {

[[nodiscard]] std::string join_line_tokens(const md::CodeLine& line, std::string_view source) {
  std::string out;
  for (const md::CodeToken& tok : line.tokens) {
    out.append(tok.slice(source));
  }
  return out;
}

[[nodiscard]] bool
has_token(const std::vector<md::CodeLine>& lines, std::string_view source, md::TokenKind kind, std::string_view text) {
  return std::ranges::any_of(lines, [source, kind, text](const md::CodeLine& line) {
    return std::ranges::any_of(line.tokens, [source, kind, text](const md::CodeToken& tok) {
      return tok.kind == kind && tok.slice(source) == text;
    });
  });
}

[[nodiscard]] std::vector<std::string_view> split_raw_lines(std::string_view code) {
  std::vector<std::string_view> lines;
  std::size_t start = 0;
  while (start < code.size()) {
    const std::size_t nl = code.find('\n', start);
    if (nl == std::string_view::npos) {
      lines.push_back(code.substr(start));
      break;
    }
    lines.push_back(code.substr(start, nl - start));
    start = nl + 1;
  }
  return lines;
}

void verify_lossless_tokenization(std::string_view code,
                                  std::string_view lang,
                                  const std::vector<md::CodeLine>& lines) {
  const std::vector<std::string_view> raw = split_raw_lines(code);
  REQUIRE(lines.size() == raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    INFO("lang=" << lang << " line=" << i);
    REQUIRE(join_line_tokens(lines[i], code) == raw[i]);
  }
}

[[nodiscard]] bool is_valid_utf8_string(std::string_view s) noexcept {
  std::size_t i = 0;
  while (i < s.size()) {
    const unsigned char b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80U) {
      ++i;
    } else if ((b0 & 0xE0U) == 0xC0U) {
      if (i + 1 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0U) != 0x80U) {
        return false;
      }
      i += 2;
    } else if ((b0 & 0xF0U) == 0xE0U) {
      if (i + 2 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0U) != 0x80U ||
          (static_cast<unsigned char>(s[i + 2]) & 0xC0U) != 0x80U) {
        return false;
      }
      i += 3;
    } else if ((b0 & 0xF8U) == 0xF0U) {
      if (i + 3 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0U) != 0x80U ||
          (static_cast<unsigned char>(s[i + 2]) & 0xC0U) != 0x80U ||
          (static_cast<unsigned char>(s[i + 3]) & 0xC0U) != 0x80U) {
        return false;
      }
      i += 4;
    } else {
      return false;
    }
  }
  return true;
}

}  // namespace

// ===========================================================================
// Markdown AST & Syntax Tokenizer tests
// ===========================================================================

TEST_CASE("Markdown fnv1a_64 hash is deterministic and stored on Document", "[unit][desktop-core][markdown]") {
  constexpr auto h1 = md::fnv1a_64("hello world");
  constexpr auto h2 = md::fnv1a_64("hello world");
  constexpr auto h3 = md::fnv1a_64("hello world!");
  STATIC_REQUIRE(h1 == h2);
  STATIC_REQUIRE(h1 != h3);

  const md::Document doc = md::parse("# Title\n\nBody");
  REQUIRE(doc.source_hash == md::fnv1a_64("# Title\n\nBody"));
}

TEST_CASE("Markdown headings H1-H6, closing hashes, and non-heading hashtags", "[unit][desktop-core][markdown]") {
  const std::string_view src = "# H1\n"
                               "## H2 ##\n"
                               "### **Bold** H3\n"
                               "###### H6\n"
                               "####### Seven is paragraph\n"
                               "#hashtag is not a heading\n";

  const md::Document doc = md::parse(src);
  REQUIRE(doc.blocks.size() == 5);

  const auto* h1 = doc.blocks[0].as<md::Heading>();
  REQUIRE(h1 != nullptr);
  REQUIRE(h1->level == 1);
  REQUIRE(md::plain_text(h1->spans) == "H1");

  const auto* h2 = doc.blocks[1].as<md::Heading>();
  REQUIRE(h2 != nullptr);
  REQUIRE(h2->level == 2);
  REQUIRE(md::plain_text(h2->spans) == "H2");

  const auto* h3 = doc.blocks[2].as<md::Heading>();
  REQUIRE(h3 != nullptr);
  REQUIRE(h3->level == 3);
  REQUIRE(h3->spans.size() == 2);
  REQUIRE(h3->spans[0].kind == md::InlineKind::bold);
  REQUIRE(h3->spans[0].text == "Bold");
  REQUIRE(h3->spans[1].text == " H3");

  const auto* h6 = doc.blocks[3].as<md::Heading>();
  REQUIRE(h6 != nullptr);
  REQUIRE(h6->level == 6);
  REQUIRE(md::plain_text(h6->spans) == "H6");

  const auto* para = doc.blocks[4].as<md::Paragraph>();
  REQUIRE(para != nullptr);
  REQUIRE(md::plain_text(para->spans) == "####### Seven is paragraph\n#hashtag is not a heading");
}

TEST_CASE("Markdown inline formatting, breaks, escapes, and intraword underscores", "[unit][desktop-core][markdown]") {
  SECTION("Emphasis, strikethrough, inline code, and nested bold+italic") {
    const auto spans = md::parse_inlines("a **bold** *italic* ***both*** ~~del~~ `code` and **hi *there*!**");
    REQUIRE(spans.size() == 14);
    REQUIRE(spans[0].kind == md::InlineKind::text);
    REQUIRE(spans[0].text == "a ");
    REQUIRE(spans[1].kind == md::InlineKind::bold);
    REQUIRE(spans[1].text == "bold");
    REQUIRE(spans[3].kind == md::InlineKind::italic);
    REQUIRE(spans[3].text == "italic");
    REQUIRE(spans[5].kind == md::InlineKind::bold_italic);
    REQUIRE(spans[5].text == "both");
    REQUIRE(spans[7].kind == md::InlineKind::strikethrough);
    REQUIRE(spans[7].text == "del");
    REQUIRE(spans[9].kind == md::InlineKind::inline_code);
    REQUIRE(spans[9].text == "code");
    REQUIRE(spans[10].text == " and ");
    REQUIRE(spans[11].kind == md::InlineKind::bold);
    REQUIRE(spans[11].text == "hi ");
    REQUIRE(spans[12].kind == md::InlineKind::bold_italic);
    REQUIRE(spans[12].text == "there");
    REQUIRE(spans[13].kind == md::InlineKind::bold);
    REQUIRE(spans[13].text == "!");

    // Nested bold inside italic and combined "***" closers.
    const auto nested1 = md::parse_inlines("*a **b** c*");
    REQUIRE(nested1.size() == 3);
    REQUIRE(nested1[0].kind == md::InlineKind::italic);
    REQUIRE(nested1[0].text == "a ");
    REQUIRE(nested1[1].kind == md::InlineKind::bold_italic);
    REQUIRE(nested1[1].text == "b");
    REQUIRE(nested1[2].kind == md::InlineKind::italic);
    REQUIRE(nested1[2].text == " c");

    const auto nested2 = md::parse_inlines("**a *b***");
    REQUIRE(nested2.size() == 2);
    REQUIRE(nested2[0].kind == md::InlineKind::bold);
    REQUIRE(nested2[0].text == "a ");
    REQUIRE(nested2[1].kind == md::InlineKind::bold_italic);
    REQUIRE(nested2[1].text == "b");

    const auto nested3 = md::parse_inlines("*a **b***");
    REQUIRE(nested3.size() == 2);
    REQUIRE(nested3[0].kind == md::InlineKind::italic);
    REQUIRE(nested3[0].text == "a ");
    REQUIRE(nested3[1].kind == md::InlineKind::bold_italic);
    REQUIRE(nested3[1].text == "b");
  }

  SECTION("Multi-backtick code span and intraword snake_case underscores") {
    const auto spans = md::parse_inlines("Use `` `raw` `` with my_snake_case_name and _real italic_.");
    REQUIRE(spans.size() == 5);
    REQUIRE(spans[1].kind == md::InlineKind::inline_code);
    REQUIRE(spans[1].text == "`raw`");
    REQUIRE(spans[2].kind == md::InlineKind::text);
    REQUIRE(spans[2].text == " with my_snake_case_name and ");
    REQUIRE(spans[3].kind == md::InlineKind::italic);
    REQUIRE(spans[3].text == "real italic");
  }

  SECTION("Soft breaks, hard breaks, and backslash escapes") {
    const auto spans = md::parse_inlines("line1\nline2  \nline3\\\n\\*literal\\*");
    REQUIRE(spans.size() == 7);
    REQUIRE(spans[0].text == "line1");
    REQUIRE(spans[1].kind == md::InlineKind::soft_break);
    REQUIRE(spans[2].text == "line2");
    REQUIRE(spans[3].kind == md::InlineKind::hard_break);
    REQUIRE(spans[4].text == "line3");
    REQUIRE(spans[5].kind == md::InlineKind::hard_break);
    REQUIRE(spans[6].kind == md::InlineKind::text);
    REQUIRE(spans[6].text == "*literal*");
  }
}

TEST_CASE("Markdown links and bare URL auto-linking including CJK context", "[unit][desktop-core][markdown]") {
  SECTION("Korean message with bare HTTPS URL") {
    const std::string_view msg =
        "이모지 키보드 시안 8개를 Workspace에 올렸어요: https://opgg.work/s/opgg/artifacts/KWe3VnNgRsxV";
    const auto spans = md::parse_inlines(msg);
    REQUIRE(spans.size() == 2);
    REQUIRE(spans[0].kind == md::InlineKind::text);
    REQUIRE(spans[0].text == "이모지 키보드 시안 8개를 Workspace에 올렸어요: ");
    REQUIRE(spans[1].kind == md::InlineKind::link);
    REQUIRE(spans[1].text == "https://opgg.work/s/opgg/artifacts/KWe3VnNgRsxV");
    REQUIRE(spans[1].url == "https://opgg.work/s/opgg/artifacts/KWe3VnNgRsxV");
  }

  SECTION("Balanced parens, trailing punctuation, CJK adjacency, and explicit links") {
    const auto spans = md::parse_inlines(
        "参考https://en.wikipedia.org/wiki/C_(programming_language). Also [Orangutan](https://oran.dev) and "
        "<http://localhost:8080/health>.");
    std::vector<md::InlineSpan> links;
    for (const auto& s : spans) {
      if (s.kind == md::InlineKind::link) {
        links.push_back(s);
      }
    }
    REQUIRE(links.size() == 3);
    REQUIRE(links[0].url == "https://en.wikipedia.org/wiki/C_(programming_language)");
    REQUIRE(links[1].text == "Orangutan");
    REQUIRE(links[1].url == "https://oran.dev");
    REQUIRE(links[2].url == "http://localhost:8080/health");
  }

  SECTION("Bare scheme without host is not linked, and URL inside inline code is not linked") {
    const auto spans = md::parse_inlines("bare https:// and `https://code.example.com`");
    for (const auto& s : spans) {
      REQUIRE(s.kind != md::InlineKind::link);
    }
  }
}

TEST_CASE("Markdown thematic breaks, blockquotes, lists, task lists, and nested blocks",
          "[unit][desktop-core][markdown]") {
  const std::string_view src = "---\n"
                               "***\n"
                               "___\n"
                               "\n"
                               "> Outer quote\n"
                               "> > Nested **quote**\n"
                               "\n"
                               "- [x] Ship Vulkan renderer\n"
                               "- [ ] Wire Markdown AST\n"
                               "  - Nested bullet A\n"
                               "  - Nested bullet B\n"
                               "- Normal item\n"
                               "  ```cpp\n"
                               "  int n = 42;\n"
                               "  ```\n"
                               "\n"
                               "3. Third item\n"
                               "4. Fourth item\n";

  const md::Document doc = md::parse(src);
  REQUIRE(doc.blocks.size() == 6);
  REQUIRE(doc.blocks[0].is<md::ThematicBreak>());
  REQUIRE(doc.blocks[1].is<md::ThematicBreak>());
  REQUIRE(doc.blocks[2].is<md::ThematicBreak>());

  const auto* quote = doc.blocks[3].as<md::Blockquote>();
  REQUIRE(quote != nullptr);
  REQUIRE(quote->blocks.size() == 2);
  REQUIRE(quote->blocks[0].is<md::Paragraph>());
  const auto* inner_quote = quote->blocks[1].as<md::Blockquote>();
  REQUIRE(inner_quote != nullptr);
  REQUIRE(inner_quote->blocks.size() == 1);
  REQUIRE(md::plain_text(inner_quote->blocks[0].as<md::Paragraph>()->spans) == "Nested quote");

  const auto* ul = doc.blocks[4].as<md::List>();
  REQUIRE(ul != nullptr);
  REQUIRE_FALSE(ul->ordered);
  REQUIRE(ul->items.size() == 3);
  REQUIRE(ul->items[0].checked == std::optional<bool>{true});
  REQUIRE(md::plain_text(ul->items[0].spans) == "Ship Vulkan renderer");
  REQUIRE(ul->items[1].checked == std::optional<bool>{false});
  REQUIRE(ul->items[1].children.size() == 1);
  const auto* nested_list = ul->items[1].children[0].as<md::List>();
  REQUIRE(nested_list != nullptr);
  REQUIRE(nested_list->items.size() == 2);
  REQUIRE(md::plain_text(nested_list->items[0].spans) == "Nested bullet A");

  REQUIRE_FALSE(ul->items[2].checked.has_value());
  REQUIRE(ul->items[2].children.size() == 1);
  const auto* nested_code = ul->items[2].children[0].as<md::CodeBlock>();
  REQUIRE(nested_code != nullptr);
  REQUIRE(nested_code->language == "cpp");
  REQUIRE(nested_code->code == "int n = 42;");

  const auto* ol = doc.blocks[5].as<md::List>();
  REQUIRE(ol != nullptr);
  REQUIRE(ol->ordered);
  REQUIRE(ol->start_index == 3);
  REQUIRE(ol->items.size() == 2);
  REQUIRE(md::plain_text(ol->items[0].spans) == "Third item");
}

TEST_CASE("Markdown GFM tables with alignments, inline formatting, and escaped pipes",
          "[unit][desktop-core][markdown]") {
  const std::string_view src = "| Agent | Tokens | Cost |\n"
                               "| :--- | :---: | ---: |\n"
                               "| **Oran** | `457.2K` | $1.24 |\n"
                               "| Scout | a \\| b | $0.42 |\n"
                               "| Moss | `x | y` |\n";

  const md::Document doc = md::parse(src);
  REQUIRE(doc.blocks.size() == 1);
  const auto* tbl = doc.blocks[0].as<md::Table>();
  REQUIRE(tbl != nullptr);
  REQUIRE(tbl->headers.size() == 3);
  REQUIRE(tbl->alignments.size() == 3);
  REQUIRE(tbl->alignments[0] == md::ColumnAlign::left);
  REQUIRE(tbl->alignments[1] == md::ColumnAlign::center);
  REQUIRE(tbl->alignments[2] == md::ColumnAlign::right);
  REQUIRE(tbl->rows.size() == 3);

  REQUIRE(tbl->rows[0][0].size() == 1);
  REQUIRE(tbl->rows[0][0][0].kind == md::InlineKind::bold);
  REQUIRE(tbl->rows[0][0][0].text == "Oran");
  REQUIRE(tbl->rows[0][1][0].kind == md::InlineKind::inline_code);
  REQUIRE(tbl->rows[0][1][0].text == "457.2K");

  REQUIRE(md::plain_text(tbl->rows[1][1]) == "a | b");

  // Short third row is padded cleanly to header column count.
  REQUIRE(tbl->rows[2].size() == 3);
  REQUIRE(tbl->rows[2][1].size() == 1);
  REQUIRE(tbl->rows[2][1][0].kind == md::InlineKind::inline_code);
  REQUIRE(tbl->rows[2][1][0].text == "x | y");
  REQUIRE(tbl->rows[2][2].empty());
}

TEST_CASE("Markdown syntax tokenizer covers C++, Python, JS/TS, Rust, Shell, JSON, YAML, SQL, GLSL, Lua, Generic",
          "[unit][desktop-core][markdown][syntax]") {
  SECTION("C++") {
    const std::string_view code = "#include <vector>\n"
                                  "constexpr int answer = 42;\n"
                                  "/* block\n"
                                  "   comment */\n"
                                  "auto draw(std::vector<int>& xs) -> void { // trailing\n"
                                  "  render(\"hi\");\n"
                                  "}";
    const auto lines = md::tokenize_code(code, "cpp");
    verify_lossless_tokenization(code, "cpp", lines);
    REQUIRE(has_token(lines, code, md::TokenKind::preprocessor, "#include"));
    REQUIRE(has_token(lines, code, md::TokenKind::string, "<vector>"));
    REQUIRE(has_token(lines, code, md::TokenKind::keyword, "constexpr"));
    REQUIRE(has_token(lines, code, md::TokenKind::type, "int"));
    REQUIRE(has_token(lines, code, md::TokenKind::number, "42"));
    REQUIRE(has_token(lines, code, md::TokenKind::comment, "/* block"));
    REQUIRE(has_token(lines, code, md::TokenKind::comment, "   comment */"));
    REQUIRE(has_token(lines, code, md::TokenKind::function, "draw"));
    REQUIRE(has_token(lines, code, md::TokenKind::function, "render"));
    REQUIRE(has_token(lines, code, md::TokenKind::string, "\"hi\""));
    REQUIRE(has_token(lines, code, md::TokenKind::comment, "// trailing"));
  }

  SECTION("Python") {
    const std::string_view code = "@dataclass\n"
                                  "async def fetch(url: str) -> dict:\n"
                                  "    \"\"\"doc\n"
                                  "    string\"\"\"\n"
                                  "    return {'ok': True}  # note";
    const auto lines = md::tokenize_code(code, "python");
    verify_lossless_tokenization(code, "python", lines);
    REQUIRE(has_token(lines, code, md::TokenKind::preprocessor, "@dataclass"));
    REQUIRE(has_token(lines, code, md::TokenKind::keyword, "async"));
    REQUIRE(has_token(lines, code, md::TokenKind::keyword, "def"));
    REQUIRE(has_token(lines, code, md::TokenKind::function, "fetch"));
    REQUIRE(has_token(lines, code, md::TokenKind::type, "str"));
    REQUIRE(has_token(lines, code, md::TokenKind::string, "\"\"\"doc"));
    REQUIRE(has_token(lines, code, md::TokenKind::string, "    string\"\"\""));
    REQUIRE(has_token(lines, code, md::TokenKind::keyword, "True"));
    REQUIRE(has_token(lines, code, md::TokenKind::comment, "# note"));
  }

  SECTION("JSON") {
    const std::string_view code = "{\n"
                                  "  \"model\": \"claude-sonnet-4\",\n"
                                  "  \"tokens\": 457200,\n"
                                  "  \"cached\": true,\n"
                                  "  \"delta\": -3.5\n"
                                  "}";
    const auto lines = md::tokenize_code(code, "json");
    verify_lossless_tokenization(code, "json", lines);
    REQUIRE(has_token(lines, code, md::TokenKind::type, "\"model\""));
    REQUIRE(has_token(lines, code, md::TokenKind::string, "\"claude-sonnet-4\""));
    REQUIRE(has_token(lines, code, md::TokenKind::number, "457200"));
    REQUIRE(has_token(lines, code, md::TokenKind::keyword, "true"));
    REQUIRE(has_token(lines, code, md::TokenKind::number, "-3.5"));
  }

  SECTION("Shell / Bash") {
    const std::string_view code = "#!/usr/bin/env bash\n"
                                  "if [ -n \"$HOME\" ]; then\n"
                                  "  echo \"Workspace: ${PWD}\" # print\n"
                                  "fi";
    const auto lines = md::tokenize_code(code, "bash");
    verify_lossless_tokenization(code, "bash", lines);
    REQUIRE(has_token(lines, code, md::TokenKind::preprocessor, "#!/usr/bin/env bash"));
    REQUIRE(has_token(lines, code, md::TokenKind::keyword, "if"));
    REQUIRE(has_token(lines, code, md::TokenKind::function, "echo"));
    REQUIRE(has_token(lines, code, md::TokenKind::comment, "# print"));
  }

  SECTION("TypeScript, Rust, YAML, SQL, GLSL, Lua, Generic") {
    const std::string_view ts = "export const run = async (n: number): Promise<void> => `ok\n${n}`;";
    const auto ts_lines = md::tokenize_code(ts, "ts");
    verify_lossless_tokenization(ts, "ts", ts_lines);
    REQUIRE(has_token(ts_lines, ts, md::TokenKind::keyword, "export"));
    REQUIRE(has_token(ts_lines, ts, md::TokenKind::type, "Promise"));

    const std::string_view rs = "#[inline]\npub fn greet<'a>(name: &'a str) { println!(\"{}\", 'x'); }";
    const auto rs_lines = md::tokenize_code(rs, "rust");
    verify_lossless_tokenization(rs, "rust", rs_lines);
    REQUIRE(has_token(rs_lines, rs, md::TokenKind::preprocessor, "#[inline]"));
    REQUIRE(has_token(rs_lines, rs, md::TokenKind::type, "'a"));
    REQUIRE(has_token(rs_lines, rs, md::TokenKind::string, "'x'"));
    REQUIRE(has_token(rs_lines, rs, md::TokenKind::function, "println!"));

    const std::string_view yml = "---\nurl: https://oran.dev\nenabled: true\nretries: 3 # max";
    const auto yml_lines = md::tokenize_code(yml, "yaml");
    verify_lossless_tokenization(yml, "yaml", yml_lines);
    REQUIRE(has_token(yml_lines, yml, md::TokenKind::preprocessor, "---"));
    REQUIRE(has_token(yml_lines, yml, md::TokenKind::type, "url"));
    REQUIRE(has_token(yml_lines, yml, md::TokenKind::string, "https://oran.dev"));
    REQUIRE(has_token(yml_lines, yml, md::TokenKind::keyword, "true"));
    REQUIRE(has_token(yml_lines, yml, md::TokenKind::number, "3"));

    const std::string_view sql = "SELECT id, name FROM users WHERE name = 'O''Brien' -- lookup";
    const auto sql_lines = md::tokenize_code(sql, "sql");
    verify_lossless_tokenization(sql, "sql", sql_lines);
    REQUIRE(has_token(sql_lines, sql, md::TokenKind::keyword, "SELECT"));
    REQUIRE(has_token(sql_lines, sql, md::TokenKind::string, "'O''Brien'"));
    REQUIRE(has_token(sql_lines, sql, md::TokenKind::comment, "-- lookup"));

    const std::string_view glsl = "#version 450\nlayout(location = 0) out vec4 fragColor;";
    const auto glsl_lines = md::tokenize_code(glsl, "glsl");
    verify_lossless_tokenization(glsl, "glsl", glsl_lines);
    REQUIRE(has_token(glsl_lines, glsl, md::TokenKind::preprocessor, "#version"));
    REQUIRE(has_token(glsl_lines, glsl, md::TokenKind::keyword, "layout"));
    REQUIRE(has_token(glsl_lines, glsl, md::TokenKind::type, "vec4"));

    const std::string_view lua = "--[[ multi\nline ]]\nlocal x = pairs(t)";
    const auto lua_lines = md::tokenize_code(lua, "lua");
    verify_lossless_tokenization(lua, "lua", lua_lines);
    REQUIRE(has_token(lua_lines, lua, md::TokenKind::comment, "--[[ multi"));
    REQUIRE(has_token(lua_lines, lua, md::TokenKind::keyword, "local"));
    REQUIRE(has_token(lua_lines, lua, md::TokenKind::type, "pairs"));

    const std::string_view gen = "return compute(\"abc\", 99) // generic";
    const auto gen_lines = md::tokenize_code(gen, "unknown_lang");
    verify_lossless_tokenization(gen, "unknown_lang", gen_lines);
    REQUIRE(has_token(gen_lines, gen, md::TokenKind::keyword, "return"));
    REQUIRE(has_token(gen_lines, gen, md::TokenKind::function, "compute"));
    REQUIRE(has_token(gen_lines, gen, md::TokenKind::string, "\"abc\""));
    REQUIRE(has_token(gen_lines, gen, md::TokenKind::number, "99"));
  }
}

TEST_CASE("Markdown parser is streaming-safe and handles malformed inputs without crashing or losing text",
          "[unit][desktop-core][markdown][streaming]") {
  SECTION("Unclosed fenced code block still parses and syntax-highlights") {
    const std::string_view streaming = "Working on it:\n"
                                       "\n"
                                       "```cpp\n"
                                       "int main() {\n"
                                       "  return 0;";
    const md::Document doc = md::parse(streaming);
    REQUIRE(doc.blocks.size() == 2);
    const auto* cb = doc.blocks[1].as<md::CodeBlock>();
    REQUIRE(cb != nullptr);
    REQUIRE_FALSE(cb->closed);
    REQUIRE(cb->language == "cpp");
    REQUIRE(cb->lines.size() == 2);
    REQUIRE(has_token(cb->lines, cb->code, md::TokenKind::keyword, "return"));
  }

  SECTION("Unclosed bold, partial closing bold, unclosed italic, unclosed code, unclosed link") {
    const auto s1 = md::parse_inlines("Streaming **unclosed bold");
    REQUIRE(md::plain_text(s1) == "Streaming **unclosed bold");

    const auto s2 = md::parse_inlines("Streaming **almost*");
    REQUIRE(s2.size() == 1);
    REQUIRE(s2[0].kind == md::InlineKind::text);
    REQUIRE(s2[0].text == "Streaming **almost*");

    const auto s3 = md::parse_inlines("Unclosed `std::vec and ~~strike and [link](https://oran");
    REQUIRE(md::plain_text(s3) == "Unclosed `std::vec and ~~strike and [link](https://oran");
  }

  SECTION("Partial table streaming transitions cleanly") {
    const md::Document step1 = md::parse("| A | B |");
    REQUIRE(step1.blocks.size() == 1);
    REQUIRE(step1.blocks[0].is<md::Paragraph>());

    const md::Document step2 = md::parse("| A | B |\n| --- | --- |");
    REQUIRE(step2.blocks.size() == 1);
    const auto* t2 = step2.blocks[0].as<md::Table>();
    REQUIRE(t2 != nullptr);
    REQUIRE(t2->headers.size() == 2);
    REQUIRE(t2->rows.empty());

    const md::Document step3 = md::parse("| A | B |\n| --- | --- |\n| partial");
    REQUIRE(step3.blocks.size() == 1);
    const auto* t3 = step3.blocks[0].as<md::Table>();
    REQUIRE(t3 != nullptr);
    REQUIRE(t3->rows.size() == 1);
    REQUIRE(t3->rows[0].size() == 2);
    REQUIRE(md::plain_text(t3->rows[0][0]) == "partial");
    REQUIRE(t3->rows[0][1].empty());
  }

  SECTION("Pathological delimiters and deep blockquote nesting stay bounded") {
    const std::string stars(2000, '*');
    const auto star_spans = md::parse_inlines(stars);
    REQUIRE(md::plain_text(star_spans) == stars);

    const std::string ticks(2000, '`');
    const auto tick_spans = md::parse_inlines(ticks);
    REQUIRE(md::plain_text(tick_spans) == ticks);

    std::string deep_quote;
    for (int i = 0; i < 64; ++i) {
      deep_quote.append("> ");
    }
    deep_quote.append("leaf");
    const md::Document doc = md::parse(deep_quote);
    REQUIRE_FALSE(doc.blocks.empty());
    REQUIRE(md::plain_text(doc).contains("leaf"));

    REQUIRE(md::parse("").blocks.empty());
    REQUIRE(md::parse("   \r\n  \t \n").blocks.empty());
  }
}

TEST_CASE("Markdown HTML sanitization cleans GitHub READMEs while preserving C++ generics",
          "[unit][desktop-core][markdown][html]") {
  SECTION("GitHub README hero banners, shields.io badges, nav anchors, and details/summary sanitize cleanly") {
    const std::string_view readme =
        "<p align=\"center\">\n"
        "  <img src=\"docs/assets/hero-orangutan.jpg\" alt=\"Orangutan Hero\" width=\"100%\">\n"
        "</p>\n"
        "\n"
        "<p align=\"center\">\n"
        "  <img src=\"https://img.shields.io/badge/C%2B%2B-26-b24a1d\" alt=\"C++26\">\n"
        "  <a href=\"https://example.com/ci\"><img src=\"https://img.shields.io/badge/CI-passing-green\"></a>\n"
        "</p>\n"
        "\n"
        "<p align=\"center\">\n"
        "  <a href=\"#core\">核心能力</a> ·\n"
        "  <a href=\"#quickstart\">快速开始</a>\n"
        "</p>\n"
        "\n"
        "# Orangutan\n"
        "\n"
        "<details>\n"
        "<summary><strong>Expand architecture</strong></summary>\n"
        "<p align=\"center\"><img src=\"docs/assets/arch.svg\" alt=\"Arch\" width=\"100%\"></p>\n"
        "</details>\n";

    const md::Document doc = md::parse(readme);
    const std::string rendered = md::plain_text(doc);
    REQUIRE_FALSE(rendered.contains("<p"));
    REQUIRE_FALSE(rendered.contains("</p>"));
    REQUIRE_FALSE(rendered.contains("<img"));
    REQUIRE_FALSE(rendered.contains("<a "));
    REQUIRE_FALSE(rendered.contains("<details>"));
    REQUIRE_FALSE(rendered.contains("<summary>"));
    REQUIRE_FALSE(rendered.contains("shields.io"));

    // Expected blocks: nav links paragraph, H1 Orangutan, bold summary paragraph.
    REQUIRE(doc.blocks.size() == 3);

    const auto* nav = doc.blocks[0].as<md::Paragraph>();
    REQUIRE(nav != nullptr);
    std::vector<md::InlineSpan> links;
    for (const auto& sp : nav->spans) {
      if (sp.kind == md::InlineKind::link) {
        links.push_back(sp);
      }
    }
    REQUIRE(links.size() == 2);
    REQUIRE(links[0].text == "核心能力");
    REQUIRE(links[0].url == "#core");
    REQUIRE(links[1].text == "快速开始");
    REQUIRE(links[1].url == "#quickstart");

    const auto* h1 = doc.blocks[1].as<md::Heading>();
    REQUIRE(h1 != nullptr);
    REQUIRE(h1->level == 1);
    REQUIRE(md::plain_text(h1->spans) == "Orangutan");

    const auto* summary = doc.blocks[2].as<md::Paragraph>();
    REQUIRE(summary != nullptr);
    REQUIRE(summary->spans.size() == 1);
    REQUIRE(summary->spans[0].kind == md::InlineKind::bold);
    REQUIRE(summary->spans[0].text == "Expand architecture");
  }

  SECTION("Inline HTML formatting tags, <br/>, non-badge <img>, and wrapper tags") {
    const auto spans = md::parse_inlines(
        "<div class=\"note\">Read <strong>bold</strong>, <em>italic</em>, <code>vkCreateInstance</code>, "
        "<a href=\"https://oran.dev\">docs</a><br/>Icon: <img src=\"docs/icon.png\" alt=\"Forest\">"
        "<img src=\"https://img.shields.io/badge/build-ok-green\" alt=\"badge\"></div>");

    REQUIRE(md::plain_text(spans) == "Read bold, italic, vkCreateInstance, docs\nIcon: Forest");
    REQUIRE(std::ranges::any_of(spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::bold && s.text == "bold";
    }));
    REQUIRE(std::ranges::any_of(spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::italic && s.text == "italic";
    }));
    REQUIRE(std::ranges::any_of(spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::inline_code && s.text == "vkCreateInstance";
    }));
    REQUIRE(std::ranges::any_of(spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::link && s.text == "docs" && s.url == "https://oran.dev";
    }));
    REQUIRE(std::ranges::any_of(spans, [](const md::InlineSpan& s) { return s.kind == md::InlineKind::hard_break; }));
  }

  SECTION("C++ template generics and comparisons remain 100% untouched") {
    const std::string_view cpp_prose = "Returns std::expected<VkResult, Error>, std::vector<int>, std::pair<A, B>, "
                                       "Foo<P>, Bar<p>, and checks x < y && y > z.";
    const auto spans = md::parse_inlines(cpp_prose);
    REQUIRE(md::plain_text(spans) == cpp_prose);

    const md::Document doc = md::parse(cpp_prose);
    REQUIRE(doc.blocks.size() == 1);
    REQUIRE(md::plain_text(doc) == cpp_prose);
  }
}

// ===========================================================================
// UTF-8 TextEditor State Machine tests
// ===========================================================================

TEST_CASE("TextEditor UTF-8 CJK and emoji editing never splits multi-byte codepoints",
          "[unit][desktop-core][text-editor][utf8]") {
  TextEditor ed;
  ed.insert_text("你好");
  ed.insert_text("😀");
  ed.insert_text("ab");

  REQUIRE(ed.text() == "你好😀ab");
  REQUIRE(ed.cursor() == 12);  // 3 + 3 + 4 + 1 + 1

  // Stepping left across ASCII, 4-byte emoji, and 3-byte CJK lands on exact boundaries.
  ed.move_left();
  REQUIRE(ed.cursor() == 11);
  ed.move_left();
  REQUIRE(ed.cursor() == 10);
  ed.move_left();
  REQUIRE(ed.cursor() == 6);  // before 😀
  ed.move_left();
  REQUIRE(ed.cursor() == 3);  // before 好
  ed.move_left();
  REQUIRE(ed.cursor() == 0);
  ed.move_left();
  REQUIRE(ed.cursor() == 0);

  // Mid-byte cursor clamp must snap cleanly back to codepoint boundary.
  ed.set_cursor(4);  // inside '好' (bytes 3..5)
  REQUIRE(ed.cursor() == 3);
  ed.set_cursor(8);  // inside '😀' (bytes 6..9)
  REQUIRE(ed.cursor() == 6);

  // Delete forward removes the entire 4-byte emoji.
  REQUIRE(ed.delete_forward());
  REQUIRE(ed.text() == "你好ab");
  REQUIRE(is_valid_utf8_string(ed.text()));
  REQUIRE(ed.cursor() == 6);

  // Backspace removes the entire 3-byte '好'.
  REQUIRE(ed.backspace());
  REQUIRE(ed.text() == "你ab");
  REQUIRE(is_valid_utf8_string(ed.text()));
  REQUIRE(ed.cursor() == 3);

  // Right movement crosses 'a' and 'b'.
  ed.move_right();
  REQUIRE(ed.cursor() == 4);
  ed.move_right();
  REQUIRE(ed.cursor() == 5);
}

TEST_CASE("TextEditor selection, overwrite, mouse click/drag, and collapse behavior",
          "[unit][desktop-core][text-editor]") {
  TextEditor ed;
  ed.set_text("hello 世界!");

  // Select "世界" via click + drag (bytes 6..12).
  ed.click_at(6);
  REQUIRE_FALSE(ed.has_selection());
  ed.drag_to(12);
  REQUIRE(ed.has_selection());
  REQUIRE(ed.selected_text() == "世界");

  // Overwriting selection replaces it cleanly.
  ed.insert_text("Orangutan");
  REQUIRE_FALSE(ed.has_selection());
  REQUIRE(ed.text() == "hello Orangutan!");

  // Shift+Left extends selection backwards from right after "Orangutan"; Left collapses to start.
  ed.move_left(true);  // selects 'n'
  ed.move_left(true);  // selects "an"
  REQUIRE(ed.selected_text() == "an");
  ed.move_left(false);
  REQUIRE_FALSE(ed.has_selection());
  REQUIRE(ed.cursor() == ed.text().size() - 3);  // before "an!"

  // Shift+Right across end selects "an!", Right collapses to end.
  ed.move_end(true);
  REQUIRE(ed.selected_text() == "an!");
  ed.move_right(false);
  REQUIRE_FALSE(ed.has_selection());
  REQUIRE(ed.cursor() == ed.text().size());

  // select_all + delete_selection empties the buffer.
  ed.select_all();
  REQUIRE(ed.selected_text() == "hello Orangutan!");
  REQUIRE(ed.delete_selection());
  REQUIRE(ed.empty());
  REQUIRE(ed.cursor() == 0);
}

TEST_CASE("TextEditor word jumps and word deletion across ASCII, CJK, and punctuation",
          "[unit][desktop-core][text-editor]") {
  TextEditor ed;
  ed.set_text("hello_world  中文 + 42");
  ed.move_doc_start();

  ed.move_word_right();
  REQUIRE(ed.cursor() == 11);  // after "hello_world"
  ed.move_word_right();
  REQUIRE(ed.cursor() == 19);  // after "  中文" (11 + 2 + 6)
  ed.move_word_right();
  REQUIRE(ed.cursor() == 21);  // after " +"
  ed.move_word_right();
  REQUIRE(ed.cursor() == ed.size());  // after " 42"

  REQUIRE(ed.delete_word_left());
  REQUIRE(ed.text() == "hello_world  中文 + ");

  ed.move_doc_start();
  REQUIRE(ed.delete_word_right());
  REQUIRE(ed.text() == "  中文 + ");
  REQUIRE(ed.delete_word_right());
  REQUIRE(ed.text() == " + ");
}

TEST_CASE("TextEditor multi-line navigation preserves preferred codepoint column",
          "[unit][desktop-core][text-editor]") {
  TextEditor ed;
  ed.set_text("中文abcdef\n\n0123456789");
  REQUIRE(ed.line_count() == 3);

  // Place caret on line 0 at codepoint col 5 ('d', byte offset 3+3+3 = 9).
  ed.set_cursor(9);
  const LineCol lc0 = ed.cursor_line_col();
  REQUIRE(lc0.line == 0);
  REQUIRE(lc0.col == 5);

  // Down to empty line 1 clamps to col 0, then Down to line 2 restores col 5 ('5').
  ed.move_down();
  REQUIRE(ed.cursor_line_col().line == 1);
  REQUIRE(ed.cursor_line_col().col == 0);

  ed.move_down();
  REQUIRE(ed.cursor_line_col().line == 2);
  REQUIRE(ed.cursor_line_col().col == 5);
  REQUIRE(ed.text()[ed.cursor()] == '5');

  // Up -> line 1 -> Up -> restores col 5 ('d') on line 0 (byte offset 9).
  ed.move_up();
  ed.move_up();
  REQUIRE(ed.cursor_line_col().line == 0);
  REQUIRE(ed.cursor_line_col().col == 5);
  REQUIRE(ed.cursor() == 9);

  // Home / End move to current line start / end.
  ed.move_home();
  REQUIRE(ed.cursor() == 0);
  ed.move_end();
  REQUIRE(ed.cursor() == 12);  // end of "中文abcdef"

  // Doc start / Doc end.
  ed.move_doc_end();
  REQUIRE(ed.cursor() == ed.size());
  ed.move_doc_start();
  REQUIRE(ed.cursor() == 0);
}

TEST_CASE("TextEditor undo/redo coalesces sequential typing and enforces ring bound",
          "[unit][desktop-core][text-editor]") {
  TextEditor ed;

  // Typing "hello" char-by-char coalesces into 1 undo snapshot.
  for (const char ch : std::string_view("hello")) {
    ed.insert_text(std::string_view(&ch, 1));
  }
  REQUIRE(ed.text() == "hello");
  REQUIRE(ed.undo_depth() == 1);

  // Space breaks coalescing, then typing "world" is a separate coalesced step.
  ed.insert_text(" ");
  for (const char ch : std::string_view("world")) {
    ed.insert_text(std::string_view(&ch, 1));
  }
  REQUIRE(ed.text() == "hello world");
  REQUIRE(ed.undo_depth() == 3);

  REQUIRE(ed.undo());
  REQUIRE(ed.text() == "hello ");
  REQUIRE(ed.undo());
  REQUIRE(ed.text() == "hello");
  REQUIRE(ed.undo());
  REQUIRE(ed.text().empty());
  REQUIRE_FALSE(ed.undo());

  REQUIRE(ed.redo());
  REQUIRE(ed.text() == "hello");
  REQUIRE(ed.redo());
  REQUIRE(ed.text() == "hello ");

  // New edit clears redo stack.
  ed.paste("C++26");
  REQUIRE_FALSE(ed.can_redo());
  REQUIRE(ed.text() == "hello C++26");

  // Ring bound test: push 200 distinct paste edits, verify cap at MAX_UNDO_DEPTH (128).
  ed.reset();
  for (int i = 0; i < 200; ++i) {
    ed.paste("x");
  }
  REQUIRE(ed.undo_depth() == TextEditor::MAX_UNDO_DEPTH);
  std::size_t undone = 0;
  while (ed.undo()) {
    ++undone;
  }
  REQUIRE(undone == TextEditor::MAX_UNDO_DEPTH);
  REQUIRE(ed.size() == 200 - TextEditor::MAX_UNDO_DEPTH);
}

TEST_CASE("TextEditor IME composition splices display text without mutating committed buffer",
          "[unit][desktop-core][text-editor][ime]") {
  TextEditor ed;
  ed.set_text("你好世界");
  ed.set_cursor(6);  // between "你好" and "世界"

  ed.set_composition("zhong");
  REQUIRE(ed.has_composition());
  REQUIRE(ed.text() == "你好世界");  // committed text untouched
  REQUIRE(ed.display_text() == "你好zhong世界");
  REQUIRE(ed.composition_range() == ByteRange{.start = 6, .end = 11});
  REQUIRE(ed.display_cursor() == 11);
  REQUIRE_FALSE(ed.can_undo());

  // Composition over an active selection visually previews replacement.
  ed.set_selection(6, 12);  // select "世界"
  ed.set_composition("朋友");
  REQUIRE(ed.display_text() == "你好朋友");
  REQUIRE(ed.composition_range() == ByteRange{.start = 6, .end = 12});

  // Committing via insert_text clears composition and commits replacement.
  ed.insert_text("朋友");
  REQUIRE_FALSE(ed.has_composition());
  REQUIRE(ed.text() == "你好朋友");
  REQUIRE(ed.display_text() == "你好朋友");
  REQUIRE(ed.can_undo());

  REQUIRE(ed.undo());
  REQUIRE(ed.text() == "你好世界");
}

TEST_CASE("TextEditor paste normalization and single-line mode stripping newlines",
          "[unit][desktop-core][text-editor]") {
  SECTION("Multi-line paste normalizes CRLF and CR to LF") {
    TextEditor ed(false);
    ed.paste("line1\r\nline2\rline3\nline4");
    REQUIRE(ed.text() == "line1\nline2\nline3\nline4");
    REQUIRE(ed.line_count() == 4);
    REQUIRE(ed.insert_newline());
    REQUIRE(ed.line_count() == 5);
  }

  SECTION("Single-line mode rejects newline and strips CRLF/LF on paste and insert") {
    TextEditor ed(true);
    REQUIRE(ed.is_single_line());
    ed.paste("search\r\nquery\nwith\rlines");
    REQUIRE(ed.text() == "searchquerywithlines");
    REQUIRE_FALSE(ed.text().contains('\n'));
    REQUIRE_FALSE(ed.text().contains('\r'));
    REQUIRE_FALSE(ed.insert_newline());
    REQUIRE(ed.line_count() == 1);

    // Switching multi-line buffer into single-line mode strips existing newlines cleanly.
    TextEditor ml(false);
    ml.set_text("中文\n第二行");
    ml.set_single_line(true);
    REQUIRE(ml.text() == "中文第二行");
    REQUIRE(ml.line_count() == 1);
  }
}

TEST_CASE("TextEditor empty-buffer boundary safety, multiline Shift selection, and cross-line word jumps",
          "[unit][desktop-core][text-editor]") {
  SECTION("Empty buffer handles every command safely") {
    TextEditor ed;
    REQUIRE_FALSE(ed.backspace());
    REQUIRE_FALSE(ed.delete_forward());
    REQUIRE_FALSE(ed.delete_word_left());
    REQUIRE_FALSE(ed.delete_word_right());
    REQUIRE_FALSE(ed.delete_selection());
    REQUIRE_FALSE(ed.undo());
    REQUIRE_FALSE(ed.redo());
    ed.move_left();
    ed.move_right();
    ed.move_word_left();
    ed.move_word_right();
    ed.move_home();
    ed.move_end();
    ed.move_up();
    ed.move_down();
    ed.move_doc_start();
    ed.move_doc_end();
    ed.set_cursor(999);
    REQUIRE(ed.cursor() == 0);
    REQUIRE(ed.line_count() == 1);
    REQUIRE(ed.cursor_line_col() == LineCol{.line = 0, .col = 0, .line_start = 0, .line_end = 0});
  }

  SECTION("Cross-line word jumps and Shift+Down/Up multiline selection") {
    TextEditor ed;
    ed.set_text("foo\nbar");
    ed.move_doc_start();
    ed.move_word_right();
    REQUIRE(ed.cursor() == 3);
    ed.move_word_right();
    REQUIRE(ed.cursor() == 4);
    ed.move_word_right();
    REQUIRE(ed.cursor() == 7);
    ed.move_word_left();
    REQUIRE(ed.cursor() == 4);
    ed.move_word_left();
    REQUIRE(ed.cursor() == 3);
    ed.move_word_left();
    REQUIRE(ed.cursor() == 0);

    ed.move_down(true);
    REQUIRE(ed.selected_text() == "foo\n");
    ed.move_end(true);
    REQUIRE(ed.selected_text() == "foo\nbar");
  }
}

TEST_CASE("TextEditor text_gen increments on mutations and stays constant on cursor movement",
          "[unit][desktop-core][text-editor]") {
  TextEditor ed;
  std::uint64_t g = ed.text_gen();
  REQUIRE(g > 0U);

  ed.insert_text("alpha");
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  ed.paste(" beta");
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  REQUIRE(ed.insert_newline());
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  ed.insert_text("gamma");
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  // Populate wrap cache and verify cursor/selection navigation never bumps text_gen or invalidates cache.
  std::vector<orangutan::vkui::WrappedLine> cached{
      orangutan::vkui::WrappedLine{.text = "alpha beta", .byte_start = 0U, .byte_end = 10U, .width = 80.0F},
  };
  static_cast<void>(ed.store_wrap_cache(false, 240.0F, 14.0F, 1.0F, std::move(cached)));
  REQUIRE(ed.cached_wrap(false, 240.0F, 14.0F, 1.0F) != nullptr);

  ed.move_left();
  ed.move_right();
  ed.move_word_left();
  ed.move_word_right();
  ed.move_home();
  ed.move_end();
  ed.move_up();
  ed.move_down();
  ed.move_doc_start();
  ed.move_doc_end();
  ed.select_all();
  ed.clear_selection();
  ed.set_cursor(3U);
  ed.set_selection(1U, 4U);
  ed.click_at(2U);
  ed.drag_to(5U);
  REQUIRE(ed.text_gen() == g);
  REQUIRE(ed.cached_wrap(false, 240.0F, 14.0F, 1.0F) != nullptr);

  // Erase operations bump text_gen and invalidate cached_wrap.
  REQUIRE(ed.delete_selection());
  REQUIRE(ed.text_gen() > g);
  REQUIRE(ed.cached_wrap(false, 240.0F, 14.0F, 1.0F) == nullptr);
  g = ed.text_gen();

  REQUIRE(ed.backspace());
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  REQUIRE(ed.delete_forward());
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  // Undo and redo both increment text_gen monotonically.
  REQUIRE(ed.undo());
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  REQUIRE(ed.redo());
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  // IME composition changes increment text_gen; setting identical preedit is a no-op.
  ed.set_composition("ni");
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();
  ed.set_composition("ni");
  REQUIRE(ed.text_gen() == g);
  ed.clear_composition();
  REQUIRE(ed.text_gen() > g);
  g = ed.text_gen();

  // No-op set_text with identical content keeps text_gen constant; different content increments it.
  const std::string same{ed.text()};
  ed.set_text(same, false);
  REQUIRE(ed.text_gen() == g);
  ed.set_text("replaced", false);
  REQUIRE(ed.text_gen() > g);
}

// ===========================================================================
// Parallel Run Visualization & CodingThread Trace tests
// ===========================================================================

TEST_CASE("ParallelRunView showcase population has 3 staggered branches, monotonic steps, and synced approval",
          "[unit][desktop-core][parallel-run]") {
  using namespace orangutan::vkui;

  const PendingApprovalView pending{
      .id = "appr-demo",
      .action_name = "FileWrite",
      .target = "RELEASE_CHECKLIST.md",
      .reason = "小蕨请求将整理好的发布清单写入当前工作区",
  };

  SECTION("Showcase run with pending approval waits on Pebble branch") {
    const ParallelRunView run = make_showcase_parallel_run(pending);
    REQUIRE(run.title == "Release check");
    REQUIRE(run.query == "Verify Vulkan SDF icons, C++26 test suites, and gate RELEASE_CHECKLIST.md write");
    REQUIRE(run.phase == "waiting");
    REQUIRE(run.total_elapsed_sec == Catch::Approx(11.9F));
    REQUIRE(run.sources_count == 9U);
    REQUIRE(run.total_tokens == 17600U);
    REQUIRE(run.answer_lead == "Desktop v2.0 is ready to ship:");
    REQUIRE(run.answer_points.size() == 3U);

    REQUIRE(run.branches.size() == 3U);

    const auto& auditor = run.branches[0];
    REQUIRE(auditor.agent == CompanionId::owl);
    REQUIRE(auditor.member_name == "shader-auditor");
    REQUIRE(auditor.appearance.palette == MascotPalette::sky);
    REQUIRE(auditor.appearance.accessory == MascotAccessory::glasses);
    REQUIRE(auditor.appearance.behavior == MascotBehavior::curious);
    REQUIRE(auditor.status == RunStepStatus::done);
    REQUIRE(auditor.start_offset_sec == Catch::Approx(1.4F));
    REQUIRE(auditor.elapsed_sec == Catch::Approx(4.7F));
    REQUIRE(auditor.steps.size() == 3U);
    REQUIRE_FALSE(auditor.inline_approval.has_value());

    const auto& scout = run.branches[1];
    REQUIRE(scout.agent == CompanionId::scout);
    REQUIRE(scout.status == RunStepStatus::done);
    REQUIRE(scout.start_offset_sec == Catch::Approx(1.7F));
    REQUIRE(scout.elapsed_sec == Catch::Approx(6.0F));
    REQUIRE(scout.steps.size() == 4U);
    REQUIRE(scout.steps[1].icon == RunStepIcon::retry);
    REQUIRE(scout.steps[1].status == RunStepStatus::done);
    REQUIRE(scout.steps[1].start_offset_sec == Catch::Approx(3.2F));
    REQUIRE(scout.steps[1].done_offset_sec == Catch::Approx(4.5F));
    REQUIRE_FALSE(scout.inline_approval.has_value());

    const auto& pebble = run.branches[2];
    REQUIRE(pebble.agent == CompanionId::pebble);
    REQUIRE(pebble.status == RunStepStatus::waiting_approval);
    REQUIRE(pebble.start_offset_sec == Catch::Approx(2.0F));
    REQUIRE(pebble.elapsed_sec == Catch::Approx(4.3F));
    REQUIRE(pebble.summary == "Awaiting write approval");
    REQUIRE(pebble.steps.size() == 3U);
    REQUIRE(pebble.steps[0].status == RunStepStatus::done);
    REQUIRE(pebble.steps[1].status == RunStepStatus::done);
    REQUIRE(pebble.steps[2].status == RunStepStatus::waiting_approval);
    REQUIRE(pebble.steps[2].icon == RunStepIcon::shield);
    REQUIRE(pebble.inline_approval.has_value());
    REQUIRE(pebble.inline_approval->id == "appr-demo");
    REQUIRE(pebble.inline_approval->target == "RELEASE_CHECKLIST.md");

    // Staggered branch start offsets and monotonic step timings for smooth Replay animation.
    REQUIRE(auditor.start_offset_sec < scout.start_offset_sec);
    REQUIRE(scout.start_offset_sec < pebble.start_offset_sec);
    for (const auto& br : run.branches) {
      float cursor = br.start_offset_sec;
      for (const auto& step : br.steps) {
        REQUIRE_FALSE(step.label.empty());
        REQUIRE(step.start_offset_sec >= cursor);
        REQUIRE(step.done_offset_sec >= step.start_offset_sec);
        REQUIRE(step.done_offset_sec <= run.total_elapsed_sec);
        cursor = step.done_offset_sec;
      }
      REQUIRE(br.steps.back().done_offset_sec - br.start_offset_sec == Catch::Approx(br.elapsed_sec));
    }
  }

  SECTION("Showcase run without pending approval starts settled") {
    const ParallelRunView run = make_showcase_parallel_run(std::nullopt);
    REQUIRE(run.phase == "done");
    REQUIRE(run.branches.size() == 3U);
    const auto& pebble = run.branches[2];
    REQUIRE(pebble.status == RunStepStatus::done);
    REQUIRE(pebble.summary == "Written RELEASE_CHECKLIST.md");
    REQUIRE_FALSE(pebble.inline_approval.has_value());
    REQUIRE(
        std::ranges::all_of(pebble.steps, [](const ParallelRunStep& s) { return s.status == RunStepStatus::done; }));
  }
}

TEST_CASE("resolve_parallel_run_approval updates inline approval branch cleanly for allow and deny",
          "[unit][desktop-core][parallel-run]") {
  using namespace orangutan::vkui;

  const PendingApprovalView pending{
      .id = "appr-demo",
      .action_name = "FileWrite",
      .target = "RELEASE_CHECKLIST.md",
      .reason = "Write release checklist to workspace",
  };

  auto make_timeline = [&pending]() {
    ParallelRunView run = make_showcase_parallel_run(pending);
    return std::vector<ChatMessage>{
        ChatMessage{
            .id = "m-user",
            .is_user = true,
            .text = "Run release check",
            .kind = ChatItemKind::message,
        },
        ChatMessage{
            .id = "m-parallel-1",
            .is_user = false,
            .speaker = CompanionId::oran,
            .text = "Desktop v2.0 is ready to ship.",
            .kind = ChatItemKind::parallel_run,
            .status = run.phase,
            .parallel_run = std::move(run),
        },
    };
  };

  SECTION("Unmatched or empty approval IDs leave state unchanged") {
    auto msgs = make_timeline();
    REQUIRE_FALSE(resolve_parallel_run_approval(msgs, "", true));
    REQUIRE_FALSE(resolve_parallel_run_approval(msgs, "appr-unknown", true));
    REQUIRE(msgs[1].status == "waiting");
    REQUIRE(msgs[1].parallel_run->phase == "waiting");
    REQUIRE(msgs[1].parallel_run->branches[2].status == RunStepStatus::waiting_approval);
    REQUIRE(msgs[1].parallel_run->branches[2].inline_approval.has_value());
  }

  SECTION("Approving resolves Pebble branch to done and transitions phase to done") {
    auto msgs = make_timeline();
    REQUIRE(resolve_parallel_run_approval(msgs, "appr-demo", true));
    REQUIRE(msgs[1].status == "done");

    const auto& run = *msgs[1].parallel_run;
    REQUIRE(run.phase == "done");
    REQUIRE(run.branches[0].status == RunStepStatus::done);
    REQUIRE(run.branches[1].status == RunStepStatus::done);

    const auto& pebble = run.branches[2];
    REQUIRE(pebble.status == RunStepStatus::done);
    REQUIRE_FALSE(pebble.inline_approval.has_value());
    REQUIRE(pebble.summary == "Written RELEASE_CHECKLIST.md");
    REQUIRE(pebble.steps[0].status == RunStepStatus::done);
    REQUIRE(pebble.steps[1].status == RunStepStatus::done);
    REQUIRE(pebble.steps[2].status == RunStepStatus::done);

    // Resolving again is a clean no-op.
    REQUIRE_FALSE(resolve_parallel_run_approval(msgs, "appr-demo", false));
  }

  SECTION("Denying resolves Pebble branch and gated step to failed and transitions phase to done") {
    auto msgs = make_timeline();
    REQUIRE(resolve_parallel_run_approval(msgs, "appr-demo", false));
    REQUIRE(msgs[1].status == "done");

    const auto& run = *msgs[1].parallel_run;
    REQUIRE(run.phase == "done");

    const auto& pebble = run.branches[2];
    REQUIRE(pebble.status == RunStepStatus::failed);
    REQUIRE_FALSE(pebble.inline_approval.has_value());
    REQUIRE(pebble.summary == "Write denied by user");
    REQUIRE(pebble.steps[0].status == RunStepStatus::done);
    REQUIRE(pebble.steps[1].status == RunStepStatus::done);
    REQUIRE(pebble.steps[2].status == RunStepStatus::failed);
  }
}

TEST_CASE("CodingThreadView showcase trace_steps and elapsed_sec satisfy timing and status invariants",
          "[unit][desktop-core][parallel-run]") {
  using namespace orangutan::vkui;

  std::vector<CodingThreadView> threads{
      CodingThreadView{.id = "ct-36", .status = CodingThreadStatus::waiting_on_you, .pr_tag = "#36"},
      CodingThreadView{.id = "ct-221", .status = CodingThreadStatus::waiting_on_you, .pr_tag = "#221"},
      CodingThreadView{.id = "ct-228", .status = CodingThreadStatus::running, .pr_tag = "#228"},
      CodingThreadView{.id = "ct-219", .status = CodingThreadStatus::settled, .pr_tag = "#219"},
      CodingThreadView{.id = "ct-217", .status = CodingThreadStatus::settled, .pr_tag = "#217"},
      CodingThreadView{.id = "ct-214", .status = CodingThreadStatus::settled, .pr_tag = "#214"},
      CodingThreadView{.id = "ct-210", .status = CodingThreadStatus::settled, .pr_tag = "#210"},
      CodingThreadView{.id = "ct-206", .status = CodingThreadStatus::settled, .pr_tag = "#206"},
      CodingThreadView{.id = "ct-201", .status = CodingThreadStatus::settled, .pr_tag = "#201"},
      CodingThreadView{.id = "ct-198", .status = CodingThreadStatus::settled, .pr_tag = "#198"},
  };

  apply_showcase_coding_thread_traces(threads);

  // Hero threads (#36, #221, #228, #219) carry 4-step living execution traces.
  REQUIRE(threads[0].trace_steps.size() == 4U);
  REQUIRE(threads[0].trace_steps.back().status == RunStepStatus::waiting_approval);
  REQUIRE(threads[1].trace_steps.size() == 4U);
  REQUIRE(threads[1].trace_steps.back().status == RunStepStatus::waiting_approval);
  REQUIRE(threads[2].trace_steps.size() == 4U);
  REQUIRE(threads[2].trace_steps.back().status == RunStepStatus::running);
  REQUIRE(std::ranges::any_of(threads[2].trace_steps,
                              [](const ParallelRunStep& s) { return s.icon == RunStepIcon::retry; }));
  REQUIRE(threads[3].trace_steps.size() == 4U);
  REQUIRE(std::ranges::all_of(threads[3].trace_steps,
                              [](const ParallelRunStep& s) { return s.status == RunStepStatus::done; }));

  for (const auto& t : threads) {
    INFO("thread=" << t.pr_tag);
    REQUIRE(t.elapsed_sec > 0.0F);
    REQUIRE(t.trace_steps.size() >= 3U);
    REQUIRE(t.trace_steps.size() <= 4U);
    float cursor = 0.0F;
    for (const auto& step : t.trace_steps) {
      REQUIRE_FALSE(step.label.empty());
      REQUIRE(step.start_offset_sec >= cursor);
      REQUIRE(step.done_offset_sec >= step.start_offset_sec);
      REQUIRE(step.done_offset_sec <= t.elapsed_sec);
      cursor = step.done_offset_sec;
    }
    REQUIRE(t.trace_steps.back().done_offset_sec == Catch::Approx(t.elapsed_sec));
  }
}

// ===========================================================================
// Spring-Damper Motion Physics, MotionStore & Theme Interpolation tests
// ===========================================================================

namespace {

void require_color_approx(orangutan::vkui::Color actual, orangutan::vkui::Color expected, float eps = 1e-4F) {
  REQUIRE(actual.r == Catch::Approx(expected.r).margin(eps));
  REQUIRE(actual.g == Catch::Approx(expected.g).margin(eps));
  REQUIRE(actual.b == Catch::Approx(expected.b).margin(eps));
  REQUIRE(actual.a == Catch::Approx(expected.a).margin(eps));
}

}  // namespace

TEST_CASE("Spring1D presets converge cleanly with expected damping characteristics", "[unit][desktop-core][motion]") {
  using namespace orangutan::vkui;

  SECTION("kSpringSnappy exhibits slight bounded micro-overshoot (< 10%) and settles cleanly") {
    Spring1D s;
    s.snap(0.0F);
    s.target = 1.0F;

    float peak = 0.0F;
    for (int frame = 0; frame < 180; ++frame) {
      s.step(1.0F / 60.0F, kSpringSnappy);
      peak = std::max(peak, s.value);
    }

    REQUIRE(peak > 1.005F);
    REQUIRE(peak < 1.10F);
    REQUIRE(s.is_settled());
    REQUIRE(s.value == 1.0F);
    REQUIRE(s.velocity == 0.0F);
  }

  SECTION("kSpringCrisp converges monotonically with < 0.5% overshoot") {
    Spring1D s;
    s.snap(0.0F);
    s.target = 1.0F;

    float prev = s.value;
    float peak = 0.0F;
    for (int frame = 0; frame < 180; ++frame) {
      s.step(1.0F / 60.0F, kSpringCrisp);
      REQUIRE(s.value >= prev - 1e-5F);
      prev = s.value;
      peak = std::max(peak, s.value);
    }

    REQUIRE(peak < 1.005F);
    REQUIRE(s.is_settled());
    REQUIRE(s.value == 1.0F);
    REQUIRE(s.velocity == 0.0F);
  }

  SECTION("kSpringGentle converges smoothly without bounce and slower than kSpringCrisp") {
    Spring1D gentle;
    Spring1D crisp;
    gentle.snap(0.0F);
    crisp.snap(0.0F);
    gentle.target = 1.0F;
    crisp.target = 1.0F;

    // After 100ms, crisp is further along than gentle.
    for (int frame = 0; frame < 6; ++frame) {
      gentle.step(1.0F / 60.0F, kSpringGentle);
      crisp.step(1.0F / 60.0F, kSpringCrisp);
    }
    REQUIRE(crisp.value > gentle.value);

    float peak = gentle.value;
    for (int frame = 0; frame < 240; ++frame) {
      gentle.step(1.0F / 60.0F, kSpringGentle);
      peak = std::max(peak, gentle.value);
    }
    REQUIRE(peak < 1.005F);
    REQUIRE(gentle.is_settled());
    REQUIRE(gentle.value == 1.0F);
  }

  SECTION("kSpringResize converges monotonically without bounce and settles rapidly for layout transitions") {
    Spring1D resize;
    resize.snap(0.0F);
    resize.target = 1.0F;

    float peak = 0.0F;
    for (int frame = 0; frame < 14; ++frame) {
      resize.step(1.0F / 60.0F, kSpringResize);
      peak = std::max(peak, resize.value);
    }
    REQUIRE(resize.value > 0.95F);

    for (int frame = 0; frame < 46; ++frame) {
      resize.step(1.0F / 60.0F, kSpringResize);
      peak = std::max(peak, resize.value);
    }
    REQUIRE(peak < 1.005F);
    REQUIRE(resize.is_settled());
    REQUIRE(resize.value == 1.0F);
  }

  SECTION("Refresh-rate independence across 60Hz, 120Hz, and 144Hz") {
    auto simulate_to = [](int hz, float duration_sec) {
      Spring1D s;
      s.snap(0.0F);
      s.target = 100.0F;
      const int frames = static_cast<int>(std::lround(duration_sec * static_cast<float>(hz)));
      const float dt = 1.0F / static_cast<float>(hz);
      for (int i = 0; i < frames; ++i) {
        s.step(dt, kSpringSnappy);
      }
      return s.value;
    };

    const float v60 = simulate_to(60, 0.25F);
    const float v120 = simulate_to(120, 0.25F);
    const float v144 = simulate_to(144, 0.25F);
    REQUIRE(v60 == Catch::Approx(v120).margin(0.5F));
    REQUIRE(v120 == Catch::Approx(v144).margin(0.5F));
  }
}

TEST_CASE("Spring1D remains unconditionally stable under large dt spikes and invalid dt values",
          "[unit][desktop-core][motion]") {
  using namespace orangutan::vkui;

  for (const float spike_dt : {0.1F, 0.5F, 1.0F, 10.0F}) {
    INFO("spike_dt=" << spike_dt);
    Spring1D s;
    s.snap(0.0F);
    s.target = 1.0F;

    // Single massive spike must stay finite and bounded (clamped to <= 0.05s).
    s.step(spike_dt, kSpringSnappy);
    REQUIRE(std::isfinite(s.value));
    REQUIRE(std::isfinite(s.velocity));
    REQUIRE(s.value > 0.0F);
    REQUIRE(s.value < 1.15F);

    // Repeated spikes still converge cleanly without numerical blowup.
    for (int i = 0; i < 60; ++i) {
      s.step(spike_dt, kSpringSnappy);
      REQUIRE(std::isfinite(s.value));
      REQUIRE(std::isfinite(s.velocity));
      REQUIRE(s.value >= -0.2F);
      REQUIRE(s.value <= 1.2F);
    }
    REQUIRE(s.is_settled());
    REQUIRE(s.value == 1.0F);
  }

  SECTION("Non-positive and non-finite dt values are safe no-ops") {
    Spring1D s;
    s.snap(0.25F);
    s.target = 1.0F;
    s.step(0.0F, kSpringSnappy);
    s.step(-0.016F, kSpringSnappy);
    s.step(std::numeric_limits<float>::quiet_NaN(), kSpringSnappy);
    s.step(std::numeric_limits<float>::infinity(), kSpringSnappy);
    REQUIRE(s.value == 0.25F);
    REQUIRE(s.velocity == 0.0F);
  }
}

TEST_CASE("MotionStore handles first-frame snap, same-frame idempotency, active motion, and stale pruning",
          "[unit][desktop-core][motion]") {
  using namespace orangutan::vkui;

  MotionStore store;

  SECTION("First observation snaps when snap_if_new is true and animates when false") {
    store.begin_frame(1.0F / 60.0F);
    REQUIRE(store.spring(10ULL, 42.0F, kSpringSnappy, true) == 42.0F);
    REQUIRE(store.smooth(11ULL, 1.0F, 16.0F, true) == 1.0F);
    REQUIRE_FALSE(store.has_active_motion());

    const float v_spring = store.spring(12ULL, 1.0F, kSpringGentle, false);
    const float v_smooth = store.smooth(13ULL, 1.0F, 16.0F, false);
    REQUIRE(v_spring > 0.0F);
    REQUIRE(v_spring < 1.0F);
    REQUIRE(v_smooth > 0.0F);
    REQUIRE(v_smooth < 1.0F);
    REQUIRE(store.has_active_motion());
  }

  SECTION("Double-calling spring or smooth within the same frame_gen does not double-step") {
    store.begin_frame(1.0F / 60.0F);
    REQUIRE(store.spring(1ULL, 0.0F, kSpringSnappy, true) == 0.0F);
    REQUIRE(store.smooth(2ULL, 0.0F, 16.0F, true) == 0.0F);

    store.begin_frame(1.0F / 60.0F);
    const float s1 = store.spring(1ULL, 1.0F, kSpringSnappy);
    const float s2 = store.spring(1ULL, 1.0F, kSpringSnappy);
    REQUIRE(s1 > 0.0F);
    REQUIRE(s1 == s2);

    const float e1 = store.smooth(2ULL, 1.0F, 16.0F);
    const float e2 = store.smooth(2ULL, 1.0F, 16.0F);
    REQUIRE(e1 > 0.0F);
    REQUIRE(e1 == e2);

    // Next frame advances strictly further.
    store.begin_frame(1.0F / 60.0F);
    const float s3 = store.spring(1ULL, 1.0F, kSpringSnappy);
    const float e3 = store.smooth(2ULL, 1.0F, 16.0F);
    REQUIRE(s3 > s1);
    REQUIRE(e3 > e1);
  }

  SECTION("Stale keys are pruned automatically while active keys are retained") {
    store.begin_frame(1.0F / 60.0F);
    static_cast<void>(store.spring(100ULL, 1.0F));
    static_cast<void>(store.spring(101ULL, 2.0F));
    static_cast<void>(store.smooth(200ULL, 1.0F));
    static_cast<void>(store.smooth(201ULL, 2.0F));
    REQUIRE(store.spring_count() == 2U);
    REQUIRE(store.smooth_count() == 2U);

    // Keep keys 100 and 200 alive while letting 101 and 201 go stale past kStaleFrameWindow + kPruneInterval.
    for (std::uint64_t f = 0; f < MotionStore::kStaleFrameWindow + MotionStore::kPruneInterval; ++f) {
      store.begin_frame(1.0F / 60.0F);
      static_cast<void>(store.spring(100ULL, 1.0F));
      static_cast<void>(store.smooth(200ULL, 1.0F));
    }

    REQUIRE(store.contains_spring(100ULL));
    REQUIRE_FALSE(store.contains_spring(101ULL));
    REQUIRE(store.contains_smooth(200ULL));
    REQUIRE_FALSE(store.contains_smooth(201ULL));
    REQUIRE(store.spring_count() == 1U);
    REQUIRE(store.smooth_count() == 1U);
  }

  SECTION("set_reduced(true) snaps springs and smoothers immediately with zero active motion") {
    store.set_reduced(true);
    store.begin_frame(1.0F / 60.0F);
    REQUIRE(store.spring(500ULL, 100.0F, kSpringGentle, false) == Catch::Approx(100.0F));
    REQUIRE(store.smooth(501ULL, 1.0F, 8.0F, false) == Catch::Approx(1.0F));
    REQUIRE(store.spring_px(502ULL, 640.0F, kSpringResize, false) == Catch::Approx(640.0F));
    REQUIRE_FALSE(store.has_active_motion());
  }

  SECTION("spring_px glides pixel distances cleanly and settles within 0.25px without subpixel tails") {
    store.begin_frame(1.0F / 60.0F);
    REQUIRE(store.spring_px(700ULL, 100.0F, kSpringResize, true) == 100.0F);
    REQUIRE_FALSE(store.has_active_motion());

    store.begin_frame(1.0F / 60.0F);
    const float p1 = store.spring_px(700ULL, 400.0F, kSpringResize);
    const float p2 = store.spring_px(700ULL, 400.0F, kSpringResize);
    REQUIRE(p1 > 100.0F);
    REQUIRE(p1 < 400.0F);
    REQUIRE(p1 == p2);
    REQUIRE(store.has_active_motion());

    float cur = p1;
    for (int f = 0; f < 30; ++f) {
      store.begin_frame(1.0F / 60.0F);
      cur = store.spring_px(700ULL, 400.0F, kSpringResize);
    }
    REQUIRE(cur == 400.0F);
    REQUIRE_FALSE(store.has_active_motion());
  }
}

TEST_CASE("lerp_theme interpolates all Theme colors, syntax tokens, and chart_colors across endpoints and midpoint",
          "[unit][desktop-core][motion]") {
  using namespace orangutan::vkui;

  const Theme light = light_theme();
  const Theme dark = dark_theme();

  SECTION("t=0 and t<0 match light_theme exactly; t=1 and t>1 match dark_theme exactly") {
    const Theme at0 = lerp_theme(light, dark, 0.0F);
    const Theme below0 = lerp_theme(light, dark, -0.5F);
    REQUIRE_FALSE(at0.dark);
    REQUIRE_FALSE(below0.dark);
    require_color_approx(at0.bg, light.bg, 1e-6F);
    require_color_approx(at0.text, light.text, 1e-6F);
    require_color_approx(at0.accent, light.accent, 1e-6F);
    require_color_approx(at0.syntax.keyword, light.syntax.keyword, 1e-6F);
    require_color_approx(at0.chart_colors[0], light.chart_colors[0], 1e-6F);
    require_color_approx(below0.bg, light.bg, 1e-6F);

    const Theme at1 = lerp_theme(light, dark, 1.0F);
    const Theme above1 = lerp_theme(light, dark, 1.5F);
    REQUIRE(at1.dark);
    REQUIRE(above1.dark);
    require_color_approx(at1.bg, dark.bg, 1e-6F);
    require_color_approx(at1.text, dark.text, 1e-6F);
    require_color_approx(at1.accent, dark.accent, 1e-6F);
    require_color_approx(at1.syntax.keyword, dark.syntax.keyword, 1e-6F);
    require_color_approx(at1.chart_colors[7], dark.chart_colors[7], 1e-6F);
    require_color_approx(above1.bg, dark.bg, 1e-6F);
  }

  SECTION("t=0.5 produces exact smooth midpoints across chrome, syntax, and chart palette") {
    const Theme mid = lerp_theme(light, dark, 0.5F);
    const Theme just_below_mid = lerp_theme(light, dark, 0.49F);
    REQUIRE(mid.dark);
    REQUIRE_FALSE(just_below_mid.dark);

    require_color_approx(mid.bg, lerp_color(light.bg, dark.bg, 0.5F));
    require_color_approx(mid.surface, lerp_color(light.surface, dark.surface, 0.5F));
    require_color_approx(mid.raised, lerp_color(light.raised, dark.raised, 0.5F));
    require_color_approx(mid.text, lerp_color(light.text, dark.text, 0.5F));
    require_color_approx(mid.accent, lerp_color(light.accent, dark.accent, 0.5F));
    require_color_approx(mid.shadow, lerp_color(light.shadow, dark.shadow, 0.5F));
    require_color_approx(mid.top_highlight, lerp_color(light.top_highlight, dark.top_highlight, 0.5F));
    require_color_approx(mid.chart_hatch_stripe, lerp_color(light.chart_hatch_stripe, dark.chart_hatch_stripe, 0.5F));
    require_color_approx(mid.syntax.plain, lerp_color(light.syntax.plain, dark.syntax.plain, 0.5F));
    require_color_approx(mid.syntax.keyword, lerp_color(light.syntax.keyword, dark.syntax.keyword, 0.5F));
    require_color_approx(mid.syntax.string, lerp_color(light.syntax.string, dark.syntax.string, 0.5F));
    require_color_approx(mid.syntax.preprocessor,
                         lerp_color(light.syntax.preprocessor, dark.syntax.preprocessor, 0.5F));
    for (std::size_t i = 0; i < mid.chart_colors.size(); ++i) {
      require_color_approx(mid.chart_colors[i], lerp_color(light.chart_colors[i], dark.chart_colors[i], 0.5F));
    }

    // Reverse transition dark -> light respects endpoint dark flags too.
    const Theme rev0 = lerp_theme(dark, light, 0.0F);
    const Theme rev1 = lerp_theme(dark, light, 1.0F);
    REQUIRE(rev0.dark);
    REQUIRE_FALSE(rev1.dark);
  }
}

TEST_CASE("MotionStore dwell hover-intent and ephemeral remount springs behave cleanly",
          "[unit][desktop-core][motion]") {
  using namespace orangutan::vkui;

  MotionStore store;
  constexpr std::uint64_t kHoverId = 1001ULL;
  constexpr std::uint64_t kPopId = 2002ULL;

  // Hover dwell ramps linearly up to max_sec and keeps active motion alive until reached.
  store.begin_frame(0.016F);
  REQUIRE(store.dwell(kHoverId, true, 0.08F) == Catch::Approx(0.0F).margin(1e-5F));
  REQUIRE(store.has_active_motion());

  for (int i = 0; i < 6; ++i) {
    store.begin_frame(0.016F);
    static_cast<void>(store.dwell(kHoverId, true, 0.08F));
  }
  REQUIRE(store.dwell(kHoverId, true, 0.08F) == Catch::Approx(0.08F).margin(1e-5F));
  REQUIRE_FALSE(store.has_active_motion());

  // Leaving hover resets dwell to zero immediately.
  store.begin_frame(0.016F);
  REQUIRE(store.dwell(kHoverId, false, 0.08F) == Catch::Approx(0.0F).margin(1e-5F));
  REQUIRE_FALSE(store.has_active_motion());

  // Reduced motion snaps dwell to max immediately.
  store.set_reduced(true);
  store.begin_frame(0.016F);
  REQUIRE(store.dwell(kHoverId, true, 0.30F) == Catch::Approx(0.30F).margin(1e-5F));
  store.set_reduced(false);

  // Ephemeral popover spring (snap_if_new=false) re-enters from 0 after being unmounted >2 frames.
  store.begin_frame(0.016F);
  float v = 0.0F;
  for (int i = 0; i < 60; ++i) {
    store.begin_frame(0.016F);
    v = store.spring(kPopId, 1.0F, kSpringCrisp, false);
  }
  REQUIRE(v > 0.98F);
  for (int i = 0; i < 4; ++i) {
    store.begin_frame(0.016F);
  }
  const float remounted = store.spring(kPopId, 1.0F, kSpringCrisp, false);
  REQUIRE(remounted < 0.25F);
}

TEST_CASE("Theme elevation tokens, WCAG AA ink contrast, and concentric radii satisfy invariants",
          "[unit][desktop-core][theme]") {
  using namespace orangutan::vkui;

  auto rel_lum = [](Color c) noexcept -> double {
    auto lin = [](float v) noexcept -> double {
      const double d = static_cast<double>(v);
      return d <= 0.04045 ? (d / 12.92) : std::pow((d + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
  };
  auto contrast = [&rel_lum](Color a, Color b) noexcept -> double {
    const double la = rel_lum(a);
    const double lb = rel_lum(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
  };

  const Theme lt = light_theme();
  const Theme dt = dark_theme();

  // Architectural sheet elevation stratification:
  // Outer chrome (bg/sidebar/rail) is unified; Light lifts sheets above chrome (surface > panel > bg);
  // Dark ascends monotonically (bg < surface < panel < raised).
  REQUIRE(rel_lum(lt.surface) > rel_lum(lt.panel));
  REQUIRE(rel_lum(lt.panel) > rel_lum(lt.bg));
  REQUIRE(rel_lum(dt.bg) < rel_lum(dt.surface));
  REQUIRE(rel_lum(dt.surface) < rel_lum(dt.panel));
  REQUIRE(rel_lum(dt.panel) < rel_lum(dt.raised));

  // WCAG AA >= 4.5:1 contrast for primary text, subtext, and muted inks on both primary sheet and outer chrome.
  REQUIRE(contrast(lt.text, lt.surface) >= 12.0);
  REQUIRE(contrast(lt.text, lt.bg) >= 12.0);
  REQUIRE(contrast(lt.subtext, lt.surface) >= 7.0);
  REQUIRE(contrast(lt.subtext, lt.bg) >= 7.0);
  REQUIRE(contrast(lt.muted, lt.surface) >= 4.5);
  REQUIRE(contrast(dt.text, dt.surface) >= 12.0);
  REQUIRE(contrast(dt.text, dt.bg) >= 12.0);
  REQUIRE(contrast(dt.subtext, dt.surface) >= 7.0);
  REQUIRE(contrast(dt.muted, dt.surface) >= 4.5);

  // Concentric inner radii obey R_inner = max(min_r, R_outer - inset).
  REQUIRE(concentric_radius(14.0F, 6.0F) == Catch::Approx(8.0F));
  REQUIRE(concentric_radius(10.0F, 5.0F) == Catch::Approx(5.0F));
  REQUIRE(concentric_radius(4.0F, 6.0F) == Catch::Approx(2.0F));
}

TEST_CASE("classify_window_width and compute_content_column adapt cleanly from compact to ultrawide windows",
          "[unit][desktop-core][theme]") {
  using namespace orangutan::vkui;

  // 3-tier responsive breakpoint boundaries.
  REQUIRE(classify_window_width(640.0F) == WindowSizeClass::compact);
  REQUIRE(classify_window_width(720.0F) == WindowSizeClass::compact);
  REQUIRE(classify_window_width(859.9F) == WindowSizeClass::compact);
  REQUIRE(classify_window_width(860.0F) == WindowSizeClass::medium);
  REQUIRE(classify_window_width(960.0F) == WindowSizeClass::medium);
  REQUIRE(classify_window_width(1159.9F) == WindowSizeClass::medium);
  REQUIRE(classify_window_width(1160.0F) == WindowSizeClass::expanded);
  REQUIRE(classify_window_width(1440.0F) == WindowSizeClass::expanded);
  REQUIRE(classify_window_width(2560.0F) == WindowSizeClass::expanded);

  // Hysteresis prevents breakpoint chatter when dragging slowly across 860px or 1160px.
  REQUIRE(classify_window_width_hysteresis(865.0F, WindowSizeClass::compact) == WindowSizeClass::compact);
  REQUIRE(classify_window_width_hysteresis(876.0F, WindowSizeClass::compact) == WindowSizeClass::medium);
  REQUIRE(classify_window_width_hysteresis(855.0F, WindowSizeClass::medium) == WindowSizeClass::medium);
  REQUIRE(classify_window_width_hysteresis(843.9F, WindowSizeClass::medium) == WindowSizeClass::compact);
  REQUIRE(classify_window_width_hysteresis(1168.0F, WindowSizeClass::medium) == WindowSizeClass::medium);
  REQUIRE(classify_window_width_hysteresis(1176.0F, WindowSizeClass::medium) == WindowSizeClass::expanded);
  REQUIRE(classify_window_width_hysteresis(1150.0F, WindowSizeClass::expanded) == WindowSizeClass::expanded);
  REQUIRE(classify_window_width_hysteresis(1143.9F, WindowSizeClass::expanded) == WindowSizeClass::medium);
  // Large snap/tile jumps cross multiple tiers immediately.
  REQUIRE(classify_window_width_hysteresis(720.0F, WindowSizeClass::expanded) == WindowSizeClass::compact);
  REQUIRE(classify_window_width_hysteresis(1440.0F, WindowSizeClass::compact) == WindowSizeClass::expanded);

  // Compact detail pane tightens padding to min_pad and fills usable width.
  const ContentColumn narrow = compute_content_column(Rect{200.0F, 0.0F, 360.0F, 600.0F}, 720.0F, 16.0F, 40.0F, 10.0F);
  REQUIRE(narrow.pad_x == Catch::Approx(16.0F));
  REQUIRE(narrow.w == Catch::Approx(318.0F));  // 360 - 10 - 32
  REQUIRE(narrow.x == Catch::Approx(216.0F));

  // Wide detail pane caps reading width to max_w and centers symmetrically within usable pane area.
  const ContentColumn wide = compute_content_column(Rect{250.0F, 0.0F, 2260.0F, 1000.0F}, 720.0F, 16.0F, 40.0F, 10.0F);
  REQUIRE(wide.pad_x == Catch::Approx(40.0F));
  REQUIRE(wide.w == Catch::Approx(720.0F));
  REQUIRE(wide.x == Catch::Approx(250.0F + (2250.0F - 720.0F) * 0.5F));
}

TEST_CASE("numeric_tnum_ranges scopes tnum to digits and numeric separators without touching prose",
          "[unit][desktop-core][shaping]") {
  using namespace orangutan::vkui;

  REQUIRE(numeric_tnum_ranges("file-write permission").empty());
  REQUIRE(numeric_tnum_ranges("03:47 PM") == std::vector<ByteSpan>{{0U, 5U}});
  // '·' (U+00B7) is 2 UTF-8 bytes: "483K " (5) + "·" (2) + " " (1) = 8
  REQUIRE(numeric_tnum_ranges("483K · 99.5% cache") == std::vector<ByteSpan>{{0U, 3U}, {8U, 12U}});
  REQUIRE(numeric_tnum_ranges("delta -4.2 (+12%)") == std::vector<ByteSpan>{{6U, 10U}, {12U, 15U}});
  // Identifier hyphens stay proportional; only the digits get tnum.
  REQUIRE(numeric_tnum_ranges("opus-4-6") == std::vector<ByteSpan>{{5U, 6U}, {7U, 8U}});
}

TEST_CASE("cjk_latin_gaps locates CJK-Latin boundaries without false positives on spaces, punctuation, or emoji",
          "[unit][desktop-core][shaping]") {
  using namespace orangutan::vkui;

  SECTION("inserts gaps at direct CJK-Latin and CJK-digit transitions") {
    // "已接入" = 9 UTF-8 bytes
    REQUIRE(cjk_latin_gaps("已接入desktop") == std::vector<std::uint32_t>{9U});
    // "共" = 3 bytes, "3" = 1 byte
    REQUIRE(cjk_latin_gaps("共3个") == std::vector<std::uint32_t>{3U, 4U});
    REQUIRE(cjk_latin_gaps("Git仓库") == std::vector<std::uint32_t>{3U});
  }

  SECTION("ignores existing whitespace, CJK punctuation, and emoji") {
    REQUIRE(cjk_latin_gaps("已接入 desktop").empty());
    REQUIRE(cjk_latin_gaps("「Hello」").empty());
    REQUIRE(cjk_latin_gaps("Hello。世界").empty());
    REQUIRE(cjk_latin_gaps("16/16 suites").empty());
    // "🚀" = 4 bytes, "Hello" = 5 bytes -> boundary before "世" is byte 9
    REQUIRE(cjk_latin_gaps("🚀Hello世界") == std::vector<std::uint32_t>{9U});
  }
}

TEST_CASE("inter_tracking_em matches Inter official dynamic metrics curve", "[unit][desktop-core][shaping]") {
  using namespace orangutan::vkui;

  // Values independently derived from Inter dynamic metrics table (rsms.me/inter/dynmetrics).
  REQUIRE(inter_tracking_em(11.0F) == Catch::Approx(0.0048F).margin(0.001F));
  REQUIRE(inter_tracking_em(14.0F) == Catch::Approx(-0.0062F).margin(0.001F));
  REQUIRE(inter_tracking_em(16.0F) == Catch::Approx(-0.0110F).margin(0.001F));
  REQUIRE(inter_tracking_em(20.0F) == Catch::Approx(-0.0167F).margin(0.001F));
  REQUIRE(inter_tracking_em(24.0F) == Catch::Approx(-0.0195F).margin(0.001F));

  REQUIRE(inter_tracking_em(11.0F) > inter_tracking_em(14.0F));
  REQUIRE(inter_tracking_em(14.0F) > inter_tracking_em(20.0F));
  REQUIRE(inter_tracking_em(20.0F) > inter_tracking_em(24.0F));
}

TEST_CASE("shaped_caret_x and shaped_hit_test_x respect UTF-8 clusters and gaps", "[unit][desktop-core][shaping]") {
  using namespace orangutan::vkui;

  // "共3个": cluster 0 (x=0, adv=14), gap +2.8, cluster 3 (x=16.8, adv=8), gap +2.8, cluster 4 (x=27.6, adv=14)
  const std::string text = "共3个";
  ShapedLine line{};
  line.glyphs = {
      ShapedGlyph{.glyph = 1, .face = 1, .x = 0.0F, .advance = 14.0F, .cluster = 0U},
      ShapedGlyph{.glyph = 2, .face = 0, .x = 16.8F, .advance = 8.0F, .cluster = 3U},
      ShapedGlyph{.glyph = 3, .face = 1, .x = 27.6F, .advance = 14.0F, .cluster = 4U},
  };
  line.width = 41.6F;

  REQUIRE(shaped_caret_x(line, text, 0U) == Catch::Approx(0.0F));
  REQUIRE(shaped_caret_x(line, text, 3U) == Catch::Approx(16.8F));
  REQUIRE(shaped_caret_x(line, text, 4U) == Catch::Approx(27.6F));
  REQUIRE(shaped_caret_x(line, text, text.size()) == Catch::Approx(41.6F));

  REQUIRE(shaped_hit_test_x(line, text, -5.0F) == 0U);
  REQUIRE(shaped_hit_test_x(line, text, 5.0F) == 0U);
  REQUIRE(shaped_hit_test_x(line, text, 10.0F) == 3U);
  REQUIRE(shaped_hit_test_x(line, text, 19.0F) == 3U);
  REQUIRE(shaped_hit_test_x(line, text, 23.0F) == 4U);
  REQUIRE(shaped_hit_test_x(line, text, 36.0F) == text.size());
  REQUIRE(shaped_hit_test_x(line, text, 99.0F) == text.size());
}

TEST_CASE("Markdown AST parses setext headings, GFM alerts, footnotes, and streaming inline closure",
          "[unit][desktop-core][markdown]") {
  SECTION("setext headings === and --- without breaking thematic breaks or lists") {
    const md::Document doc =
        md::parse("Main Title\n===\n\nSection Two\n---\n\nParagraph\n\n---\n\nText\n- list item\n");
    REQUIRE(doc.blocks.size() == 6U);
    REQUIRE(doc.blocks[0].is<md::Heading>());
    REQUIRE(doc.blocks[0].as<md::Heading>()->level == 1);
    REQUIRE(md::plain_text(doc.blocks[0].as<md::Heading>()->spans) == "Main Title");

    REQUIRE(doc.blocks[1].is<md::Heading>());
    REQUIRE(doc.blocks[1].as<md::Heading>()->level == 2);
    REQUIRE(md::plain_text(doc.blocks[1].as<md::Heading>()->spans) == "Section Two");

    REQUIRE(doc.blocks[2].is<md::Paragraph>());
    REQUIRE(doc.blocks[3].is<md::ThematicBreak>());
    REQUIRE(doc.blocks[4].is<md::Paragraph>());
    REQUIRE(doc.blocks[5].is<md::List>());
  }

  SECTION("GFM alerts parse all 5 kinds case-insensitively and leave regular quotes unset") {
    const md::Document doc = md::parse("> [!NOTE]\n> First note.\n\n"
                                       "> [!tip]\n> Helpful tip.\n\n"
                                       "> [!IMPORTANT]\n> Key detail.\n\n"
                                       "> [!WARNING]\n> Watch out.\n\n"
                                       "> [!CAUTION]\n> Destructive.\n\n"
                                       "> Plain quote.\n");
    REQUIRE(doc.blocks.size() == 6U);
    REQUIRE(doc.blocks[0].as<md::Blockquote>()->alert == md::AlertKind::note);
    REQUIRE(doc.blocks[1].as<md::Blockquote>()->alert == md::AlertKind::tip);
    REQUIRE(doc.blocks[2].as<md::Blockquote>()->alert == md::AlertKind::important);
    REQUIRE(doc.blocks[3].as<md::Blockquote>()->alert == md::AlertKind::warning);
    REQUIRE(doc.blocks[4].as<md::Blockquote>()->alert == md::AlertKind::caution);
    REQUIRE_FALSE(doc.blocks[5].as<md::Blockquote>()->alert.has_value());
    REQUIRE(md::plain_text(doc.blocks[0].as<md::Blockquote>()->blocks[0].as<md::Paragraph>()->spans) == "First note.");
  }

  SECTION("footnote references and definitions preserve regular links") {
    const md::Document doc = md::parse("Claim[^1] and [^not-fn](https://oran.dev).\n\n"
                                       "[^1]: Supporting detail.\n"
                                       "    Continuation line.\n");
    REQUIRE(doc.blocks.size() == 2U);
    const auto* para = doc.blocks[0].as<md::Paragraph>();
    REQUIRE(para != nullptr);
    REQUIRE(std::ranges::any_of(para->spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::footnote_ref && s.text == "1";
    }));
    REQUIRE(std::ranges::any_of(para->spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::link && s.url == "https://oran.dev";
    }));

    const auto* fn = doc.blocks[1].as<md::FootnoteDef>();
    REQUIRE(fn != nullptr);
    REQUIRE(fn->label == "1");
    REQUIRE(fn->blocks.size() == 1U);
    REQUIRE(md::plain_text(fn->blocks[0].as<md::Paragraph>()->spans) == "Supporting detail.\nContinuation line.");
  }

  SECTION("streaming=true speculatively closes dangling inline markers in the final block only") {
    const md::Document bold_doc = md::parse("Hello **world", {.streaming = true});
    REQUIRE(bold_doc.blocks.size() == 1U);
    const auto& bold_spans = bold_doc.blocks[0].as<md::Paragraph>()->spans;
    REQUIRE(bold_spans.size() == 2U);
    REQUIRE(bold_spans[0].kind == md::InlineKind::text);
    REQUIRE(bold_spans[1].kind == md::InlineKind::bold);
    REQUIRE(bold_spans[1].text == "world");

    const md::Document code_doc = md::parse("Run `xmake test", {.streaming = true});
    REQUIRE(code_doc.blocks[0].as<md::Paragraph>()->spans.back().kind == md::InlineKind::inline_code);
    REQUIRE(code_doc.blocks[0].as<md::Paragraph>()->spans.back().text == "xmake test");

    const md::Document link_doc = md::parse("See [docs](https://oran", {.streaming = true});
    const auto& link_spans = link_doc.blocks[0].as<md::Paragraph>()->spans;
    REQUIRE(link_spans.back().kind == md::InlineKind::link);
    REQUIRE(link_spans.back().text == "docs");
    REQUIRE(link_spans.back().url.empty());

    // Lone trailing opener waiting for next token is hidden cleanly.
    const md::Document lone_doc = md::parse("Ready **", {.streaming = true});
    REQUIRE(md::plain_text(lone_doc.blocks[0].as<md::Paragraph>()->spans) == "Ready ");
  }
}

TEST_CASE("Markdown AST extracts inline and display math safely while protecting currency and streaming",
          "[unit][desktop-core][markdown][math]") {
  SECTION("Pandoc single-dollar rules protect currency and escaped dollars while allowing real inline math") {
    const auto currency = md::parse_inlines("Price is $5 and $10, or $5.00 to $10.00.");
    REQUIRE(
        std::ranges::none_of(currency, [](const md::InlineSpan& s) { return s.kind == md::InlineKind::math_inline; }));
    REQUIRE(md::plain_text(currency) == "Price is $5 and $10, or $5.00 to $10.00.");

    const auto escaped = md::parse_inlines("Literal \\$x\\$ not math.");
    REQUIRE(
        std::ranges::none_of(escaped, [](const md::InlineSpan& s) { return s.kind == md::InlineKind::math_inline; }));
    REQUIRE(md::plain_text(escaped) == "Literal $x$ not math.");

    // Currency followed by valid inline math on the same line must still parse the math and ignore underscores inside.
    const auto mixed = md::parse_inlines("Budget $50, solve $x_1 + x_2 = 1$ and \\(\\alpha + \\beta\\).");
    std::vector<std::string> math_spans;
    for (const auto& s : mixed) {
      if (s.kind == md::InlineKind::math_inline) {
        math_spans.push_back(s.text);
      }
      REQUIRE(s.kind != md::InlineKind::italic);
    }
    REQUIRE(math_spans == std::vector<std::string>{"x_1 + x_2 = 1", "\\alpha + \\beta"});
  }

  SECTION("Inline math protects asterisks inside emphasis and pipes inside GFM tables") {
    const auto emph = md::parse_inlines("**Compute $a * b$ now**");
    REQUIRE(std::ranges::any_of(emph, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::math_inline && s.text == "a * b";
    }));
    REQUIRE(std::ranges::any_of(emph, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::bold && s.text.contains("Compute");
    }));

    const md::Document tdoc = md::parse("| Metric | Formula |\n| --- | --- |\n| L2 | $\\|x\\|_2$ |\n");
    REQUIRE(tdoc.blocks.size() == 1U);
    const auto* tbl = tdoc.blocks[0].as<md::Table>();
    REQUIRE(tbl != nullptr);
    REQUIRE(tbl->rows.size() == 1U);
    REQUIRE(tbl->rows[0].size() == 2U);
    REQUIRE(std::ranges::any_of(tbl->rows[0][1], [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::math_inline && s.text == "\\|x\\|_2";
    }));
  }

  SECTION("Display math supports $$, \\[...\\], and fenced math blocks while distinguishing inline $$") {
    const md::Document doc = md::parse("$$E = mc^2$$\n\n"
                                       "$$\n"
                                       "a^2 + b^2 = c^2\n"
                                       "$$\n\n"
                                       "\\[\\nabla \\cdot E = \\frac{\\rho}{\\varepsilon_0}\\]\n\n"
                                       "```math\n"
                                       "\\det(A - \\lambda I) = 0\n"
                                       "```\n\n"
                                       "$$x+1$$ stays inline when followed by prose.\n");
    REQUIRE(doc.blocks.size() == 5U);
    for (std::size_t i = 0; i < 4U; ++i) {
      const auto* mb = doc.blocks[i].as<md::MathBlock>();
      REQUIRE(mb != nullptr);
      REQUIRE(mb->closed);
    }
    REQUIRE(doc.blocks[0].as<md::MathBlock>()->tex == "E = mc^2");
    REQUIRE(doc.blocks[1].as<md::MathBlock>()->tex == "a^2 + b^2 = c^2");
    REQUIRE(doc.blocks[2].as<md::MathBlock>()->tex == "\\nabla \\cdot E = \\frac{\\rho}{\\varepsilon_0}");
    REQUIRE(doc.blocks[3].as<md::MathBlock>()->tex == "\\det(A - \\lambda I) = 0");

    const auto* p = doc.blocks[4].as<md::Paragraph>();
    REQUIRE(p != nullptr);
    REQUIRE(p->spans.size() >= 2U);
    REQUIRE(p->spans[0].kind == md::InlineKind::math_inline);
    REQUIRE(p->spans[0].text == "x+1");
  }

  SECTION("Streaming keeps unclosed inline $ literal and emits unclosed MathBlock for $$ and \\[") {
    const md::Document inline_open = md::parse("Partial $x + \\frac{1", {.streaming = true});
    REQUIRE(inline_open.blocks.size() == 1U);
    const auto* p = inline_open.blocks[0].as<md::Paragraph>();
    REQUIRE(p != nullptr);
    REQUIRE(
        std::ranges::none_of(p->spans, [](const md::InlineSpan& s) { return s.kind == md::InlineKind::math_inline; }));
    REQUIRE(md::plain_text(p->spans) == "Partial $x + \\frac{1");

    const md::Document block_open = md::parse("Intro\n$$\n\\sum_{i=1}^n", {.streaming = true});
    REQUIRE(block_open.blocks.size() == 2U);
    const auto* mb = block_open.blocks[1].as<md::MathBlock>();
    REQUIRE(mb != nullptr);
    REQUIRE_FALSE(mb->closed);
    REQUIRE(mb->tex == "\\sum_{i=1}^n");

    const md::Document bracket_open = md::parse("\\[\n\\int_0^1 f(x)\\,dx", {.streaming = true});
    REQUIRE(bracket_open.blocks.size() == 1U);
    const auto* mb2 = bracket_open.blocks[0].as<md::MathBlock>();
    REQUIRE(mb2 != nullptr);
    REQUIRE_FALSE(mb2->closed);
  }
}

TEST_CASE("Markdown parse_appended matches full parse at every UTF-8 boundary across rich documents",
          "[unit][desktop-core][markdown][streaming]") {
  const std::string corpus = "# Release Summary\n\n"
                             "Setext Heading\n"
                             "===\n\n"
                             "Intro with **bold**, `inline_code`, and footnote[^1].\n\n"
                             "> [!IMPORTANT]\n"
                             "> 已接入 `personal.db`，支持增量解析与实时流式渲染。\n\n"
                             "| Metric | Before | After |\n"
                             "| :--- | ---: | ---: |\n"
                             "| Idle CPU | 28.4% | 0.2% |\n"
                             "| Frame p95 | 14.2ms | 1.8ms |\n\n"
                             "- [x] Incremental AST reuse\n"
                             "- [ ] LayoutTree block cache\n"
                             "  - Nested bullet\n\n"
                             "```cpp\n"
                             "auto doc = md::parse_appended(prev, text, {.streaming = true});\n"
                             "```\n\n"
                             "Subheading\n"
                             "---\n\n"
                             "Final paragraph with [link](https://oran.dev) and ~~strike~~.\n\n"
                             "Inline math $x_1 + x_2 = \\alpha$ and \\(\\beta^2\\), plus $5 and $10 currency.\n\n"
                             "$$E = mc^2$$\n\n"
                             "$$\n"
                             "\\int_0^\\infty e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}\n"
                             "$$\n\n"
                             "\\[\n"
                             "\\sum_{i=1}^{n} i = \\frac{n(n+1)}{2}\n"
                             "\\]\n\n"
                             "```math\n"
                             "A = \\begin{pmatrix} 1 & 2 \\\\ 3 & 4 \\end{pmatrix}\n"
                             "```\n\n"
                             "[^1]: Benchmarked on 1440x900 release build.\n";

  // Collect every valid UTF-8 codepoint boundary in `corpus`.
  std::vector<std::size_t> boundaries;
  for (std::size_t i = 0; i < corpus.size();) {
    boundaries.push_back(i);
    i += orangutan::vkui::decode_utf8_codepoint(corpus, i).len;
  }
  boundaries.push_back(corpus.size());

  SECTION("single-step append from every prefix equals full parse (streaming=false and streaming=true)") {
    for (const bool streaming : {false, true}) {
      const md::ParseOptions opt{.streaming = streaming};
      const md::Document expected_full = md::parse(corpus, opt);
      for (const std::size_t cut : boundaries) {
        const md::Document prefix_doc = md::parse(std::string_view{corpus}.substr(0, cut), opt);
        const md::Document actual = md::parse_appended(prefix_doc, corpus, opt);
        REQUIRE(actual == expected_full);
      }
    }
  }

  SECTION("continuous chunk-by-chunk streaming equals full parse at every step") {
    md::Document stream_doc;
    for (const std::size_t cut : boundaries) {
      const std::string_view prefix = std::string_view{corpus}.substr(0, cut);
      stream_doc = md::parse_appended(stream_doc, prefix, {.streaming = true});
      const md::Document expected = md::parse(prefix, {.streaming = true});
      REQUIRE(stream_doc == expected);
    }
    const md::Document finalized = md::parse_appended(stream_doc, corpus, {.streaming = false});
    REQUIRE(finalized == md::parse(corpus, {.streaming = false}));
  }
}

namespace {

class FixedAdvanceMeasurer : public md::TextMeasurer {
public:
  float advance(std::string_view utf8, float pt, orangutan::vkui::FontStyle) override {
    const float scale = pt / 14.0F;
    float w = 0.0F;
    std::size_t pos = 0U;
    while (pos < utf8.size()) {
      const auto [cp, len] = orangutan::vkui::decode_utf8_codepoint(utf8, pos);
      if (len == 0U) {
        break;
      }
      w += (orangutan::vkui::is_cjk_or_wide(cp) ? 14.0F : 8.0F) * scale;
      pos += len;
    }
    return w;
  }

  orangutan::vkui::FontMetrics metrics(float pt, orangutan::vkui::FontStyle) override {
    return orangutan::vkui::FontMetrics{
        .ascent = pt * 0.9F,
        .descent = pt * 0.25F,
        .cap_height = pt * 0.72F,
        .x_height = pt * 0.52F,
        .line_height = pt * 1.5F,
    };
  }
};

}  // namespace

TEST_CASE("Markdown LayoutTree caches per block, wraps Latin/CJK cleanly, and extracts plain text",
          "[unit][desktop-core][markdown][layout]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  md::BlockLayoutCache cache{64U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION("block cache reuses unchanged blocks across repeat layouts and incremental appends") {
    const std::string base = "# Title\n\nFirst paragraph.\n\nSecond paragraph.";
    const md::Document doc1 = md::parse(base);
    const md::DocLayout l1 = md::layout_markdown(doc1, style, 400.0F, measurer, cache);
    REQUIRE(l1.blocks.size() == 3U);
    REQUIRE(cache.hit_count() == 0U);
    REQUIRE(cache.miss_count() == 3U);

    // Repeating at the same width hits every block.
    const md::DocLayout l2 = md::layout_markdown(doc1, style, 400.0F, measurer, cache);
    REQUIRE(cache.hit_count() == 3U);
    REQUIRE(cache.miss_count() == 3U);
    REQUIRE(l2.height == Catch::Approx(l1.height));

    // Appending a 4th paragraph reuses all 3 prior blocks and misses only the new block.
    const std::string extended = base + "\n\nThird paragraph.";
    const md::Document doc2 = md::parse_appended(doc1, extended);
    const md::DocLayout l3 = md::layout_markdown(doc2, style, 400.0F, measurer, cache);
    REQUIRE(l3.blocks.size() == 4U);
    REQUIRE(cache.hit_count() == 6U);
    REQUIRE(cache.miss_count() == 4U);

    // Changing layout width invalidates cached width key.
    const md::DocLayout l4 = md::layout_markdown(doc1, style, 260.0F, measurer, cache);
    REQUIRE(cache.miss_count() == 7U);
    REQUIRE(l4.height >= l1.height);
  }

  SECTION("wrapping breaks Latin words and CJK characters within max_width") {
    const md::Document doc = md::parse("Hello world testing wrapping\n\n支持中英文混排自动换行排版引擎测试");
    const md::DocLayout laid = md::layout_markdown(doc, style, 100.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 2U);
    REQUIRE(laid.blocks[0]->width <= 100.5F);
    REQUIRE(laid.blocks[0]->height > 21.0F);
    REQUIRE(laid.blocks[1]->width <= 100.5F);
    REQUIRE(laid.blocks[1]->height > 42.0F);
  }

  SECTION("is_numeric_column and compute_auto_table_widths handle mixed and overflowing tables") {
    const md::Document tdoc = md::parse("| Metric | Before | After | Status |\n"
                                        "| :--- | :--- | :--- | :--- |\n"
                                        "| Idle CPU | 28.4% | 0.2% | ok |\n"
                                        "| Latency | 14.2ms | 1.8ms | ok |\n"
                                        "| Memory | $1.20 | $0.45 | good |\n"
                                        "| Count | 420 | 420 | ok |\n");
    const auto* tbl = tdoc.blocks[0].as<md::Table>();
    REQUIRE(tbl != nullptr);
    REQUIRE_FALSE(md::is_numeric_column(*tbl, 0U));
    REQUIRE(md::is_numeric_column(*tbl, 1U));
    REQUIRE(md::is_numeric_column(*tbl, 2U));
    REQUIRE_FALSE(md::is_numeric_column(*tbl, 3U));

    const std::array<float, 3> mins = {80.0F, 80.0F, 80.0F};
    const std::array<float, 3> maxs = {100.0F, 260.0F, 120.0F};
    const auto fitted = md::compute_auto_table_widths(mins, maxs, 360.0F, true);
    REQUIRE(fitted.size() == 3U);
    REQUIRE(fitted[0] + fitted[1] + fitted[2] == Catch::Approx(360.0F).margin(0.5F));
    REQUIRE(fitted[1] > fitted[2]);
    REQUIRE(fitted[2] > fitted[0]);

    // When sum(min) > avail and allow_overflow=true, columns keep min widths so table scrolls horizontally.
    const auto overflowed = md::compute_auto_table_widths(mins, maxs, 180.0F, true);
    REQUIRE(overflowed[0] + overflowed[1] + overflowed[2] == Catch::Approx(240.0F).margin(0.5F));
  }

  SECTION("extract_plain_text joins blocks with newlines and table cells with tabs") {
    const md::Document doc = md::parse("Alpha beta\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n\nGamma");
    const md::DocLayout laid = md::layout_markdown(doc, style, 500.0F, measurer, cache);
    const std::string full = md::extract_plain_text(laid, 0U, laid.total_plain_bytes);
    REQUIRE(full == "Alpha beta\nA\tB\n1\t2\nGamma");
    // Partial range across paragraph into table header.
    REQUIRE(md::extract_plain_text(laid, 6U, 14U) == "beta\nA\tB");
  }

  SECTION("word_bounds_at isolates Latin identifiers, CJK runs, and whitespace cleanly") {
    const std::string s = "run desktop_routines 测试123!";
    const auto [w0, w1] = md::word_bounds_at(s, 6U);  // inside "desktop_routines"
    REQUIRE(s.substr(w0, w1 - w0) == "desktop_routines");
    // "run desktop_routines " = 21 bytes; "测试" = 6 bytes
    const auto [c0, c1] = md::word_bounds_at(s, 21U);
    REQUIRE(s.substr(c0, c1 - c0) == "测试");
    const auto [n0, n1] = md::word_bounds_at(s, 28U);
    REQUIRE(s.substr(n0, n1 - n0) == "123");
  }

  SECTION("code blocks support line numbers, >30 line collapse, diff tint, and clean plain copy") {
    std::string long_code = "```cpp\n";
    for (int i = 1; i <= 35; ++i) {
      long_code += "int v" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    }
    long_code += "```\n";
    const md::Document doc = md::parse(long_code);

    const md::DocLayout collapsed = md::layout_markdown(doc, style, 480.0F, measurer, cache);
    const auto& cblk = *collapsed.blocks[0];
    REQUIRE(std::ranges::any_of(cblk.runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::code_line_num && !r.selectable && r.text == "1";
    }));
    // Quiet header displays language label only — never a noisy line-count suffix ("· N lines").
    REQUIRE(std::ranges::none_of(cblk.runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::marker && (r.text.contains("lines") || r.text.contains("line"));
    }));
    REQUIRE(std::ranges::any_of(cblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_code_collapse && a.label == "Show 5 more lines";
    }));
    // Plain text excludes decorative line numbers.
    REQUIRE(cblk.plain.starts_with("int v1 = 1;"));

    md::LayoutOptions exp_opts{.is_code_expanded = [](std::size_t) { return true; }};
    const md::DocLayout expanded = md::layout_markdown(doc, style, 480.0F, measurer, cache, exp_opts);
    REQUIRE(expanded.height > collapsed.height);
    REQUIRE(std::ranges::any_of(expanded.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_code_collapse && a.label == "Collapse";
    }));

    const md::Document diff_doc = md::parse("```diff\n-old\n+new\n```\n");
    const md::DocLayout diff_layout = md::layout_markdown(diff_doc, style, 400.0F, measurer, cache);
    // Single borderless surface + 2 diff row tint rects (no outer border, no header divider, no left stripe bars).
    const auto surface_count = std::ranges::count_if(diff_layout.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::rect;
    });
    REQUIRE(surface_count == 3);
    REQUIRE(
        std::ranges::all_of(diff_layout.blocks[0]->decor, [](const md::LaidDecor& d) { return d.border_w == 0.0F; }));
    REQUIRE(std::ranges::none_of(diff_layout.blocks[0]->decor,
                                 [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::divider; }));
    REQUIRE_FALSE(std::ranges::any_of(diff_layout.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::rect && d.rect.w > 0.0F && d.rect.w < 6.0F;
    }));
  }

  SECTION("GFM alerts, quotes, rules, headings, and tables embed framelessly with zero outer boxes") {
    const md::Document doc = md::parse("# Heading One\n\n"
                                       "> [!TIP]\n> Fast layout.\n\n"
                                       "> Plain quote.\n\n"
                                       "---\n\n"
                                       "| Item | Latency |\n"
                                       "| :--- | :--- |\n"
                                       "| Render | 0.9ms |\n"
                                       "| Shape | 0.3ms |\n");
    const md::DocLayout laid = md::layout_markdown(doc, style, 420.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 5U);

    // Headings render purely typographically with zero horizontal divider rules.
    REQUIRE(laid.blocks[0]->decor.empty());

    // Alert block renders as a hanging-icon editorial callout with zero box rect or vertical bar.
    REQUIRE(std::ranges::any_of(laid.blocks[1]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::sparkles;
    }));
    REQUIRE(std::ranges::none_of(laid.blocks[1]->decor,
                                 [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::rect; }));
    REQUIRE(std::ranges::any_of(laid.blocks[1]->runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::alert_title && r.text == "Tip" && !r.selectable;
    }));

    // Plain blockquote uses pure indentation with zero box rect and zero vertical bar.
    REQUIRE(laid.blocks[2]->decor.empty());
    REQUIRE_FALSE(laid.blocks[2]->runs.empty());
    REQUIRE(laid.blocks[2]->runs.front().box.x >= 14.0F);

    // Thematic break renders a single crisp hairline divider with no ornamental dots.
    REQUIRE(std::ranges::count_if(laid.blocks[3]->decor,
                                  [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::divider; }) == 1);
    REQUIRE_FALSE(std::ranges::any_of(laid.blocks[3]->decor,
                                      [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::circle; }));

    // Open booktabs table expands flush across the reading column (zero right dead space), emits clean horizontal
    // row hairlines (header midrule + interior row rules + subtle closing bottom rule), places a single in-block
    // hover Copy action above the header row without overflowing upward or overlapping header text, and right-aligns
    // numeric column 1.
    const auto& tbl_blk = *laid.blocks[4];
    REQUIRE(tbl_blk.width == Catch::Approx(420.0F).margin(1.0F));
    REQUIRE(std::ranges::none_of(tbl_blk.decor,
                                 [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::rect; }));
    REQUIRE(std::ranges::count_if(tbl_blk.decor,
                                  [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::divider; }) == 3);
    REQUIRE(tbl_blk.decor.back().kind == md::LaidDecor::Kind::divider);
    REQUIRE(tbl_blk.decor.back().rect.y == Catch::Approx(tbl_blk.height - 1.0F).margin(0.5F));
    REQUIRE(tbl_blk.actions.size() == 1U);
    const auto& tbl_copy = tbl_blk.actions.front();
    REQUIRE(tbl_copy.kind == md::LaidAction::Kind::copy_table_md);
    REQUIRE(tbl_copy.hover_only);
    REQUIRE(tbl_copy.label == "Copy");
    REQUIRE(tbl_copy.rect.y >= 0.0F);
    REQUIRE(tbl_copy.rect.x + tbl_copy.rect.w <= tbl_blk.width + 0.5F);
    REQUIRE(tbl_copy.payload.contains("| Render | 0.9ms |"));
    const auto it_col0 = std::ranges::find_if(tbl_blk.runs, [](const md::LaidRun& r) { return r.text == "Item"; });
    REQUIRE(it_col0 != tbl_blk.runs.end());
    REQUIRE(it_col0->box.x == Catch::Approx(0.0F));
    const auto it_num = std::ranges::find_if(tbl_blk.runs, [](const md::LaidRun& r) { return r.text == "0.9ms"; });
    const auto it_hdr = std::ranges::find_if(tbl_blk.runs, [](const md::LaidRun& r) { return r.text == "Latency"; });
    REQUIRE(it_num != tbl_blk.runs.end());
    REQUIRE(it_hdr != tbl_blk.runs.end());
    REQUIRE(tbl_copy.rect.y + tbl_copy.rect.h <= it_hdr->box.y);
    REQUIRE(it_num->box.x + it_num->box.w == Catch::Approx(420.0F).margin(1.5F));
    REQUIRE(it_num->box.x + it_num->box.w == Catch::Approx(it_hdr->box.x + it_hdr->box.w).margin(1.0F));
  }

  SECTION("footnote references glue cleanly to preceding words and trailing punctuation without orphan wraps") {
    // FixedAdvanceMeasurer uses ~0.55*pt per char -> at 14pt, 1 char ~= 7.7px.
    // Pick a width where "copy clean text" fits on line 1, but "copy clean text[1]." overflows so "text[1]." wraps
    // together.
    const md::Document doc = md::parse("Press Ctrl+C to copy clean text[^1].\n\n[^1]: Tab-separated.");
    const float w_without_fn =
        measurer.advance("Press Ctrl+C to copy clean text", style.base_font_size, FontStyle::regular);
    const md::DocLayout laid = md::layout_markdown(doc, style, w_without_fn + 2.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 2U);
    const auto& p_runs = laid.blocks[0]->runs;
    const auto it_fn =
        std::ranges::find_if(p_runs, [](const md::LaidRun& r) { return r.role == md::RunRole::footnote_ref; });
    const auto it_dot = std::ranges::find_if(p_runs, [](const md::LaidRun& r) { return r.text == "."; });
    REQUIRE(it_fn != p_runs.end());
    REQUIRE(it_dot != p_runs.end());
    // Footnote ref and trailing period stay on the same line as the preceding word ("text"), never orphaned at x == 0.
    REQUIRE(it_fn->box.x > 0.5F);
    REQUIRE(std::abs(it_dot->baseline - it_fn->baseline) < style.base_font_size);
    REQUIRE(it_dot->box.x == Catch::Approx(it_fn->box.x + it_fn->box.w).margin(0.5F));
    // Footnote width adds leading hair-space only (no trailing gap before period).
    const float fn_adv = measurer.advance(it_fn->text, it_fn->pt, it_fn->font);
    REQUIRE(it_fn->box.w == Catch::Approx(fn_adv + md::kFootnoteRefPadX).margin(0.1F));
  }

  SECTION("headings bind tightly to following content and soft-mist user bubble styles preserve contrast") {
    const md::Document h_doc =
        md::parse("### Section Title\n\nBody paragraph.\n\n| A | B |\n| :--- | :--- |\n| 1 | 2 |\n");
    const md::DocLayout h_laid = md::layout_markdown(h_doc, style, 420.0F, measurer, cache);
    REQUIRE(h_laid.blocks.size() == 3U);
    const float gap_after_heading = h_laid.block_y[1] - (h_laid.block_y[0] + h_laid.blocks[0]->height);
    REQUIRE(gap_after_heading < style.paragraph_spacing);
    const float gap_before_table = h_laid.block_y[2] - (h_laid.block_y[1] + h_laid.blocks[1]->height);
    REQUIRE(gap_before_table < style.block_spacing);

    for (const Theme& th : {light_theme(), dark_theme()}) {
      const md::MarkdownStyle ub = md::MarkdownStyle::for_user_bubble(th);
      REQUIRE_FALSE(ub.on_accent);
      REQUIRE(ub.canvas_bg.r == Catch::Approx(th.bubble_user.r));
      REQUIRE(ub.text.r == Catch::Approx(th.bubble_user_text.r));
      // Ensure dark ink on light mist bubble and light ink on dark mist bubble.
      const float bg_luma = 0.2126F * ub.canvas_bg.r + 0.7152F * ub.canvas_bg.g + 0.0722F * ub.canvas_bg.b;
      const float fg_luma = 0.2126F * ub.text.r + 0.7152F * ub.text.g + 0.0722F * ub.text.b;
      REQUIRE(std::abs(bg_luma - fg_luma) > 0.65F);
    }

    const Theme mid = lerp_theme(light_theme(), dark_theme(), 0.5F);
    REQUIRE(mid.bubble_user_border.r ==
            Catch::Approx(0.5F * (light_theme().bubble_user_border.r + dark_theme().bubble_user_border.r)));
  }

  SECTION("inline code renders background-free in distinctive monospace ink flush with line rhythm") {
    const md::Document doc = md::parse("Hooked live `provider_response` and `tnum` events.");
    const md::DocLayout laid = md::layout_markdown(doc, style, 520.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    REQUIRE(laid.blocks[0]->decor.empty());
    const auto& runs = laid.blocks[0]->runs;
    const auto it_prose = std::ranges::find_if(runs, [](const md::LaidRun& r) { return r.role == md::RunRole::text; });
    const auto it_code = std::ranges::find_if(runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::inline_code && r.text == "provider_response";
    });
    REQUIRE(it_prose != runs.end());
    REQUIRE(it_code != runs.end());
    // Exact font-size parity with surrounding text and zero horizontal pill padding.
    REQUIRE(it_code->pt == Catch::Approx(it_prose->pt));
    REQUIRE(it_code->box.w == Catch::Approx(measurer.advance("provider_response", it_code->pt, FontStyle::mono)));
    // Seamless line-height box matching surrounding prose for clean drag-selection highlighting.
    REQUIRE(it_code->box.y == Catch::Approx(it_prose->box.y));
    REQUIRE(it_code->box.h == Catch::Approx(it_prose->box.h));
    // Distinct accent-colored code ink (separate from both body charcoal and link blue).
    REQUIRE(it_code->color.r == Catch::Approx(style.inline_code_fg.r));
    REQUIRE(it_code->color.r != Catch::Approx(style.text.r));
    REQUIRE(it_code->color.r != Catch::Approx(style.link.r));
  }

  SECTION("selection merges multi-token code lines into one continuous rect per visual line with joined corners") {
    const md::Document doc =
        md::parse("```cpp\n"
                  "auto series = bridge.snapshot().usage;\n"
                  "std::ranges::sort(series.agents, std::ranges::greater{}, &AgentUsageSummary::total_tokens);\n"
                  "}\n"
                  "```\n");
    const md::DocLayout laid = md::layout_markdown(doc, style, 540.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const md::LaidBlock& blk = *laid.blocks[0];
    // Syntax tokenizer emits many runs per line, and line 2 wraps at 540px onto a continuation line.
    const std::size_t selectable_runs =
        static_cast<std::size_t>(std::ranges::count_if(blk.runs, [](const md::LaidRun& r) { return r.selectable; }));
    REQUIRE(selectable_runs > 15U);

    std::vector<float> distinct_y;
    for (const md::LaidRun& r : blk.runs) {
      if (!r.selectable) {
        continue;
      }
      if (!std::ranges::any_of(distinct_y, [&](float y) { return std::abs(y - r.box.y) < 0.5F; })) {
        distinct_y.push_back(r.box.y);
      }
    }
    REQUIRE(distinct_y.size() == 4U);

    auto caret_x = [&measurer](const md::LaidRun& run, std::uint32_t off) {
      return measurer.advance(std::string_view{run.text}.substr(0U, off), run.pt, run.font);
    };
    const auto rects = md::compute_block_selection_rects(blk, 0U, 0U, laid.total_plain_bytes, 0U, caret_x, 3.0F);
    // Exactly 1 merged rect per visual line (line 1, line 2, wrapped continuation, line 3 = 4 lines).
    REQUIRE(rects.size() == distinct_y.size());
    // Flush vertical left edge across all 4 touching lines: outer corners rounded, inner left corners 0.
    REQUIRE(rects.front().tl == Catch::Approx(3.0F));
    REQUIRE(rects.front().bl == Catch::Approx(0.0F));
    REQUIRE(rects[1].tl == Catch::Approx(0.0F));
    REQUIRE(rects[1].bl == Catch::Approx(0.0F));
    REQUIRE(rects[2].tl == Catch::Approx(0.0F));
    REQUIRE(rects[2].bl == Catch::Approx(0.0F));
    REQUIRE(rects.back().tl == Catch::Approx(0.0F));
    REQUIRE(rects.back().bl == Catch::Approx(3.0F));
    // Line 1 is narrower than line 2 -> line 1's bottom-right is covered (br == 0) and line 2's exposed top-right
    // rounds.
    REQUIRE(rects[0].rect.w + 3.0F < rects[1].rect.w);
    REQUIRE(rects[0].br == Catch::Approx(0.0F));
    REQUIRE(rects[1].tr == Catch::Approx(3.0F));
    // Line 3 ("}") is narrower than continuation -> line 3's top-right is covered (tr == 0), bottom-right rounds.
    REQUIRE(rects.back().tr == Catch::Approx(0.0F));
    REQUIRE(rects.back().br == Catch::Approx(3.0F));
    // Touching visual lines share exact Y boundaries (no vertical gaps).
    for (std::size_t i = 1U; i < rects.size(); ++i) {
      REQUIRE(rects[i].rect.y == Catch::Approx(rects[i - 1U].rect.y + rects[i - 1U].rect.h).margin(0.01F));
    }

    // Partial mid-token selection across multiple syntax tokens still merges into 1 smooth rect.
    const std::string full = md::extract_plain_text(laid, 0U, laid.total_plain_bytes);
    const std::size_t pos_series = full.find("series");
    const std::size_t pos_snap = full.find("snapshot");
    REQUIRE(pos_series != std::string::npos);
    REQUIRE(pos_snap != std::string::npos);
    const auto partial = md::compute_block_selection_rects(blk,
                                                           0U,
                                                           static_cast<std::uint32_t>(pos_series + 2U),
                                                           static_cast<std::uint32_t>(pos_snap + 4U),
                                                           0U,
                                                           caret_x,
                                                           3.0F);
    REQUIRE(partial.size() == 1U);
    REQUIRE(partial[0].tl == Catch::Approx(3.0F));
    REQUIRE(partial[0].tr == Catch::Approx(3.0F));
    REQUIRE(partial[0].br == Catch::Approx(3.0F));
    REQUIRE(partial[0].bl == Catch::Approx(3.0F));
  }

  SECTION("selection merges inline code, links, and footnote superscripts at uniform line height and keeps table "
          "columns distinct") {
    const md::Document doc = md::parse("Press `Ctrl+C` or click [docs](https://example.com) on text[^1].\n\n"
                                       "| Component | Latency |\n"
                                       "| :--- | ---: |\n"
                                       "| HarfBuzz + Inter `tnum` | 0.3ms |\n\n"
                                       "[^1]: Footnote.\n");
    const md::DocLayout laid = md::layout_markdown(doc, style, 640.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 3U);

    // Every selectable run on the single-line paragraph (prose, inline_code, link, footnote_ref, ".") shares line box Y
    // & H.
    const md::LaidBlock& p_blk = *laid.blocks[0];
    REQUIRE(p_blk.runs.size() >= 6U);
    const float line_y = p_blk.runs.front().box.y;
    const float line_h = p_blk.runs.front().box.h;
    for (const md::LaidRun& r : p_blk.runs) {
      REQUIRE(r.box.y == Catch::Approx(line_y));
      REQUIRE(r.box.h == Catch::Approx(line_h));
    }

    auto caret_x = [&measurer](const md::LaidRun& run, std::uint32_t off) {
      return measurer.advance(std::string_view{run.text}.substr(0U, off), run.pt, run.font);
    };
    const auto p_rects = md::compute_block_selection_rects(p_blk,
                                                           laid.block_plain_offset[0],
                                                           0U,
                                                           laid.total_plain_bytes,
                                                           0U,
                                                           caret_x,
                                                           3.0F);
    REQUIRE(p_rects.size() == 1U);
    REQUIRE(p_rects[0].rect.x == Catch::Approx(p_blk.runs.front().box.x));
    REQUIRE(p_rects[0].rect.x + p_rects[0].rect.w == Catch::Approx(p_blk.runs.back().box.x + p_blk.runs.back().box.w));

    // Table: cell "HarfBuzz + Inter `tnum`" merges into 1 rect, while "0.3ms" in the next column stays a separate rect.
    const md::LaidBlock& tbl_blk = *laid.blocks[1];
    const auto tbl_rects = md::compute_block_selection_rects(tbl_blk,
                                                             laid.block_plain_offset[1],
                                                             0U,
                                                             laid.total_plain_bytes,
                                                             0U,
                                                             caret_x,
                                                             3.0F);
    // 2 header cells + 2 body cells = 4 distinct cell rects (never merged across '\t', merged inside cell 0).
    REQUIRE(tbl_rects.size() == 4U);
  }

  SECTION("merged inline prose runs use whole-string advance so tracked fonts leave zero gap before inline code") {
    struct NegativeTrackingMeasurer final : TextMeasurer {
      FontMetrics metrics(float pt, FontStyle) override {
        return FontMetrics{.ascent = pt * 0.80F, .descent = pt * 0.20F, .line_height = pt * 1.40F};
      }
      float advance(std::string_view utf8, float pt, FontStyle style) override {
        if (utf8.empty()) {
          return 0.0F;
        }
        const float per_char = pt * 0.55F;
        // Simulate Inter negative tracking applied between adjacent glyphs inside a single shaped run.
        const float tracking = (style == FontStyle::mono) ? 0.0F : (-0.15F * static_cast<float>(utf8.size() - 1U));
        return std::max(0.0F, static_cast<float>(utf8.size()) * per_char + tracking);
      }
    };

    NegativeTrackingMeasurer tracked_measurer;
    md::BlockLayoutCache local_cache{64U};
    const md::Document doc = md::parse("Select any Markdown text across messages and press `Ctrl+C` to copy.");
    const md::DocLayout laid = md::layout_markdown(doc, style, 720.0F, tracked_measurer, local_cache);
    REQUIRE(laid.blocks.size() == 1U);
    const auto& runs = laid.blocks[0]->runs;
    REQUIRE(runs.size() == 3U);
    // Run 0 ("Select ... press ") width matches whole-string advance, not the inflated sum of word/space atoms.
    REQUIRE(runs[0].box.w == Catch::Approx(tracked_measurer.advance(runs[0].text, runs[0].pt, runs[0].font)));
    REQUIRE(runs[1].box.x == Catch::Approx(runs[0].box.x + runs[0].box.w));
  }
}

TEST_CASE("DesktopPreferences roundtrips JSON and falls back per-field on invalid or unknown inputs",
          "[unit][desktop-core][prefs]") {
  using namespace orangutan::vkui;

  SECTION("valid preferences survive serialize -> parse roundtrip identically") {
    DesktopPreferences p{};
    p.theme = ThemeMode::dark;
    p.ui_zoom = 1.25F;
    p.reduce_motion = true;
    p.animate_companions = false;
    p.inspector_visible = true;
    p.sidebar_width = 280.0F;
    p.inspector_width = 340.0F;
    p.send_key = SendKey::ctrl_enter;
    p.stream_reveal = StreamRevealStyle::pixel_trail;
    p.code_line_numbers = false;
    p.collapse_long_code = false;
    p.message_details = MessageDetails::always;
    p.default_model = "claude-opus-4-6";
    p.reasoning_effort = "xhigh";
    p.context_budget = 512000U;

    const std::string json = serialize_preferences(p);
    REQUIRE(json.contains("\"theme\": \"dark\""));
    REQUIRE(json.contains("\"send_key\": \"ctrl_enter\""));
    REQUIRE(json.contains("\"stream_reveal\": \"pixel_trail\""));
    REQUIRE(parse_preferences(json) == p);
  }

  SECTION("unknown keys are ignored and out-of-range or invalid values fall back field-by-field") {
    const std::string mixed = R"({
      "future_flag": 42,
      "theme": "ultraviolet",
      "ui_zoom": 9.5,
      "reduce_motion": true,
      "sidebar_width": 9999,
      "inspector_width": 310,
      "send_key": "ctrl_enter",
      "stream_reveal": "laser_beam",
      "reasoning_effort": "turbo",
      "context_budget": 100
    })";
    const DesktopPreferences p = parse_preferences(mixed);
    const DesktopPreferences def{};
    REQUIRE(p.theme == def.theme);
    REQUIRE(p.ui_zoom == Catch::Approx(def.ui_zoom));
    REQUIRE(p.reduce_motion == true);
    REQUIRE(p.sidebar_width == Catch::Approx(def.sidebar_width));
    REQUIRE(p.inspector_width == Catch::Approx(310.0F));
    REQUIRE(p.send_key == SendKey::ctrl_enter);
    REQUIRE(p.stream_reveal == StreamRevealStyle::blur_in);
    REQUIRE(p.reasoning_effort == def.reasoning_effort);
    REQUIRE(p.context_budget == def.context_budget);

    // Malformed JSON yields defaults without throwing.
    REQUIRE(parse_preferences("{not valid json") == def);
  }

  SECTION("step_ui_zoom steps through discrete stops and clamps endpoints") {
    REQUIRE(step_ui_zoom(1.00F, +1) == Catch::Approx(1.10F));
    REQUIRE(step_ui_zoom(1.10F, +1) == Catch::Approx(1.25F));
    REQUIRE(step_ui_zoom(1.25F, +1) == Catch::Approx(1.25F));
    REQUIRE(step_ui_zoom(1.00F, -1) == Catch::Approx(0.90F));
    REQUIRE(step_ui_zoom(0.90F, -1) == Catch::Approx(0.90F));
  }
}

TEST_CASE("SettingsRegistry parses all 9 page slugs and ranks cross-page search queries",
          "[unit][desktop-core][settings]") {
  using namespace orangutan::vkui;

  SECTION("every page spec slug roundtrips through core::parse_enum<SettingsPage> and rejects unknown slugs") {
    REQUIRE(kSettingsPages.size() == 9U);
    for (const SettingsPageSpec& ps : kSettingsPages) {
      const auto parsed = orangutan::core::parse_enum<SettingsPage>(ps.slug);
      REQUIRE(parsed.has_value());
      REQUIRE(*parsed == ps.page);
      REQUIRE(settings_page_spec(*parsed).slug == ps.slug);
    }
    REQUIRE_FALSE(orangutan::core::parse_enum<SettingsPage>("notifications").has_value());
    REQUIRE_FALSE(orangutan::core::parse_enum<SettingsPage>("channels").has_value());
    REQUIRE_FALSE(orangutan::core::parse_enum<SettingsPage>("").has_value());
  }

  SECTION("cross-page search matches by prefix, title, keywords, page, and description with deterministic rank") {
    // Empty/whitespace query returns all settings in registry order.
    REQUIRE(search_settings("   ").size() == kSettingSpecs.size());

    // Exact title prefix ranks ahead of substring-in-title and keyword matches:
    // "code": "Code line numbers" (prefix, rank 0) must precede "Collapse long code blocks" (contains, rank 1).
    const auto code_hits = search_settings("code");
    REQUIRE(code_hits.size() >= 2U);
    REQUIRE(kSettingSpecs[code_hits[0]].id == "code_line_numbers");
    REQUIRE(kSettingSpecs[code_hits[1]].id == "collapse_long_code");

    // "session": "Session permission policy" (prefix, rank 0) must precede "State databases" (keyword "sessions", rank
    // 2).
    const auto session_hits = search_settings("session");
    REQUIRE(session_hits.size() >= 2U);
    REQUIRE(kSettingSpecs[session_hits.front()].id == "session_policy");
    const bool has_storage_after = std::ranges::any_of(session_hits | std::views::drop(1), [](std::size_t idx) {
      return kSettingSpecs[idx].id == "storage_files";
    });
    REQUIRE(has_storage_after);

    // Exact title prefix ranks first (e.g. "theme" -> Theme on Appearance).
    const auto theme_hits = search_settings("theme");
    REQUIRE_FALSE(theme_hits.empty());
    REQUIRE(kSettingSpecs[theme_hits.front()].id == "theme");
    REQUIRE(kSettingSpecs[theme_hits.front()].page == SettingsPage::appearance);

    // Keyword match finds settings across pages (e.g. "sqlite" finds Memory & Storage rows).
    const auto sqlite_hits = search_settings("SQLite");
    REQUIRE(sqlite_hits.size() >= 2U);
    bool saw_memory = false;
    bool saw_storage = false;
    for (const std::size_t idx : sqlite_hits) {
      if (kSettingSpecs[idx].page == SettingsPage::memory) {
        saw_memory = true;
      }
      if (kSettingSpecs[idx].page == SettingsPage::storage) {
        saw_storage = true;
      }
    }
    REQUIRE(saw_memory);
    REQUIRE(saw_storage);

    // Keyword match for "vulkan" locates About & Diagnostics.
    const auto vk_hits = search_settings("vulkan");
    REQUIRE_FALSE(vk_hits.empty());
    REQUIRE(kSettingSpecs[vk_hits.front()].page == SettingsPage::about);

    // Keyword matches for "pixel" and "blur" locate Streaming text reveal on Chat & Rendering.
    const auto pixel_hits = search_settings("pixel");
    REQUIRE_FALSE(pixel_hits.empty());
    REQUIRE(kSettingSpecs[pixel_hits.front()].id == "stream_reveal");
    REQUIRE(kSettingSpecs[pixel_hits.front()].page == SettingsPage::chat);
    const auto blur_hits = search_settings("blur");
    REQUIRE_FALSE(blur_hits.empty());
    REQUIRE(kSettingSpecs[blur_hits.front()].id == "stream_reveal");

    // Unmatched query yields empty results.
    REQUIRE(search_settings("nonexistent_xyz_setting").empty());
  }
}

TEST_CASE("TeX math parser builds accurate ASTs for fractions, scripts, matrices, alphabets, and errors",
          "[unit][desktop-core][math]") {
  using namespace orangutan::vkui::math;

  SECTION("Unicode mathematical alphabet mapping respects BMP holes") {
    // Italic h -> U+210E (not 0x1D455); other italic letters follow SMP block.
    REQUIRE(map_math_alphabet(U'h', MathAlphabet::normal) == U'\u210E');
    REQUIRE(map_math_alphabet(U'x', MathAlphabet::normal) == U'\U0001D465');
    REQUIRE(map_math_alphabet(U'A', MathAlphabet::normal) == U'\U0001D434');
    REQUIRE(map_math_alphabet(U'7', MathAlphabet::normal) == U'7');

    // Blackboard bold R, Z, N, C, Q use Letterlike BMP codepoints; E uses SMP.
    REQUIRE(map_math_alphabet(U'R', MathAlphabet::blackboard) == U'\u211D');
    REQUIRE(map_math_alphabet(U'Z', MathAlphabet::blackboard) == U'\u2124');
    REQUIRE(map_math_alphabet(U'N', MathAlphabet::blackboard) == U'\u2115');
    REQUIRE(map_math_alphabet(U'C', MathAlphabet::blackboard) == U'\u2102');
    REQUIRE(map_math_alphabet(U'E', MathAlphabet::blackboard) == U'\U0001D53C');

    // Calligraphic L, H, F use Letterlike BMP codepoints; O uses SMP.
    REQUIRE(map_math_alphabet(U'L', MathAlphabet::calligraphic) == U'\u2112');
    REQUIRE(map_math_alphabet(U'H', MathAlphabet::calligraphic) == U'\u210B');
    REQUIRE(map_math_alphabet(U'O', MathAlphabet::calligraphic) == U'\U0001D4AA');

    // Bold digits & letters
    REQUIRE(map_math_alphabet(U'v', MathAlphabet::bold) == U'\U0001D42F');
    REQUIRE(map_math_alphabet(U'0', MathAlphabet::bold) == U'\U0001D7CE');
  }

  SECTION("Fractions, implicit single-token args, infix over, and radicals") {
    const MathDocument d1 = parse_math("\\frac12 + \\sqrt[3]{x}");
    REQUIRE(d1.body.size() == 3U);
    const auto* frac = d1.body[0].as<FractionNode>();
    REQUIRE(frac != nullptr);
    REQUIRE(frac->has_bar);
    REQUIRE(frac->num.size() == 1U);
    REQUIRE(frac->num[0].as<SymbolNode>()->codepoint == U'1');
    REQUIRE(frac->denom.size() == 1U);
    REQUIRE(frac->denom[0].as<SymbolNode>()->codepoint == U'2');

    const auto* rad = d1.body[2].as<RadicalNode>();
    REQUIRE(rad != nullptr);
    REQUIRE(rad->degree.size() == 1U);
    REQUIRE(rad->degree[0].as<SymbolNode>()->codepoint == U'3');
    REQUIRE(rad->body.size() == 1U);
    REQUIRE(rad->body[0].as<SymbolNode>()->codepoint == U'\U0001D465');

    const MathDocument d2 = parse_math("{n \\choose k}");
    REQUIRE(d2.body.size() == 1U);
    const auto* binom = d2.body[0].as<FractionNode>();
    REQUIRE(binom != nullptr);
    REQUIRE_FALSE(binom->has_bar);
    REQUIRE(binom->left_delim == U'(');
    REQUIRE(binom->right_delim == U')');
  }

  SECTION("Combined subscripts, superscripts, primes, limits, delimiters, and tags") {
    const MathDocument d = parse_math("f'_i + \\sum_{k=1}^{n} \\left( \\frac{1}{k^2} \\right) \\tag{1}");
    REQUIRE(d.tag.size() == 1U);
    REQUIRE_FALSE(d.tag_starred);
    REQUIRE(d.tag[0].as<SymbolNode>()->codepoint == U'1');

    // f'_i combines prime superscript and subscript on a single ScriptNode.
    REQUIRE(d.body.size() == 4U);
    const auto* f_script = d.body[0].as<ScriptNode>();
    REQUIRE(f_script != nullptr);
    REQUIRE(f_script->sub.size() == 1U);
    REQUIRE(f_script->sup.size() == 1U);
    REQUIRE(f_script->sup[0].as<SymbolNode>()->codepoint == U'\u2032');

    // \sum_{k=1}^{n} produces a single ScriptNode over movable-limits large operator ∑.
    const auto* sum_script = d.body[2].as<ScriptNode>();
    REQUIRE(sum_script != nullptr);
    REQUIRE(sum_script->base.size() == 1U);
    const auto* sum_sym = sum_script->base[0].as<SymbolNode>();
    REQUIRE(sum_sym != nullptr);
    REQUIRE(sum_sym->codepoint == U'\u2211');
    REQUIRE(sum_sym->movable_limits);
    REQUIRE(sum_sym->is_large_op);
    REQUIRE_FALSE(sum_script->sub.empty());
    REQUIRE_FALSE(sum_script->sup.empty());

    // \left( ... \right) captures matched delimiters and inner fraction.
    const auto* del = d.body[3].as<DelimitedNode>();
    REQUIRE(del != nullptr);
    REQUIRE(del->left_delim == U'(');
    REQUIRE(del->right_delim == U')');
    REQUIRE(del->body.size() == 1U);
    REQUIRE(del->body[0].is<FractionNode>());
  }

  SECTION("Matrices, cases, aligned, text with CJK, accents, and unknown commands") {
    const MathDocument mdoc = parse_math("\\begin{pmatrix} a & b \\\\ c & d \\\\ \\end{pmatrix}");
    REQUIRE(mdoc.body.size() == 1U);
    const auto* mat = mdoc.body[0].as<MatrixNode>();
    REQUIRE(mat != nullptr);
    REQUIRE(mat->kind == MatrixKind::pmatrix);
    REQUIRE(mat->rows.size() == 2U);  // trailing \\ does not create a bogus 3rd row
    REQUIRE(mat->rows[0].size() == 2U);
    REQUIRE(mat->rows[1].size() == 2U);

    const MathDocument cdoc = parse_math("\\text{若 } x \\not\\in \\mathbb{R} + \\hat{v} + \\unknowncmd");
    REQUIRE(std::ranges::any_of(cdoc.body, [](const MathNode& n) {
      const auto* t = n.as<TextNode>();
      return t != nullptr && t->utf8 == "若 ";
    }));
    REQUIRE(std::ranges::any_of(cdoc.body, [](const MathNode& n) {
      const auto* s = n.as<SymbolNode>();
      return s != nullptr && s->codepoint == U'\u2209';  // ∉ from \not\in
    }));
    REQUIRE(std::ranges::any_of(cdoc.body, [](const MathNode& n) {
      const auto* a = n.as<AccentNode>();
      return a != nullptr && a->accent_cp == U'\u0302';
    }));
    REQUIRE(std::ranges::any_of(cdoc.body, [](const MathNode& n) {
      const auto* e = n.as<ErrorNode>();
      return e != nullptr && e->raw == "\\unknowncmd";
    }));
  }

  SECTION("Pathological / unclosed TeX never crashes or loops infinitely") {
    const std::string deep_open(100, '{');
    const MathDocument d1 = parse_math(deep_open + "x");
    REQUIRE_FALSE(d1.body.empty());

    const MathDocument d2 = parse_math("\\left( \\frac{a}{ \\sqrt[3]{b");
    REQUIRE_FALSE(d2.body.empty());

    const MathDocument d3 = parse_math("}}}\\right)\\end{pmatrix}\\");
    REQUIRE_FALSE(d3.body.empty());
  }
}

namespace {

/// Measurer with realistic discrete variants and 3-part vertical assembly for `(` / `)` / `√`.
class FakeMathAssemblyMeasurer final : public FixedAdvanceMeasurer {
public:
  static constexpr std::uint32_t kVariantBase = 0x1000000U;
  static constexpr std::uint32_t kAssemblyBase = 0x2000000U;

  std::vector<orangutan::vkui::MathGlyphVariant>
  math_glyph_variants(std::uint32_t glyph_id, float pt, bool vertical) override {
    if (vertical && (glyph_id == U'(' || glyph_id == U')' || glyph_id == U'\u221A' || glyph_id == U'\u222B')) {
      return {
          {.glyph_id = glyph_id, .advance = pt * 1.0F},
          {.glyph_id = kVariantBase + glyph_id, .advance = pt * 2.3F},
      };
    }
    return FixedAdvanceMeasurer::math_glyph_variants(glyph_id, pt, vertical);
  }

  orangutan::vkui::MathGlyphAssembly math_glyph_assembly(std::uint32_t glyph_id, float pt, bool vertical) override {
    if (vertical && (glyph_id == U'(' || glyph_id == U')' || glyph_id == U'\u221A')) {
      return orangutan::vkui::MathGlyphAssembly{
          .parts =
              {
                  {.glyph_id = kAssemblyBase + 1U,
                   .start_connector = 0.0F,
                   .end_connector = pt * 0.25F,
                   .full_advance = pt * 1.2F,
                   .is_extender = false},
                  {.glyph_id = kAssemblyBase + 2U,
                   .start_connector = pt * 0.50F,
                   .end_connector = pt * 0.50F,
                   .full_advance = pt * 1.0F,
                   .is_extender = true},
                  {.glyph_id = kAssemblyBase + 3U,
                   .start_connector = pt * 0.25F,
                   .end_connector = 0.0F,
                   .full_advance = pt * 1.2F,
                   .is_extender = false},
              },
          .italic_correction = 0.0F,
      };
    }
    return {};
  }

  orangutan::vkui::MathGlyphMetrics math_glyph_metrics(std::uint32_t glyph_id, float pt) override {
    if (glyph_id >= kAssemblyBase) {
      const float h = (glyph_id == kAssemblyBase + 2U) ? (pt * 1.0F) : (pt * 1.2F);
      return {.glyph_id = glyph_id,
              .advance = pt * 0.5F,
              .ascent = h,
              .descent = 0.0F,
              .ink_top = h,
              .ink_bottom = 0.0F,
              .x_min = 0.0F,
              .x_max = pt * 0.5F,
              .top_accent_x = pt * 0.25F};
    }
    if (glyph_id >= kVariantBase) {
      return {.glyph_id = glyph_id,
              .advance = pt * 0.55F,
              .ascent = pt * 1.25F,
              .descent = pt * 0.55F,
              .ink_top = pt * 1.25F,
              .ink_bottom = -pt * 0.55F,
              .x_min = 0.0F,
              .x_max = pt * 0.55F,
              .top_accent_x = pt * 0.275F};
    }
    return FixedAdvanceMeasurer::math_glyph_metrics(glyph_id, pt);
  }
};

}  // namespace

TEST_CASE("TeX math box-model layout satisfies OpenType MATH geometry, spacing, and assembly contracts",
          "[unit][desktop-core][math][layout]") {
  using namespace orangutan::vkui;
  using namespace orangutan::vkui::math;

  FakeMathAssemblyMeasurer measurer;
  constexpr float kPt = 16.0F;
  const MathConstants mc = measurer.math_constants(kPt);

  SECTION("Fractions center the bar on math axis and separate numerator/denominator vertically") {
    const MathLayoutResult disp = layout_math("\\frac{a}{b}", kPt, /*display_mode=*/true, measurer);
    const MathLayoutResult inl = layout_math("\\frac{a}{b}", kPt, /*display_mode=*/false, measurer);

    REQUIRE(disp.body.rules.size() == 1U);
    const Rect bar = disp.body.rules[0];
    const float bar_center_y = bar.y + bar.h * 0.5F;
    REQUIRE(bar_center_y == Catch::Approx(-mc.axis_height).margin(0.05F));

    REQUIRE(disp.body.glyphs.size() == 2U);
    const auto& g_num = disp.body.glyphs[0];
    const auto& g_den = disp.body.glyphs[1];
    // Y-down coordinates: numerator baseline is strictly above bar top; denominator strictly below bar bottom.
    REQUIRE(g_num.baseline_y < bar.y);
    REQUIRE(g_den.baseline_y > bar.y + bar.h);

    // Display fraction uses larger child pt (text style) than inline fraction (script style).
    REQUIRE(disp.body.height() > inl.body.height());
    REQUIRE(g_num.pt > inl.body.glyphs[0].pt);
  }

  SECTION("Display large operators stack limits vertically while inline and \\nolimits place side scripts") {
    const MathLayoutResult disp = layout_math("\\sum_{i}^{n}", kPt, true, measurer);
    const MathLayoutResult inl = layout_math("\\sum_{i}^{n}", kPt, false, measurer);
    const MathLayoutResult nolim = layout_math("\\sum\\nolimits_{i}^{n}", kPt, true, measurer);

    REQUIRE(disp.body.glyphs.size() == 3U);
    const auto& d_op = disp.body.glyphs[0];
    const auto& d_sup = disp.body.glyphs[1];
    const auto& d_sub = disp.body.glyphs[2];
    REQUIRE(d_sup.baseline_y < d_op.baseline_y);
    REQUIRE(d_sub.baseline_y > d_op.baseline_y);

    // Inline and \nolimits place superscript & subscript to the right of the operator.
    REQUIRE(inl.body.glyphs.size() == 3U);
    REQUIRE(inl.body.glyphs[1].x > inl.body.glyphs[0].x);
    REQUIRE(inl.body.glyphs[2].x > inl.body.glyphs[0].x);
    REQUIRE(nolim.body.glyphs[1].x > nolim.body.glyphs[0].x);
    REQUIRE(disp.body.height() > inl.body.height());

    // Tall display integral places upper/lower limits from its tall ascent/descent, far above/below normal x^n_i.
    const MathLayoutResult integral = layout_math("\\int_0^x", kPt, true, measurer);
    const MathLayoutResult normal_sc = layout_math("a_0^x", kPt, true, measurer);
    REQUIRE(integral.body.glyphs.size() == 3U);
    REQUIRE(normal_sc.body.glyphs.size() == 3U);
    REQUIRE(integral.body.glyphs[1].baseline_y < normal_sc.body.glyphs[1].baseline_y - kPt * 0.25F);
    REQUIRE(integral.body.glyphs[2].baseline_y > normal_sc.body.glyphs[2].baseline_y + kPt * 0.25F);
  }

  SECTION("TeX binary-to-unary minus rule and relational spacing produce exact mu differences") {
    const float mu = kPt / 18.0F;
    const MathLayoutResult unary = layout_math("-x", kPt, true, measurer);
    const MathLayoutResult binary = layout_math("a-x", kPt, true, measurer);
    const MathLayoutResult single = layout_math("a", kPt, true, measurer);
    // Binary '-' adds 4mu before and 4mu after (8mu total), while unary '-x' adds 0mu.
    REQUIRE(binary.body.width - single.body.width - unary.body.width == Catch::Approx(8.0F * mu).margin(0.1F));

    const MathLayoutResult rel = layout_math("x=y", kPt, true, measurer);
    const MathLayoutResult ord3 = layout_math("xay", kPt, true, measurer);
    // Relation '=' adds 5mu before and 5mu after (10mu total).
    REQUIRE(rel.body.width - ord3.body.width == Catch::Approx(10.0F * mu).margin(0.1F));
  }

  SECTION("Tall matrices trigger multi-part vertical glyph assembly and radicals draw covering vinculum") {
    const MathLayoutResult mat =
        layout_math("\\begin{pmatrix} a \\\\ b \\\\ c \\\\ d \\end{pmatrix}", kPt, true, measurer);
    // 4 inner glyphs + assembled left & right parens (each >= 3 parts) -> >= 10 total glyphs.
    REQUIRE(mat.body.glyphs.size() >= 10U);
    REQUIRE(mat.body.height() > kPt * 3.5F);

    const MathLayoutResult rad = layout_math("\\sqrt[3]{\\frac{a}{b}}", kPt, true, measurer);
    // Must contain both fraction bar and radical vinculum bar above the radicand.
    REQUIRE(rad.body.rules.size() == 2U);
    const Rect& frac_bar = rad.body.rules[0];
    const Rect& vinc = rad.body.rules[1];
    REQUIRE(vinc.y < frac_bar.y);
    REQUIRE(vinc.w >= frac_bar.w);
  }

  SECTION("Unsupported commands render as error runs with wavy underlines and \\tag extracts cleanly") {
    const MathLayoutResult res = layout_math("x + \\unknowncmd \\tag{42}", kPt, true, measurer);
    REQUIRE(res.has_tag);
    REQUIRE(res.tag.glyphs.size() == 4U);  // '(', '4', '2', ')'

    REQUIRE(res.body.text_runs.size() == 1U);
    REQUIRE(res.body.text_runs[0].is_error);
    REQUIRE(res.body.text_runs[0].utf8 == "\\unknowncmd");
    REQUIRE(res.body.wavy_lines.size() == 1U);
    REQUIRE(res.body.wavy_lines[0].w == Catch::Approx(res.body.text_runs[0].width));
  }
}

TEST_CASE("Markdown layout integrates inline math, display math blocks, streaming shimmer, and table math",
          "[unit][desktop-core][markdown][math][layout]") {
  using namespace orangutan::vkui;

  FakeMathAssemblyMeasurer measurer;
  md::BlockLayoutCache cache{64U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION("Tall inline math expands line height cleanly and stays selectable in plain text") {
    const md::DocLayout plain_doc =
        md::layout_markdown(md::parse("Compute value now."), style, 420.0F, measurer, cache);
    const md::DocLayout math_doc =
        md::layout_markdown(md::parse("Compute $\\dfrac{a}{b}$ now."), style, 420.0F, measurer, cache);

    REQUIRE(math_doc.blocks.size() == 1U);
    REQUIRE_FALSE(math_doc.blocks[0]->math_glyphs.empty());
    REQUIRE(math_doc.blocks[0]->height > plain_doc.blocks[0]->height);
    REQUIRE(md::extract_plain_text(math_doc, 0U, math_doc.total_plain_bytes) == "Compute \\dfrac{a}{b} now.");
  }

  SECTION("Closed display math emits Copy TeX action, scrolls when overflowing, and preserves TeX plain text") {
    const md::Document doc = md::parse("$$\\sum_{i=1}^{n} x_i + \\frac{a+b+c+d+e+f+g}{h+i+j+k+l+m+n} \\tag{1}$$");
    const md::DocLayout wide = md::layout_markdown(doc, style, 600.0F, measurer, cache);
    REQUIRE(wide.blocks.size() == 1U);
    const auto& blk = *wide.blocks[0];
    REQUIRE_FALSE(blk.math_glyphs.empty());
    REQUIRE(blk.scroll_content_w == Catch::Approx(blk.scroll_viewport_w));
    // Frameless display math: zero outer card border rect around equation.
    REQUIRE(std::ranges::none_of(blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::rect && d.border_w > 0.0F;
    }));
    REQUIRE(std::ranges::any_of(blk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::copy_math && a.hover_only && a.label == "Copy TeX" &&
             a.payload.contains("\\tag{1}");
    }));
    REQUIRE(md::extract_plain_text(wide, 0U, wide.total_plain_bytes).contains("\\sum_{i=1}^{n}"));

    // Narrow viewport forces horizontal scroll_group == 1 overflow.
    const md::DocLayout narrow = md::layout_markdown(doc, style, 110.0F, measurer, cache);
    REQUIRE(narrow.blocks[0]->scroll_content_w > narrow.blocks[0]->scroll_viewport_w + 1.0F);
    REQUIRE(std::ranges::any_of(narrow.blocks[0]->math_glyphs,
                                [](const md::LaidMathGlyph& g) { return g.scroll_group == 1U; }));
  }

  SECTION("Unclosed streaming MathBlock renders shimmer placeholder and inline math propagates inside GFM tables") {
    const md::Document stream_doc = md::parse("$$\n\\int_0^\\infty e^{-x^2}", {.streaming = true});
    const md::DocLayout laid = md::layout_markdown(stream_doc, style, 420.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    REQUIRE(laid.blocks[0]->math_glyphs.empty());
    REQUIRE(std::ranges::any_of(laid.blocks[0]->decor,
                                [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::math_shimmer; }));

    const md::Document table_doc = md::parse("| Metric | Formula |\n| --- | --- |\n| L2 | $\\|x\\|_2$ |\n");
    const md::DocLayout tlaid = md::layout_markdown(table_doc, style, 420.0F, measurer, cache);
    REQUIRE(tlaid.blocks.size() == 1U);
    REQUIRE_FALSE(tlaid.blocks[0]->math_glyphs.empty());
  }
}

TEST_CASE("Mermaid AST parser handles flowcharts, sequence diagrams, state diagrams, and unsupported fallback",
          "[unit][desktop-core][mermaid]") {
  using namespace orangutan::vkui::mermaid;

  SECTION("Flowchart parses directions, shapes, quoted labels, CJK, chained/& edges, subgraphs, and ignores styles") {
    const MermaidDiagram diag = parse_mermaid("---\n"
                                              "title: Ignored frontmatter\n"
                                              "---\n"
                                              "%% Leading comment\n"
                                              "flowchart LR\n"
                                              "  subgraph core[\"核心管线 (Core)\"]\n"
                                              "    api-gw([API Gateway]) --> |JSON| auth{Auth?}\n"
                                              "    auth -- \"Yes\" --> worker[Worker<br/>Pool]:::highlight\n"
                                              "    auth -. retry .-> api-gw\n"
                                              "  end\n"
                                              "  worker & audit[(SQLite DB)] ==> done(((Finished)))\n"
                                              "  classDef highlight fill:#eef,stroke:#33f\n"
                                              "  style done stroke-width:2px\n");

    REQUIRE(diag.valid());
    REQUIRE(diag.kind == DiagramKind::flowchart);
    REQUIRE(diagram_badge(diag.kind) == "mermaid · flowchart");
    const auto* fc = std::get_if<FlowchartDiagram>(&diag.data);
    REQUIRE(fc != nullptr);
    REQUIRE(fc->direction == FlowDirection::lr);
    REQUIRE(fc->subgraphs.size() == 1U);
    REQUIRE(fc->subgraphs[0].id == "core");
    REQUIRE(fc->subgraphs[0].title == "核心管线 (Core)");

    auto find_node = [&](std::string_view id) -> const FlowNode* {
      for (const auto& n : fc->nodes) {
        if (n.id == id) {
          return &n;
        }
      }
      return nullptr;
    };

    REQUIRE(fc->nodes.size() == 5U);
    REQUIRE(find_node("api-gw") != nullptr);
    REQUIRE(find_node("api-gw")->shape == NodeShape::stadium);
    REQUIRE(find_node("api-gw")->label == "API Gateway");
    REQUIRE(find_node("api-gw")->subgraph_id == "core");

    REQUIRE(find_node("auth") != nullptr);
    REQUIRE(find_node("auth")->shape == NodeShape::diamond);
    REQUIRE(find_node("auth")->label == "Auth?");

    REQUIRE(find_node("worker") != nullptr);
    REQUIRE(find_node("worker")->shape == NodeShape::rect);
    REQUIRE(find_node("worker")->label == "Worker\nPool");
    REQUIRE(find_node("worker")->subgraph_id == "core");

    REQUIRE(find_node("audit") != nullptr);
    REQUIRE(find_node("audit")->shape == NodeShape::cylinder);
    REQUIRE(find_node("audit")->subgraph_id.empty());

    REQUIRE(find_node("done") != nullptr);
    REQUIRE(find_node("done")->shape == NodeShape::double_circle);

    REQUIRE(fc->edges.size() == 5U);
    REQUIRE(fc->edges[0].from == "api-gw");
    REQUIRE(fc->edges[0].to == "auth");
    REQUIRE(fc->edges[0].label == "JSON");
    REQUIRE(fc->edges[0].style == EdgeStyle::solid);

    REQUIRE(fc->edges[1].from == "auth");
    REQUIRE(fc->edges[1].to == "worker");
    REQUIRE(fc->edges[1].label == "Yes");

    REQUIRE(fc->edges[2].from == "auth");
    REQUIRE(fc->edges[2].to == "api-gw");
    REQUIRE(fc->edges[2].label == "retry");
    REQUIRE(fc->edges[2].style == EdgeStyle::dashed);

    // `&` fan-in creates both worker ==> done and audit ==> done.
    REQUIRE(fc->edges[3].from == "worker");
    REQUIRE(fc->edges[3].to == "done");
    REQUIRE(fc->edges[3].style == EdgeStyle::thick);
    REQUIRE(fc->edges[4].from == "audit");
    REQUIRE(fc->edges[4].to == "done");
    REQUIRE(fc->edges[4].style == EdgeStyle::thick);
  }

  SECTION(
      "Sequence diagram parses actors, implicit participants, activations, notes, autonumber, and nested fragments") {
    const MermaidDiagram diag = parse_mermaid("sequenceDiagram\n"
                                              "  autonumber\n"
                                              "  actor U as 用户\n"
                                              "  participant A as Oran Agent\n"
                                              "  U->>+A: Run tool\n"
                                              "  alt Allowed\n"
                                              "    A->>Tool: execute()\n"
                                              "    Note right of Tool: Sandboxed\n"
                                              "    Tool-->>A: stdout\n"
                                              "  else Needs approval\n"
                                              "    A->>A: pause\n"
                                              "    A--xU: cancelled\n"
                                              "  end\n"
                                              "  A-->>-U: Done\n");

    REQUIRE(diag.valid());
    REQUIRE(diag.kind == DiagramKind::sequence);
    REQUIRE(diagram_badge(diag.kind) == "mermaid · sequence");
    const auto* seq = std::get_if<SequenceDiagram>(&diag.data);
    REQUIRE(seq != nullptr);
    REQUIRE(seq->autonumber);
    REQUIRE(seq->participants.size() == 3U);
    REQUIRE(seq->participants[0].is_actor);
    REQUIRE(seq->participants[0].label == "用户");
    REQUIRE(seq->participants[1].label == "Oran Agent");
    REQUIRE(seq->participants[2].id == "Tool");

    REQUIRE(seq->steps.size() == 7U);
    const auto* m0 = std::get_if<SeqMessage>(&seq->steps[0]);
    REQUIRE(m0 != nullptr);
    REQUIRE(m0->from == 0U);
    REQUIRE(m0->to == 1U);
    REQUIRE(m0->number == 1U);
    REQUIRE_FALSE(m0->dashed);

    const auto* note = std::get_if<SeqNote>(&seq->steps[2]);
    REQUIRE(note != nullptr);
    REQUIRE(note->placement == SeqNotePlacement::right_of);
    REQUIRE(note->p0 == 2U);
    REQUIRE(note->text == "Sandboxed");

    const auto* fail_msg = std::get_if<SeqMessage>(&seq->steps[5]);
    REQUIRE(fail_msg != nullptr);
    REQUIRE(fail_msg->dashed);
    REQUIRE(fail_msg->end_arrow == ArrowHead::cross);

    REQUIRE(seq->fragments.size() == 1U);
    REQUIRE(seq->fragments[0].kind == SeqFragmentKind::alt_box);
    REQUIRE(seq->fragments[0].label == "Allowed");
    REQUIRE(seq->fragments[0].start_step == 1U);
    REQUIRE(seq->fragments[0].end_step == 6U);
    REQUIRE(seq->fragments[0].sections.size() == 1U);
    REQUIRE(seq->fragments[0].sections[0].start_step == 4U);
    REQUIRE(seq->fragments[0].sections[0].label == "Needs approval");

    REQUIRE(seq->activations.size() == 1U);
    REQUIRE(seq->activations[0].participant == 1U);
    REQUIRE(seq->activations[0].start_step == 0U);
    REQUIRE(seq->activations[0].end_step == 7U);
  }

  SECTION("State diagram parses [*], labels, descriptions, composite states, and notes") {
    const MermaidDiagram diag = parse_mermaid("stateDiagram-v2\n"
                                              "  direction LR\n"
                                              "  [*] --> Idle\n"
                                              "  state \"Active Run\" as Active {\n"
                                              "    [*] --> Streaming\n"
                                              "    Streaming --> Waiting : tool_call\n"
                                              "    Waiting --> Streaming : tool_result\n"
                                              "  }\n"
                                              "  Idle --> Active : submit\n"
                                              "  Idle : Ready for input\n"
                                              "  Active --> [*] : complete\n"
                                              "  note right of Idle : Low power FIFO\n");

    REQUIRE(diag.valid());
    REQUIRE(diag.kind == DiagramKind::state);
    const auto* st = std::get_if<FlowchartDiagram>(&diag.data);
    REQUIRE(st != nullptr);
    REQUIRE(st->direction == FlowDirection::lr);
    REQUIRE(st->subgraphs.size() == 1U);
    REQUIRE(st->subgraphs[0].id == "Active");
    REQUIRE(st->subgraphs[0].title == "Active Run");
    // Composite state ID referenced in edges must NOT create a spurious duplicate leaf node.
    REQUIRE(std::ranges::none_of(st->nodes, [](const FlowNode& n) { return n.id == "Active"; }));

    REQUIRE(std::ranges::any_of(st->nodes, [](const FlowNode& n) { return n.shape == NodeShape::start_dot; }));
    REQUIRE(std::ranges::any_of(st->nodes, [](const FlowNode& n) { return n.shape == NodeShape::end_bullseye; }));
    REQUIRE(std::ranges::any_of(st->nodes, [](const FlowNode& n) {
      return n.id == "Idle" && n.descriptions.size() == 1U && n.descriptions[0] == "Ready for input";
    }));
    REQUIRE(st->notes.size() == 1U);
    REQUIRE(st->notes[0].target_id == "Idle");
    REQUIRE(st->notes[0].text == "Low power FIFO");
  }

  SECTION("Bidirectional edges, unmatched quotes in labels, and colons in sequence URLs parse cleanly") {
    const MermaidDiagram fc_diag = parse_mermaid("graph TD\n  A[5\" Display] <-->|sync| B{{Hub}}\n");
    REQUIRE(fc_diag.valid());
    const auto* fc = std::get_if<FlowchartDiagram>(&fc_diag.data);
    REQUIRE(fc != nullptr);
    REQUIRE(fc->nodes.size() == 2U);
    REQUIRE(fc->nodes[0].label == "5\" Display");
    REQUIRE(fc->nodes[1].shape == NodeShape::hexagon);
    REQUIRE(fc->edges.size() == 1U);
    REQUIRE(fc->edges[0].start_arrow == ArrowHead::normal);
    REQUIRE(fc->edges[0].end_arrow == ArrowHead::normal);
    REQUIRE(fc->edges[0].label == "sync");

    const MermaidDiagram seq_diag =
        parse_mermaid("sequenceDiagram\n  Client->>API Server: GET https://oran.local:8080/v1\n");
    REQUIRE(seq_diag.valid());
    const auto* seq = std::get_if<SequenceDiagram>(&seq_diag.data);
    REQUIRE(seq != nullptr);
    REQUIRE(seq->participants.size() == 2U);
    REQUIRE(seq->participants[1].id == "API Server");
    REQUIRE(std::get<SeqMessage>(seq->steps[0]).label == "GET https://oran.local:8080/v1");
  }

  SECTION("Unsupported diagram types and empty blocks return unknown for safe code-block fallback") {
    REQUIRE_FALSE(parse_mermaid("").valid());
    REQUIRE_FALSE(parse_mermaid("%% only comment").valid());
    REQUIRE_FALSE(parse_mermaid("gantt\n  title Plan\n  section A\n  Task :a1, 2026-01-01, 3d").valid());
    REQUIRE_FALSE(parse_mermaid("erDiagram\n  USER ||--o{ ORDER : places").valid());
    REQUIRE_FALSE(parse_mermaid("pie\n  \"A\" : 40\n  \"B\" : 60").valid());
    REQUIRE_FALSE(parse_mermaid("flowchart TD\n  %% no nodes").valid());
  }
}

TEST_CASE(
    "Mermaid layout engine produces overlap-free Sugiyama graphs, enclosed subgraphs, and clean sequence diagrams",
    "[unit][desktop-core][mermaid][layout]") {
  using namespace orangutan::vkui;
  using namespace orangutan::vkui::mermaid;

  FixedAdvanceMeasurer measurer;
  const DiagramPalette pal = DiagramPalette::for_theme(false, false, hex(0x5A67D8), hex(0xF7F8FC));

  auto check_scene_well_formed = [](const DiagramScene& scene) {
    REQUIRE(scene.width > 40.0F);
    REQUIRE(scene.height > 40.0F);
    REQUIRE(std::isfinite(scene.width));
    REQUIRE(std::isfinite(scene.height));
    REQUIRE_FALSE(scene.primitives.empty());
    for (const auto& p : scene.primitives) {
      REQUIRE(std::isfinite(p.rect.x));
      REQUIRE(std::isfinite(p.rect.y));
      REQUIRE(p.rect.w > 0.0F);
      REQUIRE(p.rect.h > 0.0F);
      REQUIRE(p.rect.x >= -1.0F);
      REQUIRE(p.rect.y >= -1.0F);
      REQUIRE(p.rect.x + p.rect.w <= scene.width + 1.5F);
      REQUIRE(p.rect.y + p.rect.h <= scene.height + 1.5F);
    }
    // Every pair of laid-out node boxes must be strictly disjoint!
    for (std::size_t i = 0U; i < scene.node_boxes.size(); ++i) {
      for (std::size_t j = i + 1U; j < scene.node_boxes.size(); ++j) {
        REQUIRE_FALSE(scene.node_boxes[i].rect.intersects(scene.node_boxes[j].rect));
      }
    }
  };

  auto find_box = [](const DiagramScene& scene, std::string_view id) -> Rect {
    for (const auto& nb : scene.node_boxes) {
      if (nb.id == id) {
        return nb.rect;
      }
    }
    FAIL("Node box not found: " << id);
    return Rect{};
  };

  SECTION("Flowchart TD & LR respect flow direction, cycles, self-loops, diamond sizing, and subgraph enclosure") {
    const MermaidDiagram td_diag = parse_mermaid("flowchart TD\n"
                                                 "  subgraph pipeline[\"Execution Pipeline\"]\n"
                                                 "    A([Prompt]) --> B{Need Tool?}\n"
                                                 "    B -->|Yes| C[Run Shell]\n"
                                                 "    B -->|No| D([Reply])\n"
                                                 "    C --> C\n"
                                                 "    C -. retry .-> B\n"
                                                 "  end\n"
                                                 "  A --> D\n");
    const DiagramScene td = layout_mermaid(td_diag, pal, measurer);
    check_scene_well_formed(td);
    REQUIRE(td.node_boxes.size() == 4U);
    REQUIRE(td.container_boxes.size() == 1U);

    const Rect rA = find_box(td, "A");
    const Rect rB = find_box(td, "B");
    const Rect rC = find_box(td, "C");
    const Rect rD = find_box(td, "D");
    REQUIRE(rA.center_y() < rB.center_y());
    REQUIRE(rB.center_y() < rC.center_y());
    REQUIRE(rB.center_y() < rD.center_y());

    // Subgraph container strictly encloses all member nodes!
    const Rect sg = td.container_boxes[0].rect;
    for (const auto& nb : td.node_boxes) {
      REQUIRE(nb.rect.x >= sg.x);
      REQUIRE(nb.rect.y >= sg.y);
      REQUIRE(nb.rect.x + nb.rect.w <= sg.x + sg.w);
      REQUIRE(nb.rect.y + nb.rect.h <= sg.y + sg.h);
    }

    // LR direction flows strictly left-to-right.
    const MermaidDiagram lr_diag = parse_mermaid("flowchart LR\n  Start([In]) --> Mid[Process] --> End[(DB)]\n");
    const DiagramScene lr = layout_mermaid(lr_diag, pal, measurer);
    check_scene_well_formed(lr);
    REQUIRE(find_box(lr, "Start").center_x() < find_box(lr, "Mid").center_x());
    REQUIRE(find_box(lr, "Mid").center_x() < find_box(lr, "End").center_x());

    // RL mirrors horizontally.
    const MermaidDiagram rl_diag = parse_mermaid("flowchart RL\n  Start([In]) --> End([Out])\n");
    const DiagramScene rl = layout_mermaid(rl_diag, pal, measurer);
    check_scene_well_formed(rl);
    REQUIRE(find_box(rl, "Start").center_x() > find_box(rl, "End").center_x());

    // Cycle back-edge (`E -. cache .-> A`) routes along a dedicated outer bus cleanly above subgraph borders
    // without distorting inner node symmetry.
    const MermaidDiagram cyc_diag = parse_mermaid("flowchart LR\n"
                                                  "  subgraph p[Pipeline]\n"
                                                  "    A([In]) --> B{Check}\n"
                                                  "    B -->|Yes| C[Fast]\n"
                                                  "    B -->|No| D[Slow]\n"
                                                  "  end\n"
                                                  "  C & D --> E[(GPU)]\n"
                                                  "  E -. cache .-> A\n");
    const DiagramScene cyc = layout_mermaid(cyc_diag, pal, measurer);
    check_scene_well_formed(cyc);
    REQUIRE(cyc.container_boxes.size() == 1U);
    const Rect sg_box = cyc.container_boxes[0].rect;
    const auto cache_lbl = std::ranges::find_if(cyc.labels, [](const SceneLabel& l) { return l.text == "cache"; });
    REQUIRE(cache_lbl != cyc.labels.end());
    REQUIRE(cache_lbl->box.y + cache_lbl->box.h <= sg_box.y + 2.0F);
    REQUIRE(find_box(cyc, "A").center_y() == Catch::Approx(find_box(cyc, "E").center_y()).margin(6.0F));
  }

  SECTION("State diagram lays out composite state enclosure and start/end pseudostates cleanly") {
    const MermaidDiagram st_diag = parse_mermaid("stateDiagram-v2\n"
                                                 "  [*] --> Idle\n"
                                                 "  state \"Active Run\" as Active {\n"
                                                 "    [*] --> Streaming\n"
                                                 "    Streaming --> Waiting : tool\n"
                                                 "    Waiting --> Streaming : result\n"
                                                 "  }\n"
                                                 "  Idle --> Active : submit\n"
                                                 "  Idle : Waiting for prompt\n"
                                                 "  Active --> [*]\n"
                                                 "  note right of Idle : Event-driven FIFO\n");
    const DiagramScene st = layout_mermaid(st_diag, pal, measurer);
    check_scene_well_formed(st);
    REQUIRE(st.container_boxes.size() == 1U);
    REQUIRE(st.container_boxes[0].id == "Active");
    const Rect active_box = st.container_boxes[0].rect;
    const Rect r_stream = find_box(st, "Streaming");
    const Rect r_wait = find_box(st, "Waiting");
    REQUIRE(r_stream.x >= active_box.x);
    REQUIRE(r_wait.x + r_wait.w <= active_box.x + active_box.w);
    REQUIRE(find_box(st, "Idle").center_y() < r_stream.center_y());
  }

  SECTION("Sequence diagram orders participants left-to-right and encloses fragments around messages") {
    const MermaidDiagram seq_diag = parse_mermaid("sequenceDiagram\n"
                                                  "  autonumber\n"
                                                  "  actor U as User\n"
                                                  "  participant A as Oran\n"
                                                  "  participant T as Tool\n"
                                                  "  U->>+A: Ask question\n"
                                                  "  alt Allowed\n"
                                                  "    A->>T: ShellExec\n"
                                                  "    Note right of T: Bounded\n"
                                                  "    T-->>A: Output\n"
                                                  "  else Denied\n"
                                                  "    A->>A: Fallback\n"
                                                  "  end\n"
                                                  "  A-->>-U: Final answer\n");
    const DiagramScene seq = layout_mermaid(seq_diag, pal, measurer);
    check_scene_well_formed(seq);
    REQUIRE(seq.node_boxes.size() == 3U);
    REQUIRE(find_box(seq, "U").center_x() < find_box(seq, "A").center_x());
    REQUIRE(find_box(seq, "A").center_x() < find_box(seq, "T").center_x());
    REQUIRE(seq.container_boxes.size() == 1U);
    REQUIRE(seq.container_boxes[0].rect.h > 60.0F);
    // Dashed lifelines + activation bars + triangles emitted cleanly.
    REQUIRE(std::ranges::any_of(seq.primitives, [](const ScenePrimitive& p) {
      return p.kind == ScenePrimitiveKind::dashed_line;
    }));
    REQUIRE(std::ranges::any_of(seq.primitives,
                                [](const ScenePrimitive& p) { return p.kind == ScenePrimitiveKind::triangle; }));
  }
}

TEST_CASE("Markdown layout integrates native Mermaid diagrams, Source toggle, streaming shimmer, and fallback",
          "[unit][desktop-core][markdown][mermaid][layout]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  md::BlockLayoutCache cache{64U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION(
      "Closed Mermaid flowchart emits native vector primitives, Source/Copy actions, and toggles cleanly to source") {
    const std::string src = "```mermaid\n"
                            "flowchart LR\n"
                            "  A([Prompt]) --> B{Check}\n"
                            "  B -->|Yes| C[(SQLite)]\n"
                            "```\n";
    const md::Document doc = md::parse(src);

    // Default view: native rendered vector diagram.
    const md::DocLayout diag_layout = md::layout_markdown(doc, style, 560.0F, measurer, cache);
    REQUIRE(diag_layout.blocks.size() == 1U);
    const auto& blk = *diag_layout.blocks[0];
    REQUIRE(
        std::ranges::any_of(blk.decor, [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::triangle; }));
    REQUIRE(std::ranges::any_of(blk.decor, [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::line; }));
    // Native frameless embed: zero permanent chrome header badge or divider; node labels render directly.
    REQUIRE(
        std::ranges::none_of(blk.decor, [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::divider; }));
    REQUIRE(std::ranges::any_of(blk.runs, [](const md::LaidRun& r) { return r.text == "Prompt"; }));
    REQUIRE(std::ranges::any_of(blk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_mermaid_source && a.hover_only && a.label == "Source" &&
             a.rect.y >= 0.0F;
    }));
    REQUIRE(std::ranges::any_of(blk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::copy_code && a.hover_only && a.payload.contains("flowchart LR") &&
             a.rect.y >= 0.0F;
    }));
    // Hover actions occupy a dedicated top-right lane strictly above every diagram primitive and label.
    float max_act_bottom = 0.0F;
    for (const auto& a : blk.actions) {
      max_act_bottom = std::max(max_act_bottom, a.rect.y + a.rect.h);
    }
    REQUIRE(std::ranges::all_of(blk.decor, [max_act_bottom](const md::LaidDecor& d) {
      return d.rect.y >= max_act_bottom + 4.0F;
    }));
    REQUIRE(std::ranges::all_of(blk.runs, [max_act_bottom](const md::LaidRun& r) {
      return r.role == md::RunRole::diagram_anchor || r.box.y >= max_act_bottom + 4.0F;
    }));
    REQUIRE(md::extract_plain_text(diag_layout, 0U, diag_layout.total_plain_bytes).contains("flowchart LR"));

    // State diagram with composite container also keeps hover Source/Copy strictly clear of container borders.
    const md::Document state_doc = md::parse("```mermaid\n"
                                             "stateDiagram-v2\n"
                                             "  direction LR\n"
                                             "  [*] --> Idle\n"
                                             "  state \"Active Turn\" as Active {\n"
                                             "    [*] --> Streaming\n"
                                             "    Streaming --> ToolWait : tool_call\n"
                                             "  }\n"
                                             "  Idle --> Active : submit\n"
                                             "  Active --> [*] : done\n"
                                             "```\n");
    const md::DocLayout state_layout = md::layout_markdown(state_doc, style, 660.0F, measurer, cache);
    REQUIRE(state_layout.blocks.size() == 1U);
    const auto& st_blk = *state_layout.blocks[0];
    float st_act_bottom = 0.0F;
    for (const auto& a : st_blk.actions) {
      REQUIRE(a.rect.y >= 0.0F);
      st_act_bottom = std::max(st_act_bottom, a.rect.y + a.rect.h);
    }
    REQUIRE(st_act_bottom > 0.0F);
    REQUIRE(std::ranges::all_of(st_blk.decor,
                                [st_act_bottom](const md::LaidDecor& d) { return d.rect.y >= st_act_bottom + 4.0F; }));

    // Expanded (Source) view: syntax-highlighted code with Diagram button.
    md::LayoutOptions opt{};
    opt.is_code_expanded = [](std::size_t) {
      return true;
    };
    const md::DocLayout src_layout = md::layout_markdown(doc, style, 560.0F, measurer, cache, opt);
    const auto& sblk = *src_layout.blocks[0];
    REQUIRE(std::ranges::none_of(sblk.decor,
                                 [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::triangle; }));
    REQUIRE(std::ranges::any_of(sblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_mermaid_source && a.label == "Diagram";
    }));
  }

  SECTION("Wide Mermaid diagram enables horizontal scroll_group == 1 with frameless full-height clip") {
    const md::Document doc =
        md::parse("```mermaid\n"
                  "flowchart LR\n"
                  "  N1[Stage One] --> N2[Stage Two] --> N3[Stage Three] --> N4[Stage Four] --> N5[Stage Five]\n"
                  "```\n");
    const md::DocLayout narrow = md::layout_markdown(doc, style, 260.0F, measurer, cache);
    REQUIRE(narrow.blocks.size() == 1U);
    REQUIRE(narrow.blocks[0]->scroll_content_w > narrow.blocks[0]->scroll_viewport_w + 1.0F);
    REQUIRE(narrow.blocks[0]->scroll_clip_top == Catch::Approx(22.0F));
    REQUIRE(std::ranges::all_of(narrow.blocks[0]->actions, [](const md::LaidAction& a) { return a.hover_only; }));
    REQUIRE(std::ranges::any_of(narrow.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.scroll_group == 1U && d.kind == md::LaidDecor::Kind::triangle;
    }));
  }

  SECTION("Unclosed streaming Mermaid block renders shimmer card and unsupported diagram falls back to code block") {
    const md::Document stream_doc = md::parse("```mermaid\nflowchart TD\n  A --> B", {.streaming = true});
    const md::DocLayout slaid = md::layout_markdown(stream_doc, style, 480.0F, measurer, cache);
    REQUIRE(slaid.blocks.size() == 1U);
    REQUIRE(slaid.blocks[0]->is_streaming_code);
    REQUIRE(std::ranges::any_of(slaid.blocks[0]->decor,
                                [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::math_shimmer; }));
    REQUIRE(std::ranges::none_of(slaid.blocks[0]->decor,
                                 [](const md::LaidDecor& d) { return d.kind == md::LaidDecor::Kind::triangle; }));
    // Streaming preview text stays selectable so the live breathing caret anchors to the streaming tail.
    REQUIRE(std::ranges::any_of(slaid.blocks[0]->runs,
                                [](const md::LaidRun& r) { return r.selectable && r.text.contains("A --> B"); }));

    // Moderately wide diagram vector-scales smoothly to fit without clipping or horizontal overflow.
    const md::Document mid_doc =
        md::parse("```mermaid\nflowchart LR\n  A[Alpha] --> B[Beta] --> C[Gamma] --> D[Delta]\n```\n");
    const md::DocLayout fit = md::layout_markdown(mid_doc, style, 440.0F, measurer, cache);
    REQUIRE(fit.blocks.size() == 1U);
    REQUIRE(fit.blocks[0]->scroll_content_w == Catch::Approx(fit.blocks[0]->scroll_viewport_w));

    const md::Document unsup_doc = md::parse("```mermaid\npie\n  \"A\" : 60\n  \"B\" : 40\n```\n");
    const md::DocLayout ulaid = md::layout_markdown(unsup_doc, style, 480.0F, measurer, cache);
    REQUIRE(ulaid.blocks.size() == 1U);
    REQUIRE(
        std::ranges::any_of(ulaid.blocks[0]->runs, [](const md::LaidRun& r) { return r.text == "mermaid · diagram"; }));
    REQUIRE(std::ranges::none_of(ulaid.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_mermaid_source;
    }));
  }
}

TEST_CASE("Markdown AST regressions: streaming finalize, images, brackets, backticks, emphasis, math, fences, lists",
          "[unit][desktop-core][markdown][regression]") {
  SECTION("parse_appended reparses tail when transitioning streaming=true to streaming=false on identical text") {
    const std::string text = "# Heading\n\n"
                             "Paragraph one.\n\n"
                             "Paragraph two.\n\n"
                             "Tail with **unclosed bold";
    const md::Document stream_doc = md::parse(text, {.streaming = true});
    const md::Document final_expected = md::parse(text, {.streaming = false});
    REQUIRE(stream_doc != final_expected);

    const md::Document finalized = md::parse_appended(stream_doc, text, {.streaming = false});
    REQUIRE(finalized == final_expected);
    REQUIRE_FALSE(finalized.streaming);
    const auto* last_para = finalized.blocks.back().as<md::Paragraph>();
    REQUIRE(last_para != nullptr);
    REQUIRE(md::plain_text(last_para->spans) == "Tail with **unclosed bold");
  }

  SECTION("Markdown images degrade cleanly without stray exclamation mark and filter CI badges") {
    const auto img_spans = md::parse_inlines("See ![Architecture](https://example.com/arch.png) now");
    REQUIRE(img_spans.size() == 3U);
    REQUIRE(img_spans[0].kind == md::InlineKind::text);
    REQUIRE(img_spans[0].text == "See ");
    REQUIRE(img_spans[1].kind == md::InlineKind::link);
    REQUIRE(img_spans[1].text == "Architecture");
    REQUIRE(img_spans[1].url == "https://example.com/arch.png");
    REQUIRE(img_spans[2].text == " now");

    const auto badge_spans =
        md::parse_inlines("![CI](https://img.shields.io/badge/ci-ok-green) "
                          "[![Build](https://img.shields.io/badge/b-1-blue)](https://github.com/o/r) ok");
    REQUIRE(md::plain_text(badge_spans) == "  ok");

    const auto bang_link = md::parse_inlines("Hello! [world](https://example.com)");
    REQUIRE(bang_link.size() == 2U);
    REQUIRE(bang_link[0].text == "Hello! ");
    REQUIRE(bang_link[1].kind == md::InlineKind::link);
    REQUIRE(bang_link[1].text == "world");
  }

  SECTION("Unbalanced bracket or lone backtick does not poison subsequent valid links or code spans") {
    const auto spans = md::parse_inlines("see [foo and [bar](https://x.com)");
    REQUIRE(std::ranges::any_of(spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::link && s.text == "bar" && s.url == "https://x.com";
    }));

    const auto code_spans = md::parse_inlines("lone ` then ``code``");
    REQUIRE(std::ranges::any_of(code_spans, [](const md::InlineSpan& s) {
      return s.kind == md::InlineKind::inline_code && s.text == "code";
    }));

    const auto spaced_url = md::parse_inlines("[doc](<https://example.com/my file.pdf> \"Spec\")");
    REQUIRE(spaced_url.size() == 1U);
    REQUIRE(spaced_url[0].kind == md::InlineKind::link);
    REQUIRE(spaced_url[0].text == "doc");
    REQUIRE(spaced_url[0].url == "https://example.com/my file.pdf");

    const auto bracket_in_code = md::parse_inlines("[a `]` b](https://x.com)");
    REQUIRE(bracket_in_code.size() == 1U);
    REQUIRE(bracket_in_code[0].kind == md::InlineKind::link);
    REQUIRE(bracket_in_code[0].text == "a ] b");
    REQUIRE(bracket_in_code[0].url == "https://x.com");
  }

  SECTION("Asymmetric triple emphasis resolves outer and inner delimiters cleanly") {
    const auto s1 = md::parse_inlines("***bold italic** italic*");
    REQUIRE(s1.size() == 2U);
    REQUIRE(s1[0].kind == md::InlineKind::bold_italic);
    REQUIRE(s1[0].text == "bold italic");
    REQUIRE(s1[1].kind == md::InlineKind::italic);
    REQUIRE(s1[1].text == " italic");

    const auto s2 = md::parse_inlines("***bold italic* bold**");
    REQUIRE(s2.size() == 2U);
    REQUIRE(s2[0].kind == md::InlineKind::bold_italic);
    REQUIRE(s2[0].text == "bold italic");
    REQUIRE(s2[1].kind == md::InlineKind::bold);
    REQUIRE(s2[1].text == " bold");
  }

  SECTION(
      "Table math pipes, inline bracket math, display math trailing text, indented fences, and list sibling indent") {
    const md::Document tbl_doc = md::parse("| Expr | Value |\n"
                                           "| --- | --- |\n"
                                           "| \\(|x|\\) | $$|y|$$ |\n");
    REQUIRE(tbl_doc.blocks.size() == 1U);
    const auto* tbl = tbl_doc.blocks[0].as<md::Table>();
    REQUIRE(tbl != nullptr);
    REQUIRE(tbl->rows.size() == 1U);
    REQUIRE(tbl->rows[0].size() == 2U);
    REQUIRE(tbl->rows[0][0].size() == 1U);
    REQUIRE(tbl->rows[0][0][0].kind == md::InlineKind::math_inline);
    REQUIRE(tbl->rows[0][0][0].text == "|x|");
    REQUIRE(tbl->rows[0][1].size() == 1U);
    REQUIRE(tbl->rows[0][1][0].kind == md::InlineKind::math_inline);
    REQUIRE(tbl->rows[0][1][0].text == "|y|");

    const auto inline_bmath = md::parse_inlines("Value \\[x^2 + 1\\] and escaped \\[literal");
    REQUIRE(inline_bmath.size() == 3U);
    REQUIRE(inline_bmath[1].kind == md::InlineKind::math_inline);
    REQUIRE(inline_bmath[1].text == "x^2 + 1");
    REQUIRE(inline_bmath[2].text == " and escaped [literal");

    const std::string math_trail = "# A\n\nP1\n\n$$\nx^2\n$$ trailing note\n\nEnd";
    const md::Document full_mt = md::parse(math_trail);
    REQUIRE(full_mt.blocks.size() == 5U);
    REQUIRE(full_mt.blocks[2].is<md::MathBlock>());
    REQUIRE(full_mt.blocks[3].is<md::Paragraph>());
    REQUIRE(md::plain_text(full_mt.blocks[3].as<md::Paragraph>()->spans) == "trailing note");
    md::Document inc_mt;
    for (std::size_t cut = 0; cut <= math_trail.size(); ++cut) {
      const std::string_view pfx = std::string_view{math_trail}.substr(0, cut);
      inc_mt = md::parse_appended(inc_mt, pfx, {.streaming = false});
      REQUIRE(inc_mt == md::parse(pfx, {.streaming = false}));
    }

    const md::Document fenced = md::parse("  ```cpp\n  int a = 1;\n    int b = 2;\n  ```\n");
    REQUIRE(fenced.blocks.size() == 1U);
    const auto* cb = fenced.blocks[0].as<md::CodeBlock>();
    REQUIRE(cb != nullptr);
    REQUIRE(cb->code == "int a = 1;\n  int b = 2;");

    const md::Document list_doc = md::parse("- one\n - two\n  - nested\n");
    REQUIRE(list_doc.blocks.size() == 1U);
    const auto* ul = list_doc.blocks[0].as<md::List>();
    REQUIRE(ul != nullptr);
    REQUIRE(ul->items.size() == 2U);
    REQUIRE(md::plain_text(ul->items[0].spans) == "one");
    REQUIRE(md::plain_text(ul->items[1].spans) == "two");
    REQUIRE(ul->items[1].children.size() == 1U);
    REQUIRE(ul->items[1].children[0].is<md::List>());
  }
}

TEST_CASE("Markdown nested layout keeps wide tables, math, and Mermaid visible without orphaned scroll_group",
          "[unit][desktop-core][markdown][layout][regression]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  md::BlockLayoutCache cache{64U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION("Wide table and wide display math nested inside blockquote stay in scroll_group 0") {
    const std::string src = "> | Column Alpha | Column Beta | Column Gamma | Column Delta | Column Epsilon |\n"
                            "> | :--- | :--- | :--- | :--- | :--- |\n"
                            "> | AlphaValue | BetaValue | GammaValue | DeltaValue | EpsilonValue |\n"
                            ">\n"
                            "> $$\n"
                            "> a_1 + a_2 + a_3 + a_4 + a_5 + a_6 + a_7 + a_8 + a_9 + a_{10} = b_1 + b_2 + b_3\n"
                            "> $$\n";
    const md::Document doc = md::parse(src);
    const md::DocLayout laid = md::layout_markdown(doc, style, 240.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const auto& blk = *laid.blocks[0];
    REQUIRE(blk.scroll_content_w <= blk.scroll_viewport_w + 0.5F);
    REQUIRE(std::ranges::all_of(blk.runs, [](const md::LaidRun& r) { return r.scroll_group == 0U; }));
    REQUIRE(std::ranges::all_of(blk.decor, [](const md::LaidDecor& d) { return d.scroll_group == 0U; }));
    REQUIRE(std::ranges::all_of(blk.math_glyphs, [](const md::LaidMathGlyph& g) { return g.scroll_group == 0U; }));
    std::string visible_text;
    for (const auto& r : blk.runs) {
      if (r.scroll_group == 0U && r.selectable && r.role != md::RunRole::math_anchor) {
        visible_text.append(r.text);
      }
    }
    REQUIRE(visible_text.contains("AlphaValue"));
    REQUIRE(visible_text.contains("EpsilonValue"));
    REQUIRE_FALSE(blk.math_glyphs.empty());
  }

  SECTION("Mermaid diagram nested inside blockquote renders as vector diagram without dead Source toggle") {
    const std::string src = "> ```mermaid\n"
                            "> flowchart LR\n"
                            ">   N1[Start] --> N2[Process] --> N3[Validate] --> N4[Commit]\n"
                            "> ```\n";
    const md::Document doc = md::parse(src);
    const md::DocLayout laid = md::layout_markdown(doc, style, 260.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const auto& blk = *laid.blocks[0];
    REQUIRE(std::ranges::any_of(blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::triangle && d.scroll_group == 0U;
    }));
    REQUIRE(std::ranges::all_of(blk.decor, [](const md::LaidDecor& d) { return d.scroll_group == 0U; }));
    REQUIRE(std::ranges::none_of(blk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_mermaid_source;
    }));
    REQUIRE(std::ranges::any_of(blk.actions,
                                [](const md::LaidAction& a) { return a.kind == md::LaidAction::Kind::copy_code; }));
  }

  SECTION("Streaming unclosed MathBlock truncates preview on UTF-8 boundary while keeping full plain text") {
    std::string long_tex = "\\text{中文公式测试内容非常长}";
    while (long_tex.size() < 160U) {
      long_tex.append(" + \\text{继续追加中文字符}");
    }
    const md::Document doc = md::parse("$$\n" + long_tex, {.streaming = true});
    const md::DocLayout laid = md::layout_markdown(doc, style, 420.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const auto& blk = *laid.blocks[0];
    REQUIRE(md::extract_plain_text(laid, 0U, laid.total_plain_bytes) == long_tex);
    // Verify preview run does not end on a broken UTF-8 continuation byte.
    const auto preview_it = std::ranges::find_if(blk.runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::text && !r.selectable;
    });
    REQUIRE(preview_it != blk.runs.end());
    REQUIRE(preview_it->text.size() <= 120U);
    std::size_t pos = 0U;
    while (pos < preview_it->text.size()) {
      const std::size_t len = decode_utf8_codepoint(preview_it->text, pos).len;
      REQUIRE(len > 0U);
      REQUIRE(pos + len <= preview_it->text.size());
      pos += len;
    }
  }

  SECTION("MarkdownStyle::style_hash reflects syntax palette, canvas, accent, and control colors") {
    md::MarkdownStyle s1 = md::MarkdownStyle::for_agent(light_theme());
    md::MarkdownStyle s2 = s1;
    s2.syntax.comment = hex(0x123456);
    REQUIRE(s1.style_hash() != s2.style_hash());

    md::MarkdownStyle s3 = s1;
    s3.canvas_bg = hex(0x654321);
    REQUIRE(s1.style_hash() != s3.style_hash());

    md::MarkdownStyle s4 = s1;
    s4.checkbox_border = hex(0xABCDEF);
    REQUIRE(s1.style_hash() != s4.style_hash());

    md::MarkdownStyle s5 = s1;
    s5.accent = hex(0x112233);
    REQUIRE(s1.style_hash() != s5.style_hash());

    md::MarkdownStyle s6 = s1;
    s6.bullet_accent = hex(0x445566);
    REQUIRE(s1.style_hash() != s6.style_hash());

    md::MarkdownStyle s7 = s1;
    s7.inline_code_fg = hex(0x778899);
    REQUIRE(s1.style_hash() != s7.style_hash());
  }
}

// ===========================================================================
// Streaming text reveal frontier pacer, curves & deterministic Pixel trail
// ===========================================================================

TEST_CASE("StreamRevealTracker staggers bursty SSE deltas monotonically with CJK parity and lag upper bound",
          "[unit][desktop-core][stream-reveal]") {
  using namespace orangutan::vkui;

  SECTION("ASCII and 3-byte CJK bursts stagger per character at identical cadence") {
    StreamRevealTracker ascii_tracker;
    ascii_tracker.observe_text("", true, false, false, 1.0F);
    ascii_tracker.observe_text("ABCD", true, false, false, 1.0F);

    StreamRevealTracker cjk_tracker;
    cjk_tracker.observe_text("", true, false, false, 1.0F);
    const std::string cjk = "你好世界";  // 4 codepoints, 12 UTF-8 bytes
    REQUIRE(count_utf8_codepoints(cjk) == 4U);
    cjk_tracker.observe_text(cjk, true, false, false, 1.0F);

    for (std::uint32_t i = 0U; i < 4U; ++i) {
      const auto b_ascii = ascii_tracker.birth_time(i);
      const auto b_cjk = cjk_tracker.birth_time(i * 3U);
      REQUIRE(b_ascii.has_value());
      REQUIRE(b_cjk.has_value());
      REQUIRE(*b_ascii == Catch::Approx(*b_cjk).margin(1e-5F));
      if (i > 0U) {
        REQUIRE(*b_ascii > *ascii_tracker.birth_time(i - 1U));
      }
    }
    REQUIRE(ascii_tracker.is_active(1.05F, StreamRevealStyle::blur_in));
    REQUIRE(ascii_tracker.has_unsettled_in_range(0U, 4U, 1.05F, StreamRevealStyle::blur_in));
  }

  SECTION("High-speed bursts stay strictly within kMaxFrontierLagSec and never stall throughput") {
    StreamRevealTracker tracker;
    tracker.observe(0U, 0U, true, false, false, 0.0F);

    std::uint32_t total = 0U;
    float t = 0.0F;
    // Simulate 10 consecutive 16ms frames each dumping 60 chars (~3750 chars/sec).
    for (int frame = 0; frame < 10; ++frame) {
      total += 60U;
      tracker.observe(total, 60U, true, false, false, t);

      const auto last_birth = tracker.birth_time(total - 1U);
      REQUIRE(last_birth.has_value());
      REQUIRE(*last_birth >= t - 1e-5F);
      REQUIRE(*last_birth <= t + StreamRevealConfig::kMaxFrontierLagSec + 1e-4F);
      t += 0.016F;
    }

    // Verify monotonicity across the entire frontier and eventual settlement.
    float prev_birth = -1.0F;
    for (std::uint32_t b = 0U; b < total; b += 15U) {
      const auto bt = tracker.birth_time(b);
      if (bt.has_value()) {
        REQUIRE(*bt >= prev_birth - 1e-6F);
        prev_birth = *bt;
      }
    }

    const float settle_t = t + StreamRevealConfig::kMaxFrontierLagSec + StreamRevealConfig::kBlurInDurationSec + 0.02F;
    tracker.observe(total, 0U, false, false, false, settle_t);
    REQUIRE_FALSE(tracker.is_active(settle_t, StreamRevealStyle::blur_in));
    REQUIRE_FALSE(tracker.is_active(settle_t, StreamRevealStyle::pixel_trail));
    REQUIRE(tracker.settled_bytes() == total);
  }
}

TEST_CASE("StreamRevealTracker settles history on session switch, converges on stop/reduce_motion, and handles shrinks",
          "[unit][desktop-core][stream-reveal]") {
  using namespace orangutan::vkui;

  SECTION(
      "Cold attach to an in-progress streaming session renders arrived history crisply and animates only new tail") {
    StreamRevealTracker tracker;
    const std::string history(600U, 'a');
    tracker.observe_text(history, /*streaming=*/true, /*stopped=*/false, /*reduce_motion=*/false, /*now=*/5.0F);

    // Every historical byte must already be settled with zero active animation.
    REQUIRE_FALSE(tracker.is_active(5.0F, StreamRevealStyle::blur_in));
    REQUIRE_FALSE(tracker.has_unsettled_in_range(0U, 600U, 5.0F, StreamRevealStyle::blur_in));
    const GlyphRevealSample hist_sample = tracker.sample(300U, 5.0F, StreamRevealStyle::blur_in);
    REQUIRE(hist_sample.settled);
    REQUIRE(hist_sample.effect == GlyphRevealEffect::none);
    REQUIRE(hist_sample.alpha == Catch::Approx(1.0F));

    // Subsequent SSE arrival animates ONLY the new trailing frontier.
    const std::string extended = history + " fresh tail";
    tracker.observe_text(extended, true, false, false, 5.05F);
    REQUIRE(tracker.is_active(5.06F, StreamRevealStyle::blur_in));
    REQUIRE_FALSE(tracker.has_unsettled_in_range(0U, 600U, 5.06F, StreamRevealStyle::blur_in));
    REQUIRE(tracker.has_unsettled_in_range(600U,
                                           static_cast<std::uint32_t>(extended.size()),
                                           5.06F,
                                           StreamRevealStyle::blur_in));
    REQUIRE(tracker.sample(599U, 5.06F, StreamRevealStyle::blur_in).settled);
    REQUIRE_FALSE(tracker.sample(600U, 5.06F, StreamRevealStyle::blur_in).settled);

    // Detaching (e.g. leaving Chats view) and returning after background accumulation settles accumulated history.
    tracker.detach();
    const std::string after_return = extended + " accumulated while away in another view";
    tracker.observe_text(after_return, true, false, false, 8.0F);
    REQUIRE_FALSE(tracker.is_active(8.0F, StreamRevealStyle::blur_in));
    REQUIRE(
        tracker.sample(static_cast<std::uint32_t>(after_return.size() - 1U), 8.0F, StreamRevealStyle::blur_in).settled);
  }

  SECTION("Stop/cancel and reduce_motion converge immediately with zero remaining animation") {
    StreamRevealTracker stop_tracker;
    stop_tracker.observe_text("", true, false, false, 1.0F);
    stop_tracker.observe_text("streaming tokens", true, false, false, 1.02F);
    REQUIRE(stop_tracker.is_active(1.04F, StreamRevealStyle::blur_in));

    stop_tracker.observe_text("streaming tokens", false, /*stopped=*/true, false, 1.05F);
    REQUIRE_FALSE(stop_tracker.is_active(1.05F, StreamRevealStyle::blur_in));
    REQUIRE(stop_tracker.sample(10U, 1.05F, StreamRevealStyle::blur_in).settled);
    REQUIRE(stop_tracker.sample(10U, 1.05F, StreamRevealStyle::blur_in).alpha == Catch::Approx(1.0F));

    StreamRevealTracker rm_tracker;
    rm_tracker.observe_text("", true, false, false, 2.0F);
    rm_tracker.observe_text("more tokens", true, false, false, 2.02F);
    REQUIRE(rm_tracker.is_active(2.04F, StreamRevealStyle::pixel_trail));

    rm_tracker.observe_text("more tokens", true, false, /*reduce_motion=*/true, 2.05F);
    REQUIRE_FALSE(rm_tracker.is_active(2.05F, StreamRevealStyle::pixel_trail));
    REQUIRE(rm_tracker.sample(5U, 2.05F, StreamRevealStyle::pixel_trail).settled);
  }

  SECTION("Normal streaming completion lets the final tokens finish smoothly then settles to idle") {
    StreamRevealTracker tracker;
    tracker.observe_text("", true, false, false, 1.0F);
    tracker.observe_text("Final word", true, false, false, 1.0F);
    // Stream finishes normally 10ms later without stopped=true.
    tracker.observe_text("Final word", false, false, false, 1.01F);
    REQUIRE(tracker.is_active(1.10F, StreamRevealStyle::blur_in));

    const float after_done =
        1.0F + StreamRevealConfig::kMaxFrontierLagSec + StreamRevealConfig::kBlurInDurationSec + 0.05F;
    tracker.observe_text("Final word", false, false, false, after_done);
    REQUIRE_FALSE(tracker.is_active(after_done, StreamRevealStyle::blur_in));
    REQUIRE(tracker.segments().empty());
  }

  SECTION("Plain-text shrink on Markdown delimiter closure truncates safely and resumes on next delta") {
    StreamRevealTracker tracker;
    tracker.observe_text("", true, false, false, 1.0F);
    tracker.observe_text("Value $x^2", true, false, false, 1.0F);  // 10 bytes
    // Closing `$` removes delimiter byte in plain text (10 -> 9 bytes).
    tracker.observe_text("Value x^2", true, false, false, 1.02F);
    REQUIRE(tracker.known_bytes() == 9U);

    tracker.observe_text("Value x^2 next", true, false, false, 1.05F);
    REQUIRE(tracker.known_bytes() == 14U);
    const auto b_new = tracker.birth_time(9U);
    REQUIRE(b_new.has_value());
    REQUIRE(*b_new >= 1.05F - 1e-5F);
  }
}

TEST_CASE("Glyph reveal curves and deterministic Pixel trail particles satisfy optical and allocation-free contracts",
          "[unit][desktop-core][stream-reveal]") {
  using namespace orangutan::vkui;

  SECTION("Blur in transitions from transparent + ~1.6px soft focus to 1-tap crisp over ~380ms") {
    const GlyphRevealSample pre = evaluate_glyph_reveal(0.0F, StreamRevealStyle::blur_in);
    REQUIRE_FALSE(pre.visible);
    REQUIRE_FALSE(pre.settled);
    REQUIRE(pre.alpha == Catch::Approx(0.0F));
    REQUIRE(pre.effect_param_px == Catch::Approx(StreamRevealConfig::kBlurInMaxRadiusPx));

    const GlyphRevealSample early = evaluate_glyph_reveal(0.06F, StreamRevealStyle::blur_in);
    const GlyphRevealSample mid = evaluate_glyph_reveal(0.19F, StreamRevealStyle::blur_in);
    const GlyphRevealSample late = evaluate_glyph_reveal(0.32F, StreamRevealStyle::blur_in);
    REQUIRE(early.visible);
    REQUIRE(early.effect == GlyphRevealEffect::blur_in);
    REQUIRE(mid.effect == GlyphRevealEffect::blur_in);
    REQUIRE(early.alpha < mid.alpha);
    REQUIRE(mid.alpha < late.alpha);
    REQUIRE(early.effect_param_px > mid.effect_param_px);
    REQUIRE(mid.effect_param_px > late.effect_param_px);

    const GlyphRevealSample done =
        evaluate_glyph_reveal(StreamRevealConfig::kBlurInDurationSec, StreamRevealStyle::blur_in);
    REQUIRE(done.settled);
    REQUIRE(done.effect == GlyphRevealEffect::none);
    REQUIRE(done.alpha == Catch::Approx(1.0F));
    REQUIRE(done.effect_param_px == Catch::Approx(0.0F));
  }

  SECTION("Pixel trail starts as low-contrast ~3px blocks and sharpens to 1-tap crisp over ~360ms") {
    const GlyphRevealSample pre = evaluate_glyph_reveal(0.0F, StreamRevealStyle::pixel_trail);
    REQUIRE_FALSE(pre.visible);
    REQUIRE_FALSE(pre.settled);
    REQUIRE(pre.effect_param_px == Catch::Approx(StreamRevealConfig::kPixelTrailMaxCellPx));

    const GlyphRevealSample early = evaluate_glyph_reveal(0.04F, StreamRevealStyle::pixel_trail);
    const GlyphRevealSample mid = evaluate_glyph_reveal(0.18F, StreamRevealStyle::pixel_trail);
    const GlyphRevealSample late = evaluate_glyph_reveal(0.31F, StreamRevealStyle::pixel_trail);
    REQUIRE(early.visible);
    REQUIRE(early.effect == GlyphRevealEffect::pixel_trail);
    REQUIRE(early.alpha > 0.25F);
    REQUIRE(early.alpha < 0.60F);  // Low contrast on initial pixel-block emergence.
    REQUIRE(early.effect_param_px > 2.4F);
    REQUIRE(early.effect_param_px <= 3.01F);
    REQUIRE(early.effect_param_px > mid.effect_param_px);
    REQUIRE(mid.effect_param_px > late.effect_param_px);
    REQUIRE(early.alpha < mid.alpha);
    REQUIRE(mid.alpha < late.alpha);

    const GlyphRevealSample done =
        evaluate_glyph_reveal(StreamRevealConfig::kPixelTrailDurationSec, StreamRevealStyle::pixel_trail);
    REQUIRE(done.settled);
    REQUIRE(done.effect == GlyphRevealEffect::none);
    REQUIRE(done.alpha == Catch::Approx(1.0F));
    REQUIRE(done.effect_param_px == Catch::Approx(0.0F));
  }

  SECTION(
      "Pixel trail particles are deterministic by (doc_key, byte_offset), 1-2 square 2-3px dots, drifting and fading") {
    const PixelParticleBatch a = sample_pixel_trail_particles(42ULL, 17U, 100.0F, 50.0F, 9.0F, 14.0F, 0.08F);
    const PixelParticleBatch b = sample_pixel_trail_particles(42ULL, 17U, 100.0F, 50.0F, 9.0F, 14.0F, 0.08F);
    REQUIRE(a.count == b.count);
    REQUIRE(a.count >= 1U);
    REQUIRE(a.count <= 2U);
    for (std::uint8_t i = 0U; i < a.count; ++i) {
      REQUIRE(a.items[i].x == b.items[i].x);
      REQUIRE(a.items[i].y == b.items[i].y);
      REQUIRE(a.items[i].size == b.items[i].size);
      REQUIRE(a.items[i].alpha == b.items[i].alpha);
      REQUIRE(a.items[i].size >= 2.0F);
      REQUIRE(a.items[i].size <= 3.0F);
      REQUIRE(a.items[i].alpha > 0.0F);
      REQUIRE(a.items[i].alpha <= 0.60F);
    }

    // Distinct byte offsets and document keys produce distinct trajectories across a sample window.
    bool saw_count_1 = false;
    bool saw_count_2 = false;
    bool saw_distinct_pos = false;
    for (std::uint32_t off = 0U; off < 32U; ++off) {
      const PixelParticleBatch p = sample_pixel_trail_particles(99ULL, off, 10.0F, 20.0F, 10.0F, 14.0F, 0.08F);
      REQUIRE(p.count >= 1U);
      REQUIRE(p.count <= 2U);
      saw_count_1 = saw_count_1 || (p.count == 1U);
      saw_count_2 = saw_count_2 || (p.count == 2U);
      if (off > 0U && std::abs(p.items[0].x - a.items[0].x) > 0.01F) {
        saw_distinct_pos = true;
      }
    }
    REQUIRE(saw_count_1);
    REQUIRE(saw_count_2);
    REQUIRE(saw_distinct_pos);

    const PixelParticleBatch other_doc = sample_pixel_trail_particles(43ULL, 17U, 100.0F, 50.0F, 9.0F, 14.0F, 0.08F);
    REQUIRE(
        (other_doc.count != a.count || other_doc.items[0].x != a.items[0].x || other_doc.items[0].y != a.items[0].y));

    // Particles drift over time and fade out completely by the end of the reveal window.
    const PixelParticleBatch t_early = sample_pixel_trail_particles(42ULL, 17U, 100.0F, 50.0F, 9.0F, 14.0F, 0.04F);
    const PixelParticleBatch t_late = sample_pixel_trail_particles(42ULL, 17U, 100.0F, 50.0F, 9.0F, 14.0F, 0.18F);
    REQUIRE(t_early.count >= 1U);
    REQUIRE(t_late.count >= 1U);
    REQUIRE(std::hypot(t_late.items[0].x - t_early.items[0].x, t_late.items[0].y - t_early.items[0].y) > 0.25F);
    REQUIRE(t_late.items[0].alpha < t_early.items[0].alpha);

    const PixelParticleBatch t_end = sample_pixel_trail_particles(42ULL,
                                                                  17U,
                                                                  100.0F,
                                                                  50.0F,
                                                                  9.0F,
                                                                  14.0F,
                                                                  StreamRevealConfig::kPixelTrailDurationSec);
    REQUIRE(t_end.count == 0U);
    REQUIRE(sample_pixel_trail_particles(42ULL, 17U, 100.0F, 50.0F, 0.0F, 14.0F, 0.08F).count == 0U);
  }
}

TEST_CASE("IntentQueue preserves FIFO order and empties atomically on take()", "[unit][desktop-core][intents]") {
  using namespace orangutan::vkui;

  IntentQueue queue;
  REQUIRE(queue.empty());
  REQUIRE(queue.size() == 0U);

  queue.push(SelectConversationIntent{.conversation_id = "conv-1", .mark_read = true});
  queue.emplace(ResolveApprovalIntent{.approval_id = "appr-7", .approve = true, .target = "README.md"});
  queue.push(ShowToastIntent{.text = "Saved"});

  REQUIRE_FALSE(queue.empty());
  REQUIRE(queue.size() == 3U);

  const auto drained = queue.take();
  REQUIRE(queue.empty());
  REQUIRE(queue.size() == 0U);
  REQUIRE(drained.size() == 3U);

  const auto* sel = std::get_if<SelectConversationIntent>(&drained[0]);
  REQUIRE(sel != nullptr);
  REQUIRE(sel->conversation_id == "conv-1");
  REQUIRE(sel->mark_read);

  const auto* appr = std::get_if<ResolveApprovalIntent>(&drained[1]);
  REQUIRE(appr != nullptr);
  REQUIRE(appr->approval_id == "appr-7");
  REQUIRE(appr->approve);
  REQUIRE(appr->target == "README.md");

  const auto* toast = std::get_if<ShowToastIntent>(&drained[2]);
  REQUIRE(toast != nullptr);
  REQUIRE(toast->text == "Saved");

  queue.push(RefreshUsageIntent{.announce = true});
  queue.clear();
  REQUIRE(queue.empty());
}

TEST_CASE("project_team_to_parallel_run converts runtime team snapshots into structured ParallelRunView trees",
          "[unit][desktop-core][parallel-run]") {
  using namespace orangutan::vkui;

  std::vector<TeamTaskProjection> tasks{
      TeamTaskProjection{
          .key = "audit-ui",
          .member = "fern",
          .companion = CompanionId::fern,
          .status = RunStepStatus::done,
          .status_label = "Accepted",
          .report = "0 Vulkan validation errors across 1440x900",
      },
      TeamTaskProjection{
          .key = "gate-docs",
          .member = "docs-specialist",
          .companion = CompanionId::pebble,
          .status = RunStepStatus::waiting_approval,
          .status_label = "In leader review",
          .feedback = "Check contract links before accepting",
          .depends_on = {"audit-ui"},
          .attempt = 2U,
      },
  };

  const ParallelRunView run =
      project_team_to_parallel_run("team-42", "Audit desktop UI and docs", false, tasks, 5U, 12400U, 8.2F);
  REQUIRE(run.id == "team-team-42");
  REQUIRE(run.phase == "waiting");
  REQUIRE(run.branches.size() == 2U);
  REQUIRE(run.sources_count == 5U);
  REQUIRE(run.total_tokens == 12400U);
  REQUIRE(run.branches[0].status == RunStepStatus::done);
  REQUIRE(run.branches[1].status == RunStepStatus::waiting_approval);
  REQUIRE(run.branches[1].steps.size() == 3U);  // depends_on + attempt + feedback
  REQUIRE(run.branches[1].steps[0].label == "Depends on audit-ui");
  REQUIRE(run.branches[1].steps[1].label.contains("attempt 2"));
  REQUIRE(run.answer_points.size() == 1U);
  REQUIRE(run.answer_points[0].contains("audit-ui"));

  // Once all tasks are accepted, phase converges to done.
  tasks[1].status = RunStepStatus::done;
  tasks[1].status_label = "Accepted";
  tasks[1].report = "Contracts synced";
  const ParallelRunView finished =
      project_team_to_parallel_run("team-42", "Audit desktop UI and docs", false, tasks, 5U, 12400U, 9.4F);
  REQUIRE(finished.phase == "done");
  REQUIRE(finished.answer_points.size() == 2U);
}

// ===========================================================================
// Markdown Intelligent UI (iui_ast, iui_layout) & Implicit GFM Upgrade tests
// ===========================================================================

TEST_CASE("iui_ast parses all six Intelligent UI components with normalization and shorthands",
          "[unit][desktop-core][iui][ast]") {
  SECTION("ui:metrics normalizes 0..1 and 0..100 progress, parses sparklines, and infers semantic tones") {
    const std::string_view src =
        R"({
          "title": "Engine Telemetry",
          "items": [
            {"label": "Frame p95", "value": "1.4 ms", "delta": "-38%", "trend": "good", "progress": 0.72, "sparkline": [2.4, 2.0, 1.7, 1.4]},
            {"label": "Cache Hit", "value": "99.7%", "delta": "+18.7%", "progress": 99.7},
            {"label": "Error Rate", "value": "0.8%", "delta": "-0.4%", "sub": "24h window", "progress": 100},
            {"label": "Queue", "value": "12", "status": "waiting"}
          ]
        })";
    const iui::IuiBlock blk = iui::parse_iui("ui:metrics", src);
    REQUIRE(blk.valid());
    REQUIRE(blk.kind == iui::IuiKind::metrics);
    const auto* m = std::get_if<iui::MetricsBlock>(&blk.data);
    REQUIRE(m != nullptr);
    REQUIRE(m->title == "Engine Telemetry");
    REQUIRE(m->items.size() == 4U);

    REQUIRE(m->items[0].label == "Frame p95");
    REQUIRE(m->items[0].value == "1.4 ms");
    REQUIRE(m->items[0].delta == "-38%");
    REQUIRE(m->items[0].tone == iui::SemanticTone::good);
    REQUIRE(m->items[0].progress.has_value());
    REQUIRE(*m->items[0].progress == Catch::Approx(0.72F));
    REQUIRE(m->items[0].sparkline == std::vector<float>{2.4F, 2.0F, 1.7F, 1.4F});

    REQUIRE(m->items[1].tone == iui::SemanticTone::good);
    REQUIRE(m->items[1].progress.has_value());
    REQUIRE(*m->items[1].progress == Catch::Approx(0.997F));

    REQUIRE(m->items[2].tone == iui::SemanticTone::bad);
    REQUIRE(m->items[2].sub == "24h window");
    REQUIRE(m->items[2].progress.has_value());
    REQUIRE(*m->items[2].progress == Catch::Approx(1.0F));

    REQUIRE(m->items[3].status == "waiting");
    REQUIRE(m->items[3].tone == iui::SemanticTone::warn);
    REQUIRE_FALSE(m->items[3].progress.has_value());
  }

  SECTION("ui:chart parses bar, hbar, line, area, and donut including single-series and data shorthand") {
    const iui::IuiBlock bar = iui::parse_iui(
        "ui:chart",
        R"({"chart":"bar","title":"Stage Latency","unit":"ms","stacked":true,"labels":["AST","Layout"],"series":[{"name":"v1","values":[0.6,0.9],"hatched":true,"color_index":2},{"name":"v2","values":[0.2,0.4]}]})");
    REQUIRE(bar.valid());
    const auto* c_bar = std::get_if<iui::ChartBlock>(&bar.data);
    REQUIRE(c_bar != nullptr);
    REQUIRE(c_bar->chart_kind == iui::ChartKind::bar);
    REQUIRE(c_bar->stacked);
    REQUIRE(c_bar->unit == "ms");
    REQUIRE(c_bar->series.size() == 2U);
    REQUIRE(c_bar->series[0].hatched);
    REQUIRE(c_bar->series[0].color_index == std::optional<std::uint8_t>{2U});

    const iui::IuiBlock hbar = iui::parse_iui(
        "ui:chart",
        R"({"chart":"horizontal_bar","title":"Ranked Files","labels":["ui.frag","layout.cpp"],"values":[142,88]})");
    REQUIRE(hbar.valid());
    const auto* c_hbar = std::get_if<iui::ChartBlock>(&hbar.data);
    REQUIRE(c_hbar != nullptr);
    REQUIRE(c_hbar->chart_kind == iui::ChartKind::hbar);
    REQUIRE(c_hbar->series.size() == 1U);
    REQUIRE(c_hbar->series[0].values == std::vector<double>{142.0, 88.0});

    const iui::IuiBlock line =
        iui::parse_iui("ui:chart",
                       R"({"chart":"line","labels":["T0","T1","T2"],"series":[{"name":"FPS","data":[60,120,144]}]})");
    REQUIRE(line.valid());
    const auto* c_line = std::get_if<iui::ChartBlock>(&line.data);
    REQUIRE(c_line != nullptr);
    REQUIRE(c_line->chart_kind == iui::ChartKind::line);
    REQUIRE(c_line->series[0].values == std::vector<double>{60.0, 120.0, 144.0});

    // Missing labels are padded deterministically to match series point count.
    const iui::IuiBlock area = iui::parse_iui("ui:chart", R"({"chart":"area","unit":"tok/s","values":[48,112,165]})");
    REQUIRE(area.valid());
    const auto* c_area = std::get_if<iui::ChartBlock>(&area.data);
    REQUIRE(c_area != nullptr);
    REQUIRE(c_area->chart_kind == iui::ChartKind::area);
    REQUIRE(c_area->labels == std::vector<std::string>{"1", "2", "3"});

    // `data` record-array shorthand for donut charts.
    const iui::IuiBlock donut = iui::parse_iui(
        "ui:chart",
        R"({"chart":"donut","title":"RSS","unit":"MB","data":[{"label":"Atlas","value":18.4},{"label":"Swapchain","value":16.2}]})");
    REQUIRE(donut.valid());
    const auto* c_donut = std::get_if<iui::ChartBlock>(&donut.data);
    REQUIRE(c_donut != nullptr);
    REQUIRE(c_donut->chart_kind == iui::ChartKind::donut);
    REQUIRE(c_donut->labels == std::vector<std::string>{"Atlas", "Swapchain"});
    REQUIRE(c_donut->series.size() == 1U);
    REQUIRE(c_donut->series[0].values == std::vector<double>{18.4, 16.2});
  }

  SECTION("ui:tabs parses both Markdown-native --- Label | Badge and JSON forms without splitting code fences") {
    const std::string_view md_tabs = "--- C++26 Core | Zero GPU\n"
                                     "Pure value transforms.\n"
                                     "```yaml\n"
                                     "--- not a tab header\n"
                                     "key: 1\n"
                                     "```\n"
                                     "=== Vulkan SDF | 112 B\n"
                                     "Single-pass instanced draw.\n";
    const iui::IuiBlock parsed_md = iui::parse_iui("ui:tabs", md_tabs);
    REQUIRE(parsed_md.valid());
    const auto* tb_md = std::get_if<iui::TabsBlock>(&parsed_md.data);
    REQUIRE(tb_md != nullptr);
    REQUIRE(tb_md->tabs.size() == 2U);
    REQUIRE(tb_md->tabs[0].label == "C++26 Core");
    REQUIRE(tb_md->tabs[0].badge == "Zero GPU");
    REQUIRE(tb_md->tabs[0].content.contains("--- not a tab header"));
    REQUIRE(tb_md->tabs[1].label == "Vulkan SDF");
    REQUIRE(tb_md->tabs[1].badge == "112 B");
    REQUIRE(tb_md->tabs[1].content == "Single-pass instanced draw.");

    const iui::IuiBlock parsed_json = iui::parse_iui(
        "ui:tabs",
        R"({"title":"Modes","tabs":[{"label":"Light","badge":"AA","content":"Paper white"},{"name":"Dark","markdown":"Obsidian"}]})");
    REQUIRE(parsed_json.valid());
    const auto* tb_json = std::get_if<iui::TabsBlock>(&parsed_json.data);
    REQUIRE(tb_json != nullptr);
    REQUIRE(tb_json->title == "Modes");
    REQUIRE(tb_json->tabs.size() == 2U);
    REQUIRE(tb_json->tabs[0].label == "Light");
    REQUIRE(tb_json->tabs[0].badge == "AA");
    REQUIRE(tb_json->tabs[1].label == "Dark");
    REQUIRE(tb_json->tabs[1].content == "Obsidian");
  }

  SECTION("ui:steps maps all step status synonyms") {
    const iui::IuiBlock blk = iui::parse_iui("ui:steps",
                                             R"({"title":"Pipeline","steps":[
          {"title":"Parse","status":"verified","duration":"0.2s","description":"AST ok"},
          {"title":"Build","status":"in-progress","meta":"running"},
          {"title":"Approve","status":"blocked","detail":"Needs Pebble"},
          {"title":"Deploy","status":"failed","detail":"Timeout"},
          {"title":"Announce","status":"queued"}
        ]})");
    REQUIRE(blk.valid());
    const auto* st = std::get_if<iui::StepsBlock>(&blk.data);
    REQUIRE(st != nullptr);
    REQUIRE(st->title == "Pipeline");
    REQUIRE(st->steps.size() == 5U);
    REQUIRE(st->steps[0].status == iui::StepStatus::done);
    REQUIRE(st->steps[0].meta == "0.2s");
    REQUIRE(st->steps[0].detail == "AST ok");
    REQUIRE(st->steps[1].status == iui::StepStatus::active);
    REQUIRE(st->steps[2].status == iui::StepStatus::warn);
    REQUIRE(st->steps[3].status == iui::StepStatus::error);
    REQUIRE(st->steps[4].status == iui::StepStatus::pending);
  }

  SECTION("ui:cards parses columns, recommended highlight promotion, badges, points, and footer") {
    const iui::IuiBlock blk = iui::parse_iui("ui:cards",
                                             R"({"title":"Options","columns":2,"items":[
          {"title":"Native SDF","badge":"Best","recommended":true,"subtitle":"GLSL 450","points":["1.4ms p95","68MB RSS"],"footer":"Zero WebView"},
          {"title":"WebView","badge":"Legacy","tone":"warn","bullets":["16ms paint","340MB RSS"]}
        ]})");
    REQUIRE(blk.valid());
    const auto* cd = std::get_if<iui::CardsBlock>(&blk.data);
    REQUIRE(cd != nullptr);
    REQUIRE(cd->columns == 2);
    REQUIRE(cd->items.size() == 2U);
    REQUIRE(cd->items[0].recommended);
    REQUIRE(cd->items[0].tone == iui::SemanticTone::good);
    REQUIRE(cd->items[0].points == std::vector<std::string>{"1.4ms p95", "68MB RSS"});
    REQUIRE(cd->items[0].footer == "Zero WebView");
    REQUIRE_FALSE(cd->items[1].recommended);
    REQUIRE(cd->items[1].tone == iui::SemanticTone::warn);
    REQUIRE(cd->items[1].points == std::vector<std::string>{"16ms paint", "340MB RSS"});
  }

  SECTION("ui:actions parses all 5 action kinds and primary styling") {
    const iui::IuiBlock blk = iui::parse_iui("ui:actions",
                                             R"({"prompt":"Next steps","items":[
          {"label":"Run CI","kind":"send","value":"make ci","primary":true},
          {"label":"Draft","kind":"prefill","prompt":"Compare p95: "},
          {"label":"Open Spec","kind":"open_file","path":"docs/ARCHITECTURE.md"},
          {"label":"Copy Cmd","kind":"copy","text":"xmake test"},
          {"label":"Docs","kind":"open_url","url":"https://oran.dev"}
        ]})");
    REQUIRE(blk.valid());
    const auto* act = std::get_if<iui::ActionsBlock>(&blk.data);
    REQUIRE(act != nullptr);
    REQUIRE(act->prompt == "Next steps");
    REQUIRE(act->items.size() == 5U);
    REQUIRE(act->items[0].kind == iui::ActionKind::send);
    REQUIRE(act->items[0].primary);
    REQUIRE(act->items[1].kind == iui::ActionKind::prefill);
    REQUIRE(act->items[1].value == "Compare p95: ");
    REQUIRE(act->items[2].kind == iui::ActionKind::open_file);
    REQUIRE(act->items[2].value == "docs/ARCHITECTURE.md");
    REQUIRE(act->items[3].kind == iui::ActionKind::copy);
    REQUIRE(act->items[3].value == "xmake test");
    REQUIRE(act->items[4].kind == iui::ActionKind::open_url);
    REQUIRE(act->items[4].value == "https://oran.dev");
  }
}

TEST_CASE("iui_ast supports forgiving JSON, safe unknown fallback, streaming badges, and streaming hints",
          "[unit][desktop-core][iui][ast]") {
  SECTION("forgiving JSON strips trailing commas, ignores // and /* */ comments, and accepts synonym keys") {
    const std::string_view forgiving = R"({
      // Generic ui fence with synonym component name and trailing commas
      "type": "kpi",
      "heading": "Live Stats",
      "kpis": [
        {
          "name": "Tokens",
          "val": "1,234,", /* comma inside string must stay intact */
          "change": "+9%",
          "caption": "7d rolling",
        },
      ],
    })";
    const iui::IuiBlock blk = iui::parse_iui("ui", forgiving);
    REQUIRE(blk.valid());
    REQUIRE(blk.kind == iui::IuiKind::metrics);
    const auto* m = std::get_if<iui::MetricsBlock>(&blk.data);
    REQUIRE(m != nullptr);
    REQUIRE(m->title == "Live Stats");
    REQUIRE(m->items.size() == 1U);
    REQUIRE(m->items[0].label == "Tokens");
    REQUIRE(m->items[0].value == "1,234,");
    REQUIRE(m->items[0].delta == "+9%");
    REQUIRE(m->items[0].sub == "7d rolling");
  }

  SECTION("invalid JSON, unknown component, or empty schema safely falls back to IuiKind::unknown") {
    const std::array<std::pair<std::string_view, std::string_view>, 7> invalid_cases{{
        {"ui:metrics", "{malformed json"},
        {"ui:metrics", R"({"items": []})"},
        {"ui:metrics", R"({"items": [{}]})"},
        {"ui:chart", R"({"chart": "bar", "labels": ["A"], "series": []})"},
        {"ui", R"({"type": "unknown_widget", "items": [{"label": "x"}]})"},
        {"ui:actions", ""},
        {"cpp", R"({"items": [{"label": "a", "value": "1"}]})"},
    }};
    for (const auto& [lang, body] : invalid_cases) {
      const iui::IuiBlock blk = iui::parse_iui(lang, body);
      REQUIRE_FALSE(blk.valid());
      REQUIRE(blk.kind == iui::IuiKind::unknown);
    }
  }

  SECTION("streaming_badge, should_stream_as_iui, and extract_streaming_hints handle partial inputs safely") {
    REQUIRE(iui::is_iui_fence_language("ui:metrics"));
    REQUIRE(iui::is_iui_fence_language("ui-cards"));
    REQUIRE(iui::is_iui_fence_language("ui"));
    REQUIRE(iui::is_iui_fence_language("chart"));
    REQUIRE_FALSE(iui::is_iui_fence_language("cpp"));

    REQUIRE(iui::should_stream_as_iui("ui:metrics", ""));
    REQUIRE_FALSE(iui::should_stream_as_iui("metrics", "plain prose"));
    REQUIRE(iui::should_stream_as_iui("metrics", "{\"items\":["));
    REQUIRE(iui::should_stream_as_iui("tabs", "--- Tab A\nbody"));
    REQUIRE_FALSE(iui::should_stream_as_iui("cpp", "{}"));

    REQUIRE(iui::streaming_badge("ui:metrics", "") == "Metrics · streaming…");
    REQUIRE(iui::streaming_badge("ui:chart", "") == "Chart · streaming…");
    REQUIRE(iui::streaming_badge("ui:tabs", "") == "Tabs · streaming…");
    REQUIRE(iui::streaming_badge("ui:steps", "") == "Steps · streaming…");
    REQUIRE(iui::streaming_badge("ui:cards", "") == "Cards · streaming…");
    REQUIRE(iui::streaming_badge("ui:actions", "") == "Actions · streaming…");
    REQUIRE(iui::streaming_badge("ui", R"({"type": "chart", "labels":[)") == "Chart · streaming…");
    REQUIRE(iui::streaming_badge("ui", "{") == "UI · streaming…");

    const auto json_hints = iui::extract_streaming_hints(
        R"({"items":[{"label":"Frame Time","value":"1.4ms"},{"title":"Cache Hit"},{"name":"Frame Time"},{"name":"RSS"},{"label":"Truncated)",
        4U);
    REQUIRE(json_hints == std::vector<std::string>{"Frame Time", "Cache Hit", "RSS"});

    const auto tab_hints =
        iui::extract_streaming_hints("--- C++26 Core | Zero GPU\nline 1\n=== Vulkan SDF | 112 B\nline 2", 4U);
    REQUIRE(tab_hints == std::vector<std::string>{"C++26 Core", "Vulkan SDF"});
  }
}

TEST_CASE("iui_layout produces valid geometry, tooltips, actions, and responsive widths",
          "[unit][desktop-core][iui][layout]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  const iui::IuiPalette pal = iui::IuiPalette::from_theme(light_theme());

  auto check_scene_invariants = [](const iui::IuiScene& scene, float expected_max_w) {
    REQUIRE(scene.width > 0.0F);
    REQUIRE(scene.width <= expected_max_w + 1.0F);
    REQUIRE(scene.height > 0.0F);
    for (const ScenePrimitive& p : scene.primitives) {
      REQUIRE(std::isfinite(p.rect.x));
      REQUIRE(std::isfinite(p.rect.y));
      REQUIRE(p.rect.w >= 0.0F);
      REQUIRE(p.rect.h >= 0.0F);
    }
    for (const SceneLabel& lbl : scene.labels) {
      REQUIRE_FALSE(lbl.text.empty());
      REQUIRE(lbl.box.w >= 0.0F);
      REQUIRE(lbl.box.h > 0.0F);
    }
  };

  SECTION("metrics emits tiles, sparklines, sparkline tooltips, and stacks into 2 rows at 380px vs 1 row at 760px") {
    const iui::IuiBlock blk = iui::parse_iui("ui:metrics",
                                             R"({"title":"Telemetry","items":[
          {"label":"Frame p95","value":"1.4 ms","delta":"-38%","trend":"good","sparkline":[2.4,2.0,1.7,1.4]},
          {"label":"Cache Hit","value":"99.7%","delta":"+18%","trend":"good","progress":0.997},
          {"label":"Atlas Load","value":"61%","progress":0.61},
          {"label":"RSS","value":"68 MB","delta":"-24%","trend":"good","sparkline":[92,80,72,68]}
        ]})");
    REQUIRE(blk.valid());

    const iui::IuiScene wide = iui::layout_iui(blk, pal, measurer, 760.0F);
    const iui::IuiScene compact = iui::layout_iui(blk, pal, measurer, 380.0F);
    check_scene_invariants(wide, 760.0F);
    check_scene_invariants(compact, 380.0F);

    REQUIRE_FALSE(wide.primitives.empty());
    REQUIRE_FALSE(wide.labels.empty());
    REQUIRE(wide.tooltips.size() == 2U);
    REQUIRE(std::ranges::any_of(wide.tooltips, [](const iui::IuiTooltipZone& z) {
      return z.text.contains("Frame p95") && z.text.contains("latest 1.4");
    }));
    REQUIRE(std::ranges::any_of(wide.primitives,
                                [](const ScenePrimitive& p) { return p.kind == ScenePrimitiveKind::line; }));
    REQUIRE(std::ranges::any_of(wide.primitives,
                                [](const ScenePrimitive& p) { return p.kind == ScenePrimitiveKind::triangle; }));
    // 4 tiles -> 1 row at 760px, 2 rows at 380px.
    REQUIRE(compact.height > wide.height * 1.45F);
  }

  SECTION("chart emits valid primitives, labels, and tooltips across bar, hbar, line, area, and donut") {
    const std::array<std::string_view, 5> charts{
        R"({"chart":"bar","title":"Bar","unit":"ms","labels":["A","B","C"],"series":[{"name":"Old","values":[2.0,3.0,1.5],"hatched":true},{"name":"New","values":[1.0,1.4,0.8]}]})",
        R"({"chart":"hbar","title":"HBar","unit":"ms","labels":["AST","Layout","Draw"],"values":[0.2,0.4,0.7]})",
        R"({"chart":"line","title":"Line","labels":["0s","2s","4s"],"values":[50,120,180]})",
        R"({"chart":"area","title":"Area","unit":"tok/s","labels":["0s","2s","4s"],"values":[40,110,160]})",
        R"({"chart":"donut","title":"Donut","unit":"MB","data":[{"label":"Atlas","value":18.4},{"label":"Swap","value":16.2},{"label":"SQLite","value":12.8}]})",
    };

    for (const std::string_view src : charts) {
      const iui::IuiBlock blk = iui::parse_iui("ui:chart", src);
      REQUIRE(blk.valid());
      const iui::IuiScene scene = iui::layout_iui(blk, pal, measurer, 760.0F);
      check_scene_invariants(scene, 760.0F);
      REQUIRE_FALSE(scene.primitives.empty());
      REQUIRE_FALSE(scene.labels.empty());
      REQUIRE(scene.tooltips.size() == 3U);
    }

    // Donut stacks legend below the ring at 380px vs side-by-side at 760px.
    const iui::IuiBlock donut_blk = iui::parse_iui("ui:chart", charts[4]);
    const iui::IuiScene donut_wide = iui::layout_iui(donut_blk, pal, measurer, 760.0F);
    const iui::IuiScene donut_compact = iui::layout_iui(donut_blk, pal, measurer, 380.0F);
    check_scene_invariants(donut_compact, 380.0F);
    REQUIRE(std::ranges::any_of(donut_wide.primitives,
                                [](const ScenePrimitive& p) { return p.kind == ScenePrimitiveKind::arc; }));
    REQUIRE(donut_compact.height > donut_wide.height + 40.0F);

    // Donut legend uses uniform 1-decimal precision when any slice is fractional (<100), and stays integer otherwise.
    const iui::IuiBlock mixed_donut_blk = iui::parse_iui(
        "ui:chart",
        R"({"chart":"donut","title":"RSS","unit":"MB","data":[
          {"label":"Glyph Atlas","value":18.4},
          {"label":"Vulkan Swapchain","value":16.2},
          {"label":"Agent Runtime","value":11.0}
        ]})");
    const iui::IuiScene mixed_donut = iui::layout_iui(mixed_donut_blk, pal, measurer, 760.0F);
    check_scene_invariants(mixed_donut, 760.0F);
    REQUIRE(std::ranges::any_of(mixed_donut.labels, [](const SceneLabel& l) { return l.text == "18.4 MB"; }));
    REQUIRE(std::ranges::any_of(mixed_donut.labels, [](const SceneLabel& l) { return l.text == "16.2 MB"; }));
    REQUIRE(std::ranges::any_of(mixed_donut.labels, [](const SceneLabel& l) { return l.text == "11.0 MB"; }));
    REQUIRE(std::ranges::none_of(mixed_donut.labels, [](const SceneLabel& l) { return l.text == "11 MB"; }));

    const iui::IuiBlock int_donut_blk = iui::parse_iui(
        "ui:chart",
        R"({"chart":"donut","title":"Counts","unit":"MB","data":[
          {"label":"Alpha","value":12},
          {"label":"Beta","value":24}
        ]})");
    const iui::IuiScene int_donut = iui::layout_iui(int_donut_blk, pal, measurer, 760.0F);
    check_scene_invariants(int_donut, 760.0F);
    REQUIRE(std::ranges::any_of(int_donut.labels, [](const SceneLabel& l) { return l.text == "12 MB"; }));
    REQUIRE(std::ranges::any_of(int_donut.labels, [](const SceneLabel& l) { return l.text == "24 MB"; }));
  }

  SECTION("ui:steps details and ui:cards bullets render inline Markdown bold, code, and italic with stripped delimiters") {
    const iui::IuiPalette dark_pal = iui::IuiPalette::from_theme(dark_theme());
    const Color light_code_ink = hex(0xB83254);
    const Color dark_code_ink = hex(0xF08AA4);

    const iui::IuiBlock steps_md = iui::parse_iui(
        "ui:steps",
        R"({"title":"Verification","steps":[
          {"title":"Tests","status":"done","meta":"1.2s","detail":"`test-desktop-core` passed with **0 warnings** and *strict* 2 * 3 math."}
        ]})");
    const iui::IuiScene steps_light = iui::layout_iui(steps_md, pal, measurer, 760.0F);
    const iui::IuiScene steps_dark = iui::layout_iui(steps_md, dark_pal, measurer, 760.0F);
    check_scene_invariants(steps_light, 760.0F);
    check_scene_invariants(steps_dark, 760.0F);

    REQUIRE(std::ranges::any_of(steps_light.labels, [light_code_ink](const SceneLabel& l) {
      return l.text == "test-desktop-core" && l.font == FontStyle::mono &&
             l.color.r == Catch::Approx(light_code_ink.r) && l.color.g == Catch::Approx(light_code_ink.g);
    }));
    REQUIRE(std::ranges::any_of(steps_dark.labels, [dark_code_ink](const SceneLabel& l) {
      return l.text == "test-desktop-core" && l.font == FontStyle::mono &&
             l.color.r == Catch::Approx(dark_code_ink.r) && l.color.g == Catch::Approx(dark_code_ink.g);
    }));
    REQUIRE(std::ranges::any_of(steps_light.labels, [pal](const SceneLabel& l) {
      return l.text == "0 warnings" && l.font == FontStyle::semibold && l.color.r == Catch::Approx(pal.text.r);
    }));
    REQUIRE(std::ranges::any_of(steps_light.labels, [](const SceneLabel& l) {
      return l.text == "strict" && l.font == FontStyle::italic;
    }));
    REQUIRE(steps_light.plain.contains("test-desktop-core passed with 0 warnings and strict 2 * 3 math."));
    REQUIRE_FALSE(steps_light.plain.contains("**"));
    REQUIRE_FALSE(steps_light.plain.contains("`"));

    const iui::IuiBlock cards_md = iui::parse_iui(
        "ui:cards",
        R"({"title":"Compare","columns":2,"items":[
          {"title":"Vulkan SDF","subtitle":"Uses **GLSL 450** + `HarfBuzz`","points":[
            "**1.4 ms** p95 frame time",
            "Streaming-safe `parse_appended` with *zero* reflow."
          ]},
          {"title":"Baseline","points":["Plain bullet"]}
        ]})");
    const iui::IuiScene cards_scene = iui::layout_iui(cards_md, pal, measurer, 760.0F);
    check_scene_invariants(cards_scene, 760.0F);
    REQUIRE(std::ranges::any_of(cards_scene.labels, [pal](const SceneLabel& l) {
      return l.text == "GLSL 450" && l.font == FontStyle::semibold && l.color.r == Catch::Approx(pal.text.r);
    }));
    REQUIRE(std::ranges::any_of(cards_scene.labels, [light_code_ink](const SceneLabel& l) {
      return l.text == "HarfBuzz" && l.font == FontStyle::mono && l.color.r == Catch::Approx(light_code_ink.r);
    }));
    REQUIRE(std::ranges::any_of(cards_scene.labels, [pal](const SceneLabel& l) {
      return l.text == "1.4 ms" && l.font == FontStyle::semibold && l.color.r == Catch::Approx(pal.text.r);
    }));
    REQUIRE(std::ranges::any_of(cards_scene.labels, [light_code_ink](const SceneLabel& l) {
      return l.text == "parse_appended" && l.font == FontStyle::mono && l.color.r == Catch::Approx(light_code_ink.r);
    }));
    REQUIRE(std::ranges::any_of(cards_scene.labels, [](const SceneLabel& l) {
      return l.text == "zero" && l.font == FontStyle::italic;
    }));
    REQUIRE_FALSE(cards_scene.plain.contains("**"));
    REQUIRE_FALSE(cards_scene.plain.contains("`"));
  }

  SECTION("steps, cards, and actions emit expected primitives, action buttons, and compact-width reflow") {
    const iui::IuiBlock steps_blk = iui::parse_iui("ui:steps",
                                                   R"({"title":"Release","steps":[
          {"title":"Unit Tests","status":"done","meta":"1.2s","detail":"All desktop core and model assertions passed cleanly without warnings across Linux release mode."},
          {"title":"Vulkan Audit","status":"active","meta":"running","detail":"Capturing Light, Dark, and Compact frames under validation layers."},
          {"title":"Gate","status":"warn","meta":"pending"},
          {"title":"Error Check","status":"error"},
          {"title":"Publish","status":"pending"}
        ]})");
    const iui::IuiScene steps_wide = iui::layout_iui(steps_blk, pal, measurer, 760.0F);
    const iui::IuiScene steps_compact = iui::layout_iui(steps_blk, pal, measurer, 380.0F);
    check_scene_invariants(steps_wide, 760.0F);
    check_scene_invariants(steps_compact, 380.0F);
    REQUIRE(std::ranges::any_of(steps_wide.primitives, [](const ScenePrimitive& p) {
      return p.kind == ScenePrimitiveKind::icon && p.icon == IconKind::check;
    }));
    REQUIRE(std::ranges::any_of(steps_wide.primitives, [](const ScenePrimitive& p) {
      return p.kind == ScenePrimitiveKind::icon && p.icon == IconKind::close;
    }));
    REQUIRE(steps_compact.height > steps_wide.height);

    const iui::IuiBlock cards_blk = iui::parse_iui("ui:cards",
                                                   R"({"title":"Compare","items":[
          {"title":"Vulkan SDF","badge":"Recommended","recommended":true,"points":["1.4ms p95","68MB RSS"],"footer":"Native"},
          {"title":"WebView","badge":"Baseline","points":["15ms paint","340MB RSS"],"footer":"IPC"},
          {"title":"Canvas","badge":"Alt","points":["6ms paint","150MB RSS"],"footer":"2D"}
        ]})");
    const iui::IuiScene cards_wide = iui::layout_iui(cards_blk, pal, measurer, 760.0F);
    const iui::IuiScene cards_compact = iui::layout_iui(cards_blk, pal, measurer, 380.0F);
    check_scene_invariants(cards_wide, 760.0F);
    check_scene_invariants(cards_compact, 380.0F);
    // 3 cards -> 1 row at 760px, 3 stacked rows at 380px.
    REQUIRE(cards_compact.height > cards_wide.height * 2.0F);

    const iui::IuiBlock acts_blk = iui::parse_iui("ui:actions",
                                                  R"({"prompt":"Actions","items":[
          {"label":"Open Architecture","kind":"open_file","value":"docs/ARCHITECTURE.md","primary":true},
          {"label":"Run Full Validation","kind":"send","value":"make ci"},
          {"label":"Draft Benchmark Prompt","kind":"prefill","value":"Compare p95: "},
          {"label":"Copy Capture Command","kind":"copy","value":"orangutan-desktop --validate"},
          {"label":"Read Docs","kind":"open_url","value":"https://oran.dev"}
        ]})");
    const iui::IuiScene acts_wide = iui::layout_iui(acts_blk, pal, measurer, 760.0F);
    const iui::IuiScene acts_compact = iui::layout_iui(acts_blk, pal, measurer, 380.0F);
    check_scene_invariants(acts_wide, 760.0F);
    check_scene_invariants(acts_compact, 380.0F);
    REQUIRE(acts_wide.action_buttons.size() == 5U);
    REQUIRE(acts_wide.action_buttons[0].kind == iui::ActionKind::open_file);
    REQUIRE(acts_wide.action_buttons[0].primary);
    REQUIRE(acts_wide.action_buttons[1].kind == iui::ActionKind::send);
    REQUIRE(acts_wide.action_buttons[2].kind == iui::ActionKind::prefill);
    REQUIRE(acts_wide.action_buttons[3].kind == iui::ActionKind::copy);
    REQUIRE(acts_wide.action_buttons[4].kind == iui::ActionKind::open_url);
    REQUIRE(acts_compact.height > acts_wide.height);

    const iui::IuiScene invalid_scene = iui::layout_iui(iui::IuiBlock{}, pal, measurer, 760.0F);
    REQUIRE(invalid_scene.height == 0.0F);
    REQUIRE(invalid_scene.primitives.empty());
  }
}

TEST_CASE("Markdown AST parses DetailsBlock disclosures and CodeBlock metadata titles",
          "[unit][desktop-core][markdown][ast]") {
  SECTION("DetailsBlock parses closed, default open, formatted summary, nested blocks, and streaming unclosed") {
    const std::string_view src = "<details>\n"
                                 "<summary>**Diagnostic** Trace</summary>\n\n"
                                 "- Peak instances: `3,184`\n\n"
                                 "```cpp\n"
                                 "int ok = 1;\n"
                                 "```\n"
                                 "</details>\n\n"
                                 "<details open>\n"
                                 "<summary>Open by default</summary>\n\n"
                                 "Visible immediately.\n"
                                 "</details>\n";

    const md::Document doc = md::parse(src);
    REQUIRE(doc.blocks.size() == 2U);

    const auto* d0 = doc.blocks[0].as<md::DetailsBlock>();
    REQUIRE(d0 != nullptr);
    REQUIRE_FALSE(d0->default_open);
    REQUIRE(d0->closed);
    REQUIRE(d0->summary.size() == 2U);
    REQUIRE(d0->summary[0].kind == md::InlineKind::bold);
    REQUIRE(d0->summary[0].text == "Diagnostic");
    REQUIRE(md::plain_text(d0->summary) == "Diagnostic Trace");
    REQUIRE(d0->blocks.size() == 2U);
    REQUIRE(d0->blocks[0].is<md::List>());
    REQUIRE(d0->blocks[1].is<md::CodeBlock>());

    const auto* d1 = doc.blocks[1].as<md::DetailsBlock>();
    REQUIRE(d1 != nullptr);
    REQUIRE(d1->default_open);
    REQUIRE(d1->closed);
    REQUIRE(md::plain_text(d1->summary) == "Open by default");
    REQUIRE(d1->blocks.size() == 1U);
    REQUIRE(md::plain_text(doc).contains("Visible immediately."));

    // Unclosed streaming <details> stays open with closed == false and matches parse_appended.
    const std::string stream_src = "Intro\n\n"
                                   "<details>\n"
                                   "<summary>Live Trace</summary>\n\n"
                                   "Streaming step 1";
    const md::Document stream_doc = md::parse(stream_src, {.streaming = true});
    REQUIRE(stream_doc.blocks.size() == 2U);
    const auto* sd = stream_doc.blocks[1].as<md::DetailsBlock>();
    REQUIRE(sd != nullptr);
    REQUIRE_FALSE(sd->closed);
    REQUIRE(md::plain_text(sd->summary) == "Live Trace");
    REQUIRE(sd->blocks.size() == 1U);

    md::Document inc;
    for (std::size_t cut = 0U; cut <= stream_src.size(); ++cut) {
      const std::string_view pfx = std::string_view{stream_src}.substr(0U, cut);
      inc = md::parse_appended(inc, pfx, {.streaming = true});
      REQUIRE(inc == md::parse(pfx, {.streaming = true}));
    }

    // Closed <details> whose body contained only stripped GitHub banner HTML collapses cleanly to summary Paragraph.
    const md::Document banner_doc =
        md::parse("<details>\n"
                  "<summary><strong>Show Banner</strong></summary>\n"
                  "<p align=\"center\"><img src=\"https://img.shields.io/badge/ci-ok-green\" alt=\"CI\"></p>\n"
                  "</details>\n");
    REQUIRE(banner_doc.blocks.size() == 1U);
    REQUIRE(banner_doc.blocks[0].is<md::Paragraph>());
    REQUIRE(md::plain_text(banner_doc.blocks[0].as<md::Paragraph>()->spans) == "Show Banner");
  }

  SECTION("CodeBlock extracts meta and title from title=, file=, path=, filename=, and bare path tokens") {
    const std::string_view src = "```cpp title=\"apps/desktop-vk/view/usage.cpp:42-48\"\n"
                                 "int a = 1;\n"
                                 "```\n\n"
                                 "```diff file='apps/desktop-vk/shaders/ui.frag' linenums\n"
                                 "+ float x = 1.0;\n"
                                 "```\n\n"
                                 "```cpp apps/desktop-vk/doc/iui_ast.hpp\n"
                                 "struct Foo {};\n"
                                 "```\n\n"
                                 "```cpp foo=bar\n"
                                 "int b = 2;\n"
                                 "```\n";

    const md::Document doc = md::parse(src);
    REQUIRE(doc.blocks.size() == 4U);

    const auto* cb0 = doc.blocks[0].as<md::CodeBlock>();
    REQUIRE(cb0 != nullptr);
    REQUIRE(cb0->meta == "title=\"apps/desktop-vk/view/usage.cpp:42-48\"");
    REQUIRE(cb0->title == "apps/desktop-vk/view/usage.cpp:42-48");

    const auto* cb1 = doc.blocks[1].as<md::CodeBlock>();
    REQUIRE(cb1 != nullptr);
    REQUIRE(cb1->meta == "file='apps/desktop-vk/shaders/ui.frag' linenums");
    REQUIRE(cb1->title == "apps/desktop-vk/shaders/ui.frag");

    const auto* cb2 = doc.blocks[2].as<md::CodeBlock>();
    REQUIRE(cb2 != nullptr);
    REQUIRE(cb2->meta == "apps/desktop-vk/doc/iui_ast.hpp");
    REQUIRE(cb2->title == "apps/desktop-vk/doc/iui_ast.hpp");

    const auto* cb3 = doc.blocks[3].as<md::CodeBlock>();
    REQUIRE(cb3 != nullptr);
    REQUIRE(cb3->meta == "foo=bar");
    REQUIRE(cb3->title.empty());
  }
}

TEST_CASE("Markdown layout upgrades tables with smart cells, numeric sorting, row filter, and CJK column protection",
          "[unit][desktop-core][markdown][layout][table]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  md::BlockLayoutCache cache{64U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION("parse_sortable_number and compare_table_cell_text handle currency, units, percentages, and deltas") {
    REQUIRE(md::parse_sortable_number("$11.09").value_or(0.0) == Catch::Approx(11.09));
    REQUIRE(md::parse_sortable_number("1.4ms").value_or(0.0) == Catch::Approx(0.0014));
    REQUIRE(md::parse_sortable_number("99.7%").value_or(0.0) == Catch::Approx(99.7));
    REQUIRE(md::parse_sortable_number("-40%").value_or(0.0) == Catch::Approx(-40.0));
    REQUIRE(md::parse_sortable_number("2.4MB").value_or(0.0) == Catch::Approx(2'400'000.0));
    REQUIRE(md::parse_sortable_number("17.6k").value_or(0.0) == Catch::Approx(17'600.0));

    REQUIRE(md::compare_table_cell_text("$2.50", "$11.09") < 0);
    REQUIRE(md::compare_table_cell_text("500us", "1.4ms") < 0);
    REQUIRE(md::compare_table_cell_text("1.4ms", "0.2s") < 0);
    REQUIRE(md::compare_table_cell_text("-40%", "99.7%") < 0);
    REQUIRE(md::compare_table_cell_text("512KB", "2.4MB") < 0);
    REQUIRE(md::compare_table_cell_text("17.6k", "1.2M") < 0);
    REQUIRE(md::compare_table_cell_text("alpha", "Beta") < 0);
    REQUIRE(md::compare_table_cell_text("Ready", "ready") == 0);
  }

  SECTION("smart table cells emit % micro-bars, signed delta pills, and EN+ZH status badges") {
    const md::Document doc = md::parse("| Module | Coverage | Delta | Status |\n"
                                       "| :--- | ---: | ---: | :--- |\n"
                                       "| Core | 98% | +14.2% | Verified |\n"
                                       "| Layout | 84% | -22.5% | 已验证 |\n"
                                       "| Bridge | 76% | +9.5% | 进行中 |\n"
                                       "| Gate | 60% | -5.0% | 待确认 |\n"
                                       "| Audit | 40% | -12.0% | 失败 |\n");

    const md::DocLayout laid = md::layout_markdown(doc, style, 640.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const md::LaidBlock& blk = *laid.blocks[0];

    // % micro-bars emit paired 4px track + fill rects for each of the 5 rows.
    const auto pct_bar_rects = std::ranges::count_if(blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::rect && std::abs(d.rect.h - 4.0F) < 0.1F;
    });
    REQUIRE(pct_bar_rects == 10);

    // Status badges emit 5px semantic indicator dots (5 rows: Verified, 已验证, 进行中, 待确认, 失败).
    const auto status_dots = std::ranges::count_if(blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::circle && std::abs(d.rect.w - 5.0F) < 0.1F;
    });
    REQUIRE(status_dots == 5);

    // Signed delta pills + status pills emit 19px pill rects (5 delta + 5 status = 10).
    const auto pill_rects = std::ranges::count_if(blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::rect && std::abs(d.rect.h - 19.0F) < 0.1F;
    });
    REQUIRE(pill_rects == 10);

    // Verify EN+ZH tone colors on rendered text runs.
    auto find_run = [&blk](std::string_view text) -> const md::LaidRun* {
      const auto it = std::ranges::find_if(blk.runs, [text](const md::LaidRun& r) { return r.text == text; });
      return it != blk.runs.end() ? &(*it) : nullptr;
    };
    const auto* r_good_zh = find_run("已验证");
    const auto* r_info_zh = find_run("进行中");
    const auto* r_warn_zh = find_run("待确认");
    const auto* r_bad_zh = find_run("失败");
    const auto* r_delta_pos = find_run("+14.2%");
    const auto* r_delta_neg = find_run("-22.5%");
    REQUIRE(r_good_zh != nullptr);
    REQUIRE(r_info_zh != nullptr);
    REQUIRE(r_warn_zh != nullptr);
    REQUIRE(r_bad_zh != nullptr);
    REQUIRE(r_delta_pos != nullptr);
    REQUIRE(r_delta_neg != nullptr);
    REQUIRE(r_good_zh->color.r == Catch::Approx(style.green.r));
    REQUIRE(r_info_zh->color.r == Catch::Approx(style.blue.r));
    REQUIRE(r_warn_zh->color.r == Catch::Approx(style.amber.r));
    REQUIRE(r_bad_zh->color.r == Catch::Approx(style.red.r));
    REQUIRE(r_delta_pos->color.r == Catch::Approx(style.green.r));
    REQUIRE(r_delta_neg->color.r == Catch::Approx(style.red.r));

    // 5-row table emits sort_table_col actions but does NOT enable progressive filter (< 6 rows).
    REQUIRE(std::ranges::count_if(blk.actions, [](const md::LaidAction& a) {
              return a.kind == md::LaidAction::Kind::sort_table_col;
            }) == 4);
    REQUIRE(std::ranges::none_of(blk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_table_filter;
    }));
  }

  SECTION("click-to-sort sorts numeric/unit/currency columns and >=6 row tables expose progressive row filter") {
    const md::Document doc = md::parse("| Service | Cost | Latency | Memory |\n"
                                       "| :--- | ---: | ---: | ---: |\n"
                                       "| Vulkan Render | $11.09 | 1.4ms | 2.4MB |\n"
                                       "| Cache Layer | $2.50 | 500us | 512KB |\n"
                                       "| Vulkan Atlas | $8.20 | 0.9ms | 18.4MB |\n"
                                       "| AST Parser | $0.80 | 200us | 17.6k |\n"
                                       "| SQLite WAL | $4.10 | 2.1ms | 1.2MB |\n"
                                       "| Bridge Sync | $19.99 | 1.8ms | 4.0MB |\n");

    const md::DocLayout def = md::layout_markdown(doc, style, 620.0F, measurer, cache);
    REQUIRE(std::ranges::any_of(def.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_table_filter && a.label == "Filter";
    }));

    // Ascending numeric sort on Cost ($0.80 < $2.50 < $4.10 < $8.20 < $11.09 < $19.99).
    md::BlockUiState asc_state{.sort_col = 1, .sort_dir = 1};
    md::LayoutOptions asc_opt{.block_ui_state = [&asc_state](std::size_t) { return &asc_state; }};
    const md::DocLayout asc = md::layout_markdown(doc, style, 620.0F, measurer, cache, asc_opt);
    const std::string& asc_plain = asc.blocks[0]->plain;
    REQUIRE(asc_plain.find("$0.80") < asc_plain.find("$2.50"));
    REQUIRE(asc_plain.find("$2.50") < asc_plain.find("$11.09"));
    REQUIRE(asc_plain.find("$11.09") < asc_plain.find("$19.99"));
    REQUIRE(std::ranges::any_of(asc.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::chevron_up;
    }));

    // Descending numeric sort on Latency (2.1ms > 1.8ms > 1.4ms > 0.9ms > 500us > 200us).
    md::BlockUiState desc_state{.sort_col = 2, .sort_dir = -1};
    md::LayoutOptions desc_opt{.block_ui_state = [&desc_state](std::size_t) { return &desc_state; }};
    const md::DocLayout desc = md::layout_markdown(doc, style, 620.0F, measurer, cache, desc_opt);
    const std::string& desc_plain = desc.blocks[0]->plain;
    REQUIRE(desc_plain.find("2.1ms") < desc_plain.find("1.4ms"));
    REQUIRE(desc_plain.find("1.4ms") < desc_plain.find("500us"));
    REQUIRE(desc_plain.find("500us") < desc_plain.find("200us"));
    REQUIRE(std::ranges::any_of(desc.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::chevron_down;
    }));

    // Progressive row filter narrows visible rows and reports exact match ratio.
    md::BlockUiState filt_state{.filter_open = true, .filter_query = "vulkan"};
    md::LayoutOptions filt_opt{.block_ui_state = [&filt_state](std::size_t) { return &filt_state; }};
    const md::DocLayout filt = md::layout_markdown(doc, style, 620.0F, measurer, cache, filt_opt);
    REQUIRE(filt.blocks[0]->table_filter_rect.w > 0.0F);
    REQUIRE(filt.blocks[0]->table_filter_count == "2 / 6");
    REQUIRE(filt.blocks[0]->plain.contains("Vulkan Render"));
    REQUIRE(filt.blocks[0]->plain.contains("Vulkan Atlas"));
    REQUIRE_FALSE(filt.blocks[0]->plain.contains("SQLite WAL"));

    // Unmatched query renders empty state without crashing.
    md::BlockUiState none_state{.filter_open = true, .filter_query = "nonexistent-module"};
    md::LayoutOptions none_opt{.block_ui_state = [&none_state](std::size_t) { return &none_state; }};
    const md::DocLayout none = md::layout_markdown(doc, style, 620.0F, measurer, cache, none_opt);
    REQUIRE(none.blocks[0]->table_filter_count == "0 / 6");
    REQUIRE(
        std::ranges::any_of(none.blocks[0]->runs, [](const md::LaidRun& r) { return r.text == "No matching rows"; }));
  }

  SECTION("CJK table column width regression protects short CJK columns from 1-char orphan starvation") {
    const md::Document doc = md::parse(
        "| 模块 | 状态 | 详细说明 |\n"
        "| :--- | :--- | :--- |\n"
        "| 增量解析 | 已验证 | 复用未变动前缀 AST 块并在流式到达每个 UTF-8 边界时保持与全量解析完全一致的输出 |\n"
        "| 布局缓存 | 进行中 | 通过块内容哈希与交互状态哈希隔离 BlockLayoutCache 键值，避免滚动与切换标签重复排版 |\n"
        "| 渲染管线 | 待确认 | 单次实例化绘制圆角面板、斜线柱状图、圆弧环图与微进度条，保持 112 字节实例对齐 |\n"
        "| 词法高亮 | 已完成 | 支持多语言无损分词并自动提取文件路径标签与差异统计计数，无需额外边框线框 |\n");

    const md::DocLayout laid = md::layout_markdown(doc, style, 480.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const md::LaidBlock& blk = *laid.blocks[0];

    // Locate sort_table_col header hitboxes to inspect resolved column widths directly.
    std::array<float, 3> col_widths{};
    for (const md::LaidAction& act : blk.actions) {
      if (act.kind == md::LaidAction::Kind::sort_table_col && act.aux_index < 3U) {
        col_widths[act.aux_index] = act.rect.w;
      }
    }
    // 4 CJK chars at cell_pt (~13.16pt) need ~53px + column padding; must never starve to 1-char (~28-36px) width!
    REQUIRE(col_widths[0] >= 60.0F);
    REQUIRE(col_widths[1] >= 60.0F);
    REQUIRE(col_widths[2] > col_widths[0]);

    // Every short 4-char CJK cell in column 0 stays intact on a single line (no 1-char vertical orphan splits).
    for (const std::string_view label : {"增量解析", "布局缓存", "渲染管线", "词法高亮"}) {
      REQUIRE(std::ranges::any_of(blk.runs, [label](const md::LaidRun& r) { return r.text == label; }));
    }
    for (const std::string_view status : {"已验证", "进行中", "待确认", "已完成"}) {
      REQUIRE(std::ranges::any_of(blk.runs, [status](const md::LaidRun& r) { return r.text == status; }));
    }
  }
}

TEST_CASE(
    "Markdown layout renders task progress, details disclosures, code pills/diffs/shimmer, footnotes, and file links",
    "[unit][desktop-core][markdown][layout]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  md::BlockLayoutCache cache{64U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION("interactive task list emits progress strip for >=2 items and task_toggle_mask toggles completion") {
    const md::Document single_doc = md::parse("- [x] Lone task\n");
    const md::DocLayout single_laid = md::layout_markdown(single_doc, style, 480.0F, measurer, cache);
    REQUIRE(std::ranges::none_of(single_laid.blocks[0]->runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::marker && r.text.contains("/");
    }));

    const md::Document doc = md::parse("- [x] Register iui_ast\n"
                                       "- [x] Wire upsert_message\n"
                                       "- [ ] Verify dark theme\n"
                                       "- [ ] Tag release\n");

    const md::DocLayout def = md::layout_markdown(doc, style, 480.0F, measurer, cache);
    const md::LaidBlock& b0 = *def.blocks[0];
    REQUIRE(std::ranges::any_of(b0.runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::marker && r.text == "2 / 4 · 50%";
    }));
    REQUIRE(std::ranges::count_if(b0.actions, [](const md::LaidAction& a) {
              return a.kind == md::LaidAction::Kind::toggle_task_item;
            }) == 4);
    REQUIRE(std::ranges::count_if(b0.decor, [](const md::LaidDecor& d) {
              return d.kind == md::LaidDecor::Kind::checkbox && d.checked;
            }) == 2);

    // Toggle unchecked item 2 -> 3 / 4 · 75%.
    md::BlockUiState toggle_one{.task_toggle_mask = (1ULL << 2U)};
    md::LayoutOptions opt1{.block_ui_state = [&toggle_one](std::size_t) { return &toggle_one; }};
    const md::DocLayout l1 = md::layout_markdown(doc, style, 480.0F, measurer, cache, opt1);
    REQUIRE(std::ranges::any_of(l1.blocks[0]->runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::marker && r.text == "3 / 4 · 75%";
    }));
    REQUIRE(std::ranges::count_if(l1.blocks[0]->decor, [](const md::LaidDecor& d) {
              return d.kind == md::LaidDecor::Kind::checkbox && d.checked;
            }) == 3);

    // Toggle both unchecked items -> 4 / 4 · 100%, and toggling item 0 unchecks it -> 1 / 4 · 25%.
    md::BlockUiState toggle_all{.task_toggle_mask = (1ULL << 2U) | (1ULL << 3U)};
    md::LayoutOptions opt_all{.block_ui_state = [&toggle_all](std::size_t) { return &toggle_all; }};
    const md::DocLayout l_all = md::layout_markdown(doc, style, 480.0F, measurer, cache, opt_all);
    REQUIRE(std::ranges::any_of(l_all.blocks[0]->runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::marker && r.text == "4 / 4 · 100%";
    }));

    md::BlockUiState uncheck_first{.task_toggle_mask = 1ULL};
    md::LayoutOptions opt_uncheck{.block_ui_state = [&uncheck_first](std::size_t) { return &uncheck_first; }};
    const md::DocLayout l_uncheck = md::layout_markdown(doc, style, 480.0F, measurer, cache, opt_uncheck);
    REQUIRE(std::ranges::any_of(l_uncheck.blocks[0]->runs, [](const md::LaidRun& r) {
      return r.role == md::RunRole::marker && r.text == "1 / 4 · 25%";
    }));
  }

  SECTION("details disclosure honors open/closed state and forces open with shimmer while streaming unclosed") {
    const md::Document collapsed_doc = md::parse("<details>\n"
                                                 "<summary>Diagnostic Trace</summary>\n\n"
                                                 "Hidden diagnostic detail.\n"
                                                 "</details>\n");
    const md::DocLayout c_closed = md::layout_markdown(collapsed_doc, style, 520.0F, measurer, cache);
    REQUIRE(std::ranges::any_of(c_closed.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::chevron_right;
    }));
    REQUIRE(std::ranges::any_of(c_closed.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_details && a.label == "Diagnostic Trace";
    }));
    REQUIRE_FALSE(c_closed.blocks[0]->plain.contains("Hidden diagnostic detail."));

    md::BlockUiState exp_state{.expanded = true};
    md::LayoutOptions exp_opt{.block_ui_state = [&exp_state](std::size_t) { return &exp_state; }};
    const md::DocLayout c_open = md::layout_markdown(collapsed_doc, style, 520.0F, measurer, cache, exp_opt);
    REQUIRE(std::ranges::any_of(c_open.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::chevron_down;
    }));
    REQUIRE(c_open.blocks[0]->plain.contains("Hidden diagnostic detail."));
    REQUIRE(c_open.height > c_closed.height);

    // `<details open>` starts open by default and collapses when toggled.
    const md::Document open_doc = md::parse("<details open>\n<summary>Expanded</summary>\n\nBody text\n</details>\n");
    const md::DocLayout o_def = md::layout_markdown(open_doc, style, 520.0F, measurer, cache);
    REQUIRE(o_def.blocks[0]->plain.contains("Body text"));
    const md::DocLayout o_toggled = md::layout_markdown(open_doc, style, 520.0F, measurer, cache, exp_opt);
    REQUIRE_FALSE(o_toggled.blocks[0]->plain.contains("Body text"));

    // Unclosed streaming <details> stays open with inset shimmer and no toggle action.
    const md::Document stream_doc =
        md::parse("<details>\n<summary>Live Output</summary>\n\nStreaming log line", {.streaming = true});
    const md::DocLayout s_laid = md::layout_markdown(stream_doc, style, 520.0F, measurer, cache);
    REQUIRE(s_laid.blocks[0]->plain.contains("Streaming log line"));
    REQUIRE(std::ranges::none_of(s_laid.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_details;
    }));
    REQUIRE(std::ranges::any_of(s_laid.blocks[0]->decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::math_shimmer && d.rect.y > 0.0F && d.rect.x > 0.0F;
    }));
  }

  SECTION("code blocks emit clickable file-path pill, automatic diff +N/-M stats, and inset streaming shimmer") {
    const md::Document diff_doc = md::parse("```diff title=\"apps/desktop-vk/shaders/ui.frag:182-194\"\n"
                                            "--- a/ui.frag\n"
                                            "+++ b/ui.frag\n"
                                            "- vec4 hatch = mix(a, b, 0.5);\n"
                                            "- out_color = hatch;\n"
                                            "+ float phase = fract(x);\n"
                                            "+ float aa = max(fwidth(phase), 0.02);\n"
                                            "+ out_color = mix(b, a, aa);\n"
                                            "```\n");
    const md::DocLayout diff_laid = md::layout_markdown(diff_doc, style, 620.0F, measurer, cache);
    const md::LaidBlock& dblk = *diff_laid.blocks[0];
    REQUIRE(std::ranges::any_of(dblk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::file_code;
    }));
    REQUIRE(std::ranges::any_of(dblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_open_file && a.payload == "apps/desktop-vk/shaders/ui.frag" &&
             a.label == "apps/desktop-vk/shaders/ui.frag:182-194";
    }));
    REQUIRE(std::ranges::any_of(dblk.runs,
                                [](const md::LaidRun& r) { return r.role == md::RunRole::marker && r.text == "+3"; }));
    REQUIRE(std::ranges::any_of(dblk.runs,
                                [](const md::LaidRun& r) { return r.role == md::RunRole::marker && r.text == "-2"; }));

    // Inset streaming shimmer bar (y > 0, strictly below metadata row) on unclosed ui:* and mermaid code fences.
    for (const std::string_view stream_fence :
         {"```ui:metrics\n{\"items\":[{\"label\":\"FPS\"", "```mermaid\nflowchart LR\n  A --> B"}) {
      const md::Document sdoc = md::parse(stream_fence, {.streaming = true});
      const md::DocLayout slaid = md::layout_markdown(sdoc, style, 520.0F, measurer, cache);
      const md::LaidBlock& sblk = *slaid.blocks[0];
      REQUIRE(sblk.is_streaming_code);
      const auto meta_it =
          std::ranges::find_if(sblk.runs, [](const md::LaidRun& r) { return r.role == md::RunRole::marker; });
      const auto shim_it = std::ranges::find_if(sblk.decor, [](const md::LaidDecor& d) {
        return d.kind == md::LaidDecor::Kind::math_shimmer;
      });
      REQUIRE(meta_it != sblk.runs.end());
      REQUIRE(shim_it != sblk.decor.end());
      REQUIRE(shim_it->rect.y > 0.0F);
      REQUIRE(shim_it->rect.y >= meta_it->box.y + meta_it->box.h);
      REQUIRE(shim_it->rect.x > 0.0F);
      REQUIRE(shim_it->rect.x + shim_it->rect.w < 520.0F);
    }
  }

  SECTION("footnote hover preview populates jump_footnote::label and relative links emit iui_open_file") {
    const md::Document doc =
        md::parse("Read [ARCHITECTURE.md](docs/ARCHITECTURE.md#L12), [Makefile](Makefile), "
                  "[escape](../secret.txt), and [site](https://oran.dev)[^1].\n\n"
                  "[^1]: Zero-overhead SDF pipeline validated across Light and Dark.\n");

    const md::DocLayout laid = md::layout_markdown(doc, style, 620.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 2U);
    const md::LaidBlock& pblk = *laid.blocks[0];

    REQUIRE(std::ranges::any_of(pblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::jump_footnote && a.payload == "1" &&
             a.label == "Zero-overhead SDF pipeline validated across Light and Dark.";
    }));
    REQUIRE(std::ranges::any_of(pblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_open_file && a.payload == "docs/ARCHITECTURE.md";
    }));
    REQUIRE(std::ranges::any_of(pblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_open_file && a.payload == "Makefile";
    }));
    REQUIRE(std::ranges::any_of(pblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::open_url && a.payload == "https://oran.dev";
    }));
    // Parent-traversal relative path must NOT emit iui_open_file.
    REQUIRE(std::ranges::none_of(pblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_open_file && a.payload.contains("secret.txt");
    }));
  }
}

TEST_CASE(
    "Markdown layout dispatches explicit ui:* blocks, recursive ui:tabs, Source toggle, shimmer, and state_hash cache",
    "[unit][desktop-core][markdown][layout][iui]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  md::BlockLayoutCache cache{64U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION("explicit ui:* dispatch renders native scenes, maps action kinds, toggles Source, and falls back on invalid "
          "JSON") {
    const md::Document metrics_doc =
        md::parse("```ui:metrics\n"
                  "{\"items\":[{\"label\":\"Frame p95\",\"value\":\"1.4 "
                  "ms\",\"delta\":\"-38%\",\"trend\":\"good\",\"sparkline\":[2.4,1.9,1.4]}]}\n"
                  "```\n");

    const md::DocLayout view = md::layout_markdown(metrics_doc, style, 600.0F, measurer, cache);
    const md::LaidBlock& vblk = *view.blocks[0];
    REQUIRE(std::ranges::any_of(vblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_iui_source && a.hover_only && a.label == "Source";
    }));
    REQUIRE(std::ranges::any_of(vblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::hover_tooltip && a.payload.contains("Frame p95");
    }));
    REQUIRE(std::ranges::any_of(vblk.runs, [](const md::LaidRun& r) { return r.text == "1.4 ms"; }));

    // Toggling Source via BlockUiState::expanded renders syntax-highlighted JSON with a View toggle button.
    md::BlockUiState src_state{.expanded = true};
    md::LayoutOptions src_opt{.block_ui_state = [&src_state](std::size_t) { return &src_state; }};
    const md::DocLayout src_view = md::layout_markdown(metrics_doc, style, 600.0F, measurer, cache, src_opt);
    const md::LaidBlock& sblk = *src_view.blocks[0];
    REQUIRE(std::ranges::any_of(sblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_iui_source && a.label == "View";
    }));
    REQUIRE(std::ranges::any_of(sblk.runs, [](const md::LaidRun& r) { return r.role == md::RunRole::code_token; }));

    // ui:actions maps all 5 action kinds into typed LaidAction variants.
    const md::Document act_doc = md::parse("```ui:actions\n"
                                           "{\"items\":["
                                           "{\"label\":\"Send\",\"kind\":\"send\",\"value\":\"go\",\"primary\":true},"
                                           "{\"label\":\"Prefill\",\"kind\":\"prefill\",\"value\":\"draft\"},"
                                           "{\"label\":\"File\",\"kind\":\"open_file\",\"value\":\"README.md\"},"
                                           "{\"label\":\"Copy\",\"kind\":\"copy\",\"value\":\"cmd\"},"
                                           "{\"label\":\"URL\",\"kind\":\"open_url\",\"value\":\"https://oran.dev\"}"
                                           "]}\n"
                                           "```\n");
    const md::DocLayout act_view = md::layout_markdown(act_doc, style, 600.0F, measurer, cache);
    const auto& acts = act_view.blocks[0]->actions;
    REQUIRE(std::ranges::any_of(acts, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_send_prompt && a.primary && a.payload == "go";
    }));
    REQUIRE(std::ranges::any_of(acts, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_prefill_prompt && a.payload == "draft";
    }));
    REQUIRE(std::ranges::any_of(acts, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_open_file && a.payload == "README.md";
    }));
    REQUIRE(std::ranges::any_of(acts, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_copy_text && a.payload == "cmd";
    }));
    REQUIRE(std::ranges::any_of(acts, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::open_url && a.payload == "https://oran.dev";
    }));

    // Invalid ui:metrics JSON safely degrades to a plain code block without toggle_iui_source.
    const md::Document bad_doc = md::parse("```ui:metrics\n{bad json\n```\n");
    const md::DocLayout bad_laid = md::layout_markdown(bad_doc, style, 600.0F, measurer, cache);
    REQUIRE(std::ranges::none_of(bad_laid.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::toggle_iui_source;
    }));
  }

  SECTION("ui:tabs switches recursively laid-out nested Markdown content via BlockUiState::active_tab") {
    const md::Document tabs_doc = md::parse("````ui:tabs\n"
                                            "--- C++26 Core | Zero GPU\n"
                                            "Core tab intro.\n\n"
                                            "```cpp\n"
                                            "int tab_zero = 1;\n"
                                            "```\n"
                                            "--- SQLite WAL | Incremental\n"
                                            "| Operation | Latency |\n"
                                            "| :--- | ---: |\n"
                                            "| Upsert | 0.19ms |\n"
                                            "````\n");

    const md::DocLayout tab0 = md::layout_markdown(tabs_doc, style, 620.0F, measurer, cache);
    const md::LaidBlock& b0 = *tab0.blocks[0];
    REQUIRE(b0.active_tab == 0U);
    REQUIRE(b0.active_tab_rect.w > 0.0F);
    REQUIRE(std::ranges::count_if(b0.actions, [](const md::LaidAction& a) {
              return a.kind == md::LaidAction::Kind::select_tab;
            }) == 2);
    REQUIRE(b0.plain.contains("Core tab intro."));
    REQUIRE(b0.plain.contains("int tab_zero = 1;"));
    REQUIRE_FALSE(b0.plain.contains("Upsert"));

    md::BlockUiState tab1_state{.active_tab = 1U};
    md::LayoutOptions tab1_opt{.block_ui_state = [&tab1_state](std::size_t) { return &tab1_state; }};
    const md::DocLayout tab1 = md::layout_markdown(tabs_doc, style, 620.0F, measurer, cache, tab1_opt);
    const md::LaidBlock& b1 = *tab1.blocks[0];
    REQUIRE(b1.active_tab == 1U);
    REQUIRE(b1.active_tab_rect.x > b0.active_tab_rect.x);
    REQUIRE(b1.plain.contains("Upsert\t0.19ms"));
    REQUIRE_FALSE(b1.plain.contains("int tab_zero = 1;"));

    // Out-of-bounds active_tab clamps safely to the last valid tab.
    md::BlockUiState oob_state{.active_tab = 99U};
    md::LayoutOptions oob_opt{.block_ui_state = [&oob_state](std::size_t) { return &oob_state; }};
    const md::DocLayout oob = md::layout_markdown(tabs_doc, style, 620.0F, measurer, cache, oob_opt);
    REQUIRE(oob.blocks[0]->active_tab == 1U);
    REQUIRE(oob.blocks[0]->plain.contains("Upsert\t0.19ms"));
  }

  SECTION("unclosed streaming ui:* fence emits shimmer placeholder with extracted streaming hints") {
    const md::Document stream_doc =
        md::parse("```ui:metrics\n"
                  "{\"items\":[{\"label\":\"Frame Time\",\"value\":\"1.4ms\"},{\"label\":\"Cache Hit\"",
                  {.streaming = true});
    const md::DocLayout laid = md::layout_markdown(stream_doc, style, 560.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const md::LaidBlock& blk = *laid.blocks[0];
    REQUIRE(blk.is_streaming_code);
    REQUIRE(std::ranges::any_of(blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::math_shimmer && d.rect.y > 0.0F;
    }));
    REQUIRE(std::ranges::any_of(blk.runs, [](const md::LaidRun& r) { return r.text == "Metrics · streaming…"; }));
    REQUIRE(std::ranges::any_of(blk.runs, [](const md::LaidRun& r) { return r.text == "Frame Time"; }));
    REQUIRE(std::ranges::any_of(blk.runs, [](const md::LaidRun& r) { return r.text == "Cache Hit"; }));
  }

  SECTION("BlockLayoutCache::Key::state_hash separates cache entries cleanly across differing BlockUiState values") {
    // Direct Key separation check.
    md::BlockLayoutCache direct_cache{16U};
    const md::BlockLayoutCache::Key k1{.block_h1 = 10U,
                                       .block_h2 = 20U,
                                       .style_hash = 30U,
                                       .state_hash = 100U,
                                       .width_half_px = 1200U};
    const md::BlockLayoutCache::Key k2{.block_h1 = 10U,
                                       .block_h2 = 20U,
                                       .style_hash = 30U,
                                       .state_hash = 200U,
                                       .width_half_px = 1200U};
    REQUIRE(k1 != k2);
    auto b1 = std::make_shared<md::LaidBlock>();
    b1->plain = "state-1";
    auto b2 = std::make_shared<md::LaidBlock>();
    b2->plain = "state-2";
    direct_cache.insert(k1, b1);
    direct_cache.insert(k2, b2);
    REQUIRE(direct_cache.find(k1)->plain == "state-1");
    REQUIRE(direct_cache.find(k2)->plain == "state-2");

    // End-to-end document cache isolation across 4 interactive block kinds.
    const md::Document doc = md::parse("| A | B |\n"
                                       "| :--- | ---: |\n"
                                       "| x | 2 |\n"
                                       "| y | 1 |\n"
                                       "| z | 3 |\n\n"
                                       "- [x] First\n"
                                       "- [ ] Second\n\n"
                                       "<details>\n"
                                       "<summary>More</summary>\n\n"
                                       "Body\n"
                                       "</details>\n\n"
                                       "```ui:tabs\n"
                                       "--- One\nAlpha\n"
                                       "--- Two\nBeta\n"
                                       "```\n");

    md::BlockLayoutCache doc_cache{64U};
    std::array<md::BlockUiState, 4> states{};
    md::LayoutOptions opts{
        .block_ui_state = [&states](std::size_t idx) -> const md::BlockUiState* {
          return idx < states.size() ? &states[idx] : nullptr;
        },
    };

    const md::DocLayout l0 = md::layout_markdown(doc, style, 560.0F, measurer, doc_cache, opts);
    REQUIRE(l0.blocks.size() == 4U);
    REQUIRE(doc_cache.miss_count() == 4U);
    REQUIRE(doc_cache.hit_count() == 0U);

    // Mutate only tabs active_tab -> 3 hits on unchanged blocks + 1 miss on tabs block.
    states[3].active_tab = 1U;
    const md::DocLayout l1 = md::layout_markdown(doc, style, 560.0F, measurer, doc_cache, opts);
    REQUIRE(doc_cache.hit_count() == 3U);
    REQUIRE(doc_cache.miss_count() == 5U);
    REQUIRE(l1.blocks[0].get() == l0.blocks[0].get());
    REQUIRE(l1.blocks[3].get() != l0.blocks[3].get());

    // Mutate only task_toggle_mask -> 3 hits + 1 miss on list block.
    states[1].task_toggle_mask = (1ULL << 1U);
    const md::DocLayout l2 = md::layout_markdown(doc, style, 560.0F, measurer, doc_cache, opts);
    REQUIRE(doc_cache.hit_count() == 6U);
    REQUIRE(doc_cache.miss_count() == 6U);
    REQUIRE(l2.blocks[1].get() != l0.blocks[1].get());

    // Mutate only table sort_col/sort_dir -> 3 hits + 1 miss on table block.
    states[0].sort_col = 1;
    states[0].sort_dir = 1;
    const md::DocLayout l3 = md::layout_markdown(doc, style, 560.0F, measurer, doc_cache, opts);
    REQUIRE(doc_cache.hit_count() == 9U);
    REQUIRE(doc_cache.miss_count() == 7U);
    REQUIRE(l3.blocks[0].get() != l0.blocks[0].get());

    // Mutate only details expanded -> 3 hits + 1 miss on details block.
    states[2].expanded = true;
    const md::DocLayout l4 = md::layout_markdown(doc, style, 560.0F, measurer, doc_cache, opts);
    REQUIRE(doc_cache.hit_count() == 12U);
    REQUIRE(doc_cache.miss_count() == 8U);
    REQUIRE(l4.blocks[2].get() != l0.blocks[2].get());

    // Restoring default state hits all 4 original cached entries with zero new misses!
    states = {};
    const md::DocLayout l5 = md::layout_markdown(doc, style, 560.0F, measurer, doc_cache, opts);
    REQUIRE(doc_cache.hit_count() == 16U);
    REQUIRE(doc_cache.miss_count() == 8U);
    for (std::size_t i = 0U; i < 4U; ++i) {
      REQUIRE(l5.blocks[i].get() == l0.blocks[i].get());
    }
  }
}

TEST_CASE("Combinatorial MascotAppearance serialization, dynamic spread, soft-wrap navigation, and prefs round-trip",
          "[unit][desktop-core][mascots]") {
  using namespace orangutan::vkui;

  SECTION("MascotAppearance format/parse round-trip across new owl/star silhouettes, palettes, accessories, behaviors") {
    const MascotAppearance a{
        .shape = CompanionId::owl,
        .palette = MascotPalette::sky,
        .accessory = MascotAccessory::glasses,
        .behavior = MascotBehavior::curious,
    };
    const std::string spec = format_appearance_spec(a);
    REQUIRE(spec == "owl:sky:glasses:curious");
    REQUIRE(parse_appearance_spec(spec) == a);

    const MascotAppearance b{
        .shape = CompanionId::star,
        .palette = MascotPalette::violet,
        .accessory = MascotAccessory::crown,
        .behavior = MascotBehavior::playful,
    };
    REQUIRE(parse_appearance_spec(format_appearance_spec(b)) == b);
    REQUIRE(parse_appearance_spec("malformed", MascotAppearance::lead_default()) == MascotAppearance::lead_default());
  }

  SECTION("appearance_for_dynamic_name honors explicit traits and spreads distinct omitted traits") {
    const MascotAppearance explicit_app =
        appearance_for_dynamic_name("shader-auditor", "owl", "sky", "glasses", "curious");
    REQUIRE(explicit_app.shape == CompanionId::owl);
    REQUIRE(explicit_app.palette == MascotPalette::sky);
    REQUIRE(explicit_app.accessory == MascotAccessory::glasses);
    REQUIRE(explicit_app.behavior == MascotBehavior::curious);

    const MascotAppearance auto_a = appearance_for_dynamic_name("protocol-historian");
    const MascotAppearance auto_b = appearance_for_dynamic_name("memory-profiler");
    const MascotAppearance auto_c = appearance_for_dynamic_name("shader-validator");
    REQUIRE(auto_a == appearance_for_dynamic_name("protocol-historian"));
    REQUIRE((auto_a != auto_b || auto_b != auto_c || auto_a != auto_c));
  }

  SECTION("TextEditor move_up/move_down traverses soft-wrapped visual lines when wrap cache is populated") {
    TextEditor ed(false);
    ed.set_text("alpha beta gamma delta");
    std::vector<orangutan::vkui::WrappedLine> lines{
        orangutan::vkui::WrappedLine{.text = "alpha beta ", .byte_start = 0U, .byte_end = 11U, .width = 80.0F},
        orangutan::vkui::WrappedLine{.text = "gamma ", .byte_start = 11U, .byte_end = 17U, .width = 50.0F},
        orangutan::vkui::WrappedLine{.text = "delta", .byte_start = 17U, .byte_end = 22U, .width = 40.0F},
    };
    static_cast<void>(ed.store_wrap_cache(false, 90.0F, 14.0F, 1.0F, std::move(lines)));

    ed.set_cursor(2U);  // "al|pha beta "
    ed.move_down(false);
    REQUIRE(ed.cursor() == 13U);  // "ga|mma "
    ed.move_down(false);
    REQUIRE(ed.cursor() == 19U);  // "de|lta"
    ed.move_up(false);
    REQUIRE(ed.cursor() == 13U);
    ed.move_up(false);
    REQUIRE(ed.cursor() == 2U);
  }

  SECTION("DesktopPreferences serializes window geometry, splitters, and last view/conversation") {
    DesktopPreferences p{};
    p.window_width = 1520U;
    p.window_height = 940U;
    p.window_maximized = true;
    p.last_view = "agents";
    p.last_conversation_id = "conv-123";
    p.tasks_split_ratio = 0.42F;
    p.agents_left_width = 276.0F;
    p.memory_left_width = 288.0F;
    p.files_tree_width = 304.0F;

    const std::string json = serialize_preferences(p);
    const DesktopPreferences parsed = parse_preferences(json);
    REQUIRE(parsed.window_width == 1520U);
    REQUIRE(parsed.window_height == 940U);
    REQUIRE(parsed.window_maximized);
    REQUIRE(parsed.last_view == "agents");
    REQUIRE(parsed.last_conversation_id == "conv-123");
    REQUIRE(parsed.tasks_split_ratio == Catch::Approx(0.42F));
    REQUIRE(parsed.agents_left_width == Catch::Approx(276.0F));
    REQUIRE(parsed.memory_left_width == Catch::Approx(288.0F));
    REQUIRE(parsed.files_tree_width == Catch::Approx(304.0F));
  }

  SECTION("project_team_to_parallel_run emits planning phase with combinatorial members before tasks arrive") {
    const std::vector<TeamMemberProjection> members{TeamMemberProjection{
        .name = "shader-owl",
        .role = "Shader Auditor",
        .avatar = "owl",
        .color = "sky",
        .accessory = "glasses",
        .behavior = "curious",
        .instructions = "Audit SDF math",
        .tools = {"FileRead"},
    }};
    const std::vector<TeamTaskProjection> tasks{};
    const ParallelRunView run =
        project_team_to_parallel_run("team-plan", "Audit renderer shaders", false, tasks, 0U, 0U, 0.0F, members);
    REQUIRE(run.phase == "planning");
    REQUIRE(run.branches.empty());
    REQUIRE(run.members.size() == 1U);
    REQUIRE(run.members[0].name == "shader-owl");
    REQUIRE(run.members[0].role == "Shader Auditor");
    REQUIRE(run.members[0].appearance.shape == CompanionId::owl);
    REQUIRE(run.members[0].appearance.palette == MascotPalette::sky);
    REQUIRE(run.members[0].appearance.accessory == MascotAccessory::glasses);
    REQUIRE(run.members[0].appearance.behavior == MascotBehavior::curious);
  }
}

TEST_CASE("UTF-8 codec validates RFC 3629 sequences and round-trips", "[desktop][utf8]") {
  using orangutan::vkui::append_utf8_codepoint;
  using orangutan::vkui::decode_utf8_codepoint;

  SECTION("valid 1- to 4-byte codepoints round-trip") {
    const std::array<char32_t, 5> cps{U'A', U'\u00E9', U'\u4E2D', U'\U0001F600', U'\U0010FFFF'};
    std::string encoded;
    for (const char32_t cp : cps) {
      append_utf8_codepoint(encoded, cp);
    }
    std::size_t pos = 0U;
    for (const char32_t expected : cps) {
      const auto [cp, len] = decode_utf8_codepoint(encoded, pos);
      REQUIRE(cp == expected);
      REQUIRE(len > 0U);
      pos += len;
    }
    REQUIRE(pos == encoded.size());
  }

  SECTION("truncated lead byte does not swallow following ASCII or newline") {
    for (const std::string_view sample :
         {std::string_view{"\xC3\n", 2U}, std::string_view{"\xE4\xB8\n", 3U}, std::string_view{"\xF0\x9F\x98\n", 4U}}) {
      const auto first = decode_utf8_codepoint(sample, 0U);
      REQUIRE(first.cp == U'\uFFFD');
      REQUIRE(first.len == 1U);
      const auto last = decode_utf8_codepoint(sample, sample.size() - 1U);
      REQUIRE(last.cp == U'\n');
      REQUIRE(last.len == 1U);
    }
  }

  SECTION("overlongs, surrogates, >0x10FFFF, and lone continuations reject 1 byte as U+FFFD") {
    const std::array<std::string_view, 7> invalid{
        std::string_view{"\x80", 1U},              // lone continuation
        std::string_view{"\xC0\xAF", 2U},          // 2-byte overlong '/'
        std::string_view{"\xE0\x80\xAF", 3U},      // 3-byte overlong '/'
        std::string_view{"\xF0\x80\x80\xAF", 4U},  // 4-byte overlong '/'
        std::string_view{"\xED\xA0\x80", 3U},      // UTF-16 high surrogate U+D800
        std::string_view{"\xED\xBF\xBF", 3U},      // UTF-16 low surrogate U+DFFF
        std::string_view{"\xF4\x90\x80\x80", 4U},  // U+110000 (> max Unicode)
    };
    for (const std::string_view bad : invalid) {
      const auto dec = decode_utf8_codepoint(bad, 0U);
      REQUIRE(dec.cp == U'\uFFFD');
      REQUIRE(dec.len == 1U);
    }
  }

  SECTION("append_utf8_codepoint maps surrogates and out-of-range scalars to U+FFFD") {
    std::string out;
    append_utf8_codepoint(out, 0xD800U);
    append_utf8_codepoint(out, 0x110000U);
    REQUIRE(out == "\xEF\xBF\xBD\xEF\xBF\xBD");
  }
}

TEST_CASE("TextEditor soft-wrap boundary, single-line undo hygiene, IME clear, and backspace coalescing",
          "[desktop][text_editor]") {
  SECTION("move_up and move_down cross non-space soft-wrap boundaries without trapping") {
    TextEditor ed(false);
    ed.set_text("abcdefghijkl");
    std::vector<orangutan::vkui::WrappedLine> lines{
        orangutan::vkui::WrappedLine{.text = "abcd", .byte_start = 0U, .byte_end = 4U, .width = 32.0F},
        orangutan::vkui::WrappedLine{.text = "efgh", .byte_start = 4U, .byte_end = 8U, .width = 32.0F},
        orangutan::vkui::WrappedLine{.text = "ijkl", .byte_start = 8U, .byte_end = 12U, .width = 32.0F},
    };
    static_cast<void>(ed.store_wrap_cache(false, 36.0F, 14.0F, 1.0F, std::move(lines)));

    // Cursor at byte 4 starts visual line 1 ("|efgh"), not end of line 0.
    ed.set_cursor(4U);
    ed.move_down(false);
    REQUIRE(ed.cursor() == 8U);  // line 2 start ("|ijkl")
    ed.move_up(false);
    REQUIRE(ed.cursor() == 4U);  // back to line 1 start
    ed.move_up(false);
    REQUIRE(ed.cursor() == 0U);  // line 0 start

    // Cursor at end-of-text (byte 12) moves cleanly up to line 1 without clamping/trapping.
    ed.set_cursor(12U);
    ed.move_up(false);
    REQUIRE(ed.cursor() >= 4U);
    REQUIRE(ed.cursor() <= 8U);
  }

  SECTION("set_single_line(true) strips newlines from undo/redo history") {
    TextEditor ed(false);
    ed.insert_text("line1");
    REQUIRE(ed.insert_newline());
    ed.insert_text("line2");
    ed.set_single_line(true);
    REQUIRE(ed.text().find('\n') == std::string_view::npos);
    while (ed.undo()) {
      REQUIRE(ed.text().find('\n') == std::string_view::npos);
    }
    while (ed.redo()) {
      REQUIRE(ed.text().find('\n') == std::string_view::npos);
    }
  }

  SECTION("clear_selection clears active IME composition") {
    TextEditor ed(true);
    ed.insert_text("hi");
    ed.set_composition("nihao");
    REQUIRE(ed.has_composition());
    ed.clear_selection();
    REQUIRE_FALSE(ed.has_composition());
  }

  SECTION("consecutive backspaces coalesce into a single undo step") {
    TextEditor ed(true);
    ed.set_text("hello");
    ed.set_cursor(5U);
    REQUIRE(ed.backspace());
    REQUIRE(ed.backspace());
    REQUIRE(ed.backspace());
    REQUIRE(ed.text() == "he");
    REQUIRE(ed.undo());
    REQUIRE(ed.text() == "hello");
  }
}

TEST_CASE("StreamRevealTracker::truncate_to resets frontier_end_time_", "[desktop][stream_reveal]") {
  orangutan::vkui::StreamRevealTracker tracker;
  tracker.observe_text("", true, false, false, 1.0F);
  tracker.observe_text("hello", true, false, false, 1.0F);
  tracker.observe_text("hello world from streaming", true, false, false, 1.01F);
  REQUIRE_FALSE(tracker.segments().empty());
  const float initial_end = tracker.segments().back().birth_end;
  REQUIRE(initial_end > 1.05F);

  // Shrinking observed text invokes truncate_to(5U), popping the tail segment and resetting frontier_end_time_.
  tracker.observe_text("hello", true, false, false, 1.02F);
  REQUIRE(tracker.known_bytes() == 5U);
  REQUIRE_FALSE(tracker.segments().empty());
  const float truncated_end = tracker.segments().back().birth_end;
  REQUIRE(truncated_end < initial_end);

  // Newly appended bytes should start right after the truncated frontier rather than waiting for the popped tail.
  tracker.observe_text("hello!", true, false, false, 1.02F);
  REQUIRE(tracker.known_bytes() == 6U);
  REQUIRE(tracker.segments().back().birth_start <= truncated_end + 1e-4F);
  REQUIRE(tracker.segments().back().birth_end < initial_end);
}

TEST_CASE("MotionStore dwell gap reset, NaN guards, clear(), and O(1) active tracking", "[desktop][motion]") {
  orangutan::vkui::MotionStore motion;
  constexpr std::uint64_t kDwellId = orangutan::vkui::widget_id("test.dwell");
  constexpr std::uint64_t kSpringId = orangutan::vkui::widget_id("test.spring");
  constexpr std::uint64_t kSmoothId = orangutan::vkui::widget_id("test.smooth");

  SECTION("dwell resets elapsed after >2 unqueried frames") {
    motion.begin_frame(0.10F);
    REQUIRE(motion.dwell(kDwellId, true, 0.30F) < 0.5F);
    // Skip 4 frames without querying kDwellId.
    for (int i = 0; i < 4; ++i) {
      motion.begin_frame(0.10F);
    }
    const float restarted = motion.dwell(kDwellId, true, 0.30F);
    REQUIRE(restarted < 0.5F);
  }

  SECTION("non-finite targets never poison state or lock has_active_motion") {
    motion.begin_frame(0.016F);
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    const float inf_val = std::numeric_limits<float>::infinity();
    REQUIRE(std::isfinite(motion.spring(kSpringId, nan_val)));
    REQUIRE(std::isfinite(motion.smooth(kSmoothId, inf_val)));
    REQUIRE_FALSE(motion.has_active_motion());
  }

  SECTION("O(1) has_active_motion tracks active and snapped springs and clear() wipes dwells") {
    motion.begin_frame(0.016F);
    static_cast<void>(motion.spring(kSpringId, 0.0F));
    REQUIRE_FALSE(motion.has_active_motion());

    motion.begin_frame(0.016F);
    static_cast<void>(motion.spring(kSpringId, 1.0F));
    REQUIRE(motion.has_active_motion());

    motion.snap_spring(kSpringId, 1.0F);
    motion.begin_frame(0.016F);
    static_cast<void>(motion.spring(kSpringId, 1.0F));
    REQUIRE_FALSE(motion.has_active_motion());

    static_cast<void>(motion.dwell(kDwellId, true, 0.25F));
    motion.clear();
    REQUIRE_FALSE(motion.has_active_motion());
    motion.begin_frame(0.016F);
    REQUIRE(motion.dwell(kDwellId, true, 0.25F) < 0.2F);
  }
}

TEST_CASE("ScrollState::scroll_by preserves bottom pin when content fits viewport", "[desktop][scroll]") {
  orangutan::vkui::ScrollState scroll{};
  scroll.pinned_to_bottom = true;
  scroll.set_bounds(120.0F, 400.0F);  // max_y == 0
  scroll.scroll_by(-40.0F);
  REQUIRE(scroll.pinned_to_bottom);

  scroll.set_bounds(900.0F, 400.0F);  // max_y == 500
  scroll.scroll_to_bottom(true);
  REQUIRE(scroll.pinned_to_bottom);
  scroll.scroll_by(-40.0F);
  REQUIRE_FALSE(scroll.pinned_to_bottom);
  scroll.scroll_by(80.0F);
  REQUIRE(scroll.pinned_to_bottom);
}

TEST_CASE("doc_text_util and scene_primitives contracts", "[desktop][foundation]") {
  using namespace orangutan::vkui;
  REQUIRE(trim_sv("  \t hello \r\n ") == "hello");
  REQUIRE(to_lower_ascii("CamelCase_123") == "camelcase_123");
  REQUIRE(iequals("Mermaid", "MERMAID"));
  REQUIRE_FALSE(iequals("Mermaid", "Mermaid2"));
  REQUIRE(istarts_with_ascii("FLOWCHART TD", "flowchart"));

  const Hash128 full = fnv1a_128("hello world");
  Hash128 inc{};
  inc = fnv1a_128_update(inc, "hello ");
  inc = fnv1a_128_update(inc, "world");
  REQUIRE(inc == full);

  const ScenePrimitive line = make_scene_line(10.0F, 20.0F, 40.0F, 50.0F, 2.0F, Color{1.0F, 0.0F, 0.0F, 1.0F});
  REQUIRE(line.kind == ScenePrimitiveKind::line);
  REQUIRE(line.rect.x + line.aux[0] == Catch::Approx(10.0F));
  REQUIRE(line.rect.y + line.aux[1] == Catch::Approx(20.0F));
  REQUIRE(line.rect.x + line.aux[2] == Catch::Approx(40.0F));
  REQUIRE(line.rect.y + line.aux[3] == Catch::Approx(50.0F));

  const ScenePrimitive arc = make_scene_arc(50.0F, 60.0F, 20.0F, 0.25F, 1.5F, 3.0F, Color{0.0F, 1.0F, 0.0F, 1.0F});
  REQUIRE(arc.kind == ScenePrimitiveKind::arc);
  REQUIRE(arc.rect.center_x() == Catch::Approx(50.0F));
  REQUIRE(arc.rect.center_y() == Catch::Approx(60.0F));
  REQUIRE(arc.aux[0] == Catch::Approx(0.25F));
  REQUIRE(arc.aux[1] == Catch::Approx(1.5F));
}

TEST_CASE(
    "iui_ast handles uint64 > INT64_MAX, extreme floats, wide columns, UTF-8 hints, stacked_area, and record labels",
    "[unit][desktop-core][iui][ast]") {
  using namespace orangutan::vkui;

  SECTION("unsigned uint64 > INT64_MAX formats as unsigned and 1e300 floats stay bounded") {
    const iui::IuiBlock blk = iui::parse_iui("ui:metrics",
                                             R"({"items":[
          {"label":"MaxU64","value":18446744073709551615},
          {"label":"HugeFloat","value":1e300}
        ]})");
    REQUIRE(blk.valid());
    const auto* m = std::get_if<iui::MetricsBlock>(&blk.data);
    REQUIRE(m != nullptr);
    REQUIRE(m->items.size() == 2U);
    REQUIRE(m->items[0].value == "18446744073709551615");
    REQUIRE(m->items[1].value.size() <= 16U);
    REQUIRE(m->items[1].value.contains("e+300"));
    REQUIRE(iui::format_compact_number(1e300).size() <= 16U);
    REQUIRE(iui::format_compact_number(-50.0, "$") == "-$50");
  }

  SECTION("columns clamps huge unsigned and signed values without narrowing wraparound") {
    const iui::IuiBlock hi_u64 =
        iui::parse_iui("ui:cards", R"({"columns":18446744073709551615,"items":[{"title":"A"}]})");
    const iui::IuiBlock hi_wrap = iui::parse_iui("ui:cards", R"({"columns":4294967297,"items":[{"title":"A"}]})");
    const iui::IuiBlock lo_neg = iui::parse_iui("ui:cards", R"({"columns":-5000000000,"items":[{"title":"A"}]})");
    REQUIRE(std::get<iui::CardsBlock>(hi_u64.data).columns == 3);
    REQUIRE(std::get<iui::CardsBlock>(hi_wrap.data).columns == 3);
    REQUIRE(std::get<iui::CardsBlock>(lo_neg.data).columns == 1);
  }

  SECTION("extract_streaming_hints truncates CJK and emoji strictly on valid UTF-8 boundaries") {
    const std::string src =
        R"({"items":[{"label":"中文性能优化与渲染管线压力测试超长标题截断检查"},{"title":"🚀🔥✨🎯🚀🔥✨🎯🚀🔥✨🎯🚀🔥✨🎯"}]})";
    const auto hints = iui::extract_streaming_hints(src, 4U);
    REQUIRE(hints.size() == 2U);
    for (const std::string& h : hints) {
      REQUIRE_FALSE(h.empty());
      REQUIRE(h.size() <= 42U);
      std::size_t pos = 0U;
      while (pos < h.size()) {
        const auto [cp, len] = decode_utf8_codepoint(h, pos);
        REQUIRE(len > 0U);
        REQUIRE(cp != U'\uFFFD');
        pos += len;
      }
      REQUIRE(pos == h.size());
    }
  }

  SECTION("record-array shorthand replaces pre-existing labels and falls back cleanly when inline labels are omitted") {
    const iui::IuiBlock replaced = iui::parse_iui(
        "ui:chart",
        R"({"chart":"bar","labels":["StaleA","StaleB"],"data":[{"label":"RealA","value":10},{"label":"RealB","value":20}]})");
    const auto& cb_rep = std::get<iui::ChartBlock>(replaced.data);
    REQUIRE(cb_rep.labels == std::vector<std::string>{"RealA", "RealB"});
    REQUIRE(cb_rep.series.size() == 1U);
    REQUIRE(cb_rep.series[0].values == std::vector<double>{10.0, 20.0});

    const iui::IuiBlock fallback =
        iui::parse_iui("ui:chart", R"({"chart":"bar","labels":["TopA","TopB"],"data":[{"value":5},{"value":15}]})");
    const auto& cb_fb = std::get<iui::ChartBlock>(fallback.data);
    REQUIRE(cb_fb.labels == std::vector<std::string>{"TopA", "TopB"});
    REQUIRE(cb_fb.series[0].values == std::vector<double>{5.0, 15.0});
  }

  SECTION("stacked_area sets stacked=true by default and honors explicit stacked=false override") {
    const iui::IuiBlock sa = iui::parse_iui(
        "ui:chart",
        R"({"chart":"stacked_area","labels":["T0","T1"],"series":[{"name":"A","values":[10,20]},{"name":"B","values":[15,25]}]})");
    const auto& cb_sa = std::get<iui::ChartBlock>(sa.data);
    REQUIRE(cb_sa.chart_kind == iui::ChartKind::area);
    REQUIRE(cb_sa.stacked);

    const iui::IuiBlock sa_off = iui::parse_iui(
        "ui:chart",
        R"({"chart":"stacked_area","stacked":false,"labels":["T0","T1"],"series":[{"name":"A","values":[10,20]}]})");
    REQUIRE_FALSE(std::get<iui::ChartBlock>(sa_off.data).stacked);
  }
}

TEST_CASE("iui_layout guards empty blocks, all-zero donuts, stacked_area, negative charts, multi-series hbar, narrow "
          "widths, and anchor sync",
          "[unit][desktop-core][iui][layout]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  const iui::IuiPalette pal = iui::IuiPalette::from_theme(light_theme());

  SECTION("empty IuiBlock payloads early-return empty IuiScene without div-by-zero or SIZE_MAX underflow") {
    const std::array<iui::IuiBlock, 6> empty_blocks{
        iui::IuiBlock{.kind = iui::IuiKind::metrics, .data = iui::MetricsBlock{.title = "Empty"}},
        iui::IuiBlock{.kind = iui::IuiKind::cards, .data = iui::CardsBlock{.title = "Empty"}},
        iui::IuiBlock{.kind = iui::IuiKind::chart, .data = iui::ChartBlock{.title = "NoSeries"}},
        iui::IuiBlock{.kind = iui::IuiKind::chart,
                      .data = iui::ChartBlock{.labels = {"A"}, .series = {iui::ChartSeries{.name = "S"}}}},
        iui::IuiBlock{.kind = iui::IuiKind::steps, .data = iui::StepsBlock{.title = "Empty"}},
        iui::IuiBlock{.kind = iui::IuiKind::actions, .data = iui::ActionsBlock{.prompt = "Empty"}},
    };
    for (const iui::IuiBlock& blk : empty_blocks) {
      const iui::IuiScene scene = iui::layout_iui(blk, pal, measurer, 640.0F);
      REQUIRE(scene.width == 0.0F);
      REQUIRE(scene.height == 0.0F);
      REQUIRE(scene.primitives.empty());
      REQUIRE(scene.labels.empty());
    }
  }

  SECTION("all-zero donut displays 0 instead of 1 and emits zero arcs") {
    const iui::IuiBlock blk = iui::parse_iui(
        "ui:chart",
        R"({"chart":"donut","title":"Zero","unit":"MB","data":[{"label":"A","value":0},{"label":"B","value":0}]})");
    const iui::IuiScene scene = iui::layout_iui(blk, pal, measurer, 640.0F);
    REQUIRE(std::ranges::none_of(scene.primitives,
                                 [](const ScenePrimitive& p) { return p.kind == ScenePrimitiveKind::arc; }));
    REQUIRE(std::ranges::any_of(scene.labels, [](const SceneLabel& l) { return l.text == "0 MB"; }));
    REQUIRE(std::ranges::none_of(scene.labels, [](const SceneLabel& l) { return l.text == "1 MB"; }));
    REQUIRE(std::ranges::any_of(scene.labels, [](const SceneLabel& l) { return l.text == "0.0%"; }));
  }

  SECTION("stacked_area stacks series vertically and scales to cumulative totals") {
    const iui::IuiBlock blk =
        iui::parse_iui("ui:chart",
                       R"({"chart":"stacked_area","title":"Stacked","labels":["T0","T1"],"series":[
          {"name":"Base","values":[40,50]},
          {"name":"Top","values":[30,60]}
        ]})");
    const iui::IuiScene scene = iui::layout_iui(blk, pal, measurer, 640.0F);
    std::vector<ScenePrimitive> dots;
    for (const ScenePrimitive& p : scene.primitives) {
      if (p.kind == ScenePrimitiveKind::circle) {
        dots.push_back(p);
      }
    }
    REQUIRE(dots.size() == 4U);
    // Series 1 dots (indices 2, 3) are stacked strictly above Series 0 dots (indices 0, 1) -> smaller Y.
    REQUIRE(dots[2].rect.center_y() < dots[0].rect.center_y() - 10.0F);
    REQUIRE(dots[3].rect.center_y() < dots[1].rect.center_y() - 20.0F);
    // Max cumulative sum is 110 -> top tick must be >= 110 (e.g. 200), not 80.
    REQUIRE(std::ranges::any_of(scene.labels, [](const SceneLabel& l) { return l.text == "200"; }));
  }

  SECTION("negative chart values are preserved in tooltips, plain text, and signed scales") {
    const std::array<std::string_view, 5> neg_charts{
        R"({"chart":"bar","title":"Delta","labels":["Q1","Q2"],"values":[-25,40]})",
        R"({"chart":"hbar","title":"Delta","labels":["Q1","Q2"],"values":[-25,40]})",
        R"({"chart":"line","title":"Delta","labels":["Q1","Q2"],"values":[-25,40]})",
        R"({"chart":"area","title":"Delta","labels":["Q1","Q2"],"values":[-25,40]})",
        R"({"chart":"donut","title":"Delta","data":[{"label":"Q1","value":-25},{"label":"Q2","value":40}]})",
    };
    for (const std::string_view src : neg_charts) {
      const iui::IuiBlock blk = iui::parse_iui("ui:chart", src);
      const iui::IuiScene scene = iui::layout_iui(blk, pal, measurer, 640.0F);
      REQUIRE(scene.plain.contains("-25"));
      REQUIRE(std::ranges::any_of(scene.tooltips, [](const iui::IuiTooltipZone& z) { return z.text.contains("-25"); }));
    }
    // Vertical bar chart with negative values includes negative Y-axis tick labels.
    const iui::IuiScene neg_bar = iui::layout_iui(iui::parse_iui("ui:chart", neg_charts[0]), pal, measurer, 640.0F);
    REQUIRE(std::ranges::any_of(neg_bar.labels,
                                [](const SceneLabel& l) { return !l.text.empty() && l.text.front() == '-'; }));
  }

  SECTION("unstacked multi-series hbar honors hatched and labels every series") {
    const iui::IuiBlock blk =
        iui::parse_iui("ui:chart",
                       R"({"chart":"hbar","title":"Compare","unit":"ms","labels":["Parse"],"series":[
          {"name":"Old","values":[12],"hatched":true},
          {"name":"New","values":[5]}
        ]})");
    const iui::IuiScene scene = iui::layout_iui(blk, pal, measurer, 640.0F);
    REQUIRE(std::ranges::any_of(scene.primitives,
                                [](const ScenePrimitive& p) { return p.kind == ScenePrimitiveKind::rect_hatched; }));
    REQUIRE(std::ranges::any_of(scene.labels, [](const SceneLabel& l) { return l.text == "12 ms"; }));
    REQUIRE(std::ranges::any_of(scene.labels, [](const SceneLabel& l) { return l.text == "5 ms"; }));
    REQUIRE(scene.plain.contains("12 ms"));
    REQUIRE(scene.plain.contains("5 ms"));
  }

  SECTION("narrow width 180px keeps all chart and block geometry within scene bounds") {
    const std::array<std::pair<std::string_view, std::string_view>, 7> narrow_cases{{
        {"ui:chart",
         R"({"chart":"bar","title":"Very Long Chart Title Here","unit":"tokens/sec","labels":["Alpha","Beta","Gamma","Delta"],"values":[100,200,300,400]})"},
        {"ui:chart",
         R"({"chart":"hbar","title":"Very Long HBar Title","unit":"MB/s","labels":["LongLabelOne","LongLabelTwo"],"values":[1234,5678]})"},
        {"ui:chart",
         R"({"chart":"donut","title":"Very Long Donut Title","unit":"MB","data":[{"label":"LongSliceLabel","value":18.4},{"label":"OtherSlice","value":16.2}]})"},
        {"ui:chart",
         R"({"chart":"line","title":"Long Line Title","labels":["0s","1s","2s"],"values":[-1000,500,2000]})"},
        {"ui:metrics",
         R"({"title":"Very Long Metrics Heading","items":[{"label":"Long Metric Label","value":"999999 ms","delta":"+12345%","sub":"very long subcaption"}]})"},
        {"ui:steps",
         R"({"title":"Very Long Steps Heading","steps":[{"title":"Step with very long title","status":"active","meta":"very-long-meta-tag","detail":"Some detail text"}]})"},
        {"ui:actions",
         R"({"prompt":"Very long prompt that must fit narrow column","items":[{"label":"Very long button label text here","kind":"send","value":"go"}]})"},
    }};
    for (const auto& [lang, body] : narrow_cases) {
      const iui::IuiScene scene = iui::layout_iui(iui::parse_iui(lang, body), pal, measurer, 180.0F);
      REQUIRE(scene.width <= 181.0F);
      for (const ScenePrimitive& p : scene.primitives) {
        REQUIRE(std::isfinite(p.rect.x));
        REQUIRE(std::isfinite(p.rect.w));
        REQUIRE(p.rect.w >= 0.0F);
        REQUIRE(p.rect.right() <= scene.width + 2.0F);
      }
      for (const SceneLabel& lbl : scene.labels) {
        REQUIRE(lbl.box.x >= -0.5F);
        REQUIRE(lbl.box.right() <= scene.width + 2.0F);
      }
    }
  }

  SECTION("titled vertical charts and prompted actions synchronize scene.plain with diagram_anchor") {
    const std::string md_src = "```ui:chart\n"
                               "{\"chart\":\"bar\",\"title\":\"Latency\",\"labels\":[\"A\",\"B\"],\"values\":[12,34]}\n"
                               "```\n\n"
                               "```ui:actions\n"
                               "{\"prompt\":\"Next "
                               "step\",\"items\":[{\"label\":\"Run\",\"kind\":\"send\",\"value\":\"go\"},{\"label\":"
                               "\"Copy\",\"kind\":\"copy\",\"value\":\"x\"}]}\n"
                               "```\n";
    const md::Document doc = md::parse(md_src);
    md::BlockLayoutCache cache{16U};
    const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());
    const md::DocLayout layout = md::layout_markdown(doc, style, 640.0F, measurer, cache);
    REQUIRE(layout.blocks.size() == 2U);

    for (const auto& blk : layout.blocks) {
      REQUIRE_FALSE(blk->plain.empty());
      const auto anchor_it =
          std::ranges::find_if(blk->runs, [](const md::LaidRun& r) { return r.role == md::RunRole::diagram_anchor; });
      REQUIRE(anchor_it != blk->runs.end());
      REQUIRE(anchor_it->plain_begin == 0U);
      REQUIRE(anchor_it->plain_end == blk->plain.size());
    }
    REQUIRE(layout.blocks[0]->plain.contains("Latency"));
    REQUIRE(layout.blocks[0]->plain.contains("34"));
    REQUIRE(layout.blocks[1]->plain.contains("Next step"));
    REQUIRE(layout.blocks[1]->plain.contains("Run"));
  }
}

TEST_CASE("iui_rich_text wraps CJK cleanly, reuses run widths, and avoids quadratic shaping",
          "[unit][desktop-core][iui][rich-text]") {
  using namespace orangutan::vkui;

  class CountingMeasurer : public FixedAdvanceMeasurer {
  public:
    float advance(std::string_view utf8, float pt, FontStyle style) override {
      ++calls;
      return FixedAdvanceMeasurer::advance(utf8, pt, style);
    }
    std::size_t calls{0U};
  };

  CountingMeasurer measurer;
  const iui::IuiPalette pal = iui::IuiPalette::from_theme(light_theme());

  SECTION("wrap_rich_text avoids O(W^2) shaping and push_rich_line reuses StyledRun::width") {
    std::string long_line;
    for (int i = 0; i < 40; ++i) {
      if (i > 0) {
        long_line.push_back(' ');
      }
      long_line.append("word");
    }
    measurer.calls = 0U;
    const std::vector<iui::RichLine> lines = iui::wrap_rich_text(measurer, long_line, 14.0F, 5000.0F);
    REQUIRE(lines.size() == 1U);
    REQUIRE(lines[0].runs.size() == 1U);
    REQUIRE(lines[0].runs[0].width > 0.0F);
    // Linear O(W) shaping: ~80 atom measures + 1 final line measure << quadratic 820.
    REQUIRE(measurer.calls <= 120U);

    iui::IuiScene scene{};
    measurer.calls = 0U;
    iui::push_rich_line(scene, measurer, 0.0F, 0.0F, 20.0F, lines[0], 14.0F, pal, pal.subtext);
    REQUIRE(measurer.calls == 0U);
    REQUIRE(scene.labels.size() == 1U);
    REQUIRE(scene.labels[0].box.w == Catch::Approx(lines[0].runs[0].width));
  }

  SECTION("CJK wrapping preserves exact text in scene.plain without injecting spurious spaces") {
    const std::string cjk = "性能监控面板实时渲染测试";
    const std::vector<iui::RichLine> lines = iui::wrap_rich_text(measurer, cjk, 14.0F, 60.0F);
    REQUIRE(lines.size() >= 2U);
    REQUIRE_FALSE(lines[1].leading_space);

    iui::IuiScene scene{};
    float y = 0.0F;
    for (const iui::RichLine& ln : lines) {
      iui::push_rich_line(scene, measurer, 0.0F, y, 20.0F, ln, 14.0F, pal, pal.text);
      y += 20.0F;
    }
    REQUIRE(scene.plain == cjk);
  }

  SECTION("truncate_text uses O(log L) shaping and never splits UTF-8 codepoints") {
    std::string long_cjk;
    for (int i = 0; i < 80; ++i) {
      long_cjk.append("测");
    }
    measurer.calls = 0U;
    const std::string out = iui::truncate_text(measurer, long_cjk, 14.0F, FontStyle::regular, 100.0F);
    REQUIRE(measurer.calls <= 16U);
    REQUIRE(out.ends_with("…"));
    REQUIRE(measurer.advance(out, 14.0F, FontStyle::regular) <= 100.25F);
    std::size_t pos = 0U;
    while (pos < out.size()) {
      const auto [cp, len] = decode_utf8_codepoint(out, pos);
      REQUIRE(len > 0U);
      REQUIRE(cp != U'\uFFFD');
      pos += len;
    }
  }
}

TEST_CASE("Math engine hardening covers matrix DoS caps, delimiter recovery, phantoms, escapes, and NUL guards",
          "[unit][desktop-core][math][hardening]") {
  using namespace orangutan::vkui;
  using namespace orangutan::vkui::math;

  FakeMathAssemblyMeasurer measurer;
  constexpr float kPt = 16.0F;

  SECTION("Adversarial massive matrix, substack, and array specs are bounded and laid out sparsely") {
    std::string dos = "\\begin{matrix}";
    dos.append(10000U, '&');
    for (int i = 0; i < 10000; ++i) {
      dos.append("\\\\");
    }
    dos.append("\\end{matrix}");

    const MathDocument doc = parse_math(dos);
    REQUIRE(doc.body.size() == 1U);
    const auto* mat = doc.body[0].as<MatrixNode>();
    REQUIRE(mat != nullptr);
    REQUIRE(mat->rows.size() <= kMaxMatrixRows);
    std::size_t total_cells = 0U;
    for (const auto& row : mat->rows) {
      REQUIRE(row.size() <= kMaxMatrixCols);
      total_cells += row.size();
    }
    REQUIRE(total_cells <= kMaxMatrixCells);

    // Sparse layout handles extreme ragged rows without dense row*col blowup.
    const MathLayoutResult laid = layout_math(doc, kPt, /*display_mode=*/true, measurer);
    REQUIRE(std::isfinite(laid.body.width));
    REQUIRE(std::isfinite(laid.body.height()));
    REQUIRE(laid.body.height() > 0.0F);

    // Dense matrix cell total is capped at kMaxMatrixCells even when rows*cols exceeds it.
    std::string dense = "\\begin{matrix}";
    for (std::size_t r = 0; r < 32U; ++r) {
      for (std::size_t c = 0; c < 64U; ++c) {
        dense.push_back('x');
        if (c + 1U < 64U) {
          dense.push_back('&');
        }
      }
      dense.append("\\\\");
    }
    dense.append("\\end{matrix}");
    const MathDocument dense_doc = parse_math(dense);
    const auto* dense_mat = dense_doc.body[0].as<MatrixNode>();
    REQUIRE(dense_mat != nullptr);
    std::size_t dense_cells = 0U;
    for (const auto& row : dense_mat->rows) {
      dense_cells += row.size();
    }
    REQUIRE(dense_cells == kMaxMatrixCells);

    // Substack row count and array column spec are capped cleanly.
    std::string big_substack = "\\substack{";
    for (int i = 0; i < 200; ++i) {
      big_substack.append("a\\\\");
    }
    big_substack.push_back('}');
    const MathDocument ss_doc = parse_math(big_substack);
    const auto* ss_mat = ss_doc.body[0].as<MatrixNode>();
    REQUIRE(ss_mat != nullptr);
    REQUIRE(ss_mat->rows.size() == kMaxMatrixRows);

    const std::string big_arr = "\\begin{array}{" + std::string(200U, 'c') + "}a\\end{array}";
    const MathDocument arr_doc = parse_math(big_arr);
    const auto* arr_mat = arr_doc.body[0].as<MatrixNode>();
    REQUIRE(arr_mat != nullptr);
    REQUIRE(arr_mat->col_aligns.size() == kMaxMatrixCols);
    REQUIRE(arr_mat->vlines.size() == kMaxMatrixCols + 1U);

    // Case-sensitive canonical environment names and aliases resolve via parse_enum.
    REQUIRE(parse_math("\\begin{Bmatrix}a\\end{Bmatrix}").body[0].as<MatrixNode>()->kind == MatrixKind::Bmatrix);
    REQUIRE(parse_math("\\begin{Vmatrix}a\\end{Vmatrix}").body[0].as<MatrixNode>()->kind == MatrixKind::Vmatrix);
    REQUIRE(parse_math("\\begin{align*}a &= b\\end{align*}").body[0].as<MatrixNode>()->kind == MatrixKind::aligned);
  }

  SECTION("Unclosed \\left does not swallow enclosing braces, ampersands, row breaks, or \\end") {
    const MathDocument braced = parse_math("{\\left( x} + y");
    REQUIRE(braced.body.size() == 3U);
    const auto* del = braced.body[0].as<DelimitedNode>();
    REQUIRE(del != nullptr);
    REQUIRE(del->left_delim == U'(');
    REQUIRE(del->right_delim == 0);
    REQUIRE(del->body.size() == 1U);
    REQUIRE(braced.body[1].as<SymbolNode>()->codepoint == U'+');
    REQUIRE(braced.body[2].as<SymbolNode>()->codepoint == U'\U0001D466');

    const MathDocument frac_doc = parse_math("\\frac{\\left( a}{b}");
    REQUIRE(frac_doc.body.size() == 1U);
    const auto* frac = frac_doc.body[0].as<FractionNode>();
    REQUIRE(frac != nullptr);
    REQUIRE(frac->num.size() == 1U);
    REQUIRE(frac->num[0].is<DelimitedNode>());
    REQUIRE(frac->denom.size() == 1U);
    REQUIRE(frac->denom[0].as<SymbolNode>()->codepoint == U'\U0001D44F');

    const MathDocument env_doc = parse_math("\\begin{pmatrix} \\left( a & b \\\\ \\left[ c \\end{pmatrix} + z");
    REQUIRE(env_doc.body.size() == 3U);
    const auto* mat = env_doc.body[0].as<MatrixNode>();
    REQUIRE(mat != nullptr);
    REQUIRE(mat->rows.size() == 2U);
    REQUIRE(mat->rows[0].size() == 2U);
    REQUIRE(mat->rows[0][0].size() == 1U);
    REQUIRE(mat->rows[0][0][0].is<DelimitedNode>());
    REQUIRE(mat->rows[0][1].size() == 1U);
    REQUIRE(mat->rows[0][1][0].as<SymbolNode>()->codepoint == U'\U0001D44F');
    REQUIRE(mat->rows[1].size() == 1U);
    REQUIRE(mat->rows[1][0].size() == 1U);
    REQUIRE(mat->rows[1][0][0].is<DelimitedNode>());
    REQUIRE(env_doc.body[2].as<SymbolNode>()->codepoint == U'\U0001D467');
  }

  SECTION("\\substack preserves & inside rows without terminating early") {
    const MathDocument doc = parse_math("\\sum_{\\substack{i & j \\\\ k}} x");
    REQUIRE(doc.body.size() == 2U);
    const auto* sn = doc.body[0].as<ScriptNode>();
    REQUIRE(sn != nullptr);
    REQUIRE(sn->sub.size() == 1U);
    const auto* mat = sn->sub[0].as<MatrixNode>();
    REQUIRE(mat != nullptr);
    REQUIRE(mat->kind == MatrixKind::smallmatrix);
    REQUIRE(mat->rows.size() == 2U);
    REQUIRE(mat->rows[0].size() == 1U);
    REQUIRE(mat->rows[0][0].size() == 3U);
    REQUIRE(mat->rows[0][0][1].as<SymbolNode>()->codepoint == U'&');
    REQUIRE(mat->rows[1].size() == 1U);
    REQUIRE(mat->rows[1][0].size() == 1U);
  }

  SECTION("\\phantom, \\hphantom, and \\vphantom zero the appropriate dimensions without emitting ink") {
    const MathLayoutResult ref = layout_math("\\frac{a}{b}", kPt, true, measurer);
    const MathLayoutResult ph = layout_math("\\phantom{\\frac{a}{b}}", kPt, true, measurer);
    const MathLayoutResult hph = layout_math("\\hphantom{\\frac{a}{b}}", kPt, true, measurer);
    const MathLayoutResult vph = layout_math("\\vphantom{\\frac{a}{b}}", kPt, true, measurer);

    for (const MathLayoutResult* r : {&ph, &hph, &vph}) {
      REQUIRE(r->body.glyphs.empty());
      REQUIRE(r->body.text_runs.empty());
      REQUIRE(r->body.rules.empty());
    }

    REQUIRE(ph.body.width == Catch::Approx(ref.body.width));
    REQUIRE(ph.body.ascent == Catch::Approx(ref.body.ascent));
    REQUIRE(ph.body.descent == Catch::Approx(ref.body.descent));

    REQUIRE(hph.body.width == Catch::Approx(ref.body.width));
    REQUIRE(hph.body.ascent == 0.0F);
    REQUIRE(hph.body.descent == 0.0F);

    REQUIRE(vph.body.width == 0.0F);
    REQUIRE(vph.body.ascent == Catch::Approx(ref.body.ascent));
    REQUIRE(vph.body.descent == Catch::Approx(ref.body.descent));
  }

  SECTION("Escaped backslashes before closing brace in \\text do not swallow trailing tokens") {
    const MathDocument d1 = parse_math("\\text{a\\\\} + b");
    REQUIRE(d1.body.size() == 3U);
    REQUIRE(d1.body[0].as<TextNode>() != nullptr);
    REQUIRE(d1.body[0].as<TextNode>()->utf8 == "a\\\\");
    REQUIRE(d1.body[1].as<SymbolNode>()->codepoint == U'+');
    REQUIRE(d1.body[2].as<SymbolNode>()->codepoint == U'\U0001D44F');

    const MathDocument d2 = parse_math("\\text{a\\\\\\}} + c");
    REQUIRE(d2.body.size() == 3U);
    REQUIRE(d2.body[0].as<TextNode>()->utf8 == "a\\\\}");
    REQUIRE(d2.body[2].as<SymbolNode>()->codepoint == U'\U0001D450');

    const MathDocument d3 = parse_math("\\text{a\\}} + d");
    REQUIRE(d3.body.size() == 3U);
    REQUIRE(d3.body[0].as<TextNode>()->utf8 == "a}");
    REQUIRE(d3.body[2].as<SymbolNode>()->codepoint == U'\U0001D451');
  }

  SECTION("Zero glyph + zero fallback codepoint never emits NUL text runs; boxed AST equality and O(1) extender work") {
    class MissingGlyphMeasurer final : public FixedAdvanceMeasurer {
    public:
      std::uint32_t math_glyph_for_codepoint(char32_t, int) override {
        return 0U;
      }
    };

    MissingGlyphMeasurer missing_measurer;
    MathDocument nul_doc{};
    nul_doc.body.push_back(MathNode{.value = SymbolNode{.codepoint = 0, .atom_class = AtomClass::ord}});
    const MathLayoutResult nul_res = layout_math(nul_doc, kPt, true, missing_measurer);
    REQUIRE(nul_res.body.glyphs.empty());
    REQUIRE(nul_res.body.text_runs.empty());

    const std::string_view raw_with_nul{"a\0b", 3U};
    const MathLayoutResult raw_res = layout_math(raw_with_nul, kPt, true, missing_measurer);
    for (const MathTextItem& run : raw_res.body.text_runs) {
      REQUIRE_FALSE(run.utf8.contains('\0'));
    }

    // Boxed MatrixNode and ScriptNode keep MathNode compact and preserve deep value equality.
    STATIC_REQUIRE(sizeof(MathNode) < sizeof(MatrixNode));
    const MathDocument eq_a = parse_math("\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix} + x_1^2");
    const MathDocument eq_b = parse_math("\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix} + x_1^2");
    const MathDocument eq_c = parse_math("\\begin{pmatrix} a & b \\\\ c & e \\end{pmatrix} + x_1^2");
    REQUIRE(eq_a == eq_b);
    REQUIRE_FALSE(eq_a == eq_c);

    // O(1) extender count assembles very tall delimiters monotonically.
    const MathLayoutResult tall4 =
        layout_math("\\begin{pmatrix} a \\\\ b \\\\ c \\\\ d \\end{pmatrix}", kPt, true, measurer);
    const MathLayoutResult tall10 =
        layout_math("\\begin{pmatrix} a \\\\ b \\\\ c \\\\ d \\\\ e \\\\ f \\\\ g \\\\ h \\\\ i \\\\ j \\end{pmatrix}",
                    kPt,
                    true,
                    measurer);
    REQUIRE(tall10.body.glyphs.size() > tall4.body.glyphs.size() + 6U);
    REQUIRE(tall10.body.height() > tall4.body.height() * 2.0F);
  }
}

TEST_CASE("Mermaid parser and layout regressions: DoS caps, scale_scene borderless, -x IDs, quotes, loops, sequence",
          "[unit][desktop-core][mermaid][regression]") {
  using namespace orangutan::vkui;
  using namespace orangutan::vkui::mermaid;

  FixedAdvanceMeasurer measurer;
  const DiagramPalette pal = DiagramPalette::for_theme(false, false, hex(0x5A67D8), hex(0xF7F8FC));

  SECTION("Flowchart edge-explosion, subgraph, sequence step, iterative DFS, and Sugiyama dummy caps stay bounded") {
    std::string explode = "flowchart LR\n  ";
    for (int i = 0; i < 300; ++i) {
      if (i > 0) {
        explode.append(" & ");
      }
      explode.append("L" + std::to_string(i));
    }
    explode.append(" --> ");
    for (int i = 0; i < 300; ++i) {
      if (i > 0) {
        explode.append(" & ");
      }
      explode.append("R" + std::to_string(i));
    }
    explode.push_back('\n');

    const MermaidDiagram exp_diag = parse_mermaid(explode);
    REQUIRE(exp_diag.valid());
    const auto* exp_fc = std::get_if<FlowchartDiagram>(&exp_diag.data);
    REQUIRE(exp_fc != nullptr);
    REQUIRE(exp_fc->nodes.size() <= 256U);
    REQUIRE(exp_fc->edges.size() <= 1024U);

    // Direct 1500-node deep chain + long skip edges + cycle back-edge proves iterative DFS & dummy node capping.
    FlowchartDiagram deep{};
    deep.kind = DiagramKind::flowchart;
    deep.direction = FlowDirection::td;
    constexpr std::size_t kChainLen = 1500U;
    deep.nodes.reserve(kChainLen);
    for (std::size_t i = 0U; i < kChainLen; ++i) {
      deep.nodes.push_back(FlowNode{.id = "N" + std::to_string(i), .label = "N" + std::to_string(i)});
    }
    for (std::size_t i = 0U; i + 1U < kChainLen; ++i) {
      deep.edges.push_back(FlowEdge{.from = "N" + std::to_string(i), .to = "N" + std::to_string(i + 1U)});
    }
    for (std::size_t i = 0U; i < 20U; ++i) {
      deep.edges.push_back(FlowEdge{.from = "N" + std::to_string(i), .to = "N" + std::to_string(kChainLen - 1U - i)});
    }
    deep.edges.push_back(FlowEdge{.from = "N1499", .to = "N0"});
    const DiagramScene deep_scene =
        layout_mermaid(MermaidDiagram{.kind = DiagramKind::flowchart, .data = std::move(deep)}, pal, measurer);
    REQUIRE(deep_scene.node_boxes.size() == kChainLen);
    REQUIRE(std::isfinite(deep_scene.width));
    REQUIRE(std::isfinite(deep_scene.height));

    // Subgraph cap (64) and sequence step cap (512).
    std::string many_sg = "flowchart TD\n";
    for (int i = 0; i < 80; ++i) {
      many_sg.append("  subgraph SG" + std::to_string(i) + "\n    A" + std::to_string(i) + "\n  end\n");
    }
    const MermaidDiagram sg_diag = parse_mermaid(many_sg);
    REQUIRE(sg_diag.valid());
    REQUIRE(std::get<FlowchartDiagram>(sg_diag.data).subgraphs.size() == 64U);

    std::string many_seq = "sequenceDiagram\n";
    for (int i = 0; i < 600; ++i) {
      many_seq.append("  A->>B: msg " + std::to_string(i) + "\n");
    }
    const MermaidDiagram seq_diag = parse_mermaid(many_seq);
    REQUIRE(seq_diag.valid());
    REQUIRE(std::get<SequenceDiagram>(seq_diag.data).steps.size() == 512U);
  }

  SECTION("scale_scene preserves borderless primitives without inflating border_w from 0 to 0.85") {
    const MermaidDiagram diag = parse_mermaid("flowchart LR\n  A[Alpha] -->|ok| B[Beta] --> C[Gamma] --> D[Delta]\n");
    REQUIRE(diag.valid());

    const DiagramScene unscaled = layout_mermaid(diag, pal, measurer, 0.0F);
    const auto borderless_before =
        std::ranges::count_if(unscaled.primitives, [](const ScenePrimitive& p) { return p.border_w == 0.0F; });
    REQUIRE(borderless_before > 0);

    const float target_w = unscaled.width * 0.85F;
    const DiagramScene scaled = layout_mermaid(diag, pal, measurer, target_w);
    REQUIRE(scaled.width == Catch::Approx(target_w).margin(1.0F));
    const auto borderless_after =
        std::ranges::count_if(scaled.primitives, [](const ScenePrimitive& p) { return p.border_w == 0.0F; });
    REQUIRE(borderless_after == borderless_before);
    REQUIRE(std::ranges::all_of(scaled.primitives,
                                [](const ScenePrimitive& p) { return p.border_w == 0.0F || p.border_w >= 0.85F; }));
  }

  SECTION("Hyphenated sequence participant IDs containing -x do not hijack sequence arrow matching") {
    const MermaidDiagram diag = parse_mermaid("sequenceDiagram\n"
                                              "  service-x ->> DB: query\n"
                                              "  service-x -x DB: timeout\n"
                                              "  my-x-svc -->> target-x: reply\n"
                                              "  A--xU: cancelled\n");
    REQUIRE(diag.valid());
    const auto* seq = std::get_if<SequenceDiagram>(&diag.data);
    REQUIRE(seq != nullptr);
    REQUIRE(seq->steps.size() == 4U);

    const auto& m0 = std::get<SeqMessage>(seq->steps[0]);
    REQUIRE(seq->participants[m0.from].id == "service-x");
    REQUIRE(seq->participants[m0.to].id == "DB");
    REQUIRE(m0.end_arrow == ArrowHead::normal);
    REQUIRE_FALSE(m0.dashed);
    REQUIRE(m0.label == "query");

    const auto& m1 = std::get<SeqMessage>(seq->steps[1]);
    REQUIRE(seq->participants[m1.from].id == "service-x");
    REQUIRE(seq->participants[m1.to].id == "DB");
    REQUIRE(m1.end_arrow == ArrowHead::cross);
    REQUIRE_FALSE(m1.dashed);
    REQUIRE(m1.label == "timeout");

    const auto& m2 = std::get<SeqMessage>(seq->steps[2]);
    REQUIRE(seq->participants[m2.from].id == "my-x-svc");
    REQUIRE(seq->participants[m2.to].id == "target-x");
    REQUIRE(m2.end_arrow == ArrowHead::normal);
    REQUIRE(m2.dashed);

    const auto& m3 = std::get<SeqMessage>(seq->steps[3]);
    REQUIRE(seq->participants[m3.from].id == "A");
    REQUIRE(seq->participants[m3.to].id == "U");
    REQUIRE(m3.end_arrow == ArrowHead::cross);
    REQUIRE(m3.dashed);
  }

  SECTION("Escaped quotes, duplicate subgraph IDs, bidirectional/stacked self-loops, and sequence edge cases") {
    // Escaped trailing backslash before closing quote (`\\"`) does not eat trailing comments or `;` statements.
    const MermaidDiagram q_diag = parse_mermaid("flowchart LR\n  A[\"dir\\\\\"] %% strip me\n  A[\"x\\\\\"]; B[ok]\n");
    REQUIRE(q_diag.valid());
    const auto* q_fc = std::get_if<FlowchartDiagram>(&q_diag.data);
    REQUIRE(q_fc != nullptr);
    REQUIRE(q_fc->nodes.size() == 2U);
    REQUIRE(q_fc->nodes[0].label == "x\\");
    REQUIRE(q_fc->nodes[1].id == "B");
    REQUIRE(q_fc->nodes[1].label == "ok");

    // Duplicate nested and sibling subgraph IDs are disambiguated without parent cycles.
    const MermaidDiagram dup_diag = parse_mermaid("flowchart TD\n"
                                                  "  subgraph G[Outer]\n"
                                                  "    A[One]\n"
                                                  "    subgraph G[Inner]\n"
                                                  "      B[Two]\n"
                                                  "    end\n"
                                                  "  end\n"
                                                  "  subgraph G[Sibling]\n"
                                                  "    C[Three]\n"
                                                  "  end\n"
                                                  "  A --> B --> C\n");
    REQUIRE(dup_diag.valid());
    const auto* dup_fc = std::get_if<FlowchartDiagram>(&dup_diag.data);
    REQUIRE(dup_fc != nullptr);
    REQUIRE(dup_fc->subgraphs.size() == 3U);
    REQUIRE(dup_fc->subgraphs[0].id != dup_fc->subgraphs[1].id);
    REQUIRE(dup_fc->subgraphs[1].id != dup_fc->subgraphs[2].id);
    REQUIRE(dup_fc->subgraphs[1].parent_id == dup_fc->subgraphs[0].id);
    const DiagramScene dup_scene = layout_mermaid(dup_diag, pal, measurer);
    REQUIRE(dup_scene.container_boxes.size() == 3U);
    REQUIRE(dup_scene.container_boxes[0].rect.x <= dup_scene.container_boxes[1].rect.x);
    REQUIRE(dup_scene.container_boxes[0].rect.y <= dup_scene.container_boxes[1].rect.y);

    // Stacked self-loops separate cleanly and honor start_arrow.
    const MermaidDiagram loop_diag = parse_mermaid("flowchart TD\n"
                                                   "  A[Node] <-->|first| A\n"
                                                   "  A -.->|second| A\n");
    REQUIRE(loop_diag.valid());
    const DiagramScene loop_scene = layout_mermaid(loop_diag, pal, measurer);
    const auto tri_count = std::ranges::count_if(loop_scene.primitives, [](const ScenePrimitive& p) {
      return p.kind == ScenePrimitiveKind::triangle;
    });
    REQUIRE(tri_count >= 3);
    const auto lbl1 = std::ranges::find_if(loop_scene.labels, [](const SceneLabel& l) { return l.text == "first"; });
    const auto lbl2 = std::ranges::find_if(loop_scene.labels, [](const SceneLabel& l) { return l.text == "second"; });
    REQUIRE(lbl1 != loop_scene.labels.end());
    REQUIRE(lbl2 != loop_scene.labels.end());
    REQUIRE_FALSE(lbl1->box.intersects(lbl2->box));

    // Deeply nested sequence fragments never invert width; Note over widens adjacent gaps; nested activations align.
    std::string deep_seq = "sequenceDiagram\n  participant A\n  participant B\n  participant C\n";
    for (int d = 0; d < 12; ++d) {
      deep_seq.append("  opt level " + std::to_string(d) + "\n");
    }
    deep_seq.append("    A->>+B: first\n");
    deep_seq.append("    activate B\n");
    deep_seq.append("    Note over B: Long single participant note text\n");
    deep_seq.append("    B->>C: forward\n");
    deep_seq.append("    deactivate B\n");
    deep_seq.append("    B-->>-A: done\n");
    for (int d = 0; d < 12; ++d) {
      deep_seq.append("  end\n");
    }
    const MermaidDiagram dseq_diag = parse_mermaid(deep_seq);
    REQUIRE(dseq_diag.valid());
    const DiagramScene dseq_scene = layout_mermaid(dseq_diag, pal, measurer);
    REQUIRE(dseq_scene.container_boxes.size() == 12U);
    for (const auto& cb : dseq_scene.container_boxes) {
      REQUIRE(cb.rect.w >= 120.0F);
      REQUIRE(cb.rect.x >= 0.0F);
      REQUIRE(cb.rect.x + cb.rect.w <= dseq_scene.width + 1.5F);
    }
    // Check Note over B pushed B away from A and C so adjacent gaps are wider than default (122px).
    REQUIRE(dseq_scene.node_boxes.size() == 3U);
    const float gap_ab = dseq_scene.node_boxes[1].rect.center_x() - dseq_scene.node_boxes[0].rect.center_x();
    const float gap_bc = dseq_scene.node_boxes[2].rect.center_x() - dseq_scene.node_boxes[1].rect.center_x();
    REQUIRE(gap_ab >= 122.0F);
    REQUIRE(gap_bc >= 122.0F);
  }
}

TEST_CASE("Markdown AST security, GFM structure, compact CodeToken, and streaming parse_appended regressions",
          "[unit][desktop-core][markdown][ast][security][streaming]") {
  SECTION("Deeply nested links, images, and HTML anchors respect inline recursion bound") {
    constexpr std::size_t kDepth = 2000U;

    std::string nested_links;
    nested_links.reserve(kDepth * 5U + 4U);
    nested_links.append(kDepth, '[');
    nested_links.append("leaf");
    for (std::size_t i = 0; i < kDepth; ++i) {
      nested_links.append("](x)");
    }
    const auto link_spans = md::parse_inlines(nested_links);
    REQUIRE_FALSE(link_spans.empty());
    REQUIRE(md::plain_text(link_spans).contains("leaf"));

    std::string nested_imgs;
    nested_imgs.reserve(kDepth * 6U + 4U);
    for (std::size_t i = 0; i < kDepth; ++i) {
      nested_imgs.append("![");
    }
    nested_imgs.append("alt");
    for (std::size_t i = 0; i < kDepth; ++i) {
      nested_imgs.append("](x)");
    }
    const auto img_spans = md::parse_inlines(nested_imgs);
    REQUIRE_FALSE(img_spans.empty());
    REQUIRE(md::plain_text(img_spans).contains("alt"));

    std::string nested_anchors;
    nested_anchors.reserve(kDepth * 16U + 4U);
    for (std::size_t i = 0; i < kDepth; ++i) {
      nested_anchors.append("<a href=\"x\">");
    }
    nested_anchors.append("core");
    for (std::size_t i = 0; i < kDepth; ++i) {
      nested_anchors.append("</a>");
    }
    const auto anchor_spans = md::parse_inlines(nested_anchors);
    REQUIRE_FALSE(anchor_spans.empty());
    REQUIRE(md::plain_text(anchor_spans).contains("core"));
  }

  SECTION("Single-line HTML comment with trailing text preserves rest of document") {
    const std::string_view src = "<!-- c --> visible\n\n"
                                 "Kept paragraph.\n\n"
                                 "<!-- standalone -->\n\n"
                                 "Final line.\n";
    const md::Document doc = md::parse(src);
    REQUIRE(doc.blocks.size() == 3U);
    const std::string flat = md::plain_text(doc);
    REQUIRE(flat.contains("visible"));
    REQUIRE(flat.contains("Kept paragraph."));
    REQUIRE(flat.contains("Final line."));
    REQUIRE_FALSE(flat.contains("standalone"));
  }

  SECTION("Inline math scanners skip backtick code spans") {
    const auto s1 = md::parse_inlines("Price $5 and `foo$`");
    REQUIRE(std::ranges::none_of(s1, [](const md::InlineSpan& sp) { return sp.kind == md::InlineKind::math_inline; }));
    REQUIRE(std::ranges::any_of(s1, [](const md::InlineSpan& sp) {
      return sp.kind == md::InlineKind::inline_code && sp.text == "foo$";
    }));
    REQUIRE(md::plain_text(s1) == "Price $5 and foo$");

    const auto s2 = md::parse_inlines("Price $5 and `foo$` plus $a+b$");
    REQUIRE(std::ranges::any_of(s2, [](const md::InlineSpan& sp) {
      return sp.kind == md::InlineKind::inline_code && sp.text == "foo$";
    }));
    REQUIRE(std::ranges::any_of(s2, [](const md::InlineSpan& sp) {
      return sp.kind == md::InlineKind::math_inline && sp.text == "a+b";
    }));

    for (const std::string_view expr : {"Value \\(x and `\\)`", "Value \\[x and `\\]`", "Value $$x and `$$`"}) {
      const auto spans = md::parse_inlines(expr);
      REQUIRE(
          std::ranges::none_of(spans, [](const md::InlineSpan& sp) { return sp.kind == md::InlineKind::math_inline; }));
      REQUIRE(
          std::ranges::any_of(spans, [](const md::InlineSpan& sp) { return sp.kind == md::InlineKind::inline_code; }));
    }
  }

  SECTION("DetailsBlock respects fenced code, backticks, HTML comments, trailing text, and unclosed summary") {
    const std::string_view src = "<details>\n"
                                 "<summary>With Code</summary>\n\n"
                                 "```html\n"
                                 "</details>\n"
                                 "```\n\n"
                                 "Inline `</details>` and <!-- </details> --> ok.\n\n"
                                 "<!--\n"
                                 "</details>\n"
                                 "-->\n"
                                 "Still inside.\n"
                                 "</details> Trailing after close.\n";
    const md::Document doc = md::parse(src);
    REQUIRE(doc.blocks.size() == 2U);
    const auto* d = doc.blocks[0].as<md::DetailsBlock>();
    REQUIRE(d != nullptr);
    REQUIRE(d->closed);
    REQUIRE(md::plain_text(d->summary) == "With Code");
    REQUIRE(d->blocks.size() == 3U);
    const auto* cb = d->blocks[0].as<md::CodeBlock>();
    REQUIRE(cb != nullptr);
    REQUIRE(cb->code == "</details>");
    REQUIRE(md::plain_text(doc.blocks[1].as<md::Paragraph>()->spans) == "Trailing after close.");

    // Unclosed <summary> must not swallow following body paragraphs.
    const md::Document unclosed_sum = md::parse("<details>\n"
                                                "<summary>Section Title\n\n"
                                                "Body must remain intact.\n"
                                                "</details>\n");
    REQUIRE(unclosed_sum.blocks.size() == 1U);
    const auto* ud = unclosed_sum.blocks[0].as<md::DetailsBlock>();
    REQUIRE(ud != nullptr);
    REQUIRE(md::plain_text(ud->summary) == "Section Title");
    REQUIRE(ud->blocks.size() == 1U);
    REQUIRE(md::plain_text(ud->blocks[0].as<md::Paragraph>()->spans) == "Body must remain intact.");
  }

  SECTION("List items keep indented fenced code with dashes and stop lazy continuation before tables and details") {
    const std::string_view list_yaml = "- YAML example:\n"
                                       "  ```yaml\n"
                                       "  ---\n"
                                       "  items:\n"
                                       "    - one\n"
                                       "  ***\n"
                                       "  ___\n"
                                       "  ```\n"
                                       "- Second item\n";
    const md::Document list_doc = md::parse(list_yaml);
    REQUIRE(list_doc.blocks.size() == 1U);
    const auto* ul = list_doc.blocks[0].as<md::List>();
    REQUIRE(ul != nullptr);
    REQUIRE(ul->items.size() == 2U);
    REQUIRE(ul->items[0].children.size() == 1U);
    const auto* cb = ul->items[0].children[0].as<md::CodeBlock>();
    REQUIRE(cb != nullptr);
    REQUIRE(cb->closed);
    REQUIRE(cb->code.contains("---"));
    REQUIRE(cb->code.contains("***"));
    REQUIRE(cb->code.contains("___"));
    REQUIRE(md::plain_text(ul->items[1].spans) == "Second item");

    const std::string_view list_then_blocks = "- Bullet line\n"
                                              "| ColA | ColB |\n"
                                              "| --- | --- |\n"
                                              "| 1 | 2 |\n\n"
                                              "- Another bullet\n"
                                              "<details><summary>More</summary>\n"
                                              "Inside details\n"
                                              "</details>\n";
    const md::Document mixed = md::parse(list_then_blocks);
    REQUIRE(mixed.blocks.size() == 4U);
    REQUIRE(mixed.blocks[0].is<md::List>());
    REQUIRE(mixed.blocks[1].is<md::Table>());
    REQUIRE(mixed.blocks[2].is<md::List>());
    REQUIRE(mixed.blocks[3].is<md::DetailsBlock>());
  }

  SECTION("Angle-bracket link destinations with unbalanced parens and escaped-backslash table cells") {
    const auto link1 = md::parse_inlines("[spec](<https://example.com/a)b(c>)");
    REQUIRE(link1.size() == 1U);
    REQUIRE(link1[0].kind == md::InlineKind::link);
    REQUIRE(link1[0].text == "spec");
    REQUIRE(link1[0].url == "https://example.com/a)b(c");

    const auto link2 = md::parse_inlines("[spec](<https://example.com/a)b> \"Title ) here\")");
    REQUIRE(link2.size() == 1U);
    REQUIRE(link2[0].kind == md::InlineKind::link);
    REQUIRE(link2[0].url == "https://example.com/a)b");

    const md::Document tbl_doc = md::parse("| C1 | C2 | C3 | C4 |\n"
                                           "| --- | --- | --- | --- |\n"
                                           "| a\\\\| b | c\\|d | e\\\\\\|f |\n");
    REQUIRE(tbl_doc.blocks.size() == 1U);
    const auto* tbl = tbl_doc.blocks[0].as<md::Table>();
    REQUIRE(tbl != nullptr);
    REQUIRE(tbl->rows.size() == 1U);
    REQUIRE(tbl->rows[0].size() == 4U);
    REQUIRE(md::plain_text(tbl->rows[0][0]) == "a\\");
    REQUIRE(md::plain_text(tbl->rows[0][1]) == "b");
    REQUIRE(md::plain_text(tbl->rows[0][2]) == "c|d");
    REQUIRE(md::plain_text(tbl->rows[0][3]) == "e\\|f");
  }

  SECTION("parse_appended matches full parse when delayed --> closes an unclosed comment in kept blocks") {
    const std::string src = "# Title\n\n"
                            "<!-- open comment\n\n"
                            "Swallowed one.\n\n"
                            "Swallowed two.\n\n"
                            "Swallowed three.\n\n"
                            "-->\n\n"
                            "After comment.\n";
    const md::Document expected_full = md::parse(src);
    REQUIRE(expected_full.blocks.size() == 2U);
    REQUIRE(md::plain_text(expected_full) == "Title\nAfter comment.");

    // Continuous 1-byte streaming (splits `-->` across chunk boundaries) using the move overload.
    md::Document move_stream;
    md::Document copy_stream;
    for (std::size_t cut = 0U; cut <= src.size(); ++cut) {
      const std::string_view pfx = std::string_view{src}.substr(0U, cut);
      move_stream = md::parse_appended(std::move(move_stream), pfx, {.streaming = true});
      copy_stream = md::parse_appended(copy_stream, pfx, {.streaming = true});
      const md::Document full = md::parse(pfx, {.streaming = true});
      REQUIRE(move_stream == full);
      REQUIRE(copy_stream == full);
    }
    move_stream = md::parse_appended(std::move(move_stream), src, {.streaming = false});
    REQUIRE(move_stream == expected_full);
  }

  SECTION("BlockNode precomputed content_hash, has_footnote_ref, and compact 12-byte CodeToken") {
    static_assert(sizeof(md::CodeToken) == 12U);
    const md::Document doc = md::parse("Same paragraph.\n\n"
                                       "Paragraph with note[^1].\n\n"
                                       "> Nested quote note[^2].\n\n"
                                       "Same paragraph.\n\n"
                                       "[^1]: Footnote body.\n");
    REQUIRE(doc.blocks.size() == 5U);
    REQUIRE(doc.blocks[0].content_hash != 0ULL);
    REQUIRE(doc.blocks[0].content_hash == doc.blocks[3].content_hash);
    REQUIRE(doc.blocks[0].content_hash_hi == doc.blocks[3].content_hash_hi);
    REQUIRE(doc.blocks[0].content_hash != doc.blocks[1].content_hash);

    REQUIRE_FALSE(doc.blocks[0].has_footnote_ref);
    REQUIRE(doc.blocks[1].has_footnote_ref);
    REQUIRE(doc.blocks[2].has_footnote_ref);
    REQUIRE_FALSE(doc.blocks[3].has_footnote_ref);
    REQUIRE_FALSE(doc.blocks[4].has_footnote_ref);
  }
}

TEST_CASE("Markdown layout security, selection, table escaping, and cache scoping regressions",
          "[unit][desktop-core][markdown][layout][security]") {
  using namespace orangutan::vkui;

  FixedAdvanceMeasurer measurer;
  md::BlockLayoutCache cache{128U};
  const md::MarkdownStyle style = md::MarkdownStyle::for_agent(light_theme());

  SECTION("open_url allowlist allows http/https/mailto and blocks unsafe schemes in links and ui:actions") {
    REQUIRE(md::is_safe_open_url("http://example.com"));
    REQUIRE(md::is_safe_open_url("HTTPS://oran.dev/docs?a=1#top"));
    REQUIRE(md::is_safe_open_url("MailTo:user@example.com"));
    REQUIRE_FALSE(md::is_safe_open_url("file:///etc/passwd"));
    REQUIRE_FALSE(md::is_safe_open_url("FILE:///etc/passwd"));
    REQUIRE_FALSE(md::is_safe_open_url("javascript:alert(1)"));
    REQUIRE_FALSE(md::is_safe_open_url("JavaScript:void(0)"));
    REQUIRE_FALSE(md::is_safe_open_url("smb://host/share"));
    REQUIRE_FALSE(md::is_safe_open_url("/etc/passwd"));
    REQUIRE_FALSE(md::is_safe_open_url("#local-anchor"));
    REQUIRE_FALSE(md::is_safe_open_url("http:///etc/passwd"));
    REQUIRE_FALSE(md::is_safe_open_url("https://example.com\nX-Injected: 1"));

    const md::Document link_doc =
        md::parse("[ok](https://oran.dev) [mail](mailto:hi@oran.dev) [file](file:///etc/passwd) "
                  "[js](javascript:alert(1)) [smb](smb://server/share) [abs](/etc/passwd) [hash](#top).\n");
    const md::DocLayout laid = md::layout_markdown(link_doc, style, 600.0F, measurer, cache);
    REQUIRE(laid.blocks.size() == 1U);
    const auto& acts = laid.blocks[0]->actions;
    REQUIRE(acts.size() == 2U);
    REQUIRE(acts[0].kind == md::LaidAction::Kind::open_url);
    REQUIRE(acts[0].payload == "https://oran.dev");
    REQUIRE_FALSE(acts[0].is_button);
    REQUIRE(acts[1].kind == md::LaidAction::Kind::open_url);
    REQUIRE(acts[1].payload == "mailto:hi@oran.dev");
    REQUIRE_FALSE(acts[1].is_button);

    const md::Document iui_doc =
        md::parse("```ui:actions\n"
                  "{\"items\":["
                  "{\"label\":\"Safe\",\"kind\":\"open_url\",\"value\":\"https://oran.dev\"},"
                  "{\"label\":\"BadFile\",\"kind\":\"open_url\",\"value\":\"file:///etc/passwd\"},"
                  "{\"label\":\"BadJs\",\"kind\":\"open_url\",\"value\":\"javascript:alert(1)\"},"
                  "{\"label\":\"BadSmb\",\"kind\":\"open_url\",\"value\":\"smb://host/share\"}"
                  "]}\n"
                  "```\n");
    const md::DocLayout iui_laid = md::layout_markdown(iui_doc, style, 600.0F, measurer, cache);
    const auto open_urls = std::ranges::count_if(iui_laid.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::open_url;
    });
    REQUIRE(open_urls == 1);
    REQUIRE(std::ranges::any_of(iui_laid.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::open_url && a.payload == "https://oran.dev" && a.is_button;
    }));
  }

  SECTION("open_file validator rejects traversal/encoded escapes while allowing filenames with embedded dots") {
    REQUIRE(md::is_workspace_relative_file_link("src/a..b.cpp"));
    REQUIRE(md::is_workspace_relative_file_link("a..b.cpp"));
    REQUIRE(md::is_workspace_relative_file_link("docs/ARCHITECTURE.md#L12"));
    REQUIRE(md::is_workspace_relative_file_link("apps/desktop-vk/doc/markdown_layout.cpp:42-80"));
    REQUIRE(md::is_workspace_relative_file_link("Makefile"));

    REQUIRE_FALSE(md::is_workspace_relative_file_link("../../etc/passwd"));
    REQUIRE_FALSE(md::is_workspace_relative_file_link("src/../../etc/passwd"));
    REQUIRE_FALSE(md::is_workspace_relative_file_link(".."));
    REQUIRE_FALSE(md::is_workspace_relative_file_link("/etc/passwd"));
    REQUIRE_FALSE(md::is_workspace_relative_file_link("src\\..\\secret.txt"));
    REQUIRE_FALSE(md::is_workspace_relative_file_link("%2e%2e/etc/passwd"));
    REQUIRE_FALSE(md::is_workspace_relative_file_link("src/%2E%2e/secret.txt"));
    REQUIRE_FALSE(md::is_workspace_relative_file_link("src/..%2fsecret.txt"));
    REQUIRE_FALSE(md::is_workspace_relative_file_link("C:/Windows/win.ini"));
    const std::string nul_path = std::string("src/a") + '\0' + "b.cpp";
    REQUIRE_FALSE(md::is_workspace_relative_file_link(nul_path));

    const md::Document iui_doc =
        md::parse("```ui:actions\n"
                  "{\"items\":["
                  "{\"label\":\"Good\",\"kind\":\"open_file\",\"value\":\"src/a..b.cpp\"},"
                  "{\"label\":\"Traversal\",\"kind\":\"open_file\",\"value\":\"../../etc/passwd\"},"
                  "{\"label\":\"Encoded\",\"kind\":\"open_file\",\"value\":\"%2e%2e/etc/passwd\"}"
                  "]}\n"
                  "```\n");
    const md::DocLayout iui_laid = md::layout_markdown(iui_doc, style, 600.0F, measurer, cache);
    const auto open_files = std::ranges::count_if(iui_laid.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_open_file;
    });
    REQUIRE(open_files == 1);
    REQUIRE(std::ranges::any_of(iui_laid.blocks[0]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::iui_open_file && a.payload == "src/a..b.cpp" && a.is_button;
    }));
  }

  SECTION("CJK and broken-URL soft wraps do not inject spurious spaces into copied plain text") {
    const std::string cjk_src = "这是一段用于测试自动换行时不会在复制纯文本中插入多余空格的中文段落。";
    const md::Document cjk_doc = md::parse(cjk_src);
    const md::DocLayout cjk_laid = md::layout_markdown(cjk_doc, style, 110.0F, measurer, cache);
    REQUIRE(cjk_laid.blocks.size() == 1U);
    REQUIRE(cjk_laid.blocks[0]->runs.size() >= 2U);
    REQUIRE(md::extract_plain_text(cjk_laid, 0U, cjk_laid.total_plain_bytes) == cjk_src);

    const std::string url_src = "https://example.com/very/long/workspace/path/segment/alpha-beta-gamma";
    const md::Document url_doc = md::parse(url_src);
    const md::DocLayout url_laid = md::layout_markdown(url_doc, style, 120.0F, measurer, cache);
    REQUIRE(url_laid.blocks[0]->runs.size() >= 2U);
    REQUIRE(md::extract_plain_text(url_laid, 0U, url_laid.total_plain_bytes) == url_src);

    const std::string eng_src = "alpha beta gamma delta epsilon";
    const md::Document eng_doc = md::parse(eng_src);
    const md::DocLayout eng_laid = md::layout_markdown(eng_doc, style, 100.0F, measurer, cache);
    REQUIRE(eng_laid.blocks[0]->runs.size() >= 2U);
    REQUIRE(md::extract_plain_text(eng_laid, 0U, eng_laid.total_plain_bytes) == eng_src);
    REQUIRE(md::plain_text_equals(eng_laid, 0U, eng_laid.total_plain_bytes, eng_src));
    REQUIRE_FALSE(md::plain_text_equals(eng_laid, 0U, eng_laid.total_plain_bytes, "alpha beta"));
  }

  SECTION("zero-alloc noexcept word_bounds_at handles ASCII, CJK, mid-codepoint, end, and invalid UTF-8") {
    static_assert(noexcept(md::word_bounds_at(std::string_view{}, 0U)));
    REQUIRE(md::word_bounds_at("", 0U) == std::pair<std::uint32_t, std::uint32_t>{0U, 0U});

    const std::string mixed = "hello_world 中文测试 123";
    const auto [a0, a1] = md::word_bounds_at(mixed, 3U);
    REQUIRE(mixed.substr(a0, a1 - a0) == "hello_world");

    const std::size_t cjk_pos = mixed.find("中文");
    REQUIRE(cjk_pos != std::string::npos);
    // Mid-codepoint byte offset snaps cleanly to its enclosing CJK character.
    const auto [c0, c1] = md::word_bounds_at(mixed, static_cast<std::uint32_t>(cjk_pos + 1U));
    REQUIRE(mixed.substr(c0, c1 - c0) == "中文测试");

    const auto [e0, e1] = md::word_bounds_at(mixed, static_cast<std::uint32_t>(mixed.size() + 10U));
    REQUIRE(mixed.substr(e0, e1 - e0) == "123");

    // Stray invalid continuation bytes never loop or overrun.
    const std::string invalid = "ab\x80\x80 cd";
    const auto [i0, i1] = md::word_bounds_at(invalid, 2U);
    REQUIRE(i0 == 2U);
    REQUIRE(i1 == 4U);
  }

  SECTION("format_table_markdown escapes pipes, backslash-pipes, and line breaks losslessly") {
    const md::Document src_doc = md::parse("| Expr | Notes |\n"
                                           "| :--- | ---: |\n"
                                           "| a \\| b | line1<br/>line2 |\n"
                                           "| e\\\\\\|f | ok |\n");
    REQUIRE(src_doc.blocks.size() == 1U);
    const auto* tbl = src_doc.blocks[0].as<md::Table>();
    REQUIRE(tbl != nullptr);
    const std::string exported = md::format_table_markdown(*tbl);
    REQUIRE(exported.contains("a \\| b"));
    REQUIRE(exported.contains("line1<br>line2"));
    REQUIRE(exported.contains("e\\\\\\|f"));

    const md::Document reparsed = md::parse(exported);
    REQUIRE(reparsed.blocks.size() == 1U);
    const auto* tbl2 = reparsed.blocks[0].as<md::Table>();
    REQUIRE(tbl2 != nullptr);
    REQUIRE(tbl2->rows.size() == 2U);
    REQUIRE(md::plain_text(tbl2->rows[0][0]) == "a | b");
    REQUIRE(md::plain_text(tbl2->rows[0][1]) == "line1\nline2");
    REQUIRE(md::plain_text(tbl2->rows[1][0]) == "e\\|f");
  }

  SECTION("scoped fn_hash preserves BlockLayoutCache hits on non-footnote blocks while updating footnote refs") {
    md::BlockLayoutCache local_cache{64U};
    const md::Document d1 = md::parse("Plain paragraph A.\n\n"
                                      "Paragraph with ref[^1].\n\n"
                                      "Plain paragraph B.\n\n"
                                      "[^1]: Initial note.\n");
    const md::DocLayout l1 = md::layout_markdown(d1, style, 520.0F, measurer, local_cache);
    REQUIRE(l1.blocks.size() == 4U);
    REQUIRE(l1.footnote_targets.size() == 1U);
    REQUIRE(l1.footnote_targets[0].label == "1");
    local_cache.reset_stats();

    const md::Document d2 = md::parse("Plain paragraph A.\n\n"
                                      "Paragraph with ref[^1].\n\n"
                                      "Plain paragraph B.\n\n"
                                      "[^1]: Updated streamed note with more detail.\n");
    const md::DocLayout l2 = md::layout_markdown(d2, style, 520.0F, measurer, local_cache);
    REQUIRE(l2.blocks.size() == 4U);
    // Plain paragraphs A and B MUST hit cache (identical shared_ptr instances).
    REQUIRE(local_cache.hit_count() == 2U);
    REQUIRE(local_cache.miss_count() == 2U);
    REQUIRE(l2.blocks[0] == l1.blocks[0]);
    REQUIRE(l2.blocks[2] == l1.blocks[2]);
    // Footnote-referencing paragraph refreshed its tooltip preview.
    REQUIRE(l2.blocks[1] != l1.blocks[1]);
    REQUIRE(std::ranges::any_of(l2.blocks[1]->actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::jump_footnote && a.label.contains("Updated streamed note");
    }));
  }

  SECTION("right-aligned sorted table chevron, streaming code dot clearance, and wrapped/bounded ui:tabs") {
    const md::Document tbl_doc = md::parse("| Name | Latency |\n"
                                           "| :--- | ---: |\n"
                                           "| alpha | 10ms |\n"
                                           "| beta | 20ms |\n"
                                           "| gamma | 30ms |\n");
    md::BlockUiState sort_st{.sort_col = 1, .sort_dir = 1};
    md::LayoutOptions sort_opts{.block_ui_state = [&sort_st](std::size_t) { return &sort_st; }};
    const md::DocLayout sorted = md::layout_markdown(tbl_doc, style, 220.0F, measurer, cache, sort_opts);
    const md::LaidBlock& tbl_blk = *sorted.blocks[0];
    const auto chev_it = std::ranges::find_if(tbl_blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::chevron_up;
    });
    const auto hdr_it = std::ranges::find_if(tbl_blk.runs, [](const md::LaidRun& r) { return r.text == "Latency"; });
    REQUIRE(chev_it != tbl_blk.decor.end());
    REQUIRE(hdr_it != tbl_blk.runs.end());
    REQUIRE(chev_it->rect.right() <= hdr_it->box.x + 0.5F);

    // Unclosed streaming code block with file title leaves room for the pulsing dot at `lang.right() + 10px`.
    const md::Document stream_code =
        md::parse("```cpp title=\"src/a..b.cpp:10-20\"\nint x = 1;\n", {.streaming = true});
    const md::DocLayout sc_laid = md::layout_markdown(stream_code, style, 520.0F, measurer, cache);
    const md::LaidBlock& sc_blk = *sc_laid.blocks[0];
    REQUIRE(sc_blk.is_streaming_code);
    const auto icon_it = std::ranges::find_if(sc_blk.decor, [](const md::LaidDecor& d) {
      return d.kind == md::LaidDecor::Kind::icon && d.icon == IconKind::file_code;
    });
    REQUIRE(icon_it != sc_blk.decor.end());
    REQUIRE(icon_it->rect.x >= sc_blk.runs[0].box.right() + 18.0F);

    // Narrow ui:tabs wraps overflowing tab headers onto a second row instead of dropping tabs.
    const md::Document tabs_doc = md::parse("````ui:tabs\n"
                                            "--- Overview | v1\nBody 0\n"
                                            "--- Architecture | v2\nBody 1\n"
                                            "--- Benchmarks | v3\nBody 2\n"
                                            "--- Security | v4\nBody 3\n"
                                            "````\n");
    md::BlockUiState tab_st{.active_tab = 3U};
    md::LayoutOptions tab_opts{.block_ui_state = [&tab_st](std::size_t) { return &tab_st; }};
    const md::DocLayout narrow_tabs = md::layout_markdown(tabs_doc, style, 220.0F, measurer, cache, tab_opts);
    const md::LaidBlock& tblk = *narrow_tabs.blocks[0];
    const auto tab_actions = std::ranges::count_if(tblk.actions, [](const md::LaidAction& a) {
      return a.kind == md::LaidAction::Kind::select_tab;
    });
    REQUIRE(tab_actions == 4);
    REQUIRE(tblk.active_tab == 3U);
    REQUIRE(tblk.active_tab_rect.w > 0.0F);
    REQUIRE(tblk.active_tab_rect.y > 30.0F);

    // Deeply nested ui:tabs terminates cleanly and degrades past the recursion depth cap.
    const std::string nested_tabs = "````````ui:tabs\n--- L0\n"
                                    "```````ui:tabs\n--- L1\n"
                                    "``````ui:tabs\n--- L2\n"
                                    "`````ui:tabs\n--- L3\n"
                                    "````ui:tabs\n--- L4\n"
                                    "```ui:tabs\n--- L5\nDeepest\n```\n"
                                    "````\n`````\n``````\n```````\n````````\n";
    const md::Document deep_doc = md::parse(nested_tabs);
    const md::DocLayout deep_laid = md::layout_markdown(deep_doc, style, 520.0F, measurer, cache);
    REQUIRE(deep_laid.blocks.size() == 1U);
    REQUIRE(deep_laid.blocks[0]->height > 0.0F);
    REQUIRE(std::ranges::any_of(deep_laid.blocks[0]->runs,
                                [](const md::LaidRun& r) { return r.role == md::RunRole::code_token; }));
  }
}
