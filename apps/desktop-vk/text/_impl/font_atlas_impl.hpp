#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <list>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb-ot.h>
#include <hb.h>

#include "text/font_atlas.hpp"

namespace orangutan::vkui {

inline constexpr std::uint8_t kNoFace = 0x7FU;
inline constexpr std::uint8_t kSyntheticItalicMask = 0x80U;
inline constexpr std::size_t kShapedCacheCapacity = 4096U;

struct FontMatch {
  std::string path{};
  FT_Long face_index{0};
};

struct FaceSlot {
  FT_Face ft{nullptr};
  hb_font_t* hb{nullptr};
  bool is_inter{false};
  bool is_mono{false};
  std::uint32_t current_px{0U};
};

struct ShapedKey {
  std::uint64_t h1{0};
  std::uint64_t h2{0};
  std::uint32_t len{0};
  std::uint16_t px{0};
  std::uint16_t pt_q16{0};
  std::uint8_t style{0};

  bool operator==(const ShapedKey&) const noexcept = default;
};

struct ShapedKeyHash {
  [[nodiscard]] std::size_t operator()(const ShapedKey& k) const noexcept {
    std::uint64_t h = k.h1 ^ (k.h2 * 0x9E3779B97F4A7C15ULL);
    h ^= (static_cast<std::uint64_t>(k.len) << 32U) | (static_cast<std::uint64_t>(k.px) << 16U) |
         static_cast<std::uint64_t>(k.pt_q16);
    h ^= static_cast<std::uint64_t>(k.style) * 0xD6E8FEB86659FD93ULL;
    h ^= h >> 33U;
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= h >> 33U;
    return static_cast<std::size_t>(h);
  }
};

[[nodiscard]] inline std::uint16_t quantize_pt_q16(float size_pt) noexcept {
  const float clamped = std::clamp(size_pt, 1.0F, 512.0F);
  return static_cast<std::uint16_t>(std::lround(clamped * 16.0F));
}

struct FontAtlas::Impl {
  FT_Library ft{nullptr};
  hb_buffer_t* hb_buf{nullptr};

  // All loaded faces indexed by 0..N-1 (fits in 7 bits; bit 7 is synthetic italic flag).
  std::vector<FaceSlot> faces;
  // Deduplication table mapping `(path, face_index)` to an existing face slot ID.
  struct LoadedFileFace {
    std::string path;
    FT_Long face_index{0};
    std::uint8_t id{kNoFace};
  };
  std::vector<LoadedFileFace> loaded_file_faces;

  // Primary embedded face IDs per FontStyle (Inter text opsz=14, plus JetBrains Mono).
  std::array<std::uint8_t, 7> primary{};
  // Lazy-created Inter display optical-size face IDs (opsz=32) used when px >= 20.
  std::array<std::uint8_t, 6> primary_display{};
  // Matching system CJK fallback face IDs per FontStyle.
  std::array<std::uint8_t, 7> cjk_fallback{};
  // Extra Unicode symbol fallback face ID via Fontconfig.
  std::uint8_t symbol_fallback{kNoFace};
  // Embedded STIX Two Math OpenType MATH face ID.
  std::uint8_t math_face{kNoFace};

  // Cached OpenType MATH tables/metrics keyed by pixel size or (px, glyph_id).
  std::unordered_map<std::uint32_t, MathConstants> math_constants_cache;
  std::unordered_map<std::uint64_t, MathGlyphMetrics> math_metrics_cache;
  std::unordered_map<std::uint64_t, std::uint32_t> math_cp_cache;

  // LRU cache of HarfBuzz-shaped lines.
  struct ShapedEntry {
    ShapedKey key{};
    ShapedLine line{};
  };
  std::list<ShapedEntry> shaped_lru;
  std::unordered_map<ShapedKey, std::list<ShapedEntry>::iterator, ShapedKeyHash> shaped_index;

  // Reusable scratch buffers for HarfBuzz shaping and line wrapping.
  struct ShapeRun {
    std::size_t start{0};
    std::size_t end{0};
    std::uint8_t face_key{kNoFace};
  };
  struct WrapClusterSpan {
    std::size_t byte_start{0};
    std::size_t byte_end{0};
    float x0{0.0F};
    float content_x1{0.0F};
    char32_t cp{0};
  };
  std::vector<ShapeRun> scratch_runs;
  std::vector<hb_feature_t> scratch_inter_features;
  std::vector<ByteSpan> scratch_tnum_ranges;
  std::vector<std::uint32_t> scratch_cjk_gaps;
  std::vector<WrapClusterSpan> scratch_clusters;

  Impl();
  ~Impl();

  std::uint8_t register_face(FT_Face face, bool is_inter, bool is_mono);
  std::uint8_t load_face(const FontMatch& match);
  std::uint8_t load_memory_face(std::span<const std::byte> data, float weight, float opsz, bool is_inter, bool is_mono);
  std::uint8_t primary_id_for(FontStyle style, std::uint32_t px);
  FaceSlot* face_slot(std::uint8_t face_id) noexcept;
  const FaceSlot* face_slot(std::uint8_t face_id) const noexcept;
  void ensure_face_px(FaceSlot& slot, std::uint32_t px) noexcept;
  void clear_shaping_cache();
  void shutdown();
};

}  // namespace orangutan::vkui
