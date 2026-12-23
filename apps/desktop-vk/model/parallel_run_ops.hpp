#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "model/types.hpp"

namespace orangutan::vkui {

/// Builds the showcase 3-branch parallel release-check execution tree synced to `pending_approval`.
[[nodiscard]] ParallelRunView
make_showcase_parallel_run(const std::optional<PendingApprovalView>& pending_approval);

/// Resolves a matching inline approval branch inside `run` and updates its phase.
bool resolve_parallel_run_approval(ParallelRunView& run, std::string_view approval_id, bool allow);

/// Resolves matching inline approval branches across timeline messages and syncs message status.
bool resolve_parallel_run_approval(std::vector<ChatMessage>& messages, std::string_view approval_id, bool allow);

/// Transport-free projection input for one dynamic member from `bootstrap::TeamMemberSnapshot`.
struct TeamMemberProjection {
  std::string name{};
  std::string role{};
  std::string avatar{};
  std::string color{};
  std::string accessory{};
  std::string behavior{};
  std::string instructions{};
  std::vector<std::string> tools{};
};

/// Transport-free projection input for one task from `bootstrap::TeamTaskSnapshot`.
struct TeamTaskProjection {
  std::string key{};
  std::string member{};
  CompanionId companion{CompanionId::scout};
  RunStepStatus status{RunStepStatus::pending};
  std::string status_label{};
  std::string report{};
  std::string feedback{};
  std::vector<std::string> depends_on{};
  std::size_t attempt{1U};
};

/// Projects a live runtime dynamic team board into the desktop `ParallelRunView` tree.
[[nodiscard]] ParallelRunView project_team_to_parallel_run(std::string_view team_id,
                                                           std::string_view goal,
                                                           bool stopped,
                                                           std::span<const TeamTaskProjection> tasks,
                                                           std::uint32_t tool_count = 0U,
                                                           std::uint64_t total_tokens = 0U,
                                                           float elapsed_sec = 0.0F,
                                                           std::span<const TeamMemberProjection> members = {});

/// Populates showcase execution trace steps and elapsed duration on a coding thread by PR tag.
void apply_showcase_coding_thread_trace(CodingThreadView& thread);

/// Populates showcase execution traces across a list of coding threads.
void apply_showcase_coding_thread_traces(std::vector<CodingThreadView>& threads);

}  // namespace orangutan::vkui
