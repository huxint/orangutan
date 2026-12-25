#include "view/inspector_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui::inspector_detail {

float draw_members_tab(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       const InspectorViewState& state,
                       const InspectorCallbacks& cbs,
                       float x,
                       float start_y,
                       float content_w) {
  const Theme& th = ctx.theme;
  const Rect clip = ctx.current_clip();
  const float clip_top = clip.y - 12.0F;
  const float clip_bot = clip.bottom() + 12.0F;
  float cy = start_y;

  // 1. Lead Personal Agent
  if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
    draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Personal agent", "", th.muted);
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  constexpr float kLeadRowH = 56.0F;
  const Rect lead_card{x, cy, content_w, kLeadRowH + 8.0F};
  if (lead_card.bottom() >= clip_top && lead_card.y <= clip_bot) {
    const auto lead_it = std::ranges::find(snap.agents, snap.lead_companion, &AgentMemberState::id);
    const AgentMemberState* lead =
        lead_it != snap.agents.end() ? &*lead_it : (!snap.agents.empty() ? &snap.agents.front() : nullptr);

    draw_inspector_card(ctx, lead_card);
    const Rect row{lead_card.x + 6.0F, lead_card.y + 4.0F, std::max(40.0F, lead_card.w - 12.0F), kLeadRowH};
    const bool hov = ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("insp.mem.lead"), hov ? 1.0F : 0.0F, 20.0F);
    const Color row_bg = lerp_color(th.panel, th.hover, hov_t * 0.72F);
    if (hov_t > 0.005F) {
      ctx.dl.rect(row, 8.0F, row_bg);
    }

    const MascotAppearance l_app = lead_appearance(snap);
    const std::string l_name = lead_display_name(snap);
    const AgentOnlineStatus l_status = lead != nullptr ? lead->status : AgentOnlineStatus::online;
    const bool show_dot = (l_status == AgentOnlineStatus::working || l_status == AgentOnlineStatus::waiting);
    draw_avatar_mascot(ctx,
                       row.x + 20.0F,
                       row.center_y(),
                       30.0F,
                       l_app,
                       mood_for_status(l_status),
                       cbs.animate_companions || show_dot,
                       0.0F,
                       show_dot,
                       l_status,
                       row_bg);

    float right_limit = row.x + row.w - 8.0F;
    const std::string model = compact_model_label(lead != nullptr ? lead->assigned_model : snap.model_name);
    const float mw = ctx.atlas.measure_text(model, type::meta, FontStyle::regular);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         right_limit - mw,
                         row.y + 8.0F,
                         18.0F,
                         model,
                         type::meta,
                         th.muted,
                         FontStyle::regular);

    const std::string_view st_lbl = l_status == AgentOnlineStatus::working
                                        ? "Working"
                                        : (l_status == AgentOnlineStatus::waiting ? "Waiting" : "Ready");
    const Color st_col = l_status == AgentOnlineStatus::working
                             ? th.blue
                             : (l_status == AgentOnlineStatus::waiting ? th.amber : th.muted);
    const float sw = ctx.atlas.measure_text(st_lbl, type::meta, FontStyle::medium);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         right_limit - sw,
                         row.y + 29.0F,
                         16.0F,
                         st_lbl,
                         type::meta,
                         st_col,
                         FontStyle::medium);
    right_limit -= std::max(mw, sw) + 8.0F;

    const float tx = row.x + 42.0F;
    const float name_w = draw_text_centered_y(ctx.dl,
                                              ctx.atlas,
                                              tx,
                                              row.y + 8.0F,
                                              18.0F,
                                              l_name,
                                              type::ui,
                                              th.text,
                                              FontStyle::semibold,
                                              std::max(32.0F, right_limit - tx - 40.0F),
                                              true);
    draw_badge(ctx, tx + name_w + 6.0F, row.y + 8.0F, "Lead", th.accent_soft, th.accent, type::meta);
    const std::string_view sub = (lead != nullptr && !lead->role_title.empty()) ? std::string_view{lead->role_title}
                                                                                : std::string_view{"Personal Agent"};
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         tx,
                         row.y + 29.0F,
                         16.0F,
                         sub,
                         type::meta,
                         th.muted,
                         FontStyle::regular,
                         std::max(32.0F, right_limit - tx),
                         true);

    if (cbs.on_open_agents_view) {
      ctx.add_hit(row, cbs.on_open_agents_view, CursorKind::pointer);
    }
  }
  cy += lead_card.h + kSectionGap;

  // 2. Dynamic team specialists spawned in this conversation
  const ParallelRunView* team_run = select_inspected_team_run(snap, state);
  const std::vector<DynamicTeamMember>* members =
      (team_run != nullptr && !team_run->members.empty()) ? &team_run->members : nullptr;

  const std::string team_cnt = members != nullptr ? std::to_string(members->size()) : std::string{};
  if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
    draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Dynamic team", team_cnt, th.muted);
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  if (members == nullptr) {
    constexpr std::string_view kEmptyTeamMsg = "No specialist team active in this chat. Your personal agent creates "
                                               "specialists on demand when parallel work helps.";
    const float text_w = std::max(40.0F, content_w - 24.0F);
    const float text_h = ctx.atlas.measure_wrapped(kEmptyTeamMsg, type::meta, text_w, FontStyle::regular).height;
    const Rect empty_card{x, cy, content_w, std::max(64.0F, std::ceil(text_h) + 24.0F)};
    if (empty_card.bottom() >= clip_top && empty_card.y <= clip_bot) {
      draw_inspector_card(ctx, empty_card);
      draw_wrapped(ctx.dl,
                   ctx.atlas,
                   empty_card.x + 12.0F,
                   empty_card.y + 12.0F,
                   kEmptyTeamMsg,
                   type::meta,
                   th.muted,
                   text_w,
                   FontStyle::regular);
    }
    cy += empty_card.h + 12.0F;
  } else {
    for (std::size_t mi = 0U; mi < members->size(); ++mi) {
      const DynamicTeamMember& m = (*members)[mi];
      const float inner_w = std::max(60.0F, content_w - 24.0F);
      const bool has_instr = !m.instructions.empty();
      const float instr_h =
          has_instr
              ? std::min(ctx.atlas.measure_wrapped(m.instructions, type::meta, inner_w, FontStyle::regular).height,
                         34.0F)
              : 0.0F;
      const bool has_tools = !m.tools.empty();
      const float card_h = 52.0F + (has_instr ? (instr_h + 8.0F) : 0.0F) + (has_tools ? 26.0F : 0.0F) + 8.0F;
      const Rect mcard{x, cy, content_w, card_h};

      if (mcard.bottom() >= clip_top && mcard.y <= clip_bot) {
        draw_inspector_card(ctx, mcard);

        const bool is_live = (m.status == RunStepStatus::running || m.status == RunStepStatus::retrying);
        const bool is_wait = (m.status == RunStepStatus::waiting_approval);
        const CompanionMood mood =
            is_live ? CompanionMood::working : (is_wait ? CompanionMood::guarding : CompanionMood::idle);
        draw_avatar_mascot(ctx,
                           mcard.x + 24.0F,
                           mcard.y + 26.0F,
                           28.0F,
                           m.appearance,
                           mood,
                           cbs.animate_companions && is_live,
                           0.0F,
                           false,
                           AgentOnlineStatus::online,
                           std::nullopt,
                           static_cast<std::uint32_t>(widget_id(m.name)));

        Color badge_bg = th.fill(1.1F);
        Color badge_fg = th.muted;
        std::string_view badge_lbl = "Queued";
        switch (m.status) {
          case RunStepStatus::done:
            badge_bg = th.green_soft;
            badge_fg = th.green;
            badge_lbl = "Done";
            break;
          case RunStepStatus::running:
          case RunStepStatus::retrying:
            badge_bg = th.blue_soft;
            badge_fg = th.blue;
            badge_lbl = "Working";
            break;
          case RunStepStatus::waiting_approval:
            badge_bg = th.amber_soft;
            badge_fg = th.amber;
            badge_lbl = "Waiting";
            break;
          case RunStepStatus::failed:
            badge_bg = th.red_soft;
            badge_fg = th.red;
            badge_lbl = "Failed";
            break;
          case RunStepStatus::pending:
            break;
        }
        const float bw = ctx.atlas.measure_text(badge_lbl, type::meta, FontStyle::medium) + 12.0F;
        draw_badge(ctx, mcard.right() - bw - 10.0F, mcard.y + 10.0F, badge_lbl, badge_bg, badge_fg, type::meta);

        const float tx = mcard.x + 44.0F;
        const float tw = std::max(36.0F, mcard.right() - bw - 16.0F - tx);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             tx,
                             mcard.y + 9.0F,
                             18.0F,
                             m.name,
                             type::ui,
                             th.text,
                             FontStyle::semibold,
                             tw,
                             true);
        const std::string sub = !m.role.empty() ? m.role
                                                : std::format("{} · {}",
                                                              avatar_style_label(m.appearance.shape),
                                                              mascot_behavior_label(m.appearance.behavior));
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             tx,
                             mcard.y + 28.0F,
                             16.0F,
                             sub,
                             type::meta,
                             th.muted,
                             FontStyle::regular,
                             std::max(36.0F, mcard.right() - 12.0F - tx),
                             true);

        float body_y = mcard.y + 52.0F;
        if (has_instr) {
          ctx.push_clip(Rect{mcard.x + 12.0F, body_y, inner_w, instr_h + 2.0F});
          draw_wrapped(ctx.dl,
                       ctx.atlas,
                       mcard.x + 12.0F,
                       body_y,
                       m.instructions,
                       type::meta,
                       th.subtext,
                       inner_w,
                       FontStyle::regular);
          ctx.pop_clip();
          body_y += instr_h + 8.0F;
        }
        if (has_tools) {
          float chip_x = mcard.x + 12.0F;
          const float max_cx = mcard.right() - 12.0F;
          for (const auto& tool : m.tools) {
            const float cw = std::ceil(ctx.atlas.measure_text(tool, type::meta, FontStyle::mono) + 12.0F);
            if (chip_x + cw > max_cx) {
              break;
            }
            const Rect chip{chip_x, body_y, cw, 19.0F};
            ctx.dl.rect(chip, 5.0F, th.surface);
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 chip.x + 6.0F,
                                 chip.y,
                                 chip.h,
                                 tool,
                                 type::meta,
                                 th.subtext,
                                 FontStyle::mono);
            chip_x += cw + 5.0F;
          }
        }
      }

      cy += mcard.h + 8.0F;
    }
    cy += 4.0F;
  }

  if (cbs.on_open_agents_view) {
    const Rect foot{x, cy, content_w, 30.0F};
    if (foot.bottom() >= clip_top && foot.y <= clip_bot) {
      const bool fhov = ctx.is_hovered(foot);
      const float ht = ctx.smooth(widget_id("insp.members.all"), fhov ? 1.0F : 0.0F, 20.0F);
      if (ht > 0.005F) {
        ctx.dl.rect(foot, 8.0F, th.hover.with_alpha(ht * 0.72F));
      }
      constexpr std::string_view kLbl = "Customize personal agent →";
      const float lw = ctx.atlas.measure_text(kLbl, type::label, FontStyle::medium);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           foot.x + (foot.w - lw) * 0.5F,
                           foot.y,
                           foot.h,
                           kLbl,
                           type::label,
                           lerp_color(th.muted, th.accent, ht),
                           FontStyle::medium);
      ctx.add_hit(foot, cbs.on_open_agents_view, CursorKind::pointer);
    }
    cy += 34.0F;
  }

  return cy - start_y;
}

}  // namespace orangutan::vkui::inspector_detail
