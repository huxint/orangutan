#include "app/shell.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <oran/core/enum_names.hpp>

#include "app/dispatcher.hpp"
#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kThemeTransitionId = widget_id("app.theme_t");
constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");
constexpr std::uint64_t kWindowCornerId = widget_id("win.corner_r");
constexpr std::uint64_t kSidebarOpenId = widget_id("shell.sidebar_open");
constexpr std::uint64_t kDrawerOpenId = widget_id("shell.drawer_open");
constexpr std::uint64_t kViewEnterId = widget_id("shell.view_enter");
constexpr std::uint64_t kAccountMenuOpenId = widget_id("shell.account_menu.open");
constexpr std::uint64_t kPaletteOpenId = widget_id("palette.open");
constexpr std::uint64_t kPaletteSelYId = widget_id("palette.sel_y");
constexpr std::uint64_t kSettingsOpenId = widget_id("settings.open");
constexpr std::uint64_t kSidebarSplitterId = widget_id("shell.splitter.sidebar");

constexpr float kWindowResizeMargin = 6.0F;
constexpr auto kPrefsSaveDebounce = std::chrono::milliseconds(400);
// Matches `draw_toast_overlay`'s exit fade window so active rendering resumes right before fade-out.
constexpr auto kToastExitWindow = std::chrono::milliseconds(380);

[[nodiscard]] int nav_group_for_view(NavView view) noexcept {
  switch (view) {
    case NavView::chat:
      return 0;
    case NavView::tasks:
    case NavView::routines:
      return 1;
    case NavView::agents:
      return 2;
    case NavView::usage:
      return 3;
    case NavView::files:
    case NavView::memory:
      return 4;
  }
  return 0;
}

}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle & Configuration
// ---------------------------------------------------------------------------

DesktopApp::DesktopApp(AgentBridge& bridge, UiConfig cfg)
    : bridge_(bridge), prefs_(cfg.initial_prefs), persist_preferences_(cfg.persist_preferences),
      system_dark_(cfg.system_dark), dark_mode_(cfg.dark_mode), animate_companions_(cfg.animate_companions),
      renderer_info_(std::move(cfg.renderer_info)), view_(cfg.initial_view), inspector_visible_(cfg.inspector_visible),
      window_transparent_(cfg.window_transparent), settings_open_(cfg.initial_settings_page.has_value()) {
  palette_state_.open = cfg.palette_open;
  if (cfg.initial_settings_page.has_value()) {
    settings_state_.active_page = *cfg.initial_settings_page;
    palette_state_.open = false;
  }
  prefs_.ui_zoom = snap_ui_zoom(prefs_.ui_zoom);
  if (cfg.explicit_theme) {
    prefs_.theme = cfg.dark_mode ? ThemeMode::dark : ThemeMode::light;
  }
  sync_effective_theme();
  active_theme_ = dark_mode_ ? dark_ : light_;

  if (std::isfinite(prefs_.sidebar_width) && prefs_.sidebar_width > 0.0F) {
    sidebar_width_ = PrefBounds::kSidebarWidth.clamp(prefs_.sidebar_width);
  }
  if (std::isfinite(prefs_.inspector_width) && prefs_.inspector_width > 0.0F) {
    inspector_width_ = PrefBounds::kInspectorWidth.clamp(prefs_.inspector_width);
  }
  if (persist_preferences_) {
    sidebar_visible_ = prefs_.sidebar_visible;
    if (std::isfinite(prefs_.tasks_split_ratio) && prefs_.tasks_split_ratio > 0.0F) {
      tasks_state_.split_ratio = PrefBounds::kTasksSplitRatio.clamp(prefs_.tasks_split_ratio);
    }
    if (std::isfinite(prefs_.agents_left_width) && prefs_.agents_left_width > 0.0F) {
      agents_state_.left_width = PrefBounds::kAgentsLeftWidth.clamp(prefs_.agents_left_width);
    }
    if (std::isfinite(prefs_.files_tree_width) && prefs_.files_tree_width > 0.0F) {
      files_state_.tree_width = PrefBounds::kFilesTreeWidth.clamp(prefs_.files_tree_width);
    }
    if (std::isfinite(prefs_.memory_left_width) && prefs_.memory_left_width > 0.0F) {
      memory_state_.left_width = PrefBounds::kMemoryLeftWidth.clamp(prefs_.memory_left_width);
    }
    if (!cfg.explicit_view) {
      if (const auto saved_view = core::parse_enum<NavView>(prefs_.last_view)) {
        view_ = *saved_view;
      }
    }
  }
  motion_.set_reduced(prefs_.reduce_motion);
  chat_state_.reduce_motion = prefs_.reduce_motion;

  if (persist_preferences_) {
    if (const auto snap = bridge_.snapshot()) {
      std::string eff_model = !prefs_.default_model.empty() ? prefs_.default_model : snap->settings.model_name;
      ReasoningEffort eff_effort = snap->settings.reasoning_effort;
      if (const auto parsed_effort = core::parse_enum<ReasoningEffort>(prefs_.reasoning_effort)) {
        eff_effort = *parsed_effort;
      }
      if (!prefs_.default_model.empty() || !prefs_.reasoning_effort.empty()) {
        bridge_.set_model_and_effort(std::move(eff_model), eff_effort);
      }
    }
    if (PrefBounds::kContextBudget.contains(prefs_.context_budget)) {
      bridge_.set_context_budget(prefs_.context_budget);
    }
  }

  const std::string target_conv_id = !cfg.initial_conversation_id.empty()
                                         ? cfg.initial_conversation_id
                                         : (persist_preferences_ ? prefs_.last_conversation_id : std::string{});
  if (!target_conv_id.empty()) {
    const auto snap = bridge_.snapshot();
    if (snap && snap->active_conversation_id != target_conv_id &&
        std::ranges::contains(snap->conversations, target_conv_id, &ConversationSummary::id)) {
      bridge_.select_conversation(target_conv_id);
    }
  }

  inspector_state_.active_tab = cfg.initial_inspector_tab;
  chat_state_.inspector_open = inspector_visible_;
  usage_state_.range = cfg.initial_usage_range;
  usage_state_.metric = cfg.initial_usage_metric;
  active_focus_id_ = palette_state_.open ? kPaletteSearchFocusId
                                         : (settings_open_ ? kSettingsSearchFocusId
                                                           : ((view_ == NavView::chat) ? kChatComposerFocusId : 0ULL));
  has_active_editor_ = (active_editor_ptr() != nullptr);

  motion_.snap_spring(kThemeTransitionId, dark_mode_ ? 1.0F : 0.0F);
  motion_.snap_smooth(kWindowFocusId, 1.0F);
  motion_.snap_spring(kSidebarOpenId, sidebar_visible_ ? 1.0F : 0.0F);
  motion_.snap_spring(kInspectorOpenId, inspector_visible_ ? 1.0F : 0.0F);
  motion_.snap_spring(kDrawerOpenId, 0.0F);
  motion_.snap_spring(kViewEnterId, 1.0F);
  motion_.snap_spring(kHubBodyEnterId, 1.0F);
  motion_.snap_spring(kAccountMenuOpenId, 0.0F);
  motion_.snap_spring(kPaletteOpenId, palette_state_.open ? 1.0F : 0.0F);
  motion_.snap_spring(kPaletteSelYId, 0.0F);
  motion_.snap_spring(kSettingsOpenId, settings_open_ ? 1.0F : 0.0F);
}

void DesktopApp::sync_effective_theme() noexcept {
  switch (prefs_.theme) {
    case ThemeMode::system:
      dark_mode_ = system_dark_;
      break;
    case ThemeMode::light:
      dark_mode_ = false;
      break;
    case ThemeMode::dark:
      dark_mode_ = true;
      break;
  }
}

void DesktopApp::mark_prefs_dirty() noexcept {
  if (!persist_preferences_) {
    return;
  }
  prefs_dirty_ = true;
  prefs_save_deadline_ = SteadyClock::now() + kPrefsSaveDebounce;
}

void DesktopApp::set_dark_mode(bool dark) noexcept {
  set_theme_mode(dark ? ThemeMode::dark : ThemeMode::light);
}

void DesktopApp::set_theme_mode(ThemeMode mode) noexcept {
  prefs_.theme = mode;
  sync_effective_theme();
  mark_prefs_dirty();
}

void DesktopApp::on_system_theme_changed(bool system_dark) noexcept {
  system_dark_ = system_dark;
  if (prefs_.theme == ThemeMode::system) {
    sync_effective_theme();
  }
}

void DesktopApp::set_ui_zoom(float zoom) noexcept {
  const float snapped = snap_ui_zoom(zoom);
  if (std::abs(snapped - prefs_.ui_zoom) > 0.005F) {
    prefs_.ui_zoom = snapped;
    mark_prefs_dirty();
  }
}

void DesktopApp::flush_preferences() {
  if (!persist_preferences_ || !prefs_dirty_) {
    return;
  }
  prefs_.animate_companions = animate_companions_;
  prefs_.sidebar_visible = sidebar_visible_;
  prefs_.inspector_visible = inspector_visible_;
  prefs_.sidebar_width = PrefBounds::kSidebarWidth.clamp(sidebar_width_);
  prefs_.inspector_width = PrefBounds::kInspectorWidth.clamp(inspector_width_);
  prefs_.tasks_split_ratio = PrefBounds::kTasksSplitRatio.clamp(tasks_state_.split_ratio);
  prefs_.agents_left_width = PrefBounds::kAgentsLeftWidth.clamp(agents_state_.left_width);
  prefs_.files_tree_width = PrefBounds::kFilesTreeWidth.clamp(files_state_.tree_width);
  prefs_.memory_left_width = PrefBounds::kMemoryLeftWidth.clamp(memory_state_.left_width);
  prefs_.last_view = std::string{core::enum_name(view_)};
  if (const auto snap = bridge_.snapshot(); snap && !snap->active_conversation_id.empty()) {
    prefs_.last_conversation_id = snap->active_conversation_id;
  }
  bridge_.save_preferences(prefs_);
  prefs_dirty_ = false;
  prefs_save_deadline_.reset();
}

void DesktopApp::set_view(NavView v) noexcept {
  sidebar_state_.account_menu_open = false;
  context_menu_open_ = false;
  active_drawer_ = OverlayDrawer::none;
  if (view_ == v) {
    return;
  }
  if (view_ == NavView::chat || v == NavView::chat) {
    detach_chat_reveals(chat_state_);
  }
  const int prev_group = nav_group_for_view(view_);
  const int next_group = nav_group_for_view(v);
  view_ = v;
  mark_prefs_dirty();
  active_drag_id_ = 0ULL;
  drag_started_during_press_ = false;
  if (prev_group != next_group) {
    motion_.snap_spring(kViewEnterId, 0.0F);
  } else {
    motion_.snap_spring(kHubBodyEnterId, 0.0F);
  }
  if (!modal_open()) {
    active_focus_id_ = (v == NavView::chat) ? kChatComposerFocusId : 0ULL;
  }
}

bool DesktopApp::is_window_maximized() const noexcept {
  return query_window_maximized_ ? query_window_maximized_() : false;
}

bool DesktopApp::is_titlebar_drag_point(float x, float y) const noexcept {
  if (modal_open() || active_drawer_ != OverlayDrawer::none || sidebar_state_.account_menu_open || context_menu_open_) {
    return false;
  }
  if (y < 0.0F || y >= kTopDragBandHeight) {
    return false;
  }
  if (last_logical_w_ > 0.0F && (x < 0.0F || x >= last_logical_w_)) {
    return false;
  }
  if (!is_window_maximized()) {
    if (y < kWindowResizeMargin || x < kWindowResizeMargin) {
      return false;
    }
    if (last_logical_w_ > 0.0F && x >= last_logical_w_ - kWindowResizeMargin) {
      return false;
    }
  }
  return !std::ranges::any_of(header_interactive_rects_, [x, y](Rect r) noexcept { return r.contains(x, y); });
}

void DesktopApp::set_window_callbacks(std::function<void()> on_minimize,
                                      std::function<void()> on_toggle_maximize,
                                      std::function<void()> on_close,
                                      std::function<bool()> query_maximized) {
  on_window_minimize_ = std::move(on_minimize);
  on_window_toggle_maximize_ = std::move(on_toggle_maximize);
  on_window_close_ = std::move(on_close);
  query_window_maximized_ = std::move(query_maximized);
}

void DesktopApp::set_clipboard_callback(std::function<void(std::string_view)> on_set,
                                        std::function<std::string()> on_get) {
  on_set_clipboard_ = std::move(on_set);
  on_get_clipboard_ = std::move(on_get);
}

void DesktopApp::set_open_url_callback(std::function<void(std::string_view)> on_open_url) {
  on_open_url_ = std::move(on_open_url);
}

void DesktopApp::set_primary_selection_callback(std::function<void(std::string_view)> on_set_primary) {
  on_set_primary_selection_ = std::move(on_set_primary);
}

void DesktopApp::set_toggle_fullscreen_callback(std::function<void()> on_toggle_fullscreen) {
  on_toggle_fullscreen_ = std::move(on_toggle_fullscreen);
}

void DesktopApp::set_focus(std::uint64_t focus_id) noexcept {
  active_focus_id_ = focus_id;
}

void DesktopApp::clear_toast() noexcept {
  toast_text_.clear();
  toast_action_label_.clear();
  toast_action_cb_ = {};
  toast_deadline_.reset();
}

void DesktopApp::show_toast(std::string text, float duration_sec) {
  if (text.empty()) {
    return;
  }
  toast_text_ = std::move(text);
  const auto dur_ms = static_cast<std::int64_t>(std::lround(std::max(duration_sec, 0.5F) * 1000.0F));
  toast_deadline_ = SteadyClock::now() + std::chrono::milliseconds(dur_ms);
  toast_action_label_.clear();
  toast_action_cb_ = {};
}

void DesktopApp::show_action_toast(std::string text,
                                   std::string action_label,
                                   std::function<void()> on_action,
                                   float duration_sec) {
  if (text.empty()) {
    return;
  }
  toast_text_ = std::move(text);
  const auto dur_ms = static_cast<std::int64_t>(std::lround(std::max(duration_sec, 1.5F) * 1000.0F));
  toast_deadline_ = SteadyClock::now() + std::chrono::milliseconds(dur_ms);
  toast_action_label_ = std::move(action_label);
  toast_action_cb_ = std::move(on_action);
}

void DesktopApp::invoke_toast_action() {
  // Move callback to a local before clearing toast state so it cannot self-destroy during invocation.
  auto cb = std::move(toast_action_cb_);
  clear_toast();
  if (cb) {
    cb();
  }
}

float DesktopApp::toast_remaining_sec(SteadyClock::time_point now) const noexcept {
  if (toast_text_.empty() || !toast_deadline_.has_value()) {
    return 0.0F;
  }
  const auto rem = *toast_deadline_ - now;
  if (rem <= SteadyClock::duration::zero()) {
    return 0.0F;
  }
  return std::chrono::duration<float>(rem).count();
}

void DesktopApp::inspect_team_run(const std::string& run_id) {
  sidebar_state_.account_menu_open = false;
  context_menu_open_ = false;
  if (view_ != NavView::chat) {
    set_view(NavView::chat);
  }
  inspector_state_.active_tab = InspectorTab::coding;
  inspector_state_.selected_team_run_id = run_id;
  inspector_state_.scroll.scroll_to(0.0F, false);
  if (size_class_ != WindowSizeClass::expanded) {
    active_drawer_ = OverlayDrawer::inspector;
    rendered_drawer_ = OverlayDrawer::inspector;
  } else if (!inspector_visible_) {
    inspector_visible_ = true;
    mark_prefs_dirty();
  }
  chat_state_.inspector_open = inspector_effectively_open();
}

void DesktopApp::run_slash_command(std::string_view command) {
  const std::string trimmed = trim_copy(command);
  if (trimmed.empty()) {
    return;
  }
  std::string cmd;
  for (const char ch : trimmed) {
    if (ch == ' ' || ch == '\t' || ch == '\n') {
      break;
    }
    cmd.push_back(ascii_lower(ch));
  }
  if (cmd == "/new") {
    start_new_chat();
  } else if (cmd == "/tasks") {
    set_view(NavView::tasks);
  } else if (cmd == "/routines") {
    set_view(NavView::routines);
  } else if (cmd == "/agents") {
    set_view(NavView::agents);
  } else if (cmd == "/usage") {
    set_view(NavView::usage);
  } else if (cmd == "/library" || cmd == "/files") {
    set_view(NavView::files);
  } else if (cmd == "/memory") {
    set_view(NavView::memory);
  } else if (cmd == "/inspector") {
    toggle_inspector();
  } else if (cmd == "/theme") {
    set_dark_mode(!dark_mode_);
    show_toast(dark_mode_ ? "Dark mode" : "Light mode");
  } else if (cmd == "/settings") {
    open_settings(settings_state_.active_page);
  } else if (cmd == "/clear") {
    chat_state_.composer.clear();
    chat_state_.attached_files.clear();
    chat_state_.replying_to_sender.clear();
    chat_state_.replying_to_text.clear();
    show_toast("Cleared draft");
  }
}

void DesktopApp::toggle_sidebar() noexcept {
  sidebar_state_.account_menu_open = false;
  if (size_class_ == WindowSizeClass::compact) {
    if (active_drawer_ == OverlayDrawer::sidebar) {
      active_drawer_ = OverlayDrawer::none;
    } else {
      active_drawer_ = OverlayDrawer::sidebar;
      rendered_drawer_ = OverlayDrawer::sidebar;
    }
  } else {
    sidebar_visible_ = !sidebar_visible_;
    mark_prefs_dirty();
  }
  active_drag_id_ = 0ULL;
}

void DesktopApp::toggle_inspector() noexcept {
  sidebar_state_.account_menu_open = false;
  if (view_ != NavView::chat) {
    set_view(NavView::chat);
    if (size_class_ != WindowSizeClass::expanded) {
      active_drawer_ = OverlayDrawer::inspector;
      rendered_drawer_ = OverlayDrawer::inspector;
    } else {
      inspector_visible_ = true;
      mark_prefs_dirty();
    }
    chat_state_.inspector_open = inspector_effectively_open();
    active_drag_id_ = 0ULL;
    return;
  }
  if (size_class_ != WindowSizeClass::expanded) {
    if (active_drawer_ == OverlayDrawer::inspector) {
      active_drawer_ = OverlayDrawer::none;
    } else {
      active_drawer_ = OverlayDrawer::inspector;
      rendered_drawer_ = OverlayDrawer::inspector;
    }
  } else {
    inspector_visible_ = !inspector_visible_;
    mark_prefs_dirty();
  }
  chat_state_.inspector_open = inspector_effectively_open();
  active_drag_id_ = 0ULL;
}

CommandPaletteCallbacks DesktopApp::make_palette_callbacks() {
  return CommandPaletteCallbacks{
      .dark_mode = dark_mode_,
      .animate_companions = animate_companions_,
      .active_settings_page = settings_state_.active_page,
      .on_close = [this]() { close_command_palette(); },
      .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
      .on_select_view = [this](NavView next) { set_view(next); },
      .on_open_settings = [this](SettingsPage page, std::string_view hid) { open_settings(page, hid); },
      .on_toggle_theme =
          [this]() {
            set_dark_mode(!dark_mode_);
            show_toast(dark_mode_ ? "Dark mode" : "Light mode");
          },
      .on_toggle_inspector = [this]() { toggle_inspector(); },
      .on_toggle_sidebar = [this]() { toggle_sidebar(); },
      .on_new_chat = [this]() { start_new_chat(); },
      .on_select_conversation =
          [this](const std::string& cid) {
            dispatch(SelectConversationIntent{.conversation_id = cid, .mark_read = true});
            set_view(NavView::chat);
            active_focus_id_ = kChatComposerFocusId;
          },
      .on_select_thread =
          [this](const std::string& tid) {
            tasks_state_.selected_thread_id = tid;
            set_view(NavView::tasks);
          },
      .on_open_file = [this](const std::string& rel) { open_workspace_file(rel); },
      .on_open_memory_note =
          [this](const std::string& nid) {
            memory_state_.selected_note_id = nid;
            memory_state_.creating_note = false;
            memory_state_.editing_note_id.clear();
            memory_state_.editing_original_scope.clear();
            memory_state_.scroll.scroll_to(0.0F, true);
            set_view(NavView::memory);
          },
  };
}

void DesktopApp::open_command_palette() {
  sidebar_state_.account_menu_open = false;
  active_drawer_ = OverlayDrawer::none;
  if (settings_open_) {
    close_settings();
  }
  if (!palette_state_.open) {
    palette_state_.prev_focus_id = active_focus_id_;
  }
  palette_state_.open = true;
  palette_state_.editor.clear();
  palette_state_.last_query.clear();
  palette_state_.selected_idx = 0;
  palette_state_.scroll.scroll_to(0.0F, true);
  palette_state_.scroll_to_selected = false;
  motion_.snap_spring(kPaletteSelYId, 0.0F);
  active_focus_id_ = kPaletteSearchFocusId;
  active_drag_id_ = 0ULL;
  drag_started_during_press_ = false;
}

void DesktopApp::close_command_palette() noexcept {
  if (!palette_state_.open) {
    return;
  }
  palette_state_.open = false;
  palette_state_.scroll_to_selected = false;
  if (active_focus_id_ == kPaletteSearchFocusId) {
    if (palette_state_.prev_focus_id != 0ULL && palette_state_.prev_focus_id != kPaletteSearchFocusId) {
      active_focus_id_ = palette_state_.prev_focus_id;
    } else {
      active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
    }
  }
}

void DesktopApp::open_settings(SettingsPage page, std::string_view highlight_id) {
  sidebar_state_.account_menu_open = false;
  active_drawer_ = OverlayDrawer::none;
  if (palette_state_.open) {
    close_command_palette();
  }
  if (!settings_open_) {
    settings_prev_focus_id_ = active_focus_id_;
  }
  settings_open_ = true;
  settings_state_.active_page = page;
  settings_state_.search_editor.clear();
  settings_state_.model_dropdown_open = false;
  settings_state_.body_scroll.scroll_to(0.0F, true);
  if (!highlight_id.empty()) {
    settings_state_.highlight_setting_id = std::string{highlight_id};
    settings_state_.highlight_timer = 1.4F;
  } else {
    settings_state_.highlight_setting_id.clear();
    settings_state_.highlight_timer = 0.0F;
  }
  active_focus_id_ = kSettingsSearchFocusId;
  active_drag_id_ = 0ULL;
  drag_started_during_press_ = false;
}

void DesktopApp::close_settings() noexcept {
  if (!settings_open_) {
    return;
  }
  settings_open_ = false;
  settings_state_.model_dropdown_open = false;
  if (active_focus_id_ == kSettingsSearchFocusId) {
    if (settings_prev_focus_id_ != 0ULL && settings_prev_focus_id_ != kSettingsSearchFocusId &&
        settings_prev_focus_id_ != kPaletteSearchFocusId) {
      active_focus_id_ = settings_prev_focus_id_;
    } else {
      active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
    }
  }
}

void DesktopApp::open_workspace_file(const std::string& rel_path) {
  files_state_.selected_path = rel_path;
  files_state_.cached_path.clear();
  files_state_.preview_scroll.scroll_to(0.0F, true);
  if (!files_state_.filter_editor.empty() && !icontains(rel_path, files_state_.filter_editor.text())) {
    files_state_.filter_editor.clear();
  }
  std::size_t pos = rel_path.find('/');
  while (pos != std::string::npos) {
    files_state_.collapsed_dirs.erase(rel_path.substr(0U, pos));
    pos = rel_path.find('/', pos + 1U);
  }
  set_view(NavView::files);
}

void DesktopApp::prefill_chat_composer(std::string_view prompt) {
  const std::string text = trim_copy(prompt);
  if (text.empty()) {
    return;
  }
  chat_state_.composer.set_text(text);
  set_view(NavView::chat);
  active_focus_id_ = kChatComposerFocusId;
  show_toast("Drafted prompt in Chat");
}

void DesktopApp::dispatch(const DesktopIntent& intent) {
  DispatchContext dctx{
      .bridge = bridge_,
      .prefs = prefs_,
      .mark_prefs_dirty = [this]() { mark_prefs_dirty(); },
      .show_toast = [this](std::string msg) { show_toast(std::move(msg)); },
      .show_action_toast =
          [this](std::string msg, std::string act_lbl, std::function<void()> act_cb) {
            show_action_toast(std::move(msg), std::move(act_lbl), std::move(act_cb));
          },
      .set_view = [this](NavView v) { set_view(v); },
      .set_focus = [this](std::uint64_t fid) { set_focus(fid); },
      .converge_chat_reveals = [this]() { converge_chat_reveals(chat_state_); },
      .open_workspace_file = [this](const std::string& rel) { open_workspace_file(rel); },
  };
  dispatch_intent(intent, dctx);
  if (std::holds_alternative<SelectConversationIntent>(intent) ||
      std::holds_alternative<NewConversationIntent>(intent) || std::holds_alternative<CreateChannelIntent>(intent) ||
      std::holds_alternative<SelectAgentDmIntent>(intent)) {
    mark_prefs_dirty();
  }
}

void DesktopApp::drain_intents() {
  const auto pending = intent_queue_.take();
  for (const auto& intent : pending) {
    dispatch(intent);
  }
  if (!pending.empty()) {
    last_frame_demand_ = FrameDemand::active;
  }
}

void DesktopApp::start_new_chat() {
  sidebar_state_.creating_channel = false;
  sidebar_state_.renaming_conv_id.clear();
  dispatch(NewConversationIntent{});
}

void DesktopApp::commit_sidebar_rename() {
  if (sidebar_state_.renaming_conv_id.empty()) {
    return;
  }
  const std::string next_title = trim_copy(sidebar_state_.rename_editor.text());
  if (!next_title.empty()) {
    dispatch(RenameConversationIntent{.conversation_id = sidebar_state_.renaming_conv_id, .title = next_title});
  }
  sidebar_state_.renaming_conv_id.clear();
  sidebar_state_.rename_editor.clear();
  active_focus_id_ = kChatComposerFocusId;
}

void DesktopApp::submit_new_channel() {
  std::string title = trim_copy(sidebar_state_.new_channel_editor.text());
  if (title.empty()) {
    return;
  }
  if (!title.starts_with('#')) {
    title.insert(title.begin(), '#');
  }
  const auto snap = bridge_.snapshot();
  const CompanionId lead = snap ? snap->lead_companion : CompanionId::oran;
  dispatch(CreateChannelIntent{.title = std::move(title), .members = {lead}});
  sidebar_state_.new_channel_editor.clear();
  sidebar_state_.creating_channel = false;
}

bool DesktopApp::consume_attention_request() noexcept {
  if (!pending_attention_flash_) {
    return false;
  }
  pending_attention_flash_ = false;
  return true;
}

// ---------------------------------------------------------------------------
// Frame Tick & Top-Level Rendering
// ---------------------------------------------------------------------------

void DesktopApp::tick(float dt_sec) {
  dt_sec_ = std::clamp(dt_sec, 0.0001F, 0.05F);
  time_sec_ += dt_sec_;
  const auto now = SteadyClock::now();
  if (toast_deadline_.has_value() && now >= *toast_deadline_) {
    clear_toast();
  }
  for (float& bounce : sidebar_state_.pet_bounces) {
    if (bounce > 0.0F) {
      bounce = std::max(0.0F, bounce - dt_sec_ * 2.6F);
    }
  }
  if (prefs_dirty_ && prefs_save_deadline_.has_value() && now >= *prefs_save_deadline_) {
    flush_preferences();
  }
}

void DesktopApp::render(DrawList& dl, FontAtlas& atlas, float logical_w, float logical_h, float dpr, bool step_time) {
  const float frame_dt = step_time ? dt_sec_ : 0.0F;
  motion_.begin_frame(frame_dt);
  const bool maximized_now = is_window_maximized();
  const bool max_changed = layout_initialized_ && (maximized_now != last_maximized_);
  const float dw = layout_initialized_ ? std::abs(logical_w - last_logical_w_) : 0.0F;
  const float dh = layout_initialized_ ? std::abs(logical_h - last_logical_h_) : 0.0F;
  const bool width_changed = layout_initialized_ && dw > 0.5F;
  const bool size_changed = layout_initialized_ && (dw > 0.5F || dh > 0.5F);
  resize_drag_timer_ = std::max(0.0F, resize_drag_timer_ - frame_dt);
  if (size_changed && !max_changed) {
    resize_drag_timer_ = 0.06F;
  } else if (max_changed) {
    resize_drag_timer_ = 0.0F;
  }
  const bool live_resizing = (resize_drag_timer_ > 0.0F);
  last_logical_w_ = logical_w;
  last_logical_h_ = logical_h;
  last_maximized_ = maximized_now;
  if (!layout_initialized_) {
    layout_initialized_ = true;
    size_class_ = classify_window_width(logical_w);
    motion_.snap_spring(kSidebarOpenId, sidebar_is_docked(size_class_) ? 1.0F : 0.0F);
    motion_.snap_spring(kInspectorOpenId, inspector_is_docked(size_class_) ? 1.0F : 0.0F);
    motion_.snap_smooth(kHeaderSidebarToggleId, sidebar_is_docked(size_class_) ? 0.0F : 1.0F);
    const float init_win_r = (!maximized_now && window_transparent_) ? kWindowCornerRadius : 0.0F;
    motion_.snap_spring(kWindowCornerId, init_win_r);
  } else if (width_changed) {
    const WindowSizeClass next_sc = classify_window_width_hysteresis(logical_w, size_class_);
    if (next_sc != size_class_) {
      size_class_ = next_sc;
      if (active_drawer_ == OverlayDrawer::sidebar && size_class_ != WindowSizeClass::compact) {
        const float promoted_t =
            live_resizing ? 1.0F : std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(1.0F), 0.0F, 1.0F);
        active_drawer_ = OverlayDrawer::none;
        rendered_drawer_ = OverlayDrawer::none;
        motion_.snap_spring(kDrawerOpenId, 0.0F);
        if (sidebar_visible_) {
          motion_.snap_spring(kSidebarOpenId, promoted_t);
        }
      } else if (active_drawer_ == OverlayDrawer::inspector && size_class_ == WindowSizeClass::expanded) {
        const float promoted_t =
            live_resizing ? 1.0F : std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(1.0F), 0.0F, 1.0F);
        active_drawer_ = OverlayDrawer::none;
        rendered_drawer_ = OverlayDrawer::none;
        motion_.snap_spring(kDrawerOpenId, 0.0F);
        if (inspector_visible_) {
          motion_.snap_spring(kInspectorOpenId, promoted_t);
        }
      }
      if (live_resizing) {
        motion_.snap_spring(kSidebarOpenId, sidebar_is_docked(size_class_) ? 1.0F : 0.0F);
        motion_.snap_spring(kInspectorOpenId, inspector_is_docked(size_class_) ? 1.0F : 0.0F);
        motion_.snap_smooth(kHeaderSidebarToggleId, sidebar_is_docked(size_class_) ? 0.0F : 1.0F);
      }
    }
  }

  const float theme_t =
      std::clamp(motion_.spring(kThemeTransitionId, dark_mode_ ? 1.0F : 0.0F, kSpringGentle), 0.0F, 1.0F);
  active_theme_ = lerp_theme(light_, dark_, theme_t);

  atlas.begin_frame();
  dl.clear(logical_w, logical_h, dpr);
  dl.set_dark_surface(active_theme_.dark);
  dl.set_cursor(mouse_x_, mouse_y_);

  const Theme& th = active_theme_;
  const auto snap_ptr = bridge_.snapshot();
  const AgentSnapshot& snap = *snap_ptr;
  if (snap.due_reminder_seq != last_due_reminder_seq_) {
    last_due_reminder_seq_ = snap.due_reminder_seq;
    if (!snap.due_reminder_notice.empty()) {
      show_toast(snap.due_reminder_notice, 4.5F);
    }
  }
  if (snap.storage_error_seq != last_storage_error_seq_) {
    last_storage_error_seq_ = snap.storage_error_seq;
    if (!snap.storage_error_notice.empty()) {
      show_toast(snap.storage_error_notice, 5.0F);
    }
  }
  if (snap.attention_seq != last_attention_seq_) {
    last_attention_seq_ = snap.attention_seq;
    if (!window_focused_) {
      pending_attention_flash_ = true;
    }
  }

  // Auto-open the docked Right Inspector (Activity tab) once when a new dynamic Agent Team starts
  // on expanded viewports, respecting manual close thereafter.
  if (snap.active_team_run.has_value()) {
    const ParallelRunView& tr = *snap.active_team_run;
    const bool live_team = (tr.phase == "planning" || tr.phase == "working" || tr.phase == "waiting");
    if (live_team && !tr.id.empty() && tr.id != auto_opened_team_run_id_) {
      auto_opened_team_run_id_ = tr.id;
      inspector_state_.active_tab = InspectorTab::coding;
      inspector_state_.selected_team_run_id = tr.id;
      if (size_class_ == WindowSizeClass::expanded && !inspector_visible_) {
        inspector_visible_ = true;
        chat_state_.inspector_open = true;
      }
    }
  }

  const bool drawer_capturing = active_drawer_ != OverlayDrawer::none;
  UiCtx ctx{
      .dl = dl,
      .atlas = atlas,
      .theme = th,
      .motion = &motion_,
      .logical_w = logical_w,
      .logical_h = logical_h,
      .dpr = dpr,
      .time_sec = time_sec_,
      .dt_sec = frame_dt,
      .window_resizing = live_resizing,
      .mouse_x = (modal_open() || drawer_capturing || context_menu_open_) ? -1.0F : mouse_x_,
      .mouse_y = (modal_open() || drawer_capturing || context_menu_open_) ? -1.0F : mouse_y_,
      .mouse_down = mouse_down_,
      .mouse_pressed = pending_mouse_pressed_,
      .mouse_released = pending_mouse_released_,
      .double_clicked = pending_double_click_,
      .shift_down = shift_down_,
      .wheel_dx = pending_wheel_dx_,
      .wheel_dy = pending_wheel_dy_,
      .wheel_consumed = false,
      .active_focus_id = active_focus_id_,
      .active_drag_id = active_drag_id_,
      .drag_anchor_y = drag_anchor_y_,
      .drag_initial_scroll = drag_initial_scroll_,
      .desired_cursor = CursorKind::arrow,
      .text_selection = &text_selection_,
      .pending_tooltip = std::nullopt,
      .on_copy_text =
          [this](std::string_view text) {
            if (on_set_clipboard_) {
              on_set_clipboard_(text);
            }
          },
      .on_paste_text = [this]() -> std::string { return on_get_clipboard_ ? on_get_clipboard_() : std::string{}; },
      .on_set_primary_selection =
          [this](std::string_view text) {
            if (on_set_primary_selection_) {
              on_set_primary_selection_(text);
            }
          },
      .on_open_url =
          [this](std::string_view url) {
            if (on_open_url_) {
              on_open_url_(url);
            }
          },
      .on_show_toast = [this](std::string msg) { show_toast(std::move(msg)); },
  };
  ctx.adopt_buffers(ui_ctx_buffers_);

  dl.rect(Rect{0.0F, 0.0F, logical_w, logical_h}, 0.0F, th.bg);

  // Unified left sidebar geometry (docked or slide-over drawer depending on viewport size class).
  const bool docked_sidebar_target = sidebar_is_docked(size_class_);
  const float sidebar_open_t =
      std::clamp(motion_.spring(kSidebarOpenId, docked_sidebar_target ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);
  const float drawer_open_t =
      std::clamp(motion_.spring(kDrawerOpenId, drawer_capturing ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);
  if (drawer_capturing) {
    rendered_drawer_ = active_drawer_;
  } else if (drawer_open_t <= 0.005F) {
    rendered_drawer_ = OverlayDrawer::none;
  }
  const bool drawer_showing = rendered_drawer_ != OverlayDrawer::none && drawer_open_t > 0.005F;
  const bool sb_interactive = !modal_open() && !drawer_capturing && docked_sidebar_target && sidebar_open_t > 0.98F;

  constexpr float kMinSbW = PrefBounds::kSidebarWidth.min;
  constexpr float kMaxSbW = PrefBounds::kSidebarWidth.max;
  const float max_sb_w = std::clamp(logical_w - kMinChatWidth - kShellGap, kMinSbW, kMaxSbW);
  const VerticalSplitterSpec sb_spec{
      .id = kSidebarSplitterId,
      .bounds = Rect{0.0F, kShellGap, logical_w, std::max(0.0F, logical_h - kShellGap * 2.0F)},
      .default_size = kSidebarWidth,
      .min_size = std::min(kMinSbW, max_sb_w),
      .max_size = max_sb_w,
      .anchor_right = false,
  };
  VerticalSplitterResult sb_res = begin_vertical_splitter(ctx, sb_spec, sidebar_width_, sb_interactive);
  if (sb_res.drag_ended || sb_res.reset_triggered) {
    mark_prefs_dirty();
  }

  const float full_sb_w = std::round(std::clamp(sb_res.size, std::min(kMinSbW, max_sb_w), max_sb_w));
  const float eff_sb_w = std::round(full_sb_w * sidebar_open_t);
  sb_res.divider_x = eff_sb_w;

  const SidebarCallbacks sidebar_cbs = build_sidebar_callbacks();
  if (eff_sb_w >= 1.0F) {
    const Rect sb_clip{0.0F, 0.0F, eff_sb_w, logical_h};
    const Rect full_sb{-(full_sb_w - eff_sb_w), 0.0F, full_sb_w, logical_h};
    const bool gliding = sidebar_open_t > 0.005F && sidebar_open_t < 0.995F;
    const float prev_op = dl.opacity();
    ctx.push_clip(sb_clip);
    if (gliding) {
      dl.set_opacity(prev_op * (0.45F + 0.55F * sidebar_open_t));
    }
    render_sidebar(ctx, intent_queue_, snap, full_sb, sidebar_state_, sidebar_cbs);
    if (gliding) {
      dl.set_opacity(prev_op);
    }
    ctx.pop_clip();
  }

  // Main content sheet inset 6px on top/right/bottom (and 6px left when sidebar is collapsed).
  const float left_gap = std::round(kShellGap * (1.0F - sidebar_open_t));
  const float main_x = eff_sb_w + left_gap;
  const float main_w = std::max(0.0F, logical_w - main_x - kShellGap);
  const float main_h = std::max(0.0F, logical_h - kShellGap * 2.0F);
  const float target_main_x = docked_sidebar_target ? full_sb_w : kShellGap;
  const float target_main_w = std::max(0.0F, logical_w - target_main_x - kShellGap);
  const Rect main_clip{main_x, kShellGap, main_w, main_h};

  const float view_enter_t = std::clamp(motion_.spring(kViewEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float view_offset_y = (1.0F - view_enter_t) * 6.0F;
  const Rect main_area = view_offset_y > 0.05F ? main_clip.translated(0.0F, view_offset_y) : main_clip;
  const float prev_view_op = dl.opacity();
  const bool animating_view = view_enter_t < 0.999F;
  if (animating_view) {
    ctx.push_clip(main_clip);
    dl.set_opacity(prev_view_op * std::clamp(0.35F + 0.65F * view_enter_t, 0.0F, 1.0F));
  }

  const float prev_tasks_split = tasks_state_.split_ratio;
  const float prev_files_tree = files_state_.tree_width;
  const float prev_mem_left = memory_state_.left_width;
  switch (view_) {
    case NavView::chat:
      render_chat_workspace(ctx, snap, main_area, docked_sidebar_target, target_main_w);
      break;
    case NavView::agents:
      draw_sheet(ctx, main_area, kSheetRadius);
      render_agents_hub(ctx, snap, main_area, !docked_sidebar_target);
      break;
    case NavView::usage:
      draw_sheet(ctx, main_area, kSheetRadius);
      render_usage_hub(ctx, snap, main_area, !docked_sidebar_target);
      break;
    case NavView::tasks:
    case NavView::routines:
      draw_sheet(ctx, main_area, kSheetRadius);
      render_tasks_hub(ctx, snap, main_area, !docked_sidebar_target);
      break;
    case NavView::files:
    case NavView::memory:
      draw_sheet(ctx, main_area, kSheetRadius);
      render_files_hub(ctx, snap, main_area, !docked_sidebar_target);
      break;
  }
  if (std::abs(tasks_state_.split_ratio - prev_tasks_split) > 0.002F ||
      std::abs(files_state_.tree_width - prev_files_tree) > 0.5F ||
      std::abs(memory_state_.left_width - prev_mem_left) > 0.5F) {
    mark_prefs_dirty();
  }

  if (animating_view) {
    dl.set_opacity(prev_view_op);
    ctx.pop_clip();
  }

  if (eff_sb_w >= 1.0F) {
    draw_vertical_splitter(ctx, sb_spec, sb_res, sb_interactive);
  }

  // Fixed top-right borderless CSD window controls anchored identically across views & inspector glides.
  const Rect win_ctl_header{logical_w - kShellGap - kWindowControlsReserve,
                            kShellGap,
                            kWindowControlsReserve,
                            kHeaderBarHeight};
  const WindowChromeCallbacks win_cbs{
      .window_focused = window_focused_,
      .window_maximized = maximized_now,
      .on_minimize = on_window_minimize_,
      .on_toggle_maximize = on_window_toggle_maximize_,
      .on_close = on_window_close_,
  };
  const bool sep_before_win_ctl = !(view_ == NavView::chat && inspector_is_docked(size_class_));
  draw_window_controls(ctx, win_ctl_header, win_cbs, sep_before_win_ctl);

  // Snapshot interactive controls intersecting the top drag band so empty header space drags cleanly.
  header_interactive_rects_.clear();
  for (const HitTarget& hr : ctx.hits) {
    if (hr.rect.y < kTopDragBandHeight && hr.rect.bottom() > 0.0F) {
      header_interactive_rects_.push_back(hr.rect);
    }
  }
  if (pending_double_click_ && active_drag_id_ == 0ULL && is_titlebar_drag_point(mouse_x_, mouse_y_)) {
    if (on_window_toggle_maximize_) {
      on_window_toggle_maximize_();
    }
  }

  // Slide-over drawers (Compact sidebar drawer & Compact/Medium inspector drawer).
  if (drawer_capturing && !modal_open()) {
    ctx.mouse_x = mouse_x_;
    ctx.mouse_y = mouse_y_;
    ctx.scroll_regions.clear();
  }
  if (drawer_showing) {
    const Rect full_win{0.0F, 0.0F, logical_w, logical_h};
    ctx.push_clip(full_win);
    ctx.dl.rect(full_win, 0.0F, Color{0.0F, 0.0F, 0.0F, (th.dark ? 0.46F : 0.22F) * drawer_open_t});
    if (drawer_capturing) {
      ctx.add_hit(full_win, [this]() { active_drawer_ = OverlayDrawer::none; }, CursorKind::arrow);
    }

    if (rendered_drawer_ == OverlayDrawer::sidebar) {
      const float dw =
          std::round(std::clamp(sidebar_width_, 240.0F, std::max(240.0F, std::min(320.0F, logical_w - 56.0F))));
      const float dx = std::round(kShellGap - (1.0F - drawer_open_t) * (dw + kShellGap));
      const Rect drawer_rect{dx, kShellGap, dw, main_h};
      draw_elevated_surface(ctx, drawer_rect, kSheetRadius, ElevationTier::modal, th.bg);
      if (drawer_capturing) {
        ctx.add_hit(drawer_rect, {}, CursorKind::arrow);
      }
      ctx.push_clip(drawer_rect);
      render_sidebar(ctx,
                     intent_queue_,
                     snap,
                     Rect{drawer_rect.x, 0.0F, drawer_rect.w, logical_h},
                     sidebar_state_,
                     sidebar_cbs);
      ctx.pop_clip();
    } else if (rendered_drawer_ == OverlayDrawer::inspector) {
      const float dw =
          std::round(std::clamp(inspector_width_, 264.0F, std::max(264.0F, std::min(340.0F, logical_w - 56.0F))));
      const float dx = std::round(logical_w - kShellGap - dw * drawer_open_t);
      const Rect drawer_rect{dx, kShellGap, dw, main_h};
      draw_elevated_surface(ctx, drawer_rect, kSheetRadius, ElevationTier::modal, th.surface);
      if (drawer_capturing) {
        ctx.add_hit(drawer_rect, {}, CursorKind::arrow);
      }
      const InspectorCallbacks insp_cbs = make_inspector_callbacks(true);
      ctx.push_clip(drawer_rect);
      render_inspector_view(ctx, intent_queue_, snap, drawer_rect, inspector_state_, md_cache_, insp_cbs);
      ctx.pop_clip();
    }
    ctx.pop_clip();
  }

  render_sidebar_workspace_menu(ctx, snap, sidebar_state_, sidebar_cbs);

  // Modal layer 1: Centered Settings Overlay Sheet (Ctrl+,)
  const float settings_t =
      std::clamp(motion_.spring(kSettingsOpenId, settings_open_ ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (settings_open_ && !palette_state_.open) {
    ctx.mouse_x = mouse_x_;
    ctx.mouse_y = mouse_y_;
    ctx.pending_tooltip.reset();
    ctx.scroll_regions.clear();
  }
  if (settings_open_ || settings_t > 0.005F) {
    const std::vector<float> ft_samples = recent_frame_times_ms();
    SettingsSheetCallbacks scbs{
        .on_close = [this]() { close_settings(); },
        .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
        .on_set_theme_mode = [this](ThemeMode mode) { set_theme_mode(mode); },
        .on_set_ui_zoom = [this](float z) { set_ui_zoom(z); },
        .on_set_reduce_motion =
            [this](bool next) {
              prefs_.reduce_motion = next;
              motion_.set_reduced(next);
              chat_state_.reduce_motion = next;
              if (next) {
                converge_chat_reveals(chat_state_);
              }
              mark_prefs_dirty();
            },
        .on_set_animate_companions =
            [this](bool next) {
              animate_companions_ = next;
              prefs_.animate_companions = next;
              mark_prefs_dirty();
            },
        .on_set_send_key =
            [this](SendKey sk) {
              prefs_.send_key = sk;
              mark_prefs_dirty();
            },
        .on_set_stream_reveal =
            [this](StreamRevealStyle style) {
              prefs_.stream_reveal = style;
              mark_prefs_dirty();
            },
        .on_set_code_line_numbers =
            [this](bool next) {
              prefs_.code_line_numbers = next;
              mark_prefs_dirty();
            },
        .on_set_collapse_long_code =
            [this](bool next) {
              prefs_.collapse_long_code = next;
              mark_prefs_dirty();
            },
        .on_set_message_details =
            [this](MessageDetails mdm) {
              prefs_.message_details = mdm;
              mark_prefs_dirty();
            },
        .on_open_memory_view =
            [this]() {
              close_settings();
              set_view(NavView::memory);
            },
        .prefs = prefs_,
        .effective_dark = dark_mode_,
        .renderer_info = renderer_info_,
        .recent_frame_times_ms = ft_samples,
    };
    render_settings_sheet(ctx, intent_queue_, snap, settings_state_, md_cache_, settings_open_, settings_t, scbs);
  }

  // Modal layer 2: Command Palette (Ctrl+K)
  if (palette_state_.open) {
    ctx.mouse_x = mouse_x_;
    ctx.mouse_y = mouse_y_;
    ctx.pending_tooltip.reset();
    ctx.scroll_regions.clear();
  }
  const CommandPaletteCallbacks palette_cbs = make_palette_callbacks();
  render_command_palette(ctx, snap, palette_state_, palette_cbs);

  active_focus_id_ = ctx.active_focus_id;
  active_drag_id_ = ctx.active_drag_id;
  drag_anchor_y_ = ctx.drag_anchor_y;
  drag_initial_scroll_ = ctx.drag_initial_scroll;
  last_ime_rect_ = ctx.active_ime_rect;
  last_context_menus_ = ctx.context_menus;

  // Render context menu, tooltip, and toast overlays BEFORE click dispatch so clicking [Undo]
  // or a menu item hits the topmost target cleanly without leaking underneath.
  if (context_menu_open_) {
    ctx.mouse_x = mouse_x_;
    ctx.mouse_y = mouse_y_;
    ctx.pending_tooltip.reset();
    draw_context_menu_overlay(ctx, context_menu_x_, context_menu_y_, context_menu_items_, [this]() {
      context_menu_open_ = false;
      context_menu_items_.clear();
    });
  }
  const auto now = SteadyClock::now();
  if (toast_deadline_.has_value() && now >= *toast_deadline_) {
    clear_toast();
  }
  ctx.toast_text = toast_text_;
  ctx.toast_timer = toast_remaining_sec(now);
  ctx.toast_action_label = toast_action_label_;
  ctx.toast_action_cb =
      toast_action_cb_ ? std::function<void()>{[this]() { invoke_toast_action(); }} : std::function<void()>{};
  draw_tooltip_overlay(ctx);
  draw_toast_overlay(ctx);

  // Step the outer window corner spring BEFORE sampling `motion_.has_active_motion()` into `last_frame_demand_`.
  const float target_win_r = (!maximized_now && window_transparent_) ? kWindowCornerRadius : 0.0F;
  const float anim_win_r =
      std::clamp(motion_.spring_px(kWindowCornerId, target_win_r, kSpringResize, true), 0.0F, kWindowCornerRadius);
  if ((!maximized_now || anim_win_r > 0.2F) && logical_w > 2.0F && logical_h > 2.0F) {
    dl.set_window_corner_radius(anim_win_r);
    const float border_alpha = maximized_now ? std::clamp(anim_win_r / kWindowCornerRadius, 0.0F, 1.0F) : 1.0F;
    const float focus_t = motion_.peek_smooth(kWindowFocusId).value_or(window_focused_ ? 1.0F : 0.0F);
    const Color frame_col = th.surface_edge((0.9F + 0.35F * focus_t) * border_alpha);
    dl.rect(Rect{0.0F, 0.0F, logical_w, logical_h}, anim_win_r, Color{0.0F, 0.0F, 0.0F, 0.0F}, frame_col, 1.0F);
  } else {
    dl.set_window_corner_radius(0.0F);
  }

  desired_cursor_ = ctx.desired_cursor;

  const bool toast_exiting = toast_deadline_.has_value() && (now + kToastExitWindow >= *toast_deadline_);
  if (motion_.has_active_motion() || toast_exiting || active_drag_id_ != 0ULL || atlas.atlas_overflowed()) {
    ctx.request_frame(FrameDemand::active);
  }
  if (snap.busy && window_focused_) {
    ctx.request_frame(FrameDemand::ambient);
  }
  if (!step_time && static_cast<std::uint8_t>(last_frame_demand_) > static_cast<std::uint8_t>(ctx.frame_demand)) {
    ctx.request_frame(last_frame_demand_);
  }
  last_frame_demand_ = ctx.frame_demand;
  last_rendered_revision_ = snap.revision;

  if (active_drag_id_ != 0ULL) {
    drag_started_during_press_ = true;
  }

  if (std::abs(pending_wheel_dy_) > 1e-4F) {
    if (!ctx.wheel_consumed && !context_menu_open_) {
      ctx.dispatch_wheel(mouse_x_, mouse_y_, pending_wheel_dy_, 48.0F);
    }
    pending_wheel_dy_ = 0.0F;
  }
  pending_wheel_dx_ = 0.0F;

  if (pending_mouse_pressed_ && !ctx.selection_hit_this_frame && !modal_open() && !context_menu_open_) {
    text_selection_.clear();
  }

  if (pending_mouse_released_) {
    text_selection_.press_tracking = false;
    if (!drag_started_during_press_ && active_drag_id_ == 0ULL) {
      ctx.dispatch_click(mouse_press_x_, mouse_press_y_, mouse_release_x_, mouse_release_y_);
      last_frame_demand_ = FrameDemand::active;
    }
    active_drag_id_ = 0ULL;
    drag_started_during_press_ = false;
    pending_mouse_released_ = false;
  }
  drain_intents();
  ctx.release_buffers(ui_ctx_buffers_);

  pending_mouse_pressed_ = false;
  pending_double_click_ = false;
  has_active_editor_ = (active_editor_ptr() != nullptr);
}

int DesktopApp::next_wait_timeout_ms(const FontAtlas& atlas) const noexcept {
  if (last_frame_demand_ == FrameDemand::active || atlas.atlas_overflowed() ||
      bridge_.revision() != last_rendered_revision_) {
    return 0;
  }
  int timeout_ms = (last_frame_demand_ == FrameDemand::ambient) ? 33 : (has_active_editor_ ? 530 : 1000);
  const auto now = SteadyClock::now();
  auto clamp_to_deadline = [&timeout_ms, now](SteadyClock::time_point deadline) noexcept {
    if (deadline <= now) {
      timeout_ms = 0;
      return;
    }
    const auto rem_ms = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
    timeout_ms = std::min(timeout_ms, static_cast<int>(std::min<std::int64_t>(rem_ms, 60'000)));
  };
  if (prefs_dirty_ && prefs_save_deadline_.has_value()) {
    clamp_to_deadline(*prefs_save_deadline_);
  }
  if (toast_deadline_.has_value()) {
    const auto exit_start = *toast_deadline_ - kToastExitWindow;
    clamp_to_deadline(now < exit_start ? exit_start : *toast_deadline_);
  }
  return timeout_ms;
}

void DesktopApp::record_frame_time_ms(float ms) noexcept {
  if (!std::isfinite(ms) || ms < 0.0F) {
    return;
  }
  frame_times_ms_[frame_time_cursor_] = ms;
  frame_time_cursor_ = (frame_time_cursor_ + 1U) % frame_times_ms_.size();
  if (frame_time_count_ < frame_times_ms_.size()) {
    ++frame_time_count_;
  }
}

std::vector<float> DesktopApp::recent_frame_times_ms() const {
  std::vector<float> out;
  out.reserve(frame_time_count_);
  const std::size_t start = frame_time_count_ < frame_times_ms_.size() ? 0U : frame_time_cursor_;
  for (std::size_t i = 0U; i < frame_time_count_; ++i) {
    out.push_back(frame_times_ms_[(start + i) % frame_times_ms_.size()]);
  }
  return out;
}

}  // namespace orangutan::vkui
