#include "view_inspector.hpp"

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

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kInspectorScrollId = widget_id("inspector.scroll");

struct TabSpec {
  InspectorTab tab;
  std::string_view label;
  std::string_view tooltip;
};

constexpr std::array<TabSpec, 6> kInspectorTabs{{
    {InspectorTab::coding, "Coding", ""},
    {InspectorTab::handbook, "Docs", "Handbook"},
    {InspectorTab::computer, "System", "Computer"},
    {InspectorTab::members, "Team", "Members"},
    {InspectorTab::files, "Files", ""},
    {InspectorTab::routines, "Rules", "Routines"},
}};

struct BadgePalette {
  Color bg{};
  Color fg{};
};

[[nodiscard]] std::string trim_whitespace(std::string_view sv) {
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

[[nodiscard]] std::string format_tokens_compact(std::uint64_t tokens) {
  if (tokens >= 1'000'000'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000'000'000.0;
    return (tokens % 1'000'000'000ULL == 0ULL) ? std::format("{:.0f}B", v) : std::format("{:.1f}B", v);
  }
  if (tokens >= 1'000'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000'000.0;
    return (tokens % 1'000'000ULL == 0ULL) ? std::format("{:.0f}M", v) : std::format("{:.1f}M", v);
  }
  if (tokens >= 1'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000.0;
    return (tokens % 1'000ULL == 0ULL) ? std::format("{:.0f}K", v) : std::format("{:.1f}K", v);
  }
  return std::format("{}", tokens);
}

[[nodiscard]] std::string format_file_size(std::uint64_t bytes) {
  if (bytes >= 1024ULL * 1024ULL) {
    return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  }
  if (bytes >= 1024ULL) {
    return std::format("{:.1f} KB", static_cast<double>(bytes) / 1024.0);
  }
  return std::format("{} B", bytes);
}

[[nodiscard]] std::string format_duration_ms(std::uint32_t ms) {
  if (ms == 0U) {
    return {};
  }
  if (ms >= 1000U) {
    return std::format("{:.1f}s", static_cast<double>(ms) / 1000.0);
  }
  return std::format("{}ms", ms);
}

[[nodiscard]] std::string_view effort_tag(ReasoningEffort effort) noexcept {
  switch (effort) {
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

[[nodiscard]] std::string_view online_status_label(AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return "Online";
    case AgentOnlineStatus::working:
      return "Working";
    case AgentOnlineStatus::waiting:
      return "Waiting";
    case AgentOnlineStatus::idle:
      return "Idle";
  }
  return "Online";
}

[[nodiscard]] BadgePalette online_status_palette(const Theme& th, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return {th.green_soft, th.green};
    case AgentOnlineStatus::working:
      return {th.accent_soft, th.accent};
    case AgentOnlineStatus::waiting:
      return {th.amber_soft, th.amber};
    case AgentOnlineStatus::idle:
      return {th.panel, th.muted};
  }
  return {th.panel, th.muted};
}

[[nodiscard]] BadgePalette tool_status_palette(const Theme& th, std::string_view status) noexcept {
  if (status == "done") {
    return {th.green_soft, th.green};
  }
  if (status == "running") {
    return {th.accent_soft, th.accent};
  }
  if (status == "waiting") {
    return {th.amber_soft, th.amber};
  }
  if (status == "error" || status == "denied") {
    return {th.red_soft, th.red};
  }
  return {th.panel, th.muted};
}

[[nodiscard]] BadgePalette policy_palette(const Theme& th, std::string_view policy) noexcept {
  if (policy == "allow") {
    return {th.green_soft, th.green};
  }
  if (policy == "deny") {
    return {th.red_soft, th.red};
  }
  return {th.amber_soft, th.amber};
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

[[nodiscard]] bool is_code_extension(std::string_view ext) noexcept {
  return ext == ".cpp" || ext == ".hpp" || ext == ".h" || ext == ".c" || ext == ".cc" || ext == ".frag" ||
         ext == ".vert" || ext == ".glsl" || ext == ".lua" || ext == ".py" || ext == ".sh" || ext == ".ts" ||
         ext == ".rs" || ext == ".json" || ext == ".toml" || ext == ".yaml" || ext == ".yml";
}

[[nodiscard]] const ConversationSummary* find_active_conversation(const AgentSnapshot& snap) noexcept {
  for (const auto& conv : snap.conversations) {
    if (conv.id == snap.active_conversation_id) {
      return &conv;
    }
  }
  return snap.conversations.empty() ? nullptr : &snap.conversations.front();
}

[[nodiscard]] AgentOnlineStatus status_for_companion(const AgentSnapshot& snap, CompanionId id) noexcept {
  for (const auto& a : snap.agents) {
    if (a.id == id) {
      return a.status;
    }
  }
  return AgentOnlineStatus::online;
}

[[nodiscard]] md::MarkdownStyle compact_markdown_style(const Theme& th) noexcept {
  md::MarkdownStyle s = md::MarkdownStyle::for_agent(th);
  s.soft_break_as_newline = false;
  s.base_font_size = 12.0F;
  s.code_font_size = 11.0F;
  s.paragraph_spacing = 5.0F;
  s.block_spacing = 7.0F;
  s.list_indent = 16.0F;
  return s;
}

void trigger_toast(const std::function<void(std::string)>& toast_cb, std::string msg) {
  if (toast_cb) {
    toast_cb(std::move(msg));
  }
}

void trigger_copy(const std::function<void(std::string_view)>& copy_cb,
                  const std::function<void(std::string)>& toast_cb,
                  const std::string& text,
                  std::string msg) {
  if (copy_cb) {
    copy_cb(text);
  }
  trigger_toast(toast_cb, std::move(msg));
}

[[nodiscard]] Color status_dot_color(const Theme& th, AgentOnlineStatus status) noexcept {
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

void draw_avatar_status_dot(UiCtx& ctx,
                            float cx,
                            float cy,
                            float avatar_size,
                            CompanionId id,
                            AgentOnlineStatus status,
                            Color cutout_bg,
                            bool animate) {
  const float radius = avatar_size * 0.5F;
  const float dot_r = std::clamp(avatar_size * 0.135F, 3.4F, 5.2F);
  const float dx = cx + radius * 0.72F;
  const float dy = cy + radius * 0.72F;
  const Color dot_col = status_dot_color(ctx.theme, status);
  if (animate && status == AgentOnlineStatus::working) {
    const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F + static_cast<float>(id) * 1.1F);
    ctx.dl.circle(dx, dy, dot_r + 1.5F + pulse * 1.4F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.45F)));
  }
  ctx.dl.circle(dx, dy, dot_r + 1.5F, cutout_bg);
  ctx.dl.circle(dx, dy, dot_r, dot_col);
}

/// Draw a sleek single-row 6-tab inspector strip (height = 30px) with balanced optical widths.
float draw_inspector_tab_strip(UiCtx& ctx, Rect area, float y, InspectorViewState& state) {
  const Theme& th = ctx.theme;
  constexpr float kMarginX = 10.0F;
  constexpr float kTrackH = 30.0F;
  constexpr float kPad = 2.0F;
  const float strip_w = std::max(120.0F, area.w - kMarginX * 2.0F);
  const Rect track{area.x + kMarginX, y, strip_w, kTrackH};
  constexpr float kTrackR = 10.0F;

  ctx.dl.rect(track,
              kTrackR,
              th.tab_track,
              th.dark ? th.line_soft : Color{0.0F, 0.0F, 0.0F, 0.0F},
              th.dark ? 1.0F : 0.0F);

  const Rect inner = track.inset(kPad, kPad);
  constexpr float kSegR = 8.0F;

  float font_size = 11.2F;
  std::array<float, kInspectorTabs.size()> label_widths{};
  auto measure_all = [&](float fs) -> float {
    float sum = 0.0F;
    for (std::size_t i = 0; i < kInspectorTabs.size(); ++i) {
      label_widths[i] = ctx.atlas.measure_text(kInspectorTabs[i].label, fs, FontStyle::semibold);
      sum += label_widths[i];
    }
    return sum;
  };

  float text_sum = measure_all(font_size);
  if (text_sum + static_cast<float>(kInspectorTabs.size()) * 8.0F > inner.w) {
    font_size = 10.2F;
    text_sum = measure_all(font_size);
  }

  const float count_f = static_cast<float>(kInspectorTabs.size());
  const float slack = inner.w - text_sum;
  const float pad_each = slack >= 0.0F ? (slack / count_f) : 0.0F;
  const float safe_sum = std::max(1.0F, text_sum);

  float x = inner.x;
  for (std::size_t i = 0; i < kInspectorTabs.size(); ++i) {
    const TabSpec& sp = kInspectorTabs[i];
    const float desired_w = (slack >= 0.0F) ? (label_widths[i] + pad_each) : (inner.w * (label_widths[i] / safe_sum));
    const float seg_w = (i + 1U == kInspectorTabs.size()) ? std::max(1.0F, inner.x + inner.w - x) : desired_w;
    const Rect seg{x, inner.y, seg_w, inner.h};
    const bool is_active = (sp.tab == state.active_tab);
    const bool hovered = ctx.is_hovered(seg);

    if (is_active) {
      ctx.dl.rect(seg, kSegR, th.dark ? th.raised : th.surface, th.dark ? th.line_strong : th.line, 1.0F);
    } else if (hovered) {
      ctx.dl.rect(seg, kSegR, th.hover.with_alpha(0.65F));
    }

    const FontStyle style = is_active ? FontStyle::semibold : FontStyle::medium;
    const Color fg = is_active ? th.text : (hovered ? th.text : th.subtext);
    const float avail_w = std::max(0.0F, seg.w - 4.0F);
    const float natural_w = ctx.atlas.measure_text(sp.label, font_size, style);
    const float drawn_w = std::min(natural_w, avail_w);
    const float tx = seg.x + std::max(2.0F, (seg.w - drawn_w) * 0.5F);
    ctx.atlas.draw_text_centered_y(ctx.dl, tx, seg.y, seg.h, sp.label, font_size, fg, style, avail_w, true);

    if (hovered && !sp.tooltip.empty()) {
      ctx.set_tooltip(seg, std::string{sp.tooltip});
    }
    ctx.add_hit(
        seg,
        [&state, next_tab = sp.tab]() {
          if (state.active_tab != next_tab) {
            state.active_tab = next_tab;
            state.scroll.scroll_to(0.0F, true);
          }
        },
        CursorKind::pointer);
    x += seg_w;
  }

  return kTrackH;
}

// ---------------------------------------------------------------------------
// Tab 1: Coding (Waiting on you + Settled — matching Cumora Screenshots 0 & 1)
// ---------------------------------------------------------------------------

struct CodingSectionLayout {
  std::vector<const CodingThreadView*> waiting{};
  std::vector<const CodingThreadView*> settled{};
  std::vector<float> waiting_heights{};
  std::vector<float> settled_heights{};
  float card_height{0.0F};
};

[[nodiscard]] float measure_coding_row(FontAtlas& atlas,
                                       md::MarkdownCache& md_cache,
                                       const md::MarkdownStyle& md_style,
                                       const CodingThreadView& t,
                                       bool expanded,
                                       float card_w,
                                       bool is_waiting) {
  float h = 44.0F;
  if (expanded) {
    const float detail_w = std::max(80.0F, card_w - 44.0F);
    const std::string_view detail_txt = t.detail_markdown.empty() ? std::string_view{t.summary} : t.detail_markdown;
    const float md_h =
        detail_txt.empty() ? 0.0F : md::measure_markdown(atlas, md_cache, detail_txt, md_style, detail_w);
    h += 28.0F + md_h + (is_waiting ? 34.0F : 8.0F) + 12.0F;
  }
  return h;
}

[[nodiscard]] CodingSectionLayout layout_coding_tab(FontAtlas& atlas,
                                                    md::MarkdownCache& md_cache,
                                                    const md::MarkdownStyle& md_style,
                                                    const AgentSnapshot& snap,
                                                    const InspectorViewState& state,
                                                    float card_w) {
  CodingSectionLayout out{};
  for (const auto& t : snap.coding_threads) {
    if (t.status == CodingThreadStatus::waiting_on_you) {
      out.waiting.push_back(&t);
    }
  }
  for (const auto& t : snap.coding_threads) {
    if (t.status == CodingThreadStatus::running) {
      out.waiting.push_back(&t);
    }
  }
  for (const auto& t : snap.coding_threads) {
    if (t.status == CodingThreadStatus::settled) {
      out.settled.push_back(&t);
    }
  }

  float h = 34.0F;  // Waiting header
  if (state.waiting_expanded) {
    if (out.waiting.empty()) {
      h += 34.0F;
    } else {
      out.waiting_heights.reserve(out.waiting.size());
      for (const auto* t : out.waiting) {
        const float rh =
            measure_coding_row(atlas, md_cache, md_style, *t, state.selected_thread_id == t->id, card_w, true);
        out.waiting_heights.push_back(rh);
        h += rh;
      }
    }
  }

  h += 34.0F;  // Settled header
  if (state.settled_expanded) {
    if (out.settled.empty()) {
      h += 34.0F;
    } else {
      out.settled_heights.reserve(out.settled.size());
      for (const auto* t : out.settled) {
        const float rh =
            measure_coding_row(atlas, md_cache, md_style, *t, state.selected_thread_id == t->id, card_w, false);
        out.settled_heights.push_back(rh);
        h += rh;
      }
    }
  }
  out.card_height = h + 4.0F;
  return out;
}

void draw_coding_row(UiCtx& ctx,
                     AgentBridge& bridge,
                     const CodingThreadView& t,
                     InspectorViewState& state,
                     md::MarkdownCache& md_cache,
                     const md::MarkdownStyle& md_style,
                     const InspectorCallbacks& cbs,
                     Rect row,
                     bool is_waiting) {
  const Theme& th = ctx.theme;
  const bool expanded = (state.selected_thread_id == t.id);
  const Rect head{row.x + 1.0F, row.y, row.w - 2.0F, 44.0F};
  const bool hovered = ctx.is_hovered(head);

  ctx.dl.divider(row.x + 10.0F, row.y, row.w - 20.0F, th.line_soft, 1.0F);
  if (hovered || expanded) {
    ctx.dl.rect(Rect{row.x + 2.0F, row.y + 1.0F, row.w - 4.0F, 42.0F},
                6.0F,
                expanded ? th.hover.with_alpha(0.65F) : th.hover.with_alpha(0.45F));
  }

  // Left status glyph: amber bell (waiting_on_you), indigo ring (running), muted check (settled)
  const float icon_cx = row.x + 17.0F;
  const float icon_cy = row.y + 21.0F;
  if (t.status == CodingThreadStatus::waiting_on_you) {
    ctx.dl.icon(IconKind::bell, icon_cx, icon_cy, 12.5F, th.amber);
  } else if (t.status == CodingThreadStatus::running) {
    const float spin = std::fmod(ctx.time_sec * 0.9F, 1.0F);
    ctx.dl.progress_ring(icon_cx,
                         icon_cy,
                         5.2F,
                         0.30F + 0.50F * std::abs(std::sin(spin * 3.14159F)),
                         1.6F,
                         th.line,
                         th.accent);
  } else {
    ctx.dl.icon(IconKind::check, icon_cx, icon_cy, 11.5F, th.muted);
  }

  // Right optional PR pill (#36, #221)
  float right_x = row.x + row.w - 10.0F;
  if (!t.pr_tag.empty()) {
    const float pw = ctx.atlas.measure_text(t.pr_tag, 10.5F, FontStyle::medium) + 12.0F;
    const Rect pill{right_x - pw, row.y + 7.0F, pw, 17.0F};
    ctx.dl.rect(pill, 4.0F, th.panel, th.line_soft, 1.0F);
    ctx.atlas
        .draw_text_centered_y(ctx.dl, pill.x + 6.0F, pill.y, pill.h, t.pr_tag, 10.5F, th.subtext, FontStyle::medium);
    right_x = pill.x - 6.0F;
  }

  const float tx = row.x + 31.0F;
  const float title_w = std::max(40.0F, right_x - tx);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 row.y + 5.0F,
                                 18.0F,
                                 t.title,
                                 12.0F,
                                 is_waiting ? th.text : th.subtext,
                                 is_waiting ? FontStyle::medium : FontStyle::regular,
                                 title_w,
                                 true);

  std::string sub;
  if (is_waiting && !t.summary.empty()) {
    sub = t.summary;
    if (!t.model_label.empty()) {
      sub.append(" · ");
      sub.append(t.model_label);
    }
    if (!t.time_ago.empty()) {
      sub.append(" · ");
      sub.append(t.time_ago);
    }
  } else {
    sub = t.model_label;
    if (!t.time_ago.empty()) {
      if (!sub.empty()) {
        sub.append(" · ");
      }
      sub.append(t.time_ago);
    }
  }
  const float sub_w = std::max(40.0F, row.x + row.w - 12.0F - tx);
  ctx.atlas
      .draw_text_centered_y(ctx.dl, tx, row.y + 23.0F, 15.0F, sub, 10.5F, th.muted, FontStyle::regular, sub_w, true);

  ctx.add_hit(
      head,
      [&state, id = t.id]() { state.selected_thread_id = (state.selected_thread_id == id) ? std::string{} : id; },
      CursorKind::pointer);

  if (expanded) {
    const Rect detail_box{row.x + 10.0F, row.y + 46.0F, row.w - 20.0F, row.h - 54.0F};
    ctx.dl.rect(detail_box, 8.0F, th.panel, th.line_soft, 1.0F);

    const auto& prof = companion_profile(t.assignee);
    draw_avatar_companion(ctx,
                          detail_box.x + 16.0F,
                          detail_box.y + 15.0F,
                          16.0F,
                          t.assignee,
                          CompanionMood::idle,
                          cbs.animate_companions,
                          0.0F,
                          false);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   detail_box.x + 28.0F,
                                   detail_box.y + 6.0F,
                                   18.0F,
                                   prof.name,
                                   11.5F,
                                   th.text,
                                   FontStyle::semibold);

    const std::string_view badge_txt = (t.status == CodingThreadStatus::waiting_on_you)
                                           ? "Waiting"
                                           : (t.status == CodingThreadStatus::running ? "Running" : "Settled");
    const Color b_bg = (t.status == CodingThreadStatus::waiting_on_you)
                           ? th.amber_soft
                           : (t.status == CodingThreadStatus::running ? th.accent_soft : th.green_soft);
    const Color b_fg = (t.status == CodingThreadStatus::waiting_on_you)
                           ? th.amber
                           : (t.status == CodingThreadStatus::running ? th.accent : th.green);
    const float bw = ctx.atlas.measure_text(badge_txt, 10.0F, FontStyle::medium) + 14.0F;
    draw_badge(ctx, detail_box.x + detail_box.w - bw - 8.0F, detail_box.y + 6.0F, badge_txt, b_bg, b_fg, 10.0F);

    float dy = detail_box.y + 28.0F;
    const std::string_view detail_txt = t.detail_markdown.empty() ? std::string_view{t.summary} : t.detail_markdown;
    if (!detail_txt.empty()) {
      dy += md::render_markdown(ctx, md_cache, detail_txt, md_style, detail_box.x + 10.0F, dy, detail_box.w - 20.0F);
    }

    if (is_waiting) {
      const Rect settle_btn{detail_box.x + 10.0F, detail_box.y + detail_box.h - 32.0F, detail_box.w - 20.0F, 25.0F};
      draw_button(
          ctx,
          settle_btn,
          "Mark settled",
          ButtonVariant::secondary,
          [&bridge, &state, id = t.id, toast_cb = ctx.on_show_toast]() {
            bridge.settle_coding_thread(id);
            if (state.selected_thread_id == id) {
              state.selected_thread_id.clear();
            }
            trigger_toast(toast_cb, "Thread marked settled");
          },
          IconKind::check);
    }
  }
}

void draw_coding_tab(UiCtx& ctx,
                     AgentBridge& bridge,
                     const CodingSectionLayout& layout,
                     InspectorViewState& state,
                     md::MarkdownCache& md_cache,
                     const md::MarkdownStyle& md_style,
                     const InspectorCallbacks& cbs,
                     float x,
                     float y,
                     float card_w) {
  const Theme& th = ctx.theme;
  const Rect card{x, y, card_w, layout.card_height};
  draw_card(ctx, card, 10.0F, false);

  float cy = card.y + 2.0F;

  // Section 1: Waiting on you N
  const Rect wait_hdr{card.x + 2.0F, cy, card.w - 4.0F, 32.0F};
  if (ctx.is_hovered(wait_hdr)) {
    ctx.dl.rect(wait_hdr, 8.0F, th.hover.with_alpha(0.55F));
  }
  ctx.dl.icon(IconKind::bell, card.x + 18.0F, wait_hdr.center_y(), 13.0F, th.amber);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 card.x + 32.0F,
                                 wait_hdr.y,
                                 wait_hdr.h,
                                 "Waiting on you",
                                 12.0F,
                                 th.text,
                                 FontStyle::medium);
  const float wl_w = ctx.atlas.measure_text("Waiting on you", 12.0F, FontStyle::medium);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 card.x + 38.0F + wl_w,
                                 wait_hdr.y,
                                 wait_hdr.h,
                                 std::to_string(layout.waiting.size()),
                                 11.5F,
                                 th.muted,
                                 FontStyle::regular);
  ctx.dl.icon(state.waiting_expanded ? IconKind::chevron_down : IconKind::chevron_right,
              card.x + card.w - 16.0F,
              wait_hdr.center_y(),
              10.5F,
              th.muted);
  ctx.add_hit(wait_hdr, [&state]() { state.waiting_expanded = !state.waiting_expanded; }, CursorKind::pointer);
  cy += 34.0F;

  if (state.waiting_expanded) {
    if (layout.waiting.empty()) {
      ctx.dl.divider(card.x + 10.0F, cy, card.w - 20.0F, th.line_soft, 1.0F);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     card.x + 14.0F,
                                     cy,
                                     34.0F,
                                     "All caught up",
                                     11.5F,
                                     th.muted,
                                     FontStyle::regular);
      cy += 34.0F;
    } else {
      for (std::size_t i = 0; i < layout.waiting.size(); ++i) {
        const float rh = layout.waiting_heights[i];
        draw_coding_row(ctx,
                        bridge,
                        *layout.waiting[i],
                        state,
                        md_cache,
                        md_style,
                        cbs,
                        Rect{card.x, cy, card.w, rh},
                        true);
        cy += rh;
      }
    }
  }

  // Section 2: Settled M
  ctx.dl.divider(card.x + 1.0F, cy, card.w - 2.0F, th.line, 1.0F);
  const Rect set_hdr{card.x + 2.0F, cy + 1.0F, card.w - 4.0F, 32.0F};
  if (ctx.is_hovered(set_hdr)) {
    ctx.dl.rect(set_hdr, 8.0F, th.hover.with_alpha(0.55F));
  }
  ctx.dl.icon(IconKind::check, card.x + 18.0F, set_hdr.center_y(), 12.5F, th.muted);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 card.x + 32.0F,
                                 set_hdr.y,
                                 set_hdr.h,
                                 "Settled",
                                 12.0F,
                                 th.subtext,
                                 FontStyle::medium);
  const float sl_w = ctx.atlas.measure_text("Settled", 12.0F, FontStyle::medium);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 card.x + 38.0F + sl_w,
                                 set_hdr.y,
                                 set_hdr.h,
                                 std::to_string(layout.settled.size()),
                                 11.5F,
                                 th.muted,
                                 FontStyle::regular);
  ctx.dl.icon(state.settled_expanded ? IconKind::chevron_down : IconKind::chevron_right,
              card.x + card.w - 16.0F,
              set_hdr.center_y(),
              10.5F,
              th.muted);
  ctx.add_hit(set_hdr, [&state]() { state.settled_expanded = !state.settled_expanded; }, CursorKind::pointer);
  cy += 34.0F;

  if (state.settled_expanded) {
    if (layout.settled.empty()) {
      ctx.dl.divider(card.x + 10.0F, cy, card.w - 20.0F, th.line_soft, 1.0F);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     card.x + 14.0F,
                                     cy,
                                     34.0F,
                                     "No settled threads",
                                     11.5F,
                                     th.muted,
                                     FontStyle::regular);
    } else {
      for (std::size_t i = 0; i < layout.settled.size(); ++i) {
        const float rh = layout.settled_heights[i];
        draw_coding_row(ctx,
                        bridge,
                        *layout.settled[i],
                        state,
                        md_cache,
                        md_style,
                        cbs,
                        Rect{card.x, cy, card.w, rh},
                        false);
        cy += rh;
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Tab 2: Handbook (Scoped FTS5 Memory Notes)
// ---------------------------------------------------------------------------

struct HandbookLayout {
  std::vector<float> row_heights{};
  float list_h{0.0F};
  float total_h{0.0F};
};

[[nodiscard]] HandbookLayout layout_handbook_tab(FontAtlas& atlas,
                                                 md::MarkdownCache& md_cache,
                                                 const md::MarkdownStyle& md_style,
                                                 const AgentSnapshot& snap,
                                                 float card_w) {
  HandbookLayout out{};
  if (snap.notes.empty()) {
    out.list_h = 54.0F;
    out.total_h = 22.0F + out.list_h;
    return out;
  }
  out.row_heights.reserve(snap.notes.size());
  const float inner_w = std::max(80.0F, card_w - 24.0F);
  float list_h = 4.0F;
  for (const auto& note : snap.notes) {
    const float body_h = md::measure_markdown(atlas, md_cache, note.body, md_style, inner_w);
    const float rh = 30.0F + std::max(16.0F, body_h) + 12.0F;
    out.row_heights.push_back(rh);
    list_h += rh;
  }
  out.list_h = list_h + 4.0F;
  out.total_h = 22.0F + out.list_h;
  return out;
}

void draw_handbook_tab(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       const HandbookLayout& layout,
                       md::MarkdownCache& md_cache,
                       const md::MarkdownStyle& md_style,
                       float x,
                       float y,
                       float card_w) {
  const Theme& th = ctx.theme;
  ctx.atlas
      .draw_text_centered_y(ctx.dl, x + 2.0F, y, 18.0F, "Scoped Memory & Rules", 11.5F, th.muted, FontStyle::medium);
  const std::string cnt = std::format("{} notes", snap.notes.size());
  const float cw = ctx.atlas.measure_text(cnt, 11.0F, FontStyle::regular);
  ctx.atlas.draw_text_centered_y(ctx.dl, x + card_w - cw - 2.0F, y, 18.0F, cnt, 11.0F, th.muted, FontStyle::regular);
  y += 22.0F;

  const Rect list_card{x, y, card_w, layout.list_h};
  draw_card(ctx, list_card, 10.0F, false);

  if (snap.notes.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   list_card.x + 14.0F,
                                   list_card.y,
                                   list_card.h,
                                   "No handbook notes saved yet",
                                   12.0F,
                                   th.muted,
                                   FontStyle::regular);
    return;
  }

  float ny = list_card.y + 4.0F;
  for (std::size_t i = 0; i < snap.notes.size(); ++i) {
    const auto& note = snap.notes[i];
    const float rh = layout.row_heights[i];
    if (i > 0U) {
      ctx.dl.divider(list_card.x + 10.0F, ny, list_card.w - 20.0F, th.line_soft, 1.0F);
    }

    const bool is_shared = (note.scope == "shared");
    const std::string_view scope_lbl = is_shared ? "shared" : "personal";
    const float sw = ctx.atlas.measure_text(scope_lbl, 10.0F, FontStyle::medium) + 14.0F;
    const float copy_x = list_card.x + list_card.w - 28.0F;
    const float scope_x = copy_x - sw - 4.0F;

    ctx.dl.icon(IconKind::book, list_card.x + 16.0F, ny + 16.0F, 12.5F, th.accent);
    const float max_title_w = std::max(40.0F, scope_x - (list_card.x + 28.0F) - 6.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   list_card.x + 28.0F,
                                   ny + 6.0F,
                                   20.0F,
                                   note.title,
                                   12.0F,
                                   th.text,
                                   FontStyle::semibold,
                                   max_title_w,
                                   true);

    draw_badge(ctx,
               scope_x,
               ny + 7.0F,
               scope_lbl,
               is_shared ? th.green_soft : th.accent_soft,
               is_shared ? th.green : th.accent,
               10.0F);

    draw_icon_button(
        ctx,
        Rect{copy_x, ny + 5.0F, 22.0F, 22.0F},
        IconKind::copy,
        [copy_cb = ctx.on_copy_text,
         toast_cb = ctx.on_show_toast,
         payload = std::format("{}\n\n{}", note.title, note.body)]() {
          trigger_copy(copy_cb, toast_cb, payload, "Copied handbook note");
        },
        "Copy note",
        false,
        11.5F,
        6.0F);

    md::render_markdown(ctx, md_cache, note.body, md_style, list_card.x + 12.0F, ny + 29.0F, list_card.w - 24.0F);
    ny += rh;
  }
}

// ---------------------------------------------------------------------------
// Tab 3: Computer (Runtime, Workspace & Recent Tool Execution Log)
// ---------------------------------------------------------------------------

[[nodiscard]] float measure_computer_tab(const AgentSnapshot& snap) noexcept {
  const float env_card_h = 186.0F;
  const std::size_t tool_count = snap.computer.recent_tools.size();
  const float tools_card_h = 34.0F + (tool_count == 0U ? 38.0F : static_cast<float>(tool_count) * 62.0F) + 6.0F;
  return env_card_h + 12.0F + tools_card_h;
}

void draw_computer_tab(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       const InspectorCallbacks& cbs,
                       float x,
                       float y,
                       float card_w) {
  const Theme& th = ctx.theme;

  // Card 1: Local Runtime & Workspace
  const Rect env_card{x, y, card_w, 186.0F};
  draw_card(ctx, env_card, 10.0F, false);

  ctx.dl.icon(IconKind::terminal, env_card.x + 18.0F, env_card.y + 19.0F, 13.5F, th.accent);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 env_card.x + 32.0F,
                                 env_card.y + 8.0F,
                                 22.0F,
                                 "Local Runtime",
                                 12.5F,
                                 th.text,
                                 FontStyle::semibold);

  const std::string_view mode = snap.computer.connection_mode.empty() ? (snap.demo_mode ? "Local Demo" : "Live HTTP")
                                                                      : std::string_view{snap.computer.connection_mode};
  const bool is_live = (mode == "Live HTTP");
  const float mw = ctx.atlas.measure_text(mode, 10.0F, FontStyle::medium) + 14.0F;
  draw_badge(ctx,
             env_card.x + env_card.w - mw - 10.0F,
             env_card.y + 10.0F,
             mode,
             is_live ? th.green_soft : th.amber_soft,
             is_live ? th.green : th.amber,
             10.0F);
  ctx.dl.divider(env_card.x + 1.0F, env_card.y + 36.0F, env_card.w - 2.0F, th.line_soft, 1.0F);

  auto draw_kv = [&](float ry, std::string_view key, std::string_view val, bool mono = false, bool copyable = false) {
    const float kx = env_card.x + 12.0F;
    const float vx = env_card.x + 86.0F;
    const float vw = std::max(40.0F, env_card.x + env_card.w - 12.0F - vx);
    ctx.atlas.draw_text_centered_y(ctx.dl, kx, ry, 24.0F, key, 11.5F, th.muted, FontStyle::regular);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   vx,
                                   ry,
                                   24.0F,
                                   val,
                                   mono ? 11.0F : 11.5F,
                                   th.text,
                                   mono ? FontStyle::mono : FontStyle::medium,
                                   vw,
                                   true);
    if (copyable && !val.empty()) {
      const Rect hit{vx - 4.0F, ry, vw + 6.0F, 24.0F};
      if (ctx.is_hovered(hit)) {
        ctx.set_tooltip(hit, std::format("{} (click to copy)", val));
      }
      ctx.add_hit(
          hit,
          [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, full = std::string{val}]() {
            trigger_copy(copy_cb, toast_cb, full, "Copied path");
          },
          CursorKind::pointer);
    }
  };

  float ry = env_card.y + 42.0F;
  const std::string_view ws =
      snap.computer.workspace_root.empty() ? std::string_view{snap.workspace_path} : snap.computer.workspace_root;
  draw_kv(ry, "Workspace", ws.empty() ? "." : ws, true, true);
  ry += 26.0F;
  draw_kv(ry, "Model", std::format("{} · {}", snap.settings.model_name, effort_tag(snap.settings.reasoning_effort)));
  ry += 26.0F;
  draw_kv(ry,
          "Context",
          std::format("{} · {}",
                      format_tokens_compact(snap.settings.context_budget),
                      snap.settings.auto_compact ? "Auto-compact" : "Manual"));
  ry += 26.0F;

  // Policy row with semantic pill
  ctx.atlas
      .draw_text_centered_y(ctx.dl, env_card.x + 12.0F, ry, 24.0F, "Permissions", 11.5F, th.muted, FontStyle::regular);
  const auto pp = policy_palette(th, snap.permission_policy);
  draw_badge(ctx, env_card.x + 86.0F, ry + 3.0F, snap.permission_policy, pp.bg, pp.fg, 10.5F);
  ry += 26.0F;

  draw_kv(ry,
          "Activity",
          std::format("{} turns · {} tool calls", snap.computer.total_turns, snap.computer.total_tool_calls));

  // Card 2: Recent Tool Execution Log
  const float tools_y = env_card.y + env_card.h + 12.0F;
  const std::size_t n_tools = snap.computer.recent_tools.size();
  const float tools_h = 34.0F + (n_tools == 0U ? 38.0F : static_cast<float>(n_tools) * 62.0F) + 6.0F;
  const Rect tools_card{x, tools_y, card_w, tools_h};
  draw_card(ctx, tools_card, 10.0F, false);

  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tools_card.x + 12.0F,
                                 tools_card.y + 6.0F,
                                 22.0F,
                                 "Recent tools",
                                 12.0F,
                                 th.text,
                                 FontStyle::semibold);
  const std::string cnt = std::to_string(n_tools);
  const float cw = ctx.atlas.measure_text(cnt, 11.0F, FontStyle::regular);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tools_card.x + tools_card.w - cw - 12.0F,
                                 tools_card.y + 6.0F,
                                 22.0F,
                                 cnt,
                                 11.0F,
                                 th.muted,
                                 FontStyle::regular);

  float ty = tools_card.y + 34.0F;
  if (n_tools == 0U) {
    ctx.dl.divider(tools_card.x + 10.0F, ty, tools_card.w - 20.0F, th.line_soft, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tools_card.x + 12.0F,
                                   ty,
                                   38.0F,
                                   "No recent tool executions",
                                   11.5F,
                                   th.muted,
                                   FontStyle::regular);
    return;
  }

  for (const auto& entry : snap.computer.recent_tools) {
    ctx.dl.divider(tools_card.x + 10.0F, ty, tools_card.w - 20.0F, th.line_soft, 1.0F);
    draw_avatar_companion(ctx,
                          tools_card.x + 20.0F,
                          ty + 16.0F,
                          16.0F,
                          entry.agent,
                          CompanionMood::idle,
                          cbs.animate_companions,
                          0.0F,
                          false);

    const std::string right_lbl = entry.duration_ms > 0U ? format_duration_ms(entry.duration_ms) : entry.time_label;
    const float rw = ctx.atlas.measure_text(right_lbl, 10.5F, FontStyle::regular);
    const auto sp = tool_status_palette(th, entry.status);
    const float bw = ctx.atlas.measure_text(entry.status, 10.0F, FontStyle::medium) + 12.0F;

    float rx = tools_card.x + tools_card.w - 10.0F;
    if (!right_lbl.empty()) {
      ctx.atlas.draw_text_centered_y(ctx.dl, rx - rw, ty + 7.0F, 18.0F, right_lbl, 10.5F, th.muted, FontStyle::regular);
      rx -= rw + 6.0F;
    }
    if (!entry.status.empty()) {
      draw_badge(ctx, rx - bw, ty + 7.0F, entry.status, sp.bg, sp.fg, 10.0F);
      rx -= bw + 6.0F;
    }

    const float name_max = std::max(40.0F, rx - (tools_card.x + 32.0F));
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tools_card.x + 32.0F,
                                   ty + 7.0F,
                                   18.0F,
                                   entry.tool_name,
                                   12.0F,
                                   th.text,
                                   FontStyle::semibold,
                                   name_max,
                                   true);

    const float full_w = tools_card.w - 24.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tools_card.x + 12.0F,
                                   ty + 27.0F,
                                   16.0F,
                                   entry.target,
                                   11.0F,
                                   th.subtext,
                                   FontStyle::mono,
                                   full_w,
                                   true);
    if (!entry.output_excerpt.empty()) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tools_card.x + 12.0F,
                                     ty + 43.0F,
                                     15.0F,
                                     entry.output_excerpt,
                                     10.5F,
                                     th.muted,
                                     FontStyle::regular,
                                     full_w,
                                     true);
    }

    const Rect row_hit{tools_card.x + 4.0F, ty + 1.0F, tools_card.w - 8.0F, 60.0F};
    if (ctx.is_hovered(row_hit) && !entry.output_excerpt.empty()) {
      ctx.set_tooltip(row_hit, entry.output_excerpt);
    }
    ty += 62.0F;
  }
}

// ---------------------------------------------------------------------------
// Tab 4: Members (Channel & Team Agents)
// ---------------------------------------------------------------------------

struct MembersPartition {
  std::vector<const AgentMemberState*> in_room{};
  std::vector<const AgentMemberState*> others{};
  float total_h{0.0F};
};

[[nodiscard]] MembersPartition layout_members_tab(const AgentSnapshot& snap, const ConversationSummary* active_conv) {
  MembersPartition out{};
  const bool has_room_list = (active_conv != nullptr && !active_conv->members.empty());
  for (const auto& a : snap.agents) {
    if (!has_room_list || std::ranges::contains(active_conv->members, a.id)) {
      out.in_room.push_back(&a);
    } else {
      out.others.push_back(&a);
    }
  }
  constexpr float kRowH = 68.0F;
  float h = 22.0F + static_cast<float>(out.in_room.size()) * kRowH + 8.0F;
  if (!out.others.empty()) {
    h += 32.0F + static_cast<float>(out.others.size()) * kRowH + 8.0F;
  }
  out.total_h = h;
  return out;
}

void draw_member_row(UiCtx& ctx,
                     AgentBridge& bridge,
                     const AgentSnapshot& snap,
                     const AgentMemberState& a,
                     const InspectorCallbacks& cbs,
                     Rect row,
                     bool show_top_divider) {
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(row);
  const bool is_lead = (a.id == snap.lead_companion);

  if (show_top_divider) {
    ctx.dl.divider(row.x + 10.0F, row.y, row.w - 20.0F, th.line_soft, 1.0F);
  }
  if (hovered) {
    ctx.dl.rect(Rect{row.x + 2.0F, row.y + 1.0F, row.w - 4.0F, row.h - 2.0F}, 7.0F, th.hover.with_alpha(0.55F));
  }

  const CompanionMood mood =
      (a.status == AgentOnlineStatus::working)
          ? CompanionMood::working
          : (a.status == AgentOnlineStatus::waiting ? CompanionMood::guarding : CompanionMood::idle);
  const Color member_bg = hovered ? lerp_color(th.surface, th.hover, 0.55F) : th.surface;
  draw_avatar_companion(ctx, row.x + 24.0F, row.y + 24.0F, 26.0F, a.id, mood, cbs.animate_companions, 0.0F, false);
  draw_avatar_status_dot(ctx, row.x + 24.0F, row.y + 24.0F, 26.0F, a.id, a.status, member_bg, cbs.animate_companions);

  ctx.add_hit(
      row,
      [open_dm = cbs.on_select_agent_dm, id = a.id]() {
        if (open_dm) {
          open_dm(id);
        }
      },
      CursorKind::pointer);

  const float tx = row.x + 44.0F;
  const auto sp = online_status_palette(th, a.status);
  const std::string_view st_lbl = online_status_label(a.status);
  const float st_w = ctx.atlas.measure_text(st_lbl, 10.0F, FontStyle::medium) + 12.0F;
  draw_badge(ctx, row.x + row.w - st_w - 10.0F, row.y + 8.0F, st_lbl, sp.bg, sp.fg, 10.0F);

  const float name_w = ctx.atlas.measure_text(a.name, 12.5F, FontStyle::semibold);
  const float max_name_w = std::max(40.0F, row.x + row.w - st_w - 18.0F - tx);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 row.y + 7.0F,
                                 18.0F,
                                 a.name,
                                 12.5F,
                                 th.text,
                                 FontStyle::semibold,
                                 max_name_w,
                                 true);
  if (is_lead && tx + name_w + 40.0F < row.x + row.w - st_w - 14.0F) {
    draw_badge(ctx, tx + name_w + 6.0F, row.y + 8.0F, "Lead", th.accent_soft, th.accent, 10.0F);
  }

  const float sub_w = std::max(40.0F, row.x + row.w - 12.0F - tx);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 row.y + 24.0F,
                                 15.0F,
                                 a.role_title,
                                 11.0F,
                                 th.muted,
                                 FontStyle::regular,
                                 sub_w,
                                 true);

  const float foot_y = row.y + 42.0F;
  const float lead_btn_w =
      is_lead ? 0.0F : std::ceil(ctx.atlas.measure_text("Set lead", 12.0F, FontStyle::medium) + 24.0F);
  const float chip_max_w = std::max(60.0F, row.w - 22.0F - (is_lead ? 0.0F : lead_btn_w + 8.0F));
  const float chip_w = std::min(chip_max_w, ctx.atlas.measure_text(a.assigned_model, 10.5F, FontStyle::medium) + 12.0F);
  const Rect chip{row.x + 10.0F, foot_y + 1.0F, chip_w, 18.0F};
  ctx.dl.rect(chip, 5.0F, th.panel, th.line_soft, 1.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 chip.x + 6.0F,
                                 chip.y,
                                 chip.h,
                                 a.assigned_model,
                                 10.5F,
                                 th.subtext,
                                 FontStyle::medium,
                                 chip.w - 12.0F,
                                 true);

  if (!is_lead) {
    const Rect set_lead_r{row.x + row.w - lead_btn_w - 10.0F, foot_y, lead_btn_w, 20.0F};
    draw_button(ctx,
                set_lead_r,
                "Set lead",
                ButtonVariant::subtle,
                [&bridge, id = a.id, name = a.name, toast_cb = ctx.on_show_toast]() {
                  bridge.set_lead_companion(id);
                  trigger_toast(toast_cb, std::format("{} is now lead", name));
                });
  }
}

void draw_members_tab(UiCtx& ctx,
                      AgentBridge& bridge,
                      const AgentSnapshot& snap,
                      const MembersPartition& part,
                      const InspectorCallbacks& cbs,
                      float x,
                      float y,
                      float card_w) {
  const Theme& th = ctx.theme;
  constexpr float kRowH = 68.0F;

  const std::string room_hdr = std::format("In this room · {}", part.in_room.size());
  ctx.atlas.draw_text_centered_y(ctx.dl, x + 2.0F, y, 18.0F, room_hdr, 11.5F, th.muted, FontStyle::medium);
  y += 22.0F;

  const float room_h = static_cast<float>(part.in_room.size()) * kRowH + 8.0F;
  const Rect room_list{x, y, card_w, room_h};
  draw_card(ctx, room_list, 10.0F, false);
  float ry = room_list.y + 4.0F;
  for (std::size_t i = 0; i < part.in_room.size(); ++i) {
    draw_member_row(ctx, bridge, snap, *part.in_room[i], cbs, Rect{room_list.x, ry, room_list.w, kRowH}, i > 0U);
    ry += kRowH;
  }
  y += room_h + 12.0F;

  if (!part.others.empty()) {
    const std::string other_hdr = std::format("Other teammates · {}", part.others.size());
    ctx.atlas.draw_text_centered_y(ctx.dl, x + 2.0F, y, 18.0F, other_hdr, 11.5F, th.muted, FontStyle::medium);
    y += 22.0F;
    const float other_h = static_cast<float>(part.others.size()) * kRowH + 8.0F;
    const Rect other_list{x, y, card_w, other_h};
    draw_card(ctx, other_list, 10.0F, false);
    float oy = other_list.y + 4.0F;
    for (std::size_t i = 0; i < part.others.size(); ++i) {
      draw_member_row(ctx, bridge, snap, *part.others[i], cbs, Rect{other_list.x, oy, other_list.w, kRowH}, i > 0U);
      oy += kRowH;
    }
  }
}

// ---------------------------------------------------------------------------
// Tab 5: Files (Quick Workspace Explorer)
// ---------------------------------------------------------------------------

[[nodiscard]] float measure_files_tab(const AgentSnapshot& snap) noexcept {
  constexpr float kRowH = 28.0F;
  const float list_h =
      snap.workspace_files.empty() ? 52.0F : static_cast<float>(snap.workspace_files.size()) * kRowH + 8.0F;
  return 28.0F + list_h;
}

void draw_files_tab(UiCtx& ctx,
                    AgentBridge& bridge,
                    const AgentSnapshot& snap,
                    const InspectorCallbacks& cbs,
                    Rect body_rect,
                    float x,
                    float y,
                    float card_w) {
  const Theme& th = ctx.theme;
  const std::string hdr = std::format("Workspace · {}", snap.workspace_files.size());
  ctx.atlas.draw_text_centered_y(ctx.dl, x + 2.0F, y, 24.0F, hdr, 11.5F, th.muted, FontStyle::medium);
  draw_icon_button(
      ctx,
      Rect{x + card_w - 24.0F, y, 24.0F, 24.0F},
      IconKind::refresh,
      [&bridge, toast_cb = ctx.on_show_toast]() {
        bridge.refresh_workspace_files();
        trigger_toast(toast_cb, "Workspace files refreshed");
      },
      "Refresh files",
      false,
      13.0F,
      7.0F);
  y += 28.0F;

  constexpr float kRowH = 28.0F;
  const float list_h =
      snap.workspace_files.empty() ? 52.0F : static_cast<float>(snap.workspace_files.size()) * kRowH + 8.0F;
  const Rect card{x, y, card_w, list_h};
  draw_card(ctx, card, 10.0F, false);

  if (snap.workspace_files.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   card.x + 12.0F,
                                   card.y,
                                   card.h,
                                   "No workspace files scanned",
                                   11.5F,
                                   th.muted,
                                   FontStyle::regular);
    return;
  }

  float fy = card.y + 4.0F;
  const float vis_top = body_rect.y - kRowH;
  const float vis_bot = body_rect.y + body_rect.h + kRowH;
  for (const auto& entry : snap.workspace_files) {
    if (fy + kRowH < vis_top || fy > vis_bot) {
      fy += kRowH;
      continue;
    }
    const Rect row{card.x + 4.0F, fy, card.w - 8.0F, kRowH};
    const bool hovered = ctx.is_hovered(row);
    if (hovered) {
      ctx.dl.rect(row, 6.0F, th.hover);
    }

    const float indent = std::min(static_cast<float>(entry.depth) * 10.0F, 36.0F);
    const float ix = row.x + 12.0F + indent;
    const IconKind ik = entry.is_dir ? IconKind::folder : IconKind::file_code;
    const Color ic = entry.is_dir ? th.amber : (is_code_extension(entry.extension) ? th.accent : th.subtext);
    ctx.dl.icon(ik, ix, row.center_y(), 13.0F, ic);

    float right_x = row.x + row.w - 8.0F;
    if (!entry.is_dir) {
      const std::string sz = format_file_size(entry.size_bytes);
      const float sw = ctx.atlas.measure_text(sz, 10.0F, FontStyle::regular);
      ctx.atlas.draw_text_centered_y(ctx.dl, right_x - sw, row.y, row.h, sz, 10.0F, th.muted, FontStyle::regular);
      right_x -= sw + 8.0F;
    }

    const float tx = ix + 13.0F;
    const float max_nw = std::max(40.0F, right_x - tx);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tx,
                                   row.y,
                                   row.h,
                                   entry.name,
                                   12.0F,
                                   entry.is_dir ? th.text : th.subtext,
                                   entry.is_dir ? FontStyle::medium : FontStyle::regular,
                                   max_nw,
                                   true);

    if (hovered) {
      ctx.set_tooltip(row, entry.rel_path);
    }
    if (!entry.is_dir) {
      ctx.add_hit(
          row,
          [open_file = cbs.on_open_file, rel = entry.rel_path]() {
            if (open_file) {
              open_file(rel);
            }
          },
          CursorKind::pointer);
    }
    fy += kRowH;
  }
}

// ---------------------------------------------------------------------------
// Tab 6: Routines (Cumora Screenshot 4 — Indigo toggles + New trigger + Open Schedule)
// ---------------------------------------------------------------------------

struct RoutinesLayout {
  std::vector<float> row_heights{};
  float list_card_h{0.0F};
  float total_h{0.0F};
};

[[nodiscard]] RoutinesLayout
layout_routines_tab(FontAtlas& atlas, const AgentSnapshot& snap, const InspectorViewState& state, float card_w) {
  RoutinesLayout out{};
  const float text_w = std::max(72.0F, card_w - 106.0F);
  float card_h = 4.0F;
  if (snap.routines.empty()) {
    card_h = 56.0F;
  } else {
    out.row_heights.reserve(snap.routines.size());
    const float title_lh = atlas.line_height(12.5F, FontStyle::semibold);
    const float sub_lh = atlas.line_height(11.0F, FontStyle::regular);
    for (const auto& rt : snap.routines) {
      const auto tl = atlas.wrap_text(rt.title, 12.5F, text_w, FontStyle::semibold);
      const auto sl = atlas.wrap_text(rt.trigger_desc, 11.0F, text_w, FontStyle::regular);
      const std::size_t t_lines = std::clamp<std::size_t>(tl.size(), 1U, 2U);
      const std::size_t s_lines = std::clamp<std::size_t>(sl.size(), 1U, 2U);
      const float rh = 16.0F + static_cast<float>(t_lines) * title_lh + 3.0F + static_cast<float>(s_lines) * sub_lh;
      out.row_heights.push_back(std::max(54.0F, rh));
      card_h += out.row_heights.back();
    }
    card_h += 4.0F;
  }
  out.list_card_h = card_h;
  const float form_or_btn_h = state.creating_routine ? 174.0F : 36.0F;
  out.total_h = card_h + 10.0F + form_or_btn_h + 8.0F + 36.0F;
  return out;
}

void draw_routines_tab(UiCtx& ctx,
                       AgentBridge& bridge,
                       const AgentSnapshot& snap,
                       const RoutinesLayout& layout,
                       InspectorViewState& state,
                       const InspectorCallbacks& cbs,
                       float x,
                       float y,
                       float card_w) {
  const Theme& th = ctx.theme;
  const Rect list_card{x, y, card_w, layout.list_card_h};
  draw_card(ctx, list_card, 10.0F, false);

  if (snap.routines.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   list_card.x + 14.0F,
                                   list_card.y,
                                   list_card.h,
                                   "No automated triggers configured",
                                   12.0F,
                                   th.muted,
                                   FontStyle::regular);
  } else {
    float ry = list_card.y + 4.0F;
    const float text_x = list_card.x + 36.0F;
    const float text_w = std::max(72.0F, card_w - 106.0F);
    const float title_lh = ctx.atlas.line_height(12.5F, FontStyle::semibold);
    const float sub_lh = ctx.atlas.line_height(11.0F, FontStyle::regular);

    for (std::size_t i = 0; i < snap.routines.size(); ++i) {
      const auto& rt = snap.routines[i];
      const float rh = layout.row_heights[i];
      if (i > 0U) {
        ctx.dl.divider(list_card.x + 10.0F, ry, list_card.w - 20.0F, th.line_soft, 1.0F);
      }

      const float row_cy = ry + rh * 0.5F;
      ctx.dl.icon(routine_icon(rt.icon_kind), list_card.x + 18.0F, row_cy, 14.5F, rt.enabled ? th.subtext : th.muted);

      auto tl = ctx.atlas.wrap_text(rt.title, 12.5F, text_w, FontStyle::semibold);
      auto sl = ctx.atlas.wrap_text(rt.trigger_desc, 11.0F, text_w, FontStyle::regular);
      const std::size_t t_cnt = std::min<std::size_t>(tl.size(), 2U);
      const std::size_t s_cnt = std::min<std::size_t>(sl.size(), 2U);
      const float block_h = static_cast<float>(t_cnt) * title_lh + 3.0F + static_cast<float>(s_cnt) * sub_lh;
      float ty = ry + std::max(8.0F, (rh - block_h) * 0.5F);

      for (std::size_t li = 0; li < t_cnt; ++li) {
        std::string line = tl[li].text;
        if (li + 1U == t_cnt && tl.size() > t_cnt) {
          line.append("…");
        }
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     text_x,
                                     ty,
                                     text_w,
                                     line,
                                     12.5F,
                                     rt.enabled ? th.text : th.subtext,
                                     FontStyle::semibold);
        ty += title_lh;
      }
      ty += 3.0F;
      for (std::size_t li = 0; li < s_cnt; ++li) {
        std::string line = sl[li].text;
        if (li + 1U == s_cnt && sl.size() > s_cnt) {
          line.append("…");
        }
        ctx.atlas.draw_text_ellipsis(ctx.dl, text_x, ty, text_w, line, 11.0F, th.muted, FontStyle::regular);
        ty += sub_lh;
      }

      // Indigo toggle switch + subtle chevron on right (exact Cumora Screenshot 4!)
      const float switch_cx = list_card.x + list_card.w - 42.0F;
      draw_toggle_row_switch(ctx,
                             switch_cx,
                             row_cy,
                             rt.enabled,
                             [&bridge, id = rt.id, toast_cb = ctx.on_show_toast](bool next) {
                               bridge.toggle_routine(id, next);
                               trigger_toast(toast_cb, next ? "Routine enabled" : "Routine paused");
                             });
      ctx.dl.icon(IconKind::chevron_right, list_card.x + list_card.w - 14.0F, row_cy, 11.0F, th.muted);

      ry += rh;
    }
  }

  float by = list_card.y + list_card.h + 10.0F;

  if (!state.creating_routine) {
    draw_button(ctx,
                Rect{x, by, card_w, 36.0F},
                "New trigger",
                ButtonVariant::secondary,
                [&state, on_focus = cbs.on_set_focus]() {
                  state.creating_routine = true;
                  state.scroll.scroll_to_bottom(false);
                  if (on_focus) {
                    on_focus(kInspectorRoutineTitleFocusId);
                  }
                });
    by += 44.0F;
  } else {
    const Rect form{x, by, card_w, 174.0F};
    draw_card(ctx, form, 10.0F, false);

    float fy = form.y + 10.0F;
    ctx.atlas
        .draw_text_centered_y(ctx.dl, form.x + 12.0F, fy, 16.0F, "Trigger title", 11.0F, th.muted, FontStyle::semibold);
    fy += 18.0F;
    draw_text_box(
        ctx,
        Rect{form.x + 12.0F, fy, form.w - 24.0F, 32.0F},
        state.new_routine_title,
        kInspectorRoutineTitleFocusId,
        "e.g. Main merge → Validate",
        ctx.active_focus_id == kInspectorRoutineTitleFocusId,
        [on_focus = cbs.on_set_focus]() {
          if (on_focus) {
            on_focus(kInspectorRoutineTitleFocusId);
          }
        },
        12.0F,
        false);
    fy += 40.0F;

    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   form.x + 12.0F,
                                   fy,
                                   16.0F,
                                   "When / schedule",
                                   11.0F,
                                   th.muted,
                                   FontStyle::semibold);
    fy += 18.0F;
    draw_text_box(
        ctx,
        Rect{form.x + 12.0F, fy, form.w - 24.0F, 32.0F},
        state.new_routine_trigger,
        kInspectorRoutineTriggerFocusId,
        "e.g. When a PR merges · main",
        ctx.active_focus_id == kInspectorRoutineTriggerFocusId,
        [on_focus = cbs.on_set_focus]() {
          if (on_focus) {
            on_focus(kInspectorRoutineTriggerFocusId);
          }
        },
        12.0F,
        false);
    fy += 42.0F;

    const float half_w = (form.w - 32.0F) * 0.5F;
    draw_button(ctx, Rect{form.x + 12.0F, fy, half_w, 30.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
      state.creating_routine = false;
      state.new_routine_title.clear();
      state.new_routine_trigger.clear();
    });

    const bool can_add = !trim_whitespace(state.new_routine_title.text()).empty();
    draw_button(
        ctx,
        Rect{form.x + 20.0F + half_w, fy, half_w, 30.0F},
        "Add trigger",
        ButtonVariant::primary,
        [&bridge, &state, toast_cb = ctx.on_show_toast]() {
          const std::string title = trim_whitespace(state.new_routine_title.text());
          if (title.empty()) {
            return;
          }
          std::string trig = trim_whitespace(state.new_routine_trigger.text());
          if (trig.empty()) {
            trig = "Manual / scheduled trigger";
          }
          bridge.add_routine(title, trig, "Custom", RoutineIconKind::git_branch);
          state.new_routine_title.clear();
          state.new_routine_trigger.clear();
          state.creating_routine = false;
          trigger_toast(toast_cb, "Routine added");
        },
        std::nullopt,
        can_add);

    by += form.h + 8.0F;
  }

  draw_button(ctx,
              Rect{x, by, card_w, 36.0F},
              "Open Schedule",
              ButtonVariant::secondary,
              [open_routines = cbs.on_open_routines_view]() {
                if (open_routines) {
                  open_routines();
                }
              });
}

}  // namespace

TextEditor* active_editor(InspectorViewState& state, std::uint64_t focus_id) noexcept {
  if (!state.creating_routine) {
    return nullptr;
  }
  if (focus_id == kInspectorRoutineTitleFocusId) {
    return &state.new_routine_title;
  }
  if (focus_id == kInspectorRoutineTriggerFocusId) {
    return &state.new_routine_trigger;
  }
  return nullptr;
}

void render_inspector_view(UiCtx& ctx,
                           AgentBridge& bridge,
                           const AgentSnapshot& snap,
                           Rect area,
                           InspectorViewState& state,
                           md::MarkdownCache& md_cache,
                           const InspectorCallbacks& cbs) {
  if (area.w <= 80.0F || area.h <= 120.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.inspector);
  ctx.dl.vdivider(area.x, area.y, area.h, th.line, 1.0F);

  // -------------------------------------------------------------------------
  // 1. Top Right Chrome Buttons (Edit + Close ×)
  // -------------------------------------------------------------------------
  const float top_btn_y = area.y + 10.0F;
  const Rect close_btn{area.x + area.w - 36.0F, top_btn_y, 26.0F, 26.0F};
  const Rect edit_btn{close_btn.x - 30.0F, top_btn_y, 26.0F, 26.0F};

  draw_icon_button(
      ctx,
      edit_btn,
      IconKind::edit,
      [&state, on_focus = cbs.on_set_focus]() {
        state.active_tab = InspectorTab::routines;
        state.creating_routine = !state.creating_routine;
        state.scroll.scroll_to(0.0F, true);
        if (state.creating_routine && on_focus) {
          on_focus(kInspectorRoutineTitleFocusId);
        }
      },
      "New routine trigger",
      state.active_tab == InspectorTab::routines && state.creating_routine,
      14.0F,
      8.0F);

  draw_icon_button(
      ctx,
      close_btn,
      IconKind::close,
      [on_close = cbs.on_close]() {
        if (on_close) {
          on_close();
        }
      },
      "Close inspector",
      false,
      14.0F,
      8.0F);

  // -------------------------------------------------------------------------
  // 2. Centered Conversation Profile Header (48px Avatar + Title + Subtitle)
  // -------------------------------------------------------------------------
  const ConversationSummary* active_conv = find_active_conversation(snap);
  const std::string title =
      (active_conv != nullptr && !active_conv->title.empty()) ? active_conv->title : "Orangutan Desktop";
  const std::string subtitle = [&]() -> std::string {
    if (active_conv != nullptr && !active_conv->subtitle.empty()) {
      return active_conv->subtitle;
    }
    if (active_conv != nullptr && !active_conv->members.empty()) {
      return std::format("{} members", active_conv->members.size());
    }
    return std::string{companion_profile(snap.lead_companion).role_title};
  }();

  constexpr float kAvatarSize = 48.0F;
  const float av_cy = area.y + 52.0F;
  const bool use_channel_icon =
      (active_conv == nullptr || active_conv->kind == ConversationKind::channel || !active_conv->avatar_companion);
  if (!use_channel_icon) {
    const CompanionId cid = *active_conv->avatar_companion;
    const bool show_status = (active_conv->kind == ConversationKind::employee_dm);
    draw_avatar_companion(ctx,
                          area.center_x(),
                          av_cy,
                          kAvatarSize,
                          cid,
                          snap.active_mood,
                          cbs.animate_companions,
                          0.0F,
                          false);
    if (show_status) {
      draw_avatar_status_dot(ctx,
                             area.center_x(),
                             av_cy,
                             kAvatarSize,
                             cid,
                             status_for_companion(snap, cid),
                             th.inspector,
                             cbs.animate_companions);
    }
  } else {
    draw_avatar_channel(ctx, area.center_x(), av_cy, kAvatarSize, false);
  }

  const float max_hdr_w = std::max(80.0F, area.w - 28.0F);
  const float title_y = av_cy + 30.0F;
  const float tw = std::min(ctx.atlas.measure_text(title, 14.5F, FontStyle::semibold), max_hdr_w);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 area.center_x() - tw * 0.5F,
                                 title_y,
                                 20.0F,
                                 title,
                                 14.5F,
                                 th.text,
                                 FontStyle::semibold,
                                 max_hdr_w,
                                 true);

  const float sub_y = title_y + 20.0F;
  const float sw = std::min(ctx.atlas.measure_text(subtitle, 11.5F, FontStyle::regular), max_hdr_w);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 area.center_x() - sw * 0.5F,
                                 sub_y,
                                 16.0F,
                                 subtitle,
                                 11.5F,
                                 th.muted,
                                 FontStyle::regular,
                                 max_hdr_w,
                                 true);

  // -------------------------------------------------------------------------
  // 3. Single-Row Sleek 6-Tab Strip (height = 30px, zero clipping at 296px)
  // -------------------------------------------------------------------------
  const float tabs_y = sub_y + 24.0F;
  const float tabs_h = draw_inspector_tab_strip(ctx, area, tabs_y, state);
  const float div_y = tabs_y + tabs_h + 10.0F;
  ctx.dl.divider(area.x + 1.0F, div_y, area.w - 1.0F, th.line_soft, 1.0F);

  // -------------------------------------------------------------------------
  // 4. Scrollable Active Tab Body
  // -------------------------------------------------------------------------
  const Rect body_rect{area.x + 1.0F,
                       div_y + 1.0F,
                       std::max(40.0F, area.w - 1.0F),
                       std::max(40.0F, area.y + area.h - div_y - 1.0F)};
  ctx.register_scroll_region(body_rect, &state.scroll);

  constexpr float kPadX = 10.0F;
  constexpr float kPadTop = 10.0F;
  constexpr float kPadBottom = 18.0F;
  const float content_x = body_rect.x + kPadX;
  const float card_w = std::max(80.0F, body_rect.w - kPadX * 2.0F);
  const auto md_style = compact_markdown_style(th);

  // Pre-measure active tab to keep scrollbar and bounds exact on frame 1.
  CodingSectionLayout coding_layout{};
  HandbookLayout handbook_layout{};
  MembersPartition members_layout{};
  RoutinesLayout routines_layout{};
  float tab_content_h = 0.0F;

  switch (state.active_tab) {
    case InspectorTab::coding:
      coding_layout = layout_coding_tab(ctx.atlas, md_cache, md_style, snap, state, card_w);
      tab_content_h = coding_layout.card_height;
      break;
    case InspectorTab::handbook:
      handbook_layout = layout_handbook_tab(ctx.atlas, md_cache, md_style, snap, card_w);
      tab_content_h = handbook_layout.total_h;
      break;
    case InspectorTab::computer:
      tab_content_h = measure_computer_tab(snap);
      break;
    case InspectorTab::members:
      members_layout = layout_members_tab(snap, active_conv);
      tab_content_h = members_layout.total_h;
      break;
    case InspectorTab::files:
      tab_content_h = measure_files_tab(snap);
      break;
    case InspectorTab::routines:
      routines_layout = layout_routines_tab(ctx.atlas, snap, state, card_w);
      tab_content_h = routines_layout.total_h;
      break;
  }

  state.scroll.set_bounds(kPadTop + tab_content_h + kPadBottom, body_rect.h);
  state.scroll.step(ctx.dt_sec);

  ctx.push_clip(body_rect);
  const float start_y = body_rect.y + kPadTop - state.scroll.scroll_y;

  switch (state.active_tab) {
    case InspectorTab::coding:
      draw_coding_tab(ctx, bridge, coding_layout, state, md_cache, md_style, cbs, content_x, start_y, card_w);
      break;
    case InspectorTab::handbook:
      draw_handbook_tab(ctx, snap, handbook_layout, md_cache, md_style, content_x, start_y, card_w);
      break;
    case InspectorTab::computer:
      draw_computer_tab(ctx, snap, cbs, content_x, start_y, card_w);
      break;
    case InspectorTab::members:
      draw_members_tab(ctx, bridge, snap, members_layout, cbs, content_x, start_y, card_w);
      break;
    case InspectorTab::files:
      draw_files_tab(ctx, bridge, snap, cbs, body_rect, content_x, start_y, card_w);
      break;
    case InspectorTab::routines:
      draw_routines_tab(ctx, bridge, snap, routines_layout, state, cbs, content_x, start_y, card_w);
      break;
  }

  ctx.pop_clip();
  draw_scrollbar(ctx, body_rect, state.scroll, kInspectorScrollId);
}

}  // namespace orangutan::vkui
