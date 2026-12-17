#include "view/agents.hpp"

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

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kAgentsMinLeftWidth = 188.0F;
constexpr float kAgentsMaxLeftWidth = 340.0F;
constexpr float kAgentsDetailMaxWidth = 720.0F;

constexpr std::uint64_t kAgentsScrollId = widget_id("view.agents.scroll");
constexpr std::uint64_t kAgentsListScrollId = widget_id("view.agents.list_scroll");
constexpr std::uint64_t kAgentsSplitterId = widget_id("view.agents.splitter");
constexpr std::uint64_t kAgentsDetailEnterId = widget_id("view.agents.detail_enter");
constexpr std::uint64_t kAgentsHandbookEditorId = widget_id("view.agents.handbook");

constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};

[[nodiscard]] int effort_to_index(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low: return 0;
    case ReasoningEffort::medium: return 1;
    case ReasoningEffort::high: return 2;
    case ReasoningEffort::xhigh: return 3;
  }
  return 2;
}

[[nodiscard]] ReasoningEffort index_to_effort(int idx) noexcept {
  switch (idx) {
    case 0: return ReasoningEffort::low;
    case 1: return ReasoningEffort::medium;
    case 3: return ReasoningEffort::xhigh;
    default: return ReasoningEffort::high;
  }
}

[[nodiscard]] CompanionMood mood_for_agent(const AgentMemberState& agent) noexcept {
  return mood_for_status(agent.status);
}

struct StatusVisual {
  std::string_view label;
  Color bg;
  Color fg;
};

[[nodiscard]] StatusVisual agent_status_visual(const Theme& th, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online: return {"Online", th.green_soft, th.green};
    case AgentOnlineStatus::working: return {"Working", th.accent_soft, th.accent};
    case AgentOnlineStatus::waiting: return {"Waiting", th.amber_soft, th.amber};
    case AgentOnlineStatus::idle: return {"Idle", th.panel, th.muted};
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
  if (model.starts_with("claude-")) return std::string{model.substr(7U)};
  if (model == "orangutan-local-demo") return "local-demo";
  return std::string{model};
}

[[nodiscard]] std::string compact_time_ago(std::string_view raw) {
  if (raw.empty()) return {};
  if (raw == "yesterday") return "1d ago";
  auto replace_suffix = [](std::string_view text, std::string_view from, std::string_view to) -> std::string {
    if (text.size() > from.size() && text.ends_with(from)) {
      return std::string{text.substr(0U, text.size() - from.size())} + std::string{to};
    }
    return {};
  };
  if (auto s = replace_suffix(raw, " hours ago", "h ago"); !s.empty()) return s;
  if (auto s = replace_suffix(raw, " hour ago", "h ago"); !s.empty()) return s;
  if (auto s = replace_suffix(raw, " min ago", "m ago"); !s.empty()) return s;
  if (auto s = replace_suffix(raw, " mins ago", "m ago"); !s.empty()) return s;
  if (auto s = replace_suffix(raw, " days ago", "d ago"); !s.empty()) return s;
  if (auto s = replace_suffix(raw, " day ago", "d ago"); !s.empty()) return s;
  return std::string{raw};
}

[[nodiscard]] float measure_chip_rows_height(FontAtlas& atlas,
                                             const std::vector<std::string>& labels,
                                             float max_w,
                                             float chip_h,
                                             float gap_x,
                                             float gap_y) {
  if (labels.empty()) return chip_h;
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

struct ThreadStatusMeta {
  std::string_view label;
  IconKind icon;
  Color fg;
  Color bg;
};

[[nodiscard]] ThreadStatusMeta thread_status_meta(const Theme& th, CodingThreadStatus status) noexcept {
  switch (status) {
    case CodingThreadStatus::waiting_on_you: return {"Waiting", IconKind::alert_circle, th.amber, th.amber_soft};
    case CodingThreadStatus::running: return {"Running", IconKind::play, th.accent, th.accent_soft};
    case CodingThreadStatus::settled: return {"Settled", IconKind::check_circle, th.green, th.green_soft};
  }
  return {"Settled", IconKind::check_circle, th.green, th.green_soft};
}

}  // namespace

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

  // Header band (shares the window's 52px chrome row; content clears shell toggle & window controls)
  const Rect header_rect{area.x, area.y, area.w, kHeaderBarHeight};
  ctx.dl.rect(header_rect, 0.0F, th.bg);
  const Rect header_content = header_content_rect(ctx, header_rect, area.w >= 680.0F ? 24.0F : 16.0F);

  const float title_x = header_content.x;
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
  ctx.dl.pill(count_pill, th.panel, th.panel, 0.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 count_pill.x + (pill_w - count_tw) * 0.5F,
                                 count_pill.y,
                                 count_pill.h,
                                 count_str,
                                 type::meta,
                                 th.muted,
                                 FontStyle::medium);

  ctx.dl.divider(header_rect.x, header_rect.y + header_rect.h - 1.0F, header_rect.w, th.line_soft, 1.0F);

  const Rect body_rect{area.x, area.y + kHeaderBarHeight, area.w, std::max(0.0F, area.h - kHeaderBarHeight)};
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

  // Unified draggable vertical splitter (200..340px, default 248px)
  const float min_left = std::min(kAgentsMinLeftWidth, body_rect.w * 0.42F);
  const float max_left = std::clamp(body_rect.w - 340.0F, min_left, kAgentsMaxLeftWidth);
  const VerticalSplitterSpec split_spec{
      .id = kAgentsSplitterId,
      .bounds = body_rect,
      .default_size = kSidebarWidth,
      .min_size = min_left,
      .max_size = max_left,
      .anchor_right = false,
  };
  const VerticalSplitterResult split_res = begin_vertical_splitter(ctx, split_spec, state.left_width, true);
  const float splitter_x = split_res.divider_x;

  const Rect left_pane{body_rect.x + 10.0F,
                       body_rect.y + 4.0F,
                       std::max(40.0F, splitter_x - body_rect.x - 14.0F),
                       std::max(40.0F, body_rect.h - 14.0F)};
  const Rect right_pane{splitter_x + 1.0F,
                        body_rect.y,
                        std::max(0.0F, body_rect.x + body_rect.w - (splitter_x + 1.0F)),
                        body_rect.h};

  const Color left_bg = th.panel;
  ctx.dl.rect(left_pane, 10.0F, left_bg);

  // Left Roster Pane: borderless tonal inset panel with spring-gliding active selection pill
  state.list_scroll.step(ctx.dt_sec);
  ctx.push_clip(left_pane);

  float ly = left_pane.y + 6.0F - state.list_scroll.scroll_y;
  const float list_start_y = ly;

  if (snap.agents.empty()) {
    draw_empty_state(ctx, left_pane, IconKind::users, "No agents");
    ly += 120.0F;
  } else {
    constexpr float kRowH = 58.0F;
    const Color hover_bg = lerp_color(left_bg, th.hover, 0.72F);

    int sel_idx = 0;
    for (std::size_t i = 0U; i < snap.agents.size(); ++i) {
      if (selected != nullptr && snap.agents[i].id == selected->id) {
        sel_idx = static_cast<int>(i);
        break;
      }
    }
    const float target_sel_y = static_cast<float>(sel_idx) * kRowH;
    const float anim_sel_y = ctx.spring(widget_id("agents.roster.sel_y"), target_sel_y, kSpringSnappy);
    if (selected != nullptr) {
      const Rect sel_row{left_pane.x + 6.0F, list_start_y + anim_sel_y + 3.0F, std::max(24.0F, left_pane.w - 12.0F), kRowH - 6.0F};
      ctx.dl.rect(sel_row, 8.0F, th.selected);
    }

    for (std::size_t i = 0U; i < snap.agents.size(); ++i) {
      const AgentMemberState& agent = snap.agents[i];
      const auto& prof = companion_profile(agent.id);
      const Rect row{left_pane.x, ly, left_pane.w, kRowH};
      const bool is_selected = (selected != nullptr && agent.id == selected->id);
      const bool hovered = ctx.is_hovered(row);
      const std::uint64_t row_id = widget_id("agents.roster.row", static_cast<std::uint64_t>(agent.id));
      const float hov_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 20.0F);

      Color row_bg = is_selected ? th.selected : left_bg;
      if (!is_selected && hov_t > 0.005F) {
        row_bg = lerp_color(left_bg, hover_bg, hov_t);
        const Rect hov_box{row.x + 6.0F, row.y + 3.0F, std::max(24.0F, row.w - 12.0F), row.h - 6.0F};
        ctx.dl.rect(hov_box, 8.0F, row_bg);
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
                            true,
                            agent.status,
                            row_bg);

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

      ctx.add_hit(
          row,
          [&state, motion = ctx.motion, cid = agent.id, slot]() {
            if (state.selected_agent != cid) {
              state.selected_agent = cid;
              state.editing_agent.reset();
              state.scroll.scroll_to(0.0F, true);
              if (motion != nullptr) {
                motion->snap_spring(kAgentsDetailEnterId, 0.0F);
              }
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

  // Right Detail Canvas (fluid margins on narrow windows, optically centered max 720px on wide monitors)
  if (right_pane.w > 48.0F) {
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(right_pane);

    const float detail_enter_t = std::clamp(ctx.spring(kAgentsDetailEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
    const float detail_dy = (1.0F - detail_enter_t) * 5.0F;
    const float prev_detail_op = ctx.dl.opacity();
    if (detail_enter_t < 0.999F) {
      ctx.dl.set_opacity(prev_detail_op * (0.55F + 0.45F * detail_enter_t));
    }

    const ContentColumn col =
        smooth_content_column(ctx, widget_id("agents.detail.col_x"), right_pane, kAgentsDetailMaxWidth, 16.0F, 40.0F, 10.0F);
    const float content_w = std::max(220.0F, col.w);
    const float ix = std::round(col.x);
    float iy = right_pane.y + 26.0F + detail_dy - state.scroll.scroll_y;
    const float detail_start_y = iy - detail_dy;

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

      // 1. Companion Portrait Stage (68px tinted pedestal + 56px interactive mascot + identity + Message)
      constexpr float kStageSize = 68.0F;
      constexpr float kHeroAvatarSize = 54.0F;
      const float av_cx = ix + kStageSize * 0.5F;
      const float av_cy = iy + kStageSize * 0.5F;
      const Rect avatar_hit{ix, iy, kStageSize, kStageSize};
      const bool av_hovered = ctx.is_hovered(avatar_hit);
      const float av_hov =
          ctx.smooth(widget_id("agents.hero.av", static_cast<std::uint64_t>(sel.id)), av_hovered ? 1.0F : 0.0F, 20.0F);
      const float stage_alpha = (th.dark ? 0.14F : 0.10F) + (th.dark ? 0.10F : 0.07F) * av_hov;
      const Color stage_bg = prof.accent.with_alpha(stage_alpha);
      const Color stage_composited = lerp_color(th.surface, prof.accent, stage_alpha);
      ctx.dl.rect(avatar_hit, 18.0F, stage_bg);
      if (av_hovered) {
        ctx.set_tooltip(avatar_hit, std::format("Say hi to {} ({})", display_name, prof.nickname));
      }
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            kHeroAvatarSize,
                            sel.id,
                            mood_for_agent(sel),
                            true,
                            state.pet_bounces[slot],
                            true,
                            sel.status,
                            stage_composited);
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
      const bool inline_actions = content_w >= 420.0F;
      const float act_y = iy + (kStageSize - kActBtnH) * 0.5F;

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

      const float mx = ix + kStageSize + 16.0F;
      const float mw =
          std::max(60.0F, content_w - (kStageSize + 16.0F) - (inline_actions ? (actions_w + 16.0F) : 0.0F));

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
        draw_badge(ctx, mx + name_w + 8.0F, iy + 5.0F, "Lead", th.accent_soft, th.accent, type::meta);
      }

      const std::string_view role = sel.role_title.empty() ? prof.role_title : std::string_view{sel.role_title};
      const std::string subtitle = std::format("{} · {}", role, sv.label);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, mx, iy + 27.0F, 18.0F, subtitle, type::label, th.subtext, FontStyle::medium, mw, true);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, mx, iy + 47.0F, 18.0F, prof.task_focus, type::meta, th.muted, FontStyle::regular, mw, true);

      iy += kStageSize;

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

      iy += 28.0F;

      // 2. Borderless Spaced Configuration Sections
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
          ctx.dl.pill(link_pill, lhov ? th.accent_soft : th.fill(1.0F));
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
        const Color bg = active_m ? th.accent_soft : th.fill(0.95F + 0.70F * chip_hov);
        const Color fg = active_m ? th.accent : lerp_color(th.subtext, th.text, chip_hov);
        ctx.dl.rect(chip_rect, 8.0F, bg);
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
      iy += chips_h + 24.0F;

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
      iy += 30.0F + 24.0F;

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
      iy += kSaveH + 28.0F;

      // 3. Recent threads (borderless rows with soft hover pills)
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

    ctx.dl.set_opacity(prev_detail_op);
    draw_scroll_fade(ctx.dl, right_pane, th.bg, state.scroll.scroll_y, 16.0F);
    ctx.pop_clip();

    state.scroll.set_bounds(iy - detail_start_y + 12.0F, right_pane.h);
    ctx.register_scroll_region(right_pane, &state.scroll);
    draw_scrollbar(ctx, right_pane, state.scroll, kAgentsScrollId);
  }

  draw_vertical_splitter(ctx, split_spec, split_res, true);
}

}  // namespace orangutan::vkui
