#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <asio/as_tuple.hpp>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/co_spawn.hpp>
#include <asio/detached.hpp>
#include <asio/steady_timer.hpp>
#include <asio/use_awaitable.hpp>
#include <nlohmann/json.hpp>

#include <oran/async.hpp>
#include <oran/bootstrap.hpp>
#include <oran/config.hpp>
#include <oran/core/enum_names.hpp>
#include <oran/core/time.hpp>
#include <oran/core/turn_id.hpp>
#include <oran/hook.hpp>
#include <oran/io/private_directory.hpp>
#include <oran/memory.hpp>
#include <oran/storage/pool.hpp>
#include <oran/storage/sqlite.hpp>
#include <oran/storage/statement_cache.hpp>

#include "local_provider.hpp"
#include "reminders.hpp"
#include "model/agent_bridge.hpp"
#include "model/parallel_run_ops.hpp"

namespace orangutan::vkui {
namespace bridge_detail {

inline constexpr std::string_view kPersonalScopeKey = "personal:owner";
inline constexpr std::string_view kSharedScopeKey = "workspace:shared";
inline constexpr std::string_view kAgentKey = "oran";
inline constexpr std::size_t kCompanionCount = 6U;
inline constexpr std::size_t kMaxWorkspaceEntries = 1024U;
inline constexpr std::uint8_t kMaxWorkspaceDepth = 3U;
inline constexpr std::size_t kMaxPreviewBytes = 32U * 1024U;
inline constexpr std::size_t kMaxRecentTools = 40U;
inline constexpr std::int64_t kHourMs = 3600LL * 1000LL;
inline constexpr std::int64_t kDayMs = 24LL * kHourMs;

inline constexpr std::array<CompanionId, kCompanionCount> kAllCompanions{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
};

inline constexpr std::string_view kCreateRoutinesTableSql = R"sql(
CREATE TABLE IF NOT EXISTS desktop_routines (
  id TEXT PRIMARY KEY,
  title TEXT NOT NULL,
  trigger_desc TEXT NOT NULL,
  schedule_label TEXT NOT NULL,
  enabled INTEGER NOT NULL,
  icon_kind INTEGER NOT NULL,
  last_run_label TEXT NOT NULL,
  conversation_id TEXT NOT NULL,
  created_at_ms INTEGER NOT NULL
);
)sql";

inline constexpr std::string_view kListRoutinesSql = R"sql(
SELECT id, title, trigger_desc, schedule_label, enabled, icon_kind, last_run_label, conversation_id
FROM desktop_routines
ORDER BY created_at_ms ASC;
)sql";

inline constexpr std::string_view kInsertRoutineSql = R"sql(
INSERT OR REPLACE INTO desktop_routines
(id, title, trigger_desc, schedule_label, enabled, icon_kind, last_run_label, conversation_id, created_at_ms)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);
)sql";

inline constexpr std::string_view kUpdateRoutineEnabledSql = R"sql(
UPDATE desktop_routines SET enabled = ? WHERE id = ?;
)sql";

inline constexpr std::string_view kDeleteRoutineSql = R"sql(
DELETE FROM desktop_routines WHERE id = ?;
)sql";

struct UsageEventRecord {
  std::int64_t timestamp_ms{0};
  CompanionId companion{CompanionId::oran};
  std::uint64_t tokens{0};
  std::uint64_t hatched_tokens{0};
  double cost_usd{0.0};
  double hatched_cost_usd{0.0};
};

[[nodiscard]] std::int64_t now_ms() noexcept;
[[nodiscard]] std::string make_id();
[[nodiscard]] std::string format_clock_12h(std::int64_t epoch_ms);
[[nodiscard]] CompanionId companion_from_agent_key(std::string_view key, CompanionId fallback) noexcept;
[[nodiscard]] std::string format_model_effort_label(std::string_view model, ReasoningEffort effort);
[[nodiscard]] RoutineIconKind icon_kind_from_int(std::int64_t raw) noexcept;
[[nodiscard]] std::string truncate_utf8(std::string_view text, std::size_t max_bytes);
[[nodiscard]] std::string summarize_target(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] std::vector<AgentMemberState> default_agent_members(std::string_view default_model);
[[nodiscard]] TokenUsageSnapshot build_usage_snapshot(std::int64_t now_epoch_ms,
                                                      const std::vector<UsageEventRecord>& events);
[[nodiscard]] std::vector<UsageEventRecord> generate_showcase_usage_events(std::int64_t now_epoch_ms);
[[nodiscard]] std::vector<WorkspaceFileEntry> scan_workspace_entries(const std::filesystem::path& root);
[[nodiscard]] std::vector<StorageFileInfo> collect_storage_files(const std::filesystem::path& state_dir);
void populate_config_settings(const config::Config& cfg,
                              const provider::Route& active_route,
                              DesktopSettingsView& dst);

}  // namespace bridge_detail

using bridge_detail::UsageEventRecord;

struct AgentBridge::Impl {
  mutable std::mutex mu;
  AgentSnapshot state;
  std::atomic<std::uint64_t> revision{1U};
  mutable std::shared_ptr<const AgentSnapshot> published;
  mutable std::uint64_t published_revision{0U};
  std::function<void()> wake;

  struct StateWrite {
    Impl& impl;
    std::unique_lock<std::mutex> lock;
    explicit StateWrite(Impl& target) : impl{target}, lock{target.mu} {}
    StateWrite(const StateWrite&) = delete;
    StateWrite& operator=(const StateWrite&) = delete;
    ~StateWrite() {
      impl.revision.fetch_add(1U, std::memory_order_release);
      std::function<void()> cb = impl.wake;
      lock.unlock();
      if (cb) {
        cb();
      }
    }
  };

  std::unique_ptr<async::Runtime> runtime;
  std::optional<asio::strand<asio::any_io_executor>> strand;
  config::Config cfg;
  std::optional<bootstrap::RuntimeAssembly> assembly;
  std::optional<storage::Pool> personal_pool;
  std::unique_ptr<personal::ReminderStore> reminders;
  std::optional<bootstrap::HttpProviderBackend> http_backend;
  personal::LocalDemoProvider demo_provider;
  provider::System* provider_ptr{nullptr};
  provider::Route route;

  std::unordered_map<std::string, std::vector<ChatMessage>> conv_messages;
  std::vector<UsageEventRecord> usage_records;
  std::shared_ptr<asio::cancellation_signal> active_cancel;
  std::string active_turn_conv_id;
  std::string active_turn_msg_id;
  std::string showcase_stream_full_text;
  bool active_turn_recorded_usage{false};

  struct ApprovalGate {
    std::shared_ptr<asio::steady_timer> timer;
    std::optional<bool> decision;
  };
  std::unordered_map<std::string, ApprovalGate> approval_gates;
  bool started{false};
  bool showcase_pinned{false};

  async::Awaitable<core::Result<void>> migrate_routines() {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    if (auto exec = writer->connection().execute(bridge_detail::kCreateRoutinesTableSql); !exec) {
      co_return std::unexpected(std::move(exec).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  async::Awaitable<core::Result<std::vector<RoutineView>>> list_routines_db() {
    auto reader = co_await personal_pool->acquire_reader();
    if (!reader) {
      co_return std::unexpected(std::move(reader).error());
    }
    auto cached = reader->statement_cache().acquire(reader->connection(), bridge_detail::kListRoutinesSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    auto& stmt = cached->statement();
    std::vector<RoutineView> out;
    while (true) {
      auto step = stmt.step();
      if (!step) {
        co_return std::unexpected(std::move(step).error());
      }
      if (*step == storage::StepResult::done) {
        break;
      }
      auto id = stmt.required_text(0, "id");
      auto title = stmt.required_text(1, "title");
      auto trigger_desc = stmt.required_text(2, "trigger_desc");
      auto schedule_label = stmt.required_text(3, "schedule_label");
      auto enabled = stmt.column_int64(4);
      auto icon_kind = stmt.column_int64(5);
      auto last_run = stmt.required_text(6, "last_run_label");
      auto conv_id = stmt.required_text(7, "conversation_id");
      if (!id || !title || !trigger_desc || !schedule_label || !enabled || !icon_kind || !last_run || !conv_id) {
        continue;
      }
      out.push_back(RoutineView{
          .id = std::move(*id),
          .title = std::move(*title),
          .trigger_desc = std::move(*trigger_desc),
          .schedule_label = std::move(*schedule_label),
          .enabled = *enabled != 0,
          .icon_kind = bridge_detail::icon_kind_from_int(*icon_kind),
          .last_run_label = std::move(*last_run),
          .conversation_id = std::move(*conv_id),
      });
    }
    co_return out;
  }

  async::Awaitable<core::Result<void>> insert_routine_db(RoutineView item) {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    auto cached = writer->statement_cache().acquire(writer->connection(), bridge_detail::kInsertRoutineSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    auto& stmt = cached->statement();
    if (auto bound = stmt.bind_all(item.id,
                                   item.title,
                                   item.trigger_desc,
                                   item.schedule_label,
                                   item.enabled,
                                   static_cast<std::int64_t>(item.icon_kind),
                                   item.last_run_label,
                                   item.conversation_id,
                                   bridge_detail::now_ms());
        !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = stmt.expect_done("insert_routine"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  async::Awaitable<core::Result<void>> update_routine_enabled_db(std::string id, bool enabled) {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    auto cached = writer->statement_cache().acquire(writer->connection(), bridge_detail::kUpdateRoutineEnabledSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    if (auto bound = cached->statement().bind_all(enabled, id); !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = cached->statement().expect_done("update_routine_enabled"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  async::Awaitable<core::Result<void>> delete_routine_db(std::string id) {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    auto cached = writer->statement_cache().acquire(writer->connection(), bridge_detail::kDeleteRoutineSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    if (auto bound = cached->statement().bind_all(id); !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = cached->statement().expect_done("delete_routine"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  void sync_agent_totals_locked() {
    const auto& week = state.usage.range_7d;
    for (auto& agent : state.agents) {
      const auto it = std::ranges::find(week.agents, agent.id, &AgentUsageSummary::companion_id);
      if (it != week.agents.end()) {
        agent.total_tokens = it->total_tokens;
        agent.total_cost_usd = it->total_cost_usd;
      }
    }
  }

  void rebuild_usage_locked(std::int64_t ts_ms) {
    state.usage = bridge_detail::build_usage_snapshot(ts_ms, usage_records);
    sync_agent_totals_locked();
  }

  bool resolve_parallel_runs_locked(std::string_view approval_id, bool allow) {
    bool updated = false;
    for (auto& [cid, list] : conv_messages) {
      if (resolve_parallel_run_approval(list, approval_id, allow)) {
        updated = true;
        if (cid == state.active_conversation_id) {
          state.messages = list;
        }
      }
    }
    if (resolve_parallel_run_approval(state.messages, approval_id, allow)) {
      updated = true;
    }
    return updated;
  }

  void wire_hooks() {
    auto& bus = assembly->hook_bus();

    bus.subscribe(
        hook::Sink{
            .id = "vk-desktop-approval-gate",
            .observe = {},
            .decide = [this](hook::Event,
                             hook::PayloadPtr payload) -> async::Awaitable<core::Result<hook::HookDecision>> {
              const auto* ask = std::get_if<hook::PermissionAskRenderedPayload>(payload.get());
              if (ask == nullptr) {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::proceed};
              }
              std::string policy;
              {
                StateWrite lock{*this};
                policy = state.permission_policy;
              }
              if (policy == "allow") {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::proceed};
              }
              if (policy == "deny") {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::veto, .reason = "denied_by_policy"};
              }

              const auto aid = bridge_detail::make_id();
              auto timer = std::make_shared<asio::steady_timer>(*strand);
              timer->expires_at(std::chrono::steady_clock::time_point::max());
              {
                StateWrite lock{*this};
                approval_gates[aid] = ApprovalGate{.timer = timer, .decision = std::nullopt};
                state.active_mood = CompanionMood::guarding;
                state.status_line = "石墩正在等你确认关键操作";
                state.waiting_agent_banner = "Pebble is waiting for an answer";
                for (auto& a : state.agents) {
                  if (a.id == CompanionId::pebble) {
                    a.status = AgentOnlineStatus::waiting;
                    a.current_task = std::format("Awaiting approval: {}", ask->tool_name);
                  }
                }
                state.pending_approval = PendingApprovalView{
                    .id = aid,
                    .action_name = ask->tool_name,
                    .target = bridge_detail::summarize_target(ask->tool_name, ask->input_json),
                    .reason = ask->decision_reason,
                };
              }

              auto [ec] = co_await timer->async_wait(asio::as_tuple(asio::use_awaitable));
              static_cast<void>(ec);

              bool approved = false;
              {
                StateWrite lock{*this};
                if (auto it = approval_gates.find(aid); it != approval_gates.end()) {
                  approved = it->second.decision.value_or(false);
                  approval_gates.erase(it);
                }
                if (state.pending_approval && state.pending_approval->id == aid) {
                  state.pending_approval.reset();
                }
                static_cast<void>(resolve_parallel_runs_locked(aid, approved));
                state.waiting_agent_banner.clear();
                for (auto& a : state.agents) {
                  if (a.id == CompanionId::pebble) {
                    a.status = AgentOnlineStatus::online;
                    a.current_task = approved ? "Approved workspace action" : "Blocked unapproved action";
                  }
                }
                state.active_mood = CompanionMood::working;
                state.status_line = approved ? "已确认，小队继续推进中…" : "已取消该操作";
              }
              if (approved) {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::proceed};
              }
              co_return hook::HookDecision{.kind = hook::HookDecisionKind::veto, .reason = "declined_in_desktop"};
            },
            .trusted_local = true,
        },
        {hook::Event::permission_ask_rendered});

    bus.subscribe(
        hook::Sink{
            .id = "vk-desktop-telemetry",
            .observe = [this](hook::Event ev, hook::PayloadPtr payload) -> async::Awaitable<void> {
              if (ev == hook::Event::memory_write_after || ev == hook::Event::memory_forget) {
                co_await refresh_memory_and_reminders();
                co_return;
              }

              if (ev == hook::Event::tool_before) {
                if (const auto* tb = std::get_if<hook::ToolBeforePayload>(payload.get()); tb != nullptr) {
                  const auto target = bridge_detail::summarize_target(tb->tool_name, tb->input_json);
                  const auto ts_label = bridge_detail::format_clock_12h(bridge_detail::now_ms());
                  StateWrite lock{*this};
                  const auto who = bridge_detail::companion_from_agent_key(tb->who.agent_key, state.lead_companion);
                  ++state.computer.total_tool_calls;
                  state.computer.recent_tools.insert(state.computer.recent_tools.begin(),
                                                     ToolExecutionEntry{
                                                         .id = bridge_detail::make_id(),
                                                         .tool_name = tb->tool_name,
                                                         .target = target,
                                                         .status = "running",
                                                         .output_excerpt = {},
                                                         .duration_ms = 0U,
                                                         .time_label = ts_label,
                                                         .agent = who,
                                                     });
                  if (state.computer.recent_tools.size() > bridge_detail::kMaxRecentTools) {
                    state.computer.recent_tools.resize(bridge_detail::kMaxRecentTools);
                  }
                  for (auto& a : state.agents) {
                    if (a.id == who) {
                      a.status = AgentOnlineStatus::working;
                      a.current_task = std::format("{} · {}", tb->tool_name, target);
                    }
                  }
                }
                co_return;
              }

              if (ev == hook::Event::tool_after) {
                if (const auto* ta = std::get_if<hook::ToolAfterPayload>(payload.get()); ta != nullptr) {
                  const auto target = bridge_detail::summarize_target(ta->tool_name, ta->input_json);
                  const auto dur_ms = static_cast<std::uint32_t>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(ta->duration).count());
                  const auto excerpt =
                      ta->succeeded ? bridge_detail::truncate_utf8(ta->output_text, 320U) : bridge_detail::truncate_utf8(ta->error_message, 320U);
                  StateWrite lock{*this};
                  const auto who = bridge_detail::companion_from_agent_key(ta->who.agent_key, state.lead_companion);
                  auto it = std::ranges::find_if(state.computer.recent_tools, [&](const ToolExecutionEntry& e) {
                    return e.tool_name == ta->tool_name && e.status == "running";
                  });
                  if (it != state.computer.recent_tools.end()) {
                    it->status = ta->succeeded ? "done" : (ta->error_kind == "permission_denied" ? "denied" : "error");
                    it->duration_ms = dur_ms;
                    it->output_excerpt = excerpt;
                  } else {
                    state.computer.recent_tools.insert(state.computer.recent_tools.begin(),
                                                       ToolExecutionEntry{
                                                           .id = bridge_detail::make_id(),
                                                           .tool_name = ta->tool_name,
                                                           .target = target,
                                                           .status = ta->succeeded ? "done" : "error",
                                                           .output_excerpt = excerpt,
                                                           .duration_ms = dur_ms,
                                                           .time_label = bridge_detail::format_clock_12h(bridge_detail::now_ms()),
                                                           .agent = who,
                                                       });
                    if (state.computer.recent_tools.size() > bridge_detail::kMaxRecentTools) {
                      state.computer.recent_tools.resize(bridge_detail::kMaxRecentTools);
                    }
                  }

                  // Record workspace-modifying tools as live coding threads.
                  if (ta->tool_name == "FileWrite" || ta->tool_name == "ShellExec" || ta->tool_name == "FileEdit") {
                    const float elapsed = std::max(0.1F, static_cast<float>(dur_ms) / 1000.0F);
                    const float split = elapsed * 0.35F;
                    state.coding_threads.insert(
                        state.coding_threads.begin(),
                        CodingThreadView{
                            .id = bridge_detail::make_id(),
                            .title = std::format("{}: {}", ta->tool_name, target),
                            .summary = excerpt.empty() ? "Executed in local workspace" : bridge_detail::truncate_utf8(excerpt, 96U),
                            .status = ta->succeeded ? CodingThreadStatus::settled : CodingThreadStatus::waiting_on_you,
                            .pr_tag = {},
                            .model_label =
                                bridge_detail::format_model_effort_label(state.settings.model_name, state.settings.reasoning_effort),
                            .time_ago = "just now",
                            .assignee = who,
                            .detail_markdown = excerpt,
                            .conversation_id = active_turn_conv_id,
                            .trace_steps =
                                {
                                    ParallelRunStep{
                                        .label = "Evaluating workspace permission rule",
                                        .status = RunStepStatus::done,
                                        .icon = RunStepIcon::shield,
                                        .start_offset_sec = 0.0F,
                                        .done_offset_sec = split,
                                    },
                                    ParallelRunStep{
                                        .label = std::format("{} · {}", ta->tool_name, target),
                                        .status = ta->succeeded ? RunStepStatus::done : RunStepStatus::failed,
                                        .icon =
                                            ta->tool_name == "ShellExec" ? RunStepIcon::terminal : RunStepIcon::file,
                                        .start_offset_sec = split,
                                        .done_offset_sec = elapsed,
                                    },
                                },
                            .elapsed_sec = elapsed,
                        });
                    if (state.coding_threads.size() > 32U) {
                      state.coding_threads.resize(32U);
                    }
                  }
                }
                co_return;
              }

              if (ev == hook::Event::provider_response) {
                if (const auto* pr = std::get_if<hook::ProviderResponsePayload>(payload.get()); pr != nullptr) {
                  const auto ts = bridge_detail::now_ms();
                  const std::uint64_t total_in =
                      pr->usage.input_tokens + pr->usage.cache_creation_tokens + pr->usage.cache_read_tokens;
                  const std::uint64_t total_tok = total_in + pr->usage.output_tokens;
                  const double cache_pct =
                      total_in > 0U
                          ? (100.0 * static_cast<double>(pr->usage.cache_read_tokens) / static_cast<double>(total_in))
                          : 0.0;
                  const auto lat_ms = static_cast<std::uint32_t>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(pr->duration).count());
                  const double cost =
                      pr->usage.cost_estimate.value_or((static_cast<double>(pr->usage.input_tokens) * 3.0 +
                                                        static_cast<double>(pr->usage.output_tokens) * 15.0 +
                                                        static_cast<double>(pr->usage.cache_read_tokens) * 0.3) /
                                                       1'000'000.0);

                  StateWrite lock{*this};
                  ++state.computer.total_turns;
                  const auto who = bridge_detail::companion_from_agent_key(pr->who.agent_key, state.lead_companion);
                  if (total_tok > 0U) {
                    active_turn_recorded_usage = true;
                    const bool is_coding_turn = !state.subtasks.empty() && state.subtasks.size() > 1U;
                    const std::uint64_t hatched = is_coding_turn ? total_tok / 3U : 0U;
                    const std::uint64_t solid = total_tok - hatched;
                    const double hatched_cost = is_coding_turn ? cost / 3.0 : 0.0;
                    usage_records.push_back(UsageEventRecord{
                        .timestamp_ms = ts,
                        .companion = who,
                        .tokens = solid,
                        .hatched_tokens = hatched,
                        .cost_usd = cost - hatched_cost,
                        .hatched_cost_usd = hatched_cost,
                    });
                    rebuild_usage_locked(ts);

                    if (!active_turn_conv_id.empty() && !active_turn_msg_id.empty()) {
                      auto& msgs = conv_messages[active_turn_conv_id];
                      for (auto& m : msgs) {
                        if (m.id == active_turn_msg_id) {
                          m.ctx_used_tokens = total_tok;
                          m.ctx_limit_tokens = state.settings.context_budget;
                          m.cache_hit_pct = cache_pct;
                          m.latency_ms = lat_ms;
                          break;
                        }
                      }
                      if (state.active_conversation_id == active_turn_conv_id) {
                        state.messages = msgs;
                      }
                    }
                  }
                }
              }
              co_return;
            },
            .decide = {},
            .trusted_local = true,
        },
        {hook::Event::memory_write_after,
         hook::Event::memory_forget,
         hook::Event::tool_before,
         hook::Event::tool_after,
         hook::Event::provider_response});
  }

  async::Awaitable<void> refresh_memory_and_reminders() {
    std::vector<MemoryNoteView> notes;
    if (auto* backend = assembly->longterm_memory_backend(); backend != nullptr) {
      for (const auto& [scope_key, label] : std::array<std::pair<std::string, std::string>, 2>{
               {{std::string{bridge_detail::kPersonalScopeKey}, "personal"}, {std::string{bridge_detail::kSharedScopeKey}, "shared"}}}) {
        constexpr std::size_t kPage = 20U;
        for (std::size_t offset = 0U; offset < 60U; offset += kPage) {
          auto entries = co_await asio::co_spawn(
              runtime->cpu_executor(),
              backend->list(memory::longterm::IndexRequest{.scope_key = scope_key, .limit = kPage, .offset = offset}),
              asio::use_awaitable);
          if (!entries || entries->empty()) {
            break;
          }
          const bool more = entries->size() > kPage;
          const std::size_t take = std::min(entries->size(), kPage);
          for (std::size_t i = 0; i < take; ++i) {
            auto full =
                co_await asio::co_spawn(runtime->cpu_executor(), backend->get((*entries)[i].key), asio::use_awaitable);
            if (!full || full->shadow) {
              continue;
            }
            notes.push_back(MemoryNoteView{
                .id = full->key.id,
                .scope = label,
                .title = full->title,
                .body = full->body,
            });
          }
          if (!more) {
            break;
          }
        }
      }
    }

    std::vector<ReminderView> rems;
    if (reminders != nullptr) {
      auto listed = co_await asio::co_spawn(runtime->cpu_executor(), reminders->list(), asio::use_awaitable);
      if (listed) {
        for (const auto& r : *listed) {
          rems.push_back(ReminderView{
              .id = r.id,
              .title = r.title,
              .due_at_ms = r.due_at_ms,
              .completed = r.completed,
          });
        }
      }
    }

    std::vector<RoutineView> routines;
    if (personal_pool.has_value()) {
      auto listed = co_await asio::co_spawn(runtime->cpu_executor(), list_routines_db(), asio::use_awaitable);
      if (listed) {
        routines = std::move(*listed);
      }
    }

    StateWrite lock{*this};
    if (!showcase_pinned) {
      state.notes = std::move(notes);
      state.reminders = std::move(rems);
      if (!routines.empty() || state.routines.empty()) {
        state.routines = std::move(routines);
      }
    }
  }
};


}  // namespace orangutan::vkui
