#include "doc/markdown_render.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include "doc/markdown_render_internal.hpp"

namespace orangutan::vkui::md {
namespace {

struct ScopedOpacity {
  DrawList& dl;
  float prev{1.0F};

  ScopedOpacity(DrawList& draw_list, float mul) noexcept : dl{draw_list}, prev{draw_list.opacity()} {
    if (mul < 0.999F) {
      dl.set_opacity(prev * std::clamp(mul, 0.0F, 1.0F));
    }
  }
  ScopedOpacity(const ScopedOpacity&) = delete;
  ScopedOpacity& operator=(const ScopedOpacity&) = delete;
  ~ScopedOpacity() noexcept {
    dl.set_opacity(prev);
  }
};

[[nodiscard]] constexpr std::uint64_t hash_block_key(std::uint64_t doc_key, std::size_t bi) noexcept {
  return doc_key ^ (static_cast<std::uint64_t>(bi) * 1315423911ULL + 0x9E3779B97F4A7C15ULL);
}

[[nodiscard]] std::string format_tooltip_text(std::string_view raw) {
  if (!raw.contains('\n')) {
    return std::string{raw};
  }
  std::string out;
  out.reserve(raw.size() + 8U);
  for (const char ch : raw) {
    if (ch == '\n') {
      if (!out.empty() && out.back() != ' ') {
        out.append(" · ");
      }
    } else if (ch != '\r') {
      out.push_back(ch);
    }
  }
  return out;
}

[[nodiscard]] bool is_static_tab_underline(const LaidBlock& blk, const LaidDecor& d) noexcept {
  if (blk.active_tab_rect.w <= 0.0F || d.kind != LaidDecor::Kind::rect || d.scroll_group != 0U) {
    return false;
  }
  const float exp_x = blk.active_tab_rect.x + 2.0F;
  const float exp_y = blk.active_tab_rect.bottom() - 1.5F;
  const float exp_w = std::max(8.0F, blk.active_tab_rect.w - 4.0F);
  return std::abs(d.rect.x - exp_x) < 0.6F && std::abs(d.rect.y - exp_y) < 0.6F && std::abs(d.rect.w - exp_w) < 0.6F &&
         std::abs(d.rect.h - 2.5F) < 0.6F;
}

[[nodiscard]] bool is_card_backdrop_decor(const LaidBlock& blk, const LaidDecor& d) noexcept {
  return d.kind == LaidDecor::Kind::rect && d.scroll_group == 0U && d.rect.w >= blk.width - 1.0F && d.rect.h >= 40.0F;
}

[[nodiscard]] std::uint64_t effective_filter_focus_id(const PaintOptions& options) noexcept {
  if (options.filter_focus_id != 0ULL) {
    return options.filter_focus_id;
  }
  return options.doc_key != 0ULL ? widget_id("md.table.filter", options.doc_key) : kMdTableFilterFocusId;
}

[[nodiscard]] bool can_toggle_block_expanded(const PaintOptions& options) noexcept {
  return static_cast<bool>(options.on_mutate_block) || static_cast<bool>(options.on_toggle_code_collapse);
}

[[nodiscard]] std::function<void()> make_copy_handler(const std::shared_ptr<const LaidBlock>& blk_ptr,
                                                      std::size_t ai,
                                                      std::function<void(std::string_view)> copy_fn,
                                                      std::function<void(std::string)> toast_fn,
                                                      const char* toast_msg) {
  return [blk_ptr, ai, copy_fn = std::move(copy_fn), toast_fn = std::move(toast_fn), toast_msg]() {
    if (ai < blk_ptr->actions.size() && copy_fn) {
      copy_fn(blk_ptr->actions[ai].payload);
      if (toast_fn) {
        toast_fn(toast_msg);
      }
    }
  };
}

[[nodiscard]] std::function<void()> make_expand_toggle_handler(const PaintOptions& options, std::size_t bi) {
  return [mutate = options.on_mutate_block, fallback = options.on_toggle_code_collapse, bi]() {
    if (mutate) {
      mutate(bi, [](BlockUiState& st) { st.expanded = !st.expanded; });
    } else if (fallback) {
      fallback(bi);
    }
  };
}

void draw_decor(UiCtx& ctx,
                const LaidDecor& d,
                float ox,
                float oy,
                std::uint32_t doc_plain_offset,
                const PaintReveal& reveal) {
  float alpha_mul = 1.0F;
  if (reveal.tracker != nullptr && d.plain_end > d.plain_begin) {
    const std::uint32_t p0 = doc_plain_offset + d.plain_begin;
    const std::uint32_t p1 = doc_plain_offset + d.plain_end;
    if (reveal.tracker->has_unsettled_in_range(p0, p1, reveal.now_sec, reveal.style)) {
      const std::uint32_t mid = p0 + (p1 - p0) / 2U;
      const GlyphRevealSample s = reveal.tracker->sample(mid, reveal.now_sec, reveal.style);
      if (!s.visible || s.alpha <= 0.002F) {
        return;
      }
      alpha_mul = std::clamp(s.alpha, 0.0F, 1.0F);
    }
  }
  const Color fill = alpha_mul < 0.999F ? d.fill.with_alpha(d.fill.a * alpha_mul) : d.fill;
  const Color border = alpha_mul < 0.999F ? d.border.with_alpha(d.border.a * alpha_mul) : d.border;
  const Rect r = d.rect.translated(ox, oy);
  switch (d.kind) {
    case LaidDecor::Kind::rect:
      ctx.dl.rect(r, d.radius, fill, border, d.border_w);
      break;
    case LaidDecor::Kind::divider:
      ctx.dl.divider(r.x, r.y, r.w, fill, std::max(1.0F, r.h));
      break;
    case LaidDecor::Kind::circle:
      ctx.dl.circle(r.center_x(), r.center_y(), r.w * 0.5F, fill, border, d.border_w);
      break;
    case LaidDecor::Kind::checkbox:
      if (d.checked) {
        ctx.dl.rect(r, d.radius, fill);
        ctx.dl.icon(IconKind::check, r.center_x(), r.center_y(), 10.0F, border);
      } else {
        ctx.dl.rect(r, d.radius, fill, border, d.border_w);
      }
      break;
    case LaidDecor::Kind::icon:
      ctx.dl.icon(d.icon, r.center_x(), r.center_y(), r.w, fill);
      break;
    case LaidDecor::Kind::code_fade:
      ctx.dl.rect_gradient(r, 0.0F, fill.with_alpha(0.0F), fill.with_alpha(0.98F * alpha_mul));
      break;
    case LaidDecor::Kind::wavy_underline: {
      const float step = 3.2F;
      const float amp = std::max(1.1F, r.h * 0.5F);
      const float mid_y = r.y + amp;
      float px = r.x;
      int seg = 0;
      while (px < r.x + r.w - 0.5F) {
        const float nx = std::min(r.x + r.w, px + step);
        const float y0 = (seg % 2 == 0) ? (mid_y - amp) : (mid_y + amp);
        const float y1 = (seg % 2 == 0) ? (mid_y + amp) : (mid_y - amp);
        ctx.dl.line(px, y0, nx, y1, 1.15F, fill);
        px = nx;
        ++seg;
      }
      break;
    }
    case LaidDecor::Kind::math_shimmer: {
      ctx.request_frame(FrameDemand::ambient);
      ctx.dl.rect(r, d.radius, fill.with_alpha(0.14F));
      const float sweep_w = std::clamp(r.w * 0.34F, 48.0F, 180.0F);
      const float phase = std::fmod(ctx.time_sec * 0.65F, 1.0F);
      const float sx = r.x - sweep_w + phase * (r.w + sweep_w);
      const float x0 = std::max(r.x, sx);
      const float x1 = std::min(r.x + r.w, sx + sweep_w);
      if (x1 > x0 + 1.0F) {
        ctx.dl.rect(Rect{x0, r.y, x1 - x0, r.h}, d.radius, fill.with_alpha(0.55F));
      }
      break;
    }
    case LaidDecor::Kind::line:
      ctx.dl.line(r.x + d.aux[0], r.y + d.aux[1], r.x + d.aux[2], r.y + d.aux[3], std::max(0.5F, d.border_w), fill);
      break;
    case LaidDecor::Kind::dashed_line:
      ctx.dl.dashed_line(r.x + d.aux[0],
                         r.y + d.aux[1],
                         r.x + d.aux[2],
                         r.y + d.aux[3],
                         std::max(0.5F, d.border_w),
                         fill,
                         d.aux[4] > 0.0F ? d.aux[4] : 5.0F,
                         d.aux[5] > 0.0F ? d.aux[5] : 4.0F);
      break;
    case LaidDecor::Kind::triangle:
      ctx.dl.triangle(r.x + d.aux[0],
                      r.y + d.aux[1],
                      r.x + d.aux[2],
                      r.y + d.aux[3],
                      r.x + d.aux[4],
                      r.y + d.aux[5],
                      fill,
                      d.radius);
      break;
    case LaidDecor::Kind::arc:
      ctx.dl.arc(r.center_x(), r.center_y(), d.radius, d.aux[0], d.aux[1], std::max(0.5F, d.border_w), fill);
      break;
    case LaidDecor::Kind::rect_gradient:
      if (d.aux[0] > 0.5F) {
        ctx.dl.rect_gradient_h(r, d.radius, fill, border);
      } else {
        ctx.dl.rect_gradient(r, d.radius, fill, border);
      }
      break;
    case LaidDecor::Kind::rect_hatched:
      ctx.dl.rect_hatched(r,
                          d.radius,
                          fill,
                          border,
                          d.aux[0] > 0.0F ? d.aux[0] : 6.0F,
                          d.aux[1] > 0.0F ? d.aux[1] : 0.38F,
                          d.aux[2]);
      break;
    case LaidDecor::Kind::ring:
      ctx.dl.ring(r.center_x(), r.center_y(), d.radius, std::max(0.5F, d.border_w), fill);
      break;
  }
}

void draw_math_glyphs(UiCtx& ctx,
                      const LaidBlock& blk,
                      float ox,
                      float oy,
                      const Rect& clip,
                      std::uint8_t scroll_group,
                      std::uint32_t doc_plain_offset,
                      std::uint64_t doc_key,
                      const PaintReveal& reveal,
                      float body_reveal_y,
                      float body_reveal_alpha) {
  const std::size_t n = blk.math_glyphs.size();
  std::size_t i = 0U;
  while (i < n) {
    const LaidMathGlyph& first = blk.math_glyphs[i];
    if (first.scroll_group != scroll_group) {
      ++i;
      continue;
    }

    // Group contiguous math glyphs belonging to the same formula span so inline math reveals left-to-right.
    std::size_t group_end = i + 1U;
    while (group_end < n && blk.math_glyphs[group_end].scroll_group == scroll_group &&
           blk.math_glyphs[group_end].plain_begin == first.plain_begin &&
           blk.math_glyphs[group_end].plain_end == first.plain_end) {
      ++group_end;
    }

    const std::uint32_t p0 = doc_plain_offset + first.plain_begin;
    const std::uint32_t p1 = doc_plain_offset + first.plain_end;
    const bool group_unsettled = (reveal.tracker != nullptr) && (first.plain_end > first.plain_begin) &&
                                 reveal.tracker->has_unsettled_in_range(p0, p1, reveal.now_sec, reveal.style);
    const std::size_t group_count = group_end - i;
    const std::uint32_t span = std::max<std::uint32_t>(1U, p1 - p0);

    for (std::size_t k = 0U; k < group_count; ++k) {
      const LaidMathGlyph& mg = blk.math_glyphs[i + k];
      const float by = oy + mg.baseline_y;
      if (by + mg.pt * 1.5F < clip.y - 8.0F || by - mg.pt * 2.5F > clip.y + clip.h + 8.0F) {
        continue;
      }
      const float local_alpha =
          (body_reveal_alpha < 0.995F && mg.baseline_y >= body_reveal_y) ? body_reveal_alpha : 1.0F;
      if (local_alpha <= 0.002F) {
        continue;
      }
      const ScopedOpacity op{ctx.dl, local_alpha};
      if (!group_unsettled) {
        draw_math_glyph(ctx.dl, ctx.atlas, mg.glyph_id, ox + mg.x, by, mg.pt, mg.color);
        continue;
      }
      const std::uint32_t doc_byte =
          p0 + static_cast<std::uint32_t>((k * static_cast<std::size_t>(span)) / group_count);
      const GlyphRevealSample sample = reveal.tracker->sample(doc_byte, reveal.now_sec, reveal.style);
      draw_math_glyph_reveal(ctx.dl,
                             ctx.atlas,
                             mg.glyph_id,
                             ox + mg.x,
                             by,
                             mg.pt,
                             mg.color,
                             doc_key,
                             doc_byte,
                             reveal.style,
                             sample);
    }

    i = group_end;
  }
}

[[nodiscard]] float
run_leading_reveal_alpha(const LaidRun& run, std::uint32_t doc_plain_offset, const PaintReveal& reveal) noexcept {
  if (reveal.tracker == nullptr || run.plain_end <= run.plain_begin) {
    return 1.0F;
  }
  const std::uint32_t p0 = doc_plain_offset + run.plain_begin;
  const std::uint32_t p1 = doc_plain_offset + run.plain_end;
  if (!reveal.tracker->has_unsettled_in_range(p0, p1, reveal.now_sec, reveal.style)) {
    return 1.0F;
  }
  return std::clamp(reveal.tracker->sample(p0, reveal.now_sec, reveal.style).alpha, 0.0F, 1.0F);
}

void draw_run_with_reveal(UiCtx& ctx,
                          const LaidRun& run,
                          float ox,
                          float oy,
                          std::uint32_t doc_plain_offset,
                          std::uint64_t doc_key,
                          const PaintReveal& reveal,
                          Color color) {
  const float rx = ox + run.box.x + run_text_pad_x(run.role);
  const float baseline = oy + run.baseline;

  const bool eligible = (reveal.tracker != nullptr) && (run.plain_end > run.plain_begin) &&
                        (run.selectable || run.role == RunRole::math_text);
  if (!eligible) {
    draw_text_baseline(ctx.dl, ctx.atlas, rx, baseline, run.text, run.pt, color, run.font);
    return;
  }

  const TextRevealRun tr{
      .tracker = reveal.tracker,
      .style = reveal.style,
      .doc_key = doc_key,
      .doc_plain_begin = doc_plain_offset + run.plain_begin,
      .doc_plain_end = doc_plain_offset + run.plain_end,
      .now_sec = reveal.now_sec,
      .map_span_linearly = (run.role == RunRole::math_text),
  };
  draw_text_baseline_reveal(ctx.dl, ctx.atlas, rx, baseline, run.text, run.pt, color, run.font, tr);
}

/// Shared painter for one scroll group (`0` normal or `1` hscroll): selection highlights, text runs, and math glyphs.
void paint_block_runs_layer(UiCtx& ctx,
                            const LaidBlock& blk,
                            float ox,
                            float oy,
                            const Rect& clip,
                            const Rect& sel_clip,
                            std::uint8_t scroll_group,
                            std::uint32_t doc_plain_offset,
                            const MarkdownStyle& style,
                            const PaintOptions& options,
                            bool draw_sel,
                            float body_reveal_y,
                            float body_reveal_alpha) {
  if (draw_sel) {
    draw_block_selection_highlights(ctx,
                                    blk,
                                    ox,
                                    oy,
                                    doc_plain_offset,
                                    *ctx.text_selection,
                                    style,
                                    scroll_group,
                                    sel_clip);
  }
  const Theme& th = ctx.theme;
  for (const auto& run : blk.runs) {
    if (run.scroll_group != scroll_group) {
      continue;
    }
    const Rect r = run.box.translated(ox, oy);
    if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
      continue;
    }
    const float local_alpha = (body_reveal_alpha < 0.995F && run.box.y >= body_reveal_y) ? body_reveal_alpha : 1.0F;
    if (local_alpha <= 0.002F) {
      continue;
    }
    const ScopedOpacity op{ctx.dl, local_alpha};
    const float decor_a = run_leading_reveal_alpha(run, doc_plain_offset, options.reveal);
    if (run.role == RunRole::math_anchor || run.role == RunRole::diagram_anchor) {
      continue;
    }

    Color col = run.color;
    if (run.role == RunRole::link && !run.url.empty()) {
      const bool link_hov = ctx.is_hovered(r);
      if (link_hov) {
        col = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 1.0F} : lerp_color(run.color, th.accent_hover, 0.45F);
        if (run.url != run.text) {
          ctx.set_tooltip(r, run.url);
        }
      }
      if (decor_a > 0.002F) {
        const float ul_a = (link_hov ? 0.90F : 0.26F) * decor_a;
        ctx.dl.divider(r.x, oy + run.baseline + 2.5F, r.w, col.with_alpha(col.a * ul_a), 1.0F);
      }
    }
    draw_run_with_reveal(ctx, run, ox, oy, doc_plain_offset, options.doc_key, options.reveal, col);
    if (run.role == RunRole::strikethrough && decor_a > 0.002F) {
      ctx.dl.divider(r.x, r.y + r.h * 0.54F, r.w, col.with_alpha(col.a * decor_a), 1.0F);
    }
  }
  draw_math_glyphs(ctx,
                   blk,
                   ox,
                   oy,
                   clip,
                   scroll_group,
                   doc_plain_offset,
                   options.doc_key,
                   options.reveal,
                   body_reveal_y,
                   body_reveal_alpha);
}

struct GhostPillSpec {
  bool hover_only{false};
  bool has_icon{false};
  IconKind icon{IconKind::copy};
  float icon_size{11.5F};
  float icon_x_off{11.0F};
  float label_x_off{21.0F};
  float radius{kRadiusSm};
  float smooth_speed{20.0F};
  bool accent_hover{false};
  bool filled_rest{false};
};

void draw_ghost_pill(UiCtx& ctx,
                     const MarkdownStyle& style,
                     Rect r,
                     std::uint64_t act_key,
                     std::string_view label,
                     const GhostPillSpec& spec,
                     bool blk_hovered,
                     float blk_vis_t,
                     std::function<void()> on_click) {
  const float vis = spec.hover_only ? blk_vis_t : 1.0F;
  if (vis <= 0.01F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hov = (!spec.hover_only || blk_hovered) && ctx.is_hovered(r);
  const float ht = ctx.smooth(act_key, hov ? 1.0F : 0.0F, spec.smooth_speed);

  if (spec.hover_only || spec.filled_rest) {
    const Color base_bg = spec.hover_only
                              ? (style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.14F} : th.panel.with_alpha(0.92F))
                              : (style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.20F} : th.fill(1.15F));
    const Color hov_bg = spec.accent_hover ? (style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.24F} : th.accent_soft)
                                           : (style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.24F} : th.hover);
    const Color bg = lerp_color(base_bg, hov_bg, ht);
    ctx.dl.rect(r, spec.radius, bg.with_alpha(bg.a * vis));
  } else if (ht > 0.01F) {
    const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.16F} : th.hover;
    ctx.dl.rect(r, spec.radius, hov_bg.with_alpha(hov_bg.a * ht));
  }

  Color rest_fg = style.on_accent ? style.muted : style.muted.with_alpha(spec.hover_only ? 0.90F : 0.72F);
  if (!spec.hover_only && spec.filled_rest) {
    rest_fg = style.text.with_alpha(0.88F);
  } else if (spec.accent_hover) {
    rest_fg = style.muted;
  }
  const Color target_fg = spec.accent_hover ? (style.on_accent ? style.text : th.accent) : style.text;
  const Color fg = lerp_color(rest_fg, target_fg, ht);
  const Color draw_fg = fg.with_alpha(fg.a * vis);

  if (spec.has_icon) {
    ctx.dl.icon(spec.icon, r.x + spec.icon_x_off, r.center_y(), spec.icon_size, draw_fg);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         r.x + spec.label_x_off,
                         r.y,
                         r.h,
                         label,
                         type::meta,
                         draw_fg,
                         FontStyle::medium);
  } else {
    const float lw = ctx.atlas.measure_text(label, type::meta, FontStyle::medium);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         r.x + (r.w - lw) * 0.5F,
                         r.y,
                         r.h,
                         label,
                         type::meta,
                         draw_fg,
                         FontStyle::medium);
  }

  if ((!spec.hover_only || blk_hovered) && on_click) {
    ctx.add_hit(r, std::move(on_click), CursorKind::pointer);
  }
}

void draw_iui_action_button(UiCtx& ctx,
                            const MarkdownStyle& style,
                            Rect r,
                            std::uint64_t act_key,
                            IconKind icon,
                            std::string_view label,
                            bool primary,
                            std::string_view tooltip_prefix,
                            std::string_view tooltip_payload,
                            std::function<void()> on_click) {
  const Theme& th = ctx.theme;
  const bool hov = ctx.is_hovered(r);
  const bool pressed = hov && ctx.mouse_down;
  const float ht = ctx.smooth(act_key, hov ? 1.0F : 0.0F, 22.0F);
  const float pt = ctx.smooth(act_key ^ 0x517CC1B727220A95ULL, pressed ? 1.0F : 0.0F, 28.0F);
  const Rect draw_r = pt > 0.01F ? r.inset(0.5F * pt, 0.5F * pt) : r;
  const float state_t = std::clamp(ht + 0.35F * pt, 0.0F, 1.0F);

  Color bg{};
  Color border{0.0F, 0.0F, 0.0F, 0.0F};
  float border_w = 0.0F;
  Color fg{};
  if (primary) {
    bg = lerp_color(th.accent, th.accent_hover, state_t);
    fg = th.on_accent;
  } else {
    const Color base_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.14F} : th.panel;
    const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.24F} : th.hover;
    bg = lerp_color(base_bg, hov_bg, state_t);
    border = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.22F} : lerp_color(th.line_soft, th.line, ht);
    border_w = 1.0F;
    fg = lerp_color(style.on_accent ? style.text : th.subtext, style.text, std::max(ht, pt));
  }

  ctx.dl.rect(draw_r, kRadiusSm, bg, border, border_w);
  ctx.dl.icon(icon, draw_r.x + 17.0F, draw_r.center_y(), 12.5F, fg);
  const float text_x = draw_r.x + 29.0F;
  const float max_txt_w = std::max(0.0F, draw_r.right() - 10.0F - text_x);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       text_x,
                       draw_r.y,
                       draw_r.h,
                       label,
                       type::label,
                       fg,
                       FontStyle::medium,
                       max_txt_w,
                       true);

  if (hov && !tooltip_payload.empty()) {
    const std::string raw =
        tooltip_prefix.empty() ? std::string{tooltip_payload} : std::format("{}{}", tooltip_prefix, tooltip_payload);
    ctx.set_tooltip(r, format_tooltip_text(raw));
  }
  ctx.add_hit(r, std::move(on_click), CursorKind::pointer);
}

void draw_table_filter_bar(UiCtx& ctx,
                           const LaidBlock& blk,
                           std::size_t bi,
                           float x,
                           float by,
                           const Rect& clip,
                           const PaintOptions& options) {
  if (blk.table_filter_rect.w <= 0.0F || blk.table_filter_rect.h <= 0.0F || options.filter_editor == nullptr) {
    return;
  }
  const Rect bar = blk.table_filter_rect.translated(x, by);
  if (bar.y + bar.h < clip.y - 4.0F || bar.y > clip.y + clip.h + 4.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const std::uint64_t eff_fid = effective_filter_focus_id(options);
  // Only bind the shared TextEditor to the table explicitly marked active so closing another table never wipes queries.
  const bool is_active_bar = options.active_filter_block.has_value() && *options.active_filter_block == bi;
  const bool focused = is_active_bar && (ctx.active_focus_id == eff_fid);
  const bool bar_hov = ctx.is_hovered(bar);

  const std::uint64_t bar_id = widget_id("md.tbl.filter", hash_block_key(options.doc_key, bi));
  const float focus_t = ctx.smooth(bar_id ^ 1ULL, focused ? 1.0F : 0.0F, 18.0F);
  const float hover_t = ctx.smooth(bar_id ^ 2ULL, bar_hov ? 1.0F : 0.0F, 18.0F);

  const Color bg = th.dark ? lerp_color(th.panel, th.hover, std::clamp(0.40F * hover_t + 0.30F * focus_t, 0.0F, 1.0F))
                           : th.fill(0.90F + 0.45F * hover_t + 0.25F * focus_t);
  const Color ring = th.accent.with_alpha((th.dark ? 0.42F : 0.34F) * focus_t);
  ctx.dl.rect(bar, kRadiusSm, bg, ring, focus_t > 0.01F ? 1.25F : 0.0F);

  ctx.dl.icon(IconKind::search, bar.x + 12.5F, bar.center_y(), 11.5F, lerp_color(th.muted, th.accent, focus_t));

  const BlockUiState* cur_st = options.get_block_state ? options.get_block_state(bi) : nullptr;
  const std::string_view saved_query = cur_st != nullptr ? std::string_view{cur_st->filter_query} : std::string_view{};
  const bool show_clear = is_active_bar ? !options.filter_editor->empty() : !saved_query.empty();

  const float count_w = blk.table_filter_count.empty()
                            ? 0.0F
                            : ctx.atlas.measure_text(blk.table_filter_count, type::meta, FontStyle::medium);
  const float clear_reserve = show_clear ? 22.0F : 6.0F;
  const float count_reserve = count_w > 0.0F ? (count_w + 8.0F) : 0.0F;
  const float right_reserve = clear_reserve + count_reserve;

  const Rect text_rect{bar.x + 23.0F, bar.y, std::max(24.0F, bar.w - 23.0F - right_reserve), bar.h};

  if (is_active_bar) {
    auto focus_fn =
        [on_active = options.on_active_filter_block_changed, on_focus = options.on_focus_filter, bi, eff_fid]() {
          if (on_active) {
            on_active(bi);
          }
          if (on_focus) {
            on_focus(eff_fid);
          }
        };
    ctx.add_hit(bar, focus_fn, CursorKind::ibeam);
    draw_text_box(ctx,
                  text_rect,
                  *options.filter_editor,
                  eff_fid,
                  "Filter rows…",
                  focused,
                  std::move(focus_fn),
                  type::label,
                  true);

    if (options.on_mutate_block) {
      const std::string_view cur_text = options.filter_editor->text();
      if (cur_st == nullptr || cur_st->filter_query != cur_text) {
        options.on_mutate_block(bi, [q = std::string{cur_text}](BlockUiState& st) {
          if (st.filter_query != q) {
            st.filter_query = q;
          }
        });
        ctx.request_frame(FrameDemand::active);
      }
    }
  } else {
    const std::string_view shown = saved_query.empty() ? std::string_view{"Filter rows…"} : saved_query;
    const Color text_col = saved_query.empty() ? th.muted : th.text;
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         text_rect.x + 2.0F,
                         text_rect.y,
                         text_rect.h,
                         shown,
                         type::label,
                         text_col,
                         FontStyle::regular,
                         text_rect.w - 4.0F,
                         true);
    ctx.add_hit(
        bar,
        [ed = options.filter_editor,
         on_active = options.on_active_filter_block_changed,
         on_focus = options.on_focus_filter,
         q = std::string{saved_query},
         bi,
         eff_fid]() {
          if (ed != nullptr) {
            ed->set_text(q, true);
          }
          if (on_active) {
            on_active(bi);
          }
          if (on_focus) {
            on_focus(eff_fid);
          }
        },
        CursorKind::ibeam);
  }

  if (count_w > 0.0F) {
    const float count_x = bar.right() - clear_reserve - count_w - 2.0F;
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         count_x,
                         bar.y,
                         bar.h,
                         blk.table_filter_count,
                         type::meta,
                         th.muted,
                         FontStyle::medium);
  }

  if (show_clear) {
    const Rect clear_btn{bar.right() - 20.0F, bar.center_y() - 8.5F, 17.0F, 17.0F};
    const bool clr_hov = ctx.is_hovered(clear_btn);
    const float clr_t = ctx.smooth(bar_id ^ 3ULL, clr_hov ? 1.0F : 0.0F, 22.0F);
    if (clr_t > 0.01F) {
      ctx.dl.rect(clear_btn, kRadiusXs, th.hover.with_alpha(clr_t));
    }
    ctx.dl.icon(IconKind::close,
                clear_btn.center_x(),
                clear_btn.center_y(),
                9.5F,
                lerp_color(th.muted, th.text, clr_t));
    if (clr_hov) {
      ctx.set_tooltip(clear_btn, "Clear filter");
    }
    ctx.add_hit(
        clear_btn,
        [ed = options.filter_editor,
         mutate = options.on_mutate_block,
         on_active = options.on_active_filter_block_changed,
         on_focus = options.on_focus_filter,
         is_active_bar,
         bi,
         eff_fid]() {
          if (is_active_bar && ed != nullptr) {
            ed->clear();
          }
          if (mutate) {
            mutate(bi, [](BlockUiState& st) { st.filter_query.clear(); });
          }
          if (is_active_bar) {
            if (on_active) {
              on_active(bi);
            }
            if (on_focus) {
              on_focus(eff_fid);
            }
          }
        },
        CursorKind::pointer);
  }
}

}  // namespace

float paint_markdown(UiCtx& ctx,
                     const DocLayout& layout,
                     const MarkdownStyle& style,
                     float x,
                     float y,
                     const PaintOptions& options) {
  if (layout.blocks.empty()) {
    return 0.0F;
  }

  const Rect clip = ctx.current_clip();
  const Theme& th = ctx.theme;
  const bool draw_sel = handle_markdown_selection(ctx, layout, x, y, options);

  for (std::size_t bi = 0U; bi < layout.blocks.size(); ++bi) {
    const auto& blk_ptr = layout.blocks[bi];
    const LaidBlock& blk = *blk_ptr;
    const float by = y + layout.block_y[bi];

    if (by + blk.height < clip.y - 4.0F || by > clip.y + clip.h + 4.0F) {
      continue;
    }

    const bool has_hscroll = blk.scroll_content_w > blk.scroll_viewport_w + 0.5F;
    const float max_scroll_x = has_hscroll ? (blk.scroll_content_w - blk.scroll_viewport_w) : 0.0F;
    float scroll_x = (has_hscroll && options.get_table_scroll_x)
                         ? std::clamp(options.get_table_scroll_x(bi), 0.0F, max_scroll_x)
                         : 0.0F;

    const Rect blk_screen_rect{x, by, blk.width, blk.height};
    const bool blk_hovered = ctx.is_hovered(blk_screen_rect);
    const std::uint64_t blk_salt = hash_block_key(options.doc_key, bi);

    if (has_hscroll && blk_hovered && options.set_table_scroll_x) {
      float h_delta = 0.0F;
      if (std::abs(ctx.wheel_dx) > 0.01F) {
        h_delta = ctx.wheel_dx * 48.0F;
      } else if (ctx.shift_down && std::abs(ctx.wheel_dy) > 0.01F) {
        h_delta = -ctx.wheel_dy * 48.0F;
        ctx.wheel_consumed = true;
      }
      if (std::abs(h_delta) > 0.01F) {
        const float next_sx = std::clamp(scroll_x + h_delta, 0.0F, max_scroll_x);
        if (std::abs(next_sx - scroll_x) > 0.01F) {
          options.set_table_scroll_x(bi, next_sx);
          scroll_x = next_sx;
          ctx.request_frame(FrameDemand::active);
        }
      }
    }

    // Paint-time micro-motion for <details> body reveal and ui:tabs active underline + body reveal.
    float body_reveal_y = 1e9F;
    float body_reveal_alpha = 1.0F;
    const std::uint64_t details_alpha_id = widget_id("md.details.alpha", blk_salt);
    const std::uint64_t tab_alpha_id = widget_id("md.tabs.alpha", blk_salt);
    bool is_details_open = false;
    bool has_details_toggle = false;
    for (const auto& act : blk.actions) {
      if (act.kind == LaidAction::Kind::toggle_details) {
        has_details_toggle = true;
        const float header_bottom = act.rect.bottom();
        is_details_open = blk.height > header_bottom + 4.0F;
        body_reveal_y = header_bottom;
        body_reveal_alpha = ctx.smooth(details_alpha_id, is_details_open ? 1.0F : 0.0F, 22.0F, true);
        break;
      }
    }
    const bool has_tabs = blk.active_tab_rect.w > 0.0F && blk.active_tab_rect.h > 0.0F;
    if (has_tabs && !has_details_toggle) {
      body_reveal_y = blk.active_tab_rect.bottom() + 2.0F;
      body_reveal_alpha = ctx.smooth(tab_alpha_id, 1.0F, 22.0F, true);
    }

    // Pre-decor hover backgrounds (group 0) so hover tints sit behind icons and text.
    for (std::size_t ai = 0U; ai < blk.actions.size(); ++ai) {
      const LaidAction& act = blk.actions[ai];
      if (act.scroll_group != 0U) {
        continue;
      }
      const Rect r = act.rect.translated(x, by);
      if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
        continue;
      }
      const std::uint64_t act_key = widget_id("md.act", blk_salt ^ (static_cast<std::uint64_t>(ai) * 2654435761ULL));
      if (act.kind == LaidAction::Kind::toggle_details) {
        const float ht = ctx.smooth(act_key, ctx.is_hovered(r) ? 1.0F : 0.0F, 22.0F);
        if (ht > 0.01F) {
          const Color hc = act.hover_fill.a > 0.005F ? act.hover_fill : th.fill(1.15F);
          ctx.dl.rect(r, kRadiusSm, hc.with_alpha(hc.a * ht));
        }
      } else if (act.kind == LaidAction::Kind::toggle_task_item) {
        const float ht = ctx.smooth(act_key, ctx.is_hovered(r) ? 1.0F : 0.0F, 22.0F);
        if (ht > 0.01F) {
          ctx.dl.rect(r, kRadiusSm, th.fill(1.35F * ht));
        }
      } else if (act.kind == LaidAction::Kind::sort_table_col) {
        const float ht = ctx.smooth(act_key, ctx.is_hovered(r) ? 1.0F : 0.0F, 22.0F);
        if (ht > 0.01F) {
          const Color hc = act.hover_fill.a > 0.005F ? act.hover_fill : th.fill(1.0F);
          ctx.dl.rect(r.inset(1.0F, 1.0F), kRadiusSm, hc.with_alpha(hc.a * ht));
        }
      } else if (act.kind == LaidAction::Kind::select_tab) {
        const bool is_active = (act.aux_index == blk.active_tab);
        const float ht = ctx.smooth(act_key, (!is_active && ctx.is_hovered(r)) ? 1.0F : 0.0F, 22.0F);
        if (ht > 0.01F) {
          const Color hc = act.hover_fill.a > 0.005F ? act.hover_fill : th.fill(1.0F);
          ctx.dl.rect(r.inset(1.0F, 2.0F), kRadiusSm, hc.with_alpha(hc.a * ht));
        }
      }
    }

    // Non-scrolled background decorations (group 0).
    const bool has_card_backdrop = !blk.decor.empty() && is_card_backdrop_decor(blk, blk.decor[0]);
    const Rect card_backdrop_local = has_card_backdrop ? blk.decor[0].rect : Rect{};
    for (std::size_t di = 0U; di < blk.decor.size(); ++di) {
      const auto& d = blk.decor[di];
      if (d.scroll_group != 0U) {
        continue;
      }
      if (has_tabs && is_static_tab_underline(blk, d)) {
        continue;
      }
      const Rect r = d.rect.translated(x, by);
      if (r.y + r.h >= clip.y - 4.0F && r.y <= clip.y + clip.h + 4.0F) {
        const float local_alpha = (body_reveal_alpha < 0.995F && d.rect.y >= body_reveal_y) ? body_reveal_alpha : 1.0F;
        if (local_alpha > 0.002F) {
          const ScopedOpacity op{ctx.dl, local_alpha};
          draw_decor(ctx, d, x, by, layout.block_plain_offset[bi], options.reveal);
        }
      }
      // Paint chart hover bands directly above the card backdrop so bars, lines, arcs, and swatches stay above them.
      if (di == 0U && has_card_backdrop) {
        for (std::size_t ai = 0U; ai < blk.actions.size(); ++ai) {
          const LaidAction& act = blk.actions[ai];
          if (act.scroll_group != 0U || act.kind != LaidAction::Kind::hover_tooltip ||
              !card_backdrop_local.contains(act.rect.center_x(), act.rect.center_y())) {
            continue;
          }
          const Rect ar = act.rect.translated(x, by);
          if (ar.y + ar.h < clip.y - 4.0F || ar.y > clip.y + clip.h + 4.0F) {
            continue;
          }
          const std::uint64_t act_key =
              widget_id("md.act", blk_salt ^ (static_cast<std::uint64_t>(ai) * 2654435761ULL));
          const float ht = ctx.smooth(act_key, ctx.is_hovered(ar) ? 1.0F : 0.0F, 22.0F);
          if (ht > 0.01F) {
            const Color hc = act.hover_fill.a > 0.005F ? act.hover_fill : th.fill(1.0F);
            ctx.dl.rect(ar, kRadiusSm, hc.with_alpha(hc.a * ht));
          }
        }
      }
    }

    // Post-decor, pre-run hover tints (code-block file-path header pills and multi-tile sparkline zones).
    for (std::size_t ai = 0U; ai < blk.actions.size(); ++ai) {
      const LaidAction& act = blk.actions[ai];
      if (act.scroll_group != 0U) {
        continue;
      }
      const Rect ar = act.rect.translated(x, by);
      if (ar.y + ar.h < clip.y - 4.0F || ar.y > clip.y + clip.h + 4.0F) {
        continue;
      }
      const std::uint64_t act_key = widget_id("md.act", blk_salt ^ (static_cast<std::uint64_t>(ai) * 2654435761ULL));
      if (act.kind == LaidAction::Kind::hover_tooltip) {
        if (has_card_backdrop && card_backdrop_local.contains(act.rect.center_x(), act.rect.center_y())) {
          continue;
        }
        const float ht = ctx.smooth(act_key, ctx.is_hovered(ar) ? 1.0F : 0.0F, 22.0F);
        if (ht > 0.01F) {
          const Color hc = (act.hover_fill.a > 0.005F && act.hover_fill.a <= 0.16F) ? act.hover_fill : th.fill(1.15F);
          ctx.dl.rect(ar, kRadiusSm, hc.with_alpha(hc.a * ht));
        }
      } else if (act.kind == LaidAction::Kind::iui_open_file && !act.is_button && act.hover_fill.a > 0.005F) {
        const float ht = ctx.smooth(act_key, ctx.is_hovered(ar) ? 1.0F : 0.0F, 22.0F);
        if (ht > 0.01F) {
          ctx.dl.rect(ar, kRadiusSm, th.fill(1.30F * ht));
        }
      }
    }

    // Spring-gliding underline for `ui:tabs` active tab header.
    if (has_tabs) {
      const float target_x = blk.active_tab_rect.x + 2.0F;
      const float target_w = std::max(8.0F, blk.active_tab_rect.w - 4.0F);
      const std::uint64_t ul_x_id = widget_id("md.tabs.ul.x", blk_salt);
      const std::uint64_t ul_w_id = widget_id("md.tabs.ul.w", blk_salt);
      const float anim_w = std::max(8.0F, ctx.spring_px(ul_w_id, target_w, kSpringSnappy, true));
      const float anim_x =
          std::clamp(ctx.spring_px(ul_x_id, target_x, kSpringSnappy, true), 0.0F, std::max(0.0F, blk.width - anim_w));
      const Rect ul_rect{x + anim_x, by + blk.active_tab_rect.bottom() - 1.5F, anim_w, 2.0F};
      if (ul_rect.y + ul_rect.h >= clip.y - 4.0F && ul_rect.y <= clip.y + clip.h + 4.0F) {
        ctx.dl.rect(ul_rect, 1.0F, style.on_accent ? style.text : style.accent);
      }
    }

    // Horizontally scrolled interior (scroll_group == 1).
    const Rect inner_clip = has_hscroll ? block_hscroll_clip(blk, x, by) : Rect{};
    if (has_hscroll) {
      ctx.push_clip(inner_clip);
      for (std::size_t ai = 0U; ai < blk.actions.size(); ++ai) {
        const LaidAction& act = blk.actions[ai];
        if (act.scroll_group != 1U || act.kind != LaidAction::Kind::sort_table_col) {
          continue;
        }
        const Rect ar = act.rect.translated(x - scroll_x, by);
        if (ar.y + ar.h < clip.y - 4.0F || ar.y > clip.y + clip.h + 4.0F) {
          continue;
        }
        const std::uint64_t act_key = widget_id("md.act", blk_salt ^ (static_cast<std::uint64_t>(ai) * 2654435761ULL));
        const float ht = ctx.smooth(act_key, ctx.is_hovered(ar) ? 1.0F : 0.0F, 22.0F);
        if (ht > 0.01F) {
          const Color hc = act.hover_fill.a > 0.005F ? act.hover_fill : th.fill(1.0F);
          ctx.dl.rect(ar.inset(1.0F, 1.0F), kRadiusSm, hc.with_alpha(hc.a * ht));
        }
      }
      for (const auto& d : blk.decor) {
        if (d.scroll_group != 1U) {
          continue;
        }
        const Rect r = d.rect.translated(x - scroll_x, by);
        if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
          continue;
        }
        const float local_alpha = (body_reveal_alpha < 0.995F && d.rect.y >= body_reveal_y) ? body_reveal_alpha : 1.0F;
        if (local_alpha <= 0.002F) {
          continue;
        }
        const ScopedOpacity op{ctx.dl, local_alpha};
        draw_decor(ctx, d, x - scroll_x, by, layout.block_plain_offset[bi], options.reveal);
      }
      paint_block_runs_layer(ctx,
                             blk,
                             x - scroll_x,
                             by,
                             clip,
                             ctx.current_clip(),
                             1U,
                             layout.block_plain_offset[bi],
                             style,
                             options,
                             draw_sel,
                             body_reveal_y,
                             body_reveal_alpha);
      ctx.pop_clip();

      const float top_in = std::max(0.0F, blk.scroll_clip_top);
      const Color fade_base = style.canvas_bg.a > 0.01F ? style.canvas_bg : th.bg;
      if (scroll_x > 1.0F) {
        const float fh = std::max(0.0F, blk.height - top_in);
        const Rect left_edge{x, by + top_in, 18.0F, fh};
        ctx.dl.rect_gradient_h(left_edge, 0.0F, fade_base.with_alpha(0.92F), fade_base.with_alpha(0.0F));
        if (options.set_table_scroll_x) {
          const float nudge = std::max(48.0F, blk.scroll_viewport_w * 0.45F);
          const float target_sx = std::max(0.0F, scroll_x - nudge);
          ctx.add_hit(
              left_edge,
              [set_fn = options.set_table_scroll_x, bi, target_sx]() { set_fn(bi, target_sx); },
              CursorKind::pointer);
        }
      }
      if (scroll_x < max_scroll_x - 1.0F) {
        const float fh = std::max(0.0F, blk.height - top_in);
        const Rect right_edge{x + blk.scroll_viewport_w - 18.0F, by + top_in, 18.0F, fh};
        ctx.dl.rect_gradient_h(right_edge, 0.0F, fade_base.with_alpha(0.0F), fade_base.with_alpha(0.92F));
        if (options.set_table_scroll_x) {
          const float nudge = std::max(48.0F, blk.scroll_viewport_w * 0.45F);
          const float target_sx = std::min(max_scroll_x, scroll_x + nudge);
          ctx.add_hit(
              right_edge,
              [set_fn = options.set_table_scroll_x, bi, target_sx]() { set_fn(bi, target_sx); },
              CursorKind::pointer);
        }
      }
    }

    // Standard runs (scroll_group == 0).
    paint_block_runs_layer(ctx,
                           blk,
                           x,
                           by,
                           clip,
                           clip,
                           0U,
                           layout.block_plain_offset[bi],
                           style,
                           options,
                           draw_sel,
                           body_reveal_y,
                           body_reveal_alpha);

    if (blk.table_filter_rect.w > 0.0F && blk.table_filter_rect.h > 0.0F) {
      draw_table_filter_bar(ctx, blk, bi, x, by, clip, options);
    }

    // Streaming unclosed code block pulse indicator beside the language label.
    if (blk.is_streaming_code && !blk.runs.empty()) {
      ctx.request_frame(FrameDemand::ambient);
      const float pulse = 0.42F + 0.58F * std::abs(std::sin(ctx.time_sec * 4.0F));
      const float dot_x = x + blk.runs[0].box.x + blk.runs[0].box.w + 10.0F;
      const float dot_y = by + blk.runs[0].box.center_y();
      ctx.dl.circle(dot_x, dot_y, 3.0F, th.accent.with_alpha(pulse));
    }

    // Interactive actions (ghost controls, buttons, disclosures, tabs, tooltips, links).
    const float blk_vis_t = ctx.smooth(widget_id("md.blk.vis", options.doc_key ^ bi), blk_hovered ? 1.0F : 0.0F, 18.0F);
    for (std::size_t ai = 0U; ai < blk.actions.size(); ++ai) {
      const LaidAction& act = blk.actions[ai];
      const bool clip_to_hscroll = (act.scroll_group == 1U && has_hscroll);
      const float ax = act.scroll_group == 1U ? (x - scroll_x) : x;
      const Rect r = act.rect.translated(ax, by);
      if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
        continue;
      }

      if (clip_to_hscroll) {
        ctx.push_clip(inner_clip);
      }

      const std::uint64_t act_key = widget_id("md.act", blk_salt ^ (static_cast<std::uint64_t>(ai) * 2654435761ULL));
      switch (act.kind) {
        case LaidAction::Kind::copy_code: {
          draw_ghost_pill(ctx,
                          style,
                          r,
                          act_key,
                          act.label,
                          GhostPillSpec{.hover_only = act.hover_only, .has_icon = true, .icon = IconKind::copy},
                          blk_hovered,
                          blk_vis_t,
                          make_copy_handler(blk_ptr, ai, ctx.on_copy_text, ctx.on_show_toast, "Copied code"));
          break;
        }
        case LaidAction::Kind::copy_table_md: {
          draw_ghost_pill(
              ctx,
              style,
              r,
              act_key,
              act.label,
              GhostPillSpec{.hover_only = true, .has_icon = true, .icon = IconKind::copy},
              blk_hovered,
              blk_vis_t,
              make_copy_handler(blk_ptr, ai, ctx.on_copy_text, ctx.on_show_toast, "Copied table as Markdown"));
          break;
        }
        case LaidAction::Kind::toggle_code_collapse: {
          const bool hov = ctx.is_hovered(r);
          const float ht = ctx.smooth(act_key, hov ? 1.0F : 0.0F, 20.0F);
          const bool is_footer = (r.h >= 28.0F);
          if (is_footer) {
            if (ht > 0.01F) {
              const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.10F} : th.hover;
              ctx.dl.rect_radii(r, 0.0F, 0.0F, 8.0F, 8.0F, hov_bg.with_alpha(hov_bg.a * ht));
            }
          } else if (ht > 0.01F) {
            const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.16F} : th.hover;
            ctx.dl.rect(r, kRadiusSm, hov_bg.with_alpha(hov_bg.a * ht));
          }
          const float lw = ctx.atlas.measure_text(act.label, type::meta, FontStyle::medium);
          const Color fg = lerp_color(style.muted.with_alpha(0.78F), style.on_accent ? style.text : th.accent, ht);
          if (is_footer) {
            const float total_w = lw + 16.0F;
            const float sx = r.center_x() - total_w * 0.5F;
            ctx.dl.icon(IconKind::chevron_down, sx + 5.0F, r.center_y(), 10.0F, fg);
            draw_text_centered_y(ctx.dl, ctx.atlas, sx + 14.0F, r.y, r.h, act.label, type::meta, fg, FontStyle::medium);
          } else {
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 r.center_x() - lw * 0.5F,
                                 r.y,
                                 r.h,
                                 act.label,
                                 type::meta,
                                 fg,
                                 FontStyle::medium);
          }
          if (can_toggle_block_expanded(options)) {
            ctx.add_hit(r, make_expand_toggle_handler(options, bi), CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::open_url: {
          auto on_open = [blk_ptr, ai, open_fn = ctx.on_open_url]() {
            if (ai < blk_ptr->actions.size() && open_fn && is_safe_open_url(blk_ptr->actions[ai].payload)) {
              open_fn(blk_ptr->actions[ai].payload);
            }
          };
          if (act.is_button) {
            draw_iui_action_button(ctx,
                                   style,
                                   r,
                                   act_key,
                                   IconKind::external_link,
                                   act.label,
                                   act.primary,
                                   {},
                                   act.payload,
                                   std::move(on_open));
          } else {
            ctx.add_hit(r, std::move(on_open), CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::jump_footnote: {
          if (ctx.is_hovered(r) && !act.label.empty()) {
            ctx.set_tooltip(r, format_tooltip_text(act.label));
          }
          if (options.on_jump_footnote) {
            ctx.add_hit(
                r,
                [blk_ptr, ai, cb = options.on_jump_footnote]() {
                  if (ai < blk_ptr->actions.size()) {
                    cb(blk_ptr->actions[ai].payload);
                  }
                },
                CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::copy_math: {
          draw_ghost_pill(ctx,
                          style,
                          r,
                          act_key,
                          act.label,
                          GhostPillSpec{.hover_only = true,
                                        .has_icon = false,
                                        .radius = 5.0F,
                                        .smooth_speed = 22.0F,
                                        .accent_hover = true},
                          blk_hovered,
                          blk_vis_t,
                          make_copy_handler(blk_ptr, ai, ctx.on_copy_text, ctx.on_show_toast, "Copied TeX"));
          break;
        }
        case LaidAction::Kind::toggle_mermaid_source:
        case LaidAction::Kind::toggle_iui_source: {
          if (can_toggle_block_expanded(options)) {
            draw_ghost_pill(ctx,
                            style,
                            r,
                            act_key,
                            act.label,
                            GhostPillSpec{.hover_only = act.hover_only, .has_icon = false},
                            blk_hovered,
                            blk_vis_t,
                            make_expand_toggle_handler(options, bi));
          }
          break;
        }
        case LaidAction::Kind::toggle_details: {
          if (can_toggle_block_expanded(options)) {
            ctx.add_hit(
                r,
                [toggle_fn = make_expand_toggle_handler(options, bi),
                 motion = ctx.motion,
                 details_alpha_id,
                 was_open = is_details_open]() {
                  if (motion != nullptr && !motion->reduced() && was_open) {
                    motion->snap_smooth(details_alpha_id, 0.0F);
                  }
                  toggle_fn();
                },
                CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::toggle_task_item: {
          if (options.on_mutate_block && act.aux_index < 64U) {
            const std::uint64_t bit = 1ULL << act.aux_index;
            ctx.add_hit(
                r,
                [mutate = options.on_mutate_block, bi, bit]() {
                  mutate(bi, [bit](BlockUiState& st) { st.task_toggle_mask ^= bit; });
                },
                CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::sort_table_col: {
          if (options.on_mutate_block) {
            const auto col_idx = static_cast<std::int16_t>(act.aux_index);
            ctx.add_hit(
                r,
                [mutate = options.on_mutate_block, bi, col_idx]() {
                  mutate(bi, [col_idx](BlockUiState& st) {
                    if (st.sort_col != col_idx || st.sort_dir == 0) {
                      st.sort_col = col_idx;
                      st.sort_dir = 1;
                    } else if (st.sort_dir > 0) {
                      st.sort_dir = -1;
                    } else {
                      st.sort_col = -1;
                      st.sort_dir = 0;
                    }
                  });
                },
                CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::toggle_table_filter: {
          if (!options.on_mutate_block) {
            break;
          }
          const std::uint64_t eff_fid = effective_filter_focus_id(options);
          const bool was_active_bar = options.active_filter_block.has_value() && *options.active_filter_block == bi;
          draw_ghost_pill(ctx,
                          style,
                          r,
                          act_key,
                          act.label,
                          GhostPillSpec{.hover_only = act.hover_only,
                                        .has_icon = true,
                                        .icon = IconKind::filter,
                                        .icon_size = 11.0F,
                                        .icon_x_off = 11.0F,
                                        .label_x_off = 20.0F,
                                        .filled_rest = true},
                          blk_hovered,
                          blk_vis_t,
                          [mutate = options.on_mutate_block,
                           ed = options.filter_editor,
                           on_active = options.on_active_filter_block_changed,
                           on_focus = options.on_focus_filter,
                           bi,
                           eff_fid,
                           was_active_bar]() {
                            mutate(bi, [ed, on_active, on_focus, bi, eff_fid, was_active_bar](BlockUiState& st) {
                              st.filter_open = !st.filter_open;
                              if (st.filter_open) {
                                if (ed != nullptr) {
                                  ed->set_text(st.filter_query, true);
                                }
                                if (on_active) {
                                  on_active(bi);
                                }
                                if (on_focus) {
                                  on_focus(eff_fid);
                                }
                              } else {
                                st.filter_query.clear();
                                if (was_active_bar) {
                                  if (ed != nullptr) {
                                    ed->clear();
                                  }
                                  if (on_active) {
                                    on_active(std::nullopt);
                                  }
                                }
                              }
                            });
                          });
          break;
        }
        case LaidAction::Kind::select_tab: {
          if (options.on_mutate_block) {
            const auto next_tab = static_cast<std::uint16_t>(act.aux_index);
            const bool switching = (next_tab != blk.active_tab);
            ctx.add_hit(
                r,
                [mutate = options.on_mutate_block, motion = ctx.motion, tab_alpha_id, bi, next_tab, switching]() {
                  if (switching && motion != nullptr && !motion->reduced()) {
                    motion->snap_smooth(tab_alpha_id, 0.18F);
                  }
                  mutate(bi, [next_tab](BlockUiState& st) { st.active_tab = next_tab; });
                },
                CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::hover_tooltip: {
          const std::string& tip_text = !act.payload.empty() ? act.payload : act.label;
          if (ctx.is_hovered(r) && !tip_text.empty()) {
            ctx.set_tooltip(r, format_tooltip_text(tip_text));
          }
          break;
        }
        case LaidAction::Kind::iui_send_prompt: {
          const bool can_send = options.allow_send_actions && static_cast<bool>(options.on_send_prompt);
          const IconKind btn_icon =
              can_send ? IconKind::send : (options.on_prefill_prompt ? IconKind::edit : IconKind::copy);
          const std::string_view tip_prefix =
              can_send ? "Send: " : (options.on_prefill_prompt ? "Prefill composer: " : "Copy prompt: ");
          draw_iui_action_button(ctx,
                                 style,
                                 r,
                                 act_key,
                                 btn_icon,
                                 act.label,
                                 act.primary,
                                 tip_prefix,
                                 act.payload,
                                 [blk_ptr,
                                  ai,
                                  allow_send = options.allow_send_actions,
                                  send_fn = options.on_send_prompt,
                                  prefill_fn = options.on_prefill_prompt,
                                  copy_fn = ctx.on_copy_text,
                                  toast_fn = ctx.on_show_toast]() {
                                   if (ai >= blk_ptr->actions.size()) {
                                     return;
                                   }
                                   const std::string& payload = blk_ptr->actions[ai].payload;
                                   if (allow_send && send_fn) {
                                     send_fn(payload);
                                   } else if (prefill_fn) {
                                     prefill_fn(payload);
                                   } else if (copy_fn) {
                                     copy_fn(payload);
                                     if (toast_fn) {
                                       toast_fn("Copied prompt");
                                     }
                                   }
                                 });
          break;
        }
        case LaidAction::Kind::iui_prefill_prompt: {
          draw_iui_action_button(ctx,
                                 style,
                                 r,
                                 act_key,
                                 IconKind::edit,
                                 act.label,
                                 act.primary,
                                 "Prefill composer: ",
                                 act.payload,
                                 [blk_ptr,
                                  ai,
                                  prefill_fn = options.on_prefill_prompt,
                                  copy_fn = ctx.on_copy_text,
                                  toast_fn = ctx.on_show_toast]() {
                                   if (ai >= blk_ptr->actions.size()) {
                                     return;
                                   }
                                   const std::string& payload = blk_ptr->actions[ai].payload;
                                   if (prefill_fn) {
                                     prefill_fn(payload);
                                   } else if (copy_fn) {
                                     copy_fn(payload);
                                     if (toast_fn) {
                                       toast_fn("Copied prompt");
                                     }
                                   }
                                 });
          break;
        }
        case LaidAction::Kind::iui_open_file: {
          auto on_click = [blk_ptr,
                           ai,
                           open_file_fn = options.on_open_file,
                           copy_fn = ctx.on_copy_text,
                           toast_fn = ctx.on_show_toast]() {
            if (ai >= blk_ptr->actions.size()) {
              return;
            }
            const std::string& payload = blk_ptr->actions[ai].payload;
            if (!is_workspace_relative_file_link(payload)) {
              return;
            }
            if (open_file_fn) {
              open_file_fn(payload);
            } else if (copy_fn) {
              copy_fn(payload);
              if (toast_fn) {
                toast_fn("Copied path");
              }
            }
          };
          if (act.is_button) {
            draw_iui_action_button(ctx,
                                   style,
                                   r,
                                   act_key,
                                   IconKind::file_code,
                                   act.label,
                                   act.primary,
                                   "Open in Workspace: ",
                                   act.payload,
                                   std::move(on_click));
          } else {
            if (ctx.is_hovered(r) && !act.payload.empty()) {
              ctx.set_tooltip(r, std::format("Open in Workspace: {}", act.payload));
            }
            ctx.add_hit(r, std::move(on_click), CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::iui_copy_text: {
          draw_iui_action_button(ctx,
                                 style,
                                 r,
                                 act_key,
                                 IconKind::copy,
                                 act.label,
                                 act.primary,
                                 "Copy: ",
                                 act.payload,
                                 make_copy_handler(blk_ptr, ai, ctx.on_copy_text, ctx.on_show_toast, "Copied"));
          break;
        }
      }

      if (clip_to_hscroll) {
        ctx.pop_clip();
      }
    }
  }

  return layout.height;
}

MarkdownMetrics measure_markdown_box(FontAtlas& atlas,
                                     BlockLayoutCache& layout_cache,
                                     const Document& doc,
                                     const MarkdownStyle& style,
                                     float max_width,
                                     const LayoutOptions& options) {
  if (doc.blocks.empty()) {
    return MarkdownMetrics{};
  }
  FontAtlasMeasurer measurer{atlas};
  const DocLayout laid = layout_markdown(doc, style, max_width, measurer, layout_cache, options);
  return MarkdownMetrics{.width = laid.width, .height = laid.height};
}

float measure_markdown(FontAtlas& atlas,
                       MarkdownCache& cache,
                       std::string_view markdown,
                       const MarkdownStyle& style,
                       float max_width,
                       const LayoutOptions& layout_options) {
  return measure_markdown_box(atlas,
                              cache.layout_cache(),
                              cache.get_or_parse(markdown),
                              style,
                              max_width,
                              layout_options)
      .height;
}

float render_markdown(UiCtx& ctx,
                      BlockLayoutCache& layout_cache,
                      const Document& doc,
                      const MarkdownStyle& style,
                      float x,
                      float y,
                      float max_width,
                      const PaintOptions& paint_options,
                      const LayoutOptions& layout_options) {
  if (doc.blocks.empty()) {
    return 0.0F;
  }
  FontAtlasMeasurer measurer{ctx.atlas};
  const DocLayout laid = layout_markdown(doc, style, max_width, measurer, layout_cache, layout_options);
  return paint_markdown(ctx, laid, style, x, y, paint_options);
}

float render_markdown(UiCtx& ctx,
                      MarkdownCache& cache,
                      std::string_view markdown,
                      const MarkdownStyle& style,
                      float x,
                      float y,
                      float max_width,
                      const PaintOptions& paint_options,
                      const LayoutOptions& layout_options) {
  return render_markdown(ctx,
                         cache.layout_cache(),
                         cache.get_or_parse(markdown),
                         style,
                         x,
                         y,
                         max_width,
                         paint_options,
                         layout_options);
}

float render_interactive_markdown(UiCtx& ctx,
                                  MarkdownCache& cache,
                                  std::string_view markdown,
                                  const MarkdownStyle& style,
                                  float x,
                                  float y,
                                  float max_width,
                                  std::uint64_t doc_key,
                                  DocInteractionState& state,
                                  ScrollState* scroll_state,
                                  float doc_content_y,
                                  const InteractiveHooks& hooks) {
  state.bind(doc_key);
  const Document& doc = cache.get_or_parse(markdown);
  if (doc.blocks.empty()) {
    return 0.0F;
  }
  FontAtlasMeasurer measurer{ctx.atlas};
  const DocLayout laid = layout_markdown(doc, style, max_width, measurer, cache.layout_cache(), state.layout_options());

  std::function<void(std::string_view)> on_jump;
  if (scroll_state != nullptr && !laid.footnote_targets.empty()) {
    on_jump = [scroll_state, doc_content_y, targets = laid.footnote_targets](std::string_view label) {
      const auto it = std::ranges::find(targets, label, &FootnoteTarget::label);
      if (it != targets.end()) {
        scroll_state->scroll_to(doc_content_y + it->y - 24.0F, false);
      }
    };
  }

  PaintOptions opts = state.paint_options(doc_key, std::move(on_jump));
  opts.on_send_prompt = hooks.on_send_prompt;
  opts.on_prefill_prompt = hooks.on_prefill_prompt;
  opts.on_open_file = hooks.on_open_file;
  opts.on_focus_filter = hooks.on_focus_filter;
  opts.allow_send_actions = hooks.allow_send_actions;
  return paint_markdown(ctx, laid, style, x, y, opts);
}

}  // namespace orangutan::vkui::md
