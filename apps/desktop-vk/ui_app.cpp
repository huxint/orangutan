#include "ui_app.hpp"

#include <algorithm>
#include <array>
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

namespace orangutan::vkui {
namespace {

constexpr float kTitlebarResizeMargin = 6.0F;

constexpr std::uint64_t kThemeTransitionId = widget_id("app.theme_t");
constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");
constexpr std::uint64_t kWindowCornerId = widget_id("win.corner_r");
constexpr std::uint64_t kTitlebarWordmarkId = widget_id("titlebar.wordmark_t");
constexpr std::uint64_t kTitlebarPillWId = widget_id("titlebar.pill_w");
constexpr std::uint64_t kRailActiveYId = widget_id("rail.active_y");
constexpr std::uint64_t kSidebarOpenId = widget_id("shell.sidebar_open");
constexpr std::uint64_t kInspectorOpenId = widget_id("shell.inspector_open");
constexpr std::uint64_t kDrawerOpenId = widget_id("shell.drawer_open");
constexpr std::uint64_t kViewEnterId = widget_id("shell.view_enter");
constexpr std::uint64_t kHubBodyEnterId = widget_id("shell.hub_body_enter");
constexpr std::uint64_t kAccountMenuOpenId = widget_id("shell.account_menu.open");

constexpr std::uint64_t kPaletteOpenId = widget_id("palette.open");
constexpr std::uint64_t kPaletteSelYId = widget_id("palette.sel_y");
constexpr std::uint64_t kPaletteCardWId = widget_id("palette.card_w");
constexpr std::uint64_t kPaletteTopYId = widget_id("palette.top_y");
constexpr std::uint64_t kPaletteSearchFocusId = widget_id("palette.search");
constexpr std::uint64_t kPaletteScrollId = widget_id("palette.scroll");
constexpr std::uint64_t kSettingsOpenId = widget_id("settings.open");

constexpr std::uint64_t kSidebarScrollId = widget_id("shell.sidebar.scroll");
constexpr std::uint64_t kSidebarSearchFocusId = widget_id("shell.sidebar.search");
constexpr std::uint64_t kSidebarNewChannelFocusId = widget_id("shell.sidebar.new_channel");
constexpr std::uint64_t kSidebarSplitterId = widget_id("shell.splitter.sidebar");
constexpr std::uint64_t kInspectorSplitterId = widget_id("shell.splitter.inspector");

constexpr std::uint64_t kMemoryNewTitleFocusId = widget_id("view.memory.new_title");
constexpr std::uint64_t kTasksNewTitleFocusId = widget_id("view.tasks.new_title");
constexpr std::uint64_t kRoutineNewTitleFocusId = widget_id("view.routines.new_title");

constexpr float kMinSidebarWidth = 190.0F;
constexpr float kMaxSidebarWidth = 380.0F;
constexpr float kMinInspectorWidth = 248.0F;
constexpr float kMaxInspectorWidth = 440.0F;
constexpr float kMinChatWidth = 340.0F;

struct RailNavSpec {
  NavView view;
  IconKind icon;
  std::string_view tooltip;
};

constexpr std::array<RailNavSpec, 5> kPrimaryRailItems{{
    {.view = NavView::chat, .icon = IconKind::rail_chats, .tooltip = "Chats (Ctrl+1)"},
    {.view = NavView::tasks, .icon = IconKind::rail_tasks, .tooltip = "Tasks (Ctrl+2)"},
    {.view = NavView::agents, .icon = IconKind::rail_agents, .tooltip = "Agents (Ctrl+3)"},
    {.view = NavView::usage, .icon = IconKind::rail_usage, .tooltip = "Usage (Ctrl+4)"},
    {.view = NavView::files, .icon = IconKind::rail_files, .tooltip = "Files (Ctrl+5)"},
}};

[[nodiscard]] bool is_rail_item_active(NavView current, NavView item) noexcept {
  if (item == NavView::tasks) {
    return current == NavView::tasks || current == NavView::routines;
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
      return 2;
    case NavView::usage:
      return 3;
    case NavView::files:
    case NavView::memory:
      return 4;
  }
  return 0;
}

[[nodiscard]] std::string effort_to_string(ReasoningEffort eff) {
  switch (eff) {
    case ReasoningEffort::low:
      return "low";
    case ReasoningEffort::medium:
      return "medium";
    case ReasoningEffort::high:
      return "high";
    case ReasoningEffort::xhigh:
      return "xhigh";
  }
  return "high";
}

[[nodiscard]] std::string_view compact_sidebar_title(const ConversationSummary& conv) noexcept {
  if (conv.kind == ConversationKind::employee_dm) {
    constexpr std::string_view kSep = " \xC2\xB7 ";
    if (const std::size_t pos = conv.title.find(kSep); pos != std::string::npos && pos > 0U) {
      return std::string_view{conv.title}.substr(0U, pos);
    }
  }
  return conv.title;
}

[[nodiscard]] std::string_view compact_sidebar_preview(const ConversationSummary& conv,
                                                       std::string_view short_title) noexcept {
  std::string_view preview =
      conv.preview_text.empty() ? std::string_view{conv.subtitle} : std::string_view{conv.preview_text};
  if (conv.kind == ConversationKind::employee_dm && !short_title.empty() && preview.starts_with(short_title) &&
      preview.size() > short_title.size() + 2U && preview.substr(short_title.size(), 2U) == ": ") {
    return preview.substr(short_title.size() + 2U);
  }
  return preview;
}

[[nodiscard]] std::string workspace_basename(std::string_view ws_path) {
  while (ws_path.size() > 1U && (ws_path.back() == '/' || ws_path.back() == '\\')) {
    ws_path.remove_suffix(1U);
  }
  if (ws_path.empty() || ws_path == ".") {
    return "workspace";
  }
  const std::string name = std::filesystem::path{ws_path}.filename().string();
  return name.empty() ? "workspace" : name;
}

[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool icontains(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (needle.size() > haystack.size()) {
    return false;
  }
  const auto found =
      std::ranges::search(haystack, needle, [](char a, char b) noexcept { return ascii_lower(a) == ascii_lower(b); });
  return !found.empty();
}

[[nodiscard]] bool istarts_with(std::string_view haystack, std::string_view prefix) noexcept {
  if (prefix.empty()) {
    return true;
  }
  if (prefix.size() > haystack.size()) {
    return false;
  }
  return std::ranges::equal(haystack.substr(0U, prefix.size()), prefix, [](char a, char b) noexcept {
    return ascii_lower(a) == ascii_lower(b);
  });
}

[[nodiscard]] std::string trim_copy(std::string_view sv) {
  std::size_t start = 0U;
  while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n')) {
    ++start;
  }
  std::size_t end = sv.size();
  while (end > start && (sv[end - 1U] == ' ' || sv[end - 1U] == '\t' || sv[end - 1U] == '\r' || sv[end - 1U] == '\n')) {
    --end;
  }
  return std::string{sv.substr(start, end - start)};
}

[[nodiscard]] std::size_t companion_slot(CompanionId id) noexcept {
  const auto idx = static_cast<std::size_t>(id);
  return idx < 6U ? idx : 0U;
}

[[nodiscard]] AgentOnlineStatus status_for_companion(const AgentSnapshot& snap, CompanionId id) noexcept {
  for (const auto& agent : snap.agents) {
    if (agent.id == id) {
      return agent.status;
    }
  }
  return AgentOnlineStatus::online;
}

[[nodiscard]] CompanionMood mood_for_status(AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::working:
      return CompanionMood::working;
    case AgentOnlineStatus::waiting:
      return CompanionMood::guarding;
    case AgentOnlineStatus::online:
    case AgentOnlineStatus::idle:
      return CompanionMood::idle;
  }
  return CompanionMood::idle;
}

void draw_channel_streaming_dot(UiCtx& ctx, float av_cx, float av_cy, float avatar_size, Color row_bg) {
  const float radius = avatar_size * 0.5F;
  constexpr float kDotRadius = 3.6F;
  const float dx = av_cx + radius * 0.72F;
  const float dy = av_cy + radius * 0.72F;
  const Color dot_col = ctx.theme.accent;
  const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F);
  ctx.dl.circle(dx, dy, kDotRadius + 1.5F + pulse * 1.4F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.45F)));
  ctx.dl.circle(dx, dy, kDotRadius + 1.55F, row_bg);
  ctx.dl.circle(dx, dy, kDotRadius, dot_col);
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
      // Preserve readable minimum internal pane widths while bounding visible animated slots cleanly.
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
      palette_open_(cfg.palette_open),
      settings_open_(cfg.initial_settings_page.has_value()) {
  if (cfg.initial_settings_page.has_value()) {
    settings_state_.active_page = *cfg.initial_settings_page;
    palette_open_ = false;
  }
  prefs_.ui_zoom = snap_ui_zoom(prefs_.ui_zoom);
  if (cfg.explicit_theme) {
    prefs_.theme = cfg.dark_mode ? ThemeMode::dark : ThemeMode::light;
  }
  sync_effective_theme();
  active_theme_ = dark_mode_ ? dark_ : light_;

  if (prefs_.sidebar_width >= 190.0F && prefs_.sidebar_width <= 380.0F) {
    sidebar_width_ = prefs_.sidebar_width;
  }
  if (prefs_.inspector_width >= 248.0F && prefs_.inspector_width <= 440.0F) {
    inspector_width_ = prefs_.inspector_width;
  }
  motion_.set_reduced(prefs_.reduce_motion);
  chat_state_.reduce_motion = prefs_.reduce_motion;

  // Apply persisted model / effort / context budget overrides to the live bridge when non-empty.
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
  usage_state_.range = cfg.initial_usage_range;
  usage_state_.metric = cfg.initial_usage_metric;
  active_focus_id_ = palette_open_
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
  motion_.snap_spring(kPaletteOpenId, palette_open_ ? 1.0F : 0.0F);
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
  account_menu_open_ = false;
  active_drawer_ = OverlayDrawer::none;
  if (view_ == v) {
    return;
  }
  if (view_ == NavView::chat || v == NavView::chat) {
    detach_chat_reveals(chat_state_);
  }
  const int prev_slot = rail_slot_for_view(view_);
  const int next_slot = rail_slot_for_view(v);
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

bool DesktopApp::is_titlebar_drag_point(float x, float y) const noexcept {
  if (modal_open() || y < 0.0F || y >= kTitlebarHeight) {
    return false;
  }
  if (last_logical_w_ > 0.0F && (x < 0.0F || x >= last_logical_w_)) {
    return false;
  }
  if (!is_window_maximized()) {
    if (y < kTitlebarResizeMargin || x < kTitlebarResizeMargin) {
      return false;
    }
    if (last_logical_w_ > 0.0F && x >= last_logical_w_ - kTitlebarResizeMargin) {
      return false;
    }
  }
  if (titlebar_search_rect_.w > 0.0F && titlebar_search_rect_.contains(x, y)) {
    return false;
  }
  if (titlebar_controls_rect_.w > 0.0F && titlebar_controls_rect_.contains(x, y)) {
    return false;
  }
  return true;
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
  account_menu_open_ = false;
  if (view_ != NavView::chat) {
    set_view(NavView::chat);
    if (size_class_ == WindowSizeClass::compact) {
      active_drawer_ = OverlayDrawer::sidebar;
      rendered_drawer_ = OverlayDrawer::sidebar;
    } else {
      sidebar_visible_ = true;
      mark_prefs_dirty();
    }
    active_drag_id_ = 0ULL;
    return;
  }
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
  account_menu_open_ = false;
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

void DesktopApp::open_command_palette() {
  account_menu_open_ = false;
  active_drawer_ = OverlayDrawer::none;
  if (settings_open_) {
    close_settings();
  }
  if (!palette_open_) {
    palette_prev_focus_id_ = active_focus_id_;
  }
  palette_open_ = true;
  palette_editor_.clear();
  palette_last_query_.clear();
  palette_selected_idx_ = 0;
  palette_scroll_.scroll_to(0.0F, true);
  palette_scroll_to_selected_ = false;
  motion_.snap_spring(kPaletteSelYId, 0.0F);
  active_focus_id_ = kPaletteSearchFocusId;
  active_drag_id_ = 0ULL;
  drag_started_during_press_ = false;
}

void DesktopApp::close_command_palette() noexcept {
  if (!palette_open_) {
    return;
  }
  palette_open_ = false;
  palette_scroll_to_selected_ = false;
  if (active_focus_id_ == kPaletteSearchFocusId) {
    if (palette_prev_focus_id_ != 0ULL && palette_prev_focus_id_ != kPaletteSearchFocusId) {
      active_focus_id_ = palette_prev_focus_id_;
    } else {
      active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
    }
  }
}

void DesktopApp::open_settings(SettingsPage page, std::string_view highlight_id) {
  account_menu_open_ = false;
  active_drawer_ = OverlayDrawer::none;
  if (palette_open_) {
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

std::vector<DesktopApp::PaletteEntry> DesktopApp::build_palette_entries(const AgentSnapshot& snap,
                                                                        std::string_view query) {
  std::vector<PaletteEntry> raw;
  raw.reserve(32U + snap.conversations.size() + snap.coding_threads.size());

  auto push_if_match = [&raw, query](PaletteEntry entry, std::string_view extra_match = {}) {
    if (query.empty() || icontains(entry.title, query) || icontains(entry.subtitle, query) ||
        icontains(entry.category, query) || (!extra_match.empty() && icontains(extra_match, query))) {
      raw.push_back(std::move(entry));
    }
  };

  // 1. Primary & Secondary Views
  struct ViewEntrySpec {
    NavView view;
    std::string_view title;
    std::string_view subtitle;
    IconKind icon;
  };
  constexpr std::array<ViewEntrySpec, 7> kViewSpecs{{
      {.view = NavView::chat, .title = "Chats", .subtitle = "Ctrl+1", .icon = IconKind::rail_chats},
      {.view = NavView::tasks, .title = "Tasks", .subtitle = "Ctrl+2", .icon = IconKind::rail_tasks},
      {.view = NavView::routines, .title = "Routines", .subtitle = "Tasks · Routines", .icon = IconKind::rail_routines},
      {.view = NavView::agents, .title = "Agents", .subtitle = "Ctrl+3", .icon = IconKind::rail_agents},
      {.view = NavView::usage, .title = "Usage", .subtitle = "Ctrl+4", .icon = IconKind::rail_usage},
      {.view = NavView::files, .title = "Files", .subtitle = "Ctrl+5", .icon = IconKind::rail_files},
      {.view = NavView::memory, .title = "Memory", .subtitle = "Files · Memory", .icon = IconKind::rail_memory},
  }};
  for (const ViewEntrySpec& vs : kViewSpecs) {
    push_if_match(PaletteEntry{
        .id = std::format("view.{}", static_cast<int>(vs.view)),
        .category = "View",
        .title = std::string{vs.title},
        .subtitle = std::string{vs.subtitle},
        .icon = vs.icon,
        .companion = std::nullopt,
        .action = [this, next = vs.view]() { set_view(next); },
    });
  }

  // 2. Quick Actions
  push_if_match(
      PaletteEntry{
          .id = "action.settings",
          .category = "Action",
          .title = "Open Settings",
          .subtitle = "Ctrl+,",
          .icon = IconKind::rail_settings,
          .companion = std::nullopt,
          .action = [this]() { open_settings(settings_state_.active_page); },
      },
      "preferences options config");

  push_if_match(
      PaletteEntry{
          .id = "action.theme",
          .category = "Action",
          .title = dark_mode_ ? "Switch to Light theme" : "Switch to Dark theme",
          .subtitle = "Ctrl+Shift+T",
          .icon = dark_mode_ ? IconKind::sun : IconKind::moon,
          .companion = std::nullopt,
          .action =
              [this]() {
                set_dark_mode(!dark_mode_);
                show_toast(dark_mode_ ? "Dark mode" : "Light mode");
              },
      },
      "appearance dark light mode color");

  push_if_match(
      PaletteEntry{
          .id = "action.inspector",
          .category = "Action",
          .title = "Toggle Right Inspector",
          .subtitle = "Ctrl+I",
          .icon = IconKind::sidebar_right,
          .companion = std::nullopt,
          .action = [this]() { toggle_inspector(); },
      },
      "panel threads context team");

  push_if_match(
      PaletteEntry{
          .id = "action.sidebar",
          .category = "Action",
          .title = "Toggle Chats Sidebar",
          .subtitle = "Ctrl+B",
          .icon = IconKind::sidebar_left,
          .companion = std::nullopt,
          .action = [this]() { toggle_sidebar(); },
      },
      "panel conversations rooms channels");

  // 3. Conversations & Companions
  for (const ConversationSummary& conv : snap.conversations) {
    std::string role_hint = conv.subtitle;
    if (conv.avatar_companion.has_value()) {
      const CompanionProfile& prof = companion_profile(*conv.avatar_companion);
      if (role_hint.empty()) {
        role_hint = std::string{prof.role_title};
      }
    }
    const IconKind conv_icon = (conv.kind == ConversationKind::channel) ? IconKind::hash : IconKind::chat;
    push_if_match(
        PaletteEntry{
            .id = "conv." + conv.id,
            .category = (conv.kind == ConversationKind::employee_dm) ? "Agent" : "Chat",
            .title = std::string{compact_sidebar_title(conv)},
            .subtitle = role_hint,
            .icon = conv_icon,
            .companion = conv.avatar_companion,
            .action =
                [this, cid = conv.id]() {
                  bridge_.select_conversation(cid);
                  bridge_.mark_conversation_read(cid);
                  set_view(NavView::chat);
                  active_focus_id_ = kChatComposerFocusId;
                },
        },
        conv.title);
  }

  // 4. Coding Threads
  for (const CodingThreadView& thread : snap.coding_threads) {
    const std::string sub = !thread.pr_tag.empty() ? thread.pr_tag : thread.model_label;
    push_if_match(
        PaletteEntry{
            .id = "thread." + thread.id,
            .category = "Thread",
            .title = thread.title,
            .subtitle = sub,
            .icon = IconKind::git_branch,
            .companion = thread.assignee,
            .action =
                [this, tid = thread.id]() {
                  tasks_state_.selected_thread_id = tid;
                  set_view(NavView::tasks);
                },
        },
        thread.summary);
  }

  // 5. Workspace Files (top matching entries so the palette stays focused and fast)
  const std::size_t max_files = query.empty() ? 5U : 12U;
  std::size_t files_added = 0U;
  for (const WorkspaceFileEntry& file : snap.workspace_files) {
    if (file.is_dir) {
      continue;
    }
    if (!query.empty() && !icontains(file.name, query) && !icontains(file.rel_path, query) &&
        !icontains("File", query)) {
      continue;
    }
    raw.push_back(PaletteEntry{
        .id = "file." + file.rel_path,
        .category = "File",
        .title = file.name,
        .subtitle = file.rel_path,
        .icon = IconKind::file_code,
        .companion = std::nullopt,
        .action =
            [this, rel = file.rel_path]() {
              files_state_.selected_path = rel;
              files_state_.cached_path.clear();
              files_state_.preview_scroll.scroll_to(0.0F, true);
              set_view(NavView::files);
            },
    });
    ++files_added;
    if (files_added >= max_files) {
      break;
    }
  }

  // 6. Settings deep-links (settings.<page>.<id>)
  for (const SettingSpec& spec : kSettingSpecs) {
    const SettingsPageSpec& pspec = settings_page_spec(spec.page);
    const std::string extra = std::format("{} {} {}", spec.keywords, spec.description, pspec.slug);
    push_if_match(
        PaletteEntry{
            .id = std::format("settings.{}.{}", pspec.slug, spec.id),
            .category = "Setting",
            .title = std::string{spec.title},
            .subtitle = std::string{pspec.title},
            .icon = pspec.icon,
            .companion = std::nullopt,
            .action = [this, page = spec.page, sid = std::string{spec.id}]() { open_settings(page, sid); },
        },
        extra);
  }

  if (!query.empty()) {
    auto rank_entry = [query](const PaletteEntry& e) noexcept -> int {
      if (istarts_with(e.title, query)) {
        return 0;
      }
      if (icontains(e.title, query)) {
        return 1;
      }
      if (icontains(e.subtitle, query)) {
        return 2;
      }
      return 3;
    };
    std::ranges::stable_sort(raw, [&rank_entry](const PaletteEntry& a, const PaletteEntry& b) noexcept {
      return rank_entry(a) < rank_entry(b);
    });
  }

  return raw;
}

TextEditor* DesktopApp::active_editor_ptr() noexcept {
  if (palette_open_) {
    return &palette_editor_;
  }
  if (settings_open_) {
    return active_editor(settings_state_, active_focus_id_);
  }
  if (active_focus_id_ == 0ULL) {
    return nullptr;
  }
  switch (view_) {
    case NavView::chat:
      if (sidebar_effectively_open()) {
        if (sidebar_search_open_ && active_focus_id_ == kSidebarSearchFocusId) {
          return &sidebar_search_editor_;
        }
        if (creating_channel_ && active_focus_id_ == kSidebarNewChannelFocusId) {
          return &new_channel_editor_;
        }
      }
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

void DesktopApp::submit_new_channel() {
  std::string title = trim_copy(new_channel_editor_.text());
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
  new_channel_editor_.clear();
  creating_channel_ = false;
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

  // 0. Global Ctrl+K Command Palette, Ctrl+, Settings sheet, Ctrl+Shift+T theme, and Ctrl+=/-/0 zoom
  if (ev.ctrl && !ev.alt && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
    if (!ev.shift && c == 'k') {
      if (palette_open_) {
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

  // 0b. Modal Command Palette keyboard navigation (captures Up/Down/Tab/Enter/Esc)
  if (palette_open_) {
    if (ev.code == KeyCode::escape) {
      close_command_palette();
      return;
    }
    if (ev.code == KeyCode::up || ev.code == KeyCode::down || ev.code == KeyCode::enter || ev.code == KeyCode::tab) {
      const auto snap_ptr = bridge_.snapshot();
      const AgentSnapshot& snap = *snap_ptr;
      const std::string q = trim_copy(palette_editor_.text());
      std::vector<PaletteEntry> entries = build_palette_entries(snap, q);
      const int n = static_cast<int>(entries.size());
      if (n > 0) {
        palette_selected_idx_ = std::clamp(palette_selected_idx_, 0, n - 1);
        if (ev.code == KeyCode::up || (ev.code == KeyCode::tab && ev.shift)) {
          palette_selected_idx_ = (palette_selected_idx_ - 1 + n) % n;
          palette_scroll_to_selected_ = true;
          return;
        }
        if (ev.code == KeyCode::down || (ev.code == KeyCode::tab && !ev.shift)) {
          palette_selected_idx_ = (palette_selected_idx_ + 1) % n;
          palette_scroll_to_selected_ = true;
          return;
        }
        if (ev.code == KeyCode::enter) {
          std::function<void()> act = std::move(entries[static_cast<std::size_t>(palette_selected_idx_)].action);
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
      palette_scroll_.scroll_by(-180.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      palette_scroll_.scroll_by(180.0F);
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
    // 1. Global Navigation & Workspace Shortcuts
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

    // 2. Escape: Layered dismissal of transient overlays / search / reply / active turn
    if (ev.code == KeyCode::escape) {
      if (account_menu_open_) {
        account_menu_open_ = false;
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
        if (creating_channel_) {
          creating_channel_ = false;
          new_channel_editor_.clear();
          active_focus_id_ = kChatComposerFocusId;
          return;
        }
        if (sidebar_search_open_) {
          sidebar_search_open_ = false;
          sidebar_search_editor_.clear();
          active_focus_id_ = kChatComposerFocusId;
          return;
        }
        if (!chat_state_.replying_to_sender.empty() || !chat_state_.replying_to_text.empty()) {
          chat_state_.replying_to_sender.clear();
          chat_state_.replying_to_text.clear();
          return;
        }
        if (active_drawer_ != OverlayDrawer::none) {
          active_drawer_ = OverlayDrawer::none;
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

    // 3. Page Navigation
    if (ev.code == KeyCode::page_up) {
      scroll_active_view_page(1.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      scroll_active_view_page(-1.0F);
      return;
    }
  }

  // 4. Focused TextEditor Editing & Navigation (or Read-Only Markdown Selection Copy / Select-All)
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
  for (float& bounce : sidebar_pet_bounces_) {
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
// Custom Pure-Vulkan 36px Borderless CSD Titlebar
// ---------------------------------------------------------------------------

void DesktopApp::render_titlebar(UiCtx& ctx, Rect area) {
  if (area.w <= 0.0F || area.h <= 0.0F) {
    titlebar_search_rect_ = Rect{};
    titlebar_controls_rect_ = Rect{};
    return;
  }

  const Theme& th = ctx.theme;
  const float focus_t = ctx.smooth(kWindowFocusId, window_focused_ ? 1.0F : 0.0F, 16.0F);
  const float chrome_alpha = 0.66F + 0.34F * focus_t;
  ctx.dl.rect(area, 0.0F, th.rail);

  // Left: luminous 20x20 indigo squircle aligned over the 52px rail center + crisp Orangutan wordmark
  constexpr float kBrandSize = 20.0F;
  const float rail_usable_w = kRailWidth - 1.0F;
  const Rect brand{area.x + std::round((rail_usable_w - kBrandSize) * 0.5F),
                   area.y + std::round((area.h - kBrandSize) * 0.5F),
                   kBrandSize,
                   kBrandSize};
  const Color brand_accent = lerp_color(th.muted, th.accent, 0.35F + 0.65F * focus_t);
  ctx.dl.rect_gradient(brand, 6.0F, lerp_color(brand_accent, hex(0xFFFFFF), th.dark ? 0.14F : 0.10F), brand_accent);
  ctx.dl.rect(brand, 6.0F, Color{0.0F, 0.0F, 0.0F, 0.0F}, hex(0xFFFFFF, th.dark ? 0.16F : 0.22F), 1.0F);
  ctx.dl.ring(brand.center_x(), brand.center_y(), 5.3F, 2.1F, th.on_accent.with_alpha(chrome_alpha));

  float left_end_x = brand.x + brand.w + 10.0F;
  const float wordmark_t = ctx.smooth(kTitlebarWordmarkId, area.w >= 540.0F ? 1.0F : 0.0F, 18.0F);
  if (wordmark_t > 0.01F) {
    const float wordmark_x = brand.x + brand.w + 9.0F - (1.0F - wordmark_t) * 6.0F;
    const Color wm_col = lerp_color(th.muted, th.subtext, focus_t).with_alpha(wordmark_t);
    const float wordmark_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                            wordmark_x,
                                                            area.y,
                                                            area.h,
                                                            "Orangutan",
                                                            type::label,
                                                            wm_col,
                                                            FontStyle::semibold);
    left_end_x = brand.x + brand.w + 10.0F + (wordmark_w + 7.0F) * wordmark_t;
  }

  // Right: 3 flush 42x36 native-feel SDF window control buttons (Minimize, Maximize/Restore, Close)
  constexpr float kWinBtnW = 42.0F;
  const float win_btn_h = area.h;
  const Rect close_rect{area.x + area.w - kWinBtnW, area.y, kWinBtnW, win_btn_h};
  const Rect max_rect{close_rect.x - kWinBtnW, area.y, kWinBtnW, win_btn_h};
  const Rect min_rect{max_rect.x - kWinBtnW, area.y, kWinBtnW, win_btn_h};
  titlebar_controls_rect_ = Rect{min_rect.x, area.y, kWinBtnW * 3.0F, win_btn_h};

  const bool maximized = is_window_maximized();
  const Color win_idle_ink = lerp_color(th.muted, th.subtext, focus_t);

  auto draw_win_button = [&ctx, &th, win_idle_ink](Rect rect,
                                                   IconKind icon,
                                                   float icon_size,
                                                   std::uint64_t id,
                                                   bool danger,
                                                   std::string_view tooltip,
                                                   std::function<void()> on_click) {
    const bool hovered = ctx.is_hovered(rect);
    const bool pressed = hovered && ctx.mouse_down;
    const float hover_t = ctx.smooth(widget_id("titlebar.hov", id), hovered ? 1.0F : 0.0F, 22.0F);
    const float press_t = ctx.smooth(widget_id("titlebar.prs", id), pressed ? 1.0F : 0.0F, 28.0F);
    const float drawn_icon = icon_size * (1.0F - 0.06F * press_t);

    if (danger) {
      const Color danger_fill = lerp_color(hex(0xE5484D), hex(0xCC3B40), press_t);
      if (hover_t > 0.005F) {
        ctx.dl.rect(rect, 0.0F, danger_fill.with_alpha(hover_t));
      }
      const Color fg = lerp_color(win_idle_ink, hex(0xFFFFFF), hover_t);
      ctx.dl.icon(icon, rect.center_x(), rect.center_y(), drawn_icon, fg);
    } else {
      const Color fill = lerp_color(th.hover, th.panel, press_t);
      if (hover_t > 0.005F) {
        ctx.dl.rect(rect, 0.0F, fill.with_alpha(hover_t));
      }
      const Color fg = lerp_color(win_idle_ink, th.text, std::max(hover_t, press_t));
      ctx.dl.icon(icon, rect.center_x(), rect.center_y(), drawn_icon, fg);
    }

    if (hovered && !tooltip.empty()) {
      ctx.set_tooltip(rect, std::string{tooltip});
    }
    ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
  };

  draw_win_button(min_rect, IconKind::window_min, 12.5F, 1ULL, false, "Minimize", [this]() {
    if (on_window_minimize_) {
      on_window_minimize_();
    }
  });
  draw_win_button(max_rect,
                  maximized ? IconKind::window_restore : IconKind::window_max,
                  12.0F,
                  2ULL,
                  false,
                  maximized ? "Restore" : "Maximize",
                  [this]() {
                    if (on_window_toggle_maximize_) {
                      on_window_toggle_maximize_();
                    }
                  });
  draw_win_button(close_rect, IconKind::close, 12.5F, 3ULL, true, "Close", [this]() {
    if (on_window_close_) {
      on_window_close_();
    }
  });

  // Center: fluid Quick Command / Search Bar (scales smoothly from 220px on compact to 420px on ultrawide)
  const float max_pill_w = std::max(0.0F, min_rect.x - left_end_x - 24.0F);
  const float ideal_pill_w = std::clamp(std::round(area.w * 0.28F), 220.0F, 420.0F);
  const float target_pill_w = std::min(ideal_pill_w, max_pill_w);
  const float anim_pill_w = ctx.spring_px(kTitlebarPillWId, target_pill_w, kSpringResize, true);
  const float pill_w = std::min(std::round(anim_pill_w), max_pill_w);
  if (pill_w >= 112.0F) {
    constexpr float kPillH = 26.0F;
    const float ideal_x = area.x + std::round((area.w - pill_w) * 0.5F);
    const float pill_x = std::clamp(ideal_x, left_end_x + 12.0F, min_rect.x - 12.0F - pill_w);
    const float pill_y = area.y + std::round((area.h - kPillH) * 0.5F);
    const Rect pill{pill_x, pill_y, pill_w, kPillH};
    titlebar_search_rect_ = pill;

    const bool hovered = ctx.is_hovered(pill);
    const bool pressed = hovered && ctx.mouse_down;
    const float hover_t = ctx.smooth(widget_id("titlebar.search.hov"), hovered ? 1.0F : 0.0F, 20.0F);
    const float press_t = ctx.smooth(widget_id("titlebar.search.prs"), pressed ? 1.0F : 0.0F, 28.0F);
    const float active_t = std::max(hover_t, palette_open_ ? 0.85F : 0.0F);

    const Rect draw_pill = press_t > 0.01F ? pill.inset(0.4F * press_t, 0.4F * press_t) : pill;
    const Color unfocused_bg = th.dark ? lerp_color(th.rail, th.input_bg, 0.55F) : lerp_color(th.rail, th.surface, 0.65F);
    const Color rest_bg = lerp_color(unfocused_bg, th.dark ? th.input_bg : th.surface, focus_t);
    const Color pill_bg = lerp_color(lerp_color(rest_bg, th.hover, active_t * 0.65F), th.panel, press_t);
    const Color pill_border =
        palette_open_ ? th.accent_line : lerp_color(lerp_color(th.line_soft, th.line, focus_t), th.line_strong, hover_t);
    ctx.dl.rect(draw_pill, 8.0F, pill_bg, pill_border, 1.0F);
    if (th.dark) {
      ctx.dl.divider(draw_pill.x + 8.0F,
                     draw_pill.y + 1.0F,
                     std::max(0.0F, draw_pill.w - 16.0F),
                     th.top_highlight.with_alpha(th.top_highlight.a * 0.55F),
                     1.0F);
    }

    const Color icon_col = lerp_color(th.muted, palette_open_ ? th.accent : th.subtext, active_t);
    ctx.dl.icon(IconKind::search, draw_pill.x + 13.0F, draw_pill.center_y(), 12.0F, icon_col);

    const bool show_hint = draw_pill.w >= 176.0F;
    float chip_reserve = 10.0F;
    if (show_hint) {
      const float chip_w = draw_kbd_chip(ctx, draw_pill.x + draw_pill.w - 5.0F, draw_pill.center_y(), "Ctrl+K");
      chip_reserve = chip_w + 13.0F;
    }
    const float label_max_w = std::max(24.0F, draw_pill.w - 26.0F - chip_reserve);
    const std::string_view prompt = draw_pill.w >= 240.0F ? "Search or jump to…" : "Search…";
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   draw_pill.x + 25.0F,
                                   draw_pill.y,
                                   draw_pill.h,
                                   prompt,
                                   type::label,
                                   lerp_color(th.muted, th.subtext, hover_t * 0.65F),
                                   FontStyle::regular,
                                   label_max_w,
                                   true);

    if (hovered) {
      ctx.set_tooltip(pill, "Command Palette (Ctrl+K)");
    }
    ctx.add_hit(pill, [this]() { open_command_palette(); }, CursorKind::pointer);
  } else {
    titlebar_search_rect_ = Rect{};
  }

  // Double-clicking empty titlebar area toggles maximize cleanly
  if (pending_double_click_ && ctx.active_drag_id == 0ULL && is_titlebar_drag_point(ctx.mouse_x, ctx.mouse_y)) {
    if (on_window_toggle_maximize_) {
      on_window_toggle_maximize_();
    }
  }

  // Crisp 1px bottom hairline spanning the full titlebar width
  ctx.dl.divider(area.x, area.y + area.h - 1.0F, area.w, th.line, 1.0F);
}

// ---------------------------------------------------------------------------
// Pane 1: Leftmost 52px Icon Rail (5 Orthogonal Destinations + Utilities)
// ---------------------------------------------------------------------------

void DesktopApp::render_icon_rail(UiCtx& ctx, const AgentSnapshot& snap, Rect area) {
  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.rail);

  const float usable_w = std::max(1.0F, area.w - 1.0F);

  std::uint32_t total_unread = 0U;
  for (const auto& conv : snap.conversations) {
    total_unread += conv.unread_count;
  }

  // 5 orthogonal primary navigation icons (36x36 centered, 6px gap) starting cleanly below the titlebar
  constexpr float kBtnSize = 36.0F;
  constexpr float kGapY = 6.0F;
  const float btn_x = area.x + std::round((usable_w - kBtnSize) * 0.5F);
  float y = area.y + 12.0F;

  std::array<Rect, 5> primary_rects{};
  for (std::size_t i = 0; i < kPrimaryRailItems.size(); ++i) {
    primary_rects[i] = Rect{btn_x, y, kBtnSize, kBtnSize};
    y += kBtnSize + kGapY;
  }

  // Bottom utility controls: Settings gear (Ctrl+,) + user avatar account popover ("H")
  constexpr float kUserSize = 28.0F;
  const float user_y = std::max(y + 48.0F, area.y + area.h - 14.0F - kUserSize);
  const float settings_y = user_y - 10.0F - kBtnSize;

  if (settings_y > y + 8.0F) {
    ctx.dl.divider(area.x + 14.0F, settings_y - 10.0F, usable_w - 28.0F, th.line_soft, 1.0F);
  }

  const Rect settings_btn{btn_x, settings_y, kBtnSize, kBtnSize};

  // Compute active rail slot center Y and spring-glide both the 3px left accent pill & active square
  const int active_slot = std::clamp(rail_slot_for_view(view_), 0, 4);
  const float target_active_y = primary_rects[static_cast<std::size_t>(active_slot)].center_y();
  if (last_rail_slot_ == active_slot && std::abs(area.h - last_rail_height_) > 0.5F) {
    motion_.snap_spring(kRailActiveYId, target_active_y);
  }
  last_rail_slot_ = active_slot;
  last_rail_height_ = area.h;

  const float active_cy = ctx.spring(kRailActiveYId, target_active_y, kSpringSnappy);

  // Pass 1: Smooth hover fills behind the gliding active pill
  std::array<float, 5> primary_hover_ts{};
  std::array<float, 5> primary_press_ts{};
  bool active_pressed = false;
  for (std::size_t i = 0; i < kPrimaryRailItems.size(); ++i) {
    const bool active = is_rail_item_active(view_, kPrimaryRailItems[i].view);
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
      const Color bg = lerp_color(th.sidebar_hover, th.panel, press_t);
      ctx.dl.rect(primary_rects[i], 9.0F, bg.with_alpha(std::max(hover_t, press_t)));
    }
  }

  const bool settings_active = settings_open_;
  const bool settings_hov = ctx.is_hovered(settings_btn);
  const bool settings_prs = settings_hov && ctx.mouse_down;
  const float settings_hover_t =
      ctx.smooth(widget_id("rail.hov", 5ULL), (!settings_active && settings_hov) ? 1.0F : 0.0F, 18.0F);
  const float settings_press_t =
      ctx.smooth(widget_id("rail.prs", 5ULL), (!settings_active && settings_prs) ? 1.0F : 0.0F, 28.0F);
  if (settings_active) {
    ctx.dl.rect(settings_btn, 9.0F, th.accent_soft, th.accent_line.with_alpha(0.65F), 1.0F);
  } else if (settings_hover_t > 0.005F || settings_press_t > 0.005F) {
    const Color bg = lerp_color(th.sidebar_hover, th.panel, settings_press_t);
    ctx.dl.rect(settings_btn, 9.0F, bg.with_alpha(std::max(settings_hover_t, settings_press_t)));
  }

  // Pass 2: Spring-gliding active rounded square (clean highlight without edge decorative bar)
  const float active_press_t = ctx.smooth(widget_id("rail.active.prs"), active_pressed ? 1.0F : 0.0F, 28.0F);
  const Rect gliding_btn{btn_x, active_cy - kBtnSize * 0.5F, kBtnSize, kBtnSize};
  const float rail_dim = settings_active ? 0.45F : 1.0F;
  const Rect draw_gliding = active_press_t > 0.01F ? gliding_btn.inset(0.5F * active_press_t, 0.5F * active_press_t) : gliding_btn;
  ctx.dl.rect(draw_gliding,
              9.0F,
              lerp_color(th.accent_soft, lerp_color(th.accent_soft, th.accent, 0.12F), active_press_t).with_alpha(rail_dim),
              th.accent_line.with_alpha((th.dark ? 0.55F : 0.45F) * rail_dim),
              1.0F);

  // Pass 3: Primary navigation icons, unread dot, tooltips, and hit targets
  for (std::size_t i = 0; i < kPrimaryRailItems.size(); ++i) {
    const RailNavSpec& spec = kPrimaryRailItems[i];
    const Rect& btn = primary_rects[i];
    const bool active = is_rail_item_active(view_, spec.view);
    const bool hovered = ctx.is_hovered(btn);
    const float active_t = ctx.smooth(widget_id("rail.act", i), active ? 1.0F : 0.0F, 20.0F);
    const Color idle_col = lerp_color(th.subtext, th.text, std::max(primary_hover_ts[i], primary_press_ts[i]));
    const Color icon_col = lerp_color(idle_col, th.accent, active_t);

    ctx.dl.icon(spec.icon, btn.center_x(), btn.center_y(), 17.5F, icon_col);

    if (spec.view == NavView::chat && total_unread > 0U) {
      const float dot_x = btn.x + btn.w - 7.5F;
      const float dot_y = btn.y + 7.5F;
      const Color cutout =
          lerp_color(lerp_color(th.rail, th.sidebar_hover, primary_hover_ts[i]), th.accent_soft, active_t);
      ctx.dl.circle(dot_x, dot_y, 4.4F, cutout);
      ctx.dl.circle(dot_x, dot_y, 3.0F, th.accent);
    }

    if (hovered) {
      ctx.set_tooltip(btn, std::string{spec.tooltip});
    }
    ctx.add_hit(btn, [this, next = spec.view]() { set_view(next); }, CursorKind::pointer);
  }

  // Settings rail icon (opens centered Settings overlay sheet)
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
    ctx.add_hit(
        settings_btn,
        [this]() {
          if (settings_open_) {
            close_settings();
          } else {
            open_settings(settings_state_.active_page);
          }
        },
        CursorKind::pointer);
  }

  // Compact user avatar circle ("H") toggling the spring-animated Account & Theme popover menu
  const Rect user_btn{area.x + std::round((usable_w - kUserSize) * 0.5F), user_y, kUserSize, kUserSize};
  rail_user_btn_rect_ = user_btn;
  const bool user_hov = ctx.is_hovered(user_btn);
  const bool user_prs = user_hov && ctx.mouse_down;
  const float user_hov_t =
      ctx.smooth(widget_id("rail.hov.user"), (user_hov || account_menu_open_) ? 1.0F : 0.0F, 20.0F);
  const float user_prs_t = ctx.smooth(widget_id("rail.prs.user"), user_prs ? 1.0F : 0.0F, 28.0F);
  const float user_r = (kUserSize * 0.5F) * (1.0F - 0.05F * user_prs_t);
  const Color user_rest_bg = lerp_color(th.panel, th.accent_soft, 0.35F);
  ctx.dl.circle(user_btn.center_x(),
                user_btn.center_y(),
                user_r,
                account_menu_open_ ? th.accent_soft : lerp_color(user_rest_bg, th.hover, user_hov_t),
                account_menu_open_ ? th.accent_line : lerp_color(th.line, th.accent_line, user_hov_t),
                1.0F);
  const float h_w = ctx.atlas.measure_text("H", type::label, FontStyle::semibold);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 user_btn.x + (user_btn.w - h_w) * 0.5F,
                                 user_btn.y,
                                 user_btn.h,
                                 "H",
                                 type::label,
                                 account_menu_open_ ? th.accent : lerp_color(th.subtext, th.text, user_hov_t),
                                 FontStyle::semibold);
  if (user_hov && !account_menu_open_) {
    ctx.set_tooltip(user_btn, "Account & Theme");
  }
  ctx.add_hit(user_btn, [this]() { account_menu_open_ = !account_menu_open_; }, CursorKind::pointer);

  // Right edge crisp 1px hairline separating rail from canvas
  ctx.dl.vdivider(area.x + area.w - 1.0F, area.y, area.h, th.line, 1.0F);
}

// ---------------------------------------------------------------------------
// Pane 2: Chats / Agents / Channels Sidebar
// ---------------------------------------------------------------------------

void DesktopApp::render_chat_sidebar(UiCtx& ctx, const AgentSnapshot& snap, Rect area) {
  if (area.w <= 48.0F || area.h <= 64.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const Color sidebar_bg = th.sidebar;
  ctx.dl.rect(area, 0.0F, sidebar_bg);

  // Unified 48px architectural header bar (forms one continuous beam with Chat & Inspector bars)
  const Rect header{area.x, area.y, area.w, kHeaderBarHeight};
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 header.x + 14.0F,
                                 header.y,
                                 header.h,
                                 "Chats",
                                 type::title,
                                 th.text,
                                 FontStyle::semibold,
                                 std::max(40.0F, header.w - 88.0F),
                                 true);

  const float btn_y = header.y + (header.h - 28.0F) * 0.5F;
  const Rect plus_btn{header.x + header.w - 10.0F - 28.0F, btn_y, 28.0F, 28.0F};
  const Rect search_btn{plus_btn.x - 4.0F - 28.0F, btn_y, 28.0F, 28.0F};

  draw_icon_button(
      ctx,
      search_btn,
      IconKind::search,
      [this]() {
        sidebar_search_open_ = !sidebar_search_open_;
        if (sidebar_search_open_) {
          creating_channel_ = false;
          active_focus_id_ = kSidebarSearchFocusId;
        } else {
          sidebar_search_editor_.clear();
          active_focus_id_ = kChatComposerFocusId;
        }
      },
      "Filter chats",
      sidebar_search_open_,
      14.5F,
      8.0F,
      widget_id("sidebar.hdr.search"));

  draw_icon_button(
      ctx,
      plus_btn,
      IconKind::plus,
      [this]() {
        creating_channel_ = !creating_channel_;
        if (creating_channel_) {
          sidebar_search_open_ = false;
          new_channel_editor_.clear();
          active_focus_id_ = kSidebarNewChannelFocusId;
        } else {
          active_focus_id_ = kChatComposerFocusId;
        }
      },
      "New channel",
      creating_channel_,
      14.5F,
      8.0F,
      widget_id("sidebar.hdr.plus"));

  ctx.dl.divider(area.x, header.y + header.h - 1.0F, area.w, th.line, 1.0F);
  float top_y = header.y + header.h;

  // Optional inline search input
  if (sidebar_search_open_) {
    const Rect search_rect{area.x + 10.0F, top_y + 8.0F, std::max(40.0F, area.w - 20.0F), 30.0F};
    draw_search_input(ctx,
                      search_rect,
                      sidebar_search_editor_,
                      kSidebarSearchFocusId,
                      "Search…",
                      ctx.active_focus_id == kSidebarSearchFocusId,
                      [this]() { set_focus(kSidebarSearchFocusId); });
    top_y += 46.0F;
    ctx.dl.divider(area.x, top_y - 1.0F, area.w, th.line_soft, 1.0F);
  }

  // Optional inline new-channel creator (flat 1px border, zero shadow)
  if (creating_channel_) {
    const Rect form{area.x + 10.0F, top_y + 8.0F, std::max(40.0F, area.w - 20.0F), 96.0F};
    ctx.dl.rect(form, 10.0F, th.panel, th.line, 1.0F);
    ctx.atlas.draw_text(ctx.dl, form.x + 10.0F, form.y + 8.0F, "New channel", type::label, th.subtext, FontStyle::semibold);

    const Rect input_r{form.x + 8.0F, form.y + 26.0F, std::max(24.0F, form.w - 16.0F), 30.0F};
    draw_text_box(
        ctx,
        input_r,
        new_channel_editor_,
        kSidebarNewChannelFocusId,
        "#channel-name",
        ctx.active_focus_id == kSidebarNewChannelFocusId,
        [this]() { set_focus(kSidebarNewChannelFocusId); },
        type::ui,
        false);

    const float act_y = form.y + 62.0F;
    const float btn_w = std::max(40.0F, (form.w - 22.0F) * 0.5F);
    draw_button(ctx, Rect{form.x + 8.0F, act_y, btn_w, 26.0F}, "Cancel", ButtonVariant::ghost, [this]() {
      creating_channel_ = false;
      new_channel_editor_.clear();
      active_focus_id_ = kChatComposerFocusId;
    });
    const bool can_create = !trim_copy(new_channel_editor_.text()).empty();
    draw_button(
        ctx,
        Rect{form.x + 14.0F + btn_w, act_y, btn_w, 26.0F},
        "Create",
        ButtonVariant::primary,
        [this]() { submit_new_channel(); },
        std::nullopt,
        can_create);
    top_y += form.h + 16.0F;
    ctx.dl.divider(area.x, top_y - 1.0F, area.w, th.line_soft, 1.0F);
  }

  // Partition conversations into Pinned, Employees (DMs), and Channels
  const std::string filter_q = sidebar_search_open_ ? trim_copy(sidebar_search_editor_.text()) : std::string{};
  std::vector<const ConversationSummary*> pinned;
  std::vector<const ConversationSummary*> employees;
  std::vector<const ConversationSummary*> channels;
  pinned.reserve(snap.conversations.size());
  employees.reserve(snap.conversations.size());
  channels.reserve(snap.conversations.size());

  for (const auto& conv : snap.conversations) {
    if (!filter_q.empty() && !icontains(conv.title, filter_q) && !icontains(conv.subtitle, filter_q) &&
        !icontains(conv.preview_text, filter_q)) {
      continue;
    }
    switch (conv.kind) {
      case ConversationKind::pinned:
        pinned.push_back(&conv);
        break;
      case ConversationKind::employee_dm:
        employees.push_back(&conv);
        break;
      case ConversationKind::channel:
        channels.push_back(&conv);
        break;
    }
  }

  const Rect list_vp{area.x, top_y, area.w, std::max(0.0F, area.y + area.h - top_y)};
  if (list_vp.h <= 12.0F) {
    return;
  }

  sidebar_scroll_.step(ctx.dt_sec);
  ctx.push_clip(list_vp);

  float y = list_vp.y + 6.0F - sidebar_scroll_.scroll_y;
  const float start_y = y;

  constexpr float kRowH = 50.0F;
  constexpr float kRowGap = 2.0F;
  constexpr float kSectionH = 24.0F;
  constexpr float kTitleTimeGap = 6.0F;
  const Color selected_border = th.dark ? lerp_color(th.accent_line, th.line, 0.35F) : th.accent_line;

  auto draw_conv_row = [this, &ctx, &snap, &th, &list_vp, sidebar_bg, selected_border](const ConversationSummary& conv,
                                                                                       float ry) {
    if (ry + kRowH < list_vp.y - 8.0F || ry > list_vp.y + list_vp.h + 8.0F) {
      return;
    }

    const Rect row{list_vp.x + 8.0F, ry, std::max(40.0F, list_vp.w - 16.0F), kRowH};
    const bool is_selected = (conv.id == snap.active_conversation_id);
    const bool hovered = ctx.is_hovered(row);
    const std::uint64_t row_id = widget_id("sidebar.conv", widget_id(conv.id));
    const float hover_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 18.0F);
    const float select_t = ctx.smooth(widget_id("sidebar.conv.sel", row_id), is_selected ? 1.0F : 0.0F, 20.0F);
    const Color hover_bg = lerp_color(sidebar_bg, th.hover, hover_t);
    const Color row_bg = lerp_color(hover_bg, th.accent_soft, select_t);

    if (select_t > 0.005F || hover_t > 0.005F) {
      const Color border = selected_border.with_alpha(select_t);
      ctx.dl.rect(row, 8.0F, row_bg, border, select_t > 0.01F ? 1.0F : 0.0F);
    }

    const float av_cx = row.x + 20.0F;
    const float av_cy = row.center_y();
    const bool conv_streaming =
        is_selected && (snap.busy || std::ranges::any_of(snap.messages, [](const ChatMessage& m) { return m.streaming; }));
    if (conv_streaming) {
      ctx.request_frame(FrameDemand::ambient);
    }
    if (conv.kind == ConversationKind::employee_dm && conv.avatar_companion.has_value()) {
      const CompanionId cid = *conv.avatar_companion;
      const AgentOnlineStatus st = conv_streaming ? AgentOnlineStatus::working : status_for_companion(snap, cid);
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            28.0F,
                            cid,
                            mood_for_status(st),
                            animate_companions_ || conv_streaming,
                            sidebar_pet_bounces_[companion_slot(cid)],
                            true,
                            st,
                            row_bg);
    } else if (conv.kind == ConversationKind::pinned && conv.avatar_companion.has_value()) {
      const CompanionId cid = *conv.avatar_companion;
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            28.0F,
                            cid,
                            conv_streaming ? CompanionMood::working : CompanionMood::idle,
                            animate_companions_ || conv_streaming,
                            0.0F,
                            conv_streaming,
                            AgentOnlineStatus::working,
                            row_bg);
    } else {
      draw_avatar_channel(ctx, av_cx, av_cy, 28.0F, is_selected);
      if (conv_streaming) {
        draw_channel_streaming_dot(ctx, av_cx, av_cy, 28.0F, row_bg);
      }
    }

    const float tx = row.x + 41.0F;
    const float right_edge = row.x + row.w - 8.0F;
    const float avail_w = std::max(24.0F, right_edge - tx);

    const std::string_view display_title = compact_sidebar_title(conv);
    const FontStyle title_style = is_selected ? FontStyle::semibold : FontStyle::medium;
    const FontMetrics title_fm = ctx.atlas.metrics(type::ui, title_style);
    const float line1_baseline = row.y + 6.0F + title_fm.baseline_offset_for_center(18.0F);

    float time_w = 0.0F;
    if (!conv.time_label.empty()) {
      time_w = ctx.atlas.measure_text(conv.time_label, type::meta, FontStyle::regular);
      if (time_w + 34.0F < avail_w) {
        ctx.atlas.draw_text_baseline(ctx.dl,
                                     right_edge - time_w,
                                     line1_baseline,
                                     conv.time_label,
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular);
      } else {
        time_w = 0.0F;
      }
    }
    const float title_max_w = std::max(20.0F, avail_w - (time_w > 0.0F ? time_w + kTitleTimeGap : 0.0F));
    ctx.atlas.draw_text_baseline(ctx.dl,
                                 tx,
                                 line1_baseline,
                                 display_title,
                                 type::ui,
                                 is_selected ? th.selected_text : th.text,
                                 title_style,
                                 title_max_w,
                                 true);

    float unread_w = 0.0F;
    if (conv.unread_count > 0U) {
      unread_w = draw_unread_pill(ctx, right_edge, row.y + 35.0F, static_cast<int>(conv.unread_count));
    }
    const float preview_max_w = std::max(20.0F, avail_w - (unread_w > 0.0F ? unread_w + 10.0F : 0.0F));
    if (conv_streaming) {
      // Subtle animated 3-dot wave + "responding…" indicator in accent
      for (int di = 0; di < 3; ++di) {
        const float wave = 0.5F + 0.5F * std::sin(ctx.time_sec * 5.2F - static_cast<float>(di) * 0.9F);
        ctx.dl.circle(tx + 3.0F + static_cast<float>(di) * 6.0F,
                      row.y + 35.0F - wave * 1.4F,
                      1.8F,
                      th.accent.with_alpha(0.45F + 0.55F * wave));
      }
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx + 22.0F,
                                     row.y + 26.0F,
                                     18.0F,
                                     "responding…",
                                     type::label,
                                     th.accent,
                                     FontStyle::medium,
                                     std::max(20.0F, preview_max_w - 22.0F),
                                     true);
    } else {
      const std::string_view preview = compact_sidebar_preview(conv, display_title);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     row.y + 26.0F,
                                     18.0F,
                                     preview,
                                     type::label,
                                     th.muted,
                                     FontStyle::regular,
                                     preview_max_w,
                                     true);
    }

    ctx.add_hit(
        row,
        [this, cid = conv.id, avatar = conv.avatar_companion, kind = conv.kind]() {
          bridge_.select_conversation(cid);
          bridge_.mark_conversation_read(cid);
          if (kind == ConversationKind::employee_dm && avatar.has_value()) {
            sidebar_pet_bounces_[companion_slot(*avatar)] = 0.75F;
          }
          if (active_drawer_ == OverlayDrawer::sidebar) {
            active_drawer_ = OverlayDrawer::none;
          }
          if (active_focus_id_ != kSidebarSearchFocusId) {
            active_focus_id_ = kChatComposerFocusId;
          }
        },
        CursorKind::pointer);
  };

  if (pinned.empty() && employees.empty() && channels.empty()) {
    draw_empty_state(ctx,
                     Rect{list_vp.x, y, list_vp.w, std::min(160.0F, list_vp.h)},
                     IconKind::search,
                     filter_q.empty() ? "No conversations yet" : "No matching chats",
                     filter_q.empty() ? "" : "Try another keyword");
    y += 140.0F;
  } else {
    // 1. Pinned Rooms
    for (const ConversationSummary* cp : pinned) {
      draw_conv_row(*cp, y);
      y += kRowH + kRowGap;
    }

    // 2. Collapsible Employees (Agents) section
    if (!employees.empty()) {
      if (!pinned.empty()) {
        y += 10.0F;
      }
      const Rect sec_hdr{list_vp.x + 12.0F, y, std::max(40.0F, list_vp.w - 24.0F), kSectionH};
      draw_section_header(ctx, sec_hdr, "Employees", true, employees_expanded_, [this]() {
        employees_expanded_ = !employees_expanded_;
      });
      y += kSectionH + 3.0F;
      if (employees_expanded_ || !filter_q.empty()) {
        for (const ConversationSummary* cp : employees) {
          draw_conv_row(*cp, y);
          y += kRowH + kRowGap;
        }
      }
    }

    // 3. Collapsible Channels section
    if (!channels.empty()) {
      y += 10.0F;
      const Rect sec_hdr{list_vp.x + 12.0F, y, std::max(40.0F, list_vp.w - 24.0F), kSectionH};
      draw_section_header(ctx, sec_hdr, "Channels", true, channels_expanded_, [this]() {
        channels_expanded_ = !channels_expanded_;
      });
      y += kSectionH + 3.0F;
      if (channels_expanded_ || !filter_q.empty()) {
        for (const ConversationSummary* cp : channels) {
          draw_conv_row(*cp, y);
          y += kRowH + kRowGap;
        }
      }
    }
  }

  ctx.pop_clip();

  sidebar_scroll_.set_bounds(y - start_y + 14.0F, list_vp.h);
  ctx.register_scroll_region(list_vp, &sidebar_scroll_);
  draw_scrollbar(ctx, list_vp, sidebar_scroll_, kSidebarScrollId);
}

// ---------------------------------------------------------------------------
// Pane 2 + Pane 3 + Pane 4 with Smooth Draggable Splitters
// ---------------------------------------------------------------------------

void DesktopApp::render_chat_workspace(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas) {
  const bool docked_sidebar_target = sidebar_is_docked(size_class_);
  const bool docked_inspector_target = inspector_is_docked(size_class_);

  // Seamless drawer promotion when resizing from Compact/Medium back to a wider docked tier.
  if (active_drawer_ == OverlayDrawer::sidebar && size_class_ != WindowSizeClass::compact) {
    const float promoted_t = std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(1.0F), 0.0F, 1.0F);
    active_drawer_ = OverlayDrawer::none;
    rendered_drawer_ = OverlayDrawer::none;
    motion_.snap_spring(kDrawerOpenId, 0.0F);
    if (sidebar_visible_) {
      motion_.snap_spring(kSidebarOpenId, promoted_t);
    }
  } else if (active_drawer_ == OverlayDrawer::inspector && size_class_ == WindowSizeClass::expanded) {
    const float promoted_t = std::clamp(motion_.peek_spring(kDrawerOpenId).value_or(1.0F), 0.0F, 1.0F);
    active_drawer_ = OverlayDrawer::none;
    rendered_drawer_ = OverlayDrawer::none;
    motion_.snap_spring(kDrawerOpenId, 0.0F);
    if (inspector_visible_) {
      motion_.snap_spring(kInspectorOpenId, promoted_t);
    }
  }

  // Spring-driven docked collapse/expand factors & unified draggable splitters.
  const float sidebar_open_t =
      std::clamp(motion_.spring(kSidebarOpenId, docked_sidebar_target ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);
  const float inspector_open_t =
      std::clamp(motion_.spring(kInspectorOpenId, docked_inspector_target ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);

  const float drawer_open_t =
      std::clamp(motion_.spring(kDrawerOpenId, active_drawer_ != OverlayDrawer::none ? 1.0F : 0.0F, kSpringResize),
                 0.0F,
                 1.0F);
  if (active_drawer_ != OverlayDrawer::none) {
    rendered_drawer_ = active_drawer_;
  } else if (drawer_open_t <= 0.005F) {
    rendered_drawer_ = OverlayDrawer::none;
  }
  const bool drawer_showing = rendered_drawer_ != OverlayDrawer::none && drawer_open_t > 0.005F;
  const bool drawer_capturing = active_drawer_ != OverlayDrawer::none;

  const bool sb_interactive = !drawer_capturing && docked_sidebar_target && sidebar_open_t > 0.98F;
  const bool insp_interactive = !drawer_capturing && docked_inspector_target && inspector_open_t > 0.98F;

  const ChatPaneWidths bounds_w =
      compute_chat_pane_widths(canvas.w, sidebar_open_t, inspector_open_t, sidebar_width_, inspector_width_);

  const VerticalSplitterSpec sb_spec{
      .id = kSidebarSplitterId,
      .bounds = canvas,
      .default_size = kSidebarWidth,
      .min_size = std::min(kMinSidebarWidth, bounds_w.max_sidebar_w),
      .max_size = bounds_w.max_sidebar_w,
      .anchor_right = false,
  };
  VerticalSplitterResult sb_res = begin_vertical_splitter(ctx, sb_spec, sidebar_width_, sb_interactive);
  if (sb_res.drag_ended || sb_res.reset_triggered) {
    mark_prefs_dirty();
  }

  const ChatPaneWidths after_sb_w =
      compute_chat_pane_widths(canvas.w, sidebar_open_t, inspector_open_t, sb_res.size, inspector_width_);
  const VerticalSplitterSpec insp_spec{
      .id = kInspectorSplitterId,
      .bounds = canvas,
      .default_size = kInspectorWidth,
      .min_size = std::min(kMinInspectorWidth, after_sb_w.max_inspector_w),
      .max_size = after_sb_w.max_inspector_w,
      .anchor_right = true,
  };
  VerticalSplitterResult insp_res = begin_vertical_splitter(ctx, insp_spec, inspector_width_, insp_interactive);
  if (insp_res.drag_ended || insp_res.reset_triggered) {
    mark_prefs_dirty();
  }

  const ChatPaneWidths w =
      compute_chat_pane_widths(canvas.w, sidebar_open_t, inspector_open_t, sb_res.size, insp_res.size);
  const ChatPaneWidths target_w = compute_chat_pane_widths(
      canvas.w, docked_sidebar_target ? 1.0F : 0.0F, docked_inspector_target ? 1.0F : 0.0F, sb_res.size, insp_res.size);
  const float eff_sidebar_w = w.eff_sidebar_w;
  const float eff_inspector_w = w.eff_inspector_w;

  const float sb_div_x = std::round(canvas.x + eff_sidebar_w);
  const float insp_div_x = std::round(canvas.x + canvas.w - eff_inspector_w);
  sb_res.divider_x = sb_div_x;
  insp_res.divider_x = insp_div_x;

  const bool draw_sidebar = eff_sidebar_w >= 1.0F;
  const bool draw_inspector = eff_inspector_w >= 1.0F;
  const float chat_x = draw_sidebar ? (sb_div_x + 1.0F) : canvas.x;
  const float chat_right = draw_inspector ? insp_div_x : (canvas.x + canvas.w);
  const Rect sidebar_clip{canvas.x, canvas.y, std::max(0.0F, sb_div_x - canvas.x), canvas.h};
  const Rect chat_rect{chat_x, canvas.y, std::max(0.0F, chat_right - chat_x), canvas.h};
  const Rect inspector_clip{insp_div_x, canvas.y, std::max(0.0F, (canvas.x + canvas.w) - insp_div_x), canvas.h};

  // Suppress hover & scroll interaction on obscured underlying panes while a slide-over drawer is open.
  const float saved_mx = ctx.mouse_x;
  const float saved_my = ctx.mouse_y;
  if (drawer_capturing) {
    ctx.mouse_x = -1.0F;
    ctx.mouse_y = -1.0F;
  }

  // Render Pane 2 (Docked Chats Sidebar) clipped smoothly with subtle opacity & seam depth during spring glide
  if (draw_sidebar && sidebar_clip.w >= 1.0F) {
    const Rect full_sidebar{canvas.x - (w.sidebar_w - sidebar_clip.w), canvas.y, w.sidebar_w, canvas.h};
    const bool gliding = sidebar_open_t > 0.005F && sidebar_open_t < 0.995F;
    const float prev_op = ctx.dl.opacity();
    ctx.push_clip(sidebar_clip);
    if (gliding) {
      ctx.dl.set_opacity(prev_op * (0.45F + 0.55F * sidebar_open_t));
    }
    render_chat_sidebar(ctx, snap, full_sidebar);
    if (gliding) {
      ctx.dl.set_opacity(prev_op);
      const float seam_a = std::sin(sidebar_open_t * 3.14159265F) * (ctx.theme.dark ? 0.24F : 0.08F);
      ctx.dl.rect_gradient_h(Rect{sidebar_clip.x + sidebar_clip.w - 10.0F, sidebar_clip.y, 10.0F, sidebar_clip.h},
                             0.0F,
                             Color{0.0F, 0.0F, 0.0F, 0.0F},
                             Color{0.0F, 0.0F, 0.0F, seam_a});
    }
    ctx.pop_clip();
  }

  // Render Pane 3 (Main Conversation Stream)
  const bool eff_inspector_open = inspector_effectively_open();
  const bool eff_sidebar_open = sidebar_effectively_open();
  chat_state_.inspector_open = eff_inspector_open;
  if (chat_rect.w > 0.0F) {
    ChatCallbacks chat_cbs{
        .on_toggle_sidebar = [this]() { toggle_sidebar(); },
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
        .show_sidebar_toggle = !docked_sidebar_target,
        .sidebar_open = eff_sidebar_open,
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

  // Render Pane 4 (Docked Right Context Inspector) clipped smoothly with subtle opacity & seam depth during spring glide
  if (draw_inspector && inspector_clip.w >= 1.0F) {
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
      ctx.dl.rect_gradient_h(Rect{inspector_clip.x + 1.0F, inspector_clip.y, 10.0F, inspector_clip.h},
                             0.0F,
                             Color{0.0F, 0.0F, 0.0F, seam_a},
                             Color{0.0F, 0.0F, 0.0F, 0.0F});
    }
    ctx.pop_clip();
  }

  // Unified pixel-aligned hairlines with hover-intent accent rail & cursor-tracking grip capsule
  if (draw_sidebar && sidebar_clip.w >= 1.0F) {
    const float prev_op = ctx.dl.opacity();
    if (sidebar_open_t < 0.995F) {
      ctx.dl.set_opacity(prev_op * sidebar_open_t);
    }
    draw_vertical_splitter(ctx, sb_spec, sb_res, sb_interactive);
    ctx.dl.set_opacity(prev_op);
  }
  if (draw_inspector && inspector_clip.w >= 1.0F) {
    const float prev_op = ctx.dl.opacity();
    if (inspector_open_t < 0.995F) {
      ctx.dl.set_opacity(prev_op * inspector_open_t);
    }
    draw_vertical_splitter(ctx, insp_spec, insp_res, insp_interactive);
    ctx.dl.set_opacity(prev_op);
  }

  // Restore pointer state for floating responsive Slide-Over Drawer (Compact / Medium modes)
  if (drawer_capturing) {
    ctx.mouse_x = saved_mx;
    ctx.mouse_y = saved_my;
    ctx.scroll_regions.clear();
  }

  if (drawer_showing) {
    const Theme& th = ctx.theme;
    ctx.push_clip(canvas);
    ctx.dl.rect(canvas, 0.0F, Color{0.0F, 0.0F, 0.0F, (th.dark ? 0.42F : 0.20F) * drawer_open_t});
    if (drawer_capturing) {
      ctx.add_hit(canvas, [this]() { active_drawer_ = OverlayDrawer::none; }, CursorKind::arrow);
    }

    if (rendered_drawer_ == OverlayDrawer::sidebar) {
      const float dw = std::round(std::clamp(sidebar_width_, 240.0F, std::max(240.0F, std::min(320.0F, canvas.w - 56.0F))));
      const float dx = std::round(canvas.x - (1.0F - drawer_open_t) * dw);
      const Rect drawer_rect{dx, canvas.y, dw, canvas.h};
      ctx.dl.shadow(drawer_rect, 0.0F, 24.0F, 0.0F, th.shadow_strong.with_alpha((th.dark ? 0.56F : 0.16F) * drawer_open_t));
      if (drawer_capturing) {
        ctx.add_hit(drawer_rect, {}, CursorKind::arrow);
      }
      ctx.push_clip(drawer_rect);
      render_chat_sidebar(ctx, snap, drawer_rect);
      ctx.pop_clip();
      ctx.dl.vdivider(drawer_rect.x + drawer_rect.w - 1.0F, drawer_rect.y, drawer_rect.h, th.line_strong, 1.0F);
    } else if (rendered_drawer_ == OverlayDrawer::inspector) {
      const float dw = std::round(std::clamp(inspector_width_, 264.0F, std::max(264.0F, std::min(340.0F, canvas.w - 56.0F))));
      const float dx = std::round(canvas.x + canvas.w - dw * drawer_open_t);
      const Rect drawer_rect{dx, canvas.y, dw, canvas.h};
      ctx.dl.shadow(drawer_rect, 0.0F, 24.0F, 0.0F, th.shadow_strong.with_alpha((th.dark ? 0.56F : 0.16F) * drawer_open_t));
      if (drawer_capturing) {
        ctx.add_hit(drawer_rect, {}, CursorKind::arrow);
      }
      const InspectorCallbacks insp_cbs = make_inspector_callbacks(true);
      ctx.push_clip(drawer_rect);
      render_inspector_view(ctx, bridge_, snap, drawer_rect, inspector_state_, md_cache_, insp_cbs);
      ctx.pop_clip();
      ctx.dl.vdivider(drawer_rect.x, drawer_rect.y, drawer_rect.h, th.line_strong, 1.0F);
    }
    ctx.pop_clip();
  }
}

// ---------------------------------------------------------------------------
// Unified 48px Architectural Hubs: Tasks (Threads | Routines) & Files (Workspace | Memory)
// ---------------------------------------------------------------------------

void DesktopApp::render_tasks_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas) {
  if (canvas.w <= 40.0F || canvas.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_routines = (view_ == NavView::routines);

  const Rect header{canvas.x, canvas.y, canvas.w, kHeaderBarHeight};
  ctx.dl.rect(header, 0.0F, th.bg);

  const float pad_x = canvas.w >= 680.0F ? 20.0F : 14.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       header.x + pad_x,
                                                       header.y,
                                                       header.h,
                                                       "Tasks",
                                                       type::title,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Threads", "Routines"};
  constexpr float kSegW = 158.0F;
  const float seg_x = header.x + pad_x + title_w + (canvas.w >= 680.0F ? 16.0F : 12.0F);
  if (seg_x + kSegW + 92.0F < header.x + header.w) {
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
  const Rect new_btn{header.x + header.w - pad_x - kBtnW, ctrl_y, kBtnW, kCtrlH};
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

  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line, 1.0F);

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

  const float pad_x = canvas.w >= 680.0F ? 20.0F : 14.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       header.x + pad_x,
                                                       header.y,
                                                       header.h,
                                                       "Files",
                                                       type::title,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Workspace", "Memory"};
  constexpr float kSegW = 172.0F;
  const float seg_x = header.x + pad_x + title_w + (canvas.w >= 680.0F ? 16.0F : 12.0F);
  if (seg_x + kSegW + 104.0F < header.x + header.w) {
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
    const Rect new_btn{header.x + header.w - pad_x - kBtnW, ctrl_y, kBtnW, kCtrlH};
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
    const bool compact_refresh = (header.w < 460.0F);
    const float btn_w = compact_refresh ? 28.0F : 88.0F;
    const Rect refresh_btn{header.x + header.w - pad_x - btn_w, ctrl_y, btn_w, kCtrlH};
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

  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line, 1.0F);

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
// Account & Theme Popover Menu anchored to Rail User Avatar ("H")
// ---------------------------------------------------------------------------

void DesktopApp::render_account_menu(UiCtx& ctx, const AgentSnapshot& snap) {
  const bool open = account_menu_open_ && !modal_open();
  const float open_t = std::clamp(motion_.spring(kAccountMenuOpenId, open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (!open && open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  if (open) {
    ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h}, [this]() { account_menu_open_ = false; }, CursorKind::arrow);
  }

  constexpr float kPopW = 236.0F;
  constexpr float kPopH = 212.0F;
  constexpr float kPopR = 12.0F;
  const float px = std::round(kRailWidth + 8.0F - (1.0F - open_t) * 8.0F);
  const float py = std::round(std::clamp(rail_user_btn_rect_.y + rail_user_btn_rect_.h - kPopH,
                                         44.0F,
                                         std::max(44.0F, ctx.logical_h - kPopH - 10.0F)));
  const Rect box{px, py, kPopW, kPopH};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (open) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  // Header: workspace name
  float y = box.y + 12.0F;
  ctx.atlas.draw_text(ctx.dl, box.x + 12.0F, y, "WORKSPACE", type::meta, th.muted, FontStyle::semibold);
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

  // Theme segmented control (System | Light | Dark)
  static constexpr std::array<std::string_view, 3> kThemeLabels{"System", "Light", "Dark"};
  const int cur_theme = (prefs_.theme == ThemeMode::light) ? 1 : ((prefs_.theme == ThemeMode::dark) ? 2 : 0);
  draw_segmented_control(
      ctx,
      Rect{box.x + 10.0F, y, box.w - 20.0F, 28.0F},
      kThemeLabels,
      cur_theme,
      [this](int idx) {
        const ThemeMode mode = (idx == 1) ? ThemeMode::light : ((idx == 2) ? ThemeMode::dark : ThemeMode::system);
        set_theme_mode(mode);
        show_toast(std::format("Theme: {}", kThemeLabels[static_cast<std::size_t>(std::clamp(idx, 0, 2))]));
      },
      type::meta,
      widget_id("rail.account.theme"));
  y += 37.0F;

  ctx.dl.divider(box.x + 1.0F, y, box.w - 2.0F, th.line_soft, 1.0F);
  y += 6.0F;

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
      ctx.dl.rect(row, item_r, th.hover.with_alpha(hov_t));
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

  draw_item(IconKind::rail_settings, "Settings…", "Ctrl+,", [this]() { open_settings(settings_state_.active_page); });
  draw_item(IconKind::command, "Keyboard shortcuts", "", [this]() { open_settings(SettingsPage::shortcuts); });
  draw_item(IconKind::alert_circle, "About & Diagnostics", "", [this]() { open_settings(SettingsPage::about); });

  ctx.dl.set_opacity(prev_op);
}

// ---------------------------------------------------------------------------
// Spring-Animated Ctrl+K Command Palette
// ---------------------------------------------------------------------------

void DesktopApp::render_command_palette(UiCtx& ctx, const AgentSnapshot& snap) {
  const float palette_t =
      std::clamp(motion_.spring(kPaletteOpenId, palette_open_ ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (!palette_open_ && palette_t <= 0.005F) {
    return;
  }

  const Theme& th = ctx.theme;
  const Rect full_win{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};

  // Dimmed backdrop catching outside clicks to dismiss cleanly
  ctx.dl.rect(full_win, 0.0F, Color{0.0F, 0.0F, 0.0F, 0.26F * palette_t});
  if (palette_open_) {
    ctx.add_hit(full_win, [this]() { close_command_palette(); }, CursorKind::arrow);
  }

  const std::string query = trim_copy(palette_editor_.text());
  if (query != palette_last_query_) {
    palette_last_query_ = query;
    palette_selected_idx_ = 0;
    palette_scroll_.scroll_to(0.0F, true);
    motion_.snap_spring(kPaletteSelYId, 0.0F);
  }

  std::vector<PaletteEntry> entries = build_palette_entries(snap, query);
  const int count = static_cast<int>(entries.size());
  if (count > 0) {
    palette_selected_idx_ = std::clamp(palette_selected_idx_, 0, count - 1);
  } else {
    palette_selected_idx_ = 0;
  }

  constexpr float kCardRadius = 14.0F;
  constexpr float kRowInset = 6.0F;
  constexpr float kRowRadius = concentric_radius(kCardRadius, kRowInset);
  constexpr float kHeaderH = 48.0F;
  constexpr float kFooterH = 30.0F;
  constexpr float kRowH = 38.0F;
  constexpr float kRowGap = 2.0F;
  constexpr float kListPadY = 6.0F;

  const float target_card_w = std::min(580.0F, std::max(280.0F, ctx.logical_w - 32.0F));
  const float target_top_offset = std::round(std::clamp(ctx.logical_h * 0.11F, 44.0F, 88.0F));
  const float card_w =
      std::min(ctx.logical_w - 24.0F, std::round(ctx.spring_px(kPaletteCardWId, target_card_w, kSpringResize, true)));
  const float top_offset = std::round(ctx.spring_px(kPaletteTopYId, target_top_offset, kSpringResize, true));
  constexpr float kVisibleRows = 8.0F;
  constexpr float kIdealListH = kListPadY * 2.0F + kVisibleRows * kRowH + (kVisibleRows - 1.0F) * kRowGap;
  const float max_list_h =
      std::max(120.0F, std::min(kIdealListH, ctx.logical_h - top_offset - kHeaderH - kFooterH - 24.0F));
  const float content_h = (count > 0) ? (kListPadY * 2.0F + static_cast<float>(count) * kRowH +
                                         static_cast<float>(std::max(0, count - 1)) * kRowGap)
                                      : 108.0F;
  const float list_h = std::min(max_list_h, content_h);
  const float card_h = kHeaderH + list_h + kFooterH;
  const float card_x = std::round((ctx.logical_w - card_w) * 0.5F);
  const float card_y = std::round(top_offset + (1.0F - palette_t) * 10.0F);
  const Rect card{card_x, card_y, card_w, card_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * palette_t);

  draw_elevated_surface(ctx, card, kCardRadius, ElevationTier::modal, th.surface, th.line_strong);

  if (palette_open_) {
    ctx.add_hit(card, {}, CursorKind::arrow);
  }

  // Header: command icon + auto-focused search input + clickable Esc keycap
  const Rect header{card.x, card.y, card.w, kHeaderH};
  ctx.dl.icon(IconKind::command, header.x + 22.0F, header.center_y(), 15.0F, th.accent);

  const float esc_w = measure_kbd_chip(ctx, "Esc");
  const Rect esc_badge{header.x + header.w - 12.0F - esc_w, header.center_y() - 10.0F, esc_w, 20.0F};
  draw_kbd_chip(ctx, header.x + header.w - 12.0F, header.center_y(), "Esc");
  if (palette_open_) {
    ctx.add_hit(esc_badge, [this]() { close_command_palette(); }, CursorKind::pointer);
  }

  const Rect input_rect{header.x + 40.0F,
                        header.y + 6.0F,
                        std::max(80.0F, esc_badge.x - (header.x + 40.0F) - 8.0F),
                        36.0F};
  draw_text_box(
      ctx,
      input_rect,
      palette_editor_,
      kPaletteSearchFocusId,
      "Jump to view, room, agent, file…",
      palette_open_ && ctx.active_focus_id == kPaletteSearchFocusId,
      [this]() { set_focus(kPaletteSearchFocusId); },
      type::body,
      true);

  ctx.dl.divider(card.x + 1.0F, header.y + header.h - 1.0F, card.w - 2.0F, th.line, 1.0F);

  // Results list viewport
  const Rect list_vp{card.x + 1.0F, header.y + header.h, card.w - 2.0F, list_h};
  palette_scroll_.set_bounds(content_h, list_vp.h);
  if (palette_scroll_to_selected_ && count > 0) {
    const float item_top = kListPadY + static_cast<float>(palette_selected_idx_) * (kRowH + kRowGap);
    const float item_bottom = item_top + kRowH;
    if (item_top < palette_scroll_.target_y + kListPadY) {
      palette_scroll_.scroll_to(std::max(0.0F, item_top - kListPadY), false);
    } else if (item_bottom > palette_scroll_.target_y + list_vp.h - kListPadY) {
      palette_scroll_.scroll_to(item_bottom - list_vp.h + kListPadY, false);
    }
    palette_scroll_to_selected_ = false;
  }
  palette_scroll_.step(ctx.dt_sec);

  const bool mouse_moved =
      std::abs(ctx.mouse_x - palette_last_mouse_x_) > 0.5F || std::abs(ctx.mouse_y - palette_last_mouse_y_) > 0.5F;
  palette_last_mouse_x_ = ctx.mouse_x;
  palette_last_mouse_y_ = ctx.mouse_y;

  ctx.push_clip(list_vp);
  if (count == 0) {
    draw_empty_state(ctx, list_vp, IconKind::search, "No matching results", "Try a view, room, agent, or setting");
  } else {
    // Update selected row on intentional mouse hover movement before drawing highlight
    if (palette_open_ && mouse_moved && list_vp.contains(ctx.mouse_x, ctx.mouse_y)) {
      const float rel_y = (ctx.mouse_y - list_vp.y) + palette_scroll_.scroll_y - kListPadY;
      const int hov_idx = static_cast<int>(std::floor(rel_y / (kRowH + kRowGap)));
      if (hov_idx >= 0 && hov_idx < count) {
        palette_selected_idx_ = hov_idx;
      }
    }

    // Spring-gliding selection highlight bar in content-space Y
    const float row_right_pad = palette_scroll_.can_scroll() ? 14.0F : kRowInset;
    const float row_w = std::max(40.0F, list_vp.w - kRowInset - row_right_pad);
    const float target_sel_y = static_cast<float>(palette_selected_idx_) * (kRowH + kRowGap);
    const float anim_sel_y = ctx.spring(kPaletteSelYId, target_sel_y, kSpringSnappy);
    const Rect sel_rect{list_vp.x + kRowInset, list_vp.y + kListPadY - palette_scroll_.scroll_y + anim_sel_y, row_w, kRowH};
    ctx.dl.rect(sel_rect, kRowRadius, th.accent_soft, th.accent_line.with_alpha(0.75F), 1.0F);

    for (int i = 0; i < count; ++i) {
      const float ry = list_vp.y + kListPadY - palette_scroll_.scroll_y + static_cast<float>(i) * (kRowH + kRowGap);
      if (ry + kRowH < list_vp.y - 4.0F || ry > list_vp.y + list_vp.h + 4.0F) {
        continue;
      }
      PaletteEntry& entry = entries[static_cast<std::size_t>(i)];
      const Rect row{list_vp.x + kRowInset, ry, row_w, kRowH};
      const bool selected = (i == palette_selected_idx_);
      const bool hovered = palette_open_ && ctx.is_hovered(row);
      const float row_hov_t =
          ctx.smooth(widget_id("palette.row.hov", widget_id(entry.id)), (!selected && hovered) ? 1.0F : 0.0F, 20.0F);
      if (row_hov_t > 0.005F) {
        ctx.dl.rect(row, kRowRadius, th.hover.with_alpha(row_hov_t));
      }

      // Leading icon or companion silhouette
      const float icon_cx = row.x + 19.0F;
      const float icon_cy = row.center_y();
      if (entry.companion.has_value() && entry.category != "Thread") {
        draw_avatar_companion(ctx, icon_cx, icon_cy, 22.0F, *entry.companion, CompanionMood::idle, animate_companions_);
      } else {
        ctx.dl.icon(entry.icon, icon_cx, icon_cy, 15.0F, selected ? th.accent : th.subtext);
      }

      // Right-aligned category chip + optional subtitle / shortcut hint
      float right_edge = row.x + row.w - 10.0F;
      const float cat_w = ctx.atlas.measure_text(entry.category, type::meta, FontStyle::medium) + 12.0F;
      const Rect cat_pill{right_edge - cat_w, row.center_y() - 9.5F, cat_w, 19.0F};
      ctx.dl.rect(cat_pill, 5.5F, selected ? th.surface : th.panel, th.line_soft, 1.0F);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cat_pill.x + 6.0F,
                                     cat_pill.y,
                                     cat_pill.h,
                                     entry.category,
                                     type::meta,
                                     selected ? th.accent : th.muted,
                                     FontStyle::medium);
      right_edge = cat_pill.x - 8.0F;

      const float title_x = row.x + 38.0F;
      const float total_text_w = std::max(40.0F, right_edge - title_x);
      float sub_w = 0.0F;
      if (!entry.subtitle.empty() && total_text_w > 140.0F) {
        const FontStyle sub_style = (entry.category == "View" || entry.category == "Action" || entry.category == "File")
                                        ? FontStyle::mono
                                        : FontStyle::regular;
        const float max_sub_w = std::min(190.0F, total_text_w * 0.46F);
        const float nat_sub_w = ctx.atlas.measure_text(entry.subtitle, type::meta, sub_style);
        sub_w = std::min(nat_sub_w, max_sub_w);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       right_edge - sub_w,
                                       row.y,
                                       row.h,
                                       entry.subtitle,
                                       type::meta,
                                       th.muted,
                                       sub_style,
                                       sub_w,
                                       true);
      }

      const float title_max_w = std::max(40.0F, total_text_w - (sub_w > 0.0F ? (sub_w + 12.0F) : 0.0F));
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     title_x,
                                     row.y,
                                     row.h,
                                     entry.title,
                                     type::ui,
                                     selected ? th.selected_text : th.text,
                                     selected ? FontStyle::semibold : FontStyle::medium,
                                     title_max_w,
                                     true);

      if (palette_open_) {
        ctx.add_hit(
            row,
            [this, act = std::move(entry.action)]() {
              close_command_palette();
              if (act) {
                act();
              }
            },
            CursorKind::pointer);
      }
    }
  }
  ctx.pop_clip();

  if (palette_open_) {
    ctx.register_scroll_region(list_vp, &palette_scroll_);
    draw_scrollbar(ctx, list_vp, palette_scroll_, kPaletteScrollId);
  }

  // Footer hint strip
  const Rect footer{card.x + 1.0F, list_vp.y + list_vp.h, card.w - 2.0F, kFooterH - 1.0F};
  ctx.dl.rect_radii(footer, 0.0F, 0.0F, kCardRadius - 1.0F, kCardRadius - 1.0F, th.panel);
  ctx.dl.divider(card.x + 1.0F, footer.y, card.w - 2.0F, th.line_soft, 1.0F);
  const std::string_view hint_lbl =
      footer.w >= 380.0F ? std::string_view{"↑↓ Navigate · Enter Open · Esc Close"}
                         : std::string_view{"↑↓ · Enter · Esc"};
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 footer.x + 12.0F,
                                 footer.y,
                                 footer.h,
                                 hint_lbl,
                                 type::meta,
                                 th.muted,
                                 FontStyle::regular);
  const std::string count_lbl = std::format("{} {}", count, count == 1 ? "result" : "results");
  const float count_w = ctx.atlas.measure_text(count_lbl, type::meta, FontStyle::mono);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 footer.x + footer.w - 12.0F - count_w,
                                 footer.y,
                                 footer.h,
                                 count_lbl,
                                 type::meta,
                                 th.muted,
                                 FontStyle::mono);

  ctx.dl.set_opacity(prev_op);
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
    // Interactive window edge resize tracks 1:1 with zero trailing spring lag or mid-drag pane slicing.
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
    motion_.snap_smooth(kChatHeaderSbToggleId, sidebar_is_docked(size_class_) ? 0.0F : 1.0F);
    const float init_win_r = (!is_window_maximized() && window_transparent_) ? kWindowCornerRadius : 0.0F;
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
        // Snap docked pane visibility cleanly on live edge-drag breakpoint crossings so panes never slice mid-drag.
        motion_.snap_spring(kSidebarOpenId, sidebar_is_docked(size_class_) ? 1.0F : 0.0F);
        motion_.snap_spring(kInspectorOpenId, inspector_is_docked(size_class_) ? 1.0F : 0.0F);
        motion_.snap_smooth(kChatHeaderSbToggleId, sidebar_is_docked(size_class_) ? 0.0F : 1.0F);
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

  // Top 36px native pure-Vulkan CSD Titlebar
  const float titlebar_h = std::min(kTitlebarHeight, logical_h);
  render_titlebar(ctx, Rect{0.0F, 0.0F, logical_w, titlebar_h});

  // Main Shell below titlebar: Pane 1 (52px Icon Rail) + Active Workspace Canvas
  const float shell_h = std::max(0.0F, logical_h - titlebar_h);
  const Rect rail_rect{0.0F, titlebar_h, std::min(kRailWidth, logical_w), shell_h};
  render_icon_rail(ctx, snap, rail_rect);

  const Rect canvas_clip{rail_rect.w, titlebar_h, std::max(0.0F, logical_w - rail_rect.w), shell_h};
  const float view_enter_t = std::clamp(motion_.spring(kViewEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float view_offset_y = (1.0F - view_enter_t) * 6.0F;
  const Rect canvas = view_offset_y > 0.05F ? canvas_clip.translated(0.0F, view_offset_y) : canvas_clip;
  const float prev_view_op = dl.opacity();
  const bool animating_view = view_enter_t < 0.999F;
  if (animating_view) {
    ctx.push_clip(canvas_clip);
    dl.set_opacity(prev_view_op * std::clamp(0.35F + 0.65F * view_enter_t, 0.0F, 1.0F));
  }

  switch (view_) {
    case NavView::chat:
      render_chat_workspace(ctx, snap, canvas);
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

  if (animating_view) {
    dl.set_opacity(prev_view_op);
    ctx.pop_clip();
  }

  // Account & Theme popover anchored to rail avatar ("H")
  render_account_menu(ctx, snap);

  // Modal layer 1: Centered Settings Overlay Sheet (Ctrl+,)
  const float settings_t =
      std::clamp(motion_.spring(kSettingsOpenId, settings_open_ ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (settings_open_ && !palette_open_) {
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
  if (palette_open_) {
    ctx.mouse_x = mouse_x_;
    ctx.mouse_y = mouse_y_;
    ctx.pending_tooltip.reset();
    ctx.scroll_regions.clear();
  }
  render_command_palette(ctx, snap);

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

  // Dispatch buffered scroll wheel to the topmost clipped scroll region (unless consumed by horizontal scroll)
  if (std::abs(pending_wheel_dy_) > 1e-4F) {
    if (!ctx.wheel_consumed) {
      ctx.dispatch_wheel(mouse_x_, mouse_y_, pending_wheel_dy_, 48.0F);
    }
    pending_wheel_dy_ = 0.0F;
  }
  pending_wheel_dx_ = 0.0F;

  // Clear read-only Markdown selection if the user clicked outside any selectable document.
  if (pending_mouse_pressed_ && !ctx.selection_hit_this_frame && !modal_open()) {
    text_selection_.clear();
  }

  // Dispatch click on mouse release only when the gesture was not consumed by a drag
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

  // Render floating tooltip & toast overlays on top of all panes
  ctx.toast_text = toast_text_;
  ctx.toast_timer = toast_timer_;
  draw_tooltip_overlay(ctx);
  draw_toast_overlay(ctx);

  // Crisp rounded outer shell border + GPU corner cutout with smooth spring flatten/round on maximize/restore
  const bool maximized = is_window_maximized();
  const float target_win_r = (!maximized && window_transparent_) ? kWindowCornerRadius : 0.0F;
  const float anim_win_r = std::clamp(motion_.spring_px(kWindowCornerId, target_win_r, kSpringResize, true),
                                      0.0F,
                                      kWindowCornerRadius);
  if ((!maximized || anim_win_r > 0.2F) && logical_w > 2.0F && logical_h > 2.0F) {
    dl.set_window_corner_radius(anim_win_r);
    const float border_alpha = maximized ? std::clamp(anim_win_r / kWindowCornerRadius, 0.0F, 1.0F) : 1.0F;
    const float focus_t = motion_.peek_smooth(kWindowFocusId).value_or(window_focused_ ? 1.0F : 0.0F);
    if (th.dark && logical_w > anim_win_r * 2.0F + 8.0F) {
      const float hl_inset = std::max(1.0F, anim_win_r);
      dl.divider(hl_inset,
                 1.0F,
                 logical_w - hl_inset * 2.0F,
                 th.top_highlight.with_alpha(th.top_highlight.a * (0.45F + 0.35F * focus_t) * border_alpha),
                 1.0F);
    }
    const Color frame_col =
        lerp_color(th.line.with_alpha(0.80F), th.line_strong.with_alpha(0.90F), focus_t).with_alpha(
            (0.80F + 0.10F * focus_t) * border_alpha);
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
    return 33;  // ~30fps cap for subtle ambient mascot / pulse motion
  }
  // Idle: wake on OS/bridge events, caret blink (530ms), or relative timestamps (1000ms).
  const bool has_focused_editor = (active_focus_id_ == kChatComposerFocusId || active_focus_id_ == kChatSearchFocusId ||
                                   palette_open_ || settings_open_);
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
  const std::size_t start =
      frame_time_count_ < frame_times_ms_.size() ? 0U : frame_time_cursor_;
  for (std::size_t i = 0U; i < frame_time_count_; ++i) {
    out.push_back(frame_times_ms_[(start + i) % frame_times_ms_.size()]);
  }
  return out;
}

}  // namespace orangutan::vkui
