#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace orangutan::vkui::md {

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

/// Compact 12-byte syntax token referencing a byte slice of the tokenized source string.
struct CodeToken {
  std::uint32_t offset{0};
  std::uint32_t length{0};
  TokenKind kind{TokenKind::plain};

  bool operator==(const CodeToken&) const = default;

  /// Slice this token's text from the source buffer originally passed to `tokenize_code`.
  [[nodiscard]] constexpr std::string_view slice(std::string_view source) const noexcept {
    if (offset >= source.size()) {
      return {};
    }
    return source.substr(offset, std::min<std::size_t>(length, source.size() - offset));
  }
};
static_assert(sizeof(CodeToken) == 12U);

struct CodeLine {
  std::vector<CodeToken> tokens;
  bool operator==(const CodeLine&) const = default;
};

/// Tokenize source code into syntax-highlighted lines for the given language tag.
/// Each emitted `CodeToken` holds byte offsets into `code`; callers slice `code` via `CodeToken::slice`.
[[nodiscard]] std::vector<CodeLine> tokenize_code(std::string_view code, std::string_view language);

}  // namespace orangutan::vkui::md
