#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <oran/async/awaitable_fwd.hpp>
#include <oran/core/result.hpp>
#include <oran/storage/pool.hpp>

#include "model/types.hpp"

namespace orangutan::vkui {

/// Persisted per-turn token & cost telemetry point used to rebuild 24h/7d/30d charts.
struct UsageEventRecord {
  std::int64_t timestamp_ms{0};
  CompanionId companion{CompanionId::oran};
  std::uint64_t tokens{0};
  std::uint64_t hatched_tokens{0};
  double cost_usd{0.0};
  double hatched_cost_usd{0.0};
};

/// Persisted per-companion model, reasoning effort, custom name, appearance, and instruction override.
struct AgentOverrideRecord {
  CompanionId companion{CompanionId::oran};
  std::string assigned_model{};
  ReasoningEffort reasoning_effort{ReasoningEffort::high};
  std::string handbook_excerpt{};
  std::string display_name{};
  std::string appearance_spec{};
};

/// Sequence-indexed chat message for incremental upserts in `desktop_messages`.
struct IndexedChatMessage {
  std::size_t seq{0U};
  ChatMessage message{};
};

/// Maximum number of usage telemetry rows returned by `DesktopStore::list_usage_events`.
inline constexpr std::size_t kMaxListedUsageEvents = 4096U;

/// Retention window kept by `DesktopStore::insert_usage_event` when pruning stale rows (90 days).
inline constexpr std::int64_t kUsageEventRetentionMs = 90LL * 24LL * 60LL * 60LL * 1000LL;

/// Durable SQLite persistence for desktop conversations, timelines, routines,
/// per-agent overrides, coding threads, and usage history inside `personal.db`.
/// Shares the non-owning `storage::Pool` alongside `personal::ReminderStore`
/// without altering `personal_reminders` or `desktop_routines` schemas.
class DesktopStore {
public:
  explicit DesktopStore(storage::Pool& pool) noexcept;

  [[nodiscard]] async::Awaitable<core::Result<void>> migrate();

  // Routines (preserves existing `desktop_routines` table schema)
  [[nodiscard]] async::Awaitable<core::Result<std::vector<RoutineView>>> list_routines();
  [[nodiscard]] async::Awaitable<core::Result<void>> upsert_routine(RoutineView item, std::int64_t created_at_ms);
  [[nodiscard]] async::Awaitable<core::Result<void>> update_routine_enabled(std::string id, bool enabled);
  [[nodiscard]] async::Awaitable<core::Result<void>>
  update_routine_last_run(std::string id, std::string last_run_label, std::int64_t last_run_at_ms = 0);
  [[nodiscard]] async::Awaitable<core::Result<void>> delete_routine(std::string id);

  // Conversations & timeline messages
  [[nodiscard]] async::Awaitable<core::Result<std::vector<ConversationSummary>>> list_conversations();
  [[nodiscard]] async::Awaitable<core::Result<void>> upsert_conversation(ConversationSummary conv,
                                                                         std::int64_t updated_at_ms);
  [[nodiscard]] async::Awaitable<core::Result<void>> delete_conversation(std::string id);

  [[nodiscard]] async::Awaitable<core::Result<std::unordered_map<std::string, std::vector<ChatMessage>>>>
  load_all_messages();
  [[nodiscard]] async::Awaitable<core::Result<void>> save_conversation_messages(std::string conversation_id,
                                                                                std::vector<ChatMessage> messages);
  [[nodiscard]] async::Awaitable<core::Result<void>>
  upsert_message(std::string conversation_id, std::size_t seq, ChatMessage message);
  [[nodiscard]] async::Awaitable<core::Result<void>> upsert_messages(std::string conversation_id,
                                                                     std::vector<IndexedChatMessage> messages);

  // Per-agent configuration overrides
  [[nodiscard]] async::Awaitable<core::Result<std::vector<AgentOverrideRecord>>> list_agent_overrides();
  [[nodiscard]] async::Awaitable<core::Result<void>> upsert_agent_override(AgentOverrideRecord override_rec);

  // Coding threads
  [[nodiscard]] async::Awaitable<core::Result<std::vector<CodingThreadView>>> list_coding_threads();
  [[nodiscard]] async::Awaitable<core::Result<void>> upsert_coding_thread(CodingThreadView thread,
                                                                          std::int64_t updated_at_ms);
  [[nodiscard]] async::Awaitable<core::Result<void>> delete_coding_thread(std::string id);

  // Token & cost usage telemetry events
  /// Returns up to the newest `kMaxListedUsageEvents` rows with `timestamp_ms >= since_ms` in ascending order.
  [[nodiscard]] async::Awaitable<core::Result<std::vector<UsageEventRecord>>> list_usage_events(std::int64_t since_ms);
  /// Inserts a usage telemetry row and prunes entries older than `kUsageEventRetentionMs` relative to
  /// `record.timestamp_ms`.
  [[nodiscard]] async::Awaitable<core::Result<void>> insert_usage_event(UsageEventRecord record);
  /// Deletes persisted usage telemetry strictly older than `cutoff_ms`.
  [[nodiscard]] async::Awaitable<core::Result<void>> prune_usage_events(std::int64_t cutoff_ms);

private:
  storage::Pool* pool_{nullptr};
};

}  // namespace orangutan::vkui
