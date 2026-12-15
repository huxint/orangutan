#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "text/text_shaping.hpp"
#include "text/text_types.hpp"
#include "ui/primitives.hpp"
#include "ui/stream_reveal.hpp"

namespace orangutan::vkui {

struct GlyphEntry {
  float u0{0.0F};
  float v0{0.0F};
  float u1{0.0F};
  float v1{0.0F};
  std::int32_t bitmap_left_px{0};
  std::int32_t bitmap_top_px{0};
  std::uint32_t bitmap_w_px{0};
  std::uint32_t bitmap_h_px{0};
};

struct TextBlockMetrics {
  float width{0.0F};
  float height{0.0F};
  std::size_t line_count{0};
};

struct WrappedLine {
  std::string text;
  std::size_t byte_start{0};
  std::size_t byte_end{0};
  float width{0.0F};
};

/// Non-owning per-run parameters for FontAtlas per-glyph streaming reveal (zero heap allocation).
struct TextRevealRun {
  const StreamRevealTracker* tracker{nullptr};
  StreamRevealStyle style{StreamRevealStyle::blur_in};
  std::uint64_t doc_key{0ULL};
  std::uint32_t doc_plain_begin{0U};
  std::uint32_t doc_plain_end{0U};
  float now_sec{0.0F};
  bool map_span_linearly{false};
};

class FontAtlas {
public:
  static constexpr std::uint32_t kAtlasSize = 2048U;
  static constexpr std::uint32_t kDefaultAtlasWidth = 4096U;
  static constexpr std::uint32_t kDefaultAtlasHeight = 2048U;

  FontAtlas();
  ~FontAtlas();

  FontAtlas(const FontAtlas&) = delete;
  FontAtlas& operator=(const FontAtlas&) = delete;

  bool init(float dpr = 1.0F, std::uint32_t max_texture_dim = 4096U);
  void set_dpr(float dpr);
  void begin_frame();

  // Exact FreeType vertical metrics for optical alignment.
  [[nodiscard]] FontMetrics metrics(float size_pt, FontStyle style = FontStyle::regular);
  [[nodiscard]] float line_height(float size_pt) const noexcept {
    return size_pt * 1.48F;
  }
  [[nodiscard]] float line_height(float size_pt, FontStyle style);

  // Primary HarfBuzz-shaped multi-style text measurement, rendering, wrapping, and caret hit-testing.
  [[nodiscard]] float measure_text(std::string_view utf8, float size_pt, FontStyle style = FontStyle::regular);
  float draw_text(DrawList& dl,
                  float x,
                  float y_top,
                  std::string_view utf8,
                  float size_pt,
                  Color color,
                  FontStyle style = FontStyle::regular);
  float draw_text_baseline(DrawList& dl,
                           float x,
                           float baseline_y,
                           std::string_view utf8,
                           float size_pt,
                           Color color,
                           FontStyle style = FontStyle::regular,
                           float max_width = 0.0F,
                           bool ellipsis = false);
  /// Shape `utf8` unbroken via HarfBuzz and render each glyph with per-glyph streaming reveal (1-tap when settled).
  float draw_text_baseline_reveal(DrawList& dl,
                                  float x,
                                  float baseline_y,
                                  std::string_view utf8,
                                  float size_pt,
                                  Color color,
                                  FontStyle style,
                                  const TextRevealRun& reveal);
  float draw_text_centered_y(DrawList& dl,
                             float x,
                             float box_y,
                             float box_h,
                             std::string_view utf8,
                             float size_pt,
                             Color color,
                             FontStyle style = FontStyle::regular,
                             float max_width = 0.0F,
                             bool ellipsis = false);
  float draw_text_ellipsis(DrawList& dl,
                           float x,
                           float y_top,
                           float max_width,
                           std::string_view utf8,
                           float size_pt,
                           Color color,
                           FontStyle style = FontStyle::regular);

  [[nodiscard]] std::vector<WrappedLine>
  wrap_text(std::string_view utf8, float size_pt, float max_width, FontStyle style = FontStyle::regular);
  [[nodiscard]] TextBlockMetrics
  measure_wrapped(std::string_view utf8, float size_pt, float max_width, FontStyle style = FontStyle::regular);
  TextBlockMetrics draw_wrapped(DrawList& dl,
                                float x,
                                float y_top,
                                std::string_view utf8,
                                float size_pt,
                                Color color,
                                float max_width,
                                FontStyle style = FontStyle::regular);

  /// Returns UTF-8 byte offset in [0, utf8.size()] nearest to local_x (never splits a codepoint).
  [[nodiscard]] std::size_t hit_test_x(std::string_view utf8, float size_pt, FontStyle style, float local_x);
  [[nodiscard]] std::size_t hit_test_x(std::string_view utf8, float size_pt, float local_x);
  [[nodiscard]] float caret_x_for_offset(std::string_view utf8,
                                         std::size_t byte_offset,
                                         float size_pt,
                                         FontStyle style = FontStyle::regular);

  // OpenType MATH table queries & direct glyph-ID rendering backed by embedded STIX Two Math.
  [[nodiscard]] bool has_math_font() const noexcept;
  [[nodiscard]] MathConstants math_constants(float size_pt);
  [[nodiscard]] std::uint32_t math_glyph_for_codepoint(char32_t cp, int script_level = 0);
  [[nodiscard]] MathGlyphMetrics math_glyph_metrics(std::uint32_t glyph_id, float size_pt);
  [[nodiscard]] std::vector<MathGlyphVariant>
  math_glyph_variants(std::uint32_t glyph_id, float size_pt, bool vertical);
  [[nodiscard]] MathGlyphAssembly math_glyph_assembly(std::uint32_t glyph_id, float size_pt, bool vertical);
  void draw_math_glyph(DrawList& dl,
                       std::uint32_t glyph_id,
                       float x,
                       float baseline_y,
                       float size_pt,
                       Color color);
  /// Render a single STIX Two Math glyph with streaming reveal (falls back to 1-tap `draw_math_glyph` when settled).
  void draw_math_glyph_reveal(DrawList& dl,
                              std::uint32_t glyph_id,
                              float x,
                              float baseline_y,
                              float size_pt,
                              Color color,
                              std::uint64_t doc_key,
                              std::uint32_t doc_byte,
                              StreamRevealStyle style,
                              const GlyphRevealSample& sample);

  [[nodiscard]] bool dirty() const noexcept {
    return dirty_;
  }
  [[nodiscard]] std::uint32_t dirty_row_start() const noexcept {
    return dirty_y0_;
  }
  [[nodiscard]] std::uint32_t dirty_row_end() const noexcept {
    return dirty_y1_;
  }
  void clear_dirty() noexcept {
    dirty_ = false;
    dirty_y0_ = atlas_h_;
    dirty_y1_ = 0U;
  }
  [[nodiscard]] bool atlas_overflowed() const noexcept {
    return atlas_overflowed_;
  }
  [[nodiscard]] std::size_t glyph_count() const noexcept {
    return cache_.size();
  }
  [[nodiscard]] float atlas_utilization() const noexcept {
    if (atlas_h_ == 0U) {
      return 0.0F;
    }
    return std::min(1.0F, static_cast<float>(pen_y_ + row_h_) / static_cast<float>(atlas_h_));
  }
  [[nodiscard]] const std::vector<std::uint8_t>& pixels() const noexcept {
    return pixels_;
  }
  [[nodiscard]] std::uint32_t width() const noexcept {
    return atlas_w_;
  }
  [[nodiscard]] std::uint32_t height() const noexcept {
    return atlas_h_;
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] float dpr() const noexcept {
    return dpr_;
  }

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  void reset_atlas();
  [[nodiscard]] const ShapedLine& shape_line(std::string_view utf8, float size_pt, FontStyle style);
  [[nodiscard]] const GlyphEntry*
  get_glyph_by_id(std::uint8_t face_key, std::uint32_t glyph_id, std::uint32_t px_size, std::uint8_t subpx_bin);
  void emit_shaped_glyph(DrawList& dl,
                         const ShapedGlyph& g,
                         float origin_x,
                         float baseline_y,
                         std::uint32_t px_size,
                         Color color,
                         float gamma);
  void emit_shaped_glyph_reveal(DrawList& dl,
                                const ShapedGlyph& g,
                                float origin_x,
                                float baseline_y,
                                std::uint32_t px_size,
                                Color color,
                                float gamma,
                                const GlyphRevealSample& sample,
                                bool emit_particles,
                                std::uint64_t doc_key,
                                std::uint32_t doc_byte);

  float dpr_{1.0F};
  std::uint32_t atlas_w_{kDefaultAtlasWidth};
  std::uint32_t atlas_h_{kDefaultAtlasHeight};
  std::uint32_t pen_x_{2U};
  std::uint32_t pen_y_{2U};
  std::uint32_t row_h_{0U};
  std::uint32_t dirty_y0_{0U};
  std::uint32_t dirty_y1_{kDefaultAtlasHeight};
  std::uint64_t generation_{1U};
  bool dirty_{true};
  bool atlas_overflowed_{false};
  std::vector<std::uint8_t> pixels_;
  std::unordered_map<std::uint64_t, GlyphEntry> cache_;
  std::unordered_map<std::uint64_t, FontMetrics> metrics_cache_;
};

}  // namespace orangutan::vkui
