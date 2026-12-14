#include "view_agents_tasks.hpp"

#include <algorithm>
#include <array>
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

constexpr float kStudioHeaderHeight = kTopBarHeight;
constexpr float kAgentsMinLeftWidth = 240.0F;
constexpr float kAgentsMaxLeftWidth = 420.0F;
constexpr float kAgentsDetailMaxWidth = 760.0F;
constexpr float kTasksDetailMaxWidth = 720.0F;

constexpr std::uint64_t kAgentsScrollId = widget_id("view.agents.scroll");
constexpr std::uint64_t kAgentsListScrollId = widget_id("view.agents.list_scroll");
constexpr std::uint64_t kAgentsSplitterId = widget_id("view.agents.splitter");
constexpr std::uint64_t kAgentsHandbookEditorId = widget_id("view.agents.handbook");

constexpr std::uint64_t kTasksListScrollId = widget_id("view.tasks.list_scroll");
constexpr std::uint64_t kTasksDetailScrollId = widget_id("view.tasks.detail_scroll");
constexpr std::uint64_t kTasksNewTitleEditorId = widget_id("view.tasks.new_title");
constexpr std::uint64_t kTasksSplitterId = widget_id("view.tasks.splitter");

constexpr std::array<CompanionId, 6> kAllCompanions{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
};

constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};

[[nodiscard]] std::size_t companion_slot(CompanionId id) noexcept {
  const auto idx = static_cast<std::size_t>(id);
  return idx < 6U ? idx : 0U;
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

[[nodiscard]] std::string_view effort_badge_text(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return "Low";
    case ReasoningEffort::medium:
      return "Medium";
    case ReasoningEffort::high:
      return "High";
    case ReasoningEffort::xhigh:
      return "XHigh";
  }
  return "High";
}

[[nodiscard]] CompanionMood mood_for_agent(const AgentMemberState& agent) noexcept {
  switch (agent.status) {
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

struct StatusVisual {
  std::string_view label;
  Color bg;
  Color fg;
};

[[nodiscard]] StatusVisual agent_status_visual(const Theme& th, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return {"Online", th.green_soft, th.green};
    case AgentOnlineStatus::working:
      return {"Working", th.accent_soft, th.accent};
    case AgentOnlineStatus::waiting:
      return {"Waiting", th.amber_soft, th.amber};
    case AgentOnlineStatus::idle:
      return {"Idle", th.panel, th.muted};
  }
  return {"Idle", th.panel, th.muted};
}

[[nodiscard]] std::string format_tokens_compact(std::uint64_t tokens) {
  if (tokens == 0U) {
    return "0";
  }
  const double v = static_cast<double>(tokens);
  if (v >= 1'000'000'000.0) {
    return std::format("{:.1f}B", v / 1'000'000'000.0);
  }
  if (v >= 1'000'000.0) {
    return std::format("{:.1f}M", v / 1'000'000.0);
  }
  if (v >= 1'000.0) {
    return std::format("{:.1f}K", v / 1'000.0);
  }
  return std::format("{}", tokens);
}

[[nodiscard]] std::string format_usd(double usd) {
  if (usd <= 0.0) {
    return "$0.00";
  }
  if (usd < 0.01) {
    return "<$0.01";
  }
  const std::string raw = std::format("{:.2f}", usd);
  const std::size_t dot = raw.find('.');
  const std::size_t int_len = (dot == std::string::npos) ? raw.size() : dot;
  if (int_len <= 3U) {
    return "$" + raw;
  }
  std::string out;
  out.reserve(raw.size() + 3U);
  out.push_back('$');
  for (std::size_t i = 0U; i < int_len; ++i) {
    if (i > 0U && (int_len - i) % 3U == 0U) {
      out.push_back(',');
    }
    out.push_back(raw[i]);
  }
  if (dot != std::string::npos) {
    out.append(raw.substr(dot));
  }
  return out;
}

[[nodiscard]] std::vector<std::string> build_model_choices(const AgentSnapshot& snap, std::string_view current_model) {
  std::vector<std::string> models = snap.settings.available_models;
  if (models.empty()) {
    models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
  }
  if (!current_model.empty() && !std::ranges::contains(models, current_model)) {
    models.insert(models.begin(), std::string{current_model});
  }
  return models;
}

[[nodiscard]] std::string compact_model_chip(std::string_view model, bool shorten) {
  if (!shorten) {
    return std::string{model};
  }
  if (model.starts_with("claude-")) {
    return std::string{model.substr(7U)};
  }
  if (model == "orangutan-local-demo") {
    return "local-demo";
  }
  return std::string{model};
}

[[nodiscard]] float measure_chip_rows_height(FontAtlas& atlas,
                                             const std::vector<std::string>& labels,
                                             float max_w,
                                             float chip_h,
                                             float gap_x,
                                             float gap_y) {
  if (labels.empty()) {
    return chip_h;
  }
  float x = 0.0F;
  int rows = 1;
  for (const auto& lbl : labels) {
    const float w = std::ceil(atlas.measure_text(lbl, 11.8F, FontStyle::medium) + 20.0F);
    if (x > 0.0F && x + w > max_w) {
      ++rows;
      x = 0.0F;
    }
    x += w + gap_x;
  }
  return static_cast<float>(rows) * chip_h + static_cast<float>(rows - 1) * gap_y;
}

void draw_cutout_status_dot(UiCtx& ctx,
                            float avatar_cx,
                            float avatar_cy,
                            float avatar_size,
                            AgentOnlineStatus status,
                            Color cutout_bg,
                            CompanionId id,
                            bool animate) {
  const float radius = avatar_size * 0.5F;
  const float dot_r = std::clamp(avatar_size * 0.125F, 3.6F, 5.4F);
  const float dx = avatar_cx + radius * 0.70F;
  const float dy = avatar_cy + radius * 0.70F;
  const Color dot_col = agent_status_visual(ctx.theme, status).fg;

  if (animate && status == AgentOnlineStatus::working) {
    constexpr float kPi = 3.14159265F;
    const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F + static_cast<float>(id) * kPi * 0.35F);
    ctx.dl.circle(dx, dy, dot_r + 1.8F + pulse * 1.4F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.45F)));
  }
  ctx.dl.circle(dx, dy, dot_r + 1.8F, cutout_bg);
  ctx.dl.circle(dx, dy, dot_r, dot_col);
}

void draw_mini_sparkline(UiCtx& ctx, Rect box, std::span<const float> values, Color bar_col) {
  if (box.w < 16.0F || box.h < 8.0F) {
    return;
  }
  const float baseline_y = box.y + box.h;
  ctx.dl.divider(box.x, baseline_y, box.w, ctx.theme.line_soft, 1.0F);
  if (values.empty()) {
    return;
  }

  const std::size_t target_bars =
      std::clamp(static_cast<std::size_t>(box.w / 3.8F), std::size_t{12U}, std::size_t{36U});
  std::vector<float> binned;
  binned.reserve(target_bars);
  float peak = 0.0F;
  for (std::size_t b = 0U; b < target_bars; ++b) {
    const std::size_t start = (b * values.size()) / target_bars;
    const std::size_t end = std::max(start + 1U, ((b + 1U) * values.size()) / target_bars);
    float sum = 0.0F;
    std::size_t cnt = 0U;
    for (std::size_t i = start; i < end && i < values.size(); ++i) {
      sum += std::max(0.0F, values[i]);
      ++cnt;
    }
    const float avg = cnt > 0U ? (sum / static_cast<float>(cnt)) : 0.0F;
    peak = std::max(peak, avg);
    binned.push_back(avg);
  }
  if (peak <= 1e-6F) {
    return;
  }

  const float slot_w = box.w / static_cast<float>(binned.size());
  const float bar_gap = slot_w >= 4.0F ? 1.2F : 0.7F;
  const float bar_w = std::max(1.2F, slot_w - bar_gap);
  const float inset = (slot_w - bar_w) * 0.5F;
  for (std::size_t b = 0U; b < binned.size(); ++b) {
    const float norm = std::clamp(binned[b] / peak, 0.0F, 1.0F);
    if (norm <= 0.01F) {
      continue;
    }
    const float bh = std::max(2.0F, norm * (box.h - 2.0F));
    const float bx = box.x + static_cast<float>(b) * slot_w + inset;
    ctx.dl.rect(Rect{bx, baseline_y - bh, bar_w, bh}, std::min(1.2F, bar_w * 0.4F), bar_col);
  }
}

struct ThreadStatusMeta {
  std::string_view label;
  IconKind icon;
  Color fg;
  Color bg;
};

[[nodiscard]] ThreadStatusMeta thread_status_meta(const Theme& th, CodingThreadStatus status) noexcept {
  switch (status) {
    case CodingThreadStatus::waiting_on_you:
      return {"Waiting on you", IconKind::alert_circle, th.amber, th.amber_soft};
    case CodingThreadStatus::running:
      return {"Running", IconKind::play, th.accent, th.accent_soft};
    case CodingThreadStatus::settled:
      return {"Settled", IconKind::check_circle, th.green, th.green_soft};
  }
  return {"Settled", IconKind::check_circle, th.green, th.green_soft};
}

[[nodiscard]] bool matches_thread_filter(CodingThreadStatus status, int filter_idx) noexcept {
  switch (filter_idx) {
    case 1:
      return status == CodingThreadStatus::waiting_on_you;
    case 2:
      return status == CodingThreadStatus::running;
    case 3:
      return status == CodingThreadStatus::settled;
    default:
      return true;
  }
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

}  // namespace

// ---------------------------------------------------------------------------
// Agents Team Studio (Full-Height Native Master-Detail + Draggable Splitter)
// ---------------------------------------------------------------------------

TextEditor* active_editor(AgentsViewState& state, std::uint64_t focus_id) {
  if (focus_id == kAgentsHandbookEditorId) {
    return &state.handbook_editor;
  }
  return nullptr;
}

void render_agents_view(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        Rect area,
                        AgentsViewState& state,
                        std::function<void(CompanionId)> on_open_agent_dm,
                        std::function<void(std::uint64_t)> on_set_focus) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  for (float& bounce : state.pet_bounces) {
    if (bounce > 0.0F) {
      bounce = std::max(0.0F, bounce - ctx.dt_sec * 2.6F);
    }
  }

  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.bg);

  // -------------------------------------------------------------------------
  // Sleek 52px Top Architectural Header Bar
  // -------------------------------------------------------------------------
  const Rect header_rect{area.x, area.y, area.w, kStudioHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  constexpr float kHeaderPadX = 20.0F;
  const FontMetrics title_fm = ctx.atlas.metrics(16.0F, FontStyle::semibold);
  const float base_y = header_rect.y + title_fm.baseline_offset_for_center(header_rect.h);

  const float title_x = header_rect.x + kHeaderPadX;
  const float title_w =
      ctx.atlas.draw_text_baseline(ctx.dl, title_x, base_y, "Agents", 16.0F, th.text, FontStyle::semibold);

  const auto& lead_prof = companion_profile(snap.lead_companion);
  const std::string sub_text = std::format("{} companions · Lead: {}", snap.agents.size(), lead_prof.name);

  std::size_t cnt_online = 0U;
  std::size_t cnt_working = 0U;
  std::size_t cnt_waiting = 0U;
  for (const auto& a : snap.agents) {
    if (a.status == AgentOnlineStatus::online) {
      ++cnt_online;
    } else if (a.status == AgentOnlineStatus::working) {
      ++cnt_working;
    } else if (a.status == AgentOnlineStatus::waiting) {
      ++cnt_waiting;
    }
  }
  std::string presence_text;
  if (cnt_online > 0U) {
    presence_text = std::format("{} online", cnt_online);
  }
  if (cnt_working > 0U) {
    if (!presence_text.empty()) {
      presence_text.append(" · ");
    }
    presence_text.append(std::format("{} working", cnt_working));
  }
  if (cnt_waiting > 0U) {
    if (!presence_text.empty()) {
      presence_text.append(" · ");
    }
    presence_text.append(std::format("{} waiting", cnt_waiting));
  }

  const float presence_w =
      presence_text.empty() ? 0.0F : ctx.atlas.measure_text(presence_text, 12.0F, FontStyle::regular);
  const float sub_x = title_x + title_w + 22.0F;
  const float sub_avail = (header_rect.x + header_rect.w - kHeaderPadX) - sub_x;
  const bool show_presence = !presence_text.empty() && sub_avail > presence_w + 180.0F;

  if (sub_avail > 60.0F) {
    ctx.dl.vdivider(title_x + title_w + 11.0F, header_rect.center_y() - 7.0F, 14.0F, th.line_strong, 1.0F);
    const float sub_max_w = show_presence ? std::max(40.0F, sub_avail - presence_w - 20.0F) : sub_avail;
    ctx.atlas.draw_text_baseline(ctx.dl, sub_x, base_y, sub_text, 12.5F, th.muted, FontStyle::regular, sub_max_w, true);
  }
  if (show_presence) {
    ctx.atlas.draw_text_baseline(ctx.dl,
                                 header_rect.x + header_rect.w - kHeaderPadX - presence_w,
                                 base_y,
                                 presence_text,
                                 12.0F,
                                 th.muted,
                                 FontStyle::regular);
  }

  ctx.dl.divider(header_rect.x, header_rect.y + header_rect.h - 1.0F, header_rect.w, th.line, 1.0F);

  // -------------------------------------------------------------------------
  // Full-Height Master-Detail Body & Draggable Vertical Splitter
  // -------------------------------------------------------------------------
  const Rect body_rect{area.x, area.y + kStudioHeaderHeight, area.w, std::max(0.0F, area.h - kStudioHeaderHeight)};
  if (body_rect.h <= 16.0F) {
    return;
  }

  // Resolve active selected agent (defaults to Oran when present).
  const AgentMemberState* selected = nullptr;
  for (const auto& a : snap.agents) {
    if (a.id == state.selected_agent) {
      selected = &a;
      break;
    }
  }
  if (selected == nullptr && !snap.agents.empty()) {
    state.selected_agent = snap.agents.front().id;
    selected = &snap.agents.front();
  }

  // Sync live inline configuration editor when opening, switching agent, or resetting via Escape.
  std::vector<std::string> models;
  if (selected != nullptr) {
    models = build_model_choices(snap, selected->assigned_model);
    if (state.editing_agent != selected->id) {
      int matched_idx = 0;
      for (std::size_t mi = 0U; mi < models.size(); ++mi) {
        if (models[mi] == selected->assigned_model) {
          matched_idx = static_cast<int>(mi);
          break;
        }
      }
      state.editing_model_idx = matched_idx;
      state.editing_effort = selected->reasoning_effort;
      state.handbook_editor.set_text(selected->handbook_excerpt, true);
      state.editing_agent = selected->id;
    }
    if (state.editing_model_idx < 0 || static_cast<std::size_t>(state.editing_model_idx) >= models.size()) {
      state.editing_model_idx = 0;
    }
  }

  // Process draggable splitter before pane layout for zero-lag reflow.
  const float min_left = std::min(kAgentsMinLeftWidth, body_rect.w * 0.42F);
  const float max_left = std::clamp(body_rect.w - 360.0F, min_left, kAgentsMaxLeftWidth);
  float left_w = std::clamp(state.left_width, min_left, max_left);
  float splitter_x = std::round(body_rect.x + left_w);
  Rect gutter{splitter_x - 3.0F, body_rect.y, 6.0F, body_rect.h};

  bool splitter_dragging = (ctx.active_drag_id == kAgentsSplitterId);
  const bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      left_w = std::clamp(ctx.mouse_x - body_rect.x, min_left, max_left);
      state.left_width = left_w;
      splitter_x = std::round(body_rect.x + left_w);
      gutter = Rect{splitter_x - 3.0F, body_rect.y, 6.0F, body_rect.h};
      ctx.desired_cursor = CursorKind::ew_resize;
    } else {
      ctx.active_drag_id = 0ULL;
      splitter_dragging = false;
    }
  } else if (ctx.mouse_pressed && splitter_hovered && ctx.active_drag_id == 0ULL) {
    ctx.active_drag_id = kAgentsSplitterId;
    splitter_dragging = true;
    ctx.desired_cursor = CursorKind::ew_resize;
  }

  const Rect left_pane{body_rect.x, body_rect.y, std::max(40.0F, splitter_x - body_rect.x), body_rect.h};
  const Rect right_pane{splitter_x + 1.0F,
                        body_rect.y,
                        std::max(0.0F, body_rect.x + body_rect.w - (splitter_x + 1.0F)),
                        body_rect.h};

  // Subtle tonal separation: whisper-cool sidebar list on left, crisp canvas on right.
  const Color left_bg = th.sidebar;
  ctx.dl.rect(left_pane, 0.0F, left_bg);
  ctx.dl.rect(right_pane, 0.0F, th.bg);

  // -------------------------------------------------------------------------
  // Left Pane: Flat Hairline-Divided Agent List (no card boxes)
  // -------------------------------------------------------------------------
  const bool show_squad_footer = left_pane.h >= 240.0F && !snap.agents.empty();
  constexpr float kSquadFooterH = 58.0F;
  const Rect list_vp{left_pane.x,
                     left_pane.y,
                     left_pane.w,
                     show_squad_footer ? std::max(40.0F, left_pane.h - kSquadFooterH) : left_pane.h};

  state.list_scroll.step(ctx.dt_sec);
  ctx.push_clip(list_vp);

  float ly = list_vp.y - state.list_scroll.scroll_y;
  const float list_start_y = ly;

  if (snap.agents.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 list_vp.x + 16.0F,
                                 ly + 20.0F,
                                 std::max(40.0F, list_vp.w - 32.0F),
                                 "No companions configured.",
                                 12.5F,
                                 th.muted);
    ly += 52.0F;
  } else {
    constexpr float kRowH = 66.0F;
    const auto& week = snap.usage.range_7d;

    for (std::size_t i = 0U; i < snap.agents.size(); ++i) {
      const AgentMemberState& agent = snap.agents[i];
      const auto& prof = companion_profile(agent.id);
      const Rect row{list_vp.x, ly, list_vp.w, kRowH};
      const bool is_selected = (selected != nullptr && agent.id == selected->id);
      const bool is_lead = (snap.lead_companion == agent.id);
      const bool hovered = ctx.is_hovered(row);

      Color row_bg = left_bg;
      if (is_selected) {
        row_bg = th.selected;
        ctx.dl.rect(row, 0.0F, row_bg);
        ctx.dl.rect(Rect{row.x, row.y, 2.5F, row.h}, 0.0F, th.accent);
      } else if (hovered) {
        row_bg = th.hover.with_alpha(0.75F);
        ctx.dl.rect(row, 0.0F, row_bg);
      }

      // 34px animated 2D mascot with seamless row-matched cutout status dot.
      const std::size_t slot = companion_slot(agent.id);
      const float av_cx = row.x + 16.0F + 17.0F;
      const float av_cy = row.center_y();
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            34.0F,
                            agent.id,
                            mood_for_agent(agent),
                            true,
                            state.pet_bounces[slot],
                            false);
      draw_cutout_status_dot(ctx, av_cx, av_cy, 34.0F, agent.status, row_bg, agent.id, true);

      const float tx = row.x + 62.0F;
      const float right_edge = row.x + row.w - 14.0F;
      const float avail_w = std::max(40.0F, right_edge - tx);

      // Lookup 7d token total for crisp right-aligned telemetry.
      std::uint64_t tok_7d = agent.total_tokens;
      if (const auto uit = std::ranges::find(week.agents, agent.id, &AgentUsageSummary::companion_id);
          uit != week.agents.end()) {
        tok_7d = uit->total_tokens;
      }

      // Line 1: SemiBold name + optional Lead badge + right-aligned token total.
      const std::string tok_str = format_tokens_compact(tok_7d);
      const FontStyle tok_style = is_selected ? FontStyle::semibold : FontStyle::medium;
      const float tok_w = ctx.atlas.measure_text(tok_str, 11.8F, tok_style);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     right_edge - tok_w,
                                     row.y + 12.0F,
                                     20.0F,
                                     tok_str,
                                     11.8F,
                                     is_selected ? th.selected_text : th.subtext,
                                     tok_style);

      const std::string display_name = agent.name.empty() ? std::string{prof.name} : agent.name;
      const float lead_reserve = is_lead ? 42.0F : 0.0F;
      const float name_max_w = std::max(28.0F, avail_w - tok_w - 8.0F - lead_reserve);
      const float drawn_name_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                                tx,
                                                                row.y + 12.0F,
                                                                20.0F,
                                                                display_name,
                                                                13.5F,
                                                                is_selected ? th.selected_text : th.text,
                                                                FontStyle::semibold,
                                                                name_max_w,
                                                                true);
      if (is_lead && tx + drawn_name_w + 6.0F + 34.0F <= right_edge - tok_w - 6.0F) {
        draw_badge(ctx,
                   tx + drawn_name_w + 6.0F,
                   row.y + 13.0F,
                   "Lead",
                   is_selected ? th.surface : th.accent_soft,
                   th.accent,
                   9.8F,
                   th.accent_line);
      }

      // Line 2: muted role title + right-aligned compact model chip.
      const bool tight_row = avail_w < 195.0F;
      const std::string model_chip = compact_model_chip(agent.assigned_model, tight_row);
      const float chip_tw = ctx.atlas.measure_text(model_chip, 9.8F, FontStyle::mono);
      const float chip_w = std::ceil(chip_tw + 10.0F);
      float chip_reserve = 0.0F;
      if (avail_w > chip_w + 48.0F) {
        chip_reserve = chip_w + 8.0F;
        const Rect chip_r{right_edge - chip_w, row.y + 37.0F, chip_w, 17.0F};
        ctx.dl.rect(chip_r, 4.0F, is_selected ? th.surface.with_alpha(0.88F) : th.panel, th.line_soft, 1.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       chip_r.x + 5.0F,
                                       chip_r.y,
                                       chip_r.h,
                                       model_chip,
                                       9.8F,
                                       th.muted,
                                       FontStyle::mono);
      }

      const std::string_view role = agent.role_title.empty() ? prof.role_title : std::string_view{agent.role_title};
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     row.y + 36.0F,
                                     19.0F,
                                     role,
                                     11.4F,
                                     th.muted,
                                     FontStyle::regular,
                                     std::max(24.0F, avail_w - chip_reserve),
                                     true);

      // Subtle hairline row separator.
      if (i + 1U < snap.agents.size()) {
        ctx.dl.divider(row.x + 14.0F, row.y + row.h - 1.0F, std::max(0.0F, row.w - 28.0F), th.line_soft, 1.0F);
      }

      ctx.add_hit(
          row,
          [&state, cid = agent.id, slot]() {
            if (state.selected_agent != cid) {
              state.selected_agent = cid;
              state.editing_agent.reset();
              state.scroll.scroll_to(0.0F, true);
            }
            state.pet_bounces[slot] = 0.55F;
          },
          CursorKind::pointer);

      ly += kRowH;
    }
  }

  ctx.pop_clip();
  state.list_scroll.set_bounds(ly - list_start_y + 8.0F, list_vp.h);
  ctx.register_scroll_region(list_vp, &state.list_scroll);
  draw_scrollbar(ctx, list_vp, state.list_scroll, kAgentsListScrollId);

  if (show_squad_footer) {
    const Rect footer{left_pane.x, left_pane.y + left_pane.h - kSquadFooterH, left_pane.w, kSquadFooterH};
    ctx.dl.rect(footer, 0.0F, th.panel.with_alpha(th.dark ? 0.50F : 0.65F));
    ctx.dl.divider(footer.x, footer.y, footer.w, th.line, 1.0F);

    const auto& week = snap.usage.range_7d;
    const float fx = footer.x + 16.0F;
    const float fr = footer.x + footer.w - 16.0F;

    const std::string tot_tok = format_tokens_compact(week.grand_total_tokens) + " tok";
    const float ttw = ctx.atlas.measure_text(tot_tok, 12.0F, FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   fx,
                                   footer.y + 9.0F,
                                   18.0F,
                                   "7d Squad Volume",
                                   11.2F,
                                   th.muted,
                                   FontStyle::medium);
    ctx.atlas
        .draw_text_centered_y(ctx.dl, fr - ttw, footer.y + 9.0F, 18.0F, tot_tok, 12.0F, th.text, FontStyle::semibold);

    const std::string tot_usd = format_usd(week.grand_total_cost_usd);
    const float tuw = ctx.atlas.measure_text(tot_usd, 11.5F, FontStyle::medium);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   fx,
                                   footer.y + 30.0F,
                                   18.0F,
                                   "Estimated Spend",
                                   11.0F,
                                   th.muted,
                                   FontStyle::regular);
    ctx.atlas
        .draw_text_centered_y(ctx.dl, fr - tuw, footer.y + 30.0F, 18.0F, tot_usd, 11.5F, th.subtext, FontStyle::medium);
  }

  // -------------------------------------------------------------------------
  // Right Pane: Fluid Full-Height Agent Inspector & Live Inline Config
  // -------------------------------------------------------------------------
  if (right_pane.w > 48.0F) {
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(right_pane);

    const float pad_x = std::clamp(right_pane.w * 0.035F, 24.0F, 32.0F);
    const float content_w = std::min(kAgentsDetailMaxWidth, std::max(220.0F, right_pane.w - pad_x * 2.0F - 10.0F));
    const float ix = right_pane.x + pad_x;
    float iy = right_pane.y + 24.0F - state.scroll.scroll_y;
    const float detail_start_y = iy;

    if (selected == nullptr) {
      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   ix,
                                   iy + 16.0F,
                                   content_w,
                                   "Select a companion to inspect configuration.",
                                   13.5F,
                                   th.muted);
      iy += 56.0F;
    } else {
      const AgentMemberState& sel = *selected;
      const auto& prof = companion_profile(sel.id);
      const bool is_lead = (snap.lead_companion == sel.id);
      const std::size_t slot = companion_slot(sel.id);
      const StatusVisual sv = agent_status_visual(th, sel.status);
      const std::string display_name = sel.name.empty() ? std::string{prof.name} : sel.name;

      // 1. Hero Profile Row: 56px clickable mascot + identity + restrained 30px actions
      constexpr float kHeroAvatarSize = 56.0F;
      const float av_cx = ix + kHeroAvatarSize * 0.5F;
      const float av_cy = iy + kHeroAvatarSize * 0.5F;
      const Rect avatar_hit{ix - 2.0F, iy - 2.0F, kHeroAvatarSize + 4.0F, kHeroAvatarSize + 4.0F};
      if (ctx.is_hovered(avatar_hit)) {
        ctx.dl.circle(av_cx, av_cy, kHeroAvatarSize * 0.56F, prof.accent.with_alpha(th.dark ? 0.16F : 0.10F));
        ctx.set_tooltip(avatar_hit, std::format("Say hi to {}", display_name));
      }
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            kHeroAvatarSize,
                            sel.id,
                            mood_for_agent(sel),
                            true,
                            state.pet_bounces[slot],
                            false);
      draw_cutout_status_dot(ctx, av_cx, av_cy, kHeroAvatarSize, sel.status, th.bg, sel.id, true);
      ctx.add_hit(
          avatar_hit,
          [&state, slot, name = display_name, greet = std::string{prof.greeting}, toast_fn = ctx.on_show_toast]() {
            state.pet_bounces[slot] = 1.0F;
            if (toast_fn) {
              toast_fn(std::format("{}: {}", name, greet));
            }
          },
          CursorKind::pointer);

      constexpr float kActBtnH = 30.0F;
      constexpr float kMsgBtnW = 104.0F;
      constexpr float kLeadBtnW = 90.0F;
      const float actions_w = is_lead ? kMsgBtnW : (kMsgBtnW + 8.0F + kLeadBtnW);
      const bool inline_actions = content_w >= 460.0F;
      const float act_y = iy + (kHeroAvatarSize - kActBtnH) * 0.5F;

      if (inline_actions) {
        const float msg_x = ix + content_w - kMsgBtnW;
        draw_button(
            ctx,
            Rect{msg_x, act_y, kMsgBtnW, kActBtnH},
            "Message",
            ButtonVariant::primary,
            [cb = on_open_agent_dm, cid = sel.id]() {
              if (cb) {
                cb(cid);
              }
            },
            IconKind::chat);
        if (!is_lead) {
          draw_button(ctx,
                      Rect{msg_x - 8.0F - kLeadBtnW, act_y, kLeadBtnW, kActBtnH},
                      "Set Lead",
                      ButtonVariant::secondary,
                      [&bridge, cid = sel.id, name = display_name, toast_fn = ctx.on_show_toast]() {
                        bridge.set_lead_companion(cid);
                        if (toast_fn) {
                          toast_fn(std::format("{} is now squad lead", name));
                        }
                      });
        }
      }

      const float mx = ix + kHeroAvatarSize + 16.0F;
      const float mw =
          std::max(60.0F, content_w - (kHeroAvatarSize + 16.0F) - (inline_actions ? (actions_w + 16.0F) : 0.0F));

      // Line 1: Name + Chinese nickname + Status badge (+ Lead pill) on clean baseline
      const FontMetrics name_fm = ctx.atlas.metrics(18.5F, FontStyle::semibold);
      const float name_base_y = iy + 4.0F + name_fm.baseline_offset_for_center(24.0F);
      const float name_w =
          ctx.atlas
              .draw_text_baseline(ctx.dl, mx, name_base_y, display_name, 18.5F, th.text, FontStyle::semibold, mw, true);
      float cur_x = mx + name_w + 8.0F;
      if (!prof.nickname.empty() && cur_x + 36.0F < mx + mw) {
        const float nick_w = ctx.atlas.draw_text_baseline(ctx.dl,
                                                          cur_x,
                                                          name_base_y,
                                                          prof.nickname,
                                                          13.0F,
                                                          th.muted,
                                                          FontStyle::regular,
                                                          std::max(10.0F, mx + mw - cur_x),
                                                          true);
        cur_x += nick_w + 10.0F;
      }
      if (cur_x + 48.0F < mx + mw) {
        const float sw = draw_badge(ctx, cur_x, iy + 6.0F, sv.label, sv.bg, sv.fg, 10.4F);
        cur_x += sw + 6.0F;
      }
      if (is_lead && cur_x + 40.0F < mx + mw) {
        draw_badge(ctx, cur_x, iy + 6.0F, "Lead", th.accent_soft, th.accent, 10.4F, th.accent_line);
      }

      // Line 2: role title + live current task line
      const std::string_view role = sel.role_title.empty() ? prof.role_title : std::string_view{sel.role_title};
      const std::string_view task =
          sel.current_task.empty() ? std::string_view{"Standing by"} : std::string_view{sel.current_task};
      const std::string hero_sub = std::format("{}  ·  {}", role, task);
      ctx.dl.circle(mx + 3.5F, iy + 41.0F, 2.8F, sv.fg);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     mx + 12.0F,
                                     iy + 32.0F,
                                     18.0F,
                                     hero_sub,
                                     12.4F,
                                     th.subtext,
                                     FontStyle::regular,
                                     std::max(24.0F, mw - 12.0F),
                                     true);

      iy += kHeroAvatarSize;

      if (!inline_actions) {
        iy += 12.0F;
        draw_button(
            ctx,
            Rect{ix, iy, kMsgBtnW, kActBtnH},
            "Message",
            ButtonVariant::primary,
            [cb = on_open_agent_dm, cid = sel.id]() {
              if (cb) {
                cb(cid);
              }
            },
            IconKind::chat);
        if (!is_lead) {
          draw_button(ctx,
                      Rect{ix + kMsgBtnW + 8.0F, iy, kLeadBtnW, kActBtnH},
                      "Set Lead",
                      ButtonVariant::secondary,
                      [&bridge, cid = sel.id, name = display_name, toast_fn = ctx.on_show_toast]() {
                        bridge.set_lead_companion(cid);
                        if (toast_fn) {
                          toast_fn(std::format("{} is now squad lead", name));
                        }
                      });
        }
        iy += kActBtnH;
      }

      iy += 18.0F;
      ctx.dl.divider(ix, iy, content_w, th.line, 1.0F);
      iy += 18.0F;

      // 2. Performance & Telemetry Strip (3 flat hairline-divided cells + inline sparkline)
      const auto& week = snap.usage.range_7d;
      const AgentUsageSummary* usage_row = nullptr;
      if (const auto uit = std::ranges::find(week.agents, sel.id, &AgentUsageSummary::companion_id);
          uit != week.agents.end()) {
        usage_row = &(*uit);
      }

      const std::uint64_t tok_7d = usage_row != nullptr ? usage_row->total_tokens : sel.total_tokens;
      const double cost_7d = usage_row != nullptr ? usage_row->total_cost_usd : sel.total_cost_usd;
      const double share_pct = usage_row != nullptr ? usage_row->share_pct : 0.0;
      const std::uint64_t hatched_tok = usage_row != nullptr ? usage_row->hatched_tokens : 0U;
      const double hatched_pct =
          tok_7d > 0U ? (100.0 * static_cast<double>(hatched_tok) / static_cast<double>(tok_7d)) : 0.0;

      constexpr float kStripH = 86.0F;
      const Rect strip{ix, iy, content_w, kStripH};
      ctx.dl.rect(strip, 8.0F, th.panel.with_alpha(th.dark ? 0.68F : 0.58F), th.line, 1.0F);

      const float c1_w = std::round(content_w * 0.42F);
      const float c2_w = std::round(content_w * 0.25F);
      const float c3_w = std::max(60.0F, content_w - c1_w - c2_w);
      const float c1_x = strip.x;
      const float c2_x = c1_x + c1_w;
      const float c3_x = c2_x + c2_w;

      ctx.dl.vdivider(c2_x, strip.y + 12.0F, strip.h - 24.0F, th.line_soft, 1.0F);
      ctx.dl.vdivider(c3_x, strip.y + 12.0F, strip.h - 24.0F, th.line_soft, 1.0F);

      // Cell 1: 7d Tokens + Mini Inline Sparkline
      {
        const float px = c1_x + 16.0F;
        const float pw = std::max(40.0F, c1_w - 32.0F);
        ctx.atlas.draw_text(ctx.dl, px, strip.y + 12.0F, "7d Tokens", 11.0F, th.muted, FontStyle::medium);
        const std::string share_lbl = std::format("{:.0f}% of squad", std::round(share_pct));
        const float slw = ctx.atlas.measure_text(share_lbl, 10.8F, FontStyle::regular);
        if (pw > slw + 68.0F) {
          ctx.atlas.draw_text(ctx.dl, px + pw - slw, strip.y + 12.0F, share_lbl, 10.8F, th.muted, FontStyle::regular);
        }

        const std::string tok_val = format_tokens_compact(tok_7d);
        const float tvw =
            ctx.atlas.draw_text(ctx.dl, px, strip.y + 31.0F, tok_val, 18.0F, th.text, FontStyle::semibold);
        const float spark_x = px + tvw + 14.0F;
        const float spark_w = (px + pw) - spark_x;
        if (usage_row != nullptr && spark_w >= 44.0F) {
          const Color bar_col = th.chart_colors[usage_row->color_index % th.chart_colors.size()];
          draw_mini_sparkline(ctx, Rect{spark_x, strip.y + 30.0F, spark_w, 22.0F}, usage_row->sparkline, bar_col);
        }
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     px,
                                     strip.y + 62.0F,
                                     pw,
                                     std::format("{} coding threads", format_tokens_compact(hatched_tok)),
                                     10.8F,
                                     th.muted,
                                     FontStyle::regular);
      }

      // Cell 2: Est. Cost
      {
        const float px = c2_x + 16.0F;
        const float pw = std::max(40.0F, c2_w - 32.0F);
        ctx.atlas.draw_text(ctx.dl, px, strip.y + 12.0F, "Est. Cost", 11.0F, th.muted, FontStyle::medium);
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     px,
                                     strip.y + 31.0F,
                                     pw,
                                     format_usd(cost_7d),
                                     18.0F,
                                     th.text,
                                     FontStyle::semibold);
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     px,
                                     strip.y + 62.0F,
                                     pw,
                                     std::format("{:.0f}% hatched share", std::round(hatched_pct)),
                                     10.8F,
                                     th.muted,
                                     FontStyle::regular);
      }

      // Cell 3: Active Model & Effort
      {
        const float px = c3_x + 16.0F;
        const float pw = std::max(40.0F, c3_w - 32.0F);
        ctx.atlas.draw_text(ctx.dl, px, strip.y + 12.0F, "Active Model & Effort", 11.0F, th.muted, FontStyle::medium);
        ctx.atlas.draw_text_ellipsis(ctx.dl,
                                     px,
                                     strip.y + 33.0F,
                                     pw,
                                     sel.assigned_model,
                                     13.6F,
                                     th.text,
                                     FontStyle::semibold);
        draw_badge(ctx,
                   px,
                   strip.y + 57.0F,
                   std::format("{} effort", effort_badge_text(sel.reasoning_effort)),
                   th.accent_soft,
                   th.accent,
                   10.2F,
                   th.accent_line);
      }

      iy += kStripH + 22.0F;

      // 3. Inline Configuration Section (always accessible, zero modal toggle)
      const std::string chosen_model =
          !models.empty() ? models[static_cast<std::size_t>(state.editing_model_idx)] : sel.assigned_model;
      const bool is_dirty = (chosen_model != sel.assigned_model) || (state.editing_effort != sel.reasoning_effort) ||
                            (trim_copy(state.handbook_editor.text()) != trim_copy(sel.handbook_excerpt));

      ctx.atlas.draw_text(ctx.dl, ix, iy, "Configuration", 13.8F, th.text, FontStyle::semibold);
      const std::string_view cfg_hint = is_dirty ? "Unsaved changes" : "Synced to runtime";
      const float hint_w = ctx.atlas.measure_text(cfg_hint, 11.5F, FontStyle::medium);
      ctx.atlas.draw_text(ctx.dl,
                          ix + content_w - hint_w,
                          iy + 2.0F,
                          cfg_hint,
                          11.5F,
                          is_dirty ? th.amber : th.muted,
                          FontStyle::medium);
      iy += 26.0F;

      // Model selector pills
      ctx.atlas.draw_text(ctx.dl, ix, iy, "Model", 11.8F, th.subtext, FontStyle::medium);
      iy += 20.0F;

      const float chips_h = measure_chip_rows_height(ctx.atlas, models, content_w, 28.0F, 6.0F, 6.0F);
      float chip_x = ix;
      float chip_y = iy;
      for (std::size_t mi = 0U; mi < models.size(); ++mi) {
        const float cw = std::ceil(ctx.atlas.measure_text(models[mi], 11.8F, FontStyle::medium) + 20.0F);
        if (chip_x > ix && chip_x + cw > ix + content_w) {
          chip_x = ix;
          chip_y += 34.0F;
        }
        const Rect chip_rect{chip_x, chip_y, cw, 28.0F};
        const bool active_m = (static_cast<int>(mi) == state.editing_model_idx);
        const bool hov = ctx.is_hovered(chip_rect);
        const Color bg = active_m ? th.accent_soft : (hov ? th.hover : th.surface);
        const Color border = active_m ? th.accent_line : (hov ? th.line_strong : th.line);
        const Color fg = active_m ? th.accent : th.text;
        ctx.dl.rect(chip_rect, 7.0F, bg, border, 1.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       chip_rect.x + 10.0F,
                                       chip_rect.y,
                                       chip_rect.h,
                                       models[mi],
                                       11.8F,
                                       fg,
                                       active_m ? FontStyle::semibold : FontStyle::medium);
        ctx.add_hit(
            chip_rect,
            [&state, idx = static_cast<int>(mi)]() { state.editing_model_idx = idx; },
            CursorKind::pointer);
        chip_x += cw + 6.0F;
      }
      iy += chips_h + 14.0F;

      // Reasoning Effort segmented control
      ctx.atlas.draw_text(ctx.dl, ix, iy, "Reasoning Effort", 11.8F, th.subtext, FontStyle::medium);
      iy += 20.0F;
      const float seg_w = std::min(304.0F, content_w);
      draw_segmented_control(
          ctx,
          Rect{ix, iy, seg_w, 30.0F},
          kEffortLabels,
          effort_to_index(state.editing_effort),
          [&state](int idx) { state.editing_effort = index_to_effort(idx); },
          12.0F);
      iy += 30.0F + 16.0F;

      // Live Agent Handbook / Instructions multi-line TextEditor (110px tall)
      ctx.atlas.draw_text(ctx.dl, ix, iy, "Agent Handbook / Instructions", 11.8F, th.subtext, FontStyle::medium);
      const std::string_view hb_hint = "System prompt directives";
      const float hbw = ctx.atlas.measure_text(hb_hint, 11.0F, FontStyle::regular);
      if (content_w > hbw + 210.0F) {
        ctx.atlas.draw_text(ctx.dl, ix + content_w - hbw, iy + 1.0F, hb_hint, 11.0F, th.muted, FontStyle::regular);
      }
      iy += 20.0F;

      constexpr float kHandbookH = 110.0F;
      draw_text_box(
          ctx,
          Rect{ix, iy, content_w, kHandbookH},
          state.handbook_editor,
          kAgentsHandbookEditorId,
          "Describe this companion's conventions, focus areas, and standing instructions...",
          ctx.active_focus_id == kAgentsHandbookEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kAgentsHandbookEditorId);
            }
          },
          12.6F);
      iy += kHandbookH + 12.0F;

      // Save Config (+ Reset when modified)
      constexpr float kSaveW = 122.0F;
      draw_button(
          ctx,
          Rect{ix + content_w - kSaveW, iy, kSaveW, 30.0F},
          "Save Config",
          ButtonVariant::primary,
          [&bridge, &state, cid = sel.id, chosen_model, name = display_name, toast_fn = ctx.on_show_toast]() {
            bridge.update_agent_config(cid,
                                       chosen_model,
                                       state.editing_effort,
                                       trim_copy(state.handbook_editor.text()));
            state.editing_agent = cid;
            if (toast_fn) {
              toast_fn(std::format("Saved {} configuration", name));
            }
          },
          IconKind::check);
      if (is_dirty) {
        constexpr float kResetW = 72.0F;
        draw_button(ctx,
                    Rect{ix + content_w - kSaveW - kResetW - 8.0F, iy, kResetW, 30.0F},
                    "Reset",
                    ButtonVariant::ghost,
                    [&state]() { state.editing_agent.reset(); });
      }
      iy += 30.0F + 20.0F;

      ctx.dl.divider(ix, iy, content_w, th.line, 1.0F);
      iy += 18.0F;

      // 4. Owned Coding Threads Section (compact flat hairline list)
      std::vector<const CodingThreadView*> owned;
      for (const auto& t : snap.coding_threads) {
        if (t.assignee == sel.id) {
          owned.push_back(&t);
        }
      }

      ctx.atlas.draw_text(ctx.dl, ix, iy, "Owned Coding Threads", 13.8F, th.text, FontStyle::semibold);
      const std::string count_lbl = std::format("{} {}", owned.size(), owned.size() == 1U ? "thread" : "threads");
      const float clw = ctx.atlas.measure_text(count_lbl, 11.5F, FontStyle::regular);
      ctx.atlas.draw_text(ctx.dl, ix + content_w - clw, iy + 2.0F, count_lbl, 11.5F, th.muted, FontStyle::regular);
      iy += 26.0F;

      if (owned.empty()) {
        ctx.dl.divider(ix, iy, content_w, th.line_soft, 1.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       ix + 4.0F,
                                       iy,
                                       42.0F,
                                       "No coding threads assigned to this companion yet.",
                                       12.4F,
                                       th.muted,
                                       FontStyle::regular);
        ctx.dl.divider(ix, iy + 41.0F, content_w, th.line_soft, 1.0F);
        iy += 42.0F;
      } else {
        ctx.dl.divider(ix, iy, content_w, th.line_soft, 1.0F);
        constexpr float kThreadRowH = 42.0F;
        for (const CodingThreadView* tp : owned) {
          const CodingThreadView& t = *tp;
          const ThreadStatusMeta meta = thread_status_meta(th, t.status);
          const Rect trow{ix, iy, content_w, kThreadRowH};
          const bool thov = ctx.is_hovered(trow);
          if (thov) {
            ctx.dl.rect(trow.inset(0.0F, 2.0F), 6.0F, th.hover.with_alpha(0.65F));
            if (!t.summary.empty()) {
              ctx.set_tooltip(trow, t.summary);
            }
          }

          ctx.dl.icon(meta.icon, trow.x + 12.0F, trow.center_y(), 13.0F, meta.fg);

          constexpr float kTimeColW = 82.0F;
          float right_cursor = trow.x + trow.w - 8.0F;
          if (!t.time_ago.empty()) {
            const float tw = ctx.atlas.measure_text(t.time_ago, 11.2F, FontStyle::regular);
            ctx.atlas.draw_text_centered_y(ctx.dl,
                                           right_cursor - tw,
                                           trow.y,
                                           trow.h,
                                           t.time_ago,
                                           11.2F,
                                           th.muted,
                                           FontStyle::regular);
          }
          right_cursor -= kTimeColW;
          if (!t.pr_tag.empty()) {
            const float pw = std::ceil(ctx.atlas.measure_text(t.pr_tag, 10.6F, FontStyle::mono) + 12.0F);
            const Rect pr_pill{right_cursor - pw, trow.center_y() - 9.0F, pw, 18.0F};
            ctx.dl.rect(pr_pill, 4.0F, th.panel, th.line_soft, 1.0F);
            ctx.atlas.draw_text_centered_y(ctx.dl,
                                           pr_pill.x + 6.0F,
                                           pr_pill.y,
                                           pr_pill.h,
                                           t.pr_tag,
                                           10.6F,
                                           th.subtext,
                                           FontStyle::mono);
            right_cursor -= pw + 12.0F;
          }

          const float title_avail = std::max(40.0F, right_cursor - (trow.x + 28.0F));
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         trow.x + 28.0F,
                                         trow.y,
                                         trow.h,
                                         t.title,
                                         12.8F,
                                         th.text,
                                         FontStyle::medium,
                                         title_avail,
                                         true);

          ctx.dl.divider(ix, trow.y + trow.h - 1.0F, content_w, th.line_soft, 1.0F);
          ctx.add_hit(
              trow,
              [cb = on_open_agent_dm, cid = sel.id]() {
                if (cb) {
                  cb(cid);
                }
              },
              CursorKind::pointer);

          iy += kThreadRowH;
        }
      }

      iy += 28.0F;
    }

    ctx.pop_clip();

    state.scroll.set_bounds(iy - detail_start_y + 12.0F, right_pane.h);
    ctx.register_scroll_region(right_pane, &state.scroll);
    draw_scrollbar(ctx, right_pane, state.scroll, kAgentsScrollId);
  }

  // Draw crisp vertical splitter visual & register top-priority 6px ew_resize gutter.
  const bool splitter_active = splitter_hovered || splitter_dragging;
  if (splitter_active) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, body_rect.y, 2.0F, body_rect.h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, body_rect.y, body_rect.h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

// ---------------------------------------------------------------------------
// Multi-Agent Tasks & Coding Threads Board (Sleek 52px Bar + Master-Detail)
// ---------------------------------------------------------------------------

TextEditor* active_editor(TasksViewState& state, std::uint64_t focus_id) {
  if (state.creating_task && focus_id == kTasksNewTitleEditorId) {
    return &state.new_task_title;
  }
  return nullptr;
}

void render_tasks_view(UiCtx& ctx,
                       AgentBridge& bridge,
                       const AgentSnapshot& snap,
                       Rect area,
                       TasksViewState& state,
                       md::MarkdownCache& md_cache,
                       std::function<void(const std::string&)> on_open_conversation,
                       std::function<void(std::uint64_t)> on_set_focus) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  ctx.dl.rect(area, 0.0F, th.bg);

  // -------------------------------------------------------------------------
  // Sleek 52px Single-Row Architectural Header Bar (Title + Filter + Action)
  // -------------------------------------------------------------------------
  const Rect header_rect{area.x, area.y, area.w, kStudioHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  constexpr float kHeaderPadX = 20.0F;
  constexpr float kNewBtnH = 30.0F;
  const float new_btn_w = state.creating_task ? 88.0F : 104.0F;
  const float btn_x = header_rect.x + header_rect.w - kHeaderPadX - new_btn_w;
  const float ctrl_y = header_rect.y + (kStudioHeaderHeight - kNewBtnH) * 0.5F;

  const float title_x = header_rect.x + kHeaderPadX;
  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       title_x,
                                                       header_rect.y,
                                                       header_rect.h,
                                                       "Tasks",
                                                       16.0F,
                                                       th.text,
                                                       FontStyle::semibold);

  std::size_t cnt_waiting = 0U;
  std::size_t cnt_running = 0U;
  std::size_t cnt_settled = 0U;
  for (const auto& t : snap.coding_threads) {
    if (t.status == CodingThreadStatus::waiting_on_you) {
      ++cnt_waiting;
    } else if (t.status == CodingThreadStatus::running) {
      ++cnt_running;
    } else {
      ++cnt_settled;
    }
  }

  constexpr std::array<std::string_view, 4> kFilterLabels{"All", "Waiting", "Running", "Settled"};
  const float seg_x = title_x + title_w + 18.0F;
  const float max_seg_w = std::max(140.0F, btn_x - seg_x - 16.0F);
  const float seg_w = std::min(276.0F, max_seg_w);
  if (btn_x - seg_x > 160.0F) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, seg_w, kNewBtnH},
        kFilterLabels,
        std::clamp(state.filter_idx, 0, 3),
        [&state](int idx) { state.filter_idx = idx; },
        12.0F);
  }

  const float summary_avail = btn_x - (seg_x + seg_w) - 28.0F;
  if (summary_avail > 165.0F) {
    const std::string summary =
        std::format("{} waiting · {} running · {} settled", cnt_waiting, cnt_running, cnt_settled);
    const float sw = std::min(ctx.atlas.measure_text(summary, 11.8F, FontStyle::regular), summary_avail);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   btn_x - 16.0F - sw,
                                   header_rect.y,
                                   header_rect.h,
                                   summary,
                                   11.8F,
                                   th.muted,
                                   FontStyle::regular,
                                   summary_avail,
                                   true);
  }

  draw_button(
      ctx,
      Rect{btn_x, ctrl_y, new_btn_w, kNewBtnH},
      state.creating_task ? "Close" : "New task",
      state.creating_task ? ButtonVariant::secondary : ButtonVariant::primary,
      [&state, on_set_focus]() {
        state.creating_task = !state.creating_task;
        if (state.creating_task) {
          state.new_task_title.clear();
          state.scroll.scroll_to(0.0F, false);
          if (on_set_focus) {
            on_set_focus(kTasksNewTitleEditorId);
          }
        }
      },
      state.creating_task ? IconKind::close : IconKind::plus);

  ctx.dl.divider(header_rect.x, header_rect.y + header_rect.h - 1.0F, header_rect.w, th.line, 1.0F);

  // -------------------------------------------------------------------------
  // Full-Height Master-Detail Split Body with Draggable Splitter
  // -------------------------------------------------------------------------
  const Rect body_rect{area.x, area.y + kStudioHeaderHeight, area.w, std::max(0.0F, area.h - kStudioHeaderHeight)};
  if (body_rect.h <= 16.0F) {
    return;
  }

  // Ensure a valid selected thread when threads exist.
  const CodingThreadView* selected_thread = nullptr;
  for (const auto& t : snap.coding_threads) {
    if (t.id == state.selected_thread_id) {
      selected_thread = &t;
      break;
    }
  }
  if (selected_thread == nullptr) {
    for (const auto& t : snap.coding_threads) {
      if (matches_thread_filter(t.status, state.filter_idx)) {
        state.selected_thread_id = t.id;
        selected_thread = &t;
        break;
      }
    }
    if (selected_thread == nullptr && !snap.coding_threads.empty()) {
      state.selected_thread_id = snap.coding_threads.front().id;
      selected_thread = &snap.coding_threads.front();
    }
  }

  // Update draggable vertical splitter before laying out panes for zero-lag reflow.
  const float min_left = std::min(260.0F, body_rect.w * 0.40F);
  const float max_left = std::max(min_left, body_rect.w - std::min(320.0F, body_rect.w * 0.45F));
  float left_w = std::clamp(body_rect.w * state.split_ratio, min_left, max_left);
  float splitter_x = std::round(body_rect.x + left_w);
  Rect gutter{splitter_x - 3.0F, body_rect.y, 6.0F, body_rect.h};

  bool splitter_dragging = (ctx.active_drag_id == kTasksSplitterId);
  const bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      left_w = std::clamp(ctx.mouse_x - body_rect.x, min_left, max_left);
      state.split_ratio = body_rect.w > 1.0F ? (left_w / body_rect.w) : 0.44F;
      splitter_x = std::round(body_rect.x + left_w);
      gutter = Rect{splitter_x - 3.0F, body_rect.y, 6.0F, body_rect.h};
      ctx.desired_cursor = CursorKind::ew_resize;
    } else {
      ctx.active_drag_id = 0ULL;
      splitter_dragging = false;
    }
  } else if (ctx.mouse_pressed && splitter_hovered && ctx.active_drag_id == 0ULL) {
    ctx.active_drag_id = kTasksSplitterId;
    splitter_dragging = true;
    ctx.desired_cursor = CursorKind::ew_resize;
  }

  const float flush_left_w = std::max(40.0F, splitter_x - body_rect.x);
  const Rect left_vp{body_rect.x, body_rect.y, flush_left_w, body_rect.h};
  const Rect right_pane{splitter_x + 1.0F,
                        body_rect.y,
                        std::max(0.0F, body_rect.x + body_rect.w - (splitter_x + 1.0F)),
                        body_rect.h};

  // Subtle tonal split: whisper-cool sidebar tone on left list, crisp reading surface on right.
  ctx.dl.rect(left_vp, 0.0F, th.sidebar);
  ctx.dl.rect(right_pane, 0.0F, th.bg);

  // -------------------------------------------------------------------------
  // Left Pane: Inline New Task Form, Flat Approval Banner, Compact Hairline List
  // -------------------------------------------------------------------------
  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(left_vp);

  const float list_x = left_vp.x;
  const float list_w = std::max(120.0F, left_vp.w - 12.0F);
  float ly = left_vp.y - state.scroll.scroll_y;
  const float list_start_y = ly;

  if (state.creating_task) {
    constexpr float kChipH = 24.0F;
    const float form_inner_w = std::max(80.0F, list_w - 32.0F);
    float cx_m = 0.0F;
    int chip_rows = 1;
    for (const auto cid : kAllCompanions) {
      const float cw = std::ceil(ctx.atlas.measure_text(companion_profile(cid).name, 11.2F, FontStyle::medium) + 32.0F);
      if (cx_m > 0.0F && cx_m + cw > form_inner_w) {
        ++chip_rows;
        cx_m = 0.0F;
      }
      cx_m += cw + 6.0F;
    }
    const float chips_h = static_cast<float>(chip_rows) * kChipH + static_cast<float>(chip_rows - 1) * 6.0F;
    const float form_h = 14.0F + 20.0F + 8.0F + 34.0F + 10.0F + 16.0F + chips_h + 12.0F + 30.0F + 14.0F;

    const Rect form_box{list_x, ly, left_vp.w, form_h};
    ctx.dl.rect(form_box, 0.0F, th.panel);
    ctx.dl.divider(form_box.x, form_box.y + form_box.h - 1.0F, form_box.w, th.line, 1.0F);

    const float fx = list_x + 16.0F;
    float fy = ly + 14.0F;
    ctx.atlas.draw_text(ctx.dl, fx, fy, "Create coding thread", 13.5F, th.text, FontStyle::semibold);
    fy += 26.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, form_inner_w, 34.0F},
        state.new_task_title,
        kTasksNewTitleEditorId,
        "Task title (e.g. desktop-vk: add snapshot diff viewer)",
        ctx.active_focus_id == kTasksNewTitleEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kTasksNewTitleEditorId);
          }
        },
        12.8F);
    fy += 44.0F;

    ctx.atlas.draw_text(ctx.dl, fx, fy, "Assign to", 11.2F, th.muted, FontStyle::medium);
    fy += 16.0F;

    float chip_x = fx;
    float chip_y = fy;
    for (const auto cid : kAllCompanions) {
      const auto& p = companion_profile(cid);
      const float cw = std::ceil(ctx.atlas.measure_text(p.name, 11.2F, FontStyle::medium) + 32.0F);
      if (chip_x > fx && chip_x + cw > fx + form_inner_w) {
        chip_x = fx;
        chip_y += kChipH + 6.0F;
      }
      const Rect chip{chip_x, chip_y, cw, kChipH};
      const bool sel = (state.new_task_assignee == cid);
      const bool hov = ctx.is_hovered(chip);
      ctx.dl.pill(chip, sel ? th.accent_soft : (hov ? th.hover : th.surface), sel ? th.accent_line : th.line, 1.0F);
      draw_avatar_companion(ctx, chip.x + 12.0F, chip.center_y(), 15.0F, cid, CompanionMood::idle, false);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     chip.x + 23.0F,
                                     chip.y,
                                     chip.h,
                                     p.name,
                                     11.2F,
                                     sel ? th.accent : th.text,
                                     sel ? FontStyle::semibold : FontStyle::medium);
      ctx.add_hit(chip, [&state, cid]() { state.new_task_assignee = cid; }, CursorKind::pointer);
      chip_x += cw + 6.0F;
    }
    fy += chips_h + 12.0F;

    const bool can_create = !trim_copy(state.new_task_title.text()).empty();
    draw_button(
        ctx,
        Rect{fx + form_inner_w - 88.0F, fy, 88.0F, 30.0F},
        "Create",
        ButtonVariant::primary,
        [&bridge, &state, toast_fn = ctx.on_show_toast]() {
          const std::string title = trim_copy(state.new_task_title.text());
          if (title.empty()) {
            return;
          }
          bridge.add_coding_thread(title, state.new_task_assignee);
          state.new_task_title.clear();
          state.creating_task = false;
          if (toast_fn) {
            toast_fn("Coding thread created");
          }
        },
        IconKind::plus,
        can_create);
    draw_button(ctx, Rect{fx + form_inner_w - 170.0F, fy, 74.0F, 30.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
      state.creating_task = false;
    });

    ly += form_h;
  }

  // Flat Interactive Pending Approval Guard Banner (sleek, restrained buttons)
  if (snap.pending_approval.has_value()) {
    const PendingApprovalView& appr = *snap.pending_approval;
    const float appr_inner_w = std::max(80.0F, list_w - 32.0F);
    const auto reason_metrics = ctx.atlas.measure_wrapped(appr.reason, 11.8F, appr_inner_w, FontStyle::regular);
    const float appr_h = 12.0F + 26.0F + 8.0F + 24.0F + 6.0F + reason_metrics.height + 10.0F + 28.0F + 12.0F;

    const Rect appr_box{list_x, ly, left_vp.w, appr_h};
    ctx.dl.rect(appr_box, 0.0F, th.amber_soft.with_alpha(th.dark ? 0.36F : 0.55F));
    ctx.dl.rect(Rect{appr_box.x, appr_box.y, 3.0F, appr_box.h}, 0.0F, th.amber);
    ctx.dl.divider(appr_box.x, appr_box.y + appr_box.h - 1.0F, appr_box.w, th.amber.with_alpha(0.32F), 1.0F);

    const float ax = list_x + 16.0F;
    float ay = ly + 12.0F;
    draw_avatar_companion(ctx, ax + 12.0F, ay + 12.0F, 24.0F, CompanionId::pebble, CompanionMood::guarding, true);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   ax + 32.0F,
                                   ay,
                                   24.0F,
                                   "Pebble Approval Guard",
                                   12.8F,
                                   th.text,
                                   FontStyle::semibold);
    ay += 32.0F;

    const Rect cmd_strip{ax, ay, appr_inner_w, 24.0F};
    ctx.dl.rect(cmd_strip, 5.0F, th.surface, th.line, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cmd_strip.x + 8.0F,
                                   cmd_strip.y,
                                   cmd_strip.h,
                                   std::format("{}({})", appr.action_name, appr.target),
                                   11.4F,
                                   th.text,
                                   FontStyle::mono,
                                   std::max(20.0F, cmd_strip.w - 16.0F),
                                   true);
    ay += 30.0F;

    ctx.atlas.draw_wrapped(ctx.dl, ax, ay, appr.reason, 11.8F, th.subtext, appr_inner_w, FontStyle::regular);
    ay += reason_metrics.height + 10.0F;

    draw_button(
        ctx,
        Rect{ax, ay, 92.0F, 28.0F},
        "Approve",
        ButtonVariant::primary,
        [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
          bridge.resolve_approval(id, true);
          if (toast_fn) {
            toast_fn("Action approved");
          }
        },
        IconKind::check);
    draw_button(
        ctx,
        Rect{ax + 100.0F, ay, 78.0F, 28.0F},
        "Deny",
        ButtonVariant::danger,
        [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
          bridge.resolve_approval(id, false);
          if (toast_fn) {
            toast_fn("Action denied");
          }
        },
        IconKind::close);

    ly += appr_h;
  }

  // Compact Flat Hairline-Divided Task List
  constexpr std::array<CodingThreadStatus, 3> kGroups{
      CodingThreadStatus::waiting_on_you,
      CodingThreadStatus::running,
      CodingThreadStatus::settled,
  };
  bool any_rendered = false;

  for (const CodingThreadStatus group_status : kGroups) {
    if (!matches_thread_filter(group_status, state.filter_idx)) {
      continue;
    }
    std::vector<const CodingThreadView*> items;
    for (const auto& t : snap.coding_threads) {
      if (t.status == group_status) {
        items.push_back(&t);
      }
    }
    if (items.empty()) {
      continue;
    }
    any_rendered = true;
    const ThreadStatusMeta meta = thread_status_meta(th, group_status);

    const Rect grp_hdr{list_x, ly, left_vp.w, 28.0F};
    ctx.dl.rect(grp_hdr, 0.0F, th.panel.with_alpha(th.dark ? 0.58F : 0.78F));
    ctx.dl.icon(meta.icon, list_x + 20.0F, grp_hdr.center_y(), 12.2F, meta.fg);
    const float grp_title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                             list_x + 32.0F,
                                                             grp_hdr.y,
                                                             grp_hdr.h,
                                                             meta.label,
                                                             11.6F,
                                                             th.subtext,
                                                             FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   list_x + 38.0F + grp_title_w,
                                   grp_hdr.y,
                                   grp_hdr.h,
                                   std::to_string(items.size()),
                                   11.0F,
                                   th.muted,
                                   FontStyle::medium);
    ctx.dl.divider(list_x, grp_hdr.y + grp_hdr.h - 1.0F, left_vp.w, th.line_soft, 1.0F);
    ly += grp_hdr.h;

    constexpr float kRowH = 64.0F;
    for (const CodingThreadView* tp : items) {
      const CodingThreadView& t = *tp;
      const Rect row{list_x, ly, left_vp.w, kRowH};
      const bool is_selected = (t.id == state.selected_thread_id);
      const bool hovered = ctx.is_hovered(row);

      if (is_selected) {
        ctx.dl.rect(row, 0.0F, th.selected);
        ctx.dl.rect(Rect{row.x, row.y, 2.5F, row.h}, 0.0F, th.accent);
      } else if (hovered) {
        ctx.dl.rect(row, 0.0F, th.hover.with_alpha(0.75F));
      }

      const float cx = row.x + 16.0F;
      const float cw = std::max(40.0F, list_w - 26.0F);

      // Line 1: status icon + title + compact monospace PR tag
      ctx.dl.icon(meta.icon, cx + 6.0F, row.y + 18.0F, 12.8F, meta.fg);
      float pr_reserve = 0.0F;
      if (!t.pr_tag.empty()) {
        const float pw = std::ceil(ctx.atlas.measure_text(t.pr_tag, 10.6F, FontStyle::mono) + 12.0F);
        pr_reserve = pw + 8.0F;
        const Rect pr_pill{cx + cw - pw, row.y + 9.0F, pw, 18.0F};
        ctx.dl.rect(pr_pill, 4.0F, is_selected ? th.surface : th.panel, th.line_soft, 1.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       pr_pill.x + 6.0F,
                                       pr_pill.y,
                                       pr_pill.h,
                                       t.pr_tag,
                                       10.6F,
                                       th.subtext,
                                       FontStyle::mono);
      }

      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   cx + 18.0F,
                                   row.y + 10.0F,
                                   std::max(30.0F, cw - 18.0F - pr_reserve),
                                   t.title,
                                   13.0F,
                                   is_selected ? th.selected_text : th.text,
                                   FontStyle::semibold);

      // Line 2: compact assignee mascot + metadata + relative time
      const float meta_y = row.y + 35.0F;
      draw_avatar_companion(ctx, cx + 8.0F, meta_y + 9.0F, 16.0F, t.assignee, CompanionMood::idle, false);
      const float time_w = t.time_ago.empty() ? 0.0F : ctx.atlas.measure_text(t.time_ago, 11.0F, FontStyle::regular);
      std::string sub_line = std::string{companion_profile(t.assignee).name};
      if (!t.model_label.empty()) {
        sub_line.append(std::format(" · {}", t.model_label));
      } else if (!t.summary.empty()) {
        sub_line.append(std::format(" · {}", t.summary));
      }
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cx + 22.0F,
                                     meta_y,
                                     18.0F,
                                     sub_line,
                                     11.4F,
                                     th.muted,
                                     FontStyle::regular,
                                     std::max(24.0F, cw - 28.0F - time_w),
                                     true);
      if (!t.time_ago.empty()) {
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       cx + cw - time_w,
                                       meta_y,
                                       18.0F,
                                       t.time_ago,
                                       11.0F,
                                       th.muted,
                                       FontStyle::regular);
      }

      ctx.dl.divider(cx, row.y + row.h - 1.0F, cw, th.line_soft, 1.0F);

      ctx.add_hit(
          row,
          [&state, tid = t.id]() {
            state.selected_thread_id = tid;
            state.detail_scroll.scroll_to(0.0F, true);
          },
          CursorKind::pointer);

      ly += kRowH;
    }
  }

  if (!any_rendered) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 list_x + 20.0F,
                                 ly + 24.0F,
                                 std::max(60.0F, list_w - 32.0F),
                                 "No coding threads match this filter.",
                                 13.0F,
                                 th.muted,
                                 FontStyle::regular);
    ly += 60.0F;
  }

  ly += 16.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(ly - list_start_y, left_vp.h);
  ctx.register_scroll_region(left_vp, &state.scroll);
  draw_scrollbar(ctx, left_vp, state.scroll, kTasksListScrollId);

  // -------------------------------------------------------------------------
  // Right Pane: Structured Metadata Strip + Rich Markdown Thread Reader
  // -------------------------------------------------------------------------
  if (right_pane.w > 48.0F) {
    if (selected_thread == nullptr) {
      ctx.dl.icon(IconKind::split_tasks, right_pane.center_x(), right_pane.center_y() - 24.0F, 26.0F, th.muted);
      const std::string_view msg = "No coding thread selected";
      const float mw = ctx.atlas.measure_text(msg, 14.0F, FontStyle::semibold);
      ctx.atlas.draw_text(ctx.dl,
                          right_pane.center_x() - mw * 0.5F,
                          right_pane.center_y() + 6.0F,
                          msg,
                          14.0F,
                          th.subtext,
                          FontStyle::semibold);
      const std::string_view hint = "Pick a thread from the left list or create a new task.";
      const float hw = ctx.atlas.measure_text(hint, 12.2F, FontStyle::regular);
      ctx.atlas
          .draw_text(ctx.dl, right_pane.center_x() - hw * 0.5F, right_pane.center_y() + 28.0F, hint, 12.2F, th.muted);
    } else {
      const CodingThreadView& sel = *selected_thread;
      const ThreadStatusMeta sel_meta = thread_status_meta(th, sel.status);
      const auto& assignee_prof = companion_profile(sel.assignee);

      const float pad_x = std::clamp(right_pane.w * 0.04F, 22.0F, 32.0F);
      const float dx = right_pane.x + pad_x;
      const float dw = std::min(kTasksDetailMaxWidth, std::max(140.0F, right_pane.w - pad_x * 2.0F - 10.0F));
      float dy = right_pane.y + 20.0F;

      // Top Eyebrow + Restrained 30px Actions (Mark Settled, Open Chat)
      const bool can_settle = (sel.status != CodingThreadStatus::settled);
      const bool can_open_chat = !sel.conversation_id.empty();
      constexpr float kActH = 30.0F;
      const float settle_w =
          std::max(134.0F, std::ceil(ctx.atlas.measure_text("Mark Settled", 13.0F, FontStyle::semibold) + 46.0F));
      const float chat_w =
          std::max(116.0F, std::ceil(ctx.atlas.measure_text("Open Chat", 13.0F, FontStyle::medium) + 46.0F));
      const float total_act_w = (can_settle ? settle_w : 0.0F) + (can_open_chat ? chat_w : 0.0F) +
                                (can_settle && can_open_chat ? 8.0F : 0.0F);
      const bool inline_actions = dw >= total_act_w + 150.0F;

      const std::string eyebrow =
          sel.pr_tag.empty() ? std::string{"Coding Thread"} : std::format("Coding Thread  ·  {}", sel.pr_tag);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     dx,
                                     dy,
                                     kActH,
                                     eyebrow,
                                     12.0F,
                                     th.muted,
                                     FontStyle::medium,
                                     inline_actions ? std::max(60.0F, dw - total_act_w - 12.0F) : dw,
                                     true);

      auto draw_detail_actions = [&](float ax_right, float ay) {
        float rx = ax_right;
        if (can_open_chat) {
          rx -= chat_w;
          draw_button(
              ctx,
              Rect{rx, ay, chat_w, kActH},
              "Open Chat",
              ButtonVariant::secondary,
              [cb = on_open_conversation, cid = sel.conversation_id]() {
                if (cb) {
                  cb(cid);
                }
              },
              IconKind::chat);
          rx -= 8.0F;
        }
        if (can_settle) {
          rx -= settle_w;
          draw_button(
              ctx,
              Rect{rx, ay, settle_w, kActH},
              "Mark Settled",
              ButtonVariant::primary,
              [&bridge, tid = sel.id, toast_fn = ctx.on_show_toast]() {
                bridge.settle_coding_thread(tid);
                if (toast_fn) {
                  toast_fn("Coding thread marked settled");
                }
              },
              IconKind::check);
        }
      };

      if (inline_actions) {
        draw_detail_actions(dx + dw, dy);
      }
      dy += kActH + 8.0F;

      // Thread Title
      const auto title_metrics =
          ctx.atlas.draw_wrapped(ctx.dl, dx, dy, sel.title, 18.0F, th.text, dw, FontStyle::semibold);
      dy += title_metrics.height + 14.0F;

      if (!inline_actions && total_act_w > 0.0F) {
        draw_detail_actions(dx + total_act_w, dy);
        dy += kActH + 14.0F;
      }

      // Structured 5-Field Metadata Strip (Assignee, Status, Model, PR, Updated) separated by 1px hairlines
      const bool single_row_meta = dw >= 520.0F;
      const float meta_h = single_row_meta ? 56.0F : 106.0F;
      const Rect meta_box{dx, dy, dw, meta_h};
      ctx.dl.rect(meta_box, 8.0F, th.panel.with_alpha(th.dark ? 0.68F : 0.58F), th.line, 1.0F);

      auto draw_meta_assignee = [&](Rect cell) {
        const float px = cell.x + 12.0F;
        const float pw = std::max(24.0F, cell.w - 24.0F);
        ctx.atlas.draw_text(ctx.dl, px, cell.y + 8.0F, "Assignee", 10.6F, th.muted, FontStyle::medium);
        draw_avatar_companion(ctx, px + 9.0F, cell.y + 36.0F, 18.0F, sel.assignee, CompanionMood::idle, true);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       px + 24.0F,
                                       cell.y + 26.0F,
                                       20.0F,
                                       assignee_prof.name,
                                       12.4F,
                                       th.text,
                                       FontStyle::semibold,
                                       std::max(20.0F, pw - 24.0F),
                                       true);
      };

      auto draw_meta_status = [&](Rect cell) {
        const float px = cell.x + 12.0F;
        ctx.atlas.draw_text(ctx.dl, px, cell.y + 8.0F, "Status", 10.6F, th.muted, FontStyle::medium);
        ctx.push_clip(Rect{px, cell.y + 24.0F, std::max(20.0F, cell.w - 18.0F), 24.0F});
        draw_badge(ctx, px, cell.y + 27.0F, sel_meta.label, sel_meta.bg, sel_meta.fg, 10.2F);
        ctx.pop_clip();
      };

      auto draw_meta_model = [&](Rect cell) {
        const float px = cell.x + 12.0F;
        const float pw = std::max(24.0F, cell.w - 24.0F);
        ctx.atlas.draw_text(ctx.dl, px, cell.y + 8.0F, "Model", 10.6F, th.muted, FontStyle::medium);
        const std::string_view model_val =
            sel.model_label.empty() ? std::string_view{snap.settings.model_name} : std::string_view{sel.model_label};
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       px,
                                       cell.y + 26.0F,
                                       20.0F,
                                       model_val,
                                       12.0F,
                                       th.text,
                                       FontStyle::medium,
                                       pw,
                                       true);
      };

      auto draw_meta_pr = [&](Rect cell) {
        const float px = cell.x + 12.0F;
        const float pw = std::max(20.0F, cell.w - 24.0F);
        ctx.atlas.draw_text(ctx.dl, px, cell.y + 8.0F, "PR", 10.6F, th.muted, FontStyle::medium);
        const std::string_view pr_val = sel.pr_tag.empty() ? std::string_view{"—"} : std::string_view{sel.pr_tag};
        ctx.atlas
            .draw_text_centered_y(ctx.dl, px, cell.y + 26.0F, 20.0F, pr_val, 12.0F, th.text, FontStyle::mono, pw, true);
      };

      auto draw_meta_updated = [&](Rect cell) {
        const float px = cell.x + 12.0F;
        const float pw = std::max(24.0F, cell.w - 24.0F);
        ctx.atlas.draw_text(ctx.dl, px, cell.y + 8.0F, "Updated", 10.6F, th.muted, FontStyle::medium);
        const std::string_view upd_val =
            sel.time_ago.empty() ? std::string_view{"Just now"} : std::string_view{sel.time_ago};
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       px,
                                       cell.y + 26.0F,
                                       20.0F,
                                       upd_val,
                                       12.0F,
                                       th.subtext,
                                       FontStyle::regular,
                                       pw,
                                       true);
      };

      if (single_row_meta) {
        const float w1 = std::round(dw * 0.19F);
        const float w2 = std::round(dw * 0.22F);
        const float w3 = std::round(dw * 0.31F);
        const float w4 = std::round(dw * 0.11F);
        const float w5 = std::max(40.0F, dw - w1 - w2 - w3 - w4);
        const std::array<float, 4> divs{dx + w1, dx + w1 + w2, dx + w1 + w2 + w3, dx + w1 + w2 + w3 + w4};
        for (const float vx : divs) {
          ctx.dl.vdivider(vx, meta_box.y + 10.0F, meta_box.h - 20.0F, th.line_soft, 1.0F);
        }
        draw_meta_assignee(Rect{dx, dy, w1, meta_h});
        draw_meta_status(Rect{divs[0], dy, w2, meta_h});
        draw_meta_model(Rect{divs[1], dy, w3, meta_h});
        draw_meta_pr(Rect{divs[2], dy, w4, meta_h});
        draw_meta_updated(Rect{divs[3], dy, w5, meta_h});
      } else {
        const float row1_h = 53.0F;
        const float row2_h = meta_h - row1_h;
        ctx.dl.divider(dx + 12.0F, dy + row1_h, dw - 24.0F, th.line_soft, 1.0F);
        const float half_w = std::round(dw * 0.5F);
        ctx.dl.vdivider(dx + half_w, dy + 8.0F, row1_h - 16.0F, th.line_soft, 1.0F);
        draw_meta_assignee(Rect{dx, dy, half_w, row1_h});
        draw_meta_status(Rect{dx + half_w, dy, dw - half_w, row1_h});

        const float r2_y = dy + row1_h;
        const float rw1 = std::round(dw * 0.50F);
        const float rw2 = std::round(dw * 0.22F);
        ctx.dl.vdivider(dx + rw1, r2_y + 8.0F, row2_h - 16.0F, th.line_soft, 1.0F);
        ctx.dl.vdivider(dx + rw1 + rw2, r2_y + 8.0F, row2_h - 16.0F, th.line_soft, 1.0F);
        draw_meta_model(Rect{dx, r2_y, rw1, row2_h});
        draw_meta_pr(Rect{dx + rw1, r2_y, rw2, row2_h});
        draw_meta_updated(Rect{dx + rw1 + rw2, r2_y, dw - rw1 - rw2, row2_h});
      }

      dy += meta_h + 18.0F;
      ctx.dl.divider(right_pane.x, dy, right_pane.w, th.line, 1.0F);
      dy += 1.0F;

      // Generous Scrollable Markdown Reading Area
      const Rect detail_vp{right_pane.x, dy, right_pane.w, std::max(16.0F, right_pane.y + right_pane.h - dy)};
      state.detail_scroll.step(ctx.dt_sec);
      ctx.push_clip(detail_vp);

      float my = detail_vp.y + 18.0F - state.detail_scroll.scroll_y;
      const float md_start_y = my;

      if (!sel.summary.empty()) {
        const auto sum_m =
            ctx.atlas.measure_wrapped(sel.summary, 12.8F, std::max(40.0F, dw - 28.0F), FontStyle::regular);
        const Rect sum_box{dx, my, dw, sum_m.height + 16.0F};
        ctx.dl.rect(sum_box, 6.0F, th.panel, th.line_soft, 1.0F);
        ctx.dl.rect(Rect{sum_box.x, sum_box.y + 1.0F, 2.5F, std::max(4.0F, sum_box.h - 2.0F)}, 1.25F, th.accent);
        ctx.atlas
            .draw_wrapped(ctx.dl, dx + 14.0F, my + 8.0F, sel.summary, 12.8F, th.subtext, std::max(40.0F, dw - 28.0F));
        my += sum_box.h + 16.0F;
      }

      const std::string_view detail_md =
          sel.detail_markdown.empty()
              ? std::string_view{"*No extended Markdown notes recorded for this coding thread yet.*"}
              : std::string_view{sel.detail_markdown};
      md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
      md_style.base_font_size = 13.5F;
      md_style.paragraph_spacing = 10.0F;
      md_style.block_spacing = 12.0F;
      md_style.soft_break_as_newline = false;
      const float rendered_h = md::render_markdown(ctx, md_cache, detail_md, md_style, dx, my, dw);
      my += rendered_h + 28.0F;

      ctx.pop_clip();

      state.detail_scroll.set_bounds(my - md_start_y + 14.0F, detail_vp.h);
      ctx.register_scroll_region(detail_vp, &state.detail_scroll);
      draw_scrollbar(ctx, detail_vp, state.detail_scroll, kTasksDetailScrollId);
    }
  }

  // Draw draggable splitter visual & register top-priority 6px hover/drag gutter.
  const bool splitter_active = splitter_hovered || splitter_dragging;
  if (splitter_active) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, body_rect.y, 2.0F, body_rect.h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, body_rect.y, body_rect.h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

}  // namespace orangutan::vkui
