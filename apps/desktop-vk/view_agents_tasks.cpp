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

namespace orangutan::vkui {
namespace {

constexpr float kHeaderHeight = 70.0F;
constexpr float kFilterBarHeight = 46.0F;
constexpr float kMaxAgentsWidth = 1120.0F;

constexpr std::uint64_t kAgentsScrollId = widget_id("view.agents.scroll");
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

[[nodiscard]] std::string format_tokens_short(std::uint64_t tokens) {
  if (tokens == 0U) {
    return "0 tok";
  }
  const double v = static_cast<double>(tokens);
  if (v >= 1'000'000'000.0) {
    return std::format("{:.1f}B tok", v / 1'000'000'000.0);
  }
  if (v >= 1'000'000.0) {
    return std::format("{:.1f}M tok", v / 1'000'000.0);
  }
  if (v >= 1'000.0) {
    return std::format("{:.1f}K tok", v / 1'000.0);
  }
  return std::format("{} tok", tokens);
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
// Agents Team Studio (flat hairline tiles, zero drop shadows)
// ---------------------------------------------------------------------------

TextEditor* active_editor(AgentsViewState& state, std::uint64_t focus_id) {
  if (state.editing_agent.has_value() && focus_id == kAgentsHandbookEditorId) {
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

  // Pinned Header
  const Rect header_rect{area.x, area.y, area.w, kHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float pad_x = std::clamp(area.w * 0.03F, 20.0F, 32.0F);
  const auto& lead_prof = companion_profile(snap.lead_companion);
  const std::string squad_badge = std::format("Lead: {} · {} agents", lead_prof.name, snap.agents.size());
  const float badge_w = ctx.atlas.measure_text(squad_badge, 11.5F, FontStyle::medium) + 20.0F;
  const float title_max_w = std::max(80.0F, area.w - pad_x * 2.0F - badge_w - 16.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 13.0F,
                               title_max_w,
                               "Agents",
                               21.0F,
                               th.text,
                               FontStyle::bold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 42.0F,
                               title_max_w,
                               "Your multi-agent companion squad. Configure models, reasoning effort, and handbooks.",
                               12.8F,
                               th.muted,
                               FontStyle::regular);

  if (area.w > 460.0F) {
    draw_badge(ctx,
               area.x + area.w - pad_x - badge_w,
               area.y + (kHeaderHeight - 22.0F) * 0.5F,
               squad_badge,
               th.accent_soft,
               th.accent,
               11.5F,
               th.accent_line);
  }

  ctx.dl.divider(area.x, area.y + kHeaderHeight - 1.0F, area.w, th.line, 1.0F);

  // Scrollable Viewport
  const Rect viewport{area.x, area.y + kHeaderHeight, area.w, std::max(0.0F, area.h - kHeaderHeight)};
  if (viewport.h <= 8.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);

  const float outer_margin_x = std::clamp(area.w * 0.03F, 18.0F, 36.0F);
  const float content_w = std::min(kMaxAgentsWidth, std::max(280.0F, viewport.w - outer_margin_x * 2.0F - 10.0F));
  const float content_x = viewport.x + (viewport.w - content_w) * 0.5F;

  ctx.push_clip(viewport);

  float cursor_y = viewport.y + 16.0F - state.scroll.scroll_y;
  const float start_y = cursor_y;

  // -------------------------------------------------------------------------
  // Flat Inline Configuration Panel (when editing an agent — zero shadow)
  // -------------------------------------------------------------------------
  if (state.editing_agent.has_value()) {
    const CompanionId edit_id = *state.editing_agent;
    const auto it = std::ranges::find(snap.agents, edit_id, &AgentMemberState::id);
    const std::string cur_model = (it != snap.agents.end()) ? it->assigned_model : snap.settings.model_name;
    const std::vector<std::string> models = build_model_choices(snap, cur_model);
    if (state.editing_model_idx < 0 || static_cast<std::size_t>(state.editing_model_idx) >= models.size()) {
      state.editing_model_idx = 0;
    }

    constexpr float kEditPadX = 18.0F;
    constexpr float kEditPadY = 14.0F;
    const float edit_inner_w = std::max(140.0F, content_w - kEditPadX * 2.0F);
    const float chips_h = measure_chip_rows_height(ctx.atlas, models, edit_inner_w, 26.0F, 6.0F, 6.0F);
    constexpr float kEditorBoxH = 88.0F;
    const float edit_card_h = kEditPadY + 38.0F + 12.0F + 18.0F + chips_h + 12.0F + 18.0F + 32.0F + 12.0F + 18.0F +
                              kEditorBoxH + 14.0F + 32.0F + kEditPadY;

    const Rect edit_card{content_x, cursor_y, content_w, edit_card_h};
    ctx.dl.rect(edit_card, 8.0F, th.panel.with_alpha(th.dark ? 0.65F : 0.72F), th.accent_line, 1.0F);
    ctx.dl.rect(Rect{edit_card.x, edit_card.y, 3.0F, edit_card.h}, 1.5F, th.accent);

    const float ex = edit_card.x + kEditPadX;
    float ey = edit_card.y + kEditPadY;
    const auto& prof = companion_profile(edit_id);

    draw_avatar_companion(ctx, ex + 16.0F, ey + 16.0F, 32.0F, edit_id, CompanionMood::thinking, true);
    ctx.atlas.draw_text(ctx.dl,
                        ex + 42.0F,
                        ey + 1.0F,
                        std::format("Configure {}", prof.name),
                        14.8F,
                        th.text,
                        FontStyle::semibold);
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 ex + 42.0F,
                                 ey + 20.0F,
                                 std::max(60.0F, edit_inner_w - 82.0F),
                                 prof.role_title,
                                 11.8F,
                                 th.muted,
                                 FontStyle::regular);
    draw_icon_button(
        ctx,
        Rect{edit_card.x + edit_card.w - kEditPadX - 26.0F, ey + 2.0F, 26.0F, 26.0F},
        IconKind::close,
        [&state]() { state.editing_agent.reset(); },
        "Close editor",
        false,
        13.5F);
    ey += 38.0F;
    ctx.dl.divider(ex, ey + 4.0F, edit_inner_w, th.line_soft, 1.0F);
    ey += 12.0F;

    ctx.atlas.draw_text(ctx.dl, ex, ey, "Assigned model", 11.8F, th.subtext, FontStyle::semibold);
    ey += 18.0F;
    float chip_x = ex;
    float chip_y = ey;
    for (std::size_t mi = 0U; mi < models.size(); ++mi) {
      const float cw = std::ceil(ctx.atlas.measure_text(models[mi], 11.8F, FontStyle::medium) + 20.0F);
      if (chip_x > ex && chip_x + cw > ex + edit_inner_w) {
        chip_x = ex;
        chip_y += 32.0F;
      }
      const Rect chip_rect{chip_x, chip_y, cw, 26.0F};
      const bool selected = (static_cast<int>(mi) == state.editing_model_idx);
      const bool hovered = ctx.is_hovered(chip_rect);
      const Color bg = selected ? th.accent_soft : (hovered ? th.hover : th.surface);
      const Color border = selected ? th.accent_line : (hovered ? th.line_strong : th.line);
      const Color fg = selected ? th.accent : th.text;
      ctx.dl.pill(chip_rect, bg, border, 1.0F);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     chip_rect.x + 10.0F,
                                     chip_rect.y,
                                     chip_rect.h,
                                     models[mi],
                                     11.8F,
                                     fg,
                                     selected ? FontStyle::semibold : FontStyle::medium);
      ctx.add_hit(
          chip_rect,
          [&state, idx = static_cast<int>(mi)]() { state.editing_model_idx = idx; },
          CursorKind::pointer);
      chip_x += cw + 6.0F;
    }
    ey += chips_h + 12.0F;

    ctx.atlas.draw_text(ctx.dl, ex, ey, "Reasoning effort", 11.8F, th.subtext, FontStyle::semibold);
    ey += 18.0F;
    const float seg_w = std::min(286.0F, edit_inner_w);
    draw_segmented_control(
        ctx,
        Rect{ex, ey, seg_w, 32.0F},
        kEffortLabels,
        effort_to_index(state.editing_effort),
        [&state](int idx) { state.editing_effort = index_to_effort(idx); },
        12.0F);
    ey += 32.0F + 12.0F;

    ctx.atlas.draw_text(ctx.dl, ex, ey, "Agent handbook & directives", 11.8F, th.subtext, FontStyle::semibold);
    ey += 18.0F;
    draw_text_box(
        ctx,
        Rect{ex, ey, edit_inner_w, kEditorBoxH},
        state.handbook_editor,
        kAgentsHandbookEditorId,
        "Describe this agent's role, conventions, and standing responsibilities...",
        ctx.active_focus_id == kAgentsHandbookEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kAgentsHandbookEditorId);
          }
        },
        12.8F);
    ey += kEditorBoxH + 14.0F;

    constexpr float kSaveW = 104.0F;
    constexpr float kCancelW = 80.0F;
    const std::string chosen_model = models[static_cast<std::size_t>(state.editing_model_idx)];
    draw_button(
        ctx,
        Rect{ex + edit_inner_w - kSaveW, ey, kSaveW, 32.0F},
        "Save",
        ButtonVariant::primary,
        [&bridge, &state, edit_id, chosen_model, toast_fn = ctx.on_show_toast]() {
          bridge.update_agent_config(edit_id,
                                     chosen_model,
                                     state.editing_effort,
                                     trim_copy(state.handbook_editor.text()));
          state.editing_agent.reset();
          if (toast_fn) {
            toast_fn(std::format("Updated {} configuration", companion_profile(edit_id).name));
          }
        },
        IconKind::check);
    draw_button(ctx,
                Rect{ex + edit_inner_w - kSaveW - kCancelW - 8.0F, ey, kCancelW, 32.0F},
                "Cancel",
                ButtonVariant::ghost,
                [&state]() { state.editing_agent.reset(); });

    cursor_y += edit_card_h + 14.0F;
  }

  // -------------------------------------------------------------------------
  // Sleek Low-Profile Flat Grid of Agent Tiles (1px hairlines, zero shadows)
  // -------------------------------------------------------------------------
  if (snap.agents.empty()) {
    const Rect empty_box{content_x, cursor_y, content_w, 96.0F};
    ctx.dl.rect(empty_box, 8.0F, th.surface, th.line, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_box.x + 20.0F,
                                   empty_box.y,
                                   empty_box.h,
                                   "No agents configured in this workspace yet.",
                                   13.5F,
                                   th.muted,
                                   FontStyle::regular);
    cursor_y += 112.0F;
  } else {
    constexpr float kGridGap = 12.0F;
    const int cols = content_w >= 860.0F ? 3 : (content_w >= 540.0F ? 2 : 1);
    const float card_w = (content_w - kGridGap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
    constexpr float kTileH = 228.0F;

    for (std::size_t i = 0U; i < snap.agents.size(); ++i) {
      const AgentMemberState& agent = snap.agents[i];
      const int col = static_cast<int>(i % static_cast<std::size_t>(cols));
      const int row = static_cast<int>(i / static_cast<std::size_t>(cols));
      const float card_x = content_x + static_cast<float>(col) * (card_w + kGridGap);
      const float card_y = cursor_y + static_cast<float>(row) * (kTileH + kGridGap);
      const Rect tile{card_x, card_y, card_w, kTileH};

      const bool is_lead = (snap.lead_companion == agent.id);
      const bool is_editing = (state.editing_agent == agent.id);
      const Color border = is_editing ? th.accent : (is_lead ? th.accent_line : th.line);
      ctx.dl.rect(tile, 8.0F, th.surface, border, is_editing ? 1.4F : 1.0F);

      const float ix = tile.x + 14.0F;
      const float iw = std::max(80.0F, tile.w - 28.0F);
      float iy = tile.y + 14.0F;

      // Top section: clickable 44px animated mascot + name/role/status
      const std::size_t slot = companion_slot(agent.id);
      const float avatar_cx = ix + 22.0F;
      const float avatar_cy = iy + 24.0F;
      const Rect avatar_hit{ix, iy + 2.0F, 44.0F, 44.0F};
      draw_avatar_companion(ctx,
                            avatar_cx,
                            avatar_cy,
                            44.0F,
                            agent.id,
                            mood_for_agent(agent),
                            true,
                            state.pet_bounces[slot],
                            true,
                            agent.status);
      const auto& prof = companion_profile(agent.id);
      ctx.add_hit(
          avatar_hit,
          [&state,
           slot,
           name = std::string{prof.name},
           greet = std::string{prof.greeting},
           toast_fn = ctx.on_show_toast]() {
            state.pet_bounces[slot] = 1.0F;
            if (toast_fn) {
              toast_fn(std::format("{}: {}", name, greet));
            }
          },
          CursorKind::pointer);

      const float meta_x = ix + 54.0F;
      const float meta_w = std::max(40.0F, iw - 54.0F);

      const std::string display_name = agent.name.empty() ? std::string{prof.name} : agent.name;
      const float lead_reserve = is_lead ? 44.0F : 0.0F;
      const float name_max_w = std::max(30.0F, meta_w - lead_reserve);
      const float drawn_name_w =
          ctx.atlas
              .draw_text_ellipsis(ctx.dl, meta_x, iy, name_max_w, display_name, 14.8F, th.text, FontStyle::semibold);
      if (is_lead) {
        draw_badge(ctx,
                   meta_x + std::min(drawn_name_w, name_max_w) + 6.0F,
                   iy,
                   "Lead",
                   th.accent_soft,
                   th.accent,
                   10.2F,
                   th.accent_line);
      }

      const std::string_view role = agent.role_title.empty() ? prof.role_title : std::string_view{agent.role_title};
      ctx.atlas.draw_text_ellipsis(ctx.dl, meta_x, iy + 19.0F, meta_w, role, 11.6F, th.subtext, FontStyle::regular);

      const StatusVisual sv = agent_status_visual(th, agent.status);
      const float sw = draw_badge(ctx, meta_x, iy + 36.0F, sv.label, sv.bg, sv.fg, 10.2F);
      const std::string tok_str = format_tokens_short(agent.total_tokens);
      if (meta_w - sw - 6.0F > 44.0F) {
        draw_badge(ctx, meta_x + sw + 6.0F, iy + 36.0F, tok_str, th.panel, th.muted, 10.2F, th.line_soft);
      }

      iy += 60.0F;

      // Subtle flat status/task line
      const Rect task_strip{ix, iy, iw, 24.0F};
      ctx.dl.rect(task_strip, 6.0F, th.panel);
      ctx.dl.circle(task_strip.x + 9.0F, task_strip.center_y(), 2.8F, sv.fg);
      const std::string_view task_text =
          agent.current_task.empty() ? std::string_view{"Standing by"} : std::string_view{agent.current_task};
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     task_strip.x + 18.0F,
                                     task_strip.y,
                                     task_strip.h,
                                     task_text,
                                     11.5F,
                                     th.subtext,
                                     FontStyle::regular,
                                     std::max(20.0F, task_strip.w - 24.0F),
                                     true);
      iy += 30.0F;

      // Model + Effort pills (clipped cleanly)
      ctx.push_clip(Rect{ix, iy, iw, 22.0F});
      const float mw = draw_badge(ctx, ix, iy, agent.assigned_model, th.bg, th.subtext, 10.4F, th.line);
      if (mw + 40.0F <= iw) {
        draw_badge(ctx,
                   ix + mw + 6.0F,
                   iy,
                   effort_badge_text(agent.reasoning_effort),
                   th.accent_soft.with_alpha(0.75F),
                   th.accent,
                   10.4F);
      }
      ctx.pop_clip();
      iy += 24.0F;

      // Handbook excerpt (up to 2 crisp wrapped lines)
      const std::string_view handbook =
          agent.handbook_excerpt.empty() ? prof.task_focus : std::string_view{agent.handbook_excerpt};
      const auto wrapped = ctx.atlas.wrap_text(handbook, 11.8F, iw, FontStyle::regular);
      const float lh = ctx.atlas.line_height(11.8F, FontStyle::regular);
      const std::size_t max_lines = std::min<std::size_t>(wrapped.size(), 2U);
      for (std::size_t li = 0U; li < max_lines; ++li) {
        if (li == 1U && wrapped.size() > 2U) {
          std::string line_more = wrapped[li].text;
          line_more.append("…");
          ctx.atlas.draw_text_ellipsis(ctx.dl, ix, iy + static_cast<float>(li) * lh, iw, line_more, 11.8F, th.muted);
        } else {
          ctx.atlas.draw_text(ctx.dl, ix, iy + static_cast<float>(li) * lh, wrapped[li].text, 11.8F, th.muted);
        }
      }

      // Bottom hairline + compact action row
      const float footer_y = tile.y + tile.h - 40.0F;
      ctx.dl.divider(ix, footer_y - 7.0F, iw, th.line_soft, 1.0F);

      const float btn_h = 28.0F;
      const float msg_w = std::clamp(iw * 0.34F, 72.0F, 92.0F);
      const float cfg_w = std::clamp(iw * 0.36F, 78.0F, 98.0F);
      draw_button(
          ctx,
          Rect{ix, footer_y, msg_w, btn_h},
          "Message",
          ButtonVariant::subtle,
          [cb = on_open_agent_dm, cid = agent.id]() {
            if (cb) {
              cb(cid);
            }
          },
          IconKind::chat);

      if (!is_lead && iw - msg_w - cfg_w > 66.0F) {
        const float lead_btn_w = std::min(74.0F, iw - msg_w - cfg_w - 10.0F);
        draw_button(ctx,
                    Rect{ix + msg_w + 5.0F, footer_y, lead_btn_w, btn_h},
                    "Set Lead",
                    ButtonVariant::ghost,
                    [&bridge, cid = agent.id, name = display_name, toast_fn = ctx.on_show_toast]() {
                      bridge.set_lead_companion(cid);
                      if (toast_fn) {
                        toast_fn(std::format("{} is now squad lead", name));
                      }
                    });
      }

      const std::vector<std::string> models = build_model_choices(snap, agent.assigned_model);
      int matched_model_idx = 0;
      for (std::size_t mi = 0U; mi < models.size(); ++mi) {
        if (models[mi] == agent.assigned_model) {
          matched_model_idx = static_cast<int>(mi);
          break;
        }
      }

      draw_button(
          ctx,
          Rect{ix + iw - cfg_w, footer_y, cfg_w, btn_h},
          is_editing ? "Editing" : "Configure",
          is_editing ? ButtonVariant::primary : ButtonVariant::secondary,
          [&state,
           cid = agent.id,
           matched_model_idx,
           effort = agent.reasoning_effort,
           handbook_copy = agent.handbook_excerpt,
           on_set_focus]() {
            if (state.editing_agent == cid) {
              state.editing_agent.reset();
              return;
            }
            state.editing_agent = cid;
            state.editing_model_idx = matched_model_idx;
            state.editing_effort = effort;
            state.handbook_editor.set_text(handbook_copy, true);
            state.scroll.scroll_to(0.0F, false);
            if (on_set_focus) {
              on_set_focus(kAgentsHandbookEditorId);
            }
          },
          IconKind::sliders);
    }

    const std::size_t row_count =
        (snap.agents.size() + static_cast<std::size_t>(cols) - 1U) / static_cast<std::size_t>(cols);
    cursor_y += static_cast<float>(row_count) * kTileH +
                static_cast<float>(row_count > 0U ? row_count - 1U : 0U) * kGridGap + 24.0F;
  }

  ctx.pop_clip();

  const float total_content_h = cursor_y - start_y + 16.0F;
  state.scroll.set_bounds(total_content_h, viewport.h);
  ctx.register_scroll_region(viewport, &state.scroll);
  draw_scrollbar(ctx, viewport, state.scroll, kAgentsScrollId);
}

// ---------------------------------------------------------------------------
// Multi-Agent Tasks & Coding Threads Board (flat edge-to-edge + draggable splitter)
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

  // Pinned Header Strip
  const Rect header_rect{area.x, area.y, area.w, kHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float pad_x = std::clamp(area.w * 0.025F, 18.0F, 28.0F);
  constexpr float kNewBtnW = 108.0F;
  constexpr float kNewBtnH = 32.0F;
  const float title_max_w = std::max(80.0F, area.w - pad_x * 2.0F - kNewBtnW - 16.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 13.0F,
                               title_max_w,
                               "Tasks & Coding Threads",
                               21.0F,
                               th.text,
                               FontStyle::bold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 42.0F,
                               title_max_w,
                               "Track approval gates, live coding threads, and settled pull requests.",
                               12.8F,
                               th.muted,
                               FontStyle::regular);

  draw_button(
      ctx,
      Rect{area.x + area.w - pad_x - kNewBtnW, area.y + (kHeaderHeight - kNewBtnH) * 0.5F, kNewBtnW, kNewBtnH},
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

  ctx.dl.divider(area.x, area.y + kHeaderHeight - 1.0F, area.w, th.line, 1.0F);

  // Filter Bar Strip
  const Rect filter_rect{area.x, area.y + kHeaderHeight, area.w, kFilterBarHeight};
  ctx.dl.rect(filter_rect, 0.0F, th.surface);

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
  const float seg_w = std::min(286.0F, std::max(180.0F, area.w - pad_x * 2.0F));
  draw_segmented_control(
      ctx,
      Rect{area.x + pad_x, filter_rect.y + (kFilterBarHeight - 30.0F) * 0.5F, seg_w, 30.0F},
      kFilterLabels,
      std::clamp(state.filter_idx, 0, 3),
      [&state](int idx) { state.filter_idx = idx; },
      12.2F);

  const float counts_avail = (area.x + area.w - pad_x) - (area.x + pad_x + seg_w) - 16.0F;
  if (counts_avail > 140.0F) {
    const std::string summary =
        std::format("{} waiting · {} running · {} settled", cnt_waiting, cnt_running, cnt_settled);
    const float sw = std::min(ctx.atlas.measure_text(summary, 11.8F, FontStyle::regular), counts_avail);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   area.x + area.w - pad_x - sw,
                                   filter_rect.y,
                                   kFilterBarHeight,
                                   summary,
                                   11.8F,
                                   th.muted,
                                   FontStyle::regular,
                                   counts_avail,
                                   true);
  }
  ctx.dl.divider(area.x, filter_rect.y + kFilterBarHeight - 1.0F, area.w, th.line, 1.0F);

  // Edge-to-Edge Flat Split Area with Draggable Vertical Divider
  const float split_top = area.y + kHeaderHeight + kFilterBarHeight;
  const Rect body_rect{area.x, split_top, area.w, std::max(0.0F, area.h - (kHeaderHeight + kFilterBarHeight))};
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
  const float min_left = std::min(240.0F, body_rect.w * 0.40F);
  const float max_left = std::max(min_left, body_rect.w - std::min(280.0F, body_rect.w * 0.45F));
  float left_w = std::clamp(body_rect.w * state.split_ratio, min_left, max_left);
  float splitter_x = std::round(body_rect.x + left_w);
  Rect gutter{splitter_x - 3.0F, body_rect.y, 6.0F, body_rect.h};

  bool splitter_dragging = (ctx.active_drag_id == kTasksSplitterId);
  bool splitter_hovered = ctx.is_hovered(gutter);
  if (splitter_dragging) {
    if (ctx.mouse_down) {
      left_w = std::clamp(ctx.mouse_x - body_rect.x, min_left, max_left);
      state.split_ratio = body_rect.w > 1.0F ? (left_w / body_rect.w) : 0.48F;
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

  // Subtle tonal split: whisper-cool sidebar tone on left list, crisp pure surface on right detail.
  ctx.dl.rect(left_vp, 0.0F, th.dark ? th.rail : th.bg);
  ctx.dl.rect(right_pane, 0.0F, th.surface);

  // -------------------------------------------------------------------------
  // Left Pane: Inline New Task Form, Flat Approval Banner, Compact Hairline List
  // -------------------------------------------------------------------------
  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(left_vp);

  const float list_x = left_vp.x;
  const float list_w = std::max(120.0F, left_vp.w - 12.0F);
  float ly = left_vp.y - state.scroll.scroll_y;
  const float list_start_y = ly;

  // Flat inline "New task" panel (no shadow)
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

  // Flat Interactive Pending Approval Guard Banner (zero drop shadow)
  if (snap.pending_approval.has_value()) {
    const PendingApprovalView& appr = *snap.pending_approval;
    const float appr_inner_w = std::max(80.0F, list_w - 32.0F);
    const auto reason_metrics = ctx.atlas.measure_wrapped(appr.reason, 12.0F, appr_inner_w, FontStyle::regular);
    const float appr_h = 12.0F + 30.0F + 8.0F + 24.0F + 6.0F + reason_metrics.height + 10.0F + 30.0F + 12.0F;

    const Rect appr_box{list_x, ly, left_vp.w, appr_h};
    ctx.dl.rect(appr_box, 0.0F, th.amber_soft.with_alpha(th.dark ? 0.38F : 0.55F));
    ctx.dl.rect(Rect{appr_box.x, appr_box.y, 3.0F, appr_box.h}, 0.0F, th.amber);
    ctx.dl.divider(appr_box.x, appr_box.y + appr_box.h - 1.0F, appr_box.w, th.amber.with_alpha(0.35F), 1.0F);

    const float ax = list_x + 16.0F;
    float ay = ly + 12.0F;
    draw_avatar_companion(ctx, ax + 13.0F, ay + 13.0F, 26.0F, CompanionId::pebble, CompanionMood::guarding, true);
    ctx.atlas.draw_text(ctx.dl, ax + 34.0F, ay + 4.0F, "Pebble Approval Guard", 13.0F, th.text, FontStyle::semibold);
    ay += 34.0F;

    const Rect cmd_strip{ax, ay, appr_inner_w, 24.0F};
    ctx.dl.rect(cmd_strip, 5.0F, th.surface, th.line, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cmd_strip.x + 8.0F,
                                   cmd_strip.y,
                                   cmd_strip.h,
                                   std::format("{}({})", appr.action_name, appr.target),
                                   11.5F,
                                   th.text,
                                   FontStyle::mono,
                                   std::max(20.0F, cmd_strip.w - 16.0F),
                                   true);
    ay += 30.0F;

    ctx.atlas.draw_wrapped(ctx.dl, ax, ay, appr.reason, 12.0F, th.subtext, appr_inner_w, FontStyle::regular);
    ay += reason_metrics.height + 10.0F;

    draw_button(
        ctx,
        Rect{ax, ay, 96.0F, 30.0F},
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
        Rect{ax + 104.0F, ay, 82.0F, 30.0F},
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

  // Compact Flat Hairline-Divided Task List (matching Cumora Screenshot 0)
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

    // Compact tonal group strip with hairline bottom
    const Rect grp_hdr{list_x, ly, left_vp.w, 30.0F};
    ctx.dl.rect(grp_hdr, 0.0F, th.panel.with_alpha(th.dark ? 0.55F : 0.72F));
    ctx.dl.icon(meta.icon, list_x + 20.0F, grp_hdr.center_y(), 12.5F, meta.fg);
    const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                         list_x + 32.0F,
                                                         grp_hdr.y,
                                                         grp_hdr.h,
                                                         meta.label,
                                                         11.8F,
                                                         th.subtext,
                                                         FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   list_x + 38.0F + title_w,
                                   grp_hdr.y,
                                   grp_hdr.h,
                                   std::to_string(items.size()),
                                   11.2F,
                                   th.muted,
                                   FontStyle::medium);
    ctx.dl.divider(list_x, grp_hdr.y + grp_hdr.h - 1.0F, left_vp.w, th.line_soft, 1.0F);
    ly += grp_hdr.h;

    constexpr float kRowH = 66.0F;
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
      const float cw = std::max(40.0F, list_w - 28.0F);

      // Line 1: status icon + title + compact PR tag
      ctx.dl.icon(meta.icon, cx + 6.0F, row.y + 18.0F, 13.0F, meta.fg);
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
      const float meta_y = row.y + 36.0F;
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
  // Right Pane: Flat Full-Height Markdown Thread Detail Reading Pane
  // -------------------------------------------------------------------------
  if (right_pane.w > 40.0F) {
    if (selected_thread == nullptr) {
      ctx.dl.icon(IconKind::split_tasks, right_pane.center_x(), right_pane.center_y() - 18.0F, 26.0F, th.muted);
      const std::string_view msg = "Select a coding thread to inspect details";
      const float mw = ctx.atlas.measure_text(msg, 13.0F, FontStyle::regular);
      ctx.atlas
          .draw_text(ctx.dl, right_pane.center_x() - mw * 0.5F, right_pane.center_y() + 10.0F, msg, 13.0F, th.muted);
    } else {
      const CodingThreadView& sel = *selected_thread;
      const ThreadStatusMeta sel_meta = thread_status_meta(th, sel.status);

      const float dx = right_pane.x + 24.0F;
      const float dw = std::max(80.0F, right_pane.w - 48.0F);
      float dy = right_pane.y + 18.0F;

      // Badges row (status + PR tag + relative time)
      float bx = dx;
      bx += draw_badge(ctx, bx, dy, sel_meta.label, sel_meta.bg, sel_meta.fg, 11.0F) + 8.0F;
      if (!sel.pr_tag.empty()) {
        draw_badge(ctx, bx, dy, sel.pr_tag, th.panel, th.subtext, 11.0F, th.line);
      }
      if (!sel.time_ago.empty()) {
        const float tw = ctx.atlas.measure_text(sel.time_ago, 11.5F, FontStyle::regular);
        ctx.atlas.draw_text_centered_y(ctx.dl, dx + dw - tw, dy, 21.0F, sel.time_ago, 11.5F, th.muted);
      }
      dy += 28.0F;

      // Thread Title
      const auto title_metrics =
          ctx.atlas.draw_wrapped(ctx.dl, dx, dy, sel.title, 16.5F, th.text, dw, FontStyle::semibold);
      dy += title_metrics.height + 12.0F;

      // Assignee Strip + Inline Action Buttons
      const auto& assignee_prof = companion_profile(sel.assignee);
      draw_avatar_companion(ctx, dx + 14.0F, dy + 14.0F, 28.0F, sel.assignee, CompanionMood::idle, true);
      ctx.atlas.draw_text(ctx.dl, dx + 38.0F, dy, assignee_prof.name, 13.0F, th.text, FontStyle::semibold);
      const std::string subtitle = sel.model_label.empty() ? std::string{assignee_prof.role_title} : sel.model_label;
      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   dx + 38.0F,
                                   dy + 16.0F,
                                   std::max(40.0F, dw - 40.0F),
                                   subtitle,
                                   11.5F,
                                   th.muted,
                                   FontStyle::regular);
      dy += 38.0F;

      float action_x = dx;
      if (sel.status != CodingThreadStatus::settled) {
        draw_button(
            ctx,
            Rect{action_x, dy, 122.0F, 30.0F},
            "Mark Settled",
            ButtonVariant::primary,
            [&bridge, tid = sel.id, toast_fn = ctx.on_show_toast]() {
              bridge.settle_coding_thread(tid);
              if (toast_fn) {
                toast_fn("Coding thread marked settled");
              }
            },
            IconKind::check);
        action_x += 130.0F;
      }
      if (!sel.conversation_id.empty()) {
        draw_button(
            ctx,
            Rect{action_x, dy, 110.0F, 30.0F},
            "Open Chat",
            ButtonVariant::secondary,
            [cb = on_open_conversation, cid = sel.conversation_id]() {
              if (cb) {
                cb(cid);
              }
            },
            IconKind::chat);
      }
      dy += 40.0F;

      ctx.dl.divider(right_pane.x, dy, right_pane.w, th.line, 1.0F);
      dy += 12.0F;

      const Rect detail_vp{right_pane.x, dy, right_pane.w, std::max(16.0F, right_pane.y + right_pane.h - dy)};
      state.detail_scroll.step(ctx.dt_sec);
      ctx.push_clip(detail_vp);

      const float md_x = dx;
      const float md_w = std::max(60.0F, dw - 10.0F);
      float my = detail_vp.y + 4.0F - state.detail_scroll.scroll_y;
      const float md_start_y = my;

      if (!sel.summary.empty()) {
        const auto sum_m = ctx.atlas.measure_wrapped(sel.summary, 12.8F, md_w - 20.0F, FontStyle::regular);
        const Rect sum_box{md_x, my, md_w, sum_m.height + 16.0F};
        ctx.dl.rect(sum_box, 6.0F, th.panel, th.line_soft, 1.0F);
        ctx.atlas.draw_wrapped(ctx.dl, md_x + 10.0F, my + 8.0F, sel.summary, 12.8F, th.subtext, md_w - 20.0F);
        my += sum_box.h + 14.0F;
      }

      const std::string_view detail_md =
          sel.detail_markdown.empty()
              ? std::string_view{"*No extended Markdown notes recorded for this coding thread yet.*"}
              : std::string_view{sel.detail_markdown};
      md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
      md_style.soft_break_as_newline = false;
      const float rendered_h = md::render_markdown(ctx, md_cache, detail_md, md_style, md_x, my, md_w);
      my += rendered_h + 24.0F;

      ctx.pop_clip();

      state.detail_scroll.set_bounds(my - md_start_y + 12.0F, detail_vp.h);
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
