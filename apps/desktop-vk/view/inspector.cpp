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
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"
#include "view/inspector_internal.hpp"

namespace orangutan::vkui {
namespace {

using namespace inspector_detail;

constexpr std::uint64_t kInspectorScrollId = widget_id("inspector.scroll");
constexpr float kTabStripHeight = 32.0F;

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

[[nodiscard]] const ConversationSummary* find_active_conversation(const AgentSnapshot& snap) noexcept {
  const auto it = std::ranges::find(snap.conversations, snap.active_conversation_id, &ConversationSummary::id);
  return it != snap.conversations.end() ? &*it : nullptr;
}

void prune_inspector_state(InspectorViewState& state, const AgentSnapshot& snap) {
  if (!state.team_run_ui.empty()) {
    const auto runs = collect_chat_team_runs(snap);
    std::erase_if(state.team_run_ui, [&runs](const auto& kv) noexcept {
      return !std::ranges::any_of(runs, [&key = kv.first](const ParallelRunView* r) noexcept {
        return (!r->id.empty() ? r->id : r->title) == key;
      });
    });
  }
  if (!state.expanded_tools.empty()) {
    std::erase_if(state.expanded_tools, [&snap](const std::string& id) noexcept {
      return !std::ranges::any_of(snap.computer.recent_tools,
                                  [&id](const ToolExecutionEntry& e) noexcept { return e.id == id; });
    });
  }
  if (!state.expanded_files.empty()) {
    std::erase_if(state.expanded_files, [&snap](const std::string& path) noexcept {
      return !std::ranges::any_of(snap.touched_files,
                                  [&path](const TouchedFileEntry& f) noexcept { return f.rel_path == path; });
    });
  }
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

}  // namespace

namespace inspector_detail {

std::string format_duration_ms(std::uint32_t ms) {
  if (ms == 0U) {
    return {};
  }
  if (ms < 1000U) {
    return std::format("{}ms", ms);
  }
  return std::format("{:.1f}s", static_cast<double>(ms) / 1000.0);
}

std::string_view path_basename(std::string_view p) noexcept {
  const std::size_t slash = p.find_last_of('/');
  return slash == std::string_view::npos ? p : p.substr(slash + 1U);
}

std::string_view path_dirname(std::string_view p) noexcept {
  const std::size_t slash = p.find_last_of('/');
  return slash == std::string_view::npos ? std::string_view{} : p.substr(0U, slash);
}

std::vector<std::string_view> split_lines_bounded(std::string_view text, std::size_t max_lines) {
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

const PendingApprovalView* active_approval_for_chat(const AgentSnapshot& snap) noexcept {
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

std::size_t count_approvals_for_chat(const AgentSnapshot& snap) noexcept {
  if (!snap.pending_approvals.empty()) {
    return static_cast<std::size_t>(
        std::ranges::count_if(snap.pending_approvals, [&snap](const PendingApprovalView& a) noexcept {
          return a.conversation_id.empty() || a.conversation_id == snap.active_conversation_id;
        }));
  }
  return active_approval_for_chat(snap) != nullptr ? 1U : 0U;
}

std::vector<const ParallelRunView*> collect_chat_team_runs(const AgentSnapshot& snap) {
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

const ParallelRunView* select_inspected_team_run(const AgentSnapshot& snap, const InspectorViewState& state) {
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
                          float right_reserve) {
  const Theme& th = ctx.theme;
  draw_text_centered_y(ctx.dl, ctx.atlas, r.x + 2.0F, r.y, r.h, title, type::label, th.subtext, FontStyle::semibold);
  if (!right_meta.empty()) {
    const float mw = ctx.atlas.measure_text(right_meta, type::meta, FontStyle::medium);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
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
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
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

float measure_code_block_h(std::string_view text) noexcept {
  const auto lines = split_lines_bounded(text, 10U);
  if (lines.empty()) {
    return 0.0F;
  }
  return 12.0F + static_cast<float>(lines.size()) * kDiffLineH;
}

}  // namespace inspector_detail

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

  if (state.last_conversation_id.empty()) {
    state.last_conversation_id = snap.active_conversation_id;
  } else if (state.last_conversation_id != snap.active_conversation_id) {
    state.last_conversation_id = snap.active_conversation_id;
    state.scroll.scroll_to(0.0F, true);
    state.selected_team_run_id.clear();
    state.expanded_tools.clear();
    state.expanded_files.clear();
  }
  prune_inspector_state(state, snap);

  const Theme& th = ctx.theme;

  const Rect header{area.x, area.y, area.w, kHeaderBarHeight};
  ctx.dl.line(header.x,
              std::floor(header.bottom()) - 0.5F,
              header.right(),
              std::floor(header.bottom()) - 0.5F,
              1.0F,
              th.line_soft);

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
  const float title_w = draw_text_centered_y(ctx.dl,
                                             ctx.atlas,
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
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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

  const bool has_approval = (active_approval_for_chat(snap) != nullptr);
  const float tab_h = draw_inspector_tab_strip(ctx, area, header.bottom() + 8.0F, state, has_approval);

  const float body_top = header.bottom() + 8.0F + tab_h + 8.0F;
  const Rect body_rect{area.x, body_top, area.w, std::max(0.0F, area.y + area.h - body_top)};
  if (body_rect.h <= 16.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);
  const float rendered_scroll_y = state.scroll.scroll_y;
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
  const float start_y = body_rect.y + 4.0F + tab_dy - rendered_scroll_y;

  float content_h = 0.0F;
  const int tab_idx = inspector_tab_index(state.active_tab);
  if (tab_idx == 0) {
    content_h = draw_activity_tab(ctx, intents, snap, state, cbs, content_x, start_y, content_w);
  } else if (tab_idx == 1) {
    content_h = draw_context_tab(ctx, snap, state, cbs, content_x, start_y, content_w);
  } else {
    content_h = draw_members_tab(ctx, snap, state, cbs, content_x, start_y, content_w);
  }

  ctx.dl.set_opacity(prev_op);
  draw_scroll_fade(ctx.dl, body_rect, th.inspector, rendered_scroll_y, 16.0F);
  ctx.pop_clip();

  state.scroll.set_bounds(content_h + 16.0F, body_rect.h);
  if (std::abs(state.scroll.scroll_y - rendered_scroll_y) > 0.5F) {
    ctx.request_frame(FrameDemand::active);
  }
  ctx.register_scroll_region(body_rect, &state.scroll);
  draw_scrollbar(ctx, body_rect, state.scroll, kInspectorScrollId);
}

}  // namespace orangutan::vkui
