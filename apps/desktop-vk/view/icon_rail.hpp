#pragma once

#include <functional>

#include "model/prefs.hpp"
#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "ui/ui_ctx.hpp"
#include "view/nav.hpp"

namespace orangutan::vkui {

/// Persistent state for the leftmost navigation rail and anchored Account & Theme popover.
struct IconRailState {
  int last_rail_slot{-1};
  float last_rail_height{0.0F};
  bool account_menu_open{false};
  Rect user_btn_rect{};
};

/// Callbacks wired from the shell into the left Icon Rail and Account popover.
struct IconRailCallbacks {
  NavView active_view{NavView::chat};
  bool settings_open{false};
  bool modal_open{false};
  ThemeMode theme_mode{ThemeMode::system};
  std::function<void(NavView)> on_select_view{};
  std::function<void()> on_toggle_settings{};
  std::function<void(ThemeMode)> on_set_theme_mode{};
  std::function<void(SettingsPage)> on_open_settings_page{};
};

/// Render the borderless navigation rail directly on outer chrome (`theme.bg`, zero right divider).
void render_icon_rail(UiCtx& ctx,
                      const AgentSnapshot& snap,
                      Rect area,
                      IconRailState& state,
                      const IconRailCallbacks& cbs);

/// Render the spring-animated Account & Theme popover anchored to the rail user avatar.
void render_account_menu(UiCtx& ctx,
                         const AgentSnapshot& snap,
                         IconRailState& state,
                         const IconRailCallbacks& cbs);

}  // namespace orangutan::vkui
