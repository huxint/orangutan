#pragma once

#include <cstdint>
#include <optional>
#include <string>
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

/// Timeline entry covering user/agent messages, agenda turns, peer exchanges,
/// routine triggers, and tool execution traces.
struct ChatMessage {
  std::string id{};
  bool is_user{false};
  CompanionId speaker{CompanionId::oran};
  std::string text{};
  bool streaming{false};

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

/// Blocking permission approval request awaiting user confirmation.
struct PendingApprovalView {
  std::string id{};
  std::string action_name{};
  std::string target{};
  std::string reason{};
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

/// Configurable runtime and desktop preferences reflected in Settings.
struct DesktopSettingsView {
  std::string model_name{"orangutan-local-demo"};
  std::string provider_name{"local-demo"};
  ReasoningEffort reasoning_effort{ReasoningEffort::high};
  std::string permission_policy{"ask"};
  double temperature{0.2};
  std::uint64_t context_budget{200000};
  bool auto_compact{true};
  bool sound_notifications{true};
  std::string config_path{};
  std::vector<std::string> available_models{};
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

}  // namespace orangutan::vkui
