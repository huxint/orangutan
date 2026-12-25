#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <asio/cancellation_signal.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>

#include <oran/async.hpp>
#include <oran/bootstrap.hpp>
#include <oran/config.hpp>
#include <oran/core/time.hpp>
#include <oran/storage/pool.hpp>

#include "local_provider.hpp"
#include "model/agent_bridge.hpp"
#include "model/bridge_format.hpp"
#include "model/desktop_store.hpp"
#include "model/parallel_run_ops.hpp"
#include "model/showcase_fixtures.hpp"
#include "reminders.hpp"

namespace orangutan::vkui {
namespace bridge_detail {

[[nodiscard]] TokenUsageSnapshot build_usage_snapshot(std::int64_t now_epoch_ms,
                                                      const std::vector<UsageEventRecord>& events);
[[nodiscard]] std::vector<UsageEventRecord> generate_showcase_usage_events(std::int64_t now_epoch_ms);
[[nodiscard]] std::vector<WorkspaceFileEntry> scan_workspace_entries(const std::filesystem::path& root);
[[nodiscard]] std::vector<StorageFileInfo> collect_storage_files(const std::filesystem::path& state_dir);
void populate_config_settings(const config::Config& cfg, const provider::Route& active_route, DesktopSettingsView& dst);
[[nodiscard]] provider::Route
resolve_route_for_model(const config::Config& cfg, provider::Route base, std::string_view model);

template <typename T, typename Fn>
void cow_update(SharedVec<T>& slice, Fn&& fn) {
  auto next = slice.copy_vec();
  std::forward<Fn>(fn)(next);
  slice = SharedVec<T>::from(std::move(next));
}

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

  /// Scoped write lock over `state`. Flushes pending stream chunks on entry and bumps `revision`
  /// + notifies `wake` on destruction unless `cancel()` was called with no flushed stream text.
  struct StateWrite {
    Impl& impl;
    std::unique_lock<std::mutex> lock;
    bool flushed_stream{false};
    bool committed{true};

    explicit StateWrite(Impl& target) : impl{target}, lock{target.mu} {
      flushed_stream = impl.flush_pending_stream_locked();
    }
    StateWrite(const StateWrite&) = delete;
    StateWrite& operator=(const StateWrite&) = delete;

    void cancel() noexcept {
      committed = false;
    }

    ~StateWrite() {
      if (!committed && !flushed_stream) {
        return;
      }
      impl.revision.fetch_add(1U, std::memory_order_release);
      std::function<void()> cb = impl.wake;
      lock.unlock();
      if (cb) {
        cb();
      }
    }
  };

  /// RAII counter tracking an active turn coroutine until exit on `*strand`.
  struct ActiveTurnGuard {
    Impl* owner{nullptr};
    explicit ActiveTurnGuard(Impl& impl) noexcept : owner{&impl} {}
    ActiveTurnGuard(const ActiveTurnGuard&) = delete;
    ActiveTurnGuard& operator=(const ActiveTurnGuard&) = delete;
    ~ActiveTurnGuard();
  };

  /// RAII counter tracking an enqueued persistence operation until commit.
  struct PendingWriteToken {
    Impl* owner{nullptr};
    explicit PendingWriteToken(Impl& impl) noexcept;
    PendingWriteToken(const PendingWriteToken&) = delete;
    PendingWriteToken& operator=(const PendingWriteToken&) = delete;
    PendingWriteToken(PendingWriteToken&& other) noexcept : owner{std::exchange(other.owner, nullptr)} {}
    PendingWriteToken& operator=(PendingWriteToken&& other) noexcept;
    ~PendingWriteToken() {
      release();
    }
    void release() noexcept;
  };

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

  struct QueuedTurn {
    std::string conv_id{};
    std::string text{};
    std::string quoted_sender{};
    std::string quoted_text{};
    std::vector<std::string> attached_files{};
  };

  struct PreparedTurn {
    std::string conv_id{};
    std::string conv_session_id{};
    bool is_dm_conv{false};
    std::string assistant_msg_id{};
    std::size_t turn_start_assistant_seq{0U};
    std::string linked_thread_id{};
    std::string text{};
    std::string quoted_sender{};
    std::string quoted_text{};
    std::vector<std::string> clean_attachments{};
    CompanionId lead{CompanionId::oran};
    std::int64_t turn_start_ms{0};
    std::shared_ptr<asio::cancellation_signal> cancel{};
    std::shared_ptr<ActiveTurnGuard> turn_guard{};
    std::optional<ConversationSummary> conv_to_persist{};
    std::optional<std::vector<ChatMessage>> msgs_to_replace{};
    std::vector<IndexedChatMessage> msgs_to_upsert{};
  };

  struct ApprovalGate {
    std::shared_ptr<asio::steady_timer> timer;
    std::optional<bool> decision;
  };

  struct PendingWrite {
    std::move_only_function<async::Awaitable<void>()> op;
    std::shared_ptr<PendingWriteToken> token;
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

  std::unordered_map<std::string, SharedVec<ChatMessage>> conv_messages;
  std::unordered_map<std::string, SessionContextView> conv_session_context;
  std::unordered_map<std::string, SharedVec<RecalledMemoryHit>> conv_recalled_notes;
  std::unordered_map<std::string, SharedVec<TouchedFileEntry>> conv_touched_files;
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

  std::vector<InflightTool> inflight_tools;
  std::deque<QueuedTurn> queued_turns;
  std::unordered_map<std::string, ApprovalGate> approval_gates;

  std::atomic<bool> started{false};
  std::atomic<bool> stopping{false};
  std::atomic<bool> active_turn_cancelled{false};
  std::size_t active_turns{0U};
  std::shared_ptr<asio::steady_timer> turn_done_waiter;
  bool showcase_pinned{false};

  std::mutex write_drain_mu;
  std::condition_variable write_drain_cv;
  std::size_t pending_db_writes{0U};

  std::deque<PendingWrite> write_queue;  ///< Strand-only FIFO of desktop persistence writes.
  bool write_draining{false};            ///< Strand-only: a drainer coroutine is active.

  // Persistence & refresh (`agent_bridge_persistence.cpp`)
  void drain_pending_writes(std::chrono::milliseconds timeout = std::chrono::milliseconds{2000});
  [[nodiscard]] bool can_persist_locked() const noexcept;
  void enqueue_write(std::move_only_function<async::Awaitable<void>()> op);
  async::Awaitable<void> drain_write_queue();
  void report_storage_error(std::string_view context, const core::Error& err);
  void persist_conversation_async(ConversationSummary conv, std::int64_t ts_ms);
  void persist_messages_async(std::string conv_id, std::vector<ChatMessage> msgs);
  void persist_message_upsert_async(std::string conv_id, std::size_t seq, ChatMessage msg);
  void persist_messages_upsert_async(std::string conv_id, std::vector<IndexedChatMessage> msgs);
  void persist_delete_conversation_async(std::string conv_id);
  void persist_agent_override_async(AgentOverrideRecord rec);
  void persist_coding_thread_async(CodingThreadView thread, std::int64_t ts_ms);
  void persist_delete_coding_thread_async(std::string id);
  void persist_usage_event_async(UsageEventRecord rec);
  async::Awaitable<void> load_persisted_state();
  async::Awaitable<void> refresh_memory_notes_on_cpu();
  async::Awaitable<void> refresh_reminders_on_cpu();
  async::Awaitable<void> refresh_routines_on_cpu();
  async::Awaitable<void> refresh_memory_notes();
  async::Awaitable<void> refresh_reminders();
  async::Awaitable<void> refresh_routines();
  async::Awaitable<void> refresh_all_personal_stores();
  async::Awaitable<void> run_reminder_poller(std::shared_ptr<asio::cancellation_signal> cancel);
  void refresh_session_context_async(std::string conv_id, std::string session_id_hex, CompanionId lead);

  // Streaming, view projections, team board & hooks (`agent_bridge_hooks.cpp`)
  void sync_queued_prompts_locked();
  void rebuild_recent_team_members_locked();
  void sync_agent_totals_locked();
  void rebuild_usage_locked(std::int64_t ts_ms);
  bool resolve_parallel_runs_locked(std::string_view approval_id, bool allow);
  void sync_active_conversation_views_locked(const std::string& conv_id);
  bool flush_pending_stream_locked();
  void flush_pending_stream_now(bool from_timer = false);
  void enqueue_stream_delta(const std::string& conv_id, const std::string& msg_id, std::string_view delta);
  void sync_team_board_on_strand(const std::string& conv_id, const std::string& session_id_hex, CompanionId lead);
  void wire_hooks();

  // Turn lifecycle (`agent_bridge.cpp`)
  [[nodiscard]] PreparedTurn begin_turn_locked(std::string text,
                                               std::string quoted_sender,
                                               std::string quoted_text,
                                               std::vector<std::string> attached_files,
                                               std::string linked_thread_id,
                                               bool append_user_message,
                                               std::string target_conversation_id);
  void dispatch_prepared_turn(AgentBridge& bridge, PreparedTurn prepared);
  void launch_next_queued_turn(AgentBridge& bridge);

  template <typename Fn>
  void mutate_conv_messages_locked(const std::string& conv_id, Fn&& fn) {
    auto& slot = conv_messages[conv_id];
    auto next = slot.copy_vec();
    std::forward<Fn>(fn)(next);
    slot = SharedVec<ChatMessage>::from(std::move(next));
    if (state.active_conversation_id == conv_id) {
      state.messages = slot;
    }
  }
};

}  // namespace orangutan::vkui
