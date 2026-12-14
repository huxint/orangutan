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

constexpr float kShellRailWidth = 52.0F;
constexpr float kHeaderBarHeight = 48.0F;

constexpr std::uint64_t kSidebarScrollId = widget_id("shell.sidebar.scroll");
constexpr std::uint64_t kSidebarSearchFocusId = widget_id("shell.sidebar.search");
constexpr std::uint64_t kSidebarNewChannelFocusId = widget_id("shell.sidebar.new_channel");
constexpr std::uint64_t kSidebarSplitterId = widget_id("shell.splitter.sidebar");
constexpr std::uint64_t kInspectorSplitterId = widget_id("shell.splitter.inspector");

constexpr std::uint64_t kMemorySearchFocusId = widget_id("view.memory.search");
constexpr std::uint64_t kMemoryNewTitleFocusId = widget_id("view.memory.new_title");
constexpr std::uint64_t kFilesFilterFocusId = widget_id("view.files.filter");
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

[[nodiscard]] Color sidebar_status_color(const Theme& th, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return th.green;
    case AgentOnlineStatus::working:
      return th.accent;
    case AgentOnlineStatus::waiting:
      return th.amber;
    case AgentOnlineStatus::idle:
      return th.muted;
  }
  return th.muted;
}

void draw_sidebar_status_dot(UiCtx& ctx,
                             float av_cx,
                             float av_cy,
                             float avatar_size,
                             CompanionId id,
                             AgentOnlineStatus status,
                             Color row_bg,
                             bool animate) {
  const float radius = avatar_size * 0.5F;
  constexpr float kDotRadius = 3.6F;
  const float dx = av_cx + radius * 0.72F;
  const float dy = av_cy + radius * 0.72F;
  const Color dot_col = sidebar_status_color(ctx.theme, status);
  if (animate && status == AgentOnlineStatus::working) {
    const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F + static_cast<float>(id) * 1.1F);
    ctx.dl.circle(dx, dy, kDotRadius + 1.5F + pulse * 1.4F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.45F)));
  }
  // 1.5px cutout ring matching exact row background so the status dot stays razor-sharp against silhouettes.
  ctx.dl.circle(dx, dy, kDotRadius + 1.5F, row_bg);
  ctx.dl.circle(dx, dy, kDotRadius, dot_col);
}

void draw_circle_chrome_button(UiCtx& ctx,
                               Rect rect,
                               IconKind icon,
                               std::function<void()> on_click,
                               std::string_view tooltip,
                               bool active) {
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;
  const float r = std::min(rect.w, rect.h) * 0.5F;

  Color fg = th.subtext;
  if (active) {
    const Color bg = pressed ? lerp_color(th.accent_soft, th.accent, 0.12F) : th.accent_soft;
    ctx.dl.rect(rect, r, bg, th.accent_line, 1.0F);
    fg = th.accent;
  } else if (hovered || pressed) {
    ctx.dl.rect(rect, r, pressed ? th.panel : th.hover);
    fg = th.text;
  }

  ctx.dl.icon(icon, rect.center_x(), rect.center_y(), 14.0F, fg);
  if (hovered && !tooltip.empty()) {
    ctx.set_tooltip(rect, std::string{tooltip});
  }
  ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
}

struct ChatPaneWidths {
  float sidebar_w{0.0F};
  float chat_w{0.0F};
  float inspector_w{0.0F};
  float max_sidebar_w{kMaxSidebarWidth};
  float max_inspector_w{kMaxInspectorWidth};
};

[[nodiscard]] ChatPaneWidths compute_chat_pane_widths(float canvas_w,
                                                      bool show_sidebar,
                                                      bool show_inspector,
                                                      float pref_sidebar_w,
                                                      float pref_inspector_w) noexcept {
  ChatPaneWidths out{};
  if (canvas_w <= 0.0F) {
    return out;
  }

  const float avail_sides = std::max(0.0F, canvas_w - kMinChatWidth);

  if (show_sidebar && show_inspector) {
    const float desired_sb = std::clamp(pref_sidebar_w, kMinSidebarWidth, kMaxSidebarWidth);
    const float desired_insp = std::clamp(pref_inspector_w, kMinInspectorWidth, kMaxInspectorWidth);

    if (avail_sides <= 0.0F) {
      out.sidebar_w = std::floor(canvas_w * 0.25F);
      out.inspector_w = std::floor(canvas_w * 0.30F);
    } else if (avail_sides < kMinSidebarWidth + kMinInspectorWidth) {
      const float ratio = kMinSidebarWidth / (kMinSidebarWidth + kMinInspectorWidth);
      out.sidebar_w = std::floor(avail_sides * ratio);
      out.inspector_w = std::floor(avail_sides - out.sidebar_w);
    } else if (desired_sb + desired_insp > avail_sides) {
      const float excess = (desired_sb + desired_insp) - avail_sides;
      const float sb_slack = std::max(0.0F, desired_sb - kMinSidebarWidth);
      const float insp_slack = std::max(0.0F, desired_insp - kMinInspectorWidth);
      const float total_slack = sb_slack + insp_slack;
      if (total_slack > 0.5F) {
        out.sidebar_w = std::round(desired_sb - excess * (sb_slack / total_slack));
        out.inspector_w = std::round(desired_insp - excess * (insp_slack / total_slack));
      } else {
        out.sidebar_w = kMinSidebarWidth;
        out.inspector_w = kMinInspectorWidth;
      }
    } else {
      out.sidebar_w = std::round(desired_sb);
      out.inspector_w = std::round(desired_insp);
    }

    out.max_sidebar_w = std::clamp(avail_sides - out.inspector_w, kMinSidebarWidth, kMaxSidebarWidth);
    out.max_inspector_w = std::clamp(avail_sides - out.sidebar_w, kMinInspectorWidth, kMaxInspectorWidth);
  } else if (show_sidebar) {
    out.max_sidebar_w = std::clamp(avail_sides, kMinSidebarWidth, kMaxSidebarWidth);
    out.sidebar_w = std::round(std::clamp(pref_sidebar_w, std::min(kMinSidebarWidth, avail_sides), out.max_sidebar_w));
  } else if (show_inspector) {
    out.max_inspector_w = std::clamp(avail_sides, kMinInspectorWidth, kMaxInspectorWidth);
    out.inspector_w =
        std::round(std::clamp(pref_inspector_w, std::min(kMinInspectorWidth, avail_sides), out.max_inspector_w));
  }

  out.chat_w = std::max(0.0F, canvas_w - out.sidebar_w - out.inspector_w);
  return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle & Configuration
// ---------------------------------------------------------------------------

DesktopApp::DesktopApp(AgentBridge& bridge, UiConfig cfg)
    : bridge_(bridge), dark_mode_(cfg.dark_mode), animate_companions_(cfg.animate_companions),
      gpu_name_(std::move(cfg.gpu_name)), view_(cfg.initial_view), inspector_visible_(cfg.inspector_visible) {
  inspector_state_.active_tab = cfg.initial_inspector_tab;
  chat_state_.inspector_open = cfg.inspector_visible;
  usage_state_.range = cfg.initial_usage_range;
  usage_state_.metric = cfg.initial_usage_metric;
  active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
}

void DesktopApp::set_view(NavView v) noexcept {
  if (view_ == v) {
    return;
  }
  view_ = v;
  active_drag_id_ = 0ULL;
  drag_started_during_press_ = false;
  if (v == NavView::chat) {
    active_focus_id_ = kChatComposerFocusId;
  } else {
    active_focus_id_ = 0ULL;
  }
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

TextEditor* DesktopApp::active_editor_ptr() noexcept {
  if (active_focus_id_ == 0ULL) {
    return nullptr;
  }
  switch (view_) {
    case NavView::chat:
      if (sidebar_visible_) {
        if (sidebar_search_open_ && active_focus_id_ == kSidebarSearchFocusId) {
          return &sidebar_search_editor_;
        }
        if (creating_channel_ && active_focus_id_ == kSidebarNewChannelFocusId) {
          return &new_channel_editor_;
        }
      }
      if (TextEditor* ed = active_editor(chat_state_, active_focus_id_)) {
        return ed;
      }
      if (inspector_visible_) {
        return active_editor(inspector_state_, active_focus_id_);
      }
      return nullptr;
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
    case NavView::settings:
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
  const AgentSnapshot snap = bridge_.snapshot();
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
    case NavView::settings:
      settings_state_.scroll.scroll_by(delta_px);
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

void DesktopApp::on_mouse_wheel(float dy) {
  pending_wheel_dy_ += dy;
}

void DesktopApp::on_modifiers_changed(bool shift_down) noexcept {
  shift_down_ = shift_down;
}

void DesktopApp::on_text_input(std::string_view utf8) {
  if (utf8.empty()) {
    return;
  }
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && view_ == NavView::chat) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->insert_text(utf8);
  }
}

void DesktopApp::on_text_editing(std::string_view composition) {
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && view_ == NavView::chat && !composition.empty()) {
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
  if (ed == nullptr && view_ == NavView::chat) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->paste(utf8);
  }
}

void DesktopApp::on_key_down(const KeyEvent& ev) {
  shift_down_ = ev.shift;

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
        case '6':
        case ',':
          set_view(NavView::settings);
          return;
        case 'b':
          if (view_ != NavView::chat) {
            set_view(NavView::chat);
            sidebar_visible_ = true;
          } else {
            sidebar_visible_ = !sidebar_visible_;
            active_drag_id_ = 0ULL;
          }
          return;
        case 'i':
          if (view_ != NavView::chat) {
            set_view(NavView::chat);
            inspector_visible_ = true;
          } else {
            inspector_visible_ = !inspector_visible_;
            active_drag_id_ = 0ULL;
          }
          chat_state_.inspector_open = inspector_visible_;
          return;
        case 'k':
          if (view_ == NavView::memory) {
            active_focus_id_ = kMemorySearchFocusId;
          } else if (view_ == NavView::files) {
            active_focus_id_ = kFilesFilterFocusId;
          } else {
            set_view(NavView::chat);
            sidebar_visible_ = true;
            sidebar_search_open_ = true;
            creating_channel_ = false;
            active_focus_id_ = kSidebarSearchFocusId;
          }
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
    if (ev.shift && ev.code == KeyCode::character) {
      if (c == 't') {
        dark_mode_ = !dark_mode_;
        show_toast(dark_mode_ ? "Dark mode" : "Light mode");
        return;
      }
      if (c == 'c') {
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
  }

  // 2. Escape: Layered dismissal of transient overlays / search / reply / active turn
  if (ev.code == KeyCode::escape) {
    if (view_ == NavView::chat) {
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
      if (inspector_visible_ && inspector_state_.creating_routine) {
        inspector_state_.creating_routine = false;
        inspector_state_.new_routine_title.clear();
        inspector_state_.new_routine_trigger.clear();
        active_focus_id_ = kChatComposerFocusId;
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
    if (bridge_.snapshot().busy) {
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

  // 4. Focused TextEditor Editing & Navigation
  TextEditor* ed = active_editor_ptr();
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
      if (active_focus_id_ == kInspectorRoutineTitleFocusId) {
        active_focus_id_ = kInspectorRoutineTriggerFocusId;
      } else if (active_focus_id_ == kInspectorRoutineTriggerFocusId) {
        active_focus_id_ = kInspectorRoutineTitleFocusId;
      } else if (!ed->is_single_line()) {
        ed->insert_text("  ");
      }
      break;
    case KeyCode::enter:
      if (active_focus_id_ == kChatComposerFocusId) {
        if (ev.shift) {
          ed->insert_newline();
        } else {
          submit_chat_composer(bridge_, chat_state_);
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
}

// ---------------------------------------------------------------------------
// Pane 1: Leftmost 52px Icon Rail (5 Orthogonal Destinations + Utilities)
// ---------------------------------------------------------------------------

void DesktopApp::render_icon_rail(UiCtx& ctx, const AgentSnapshot& snap, Rect area) {
  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.rail);

  const float usable_w = std::max(1.0F, area.w - 1.0F);

  // Top 32x32 rounded brand squircle ("O") centered cleanly inside the 48px top zone
  constexpr float kBrandSize = 32.0F;
  const Rect brand{area.x + std::round((usable_w - kBrandSize) * 0.5F),
                   area.y + (kHeaderBarHeight - kBrandSize) * 0.5F,
                   kBrandSize,
                   kBrandSize};
  const bool brand_hov = ctx.is_hovered(brand);
  ctx.dl.rect(brand, 9.0F, brand_hov ? th.accent_hover : th.accent);
  const float o_w = ctx.atlas.measure_text("O", 16.0F, FontStyle::bold);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 brand.x + (brand.w - o_w) * 0.5F,
                                 brand.y,
                                 brand.h,
                                 "O",
                                 16.0F,
                                 th.on_accent,
                                 FontStyle::bold);
  if (brand_hov) {
    ctx.set_tooltip(brand, "Orangutan");
  }
  ctx.add_hit(
      brand,
      [this, model = snap.settings.model_name, agent_count = snap.agents.size()]() {
        show_toast(std::format("Orangutan · {} · {} agents", model, agent_count));
      },
      CursorKind::pointer);

  std::uint32_t total_unread = 0U;
  for (const auto& conv : snap.conversations) {
    total_unread += conv.unread_count;
  }

  // 5 orthogonal primary navigation icons (36x36 centered, 6px gap)
  constexpr float kBtnSize = 36.0F;
  constexpr float kGapY = 6.0F;
  const float btn_x = area.x + std::round((usable_w - kBtnSize) * 0.5F);
  float y = area.y + kHeaderBarHeight + 10.0F;

  auto draw_active_indicator = [&ctx, &th, &area](Rect btn) {
    ctx.dl.rect_radii(Rect{area.x, btn.y + 8.0F, 3.0F, btn.h - 16.0F}, 0.0F, 2.0F, 2.0F, 0.0F, th.accent);
  };

  for (const RailNavSpec& spec : kPrimaryRailItems) {
    const Rect btn{btn_x, y, kBtnSize, kBtnSize};
    const bool active = is_rail_item_active(view_, spec.view);
    const bool hovered = ctx.is_hovered(btn);
    const bool pressed = hovered && ctx.mouse_down;

    if (active) {
      draw_active_indicator(btn);
      ctx.dl.rect(btn, 9.0F, pressed ? lerp_color(th.accent_soft, th.accent, 0.12F) : th.accent_soft);
    } else if (hovered || pressed) {
      ctx.dl.rect(btn, 9.0F, pressed ? th.panel : th.sidebar_hover);
    }

    const Color icon_col = active ? th.accent : (hovered ? th.text : th.subtext);
    ctx.dl.icon(spec.icon, btn.center_x(), btn.center_y(), 17.5F, icon_col);

    if (spec.view == NavView::chat && total_unread > 0U) {
      const float dot_x = btn.x + btn.w - 7.5F;
      const float dot_y = btn.y + 7.5F;
      const Color cutout = active ? th.accent_soft : (hovered ? th.sidebar_hover : th.rail);
      ctx.dl.circle(dot_x, dot_y, 4.4F, cutout);
      ctx.dl.circle(dot_x, dot_y, 3.0F, th.accent);
    }

    if (hovered) {
      ctx.set_tooltip(btn, std::string{spec.tooltip});
    }
    ctx.add_hit(btn, [this, next = spec.view]() { set_view(next); }, CursorKind::pointer);
    y += kBtnSize + kGapY;
  }

  // Bottom utility controls: theme toggle, settings, user avatar circle
  constexpr float kUserSize = 28.0F;
  const float user_y = std::max(y + 84.0F, area.y + area.h - 14.0F - kUserSize);
  const float settings_y = user_y - 10.0F - kBtnSize;
  const float theme_y = settings_y - kGapY - kBtnSize;

  if (theme_y > y + 8.0F) {
    ctx.dl.divider(area.x + 14.0F, theme_y - 10.0F, usable_w - 28.0F, th.line_soft, 1.0F);
  }

  // Theme toggle (sun in dark mode / moon in light mode)
  const Rect theme_btn{btn_x, theme_y, kBtnSize, kBtnSize};
  {
    const bool hovered = ctx.is_hovered(theme_btn);
    const bool pressed = hovered && ctx.mouse_down;
    if (hovered || pressed) {
      ctx.dl.rect(theme_btn, 9.0F, pressed ? th.panel : th.sidebar_hover);
    }
    ctx.dl.icon(dark_mode_ ? IconKind::sun : IconKind::moon,
                theme_btn.center_x(),
                theme_btn.center_y(),
                17.0F,
                hovered ? th.text : th.subtext);
    if (hovered) {
      ctx.set_tooltip(theme_btn, "Theme (Ctrl+Shift+T)");
    }
    ctx.add_hit(
        theme_btn,
        [this]() {
          dark_mode_ = !dark_mode_;
          show_toast(dark_mode_ ? "Dark theme" : "Light theme");
        },
        CursorKind::pointer);
  }

  // Settings rail icon
  const Rect settings_btn{btn_x, settings_y, kBtnSize, kBtnSize};
  {
    const bool active = (view_ == NavView::settings);
    const bool hovered = ctx.is_hovered(settings_btn);
    const bool pressed = hovered && ctx.mouse_down;
    if (active) {
      draw_active_indicator(settings_btn);
      ctx.dl.rect(settings_btn, 9.0F, pressed ? lerp_color(th.accent_soft, th.accent, 0.12F) : th.accent_soft);
    } else if (hovered || pressed) {
      ctx.dl.rect(settings_btn, 9.0F, pressed ? th.panel : th.sidebar_hover);
    }
    ctx.dl.icon(IconKind::rail_settings,
                settings_btn.center_x(),
                settings_btn.center_y(),
                17.5F,
                active ? th.accent : (hovered ? th.text : th.subtext));
    if (hovered) {
      ctx.set_tooltip(settings_btn, "Settings (Ctrl+,)");
    }
    ctx.add_hit(settings_btn, [this]() { set_view(NavView::settings); }, CursorKind::pointer);
  }

  // Clean compact user avatar circle ("H")
  const Rect user_btn{area.x + std::round((usable_w - kUserSize) * 0.5F), user_y, kUserSize, kUserSize};
  const bool user_hov = ctx.is_hovered(user_btn);
  ctx.dl.circle(user_btn.center_x(),
                user_btn.center_y(),
                kUserSize * 0.5F,
                user_hov ? th.hover : th.panel,
                th.line,
                1.0F);
  const float h_w = ctx.atlas.measure_text("H", 12.0F, FontStyle::semibold);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 user_btn.x + (user_btn.w - h_w) * 0.5F,
                                 user_btn.y,
                                 user_btn.h,
                                 "H",
                                 12.0F,
                                 th.text,
                                 FontStyle::semibold);
  if (user_hov) {
    ctx.set_tooltip(user_btn, "Settings");
  }
  ctx.add_hit(user_btn, [this]() { set_view(NavView::settings); }, CursorKind::pointer);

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
  const Color sidebar_bg = th.dark ? hex(0x11141C) : th.bg;
  ctx.dl.rect(area, 0.0F, sidebar_bg);

  // Unified 48px architectural header bar (forms one continuous beam with Chat & Inspector bars)
  const Rect header{area.x, area.y, area.w, kHeaderBarHeight};
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 header.x + 14.0F,
                                 header.y,
                                 header.h,
                                 "Chats",
                                 15.0F,
                                 th.text,
                                 FontStyle::semibold,
                                 std::max(40.0F, header.w - 88.0F),
                                 true);

  const float btn_y = header.y + (header.h - 28.0F) * 0.5F;
  const Rect plus_btn{header.x + header.w - 10.0F - 28.0F, btn_y, 28.0F, 28.0F};
  const Rect search_btn{plus_btn.x - 4.0F - 28.0F, btn_y, 28.0F, 28.0F};

  draw_circle_chrome_button(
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
      "Search (Ctrl+K)",
      sidebar_search_open_);

  draw_circle_chrome_button(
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
      creating_channel_);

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
    ctx.atlas.draw_text(ctx.dl, form.x + 10.0F, form.y + 8.0F, "New channel", 11.5F, th.subtext, FontStyle::semibold);

    const Rect input_r{form.x + 8.0F, form.y + 26.0F, std::max(24.0F, form.w - 16.0F), 30.0F};
    draw_text_box(
        ctx,
        input_r,
        new_channel_editor_,
        kSidebarNewChannelFocusId,
        "#channel-name",
        ctx.active_focus_id == kSidebarNewChannelFocusId,
        [this]() { set_focus(kSidebarNewChannelFocusId); },
        12.5F,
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
    const Color row_bg = is_selected ? th.accent_soft : (hovered ? th.hover : sidebar_bg);

    if (is_selected) {
      ctx.dl.rect(row, 8.0F, th.accent_soft, selected_border, 1.0F);
    } else if (hovered) {
      ctx.dl.rect(row, 8.0F, th.hover);
    }

    const float av_cx = row.x + 20.0F;
    const float av_cy = row.center_y();
    if (conv.kind == ConversationKind::employee_dm && conv.avatar_companion.has_value()) {
      const CompanionId cid = *conv.avatar_companion;
      const AgentOnlineStatus st = status_for_companion(snap, cid);
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            28.0F,
                            cid,
                            mood_for_status(st),
                            animate_companions_,
                            sidebar_pet_bounces_[companion_slot(cid)],
                            false);
      draw_sidebar_status_dot(ctx, av_cx, av_cy, 28.0F, cid, st, row_bg, animate_companions_);
    } else if (conv.kind == ConversationKind::pinned && conv.avatar_companion.has_value()) {
      const CompanionId cid = *conv.avatar_companion;
      draw_avatar_companion(ctx, av_cx, av_cy, 28.0F, cid, CompanionMood::idle, animate_companions_, 0.0F, false);
    } else {
      draw_avatar_channel(ctx, av_cx, av_cy, 28.0F, is_selected);
    }

    const float tx = row.x + 41.0F;
    const float right_edge = row.x + row.w - 8.0F;
    const float avail_w = std::max(24.0F, right_edge - tx);

    const std::string_view display_title = compact_sidebar_title(conv);
    const FontStyle title_style = is_selected ? FontStyle::semibold : FontStyle::medium;
    const FontMetrics title_fm = ctx.atlas.metrics(13.0F, title_style);
    const float line1_baseline = row.y + 6.0F + title_fm.baseline_offset_for_center(18.0F);

    float time_w = 0.0F;
    if (!conv.time_label.empty()) {
      time_w = ctx.atlas.measure_text(conv.time_label, 10.5F, FontStyle::regular);
      if (time_w + 34.0F < avail_w) {
        ctx.atlas.draw_text_baseline(ctx.dl,
                                     right_edge - time_w,
                                     line1_baseline,
                                     conv.time_label,
                                     10.5F,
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
                                 13.0F,
                                 is_selected ? th.selected_text : th.text,
                                 title_style,
                                 title_max_w,
                                 true);

    float unread_w = 0.0F;
    if (conv.unread_count > 0U) {
      unread_w = draw_unread_pill(ctx, right_edge, row.y + 35.0F, static_cast<int>(conv.unread_count));
    }
    const std::string_view preview = compact_sidebar_preview(conv, display_title);
    const float preview_max_w = std::max(20.0F, avail_w - (unread_w > 0.0F ? unread_w + 10.0F : 0.0F));
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tx,
                                   row.y + 26.0F,
                                   18.0F,
                                   preview,
                                   11.5F,
                                   th.muted,
                                   FontStyle::regular,
                                   preview_max_w,
                                   true);

    ctx.add_hit(
        row,
        [this, cid = conv.id, avatar = conv.avatar_companion, kind = conv.kind]() {
          bridge_.select_conversation(cid);
          bridge_.mark_conversation_read(cid);
          if (kind == ConversationKind::employee_dm && avatar.has_value()) {
            sidebar_pet_bounces_[companion_slot(*avatar)] = 0.75F;
          }
          if (active_focus_id_ != kSidebarSearchFocusId) {
            active_focus_id_ = kChatComposerFocusId;
          }
        },
        CursorKind::pointer);
  };

  if (pinned.empty() && employees.empty() && channels.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 list_vp.x + 16.0F,
                                 y + 12.0F,
                                 std::max(40.0F, list_vp.w - 32.0F),
                                 filter_q.empty() ? "No conversations yet" : "No matching chats",
                                 12.5F,
                                 th.muted);
    y += 40.0F;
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
  const Theme& th = ctx.theme;

  // Compute clamped pane layout & process draggable splitters BEFORE drawing for zero-lag reflow.
  ChatPaneWidths w =
      compute_chat_pane_widths(canvas.w, sidebar_visible_, inspector_visible_, sidebar_width_, inspector_width_);

  float sb_div_x = std::round(canvas.x + w.sidebar_w);
  Rect sb_gutter{sb_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
  bool sb_dragging = sidebar_visible_ && (ctx.active_drag_id == kSidebarSplitterId);
  bool sb_hovered = sidebar_visible_ && ctx.is_hovered(sb_gutter);

  if (sidebar_visible_) {
    if (pending_double_click_ && sb_hovered) {
      sidebar_width_ = kSidebarWidth;
      ctx.active_drag_id = 0ULL;
      sb_dragging = false;
      w = compute_chat_pane_widths(canvas.w, sidebar_visible_, inspector_visible_, sidebar_width_, inspector_width_);
      sb_div_x = std::round(canvas.x + w.sidebar_w);
      sb_gutter = Rect{sb_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
    } else if (sb_dragging) {
      if (ctx.mouse_down) {
        const float min_sb = std::min(kMinSidebarWidth, w.max_sidebar_w);
        sidebar_width_ = std::clamp(ctx.mouse_x - canvas.x, min_sb, w.max_sidebar_w);
        w = compute_chat_pane_widths(canvas.w, sidebar_visible_, inspector_visible_, sidebar_width_, inspector_width_);
        sb_div_x = std::round(canvas.x + w.sidebar_w);
        sb_gutter = Rect{sb_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
        ctx.desired_cursor = CursorKind::ew_resize;
      } else {
        ctx.active_drag_id = 0ULL;
        sb_dragging = false;
      }
    } else if (ctx.mouse_pressed && sb_hovered && ctx.active_drag_id == 0ULL) {
      ctx.active_drag_id = kSidebarSplitterId;
      sb_dragging = true;
      ctx.desired_cursor = CursorKind::ew_resize;
    }
  } else if (ctx.active_drag_id == kSidebarSplitterId) {
    ctx.active_drag_id = 0ULL;
  }

  float insp_div_x = std::round(canvas.x + canvas.w - w.inspector_w);
  Rect insp_gutter{insp_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
  bool insp_dragging = inspector_visible_ && (ctx.active_drag_id == kInspectorSplitterId);
  bool insp_hovered = inspector_visible_ && ctx.is_hovered(insp_gutter);

  if (inspector_visible_) {
    if (pending_double_click_ && insp_hovered) {
      inspector_width_ = kInspectorWidth;
      ctx.active_drag_id = 0ULL;
      insp_dragging = false;
      w = compute_chat_pane_widths(canvas.w, sidebar_visible_, inspector_visible_, sidebar_width_, inspector_width_);
      insp_div_x = std::round(canvas.x + canvas.w - w.inspector_w);
      insp_gutter = Rect{insp_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
    } else if (insp_dragging) {
      if (ctx.mouse_down) {
        const float min_insp = std::min(kMinInspectorWidth, w.max_inspector_w);
        inspector_width_ = std::clamp((canvas.x + canvas.w) - ctx.mouse_x, min_insp, w.max_inspector_w);
        w = compute_chat_pane_widths(canvas.w, sidebar_visible_, inspector_visible_, sidebar_width_, inspector_width_);
        insp_div_x = std::round(canvas.x + canvas.w - w.inspector_w);
        insp_gutter = Rect{insp_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
        ctx.desired_cursor = CursorKind::ew_resize;
      } else {
        ctx.active_drag_id = 0ULL;
        insp_dragging = false;
      }
    } else if (ctx.mouse_pressed && insp_hovered && ctx.active_drag_id == 0ULL) {
      ctx.active_drag_id = kInspectorSplitterId;
      insp_dragging = true;
      ctx.desired_cursor = CursorKind::ew_resize;
    }
  } else if (ctx.active_drag_id == kInspectorSplitterId) {
    ctx.active_drag_id = 0ULL;
  }

  // Recompute final pixel-aligned rects after any drag update
  sb_div_x = std::round(canvas.x + w.sidebar_w);
  insp_div_x = std::round(canvas.x + canvas.w - w.inspector_w);
  const float chat_x = sidebar_visible_ ? (sb_div_x + 1.0F) : canvas.x;
  const float chat_right = inspector_visible_ ? insp_div_x : (canvas.x + canvas.w);
  const Rect sidebar_rect{canvas.x, canvas.y, std::max(0.0F, sb_div_x - canvas.x), canvas.h};
  const Rect chat_rect{chat_x, canvas.y, std::max(0.0F, chat_right - chat_x), canvas.h};
  const Rect inspector_rect{insp_div_x, canvas.y, std::max(0.0F, (canvas.x + canvas.w) - insp_div_x), canvas.h};

  // Render Pane 2 (Chats Sidebar)
  if (sidebar_visible_ && sidebar_rect.w > 0.0F) {
    render_chat_sidebar(ctx, snap, sidebar_rect);
  }

  // Render Pane 3 (Main Conversation Stream)
  chat_state_.inspector_open = inspector_visible_;
  if (chat_rect.w > 0.0F) {
    ChatCallbacks chat_cbs{
        .on_toggle_inspector =
            [this]() {
              inspector_visible_ = !inspector_visible_;
              chat_state_.inspector_open = inspector_visible_;
              active_drag_id_ = 0ULL;
            },
        .on_open_agent =
            [this](CompanionId cid) {
              bridge_.select_agent_dm(cid);
              active_focus_id_ = kChatComposerFocusId;
            },
        .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
        .inspector_open = inspector_visible_,
        .animate_companions = animate_companions_,
    };
    render_chat_view(ctx, bridge_, snap, chat_rect, chat_state_, md_cache_, chat_cbs);
  }

  // Render Pane 4 (Right Context Inspector)
  if (inspector_visible_ && inspector_rect.w > 0.0F) {
    InspectorCallbacks insp_cbs{
        .on_close =
            [this]() {
              inspector_visible_ = false;
              chat_state_.inspector_open = false;
              active_drag_id_ = 0ULL;
            },
        .on_select_agent_dm =
            [this](CompanionId cid) {
              bridge_.select_agent_dm(cid);
              active_focus_id_ = kChatComposerFocusId;
            },
        .on_open_routines_view = [this]() { set_view(NavView::routines); },
        .on_open_file =
            [this](const std::string& rel_path) {
              files_state_.selected_path = rel_path;
              files_state_.cached_path.clear();
              files_state_.preview_scroll.scroll_to(0.0F, true);
              set_view(NavView::files);
            },
        .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
        .animate_companions = animate_companions_,
    };
    render_inspector_view(ctx, bridge_, snap, inspector_rect, inspector_state_, md_cache_, insp_cbs);
  }

  // Draw crisp 1px hairlines (or 2px indigo highlight on hover/drag) & register 6px ew_resize gutters
  if (sidebar_visible_ && sidebar_rect.w > 0.0F) {
    sb_gutter = Rect{sb_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
    if (sb_hovered || sb_dragging) {
      ctx.dl.rect(Rect{sb_div_x - 1.0F, canvas.y, 2.0F, canvas.h}, 1.0F, th.accent);
    } else {
      ctx.dl.vdivider(sb_div_x, canvas.y, canvas.h, th.line, 1.0F);
    }
    ctx.add_hit(sb_gutter, {}, CursorKind::ew_resize);
  }

  if (inspector_visible_ && inspector_rect.w > 0.0F) {
    insp_gutter = Rect{insp_div_x - 3.0F, canvas.y, 6.0F, canvas.h};
    if (insp_hovered || insp_dragging) {
      ctx.dl.rect(Rect{insp_div_x - 1.0F, canvas.y, 2.0F, canvas.h}, 1.0F, th.accent);
    }
    ctx.add_hit(insp_gutter, {}, CursorKind::ew_resize);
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

  constexpr float kPadX = 20.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       header.x + kPadX,
                                                       header.y,
                                                       header.h,
                                                       "Tasks",
                                                       15.0F,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Threads", "Routines"};
  constexpr float kSegW = 158.0F;
  const float seg_x = header.x + kPadX + title_w + 16.0F;
  if (seg_x + kSegW + 110.0F < header.x + header.w) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, kSegW, kCtrlH},
        kModeLabels,
        on_routines ? 1 : 0,
        [this](int idx) { set_view(idx == 0 ? NavView::tasks : NavView::routines); },
        12.0F);
  }

  const bool creating = on_routines ? routines_state_.creating_routine : tasks_state_.creating_task;
  constexpr float kBtnW = 78.0F;
  const Rect new_btn{header.x + header.w - kPadX - kBtnW, ctrl_y, kBtnW, kCtrlH};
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

  const float count_w = ctx.atlas.measure_text(count_text, 12.0F, FontStyle::regular);
  const float count_left_min = seg_x + kSegW + 16.0F;
  if (new_btn.x - 14.0F - count_w > count_left_min) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   new_btn.x - 14.0F - count_w,
                                   header.y,
                                   header.h,
                                   count_text,
                                   12.0F,
                                   th.muted,
                                   FontStyle::regular);
  }

  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line, 1.0F);

  const Rect body{canvas.x, canvas.y + kHeaderBarHeight, canvas.w, std::max(0.0F, canvas.h - kHeaderBarHeight)};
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
}

void DesktopApp::render_files_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect canvas) {
  if (canvas.w <= 40.0F || canvas.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_memory = (view_ == NavView::memory);

  const Rect header{canvas.x, canvas.y, canvas.w, kHeaderBarHeight};
  ctx.dl.rect(header, 0.0F, th.bg);

  constexpr float kPadX = 20.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       header.x + kPadX,
                                                       header.y,
                                                       header.h,
                                                       "Files",
                                                       15.0F,
                                                       th.text,
                                                       FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Workspace", "Memory"};
  constexpr float kSegW = 172.0F;
  const float seg_x = header.x + kPadX + title_w + 16.0F;
  if (seg_x + kSegW + 120.0F < header.x + header.w) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, kSegW, kCtrlH},
        kModeLabels,
        on_memory ? 1 : 0,
        [this](int idx) { set_view(idx == 0 ? NavView::files : NavView::memory); },
        12.0F);
  }

  const float meta_left_min = seg_x + kSegW + 16.0F;
  if (on_memory) {
    const bool creating = memory_state_.creating_note;
    constexpr float kBtnW = 102.0F;
    const Rect new_btn{header.x + header.w - kPadX - kBtnW, ctrl_y, kBtnW, kCtrlH};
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
    const float count_w = ctx.atlas.measure_text(count_text, 12.0F, FontStyle::regular);
    if (new_btn.x - 14.0F - count_w > meta_left_min) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     new_btn.x - 14.0F - count_w,
                                     header.y,
                                     header.h,
                                     count_text,
                                     12.0F,
                                     th.muted,
                                     FontStyle::regular);
    }
  } else {
    constexpr float kBtnW = 88.0F;
    const Rect refresh_btn{header.x + header.w - kPadX - kBtnW, ctrl_y, kBtnW, kCtrlH};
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

    const std::string repo = workspace_basename(snap.workspace_path);
    const float avail_meta_w = std::max(0.0F, refresh_btn.x - 14.0F - meta_left_min);
    if (avail_meta_w > 48.0F) {
      const float repo_w = std::min(avail_meta_w, ctx.atlas.measure_text(repo, 12.0F, FontStyle::mono));
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     refresh_btn.x - 14.0F - repo_w,
                                     header.y,
                                     header.h,
                                     repo,
                                     12.0F,
                                     th.muted,
                                     FontStyle::mono,
                                     avail_meta_w,
                                     true);
    }
  }

  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line, 1.0F);

  const Rect body{canvas.x, canvas.y + kHeaderBarHeight, canvas.w, std::max(0.0F, canvas.h - kHeaderBarHeight)};
  if (on_memory) {
    render_memory_view(ctx, bridge_, snap, body, memory_state_, md_cache_, [this](std::uint64_t fid) {
      set_focus(fid);
    });
  } else {
    render_files_view(ctx, bridge_, snap, body, files_state_, md_cache_, [this](std::uint64_t fid) { set_focus(fid); });
  }
}

// ---------------------------------------------------------------------------
// Top-Level Frame Rendering
// ---------------------------------------------------------------------------

void DesktopApp::render(DrawList& dl, FontAtlas& atlas, float logical_w, float logical_h, float dpr) {
  atlas.begin_frame();
  dl.clear(logical_w, logical_h, dpr);
  dl.set_dark_surface(dark_mode_);
  dl.set_cursor(mouse_x_, mouse_y_);

  const Theme& th = theme();
  const AgentSnapshot snap = bridge_.snapshot();

  UiCtx ctx{
      .dl = dl,
      .atlas = atlas,
      .theme = th,
      .logical_w = logical_w,
      .logical_h = logical_h,
      .dpr = dpr,
      .time_sec = time_sec_,
      .dt_sec = dt_sec_,
      .mouse_x = mouse_x_,
      .mouse_y = mouse_y_,
      .mouse_down = mouse_down_,
      .mouse_pressed = pending_mouse_pressed_,
      .mouse_released = pending_mouse_released_,
      .shift_down = shift_down_,
      .wheel_dy = pending_wheel_dy_,
      .active_focus_id = active_focus_id_,
      .active_drag_id = active_drag_id_,
      .drag_anchor_y = drag_anchor_y_,
      .drag_initial_scroll = drag_initial_scroll_,
      .desired_cursor = CursorKind::arrow,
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

  // Pane 1: Leftmost 52px Icon Rail
  const Rect rail_rect{0.0F, 0.0F, std::min(kShellRailWidth, logical_w), logical_h};
  render_icon_rail(ctx, snap, rail_rect);

  // Remaining Canvas right of the 52px Icon Rail
  const Rect canvas{rail_rect.w, 0.0F, std::max(0.0F, logical_w - rail_rect.w), logical_h};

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
          [this](std::uint64_t fid) { set_focus(fid); });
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
    case NavView::settings: {
      SettingsCallbacks settings_cbs{
          .on_set_dark_mode = [this](bool dark) { dark_mode_ = dark; },
          .on_set_animate = [this](bool anim) { animate_companions_ = anim; },
          .on_set_inspector_visible =
              [this](bool visible) {
                inspector_visible_ = visible;
                chat_state_.inspector_open = visible;
              },
          .dark_mode = dark_mode_,
          .animate_companions = animate_companions_,
          .inspector_visible = inspector_visible_,
          .gpu_name = gpu_name_,
      };
      render_settings_view(ctx, bridge_, snap, canvas, settings_state_, settings_cbs);
      break;
    }
  }

  // Persist focus, drag & cursor state computed during the frame
  active_focus_id_ = ctx.active_focus_id;
  active_drag_id_ = ctx.active_drag_id;
  drag_anchor_y_ = ctx.drag_anchor_y;
  drag_initial_scroll_ = ctx.drag_initial_scroll;
  desired_cursor_ = ctx.desired_cursor;

  if (active_drag_id_ != 0ULL) {
    drag_started_during_press_ = true;
  }

  // Dispatch buffered scroll wheel to the topmost clipped scroll region
  if (std::abs(pending_wheel_dy_) > 1e-4F) {
    ctx.dispatch_wheel(mouse_x_, mouse_y_, pending_wheel_dy_, 48.0F);
    pending_wheel_dy_ = 0.0F;
  }

  // Dispatch click on mouse release only when the gesture was not consumed by a drag
  if (pending_mouse_released_) {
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
}

}  // namespace orangutan::vkui
