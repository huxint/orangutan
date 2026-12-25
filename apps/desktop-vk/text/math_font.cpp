#include "text/_impl/font_atlas_impl.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include <hb-ot.h>
#include <hb.h>

namespace orangutan::vkui {

bool FontAtlas::has_math_font() const noexcept {
  if (!impl_ || impl_->math_face == kNoFace) {
    return false;
  }
  const FaceSlot* slot = impl_->face_slot(impl_->math_face);
  return slot != nullptr && slot->hb != nullptr && hb_ot_math_has_data(hb_font_get_face(slot->hb)) != 0;
}

MathConstants FontAtlas::math_constants(float size_pt) {
  const std::uint32_t px = math_pt_to_px(size_pt);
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
  mc.radical_degree_bottom_raise_percent = get_pct(HB_OT_MATH_CONSTANT_RADICAL_DEGREE_BOTTOM_RAISE_PERCENT, 0.55F);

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
    const auto hcp = static_cast<hb_codepoint_t>(cp);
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

  const std::uint32_t px = math_pt_to_px(size_pt);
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
  gm.top_accent_x = static_cast<float>(hb_ot_math_get_glyph_top_accent_attachment(hb, glyph_id)) * inv_64_dpr;

  impl_->math_metrics_cache.emplace(key, gm);
  return gm;
}

std::vector<MathGlyphVariant> FontAtlas::math_glyph_variants(std::uint32_t glyph_id, float size_pt, bool vertical) {
  std::vector<MathGlyphVariant> out;
  FaceSlot* slot = (impl_ && impl_->math_face != kNoFace) ? impl_->face_slot(impl_->math_face) : nullptr;
  if (glyph_id == 0U || slot == nullptr || slot->hb == nullptr) {
    return out;
  }

  const std::uint32_t px = math_pt_to_px(size_pt);
  impl_->ensure_face_px(*slot, px);
  hb_font_t* hb = slot->hb;
  const hb_direction_t dir = vertical ? HB_DIRECTION_TTB : HB_DIRECTION_LTR;
  const float inv_64_dpr = 1.0F / (64.0F * dpr_);

  std::array<hb_ot_math_glyph_variant_t, 32> buf{};
  auto count = static_cast<unsigned int>(buf.size());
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

  const std::uint32_t px = math_pt_to_px(size_pt);
  impl_->ensure_face_px(*slot, px);
  hb_font_t* hb = slot->hb;
  const hb_direction_t dir = vertical ? HB_DIRECTION_TTB : HB_DIRECTION_LTR;
  const float inv_64_dpr = 1.0F / (64.0F * dpr_);

  std::array<hb_ot_math_glyph_part_t, 16> buf{};
  auto count = static_cast<unsigned int>(buf.size());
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

}  // namespace orangutan::vkui
