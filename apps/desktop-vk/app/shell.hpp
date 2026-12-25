#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "doc/markdown_render.hpp"
#include "model/agent_bridge.hpp"
#include "model/intents.hpp"
#include "model/prefs.hpp"
#include "model/renderer_info.hpp"
#include "model/types.hpp"
#include "text/font_atlas.hpp"
#include "ui/motion.hpp"
#include "ui/primitives.hpp"
#include "ui/text_editor.hpp"
#include "ui/theme.hpp"
#include "ui/ui_ctx.hpp"
#include "view/agents.hpp"
#include "view/chat.hpp"
#include "view/command_palette.hpp"
#include "view/files.hpp"
#include "view/inspector.hpp"
#include "view/memory.hpp"
#include "view/nav.hpp"
#include "view/routines.hpp"
#include "view/settings.hpp"
#include "view/sidebar.hpp"
#include "view/tasks.hpp"
#include "view/usage.hpp"
#include "view/window_chrome.hpp"

namespace orangutan::vkui {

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
  f11,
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

/// Startup configuration for the pure-Vulkan DesktopApp shell.
struct UiConfig {
  bool dark_mode{false};
  bool explicit_theme{false};
  bool system_dark{false};
  bool animate_companions{true};
  bool persist_preferences{false};
  bool window_transparent{true};
  DesktopPreferences initial_prefs{};
  NavView initial_view{NavView::chat};
  bool explicit_view{false};
  std::string initial_conversation_id{};
  bool inspector_visible{false};
  InspectorTab initial_inspector_tab{InspectorTab::coding};
  UsageRange initial_usage_range{UsageRange::d7};
  UsageMetric initial_usage_metric{UsageMetric::tokens};
  bool palette_open{false};
  std::optional<SettingsPage> initial_settings_page{};
  RendererInfo renderer_info{};
};

/// Top-level pure-Vulkan desktop application shell coordinating views, overlays, and preferences.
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

  /// True when a logical point lies in the draggable empty region of the borderless titlebar.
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

  /// Wire Linux primary selection write for middle-click paste.
  void set_primary_selection_callback(std::function<void(std::string_view)> on_set_primary);

  /// Wire host OS fullscreen toggle (`F11`).
  void set_toggle_fullscreen_callback(std::function<void()> on_toggle_fullscreen);

  // Input & host window state events (logical points, origin top-left).
  void on_mouse_move(float x, float y);
  void on_mouse_down(float x, float y);
  void on_mouse_up(float x, float y);
  void on_right_click(float x, float y);
  void on_middle_click(float x, float y, std::string_view primary_text);
  void on_file_dropped(std::string_view host_path);
  void on_window_geometry_changed(int width, int height, bool maximized) noexcept;
  void on_mouse_leave() noexcept;
  void on_mouse_wheel(float dy, float dx = 0.0F);
  void on_modifiers_changed(bool shift_down) noexcept;
  void on_window_focus_changed(bool focused) noexcept;
  void on_key_down(const KeyEvent& ev);
  void on_text_input(std::string_view utf8);
  void on_text_editing(std::string_view composition);
  void on_paste(std::string_view utf8);

  [[nodiscard]] std::optional<Rect> ime_caret_rect() const noexcept {
    return last_ime_rect_;
  }
  [[nodiscard]] bool consume_attention_request() noexcept;

  void tick(float dt_sec);
  void render(DrawList& dl, FontAtlas& atlas, float logical_w, float logical_h, float dpr, bool step_time = true);

  /// Event-driven wait timeout in milliseconds based on active animations, scrolls, streaming, and bridge revision.
  [[nodiscard]] int next_wait_timeout_ms(const FontAtlas& atlas) const noexcept;

  /// Record a rendered frame's wall duration (ms) into the rolling diagnostics ring buffer.
  void record_frame_time_ms(float ms) noexcept;

  /// Rolling frame time samples (most recent up to 120 rendered frames) for About & Diagnostics.
  [[nodiscard]] std::vector<float> recent_frame_times_ms() const;

private:
  using SteadyClock = std::chrono::steady_clock;

  static constexpr std::uint64_t kInspectorOpenId = widget_id("shell.inspector_open");
  static constexpr std::uint64_t kHubBodyEnterId = widget_id("shell.hub_body_enter");
  static constexpr float kMinChatWidth = 360.0F;

  static constexpr std::uint64_t kMemoryNewTitleFocusId = widget_id("view.memory.new_title");
  static constexpr std::uint64_t kMemoryNewBodyFocusId = widget_id("view.memory.new_body");
  static constexpr std::uint64_t kMemorySearchFocusId = widget_id("view.memory.search");
  static constexpr std::uint64_t kFilesFilterFocusId = widget_id("view.files.filter");
  static constexpr std::uint64_t kTasksNewTitleFocusId = widget_id("view.tasks.new_title");
  static constexpr std::uint64_t kRoutineNewTitleFocusId = widget_id("view.routines.new_title");
  static constexpr std::uint64_t kRoutineNewTriggerFocusId = widget_id("view.routines.new_trigger");
  static constexpr std::uint64_t kReminderTitleFocusId = widget_id("view.routines.reminder_title");

  enum class OverlayDrawer : std::uint8_t {
    none = 0,
    sidebar,
    inspector,
  };

  [[nodiscard]] bool modal_open() const noexcept {
    return palette_state_.open || settings_open_;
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
  bool close_active_table_filter() noexcept;
  void open_workspace_file(const std::string& rel_path);
  void prefill_chat_composer(std::string_view prompt);
  [[nodiscard]] bool is_window_maximized() const noexcept;
  [[nodiscard]] CommandPaletteCallbacks make_palette_callbacks();
  void set_focus(std::uint64_t focus_id) noexcept;
  void clear_toast() noexcept;
  void show_toast(std::string text, float duration_sec = 2.6F);
  void show_action_toast(std::string text,
                         std::string action_label,
                         std::function<void()> on_action,
                         float duration_sec = 6.0F);
  void invoke_toast_action();
  [[nodiscard]] float toast_remaining_sec(SteadyClock::time_point now) const noexcept;
  void inspect_team_run(const std::string& run_id);
  void run_slash_command(std::string_view command);
  void open_command_palette();
  void close_command_palette() noexcept;
  void start_new_chat();
  void commit_sidebar_rename();
  void submit_new_channel();
  void copy_latest_assistant_message();
  void scroll_active_view_page(float pages);
  void dispatch(const DesktopIntent& intent);
  void drain_intents();

  [[nodiscard]] SidebarCallbacks build_sidebar_callbacks();
  [[nodiscard]] InspectorCallbacks make_inspector_callbacks(bool is_drawer);
  void render_chat_workspace(UiCtx& ctx,
                             const AgentSnapshot& snap,
                             Rect main_area,
                             bool docked_sidebar_target,
                             float target_main_w);
  void render_tasks_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle);
  void render_agents_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle);
  void render_usage_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle);
  void render_files_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle);

  void mark_prefs_dirty() noexcept;
  void sync_effective_theme() noexcept;

  AgentBridge& bridge_;
  IntentQueue intent_queue_{};
  Theme light_{light_theme()};
  Theme dark_{dark_theme()};
  Theme active_theme_{light_theme()};
  MotionStore motion_{};
  UiCtxBuffers ui_ctx_buffers_{};
  DesktopPreferences prefs_{};
  bool persist_preferences_{false};
  bool prefs_dirty_{false};
  std::optional<SteadyClock::time_point> prefs_save_deadline_{};
  bool system_dark_{false};
  bool dark_mode_{false};
  bool animate_companions_{true};
  RendererInfo renderer_info_{};

  NavView view_{NavView::chat};
  bool sidebar_visible_{true};
  bool inspector_visible_{false};
  float sidebar_width_{kSidebarWidth};
  float inspector_width_{kInspectorWidth};
  bool window_transparent_{true};
  bool window_focused_{true};
  bool layout_initialized_{false};
  WindowSizeClass size_class_{WindowSizeClass::expanded};
  OverlayDrawer active_drawer_{OverlayDrawer::none};
  OverlayDrawer rendered_drawer_{OverlayDrawer::none};

  // Window sizing & live-resize tracking state.
  float last_logical_w_{0.0F};
  float last_logical_h_{0.0F};
  bool last_maximized_{false};
  float resize_drag_timer_{0.0F};

  // Modular shell chrome & overlay states.
  SidebarState sidebar_state_{};
  CommandPaletteState palette_state_{};
  std::vector<Rect> header_interactive_rects_{};
  bool settings_open_{false};
  std::uint64_t settings_prev_focus_id_{kChatComposerFocusId};

  // Persistent view states across primary views, inspector, settings, and Markdown cache.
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

  // Frame input, drag, focus, cursor & overlay state.
  float time_sec_{0.0F};
  float dt_sec_{0.016F};
  float mouse_x_{-1.0F};
  float mouse_y_{-1.0F};
  bool mouse_down_{false};
  bool pending_mouse_pressed_{false};
  bool pending_mouse_released_{false};
  float mouse_press_x_{-1.0F};
  float mouse_press_y_{-1.0F};
  float mouse_release_x_{-1.0F};
  float mouse_release_y_{-1.0F};
  bool drag_started_during_press_{false};
  bool shift_down_{false};
  float pending_wheel_dx_{0.0F};
  float pending_wheel_dy_{0.0F};

  // Native right-click context menu & IME caret anchor.
  bool context_menu_open_{false};
  float context_menu_x_{0.0F};
  float context_menu_y_{0.0F};
  std::vector<ContextMenuItem> context_menu_items_{};
  std::vector<ContextMenuTarget> last_context_menus_{};
  std::optional<Rect> last_ime_rect_{};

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
  bool has_active_editor_{false};
  std::uint64_t last_rendered_revision_{0U};
  std::uint64_t last_due_reminder_seq_{0U};
  std::uint64_t last_storage_error_seq_{0U};
  std::uint64_t last_attention_seq_{0U};
  bool pending_attention_flash_{false};
  std::string auto_opened_team_run_id_{};
  std::array<float, 120> frame_times_ms_{};
  std::size_t frame_time_count_{0U};
  std::size_t frame_time_cursor_{0U};
  TextSelection text_selection_{};

  std::string toast_text_{};
  std::optional<SteadyClock::time_point> toast_deadline_{};
  std::string toast_action_label_{};
  std::function<void()> toast_action_cb_{};

  std::function<void(std::string_view)> on_set_clipboard_{};
  std::function<std::string()> on_get_clipboard_{};
  std::function<void(std::string_view)> on_set_primary_selection_{};
  std::function<void(std::string_view)> on_open_url_{};
  std::function<void()> on_toggle_fullscreen_{};
  std::function<void()> on_window_minimize_{};
  std::function<void()> on_window_toggle_maximize_{};
  std::function<void()> on_window_close_{};
  std::function<bool()> query_window_maximized_{};
};

}  // namespace orangutan::vkui
