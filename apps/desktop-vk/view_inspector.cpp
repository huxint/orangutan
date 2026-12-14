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
constexpr float kInspectorHeaderHeight = 48.0F;
constexpr float kTabStripHeight = 30.0F;
constexpr std::size_t kMaxRecentTools = 4U;
constexpr std::size_t kMaxContextFiles = 24U;

struct ContextualTabSpec {
  InspectorTab canonical_tab;
  std::string_view label;
};

constexpr std::array<ContextualTabSpec, 3> kInspectorTabs{{
    {InspectorTab::coding, "Threads"},
    {InspectorTab::handbook, "Context"},
    {InspectorTab::members, "Team"},
}};

[[nodiscard]] int inspector_tab_index(InspectorTab tab) noexcept {
  switch (tab) {
    case InspectorTab::coding:
    case InspectorTab::computer:
      return 0;
    case InspectorTab::handbook:
    case InspectorTab::files:
      return 1;
    case InspectorTab::members:
    case InspectorTab::routines:
      return 2;
  }
  return 0;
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

[[nodiscard]] std::string compact_model_name(std::string_view model) {
  std::string_view short_name = model;
  if (short_name.starts_with("claude-")) {
    short_name.remove_prefix(7U);
  } else if (short_name.starts_with("orangutan-")) {
    short_name.remove_prefix(10U);
  }
  return short_name.empty() ? std::string{"agent"} : std::string{short_name};
}

[[nodiscard]] std::string compact_time_ago(std::string_view raw) {
  if (raw == "yesterday") {
    return "1d ago";
  }
  std::string out{raw};
  auto replace_all = [&](std::string_view from, std::string_view to) {
    std::size_t pos = 0U;
    while ((pos = out.find(from, pos)) != std::string::npos) {
      out.replace(pos, from.size(), to);
      pos += to.size();
    }
  };
  replace_all(" hours ago", "h ago");
  replace_all(" hour ago", "h ago");
  replace_all(" min ago", "m ago");
  replace_all(" mins ago", "m ago");
  replace_all(" days ago", "d ago");
  replace_all(" day ago", "d ago");
  return out;
}

[[nodiscard]] std::string collapse_single_line(std::string_view text, std::size_t max_bytes = 120U) {
  std::string out;
  out.reserve(std::min(text.size(), max_bytes + 4U));
  bool prev_space = false;
  for (const char ch : text) {
    const bool is_ws = (ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ');
    if (is_ws) {
      if (!out.empty() && !prev_space) {
        out.push_back(' ');
      }
      prev_space = true;
    } else {
      out.push_back(ch);
      prev_space = false;
    }
    if (out.size() >= max_bytes) {
      break;
    }
  }
  if (out.size() >= max_bytes && text.size() > max_bytes) {
    std::size_t end = out.size();
    while (end > 0U && (static_cast<std::uint8_t>(out[end - 1U]) & 0xC0U) == 0x80U) {
      --end;
    }
    if (end > 0U && (static_cast<std::uint8_t>(out[end - 1U]) & 0xC0U) == 0xC0U) {
      --end;
    }
    out.resize(end);
    out.append("…");
  }
  return out;
}

[[nodiscard]] bool is_code_extension(std::string_view ext) noexcept {
  return ext == ".cpp" || ext == ".hpp" || ext == ".h" || ext == ".c" || ext == ".cc" || ext == ".frag" ||
         ext == ".vert" || ext == ".glsl" || ext == ".lua" || ext == ".py" || ext == ".sh" || ext == ".ts" ||
         ext == ".rs" || ext == ".json" || ext == ".toml" || ext == ".yaml" || ext == ".yml";
}

[[nodiscard]] IconKind tool_icon_for(std::string_view name) noexcept {
  if (name.contains("Shell") || name.contains("Exec") || name.contains("Cmd")) {
    return IconKind::terminal;
  }
  if (name.contains("File") || name.contains("Write") || name.contains("Edit") || name.contains("Read")) {
    return IconKind::file_code;
  }
  if (name.contains("Memory") || name.contains("Note") || name.contains("Recall")) {
    return IconKind::book;
  }
  return IconKind::sliders;
}

[[nodiscard]] Color tool_status_color(const Theme& th, std::string_view status) noexcept {
  if (status == "done") {
    return th.green;
  }
  if (status == "running") {
    return th.accent;
  }
  if (status == "waiting") {
    return th.amber;
  }
  if (status == "error" || status == "denied") {
    return th.red;
  }
  return th.muted;
}

[[nodiscard]] const ConversationSummary* find_active_conversation(const AgentSnapshot& snap) noexcept {
  for (const auto& conv : snap.conversations) {
    if (conv.id == snap.active_conversation_id) {
      return &conv;
    }
  }
  return snap.conversations.empty() ? nullptr : &snap.conversations.front();
}

[[nodiscard]] md::MarkdownStyle compact_markdown_style(const Theme& th) noexcept {
  md::MarkdownStyle s = md::MarkdownStyle::for_agent(th);
  s.soft_break_as_newline = false;
  s.base_font_size = type::label;
  s.code_font_size = type::meta;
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
  const float dot_r = std::clamp(avatar_size * 0.135F, 3.4F, 4.6F);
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

void draw_subtle_icon_button(UiCtx& ctx,
                             Rect rect,
                             IconKind icon,
                             std::function<void()> on_click,
                             std::string_view tooltip,
                             float icon_size = 13.5F) {
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;
  if (pressed) {
    ctx.dl.rect(rect, 7.0F, th.dark ? th.hover : th.line_soft);
  } else if (hovered) {
    ctx.dl.rect(rect, 7.0F, th.hover);
  }
  ctx.dl.icon(icon, rect.center_x(), rect.center_y(), icon_size, hovered ? th.text : th.subtext);
  if (hovered && !tooltip.empty()) {
    ctx.set_tooltip(rect, std::string{tooltip});
  }
  ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
}

void draw_section_label(UiCtx& ctx, float x, float y, float w, std::string_view title, std::size_t count) {
  const Theme& th = ctx.theme;
  ctx.atlas.draw_text_centered_y(ctx.dl, x, y, 22.0F, title, type::label, th.muted, FontStyle::semibold);
  const std::string cnt = std::to_string(count);
  const float cw = ctx.atlas.measure_text(cnt, type::meta, FontStyle::regular);
  ctx.atlas.draw_text_centered_y(ctx.dl, x + w - cw, y, 22.0F, cnt, type::meta, th.muted, FontStyle::regular);
}

/// Draw the spacious 3-tab segmented control (Threads | Context | Team) inset 12px.
float draw_inspector_tab_strip(UiCtx& ctx, Rect area, float y, InspectorViewState& state) {
  const Theme& th = ctx.theme;
  constexpr float kInsetX = 12.0F;
  constexpr float kPad = 2.0F;
  const Rect track{area.x + kInsetX, y, std::max(120.0F, area.w - kInsetX * 2.0F), kTabStripHeight};

  ctx.dl.rect(track, 8.0F, th.tab_track, th.dark ? th.line_soft : Color{0.0F, 0.0F, 0.0F, 0.0F}, th.dark ? 1.0F : 0.0F);

  const Rect inner = track.inset(kPad, kPad);
  const int active_idx = inspector_tab_index(state.active_tab);
  const float seg_w = inner.w / static_cast<float>(kInspectorTabs.size());

  for (std::size_t i = 0; i < kInspectorTabs.size(); ++i) {
    const float sx = inner.x + static_cast<float>(i) * seg_w;
    const float sw = (i + 1U == kInspectorTabs.size()) ? std::max(1.0F, inner.x + inner.w - sx) : seg_w;
    const Rect seg{sx, inner.y, sw, inner.h};
    const bool is_active = (static_cast<int>(i) == active_idx);
    const bool hovered = ctx.is_hovered(seg);

    if (is_active) {
      ctx.dl.rect(seg, 6.0F, th.dark ? th.raised : th.surface, th.dark ? th.line_strong : th.line, 1.0F);
    } else if (hovered) {
      ctx.dl.rect(seg, 6.0F, th.hover.with_alpha(0.65F));
    }

    const FontStyle style = is_active ? FontStyle::semibold : FontStyle::medium;
    const Color fg = is_active ? th.text : (hovered ? th.text : th.subtext);
    const float label_w = ctx.atlas.measure_text(kInspectorTabs[i].label, type::label, style);
    const float avail_w = std::max(0.0F, seg.w - 8.0F);
    const float tx = seg.x + std::max(4.0F, (seg.w - std::min(label_w, avail_w)) * 0.5F);
    ctx.atlas.draw_text_centered_y(ctx.dl, tx, seg.y, seg.h, kInspectorTabs[i].label, type::label, fg, style, avail_w, true);

    ctx.add_hit(
        seg,
        [&state, next_tab = kInspectorTabs[i].canonical_tab]() {
          if (inspector_tab_index(state.active_tab) != inspector_tab_index(next_tab)) {
            state.active_tab = next_tab;
            state.scroll.scroll_to(0.0F, true);
          }
        },
        CursorKind::pointer);
  }

  return kTabStripHeight;
}

// ---------------------------------------------------------------------------
// Tab 0: Threads (Scoped Waiting/Running/Settled + Compact Recent Tools)
// ---------------------------------------------------------------------------

struct ThreadsLayout {
  std::vector<const CodingThreadView*> active{};
  std::vector<const CodingThreadView*> settled{};
  std::vector<float> active_heights{};
  std::vector<float> settled_heights{};
  std::size_t tool_count{0U};
  float total_h{0.0F};
};

[[nodiscard]] float measure_thread_row(FontAtlas& atlas,
                                       md::MarkdownCache& md_cache,
                                       const md::MarkdownStyle& md_style,
                                       const CodingThreadView& t,
                                       bool expanded,
                                       float content_w,
                                       bool is_active,
                                       const md::LayoutOptions& layout_options) {
  float h = is_active ? 44.0F : 40.0F;
  if (expanded) {
    const float detail_w = std::max(80.0F, content_w - 28.0F);
    const std::string_view detail_txt = t.detail_markdown.empty() ? std::string_view{t.summary} : t.detail_markdown;
    const float md_h =
        detail_txt.empty() ? 0.0F : md::measure_markdown(atlas, md_cache, detail_txt, md_style, detail_w, layout_options);
    h += 30.0F + md_h + (is_active ? 34.0F : 8.0F) + 12.0F;
  }
  return h;
}

[[nodiscard]] ThreadsLayout layout_threads_tab(FontAtlas& atlas,
                                               md::MarkdownCache& md_cache,
                                               const md::MarkdownStyle& md_style,
                                               const AgentSnapshot& snap,
                                               const ConversationSummary* active_conv,
                                               const InspectorViewState& state,
                                               float content_w) {
  ThreadsLayout out{};
  const std::string_view conv_id = active_conv != nullptr ? std::string_view{active_conv->id} : std::string_view{};
  const bool has_scoped = !conv_id.empty() && std::ranges::any_of(snap.coding_threads, [conv_id](const auto& t) {
    return t.conversation_id == conv_id;
  });

  auto include_thread = [conv_id, has_scoped](const CodingThreadView& t) noexcept {
    return !has_scoped || t.conversation_id.empty() || t.conversation_id == conv_id;
  };

  for (const auto& t : snap.coding_threads) {
    if (include_thread(t) && t.status == CodingThreadStatus::waiting_on_you) {
      out.active.push_back(&t);
    }
  }
  for (const auto& t : snap.coding_threads) {
    if (include_thread(t) && t.status == CodingThreadStatus::running) {
      out.active.push_back(&t);
    }
  }
  for (const auto& t : snap.coding_threads) {
    if (include_thread(t) && t.status == CodingThreadStatus::settled) {
      out.settled.push_back(&t);
    }
  }

  const md::LayoutOptions lopt = state.detail_md_state.layout_options();
  float h = 28.0F;  // Waiting & Running header
  if (state.waiting_expanded) {
    if (out.active.empty()) {
      h += 30.0F;
    } else {
      out.active_heights.reserve(out.active.size());
      for (const auto* t : out.active) {
        const float rh =
            measure_thread_row(atlas, md_cache, md_style, *t, state.selected_thread_id == t->id, content_w, true, lopt);
        out.active_heights.push_back(rh);
        h += rh;
      }
    }
  }

  h += 10.0F + 28.0F;  // Gap + Settled header
  if (state.settled_expanded) {
    if (out.settled.empty()) {
      h += 30.0F;
    } else {
      out.settled_heights.reserve(out.settled.size());
      for (const auto* t : out.settled) {
        const float rh =
            measure_thread_row(atlas, md_cache, md_style, *t, state.selected_thread_id == t->id, content_w, false, lopt);
        out.settled_heights.push_back(rh);
        h += rh;
      }
    }
  }

  // Divider + Recent Tools section
  out.tool_count = std::min(kMaxRecentTools, snap.computer.recent_tools.size());
  h += 14.0F + 26.0F + (out.tool_count == 0U ? 30.0F : static_cast<float>(out.tool_count) * 38.0F);
  out.total_h = h;
  return out;
}

void draw_collapsible_group_header(UiCtx& ctx,
                                   Rect r,
                                   std::string_view title,
                                   std::size_t count,
                                   bool expanded,
                                   std::function<void()> on_toggle) {
  const Theme& th = ctx.theme;
  if (ctx.is_hovered(r)) {
    ctx.dl.rect(r, 6.0F, th.hover.with_alpha(0.55F));
  }
  ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right, r.x + 8.0F, r.center_y(), 10.0F, th.muted);
  ctx.atlas.draw_text_centered_y(ctx.dl, r.x + 20.0F, r.y, r.h, title, type::label, th.muted, FontStyle::semibold);
  const std::string cnt = std::to_string(count);
  const float cw = ctx.atlas.measure_text(cnt, type::meta, FontStyle::regular);
  ctx.atlas.draw_text_centered_y(ctx.dl, r.x + r.w - cw - 4.0F, r.y, r.h, cnt, type::meta, th.muted, FontStyle::regular);
  ctx.add_hit(r, std::move(on_toggle), CursorKind::pointer);
}

void draw_thread_row(UiCtx& ctx,
                     AgentBridge& bridge,
                     const CodingThreadView& t,
                     InspectorViewState& state,
                     md::MarkdownCache& md_cache,
                     const md::MarkdownStyle& md_style,
                     const InspectorCallbacks& cbs,
                     Rect row,
                     bool is_active,
                     bool show_divider) {
  const Theme& th = ctx.theme;
  const bool expanded = (state.selected_thread_id == t.id);
  const float base_h = is_active ? 44.0F : 40.0F;
  const Rect head{row.x, row.y, row.w, base_h};
  const bool hovered = ctx.is_hovered(head);

  if (show_divider) {
    ctx.dl.divider(row.x + 4.0F, row.y, row.w - 8.0F, th.line_soft, 1.0F);
  }
  if (hovered || expanded) {
    ctx.dl.rect(Rect{row.x, row.y + 1.0F, row.w, base_h - 2.0F},
                6.0F,
                expanded ? th.hover.with_alpha(0.75F) : th.hover.with_alpha(0.55F));
  }

  // Left status glyph
  const float icon_cx = row.x + 12.0F;
  const float icon_cy = row.y + (is_active ? 15.5F : 14.0F);
  if (t.status == CodingThreadStatus::waiting_on_you) {
    ctx.dl.icon(IconKind::bell, icon_cx, icon_cy, 12.0F, th.amber);
  } else if (t.status == CodingThreadStatus::running) {
    const float spin = std::fmod(ctx.time_sec * 0.9F, 1.0F);
    ctx.dl.progress_ring(icon_cx,
                         icon_cy,
                         4.8F,
                         0.30F + 0.50F * std::abs(std::sin(spin * 3.14159F)),
                         1.5F,
                         th.line,
                         th.accent);
  } else {
    ctx.dl.icon(IconKind::check, icon_cx, icon_cy, 11.0F, th.muted);
  }

  const float tx = row.x + 25.0F;
  const float text_w = std::max(40.0F, row.x + row.w - 6.0F - tx);

  // Line 1: concise title
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 row.y + (is_active ? 5.0F : 4.0F),
                                 18.0F,
                                 t.title,
                                 type::label,
                                 is_active ? th.text : th.subtext,
                                 is_active ? FontStyle::medium : FontStyle::regular,
                                 text_w,
                                 true);

  // Line 2: terse #PR · time metadata
  std::string meta;
  if (!t.pr_tag.empty()) {
    meta.append(t.pr_tag);
  }
  if (!t.time_ago.empty()) {
    if (!meta.empty()) {
      meta.append(" · ");
    }
    meta.append(compact_time_ago(t.time_ago));
  }
  if (is_active && meta.empty() && !t.summary.empty()) {
    meta = t.summary;
  }
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 row.y + (is_active ? 23.0F : 21.0F),
                                 15.0F,
                                 meta,
                                 type::meta,
                                 th.muted,
                                 FontStyle::regular,
                                 text_w,
                                 true);

  ctx.add_hit(
      head,
      [&state, id = t.id]() { state.selected_thread_id = (state.selected_thread_id == id) ? std::string{} : id; },
      CursorKind::pointer);

  if (expanded) {
    const Rect detail_box{row.x + 4.0F, row.y + base_h + 2.0F, row.w - 8.0F, row.h - base_h - 8.0F};
    ctx.dl.rect(detail_box, 8.0F, th.dark ? th.panel : th.surface, th.line_soft, 1.0F);

    const auto& prof = companion_profile(t.assignee);
    draw_avatar_companion(ctx,
                          detail_box.x + 15.0F,
                          detail_box.y + 15.0F,
                          16.0F,
                          t.assignee,
                          CompanionMood::idle,
                          cbs.animate_companions,
                          0.0F,
                          false);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   detail_box.x + 27.0F,
                                   detail_box.y + 6.0F,
                                   18.0F,
                                   prof.name,
                                   type::label,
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
    const float bw = ctx.atlas.measure_text(badge_txt, type::meta, FontStyle::medium) + 14.0F;
    draw_badge(ctx, detail_box.x + detail_box.w - bw - 8.0F, detail_box.y + 6.0F, badge_txt, b_bg, b_fg, type::meta);

    const float dy = detail_box.y + 28.0F;
    const std::string_view detail_txt = t.detail_markdown.empty() ? std::string_view{t.summary} : t.detail_markdown;
    if (!detail_txt.empty()) {
      const float doc_content_y = dy - (ctx.current_clip().y - state.scroll.scroll_y);
      md::render_interactive_markdown(ctx,
                                      md_cache,
                                      detail_txt,
                                      md_style,
                                      detail_box.x + 10.0F,
                                      dy,
                                      detail_box.w - 20.0F,
                                      widget_id("insp.th", widget_id(t.id)),
                                      state.detail_md_state,
                                      &state.scroll,
                                      doc_content_y);
    }

    if (is_active) {
      const Rect settle_btn{detail_box.x + 10.0F, detail_box.y + detail_box.h - 32.0F, detail_box.w - 20.0F, 24.0F};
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

void draw_threads_tab(UiCtx& ctx,
                      AgentBridge& bridge,
                      const AgentSnapshot& snap,
                      const ThreadsLayout& layout,
                      InspectorViewState& state,
                      md::MarkdownCache& md_cache,
                      const md::MarkdownStyle& md_style,
                      const InspectorCallbacks& cbs,
                      float x,
                      float y,
                      float content_w) {
  const Theme& th = ctx.theme;
  float cy = y;

  // Group 1: Waiting & Running
  draw_collapsible_group_header(ctx,
                                Rect{x, cy, content_w, 26.0F},
                                "Waiting",
                                layout.active.size(),
                                state.waiting_expanded,
                                [&state]() { state.waiting_expanded = !state.waiting_expanded; });
  cy += 28.0F;

  if (state.waiting_expanded) {
    if (layout.active.empty()) {
      ctx.atlas.draw_text_centered_y(ctx.dl, x + 8.0F, cy, 30.0F, "None waiting", type::label, th.muted, FontStyle::regular);
      cy += 30.0F;
    } else {
      for (std::size_t i = 0; i < layout.active.size(); ++i) {
        const float rh = layout.active_heights[i];
        draw_thread_row(ctx,
                        bridge,
                        *layout.active[i],
                        state,
                        md_cache,
                        md_style,
                        cbs,
                        Rect{x, cy, content_w, rh},
                        true,
                        i > 0U);
        cy += rh;
      }
    }
  }

  cy += 10.0F;

  // Group 2: Settled
  draw_collapsible_group_header(ctx,
                                Rect{x, cy, content_w, 26.0F},
                                "Settled",
                                layout.settled.size(),
                                state.settled_expanded,
                                [&state]() { state.settled_expanded = !state.settled_expanded; });
  cy += 28.0F;

  if (state.settled_expanded) {
    if (layout.settled.empty()) {
      ctx.atlas.draw_text_centered_y(ctx.dl, x + 8.0F, cy, 30.0F, "None settled", type::label, th.muted, FontStyle::regular);
      cy += 30.0F;
    } else {
      for (std::size_t i = 0; i < layout.settled.size(); ++i) {
        const float rh = layout.settled_heights[i];
        draw_thread_row(ctx,
                        bridge,
                        *layout.settled[i],
                        state,
                        md_cache,
                        md_style,
                        cbs,
                        Rect{x, cy, content_w, rh},
                        false,
                        i > 0U);
        cy += rh;
      }
    }
  }

  // Clean hairline divider before Recent Tools
  cy += 6.0F;
  ctx.dl.divider(x, cy, content_w, th.line, 1.0F);
  cy += 8.0F;

  // Section 2: Compact Recent Tools (last 3-4 runs, zero hardware dump)
  draw_section_label(ctx, x + 4.0F, cy, content_w - 8.0F, "Recent Tools", layout.tool_count);
  cy += 26.0F;

  if (layout.tool_count == 0U) {
    ctx.atlas.draw_text_centered_y(ctx.dl, x + 8.0F, cy, 30.0F, "No recent tools", type::label, th.muted, FontStyle::regular);
    return;
  }

  for (std::size_t i = 0; i < layout.tool_count; ++i) {
    const auto& entry = snap.computer.recent_tools[i];
    const Rect row{x, cy, content_w, 38.0F};
    if (i > 0U) {
      ctx.dl.divider(row.x + 4.0F, row.y, row.w - 8.0F, th.line_soft, 1.0F);
    }
    const bool hovered = ctx.is_hovered(row);
    if (hovered) {
      ctx.dl.rect(Rect{row.x, row.y + 1.0F, row.w, row.h - 2.0F}, 6.0F, th.hover.with_alpha(0.55F));
    }

    const Color st_col = tool_status_color(th, entry.status);
    ctx.dl.icon(tool_icon_for(entry.tool_name), row.x + 12.0F, row.y + 14.0F, 12.5F, st_col);

    // Concise right-aligned status / duration
    std::string right_lbl;
    Color right_col = th.muted;
    if (entry.status == "running" || entry.status == "waiting" || entry.status == "error" || entry.status == "denied") {
      right_lbl = entry.status;
      right_col = st_col;
    } else if (entry.duration_ms > 0U) {
      right_lbl = format_duration_ms(entry.duration_ms);
    } else {
      right_lbl = entry.status;
    }

    float right_x = row.x + row.w - 6.0F;
    if (!right_lbl.empty()) {
      const float rw = ctx.atlas.measure_text(right_lbl, type::meta, FontStyle::medium);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     right_x - rw,
                                     row.y + 4.0F,
                                     16.0F,
                                     right_lbl,
                                     type::meta,
                                     right_col,
                                     FontStyle::medium);
      right_x -= rw + 8.0F;
    }

    const float tx = row.x + 25.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tx,
                                   row.y + 4.0F,
                                   16.0F,
                                   entry.tool_name,
                                   type::label,
                                   th.text,
                                   FontStyle::medium,
                                   std::max(40.0F, right_x - tx),
                                   true);

    const float target_w = std::max(40.0F, row.x + row.w - 6.0F - tx);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tx,
                                   row.y + 20.0F,
                                   15.0F,
                                   entry.target,
                                   type::meta,
                                   th.muted,
                                   FontStyle::mono,
                                   target_w,
                                   true);

    if (hovered && !entry.output_excerpt.empty()) {
      ctx.set_tooltip(row, entry.output_excerpt);
    }
    cy += 38.0F;
  }
}

// ---------------------------------------------------------------------------
// Tab 1: Context (Memory Notes + Key Workspace Files)
// ---------------------------------------------------------------------------

struct ContextLayout {
  std::vector<const WorkspaceFileEntry*> files{};
  float total_h{0.0F};
};

[[nodiscard]] ContextLayout layout_context_tab(const AgentSnapshot& snap) {
  ContextLayout out{};
  out.files.reserve(kMaxContextFiles);

  // Skip build/lock/dot noise when prioritizing key contextual workspace files.
  auto is_noise_file = [](const WorkspaceFileEntry& e) noexcept {
    return e.name.starts_with('.') || e.name == "compile_commands.json" || e.extension == ".lock" ||
           e.name == "CODEOWNERS" || e.name == "SECURITY.md" || e.name == "CONTRIBUTING.md";
  };

  for (const auto& entry : snap.workspace_files) {
    if (!entry.is_dir && entry.depth == 0U && !is_noise_file(entry) && out.files.size() < kMaxContextFiles) {
      out.files.push_back(&entry);
    }
  }
  for (const auto& entry : snap.workspace_files) {
    if (!entry.is_dir && entry.depth > 0U && !is_noise_file(entry) && out.files.size() < kMaxContextFiles) {
      out.files.push_back(&entry);
    }
  }
  if (out.files.empty()) {
    for (const auto& entry : snap.workspace_files) {
      if (!entry.is_dir && out.files.size() < kMaxContextFiles) {
        out.files.push_back(&entry);
      }
    }
  }

  constexpr float kNoteRowH = 48.0F;
  constexpr float kFileRowH = 30.0F;
  const float mem_h = 26.0F + (snap.notes.empty() ? 30.0F : static_cast<float>(snap.notes.size()) * kNoteRowH);
  const float files_h = 28.0F + (out.files.empty() ? 30.0F : static_cast<float>(out.files.size()) * kFileRowH);
  out.total_h = mem_h + 16.0F + files_h;
  return out;
}

void draw_context_tab(UiCtx& ctx,
                      AgentBridge& bridge,
                      const AgentSnapshot& snap,
                      const ContextLayout& layout,
                      const InspectorCallbacks& cbs,
                      Rect body_rect,
                      float x,
                      float y,
                      float content_w) {
  const Theme& th = ctx.theme;
  float cy = y;

  // Section 1: Memory (compact title + 1-line snippet + copy icon)
  draw_section_label(ctx, x + 4.0F, cy, content_w - 8.0F, "Memory", snap.notes.size());
  cy += 26.0F;

  if (snap.notes.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl, x + 8.0F, cy, 30.0F, "No scoped notes", type::label, th.muted, FontStyle::regular);
    cy += 30.0F;
  } else {
    constexpr float kNoteRowH = 48.0F;
    for (std::size_t i = 0; i < snap.notes.size(); ++i) {
      const auto& note = snap.notes[i];
      const Rect row{x, cy, content_w, kNoteRowH};
      if (i > 0U) {
        ctx.dl.divider(row.x + 4.0F, row.y, row.w - 8.0F, th.line_soft, 1.0F);
      }
      const bool hovered = ctx.is_hovered(row);
      if (hovered) {
        ctx.dl.rect(Rect{row.x, row.y + 1.0F, row.w, row.h - 2.0F}, 6.0F, th.hover.with_alpha(0.55F));
      }

      const bool is_shared = (note.scope == "shared");
      ctx.dl.circle(row.x + 11.0F, row.y + 15.0F, 3.0F, is_shared ? th.green : th.accent);

      const Rect copy_r{row.x + row.w - 26.0F, row.y + 5.0F, 22.0F, 22.0F};
      const float tx = row.x + 21.0F;
      const float title_w = std::max(40.0F, copy_r.x - tx - 4.0F);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     row.y + 6.0F,
                                     18.0F,
                                     note.title,
                                     type::label,
                                     th.text,
                                     FontStyle::medium,
                                     title_w,
                                     true);

      const std::string snippet = collapse_single_line(note.body, 110U);
      const float snip_w = std::max(40.0F, row.x + row.w - 8.0F - tx);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     row.y + 24.0F,
                                     16.0F,
                                     snippet,
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular,
                                     snip_w,
                                     true);

      if (hovered && !note.body.empty()) {
        ctx.set_tooltip(row, note.body);
      }

      const std::string payload = std::format("{}\n\n{}", note.title, note.body);
      ctx.add_hit(
          row,
          [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, payload]() {
            trigger_copy(copy_cb, toast_cb, payload, "Copied note");
          },
          CursorKind::pointer);

      draw_subtle_icon_button(
          ctx,
          copy_r,
          IconKind::copy,
          [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, payload]() {
            trigger_copy(copy_cb, toast_cb, payload, "Copied note");
          },
          "Copy note",
          11.5F);

      cy += kNoteRowH;
    }
  }

  // Hairline divider between Memory and Files
  cy += 7.0F;
  ctx.dl.divider(x, cy, content_w, th.line, 1.0F);
  cy += 9.0F;

  // Section 2: Files (clean 30px rows, click opens in Files view)
  ctx.atlas.draw_text_centered_y(ctx.dl, x + 4.0F, cy, 24.0F, "Files", type::label, th.muted, FontStyle::semibold);
  draw_subtle_icon_button(
      ctx,
      Rect{x + content_w - 24.0F, cy, 24.0F, 24.0F},
      IconKind::refresh,
      [&bridge, toast_cb = ctx.on_show_toast]() {
        bridge.refresh_workspace_files();
        trigger_toast(toast_cb, "Files refreshed");
      },
      "Refresh files",
      12.5F);
  cy += 28.0F;

  if (layout.files.empty()) {
    ctx.atlas
        .draw_text_centered_y(ctx.dl, x + 8.0F, cy, 30.0F, "No workspace files", type::label, th.muted, FontStyle::regular);
    return;
  }

  constexpr float kFileRowH = 30.0F;
  const float vis_top = body_rect.y - kFileRowH;
  const float vis_bot = body_rect.y + body_rect.h + kFileRowH;
  for (std::size_t i = 0; i < layout.files.size(); ++i) {
    if (cy + kFileRowH < vis_top || cy > vis_bot) {
      cy += kFileRowH;
      continue;
    }
    const WorkspaceFileEntry& entry = *layout.files[i];
    const Rect row{x, cy, content_w, kFileRowH};
    if (i > 0U) {
      ctx.dl.divider(row.x + 4.0F, row.y, row.w - 8.0F, th.line_soft, 1.0F);
    }
    const bool hovered = ctx.is_hovered(row);
    if (hovered) {
      ctx.dl.rect(Rect{row.x, row.y + 1.0F, row.w, row.h - 2.0F}, 6.0F, th.hover);
    }

    const Color ic = is_code_extension(entry.extension) ? th.accent : th.subtext;
    ctx.dl.icon(IconKind::file_code, row.x + 12.0F, row.center_y(), 12.5F, ic);

    const std::string sz = format_file_size(entry.size_bytes);
    const float sw = ctx.atlas.measure_text(sz, type::meta, FontStyle::regular);
    const float right_x = row.x + row.w - 6.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl, right_x - sw, row.y, row.h, sz, type::meta, th.muted, FontStyle::regular);

    const float tx = row.x + 25.0F;
    const float max_nw = std::max(40.0F, right_x - sw - 8.0F - tx);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tx,
                                   row.y,
                                   row.h,
                                   entry.name,
                                   type::label,
                                   hovered ? th.text : th.subtext,
                                   FontStyle::regular,
                                   max_nw,
                                   true);

    if (hovered) {
      ctx.set_tooltip(row, entry.rel_path);
    }
    ctx.add_hit(
        row,
        [open_file = cbs.on_open_file, rel = entry.rel_path]() {
          if (open_file) {
            open_file(rel);
          }
        },
        CursorKind::pointer);
    cy += kFileRowH;
  }
}

// ---------------------------------------------------------------------------
// Tab 2: Team (In room + Other — compact 46px hairline rows)
// ---------------------------------------------------------------------------

struct TeamPartition {
  std::vector<const AgentMemberState*> in_room{};
  std::vector<const AgentMemberState*> others{};
  float total_h{0.0F};
};

[[nodiscard]] TeamPartition layout_team_tab(const AgentSnapshot& snap, const ConversationSummary* active_conv) {
  TeamPartition out{};
  const bool has_room_list = (active_conv != nullptr && !active_conv->members.empty());
  for (const auto& a : snap.agents) {
    if (!has_room_list || std::ranges::contains(active_conv->members, a.id)) {
      out.in_room.push_back(&a);
    } else {
      out.others.push_back(&a);
    }
  }
  constexpr float kRowH = 46.0F;
  float h = 26.0F + static_cast<float>(out.in_room.size()) * kRowH;
  if (!out.others.empty()) {
    h += 16.0F + 26.0F + static_cast<float>(out.others.size()) * kRowH;
  }
  out.total_h = h;
  return out;
}

void draw_team_row(UiCtx& ctx,
                   AgentBridge& bridge,
                   const AgentSnapshot& snap,
                   const AgentMemberState& a,
                   const InspectorCallbacks& cbs,
                   Rect row,
                   bool show_divider) {
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(row);
  const bool is_lead = (a.id == snap.lead_companion);

  if (show_divider) {
    ctx.dl.divider(row.x + 4.0F, row.y, row.w - 8.0F, th.line_soft, 1.0F);
  }
  if (hovered) {
    ctx.dl.rect(Rect{row.x, row.y + 1.0F, row.w, row.h - 2.0F}, 6.0F, th.hover);
  }

  const CompanionMood mood =
      (a.status == AgentOnlineStatus::working)
          ? CompanionMood::working
          : (a.status == AgentOnlineStatus::waiting ? CompanionMood::guarding : CompanionMood::idle);
  const Color cutout_bg = hovered ? th.hover : th.inspector;
  const float av_cx = row.x + 19.0F;
  const float av_cy = row.center_y();
  draw_avatar_companion(ctx, av_cx, av_cy, 26.0F, a.id, mood, cbs.animate_companions, 0.0F, false);
  draw_avatar_status_dot(ctx, av_cx, av_cy, 26.0F, a.id, a.status, cutout_bg, cbs.animate_companions);

  // Register row DM hit first so nested hover actions (Set lead) take click priority.
  ctx.add_hit(
      row,
      [open_dm = cbs.on_select_agent_dm, id = a.id]() {
        if (open_dm) {
          open_dm(id);
        }
      },
      CursorKind::pointer);

  const float tx = row.x + 40.0F;
  float right_limit = row.x + row.w - 6.0F;

  if (!is_lead && hovered) {
    const float btn_w = std::ceil(ctx.atlas.measure_text("Set lead", type::meta, FontStyle::medium) + 14.0F);
    const Rect set_lead_r{right_limit - btn_w, row.center_y() - 11.0F, btn_w, 22.0F};
    const bool btn_hov = ctx.is_hovered(set_lead_r);
    ctx.dl.rect(set_lead_r, 6.0F, btn_hov ? th.accent_soft : (th.dark ? th.raised : th.surface), th.line, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   set_lead_r.x + 7.0F,
                                   set_lead_r.y,
                                   set_lead_r.h,
                                   "Set lead",
                                   type::meta,
                                   btn_hov ? th.accent : th.text,
                                   FontStyle::medium);
    ctx.add_hit(
        set_lead_r,
        [&bridge, id = a.id, name = a.name, toast_cb = ctx.on_show_toast]() {
          bridge.set_lead_companion(id);
          trigger_toast(toast_cb, std::format("{} is now lead", name));
        },
        CursorKind::pointer);
    right_limit = set_lead_r.x - 6.0F;
  } else {
    const std::string model = compact_model_name(a.assigned_model);
    const float mw = ctx.atlas.measure_text(model, type::meta, FontStyle::regular);
    if (right_limit - mw > tx + 48.0F) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     right_limit - mw,
                                     row.y + 6.0F,
                                     18.0F,
                                     model,
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular);
      right_limit -= mw + 6.0F;
    }
  }

  // Line 1: Name + optional Lead badge
  const float name_w = ctx.atlas.measure_text(a.name, type::ui, FontStyle::semibold);
  const float max_name_w = std::max(36.0F, right_limit - tx);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 row.y + 6.0F,
                                 18.0F,
                                 a.name,
                                 type::ui,
                                 th.text,
                                 FontStyle::semibold,
                                 max_name_w,
                                 true);
  if (is_lead && tx + name_w + 42.0F <= right_limit) {
    draw_badge(ctx, tx + name_w + 6.0F, row.y + 6.0F, "Lead", th.accent_soft, th.accent, type::meta);
  }

  // Line 2: concise role
  const float role_limit = (!is_lead && hovered) ? right_limit : (row.x + row.w - 6.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 row.y + 24.0F,
                                 16.0F,
                                 a.role_title,
                                 type::meta,
                                 th.muted,
                                 FontStyle::regular,
                                 std::max(36.0F, role_limit - tx),
                                 true);
}

void draw_team_tab(UiCtx& ctx,
                   AgentBridge& bridge,
                   const AgentSnapshot& snap,
                   const TeamPartition& part,
                   const InspectorCallbacks& cbs,
                   float x,
                   float y,
                   float content_w) {
  const Theme& th = ctx.theme;
  constexpr float kRowH = 46.0F;
  float cy = y;

  draw_section_label(ctx, x + 4.0F, cy, content_w - 8.0F, "In room", part.in_room.size());
  cy += 26.0F;

  for (std::size_t i = 0; i < part.in_room.size(); ++i) {
    draw_team_row(ctx, bridge, snap, *part.in_room[i], cbs, Rect{x, cy, content_w, kRowH}, i > 0U);
    cy += kRowH;
  }

  if (!part.others.empty()) {
    cy += 7.0F;
    ctx.dl.divider(x, cy, content_w, th.line, 1.0F);
    cy += 9.0F;
    draw_section_label(ctx, x + 4.0F, cy, content_w - 8.0F, "Other", part.others.size());
    cy += 26.0F;
    for (std::size_t i = 0; i < part.others.size(); ++i) {
      draw_team_row(ctx, bridge, snap, *part.others[i], cbs, Rect{x, cy, content_w, kRowH}, i > 0U);
      cy += kRowH;
    }
  }
}

}  // namespace

TextEditor* active_editor(InspectorViewState& state, std::uint64_t focus_id) noexcept {
  static_cast<void>(state);
  static_cast<void>(focus_id);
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
  // 1. Docked 48px Flat Top Header (aligned pixel-for-pixel with Chat header)
  // -------------------------------------------------------------------------
  const Rect header{area.x + 1.0F, area.y, std::max(0.0F, area.w - 1.0F), kInspectorHeaderHeight};
  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line, 1.0F);

  constexpr float kCloseSize = 28.0F;
  const Rect close_btn{header.x + header.w - 10.0F - kCloseSize,
                       header.y + (header.h - kCloseSize) * 0.5F,
                       kCloseSize,
                       kCloseSize};

  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 header.x + 14.0F,
                                 header.y,
                                 header.h,
                                 "Details",
                                 type::body,
                                 th.text,
                                 FontStyle::semibold,
                                 std::max(40.0F, close_btn.x - (header.x + 14.0F) - 8.0F),
                                 true);

  draw_subtle_icon_button(
      ctx,
      close_btn,
      IconKind::close,
      [on_close = cbs.on_close]() {
        if (on_close) {
          on_close();
        }
      },
      "Close inspector",
      13.5F);

  // -------------------------------------------------------------------------
  // 2. Spacious 3-Tab Segmented Control (Threads | Context | Team)
  // -------------------------------------------------------------------------
  const float tabs_y = area.y + kInspectorHeaderHeight + 10.0F;
  const float tabs_h = draw_inspector_tab_strip(ctx, area, tabs_y, state);
  const float div_y = tabs_y + tabs_h + 10.0F;
  ctx.dl.divider(area.x + 1.0F, div_y, std::max(0.0F, area.w - 1.0F), th.line_soft, 1.0F);

  // -------------------------------------------------------------------------
  // 3. Scrollable Active Tab Body
  // -------------------------------------------------------------------------
  const Rect body_rect{area.x + 1.0F,
                       div_y + 1.0F,
                       std::max(40.0F, area.w - 1.0F),
                       std::max(40.0F, area.y + area.h - div_y - 1.0F)};
  ctx.register_scroll_region(body_rect, &state.scroll);

  constexpr float kPadX = 12.0F;
  constexpr float kPadTop = 10.0F;
  constexpr float kPadBottom = 18.0F;
  const float content_x = body_rect.x + kPadX;
  const float content_w = std::max(80.0F, body_rect.w - kPadX * 2.0F);
  const ConversationSummary* active_conv = find_active_conversation(snap);
  const auto md_style = compact_markdown_style(th);
  const int tab_idx = inspector_tab_index(state.active_tab);

  ThreadsLayout threads_layout{};
  ContextLayout context_layout{};
  TeamPartition team_layout{};
  float tab_content_h = 0.0F;

  if (tab_idx == 0) {
    state.detail_md_state.bind(widget_id("insp.th", widget_id(state.selected_thread_id)));
    threads_layout = layout_threads_tab(ctx.atlas, md_cache, md_style, snap, active_conv, state, content_w);
    tab_content_h = threads_layout.total_h;
  } else if (tab_idx == 1) {
    context_layout = layout_context_tab(snap);
    tab_content_h = context_layout.total_h;
  } else {
    team_layout = layout_team_tab(snap, active_conv);
    tab_content_h = team_layout.total_h;
  }

  state.scroll.set_bounds(kPadTop + tab_content_h + kPadBottom, body_rect.h);
  state.scroll.step(ctx.dt_sec);

  ctx.push_clip(body_rect);
  const float start_y = body_rect.y + kPadTop - state.scroll.scroll_y;

  if (tab_idx == 0) {
    draw_threads_tab(ctx, bridge, snap, threads_layout, state, md_cache, md_style, cbs, content_x, start_y, content_w);
  } else if (tab_idx == 1) {
    draw_context_tab(ctx, bridge, snap, context_layout, cbs, body_rect, content_x, start_y, content_w);
  } else {
    draw_team_tab(ctx, bridge, snap, team_layout, cbs, content_x, start_y, content_w);
  }

  ctx.pop_clip();
  draw_scrollbar(ctx, body_rect, state.scroll, kInspectorScrollId);
}

}  // namespace orangutan::vkui
