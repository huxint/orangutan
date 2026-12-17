#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "model/prefs.hpp"
#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"
#include "view/nav.hpp"

namespace orangutan::vkui {

inline constexpr std::uint64_t kSidebarNewChannelFocusId = widget_id("shell.sidebar.new_channel");

/// Persistent state for the unified app sidebar (workspace nav, conversations, inline channel form, account popover).
struct AppSidebarState {
  ScrollState scroll{};
  bool creating_channel{false};
  TextEditor new_channel_editor{true};
  bool pinned_expanded{true};
  bool employees_expanded{true};
  bool channels_expanded{true};
  std::array<float, 6> pet_bounces{};
  bool account_menu_open{false};
  Rect account_btn_rect{};
};

/// Callbacks wired from the shell into the persistent app sidebar and its anchored account popover.
struct AppSidebarCallbacks {
  NavView active_view{NavView::chat};
  bool settings_open{false};
  bool modal_open{false};
  bool palette_open{false};
  bool animate_companions{true};
  ThemeMode theme_mode{ThemeMode::system};
  std::function<void()> on_collapse{};
  std::function<void()> on_open_palette{};
  std::function<void(NavView)> on_select_view{};
  std::function<void(const std::string&)> on_select_conversation{};
  std::function<void()> on_toggle_settings{};
  std::function<void(ThemeMode)> on_set_theme_mode{};
  std::function<void(SettingsPage)> on_open_settings_page{};
  std::function<void(std::uint64_t)> on_set_focus{};
  std::function<void()> on_cancel_new_channel{};
  std::function<void()> on_submit_new_channel{};
};

/// Host window state and callbacks for the floating top-right borderless CSD window controls.
struct WindowControlsCallbacks {
  bool window_focused{true};
  bool window_maximized{false};
  std::function<void()> on_minimize{};
  std::function<void()> on_toggle_maximize{};
  std::function<void()> on_close{};
};

/// Return the active TextEditor matching focus_id inside the app sidebar, or nullptr.
[[nodiscard]] TextEditor* active_editor(AppSidebarState& state, std::uint64_t focus_id) noexcept;

/// Render the persistent app sidebar: brand, Ctrl+K search, labeled destinations, conversations, and account footer.
void render_app_sidebar(UiCtx& ctx,
                        const AgentSnapshot& snap,
                        Rect area,
                        bool in_drawer,
                        AppSidebarState& state,
                        const AppSidebarCallbacks& cbs);

/// Render the spring-animated Account & Theme popover anchored above the sidebar account footer row.
void render_account_menu(UiCtx& ctx,
                         const AgentSnapshot& snap,
                         AppSidebarState& state,
                         const AppSidebarCallbacks& cbs);

/// Render the floating circular Minimize / Maximize-Restore / Close controls at the top-right of the header band.
void render_window_controls(UiCtx& ctx, float logical_w, const WindowControlsCallbacks& cbs);

}  // namespace orangutan::vkui
