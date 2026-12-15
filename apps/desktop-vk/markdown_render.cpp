#include "markdown_render.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "text_shaping.hpp"

namespace orangutan::vkui::md {
namespace {

[[nodiscard]] std::uint64_t fnv1a_salted(std::string_view input) noexcept {
  std::uint64_t hash = 0x9E3779B97F4A7C15ULL ^ 14695981039346656037ULL;
  for (std::size_t i = input.size(); i > 0; --i) {
    hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(input[i - 1U]));
    hash *= 1099511628211ULL;
  }
  return hash;
}

[[nodiscard]] BlockLayoutCache& fallback_layout_cache() {
  static BlockLayoutCache cache{2048U};
  return cache;
}

void draw_decor(UiCtx& ctx,
                const LaidDecor& d,
                float ox,
                float oy,
                const MarkdownStyle& style,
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
    case LaidDecor::Kind::code_fade: {
      // Soft 3-step gradient veil over bottom of collapsed code block
      const float step_h = r.h / 3.0F;
      ctx.dl.rect(Rect{r.x, r.y, r.w, step_h}, 0.0F, fill.with_alpha(0.35F));
      ctx.dl.rect(Rect{r.x, r.y + step_h, r.w, step_h}, 0.0F, fill.with_alpha(0.72F));
      ctx.dl.rect(Rect{r.x, r.y + step_h * 2.0F, r.w, step_h + 1.0F}, 0.0F, fill.with_alpha(0.96F));
      break;
    }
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
  }
  static_cast<void>(style);
}

void draw_math_glyphs(UiCtx& ctx,
                      const LaidBlock& blk,
                      float ox,
                      float oy,
                      const Rect& clip,
                      std::uint8_t scroll_group,
                      std::uint32_t doc_plain_offset,
                      std::uint64_t doc_key,
                      const PaintReveal& reveal) {
  const std::size_t n = blk.math_glyphs.size();
  std::size_t i = 0U;
  while (i < n) {
    const LaidMathGlyph& first = blk.math_glyphs[i];
    if (first.scroll_group != scroll_group) {
      ++i;
      continue;
    }

    // Group contiguous math glyphs belonging to the same formula span so inline math reveals smoothly left-to-right.
    std::size_t group_end = i + 1U;
    while (group_end < n && blk.math_glyphs[group_end].scroll_group == scroll_group &&
           blk.math_glyphs[group_end].plain_begin == first.plain_begin &&
           blk.math_glyphs[group_end].plain_end == first.plain_end) {
      ++group_end;
    }

    const std::uint32_t p0 = doc_plain_offset + first.plain_begin;
    const std::uint32_t p1 = doc_plain_offset + first.plain_end;
    const bool group_unsettled =
        (reveal.tracker != nullptr) && (first.plain_end > first.plain_begin) &&
        reveal.tracker->has_unsettled_in_range(p0, p1, reveal.now_sec, reveal.style);
    const std::size_t group_count = group_end - i;
    const std::uint32_t span = std::max<std::uint32_t>(1U, p1 - p0);

    for (std::size_t k = 0U; k < group_count; ++k) {
      const LaidMathGlyph& mg = blk.math_glyphs[i + k];
      const float by = oy + mg.baseline_y;
      if (by + mg.pt * 1.5F < clip.y - 8.0F || by - mg.pt * 2.5F > clip.y + clip.h + 8.0F) {
        continue;
      }
      if (!group_unsettled) {
        ctx.atlas.draw_math_glyph(ctx.dl, mg.glyph_id, ox + mg.x, by, mg.pt, mg.color);
        continue;
      }
      const std::uint32_t doc_byte = p0 + static_cast<std::uint32_t>((k * static_cast<std::size_t>(span)) / group_count);
      const GlyphRevealSample sample = reveal.tracker->sample(doc_byte, reveal.now_sec, reveal.style);
      ctx.atlas.draw_math_glyph_reveal(
          ctx.dl, mg.glyph_id, ox + mg.x, by, mg.pt, mg.color, doc_key, doc_byte, reveal.style, sample);
    }

    i = group_end;
  }
}

[[nodiscard]] float run_leading_reveal_alpha(const LaidRun& run,
                                             std::uint32_t doc_plain_offset,
                                             const PaintReveal& reveal) noexcept {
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
  const float rx =
      ox + run.box.x + (run.role == RunRole::inline_code ? 3.5F : (run.role == RunRole::footnote_ref ? 2.0F : 0.0F));
  const float baseline = oy + run.baseline;

  const bool eligible = (reveal.tracker != nullptr) && (run.plain_end > run.plain_begin) &&
                        (run.selectable || run.role == RunRole::math_text);
  if (!eligible) {
    ctx.atlas.draw_text_baseline(ctx.dl, rx, baseline, run.text, run.pt, color, run.font);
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
  ctx.atlas.draw_text_baseline_reveal(ctx.dl, rx, baseline, run.text, run.pt, color, run.font, tr);
}

[[nodiscard]] float run_text_pad_x(RunRole role) noexcept {
  if (role == RunRole::inline_code) {
    return 3.5F;
  }
  if (role == RunRole::footnote_ref) {
    return 2.0F;
  }
  return 0.0F;
}

[[nodiscard]] std::uint32_t hit_test_doc(const DocLayout& layout,
                                         FontAtlas& atlas,
                                         float origin_x,
                                         float origin_y,
                                         float mx,
                                         float my,
                                         const PaintOptions& options) {
  if (layout.blocks.empty() || my < origin_y) {
    return 0U;
  }
  if (my >= origin_y + layout.height) {
    return layout.total_plain_bytes;
  }

  std::size_t best_bi = 0U;
  for (std::size_t bi = 0U; bi < layout.blocks.size(); ++bi) {
    const float by = origin_y + layout.block_y[bi];
    const float bh = layout.blocks[bi]->height;
    if (my < by) {
      return layout.block_plain_offset[bi];
    }
    best_bi = bi;
    if (my <= by + bh) {
      break;
    }
  }

  const LaidBlock& blk = *layout.blocks[best_bi];
  const float by = origin_y + layout.block_y[best_bi];
  const std::uint32_t doc_off = layout.block_plain_offset[best_bi];
  const bool has_hscroll = blk.scroll_content_w > blk.scroll_viewport_w + 0.5F;
  const float max_sx = has_hscroll ? (blk.scroll_content_w - blk.scroll_viewport_w) : 0.0F;
  const float sx = (has_hscroll && options.get_table_scroll_x)
                       ? std::clamp(options.get_table_scroll_x(best_bi), 0.0F, max_sx)
                       : 0.0F;

  // Find selectable run on the nearest visual line to `my`, then resolve X.
  float best_dy = 1e9F;
  const LaidRun* best_run = nullptr;
  float best_dx = 1e9F;
  for (const auto& run : blk.runs) {
    if (!run.selectable || run.plain_end <= run.plain_begin) {
      continue;
    }
    const float rx = (run.scroll_group == 1U ? (origin_x - sx) : origin_x) + run.box.x;
    const float ry0 = by + run.box.y;
    const float ry1 = ry0 + run.box.h;
    const float dy = (my < ry0) ? (ry0 - my) : ((my > ry1) ? (my - ry1) : 0.0F);
    const float dx = (mx < rx) ? (rx - mx) : ((mx > rx + run.box.w) ? (mx - (rx + run.box.w)) : 0.0F);
    if (dy + 0.5F < best_dy || (std::abs(dy - best_dy) <= 2.5F && dx < best_dx)) {
      best_dy = dy;
      best_dx = dx;
      best_run = &run;
    }
  }
  if (best_run == nullptr) {
    return doc_off;
  }

  const float rx = (best_run->scroll_group == 1U ? (origin_x - sx) : origin_x) + best_run->box.x;
  if (best_run->role == RunRole::math_anchor || best_run->role == RunRole::diagram_anchor) {
    const float mid = rx + best_run->box.w * 0.5F;
    return doc_off + (mx < mid ? best_run->plain_begin : best_run->plain_end);
  }
  const float text_x = rx + run_text_pad_x(best_run->role);
  if (mx <= text_x) {
    return doc_off + best_run->plain_begin;
  }
  const std::size_t local = atlas.hit_test_x(best_run->text, best_run->pt, best_run->font, mx - text_x);
  const std::uint32_t clamped =
      static_cast<std::uint32_t>(std::min<std::size_t>(local, best_run->plain_end - best_run->plain_begin));
  return doc_off + best_run->plain_begin + clamped;
}

void draw_run_selection_highlight(UiCtx& ctx,
                                  const LaidRun& run,
                                  float ox,
                                  float oy,
                                  std::uint32_t doc_off,
                                  const TextSelection& sel,
                                  const MarkdownStyle& style) {
  if (!run.selectable || run.plain_end <= run.plain_begin || !sel.has_selection()) {
    return;
  }
  const std::uint32_t r0 = doc_off + run.plain_begin;
  const std::uint32_t r1 = doc_off + run.plain_end;
  const std::uint32_t s0 = std::max(r0, sel.start());
  const std::uint32_t s1 = std::min(r1, sel.end());
  if (s0 >= s1) {
    return;
  }
  float x0 = 0.0F;
  float x1 = 0.0F;
  if (run.role == RunRole::math_anchor || run.role == RunRole::diagram_anchor) {
    const float span = static_cast<float>(std::max<std::uint32_t>(1U, r1 - r0));
    const float t0 = static_cast<float>(s0 - r0) / span;
    const float t1 = static_cast<float>(s1 - r0) / span;
    x0 = ox + run.box.x + run.box.w * t0;
    x1 = ox + run.box.x + run.box.w * t1;
  } else {
    const float pad_x = run_text_pad_x(run.role);
    const float text_x = ox + run.box.x + pad_x;
    x0 = text_x + ctx.atlas.caret_x_for_offset(run.text, s0 - r0, run.pt, run.font);
    x1 = text_x + ctx.atlas.caret_x_for_offset(run.text, s1 - r0, run.pt, run.font);
  }
  if (x1 <= x0 + 0.25F) {
    return;
  }
  const Color hi = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.28F} : ctx.theme.selection;
  ctx.dl.rect(Rect{x0, oy + run.box.y, x1 - x0, run.box.h}, 3.0F, hi);
}

[[nodiscard]] bool pointer_over_button_action(const DocLayout& layout,
                                              float origin_x,
                                              float origin_y,
                                              float clip_top_y,
                                              float mx,
                                              float my,
                                              const PaintOptions& options) {
  for (std::size_t bi = 0U; bi < layout.blocks.size(); ++bi) {
    const LaidBlock& blk = *layout.blocks[bi];
    const float by = origin_y + layout.block_y[bi];
    if (my < by - 28.0F || my > by + blk.height) {
      continue;
    }
    const bool has_hscroll = blk.scroll_content_w > blk.scroll_viewport_w + 0.5F;
    const float sx = (has_hscroll && options.get_table_scroll_x)
                         ? std::clamp(options.get_table_scroll_x(bi), 0.0F, blk.scroll_content_w - blk.scroll_viewport_w)
                         : 0.0F;
    for (const auto& act : blk.actions) {
      if (act.kind == LaidAction::Kind::open_url) {
        continue;  // Allow drag-selecting across link text while preserving clean clicks.
      }
      const float ax = act.scroll_group == 1U ? (origin_x - sx) : origin_x;
      Rect r = act.rect.translated(ax, by);
      if (act.rect.y < 0.0F) {
        r.y = std::max(clip_top_y + 2.0F, r.y);
      }
      if (r.contains(mx, my)) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// MarkdownCache implementation
// ---------------------------------------------------------------------------

MarkdownCache::MarkdownCache(std::size_t capacity) : capacity_{std::max<std::size_t>(8U, capacity)} {}

const Document& MarkdownCache::get_or_parse(std::string_view markdown) {
  const std::uint64_t h1 = fnv1a_64(markdown);
  const std::uint64_t h2 = fnv1a_salted(markdown);
  const std::size_t len = markdown.size();

  if (const auto it = index_.find(h1); it != index_.end()) {
    auto list_it = it->second;
    if (list_it->hash2 == h2 && list_it->byte_len == len) {
      lru_.splice(lru_.begin(), lru_, list_it);
      return list_it->doc;
    }
    list_it->hash2 = h2;
    list_it->byte_len = len;
    list_it->doc = parse(markdown);
    lru_.splice(lru_.begin(), lru_, list_it);
    return list_it->doc;
  }

  if (lru_.size() >= capacity_) {
    const std::uint64_t evict_hash = lru_.back().hash;
    index_.erase(evict_hash);
    lru_.pop_back();
  }

  lru_.push_front(Entry{
      .hash = h1,
      .hash2 = h2,
      .byte_len = len,
      .doc = parse(markdown),
  });
  index_.emplace(h1, lru_.begin());
  return lru_.front().doc;
}

void MarkdownCache::clear() noexcept {
  index_.clear();
  lru_.clear();
  layout_cache_.clear();
}

// ---------------------------------------------------------------------------
// DocInteractionState
// ---------------------------------------------------------------------------

void DocInteractionState::bind(std::uint64_t doc_key) {
  if (active_doc_key != doc_key) {
    active_doc_key = doc_key;
    code_expanded.clear();
    scroll_x.clear();
  }
}

LayoutOptions DocInteractionState::layout_options() const {
  LayoutOptions lopt{};
  if (!code_expanded.empty()) {
    lopt.is_code_expanded = [this](std::size_t bi) {
      const auto it = code_expanded.find(bi);
      return it != code_expanded.end() && it->second;
    };
  }
  return lopt;
}

PaintOptions DocInteractionState::paint_options(std::uint64_t doc_key,
                                                std::function<void(std::string_view)> on_jump_footnote) {
  PaintOptions opts{};
  opts.doc_key = doc_key;
  opts.on_toggle_code_collapse = [this](std::size_t bi) { code_expanded[bi] = !code_expanded[bi]; };
  opts.get_table_scroll_x = [this](std::size_t bi) -> float {
    const auto it = scroll_x.find(bi);
    return it != scroll_x.end() ? it->second : 0.0F;
  };
  opts.set_table_scroll_x = [this](std::size_t bi, float sx) { scroll_x[bi] = sx; };
  opts.on_jump_footnote = std::move(on_jump_footnote);
  return opts;
}

// ---------------------------------------------------------------------------
// Viewport-culled painter
// ---------------------------------------------------------------------------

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

  // Read-only Markdown text selection (click-drag, Shift-click extend, double-click word, Ctrl+A)
  const bool sel_enabled = (ctx.text_selection != nullptr && options.doc_key != 0ULL && layout.total_plain_bytes > 0U);
  if (sel_enabled) {
    TextSelection& sel = *ctx.text_selection;
    const std::uint64_t drag_id = widget_id("md.sel", options.doc_key);
    const Rect doc_bounds{x, y, std::max(layout.width, 40.0F), layout.height};
    const bool doc_hovered = ctx.is_hovered(doc_bounds);

    if (sel.select_all_pending && sel.doc_key == options.doc_key) {
      sel.select_all_pending = false;
      sel.anchor = 0U;
      sel.focus = layout.total_plain_bytes;
      sel.total_bytes = layout.total_plain_bytes;
      sel.selected_text = extract_plain_text(layout, 0U, layout.total_plain_bytes);
    }

    if (doc_hovered && ctx.active_drag_id == 0ULL &&
        !pointer_over_button_action(layout, x, y, clip.y, ctx.mouse_x, ctx.mouse_y, options)) {
      ctx.desired_cursor = CursorKind::ibeam;
    }

    if (ctx.mouse_pressed && doc_hovered && ctx.active_drag_id == 0ULL &&
        !pointer_over_button_action(layout, x, y, clip.y, ctx.mouse_x, ctx.mouse_y, options)) {
      ctx.selection_hit_this_frame = true;
      ctx.active_focus_id = 0ULL;  // Unfocus any TextEditor so Ctrl+C / Ctrl+A route to Markdown selection.
      const std::uint32_t off = hit_test_doc(layout, ctx.atlas, x, y, ctx.mouse_x, ctx.mouse_y, options);
      if (ctx.double_clicked) {
        const std::string full = extract_plain_text(layout, 0U, layout.total_plain_bytes);
        const auto [wb0, wb1] = word_bounds_at(full, off);
        sel.doc_key = options.doc_key;
        sel.anchor = wb0;
        sel.focus = wb1;
        sel.total_bytes = layout.total_plain_bytes;
        sel.selected_text = extract_plain_text(layout, wb0, wb1);
        sel.press_tracking = false;
      } else if (ctx.shift_down && sel.doc_key == options.doc_key) {
        sel.focus = off;
        sel.total_bytes = layout.total_plain_bytes;
        sel.selected_text = extract_plain_text(layout, sel.start(), sel.end());
        sel.press_tracking = false;
      } else {
        sel.doc_key = options.doc_key;
        sel.anchor = off;
        sel.focus = off;
        sel.total_bytes = layout.total_plain_bytes;
        sel.selected_text.clear();
        sel.press_tracking = true;
        sel.press_x = ctx.mouse_x;
        sel.press_y = ctx.mouse_y;
      }
    }

    if (sel.press_tracking && sel.doc_key == options.doc_key && ctx.mouse_down && ctx.active_drag_id == 0ULL) {
      if (std::hypot(ctx.mouse_x - sel.press_x, ctx.mouse_y - sel.press_y) >= 3.0F) {
        ctx.active_drag_id = drag_id;
      }
    }

    if (ctx.active_drag_id == drag_id && ctx.mouse_down && sel.doc_key == options.doc_key) {
      ctx.desired_cursor = CursorKind::ibeam;
      const std::uint32_t off = hit_test_doc(layout, ctx.atlas, x, y, ctx.mouse_x, ctx.mouse_y, options);
      if (off != sel.focus) {
        sel.focus = off;
        sel.total_bytes = layout.total_plain_bytes;
        sel.selected_text = extract_plain_text(layout, sel.start(), sel.end());
      }
    }
  }
  const bool draw_sel =
      sel_enabled && ctx.text_selection->doc_key == options.doc_key && ctx.text_selection->has_selection();

  for (std::size_t bi = 0U; bi < layout.blocks.size(); ++bi) {
    const auto& blk_ptr = layout.blocks[bi];
    const LaidBlock& blk = *blk_ptr;
    const float by = y + layout.block_y[bi];

    // Coarse O(1) block-level viewport cull.
    if (by + blk.height < clip.y - 4.0F || by > clip.y + clip.h + 4.0F) {
      continue;
    }

    const bool has_hscroll = blk.scroll_content_w > blk.scroll_viewport_w + 0.5F;
    const float max_scroll_x = has_hscroll ? (blk.scroll_content_w - blk.scroll_viewport_w) : 0.0F;
    float scroll_x = (has_hscroll && options.get_table_scroll_x)
                         ? std::clamp(options.get_table_scroll_x(bi), 0.0F, max_scroll_x)
                         : 0.0F;

    const Rect blk_screen_rect{x, by, blk.width, blk.height};
    const bool has_above_action = std::ranges::any_of(blk.actions, [](const LaidAction& a) { return a.rect.y < 0.0F; });
    const Rect blk_hover_rect =
        has_above_action ? Rect{x, by - 28.0F, blk.width, blk.height + 28.0F} : blk_screen_rect;
    const bool blk_hovered = ctx.is_hovered(blk_hover_rect);

    // Process horizontal scroll before painting scrolled content so this frame reflects the new offset immediately.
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

    // Non-scrolled background decorations (group 0)
    for (const auto& d : blk.decor) {
      if (d.scroll_group != 0U) {
        continue;
      }
      const Rect r = d.rect.translated(x, by);
      if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
        continue;
      }
      draw_decor(ctx, d, x, by, style, layout.block_plain_offset[bi], options.reveal);
    }

    // Horizontally scrolled interior (e.g. wide GFM tables, display math, Mermaid diagrams, scroll_group == 1)
    if (has_hscroll) {
      const float top_in = std::max(0.0F, blk.scroll_clip_top);
      const Rect inner_clip{
          x, by + top_in, std::max(0.0F, blk.scroll_viewport_w), std::max(0.0F, blk.height - top_in)};
      ctx.push_clip(inner_clip);
      for (const auto& d : blk.decor) {
        if (d.scroll_group != 1U) {
          continue;
        }
        const Rect r = d.rect.translated(x - scroll_x, by);
        if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
          continue;
        }
        draw_decor(ctx, d, x - scroll_x, by, style, layout.block_plain_offset[bi], options.reveal);
      }
      for (const auto& run : blk.runs) {
        if (run.scroll_group != 1U) {
          continue;
        }
        const Rect r = run.box.translated(x - scroll_x, by);
        if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
          continue;
        }
        const float decor_a = run_leading_reveal_alpha(run, layout.block_plain_offset[bi], options.reveal);
        if (run.role == RunRole::inline_code && run.bg.a > 0.005F && decor_a > 0.002F) {
          ctx.dl.rect(r, 4.0F, run.bg.with_alpha(run.bg.a * decor_a));
        } else if (run.role == RunRole::footnote_ref && run.bg.a > 0.005F && decor_a > 0.002F) {
          ctx.dl.rect(r, 3.0F, run.bg.with_alpha(run.bg.a * decor_a));
        }
        if (draw_sel) {
          draw_run_selection_highlight(ctx, run, x - scroll_x, by, layout.block_plain_offset[bi], *ctx.text_selection, style);
        }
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
            ctx.dl.divider(r.x, by + run.baseline + 2.5F, r.w, col.with_alpha(col.a * ul_a), 1.0F);
          }
        }
        draw_run_with_reveal(
            ctx, run, x - scroll_x, by, layout.block_plain_offset[bi], options.doc_key, options.reveal, col);
        if (run.role == RunRole::strikethrough && decor_a > 0.002F) {
          ctx.dl.divider(r.x, r.y + r.h * 0.54F, r.w, col.with_alpha(col.a * decor_a), 1.0F);
        }
      }
      draw_math_glyphs(
          ctx, blk, x - scroll_x, by, clip, 1U, layout.block_plain_offset[bi], options.doc_key, options.reveal);
      ctx.pop_clip();

      // Seamless canvas edge fade + clickable nudge affordances
      const Color fade_base = style.canvas_bg.a > 0.01F ? style.canvas_bg : th.bg;
      if (scroll_x > 1.0F) {
        const float fh = std::max(0.0F, blk.height - top_in);
        const Rect left_edge{x, by + top_in, 16.0F, fh};
        ctx.dl.rect(Rect{x, by + top_in, 8.0F, fh}, 0.0F, fade_base.with_alpha(0.86F));
        ctx.dl.rect(Rect{x + 8.0F, by + top_in, 8.0F, fh}, 0.0F, fade_base.with_alpha(0.40F));
        if (options.set_table_scroll_x) {
          const float nudge = std::max(48.0F, blk.scroll_viewport_w * 0.45F);
          const float target_sx = std::max(0.0F, scroll_x - nudge);
          ctx.add_hit(
              left_edge, [set_fn = options.set_table_scroll_x, bi, target_sx]() { set_fn(bi, target_sx); }, CursorKind::pointer);
        }
      }
      if (scroll_x < max_scroll_x - 1.0F) {
        const float fh = std::max(0.0F, blk.height - top_in);
        const Rect right_edge{x + blk.scroll_viewport_w - 16.0F, by + top_in, 16.0F, fh};
        ctx.dl.rect(Rect{right_edge.x, by + top_in, 8.0F, fh}, 0.0F, fade_base.with_alpha(0.40F));
        ctx.dl.rect(Rect{right_edge.x + 8.0F, by + top_in, 8.0F, fh}, 0.0F, fade_base.with_alpha(0.86F));
        if (options.set_table_scroll_x) {
          const float nudge = std::max(48.0F, blk.scroll_viewport_w * 0.45F);
          const float target_sx = std::min(max_scroll_x, scroll_x + nudge);
          ctx.add_hit(
              right_edge, [set_fn = options.set_table_scroll_x, bi, target_sx]() { set_fn(bi, target_sx); }, CursorKind::pointer);
        }
      }
    }

    // Standard runs (scroll_group == 0)
    for (const auto& run : blk.runs) {
      if (run.scroll_group != 0U) {
        continue;
      }
      const Rect r = run.box.translated(x, by);
      if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
        continue;
      }
      const float decor_a = run_leading_reveal_alpha(run, layout.block_plain_offset[bi], options.reveal);
      if (run.role == RunRole::inline_code && run.bg.a > 0.005F && decor_a > 0.002F) {
        ctx.dl.rect(r, 4.0F, run.bg.with_alpha(run.bg.a * decor_a));
      } else if (run.role == RunRole::footnote_ref && run.bg.a > 0.005F && decor_a > 0.002F) {
        ctx.dl.rect(r, 3.0F, run.bg.with_alpha(run.bg.a * decor_a));
      }
      if (draw_sel) {
        draw_run_selection_highlight(ctx, run, x, by, layout.block_plain_offset[bi], *ctx.text_selection, style);
      }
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
          ctx.dl.divider(r.x, by + run.baseline + 2.5F, r.w, col.with_alpha(col.a * ul_a), 1.0F);
        }
      }
      draw_run_with_reveal(ctx, run, x, by, layout.block_plain_offset[bi], options.doc_key, options.reveal, col);
      if (run.role == RunRole::strikethrough && decor_a > 0.002F) {
        ctx.dl.divider(r.x, r.y + r.h * 0.54F, r.w, col.with_alpha(col.a * decor_a), 1.0F);
      }
    }
    draw_math_glyphs(ctx, blk, x, by, clip, 0U, layout.block_plain_offset[bi], options.doc_key, options.reveal);

    // Streaming unclosed code block pulse indicator beside language label
    if (blk.is_streaming_code && !blk.runs.empty()) {
      ctx.request_frame(FrameDemand::ambient);
      const float pulse = 0.42F + 0.58F * std::abs(std::sin(ctx.time_sec * 4.0F));
      const float dot_x = x + blk.runs[0].box.x + blk.runs[0].box.w + 10.0F;
      const float dot_y = by + blk.runs[0].box.center_y();
      ctx.dl.circle(dot_x, dot_y, 3.0F, th.accent.with_alpha(pulse));
    }

    // Interactive actions (borderless ghost controls & links)
    const float blk_vis_t =
        ctx.smooth(widget_id("md.blk.vis", options.doc_key ^ bi), blk_hovered ? 1.0F : 0.0F, 18.0F);
    for (std::size_t ai = 0U; ai < blk.actions.size(); ++ai) {
      const LaidAction& act = blk.actions[ai];
      const float ax = act.scroll_group == 1U ? (x - scroll_x) : x;
      Rect r = act.rect.translated(ax, by);
      if (act.rect.y < 0.0F) {
        r.y = std::max(clip.y + 2.0F, r.y);
      }
      if (r.y + r.h < clip.y - 4.0F || r.y > clip.y + clip.h + 4.0F) {
        continue;
      }

      const std::uint64_t act_key = widget_id("md.act", (options.doc_key ^ (bi * 1315423911ULL) ^ (ai * 2654435761ULL)));
      switch (act.kind) {
        case LaidAction::Kind::copy_code: {
          const float vis = act.hover_only ? blk_vis_t : 1.0F;
          if (vis <= 0.01F) {
            break;
          }
          const bool hov = (!act.hover_only || blk_hovered) && ctx.is_hovered(r);
          const float ht = ctx.smooth(act_key, hov ? 1.0F : 0.0F, 20.0F);
          if (act.hover_only) {
            const Color base_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.14F} : th.panel.with_alpha(0.92F);
            const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.24F} : th.hover;
            const Color bg = lerp_color(base_bg, hov_bg, ht);
            ctx.dl.rect(r, 6.0F, bg.with_alpha(bg.a * vis));
          } else if (ht > 0.01F) {
            const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.16F} : th.hover;
            ctx.dl.rect(r, 6.0F, hov_bg.with_alpha(hov_bg.a * ht));
          }
          const Color rest_fg = style.on_accent ? style.muted : style.muted.with_alpha(act.hover_only ? 0.90F : 0.72F);
          const Color fg = lerp_color(rest_fg, style.text, ht);
          const Color draw_fg = fg.with_alpha(fg.a * vis);
          ctx.dl.icon(IconKind::copy, r.x + 11.0F, r.center_y(), 11.5F, draw_fg);
          ctx.atlas.draw_text_centered_y(ctx.dl, r.x + 21.0F, r.y, r.h, act.label, type::meta, draw_fg, FontStyle::medium);
          if (!act.hover_only || blk_hovered) {
            ctx.add_hit(
                r,
                [blk_ptr, ai, copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast]() {
                  if (ai < blk_ptr->actions.size() && copy_fn) {
                    copy_fn(blk_ptr->actions[ai].payload);
                  }
                  if (toast_fn) {
                    toast_fn("Copied code");
                  }
                },
                CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::copy_table_md:
        case LaidAction::Kind::copy_table_tsv: {
          if (blk_vis_t <= 0.01F) {
            break;
          }
          const bool hov = blk_hovered && ctx.is_hovered(r);
          const float ht = ctx.smooth(act_key, hov ? 1.0F : 0.0F, 22.0F);
          const Color base_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.16F} : th.raised;
          const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.28F} : th.hover;
          const Color bg = lerp_color(base_bg, hov_bg, ht);
          const Color brd = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.24F} : lerp_color(th.line, th.line_strong, ht);
          const Color fg = lerp_color(style.muted, style.on_accent ? style.text : th.text, ht);
          ctx.dl.rect(r, 5.0F, bg.with_alpha(bg.a * blk_vis_t), brd.with_alpha(brd.a * blk_vis_t), 1.0F);
          const float lw = ctx.atlas.measure_text(act.label, type::meta, FontStyle::medium);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         r.x + (r.w - lw) * 0.5F,
                                         r.y,
                                         r.h,
                                         act.label,
                                         type::meta,
                                         fg.with_alpha(fg.a * blk_vis_t),
                                         FontStyle::medium);
          if (blk_hovered) {
            const bool is_md = (act.kind == LaidAction::Kind::copy_table_md);
            ctx.add_hit(
                r,
                [blk_ptr, ai, is_md, copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast]() {
                  if (ai < blk_ptr->actions.size() && copy_fn) {
                    copy_fn(blk_ptr->actions[ai].payload);
                  }
                  if (toast_fn) {
                    toast_fn(is_md ? "Copied table as Markdown" : "Copied table as TSV");
                  }
                },
                CursorKind::pointer);
          }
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
            ctx.dl.rect(r, 6.0F, hov_bg.with_alpha(hov_bg.a * ht));
          }
          const float lw = ctx.atlas.measure_text(act.label, type::meta, FontStyle::medium);
          const Color fg = lerp_color(style.muted.with_alpha(0.78F), style.on_accent ? style.text : th.accent, ht);
          if (is_footer) {
            const float total_w = lw + 16.0F;
            const float sx = r.center_x() - total_w * 0.5F;
            ctx.dl.icon(IconKind::chevron_down, sx + 5.0F, r.center_y(), 10.0F, fg);
            ctx.atlas.draw_text_centered_y(ctx.dl, sx + 14.0F, r.y, r.h, act.label, type::meta, fg, FontStyle::medium);
          } else {
            ctx.atlas.draw_text_centered_y(
                ctx.dl, r.center_x() - lw * 0.5F, r.y, r.h, act.label, type::meta, fg, FontStyle::medium);
          }
          if (options.on_toggle_code_collapse) {
            ctx.add_hit(
                r, [cb = options.on_toggle_code_collapse, bi]() { cb(bi); }, CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::open_url: {
          if (act.scroll_group == 1U && !blk_screen_rect.intersects(r)) {
            break;
          }
          ctx.add_hit(
              r,
              [blk_ptr, ai, open_fn = ctx.on_open_url]() {
                if (ai < blk_ptr->actions.size() && open_fn) {
                  open_fn(blk_ptr->actions[ai].payload);
                }
              },
              CursorKind::pointer);
          break;
        }
        case LaidAction::Kind::jump_footnote: {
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
          if (blk_vis_t <= 0.01F) {
            break;
          }
          const bool hov = blk_hovered && ctx.is_hovered(r);
          const float ht = ctx.smooth(act_key, hov ? 1.0F : 0.0F, 22.0F);
          const Color base_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.14F} : th.panel.with_alpha(0.92F);
          const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.24F} : th.accent_soft;
          const Color bg = lerp_color(base_bg, hov_bg, ht);
          const Color fg = lerp_color(style.muted, style.on_accent ? style.text : th.accent, ht);
          ctx.dl.rect(r, 5.0F, bg.with_alpha(bg.a * blk_vis_t));
          const float lw = ctx.atlas.measure_text(act.label, type::meta, FontStyle::medium);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         r.x + (r.w - lw) * 0.5F,
                                         r.y,
                                         r.h,
                                         act.label,
                                         type::meta,
                                         fg.with_alpha(fg.a * blk_vis_t),
                                         FontStyle::medium);
          if (blk_hovered) {
            ctx.add_hit(
                r,
                [blk_ptr, ai, copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast]() {
                  if (ai < blk_ptr->actions.size() && copy_fn) {
                    copy_fn(blk_ptr->actions[ai].payload);
                  }
                  if (toast_fn) {
                    toast_fn("Copied TeX");
                  }
                },
                CursorKind::pointer);
          }
          break;
        }
        case LaidAction::Kind::toggle_mermaid_source: {
          if (!options.on_toggle_code_collapse) {
            break;
          }
          const float vis = act.hover_only ? blk_vis_t : 1.0F;
          if (vis <= 0.01F) {
            break;
          }
          const bool hov = (!act.hover_only || blk_hovered) && ctx.is_hovered(r);
          const float ht = ctx.smooth(act_key, hov ? 1.0F : 0.0F, 20.0F);
          if (act.hover_only) {
            const Color base_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.14F} : th.panel.with_alpha(0.92F);
            const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.24F} : th.hover;
            const Color bg = lerp_color(base_bg, hov_bg, ht);
            ctx.dl.rect(r, 6.0F, bg.with_alpha(bg.a * vis));
          } else if (ht > 0.01F) {
            const Color hov_bg = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.16F} : th.hover;
            ctx.dl.rect(r, 6.0F, hov_bg.with_alpha(hov_bg.a * ht));
          }
          const Color rest_fg = style.on_accent ? style.muted : style.muted.with_alpha(act.hover_only ? 0.90F : 0.72F);
          const Color fg = lerp_color(rest_fg, style.text, ht);
          const float lw = ctx.atlas.measure_text(act.label, type::meta, FontStyle::medium);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         r.x + (r.w - lw) * 0.5F,
                                         r.y,
                                         r.h,
                                         act.label,
                                         type::meta,
                                         fg.with_alpha(fg.a * vis),
                                         FontStyle::medium);
          if (!act.hover_only || blk_hovered) {
            ctx.add_hit(
                r, [cb = options.on_toggle_code_collapse, bi]() { cb(bi); }, CursorKind::pointer);
          }
          break;
        }
      }
    }
  }

  return layout.height;
}

// ---------------------------------------------------------------------------
// Public measurement & convenience rendering entry points
// ---------------------------------------------------------------------------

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

MarkdownMetrics
measure_markdown_box(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width) {
  return measure_markdown_box(atlas, fallback_layout_cache(), doc, style, max_width);
}

float measure_markdown(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width) {
  return measure_markdown_box(atlas, fallback_layout_cache(), doc, style, max_width).height;
}

float measure_markdown(FontAtlas& atlas,
                       MarkdownCache& cache,
                       std::string_view markdown,
                       const MarkdownStyle& style,
                       float max_width,
                       const LayoutOptions& layout_options) {
  return measure_markdown_box(
             atlas, cache.layout_cache(), cache.get_or_parse(markdown), style, max_width, layout_options)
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

float render_markdown(UiCtx& ctx, const Document& doc, const MarkdownStyle& style, float x, float y, float max_width) {
  return render_markdown(ctx, fallback_layout_cache(), doc, style, x, y, max_width);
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
  return render_markdown(
      ctx, cache.layout_cache(), cache.get_or_parse(markdown), style, x, y, max_width, paint_options, layout_options);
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
                                  float doc_content_y) {
  state.bind(doc_key);
  const Document& doc = cache.get_or_parse(markdown);
  if (doc.blocks.empty()) {
    return 0.0F;
  }
  FontAtlasMeasurer measurer{ctx.atlas};
  const DocLayout laid = layout_markdown(doc, style, max_width, measurer, cache.layout_cache(), state.layout_options());

  std::function<void(std::string_view)> on_jump;
  if (scroll_state != nullptr) {
    std::unordered_map<std::string, float> footnote_y;
    for (std::size_t bi = 0U; bi < laid.blocks.size(); ++bi) {
      if (!laid.blocks[bi]->footnote_label.empty()) {
        footnote_y.emplace(laid.blocks[bi]->footnote_label, laid.block_y[bi]);
      }
    }
    if (!footnote_y.empty()) {
      on_jump = [scroll_state, doc_content_y, targets = std::move(footnote_y)](std::string_view label) {
        if (const auto it = targets.find(std::string{label}); it != targets.end()) {
          scroll_state->scroll_to(doc_content_y + it->second - 24.0F, false);
        }
      };
    }
  }

  return paint_markdown(ctx, laid, style, x, y, state.paint_options(doc_key, std::move(on_jump)));
}

}  // namespace orangutan::vkui::md
