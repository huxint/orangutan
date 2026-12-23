#include "model/parallel_run_ops.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <ranges>
#include <utility>

namespace orangutan::vkui {

/// Builds the showcase 3-branch parallel release-check execution tree synced to `pending_approval`.
ParallelRunView
make_showcase_parallel_run(const std::optional<PendingApprovalView>& pending_approval) {
  const bool waiting = pending_approval.has_value();
  const MascotAppearance auditor_app{
      .shape = CompanionId::owl,
      .palette = MascotPalette::sky,
      .accessory = MascotAccessory::glasses,
      .behavior = MascotBehavior::curious,
  };
  const MascotAppearance runner_app{
      .shape = CompanionId::scout,
      .palette = MascotPalette::emerald,
      .accessory = MascotAccessory::visor,
      .behavior = MascotBehavior::energetic,
  };
  const MascotAppearance guard_app{
      .shape = CompanionId::pebble,
      .palette = MascotPalette::coral,
      .accessory = MascotAccessory::halo,
      .behavior = MascotBehavior::alert,
  };
  return ParallelRunView{
      .id = "pr-release-check",
      .title = "Release check",
      .query = "Verify Vulkan SDF icons, C++26 test suites, and gate RELEASE_CHECKLIST.md write",
      .phase = waiting ? "waiting" : "done",
      .stopped = false,
      .total_elapsed_sec = 11.9F,
      .sources_count = 9U,
      .total_tokens = 17600U,
      .members =
          {
              DynamicTeamMember{
                  .name = "shader-auditor",
                  .role = "Vulkan SDF Auditor",
                  .instructions = "Inspect ui.frag analytical SDF primitives, std430 ABI alignment, and optical strokes.",
                  .avatar = auditor_app.shape,
                  .avatar_key = "owl",
                  .appearance = auditor_app,
                  .tools = {"FileRead", "Grep", "ShellExec"},
                  .status = RunStepStatus::done,
                  .current_task = "0 validation errors across 1440×900",
              },
              DynamicTeamMember{
                  .name = "test-runner",
                  .role = "C++26 Suite Runner",
                  .instructions = "Compile orangutan-desktop and verify all unit/integration test targets cleanly.",
                  .avatar = runner_app.shape,
                  .avatar_key = "fox",
                  .appearance = runner_app,
                  .tools = {"ShellExec", "FileRead"},
                  .status = RunStepStatus::done,
                  .current_task = "16/16 suites passed (420 assertions)",
              },
              DynamicTeamMember{
                  .name = "release-guard",
                  .role = "Release Gatekeeper",
                  .instructions = "Diff release checklist changes and gate workspace writes through user approval.",
                  .avatar = guard_app.shape,
                  .avatar_key = "shield",
                  .appearance = guard_app,
                  .tools = {"FileRead", "FileWrite"},
                  .status = waiting ? RunStepStatus::waiting_approval : RunStepStatus::done,
                  .current_task = waiting ? "Awaiting write approval" : "Written RELEASE_CHECKLIST.md",
              },
          },
      .branches =
          {
              ParallelRunBranch{
                  .id = "br-shader-auditor",
                  .agent = auditor_app.shape,
                  .appearance = auditor_app,
                  .member_name = "shader-auditor",
                  .member_role = "Vulkan SDF Auditor",
                  .title = "Audit Vulkan SDF shaders & icons",
                  .status = RunStepStatus::done,
                  .elapsed_sec = 4.7F,
                  .start_offset_sec = 1.4F,
                  .summary = "0 validation errors across 1440×900",
                  .steps =
                      {
                          ParallelRunStep{
                              .label = "Inspecting ui.frag primitives",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::search,
                              .start_offset_sec = 1.5F,
                              .done_offset_sec = 2.7F,
                          },
                          ParallelRunStep{
                              .label = "Checking 112-byte std430 ABI",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::file,
                              .start_offset_sec = 2.7F,
                              .done_offset_sec = 4.1F,
                          },
                          ParallelRunStep{
                              .label = "Verifying 24×24 optical strokes",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::sliders,
                              .start_offset_sec = 4.1F,
                              .done_offset_sec = 6.1F,
                          },
                      },
                  .inline_approval = std::nullopt,
              },
              ParallelRunBranch{
                  .id = "br-test-runner",
                  .agent = runner_app.shape,
                  .appearance = runner_app,
                  .member_name = "test-runner",
                  .member_role = "C++26 Suite Runner",
                  .title = "Run C++26 build & 16 test suites",
                  .status = RunStepStatus::done,
                  .elapsed_sec = 6.0F,
                  .start_offset_sec = 1.7F,
                  .summary = "16/16 suites passed (420 assertions)",
                  .steps =
                      {
                          ParallelRunStep{
                              .label = "Compiling orangutan-desktop (GCC 16)",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::terminal,
                              .start_offset_sec = 1.8F,
                              .done_offset_sec = 3.2F,
                          },
                          ParallelRunStep{
                              .label = "Retried after transient build lock",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::retry,
                              .start_offset_sec = 3.2F,
                              .done_offset_sec = 4.5F,
                          },
                          ParallelRunStep{
                              .label = "Running 16 unit test targets",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::check,
                              .start_offset_sec = 4.5F,
                              .done_offset_sec = 6.4F,
                          },
                          ParallelRunStep{
                              .label = "Checking clang-format & secret logs",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::sliders,
                              .start_offset_sec = 6.4F,
                              .done_offset_sec = 7.7F,
                          },
                      },
                  .inline_approval = std::nullopt,
              },
              ParallelRunBranch{
                  .id = "br-release-guard",
                  .agent = guard_app.shape,
                  .appearance = guard_app,
                  .member_name = "release-guard",
                  .member_role = "Release Gatekeeper",
                  .title = "Gate RELEASE_CHECKLIST.md write",
                  .status = waiting ? RunStepStatus::waiting_approval : RunStepStatus::done,
                  .elapsed_sec = 4.3F,
                  .start_offset_sec = 2.0F,
                  .summary = waiting ? "Awaiting write approval" : "Written RELEASE_CHECKLIST.md",
                  .steps =
                      {
                          ParallelRunStep{
                              .label = "Diffing workspace release checklist",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::file,
                              .start_offset_sec = 2.1F,
                              .done_offset_sec = 3.8F,
                          },
                          ParallelRunStep{
                              .label = "Checking file-write permission rule",
                              .status = RunStepStatus::done,
                              .icon = RunStepIcon::shield,
                              .start_offset_sec = 3.8F,
                              .done_offset_sec = 5.2F,
                          },
                          ParallelRunStep{
                              .label = "Write RELEASE_CHECKLIST.md",
                              .status = waiting ? RunStepStatus::waiting_approval : RunStepStatus::done,
                              .icon = RunStepIcon::shield,
                              .start_offset_sec = 5.2F,
                              .done_offset_sec = 6.3F,
                          },
                      },
                  .inline_approval = pending_approval,
              },
          },
      .answer_lead = "Desktop v2.0 is ready to ship:",
      .answer_points =
          {
              "Pure-Vulkan SDF icons & 5-view IA verified",
              "16/16 C++26 test suites green (0 warnings)",
              "Workspace checklist write gated by release-guard",
          },
  };
}

/// Resolves a matching inline approval branch inside `run` and updates its phase.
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

/// Resolves matching inline approval branches across timeline messages and syncs message status.
bool
resolve_parallel_run_approval(std::vector<ChatMessage>& messages, std::string_view approval_id, bool allow) {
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

/// Projects a live runtime dynamic team board into the desktop `ParallelRunView` tree.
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

  auto find_member_proj = [&](std::string_view name) -> const TeamMemberProjection* {
    for (const auto& m : members) {
      if (m.name == name) {
        return &m;
      }
    }
    return nullptr;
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

  for (std::size_t i = 0U; i < tasks.size(); ++i) {
    const TeamTaskProjection& task = tasks[i];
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

    // Sync matching DynamicTeamMember status & task summary.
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

/// Populates showcase execution trace steps and elapsed duration on a coding thread by PR tag.
void apply_showcase_coding_thread_trace(CodingThreadView& thread) {
  if (thread.pr_tag == "#36") {
    thread.elapsed_sec = 5.4F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Inspecting ui.frag hatch branch & params.xy",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::search,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.4F,
        },
        ParallelRunStep{
            .label = "Compiling SPIR-V & checking 112-byte std430 ABI",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::terminal,
            .start_offset_sec = 1.4F,
            .done_offset_sec = 2.9F,
        },
        ParallelRunStep{
            .label = "Validating Light/Dark stripe AA at 1440×900",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::sliders,
            .start_offset_sec = 2.9F,
            .done_offset_sec = 4.4F,
        },
        ParallelRunStep{
            .label = "Awaiting 2x high-DPI visual sign-off",
            .status = RunStepStatus::waiting_approval,
            .icon = RunStepIcon::check,
            .start_offset_sec = 4.4F,
            .done_offset_sec = 5.4F,
        },
    };
  } else if (thread.pr_tag == "#221") {
    thread.elapsed_sec = 6.8F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Wiring provider_response & tool_after hook sinks",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::file,
            .start_offset_sec = 0.3F,
            .done_offset_sec = 2.1F,
        },
        ParallelRunStep{
            .label = "Migrating desktop_routines WAL table in personal.db",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::terminal,
            .start_offset_sec = 2.1F,
            .done_offset_sec = 4.0F,
        },
        ParallelRunStep{
            .label = "Verifying 99.7% prompt-cache telemetry across turns",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::chart,
            .start_offset_sec = 4.0F,
            .done_offset_sec = 5.6F,
        },
        ParallelRunStep{
            .label = "Waiting FileWrite approval for RELEASE_CHECKLIST.md",
            .status = RunStepStatus::waiting_approval,
            .icon = RunStepIcon::shield,
            .start_offset_sec = 5.6F,
            .done_offset_sec = 6.8F,
        },
    };
  } else if (thread.pr_tag == "#228") {
    thread.elapsed_sec = 4.9F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Scanning unclosed code-fence parser transitions",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::search,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.5F,
        },
        ParallelRunStep{
            .label = "Testing zero-regex GFM table column alignment",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::check,
            .start_offset_sec = 1.5F,
            .done_offset_sec = 2.8F,
        },
        ParallelRunStep{
            .label = "Retried CJK inline-code boundary corpus",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::retry,
            .start_offset_sec = 2.8F,
            .done_offset_sec = 3.7F,
        },
        ParallelRunStep{
            .label = "Running 480-transcript ASan + UBSan fuzz sweep",
            .status = RunStepStatus::running,
            .icon = RunStepIcon::terminal,
            .start_offset_sec = 3.7F,
            .done_offset_sec = 4.9F,
        },
    };
  } else if (thread.pr_tag == "#219") {
    thread.elapsed_sec = 5.1F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Profiling 84-bucket stacked chart instance peak",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::chart,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.6F,
        },
        ParallelRunStep{
            .label = "Implementing power-of-two SSBO growth & fence retire",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::file,
            .start_offset_sec = 1.6F,
            .done_offset_sec = 3.3F,
        },
        ParallelRunStep{
            .label = "Verifying 0 validation hazards on swapchain resize",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::shield,
            .start_offset_sec = 3.3F,
            .done_offset_sec = 4.3F,
        },
        ParallelRunStep{
            .label = "Confirmed 1.4 ms frame time on RTX 3050",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::check,
            .start_offset_sec = 4.3F,
            .done_offset_sec = 5.1F,
        },
    };
  } else if (thread.pr_tag == "#217") {
    thread.elapsed_sec = 4.2F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Resolving Fontconfig CJK fallback families",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::search,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.5F,
        },
        ParallelRunStep{
            .label = "Calibrating cap-height optical centering",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::sliders,
            .start_offset_sec = 1.5F,
            .done_offset_sec = 3.0F,
        },
        ParallelRunStep{
            .label = "Verified all 7 FontStyle atlas slots",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::check,
            .start_offset_sec = 3.0F,
            .done_offset_sec = 4.2F,
        },
    };
  } else if (thread.pr_tag == "#214") {
    thread.elapsed_sec = 4.6F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Implementing UTF-8 codepoint boundary movement",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::file,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.8F,
        },
        ParallelRunStep{
            .label = "Adding 128-step undo ring & IME pre-edit splice",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::sliders,
            .start_offset_sec = 1.8F,
            .done_offset_sec = 3.4F,
        },
        ParallelRunStep{
            .label = "All TextEditor unit tests green",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::check,
            .start_offset_sec = 3.4F,
            .done_offset_sec = 4.6F,
        },
    };
  } else if (thread.pr_tag == "#210") {
    thread.elapsed_sec = 3.9F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Auditing merge-queue vs post-merge CI overlap",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::chart,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.4F,
        },
        ParallelRunStep{
            .label = "Deduplicating lint/build/test matrix triggers",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::terminal,
            .start_offset_sec = 1.4F,
            .done_offset_sec = 2.9F,
        },
        ParallelRunStep{
            .label = "Verified 40% CI duration reduction",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::check,
            .start_offset_sec = 2.9F,
            .done_offset_sec = 3.9F,
        },
    };
  } else if (thread.pr_tag == "#206") {
    thread.elapsed_sec = 3.5F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Tuning BM25 + CJK trigram recall queries",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::search,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.4F,
        },
        ParallelRunStep{
            .label = "Filtering shadow records before context assembly",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::sliders,
            .start_offset_sec = 1.4F,
            .done_offset_sec = 2.6F,
        },
        ParallelRunStep{
            .label = "Confirmed < 4 ms p99 FTS5 recall latency",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::check,
            .start_offset_sec = 2.6F,
            .done_offset_sec = 3.5F,
        },
    };
  } else if (thread.pr_tag == "#201") {
    thread.elapsed_sec = 4.4F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Locating dynamic reminder prefix invalidation",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::search,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.5F,
        },
        ParallelRunStep{
            .label = "Pinning cache breakpoint above tool catalogue",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::file,
            .start_offset_sec = 1.5F,
            .done_offset_sec = 3.1F,
        },
        ParallelRunStep{
            .label = "Measured 99.7% multi-turn cache hit rate",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::chart,
            .start_offset_sec = 3.1F,
            .done_offset_sec = 4.4F,
        },
    };
  } else if (thread.pr_tag == "#198") {
    thread.elapsed_sec = 3.8F;
    thread.trace_steps = {
        ParallelRunStep{
            .label = "Auditing delegated child-agent approval tokens",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::search,
            .start_offset_sec = 0.2F,
            .done_offset_sec = 1.4F,
        },
        ParallelRunStep{
            .label = "Enforcing signed replay window & strict TTL",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::shield,
            .start_offset_sec = 1.4F,
            .done_offset_sec = 2.8F,
        },
        ParallelRunStep{
            .label = "Verified zero permission bypass paths",
            .status = RunStepStatus::done,
            .icon = RunStepIcon::check,
            .start_offset_sec = 2.8F,
            .done_offset_sec = 3.8F,
        },
    };
  }
}

/// Populates showcase execution traces across a list of coding threads.
void apply_showcase_coding_thread_traces(std::vector<CodingThreadView>& threads) {
  for (auto& thread : threads) {
    apply_showcase_coding_thread_trace(thread);
  }
}

}  // namespace orangutan::vkui
