#include "font_atlas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

namespace orangutan::vkui {
namespace {

struct FontMatch {
  std::string path;
  long face_index{0};
};

[[nodiscard]] std::uint64_t make_glyph_key(FontStyle style, std::uint32_t px, char32_t cp) noexcept {
  return (static_cast<std::uint64_t>(style) << 56U) | ((static_cast<std::uint64_t>(px) & 0xFFFFULL) << 32U) |
         static_cast<std::uint64_t>(cp);
}

[[nodiscard]] std::uint64_t make_metrics_key(FontStyle style, std::uint32_t px) noexcept {
  return (static_cast<std::uint64_t>(style) << 32U) | static_cast<std::uint64_t>(px);
}

[[nodiscard]] std::uint32_t pt_to_px(float size_pt, float dpr) noexcept {
  return static_cast<std::uint32_t>(std::max(8.0F, std::round(size_pt * dpr)));
}

[[nodiscard]] std::size_t decode_utf8(std::string_view s, std::size_t pos, char32_t& out) noexcept {
  const auto b0 = static_cast<std::uint8_t>(s[pos]);
  if (b0 < 0x80U) {
    out = b0;
    return 1;
  }
  if ((b0 & 0xE0U) == 0xC0U && pos + 1 < s.size()) {
    out = ((b0 & 0x1FU) << 6U) | (static_cast<std::uint8_t>(s[pos + 1]) & 0x3FU);
    return 2;
  }
  if ((b0 & 0xF0U) == 0xE0U && pos + 2 < s.size()) {
    out = ((b0 & 0x0FU) << 12U) | ((static_cast<std::uint8_t>(s[pos + 1]) & 0x3FU) << 6U) |
          (static_cast<std::uint8_t>(s[pos + 2]) & 0x3FU);
    return 3;
  }
  if ((b0 & 0xF8U) == 0xF0U && pos + 3 < s.size()) {
    out = ((b0 & 0x07U) << 18U) | ((static_cast<std::uint8_t>(s[pos + 1]) & 0x3FU) << 12U) |
          ((static_cast<std::uint8_t>(s[pos + 2]) & 0x3FU) << 6U) | (static_cast<std::uint8_t>(s[pos + 3]) & 0x3FU);
    return 4;
  }
  out = U'?';
  return 1;
}

[[nodiscard]] bool is_cjk_or_wide(char32_t cp) noexcept {
  return (cp >= 0x1100U && cp <= 0x11FFU) ||  // Hangul Jamo
         (cp >= 0x2E80U && cp <= 0x303FU) ||  // CJK radicals & punctuation
         (cp >= 0x3040U && cp <= 0x30FFU) ||  // Hiragana & Katakana
         (cp >= 0x3130U && cp <= 0x318FU) ||  // Hangul Compatibility Jamo
         (cp >= 0x3400U && cp <= 0x9FFFU) ||  // CJK Unified Ideographs + Ext A
         (cp >= 0xAC00U && cp <= 0xD7AFU) ||  // Hangul Syllables
         (cp >= 0xF900U && cp <= 0xFAFFU) ||  // CJK Compatibility Ideographs
         (cp >= 0xFF00U && cp <= 0xFFEFU);    // Fullwidth forms
}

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

[[nodiscard]] FontMatch pick_font(std::initializer_list<const char*> direct_paths, const char* fc_pattern) {
  for (const char* path : direct_paths) {
    if (std::filesystem::exists(path)) {
      return FontMatch{path, 0};
    }
  }
  return query_fontconfig(fc_pattern);
}

[[nodiscard]] FontMatch pick_cjk_font(const char* fc_pattern, std::initializer_list<const char*> fallback_paths) {
  // Query Fontconfig first so TTC collections (e.g. NotoSansCJK-*.ttc) resolve exact SC subface index.
  if (auto matched = query_fontconfig(fc_pattern); !matched.path.empty()) {
    return matched;
  }
  for (const char* path : fallback_paths) {
    if (std::filesystem::exists(path)) {
      return FontMatch{path, 0};
    }
  }
  return {};
}

}  // namespace

struct FontAtlas::Impl {
  FT_Library ft{nullptr};

  // Primary faces per FontStyle
  std::array<FT_Face, 7> primary{};
  // Matching CJK fallback faces per FontStyle (preserves weight & slant for CJK!)
  std::array<FT_Face, 7> cjk_fallback{};
  // Extra Unicode symbol fallback (arrows, checkmarks, technical symbols)
  FT_Face symbol_fallback{nullptr};

  // Deduped ownership list so shared faces are only released once.
  std::vector<FT_Face> owned_faces;

  FT_Face load_face(const FontMatch& match) {
    if (match.path.empty() || ft == nullptr) {
      return nullptr;
    }
    FT_Face face = nullptr;
    if (FT_New_Face(ft, match.path.c_str(), match.face_index, &face) != 0) {
      if (match.face_index != 0 && FT_New_Face(ft, match.path.c_str(), 0, &face) != 0) {
        return nullptr;
      }
      if (face == nullptr) {
        return nullptr;
      }
    }
    owned_faces.push_back(face);
    return face;
  }

  void shutdown() {
    for (FT_Face f : owned_faces) {
      if (f != nullptr) {
        FT_Done_Face(f);
      }
    }
    owned_faces.clear();
    primary.fill(nullptr);
    cjk_fallback.fill(nullptr);
    symbol_fallback = nullptr;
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
  dirty_ = true;

  if (impl_->ft != nullptr) {
    impl_->shutdown();
  }
  if (FT_Init_FreeType(&impl_->ft) != 0) {
    return false;
  }

  // Discover crisp UI Sans faces across weights & italics (consistent Noto Sans / Inter / Open Sans family).
  FT_Face sans_reg = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/noto/NotoSans-Regular.ttf",
          "/usr/share/fonts/TTF/OpenSans-Regular.ttf",
          "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
      },
      "Noto Sans:weight=regular"));
  if (sans_reg == nullptr) {
    sans_reg = impl_->load_face(query_fontconfig("sans-serif:weight=regular"));
  }

  FT_Face sans_med = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/noto/NotoSans-Medium.ttf",
          "/usr/share/fonts/TTF/OpenSans-SemiBold.ttf",
      },
      "Noto Sans:weight=medium"));
  FT_Face sans_semi = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/noto/NotoSans-SemiBold.ttf",
          "/usr/share/fonts/noto/NotoSans-Medium.ttf",
          "/usr/share/fonts/TTF/OpenSans-SemiBold.ttf",
      },
      "Noto Sans:weight=semibold"));
  FT_Face sans_bold = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/noto/NotoSans-Bold.ttf",
          "/usr/share/fonts/TTF/OpenSans-Bold.ttf",
      },
      "Noto Sans:weight=bold"));
  FT_Face sans_italic = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/noto/NotoSans-Italic.ttf",
          "/usr/share/fonts/TTF/OpenSans-Italic.ttf",
          "/usr/share/fonts/Adwaita/AdwaitaSans-Italic.ttf",
      },
      "Noto Sans:weight=regular:slant=italic"));
  FT_Face sans_bold_italic = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/noto/NotoSans-BoldItalic.ttf",
          "/usr/share/fonts/TTF/OpenSans-BoldItalic.ttf",
      },
      "Noto Sans:weight=bold:slant=italic"));

  FT_Face mono = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/TTF/JetBrainsMonoNerdFontMono-Regular.ttf",
          "/usr/share/fonts/TTF/JetBrainsMono-Regular.ttf",
          "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
          "/usr/share/fonts/liberation/LiberationMono-Regular.ttf",
      },
      "monospace:weight=regular"));

  // Weight-matched CJK fallback faces for crisp Chinese / Japanese / Korean in every style.
  FT_Face cjk_reg =
      impl_->load_face(pick_cjk_font("Noto Sans CJK SC:weight=regular",
                                     {
                                         "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                                         "/usr/share/fonts/harmonyos-sans/HarmonyOS_Sans_SC.ttf",
                                         "/usr/share/fonts/adobe-source-han-sans/SourceHanSansCN-Regular.otf",
                                     }));
  FT_Face cjk_med =
      impl_->load_face(pick_cjk_font("Noto Sans CJK SC:weight=medium",
                                     {
                                         "/usr/share/fonts/noto-cjk/NotoSansCJK-Medium.ttc",
                                         "/usr/share/fonts/adobe-source-han-sans/SourceHanSansCN-Medium.otf",
                                     }));
  FT_Face cjk_bold =
      impl_->load_face(pick_cjk_font("Noto Sans CJK SC:weight=bold",
                                     {
                                         "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc",
                                         "/usr/share/fonts/adobe-source-han-sans/SourceHanSansCN-Bold.otf",
                                     }));

  // Optional Unicode symbol fallback for UI glyphs like arrows, checkmarks, box-drawing.
  impl_->symbol_fallback = impl_->load_face(pick_font(
      {
          "/usr/share/fonts/noto/NotoSansSymbols2-Regular.ttf",
          "/usr/share/fonts/noto/NotoSansSymbols-Regular.ttf",
          "/usr/share/fonts/TTF/DejaVuSans.ttf",
      },
      "Noto Sans Symbols:weight=regular"));

  if (sans_reg == nullptr) {
    sans_reg = cjk_reg;
  }
  if (sans_reg == nullptr) {
    return false;
  }

  auto fallback_to = [](FT_Face f, FT_Face fb) noexcept {
    return f != nullptr ? f : fb;
  };

  const FT_Face eff_med = fallback_to(sans_med, sans_reg);
  const FT_Face eff_semi = fallback_to(sans_semi, eff_med);
  const FT_Face eff_bold = fallback_to(sans_bold, eff_semi);
  const FT_Face eff_ital = fallback_to(sans_italic, sans_reg);
  const FT_Face eff_bital = fallback_to(sans_bold_italic, eff_bold);
  const FT_Face eff_mono = fallback_to(mono, sans_reg);

  const FT_Face eff_cjk_reg = fallback_to(cjk_reg, sans_reg);
  const FT_Face eff_cjk_med = fallback_to(cjk_med, eff_cjk_reg);
  const FT_Face eff_cjk_bold = fallback_to(cjk_bold, eff_cjk_med);

  impl_->primary[static_cast<std::size_t>(FontStyle::regular)] = sans_reg;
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
  if (std::abs(clamped - dpr_) < 0.05F) {
    return;
  }
  dpr_ = clamped;
  metrics_cache_.clear();
  reset_atlas();
}

void FontAtlas::begin_frame() {
  // Proactively recycle between frames if shelf packing approaches capacity,
  // avoiding mid-frame invalidation of already-emitted glyph UVs.
  if (pen_y_ + row_h_ + 96U >= atlas_h_) {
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

  const auto idx = static_cast<std::size_t>(style);
  FT_Face face = (impl_ && idx < impl_->primary.size()) ? impl_->primary[idx] : nullptr;
  if (face != nullptr) {
    FT_Set_Pixel_Sizes(face, 0U, px);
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

const GlyphEntry* FontAtlas::get_glyph(FontStyle style, std::uint32_t px_size, char32_t cp) {
  const std::uint64_t key = make_glyph_key(style, px_size, cp);
  if (const auto it = cache_.find(key); it != cache_.end()) {
    return &it->second;
  }

  const auto idx = static_cast<std::size_t>(style);
  FT_Face primary = (impl_ && idx < impl_->primary.size()) ? impl_->primary[idx] : nullptr;
  FT_Face cjk = (impl_ && idx < impl_->cjk_fallback.size()) ? impl_->cjk_fallback[idx] : nullptr;

  FT_Face chosen = primary;
  FT_UInt glyph_index = (chosen != nullptr) ? FT_Get_Char_Index(chosen, static_cast<FT_ULong>(cp)) : 0U;

  if (glyph_index == 0U && cjk != nullptr && cjk != chosen) {
    const FT_UInt fb_index = FT_Get_Char_Index(cjk, static_cast<FT_ULong>(cp));
    if (fb_index != 0U) {
      chosen = cjk;
      glyph_index = fb_index;
    }
  }
  if (glyph_index == 0U && impl_->symbol_fallback != nullptr && impl_->symbol_fallback != chosen) {
    const FT_UInt sym_index = FT_Get_Char_Index(impl_->symbol_fallback, static_cast<FT_ULong>(cp));
    if (sym_index != 0U) {
      chosen = impl_->symbol_fallback;
      glyph_index = sym_index;
    }
  }
  if (chosen == nullptr) {
    return nullptr;
  }

  // Synthesize crisp 12-degree italic slant when falling back to a non-italic CJK/symbol face.
  const bool wants_italic = (style == FontStyle::italic || style == FontStyle::bold_italic);
  const bool synthetic_italic = wants_italic && ((chosen->style_flags & FT_STYLE_FLAG_ITALIC) == 0);
  if (synthetic_italic) {
    FT_Matrix slant{0x10000L, 0x03666L, 0L, 0x10000L};
    FT_Set_Transform(chosen, &slant, nullptr);
  }

  FT_Set_Pixel_Sizes(chosen, 0U, px_size);
  const FT_Error load_err = FT_Load_Glyph(chosen, glyph_index, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT);
  if (synthetic_italic) {
    FT_Set_Transform(chosen, nullptr, nullptr);
  }
  if (load_err != 0) {
    return nullptr;
  }

  const FT_GlyphSlot slot = chosen->glyph;
  const FT_Bitmap& bmp = slot->bitmap;
  const std::uint32_t gw = bmp.width;
  const std::uint32_t gh = bmp.rows;

  GlyphEntry entry{};
  entry.bearing_x = static_cast<float>(slot->bitmap_left) / dpr_;
  entry.bearing_y = static_cast<float>(slot->bitmap_top) / dpr_;
  entry.width = static_cast<float>(gw) / dpr_;
  entry.height = static_cast<float>(gh) / dpr_;
  entry.advance = static_cast<float>(slot->advance.x >> 6) / dpr_;

  if (gw > 0U && gh > 0U && gw + 4U < atlas_w_ && gh + 4U < atlas_h_) {
    if (pen_x_ + gw + 2U >= atlas_w_) {
      pen_x_ = 2U;
      pen_y_ += row_h_ + 2U;
      row_h_ = 0U;
    }
    if (pen_y_ + gh + 2U >= atlas_h_) {
      reset_atlas();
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

    pen_x_ += gw + 2U;
    row_h_ = std::max(row_h_, gh);
    dirty_ = true;
  }

  auto [it, _] = cache_.emplace(key, entry);
  return &it->second;
}

float FontAtlas::measure_text(std::string_view utf8, float size_pt, FontStyle style) {
  const std::uint32_t px = pt_to_px(size_pt, dpr_);
  float w = 0.0F;
  std::size_t pos = 0;
  while (pos < utf8.size()) {
    char32_t cp = 0;
    pos += decode_utf8(utf8, pos, cp);
    if (cp == U'\n' || cp == U'\r') {
      continue;
    }
    if (const auto* g = get_glyph(style, px, cp)) {
      w += g->advance;
    }
  }
  return w;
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

  bool truncate_with_ellipsis = false;
  float ellipsis_w = 0.0F;
  if (max_width > 0.0F && ellipsis) {
    const float full_w = measure_text(utf8, size_pt, style);
    if (full_w > max_width + 0.25F) {
      truncate_with_ellipsis = true;
      ellipsis_w = measure_text("…", size_pt, style);
    }
  }

  float cursor_x = x;
  std::size_t pos = 0;
  while (pos < utf8.size()) {
    char32_t cp = 0;
    const std::size_t len = decode_utf8(utf8, pos, cp);
    pos += len;
    if (cp == U'\n' || cp == U'\r') {
      continue;
    }
    const auto* g = get_glyph(style, px, cp);
    if (g == nullptr) {
      continue;
    }
    const float limit = truncate_with_ellipsis ? std::max(0.0F, max_width - ellipsis_w) : max_width;
    if (max_width > 0.0F && (cursor_x - x) + g->advance > limit + 0.01F) {
      if (truncate_with_ellipsis) {
        if (const auto* eg = get_glyph(style, px, U'\u2026')) {
          if (eg->width > 0.0F && eg->height > 0.0F) {
            dl.glyph(Rect{std::round(cursor_x + eg->bearing_x),
                          std::round(baseline_y - eg->bearing_y),
                          eg->width,
                          eg->height},
                     eg->u0,
                     eg->v0,
                     eg->u1,
                     eg->v1,
                     color,
                     gamma);
          }
          cursor_x += eg->advance;
        }
      }
      break;
    }
    if (g->width > 0.0F && g->height > 0.0F) {
      dl.glyph(Rect{std::round(cursor_x + g->bearing_x), std::round(baseline_y - g->bearing_y), g->width, g->height},
               g->u0,
               g->v0,
               g->u1,
               g->v1,
               color,
               gamma);
    }
    cursor_x += g->advance;
  }
  return cursor_x - x;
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

  const std::uint32_t px = pt_to_px(size_pt, dpr_);
  const float limit = max_width > 20.0F ? max_width : 100000.0F;

  std::string current;
  std::size_t line_start = 0;
  float cur_w = 0.0F;
  std::size_t pos = 0;

  while (pos < utf8.size()) {
    char32_t cp = 0;
    const std::size_t len = decode_utf8(utf8, pos, cp);
    if (cp == U'\r') {
      pos += len;
      continue;
    }
    if (cp == U'\n') {
      lines.push_back(
          WrappedLine{.text = std::move(current), .byte_start = line_start, .byte_end = pos, .width = cur_w});
      current.clear();
      cur_w = 0.0F;
      pos += len;
      line_start = pos;
      continue;
    }

    const auto* g = get_glyph(style, px, cp);
    const float adv = g != nullptr ? g->advance : size_pt * 0.5F;

    if (!current.empty() && cur_w + adv > limit) {
      if (!is_cjk_or_wide(cp)) {
        const auto sp = current.rfind(' ');
        if (sp != std::string::npos && sp > current.size() / 3U) {
          std::string head = current.substr(0, sp);
          std::string tail = current.substr(sp + 1);
          const float head_w = measure_text(head, size_pt, style);
          const std::size_t split_byte = line_start + sp;
          lines.push_back(
              WrappedLine{.text = std::move(head), .byte_start = line_start, .byte_end = split_byte, .width = head_w});
          line_start = split_byte + 1;
          current = std::move(tail);
          cur_w = measure_text(current, size_pt, style);
        } else {
          lines.push_back(
              WrappedLine{.text = std::move(current), .byte_start = line_start, .byte_end = pos, .width = cur_w});
          current.clear();
          cur_w = 0.0F;
          line_start = pos;
        }
      } else {
        lines.push_back(
            WrappedLine{.text = std::move(current), .byte_start = line_start, .byte_end = pos, .width = cur_w});
        current.clear();
        cur_w = 0.0F;
        line_start = pos;
      }
    }

    current.append(utf8.substr(pos, len));
    cur_w += adv;
    pos += len;
  }

  lines.push_back(
      WrappedLine{.text = std::move(current), .byte_start = line_start, .byte_end = utf8.size(), .width = cur_w});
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
    return 0;
  }
  const std::uint32_t px = pt_to_px(size_pt, dpr_);
  float cursor = 0.0F;
  std::size_t pos = 0;
  while (pos < utf8.size()) {
    char32_t cp = 0;
    const std::size_t len = decode_utf8(utf8, pos, cp);
    if (cp == U'\n' || cp == U'\r') {
      pos += len;
      continue;
    }
    const auto* g = get_glyph(style, px, cp);
    const float adv = g != nullptr ? g->advance : 0.0F;
    if (local_x < cursor + adv * 0.5F) {
      return pos;
    }
    cursor += adv;
    pos += len;
  }
  return utf8.size();
}

std::size_t FontAtlas::hit_test_x(std::string_view utf8, float size_pt, float local_x) {
  return hit_test_x(utf8, size_pt, FontStyle::regular, local_x);
}

float FontAtlas::caret_x_for_offset(std::string_view utf8, std::size_t byte_offset, float size_pt, FontStyle style) {
  const std::size_t clamped = std::min(byte_offset, utf8.size());
  return measure_text(utf8.substr(0, clamped), size_pt, style);
}

// Backward-compatible FontRole wrappers
float FontAtlas::measure_line(std::string_view utf8, FontRole role, float size_pt) {
  return measure_text(utf8, size_pt, role_to_style(role));
}

TextBlockMetrics FontAtlas::measure_wrapped(std::string_view utf8, FontRole role, float size_pt, float max_width) {
  return measure_wrapped(utf8, size_pt, max_width, role_to_style(role));
}

float FontAtlas::draw_line(DrawList& dl,
                           float x,
                           float y_top,
                           std::string_view utf8,
                           FontRole role,
                           float size_pt,
                           Color color,
                           float max_width,
                           bool ellipsis) {
  const FontStyle style = role_to_style(role);
  const auto m = metrics(size_pt, style);
  return draw_text_baseline(dl, x, y_top + m.ascent, utf8, size_pt, color, style, max_width, ellipsis);
}

TextBlockMetrics FontAtlas::draw_wrapped(DrawList& dl,
                                         float x,
                                         float y_top,
                                         std::string_view utf8,
                                         FontRole role,
                                         float size_pt,
                                         Color color,
                                         float max_width) {
  return draw_wrapped(dl, x, y_top, utf8, size_pt, color, max_width, role_to_style(role));
}

}  // namespace orangutan::vkui
