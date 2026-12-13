#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "primitives.hpp"

namespace orangutan::vkui {

// Legacy role enum kept for Wave 1 compatibility; prefer FontStyle for new views.
enum class FontRole : std::uint8_t {
  ui = 0,
  ui_bold,
  display,
  mono,
};

enum class FontStyle : std::uint8_t {
  regular = 0,
  medium,
  semibold,
  bold,
  italic,
  bold_italic,
  mono,
};

[[nodiscard]] constexpr FontStyle role_to_style(FontRole role) noexcept {
  switch (role) {
    case FontRole::ui:
      return FontStyle::regular;
    case FontRole::ui_bold:
      return FontStyle::semibold;
    case FontRole::display:
      return FontStyle::bold;
    case FontRole::mono:
      return FontStyle::mono;
  }
  return FontStyle::regular;
}

struct FontMetrics {
  float ascent{0.0F};
  float descent{0.0F};
  float cap_height{0.0F};
  float x_height{0.0F};
  float line_height{0.0F};

  /// Baseline Y offset from box top so cap-height sits optically centered inside box_h.
  [[nodiscard]] constexpr float baseline_offset_for_center(float box_h) const noexcept {
    return (box_h + cap_height) * 0.5F;
  }

  /// Top-of-line Y offset from box top so cap-height sits optically centered inside box_h.
  [[nodiscard]] constexpr float top_offset_for_center(float box_h) const noexcept {
    return baseline_offset_for_center(box_h) - ascent;
  }
};

struct GlyphEntry {
  float u0{0.0F};
  float v0{0.0F};
  float u1{0.0F};
  float v1{0.0F};
  float bearing_x{0.0F};
  float bearing_y{0.0F};
  float width{0.0F};
  float height{0.0F};
  float advance{0.0F};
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

  // Primary multi-style text measurement, rendering, wrapping, and caret hit-testing.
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

  // Backward-compatible FontRole overloads.
  [[nodiscard]] float measure_line(std::string_view utf8, FontRole role, float size_pt);
  [[nodiscard]] TextBlockMetrics measure_wrapped(std::string_view utf8, FontRole role, float size_pt, float max_width);
  float draw_line(DrawList& dl,
                  float x,
                  float y_top,
                  std::string_view utf8,
                  FontRole role,
                  float size_pt,
                  Color color,
                  float max_width = 0.0F,
                  bool ellipsis = false);
  TextBlockMetrics draw_wrapped(DrawList& dl,
                                float x,
                                float y_top,
                                std::string_view utf8,
                                FontRole role,
                                float size_pt,
                                Color color,
                                float max_width);

  [[nodiscard]] bool dirty() const noexcept {
    return dirty_;
  }
  void clear_dirty() noexcept {
    dirty_ = false;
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
  [[nodiscard]] const GlyphEntry* get_glyph(FontStyle style, std::uint32_t px_size, char32_t cp);

  float dpr_{1.0F};
  std::uint32_t atlas_w_{kDefaultAtlasWidth};
  std::uint32_t atlas_h_{kDefaultAtlasHeight};
  std::uint32_t pen_x_{2U};
  std::uint32_t pen_y_{2U};
  std::uint32_t row_h_{0U};
  std::uint64_t generation_{1U};
  bool dirty_{true};
  std::vector<std::uint8_t> pixels_;
  std::unordered_map<std::uint64_t, GlyphEntry> cache_;
  std::unordered_map<std::uint64_t, FontMetrics> metrics_cache_;
};

}  // namespace orangutan::vkui
