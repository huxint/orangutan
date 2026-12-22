#include "text/font_atlas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <list>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include <hb-ft.h>
#include <hb-ot.h>
#include <hb.h>

#include "text/embedded_fonts.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint8_t kNoFace = 0x7FU;
constexpr std::uint8_t kSyntheticItalicMask = 0x80U;
constexpr std::size_t kShapedCacheCapacity = 4096U;

struct FontMatch {
  std::string path;
  long face_index{0};
};

[[nodiscard]] constexpr std::uint64_t
make_glyph_key(std::uint8_t face_key, std::uint8_t subpx_bin, std::uint32_t px, std::uint32_t glyph_id) noexcept {
  return (static_cast<std::uint64_t>(face_key) << 56U) |
         ((static_cast<std::uint64_t>(subpx_bin) & 0x3ULL) << 54U) |
         ((static_cast<std::uint64_t>(px) & 0x3FFFULL) << 40U) |
         static_cast<std::uint64_t>(glyph_id);
}

[[nodiscard]] constexpr std::uint64_t make_metrics_key(FontStyle style, std::uint32_t px) noexcept {
  return (static_cast<std::uint64_t>(style) << 32U) | static_cast<std::uint64_t>(px);
}

[[nodiscard]] std::uint32_t pt_to_px(float size_pt, float dpr) noexcept {
  return static_cast<std::uint32_t>(std::max(8.0F, std::round(size_pt * dpr)));
}

[[nodiscard]] std::uint32_t math_pt_to_px(float size_pt, float dpr) noexcept {
  return static_cast<std::uint32_t>(std::max(6.0F, std::round(size_pt * dpr)));
}

[[nodiscard]] std::uint64_t fnv1a_64(std::string_view s) noexcept {
  std::uint64_t h = 14695981039346656037ULL;
  for (const char ch : s) {
    h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
    h *= 1099511628211ULL;
  }
  return h;
}

[[nodiscard]] std::uint64_t fnv1a_salted_64(std::string_view s) noexcept {
  std::uint64_t h = 0x9E3779B97F4A7C15ULL ^ 14695981039346656037ULL;
  for (std::size_t i = s.size(); i > 0U; --i) {
    h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(s[i - 1U]));
    h *= 1099511628211ULL;
  }
  return h;
}

struct ShapedKey {
  std::uint64_t h1{0};
  std::uint64_t h2{0};
  std::uint32_t len{0};
  std::uint16_t px{0};
  std::uint8_t style{0};

  bool operator==(const ShapedKey&) const noexcept = default;
};

struct ShapedKeyHash {
  [[nodiscard]] std::size_t operator()(const ShapedKey& k) const noexcept {
    std::uint64_t h = k.h1 ^ (k.h2 * 0x9E3779B97F4A7C15ULL);
    h ^= (static_cast<std::uint64_t>(k.len) << 24U) | (static_cast<std::uint64_t>(k.px) << 8U) | k.style;
    h ^= h >> 33U;
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= h >> 33U;
    return static_cast<std::size_t>(h);
  }
};

[[nodiscard]] float text_gamma_for(Color color) noexcept {
  const float lum = 0.2126F * color.r + 0.7152F * color.g + 0.0722F * color.b;
  return lum > 0.55F ? 1.04F : 0.80F;
}

[[nodiscard]] FontMatch query_fontconfig(const char* pattern_str) {
  FontMatch result{};
  if (FcInit() == FcFalse) {
    return result;
  }
  FcPattern* pat = FcNameParse(reinterpret_cast<const FcChar8*>(pattern_str));
  if (pat == nullptr) {
    return result;
  }
  FcConfigSubstitute(nullptr, pat, FcMatchPattern);
  FcDefaultSubstitute(pat);
  FcResult res = FcResultNoMatch;
  FcPattern* match = FcFontMatch(nullptr, pat, &res);
  if (match != nullptr) {
    FcChar8* file = nullptr;
    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file != nullptr) {
      result.path = reinterpret_cast<const char*>(file);
    }
    int idx = 0;
    if (FcPatternGetInteger(match, FC_INDEX, 0, &idx) == FcResultMatch) {
      result.face_index = static_cast<long>(idx);
    }
    FcPatternDestroy(match);
  }
  FcPatternDestroy(pat);
  return result;
}

void apply_var_axes(FT_Library ft, FT_Face face, float weight, float opsz) {
  if (ft == nullptr || face == nullptr) {
    return;
  }
  FT_MM_Var* mm = nullptr;
  if (FT_Get_MM_Var(face, &mm) != 0 || mm == nullptr) {
    return;
  }
  std::vector<FT_Fixed> coords(mm->num_axis);
  for (FT_UInt i = 0U; i < mm->num_axis; ++i) {
    const FT_Var_Axis& axis = mm->axis[i];
    FT_Fixed val = axis.def;
    if (axis.tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
      val = static_cast<FT_Fixed>(std::lround(weight * 65536.0F));
    } else if (axis.tag == FT_MAKE_TAG('o', 'p', 's', 'z') && opsz > 0.0F) {
      val = static_cast<FT_Fixed>(std::lround(opsz * 65536.0F));
    }
    coords[i] = std::clamp(val, axis.minimum, axis.maximum);
  }
  FT_Set_Var_Design_Coordinates(face, static_cast<FT_UInt>(coords.size()), coords.data());
  FT_Done_MM_Var(ft, mm);
}

[[nodiscard]] constexpr float weight_for_style(FontStyle style) noexcept {
  switch (style) {
    case FontStyle::regular:
    case FontStyle::italic:
    case FontStyle::mono:
      return 400.0F;
    case FontStyle::medium:
      return 500.0F;
    case FontStyle::semibold:
      return 600.0F;
    case FontStyle::bold:
    case FontStyle::bold_italic:
      return 700.0F;
  }
  return 400.0F;
}

struct FaceSlot {
  FT_Face ft{nullptr};
  hb_font_t* hb{nullptr};
  bool is_inter{false};
  bool is_mono{false};
  std::uint32_t current_px{0U};
};

}  // namespace

struct FontAtlas::Impl {
  FT_Library ft{nullptr};
  hb_buffer_t* hb_buf{nullptr};

  // All loaded faces indexed by 0..N-1 (fits in 7 bits; bit 7 is synthetic italic flag).
  std::vector<FaceSlot> faces;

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

  // Reusable scratch buffers for HarfBuzz shaping and line wrapping (zero hot-path heap churn).
  struct ShapeRun {
    std::size_t start{0};
    std::size_t end{0};
    std::uint8_t face_key{kNoFace};
  };
  struct WrapClusterSpan {
    std::size_t byte_start{0};
    std::size_t byte_end{0};
    float x0{0.0F};
    float x1{0.0F};
    char32_t cp{0};
  };
  std::vector<ShapeRun> scratch_runs;
  std::vector<hb_feature_t> scratch_inter_features;
  std::vector<WrapClusterSpan> scratch_clusters;

  Impl() {
    primary.fill(kNoFace);
    primary_display.fill(kNoFace);
    cjk_fallback.fill(kNoFace);
  }

  std::uint8_t register_face(FT_Face face, bool is_inter, bool is_mono) {
    if (face == nullptr || faces.size() >= kNoFace) {
      if (face != nullptr) {
        FT_Done_Face(face);
      }
      return kNoFace;
    }
    hb_font_t* hb = hb_ft_font_create_referenced(face);
    if (hb != nullptr) {
      hb_ft_font_set_load_flags(hb, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT);
    }
    const auto id = static_cast<std::uint8_t>(faces.size());
    faces.push_back(FaceSlot{.ft = face, .hb = hb, .is_inter = is_inter, .is_mono = is_mono, .current_px = 0U});
    return id;
  }

  std::uint8_t load_face(const FontMatch& match) {
    if (match.path.empty() || ft == nullptr) {
      return kNoFace;
    }
    FT_Face face = nullptr;
    if (FT_New_Face(ft, match.path.c_str(), match.face_index, &face) != 0) {
      if (match.face_index != 0 && FT_New_Face(ft, match.path.c_str(), 0, &face) != 0) {
        return kNoFace;
      }
      if (face == nullptr) {
        return kNoFace;
      }
    }
    return register_face(face, false, false);
  }

  std::uint8_t load_memory_face(std::span<const std::byte> data, float weight, float opsz, bool is_inter, bool is_mono) {
    if (data.empty() || ft == nullptr) {
      return kNoFace;
    }
    FT_Face face = nullptr;
    if (FT_New_Memory_Face(ft,
                           reinterpret_cast<const FT_Byte*>(data.data()),
                           static_cast<FT_Long>(data.size()),
                           0,
                           &face) != 0 ||
        face == nullptr) {
      return kNoFace;
    }
    apply_var_axes(ft, face, weight, opsz);
    return register_face(face, is_inter, is_mono);
  }

  std::uint8_t primary_id_for(FontStyle style, std::uint32_t px) {
    const auto idx = static_cast<std::size_t>(style);
    if (idx >= primary.size()) {
      return kNoFace;
    }
    if (px >= 20U && idx < primary_display.size()) {
      if (primary_display[idx] == kNoFace) {
        const bool is_italic = (style == FontStyle::italic || style == FontStyle::bold_italic);
        const auto data = is_italic ? embedded_fonts::inter_variable_italic() : embedded_fonts::inter_variable();
        primary_display[idx] = load_memory_face(data, weight_for_style(style), 32.0F, true, false);
      }
      if (primary_display[idx] != kNoFace) {
        return primary_display[idx];
      }
    }
    return primary[idx];
  }

  FaceSlot* face_slot(std::uint8_t face_id) noexcept {
    const std::uint8_t slot_idx = static_cast<std::uint8_t>(face_id & 0x7FU);
    return slot_idx < faces.size() ? &faces[slot_idx] : nullptr;
  }

  void ensure_face_px(FaceSlot& slot, std::uint32_t px) noexcept {
    if (slot.current_px != px && slot.ft != nullptr) {
      FT_Set_Pixel_Sizes(slot.ft, 0U, px);
      if (slot.hb != nullptr) {
        hb_ft_font_changed(slot.hb);
      }
      slot.current_px = px;
    }
  }

  void clear_shaping_cache() {
    shaped_index.clear();
    shaped_lru.clear();
    math_constants_cache.clear();
    math_metrics_cache.clear();
  }

  void shutdown() {
    clear_shaping_cache();
    math_cp_cache.clear();
    if (hb_buf != nullptr) {
      hb_buffer_destroy(hb_buf);
      hb_buf = nullptr;
    }
    for (auto& slot : faces) {
      if (slot.hb != nullptr) {
        hb_font_destroy(slot.hb);
      }
      if (slot.ft != nullptr) {
        FT_Done_Face(slot.ft);
      }
    }
    faces.clear();
    primary.fill(kNoFace);
    primary_display.fill(kNoFace);
    cjk_fallback.fill(kNoFace);
    symbol_fallback = kNoFace;
    math_face = kNoFace;
    if (ft != nullptr) {
      FT_Done_FreeType(ft);
      ft = nullptr;
    }
  }
};

FontAtlas::FontAtlas() : impl_{std::make_unique<Impl>()}, pixels_(static_cast<std::size_t>(atlas_w_) * atlas_h_, 0U) {}

FontAtlas::~FontAtlas() {
  if (impl_) {
    impl_->shutdown();
  }
}

void FontAtlas::reset_atlas() {
  cache_.clear();
  std::ranges::fill(pixels_, std::uint8_t{0});
  pen_x_ = 2U;
  pen_y_ = 2U;
  row_h_ = 0U;
  dirty_y0_ = 0U;
  dirty_y1_ = atlas_h_;
  atlas_overflowed_ = false;
  ++generation_;
  dirty_ = true;
}

bool FontAtlas::init(float dpr, std::uint32_t max_texture_dim) {
  dpr_ = std::max(dpr, 0.5F);
  const std::uint32_t clamped_max = std::max(max_texture_dim, kAtlasSize);
  atlas_w_ = std::min(kDefaultAtlasWidth, clamped_max);
  atlas_h_ = std::min(kDefaultAtlasHeight, clamped_max);
  pixels_.assign(static_cast<std::size_t>(atlas_w_) * atlas_h_, 0U);
  cache_.clear();
  metrics_cache_.clear();
  pen_x_ = 2U;
  pen_y_ = 2U;
  row_h_ = 0U;
  dirty_y0_ = 0U;
  dirty_y1_ = atlas_h_;
  atlas_overflowed_ = false;
  dirty_ = true;

  if (impl_->ft != nullptr) {
    impl_->shutdown();
  }
  if (FT_Init_FreeType(&impl_->ft) != 0) {
    return false;
  }
  impl_->hb_buf = hb_buffer_create();

  // Load embedded Inter 4.1 variable faces (text opsz=14) and JetBrains Mono 2.304 variable face.
  const auto inter_up = embedded_fonts::inter_variable();
  const auto inter_it = embedded_fonts::inter_variable_italic();
  const auto jbm = embedded_fonts::jetbrains_mono_variable();

  const std::uint8_t sans_reg = impl_->load_memory_face(inter_up, 400.0F, 14.0F, true, false);
  const std::uint8_t sans_med = impl_->load_memory_face(inter_up, 500.0F, 14.0F, true, false);
  const std::uint8_t sans_semi = impl_->load_memory_face(inter_up, 600.0F, 14.0F, true, false);
  const std::uint8_t sans_bold = impl_->load_memory_face(inter_up, 700.0F, 14.0F, true, false);
  const std::uint8_t sans_italic = impl_->load_memory_face(inter_it, 400.0F, 14.0F, true, false);
  const std::uint8_t sans_bold_italic = impl_->load_memory_face(inter_it, 700.0F, 14.0F, true, false);
  const std::uint8_t mono = impl_->load_memory_face(jbm, 400.0F, 0.0F, false, true);
  impl_->math_face = impl_->load_memory_face(embedded_fonts::stix_two_math(), 400.0F, 0.0F, false, false);

  // Weight-matched system CJK fallback faces via Fontconfig (TTC subface index resolved automatically).
  const std::uint8_t cjk_reg = impl_->load_face(query_fontconfig("Noto Sans CJK SC:weight=regular"));
  const std::uint8_t cjk_med = impl_->load_face(query_fontconfig("Noto Sans CJK SC:weight=medium"));
  const std::uint8_t cjk_bold = impl_->load_face(query_fontconfig("Noto Sans CJK SC:weight=bold"));

  // System Unicode symbol fallback for symbols outside the embedded Latin/symbol subset.
  impl_->symbol_fallback = impl_->load_face(query_fontconfig("Noto Sans Symbols 2:weight=regular"));
  if (impl_->symbol_fallback == kNoFace) {
    impl_->symbol_fallback = impl_->load_face(query_fontconfig("Noto Sans Symbols:weight=regular"));
  }

  const std::uint8_t base_reg = (sans_reg != kNoFace) ? sans_reg : cjk_reg;
  if (base_reg == kNoFace) {
    return false;
  }

  auto fb = [](std::uint8_t f, std::uint8_t fallback) noexcept {
    return f != kNoFace ? f : fallback;
  };

  const std::uint8_t eff_med = fb(sans_med, base_reg);
  const std::uint8_t eff_semi = fb(sans_semi, eff_med);
  const std::uint8_t eff_bold = fb(sans_bold, eff_semi);
  const std::uint8_t eff_ital = fb(sans_italic, base_reg);
  const std::uint8_t eff_bital = fb(sans_bold_italic, eff_bold);
  const std::uint8_t eff_mono = fb(mono, base_reg);

  const std::uint8_t eff_cjk_reg = fb(cjk_reg, base_reg);
  const std::uint8_t eff_cjk_med = fb(cjk_med, eff_cjk_reg);
  const std::uint8_t eff_cjk_bold = fb(cjk_bold, eff_cjk_med);

  impl_->primary[static_cast<std::size_t>(FontStyle::regular)] = base_reg;
  impl_->primary[static_cast<std::size_t>(FontStyle::medium)] = eff_med;
  impl_->primary[static_cast<std::size_t>(FontStyle::semibold)] = eff_semi;
  impl_->primary[static_cast<std::size_t>(FontStyle::bold)] = eff_bold;
  impl_->primary[static_cast<std::size_t>(FontStyle::italic)] = eff_ital;
  impl_->primary[static_cast<std::size_t>(FontStyle::bold_italic)] = eff_bital;
  impl_->primary[static_cast<std::size_t>(FontStyle::mono)] = eff_mono;

  impl_->cjk_fallback[static_cast<std::size_t>(FontStyle::regular)] = eff_cjk_reg;
  impl_->cjk_fallback[static_cast<std::size_t>(FontStyle::medium)] = eff_cjk_med;
  impl_->cjk_fallback[static_cast<std::size_t>(FontStyle::semibold)] = eff_cjk_med;
  impl_->cjk_fallback[static_cast<std::size_t>(FontStyle::bold)] = eff_cjk_bold;
  impl_->cjk_fallback[static_cast<std::size_t>(FontStyle::italic)] = eff_cjk_reg;
  impl_->cjk_fallback[static_cast<std::size_t>(FontStyle::bold_italic)] = eff_cjk_bold;
  impl_->cjk_fallback[static_cast<std::size_t>(FontStyle::mono)] = eff_cjk_reg;

  return true;
}

void FontAtlas::set_dpr(float dpr) {
  const float clamped = std::max(dpr, 0.5F);
  if (std::abs(clamped - dpr_) < 0.02F) {
    return;
  }
  dpr_ = clamped;
  metrics_cache_.clear();
  if (impl_) {
    impl_->clear_shaping_cache();
  }
  reset_atlas();
}

void FontAtlas::begin_frame() {
  // Recycle between frames if the atlas overflowed mid-frame or shelf packing approaches capacity,
  // guaranteeing already-emitted glyph UVs are never invalidated mid-frame.
  if (atlas_overflowed_ || pen_y_ + row_h_ + 96U >= atlas_h_) {
    reset_atlas();
  }
}

FontMetrics FontAtlas::metrics(float size_pt, FontStyle style) {
  const std::uint32_t px = pt_to_px(size_pt, dpr_);
  const std::uint64_t key = make_metrics_key(style, px);
  if (const auto it = metrics_cache_.find(key); it != metrics_cache_.end()) {
    return it->second;
  }

  FontMetrics m{};
  m.ascent = size_pt * 0.96F;
  m.descent = size_pt * 0.24F;
  m.cap_height = size_pt * 0.72F;
  m.x_height = size_pt * 0.53F;
  m.line_height = size_pt * 1.48F;

  const std::uint8_t fid = impl_ ? impl_->primary_id_for(style, px) : kNoFace;
  if (FaceSlot* slot = impl_ ? impl_->face_slot(fid) : nullptr; slot != nullptr && slot->ft != nullptr) {
    impl_->ensure_face_px(*slot, px);
    FT_Face face = slot->ft;
    const float asc = static_cast<float>(face->size->metrics.ascender) / 64.0F / dpr_;
    const float desc = static_cast<float>(-face->size->metrics.descender) / 64.0F / dpr_;
    const float fh = static_cast<float>(face->size->metrics.height) / 64.0F / dpr_;
    if (asc > 0.0F) {
      m.ascent = asc;
    }
    if (desc > 0.0F) {
      m.descent = desc;
    }
    m.line_height = std::max(fh, size_pt * 1.46F);

    if (const FT_UInt h_idx = FT_Get_Char_Index(face, static_cast<FT_ULong>('H'));
        h_idx != 0U && FT_Load_Glyph(face, h_idx, FT_LOAD_NO_BITMAP) == 0) {
      const float cap = static_cast<float>(face->glyph->metrics.horiBearingY) / 64.0F / dpr_;
      if (cap > 1.0F) {
        m.cap_height = cap;
      }
    }
    if (const FT_UInt x_idx = FT_Get_Char_Index(face, static_cast<FT_ULong>('x'));
        x_idx != 0U && FT_Load_Glyph(face, x_idx, FT_LOAD_NO_BITMAP) == 0) {
      const float xh = static_cast<float>(face->glyph->metrics.horiBearingY) / 64.0F / dpr_;
      if (xh > 1.0F) {
        m.x_height = xh;
      }
    }
  }

  metrics_cache_.emplace(key, m);
  return m;
}

float FontAtlas::line_height(float size_pt, FontStyle style) {
  return metrics(size_pt, style).line_height;
}

const ShapedLine& FontAtlas::shape_line(std::string_view utf8, float size_pt, FontStyle style) {
  static const ShapedLine kEmpty{};
  if (utf8.empty() || !impl_ || impl_->hb_buf == nullptr) {
    return kEmpty;
  }

  const std::uint32_t px = pt_to_px(size_pt, dpr_);
  const ShapedKey key{
      .h1 = fnv1a_64(utf8),
      .h2 = fnv1a_salted_64(utf8),
      .len = static_cast<std::uint32_t>(utf8.size()),
      .px = static_cast<std::uint16_t>(std::min<std::uint32_t>(px, 0xFFFFU)),
      .style = static_cast<std::uint8_t>(style),
  };

  if (const auto it = impl_->shaped_index.find(key); it != impl_->shaped_index.end()) {
    impl_->shaped_lru.splice(impl_->shaped_lru.begin(), impl_->shaped_lru, it->second);
    return it->second->line;
  }

  ShapedLine result{};
  const auto style_idx = static_cast<std::size_t>(style);
  const std::uint8_t primary_id = impl_->primary_id_for(style, px);
  const std::uint8_t cjk_id = style_idx < impl_->cjk_fallback.size() ? impl_->cjk_fallback[style_idx] : kNoFace;
  const std::uint8_t sym_id = impl_->symbol_fallback;
  const bool wants_italic = (style == FontStyle::italic || style == FontStyle::bold_italic);

  auto pick_face_key = [&](char32_t cp) -> std::uint8_t {
    std::uint8_t chosen = primary_id;
    if (FaceSlot* ps = impl_->face_slot(primary_id);
        ps == nullptr || ps->ft == nullptr || FT_Get_Char_Index(ps->ft, static_cast<FT_ULong>(cp)) == 0U) {
      if (FaceSlot* cs = impl_->face_slot(cjk_id);
          cs != nullptr && cs->ft != nullptr && FT_Get_Char_Index(cs->ft, static_cast<FT_ULong>(cp)) != 0U) {
        chosen = cjk_id;
      } else if (FaceSlot* ss = impl_->face_slot(sym_id);
                 ss != nullptr && ss->ft != nullptr && FT_Get_Char_Index(ss->ft, static_cast<FT_ULong>(cp)) != 0U) {
        chosen = sym_id;
      }
    }
    if (chosen == kNoFace) {
      return kNoFace;
    }
    if (wants_italic) {
      if (FaceSlot* s = impl_->face_slot(chosen); s != nullptr && s->ft != nullptr &&
                                                  (s->ft->style_flags & FT_STYLE_FLAG_ITALIC) == 0) {
        chosen = static_cast<std::uint8_t>(chosen | kSyntheticItalicMask);
      }
    }
    return chosen;
  };

  // Segment UTF-8 into runs of identical face_key, skipping CR/LF.
  auto& runs = impl_->scratch_runs;
  runs.clear();
  bool has_non_ascii = false;
  bool has_digit = false;
  bool has_inter_run = false;
  std::size_t pos = 0;
  while (pos < utf8.size()) {
    char32_t cp = 0;
    const std::size_t len = decode_utf8_codepoint(utf8, pos, cp);
    if (len == 0U) {
      break;
    }
    if (cp >= 0x80U) {
      has_non_ascii = true;
    } else if (cp >= U'0' && cp <= U'9') {
      has_digit = true;
    }
    if (cp == U'\n' || cp == U'\r') {
      pos += len;
      continue;
    }
    const std::uint8_t fk = pick_face_key(cp);
    if (fk != kNoFace) {
      if (!runs.empty() && runs.back().face_key == fk && runs.back().end == pos) {
        runs.back().end = pos + len;
      } else {
        runs.push_back(Impl::ShapeRun{.start = pos, .end = pos + len, .face_key = fk});
        if (const FaceSlot* slot = impl_->face_slot(fk); slot != nullptr && slot->is_inter) {
          has_inter_run = true;
        }
      }
    }
    pos += len;
  }

  // OpenType feature sets: Inter disables calt globally and enables tnum on numeric spans (digits,
  // 03:47, 99.5, -4.2) so prose spaces & identifier hyphens (`file-write`) stay proportional;
  // Mono disables ligatures.
  static constexpr std::array<hb_feature_t, 2> kMonoFeatures = {{
      hb_feature_t{HB_TAG('c', 'a', 'l', 't'), 0U, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
      hb_feature_t{HB_TAG('l', 'i', 'g', 'a'), 0U, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
  }};

  auto& inter_features = impl_->scratch_inter_features;
  if (has_inter_run) {
    inter_features.clear();
    inter_features.push_back(
        hb_feature_t{HB_TAG('c', 'a', 'l', 't'), 0U, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
    if (has_digit) {
      const std::vector<ByteSpan> tnum_ranges = numeric_tnum_ranges(utf8);
      for (const ByteSpan& span : tnum_ranges) {
        inter_features.push_back(hb_feature_t{HB_TAG('t', 'n', 'u', 'm'), 1U, span.start, span.end});
      }
    }
  }

  const std::vector<std::uint32_t> gaps = has_non_ascii ? cjk_latin_gaps(utf8) : std::vector<std::uint32_t>{};
  std::size_t next_gap_idx = 0U;
  const float gap_logical = 0.20F * size_pt;
  const float tracking_logical = inter_tracking_em(size_pt) * size_pt;
  const float inv_64_dpr = 1.0F / (64.0F * dpr_);

  float pen_x = 0.0F;
  for (std::size_t r = 0U; r < runs.size(); ++r) {
    const Impl::ShapeRun& run = runs[r];
    FaceSlot* slot = impl_->face_slot(run.face_key);
    if (slot == nullptr || slot->hb == nullptr) {
      continue;
    }
    impl_->ensure_face_px(*slot, px);

    hb_buffer_t* buf = impl_->hb_buf;
    hb_buffer_reset(buf);
    hb_buffer_add_utf8(buf,
                       utf8.data(),
                       static_cast<int>(utf8.size()),
                       static_cast<unsigned int>(run.start),
                       static_cast<int>(run.end - run.start));
    hb_buffer_set_direction(buf, HB_DIRECTION_LTR);
    hb_buffer_guess_segment_properties(buf);

    if (slot->is_inter) {
      hb_shape(slot->hb, buf, inter_features.data(), static_cast<unsigned int>(inter_features.size()));
    } else if (slot->is_mono) {
      hb_shape(slot->hb, buf, kMonoFeatures.data(), static_cast<unsigned int>(kMonoFeatures.size()));
    } else {
      hb_shape(slot->hb, buf, nullptr, 0U);
    }

    unsigned int count = 0U;
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buf, &count);
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buf, &count);
    result.glyphs.reserve(result.glyphs.size() + count);

    for (unsigned int i = 0U; i < count; ++i) {
      const std::uint32_t cluster = infos[i].cluster;
      while (next_gap_idx < gaps.size() && gaps[next_gap_idx] < cluster) {
        ++next_gap_idx;
      }
      if (next_gap_idx < gaps.size() && gaps[next_gap_idx] == cluster) {
        pen_x += gap_logical;
        ++next_gap_idx;
      }

      float adv = static_cast<float>(positions[i].x_advance) * inv_64_dpr;
      // Apply Inter dynamic tracking between glyphs within an Inter run (not after the final glyph of the line).
      const bool has_next_glyph = (i + 1U < count) || (r + 1U < runs.size());
      if (slot->is_inter && has_next_glyph && adv > 0.0F) {
        adv = std::max(0.0F, adv + tracking_logical);
      }

      result.glyphs.push_back(ShapedGlyph{
          .glyph = infos[i].codepoint,
          .face = run.face_key,
          .x = pen_x,
          .x_offset = static_cast<float>(positions[i].x_offset) * inv_64_dpr,
          .y_offset = -static_cast<float>(positions[i].y_offset) * inv_64_dpr,
          .advance = adv,
          .cluster = cluster,
      });
      pen_x += adv;
    }
  }
  result.width = pen_x;

  if (impl_->shaped_lru.size() >= kShapedCacheCapacity) {
    const ShapedKey evict_key = impl_->shaped_lru.back().key;
    impl_->shaped_index.erase(evict_key);
    impl_->shaped_lru.pop_back();
  }
  impl_->shaped_lru.push_front(Impl::ShapedEntry{.key = key, .line = std::move(result)});
  impl_->shaped_index[key] = impl_->shaped_lru.begin();
  return impl_->shaped_lru.front().line;
}

const GlyphEntry*
FontAtlas::get_glyph_by_id(std::uint8_t face_key, std::uint32_t glyph_id, std::uint32_t px_size, std::uint8_t subpx_bin) {
  const std::uint64_t key = make_glyph_key(face_key, subpx_bin, px_size, glyph_id);
  if (const auto it = cache_.find(key); it != cache_.end()) {
    return &it->second;
  }

  FaceSlot* slot = impl_ ? impl_->face_slot(face_key) : nullptr;
  if (slot == nullptr || slot->ft == nullptr) {
    return nullptr;
  }
  impl_->ensure_face_px(*slot, px_size);
  FT_Face face = slot->ft;

  const bool synthetic_italic = (face_key & kSyntheticItalicMask) != 0U;
  FT_Error err = FT_Load_Glyph(face, glyph_id, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT);
  if (err == 0 && face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
    if (synthetic_italic) {
      FT_Matrix slant{0x10000L, 0x03666L, 0L, 0x10000L};
      FT_Outline_Transform(&face->glyph->outline, &slant);
    }
    if (subpx_bin != 0U) {
      // Shift outline by subpx_bin / 4 physical pixels (16 units in 26.6 fixed point).
      FT_Outline_Translate(&face->glyph->outline, static_cast<FT_Pos>(subpx_bin) * 16L, 0L);
    }
    err = FT_Render_Glyph(face->glyph, FT_RENDER_MODE_LIGHT);
  } else {
    err = FT_Load_Glyph(face, glyph_id, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT);
  }
  if (err != 0) {
    return nullptr;
  }

  const FT_GlyphSlot gslot = face->glyph;
  const FT_Bitmap& bmp = gslot->bitmap;
  const std::uint32_t gw = bmp.width;
  const std::uint32_t gh = bmp.rows;

  GlyphEntry entry{};
  entry.bitmap_left_px = gslot->bitmap_left;
  entry.bitmap_top_px = gslot->bitmap_top;
  entry.bitmap_w_px = gw;
  entry.bitmap_h_px = gh;

  if (gw > 0U && gh > 0U && gw + 4U < atlas_w_ && gh + 4U < atlas_h_) {
    if (pen_x_ + gw + 2U >= atlas_w_) {
      pen_x_ = 2U;
      pen_y_ += row_h_ + 2U;
      row_h_ = 0U;
    }
    if (pen_y_ + gh + 2U >= atlas_h_) {
      // Never reset mid-frame (would invalidate already-emitted glyph UVs); defer to next begin_frame().
      atlas_overflowed_ = true;
      return nullptr;
    }

    const std::ptrdiff_t pitch = bmp.pitch;
    for (std::uint32_t row = 0U; row < gh; ++row) {
      const std::uint8_t* src =
          pitch >= 0 ? (bmp.buffer + static_cast<std::size_t>(row) * static_cast<std::size_t>(pitch))
                     : (bmp.buffer + static_cast<std::size_t>(gh - 1U - row) * static_cast<std::size_t>(-pitch));
      std::uint8_t* dst = pixels_.data() + static_cast<std::size_t>(pen_y_ + row) * atlas_w_ + pen_x_;
      std::copy_n(src, gw, dst);
    }

    const float inv_w = 1.0F / static_cast<float>(atlas_w_);
    const float inv_h = 1.0F / static_cast<float>(atlas_h_);
    entry.u0 = static_cast<float>(pen_x_) * inv_w;
    entry.v0 = static_cast<float>(pen_y_) * inv_h;
    entry.u1 = static_cast<float>(pen_x_ + gw) * inv_w;
    entry.v1 = static_cast<float>(pen_y_ + gh) * inv_h;

    dirty_y0_ = std::min(dirty_y0_, pen_y_);
    dirty_y1_ = std::max(dirty_y1_, pen_y_ + gh);
    pen_x_ += gw + 2U;
    row_h_ = std::max(row_h_, gh);
    dirty_ = true;
  }

  auto [it, _] = cache_.emplace(key, entry);
  return &it->second;
}

void FontAtlas::emit_shaped_glyph(DrawList& dl,
                                  const ShapedGlyph& g,
                                  float origin_x,
                                  float baseline_y,
                                  std::uint32_t px_size,
                                  Color color,
                                  float gamma) {
  const float phys_x = (origin_x + g.x + g.x_offset) * dpr_;
  const float phys_y = (baseline_y + g.y_offset) * dpr_;

  const float q = std::floor(phys_x * 4.0F + 0.5F);
  const int int_phys_x = static_cast<int>(std::floor(q * 0.25F));
  const auto subpx_bin = static_cast<std::uint8_t>(static_cast<int>(q) - int_phys_x * 4);
  const int int_phys_y = static_cast<int>(std::round(phys_y));

  const GlyphEntry* entry = get_glyph_by_id(g.face, g.glyph, px_size, subpx_bin);
  if (entry == nullptr || entry->bitmap_w_px == 0U || entry->bitmap_h_px == 0U) {
    return;
  }

  const float inv_dpr = 1.0F / dpr_;
  const Rect r{
      static_cast<float>(int_phys_x + entry->bitmap_left_px) * inv_dpr,
      static_cast<float>(int_phys_y - entry->bitmap_top_px) * inv_dpr,
      static_cast<float>(entry->bitmap_w_px) * inv_dpr,
      static_cast<float>(entry->bitmap_h_px) * inv_dpr,
  };
  dl.glyph(r, entry->u0, entry->v0, entry->u1, entry->v1, color, gamma);
}

void FontAtlas::emit_shaped_glyph_reveal(DrawList& dl,
                                         const ShapedGlyph& g,
                                         float origin_x,
                                         float baseline_y,
                                         std::uint32_t px_size,
                                         Color color,
                                         float gamma,
                                         const GlyphRevealSample& sample,
                                         bool emit_particles,
                                         std::uint64_t doc_key,
                                         std::uint32_t doc_byte) {
  if (sample.settled) {
    emit_shaped_glyph(dl, g, origin_x, baseline_y, px_size, color, gamma);
    return;
  }

  const float phys_x = (origin_x + g.x + g.x_offset) * dpr_;
  const float phys_y = (baseline_y + g.y_offset) * dpr_;

  const float q = std::floor(phys_x * 4.0F + 0.5F);
  const int int_phys_x = static_cast<int>(std::floor(q * 0.25F));
  const auto subpx_bin = static_cast<std::uint8_t>(static_cast<int>(q) - int_phys_x * 4);
  const int int_phys_y = static_cast<int>(std::round(phys_y));

  const GlyphEntry* entry = get_glyph_by_id(g.face, g.glyph, px_size, subpx_bin);
  if (entry == nullptr || entry->bitmap_w_px == 0U || entry->bitmap_h_px == 0U) {
    return;
  }

  const float inv_dpr = 1.0F / dpr_;
  const Rect r{
      static_cast<float>(int_phys_x + entry->bitmap_left_px) * inv_dpr,
      static_cast<float>(int_phys_y - entry->bitmap_top_px) * inv_dpr,
      static_cast<float>(entry->bitmap_w_px) * inv_dpr,
      static_cast<float>(entry->bitmap_h_px) * inv_dpr,
  };

  if (sample.visible && sample.alpha > 0.002F) {
    const Color tinted = color.with_alpha(color.a * std::clamp(sample.alpha, 0.0F, 1.0F));
    dl.glyph_fx(r, entry->u0, entry->v0, entry->u1, entry->v1, tinted, sample.effect, sample.effect_param_px, gamma);
  }

  if (emit_particles && sample.age_sec > 0.0F) {
    const PixelParticleBatch batch =
        sample_pixel_trail_particles(doc_key, doc_byte, r.x, r.y, r.w, r.h, sample.age_sec);
    for (std::uint8_t pi = 0U; pi < batch.count; ++pi) {
      const PixelParticle& p = batch.items[pi];
      dl.rect(Rect{p.x, p.y, p.size, p.size}, 0.0F, color.with_alpha(color.a * p.alpha));
    }
  }
}

float FontAtlas::measure_text(std::string_view utf8, float size_pt, FontStyle style) {
  return shape_line(utf8, size_pt, style).width;
}

float FontAtlas::draw_text_baseline(DrawList& dl,
                                    float x,
                                    float baseline_y,
                                    std::string_view utf8,
                                    float size_pt,
                                    Color color,
                                    FontStyle style,
                                    float max_width,
                                    bool ellipsis) {
  if (utf8.empty()) {
    return 0.0F;
  }
  const std::uint32_t px = pt_to_px(size_pt, dpr_);
  const float gamma = text_gamma_for(color);
  const ShapedLine& shaped = shape_line(utf8, size_pt, style);

  if (max_width <= 0.0F || shaped.width <= max_width + 0.25F) {
    for (const auto& g : shaped.glyphs) {
      emit_shaped_glyph(dl, g, x, baseline_y, px, color, gamma);
    }
    return shaped.width;
  }

  const ShapedLine* ellipsis_line = ellipsis ? &shape_line("…", size_pt, style) : nullptr;
  const float ellipsis_w = ellipsis_line != nullptr ? ellipsis_line->width : 0.0F;
  const float limit = std::max(0.0F, max_width - ellipsis_w);

  // `shaped` stays valid in `shaped_lru` (`std::list` node stability; capacity 4096 >= 2).
  float drawn_w = 0.0F;
  std::size_t i = 0U;
  while (i < shaped.glyphs.size()) {
    const std::uint32_t cluster = shaped.glyphs[i].cluster;
    std::size_t j = i;
    float cluster_end_x = shaped.glyphs[i].x;
    while (j < shaped.glyphs.size() && shaped.glyphs[j].cluster == cluster) {
      cluster_end_x = shaped.glyphs[j].x + shaped.glyphs[j].advance;
      ++j;
    }
    if (cluster_end_x > limit + 0.01F) {
      break;
    }
    for (std::size_t k = i; k < j; ++k) {
      emit_shaped_glyph(dl, shaped.glyphs[k], x, baseline_y, px, color, gamma);
    }
    drawn_w = cluster_end_x;
    i = j;
  }

  if (ellipsis_line != nullptr) {
    for (const auto& g : ellipsis_line->glyphs) {
      emit_shaped_glyph(dl, g, x + drawn_w, baseline_y, px, color, gamma);
    }
    drawn_w += ellipsis_line->width;
  }
  return drawn_w;
}

float FontAtlas::draw_text_baseline_reveal(DrawList& dl,
                                           float x,
                                           float baseline_y,
                                           std::string_view utf8,
                                           float size_pt,
                                           Color color,
                                           FontStyle style,
                                           const TextRevealRun& reveal) {
  if (utf8.empty()) {
    return 0.0F;
  }
  if (reveal.tracker == nullptr || reveal.doc_plain_end <= reveal.doc_plain_begin ||
      !reveal.tracker->has_unsettled_in_range(reveal.doc_plain_begin, reveal.doc_plain_end, reveal.now_sec, reveal.style)) {
    return draw_text_baseline(dl, x, baseline_y, utf8, size_pt, color, style);
  }

  const std::uint32_t px = pt_to_px(size_pt, dpr_);
  const float gamma = text_gamma_for(color);
  const ShapedLine& shaped = shape_line(utf8, size_pt, style);
  const std::uint32_t span = std::max<std::uint32_t>(1U, reveal.doc_plain_end - reveal.doc_plain_begin);
  const std::size_t glyph_count = std::max<std::size_t>(1U, shaped.glyphs.size());

  bool has_prev_cluster = false;
  std::uint32_t prev_cluster = 0U;
  for (std::size_t gi = 0U; gi < shaped.glyphs.size(); ++gi) {
    const ShapedGlyph& g = shaped.glyphs[gi];
    const std::uint32_t local_off = reveal.map_span_linearly
                                        ? static_cast<std::uint32_t>((gi * static_cast<std::size_t>(span)) / glyph_count)
                                        : std::min<std::uint32_t>(g.cluster, span - 1U);
    const std::uint32_t doc_byte = reveal.doc_plain_begin + local_off;
    const GlyphRevealSample sample = reveal.tracker->sample(doc_byte, reveal.now_sec, reveal.style);
    const bool distinct_cluster = !has_prev_cluster || g.cluster != prev_cluster;
    has_prev_cluster = true;
    prev_cluster = g.cluster;

    if (sample.settled) {
      emit_shaped_glyph(dl, g, x, baseline_y, px, color, gamma);
    } else {
      const bool emit_particles = (reveal.style == StreamRevealStyle::pixel_trail) && distinct_cluster;
      emit_shaped_glyph_reveal(dl, g, x, baseline_y, px, color, gamma, sample, emit_particles, reveal.doc_key, doc_byte);
    }
  }
  return shaped.width;
}

float FontAtlas::draw_text(DrawList& dl,
                           float x,
                           float y_top,
                           std::string_view utf8,
                           float size_pt,
                           Color color,
                           FontStyle style) {
  const auto m = metrics(size_pt, style);
  return draw_text_baseline(dl, x, y_top + m.ascent, utf8, size_pt, color, style);
}

float FontAtlas::draw_text_centered_y(DrawList& dl,
                                      float x,
                                      float box_y,
                                      float box_h,
                                      std::string_view utf8,
                                      float size_pt,
                                      Color color,
                                      FontStyle style,
                                      float max_width,
                                      bool ellipsis) {
  const auto m = metrics(size_pt, style);
  return draw_text_baseline(dl,
                            x,
                            box_y + m.baseline_offset_for_center(box_h),
                            utf8,
                            size_pt,
                            color,
                            style,
                            max_width,
                            ellipsis);
}

float FontAtlas::draw_text_ellipsis(DrawList& dl,
                                    float x,
                                    float y_top,
                                    float max_width,
                                    std::string_view utf8,
                                    float size_pt,
                                    Color color,
                                    FontStyle style) {
  const auto m = metrics(size_pt, style);
  return draw_text_baseline(dl, x, y_top + m.ascent, utf8, size_pt, color, style, max_width, true);
}

std::vector<WrappedLine> FontAtlas::wrap_text(std::string_view utf8, float size_pt, float max_width, FontStyle style) {
  std::vector<WrappedLine> lines;
  if (utf8.empty()) {
    lines.push_back(WrappedLine{.text = {}, .byte_start = 0, .byte_end = 0, .width = 0.0F});
    return lines;
  }

  const float limit = max_width > 20.0F ? max_width : 100000.0F;

  // Split by explicit hard newlines first, then wrap each hard line using its HarfBuzz-shaped cluster widths.
  std::size_t seg_start = 0U;
  while (seg_start <= utf8.size()) {
    const std::size_t nl = utf8.find('\n', seg_start);
    const std::size_t raw_end = (nl == std::string_view::npos) ? utf8.size() : nl;
    std::size_t seg_end = raw_end;
    if (seg_end > seg_start && utf8[seg_end - 1U] == '\r') {
      --seg_end;
    }

    const std::string_view hard_line = utf8.substr(seg_start, seg_end - seg_start);
    if (hard_line.empty()) {
      lines.push_back(WrappedLine{.text = {}, .byte_start = seg_start, .byte_end = seg_start, .width = 0.0F});
    } else {
      const ShapedLine& full_shaped = shape_line(hard_line, size_pt, style);
      if (full_shaped.width <= limit) {
        lines.push_back(WrappedLine{
            .text = std::string{hard_line},
            .byte_start = seg_start,
            .byte_end = seg_end,
            .width = full_shaped.width,
        });
      } else {
        // Extract cluster spans once for this hard line (reusing Impl scratch storage).
        auto& clusters = impl_->scratch_clusters;
        clusters.clear();
        clusters.reserve(full_shaped.glyphs.size());
        std::size_t gi = 0U;
        while (gi < full_shaped.glyphs.size()) {
          const std::uint32_t c_start = full_shaped.glyphs[gi].cluster;
          const float cx0 = full_shaped.glyphs[gi].x;
          while (gi < full_shaped.glyphs.size() && full_shaped.glyphs[gi].cluster == c_start) {
            ++gi;
          }
          const std::size_t c_end =
              (gi < full_shaped.glyphs.size()) ? static_cast<std::size_t>(full_shaped.glyphs[gi].cluster) : hard_line.size();
          const float cx1 = (gi < full_shaped.glyphs.size()) ? full_shaped.glyphs[gi].x : full_shaped.width;
          char32_t cp = 0;
          static_cast<void>(decode_utf8_codepoint(hard_line, c_start, cp));
          clusters.push_back(Impl::WrapClusterSpan{
              .byte_start = c_start, .byte_end = c_end, .x0 = cx0, .x1 = cx1, .cp = cp});
        }

        std::size_t line_ci = 0U;
        while (line_ci < clusters.size()) {
          const float base_x = clusters[line_ci].x0;
          std::size_t end_ci = line_ci;
          std::size_t last_space_ci = std::string_view::npos;
          while (end_ci < clusters.size()) {
            const float w = clusters[end_ci].x1 - base_x;
            if (end_ci > line_ci && w > limit) {
              break;
            }
            if (clusters[end_ci].cp == U' ') {
              last_space_ci = end_ci;
            }
            ++end_ci;
          }

          if (end_ci == clusters.size()) {
            const std::size_t b0 = clusters[line_ci].byte_start;
            const std::string_view slice = hard_line.substr(b0);
            lines.push_back(WrappedLine{
                .text = std::string{slice},
                .byte_start = seg_start + b0,
                .byte_end = seg_end,
                .width = measure_text(slice, size_pt, style),
            });
            break;
          }

          // Prefer breaking at the last space past 1/3 of the current line for non-CJK overflow.
          const bool overflow_cjk = is_cjk_or_wide(clusters[end_ci].cp);
          std::size_t emit_end_byte = clusters[end_ci].byte_start;
          std::size_t next_ci = end_ci;
          if (!overflow_cjk && last_space_ci != std::string_view::npos &&
              (last_space_ci - line_ci) > (end_ci - line_ci) / 3U) {
            emit_end_byte = clusters[last_space_ci].byte_start;
            next_ci = last_space_ci + 1U;
          }

          const std::size_t b0 = clusters[line_ci].byte_start;
          const std::string_view slice = hard_line.substr(b0, emit_end_byte - b0);
          lines.push_back(WrappedLine{
              .text = std::string{slice},
              .byte_start = seg_start + b0,
              .byte_end = seg_start + emit_end_byte,
              .width = measure_text(slice, size_pt, style),
          });
          line_ci = next_ci;
        }
      }
    }

    if (nl == std::string_view::npos) {
      break;
    }
    seg_start = nl + 1U;
  }

  return lines;
}

TextBlockMetrics FontAtlas::measure_wrapped(std::string_view utf8, float size_pt, float max_width, FontStyle style) {
  const auto lines = wrap_text(utf8, size_pt, max_width, style);
  float max_w = 0.0F;
  for (const auto& l : lines) {
    max_w = std::max(max_w, l.width);
  }
  const float lh = metrics(size_pt, style).line_height;
  return TextBlockMetrics{
      .width = max_w,
      .height = static_cast<float>(lines.size()) * lh,
      .line_count = lines.size(),
  };
}

TextBlockMetrics FontAtlas::draw_wrapped(DrawList& dl,
                                         float x,
                                         float y_top,
                                         std::string_view utf8,
                                         float size_pt,
                                         Color color,
                                         float max_width,
                                         FontStyle style) {
  const auto lines = wrap_text(utf8, size_pt, max_width, style);
  const auto m = metrics(size_pt, style);
  float max_w = 0.0F;
  float baseline = y_top + m.ascent;
  for (const auto& line : lines) {
    const float lw = draw_text_baseline(dl, x, baseline, line.text, size_pt, color, style);
    max_w = std::max(max_w, lw);
    baseline += m.line_height;
  }
  return TextBlockMetrics{
      .width = max_w,
      .height = static_cast<float>(lines.size()) * m.line_height,
      .line_count = lines.size(),
  };
}

std::size_t FontAtlas::hit_test_x(std::string_view utf8, float size_pt, FontStyle style, float local_x) {
  if (local_x <= 0.0F || utf8.empty()) {
    return 0U;
  }
  const ShapedLine& shaped = shape_line(utf8, size_pt, style);
  return shaped_hit_test_x(shaped, utf8, local_x);
}

std::size_t FontAtlas::hit_test_x(std::string_view utf8, float size_pt, float local_x) {
  return hit_test_x(utf8, size_pt, FontStyle::regular, local_x);
}

float FontAtlas::caret_x_for_offset(std::string_view utf8, std::size_t byte_offset, float size_pt, FontStyle style) {
  if (byte_offset == 0U || utf8.empty()) {
    return 0.0F;
  }
  const ShapedLine& shaped = shape_line(utf8, size_pt, style);
  return shaped_caret_x(shaped, utf8, byte_offset);
}

bool FontAtlas::has_math_font() const noexcept {
  if (!impl_ || impl_->math_face == kNoFace) {
    return false;
  }
  const FaceSlot* slot = impl_->face_slot(impl_->math_face);
  return slot != nullptr && slot->hb != nullptr && hb_ot_math_has_data(hb_font_get_face(slot->hb)) != 0;
}

MathConstants FontAtlas::math_constants(float size_pt) {
  const std::uint32_t px = math_pt_to_px(size_pt, dpr_);
  if (impl_) {
    if (const auto it = impl_->math_constants_cache.find(px); it != impl_->math_constants_cache.end()) {
      return it->second;
    }
  }
  MathConstants mc = MathConstants::default_for_pt(size_pt);
  FaceSlot* slot = (impl_ && impl_->math_face != kNoFace) ? impl_->face_slot(impl_->math_face) : nullptr;
  if (slot == nullptr || slot->hb == nullptr || hb_ot_math_has_data(hb_font_get_face(slot->hb)) == 0) {
    return mc;
  }

  impl_->ensure_face_px(*slot, px);
  hb_font_t* hb = slot->hb;
  const float inv_64_dpr = 1.0F / (64.0F * dpr_);
  auto get_dist = [hb, inv_64_dpr](hb_ot_math_constant_t c) noexcept -> float {
    return static_cast<float>(hb_ot_math_get_constant(hb, c)) * inv_64_dpr;
  };
  auto get_pct = [hb](hb_ot_math_constant_t c, float fallback) noexcept -> float {
    const hb_position_t v = hb_ot_math_get_constant(hb, c);
    return (v > 0 && v <= 200) ? (static_cast<float>(v) * 0.01F) : fallback;
  };

  mc.axis_height = get_dist(HB_OT_MATH_CONSTANT_AXIS_HEIGHT);
  mc.accent_base_height = get_dist(HB_OT_MATH_CONSTANT_ACCENT_BASE_HEIGHT);
  mc.flattened_accent_base_height = get_dist(HB_OT_MATH_CONSTANT_FLATTENED_ACCENT_BASE_HEIGHT);
  mc.display_operator_min_height = get_dist(HB_OT_MATH_CONSTANT_DISPLAY_OPERATOR_MIN_HEIGHT);
  mc.script_scale = get_pct(HB_OT_MATH_CONSTANT_SCRIPT_PERCENT_SCALE_DOWN, 0.70F);
  mc.script_script_scale = get_pct(HB_OT_MATH_CONSTANT_SCRIPT_SCRIPT_PERCENT_SCALE_DOWN, 0.55F);

  mc.sub_shift_down = get_dist(HB_OT_MATH_CONSTANT_SUBSCRIPT_SHIFT_DOWN);
  mc.sub_top_max = get_dist(HB_OT_MATH_CONSTANT_SUBSCRIPT_TOP_MAX);
  mc.sub_baseline_drop_min = get_dist(HB_OT_MATH_CONSTANT_SUBSCRIPT_BASELINE_DROP_MIN);
  mc.sup_shift_up = get_dist(HB_OT_MATH_CONSTANT_SUPERSCRIPT_SHIFT_UP);
  mc.sup_shift_up_cramped = get_dist(HB_OT_MATH_CONSTANT_SUPERSCRIPT_SHIFT_UP_CRAMPED);
  mc.sup_bottom_min = get_dist(HB_OT_MATH_CONSTANT_SUPERSCRIPT_BOTTOM_MIN);
  mc.sup_baseline_drop_max = get_dist(HB_OT_MATH_CONSTANT_SUPERSCRIPT_BASELINE_DROP_MAX);
  mc.sub_sup_gap_min = get_dist(HB_OT_MATH_CONSTANT_SUB_SUPERSCRIPT_GAP_MIN);
  mc.sup_bottom_max_with_sub = get_dist(HB_OT_MATH_CONSTANT_SUPERSCRIPT_BOTTOM_MAX_WITH_SUBSCRIPT);
  mc.space_after_script = get_dist(HB_OT_MATH_CONSTANT_SPACE_AFTER_SCRIPT);

  mc.upper_limit_gap_min = get_dist(HB_OT_MATH_CONSTANT_UPPER_LIMIT_GAP_MIN);
  mc.upper_limit_baseline_rise_min = get_dist(HB_OT_MATH_CONSTANT_UPPER_LIMIT_BASELINE_RISE_MIN);
  mc.lower_limit_gap_min = get_dist(HB_OT_MATH_CONSTANT_LOWER_LIMIT_GAP_MIN);
  mc.lower_limit_baseline_drop_min = get_dist(HB_OT_MATH_CONSTANT_LOWER_LIMIT_BASELINE_DROP_MIN);

  mc.stack_top_shift_up = get_dist(HB_OT_MATH_CONSTANT_STACK_TOP_SHIFT_UP);
  mc.stack_top_display_shift_up = get_dist(HB_OT_MATH_CONSTANT_STACK_TOP_DISPLAY_STYLE_SHIFT_UP);
  mc.stack_bottom_shift_down = get_dist(HB_OT_MATH_CONSTANT_STACK_BOTTOM_SHIFT_DOWN);
  mc.stack_bottom_display_shift_down = get_dist(HB_OT_MATH_CONSTANT_STACK_BOTTOM_DISPLAY_STYLE_SHIFT_DOWN);
  mc.stack_gap_min = get_dist(HB_OT_MATH_CONSTANT_STACK_GAP_MIN);
  mc.stack_display_gap_min = get_dist(HB_OT_MATH_CONSTANT_STACK_DISPLAY_STYLE_GAP_MIN);

  mc.fraction_num_shift_up = get_dist(HB_OT_MATH_CONSTANT_FRACTION_NUMERATOR_SHIFT_UP);
  mc.fraction_num_display_shift_up = get_dist(HB_OT_MATH_CONSTANT_FRACTION_NUMERATOR_DISPLAY_STYLE_SHIFT_UP);
  mc.fraction_denom_shift_down = get_dist(HB_OT_MATH_CONSTANT_FRACTION_DENOMINATOR_SHIFT_DOWN);
  mc.fraction_denom_display_shift_down = get_dist(HB_OT_MATH_CONSTANT_FRACTION_DENOMINATOR_DISPLAY_STYLE_SHIFT_DOWN);
  mc.fraction_num_gap_min = get_dist(HB_OT_MATH_CONSTANT_FRACTION_NUMERATOR_GAP_MIN);
  mc.fraction_num_display_gap_min = get_dist(HB_OT_MATH_CONSTANT_FRACTION_NUM_DISPLAY_STYLE_GAP_MIN);
  mc.fraction_rule_thickness = std::max(0.85F, get_dist(HB_OT_MATH_CONSTANT_FRACTION_RULE_THICKNESS));
  mc.fraction_denom_gap_min = get_dist(HB_OT_MATH_CONSTANT_FRACTION_DENOMINATOR_GAP_MIN);
  mc.fraction_denom_display_gap_min = get_dist(HB_OT_MATH_CONSTANT_FRACTION_DENOM_DISPLAY_STYLE_GAP_MIN);

  mc.radical_vertical_gap = get_dist(HB_OT_MATH_CONSTANT_RADICAL_VERTICAL_GAP);
  mc.radical_display_vertical_gap = get_dist(HB_OT_MATH_CONSTANT_RADICAL_DISPLAY_STYLE_VERTICAL_GAP);
  mc.radical_rule_thickness = std::max(0.85F, get_dist(HB_OT_MATH_CONSTANT_RADICAL_RULE_THICKNESS));
  mc.radical_extra_ascender = get_dist(HB_OT_MATH_CONSTANT_RADICAL_EXTRA_ASCENDER);
  mc.radical_kern_before_degree = get_dist(HB_OT_MATH_CONSTANT_RADICAL_KERN_BEFORE_DEGREE);
  mc.radical_kern_after_degree = get_dist(HB_OT_MATH_CONSTANT_RADICAL_KERN_AFTER_DEGREE);
  mc.radical_degree_bottom_raise_percent =
      get_pct(HB_OT_MATH_CONSTANT_RADICAL_DEGREE_BOTTOM_RAISE_PERCENT, 0.55F);

  mc.overbar_vertical_gap = get_dist(HB_OT_MATH_CONSTANT_OVERBAR_VERTICAL_GAP);
  mc.overbar_rule_thickness = std::max(0.85F, get_dist(HB_OT_MATH_CONSTANT_OVERBAR_RULE_THICKNESS));
  mc.overbar_extra_ascender = get_dist(HB_OT_MATH_CONSTANT_OVERBAR_EXTRA_ASCENDER);
  mc.underbar_vertical_gap = get_dist(HB_OT_MATH_CONSTANT_UNDERBAR_VERTICAL_GAP);
  mc.underbar_rule_thickness = std::max(0.85F, get_dist(HB_OT_MATH_CONSTANT_UNDERBAR_RULE_THICKNESS));
  mc.underbar_extra_descender = get_dist(HB_OT_MATH_CONSTANT_UNDERBAR_EXTRA_DESCENDER);

  mc.min_connector_overlap_v =
      static_cast<float>(hb_ot_math_get_min_connector_overlap(hb, HB_DIRECTION_TTB)) * inv_64_dpr;
  mc.min_connector_overlap_h =
      static_cast<float>(hb_ot_math_get_min_connector_overlap(hb, HB_DIRECTION_LTR)) * inv_64_dpr;

  impl_->math_constants_cache.emplace(px, mc);
  return mc;
}

std::uint32_t FontAtlas::math_glyph_for_codepoint(char32_t cp, int script_level) {
  FaceSlot* slot = (impl_ && impl_->math_face != kNoFace) ? impl_->face_slot(impl_->math_face) : nullptr;
  if (slot == nullptr || slot->ft == nullptr) {
    return 0U;
  }
  const int clamped_lvl = std::clamp(script_level, 0, 2);
  const std::uint64_t key = (static_cast<std::uint64_t>(cp) << 2U) | static_cast<std::uint64_t>(clamped_lvl);
  if (const auto it = impl_->math_cp_cache.find(key); it != impl_->math_cp_cache.end()) {
    return it->second;
  }

  std::uint32_t gid = static_cast<std::uint32_t>(FT_Get_Char_Index(slot->ft, static_cast<FT_ULong>(cp)));
  if (gid != 0U && clamped_lvl > 0 && slot->hb != nullptr && impl_->hb_buf != nullptr) {
    hb_buffer_t* buf = impl_->hb_buf;
    hb_buffer_reset(buf);
    const hb_codepoint_t hcp = static_cast<hb_codepoint_t>(cp);
    hb_buffer_add_codepoints(buf, &hcp, 1, 0, 1);
    hb_buffer_set_direction(buf, HB_DIRECTION_LTR);
    hb_buffer_set_script(buf, HB_SCRIPT_MATH);
    const hb_feature_t ssty{HB_TAG('s', 's', 't', 'y'),
                            static_cast<unsigned int>(clamped_lvl),
                            HB_FEATURE_GLOBAL_START,
                            HB_FEATURE_GLOBAL_END};
    hb_shape(slot->hb, buf, &ssty, 1U);
    unsigned int count = 0U;
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buf, &count);
    if (count == 1U && infos[0].codepoint != 0U) {
      gid = infos[0].codepoint;
    }
  }

  impl_->math_cp_cache.emplace(key, gid);
  return gid;
}

MathGlyphMetrics FontAtlas::math_glyph_metrics(std::uint32_t glyph_id, float size_pt) {
  MathGlyphMetrics gm{.glyph_id = glyph_id};
  FaceSlot* slot = (impl_ && impl_->math_face != kNoFace) ? impl_->face_slot(impl_->math_face) : nullptr;
  if (glyph_id == 0U || slot == nullptr || slot->hb == nullptr) {
    return gm;
  }

  const std::uint32_t px = math_pt_to_px(size_pt, dpr_);
  const std::uint64_t key = (static_cast<std::uint64_t>(px) << 32U) | static_cast<std::uint64_t>(glyph_id);
  if (const auto it = impl_->math_metrics_cache.find(key); it != impl_->math_metrics_cache.end()) {
    return it->second;
  }

  impl_->ensure_face_px(*slot, px);
  hb_font_t* hb = slot->hb;
  const float inv_64_dpr = 1.0F / (64.0F * dpr_);

  gm.advance = static_cast<float>(hb_font_get_glyph_h_advance(hb, glyph_id)) * inv_64_dpr;
  hb_glyph_extents_t ext{};
  if (hb_font_get_glyph_extents(hb, glyph_id, &ext) != 0) {
    gm.x_min = static_cast<float>(ext.x_bearing) * inv_64_dpr;
    gm.x_max = static_cast<float>(ext.x_bearing + ext.width) * inv_64_dpr;
    gm.ink_top = static_cast<float>(ext.y_bearing) * inv_64_dpr;
    gm.ink_bottom = static_cast<float>(ext.y_bearing + ext.height) * inv_64_dpr;
    gm.ascent = std::max(0.0F, gm.ink_top);
    gm.descent = std::max(0.0F, -gm.ink_bottom);
  } else {
    gm.x_max = gm.advance;
    gm.ink_top = size_pt * 0.72F;
    gm.ink_bottom = -size_pt * 0.18F;
    gm.ascent = gm.ink_top;
    gm.descent = -gm.ink_bottom;
  }

  gm.italic_correction =
      std::max(0.0F, static_cast<float>(hb_ot_math_get_glyph_italics_correction(hb, glyph_id)) * inv_64_dpr);
  gm.top_accent_x =
      static_cast<float>(hb_ot_math_get_glyph_top_accent_attachment(hb, glyph_id)) * inv_64_dpr;

  impl_->math_metrics_cache.emplace(key, gm);
  return gm;
}

std::vector<MathGlyphVariant> FontAtlas::math_glyph_variants(std::uint32_t glyph_id, float size_pt, bool vertical) {
  std::vector<MathGlyphVariant> out;
  FaceSlot* slot = (impl_ && impl_->math_face != kNoFace) ? impl_->face_slot(impl_->math_face) : nullptr;
  if (glyph_id == 0U || slot == nullptr || slot->hb == nullptr) {
    return out;
  }

  const std::uint32_t px = math_pt_to_px(size_pt, dpr_);
  impl_->ensure_face_px(*slot, px);
  hb_font_t* hb = slot->hb;
  const hb_direction_t dir = vertical ? HB_DIRECTION_TTB : HB_DIRECTION_LTR;
  const float inv_64_dpr = 1.0F / (64.0F * dpr_);

  std::array<hb_ot_math_glyph_variant_t, 32> buf{};
  unsigned int count = static_cast<unsigned int>(buf.size());
  static_cast<void>(hb_ot_math_get_glyph_variants(hb, glyph_id, dir, 0U, &count, buf.data()));
  out.reserve(count);
  for (unsigned int i = 0U; i < count; ++i) {
    out.push_back(MathGlyphVariant{
        .glyph_id = buf[i].glyph,
        .advance = static_cast<float>(buf[i].advance) * inv_64_dpr,
    });
  }
  return out;
}

MathGlyphAssembly FontAtlas::math_glyph_assembly(std::uint32_t glyph_id, float size_pt, bool vertical) {
  MathGlyphAssembly out{};
  FaceSlot* slot = (impl_ && impl_->math_face != kNoFace) ? impl_->face_slot(impl_->math_face) : nullptr;
  if (glyph_id == 0U || slot == nullptr || slot->hb == nullptr) {
    return out;
  }

  const std::uint32_t px = math_pt_to_px(size_pt, dpr_);
  impl_->ensure_face_px(*slot, px);
  hb_font_t* hb = slot->hb;
  const hb_direction_t dir = vertical ? HB_DIRECTION_TTB : HB_DIRECTION_LTR;
  const float inv_64_dpr = 1.0F / (64.0F * dpr_);

  std::array<hb_ot_math_glyph_part_t, 16> buf{};
  unsigned int count = static_cast<unsigned int>(buf.size());
  hb_position_t ic = 0;
  static_cast<void>(hb_ot_math_get_glyph_assembly(hb, glyph_id, dir, 0U, &count, buf.data(), &ic));
  out.italic_correction = std::max(0.0F, static_cast<float>(ic) * inv_64_dpr);
  out.parts.reserve(count);
  for (unsigned int i = 0U; i < count; ++i) {
    out.parts.push_back(MathGlyphPart{
        .glyph_id = buf[i].glyph,
        .start_connector = static_cast<float>(buf[i].start_connector_length) * inv_64_dpr,
        .end_connector = static_cast<float>(buf[i].end_connector_length) * inv_64_dpr,
        .full_advance = static_cast<float>(buf[i].full_advance) * inv_64_dpr,
        .is_extender = (buf[i].flags & HB_OT_MATH_GLYPH_PART_FLAG_EXTENDER) != 0U,
    });
  }
  return out;
}

void FontAtlas::draw_math_glyph(DrawList& dl,
                                std::uint32_t glyph_id,
                                float x,
                                float baseline_y,
                                float size_pt,
                                Color color) {
  if (glyph_id == 0U || !impl_ || impl_->math_face == kNoFace) {
    return;
  }
  const std::uint32_t px = math_pt_to_px(size_pt, dpr_);
  const float gamma = text_gamma_for(color);
  const ShapedGlyph g{.glyph = glyph_id, .face = impl_->math_face, .x = 0.0F};
  emit_shaped_glyph(dl, g, x, baseline_y, px, color, gamma);
}

void FontAtlas::draw_math_glyph_reveal(DrawList& dl,
                                       std::uint32_t glyph_id,
                                       float x,
                                       float baseline_y,
                                       float size_pt,
                                       Color color,
                                       std::uint64_t doc_key,
                                       std::uint32_t doc_byte,
                                       StreamRevealStyle style,
                                       const GlyphRevealSample& sample) {
  if (glyph_id == 0U || !impl_ || impl_->math_face == kNoFace) {
    return;
  }
  if (sample.settled) {
    draw_math_glyph(dl, glyph_id, x, baseline_y, size_pt, color);
    return;
  }
  const std::uint32_t px = math_pt_to_px(size_pt, dpr_);
  const float gamma = text_gamma_for(color);
  const ShapedGlyph g{.glyph = glyph_id, .face = impl_->math_face, .x = 0.0F};
  const bool emit_particles = (style == StreamRevealStyle::pixel_trail);
  emit_shaped_glyph_reveal(dl, g, x, baseline_y, px, color, gamma, sample, emit_particles, doc_key, doc_byte);
}

}  // namespace orangutan::vkui
