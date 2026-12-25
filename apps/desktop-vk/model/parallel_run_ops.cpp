#include "model/parallel_run_ops.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orangutan::vkui {

bool resolve_parallel_run_approval(ParallelRunView& run, std::string_view approval_id, bool allow) {
  if (approval_id.empty()) {
    return false;
  }
  bool matched = false;
  for (auto& branch : run.branches) {
    if (!branch.inline_approval.has_value() || branch.inline_approval->id != approval_id) {
      continue;
    }
    matched = true;
    const std::string target = branch.inline_approval->target;
    branch.inline_approval.reset();
    branch.status = allow ? RunStepStatus::done : RunStepStatus::failed;
    if (allow) {
      branch.summary = target.empty() ? std::string{"Approval granted"} : ("Written " + target);
    } else {
      branch.summary = "Write denied by user";
    }
    for (auto& step : branch.steps) {
      if (step.status == RunStepStatus::waiting_approval) {
        step.status = allow ? RunStepStatus::done : RunStepStatus::failed;
      }
    }
    for (auto& mem : run.members) {
      if (!branch.member_name.empty() && mem.name == branch.member_name) {
        mem.status = branch.status;
        mem.current_task = branch.summary;
      }
    }
  }
  if (!matched) {
    return false;
  }

  const bool any_waiting = std::ranges::any_of(run.branches, [](const ParallelRunBranch& b) {
    return b.status == RunStepStatus::waiting_approval;
  });
  const bool any_working = std::ranges::any_of(run.branches, [](const ParallelRunBranch& b) {
    return b.status == RunStepStatus::running || b.status == RunStepStatus::retrying;
  });
  if (any_waiting) {
    run.phase = "waiting";
  } else if (any_working) {
    run.phase = "working";
  } else {
    run.phase = "done";
  }
  return true;
}

bool resolve_parallel_run_approval(std::vector<ChatMessage>& messages, std::string_view approval_id, bool allow) {
  bool any_matched = false;
  for (auto& msg : messages) {
    if (msg.kind != ChatItemKind::parallel_run || !msg.parallel_run.has_value()) {
      continue;
    }
    if (resolve_parallel_run_approval(*msg.parallel_run, approval_id, allow)) {
      msg.status = msg.parallel_run->phase;
      any_matched = true;
    }
  }
  return any_matched;
}

ParallelRunView project_team_to_parallel_run(std::string_view team_id,
                                             std::string_view goal,
                                             bool stopped,
                                             std::span<const TeamTaskProjection> tasks,
                                             std::uint32_t tool_count,
                                             std::uint64_t total_tokens,
                                             float elapsed_sec,
                                             std::span<const TeamMemberProjection> members) {
  auto clip_utf8 = [](std::string_view s, std::size_t max_bytes) -> std::string {
    std::string clean;
    clean.reserve(std::min(s.size(), max_bytes));
    for (const char ch : s) {
      if (ch == '\r' || ch == '\n' || ch == '\t') {
        if (!clean.empty() && clean.back() != ' ') {
          clean.push_back(' ');
        }
      } else {
        clean.push_back(ch);
      }
      if (clean.size() >= max_bytes + 4U) {
        break;
      }
    }
    if (clean.size() <= max_bytes) {
      return clean;
    }
    std::size_t end = max_bytes;
    while (end > 0U && (static_cast<std::uint8_t>(clean[end]) & 0xC0U) == 0x80U) {
      --end;
    }
    clean.resize(end);
    clean.append("…");
    return clean;
  };

  auto find_member_proj = [members](std::string_view name) -> const TeamMemberProjection* {
    const auto it = std::ranges::find(members, name, &TeamMemberProjection::name);
    return it != members.end() ? &(*it) : nullptr;
  };

  const float safe_elapsed = std::max(0.1F, elapsed_sec);
  bool any_running = false;
  bool any_waiting = false;
  bool all_done = !tasks.empty();

  std::vector<DynamicTeamMember> projected_members;
  projected_members.reserve(members.size());
  for (const auto& m : members) {
    const MascotAppearance app = appearance_for_dynamic_name(m.name, m.avatar, m.color, m.accessory, m.behavior);
    projected_members.push_back(DynamicTeamMember{
        .name = m.name,
        .role = m.role,
        .instructions = m.instructions,
        .avatar = app.shape,
        .avatar_key = m.avatar.empty() ? std::string{avatar_style_key(app.shape)} : m.avatar,
        .appearance = app,
        .tools = m.tools,
        .status = RunStepStatus::pending,
        .current_task = "Ready for assignment",
    });
  }

  std::vector<ParallelRunBranch> branches;
  branches.reserve(tasks.size());

  for (const TeamTaskProjection& task : tasks) {
    if (task.status == RunStepStatus::running || task.status == RunStepStatus::pending) {
      any_running = true;
      all_done = false;
    } else if (task.status == RunStepStatus::waiting_approval) {
      any_waiting = true;
      all_done = false;
    } else if (task.status == RunStepStatus::failed) {
      all_done = false;
    }

    std::vector<ParallelRunStep> steps;
    if (!task.depends_on.empty()) {
      std::string deps = "Depends on ";
      for (std::size_t di = 0U; di < task.depends_on.size(); ++di) {
        if (di > 0U) {
          deps.append(", ");
        }
        deps.append(task.depends_on[di]);
      }
      steps.push_back(ParallelRunStep{
          .label = std::move(deps),
          .status = task.status == RunStepStatus::pending ? RunStepStatus::pending : RunStepStatus::done,
          .icon = RunStepIcon::sliders,
          .start_offset_sec = 0.0F,
          .done_offset_sec = safe_elapsed * 0.25F,
      });
    }

    std::string step_label = task.status_label.empty() ? std::string{"Executing task"} : task.status_label;
    if (task.attempt > 1U) {
      step_label = std::format("{} (attempt {})", step_label, task.attempt);
    }
    steps.push_back(ParallelRunStep{
        .label = std::move(step_label),
        .status = task.status,
        .icon = task.status == RunStepStatus::done ? RunStepIcon::check : RunStepIcon::terminal,
        .start_offset_sec = safe_elapsed * 0.25F,
        .done_offset_sec = safe_elapsed,
    });

    if (!task.feedback.empty()) {
      steps.push_back(ParallelRunStep{
          .label = clip_utf8(task.feedback, 96U),
          .status = task.status == RunStepStatus::failed ? RunStepStatus::failed : RunStepStatus::waiting_approval,
          .icon = RunStepIcon::shield,
          .start_offset_sec = safe_elapsed * 0.65F,
          .done_offset_sec = safe_elapsed,
      });
    }

    std::string summary;
    if (!task.report.empty()) {
      summary = clip_utf8(task.report, 96U);
    } else if (!task.feedback.empty()) {
      summary = clip_utf8(task.feedback, 96U);
    } else if (!task.status_label.empty()) {
      summary = task.status_label;
    }

    const TeamMemberProjection* mp = find_member_proj(task.member);
    const MascotAppearance app =
        mp != nullptr ? appearance_for_dynamic_name(mp->name, mp->avatar, mp->color, mp->accessory, mp->behavior)
                      : appearance_for_dynamic_name(task.member, avatar_style_key(task.companion));
    const CompanionId av = app.shape;
    const std::string role = mp != nullptr ? mp->role : std::string{};
    const std::string branch_title = task.member.empty() ? task.key : std::format("{} · {}", task.key, task.member);

    auto mem_it = std::ranges::find(projected_members, task.member, &DynamicTeamMember::name);
    if (mem_it == projected_members.end() && !task.member.empty()) {
      projected_members.push_back(DynamicTeamMember{
          .name = task.member,
          .role = role,
          .avatar = av,
          .avatar_key = std::string{avatar_style_key(av)},
          .appearance = app,
          .status = task.status,
          .current_task = summary.empty() ? task.key : summary,
      });
    } else if (mem_it != projected_members.end()) {
      mem_it->status = task.status;
      mem_it->current_task = summary.empty() ? task.key : summary;
    }

    branches.push_back(ParallelRunBranch{
        .id = std::format("tm-{}-{}", team_id, task.key),
        .agent = av,
        .appearance = app,
        .member_name = task.member,
        .member_role = role,
        .title = branch_title,
        .status = task.status,
        .elapsed_sec = safe_elapsed,
        .start_offset_sec = 0.0F,
        .summary = std::move(summary),
        .steps = std::move(steps),
    });
  }

  std::string phase = "done";
  if (!stopped) {
    if (tasks.empty() && !projected_members.empty()) {
      phase = "planning";
    } else if (any_waiting) {
      phase = "waiting";
    } else if (any_running) {
      phase = "working";
    } else if (!all_done) {
      phase = "done";
    }
  }

  std::vector<std::string> answer_points;
  for (const TeamTaskProjection& task : tasks) {
    if (task.status == RunStepStatus::done && !task.report.empty()) {
      answer_points.push_back(std::format("{}: {}", task.key, clip_utf8(task.report, 110U)));
      if (answer_points.size() >= 4U) {
        break;
      }
    }
  }

  return ParallelRunView{
      .id = std::format("team-{}", team_id),
      .title = "Agent team",
      .query = goal.empty() ? std::string{"Team run"} : clip_utf8(goal, 140U),
      .phase = std::move(phase),
      .stopped = stopped,
      .total_elapsed_sec = safe_elapsed,
      .sources_count = tool_count,
      .total_tokens = total_tokens,
      .members = std::move(projected_members),
      .branches = std::move(branches),
      .answer_lead = answer_points.empty() ? std::string{} : std::string{"Accepted team reports:"},
      .answer_points = std::move(answer_points),
  };
}

}  // namespace orangutan::vkui
