#include "view/titlebar.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

#include "ui/widgets.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kTitlebarResizeMargin = 6.0F;
constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");
constexpr std::uint64_t kTitlebarWordmarkId = widget_id("titlebar.wordmark_t");
constexpr std::uint64_t kTitlebarPillWId = widget_id("titlebar.pill_w");

}  // namespace

bool TitlebarState::is_drag_point(float x, float y, float logical_w, bool modal_open, bool maximized) const noexcept {
  if (modal_open || y < 0.0F || y >= kTitlebarHeight) {
    return false;
  }
  if (logical_w > 0.0F && (x < 0.0F || x >= logical_w)) {
    return false;
  }
  if (!maximized) {
    if (y < kTitlebarResizeMargin || x < kTitlebarResizeMargin) {
      return false;
    }
    if (logical_w > 0.0F && x >= logical_w - kTitlebarResizeMargin) {
      return false;
    }
  }
  if (search_rect.w > 0.0F && search_rect.contains(x, y)) {
    return false;
  }
  if (controls_rect.w > 0.0F && controls_rect.contains(x, y)) {
    return false;
  }
  return true;
}

void render_titlebar(UiCtx& ctx, Rect area, TitlebarState& state, const TitlebarCallbacks& cbs) {
  if (area.w <= 0.0F || area.h <= 0.0F) {
    state.search_rect = Rect{};
    state.controls_rect = Rect{};
    return;
  }

  const Theme& th = ctx.theme;
  const float focus_t = ctx.smooth(kWindowFocusId, cbs.window_focused ? 1.0F : 0.0F, 16.0F);
  const float chrome_alpha = 0.66F + 0.34F * focus_t;
  ctx.dl.rect(area, 0.0F, th.bg);

  // Left: luminous 20x20 indigo squircle aligned over the rail center + crisp Orangutan wordmark
  constexpr float kBrandSize = 20.0F;
  const Rect brand{area.x + std::round((kRailWidth - kBrandSize) * 0.5F),
                   area.y + std::round((area.h - kBrandSize) * 0.5F),
                   kBrandSize,
                   kBrandSize};
  const Color brand_accent = lerp_color(th.muted, th.accent, 0.35F + 0.65F * focus_t);
  ctx.dl.rect_gradient(brand, 6.0F, lerp_color(brand_accent, hex(0xFFFFFF), th.dark ? 0.14F : 0.10F), brand_accent);
  ctx.dl.ring(brand.center_x(), brand.center_y(), 5.3F, 2.1F, th.on_accent.with_alpha(chrome_alpha));

  float left_end_x = brand.x + brand.w + 10.0F;
  const float wordmark_t = ctx.smooth(kTitlebarWordmarkId, area.w >= 540.0F ? 1.0F : 0.0F, 18.0F);
  if (wordmark_t > 0.01F) {
    const float wordmark_x = brand.x + brand.w + 9.0F - (1.0F - wordmark_t) * 6.0F;
    const Color wm_col = lerp_color(th.muted, th.text, 0.35F + 0.65F * focus_t).with_alpha(wordmark_t);
    const float wordmark_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                            wordmark_x,
                                                            area.y,
                                                            area.h,
                                                            "Orangutan",
                                                            type::ui,
                                                            wm_col,
                                                            FontStyle::semibold);
    left_end_x = brand.x + brand.w + 10.0F + (wordmark_w + 8.0F) * wordmark_t;
  }

  // Right: 3 rounded native-feel SDF window control buttons (Minimize, Maximize/Restore, Close)
  constexpr float kWinBtnW = 36.0F;
  constexpr float kWinBtnH = 28.0F;
  constexpr float kWinGap = 4.0F;
  constexpr float kRightPad = 8.0F;
  const float win_y = area.y + std::round((area.h - kWinBtnH) * 0.5F);
  const Rect close_rect{area.x + area.w - kRightPad - kWinBtnW, win_y, kWinBtnW, kWinBtnH};
  const Rect max_rect{close_rect.x - kWinGap - kWinBtnW, win_y, kWinBtnW, kWinBtnH};
  const Rect min_rect{max_rect.x - kWinGap - kWinBtnW, win_y, kWinBtnW, kWinBtnH};
  state.controls_rect = Rect{min_rect.x - 4.0F, area.y, (area.x + area.w) - (min_rect.x - 4.0F), area.h};

  const Color win_idle_ink = lerp_color(th.muted, th.subtext, focus_t);

  auto draw_win_button = [&ctx, &th, win_idle_ink](Rect rect,
                                                   IconKind icon,
                                                   float icon_size,
                                                   std::uint64_t id,
                                                   bool danger,
                                                   std::string_view tooltip,
                                                   std::function<void()> on_click) {
    const bool hovered = ctx.is_hovered(rect);
    const bool pressed = hovered && ctx.mouse_down;
    const float hover_t = ctx.smooth(widget_id("titlebar.hov", id), hovered ? 1.0F : 0.0F, 22.0F);
    const float press_t = ctx.smooth(widget_id("titlebar.prs", id), pressed ? 1.0F : 0.0F, 28.0F);
    const float drawn_icon = icon_size * (1.0F - 0.06F * press_t);

    if (danger) {
      const Color danger_fill = lerp_color(hex(0xE5484D), hex(0xCC3B40), press_t);
      if (hover_t > 0.005F) {
        ctx.dl.rect(rect, 7.0F, danger_fill.with_alpha(hover_t));
      }
      const Color fg = lerp_color(win_idle_ink, hex(0xFFFFFF), hover_t);
      ctx.dl.icon(icon, rect.center_x(), rect.center_y(), drawn_icon, fg);
    } else {
      if (hover_t > 0.005F) {
        ctx.dl.rect(rect, 7.0F, th.fill(1.35F * hover_t + 0.55F * press_t));
      }
      const Color fg = lerp_color(win_idle_ink, th.text, std::max(hover_t, press_t));
      ctx.dl.icon(icon, rect.center_x(), rect.center_y(), drawn_icon, fg);
    }

    if (hovered && !tooltip.empty()) {
      ctx.set_tooltip(rect, std::string{tooltip});
    }
    ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
  };

  draw_win_button(min_rect, IconKind::window_min, 12.0F, 1ULL, false, "Minimize", cbs.on_minimize);
  draw_win_button(max_rect,
                  cbs.window_maximized ? IconKind::window_restore : IconKind::window_max,
                  11.5F,
                  2ULL,
                  false,
                  cbs.window_maximized ? "Restore" : "Maximize",
                  cbs.on_toggle_maximize);
  draw_win_button(close_rect, IconKind::close, 12.0F, 3ULL, true, "Close", cbs.on_close);

  // Center: fluid borderless tonal Quick Command capsule (Lyren-style soft pill on outer chrome)
  const float max_pill_w = std::max(0.0F, min_rect.x - left_end_x - 24.0F);
  const float ideal_pill_w = std::clamp(std::round(area.w * 0.28F), 220.0F, 400.0F);
  const float target_pill_w = std::min(ideal_pill_w, max_pill_w);
  const float anim_pill_w = ctx.spring_px(kTitlebarPillWId, target_pill_w, kSpringResize, true);
  const float pill_w = std::min(std::round(anim_pill_w), max_pill_w);
  if (pill_w >= 112.0F) {
    constexpr float kPillH = 28.0F;
    const float ideal_x = area.x + std::round((area.w - pill_w) * 0.5F);
    const float pill_x = std::clamp(ideal_x, left_end_x + 12.0F, min_rect.x - 12.0F - pill_w);
    const float pill_y = area.y + std::round((area.h - kPillH) * 0.5F);
    const Rect pill{pill_x, pill_y, pill_w, kPillH};
    state.search_rect = pill;

    const bool hovered = ctx.is_hovered(pill);
    const bool pressed = hovered && ctx.mouse_down;
    const float hover_t = ctx.smooth(widget_id("titlebar.search.hov"), hovered ? 1.0F : 0.0F, 20.0F);
    const float press_t = ctx.smooth(widget_id("titlebar.search.prs"), pressed ? 1.0F : 0.0F, 28.0F);
    const float active_t = std::max(hover_t, cbs.palette_open ? 0.85F : 0.0F);

    const Rect draw_pill = press_t > 0.01F ? pill.inset(0.4F * press_t, 0.4F * press_t) : pill;
    const Color pill_bg = th.fill(1.05F + 0.75F * active_t + 0.35F * press_t);
    ctx.dl.rect(draw_pill, draw_pill.h * 0.5F, pill_bg);

    const Color icon_col = lerp_color(th.muted, cbs.palette_open ? th.accent : th.subtext, active_t);
    ctx.dl.icon(IconKind::search, draw_pill.x + 15.0F, draw_pill.center_y(), 12.5F, icon_col);

    const bool show_hint = draw_pill.w >= 176.0F;
    float hint_reserve = 12.0F;
    if (show_hint) {
      constexpr std::string_view kShortcut = "Ctrl+K";
      const float kw = ctx.atlas.measure_text(kShortcut, type::meta, FontStyle::mono);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     draw_pill.right() - 12.0F - kw,
                                     draw_pill.y,
                                     draw_pill.h,
                                     kShortcut,
                                     type::meta,
                                     th.muted.with_alpha(0.72F),
                                     FontStyle::mono);
      hint_reserve = kw + 22.0F;
    }
    const float label_max_w = std::max(24.0F, draw_pill.w - 30.0F - hint_reserve);
    const std::string_view prompt = draw_pill.w >= 240.0F ? "Search or jump to…" : "Search…";
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   draw_pill.x + 29.0F,
                                   draw_pill.y,
                                   draw_pill.h,
                                   prompt,
                                   type::label,
                                   lerp_color(th.muted, th.subtext, hover_t * 0.65F),
                                   FontStyle::regular,
                                   label_max_w,
                                   true);

    if (hovered) {
      ctx.set_tooltip(pill, "Command Palette (Ctrl+K)");
    }
    ctx.add_hit(pill, cbs.on_open_palette, CursorKind::pointer);
  } else {
    state.search_rect = Rect{};
  }

  // Double-clicking empty titlebar area toggles maximize cleanly
  if (cbs.double_clicked && ctx.active_drag_id == 0ULL &&
      state.is_drag_point(ctx.mouse_x, ctx.mouse_y, ctx.logical_w, cbs.palette_open)) {
    if (cbs.on_toggle_maximize) {
      cbs.on_toggle_maximize();
    }
  }
}

}  // namespace orangutan::vkui
