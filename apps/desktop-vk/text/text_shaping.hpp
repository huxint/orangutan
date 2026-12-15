#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace orangutan::vkui {

struct ShapedGlyph {
  std::uint32_t glyph{0};    ///< Glyph ID within the selected FT_Face.
  std::uint8_t face{0};      ///< Bits 0..6 = face table slot; bit 7 = synthetic italic slant.
  float x{0.0F};             ///< Cluster pen X in logical px (monotonically non-decreasing).
  float x_offset{0.0F};      ///< Per-glyph HarfBuzz horizontal offset in logical px.
  float y_offset{0.0F};      ///< Per-glyph vertical offset in logical px (+down).
  float advance{0.0F};       ///< Logical X advance contributed by this glyph.
  std::uint32_t cluster{0};  ///< UTF-8 byte offset of the originating cluster.
};

struct ShapedLine {
  std::vector<ShapedGlyph> glyphs;
  float width{0.0F};
};

/// Decode one UTF-8 codepoint starting at `pos`; returns byte length consumed (1..4).
[[nodiscard]] std::size_t decode_utf8_codepoint(std::string_view utf8, std::size_t pos, char32_t& out) noexcept;

/// True for CJK ideographs, kana, and Hangul (excludes CJK punctuation and emoji).
[[nodiscard]] bool is_cjk_script(char32_t cp) noexcept;

/// True for ASCII/Latin letters and ASCII digits (candidates for CJK-Latin kerning gap).
[[nodiscard]] bool is_latin_or_digit(char32_t cp) noexcept;

/// True for CJK ideographs, kana, Hangul, CJK punctuation, and fullwidth forms (line-break wide chars).
[[nodiscard]] bool is_cjk_or_wide(char32_t cp) noexcept;

struct ByteSpan {
  std::uint32_t start{0};
  std::uint32_t end{0};
  bool operator==(const ByteSpan&) const noexcept = default;
};

/// Pure: UTF-8 byte ranges within `utf8` that should enable OpenType `tnum` (digits plus
/// numeric separators `.`, `,`, `:` between digits and leading unary `+`/`-` before a digit).
/// Avoids Inter's `tnum` widening spaces, prose punctuation, and identifier hyphens (`file-write`).
[[nodiscard]] std::vector<ByteSpan> numeric_tnum_ranges(std::string_view utf8);

/// Pure: UTF-8 byte offsets where a CJK script character meets a Latin letter or digit without whitespace.
[[nodiscard]] std::vector<std::uint32_t> cjk_latin_gaps(std::string_view utf8);

/// Pure: Inter official dynamic tracking in em: a + b * exp(c * px), a=-0.0223, b=0.185, c=-0.1745.
[[nodiscard]] float inter_tracking_em(float px) noexcept;

/// Pure: caret X for `byte_offset` in a shaped line using cluster boundaries.
[[nodiscard]] float shaped_caret_x(const ShapedLine& line, std::string_view utf8, std::size_t byte_offset) noexcept;

/// Pure: UTF-8 byte offset nearest to `local_x` in a shaped line (never splits a codepoint).
[[nodiscard]] std::size_t shaped_hit_test_x(const ShapedLine& line, std::string_view utf8, float local_x) noexcept;

}  // namespace orangutan::vkui
