#include "view/inspector.hpp"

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

constexpr std::uint64_t kInspectorScrollId = widget_id("inspector.scroll");
constexpr float kTabStripHeight = 32.0F;
constexpr float kSectionHeaderH = 22.0F;
constexpr float kSectionHeaderGap = 6.0F;
constexpr float kSectionGap = 18.0F;
constexpr float kCardRadius = 10.0F;
constexpr float kDiffLineH = 16.0F;

struct InspectorTabSpec {
  InspectorTab canonical_tab;
  std::string_view label;
};

constexpr std::array<InspectorTabSpec, 3> kInspectorTabs{{
    {InspectorTab::coding, "Activity"},
    {InspectorTab::handbook, "Context"},
    {InspectorTab::members, "Members"},
}};

[[nodiscard]] int inspector_tab_index(InspectorTab tab) noexcept {
  switch (tab) {
    case InspectorTab::coding:
    case InspectorTab::computer:
    case InspectorTab::routines:
      return 0;
    case InspectorTab::handbook:
    case InspectorTab::files:
      return 1;
    case InspectorTab::members:
      return 2;
  }
  return 0;
}

[[nodiscard]] std::string format_duration_ms(std::uint32_t ms) {
  if (ms == 0U) {
    return {};
  }
  if (ms < 1000U) {
    return std::format("{}ms", ms);
  }
  return std::format("{:.1f}s", static_cast<double>(ms) / 1000.0);
}

[[nodiscard]] std::string_view path_basename(std::string_view p) noexcept {
  const std::size_t slash = p.find_last_of('/');
  return slash == std::string_view::npos ? p : p.substr(slash + 1U);
}

[[nodiscard]] std::string_view path_dirname(std::string_view p) noexcept {
  const std::size_t slash = p.find_last_of('/');
  return slash == std::string_view::npos ? std::string_view{} : p.substr(0U, slash);
}

[[nodiscard]] std::vector<std::string_view> split_lines_bounded(std::string_view text, std::size_t max_lines = 10U) {
  std::vector<std::string_view> out;
  if (text.empty()) {
    return out;
  }
  std::size_t pos = 0U;
  while (pos <= text.size() && out.size() < max_lines) {
    const std::size_t nl = text.find('\n', pos);
    const std::string_view line = nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
    out.push_back(line);
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }
  return out;
}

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

[[nodiscard]] const PendingApprovalView* active_approval_for_chat(const AgentSnapshot& snap) noexcept {
  for (const auto& a : snap.pending_approvals) {
    if (a.conversation_id.empty() || a.conversation_id == snap.active_conversation_id) {
      return &a;
    }
  }
  if (snap.pending_approval.has_value()) {
    const std::string& cid = snap.pending_approval->conversation_id;
    if (cid.empty() || cid == snap.active_conversation_id) {
      return &*snap.pending_approval;
    }
  }
  return nullptr;
}

[[nodiscard]] bool approval_matches_active(const AgentSnapshot& snap) noexcept {
  return active_approval_for_chat(snap) != nullptr;
}

[[nodiscard]] const ConversationSummary* find_active_conversation(const AgentSnapshot& snap) noexcept {
  for (const auto& c : snap.conversations) {
    if (c.id == snap.active_conversation_id) {
      return &c;
    }
  }
  return nullptr;
}

[[nodiscard]] std::vector<const ParallelRunView*> collect_chat_team_runs(const AgentSnapshot& snap) {
  std::vector<const ParallelRunView*> runs;
  auto push_unique = [&runs](const ParallelRunView* r) {
    if (r == nullptr) {
      return;
    }
    for (const auto* existing : runs) {
      if (!r->id.empty() && existing->id == r->id) {
        return;
      }
    }
    runs.push_back(r);
  };
  if (snap.active_team_run.has_value()) {
    push_unique(&*snap.active_team_run);
  }
  for (const auto& m : std::views::reverse(snap.messages)) {
    if (m.kind == ChatItemKind::parallel_run && m.parallel_run.has_value()) {
      push_unique(&*m.parallel_run);
    }
  }
  return runs;
}

[[nodiscard]] const ParallelRunView* select_inspected_team_run(const AgentSnapshot& snap,
                                                               const InspectorViewState& state) {
  const auto runs = collect_chat_team_runs(snap);
  if (runs.empty()) {
    return nullptr;
  }
  if (!state.selected_team_run_id.empty()) {
    for (const auto* r : runs) {
      if (r->id == state.selected_team_run_id) {
        return r;
      }
    }
  }
  return runs.front();
}

void draw_inspector_card(UiCtx& ctx, Rect r) {
  ctx.dl.rect(r, kCardRadius, ctx.theme.panel, ctx.theme.line_soft, 1.0F);
}

void draw_section_heading(UiCtx& ctx,
                          Rect r,
                          std::string_view title,
                          std::string_view right_meta,
                          Color meta_col,
                          float right_reserve = 0.0F) {
  const Theme& th = ctx.theme;
  ctx.atlas.draw_text_centered_y(ctx.dl, r.x + 2.0F, r.y, r.h, title, type::label, th.subtext, FontStyle::semibold);
  if (!right_meta.empty()) {
    const float mw = ctx.atlas.measure_text(right_meta, type::meta, FontStyle::medium);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   r.x + r.w - right_reserve - mw - 2.0F,
                                   r.y,
                                   r.h,
                                   right_meta,
                                   type::meta,
                                   meta_col,
                                   FontStyle::medium);
  }
}

void draw_diff_or_output_block(UiCtx& ctx, Rect box, std::string_view text, bool is_diff) {
  const Theme& th = ctx.theme;
  ctx.dl.rect(box, 7.0F, th.surface);
  const auto lines = split_lines_bounded(text, 10U);
  float ly = box.y + 6.0F;
  for (const std::string_view line : lines) {
    Color col = th.subtext;
    if (is_diff) {
      if (line.starts_with("+ ") || line.starts_with("+")) {
        ctx.dl.rect(Rect{box.x + 2.0F, ly, box.w - 4.0F, kDiffLineH}, 3.0F, th.green_soft.with_alpha(0.65F));
        col = th.green;
      } else if (line.starts_with("- ") || line.starts_with("-")) {
        ctx.dl.rect(Rect{box.x + 2.0F, ly, box.w - 4.0F, kDiffLineH}, 3.0F, th.red_soft.with_alpha(0.65F));
        col = th.red;
      }
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   box.x + 8.0F,
                                   ly,
                                   kDiffLineH,
                                   line,
                                   11.0F,
                                   col,
                                   FontStyle::mono,
                                   std::max(40.0F, box.w - 16.0F),
                                   true);
    ly += kDiffLineH;
  }
}

[[nodiscard]] float measure_code_block_h(std::string_view text) noexcept {
  const auto lines = split_lines_bounded(text, 10U);
  if (lines.empty()) {
    return 0.0F;
  }
  return 12.0F + static_cast<float>(lines.size()) * kDiffLineH;
}

float draw_inspector_tab_strip(UiCtx& ctx, Rect area, float y, InspectorViewState& state, bool has_approval) {
  constexpr float kInsetX = 12.0F;
  constexpr std::array<std::string_view, 3> kLabels{"Activity", "Context", "Members"};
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

  if (has_approval && active_idx != 0) {
    const float inner_x = track.x + 3.0F;
    const float seg0_w = std::max(1.0F, track.w - 6.0F) / 3.0F;
    const float lbl_w = ctx.atlas.measure_text(kInspectorTabs[0].label, type::label, FontStyle::medium);
    const float dot_x = std::min(inner_x + seg0_w - 6.0F, inner_x + (seg0_w + lbl_w) * 0.5F + 6.5F);
    ctx.dl.circle(dot_x, track.center_y(), 2.6F, ctx.theme.amber);
  }
  return kTabStripHeight;
}

// ---------------------------------------------------------------------------
// Tab 0: Activity (Pending Approval + Team Progress + Conversation Tools)
// ---------------------------------------------------------------------------

float draw_activity_tab(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        InspectorViewState& state,
                        const InspectorCallbacks& cbs,
                        float x,
                        float start_y,
                        float content_w) {
  const Theme& th = ctx.theme;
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
    const std::string appr_cnt = snap.pending_approvals.size() > 1U
                                     ? std::format("1 (+{} queued)", snap.pending_approvals.size() - 1U)
                                     : std::string{"1"};
    draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Needs approval", appr_cnt, th.amber);
    cy += kSectionHeaderH + kSectionHeaderGap;

    const bool has_reason = !appr.reason.empty();
    const bool has_preview = !appr.input_preview.empty();
    const float preview_h = has_preview ? measure_code_block_h(appr.input_preview) : 0.0F;
    const float card_h = (has_reason ? 68.0F : 48.0F) + (has_preview ? (preview_h + 8.0F) : 0.0F) + 38.0F;
    const Rect card{x, cy, content_w, card_h};
    ctx.dl.rect(card, kCardRadius, th.amber_soft, th.amber.with_alpha(th.dark ? 0.28F : 0.22F), 1.0F);

    const MascotAppearance req_app = appr.requester_appearance.value_or(
        appr.requester == snap.lead_companion ? lead_appearance(snap) : MascotAppearance::from_legacy(appr.requester));
    const std::string req_name = !appr.requester_name.empty()
                                     ? appr.requester_name
                                     : (appr.requester == snap.lead_companion
                                            ? lead_display_name(snap)
                                            : std::string{companion_profile(appr.requester).name});
    draw_avatar_mascot(ctx,
                       card.x + 22.0F,
                       card.y + 22.0F,
                       22.0F,
                       req_app,
                       CompanionMood::guarding,
                       cbs.animate_companions);
    const std::string title = std::format("{} · {}", req_name, appr.action_name);
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 card.x + 38.0F,
                                 card.y + 11.0F,
                                 std::max(40.0F, card.w - 48.0F),
                                 title,
                                 type::ui,
                                 th.text,
                                 FontStyle::semibold);
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 card.x + 38.0F,
                                 card.y + 29.0F,
                                 std::max(40.0F, card.w - 48.0F),
                                 appr.target,
                                 type::meta,
                                 th.subtext,
                                 FontStyle::mono);
    float inner_y = card.y + 49.0F;
    if (has_reason) {
      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   card.x + 12.0F,
                                   inner_y,
                                   std::max(40.0F, card.w - 24.0F),
                                   appr.reason,
                                   type::meta,
                                   th.subtext);
      inner_y += 18.0F;
    }
    if (has_preview) {
      const bool looks_diff = appr.input_preview.find("\n+ ") != std::string::npos ||
                              appr.input_preview.find("\n- ") != std::string::npos ||
                              appr.input_preview.starts_with("+ ") || appr.input_preview.starts_with("- ");
      draw_diff_or_output_block(
          ctx, Rect{card.x + 10.0F, inner_y + 2.0F, std::max(40.0F, card.w - 20.0F), preview_h}, appr.input_preview, looks_diff);
    }

    constexpr float kBtnH = 26.0F;
    const float btn_y = card.y + card.h - kBtnH - 10.0F;
    const float btn_w = std::max(56.0F, (card.w - 30.0F) * 0.5F);
    // Crisp neutral surface on amber callout so Deny never muddies against amber_soft.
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
      ctx.atlas.draw_text_centered_y(
          ctx.dl, draw_r.x + (draw_r.w - tw) * 0.5F, draw_r.y, draw_r.h, "Deny", type::label, th.text, FontStyle::medium);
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

    cy += card_h + kSectionGap;
  }

  // 2. Dynamic Agent Team live execution tree (moved here from Chat timeline)
  if (team_run != nullptr) {
    const std::size_t spec_n = !team_run->members.empty() ? team_run->members.size() : team_run->branches.size();
    const std::string cnt = spec_n > 0U ? std::format("{} specialists", spec_n) : std::string{};
    draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Agent team", cnt, th.muted);
    cy += kSectionHeaderH + kSectionHeaderGap;

    // Compact run selector pills when this chat has multiple team runs
    if (chat_runs.size() > 1U) {
      float rx = x;
      for (std::size_t ri = 0U; ri < chat_runs.size() && ri < 4U; ++ri) {
        const ParallelRunView* candidate = chat_runs[ri];
        const bool sel = (candidate == team_run);
        const std::string lbl = candidate->title.empty() ? std::format("Run {}", ri + 1U) : candidate->title;
        const float pw = std::min(120.0F, std::ceil(ctx.atlas.measure_text(lbl, type::meta, FontStyle::medium) + 16.0F));
        if (rx + pw > x + content_w) {
          break;
        }
        const Rect pill{rx, cy, pw, 22.0F};
        ctx.dl.pill(pill, sel ? th.accent_soft : th.panel);
        ctx.atlas.draw_text_centered_y(ctx.dl,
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

    const float tree_h = measure_parallel_run_card(ctx.atlas, *team_run, ui_state, content_w, ctx.motion);
    const float rendered_h = render_parallel_run_card(
        ctx, intents, *team_run, ui_state, Rect{x, cy, content_w, tree_h}, cbs.animate_companions);
    cy += rendered_h + kSectionGap;
  }

  // 3. Tools run in this conversation (click to expand diff / output inline)
  if (!conv_tools.empty()) {
    const std::string cnt = std::to_string(conv_tools.size());
    draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Tool activity", cnt, th.muted);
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
    draw_inspector_card(ctx, card);

    float ry = card.y + 4.0F;
    for (std::size_t i = 0U; i < conv_tools.size(); ++i) {
      const ToolExecutionEntry& entry = *conv_tools[i];
      const float rh = row_heights[i];
      const Rect row{card.x + 6.0F, ry, std::max(40.0F, card.w - 12.0F), rh};
      const Rect hdr{row.x, row.y, row.w, kBaseRowH};
      const std::string_view detail =
          !entry.diff_excerpt.empty() ? std::string_view{entry.diff_excerpt} : std::string_view{entry.output_excerpt};
      const bool expandable = !detail.empty();
      const bool expanded = expandable && state.expanded_tools.contains(entry.id);
      const bool hov = expandable && ctx.is_hovered(hdr);
      const float hov_t = ctx.smooth(widget_id("insp.tool.hov", i), hov ? 1.0F : 0.0F, 20.0F);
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
          ctx.atlas.draw_text_centered_y(ctx.dl,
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
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     hdr.y + 6.0F,
                                     18.0F,
                                     entry.tool_name,
                                     type::label,
                                     th.text,
                                     FontStyle::semibold,
                                     std::max(32.0F, right_x - tx),
                                     true);
      ctx.atlas.draw_text_centered_y(ctx.dl,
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

      ry += rh;
    }
    cy += card.h + kSectionGap;
  }

  return cy - start_y;
}

// ---------------------------------------------------------------------------
// Tab 1: Context (Real Session Telemetry + Recalled Memory + Files Touched)
// ---------------------------------------------------------------------------

float draw_context_tab(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       InspectorViewState& state,
                       const InspectorCallbacks& cbs,
                       float x,
                       float start_y,
                       float content_w) {
  const Theme& th = ctx.theme;
  float cy = start_y;

  // 1. Session & Compaction Telemetry (from real bootstrap::inspect_session + provider_response)
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Session", "", th.muted);
  cy += kSectionHeaderH + kSectionHeaderGap;

  const SessionContextView& sc = snap.active_session_context;
  std::uint64_t ctx_used = sc.last_input_tokens + sc.last_output_tokens + sc.last_cache_read_tokens;
  std::uint64_t ctx_limit = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
  double cache_pct = 0.0;
  if (sc.last_input_tokens + sc.last_cache_read_tokens > 0U) {
    cache_pct = 100.0 * static_cast<double>(sc.last_cache_read_tokens) /
                static_cast<double>(sc.last_input_tokens + sc.last_cache_read_tokens);
  }
  if (ctx_used == 0U) {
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
  }
  const float usage_ratio =
      ctx_limit > 0U ? std::clamp(static_cast<float>(ctx_used) / static_cast<float>(ctx_limit), 0.0F, 1.0F) : 0.0F;
  const std::string model_label =
      compact_model_label(sc.last_model.empty() ? std::string_view{snap.model_name} : std::string_view{sc.last_model});

  constexpr float kSessionCardH = 88.0F;
  const Rect session_card{x, cy, content_w, kSessionCardH};
  draw_inspector_card(ctx, session_card);

  const float sx = session_card.x + 12.0F;
  const float sw = std::max(40.0F, session_card.w - 24.0F);

  float top_right_w = 0.0F;
  if (cache_pct > 0.5) {
    const std::string cache_str = std::format("{:.1f}% cache", cache_pct);
    top_right_w = ctx.atlas.measure_text(cache_str, type::meta, FontStyle::semibold);
    ctx.atlas.draw_text(ctx.dl,
                        sx + sw - top_right_w,
                        session_card.y + 13.0F,
                        cache_str,
                        type::meta,
                        th.green,
                        FontStyle::semibold);
  }
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               sx,
                               session_card.y + 11.0F,
                               std::max(40.0F, sw - top_right_w - 8.0F),
                               model_label,
                               type::ui,
                               th.text,
                               FontStyle::semibold);

  // Hairline context window occupancy bar
  const Rect bar{sx, session_card.y + 36.0F, sw, 4.0F};
  ctx.dl.rect(bar, 2.0F, th.fill(1.15F));
  if (usage_ratio > 0.002F) {
    const Color bar_col = usage_ratio > 0.85F ? th.red : (usage_ratio > 0.65F ? th.amber : th.accent);
    ctx.dl.rect(Rect{bar.x, bar.y, std::max(4.0F, bar.w * usage_ratio), bar.h}, 2.0F, bar_col);
  }

  const std::string tok_str =
      ctx_used > 0U ? std::format("{} / {} tokens", format_tokens_compact(ctx_used), format_tokens_compact(ctx_limit))
                    : std::format("{} budget", format_tokens_compact(ctx_limit));
  const std::string pct_str = std::format("{:.0f}%", usage_ratio * 100.0F);
  const float pct_w = ctx.atlas.measure_text(pct_str, type::meta, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               sx,
                               session_card.y + 46.0F,
                               std::max(40.0F, sw - pct_w - 8.0F),
                               tok_str,
                               type::meta,
                               th.muted);
  ctx.atlas
      .draw_text(ctx.dl, sx + sw - pct_w, session_card.y + 46.0F, pct_str, type::meta, th.subtext, FontStyle::medium);

  std::string footer_meta;
  if (sc.valid && sc.saved_messages > 0) {
    footer_meta = sc.summarized_messages > 0
                      ? std::format("{} saved · {} compacted", sc.saved_messages, sc.summarized_messages)
                      : std::format("{} messages saved", sc.saved_messages);
  } else {
    footer_meta = "New session";
  }
  if (!sc.served_profile.empty()) {
    footer_meta = std::format("{} · {}", footer_meta, sc.served_profile);
  }
  ctx.atlas.draw_text_ellipsis(ctx.dl, sx, session_card.y + 65.0F, sw, footer_meta, type::meta, th.muted);
  cy += kSessionCardH + kSectionGap;

  // 2. Recalled Memory for THIS conversation (from hook::Event::memory_read_after)
  const float mem_reserve = cbs.on_open_memory_view ? 24.0F : 0.0F;
  const std::string mem_cnt = snap.recalled_notes.empty() ? std::string{} : std::to_string(snap.recalled_notes.size());
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Recalled memory", mem_cnt, th.muted, mem_reserve);
  if (cbs.on_open_memory_view) {
    draw_icon_button(ctx,
                     Rect{x + content_w - 20.0F, cy, 20.0F, 20.0F},
                     IconKind::external_link,
                     cbs.on_open_memory_view,
                     "Open Memory in Library",
                     false,
                     11.5F,
                     5.0F,
                     widget_id("insp.mem.open"));
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  if (snap.recalled_notes.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 x + 2.0F,
                                 cy + 2.0F,
                                 content_w - 4.0F,
                                 "No memory notes recalled in this chat yet",
                                 type::label,
                                 th.muted);
    cy += 24.0F + kSectionGap;
  } else {
    constexpr float kNoteRowH = 40.0F;
    const Rect card{x, cy, content_w, 8.0F + static_cast<float>(snap.recalled_notes.size()) * kNoteRowH};
    draw_inspector_card(ctx, card);
    float ry = card.y + 4.0F;
    for (std::size_t i = 0U; i < snap.recalled_notes.size(); ++i) {
      const RecalledMemoryHit& hit = snap.recalled_notes[i];
      const Rect row{card.x + 6.0F, ry, std::max(40.0F, card.w - 12.0F), kNoteRowH};
      const bool hov = ctx.is_hovered(row);
      const float hov_t = ctx.smooth(widget_id("insp.rec.hov", i), hov ? 1.0F : 0.0F, 20.0F);
      if (hov_t > 0.005F) {
        ctx.dl.rect(row, 7.0F, th.hover.with_alpha(hov_t * 0.72F));
      }
      const bool shared = (hit.scope == "shared");
      const std::string_view scope_lbl = shared ? "Shared" : "Personal";
      const float scope_w = ctx.atlas.measure_text(scope_lbl, type::meta, FontStyle::medium);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     row.x + row.w - scope_w - 8.0F,
                                     row.y,
                                     row.h,
                                     scope_lbl,
                                     type::meta,
                                     shared ? th.accent : th.green,
                                     FontStyle::medium);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     row.x + 8.0F,
                                     row.y,
                                     row.h,
                                     hit.title,
                                     type::label,
                                     th.text,
                                     FontStyle::medium,
                                     std::max(32.0F, row.w - scope_w - 22.0F),
                                     true);
      if (cbs.on_open_memory_note && !hit.id.empty()) {
        ctx.add_hit(row, [cb = cbs.on_open_memory_note, id = hit.id]() { cb(id); }, CursorKind::pointer);
      }
      ry += kNoteRowH;
    }
    cy += card.h + kSectionGap;
  }

  // 3. Files touched in THIS conversation (from FileEdit / FileWrite)
  const float file_reserve = cbs.on_open_files_view ? 24.0F : 0.0F;
  const std::string file_cnt = snap.touched_files.empty() ? std::string{} : std::to_string(snap.touched_files.size());
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Files touched", file_cnt, th.muted, file_reserve);
  if (cbs.on_open_files_view) {
    draw_icon_button(ctx,
                     Rect{x + content_w - 20.0F, cy, 20.0F, 20.0F},
                     IconKind::external_link,
                     cbs.on_open_files_view,
                     "Open Workspace in Library",
                     false,
                     11.5F,
                     5.0F,
                     widget_id("insp.files.open"));
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  if (snap.touched_files.empty()) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 x + 2.0F,
                                 cy + 2.0F,
                                 content_w - 4.0F,
                                 "No files modified in this chat yet",
                                 type::label,
                                 th.muted);
    cy += 24.0F;
  } else {
    constexpr float kFileRowH = 44.0F;
    std::vector<float> heights;
    heights.reserve(snap.touched_files.size());
    float total_h = 0.0F;
    for (const auto& f : snap.touched_files) {
      const bool expanded = state.expanded_files.contains(f.rel_path);
      const float extra = (expanded && !f.diff_excerpt.empty()) ? (measure_code_block_h(f.diff_excerpt) + 28.0F) : 0.0F;
      heights.push_back(kFileRowH + extra);
      total_h += kFileRowH + extra;
    }
    const Rect card{x, cy, content_w, total_h + 8.0F};
    draw_inspector_card(ctx, card);

    float ry = card.y + 4.0F;
    for (std::size_t i = 0U; i < snap.touched_files.size(); ++i) {
      const TouchedFileEntry& f = snap.touched_files[i];
      const float rh = heights[i];
      const Rect row{card.x + 6.0F, ry, std::max(40.0F, card.w - 12.0F), rh};
      const Rect hdr{row.x, row.y, row.w, kFileRowH};
      const bool has_diff = !f.diff_excerpt.empty();
      const bool expanded = has_diff && state.expanded_files.contains(f.rel_path);
      const bool hov = ctx.is_hovered(hdr);
      const float hov_t = ctx.smooth(widget_id("insp.file.hov", i), hov ? 1.0F : 0.0F, 20.0F);
      if (hov_t > 0.005F) {
        ctx.dl.rect(hdr, 7.0F, th.hover.with_alpha(hov_t * 0.72F));
      }

      ctx.dl.icon(IconKind::file_code, hdr.x + 12.0F, hdr.y + 15.0F, 12.5F, th.accent);

      const std::string_view badge_lbl = (f.action == "write") ? "write" : "edit";
      const float bw = ctx.atlas.measure_text(badge_lbl, type::meta, FontStyle::medium) + 12.0F;
      float right_x = hdr.x + hdr.w - 6.0F;
      if (has_diff) {
        ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
                    right_x - 5.0F,
                    hdr.y + 15.0F,
                    10.0F,
                    th.muted);
        right_x -= 14.0F;
      }
      draw_badge(ctx,
                 right_x - bw,
                 hdr.y + 6.0F,
                 badge_lbl,
                 f.action == "write" ? th.green_soft : th.accent_soft,
                 f.action == "write" ? th.green : th.accent,
                 type::meta);

      const float tx = hdr.x + 26.0F;
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     hdr.y + 6.0F,
                                     18.0F,
                                     path_basename(f.rel_path),
                                     type::label,
                                     th.text,
                                     FontStyle::semibold,
                                     std::max(32.0F, right_x - bw - 8.0F - tx),
                                     true);
      const std::string_view dir = path_dirname(f.rel_path);
      const std::string sub = dir.empty() ? f.time_label : std::format("{} · {}", dir, f.time_label);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     hdr.y + 24.0F,
                                     16.0F,
                                     sub,
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular,
                                     std::max(32.0F, hdr.w - 32.0F),
                                     true);

      ctx.add_hit(
          hdr,
          [&state, path = f.rel_path, has_diff, open_cb = cbs.on_open_file]() {
            if (has_diff) {
              if (!state.expanded_files.erase(path)) {
                state.expanded_files.insert(path);
              }
            } else if (open_cb) {
              open_cb(path);
            }
          },
          CursorKind::pointer);

      if (expanded) {
        const float bh = measure_code_block_h(f.diff_excerpt);
        const Rect code_box{row.x + 6.0F, hdr.y + kFileRowH + 2.0F, std::max(40.0F, row.w - 12.0F), bh};
        draw_diff_or_output_block(ctx, code_box, f.diff_excerpt, true);
        if (cbs.on_open_file) {
          const Rect link_r{code_box.x, code_box.y + bh + 4.0F, code_box.w, 18.0F};
          const bool lhov = ctx.is_hovered(link_r);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         link_r.x + 2.0F,
                                         link_r.y,
                                         link_r.h,
                                         "Open in Library →",
                                         type::meta,
                                         lhov ? th.accent : th.muted,
                                         FontStyle::medium);
          ctx.add_hit(link_r, [cb = cbs.on_open_file, path = f.rel_path]() { cb(path); }, CursorKind::pointer);
        }
      }
      ry += rh;
    }
    cy += card.h;
  }

  return cy - start_y + 12.0F;
}

// ---------------------------------------------------------------------------
// Tab 2: Members (Lead Personal Agent + Dynamic Team Specialists in THIS chat)
// ---------------------------------------------------------------------------

float draw_members_tab(UiCtx& ctx,
                       IntentQueue& /*intents*/,
                       const AgentSnapshot& snap,
                       const InspectorViewState& state,
                       const InspectorCallbacks& cbs,
                       float x,
                       float start_y,
                       float content_w) {
  const Theme& th = ctx.theme;
  float cy = start_y;

  // 1. Lead Personal Agent
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Personal agent", "", th.muted);
  cy += kSectionHeaderH + kSectionHeaderGap;

  const AgentMemberState* lead = nullptr;
  for (const auto& a : snap.agents) {
    if (a.id == snap.lead_companion) {
      lead = &a;
      break;
    }
  }
  if (lead == nullptr && !snap.agents.empty()) {
    lead = &snap.agents.front();
  }

  constexpr float kLeadRowH = 56.0F;
  const Rect lead_card{x, cy, content_w, kLeadRowH + 8.0F};
  draw_inspector_card(ctx, lead_card);
  {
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
    ctx.atlas.draw_text_centered_y(
        ctx.dl, right_limit - mw, row.y + 8.0F, 18.0F, model, type::meta, th.muted, FontStyle::regular);

    const std::string_view st_lbl = l_status == AgentOnlineStatus::working
                                        ? "Working"
                                        : (l_status == AgentOnlineStatus::waiting ? "Waiting" : "Ready");
    const Color st_col = l_status == AgentOnlineStatus::working
                             ? th.blue
                             : (l_status == AgentOnlineStatus::waiting ? th.amber : th.muted);
    const float sw = ctx.atlas.measure_text(st_lbl, type::meta, FontStyle::medium);
    ctx.atlas.draw_text_centered_y(
        ctx.dl, right_limit - sw, row.y + 29.0F, 16.0F, st_lbl, type::meta, st_col, FontStyle::medium);
    right_limit -= std::max(mw, sw) + 8.0F;

    const float tx = row.x + 42.0F;
    const float name_w = ctx.atlas.draw_text_centered_y(ctx.dl,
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
    ctx.atlas.draw_text_centered_y(ctx.dl,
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

  // 2. Dynamic Team Specialists spawned in this conversation
  const ParallelRunView* team_run = select_inspected_team_run(snap, state);
  const std::vector<DynamicTeamMember>* members =
      (team_run != nullptr && !team_run->members.empty()) ? &team_run->members : nullptr;

  const std::string team_cnt = members != nullptr ? std::to_string(members->size()) : std::string{};
  draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Dynamic team", team_cnt, th.muted);
  cy += kSectionHeaderH + kSectionHeaderGap;

  if (members == nullptr) {
    const Rect empty_card{x, cy, content_w, 64.0F};
    draw_inspector_card(ctx, empty_card);
    ctx.atlas.draw_wrapped(ctx.dl,
                           empty_card.x + 12.0F,
                           empty_card.y + 12.0F,
                           "No specialist team active in this chat. Your personal agent creates specialists on demand when parallel work helps.",
                           type::meta,
                           th.muted,
                           std::max(40.0F, empty_card.w - 24.0F),
                           FontStyle::regular);
    cy += empty_card.h + 12.0F;
  } else {
    for (std::size_t mi = 0U; mi < members->size(); ++mi) {
      const DynamicTeamMember& m = (*members)[mi];
      const float inner_w = std::max(60.0F, content_w - 24.0F);
      const bool has_instr = !m.instructions.empty();
      const float instr_h =
          has_instr ? std::min(ctx.atlas.measure_wrapped(m.instructions, type::meta, inner_w, FontStyle::regular).height, 34.0F)
                    : 0.0F;
      const bool has_tools = !m.tools.empty();
      const float card_h = 52.0F + (has_instr ? (instr_h + 8.0F) : 0.0F) + (has_tools ? 26.0F : 0.0F) + 8.0F;
      const Rect mcard{x, cy, content_w, card_h};
      draw_inspector_card(ctx, mcard);

      const bool is_live = (m.status == RunStepStatus::running || m.status == RunStepStatus::retrying);
      const bool is_wait = (m.status == RunStepStatus::waiting_approval);
      const CompanionMood mood = is_live ? CompanionMood::working
                                         : (is_wait ? CompanionMood::guarding : CompanionMood::idle);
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
      ctx.atlas.draw_text_centered_y(
          ctx.dl, tx, mcard.y + 9.0F, 18.0F, m.name, type::ui, th.text, FontStyle::semibold, tw, true);
      const std::string sub = !m.role.empty()
                                  ? m.role
                                  : std::format("{} · {}",
                                                avatar_style_label(m.appearance.shape),
                                                mascot_behavior_label(m.appearance.behavior));
      ctx.atlas.draw_text_centered_y(ctx.dl,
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
        ctx.atlas.draw_wrapped(
            ctx.dl, mcard.x + 12.0F, body_y, m.instructions, type::meta, th.subtext, inner_w, FontStyle::regular);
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
          ctx.atlas.draw_text_centered_y(
              ctx.dl, chip.x + 6.0F, chip.y, chip.h, tool, type::meta, th.subtext, FontStyle::mono);
          chip_x += cw + 5.0F;
        }
      }

      cy += mcard.h + 8.0F;
    }
    cy += 4.0F;
  }

  if (cbs.on_open_agents_view) {
    const Rect foot{x, cy, content_w, 30.0F};
    const bool fhov = ctx.is_hovered(foot);
    const float ht = ctx.smooth(widget_id("insp.members.all"), fhov ? 1.0F : 0.0F, 20.0F);
    if (ht > 0.005F) {
      ctx.dl.rect(foot, 8.0F, th.hover.with_alpha(ht * 0.72F));
    }
    constexpr std::string_view kLbl = "Customize personal agent →";
    const float lw = ctx.atlas.measure_text(kLbl, type::label, FontStyle::medium);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   foot.x + (foot.w - lw) * 0.5F,
                                   foot.y,
                                   foot.h,
                                   kLbl,
                                   type::label,
                                   lerp_color(th.muted, th.accent, ht),
                                   FontStyle::medium);
    ctx.add_hit(foot, cbs.on_open_agents_view, CursorKind::pointer);
    cy += 34.0F;
  }

  return cy - start_y;
}

}  // namespace

void render_inspector_view(UiCtx& ctx,
                           IntentQueue& intents,
                           const AgentSnapshot& snap,
                           Rect area,
                           InspectorViewState& state,
                           md::MarkdownCache& /*md_cache*/,
                           const InspectorCallbacks& cbs) {
  if (area.w <= 48.0F || area.h <= 80.0F) {
    return;
  }
  const Theme& th = ctx.theme;

  // Crisp 46px Header (aligned with Sidebar & Chat headers) + whisper bottom hairline
  const Rect header{area.x, area.y, area.w, kHeaderBarHeight};
  ctx.dl.line(header.x, std::floor(header.bottom()) - 0.5F, header.right(), std::floor(header.bottom()) - 0.5F, 1.0F, th.line_soft);

  float right_limit = header.right() - cbs.header_right_inset - 10.0F;
  if (cbs.show_close_button) {
    const Rect close_btn{right_limit - 28.0F, header.y + std::round((header.h - 28.0F) * 0.5F), 28.0F, 28.0F};
    draw_icon_button(ctx,
                     close_btn,
                     IconKind::close,
                     cbs.on_close,
                     "Close inspector (Ctrl+I)",
                     false,
                     12.5F,
                     7.0F,
                     widget_id("insp.close"));
    right_limit = close_btn.x - 8.0F;
  }

  const float title_x = header.x + 14.0F;
  const float title_w = ctx.atlas.draw_text_centered_y(ctx.dl,
                                                       title_x,
                                                       header.y,
                                                       header.h,
                                                       "Inspector",
                                                       type::body,
                                                       th.text,
                                                       FontStyle::semibold);
  if (const ConversationSummary* conv = find_active_conversation(snap); conv != nullptr) {
    const float sub_x = title_x + title_w + 8.0F;
    const float sub_w = right_limit - sub_x;
    if (sub_w > 36.0F) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     sub_x,
                                     header.y,
                                     header.h,
                                     conv->title,
                                     type::label,
                                     th.muted,
                                     FontStyle::regular,
                                     sub_w,
                                     true);
    }
  }

  // Segmented tab strip: Activity | Context | Members
  const bool has_approval = approval_matches_active(snap);
  const float tab_h = draw_inspector_tab_strip(ctx, area, header.bottom() + 8.0F, state, has_approval);

  const float body_top = header.bottom() + 8.0F + tab_h + 8.0F;
  const Rect body_rect{area.x, body_top, area.w, std::max(0.0F, area.y + area.h - body_top)};
  if (body_rect.h <= 16.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(body_rect);

  const float tab_enter_t = std::clamp(ctx.spring(widget_id("inspector.tab_enter"), 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float tab_dy = (1.0F - tab_enter_t) * 5.0F;
  const float prev_op = ctx.dl.opacity();
  if (tab_enter_t < 0.995F) {
    ctx.dl.set_opacity(prev_op * (0.55F + 0.45F * tab_enter_t));
  }

  constexpr float kPadX = 12.0F;
  const float content_x = body_rect.x + kPadX;
  const float content_w = std::max(40.0F, body_rect.w - kPadX * 2.0F);
  const float start_y = body_rect.y + 4.0F + tab_dy - state.scroll.scroll_y;

  float content_h = 0.0F;
  const int tab_idx = inspector_tab_index(state.active_tab);
  if (tab_idx == 0) {
    content_h = draw_activity_tab(ctx, intents, snap, state, cbs, content_x, start_y, content_w);
  } else if (tab_idx == 1) {
    content_h = draw_context_tab(ctx, snap, state, cbs, content_x, start_y, content_w);
  } else {
    content_h = draw_members_tab(ctx, intents, snap, state, cbs, content_x, start_y, content_w);
  }

  ctx.dl.set_opacity(prev_op);
  draw_scroll_fade(ctx.dl, body_rect, th.surface, state.scroll.scroll_y, 16.0F);
  ctx.pop_clip();

  state.scroll.set_bounds(content_h + 16.0F, body_rect.h);
  ctx.register_scroll_region(body_rect, &state.scroll);
  draw_scrollbar(ctx, body_rect, state.scroll, kInspectorScrollId);
}

}  // namespace orangutan::vkui
