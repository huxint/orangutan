#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <asio/as_tuple.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/use_awaitable.hpp>

#include <oran/core/turn_id.hpp>
#include <oran/hook.hpp>

namespace orangutan::vkui {
namespace {

[[nodiscard]] bool messages_have_approval(const SharedVec<ChatMessage>& msgs, std::string_view approval_id) noexcept {
  if (approval_id.empty()) {
    return false;
  }
  for (const auto& msg : msgs) {
    if (msg.kind != ChatItemKind::parallel_run || !msg.parallel_run.has_value()) {
      continue;
    }
    for (const auto& branch : msg.parallel_run->branches) {
      if (branch.inline_approval.has_value() && branch.inline_approval->id == approval_id) {
        return true;
      }
    }
  }
  return false;
}

[[nodiscard]] bool is_configured_agent_key(const SharedVec<AgentMemberState>& agents,
                                           std::string_view agent_key) noexcept {
  if (agent_key.empty()) {
    return true;
  }
  return std::ranges::any_of(agents, [agent_key](const AgentMemberState& a) {
    return companion_profile(a.id).key == agent_key;
  });
}

}  // namespace

void AgentBridge::Impl::sync_queued_prompts_locked() {
  std::vector<std::string> prompts;
  prompts.reserve(queued_turns.size());
  for (const auto& q : queued_turns) {
    prompts.push_back(q.text);
  }
  state.queued_prompts = SharedVec<std::string>::from(std::move(prompts));
}

void AgentBridge::Impl::rebuild_recent_team_members_locked() {
  std::vector<DynamicTeamMember> out;
  auto conv_title_for = [this](std::string_view cid) -> std::string {
    const auto it = std::ranges::find(state.conversations, cid, &ConversationSummary::id);
    return it != state.conversations.end() ? it->title : std::string{};
  };
  auto append_from = [&out, &conv_title_for](const std::string& cid, const ParallelRunView& run) {
    const std::string ctitle = conv_title_for(cid);
    for (const auto& m : run.members) {
      if (m.name.empty()) {
        continue;
      }
      const bool dup = std::ranges::any_of(out, [&m, &cid](const DynamicTeamMember& existing) {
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
  state.recent_team_members = SharedVec<DynamicTeamMember>::from(std::move(out));
}

void AgentBridge::Impl::sync_agent_totals_locked() {
  const auto& week = state.usage.range_7d;
  bool any_change = false;
  for (const auto& agent : state.agents) {
    const auto it = std::ranges::find(week.agents, agent.id, &AgentUsageSummary::companion_id);
    if (it != week.agents.end() &&
        (agent.total_tokens != it->total_tokens || agent.total_cost_usd != it->total_cost_usd)) {
      any_change = true;
      break;
    }
  }
  if (!any_change) {
    return;
  }
  bridge_detail::cow_update(state.agents, [&week](std::vector<AgentMemberState>& agents) {
    for (auto& agent : agents) {
      const auto it = std::ranges::find(week.agents, agent.id, &AgentUsageSummary::companion_id);
      if (it != week.agents.end()) {
        agent.total_tokens = it->total_tokens;
        agent.total_cost_usd = it->total_cost_usd;
      }
    }
  });
}

void AgentBridge::Impl::rebuild_usage_locked(std::int64_t ts_ms) {
  const std::int64_t cutoff = ts_ms - 30LL * bridge_detail::kDayMs;
  std::erase_if(usage_records, [cutoff](const UsageEventRecord& rec) { return rec.timestamp_ms < cutoff; });
  state.usage = bridge_detail::build_usage_snapshot(ts_ms, usage_records);
  sync_agent_totals_locked();
}

bool AgentBridge::Impl::resolve_parallel_runs_locked(std::string_view approval_id, bool allow) {
  bool updated = false;
  for (auto& [cid, list] : conv_messages) {
    if (!messages_have_approval(list, approval_id)) {
      continue;
    }
    auto next = list.copy_vec();
    if (resolve_parallel_run_approval(next, approval_id, allow)) {
      list = SharedVec<ChatMessage>::from(std::move(next));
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
  if (!conv_messages.contains(state.active_conversation_id) && messages_have_approval(state.messages, approval_id)) {
    auto next = state.messages.copy_vec();
    if (resolve_parallel_run_approval(next, approval_id, allow)) {
      state.messages = SharedVec<ChatMessage>::from(std::move(next));
      updated = true;
    }
  }
  if (state.active_team_run.has_value() && resolve_parallel_run_approval(*state.active_team_run, approval_id, allow)) {
    updated = true;
  }
  if (updated) {
    rebuild_recent_team_members_locked();
  }
  return updated;
}

void AgentBridge::Impl::sync_active_conversation_views_locked(const std::string& conv_id) {
  if (const auto it = conv_messages.find(conv_id); it != conv_messages.end()) {
    state.messages = it->second;
  } else {
    state.messages = SharedVec<ChatMessage>{};
  }
  if (const auto it = conv_session_context.find(conv_id); it != conv_session_context.end()) {
    state.active_session_context = it->second;
  } else {
    state.active_session_context = SessionContextView{};
  }
  if (const auto it = conv_recalled_notes.find(conv_id); it != conv_recalled_notes.end()) {
    state.recalled_notes = it->second;
  } else {
    state.recalled_notes = SharedVec<RecalledMemoryHit>{};
  }
  if (const auto it = conv_touched_files.find(conv_id); it != conv_touched_files.end()) {
    state.touched_files = it->second;
  } else {
    state.touched_files = SharedVec<TouchedFileEntry>{};
  }
  if (const auto it = conv_team_runs.find(conv_id); it != conv_team_runs.end()) {
    state.active_team_run = it->second;
  } else {
    state.active_team_run.reset();
  }
}

bool AgentBridge::Impl::flush_pending_stream_locked() {
  if (pending_stream_text.empty()) {
    return false;
  }
  if (!pending_stream_conv_id.empty() && !pending_stream_msg_id.empty()) {
    mutate_conv_messages_locked(pending_stream_conv_id, [this](std::vector<ChatMessage>& msgs) {
      for (auto& m : std::views::reverse(msgs)) {
        if (m.id == pending_stream_msg_id) {
          m.text.append(pending_stream_text);
          break;
        }
      }
    });
    state.active_mood = CompanionMood::working;
  }
  pending_stream_text.clear();
  stream_has_published = true;
  last_stream_publish = std::chrono::steady_clock::now();
  return true;
}

void AgentBridge::Impl::flush_pending_stream_now(bool from_timer) {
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

void AgentBridge::Impl::enqueue_stream_delta(const std::string& conv_id,
                                             const std::string& msg_id,
                                             std::string_view delta) {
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
    } else if (!stream_flush_scheduled && started.load(std::memory_order_acquire) &&
               !stopping.load(std::memory_order_acquire) && strand.has_value()) {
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
      if (!started.load(std::memory_order_acquire) || stopping.load(std::memory_order_acquire) ||
          !stream_flush_timer.has_value()) {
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

void AgentBridge::Impl::sync_team_board_on_strand(const std::string& conv_id,
                                                  const std::string& session_id_hex,
                                                  CompanionId lead) {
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
    const auto member_it = std::ranges::find(team.members, t.member, &bootstrap::TeamMemberSnapshot::name);
    const std::string explicit_avatar = member_it != team.members.end() ? member_it->avatar : std::string{};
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
  const float elapsed_sec = active_turn_start_ms > 0
                                ? static_cast<float>(std::max<std::int64_t>(100, now - active_turn_start_ms)) / 1000.0F
                                : 0.5F;
  const auto ts_label = bridge_detail::format_clock_12h(now);

  std::optional<IndexedChatMessage> team_msg_to_persist;
  {
    StateWrite lock{*this};
    if (showcase_pinned) {
      lock.cancel();
      return;
    }
    const auto tool_cnt = static_cast<std::uint32_t>(
        std::ranges::count_if(state.computer.recent_tools,
                              [&conv_id](const ToolExecutionEntry& e) { return e.conversation_id == conv_id; }));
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

    std::size_t touched_seq = 0U;
    mutate_conv_messages_locked(conv_id,
                                [this, &msg_id, &phase, &query, member_cnt, lead, now, &ts_label, &run, &touched_seq](
                                    std::vector<ChatMessage>& msgs) {
                                  auto it = std::ranges::find(msgs, msg_id, &ChatMessage::id);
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
                                            ? std::ranges::find(msgs, active_turn_msg_id, &ChatMessage::id)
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
                                });

    if (state.active_conversation_id == conv_id) {
      state.active_team_run = std::move(run);
    }
    const auto& msgs = conv_messages[conv_id];
    if (active_turn_msg_id.empty() && can_persist_locked() && touched_seq < msgs.size()) {
      team_msg_to_persist = IndexedChatMessage{.seq = touched_seq, .message = msgs[touched_seq]};
    }
  }
  if (team_msg_to_persist.has_value()) {
    persist_message_upsert_async(conv_id, team_msg_to_persist->seq, std::move(team_msg_to_persist->message));
  }
}

void AgentBridge::Impl::wire_hooks() {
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
            if (stopping.load(std::memory_order_acquire)) {
              co_return hook::HookDecision{.kind = hook::HookDecisionKind::veto, .reason = "shutting_down"};
            }

            std::string policy;
            std::string turn_sid;
            CompanionId turn_lead = CompanionId::oran;
            SharedVec<AgentMemberState> agents_snap;
            {
              std::lock_guard lock{mu};
              policy = state.permission_policy;
              turn_sid = active_turn_session_id;
              turn_lead = active_turn_lead;
              agents_snap = state.agents;
            }
            if (policy == "allow") {
              co_return hook::HookDecision{.kind = hook::HookDecisionKind::proceed};
            }
            if (policy == "deny") {
              co_return hook::HookDecision{.kind = hook::HookDecisionKind::veto, .reason = "denied_by_policy"};
            }

            const auto aid = bridge_detail::make_id();
            CompanionId requester = bridge_detail::companion_from_agent_key(ask->who.agent_key, turn_lead);
            std::string requester_name{companion_profile(requester).name};
            std::optional<MascotAppearance> requester_appearance;
            bool is_dynamic_specialist = false;

            if (background_tasks && !turn_sid.empty() && !ask->who.agent_key.empty()) {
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
                      is_dynamic_specialist = true;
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

            if (!is_dynamic_specialist) {
              const std::string_view lead_key = companion_profile(turn_lead).key;
              if (!ask->who.agent_key.empty() && ask->who.agent_key != lead_key &&
                  !is_configured_agent_key(agents_snap, ask->who.agent_key)) {
                is_dynamic_specialist = true;
                requester_name = ask->who.agent_key;
                const MascotAppearance app = appearance_for_dynamic_name(ask->who.agent_key);
                requester = app.shape;
                requester_appearance = app;
              } else {
                const auto it = std::ranges::find(agents_snap, requester, &AgentMemberState::id);
                if (it != agents_snap.end()) {
                  if (!it->name.empty()) {
                    requester_name = it->name;
                  }
                  requester_appearance = it->appearance;
                }
              }
            }

            const std::string_view safe_input = ask->redacted_input_json.has_value()
                                                    ? std::string_view{*ask->redacted_input_json}
                                                    : std::string_view{ask->input_json};
            const std::string target = bridge_detail::summarize_target(ask->tool_name, safe_input);
            const std::string input_preview = bridge_detail::format_approval_preview(ask->tool_name, safe_input);

            auto timer = std::make_shared<asio::steady_timer>(*strand);
            timer->expires_at(std::chrono::steady_clock::time_point::max());
            {
              StateWrite lock{*this};
              if (stopping.load(std::memory_order_acquire)) {
                lock.cancel();
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::veto, .reason = "shutting_down"};
              }
              approval_gates[aid] = ApprovalGate{.timer = timer, .decision = std::nullopt};
              state.active_mood = CompanionMood::guarding;
              state.status_line = std::format("{} is waiting for approval", requester_name);
              state.waiting_agent_banner = std::format("{} is waiting for approval", requester_name);
              if (!is_dynamic_specialist) {
                bridge_detail::cow_update(state.agents, [requester, &tool = ask->tool_name](auto& agents) {
                  for (auto& a : agents) {
                    if (a.id == requester) {
                      a.status = AgentOnlineStatus::waiting;
                      a.current_task = std::format("Awaiting approval: {}", tool);
                    }
                  }
                });
              }
              bridge_detail::cow_update(
                  state.pending_approvals,
                  [this, &aid, ask, &target, &input_preview, requester, &requester_name, &requester_appearance](
                      std::vector<PendingApprovalView>& pending) {
                    pending.push_back(PendingApprovalView{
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
              bridge_detail::cow_update(state.pending_approvals, [&aid](std::vector<PendingApprovalView>& pending) {
                std::erase_if(pending, [&aid](const PendingApprovalView& p) { return p.id == aid; });
              });
              if (!state.pending_approvals.empty()) {
                state.pending_approval = state.pending_approvals.front();
                const std::string next_name =
                    state.pending_approval->requester_name.empty()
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
              if (!is_dynamic_specialist) {
                const bool none_pending = state.pending_approvals.empty();
                bridge_detail::cow_update(state.agents, [requester, none_pending, approved](auto& agents) {
                  for (auto& a : agents) {
                    if (a.id == requester) {
                      a.status = none_pending ? AgentOnlineStatus::online : AgentOnlineStatus::waiting;
                      a.current_task = approved ? "Approved workspace action" : "Blocked unapproved action";
                    }
                  }
                });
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
                if (showcase_pinned || active_turn_conv_id.empty() || mr->hits.empty()) {
                  lock.cancel();
                  co_return;
                }
                auto& recalled_slot = conv_recalled_notes[active_turn_conv_id];
                bridge_detail::cow_update(recalled_slot, [mr](std::vector<RecalledMemoryHit>& recalled) {
                  for (const auto& hit : mr->hits) {
                    if (hit.record.id.empty() && hit.record.title.empty()) {
                      continue;
                    }
                    const std::string scope =
                        hit.record.scope_key.contains("shared") ? std::string{"shared"} : std::string{"personal"};
                    auto it = std::ranges::find_if(recalled, [&hit](const RecalledMemoryHit& r) {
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
                });
                if (state.active_conversation_id == active_turn_conv_id) {
                  state.recalled_notes = recalled_slot;
                }
              }
              co_return;
            }

            if (ev == hook::Event::memory_write_after || ev == hook::Event::memory_forget) {
              if (!stopping.load(std::memory_order_acquire)) {
                co_await refresh_memory_notes();
              }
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
                bridge_detail::cow_update(state.computer.recent_tools,
                                          [this, &tool_entry_id, tb, &target, &diff_excerpt, &ts_label, who](
                                              std::vector<ToolExecutionEntry>& tools) {
                                            tools.insert(tools.begin(),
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
                                            if (tools.size() > bridge_detail::kMaxRecentTools) {
                                              tools.resize(bridge_detail::kMaxRecentTools);
                                            }
                                          });

                const bool is_configured = tb->who.agent_key.empty() ||
                                           tb->who.agent_key == companion_profile(active_turn_lead).key ||
                                           is_configured_agent_key(state.agents, tb->who.agent_key);
                if (is_configured) {
                  bridge_detail::cow_update(state.agents, [who, &tb_name = tb->tool_name, &target](auto& agents) {
                    for (auto& a : agents) {
                      if (a.id == who) {
                        a.status = AgentOnlineStatus::working;
                        a.current_task = std::format("{} · {}", tb_name, target);
                      }
                    }
                  });
                }

                std::string trace_msg_id;
                if (!active_turn_conv_id.empty() && !active_turn_msg_id.empty()) {
                  trace_msg_id = bridge_detail::make_id();
                  mutate_conv_messages_locked(active_turn_conv_id,
                                              [this, &trace_msg_id, who, now, &ts_label, tb, &target, &diff_excerpt](
                                                  std::vector<ChatMessage>& msgs) {
                                                auto insert_pos =
                                                    std::ranges::find(msgs, active_turn_msg_id, &ChatMessage::id);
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
                                              });
                }

                std::size_t thread_step_index = std::string::npos;
                if (!active_turn_thread_id.empty()) {
                  const float start_sec =
                      static_cast<float>(std::max<std::int64_t>(0, now - active_turn_start_ms)) / 1000.0F;
                  bridge_detail::cow_update(
                      state.coding_threads,
                      [this, &thread_step_index, tb, &target, start_sec](std::vector<CodingThreadView>& threads) {
                        const auto it = std::ranges::find(threads, active_turn_thread_id, &CodingThreadView::id);
                        if (it != threads.end()) {
                          thread_step_index = it->trace_steps.size();
                          it->trace_steps.push_back(ParallelRunStep{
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
                        }
                      });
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
                const auto excerpt = ta->succeeded ? bridge_detail::truncate_utf8(ta->output_text, 320U)
                                                   : bridge_detail::truncate_utf8(ta->error_message, 320U);
                {
                  StateWrite lock{*this};
                  const auto who = bridge_detail::companion_from_agent_key(ta->who.agent_key, active_turn_lead);
                  const std::string status_str =
                      ta->succeeded ? "done" : (ta->error_kind == "permission_denied" ? "denied" : "error");

                  std::optional<InflightTool> matched;
                  auto match_it = inflight_tools.end();
                  if (ta->started_at != core::Time::epoch()) {
                    match_it = std::ranges::find_if(inflight_tools, [ta](const InflightTool& t) {
                      return t.started_at == ta->started_at && t.tool_name == ta->tool_name &&
                             t.agent_key == ta->who.agent_key;
                    });
                  }
                  if (match_it == inflight_tools.end()) {
                    match_it = std::ranges::find_if(inflight_tools, [ta](const InflightTool& t) {
                      return t.tool_name == ta->tool_name && t.agent_key == ta->who.agent_key;
                    });
                  }
                  if (match_it != inflight_tools.end()) {
                    matched = std::move(*match_it);
                    inflight_tools.erase(match_it);
                  }

                  bridge_detail::cow_update(
                      state.computer.recent_tools,
                      [this, &matched, ta, &status_str, dur_ms, &excerpt, &target, now, who](
                          std::vector<ToolExecutionEntry>& tools) {
                        auto it = matched.has_value()
                                      ? std::ranges::find(tools, matched->tool_entry_id, &ToolExecutionEntry::id)
                                      : std::ranges::find_if(tools, [ta](const ToolExecutionEntry& e) {
                                          return e.tool_name == ta->tool_name && e.status == "running";
                                        });
                        if (it != tools.end()) {
                          it->status = status_str;
                          it->duration_ms = dur_ms;
                          it->output_excerpt = excerpt;
                        } else {
                          tools.insert(tools.begin(),
                                       ToolExecutionEntry{
                                           .id = bridge_detail::make_id(),
                                           .tool_name = ta->tool_name,
                                           .target = target,
                                           .status = status_str,
                                           .output_excerpt = excerpt,
                                           .diff_excerpt =
                                               bridge_detail::extract_file_diff_excerpt(ta->tool_name, ta->input_json),
                                           .duration_ms = dur_ms,
                                           .time_label = bridge_detail::format_clock_12h(now),
                                           .agent = who,
                                           .conversation_id = active_turn_conv_id,
                                       });
                          if (tools.size() > bridge_detail::kMaxRecentTools) {
                            tools.resize(bridge_detail::kMaxRecentTools);
                          }
                        }
                      });

                  const std::string& trace_conv =
                      (matched && !matched->conv_id.empty()) ? matched->conv_id : active_turn_conv_id;
                  if (!trace_conv.empty()) {
                    mutate_conv_messages_locked(
                        trace_conv,
                        [&matched, ta, &status_str, dur_ms, &excerpt](std::vector<ChatMessage>& msgs) {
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
                        });
                  }

                  const std::string& step_thread =
                      (matched && !matched->thread_id.empty()) ? matched->thread_id : active_turn_thread_id;
                  if (!step_thread.empty()) {
                    const float done_sec =
                        static_cast<float>(std::max<std::int64_t>(0, now - active_turn_start_ms)) / 1000.0F;
                    bridge_detail::cow_update(
                        state.coding_threads,
                        [&step_thread, &matched, ta, done_sec](std::vector<CodingThreadView>& threads) {
                          const auto it = std::ranges::find(threads, step_thread, &CodingThreadView::id);
                          if (it == threads.end()) {
                            return;
                          }
                          if (matched && matched->thread_step_index < it->trace_steps.size()) {
                            auto& st = it->trace_steps[matched->thread_step_index];
                            st.status = ta->succeeded ? RunStepStatus::done : RunStepStatus::failed;
                            st.done_offset_sec = std::max(st.start_offset_sec + 0.05F, done_sec);
                          } else {
                            for (auto& st : std::views::reverse(it->trace_steps)) {
                              if (st.status == RunStepStatus::running) {
                                st.status = ta->succeeded ? RunStepStatus::done : RunStepStatus::failed;
                                st.done_offset_sec = std::max(st.start_offset_sec + 0.05F, done_sec);
                                break;
                              }
                            }
                          }
                        });
                  }

                  if (ta->succeeded && !trace_conv.empty() &&
                      (ta->tool_name == "FileEdit" || ta->tool_name == "FileWrite") && !target.empty()) {
                    auto& files_slot = conv_touched_files[trace_conv];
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
                    bridge_detail::cow_update(files_slot, [&entry](std::vector<TouchedFileEntry>& files) {
                      std::erase_if(files,
                                    [&entry](const TouchedFileEntry& f) { return f.rel_path == entry.rel_path; });
                      files.insert(files.begin(), std::move(entry));
                      if (files.size() > 32U) {
                        files.resize(32U);
                      }
                    });
                    if (state.active_conversation_id == trace_conv) {
                      state.touched_files = files_slot;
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
                  const std::string_view lead_key = companion_profile(active_turn_lead).key;
                  const bool is_lead_response = pr->who.agent_key.empty() || pr->who.agent_key == lead_key;
                  const auto who = bridge_detail::companion_from_agent_key(pr->who.agent_key, active_turn_lead);

                  if (is_lead_response && !active_turn_conv_id.empty() &&
                      (!pr->served_profile.empty() || !pr->served_model.empty())) {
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

                    if (is_lead_response && !active_turn_conv_id.empty() && !active_turn_msg_id.empty()) {
                      const std::uint64_t ctx_limit = state.settings.context_budget;
                      mutate_conv_messages_locked(
                          active_turn_conv_id,
                          [this, total_tok, ctx_limit, cache_pct, lat_ms](std::vector<ChatMessage>& msgs) {
                            for (auto& m : std::views::reverse(msgs)) {
                              if (m.id == active_turn_msg_id) {
                                m.ctx_used_tokens = total_tok;
                                m.ctx_limit_tokens = ctx_limit;
                                m.cache_hit_pct = cache_pct;
                                m.latency_ms = lat_ms;
                                break;
                              }
                            }
                          });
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

}  // namespace orangutan::vkui
