#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "model/types.hpp"

namespace orangutan::vkui {

/// Builds the showcase 3-branch parallel release-check execution tree synced to `pending_approval`.
[[nodiscard]] inline ParallelRunView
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
                  .instructions =
                      "Inspect ui.frag analytical SDF primitives, std430 ABI alignment, and optical strokes.",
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

/// Populates showcase execution trace steps and elapsed duration on a coding thread by PR tag.
inline void apply_showcase_coding_thread_trace(CodingThreadView& thread) {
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
inline void apply_showcase_coding_thread_traces(std::vector<CodingThreadView>& threads) {
  for (auto& thread : threads) {
    apply_showcase_coding_thread_trace(thread);
  }
}

/// Applies showcase-only tool telemetry and status updates when resolving a seeded approval.
void apply_showcase_approval_resolution(AgentSnapshot& state, std::string_view approval_id, bool approve);

}  // namespace orangutan::vkui
