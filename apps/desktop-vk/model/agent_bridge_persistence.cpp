#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <mutex>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <asio/as_tuple.hpp>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/co_spawn.hpp>
#include <asio/detached.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/use_awaitable.hpp>

#include <oran/core/turn_id.hpp>
#include <oran/memory.hpp>

namespace orangutan::vkui {
namespace {

[[nodiscard]] std::int64_t time_to_epoch_ms(core::Time t) noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(t.to_system_time_point().time_since_epoch()).count();
}

}  // namespace

AgentBridge::Impl::PendingWriteToken::PendingWriteToken(Impl& impl) noexcept : owner{&impl} {
  std::lock_guard lock{owner->write_drain_mu};
  ++owner->pending_db_writes;
}

AgentBridge::Impl::PendingWriteToken&
AgentBridge::Impl::PendingWriteToken::operator=(PendingWriteToken&& other) noexcept {
  if (this != &other) {
    release();
    owner = std::exchange(other.owner, nullptr);
  }
  return *this;
}

void AgentBridge::Impl::PendingWriteToken::release() noexcept {
  if (owner == nullptr) {
    return;
  }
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

void AgentBridge::Impl::drain_pending_writes(std::chrono::milliseconds timeout) {
  std::unique_lock lock{write_drain_mu};
  write_drain_cv.wait_for(lock, timeout, [this]() { return pending_db_writes == 0U; });
}

bool AgentBridge::Impl::can_persist_locked() const noexcept {
  return started.load(std::memory_order_acquire) && !showcase_pinned && desktop_store != nullptr &&
         runtime != nullptr && strand.has_value();
}

void AgentBridge::Impl::enqueue_write(std::move_only_function<async::Awaitable<void>()> op) {
  if (!strand.has_value()) {
    return;
  }
  auto token = std::make_shared<PendingWriteToken>(*this);
  asio::post(*strand, [this, op = std::move(op), token = std::move(token)]() mutable {
    write_queue.push_back(PendingWrite{.op = std::move(op), .token = std::move(token)});
    if (!write_draining) {
      write_draining = true;
      asio::co_spawn(*strand, drain_write_queue(), asio::detached);
    }
  });
}

async::Awaitable<void> AgentBridge::Impl::drain_write_queue() {
  while (!write_queue.empty()) {
    PendingWrite next = std::move(write_queue.front());
    write_queue.pop_front();
    if (runtime != nullptr) {
      co_await asio::co_spawn(runtime->cpu_executor(), next.op(), asio::use_awaitable);
    }
  }
  write_draining = false;
}

void AgentBridge::Impl::report_storage_error(std::string_view context, const core::Error& err) {
  StateWrite lock{*this};
  if (showcase_pinned) {
    lock.cancel();
    return;
  }
  state.storage_error_notice = std::format("Storage error ({}): {}", context, err.message());
  ++state.storage_error_seq;
}

void AgentBridge::Impl::persist_conversation_async(ConversationSummary conv, std::int64_t ts_ms) {
  enqueue_write([this, conv = std::move(conv), ts_ms]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->upsert_conversation(std::move(conv), ts_ms); !res) {
      report_storage_error("save chat", res.error());
    }
  });
}

void AgentBridge::Impl::persist_messages_async(std::string conv_id, std::vector<ChatMessage> msgs) {
  enqueue_write([this, conv_id = std::move(conv_id), msgs = std::move(msgs)]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->save_conversation_messages(std::move(conv_id), std::move(msgs)); !res) {
      report_storage_error("save messages", res.error());
    }
  });
}

void AgentBridge::Impl::persist_message_upsert_async(std::string conv_id, std::size_t seq, ChatMessage msg) {
  enqueue_write([this, conv_id = std::move(conv_id), seq, msg = std::move(msg)]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->upsert_message(std::move(conv_id), seq, std::move(msg)); !res) {
      report_storage_error("save message", res.error());
    }
  });
}

void AgentBridge::Impl::persist_messages_upsert_async(std::string conv_id, std::vector<IndexedChatMessage> msgs) {
  if (msgs.empty()) {
    return;
  }
  enqueue_write([this, conv_id = std::move(conv_id), msgs = std::move(msgs)]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->upsert_messages(std::move(conv_id), std::move(msgs)); !res) {
      report_storage_error("save messages", res.error());
    }
  });
}

void AgentBridge::Impl::persist_delete_conversation_async(std::string conv_id) {
  enqueue_write([this, conv_id = std::move(conv_id)]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->delete_conversation(std::move(conv_id)); !res) {
      report_storage_error("delete chat", res.error());
    }
  });
}

void AgentBridge::Impl::persist_agent_override_async(AgentOverrideRecord rec) {
  enqueue_write([this, rec = std::move(rec)]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->upsert_agent_override(std::move(rec)); !res) {
      report_storage_error("save agent config", res.error());
    }
  });
}

void AgentBridge::Impl::persist_coding_thread_async(CodingThreadView thread, std::int64_t ts_ms) {
  enqueue_write([this, thread = std::move(thread), ts_ms]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->upsert_coding_thread(std::move(thread), ts_ms); !res) {
      report_storage_error("save thread", res.error());
    }
  });
}

void AgentBridge::Impl::persist_delete_coding_thread_async(std::string id) {
  enqueue_write([this, id = std::move(id)]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->delete_coding_thread(std::move(id)); !res) {
      report_storage_error("delete thread", res.error());
    }
  });
}

void AgentBridge::Impl::persist_usage_event_async(UsageEventRecord rec) {
  enqueue_write([this, rec = std::move(rec)]() mutable -> async::Awaitable<void> {
    if (desktop_store == nullptr) {
      co_return;
    }
    if (auto res = co_await desktop_store->insert_usage_event(std::move(rec)); !res) {
      report_storage_error("save usage", res.error());
    }
  });
}

async::Awaitable<void> AgentBridge::Impl::load_persisted_state() {
  if (desktop_store == nullptr || runtime == nullptr) {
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
    lock.cancel();
    co_return;
  }

  std::string load_errors;
  auto record_error = [&load_errors](std::string_view label, const core::Error& err) {
    if (!load_errors.empty()) {
      load_errors.append("; ");
    }
    load_errors.append(std::format("{}: {}", label, err.message()));
  };
  if (!convs_res) {
    record_error("load chats", convs_res.error());
  }
  if (!msgs_res) {
    record_error("load messages", msgs_res.error());
  }
  if (!agents_res) {
    record_error("load agent configs", agents_res.error());
  }
  if (!threads_res) {
    record_error("load threads", threads_res.error());
  }
  if (!usage_res) {
    record_error("load usage", usage_res.error());
  }
  if (!load_errors.empty()) {
    state.storage_error_notice = std::format("Storage error ({})", load_errors);
    ++state.storage_error_seq;
  }

  if (agents_res && !agents_res->empty()) {
    bridge_detail::cow_update(state.agents, [this, &overrides = *agents_res](std::vector<AgentMemberState>& agents) {
      for (const auto& ov : overrides) {
        auto it = std::ranges::find(agents, ov.companion, &AgentMemberState::id);
        const MascotAppearance default_app = (ov.companion == CompanionId::oran)
                                                 ? MascotAppearance::lead_default()
                                                 : MascotAppearance::from_legacy(ov.companion);
        const MascotAppearance parsed_app =
            ov.appearance_spec.empty() ? default_app : parse_appearance_spec(ov.appearance_spec, default_app);
        if (it == agents.end()) {
          const auto& prof = companion_profile(ov.companion);
          agents.push_back(AgentMemberState{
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
    });
  }

  if (convs_res && !convs_res->empty()) {
    auto loaded = std::move(*convs_res);
    for (auto& c : loaded) {
      if (c.session_id.empty() || !core::parse_turn_id_hex(c.session_id)) {
        c.session_id = core::parse_turn_id_hex(c.id) ? c.id : bridge_detail::make_id();
      }
    }
    state.conversations = SharedVec<ConversationSummary>::from(std::move(loaded));
    conv_messages.clear();
    conv_team_runs.clear();
    if (msgs_res) {
      for (auto& [cid, vec] : *msgs_res) {
        conv_messages.emplace(cid, SharedVec<ChatMessage>::from(std::move(vec)));
      }
    }
    for (const auto& c : state.conversations) {
      if (const auto it = conv_messages.find(c.id); it != conv_messages.end()) {
        for (const auto& m : std::views::reverse(it->second)) {
          if (m.kind == ChatItemKind::parallel_run && m.parallel_run.has_value()) {
            conv_team_runs[c.id] = *m.parallel_run;
            break;
          }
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
    state.coding_threads = SharedVec<CodingThreadView>::from(std::move(*threads_res));
  }

  if (usage_res && !usage_res->empty()) {
    usage_records = std::move(*usage_res);
    rebuild_usage_locked(now);
  }
}

async::Awaitable<void> AgentBridge::Impl::refresh_memory_notes_on_cpu() {
  if (!assembly.has_value()) {
    co_return;
  }
  auto* backend = assembly->longterm_memory_backend();
  if (backend == nullptr) {
    co_return;
  }

  std::vector<MemoryNoteView> notes;
  bool any_list_error = false;
  for (const auto& [scope_key, label] :
       std::array<std::pair<std::string, std::string>, 2>{{{std::string{bridge_detail::kPersonalScopeKey}, "personal"},
                                                           {std::string{bridge_detail::kSharedScopeKey}, "shared"}}}) {
    constexpr std::size_t kPage = 20U;
    for (std::size_t offset = 0U; offset < 60U; offset += kPage) {
      auto entries = co_await backend->list(
          memory::longterm::IndexRequest{.scope_key = scope_key, .limit = kPage, .offset = offset});
      if (!entries) {
        report_storage_error("load notes", entries.error());
        any_list_error = true;
        break;
      }
      if (entries->empty()) {
        break;
      }
      const bool more = entries->size() > kPage;
      const std::size_t take = std::min(entries->size(), kPage);
      for (std::size_t i = 0U; i < take; ++i) {
        auto full = co_await backend->get((*entries)[i].key);
        if (!full || full->shadow) {
          continue;
        }
        notes.push_back(MemoryNoteView{
            .id = full->key.id,
            .scope = label,
            .title = full->title,
            .body = full->body,
            .created_at_ms = time_to_epoch_ms(full->created_at),
            .importance = full->importance,
            .tags = std::move(full->tags),
            .linked_record_ids = std::move(full->linked_record_ids),
        });
      }
      if (!more) {
        break;
      }
    }
  }

  if (any_list_error && notes.empty()) {
    co_return;
  }

  StateWrite lock{*this};
  if (showcase_pinned) {
    lock.cancel();
    co_return;
  }
  state.notes = SharedVec<MemoryNoteView>::from(std::move(notes));
}

async::Awaitable<void> AgentBridge::Impl::refresh_reminders_on_cpu() {
  if (reminders == nullptr) {
    co_return;
  }
  auto listed = co_await reminders->list();
  if (!listed) {
    report_storage_error("load reminders", listed.error());
    co_return;
  }
  std::vector<ReminderView> rems;
  rems.reserve(listed->size());
  for (const auto& r : *listed) {
    rems.push_back(ReminderView{
        .id = r.id,
        .title = r.title,
        .due_at_ms = r.due_at_ms,
        .completed = r.completed,
        .created_at_ms = r.created_at_ms,
    });
  }
  StateWrite lock{*this};
  if (showcase_pinned) {
    lock.cancel();
    co_return;
  }
  state.reminders = SharedVec<ReminderView>::from(std::move(rems));
}

async::Awaitable<void> AgentBridge::Impl::refresh_routines_on_cpu() {
  if (desktop_store == nullptr) {
    co_return;
  }
  auto listed = co_await desktop_store->list_routines();
  if (!listed) {
    report_storage_error("load routines", listed.error());
    co_return;
  }
  StateWrite lock{*this};
  if (showcase_pinned) {
    lock.cancel();
    co_return;
  }
  state.routines = SharedVec<RoutineView>::from(std::move(*listed));
}

async::Awaitable<void> AgentBridge::Impl::refresh_memory_notes() {
  if (runtime == nullptr) {
    co_return;
  }
  co_await asio::co_spawn(runtime->cpu_executor(), refresh_memory_notes_on_cpu(), asio::use_awaitable);
}

async::Awaitable<void> AgentBridge::Impl::refresh_reminders() {
  if (runtime == nullptr) {
    co_return;
  }
  co_await asio::co_spawn(runtime->cpu_executor(), refresh_reminders_on_cpu(), asio::use_awaitable);
}

async::Awaitable<void> AgentBridge::Impl::refresh_routines() {
  if (runtime == nullptr) {
    co_return;
  }
  co_await asio::co_spawn(runtime->cpu_executor(), refresh_routines_on_cpu(), asio::use_awaitable);
}

async::Awaitable<void> AgentBridge::Impl::refresh_all_personal_stores() {
  if (runtime == nullptr) {
    co_return;
  }
  co_await asio::co_spawn(
      runtime->cpu_executor(),
      [this]() -> async::Awaitable<void> {
        co_await refresh_memory_notes_on_cpu();
        co_await refresh_reminders_on_cpu();
        co_await refresh_routines_on_cpu();
      },
      asio::use_awaitable);
}

async::Awaitable<void> AgentBridge::Impl::run_reminder_poller(std::shared_ptr<asio::cancellation_signal> cancel) {
  asio::steady_timer timer{*strand};
  while (!stopping.load(std::memory_order_acquire)) {
    timer.expires_after(std::chrono::seconds{15});
    auto [ec] =
        co_await timer.async_wait(asio::bind_cancellation_slot(cancel->slot(), asio::as_tuple(asio::use_awaitable)));
    if (ec || stopping.load(std::memory_order_acquire)) {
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
        if (showcase_pinned) {
          lock.cancel();
        } else {
          state.due_reminder_notice = due->size() == 1U
                                          ? std::format("Reminder due: {}", due->front().title)
                                          : std::format("{} reminders due: {}", due->size(), due->front().title);
          ++state.due_reminder_seq;
        }
      }
      if (!stopping.load(std::memory_order_acquire)) {
        co_await refresh_reminders();
      }
    }
  }
}

void AgentBridge::Impl::refresh_session_context_async(std::string conv_id,
                                                      std::string session_id_hex,
                                                      CompanionId lead) {
  if (!started.load(std::memory_order_acquire) || stopping.load(std::memory_order_acquire) || showcase_pinned ||
      !assembly.has_value() || runtime == nullptr || !strand.has_value()) {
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
          lock.cancel();
          co_return;
        }
        SessionContextView view = conv_session_context[conv_id];
        view.saved_messages = res->saved_messages.value_or(0);
        view.summarized_messages = res->summarized_messages;
        if (res->last_turn.has_value()) {
          view.last_input_tokens = static_cast<std::uint64_t>(std::max<std::int64_t>(0, res->last_turn->input_tokens));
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

}  // namespace orangutan::vkui
