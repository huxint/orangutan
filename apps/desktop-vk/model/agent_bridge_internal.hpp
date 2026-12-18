#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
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
#include <asio/use_future.hpp>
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
#include "model/desktop_store.hpp"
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

[[nodiscard]] std::int64_t now_ms() noexcept;
[[nodiscard]] std::string make_id();
[[nodiscard]] std::string format_clock_12h(std::int64_t epoch_ms);
[[nodiscard]] CompanionId companion_from_agent_key(std::string_view key, CompanionId fallback) noexcept;
[[nodiscard]] std::string format_model_effort_label(std::string_view model, ReasoningEffort effort);
[[nodiscard]] RoutineIconKind icon_kind_from_int(std::int64_t raw) noexcept;
[[nodiscard]] std::string truncate_utf8(std::string_view text, std::size_t max_bytes);
[[nodiscard]] std::string summarize_target(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] std::vector<AgentMemberState> default_agent_members(std::string_view default_model);
[[nodiscard]] ConversationSummary make_companion_dm_conversation(CompanionId companion, std::int64_t ts_ms);
[[nodiscard]] TokenUsageSnapshot build_usage_snapshot(std::int64_t now_epoch_ms,
                                                      const std::vector<UsageEventRecord>& events);
[[nodiscard]] std::vector<UsageEventRecord> generate_showcase_usage_events(std::int64_t now_epoch_ms);
[[nodiscard]] std::vector<WorkspaceFileEntry> scan_workspace_entries(const std::filesystem::path& root);
[[nodiscard]] std::vector<StorageFileInfo> collect_storage_files(const std::filesystem::path& state_dir);
void populate_config_settings(const config::Config& cfg,
                              const provider::Route& active_route,
                              DesktopSettingsView& dst);

}  // namespace bridge_detail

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
  std::unique_ptr<DesktopStore> desktop_store;
  std::optional<bootstrap::HttpProviderBackend> http_backend;
  personal::LocalDemoProvider demo_provider;
  provider::System* provider_ptr{nullptr};
  provider::Route route;

  std::unordered_map<std::string, std::vector<ChatMessage>> conv_messages;
  std::vector<UsageEventRecord> usage_records;
  std::shared_ptr<asio::cancellation_signal> active_cancel;
  std::shared_ptr<asio::cancellation_signal> reminder_poll_cancel;
  std::string active_turn_conv_id;
  std::string active_turn_msg_id;
  std::string active_turn_thread_id;
  std::int64_t active_turn_start_ms{0};
  std::string showcase_stream_full_text;
  bool active_turn_recorded_usage{false};

  struct ApprovalGate {
    std::shared_ptr<asio::steady_timer> timer;
    std::optional<bool> decision;
  };
  std::unordered_map<std::string, ApprovalGate> approval_gates;
  bool started{false};
  bool showcase_pinned{false};

  std::mutex write_drain_mu;
  std::condition_variable write_drain_cv;
  std::size_t pending_db_writes{0U};

  struct PendingWriteToken {
    Impl* owner{nullptr};
    explicit PendingWriteToken(Impl& impl) noexcept : owner{&impl} {
      std::lock_guard lock{owner->write_drain_mu};
      ++owner->pending_db_writes;
    }
    PendingWriteToken(const PendingWriteToken&) = delete;
    PendingWriteToken& operator=(const PendingWriteToken&) = delete;
    PendingWriteToken(PendingWriteToken&& other) noexcept : owner{std::exchange(other.owner, nullptr)} {}
    PendingWriteToken& operator=(PendingWriteToken&& other) noexcept {
      if (this != &other) {
        release();
        owner = std::exchange(other.owner, nullptr);
      }
      return *this;
    }
    ~PendingWriteToken() {
      release();
    }
    void release() noexcept {
      if (owner != nullptr) {
        bool done = false;
        {
          std::lock_guard lock{owner->write_drain_mu};
          if (owner->pending_db_writes > 0U) {
            --owner->pending_db_writes;
          }
          done = (owner->pending_db_writes == 0U);
        }
        if (done) {
          owner->write_drain_cv.notify_all();
        }
        owner = nullptr;
      }
    }
  };

  void drain_pending_writes(std::chrono::milliseconds timeout = std::chrono::milliseconds{2000}) {
    std::unique_lock lock{write_drain_mu};
    write_drain_cv.wait_for(lock, timeout, [this]() { return pending_db_writes == 0U; });
  }

  [[nodiscard]] bool can_persist_locked() const noexcept {
    return started && !showcase_pinned && desktop_store != nullptr && runtime != nullptr && strand.has_value();
  }

  void persist_conversation_async(ConversationSummary conv, std::int64_t ts_ms) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::co_spawn(
        *strand,
        [this, conv = std::move(conv), ts_ms, token = std::move(token)]() mutable -> async::Awaitable<void> {
          if (desktop_store != nullptr) {
            static_cast<void>(co_await asio::co_spawn(runtime->cpu_executor(),
                                                      desktop_store->upsert_conversation(std::move(conv), ts_ms),
                                                      asio::use_awaitable));
          }
        },
        asio::detached);
  }

  void persist_messages_async(std::string conv_id, std::vector<ChatMessage> msgs) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::co_spawn(
        *strand,
        [this, conv_id = std::move(conv_id), msgs = std::move(msgs), token = std::move(token)]() mutable
            -> async::Awaitable<void> {
          if (desktop_store != nullptr) {
            static_cast<void>(co_await asio::co_spawn(
                runtime->cpu_executor(),
                desktop_store->save_conversation_messages(std::move(conv_id), std::move(msgs)),
                asio::use_awaitable));
          }
        },
        asio::detached);
  }

  void persist_delete_conversation_async(std::string conv_id) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::co_spawn(
        *strand,
        [this, conv_id = std::move(conv_id), token = std::move(token)]() mutable -> async::Awaitable<void> {
          if (desktop_store != nullptr) {
            static_cast<void>(co_await asio::co_spawn(runtime->cpu_executor(),
                                                      desktop_store->delete_conversation(std::move(conv_id)),
                                                      asio::use_awaitable));
          }
        },
        asio::detached);
  }

  void persist_agent_override_async(AgentOverrideRecord rec) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::co_spawn(
        *strand,
        [this, rec = std::move(rec), token = std::move(token)]() mutable -> async::Awaitable<void> {
          if (desktop_store != nullptr) {
            static_cast<void>(co_await asio::co_spawn(runtime->cpu_executor(),
                                                      desktop_store->upsert_agent_override(std::move(rec)),
                                                      asio::use_awaitable));
          }
        },
        asio::detached);
  }

  void persist_coding_thread_async(CodingThreadView thread, std::int64_t ts_ms) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::co_spawn(
        *strand,
        [this, thread = std::move(thread), ts_ms, token = std::move(token)]() mutable -> async::Awaitable<void> {
          if (desktop_store != nullptr) {
            static_cast<void>(co_await asio::co_spawn(runtime->cpu_executor(),
                                                      desktop_store->upsert_coding_thread(std::move(thread), ts_ms),
                                                      asio::use_awaitable));
          }
        },
        asio::detached);
  }

  void persist_delete_coding_thread_async(std::string id) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::co_spawn(
        *strand,
        [this, id = std::move(id), token = std::move(token)]() mutable -> async::Awaitable<void> {
          if (desktop_store != nullptr) {
            static_cast<void>(co_await asio::co_spawn(runtime->cpu_executor(),
                                                      desktop_store->delete_coding_thread(std::move(id)),
                                                      asio::use_awaitable));
          }
        },
        asio::detached);
  }

  void persist_usage_event_async(UsageEventRecord rec) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::co_spawn(
        *strand,
        [this, rec = std::move(rec), token = std::move(token)]() mutable -> async::Awaitable<void> {
          if (desktop_store != nullptr) {
            static_cast<void>(co_await asio::co_spawn(runtime->cpu_executor(),
                                                      desktop_store->insert_usage_event(std::move(rec)),
                                                      asio::use_awaitable));
          }
        },
        asio::detached);
  }

  async::Awaitable<void> load_persisted_state() {
    if (desktop_store == nullptr) {
      co_return;
    }
    const auto now = bridge_detail::now_ms();
    auto convs_res =
        co_await asio::co_spawn(runtime->cpu_executor(), desktop_store->list_conversations(), asio::use_awaitable);
    auto msgs_res =
        co_await asio::co_spawn(runtime->cpu_executor(), desktop_store->load_all_messages(), asio::use_awaitable);
    auto agents_res =
        co_await asio::co_spawn(runtime->cpu_executor(), desktop_store->list_agent_overrides(), asio::use_awaitable);
    auto threads_res =
        co_await asio::co_spawn(runtime->cpu_executor(), desktop_store->list_coding_threads(), asio::use_awaitable);
    auto usage_res = co_await asio::co_spawn(runtime->cpu_executor(),
                                             desktop_store->list_usage_events(now - 30LL * bridge_detail::kDayMs),
                                             asio::use_awaitable);

    StateWrite lock{*this};
    if (showcase_pinned) {
      co_return;
    }

    if (agents_res) {
      for (const auto& ov : *agents_res) {
        for (auto& a : state.agents) {
          if (a.id == ov.companion) {
            if (!ov.assigned_model.empty()) {
              a.assigned_model = ov.assigned_model;
            }
            a.reasoning_effort = ov.reasoning_effort;
            if (!ov.handbook_excerpt.empty()) {
              a.handbook_excerpt = ov.handbook_excerpt;
            }
            break;
          }
        }
      }
    }

    if (convs_res && !convs_res->empty()) {
      auto loaded = std::move(*convs_res);
      for (auto& c : loaded) {
        if (c.session_id.empty() || !core::parse_turn_id_hex(c.session_id)) {
          c.session_id = core::parse_turn_id_hex(c.id) ? c.id : bridge_detail::make_id();
        }
      }
      // Ensure every Forest Companion DM remains reachable in the sidebar.
      for (const auto cid : bridge_detail::kAllCompanions) {
        const bool exists = std::ranges::any_of(loaded, [cid](const ConversationSummary& c) {
          return c.kind == ConversationKind::employee_dm && c.avatar_companion == cid;
        });
        if (!exists) {
          loaded.push_back(bridge_detail::make_companion_dm_conversation(cid, now));
        }
      }
      state.conversations = std::move(loaded);
      conv_messages.clear();
      if (msgs_res) {
        conv_messages = std::move(*msgs_res);
      }
      for (const auto& c : state.conversations) {
        conv_messages.try_emplace(c.id);
      }
      if (!state.conversations.empty()) {
        const auto& first = state.conversations.front();
        state.active_conversation_id = first.id;
        if (first.avatar_companion.has_value()) {
          state.lead_companion = *first.avatar_companion;
        }
        state.messages = conv_messages[first.id];
      }
    }

    if (threads_res && !threads_res->empty()) {
      state.coding_threads = std::move(*threads_res);
    }

    if (usage_res && !usage_res->empty()) {
      usage_records = std::move(*usage_res);
      rebuild_usage_locked(now);
    }
  }

  async::Awaitable<void> run_reminder_poller(std::shared_ptr<asio::cancellation_signal> cancel) {
    asio::steady_timer timer{*strand};
    while (true) {
      timer.expires_after(std::chrono::seconds{15});
      auto [ec] =
          co_await timer.async_wait(asio::bind_cancellation_slot(cancel->slot(), asio::as_tuple(asio::use_awaitable)));
      if (ec) {
        co_return;
      }
      if (reminders == nullptr) {
        continue;
      }
      auto due = co_await asio::co_spawn(runtime->cpu_executor(),
                                         reminders->claim_due(bridge_detail::now_ms()),
                                         asio::use_awaitable);
      if (due && !due->empty()) {
        {
          StateWrite lock{*this};
          if (!showcase_pinned) {
            state.due_reminder_notice =
                due->size() == 1U
                    ? std::format("Reminder due: {}", due->front().title)
                    : std::format("{} reminders due: {}", due->size(), due->front().title);
            ++state.due_reminder_seq;
          }
        }
        co_await refresh_memory_and_reminders();
      }
    }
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
                  const auto now = bridge_detail::now_ms();
                  const auto ts_label = bridge_detail::format_clock_12h(now);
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
                  if (!active_turn_conv_id.empty() && !active_turn_msg_id.empty()) {
                    auto& msgs = conv_messages[active_turn_conv_id];
                    auto insert_pos =
                        std::ranges::find_if(msgs, [&](const ChatMessage& m) { return m.id == active_turn_msg_id; });
                    msgs.insert(insert_pos,
                                ChatMessage{
                                    .id = bridge_detail::make_id(),
                                    .is_user = false,
                                    .speaker = who,
                                    .text = {},
                                    .streaming = true,
                                    .kind = ChatItemKind::tool_trace,
                                    .timestamp_label = ts_label,
                                    .tool_name = tb->tool_name,
                                    .tool_summary = target,
                                    .status = "running",
                                });
                    if (state.active_conversation_id == active_turn_conv_id) {
                      state.messages = msgs;
                    }
                  }
                  if (!active_turn_thread_id.empty()) {
                    const float start_sec =
                        static_cast<float>(std::max<std::int64_t>(0, now - active_turn_start_ms)) / 1000.0F;
                    for (auto& th : state.coding_threads) {
                      if (th.id == active_turn_thread_id) {
                        th.trace_steps.push_back(ParallelRunStep{
                            .label = std::format("{} · {}", tb->tool_name, target),
                            .status = RunStepStatus::running,
                            .icon = tb->tool_name == "ShellExec"
                                        ? RunStepIcon::terminal
                                        : ((tb->tool_name == "FileRead" || tb->tool_name == "Grep" ||
                                            tb->tool_name == "Glob")
                                               ? RunStepIcon::search
                                               : RunStepIcon::file),
                            .start_offset_sec = start_sec,
                            .done_offset_sec = start_sec,
                        });
                        break;
                      }
                    }
                  }
                }
                co_return;
              }

              if (ev == hook::Event::tool_after) {
                if (const auto* ta = std::get_if<hook::ToolAfterPayload>(payload.get()); ta != nullptr) {
                  const auto target = bridge_detail::summarize_target(ta->tool_name, ta->input_json);
                  const auto now = bridge_detail::now_ms();
                  const auto dur_ms = static_cast<std::uint32_t>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(ta->duration).count());
                  const auto excerpt =
                      ta->succeeded ? bridge_detail::truncate_utf8(ta->output_text, 320U) : bridge_detail::truncate_utf8(ta->error_message, 320U);
                  std::optional<CodingThreadView> new_thread_to_persist;
                  {
                    StateWrite lock{*this};
                    const auto who = bridge_detail::companion_from_agent_key(ta->who.agent_key, state.lead_companion);
                    const std::string status_str =
                        ta->succeeded ? "done" : (ta->error_kind == "permission_denied" ? "denied" : "error");
                    auto it = std::ranges::find_if(state.computer.recent_tools, [&](const ToolExecutionEntry& e) {
                      return e.tool_name == ta->tool_name && e.status == "running";
                    });
                    if (it != state.computer.recent_tools.end()) {
                      it->status = status_str;
                      it->duration_ms = dur_ms;
                      it->output_excerpt = excerpt;
                    } else {
                      state.computer.recent_tools.insert(state.computer.recent_tools.begin(),
                                                         ToolExecutionEntry{
                                                             .id = bridge_detail::make_id(),
                                                             .tool_name = ta->tool_name,
                                                             .target = target,
                                                             .status = status_str,
                                                             .output_excerpt = excerpt,
                                                             .duration_ms = dur_ms,
                                                             .time_label = bridge_detail::format_clock_12h(now),
                                                             .agent = who,
                                                         });
                      if (state.computer.recent_tools.size() > bridge_detail::kMaxRecentTools) {
                        state.computer.recent_tools.resize(bridge_detail::kMaxRecentTools);
                      }
                    }

                    if (!active_turn_conv_id.empty()) {
                      auto& msgs = conv_messages[active_turn_conv_id];
                      for (auto& m : std::views::reverse(msgs)) {
                        if (m.kind == ChatItemKind::tool_trace && m.tool_name == ta->tool_name && m.status == "running") {
                          m.status = status_str;
                          m.streaming = false;
                          m.latency_ms = dur_ms;
                          m.tool_output = excerpt;
                          break;
                        }
                      }
                      if (state.active_conversation_id == active_turn_conv_id) {
                        state.messages = msgs;
                      }
                    }

                    if (!active_turn_thread_id.empty()) {
                      const float done_sec =
                          static_cast<float>(std::max<std::int64_t>(0, now - active_turn_start_ms)) / 1000.0F;
                      for (auto& th : state.coding_threads) {
                        if (th.id == active_turn_thread_id) {
                          for (auto& st : std::views::reverse(th.trace_steps)) {
                            if (st.status == RunStepStatus::running) {
                              st.status = ta->succeeded ? RunStepStatus::done : RunStepStatus::failed;
                              st.done_offset_sec = std::max(st.start_offset_sec + 0.05F, done_sec);
                              break;
                            }
                          }
                          break;
                        }
                      }
                    }

                    // Record workspace-modifying tools as live coding threads when not already running a dedicated thread.
                    if (active_turn_thread_id.empty() &&
                        (ta->tool_name == "FileWrite" || ta->tool_name == "ShellExec" || ta->tool_name == "FileEdit")) {
                      const float elapsed = std::max(0.1F, static_cast<float>(dur_ms) / 1000.0F);
                      const float split = elapsed * 0.35F;
                      CodingThreadView created{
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
                      };
                      state.coding_threads.insert(state.coding_threads.begin(), created);
                      if (state.coding_threads.size() > 32U) {
                        state.coding_threads.resize(32U);
                      }
                      if (can_persist_locked()) {
                        new_thread_to_persist = std::move(created);
                      }
                    }
                  }
                  if (new_thread_to_persist.has_value()) {
                    persist_coding_thread_async(std::move(*new_thread_to_persist), now);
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

                  std::optional<UsageEventRecord> usage_to_persist;
                  {
                    StateWrite lock{*this};
                    ++state.computer.total_turns;
                    const auto who = bridge_detail::companion_from_agent_key(pr->who.agent_key, state.lead_companion);
                    if (total_tok > 0U) {
                      active_turn_recorded_usage = true;
                      const bool is_coding_turn = !active_turn_thread_id.empty() ||
                                                  (!state.subtasks.empty() && state.subtasks.size() > 1U);
                      const std::uint64_t hatched = is_coding_turn ? total_tok / 3U : 0U;
                      const std::uint64_t solid = total_tok - hatched;
                      const double hatched_cost = is_coding_turn ? cost / 3.0 : 0.0;
                      UsageEventRecord rec{
                          .timestamp_ms = ts,
                          .companion = who,
                          .tokens = solid,
                          .hatched_tokens = hatched,
                          .cost_usd = cost - hatched_cost,
                          .hatched_cost_usd = hatched_cost,
                      };
                      usage_records.push_back(rec);
                      rebuild_usage_locked(ts);
                      if (can_persist_locked()) {
                        usage_to_persist = rec;
                      }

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
                  if (usage_to_persist.has_value()) {
                    persist_usage_event_async(*usage_to_persist);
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
    if (desktop_store != nullptr) {
      auto listed = co_await asio::co_spawn(runtime->cpu_executor(), desktop_store->list_routines(), asio::use_awaitable);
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
