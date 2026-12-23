#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "model/intents.hpp"
#include "model/prefs.hpp"
#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"
#include "view/nav.hpp"

namespace orangutan::vkui {

/// Stable widget focus IDs owned by the unified navigation & conversations sidebar.
inline constexpr std::uint64_t kSidebarSearchFocusId = widget_id("sidebar.search");
inline constexpr std::uint64_t kSidebarNewChannelFocusId = widget_id("sidebar.new_channel");
inline constexpr std::uint64_t kSidebarRenameFocusId = widget_id("sidebar.rename");

/// Persistent UI state for the unified left sidebar and its anchored workspace menu.
struct SidebarState {
  ScrollState scroll{};
  TextEditor search_editor{true};
  TextEditor new_channel_editor{true};
  TextEditor rename_editor{true};
  bool search_open{false};
  bool creating_channel{false};
  bool channels_expanded{true};
  std::array<bool, 6> new_channel_members{true, true, false, true, false, false};
  std::string renaming_conv_id{};
  std::array<float, kMascotShapeCount> pet_bounces{};
  bool account_menu_open{false};
  Rect footer_menu_rect{};
};

/// Host shell callbacks wired into the unified left sidebar.
struct SidebarCallbacks {
  NavView active_view{NavView::chat};
  bool settings_open{false};
  bool modal_open{false};
  bool window_focused{true};
  bool dark_mode{false};
  ThemeMode theme_mode{ThemeMode::system};
  bool animate_companions{true};
  std::function<void(NavView)> on_select_view{};
  std::function<void()> on_open_palette{};
  std::function<void()> on_toggle_sidebar{};
  std::function<void()> on_toggle_settings{};
  std::function<void()> on_toggle_theme{};
  std::function<void(ThemeMode)> on_set_theme_mode{};
  std::function<void(SettingsPage)> on_open_settings_page{};
  std::function<void(std::uint64_t focus_id)> on_set_focus{};
  std::function<void()> on_after_select{};
  std::function<void()> on_new_chat{};
  std::function<void()> on_submit_new_channel{};
  std::function<void()> on_commit_rename{};
};

/// Return the active TextEditor owned by SidebarState matching focus_id, or nullptr.
[[nodiscard]] TextEditor* active_editor(SidebarState& state, std::uint64_t focus_id) noexcept;

/// Render the unified Grove/Eta-inspired left sidebar: brand header, lead companion card, labeled nav,
/// conversations list with companion clusters, and pinned settings/theme footer.
void render_sidebar(UiCtx& ctx,
                    IntentQueue& intents,
                    const AgentSnapshot& snap,
                    Rect area,
                    SidebarState& state,
                    const SidebarCallbacks& cbs);

/// Render the anchored Workspace & Appearance popover above the sidebar footer (call outside sidebar clip).
void render_sidebar_workspace_menu(UiCtx& ctx,
                                   const AgentSnapshot& snap,
                                   SidebarState& state,
                                   const SidebarCallbacks& cbs);

}  // namespace orangutan::vkui
