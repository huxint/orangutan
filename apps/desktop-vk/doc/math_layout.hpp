#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "doc/math_ast.hpp"
#include "text/text_types.hpp"
#include "ui/geometry.hpp"

namespace orangutan::vkui::math {

/// A single positioned OpenType MATH glyph (rendered from embedded STIX Two Math via `FontAtlas::draw_math_glyph`).
struct MathGlyphItem {
  std::uint32_t glyph_id{0U};
  float x{0.0F};  ///< Horizontal pen position relative to box left.
  float baseline_y{
      0.0F};        ///< Baseline Y relative to box baseline (0 = box baseline, negative = above, positive = below).
  float pt{14.0F};  ///< Logical point size.
};

/// A positioned prose/fallback/error text run inside a math box (rendered via `FontAtlas::draw_text_baseline`).
struct MathTextItem {
  std::string utf8{};
  float x{0.0F};
  float baseline_y{0.0F};
  float pt{14.0F};
  float width{0.0F};
  FontStyle style{FontStyle::regular};
  bool is_error{false};
};

/// Pure value-typed laid-out TeX math box (coordinates relative to left edge on the math baseline).
struct MathBox {
  float width{0.0F};
  float ascent{0.0F};             ///< Extent above baseline (>= 0; top edge at y = -ascent).
  float descent{0.0F};            ///< Extent below baseline (>= 0; bottom edge at y = +descent).
  float italic_correction{0.0F};  ///< Trailing italic correction for subsequent superscripts/limits.
  float top_accent_x{0.0F};       ///< Preferred horizontal attachment point for top accents.
  bool is_single_char{false};     ///< True when box represents a single glyph (affects TeX script placement).

  std::vector<MathGlyphItem> glyphs{};
  std::vector<MathTextItem> text_runs{};
  std::vector<Rect> rules{};       ///< Solid bars: fraction bar, radical vinculum, overline/underline, array vlines.
  std::vector<Rect> wavy_lines{};  ///< Light-red wavy underlines under unsupported TeX commands.

  [[nodiscard]] bool empty() const noexcept {
    return width <= 0.0F && glyphs.empty() && text_runs.empty() && rules.empty() && wavy_lines.empty();
  }

  [[nodiscard]] float height() const noexcept {
    return ascent + descent;
  }

  /// Translate all drawing primitives inside this box by `(dx, dy)` (Y-down screen coordinates).
  void shift(float dx, float dy) noexcept;

  /// Move-append all primitives from `other` translated by `(dx, dy)` into this box (does not mutate
  /// width/ascent/descent).
  void merge_from(MathBox&& other, float dx, float dy);
};

/// Complete laid-out math expression with optional extracted `\tag{...}` equation number.
struct MathLayoutResult {
  MathBox body{};
  MathBox tag{};
  bool has_tag{false};
};

/// Lay out a parsed TeX `MathDocument` in display (`$$`) or inline (`$`) mode using pure `TextMeasurer` metrics.
[[nodiscard]] MathLayoutResult
layout_math(const MathDocument& doc, float base_pt, bool display_mode, TextMeasurer& measurer);

/// Convenience entry point parsing and laying out raw TeX in one pure call.
[[nodiscard]] MathLayoutResult
layout_math(std::string_view tex, float base_pt, bool display_mode, TextMeasurer& measurer);

}  // namespace orangutan::vkui::math
