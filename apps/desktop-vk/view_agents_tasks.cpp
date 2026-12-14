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

constexpr float kHeaderHeight = 76.0F;
constexpr float kFilterBarHeight = 50.0F;
constexpr float kMaxAgentsWidth = 1140.0F;

constexpr std::uint64_t kAgentsScrollId = widget_id("view.agents.scroll");
constexpr std::uint64_t kAgentsHandbookEditorId = widget_id("view.agents.handbook");
constexpr std::uint64_t kTasksListScrollId = widget_id("view.tasks.list_scroll");
constexpr std::uint64_t kTasksDetailScrollId = widget_id("view.tasks.detail_scroll");
constexpr std::uint64_t kTasksNewTitleEditorId = widget_id("view.tasks.new_title");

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
      return CompanionMood::idle;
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
    const float w = std::ceil(atlas.measure_text(lbl, 12.0F, FontStyle::medium) + 22.0F);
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
// Agents Team Studio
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
  const Color canvas_bg = th.dark ? th.bg : th.rail;
  ctx.dl.rect(area, 0.0F, canvas_bg);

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
                               area.y + 16.0F,
                               title_max_w,
                               "Agents",
                               22.0F,
                               th.text,
                               FontStyle::bold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 46.0F,
                               title_max_w,
                               "Your multi-agent companion squad. Configure models, reasoning effort, and handbooks.",
                               13.0F,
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

  const float outer_margin_x = std::clamp(area.w * 0.035F, 20.0F, 44.0F);
  const float content_w = std::min(kMaxAgentsWidth, std::max(280.0F, viewport.w - outer_margin_x * 2.0F - 10.0F));
  const float content_x = viewport.x + (viewport.w - content_w) * 0.5F;

  ctx.push_clip(viewport);

  float cursor_y = viewport.y + 22.0F - state.scroll.scroll_y;
  const float start_y = cursor_y;

  // -------------------------------------------------------------------------
  // Inline Configuration Editor Card (when editing an agent)
  // -------------------------------------------------------------------------
  if (state.editing_agent.has_value()) {
    const CompanionId edit_id = *state.editing_agent;
    const auto it = std::ranges::find(snap.agents, edit_id, &AgentMemberState::id);
    const std::string cur_model = (it != snap.agents.end()) ? it->assigned_model : snap.settings.model_name;
    const std::vector<std::string> models = build_model_choices(snap, cur_model);
    if (state.editing_model_idx < 0 || static_cast<std::size_t>(state.editing_model_idx) >= models.size()) {
      state.editing_model_idx = 0;
    }

    constexpr float kEditPadX = 22.0F;
    constexpr float kEditPadY = 18.0F;
    const float edit_inner_w = std::max(140.0F, content_w - kEditPadX * 2.0F);
    const float chips_h = measure_chip_rows_height(ctx.atlas, models, edit_inner_w, 28.0F, 8.0F, 8.0F);
    constexpr float kEditorBoxH = 96.0F;
    const float edit_card_h = kEditPadY + 42.0F + 14.0F + 20.0F + chips_h + 14.0F + 20.0F + 34.0F + 14.0F + 20.0F +
                              kEditorBoxH + 16.0F + 34.0F + kEditPadY;

    const Rect edit_card{content_x, cursor_y, content_w, edit_card_h};
    draw_card(ctx, edit_card, 12.0F, true);
    ctx.dl.rect(Rect{edit_card.x, edit_card.y, 4.0F, edit_card.h}, 2.0F, th.accent);

    const float ex = edit_card.x + kEditPadX;
    float ey = edit_card.y + kEditPadY;
    const auto& prof = companion_profile(edit_id);

    // Header row
    draw_avatar_companion(ctx, ex + 18.0F, ey + 18.0F, 36.0F, edit_id, CompanionMood::thinking, true);
    ctx.atlas.draw_text(ctx.dl,
                        ex + 46.0F,
                        ey + 2.0F,
                        std::format("Configure {}", prof.name),
                        15.5F,
                        th.text,
                        FontStyle::semibold);
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 ex + 46.0F,
                                 ey + 22.0F,
                                 std::max(60.0F, edit_inner_w - 86.0F),
                                 prof.role_title,
                                 12.0F,
                                 th.muted,
                                 FontStyle::regular);
    draw_icon_button(
        ctx,
        Rect{edit_card.x + edit_card.w - kEditPadX - 28.0F, ey + 4.0F, 28.0F, 28.0F},
        IconKind::close,
        [&state]() { state.editing_agent.reset(); },
        "Close editor",
        false,
        14.0F);
    ey += 42.0F;
    ctx.dl.divider(ex, ey + 6.0F, edit_inner_w, th.line_soft, 1.0F);
    ey += 14.0F;

    // Model selector chips
    ctx.atlas.draw_text(ctx.dl, ex, ey, "Assigned model", 12.0F, th.subtext, FontStyle::semibold);
    ey += 20.0F;
    float chip_x = ex;
    float chip_y = ey;
    for (std::size_t mi = 0U; mi < models.size(); ++mi) {
      const float cw = std::ceil(ctx.atlas.measure_text(models[mi], 12.0F, FontStyle::medium) + 22.0F);
      if (chip_x > ex && chip_x + cw > ex + edit_inner_w) {
        chip_x = ex;
        chip_y += 36.0F;
      }
      const Rect chip_rect{chip_x, chip_y, cw, 28.0F};
      const bool selected = (static_cast<int>(mi) == state.editing_model_idx);
      const bool hovered = ctx.is_hovered(chip_rect);
      const Color bg = selected ? th.accent_soft : (hovered ? th.hover : th.panel);
      const Color border = selected ? th.accent_line : (hovered ? th.line_strong : th.line);
      const Color fg = selected ? th.accent : th.text;
      ctx.dl.pill(chip_rect, bg, border, 1.0F);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     chip_rect.x + 11.0F,
                                     chip_rect.y,
                                     chip_rect.h,
                                     models[mi],
                                     12.0F,
                                     fg,
                                     selected ? FontStyle::semibold : FontStyle::medium);
      ctx.add_hit(
          chip_rect,
          [&state, idx = static_cast<int>(mi)]() { state.editing_model_idx = idx; },
          CursorKind::pointer);
      chip_x += cw + 8.0F;
    }
    ey += chips_h + 14.0F;

    // Reasoning effort segmented control
    ctx.atlas.draw_text(ctx.dl, ex, ey, "Reasoning effort", 12.0F, th.subtext, FontStyle::semibold);
    ey += 20.0F;
    const float seg_w = std::min(300.0F, edit_inner_w);
    draw_segmented_control(
        ctx,
        Rect{ex, ey, seg_w, 34.0F},
        kEffortLabels,
        effort_to_index(state.editing_effort),
        [&state](int idx) { state.editing_effort = index_to_effort(idx); },
        12.5F);
    ey += 34.0F + 14.0F;

    // Handbook TextEditor
    ctx.atlas.draw_text(ctx.dl, ex, ey, "Agent handbook & directives", 12.0F, th.subtext, FontStyle::semibold);
    ey += 20.0F;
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
        13.0F);
    ey += kEditorBoxH + 16.0F;

    // Action bar
    constexpr float kSaveW = 116.0F;
    constexpr float kCancelW = 86.0F;
    const std::string chosen_model = models[static_cast<std::size_t>(state.editing_model_idx)];
    draw_button(
        ctx,
        Rect{ex + edit_inner_w - kSaveW, ey, kSaveW, 34.0F},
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
                Rect{ex + edit_inner_w - kSaveW - kCancelW - 10.0F, ey, kCancelW, 34.0F},
                "Cancel",
                ButtonVariant::ghost,
                [&state]() { state.editing_agent.reset(); });

    cursor_y += edit_card_h + 20.0F;
  }

  // -------------------------------------------------------------------------
  // Responsive 2- or 3-column Grid of Agent Cards
  // -------------------------------------------------------------------------
  if (snap.agents.empty()) {
    const Rect empty_card{content_x, cursor_y, content_w, 120.0F};
    draw_card(ctx, empty_card, 12.0F, false);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_card.x + 24.0F,
                                   empty_card.y,
                                   empty_card.h,
                                   "No agents configured in this workspace yet.",
                                   14.0F,
                                   th.muted,
                                   FontStyle::regular);
    cursor_y += 140.0F;
  } else {
    constexpr float kGridGap = 16.0F;
    const int cols = content_w >= 880.0F ? 3 : (content_w >= 540.0F ? 2 : 1);
    const float card_w = (content_w - kGridGap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
    constexpr float kCardH = 264.0F;

    for (std::size_t i = 0U; i < snap.agents.size(); ++i) {
      const AgentMemberState& agent = snap.agents[i];
      const int col = static_cast<int>(i % static_cast<std::size_t>(cols));
      const int row = static_cast<int>(i / static_cast<std::size_t>(cols));
      const float card_x = content_x + static_cast<float>(col) * (card_w + kGridGap);
      const float card_y = cursor_y + static_cast<float>(row) * (kCardH + kGridGap);
      const Rect card{card_x, card_y, card_w, kCardH};

      const bool is_lead = (snap.lead_companion == agent.id);
      const bool is_editing = (state.editing_agent == agent.id);
      draw_card(ctx, card, 12.0F, is_editing);
      if (is_editing || is_lead) {
        const Color ring_col = is_editing ? th.accent : th.accent_line;
        ctx.dl.rect(card, 12.0F, Color{0.0F, 0.0F, 0.0F, 0.0F}, ring_col, is_editing ? 1.5F : 1.0F);
      }

      const float ix = card.x + 18.0F;
      const float iw = std::max(80.0F, card.w - 36.0F);
      float iy = card.y + 18.0F;

      // Top section: clickable 52px live animated mascot + name/role/badges
      const std::size_t slot = companion_slot(agent.id);
      const float avatar_cx = ix + 26.0F;
      const float avatar_cy = iy + 28.0F;
      const Rect avatar_hit{ix, iy + 2.0F, 52.0F, 52.0F};
      draw_avatar_companion(ctx,
                            avatar_cx,
                            avatar_cy,
                            52.0F,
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

      const float meta_x = ix + 64.0F;
      const float meta_w = std::max(40.0F, iw - 64.0F);

      // Name + Lead badge
      const std::string display_name = agent.name.empty() ? std::string{prof.name} : agent.name;
      const float lead_reserve = is_lead ? 48.0F : 0.0F;
      const float name_max_w = std::max(30.0F, meta_w - lead_reserve);
      const float drawn_name_w = ctx.atlas.draw_text_ellipsis(ctx.dl,
                                                              meta_x,
                                                              iy + 1.0F,
                                                              name_max_w,
                                                              display_name,
                                                              15.5F,
                                                              th.text,
                                                              FontStyle::semibold);
      if (is_lead) {
        draw_badge(ctx,
                   meta_x + std::min(drawn_name_w, name_max_w) + 6.0F,
                   iy + 1.0F,
                   "Lead",
                   th.accent_soft,
                   th.accent,
                   10.5F,
                   th.accent_line);
      }

      // Role title
      const std::string_view role = agent.role_title.empty() ? prof.role_title : std::string_view{agent.role_title};
      ctx.atlas.draw_text_ellipsis(ctx.dl, meta_x, iy + 22.0F, meta_w, role, 12.0F, th.subtext, FontStyle::regular);

      // Status pill + token total badge
      const StatusVisual sv = agent_status_visual(th, agent.status);
      const float sw = draw_badge(ctx, meta_x, iy + 41.0F, sv.label, sv.bg, sv.fg, 10.5F);
      const std::string tok_str = format_tokens_short(agent.total_tokens);
      if (meta_w - sw - 6.0F > 46.0F) {
        draw_badge(ctx, meta_x + sw + 6.0F, iy + 41.0F, tok_str, th.panel, th.muted, 10.5F, th.line_soft);
      }

      iy += 70.0F;

      // Current task strip
      const Rect task_strip{ix, iy, iw, 28.0F};
      ctx.dl.rect(task_strip, 7.0F, th.panel);
      ctx.dl.circle(task_strip.x + 11.0F, task_strip.center_y(), 3.0F, sv.fg);
      const std::string_view task_text =
          agent.current_task.empty() ? std::string_view{"Standing by"} : std::string_view{agent.current_task};
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     task_strip.x + 20.0F,
                                     task_strip.y,
                                     task_strip.h,
                                     task_text,
                                     11.8F,
                                     th.subtext,
                                     FontStyle::regular,
                                     std::max(20.0F, task_strip.w - 28.0F),
                                     true);
      iy += 36.0F;

      // Model + Effort pills (clipped to card inner width for long custom model names)
      ctx.push_clip(Rect{ix, iy, iw, 24.0F});
      const float mw = draw_badge(ctx, ix, iy, agent.assigned_model, th.surface, th.subtext, 10.8F, th.line);
      if (mw + 42.0F <= iw) {
        draw_badge(ctx,
                   ix + mw + 6.0F,
                   iy,
                   effort_badge_text(agent.reasoning_effort),
                   th.accent_soft.with_alpha(0.75F),
                   th.accent,
                   10.8F);
      }
      ctx.pop_clip();
      iy += 28.0F;

      // Handbook excerpt (up to 2 cleanly wrapped lines)
      const std::string_view handbook =
          agent.handbook_excerpt.empty() ? prof.task_focus : std::string_view{agent.handbook_excerpt};
      const auto wrapped = ctx.atlas.wrap_text(handbook, 12.0F, iw, FontStyle::regular);
      const float lh = ctx.atlas.line_height(12.0F, FontStyle::regular);
      const std::size_t max_lines = std::min<std::size_t>(wrapped.size(), 2U);
      for (std::size_t li = 0U; li < max_lines; ++li) {
        if (li == 1U && wrapped.size() > 2U) {
          std::string line_more = wrapped[li].text;
          line_more.append("…");
          ctx.atlas.draw_text_ellipsis(ctx.dl, ix, iy + static_cast<float>(li) * lh, iw, line_more, 12.0F, th.muted);
        } else {
          ctx.atlas.draw_text(ctx.dl, ix, iy + static_cast<float>(li) * lh, wrapped[li].text, 12.0F, th.muted);
        }
      }

      // Bottom hairline + action row
      const float footer_y = card.y + card.h - 46.0F;
      ctx.dl.divider(ix, footer_y - 8.0F, iw, th.line_soft, 1.0F);

      const float btn_h = 30.0F;
      const float msg_w = std::clamp(iw * 0.34F, 76.0F, 96.0F);
      const float cfg_w = std::clamp(iw * 0.36F, 82.0F, 102.0F);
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

      if (!is_lead && iw - msg_w - cfg_w > 70.0F) {
        const float lead_btn_w = std::min(78.0F, iw - msg_w - cfg_w - 12.0F);
        draw_button(ctx,
                    Rect{ix + msg_w + 6.0F, footer_y, lead_btn_w, btn_h},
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
    cursor_y += static_cast<float>(row_count) * kCardH +
                static_cast<float>(row_count > 0U ? row_count - 1U : 0U) * kGridGap + 28.0F;
  }

  ctx.pop_clip();

  const float total_content_h = cursor_y - start_y + 22.0F;
  state.scroll.set_bounds(total_content_h, viewport.h);
  ctx.register_scroll_region(viewport, &state.scroll);
  draw_scrollbar(ctx, viewport, state.scroll, kAgentsScrollId);
}

// ---------------------------------------------------------------------------
// Multi-Agent Tasks & Coding Threads Board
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
  const Color canvas_bg = th.dark ? th.bg : th.rail;
  ctx.dl.rect(area, 0.0F, canvas_bg);

  // Pinned Header Strip
  const Rect header_rect{area.x, area.y, area.w, kHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  const float pad_x = std::clamp(area.w * 0.03F, 20.0F, 32.0F);
  constexpr float kNewBtnW = 112.0F;
  constexpr float kNewBtnH = 34.0F;
  const float title_max_w = std::max(80.0F, area.w - pad_x * 2.0F - kNewBtnW - 16.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 16.0F,
                               title_max_w,
                               "Tasks & Coding Threads",
                               22.0F,
                               th.text,
                               FontStyle::bold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               area.x + pad_x,
                               area.y + 46.0F,
                               title_max_w,
                               "Track approval gates, live coding threads, and settled pull requests.",
                               13.0F,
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
  const float seg_w = std::min(296.0F, std::max(180.0F, area.w - pad_x * 2.0F));
  draw_segmented_control(
      ctx,
      Rect{area.x + pad_x, filter_rect.y + (kFilterBarHeight - 32.0F) * 0.5F, seg_w, 32.0F},
      kFilterLabels,
      std::clamp(state.filter_idx, 0, 3),
      [&state](int idx) { state.filter_idx = idx; },
      12.5F);

  const float counts_avail = (area.x + area.w - pad_x) - (area.x + pad_x + seg_w) - 16.0F;
  if (counts_avail > 140.0F) {
    const std::string summary =
        std::format("{} waiting · {} running · {} settled", cnt_waiting, cnt_running, cnt_settled);
    const float sw = std::min(ctx.atlas.measure_text(summary, 12.0F, FontStyle::regular), counts_avail);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   area.x + area.w - pad_x - sw,
                                   filter_rect.y,
                                   kFilterBarHeight,
                                   summary,
                                   12.0F,
                                   th.muted,
                                   FontStyle::regular,
                                   counts_avail,
                                   true);
  }
  ctx.dl.divider(area.x, filter_rect.y + kFilterBarHeight - 1.0F, area.w, th.line, 1.0F);

  // Split Content Area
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

  constexpr float kSplitGap = 16.0F;
  const float outer_pad = std::clamp(area.w * 0.025F, 14.0F, 24.0F);
  const float usable_w = std::max(100.0F, body_rect.w - outer_pad * 2.0F - kSplitGap);
  const float left_w = std::clamp(usable_w * 0.52F, 240.0F, std::max(240.0F, usable_w - 220.0F));
  const float right_w = std::max(160.0F, usable_w - left_w);

  const Rect left_vp{body_rect.x + outer_pad, body_rect.y, left_w, body_rect.h};
  const Rect right_card_outer{left_vp.x + left_vp.w + kSplitGap,
                              body_rect.y + 16.0F,
                              right_w,
                              std::max(40.0F, body_rect.h - 32.0F)};

  // -------------------------------------------------------------------------
  // Left Pane: New Task Form, Approval Guard, Grouped Coding Thread Cards
  // -------------------------------------------------------------------------
  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(left_vp);

  const float list_w = std::max(120.0F, left_vp.w - 12.0F);
  float ly = left_vp.y + 16.0F - state.scroll.scroll_y;
  const float list_start_y = ly;

  // Expandable inline "New task" creation form
  if (state.creating_task) {
    // Measure assignee chip rows height
    constexpr float kChipH = 26.0F;
    float cx_m = 0.0F;
    int chip_rows = 1;
    const float form_inner_w = std::max(80.0F, list_w - 32.0F);
    for (const auto cid : kAllCompanions) {
      const float cw = std::ceil(ctx.atlas.measure_text(companion_profile(cid).name, 11.5F, FontStyle::medium) + 34.0F);
      if (cx_m > 0.0F && cx_m + cw > form_inner_w) {
        ++chip_rows;
        cx_m = 0.0F;
      }
      cx_m += cw + 6.0F;
    }
    const float chips_h = static_cast<float>(chip_rows) * kChipH + static_cast<float>(chip_rows - 1) * 6.0F;
    const float form_h = 16.0F + 22.0F + 10.0F + 36.0F + 12.0F + 18.0F + chips_h + 14.0F + 32.0F + 16.0F;

    const Rect form_card{left_vp.x, ly, list_w, form_h};
    draw_card(ctx, form_card, 12.0F, true);
    ctx.dl.rect(form_card, 12.0F, Color{0.0F, 0.0F, 0.0F, 0.0F}, th.accent_line, 1.0F);

    const float fx = form_card.x + 16.0F;
    float fy = form_card.y + 16.0F;
    ctx.atlas.draw_text(ctx.dl, fx, fy, "Create coding thread", 14.0F, th.text, FontStyle::semibold);
    fy += 28.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, form_inner_w, 36.0F},
        state.new_task_title,
        kTasksNewTitleEditorId,
        "Task title (e.g. desktop-vk: add snapshot diff viewer)",
        ctx.active_focus_id == kTasksNewTitleEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kTasksNewTitleEditorId);
          }
        },
        13.0F);
    fy += 46.0F;

    ctx.atlas.draw_text(ctx.dl, fx, fy, "Assign to", 11.5F, th.muted, FontStyle::medium);
    fy += 18.0F;

    float chip_x = fx;
    float chip_y = fy;
    for (const auto cid : kAllCompanions) {
      const auto& p = companion_profile(cid);
      const float cw = std::ceil(ctx.atlas.measure_text(p.name, 11.5F, FontStyle::medium) + 34.0F);
      if (chip_x > fx && chip_x + cw > fx + form_inner_w) {
        chip_x = fx;
        chip_y += kChipH + 6.0F;
      }
      const Rect chip{chip_x, chip_y, cw, kChipH};
      const bool sel = (state.new_task_assignee == cid);
      const bool hov = ctx.is_hovered(chip);
      ctx.dl.pill(chip, sel ? th.accent_soft : (hov ? th.hover : th.panel), sel ? th.accent_line : th.line, 1.0F);
      draw_avatar_companion(ctx, chip.x + 13.0F, chip.center_y(), 16.0F, cid, CompanionMood::idle, false);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     chip.x + 25.0F,
                                     chip.y,
                                     chip.h,
                                     p.name,
                                     11.5F,
                                     sel ? th.accent : th.text,
                                     sel ? FontStyle::semibold : FontStyle::medium);
      ctx.add_hit(chip, [&state, cid]() { state.new_task_assignee = cid; }, CursorKind::pointer);
      chip_x += cw + 6.0F;
    }
    fy += chips_h + 14.0F;

    const bool can_create = !trim_copy(state.new_task_title.text()).empty();
    draw_button(
        ctx,
        Rect{fx + form_inner_w - 92.0F, fy, 92.0F, 32.0F},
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
    draw_button(ctx, Rect{fx + form_inner_w - 178.0F, fy, 78.0F, 32.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
      state.creating_task = false;
    });

    ly += form_h + 14.0F;
  }

  // Prominent Interactive Pending Approval Guard Card
  if (snap.pending_approval.has_value()) {
    const PendingApprovalView& appr = *snap.pending_approval;
    const float appr_inner_w = std::max(80.0F, list_w - 32.0F);
    const auto reason_metrics = ctx.atlas.measure_wrapped(appr.reason, 12.2F, appr_inner_w, FontStyle::regular);
    const float appr_h = 16.0F + 38.0F + 8.0F + 26.0F + 8.0F + reason_metrics.height + 14.0F + 32.0F + 16.0F;

    const Rect appr_card{left_vp.x, ly, list_w, appr_h};
    ctx.dl.shadow(appr_card, 12.0F, 12.0F, 2.0F, th.shadow);
    ctx.dl.rect(appr_card, 12.0F, th.surface, th.amber.with_alpha(0.65F), 1.3F);
    ctx.dl.rect(Rect{appr_card.x, appr_card.y, 4.0F, appr_card.h}, 2.0F, th.amber);

    const float ax = appr_card.x + 16.0F;
    float ay = appr_card.y + 16.0F;
    draw_avatar_companion(ctx, ax + 16.0F, ay + 16.0F, 32.0F, CompanionId::pebble, CompanionMood::guarding, true);
    ctx.atlas.draw_text(ctx.dl, ax + 42.0F, ay + 1.0F, "Pebble Approval Guard", 13.5F, th.text, FontStyle::semibold);
    draw_badge(ctx, ax + 42.0F, ay + 20.0F, "Action requires confirmation", th.amber_soft, th.amber, 10.5F);
    ay += 44.0F;

    const Rect cmd_strip{ax, ay, appr_inner_w, 26.0F};
    ctx.dl.rect(cmd_strip, 6.0F, th.code_bg, th.code_border, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cmd_strip.x + 10.0F,
                                   cmd_strip.y,
                                   cmd_strip.h,
                                   std::format("{}({})", appr.action_name, appr.target),
                                   11.8F,
                                   th.text,
                                   FontStyle::mono,
                                   std::max(20.0F, cmd_strip.w - 20.0F),
                                   true);
    ay += 34.0F;

    ctx.atlas.draw_wrapped(ctx.dl, ax, ay, appr.reason, 12.2F, th.subtext, appr_inner_w, FontStyle::regular);
    ay += reason_metrics.height + 14.0F;

    draw_button(
        ctx,
        Rect{ax, ay, 102.0F, 32.0F},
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
        Rect{ax + 110.0F, ay, 86.0F, 32.0F},
        "Deny",
        ButtonVariant::danger,
        [&bridge, id = appr.id, toast_fn = ctx.on_show_toast]() {
          bridge.resolve_approval(id, false);
          if (toast_fn) {
            toast_fn("Action denied");
          }
        },
        IconKind::close);

    ly += appr_h + 16.0F;
  }

  // Grouped Task Cards (Waiting on you, Running, Settled)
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

    // Group section header
    ctx.dl.icon(meta.icon, left_vp.x + 8.0F, ly + 11.0F, 13.5F, meta.fg);
    const float title_w =
        ctx.atlas.draw_text(ctx.dl, left_vp.x + 22.0F, ly + 2.0F, meta.label, 12.5F, th.subtext, FontStyle::semibold);
    draw_badge(ctx, left_vp.x + 28.0F + title_w, ly + 1.0F, std::to_string(items.size()), meta.bg, meta.fg, 10.5F);
    ly += 28.0F;

    constexpr float kTaskCardH = 88.0F;
    for (const CodingThreadView* tp : items) {
      const CodingThreadView& t = *tp;
      const Rect card{left_vp.x, ly, list_w, kTaskCardH};
      const bool is_selected = (t.id == state.selected_thread_id);
      const bool hovered = ctx.is_hovered(card);

      const Color card_bg = is_selected ? th.selected : (hovered ? th.hover : th.surface);
      const Color card_border = is_selected ? th.accent : (hovered ? th.line_strong : th.line);
      ctx.dl.rect(card, 10.0F, card_bg, card_border, is_selected ? 1.5F : 1.0F);

      const float cx = card.x + 14.0F;
      const float cw = std::max(40.0F, card.w - 28.0F);

      // Top row: status icon + title + PR tag
      ctx.dl.icon(meta.icon, cx + 7.0F, card.y + 19.0F, 14.0F, meta.fg);
      float pr_reserve = 0.0F;
      if (!t.pr_tag.empty()) {
        const float pw = std::ceil(ctx.atlas.measure_text(t.pr_tag, 11.0F, FontStyle::mono) + 14.0F);
        pr_reserve = pw + 8.0F;
        const Rect pr_pill{cx + cw - pw, card.y + 10.0F, pw, 19.0F};
        ctx.dl.pill(pr_pill, is_selected ? th.surface : th.panel, th.line, 1.0F);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       pr_pill.x + 7.0F,
                                       pr_pill.y,
                                       pr_pill.h,
                                       t.pr_tag,
                                       11.0F,
                                       th.subtext,
                                       FontStyle::mono);
      }

      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   cx + 20.0F,
                                   card.y + 11.0F,
                                   std::max(30.0F, cw - 20.0F - pr_reserve),
                                   t.title,
                                   13.2F,
                                   is_selected ? th.selected_text : th.text,
                                   FontStyle::semibold);

      // Summary line
      const std::string_view summary_sv =
          t.summary.empty() ? std::string_view{"Open to view thread notes"} : std::string_view{t.summary};
      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   cx + 20.0F,
                                   card.y + 34.0F,
                                   std::max(30.0F, cw - 20.0F),
                                   summary_sv,
                                   12.0F,
                                   th.subtext,
                                   FontStyle::regular);

      // Bottom metadata row: assignee mascot + name + model + relative time
      const float meta_y = card.y + 57.0F;
      draw_avatar_companion(ctx, cx + 9.0F, meta_y + 10.0F, 18.0F, t.assignee, CompanionMood::idle, false);
      const float time_w = t.time_ago.empty() ? 0.0F : ctx.atlas.measure_text(t.time_ago, 11.0F, FontStyle::regular);
      const std::string meta_str = t.model_label.empty()
                                       ? std::string{companion_profile(t.assignee).name}
                                       : std::format("{} · {}", companion_profile(t.assignee).name, t.model_label);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cx + 24.0F,
                                     meta_y,
                                     20.0F,
                                     meta_str,
                                     11.2F,
                                     th.muted,
                                     FontStyle::regular,
                                     std::max(24.0F, cw - 28.0F - time_w),
                                     true);
      if (!t.time_ago.empty()) {
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       cx + cw - time_w,
                                       meta_y,
                                       20.0F,
                                       t.time_ago,
                                       11.0F,
                                       th.muted,
                                       FontStyle::regular);
      }

      ctx.add_hit(
          card,
          [&state, tid = t.id]() {
            state.selected_thread_id = tid;
            state.detail_scroll.scroll_to(0.0F, true);
          },
          CursorKind::pointer);

      ly += kTaskCardH + 8.0F;
    }

    ly += 10.0F;
  }

  if (!any_rendered) {
    const Rect empty_card{left_vp.x, ly, list_w, 92.0F};
    draw_card(ctx, empty_card, 12.0F, false);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_card.x + 18.0F,
                                   empty_card.y,
                                   empty_card.h,
                                   "No coding threads match this filter.",
                                   13.0F,
                                   th.muted,
                                   FontStyle::regular);
    ly += 104.0F;
  }

  ly += 16.0F;
  ctx.pop_clip();

  state.scroll.set_bounds(ly - list_start_y + 16.0F, left_vp.h);
  ctx.register_scroll_region(left_vp, &state.scroll);
  draw_scrollbar(ctx, left_vp, state.scroll, kTasksListScrollId);

  // -------------------------------------------------------------------------
  // Right Pane: Selected Thread Markdown Detail Card
  // -------------------------------------------------------------------------
  draw_card(ctx, right_card_outer, 12.0F, false);

  if (selected_thread == nullptr) {
    ctx.dl.icon(IconKind::split_tasks,
                right_card_outer.center_x(),
                right_card_outer.center_y() - 18.0F,
                28.0F,
                th.muted);
    const std::string_view msg = "Select a coding thread to inspect details";
    const float mw = ctx.atlas.measure_text(msg, 13.0F, FontStyle::regular);
    ctx.atlas.draw_text(ctx.dl,
                        right_card_outer.center_x() - mw * 0.5F,
                        right_card_outer.center_y() + 10.0F,
                        msg,
                        13.0F,
                        th.muted);
    return;
  }

  const CodingThreadView& sel = *selected_thread;
  const ThreadStatusMeta sel_meta = thread_status_meta(th, sel.status);

  const float dx = right_card_outer.x + 22.0F;
  const float dw = std::max(80.0F, right_card_outer.w - 44.0F);
  float dy = right_card_outer.y + 20.0F;

  // Badges row (status + PR tag + time_ago)
  float bx = dx;
  bx += draw_badge(ctx, bx, dy, sel_meta.label, sel_meta.bg, sel_meta.fg, 11.0F) + 8.0F;
  if (!sel.pr_tag.empty()) {
    draw_badge(ctx, bx, dy, sel.pr_tag, th.panel, th.subtext, 11.0F, th.line);
  }
  if (!sel.time_ago.empty()) {
    const float tw = ctx.atlas.measure_text(sel.time_ago, 11.5F, FontStyle::regular);
    ctx.atlas.draw_text_centered_y(ctx.dl, dx + dw - tw, dy, 21.0F, sel.time_ago, 11.5F, th.muted);
  }
  dy += 30.0F;

  // Thread Title
  const auto title_metrics = ctx.atlas.draw_wrapped(ctx.dl, dx, dy, sel.title, 16.5F, th.text, dw, FontStyle::semibold);
  dy += title_metrics.height + 12.0F;

  // Assignee Profile Strip
  const auto& assignee_prof = companion_profile(sel.assignee);
  draw_avatar_companion(ctx, dx + 15.0F, dy + 15.0F, 30.0F, sel.assignee, CompanionMood::idle, true);
  ctx.atlas.draw_text(ctx.dl, dx + 40.0F, dy + 1.0F, assignee_prof.name, 13.0F, th.text, FontStyle::semibold);
  const std::string subtitle = sel.model_label.empty() ? std::string{assignee_prof.role_title} : sel.model_label;
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               dx + 40.0F,
                               dy + 17.0F,
                               std::max(40.0F, dw - 42.0F),
                               subtitle,
                               11.5F,
                               th.muted,
                               FontStyle::regular);
  dy += 40.0F;

  // Action Buttons Row
  float action_x = dx;
  if (sel.status != CodingThreadStatus::settled) {
    draw_button(
        ctx,
        Rect{action_x, dy, 126.0F, 32.0F},
        "Mark Settled",
        ButtonVariant::primary,
        [&bridge, tid = sel.id, toast_fn = ctx.on_show_toast]() {
          bridge.settle_coding_thread(tid);
          if (toast_fn) {
            toast_fn("Coding thread marked settled");
          }
        },
        IconKind::check);
    action_x += 136.0F;
  }
  if (!sel.conversation_id.empty()) {
    draw_button(
        ctx,
        Rect{action_x, dy, 114.0F, 32.0F},
        "Open Chat",
        ButtonVariant::secondary,
        [cb = on_open_conversation, cid = sel.conversation_id]() {
          if (cb) {
            cb(cid);
          }
        },
        IconKind::chat);
  }
  dy += 44.0F;

  ctx.dl.divider(dx, dy, dw, th.line_soft, 1.0F);
  dy += 12.0F;

  // Scrollable Markdown Detail Body
  const Rect detail_vp{right_card_outer.x + 4.0F,
                       dy,
                       std::max(40.0F, right_card_outer.w - 8.0F),
                       std::max(16.0F, right_card_outer.y + right_card_outer.h - dy - 12.0F)};
  state.detail_scroll.step(ctx.dt_sec);
  ctx.push_clip(detail_vp);

  const float md_x = dx;
  const float md_w = std::max(60.0F, dw - 10.0F);
  float my = detail_vp.y + 4.0F - state.detail_scroll.scroll_y;
  const float md_start_y = my;

  if (!sel.summary.empty()) {
    const auto sum_m = ctx.atlas.measure_wrapped(sel.summary, 13.0F, md_w - 24.0F, FontStyle::regular);
    const Rect sum_box{md_x, my, md_w, sum_m.height + 18.0F};
    ctx.dl.rect(sum_box, 8.0F, th.panel, th.line_soft, 1.0F);
    ctx.atlas.draw_wrapped(ctx.dl, md_x + 12.0F, my + 9.0F, sel.summary, 13.0F, th.subtext, md_w - 24.0F);
    my += sum_box.h + 14.0F;
  }

  const std::string_view detail_md =
      sel.detail_markdown.empty()
          ? std::string_view{"*No extended Markdown notes recorded for this coding thread yet.*"}
          : std::string_view{sel.detail_markdown};
  const md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
  const float rendered_h = md::render_markdown(ctx, md_cache, detail_md, md_style, md_x, my, md_w);
  my += rendered_h + 20.0F;

  ctx.pop_clip();

  state.detail_scroll.set_bounds(my - md_start_y + 12.0F, detail_vp.h);
  ctx.register_scroll_region(detail_vp, &state.detail_scroll);
  draw_scrollbar(ctx, detail_vp, state.detail_scroll, kTasksDetailScrollId);
}

}  // namespace orangutan::vkui
