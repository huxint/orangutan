#include "view_workspace.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

constexpr float kHeaderHeight = 70.0F;
constexpr float kToolbarHeight = 50.0F;

// Globally unique widget IDs across workspace views.
constexpr std::uint64_t kMemScrollId = widget_id("view.memory.scroll");
constexpr std::uint64_t kMemSearchEditorId = widget_id("view.memory.search");
constexpr std::uint64_t kMemTitleEditorId = widget_id("view.memory.new_title");
constexpr std::uint64_t kMemBodyEditorId = widget_id("view.memory.new_body");

constexpr std::uint64_t kRoutinesScrollId = widget_id("view.routines.scroll");
constexpr std::uint64_t kRoutineTitleEditorId = widget_id("view.routines.new_title");
constexpr std::uint64_t kRoutineTriggerEditorId = widget_id("view.routines.new_trigger");
constexpr std::uint64_t kReminderTitleEditorId = widget_id("view.routines.reminder_title");

constexpr std::uint64_t kFilesTreeScrollId = widget_id("view.files.tree_scroll");
constexpr std::uint64_t kFilesPreviewScrollId = widget_id("view.files.preview_scroll");
constexpr std::uint64_t kFilesFilterEditorId = widget_id("view.files.filter");
constexpr std::uint64_t kFilesSplitterId = widget_id("view.files.splitter");

constexpr std::uint64_t kSettingsScrollId = widget_id("view.settings.scroll");

[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char c : sv) {
    out.push_back(ascii_lower(c));
  }
  return out;
}

[[nodiscard]] bool contains_icase(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) {
    return true;
  }
  return to_lower_ascii(haystack).contains(to_lower_ascii(needle));
}

[[nodiscard]] std::string trim_copy(std::string_view sv) {
  std::size_t start = 0U;
  while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\n' || sv[start] == '\r')) {
    ++start;
  }
  std::size_t end = sv.size();
  while (end > start && (sv[end - 1U] == ' ' || sv[end - 1U] == '\t' || sv[end - 1U] == '\n' || sv[end - 1U] == '\r')) {
    --end;
  }
  return std::string{sv.substr(start, end - start)};
}

[[nodiscard]] std::int64_t current_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

[[nodiscard]] std::string format_due_label(std::int64_t due_at_ms, bool completed) {
  if (completed) {
    return "Completed";
  }
  if (due_at_ms <= 0) {
    return "Scheduled";
  }
  const std::int64_t diff_ms = due_at_ms - current_epoch_ms();
  if (diff_ms <= 0) {
    return "Overdue";
  }
  constexpr std::int64_t kMinMs = 60LL * 1000LL;
  constexpr std::int64_t kHourMs = 60LL * kMinMs;
  constexpr std::int64_t kDayMs = 24LL * kHourMs;
  if (diff_ms < kHourMs) {
    return std::format("In {}m", std::max<std::int64_t>(1LL, diff_ms / kMinMs));
  }
  if (diff_ms < kDayMs) {
    return std::format("In {}h", std::max<std::int64_t>(1LL, diff_ms / kHourMs));
  }
  return std::format("In {}d", std::max<std::int64_t>(1LL, (diff_ms + kDayMs / 2LL) / kDayMs));
}

[[nodiscard]] IconKind routine_icon(RoutineIconKind kind) noexcept {
  switch (kind) {
    case RoutineIconKind::git_branch:
      return IconKind::git_branch;
    case RoutineIconKind::clock:
      return IconKind::clock;
    case RoutineIconKind::calendar:
      return IconKind::calendar;
    case RoutineIconKind::sparkles:
      return IconKind::sparkles;
    case RoutineIconKind::terminal:
      return IconKind::terminal;
  }
  return IconKind::git_branch;
}

[[nodiscard]] std::string format_file_size(std::uint64_t bytes) {
  if (bytes < 1024U) {
    return std::format("{} B", bytes);
  }
  const double kb = static_cast<double>(bytes) / 1024.0;
  if (kb < 1024.0) {
    return kb >= 100.0 ? std::format("{:.0f} KB", kb) : std::format("{:.1f} KB", kb);
  }
  return std::format("{:.1f} MB", kb / 1024.0);
}

struct FileLangInfo {
  std::string_view tag;
  std::string_view label;
  bool is_markdown{false};
};

[[nodiscard]] FileLangInfo detect_file_language(std::string_view rel_path) {
  const std::size_t dot = rel_path.rfind('.');
  const std::size_t slash = rel_path.rfind('/');
  if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
    return {"text", "Text", false};
  }
  const std::string ext = to_lower_ascii(rel_path.substr(dot + 1U));
  if (ext == "md" || ext == "markdown") {
    return {"md", "Markdown", true};
  }
  if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "hpp" || ext == "hh" || ext == "hxx" || ext == "h" ||
      ext == "c") {
    return {"cpp", "C++", false};
  }
  if (ext == "lua") {
    return {"lua", "Lua", false};
  }
  if (ext == "json") {
    return {"json", "JSON", false};
  }
  if (ext == "py") {
    return {"python", "Python", false};
  }
  if (ext == "sh" || ext == "bash" || ext == "zsh") {
    return {"bash", "Shell", false};
  }
  if (ext == "yml" || ext == "yaml") {
    return {"yaml", "YAML", false};
  }
  if (ext == "toml") {
    return {"toml", "TOML", false};
  }
  if (ext == "vert" || ext == "frag" || ext == "glsl" || ext == "comp") {
    return {"glsl", "GLSL", false};
  }
  if (ext == "rs") {
    return {"rust", "Rust", false};
  }
  if (ext == "ts" || ext == "tsx") {
    return {"ts", "TypeScript", false};
  }
  if (ext == "js" || ext == "jsx") {
    return {"js", "JavaScript", false};
  }
  if (ext == "sql") {
    return {"sql", "SQL", false};
  }
  return {"text", "Text", false};
}

[[nodiscard]] Color syntax_color_for(const SyntaxPalette& pal, md::TokenKind kind) noexcept {
  switch (kind) {
    case md::TokenKind::plain:
      return pal.plain;
    case md::TokenKind::keyword:
      return pal.keyword;
    case md::TokenKind::type:
      return pal.type;
    case md::TokenKind::string:
      return pal.string;
    case md::TokenKind::number:
      return pal.number;
    case md::TokenKind::comment:
      return pal.comment;
    case md::TokenKind::function:
      return pal.function;
    case md::TokenKind::operator_tok:
      return pal.operator_tok;
    case md::TokenKind::preprocessor:
      return pal.preprocessor;
  }
  return pal.plain;
}

[[nodiscard]] std::string expand_tabs(std::string_view sv) {
  if (!sv.contains('\t')) {
    return std::string{sv};
  }
  std::string out;
  out.reserve(sv.size() + 8U);
  for (const char c : sv) {
    if (c == '\t') {
      out.append("  ");
    } else {
      out.push_back(c);
    }
  }
  return out;
}

[[nodiscard]] int effort_to_index(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return 0;
    case ReasoningEffort::medium:
      return 1;
    case ReasoningEffort::high:
      return 2;
    case ReasoningEffort::xhigh:
      return 3;
  }
  return 2;
}

[[nodiscard]] ReasoningEffort index_to_effort(int idx) noexcept {
  switch (idx) {
    case 0:
      return ReasoningEffort::low;
    case 1:
      return ReasoningEffort::medium;
    case 3:
      return ReasoningEffort::xhigh;
    default:
      return ReasoningEffort::high;
  }
}

[[nodiscard]] int budget_to_index(std::uint64_t tokens) noexcept {
  if (tokens <= 150'000U) {
    return 0;
  }
  if (tokens <= 350'000U) {
    return 1;
  }
  if (tokens <= 700'000U) {
    return 2;
  }
  return 3;
}

[[nodiscard]] std::uint64_t index_to_budget(int idx) noexcept {
  switch (idx) {
    case 0:
      return 128'000U;
    case 1:
      return 256'000U;
    case 2:
      return 512'000U;
    default:
      return 1'000'000U;
  }
}

[[nodiscard]] int policy_to_index(std::string_view policy) noexcept {
  if (policy == "allow") {
    return 1;
  }
  if (policy == "deny") {
    return 2;
  }
  return 0;
}

[[nodiscard]] std::string index_to_policy(int idx) {
  switch (idx) {
    case 1:
      return "allow";
    case 2:
      return "deny";
    default:
      return "ask";
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Memory & Handbook View (flat hairline-divided list, zero shadows)
// ---------------------------------------------------------------------------

TextEditor* active_editor(MemoryViewState& state, std::uint64_t focus_id) {
  if (focus_id == kMemSearchEditorId) {
    return &state.search_editor;
  }
  if (state.creating_note) {
    if (focus_id == kMemTitleEditorId) {
      return &state.title_editor;
    }
    if (focus_id == kMemBodyEditorId) {
      return &state.body_editor;
    }
  }
  return nullptr;
}

void render_memory_view(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        Rect area,
                        MemoryViewState& state,
                        md::MarkdownCache& md_cache,
                        std::function<void(std::uint64_t)> on_set_focus) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.bg);

  // Pinned Header
  const Rect header_rect{area.x, area.y, area.w, kHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float pad_x = std::clamp(area.w * 0.03F, 20.0F, 32.0F);
  constexpr float kNewBtnW = 108.0F;
  constexpr float kNewBtnH = 32.0F;
  const float title_max_w = std::max(80.0F, area.w - pad_x * 2.0F - kNewBtnW - 16.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 13.0F,
                               title_max_w,
                               "Memory & Handbook",
                               21.0F,
                               th.text,
                               FontStyle::bold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 42.0F,
                               title_max_w,
                               "Long-term SQLite FTS5 personal preferences and shared team conventions.",
                               12.8F,
                               th.muted,
                               FontStyle::regular);

  draw_button(
      ctx,
      Rect{area.x + area.w - pad_x - kNewBtnW, area.y + (kHeaderHeight - kNewBtnH) * 0.5F, kNewBtnW, kNewBtnH},
      state.creating_note ? "Close" : "New note",
      state.creating_note ? ButtonVariant::secondary : ButtonVariant::primary,
      [&state, on_set_focus]() {
        state.creating_note = !state.creating_note;
        if (state.creating_note) {
          state.title_editor.clear();
          state.body_editor.clear();
          state.scroll.scroll_to(0.0F, false);
          if (on_set_focus) {
            on_set_focus(kMemTitleEditorId);
          }
        }
      },
      state.creating_note ? IconKind::close : IconKind::plus);

  ctx.dl.divider(area.x, area.y + kHeaderHeight - 1.0F, area.w, th.line, 1.0F);

  const float outer_margin_x = std::clamp(area.w * 0.035F, 18.0F, 40.0F);
  const float content_w = std::min(900.0F, std::max(260.0F, area.w - outer_margin_x * 2.0F - 10.0F));
  const float content_x = area.x + (area.w - content_w) * 0.5F;

  // Filter & Search Toolbar (aligned vertically to the notes list column below)
  const Rect bar_rect{area.x, area.y + kHeaderHeight, area.w, kToolbarHeight};
  ctx.dl.rect(bar_rect, 0.0F, th.surface);

  constexpr std::array<std::string_view, 3> kScopeFilters{"All", "Personal", "Shared"};
  const float seg_w = std::min(220.0F, content_w * 0.42F);
  const float search_w = std::max(120.0F, content_w - seg_w - 14.0F);
  const float ctrl_y = bar_rect.y + (kToolbarHeight - 32.0F) * 0.5F;

  draw_search_input(ctx,
                    Rect{content_x, ctrl_y, search_w, 32.0F},
                    state.search_editor,
                    kMemSearchEditorId,
                    "Search memory notes...",
                    ctx.active_focus_id == kMemSearchEditorId,
                    [on_set_focus]() {
                      if (on_set_focus) {
                        on_set_focus(kMemSearchEditorId);
                      }
                    });

  draw_segmented_control(
      ctx,
      Rect{content_x + content_w - seg_w, ctrl_y + 1.0F, seg_w, 30.0F},
      kScopeFilters,
      std::clamp(state.scope_filter, 0, 2),
      [&state](int idx) { state.scope_filter = idx; },
      12.2F);

  ctx.dl.divider(area.x, bar_rect.y + kToolbarHeight - 1.0F, area.w, th.line, 1.0F);

  // Scrollable Notes Body
  const float body_top = area.y + kHeaderHeight + kToolbarHeight;
  const Rect viewport{area.x, body_top, area.w, std::max(0.0F, area.h - (kHeaderHeight + kToolbarHeight))};
  if (viewport.h <= 8.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);

  ctx.push_clip(viewport);

  float cursor_y = viewport.y + 16.0F - state.scroll.scroll_y;
  const float start_y = cursor_y;

  // Flat "New note" editor panel (zero shadow)
  if (state.creating_note) {
    constexpr float kPad = 16.0F;
    constexpr float kBodyH = 96.0F;
    const float form_h = kPad + 28.0F + 10.0F + 34.0F + 10.0F + kBodyH + 12.0F + 32.0F + kPad;
    const Rect form_box{content_x, cursor_y, content_w, form_h};
    ctx.dl.rect(form_box, 8.0F, th.panel.with_alpha(th.dark ? 0.65F : 0.72F), th.accent_line, 1.0F);

    const float fx = form_box.x + kPad;
    const float fw = std::max(100.0F, form_box.w - kPad * 2.0F);
    float fy = form_box.y + kPad;

    ctx.atlas.draw_text(ctx.dl, fx, fy + 2.0F, "New memory note", 14.2F, th.text, FontStyle::semibold);
    constexpr std::array<std::string_view, 2> kNewScopes{"Personal", "Shared"};
    draw_segmented_control(
        ctx,
        Rect{fx + fw - 160.0F, fy - 2.0F, 160.0F, 28.0F},
        kNewScopes,
        std::clamp(state.new_scope_idx, 0, 1),
        [&state](int idx) { state.new_scope_idx = idx; },
        11.8F);
    fy += 36.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, 34.0F},
        state.title_editor,
        kMemTitleEditorId,
        "Note title (e.g. Architecture invariant or workflow preference)",
        ctx.active_focus_id == kMemTitleEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kMemTitleEditorId);
          }
        },
        13.0F);
    fy += 44.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, kBodyH},
        state.body_editor,
        kMemBodyEditorId,
        "Write Markdown content (supports **bold**, `code`, lists, and links)...",
        ctx.active_focus_id == kMemBodyEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kMemBodyEditorId);
          }
        },
        12.8F);
    fy += kBodyH + 12.0F;

    const bool can_save = !trim_copy(state.title_editor.text()).empty();
    draw_button(
        ctx,
        Rect{fx + fw - 108.0F, fy, 108.0F, 32.0F},
        "Save note",
        ButtonVariant::primary,
        [&bridge, &state, toast_fn = ctx.on_show_toast]() {
          const std::string title = trim_copy(state.title_editor.text());
          const std::string body = trim_copy(state.body_editor.text());
          if (title.empty()) {
            return;
          }
          const std::string scope = (state.new_scope_idx == 1) ? "shared" : "personal";
          bridge.add_memory_note(title, body, scope);
          state.title_editor.clear();
          state.body_editor.clear();
          state.creating_note = false;
          if (toast_fn) {
            toast_fn("Memory note saved");
          }
        },
        IconKind::check,
        can_save);
    draw_button(ctx, Rect{fx + fw - 196.0F, fy, 78.0F, 32.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
      state.creating_note = false;
    });

    cursor_y += form_h + 14.0F;
  }

  // Filter matching notes
  const std::string_view query = state.search_editor.text();
  std::vector<const MemoryNoteView*> matched;
  matched.reserve(snap.notes.size());
  for (const auto& note : snap.notes) {
    if (state.scope_filter == 1 && note.scope != "personal") {
      continue;
    }
    if (state.scope_filter == 2 && note.scope != "shared") {
      continue;
    }
    if (!query.empty() && !contains_icase(note.title, query) && !contains_icase(note.body, query)) {
      continue;
    }
    matched.push_back(&note);
  }

  if (matched.empty()) {
    const Rect empty_box{content_x, cursor_y, content_w, 96.0F};
    ctx.dl.rect(empty_box, 8.0F, th.surface, th.line, 1.0F);
    draw_avatar_companion(ctx,
                          empty_box.x + 36.0F,
                          empty_box.center_y(),
                          34.0F,
                          CompanionId::moss,
                          CompanionMood::idle,
                          true);
    const std::string_view msg = snap.notes.empty()
                                     ? "No memory notes saved yet. Click \"New note\" to capture preferences."
                                     : "No memory notes match the current search or scope filter.";
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_box.x + 68.0F,
                                   empty_box.y,
                                   empty_box.h,
                                   msg,
                                   13.0F,
                                   th.muted,
                                   FontStyle::regular,
                                   std::max(40.0F, empty_box.w - 86.0F),
                                   true);
    cursor_y += empty_box.h + 20.0F;
  } else {
    // Single flat 1px hairline-bordered container with compact hairline-divided note rows.
    md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
    md_style.soft_break_as_newline = false;
    constexpr float kRowPadX = 18.0F;
    constexpr float kRowPadY = 14.0F;
    const float body_w = std::max(80.0F, content_w - kRowPadX * 2.0F);

    std::vector<float> row_heights;
    row_heights.reserve(matched.size());
    float list_total_h = 0.0F;
    for (const MemoryNoteView* np : matched) {
      const float md_h =
          np->body.empty() ? 18.0F : md::measure_markdown(ctx.atlas, md_cache, np->body, md_style, body_w);
      const float rh = kRowPadY + 26.0F + 6.0F + md_h + kRowPadY;
      row_heights.push_back(rh);
      list_total_h += rh;
    }

    const Rect list_box{content_x, cursor_y, content_w, list_total_h};
    ctx.dl.rect(list_box, 8.0F, th.surface, th.line, 1.0F);

    float row_y = list_box.y;
    for (std::size_t i = 0U; i < matched.size(); ++i) {
      const MemoryNoteView& note = *matched[i];
      const float rh = row_heights[i];
      if (i > 0U) {
        ctx.dl.divider(list_box.x + kRowPadX, row_y, body_w, th.line_soft, 1.0F);
      }

      const float nx = list_box.x + kRowPadX;
      float ny = row_y + kRowPadY;

      const bool is_shared = (note.scope == "shared");
      const float scope_w = draw_badge(ctx,
                                       nx,
                                       ny + 2.0F,
                                       is_shared ? "Shared" : "Personal",
                                       is_shared ? th.accent_soft : th.green_soft,
                                       is_shared ? th.accent : th.green,
                                       10.5F);

      constexpr float kActionsW = 58.0F;
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     nx + scope_w + 10.0F,
                                     ny,
                                     24.0F,
                                     note.title,
                                     14.2F,
                                     th.text,
                                     FontStyle::semibold,
                                     std::max(40.0F, body_w - scope_w - kActionsW - 16.0F),
                                     true);

      const std::string copy_payload = note.body.empty() ? note.title : std::format("{}\n\n{}", note.title, note.body);
      draw_icon_button(
          ctx,
          Rect{list_box.x + list_box.w - kRowPadX - 54.0F, ny, 24.0F, 24.0F},
          IconKind::copy,
          [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, copy_payload]() {
            if (copy_fn) {
              copy_fn(copy_payload);
            }
            if (toast_fn) {
              toast_fn("Copied note to clipboard");
            }
          },
          "Copy note",
          false,
          13.5F);

      draw_icon_button(
          ctx,
          Rect{list_box.x + list_box.w - kRowPadX - 24.0F, ny, 24.0F, 24.0F},
          IconKind::trash,
          [&bridge, id = note.id, scope = note.scope, toast_fn = ctx.on_show_toast]() {
            bridge.delete_memory_note(id, scope);
            if (toast_fn) {
              toast_fn("Memory note deleted");
            }
          },
          "Delete note",
          false,
          13.5F);

      ny += 30.0F;
      if (note.body.empty()) {
        ctx.atlas.draw_text(ctx.dl, nx, ny, "No body text", 12.2F, th.muted, FontStyle::italic);
      } else {
        md::render_markdown(ctx, md_cache, note.body, md_style, nx, ny, body_w);
      }

      row_y += rh;
    }

    cursor_y += list_total_h + 24.0F;
  }

  ctx.pop_clip();

  state.scroll.set_bounds(cursor_y - start_y + 16.0F, viewport.h);
  ctx.register_scroll_region(viewport, &state.scroll);
  draw_scrollbar(ctx, viewport, state.scroll, kMemScrollId);
}

// ---------------------------------------------------------------------------
// 2. Routines & Scheduled Reminders View (Cumora Screenshot 4 flat hairline lists)
// ---------------------------------------------------------------------------

TextEditor* active_editor(RoutinesViewState& state, std::uint64_t focus_id) {
  if (focus_id == kReminderTitleEditorId) {
    return &state.reminder_title;
  }
  if (state.creating_routine) {
    if (focus_id == kRoutineTitleEditorId) {
      return &state.routine_title;
    }
    if (focus_id == kRoutineTriggerEditorId) {
      return &state.routine_trigger;
    }
  }
  return nullptr;
}

void render_routines_view(UiCtx& ctx,
                          AgentBridge& bridge,
                          const AgentSnapshot& snap,
                          Rect area,
                          RoutinesViewState& state,
                          std::function<void(std::uint64_t)> on_set_focus) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.bg);

  // Pinned Header
  const Rect header_rect{area.x, area.y, area.w, kHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float pad_x = std::clamp(area.w * 0.03F, 20.0F, 32.0F);
  constexpr float kNewBtnW = 118.0F;
  constexpr float kNewBtnH = 32.0F;
  const float title_max_w = std::max(80.0F, area.w - pad_x * 2.0F - kNewBtnW - 16.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 13.0F,
                               title_max_w,
                               "Routines & Schedule",
                               21.0F,
                               th.text,
                               FontStyle::bold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 42.0F,
                               title_max_w,
                               "Automated pull-request triggers, recurring sweeps, and SQLite reminders.",
                               12.8F,
                               th.muted,
                               FontStyle::regular);

  draw_button(
      ctx,
      Rect{area.x + area.w - pad_x - kNewBtnW, area.y + (kHeaderHeight - kNewBtnH) * 0.5F, kNewBtnW, kNewBtnH},
      state.creating_routine ? "Close" : "New trigger",
      state.creating_routine ? ButtonVariant::secondary : ButtonVariant::primary,
      [&state, on_set_focus]() {
        state.creating_routine = !state.creating_routine;
        if (state.creating_routine) {
          state.routine_title.clear();
          state.routine_trigger.clear();
          state.scroll.scroll_to(0.0F, false);
          if (on_set_focus) {
            on_set_focus(kRoutineTitleEditorId);
          }
        }
      },
      state.creating_routine ? IconKind::close : IconKind::plus);

  ctx.dl.divider(area.x, area.y + kHeaderHeight - 1.0F, area.w, th.line, 1.0F);

  const Rect viewport{area.x, area.y + kHeaderHeight, area.w, std::max(0.0F, area.h - kHeaderHeight)};
  if (viewport.h <= 8.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);

  const float outer_margin_x = std::clamp(area.w * 0.03F, 18.0F, 36.0F);
  const float content_w = std::min(1100.0F, std::max(260.0F, viewport.w - outer_margin_x * 2.0F - 10.0F));
  const float content_x = viewport.x + (viewport.w - content_w) * 0.5F;

  const bool two_col = content_w >= 720.0F;
  constexpr float kColGap = 20.0F;
  const float left_w = two_col ? (content_w - kColGap) * 0.56F : content_w;
  const float right_w = two_col ? (content_w - kColGap) - left_w : content_w;
  const float left_x = content_x;
  const float right_x = two_col ? (content_x + left_w + kColGap) : content_x;

  ctx.push_clip(viewport);

  const float origin_y = viewport.y + 18.0F - state.scroll.scroll_y;
  float left_y = origin_y;

  // -------------------------------------------------------------------------
  // Left Column: Automation Routines (flat hairline-divided list)
  // -------------------------------------------------------------------------
  const auto active_routines =
      static_cast<std::size_t>(std::ranges::count_if(snap.routines, [](const RoutineView& r) { return r.enabled; }));
  const float left_title_w =
      ctx.atlas.draw_text(ctx.dl, left_x, left_y + 2.0F, "Automation Routines", 14.5F, th.text, FontStyle::semibold);
  draw_badge(ctx,
             left_x + left_title_w + 8.0F,
             left_y + 1.0F,
             std::format("{} active", active_routines),
             th.accent_soft,
             th.accent,
             10.5F);
  left_y += 28.0F;

  if (state.creating_routine) {
    constexpr float kFormH = 180.0F;
    const Rect form_box{left_x, left_y, left_w, kFormH};
    ctx.dl.rect(form_box, 8.0F, th.panel.with_alpha(th.dark ? 0.65F : 0.72F), th.accent_line, 1.0F);

    const float fx = form_box.x + 14.0F;
    const float fw = std::max(80.0F, form_box.w - 28.0F);
    float fy = form_box.y + 14.0F;

    ctx.atlas.draw_text(ctx.dl, fx, fy, "Create automation trigger", 13.5F, th.text, FontStyle::semibold);
    fy += 24.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, 34.0F},
        state.routine_title,
        kRoutineTitleEditorId,
        "Routine title (e.g. Main merge -> Build & validate)",
        ctx.active_focus_id == kRoutineTitleEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kRoutineTitleEditorId);
          }
        },
        12.8F);
    fy += 42.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, 34.0F},
        state.routine_trigger,
        kRoutineTriggerEditorId,
        "Trigger condition (e.g. When a pull request merges · orangutan/core)",
        ctx.active_focus_id == kRoutineTriggerEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kRoutineTriggerEditorId);
          }
        },
        12.8F);
    fy += 44.0F;

    const bool can_add = !trim_copy(state.routine_title.text()).empty();
    draw_button(
        ctx,
        Rect{fx + fw - 116.0F, fy, 116.0F, 30.0F},
        "Add trigger",
        ButtonVariant::primary,
        [&bridge, &state, toast_fn = ctx.on_show_toast]() {
          const std::string title = trim_copy(state.routine_title.text());
          if (title.empty()) {
            return;
          }
          std::string trig = trim_copy(state.routine_trigger.text());
          if (trig.empty()) {
            trig = "Manual or scheduled trigger";
          }
          bridge.add_routine(title, trig, "Custom", RoutineIconKind::git_branch);
          state.routine_title.clear();
          state.routine_trigger.clear();
          state.creating_routine = false;
          if (toast_fn) {
            toast_fn("Automation routine added");
          }
        },
        IconKind::plus,
        can_add);
    draw_button(ctx, Rect{fx + fw - 198.0F, fy, 74.0F, 30.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
      state.creating_routine = false;
    });

    left_y += kFormH + 12.0F;
  }

  if (snap.routines.empty()) {
    const Rect empty_box{left_x, left_y, left_w, 72.0F};
    ctx.dl.rect(empty_box, 8.0F, th.surface, th.line, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_box.x + 16.0F,
                                   empty_box.y,
                                   empty_box.h,
                                   "No automation routines configured yet.",
                                   12.8F,
                                   th.muted);
    left_y += 82.0F;
  } else {
    constexpr float kRowPadX = 14.0F;
    constexpr float kRowPadY = 12.0F;
    constexpr float kRightCtrlW = 78.0F;
    const float text_w = std::max(80.0F, left_w - kRowPadX * 2.0F - 36.0F - kRightCtrlW);

    std::vector<float> row_heights;
    row_heights.reserve(snap.routines.size());
    float total_h = 0.0F;
    for (const RoutineView& r : snap.routines) {
      const auto title_m = ctx.atlas.measure_wrapped(r.title, 13.2F, text_w, FontStyle::semibold);
      const auto trig_m = ctx.atlas.measure_wrapped(r.trigger_desc, 11.8F, text_w, FontStyle::regular);
      const float rh = std::max(64.0F, kRowPadY * 2.0F + title_m.height + 3.0F + trig_m.height + 18.0F);
      row_heights.push_back(rh);
      total_h += rh;
    }

    const Rect list_box{left_x, left_y, left_w, total_h};
    ctx.dl.rect(list_box, 8.0F, th.surface, th.line, 1.0F);

    float ry = list_box.y;
    for (std::size_t i = 0U; i < snap.routines.size(); ++i) {
      const RoutineView& r = snap.routines[i];
      const float rh = row_heights[i];
      if (i > 0U) {
        ctx.dl.divider(list_box.x + kRowPadX, ry, list_box.w - kRowPadX * 2.0F, th.line_soft, 1.0F);
      }

      const Rect row_rect{list_box.x, ry, list_box.w, rh};
      ctx.dl.icon(routine_icon(r.icon_kind),
                  row_rect.x + kRowPadX + 10.0F,
                  row_rect.center_y(),
                  15.5F,
                  r.enabled ? th.accent : th.muted);

      const float tx = row_rect.x + kRowPadX + 32.0F;
      float ty = row_rect.y + kRowPadY;
      const auto title_m = ctx.atlas.draw_wrapped(ctx.dl, tx, ty, r.title, 13.2F, th.text, text_w, FontStyle::semibold);
      ty += title_m.height + 2.0F;
      const auto trig_m =
          ctx.atlas.draw_wrapped(ctx.dl, tx, ty, r.trigger_desc, 11.8F, th.subtext, text_w, FontStyle::regular);
      ty += trig_m.height + 4.0F;

      std::string meta_txt = r.schedule_label;
      if (!r.last_run_label.empty()) {
        if (!meta_txt.empty()) {
          meta_txt.append(" · ");
        }
        meta_txt.append(std::format("Last run {}", r.last_run_label));
      }
      if (!meta_txt.empty()) {
        ctx.atlas.draw_text_ellipsis(ctx.dl, tx, ty, text_w, meta_txt, 10.8F, th.muted);
      }

      // Indigo pill toggle switch + compact delete icon
      const float switch_cx = row_rect.x + row_rect.w - kRowPadX - 48.0F;
      const float switch_cy = row_rect.center_y();
      draw_toggle_row_switch(ctx,
                             switch_cx,
                             switch_cy,
                             r.enabled,
                             [&bridge, id = r.id, title = r.title, toast_fn = ctx.on_show_toast](bool next) {
                               bridge.toggle_routine(id, next);
                               if (toast_fn) {
                                 toast_fn(std::format("{} {}", next ? "Enabled" : "Paused", title));
                               }
                             });

      draw_icon_button(
          ctx,
          Rect{row_rect.x + row_rect.w - kRowPadX - 22.0F, switch_cy - 12.0F, 24.0F, 24.0F},
          IconKind::trash,
          [&bridge, id = r.id, toast_fn = ctx.on_show_toast]() {
            bridge.delete_routine(id);
            if (toast_fn) {
              toast_fn("Routine deleted");
            }
          },
          "Delete routine",
          false,
          13.0F);

      ry += rh;
    }

    left_y += total_h + 10.0F;
  }

  if (!state.creating_routine) {
    draw_button(
        ctx,
        Rect{left_x, left_y, left_w, 34.0F},
        "New trigger",
        ButtonVariant::secondary,
        [&state, on_set_focus]() {
          state.creating_routine = true;
          state.routine_title.clear();
          state.routine_trigger.clear();
          if (on_set_focus) {
            on_set_focus(kRoutineTitleEditorId);
          }
        },
        IconKind::plus);
    left_y += 42.0F;
  }

  // -------------------------------------------------------------------------
  // Right Column: Scheduled Reminders (SQLite-persisted flat hairline list)
  // -------------------------------------------------------------------------
  float right_y = two_col ? origin_y : (left_y + 18.0F);

  const auto pending_reminders = static_cast<std::size_t>(
      std::ranges::count_if(snap.reminders, [](const ReminderView& rem) { return !rem.completed; }));
  const float right_title_w =
      ctx.atlas.draw_text(ctx.dl, right_x, right_y + 2.0F, "Scheduled Reminders", 14.5F, th.text, FontStyle::semibold);
  draw_badge(ctx,
             right_x + right_title_w + 8.0F,
             right_y + 1.0F,
             std::format("{} open", pending_reminders),
             th.green_soft,
             th.green,
             10.5F);
  right_y += 28.0F;

  // Compact flat quick-add bar
  constexpr float kAddBoxH = 100.0F;
  const Rect add_box{right_x, right_y, right_w, kAddBoxH};
  ctx.dl.rect(add_box, 8.0F, th.surface, th.line, 1.0F);

  const float rx = add_box.x + 12.0F;
  const float rw = std::max(80.0F, add_box.w - 24.0F);
  float ry = add_box.y + 12.0F;

  draw_text_box(
      ctx,
      Rect{rx, ry, rw, 34.0F},
      state.reminder_title,
      kReminderTitleEditorId,
      "Remind me to...",
      ctx.active_focus_id == kReminderTitleEditorId,
      [on_set_focus]() {
        if (on_set_focus) {
          on_set_focus(kReminderTitleEditorId);
        }
      },
      12.8F);
  ry += 42.0F;

  constexpr std::array<std::string_view, 3> kDelayLabels{"+30m", "+2h", "Tomorrow"};
  constexpr float kAddBtnW = 74.0F;
  const float delay_w = std::max(120.0F, rw - kAddBtnW - 8.0F);
  draw_segmented_control(
      ctx,
      Rect{rx, ry, delay_w, 30.0F},
      kDelayLabels,
      std::clamp(state.reminder_delay_idx, 0, 2),
      [&state](int idx) { state.reminder_delay_idx = idx; },
      11.8F);

  const bool can_add_rem = !trim_copy(state.reminder_title.text()).empty();
  draw_button(
      ctx,
      Rect{rx + rw - kAddBtnW, ry, kAddBtnW, 30.0F},
      "Add",
      ButtonVariant::primary,
      [&bridge, &state, toast_fn = ctx.on_show_toast]() {
        const std::string title = trim_copy(state.reminder_title.text());
        if (title.empty()) {
          return;
        }
        std::int64_t offset_ms = 30LL * 60LL * 1000LL;
        if (state.reminder_delay_idx == 1) {
          offset_ms = 2LL * 60LL * 60LL * 1000LL;
        } else if (state.reminder_delay_idx == 2) {
          offset_ms = 24LL * 60LL * 60LL * 1000LL;
        }
        bridge.add_reminder(title, current_epoch_ms() + offset_ms);
        state.reminder_title.clear();
        if (toast_fn) {
          toast_fn("Reminder scheduled");
        }
      },
      IconKind::plus,
      can_add_rem);

  right_y += kAddBoxH + 10.0F;

  if (snap.reminders.empty()) {
    const Rect empty_rem{right_x, right_y, right_w, 72.0F};
    ctx.dl.rect(empty_rem, 8.0F, th.surface, th.line, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_rem.x + 16.0F,
                                   empty_rem.y,
                                   empty_rem.h,
                                   "No scheduled reminders. Add one above.",
                                   12.8F,
                                   th.muted);
    right_y += 82.0F;
  } else {
    constexpr float kRemRowH = 48.0F;
    const float list_h = static_cast<float>(snap.reminders.size()) * kRemRowH;
    const Rect list_box{right_x, right_y, right_w, list_h};
    ctx.dl.rect(list_box, 8.0F, th.surface, th.line, 1.0F);

    float item_y = list_box.y;
    for (std::size_t i = 0U; i < snap.reminders.size(); ++i) {
      const ReminderView& rem = snap.reminders[i];
      if (i > 0U) {
        ctx.dl.divider(list_box.x + 12.0F, item_y, list_box.w - 24.0F, th.line_soft, 1.0F);
      }
      const Rect row_rect{list_box.x + 4.0F, item_y + 2.0F, list_box.w - 8.0F, kRemRowH - 4.0F};
      const bool row_hov = ctx.is_hovered(row_rect);
      if (row_hov) {
        ctx.dl.rect(row_rect, 6.0F, th.hover.with_alpha(0.60F));
      }

      const Rect cb_rect{row_rect.x + 10.0F, row_rect.center_y() - 8.5F, 17.0F, 17.0F};
      if (rem.completed) {
        ctx.dl.rect(cb_rect, 4.5F, th.accent);
        ctx.dl.icon(IconKind::check, cb_rect.center_x(), cb_rect.center_y(), 10.5F, th.on_accent);
      } else {
        ctx.dl.rect(cb_rect, 4.5F, th.surface, row_hov ? th.accent : th.line_strong, 1.3F);
      }
      ctx.add_hit(
          Rect{row_rect.x, row_rect.y, std::max(40.0F, row_rect.w - 32.0F), row_rect.h},
          [&bridge, id = rem.id, next = !rem.completed]() { bridge.toggle_reminder(id, next); },
          CursorKind::pointer);

      const float text_x = cb_rect.x + cb_rect.w + 10.0F;
      const float text_max_w = std::max(40.0F, row_rect.w - (text_x - row_rect.x) - 32.0F);
      const float drawn_tw = ctx.atlas.draw_text_ellipsis(ctx.dl,
                                                          text_x,
                                                          row_rect.y + 5.0F,
                                                          text_max_w,
                                                          rem.title,
                                                          12.8F,
                                                          rem.completed ? th.muted : th.text,
                                                          rem.completed ? FontStyle::regular : FontStyle::medium);
      if (rem.completed) {
        ctx.dl.divider(text_x, row_rect.y + 13.5F, std::min(drawn_tw, text_max_w), th.muted, 1.0F);
      }

      const std::string due = format_due_label(rem.due_at_ms, rem.completed);
      const Color due_col = (due == "Overdue") ? th.red : th.muted;
      ctx.atlas.draw_text(ctx.dl, text_x, row_rect.y + 24.0F, due, 10.8F, due_col, FontStyle::regular);

      draw_icon_button(
          ctx,
          Rect{row_rect.x + row_rect.w - 28.0F, row_rect.center_y() - 12.0F, 24.0F, 24.0F},
          IconKind::trash,
          [&bridge, id = rem.id, toast_fn = ctx.on_show_toast]() {
            bridge.delete_reminder(id);
            if (toast_fn) {
              toast_fn("Reminder removed");
            }
          },
          "Delete reminder",
          false,
          13.0F);

      item_y += kRemRowH;
    }

    right_y += list_h + 14.0F;
  }

  const float end_y = std::max(left_y, right_y) + 24.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(end_y - origin_y + 18.0F, viewport.h);
  ctx.register_scroll_region(viewport, &state.scroll);
  draw_scrollbar(ctx, viewport, state.scroll, kRoutinesScrollId);
}

// ---------------------------------------------------------------------------
// 3. Workspace Files Explorer & Live Preview (with draggable vertical splitter)
// ---------------------------------------------------------------------------

TextEditor* active_editor(FilesViewState& state, std::uint64_t focus_id) {
  if (focus_id == kFilesFilterEditorId) {
    return &state.filter_editor;
  }
  return nullptr;
}

void render_files_view(UiCtx& ctx,
                       AgentBridge& bridge,
                       const AgentSnapshot& snap,
                       Rect area,
                       FilesViewState& state,
                       md::MarkdownCache& md_cache,
                       std::function<void(std::uint64_t)> on_set_focus) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.bg);

  // Auto-select root README.md first, then nested README.md, else first readable file.
  if (state.selected_path.empty() && !snap.workspace_files.empty()) {
    std::string nested_readme;
    std::string fallback;
    for (const auto& entry : snap.workspace_files) {
      if (entry.is_dir) {
        continue;
      }
      if (to_lower_ascii(entry.rel_path) == "readme.md") {
        state.selected_path = entry.rel_path;
        break;
      }
      if (nested_readme.empty() && to_lower_ascii(entry.name) == "readme.md") {
        nested_readme = entry.rel_path;
      }
      if (fallback.empty()) {
        fallback = entry.rel_path;
      }
    }
    if (state.selected_path.empty()) {
      state.selected_path = !nested_readme.empty() ? std::move(nested_readme) : std::move(fallback);
    }
  }

  // Reload & syntax-tokenize preview cache only when selected_path changes.
  const FileLangInfo lang = detect_file_language(state.selected_path);
  if (!state.selected_path.empty() && state.cached_path != state.selected_path) {
    state.cached_content = bridge.read_workspace_file(state.selected_path);
    state.cached_path = state.selected_path;
    state.cached_truncated = state.cached_content.contains("[truncated at 32 KB");
    if (!lang.is_markdown) {
      state.cached_code_lines = md::tokenize_code(state.cached_content, lang.tag);
    } else {
      state.cached_code_lines.clear();
    }
    state.preview_scroll.scroll_to(0.0F, true);
  }

  // Pinned Header Strip
  constexpr float kFilesHeaderH = 64.0F;
  const Rect header_rect{area.x, area.y, area.w, kFilesHeaderH};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float pad_x = std::clamp(area.w * 0.025F, 18.0F, 28.0F);
  constexpr float kRefreshW = 94.0F;
  const float title_max_w = std::max(80.0F, area.w - pad_x * 2.0F - kRefreshW - 16.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 12.0F,
                               title_max_w,
                               "Workspace Files",
                               20.0F,
                               th.text,
                               FontStyle::bold);
  const std::string_view ws_sub =
      snap.workspace_path.empty() ? std::string_view{"Bounded read-only workspace explorer"} : snap.workspace_path;
  ctx.atlas.draw_text_ellipsis(ctx.dl, area.x + pad_x, area.y + 38.0F, title_max_w, ws_sub, 12.2F, th.muted);

  draw_button(
      ctx,
      Rect{area.x + area.w - pad_x - kRefreshW, area.y + (kFilesHeaderH - 32.0F) * 0.5F, kRefreshW, 32.0F},
      "Refresh",
      ButtonVariant::secondary,
      [&bridge, &state, toast_fn = ctx.on_show_toast]() {
        bridge.refresh_workspace_files();
        state.cached_path.clear();
        if (toast_fn) {
          toast_fn("Workspace files refreshed");
        }
      },
      IconKind::refresh);

  ctx.dl.divider(area.x, area.y + kFilesHeaderH - 1.0F, area.w, th.line, 1.0F);

  // Split 2-Pane Body with Smooth Draggable Vertical Splitter
  const float split_y = area.y + kFilesHeaderH;
  const float split_h = std::max(0.0F, area.h - kFilesHeaderH);
  if (split_h <= 16.0F) {
    return;
  }

  const float min_tree = std::min(190.0F, area.w * 0.35F);
  const float max_tree = std::max(min_tree, std::min(460.0F, area.w - 240.0F));
  float cur_tree_w = std::clamp(state.tree_width, min_tree, max_tree);
  float splitter_x = std::round(area.x + cur_tree_w);
  Rect gutter{splitter_x - 3.0F, split_y, 6.0F, split_h};

  bool splitter_dragging = (ctx.active_drag_id == kFilesSplitterId);
  bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      cur_tree_w = std::clamp(ctx.mouse_x - area.x, min_tree, max_tree);
      state.tree_width = cur_tree_w;
      splitter_x = std::round(area.x + cur_tree_w);
      gutter = Rect{splitter_x - 3.0F, split_y, 6.0F, split_h};
      ctx.desired_cursor = CursorKind::ew_resize;
    } else {
      ctx.active_drag_id = 0ULL;
      splitter_dragging = false;
    }
  } else if (ctx.mouse_pressed && splitter_hovered && ctx.active_drag_id == 0ULL) {
    ctx.active_drag_id = kFilesSplitterId;
    splitter_dragging = true;
    ctx.desired_cursor = CursorKind::ew_resize;
  }

  const Rect tree_pane{area.x, split_y, std::max(40.0F, cur_tree_w), split_h};
  const Rect preview_pane{splitter_x + 1.0F, split_y, std::max(0.0F, area.x + area.w - (splitter_x + 1.0F)), split_h};

  // -------------------------------------------------------------------------
  // Left Pane: File Filter & Workspace File Tree
  // -------------------------------------------------------------------------
  ctx.dl.rect(tree_pane, 0.0F, th.sidebar);

  constexpr float kFilterBoxPad = 10.0F;
  const Rect filter_box{tree_pane.x + kFilterBoxPad,
                        tree_pane.y + kFilterBoxPad,
                        std::max(40.0F, tree_pane.w - kFilterBoxPad * 2.0F - 3.0F),
                        32.0F};
  draw_search_input(ctx,
                    filter_box,
                    state.filter_editor,
                    kFilesFilterEditorId,
                    "Filter files...",
                    ctx.active_focus_id == kFilesFilterEditorId,
                    [on_set_focus]() {
                      if (on_set_focus) {
                        on_set_focus(kFilesFilterEditorId);
                      }
                    });

  const float tree_list_y = filter_box.y + filter_box.h + 10.0F;
  ctx.dl.divider(tree_pane.x, tree_list_y - 1.0F, tree_pane.w, th.line_soft, 1.0F);

  const Rect tree_vp{tree_pane.x,
                     tree_list_y,
                     std::max(20.0F, tree_pane.w - 3.0F),
                     std::max(0.0F, tree_pane.y + tree_pane.h - tree_list_y)};
  state.tree_scroll.step(ctx.dt_sec);
  ctx.push_clip(tree_vp);

  const std::string_view filter_q = state.filter_editor.text();
  const bool filtering = !filter_q.empty();

  std::vector<const WorkspaceFileEntry*> visible_entries;
  visible_entries.reserve(snap.workspace_files.size());
  for (const auto& entry : snap.workspace_files) {
    if (filtering) {
      if (entry.is_dir) {
        continue;
      }
      if (!contains_icase(entry.rel_path, filter_q)) {
        continue;
      }
    }
    visible_entries.push_back(&entry);
  }

  constexpr float kRowH = 28.0F;
  float ty = tree_vp.y + 6.0F - state.tree_scroll.scroll_y;
  const float tree_start_y = ty;

  if (visible_entries.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 tree_vp.x + 14.0F,
                                 ty + 8.0F,
                                 std::max(40.0F, tree_vp.w - 28.0F),
                                 snap.workspace_files.empty() ? "Workspace is empty" : "No matching files",
                                 12.5F,
                                 th.muted);
    ty += 34.0F;
  } else {
    for (const WorkspaceFileEntry* ep : visible_entries) {
      const WorkspaceFileEntry& entry = *ep;
      if (ty + kRowH >= tree_vp.y - 4.0F && ty <= tree_vp.y + tree_vp.h + 4.0F) {
        const Rect row_r{tree_vp.x + 6.0F, ty, std::max(20.0F, tree_vp.w - 16.0F), kRowH - 2.0F};
        const bool selected = (!entry.is_dir && entry.rel_path == state.selected_path);
        const bool hovered = !entry.is_dir && ctx.is_hovered(row_r);

        if (selected) {
          ctx.dl.rect(row_r, 6.0F, th.selected);
        } else if (hovered) {
          ctx.dl.rect(row_r, 6.0F, th.sidebar_hover);
        }

        const float indent = filtering ? 0.0F : std::min(static_cast<float>(entry.depth) * 14.0F, 56.0F);
        const float ix = row_r.x + 10.0F + indent;
        const bool is_md = to_lower_ascii(entry.extension) == ".md" || to_lower_ascii(entry.extension) == "md";
        const IconKind ik = entry.is_dir ? IconKind::folder : (is_md ? IconKind::book : IconKind::file_code);
        const Color icon_col = entry.is_dir ? th.amber : (selected ? th.accent : th.muted);
        ctx.dl.icon(ik, ix + 6.0F, row_r.center_y(), 13.0F, icon_col);

        std::string size_str;
        float size_w = 0.0F;
        if (!entry.is_dir) {
          size_str = format_file_size(entry.size_bytes);
          size_w = ctx.atlas.measure_text(size_str, 10.4F, FontStyle::regular) + 8.0F;
        }

        const std::string_view label = filtering ? std::string_view{entry.rel_path} : std::string_view{entry.name};
        const Color text_col = selected ? th.selected_text : (entry.is_dir ? th.subtext : th.text);
        const FontStyle style = (selected || entry.is_dir) ? FontStyle::medium : FontStyle::regular;

        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       ix + 18.0F,
                                       row_r.y,
                                       row_r.h,
                                       label,
                                       12.2F,
                                       text_col,
                                       style,
                                       std::max(24.0F, row_r.x + row_r.w - (ix + 18.0F) - size_w - 6.0F),
                                       true);

        if (!entry.is_dir) {
          ctx.atlas
              .draw_text_centered_y(ctx.dl, row_r.x + row_r.w - size_w, row_r.y, row_r.h, size_str, 10.4F, th.muted);
          ctx.add_hit(
              row_r,
              [&state, path = entry.rel_path]() {
                if (state.selected_path != path) {
                  state.selected_path = path;
                  state.preview_scroll.scroll_to(0.0F, true);
                }
              },
              CursorKind::pointer);
        }
      }
      ty += kRowH;
    }
  }

  ty += 12.0F;
  ctx.pop_clip();

  state.tree_scroll.set_bounds(ty - tree_start_y + 6.0F, tree_vp.h);
  ctx.register_scroll_region(tree_vp, &state.tree_scroll);
  draw_scrollbar(ctx, tree_vp, state.tree_scroll, kFilesTreeScrollId);

  // -------------------------------------------------------------------------
  // Right Pane: Live File Preview Header + Markdown / Syntax Code Viewer
  // -------------------------------------------------------------------------
  if (preview_pane.w > 40.0F) {
    if (state.selected_path.empty()) {
      ctx.dl.icon(IconKind::file_code, preview_pane.center_x(), preview_pane.center_y() - 18.0F, 28.0F, th.muted);
      const std::string_view hint = "Select a file from the workspace tree to preview";
      const float hw = ctx.atlas.measure_text(hint, 13.0F, FontStyle::regular);
      ctx.atlas.draw_text(ctx.dl,
                          preview_pane.center_x() - hw * 0.5F,
                          preview_pane.center_y() + 10.0F,
                          hint,
                          13.0F,
                          th.muted);
    } else {
      constexpr float kPreviewHeaderH = 44.0F;
      const Rect phead{preview_pane.x, preview_pane.y, preview_pane.w, kPreviewHeaderH};
      ctx.dl.rect(phead, 0.0F, th.surface);

      constexpr float kCopyBtnW = 78.0F;
      const float lang_badge_w = ctx.atlas.measure_text(lang.label, 10.8F, FontStyle::medium) + 16.0F;
      const float trunc_badge_w = state.cached_truncated ? 112.0F : 0.0F;
      const float right_reserve = kCopyBtnW + lang_badge_w + trunc_badge_w + 30.0F;

      ctx.dl.icon(lang.is_markdown ? IconKind::book : IconKind::file_code,
                  phead.x + 20.0F,
                  phead.center_y(),
                  14.5F,
                  th.accent);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     phead.x + 34.0F,
                                     phead.y,
                                     phead.h,
                                     state.selected_path,
                                     13.0F,
                                     th.text,
                                     FontStyle::semibold,
                                     std::max(40.0F, phead.w - 34.0F - right_reserve),
                                     true);

      float right_x = phead.x + phead.w - 14.0F;
      draw_button(
          ctx,
          Rect{right_x - kCopyBtnW, phead.y + (kPreviewHeaderH - 28.0F) * 0.5F, kCopyBtnW, 28.0F},
          "Copy",
          ButtonVariant::secondary,
          [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, content = state.cached_content]() {
            if (copy_fn) {
              copy_fn(content);
            }
            if (toast_fn) {
              toast_fn("Copied file contents");
            }
          },
          IconKind::copy);
      right_x -= kCopyBtnW + 8.0F;

      draw_badge(ctx, right_x - lang_badge_w, phead.center_y() - 9.5F, lang.label, th.accent_soft, th.accent, 10.8F);
      right_x -= lang_badge_w + 8.0F;

      if (state.cached_truncated && phead.w > 460.0F) {
        draw_badge(ctx, right_x - 104.0F, phead.center_y() - 9.5F, "Truncated 32 KB", th.amber_soft, th.amber, 10.2F);
      }

      ctx.dl.divider(phead.x, phead.y + kPreviewHeaderH - 1.0F, phead.w, th.line, 1.0F);

      const Rect pvp{preview_pane.x,
                     phead.y + kPreviewHeaderH,
                     preview_pane.w,
                     std::max(0.0F, preview_pane.h - kPreviewHeaderH)};
      state.preview_scroll.step(ctx.dt_sec);
      ctx.push_clip(pvp);

      float content_h = 0.0F;

      if (state.cached_content.empty()) {
        ctx.atlas.draw_text(ctx.dl, pvp.x + 24.0F, pvp.y + 20.0F, "(Empty file)", 13.0F, th.muted, FontStyle::italic);
        content_h = 56.0F;
      } else if (lang.is_markdown) {
        const float md_pad = std::clamp(pvp.w * 0.04F, 20.0F, 34.0F);
        const float md_w = std::min(840.0F, std::max(120.0F, pvp.w - md_pad * 2.0F - 12.0F));
        const float md_x = pvp.x + md_pad;
        const float md_y = pvp.y + 18.0F - state.preview_scroll.scroll_y;
        md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
        md_style.soft_break_as_newline = false;
        const float rendered_h = md::render_markdown(ctx, md_cache, state.cached_content, md_style, md_x, md_y, md_w);
        content_h = rendered_h + 44.0F;
      } else {
        constexpr float kCodeFontSize = 12.4F;
        constexpr float kLineH = 19.5F;
        constexpr float kPadTop = 12.0F;
        constexpr float kPadBottom = 24.0F;
        constexpr float kGutterW = 52.0F;

        ctx.dl.rect(pvp, 0.0F, th.code_bg);
        ctx.dl.rect(Rect{pvp.x, pvp.y, kGutterW, pvp.h}, 0.0F, th.code_header);
        ctx.dl.vdivider(pvp.x + kGutterW, pvp.y, pvp.h, th.code_border, 1.0F);

        const std::size_t line_count = state.cached_code_lines.size();
        content_h = kPadTop + static_cast<float>(line_count) * kLineH + kPadBottom;

        const float scroll_y = state.preview_scroll.scroll_y;
        const std::size_t first_line =
            scroll_y > kPadTop ? static_cast<std::size_t>((scroll_y - kPadTop) / kLineH) : 0U;
        const std::size_t max_visible = static_cast<std::size_t>(std::ceil(pvp.h / kLineH)) + 2U;
        const std::size_t end_line = std::min(line_count, first_line + max_visible);

        const Rect code_clip{pvp.x + kGutterW + 1.0F, pvp.y, std::max(10.0F, pvp.w - kGutterW - 14.0F), pvp.h};

        for (std::size_t li = first_line; li < end_line; ++li) {
          const float line_y = pvp.y + kPadTop + static_cast<float>(li) * kLineH - scroll_y;
          const std::string line_num = std::to_string(li + 1U);
          const float num_w = ctx.atlas.measure_text(line_num, 10.8F, FontStyle::mono);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         pvp.x + kGutterW - 10.0F - num_w,
                                         line_y,
                                         kLineH,
                                         line_num,
                                         10.8F,
                                         th.muted,
                                         FontStyle::mono);
        }

        ctx.push_clip(code_clip);
        const float code_origin_x = pvp.x + kGutterW + 12.0F;
        const float code_max_x = code_clip.x + code_clip.w;
        for (std::size_t li = first_line; li < end_line; ++li) {
          const float line_y = pvp.y + kPadTop + static_cast<float>(li) * kLineH - scroll_y;
          float tx = code_origin_x;
          for (const md::CodeToken& tok : state.cached_code_lines[li].tokens) {
            if (tok.text.empty() || tx >= code_max_x) {
              continue;
            }
            const std::string clean = expand_tabs(tok.text);
            const Color col = syntax_color_for(th.syntax, tok.kind);
            tx +=
                ctx.atlas.draw_text_centered_y(ctx.dl, tx, line_y, kLineH, clean, kCodeFontSize, col, FontStyle::mono);
          }
        }
        ctx.pop_clip();
      }

      ctx.pop_clip();

      state.preview_scroll.set_bounds(content_h, pvp.h);
      ctx.register_scroll_region(pvp, &state.preview_scroll);
      draw_scrollbar(ctx, pvp, state.preview_scroll, kFilesPreviewScrollId);
    }
  }

  // Draw draggable splitter visual & register top-priority 6px hover/drag gutter.
  const bool splitter_active = splitter_hovered || splitter_dragging;
  if (splitter_active) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, split_y, 2.0F, split_h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, split_y, split_h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

// ---------------------------------------------------------------------------
// 4. Settings, Diagnostics & Keyboard Shortcuts View (flat hairline sections)
// ---------------------------------------------------------------------------

void render_settings_view(UiCtx& ctx,
                          AgentBridge& bridge,
                          const AgentSnapshot& snap,
                          Rect area,
                          SettingsViewState& state,
                          const SettingsCallbacks& cbs) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.bg);

  // Pinned Header
  const Rect header_rect{area.x, area.y, area.w, kHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float pad_x = std::clamp(area.w * 0.03F, 20.0F, 32.0F);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 13.0F,
                               std::max(80.0F, area.w - pad_x * 2.0F),
                               "Settings",
                               21.0F,
                               th.text,
                               FontStyle::bold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 42.0F,
                               std::max(80.0F, area.w - pad_x * 2.0F),
                               "Appearance, model intelligence, safety permissions, and Vulkan diagnostics.",
                               12.8F,
                               th.muted,
                               FontStyle::regular);
  ctx.dl.divider(area.x, area.y + kHeaderHeight - 1.0F, area.w, th.line, 1.0F);

  const Rect viewport{area.x, area.y + kHeaderHeight, area.w, std::max(0.0F, area.h - kHeaderHeight)};
  if (viewport.h <= 8.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);

  const float outer_margin_x = std::clamp(area.w * 0.035F, 18.0F, 40.0F);
  const float content_w = std::min(780.0F, std::max(280.0F, viewport.w - outer_margin_x * 2.0F - 10.0F));
  const float content_x = viewport.x + (viewport.w - content_w) * 0.5F;
  constexpr float kSecPadX = 18.0F;
  constexpr float kRowH = 48.0F;
  const float inner_w = std::max(140.0F, content_w - kSecPadX * 2.0F);

  ctx.push_clip(viewport);

  float cursor_y = viewport.y + 18.0F - state.scroll.scroll_y;
  const float start_y = cursor_y;

  auto draw_toggle_setting_row = [&](float x,
                                     float y,
                                     float w,
                                     std::string_view title,
                                     std::string_view desc,
                                     bool on,
                                     std::function<void(bool)> on_toggle) {
    ctx.atlas
        .draw_text_ellipsis(ctx.dl, x, y + 6.0F, std::max(40.0F, w - 56.0F), title, 13.0F, th.text, FontStyle::medium);
    ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 25.0F, std::max(40.0F, w - 56.0F), desc, 11.6F, th.muted);
    draw_toggle_row_switch(ctx, x + w - 20.0F, y + kRowH * 0.5F, on, std::move(on_toggle));
  };

  // -------------------------------------------------------------------------
  // Section 1: Appearance & Interface
  // -------------------------------------------------------------------------
  ctx.atlas
      .draw_text(ctx.dl, content_x + 2.0F, cursor_y, "Appearance & Interface", 13.5F, th.subtext, FontStyle::semibold);
  cursor_y += 24.0F;

  constexpr float kSec1H = kRowH * 3.0F;
  const Rect sec1{content_x, cursor_y, content_w, kSec1H};
  ctx.dl.rect(sec1, 8.0F, th.surface, th.line, 1.0F);

  const float cx = sec1.x + kSecPadX;
  float cy = sec1.y;

  // Row 1: Theme selector
  const float theme_seg_w = 144.0F;
  const bool show_theme_dots = inner_w > 460.0F;
  const float theme_text_w = std::max(60.0F, inner_w - theme_seg_w - (show_theme_dots ? 60.0F : 16.0F));
  ctx.atlas.draw_text_ellipsis(ctx.dl, cx, cy + 6.0F, theme_text_w, "Theme", 13.0F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               cx,
                               cy + 25.0F,
                               theme_text_w,
                               "Switch between crisp Cumora Light and Obsidian Dark.",
                               11.6F,
                               th.muted);
  if (show_theme_dots) {
    const float sw_x = cx + inner_w - theme_seg_w - 40.0F;
    ctx.dl.circle(sw_x, cy + kRowH * 0.5F, 6.5F, hex(0xFFFFFF), th.line_strong, 1.0F);
    ctx.dl.circle(sw_x + 15.0F, cy + kRowH * 0.5F, 6.5F, hex(0x0F1117), th.line_strong, 1.0F);
  }
  constexpr std::array<std::string_view, 2> kThemeLabels{"Light", "Dark"};
  draw_segmented_control(
      ctx,
      Rect{cx + inner_w - theme_seg_w, cy + (kRowH - 30.0F) * 0.5F, theme_seg_w, 30.0F},
      kThemeLabels,
      cbs.dark_mode ? 1 : 0,
      [cb = cbs.on_set_dark_mode, toast_fn = ctx.on_show_toast](int idx) {
        if (cb) {
          cb(idx == 1);
        }
        if (toast_fn) {
          toast_fn(idx == 1 ? "Switched to Obsidian Dark" : "Switched to Cumora Light");
        }
      },
      12.0F);
  cy += kRowH;

  // Row 2: Animated 2D Mascots
  ctx.dl.divider(cx, cy, inner_w, th.line_soft, 1.0F);
  draw_toggle_setting_row(cx,
                          cy,
                          inner_w,
                          "Animated 2D Mascots",
                          "Enable gentle breathing, blinking, and cursor-tracking expressions.",
                          cbs.animate_companions,
                          [cb = cbs.on_set_animate](bool next) {
                            if (cb) {
                              cb(next);
                            }
                          });
  cy += kRowH;

  // Row 3: Right Inspector Panel default
  ctx.dl.divider(cx, cy, inner_w, th.line_soft, 1.0F);
  draw_toggle_setting_row(cx,
                          cy,
                          inner_w,
                          "Right Inspector Panel",
                          "Show Coding, Handbook, Computer, Members, Files & Routines inspector by default.",
                          cbs.inspector_visible,
                          [cb = cbs.on_set_inspector_visible](bool next) {
                            if (cb) {
                              cb(next);
                            }
                          });

  cursor_y += kSec1H + 20.0F;

  // -------------------------------------------------------------------------
  // Section 2: Model & Agent Intelligence
  // -------------------------------------------------------------------------
  const std::string mode_label =
      std::format("{} · {}", snap.demo_mode ? "Local Demo" : "Live Provider", snap.settings.provider_name);
  const float mode_w = ctx.atlas.measure_text(mode_label, 10.6F, FontStyle::medium) + 16.0F;
  const bool show_mode_badge = content_w > mode_w + 200.0F;
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               content_x + 2.0F,
                               cursor_y,
                               show_mode_badge ? std::max(80.0F, content_w - mode_w - 12.0F) : content_w,
                               "Model & Agent Intelligence",
                               13.5F,
                               th.subtext,
                               FontStyle::semibold);
  if (show_mode_badge) {
    draw_badge(ctx,
               content_x + content_w - mode_w,
               cursor_y - 2.0F,
               mode_label,
               snap.demo_mode ? th.amber_soft : th.green_soft,
               snap.demo_mode ? th.amber : th.green,
               10.6F);
  }
  cursor_y += 24.0F;

  std::vector<std::string> models = snap.settings.available_models;
  if (models.empty()) {
    models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
  }
  if (!snap.settings.model_name.empty() && !std::ranges::contains(models, snap.settings.model_name)) {
    models.insert(models.begin(), snap.settings.model_name);
  }

  float chip_m_x = 0.0F;
  int model_rows = 1;
  for (const auto& m : models) {
    const float cw = std::ceil(ctx.atlas.measure_text(m, 11.8F, FontStyle::medium) + 22.0F);
    if (chip_m_x > 0.0F && chip_m_x + cw > inner_w) {
      ++model_rows;
      chip_m_x = 0.0F;
    }
    chip_m_x += cw + 6.0F;
  }
  const float chips_h = static_cast<float>(model_rows) * 28.0F + static_cast<float>(model_rows - 1) * 6.0F;
  const float model_row_h = 12.0F + 20.0F + chips_h + 12.0F;
  const float sec2_h = model_row_h + kRowH * 3.0F;

  const Rect sec2{content_x, cursor_y, content_w, sec2_h};
  ctx.dl.rect(sec2, 8.0F, th.surface, th.line, 1.0F);

  cy = sec2.y + 12.0F;
  ctx.atlas.draw_text(ctx.dl, cx, cy, "Default Model", 13.0F, th.text, FontStyle::medium);
  cy += 20.0F;

  float mx = cx;
  float my = cy;
  const ReasoningEffort cur_effort = snap.settings.reasoning_effort;
  for (const auto& model : models) {
    const float cw = std::ceil(ctx.atlas.measure_text(model, 11.8F, FontStyle::medium) + 22.0F);
    if (mx > cx && mx + cw > cx + inner_w) {
      mx = cx;
      my += 34.0F;
    }
    const Rect chip{mx, my, cw, 28.0F};
    const bool active = (model == snap.settings.model_name);
    const bool hovered = ctx.is_hovered(chip);
    ctx.dl.pill(chip,
                active ? th.accent_soft : (hovered ? th.hover : th.panel),
                active ? th.accent_line : (hovered ? th.line_strong : th.line),
                1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   chip.x + 11.0F,
                                   chip.y,
                                   chip.h,
                                   model,
                                   11.8F,
                                   active ? th.accent : th.text,
                                   active ? FontStyle::semibold : FontStyle::medium);
    ctx.add_hit(
        chip,
        [&bridge, model, cur_effort, toast_fn = ctx.on_show_toast]() {
          bridge.set_model_and_effort(model, cur_effort);
          if (toast_fn) {
            toast_fn(std::format("Model set to {}", model));
          }
        },
        CursorKind::pointer);
    mx += cw + 6.0F;
  }
  cy = sec2.y + model_row_h;

  // Reasoning Effort
  ctx.dl.divider(cx, cy, inner_w, th.line_soft, 1.0F);
  constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};
  const float eff_w = std::min(252.0F, inner_w * 0.48F);
  const float eff_text_w = std::max(60.0F, inner_w - eff_w - 16.0F);
  ctx.atlas
      .draw_text_ellipsis(ctx.dl, cx, cy + 6.0F, eff_text_w, "Reasoning Effort", 13.0F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               cx,
                               cy + 25.0F,
                               eff_text_w,
                               "Thinking token budget allocated for complex tasks.",
                               11.6F,
                               th.muted);
  draw_segmented_control(
      ctx,
      Rect{cx + inner_w - eff_w, cy + (kRowH - 30.0F) * 0.5F, eff_w, 30.0F},
      kEffortLabels,
      effort_to_index(cur_effort),
      [&bridge, model = snap.settings.model_name](int idx) {
        bridge.set_model_and_effort(model, index_to_effort(idx));
      },
      11.8F);
  cy += kRowH;

  // Context Budget
  ctx.dl.divider(cx, cy, inner_w, th.line_soft, 1.0F);
  ctx.atlas.draw_text_ellipsis(ctx.dl, cx, cy + 6.0F, eff_text_w, "Context Budget", 13.0F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               cx,
                               cy + 25.0F,
                               eff_text_w,
                               "Maximum active prompt window before auto-compaction.",
                               11.6F,
                               th.muted);
  constexpr std::array<std::string_view, 4> kBudgetLabels{"128K", "256K", "512K", "1M"};
  draw_segmented_control(
      ctx,
      Rect{cx + inner_w - eff_w, cy + (kRowH - 30.0F) * 0.5F, eff_w, 30.0F},
      kBudgetLabels,
      budget_to_index(snap.settings.context_budget),
      [&bridge](int idx) { bridge.set_context_budget(index_to_budget(idx)); },
      11.8F);
  cy += kRowH;

  // Auto-Compact Context
  ctx.dl.divider(cx, cy, inner_w, th.line_soft, 1.0F);
  draw_toggle_setting_row(cx,
                          cy,
                          inner_w,
                          "Auto-Compact Context",
                          "Automatically summarize earlier turns while preserving prompt-cache prefixes.",
                          snap.settings.auto_compact,
                          [&bridge](bool next) { bridge.set_auto_compact(next); });

  cursor_y += sec2_h + 20.0F;

  // -------------------------------------------------------------------------
  // Section 3: Safety & Permissions
  // -------------------------------------------------------------------------
  ctx.atlas
      .draw_text(ctx.dl, content_x + 2.0F, cursor_y, "Safety & Permissions", 13.5F, th.subtext, FontStyle::semibold);
  cursor_y += 24.0F;

  constexpr std::string_view kPebbleNote =
      "Pebble Guard intercepts external workspace writes, shell execution, and network mutations. "
      "In Ask mode, every risky effect pauses for your explicit Approve / Deny confirmation.";
  const auto pebble_m =
      ctx.atlas.measure_wrapped(kPebbleNote, 11.6F, std::max(80.0F, inner_w - 52.0F), FontStyle::regular);
  const float note_box_h = std::max(38.0F, pebble_m.height + 16.0F);
  const float sec3_h = kRowH + note_box_h + 12.0F + kRowH;

  const Rect sec3{content_x, cursor_y, content_w, sec3_h};
  ctx.dl.rect(sec3, 8.0F, th.surface, th.line, 1.0F);

  cy = sec3.y;
  constexpr std::array<std::string_view, 3> kPolicyLabels{"Ask", "Allow", "Deny"};
  const float pol_w = std::min(198.0F, inner_w * 0.45F);
  const float pol_text_w = std::max(60.0F, inner_w - pol_w - 16.0F);
  ctx.atlas
      .draw_text_ellipsis(ctx.dl, cx, cy + 6.0F, pol_text_w, "Permission Policy", 13.0F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               cx,
                               cy + 25.0F,
                               pol_text_w,
                               "Default evaluation verdict for external tool effects.",
                               11.6F,
                               th.muted);
  draw_segmented_control(
      ctx,
      Rect{cx + inner_w - pol_w, cy + (kRowH - 30.0F) * 0.5F, pol_w, 30.0F},
      kPolicyLabels,
      policy_to_index(snap.permission_policy),
      [&bridge, toast_fn = ctx.on_show_toast](int idx) {
        const std::string p = index_to_policy(idx);
        bridge.set_permission_policy(p);
        if (toast_fn) {
          toast_fn(std::format("Permission policy set to {}", p));
        }
      },
      12.0F);
  cy += kRowH;

  const Rect guard_box{cx, cy, inner_w, note_box_h};
  ctx.dl.rect(guard_box, 6.0F, th.panel, th.line_soft, 1.0F);
  draw_avatar_companion(ctx,
                        guard_box.x + 20.0F,
                        guard_box.center_y(),
                        22.0F,
                        CompanionId::pebble,
                        CompanionMood::guarding,
                        cbs.animate_companions);
  ctx.atlas.draw_wrapped(ctx.dl,
                         guard_box.x + 40.0F,
                         guard_box.y + 8.0F,
                         kPebbleNote,
                         11.6F,
                         th.subtext,
                         std::max(80.0F, inner_w - 52.0F));
  cy += note_box_h + 12.0F;

  ctx.dl.divider(cx, cy, inner_w, th.line_soft, 1.0F);
  draw_toggle_setting_row(cx,
                          cy,
                          inner_w,
                          "Notification Sounds",
                          "Play a subtle chime when an agent finishes a long run or requests approval.",
                          snap.settings.sound_notifications,
                          [&bridge](bool next) { bridge.set_sound_notifications(next); });

  cursor_y += sec3_h + 20.0F;

  // -------------------------------------------------------------------------
  // Section 4: Workspace, Diagnostics & Keyboard Shortcuts
  // -------------------------------------------------------------------------
  const float engine_w = ctx.atlas.measure_text("Pure Vulkan · SDF Engine", 10.5F, FontStyle::medium) + 16.0F;
  ctx.atlas.draw_text(ctx.dl,
                      content_x + 2.0F,
                      cursor_y,
                      "Workspace, Diagnostics & Shortcuts",
                      13.5F,
                      th.subtext,
                      FontStyle::semibold);
  if (content_w > 420.0F) {
    draw_badge(ctx,
               content_x + content_w - engine_w,
               cursor_y - 2.0F,
               "Pure Vulkan · SDF Engine",
               th.accent_soft,
               th.accent,
               10.5F);
  }
  cursor_y += 24.0F;

  struct DiagRow {
    std::string_view key;
    std::string value;
  };
  const std::array<DiagRow, 4> diag_rows{{
      {"Workspace", snap.workspace_path.empty() ? "(not set)" : snap.workspace_path},
      {"State DB Dir", snap.state_dir.empty() ? "(in-memory)" : snap.state_dir},
      {"Config File", snap.settings.config_path.empty() ? "Built-in defaults" : snap.settings.config_path},
      {"Vulkan GPU", cbs.gpu_name.empty() ? "Vulkan 1.3 Device" : cbs.gpu_name},
  }};

  struct ShortcutItem {
    std::string_view keys;
    std::string_view desc;
  };
  constexpr std::array<ShortcutItem, 8> kShortcuts{{
      {"Ctrl+1..8", "Switch primary views"},
      {"Ctrl+K", "Quick search & jump"},
      {"Ctrl+B", "Toggle sidebar"},
      {"Ctrl+I", "Toggle right inspector"},
      {"Ctrl+Shift+T", "Toggle Light / Dark theme"},
      {"Enter", "Send chat message"},
      {"Shift+Enter", "Insert newline"},
      {"Esc", "Close overlays & dialogs"},
  }};

  const bool two_col_keys = inner_w >= 460.0F;
  const std::size_t key_rows = two_col_keys ? ((kShortcuts.size() + 1U) / 2U) : kShortcuts.size();
  constexpr float kDiagRowH = 34.0F;
  constexpr float kKeyRowH = 28.0F;
  const float sec4_h = static_cast<float>(diag_rows.size()) * kDiagRowH + 14.0F + 24.0F +
                       static_cast<float>(key_rows) * kKeyRowH + 14.0F;

  const Rect sec4{content_x, cursor_y, content_w, sec4_h};
  ctx.dl.rect(sec4, 8.0F, th.surface, th.line, 1.0F);

  cy = sec4.y;
  for (std::size_t i = 0U; i < diag_rows.size(); ++i) {
    const auto& dr = diag_rows[i];
    if (i > 0U) {
      ctx.dl.divider(cx, cy, inner_w, th.line_soft, 1.0F);
    }
    constexpr float kKeyColW = 112.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl, cx, cy, kDiagRowH, dr.key, 12.0F, th.subtext, FontStyle::medium);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cx + kKeyColW,
                                   cy,
                                   kDiagRowH,
                                   dr.value,
                                   11.8F,
                                   th.text,
                                   FontStyle::mono,
                                   std::max(40.0F, inner_w - kKeyColW - 32.0F),
                                   true);
    draw_icon_button(
        ctx,
        Rect{cx + inner_w - 24.0F, cy + (kDiagRowH - 22.0F) * 0.5F, 22.0F, 22.0F},
        IconKind::copy,
        [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, val = dr.value]() {
          if (copy_fn) {
            copy_fn(val);
          }
          if (toast_fn) {
            toast_fn("Copied to clipboard");
          }
        },
        "Copy value",
        false,
        12.0F);
    cy += kDiagRowH;
  }

  ctx.dl.divider(sec4.x, cy, sec4.w, th.line, 1.0F);
  cy += 12.0F;
  ctx.atlas.draw_text(ctx.dl, cx, cy, "Keyboard Shortcuts", 12.8F, th.text, FontStyle::semibold);
  cy += 24.0F;

  const float col_w = two_col_keys ? (inner_w - 22.0F) * 0.5F : inner_w;
  for (std::size_t i = 0U; i < kShortcuts.size(); ++i) {
    const std::size_t col = two_col_keys ? (i / key_rows) : 0U;
    const std::size_t row = two_col_keys ? (i % key_rows) : i;
    const float sx = cx + static_cast<float>(col) * (col_w + 22.0F);
    const float sy = cy + static_cast<float>(row) * kKeyRowH;

    const float kw = std::ceil(ctx.atlas.measure_text(kShortcuts[i].keys, 10.8F, FontStyle::mono) + 12.0F);
    const Rect keycap{sx, sy + 3.5F, kw, 20.0F};
    ctx.dl.rect(keycap, 4.5F, th.panel, th.line_strong, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   keycap.x + 6.0F,
                                   keycap.y,
                                   keycap.h,
                                   kShortcuts[i].keys,
                                   10.8F,
                                   th.text,
                                   FontStyle::mono);

    const float desc_offset = std::max(kw + 10.0F, 104.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   sx + desc_offset,
                                   sy,
                                   kKeyRowH,
                                   kShortcuts[i].desc,
                                   12.0F,
                                   th.subtext,
                                   FontStyle::regular,
                                   std::max(30.0F, col_w - desc_offset),
                                   true);
  }

  cursor_y += sec4_h + 26.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(cursor_y - start_y + 18.0F, viewport.h);
  ctx.register_scroll_region(viewport, &state.scroll);
  draw_scrollbar(ctx, viewport, state.scroll, kSettingsScrollId);
}

}  // namespace orangutan::vkui
