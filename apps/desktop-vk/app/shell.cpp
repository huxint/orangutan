#include "app/shell.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/dispatcher.hpp"
#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kThemeTransitionId = widget_id("app.theme_t");
constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");
constexpr std::uint64_t kWindowCornerId = widget_id("win.corner_r");
constexpr std::uint64_t kSidebarOpenId = widget_id("shell.sidebar_open");
constexpr std::uint64_t kInspectorOpenId = widget_id("shell.inspector_open");
constexpr std::uint64_t kDrawerOpenId = widget_id("shell.drawer_open");
constexpr std::uint64_t kViewEnterId = widget_id("shell.view_enter");
constexpr std::uint64_t kHubBodyEnterId = widget_id("shell.hub_body_enter");
constexpr std::uint64_t kAccountMenuOpenId = widget_id("shell.account_menu.open");
constexpr std::uint64_t kPaletteOpenId = widget_id("palette.open");
constexpr std::uint64_t kPaletteSelYId = widget_id("palette.sel_y");
constexpr std::uint64_t kSettingsOpenId = widget_id("settings.open");
constexpr std::uint64_t kSidebarSplitterId = widget_id("shell.splitter.sidebar");
constexpr std::uint64_t kInspectorSplitterId = widget_id("shell.splitter.inspector");

constexpr std::uint64_t kMemoryNewTitleFocusId = widget_id("view.memory.new_title");
constexpr std::uint64_t kMemoryNewBodyFocusId = widget_id("view.memory.new_body");
constexpr std::uint64_t kMemorySearchFocusId = widget_id("view.memory.search");
constexpr std::uint64_t kFilesFilterFocusId = widget_id("view.files.filter");
constexpr std::uint64_t kTasksNewTitleFocusId = widget_id("view.tasks.new_title");
constexpr std::uint64_t kRoutineNewTitleFocusId = widget_id("view.routines.new_title");
constexpr std::uint64_t kRoutineNewTriggerFocusId = widget_id("view.routines.new_trigger");
constexpr std::uint64_t kReminderTitleFocusId = widget_id("view.routines.reminder_title");

[[nodiscard]] std::string_view nav_view_slug(NavView v) noexcept {
  switch (v) {
    case NavView::chat:
      return "chat";
    case NavView::tasks:
      return "tasks";
    case NavView::routines:
      return "routines";
    case NavView::agents:
      return "agents";
    case NavView::usage:
      return "usage";
    case NavView::files:
      return "files";
    case NavView::memory:
      return "memory";
  }
  return "chat";
}

[[nodiscard]] std::optional<NavView> parse_nav_view_slug(std::string_view slug) noexcept {
  if (slug == "chat") return NavView::chat;
  if (slug == "tasks") return NavView::tasks;
  if (slug == "routines") return NavView::routines;
  if (slug == "agents") return NavView::agents;
  if (slug == "usage") return NavView::usage;
  if (slug == "files") return NavView::files;
  if (slug == "memory") return NavView::memory;
  return std::nullopt;
}

constexpr float kMinSidebarWidth = 208.0F;
constexpr float kMaxSidebarWidth = 360.0F;
constexpr float kMinInspectorWidth = 248.0F;
constexpr float kMaxInspectorWidth = 440.0F;
constexpr float kMinChatWidth = 360.0F;
constexpr float kWindowResizeMargin = 6.0F;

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

struct InspectorSplit {
  float inspector_w{0.0F};
  float eff_inspector_w{0.0F};
  float chat_w{0.0F};
  float max_inspector_w{kMaxInspectorWidth};
};

[[nodiscard]] InspectorSplit
compute_inspector_split(float main_w, float inspector_t, float pref_inspector_w) noexcept {
  InspectorSplit out{};
  if (main_w <= 0.0F) {
    return out;
  }
  const float insp_t = std::clamp(inspector_t, 0.0F, 1.0F);
  const float avail_insp = std::max(0.0F, main_w - kMinChatWidth);
  const float desired_insp = std::clamp(pref_inspector_w, kMinInspectorWidth, kMaxInspectorWidth);
  float full_insp = insp_t > 0.001F ? std::min(desired_insp, std::max(kMinInspectorWidth, avail_insp)) : 0.0F;
  float eff_insp = full_insp * insp_t;
  if (eff_insp > avail_insp) {
    eff_insp = avail_insp;
    if (insp_t > 0.001F) {
      full_insp = std::max(kMinInspectorWidth, avail_insp);
    }
  }
  out.inspector_w = std::round(full_insp);
  out.eff_inspector_w = std::round(eff_insp);
  out.max_inspector_w = std::clamp(avail_insp, kMinInspectorWidth, kMaxInspectorWidth);
  out.chat_w = std::max(0.0F, main_w - out.eff_inspector_w);
  return out;
}

bool close_doc_table_filter(md::DocInteractionState& ds) noexcept {
  if (!ds.active_filter_block.has_value()) {
    return false;
  }
  const std::size_t bi = *ds.active_filter_block;
  ds.filter_editor.clear();
  static_cast<void>(ds.update_block(bi, [](md::BlockUiState& st) {
    st.filter_open = false;
    st.filter_query.clear();
  }));
  ds.active_filter_block.reset();
  return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle & Configuration
// ---------------------------------------------------------------------------

DesktopApp::DesktopApp(AgentBridge& bridge, UiConfig cfg)
    : bridge_(bridge),
      prefs_(cfg.initial_prefs),
      persist_preferences_(cfg.persist_preferences),
      system_dark_(cfg.system_dark),
      dark_mode_(cfg.dark_mode),
      animate_companions_(cfg.animate_companions),
      renderer_info_(std::move(cfg.renderer_info)),
      view_(cfg.initial_view),
      inspector_visible_(cfg.inspector_visible),
      window_transparent_(cfg.window_transparent),
      settings_open_(cfg.initial_settings_page.has_value()) {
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

  if (prefs_.sidebar_width >= kMinSidebarWidth && prefs_.sidebar_width <= kMaxSidebarWidth) {
    sidebar_width_ = prefs_.sidebar_width;
  }
  if (prefs_.inspector_width >= kMinInspectorWidth && prefs_.inspector_width <= kMaxInspectorWidth) {
    inspector_width_ = prefs_.inspector_width;
  }
  if (persist_preferences_) {
    sidebar_visible_ = prefs_.sidebar_visible;
    tasks_state_.split_ratio = std::clamp(prefs_.tasks_split_ratio, 0.24F, 0.62F);
    agents_state_.left_width = std::clamp(prefs_.agents_left_width, 188.0F, 340.0F);
    files_state_.tree_width = std::clamp(prefs_.files_tree_width, 180.0F, 420.0F);
    memory_state_.left_width = std::clamp(prefs_.memory_left_width, 188.0F, 400.0F);
    if (!cfg.explicit_view) {
      if (const auto saved_view = parse_nav_view_slug(prefs_.last_view)) {
        view_ = *saved_view;
      }
    }
  }
  motion_.set_reduced(prefs_.reduce_motion);
  chat_state_.reduce_motion = prefs_.reduce_motion;

  if (persist_preferences_) {
    const auto snap = bridge_.snapshot();
    std::string eff_model = !prefs_.default_model.empty() ? prefs_.default_model : snap->settings.model_name;
    ReasoningEffort eff_effort = snap->settings.reasoning_effort;
    if (prefs_.reasoning_effort == "low") {
      eff_effort = ReasoningEffort::low;
    } else if (prefs_.reasoning_effort == "medium") {
      eff_effort = ReasoningEffort::medium;
    } else if (prefs_.reasoning_effort == "high") {
      eff_effort = ReasoningEffort::high;
    } else if (prefs_.reasoning_effort == "xhigh") {
      eff_effort = ReasoningEffort::xhigh;
    }
    if (!prefs_.default_model.empty() || !prefs_.reasoning_effort.empty()) {
      bridge_.set_model_and_effort(std::move(eff_model), eff_effort);
    }
    if (prefs_.context_budget >= 16384U && prefs_.context_budget <= 2'000'000U) {
      bridge_.set_context_budget(prefs_.context_budget);
    }
  }

  const std::string target_conv_id = !cfg.initial_conversation_id.empty()
                                         ? cfg.initial_conversation_id
                                         : (persist_preferences_ ? prefs_.last_conversation_id : std::string{});
  if (!target_conv_id.empty()) {
    const auto snap = bridge_.snapshot();
    if (snap && snap->active_conversation_id != target_conv_id &&
        std::ranges::any_of(snap->conversations,
                            [&](const ConversationSummary& c) { return c.id == target_conv_id; })) {
      bridge_.select_conversation(target_conv_id);
    }
  }

  inspector_state_.active_tab = cfg.initial_inspector_tab;
  chat_state_.inspector_open = inspector_visible_;
  usage_state_.range = cfg.initial_usage_range;
  usage_state_.metric = cfg.initial_usage_metric;
  active_focus_id_ = palette_state_.open
                         ? kPaletteSearchFocusId
                         : (settings_open_ ? kSettingsSearchFocusId
                                           : ((view_ == NavView::chat) ? kChatComposerFocusId : 0ULL));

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
  prefs_save_timer_ = 0.40F;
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
  prefs_.sidebar_width = sidebar_width_;
  prefs_.inspector_width = inspector_width_;
  prefs_.tasks_split_ratio = tasks_state_.split_ratio;
  prefs_.agents_left_width = agents_state_.left_width;
  prefs_.files_tree_width = files_state_.tree_width;
  prefs_.memory_left_width = memory_state_.left_width;
  prefs_.last_view = std::string{nav_view_slug(view_)};
  if (const auto snap = bridge_.snapshot(); snap && !snap->active_conversation_id.empty()) {
    prefs_.last_conversation_id = snap->active_conversation_id;
  }
  bridge_.save_preferences(prefs_);
  prefs_dirty_ = false;
  prefs_save_timer_ = 0.0F;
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
  if (modal_open() || active_drawer_ != OverlayDrawer::none || sidebar_state_.account_menu_open) {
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

void DesktopApp::show_toast(std::string text, float duration_sec) {
  if (text.empty()) {
    return;
  }
  toast_text_ = std::move(text);
  toast_timer_ = std::max(duration_sec, 0.5F);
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
  toast_timer_ = std::max(duration_sec, 1.5F);
  toast_action_label_ = std::move(action_label);
  toast_action_cb_ = [this, cb = std::move(on_action)]() mutable {
    toast_action_label_.clear();
    toast_action_cb_ = {};
    if (cb) {
      cb();
    }
  };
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

TextEditor* DesktopApp::active_editor_ptr() noexcept {
  if (palette_state_.open) {
    return &palette_state_.editor;
  }
  if (settings_open_) {
    return active_editor(settings_state_, active_focus_id_);
  }
  if (active_focus_id_ == 0ULL) {
    return nullptr;
  }
  if (sidebar_effectively_open()) {
    if (TextEditor* sb_ed = active_editor(sidebar_state_, active_focus_id_); sb_ed != nullptr) {
      return sb_ed;
    }
  }
  switch (view_) {
    case NavView::chat:
      return active_editor(chat_state_, active_focus_id_);
    case NavView::agents:
      return active_editor(agents_state_, active_focus_id_);
    case NavView::tasks:
      return active_editor(tasks_state_, active_focus_id_);
    case NavView::memory:
      return active_editor(memory_state_, active_focus_id_);
    case NavView::routines:
      return active_editor(routines_state_, active_focus_id_);
    case NavView::files:
      return active_editor(files_state_, active_focus_id_);
    case NavView::usage:
      return nullptr;
  }
  return nullptr;
}

const TextEditor* DesktopApp::active_editor_ptr() const noexcept {
  // View `active_editor` helpers are pure read-only lookups returning non-const `TextEditor*`.
  return const_cast<DesktopApp*>(this)->active_editor_ptr();
}

bool DesktopApp::close_active_table_filter() noexcept {
  switch (view_) {
    case NavView::chat: {
      for (auto& [_, entry] : chat_state_.msg_cache) {
        if (entry.doc_state.active_filter_editor(active_focus_id_) != nullptr) {
          static_cast<void>(close_doc_table_filter(entry.doc_state));
          active_focus_id_ = kChatComposerFocusId;
          return true;
        }
      }
      for (auto& [_, entry] : chat_state_.msg_cache) {
        if (close_doc_table_filter(entry.doc_state)) {
          return true;
        }
      }
      return false;
    }
    case NavView::files: {
      const bool focused = (active_focus_id_ == files_state_.md_state.filter_focus_id());
      if (close_doc_table_filter(files_state_.md_state)) {
        if (focused) {
          active_focus_id_ = 0ULL;
        }
        return true;
      }
      return false;
    }
    case NavView::memory: {
      const bool focused = (active_focus_id_ == memory_state_.md_state.filter_focus_id());
      if (close_doc_table_filter(memory_state_.md_state)) {
        if (focused) {
          active_focus_id_ = 0ULL;
        }
        return true;
      }
      return false;
    }
    case NavView::tasks: {
      const bool focused = (active_focus_id_ == tasks_state_.detail_md_state.filter_focus_id());
      if (close_doc_table_filter(tasks_state_.detail_md_state)) {
        if (focused) {
          active_focus_id_ = 0ULL;
        }
        return true;
      }
      return false;
    }
    case NavView::agents:
    case NavView::routines:
    case NavView::usage:
      return false;
  }
  return false;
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
  if (std::holds_alternative<SelectConversationIntent>(intent) || std::holds_alternative<NewConversationIntent>(intent)) {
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
  const CompanionId lead = bridge_.snapshot()->lead_companion;
  dispatch(CreateChannelIntent{.title = std::move(title), .members = {lead}});
  sidebar_state_.new_channel_editor.clear();
  sidebar_state_.creating_channel = false;
}

void DesktopApp::copy_latest_assistant_message() {
  const auto snap_ptr = bridge_.snapshot();
  const AgentSnapshot& snap = *snap_ptr;
  for (const auto& msg : std::views::reverse(snap.messages)) {
    if (!msg.is_user && !msg.text.empty()) {
      if (on_set_clipboard_) {
        on_set_clipboard_(msg.text);
      }
      show_toast("Copied latest response");
      return;
    }
  }
}

void DesktopApp::scroll_active_view_page(float pages) {
  auto scroll_vp = [pages](ScrollState& st) {
    const float page_px = std::max(180.0F, st.last_viewport_h > 0.5F ? st.last_viewport_h * 0.85F : 320.0F);
    st.scroll_by(-pages * page_px);
  };
  switch (view_) {
    case NavView::chat:
      scroll_vp(chat_state_.scroll);
      break;
    case NavView::agents:
      scroll_vp(agents_state_.scroll);
      break;
    case NavView::usage:
      scroll_vp(usage_state_.scroll);
      break;
    case NavView::tasks:
      scroll_vp(tasks_state_.detail_scroll);
      break;
    case NavView::memory:
      scroll_vp(memory_state_.scroll);
      break;
    case NavView::routines:
      scroll_vp(routines_state_.scroll);
      break;
    case NavView::files:
      scroll_vp(files_state_.preview_scroll);
      break;
  }
}

// ---------------------------------------------------------------------------
// Input Events
// ---------------------------------------------------------------------------

void DesktopApp::on_mouse_move(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
}

void DesktopApp::on_mouse_down(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
  mouse_press_x_ = x;
  mouse_press_y_ = y;
  mouse_down_ = true;
  pending_mouse_pressed_ = true;
  drag_started_during_press_ = false;

  const float dt_click = time_sec_ - last_click_time_sec_;
  const float dist = std::hypot(x - last_click_x_, y - last_click_y_);
  if (dt_click >= 0.0F && dt_click <= 0.35F && dist <= 6.0F) {
    pending_double_click_ = true;
    last_click_time_sec_ = -10.0F;
  } else {
    pending_double_click_ = false;
    last_click_time_sec_ = time_sec_;
    last_click_x_ = x;
    last_click_y_ = y;
  }
}

void DesktopApp::on_mouse_up(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
  mouse_down_ = false;
  pending_mouse_released_ = true;
  mouse_release_x_ = x;
  mouse_release_y_ = y;
}

void DesktopApp::on_right_click(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
  sidebar_state_.account_menu_open = false;
  context_menu_open_ = false;
  context_menu_items_.clear();
  for (const auto& target : std::views::reverse(last_context_menus_)) {
    if (target.rect.contains(x, y) && target.build_items) {
      auto items = target.build_items();
      if (!items.empty()) {
        context_menu_items_ = std::move(items);
        context_menu_x_ = x;
        context_menu_y_ = y;
        context_menu_open_ = true;
        last_frame_demand_ = FrameDemand::active;
      }
      break;
    }
  }
}

void DesktopApp::on_middle_click(float x, float y, std::string_view primary_text) {
  mouse_x_ = x;
  mouse_y_ = y;
  if (primary_text.empty()) {
    return;
  }
  on_paste(primary_text);
  last_frame_demand_ = FrameDemand::active;
}

void DesktopApp::on_file_dropped(std::string_view host_path) {
  if (host_path.empty()) {
    return;
  }
  const auto snap = bridge_.snapshot();
  if (!snap || snap->workspace_path.empty()) {
    return;
  }
  std::error_code ec;
  const auto ws_root = std::filesystem::weakly_canonical(std::filesystem::path{snap->workspace_path}, ec);
  const auto target = std::filesystem::weakly_canonical(std::filesystem::path{host_path}, ec);
  if (ec || std::filesystem::is_directory(target, ec)) {
    show_toast("Drop a workspace file to attach it");
    return;
  }
  const auto rel = std::filesystem::relative(target, ws_root, ec);
  const std::string rel_str = rel.generic_string();
  if (ec || rel_str.empty() || rel_str.starts_with("..")) {
    show_toast("File is outside the current workspace");
    return;
  }
  if (!std::ranges::contains(chat_state_.attached_files, rel_str)) {
    if (chat_state_.attached_files.size() >= 4U) {
      chat_state_.attached_files.erase(chat_state_.attached_files.begin());
    }
    chat_state_.attached_files.push_back(rel_str);
  }
  set_view(NavView::chat);
  active_focus_id_ = kChatComposerFocusId;
  show_toast(std::format("Attached {}", target.filename().string()));
  last_frame_demand_ = FrameDemand::active;
}

void DesktopApp::on_window_geometry_changed(int width, int height, bool maximized) noexcept {
  if (!persist_preferences_) {
    return;
  }
  bool changed = false;
  if (prefs_.window_maximized != maximized) {
    prefs_.window_maximized = maximized;
    changed = true;
  }
  if (!maximized && width >= 720 && width <= 7680 && height >= 520 && height <= 4320) {
    const auto w = static_cast<std::uint32_t>(width);
    const auto h = static_cast<std::uint32_t>(height);
    if (prefs_.window_width != w || prefs_.window_height != h) {
      prefs_.window_width = w;
      prefs_.window_height = h;
      changed = true;
    }
  }
  if (changed) {
    mark_prefs_dirty();
  }
}

bool DesktopApp::consume_attention_request() noexcept {
  if (!pending_attention_flash_) {
    return false;
  }
  pending_attention_flash_ = false;
  return true;
}

void DesktopApp::on_mouse_leave() noexcept {
  if (!mouse_down_ && active_drag_id_ == 0ULL) {
    mouse_x_ = -1.0F;
    mouse_y_ = -1.0F;
  }
}

void DesktopApp::on_mouse_wheel(float dy, float dx) {
  pending_wheel_dy_ += dy;
  pending_wheel_dx_ += dx;
}

void DesktopApp::on_modifiers_changed(bool shift_down) noexcept {
  shift_down_ = shift_down;
}

void DesktopApp::on_window_focus_changed(bool focused) noexcept {
  window_focused_ = focused;
  if (!focused && !mouse_down_ && active_drag_id_ == 0ULL) {
    mouse_x_ = -1.0F;
    mouse_y_ = -1.0F;
  }
}

void DesktopApp::on_text_input(std::string_view utf8) {
  if (utf8.empty()) {
    return;
  }
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && !modal_open() && view_ == NavView::chat) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->insert_text(utf8);
  }
}

void DesktopApp::on_text_editing(std::string_view composition) {
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && !modal_open() && view_ == NavView::chat && !composition.empty()) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->set_composition(composition);
  }
}

void DesktopApp::on_paste(std::string_view utf8) {
  if (utf8.empty()) {
    return;
  }
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && !modal_open() && view_ == NavView::chat) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->paste(utf8);
  }
}

void DesktopApp::on_key_down(const KeyEvent& ev) {
  shift_down_ = ev.shift;

  if (ev.code == KeyCode::f11) {
    if (on_toggle_fullscreen_) {
      on_toggle_fullscreen_();
    }
    return;
  }

  // Global shortcuts: Ctrl+K, Ctrl+,, Ctrl+Q, Ctrl+W, Ctrl+Shift+T, Ctrl+=/-/0
  if (ev.ctrl && !ev.alt && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
    if (!ev.shift && c == 'q') {
      if (on_window_close_) {
        on_window_close_();
      }
      return;
    }
    if (!ev.shift && c == 'w') {
      if (context_menu_open_) {
        context_menu_open_ = false;
      } else if (palette_state_.open) {
        close_command_palette();
      } else if (settings_open_) {
        close_settings();
      } else if (active_drawer_ != OverlayDrawer::none) {
        active_drawer_ = OverlayDrawer::none;
      } else if (view_ == NavView::chat && inspector_visible_) {
        inspector_visible_ = false;
        chat_state_.inspector_open = false;
        mark_prefs_dirty();
      }
      return;
    }
    if (!ev.shift && c == 'k') {
      if (palette_state_.open) {
        close_command_palette();
      } else {
        open_command_palette();
      }
      return;
    }
    if (!ev.shift && c == ',') {
      if (settings_open_) {
        close_settings();
      } else {
        open_settings(settings_state_.active_page);
      }
      return;
    }
    if (ev.shift && c == 't') {
      set_dark_mode(!dark_mode_);
      show_toast(dark_mode_ ? "Dark mode" : "Light mode");
      return;
    }
    if (!ev.shift && (c == '=' || c == '+')) {
      set_ui_zoom(step_ui_zoom(prefs_.ui_zoom, +1));
      show_toast(std::format("Zoom {}%", static_cast<int>(std::lround(prefs_.ui_zoom * 100.0F))));
      return;
    }
    if (!ev.shift && c == '-') {
      set_ui_zoom(step_ui_zoom(prefs_.ui_zoom, -1));
      show_toast(std::format("Zoom {}%", static_cast<int>(std::lround(prefs_.ui_zoom * 100.0F))));
      return;
    }
    if (!ev.shift && c == '0') {
      set_ui_zoom(1.0F);
      show_toast("Zoom 100%");
      return;
    }
  }

  // Modal Command Palette keyboard navigation
  if (palette_state_.open) {
    if (ev.code == KeyCode::escape) {
      close_command_palette();
      return;
    }
    if (ev.code == KeyCode::up || ev.code == KeyCode::down || ev.code == KeyCode::enter || ev.code == KeyCode::tab) {
      const auto snap_ptr = bridge_.snapshot();
      const AgentSnapshot& snap = *snap_ptr;
      const std::string q = trim_copy(palette_state_.editor.text());
      const CommandPaletteCallbacks pcbs = make_palette_callbacks();
      std::vector<PaletteEntry> entries = build_palette_entries(snap, q, pcbs, palette_state_.recent_ids);
      const int n = static_cast<int>(entries.size());
      if (n > 0) {
        palette_state_.selected_idx = std::clamp(palette_state_.selected_idx, 0, n - 1);
        if (ev.code == KeyCode::up || (ev.code == KeyCode::tab && ev.shift)) {
          palette_state_.selected_idx = (palette_state_.selected_idx - 1 + n) % n;
          palette_state_.scroll_to_selected = true;
          return;
        }
        if (ev.code == KeyCode::down || (ev.code == KeyCode::tab && !ev.shift)) {
          palette_state_.selected_idx = (palette_state_.selected_idx + 1) % n;
          palette_state_.scroll_to_selected = true;
          return;
        }
        if (ev.code == KeyCode::enter) {
          auto& chosen = entries[static_cast<std::size_t>(palette_state_.selected_idx)];
          std::string eid = chosen.id;
          std::function<void()> act = std::move(chosen.action);
          std::erase(palette_state_.recent_ids, eid);
          palette_state_.recent_ids.insert(palette_state_.recent_ids.begin(), std::move(eid));
          if (palette_state_.recent_ids.size() > 6U) {
            palette_state_.recent_ids.resize(6U);
          }
          close_command_palette();
          if (act) {
            act();
          }
          return;
        }
      }
      return;
    }
    if (ev.code == KeyCode::page_up) {
      palette_state_.scroll.scroll_by(-180.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      palette_state_.scroll.scroll_by(180.0F);
      return;
    }
  } else if (settings_open_) {
    if (ev.code == KeyCode::escape) {
      if (settings_state_.model_dropdown_open) {
        settings_state_.model_dropdown_open = false;
      } else if (!settings_state_.search_editor.empty()) {
        settings_state_.search_editor.clear();
      } else {
        close_settings();
      }
      return;
    }
    if (ev.code == KeyCode::page_up) {
      settings_state_.body_scroll.scroll_by(-240.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      settings_state_.body_scroll.scroll_by(240.0F);
      return;
    }
  } else {
    // Workspace navigation shortcuts
    if (ev.ctrl && !ev.alt) {
      const char c = ascii_lower(ev.ch);
      if (!ev.shift && ev.code == KeyCode::character) {
        switch (c) {
          case '1':
            set_view(NavView::chat);
            return;
          case '2':
            set_view(NavView::tasks);
            return;
          case '3':
            set_view(NavView::agents);
            return;
          case '4':
            set_view(NavView::files);
            return;
          case '5':
            set_view(NavView::memory);
            return;
          case '6':
            set_view(NavView::usage);
            return;
          case 'n':
            start_new_chat();
            return;
          case 'b':
            toggle_sidebar();
            return;
          case 'i':
            toggle_inspector();
            return;
          case 'f':
            if (view_ == NavView::chat) {
              chat_state_.search_open = true;
              active_focus_id_ = kChatSearchFocusId;
              return;
            }
            if (view_ == NavView::files) {
              active_focus_id_ = kFilesFilterFocusId;
              return;
            }
            if (view_ == NavView::memory) {
              active_focus_id_ = kMemorySearchFocusId;
              return;
            }
            if (sidebar_effectively_open()) {
              sidebar_state_.search_open = true;
              active_focus_id_ = kSidebarSearchFocusId;
              return;
            }
            break;
          default:
            break;
        }
      }
      if (ev.shift && ev.code == KeyCode::character && c == 'c') {
        if (TextEditor* ed = active_editor_ptr(); ed != nullptr && ed->has_selection()) {
          if (on_set_clipboard_) {
            on_set_clipboard_(ed->selected_text());
          }
          show_toast("Copied selection");
        } else {
          copy_latest_assistant_message();
        }
        return;
      }
    }

    // Layered Escape dismissal
    if (ev.code == KeyCode::escape) {
      if (context_menu_open_) {
        context_menu_open_ = false;
        return;
      }
      if (sidebar_state_.account_menu_open) {
        sidebar_state_.account_menu_open = false;
        return;
      }
      if (!sidebar_state_.renaming_conv_id.empty()) {
        sidebar_state_.renaming_conv_id.clear();
        sidebar_state_.rename_editor.clear();
        active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
        return;
      }
      if (sidebar_state_.creating_channel) {
        sidebar_state_.creating_channel = false;
        sidebar_state_.new_channel_editor.clear();
        active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
        return;
      }
      if (sidebar_state_.search_open) {
        sidebar_state_.search_open = false;
        sidebar_state_.search_editor.clear();
        active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
        return;
      }
      if (active_drawer_ != OverlayDrawer::none) {
        active_drawer_ = OverlayDrawer::none;
        return;
      }
      if (view_ == NavView::chat) {
        if (chat_state_.model_menu_open) {
          chat_state_.model_menu_open = false;
          return;
        }
        if (chat_state_.quick_prompt_menu_open) {
          chat_state_.quick_prompt_menu_open = false;
          return;
        }
        if (chat_state_.search_open) {
          chat_state_.search_open = false;
          chat_state_.search_editor.clear();
          active_focus_id_ = kChatComposerFocusId;
          return;
        }
        if (!chat_state_.replying_to_sender.empty() || !chat_state_.replying_to_text.empty()) {
          chat_state_.replying_to_sender.clear();
          chat_state_.replying_to_text.clear();
          return;
        }
      } else if (view_ == NavView::agents && agents_state_.editing_agent.has_value()) {
        agents_state_.editing_agent.reset();
        return;
      } else if (view_ == NavView::tasks && tasks_state_.creating_task) {
        tasks_state_.creating_task = false;
        return;
      } else if (view_ == NavView::memory && memory_state_.creating_note) {
        memory_state_.creating_note = false;
        memory_state_.editing_note_id.clear();
        memory_state_.editing_original_scope.clear();
        return;
      } else if (view_ == NavView::routines && routines_state_.creating_routine) {
        routines_state_.creating_routine = false;
        return;
      }
      if (close_active_table_filter()) {
        last_frame_demand_ = FrameDemand::active;
        return;
      }
      if (bridge_.snapshot()->busy) {
        dispatch(StopActiveTurnIntent{});
      }
      return;
    }

    if (ev.code == KeyCode::page_up) {
      scroll_active_view_page(1.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      scroll_active_view_page(-1.0F);
      return;
    }
  }

  // Focused TextEditor editing or read-only Markdown selection copy / select-all
  TextEditor* ed = active_editor_ptr();
  if (ev.ctrl && !ev.alt && !ev.shift && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
    if (c == 'c' && (ed == nullptr || !ed->has_selection()) && text_selection_.has_selection()) {
      if (on_set_clipboard_) {
        on_set_clipboard_(text_selection_.selected_text);
      }
      show_toast("Copied selection");
      return;
    }
    if (c == 'a' && ed == nullptr && text_selection_.doc_key != 0ULL) {
      text_selection_.select_all_pending = true;
      return;
    }
  }
  if (ed == nullptr) {
    return;
  }

  if (ev.ctrl && !ev.alt && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
    if (c == 'a' && !ev.shift) {
      ed->select_all();
      return;
    }
    if (c == 'c' && !ev.shift) {
      if (ed->has_selection() && on_set_clipboard_) {
        on_set_clipboard_(ed->selected_text());
      }
      return;
    }
    if (c == 'x' && !ev.shift) {
      if (ed->has_selection()) {
        if (on_set_clipboard_) {
          on_set_clipboard_(ed->selected_text());
        }
        ed->delete_selection();
      }
      return;
    }
    if (c == 'v' && !ev.shift) {
      if (on_get_clipboard_) {
        const std::string clip = on_get_clipboard_();
        if (!clip.empty()) {
          ed->paste(clip);
        }
      }
      return;
    }
    if (c == 'z') {
      if (ev.shift) {
        ed->redo();
      } else {
        ed->undo();
      }
      return;
    }
    if (c == 'y' && !ev.shift) {
      ed->redo();
      return;
    }
  }

  switch (ev.code) {
    case KeyCode::left:
      if (ev.ctrl) {
        ed->move_word_left(ev.shift);
      } else {
        ed->move_left(ev.shift);
      }
      break;
    case KeyCode::right:
      if (ev.ctrl) {
        ed->move_word_right(ev.shift);
      } else {
        ed->move_right(ev.shift);
      }
      break;
    case KeyCode::up:
      ed->move_up(ev.shift);
      break;
    case KeyCode::down:
      ed->move_down(ev.shift);
      break;
    case KeyCode::home:
      if (ev.ctrl) {
        ed->move_doc_start(ev.shift);
      } else {
        ed->move_home(ev.shift);
      }
      break;
    case KeyCode::end:
      if (ev.ctrl) {
        ed->move_doc_end(ev.shift);
      } else {
        ed->move_end(ev.shift);
      }
      break;
    case KeyCode::backspace:
      if (ev.ctrl) {
        ed->delete_word_left();
      } else {
        ed->backspace();
      }
      break;
    case KeyCode::del:
      if (ev.ctrl) {
        ed->delete_word_right();
      } else {
        ed->delete_forward();
      }
      break;
    case KeyCode::tab:
      if (active_focus_id_ == kMemoryNewTitleFocusId) {
        set_focus(kMemoryNewBodyFocusId);
      } else if (active_focus_id_ == kMemoryNewBodyFocusId && ev.shift) {
        set_focus(kMemoryNewTitleFocusId);
      } else if (active_focus_id_ == kRoutineNewTitleFocusId) {
        set_focus(kRoutineNewTriggerFocusId);
      } else if (active_focus_id_ == kRoutineNewTriggerFocusId && ev.shift) {
        set_focus(kRoutineNewTitleFocusId);
      } else if (active_focus_id_ == kAgentsNameEditorId) {
        set_focus(kAgentsHandbookEditorId);
      } else if (active_focus_id_ == kAgentsHandbookEditorId && ev.shift) {
        set_focus(kAgentsNameEditorId);
      } else if (!ed->is_single_line()) {
        ed->insert_text("  ");
      }
      break;
    case KeyCode::enter:
      if (ed->has_composition()) {
        break;
      }
      if (active_focus_id_ == kChatComposerFocusId) {
        const std::string raw_draft = trim_copy(chat_state_.composer.text());
        if (!ev.shift && !ev.ctrl && raw_draft.starts_with('/') && !raw_draft.contains('\n')) {
          chat_state_.composer.clear();
          run_slash_command(raw_draft);
          break;
        }
        const bool should_send = (prefs_.send_key == SendKey::ctrl_enter) ? ev.ctrl : !ev.shift;
        if (!should_send) {
          ed->insert_newline();
        } else {
          if (auto intent = take_chat_composer_submission(chat_state_, false)) {
            dispatch(*intent);
          }
        }
      } else if (active_focus_id_ == kSidebarNewChannelFocusId) {
        submit_new_channel();
      } else if (active_focus_id_ == kSidebarRenameFocusId) {
        commit_sidebar_rename();
      } else if (active_focus_id_ == kTasksNewTitleFocusId) {
        const std::string title = trim_copy(tasks_state_.new_task_title.text());
        if (!title.empty()) {
          dispatch(AddCodingThreadIntent{
              .title = title,
              .assignee = bridge_.snapshot()->lead_companion,
          });
          tasks_state_.new_task_title.clear();
          tasks_state_.creating_task = false;
        }
      } else if (active_focus_id_ == kRoutineNewTitleFocusId || active_focus_id_ == kRoutineNewTriggerFocusId) {
        const std::string title = trim_copy(routines_state_.routine_title.text());
        if (!title.empty()) {
          const std::string trig = trim_copy(routines_state_.routine_trigger.text());
          dispatch(AddRoutineIntent{
              .title = title,
              .trigger_desc = trig.empty() ? "Manual or scheduled check" : trig,
              .schedule_label = "Manual",
          });
          routines_state_.routine_title.clear();
          routines_state_.routine_trigger.clear();
          routines_state_.creating_routine = false;
        }
      } else if (active_focus_id_ == kReminderTitleFocusId) {
        const std::string title = trim_copy(routines_state_.reminder_title.text());
        if (!title.empty()) {
          constexpr std::array<std::int64_t, 3> kDelayMs{
              30LL * 60LL * 1000LL,
              2LL * 60LL * 60LL * 1000LL,
              24LL * 60LL * 60LL * 1000LL,
          };
          const int idx = std::clamp(routines_state_.reminder_delay_idx, 0, 2);
          const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count();
          dispatch(AddReminderIntent{
              .title = title,
              .due_at_ms = now_ms + kDelayMs[static_cast<std::size_t>(idx)],
          });
          routines_state_.reminder_title.clear();
        }
      } else if ((active_focus_id_ == kMemoryNewTitleFocusId || (active_focus_id_ == kMemoryNewBodyFocusId && ev.ctrl)) &&
                 memory_state_.creating_note) {
        const std::string title = trim_copy(memory_state_.title_editor.text());
        const std::string body = trim_copy(memory_state_.body_editor.text());
        if (!title.empty() && !body.empty()) {
          const std::string scope = (memory_state_.new_scope_idx == 1) ? "shared" : "personal";
          if (!memory_state_.editing_note_id.empty()) {
            dispatch(UpdateMemoryNoteIntent{
                .id = memory_state_.editing_note_id,
                .title = title,
                .body = body,
                .scope = scope,
                .old_scope = memory_state_.editing_original_scope,
            });
          } else {
            dispatch(AddMemoryNoteIntent{
                .title = title,
                .body = body,
                .scope = scope,
                .toast_message = "Note saved",
            });
          }
          memory_state_.title_editor.clear();
          memory_state_.body_editor.clear();
          memory_state_.editing_note_id.clear();
          memory_state_.editing_original_scope.clear();
          memory_state_.creating_note = false;
        }
      } else if (!ed->is_single_line()) {
        ed->insert_newline();
      }
      break;
    case KeyCode::none:
    case KeyCode::page_up:
    case KeyCode::page_down:
    case KeyCode::escape:
    case KeyCode::f11:
    case KeyCode::character:
      break;
  }
}

void DesktopApp::tick(float dt_sec) {
  dt_sec_ = std::clamp(dt_sec, 0.0001F, 0.05F);
  time_sec_ += dt_sec_;
  if (toast_timer_ > 0.0F) {
    toast_timer_ = std::max(0.0F, toast_timer_ - dt_sec_);
    if (toast_timer_ <= 0.0F) {
      toast_text_.clear();
      toast_action_label_.clear();
      toast_action_cb_ = {};
    }
  }
  for (float& bounce : sidebar_state_.pet_bounces) {
    if (bounce > 0.0F) {
      bounce = std::max(0.0F, bounce - dt_sec_ * 2.6F);
    }
  }
  if (prefs_dirty_ && prefs_save_timer_ > 0.0F) {
    prefs_save_timer_ -= dt_sec_;
    if (prefs_save_timer_ <= 0.0F) {
      flush_preferences();
    }
  }
}

// ---------------------------------------------------------------------------
// Shared Chrome Callback Builders & Chat Workspace
// ---------------------------------------------------------------------------

SidebarCallbacks DesktopApp::build_sidebar_callbacks() {
  return SidebarCallbacks{
      .active_view = view_,
      .settings_open = settings_open_,
      .modal_open = modal_open(),
      .window_focused = window_focused_,
      .dark_mode = dark_mode_,
      .theme_mode = prefs_.theme,
      .animate_companions = animate_companions_ && window_focused_,
      .on_select_view = [this](NavView next) { set_view(next); },
      .on_open_palette = [this]() { open_command_palette(); },
      .on_toggle_sidebar = [this]() { toggle_sidebar(); },
      .on_toggle_settings =
          [this]() {
            if (settings_open_) {
              close_settings();
            } else {
              open_settings(settings_state_.active_page);
            }
          },
      .on_toggle_theme =
          [this]() {
            set_dark_mode(!dark_mode_);
            show_toast(dark_mode_ ? "Dark mode" : "Light mode");
          },
      .on_set_theme_mode =
          [this](ThemeMode mode) {
            set_theme_mode(mode);
            const char* lbl = (mode == ThemeMode::light) ? "Light" : ((mode == ThemeMode::dark) ? "Dark" : "System");
            show_toast(std::format("Theme: {}", lbl));
          },
      .on_open_settings_page = [this](SettingsPage p) { open_settings(p); },
      .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
      .on_after_select =
          [this]() {
            if (active_drawer_ == OverlayDrawer::sidebar) {
              active_drawer_ = OverlayDrawer::none;
            }
            if (view_ == NavView::chat) {
              active_focus_id_ = kChatComposerFocusId;
            }
          },
      .on_new_chat = [this]() { start_new_chat(); },
      .on_submit_new_channel = [this]() { submit_new_channel(); },
      .on_commit_rename = [this]() { commit_sidebar_rename(); },
  };
}

InspectorCallbacks DesktopApp::make_inspector_callbacks(bool is_drawer) {
  return InspectorCallbacks{
      .on_close =
          [this, is_drawer]() {
            if (is_drawer) {
              active_drawer_ = OverlayDrawer::none;
            } else {
              inspector_visible_ = false;
              mark_prefs_dirty();
            }
            chat_state_.inspector_open = inspector_effectively_open();
            active_drag_id_ = 0ULL;
          },
      .on_select_agent_dm =
          [this, is_drawer](CompanionId cid) {
            dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = false});
            if (is_drawer) {
              active_drawer_ = OverlayDrawer::none;
            }
            active_focus_id_ = kChatComposerFocusId;
          },
      .on_open_memory_view = [this]() { set_view(NavView::memory); },
      .on_open_memory_note =
          [this](const std::string& note_id) {
            memory_state_.selected_note_id = note_id;
            memory_state_.creating_note = false;
            memory_state_.editing_note_id.clear();
            memory_state_.editing_original_scope.clear();
            memory_state_.scroll.scroll_to(0.0F, true);
            set_view(NavView::memory);
          },
      .on_open_files_view = [this]() { set_view(NavView::files); },
      .on_open_file = [this](const std::string& rel_path) { open_workspace_file(rel_path); },
      .on_open_agents_view = [this]() { set_view(NavView::agents); },
      .animate_companions = animate_companions_ && window_focused_,
      .show_close_button = is_drawer,
      .header_right_inset = is_drawer ? 0.0F : kWindowControlsReserve,
  };
}

void DesktopApp::render_chat_workspace(UiCtx& ctx,
                                       const AgentSnapshot& snap,
                                       Rect main_area,
                                       bool docked_sidebar_target,
                                       float target_main_w) {
  if (main_area.w <= 40.0F || main_area.h <= 40.0F) {
    return;
  }

  const bool docked_inspector_target = inspector_is_docked(size_class_);
  const float inspector_open_t =
      std::clamp(motion_.spring(kInspectorOpenId, docked_inspector_target ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);
  const bool drawer_capturing = active_drawer_ != OverlayDrawer::none;
  const bool insp_interactive = !drawer_capturing && docked_inspector_target && inspector_open_t > 0.98F;

  const float insp_gap = std::round(kShellGap * inspector_open_t);
  const float usable_w = std::max(0.0F, main_area.w - insp_gap);
  const float target_usable_w = std::max(0.0F, target_main_w - (docked_inspector_target ? kShellGap : 0.0F));

  const InspectorSplit bounds_w = compute_inspector_split(usable_w, inspector_open_t, inspector_width_);
  const VerticalSplitterSpec insp_spec{
      .id = kInspectorSplitterId,
      .bounds = Rect{main_area.x, main_area.y, std::max(0.0F, main_area.w - insp_gap * 0.5F), main_area.h},
      .default_size = kInspectorWidth,
      .min_size = std::min(kMinInspectorWidth, bounds_w.max_inspector_w),
      .max_size = bounds_w.max_inspector_w,
      .anchor_right = true,
  };
  VerticalSplitterResult insp_res = begin_vertical_splitter(ctx, insp_spec, inspector_width_, insp_interactive);
  if (insp_res.drag_ended || insp_res.reset_triggered) {
    mark_prefs_dirty();
  }

  const InspectorSplit w = compute_inspector_split(usable_w, inspector_open_t, insp_res.size);
  const InspectorSplit target_w =
      compute_inspector_split(target_usable_w, docked_inspector_target ? 1.0F : 0.0F, insp_res.size);

  const Rect chat_rect{main_area.x, main_area.y, w.chat_w, main_area.h};
  const float insp_x = std::round(chat_rect.right() + insp_gap);
  const Rect inspector_clip{insp_x, main_area.y, w.eff_inspector_w, main_area.h};
  insp_res.divider_x = std::round(chat_rect.right() + insp_gap * 0.5F);

  const bool eff_inspector_open = inspector_effectively_open();
  const bool eff_sidebar_open = sidebar_effectively_open();
  chat_state_.inspector_open = eff_inspector_open;

  if (chat_rect.w > 0.0F && chat_rect.h > 0.0F) {
    draw_sheet(ctx, chat_rect, kSheetRadius);
    const bool active_team_now =
        snap.active_team_run.has_value() &&
        (snap.active_team_run->phase == "planning" || snap.active_team_run->phase == "working" ||
         snap.active_team_run->phase == "waiting");
    ChatCallbacks chat_cbs{
        .on_toggle_sidebar = [this]() { toggle_sidebar(); },
        .on_toggle_inspector = [this]() { toggle_inspector(); },
        .on_inspect_team_run = [this](const std::string& run_id) { inspect_team_run(run_id); },
        .on_open_agent =
            [this](CompanionId cid) {
              dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = false});
              active_focus_id_ = kChatComposerFocusId;
            },
        .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
        .on_open_model_settings =
            [this](std::string_view highlight_id) { open_settings(SettingsPage::models, highlight_id); },
        .on_run_slash_command = [this](std::string_view cmd) { run_slash_command(cmd); },
        .show_sidebar_toggle = !docked_sidebar_target,
        .sidebar_open = eff_sidebar_open,
        .inspector_open = eff_inspector_open,
        .has_active_team = active_team_now,
        .animate_companions = animate_companions_ && window_focused_,
        .code_line_numbers = prefs_.code_line_numbers,
        .collapse_long_code = prefs_.collapse_long_code,
        .send_key = prefs_.send_key,
        .stream_reveal = prefs_.stream_reveal,
        .message_details = prefs_.message_details,
        .stable_chat_w = target_w.chat_w,
        .header_right_inset = std::round(kWindowControlsReserve * (1.0F - inspector_open_t)),
        .bridge_revision = bridge_.revision(),
    };
    render_chat_view(ctx, intent_queue_, snap, chat_rect, chat_state_, md_cache_, chat_cbs);
  }

  if (w.eff_inspector_w >= 1.0F && inspector_clip.h > 0.0F) {
    const Rect full_inspector{inspector_clip.x, inspector_clip.y, w.inspector_w, main_area.h};
    const InspectorCallbacks insp_cbs = make_inspector_callbacks(false);
    const bool gliding = inspector_open_t > 0.005F && inspector_open_t < 0.995F;
    const float prev_op = ctx.dl.opacity();
    ctx.push_clip(inspector_clip);
    if (gliding) {
      ctx.dl.set_opacity(prev_op * (0.45F + 0.55F * inspector_open_t));
    }
    draw_sheet(ctx, full_inspector, kSheetRadius);
    render_inspector_view(ctx, intent_queue_, snap, full_inspector, inspector_state_, md_cache_, insp_cbs);
    if (gliding) {
      ctx.dl.set_opacity(prev_op);
    }
    ctx.pop_clip();
    draw_vertical_splitter(ctx, insp_spec, insp_res, insp_interactive);
  }
}

// ---------------------------------------------------------------------------
// Workspace Hubs: Tasks (Threads | Routines), Agents, Usage, Library (Workspace | Memory)
// ---------------------------------------------------------------------------

void DesktopApp::render_tasks_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_routines = (view_ == NavView::routines);

  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x, std::floor(header.bottom()) - 0.5F, header.right(), std::floor(header.bottom()) - 0.5F, 1.0F, th.line_soft);
  const float left_shift = draw_header_sidebar_toggle(
      ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() { toggle_sidebar(); });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_x = header.x + pad_x + left_shift;
  const float title_w = draw_text_centered_y(ctx.dl, ctx.atlas,
                                                       title_x,
                                                       header.y,
                                                       header.h,
                                                       "Tasks",
                                                       type::body,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Threads", "Routines"};
  constexpr float kSegW = 152.0F;
  const float seg_x = title_x + title_w + 14.0F;
  const float right_limit = header.right() - kWindowControlsReserve - 8.0F;
  if (seg_x + kSegW + 84.0F < right_limit) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, kSegW, kCtrlH},
        kModeLabels,
        on_routines ? 1 : 0,
        [this](int idx) { set_view(idx == 0 ? NavView::tasks : NavView::routines); },
        type::label);
  }

  const bool creating = on_routines ? routines_state_.creating_routine : tasks_state_.creating_task;
  constexpr float kBtnW = 74.0F;
  const Rect new_btn{right_limit - kBtnW, ctrl_y, kBtnW, kCtrlH};
  draw_button(
      ctx,
      new_btn,
      creating ? "Close" : "New",
      creating ? ButtonVariant::secondary : ButtonVariant::primary,
      [this, on_routines]() {
        if (on_routines) {
          routines_state_.creating_routine = !routines_state_.creating_routine;
          if (routines_state_.creating_routine) {
            routines_state_.routine_title.clear();
            routines_state_.routine_trigger.clear();
            routines_state_.scroll.scroll_to(0.0F, false);
            set_focus(kRoutineNewTitleFocusId);
          }
        } else {
          tasks_state_.creating_task = !tasks_state_.creating_task;
          if (tasks_state_.creating_task) {
            tasks_state_.new_task_title.clear();
            set_focus(kTasksNewTitleFocusId);
          }
        }
      },
      creating ? IconKind::close : IconKind::plus);

  std::string count_text;
  if (on_routines) {
    const auto active_n =
        static_cast<std::size_t>(std::ranges::count_if(snap.routines, [](const RoutineView& r) { return r.enabled; }));
    count_text = std::format("{} active", active_n);
  } else {
    std::size_t waiting_n = 0U;
    std::size_t running_n = 0U;
    for (const auto& t : snap.coding_threads) {
      if (t.status == CodingThreadStatus::waiting_on_you) {
        ++waiting_n;
      } else if (t.status == CodingThreadStatus::running) {
        ++running_n;
      }
    }
    if (waiting_n > 0U && running_n > 0U) {
      count_text = std::format("{} waiting · {} running", waiting_n, running_n);
    } else if (waiting_n > 0U) {
      count_text = std::format("{} waiting", waiting_n);
    } else if (running_n > 0U) {
      count_text = std::format("{} running", running_n);
    } else {
      count_text = std::format("{} threads", snap.coding_threads.size());
    }
  }

  const float count_w = ctx.atlas.measure_text(count_text, type::label, FontStyle::regular);
  const float count_left_min = seg_x + kSegW + 14.0F;
  if (new_btn.x - 14.0F - count_w > count_left_min) {
    draw_text_centered_y(ctx.dl, ctx.atlas,
                                   new_btn.x - 14.0F - count_w,
                                   header.y,
                                   header.h,
                                   count_text,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular);
  }

  const Rect body_clip{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  const float body_enter_t = std::clamp(motion_.spring(kHubBodyEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float body_offset_y = (1.0F - body_enter_t) * 6.0F;
  const Rect body = body_offset_y > 0.05F ? body_clip.translated(0.0F, body_offset_y) : body_clip;
  const float prev_op = ctx.dl.opacity();
  const bool animating_body = body_enter_t < 0.999F;
  if (animating_body) {
    ctx.push_clip(body_clip);
    ctx.dl.set_opacity(prev_op * std::clamp(0.45F + 0.55F * body_enter_t, 0.0F, 1.0F));
  }
  if (on_routines) {
    render_routines_view(ctx, intent_queue_, snap, body, routines_state_, [this](std::uint64_t fid) {
      set_focus(fid);
    });
  } else {
    render_tasks_view(
        ctx,
        intent_queue_,
        snap,
        body,
        tasks_state_,
        md_cache_,
        [this](const std::string& conv_id) {
          if (!conv_id.empty()) {
            dispatch(SelectConversationIntent{.conversation_id = conv_id, .mark_read = true});
          }
          set_view(NavView::chat);
        },
        [this](std::uint64_t fid) { set_focus(fid); },
        [this](std::string_view prompt) { prefill_chat_composer(prompt); });
  }
  if (animating_body) {
    ctx.dl.set_opacity(prev_op);
    ctx.pop_clip();
  }
}

void DesktopApp::render_agents_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x, std::floor(header.bottom()) - 0.5F, header.right(), std::floor(header.bottom()) - 0.5F, 1.0F, th.line_soft);
  const float left_shift = draw_header_sidebar_toggle(
      ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() { toggle_sidebar(); });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  const float title_x = header.x + pad_x + left_shift;
  const float title_w = draw_text_centered_y(ctx.dl, ctx.atlas,
                                                       title_x,
                                                       header.y,
                                                       header.h,
                                                       "Agents",
                                                       type::body,
                                                       th.text,
                                                       FontStyle::semibold);

  const std::size_t total_agents = snap.agents.size() + snap.recent_team_members.size();
  const std::string count_text =
      snap.recent_team_members.empty()
          ? std::string{"Personal Agent"}
          : std::format("1 lead · {} {}", snap.recent_team_members.size(),
                        snap.recent_team_members.size() == 1U ? "specialist" : "specialists");
  static_cast<void>(total_agents);
  const float right_limit = header.right() - kWindowControlsReserve - 12.0F;
  const float count_w = ctx.atlas.measure_text(count_text, type::label, FontStyle::regular);
  if (right_limit - count_w > title_x + title_w + 16.0F) {
    draw_text_centered_y(ctx.dl, ctx.atlas,
                                   right_limit - count_w,
                                   header.y,
                                   header.h,
                                   count_text,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular);
  }

  const Rect body{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  const float prev_agents_left = agents_state_.left_width;
  render_agents_view(
      ctx,
      intent_queue_,
      snap,
      body,
      agents_state_,
      [this](CompanionId cid) { dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = true}); },
      [this](std::uint64_t fid) { set_focus(fid); },
      [this]() { open_settings(SettingsPage::models, "default_model"); },
      [this](const std::string& tid) {
        tasks_state_.selected_thread_id = tid;
        set_view(NavView::tasks);
      },
      [this](const std::string& conv_id) {
        if (!conv_id.empty()) {
          dispatch(SelectConversationIntent{.conversation_id = conv_id, .mark_read = true});
        }
        set_view(NavView::chat);
      });
  if (std::abs(agents_state_.left_width - prev_agents_left) > 0.5F) {
    mark_prefs_dirty();
  }
}

void DesktopApp::render_usage_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x, std::floor(header.bottom()) - 0.5F, header.right(), std::floor(header.bottom()) - 0.5F, 1.0F, th.line_soft);
  const float left_shift = draw_header_sidebar_toggle(
      ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() { toggle_sidebar(); });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  const float title_x = header.x + pad_x + left_shift;
  draw_text_centered_y(ctx.dl, ctx.atlas, title_x, header.y, header.h, "Usage", type::body, th.text, FontStyle::semibold);

  const Rect body{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  render_usage_view(ctx, intent_queue_, snap, body, usage_state_, [this](CompanionId cid) {
    dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = true});
  });
}

void DesktopApp::render_files_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_memory = (view_ == NavView::memory);

  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x, std::floor(header.bottom()) - 0.5F, header.right(), std::floor(header.bottom()) - 0.5F, 1.0F, th.line_soft);
  const float left_shift = draw_header_sidebar_toggle(
      ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() { toggle_sidebar(); });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_x = header.x + pad_x + left_shift;
  const float title_w = draw_text_centered_y(ctx.dl, ctx.atlas,
                                                       title_x,
                                                       header.y,
                                                       header.h,
                                                       "Library",
                                                       type::body,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Workspace", "Memory"};
  constexpr float kSegW = 166.0F;
  const float seg_x = title_x + title_w + 14.0F;
  const float right_limit = header.right() - kWindowControlsReserve - 8.0F;
  if (seg_x + kSegW + 96.0F < right_limit) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, kSegW, kCtrlH},
        kModeLabels,
        on_memory ? 1 : 0,
        [this](int idx) { set_view(idx == 0 ? NavView::files : NavView::memory); },
        type::label);
  }

  const float meta_left_min = seg_x + kSegW + 14.0F;
  if (on_memory) {
    const bool creating = memory_state_.creating_note;
    constexpr float kBtnW = 96.0F;
    const Rect new_btn{right_limit - kBtnW, ctrl_y, kBtnW, kCtrlH};
    draw_button(
        ctx,
        new_btn,
        creating ? "Close" : "New note",
        creating ? ButtonVariant::secondary : ButtonVariant::primary,
        [this]() {
          memory_state_.creating_note = !memory_state_.creating_note;
          memory_state_.editing_note_id.clear();
          memory_state_.editing_original_scope.clear();
          if (memory_state_.creating_note) {
            memory_state_.title_editor.clear();
            memory_state_.body_editor.clear();
            memory_state_.scroll.scroll_to(0.0F, true);
            set_focus(kMemoryNewTitleFocusId);
          }
        },
        creating ? IconKind::close : IconKind::plus);

    const std::string count_text = std::format("{} {}", snap.notes.size(), snap.notes.size() == 1U ? "note" : "notes");
    const float count_w = ctx.atlas.measure_text(count_text, type::label, FontStyle::regular);
    if (new_btn.x - 14.0F - count_w > meta_left_min) {
      draw_text_centered_y(ctx.dl, ctx.atlas,
                                     new_btn.x - 14.0F - count_w,
                                     header.y,
                                     header.h,
                                     count_text,
                                     type::label,
                                     th.muted,
                                     FontStyle::regular);
    }
  } else {
    const bool compact_refresh = (right_limit - meta_left_min < 120.0F);
    const float btn_w = compact_refresh ? 28.0F : 84.0F;
    const Rect refresh_btn{right_limit - btn_w, ctrl_y, btn_w, kCtrlH};
    if (compact_refresh) {
      draw_icon_button(
          ctx,
          refresh_btn,
          IconKind::refresh,
          [this]() {
            intent_queue_.push(RefreshWorkspaceFilesIntent{.toast_message = "Workspace refreshed"});
            files_state_.cached_path.clear();
          },
          "Refresh workspace",
          false,
          14.0F,
          8.0F,
          widget_id("files.hdr.refresh"),
          IconButtonVariant::subtle);
    } else {
      draw_button(
          ctx,
          refresh_btn,
          "Refresh",
          ButtonVariant::secondary,
          [this]() {
            intent_queue_.push(RefreshWorkspaceFilesIntent{.toast_message = "Workspace refreshed"});
            files_state_.cached_path.clear();
          },
          IconKind::refresh);
    }

    const std::string repo = workspace_basename(snap.workspace_path);
    const float avail_meta_w = std::max(0.0F, refresh_btn.x - 14.0F - meta_left_min);
    if (avail_meta_w > 48.0F) {
      const float repo_w = std::min(avail_meta_w, ctx.atlas.measure_text(repo, type::code, FontStyle::mono));
      draw_text_centered_y(ctx.dl, ctx.atlas,
                                     refresh_btn.x - 14.0F - repo_w,
                                     header.y,
                                     header.h,
                                     repo,
                                     type::code,
                                     th.muted,
                                     FontStyle::mono,
                                     avail_meta_w,
                                     true);
    }
  }

  const Rect body_clip{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  const float body_enter_t = std::clamp(motion_.spring(kHubBodyEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float body_offset_y = (1.0F - body_enter_t) * 6.0F;
  const Rect body = body_offset_y > 0.05F ? body_clip.translated(0.0F, body_offset_y) : body_clip;
  const float prev_op = ctx.dl.opacity();
  const bool animating_body = body_enter_t < 0.999F;
  if (animating_body) {
    ctx.push_clip(body_clip);
    ctx.dl.set_opacity(prev_op * std::clamp(0.45F + 0.55F * body_enter_t, 0.0F, 1.0F));
  }
  if (on_memory) {
    render_memory_view(
        ctx,
        intent_queue_,
        snap,
        body,
        memory_state_,
        md_cache_,
        [this](std::uint64_t fid) { set_focus(fid); },
        [this](std::string_view prompt) { prefill_chat_composer(prompt); });
  } else {
    render_files_view(
        ctx,
        [this](std::string_view rel_path) {
          auto res = bridge_.read_workspace_file(rel_path);
          return res ? std::move(*res) : std::format("[{}]", res.error().message());
        },
        snap,
        body,
        files_state_,
        md_cache_,
        [this](std::uint64_t fid) { set_focus(fid); },
        [this](const std::string& rel_path) {
          if (!rel_path.empty() && !std::ranges::contains(chat_state_.attached_files, rel_path)) {
            if (chat_state_.attached_files.size() >= 4U) {
              chat_state_.attached_files.erase(chat_state_.attached_files.begin());
            }
            chat_state_.attached_files.push_back(rel_path);
          }
          set_view(NavView::chat);
          active_focus_id_ = kChatComposerFocusId;
          const std::size_t slash = rel_path.find_last_of('/');
          const std::string_view base =
              (slash == std::string::npos) ? std::string_view{rel_path} : std::string_view{rel_path}.substr(slash + 1U);
          show_toast(std::format("Attached {} to Chat", base));
        },
        [this](std::string_view prompt) { prefill_chat_composer(prompt); },
        [this](std::string_view path) {
          intent_queue_.push(OpenWorkspaceFileIntent{.rel_path = std::string{path}});
        });
  }
  if (animating_body) {
    ctx.dl.set_opacity(prev_op);
    ctx.pop_clip();
  }
}

// ---------------------------------------------------------------------------
// Top-Level Frame Rendering
// ---------------------------------------------------------------------------

void DesktopApp::render(DrawList& dl, FontAtlas& atlas, float logical_w, float logical_h, float dpr) {
  motion_.begin_frame(dt_sec_);
  const bool maximized_now = is_window_maximized();
  const bool max_changed = layout_initialized_ && (maximized_now != last_maximized_);
  const float dw = layout_initialized_ ? std::abs(logical_w - last_logical_w_) : 0.0F;
  const float dh = layout_initialized_ ? std::abs(logical_h - last_logical_h_) : 0.0F;
  const bool width_changed = layout_initialized_ && dw > 0.5F;
  const bool size_changed = layout_initialized_ && (dw > 0.5F || dh > 0.5F);
  resize_drag_timer_ = std::max(0.0F, resize_drag_timer_ - dt_sec_);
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
  // on expanded viewports (>= 1160px), respecting manual close thereafter.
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
      .dt_sec = dt_sec_,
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
      .toast_text = toast_text_,
      .toast_timer = toast_timer_,
      .toast_action_label = toast_action_label_,
      .toast_action_cb = toast_action_cb_,
      .on_copy_text =
          [this](std::string_view text) {
            if (on_set_clipboard_) {
              on_set_clipboard_(text);
            }
          },
      .on_paste_text =
          [this]() -> std::string {
            return on_get_clipboard_ ? on_get_clipboard_() : std::string{};
          },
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

  // Outer neutral chrome canvas (`theme.bg`) shared by the unified left sidebar & sheet margins.
  dl.rect(Rect{0.0F, 0.0F, logical_w, logical_h}, 0.0F, th.bg);

  // Unified left sidebar geometry (persists cleanly across Chats, Tasks, Agents, Usage, Library).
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

  const float max_sb_w = std::clamp(logical_w - kMinChatWidth - kShellGap, kMinSidebarWidth, kMaxSidebarWidth);
  const VerticalSplitterSpec sb_spec{
      .id = kSidebarSplitterId,
      .bounds = Rect{0.0F, kShellGap, logical_w, std::max(0.0F, logical_h - kShellGap * 2.0F)},
      .default_size = kSidebarWidth,
      .min_size = std::min(kMinSidebarWidth, max_sb_w),
      .max_size = max_sb_w,
      .anchor_right = false,
  };
  VerticalSplitterResult sb_res = begin_vertical_splitter(ctx, sb_spec, sidebar_width_, sb_interactive);
  if (sb_res.drag_ended || sb_res.reset_triggered) {
    mark_prefs_dirty();
  }

  const float full_sb_w = std::round(std::clamp(sb_res.size, std::min(kMinSidebarWidth, max_sb_w), max_sb_w));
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

  // Right Main Content Area: inset 6px on top/right/bottom (and 6px left when sidebar is collapsed).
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

  // Persist hub splitter preferences when user drags splitters.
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

  // Fixed top-right borderless CSD window controls (always anchored identically across views & inspector slides).
  const Rect win_ctl_header{logical_w - kShellGap - kWindowControlsReserve, kShellGap, kWindowControlsReserve, kHeaderBarHeight};
  const WindowChromeCallbacks win_cbs{
      .window_focused = window_focused_,
      .window_maximized = maximized_now,
      .on_minimize = on_window_minimize_,
      .on_toggle_maximize = on_window_toggle_maximize_,
      .on_close = on_window_close_,
  };
  const bool sep_before_win_ctl = !(view_ == NavView::chat && inspector_is_docked(size_class_));
  draw_window_controls(ctx, win_ctl_header, win_cbs, sep_before_win_ctl);

  // Snapshot interactive controls intersecting the top header drag band so empty header space drags cleanly.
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

  // Slide-Over Drawers (Compact sidebar drawer & Compact/Medium inspector drawer)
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
      const float dw = std::round(std::clamp(sidebar_width_, 240.0F, std::max(240.0F, std::min(320.0F, logical_w - 56.0F))));
      const float dx = std::round(kShellGap - (1.0F - drawer_open_t) * (dw + kShellGap));
      const Rect drawer_rect{dx, kShellGap, dw, main_h};
      draw_elevated_surface(ctx, drawer_rect, kSheetRadius, ElevationTier::modal, th.bg);
      if (drawer_capturing) {
        ctx.add_hit(drawer_rect, {}, CursorKind::arrow);
      }
      ctx.push_clip(drawer_rect);
      render_sidebar(ctx, intent_queue_, snap, Rect{drawer_rect.x, 0.0F, drawer_rect.w, logical_h}, sidebar_state_, sidebar_cbs);
      ctx.pop_clip();
    } else if (rendered_drawer_ == OverlayDrawer::inspector) {
      const float dw = std::round(std::clamp(inspector_width_, 264.0F, std::max(264.0F, std::min(340.0F, logical_w - 56.0F))));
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

  // Anchored Workspace & Appearance popover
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

  // Persist focus, drag, IME anchor, context-menu targets & cursor state computed during the frame
  active_focus_id_ = ctx.active_focus_id;
  active_drag_id_ = ctx.active_drag_id;
  drag_anchor_y_ = ctx.drag_anchor_y;
  drag_initial_scroll_ = ctx.drag_initial_scroll;
  last_ime_rect_ = ctx.active_ime_rect;
  last_context_menus_ = ctx.context_menus;

  // Floating tooltip, right-click context menu & interactive toast overlays (rendered BEFORE click dispatch so
  // clicking [Undo] or a Context Menu item hits the topmost target cleanly without leaking underneath).
  if (context_menu_open_) {
    ctx.mouse_x = mouse_x_;
    ctx.mouse_y = mouse_y_;
    ctx.pending_tooltip.reset();
    draw_context_menu_overlay(ctx, context_menu_x_, context_menu_y_, context_menu_items_, [this]() {
      context_menu_open_ = false;
      context_menu_items_.clear();
    });
  }
  ctx.toast_text = toast_text_;
  ctx.toast_timer = toast_timer_;
  ctx.toast_action_label = toast_action_label_;
  ctx.toast_action_cb = toast_action_cb_;
  draw_tooltip_overlay(ctx);
  draw_toast_overlay(ctx);

  desired_cursor_ = ctx.desired_cursor;

  if (motion_.has_active_motion() || toast_timer_ > 0.0F || active_drag_id_ != 0ULL || atlas.atlas_overflowed()) {
    ctx.request_frame(FrameDemand::active);
  }
  if (snap.busy && window_focused_) {
    ctx.request_frame(FrameDemand::ambient);
  }
  last_frame_demand_ = ctx.frame_demand;
  last_rendered_revision_ = bridge_.revision();

  if (active_drag_id_ != 0ULL) {
    drag_started_during_press_ = true;
  }

  // Dispatch buffered scroll wheel to the topmost clipped scroll region
  if (std::abs(pending_wheel_dy_) > 1e-4F) {
    if (!ctx.wheel_consumed && !context_menu_open_) {
      ctx.dispatch_wheel(mouse_x_, mouse_y_, pending_wheel_dy_, 48.0F);
    }
    pending_wheel_dy_ = 0.0F;
  }
  pending_wheel_dx_ = 0.0F;

  // Clear read-only Markdown selection if clicked outside selectable text
  if (pending_mouse_pressed_ && !ctx.selection_hit_this_frame && !modal_open() && !context_menu_open_) {
    text_selection_.clear();
  }

  // Dispatch click on mouse release when not consumed by drag, requiring press & release on the same target.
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

  // Soft outer window corner cutout & whisper frame stroke on floating CSD windows
  const float target_win_r = (!maximized_now && window_transparent_) ? kWindowCornerRadius : 0.0F;
  const float anim_win_r = std::clamp(motion_.spring_px(kWindowCornerId, target_win_r, kSpringResize, true),
                                      0.0F,
                                      kWindowCornerRadius);
  if ((!maximized_now || anim_win_r > 0.2F) && logical_w > 2.0F && logical_h > 2.0F) {
    dl.set_window_corner_radius(anim_win_r);
    const float border_alpha = maximized_now ? std::clamp(anim_win_r / kWindowCornerRadius, 0.0F, 1.0F) : 1.0F;
    const float focus_t = motion_.peek_smooth(kWindowFocusId).value_or(window_focused_ ? 1.0F : 0.0F);
    const Color frame_col = th.surface_edge((0.9F + 0.35F * focus_t) * border_alpha);
    dl.rect(Rect{0.0F, 0.0F, logical_w, logical_h},
            anim_win_r,
            Color{0.0F, 0.0F, 0.0F, 0.0F},
            frame_col,
            1.0F);
  } else {
    dl.set_window_corner_radius(0.0F);
  }
}

int DesktopApp::next_wait_timeout_ms(const FontAtlas& atlas) const noexcept {
  if (last_frame_demand_ == FrameDemand::active || atlas.atlas_overflowed() ||
      bridge_.revision() != last_rendered_revision_) {
    return 0;
  }
  if (last_frame_demand_ == FrameDemand::ambient) {
    return 33;
  }
  return active_editor_ptr() != nullptr ? 530 : 1000;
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
