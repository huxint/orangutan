#include "app/shell.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kHeaderResizeMargin = 6.0F;

constexpr std::uint64_t kThemeTransitionId = widget_id("app.theme_t");
constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");
constexpr std::uint64_t kWindowCornerId = widget_id("win.corner_r");
constexpr std::uint64_t kSidebarOpenId = widget_id("shell.sidebar_open");
constexpr std::uint64_t kInspectorOpenId = widget_id("shell.inspector_open");
constexpr std::uint64_t kDrawerOpenId = widget_id("shell.drawer_open");
constexpr std::uint64_t kViewEnterId = widget_id("shell.view_enter");
constexpr std::uint64_t kHubBodyEnterId = widget_id("shell.hub_body_enter");
constexpr std::uint64_t kAccountMenuOpenId = widget_id("shell.account_menu.open");
constexpr std::uint64_t kSidebarToggleVisId = widget_id("shell.sidebar_toggle.vis");
constexpr std::uint64_t kPaletteOpenId = widget_id("palette.open");
constexpr std::uint64_t kPaletteSelYId = widget_id("palette.sel_y");
constexpr std::uint64_t kSettingsOpenId = widget_id("settings.open");
constexpr std::uint64_t kSidebarSplitterId = widget_id("shell.splitter.sidebar");
constexpr std::uint64_t kInspectorSplitterId = widget_id("shell.splitter.inspector");

constexpr std::uint64_t kMemoryNewTitleFocusId = widget_id("view.memory.new_title");
constexpr std::uint64_t kTasksNewTitleFocusId = widget_id("view.tasks.new_title");
constexpr std::uint64_t kRoutineNewTitleFocusId = widget_id("view.routines.new_title");

constexpr float kMinSidebarWidth = 216.0F;
constexpr float kMaxSidebarWidth = 360.0F;
constexpr float kMinInspectorWidth = 264.0F;
constexpr float kMaxInspectorWidth = 440.0F;
constexpr float kMinChatWidth = 360.0F;
constexpr float kMinMainWidth = 420.0F;

[[nodiscard]] int view_slot(NavView view) noexcept {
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

struct ChatPaneWidths {
  float sidebar_w{0.0F};
  float inspector_w{0.0F};
  float eff_sidebar_w{0.0F};
  float eff_inspector_w{0.0F};
  float chat_w{0.0F};
  float max_sidebar_w{kMaxSidebarWidth};
  float max_inspector_w{kMaxInspectorWidth};
};

[[nodiscard]] ChatPaneWidths compute_chat_pane_widths(float canvas_w,
                                                      float sidebar_t,
                                                      float inspector_t,
                                                      float pref_sidebar_w,
                                                      float pref_inspector_w) noexcept {
  ChatPaneWidths out{};
  if (canvas_w <= 0.0F) {
    return out;
  }

  const float sb_t = std::clamp(sidebar_t, 0.0F, 1.0F);
  const float insp_t = std::clamp(inspector_t, 0.0F, 1.0F);
  const float avail_sides = std::max(0.0F, canvas_w - kMinChatWidth);

  const float desired_sb = std::clamp(pref_sidebar_w, kMinSidebarWidth, kMaxSidebarWidth);
  const float desired_insp = std::clamp(pref_inspector_w, kMinInspectorWidth, kMaxInspectorWidth);

  float full_sb = sb_t > 0.001F ? desired_sb : 0.0F;
  float full_insp = insp_t > 0.001F ? desired_insp : 0.0F;
  float eff_sb = full_sb * sb_t;
  float eff_insp = full_insp * insp_t;

  if (eff_sb + eff_insp > avail_sides) {
    const float excess = (eff_sb + eff_insp) - avail_sides;
    const float sb_slack = (sb_t > 0.001F) ? std::max(0.0F, desired_sb - kMinSidebarWidth) * sb_t : 0.0F;
    const float insp_slack = (insp_t > 0.001F) ? std::max(0.0F, desired_insp - kMinInspectorWidth) * insp_t : 0.0F;
    const float total_slack = sb_slack + insp_slack;
    if (excess <= total_slack && total_slack > 0.5F) {
      if (sb_t > 0.001F) {
        full_sb = std::round(desired_sb - (excess * (sb_slack / total_slack)) / sb_t);
        eff_sb = full_sb * sb_t;
      }
      if (insp_t > 0.001F) {
        full_insp = std::round(desired_insp - (excess * (insp_slack / total_slack)) / insp_t);
        eff_insp = full_insp * insp_t;
      }
    } else {
      if (sb_t > 0.001F) {
        full_sb = kMinSidebarWidth;
      }
      if (insp_t > 0.001F) {
        full_insp = kMinInspectorWidth;
      }
      const float min_eff_sb = full_sb * sb_t;
      const float min_eff_insp = full_insp * insp_t;
      const float min_sum = min_eff_sb + min_eff_insp;
      if (min_sum > avail_sides && min_sum > 0.5F) {
        const float scale = avail_sides / min_sum;
        eff_sb = min_eff_sb * scale;
        eff_insp = min_eff_insp * scale;
      } else {
        eff_sb = min_eff_sb;
        eff_insp = min_eff_insp;
      }
    }
  } else {
    full_sb = std::round(full_sb);
    full_insp = std::round(full_insp);
  }

  out.sidebar_w = full_sb;
  out.inspector_w = full_insp;
  out.eff_sidebar_w = std::round(eff_sb);
  out.eff_inspector_w = std::round(eff_insp);
  out.max_sidebar_w = std::clamp(avail_sides - out.eff_inspector_w, kMinSidebarWidth, kMaxSidebarWidth);
  out.max_inspector_w = std::clamp(avail_sides - out.eff_sidebar_w, kMinInspectorWidth, kMaxInspectorWidth);
  out.chat_w = std::max(0.0F, canvas_w - out.eff_sidebar_w - out.eff_inspector_w);
  return out;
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

  inspector_state_.active_tab = cfg.initial_inspector_tab;
  chat_state_.inspector_open = inspector_visible_;
  chat_state_.pending_scroll_top = cfg.initial_chat_scroll;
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
  prefs_.inspector_visible = inspector_visible_;
  prefs_.sidebar_width = sidebar_width_;
  prefs_.inspector_width = inspector_width_;
  bridge_.save_preferences(prefs_);
  prefs_dirty_ = false;
  prefs_save_timer_ = 0.0F;
}

void DesktopApp::set_view(NavView v) noexcept {
  sidebar_state_.account_menu_open = false;
  active_drawer_ = OverlayDrawer::none;
  if (view_ == v) {
    return;
  }
  if (view_ == NavView::chat || v == NavView::chat) {
    detach_chat_reveals(chat_state_);
  }
  const int prev_slot = view_slot(view_);
  const int next_slot = view_slot(v);
  view_ = v;
  active_drag_id_ = 0ULL;
  drag_started_during_press_ = false;
  if (prev_slot != next_slot) {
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

bool DesktopApp::is_header_drag_point(float x, float y) const noexcept {
  if (modal_open() || sidebar_state_.account_menu_open || active_drawer_ != OverlayDrawer::none || y < 0.0F ||
      y >= kHeaderBarHeight) {
    return false;
  }
  if (last_logical_w_ > 0.0F && (x < 0.0F || x >= last_logical_w_)) {
    return false;
  }
  if (!is_window_maximized()) {
    if (y < kHeaderResizeMargin || x < kHeaderResizeMargin) {
      return false;
    }
    if (last_logical_w_ > 0.0F && x >= last_logical_w_ - kHeaderResizeMargin) {
      return false;
    }
  }
  // Every empty stretch of the unified header band drags the window; interactive controls & splitters keep their input.
  return std::ranges::none_of(header_hit_rects_, [x, y](const Rect& r) noexcept { return r.contains(x, y); });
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

void DesktopApp::set_focus(std::uint64_t focus_id) noexcept {
  active_focus_id_ = focus_id;
}

void DesktopApp::show_toast(std::string text, float duration_sec) {
  if (text.empty()) {
    return;
  }
  toast_text_ = std::move(text);
  toast_timer_ = std::max(duration_sec, 0.5F);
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
      .on_select_conversation =
          [this](const std::string& cid) {
            bridge_.select_conversation(cid);
            bridge_.mark_conversation_read(cid);
            set_view(NavView::chat);
            active_focus_id_ = kChatComposerFocusId;
          },
      .on_select_thread =
          [this](const std::string& tid) {
            tasks_state_.selected_thread_id = tid;
            set_view(NavView::tasks);
          },
      .on_open_file =
          [this](const std::string& rel) {
            files_state_.selected_path = rel;
            files_state_.cached_path.clear();
            files_state_.preview_scroll.scroll_to(0.0F, true);
            set_view(NavView::files);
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

void DesktopApp::cancel_new_channel() noexcept {
  sidebar_state_.creating_channel = false;
  sidebar_state_.new_channel_editor.clear();
  active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
}

void DesktopApp::submit_new_channel() {
  std::string title = trim_copy(sidebar_state_.new_channel_editor.text());
  if (title.empty()) {
    return;
  }
  if (!title.starts_with('#')) {
    title.insert(title.begin(), '#');
  }
  const std::string created_id =
      bridge_.create_channel(title, {CompanionId::oran, CompanionId::scout, CompanionId::fern});
  if (!created_id.empty()) {
    bridge_.select_conversation(created_id);
    bridge_.mark_conversation_read(created_id);
  }
  sidebar_state_.new_channel_editor.clear();
  sidebar_state_.creating_channel = false;
  set_view(NavView::chat);
  active_focus_id_ = kChatComposerFocusId;
  show_toast(std::format("Created channel {}", title));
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
  const float delta_px = -pages * 320.0F;
  switch (view_) {
    case NavView::chat:
      chat_state_.scroll.scroll_by(delta_px);
      break;
    case NavView::agents:
      agents_state_.scroll.scroll_by(delta_px);
      break;
    case NavView::usage:
      usage_state_.scroll.scroll_by(delta_px);
      break;
    case NavView::tasks:
      tasks_state_.scroll.scroll_by(delta_px);
      break;
    case NavView::memory:
      memory_state_.scroll.scroll_by(delta_px);
      break;
    case NavView::routines:
      routines_state_.scroll.scroll_by(delta_px);
      break;
    case NavView::files:
      files_state_.preview_scroll.scroll_by(delta_px);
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

  // Global shortcuts: Ctrl+K, Ctrl+,, Ctrl+Shift+T, Ctrl+=/-/0
  if (ev.ctrl && !ev.alt && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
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
      std::vector<PaletteEntry> entries = build_palette_entries(snap, q, pcbs);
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
          std::function<void()> act = std::move(entries[static_cast<std::size_t>(palette_state_.selected_idx)].action);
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
            set_view(NavView::usage);
            return;
          case '5':
            set_view(NavView::files);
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
      if (sidebar_state_.account_menu_open) {
        sidebar_state_.account_menu_open = false;
        return;
      }
      if (sidebar_state_.creating_channel) {
        cancel_new_channel();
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
        return;
      } else if (view_ == NavView::routines && routines_state_.creating_routine) {
        routines_state_.creating_routine = false;
        return;
      }
      if (bridge_.snapshot()->busy) {
        converge_chat_reveals(chat_state_);
        bridge_.stop_active_turn();
        show_toast("Stopping active turn…");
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
      if (!ed->is_single_line()) {
        ed->insert_text("  ");
      }
      break;
    case KeyCode::enter:
      if (active_focus_id_ == kChatComposerFocusId) {
        const bool should_send = (prefs_.send_key == SendKey::ctrl_enter) ? ev.ctrl : !ev.shift;
        if (!should_send) {
          ed->insert_newline();
        } else if (!submit_chat_composer(bridge_, chat_state_) && bridge_.snapshot()->busy) {
          show_toast("Wait for the current response to finish");
        }
      } else if (active_focus_id_ == kSidebarNewChannelFocusId) {
        submit_new_channel();
      } else if (!ed->is_single_line()) {
        ed->insert_newline();
      }
      break;
    case KeyCode::none:
    case KeyCode::page_up:
    case KeyCode::page_down:
    case KeyCode::escape:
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
// Persistent App Sidebar Wiring & Chat Workspace
// ---------------------------------------------------------------------------

AppSidebarCallbacks DesktopApp::make_sidebar_callbacks() {
  return AppSidebarCallbacks{
      .active_view = view_,
      .settings_open = settings_open_,
      .modal_open = modal_open(),
      .palette_open = palette_state_.open,
      .animate_companions = animate_companions_,
      .theme_mode = prefs_.theme,
      .on_collapse =
          [this]() {
            if (active_drawer_ == OverlayDrawer::sidebar) {
              active_drawer_ = OverlayDrawer::none;
            } else {
              toggle_sidebar();
            }
          },
      .on_open_palette = [this]() { open_command_palette(); },
      .on_select_view = [this](NavView next) { set_view(next); },
      .on_select_conversation =
          [this](const std::string& cid) {
            bridge_.select_conversation(cid);
            bridge_.mark_conversation_read(cid);
            set_view(NavView::chat);
            active_focus_id_ = kChatComposerFocusId;
          },
      .on_toggle_settings =
          [this]() {
            if (settings_open_) {
              close_settings();
            } else {
              open_settings(settings_state_.active_page);
            }
          },
      .on_set_theme_mode = [this](ThemeMode mode) { set_theme_mode(mode); },
      .on_open_settings_page = [this](SettingsPage p) { open_settings(p); },
      .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
      .on_cancel_new_channel = [this]() { cancel_new_channel(); },
      .on_submit_new_channel = [this]() { submit_new_channel(); },
  };
}

void DesktopApp::render_chat_workspace(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas, float settled_w) {
  if (canvas.w <= 40.0F || canvas.h <= 40.0F) {
    return;
  }

  const bool docked_inspector_target = inspector_is_docked(size_class_);

  // Seamless drawer promotion when resizing from Compact/Medium back to the docked Expanded tier.
  if (active_drawer_ == OverlayDrawer::inspector && size_class_ == WindowSizeClass::expanded) {
    const float promoted_t = std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(1.0F), 0.0F, 1.0F);
    active_drawer_ = OverlayDrawer::none;
    rendered_drawer_ = OverlayDrawer::none;
    motion_.snap_spring(kDrawerOpenId, 0.0F);
    if (inspector_visible_) {
      motion_.snap_spring(kInspectorOpenId, promoted_t);
    }
  }

  const float inspector_open_t =
      std::clamp(motion_.spring(kInspectorOpenId, docked_inspector_target ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);
  const bool drawer_capturing = active_drawer_ != OverlayDrawer::none;
  const bool insp_interactive = !drawer_capturing && docked_inspector_target && inspector_open_t > 0.98F;

  const ChatPaneWidths bounds_w = compute_chat_pane_widths(canvas.w, 0.0F, inspector_open_t, 0.0F, inspector_width_);
  const VerticalSplitterSpec insp_spec{
      .id = kInspectorSplitterId,
      .bounds = canvas,
      .default_size = kInspectorWidth,
      .min_size = std::min(kMinInspectorWidth, bounds_w.max_inspector_w),
      .max_size = bounds_w.max_inspector_w,
      .anchor_right = true,
  };
  VerticalSplitterResult insp_res = begin_vertical_splitter(ctx, insp_spec, inspector_width_, insp_interactive);
  if (insp_res.drag_ended || insp_res.reset_triggered) {
    mark_prefs_dirty();
  }

  const ChatPaneWidths w = compute_chat_pane_widths(canvas.w, 0.0F, inspector_open_t, 0.0F, insp_res.size);
  const ChatPaneWidths target_w = compute_chat_pane_widths(
      std::max(canvas.w, settled_w), 0.0F, docked_inspector_target ? 1.0F : 0.0F, 0.0F, insp_res.size);
  const float eff_inspector_w = w.eff_inspector_w;
  const float insp_div_x = std::round(canvas.x + canvas.w - eff_inspector_w);
  insp_res.divider_x = insp_div_x;

  const bool draw_inspector = eff_inspector_w >= 1.0F;
  const float chat_right = draw_inspector ? insp_div_x : (canvas.x + canvas.w);
  const Rect chat_rect{canvas.x, canvas.y, std::max(0.0F, chat_right - canvas.x), canvas.h};
  const Rect inspector_clip{insp_div_x, canvas.y, std::max(0.0F, (canvas.x + canvas.w) - insp_div_x), canvas.h};

  // Suppress hover & scroll interaction on underlying chat/inspector while the inspector slide-over drawer is active.
  const float saved_mx = ctx.mouse_x;
  const float saved_my = ctx.mouse_y;
  if (active_drawer_ == OverlayDrawer::inspector) {
    ctx.mouse_x = -1.0F;
    ctx.mouse_y = -1.0F;
  }

  const bool eff_inspector_open = inspector_effectively_open();
  chat_state_.inspector_open = eff_inspector_open;
  if (chat_rect.w > 0.0F && chat_rect.h > 0.0F) {
    ChatCallbacks chat_cbs{
        .on_toggle_inspector = [this]() { toggle_inspector(); },
        .on_open_agent =
            [this](CompanionId cid) {
              bridge_.select_agent_dm(cid);
              active_focus_id_ = kChatComposerFocusId;
            },
        .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
        .on_set_model_and_effort =
            [this](std::string model, ReasoningEffort eff) {
              bridge_.set_model_and_effort(model, eff);
              prefs_.default_model = std::move(model);
              prefs_.reasoning_effort = effort_to_string(eff);
              mark_prefs_dirty();
            },
        .on_open_model_settings = [this](std::string_view highlight_id) { open_settings(SettingsPage::models, highlight_id); },
        .inspector_open = eff_inspector_open,
        .animate_companions = animate_companions_,
        .code_line_numbers = prefs_.code_line_numbers,
        .collapse_long_code = prefs_.collapse_long_code,
        .send_key = prefs_.send_key,
        .stream_reveal = prefs_.stream_reveal,
        .message_details = prefs_.message_details,
        .stable_chat_w = target_w.chat_w,
    };
    render_chat_view(ctx, bridge_, snap, chat_rect, chat_state_, md_cache_, chat_cbs);
  }

  auto make_inspector_callbacks = [this](bool is_drawer) -> InspectorCallbacks {
    return InspectorCallbacks{
        .on_select_agent_dm =
            [this, is_drawer](CompanionId cid) {
              bridge_.select_agent_dm(cid);
              if (is_drawer) {
                active_drawer_ = OverlayDrawer::none;
              }
              active_focus_id_ = kChatComposerFocusId;
            },
        .on_open_memory_view = [this]() { set_view(NavView::memory); },
        .on_open_files_view = [this]() { set_view(NavView::files); },
        .on_open_file =
            [this](const std::string& rel_path) {
              files_state_.selected_path = rel_path;
              files_state_.cached_path.clear();
              files_state_.preview_scroll.scroll_to(0.0F, true);
              set_view(NavView::files);
            },
        .animate_companions = animate_companions_,
    };
  };

  // Docked right context inspector, clipped smoothly with a soft seam during its spring glide.
  if (draw_inspector && inspector_clip.w >= 1.0F && inspector_clip.h > 0.0F) {
    const Rect full_inspector{insp_div_x, canvas.y, w.inspector_w, canvas.h};
    const InspectorCallbacks insp_cbs = make_inspector_callbacks(false);
    const bool gliding = inspector_open_t > 0.005F && inspector_open_t < 0.995F;
    const float prev_op = ctx.dl.opacity();
    ctx.push_clip(inspector_clip);
    if (gliding) {
      ctx.dl.set_opacity(prev_op * (0.45F + 0.55F * inspector_open_t));
    }
    render_inspector_view(ctx, bridge_, snap, full_inspector, inspector_state_, md_cache_, insp_cbs);
    if (gliding) {
      ctx.dl.set_opacity(prev_op);
      const float seam_a = std::sin(inspector_open_t * 3.14159265F) * (ctx.theme.dark ? 0.24F : 0.08F);
      ctx.dl.rect_gradient_h(Rect{inspector_clip.x, inspector_clip.y, 10.0F, inspector_clip.h},
                             0.0F,
                             Color{0.0F, 0.0F, 0.0F, seam_a},
                             Color{0.0F, 0.0F, 0.0F, 0.0F});
    }
    ctx.pop_clip();

    const float prev_sp_op = ctx.dl.opacity();
    if (inspector_open_t < 0.995F) {
      ctx.dl.set_opacity(prev_sp_op * inspector_open_t);
    }
    draw_vertical_splitter(ctx, insp_spec, insp_res, insp_interactive);
    ctx.dl.set_opacity(prev_sp_op);
  }

  // Restore pointer state for floating inspector slide-over drawer (Compact / Medium widths).
  if (active_drawer_ == OverlayDrawer::inspector) {
    ctx.mouse_x = saved_mx;
    ctx.mouse_y = saved_my;
    ctx.scroll_regions.clear();
  }

  const float drawer_open_t = std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(0.0F), 0.0F, 1.0F);
  if (rendered_drawer_ == OverlayDrawer::inspector && drawer_open_t > 0.005F) {
    const Theme& th = ctx.theme;
    ctx.push_clip(canvas);
    ctx.dl.rect(canvas, 0.0F, th.overlay.with_alpha(th.overlay.a * drawer_open_t));
    if (drawer_capturing) {
      ctx.add_hit(canvas, [this]() { active_drawer_ = OverlayDrawer::none; }, CursorKind::arrow);
    }
    const float dw = std::round(std::clamp(inspector_width_, 280.0F, std::max(280.0F, std::min(360.0F, canvas.w - 56.0F))));
    const float dx = std::round(canvas.x + canvas.w - dw * drawer_open_t);
    const Rect drawer_rect{dx, canvas.y, dw, canvas.h};
    ctx.dl.shadow(drawer_rect, 0.0F, 28.0F, 0.0F, th.shadow_strong.with_alpha((th.dark ? 0.56F : 0.18F) * drawer_open_t));
    if (drawer_capturing) {
      ctx.add_hit(drawer_rect, {}, CursorKind::arrow);
    }
    const InspectorCallbacks insp_cbs = make_inspector_callbacks(true);
    ctx.push_clip(drawer_rect);
    render_inspector_view(ctx, bridge_, snap, drawer_rect, inspector_state_, md_cache_, insp_cbs);
    ctx.pop_clip();
    ctx.dl.vdivider(drawer_rect.x, drawer_rect.y, drawer_rect.h, th.line, 1.0F);
    ctx.pop_clip();
  }
}

// ---------------------------------------------------------------------------
// Hubs under the shared 52px header band: Tasks (Threads | Routines) & Files (Workspace | Memory)
// ---------------------------------------------------------------------------

void DesktopApp::render_tasks_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas) {
  if (canvas.w <= 40.0F || canvas.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_routines = (view_ == NavView::routines);

  const Rect header{canvas.x, canvas.y, canvas.w, kHeaderBarHeight};
  ctx.dl.rect(header, 0.0F, th.bg);

  const float pad_x = canvas.w >= 680.0F ? 24.0F : 16.0F;
  const Rect hc = header_content_rect(ctx, header, pad_x);
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       hc.x,
                                                       header.y,
                                                       header.h,
                                                       "Tasks",
                                                       type::title,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Threads", "Routines"};
  constexpr float kSegW = 158.0F;
  const float seg_x = hc.x + title_w + (canvas.w >= 680.0F ? 16.0F : 12.0F);
  if (seg_x + kSegW + 92.0F < hc.x + hc.w) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, kSegW, kCtrlH},
        kModeLabels,
        on_routines ? 1 : 0,
        [this](int idx) { set_view(idx == 0 ? NavView::tasks : NavView::routines); },
        type::label);
  }

  const bool creating = on_routines ? routines_state_.creating_routine : tasks_state_.creating_task;
  constexpr float kBtnW = 78.0F;
  const Rect new_btn{hc.x + hc.w - kBtnW, ctrl_y, kBtnW, kCtrlH};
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
  const float count_left_min = seg_x + kSegW + 16.0F;
  if (new_btn.x - 14.0F - count_w > count_left_min) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   new_btn.x - 14.0F - count_w,
                                   header.y,
                                   header.h,
                                   count_text,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular);
  }

  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line_soft, 1.0F);

  const Rect body_clip{canvas.x, canvas.y + kHeaderBarHeight, canvas.w, std::max(0.0F, canvas.h - kHeaderBarHeight)};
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
    render_routines_view(ctx, bridge_, snap, body, routines_state_, [this](std::uint64_t fid) { set_focus(fid); });
  } else {
    render_tasks_view(
        ctx,
        bridge_,
        snap,
        body,
        tasks_state_,
        md_cache_,
        [this](const std::string& conv_id) {
          if (!conv_id.empty()) {
            bridge_.select_conversation(conv_id);
            bridge_.mark_conversation_read(conv_id);
          }
          set_view(NavView::chat);
        },
        [this](std::uint64_t fid) { set_focus(fid); });
  }
  if (animating_body) {
    ctx.dl.set_opacity(prev_op);
    ctx.pop_clip();
  }
}

void DesktopApp::render_files_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas) {
  if (canvas.w <= 40.0F || canvas.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_memory = (view_ == NavView::memory);

  const Rect header{canvas.x, canvas.y, canvas.w, kHeaderBarHeight};
  ctx.dl.rect(header, 0.0F, th.bg);

  const float pad_x = canvas.w >= 680.0F ? 24.0F : 16.0F;
  const Rect hc = header_content_rect(ctx, header, pad_x);
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       hc.x,
                                                       header.y,
                                                       header.h,
                                                       "Files",
                                                       type::title,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Workspace", "Memory"};
  constexpr float kSegW = 172.0F;
  const float seg_x = hc.x + title_w + (canvas.w >= 680.0F ? 16.0F : 12.0F);
  if (seg_x + kSegW + 104.0F < hc.x + hc.w) {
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
    constexpr float kBtnW = 102.0F;
    const Rect new_btn{hc.x + hc.w - kBtnW, ctrl_y, kBtnW, kCtrlH};
    draw_button(
        ctx,
        new_btn,
        creating ? "Close" : "New note",
        creating ? ButtonVariant::secondary : ButtonVariant::primary,
        [this]() {
          memory_state_.creating_note = !memory_state_.creating_note;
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
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     new_btn.x - 14.0F - count_w,
                                     header.y,
                                     header.h,
                                     count_text,
                                     type::label,
                                     th.muted,
                                     FontStyle::regular);
    }
  } else {
    const bool compact_refresh = (hc.w < 420.0F);
    const float btn_w = compact_refresh ? 28.0F : 88.0F;
    const Rect refresh_btn{hc.x + hc.w - btn_w, ctrl_y, btn_w, kCtrlH};
    if (compact_refresh) {
      draw_icon_button(
          ctx,
          refresh_btn,
          IconKind::refresh,
          [this]() {
            bridge_.refresh_workspace_files();
            files_state_.cached_path.clear();
            show_toast("Workspace refreshed");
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
            bridge_.refresh_workspace_files();
            files_state_.cached_path.clear();
            show_toast("Workspace refreshed");
          },
          IconKind::refresh);
    }

    const std::string repo = workspace_basename(snap.workspace_path);
    const float avail_meta_w = std::max(0.0F, refresh_btn.x - 14.0F - meta_left_min);
    if (avail_meta_w > 48.0F) {
      const float repo_w = std::min(avail_meta_w, ctx.atlas.measure_text(repo, type::code, FontStyle::mono));
      ctx.atlas.draw_text_centered_y(ctx.dl,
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

  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line_soft, 1.0F);

  const Rect body_clip{canvas.x, canvas.y + kHeaderBarHeight, canvas.w, std::max(0.0F, canvas.h - kHeaderBarHeight)};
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
    render_memory_view(ctx, bridge_, snap, body, memory_state_, md_cache_, [this](std::uint64_t fid) {
      set_focus(fid);
    });
  } else {
    render_files_view(ctx, bridge_, snap, body, files_state_, md_cache_, [this](std::uint64_t fid) { set_focus(fid); });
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
    motion_.snap_smooth(kSidebarToggleVisId, sidebar_is_docked(size_class_) ? 0.0F : 1.0F);
    const float init_win_r = (!maximized_now && window_transparent_) ? kWindowCornerRadius : 0.0F;
    motion_.snap_spring(kWindowCornerId, init_win_r);
  } else if (width_changed) {
    const WindowSizeClass next_sc = classify_window_width_hysteresis(logical_w, size_class_);
    if (next_sc != size_class_) {
      size_class_ = next_sc;
      if (active_drawer_ == OverlayDrawer::sidebar && size_class_ != WindowSizeClass::compact) {
        const float promoted_t = live_resizing ? 1.0F : std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(1.0F), 0.0F, 1.0F);
        active_drawer_ = OverlayDrawer::none;
        rendered_drawer_ = OverlayDrawer::none;
        motion_.snap_spring(kDrawerOpenId, 0.0F);
        if (sidebar_visible_) {
          motion_.snap_spring(kSidebarOpenId, promoted_t);
        }
      } else if (active_drawer_ == OverlayDrawer::inspector && size_class_ == WindowSizeClass::expanded) {
        const float promoted_t = live_resizing ? 1.0F : std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(1.0F), 0.0F, 1.0F);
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
        motion_.snap_smooth(kSidebarToggleVisId, sidebar_is_docked(size_class_) ? 0.0F : 1.0F);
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
      .mouse_x = modal_open() ? -1.0F : mouse_x_,
      .mouse_y = modal_open() ? -1.0F : mouse_y_,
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
      .on_copy_text =
          [this](std::string_view text) {
            if (on_set_clipboard_) {
              on_set_clipboard_(text);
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

  dl.rect(Rect{0.0F, 0.0F, logical_w, logical_h}, 0.0F, th.bg);

  // Shell geometry: one persistent sidebar + the active workspace canvas sharing a single 52px header band
  // that doubles as the borderless window's drag region.
  const bool sb_docked_target = sidebar_is_docked(size_class_);
  const float sidebar_open_t =
      std::clamp(motion_.spring(kSidebarOpenId, sb_docked_target ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);
  const float drawer_open_t =
      std::clamp(motion_.spring(kDrawerOpenId, active_drawer_ != OverlayDrawer::none ? 1.0F : 0.0F, kSpringResize),
                 0.0F,
                 1.0F);
  if (active_drawer_ != OverlayDrawer::none) {
    rendered_drawer_ = active_drawer_;
  } else if (drawer_open_t <= 0.005F) {
    rendered_drawer_ = OverlayDrawer::none;
  }
  const bool drawer_capturing = active_drawer_ != OverlayDrawer::none;

  const Rect window_rect{0.0F, 0.0F, logical_w, logical_h};
  const float max_sb_w = std::clamp(logical_w - kMinMainWidth, kMinSidebarWidth, kMaxSidebarWidth);
  const bool sb_interactive = !drawer_capturing && sb_docked_target && sidebar_open_t > 0.98F;
  const VerticalSplitterSpec sb_spec{
      .id = kSidebarSplitterId,
      .bounds = window_rect,
      .default_size = kSidebarWidth,
      .min_size = kMinSidebarWidth,
      .max_size = max_sb_w,
      .anchor_right = false,
  };
  VerticalSplitterResult sb_res = begin_vertical_splitter(ctx, sb_spec, sidebar_width_, sb_interactive);
  if (sb_res.drag_ended || sb_res.reset_triggered) {
    mark_prefs_dirty();
  }
  const float full_sb_w = std::round(sb_res.size);
  const float eff_sb_w = std::round(full_sb_w * sidebar_open_t);
  sb_res.divider_x = eff_sb_w;
  const bool draw_sidebar = eff_sb_w >= 1.0F;
  const float main_x = draw_sidebar ? eff_sb_w + 1.0F : 0.0F;
  const float settled_main_w = std::max(0.0F, logical_w - (sb_docked_target ? full_sb_w + 1.0F : 0.0F));

  // Header-band chrome reservations: floating "show sidebar" toggle (left) and window controls (right).
  const float sb_toggle_t =
      std::clamp(ctx.smooth(kSidebarToggleVisId, sb_docked_target ? 0.0F : 1.0F, 18.0F), 0.0F, 1.0F);
  const Rect sb_toggle_rect{main_x + 12.0F, std::round(kHeaderBarHeight * 0.5F - 14.0F), 28.0F, 28.0F};
  ctx.chrome_left_x = sb_docked_target ? 0.0F : (sb_toggle_rect.x + sb_toggle_rect.w + 2.0F);
  ctx.chrome_right_x = logical_w - kWindowControlsWidth - 6.0F;

  const AppSidebarCallbacks sidebar_cbs = make_sidebar_callbacks();

  // Docked sidebar (clipped during its spring glide so content never squeezes or re-wraps).
  if (draw_sidebar) {
    const Rect sidebar_clip{0.0F, 0.0F, eff_sb_w, logical_h};
    const Rect full_sidebar{eff_sb_w - full_sb_w, 0.0F, full_sb_w, logical_h};
    const float saved_mx = ctx.mouse_x;
    const float saved_my = ctx.mouse_y;
    if (drawer_capturing) {
      ctx.mouse_x = -1.0F;
      ctx.mouse_y = -1.0F;
    }
    const bool gliding = sidebar_open_t > 0.005F && sidebar_open_t < 0.995F;
    const float prev_op = dl.opacity();
    ctx.push_clip(sidebar_clip);
    if (gliding) {
      dl.set_opacity(prev_op * (0.45F + 0.55F * sidebar_open_t));
    }
    render_app_sidebar(ctx, snap, full_sidebar, false, sidebar_state_, sidebar_cbs);
    dl.set_opacity(prev_op);
    ctx.pop_clip();
    ctx.mouse_x = saved_mx;
    ctx.mouse_y = saved_my;
  }

  // Active workspace canvas with a soft remount fade between destinations.
  const Rect canvas_clip{main_x, 0.0F, std::max(0.0F, logical_w - main_x), logical_h};
  const float view_enter_t = std::clamp(motion_.spring(kViewEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float view_offset_y = (1.0F - view_enter_t) * 6.0F;
  const Rect canvas = view_offset_y > 0.05F ? canvas_clip.translated(0.0F, view_offset_y) : canvas_clip;
  const float prev_view_op = dl.opacity();
  const bool animating_view = view_enter_t < 0.999F;
  ctx.push_clip(canvas_clip);
  if (animating_view) {
    dl.set_opacity(prev_view_op * std::clamp(0.35F + 0.65F * view_enter_t, 0.0F, 1.0F));
  }
  const float saved_view_mx = ctx.mouse_x;
  const float saved_view_my = ctx.mouse_y;
  if (rendered_drawer_ == OverlayDrawer::sidebar && drawer_capturing) {
    ctx.mouse_x = -1.0F;
    ctx.mouse_y = -1.0F;
  }

  switch (view_) {
    case NavView::chat:
      render_chat_workspace(ctx, snap, canvas, settled_main_w);
      break;
    case NavView::agents:
      render_agents_view(
          ctx,
          bridge_,
          snap,
          canvas,
          agents_state_,
          [this](CompanionId cid) {
            bridge_.select_agent_dm(cid);
            set_view(NavView::chat);
          },
          [this](std::uint64_t fid) { set_focus(fid); },
          [this]() { open_settings(SettingsPage::models, "default_model"); });
      break;
    case NavView::usage:
      render_usage_view(ctx, bridge_, snap, canvas, usage_state_, [this](CompanionId cid) {
        bridge_.select_agent_dm(cid);
        set_view(NavView::chat);
      });
      break;
    case NavView::tasks:
    case NavView::routines:
      render_tasks_hub(ctx, snap, canvas);
      break;
    case NavView::files:
    case NavView::memory:
      render_files_hub(ctx, snap, canvas);
      break;
  }

  ctx.mouse_x = saved_view_mx;
  ctx.mouse_y = saved_view_my;
  if (animating_view) {
    dl.set_opacity(prev_view_op);
  }
  ctx.pop_clip();

  // Floating "show sidebar" toggle whenever the sidebar is collapsed or living in a Compact drawer.
  if (sb_toggle_t > 0.02F) {
    const float prev_op = dl.opacity();
    dl.set_opacity(prev_op * sb_toggle_t);
    draw_icon_button(
        ctx,
        sb_toggle_rect,
        IconKind::sidebar_left,
        [this]() { toggle_sidebar(); },
        "Show sidebar (Ctrl+B)",
        false,
        15.0F,
        8.0F,
        widget_id("shell.sidebar.show"));
    dl.set_opacity(prev_op);
  }

  // Sidebar hairline seam + draggable splitter.
  if (draw_sidebar) {
    const float prev_op = dl.opacity();
    if (sidebar_open_t < 0.995F) {
      dl.set_opacity(prev_op * sidebar_open_t);
    }
    draw_vertical_splitter(ctx, sb_spec, sb_res, sb_interactive);
    dl.set_opacity(prev_op);
  }

  // Compact slide-over sidebar drawer above the dimmed workspace.
  if (rendered_drawer_ == OverlayDrawer::sidebar && drawer_open_t > 0.005F) {
    dl.rect(window_rect, 0.0F, th.overlay.with_alpha(th.overlay.a * drawer_open_t));
    if (drawer_capturing) {
      ctx.add_hit(window_rect, [this]() { active_drawer_ = OverlayDrawer::none; }, CursorKind::arrow);
    }
    const float dw = std::round(std::clamp(sidebar_width_, 248.0F, std::max(248.0F, std::min(320.0F, logical_w - 56.0F))));
    const float dx = std::round(-(1.0F - drawer_open_t) * dw);
    const Rect drawer_rect{dx, 0.0F, dw, logical_h};
    dl.shadow(drawer_rect, 0.0F, 28.0F, 0.0F, th.shadow_strong.with_alpha((th.dark ? 0.56F : 0.18F) * drawer_open_t));
    if (drawer_capturing) {
      ctx.add_hit(drawer_rect, {}, CursorKind::arrow);
    }
    ctx.push_clip(drawer_rect);
    render_app_sidebar(ctx, snap, drawer_rect, true, sidebar_state_, sidebar_cbs);
    ctx.pop_clip();
    dl.vdivider(drawer_rect.x + drawer_rect.w - 1.0F, 0.0F, logical_h, th.line, 1.0F);
  }

  // Window controls float on top of every pane header (always reachable, even above drawers).
  const WindowControlsCallbacks win_cbs{
      .window_focused = window_focused_,
      .window_maximized = maximized_now,
      .on_minimize = on_window_minimize_,
      .on_toggle_maximize = on_window_toggle_maximize_,
      .on_close = on_window_close_,
  };
  render_window_controls(ctx, logical_w, win_cbs);

  // Account & Theme popover anchored to the sidebar footer.
  render_account_menu(ctx, snap, sidebar_state_, sidebar_cbs);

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
        .on_set_model_and_effort =
            [this](std::string model, ReasoningEffort eff) {
              bridge_.set_model_and_effort(model, eff);
              prefs_.default_model = std::move(model);
              prefs_.reasoning_effort = effort_to_string(eff);
              mark_prefs_dirty();
            },
        .on_set_context_budget =
            [this](std::uint64_t budget) {
              bridge_.set_context_budget(budget);
              prefs_.context_budget = budget;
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
    render_settings_sheet(ctx, bridge_, snap, settings_state_, md_cache_, settings_open_, settings_t, scbs);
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

  // Persist focus, drag & cursor state computed during the frame
  active_focus_id_ = ctx.active_focus_id;
  active_drag_id_ = ctx.active_drag_id;
  drag_anchor_y_ = ctx.drag_anchor_y;
  drag_initial_scroll_ = ctx.drag_initial_scroll;
  desired_cursor_ = ctx.desired_cursor;

  if (motion_.has_active_motion() || toast_timer_ > 0.0F || active_drag_id_ != 0ULL || atlas.atlas_overflowed()) {
    ctx.request_frame(FrameDemand::active);
  }
  if (snap.busy) {
    ctx.request_frame(FrameDemand::ambient);
  }
  last_frame_demand_ = ctx.frame_demand;
  last_rendered_revision_ = bridge_.revision();

  if (active_drag_id_ != 0ULL) {
    drag_started_during_press_ = true;
  }

  // Dispatch buffered scroll wheel to the topmost clipped scroll region
  if (std::abs(pending_wheel_dy_) > 1e-4F) {
    if (!ctx.wheel_consumed) {
      ctx.dispatch_wheel(mouse_x_, mouse_y_, pending_wheel_dy_, 48.0F);
    }
    pending_wheel_dy_ = 0.0F;
  }
  pending_wheel_dx_ = 0.0F;

  // Clear read-only Markdown selection if clicked outside selectable text
  if (pending_mouse_pressed_ && !ctx.selection_hit_this_frame && !modal_open()) {
    text_selection_.clear();
  }

  // Remember interactive & drag-gutter rects inside the header band so OS dragging never steals clicks or splitters.
  header_hit_rects_.clear();
  for (const HitTarget& h : ctx.hits) {
    if ((h.on_click || h.cursor != CursorKind::arrow) && h.rect.y < kHeaderBarHeight && h.rect.w < logical_w * 0.9F) {
      header_hit_rects_.push_back(h.rect);
    }
  }

  // Double-clicking any empty stretch of the header band toggles maximize (respecting modals, menus, drawers & splitters).
  if (pending_double_click_ && ctx.active_drag_id == 0ULL && is_header_drag_point(mouse_x_, mouse_y_)) {
    if (on_window_toggle_maximize_) {
      on_window_toggle_maximize_();
    }
  }

  // Dispatch click on mouse release when not consumed by drag
  if (pending_mouse_released_) {
    text_selection_.press_tracking = false;
    if (!drag_started_during_press_ && active_drag_id_ == 0ULL) {
      ctx.dispatch_click(mouse_release_x_, mouse_release_y_);
    }
    active_drag_id_ = 0ULL;
    drag_started_during_press_ = false;
    pending_mouse_released_ = false;
  }

  pending_mouse_pressed_ = false;
  pending_double_click_ = false;

  // Floating tooltip & toast overlays
  ctx.toast_text = toast_text_;
  ctx.toast_timer = toast_timer_;
  draw_tooltip_overlay(ctx);
  draw_toast_overlay(ctx);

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
  const bool has_focused_editor = (active_focus_id_ == kChatComposerFocusId || active_focus_id_ == kChatSearchFocusId ||
                                   palette_state_.open || settings_open_);
  return has_focused_editor ? 530 : 1000;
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
