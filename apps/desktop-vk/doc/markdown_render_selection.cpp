#include "doc/markdown_render_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace orangutan::vkui::md {
namespace {

/// Resolve UTF-8 word bounds around `doc_off` without copying the full document plain text.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> word_bounds_in_doc(const DocLayout& layout,
                                                                         std::uint32_t doc_off) noexcept {
  for (std::size_t bi = 0U; bi < layout.blocks.size(); ++bi) {
    const LaidBlock& blk = *layout.blocks[bi];
    const std::uint32_t b_start = layout.block_plain_offset[bi];
    const std::uint32_t b_end = b_start + static_cast<std::uint32_t>(blk.plain.size());
    if (doc_off >= b_start && doc_off <= b_end && !blk.plain.empty()) {
      const auto [w0, w1] = word_bounds_at(blk.plain, doc_off - b_start);
      return {b_start + w0, b_start + w1};
    }
  }
  return {doc_off, doc_off};
}

}  // namespace

std::uint32_t hit_test_doc(const DocLayout& layout,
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

  // Prefer runs whose vertical span strictly contains `my` (`dy == 0`); never let an adjacent line beat a vertical hit.
  float best_dy = 1e9F;
  float best_dx = 1e9F;
  const LaidRun* best_run = nullptr;
  for (const auto& run : blk.runs) {
    if (!run.selectable || run.plain_end <= run.plain_begin) {
      continue;
    }
    const float rx = (run.scroll_group == 1U ? (origin_x - sx) : origin_x) + run.box.x;
    const float ry0 = by + run.box.y;
    const float ry1 = ry0 + run.box.h;
    const float dy = (my < ry0) ? (ry0 - my) : ((my > ry1) ? (my - ry1) : 0.0F);
    const float dx = (mx < rx) ? (rx - mx) : ((mx > rx + run.box.w) ? (mx - (rx + run.box.w)) : 0.0F);

    const bool cand_hit_y = (dy == 0.0F);
    const bool best_hit_y = (best_dy == 0.0F);
    bool better = false;
    if (best_run == nullptr) {
      better = true;
    } else if (cand_hit_y != best_hit_y) {
      better = cand_hit_y;
    } else if (cand_hit_y) {
      better = (dx < best_dx);
    } else {
      better = (dy + 0.5F < best_dy) || (std::abs(dy - best_dy) <= 0.5F && dx < best_dx);
    }

    if (better) {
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

bool pointer_over_button_action(const DocLayout& layout,
                                float origin_x,
                                float origin_y,
                                float mx,
                                float my,
                                const PaintOptions& options) {
  for (std::size_t bi = 0U; bi < layout.blocks.size(); ++bi) {
    const LaidBlock& blk = *layout.blocks[bi];
    const float by = origin_y + layout.block_y[bi];
    if (my < by || my > by + blk.height) {
      continue;
    }
    if (blk.table_filter_rect.w > 0.0F && blk.table_filter_rect.h > 0.0F &&
        blk.table_filter_rect.translated(origin_x, by).contains(mx, my)) {
      return true;
    }
    const bool has_hscroll = blk.scroll_content_w > blk.scroll_viewport_w + 0.5F;
    const Rect hclip = has_hscroll ? block_hscroll_clip(blk, origin_x, by) : Rect{};
    const float sx =
        (has_hscroll && options.get_table_scroll_x)
            ? std::clamp(options.get_table_scroll_x(bi), 0.0F, blk.scroll_content_w - blk.scroll_viewport_w)
            : 0.0F;
    for (const auto& act : blk.actions) {
      if (act.kind == LaidAction::Kind::hover_tooltip) {
        continue;  // Preserve drag-selection across chart/donut legend labels.
      }
      if (act.kind == LaidAction::Kind::open_url && !act.is_button) {
        continue;  // Allow drag-selecting across inline link text while preserving clicks.
      }
      if (act.kind == LaidAction::Kind::iui_open_file && !act.is_button && act.hover_fill.a <= 0.005F) {
        continue;  // Allow drag-selecting across inline workspace file links.
      }
      const float ax = act.scroll_group == 1U ? (origin_x - sx) : origin_x;
      const Rect ar = act.rect.translated(ax, by);
      if (act.scroll_group == 1U && has_hscroll && !hclip.contains(mx, my)) {
        continue;
      }
      if (ar.contains(mx, my)) {
        return true;
      }
    }
  }
  return false;
}

bool handle_markdown_selection(UiCtx& ctx, const DocLayout& layout, float x, float y, const PaintOptions& options) {
  const bool sel_enabled = (ctx.text_selection != nullptr && options.doc_key != 0ULL && layout.total_plain_bytes > 0U);
  if (!sel_enabled) {
    if (ctx.text_selection != nullptr && options.doc_key != 0ULL && ctx.text_selection->doc_key == options.doc_key) {
      ctx.text_selection->clear();
    }
    return false;
  }

  TextSelection& sel = *ctx.text_selection;
  const std::uint64_t drag_id = widget_id("md.sel", options.doc_key);
  const Rect doc_bounds{x, y, std::max(layout.width, 40.0F), layout.height};
  const bool doc_hovered = ctx.is_hovered(doc_bounds);

  // Reconcile existing selection against layout changes (streaming append, collapse, tab switch, table sort/filter).
  if (sel.doc_key == options.doc_key && !sel.select_all_pending) {
    if (ctx.active_drag_id == drag_id) {
      sel.anchor = std::min(sel.anchor, layout.total_plain_bytes);
      sel.focus = std::min(sel.focus, layout.total_plain_bytes);
      sel.total_bytes = layout.total_plain_bytes;
    } else if (sel.has_selection()) {
      if (sel.anchor > layout.total_plain_bytes || sel.focus > layout.total_plain_bytes ||
          !plain_text_equals(layout, sel.start(), sel.end(), sel.selected_text)) {
        sel.clear();
      } else {
        sel.total_bytes = layout.total_plain_bytes;
      }
    } else if (sel.press_tracking) {
      sel.anchor = std::min(sel.anchor, layout.total_plain_bytes);
      sel.focus = std::min(sel.focus, layout.total_plain_bytes);
      sel.total_bytes = layout.total_plain_bytes;
    }
  }

  if (sel.select_all_pending && sel.doc_key == options.doc_key) {
    sel.select_all_pending = false;
    sel.anchor = 0U;
    sel.focus = layout.total_plain_bytes;
    sel.total_bytes = layout.total_plain_bytes;
    sel.selected_text = extract_plain_text(layout, 0U, layout.total_plain_bytes);
  }

  if (doc_hovered && ctx.active_drag_id == 0ULL &&
      !pointer_over_button_action(layout, x, y, ctx.mouse_x, ctx.mouse_y, options)) {
    ctx.desired_cursor = CursorKind::ibeam;
  }

  if (ctx.can_begin_drag() && doc_hovered &&
      !pointer_over_button_action(layout, x, y, ctx.mouse_x, ctx.mouse_y, options)) {
    ctx.selection_hit_this_frame = true;
    ctx.active_focus_id = 0ULL;  // Unfocus any TextEditor so Ctrl+C / Ctrl+A route to Markdown selection.
    const std::uint32_t off = hit_test_doc(layout, ctx.atlas, x, y, ctx.mouse_x, ctx.mouse_y, options);
    if (ctx.double_clicked) {
      const auto [wb0, wb1] = word_bounds_in_doc(layout, off);
      sel.doc_key = options.doc_key;
      sel.anchor = wb0;
      sel.focus = wb1;
      sel.total_bytes = layout.total_plain_bytes;
      sel.selected_text = extract_plain_text(layout, wb0, wb1);
      sel.press_tracking = false;
    } else if (ctx.shift_down && sel.doc_key == options.doc_key) {
      sel.anchor = std::min(sel.anchor, layout.total_plain_bytes);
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
    if (off != sel.focus || sel.total_bytes != layout.total_plain_bytes) {
      sel.focus = off;
      sel.total_bytes = layout.total_plain_bytes;
      sel.selected_text = extract_plain_text(layout, sel.start(), sel.end());
    }
  }

  return sel.doc_key == options.doc_key && sel.has_selection();
}

void draw_block_selection_highlights(UiCtx& ctx,
                                     const LaidBlock& blk,
                                     float ox,
                                     float oy,
                                     std::uint32_t doc_off,
                                     const TextSelection& sel,
                                     const MarkdownStyle& style,
                                     std::uint8_t scroll_group,
                                     const Rect& clip) {
  if (!sel.has_selection()) {
    return;
  }
  const float min_local_y = (clip.y - oy) - 64.0F;
  const float max_local_y = (clip.y + clip.h - oy) + 64.0F;
  const auto rects = compute_block_selection_rects(
      blk,
      doc_off,
      sel.start(),
      sel.end(),
      scroll_group,
      [&ctx](const LaidRun& run, std::uint32_t local_off) {
        return ctx.atlas.caret_x_for_offset(run.text, local_off, run.pt, run.font);
      },
      3.0F,
      min_local_y,
      max_local_y);
  if (rects.empty()) {
    return;
  }

  const Color hi = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.28F} : ctx.theme.selection;
  const float dpr = std::max(ctx.dl.dpr(), 0.5F);
  const float min_px = 1.0F / dpr;
  const auto snap_px = [dpr](float v) noexcept -> float {
    return std::round(v * dpr) / dpr;
  };
  for (const SelectionHighlightRect& s : rects) {
    // Parenthesize (y + h) before adding oy so touching lines share bit-identical snapped boundaries.
    const float x0 = snap_px(ox + s.rect.x);
    const float y0 = snap_px(oy + s.rect.y);
    const float x1 = std::max(x0 + min_px, snap_px(ox + (s.rect.x + s.rect.w)));
    const float y1 = std::max(y0 + min_px, snap_px(oy + (s.rect.y + s.rect.h)));
    if (y1 < clip.y - 4.0F || y0 > clip.y + clip.h + 4.0F) {
      continue;
    }
    ctx.dl.rect_radii(Rect{x0, y0, x1 - x0, y1 - y0}, s.tl, s.tr, s.br, s.bl, hi);
  }
}

}  // namespace orangutan::vkui::md
