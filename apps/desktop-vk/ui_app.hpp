#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "agent_bridge.hpp"
#include "desktop_model.hpp"
#include "font_atlas.hpp"
#include "markdown_render.hpp"
#include "primitives.hpp"
#include "text_editor.hpp"
#include "theme.hpp"
#include "view_agents_tasks.hpp"
#include "view_chat.hpp"
#include "view_inspector.hpp"
#include "view_usage.hpp"
#include "view_workspace.hpp"
#include "widgets.hpp"

namespace orangutan::vkui {

/// Primary navigation destinations exposed on the leftmost icon rail.
enum class NavView : std::uint8_t {
  chat = 0,
  agents,
  usage,
  tasks,
  memory,
  routines,
  files,
  settings,
};

/// Platform-agnostic logical keyboard codes routed into DesktopApp.
enum class KeyCode : std::uint8_t {
  none = 0,
  left,
  right,
  up,
  down,
  home,
  end,
  page_up,
  page_down,
  backspace,
  del,
  enter,
  tab,
  escape,
  character,
};

/// Keyboard event with modifier state passed from the host window loop.
struct KeyEvent {
  KeyCode code{KeyCode::none};
  char ch{0};
  bool ctrl{false};
  bool shift{false};
  bool alt{false};
};

/// Startup configuration for the pure-Vulkan 4-pane DesktopApp shell.
struct UiConfig {
  bool dark_mode{false};
  bool animate_companions{true};
  NavView initial_view{NavView::chat};
  bool inspector_visible{true};
  InspectorTab initial_inspector_tab{InspectorTab::coding};
  UsageRange initial_usage_range{UsageRange::d7};
  UsageMetric initial_usage_metric{UsageMetric::tokens};
  std::string gpu_name{"Vulkan"};
};

/// Modular 4-pane flat-minimalist pure-Vulkan desktop application shell.
class DesktopApp {
public:
  explicit DesktopApp(AgentBridge& bridge, UiConfig cfg = {});

  void set_view(NavView v) noexcept;
  [[nodiscard]] NavView view() const noexcept {
    return view_;
  }

  void set_dark_mode(bool dark) noexcept {
    dark_mode_ = dark;
  }
  [[nodiscard]] bool dark_mode() const noexcept {
    return dark_mode_;
  }

  void set_gpu_name(std::string name) {
    gpu_name_ = std::move(name);
  }

  [[nodiscard]] const Theme& theme() const noexcept {
    return dark_mode_ ? dark_ : light_;
  }

  [[nodiscard]] CursorKind desired_cursor() const noexcept {
    return desired_cursor_;
  }

  /// Wire host OS clipboard write (and optional read for Ctrl+V).
  void set_clipboard_callback(std::function<void(std::string_view)> on_set, std::function<std::string()> on_get = {});

  /// Wire host OS external URL opener for clickable Markdown links.
  void set_open_url_callback(std::function<void(std::string_view)> on_open_url);

  // Input events (logical points, origin top-left).
  void on_mouse_move(float x, float y);
  void on_mouse_down(float x, float y);
  void on_mouse_up(float x, float y);
  void on_mouse_wheel(float dy);
  void on_modifiers_changed(bool shift_down) noexcept;
  void on_key_down(const KeyEvent& ev);
  void on_text_input(std::string_view utf8);
  void on_text_editing(std::string_view composition);
  void on_paste(std::string_view utf8);

  void tick(float dt_sec);
  void render(DrawList& dl, FontAtlas& atlas, float logical_w, float logical_h, float dpr);

private:
  [[nodiscard]] TextEditor* active_editor_ptr() noexcept;
  void set_focus(std::uint64_t focus_id) noexcept;
  void show_toast(std::string text, float duration_sec = 2.6F);
  void submit_new_channel();
  void copy_latest_assistant_message();
  void scroll_active_view_page(float pages);

  void render_icon_rail(UiCtx& ctx, const AgentSnapshot& snap, Rect area);
  void render_chat_sidebar(UiCtx& ctx, const AgentSnapshot& snap, Rect area);
  void render_chat_workspace(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas);
  void render_tasks_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas);
  void render_files_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas);

  AgentBridge& bridge_;
  Theme light_{light_theme()};
  Theme dark_{dark_theme()};
  bool dark_mode_{false};
  bool animate_companions_{true};
  std::string gpu_name_{"Vulkan"};

  NavView view_{NavView::chat};
  bool sidebar_visible_{true};
  bool inspector_visible_{true};
  float sidebar_width_{kSidebarWidth};
  float inspector_width_{kInspectorWidth};

  // Persistent view states across all 5 primary views (+ sub-modes), right inspector, and Markdown cache.
  ChatViewState chat_state_{};
  InspectorViewState inspector_state_{};
  UsageViewState usage_state_{};
  AgentsViewState agents_state_{};
  TasksViewState tasks_state_{};
  MemoryViewState memory_state_{};
  RoutinesViewState routines_state_{};
  FilesViewState files_state_{};
  SettingsViewState settings_state_{};
  md::MarkdownCache md_cache_{};

  // Chats sidebar (Pane 2) state.
  ScrollState sidebar_scroll_{};
  bool sidebar_search_open_{false};
  TextEditor sidebar_search_editor_{true};
  bool creating_channel_{false};
  TextEditor new_channel_editor_{true};
  bool employees_expanded_{true};
  bool channels_expanded_{true};
  std::array<float, 6> sidebar_pet_bounces_{};

  // Frame input, drag, focus, cursor & overlay state.
  float time_sec_{0.0F};
  float dt_sec_{0.016F};
  float mouse_x_{-1.0F};
  float mouse_y_{-1.0F};
  bool mouse_down_{false};
  bool pending_mouse_pressed_{false};
  bool pending_mouse_released_{false};
  float mouse_release_x_{-1.0F};
  float mouse_release_y_{-1.0F};
  bool drag_started_during_press_{false};
  bool shift_down_{false};
  float pending_wheel_dy_{0.0F};

  float last_click_time_sec_{-10.0F};
  float last_click_x_{-100.0F};
  float last_click_y_{-100.0F};
  bool pending_double_click_{false};

  std::uint64_t active_focus_id_{kChatComposerFocusId};
  std::uint64_t active_drag_id_{0ULL};
  float drag_anchor_y_{0.0F};
  float drag_initial_scroll_{0.0F};
  CursorKind desired_cursor_{CursorKind::arrow};

  std::string toast_text_{};
  float toast_timer_{0.0F};

  std::function<void(std::string_view)> on_set_clipboard_{};
  std::function<std::string()> on_get_clipboard_{};
  std::function<void(std::string_view)> on_open_url_{};
};

}  // namespace orangutan::vkui
