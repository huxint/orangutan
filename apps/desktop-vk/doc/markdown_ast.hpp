#pragma once

#include <cstddef>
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
  bool operator==(const CodeToken&) const = default;
};

struct CodeLine {
  std::vector<CodeToken> tokens;
  bool operator==(const CodeLine&) const = default;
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
  footnote_ref,
  math_inline,
};

struct InlineSpan {
  InlineKind kind{InlineKind::text};
  std::string text;
  std::string url;
  bool operator==(const InlineSpan&) const = default;
};

/// Column alignment parsed from a GFM table delimiter row.
enum class ColumnAlign : std::uint8_t {
  left = 0,
  center,
  right,
};

/// GFM callout alert kind parsed from `> [!NOTE]` .. `> [!CAUTION]`.
enum class AlertKind : std::uint8_t {
  note = 0,
  tip,
  important,
  warning,
  caution,
};

using TableCell = std::vector<InlineSpan>;
using TableRow = std::vector<TableCell>;

struct BlockNode;

struct Heading {
  int level{1};
  std::vector<InlineSpan> spans;
  bool operator==(const Heading&) const = default;
};

struct Paragraph {
  std::vector<InlineSpan> spans;
  bool operator==(const Paragraph&) const = default;
};

struct CodeBlock {
  std::string language;
  std::string meta;
  std::string title;
  std::string code;
  std::vector<CodeLine> lines;
  bool closed{true};
  bool operator==(const CodeBlock&) const = default;
};

struct Blockquote {
  std::optional<AlertKind> alert;
  std::vector<BlockNode> blocks;
  bool operator==(const Blockquote&) const = default;
};

struct ListItem {
  std::optional<bool> checked;
  std::vector<InlineSpan> spans;
  std::vector<BlockNode> children;
  bool operator==(const ListItem&) const = default;
};

struct List {
  bool ordered{false};
  int start_index{1};
  std::vector<ListItem> items;
  bool operator==(const List&) const = default;
};

struct Table {
  std::vector<TableCell> headers;
  std::vector<ColumnAlign> alignments;
  std::vector<TableRow> rows;
  bool operator==(const Table&) const = default;
};

struct ThematicBreak {
  bool operator==(const ThematicBreak&) const = default;
};

struct FootnoteDef {
  std::string label;
  std::vector<BlockNode> blocks;
  bool operator==(const FootnoteDef&) const = default;
};

struct MathBlock {
  std::string tex;
  bool closed{true};
  bool operator==(const MathBlock&) const = default;
};

struct DetailsBlock {
  std::vector<InlineSpan> summary;
  std::vector<BlockNode> blocks;
  bool default_open{false};
  bool closed{true};
  bool operator==(const DetailsBlock&) const = default;
};

using BlockVariant = std::variant<Heading,
                                  Paragraph,
                                  CodeBlock,
                                  Blockquote,
                                  List,
                                  Table,
                                  ThematicBreak,
                                  FootnoteDef,
                                  MathBlock,
                                  DetailsBlock>;

/// Value-typed Markdown block AST node supporting std::visit and typed accessors.
struct BlockNode {
  BlockVariant value;
  std::uint32_t source_begin{0};  ///< Start byte offset in the top-level Markdown source.
  std::uint32_t source_end{0};    ///< End byte offset (exclusive) in the top-level Markdown source.

  bool operator==(const BlockNode&) const = default;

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

/// Options controlling Markdown parsing behavior.
struct ParseOptions {
  /// When true, dangling inline markers (`**bold`, `` `code ``, `[label](url`) in the final
  /// block are speculatively closed so streaming output renders cleanly before closing tokens arrive.
  bool streaming{false};
};

/// Parsed GFM document together with the source content hash and length for incremental parsing & caching.
struct Document {
  std::uint64_t source_hash{0};
  std::size_t source_size{0};
  bool streaming{false};
  std::vector<BlockNode> blocks;
  bool operator==(const Document&) const = default;
};

/// Parse a GFM Markdown document safely, including partial or unclosed streaming inputs.
[[nodiscard]] Document parse(std::string_view markdown, ParseOptions options = {});

/// Incrementally reparse `markdown` reusing every block of `previous` strictly before its
/// second-to-last block. `previous` must be the parse of a prefix of `markdown` (verified via
/// `source_size` and `source_hash`); otherwise falls back to a full `parse`. Result is guaranteed
/// identical to `parse(markdown, options)`.
[[nodiscard]] Document
parse_appended(const Document& previous, std::string_view markdown, ParseOptions options = {});

/// Parse inline GFM formatting, footnote references, and bare HTTP(S) URL auto-links.
[[nodiscard]] std::vector<InlineSpan> parse_inlines(std::string_view text);

/// Tokenize source code into syntax-highlighted lines for the given language tag.
[[nodiscard]] std::vector<CodeLine> tokenize_code(std::string_view code, std::string_view language);

/// Flatten a sequence of inline spans to plain UTF-8 text.
[[nodiscard]] std::string plain_text(std::span<const InlineSpan> spans);

/// Flatten an entire parsed Markdown document to plain UTF-8 text.
[[nodiscard]] std::string plain_text(const Document& doc);

}  // namespace orangutan::vkui::md
