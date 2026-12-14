#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "theme.hpp"

namespace orangutan::vkui {

/// Sidebar grouping category for a conversation or channel.
enum class ConversationKind : std::uint8_t {
  pinned = 0,
  employee_dm,
  channel,
};

/// Discriminator for rich timeline items inside a chat stream.
enum class ChatItemKind : std::uint8_t {
  message = 0,
  agenda_turn,
  peer_exchange,
  routine_trigger,
  tool_trace,
  parallel_run,
};

/// Live presence state for an agent member in the squad.
enum class AgentOnlineStatus : std::uint8_t {
  online = 0,
  working,
  waiting,
  idle,
};

/// Reasoning effort level configurable globally or per agent.
enum class ReasoningEffort : std::uint8_t {
  low = 0,
  medium,
  high,
  xhigh,
};

/// Lifecycle state for an inspectable coding thread / task.
enum class CodingThreadStatus : std::uint8_t {
  waiting_on_you = 0,
  running,
  settled,
};

/// Icon classification for automated routines and triggers.
enum class RoutineIconKind : std::uint8_t {
  git_branch = 0,
  clock,
  calendar,
  sparkles,
  terminal,
};

/// Time window selector for Token Usage analytics.
enum class UsageRange : std::uint8_t {
  h24 = 0,
  d7,
  d30,
};

/// Metric selector for Token Usage analytics.
enum class UsageMetric : std::uint8_t {
  tokens = 0,
  cost,
};

/// Right-hand inspector tab selection in chat workspaces.
enum class InspectorTab : std::uint8_t {
  coding = 0,
  handbook,
  computer,
  members,
  files,
  routines,
};

/// Reaction chip attached to a chat message.
struct MessageReaction {
  std::string key{};  // e.g. "thumbs_up", "heart", "laugh", "sparkles"
  std::uint32_t count{0};
  bool user_reacted{false};
};

/// Single message inside an expandable agent-to-agent peer exchange.
struct PeerExchangeEntry {
  CompanionId from{CompanionId::oran};
  CompanionId to{CompanionId::scout};
  std::string timestamp_label{};
  std::string text{};
  std::string original_text{};
};

/// Blocking permission approval request awaiting user confirmation.
struct PendingApprovalView {
  std::string id{};
  std::string action_name{};
  std::string target{};
  std::string reason{};
};

/// Execution status for a single step or branch in a parallel run tree.
enum class RunStepStatus : std::uint8_t {
  pending = 0,
  running,
  retrying,
  waiting_approval,
  done,
  failed,
};

/// Semantic icon classification for steps in a parallel run or coding thread trace.
enum class RunStepIcon : std::uint8_t {
  search = 0,
  file,
  terminal,
  sliders,
  retry,
  shield,
  check,
  chart,
};

/// Single timestamped execution step inside a branch or coding thread trace.
struct ParallelRunStep {
  std::string label{};
  RunStepStatus status{RunStepStatus::done};
  RunStepIcon icon{RunStepIcon::search};
  float start_offset_sec{0.0F};
  float done_offset_sec{0.0F};
};

/// One companion's parallel execution branch inside a coordinated run tree.
struct ParallelRunBranch {
  std::string id{};
  CompanionId agent{CompanionId::scout};
  std::string title{};
  RunStepStatus status{RunStepStatus::done};
  float elapsed_sec{0.0F};
  float start_offset_sec{0.0F};
  std::string summary{};
  std::vector<ParallelRunStep> steps{};
  std::optional<PendingApprovalView> inline_approval{};
};

/// Coordinated multi-agent parallel execution tree rendered inline in the chat timeline.
struct ParallelRunView {
  std::string id{};
  std::string title{"Parallel run"};
  std::string query{};
  std::string phase{"done"};  // "planning" | "working" | "waiting" | "writing" | "done"
  float total_elapsed_sec{0.0F};
  std::uint32_t sources_count{0};
  std::uint64_t total_tokens{0};
  std::vector<ParallelRunBranch> branches{};
  std::string answer_lead{};
  std::vector<std::string> answer_points{};
};

/// Timeline entry covering user/agent messages, agenda turns, peer exchanges,
/// routine triggers, tool execution traces, and parallel runs.
struct ChatMessage {
  std::string id{};
  bool is_user{false};
  CompanionId speaker{CompanionId::oran};
  std::string text{};
  bool streaming{false};
  bool stopped{false};

  ChatItemKind kind{ChatItemKind::message};
  std::string timestamp_label{};
  std::string date_group{};
  std::string quoted_sender{};
  std::string quoted_text{};

  std::uint64_t ctx_used_tokens{0};
  std::uint64_t ctx_limit_tokens{0};
  double cache_hit_pct{0.0};
  std::uint32_t latency_ms{0};

  std::uint32_t reply_count{0};
  std::vector<MessageReaction> reactions{};

  CompanionId peer_from{CompanionId::oran};
  CompanionId peer_to{CompanionId::scout};
  std::string time_range{};
  std::vector<PeerExchangeEntry> exchange_entries{};

  std::string tool_name{};
  std::string tool_summary{};
  std::string tool_output{};
  std::uint32_t turns_count{0};
  std::string status{};  // "running" | "done" | "waiting" | "error"
  std::optional<ParallelRunView> parallel_run{};
};

/// Parallel teammate sub-task progress card.
struct SubTaskCard {
  std::string id{};
  CompanionId assignee{CompanionId::oran};
  std::string title{};
  std::string status{};  // "running" | "done" | "waiting"
  std::string detail{};
};

/// Sidebar entry for a pinned room, employee DM, or topic channel.
struct ConversationSummary {
  std::string id{};
  std::string title{};

  ConversationKind kind{ConversationKind::employee_dm};
  std::string subtitle{};
  std::optional<CompanionId> avatar_companion{};
  std::string preview_text{};
  std::string time_label{};
  std::uint32_t unread_count{0};
  std::vector<CompanionId> members{};
  bool pinned{false};
};

/// Long-term SQLite FTS5 memory / handbook note.
struct MemoryNoteView {
  std::string id{};
  std::string scope{};  // "personal" | "shared"
  std::string title{};
  std::string body{};
};

/// Durable SQLite personal reminder entry.
struct ReminderView {
  std::string id{};
  std::string title{};
  std::int64_t due_at_ms{0};
  bool completed{false};
};

/// Per-companion configuration, presence, and aggregate usage metrics.
struct AgentMemberState {
  CompanionId id{CompanionId::oran};
  std::string name{};
  std::string role_title{};
  AgentOnlineStatus status{AgentOnlineStatus::online};
  std::string assigned_model{"claude-sonnet-4-6"};
  ReasoningEffort reasoning_effort{ReasoningEffort::high};
  std::string handbook_excerpt{};
  std::string current_task{};
  std::uint64_t total_tokens{0};
  double total_cost_usd{0.0};
  bool enabled{true};
};

/// Coding thread / pull-request task displayed in the Coding inspector & Tasks board.
struct CodingThreadView {
  std::string id{};
  std::string title{};
  std::string summary{};
  CodingThreadStatus status{CodingThreadStatus::waiting_on_you};
  std::string pr_tag{};
  std::string model_label{};
  std::string time_ago{};
  CompanionId assignee{CompanionId::fern};
  std::string detail_markdown{};
  std::string conversation_id{};
  std::vector<ParallelRunStep> trace_steps{};
  float elapsed_sec{0.0F};
};

/// Automated trigger or recurring routine persisted alongside reminders.
struct RoutineView {
  std::string id{};
  std::string title{};
  std::string trigger_desc{};
  std::string schedule_label{};
  bool enabled{true};
  RoutineIconKind icon_kind{RoutineIconKind::git_branch};
  std::string last_run_label{};
  std::string conversation_id{};
};

/// One agent's contribution inside a single time bucket (solid + hatched coding threads).
struct AgentBucketUsage {
  CompanionId companion_id{CompanionId::oran};
  std::uint8_t color_index{0};
  std::uint64_t tokens{0};
  std::uint64_t hatched_tokens{0};
  double cost_usd{0.0};
  double hatched_cost_usd{0.0};
};

/// Stacked time slot for Token Usage bar charts.
struct UsageBucket {
  std::string label{};
  std::string date_tick{};
  std::vector<AgentBucketUsage> per_agent{};
  std::uint64_t total_tokens{0};
  std::uint64_t total_hatched_tokens{0};
  double total_cost_usd{0.0};
};

/// Per-agent usage summary row sorted by descending usage with shared-scale sparklines.
struct AgentUsageSummary {
  std::string agent_name{};
  CompanionId companion_id{CompanionId::oran};
  std::uint8_t color_index{0};
  std::uint64_t total_tokens{0};
  std::uint64_t hatched_tokens{0};
  double total_cost_usd{0.0};
  double share_pct{0.0};
  std::vector<float> sparkline{};
  std::vector<float> cost_sparkline{};
  std::vector<std::uint64_t> raw_bucket_tokens{};
};

/// Complete chart and per-agent breakdown for one time window (24h, 7d, or 30d).
struct UsageRangeSeries {
  UsageRange range{UsageRange::d7};
  std::vector<UsageBucket> buckets{};
  std::vector<AgentUsageSummary> agents{};
  std::uint64_t grand_total_tokens{0};
  std::uint64_t grand_total_hatched_tokens{0};
  double grand_total_cost_usd{0.0};
  std::uint64_t max_bucket_tokens{0};
  double max_bucket_cost_usd{0.0};
  std::uint64_t max_agent_bucket_tokens{0};
  double max_agent_bucket_cost_usd{0.0};
};

/// Multi-range token usage and cost analytics snapshot.
struct TokenUsageSnapshot {
  UsageRangeSeries range_24h{.range = UsageRange::h24};
  UsageRangeSeries range_7d{.range = UsageRange::d7};
  UsageRangeSeries range_30d{.range = UsageRange::d30};
  std::string last_refreshed_label{};

  [[nodiscard]] const UsageRangeSeries& series(UsageRange range) const noexcept {
    switch (range) {
      case UsageRange::h24:
        return range_24h;
      case UsageRange::d7:
        return range_7d;
      case UsageRange::d30:
        return range_30d;
    }
    return range_7d;
  }
};

/// Safe read-only entry in the bounded workspace directory listing.
struct WorkspaceFileEntry {
  std::string rel_path{};
  std::string name{};
  std::string parent_dir{};
  bool is_dir{false};
  std::uint64_t size_bytes{0};
  std::string extension{};
  std::uint8_t depth{0};
};

/// Recorded tool invocation displayed in the Computer inspector.
struct ToolExecutionEntry {
  std::string id{};
  std::string tool_name{};
  std::string target{};
  std::string status{};  // "running" | "done" | "error" | "denied"
  std::string output_excerpt{};
  std::uint32_t duration_ms{0};
  std::string time_label{};
  CompanionId agent{CompanionId::oran};
};

/// Local runtime, SQLite database paths, and recent tool execution telemetry.
struct ComputerTelemetry {
  std::string workspace_root{};
  std::string state_dir{};
  std::string audit_db_path{};
  std::string sessions_db_path{};
  std::string memory_db_path{};
  std::string personal_db_path{};
  std::string active_provider{};
  std::string connection_mode{};  // "Local Demo" | "Live HTTP"
  std::uint32_t worker_threads{4};
  std::uint64_t total_tool_calls{0};
  std::uint64_t total_turns{0};
  std::vector<ToolExecutionEntry> recent_tools{};
};

/// Provider profile metadata surfaced in Settings → Providers (never holds secret values).
struct ProviderProfileInfo {
  std::string name{};
  std::string provider{};
  std::string protocol{};
  std::string model{};
  std::string base_url{};
  std::string api_key_env{};
  bool api_key_set{false};
  bool prompt_cache_enabled{true};
};

/// Read-only permission rule materialized from host JSON config for Settings → Permissions.
struct PermissionRuleInfo {
  std::string verdict{};  // "allow" | "deny" | "ask"
  std::string tool_pattern{};
  std::string capability{};
  std::string input_pattern{};
};

/// Local SQLite / preference file size row for Settings → Workspace & Storage.
struct StorageFileInfo {
  std::string label{};
  std::string filename{};
  std::string path{};
  std::uint64_t size_bytes{0U};
  bool exists{false};
};

/// Configurable runtime and desktop preferences reflected in Settings.
struct DesktopSettingsView {
  std::string model_name{"orangutan-local-demo"};
  std::string provider_name{"local-demo"};
  ReasoningEffort reasoning_effort{ReasoningEffort::high};
  std::string permission_policy{"ask"};
  std::uint64_t context_budget{200000};
  std::string config_path{};
  std::vector<std::string> available_models{};

  std::vector<std::string> route_chain{};
  std::vector<ProviderProfileInfo> profiles{};
  std::vector<PermissionRuleInfo> permission_rules{};
  std::vector<std::string> extra_read_roots{};
  std::vector<std::string> extra_write_roots{};
  bool memory_recall_enabled{true};
  std::int64_t memory_recall_limit{20};
  std::vector<StorageFileInfo> storage_files{};

  std::uint64_t memory_backup_seq{0U};
  bool memory_backup_in_progress{false};
  bool memory_backup_ok{false};
  std::string memory_backup_status{};
};

/// Immutable point-in-time UI snapshot published by `AgentBridge::snapshot()`.
struct AgentSnapshot {
  bool demo_mode{true};
  std::string model_name{"orangutan-local-demo"};
  std::string workspace_path{};
  std::string state_dir{};
  std::string permission_policy{"ask"};  // "ask" | "allow" | "deny"

  CompanionId lead_companion{CompanionId::oran};
  CompanionMood active_mood{CompanionMood::idle};
  std::string status_line{"准备好了，随时可以开始"};
  bool busy{false};

  std::string active_conversation_id{};
  std::vector<ConversationSummary> conversations{};
  std::vector<ChatMessage> messages{};
  std::vector<SubTaskCard> subtasks{};
  std::vector<MemoryNoteView> notes{};
  std::vector<ReminderView> reminders{};
  std::optional<PendingApprovalView> pending_approval{};

  std::vector<AgentMemberState> agents{};
  std::vector<CodingThreadView> coding_threads{};
  std::vector<RoutineView> routines{};
  TokenUsageSnapshot usage{};
  std::vector<WorkspaceFileEntry> workspace_files{};
  ComputerTelemetry computer{};
  DesktopSettingsView settings{};
  std::string waiting_agent_banner{};
};

/// Builds the showcase 3-branch parallel release-check execution tree synced to `pending_approval`.
[[nodiscard]] inline ParallelRunView
make_showcase_parallel_run(const std::optional<PendingApprovalView>& pending_approval) {
  const bool waiting = pending_approval.has_value();
  return ParallelRunView{
      .id = "pr-release-check",
      .title = "Release check",
      .query = "Verify Vulkan SDF icons, C++26 test suites, and gate RELEASE_CHECKLIST.md write",
      .phase = waiting ? "waiting" : "done",
      .total_elapsed_sec = 11.9F,
      .sources_count = 9U,
      .total_tokens = 17600U,
      .branches =
          {
              ParallelRunBranch{
                  .id = "br-fern",
                  .agent = CompanionId::fern,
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
                  .id = "br-scout",
                  .agent = CompanionId::scout,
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
                  .id = "br-pebble",
                  .agent = CompanionId::pebble,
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
              "Workspace checklist write gated by Pebble",
          },
  };
}

/// Resolves a matching inline approval branch inside `run` and updates its phase.
inline bool resolve_parallel_run_approval(ParallelRunView& run, std::string_view approval_id, bool allow) {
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
inline bool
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

/// Returns true when a demo-mode prompt warrants an inline multi-branch parallel run tree.
[[nodiscard]] inline bool should_emit_demo_parallel_run(std::string_view prompt) noexcept {
  if (prompt.size() < 8U) {
    return false;
  }
  constexpr std::array<std::string_view, 34> kSignals{
      "parallel", "audit",     "verify",   "check",   "build",  "test",        "review", "analyze", "compare",
      "plan",     "implement", "refactor", "release", "deploy", "investigate", "debug",  "search",  "write",
      "update",   "shader",    "vulkan",   "sqlite",  "并行",   "排查",        "审计",   "验证",    "检查",
      "测试",     "编译",      "分析",     "对比",    "方案",   "计划",        "发布",
  };
  const bool has_signal = std::ranges::any_of(kSignals, [prompt](std::string_view kw) { return prompt.contains(kw); });
  if (has_signal) {
    return true;
  }
  const bool multi_clause = prompt.contains(" and ") || prompt.contains("，") || prompt.contains("、") ||
                            prompt.contains("；") || prompt.contains('\n');
  return (multi_clause && prompt.size() >= 24U) || prompt.size() >= 56U;
}

/// Builds a deterministic multi-branch parallel execution tree for complex demo-mode prompts.
[[nodiscard]] inline ParallelRunView
make_demo_parallel_run(std::string_view prompt, CompanionId lead, std::string run_id, bool completed = true) {
  auto clip_utf8 = [](std::string_view s, std::size_t max_bytes) -> std::string {
    if (s.size() <= max_bytes) {
      return std::string{s};
    }
    std::size_t end = max_bytes;
    while (end > 0U && (static_cast<std::uint8_t>(s[end]) & 0xC0U) == 0x80U) {
      --end;
    }
    std::string out{s.substr(0, end)};
    out.append("…");
    return out;
  };

  const bool mentions_write = prompt.contains("write") || prompt.contains("edit") || prompt.contains("implement") ||
                              prompt.contains("refactor") || prompt.contains("写") || prompt.contains("修改") ||
                              prompt.contains("实现") || prompt.contains("重构");
  const bool mentions_memory = prompt.contains("memory") || prompt.contains("handbook") ||
                               prompt.contains("remember") || prompt.contains("记忆") || prompt.contains("总结") ||
                               prompt.contains("整理");
  const bool mentions_guard = prompt.contains("release") || prompt.contains("permission") || prompt.contains("gate") ||
                              prompt.contains("security") || prompt.contains("发布") || prompt.contains("确认") ||
                              prompt.contains("权限");

  const auto step_status = [completed](bool first) noexcept {
    if (completed) {
      return RunStepStatus::done;
    }
    return first ? RunStepStatus::done : RunStepStatus::running;
  };
  const RunStepStatus branch_status = completed ? RunStepStatus::done : RunStepStatus::running;

  std::vector<ParallelRunBranch> branches;
  branches.reserve(3U);

  branches.push_back(ParallelRunBranch{
      .id = "br-scout",
      .agent = CompanionId::scout,
      .title = "Inspect workspace context & references",
      .status = branch_status,
      .elapsed_sec = 2.8F,
      .start_offset_sec = 0.6F,
      .summary = completed ? "Indexed active workspace targets" : "Scanning workspace context…",
      .steps =
          {
              ParallelRunStep{
                  .label = "Scanning relevant workspace files",
                  .status = step_status(true),
                  .icon = RunStepIcon::search,
                  .start_offset_sec = 0.7F,
                  .done_offset_sec = 1.6F,
              },
              ParallelRunStep{
                  .label = "Cross-checking recent contracts",
                  .status = step_status(false),
                  .icon = RunStepIcon::file,
                  .start_offset_sec = 1.6F,
                  .done_offset_sec = 2.5F,
              },
              ParallelRunStep{
                  .label = "Collecting diagnostics & metrics",
                  .status = completed ? RunStepStatus::done : RunStepStatus::pending,
                  .icon = RunStepIcon::chart,
                  .start_offset_sec = 2.5F,
                  .done_offset_sec = 3.4F,
              },
          },
      .inline_approval = std::nullopt,
  });

  branches.push_back(ParallelRunBranch{
      .id = "br-fern",
      .agent = CompanionId::fern,
      .title = mentions_write ? "Draft changes & verify build targets" : "Verify build & test invariants",
      .status = branch_status,
      .elapsed_sec = 3.5F,
      .start_offset_sec = 0.9F,
      .summary = completed ? "Build & unit checks aligned" : "Running verification checks…",
      .steps =
          {
              ParallelRunStep{
                  .label = mentions_write ? "Preparing structured patch plan" : "Checking target dependencies",
                  .status = step_status(true),
                  .icon = RunStepIcon::file,
                  .start_offset_sec = 1.0F,
                  .done_offset_sec = 2.1F,
              },
              ParallelRunStep{
                  .label = "Evaluating C++26 build & test matrix",
                  .status = step_status(false),
                  .icon = RunStepIcon::terminal,
                  .start_offset_sec = 2.1F,
                  .done_offset_sec = 3.3F,
              },
              ParallelRunStep{
                  .label = "Validating zero-warning constraints",
                  .status = completed ? RunStepStatus::done : RunStepStatus::pending,
                  .icon = RunStepIcon::check,
                  .start_offset_sec = 3.3F,
                  .done_offset_sec = 4.4F,
              },
          },
      .inline_approval = std::nullopt,
  });

  if (mentions_guard || mentions_write) {
    branches.push_back(ParallelRunBranch{
        .id = "br-pebble",
        .agent = CompanionId::pebble,
        .title = "Review permission & write boundaries",
        .status = branch_status,
        .elapsed_sec = 2.5F,
        .start_offset_sec = 1.2F,
        .summary = completed ? "Permission boundaries verified" : "Checking guard rules…",
        .steps =
            {
                ParallelRunStep{
                    .label = "Checking workspace write scope",
                    .status = step_status(true),
                    .icon = RunStepIcon::shield,
                    .start_offset_sec = 1.3F,
                    .done_offset_sec = 2.4F,
                },
                ParallelRunStep{
                    .label = "Confirming approval policy compliance",
                    .status = completed ? RunStepStatus::done : RunStepStatus::pending,
                    .icon = RunStepIcon::check,
                    .start_offset_sec = 2.4F,
                    .done_offset_sec = 3.7F,
                },
            },
        .inline_approval = std::nullopt,
    });
  } else if (mentions_memory || lead == CompanionId::moss) {
    branches.push_back(ParallelRunBranch{
        .id = "br-moss",
        .agent = CompanionId::moss,
        .title = "Recall SQLite FTS5 handbook preferences",
        .status = branch_status,
        .elapsed_sec = 2.2F,
        .start_offset_sec = 1.2F,
        .summary = completed ? "Handbook rules applied" : "Querying FTS5 notes…",
        .steps =
            {
                ParallelRunStep{
                    .label = "Searching personal & shared notes",
                    .status = step_status(true),
                    .icon = RunStepIcon::search,
                    .start_offset_sec = 1.3F,
                    .done_offset_sec = 2.3F,
                },
                ParallelRunStep{
                    .label = "Merging durable response preferences",
                    .status = completed ? RunStepStatus::done : RunStepStatus::pending,
                    .icon = RunStepIcon::sliders,
                    .start_offset_sec = 2.3F,
                    .done_offset_sec = 3.4F,
                },
            },
        .inline_approval = std::nullopt,
    });
  }

  std::uint32_t total_steps = 0U;
  for (const auto& br : branches) {
    total_steps += static_cast<std::uint32_t>(br.steps.size());
  }

  std::vector<std::string> points{
      "Workspace context and owning contracts verified",
      mentions_write ? "Patch plan and build checks prepared cleanly" : "Build health and unit invariants confirmed",
  };
  if (branches.size() >= 3U) {
    points.push_back(mentions_guard || mentions_write ? "Write permission boundaries checked by Pebble"
                                                      : "Durable handbook preferences loaded by Moss");
  }

  return ParallelRunView{
      .id = std::move(run_id),
      .title = "Parallel run",
      .query = clip_utf8(prompt, 140U),
      .phase = completed ? "done" : "working",
      .total_elapsed_sec = branches.size() >= 3U ? 6.2F : 5.4F,
      .sources_count = total_steps,
      .total_tokens = 4200U + static_cast<std::uint64_t>(prompt.size()) * 16U,
      .branches = std::move(branches),
      .answer_lead = "Synthesized parallel findings:",
      .answer_points = std::move(points),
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

}  // namespace orangutan::vkui
