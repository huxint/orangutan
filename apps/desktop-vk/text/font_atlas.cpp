#include "text/_impl/font_atlas_impl.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_BITMAP_H
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include <hb-ft.h>
#include <hb.h>

#include "text/embedded_fonts.hpp"

namespace orangutan::vkui {
namespace {

struct FcPatternGuard {
  FcPattern* ptr{nullptr};
  ~FcPatternGuard() {
    if (ptr != nullptr) {
      FcPatternDestroy(ptr);
    }
  }
  FcPatternGuard(const FcPatternGuard&) = delete;
  FcPatternGuard& operator=(const FcPatternGuard&) = delete;
  explicit FcPatternGuard(FcPattern* p) noexcept : ptr(p) {}
};

struct FtMmVarGuard {
  FT_Library ft{nullptr};
  FT_MM_Var* ptr{nullptr};
  ~FtMmVarGuard() {
    if (ft != nullptr && ptr != nullptr) {
      FT_Done_MM_Var(ft, ptr);
    }
  }
  FtMmVarGuard(const FtMmVarGuard&) = delete;
  FtMmVarGuard& operator=(const FtMmVarGuard&) = delete;
  FtMmVarGuard(FT_Library lib, FT_MM_Var* p) noexcept : ft(lib), ptr(p) {}
};

struct FtBitmapGuard {
  FT_Library ft{nullptr};
  FT_Bitmap bmp{};
  explicit FtBitmapGuard(FT_Library lib) noexcept : ft(lib) {
    FT_Bitmap_Init(&bmp);
  }
  ~FtBitmapGuard() {
    if (ft != nullptr) {
      FT_Bitmap_Done(ft, &bmp);
    }
  }
  FtBitmapGuard(const FtBitmapGuard&) = delete;
  FtBitmapGuard& operator=(const FtBitmapGuard&) = delete;
};

[[nodiscard]] constexpr std::uint64_t
make_glyph_key(std::uint8_t face_key, std::uint8_t subpx_bin, std::uint32_t px, std::uint32_t glyph_id) noexcept {
  return (static_cast<std::uint64_t>(face_key) << 56U) | ((static_cast<std::uint64_t>(subpx_bin) & 0x3ULL) << 54U) |
         ((static_cast<std::uint64_t>(px) & 0x3FFFULL) << 40U) | static_cast<std::uint64_t>(glyph_id);
}

[[nodiscard]] constexpr std::uint64_t
make_metrics_key(FontStyle style, std::uint32_t px, std::uint16_t pt_q16) noexcept {
  return (static_cast<std::uint64_t>(style) << 48U) | ((static_cast<std::uint64_t>(px) & 0xFFFFFFFFULL) << 16U) |
         static_cast<std::uint64_t>(pt_q16);
}

struct LineHash128 {
  std::uint64_t h1;
  std::uint64_t h2;
};

/// Single-pass 128-bit dual-lane FNV-1a hash over `s`.
[[nodiscard]] constexpr LineHash128 hash_line_128(std::string_view s) noexcept {
  std::uint64_t h1 = 14695981039346656037ULL;
  std::uint64_t h2 = 0x6C62272E07BB0142ULL;
  for (const char ch : s) {
    const auto b = static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
    h1 ^= b;
    h1 *= 1099511628211ULL;
    h2 ^= b ^ 0x5AU;
    h2 *= 0x9E3779B185EBCA87ULL;
  }
  return LineHash128{.h1 = h1, .h2 = h2};
}

[[nodiscard]] bool ascii_contains_ci(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (haystack.size() < needle.size()) {
    return false;
  }
  auto to_low = [](char c) noexcept -> char {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  };
  for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    bool ok = true;
    for (std::size_t j = 0; j < needle.size(); ++j) {
      if (to_low(haystack[i + j]) != to_low(needle[j])) {
        ok = false;
        break;
      }
    }
    if (ok) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] FontMatch query_fontconfig(const char* pattern_str, std::string_view require_family_substr = {}) {
  FontMatch result{};
  if (FcInit() == FcFalse) {
    return result;
  }
  FcPatternGuard pat{FcNameParse(reinterpret_cast<const FcChar8*>(pattern_str))};
  if (pat.ptr == nullptr) {
    return result;
  }
  FcConfigSubstitute(nullptr, pat.ptr, FcMatchPattern);
  FcDefaultSubstitute(pat.ptr);
  FcResult res = FcResultNoMatch;
  FcPatternGuard match{FcFontMatch(nullptr, pat.ptr, &res)};
  if (match.ptr == nullptr) {
    return result;
  }
  if (!require_family_substr.empty()) {
    FcChar8* family = nullptr;
    if (FcPatternGetString(match.ptr, FC_FAMILY, 0, &family) != FcResultMatch || family == nullptr ||
        !ascii_contains_ci(reinterpret_cast<const char*>(family), require_family_substr)) {
      return result;
    }
  }
  FcChar8* file = nullptr;
  if (FcPatternGetString(match.ptr, FC_FILE, 0, &file) == FcResultMatch && file != nullptr) {
    result.path = reinterpret_cast<const char*>(file);
  }
  int idx = 0;
  if (FcPatternGetInteger(match.ptr, FC_INDEX, 0, &idx) == FcResultMatch) {
    result.face_index = static_cast<FT_Long>(idx);
  }
  return result;
}

void apply_var_axes(FT_Library ft, FT_Face face, float weight, float opsz) {
  if (ft == nullptr || face == nullptr) {
    return;
  }
  FT_MM_Var* raw_mm = nullptr;
  if (FT_Get_MM_Var(face, &raw_mm) != 0 || raw_mm == nullptr) {
    return;
  }
  FtMmVarGuard mm{ft, raw_mm};
  std::vector<FT_Fixed> coords(mm.ptr->num_axis);
  for (FT_UInt i = 0U; i < mm.ptr->num_axis; ++i) {
    const FT_Var_Axis& axis = mm.ptr->axis[i];
    FT_Fixed val = axis.def;
    if (axis.tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
      val = static_cast<FT_Fixed>(std::lround(weight * 65536.0F));
    } else if (axis.tag == FT_MAKE_TAG('o', 'p', 's', 'z') && opsz > 0.0F) {
      val = static_cast<FT_Fixed>(std::lround(opsz * 65536.0F));
    }
    coords[i] = std::clamp(val, axis.minimum, axis.maximum);
  }
  FT_Set_Var_Design_Coordinates(face, static_cast<FT_UInt>(coords.size()), coords.data());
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

constexpr std::array<std::uint32_t, 3> kShelfBucketHeights{{20U, 32U, 56U}};

}  // namespace

FontAtlas::Impl::Impl() {
  primary.fill(kNoFace);
  primary_display.fill(kNoFace);
  cjk_fallback.fill(kNoFace);
  shaped_index.reserve(kShapedCacheCapacity);
}

FontAtlas::Impl::~Impl() {
  shutdown();
}

std::uint8_t FontAtlas::Impl::register_face(FT_Face face, bool is_inter, bool is_mono) {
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

std::uint8_t FontAtlas::Impl::load_face(const FontMatch& match) {
  if (match.path.empty() || ft == nullptr) {
    return kNoFace;
  }
  for (const auto& existing : loaded_file_faces) {
    if (existing.path == match.path && existing.face_index == match.face_index) {
      return existing.id;
    }
  }
  FT_Face face = nullptr;
  FT_Long actual_index = match.face_index;
  if (FT_New_Face(ft, match.path.c_str(), match.face_index, &face) != 0) {
    if (match.face_index != 0) {
      actual_index = 0;
      for (const auto& existing : loaded_file_faces) {
        if (existing.path == match.path && existing.face_index == 0) {
          return existing.id;
        }
      }
      if (FT_New_Face(ft, match.path.c_str(), 0, &face) != 0) {
        return kNoFace;
      }
    }
    if (face == nullptr) {
      return kNoFace;
    }
  }
  const std::uint8_t id = register_face(face, false, false);
  if (id != kNoFace) {
    loaded_file_faces.push_back(LoadedFileFace{.path = match.path, .face_index = actual_index, .id = id});
  }
  return id;
}

std::uint8_t FontAtlas::Impl::load_memory_face(std::span<const std::byte> data,
                                               float weight,
                                               float opsz,
                                               bool is_inter,
                                               bool is_mono) {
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

std::uint8_t FontAtlas::Impl::primary_id_for(FontStyle style, std::uint32_t px) {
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

FaceSlot* FontAtlas::Impl::face_slot(std::uint8_t face_id) noexcept {
  const auto slot_idx = static_cast<std::uint8_t>(face_id & 0x7FU);
  return slot_idx < faces.size() ? &faces[slot_idx] : nullptr;
}

const FaceSlot* FontAtlas::Impl::face_slot(std::uint8_t face_id) const noexcept {
  const auto slot_idx = static_cast<std::uint8_t>(face_id & 0x7FU);
  return slot_idx < faces.size() ? &faces[slot_idx] : nullptr;
}

void FontAtlas::Impl::ensure_face_px(FaceSlot& slot, std::uint32_t px) noexcept {
  if (slot.current_px != px && slot.ft != nullptr) {
    FT_Set_Pixel_Sizes(slot.ft, 0U, px);
    if (slot.hb != nullptr) {
      hb_ft_font_changed(slot.hb);
    }
    slot.current_px = px;
  }
}

void FontAtlas::Impl::clear_shaping_cache() {
  shaped_index.clear();
  shaped_lru.clear();
  math_constants_cache.clear();
  math_metrics_cache.clear();
}

void FontAtlas::Impl::shutdown() {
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
  loaded_file_faces.clear();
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

FontAtlas::FontAtlas() : impl_{std::make_unique<Impl>()}, pixels_(static_cast<std::size_t>(atlas_w_) * atlas_h_, 0U) {}

FontAtlas::~FontAtlas() = default;

std::uint32_t FontAtlas::pt_to_px(float size_pt) const noexcept {
  return static_cast<std::uint32_t>(std::max(8.0F, std::round(size_pt * dpr_)));
}

std::uint32_t FontAtlas::math_pt_to_px(float size_pt) const noexcept {
  return static_cast<std::uint32_t>(std::max(6.0F, std::round(size_pt * dpr_)));
}

std::uint8_t FontAtlas::math_face_id() const noexcept {
  return impl_ ? impl_->math_face : kNoFace;
}

bool FontAtlas::is_mono_face(std::uint8_t face_key) const noexcept {
  const FaceSlot* slot = impl_ ? impl_->face_slot(face_key) : nullptr;
  return slot != nullptr && slot->is_mono;
}

void FontAtlas::reset_atlas() {
  cache_.clear();
  std::ranges::fill(pixels_, std::uint8_t{0});
  shelves_.fill(Shelf{});
  next_shelf_y_ = 2U;
  dirty_y0_ = 0U;
  dirty_y1_ = atlas_h_;
  atlas_overflowed_ = false;
  ++generation_;
  dirty_ = true;
}

bool FontAtlas::pack_rect(std::uint32_t gw, std::uint32_t gh, std::uint32_t& out_x, std::uint32_t& out_y) noexcept {
  std::size_t bucket = 3U;
  std::uint32_t shelf_h = gh;
  for (std::size_t i = 0U; i < kShelfBucketHeights.size(); ++i) {
    if (gh <= kShelfBucketHeights[i]) {
      bucket = i;
      shelf_h = kShelfBucketHeights[i];
      break;
    }
  }

  Shelf& shelf = shelves_[bucket];
  const bool fits_current = (shelf.h > 0U && gh <= shelf.h && shelf.pen_x + gw + 2U < atlas_w_);
  if (!fits_current) {
    if (next_shelf_y_ + shelf_h + 2U >= atlas_h_) {
      // Never reset mid-frame (would invalidate already-emitted glyph UVs); defer to next begin_frame().
      atlas_overflowed_ = true;
      return false;
    }
    shelf.y = next_shelf_y_;
    shelf.h = shelf_h;
    shelf.pen_x = 2U;
    next_shelf_y_ += shelf_h + 2U;
  }

  out_x = shelf.pen_x;
  out_y = shelf.y;
  shelf.pen_x += gw + 2U;
  return true;
}

bool FontAtlas::init(float dpr, std::uint32_t max_texture_dim) {
  dpr_ = std::max(dpr, 0.5F);
  const std::uint32_t clamped_max = std::max(max_texture_dim, 64U);
  atlas_w_ = std::min(kDefaultAtlasWidth, clamped_max);
  atlas_h_ = std::min(kDefaultAtlasHeight, clamped_max);
  pixels_.assign(static_cast<std::size_t>(atlas_w_) * atlas_h_, 0U);
  cache_.clear();
  metrics_cache_.clear();
  shelves_.fill(Shelf{});
  next_shelf_y_ = 2U;
  dirty_y0_ = 0U;
  dirty_y1_ = atlas_h_;
  atlas_overflowed_ = false;
  dirty_ = true;
  ++generation_;

  if (impl_->ft != nullptr) {
    impl_->shutdown();
  }
  if (FT_Init_FreeType(&impl_->ft) != 0) {
    return false;
  }
  impl_->hb_buf = hb_buffer_create();
  if (impl_->hb_buf == nullptr) {
    impl_->shutdown();
    return false;
  }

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

  // Weight-matched system CJK fallback faces via Fontconfig (deduplicated by `(path, face_index)`).
  const std::uint8_t cjk_reg = impl_->load_face(query_fontconfig("Noto Sans CJK SC:weight=regular"));
  const std::uint8_t cjk_med = impl_->load_face(query_fontconfig("Noto Sans CJK SC:weight=medium"));
  const std::uint8_t cjk_bold = impl_->load_face(query_fontconfig("Noto Sans CJK SC:weight=bold"));

  // Prefer actual Symbols fonts before accepting a generic Fontconfig fallback.
  FontMatch sym_match = query_fontconfig("Noto Sans Symbols 2:weight=regular", "Symbols");
  if (sym_match.path.empty()) {
    sym_match = query_fontconfig("Noto Sans Symbols:weight=regular", "Symbols");
  }
  if (sym_match.path.empty()) {
    sym_match = query_fontconfig("Noto Sans Symbols 2:weight=regular");
  }
  impl_->symbol_fallback = impl_->load_face(sym_match);

  const std::uint8_t base_reg = (sans_reg != kNoFace) ? sans_reg : cjk_reg;
  if (base_reg == kNoFace) {
    impl_->shutdown();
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
  if (atlas_overflowed_ || next_shelf_y_ + 96U >= atlas_h_) {
    reset_atlas();
  }
}

FontMetrics FontAtlas::metrics(float size_pt, FontStyle style) {
  const std::uint32_t px = pt_to_px(size_pt);
  const std::uint16_t pt_q16 = quantize_pt_q16(size_pt);
  const std::uint64_t key = make_metrics_key(style, px, pt_q16);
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

  const std::uint32_t px = pt_to_px(size_pt);
  const LineHash128 h128 = hash_line_128(utf8);
  const ShapedKey key{
      .h1 = h128.h1,
      .h2 = h128.h2,
      .len = static_cast<std::uint32_t>(utf8.size()),
      .px = static_cast<std::uint16_t>(std::min<std::uint32_t>(px, 0xFFFFU)),
      .pt_q16 = quantize_pt_q16(size_pt),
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

  auto pick_face_key = [impl = impl_.get(), primary_id, cjk_id, sym_id, wants_italic](char32_t cp) -> std::uint8_t {
    std::uint8_t chosen = primary_id;
    if (FaceSlot* ps = impl->face_slot(primary_id);
        ps == nullptr || ps->ft == nullptr || FT_Get_Char_Index(ps->ft, static_cast<FT_ULong>(cp)) == 0U) {
      if (FaceSlot* cs = impl->face_slot(cjk_id);
          cs != nullptr && cs->ft != nullptr && FT_Get_Char_Index(cs->ft, static_cast<FT_ULong>(cp)) != 0U) {
        chosen = cjk_id;
      } else if (FaceSlot* ss = impl->face_slot(sym_id);
                 ss != nullptr && ss->ft != nullptr && FT_Get_Char_Index(ss->ft, static_cast<FT_ULong>(cp)) != 0U) {
        chosen = sym_id;
      }
    }
    if (chosen == kNoFace) {
      return kNoFace;
    }
    if (wants_italic) {
      if (FaceSlot* s = impl->face_slot(chosen);
          s != nullptr && s->ft != nullptr && (s->ft->style_flags & FT_STYLE_FLAG_ITALIC) == 0) {
        chosen = static_cast<std::uint8_t>(chosen | kSyntheticItalicMask);
      }
    }
    return chosen;
  };

  auto& runs = impl_->scratch_runs;
  runs.clear();
  bool has_non_ascii = false;
  bool has_digit = false;
  bool has_inter_run = false;
  std::size_t pos = 0;
  while (pos < utf8.size()) {
    const DecodedCodepoint dec = decode_utf8_codepoint(utf8, pos);
    if (dec.len == 0U) {
      break;
    }
    if (dec.cp >= 0x80U) {
      has_non_ascii = true;
    } else if (dec.cp >= U'0' && dec.cp <= U'9') {
      has_digit = true;
    }
    if (dec.cp == U'\n' || dec.cp == U'\r') {
      pos += dec.len;
      continue;
    }
    const std::uint8_t fk = pick_face_key(dec.cp);
    if (fk != kNoFace) {
      if (!runs.empty() && runs.back().face_key == fk && runs.back().end == pos) {
        runs.back().end = pos + dec.len;
      } else {
        runs.push_back(Impl::ShapeRun{.start = pos, .end = pos + dec.len, .face_key = fk});
        if (const FaceSlot* slot = impl_->face_slot(fk); slot != nullptr && slot->is_inter) {
          has_inter_run = true;
        }
      }
    }
    pos += dec.len;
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
      auto& tnum_ranges = impl_->scratch_tnum_ranges;
      fill_numeric_tnum_ranges(utf8, tnum_ranges);
      for (const ByteSpan& span : tnum_ranges) {
        inter_features.push_back(hb_feature_t{HB_TAG('t', 'n', 'u', 'm'), 1U, span.start, span.end});
      }
    }
  }

  auto& gaps = impl_->scratch_cjk_gaps;
  if (has_non_ascii) {
    fill_cjk_latin_gaps(utf8, gaps);
  } else {
    gaps.clear();
  }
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

const GlyphEntry* FontAtlas::rasterize_glyph(std::uint8_t face_key,
                                             std::uint32_t glyph_id,
                                             std::uint32_t px_size,
                                             std::uint8_t subpx_bin) {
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
  const FT_Bitmap& raw_bmp = gslot->bitmap;
  const std::uint32_t gw = raw_bmp.width;
  const std::uint32_t gh = raw_bmp.rows;

  GlyphEntry entry{};
  entry.bitmap_left_px = gslot->bitmap_left;
  entry.bitmap_top_px = gslot->bitmap_top;
  entry.bitmap_w_px = gw;
  entry.bitmap_h_px = gh;

  if (gw > 0U && gh > 0U) {
    if (raw_bmp.buffer == nullptr || gw + 4U >= atlas_w_ || gh + 4U >= atlas_h_) {
      return nullptr;
    }

    FtBitmapGuard converted{impl_->ft};
    const FT_Bitmap* src_bmp = &raw_bmp;
    bool extract_bgra_alpha = false;
    std::uint32_t gray_scale = 1U;

    switch (raw_bmp.pixel_mode) {
      case FT_PIXEL_MODE_GRAY:
        if (raw_bmp.num_grays > 1 && raw_bmp.num_grays < 256) {
          gray_scale = 255U / static_cast<std::uint32_t>(raw_bmp.num_grays - 1);
        }
        break;
      case FT_PIXEL_MODE_BGRA:
        extract_bgra_alpha = true;
        break;
      case FT_PIXEL_MODE_MONO:
      case FT_PIXEL_MODE_GRAY2:
      case FT_PIXEL_MODE_GRAY4:
        if (FT_Bitmap_Convert(impl_->ft, &raw_bmp, &converted.bmp, 1) != 0 || converted.bmp.buffer == nullptr) {
          return nullptr;
        }
        src_bmp = &converted.bmp;
        if (src_bmp->num_grays > 1 && src_bmp->num_grays < 256) {
          gray_scale = 255U / static_cast<std::uint32_t>(src_bmp->num_grays - 1);
        }
        break;
      default:
        return nullptr;
    }

    const std::ptrdiff_t abs_pitch = src_bmp->pitch >= 0 ? src_bmp->pitch : -src_bmp->pitch;
    const std::size_t min_row_bytes =
        extract_bgra_alpha ? static_cast<std::size_t>(gw) * 4U : static_cast<std::size_t>(gw);
    if (static_cast<std::size_t>(abs_pitch) < min_row_bytes) {
      return nullptr;
    }

    std::uint32_t dst_x = 0U;
    std::uint32_t dst_y = 0U;
    if (!pack_rect(gw, gh, dst_x, dst_y)) {
      return nullptr;
    }

    const std::ptrdiff_t pitch = src_bmp->pitch;
    for (std::uint32_t row = 0U; row < gh; ++row) {
      const std::uint8_t* src =
          pitch >= 0 ? (src_bmp->buffer + static_cast<std::size_t>(row) * static_cast<std::size_t>(pitch))
                     : (src_bmp->buffer + static_cast<std::size_t>(gh - 1U - row) * static_cast<std::size_t>(-pitch));
      std::uint8_t* dst = pixels_.data() + static_cast<std::size_t>(dst_y + row) * atlas_w_ + dst_x;
      if (extract_bgra_alpha) {
        for (std::uint32_t col = 0U; col < gw; ++col) {
          dst[col] = src[static_cast<std::size_t>(col) * 4U + 3U];
        }
      } else if (gray_scale != 1U) {
        for (std::uint32_t col = 0U; col < gw; ++col) {
          dst[col] = static_cast<std::uint8_t>(
              std::min<std::uint32_t>(255U, static_cast<std::uint32_t>(src[col]) * gray_scale));
        }
      } else {
        std::copy_n(src, gw, dst);
      }
    }

    const float inv_w = 1.0F / static_cast<float>(atlas_w_);
    const float inv_h = 1.0F / static_cast<float>(atlas_h_);
    entry.u0 = static_cast<float>(dst_x) * inv_w;
    entry.v0 = static_cast<float>(dst_y) * inv_h;
    entry.u1 = static_cast<float>(dst_x + gw) * inv_w;
    entry.v1 = static_cast<float>(dst_y + gh) * inv_h;

    dirty_y0_ = std::min(dirty_y0_, dst_y);
    dirty_y1_ = std::max(dirty_y1_, dst_y + gh);
    dirty_ = true;
  }

  auto [it, _] = cache_.emplace(key, entry);
  return &it->second;
}

float FontAtlas::measure_text(std::string_view utf8, float size_pt, FontStyle style) {
  return shape_line(utf8, size_pt, style).width;
}

void FontAtlas::visit_wrapped_lines(std::string_view utf8,
                                    float size_pt,
                                    float max_width,
                                    FontStyle style,
                                    void (*fn)(const WrappedLineView&, void*),
                                    void* user) {
  if (utf8.empty()) {
    fn(WrappedLineView{.text = {}, .byte_start = 0U, .byte_end = 0U, .width = 0.0F}, user);
    return;
  }

  const float limit = max_width > 20.0F ? max_width : 100000.0F;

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
      fn(WrappedLineView{.text = {}, .byte_start = seg_start, .byte_end = seg_start, .width = 0.0F}, user);
    } else {
      const ShapedLine& full_shaped = shape_line(hard_line, size_pt, style);
      if (full_shaped.width <= limit || full_shaped.glyphs.empty()) {
        fn(
            WrappedLineView{
                .text = hard_line,
                .byte_start = seg_start,
                .byte_end = seg_end,
                .width = full_shaped.width,
            },
            user);
      } else {
        auto& clusters = impl_->scratch_clusters;
        clusters.clear();
        clusters.reserve(full_shaped.glyphs.size());
        std::size_t gi = 0U;
        while (gi < full_shaped.glyphs.size()) {
          const std::uint32_t c_start = full_shaped.glyphs[gi].cluster;
          const float cx0 = full_shaped.glyphs[gi].x;
          float content_x1 = cx0;
          while (gi < full_shaped.glyphs.size() && full_shaped.glyphs[gi].cluster == c_start) {
            content_x1 = std::max(content_x1, full_shaped.glyphs[gi].x + full_shaped.glyphs[gi].advance);
            ++gi;
          }
          const std::size_t c_end = (gi < full_shaped.glyphs.size())
                                        ? static_cast<std::size_t>(full_shaped.glyphs[gi].cluster)
                                        : hard_line.size();
          const char32_t cp = decode_utf8_codepoint(hard_line, c_start).cp;
          clusters.push_back(Impl::WrapClusterSpan{
              .byte_start = c_start,
              .byte_end = c_end,
              .x0 = cx0,
              .content_x1 = content_x1,
              .cp = cp,
          });
        }

        std::size_t line_ci = 0U;
        while (line_ci < clusters.size()) {
          const float base_x = clusters[line_ci].x0;
          std::size_t end_ci = line_ci;
          std::size_t last_space_ci = std::string_view::npos;
          while (end_ci < clusters.size()) {
            const float w = clusters[end_ci].content_x1 - base_x;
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
            const float lw = std::max(0.0F, clusters.back().content_x1 - base_x);
            fn(
                WrappedLineView{
                    .text = slice,
                    .byte_start = seg_start + b0,
                    .byte_end = seg_end,
                    .width = lw,
                },
                user);
            break;
          }

          // Prefer breaking at the last space past 1/3 of the current line for non-CJK overflow.
          const bool overflow_cjk = is_cjk_or_wide(clusters[end_ci].cp);
          std::size_t emit_ci_end = end_ci;
          std::size_t emit_end_byte = clusters[end_ci].byte_start;
          std::size_t next_ci = end_ci;
          if (!overflow_cjk && last_space_ci != std::string_view::npos &&
              (last_space_ci - line_ci) > (end_ci - line_ci) / 3U) {
            emit_ci_end = last_space_ci;
            emit_end_byte = clusters[last_space_ci].byte_start;
            next_ci = last_space_ci + 1U;
          }

          const std::size_t b0 = clusters[line_ci].byte_start;
          const std::string_view slice = hard_line.substr(b0, emit_end_byte - b0);
          const float lw =
              (emit_ci_end > line_ci) ? std::max(0.0F, clusters[emit_ci_end - 1U].content_x1 - base_x) : 0.0F;
          fn(
              WrappedLineView{
                  .text = slice,
                  .byte_start = seg_start + b0,
                  .byte_end = seg_start + emit_end_byte,
                  .width = lw,
              },
              user);
          line_ci = next_ci;
        }
      }
    }

    if (nl == std::string_view::npos) {
      break;
    }
    seg_start = nl + 1U;
  }
}

std::vector<WrappedLine> FontAtlas::wrap_text(std::string_view utf8, float size_pt, float max_width, FontStyle style) {
  std::vector<WrappedLine> lines;
  for_each_wrapped_line(utf8, size_pt, max_width, style, [&lines](const WrappedLineView& view) {
    lines.push_back(WrappedLine{
        .text = std::string{view.text},
        .byte_start = view.byte_start,
        .byte_end = view.byte_end,
        .width = view.width,
    });
  });
  return lines;
}

TextBlockMetrics FontAtlas::measure_wrapped(std::string_view utf8, float size_pt, float max_width, FontStyle style) {
  float max_w = 0.0F;
  std::size_t count = 0U;
  for_each_wrapped_line(utf8, size_pt, max_width, style, [&max_w, &count](const WrappedLineView& view) {
    max_w = std::max(max_w, view.width);
    ++count;
  });
  const float lh = metrics(size_pt, style).line_height;
  return TextBlockMetrics{
      .width = max_w,
      .height = static_cast<float>(count) * lh,
      .line_count = count,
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

}  // namespace orangutan::vkui
