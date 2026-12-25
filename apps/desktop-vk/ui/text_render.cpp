#include "ui/text_render.hpp"

#include <algorithm>
#include <cmath>

namespace orangutan::vkui {
namespace {

constexpr std::uint8_t kNoFaceId = 0x7FU;

[[nodiscard]] float text_gamma_for(Color color) noexcept {
  const float lum = 0.2126F * color.r + 0.7152F * color.g + 0.0722F * color.b;
  return lum > 0.55F ? 1.04F : 0.80F;
}

/// Emit one shaped glyph (optionally with streaming reveal FX & pixel particles),
/// culling glyphs outside `dl.current_clip_px()` before calling FreeType rasterization.
void emit_shaped_glyph_impl(DrawList& dl,
                            FontAtlas& atlas,
                            const ShapedGlyph& g,
                            float origin_x,
                            float baseline_y,
                            std::uint32_t px_size,
                            Color color,
                            float gamma,
                            const GlyphRevealSample* reveal_sample,
                            bool emit_particles,
                            std::uint64_t doc_key,
                            std::uint32_t doc_byte) {
  if (color.a <= 0.001F || dl.opacity() <= 0.001F) {
    return;
  }
  const Rect clip_px = dl.current_clip_px();
  if (clip_px.w <= 0.0F || clip_px.h <= 0.0F) {
    return;
  }

  const float dpr = atlas.dpr();
  const float phys_x = (origin_x + g.x + g.x_offset) * dpr;
  const float phys_y = (baseline_y + g.y_offset) * dpr;

  const float extra_pad_px = (reveal_sample != nullptr && !reveal_sample->settled)
                                 ? (reveal_sample->effect_param_px * 2.0F + 10.0F) * dpr
                                 : 0.0F;
  const float margin_x = std::max(static_cast<float>(px_size) * 1.5F, std::abs(g.advance) * dpr) + 8.0F + extra_pad_px;
  const float margin_y = static_cast<float>(px_size) * 1.6F + 8.0F + extra_pad_px;
  if (phys_x + margin_x <= clip_px.x || phys_x - margin_x >= clip_px.x + clip_px.w || phys_y + margin_y <= clip_px.y ||
      phys_y - margin_y >= clip_px.y + clip_px.h) {
    return;
  }

  const bool single_bin = atlas.is_mono_face(g.face) || (g.face == atlas.math_face_id());
  int int_phys_x = 0;
  std::uint8_t subpx_bin = 0U;
  if (single_bin) {
    int_phys_x = static_cast<int>(std::round(phys_x));
  } else if (dpr >= 2.0F) {
    const float q2 = std::floor(phys_x * 2.0F + 0.5F);
    int_phys_x = static_cast<int>(std::floor(q2 * 0.5F));
    subpx_bin = static_cast<std::uint8_t>((static_cast<int>(q2) - int_phys_x * 2) * 2);
  } else {
    const float q4 = std::floor(phys_x * 4.0F + 0.5F);
    int_phys_x = static_cast<int>(std::floor(q4 * 0.25F));
    subpx_bin = static_cast<std::uint8_t>(static_cast<int>(q4) - int_phys_x * 4);
  }
  const int int_phys_y = static_cast<int>(std::round(phys_y));

  const GlyphEntry* entry = atlas.rasterize_glyph(g.face, g.glyph, px_size, subpx_bin);
  if (entry == nullptr || entry->bitmap_w_px == 0U || entry->bitmap_h_px == 0U) {
    return;
  }

  const float inv_dpr = 1.0F / dpr;
  const Rect r{
      static_cast<float>(int_phys_x + entry->bitmap_left_px) * inv_dpr,
      static_cast<float>(int_phys_y - entry->bitmap_top_px) * inv_dpr,
      static_cast<float>(entry->bitmap_w_px) * inv_dpr,
      static_cast<float>(entry->bitmap_h_px) * inv_dpr,
  };

  if (reveal_sample == nullptr || reveal_sample->settled) {
    dl.glyph(r, entry->u0, entry->v0, entry->u1, entry->v1, color, gamma);
    return;
  }

  if (reveal_sample->visible && reveal_sample->alpha > 0.002F) {
    const Color tinted = color.with_alpha(color.a * std::clamp(reveal_sample->alpha, 0.0F, 1.0F));
    dl.glyph_fx(r,
                entry->u0,
                entry->v0,
                entry->u1,
                entry->v1,
                tinted,
                reveal_sample->effect,
                reveal_sample->effect_param_px,
                gamma);
  }

  if (emit_particles && reveal_sample->age_sec > 0.0F) {
    const PixelParticleBatch batch =
        sample_pixel_trail_particles(doc_key, doc_byte, r.x, r.y, r.w, r.h, reveal_sample->age_sec);
    for (std::uint8_t pi = 0U; pi < batch.count; ++pi) {
      const PixelParticle& p = batch.items[pi];
      dl.rect(Rect{p.x, p.y, p.size, p.size}, 0.0F, color.with_alpha(color.a * p.alpha));
    }
  }
}

[[nodiscard]] bool
is_line_vertically_clipped(const DrawList& dl, float baseline_y, std::uint32_t px, float dpr) noexcept {
  const Rect clip_px = dl.current_clip_px();
  if (clip_px.w <= 0.0F || clip_px.h <= 0.0F || dl.opacity() <= 0.001F) {
    return true;
  }
  const float base_px = baseline_y * dpr;
  const float margin = static_cast<float>(px) * 1.8F + 12.0F;
  return (base_px + margin <= clip_px.y) || (base_px - margin >= clip_px.y + clip_px.h);
}

}  // namespace

float draw_text_baseline(DrawList& dl,
                         FontAtlas& atlas,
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
  const std::uint32_t px = atlas.pt_to_px(size_pt);
  const float gamma = text_gamma_for(color);
  const ShapedLine& shaped = atlas.shape_line(utf8, size_pt, style);

  if (color.a <= 0.001F || is_line_vertically_clipped(dl, baseline_y, px, atlas.dpr())) {
    if (max_width <= 0.0F || shaped.width <= max_width + 0.25F) {
      return shaped.width;
    }
    return std::min(shaped.width, max_width);
  }

  if (max_width <= 0.0F || shaped.width <= max_width + 0.25F) {
    for (const auto& g : shaped.glyphs) {
      emit_shaped_glyph_impl(dl, atlas, g, x, baseline_y, px, color, gamma, nullptr, false, 0ULL, 0U);
    }
    return shaped.width;
  }

  const ShapedLine* ellipsis_line = ellipsis ? &atlas.shape_line("…", size_pt, style) : nullptr;
  const float ellipsis_w = ellipsis_line != nullptr ? ellipsis_line->width : 0.0F;
  if (ellipsis_line != nullptr && ellipsis_w > max_width + 0.25F) {
    return 0.0F;
  }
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
      emit_shaped_glyph_impl(dl, atlas, shaped.glyphs[k], x, baseline_y, px, color, gamma, nullptr, false, 0ULL, 0U);
    }
    drawn_w = cluster_end_x;
    i = j;
  }

  if (ellipsis_line != nullptr) {
    for (const auto& g : ellipsis_line->glyphs) {
      emit_shaped_glyph_impl(dl, atlas, g, x + drawn_w, baseline_y, px, color, gamma, nullptr, false, 0ULL, 0U);
    }
    drawn_w += ellipsis_line->width;
  }
  return drawn_w;
}

float draw_text_baseline_reveal(DrawList& dl,
                                FontAtlas& atlas,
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
      !reveal.tracker->has_unsettled_in_range(reveal.doc_plain_begin,
                                              reveal.doc_plain_end,
                                              reveal.now_sec,
                                              reveal.style)) {
    return draw_text_baseline(dl, atlas, x, baseline_y, utf8, size_pt, color, style);
  }

  const std::uint32_t px = atlas.pt_to_px(size_pt);
  const float gamma = text_gamma_for(color);
  const ShapedLine& shaped = atlas.shape_line(utf8, size_pt, style);
  if (color.a <= 0.001F || is_line_vertically_clipped(dl, baseline_y, px, atlas.dpr())) {
    return shaped.width;
  }

  const std::uint32_t span = std::max<std::uint32_t>(1U, reveal.doc_plain_end - reveal.doc_plain_begin);
  const std::size_t glyph_count = std::max<std::size_t>(1U, shaped.glyphs.size());

  bool has_prev_cluster = false;
  std::uint32_t prev_cluster = 0U;
  for (std::size_t gi = 0U; gi < shaped.glyphs.size(); ++gi) {
    const ShapedGlyph& g = shaped.glyphs[gi];
    const std::uint32_t local_off =
        reveal.map_span_linearly ? static_cast<std::uint32_t>((gi * static_cast<std::size_t>(span)) / glyph_count)
                                 : std::min<std::uint32_t>(g.cluster, span - 1U);
    const std::uint32_t doc_byte = reveal.doc_plain_begin + local_off;
    const GlyphRevealSample sample = reveal.tracker->sample(doc_byte, reveal.now_sec, reveal.style);
    const bool distinct_cluster = !has_prev_cluster || g.cluster != prev_cluster;
    has_prev_cluster = true;
    prev_cluster = g.cluster;

    if (sample.settled) {
      emit_shaped_glyph_impl(dl, atlas, g, x, baseline_y, px, color, gamma, nullptr, false, 0ULL, 0U);
    } else {
      const bool emit_particles = (reveal.style == StreamRevealStyle::pixel_trail) && distinct_cluster;
      emit_shaped_glyph_impl(dl,
                             atlas,
                             g,
                             x,
                             baseline_y,
                             px,
                             color,
                             gamma,
                             &sample,
                             emit_particles,
                             reveal.doc_key,
                             doc_byte);
    }
  }
  return shaped.width;
}

float draw_text(DrawList& dl,
                FontAtlas& atlas,
                float x,
                float y_top,
                std::string_view utf8,
                float size_pt,
                Color color,
                FontStyle style) {
  const auto m = atlas.metrics(size_pt, style);
  return draw_text_baseline(dl, atlas, x, y_top + m.ascent, utf8, size_pt, color, style);
}

float draw_text_centered_y(DrawList& dl,
                           FontAtlas& atlas,
                           float x,
                           float box_y,
                           float box_h,
                           std::string_view utf8,
                           float size_pt,
                           Color color,
                           FontStyle style,
                           float max_width,
                           bool ellipsis) {
  const auto m = atlas.metrics(size_pt, style);
  return draw_text_baseline(dl,
                            atlas,
                            x,
                            box_y + m.baseline_offset_for_center(box_h),
                            utf8,
                            size_pt,
                            color,
                            style,
                            max_width,
                            ellipsis);
}

float draw_text_ellipsis(DrawList& dl,
                         FontAtlas& atlas,
                         float x,
                         float y_top,
                         float max_width,
                         std::string_view utf8,
                         float size_pt,
                         Color color,
                         FontStyle style) {
  const auto m = atlas.metrics(size_pt, style);
  return draw_text_baseline(dl, atlas, x, y_top + m.ascent, utf8, size_pt, color, style, max_width, true);
}

TextBlockMetrics draw_wrapped(DrawList& dl,
                              FontAtlas& atlas,
                              float x,
                              float y_top,
                              std::string_view utf8,
                              float size_pt,
                              Color color,
                              float max_width,
                              FontStyle style) {
  const auto m = atlas.metrics(size_pt, style);
  float max_w = 0.0F;
  float baseline = y_top + m.ascent;
  std::size_t line_count = 0U;
  atlas.for_each_wrapped_line(
      utf8,
      size_pt,
      max_width,
      style,
      [&dl, &atlas, x, size_pt, color, style, &m, &max_w, &baseline, &line_count](const WrappedLineView& line) {
        const float lw = draw_text_baseline(dl, atlas, x, baseline, line.text, size_pt, color, style);
        max_w = std::max(max_w, lw);
        baseline += m.line_height;
        ++line_count;
      });
  return TextBlockMetrics{
      .width = max_w,
      .height = static_cast<float>(line_count) * m.line_height,
      .line_count = line_count,
  };
}

void draw_math_glyph(DrawList& dl,
                     FontAtlas& atlas,
                     std::uint32_t glyph_id,
                     float x,
                     float baseline_y,
                     float size_pt,
                     Color color) {
  const std::uint8_t math_face = atlas.math_face_id();
  if (glyph_id == 0U || math_face == kNoFaceId) {
    return;
  }
  const std::uint32_t px = atlas.math_pt_to_px(size_pt);
  const float gamma = text_gamma_for(color);
  const ShapedGlyph g{.glyph = glyph_id, .face = math_face, .x = 0.0F};
  emit_shaped_glyph_impl(dl, atlas, g, x, baseline_y, px, color, gamma, nullptr, false, 0ULL, 0U);
}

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
                            const GlyphRevealSample& sample) {
  const std::uint8_t math_face = atlas.math_face_id();
  if (glyph_id == 0U || math_face == kNoFaceId) {
    return;
  }
  if (sample.settled) {
    draw_math_glyph(dl, atlas, glyph_id, x, baseline_y, size_pt, color);
    return;
  }
  const std::uint32_t px = atlas.math_pt_to_px(size_pt);
  const float gamma = text_gamma_for(color);
  const ShapedGlyph g{.glyph = glyph_id, .face = math_face, .x = 0.0F};
  const bool emit_particles = (style == StreamRevealStyle::pixel_trail);
  emit_shaped_glyph_impl(dl, atlas, g, x, baseline_y, px, color, gamma, &sample, emit_particles, doc_key, doc_byte);
}

}  // namespace orangutan::vkui
