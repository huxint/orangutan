#include "view_agents_tasks.hpp"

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

#include "parallel_run_widget.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kUnifiedBarHeight = 48.0F;
constexpr float kAgentsMinLeftWidth = 200.0F;
constexpr float kAgentsMaxLeftWidth = 340.0F;
constexpr float kAgentsDetailMaxWidth = 700.0F;

constexpr float kTasksFilterBarHeight = 40.0F;
constexpr float kTasksMinSplitRatio = 0.26F;
constexpr float kTasksMaxSplitRatio = 0.58F;
constexpr float kTasksDetailMaxWidth = 740.0F;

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

[[nodiscard]] std::string shorten_model_label(std::string_view model) {
  if (model.starts_with("claude-")) {
    return std::string{model.substr(7U)};
  }
  if (model == "orangutan-local-demo") {
    return "local-demo";
  }
  return std::string{model};
}

[[nodiscard]] std::string compact_model_name_only(std::string_view model_label) {
  const std::size_t sep = model_label.find(" · ");
  const std::string_view head = (sep == std::string_view::npos) ? model_label : model_label.substr(0U, sep);
  return shorten_model_label(head);
}

[[nodiscard]] std::string compact_model_and_effort(std::string_view model_label) {
  const std::size_t sep = model_label.find(" · ");
  if (sep == std::string_view::npos) {
    return shorten_model_label(model_label);
  }
  return shorten_model_label(model_label.substr(0U, sep)) + std::string{model_label.substr(sep)};
}

[[nodiscard]] std::string compact_time_ago(std::string_view raw) {
  if (raw.empty()) {
    return {};
  }
  if (raw == "yesterday") {
    return "1d ago";
  }
  auto replace_suffix = [](std::string_view text, std::string_view from, std::string_view to) -> std::string {
    if (text.size() > from.size() && text.ends_with(from)) {
      return std::string{text.substr(0U, text.size() - from.size())} + std::string{to};
    }
    return {};
  };
  if (auto s = replace_suffix(raw, " hours ago", "h ago"); !s.empty()) {
    return s;
  }
  if (auto s = replace_suffix(raw, " hour ago", "h ago"); !s.empty()) {
    return s;
  }
  if (auto s = replace_suffix(raw, " min ago", "m ago"); !s.empty()) {
    return s;
  }
  if (auto s = replace_suffix(raw, " mins ago", "m ago"); !s.empty()) {
    return s;
  }
  if (auto s = replace_suffix(raw, " days ago", "d ago"); !s.empty()) {
    return s;
  }
  if (auto s = replace_suffix(raw, " day ago", "d ago"); !s.empty()) {
    return s;
  }
  return std::string{raw};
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
    const float w = std::ceil(atlas.measure_text(lbl, type::label, FontStyle::medium) + 20.0F);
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
  const float dot_r = std::clamp(avatar_size * 0.125F, 3.5F, 5.2F);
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

struct ThreadStatusMeta {
  std::string_view label;
  IconKind icon;
  Color fg;
  Color bg;
};

[[nodiscard]] ThreadStatusMeta thread_status_meta(const Theme& th, CodingThreadStatus status) noexcept {
  switch (status) {
    case CodingThreadStatus::waiting_on_you:
      return {"Waiting", IconKind::alert_circle, th.amber, th.amber_soft};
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
// Agents Studio (Unified 48px Top Bar + Flat Master-Detail Config Studio)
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
                        std::function<void(std::uint64_t)> on_set_focus,
                        std::function<void()> on_open_model_defaults) {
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

  // Unified 48px Top Bar
  const Rect header_rect{area.x, area.y, area.w, kUnifiedBarHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float title_x = header_rect.x + 20.0F;
  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       title_x,
                                                       header_rect.y,
                                                       header_rect.h,
                                                       "Agents",
                                                       type::title,
                                                       th.text,
                                                       FontStyle::semibold);
  const std::string count_str = std::to_string(snap.agents.size());
  const float count_tw = ctx.atlas.measure_text(count_str, type::meta, FontStyle::medium);
  const float pill_w = std::max(22.0F, std::ceil(count_tw + 12.0F));
  const Rect count_pill{title_x + title_w + 8.0F, header_rect.center_y() - 10.0F, pill_w, 20.0F};
  ctx.dl.pill(count_pill, th.panel, th.line_soft, 1.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 count_pill.x + (pill_w - count_tw) * 0.5F,
                                 count_pill.y,
                                 count_pill.h,
                                 count_str,
                                 type::meta,
                                 th.muted,
                                 FontStyle::medium);

  ctx.dl.divider(header_rect.x, header_rect.y + header_rect.h - 1.0F, header_rect.w, th.line, 1.0F);

  const Rect body_rect{area.x, area.y + kUnifiedBarHeight, area.w, std::max(0.0F, area.h - kUnifiedBarHeight)};
  if (body_rect.h <= 16.0F) {
    return;
  }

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

  // Draggable vertical splitter (200..340px, default 248px)
  const float min_left = std::min(kAgentsMinLeftWidth, body_rect.w * 0.42F);
  const float max_left = std::clamp(body_rect.w - 340.0F, min_left, kAgentsMaxLeftWidth);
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

  const Color left_bg = th.sidebar;
  ctx.dl.rect(left_pane, 0.0F, left_bg);
  ctx.dl.rect(right_pane, 0.0F, th.bg);

  // Left Roster Pane: clean flat hairline rows, zero telemetry clutter
  state.list_scroll.step(ctx.dt_sec);
  ctx.push_clip(left_pane);

  float ly = left_pane.y - state.list_scroll.scroll_y;
  const float list_start_y = ly;

  if (snap.agents.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 left_pane.x + 16.0F,
                                 ly + 20.0F,
                                 std::max(40.0F, left_pane.w - 32.0F),
                                 "No agents",
                                 type::ui,
                                 th.muted);
    ly += 48.0F;
  } else {
    constexpr float kRowH = 58.0F;
    const Color hover_bg = lerp_color(left_bg, th.hover, 0.72F);

    for (std::size_t i = 0U; i < snap.agents.size(); ++i) {
      const AgentMemberState& agent = snap.agents[i];
      const auto& prof = companion_profile(agent.id);
      const Rect row{left_pane.x, ly, left_pane.w, kRowH};
      const bool is_selected = (selected != nullptr && agent.id == selected->id);
      const bool hovered = ctx.is_hovered(row);
      const std::uint64_t row_id = widget_id("agents.roster.row", static_cast<std::uint64_t>(agent.id));
      const float hov_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 18.0F);

      Color row_bg = left_bg;
      if (is_selected) {
        row_bg = th.selected;
        ctx.dl.rect(row, 0.0F, row_bg);
        ctx.dl.rect(Rect{row.x, row.y, 2.5F, row.h}, 0.0F, th.accent);
      } else if (hov_t > 0.005F) {
        row_bg = lerp_color(left_bg, hover_bg, hov_t);
        ctx.dl.rect(row, 0.0F, row_bg);
      }

      const std::size_t slot = companion_slot(agent.id);
      const float av_cx = row.x + 14.0F + 16.0F;
      const float av_cy = row.center_y();
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            32.0F,
                            agent.id,
                            mood_for_agent(agent),
                            true,
                            state.pet_bounces[slot],
                            false);
      draw_cutout_status_dot(ctx, av_cx, av_cy, 32.0F, agent.status, row_bg, agent.id, true);

      const float tx = row.x + 56.0F;
      const float right_edge = row.x + row.w - 14.0F;
      const float avail_w = std::max(36.0F, right_edge - tx);

      // Line 1: Name + quiet right-aligned short model label on a shared baseline
      const FontStyle name_style = FontStyle::semibold;
      const FontMetrics name_fm = ctx.atlas.metrics(type::ui, name_style);
      const float line1_base = row.y + 10.0F + name_fm.baseline_offset_for_center(19.0F);

      const std::string short_model = shorten_model_label(agent.assigned_model);
      const float model_w = ctx.atlas.measure_text(short_model, type::meta, FontStyle::mono);
      float model_reserve = 0.0F;
      if (avail_w > model_w + 46.0F) {
        model_reserve = model_w + 8.0F;
        ctx.atlas.draw_text_baseline(ctx.dl,
                                     right_edge - model_w,
                                     line1_base,
                                     short_model,
                                     type::meta,
                                     th.muted,
                                     FontStyle::mono);
      }

      const std::string display_name = agent.name.empty() ? std::string{prof.name} : agent.name;
      ctx.atlas.draw_text_baseline(ctx.dl,
                                   tx,
                                   line1_base,
                                   display_name,
                                   type::ui,
                                   is_selected ? th.selected_text : th.text,
                                   name_style,
                                   std::max(28.0F, avail_w - model_reserve),
                                   true);

      // Line 2: subtle role subtitle
      const std::string_view role = agent.role_title.empty() ? prof.role_title : std::string_view{agent.role_title};
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     row.y + 31.0F,
                                     17.0F,
                                     role,
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular,
                                     avail_w,
                                     true);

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
  state.list_scroll.set_bounds(ly - list_start_y + 8.0F, left_pane.h);
  ctx.register_scroll_region(left_pane, &state.list_scroll);
  draw_scrollbar(ctx, left_pane, state.list_scroll, kAgentsListScrollId);

  // Right Detail Canvas (left-aligned max 700px)
  if (right_pane.w > 48.0F) {
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(right_pane);

    const float pad_x = std::clamp(right_pane.w * 0.045F, 28.0F, 44.0F);
    const float content_w = std::min(kAgentsDetailMaxWidth, std::max(220.0F, right_pane.w - pad_x * 2.0F - 10.0F));
    const float ix = right_pane.x + pad_x;
    float iy = right_pane.y + 28.0F - state.scroll.scroll_y;
    const float detail_start_y = iy;

    if (selected == nullptr) {
      ctx.atlas.draw_text_ellipsis(ctx.dl, ix, iy + 12.0F, content_w, "No agent selected", type::ui, th.muted);
      iy += 48.0F;
    } else {
      const AgentMemberState& sel = *selected;
      const auto& prof = companion_profile(sel.id);
      const bool is_lead = (snap.lead_companion == sel.id);
      const std::size_t slot = companion_slot(sel.id);
      const StatusVisual sv = agent_status_visual(th, sel.status);
      const std::string display_name = sel.name.empty() ? std::string{prof.name} : sel.name;

      // 1. Clean Identity Header (48px mascot + name + optional Lead pill + 1 subtitle line + Message)
      constexpr float kHeroAvatarSize = 48.0F;
      const float av_cx = ix + kHeroAvatarSize * 0.5F;
      const float av_cy = iy + kHeroAvatarSize * 0.5F;
      const Rect avatar_hit{ix - 2.0F, iy - 2.0F, kHeroAvatarSize + 4.0F, kHeroAvatarSize + 4.0F};
      const bool av_hovered = ctx.is_hovered(avatar_hit);
      const float av_hov =
          ctx.smooth(widget_id("agents.hero.av", static_cast<std::uint64_t>(sel.id)), av_hovered ? 1.0F : 0.0F, 18.0F);
      if (av_hov > 0.005F) {
        ctx.dl.circle(av_cx,
                      av_cy,
                      kHeroAvatarSize * 0.56F,
                      prof.accent.with_alpha((th.dark ? 0.16F : 0.10F) * av_hov));
      }
      if (av_hovered) {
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

      constexpr float kActBtnH = 28.0F;
      constexpr float kMsgBtnW = 96.0F;
      constexpr float kLeadBtnW = 72.0F;
      const float actions_w = is_lead ? kMsgBtnW : (kMsgBtnW + 8.0F + kLeadBtnW);
      const bool inline_actions = content_w >= 400.0F;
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
                      "Set lead",
                      ButtonVariant::ghost,
                      [&bridge, cid = sel.id, name = display_name, toast_fn = ctx.on_show_toast]() {
                        bridge.set_lead_companion(cid);
                        if (toast_fn) {
                          toast_fn(std::format("{} is now lead", name));
                        }
                      });
        }
      }

      const float mx = ix + kHeroAvatarSize + 16.0F;
      const float mw =
          std::max(60.0F, content_w - (kHeroAvatarSize + 16.0F) - (inline_actions ? (actions_w + 16.0F) : 0.0F));

      const float lead_reserve = is_lead ? 48.0F : 0.0F;
      const float name_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                          mx,
                                                          iy + 2.0F,
                                                          24.0F,
                                                          display_name,
                                                          type::heading,
                                                          th.text,
                                                          FontStyle::semibold,
                                                          std::max(40.0F, mw - lead_reserve),
                                                          true);
      if (is_lead && name_w + 46.0F <= mw) {
        draw_badge(ctx, mx + name_w + 8.0F, iy + 5.0F, "Lead", th.accent_soft, th.accent, type::meta, th.accent_line);
      }

      const std::string_view role = sel.role_title.empty() ? prof.role_title : std::string_view{sel.role_title};
      const std::string subtitle = std::format("{} · {}", role, sv.label);
      ctx.atlas
          .draw_text_centered_y(ctx.dl, mx, iy + 27.0F, 18.0F, subtitle, type::label, th.muted, FontStyle::regular, mw, true);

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
                      "Set lead",
                      ButtonVariant::ghost,
                      [&bridge, cid = sel.id, name = display_name, toast_fn = ctx.on_show_toast]() {
                        bridge.set_lead_companion(cid);
                        if (toast_fn) {
                          toast_fn(std::format("{} is now lead", name));
                        }
                      });
        }
        iy += kActBtnH;
      }

      iy += 22.0F;
      ctx.dl.divider(ix, iy, content_w, th.line, 1.0F);
      iy += 22.0F;

      // 2. Hairline-Separated Configuration Sections
      const std::string chosen_model =
          !models.empty() ? models[static_cast<std::size_t>(state.editing_model_idx)] : sel.assigned_model;
      const bool is_dirty = (chosen_model != sel.assigned_model) || (state.editing_effort != sel.reasoning_effort) ||
                            (trim_copy(state.handbook_editor.text()) != trim_copy(sel.handbook_excerpt));

      // Model + global defaults inheritance indicator
      ctx.atlas.draw_text(ctx.dl, ix, iy, "Model", type::ui, th.text, FontStyle::semibold);
      if (on_open_model_defaults) {
        const bool inherits_defaults =
            (chosen_model == snap.settings.model_name && state.editing_effort == snap.settings.reasoning_effort);
        const std::string_view badge_lbl =
            inherits_defaults ? "Inherited from defaults ↗" : "Custom · Global defaults ↗";
        const float bw = std::ceil(ctx.atlas.measure_text(badge_lbl, type::meta, FontStyle::medium) + 16.0F);
        if (bw + 72.0F < content_w) {
          const Rect link_pill{ix + content_w - bw, iy - 2.0F, bw, 20.0F};
          const bool lhov = ctx.is_hovered(link_pill);
          ctx.dl.pill(link_pill,
                      lhov ? th.accent_soft : th.panel,
                      lhov ? th.accent_line : th.line_soft,
                      1.0F);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         link_pill.x + 8.0F,
                                         link_pill.y,
                                         link_pill.h,
                                         badge_lbl,
                                         type::meta,
                                         lhov ? th.accent : th.muted,
                                         FontStyle::medium);
          ctx.add_hit(link_pill, on_open_model_defaults, CursorKind::pointer);
        }
      }
      iy += 24.0F;

      const float chips_h = measure_chip_rows_height(ctx.atlas, models, content_w, 28.0F, 6.0F, 6.0F);
      float chip_x = ix;
      float chip_y = iy;
      for (std::size_t mi = 0U; mi < models.size(); ++mi) {
        const float cw = std::ceil(ctx.atlas.measure_text(models[mi], type::label, FontStyle::medium) + 20.0F);
        if (chip_x > ix && chip_x + cw > ix + content_w) {
          chip_x = ix;
          chip_y += 34.0F;
        }
        const Rect chip_rect{chip_x, chip_y, cw, 28.0F};
        const bool active_m = (static_cast<int>(mi) == state.editing_model_idx);
        const bool hov = ctx.is_hovered(chip_rect);
        const float chip_hov =
            ctx.smooth(widget_id("agents.model.chip", widget_id(models[mi])), (!active_m && hov) ? 1.0F : 0.0F, 18.0F);
        const Color bg = active_m ? th.accent_soft : lerp_color(th.surface, th.hover, chip_hov);
        const Color border = active_m ? th.accent_line : lerp_color(th.line, th.line_strong, chip_hov);
        const Color fg = active_m ? th.accent : lerp_color(th.subtext, th.text, chip_hov);
        ctx.dl.rect(chip_rect, 7.0F, bg, border, 1.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       chip_rect.x + 10.0F,
                                       chip_rect.y,
                                       chip_rect.h,
                                       models[mi],
                                       type::label,
                                       fg,
                                       active_m ? FontStyle::semibold : FontStyle::medium);
        ctx.add_hit(
            chip_rect,
            [&state, idx = static_cast<int>(mi)]() { state.editing_model_idx = idx; },
            CursorKind::pointer);
        chip_x += cw + 6.0F;
      }
      iy += chips_h + 20.0F;

      ctx.dl.divider(ix, iy, content_w, th.line_soft, 1.0F);
      iy += 20.0F;

      // Reasoning
      ctx.atlas.draw_text(ctx.dl, ix, iy, "Reasoning", type::ui, th.text, FontStyle::semibold);
      iy += 24.0F;

      const float seg_w = std::min(300.0F, content_w);
      draw_segmented_control(
          ctx,
          Rect{ix, iy, seg_w, 30.0F},
          kEffortLabels,
          effort_to_index(state.editing_effort),
          [&state](int idx) { state.editing_effort = index_to_effort(idx); },
          type::label);
      iy += 30.0F + 20.0F;

      ctx.dl.divider(ix, iy, content_w, th.line_soft, 1.0F);
      iy += 20.0F;

      // Instructions
      ctx.atlas.draw_text(ctx.dl, ix, iy, "Instructions", type::ui, th.text, FontStyle::semibold);
      iy += 24.0F;

      constexpr float kHandbookH = 112.0F;
      draw_text_box(
          ctx,
          Rect{ix, iy, content_w, kHandbookH},
          state.handbook_editor,
          kAgentsHandbookEditorId,
          "Add instructions...",
          ctx.active_focus_id == kAgentsHandbookEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kAgentsHandbookEditorId);
            }
          },
          type::ui);
      iy += kHandbookH + 12.0F;

      const float save_w =
          std::max(80.0F, std::ceil(ctx.atlas.measure_text("Save", type::label, FontStyle::semibold) + 40.0F));
      constexpr float kSaveH = 28.0F;
      draw_button(
          ctx,
          Rect{ix + content_w - save_w, iy, save_w, kSaveH},
          "Save",
          ButtonVariant::primary,
          [&bridge, &state, cid = sel.id, chosen_model, name = display_name, toast_fn = ctx.on_show_toast]() {
            bridge.update_agent_config(cid,
                                       chosen_model,
                                       state.editing_effort,
                                       trim_copy(state.handbook_editor.text()));
            state.editing_agent = cid;
            if (toast_fn) {
              toast_fn(std::format("Saved {}", name));
            }
          },
          IconKind::check);
      if (is_dirty) {
        constexpr float kResetW = 64.0F;
        draw_button(ctx,
                    Rect{ix + content_w - save_w - kResetW - 8.0F, iy, kResetW, kSaveH},
                    "Reset",
                    ButtonVariant::ghost,
                    [&state]() { state.editing_agent.reset(); });
      }
      iy += kSaveH + 22.0F;

      ctx.dl.divider(ix, iy, content_w, th.line, 1.0F);
      iy += 20.0F;

      // 3. Recent threads (compact 1-line hairline links)
      std::vector<const CodingThreadView*> owned;
      for (const auto& t : snap.coding_threads) {
        if (t.assignee == sel.id) {
          owned.push_back(&t);
        }
      }

      ctx.atlas.draw_text(ctx.dl, ix, iy, "Recent threads", type::ui, th.text, FontStyle::semibold);
      iy += 24.0F;

      if (owned.empty()) {
        ctx.atlas.draw_text_centered_y(ctx.dl, ix, iy, 36.0F, "No recent threads", type::label, th.muted, FontStyle::regular);
        iy += 36.0F;
      } else {
        ctx.dl.divider(ix, iy, content_w, th.line_soft, 1.0F);
        constexpr float kThreadRowH = 38.0F;
        for (const CodingThreadView* tp : owned) {
          const CodingThreadView& t = *tp;
          const ThreadStatusMeta meta = thread_status_meta(th, t.status);
          const Rect trow{ix, iy, content_w, kThreadRowH};
          const bool thov = ctx.is_hovered(trow);
          const std::uint64_t trow_id = widget_id("agents.recent.row", widget_id(t.id));
          const float thov_t = ctx.smooth(trow_id, thov ? 1.0F : 0.0F, 18.0F);
          if (thov_t > 0.005F) {
            ctx.dl.rect(trow.inset(0.0F, 2.0F), 6.0F, th.hover.with_alpha(0.65F * thov_t));
          }
          if (thov && !t.summary.empty()) {
            ctx.set_tooltip(trow, t.summary);
          }

          ctx.dl.circle(trow.x + 8.0F, trow.center_y(), 3.2F, meta.fg);

          float right_cursor = trow.x + trow.w - 6.0F;
          const std::string short_time = compact_time_ago(t.time_ago);
          if (!short_time.empty()) {
            const float tw = ctx.atlas.measure_text(short_time, type::meta, FontStyle::regular);
            ctx.atlas.draw_text_centered_y(ctx.dl,
                                           right_cursor - tw,
                                           trow.y,
                                           trow.h,
                                           short_time,
                                           type::meta,
                                           th.muted,
                                           FontStyle::regular);
            right_cursor -= std::max(tw, 46.0F) + 12.0F;
          }
          if (!t.pr_tag.empty()) {
            const float pw = ctx.atlas.measure_text(t.pr_tag, type::meta, FontStyle::mono);
            ctx.atlas.draw_text_centered_y(ctx.dl,
                                           right_cursor - pw,
                                           trow.y,
                                           trow.h,
                                           t.pr_tag,
                                           type::meta,
                                           th.muted,
                                           FontStyle::mono);
            right_cursor -= pw + 12.0F;
          }

          const float title_avail = std::max(40.0F, right_cursor - (trow.x + 22.0F));
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         trow.x + 22.0F,
                                         trow.y,
                                         trow.h,
                                         t.title,
                                         type::ui,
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

  // Crisp vertical splitter & 6px ew_resize gutter
  const bool splitter_active = splitter_hovered || splitter_dragging;
  if (splitter_active) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, body_rect.y, 2.0F, body_rect.h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, body_rect.y, body_rect.h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

// ---------------------------------------------------------------------------
// Tasks Board (Full-Height 2-Pane Master-Detail — Top 48px Header Owned by Shell)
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

  // Fill `area` directly: ui_app renders the unified 48px Tasks top bar above `area`.
  const Rect body_rect = area;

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

  // Draggable vertical splitter (ratio 0.26..0.58, default 0.38)
  const float min_left = std::min(std::max(240.0F, body_rect.w * kTasksMinSplitRatio), body_rect.w * 0.45F);
  const float max_left = std::max(min_left, std::min(body_rect.w * kTasksMaxSplitRatio, body_rect.w - 320.0F));
  const float clamped_ratio = std::clamp(state.split_ratio, kTasksMinSplitRatio, kTasksMaxSplitRatio);
  float left_w = std::clamp(body_rect.w * clamped_ratio, min_left, max_left);
  float splitter_x = std::round(body_rect.x + left_w);
  Rect gutter{splitter_x - 3.0F, body_rect.y, 6.0F, body_rect.h};

  bool splitter_dragging = (ctx.active_drag_id == kTasksSplitterId);
  const bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      left_w = std::clamp(ctx.mouse_x - body_rect.x, min_left, max_left);
      state.split_ratio =
          body_rect.w > 1.0F ? std::clamp(left_w / body_rect.w, kTasksMinSplitRatio, kTasksMaxSplitRatio) : 0.38F;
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
  const Rect left_pane{body_rect.x, body_rect.y, flush_left_w, body_rect.h};
  const Rect right_pane{splitter_x + 1.0F,
                        body_rect.y,
                        std::max(0.0F, body_rect.x + body_rect.w - (splitter_x + 1.0F)),
                        body_rect.h};

  ctx.dl.rect(left_pane, 0.0F, th.sidebar);
  ctx.dl.rect(right_pane, 0.0F, th.bg);

  // Left Pane: 40px Compact Filter Strip + Scrollable Thread List
  const Rect filter_strip{left_pane.x, left_pane.y, left_pane.w, kTasksFilterBarHeight};
  ctx.dl.rect(filter_strip, 0.0F, th.sidebar);

  constexpr std::array<std::string_view, 4> kFilterLabels{"All", "Waiting", "Running", "Settled"};
  const float seg_w = std::max(80.0F, filter_strip.w - 24.0F);
  draw_segmented_control(
      ctx,
      Rect{filter_strip.x + 12.0F, filter_strip.y + 7.0F, seg_w, 26.0F},
      kFilterLabels,
      std::clamp(state.filter_idx, 0, 3),
      [&state](int idx) { state.filter_idx = idx; },
      type::label);
  ctx.dl.divider(filter_strip.x, filter_strip.y + filter_strip.h - 1.0F, filter_strip.w, th.line, 1.0F);

  const Rect list_vp{left_pane.x,
                     left_pane.y + kTasksFilterBarHeight,
                     left_pane.w,
                     std::max(0.0F, left_pane.h - kTasksFilterBarHeight)};
  if (list_vp.h > 8.0F) {
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(list_vp);

    const float list_x = list_vp.x;
    const float list_w = std::max(120.0F, list_vp.w - 10.0F);
    float ly = list_vp.y - state.scroll.scroll_y;
    const float list_start_y = ly;

    // Inline + New task drawer cleanly beneath filter strip
    if (state.creating_task) {
      constexpr float kChipH = 24.0F;
      const float form_inner_w = std::max(80.0F, list_w - 28.0F);
      float cx_m = 0.0F;
      int chip_rows = 1;
      for (const auto cid : kAllCompanions) {
        const float cw =
            std::ceil(ctx.atlas.measure_text(companion_profile(cid).name, type::meta, FontStyle::medium) + 30.0F);
        if (cx_m > 0.0F && cx_m + cw > form_inner_w) {
          ++chip_rows;
          cx_m = 0.0F;
        }
        cx_m += cw + 6.0F;
      }
      const float chips_h = static_cast<float>(chip_rows) * kChipH + static_cast<float>(chip_rows - 1) * 6.0F;
      const float form_h = 12.0F + 32.0F + 10.0F + chips_h + 12.0F + 28.0F + 12.0F;

      const Rect form_box{list_x, ly, list_vp.w, form_h};
      ctx.dl.rect(form_box, 0.0F, th.panel);
      ctx.dl.divider(form_box.x, form_box.y + form_box.h - 1.0F, form_box.w, th.line, 1.0F);

      const float fx = list_x + 14.0F;
      float fy = ly + 12.0F;

      draw_text_box(
          ctx,
          Rect{fx, fy, form_inner_w, 32.0F},
          state.new_task_title,
          kTasksNewTitleEditorId,
          "Thread title...",
          ctx.active_focus_id == kTasksNewTitleEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kTasksNewTitleEditorId);
            }
          },
          type::ui);
      fy += 42.0F;

      float chip_x = fx;
      float chip_y = fy;
      for (const auto cid : kAllCompanions) {
        const auto& p = companion_profile(cid);
        const float cw = std::ceil(ctx.atlas.measure_text(p.name, type::meta, FontStyle::medium) + 30.0F);
        if (chip_x > fx && chip_x + cw > fx + form_inner_w) {
          chip_x = fx;
          chip_y += kChipH + 6.0F;
        }
        const Rect chip{chip_x, chip_y, cw, kChipH};
        const bool sel = (state.new_task_assignee == cid);
        const bool hov = ctx.is_hovered(chip);
        const float chip_hov = ctx.smooth(widget_id("tasks.new.assignee", static_cast<std::uint64_t>(cid)),
                                          (!sel && hov) ? 1.0F : 0.0F,
                                          18.0F);
        ctx.dl.pill(chip,
                    sel ? th.accent_soft : lerp_color(th.surface, th.hover, chip_hov),
                    sel ? th.accent_line : lerp_color(th.line, th.line_strong, chip_hov),
                    1.0F);
        draw_avatar_companion(ctx, chip.x + 12.0F, chip.center_y(), 15.0F, cid, CompanionMood::idle, false);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       chip.x + 22.0F,
                                       chip.y,
                                       chip.h,
                                       p.name,
                                       type::meta,
                                       sel ? th.accent : th.text,
                                       sel ? FontStyle::semibold : FontStyle::medium);
        ctx.add_hit(chip, [&state, cid]() { state.new_task_assignee = cid; }, CursorKind::pointer);
        chip_x += cw + 6.0F;
      }
      fy += chips_h + 12.0F;

      const bool can_create = !trim_copy(state.new_task_title.text()).empty();
      draw_button(
          ctx,
          Rect{fx + form_inner_w - 82.0F, fy, 82.0F, 28.0F},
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
              toast_fn("Thread created");
            }
          },
          IconKind::plus,
          can_create);
      draw_button(ctx, Rect{fx + form_inner_w - 154.0F, fy, 64.0F, 28.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
        state.creating_task = false;
      });

      ly += form_h;
    }

    // Grouped Hairline Thread List (Waiting / Running / Settled)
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
      const bool show_approval_row =
          (group_status == CodingThreadStatus::waiting_on_you) && snap.pending_approval.has_value();
      if (items.empty() && !show_approval_row) {
        continue;
      }
      any_rendered = true;
      const ThreadStatusMeta meta = thread_status_meta(th, group_status);
      const std::size_t group_count = items.size() + (show_approval_row ? 1U : 0U);

      // Clean quiet section header
      const Rect grp_hdr{list_x, ly, list_vp.w, 28.0F};
      ctx.dl.rect(grp_hdr, 0.0F, th.panel.with_alpha(th.dark ? 0.50F : 0.65F));
      const float grp_title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                               list_x + 14.0F,
                                                               grp_hdr.y,
                                                               grp_hdr.h,
                                                               meta.label,
                                                               type::meta,
                                                               th.subtext,
                                                               FontStyle::semibold);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     list_x + 20.0F + grp_title_w,
                                     grp_hdr.y,
                                     grp_hdr.h,
                                     std::to_string(group_count),
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular);
      ctx.dl.divider(list_x, grp_hdr.y + grp_hdr.h - 1.0F, list_vp.w, th.line_soft, 1.0F);
      ly += grp_hdr.h;

      // Sleek compact pending approval priority row at the top of Waiting
      if (show_approval_row) {
        const PendingApprovalView& appr = *snap.pending_approval;
        const std::string appr_label = std::format("Approval · {} {}", appr.action_name, appr.target);
        const float approve_w =
            std::max(74.0F, std::ceil(ctx.atlas.measure_text("Approve", type::label, FontStyle::semibold) + 24.0F));
        const float deny_w =
            std::max(54.0F, std::ceil(ctx.atlas.measure_text("Deny", type::label, FontStyle::medium) + 22.0F));
        constexpr float kBtnH = 24.0F;
        const bool single_line_appr = (list_w >= approve_w + deny_w + 186.0F);
        const float appr_h = single_line_appr ? 44.0F : 64.0F;

        const Rect appr_row{list_x, ly, list_vp.w, appr_h};
        ctx.dl.rect(appr_row, 0.0F, th.amber_soft.with_alpha(th.dark ? 0.22F : 0.34F));
        ctx.dl.rect(Rect{appr_row.x, appr_row.y, 2.5F, appr_row.h}, 0.0F, th.amber);
        if (ctx.is_hovered(appr_row) && !appr.reason.empty()) {
          ctx.set_tooltip(appr_row, appr.reason);
        }

        const float ax = appr_row.x + 14.0F;
        const float right_edge = list_x + list_w - 6.0F;
        if (single_line_appr) {
          ctx.dl.circle(ax + 4.0F, appr_row.center_y(), 3.2F, th.amber);
          const float btn_y = appr_row.center_y() - kBtnH * 0.5F;
          const float deny_x = right_edge - deny_w;
          const float approve_x = deny_x - 6.0F - approve_w;
          const float text_max_w = std::max(40.0F, approve_x - (ax + 16.0F) - 10.0F);

          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         ax + 16.0F,
                                         appr_row.y,
                                         appr_row.h,
                                         appr_label,
                                         type::label,
                                         th.text,
                                         FontStyle::medium,
                                         text_max_w,
                                         true);
          draw_button(ctx,
                      Rect{approve_x, btn_y, approve_w, kBtnH},
                      "Approve",
                      ButtonVariant::primary,
                      [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
                        bridge.resolve_approval(id, true);
                        if (toast_fn) {
                          toast_fn("Approved");
                        }
                      });
          draw_button(ctx,
                      Rect{deny_x, btn_y, deny_w, kBtnH},
                      "Deny",
                      ButtonVariant::ghost,
                      [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
                        bridge.resolve_approval(id, false);
                        if (toast_fn) {
                          toast_fn("Denied");
                        }
                      });
        } else {
          ctx.dl.circle(ax + 4.0F, appr_row.y + 18.0F, 3.2F, th.amber);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         ax + 16.0F,
                                         appr_row.y + 8.0F,
                                         20.0F,
                                         appr_label,
                                         type::label,
                                         th.text,
                                         FontStyle::medium,
                                         std::max(40.0F, right_edge - (ax + 16.0F)),
                                         true);
          const float btn_y = appr_row.y + 32.0F;
          const float deny_x = right_edge - deny_w;
          const float approve_x = deny_x - 6.0F - approve_w;
          if (approve_x >= ax + 16.0F) {
            draw_button(ctx,
                        Rect{approve_x, btn_y, approve_w, kBtnH},
                        "Approve",
                        ButtonVariant::primary,
                        [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
                          bridge.resolve_approval(id, true);
                          if (toast_fn) {
                            toast_fn("Approved");
                          }
                        });
            draw_button(ctx,
                        Rect{deny_x, btn_y, deny_w, kBtnH},
                        "Deny",
                        ButtonVariant::ghost,
                        [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
                          bridge.resolve_approval(id, false);
                          if (toast_fn) {
                            toast_fn("Denied");
                          }
                        });
          } else {
            const float half_w = std::max(54.0F, (right_edge - ax - 6.0F) * 0.5F);
            draw_button(ctx,
                        Rect{ax, btn_y, half_w, kBtnH},
                        "Approve",
                        ButtonVariant::primary,
                        [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
                          bridge.resolve_approval(id, true);
                          if (toast_fn) {
                            toast_fn("Approved");
                          }
                        });
            draw_button(ctx,
                        Rect{ax + half_w + 6.0F, btn_y, half_w, kBtnH},
                        "Deny",
                        ButtonVariant::ghost,
                        [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
                          bridge.resolve_approval(id, false);
                          if (toast_fn) {
                            toast_fn("Denied");
                          }
                        });
          }
        }

        ctx.dl.divider(list_x, appr_row.y + appr_row.h - 1.0F, list_vp.w, th.line_soft, 1.0F);
        ly += appr_h;
      }

      // Clean hairline-divided thread rows
      constexpr float kRowH = 56.0F;
      for (const CodingThreadView* tp : items) {
        const CodingThreadView& t = *tp;
        const Rect row{list_x, ly, list_vp.w, kRowH};
        const bool is_selected = (t.id == state.selected_thread_id);
        const bool hovered = ctx.is_hovered(row);
        const std::uint64_t row_id = widget_id("tasks.thread.row", widget_id(t.id));
        const float hov_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 18.0F);

        if (is_selected) {
          ctx.dl.rect(row, 0.0F, th.selected);
          ctx.dl.rect(Rect{row.x, row.y, 2.5F, row.h}, 0.0F, th.accent);
        } else if (hov_t > 0.005F) {
          ctx.dl.rect(row, 0.0F, th.hover.with_alpha(0.72F * hov_t));
        }

        const float cx = row.x + 14.0F;
        const float cw = std::max(40.0F, list_w - 20.0F);

        // Line 1: status icon + concise title + right-aligned #PR
        ctx.dl.icon(meta.icon, cx + 6.0F, row.y + 18.0F, 12.2F, meta.fg);

        float pr_reserve = 0.0F;
        if (!t.pr_tag.empty()) {
          const float pw = ctx.atlas.measure_text(t.pr_tag, type::meta, FontStyle::mono);
          pr_reserve = pw + 10.0F;
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         cx + cw - pw,
                                         row.y + 8.0F,
                                         20.0F,
                                         t.pr_tag,
                                         type::meta,
                                         th.muted,
                                         FontStyle::mono);
        }

        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       cx + 18.0F,
                                       row.y + 8.0F,
                                       20.0F,
                                       t.title,
                                       type::ui,
                                       is_selected ? th.selected_text : th.text,
                                       is_selected ? FontStyle::semibold : FontStyle::medium,
                                       std::max(30.0F, cw - 18.0F - pr_reserve),
                                       true);

        // Line 2: 1 quiet metadata line (Fern · opus-4-6 · 2h ago)
        std::string meta_line{companion_profile(t.assignee).name};
        if (!t.model_label.empty()) {
          meta_line.append(std::format(" · {}", compact_model_name_only(t.model_label)));
        }
        const std::string short_time = compact_time_ago(t.time_ago);
        if (!short_time.empty()) {
          meta_line.append(std::format(" · {}", short_time));
        }
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       cx + 18.0F,
                                       row.y + 30.0F,
                                       17.0F,
                                       meta_line,
                                       type::meta,
                                       th.muted,
                                       FontStyle::regular,
                                       std::max(24.0F, cw - 18.0F),
                                       true);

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
                                   list_x + 16.0F,
                                   ly + 24.0F,
                                   std::max(60.0F, list_w - 28.0F),
                                   "No matching threads",
                                   type::ui,
                                   th.muted,
                                   FontStyle::regular);
      ly += 56.0F;
    }

    ly += 14.0F;
    ctx.pop_clip();

    state.scroll.set_bounds(ly - list_start_y, list_vp.h);
    ctx.register_scroll_region(list_vp, &state.scroll);
    draw_scrollbar(ctx, list_vp, state.scroll, kTasksListScrollId);
  }

  // Right Detail Pane (left-aligned max 740px, sleek single-line inline metadata bar)
  if (right_pane.w > 48.0F) {
    if (selected_thread == nullptr) {
      const std::string_view msg = "Select a thread";
      const float mw = ctx.atlas.measure_text(msg, type::body, FontStyle::medium);
      ctx.atlas.draw_text(ctx.dl,
                          right_pane.center_x() - mw * 0.5F,
                          right_pane.center_y() - 8.0F,
                          msg,
                          type::body,
                          th.muted,
                          FontStyle::medium);
    } else {
      const CodingThreadView& sel = *selected_thread;
      const ThreadStatusMeta sel_meta = thread_status_meta(th, sel.status);
      const auto& assignee_prof = companion_profile(sel.assignee);

      const float pad_x = std::clamp(right_pane.w * 0.045F, 28.0F, 44.0F);
      const float dx = right_pane.x + pad_x;
      const float dw = std::min(kTasksDetailMaxWidth, std::max(140.0F, right_pane.w - pad_x * 2.0F - 10.0F));
      float dy = right_pane.y + 22.0F;

      // Top Header Row: quiet #36 label + right-aligned compact actions
      const bool can_settle = (sel.status != CodingThreadStatus::settled);
      const bool can_open_chat = !sel.conversation_id.empty();
      constexpr float kActH = 28.0F;
      const float settle_w =
          std::max(114.0F, std::ceil(ctx.atlas.measure_text("Mark Settled", type::label, FontStyle::semibold) + 40.0F));
      const float chat_w =
          std::max(102.0F, std::ceil(ctx.atlas.measure_text("Open Chat", type::label, FontStyle::medium) + 40.0F));
      const float total_act_w = (can_settle ? settle_w : 0.0F) + (can_open_chat ? chat_w : 0.0F) +
                                (can_settle && can_open_chat ? 8.0F : 0.0F);
      const bool inline_actions = dw >= total_act_w + 80.0F;

      const std::string_view pr_eyebrow = sel.pr_tag.empty() ? std::string_view{sel.id} : std::string_view{sel.pr_tag};
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     dx,
                                     dy,
                                     kActH,
                                     pr_eyebrow,
                                     type::code,
                                     th.muted,
                                     FontStyle::mono,
                                     inline_actions ? std::max(40.0F, dw - total_act_w - 12.0F) : dw,
                                     true);

      auto draw_detail_actions =
          [&ctx, &bridge, &sel, &on_open_conversation, can_open_chat, can_settle, chat_w, settle_w](float ax_right,
                                                                                                    float ay) {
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
                      toast_fn("Marked settled");
                    }
                  },
                  IconKind::check);
            }
          };

      if (inline_actions) {
        draw_detail_actions(dx + dw, dy);
      }
      dy += kActH + 6.0F;

      // Crisp 18px Semibold Title
      const auto title_metrics =
          ctx.atlas.draw_wrapped(ctx.dl, dx, dy, sel.title, type::heading, th.text, dw, FontStyle::semibold);
      dy += title_metrics.height + 12.0F;

      if (!inline_actions && total_act_w > 0.0F) {
        draw_detail_actions(dx + total_act_w, dy);
        dy += kActH + 12.0F;
      }

      // Sleek Single-Line Inline Metadata Bar: 18px mascot + Fern · [Waiting] · opus-4-6 · xhigh · 2h ago
      constexpr float kMetaRowH = 24.0F;
      float mx = dx;
      float my_row = dy;
      const float max_mx = dx + dw;

      auto draw_dot_sep = [&ctx, &th](float& cursor_x, float row_y) {
        const float dot_w = ctx.atlas.measure_text("·", type::label, FontStyle::regular);
        ctx.atlas
            .draw_text_centered_y(ctx.dl, cursor_x + 7.0F, row_y, kMetaRowH, "·", type::label, th.muted, FontStyle::regular);
        cursor_x += dot_w + 14.0F;
      };

      // 18px mascot + assignee name
      draw_avatar_companion(ctx, mx + 9.0F, my_row + kMetaRowH * 0.5F, 18.0F, sel.assignee, CompanionMood::idle, true);
      mx += 24.0F;
      const float assignee_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                              mx,
                                                              my_row,
                                                              kMetaRowH,
                                                              assignee_prof.name,
                                                              type::label,
                                                              th.text,
                                                              FontStyle::medium);
      mx += assignee_w;

      // Subtle status pill
      const float pill_est_w = std::ceil(ctx.atlas.measure_text(sel_meta.label, type::meta, FontStyle::medium) + 16.0F);
      if (mx + 20.0F + pill_est_w > max_mx && mx > dx) {
        mx = dx;
        my_row += kMetaRowH + 4.0F;
      } else {
        draw_dot_sep(mx, my_row);
      }
      const float pill_h = std::round(10.2F * 1.82F);
      const float badge_w =
          draw_badge(ctx, mx, my_row + (kMetaRowH - pill_h) * 0.5F, sel_meta.label, sel_meta.bg, sel_meta.fg, type::meta);
      mx += badge_w;

      // Model & effort
      const std::string model_val = sel.model_label.empty() ? shorten_model_label(snap.settings.model_name)
                                                            : compact_model_and_effort(sel.model_label);
      if (!model_val.empty()) {
        const float mw = ctx.atlas.measure_text(model_val, type::label, FontStyle::regular);
        if (mx + 20.0F + mw > max_mx && mx > dx) {
          mx = dx;
          my_row += kMetaRowH + 4.0F;
        } else {
          draw_dot_sep(mx, my_row);
        }
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       mx,
                                       my_row,
                                       kMetaRowH,
                                       model_val,
                                       type::label,
                                       th.subtext,
                                       FontStyle::regular,
                                       std::max(40.0F, max_mx - mx),
                                       true);
        mx += std::min(mw, std::max(40.0F, max_mx - mx));
      }

      // Relative time
      const std::string time_val = sel.time_ago.empty() ? std::string{"Just now"} : compact_time_ago(sel.time_ago);
      const float tw = ctx.atlas.measure_text(time_val, type::label, FontStyle::regular);
      if (mx + 20.0F + tw > max_mx && mx > dx) {
        mx = dx;
        my_row += kMetaRowH + 4.0F;
      } else {
        draw_dot_sep(mx, my_row);
      }
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     mx,
                                     my_row,
                                     kMetaRowH,
                                     time_val,
                                     type::label,
                                     th.muted,
                                     FontStyle::regular,
                                     std::max(32.0F, max_mx - mx),
                                     true);

      dy = my_row + kMetaRowH + 16.0F;
      ctx.dl.divider(right_pane.x, dy, right_pane.w, th.line, 1.0F);
      dy += 1.0F;

      // Scrollable Markdown description, verification checklist & code blocks
      const Rect detail_vp{right_pane.x, dy, right_pane.w, std::max(16.0F, right_pane.y + right_pane.h - dy)};
      state.detail_scroll.step(ctx.dt_sec);
      ctx.push_clip(detail_vp);

      float my = detail_vp.y + 20.0F - state.detail_scroll.scroll_y;
      const float md_start_y = my;

      if (!sel.trace_steps.empty()) {
        auto [it, inserted] = state.trace_expanded.try_emplace(sel.id, true);
        static_cast<void>(inserted);
        const float trace_h = render_trace_steps_tree(ctx,
                                                      Rect{dx, my, dw, std::max(0.0F, detail_vp.y + detail_vp.h - my)},
                                                      sel.trace_steps,
                                                      sel.elapsed_sec,
                                                      sel.status,
                                                      it->second);
        my += trace_h + 18.0F;
      }

      if (!sel.summary.empty()) {
        const auto sum_m =
            ctx.atlas.measure_wrapped(sel.summary, type::ui, std::max(40.0F, dw - 14.0F), FontStyle::regular);
        ctx.dl.rect(Rect{dx, my + 2.0F, 2.0F, std::max(12.0F, sum_m.height - 4.0F)}, 1.0F, th.accent_line);
        ctx.atlas.draw_wrapped(ctx.dl, dx + 12.0F, my, sel.summary, type::ui, th.subtext, std::max(40.0F, dw - 14.0F));
        my += sum_m.height + 16.0F;
      }

      if (!sel.detail_markdown.empty()) {
        md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
        md_style.base_font_size = type::body;
        md_style.paragraph_spacing = 10.0F;
        md_style.block_spacing = 12.0F;
        md_style.soft_break_as_newline = false;
        const float rendered_h = md::render_interactive_markdown(ctx,
                                                                 md_cache,
                                                                 sel.detail_markdown,
                                                                 md_style,
                                                                 dx,
                                                                 my,
                                                                 dw,
                                                                 widget_id("task.md", widget_id(sel.id)),
                                                                 state.detail_md_state,
                                                                 &state.detail_scroll,
                                                                 my - md_start_y);
        my += rendered_h + 28.0F;
      } else {
        my += 28.0F;
      }

      ctx.pop_clip();

      state.detail_scroll.set_bounds(my - md_start_y + 14.0F, detail_vp.h);
      ctx.register_scroll_region(detail_vp, &state.detail_scroll);
      draw_scrollbar(ctx, detail_vp, state.detail_scroll, kTasksDetailScrollId);
    }
  }

  // Crisp vertical splitter & 6px ew_resize gutter
  const bool splitter_active = splitter_hovered || splitter_dragging;
  if (splitter_active) {
    ctx.dl.rect(Rect{splitter_x - 1.0F, body_rect.y, 2.0F, body_rect.h}, 1.0F, th.accent);
  } else {
    ctx.dl.vdivider(splitter_x, body_rect.y, body_rect.h, th.line, 1.0F);
  }
  ctx.add_hit(gutter, {}, CursorKind::ew_resize);
}

}  // namespace orangutan::vkui
