#include "ui/widgets.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

[[nodiscard]] std::size_t find_caret_line(const std::vector<WrappedLine>& lines, std::size_t caret_byte) noexcept {
  if (lines.empty()) {
    return 0U;
  }
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const bool next_starts_here = (i + 1U < lines.size() && caret_byte >= lines[i + 1U].byte_start);
    if (caret_byte >= lines[i].byte_start && caret_byte <= lines[i].byte_end && !next_starts_here) {
      return i;
    }
  }
  return lines.size() - 1U;
}

/// Map a hit-test byte offset in `display` (which splices IME `composition_` over `raw_sel`)
/// back into committed `editor.text()` coordinates before `click_at`/`drag_to` clears composition.
[[nodiscard]] std::size_t map_display_offset_to_text(std::size_t display_off,
                                                     bool has_ime,
                                                     ByteRange ime_range,
                                                     ByteRange raw_sel,
                                                     std::size_t text_size) noexcept {
  if (!has_ime) {
    return std::min(display_off, text_size);
  }
  if (display_off <= ime_range.start) {
    return std::min(display_off, text_size);
  }
  if (display_off < ime_range.end) {
    return std::min(raw_sel.start, text_size);
  }
  const std::size_t after_ime = display_off - ime_range.end;
  return std::min(raw_sel.end + after_ime, text_size);
}

template <typename HitFn>
void handle_text_box_pointer(UiCtx& ctx,
                             TextEditor& editor,
                             std::uint64_t id,
                             bool hovered,
                             const std::function<void()>& on_focus,
                             const HitFn& hit_text_byte) {
  if (ctx.can_begin_drag() && hovered) {
    if (on_focus) {
      on_focus();
    }
    ctx.active_focus_id = id;
    ctx.active_drag_id = id;
    editor.click_at(hit_text_byte(ctx.mouse_x, ctx.mouse_y), ctx.shift_down);
  } else if (ctx.active_drag_id == id) {
    if (ctx.mouse_down) {
      editor.drag_to(hit_text_byte(ctx.mouse_x, ctx.mouse_y));
      ctx.desired_cursor = CursorKind::ibeam;
    } else {
      if (editor.has_selection() && ctx.on_set_primary_selection) {
        ctx.on_set_primary_selection(editor.selected_text());
      }
      ctx.active_drag_id = 0ULL;
    }
  }
}

}  // namespace

const std::vector<WrappedLine>& resolve_wrapped_lines(FontAtlas& atlas,
                                                      const TextEditor& editor,
                                                      std::string_view display,
                                                      bool has_ime,
                                                      float max_width,
                                                      float font_size) {
  const float dpr = atlas.dpr();
  if (const auto* cached = editor.cached_wrap(has_ime, max_width, font_size, dpr); cached != nullptr) {
    return *cached;
  }
  return editor.store_wrap_cache(has_ime,
                                 max_width,
                                 font_size,
                                 dpr,
                                 atlas.wrap_text(display, font_size, max_width, FontStyle::regular));
}

void draw_text_box(UiCtx& ctx,
                   Rect rect,
                   TextEditor& editor,
                   std::uint64_t id,
                   std::string_view placeholder,
                   bool focused,
                   std::function<void()> on_focus,
                   float font_size,
                   bool borderless) {
  if (rect.w <= 4.0F || rect.h <= 4.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const float radius = std::min(10.0F, rect.h * 0.5F);

  if (!borderless) {
    const float focus_t = ctx.smooth(widget_id("textbox_focus", id), focused ? 1.0F : 0.0F, 18.0F);
    const float hover_t = ctx.smooth(widget_id("textbox_hover", id), hovered ? 1.0F : 0.0F, 18.0F);
    const Color fill = th.fill(1.05F + 0.45F * hover_t + 0.25F * focus_t);
    const Color ring = th.accent.with_alpha((th.dark ? 0.42F : 0.36F) * focus_t);
    ctx.dl.rect(rect, radius, fill, ring, focus_t > 0.01F ? 1.5F : 0.0F);
  }

  const float pad_x = borderless ? 2.0F : 12.0F;
  const float pad_y = borderless ? 2.0F : 6.0F;
  const Rect inner{rect.x + pad_x,
                   rect.y + pad_y,
                   std::max(1.0F, rect.w - pad_x * 2.0F),
                   std::max(1.0F, rect.h - pad_y * 2.0F)};

  const FontMetrics fm = ctx.atlas.metrics(font_size, FontStyle::regular);
  const bool has_ime = focused && editor.has_composition();
  const std::string ime_display = has_ime ? editor.display_text() : std::string{};
  const std::string_view display = has_ime ? std::string_view{ime_display} : editor.text();
  const ByteRange ime_range = has_ime ? editor.composition_range() : ByteRange{};
  const ByteRange raw_sel = editor.selection_range();
  const std::size_t caret_byte = focused ? editor.display_cursor() : editor.cursor();
  const ByteRange sel_range = (!has_ime && focused && editor.has_selection()) ? raw_sel : ByteRange{};
  const Color sel_color = th.selection;

  // Reset caret blink phase to solid whenever text content or caret offset changes.
  float blink_phase = ctx.time_sec;
  if (focused && ctx.motion != nullptr) {
    const std::uint64_t sig_id = hash_mix(widget_id("textbox.sig", id), 1ULL);
    const std::uint64_t t0_id = hash_mix(widget_id("textbox.sig", id), 2ULL);
    const float cur_sig = static_cast<float>((editor.text_gen() * 131U + caret_byte) & 0x7FFFFFU);
    const float prev_sig = ctx.motion->peek_smooth(sig_id).value_or(-1.0F);
    float t0 = ctx.motion->peek_smooth(t0_id).value_or(ctx.time_sec);
    if (prev_sig != cur_sig) {
      ctx.motion->snap_smooth(sig_id, cur_sig);
      ctx.motion->snap_smooth(t0_id, ctx.time_sec);
      t0 = ctx.time_sec;
    }
    blink_phase = std::max(0.0F, ctx.time_sec - t0);
  }
  const bool caret_visible = focused && std::fmod(blink_phase, 1.06F) < 0.56F;
  const float caret_h = std::max(fm.ascent + fm.descent * 0.65F, font_size * 1.15F);

  ctx.push_clip(inner);

  if (editor.is_single_line()) {
    const float baseline_y = rect.y + fm.baseline_offset_for_center(rect.h);
    const float line_top = baseline_y - fm.ascent;
    const float caret_local_x = ctx.atlas.caret_x_for_offset(display, caret_byte, font_size, FontStyle::regular);
    float scroll_x = 0.0F;
    if (caret_local_x > inner.w - 4.0F) {
      scroll_x = caret_local_x - (inner.w - 4.0F);
    }
    const float tx = inner.x - scroll_x;

    if (!sel_range.empty()) {
      const float sx0 = tx + ctx.atlas.caret_x_for_offset(display, sel_range.start, font_size, FontStyle::regular);
      const float sx1 = tx + ctx.atlas.caret_x_for_offset(display, sel_range.end, font_size, FontStyle::regular);
      ctx.dl.rect(Rect{sx0, line_top, std::max(2.0F, sx1 - sx0), fm.line_height}, 3.0F, sel_color);
    }

    if (display.empty()) {
      const float ph_x = focused ? (inner.x + 3.0F) : inner.x;
      draw_text_baseline(ctx.dl,
                         ctx.atlas,
                         ph_x,
                         baseline_y,
                         placeholder,
                         font_size,
                         th.muted,
                         FontStyle::regular,
                         std::max(0.0F, inner.w - (ph_x - inner.x)),
                         true);
    } else {
      draw_text_baseline(ctx.dl, ctx.atlas, tx, baseline_y, display, font_size, th.text, FontStyle::regular);
    }

    if (has_ime && !ime_range.empty()) {
      const float ux0 = tx + ctx.atlas.caret_x_for_offset(display, ime_range.start, font_size, FontStyle::regular);
      const float ux1 = tx + ctx.atlas.caret_x_for_offset(display, ime_range.end, font_size, FontStyle::regular);
      ctx.dl.rect(Rect{ux0, baseline_y + 2.0F, std::max(2.0F, ux1 - ux0), 1.6F}, 0.8F, th.accent);
    }

    if (focused) {
      ctx.active_ime_rect = Rect{std::round(tx + caret_local_x), std::round(line_top + 1.0F), 2.0F, std::ceil(caret_h)};
    }
    if (caret_visible) {
      ctx.dl.rect(Rect{std::round(tx + caret_local_x), line_top + 1.0F, 1.8F, caret_h}, 0.9F, th.accent);
    }

    const auto hit_byte = [&ctx, display, has_ime, ime_range, raw_sel, text_sz = editor.size(), font_size, tx](
                              float mx,
                              float /*my*/) -> std::size_t {
      const std::size_t off = ctx.atlas.hit_test_x(display, font_size, FontStyle::regular, mx - tx);
      return map_display_offset_to_text(off, has_ime, ime_range, raw_sel, text_sz);
    };
    handle_text_box_pointer(ctx, editor, id, hovered, on_focus, hit_byte);
  } else {
    const auto& lines = resolve_wrapped_lines(ctx.atlas, editor, display, has_ime, inner.w, font_size);
    const std::size_t caret_line = find_caret_line(lines, caret_byte);
    const float total_h = static_cast<float>(lines.size()) * fm.line_height;
    const float max_scroll = std::max(0.0F, total_h - inner.h);

    float origin_y = inner.y;
    if (lines.size() == 1U && inner.h <= fm.line_height * 2.4F) {
      origin_y = inner.y + fm.top_offset_for_center(inner.h);
    } else if (max_scroll > 0.5F) {
      const std::uint64_t scroll_id = widget_id("textbox.scroll_y", id);
      const std::uint64_t caret_track_id = widget_id("textbox.caret_y", id);
      float scroll_y = ctx.motion != nullptr
                           ? std::clamp(ctx.motion->peek_smooth(scroll_id).value_or(0.0F), 0.0F, max_scroll)
                           : 0.0F;
      const float caret_top = static_cast<float>(caret_line) * fm.line_height;
      const float caret_bottom = caret_top + fm.line_height;
      const float prev_caret_y =
          ctx.motion != nullptr ? ctx.motion->peek_smooth(caret_track_id).value_or(-1.0F) : -1.0F;
      const bool caret_moved = (std::abs(prev_caret_y - caret_top) > 0.25F);
      if (caret_moved || ctx.motion == nullptr) {
        if (caret_top < scroll_y) {
          scroll_y = caret_top;
        } else if (caret_bottom > scroll_y + inner.h) {
          scroll_y = caret_bottom - inner.h;
        }
        if (ctx.motion != nullptr) {
          ctx.motion->snap_smooth(caret_track_id, caret_top);
        }
      }
      if (hovered && std::abs(ctx.wheel_dy) > 1e-4F) {
        scroll_y = std::clamp(scroll_y - ctx.wheel_dy * fm.line_height * 2.0F, 0.0F, max_scroll);
        ctx.wheel_consumed = true;
        ctx.request_frame(FrameDemand::active);
      }
      if (ctx.motion != nullptr) {
        ctx.motion->snap_smooth(scroll_id, scroll_y);
      }
      origin_y = inner.y - scroll_y;
    }

    if (display.empty()) {
      const float ph_x = focused ? (inner.x + 3.0F) : inner.x;
      draw_text_baseline(ctx.dl,
                         ctx.atlas,
                         ph_x,
                         origin_y + fm.ascent,
                         placeholder,
                         font_size,
                         th.muted,
                         FontStyle::regular,
                         std::max(0.0F, inner.w - (ph_x - inner.x)),
                         true);
    } else {
      if (!sel_range.empty()) {
        struct LineSel {
          std::size_t line_idx{0U};
          float x0{0.0F};
          float x1{0.0F};
          float y0{0.0F};
          float y1{0.0F};
        };
        std::vector<LineSel> sel_lines;
        sel_lines.reserve(lines.size());
        const float dpr = std::max(ctx.dl.dpr(), 0.5F);
        const float min_px = 1.0F / dpr;
        const auto snap_px = [dpr](float v) noexcept -> float {
          return std::round(v * dpr) / dpr;
        };
        for (std::size_t li = 0; li < lines.size(); ++li) {
          const auto& ln = lines[li];
          const float line_y0 = origin_y + static_cast<float>(li) * fm.line_height;
          const float line_y1 = origin_y + static_cast<float>(li + 1U) * fm.line_height;
          if (line_y1 < inner.y - fm.line_height - 2.0F || line_y0 > inner.y + inner.h + fm.line_height + 2.0F) {
            continue;
          }
          const bool has_gap_after = (li + 1U < lines.size() && lines[li + 1U].byte_start > ln.byte_end);
          if (sel_range.start < ln.byte_end + (has_gap_after ? 1U : 0U) && sel_range.end > ln.byte_start) {
            const std::size_t s0 = std::max(sel_range.start, ln.byte_start);
            const std::size_t s1 = std::min(sel_range.end, ln.byte_end);
            const float sx0 = snap_px(
                inner.x + ctx.atlas.caret_x_for_offset(ln.text, s0 - ln.byte_start, font_size, FontStyle::regular));
            float raw_x1 =
                inner.x + ctx.atlas.caret_x_for_offset(ln.text, s1 - ln.byte_start, font_size, FontStyle::regular);
            if (sel_range.end > ln.byte_end && has_gap_after) {
              raw_x1 += 6.0F;
            }
            const float sx1 = snap_px(raw_x1);
            if (sx1 > sx0 + 0.25F) {
              sel_lines.push_back(LineSel{
                  .line_idx = li,
                  .x0 = sx0,
                  .x1 = std::max(sx0 + min_px, sx1),
                  .y0 = snap_px(line_y0),
                  .y1 = std::max(snap_px(line_y0) + min_px, snap_px(line_y1)),
              });
            }
          }
        }
        constexpr float kSelR = 3.0F;
        for (std::size_t si = 0; si < sel_lines.size(); ++si) {
          const LineSel& cur = sel_lines[si];
          if (cur.y1 < inner.y - 2.0F || cur.y0 > inner.y + inner.h + 2.0F) {
            continue;
          }
          float tl = kSelR;
          float tr = kSelR;
          float br = kSelR;
          float bl = kSelR;
          if (si > 0U && sel_lines[si - 1U].line_idx + 1U == cur.line_idx) {
            const LineSel& prev = sel_lines[si - 1U];
            if (prev.x1 > cur.x0 + 0.5F && prev.x0 < cur.x1 - 0.5F) {
              tl = std::clamp(prev.x0 - cur.x0, 0.0F, kSelR);
              tr = std::clamp(cur.x1 - prev.x1, 0.0F, kSelR);
            }
          }
          if (si + 1U < sel_lines.size() && cur.line_idx + 1U == sel_lines[si + 1U].line_idx) {
            const LineSel& next = sel_lines[si + 1U];
            if (next.x1 > cur.x0 + 0.5F && next.x0 < cur.x1 - 0.5F) {
              bl = std::clamp(next.x0 - cur.x0, 0.0F, kSelR);
              br = std::clamp(cur.x1 - next.x1, 0.0F, kSelR);
            }
          }
          ctx.dl.rect_radii(Rect{cur.x0, cur.y0, cur.x1 - cur.x0, cur.y1 - cur.y0}, tl, tr, br, bl, sel_color);
        }
      }

      for (std::size_t li = 0; li < lines.size(); ++li) {
        const auto& ln = lines[li];
        const float line_y = origin_y + static_cast<float>(li) * fm.line_height;
        const float baseline_y = line_y + fm.ascent;
        if (line_y + fm.line_height < inner.y - 2.0F || line_y > inner.y + inner.h + 2.0F) {
          continue;
        }

        draw_text_baseline(ctx.dl, ctx.atlas, inner.x, baseline_y, ln.text, font_size, th.text, FontStyle::regular);

        if (has_ime && !ime_range.empty() && ime_range.start < ln.byte_end && ime_range.end > ln.byte_start) {
          const std::size_t u0 = std::max(ime_range.start, ln.byte_start);
          const std::size_t u1 = std::min(ime_range.end, ln.byte_end);
          const float ux0 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, u0 - ln.byte_start, font_size, FontStyle::regular);
          const float ux1 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, u1 - ln.byte_start, font_size, FontStyle::regular);
          ctx.dl.rect(Rect{ux0, baseline_y + 2.0F, std::max(2.0F, ux1 - ux0), 1.6F}, 0.8F, th.accent);
        }
      }
    }

    if (focused && caret_line < lines.size()) {
      const auto& cl = lines[caret_line];
      const std::size_t local_off = caret_byte >= cl.byte_start ? (caret_byte - cl.byte_start) : 0U;
      const float cx = inner.x + ctx.atlas.caret_x_for_offset(cl.text, local_off, font_size, FontStyle::regular);
      const float cy = origin_y + static_cast<float>(caret_line) * fm.line_height;
      ctx.active_ime_rect = Rect{std::round(cx), std::round(cy + 1.0F), 2.0F, std::ceil(caret_h)};
      if (caret_visible) {
        ctx.dl.rect(Rect{std::round(cx), cy + 1.0F, 1.8F, caret_h}, 0.9F, th.accent);
      }
    }

    const auto hit_byte =
        [&ctx, &lines, has_ime, ime_range, raw_sel, text_sz = editor.size(), font_size, inner, origin_y, &fm](
            float mx,
            float my) -> std::size_t {
      if (lines.empty()) {
        return 0U;
      }
      const int max_row = static_cast<int>(lines.size()) - 1;
      const int row = std::clamp(static_cast<int>(std::floor((my - origin_y) / fm.line_height)), 0, max_row);
      const auto& ln = lines[static_cast<std::size_t>(row)];
      const std::size_t local = ctx.atlas.hit_test_x(ln.text, font_size, FontStyle::regular, mx - inner.x);
      return map_display_offset_to_text(ln.byte_start + local, has_ime, ime_range, raw_sel, text_sz);
    };
    handle_text_box_pointer(ctx, editor, id, hovered, on_focus, hit_byte);
  }

  ctx.pop_clip();
  ctx.add_context_menu(rect,
                       [&editor, focus_cb = on_focus, copy_cb = ctx.on_copy_text, paste_cb = ctx.on_paste_text]() {
                         const bool has_sel = editor.has_selection();
                         const bool has_text = !editor.empty();
                         return std::vector<ContextMenuItem>{
                             ContextMenuItem{
                                 .label = "Cut",
                                 .icon = IconKind::copy,
                                 .has_icon = false,
                                 .enabled = has_sel,
                                 .on_select =
                                     [&editor, focus_cb, copy_cb]() {
                                       if (focus_cb) {
                                         focus_cb();
                                       }
                                       if (editor.has_selection()) {
                                         if (copy_cb) {
                                           copy_cb(editor.selected_text());
                                         }
                                         editor.delete_selection();
                                       }
                                     },
                             },
                             ContextMenuItem{
                                 .label = "Copy",
                                 .icon = IconKind::copy,
                                 .has_icon = true,
                                 .enabled = has_sel,
                                 .on_select =
                                     [&editor, copy_cb]() {
                                       if (editor.has_selection() && copy_cb) {
                                         copy_cb(editor.selected_text());
                                       }
                                     },
                             },
                             ContextMenuItem{
                                 .label = "Paste",
                                 .has_icon = false,
                                 .enabled = static_cast<bool>(paste_cb),
                                 .on_select =
                                     [&editor, focus_cb, paste_cb]() {
                                       if (focus_cb) {
                                         focus_cb();
                                       }
                                       if (paste_cb) {
                                         const std::string clip = paste_cb();
                                         if (!clip.empty()) {
                                           editor.paste(clip);
                                         }
                                       }
                                     },
                             },
                             ContextMenuItem{
                                 .label = "Select All",
                                 .has_icon = false,
                                 .enabled = has_text,
                                 .separator_before = true,
                                 .on_select =
                                     [&editor, focus_cb]() {
                                       if (focus_cb) {
                                         focus_cb();
                                       }
                                       editor.select_all();
                                     },
                             },
                         };
                       });
  ctx.add_hit(rect, std::move(on_focus), CursorKind::ibeam);
}

void draw_search_input(UiCtx& ctx,
                       Rect rect,
                       TextEditor& editor,
                       std::uint64_t id,
                       std::string_view placeholder,
                       bool focused,
                       std::function<void()> on_focus) {
  if (rect.w <= 20.0F || rect.h <= 16.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const float radius = std::min(10.0F, rect.h * 0.5F);

  const float focus_t = ctx.smooth(widget_id("search_focus", id), focused ? 1.0F : 0.0F, 18.0F);
  const float hover_t = ctx.smooth(widget_id("search_hover", id), hovered ? 1.0F : 0.0F, 18.0F);

  const Color bg = th.fill(1.05F + 0.55F * hover_t + 0.30F * focus_t);
  const Color ring = th.accent.with_alpha(0.55F * focus_t);
  ctx.dl.rect(rect, radius, bg, ring, focus_t > 0.01F ? 1.5F : 0.0F);

  ctx.dl.icon(IconKind::search, rect.x + 14.0F, rect.center_y(), 13.5F, lerp_color(th.muted, th.accent, focus_t));

  // Full search bar background click focuses the field; inner text box and clear button stack above it.
  ctx.add_hit(rect, on_focus, CursorKind::ibeam);

  const bool show_clear = !editor.empty();
  const float right_reserve = show_clear ? 28.0F : 8.0F;
  const Rect text_rect{rect.x + 26.0F, rect.y, std::max(8.0F, rect.w - 26.0F - right_reserve), rect.h};
  draw_text_box(ctx, text_rect, editor, id, placeholder, focused, std::move(on_focus), type::ui, true);

  if (show_clear) {
    const Rect clear_btn{rect.x + rect.w - 24.0F, rect.center_y() - 9.0F, 18.0F, 18.0F};
    draw_icon_button(ctx, clear_btn, IconKind::close, [&editor]() { editor.clear(); }, "Clear", false, 10.5F, 9.0F);
  }
}

}  // namespace orangutan::vkui
