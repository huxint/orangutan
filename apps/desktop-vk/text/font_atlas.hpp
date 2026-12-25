#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "text/text_shaping.hpp"
#include "text/text_types.hpp"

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

/// FreeType2 + HarfBuzz glyph atlas, line shaper, and OpenType MATH query engine (zero UI/GPU dependencies).
/// Call `begin_frame()` once between frames so atlas recycling never invalidates UVs already emitted in a frame.
class FontAtlas {
public:
  static constexpr std::uint32_t kAtlasSize = 2048U;
  static constexpr std::uint32_t kDefaultAtlasWidth = 4096U;
  static constexpr std::uint32_t kDefaultAtlasHeight = 2048U;

  FontAtlas();
  ~FontAtlas();

  FontAtlas(const FontAtlas&) = delete;
  FontAtlas& operator=(const FontAtlas&) = delete;

  /// Initialize FreeType, HarfBuzz, embedded Inter/JetBrains Mono/STIX Two Math, and system CJK/symbol fallbacks.
  /// On failure, tears down all partial state cleanly and returns `false`.
  [[nodiscard]] bool init(float dpr = 1.0F, std::uint32_t max_texture_dim = 4096U);
  void set_dpr(float dpr);
  /// Recycle the atlas between frames if it overflowed or shelf space is nearly full; preserves UV stability mid-frame.
  void begin_frame();

  // Exact FreeType vertical metrics for optical alignment.
  [[nodiscard]] FontMetrics metrics(float size_pt, FontStyle style = FontStyle::regular);
  [[nodiscard]] float line_height(float size_pt) const noexcept {
    return size_pt * 1.48F;
  }
  [[nodiscard]] float line_height(float size_pt, FontStyle style);

  // HarfBuzz shaping, measurement, wrapping, and caret hit-testing.
  /// Returns a cached shaped line reference valid until evicted from the 4096-entry LRU or `set_dpr()`/`init()`.
  [[nodiscard]] const ShapedLine& shape_line(std::string_view utf8, float size_pt, FontStyle style);
  /// Rasterize and pack a single glyph into the R8 atlas; returns `nullptr` on failure, overflow, or oversized bitmap.
  [[nodiscard]] const GlyphEntry*
  rasterize_glyph(std::uint8_t face_key, std::uint32_t glyph_id, std::uint32_t px_size, std::uint8_t subpx_bin);
  [[nodiscard]] std::uint32_t pt_to_px(float size_pt) const noexcept;
  [[nodiscard]] std::uint32_t math_pt_to_px(float size_pt) const noexcept;
  [[nodiscard]] std::uint8_t math_face_id() const noexcept;
  [[nodiscard]] bool is_mono_face(std::uint8_t face_key) const noexcept;

  [[nodiscard]] float measure_text(std::string_view utf8, float size_pt, FontStyle style = FontStyle::regular);
  /// Wrap `utf8` into owned lines. Passing `max_width <= 20.0F` disables soft wrapping (splits on hard newlines only).
  [[nodiscard]] std::vector<WrappedLine>
  wrap_text(std::string_view utf8, float size_pt, float max_width, FontStyle style = FontStyle::regular);
  [[nodiscard]] TextBlockMetrics
  measure_wrapped(std::string_view utf8, float size_pt, float max_width, FontStyle style = FontStyle::regular);

  /// Zero-allocation traversal over wrapped lines of `utf8` (callback must not call `wrap_text` re-entrantly).
  template <typename Fn>
  void for_each_wrapped_line(std::string_view utf8, float size_pt, float max_width, FontStyle style, Fn&& on_line) {
    auto trampoline = [](const WrappedLineView& view, void* user) {
      (*static_cast<Fn*>(user))(view);
    };
    visit_wrapped_lines(utf8, size_pt, max_width, style, trampoline, &on_line);
  }

  /// Returns UTF-8 byte offset in [0, utf8.size()] nearest to local_x (never splits a codepoint).
  [[nodiscard]] std::size_t hit_test_x(std::string_view utf8, float size_pt, FontStyle style, float local_x);
  [[nodiscard]] std::size_t hit_test_x(std::string_view utf8, float size_pt, float local_x);
  [[nodiscard]] float caret_x_for_offset(std::string_view utf8,
                                         std::size_t byte_offset,
                                         float size_pt,
                                         FontStyle style = FontStyle::regular);

  // OpenType MATH table queries backed by embedded STIX Two Math (implemented in `text/math_font.cpp`).
  [[nodiscard]] bool has_math_font() const noexcept;
  [[nodiscard]] MathConstants math_constants(float size_pt);
  [[nodiscard]] std::uint32_t math_glyph_for_codepoint(char32_t cp, int script_level = 0);
  [[nodiscard]] MathGlyphMetrics math_glyph_metrics(std::uint32_t glyph_id, float size_pt);
  [[nodiscard]] std::vector<MathGlyphVariant> math_glyph_variants(std::uint32_t glyph_id, float size_pt, bool vertical);
  [[nodiscard]] MathGlyphAssembly math_glyph_assembly(std::uint32_t glyph_id, float size_pt, bool vertical);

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
    return std::min(1.0F, static_cast<float>(next_shelf_y_) / static_cast<float>(atlas_h_));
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
  struct Shelf {
    std::uint32_t y{0U};
    std::uint32_t h{0U};
    std::uint32_t pen_x{2U};
  };

  void reset_atlas();
  [[nodiscard]] bool pack_rect(std::uint32_t gw, std::uint32_t gh, std::uint32_t& out_x, std::uint32_t& out_y) noexcept;
  void visit_wrapped_lines(std::string_view utf8,
                           float size_pt,
                           float max_width,
                           FontStyle style,
                           void (*fn)(const WrappedLineView&, void*),
                           void* user);

  std::unique_ptr<Impl> impl_;
  float dpr_{1.0F};
  std::uint32_t atlas_w_{kDefaultAtlasWidth};
  std::uint32_t atlas_h_{kDefaultAtlasHeight};
  std::array<Shelf, 4> shelves_{};
  std::uint32_t next_shelf_y_{2U};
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
