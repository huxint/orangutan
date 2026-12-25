#include "app/dispatcher.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include <oran/core/enum_names.hpp>
#include <oran/core/error.hpp>

#include "model/companion.hpp"
#include "view/chat.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

template <class... Ts>
struct Overloaded : Ts... {
  using Ts::operator()...;
};

void emit_toast(const DispatchContext& ctx, std::string msg) {
  if (ctx.show_toast && !msg.empty()) {
    ctx.show_toast(std::move(msg));
  }
}

void emit_undo_toast(const DispatchContext& ctx, std::string msg, std::function<void()> on_undo) {
  if (ctx.show_action_toast && on_undo) {
    ctx.show_action_toast(std::move(msg), "Undo", std::move(on_undo));
  } else {
    emit_toast(ctx, std::move(msg));
  }
}

void open_chat_composer(const DispatchContext& ctx) {
  if (ctx.set_view) {
    ctx.set_view(NavView::chat);
  }
  if (ctx.set_focus) {
    ctx.set_focus(kChatComposerFocusId);
  }
}

[[nodiscard]] bool is_line_range_suffix(std::string_view suffix) noexcept {
  if (suffix.empty()) {
    return false;
  }
  if (suffix.front() == 'L' || suffix.front() == 'l') {
    suffix.remove_prefix(1U);
  }
  if (suffix.empty()) {
    return false;
  }
  std::size_t i = 0U;
  while (i < suffix.size() && suffix[i] >= '0' && suffix[i] <= '9') {
    ++i;
  }
  if (i == 0U) {
    return false;
  }
  if (i == suffix.size()) {
    return true;
  }
  if (suffix[i] != '-') {
    return false;
  }
  ++i;
  if (i < suffix.size() && (suffix[i] == 'L' || suffix[i] == 'l')) {
    ++i;
  }
  const std::size_t digits_start = i;
  while (i < suffix.size() && suffix[i] >= '0' && suffix[i] <= '9') {
    ++i;
  }
  return i == suffix.size() && i > digits_start;
}

[[nodiscard]] std::optional<std::string> normalize_workspace_rel_path(std::string_view raw) {
  const std::string trimmed = trim_copy(raw);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  std::string_view sv{trimmed};
  if (const std::size_t hash_pos = sv.find('#'); hash_pos != std::string_view::npos) {
    sv = sv.substr(0U, hash_pos);
  }
  if (const std::size_t q_pos = sv.find('?'); q_pos != std::string_view::npos) {
    sv = sv.substr(0U, q_pos);
  }
  const std::size_t last_sep = sv.find_last_of("/\\");
  const std::size_t colon_pos = sv.rfind(':');
  if (colon_pos != std::string_view::npos && (last_sep == std::string_view::npos || colon_pos > last_sep)) {
    if (is_line_range_suffix(sv.substr(colon_pos + 1U))) {
      sv = sv.substr(0U, colon_pos);
    }
  }
  if (sv.empty() || sv.front() == '/' || sv.front() == '\\' || sv.contains(':') || sv.contains('\0')) {
    return std::nullopt;
  }

  std::string out;
  out.reserve(sv.size());
  std::size_t pos = 0U;
  while (pos < sv.size()) {
    std::size_t next = pos;
    while (next < sv.size() && sv[next] != '/' && sv[next] != '\\') {
      ++next;
    }
    const std::string_view seg = sv.substr(pos, next - pos);
    pos = (next < sv.size()) ? (next + 1U) : sv.size();
    if (seg.empty() || seg == ".") {
      continue;
    }
    if (seg == "..") {
      return std::nullopt;
    }
    if (!out.empty()) {
      out.push_back('/');
    }
    out.append(seg);
  }
  if (out.empty()) {
    return std::nullopt;
  }
  return out;
}

}  // namespace

void dispatch_intent(const DesktopIntent& intent, DispatchContext& ctx) {
  std::visit(
      Overloaded{
          [&ctx](const NewConversationIntent&) {
            const auto snap = ctx.bridge.snapshot();
            const std::string prev_id = snap ? snap->active_conversation_id : std::string{};
            const std::string created = ctx.bridge.new_conversation();
            if (created.empty()) {
              return;
            }
            open_chat_composer(ctx);
            if (created != prev_id) {
              emit_toast(ctx, "New chat");
            }
          },
          [&ctx](const SelectConversationIntent& i) {
            if (i.conversation_id.empty()) {
              return;
            }
            ctx.bridge.select_conversation(i.conversation_id);
          },
          [&ctx](const RenameConversationIntent& i) {
            if (i.conversation_id.empty() || i.title.empty()) {
              return;
            }
            ctx.bridge.rename_conversation(i.conversation_id, i.title);
            emit_toast(ctx, "Renamed chat");
          },
          [&ctx](const TogglePinConversationIntent& i) {
            if (i.conversation_id.empty()) {
              return;
            }
            bool was_pinned = false;
            if (const auto snap = ctx.bridge.snapshot()) {
              const auto it = std::ranges::find(snap->conversations, i.conversation_id, &ConversationSummary::id);
              if (it != snap->conversations.end()) {
                was_pinned = it->pinned;
              }
            }
            ctx.bridge.toggle_pin_conversation(i.conversation_id);
            emit_toast(ctx, was_pinned ? "Unpinned chat" : "Pinned chat");
          },
          [&ctx](const DeleteConversationIntent& i) {
            if (i.conversation_id.empty()) {
              return;
            }
            auto deleted = ctx.bridge.delete_conversation(i.conversation_id);
            if (!deleted.has_value()) {
              emit_toast(ctx, "Stop the active turn in this chat before deleting it");
              return;
            }
            const std::string msg = i.title.empty() ? std::string{"Deleted chat"} : std::format("Deleted {}", i.title);
            emit_undo_toast(ctx, msg, [&bridge = ctx.bridge, saved = std::move(*deleted)]() mutable {
              bridge.restore_conversation(std::move(saved.summary), std::move(saved.messages));
            });
          },
          [&ctx](const CreateChannelIntent& i) {
            if (i.title.empty()) {
              return;
            }
            const std::string created_id = ctx.bridge.create_channel(i.title, i.members);
            if (created_id.empty()) {
              return;
            }
            if (ctx.set_focus) {
              ctx.set_focus(kChatComposerFocusId);
            }
            emit_toast(ctx, std::format("Created channel {}", i.title));
          },
          [&ctx](const SelectAgentDmIntent& i) {
            ctx.bridge.select_agent_dm(i.companion);
            if (i.open_chat) {
              open_chat_composer(ctx);
            }
          },
          [&ctx](const SendMessageIntent& i) {
            const auto snap = ctx.bridge.snapshot();
            const bool was_busy = snap && snap->busy;
            if (!ctx.bridge.send_message_with_context(i.text, i.quoted_sender, i.quoted_text, i.attached_files)) {
              emit_toast(ctx, "Could not send message");
            } else if (was_busy) {
              emit_toast(ctx, "Queued follow-up message");
            }
          },
          [&ctx](const RegenerateResponseIntent&) {
            if (ctx.bridge.regenerate_last_response()) {
              emit_toast(ctx, "Regenerating response…");
            }
          },
          [&ctx](const ToggleReactionIntent& i) { ctx.bridge.toggle_reaction(i.message_id, i.reaction_key); },
          [&ctx](const StopActiveTurnIntent&) {
            if (ctx.converge_chat_reveals) {
              ctx.converge_chat_reveals();
            }
            ctx.bridge.stop_active_turn();
            emit_toast(ctx, "Stopping active turn…");
          },
          [&ctx](const CancelQueuedPromptIntent& i) { ctx.bridge.cancel_queued_prompt(i.index); },
          [&ctx](const ClearQueuedPromptsIntent&) { ctx.bridge.clear_queued_prompts(); },
          [&ctx](const ResolveApprovalIntent& i) {
            ctx.bridge.resolve_approval(i.approval_id, i.approve);
            if (i.target.empty()) {
              emit_toast(ctx, i.approve ? "Action approved" : "Action denied");
            } else {
              emit_toast(ctx, std::format("{} {}", i.approve ? "Approved" : "Denied", i.target));
            }
          },
          [&ctx](const SetLeadCompanionIntent& i) {
            ctx.bridge.set_lead_companion(i.companion);
            if (i.announce) {
              emit_toast(ctx, std::format("{} is now lead", companion_profile(i.companion).name));
            }
          },
          [&ctx](const UpdateAgentConfigIntent& i) {
            ctx.bridge.update_agent_config(i.companion, i.model, i.effort, i.handbook, i.display_name, i.appearance);
            emit_toast(ctx, i.toast_message);
          },
          [&ctx](const SetModelAndEffortIntent& i) {
            ctx.bridge.set_model_and_effort(i.model, i.effort);
            if (!i.model.empty()) {
              ctx.prefs.default_model = i.model;
            }
            ctx.prefs.reasoning_effort = std::string{core::enum_name(i.effort)};
            if (ctx.mark_prefs_dirty) {
              ctx.mark_prefs_dirty();
            }
            emit_toast(ctx, i.toast_message);
          },
          [&ctx](const SetContextBudgetIntent& i) {
            ctx.bridge.set_context_budget(i.tokens);
            ctx.prefs.context_budget = i.tokens;
            if (ctx.mark_prefs_dirty) {
              ctx.mark_prefs_dirty();
            }
          },
          [&ctx](const SetPermissionPolicyIntent& i) { ctx.bridge.set_permission_policy(i.policy); },
          [&ctx](const AddMemoryNoteIntent& i) {
            ctx.bridge.add_memory_note(i.title, i.body, i.scope);
            emit_toast(ctx, i.toast_message);
          },
          [&ctx](const UpdateMemoryNoteIntent& i) {
            ctx.bridge.update_memory_note(i.id, i.title, i.body, i.scope, i.old_scope);
            emit_toast(ctx, "Note saved");
          },
          [&ctx](const DeleteMemoryNoteIntent& i) {
            auto deleted = ctx.bridge.delete_memory_note(i.id, i.scope);
            if (deleted.has_value()) {
              emit_undo_toast(ctx, "Note deleted", [&bridge = ctx.bridge, saved = std::move(*deleted)]() mutable {
                bridge.restore_memory_note(std::move(saved));
              });
            } else {
              emit_toast(ctx, "Note deleted");
            }
          },
          [&ctx](const BackupMemoryIntent&) { ctx.bridge.backup_memory(); },
          [&ctx](const AddCodingThreadIntent& i) {
            ctx.bridge.add_coding_thread(i.title, i.assignee, i.summary, i.pr_tag);
            emit_toast(ctx, "Thread created");
          },
          [&ctx](const RunCodingThreadIntent& i) {
            if (ctx.bridge.run_coding_thread(i.thread_id)) {
              emit_toast(ctx, "Running coding thread…");
              // `run_coding_thread` already selected the thread's room or fell back to the active room.
              if (const auto snap = ctx.bridge.snapshot(); snap && !snap->active_conversation_id.empty()) {
                const auto it =
                    std::ranges::find(snap->conversations, snap->active_conversation_id, &ConversationSummary::id);
                if (it != snap->conversations.end() && it->unread_count > 0U) {
                  ctx.bridge.mark_conversation_read(snap->active_conversation_id);
                }
              }
              open_chat_composer(ctx);
            } else {
              emit_toast(ctx, "Wait for the active turn to finish");
            }
          },
          [&ctx](const SettleCodingThreadIntent& i) {
            ctx.bridge.settle_coding_thread(i.thread_id);
            emit_toast(ctx, i.toast_message);
          },
          [&ctx](const ReopenCodingThreadIntent& i) {
            ctx.bridge.reopen_coding_thread(i.thread_id);
            emit_toast(ctx, "Thread reopened");
          },
          [&ctx](const DeleteCodingThreadIntent& i) {
            auto deleted = ctx.bridge.delete_coding_thread(i.thread_id);
            if (deleted.has_value()) {
              emit_undo_toast(ctx, "Thread deleted", [&bridge = ctx.bridge, saved = std::move(*deleted)]() mutable {
                bridge.restore_coding_thread(std::move(saved));
              });
            } else {
              emit_toast(ctx, "Thread deleted");
            }
          },
          [&ctx](const AddRoutineIntent& i) {
            ctx.bridge.add_routine(i.title, i.trigger_desc, i.schedule_label, i.icon_kind);
            emit_toast(ctx, "Trigger added");
          },
          [&ctx](const RunRoutineNowIntent& i) {
            if (ctx.bridge.run_routine_now(i.routine_id)) {
              emit_toast(ctx, i.title.empty() ? std::string{"Running trigger…"} : std::format("Running {}", i.title));
              open_chat_composer(ctx);
            } else {
              emit_toast(ctx, "Wait for the active turn to finish");
            }
          },
          [&ctx](const ToggleRoutineIntent& i) { ctx.bridge.toggle_routine(i.routine_id, i.enabled); },
          [&ctx](const DeleteRoutineIntent& i) {
            auto deleted = ctx.bridge.delete_routine(i.routine_id);
            if (deleted.has_value()) {
              emit_undo_toast(ctx, "Trigger deleted", [&bridge = ctx.bridge, saved = std::move(*deleted)]() mutable {
                bridge.restore_routine(std::move(saved));
              });
            } else {
              emit_toast(ctx, "Trigger deleted");
            }
          },
          [&ctx](const AddReminderIntent& i) {
            ctx.bridge.add_reminder(i.title, i.due_at_ms);
            emit_toast(ctx, "Reminder added");
          },
          [&ctx](const ToggleReminderIntent& i) { ctx.bridge.toggle_reminder(i.reminder_id, i.completed); },
          [&ctx](const DeleteReminderIntent& i) {
            auto deleted = ctx.bridge.delete_reminder(i.reminder_id);
            if (deleted.has_value()) {
              emit_undo_toast(ctx, "Reminder deleted", [&bridge = ctx.bridge, saved = std::move(*deleted)]() mutable {
                bridge.restore_reminder(std::move(saved));
              });
            } else {
              emit_toast(ctx, "Reminder deleted");
            }
          },
          [&ctx](const RefreshUsageIntent& i) {
            ctx.bridge.refresh_usage();
            if (i.announce) {
              emit_toast(ctx, "Usage refreshed");
            }
          },
          [&ctx](const RefreshWorkspaceFilesIntent& i) {
            ctx.bridge.refresh_workspace_files();
            emit_toast(ctx, i.toast_message);
          },
          [&ctx](const OpenWorkspaceFileIntent& i) {
            const auto normalized = normalize_workspace_rel_path(i.rel_path);
            if (!normalized) {
              emit_toast(ctx, "Invalid workspace path");
              return;
            }
            std::string target_path;
            const auto snap = ctx.bridge.snapshot();
            if (snap) {
              const auto exact_it =
                  std::ranges::find_if(snap->workspace_files, [&normalized](const WorkspaceFileEntry& e) {
                    return !e.is_dir && e.rel_path == *normalized;
                  });
              if (exact_it != snap->workspace_files.end()) {
                target_path = exact_it->rel_path;
              }
            }
            if (target_path.empty()) {
              // Validate directly so files deeper than the bounded workspace index still open.
              if (const auto read_res = ctx.bridge.read_workspace_file(*normalized); read_res.has_value()) {
                target_path = *normalized;
              } else if (read_res.error().kind() == core::ErrorKind::permission_denied) {
                emit_toast(ctx, "Invalid workspace path");
                return;
              } else if (snap) {
                const auto suffix_it =
                    std::ranges::find_if(snap->workspace_files, [&normalized](const WorkspaceFileEntry& e) {
                      if (e.is_dir || e.rel_path.size() <= normalized->size() || !e.rel_path.ends_with(*normalized)) {
                        return false;
                      }
                      return e.rel_path[e.rel_path.size() - normalized->size() - 1U] == '/';
                    });
                if (suffix_it != snap->workspace_files.end()) {
                  target_path = suffix_it->rel_path;
                }
              }
            }
            if (target_path.empty()) {
              emit_toast(ctx, std::format("File not found: {}", *normalized));
              return;
            }
            if (ctx.open_workspace_file) {
              ctx.open_workspace_file(target_path);
            } else if (ctx.set_view) {
              ctx.set_view(NavView::files);
            }
          },
          [&ctx](const ShowToastIntent& i) { emit_toast(ctx, i.text); },
      },
      intent);
}

}  // namespace orangutan::vkui
