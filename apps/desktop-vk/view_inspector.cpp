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
constexpr float kTabStripHeight = 30.0F;
constexpr float kCardRadius = 10.0F;
constexpr float kRowInset = 4.0F;
constexpr float kRowRadius = concentric_radius(kCardRadius, kRowInset);
constexpr float kSectionHeaderH = 20.0F;
constexpr float kSectionHeaderGap = 6.0F;
constexpr float kSectionGap = 14.0F;

constexpr std::size_t kMaxRecentTools = 4U;
constexpr std::size_t kCollapsedSettledLimit = 4U;
constexpr std::size_t kMaxContextFiles = 8U;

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

[[nodiscard]] std::string format_tokens_compact(std::uint64_t tokens) {
  if (tokens >= 1'000'000U) {
    const double m = static_cast<double>(tokens) / 1'000'000.0;
    return (tokens % 1'000'000U == 0U) ? std::format("{}M", tokens / 1'000'000U) : std::format("{:.1f}M", m);
  }
  if (tokens >= 1'000U) {
    const double k = static_cast<double>(tokens) / 1'000.0;
    return k >= 100.0 ? std::format("{:.0f}K", k) : std::format("{:.1f}K", k);
  }
  return std::to_string(tokens);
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
         ext == ".rs" || ext == ".sql";
}

[[nodiscard]] bool is_doc_extension(std::string_view ext) noexcept {
  return ext == ".md" || ext == ".markdown" || ext == ".rst" || ext == ".txt";
}

[[nodiscard]] bool is_config_file(const WorkspaceFileEntry& e) noexcept {
  return e.extension == ".json" || e.extension == ".toml" || e.extension == ".yaml" || e.extension == ".yml" ||
         e.name == "Makefile" || e.name == "xmake.lua" || e.name == "CMakeLists.txt";
}

[[nodiscard]] bool is_low_signal_context_file(const WorkspaceFileEntry& e) noexcept {
  if (e.name.starts_with('.') || e.name.starts_with("OFL-") || e.name.starts_with("LICENSE") ||
      e.name == "compile_commands.json" || e.name == "CODEOWNERS" || e.name == "SECURITY.md" ||
      e.name == "CONTRIBUTING.md") {
    return true;
  }
  return e.extension == ".ttf" || e.extension == ".otf" || e.extension == ".woff" || e.extension == ".woff2" ||
         e.extension == ".png" || e.extension == ".jpg" || e.extension == ".jpeg" || e.extension == ".gif" ||
         e.extension == ".webp" || e.extension == ".ico" || e.extension == ".lock" || e.extension == ".spv" ||
         e.extension == ".bin" || e.extension == ".o" || e.extension == ".a";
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

struct SemanticColors {
  Color fg{};
  Color bg{};
};

[[nodiscard]] SemanticColors tool_status_colors(const Theme& th, std::string_view status) noexcept {
  if (status == "done") {
    return {.fg = th.green, .bg = th.green_soft};
  }
  if (status == "running") {
    return {.fg = th.accent, .bg = th.accent_soft};
  }
  if (status == "waiting") {
    return {.fg = th.amber, .bg = th.amber_soft};
  }
  if (status == "error" || status == "denied") {
    return {.fg = th.red, .bg = th.red_soft};
  }
  return {.fg = th.muted, .bg = th.panel};
}

struct AgentStatusInfo {
  std::string_view label;
  Color color{};
};

[[nodiscard]] AgentStatusInfo agent_status_info(const Theme& th, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::working:
      return {.label = "Working", .color = th.accent};
    case AgentOnlineStatus::waiting:
      return {.label = "Waiting", .color = th.amber};
    case AgentOnlineStatus::online:
      return {.label = "Online", .color = th.green};
    case AgentOnlineStatus::idle:
      return {.label = "Idle", .color = th.muted};
  }
  return {.label = "Idle", .color = th.muted};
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
  s.card_shadows = false;
  s.heading_rules = false;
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

// ---------------------------------------------------------------------------
// Shared Minimalist Inset-Grouped Inspector Primitives
// ---------------------------------------------------------------------------

void draw_inspector_card(UiCtx& ctx, Rect r) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  if (!th.dark) {
    ctx.dl.shadow(r, kCardRadius, 5.0F, 1.5F, th.shadow.with_alpha(0.032F));
  }
  ctx.dl.rect(r, kCardRadius, th.surface, th.dark ? th.line : th.line_soft, 1.0F);
  if (th.dark && r.w > kCardRadius * 2.0F + 6.0F) {
    ctx.dl.divider(r.x + kCardRadius,
                   r.y + 1.0F,
                   r.w - kCardRadius * 2.0F,
                   th.top_highlight.with_alpha(th.top_highlight.a * 0.55F),
                   1.0F);
  }
}

void draw_section_heading(UiCtx& ctx,
                          Rect r,
                          std::string_view title,
                          std::string_view right_meta,
                          Color meta_col,
                          bool collapsible = false,
                          bool expanded = true,
                          std::function<void()> on_toggle = {},
                          float right_reserve = 0.0F) {
  const Theme& th = ctx.theme;
  float tx = r.x + 2.0F;
  if (collapsible) {
    const Rect hit{r.x, r.y, std::max(40.0F, r.w - right_reserve), r.h};
    const bool hov = ctx.is_hovered(hit);
    ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
                r.x + 6.0F,
                r.center_y(),
                9.5F,
                hov ? th.text : th.muted);
    tx = r.x + 16.0F;
    ctx.add_hit(hit, std::move(on_toggle), CursorKind::pointer);
  }
  ctx.atlas.draw_text_centered_y(ctx.dl, tx, r.y, r.h, title, type::meta, th.muted, FontStyle::semibold);
  if (!right_meta.empty()) {
    const float mw = ctx.atlas.measure_text(right_meta, type::meta, FontStyle::medium);
    ctx.atlas.draw_text_centered_y(
        ctx.dl, r.x + r.w - right_reserve - mw - 2.0F, r.y, r.h, right_meta, type::meta, meta_col, FontStyle::medium);
  }
}

/// Draw the spring-gliding 3-tab segmented control (Threads | Context | Team) inset 12px.
float draw_inspector_tab_strip(UiCtx& ctx, Rect area, float y, InspectorViewState& state, std::size_t waiting_count) {
  constexpr float kInsetX = 12.0F;
  constexpr std::array<std::string_view, 3> kLabels{"Threads", "Context", "Team"};
  const Rect track{area.x + kInsetX, y, std::max(120.0F, area.w - kInsetX * 2.0F), kTabStripHeight};
  const int active_idx = inspector_tab_index(state.active_tab);
  draw_segmented_control(
      ctx,
      track,
      kLabels,
      active_idx,
      [&state, motion = ctx.motion](int idx) {
        const InspectorTab next_tab = kInspectorTabs[static_cast<std::size_t>(std::clamp(idx, 0, 2))].canonical_tab;
        if (inspector_tab_index(state.active_tab) != inspector_tab_index(next_tab)) {
          state.active_tab = next_tab;
          state.scroll.scroll_to(0.0F, true);
          if (motion != nullptr) {
            motion->snap_spring(widget_id("inspector.tab_enter"), 0.0F);
          }
        }
      },
      type::label,
      widget_id("inspector.tabs"));

  if (waiting_count > 0U && active_idx != 0) {
    const float tw0 = ctx.atlas.measure_text(kInspectorTabs[0].label, type::label, FontStyle::semibold);
    const float tw1 = ctx.atlas.measure_text(kInspectorTabs[1].label, type::label, FontStyle::semibold);
    const float tw2 = ctx.atlas.measure_text(kInspectorTabs[2].label, type::label, FontStyle::semibold);
    const float w_sum = (tw0 + 14.0F) + (tw1 + 14.0F) + (tw2 + 14.0F);
    const float inner_x = track.x + 3.0F;
    const float inner_w = std::max(1.0F, track.w - 6.0F);
    const float seg0_w = w_sum > 0.0F ? inner_w * ((tw0 + 14.0F) / w_sum) : inner_w / 3.0F;
    const float lbl_w = ctx.atlas.measure_text(kInspectorTabs[0].label, type::label, FontStyle::medium);
    const float dot_x = std::min(inner_x + seg0_w - 6.0F, inner_x + (seg0_w + lbl_w) * 0.5F + 6.5F);
    ctx.dl.circle(dot_x, track.center_y(), 2.5F, ctx.theme.amber);
  }
  return kTabStripHeight;
}

// ---------------------------------------------------------------------------
// Tab 0: Threads (Active Card -> Recent Tools Card -> Settled Card)
// ---------------------------------------------------------------------------

struct ThreadsLayout {
  std::vector<const CodingThreadView*> active{};
  std::vector<const CodingThreadView*> settled{};
  std::vector<float> active_heights{};
  std::vector<float> settled_heights{};
  std::size_t waiting_count{0U};
  std::size_t visible_settled{0U};
  std::size_t tool_count{0U};
  float active_card_h{0.0F};
  float tools_card_h{0.0F};
  float settled_card_h{0.0F};
  float total_h{0.0F};
};

constexpr float kActiveRowBaseH = 48.0F;
constexpr float kSettledRowBaseH = 42.0F;
constexpr float kToolRowH = 44.0F;
constexpr float kCardFooterBtnH = 32.0F;

[[nodiscard]] float measure_thread_row(FontAtlas& atlas,
                                       md::MarkdownCache& md_cache,
                                       const md::MarkdownStyle& md_style,
                                       const CodingThreadView& t,
                                       bool expanded,
                                       float content_w,
                                       bool is_active,
                                       const md::LayoutOptions& layout_options) {
  float h = is_active ? kActiveRowBaseH : kSettledRowBaseH;
  if (expanded) {
    const float detail_w = std::max(80.0F, content_w - 40.0F);
    const std::string_view detail_txt = t.detail_markdown.empty() ? std::string_view{t.summary} : t.detail_markdown;
    const float md_h =
        detail_txt.empty() ? 0.0F : md::measure_markdown(atlas, md_cache, detail_txt, md_style, detail_w, layout_options);
    h += 32.0F + md_h + (is_active ? 36.0F : 10.0F) + 12.0F;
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
    if (!include_thread(t)) {
      continue;
    }
    if (t.status == CodingThreadStatus::waiting_on_you) {
      out.active.push_back(&t);
      ++out.waiting_count;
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
  float h = 0.0F;

  // Section 1: Active Threads Card
  h += kSectionHeaderH;
  if (state.waiting_expanded) {
    h += kSectionHeaderGap;
    if (out.active.empty()) {
      out.active_card_h = 40.0F;
    } else {
      float ch = 8.0F;
      out.active_heights.reserve(out.active.size());
      for (const auto* t : out.active) {
        const float rh =
            measure_thread_row(atlas, md_cache, md_style, *t, state.selected_thread_id == t->id, content_w, true, lopt);
        out.active_heights.push_back(rh);
        ch += rh;
      }
      out.active_card_h = ch;
    }
    h += out.active_card_h;
  }

  // Section 2: Recent Tools Card
  h += kSectionGap + kSectionHeaderH + kSectionHeaderGap;
  out.tool_count = std::min(kMaxRecentTools, snap.computer.recent_tools.size());
  out.tools_card_h = out.tool_count == 0U ? 40.0F : (8.0F + static_cast<float>(out.tool_count) * kToolRowH);
  h += out.tools_card_h;

  // Section 3: Settled Threads Card
  h += kSectionGap + kSectionHeaderH;
  out.visible_settled = state.show_all_settled ? out.settled.size() : std::min(out.settled.size(), kCollapsedSettledLimit);
  if (state.settled_expanded) {
    h += kSectionHeaderGap;
    if (out.settled.empty()) {
      out.settled_card_h = 40.0F;
    } else {
      float ch = 8.0F;
      out.settled_heights.reserve(out.visible_settled);
      for (std::size_t i = 0U; i < out.visible_settled; ++i) {
        const auto* t = out.settled[i];
        const float rh =
            measure_thread_row(atlas, md_cache, md_style, *t, state.selected_thread_id == t->id, content_w, false, lopt);
        out.settled_heights.push_back(rh);
        ch += rh;
      }
      if (out.settled.size() > kCollapsedSettledLimit) {
        ch += kCardFooterBtnH;
      }
      out.settled_card_h = ch;
    }
    h += out.settled_card_h;
  }

  out.total_h = h;
  return out;
}

void draw_thread_card_row(UiCtx& ctx,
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
  const float base_h = is_active ? kActiveRowBaseH : kSettledRowBaseH;
  const Rect head{row.x + kRowInset, row.y, std::max(40.0F, row.w - kRowInset * 2.0F), base_h};
  const bool hovered = ctx.is_hovered(head);
  const float hov_t = ctx.smooth(widget_id("insp.th.hov", widget_id(t.id)), (hovered || expanded) ? 1.0F : 0.0F, 20.0F);

  if (show_divider) {
    ctx.dl.divider(row.x + 12.0F, row.y, std::max(0.0F, row.w - 24.0F), th.line_soft, 1.0F);
  }
  if (hov_t > 0.005F) {
    const Color bg = expanded ? th.hover.with_alpha(0.75F) : th.hover.with_alpha(0.60F * hov_t);
    ctx.dl.rect(Rect{head.x, head.y + 2.0F, head.w, base_h - 4.0F}, kRowRadius, bg);
  }

  // Crisp bare semantic status icon aligned with line 1 baseline
  const float icon_cx = head.x + 14.0F;
  const float icon_cy = head.y + (is_active ? 15.0F : 13.5F);
  if (t.status == CodingThreadStatus::waiting_on_you) {
    ctx.dl.icon(IconKind::bell, icon_cx, icon_cy, 12.5F, th.amber);
  } else if (t.status == CodingThreadStatus::running) {
    ctx.request_frame(FrameDemand::ambient);
    const float spin = std::fmod(ctx.time_sec * 0.9F, 1.0F);
    ctx.dl.progress_ring(icon_cx,
                         icon_cy,
                         4.8F,
                         0.30F + 0.50F * std::abs(std::sin(spin * 3.14159F)),
                         1.6F,
                         th.line_strong,
                         th.accent);
  } else {
    ctx.dl.icon(IconKind::check, icon_cx, icon_cy, 11.0F, th.muted);
  }

  const float tx = head.x + 28.0F;
  const float right_edge = head.x + head.w - 8.0F;

  ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
              right_edge - 4.0F,
              icon_cy,
              9.5F,
              lerp_color(th.muted, th.text, hov_t));

  const float title_w = std::max(40.0F, (right_edge - 14.0F) - tx);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 head.y + (is_active ? 6.0F : 4.5F),
                                 18.0F,
                                 t.title,
                                 type::label,
                                 is_active ? th.text : th.subtext,
                                 is_active ? FontStyle::semibold : FontStyle::medium,
                                 title_w,
                                 true);

  const float line2_y = head.y + (is_active ? 25.0F : 22.0F);
  const float av_cx = right_edge - 7.5F;
  const float av_cy = line2_y + 8.0F;
  draw_avatar_companion(ctx, av_cx, av_cy, 14.5F, t.assignee, CompanionMood::idle, false, 0.0F, false);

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
  const float meta_limit = av_cx - 12.0F;
  if (!meta.empty() && meta_limit > tx + 20.0F) {
    ctx.atlas.draw_text_centered_y(
        ctx.dl, tx, line2_y, 16.0F, meta, type::meta, th.muted, FontStyle::regular, meta_limit - tx, true);
  }

  ctx.add_hit(
      head,
      [&state, id = t.id]() { state.selected_thread_id = (state.selected_thread_id == id) ? std::string{} : id; },
      CursorKind::pointer);

  if (expanded) {
    const Rect detail_box{row.x + 10.0F, row.y + base_h + 2.0F, std::max(60.0F, row.w - 20.0F), row.h - base_h - 10.0F};
    ctx.dl.rect(detail_box, 8.0F, th.panel, th.line_soft, 1.0F);

    const auto& prof = companion_profile(t.assignee);
    draw_avatar_companion(ctx,
                          detail_box.x + 15.0F,
                          detail_box.y + 15.0F,
                          17.0F,
                          t.assignee,
                          CompanionMood::idle,
                          cbs.animate_companions,
                          0.0F,
                          false);
    ctx.atlas.draw_text_centered_y(
        ctx.dl, detail_box.x + 28.0F, detail_box.y + 6.0F, 18.0F, prof.name, type::label, th.text, FontStyle::semibold);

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

    const float dy = detail_box.y + 30.0F;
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
      const Rect settle_btn{detail_box.x + 10.0F, detail_box.y + detail_box.h - 34.0F, detail_box.w - 20.0F, 26.0F};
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

  // 1. Active Threads Card (Waiting + Running)
  const std::string active_cnt = std::to_string(layout.active.size());
  draw_section_heading(ctx,
                       Rect{x, cy, content_w, kSectionHeaderH},
                       "ACTIVE",
                       active_cnt,
                       layout.waiting_count > 0U ? th.amber : th.muted,
                       true,
                       state.waiting_expanded,
                       [&state]() { state.waiting_expanded = !state.waiting_expanded; });
  cy += kSectionHeaderH;

  if (state.waiting_expanded) {
    cy += kSectionHeaderGap;
    const Rect card{x, cy, content_w, layout.active_card_h};
    draw_inspector_card(ctx, card);
    if (layout.active.empty()) {
      ctx.atlas.draw_text_centered_y(
          ctx.dl, card.x + 14.0F, card.y, card.h, "All clear — nothing waiting", type::label, th.muted, FontStyle::regular);
    } else {
      float ry = card.y + 4.0F;
      for (std::size_t i = 0U; i < layout.active.size(); ++i) {
        const float rh = layout.active_heights[i];
        draw_thread_card_row(
            ctx, bridge, *layout.active[i], state, md_cache, md_style, cbs, Rect{card.x, ry, card.w, rh}, true, i > 0U);
        ry += rh;
      }
    }
    cy += card.h;
  }

  // 2. Recent Tools Card
  cy += kSectionGap;
  const std::string tools_cnt = std::to_string(layout.tool_count);
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "RECENT TOOLS", tools_cnt, th.muted);
  cy += kSectionHeaderH + kSectionHeaderGap;

  const Rect tools_card{x, cy, content_w, layout.tools_card_h};
  draw_inspector_card(ctx, tools_card);
  if (layout.tool_count == 0U) {
    ctx.atlas.draw_text_centered_y(
        ctx.dl, tools_card.x + 14.0F, tools_card.y, tools_card.h, "No recent tool runs", type::label, th.muted, FontStyle::regular);
  } else {
    float ty = tools_card.y + 4.0F;
    for (std::size_t i = 0U; i < layout.tool_count; ++i) {
      const auto& entry = snap.computer.recent_tools[i];
      const Rect row{tools_card.x, ty, tools_card.w, kToolRowH};
      const Rect inner_row{row.x + kRowInset, row.y + 2.0F, std::max(40.0F, row.w - kRowInset * 2.0F), row.h - 4.0F};
      if (i > 0U) {
        ctx.dl.divider(row.x + 12.0F, row.y, std::max(0.0F, row.w - 24.0F), th.line_soft, 1.0F);
      }
      const bool hovered = ctx.is_hovered(inner_row);
      const float hov_t = ctx.smooth(widget_id("insp.tool.hov", i), hovered ? 1.0F : 0.0F, 20.0F);
      if (hov_t > 0.005F) {
        ctx.dl.rect(inner_row, kRowRadius, th.hover.with_alpha(0.60F * hov_t));
      }

      const SemanticColors sc = tool_status_colors(th, entry.status);
      ctx.dl.icon(tool_icon_for(entry.tool_name), inner_row.x + 14.0F, inner_row.y + 12.0F, 12.5F, sc.fg);

      const bool is_live_state =
          (entry.status == "running" || entry.status == "waiting" || entry.status == "error" || entry.status == "denied");
      float right_x = inner_row.x + inner_row.w - 8.0F;
      if (is_live_state) {
        if (entry.status == "running") {
          ctx.request_frame(FrameDemand::ambient);
        }
        const float bw = std::ceil(ctx.atlas.measure_text(entry.status, type::meta, FontStyle::semibold) + 12.0F);
        const Rect badge{right_x - bw, inner_row.y + 3.0F, bw, 17.0F};
        ctx.dl.pill(badge, sc.bg);
        ctx.atlas.draw_text_centered_y(
            ctx.dl, badge.x + 6.0F, badge.y, badge.h, entry.status, type::meta, sc.fg, FontStyle::semibold);
        right_x = badge.x - 6.0F;
      } else {
        const std::string dur = entry.duration_ms > 0U ? format_duration_ms(entry.duration_ms) : entry.status;
        if (!dur.empty()) {
          const float dw = ctx.atlas.measure_text(dur, type::meta, FontStyle::mono);
          ctx.atlas.draw_text_centered_y(
              ctx.dl, right_x - dw, inner_row.y + 3.0F, 17.0F, dur, type::meta, th.muted, FontStyle::mono);
          right_x -= dw + 8.0F;
        }
      }

      const float tx = inner_row.x + 28.0F;
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     inner_row.y + 3.0F,
                                     17.0F,
                                     entry.tool_name,
                                     type::label,
                                     th.text,
                                     FontStyle::semibold,
                                     std::max(40.0F, right_x - tx),
                                     true);

      const float target_w = std::max(40.0F, inner_row.x + inner_row.w - 8.0F - tx);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     inner_row.y + 20.5F,
                                     15.5F,
                                     entry.target,
                                     type::meta,
                                     th.muted,
                                     FontStyle::mono,
                                     target_w,
                                     true);

      if (hovered && !entry.output_excerpt.empty()) {
        ctx.set_tooltip(inner_row, entry.output_excerpt);
      }
      ty += kToolRowH;
    }
  }
  cy += tools_card.h;

  // 3. Settled Threads Card
  cy += kSectionGap;
  const std::string settled_cnt = std::to_string(layout.settled.size());
  draw_section_heading(ctx,
                       Rect{x, cy, content_w, kSectionHeaderH},
                       "SETTLED",
                       settled_cnt,
                       th.muted,
                       true,
                       state.settled_expanded,
                       [&state]() { state.settled_expanded = !state.settled_expanded; });
  cy += kSectionHeaderH;

  if (state.settled_expanded) {
    cy += kSectionHeaderGap;
    const Rect card{x, cy, content_w, layout.settled_card_h};
    draw_inspector_card(ctx, card);
    if (layout.settled.empty()) {
      ctx.atlas.draw_text_centered_y(
          ctx.dl, card.x + 14.0F, card.y, card.h, "No settled threads yet", type::label, th.muted, FontStyle::regular);
    } else {
      float ry = card.y + 4.0F;
      for (std::size_t i = 0U; i < layout.visible_settled; ++i) {
        const float rh = layout.settled_heights[i];
        draw_thread_card_row(
            ctx, bridge, *layout.settled[i], state, md_cache, md_style, cbs, Rect{card.x, ry, card.w, rh}, false, i > 0U);
        ry += rh;
      }
      if (layout.settled.size() > kCollapsedSettledLimit) {
        ctx.dl.divider(card.x + 1.0F, ry, card.w - 2.0F, th.line_soft, 1.0F);
        const Rect foot{card.x + 1.0F, ry + 1.0F, card.w - 2.0F, kCardFooterBtnH - 2.0F};
        const bool hov = ctx.is_hovered(foot);
        const float ht = ctx.smooth(widget_id("insp.settled.more"), hov ? 1.0F : 0.0F, 20.0F);
        if (ht > 0.005F) {
          ctx.dl.rect_radii(foot, 0.0F, 0.0F, kCardRadius - 1.0F, kCardRadius - 1.0F, th.hover.with_alpha(ht));
        }
        const std::size_t hidden = layout.settled.size() - kCollapsedSettledLimit;
        const std::string lbl = state.show_all_settled ? std::string{"Show fewer"} : std::format("Show {} more", hidden);
        const float lw = ctx.atlas.measure_text(lbl, type::meta, FontStyle::medium);
        const Color fg = lerp_color(th.muted, th.accent, ht);
        ctx.atlas.draw_text_centered_y(
            ctx.dl, foot.center_x() - lw * 0.5F, foot.y, foot.h, lbl, type::meta, fg, FontStyle::medium);
        ctx.add_hit(foot, [&state]() { state.show_all_settled = !state.show_all_settled; }, CursorKind::pointer);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Tab 1: Context (Session Properties Card -> Memory Card -> Curated Files Card)
// ---------------------------------------------------------------------------

struct ContextLayout {
  std::vector<const WorkspaceFileEntry*> files{};
  std::size_t total_workspace_files{0U};
  float session_card_h{78.0F};
  float memory_card_h{0.0F};
  float files_card_h{0.0F};
  float total_h{0.0F};
};

constexpr float kNoteCardRowH = 52.0F;
constexpr float kFileCardRowH = 33.0F;

[[nodiscard]] ContextLayout layout_context_tab(const AgentSnapshot& snap, bool has_files_cb) {
  ContextLayout out{};
  out.files.reserve(kMaxContextFiles);

  for (const auto& entry : snap.workspace_files) {
    if (!entry.is_dir) {
      ++out.total_workspace_files;
    }
  }

  for (const auto& entry : snap.workspace_files) {
    if (!entry.is_dir && entry.depth == 0U && !is_low_signal_context_file(entry) && out.files.size() < kMaxContextFiles) {
      out.files.push_back(&entry);
    }
  }
  for (const auto& entry : snap.workspace_files) {
    if (!entry.is_dir && entry.depth > 0U && !is_low_signal_context_file(entry) &&
        (is_code_extension(entry.extension) || is_config_file(entry)) && out.files.size() < kMaxContextFiles) {
      out.files.push_back(&entry);
    }
  }
  if (out.files.size() < kMaxContextFiles) {
    for (const auto& entry : snap.workspace_files) {
      if (!entry.is_dir && !is_low_signal_context_file(entry) && !std::ranges::contains(out.files, &entry) &&
          out.files.size() < kMaxContextFiles) {
        out.files.push_back(&entry);
      }
    }
  }

  out.memory_card_h = snap.notes.empty() ? 42.0F : (8.0F + static_cast<float>(snap.notes.size()) * kNoteCardRowH);
  const float browse_h = (has_files_cb && !out.files.empty()) ? kCardFooterBtnH : 0.0F;
  out.files_card_h = out.files.empty() ? 42.0F : (8.0F + static_cast<float>(out.files.size()) * kFileCardRowH + browse_h);

  out.total_h = (kSectionHeaderH + kSectionHeaderGap + out.session_card_h) + kSectionGap +
                (kSectionHeaderH + kSectionHeaderGap + out.memory_card_h) + kSectionGap +
                (kSectionHeaderH + kSectionHeaderGap + out.files_card_h);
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

  // -------------------------------------------------------------------------
  // Section 1: Compact Session Properties Card (Model, Cache, Context Window)
  // -------------------------------------------------------------------------
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "SESSION", "", th.muted);
  cy += kSectionHeaderH + kSectionHeaderGap;

  const Rect sess_card{x, cy, content_w, layout.session_card_h};
  draw_inspector_card(ctx, sess_card);
  {
    std::uint64_t ctx_used = 0U;
    std::uint64_t ctx_limit = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
    double cache_pct = 0.0;
    for (const auto& m : std::views::reverse(snap.messages)) {
      if (m.ctx_used_tokens > 0U) {
        ctx_used = m.ctx_used_tokens;
        if (m.ctx_limit_tokens > 0U) {
          ctx_limit = m.ctx_limit_tokens;
        }
        cache_pct = m.cache_hit_pct;
        break;
      }
    }
    const float ratio = std::clamp(
        static_cast<float>(static_cast<double>(ctx_used) / static_cast<double>(std::max<std::uint64_t>(1U, ctx_limit))),
        0.0F,
        1.0F);
    const Color bar_col = (ratio > 0.88F) ? th.red : ((ratio > 0.68F) ? th.amber : th.accent);

    // Row 1: Model name (left) + Cache hit percentage (right)
    const std::string model = compact_model_name(snap.settings.model_name);
    float row1_right = sess_card.x + sess_card.w - 12.0F;
    if (cache_pct > 0.1) {
      const std::string cache_lbl = std::format("{:.1f}% cache", cache_pct);
      const float cw = ctx.atlas.measure_text(cache_lbl, type::meta, FontStyle::medium);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, row1_right - cw, sess_card.y + 10.0F, 18.0F, cache_lbl, type::meta, th.green, FontStyle::medium);
      row1_right -= cw + 10.0F;
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   sess_card.x + 12.0F,
                                   sess_card.y + 10.0F,
                                   18.0F,
                                   model,
                                   type::label,
                                   th.text,
                                   FontStyle::semibold,
                                   std::max(40.0F, row1_right - (sess_card.x + 12.0F)),
                                   true);

    // Row 2: Thin 4px progress bar
    const Rect track{sess_card.x + 12.0F, sess_card.y + 38.0F, std::max(40.0F, sess_card.w - 24.0F), 4.0F};
    ctx.dl.pill(track, th.panel);
    const float fill_w = ratio > 0.005F ? std::max(4.0F, track.w * ratio) : 0.0F;
    if (fill_w > 0.0F) {
      ctx.dl.pill(Rect{track.x, track.y, fill_w, track.h}, bar_col);
    }

    // Row 3: Tabular token usage + percentage
    const std::string usage_str =
        std::format("{} / {} tokens", format_tokens_compact(ctx_used), format_tokens_compact(ctx_limit));
    const std::string pct_str = std::format("{:.0f}%", static_cast<double>(ratio) * 100.0);
    const float pct_w = ctx.atlas.measure_text(pct_str, type::meta, FontStyle::medium);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   sess_card.x + 12.0F,
                                   sess_card.y + 50.0F,
                                   16.0F,
                                   usage_str,
                                   type::meta,
                                   th.muted,
                                   FontStyle::regular,
                                   std::max(40.0F, sess_card.w - 30.0F - pct_w),
                                   true);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   sess_card.x + sess_card.w - 12.0F - pct_w,
                                   sess_card.y + 50.0F,
                                   16.0F,
                                   pct_str,
                                   type::meta,
                                   th.subtext,
                                   FontStyle::medium);
  }
  cy += sess_card.h + kSectionGap;

  // -------------------------------------------------------------------------
  // Section 2: Scoped Memory Notes Card
  // -------------------------------------------------------------------------
  const float mem_right_reserve = cbs.on_open_memory_view ? 24.0F : 0.0F;
  const std::string mem_cnt = std::to_string(snap.notes.size());
  draw_section_heading(
      ctx, Rect{x, cy, content_w, kSectionHeaderH}, "MEMORY", mem_cnt, th.muted, false, true, {}, mem_right_reserve);
  if (cbs.on_open_memory_view) {
    draw_icon_button(ctx,
                     Rect{x + content_w - 20.0F, cy, 20.0F, 20.0F},
                     IconKind::external_link,
                     cbs.on_open_memory_view,
                     "Open Memory view",
                     false,
                     11.0F,
                     6.0F,
                     widget_id("insp.mem.open"));
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  const Rect mem_card{x, cy, content_w, layout.memory_card_h};
  draw_inspector_card(ctx, mem_card);
  if (snap.notes.empty()) {
    ctx.atlas.draw_text_centered_y(
        ctx.dl, mem_card.x + 14.0F, mem_card.y, mem_card.h, "No scoped memory notes", type::label, th.muted, FontStyle::regular);
  } else {
    float ny = mem_card.y + 4.0F;
    for (std::size_t i = 0U; i < snap.notes.size(); ++i) {
      const auto& note = snap.notes[i];
      const Rect row{mem_card.x, ny, mem_card.w, kNoteCardRowH};
      const Rect inner{row.x + kRowInset, row.y + 2.0F, std::max(40.0F, row.w - kRowInset * 2.0F), row.h - 4.0F};
      if (i > 0U) {
        ctx.dl.divider(row.x + 12.0F, row.y, std::max(0.0F, row.w - 24.0F), th.line_soft, 1.0F);
      }
      const bool hovered = ctx.is_hovered(inner);
      const float hov_t = ctx.smooth(widget_id("insp.note.hov", i), hovered ? 1.0F : 0.0F, 20.0F);
      if (hov_t > 0.005F) {
        ctx.dl.rect(inner, kRowRadius, th.hover.with_alpha(0.60F * hov_t));
      }

      const bool is_shared = (note.scope == "shared");
      const std::string_view scope_lbl = is_shared ? "Shared" : "Personal";
      const Color scope_col = is_shared ? th.green : th.muted;
      const float sw = ctx.atlas.measure_text(scope_lbl, type::meta, FontStyle::medium);
      const float right_edge = inner.x + inner.w - 8.0F;

      const std::string payload = std::format("{}\n\n{}", note.title, note.body);
      ctx.add_hit(
          inner,
          [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, payload]() {
            trigger_copy(copy_cb, toast_cb, payload, "Copied note");
          },
          CursorKind::pointer);

      // Quiet scope text at rest; smoothly crossfades into a Copy icon button on hover
      if (hov_t < 0.98F) {
        const float prev_op = ctx.dl.opacity();
        ctx.dl.set_opacity(prev_op * (1.0F - hov_t));
        ctx.atlas.draw_text_centered_y(
            ctx.dl, right_edge - sw, inner.y + 5.0F, 18.0F, scope_lbl, type::meta, scope_col, FontStyle::medium);
        ctx.dl.set_opacity(prev_op);
      }
      if (hov_t > 0.02F) {
        const float prev_op = ctx.dl.opacity();
        ctx.dl.set_opacity(prev_op * hov_t);
        const Rect copy_r{right_edge - 22.0F, inner.y + 3.0F, 22.0F, 22.0F};
        draw_icon_button(
            ctx,
            copy_r,
            IconKind::copy,
            [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, payload]() {
              trigger_copy(copy_cb, toast_cb, payload, "Copied note");
            },
            "Copy note",
            false,
            11.5F,
            6.0F);
        ctx.dl.set_opacity(prev_op);
      }

      const float tx = inner.x + 10.0F;
      const float right_reserve = std::max(sw, 22.0F) + 8.0F;
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     inner.y + 5.0F,
                                     18.0F,
                                     note.title,
                                     type::label,
                                     th.text,
                                     FontStyle::semibold,
                                     std::max(40.0F, right_edge - right_reserve - tx),
                                     true);

      const std::string snippet = collapse_single_line(note.body, 110U);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     inner.y + 24.5F,
                                     16.0F,
                                     snippet,
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular,
                                     std::max(40.0F, right_edge - tx),
                                     true);

      if (hovered && !note.body.empty()) {
        ctx.set_tooltip(inner, note.body);
      }
      ny += kNoteCardRowH;
    }
  }
  cy += mem_card.h + kSectionGap;

  // -------------------------------------------------------------------------
  // Section 3: Curated Key Workspace Files Card
  // -------------------------------------------------------------------------
  const std::string files_cnt = std::to_string(layout.total_workspace_files);
  draw_section_heading(
      ctx, Rect{x, cy, content_w, kSectionHeaderH}, "KEY FILES", files_cnt, th.muted, false, true, {}, 24.0F);
  draw_icon_button(
      ctx,
      Rect{x + content_w - 20.0F, cy, 20.0F, 20.0F},
      IconKind::refresh,
      [&bridge, toast_cb = ctx.on_show_toast]() {
        bridge.refresh_workspace_files();
        trigger_toast(toast_cb, "Files refreshed");
      },
      "Refresh files",
      false,
      11.5F,
      6.0F,
      widget_id("inspector.files.refresh"));
  cy += kSectionHeaderH + kSectionHeaderGap;

  const Rect files_card{x, cy, content_w, layout.files_card_h};
  draw_inspector_card(ctx, files_card);
  if (layout.files.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   files_card.x + 14.0F,
                                   files_card.y,
                                   files_card.h,
                                   "No workspace files",
                                   type::label,
                                   th.muted,
                                   FontStyle::regular);
    return;
  }

  float fy = files_card.y + 4.0F;
  const float vis_top = body_rect.y - kFileCardRowH;
  const float vis_bot = body_rect.y + body_rect.h + kFileCardRowH;
  for (std::size_t i = 0U; i < layout.files.size(); ++i) {
    if (fy + kFileCardRowH < vis_top || fy > vis_bot) {
      fy += kFileCardRowH;
      continue;
    }
    const WorkspaceFileEntry& entry = *layout.files[i];
    const Rect row{files_card.x, fy, files_card.w, kFileCardRowH};
    const Rect inner{row.x + kRowInset, row.y + 1.5F, std::max(40.0F, row.w - kRowInset * 2.0F), row.h - 3.0F};
    if (i > 0U) {
      ctx.dl.divider(row.x + 12.0F, row.y, std::max(0.0F, row.w - 24.0F), th.line_soft, 1.0F);
    }
    const bool hovered = ctx.is_hovered(inner);
    const float hov_t = ctx.smooth(widget_id("insp.file.hov", i), hovered ? 1.0F : 0.0F, 22.0F);
    if (hov_t > 0.005F) {
      ctx.dl.rect(inner, kRowRadius, th.hover.with_alpha(0.68F * hov_t));
    }

    IconKind ficon = IconKind::file_code;
    Color fcol = th.muted;
    if (is_doc_extension(entry.extension)) {
      ficon = IconKind::book;
      fcol = th.subtext;
    } else if (is_code_extension(entry.extension)) {
      ficon = IconKind::file_code;
      fcol = th.accent;
    } else if (is_config_file(entry)) {
      ficon = IconKind::sliders;
      fcol = th.subtext;
    }
    ctx.dl.icon(ficon, inner.x + 14.0F, inner.center_y(), 12.5F, fcol);

    const std::string sz = format_file_size(entry.size_bytes);
    const float sw = ctx.atlas.measure_text(sz, type::meta, FontStyle::mono);
    const float right_x = inner.x + inner.w - 8.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl, right_x - sw, inner.y, inner.h, sz, type::meta, th.muted, FontStyle::mono);

    const float tx = inner.x + 28.0F;
    const float max_nw = std::max(40.0F, right_x - sw - 8.0F - tx);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   tx,
                                   inner.y,
                                   inner.h,
                                   entry.name,
                                   type::label,
                                   lerp_color(th.subtext, th.text, hov_t),
                                   FontStyle::medium,
                                   max_nw,
                                   true);

    if (hovered) {
      ctx.set_tooltip(inner, entry.rel_path);
    }
    ctx.add_hit(
        inner,
        [open_file = cbs.on_open_file, rel = entry.rel_path]() {
          if (open_file) {
            open_file(rel);
          }
        },
        CursorKind::pointer);
    fy += kFileCardRowH;
  }

  if (cbs.on_open_files_view) {
    ctx.dl.divider(files_card.x + 1.0F, fy, files_card.w - 2.0F, th.line_soft, 1.0F);
    const Rect foot{files_card.x + 1.0F, fy + 1.0F, files_card.w - 2.0F, kCardFooterBtnH - 2.0F};
    const bool hov = ctx.is_hovered(foot);
    const float ht = ctx.smooth(widget_id("insp.files.browse"), hov ? 1.0F : 0.0F, 20.0F);
    if (ht > 0.005F) {
      ctx.dl.rect_radii(foot, 0.0F, 0.0F, kCardRadius - 1.0F, kCardRadius - 1.0F, th.hover.with_alpha(ht));
    }
    const Color fg = lerp_color(th.muted, th.accent, ht);
    const std::string_view lbl = "Browse all workspace files";
    const float lw = ctx.atlas.measure_text(lbl, type::meta, FontStyle::medium);
    const float sx = foot.center_x() - (lw + 12.0F) * 0.5F;
    ctx.atlas.draw_text_centered_y(ctx.dl, sx, foot.y, foot.h, lbl, type::meta, fg, FontStyle::medium);
    ctx.dl.icon(IconKind::chevron_right, sx + lw + 7.0F, foot.center_y(), 9.5F, fg);
    ctx.add_hit(foot, cbs.on_open_files_view, CursorKind::pointer);
  }
}

// ---------------------------------------------------------------------------
// Tab 2: Team (In Room Grouped Card -> Other Grouped Card)
// ---------------------------------------------------------------------------

struct TeamPartition {
  std::vector<const AgentMemberState*> in_room{};
  std::vector<const AgentMemberState*> others{};
  std::size_t working_count{0U};
  std::size_t waiting_count{0U};
  float in_room_card_h{0.0F};
  float others_card_h{0.0F};
  float total_h{0.0F};
};

constexpr float kTeamCardRowH = 52.0F;

[[nodiscard]] TeamPartition layout_team_tab(const AgentSnapshot& snap, const ConversationSummary* active_conv) {
  TeamPartition out{};
  const bool has_room_list = (active_conv != nullptr && !active_conv->members.empty());
  for (const auto& a : snap.agents) {
    if (!has_room_list || std::ranges::contains(active_conv->members, a.id)) {
      out.in_room.push_back(&a);
      if (a.status == AgentOnlineStatus::working) {
        ++out.working_count;
      } else if (a.status == AgentOnlineStatus::waiting) {
        ++out.waiting_count;
      }
    } else {
      out.others.push_back(&a);
    }
  }
  out.in_room_card_h = out.in_room.empty() ? 42.0F : (8.0F + static_cast<float>(out.in_room.size()) * kTeamCardRowH);
  out.others_card_h = out.others.empty() ? 0.0F : (8.0F + static_cast<float>(out.others.size()) * kTeamCardRowH);

  float h = kSectionHeaderH + kSectionHeaderGap + out.in_room_card_h;
  if (!out.others.empty()) {
    h += kSectionGap + kSectionHeaderH + kSectionHeaderGap + out.others_card_h;
  }
  out.total_h = h;
  return out;
}

void draw_team_card_row(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        const AgentMemberState& a,
                        const InspectorCallbacks& cbs,
                        Rect row,
                        bool show_divider) {
  const Theme& th = ctx.theme;
  const Rect inner{row.x + kRowInset, row.y + 2.0F, std::max(40.0F, row.w - kRowInset * 2.0F), row.h - 4.0F};
  const bool hovered = ctx.is_hovered(inner);
  const bool is_lead = (a.id == snap.lead_companion);

  if (show_divider) {
    ctx.dl.divider(row.x + 12.0F, row.y, std::max(0.0F, row.w - 24.0F), th.line_soft, 1.0F);
  }
  const float hov_t = ctx.smooth(widget_id("insp.team.hov", static_cast<std::uint64_t>(a.id)), hovered ? 1.0F : 0.0F, 20.0F);
  const Color cutout_bg = lerp_color(th.surface, th.hover, hov_t * 0.68F);
  if (hov_t > 0.005F) {
    ctx.dl.rect(inner, kRowRadius, th.hover.with_alpha(0.68F * hov_t));
  }

  const CompanionMood mood =
      (a.status == AgentOnlineStatus::working)
          ? CompanionMood::working
          : (a.status == AgentOnlineStatus::waiting ? CompanionMood::guarding : CompanionMood::idle);
  const float av_cx = inner.x + 21.0F;
  const float av_cy = inner.center_y();
  draw_avatar_companion(ctx, av_cx, av_cy, 27.0F, a.id, mood, cbs.animate_companions, 0.0F, true, a.status, cutout_bg);

  ctx.add_hit(
      inner,
      [open_dm = cbs.on_select_agent_dm, id = a.id]() {
        if (open_dm) {
          open_dm(id);
        }
      },
      CursorKind::pointer);

  const float tx = inner.x + 41.0F;
  float right_limit = inner.x + inner.w - 8.0F;

  if (!is_lead && hovered) {
    const float btn_w = std::ceil(ctx.atlas.measure_text("Set lead", type::meta, FontStyle::semibold) + 14.0F);
    const Rect set_lead_r{right_limit - btn_w, inner.center_y() - 11.0F, btn_w, 22.0F};
    const bool btn_hov = ctx.is_hovered(set_lead_r);
    ctx.dl.rect(set_lead_r,
                6.0F,
                btn_hov ? th.accent_soft : (th.dark ? th.raised : th.surface),
                btn_hov ? th.accent_line : th.line,
                1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   set_lead_r.x + 7.0F,
                                   set_lead_r.y,
                                   set_lead_r.h,
                                   "Set lead",
                                   type::meta,
                                   btn_hov ? th.accent : th.text,
                                   FontStyle::semibold);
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
    const float mw = ctx.atlas.measure_text(model, type::meta, FontStyle::mono);
    if (right_limit - mw > tx + 44.0F) {
      ctx.atlas.draw_text_centered_y(
          ctx.dl, right_limit - mw, inner.y + 6.0F, 18.0F, model, type::meta, th.muted, FontStyle::mono);
      right_limit -= mw + 6.0F;
    }
  }

  // Line 1: Name + optional subtle Lead tag
  const float name_w = ctx.atlas.measure_text(a.name, type::ui, FontStyle::semibold);
  const float max_name_w = std::max(36.0F, right_limit - tx);
  ctx.atlas.draw_text_centered_y(
      ctx.dl, tx, inner.y + 6.0F, 18.0F, a.name, type::ui, th.text, FontStyle::semibold, max_name_w, true);
  if (is_lead && tx + name_w + 42.0F <= right_limit) {
    draw_badge(ctx, tx + name_w + 6.0F, inner.y + 6.0F, "Lead", th.accent_soft, th.accent, type::meta);
  }

  // Line 2: role title + quiet live status label on the right
  float line2_right = (!is_lead && hovered) ? right_limit : (inner.x + inner.w - 8.0F);
  if (is_lead || !hovered) {
    const AgentStatusInfo st = agent_status_info(th, a.status);
    const float st_w = ctx.atlas.measure_text(st.label, type::meta, FontStyle::medium);
    if (line2_right - st_w - 8.0F > tx + 48.0F) {
      ctx.atlas.draw_text_centered_y(
          ctx.dl, line2_right - st_w, inner.y + 25.0F, 16.0F, st.label, type::meta, st.color, FontStyle::medium);
      line2_right -= st_w + 8.0F;
    }
  }
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 tx,
                                 inner.y + 25.0F,
                                 16.0F,
                                 a.role_title,
                                 type::meta,
                                 th.muted,
                                 FontStyle::regular,
                                 std::max(36.0F, line2_right - tx),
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
  float cy = y;

  // Quiet inline room activity summary in the section header
  std::string room_meta;
  if (part.working_count > 0U && part.waiting_count > 0U) {
    room_meta = std::format("{} working · {} waiting", part.working_count, part.waiting_count);
  } else if (part.working_count > 0U) {
    room_meta = std::format("{} working", part.working_count);
  } else if (part.waiting_count > 0U) {
    room_meta = std::format("{} waiting", part.waiting_count);
  } else {
    room_meta = std::to_string(part.in_room.size());
  }
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "IN ROOM", room_meta, th.muted);
  cy += kSectionHeaderH + kSectionHeaderGap;

  const Rect room_card{x, cy, content_w, part.in_room_card_h};
  draw_inspector_card(ctx, room_card);
  if (part.in_room.empty()) {
    ctx.atlas.draw_text_centered_y(
        ctx.dl, room_card.x + 14.0F, room_card.y, room_card.h, "No companions in room", type::label, th.muted, FontStyle::regular);
  } else {
    float ry = room_card.y + 4.0F;
    for (std::size_t i = 0U; i < part.in_room.size(); ++i) {
      draw_team_card_row(ctx, bridge, snap, *part.in_room[i], cbs, Rect{room_card.x, ry, room_card.w, kTeamCardRowH}, i > 0U);
      ry += kTeamCardRowH;
    }
  }
  cy += room_card.h;

  if (!part.others.empty()) {
    cy += kSectionGap;
    const std::string other_cnt = std::to_string(part.others.size());
    draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "OTHER", other_cnt, th.muted);
    cy += kSectionHeaderH + kSectionHeaderGap;

    const Rect other_card{x, cy, content_w, part.others_card_h};
    draw_inspector_card(ctx, other_card);
    float ry = other_card.y + 4.0F;
    for (std::size_t i = 0U; i < part.others.size(); ++i) {
      draw_team_card_row(ctx, bridge, snap, *part.others[i], cbs, Rect{other_card.x, ry, other_card.w, kTeamCardRowH}, i > 0U);
      ry += kTeamCardRowH;
    }
  }
}

}  // namespace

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

  const ConversationSummary* active_conv = find_active_conversation(snap);

  std::size_t waiting_count = 0U;
  for (const auto& t : snap.coding_threads) {
    if (t.status == CodingThreadStatus::waiting_on_you) {
      ++waiting_count;
    }
  }

  // -------------------------------------------------------------------------
  // 1. Docked 48px Flat Top Header (aligned pixel-for-pixel with Chat header)
  // -------------------------------------------------------------------------
  const Rect header{area.x + 1.0F, area.y, std::max(0.0F, area.w - 1.0F), kHeaderBarHeight};
  ctx.dl.divider(header.x, header.y + header.h - 1.0F, header.w, th.line, 1.0F);

  constexpr float kCloseSize = 28.0F;
  const Rect close_btn{header.x + header.w - 10.0F - kCloseSize,
                       header.y + (header.h - kCloseSize) * 0.5F,
                       kCloseSize,
                       kCloseSize};

  const float title_x = header.x + 14.0F;
  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       title_x,
                                                       header.y,
                                                       header.h,
                                                       "Inspector",
                                                       type::body,
                                                       th.text,
                                                       FontStyle::semibold,
                                                       std::max(40.0F, close_btn.x - title_x - 8.0F),
                                                       true);
  if (active_conv != nullptr && !active_conv->title.empty()) {
    const float sub_x = title_x + title_w + 8.0F;
    const float sub_avail = close_btn.x - 8.0F - sub_x;
    if (sub_avail >= 48.0F) {
      ctx.atlas.draw_text_centered_y(
          ctx.dl, sub_x, header.y + 0.5F, header.h, active_conv->title, type::meta, th.muted, FontStyle::regular, sub_avail, true);
    }
  }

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
      8.0F,
      widget_id("inspector.hdr.close"));

  // -------------------------------------------------------------------------
  // 2. Spacious 3-Tab Segmented Control (Threads | Context | Team)
  // -------------------------------------------------------------------------
  const float tabs_y = area.y + kHeaderBarHeight + 10.0F;
  const float tabs_h = draw_inspector_tab_strip(ctx, area, tabs_y, state, waiting_count);
  const float div_y = tabs_y + tabs_h + 10.0F;
  ctx.dl.divider(area.x + 1.0F, div_y, std::max(0.0F, area.w - 1.0F), th.line_soft, 1.0F);

  // -------------------------------------------------------------------------
  // 3. Scrollable Active Tab Body (Minimalist Inset-Grouped Cards)
  // -------------------------------------------------------------------------
  const Rect body_rect{area.x + 1.0F,
                       div_y + 1.0F,
                       std::max(40.0F, area.w - 1.0F),
                       std::max(40.0F, area.y + area.h - div_y - 1.0F)};
  ctx.register_scroll_region(body_rect, &state.scroll);

  constexpr float kPadX = 12.0F;
  constexpr float kPadTop = 12.0F;
  constexpr float kPadBottom = 18.0F;
  const float content_x = body_rect.x + kPadX;
  const float content_w = std::max(80.0F, body_rect.w - kPadX * 2.0F);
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
    context_layout = layout_context_tab(snap, static_cast<bool>(cbs.on_open_files_view));
    tab_content_h = context_layout.total_h;
  } else {
    team_layout = layout_team_tab(snap, active_conv);
    tab_content_h = team_layout.total_h;
  }

  state.scroll.set_bounds(kPadTop + tab_content_h + kPadBottom, body_rect.h);
  state.scroll.step(ctx.dt_sec);

  ctx.push_clip(body_rect);
  const float tab_enter_t = std::clamp(ctx.spring(widget_id("inspector.tab_enter"), 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float tab_dy = (1.0F - tab_enter_t) * 4.5F;
  const float prev_tab_op = ctx.dl.opacity();
  if (tab_enter_t < 0.999F) {
    ctx.dl.set_opacity(prev_tab_op * (0.55F + 0.45F * tab_enter_t));
  }
  const float start_y = body_rect.y + kPadTop + tab_dy - state.scroll.scroll_y;

  if (tab_idx == 0) {
    draw_threads_tab(ctx, bridge, snap, threads_layout, state, md_cache, md_style, cbs, content_x, start_y, content_w);
  } else if (tab_idx == 1) {
    draw_context_tab(ctx, bridge, snap, context_layout, cbs, body_rect, content_x, start_y, content_w);
  } else {
    draw_team_tab(ctx, bridge, snap, team_layout, cbs, content_x, start_y, content_w);
  }

  ctx.dl.set_opacity(prev_tab_op);
  ctx.pop_clip();
  draw_scrollbar(ctx, body_rect, state.scroll, kInspectorScrollId);
}

}  // namespace orangutan::vkui
