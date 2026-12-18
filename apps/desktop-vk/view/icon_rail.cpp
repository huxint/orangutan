#include "view/icon_rail.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kRailActiveYId = widget_id("rail.active_y");
constexpr std::uint64_t kAccountMenuOpenId = widget_id("shell.account_menu.open");

struct RailNavSpec {
  NavView view;
  IconKind icon;
  std::string_view tooltip;
};

constexpr std::array<RailNavSpec, 4> kPrimaryRailItems{{
    {.view = NavView::chat, .icon = IconKind::rail_chats, .tooltip = "Chats (Ctrl+1)"},
    {.view = NavView::tasks, .icon = IconKind::rail_tasks, .tooltip = "Tasks (Ctrl+2)"},
    {.view = NavView::agents, .icon = IconKind::rail_agents, .tooltip = "Agents & Usage (Ctrl+3)"},
    {.view = NavView::files, .icon = IconKind::rail_files, .tooltip = "Library (Ctrl+4)"},
}};

[[nodiscard]] bool is_rail_item_active(NavView current, NavView item) noexcept {
  if (item == NavView::tasks) {
    return current == NavView::tasks || current == NavView::routines;
  }
  if (item == NavView::agents) {
    return current == NavView::agents || current == NavView::usage;
  }
  if (item == NavView::files) {
    return current == NavView::files || current == NavView::memory;
  }
  return current == item;
}

[[nodiscard]] int rail_slot_for_view(NavView view) noexcept {
  switch (view) {
    case NavView::chat:
      return 0;
    case NavView::tasks:
    case NavView::routines:
      return 1;
    case NavView::agents:
    case NavView::usage:
      return 2;
    case NavView::files:
    case NavView::memory:
      return 3;
  }
  return 0;
}

}  // namespace

void render_icon_rail(UiCtx& ctx,
                      const AgentSnapshot& snap,
                      Rect area,
                      IconRailState& state,
                      const IconRailCallbacks& cbs) {
  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.bg);

  std::uint32_t total_unread = 0U;
  for (const auto& conv : snap.conversations) {
    total_unread += conv.unread_count;
  }
  std::uint32_t attention_count = snap.pending_approval.has_value() ? 1U : 0U;
  for (const auto& th_item : snap.coding_threads) {
    if (th_item.status == CodingThreadStatus::waiting_on_you) {
      ++attention_count;
    }
  }

  constexpr float kBtnSize = 36.0F;
  constexpr float kGapY = 6.0F;
  const float btn_x = area.x + std::round((area.w - kBtnSize) * 0.5F);
  float y = area.y + 8.0F;

  std::array<Rect, 4> primary_rects{};
  for (std::size_t i = 0; i < kPrimaryRailItems.size(); ++i) {
    primary_rects[i] = Rect{btn_x, y, kBtnSize, kBtnSize};
    y += kBtnSize + kGapY;
  }

  // Bottom utility controls: Settings gear (Ctrl+,) + user avatar ("H")
  constexpr float kUserSize = 28.0F;
  const float user_y = std::max(y + 48.0F, area.y + area.h - 14.0F - kUserSize);
  const float settings_y = user_y - 10.0F - kBtnSize;
  const Rect settings_btn{btn_x, settings_y, kBtnSize, kBtnSize};

  const int active_slot = std::clamp(rail_slot_for_view(cbs.active_view), 0, 3);
  const float target_active_y = primary_rects[static_cast<std::size_t>(active_slot)].center_y();
  if (state.last_rail_slot == active_slot && std::abs(area.h - state.last_rail_height) > 0.5F &&
      ctx.motion != nullptr) {
    ctx.motion->snap_spring(kRailActiveYId, target_active_y);
  }
  state.last_rail_slot = active_slot;
  state.last_rail_height = area.h;

  const float active_cy = ctx.spring(kRailActiveYId, target_active_y, kSpringSnappy);

  // Pass 1: Borderless tonal hover fills behind the gliding active pill
  std::array<float, 4> primary_hover_ts{};
  std::array<float, 4> primary_press_ts{};
  bool active_pressed = false;
  for (std::size_t i = 0; i < kPrimaryRailItems.size(); ++i) {
    const bool active = is_rail_item_active(cbs.active_view, kPrimaryRailItems[i].view);
    const bool hovered = ctx.is_hovered(primary_rects[i]);
    const bool pressed = hovered && ctx.mouse_down;
    if (active && pressed) {
      active_pressed = true;
    }
    const float hover_t = ctx.smooth(widget_id("rail.hov", i), (!active && hovered) ? 1.0F : 0.0F, 18.0F);
    const float press_t = ctx.smooth(widget_id("rail.prs", i), (!active && pressed) ? 1.0F : 0.0F, 28.0F);
    primary_hover_ts[i] = hover_t;
    primary_press_ts[i] = press_t;
    if (hover_t > 0.005F || press_t > 0.005F) {
      ctx.dl.rect(primary_rects[i], 9.0F, th.fill(1.20F * hover_t + 0.65F * press_t));
    }
  }

  const bool settings_active = cbs.settings_open;
  const bool settings_hov = ctx.is_hovered(settings_btn);
  const bool settings_prs = settings_hov && ctx.mouse_down;
  const float settings_hover_t =
      ctx.smooth(widget_id("rail.hov", 5ULL), (!settings_active && settings_hov) ? 1.0F : 0.0F, 18.0F);
  const float settings_press_t =
      ctx.smooth(widget_id("rail.prs", 5ULL), (!settings_active && settings_prs) ? 1.0F : 0.0F, 28.0F);
  if (settings_active) {
    ctx.dl.rect(settings_btn, 9.0F, th.accent.with_alpha(th.dark ? 0.18F : 0.13F));
  } else if (settings_hover_t > 0.005F || settings_press_t > 0.005F) {
    ctx.dl.rect(settings_btn, 9.0F, th.fill(1.20F * settings_hover_t + 0.65F * settings_press_t));
  }

  // Pass 2: Spring-gliding borderless tonal active pill
  const float active_press_t = ctx.smooth(widget_id("rail.active.prs"), active_pressed ? 1.0F : 0.0F, 28.0F);
  const Rect gliding_btn{btn_x, active_cy - kBtnSize * 0.5F, kBtnSize, kBtnSize};
  const float rail_dim = settings_active ? 0.45F : 1.0F;
  const Rect draw_gliding =
      active_press_t > 0.01F ? gliding_btn.inset(0.5F * active_press_t, 0.5F * active_press_t) : gliding_btn;
  ctx.dl.rect(draw_gliding,
              9.0F,
              th.accent.with_alpha(((th.dark ? 0.18F : 0.12F) + 0.06F * active_press_t) * rail_dim));

  // Pass 3: Primary navigation icons, unread dot, tooltips, and hit targets
  for (std::size_t i = 0; i < kPrimaryRailItems.size(); ++i) {
    const RailNavSpec& spec = kPrimaryRailItems[i];
    const Rect& btn = primary_rects[i];
    const bool active = is_rail_item_active(cbs.active_view, spec.view);
    const bool hovered = ctx.is_hovered(btn);
    const float active_t = ctx.smooth(widget_id("rail.act", i), active ? 1.0F : 0.0F, 20.0F);
    const Color idle_col = lerp_color(th.subtext, th.text, std::max(primary_hover_ts[i], primary_press_ts[i]));
    const Color icon_col = lerp_color(idle_col, th.accent, active_t);

    ctx.dl.icon(spec.icon, btn.center_x(), btn.center_y(), 17.5F, icon_col);

    if (spec.view == NavView::chat && total_unread > 0U) {
      const float dot_x = btn.x + btn.w - 7.5F;
      const float dot_y = btn.y + 7.5F;
      const Color cutout =
          lerp_color(lerp_color(th.bg, th.sidebar_hover, primary_hover_ts[i]), th.accent_soft, active_t);
      ctx.dl.circle(dot_x, dot_y, 4.4F, cutout);
      ctx.dl.circle(dot_x, dot_y, 3.0F, th.accent);
    } else if (spec.view == NavView::tasks && attention_count > 0U) {
      // Unified "Needs you" attention badge (pending approval + waiting tasks).
      const std::string cnt = attention_count > 9U ? std::string{"9+"} : std::to_string(attention_count);
      const float tw = ctx.atlas.measure_text(cnt, 9.5F, FontStyle::semibold);
      const float bw = std::max(14.0F, std::ceil(tw + 6.0F));
      const Rect badge{btn.x + btn.w - bw + 2.0F, btn.y - 1.0F, bw, 14.0F};
      const Color cutout =
          lerp_color(lerp_color(th.bg, th.sidebar_hover, primary_hover_ts[i]), th.accent_soft, active_t);
      ctx.dl.pill(badge.inset(-1.5F, -1.5F), cutout);
      ctx.dl.pill(badge, th.amber);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     badge.x + (badge.w - tw) * 0.5F,
                                     badge.y,
                                     badge.h,
                                     cnt,
                                     9.5F,
                                     th.on_accent,
                                     FontStyle::semibold);
    }

    if (hovered) {
      ctx.set_tooltip(btn, std::string{spec.tooltip});
    }
    ctx.add_hit(
        btn,
        [cb = cbs.on_select_view, next = spec.view]() {
          if (cb) {
            cb(next);
          }
        },
        CursorKind::pointer);
  }

  // Settings rail icon
  {
    const float active_t = ctx.smooth(widget_id("rail.act", 5ULL), settings_active ? 1.0F : 0.0F, 20.0F);
    const Color idle_col = lerp_color(th.subtext, th.text, std::max(settings_hover_t, settings_press_t));
    ctx.dl.icon(IconKind::rail_settings,
                settings_btn.center_x(),
                settings_btn.center_y(),
                17.5F,
                lerp_color(idle_col, th.accent, active_t));
    if (settings_hov) {
      ctx.set_tooltip(settings_btn, "Settings (Ctrl+,)");
    }
    ctx.add_hit(settings_btn, cbs.on_toggle_settings, CursorKind::pointer);
  }

  // Borderless tonal user avatar circle ("H") toggling the Account & Theme popover
  const Rect user_btn{area.x + std::round((area.w - kUserSize) * 0.5F), user_y, kUserSize, kUserSize};
  state.user_btn_rect = user_btn;
  const bool user_hov = ctx.is_hovered(user_btn);
  const bool user_prs = user_hov && ctx.mouse_down;
  const float user_hov_t =
      ctx.smooth(widget_id("rail.hov.user"), (user_hov || state.account_menu_open) ? 1.0F : 0.0F, 20.0F);
  const float user_prs_t = ctx.smooth(widget_id("rail.prs.user"), user_prs ? 1.0F : 0.0F, 28.0F);
  const float user_r = (kUserSize * 0.5F) * (1.0F - 0.05F * user_prs_t);
  const Color user_bg = state.account_menu_open ? th.accent.with_alpha(th.dark ? 0.22F : 0.14F)
                                                : th.fill(1.35F + 0.75F * user_hov_t);
  ctx.dl.circle(user_btn.center_x(), user_btn.center_y(), user_r, user_bg);
  const float h_w = ctx.atlas.measure_text("H", type::label, FontStyle::semibold);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 user_btn.x + (user_btn.w - h_w) * 0.5F,
                                 user_btn.y,
                                 user_btn.h,
                                 "H",
                                 type::label,
                                 state.account_menu_open ? th.accent : lerp_color(th.subtext, th.text, user_hov_t),
                                 FontStyle::semibold);
  if (user_hov && !state.account_menu_open) {
    ctx.set_tooltip(user_btn, "Account & Theme");
  }
  ctx.add_hit(user_btn, [&state]() { state.account_menu_open = !state.account_menu_open; }, CursorKind::pointer);
}

void render_account_menu(UiCtx& ctx,
                         const AgentSnapshot& snap,
                         IconRailState& state,
                         const IconRailCallbacks& cbs) {
  const bool open = state.account_menu_open && !cbs.modal_open;
  const float open_t = std::clamp(ctx.spring(kAccountMenuOpenId, open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (!open && open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  if (open) {
    ctx.add_hit(
        Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h},
        [&state]() { state.account_menu_open = false; },
        CursorKind::arrow);
  }

  constexpr float kPopW = 236.0F;
  constexpr float kPopH = 210.0F;
  constexpr float kPopR = 12.0F;
  const float px = std::round(kRailWidth + 8.0F - (1.0F - open_t) * 8.0F);
  const float py = std::round(std::clamp(state.user_btn_rect.y + state.user_btn_rect.h - kPopH,
                                         44.0F,
                                         std::max(44.0F, ctx.logical_h - kPopH - 10.0F)));
  const Rect box{px, py, kPopW, kPopH};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (open) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  float y = box.y + 12.0F;
  ctx.atlas.draw_text(ctx.dl, box.x + 12.0F, y, "Workspace", type::meta, th.muted, FontStyle::semibold);
  y += 16.0F;
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               box.x + 12.0F,
                               y,
                               box.w - 24.0F,
                               workspace_basename(snap.workspace_path),
                               type::code,
                               th.text,
                               FontStyle::mono);
  y += 24.0F;

  static constexpr std::array<std::string_view, 3> kThemeLabels{"System", "Light", "Dark"};
  const int cur_theme = (cbs.theme_mode == ThemeMode::light) ? 1 : ((cbs.theme_mode == ThemeMode::dark) ? 2 : 0);
  draw_segmented_control(
      ctx,
      Rect{box.x + 10.0F, y, box.w - 20.0F, 28.0F},
      kThemeLabels,
      cur_theme,
      [cb = cbs.on_set_theme_mode, toast = ctx.on_show_toast](int idx) {
        const ThemeMode mode = (idx == 1) ? ThemeMode::light : ((idx == 2) ? ThemeMode::dark : ThemeMode::system);
        if (cb) {
          cb(mode);
        }
        if (toast) {
          toast(std::format("Theme: {}", kThemeLabels[static_cast<std::size_t>(std::clamp(idx, 0, 2))]));
        }
      },
      type::meta,
      widget_id("rail.account.theme"));
  y += 40.0F;

  const float item_r = concentric_radius(kPopR, 6.0F);
  std::uint64_t item_idx = 0ULL;
  auto draw_item = [&ctx, &th, &box, &y, open, item_r, &item_idx](IconKind icon,
                                                                  std::string_view label,
                                                                  std::string_view hint,
                                                                  std::function<void()> on_click) {
    const std::uint64_t row_id = widget_id("rail.account.row", item_idx++);
    const Rect row{box.x + 6.0F, y, box.w - 12.0F, 30.0F};
    const bool hov = open && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(row_id, hov ? 1.0F : 0.0F, 22.0F);
    if (hov_t > 0.005F) {
      ctx.dl.rect(row, item_r, th.fill(1.25F * hov_t));
    }
    ctx.dl.icon(icon, row.x + 15.0F, row.center_y(), 13.5F, lerp_color(th.subtext, th.accent, hov_t));
    ctx.atlas.draw_text_centered_y(ctx.dl, row.x + 30.0F, row.y, row.h, label, type::ui, th.text, FontStyle::medium);
    if (!hint.empty()) {
      draw_kbd_chip(ctx, row.x + row.w - 6.0F, row.center_y(), hint);
    }
    if (open) {
      ctx.add_hit(row, std::move(on_click), CursorKind::pointer);
    }
    y += 32.0F;
  };

  draw_item(IconKind::rail_settings, "Settings…", "Ctrl+,", [cb = cbs.on_open_settings_page, &state]() {
    state.account_menu_open = false;
    if (cb) {
      cb(SettingsPage::appearance);
    }
  });
  draw_item(IconKind::command, "Keyboard shortcuts", "", [cb = cbs.on_open_settings_page, &state]() {
    state.account_menu_open = false;
    if (cb) {
      cb(SettingsPage::shortcuts);
    }
  });
  draw_item(IconKind::alert_circle, "About & Diagnostics", "", [cb = cbs.on_open_settings_page, &state]() {
    state.account_menu_open = false;
    if (cb) {
      cb(SettingsPage::about);
    }
  });

  ctx.dl.set_opacity(prev_op);
}

}  // namespace orangutan::vkui
