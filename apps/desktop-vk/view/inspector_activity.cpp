#include "view/inspector_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"
#include "view/parallel_run.hpp"

namespace orangutan::vkui::inspector_detail {
namespace {

[[nodiscard]] IconKind tool_icon(std::string_view tool_name) noexcept {
  if (tool_name == "ShellExec") {
    return IconKind::terminal;
  }
  if (tool_name == "FileWrite" || tool_name == "FileEdit") {
    return IconKind::file_code;
  }
  if (tool_name == "FileRead" || tool_name == "Glob" || tool_name == "Grep") {
    return IconKind::search;
  }
  if (tool_name.starts_with("Memory")) {
    return IconKind::memory;
  }
  if (tool_name.starts_with("Team") || tool_name == "AgentRun") {
    return IconKind::git_branch;
  }
  return IconKind::sliders;
}

[[nodiscard]] Color tool_accent(const Theme& th, const ToolExecutionEntry& entry) noexcept {
  if (entry.status == "running") {
    return th.blue;
  }
  if (entry.status == "error" || entry.status == "denied") {
    return th.red;
  }
  if (entry.tool_name == "ShellExec" || entry.tool_name.starts_with("Memory")) {
    return th.green;
  }
  return th.subtext;
}

}  // namespace

float draw_activity_tab(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        InspectorViewState& state,
                        const InspectorCallbacks& cbs,
                        float x,
                        float start_y,
                        float content_w) {
  const Theme& th = ctx.theme;
  const Rect clip = ctx.current_clip();
  const float clip_top = clip.y - 12.0F;
  const float clip_bot = clip.bottom() + 12.0F;
  float cy = start_y;

  const PendingApprovalView* active_appr = active_approval_for_chat(snap);
  const bool show_approval = (active_appr != nullptr);
  const auto chat_runs = collect_chat_team_runs(snap);
  const ParallelRunView* team_run = select_inspected_team_run(snap, state);

  std::vector<const ToolExecutionEntry*> conv_tools;
  for (const auto& entry : snap.computer.recent_tools) {
    if (entry.conversation_id.empty() || entry.conversation_id == snap.active_conversation_id) {
      conv_tools.push_back(&entry);
    }
  }

  if (!show_approval && team_run == nullptr && conv_tools.empty()) {
    draw_empty_state(ctx,
                     Rect{x, cy + 24.0F, content_w, 160.0F},
                     IconKind::terminal,
                     "No activity in this chat yet",
                     "Agent team runs, approvals, and tools appear here");
    return 196.0F;
  }

  // 1. Pending approval for this conversation
  if (show_approval) {
    const PendingApprovalView& appr = *active_appr;
    const std::size_t chat_appr_count = count_approvals_for_chat(snap);
    const std::string appr_cnt =
        chat_appr_count > 1U ? std::format("1 (+{} queued)", chat_appr_count - 1U) : std::string{"1"};
    if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
      draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Needs approval", appr_cnt, th.amber);
    }
    cy += kSectionHeaderH + kSectionHeaderGap;

    const bool has_reason = !appr.reason.empty();
    const bool has_preview = !appr.input_preview.empty();
    const float preview_h = has_preview ? measure_code_block_h(appr.input_preview) : 0.0F;
    const float card_h = (has_reason ? 68.0F : 48.0F) + (has_preview ? (preview_h + 8.0F) : 0.0F) + 38.0F;
    const Rect card{x, cy, content_w, card_h};
    if (card.bottom() >= clip_top && card.y <= clip_bot) {
      ctx.dl.rect(card, kCardRadius, th.amber_soft, th.amber.with_alpha(th.dark ? 0.28F : 0.22F), 1.0F);

      const MascotAppearance req_app = appr.requester_appearance.value_or(
          appr.requester == snap.lead_companion ? lead_appearance(snap)
                                                : MascotAppearance::from_legacy(appr.requester));
      const std::string req_name =
          !appr.requester_name.empty()
              ? appr.requester_name
              : (appr.requester == snap.lead_companion ? lead_display_name(snap)
                                                       : std::string{companion_profile(appr.requester).name});
      draw_avatar_mascot(ctx,
                         card.x + 22.0F,
                         card.y + 22.0F,
                         22.0F,
                         req_app,
                         CompanionMood::guarding,
                         cbs.animate_companions);
      const std::string title = std::format("{} · {}", req_name, appr.action_name);
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         card.x + 38.0F,
                         card.y + 11.0F,
                         std::max(40.0F, card.w - 48.0F),
                         title,
                         type::ui,
                         th.text,
                         FontStyle::semibold);
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         card.x + 38.0F,
                         card.y + 29.0F,
                         std::max(40.0F, card.w - 48.0F),
                         appr.target,
                         type::meta,
                         th.subtext,
                         FontStyle::mono);
      float inner_y = card.y + 49.0F;
      if (has_reason) {
        draw_text_ellipsis(ctx.dl,
                           ctx.atlas,
                           card.x + 12.0F,
                           inner_y,
                           std::max(40.0F, card.w - 24.0F),
                           appr.reason,
                           type::meta,
                           th.subtext);
        inner_y += 18.0F;
      }
      if (has_preview) {
        const bool looks_diff = appr.input_preview.contains("\n+ ") || appr.input_preview.contains("\n- ") ||
                                appr.input_preview.starts_with("+ ") || appr.input_preview.starts_with("- ");
        draw_diff_or_output_block(ctx,
                                  Rect{card.x + 10.0F, inner_y + 2.0F, std::max(40.0F, card.w - 20.0F), preview_h},
                                  appr.input_preview,
                                  looks_diff);
      }

      constexpr float kBtnH = 26.0F;
      const float btn_y = card.y + card.h - kBtnH - 10.0F;
      const float btn_w = std::max(56.0F, (card.w - 30.0F) * 0.5F);
      // Neutral surface on amber callout keeps Deny legible against amber_soft.
      {
        const Rect deny_rect{card.x + 12.0F, btn_y, btn_w, kBtnH};
        const bool deny_hov = ctx.is_hovered(deny_rect);
        const bool deny_prs = deny_hov && ctx.mouse_down;
        const std::uint64_t deny_id = widget_id("inspector.appr.deny", widget_id(appr.id));
        const float hov_t = ctx.smooth(hash_mix(deny_id, 1ULL), deny_hov ? 1.0F : 0.0F, 18.0F);
        const float prs_t = ctx.smooth(hash_mix(deny_id, 2ULL), deny_prs ? 1.0F : 0.0F, 28.0F);
        const Rect draw_r = prs_t > 0.01F ? deny_rect.inset(0.5F * prs_t, 0.5F * prs_t) : deny_rect;
        const Color base_bg = th.dark ? th.raised : th.surface;
        const Color bg = lerp_color(base_bg, th.hover, std::clamp(hov_t * 0.85F + prs_t * 0.35F, 0.0F, 1.0F));
        const Color border = th.dark ? th.line : th.line_soft;
        ctx.dl.rect(draw_r, std::min(8.0F, draw_r.h * 0.5F), bg, border, 1.0F);
        const float tw = ctx.atlas.measure_text("Deny", type::label, FontStyle::medium);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             draw_r.x + (draw_r.w - tw) * 0.5F,
                             draw_r.y,
                             draw_r.h,
                             "Deny",
                             type::label,
                             th.text,
                             FontStyle::medium);
        ctx.add_hit(
            deny_rect,
            [&intents, id = appr.id, target = appr.target]() {
              intents.push(ResolveApprovalIntent{.approval_id = id, .approve = false, .target = target});
            },
            CursorKind::pointer);
      }
      draw_button(ctx,
                  Rect{card.x + 18.0F + btn_w, btn_y, btn_w, kBtnH},
                  "Approve",
                  ButtonVariant::primary,
                  [&intents, id = appr.id, target = appr.target]() {
                    intents.push(ResolveApprovalIntent{.approval_id = id, .approve = true, .target = target});
                  });
    }

    cy += card_h + kSectionGap;
  }

  // 2. Dynamic Agent Team execution tree
  if (team_run != nullptr) {
    const std::size_t spec_n = !team_run->members.empty() ? team_run->members.size() : team_run->branches.size();
    const std::string cnt = spec_n > 0U ? std::format("{} specialists", spec_n) : std::string{};
    if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
      draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Agent team", cnt, th.muted);
    }
    cy += kSectionHeaderH + kSectionHeaderGap;

    if (chat_runs.size() > 1U) {
      if (cy + 22.0F >= clip_top && cy <= clip_bot) {
        float rx = x;
        for (std::size_t ri = 0U; ri < chat_runs.size() && ri < 4U; ++ri) {
          const ParallelRunView* candidate = chat_runs[ri];
          const bool sel = (candidate == team_run);
          const std::string lbl = candidate->title.empty() ? std::format("Run {}", ri + 1U) : candidate->title;
          const float pw =
              std::min(120.0F, std::ceil(ctx.atlas.measure_text(lbl, type::meta, FontStyle::medium) + 16.0F));
          if (rx + pw > x + content_w) {
            break;
          }
          const Rect pill{rx, cy, pw, 22.0F};
          ctx.dl.pill(pill, sel ? th.accent_soft : th.panel);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               pill.x + 8.0F,
                               pill.y,
                               pill.h,
                               lbl,
                               type::meta,
                               sel ? th.accent : th.subtext,
                               sel ? FontStyle::semibold : FontStyle::medium,
                               std::max(24.0F, pill.w - 16.0F),
                               true);
          ctx.add_hit(pill, [&state, id = candidate->id]() { state.selected_team_run_id = id; }, CursorKind::pointer);
          rx += pw + 6.0F;
        }
      }
      cy += 28.0F;
    }

    const std::string ui_key = !team_run->id.empty() ? team_run->id : team_run->title;
    ParallelRunUiState& ui_state = state.team_run_ui[ui_key];
    step_parallel_run_ui(ui_state, *team_run, ctx.dt_sec);
    const bool live_phase =
        (team_run->phase == "planning" || team_run->phase == "working" || team_run->phase == "writing");
    if (ui_state.replay_active || live_phase) {
      ctx.request_frame(FrameDemand::active);
    }

    const float rendered_h = render_parallel_run_card(ctx,
                                                      intents,
                                                      *team_run,
                                                      ui_state,
                                                      Rect{x, cy, content_w, 0.0F},
                                                      cbs.animate_companions);
    cy += rendered_h + kSectionGap;
  }

  // 3. Tools run in this conversation
  if (!conv_tools.empty()) {
    const std::string cnt = std::to_string(conv_tools.size());
    if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
      draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Tool activity", cnt, th.muted);
    }
    cy += kSectionHeaderH + kSectionHeaderGap;

    constexpr float kBaseRowH = 44.0F;
    std::vector<float> row_heights;
    row_heights.reserve(conv_tools.size());
    float total_rows_h = 0.0F;
    for (const ToolExecutionEntry* ep : conv_tools) {
      const bool expanded = state.expanded_tools.contains(ep->id);
      const std::string_view detail =
          !ep->diff_excerpt.empty() ? std::string_view{ep->diff_excerpt} : std::string_view{ep->output_excerpt};
      const float extra = (expanded && !detail.empty()) ? (measure_code_block_h(detail) + 10.0F) : 0.0F;
      row_heights.push_back(kBaseRowH + extra);
      total_rows_h += kBaseRowH + extra;
    }

    const Rect card{x, cy, content_w, total_rows_h + 8.0F};
    if (card.bottom() >= clip_top && card.y <= clip_bot) {
      draw_inspector_card(ctx, card);

      float ry = card.y + 4.0F;
      for (std::size_t i = 0U; i < conv_tools.size(); ++i) {
        const float rh = row_heights[i];
        if (ry + rh >= clip_top && ry <= clip_bot) {
          const ToolExecutionEntry& entry = *conv_tools[i];
          const Rect row{card.x + 6.0F, ry, std::max(40.0F, card.w - 12.0F), rh};
          const Rect hdr{row.x, row.y, row.w, kBaseRowH};
          const std::string_view detail = !entry.diff_excerpt.empty() ? std::string_view{entry.diff_excerpt}
                                                                      : std::string_view{entry.output_excerpt};
          const bool expandable = !detail.empty();
          const bool expanded = expandable && state.expanded_tools.contains(entry.id);
          const bool hov = expandable && ctx.is_hovered(hdr);
          const std::uint64_t row_key = !entry.id.empty() ? widget_id(entry.id) : static_cast<std::uint64_t>(i);
          const float hov_t = ctx.smooth(widget_id("insp.tool.hov", row_key), hov ? 1.0F : 0.0F, 20.0F);
          if (hov_t > 0.005F) {
            ctx.dl.rect(hdr, 7.0F, th.hover.with_alpha(hov_t * 0.72F));
          }

          const Color accent = tool_accent(th, entry);
          ctx.dl.icon(tool_icon(entry.tool_name), hdr.x + 12.0F, hdr.y + 15.0F, 12.5F, accent);

          float right_x = hdr.x + hdr.w - 6.0F;
          if (expandable) {
            ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
                        right_x - 5.0F,
                        hdr.y + 15.0F,
                        9.5F,
                        hov ? th.text : th.muted);
            right_x -= 16.0F;
          }

          if (entry.status == "running" || entry.status == "error" || entry.status == "denied") {
            const Color bg = entry.status == "running" ? th.blue_soft : th.red_soft;
            const Color fg = entry.status == "running" ? th.blue : th.red;
            const float bw = ctx.atlas.measure_text(entry.status, type::meta, FontStyle::medium) + 12.0F;
            draw_badge(ctx, right_x - bw, hdr.y + 6.0F, entry.status, bg, fg, type::meta);
            right_x -= bw + 6.0F;
          } else {
            const std::string dur = format_duration_ms(entry.duration_ms);
            if (!dur.empty()) {
              const float dw = ctx.atlas.measure_text(dur, type::meta, FontStyle::regular);
              draw_text_centered_y(ctx.dl,
                                   ctx.atlas,
                                   right_x - dw,
                                   hdr.y + 6.0F,
                                   18.0F,
                                   dur,
                                   type::meta,
                                   th.muted,
                                   FontStyle::regular);
              right_x -= dw + 6.0F;
            }
          }

          const float tx = hdr.x + 26.0F;
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               tx,
                               hdr.y + 6.0F,
                               18.0F,
                               entry.tool_name,
                               type::label,
                               th.text,
                               FontStyle::semibold,
                               std::max(32.0F, right_x - tx),
                               true);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               tx,
                               hdr.y + 24.0F,
                               16.0F,
                               entry.target,
                               type::meta,
                               th.muted,
                               FontStyle::mono,
                               std::max(32.0F, hdr.w - 32.0F),
                               true);

          if (expandable) {
            ctx.add_hit(
                hdr,
                [&state, id = entry.id]() {
                  if (!state.expanded_tools.erase(id)) {
                    state.expanded_tools.insert(id);
                  }
                },
                CursorKind::pointer);
          }

          if (expanded) {
            const float bh = measure_code_block_h(detail);
            const Rect code_box{row.x + 6.0F, hdr.y + kBaseRowH + 2.0F, std::max(40.0F, row.w - 12.0F), bh};
            draw_diff_or_output_block(ctx, code_box, detail, !entry.diff_excerpt.empty());
          }
        }
        ry += rh;
      }
    }
    cy += card.h + kSectionGap;
  }

  return cy - start_y;
}

}  // namespace orangutan::vkui::inspector_detail
