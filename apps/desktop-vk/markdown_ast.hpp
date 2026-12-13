#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace orangutan::vkui::md {

/// Lightweight FNV-1a 64-bit hash for caching parsed Markdown documents per message.
[[nodiscard]] constexpr std::uint64_t fnv1a_64(std::string_view input) noexcept {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const char ch : input) {
    hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
    hash *= 1099511628211ULL;
  }
  return hash;
}

/// Syntax token category emitted by the multi-language code block tokenizer.
enum class TokenKind : std::uint8_t {
  plain = 0,
  keyword,
  type,
  string,
  number,
  comment,
  function,
  operator_tok,
  preprocessor,
};

struct CodeToken {
  TokenKind kind{TokenKind::plain};
  std::string text;
};

struct CodeLine {
  std::vector<CodeToken> tokens;
};

/// Styled inline span inside headings, paragraphs, list items, and table cells.
enum class InlineKind : std::uint8_t {
  text = 0,
  bold,
  italic,
  bold_italic,
  strikethrough,
  inline_code,
  link,
  soft_break,
  hard_break,
};

struct InlineSpan {
  InlineKind kind{InlineKind::text};
  std::string text;
  std::string url;
};

/// Column alignment parsed from a GFM table delimiter row.
enum class ColumnAlign : std::uint8_t {
  left = 0,
  center,
  right,
};

using TableCell = std::vector<InlineSpan>;
using TableRow = std::vector<TableCell>;

struct BlockNode;

struct Heading {
  int level{1};
  std::vector<InlineSpan> spans;
};

struct Paragraph {
  std::vector<InlineSpan> spans;
};

struct CodeBlock {
  std::string language;
  std::string code;
  std::vector<CodeLine> lines;
  bool closed{true};
};

struct Blockquote {
  std::vector<BlockNode> blocks;
};

struct ListItem {
  std::optional<bool> checked;
  std::vector<InlineSpan> spans;
  std::vector<BlockNode> children;
};

struct List {
  bool ordered{false};
  int start_index{1};
  std::vector<ListItem> items;
};

struct Table {
  std::vector<TableCell> headers;
  std::vector<ColumnAlign> alignments;
  std::vector<TableRow> rows;
};

struct ThematicBreak {};

using BlockVariant = std::variant<Heading, Paragraph, CodeBlock, Blockquote, List, Table, ThematicBreak>;

/// Value-typed Markdown block AST node supporting std::visit and typed accessors.
struct BlockNode {
  BlockVariant value;

  template <typename T>
  [[nodiscard]] bool is() const noexcept {
    return std::holds_alternative<T>(value);
  }

  template <typename T>
  [[nodiscard]] const T* as() const noexcept {
    return std::get_if<T>(&value);
  }

  template <typename T>
  [[nodiscard]] T* as() noexcept {
    return std::get_if<T>(&value);
  }
};

/// Parsed GFM document together with the source content hash for renderer caching.
struct Document {
  std::uint64_t source_hash{0};
  std::vector<BlockNode> blocks;
};

/// Parse a GFM Markdown document safely, including partial or unclosed streaming inputs.
[[nodiscard]] Document parse(std::string_view markdown);

/// Parse inline GFM formatting and bare HTTP(S) URL auto-links from a text fragment.
[[nodiscard]] std::vector<InlineSpan> parse_inlines(std::string_view text);

/// Tokenize source code into syntax-highlighted lines for the given language tag.
[[nodiscard]] std::vector<CodeLine> tokenize_code(std::string_view code, std::string_view language);

/// Flatten a sequence of inline spans to plain UTF-8 text.
[[nodiscard]] std::string plain_text(std::span<const InlineSpan> spans);

/// Flatten an entire parsed Markdown document to plain UTF-8 text.
[[nodiscard]] std::string plain_text(const Document& doc);

}  // namespace orangutan::vkui::md
