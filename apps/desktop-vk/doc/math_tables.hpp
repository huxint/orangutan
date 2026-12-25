#pragma once

#include <string_view>

#include "doc/math_ast.hpp"

namespace orangutan::vkui::math {

struct SymbolEntry {
  std::string_view name;
  char32_t cp;
  AtomClass atom_class;
  bool movable_limits{false};
  bool is_large_op{false};
};

struct NamedOpEntry {
  std::string_view cmd;
  std::string_view display;
  bool movable_limits{false};
};

struct AccentEntry {
  std::string_view cmd;
  char32_t cp;
  bool stretchable{false};
  bool is_overbar{false};
  bool is_underbar{false};
  bool is_under{false};
};

struct DelimiterEntry {
  std::string_view cmd;
  char32_t cp;
};

[[nodiscard]] const SymbolEntry* find_symbol(std::string_view name) noexcept;
[[nodiscard]] const NamedOpEntry* find_named_op(std::string_view cmd) noexcept;
[[nodiscard]] const AccentEntry* find_accent(std::string_view cmd) noexcept;
[[nodiscard]] char32_t find_delimiter_cmd(std::string_view cmd) noexcept;

[[nodiscard]] bool is_lowercase_greek(char32_t cp) noexcept;
[[nodiscard]] char32_t map_lowercase_greek_italic(char32_t cp) noexcept;
[[nodiscard]] char32_t map_lowercase_greek_bold(char32_t cp, bool italic) noexcept;
[[nodiscard]] char32_t negate_symbol(char32_t cp) noexcept;

}  // namespace orangutan::vkui::math
