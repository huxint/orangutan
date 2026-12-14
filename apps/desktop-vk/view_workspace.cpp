#include "view_workspace.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

constexpr float kHeaderBarHeight = 48.0F;
constexpr float kSubBarHeight = 38.0F;
constexpr float kPaneHeaderHeight = 40.0F;

// Globally unique widget IDs across workspace views (must match focus IDs used by DesktopApp).
constexpr std::uint64_t kMemScrollId = widget_id("view.memory.scroll");
constexpr std::uint64_t kMemListScrollId = widget_id("view.memory.list_scroll");
constexpr std::uint64_t kMemSplitterId = widget_id("view.memory.splitter");
constexpr std::uint64_t kMemSearchEditorId = widget_id("view.memory.search");
constexpr std::uint64_t kMemTitleEditorId = widget_id("view.memory.new_title");
constexpr std::uint64_t kMemBodyEditorId = widget_id("view.memory.new_body");

constexpr std::uint64_t kRoutinesScrollId = widget_id("view.routines.scroll");
constexpr std::uint64_t kRemindersScrollId = widget_id("view.routines.reminders_scroll");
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

[[nodiscard]] std::string flatten_preview(std::string_view body) {
  std::string out;
  out.reserve(std::min<std::size_t>(body.size(), 160U));
  bool prev_space = true;
  for (const char ch : body) {
    if (out.size() >= 156U) {
      break;
    }
    if (ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ') {
      if (!prev_space) {
        out.push_back(' ');
        prev_space = true;
      }
      continue;
    }
    if (out.empty() && (ch == '#' || ch == '-' || ch == '*' || ch == '>')) {
      continue;
    }
    out.push_back(ch);
    prev_space = false;
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

[[nodiscard]] std::int64_t current_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

[[nodiscard]] std::string format_due_label(std::int64_t due_at_ms, bool completed) {
  if (completed) {
    return "Done";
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

[[nodiscard]] std::string format_routine_meta(const RoutineView& r) {
  constexpr std::string_view kDotSep = " \xC2\xB7 ";
  std::string out;

  const bool has_schedule = !r.schedule_label.empty() && r.schedule_label != "Custom";
  if (has_schedule) {
    out = r.schedule_label;
    if (const std::size_t sep = r.trigger_desc.find(kDotSep); sep != std::string::npos) {
      const std::string_view scope = std::string_view{r.trigger_desc}.substr(sep + kDotSep.size());
      if (!scope.empty()) {
        out.append(kDotSep);
        out.append(scope);
      }
    }
  } else if (!r.trigger_desc.empty()) {
    out = r.trigger_desc;
  } else {
    out = r.schedule_label;
  }

  if (!r.last_run_label.empty()) {
    if (!out.empty()) {
      out.append(kDotSep);
    }
    out.append(r.last_run_label);
  }
  return out;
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

[[nodiscard]] std::string format_context_window(std::uint64_t tokens) {
  if (tokens >= 1'000'000U) {
    if (tokens % 1'000'000U == 0U) {
      return std::format("{}M tokens", tokens / 1'000'000U);
    }
    return std::format("{:.1f}M tokens", static_cast<double>(tokens) / 1'000'000.0);
  }
  return std::format("{}K tokens", std::max<std::uint64_t>(1U, tokens / 1000U));
}

struct FileLangInfo {
  std::string_view tag;
  bool is_markdown{false};
};

[[nodiscard]] FileLangInfo detect_file_language(std::string_view rel_path) {
  const std::size_t dot = rel_path.rfind('.');
  const std::size_t slash = rel_path.rfind('/');
  if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
    return {"text", false};
  }
  const std::string ext = to_lower_ascii(rel_path.substr(dot + 1U));
  if (ext == "md" || ext == "markdown") {
    return {"md", true};
  }
  if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "hpp" || ext == "hh" || ext == "hxx" || ext == "h" ||
      ext == "c") {
    return {"cpp", false};
  }
  if (ext == "lua") {
    return {"lua", false};
  }
  if (ext == "json") {
    return {"json", false};
  }
  if (ext == "py") {
    return {"python", false};
  }
  if (ext == "sh" || ext == "bash" || ext == "zsh") {
    return {"bash", false};
  }
  if (ext == "yml" || ext == "yaml") {
    return {"yaml", false};
  }
  if (ext == "toml") {
    return {"toml", false};
  }
  if (ext == "vert" || ext == "frag" || ext == "glsl" || ext == "comp") {
    return {"glsl", false};
  }
  if (ext == "rs") {
    return {"rust", false};
  }
  if (ext == "ts" || ext == "tsx") {
    return {"ts", false};
  }
  if (ext == "js" || ext == "jsx") {
    return {"js", false};
  }
  if (ext == "sql") {
    return {"sql", false};
  }
  return {"text", false};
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

/// Analytical miniature desktop preview tile for Light / Dark theme switching.
void draw_theme_preview_tile(UiCtx& ctx,
                             Rect tile,
                             bool preview_dark,
                             bool selected,
                             std::string_view label,
                             std::function<void()> on_click) {
  const Theme& th = ctx.theme;
  const Theme pt = preview_dark ? dark_theme() : light_theme();
  const bool hovered = ctx.is_hovered(tile);

  if (selected) {
    ctx.dl.rect(tile.expanded(2.5F, 2.5F), 11.0F, th.accent.with_alpha(th.dark ? 0.24F : 0.13F));
  }
  const Color tile_bg = selected ? th.surface : (hovered ? th.hover.with_alpha(0.6F) : th.surface);
  const Color tile_border = selected ? th.accent : (hovered ? th.line_strong : th.line);
  ctx.dl.rect(tile, 9.0F, tile_bg, tile_border, selected ? 1.8F : 1.0F);

  // Miniature window canvas (rail + sidebar + chat stream + composer).
  const Rect win{tile.x + 6.0F, tile.y + 6.0F, tile.w - 12.0F, tile.h - 34.0F};
  ctx.dl.rect(win, 5.0F, pt.bg, pt.line, 1.0F);

  ctx.push_clip(win.inset(1.0F, 1.0F));
  const float rail_w = 13.0F;
  const float sb_w = 34.0F;
  ctx.dl.rect(Rect{win.x, win.y, rail_w, win.h}, 0.0F, pt.rail);
  ctx.dl.vdivider(win.x + rail_w, win.y, win.h, pt.line, 1.0F);

  ctx.dl.rect(Rect{win.x + 3.5F, win.y + 4.5F, 6.0F, 6.0F}, 2.0F, pt.accent);
  ctx.dl.rect(Rect{win.x + 4.5F, win.y + 15.0F, 4.0F, 3.0F}, 1.5F, pt.accent.with_alpha(0.75F));
  ctx.dl.rect(Rect{win.x + 4.5F, win.y + 22.0F, 4.0F, 3.0F}, 1.5F, pt.muted.with_alpha(0.55F));
  ctx.dl.rect(Rect{win.x + 4.5F, win.y + 29.0F, 4.0F, 3.0F}, 1.5F, pt.muted.with_alpha(0.55F));

  const float sb_x = win.x + rail_w + 1.0F;
  ctx.dl.rect(Rect{sb_x, win.y, sb_w, win.h}, 0.0F, pt.sidebar);
  ctx.dl.vdivider(sb_x + sb_w, win.y, win.h, pt.line, 1.0F);
  ctx.dl.rect(Rect{sb_x + 4.0F, win.y + 7.0F, sb_w - 8.0F, 9.0F}, 3.0F, pt.selected);
  ctx.dl.rect(Rect{sb_x + 7.0F, win.y + 10.5F, 16.0F, 2.2F}, 1.0F, pt.accent);
  ctx.dl.rect(Rect{sb_x + 6.0F, win.y + 21.0F, 20.0F, 2.2F}, 1.0F, pt.line_strong);
  ctx.dl.rect(Rect{sb_x + 6.0F, win.y + 28.0F, 15.0F, 2.2F}, 1.0F, pt.line_strong);
  ctx.dl.rect(Rect{sb_x + 6.0F, win.y + 35.0F, 18.0F, 2.2F}, 1.0F, pt.line_strong);

  const float chat_x = sb_x + sb_w + 1.0F;
  const float chat_w = std::max(10.0F, win.x + win.w - chat_x);
  ctx.dl.divider(chat_x, win.y + 10.0F, chat_w, pt.line_soft, 1.0F);
  ctx.dl.rect(Rect{chat_x + 5.0F, win.y + 4.0F, 22.0F, 2.5F}, 1.0F, pt.subtext.with_alpha(0.65F));

  ctx.dl.rect(Rect{chat_x + 6.0F, win.y + 15.0F, std::min(42.0F, chat_w - 18.0F), 9.0F}, 4.0F, pt.bubble_agent);
  const float user_w = std::min(34.0F, chat_w - 18.0F);
  ctx.dl.rect(Rect{chat_x + chat_w - user_w - 6.0F, win.y + 27.0F, user_w, 9.0F}, 4.0F, pt.bubble_user);
  ctx.dl.rect(Rect{chat_x + 6.0F, win.y + 39.0F, std::min(48.0F, chat_w - 14.0F), 7.5F}, 3.5F, pt.bubble_agent);
  ctx.dl.rect(Rect{chat_x + 6.0F, win.y + win.h - 10.0F, std::max(8.0F, chat_w - 12.0F), 6.0F},
              3.0F,
              pt.panel,
              pt.line,
              1.0F);
  ctx.pop_clip();

  const Rect foot{tile.x + 8.0F, win.y + win.h + 2.0F, tile.w - 16.0F, tile.y + tile.h - (win.y + win.h + 2.0F)};
  ctx.dl.icon(preview_dark ? IconKind::moon : IconKind::sun,
              foot.x + 6.5F,
              foot.center_y(),
              12.0F,
              selected ? th.accent : th.muted);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 foot.x + 17.0F,
                                 foot.y,
                                 foot.h,
                                 label,
                                 type::label,
                                 selected ? th.text : th.subtext,
                                 selected ? FontStyle::semibold : FontStyle::medium);

  const float check_cx = foot.x + foot.w - 7.0F;
  const float check_cy = foot.center_y();
  if (selected) {
    ctx.dl.circle(check_cx, check_cy, 6.5F, th.accent);
    ctx.dl.icon(IconKind::check, check_cx, check_cy, 8.5F, th.on_accent);
  } else {
    ctx.dl.circle(check_cx, check_cy, 6.0F, th.bg, hovered ? th.line_strong : th.line, 1.2F);
  }

  ctx.add_hit(tile, std::move(on_click), CursorKind::pointer);
}

/// Draw crisp individual keyboard keycaps right-aligned to right_x, centered vertically at center_y.
void draw_keycap_combo(UiCtx& ctx, float right_x, float center_y, std::span<const std::string_view> keys) {
  const Theme& th = ctx.theme;
  constexpr float kCapH = 24.0F;
  constexpr float kFontPt = type::meta;
  constexpr float kPlusW = 14.0F;

  float cursor_right = right_x;
  for (std::size_t rev = keys.size(); rev > 0U; --rev) {
    const std::string_view key = keys[rev - 1U];
    const float tw = ctx.atlas.measure_text(key, kFontPt, FontStyle::mono);
    const float cap_w = std::max(26.0F, std::ceil(tw + 14.0F));
    const Rect cap{cursor_right - cap_w, center_y - kCapH * 0.5F, cap_w, kCapH};

    ctx.dl.rect(cap, 5.5F, th.panel, th.line_strong, 1.0F);
    ctx.dl.divider(cap.x + 3.0F, cap.y + cap.h - 2.0F, cap.w - 6.0F, th.line_strong.with_alpha(0.45F), 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cap.x + (cap.w - tw) * 0.5F,
                                   cap.y - 0.5F,
                                   cap.h,
                                   key,
                                   kFontPt,
                                   th.text,
                                   FontStyle::mono);

    cursor_right -= cap_w;
    if (rev > 1U) {
      const float plus_tw = ctx.atlas.measure_text("+", type::meta, FontStyle::regular);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cursor_right - kPlusW + (kPlusW - plus_tw) * 0.5F,
                                     center_y - kCapH * 0.5F,
                                     kCapH,
                                     "+",
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular);
      cursor_right -= kPlusW;
    }
  }
}

void draw_settings_toggle_row(UiCtx& ctx,
                              float x,
                              float& y,
                              float w,
                              std::string_view label,
                              bool on,
                              std::function<void(bool)> on_toggle,
                              bool bottom_divider = true) {
  const Theme& th = ctx.theme;
  constexpr float kRowH = 52.0F;
  const float text_w = std::max(60.0F, w - 58.0F);

  ctx.atlas.draw_text_centered_y(ctx.dl, x, y, kRowH, label, type::ui, th.text, FontStyle::medium, text_w, true);
  draw_toggle_row_switch(ctx, x + w - 18.0F, y + kRowH * 0.5F, on, std::move(on_toggle));

  y += kRowH;
  if (bottom_divider) {
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }
}

void draw_settings_model_picker(UiCtx& ctx,
                                AgentBridge& bridge,
                                const AgentSnapshot& snap,
                                float x,
                                float& y,
                                float w) {
  const Theme& th = ctx.theme;
  std::vector<std::string> models = snap.settings.available_models;
  if (models.empty()) {
    models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
  }
  if (!snap.settings.model_name.empty() && !std::ranges::contains(models, snap.settings.model_name)) {
    models.insert(models.begin(), snap.settings.model_name);
  }

  ctx.atlas.draw_text(ctx.dl, x, y + 6.0F, "Default model", type::ui, th.text, FontStyle::medium);

  float mx = x;
  float my = y + 34.0F;
  const ReasoningEffort cur_effort = snap.settings.reasoning_effort;
  for (const auto& model : models) {
    const float cw = std::ceil(ctx.atlas.measure_text(model, type::label, FontStyle::medium) + 22.0F);
    if (mx > x && mx + cw > x + w) {
      mx = x;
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
                                   type::label,
                                   active ? th.accent : th.text,
                                   active ? FontStyle::semibold : FontStyle::medium);
    ctx.add_hit(
        chip,
        [&bridge, model, cur_effort, toast_fn = ctx.on_show_toast]() {
          bridge.set_model_and_effort(model, cur_effort);
          if (toast_fn) {
            toast_fn(std::format("Model: {}", model));
          }
        },
        CursorKind::pointer);
    mx += cw + 6.0F;
  }

  y = my + 28.0F + 16.0F;
  ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
}

void draw_pane_sub_header(UiCtx& ctx, Rect bar, std::string_view title, std::string_view count_text, float pad_x) {
  const Theme& th = ctx.theme;
  const float title_w =
      ctx.atlas.draw_text_centered_y(ctx.dl, bar.x + pad_x, bar.y, bar.h, title, type::ui, th.text, FontStyle::semibold);
  if (!count_text.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   bar.x + pad_x + title_w + 8.0F,
                                   bar.y,
                                   bar.h,
                                   count_text,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular);
  }
  ctx.dl.divider(bar.x, bar.y + bar.h - 1.0F, bar.w, th.line_soft, 1.0F);
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Memory Sub-View (Full-Height Master-Detail below Unified 48px Files Hub)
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

  const MemoryNoteView* selected_note = nullptr;
  for (const MemoryNoteView* np : matched) {
    if (np->id == state.selected_note_id) {
      selected_note = np;
      break;
    }
  }
  if (selected_note == nullptr && !matched.empty()) {
    selected_note = matched.front();
    state.selected_note_id = selected_note->id;
  } else if (matched.empty()) {
    state.selected_note_id.clear();
  }

  // Draggable vertical splitter (220..420px left pane, default 280px)
  const float min_left = std::min(220.0F, area.w * 0.36F);
  const float max_left = std::max(min_left, std::min(420.0F, area.w - 300.0F));
  float cur_left_w = std::clamp(state.left_width, min_left, max_left);
  float splitter_x = std::round(area.x + cur_left_w);
  Rect gutter{splitter_x - 3.0F, area.y, 6.0F, area.h};

  bool splitter_dragging = (ctx.active_drag_id == kMemSplitterId);
  bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      cur_left_w = std::clamp(ctx.mouse_x - area.x, min_left, max_left);
      state.left_width = cur_left_w;
      splitter_x = std::round(area.x + cur_left_w);
      gutter = Rect{splitter_x - 3.0F, area.y, 6.0F, area.h};
      ctx.desired_cursor = CursorKind::ew_resize;
    } else {
      ctx.active_drag_id = 0ULL;
      splitter_dragging = false;
    }
  } else if (ctx.mouse_pressed && splitter_hovered && ctx.active_drag_id == 0ULL) {
    ctx.active_drag_id = kMemSplitterId;
    splitter_dragging = true;
    ctx.desired_cursor = CursorKind::ew_resize;
  }

  const Rect left_pane{area.x, area.y, std::max(40.0F, splitter_x - area.x), area.h};
  const Rect right_pane{splitter_x + 1.0F, area.y, std::max(0.0F, area.x + area.w - (splitter_x + 1.0F)), area.h};

  // -------------------------------------------------------------------------
  // Left Pane: Inline Scope Filter + Search Input + Hairline Note List
  // -------------------------------------------------------------------------
  ctx.dl.rect(left_pane, 0.0F, th.sidebar);

  constexpr float kInset = 10.0F;
  const float ctrl_w = std::max(40.0F, left_pane.w - kInset * 2.0F - 3.0F);
  constexpr std::array<std::string_view, 3> kScopeFilters{"All", "Personal", "Shared"};
  const Rect scope_rect{left_pane.x + kInset, left_pane.y + kInset, ctrl_w, 28.0F};
  draw_segmented_control(
      ctx,
      scope_rect,
      kScopeFilters,
      std::clamp(state.scope_filter, 0, 2),
      [&state](int idx) { state.scope_filter = idx; },
      type::label);

  const Rect search_rect{left_pane.x + kInset, scope_rect.y + scope_rect.h + 8.0F, ctrl_w, 30.0F};
  draw_search_input(ctx,
                    search_rect,
                    state.search_editor,
                    kMemSearchEditorId,
                    "Search…",
                    ctx.active_focus_id == kMemSearchEditorId,
                    [on_set_focus]() {
                      if (on_set_focus) {
                        on_set_focus(kMemSearchEditorId);
                      }
                    });

  const float list_top = search_rect.y + search_rect.h + kInset;
  ctx.dl.divider(left_pane.x, list_top - 1.0F, left_pane.w, th.line_soft, 1.0F);

  const Rect list_vp{left_pane.x,
                     list_top,
                     std::max(20.0F, left_pane.w - 3.0F),
                     std::max(0.0F, left_pane.y + left_pane.h - list_top)};
  state.list_scroll.step(ctx.dt_sec);
  ctx.push_clip(list_vp);

  constexpr float kNoteRowH = 62.0F;
  float ly = list_vp.y - state.list_scroll.scroll_y;
  const float list_start_y = ly;

  if (matched.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 list_vp.x + 16.0F,
                                 ly + 16.0F,
                                 std::max(40.0F, list_vp.w - 32.0F),
                                 snap.notes.empty() ? "No notes yet" : "No matching notes",
                                 type::ui,
                                 th.muted);
    ly += 44.0F;
  } else {
    for (std::size_t i = 0U; i < matched.size(); ++i) {
      const MemoryNoteView& note = *matched[i];
      const bool selected = !state.creating_note && (note.id == state.selected_note_id);
      const bool prev_selected = (i > 0U) && !state.creating_note && (matched[i - 1U]->id == state.selected_note_id);

      if (ly + kNoteRowH >= list_vp.y - 4.0F && ly <= list_vp.y + list_vp.h + 4.0F) {
        const Rect row_r{list_vp.x, ly, list_vp.w, kNoteRowH};
        const bool hovered = ctx.is_hovered(row_r);

        if (selected) {
          ctx.dl.rect(row_r, 0.0F, th.selected);
          ctx.dl.rect(Rect{row_r.x, row_r.y + 8.0F, 2.5F, row_r.h - 16.0F}, 1.25F, th.accent);
        } else if (hovered) {
          ctx.dl.rect(row_r, 0.0F, th.sidebar_hover);
        }

        if (i > 0U && !selected && !prev_selected) {
          ctx.dl.divider(row_r.x + 14.0F, row_r.y, std::max(0.0F, row_r.w - 28.0F), th.line_soft, 1.0F);
        }

        const bool is_shared = (note.scope == "shared");
        const Color scope_col = is_shared ? th.accent : th.green;
        const std::string_view scope_lbl = is_shared ? "Shared" : "Personal";
        const float scope_tw = ctx.atlas.measure_text(scope_lbl, type::meta, FontStyle::medium);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       row_r.x + row_r.w - 14.0F - scope_tw,
                                       row_r.y + 10.0F,
                                       20.0F,
                                       scope_lbl,
                                       type::meta,
                                       scope_col.with_alpha(0.88F),
                                       FontStyle::medium);

        const float title_x = row_r.x + 14.0F;
        const float title_avail = std::max(32.0F, row_r.w - 14.0F - scope_tw - 24.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       title_x,
                                       row_r.y + 10.0F,
                                       20.0F,
                                       note.title,
                                       type::ui,
                                       selected ? th.selected_text : th.text,
                                       FontStyle::semibold,
                                       title_avail,
                                       true);

        const std::string preview = note.body.empty() ? "Empty" : flatten_preview(note.body);
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     title_x,
                                     row_r.y + 34.0F,
                                     std::max(32.0F, row_r.w - 28.0F),
                                     preview,
                                     type::label,
                                     th.muted,
                                     note.body.empty() ? FontStyle::italic : FontStyle::regular);

        ctx.add_hit(
            row_r,
            [&state, id = note.id]() {
              state.selected_note_id = id;
              state.creating_note = false;
              state.scroll.scroll_to(0.0F, true);
            },
            CursorKind::pointer);
      }
      ly += kNoteRowH;
    }
  }

  ly += 12.0F;
  ctx.pop_clip();

  state.list_scroll.set_bounds(ly - list_start_y, list_vp.h);
  ctx.register_scroll_region(list_vp, &state.list_scroll);
  draw_scrollbar(ctx, list_vp, state.list_scroll, kMemListScrollId);

  // -------------------------------------------------------------------------
  // Right Pane: Clean 38px Action Bar + Full-Height Markdown Reader / Editor
  // -------------------------------------------------------------------------
  if (right_pane.w > 40.0F) {
    const float pad_x = std::clamp(right_pane.w * 0.055F, 24.0F, 48.0F);
    const float doc_w = std::min(740.0F, std::max(180.0F, right_pane.w - pad_x * 2.0F - 10.0F));
    const float doc_x = right_pane.x + pad_x;

    if (state.creating_note) {
      const Rect dhead{right_pane.x, right_pane.y, right_pane.w, kSubBarHeight};
      ctx.dl.rect(dhead, 0.0F, th.bg);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     dhead.x + 20.0F,
                                     dhead.y,
                                     dhead.h,
                                     "New note",
                                     type::ui,
                                     th.text,
                                     FontStyle::semibold);
      constexpr std::array<std::string_view, 2> kNewScopes{"Personal", "Shared"};
      const float scope_seg_w = std::min(156.0F, std::max(116.0F, dhead.w * 0.25F));
      draw_segmented_control(
          ctx,
          Rect{dhead.x + dhead.w - 14.0F - scope_seg_w, dhead.y + (kSubBarHeight - 26.0F) * 0.5F, scope_seg_w, 26.0F},
          kNewScopes,
          std::clamp(state.new_scope_idx, 0, 1),
          [&state](int idx) { state.new_scope_idx = idx; },
          type::meta);
      ctx.dl.divider(dhead.x, dhead.y + kSubBarHeight - 1.0F, dhead.w, th.line, 1.0F);

      const Rect body_vp{right_pane.x,
                         dhead.y + kSubBarHeight,
                         right_pane.w,
                         std::max(0.0F, right_pane.h - kSubBarHeight)};
      state.scroll.step(ctx.dt_sec);
      ctx.push_clip(body_vp);

      float ry = body_vp.y + 24.0F - state.scroll.scroll_y;
      const float start_ry = ry;

      ctx.atlas.draw_text(ctx.dl, doc_x, ry, "Title", type::label, th.subtext, FontStyle::medium);
      ry += 20.0F;
      draw_text_box(
          ctx,
          Rect{doc_x, ry, doc_w, 34.0F},
          state.title_editor,
          kMemTitleEditorId,
          "Note title",
          ctx.active_focus_id == kMemTitleEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kMemTitleEditorId);
            }
          },
          type::ui);
      ry += 48.0F;

      ctx.atlas.draw_text(ctx.dl, doc_x, ry, "Content", type::label, th.subtext, FontStyle::medium);
      ry += 20.0F;
      const float body_h = std::clamp(body_vp.h - 200.0F, 160.0F, 380.0F);
      draw_text_box(
          ctx,
          Rect{doc_x, ry, doc_w, body_h},
          state.body_editor,
          kMemBodyEditorId,
          "Markdown…",
          ctx.active_focus_id == kMemBodyEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kMemBodyEditorId);
            }
          },
          type::ui);
      ry += body_h + 16.0F;

      const bool can_save = !trim_copy(state.title_editor.text()).empty();
      draw_button(
          ctx,
          Rect{doc_x + doc_w - 92.0F, ry, 92.0F, 30.0F},
          "Save",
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
              toast_fn("Note saved");
            }
          },
          IconKind::check,
          can_save);
      draw_button(ctx, Rect{doc_x + doc_w - 174.0F, ry, 74.0F, 30.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
        state.creating_note = false;
      });

      ry += 52.0F;
      ctx.pop_clip();

      state.scroll.set_bounds(ry - start_ry + 24.0F, body_vp.h);
      ctx.register_scroll_region(body_vp, &state.scroll);
      draw_scrollbar(ctx, body_vp, state.scroll, kMemScrollId);
    } else if (selected_note == nullptr) {
      ctx.push_clip(right_pane);
      const float cy = right_pane.y + right_pane.h * 0.46F;
      const std::string_view empty_msg = snap.notes.empty() ? "No notes yet" : "No matching notes";
      const float mw = ctx.atlas.measure_text(empty_msg, type::ui, FontStyle::regular);
      ctx.atlas.draw_text(ctx.dl, right_pane.center_x() - mw * 0.5F, cy, empty_msg, type::ui, th.muted);
      ctx.pop_clip();
    } else {
      const MemoryNoteView& note = *selected_note;
      const bool is_shared = (note.scope == "shared");

      // Clean 38px action bar: scope tag on left, Copy + Delete on right (title lives strictly as H1 below).
      const Rect dhead{right_pane.x, right_pane.y, right_pane.w, kSubBarHeight};
      ctx.dl.rect(dhead, 0.0F, th.bg);

      draw_badge(ctx,
                 dhead.x + pad_x,
                 dhead.center_y() - 9.5F,
                 is_shared ? "Shared" : "Personal",
                 is_shared ? th.accent_soft : th.green_soft,
                 is_shared ? th.accent : th.green,
                 type::meta);

      constexpr float kCopyBtnW = 72.0F;
      const std::string copy_payload = note.body.empty() ? note.title : std::format("{}\n\n{}", note.title, note.body);
      draw_button(
          ctx,
          Rect{dhead.x + dhead.w - 14.0F - 26.0F - 6.0F - kCopyBtnW,
               dhead.y + (kSubBarHeight - 26.0F) * 0.5F,
               kCopyBtnW,
               26.0F},
          "Copy",
          ButtonVariant::secondary,
          [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, copy_payload]() {
            if (copy_fn) {
              copy_fn(copy_payload);
            }
            if (toast_fn) {
              toast_fn("Copied");
            }
          },
          IconKind::copy);

      draw_icon_button(
          ctx,
          Rect{dhead.x + dhead.w - 14.0F - 26.0F, dhead.y + (kSubBarHeight - 26.0F) * 0.5F, 26.0F, 26.0F},
          IconKind::trash,
          [&bridge, &state, id = note.id, scope = note.scope, toast_fn = ctx.on_show_toast]() {
            bridge.delete_memory_note(id, scope);
            if (state.selected_note_id == id) {
              state.selected_note_id.clear();
            }
            if (toast_fn) {
              toast_fn("Note deleted");
            }
          },
          "Delete",
          false,
          13.5F);

      ctx.dl.divider(dhead.x, dhead.y + kSubBarHeight - 1.0F, dhead.w, th.line, 1.0F);

      const Rect reader_vp{right_pane.x,
                           dhead.y + kSubBarHeight,
                           right_pane.w,
                           std::max(0.0F, right_pane.h - kSubBarHeight)};
      state.scroll.step(ctx.dt_sec);
      ctx.push_clip(reader_vp);

      float ry = reader_vp.y + 28.0F - state.scroll.scroll_y;
      const float start_ry = ry;

      const auto title_m =
          ctx.atlas.draw_wrapped(ctx.dl, doc_x, ry, note.title, type::heading, th.text, doc_w, FontStyle::bold);
      ry += title_m.height + 14.0F;

      ctx.dl.divider(doc_x, ry, doc_w, th.line_soft, 1.0F);
      ry += 18.0F;

      if (note.body.empty()) {
        ctx.atlas.draw_text(ctx.dl, doc_x, ry, "Empty note", type::body, th.muted, FontStyle::italic);
        ry += 28.0F;
      } else {
        md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
        md_style.soft_break_as_newline = false;
        md_style.base_font_size = type::body;
        const float md_h = md::render_markdown(
            ctx, md_cache, note.body, md_style, doc_x, ry, doc_w, md::PaintOptions{.doc_key = widget_id("mem.note", widget_id(note.id))});
        ry += md_h;
      }

      ry += 32.0F;
      ctx.pop_clip();

      state.scroll.set_bounds(ry - start_ry + 28.0F, reader_vp.h);
      ctx.register_scroll_region(reader_vp, &state.scroll);
      draw_scrollbar(ctx, reader_vp, state.scroll, kMemScrollId);
    }
  }

  if (splitter_hovered || splitter_dragging) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, area.y, 2.0F, area.h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, area.y, area.h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

// ---------------------------------------------------------------------------
// 2. Routines Sub-View (Full-Height 56/44 Split below Unified 48px Tasks Hub)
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

  // Crisp full-height 56% Triggers | 44% Reminders split separated by a 1px vertical hairline.
  const float left_w = std::round(area.w * 0.56F);
  const float divider_x = area.x + left_w;
  const Rect left_pane{area.x, area.y, std::max(0.0F, left_w), area.h};
  const Rect right_pane{divider_x + 1.0F, area.y, std::max(0.0F, area.x + area.w - (divider_x + 1.0F)), area.h};

  // -------------------------------------------------------------------------
  // Left Pane (56%): Triggers
  // -------------------------------------------------------------------------
  const auto active_routines =
      static_cast<std::size_t>(std::ranges::count_if(snap.routines, [](const RoutineView& r) { return r.enabled; }));
  draw_pane_sub_header(ctx,
                       Rect{left_pane.x, left_pane.y, left_pane.w, kPaneHeaderHeight},
                       "Triggers",
                       std::format("{} active", active_routines),
                       24.0F);

  const Rect trig_vp{left_pane.x,
                     left_pane.y + kPaneHeaderHeight,
                     left_pane.w,
                     std::max(0.0F, left_pane.h - kPaneHeaderHeight)};
  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(trig_vp);

  float ly = trig_vp.y - state.scroll.scroll_y;
  const float left_start_y = ly;
  constexpr float kLeftPadX = 24.0F;

  if (state.creating_routine) {
    constexpr float kDrawerH = 148.0F;
    const Rect drawer{trig_vp.x, ly, trig_vp.w, kDrawerH};
    ctx.dl.rect(drawer, 0.0F, th.panel.with_alpha(th.dark ? 0.65F : 0.72F));

    const float fx = drawer.x + kLeftPadX;
    const float fw = std::max(80.0F, drawer.w - kLeftPadX * 2.0F);
    float fy = drawer.y + 14.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, 32.0F},
        state.routine_title,
        kRoutineTitleEditorId,
        "Trigger title",
        ctx.active_focus_id == kRoutineTitleEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kRoutineTitleEditorId);
          }
        },
        type::ui);
    fy += 40.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, 32.0F},
        state.routine_trigger,
        kRoutineTriggerEditorId,
        "Schedule or condition",
        ctx.active_focus_id == kRoutineTriggerEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kRoutineTriggerEditorId);
          }
        },
        type::ui);
    fy += 42.0F;

    const bool can_add = !trim_copy(state.routine_title.text()).empty();
    draw_button(
        ctx,
        Rect{fx + fw - 84.0F, fy, 84.0F, 28.0F},
        "Add",
        ButtonVariant::primary,
        [&bridge, &state, toast_fn = ctx.on_show_toast]() {
          const std::string title = trim_copy(state.routine_title.text());
          if (title.empty()) {
            return;
          }
          std::string trig = trim_copy(state.routine_trigger.text());
          if (trig.empty()) {
            trig = "Manual trigger";
          }
          bridge.add_routine(title, trig, "Custom", RoutineIconKind::git_branch);
          state.routine_title.clear();
          state.routine_trigger.clear();
          state.creating_routine = false;
          if (toast_fn) {
            toast_fn("Trigger added");
          }
        },
        IconKind::plus,
        can_add);
    draw_button(ctx, Rect{fx + fw - 162.0F, fy, 70.0F, 28.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
      state.creating_routine = false;
    });

    ctx.dl.divider(drawer.x, drawer.y + drawer.h - 1.0F, drawer.w, th.line, 1.0F);
    ly += kDrawerH;
  }

  if (snap.routines.empty()) {
    ctx.atlas.draw_text(ctx.dl, trig_vp.x + kLeftPadX, ly + 20.0F, "No triggers configured", type::ui, th.muted);
    ly += 52.0F;
  } else {
    constexpr float kRowH = 66.0F;
    constexpr float kIconWell = 30.0F;
    constexpr float kRightCtrlW = 82.0F;

    for (std::size_t i = 0U; i < snap.routines.size(); ++i) {
      const RoutineView& r = snap.routines[i];
      const Rect row{trig_vp.x, ly, trig_vp.w, kRowH};

      if (ly + kRowH >= trig_vp.y - 4.0F && ly <= trig_vp.y + trig_vp.h + 4.0F) {
        if (ctx.is_hovered(row)) {
          ctx.dl.rect(row, 0.0F, th.hover.with_alpha(0.45F));
        }

        const Rect icon_well{row.x + kLeftPadX, row.center_y() - kIconWell * 0.5F, kIconWell, kIconWell};
        ctx.dl.rect(icon_well, 8.0F, r.enabled ? th.accent_soft : th.panel);
        ctx.dl.icon(routine_icon(r.icon_kind),
                    icon_well.center_x(),
                    icon_well.center_y(),
                    14.5F,
                    r.enabled ? th.accent : th.muted);

        const float tx = icon_well.x + icon_well.w + 14.0F;
        const float text_w = std::max(60.0F, row.w - kLeftPadX * 2.0F - kIconWell - 14.0F - kRightCtrlW);
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     tx,
                                     row.y + 14.0F,
                                     text_w,
                                     r.title,
                                     type::ui,
                                     r.enabled ? th.text : th.subtext,
                                     FontStyle::semibold);

        const std::string meta = format_routine_meta(r);
        if (!meta.empty()) {
          ctx.atlas.draw_text_ellipsis(ctx.dl, tx, row.y + 36.0F, text_w, meta, type::label, th.muted, FontStyle::regular);
        }

        const float switch_cx = row.x + row.w - kLeftPadX - 48.0F;
        const float switch_cy = row.center_y();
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
            Rect{row.x + row.w - kLeftPadX - 22.0F, switch_cy - 12.0F, 24.0F, 24.0F},
            IconKind::trash,
            [&bridge, id = r.id, toast_fn = ctx.on_show_toast]() {
              bridge.delete_routine(id);
              if (toast_fn) {
                toast_fn("Trigger deleted");
              }
            },
            "Delete",
            false,
            13.0F);

        ctx.dl.divider(row.x + kLeftPadX,
                       row.y + row.h - 1.0F,
                       std::max(0.0F, row.w - kLeftPadX * 2.0F),
                       th.line_soft,
                       1.0F);
      }

      ly += kRowH;
    }
  }

  ly += 16.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(ly - left_start_y, trig_vp.h);
  ctx.register_scroll_region(trig_vp, &state.scroll);
  draw_scrollbar(ctx, trig_vp, state.scroll, kRoutinesScrollId);

  // Full-height 1px vertical hairline separating Triggers and Reminders
  ctx.dl.vdivider(divider_x, area.y, area.h, th.line, 1.0F);

  // -------------------------------------------------------------------------
  // Right Pane (44%): Reminders
  // -------------------------------------------------------------------------
  if (right_pane.w <= 40.0F) {
    return;
  }

  ctx.dl.rect(right_pane, 0.0F, th.sidebar);

  constexpr float kRightPadX = 20.0F;
  const auto open_reminders = static_cast<std::size_t>(
      std::ranges::count_if(snap.reminders, [](const ReminderView& rem) { return !rem.completed; }));
  draw_pane_sub_header(ctx,
                       Rect{right_pane.x, right_pane.y, right_pane.w, kPaneHeaderHeight},
                       "Reminders",
                       std::format("{} open", open_reminders),
                       kRightPadX);

  // Compact inline quick-add area
  const float qa_x = right_pane.x + kRightPadX;
  const float qa_w = std::max(80.0F, right_pane.w - kRightPadX * 2.0F);
  float qy = right_pane.y + kPaneHeaderHeight + 12.0F;

  draw_text_box(
      ctx,
      Rect{qa_x, qy, qa_w, 32.0F},
      state.reminder_title,
      kReminderTitleEditorId,
      "Remind me…",
      ctx.active_focus_id == kReminderTitleEditorId,
      [on_set_focus]() {
        if (on_set_focus) {
          on_set_focus(kReminderTitleEditorId);
        }
      },
      type::ui);
  qy += 40.0F;

  constexpr std::array<std::string_view, 3> kDelayLabels{"+30m", "+2h", "Tomorrow"};
  constexpr float kAddBtnW = 64.0F;
  const float delay_w = std::min(228.0F, std::max(140.0F, qa_w - kAddBtnW - 10.0F));
  draw_segmented_control(
      ctx,
      Rect{qa_x, qy, delay_w, 28.0F},
      kDelayLabels,
      std::clamp(state.reminder_delay_idx, 0, 2),
      [&state](int idx) { state.reminder_delay_idx = idx; },
      type::label);

  const bool can_add_rem = !trim_copy(state.reminder_title.text()).empty();
  draw_button(
      ctx,
      Rect{qa_x + qa_w - kAddBtnW, qy, kAddBtnW, 28.0F},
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
          toast_fn("Reminder added");
        }
      },
      std::nullopt,
      can_add_rem);

  const float rem_list_top = qy + 28.0F + 12.0F;
  ctx.dl.divider(right_pane.x, rem_list_top - 1.0F, right_pane.w, th.line_soft, 1.0F);

  const Rect rem_vp{right_pane.x,
                    rem_list_top,
                    right_pane.w,
                    std::max(0.0F, right_pane.y + right_pane.h - rem_list_top)};
  state.reminders_scroll.step(ctx.dt_sec);
  ctx.push_clip(rem_vp);

  float ry = rem_vp.y - state.reminders_scroll.scroll_y;
  const float right_start_y = ry;

  if (snap.reminders.empty()) {
    ctx.atlas.draw_text(ctx.dl, rem_vp.x + kRightPadX, ry + 18.0F, "No reminders", type::ui, th.muted);
    ry += 48.0F;
  } else {
    constexpr float kRemRowH = 54.0F;
    for (std::size_t i = 0U; i < snap.reminders.size(); ++i) {
      const ReminderView& rem = snap.reminders[i];
      const Rect row{rem_vp.x, ry, rem_vp.w, kRemRowH};

      if (ry + kRemRowH >= rem_vp.y - 4.0F && ry <= rem_vp.y + rem_vp.h + 4.0F) {
        const bool row_hov = ctx.is_hovered(row);
        if (row_hov) {
          ctx.dl.rect(row, 0.0F, th.sidebar_hover);
        }

        const Rect cb_rect{row.x + kRightPadX, row.center_y() - 8.5F, 17.0F, 17.0F};
        if (rem.completed) {
          ctx.dl.rect(cb_rect, 4.5F, th.accent);
          ctx.dl.icon(IconKind::check, cb_rect.center_x(), cb_rect.center_y(), 10.5F, th.on_accent);
        } else {
          ctx.dl.rect(cb_rect, 4.5F, th.surface, row_hov ? th.accent : th.line_strong, 1.3F);
        }

        ctx.add_hit(
            Rect{row.x, row.y, std::max(40.0F, row.w - kRightPadX - 28.0F), row.h},
            [&bridge, id = rem.id, next = !rem.completed]() { bridge.toggle_reminder(id, next); },
            CursorKind::pointer);

        const float text_x = cb_rect.x + cb_rect.w + 10.0F;
        const float text_max_w = std::max(40.0F, row.w - (text_x - row.x) - kRightPadX - 28.0F);
        const float drawn_tw = ctx.atlas.draw_text_ellipsis(ctx.dl,
                                                            text_x,
                                                            row.y + 9.0F,
                                                            text_max_w,
                                                            rem.title,
                                                            type::ui,
                                                            rem.completed ? th.muted : th.text,
                                                            rem.completed ? FontStyle::regular : FontStyle::medium);
        if (rem.completed) {
          ctx.dl.divider(text_x, row.y + 18.5F, std::min(drawn_tw, text_max_w), th.muted, 1.0F);
        }

        const std::string due = format_due_label(rem.due_at_ms, rem.completed);
        const Color due_col = (due == "Overdue") ? th.red : th.muted;
        ctx.atlas.draw_text(ctx.dl, text_x, row.y + 29.0F, due, type::meta, due_col, FontStyle::regular);

        draw_icon_button(
            ctx,
            Rect{row.x + row.w - kRightPadX - 22.0F, row.center_y() - 12.0F, 24.0F, 24.0F},
            IconKind::trash,
            [&bridge, id = rem.id, toast_fn = ctx.on_show_toast]() {
              bridge.delete_reminder(id);
              if (toast_fn) {
                toast_fn("Reminder deleted");
              }
            },
            "Delete",
            false,
            13.0F);

        ctx.dl.divider(row.x + kRightPadX,
                       row.y + row.h - 1.0F,
                       std::max(0.0F, row.w - kRightPadX * 2.0F),
                       th.line_soft,
                       1.0F);
      }

      ry += kRemRowH;
    }
  }

  ry += 16.0F;
  ctx.pop_clip();

  state.reminders_scroll.set_bounds(ry - right_start_y, rem_vp.h);
  ctx.register_scroll_region(rem_vp, &state.reminders_scroll);
  draw_scrollbar(ctx, rem_vp, state.reminders_scroll, kRemindersScrollId);
}

// ---------------------------------------------------------------------------
// 3. Workspace Files Sub-View (Full-Height Split below Unified 48px Files Hub)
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

  // Draggable vertical splitter (190..420px left tree, default 264px)
  const float min_tree = std::min(190.0F, area.w * 0.35F);
  const float max_tree = std::max(min_tree, std::min(420.0F, area.w - 260.0F));
  float cur_tree_w = std::clamp(state.tree_width, min_tree, max_tree);
  float splitter_x = std::round(area.x + cur_tree_w);
  Rect gutter{splitter_x - 3.0F, area.y, 6.0F, area.h};

  bool splitter_dragging = (ctx.active_drag_id == kFilesSplitterId);
  bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      cur_tree_w = std::clamp(ctx.mouse_x - area.x, min_tree, max_tree);
      state.tree_width = cur_tree_w;
      splitter_x = std::round(area.x + cur_tree_w);
      gutter = Rect{splitter_x - 3.0F, area.y, 6.0F, area.h};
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

  const Rect tree_pane{area.x, area.y, std::max(40.0F, splitter_x - area.x), area.h};
  const Rect preview_pane{splitter_x + 1.0F, area.y, std::max(0.0F, area.x + area.w - (splitter_x + 1.0F)), area.h};

  // -------------------------------------------------------------------------
  // Left Pane: Compact Filter Input + Crisp File Tree
  // -------------------------------------------------------------------------
  ctx.dl.rect(tree_pane, 0.0F, th.sidebar);

  constexpr float kFilterPad = 10.0F;
  const Rect filter_box{tree_pane.x + kFilterPad,
                        tree_pane.y + kFilterPad,
                        std::max(40.0F, tree_pane.w - kFilterPad * 2.0F - 3.0F),
                        30.0F};
  draw_search_input(ctx,
                    filter_box,
                    state.filter_editor,
                    kFilesFilterEditorId,
                    "Filter…",
                    ctx.active_focus_id == kFilesFilterEditorId,
                    [on_set_focus]() {
                      if (on_set_focus) {
                        on_set_focus(kFilesFilterEditorId);
                      }
                    });

  const float tree_list_y = filter_box.y + filter_box.h + kFilterPad;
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
      if (entry.is_dir || !contains_icase(entry.rel_path, filter_q)) {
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
                                 snap.workspace_files.empty() ? "No files" : "No matching files",
                                 type::ui,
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
          size_w = ctx.atlas.measure_text(size_str, type::meta, FontStyle::regular) + 8.0F;
        }

        const std::string_view label = filtering ? std::string_view{entry.rel_path} : std::string_view{entry.name};
        const Color text_col = selected ? th.selected_text : (entry.is_dir ? th.subtext : th.text);
        const FontStyle style = (selected || entry.is_dir) ? FontStyle::medium : FontStyle::regular;

        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       ix + 18.0F,
                                       row_r.y,
                                       row_r.h,
                                       label,
                                       type::label,
                                       text_col,
                                       style,
                                       std::max(24.0F, row_r.x + row_r.w - (ix + 18.0F) - size_w - 6.0F),
                                       true);

        if (!entry.is_dir) {
          ctx.atlas
              .draw_text_centered_y(ctx.dl, row_r.x + row_r.w - size_w, row_r.y, row_r.h, size_str, type::meta, th.muted);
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
  // Right Pane: Clean 38px Path Sub-Bar + Document / Syntax Code Viewer
  // -------------------------------------------------------------------------
  if (preview_pane.w > 40.0F) {
    if (state.selected_path.empty()) {
      const std::string_view hint = "No file selected";
      const float hw = ctx.atlas.measure_text(hint, type::ui, FontStyle::regular);
      ctx.atlas.draw_text(ctx.dl,
                          preview_pane.center_x() - hw * 0.5F,
                          preview_pane.center_y() - 6.0F,
                          hint,
                          type::ui,
                          th.muted);
    } else {
      const Rect phead{preview_pane.x, preview_pane.y, preview_pane.w, kSubBarHeight};
      ctx.dl.rect(phead, 0.0F, th.bg);

      constexpr float kCopyBtnW = 72.0F;
      const float trunc_w = state.cached_truncated ? 92.0F : 0.0F;
      const float right_reserve = kCopyBtnW + trunc_w + 26.0F;

      ctx.dl.icon(lang.is_markdown ? IconKind::book : IconKind::file_code,
                  phead.x + 20.0F,
                  phead.center_y(),
                  13.5F,
                  th.muted);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     phead.x + 34.0F,
                                     phead.y,
                                     phead.h,
                                     state.selected_path,
                                     type::ui,
                                     th.text,
                                     FontStyle::medium,
                                     std::max(40.0F, phead.w - 34.0F - right_reserve),
                                     true);

      const float copy_x = phead.x + phead.w - 14.0F - kCopyBtnW;
      draw_button(
          ctx,
          Rect{copy_x, phead.y + (kSubBarHeight - 26.0F) * 0.5F, kCopyBtnW, 26.0F},
          "Copy",
          ButtonVariant::secondary,
          [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, content = state.cached_content]() {
            if (copy_fn) {
              copy_fn(content);
            }
            if (toast_fn) {
              toast_fn("Copied");
            }
          },
          IconKind::copy);

      if (state.cached_truncated && phead.w > 360.0F) {
        draw_badge(ctx, copy_x - 86.0F, phead.center_y() - 9.0F, "32 KB cap", th.amber_soft, th.amber, type::meta);
      }

      ctx.dl.divider(phead.x, phead.y + kSubBarHeight - 1.0F, phead.w, th.line, 1.0F);

      const Rect pvp{preview_pane.x,
                     phead.y + kSubBarHeight,
                     preview_pane.w,
                     std::max(0.0F, preview_pane.h - kSubBarHeight)};
      state.preview_scroll.step(ctx.dt_sec);
      ctx.push_clip(pvp);

      float content_h = 0.0F;

      if (state.cached_content.empty()) {
        ctx.atlas.draw_text(ctx.dl, pvp.x + 24.0F, pvp.y + 20.0F, "Empty file", type::ui, th.muted, FontStyle::italic);
        content_h = 56.0F;
      } else if (lang.is_markdown) {
        const float md_pad = std::clamp(pvp.w * 0.045F, 24.0F, 40.0F);
        const float md_w = std::min(820.0F, std::max(120.0F, pvp.w - md_pad * 2.0F - 12.0F));
        const float md_x = pvp.x + md_pad;
        const float md_y = pvp.y + 20.0F - state.preview_scroll.scroll_y;
        md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
        md_style.soft_break_as_newline = false;
        const float rendered_h = md::render_markdown(
            ctx, md_cache, state.cached_content, md_style, md_x, md_y, md_w, md::PaintOptions{.doc_key = widget_id("files.md", widget_id(state.selected_path))});
        content_h = rendered_h + 44.0F;
      } else {
        constexpr float kCodeFontSize = type::code;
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
          const float num_w = ctx.atlas.measure_text(line_num, type::meta, FontStyle::mono);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         pvp.x + kGutterW - 10.0F - num_w,
                                         line_y,
                                         kLineH,
                                         line_num,
                                         type::meta,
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

  if (splitter_hovered || splitter_dragging) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, area.y, 2.0F, area.h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, area.y, area.h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

// ---------------------------------------------------------------------------
// 4. Settings View (Unified 48px Header, Strict 5-Category Partitioning)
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

  // Left Category Sidebar (212px) + Right Content Canvas
  const float sidebar_w = area.w >= 720.0F ? 212.0F : std::clamp(area.w * 0.28F, 160.0F, 212.0F);
  const Rect sidebar{area.x, area.y, sidebar_w, area.h};
  const Rect content_pane{area.x + sidebar_w + 1.0F, area.y, std::max(0.0F, area.w - sidebar_w - 1.0F), area.h};

  ctx.dl.rect(sidebar, 0.0F, th.sidebar);
  ctx.dl.vdivider(sidebar.x + sidebar.w, sidebar.y, sidebar.h, th.line, 1.0F);

  // Unified 48px Sidebar Header
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 sidebar.x + 20.0F,
                                 sidebar.y,
                                 kHeaderBarHeight,
                                 "Settings",
                                 type::title,
                                 th.text,
                                 FontStyle::semibold);
  ctx.dl.divider(sidebar.x, sidebar.y + kHeaderBarHeight - 1.0F, sidebar.w, th.line, 1.0F);

  struct CategorySpec {
    IconKind icon;
    std::string_view label;
  };
  constexpr std::array<CategorySpec, 5> kCategories{{
      {.icon = IconKind::sun, .label = "General"},
      {.icon = IconKind::sparkles, .label = "Models"},
      {.icon = IconKind::shield, .label = "Permissions"},
      {.icon = IconKind::folder, .label = "Workspace"},
      {.icon = IconKind::sliders, .label = "Shortcuts"},
  }};

  const int active_cat = std::clamp(state.active_category, 0, static_cast<int>(kCategories.size()) - 1);
  state.active_category = active_cat;

  float nav_y = sidebar.y + kHeaderBarHeight + 10.0F;
  constexpr float kNavH = 34.0F;
  constexpr float kNavGap = 3.0F;
  for (std::size_t i = 0U; i < kCategories.size(); ++i) {
    const int idx = static_cast<int>(i);
    const Rect row{sidebar.x + 10.0F, nav_y, sidebar.w - 20.0F, kNavH};
    const bool active = (idx == active_cat);
    const bool hovered = ctx.is_hovered(row);

    if (active) {
      ctx.dl.rect(row, 8.0F, th.selected);
    } else if (hovered) {
      ctx.dl.rect(row, 8.0F, th.sidebar_hover);
    }

    const Color icon_col = active ? th.accent : (hovered ? th.text : th.muted);
    const Color text_col = active ? th.selected_text : (hovered ? th.text : th.subtext);
    const FontStyle style = active ? FontStyle::semibold : FontStyle::medium;

    ctx.dl.icon(kCategories[i].icon, row.x + 15.0F, row.center_y(), 14.5F, icon_col);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   row.x + 32.0F,
                                   row.y,
                                   row.h,
                                   kCategories[i].label,
                                   type::ui,
                                   text_col,
                                   style,
                                   std::max(40.0F, row.w - 40.0F),
                                   true);

    ctx.add_hit(
        row,
        [&state, idx]() {
          if (state.active_category != idx) {
            state.active_category = idx;
            state.scroll.scroll_to(0.0F, true);
          }
        },
        CursorKind::pointer);
    nav_y += kNavH + kNavGap;
  }

  // -------------------------------------------------------------------------
  // Right Content Canvas (Unified 48px Header + Left-Aligned max 680px Body)
  // -------------------------------------------------------------------------
  if (content_pane.w <= 40.0F) {
    return;
  }

  const float pad_x = std::clamp(content_pane.w * 0.045F, 28.0F, 44.0F);
  const float col_w = std::min(680.0F, std::max(240.0F, content_pane.w - pad_x * 2.0F - 12.0F));
  const float col_x = content_pane.x + pad_x;

  // Unified 48px Right Header aligned pixel-for-pixel with the sidebar hairline
  const Rect right_hdr{content_pane.x, content_pane.y, content_pane.w, kHeaderBarHeight};
  ctx.dl.rect(right_hdr, 0.0F, th.bg);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 col_x,
                                 right_hdr.y,
                                 right_hdr.h,
                                 kCategories[static_cast<std::size_t>(active_cat)].label,
                                 type::title,
                                 th.text,
                                 FontStyle::semibold);
  ctx.dl.divider(right_hdr.x, right_hdr.y + right_hdr.h - 1.0F, right_hdr.w, th.line, 1.0F);

  const Rect body_vp{content_pane.x,
                     content_pane.y + kHeaderBarHeight,
                     content_pane.w,
                     std::max(0.0F, content_pane.h - kHeaderBarHeight)};
  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(body_vp);

  float y = body_vp.y + 24.0F - state.scroll.scroll_y;
  const float start_y = y;

  if (active_cat == 0) {
    // Category 0: General (Appearance & UI ONLY)
    const bool wide_tiles = col_w >= 500.0F;
    constexpr float kTileW = 148.0F;
    constexpr float kTileH = 96.0F;
    constexpr float kTileGap = 12.0F;
    const float tiles_total_w = kTileW * 2.0F + kTileGap;

    if (wide_tiles) {
      ctx.atlas.draw_text(ctx.dl, col_x, y + 10.0F, "Theme", type::ui, th.text, FontStyle::medium);
      const float tiles_x = col_x + col_w - tiles_total_w;
      draw_theme_preview_tile(ctx,
                              Rect{tiles_x, y, kTileW, kTileH},
                              false,
                              !cbs.dark_mode,
                              "Light",
                              [cb = cbs.on_set_dark_mode, toast_fn = ctx.on_show_toast]() {
                                if (cb) {
                                  cb(false);
                                }
                                if (toast_fn) {
                                  toast_fn("Light theme");
                                }
                              });
      draw_theme_preview_tile(ctx,
                              Rect{tiles_x + kTileW + kTileGap, y, kTileW, kTileH},
                              true,
                              cbs.dark_mode,
                              "Dark",
                              [cb = cbs.on_set_dark_mode, toast_fn = ctx.on_show_toast]() {
                                if (cb) {
                                  cb(true);
                                }
                                if (toast_fn) {
                                  toast_fn("Dark theme");
                                }
                              });
      y += kTileH + 18.0F;
    } else {
      ctx.atlas.draw_text(ctx.dl, col_x, y, "Theme", type::ui, th.text, FontStyle::medium);
      y += 24.0F;
      const float tile_w = std::min(kTileW, (col_w - kTileGap) * 0.5F);
      draw_theme_preview_tile(ctx,
                              Rect{col_x, y, tile_w, kTileH},
                              false,
                              !cbs.dark_mode,
                              "Light",
                              [cb = cbs.on_set_dark_mode, toast_fn = ctx.on_show_toast]() {
                                if (cb) {
                                  cb(false);
                                }
                                if (toast_fn) {
                                  toast_fn("Light theme");
                                }
                              });
      draw_theme_preview_tile(ctx,
                              Rect{col_x + tile_w + kTileGap, y, tile_w, kTileH},
                              true,
                              cbs.dark_mode,
                              "Dark",
                              [cb = cbs.on_set_dark_mode, toast_fn = ctx.on_show_toast]() {
                                if (cb) {
                                  cb(true);
                                }
                                if (toast_fn) {
                                  toast_fn("Dark theme");
                                }
                              });
      y += kTileH + 16.0F;
    }
    ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);

    draw_settings_toggle_row(ctx,
                             col_x,
                             y,
                             col_w,
                             "Mascot animations",
                             cbs.animate_companions,
                             [cb = cbs.on_set_animate](bool next) {
                               if (cb) {
                                 cb(next);
                               }
                             });

    draw_settings_toggle_row(ctx,
                             col_x,
                             y,
                             col_w,
                             "Right inspector",
                             cbs.inspector_visible,
                             [cb = cbs.on_set_inspector_visible](bool next) {
                               if (cb) {
                                 cb(next);
                               }
                             });

    draw_settings_toggle_row(
        ctx,
        col_x,
        y,
        col_w,
        "Notification sounds",
        snap.settings.sound_notifications,
        [&bridge](bool next) { bridge.set_sound_notifications(next); },
        false);
  } else if (active_cat == 1) {
    // Category 1: Models (ALL model & context settings strictly here)
    draw_settings_model_picker(ctx, bridge, snap, col_x, y, col_w);

    constexpr float kRowH = 52.0F;
    constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};
    const float seg_w = std::min(256.0F, col_w * 0.48F);
    ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kRowH, "Reasoning effort", type::ui, th.text, FontStyle::medium);
    draw_segmented_control(
        ctx,
        Rect{col_x + col_w - seg_w, y + (kRowH - 28.0F) * 0.5F, seg_w, 28.0F},
        kEffortLabels,
        effort_to_index(snap.settings.reasoning_effort),
        [&bridge, model = snap.settings.model_name](int idx) {
          bridge.set_model_and_effort(model, index_to_effort(idx));
        },
        type::label);
    y += kRowH;
    ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);

    const std::string ctx_val = format_context_window(snap.settings.context_budget);
    const float ctx_tw = ctx.atlas.measure_text(ctx_val, type::code, FontStyle::mono);
    ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kRowH, "Context window", type::ui, th.text, FontStyle::medium);
    ctx.atlas
        .draw_text_centered_y(ctx.dl, col_x + col_w - ctx_tw, y, kRowH, ctx_val, type::code, th.subtext, FontStyle::mono);
    y += kRowH;
    ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);

    draw_settings_toggle_row(ctx, col_x, y, col_w, "Auto-compact", snap.settings.auto_compact, [&bridge](bool next) {
      bridge.set_auto_compact(next);
    });

    const std::string provider_label =
        snap.demo_mode ? "Local Demo" : (snap.settings.provider_name.empty() ? "Live" : snap.settings.provider_name);
    const float prov_w = ctx.atlas.measure_text(provider_label, type::meta, FontStyle::medium) + 16.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kRowH, "Provider", type::ui, th.text, FontStyle::medium);
    draw_badge(ctx,
               col_x + col_w - prov_w,
               y + (kRowH - 21.0F) * 0.5F,
               provider_label,
               snap.demo_mode ? th.panel : th.green_soft,
               snap.demo_mode ? th.subtext : th.green,
               type::meta,
               snap.demo_mode ? std::optional<Color>{th.line} : std::nullopt);
    y += kRowH;
  } else if (active_cat == 2) {
    // Category 2: Permissions (ALL safety & approval settings strictly here)
    constexpr float kRowH = 54.0F;
    constexpr std::array<std::string_view, 3> kPolicyLabels{"Ask", "Allow", "Deny"};
    const float pol_w = std::min(198.0F, col_w * 0.42F);

    ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kRowH, "Default policy", type::ui, th.text, FontStyle::medium);
    draw_segmented_control(
        ctx,
        Rect{col_x + col_w - pol_w, y + (kRowH - 28.0F) * 0.5F, pol_w, 28.0F},
        kPolicyLabels,
        policy_to_index(snap.permission_policy),
        [&bridge, toast_fn = ctx.on_show_toast](int idx) {
          const std::string p = index_to_policy(idx);
          bridge.set_permission_policy(p);
          if (toast_fn) {
            toast_fn(std::format("Policy: {}", p));
          }
        },
        type::label);
    y += kRowH;
    ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);

    y += 22.0F;
    ctx.atlas.draw_text(ctx.dl, col_x, y, "Tool guards", type::label, th.muted, FontStyle::semibold);
    y += 22.0F;

    const bool is_allow = (snap.permission_policy == "allow");
    const bool is_deny = (snap.permission_policy == "deny");
    const std::string_view guard_label = is_allow ? "Allow" : (is_deny ? "Deny" : "Confirm");
    const Color guard_bg = is_allow ? th.green_soft : (is_deny ? th.red_soft : th.amber_soft);
    const Color guard_fg = is_allow ? th.green : (is_deny ? th.red : th.amber);
    const float guard_pill_w = ctx.atlas.measure_text(guard_label, type::meta, FontStyle::medium) + 16.0F;

    constexpr std::array<std::string_view, 3> kToolGuards{"FileWrite", "FileEdit", "ShellExec"};
    constexpr float kGuardH = 46.0F;
    for (std::size_t i = 0U; i < kToolGuards.size(); ++i) {
      if (i > 0U) {
        ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);
      }
      ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kGuardH, kToolGuards[i], type::ui, th.text, FontStyle::mono);
      draw_badge(ctx,
                 col_x + col_w - guard_pill_w,
                 y + (kGuardH - 20.0F) * 0.5F,
                 guard_label,
                 guard_bg,
                 guard_fg,
                 type::meta);
      y += kGuardH;
    }
  } else if (active_cat == 3) {
    // Category 3: Workspace
    struct WorkspaceRow {
      std::string_view key;
      std::string value;
    };
    const std::array<WorkspaceRow, 4> rows{{
        {"Directory", snap.workspace_path.empty() ? "." : snap.workspace_path},
        {"Database", snap.state_dir.empty() ? "In-memory" : snap.state_dir},
        {"Runtime",
         std::format("{} · {} threads",
                     snap.demo_mode ? "Local Demo" : snap.computer.connection_mode,
                     std::max(1U, snap.computer.worker_threads))},
        {"Renderer", cbs.gpu_name.empty() ? "Vulkan" : cbs.gpu_name},
    }};

    constexpr float kRowH = 48.0F;
    constexpr float kKeyW = 124.0F;
    for (std::size_t i = 0U; i < rows.size(); ++i) {
      if (i > 0U) {
        ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);
      }
      const auto& r = rows[i];
      ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kRowH, r.key, type::ui, th.subtext, FontStyle::medium);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     col_x + kKeyW,
                                     y,
                                     kRowH,
                                     r.value,
                                     type::code,
                                     th.text,
                                     FontStyle::mono,
                                     std::max(40.0F, col_w - kKeyW - 34.0F),
                                     true);
      draw_icon_button(
          ctx,
          Rect{col_x + col_w - 26.0F, y + (kRowH - 26.0F) * 0.5F, 26.0F, 26.0F},
          IconKind::copy,
          [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, val = r.value]() {
            if (copy_fn) {
              copy_fn(val);
            }
            if (toast_fn) {
              toast_fn("Copied");
            }
          },
          "Copy",
          false,
          13.0F);
      y += kRowH;
    }

    ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);
    y += 20.0F;

    draw_button(
        ctx,
        Rect{col_x, y, 92.0F, 30.0F},
        "Reload",
        ButtonVariant::secondary,
        [&bridge, toast_fn = ctx.on_show_toast]() {
          bridge.refresh_workspace_files();
          bridge.refresh_usage();
          if (toast_fn) {
            toast_fn("Workspace reloaded");
          }
        },
        IconKind::refresh);
    y += 38.0F;
  } else {
    // Category 4: Shortcuts (Clean 2-column hairline table)
    struct ShortcutSpec {
      std::string_view label;
      std::array<std::string_view, 3> keys;
      std::size_t key_count;
    };
    constexpr std::array<ShortcutSpec, 11> kShortcuts{{
        {"Chats", {"Ctrl", "1", ""}, 2U},
        {"Tasks", {"Ctrl", "2", ""}, 2U},
        {"Agents", {"Ctrl", "3", ""}, 2U},
        {"Usage", {"Ctrl", "4", ""}, 2U},
        {"Files", {"Ctrl", "5", ""}, 2U},
        {"Settings", {"Ctrl", ",", ""}, 2U},
        {"Sidebar", {"Ctrl", "B", ""}, 2U},
        {"Inspector", {"Ctrl", "I", ""}, 2U},
        {"Search", {"Ctrl", "K", ""}, 2U},
        {"Theme", {"Ctrl", "Shift", "T"}, 3U},
        {"Close", {"Esc", "", ""}, 1U},
    }};

    constexpr float kKeyRowH = 42.0F;
    for (std::size_t i = 0U; i < kShortcuts.size(); ++i) {
      if (i > 0U) {
        ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);
      }
      const auto& sc = kShortcuts[i];
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     col_x,
                                     y,
                                     kKeyRowH,
                                     sc.label,
                                     type::ui,
                                     th.text,
                                     FontStyle::medium,
                                     std::max(60.0F, col_w - 170.0F),
                                     true);
      draw_keycap_combo(ctx,
                        col_x + col_w,
                        y + kKeyRowH * 0.5F,
                        std::span<const std::string_view>{sc.keys.data(), sc.key_count});
      y += kKeyRowH;
    }
  }

  y += 28.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(y - start_y + 24.0F, body_vp.h);
  ctx.register_scroll_region(body_vp, &state.scroll);
  draw_scrollbar(ctx, body_vp, state.scroll, kSettingsScrollId);
}

}  // namespace orangutan::vkui
