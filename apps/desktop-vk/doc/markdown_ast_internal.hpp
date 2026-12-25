#pragma once

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

#include "doc/doc_text_util.hpp"
#include "doc/markdown_ast.hpp"

namespace orangutan::vkui::md {

/// Horizontal-whitespace trimming and indentation helpers shared across the Markdown AST parser modules.
[[nodiscard]] constexpr std::string_view trim_hspace(std::string_view sv) noexcept {
  while (!sv.empty() && is_ascii_hspace(sv.front())) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && is_ascii_hspace(sv.back())) {
    sv.remove_suffix(1);
  }
  return sv;
}

[[nodiscard]] constexpr std::string_view trim_leading_hspace(std::string_view sv) noexcept {
  while (!sv.empty() && is_ascii_hspace(sv.front())) {
    sv.remove_prefix(1);
  }
  return sv;
}

[[nodiscard]] constexpr bool is_blank_line(std::string_view line) noexcept {
  return std::ranges::all_of(line, is_ascii_hspace);
}

[[nodiscard]] constexpr std::size_t count_leading_spaces(std::string_view line) noexcept {
  std::size_t col = 0;
  for (const char ch : line) {
    if (ch == ' ') {
      ++col;
    } else if (ch == '\t') {
      col += 4U - (col % 4U);
    } else {
      break;
    }
  }
  return col;
}

[[nodiscard]] constexpr std::string_view strip_indent(std::string_view line, std::size_t target_cols) noexcept {
  std::size_t col = 0;
  std::size_t idx = 0;
  while (idx < line.size() && col < target_cols) {
    if (line[idx] == ' ') {
      ++col;
      ++idx;
    } else if (line[idx] == '\t') {
      col += 4U - (col % 4U);
      ++idx;
    } else {
      break;
    }
  }
  return line.substr(idx);
}

/// Inline scanner helpers implemented in `markdown_inline.cpp` and shared with block/table parsers.
[[nodiscard]] std::size_t
find_matching_backticks(std::string_view text, std::size_t from, std::size_t run_len) noexcept;

[[nodiscard]] std::size_t skip_backtick_span(std::string_view text, std::size_t pos) noexcept;

[[nodiscard]] std::size_t find_closing_inline_dollar(std::string_view text, std::size_t open_pos) noexcept;
[[nodiscard]] std::size_t find_closing_double_dollar(std::string_view text, std::size_t from) noexcept;
[[nodiscard]] std::size_t find_closing_paren_math(std::string_view text, std::size_t from) noexcept;
[[nodiscard]] std::size_t find_closing_bracket_math(std::string_view text, std::size_t from) noexcept;

[[nodiscard]] std::vector<InlineSpan> parse_inlines_opts(std::string_view text, bool close_unmatched);

[[nodiscard]] bool is_whitespace_only_spans(std::span<const InlineSpan> spans) noexcept;

}  // namespace orangutan::vkui::md
