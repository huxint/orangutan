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

constexpr float kBarHeight = kTopBarHeight;  // 52px architectural top chrome across all workspace views.

// Globally unique widget IDs across workspace views.
constexpr std::uint64_t kMemScrollId = widget_id("view.memory.scroll");
constexpr std::uint64_t kMemListScrollId = widget_id("view.memory.list_scroll");
constexpr std::uint64_t kMemSplitterId = widget_id("view.memory.splitter");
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

  // Miniature window canvas (rail + sidebar + chat stream with bubbles + composer).
  const Rect win{tile.x + 6.0F, tile.y + 6.0F, tile.w - 12.0F, tile.h - 34.0F};
  ctx.dl.rect(win, 5.0F, pt.bg, pt.line, 1.0F);

  ctx.push_clip(win.inset(1.0F, 1.0F));
  const float rail_w = 13.0F;
  const float sb_w = 34.0F;
  ctx.dl.rect(Rect{win.x, win.y, rail_w, win.h}, 0.0F, pt.rail);
  ctx.dl.vdivider(win.x + rail_w, win.y, win.h, pt.line, 1.0F);

  // Mini logo mark + 3 rail dots
  ctx.dl.rect(Rect{win.x + 3.5F, win.y + 4.5F, 6.0F, 6.0F}, 2.0F, pt.accent);
  ctx.dl.rect(Rect{win.x + 4.5F, win.y + 15.0F, 4.0F, 3.0F}, 1.5F, pt.accent.with_alpha(0.75F));
  ctx.dl.rect(Rect{win.x + 4.5F, win.y + 22.0F, 4.0F, 3.0F}, 1.5F, pt.muted.with_alpha(0.55F));
  ctx.dl.rect(Rect{win.x + 4.5F, win.y + 29.0F, 4.0F, 3.0F}, 1.5F, pt.muted.with_alpha(0.55F));

  // Mini conversation sidebar
  const float sb_x = win.x + rail_w + 1.0F;
  ctx.dl.rect(Rect{sb_x, win.y, sb_w, win.h}, 0.0F, pt.sidebar);
  ctx.dl.vdivider(sb_x + sb_w, win.y, win.h, pt.line, 1.0F);
  ctx.dl.rect(Rect{sb_x + 4.0F, win.y + 7.0F, sb_w - 8.0F, 9.0F}, 3.0F, pt.selected);
  ctx.dl.rect(Rect{sb_x + 7.0F, win.y + 10.5F, 16.0F, 2.2F}, 1.0F, pt.accent);
  ctx.dl.rect(Rect{sb_x + 6.0F, win.y + 21.0F, 20.0F, 2.2F}, 1.0F, pt.line_strong);
  ctx.dl.rect(Rect{sb_x + 6.0F, win.y + 28.0F, 15.0F, 2.2F}, 1.0F, pt.line_strong);
  ctx.dl.rect(Rect{sb_x + 6.0F, win.y + 35.0F, 18.0F, 2.2F}, 1.0F, pt.line_strong);

  // Mini chat stream
  const float chat_x = sb_x + sb_w + 1.0F;
  const float chat_w = std::max(10.0F, win.x + win.w - chat_x);
  ctx.dl.divider(chat_x, win.y + 10.0F, chat_w, pt.line_soft, 1.0F);
  ctx.dl.rect(Rect{chat_x + 5.0F, win.y + 4.0F, 22.0F, 2.5F}, 1.0F, pt.subtext.with_alpha(0.65F));

  // Agent bubble, user indigo bubble, reply bubble, bottom composer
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

  // Footer strip: icon + label + active radio check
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
                                 12.0F,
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
  constexpr float kFontPt = 11.0F;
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
      const float plus_tw = ctx.atlas.measure_text("+", 11.0F, FontStyle::regular);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cursor_right - kPlusW + (kPlusW - plus_tw) * 0.5F,
                                     center_y - kCapH * 0.5F,
                                     kCapH,
                                     "+",
                                     11.0F,
                                     th.muted,
                                     FontStyle::regular);
      cursor_right -= kPlusW;
    }
  }
}

void draw_settings_page_header(UiCtx& ctx,
                               float x,
                               float& y,
                               float w,
                               std::string_view title,
                               std::string_view desc,
                               std::string_view badge_text = {},
                               Color badge_bg = {},
                               Color badge_fg = {}) {
  const Theme& th = ctx.theme;
  float badge_w = 0.0F;
  if (!badge_text.empty()) {
    badge_w = ctx.atlas.measure_text(badge_text, 10.6F, FontStyle::medium) + 16.0F;
  }
  const bool show_badge = !badge_text.empty() && w > badge_w + 180.0F;

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               x,
                               y,
                               show_badge ? std::max(80.0F, w - badge_w - 12.0F) : w,
                               title,
                               20.0F,
                               th.text,
                               FontStyle::bold);
  if (show_badge) {
    draw_badge(ctx, x + w - badge_w, y + 3.0F, badge_text, badge_bg, badge_fg, 10.6F);
  }
  y += 28.0F;
  ctx.atlas.draw_text_ellipsis(ctx.dl, x, y, w, desc, 12.6F, th.muted, FontStyle::regular);
  y += 28.0F;
  ctx.dl.divider(x, y, w, th.line, 1.0F);
  y += 20.0F;
}

void draw_settings_group_label(UiCtx& ctx, float x, float& y, std::string_view label) {
  ctx.atlas.draw_text(ctx.dl, x, y, label, 12.2F, ctx.theme.subtext, FontStyle::semibold);
  y += 22.0F;
}

void draw_settings_toggle_row(UiCtx& ctx,
                              float x,
                              float& y,
                              float w,
                              std::string_view title,
                              std::string_view desc,
                              bool on,
                              std::function<void(bool)> on_toggle,
                              bool bottom_divider = true) {
  const Theme& th = ctx.theme;
  constexpr float kRowH = 56.0F;
  const float text_w = std::max(60.0F, w - 58.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 9.0F, text_w, title, 13.2F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 29.0F, text_w, desc, 11.8F, th.muted, FontStyle::regular);
  draw_toggle_row_switch(ctx, x + w - 18.0F, y + kRowH * 0.5F, on, std::move(on_toggle));

  y += kRowH;
  if (bottom_divider) {
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }
}

void draw_settings_model_picker_row(UiCtx& ctx,
                                    AgentBridge& bridge,
                                    const AgentSnapshot& snap,
                                    float x,
                                    float& y,
                                    float w,
                                    bool bottom_divider = true) {
  const Theme& th = ctx.theme;
  std::vector<std::string> models = snap.settings.available_models;
  if (models.empty()) {
    models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
  }
  if (!snap.settings.model_name.empty() && !std::ranges::contains(models, snap.settings.model_name)) {
    models.insert(models.begin(), snap.settings.model_name);
  }

  ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 8.0F, w, "Default Model", 13.2F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               x,
                               y + 27.0F,
                               w,
                               "Primary model assigned to new threads and lead companion reasoning.",
                               11.8F,
                               th.muted,
                               FontStyle::regular);

  float mx = x;
  float my = y + 50.0F;
  const ReasoningEffort cur_effort = snap.settings.reasoning_effort;
  for (const auto& model : models) {
    const float cw = std::ceil(ctx.atlas.measure_text(model, 11.8F, FontStyle::medium) + 22.0F);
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

  y = my + 28.0F + 14.0F;
  if (bottom_divider) {
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }
}

void draw_settings_effort_row(UiCtx& ctx,
                              AgentBridge& bridge,
                              const AgentSnapshot& snap,
                              float x,
                              float& y,
                              float w,
                              bool bottom_divider = true) {
  const Theme& th = ctx.theme;
  constexpr float kRowH = 56.0F;
  constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};
  const float seg_w = std::min(256.0F, w * 0.46F);
  const float text_w = std::max(60.0F, w - seg_w - 18.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 9.0F, text_w, "Reasoning Effort", 13.2F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               x,
                               y + 29.0F,
                               text_w,
                               "Thinking token budget allocated for complex tasks.",
                               11.8F,
                               th.muted,
                               FontStyle::regular);
  draw_segmented_control(
      ctx,
      Rect{x + w - seg_w, y + (kRowH - 30.0F) * 0.5F, seg_w, 30.0F},
      kEffortLabels,
      effort_to_index(snap.settings.reasoning_effort),
      [&bridge, model = snap.settings.model_name](int idx) {
        bridge.set_model_and_effort(model, index_to_effort(idx));
      },
      11.8F);

  y += kRowH;
  if (bottom_divider) {
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }
}

void draw_settings_permission_row(UiCtx& ctx,
                                  AgentBridge& bridge,
                                  const AgentSnapshot& snap,
                                  const SettingsCallbacks& cbs,
                                  float x,
                                  float& y,
                                  float w,
                                  bool show_pebble_callout,
                                  bool bottom_divider = true) {
  const Theme& th = ctx.theme;
  constexpr float kRowH = 56.0F;
  constexpr std::array<std::string_view, 3> kPolicyLabels{"Ask", "Allow", "Deny"};
  const float pol_w = std::min(198.0F, w * 0.40F);
  const float text_w = std::max(60.0F, w - pol_w - 18.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 9.0F, text_w, "Permission Policy", 13.2F, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               x,
                               y + 29.0F,
                               text_w,
                               "Default evaluation verdict for external tool effects.",
                               11.8F,
                               th.muted,
                               FontStyle::regular);
  draw_segmented_control(
      ctx,
      Rect{x + w - pol_w, y + (kRowH - 30.0F) * 0.5F, pol_w, 30.0F},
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
  y += kRowH;

  if (show_pebble_callout) {
    constexpr std::string_view kPebbleNote =
        "Pebble Guard intercepts external workspace writes, shell execution, and network mutations. "
        "In Ask mode, every risky effect pauses for your explicit Approve / Deny confirmation.";
    const float note_text_w = std::max(80.0F, w - 58.0F);
    const auto m = ctx.atlas.measure_wrapped(kPebbleNote, 11.6F, note_text_w, FontStyle::regular);
    const float box_h = std::max(40.0F, m.height + 16.0F);
    const Rect guard_box{x, y + 2.0F, w, box_h};
    ctx.dl.rect(guard_box, 8.0F, th.panel, th.line_soft, 1.0F);
    draw_avatar_companion(ctx,
                          guard_box.x + 22.0F,
                          guard_box.center_y(),
                          24.0F,
                          CompanionId::pebble,
                          CompanionMood::guarding,
                          cbs.animate_companions);
    ctx.atlas
        .draw_wrapped(ctx.dl, guard_box.x + 44.0F, guard_box.y + 8.0F, kPebbleNote, 11.6F, th.subtext, note_text_w);
    y += box_h + 14.0F;
  }

  if (bottom_divider) {
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Memory & Handbook View (Apple Notes / Obsidian Master-Detail Split)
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

  // Filter matching notes up front so header badge & master list stay in sync.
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

  // Auto-select first matching note when selection is empty or filtered out.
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

  // Sleek 52px Top Header Bar: Title + count pill | Scope segmented control + New note button.
  const Rect header_rect{area.x, area.y, area.w, kBarHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  constexpr float kPadX = 20.0F;
  constexpr float kBtnW = 108.0F;
  constexpr float kBtnH = 30.0F;
  const float seg_w = area.w >= 640.0F ? 210.0F : 172.0F;
  const bool show_seg = area.w >= 480.0F;
  const float right_cluster_w = kBtnW + (show_seg ? (seg_w + 10.0F) : 0.0F);
  const float title_max_w = std::max(80.0F, area.w - kPadX * 2.0F - right_cluster_w - 16.0F);

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       area.x + kPadX,
                                                       header_rect.y,
                                                       header_rect.h,
                                                       "Memory & Handbook",
                                                       16.0F,
                                                       th.text,
                                                       FontStyle::semibold,
                                                       title_max_w,
                                                       true);

  const std::string count_txt = std::format("{} {}", matched.size(), matched.size() == 1U ? "note" : "notes");
  const float count_badge_w = ctx.atlas.measure_text(count_txt, 10.6F, FontStyle::medium) + 16.0F;
  if (title_w + 12.0F + count_badge_w <= title_max_w) {
    draw_badge(ctx,
               area.x + kPadX + title_w + 10.0F,
               header_rect.center_y() - 9.5F,
               count_txt,
               th.panel,
               th.muted,
               10.6F);
  }

  const float btn_x = area.x + area.w - kPadX - kBtnW;
  if (show_seg) {
    constexpr std::array<std::string_view, 3> kScopeFilters{"All", "Personal", "Shared"};
    draw_segmented_control(
        ctx,
        Rect{btn_x - 10.0F - seg_w, header_rect.y + (kBarHeight - kBtnH) * 0.5F, seg_w, kBtnH},
        kScopeFilters,
        std::clamp(state.scope_filter, 0, 2),
        [&state](int idx) { state.scope_filter = idx; },
        12.0F);
  }

  draw_button(
      ctx,
      Rect{btn_x, header_rect.y + (kBarHeight - kBtnH) * 0.5F, kBtnW, kBtnH},
      state.creating_note ? "Close" : "New note",
      state.creating_note ? ButtonVariant::secondary : ButtonVariant::primary,
      [&state, on_set_focus]() {
        state.creating_note = !state.creating_note;
        if (state.creating_note) {
          state.title_editor.clear();
          state.body_editor.clear();
          state.scroll.scroll_to(0.0F, true);
          if (on_set_focus) {
            on_set_focus(kMemTitleEditorId);
          }
        }
      },
      state.creating_note ? IconKind::close : IconKind::plus);

  ctx.dl.divider(area.x, area.y + kBarHeight - 1.0F, area.w, th.line, 1.0F);

  // Split Body with Draggable Vertical Splitter (240..440px left pane)
  const float split_y = area.y + kBarHeight;
  const float split_h = std::max(0.0F, area.h - kBarHeight);
  if (split_h <= 16.0F) {
    return;
  }

  const float min_left = std::min(240.0F, area.w * 0.36F);
  const float max_left = std::max(min_left, std::min(440.0F, area.w - 300.0F));
  float cur_left_w = std::clamp(state.left_width, min_left, max_left);
  float splitter_x = std::round(area.x + cur_left_w);
  Rect gutter{splitter_x - 3.0F, split_y, 6.0F, split_h};

  bool splitter_dragging = (ctx.active_drag_id == kMemSplitterId);
  bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      cur_left_w = std::clamp(ctx.mouse_x - area.x, min_left, max_left);
      state.left_width = cur_left_w;
      splitter_x = std::round(area.x + cur_left_w);
      gutter = Rect{splitter_x - 3.0F, split_y, 6.0F, split_h};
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

  const Rect left_pane{area.x, split_y, std::max(40.0F, splitter_x - area.x), split_h};
  const Rect right_pane{splitter_x + 1.0F, split_y, std::max(0.0F, area.x + area.w - (splitter_x + 1.0F)), split_h};

  // -------------------------------------------------------------------------
  // Left Pane: Inline Search + Compact Flat Hairline Note List
  // -------------------------------------------------------------------------
  ctx.dl.rect(left_pane, 0.0F, th.sidebar);

  constexpr float kSearchInset = 10.0F;
  const Rect search_rect{left_pane.x + kSearchInset,
                         left_pane.y + kSearchInset,
                         std::max(40.0F, left_pane.w - kSearchInset * 2.0F - 3.0F),
                         32.0F};
  draw_search_input(ctx,
                    search_rect,
                    state.search_editor,
                    kMemSearchEditorId,
                    "Search memory notes...",
                    ctx.active_focus_id == kMemSearchEditorId,
                    [on_set_focus]() {
                      if (on_set_focus) {
                        on_set_focus(kMemSearchEditorId);
                      }
                    });

  const float list_top = search_rect.y + search_rect.h + kSearchInset;
  ctx.dl.divider(left_pane.x, list_top - 1.0F, left_pane.w, th.line_soft, 1.0F);

  const Rect list_vp{left_pane.x,
                     list_top,
                     std::max(20.0F, left_pane.w - 3.0F),
                     std::max(0.0F, left_pane.y + left_pane.h - list_top)};
  state.list_scroll.step(ctx.dt_sec);
  ctx.push_clip(list_vp);

  constexpr float kNoteRowH = 66.0F;
  float ly = list_vp.y - state.list_scroll.scroll_y;
  const float list_start_y = ly;

  if (matched.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 list_vp.x + 16.0F,
                                 ly + 16.0F,
                                 std::max(40.0F, list_vp.w - 32.0F),
                                 snap.notes.empty() ? "No memory notes yet" : "No matching notes",
                                 12.5F,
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
        ctx.dl.circle(row_r.x + 18.0F, row_r.y + 21.5F, 3.4F, scope_col);

        const std::string_view scope_lbl = is_shared ? "Shared" : "Personal";
        const float scope_tw = ctx.atlas.measure_text(scope_lbl, 10.4F, FontStyle::medium);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       row_r.x + row_r.w - 14.0F - scope_tw,
                                       row_r.y + 11.0F,
                                       21.0F,
                                       scope_lbl,
                                       10.4F,
                                       scope_col.with_alpha(0.88F),
                                       FontStyle::medium);

        const float title_x = row_r.x + 28.0F;
        const float title_avail = std::max(32.0F, row_r.w - 28.0F - scope_tw - 24.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       title_x,
                                       row_r.y + 11.0F,
                                       21.0F,
                                       note.title,
                                       13.2F,
                                       selected ? th.selected_text : th.text,
                                       FontStyle::semibold,
                                       title_avail,
                                       true);

        const std::string preview = note.body.empty() ? "No body text" : flatten_preview(note.body);
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     title_x,
                                     row_r.y + 37.0F,
                                     std::max(32.0F, row_r.w - 42.0F),
                                     preview,
                                     11.8F,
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
  // Right Pane: Full-Height Markdown Reader or Inline New-Note Editor
  // -------------------------------------------------------------------------
  if (right_pane.w > 40.0F) {
    constexpr float kDetailHeaderH = 44.0F;
    constexpr float kDetailFooterH = 36.0F;
    const float pad_x = std::clamp(right_pane.w * 0.055F, 24.0F, 48.0F);
    const float doc_w = std::min(760.0F, std::max(180.0F, right_pane.w - pad_x * 2.0F - 10.0F));
    const float doc_x = right_pane.x + pad_x;

    if (state.creating_note) {
      const Rect dhead{right_pane.x, right_pane.y, right_pane.w, kDetailHeaderH};
      ctx.dl.rect(dhead, 0.0F, th.surface);
      ctx.dl.icon(IconKind::edit, dhead.x + 20.0F, dhead.center_y(), 14.0F, th.accent);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     dhead.x + 34.0F,
                                     dhead.y,
                                     dhead.h,
                                     "New Memory Note",
                                     13.2F,
                                     th.text,
                                     FontStyle::semibold);
      constexpr std::array<std::string_view, 2> kNewScopes{"Personal", "Shared"};
      const float scope_seg_w = std::min(168.0F, std::max(120.0F, dhead.w * 0.28F));
      draw_segmented_control(
          ctx,
          Rect{dhead.x + dhead.w - 16.0F - scope_seg_w, dhead.y + (kDetailHeaderH - 28.0F) * 0.5F, scope_seg_w, 28.0F},
          kNewScopes,
          std::clamp(state.new_scope_idx, 0, 1),
          [&state](int idx) { state.new_scope_idx = idx; },
          11.8F);
      ctx.dl.divider(dhead.x, dhead.y + kDetailHeaderH - 1.0F, dhead.w, th.line, 1.0F);

      const Rect body_vp{right_pane.x,
                         dhead.y + kDetailHeaderH,
                         right_pane.w,
                         std::max(0.0F, right_pane.h - kDetailHeaderH)};
      state.scroll.step(ctx.dt_sec);
      ctx.push_clip(body_vp);

      float ry = body_vp.y + 24.0F - state.scroll.scroll_y;
      const float start_ry = ry;

      ctx.atlas.draw_text(ctx.dl, doc_x, ry, "Title", 12.2F, th.subtext, FontStyle::medium);
      ry += 20.0F;
      draw_text_box(
          ctx,
          Rect{doc_x, ry, doc_w, 36.0F},
          state.title_editor,
          kMemTitleEditorId,
          "Note title (e.g. Architecture invariant or workflow preference)",
          ctx.active_focus_id == kMemTitleEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kMemTitleEditorId);
            }
          },
          13.2F);
      ry += 50.0F;

      ctx.atlas.draw_text(ctx.dl, doc_x, ry, "Markdown Content", 12.2F, th.subtext, FontStyle::medium);
      ry += 20.0F;
      const float body_h = std::clamp(body_vp.h - 210.0F, 160.0F, 380.0F);
      draw_text_box(
          ctx,
          Rect{doc_x, ry, doc_w, body_h},
          state.body_editor,
          kMemBodyEditorId,
          "Write Markdown content (supports **bold**, `code`, lists, tables, and links)...",
          ctx.active_focus_id == kMemBodyEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kMemBodyEditorId);
            }
          },
          13.2F);
      ry += body_h + 18.0F;

      const bool can_save = !trim_copy(state.title_editor.text()).empty();
      draw_button(
          ctx,
          Rect{doc_x + doc_w - 112.0F, ry, 112.0F, 32.0F},
          "Save Note",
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
      draw_button(ctx, Rect{doc_x + doc_w - 198.0F, ry, 78.0F, 32.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
        state.creating_note = false;
      });

      ry += 56.0F;
      ctx.pop_clip();

      state.scroll.set_bounds(ry - start_ry + 24.0F, body_vp.h);
      ctx.register_scroll_region(body_vp, &state.scroll);
      draw_scrollbar(ctx, body_vp, state.scroll, kMemScrollId);
    } else if (selected_note == nullptr) {
      ctx.push_clip(right_pane);
      const float cy = right_pane.y + right_pane.h * 0.44F;
      draw_avatar_companion(ctx,
                            right_pane.center_x(),
                            cy - 28.0F,
                            44.0F,
                            CompanionId::moss,
                            CompanionMood::idle,
                            true);
      const std::string_view empty_msg = snap.notes.empty()
                                             ? "No memory notes saved yet. Create a note to store durable preferences."
                                             : "No memory notes match the current search or scope filter.";
      const float mw = ctx.atlas.measure_text(empty_msg, 13.0F, FontStyle::regular);
      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   std::max(right_pane.x + 24.0F, right_pane.center_x() - mw * 0.5F),
                                   cy + 12.0F,
                                   std::max(80.0F, right_pane.w - 48.0F),
                                   empty_msg,
                                   13.0F,
                                   th.muted);
      ctx.pop_clip();
    } else {
      const MemoryNoteView& note = *selected_note;
      const bool is_shared = (note.scope == "shared");

      // Sleek 44px document toolbar header (mirrors Workspace Files preview header)
      const Rect dhead{right_pane.x, right_pane.y, right_pane.w, kDetailHeaderH};
      ctx.dl.rect(dhead, 0.0F, th.surface);

      const float scope_w = draw_badge(ctx,
                                       dhead.x + 18.0F,
                                       dhead.center_y() - 9.5F,
                                       is_shared ? "Shared" : "Personal",
                                       is_shared ? th.accent_soft : th.green_soft,
                                       is_shared ? th.accent : th.green,
                                       10.8F);

      constexpr float kCopyBtnW = 76.0F;
      const float right_reserve = kCopyBtnW + 48.0F;
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     dhead.x + 18.0F + scope_w + 10.0F,
                                     dhead.y,
                                     dhead.h,
                                     note.title,
                                     13.0F,
                                     th.subtext,
                                     FontStyle::medium,
                                     std::max(40.0F, dhead.w - (18.0F + scope_w + 10.0F) - right_reserve),
                                     true);

      const std::string copy_payload = note.body.empty() ? note.title : std::format("{}\n\n{}", note.title, note.body);
      draw_button(
          ctx,
          Rect{dhead.x + dhead.w - 14.0F - 30.0F - 8.0F - kCopyBtnW,
               dhead.y + (kDetailHeaderH - 28.0F) * 0.5F,
               kCopyBtnW,
               28.0F},
          "Copy",
          ButtonVariant::secondary,
          [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, copy_payload]() {
            if (copy_fn) {
              copy_fn(copy_payload);
            }
            if (toast_fn) {
              toast_fn("Copied note to clipboard");
            }
          },
          IconKind::copy);

      draw_icon_button(
          ctx,
          Rect{dhead.x + dhead.w - 14.0F - 28.0F, dhead.y + (kDetailHeaderH - 28.0F) * 0.5F, 28.0F, 28.0F},
          IconKind::trash,
          [&bridge, &state, id = note.id, scope = note.scope, toast_fn = ctx.on_show_toast]() {
            bridge.delete_memory_note(id, scope);
            if (state.selected_note_id == id) {
              state.selected_note_id.clear();
            }
            if (toast_fn) {
              toast_fn("Memory note deleted");
            }
          },
          "Delete note",
          false,
          14.0F);

      ctx.dl.divider(dhead.x, dhead.y + kDetailHeaderH - 1.0F, dhead.w, th.line, 1.0F);

      const bool show_footer = right_pane.h > 200.0F;
      const float footer_h = show_footer ? kDetailFooterH : 0.0F;
      const Rect reader_vp{right_pane.x,
                           dhead.y + kDetailHeaderH,
                           right_pane.w,
                           std::max(0.0F, right_pane.h - kDetailHeaderH - footer_h)};

      state.scroll.step(ctx.dt_sec);
      ctx.push_clip(reader_vp);

      float ry = reader_vp.y + 30.0F - state.scroll.scroll_y;
      const float start_ry = ry;

      const auto title_m =
          ctx.atlas.draw_wrapped(ctx.dl, doc_x, ry, note.title, 22.0F, th.text, doc_w, FontStyle::bold);
      ry += title_m.height + 16.0F;

      ctx.dl.divider(doc_x, ry, doc_w, th.line_soft, 1.0F);
      ry += 20.0F;

      if (note.body.empty()) {
        ctx.atlas.draw_text(ctx.dl, doc_x, ry, "No body text.", 14.0F, th.muted, FontStyle::italic);
        ry += 28.0F;
      } else {
        md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
        md_style.soft_break_as_newline = false;
        md_style.base_font_size = 14.2F;
        const float md_h = md::render_markdown(ctx, md_cache, note.body, md_style, doc_x, ry, doc_w);
        ry += md_h;
      }

      ry += 32.0F;
      ctx.pop_clip();

      state.scroll.set_bounds(ry - start_ry + 30.0F, reader_vp.h);
      ctx.register_scroll_region(reader_vp, &state.scroll);
      draw_scrollbar(ctx, reader_vp, state.scroll, kMemScrollId);

      // Pinned bottom SQLite FTS5 status bar anchoring the reader pane
      if (show_footer) {
        const Rect foot{right_pane.x, right_pane.y + right_pane.h - kDetailFooterH, right_pane.w, kDetailFooterH};
        ctx.dl.rect(foot, 0.0F, th.surface);
        ctx.dl.divider(foot.x, foot.y, foot.w, th.line_soft, 1.0F);

        ctx.dl.icon(IconKind::memory, foot.x + 20.0F, foot.center_y(), 13.0F, th.muted);
        const std::string_view scope_meta =
            is_shared ? "Scope: shared · FTS5 indexed" : "Scope: personal · FTS5 indexed";
        const float meta_rw = ctx.atlas.measure_text(scope_meta, 11.0F, FontStyle::mono);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       foot.x + 33.0F,
                                       foot.y,
                                       foot.h,
                                       "Scoped SQLite FTS5 · Bilingual CJK substring recall",
                                       11.4F,
                                       th.muted,
                                       FontStyle::regular,
                                       std::max(80.0F, foot.w - meta_rw - 56.0F),
                                       true);
        if (foot.w > 400.0F) {
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         foot.x + foot.w - 18.0F - meta_rw,
                                         foot.y,
                                         foot.h,
                                         scope_meta,
                                         11.0F,
                                         th.muted,
                                         FontStyle::mono);
        }
      }
    }
  }

  // Draggable splitter visual + top-priority 6px ew_resize hit gutter.
  if (splitter_hovered || splitter_dragging) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, split_y, 2.0F, split_h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, split_y, split_h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

// ---------------------------------------------------------------------------
// 2. Routines & Scheduled Reminders View (Flush-Aligned 58/42 Split, Deduplicated)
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

  // Shared horizontal frame so Top Bar left/right edges lock 100% flush with the 2 columns below.
  const float outer_margin_x = std::clamp(area.w * 0.032F, 28.0F, 48.0F);
  const float content_w = std::min(1180.0F, std::max(280.0F, area.w - outer_margin_x * 2.0F));
  const float content_x = std::round(area.x + (area.w - content_w) * 0.5F);

  // Sleek 52px Top Header Bar with ONE primary "+ New trigger" action.
  const Rect header_rect{area.x, area.y, area.w, kBarHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  constexpr float kNewBtnW = 116.0F;
  constexpr float kNewBtnH = 30.0F;
  const float title_avail_w = std::max(80.0F, content_w - kNewBtnW - 16.0F);
  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       content_x,
                                                       header_rect.y,
                                                       header_rect.h,
                                                       "Routines & Schedule",
                                                       16.0F,
                                                       th.text,
                                                       FontStyle::semibold,
                                                       title_avail_w,
                                                       true);

  const float sub_x = content_x + title_w + 14.0F;
  const float sub_avail = content_x + title_avail_w - (sub_x + 12.0F);
  if (sub_avail > 140.0F) {
    ctx.dl.vdivider(sub_x, header_rect.center_y() - 7.0F, 14.0F, th.line_strong, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   sub_x + 12.0F,
                                   header_rect.y,
                                   header_rect.h,
                                   "Automated triggers, recurring sweeps & SQLite reminders",
                                   12.2F,
                                   th.muted,
                                   FontStyle::regular,
                                   sub_avail,
                                   true);
  }

  draw_button(
      ctx,
      Rect{content_x + content_w - kNewBtnW, header_rect.y + (kBarHeight - kNewBtnH) * 0.5F, kNewBtnW, kNewBtnH},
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

  ctx.dl.divider(area.x, area.y + kBarHeight - 1.0F, area.w, th.line, 1.0F);

  const Rect viewport{area.x, area.y + kBarHeight, area.w, std::max(0.0F, area.h - kBarHeight)};
  if (viewport.h <= 8.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);

  const bool two_col = content_w >= 720.0F;
  constexpr float kColGap = 24.0F;
  const float left_w = two_col ? std::round((content_w - kColGap) * 0.58F) : content_w;
  const float right_w = two_col ? (content_w - kColGap - left_w) : content_w;
  const float left_x = content_x;
  const float right_x = two_col ? (content_x + left_w + kColGap) : content_x;

  ctx.push_clip(viewport);

  const float origin_y = viewport.y + 24.0F - state.scroll.scroll_y;
  float left_y = origin_y;

  // -------------------------------------------------------------------------
  // Left Column (58%): Automation Routines (flat hairline-divided list)
  // -------------------------------------------------------------------------
  const auto active_routines =
      static_cast<std::size_t>(std::ranges::count_if(snap.routines, [](const RoutineView& r) { return r.enabled; }));
  const float left_title_w =
      ctx.atlas.draw_text(ctx.dl, left_x, left_y + 2.0F, "Automation Routines", 14.0F, th.text, FontStyle::semibold);
  draw_badge(ctx,
             left_x + left_title_w + 8.0F,
             left_y + 1.0F,
             std::format("{} active", active_routines),
             th.accent_soft,
             th.accent,
             10.5F);
  left_y += 30.0F;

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

    left_y += kFormH + 14.0F;
  }

  if (snap.routines.empty()) {
    const Rect empty_box{left_x, left_y, left_w, 76.0F};
    ctx.dl.rect(empty_box, 8.0F, th.surface, th.line, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_box.x + 16.0F,
                                   empty_box.y,
                                   empty_box.h,
                                   "No automation routines configured yet. Use \"New trigger\" above to add one.",
                                   12.6F,
                                   th.muted,
                                   FontStyle::regular,
                                   std::max(40.0F, empty_box.w - 32.0F),
                                   true);
    left_y += 86.0F;
  } else {
    constexpr float kRowPadX = 16.0F;
    constexpr float kRowPadY = 14.0F;
    constexpr float kIconWellW = 32.0F;
    constexpr float kRightCtrlW = 78.0F;
    const float text_w = std::max(80.0F, left_w - kRowPadX * 2.0F - kIconWellW - 14.0F - kRightCtrlW);

    std::vector<float> row_heights;
    row_heights.reserve(snap.routines.size());
    float total_h = 0.0F;
    for (const RoutineView& r : snap.routines) {
      const auto title_m = ctx.atlas.measure_wrapped(r.title, 13.2F, text_w, FontStyle::semibold);
      const auto trig_m = ctx.atlas.measure_wrapped(r.trigger_desc, 12.0F, text_w, FontStyle::regular);
      const float rh = std::max(72.0F, kRowPadY * 2.0F + title_m.height + 3.0F + trig_m.height + 19.0F);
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
      const Rect icon_well{row_rect.x + kRowPadX, row_rect.center_y() - kIconWellW * 0.5F, kIconWellW, kIconWellW};
      ctx.dl.rect(icon_well, 8.0F, r.enabled ? th.accent_soft : th.panel);
      ctx.dl.icon(routine_icon(r.icon_kind),
                  icon_well.center_x(),
                  icon_well.center_y(),
                  15.0F,
                  r.enabled ? th.accent : th.muted);

      const float tx = icon_well.x + icon_well.w + 14.0F;
      float ty = row_rect.y + kRowPadY;
      const auto title_m = ctx.atlas.draw_wrapped(ctx.dl, tx, ty, r.title, 13.2F, th.text, text_w, FontStyle::semibold);
      ty += title_m.height + 2.0F;
      const auto trig_m =
          ctx.atlas.draw_wrapped(ctx.dl, tx, ty, r.trigger_desc, 12.0F, th.subtext, text_w, FontStyle::regular);
      ty += trig_m.height + 4.0F;

      std::string meta_txt = r.schedule_label;
      if (!r.last_run_label.empty()) {
        if (!meta_txt.empty()) {
          meta_txt.append(" · ");
        }
        meta_txt.append(std::format("Last run {}", r.last_run_label));
      }
      if (!meta_txt.empty()) {
        ctx.atlas.draw_text_ellipsis(ctx.dl, tx, ty, text_w, meta_txt, 11.0F, th.muted);
      }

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

    left_y += total_h + 16.0F;
  }

  // -------------------------------------------------------------------------
  // Right Column (42%): Scheduled Reminders (Unified Quick-Add + Checklist Card)
  // -------------------------------------------------------------------------
  float right_y = two_col ? origin_y : (left_y + 16.0F);

  const auto pending_reminders = static_cast<std::size_t>(
      std::ranges::count_if(snap.reminders, [](const ReminderView& rem) { return !rem.completed; }));
  const float right_title_w =
      ctx.atlas.draw_text(ctx.dl, right_x, right_y + 2.0F, "Scheduled Reminders", 14.0F, th.text, FontStyle::semibold);
  draw_badge(ctx,
             right_x + right_title_w + 8.0F,
             right_y + 1.0F,
             std::format("{} open", pending_reminders),
             th.green_soft,
             th.green,
             10.5F);
  right_y += 30.0F;

  constexpr float kQuickAddH = 92.0F;
  constexpr float kRemRowH = 50.0F;
  const float checklist_h = snap.reminders.empty() ? 66.0F : static_cast<float>(snap.reminders.size()) * kRemRowH;
  const Rect rem_card{right_x, right_y, right_w, kQuickAddH + checklist_h};
  ctx.dl.rect(rem_card, 8.0F, th.surface, th.line, 1.0F);

  // Subtle tinted quick-add header band inside the unified reminders card
  ctx.dl.rect_radii(Rect{rem_card.x + 1.0F, rem_card.y + 1.0F, rem_card.w - 2.0F, kQuickAddH - 1.0F},
                    7.0F,
                    7.0F,
                    0.0F,
                    0.0F,
                    th.panel.with_alpha(th.dark ? 0.55F : 0.60F));

  const float rx = rem_card.x + 12.0F;
  const float rw = std::max(80.0F, rem_card.w - 24.0F);
  float qy = rem_card.y + 12.0F;

  draw_text_box(
      ctx,
      Rect{rx, qy, rw, 32.0F},
      state.reminder_title,
      kReminderTitleEditorId,
      "Remind me to...",
      ctx.active_focus_id == kReminderTitleEditorId,
      [on_set_focus]() {
        if (on_set_focus) {
          on_set_focus(kReminderTitleEditorId);
        }
      },
      12.6F);
  qy += 40.0F;

  constexpr std::array<std::string_view, 3> kDelayLabels{"+30m", "+2h", "Tomorrow"};
  constexpr float kAddBtnW = 72.0F;
  const float delay_w = std::max(120.0F, rw - kAddBtnW - 8.0F);
  draw_segmented_control(
      ctx,
      Rect{rx, qy, delay_w, 28.0F},
      kDelayLabels,
      std::clamp(state.reminder_delay_idx, 0, 2),
      [&state](int idx) { state.reminder_delay_idx = idx; },
      11.6F);

  const bool can_add_rem = !trim_copy(state.reminder_title.text()).empty();
  draw_button(
      ctx,
      Rect{rx + rw - kAddBtnW, qy, kAddBtnW, 28.0F},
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

  const float list_y = rem_card.y + kQuickAddH;
  ctx.dl.divider(rem_card.x, list_y, rem_card.w, th.line, 1.0F);

  if (snap.reminders.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   rem_card.x + 16.0F,
                                   list_y,
                                   checklist_h,
                                   "No scheduled reminders. Add one above.",
                                   12.5F,
                                   th.muted);
  } else {
    float item_y = list_y;
    for (std::size_t i = 0U; i < snap.reminders.size(); ++i) {
      const ReminderView& rem = snap.reminders[i];
      if (i > 0U) {
        ctx.dl.divider(rem_card.x + 14.0F, item_y, rem_card.w - 28.0F, th.line_soft, 1.0F);
      }
      const Rect row_rect{rem_card.x + 4.0F, item_y + 2.0F, rem_card.w - 8.0F, kRemRowH - 4.0F};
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
      const float text_max_w = std::max(40.0F, row_rect.w - (text_x - row_rect.x) - 34.0F);
      const float drawn_tw = ctx.atlas.draw_text_ellipsis(ctx.dl,
                                                          text_x,
                                                          row_rect.y + 6.0F,
                                                          text_max_w,
                                                          rem.title,
                                                          12.8F,
                                                          rem.completed ? th.muted : th.text,
                                                          rem.completed ? FontStyle::regular : FontStyle::medium);
      if (rem.completed) {
        ctx.dl.divider(text_x, row_rect.y + 15.8F, std::min(drawn_tw, text_max_w), th.muted, 1.0F);
      }

      const std::string due = format_due_label(rem.due_at_ms, rem.completed);
      const Color due_col = (due == "Overdue") ? th.red : th.muted;
      ctx.atlas.draw_text(ctx.dl, text_x, row_rect.y + 25.0F, due, 10.8F, due_col, FontStyle::regular);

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
  }

  right_y += rem_card.h + 16.0F;

  const float end_y = std::max(left_y, right_y) + 24.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(end_y - origin_y + 24.0F, viewport.h);
  ctx.register_scroll_region(viewport, &state.scroll);
  draw_scrollbar(ctx, viewport, state.scroll, kRoutinesScrollId);
}

// ---------------------------------------------------------------------------
// 3. Workspace Files Explorer & Live Preview (Sleek 52px Bar + Draggable Split)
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

  // Sleek 52px Architectural Header Strip (flush with draggable tree|preview splitter below)
  const Rect header_rect{area.x, area.y, area.w, kBarHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  constexpr float kPadX = 20.0F;
  constexpr float kRefreshW = 92.0F;
  constexpr float kRefreshH = 30.0F;
  const float left_avail = std::max(80.0F, area.w - kPadX * 2.0F - kRefreshW - 16.0F);

  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       area.x + kPadX,
                                                       header_rect.y,
                                                       header_rect.h,
                                                       "Workspace Files",
                                                       16.0F,
                                                       th.text,
                                                       FontStyle::semibold,
                                                       left_avail,
                                                       true);

  const std::string_view ws_sub =
      snap.workspace_path.empty() ? std::string_view{"Bounded read-only workspace explorer"} : snap.workspace_path;
  const float sep_x = area.x + kPadX + title_w + 14.0F;
  const float path_avail = (area.x + kPadX + left_avail) - (sep_x + 12.0F);
  if (path_avail > 90.0F) {
    ctx.dl.vdivider(sep_x, header_rect.center_y() - 7.0F, 14.0F, th.line_strong, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   sep_x + 12.0F,
                                   header_rect.y,
                                   header_rect.h,
                                   ws_sub,
                                   12.0F,
                                   th.muted,
                                   FontStyle::mono,
                                   path_avail,
                                   true);
  }

  draw_button(
      ctx,
      Rect{area.x + area.w - kPadX - kRefreshW, header_rect.y + (kBarHeight - kRefreshH) * 0.5F, kRefreshW, kRefreshH},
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

  ctx.dl.divider(area.x, area.y + kBarHeight - 1.0F, area.w, th.line, 1.0F);

  // Split 2-Pane Body with Smooth Draggable Vertical Splitter
  const float split_y = area.y + kBarHeight;
  const float split_h = std::max(0.0F, area.h - kBarHeight);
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
  if (splitter_hovered || splitter_dragging) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, split_y, 2.0F, split_h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, split_y, split_h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

// ---------------------------------------------------------------------------
// 4. Settings View (macOS / Linear Master-Detail Split, Flat Hairline Rows)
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

  // Left Category Sidebar (220px) + Right Left-Aligned Content Canvas
  const float sidebar_w = area.w >= 760.0F ? 220.0F : std::clamp(area.w * 0.28F, 168.0F, 220.0F);
  const Rect sidebar{area.x, area.y, sidebar_w, area.h};
  const Rect content_pane{area.x + sidebar_w + 1.0F, area.y, std::max(0.0F, area.w - sidebar_w - 1.0F), area.h};

  ctx.dl.rect(sidebar, 0.0F, th.sidebar);
  ctx.dl.vdivider(sidebar.x + sidebar.w, sidebar.y, sidebar.h, th.line, 1.0F);

  // Sidebar 52px header
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 sidebar.x + 20.0F,
                                 sidebar.y,
                                 kBarHeight,
                                 "Settings",
                                 15.5F,
                                 th.text,
                                 FontStyle::semibold);
  ctx.dl.divider(sidebar.x, sidebar.y + kBarHeight - 1.0F, sidebar.w, th.line_soft, 1.0F);

  struct CategorySpec {
    IconKind icon;
    std::string_view label;
  };
  constexpr std::array<CategorySpec, 5> kCategories{{
      {.icon = IconKind::sun, .label = "General"},
      {.icon = IconKind::sparkles, .label = "Models & Context"},
      {.icon = IconKind::shield, .label = "Safety & Permissions"},
      {.icon = IconKind::terminal, .label = "Workspace & Runtime"},
      {.icon = IconKind::sliders, .label = "Shortcuts"},
  }};

  const int active_cat = std::clamp(state.active_category, 0, static_cast<int>(kCategories.size()) - 1);
  state.active_category = active_cat;

  float nav_y = sidebar.y + kBarHeight + 12.0F;
  constexpr float kNavH = 36.0F;
  constexpr float kNavGap = 4.0F;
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

    ctx.dl.icon(kCategories[i].icon, row.x + 16.0F, row.center_y(), 15.0F, icon_col);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   row.x + 33.0F,
                                   row.y,
                                   row.h,
                                   kCategories[i].label,
                                   13.0F,
                                   text_col,
                                   style,
                                   std::max(40.0F, row.w - 42.0F),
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

  // Grounded sidebar footer badge
  if (sidebar.h > 360.0F) {
    const float foot_y = sidebar.y + sidebar.h - 44.0F;
    ctx.dl.divider(sidebar.x + 14.0F, foot_y, sidebar.w - 28.0F, th.line_soft, 1.0F);
    ctx.dl.circle(sidebar.x + 22.0F, foot_y + 22.0F, 3.5F, snap.demo_mode ? th.amber : th.green);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   sidebar.x + 32.0F,
                                   foot_y,
                                   44.0F,
                                   "Pure Vulkan · C++26",
                                   11.0F,
                                   th.muted,
                                   FontStyle::mono,
                                   std::max(40.0F, sidebar.w - 44.0F),
                                   true);
  }

  // -------------------------------------------------------------------------
  // Right Content Canvas (Left-Aligned, max_w = 720px, Zero Nested Boxes)
  // -------------------------------------------------------------------------
  if (content_pane.w <= 40.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);

  const float pad_x = std::clamp(content_pane.w * 0.04F, 24.0F, 40.0F);
  const float col_w = std::min(720.0F, std::max(240.0F, content_pane.w - pad_x * 2.0F - 12.0F));
  const float col_x = content_pane.x + pad_x;

  ctx.push_clip(content_pane);

  float y = content_pane.y + 32.0F - state.scroll.scroll_y;
  const float start_y = y;

  if (active_cat == 0) {
    // Category 0: General (Appearance + Model & Permissions Essentials)
    const std::string mode_label =
        std::format("{} · {}", snap.demo_mode ? "Local Demo" : "Live Provider", snap.settings.provider_name);
    draw_settings_page_header(ctx,
                              col_x,
                              y,
                              col_w,
                              "General",
                              "Theme appearance, companion animation, default model, and safety policy.",
                              mode_label,
                              snap.demo_mode ? th.amber_soft : th.green_soft,
                              snap.demo_mode ? th.amber : th.green);

    draw_settings_group_label(ctx, col_x, y, "Appearance");

    // Theme row with interactive analytical Light & Dark mini-window preview tiles
    const bool wide_tiles = col_w >= 540.0F;
    constexpr float kTileW = 148.0F;
    constexpr float kTileH = 96.0F;
    constexpr float kTileGap = 12.0F;
    const float tiles_total_w = kTileW * 2.0F + kTileGap;

    if (wide_tiles) {
      const float label_w = std::max(80.0F, col_w - tiles_total_w - 20.0F);
      ctx.atlas.draw_text_ellipsis(ctx.dl, col_x, y + 12.0F, label_w, "Theme", 13.2F, th.text, FontStyle::medium);
      ctx.atlas.draw_wrapped(ctx.dl,
                             col_x,
                             y + 32.0F,
                             "Switch between Cumora Light and Obsidian Dark.",
                             11.8F,
                             th.muted,
                             label_w,
                             FontStyle::regular);

      const float tiles_x = col_x + col_w - tiles_total_w;
      draw_theme_preview_tile(ctx,
                              Rect{tiles_x, y + 4.0F, kTileW, kTileH},
                              false,
                              !cbs.dark_mode,
                              "Light",
                              [cb = cbs.on_set_dark_mode, toast_fn = ctx.on_show_toast]() {
                                if (cb) {
                                  cb(false);
                                }
                                if (toast_fn) {
                                  toast_fn("Switched to Cumora Light");
                                }
                              });
      draw_theme_preview_tile(ctx,
                              Rect{tiles_x + kTileW + kTileGap, y + 4.0F, kTileW, kTileH},
                              true,
                              cbs.dark_mode,
                              "Dark",
                              [cb = cbs.on_set_dark_mode, toast_fn = ctx.on_show_toast]() {
                                if (cb) {
                                  cb(true);
                                }
                                if (toast_fn) {
                                  toast_fn("Switched to Obsidian Dark");
                                }
                              });
      y += kTileH + 18.0F;
    } else {
      ctx.atlas.draw_text(ctx.dl, col_x, y + 4.0F, "Theme", 13.2F, th.text, FontStyle::medium);
      y += 26.0F;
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
                                  toast_fn("Switched to Cumora Light");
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
                                  toast_fn("Switched to Obsidian Dark");
                                }
                              });
      y += kTileH + 16.0F;
    }
    ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);

    draw_settings_toggle_row(ctx,
                             col_x,
                             y,
                             col_w,
                             "Animated 2D Mascots",
                             "Enable gentle breathing, blinking, and cursor-tracking expressions.",
                             cbs.animate_companions,
                             [cb = cbs.on_set_animate](bool next) {
                               if (cb) {
                                 cb(next);
                               }
                             });

    draw_settings_toggle_row(
        ctx,
        col_x,
        y,
        col_w,
        "Right Inspector Panel",
        "Show Coding, Handbook, Computer, Members, Files & Routines inspector by default.",
        cbs.inspector_visible,
        [cb = cbs.on_set_inspector_visible](bool next) {
          if (cb) {
            cb(next);
          }
        },
        false);

    y += 26.0F;
    draw_settings_group_label(ctx, col_x, y, "Agent & Safety");

    draw_settings_model_picker_row(ctx, bridge, snap, col_x, y, col_w);
    draw_settings_effort_row(ctx, bridge, snap, col_x, y, col_w);
    draw_settings_permission_row(ctx, bridge, snap, cbs, col_x, y, col_w, true);
    draw_settings_toggle_row(
        ctx,
        col_x,
        y,
        col_w,
        "Notification Sounds",
        "Play a subtle chime when an agent finishes a long run or requests approval.",
        snap.settings.sound_notifications,
        [&bridge](bool next) { bridge.set_sound_notifications(next); },
        false);
  } else if (active_cat == 1) {
    // Category 1: Models & Context
    const std::string mode_label =
        std::format("{} · {}", snap.demo_mode ? "Local Demo" : "Live Provider", snap.settings.provider_name);
    draw_settings_page_header(ctx,
                              col_x,
                              y,
                              col_w,
                              "Models & Context",
                              "Configure default model routing, reasoning budget, and prompt-cache compaction.",
                              mode_label,
                              snap.demo_mode ? th.amber_soft : th.green_soft,
                              snap.demo_mode ? th.amber : th.green);

    draw_settings_model_picker_row(ctx, bridge, snap, col_x, y, col_w);
    draw_settings_effort_row(ctx, bridge, snap, col_x, y, col_w);

    // Context Budget row
    constexpr float kRowH = 56.0F;
    constexpr std::array<std::string_view, 4> kBudgetLabels{"128K", "256K", "512K", "1M"};
    const float seg_w = std::min(256.0F, col_w * 0.46F);
    const float text_w = std::max(60.0F, col_w - seg_w - 18.0F);
    ctx.atlas.draw_text_ellipsis(ctx.dl, col_x, y + 9.0F, text_w, "Context Budget", 13.2F, th.text, FontStyle::medium);
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 col_x,
                                 y + 29.0F,
                                 text_w,
                                 "Maximum active prompt window before auto-compaction triggers.",
                                 11.8F,
                                 th.muted);
    draw_segmented_control(
        ctx,
        Rect{col_x + col_w - seg_w, y + (kRowH - 30.0F) * 0.5F, seg_w, 30.0F},
        kBudgetLabels,
        budget_to_index(snap.settings.context_budget),
        [&bridge](int idx) { bridge.set_context_budget(index_to_budget(idx)); },
        11.8F);
    y += kRowH;
    ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);

    draw_settings_toggle_row(ctx,
                             col_x,
                             y,
                             col_w,
                             "Auto-Compact Context",
                             "Automatically summarize earlier turns while preserving prompt-cache prefixes.",
                             snap.settings.auto_compact,
                             [&bridge](bool next) { bridge.set_auto_compact(next); });

    // Read-only provider & temperature telemetry rows
    const std::string temp_val = std::format("{:.2f}", snap.settings.temperature);
    const float temp_w = ctx.atlas.measure_text(temp_val, 11.5F, FontStyle::mono) + 18.0F;
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 col_x,
                                 y + 9.0F,
                                 std::max(60.0F, col_w - temp_w - 16.0F),
                                 "Sampling Temperature",
                                 13.2F,
                                 th.text,
                                 FontStyle::medium);
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 col_x,
                                 y + 29.0F,
                                 std::max(60.0F, col_w - temp_w - 16.0F),
                                 "Low temperature keeps tool calls and edits deterministic.",
                                 11.8F,
                                 th.muted);
    draw_badge(ctx, col_x + col_w - temp_w, y + (kRowH - 22.0F) * 0.5F, temp_val, th.panel, th.text, 11.5F, th.line);
    y += kRowH;
  } else if (active_cat == 2) {
    // Category 2: Safety & Permissions
    draw_settings_page_header(ctx,
                              col_x,
                              y,
                              col_w,
                              "Safety & Permissions",
                              "Control approval gates, Pebble Guard interception, and execution alerts.");

    draw_settings_permission_row(ctx, bridge, snap, cbs, col_x, y, col_w, true);
    draw_settings_toggle_row(ctx,
                             col_x,
                             y,
                             col_w,
                             "Notification Sounds",
                             "Play a subtle chime when an agent finishes a long run or requests approval.",
                             snap.settings.sound_notifications,
                             [&bridge](bool next) { bridge.set_sound_notifications(next); });

    y += 22.0F;
    draw_settings_group_label(ctx, col_x, y, "Runtime Guardrails");

    struct GuardRow {
      std::string_view key;
      std::string_view value;
    };
    constexpr std::array<GuardRow, 3> kGuards{{
        {"Workspace Authority", "Canonical realpath confinement inside workspace root"},
        {"Subprocess Isolation", "Dedicated process group with cancellation & timeout caps"},
        {"Audit Persistence", "Every external effect recorded in local SQLite audit log"},
    }};
    constexpr float kGuardH = 44.0F;
    for (std::size_t i = 0U; i < kGuards.size(); ++i) {
      if (i > 0U) {
        ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);
      }
      constexpr float kKeyW = 164.0F;
      ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kGuardH, kGuards[i].key, 12.4F, th.text, FontStyle::medium);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     col_x + kKeyW,
                                     y,
                                     kGuardH,
                                     kGuards[i].value,
                                     12.0F,
                                     th.subtext,
                                     FontStyle::regular,
                                     std::max(40.0F, col_w - kKeyW),
                                     true);
      y += kGuardH;
    }
  } else if (active_cat == 3) {
    // Category 3: Workspace & Runtime Diagnostics
    draw_settings_page_header(ctx,
                              col_x,
                              y,
                              col_w,
                              "Workspace & Runtime",
                              "Local SQLite state directories, provider configuration, and Vulkan GPU diagnostics.",
                              "Pure Vulkan · SDF Engine",
                              th.accent_soft,
                              th.accent);

    struct DiagRow {
      std::string_view key;
      std::string value;
    };
    const std::array<DiagRow, 6> diag_rows{{
        {"Workspace Root", snap.workspace_path.empty() ? "(not set)" : snap.workspace_path},
        {"State DB Dir", snap.state_dir.empty() ? "(in-memory)" : snap.state_dir},
        {"Config File", snap.settings.config_path.empty() ? "Built-in defaults" : snap.settings.config_path},
        {"Vulkan GPU", cbs.gpu_name.empty() ? "Vulkan 1.3 Device" : cbs.gpu_name},
        {"Connection Mode", snap.demo_mode ? "Local Demo (zero credentials)" : snap.computer.connection_mode},
        {"Worker Threads", std::format("{} Asio runtime threads", std::max(1U, snap.computer.worker_threads))},
    }};

    constexpr float kDiagRowH = 44.0F;
    constexpr float kKeyColW = 140.0F;
    for (std::size_t i = 0U; i < diag_rows.size(); ++i) {
      if (i > 0U) {
        ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);
      }
      const auto& dr = diag_rows[i];
      ctx.atlas.draw_text_centered_y(ctx.dl, col_x, y, kDiagRowH, dr.key, 12.4F, th.subtext, FontStyle::medium);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     col_x + kKeyColW,
                                     y,
                                     kDiagRowH,
                                     dr.value,
                                     12.0F,
                                     th.text,
                                     FontStyle::mono,
                                     std::max(40.0F, col_w - kKeyColW - 34.0F),
                                     true);
      draw_icon_button(
          ctx,
          Rect{col_x + col_w - 26.0F, y + (kDiagRowH - 26.0F) * 0.5F, 26.0F, 26.0F},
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
          13.0F);
      y += kDiagRowH;
    }
  } else {
    // Category 4: Keyboard Shortcuts with tactile individual keycaps
    draw_settings_page_header(
        ctx,
        col_x,
        y,
        col_w,
        "Keyboard Shortcuts",
        "Navigate workspaces, toggle chrome panels, and control turns without leaving the keyboard.");

    struct ShortcutSpec {
      std::string_view label;
      std::string_view detail;
      std::array<std::string_view, 3> keys;
      std::size_t key_count;
    };
    constexpr std::array<ShortcutSpec, 10> kShortcuts{{
        {"Switch primary views",
         "Jump between Chats, Agents, Usage, Tasks, Memory, Routines, Files & Settings",
         {"Ctrl", "1..8", ""},
         2U},
        {"Quick search & jump",
         "Focus search in Chats sidebar, Memory notes, or Workspace Files",
         {"Ctrl", "K", ""},
         2U},
        {"Search in conversation", "Find messages inside the active chat stream", {"Ctrl", "F", ""}, 2U},
        {"Toggle chats sidebar", "Show or collapse the conversation list pane", {"Ctrl", "B", ""}, 2U},
        {"Toggle right inspector",
         "Show or hide Coding, Handbook, Computer, Members, Files & Routines",
         {"Ctrl", "I", ""},
         2U},
        {"Toggle Light / Dark theme",
         "Switch instantly between Cumora Light and Obsidian Dark",
         {"Ctrl", "Shift", "T"},
         3U},
        {"Copy selection or reply",
         "Copy active text selection or the latest assistant response",
         {"Ctrl", "Shift", "C"},
         3U},
        {"Send chat message", "Dispatch the current composer draft", {"Enter", "", ""}, 1U},
        {"Insert newline", "Add a line break inside the multi-line composer", {"Shift", "Enter", ""}, 2U},
        {"Close overlays & stop turn",
         "Dismiss menus/forms or cancel an in-flight agent response",
         {"Esc", "", ""},
         1U},
    }};

    constexpr float kKeyRowH = 50.0F;
    for (std::size_t i = 0U; i < kShortcuts.size(); ++i) {
      if (i > 0U) {
        ctx.dl.divider(col_x, y, col_w, th.line_soft, 1.0F);
      }
      const auto& sc = kShortcuts[i];
      const float desc_w = std::max(80.0F, col_w - 190.0F);
      ctx.atlas.draw_text_ellipsis(ctx.dl, col_x, y + 7.0F, desc_w, sc.label, 13.0F, th.text, FontStyle::medium);
      ctx.atlas.draw_text_ellipsis(ctx.dl, col_x, y + 26.0F, desc_w, sc.detail, 11.4F, th.muted, FontStyle::regular);
      draw_keycap_combo(ctx,
                        col_x + col_w,
                        y + kKeyRowH * 0.5F,
                        std::span<const std::string_view>{sc.keys.data(), sc.key_count});
      y += kKeyRowH;
    }
  }

  y += 32.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(y - start_y + 32.0F, content_pane.h);
  ctx.register_scroll_region(content_pane, &state.scroll);
  draw_scrollbar(ctx, content_pane, state.scroll, kSettingsScrollId);
}

}  // namespace orangutan::vkui
