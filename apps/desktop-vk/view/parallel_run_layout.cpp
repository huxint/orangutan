#include "view/parallel_run.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "text/font_atlas.hpp"
#include "ui/motion.hpp"
#include "view/parallel_run_internal.hpp"

namespace orangutan::vkui {
namespace {

using namespace parallel_run_detail;

[[nodiscard]] float
eval_spring(MotionStore* motion, std::uint64_t id, float target, SpringPreset preset = kSpringCrisp) noexcept {
  return motion != nullptr ? motion->spring(id, target, preset, true) : target;
}

[[nodiscard]] bool default_branch_expanded(RunStepStatus status) noexcept {
  return status == RunStepStatus::running || status == RunStepStatus::retrying ||
         status == RunStepStatus::waiting_approval || status == RunStepStatus::failed;
}

}  // namespace

namespace parallel_run_detail {

std::uint64_t parallel_run_hash(const ParallelRunView& run) noexcept {
  const std::string_view key = !run.id.empty()
                                   ? std::string_view{run.id}
                                   : (!run.title.empty() ? std::string_view{run.title} : std::string_view{run.query});
  return widget_id(key);
}

std::uint64_t
parallel_branch_hash(std::uint64_t run_hash, const ParallelRunBranch& branch, std::size_t source_index) noexcept {
  const std::uint64_t bid = !branch.id.empty() ? widget_id(branch.id) : static_cast<std::uint64_t>(source_index + 1U);
  return hash_mix(run_hash, bid);
}

ReplayTimeline compute_replay_timeline(const ParallelRunView& run) noexcept {
  if (run.branches.empty()) {
    const float total = std::max(run.total_elapsed_sec, 4.0F);
    return ReplayTimeline{
        .first_branch_start = 0.8F,
        .writing_start = total * 0.65F,
        .done_start = total * 0.90F,
        .end_time = total + 0.8F,
    };
  }

  float first_start = run.branches.front().start_offset_sec;
  float last_end = 0.0F;
  for (const auto& br : run.branches) {
    first_start = std::min(first_start, br.start_offset_sec);
    float br_end = br.start_offset_sec + std::max(0.0F, br.elapsed_sec);
    for (const auto& step : br.steps) {
      br_end = std::max(br_end, step.done_offset_sec);
    }
    last_end = std::max(last_end, br_end);
  }
  const float writing_start = std::max(first_start + 1.0F, last_end + 0.9F);
  const float done_start = writing_start + 2.6F;
  const float end_time = std::max(run.total_elapsed_sec, done_start) + 1.1F;
  return ReplayTimeline{
      .first_branch_start = first_start,
      .writing_start = writing_start,
      .done_start = done_start,
      .end_time = end_time,
  };
}

ResolvedRunFrame resolve_run_frame(const ParallelRunView& run, const ParallelRunUiState& ui_state) {
  ResolvedRunFrame out{};
  const bool has_answer = !run.answer_lead.empty() || !run.answer_points.empty();

  if (!ui_state.replay_active) {
    out.phase = (run.stopped && run.phase != "done" && run.phase != "failed" && run.phase != "error")
                    ? std::string{"stopped"}
                    : run.phase;
    out.display_elapsed_sec = run.total_elapsed_sec;
    out.display_tools = run.sources_count;
    out.display_tokens = run.total_tokens;
    out.show_split_line = !run.branches.empty();
    out.show_planning_hint = run.branches.empty() && out.phase == "planning";

    out.branches.reserve(run.branches.size());
    for (std::size_t bi = 0U; bi < run.branches.size(); ++bi) {
      const auto& br = run.branches[bi];
      if (br.status == RunStepStatus::running || br.status == RunStepStatus::retrying) {
        ++out.working_count;
      }
      const bool toggled = ui_state.user_toggled.contains(br.id);
      bool expanded = default_branch_expanded(br.status);
      if (toggled) {
        const auto it = ui_state.branch_expanded.find(br.id);
        expanded = (it != ui_state.branch_expanded.end()) && it->second;
      }

      ResolvedBranch rb{
          .source = &br,
          .source_index = bi,
          .status = br.status,
          .elapsed_sec = std::max(0.0F, br.elapsed_sec),
          .expanded = expanded,
          .just_finished = false,
          .steps = {},
      };
      rb.steps.reserve(br.steps.size());
      for (std::size_t i = 0U; i < br.steps.size(); ++i) {
        const auto& st = br.steps[i];
        const bool attach_approval = br.inline_approval.has_value() &&
                                     (st.status == RunStepStatus::waiting_approval ||
                                      (br.status == RunStepStatus::waiting_approval && i + 1U == br.steps.size()));
        rb.steps.push_back(ResolvedStep{
            .label = st.label,
            .status = st.status,
            .icon = st.icon,
            .approval = attach_approval ? &(*br.inline_approval) : nullptr,
        });
      }
      out.branches.push_back(std::move(rb));
    }

    out.show_answer = has_answer && (out.phase == "writing" || out.phase == "done" || out.phase == "stopped");
    out.answer_writing = (out.phase == "writing");
    out.visible_answer_points = run.answer_points.size();
    return out;
  }

  // Timed execution replay across planning, branch execution, and answer synthesis.
  const ReplayTimeline tl = compute_replay_timeline(run);
  const float t = ui_state.replay_elapsed;
  const float progress = std::clamp(t / std::max(tl.done_start, 0.1F), 0.0F, 1.0F);
  out.display_elapsed_sec = std::min(run.total_elapsed_sec, t);
  out.display_tokens = static_cast<std::uint64_t>(std::round(static_cast<double>(run.total_tokens) * progress));

  if (t < tl.first_branch_start) {
    out.phase = "planning";
    out.show_planning_hint = true;
    return out;
  }

  out.show_split_line = !run.branches.empty();
  std::uint32_t active_or_done_steps = 0U;
  bool any_waiting = false;

  out.branches.reserve(run.branches.size());
  for (std::size_t bi = 0U; bi < run.branches.size(); ++bi) {
    const auto& br = run.branches[bi];
    if (t < br.start_offset_sec) {
      continue;
    }

    const float safe_elapsed = std::max(0.0F, br.elapsed_sec);
    float br_end = br.start_offset_sec + safe_elapsed;
    for (const auto& st : br.steps) {
      br_end = std::max(br_end, st.done_offset_sec);
    }

    std::vector<ResolvedStep> rsteps;
    rsteps.reserve(br.steps.size());
    bool has_running_step = false;
    bool has_retrying_step = false;
    bool has_waiting_step = false;

    for (std::size_t i = 0U; i < br.steps.size(); ++i) {
      const auto& st = br.steps[i];
      if (t < st.start_offset_sec) {
        continue;
      }
      ++active_or_done_steps;

      const bool is_approval_step =
          br.inline_approval.has_value() && (st.status == RunStepStatus::waiting_approval || i + 1U == br.steps.size());
      const bool finished_step = (t >= st.done_offset_sec);

      RunStepStatus eff_status = RunStepStatus::done;
      std::string_view eff_label = st.label;
      const PendingApprovalView* eff_approval = nullptr;

      if (is_approval_step && br.inline_approval.has_value()) {
        eff_status = RunStepStatus::waiting_approval;
        eff_approval = &(*br.inline_approval);
        has_waiting_step = true;
      } else if (!finished_step) {
        if (st.icon == RunStepIcon::retry) {
          eff_status = RunStepStatus::retrying;
          eff_label = "Rate limited, retrying";
          has_retrying_step = true;
        } else {
          eff_status = RunStepStatus::running;
          has_running_step = true;
        }
      } else {
        eff_status = (st.status == RunStepStatus::failed) ? RunStepStatus::failed : RunStepStatus::done;
      }

      rsteps.push_back(ResolvedStep{
          .label = eff_label,
          .status = eff_status,
          .icon = st.icon,
          .approval = eff_approval,
      });
    }

    RunStepStatus br_status = RunStepStatus::done;
    if (has_waiting_step) {
      br_status = RunStepStatus::waiting_approval;
      any_waiting = true;
    } else if (has_retrying_step) {
      br_status = RunStepStatus::retrying;
      ++out.working_count;
    } else if (has_running_step || t < br_end) {
      br_status = RunStepStatus::running;
      ++out.working_count;
    } else {
      br_status = (br.status == RunStepStatus::failed) ? RunStepStatus::failed : RunStepStatus::done;
    }

    const float br_elapsed = std::clamp(t - br.start_offset_sec, 0.0F, safe_elapsed);
    const bool just_finished = (br_status == RunStepStatus::done && t >= br_end && t < br_end + kAutoCollapseDelaySec);

    bool auto_expanded = true;
    if (br_status == RunStepStatus::done && t >= br_end + kAutoCollapseDelaySec) {
      auto_expanded = false;
    }
    const bool toggled = ui_state.user_toggled.contains(br.id);
    bool expanded = auto_expanded;
    if (toggled) {
      const auto it = ui_state.branch_expanded.find(br.id);
      expanded = (it != ui_state.branch_expanded.end()) && it->second;
    }

    out.branches.push_back(ResolvedBranch{
        .source = &br,
        .source_index = bi,
        .status = br_status,
        .elapsed_sec = br_elapsed,
        .expanded = expanded,
        .just_finished = just_finished,
        .steps = std::move(rsteps),
    });
  }

  out.display_tools = std::min(run.sources_count, active_or_done_steps);
  if (t >= tl.done_start) {
    out.display_tools = run.sources_count;
    out.display_tokens = run.total_tokens;
    out.display_elapsed_sec = run.total_elapsed_sec;
  }

  if (t >= tl.done_start) {
    out.phase = (run.phase == "failed" || run.phase == "error") ? run.phase : (run.stopped ? "stopped" : "done");
  } else if (t >= tl.writing_start) {
    out.phase = "writing";
  } else if (out.working_count > 0U) {
    out.phase = "working";
  } else if (any_waiting) {
    out.phase = "waiting";
  } else {
    out.phase = "working";
  }

  if (has_answer && t >= tl.writing_start) {
    out.show_answer = true;
    out.answer_writing = (t < tl.done_start);
    if (!out.answer_writing) {
      out.visible_answer_points = run.answer_points.size();
    } else {
      const float write_u =
          std::clamp((t - tl.writing_start) / std::max(0.2F, tl.done_start - tl.writing_start), 0.0F, 1.0F);
      out.visible_answer_points =
          static_cast<std::size_t>(std::floor(write_u * static_cast<float>(run.answer_points.size() + 1U)));
      out.visible_answer_points = std::min(out.visible_answer_points, run.answer_points.size());
    }
  }
  return out;
}

CardLayout compute_card_layout(FontAtlas& atlas,
                               MotionStore* motion,
                               const ParallelRunView& run,
                               const ParallelRunUiState& ui_state,
                               const ResolvedRunFrame& frame,
                               float width) {
  CardLayout lay{};
  const TreeMetrics tm = tree_metrics_for_width(width);
  lay.run_hash = parallel_run_hash(run);
  lay.canvas_w = std::max(160.0F, width - kInnerInsetX * 2.0F);
  lay.inner_w = std::max(120.0F, lay.canvas_w - tm.canvas_pad_x * 2.0F);

  float y = kCanvasPadTop;

  const float query_w = std::max(60.0F, lay.inner_w - tm.level0_text_off);
  if (!run.query.empty()) {
    lay.query_h = std::max(20.0F, atlas.measure_wrapped(run.query, type::ui, query_w, FontStyle::medium).height);
  } else {
    lay.query_h = 20.0F;
  }
  y += lay.query_h + 6.0F;

  if (frame.show_planning_hint) {
    y += kSplitRowH + 4.0F;
    if (!run.members.empty()) {
      y += 28.0F;
    }
  } else if (frame.show_split_line) {
    lay.split_y = y;
    y += kSplitRowH + 6.0F;
  }

  // Prime unspawned branches back toward 0 during Replay so each branch unfolds smoothly on entry.
  if (ui_state.replay_active && motion != nullptr) {
    for (std::size_t bi = 0U; bi < run.branches.size(); ++bi) {
      if (ui_state.replay_elapsed < run.branches[bi].start_offset_sec) {
        const std::uint64_t bhash = parallel_branch_hash(lay.run_hash, run.branches[bi], bi);
        static_cast<void>(eval_spring(motion, widget_id("prun.branch", bhash), 0.0F, kSpringCrisp));
      }
    }
  }

  const float step_avail_w = std::max(60.0F, lay.inner_w - tm.level2_text_off);
  const float approval_btns_w = kDenyBtnW + kInlineBtnGap + kApproveBtnW + 14.0F;

  lay.branches.reserve(frame.branches.size());
  for (std::size_t bi = 0U; bi < frame.branches.size(); ++bi) {
    const auto& br = frame.branches[bi];
    BranchLayout bl{};
    bl.branch_hash = parallel_branch_hash(lay.run_hash, *br.source, br.source_index);
    bl.header_h =
        (!br.source->member_name.empty() || !br.source->member_role.empty()) ? kBranchHeaderNamedH : kBranchHeaderH;
    bl.y_offset = y;
    y += bl.header_h;

    bl.show_summary = !br.source->summary.empty() && (!ui_state.replay_active || br.status == RunStepStatus::done ||
                                                      br.status == RunStepStatus::failed || !br.expanded);
    bl.collapsed_h = bl.show_summary ? kSummaryRowH : 0.0F;

    if (!br.steps.empty()) {
      bl.step_heights.reserve(br.steps.size());
      bl.step_buttons_wrapped.reserve(br.steps.size());
      for (const auto& st : br.steps) {
        if (st.approval != nullptr) {
          const bool wrap_btns = (step_avail_w < approval_btns_w + 130.0F);
          const float sh = wrap_btns ? 58.0F : kApprovalStepRowH;
          bl.step_heights.push_back(sh);
          bl.step_buttons_wrapped.push_back(wrap_btns);
          bl.expanded_h += sh + 3.0F;
        } else {
          bl.step_heights.push_back(kStepRowH);
          bl.step_buttons_wrapped.push_back(false);
          bl.expanded_h += kStepRowH;
        }
      }
    }

    const float target_expand = br.expanded ? 1.0F : 0.0F;
    bl.expand_t = std::clamp(eval_spring(motion, widget_id("prun.branch", bl.branch_hash), target_expand, kSpringCrisp),
                             0.0F,
                             1.0F);
    bl.body_h = bl.collapsed_h + (bl.expanded_h - bl.collapsed_h) * bl.expand_t;
    y += bl.body_h;

    if (bi + 1U < frame.branches.size()) {
      y += kBranchGap;
    }
    lay.branches.push_back(std::move(bl));
  }

  const bool has_answer_content = !run.answer_lead.empty() || !run.answer_points.empty();
  const float target_answer = (frame.show_answer && has_answer_content) ? 1.0F : 0.0F;
  lay.answer_t =
      std::clamp(eval_spring(motion, widget_id("prun.answer", lay.run_hash), target_answer, kSpringCrisp), 0.0F, 1.0F);

  if (has_answer_content && lay.answer_t > 0.005F) {
    lay.answer_top_y = y;
    lay.answer_y = y + 12.0F;

    float ans_h = 12.0F;  // gap above hairline divider
    ans_h += 12.0F;       // space below hairline divider
    ans_h += 22.0F;       // Answer header row

    if (!run.answer_lead.empty()) {
      ans_h += 6.0F;
      lay.answer_lead_h =
          std::max(19.0F, atlas.measure_wrapped(run.answer_lead, type::ui, lay.inner_w, FontStyle::medium).height);
      ans_h += lay.answer_lead_h;
    }

    const std::size_t pts_target = frame.show_answer ? frame.visible_answer_points : run.answer_points.size();
    if (!run.answer_points.empty()) {
      const float point_w = std::max(60.0F, lay.inner_w - 28.0F);
      lay.answer_point_heights.reserve(run.answer_points.size());
      lay.answer_point_ts.reserve(run.answer_points.size());
      for (std::size_t pi = 0U; pi < run.answer_points.size(); ++pi) {
        const float pt_target = (pi < pts_target) ? 1.0F : 0.0F;
        const float pt_t = std::clamp(
            eval_spring(motion, widget_id("prun.anspt", hash_mix(lay.run_hash, pi)), pt_target, kSpringCrisp),
            0.0F,
            1.0F);
        const float ph =
            std::max(20.0F, atlas.measure_wrapped(run.answer_points[pi], type::ui, point_w, FontStyle::regular).height);
        lay.answer_point_heights.push_back(ph);
        lay.answer_point_ts.push_back(pt_t);
      }

      if (lay.answer_point_ts[0] > 0.005F) {
        ans_h += 8.0F * lay.answer_point_ts[0];
      }
      for (std::size_t pi = 0U; pi < run.answer_points.size(); ++pi) {
        const float pt_t = lay.answer_point_ts[pi];
        if (pt_t <= 0.005F) {
          continue;
        }
        const float gap_after = (pi + 1U < run.answer_points.size() && lay.answer_point_ts[pi + 1U] > 0.005F)
                                    ? (6.0F * lay.answer_point_ts[pi + 1U])
                                    : 0.0F;
        ans_h += lay.answer_point_heights[pi] * pt_t + gap_after;
      }
    }

    lay.answer_full_h = ans_h;
    lay.answer_visible_h = ans_h * lay.answer_t;
    y += lay.answer_visible_h;
  } else if (motion != nullptr && !frame.show_answer && !run.answer_points.empty()) {
    for (std::size_t pi = 0U; pi < run.answer_points.size(); ++pi) {
      static_cast<void>(eval_spring(motion, widget_id("prun.anspt", hash_mix(lay.run_hash, pi)), 0.0F, kSpringCrisp));
    }
  }

  lay.canvas_h = y + kCanvasPadBottom;
  lay.total_h = kTopHeaderH + lay.canvas_h + kBottomStripH;
  return lay;
}

}  // namespace parallel_run_detail

void step_parallel_run_ui(ParallelRunUiState& state, const ParallelRunView& run, float dt_sec) noexcept {
  if (!state.replay_active) {
    return;
  }
  const float dt = std::clamp(dt_sec, 0.0F, 0.1F);
  state.replay_elapsed += dt;
  const ReplayTimeline tl = compute_replay_timeline(run);
  if (state.replay_elapsed >= tl.end_time) {
    state.replay_active = false;
    state.replay_elapsed = 0.0F;
    state.user_toggled.clear();
    state.branch_expanded.clear();
  }
}

void prune_parallel_run_ui_state(ParallelRunUiState& state, const ParallelRunView& run) {
  if (state.branch_expanded.empty() && state.user_toggled.empty()) {
    return;
  }
  auto has_branch = [&run](const std::string& id) noexcept {
    return std::ranges::any_of(run.branches, [&id](const ParallelRunBranch& br) noexcept { return br.id == id; });
  };
  std::erase_if(state.branch_expanded, [&has_branch](const auto& kv) noexcept { return !has_branch(kv.first); });
  std::erase_if(state.user_toggled, [&has_branch](const auto& kv) noexcept { return !has_branch(kv.first); });
}

float measure_parallel_run_card(FontAtlas& atlas,
                                const ParallelRunView& run,
                                const ParallelRunUiState& ui_state,
                                float width,
                                MotionStore* motion) {
  const ResolvedRunFrame frame = resolve_run_frame(run, ui_state);
  const CardLayout lay = compute_card_layout(atlas, motion, run, ui_state, frame, width);
  return lay.total_h;
}

}  // namespace orangutan::vkui
