#include "view/window_chrome.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

#include "ui/widgets.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");

}  // namespace

void draw_brand_mark(UiCtx& ctx, Rect rect, float focus_t) {
  if (rect.w <= 2.0F || rect.h <= 2.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float r = std::round(std::min(rect.w, rect.h) * 0.28F);
  const Color top_col = lerp_color(th.muted, kBrandOrangeLight, 0.40F + 0.60F * focus_t);
  const Color bot_col = lerp_color(th.muted, kBrandOrange, 0.40F + 0.60F * focus_t);
  ctx.dl.rect_gradient(rect, r, top_col, bot_col);
  const float ring_r = std::min(rect.w, rect.h) * 0.265F;
  const float ring_thick = std::max(1.7F, std::min(rect.w, rect.h) * 0.105F);
  ctx.dl.ring(rect.center_x(), rect.center_y(), ring_r, ring_thick, hex(0xFFFFFF, 0.72F + 0.28F * focus_t));
}

void draw_window_controls(UiCtx& ctx, Rect header, const WindowChromeCallbacks& cbs, bool draw_separator) {
  if (header.w < kWindowControlsReserve || header.h <= 16.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float focus_t = ctx.smooth(kWindowFocusId, cbs.window_focused ? 1.0F : 0.0F, 16.0F);
  const Color idle_ink = lerp_color(th.muted, th.subtext, focus_t);

  constexpr float kBtnW = 30.0F;
  constexpr float kBtnH = 26.0F;
  constexpr float kGap = 2.0F;
  constexpr float kRightPad = 8.0F;
  const float btn_y = header.y + std::round((header.h - kBtnH) * 0.5F);
  const Rect close_r{header.x + header.w - kRightPad - kBtnW, btn_y, kBtnW, kBtnH};
  const Rect max_r{close_r.x - kGap - kBtnW, btn_y, kBtnW, kBtnH};
  const Rect min_r{max_r.x - kGap - kBtnW, btn_y, kBtnW, kBtnH};

  if (draw_separator) {
    const float sep_x = std::floor(min_r.x - 8.0F) + 0.5F;
    ctx.dl.line(sep_x, header.center_y() - 7.0F, sep_x, header.center_y() + 7.0F, 1.0F, th.line);
  }

  auto draw_btn = [&ctx, &th, idle_ink](Rect rect,
                                        IconKind icon,
                                        float icon_size,
                                        std::uint64_t id,
                                        bool danger,
                                        std::string_view tooltip,
                                        const std::function<void()>& on_click) {
    const bool hovered = ctx.is_hovered(rect);
    const bool pressed = hovered && ctx.mouse_down;
    const float hov_t = ctx.smooth(widget_id("win.ctl.hov", id), hovered ? 1.0F : 0.0F, 22.0F);
    const float prs_t = ctx.smooth(widget_id("win.ctl.prs", id), pressed ? 1.0F : 0.0F, 28.0F);
    const float drawn_icon = icon_size * (1.0F - 0.06F * prs_t);

    if (danger) {
      const Color danger_fill = lerp_color(hex(0xE5484D), hex(0xCC3B40), prs_t);
      if (hov_t > 0.005F) {
        ctx.dl.rect(rect, 7.0F, danger_fill.with_alpha(hov_t));
      }
      const Color fg = lerp_color(idle_ink, hex(0xFFFFFF), hov_t);
      ctx.dl.icon(icon, rect.center_x(), rect.center_y(), drawn_icon, fg);
    } else {
      if (hov_t > 0.005F) {
        ctx.dl.rect(rect, 7.0F, th.fill(1.30F * hov_t + 0.55F * prs_t));
      }
      const Color fg = lerp_color(idle_ink, th.text, std::max(hov_t, prs_t));
      ctx.dl.icon(icon, rect.center_x(), rect.center_y(), drawn_icon, fg);
    }

    if (hovered && !tooltip.empty()) {
      ctx.set_tooltip(rect, std::string{tooltip});
    }
    ctx.add_hit(rect, on_click, CursorKind::pointer);
  };

  draw_btn(min_r, IconKind::window_min, 11.5F, 1ULL, false, "Minimize", cbs.on_minimize);
  draw_btn(max_r,
           cbs.window_maximized ? IconKind::window_restore : IconKind::window_max,
           11.0F,
           2ULL,
           false,
           cbs.window_maximized ? "Restore" : "Maximize",
           cbs.on_toggle_maximize);
  draw_btn(close_r, IconKind::close, 11.5F, 3ULL, true, "Close", cbs.on_close);
}

float draw_header_sidebar_toggle(UiCtx& ctx,
                                 Rect header,
                                 bool show_toggle,
                                 bool sidebar_open,
                                 std::function<void()> on_toggle,
                                 std::uint64_t btn_id) {
  const float t = std::clamp(ctx.smooth(kHeaderSidebarToggleId, show_toggle ? 1.0F : 0.0F, 22.0F), 0.0F, 1.0F);
  if (t > 0.02F) {
    constexpr float kBtn = 28.0F;
    const Rect btn{header.x + 10.0F, header.y + std::round((header.h - kBtn) * 0.5F), kBtn, kBtn};
    const float prev_op = ctx.dl.opacity();
    ctx.dl.set_opacity(prev_op * t);
    if (show_toggle) {
      draw_icon_button(ctx,
                       btn,
                       IconKind::sidebar_left,
                       std::move(on_toggle),
                       sidebar_open ? "Hide sidebar (Ctrl+B)" : "Show sidebar (Ctrl+B)",
                       false,
                       14.5F,
                       7.0F,
                       btn_id);
    } else {
      ctx.dl.icon(IconKind::sidebar_left, btn.center_x(), btn.center_y(), 14.5F, ctx.theme.subtext);
    }
    ctx.dl.set_opacity(prev_op);
  }
  return std::round(t * 34.0F);
}

}  // namespace orangutan::vkui
