#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent_bridge.hpp"
#include "desktop_model.hpp"
#include "desktop_prefs.hpp"
#include "font_atlas.hpp"
#include "markdown_render.hpp"
#include "motion.hpp"
#include "primitives.hpp"
#include "text_editor.hpp"
#include "theme.hpp"
#include "view_agents_tasks.hpp"
#include "view_chat.hpp"
#include "view_inspector.hpp"
#include "view_settings.hpp"
#include "view_usage.hpp"
#include "view_workspace.hpp"
#include "vk_renderer.hpp"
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
  bool explicit_theme{false};
  bool system_dark{false};
  bool animate_companions{true};
  bool persist_preferences{false};
  bool window_transparent{true};
  DesktopPreferences initial_prefs{};
  NavView initial_view{NavView::chat};
  bool inspector_visible{true};
  InspectorTab initial_inspector_tab{InspectorTab::coding};
  UsageRange initial_usage_range{UsageRange::d7};
  UsageMetric initial_usage_metric{UsageMetric::tokens};
  bool palette_open{false};
  std::optional<SettingsPage> initial_settings_page{};
  RendererInfo renderer_info{};
};

/// Modular 4-pane flat-minimalist pure-Vulkan desktop application shell.
class DesktopApp {
public:
  explicit DesktopApp(AgentBridge& bridge, UiConfig cfg = {});

  void set_view(NavView v) noexcept;
  [[nodiscard]] NavView view() const noexcept {
    return view_;
  }

  void set_dark_mode(bool dark) noexcept;
  void set_theme_mode(ThemeMode mode) noexcept;
  void on_system_theme_changed(bool system_dark) noexcept;
  void set_ui_zoom(float zoom) noexcept;
  void flush_preferences();
  [[nodiscard]] bool dark_mode() const noexcept {
    return dark_mode_;
  }
  [[nodiscard]] float ui_zoom() const noexcept {
    return prefs_.ui_zoom;
  }
  [[nodiscard]] const DesktopPreferences& preferences() const noexcept {
    return prefs_;
  }

  void open_settings(SettingsPage page = SettingsPage::appearance, std::string_view highlight_id = {});
  void close_settings() noexcept;
  [[nodiscard]] bool settings_open() const noexcept {
    return settings_open_;
  }

  void set_renderer_info(RendererInfo info) {
    renderer_info_ = std::move(info);
  }

  [[nodiscard]] const Theme& theme() const noexcept {
    return active_theme_;
  }

  [[nodiscard]] CursorKind desired_cursor() const noexcept {
    return desired_cursor_;
  }

  /// True when a logical point lies in the draggable empty region of the custom 36px titlebar.
  [[nodiscard]] bool is_titlebar_drag_point(float x, float y) const noexcept;

  /// Wire host OS window controls and maximized state query for the borderless CSD titlebar.
  void set_window_callbacks(std::function<void()> on_minimize,
                            std::function<void()> on_toggle_maximize,
                            std::function<void()> on_close,
                            std::function<bool()> query_maximized);

  /// Wire host OS clipboard write (and optional read for Ctrl+V).
  void set_clipboard_callback(std::function<void(std::string_view)> on_set, std::function<std::string()> on_get = {});

  /// Wire host OS external URL opener for clickable Markdown links.
  void set_open_url_callback(std::function<void(std::string_view)> on_open_url);

  // Input & host window state events (logical points, origin top-left).
  void on_mouse_move(float x, float y);
  void on_mouse_down(float x, float y);
  void on_mouse_up(float x, float y);
  void on_mouse_leave() noexcept;
  void on_mouse_wheel(float dy, float dx = 0.0F);
  void on_modifiers_changed(bool shift_down) noexcept;
  void on_window_focus_changed(bool focused) noexcept;
  void on_key_down(const KeyEvent& ev);
  void on_text_input(std::string_view utf8);
  void on_text_editing(std::string_view composition);
  void on_paste(std::string_view utf8);

  void tick(float dt_sec);
  void render(DrawList& dl, FontAtlas& atlas, float logical_w, float logical_h, float dpr);

  /// Event-driven wait timeout in milliseconds based on active animations, scrolls, streaming, and bridge revision.
  [[nodiscard]] int next_wait_timeout_ms(const FontAtlas& atlas) const noexcept;

  /// Record a rendered frame's wall duration (ms) into the rolling diagnostics ring buffer.
  void record_frame_time_ms(float ms) noexcept;

  /// Rolling frame time samples (most recent up to 120 rendered frames) for About & Diagnostics.
  [[nodiscard]] std::vector<float> recent_frame_times_ms() const;

private:
  struct PaletteEntry {
    std::string id{};
    std::string category{};
    std::string title{};
    std::string subtitle{};
    IconKind icon{IconKind::command};
    std::optional<CompanionId> companion{};
    std::function<void()> action{};
  };

  enum class OverlayDrawer : std::uint8_t {
    none = 0,
    sidebar,
    inspector,
  };

  [[nodiscard]] bool modal_open() const noexcept {
    return palette_open_ || settings_open_;
  }
  [[nodiscard]] bool sidebar_is_docked(WindowSizeClass sc) const noexcept {
    return sc != WindowSizeClass::compact && sidebar_visible_;
  }
  [[nodiscard]] bool inspector_is_docked(WindowSizeClass sc) const noexcept {
    return sc == WindowSizeClass::expanded && inspector_visible_;
  }
  [[nodiscard]] bool sidebar_effectively_open() const noexcept {
    return sidebar_is_docked(size_class_) || active_drawer_ == OverlayDrawer::sidebar;
  }
  [[nodiscard]] bool inspector_effectively_open() const noexcept {
    return inspector_is_docked(size_class_) || active_drawer_ == OverlayDrawer::inspector;
  }
  void toggle_sidebar() noexcept;
  void toggle_inspector() noexcept;
  [[nodiscard]] TextEditor* active_editor_ptr() noexcept;
  [[nodiscard]] bool is_window_maximized() const noexcept;
  [[nodiscard]] std::vector<PaletteEntry> build_palette_entries(const AgentSnapshot& snap, std::string_view query);
  void set_focus(std::uint64_t focus_id) noexcept;
  void show_toast(std::string text, float duration_sec = 2.6F);
  void open_command_palette();
  void close_command_palette() noexcept;
  void submit_new_channel();
  void copy_latest_assistant_message();
  void scroll_active_view_page(float pages);

  void render_titlebar(UiCtx& ctx, Rect area);
  void render_icon_rail(UiCtx& ctx, const AgentSnapshot& snap, Rect area);
  void render_chat_sidebar(UiCtx& ctx, const AgentSnapshot& snap, Rect area);
  void render_chat_workspace(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas);
  void render_tasks_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas);
  void render_files_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas);
  void render_account_menu(UiCtx& ctx, const AgentSnapshot& snap);
  void render_command_palette(UiCtx& ctx, const AgentSnapshot& snap);

  void mark_prefs_dirty() noexcept;
  void sync_effective_theme() noexcept;

  AgentBridge& bridge_;
  Theme light_{light_theme()};
  Theme dark_{dark_theme()};
  Theme active_theme_{light_theme()};
  MotionStore motion_{};
  DesktopPreferences prefs_{};
  bool persist_preferences_{false};
  bool prefs_dirty_{false};
  float prefs_save_timer_{0.0F};
  bool system_dark_{false};
  bool dark_mode_{false};
  bool animate_companions_{true};
  RendererInfo renderer_info_{};

  NavView view_{NavView::chat};
  bool sidebar_visible_{true};
  bool inspector_visible_{true};
  float sidebar_width_{kSidebarWidth};
  float inspector_width_{kInspectorWidth};
  bool window_transparent_{true};
  bool window_focused_{true};
  bool layout_initialized_{false};
  WindowSizeClass size_class_{WindowSizeClass::expanded};
  OverlayDrawer active_drawer_{OverlayDrawer::none};
  OverlayDrawer rendered_drawer_{OverlayDrawer::none};
  int last_rail_slot_{-1};
  float last_rail_height_{0.0F};

  // Custom 36px borderless titlebar hit-test & live-resize tracking state.
  float last_logical_w_{0.0F};
  float last_logical_h_{0.0F};
  bool last_maximized_{false};
  float resize_drag_timer_{0.0F};
  Rect titlebar_search_rect_{};
  Rect titlebar_controls_rect_{};

  // Spring-animated Ctrl+K Command Palette state.
  bool palette_open_{false};
  TextEditor palette_editor_{true};
  ScrollState palette_scroll_{};
  int palette_selected_idx_{0};
  std::string palette_last_query_{};
  bool palette_scroll_to_selected_{false};
  std::uint64_t palette_prev_focus_id_{kChatComposerFocusId};
  float palette_last_mouse_x_{-1.0F};
  float palette_last_mouse_y_{-1.0F};

  // Spring-animated Ctrl+, Settings overlay sheet & rail account popover state.
  bool settings_open_{false};
  std::uint64_t settings_prev_focus_id_{kChatComposerFocusId};
  bool account_menu_open_{false};
  Rect rail_user_btn_rect_{};

  // Persistent view states across all 5 primary views (+ sub-modes), right inspector, Settings sheet, and Markdown cache.
  ChatViewState chat_state_{};
  InspectorViewState inspector_state_{};
  UsageViewState usage_state_{};
  AgentsViewState agents_state_{};
  TasksViewState tasks_state_{};
  MemoryViewState memory_state_{};
  RoutinesViewState routines_state_{};
  FilesViewState files_state_{};
  SettingsSheetState settings_state_{};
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
  float pending_wheel_dx_{0.0F};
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
  FrameDemand last_frame_demand_{FrameDemand::active};
  std::uint64_t last_rendered_revision_{0U};
  std::array<float, 120> frame_times_ms_{};
  std::size_t frame_time_count_{0U};
  std::size_t frame_time_cursor_{0U};
  TextSelection text_selection_{};

  std::string toast_text_{};
  float toast_timer_{0.0F};

  std::function<void(std::string_view)> on_set_clipboard_{};
  std::function<std::string()> on_get_clipboard_{};
  std::function<void(std::string_view)> on_open_url_{};
  std::function<void()> on_window_minimize_{};
  std::function<void()> on_window_toggle_maximize_{};
  std::function<void()> on_window_close_{};
  std::function<bool()> query_window_maximized_{};
};

}  // namespace orangutan::vkui
