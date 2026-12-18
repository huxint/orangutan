#pragma once

#include <optional>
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

/// Populates showcase execution trace steps and elapsed duration on a coding thread by PR tag.
void apply_showcase_coding_thread_trace(CodingThreadView& thread);

/// Populates showcase execution traces across a list of coding threads.
void apply_showcase_coding_thread_traces(std::vector<CodingThreadView>& threads);

}  // namespace orangutan::vkui
