#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "model/companion.hpp"

namespace orangutan::vkui {

/// Immutable copy-on-write vector wrapper for O(1) snapshot sharing across threads.
/// Always owns a non-null shared vector (backed by a shared empty instance when empty or moved-from).
template <typename T>
class SharedVec {
public:
  using value_type = T;
  using size_type = std::size_t;
  using difference_type = std::ptrdiff_t;
  using const_reference = const T&;
  using reference = const_reference;
  using const_iterator = typename std::vector<T>::const_iterator;
  using iterator = const_iterator;

  SharedVec() : ptr_{empty_ptr()} {}
  SharedVec(const SharedVec&) = default;
  SharedVec& operator=(const SharedVec&) = default;
  SharedVec(SharedVec&& other) noexcept : ptr_{std::exchange(other.ptr_, empty_ptr())} {}
  SharedVec& operator=(SharedVec&& other) noexcept {
    if (this != &other) {
      ptr_ = std::exchange(other.ptr_, empty_ptr());
    }
    return *this;
  }
  ~SharedVec() = default;

  explicit SharedVec(std::shared_ptr<const std::vector<T>> ptr) : ptr_{ptr ? std::move(ptr) : empty_ptr()} {}

  [[nodiscard]] static SharedVec from(std::vector<T> vec) {
    if (vec.empty()) {
      return SharedVec{};
    }
    return SharedVec{std::make_shared<const std::vector<T>>(std::move(vec))};
  }

  [[nodiscard]] size_type size() const noexcept {
    return ptr_->size();
  }
  [[nodiscard]] bool empty() const noexcept {
    return ptr_->empty();
  }
  [[nodiscard]] const_iterator begin() const noexcept {
    return ptr_->begin();
  }
  [[nodiscard]] const_iterator end() const noexcept {
    return ptr_->end();
  }
  [[nodiscard]] const_iterator cbegin() const noexcept {
    return ptr_->cbegin();
  }
  [[nodiscard]] const_iterator cend() const noexcept {
    return ptr_->cend();
  }
  [[nodiscard]] const T& front() const noexcept {
    return ptr_->front();
  }
  [[nodiscard]] const T& back() const noexcept {
    return ptr_->back();
  }
  [[nodiscard]] const T& operator[](size_type index) const noexcept {
    return (*ptr_)[index];
  }
  [[nodiscard]] const T& at(size_type index) const {
    return ptr_->at(index);
  }
  [[nodiscard]] const T* data() const noexcept {
    return ptr_->data();
  }
  [[nodiscard]] std::span<const T> span() const noexcept {
    return std::span<const T>{*ptr_};
  }
  [[nodiscard]] const std::vector<T>& vec() const noexcept {
    return *ptr_;
  }
  [[nodiscard]] std::vector<T> copy_vec() const {
    return *ptr_;
  }

  [[nodiscard]] bool operator==(const SharedVec& other) const
    requires std::equality_comparable<T>
  {
    return ptr_ == other.ptr_ || *ptr_ == *other.ptr_;
  }

private:
  [[nodiscard]] static const std::shared_ptr<const std::vector<T>>& empty_ptr() {
    static const auto kEmpty = std::make_shared<const std::vector<T>>();
    return kEmpty;
  }

  std::shared_ptr<const std::vector<T>> ptr_;
};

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
  peer_message,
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

/// Blocking permission approval request awaiting user confirmation.
struct PendingApprovalView {
  std::string id{};
  std::string action_name{};
  std::string target{};
  std::string reason{};
  std::string input_preview{};               ///< Redacted command, diff, or JSON arguments for user review.
  CompanionId requester{CompanionId::oran};  ///< Visual avatar of the agent whose tool call raised the approval.
  std::string requester_name{};              ///< Dynamic specialist name (or lead name if empty).
  std::optional<MascotAppearance> requester_appearance{};  ///< Combinatorial avatar for the requester.
  std::string conversation_id{};                           ///< Conversation awaiting this approval.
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

/// Specialist dynamically created by the lead agent for an on-demand Agent Team.
struct DynamicTeamMember {
  std::string name{};                      ///< Lead-chosen specialist name (e.g. "shader-auditor").
  std::string role{};                      ///< Optional lead-chosen short display role.
  std::string instructions{};              ///< Remit and constraints given by the lead agent.
  CompanionId avatar{CompanionId::scout};  ///< Lead-chosen procedural vector silhouette.
  std::string avatar_key{};  ///< Semantic avatar key ("fox"|"cloud"|"droplet"|"shield"|"spark"|"owl"|"star"|"sprout").
  MascotAppearance appearance{
      MascotAppearance::from_legacy(CompanionId::scout)};  ///< Full combinatorial avatar & behavior.
  std::vector<std::string> tools{};                        ///< Explicit subset of tools granted to this specialist.
  RunStepStatus status{RunStepStatus::pending};
  std::string current_task{};
  std::string conversation_id{};
  std::string conversation_title{};
};

/// Single timestamped execution step inside a branch or coding thread trace.
struct ParallelRunStep {
  std::string label{};
  RunStepStatus status{RunStepStatus::done};
  RunStepIcon icon{RunStepIcon::search};
  float start_offset_sec{0.0F};
  float done_offset_sec{0.0F};
};

/// One dynamic specialist's execution branch inside an Agent Team run tree.
struct ParallelRunBranch {
  std::string id{};
  CompanionId agent{CompanionId::scout};
  MascotAppearance appearance{MascotAppearance::from_legacy(CompanionId::scout)};
  std::string member_name{};  ///< Lead-chosen dynamic specialist name.
  std::string member_role{};  ///< Optional short display role.
  std::string title{};
  RunStepStatus status{RunStepStatus::done};
  float elapsed_sec{0.0F};
  float start_offset_sec{0.0F};
  std::string summary{};
  std::vector<ParallelRunStep> steps{};
  std::optional<PendingApprovalView> inline_approval{};
};

/// Coordinated dynamic Agent Team execution tree rendered in the Right Inspector.
struct ParallelRunView {
  std::string id{};
  std::string title{"Agent team"};
  std::string query{};
  std::string phase{"done"};  // "planning" | "working" | "waiting" | "writing" | "done"
  bool stopped{false};
  float total_elapsed_sec{0.0F};
  std::uint32_t sources_count{0};
  std::uint64_t total_tokens{0};
  std::vector<DynamicTeamMember> members{};
  std::vector<ParallelRunBranch> branches{};
  std::string answer_lead{};
  std::vector<std::string> answer_points{};
};

/// Timeline entry covering user/agent messages, agenda turns, direct peer
/// message calls (A -> B), routine triggers, tool traces, and parallel runs.
struct ChatMessage {
  std::string id{};
  bool is_user{false};
  CompanionId speaker{CompanionId::oran};
  std::string text{};
  bool streaming{false};
  bool stopped{false};

  ChatItemKind kind{ChatItemKind::message};
  std::int64_t created_at_ms{0};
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

  std::string tool_name{};
  std::string tool_summary{};
  std::string tool_output{};
  std::string diff_excerpt{};
  std::uint32_t turns_count{0};
  std::string status{};  // "running" | "done" | "waiting" | "error"
  std::optional<ParallelRunView> parallel_run{};
  std::vector<std::string> attachments{};
};

/// Sidebar entry for a pinned room, employee DM, or topic channel.
struct ConversationSummary {
  std::string id{};
  std::string session_id{};
  std::string title{};

  ConversationKind kind{ConversationKind::employee_dm};
  std::string subtitle{};
  std::optional<CompanionId> avatar_companion{};
  std::string preview_text{};
  std::int64_t updated_at_ms{0};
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
  std::int64_t created_at_ms{0};
  double importance{0.7};
  std::vector<std::string> tags{};
  std::vector<std::string> linked_record_ids{};
};

/// Durable SQLite personal reminder entry.
struct ReminderView {
  std::string id{};
  std::string title{};
  std::int64_t due_at_ms{0};
  bool completed{false};
  std::int64_t created_at_ms{0};
};

/// Per-companion configuration, presence, and aggregate usage metrics.
struct AgentMemberState {
  CompanionId id{CompanionId::oran};
  std::string name{};
  std::string role_title{};
  MascotAppearance appearance{MascotAppearance::lead_default()};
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
  std::int64_t updated_at_ms{0};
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
  std::int64_t last_run_at_ms{0};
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
  SharedVec<UsageBucket> buckets{};
  SharedVec<AgentUsageSummary> agents{};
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

/// Recorded tool invocation displayed in the conversation activity inspector.
struct ToolExecutionEntry {
  std::string id{};
  std::string tool_name{};
  std::string target{};
  std::string status{};  // "running" | "done" | "error" | "denied"
  std::string output_excerpt{};
  std::string diff_excerpt{};
  std::uint32_t duration_ms{0};
  std::string time_label{};
  CompanionId agent{CompanionId::oran};
  std::string conversation_id{};
};

/// Memory note recalled for the active conversation via `hook::Event::memory_read_after`.
struct RecalledMemoryHit {
  std::string id{};
  std::string title{};
  std::string scope{};   // "personal" | "shared"
  std::string source{};  // "MemoryRecall" | "MemoryRecall:index"
  double score{0.0};
};

/// Real session transcript & compaction metadata from `bootstrap::inspect_session()`.
struct SessionContextView {
  std::int64_t saved_messages{0};
  std::int64_t summarized_messages{0};
  std::uint64_t last_input_tokens{0};
  std::uint64_t last_output_tokens{0};
  std::uint64_t last_cache_read_tokens{0};
  std::string last_model{};
  std::string served_profile{};
  bool valid{false};
};

/// Workspace file edited or written in the active conversation.
struct TouchedFileEntry {
  std::string rel_path{};
  std::string action{};  // "edit" | "write"
  std::string diff_excerpt{};
  CompanionId agent{CompanionId::oran};
  std::string time_label{};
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
  SharedVec<ToolExecutionEntry> recent_tools{};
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
  SharedVec<StorageFileInfo> storage_files{};

  std::uint64_t memory_backup_seq{0U};
  bool memory_backup_in_progress{false};
  bool memory_backup_ok{false};
  std::string memory_backup_status{};
};

/// Immutable point-in-time UI snapshot published by `AgentBridge::snapshot()`.
struct AgentSnapshot {
  std::uint64_t revision{0U};
  bool demo_mode{true};
  std::string model_name{"orangutan-local-demo"};
  std::string workspace_path{};
  std::string state_dir{};
  std::string permission_policy{"ask"};  // "ask" | "allow" | "deny"

  CompanionId lead_companion{CompanionId::oran};
  CompanionMood active_mood{CompanionMood::idle};
  std::string status_line{"Ready"};
  bool busy{false};
  std::string active_turn_conversation_id{};
  SharedVec<std::string> queued_prompts{};

  std::string active_conversation_id{};
  SharedVec<ConversationSummary> conversations{};
  SharedVec<ChatMessage> messages{};
  SharedVec<MemoryNoteView> notes{};
  SharedVec<ReminderView> reminders{};
  std::optional<PendingApprovalView> pending_approval{};
  SharedVec<PendingApprovalView> pending_approvals{};

  SharedVec<AgentMemberState> agents{};
  SharedVec<DynamicTeamMember> recent_team_members{};
  SharedVec<CodingThreadView> coding_threads{};
  SharedVec<RoutineView> routines{};
  TokenUsageSnapshot usage{};
  SharedVec<WorkspaceFileEntry> workspace_files{};
  ComputerTelemetry computer{};
  DesktopSettingsView settings{};
  std::string waiting_agent_banner{};
  std::uint64_t due_reminder_seq{0U};
  std::string due_reminder_notice{};
  std::uint64_t storage_error_seq{0U};
  std::string storage_error_notice{};
  std::uint64_t attention_seq{0U};

  SessionContextView active_session_context{};
  SharedVec<RecalledMemoryHit> recalled_notes{};
  SharedVec<TouchedFileEntry> touched_files{};
  std::optional<ParallelRunView> active_team_run{};
};

}  // namespace orangutan::vkui
