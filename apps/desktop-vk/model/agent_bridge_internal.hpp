#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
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
#include <asio/post.hpp>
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
inline constexpr std::size_t kCompanionCount = kMascotShapeCount;
inline constexpr std::size_t kMaxWorkspaceEntries = 1024U;
inline constexpr std::uint8_t kMaxWorkspaceDepth = 3U;
inline constexpr std::size_t kMaxPreviewBytes = 32U * 1024U;
inline constexpr std::size_t kMaxRecentTools = 40U;
inline constexpr std::int64_t kHourMs = 3600LL * 1000LL;
inline constexpr std::int64_t kDayMs = 24LL * kHourMs;

inline constexpr std::string_view kDesktopIntelligentUiGuidance =
    "Desktop Intelligent UI (Orangutan Desktop only):\n"
    "Standard GFM renders with sortable/filterable tables (automatic % bars, signed +/- deltas, and status badges), "
    "<details><summary> disclosures, interactive task lists, file-titled/diff code fences, LaTeX math, and Mermaid.\n"
    "Six optional fenced blocks are also rendered natively when structured visuals improve scannability:\n"
    "- ```ui:metrics``` JSON: {\"items\":[{\"label\",\"value\",\"delta\",\"trend\":\"good|bad|neutral\",\"sparkline\":[],\"progress\":0..1}]}\n"
    "- ```ui:chart``` JSON: {\"chart\":\"bar|hbar|line|area|donut\",\"title\",\"unit\",\"labels\":[],\"series\":[{\"name\",\"values\":[]}]}\n"
    "- ```ui:tabs``` Markdown sections separated by `--- Tab Label` (use 4-backtick fence if containing code blocks)\n"
    "- ```ui:steps``` JSON: {\"steps\":[{\"title\",\"status\":\"done|active|warn|error|pending\",\"meta\",\"detail\"}]}\n"
    "- ```ui:cards``` JSON: {\"columns\":2,\"items\":[{\"title\",\"subtitle\",\"badge\",\"recommended\":true,\"points\":[],\"footer\"}]}\n"
    "- ```ui:actions``` JSON: {\"prompt\",\"items\":[{\"label\",\"kind\":\"send|prefill|open_file|copy|open_url\",\"value\",\"primary\":true}]}\n"
    "Editorial restraint: keep routine answers in concise prose; use Intelligent UI blocks only for real metrics, "
    "charts, multi-option comparisons, pipelines, or actionable next steps, and never fabricate data.\n"
    "Dynamic Agent Teams: there is no fixed built-in team. When a task benefits from parallel specialists, call "
    "TeamCreate / TeamMemberAdd and invent each specialist's name, optional short role, and combinatorial look "
    "(avatar: sprout|fox|cloud|droplet|shield|spark|owl|star; color: tangerine|amber|emerald|sky|coral|violet|teal|"
    "rose|slate; accessory: none|sprout|glasses|visor|halo|antenna|crown|star_pin; behavior: balanced|curious|"
    "energetic|calm|alert|playful).";

inline constexpr std::array<CompanionId, kCompanionCount> kAllCompanions{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
    CompanionId::owl,
    CompanionId::star,
};

[[nodiscard]] std::int64_t now_ms() noexcept;
[[nodiscard]] std::string make_id();
[[nodiscard]] std::string format_clock_12h(std::int64_t epoch_ms);
[[nodiscard]] CompanionId companion_from_agent_key(std::string_view key, CompanionId fallback) noexcept;
[[nodiscard]] std::string format_model_effort_label(std::string_view model, ReasoningEffort effort);
[[nodiscard]] RoutineIconKind icon_kind_from_int(std::int64_t raw) noexcept;
[[nodiscard]] std::string truncate_utf8(std::string_view text, std::size_t max_bytes);
[[nodiscard]] std::string summarize_target(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] std::string format_approval_preview(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] std::string extract_file_diff_excerpt(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] CompanionId companion_for_team_member(std::string_view member_name, CompanionId fallback) noexcept;
[[nodiscard]] std::vector<AgentMemberState> default_agent_members(std::string_view default_model);
[[nodiscard]] ConversationSummary make_lead_conversation(std::string id, CompanionId lead, std::int64_t ts_ms, bool pinned);
[[nodiscard]] TokenUsageSnapshot build_usage_snapshot(std::int64_t now_epoch_ms,
                                                      const std::vector<UsageEventRecord>& events);
[[nodiscard]] std::vector<UsageEventRecord> generate_showcase_usage_events(std::int64_t now_epoch_ms);
[[nodiscard]] std::vector<WorkspaceFileEntry> scan_workspace_entries(const std::filesystem::path& root);
[[nodiscard]] std::vector<StorageFileInfo> collect_storage_files(const std::filesystem::path& state_dir);
void populate_config_settings(const config::Config& cfg,
                              const provider::Route& active_route,
                              DesktopSettingsView& dst);
[[nodiscard]] provider::Route
resolve_route_for_model(const config::Config& cfg, provider::Route base, std::string_view model);

}  // namespace bridge_detail

struct AgentBridge::Impl {
  mutable std::mutex mu;
  AgentSnapshot state;
  std::atomic<std::uint64_t> revision{1U};
  mutable std::shared_ptr<const AgentSnapshot> published;
  mutable std::uint64_t published_revision{0U};
  std::function<void()> wake;

  static constexpr std::chrono::milliseconds kStreamPublishInterval{30};
  static constexpr std::size_t kStreamCoalesceMaxBytes{512U};

  struct StateWrite {
    Impl& impl;
    std::unique_lock<std::mutex> lock;
    explicit StateWrite(Impl& target) : impl{target}, lock{target.mu} {
      static_cast<void>(impl.flush_pending_stream_locked());
    }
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
  std::unique_ptr<bootstrap::BackgroundTasks> background_tasks;

  std::unordered_map<std::string, std::vector<ChatMessage>> conv_messages;
  std::unordered_map<std::string, SessionContextView> conv_session_context;
  std::unordered_map<std::string, std::vector<RecalledMemoryHit>> conv_recalled_notes;
  std::unordered_map<std::string, std::vector<TouchedFileEntry>> conv_touched_files;
  std::unordered_map<std::string, ParallelRunView> conv_team_runs;
  std::vector<UsageEventRecord> usage_records;
  std::shared_ptr<asio::cancellation_signal> active_cancel;
  std::shared_ptr<asio::cancellation_signal> reminder_poll_cancel;
  std::string active_turn_conv_id;
  std::string active_turn_session_id;
  std::string active_turn_msg_id;
  std::string active_turn_thread_id;
  CompanionId active_turn_lead{CompanionId::oran};
  std::int64_t active_turn_start_ms{0};
  std::string showcase_stream_msg_id;
  std::string showcase_stream_full_text;

  std::optional<asio::steady_timer> stream_flush_timer;
  std::string pending_stream_conv_id;
  std::string pending_stream_msg_id;
  std::string pending_stream_text;
  std::chrono::steady_clock::time_point last_stream_publish{};
  bool stream_has_published{false};
  bool stream_flush_scheduled{false};

  struct InflightTool {
    core::Time started_at{core::Time::epoch()};
    std::string tool_name{};
    std::string agent_key{};
    std::string tool_entry_id{};
    std::string trace_msg_id{};
    std::string conv_id{};
    std::string thread_id{};
    std::string diff_excerpt{};
    std::size_t thread_step_index{std::string::npos};
  };
  std::vector<InflightTool> inflight_tools;

  struct QueuedTurn {
    std::string conv_id{};
    std::string text{};
    std::string quoted_sender{};
    std::string quoted_text{};
    std::vector<std::string> attached_files{};
  };
  std::deque<QueuedTurn> queued_turns;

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

  /// One queued personal.db write plus the drain token keeping shutdown waiting until it commits.
  struct PendingWrite {
    std::move_only_function<async::Awaitable<void>()> op;
    std::shared_ptr<PendingWriteToken> token;
  };
  std::deque<PendingWrite> write_queue;  ///< Strand-only FIFO of desktop SQLite writes.
  bool write_draining{false};            ///< Strand-only: a drainer coroutine is active.

  /// Queues a personal.db write. Writes commit strictly in submission order so later snapshots of the same row
  /// (rename, pin, preview updates) can never be overwritten by earlier ones racing on the CPU pool.
  void enqueue_write(std::move_only_function<async::Awaitable<void>()> op) {
    auto token = std::make_shared<PendingWriteToken>(*this);
    asio::post(*strand, [this, op = std::move(op), token = std::move(token)]() mutable {
      write_queue.push_back(PendingWrite{.op = std::move(op), .token = std::move(token)});
      if (!write_draining) {
        write_draining = true;
        asio::co_spawn(*strand, drain_write_queue(), asio::detached);
      }
    });
  }

  async::Awaitable<void> drain_write_queue() {
    while (!write_queue.empty()) {
      PendingWrite next = std::move(write_queue.front());
      write_queue.pop_front();
      if (desktop_store != nullptr) {
        co_await asio::co_spawn(runtime->cpu_executor(), next.op(), asio::use_awaitable);
      }
    }
    write_draining = false;
  }

  void report_storage_error(std::string_view context, const core::Error& err) {
    StateWrite lock{*this};
    if (showcase_pinned) {
      return;
    }
    state.storage_error_notice = std::format("Storage error ({}): {}", context, err.message());
    ++state.storage_error_seq;
  }

  void sync_queued_prompts_locked() {
    state.queued_prompts.clear();
    state.queued_prompts.reserve(queued_turns.size());
    for (const auto& q : queued_turns) {
      state.queued_prompts.push_back(q.text);
    }
  }

  void rebuild_recent_team_members_locked() {
    std::vector<DynamicTeamMember> out;
    auto conv_title_for = [this](std::string_view cid) -> std::string {
      for (const auto& c : state.conversations) {
        if (c.id == cid) {
          return c.title;
        }
      }
      return {};
    };
    auto append_from = [&](const std::string& cid, const ParallelRunView& run) {
      const std::string ctitle = conv_title_for(cid);
      for (const auto& m : run.members) {
        if (m.name.empty()) {
          continue;
        }
        const bool dup = std::ranges::any_of(out, [&](const DynamicTeamMember& existing) {
          return existing.name == m.name && existing.conversation_id == cid;
        });
        if (!dup) {
          DynamicTeamMember copy = m;
          copy.conversation_id = cid;
          copy.conversation_title = ctitle;
          out.push_back(std::move(copy));
        }
      }
    };
    // Active conversation's team members first.
    if (const auto it = conv_team_runs.find(state.active_conversation_id); it != conv_team_runs.end()) {
      append_from(it->first, it->second);
    }
    for (const auto& c : state.conversations) {
      if (c.id == state.active_conversation_id) {
        continue;
      }
      if (const auto it = conv_team_runs.find(c.id); it != conv_team_runs.end()) {
        append_from(c.id, it->second);
      }
    }
    state.recent_team_members = std::move(out);
  }

  void persist_conversation_async(ConversationSummary conv, std::int64_t ts_ms) {
    enqueue_write([this, conv = std::move(conv), ts_ms]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->upsert_conversation(std::move(conv), ts_ms); !res) {
        report_storage_error("save chat", res.error());
      }
    });
  }

  void persist_messages_async(std::string conv_id, std::vector<ChatMessage> msgs) {
    enqueue_write([this, conv_id = std::move(conv_id), msgs = std::move(msgs)]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->save_conversation_messages(std::move(conv_id), std::move(msgs)); !res) {
        report_storage_error("save messages", res.error());
      }
    });
  }

  void persist_message_upsert_async(std::string conv_id, std::size_t seq, ChatMessage msg) {
    enqueue_write(
        [this, conv_id = std::move(conv_id), seq, msg = std::move(msg)]() mutable -> async::Awaitable<void> {
          if (auto res = co_await desktop_store->upsert_message(std::move(conv_id), seq, std::move(msg)); !res) {
            report_storage_error("save message", res.error());
          }
        });
  }

  void persist_messages_upsert_async(std::string conv_id, std::vector<IndexedChatMessage> msgs) {
    if (msgs.empty()) {
      return;
    }
    enqueue_write([this, conv_id = std::move(conv_id), msgs = std::move(msgs)]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->upsert_messages(std::move(conv_id), std::move(msgs)); !res) {
        report_storage_error("save messages", res.error());
      }
    });
  }

  bool flush_pending_stream_locked() {
    if (pending_stream_text.empty()) {
      return false;
    }
    if (!pending_stream_conv_id.empty() && !pending_stream_msg_id.empty()) {
      auto& msgs = conv_messages[pending_stream_conv_id];
      for (auto& m : std::views::reverse(msgs)) {
        if (m.id == pending_stream_msg_id) {
          m.text.append(pending_stream_text);
          break;
        }
      }
      if (state.active_conversation_id == pending_stream_conv_id) {
        for (auto& m : std::views::reverse(state.messages)) {
          if (m.id == pending_stream_msg_id) {
            m.text.append(pending_stream_text);
            break;
          }
        }
      }
      state.active_mood = CompanionMood::working;
    }
    pending_stream_text.clear();
    stream_has_published = true;
    last_stream_publish = std::chrono::steady_clock::now();
    return true;
  }

  void flush_pending_stream_now(bool from_timer = false) {
    std::function<void()> wake_cb;
    {
      std::lock_guard lock{mu};
      if (from_timer) {
        stream_flush_scheduled = false;
      }
      if (!flush_pending_stream_locked()) {
        return;
      }
      revision.fetch_add(1U, std::memory_order_release);
      wake_cb = wake;
    }
    if (wake_cb) {
      wake_cb();
    }
  }

  void enqueue_stream_delta(const std::string& conv_id, const std::string& msg_id, std::string_view delta) {
    if (delta.empty()) {
      return;
    }
    std::function<void()> wake_cb;
    std::optional<std::chrono::milliseconds> schedule_delay;
    {
      std::lock_guard lock{mu};
      if (pending_stream_conv_id != conv_id || pending_stream_msg_id != msg_id) {
        static_cast<void>(flush_pending_stream_locked());
        pending_stream_conv_id = conv_id;
        pending_stream_msg_id = msg_id;
      }
      pending_stream_text.append(delta);
      const auto now = std::chrono::steady_clock::now();
      const bool due = !stream_has_published || (now - last_stream_publish) >= kStreamPublishInterval ||
                       pending_stream_text.size() >= kStreamCoalesceMaxBytes;
      if (due) {
        static_cast<void>(flush_pending_stream_locked());
        revision.fetch_add(1U, std::memory_order_release);
        wake_cb = wake;
      } else if (!stream_flush_scheduled && started && strand.has_value()) {
        stream_flush_scheduled = true;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_stream_publish);
        schedule_delay = std::max(std::chrono::milliseconds{1}, kStreamPublishInterval - elapsed);
      }
    }
    if (wake_cb) {
      wake_cb();
    }
    if (schedule_delay.has_value()) {
      const auto delay = *schedule_delay;
      asio::post(*strand, [this, delay]() {
        if (!started || !stream_flush_timer.has_value()) {
          std::lock_guard lock{mu};
          stream_flush_scheduled = false;
          return;
        }
        stream_flush_timer->expires_after(delay);
        stream_flush_timer->async_wait([this](const asio::error_code& ec) {
          if (ec) {
            std::lock_guard lock{mu};
            stream_flush_scheduled = false;
            return;
          }
          flush_pending_stream_now(true);
        });
      });
    }
  }

  void persist_delete_conversation_async(std::string conv_id) {
    enqueue_write([this, conv_id = std::move(conv_id)]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->delete_conversation(std::move(conv_id)); !res) {
        report_storage_error("delete chat", res.error());
      }
    });
  }

  void persist_agent_override_async(AgentOverrideRecord rec) {
    enqueue_write([this, rec = std::move(rec)]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->upsert_agent_override(std::move(rec)); !res) {
        report_storage_error("save agent config", res.error());
      }
    });
  }

  void persist_coding_thread_async(CodingThreadView thread, std::int64_t ts_ms) {
    enqueue_write([this, thread = std::move(thread), ts_ms]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->upsert_coding_thread(std::move(thread), ts_ms); !res) {
        report_storage_error("save thread", res.error());
      }
    });
  }

  void persist_delete_coding_thread_async(std::string id) {
    enqueue_write([this, id = std::move(id)]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->delete_coding_thread(std::move(id)); !res) {
        report_storage_error("delete thread", res.error());
      }
    });
  }

  void persist_usage_event_async(UsageEventRecord rec) {
    enqueue_write([this, rec = std::move(rec)]() mutable -> async::Awaitable<void> {
      if (auto res = co_await desktop_store->insert_usage_event(std::move(rec)); !res) {
        report_storage_error("save usage", res.error());
      }
    });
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

    if (!convs_res) {
      state.storage_error_notice = std::format("Storage error (load chats): {}", convs_res.error().message());
      ++state.storage_error_seq;
    } else if (!msgs_res) {
      state.storage_error_notice = std::format("Storage error (load messages): {}", msgs_res.error().message());
      ++state.storage_error_seq;
    }

    if (agents_res) {
      for (const auto& ov : *agents_res) {
        auto it = std::ranges::find(state.agents, ov.companion, &AgentMemberState::id);
        const MascotAppearance default_app =
            (ov.companion == CompanionId::oran) ? MascotAppearance::lead_default()
                                                : MascotAppearance::from_legacy(ov.companion);
        const MascotAppearance parsed_app =
            ov.appearance_spec.empty() ? default_app : parse_appearance_spec(ov.appearance_spec, default_app);
        if (it == state.agents.end()) {
          const auto& prof = companion_profile(ov.companion);
          state.agents.push_back(AgentMemberState{
              .id = ov.companion,
              .name = ov.display_name.empty() ? std::string{prof.name} : ov.display_name,
              .role_title = std::string{prof.role_title},
              .appearance = parsed_app,
              .status = AgentOnlineStatus::online,
              .assigned_model = ov.assigned_model.empty() ? state.settings.model_name : ov.assigned_model,
              .reasoning_effort = ov.reasoning_effort,
              .handbook_excerpt = ov.handbook_excerpt,
              .current_task = "Ready",
          });
        } else {
          if (!ov.assigned_model.empty()) {
            it->assigned_model = ov.assigned_model;
          }
          it->reasoning_effort = ov.reasoning_effort;
          it->handbook_excerpt = ov.handbook_excerpt;
          if (!ov.display_name.empty()) {
            it->name = ov.display_name;
          }
          if (!ov.appearance_spec.empty()) {
            it->appearance = parsed_app;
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
      state.conversations = std::move(loaded);
      conv_messages.clear();
      conv_team_runs.clear();
      if (msgs_res) {
        conv_messages = std::move(*msgs_res);
      }
      for (const auto& c : state.conversations) {
        auto& list = conv_messages[c.id];
        for (const auto& m : std::views::reverse(list)) {
          if (m.kind == ChatItemKind::parallel_run && m.parallel_run.has_value()) {
            conv_team_runs[c.id] = *m.parallel_run;
            break;
          }
        }
      }
      rebuild_recent_team_members_locked();
      if (!state.conversations.empty()) {
        const auto& first = state.conversations.front();
        state.active_conversation_id = first.id;
        if (first.avatar_companion.has_value()) {
          state.lead_companion = *first.avatar_companion;
        }
        sync_active_conversation_views_locked(first.id);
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
    for (auto& [cid, run] : conv_team_runs) {
      if (resolve_parallel_run_approval(run, approval_id, allow)) {
        updated = true;
        if (cid == state.active_conversation_id) {
          state.active_team_run = run;
        }
      }
    }
    if (resolve_parallel_run_approval(state.messages, approval_id, allow)) {
      updated = true;
    }
    if (state.active_team_run.has_value() && resolve_parallel_run_approval(*state.active_team_run, approval_id, allow)) {
      updated = true;
    }
    if (updated) {
      rebuild_recent_team_members_locked();
    }
    return updated;
  }

  void sync_active_conversation_views_locked(const std::string& conv_id) {
    if (const auto it = conv_messages.find(conv_id); it != conv_messages.end()) {
      state.messages = it->second;
    } else {
      state.messages.clear();
    }
    if (const auto it = conv_session_context.find(conv_id); it != conv_session_context.end()) {
      state.active_session_context = it->second;
    } else {
      state.active_session_context = SessionContextView{};
    }
    if (const auto it = conv_recalled_notes.find(conv_id); it != conv_recalled_notes.end()) {
      state.recalled_notes = it->second;
    } else {
      state.recalled_notes.clear();
    }
    if (const auto it = conv_touched_files.find(conv_id); it != conv_touched_files.end()) {
      state.touched_files = it->second;
    } else {
      state.touched_files.clear();
    }
    if (const auto it = conv_team_runs.find(conv_id); it != conv_team_runs.end()) {
      state.active_team_run = it->second;
    } else {
      state.active_team_run.reset();
    }
  }

  void refresh_session_context_async(std::string conv_id, std::string session_id_hex, CompanionId lead) {
    if (!started || showcase_pinned || !assembly.has_value() || runtime == nullptr || !strand.has_value()) {
      return;
    }
    const auto parsed = core::parse_turn_id_hex(session_id_hex);
    if (!parsed) {
      return;
    }
    asio::co_spawn(
        *strand,
        [this, conv_id = std::move(conv_id), sid = *parsed, lead]() -> async::Awaitable<void> {
          auto res = co_await bootstrap::inspect_session(*assembly,
                                                         sid,
                                                         std::string{companion_profile(lead).key},
                                                         runtime->cpu_executor());
          if (!res) {
            co_return;
          }
          StateWrite lock{*this};
          if (showcase_pinned) {
            co_return;
          }
          SessionContextView view = conv_session_context[conv_id];
          view.saved_messages = res->saved_messages.value_or(0);
          view.summarized_messages = res->summarized_messages;
          if (res->last_turn.has_value()) {
            view.last_input_tokens =
                static_cast<std::uint64_t>(std::max<std::int64_t>(0, res->last_turn->input_tokens));
            view.last_output_tokens =
                static_cast<std::uint64_t>(std::max<std::int64_t>(0, res->last_turn->output_tokens));
            view.last_cache_read_tokens =
                static_cast<std::uint64_t>(std::max<std::int64_t>(0, res->last_turn->cache_read_tokens));
            if (!res->last_turn->model.empty()) {
              view.last_model = res->last_turn->model;
            }
          }
          view.valid = true;
          conv_session_context[conv_id] = view;
          if (state.active_conversation_id == conv_id) {
            state.active_session_context = std::move(view);
          }
        },
        asio::detached);
  }

  /// Projects the live `BackgroundTasks` team board for `(session_id, lead)` onto the conversation timeline.
  /// Must be called on `*strand`.
  void sync_team_board_on_strand(const std::string& conv_id, const std::string& session_id_hex, CompanionId lead) {
    if (!background_tasks || !background_tasks->teams_enabled() || conv_id.empty()) {
      return;
    }
    const auto parsed = core::parse_turn_id_hex(session_id_hex);
    if (!parsed) {
      return;
    }
    const bootstrap::TaskOwner owner{
        .session_id = *parsed,
        .scope_key = std::string{bridge_detail::kPersonalScopeKey},
        .agent_key = std::string{companion_profile(lead).key},
        .identity = "owner",
    };
    auto team_res = background_tasks->get_team(owner);
    if (!team_res || (team_res->members.empty() && team_res->tasks.empty())) {
      return;
    }
    const bootstrap::TeamSnapshot& team = *team_res;
    std::vector<TeamMemberProjection> projected_members;
    projected_members.reserve(team.members.size());
    for (const auto& m : team.members) {
      projected_members.push_back(TeamMemberProjection{
          .name = m.name,
          .role = m.role,
          .avatar = m.avatar,
          .color = m.color,
          .accessory = m.accessory,
          .behavior = m.behavior,
          .instructions = m.instructions,
          .tools = m.tools,
      });
    }
    std::vector<TeamTaskProjection> projected;
    projected.reserve(team.tasks.size());
    for (const auto& t : team.tasks) {
      RunStepStatus st = RunStepStatus::pending;
      std::string label = "Waiting on dependencies";
      switch (t.state) {
        case bootstrap::TeamTaskState::waiting:
          st = RunStepStatus::pending;
          label = "Waiting on dependencies";
          break;
        case bootstrap::TeamTaskState::queued:
          st = RunStepStatus::pending;
          label = "Queued";
          break;
        case bootstrap::TeamTaskState::running:
          st = RunStepStatus::running;
          label = "Working";
          break;
        case bootstrap::TeamTaskState::in_review:
          st = RunStepStatus::waiting_approval;
          label = "In leader review";
          break;
        case bootstrap::TeamTaskState::accepted:
          st = RunStepStatus::done;
          label = "Accepted";
          break;
        case bootstrap::TeamTaskState::failed:
          st = RunStepStatus::failed;
          label = "Failed";
          break;
        case bootstrap::TeamTaskState::cancelling:
          st = RunStepStatus::running;
          label = "Cancelling";
          break;
        case bootstrap::TeamTaskState::cancelled:
          st = RunStepStatus::failed;
          label = "Cancelled";
          break;
      }
      std::string explicit_avatar;
      for (const auto& m : team.members) {
        if (m.name == t.member) {
          explicit_avatar = m.avatar;
          break;
        }
      }
      projected.push_back(TeamTaskProjection{
          .key = t.key,
          .member = t.member,
          .companion = avatar_for_dynamic_name(t.member, explicit_avatar),
          .status = st,
          .status_label = std::move(label),
          .report = t.report,
          .feedback = t.feedback,
          .depends_on = t.depends_on,
          .attempt = t.attempt,
      });
    }

    const auto now = bridge_detail::now_ms();
    const float elapsed_sec =
        active_turn_start_ms > 0 ? static_cast<float>(std::max<std::int64_t>(100, now - active_turn_start_ms)) / 1000.0F
                                 : 0.5F;
    const auto ts_label = bridge_detail::format_clock_12h(now);

    std::optional<IndexedChatMessage> team_msg_to_persist;
    {
      StateWrite lock{*this};
      if (showcase_pinned) {
        return;
      }
      const auto tool_cnt =
          static_cast<std::uint32_t>(std::ranges::count_if(state.computer.recent_tools, [&](const ToolExecutionEntry& e) {
            return e.conversation_id == conv_id;
          }));
      const auto& sc = conv_session_context[conv_id];
      const std::uint64_t tok = sc.last_input_tokens + sc.last_output_tokens + sc.last_cache_read_tokens;

      ParallelRunView run = project_team_to_parallel_run(team.team_id,
                                                         team.goal,
                                                         team.stopped,
                                                         projected,
                                                         tool_cnt,
                                                         tok,
                                                         elapsed_sec,
                                                         projected_members);
      const std::string msg_id = run.id;
      const std::string phase = run.phase;
      const std::string query = run.query;
      const auto member_cnt = static_cast<std::uint32_t>(std::max(run.members.size(), run.branches.size()));

      conv_team_runs[conv_id] = run;
      rebuild_recent_team_members_locked();
      auto& msgs = conv_messages[conv_id];
      auto it = std::ranges::find(msgs, msg_id, &ChatMessage::id);
      std::size_t touched_seq = msgs.size();
      if (it != msgs.end()) {
        touched_seq = static_cast<std::size_t>(it - msgs.begin());
        it->streaming = (phase == "working" || phase == "planning");
        it->status = phase;
        it->turns_count = member_cnt;
        it->tool_summary = std::format("{} specialists", member_cnt);
        it->parallel_run = run;
      } else {
        auto insert_pos =
            !active_turn_msg_id.empty()
                ? std::ranges::find_if(msgs, [&](const ChatMessage& m) { return m.id == active_turn_msg_id; })
                : msgs.end();
        touched_seq = static_cast<std::size_t>(insert_pos - msgs.begin());
        msgs.insert(insert_pos,
                    ChatMessage{
                        .id = msg_id,
                        .is_user = false,
                        .speaker = lead,
                        .text = query,
                        .streaming = (phase == "working" || phase == "planning"),
                        .kind = ChatItemKind::parallel_run,
                        .created_at_ms = now,
                        .timestamp_label = ts_label,
                        .tool_name = "Agent team",
                        .tool_summary = std::format("{} specialists", member_cnt),
                        .turns_count = member_cnt,
                        .status = phase,
                        .parallel_run = run,
                    });
      }
      if (state.active_conversation_id == conv_id) {
        state.active_team_run = std::move(run);
        state.messages = msgs;
      }
      if (active_turn_msg_id.empty() && can_persist_locked() && touched_seq < msgs.size()) {
        team_msg_to_persist = IndexedChatMessage{.seq = touched_seq, .message = msgs[touched_seq]};
      }
    }
    if (team_msg_to_persist.has_value()) {
      persist_message_upsert_async(conv_id, team_msg_to_persist->seq, std::move(team_msg_to_persist->message));
    }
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
              std::string turn_sid;
              CompanionId turn_lead = CompanionId::oran;
              {
                std::lock_guard lock{mu};
                turn_sid = active_turn_session_id;
                turn_lead = active_turn_lead;
              }
              CompanionId requester = bridge_detail::companion_from_agent_key(ask->who.agent_key, turn_lead);
              std::string requester_name{companion_profile(requester).name};
              std::optional<MascotAppearance> requester_appearance;
              {
                std::lock_guard lock{mu};
                for (const auto& a : state.agents) {
                  if (a.id == requester) {
                    if (!a.name.empty()) {
                      requester_name = a.name;
                    }
                    requester_appearance = a.appearance;
                    break;
                  }
                }
              }
              if (background_tasks && !turn_sid.empty()) {
                if (const auto parsed_sid = core::parse_turn_id_hex(turn_sid)) {
                  const bootstrap::TaskOwner owner{
                      .session_id = *parsed_sid,
                      .scope_key = std::string{bridge_detail::kPersonalScopeKey},
                      .agent_key = std::string{companion_profile(turn_lead).key},
                      .identity = "owner",
                  };
                  if (auto team_res = background_tasks->get_team(owner)) {
                    for (const auto& m : team_res->members) {
                      if (m.agent_key == ask->who.agent_key || m.name == ask->who.agent_key) {
                        requester_name = m.name;
                        const MascotAppearance app =
                            appearance_for_dynamic_name(m.name, m.avatar, m.color, m.accessory, m.behavior);
                        requester = app.shape;
                        requester_appearance = app;
                        break;
                      }
                    }
                  }
                }
              }
              const std::string_view safe_input =
                  ask->redacted_input_json.has_value() ? std::string_view{*ask->redacted_input_json}
                                                       : std::string_view{ask->input_json};
              const std::string target = bridge_detail::summarize_target(ask->tool_name, safe_input);
              const std::string input_preview = bridge_detail::format_approval_preview(ask->tool_name, safe_input);

              auto timer = std::make_shared<asio::steady_timer>(*strand);
              timer->expires_at(std::chrono::steady_clock::time_point::max());
              {
                StateWrite lock{*this};
                approval_gates[aid] = ApprovalGate{.timer = timer, .decision = std::nullopt};
                state.active_mood = CompanionMood::guarding;
                state.status_line = std::format("{} is waiting for approval", requester_name);
                state.waiting_agent_banner = std::format("{} is waiting for approval", requester_name);
                for (auto& a : state.agents) {
                  if (a.id == requester) {
                    a.status = AgentOnlineStatus::waiting;
                    a.current_task = std::format("Awaiting approval: {}", ask->tool_name);
                  }
                }
                state.pending_approvals.push_back(PendingApprovalView{
                    .id = aid,
                    .action_name = ask->tool_name,
                    .target = target,
                    .reason = ask->decision_reason,
                    .input_preview = input_preview,
                    .requester = requester,
                    .requester_name = requester_name,
                    .requester_appearance = requester_appearance,
                    .conversation_id = active_turn_conv_id,
                });
                state.pending_approval = state.pending_approvals.front();
                ++state.attention_seq;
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
                std::erase_if(state.pending_approvals, [&](const PendingApprovalView& p) { return p.id == aid; });
                if (!state.pending_approvals.empty()) {
                  state.pending_approval = state.pending_approvals.front();
                  const std::string next_name = state.pending_approval->requester_name.empty()
                                                    ? std::string{companion_profile(state.pending_approval->requester).name}
                                                    : state.pending_approval->requester_name;
                  state.waiting_agent_banner = std::format("{} is waiting for approval", next_name);
                  state.active_mood = CompanionMood::guarding;
                  state.status_line = state.waiting_agent_banner;
                } else {
                  state.pending_approval.reset();
                  state.waiting_agent_banner.clear();
                  state.active_mood = CompanionMood::working;
                  state.status_line = approved ? "Approved, continuing…" : "Action declined";
                }
                static_cast<void>(resolve_parallel_runs_locked(aid, approved));
                for (auto& a : state.agents) {
                  if (a.id == requester) {
                    a.status = state.pending_approvals.empty() ? AgentOnlineStatus::online : AgentOnlineStatus::waiting;
                    a.current_task = approved ? "Approved workspace action" : "Blocked unapproved action";
                  }
                }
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
              if (ev == hook::Event::memory_read_after) {
                if (const auto* mr = std::get_if<hook::MemoryReadPayload>(payload.get()); mr != nullptr) {
                  StateWrite lock{*this};
                  if (!showcase_pinned && !active_turn_conv_id.empty()) {
                    auto& recalled = conv_recalled_notes[active_turn_conv_id];
                    for (const auto& hit : mr->hits) {
                      if (hit.record.id.empty() && hit.record.title.empty()) {
                        continue;
                      }
                      const std::string scope =
                          hit.record.scope_key.contains("shared") ? std::string{"shared"} : std::string{"personal"};
                      auto it = std::ranges::find_if(recalled, [&](const RecalledMemoryHit& r) {
                        return !hit.record.id.empty() ? (r.id == hit.record.id) : (r.title == hit.record.title);
                      });
                      if (it != recalled.end()) {
                        it->score = std::max(it->score, hit.score);
                        if (mr->source == "MemoryRecall") {
                          it->source = mr->source;
                        }
                      } else {
                        recalled.push_back(RecalledMemoryHit{
                            .id = hit.record.id,
                            .title = hit.record.title.empty() ? hit.record.id : hit.record.title,
                            .scope = scope,
                            .source = mr->source,
                            .score = hit.score,
                        });
                      }
                    }
                    std::ranges::stable_sort(recalled, [](const RecalledMemoryHit& a, const RecalledMemoryHit& b) {
                      return a.score > b.score;
                    });
                    if (recalled.size() > 16U) {
                      recalled.resize(16U);
                    }
                    if (state.active_conversation_id == active_turn_conv_id) {
                      state.recalled_notes = recalled;
                    }
                  }
                }
                co_return;
              }

              if (ev == hook::Event::memory_write_after || ev == hook::Event::memory_forget) {
                co_await refresh_memory_and_reminders();
                co_return;
              }

              if (ev == hook::Event::tool_before) {
                if (const auto* tb = std::get_if<hook::ToolBeforePayload>(payload.get()); tb != nullptr) {
                  const auto target = bridge_detail::summarize_target(tb->tool_name, tb->input_json);
                  const auto diff_excerpt = bridge_detail::extract_file_diff_excerpt(tb->tool_name, tb->input_json);
                  const auto now = bridge_detail::now_ms();
                  const auto ts_label = bridge_detail::format_clock_12h(now);
                  StateWrite lock{*this};
                  const auto who = bridge_detail::companion_from_agent_key(tb->who.agent_key, active_turn_lead);
                  const auto tool_entry_id = bridge_detail::make_id();
                  ++state.computer.total_tool_calls;
                  state.computer.recent_tools.insert(state.computer.recent_tools.begin(),
                                                     ToolExecutionEntry{
                                                         .id = tool_entry_id,
                                                         .tool_name = tb->tool_name,
                                                         .target = target,
                                                         .status = "running",
                                                         .output_excerpt = {},
                                                         .diff_excerpt = diff_excerpt,
                                                         .duration_ms = 0U,
                                                         .time_label = ts_label,
                                                         .agent = who,
                                                         .conversation_id = active_turn_conv_id,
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
                  std::string trace_msg_id;
                  if (!active_turn_conv_id.empty() && !active_turn_msg_id.empty()) {
                    trace_msg_id = bridge_detail::make_id();
                    auto& msgs = conv_messages[active_turn_conv_id];
                    auto insert_pos =
                        std::ranges::find_if(msgs, [&](const ChatMessage& m) { return m.id == active_turn_msg_id; });
                    msgs.insert(insert_pos,
                                ChatMessage{
                                    .id = trace_msg_id,
                                    .is_user = false,
                                    .speaker = who,
                                    .text = {},
                                    .streaming = true,
                                    .kind = ChatItemKind::tool_trace,
                                    .created_at_ms = now,
                                    .timestamp_label = ts_label,
                                    .tool_name = tb->tool_name,
                                    .tool_summary = target,
                                    .diff_excerpt = diff_excerpt,
                                    .status = "running",
                                });
                    if (state.active_conversation_id == active_turn_conv_id) {
                      state.messages = msgs;
                    }
                  }
                  std::size_t thread_step_index = std::string::npos;
                  if (!active_turn_thread_id.empty()) {
                    const float start_sec =
                        static_cast<float>(std::max<std::int64_t>(0, now - active_turn_start_ms)) / 1000.0F;
                    for (auto& th : state.coding_threads) {
                      if (th.id == active_turn_thread_id) {
                        thread_step_index = th.trace_steps.size();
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
                  inflight_tools.push_back(InflightTool{
                      .started_at = tb->started_at,
                      .tool_name = tb->tool_name,
                      .agent_key = tb->who.agent_key,
                      .tool_entry_id = tool_entry_id,
                      .trace_msg_id = std::move(trace_msg_id),
                      .conv_id = active_turn_conv_id,
                      .thread_id = active_turn_thread_id,
                      .diff_excerpt = diff_excerpt,
                      .thread_step_index = thread_step_index,
                  });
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
                  {
                    StateWrite lock{*this};
                    const auto who = bridge_detail::companion_from_agent_key(ta->who.agent_key, active_turn_lead);
                    const std::string status_str =
                        ta->succeeded ? "done" : (ta->error_kind == "permission_denied" ? "denied" : "error");

                    // Correlate with tool_before via (started_at, tool_name, agent_key) so concurrent
                    // invocations of the same tool never misattribute durations or outputs.
                    std::optional<InflightTool> matched;
                    auto match_it = inflight_tools.end();
                    if (ta->started_at != core::Time::epoch()) {
                      match_it = std::ranges::find_if(inflight_tools, [&](const InflightTool& t) {
                        return t.started_at == ta->started_at && t.tool_name == ta->tool_name &&
                               t.agent_key == ta->who.agent_key;
                      });
                    }
                    if (match_it == inflight_tools.end()) {
                      match_it = std::ranges::find_if(inflight_tools, [&](const InflightTool& t) {
                        return t.tool_name == ta->tool_name && t.agent_key == ta->who.agent_key;
                      });
                    }
                    if (match_it != inflight_tools.end()) {
                      matched = std::move(*match_it);
                      inflight_tools.erase(match_it);
                    }

                    auto it = matched.has_value()
                                  ? std::ranges::find_if(
                                        state.computer.recent_tools,
                                        [&](const ToolExecutionEntry& e) { return e.id == matched->tool_entry_id; })
                                  : std::ranges::find_if(state.computer.recent_tools, [&](const ToolExecutionEntry& e) {
                                      return e.tool_name == ta->tool_name && e.status == "running";
                                    });
                    if (it != state.computer.recent_tools.end()) {
                      it->status = status_str;
                      it->duration_ms = dur_ms;
                      it->output_excerpt = excerpt;
                    } else {
                      state.computer.recent_tools.insert(
                          state.computer.recent_tools.begin(),
                          ToolExecutionEntry{
                              .id = bridge_detail::make_id(),
                              .tool_name = ta->tool_name,
                              .target = target,
                              .status = status_str,
                              .output_excerpt = excerpt,
                              .diff_excerpt = bridge_detail::extract_file_diff_excerpt(ta->tool_name, ta->input_json),
                              .duration_ms = dur_ms,
                              .time_label = bridge_detail::format_clock_12h(now),
                              .agent = who,
                              .conversation_id = active_turn_conv_id,
                          });
                      if (state.computer.recent_tools.size() > bridge_detail::kMaxRecentTools) {
                        state.computer.recent_tools.resize(bridge_detail::kMaxRecentTools);
                      }
                    }

                    const std::string& trace_conv =
                        (matched && !matched->conv_id.empty()) ? matched->conv_id : active_turn_conv_id;
                    if (!trace_conv.empty()) {
                      auto& msgs = conv_messages[trace_conv];
                      if (matched && !matched->trace_msg_id.empty()) {
                        for (auto& m : std::views::reverse(msgs)) {
                          if (m.id == matched->trace_msg_id) {
                            m.status = status_str;
                            m.streaming = false;
                            m.latency_ms = dur_ms;
                            m.tool_output = excerpt;
                            break;
                          }
                        }
                      } else {
                        for (auto& m : std::views::reverse(msgs)) {
                          if (m.kind == ChatItemKind::tool_trace && m.tool_name == ta->tool_name &&
                              m.status == "running") {
                            m.status = status_str;
                            m.streaming = false;
                            m.latency_ms = dur_ms;
                            m.tool_output = excerpt;
                            break;
                          }
                        }
                      }
                      if (state.active_conversation_id == trace_conv) {
                        state.messages = msgs;
                      }
                    }

                    const std::string& step_thread =
                        (matched && !matched->thread_id.empty()) ? matched->thread_id : active_turn_thread_id;
                    if (!step_thread.empty()) {
                      const float done_sec =
                          static_cast<float>(std::max<std::int64_t>(0, now - active_turn_start_ms)) / 1000.0F;
                      for (auto& th : state.coding_threads) {
                        if (th.id == step_thread) {
                          if (matched && matched->thread_step_index < th.trace_steps.size()) {
                            auto& st = th.trace_steps[matched->thread_step_index];
                            st.status = ta->succeeded ? RunStepStatus::done : RunStepStatus::failed;
                            st.done_offset_sec = std::max(st.start_offset_sec + 0.05F, done_sec);
                          } else {
                            for (auto& st : std::views::reverse(th.trace_steps)) {
                              if (st.status == RunStepStatus::running) {
                                st.status = ta->succeeded ? RunStepStatus::done : RunStepStatus::failed;
                                st.done_offset_sec = std::max(st.start_offset_sec + 0.05F, done_sec);
                                break;
                              }
                            }
                          }
                          break;
                        }
                      }
                    }

                    if (ta->succeeded && !trace_conv.empty() &&
                        (ta->tool_name == "FileEdit" || ta->tool_name == "FileWrite") && !target.empty()) {
                      auto& files = conv_touched_files[trace_conv];
                      const std::string diff =
                          (matched && !matched->diff_excerpt.empty())
                              ? matched->diff_excerpt
                              : bridge_detail::extract_file_diff_excerpt(ta->tool_name, ta->input_json);
                      TouchedFileEntry entry{
                          .rel_path = target,
                          .action = ta->tool_name == "FileEdit" ? std::string{"edit"} : std::string{"write"},
                          .diff_excerpt = diff,
                          .agent = who,
                          .time_label = bridge_detail::format_clock_12h(now),
                      };
                      std::erase_if(files, [&](const TouchedFileEntry& f) { return f.rel_path == entry.rel_path; });
                      files.insert(files.begin(), std::move(entry));
                      if (files.size() > 32U) {
                        files.resize(32U);
                      }
                      if (state.active_conversation_id == trace_conv) {
                        state.touched_files = files;
                      }
                    }
                  }
                  if (ta->tool_name.starts_with("Team") || ta->tool_name == "AgentRun") {
                    std::string team_conv;
                    std::string team_sid;
                    CompanionId team_lead = CompanionId::oran;
                    {
                      std::lock_guard lock{mu};
                      team_conv = active_turn_conv_id;
                      team_sid = active_turn_session_id;
                      team_lead = active_turn_lead;
                    }
                    sync_team_board_on_strand(team_conv, team_sid, team_lead);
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
                    const auto who = bridge_detail::companion_from_agent_key(pr->who.agent_key, active_turn_lead);
                    if (!active_turn_conv_id.empty() && (!pr->served_profile.empty() || !pr->served_model.empty())) {
                      auto& sc = conv_session_context[active_turn_conv_id];
                      if (!pr->served_profile.empty()) {
                        sc.served_profile = pr->served_profile;
                      }
                      if (!pr->served_model.empty()) {
                        sc.last_model = pr->served_model;
                      }
                      if (state.active_conversation_id == active_turn_conv_id) {
                        state.active_session_context = sc;
                      }
                    }
                    if (total_tok > 0U) {
                      // Turns driven by a coding thread count entirely toward the hatched "Coding threads" series.
                      const bool is_thread_turn = !active_turn_thread_id.empty();
                      UsageEventRecord rec{
                          .timestamp_ms = ts,
                          .companion = who,
                          .tokens = is_thread_turn ? 0U : total_tok,
                          .hatched_tokens = is_thread_turn ? total_tok : 0U,
                          .cost_usd = is_thread_turn ? 0.0 : cost,
                          .hatched_cost_usd = is_thread_turn ? cost : 0.0,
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
        {hook::Event::memory_read_after,
         hook::Event::memory_write_after,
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
