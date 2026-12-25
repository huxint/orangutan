#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "doc/iui_layout.hpp"
#include "text/text_types.hpp"
#include "ui/theme.hpp"

namespace orangutan::vkui::iui {

/// Supported inline Markdown span styles inside Intelligent UI descriptions, subtitles, and bullets.
enum class RichStyle : std::uint8_t {
  plain = 0,
  bold,
  italic,
  code,
};

struct RichSpan {
  RichStyle style{RichStyle::plain};
  std::string text{};
};

/// Measured run within a single wrapped `RichLine`. `width` caches the final shaped advance in logical px.
struct StyledRun {
  RichStyle style{RichStyle::plain};
  std::string text{};
  float width{0.0F};
};

struct RichLine {
  std::vector<StyledRun> runs{};
  bool leading_space{true};  ///< False on non-space soft wraps (CJK or overlong tokens) to avoid copy-time spaces.
};

[[nodiscard]] constexpr FontStyle rich_font_style(RichStyle st) noexcept {
  switch (st) {
    case RichStyle::bold:
      return FontStyle::semibold;
    case RichStyle::italic:
      return FontStyle::italic;
    case RichStyle::code:
      return FontStyle::mono;
    case RichStyle::plain:
      return FontStyle::regular;
  }
  return FontStyle::regular;
}

[[nodiscard]] Color rich_color(RichStyle st, const IuiPalette& pal, Color base_color) noexcept;

/// Parse inline Markdown (`**bold**`, `*italic*`, `` `code` ``, and `\*` / `` \` `` escapes) into flat styled spans.
[[nodiscard]] std::vector<RichSpan> parse_inline_markdown(std::string_view input);

/// Wrap rich inline Markdown into styled lines bounded by `max_w` (clamped to >= 24px).
/// Measures each token once during breaking and finalizes each run's exact advance once per flushed line.
[[nodiscard]] std::vector<RichLine>
wrap_rich_text(TextMeasurer& measurer, std::string_view text, float pt, float max_w);

/// Truncate UTF-8 `text` with `"…"` to fit `max_w` via O(log L) binary search over codepoint boundaries.
/// Returns empty when `text` is empty, `max_w <= 6px`, or even `"…"` exceeds `max_w`.
[[nodiscard]] std::string
truncate_text(TextMeasurer& measurer, std::string_view text, float pt, FontStyle font, float max_w);

/// Compact human-readable number formatter for KPIs, chart ticks, and tooltips (bounded width for extreme magnitudes).
[[nodiscard]] std::string format_compact_number(double v, std::string_view unit = {}, bool fixed_one_decimal = false);

/// Emit one positioned `SceneLabel` and update `scene.plain` when `selectable` is true.
/// Passing `premeasured_w >= 0` avoids re-shaping text already measured by the caller.
void push_label(IuiScene& scene,
                TextMeasurer& measurer,
                float x,
                float y,
                float box_h,
                std::string text,
                float pt,
                FontStyle font,
                Color col,
                bool selectable = true,
                float premeasured_w = -1.0F);

/// Emit every `StyledRun` in `line` as selectable `SceneLabel`s, reusing cached `StyledRun::width`.
void push_rich_line(IuiScene& scene,
                    TextMeasurer& measurer,
                    float x,
                    float y,
                    float line_h,
                    const RichLine& line,
                    float pt,
                    const IuiPalette& pal,
                    Color base_color);

}  // namespace orangutan::vkui::iui
