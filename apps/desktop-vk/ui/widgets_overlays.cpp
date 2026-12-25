#include "ui/widgets.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace orangutan::vkui {

void draw_select_popover(UiCtx& ctx,
                         Rect anchor,
                         std::span<const std::string> options,
                         std::string_view selected,
                         std::function<void(std::string)> on_select,
                         std::function<void()> on_close,
                         std::uint64_t id) {
  if (options.empty()) {
    return;
  }
  const Theme& th = ctx.theme;
  const std::uint64_t pop_id = (id != 0ULL) ? id : fallback_pos_id("select_pop", anchor.x, anchor.y);

  // Full-window transparent click catcher behind popover to dismiss on click-outside.
  ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h}, on_close, CursorKind::arrow);

  constexpr float kRowH = 30.0F;
  constexpr float kPad = 5.0F;
  constexpr float kMenuRadius = 11.0F;
  const float menu_w = std::max(anchor.w, 196.0F);
  const float content_h = kPad * 2.0F + static_cast<float>(options.size()) * kRowH;
  const float menu_h = std::min(260.0F, content_h);
  const float max_scroll = std::max(0.0F, content_h - menu_h);
  const float menu_x = std::round(std::clamp(anchor.x, 8.0F, std::max(8.0F, ctx.logical_w - menu_w - 8.0F)));
  bool opens_above = false;
  float menu_y = anchor.y + anchor.h + 4.0F;
  if (menu_y + menu_h > ctx.logical_h - 10.0F && anchor.y - menu_h - 4.0F >= 10.0F) {
    menu_y = anchor.y - menu_h - 4.0F;
    opens_above = true;
  }
  const std::uint64_t open_id = widget_id("selpop.open", pop_id);
  const bool freshly_opened = (ctx.motion != nullptr) && !ctx.motion->contains_spring(open_id);
  const float open_t = std::clamp(ctx.spring(open_id, 1.0F, kSpringCrisp, false), 0.0F, 1.0F);
  const float glide_y = (opens_above ? 1.0F : -1.0F) * (1.0F - open_t) * 5.0F;
  const Rect menu{menu_x, std::round(menu_y + glide_y), menu_w, menu_h};

  float scroll_y = 0.0F;
  if (max_scroll > 0.5F && ctx.motion != nullptr) {
    const std::uint64_t scroll_id = widget_id("selpop.scroll", pop_id);
    if (freshly_opened) {
      for (std::size_t i = 0U; i < options.size(); ++i) {
        if (options[i] == selected) {
          const float sel_top = static_cast<float>(i) * kRowH;
          if (sel_top + kRowH > menu_h - kPad * 2.0F) {
            scroll_y = std::clamp(sel_top - (menu_h - kRowH) * 0.5F, 0.0F, max_scroll);
          }
          break;
        }
      }
      ctx.motion->snap_smooth(scroll_id, scroll_y);
    } else {
      scroll_y = std::clamp(ctx.motion->peek_smooth(scroll_id).value_or(0.0F), 0.0F, max_scroll);
    }
    if (ctx.is_hovered(menu) && std::abs(ctx.wheel_dy) > 1e-4F) {
      scroll_y = std::clamp(scroll_y - ctx.wheel_dy * 36.0F, 0.0F, max_scroll);
      ctx.wheel_consumed = true;
      ctx.request_frame(FrameDemand::active);
    }
    ctx.motion->snap_smooth(scroll_id, scroll_y);
  }

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, menu, kMenuRadius, ElevationTier::popover);
  ctx.add_hit(menu, {}, CursorKind::arrow);

  ctx.push_clip(menu.inset(1.0F, 1.0F));
  const float row_r = concentric_radius(kMenuRadius, kPad);
  const float scroll_gutter = max_scroll > 0.5F ? 6.0F : 0.0F;
  float ry = menu.y + kPad - scroll_y;
  for (std::size_t i = 0U; i < options.size(); ++i) {
    if (ry + kRowH >= menu.y && ry <= menu.bottom()) {
      const std::string& opt = options[i];
      const Rect row{menu.x + kPad, ry, menu.w - kPad * 2.0F - scroll_gutter, kRowH};
      const bool is_sel = (opt == selected);
      const bool hov = ctx.is_hovered(row);
      const float hov_t = ctx.smooth(widget_id("selpop.row", hash_mix(pop_id, i)), hov ? 1.0F : 0.0F, 22.0F);
      if (is_sel) {
        ctx.dl.rect(row, row_r, th.accent_soft);
      } else if (hov_t > 0.01F) {
        ctx.dl.rect(row, row_r, th.hover.with_alpha(hov_t));
      }

      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           row.x + 10.0F,
                           row.y,
                           row.h,
                           opt,
                           type::ui,
                           is_sel ? th.accent : th.text,
                           is_sel ? FontStyle::semibold : FontStyle::regular,
                           std::max(24.0F, row.w - 34.0F),
                           true);
      if (is_sel) {
        ctx.dl.icon(IconKind::check, row.x + row.w - 13.0F, row.center_y(), 12.0F, th.accent);
      }
      ctx.add_hit(
          row,
          [on_select, on_close, opt]() {
            if (on_select) {
              on_select(opt);
            }
            if (on_close) {
              on_close();
            }
          },
          CursorKind::pointer);
    }
    ry += kRowH;
  }

  if (max_scroll > 0.5F) {
    const float track_y = menu.y + 6.0F;
    const float track_h = std::max(16.0F, menu.h - 12.0F);
    const float thumb_h = std::clamp((menu.h / content_h) * track_h, 20.0F, track_h * 0.85F);
    const float thumb_y = track_y + (scroll_y / max_scroll) * (track_h - thumb_h);
    ctx.dl.rect(Rect{menu.right() - 5.0F, thumb_y, 3.0F, thumb_h}, 1.5F, th.scrollbar);
  }
  ctx.pop_clip();
  ctx.dl.set_opacity(prev_op);
}

void draw_tooltip_overlay(UiCtx& ctx) {
  constexpr std::uint64_t kTooltipRiseId = widget_id("overlay.tooltip.rise");
  constexpr std::uint64_t kTooltipAlphaId = widget_id("overlay.tooltip.alpha");
  constexpr std::uint64_t kTooltipXId = widget_id("overlay.tooltip.x");
  constexpr std::uint64_t kTooltipYId = widget_id("overlay.tooltip.y");
  constexpr std::uint64_t kTooltipDwellId = widget_id("overlay.tooltip.dwell");
  constexpr std::uint64_t kTooltipLastReadyTimeId = widget_id("overlay.tooltip.last_ready_t");
  constexpr float kWarmCooldownSec = 0.36F;

  const bool has_tip = ctx.pending_tooltip.has_value() && !ctx.pending_tooltip->text.empty();
  const float dwell_sec = ctx.dwell(kTooltipDwellId, has_tip, 0.34F);
  bool warm = false;
  if (ctx.motion != nullptr) {
    if (const auto last_t = ctx.motion->peek_smooth(kTooltipLastReadyTimeId); last_t.has_value()) {
      warm = (ctx.time_sec >= *last_t && (ctx.time_sec - *last_t) <= kWarmCooldownSec);
    }
  } else {
    warm = true;
  }
  const bool ready = has_tip && (dwell_sec >= 0.30F || warm);
  if (ready && ctx.motion != nullptr) {
    // Timestamp cooldown avoids keeping MotionStore active during idle hover-exit decay.
    ctx.motion->snap_smooth(kTooltipLastReadyTimeId, ctx.time_sec);
  }

  if (!ready) {
    if (ctx.motion != nullptr) {
      if (ctx.motion->contains_spring(kTooltipRiseId)) {
        static_cast<void>(ctx.motion->spring(kTooltipRiseId, 0.0F, kSpringGentle, true));
      }
      if (ctx.motion->contains_smooth(kTooltipAlphaId)) {
        static_cast<void>(ctx.motion->smooth(kTooltipAlphaId, 0.0F, 24.0F, true));
      }
    }
    return;
  }
  const TooltipRequest& tip = *ctx.pending_tooltip;
  constexpr float kFontSize = type::label;
  constexpr float kPadX = 9.0F;
  constexpr float kHeight = 26.0F;
  const float tw = ctx.atlas.measure_text(tip.text, kFontSize, FontStyle::medium);
  const float w = std::min(std::ceil(tw + kPadX * 2.0F), std::max(80.0F, std::min(300.0F, ctx.logical_w - 16.0F)));

  float target_x = tip.anchor.center_x() - w * 0.5F;
  target_x = std::clamp(target_x, 8.0F, std::max(8.0F, ctx.logical_w - w - 8.0F));

  bool placed_above = true;
  float target_y = tip.anchor.y - kHeight - 7.0F;
  if (target_y < 8.0F) {
    placed_above = false;
    target_y = tip.anchor.y + tip.anchor.h + 7.0F;
  }
  target_y = std::clamp(target_y, 8.0F, std::max(8.0F, ctx.logical_h - kHeight - 8.0F));

  float draw_x = target_x;
  float draw_y = target_y;
  float alpha = 1.0F;
  if (ctx.motion != nullptr) {
    const bool emerging = ctx.motion->peek_smooth(kTooltipAlphaId).value_or(0.0F) < 0.08F;
    if (emerging) {
      ctx.motion->snap_spring(kTooltipXId, target_x);
      ctx.motion->snap_spring(kTooltipYId, target_y);
    }
    const float rise_t = ctx.motion->spring(kTooltipRiseId, 1.0F, kSpringGentle, false);
    alpha = std::clamp(ctx.motion->smooth(kTooltipAlphaId, 1.0F, 22.0F, false), 0.0F, 1.0F);
    draw_x = ctx.motion->spring(kTooltipXId, target_x, kSpringCrisp, true);
    const float base_y = ctx.motion->spring(kTooltipYId, target_y, kSpringCrisp, true);
    draw_y = base_y + (placed_above ? 1.0F : -1.0F) * (1.0F - rise_t) * 6.0F;
  }
  if (alpha <= 0.002F) {
    return;
  }

  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * alpha);

  const Rect box{std::round(draw_x), std::round(draw_y), w, kHeight};
  const Theme& th = ctx.theme;
  const Color bg = th.dark ? th.raised : hex(0x18181B, 0.96F);
  const Color border = th.dark ? th.surface_edge(1.3F) : hex(0xFFFFFF, 0.10F);
  const Color fg = th.dark ? th.text : hex(0xFFFFFF);

  draw_elevated_surface(ctx, box, 7.0F, ElevationTier::popover, bg, border);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       box.x + kPadX,
                       box.y,
                       box.h,
                       tip.text,
                       kFontSize,
                       fg,
                       FontStyle::medium,
                       std::max(0.0F, box.w - kPadX * 2.0F),
                       true);

  ctx.dl.set_opacity(prev_opacity);
}

void draw_toast_overlay(UiCtx& ctx) {
  constexpr std::uint64_t kToastRiseId = widget_id("overlay.toast.rise");
  constexpr std::uint64_t kToastAlphaId = widget_id("overlay.toast.alpha");

  if (ctx.toast_text.empty() || ctx.toast_timer <= 0.0F) {
    if (ctx.motion != nullptr) {
      ctx.motion->snap_spring(kToastRiseId, 0.0F);
      ctx.motion->snap_smooth(kToastAlphaId, 0.0F);
    }
    return;
  }

  constexpr float kExitWindow = 0.38F;
  const bool exiting = ctx.toast_timer <= kExitWindow;
  const float exit_u = std::clamp(ctx.toast_timer / kExitWindow, 0.0F, 1.0F);
  const float exit_alpha = exit_u * exit_u * (3.0F - 2.0F * exit_u);

  constexpr float kRestY = kTopDragBandHeight + 10.0F;
  float alpha = std::clamp(ctx.toast_timer / 0.35F, 0.0F, 1.0F);
  float toast_y = kRestY;
  if (ctx.motion != nullptr) {
    const float rise_t = ctx.motion->spring(kToastRiseId, exiting ? 0.0F : 1.0F, kSpringGentle, false);
    const float enter_alpha =
        std::clamp(ctx.motion->smooth(kToastAlphaId, exiting ? 0.0F : 1.0F, exiting ? 14.0F : 20.0F, false),
                   0.0F,
                   1.0F);
    alpha = std::min(enter_alpha, exit_alpha);
    toast_y = kRestY - (1.0F - rise_t) * 12.0F;
  }
  if (alpha <= 0.002F) {
    return;
  }

  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * alpha);

  constexpr float kFontSize = type::ui;
  constexpr float kHeight = 36.0F;
  constexpr float kPadLeft = 28.0F;
  constexpr float kPadRight = 14.0F;
  const bool has_action = !ctx.toast_action_label.empty() && static_cast<bool>(ctx.toast_action_cb);
  const float act_tw =
      has_action ? ctx.atlas.measure_text(ctx.toast_action_label, type::label, FontStyle::semibold) : 0.0F;
  const float act_w = has_action ? std::ceil(act_tw + 18.0F) : 0.0F;
  const float act_gap = has_action ? 10.0F : 0.0F;
  const float tw = ctx.atlas.measure_text(ctx.toast_text, kFontSize, FontStyle::medium);
  const float max_w = std::max(140.0F, ctx.logical_w - 48.0F);
  const float w = std::min(std::ceil(tw + kPadLeft + kPadRight + act_gap + act_w), max_w);
  const Rect box{std::round((ctx.logical_w - w) * 0.5F), std::round(toast_y), w, kHeight};

  const Theme& th = ctx.theme;
  draw_elevated_surface(ctx, box, 18.0F, ElevationTier::toast);
  ctx.add_hit(box, {}, CursorKind::arrow);
  ctx.dl.circle(box.x + 15.0F, box.center_y(), 3.5F, th.accent);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       box.x + kPadLeft,
                       box.y,
                       box.h,
                       ctx.toast_text,
                       kFontSize,
                       th.text,
                       FontStyle::medium,
                       std::max(0.0F, box.w - kPadLeft - kPadRight - act_gap - act_w),
                       true);

  if (has_action && alpha > 0.35F) {
    const Rect act_btn{box.right() - 6.0F - act_w, box.center_y() - 12.0F, act_w, 24.0F};
    const bool hov = ctx.is_hovered(act_btn);
    const float hov_t = ctx.smooth(widget_id("overlay.toast.act"), hov ? 1.0F : 0.0F, 20.0F);
    ctx.dl.pill(act_btn, lerp_color(th.accent_soft, th.accent, hov_t * 0.18F));
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         act_btn.x + (act_btn.w - act_tw) * 0.5F,
                         act_btn.y,
                         act_btn.h,
                         ctx.toast_action_label,
                         type::label,
                         th.accent,
                         FontStyle::semibold);
    ctx.add_hit(act_btn, ctx.toast_action_cb, CursorKind::pointer);
  }

  ctx.dl.set_opacity(prev_opacity);
}

void draw_context_menu_overlay(UiCtx& ctx,
                               float anchor_x,
                               float anchor_y,
                               std::span<const ContextMenuItem> items,
                               std::function<void()> on_close) {
  if (items.empty()) {
    return;
  }
  const Theme& th = ctx.theme;
  constexpr float kRowH = 28.0F;
  constexpr float kSepH = 9.0F;
  constexpr float kPad = 5.0F;

  float max_lbl_w = 112.0F;
  float total_h = kPad * 2.0F;
  for (std::size_t i = 0U; i < items.size(); ++i) {
    if (items[i].separator_before && i > 0U) {
      total_h += kSepH;
    }
    max_lbl_w = std::max(max_lbl_w, ctx.atlas.measure_text(items[i].label, type::label, FontStyle::medium) + 46.0F);
    total_h += kRowH;
  }
  const float menu_w = std::clamp(std::ceil(max_lbl_w), 156.0F, 240.0F);
  const float max_vis_h = std::max(40.0F, ctx.logical_h - 16.0F);
  const float menu_h = std::min(total_h, max_vis_h);
  const float max_scroll = std::max(0.0F, total_h - menu_h);
  const float mx = std::clamp(std::round(anchor_x), 8.0F, std::max(8.0F, ctx.logical_w - menu_w - 8.0F));
  const float my = std::clamp(std::round(anchor_y), 8.0F, std::max(8.0F, ctx.logical_h - menu_h - 8.0F));
  const Rect box{mx, my, menu_w, menu_h};
  const std::uint64_t menu_scope_id = fallback_pos_id("ctxmenu", anchor_x, anchor_y);

  float scroll_y = 0.0F;
  if (max_scroll > 0.5F && ctx.motion != nullptr) {
    const std::uint64_t scroll_id = widget_id("ctxmenu.scroll", menu_scope_id);
    scroll_y = std::clamp(ctx.motion->peek_smooth(scroll_id).value_or(0.0F), 0.0F, max_scroll);
    if (ctx.is_hovered(box) && std::abs(ctx.wheel_dy) > 1e-4F) {
      scroll_y = std::clamp(scroll_y - ctx.wheel_dy * 36.0F, 0.0F, max_scroll);
      ctx.wheel_consumed = true;
      ctx.request_frame(FrameDemand::active);
    }
    ctx.motion->snap_smooth(scroll_id, scroll_y);
  }

  ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h}, on_close, CursorKind::arrow);
  draw_elevated_surface(ctx, box, 10.0F, ElevationTier::popover, th.raised);
  ctx.add_hit(box, {}, CursorKind::arrow);

  ctx.push_clip(box.inset(1.0F, 1.0F));
  float y = box.y + kPad - scroll_y;
  for (std::size_t i = 0U; i < items.size(); ++i) {
    const ContextMenuItem& item = items[i];
    if (item.separator_before && i > 0U) {
      if (y + kSepH >= box.y && y <= box.bottom()) {
        ctx.dl.line(box.x + 10.0F, y + kSepH * 0.5F, box.right() - 10.0F, y + kSepH * 0.5F, 1.0F, th.line_soft);
      }
      y += kSepH;
    }
    if (y + kRowH >= box.y && y <= box.bottom()) {
      const Rect row{box.x + kPad, y, box.w - kPad * 2.0F, kRowH};
      const bool hov = item.enabled && ctx.is_hovered(row);
      const std::uint64_t row_id = hash_mix(menu_scope_id, hash_mix(i, widget_id(item.label)));
      const float hov_t = ctx.smooth(row_id, hov ? 1.0F : 0.0F, 22.0F);
      if (hov_t > 0.005F) {
        const Color bg = item.destructive ? th.red_soft.with_alpha(hov_t) : th.hover.with_alpha(hov_t * 0.85F);
        ctx.dl.rect(row, 6.0F, bg);
      }
      const Color fg = !item.enabled ? th.muted : (item.destructive ? th.red : th.text);
      if (item.has_icon) {
        ctx.dl.icon(item.icon, row.x + 14.0F, row.center_y(), 12.5F, fg);
      }
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           row.x + (item.has_icon ? 28.0F : 12.0F),
                           row.y,
                           row.h,
                           item.label,
                           type::label,
                           fg,
                           FontStyle::medium,
                           std::max(32.0F, row.w - (item.has_icon ? 36.0F : 20.0F)),
                           true);
      if (item.enabled) {
        ctx.add_hit(
            row,
            [act = item.on_select, close = on_close]() {
              if (close) {
                close();
              }
              if (act) {
                act();
              }
            },
            CursorKind::pointer);
      }
    }
    y += kRowH;
  }
  ctx.pop_clip();
}

}  // namespace orangutan::vkui
