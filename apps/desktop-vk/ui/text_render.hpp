#pragma once

#include <cstdint>
#include <string_view>

#include "text/font_atlas.hpp"
#include "ui/primitives.hpp"
#include "ui/stream_reveal.hpp"

namespace orangutan::vkui {

/// Non-owning per-run parameters for per-glyph streaming text reveal (zero heap allocation).
struct TextRevealRun {
  const StreamRevealTracker* tracker{nullptr};
  StreamRevealStyle style{StreamRevealStyle::blur_in};
  std::uint64_t doc_key{0ULL};
  std::uint32_t doc_plain_begin{0U};
  std::uint32_t doc_plain_end{0U};
  float now_sec{0.0F};
  bool map_span_linearly{false};
};

/// Render shaped UTF-8 text positioned by top-of-line Y; returns logical advance width.
float draw_text(DrawList& dl,
                FontAtlas& atlas,
                float x,
                float y_top,
                std::string_view utf8,
                float size_pt,
                Color color,
                FontStyle style = FontStyle::regular);

/// Render shaped UTF-8 text positioned by baseline Y; optional `max_width > 0` truncates with optional ellipsis.
float draw_text_baseline(DrawList& dl,
                         FontAtlas& atlas,
                         float x,
                         float baseline_y,
                         std::string_view utf8,
                         float size_pt,
                         Color color,
                         FontStyle style = FontStyle::regular,
                         float max_width = 0.0F,
                         bool ellipsis = false);

/// Render unbroken HarfBuzz-shaped UTF-8 text with per-glyph streaming reveal (falls back to 1-tap when settled).
float draw_text_baseline_reveal(DrawList& dl,
                                FontAtlas& atlas,
                                float x,
                                float baseline_y,
                                std::string_view utf8,
                                float size_pt,
                                Color color,
                                FontStyle style,
                                const TextRevealRun& reveal);

/// Render shaped UTF-8 text vertically centered by cap-height inside `[box_y, box_y + box_h]`.
float draw_text_centered_y(DrawList& dl,
                           FontAtlas& atlas,
                           float x,
                           float box_y,
                           float box_h,
                           std::string_view utf8,
                           float size_pt,
                           Color color,
                           FontStyle style = FontStyle::regular,
                           float max_width = 0.0F,
                           bool ellipsis = false);

/// Render shaped UTF-8 text at `y_top`, truncating with `"…"` to stay within `max_width`.
float draw_text_ellipsis(DrawList& dl,
                         FontAtlas& atlas,
                         float x,
                         float y_top,
                         float max_width,
                         std::string_view utf8,
                         float size_pt,
                         Color color,
                         FontStyle style = FontStyle::regular);

/// Zero-allocation wrapped text renderer returning total logical block metrics.
TextBlockMetrics draw_wrapped(DrawList& dl,
                              FontAtlas& atlas,
                              float x,
                              float y_top,
                              std::string_view utf8,
                              float size_pt,
                              Color color,
                              float max_width,
                              FontStyle style = FontStyle::regular);

/// Render a single STIX Two Math glyph by glyph ID at `(x, baseline_y)`.
void draw_math_glyph(DrawList& dl,
                     FontAtlas& atlas,
                     std::uint32_t glyph_id,
                     float x,
                     float baseline_y,
                     float size_pt,
                     Color color);

/// Render a single STIX Two Math glyph with streaming reveal (falls back to 1-tap `draw_math_glyph` when settled).
void draw_math_glyph_reveal(DrawList& dl,
                            FontAtlas& atlas,
                            std::uint32_t glyph_id,
                            float x,
                            float baseline_y,
                            float size_pt,
                            Color color,
                            std::uint64_t doc_key,
                            std::uint32_t doc_byte,
                            StreamRevealStyle style,
                            const GlyphRevealSample& sample);

}  // namespace orangutan::vkui
