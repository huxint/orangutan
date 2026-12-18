#include "app/dispatcher.hpp"

#include <algorithm>
#include <format>
#include <utility>
#include <variant>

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

void open_chat_composer(const DispatchContext& ctx) {
  if (ctx.set_view) {
    ctx.set_view(NavView::chat);
  }
  if (ctx.set_focus) {
    ctx.set_focus(kChatComposerFocusId);
  }
}

}  // namespace

void dispatch_intent(const DesktopIntent& intent, DispatchContext& ctx) {
  std::visit(
      Overloaded{
          [&](const NewConversationIntent&) {
            if (ctx.bridge.snapshot()->busy) {
              emit_toast(ctx, "Finish or stop the current turn first");
              return;
            }
            if (ctx.bridge.new_conversation().empty()) {
              return;
            }
            open_chat_composer(ctx);
            emit_toast(ctx, "New chat");
          },
          [&](const SelectConversationIntent& i) {
            if (i.conversation_id.empty()) {
              return;
            }
            ctx.bridge.select_conversation(i.conversation_id);
            if (i.mark_read) {
              ctx.bridge.mark_conversation_read(i.conversation_id);
            }
          },
          [&](const RenameConversationIntent& i) {
            if (i.conversation_id.empty() || i.title.empty()) {
              return;
            }
            ctx.bridge.rename_conversation(i.conversation_id, i.title);
            emit_toast(ctx, "Renamed chat");
          },
          [&](const TogglePinConversationIntent& i) {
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
          [&](const DeleteConversationIntent& i) {
            if (i.conversation_id.empty()) {
              return;
            }
            ctx.bridge.delete_conversation(i.conversation_id);
            emit_toast(ctx, i.title.empty() ? std::string{"Deleted chat"} : std::format("Deleted {}", i.title));
          },
          [&](const CreateChannelIntent& i) {
            if (i.title.empty()) {
              return;
            }
            const std::string created_id = ctx.bridge.create_channel(i.title, i.members);
            if (!created_id.empty()) {
              ctx.bridge.select_conversation(created_id);
              ctx.bridge.mark_conversation_read(created_id);
            }
            if (ctx.set_focus) {
              ctx.set_focus(kChatComposerFocusId);
            }
            emit_toast(ctx, std::format("Created channel {}", i.title));
          },
          [&](const SelectAgentDmIntent& i) {
            ctx.bridge.select_agent_dm(i.companion);
            if (i.open_chat) {
              open_chat_composer(ctx);
            }
          },
          [&](const SendMessageIntent& i) {
            if (!ctx.bridge.send_message_with_context(i.text, i.quoted_sender, i.quoted_text, i.attached_files)) {
              emit_toast(ctx, "Wait for the current response to finish");
            }
          },
          [&](const RegenerateResponseIntent&) {
            if (ctx.bridge.regenerate_last_response()) {
              emit_toast(ctx, "Regenerating response…");
            }
          },
          [&](const ToggleReactionIntent& i) { ctx.bridge.toggle_reaction(i.message_id, i.reaction_key); },
          [&](const StopActiveTurnIntent&) {
            if (ctx.converge_chat_reveals) {
              ctx.converge_chat_reveals();
            }
            ctx.bridge.stop_active_turn();
            emit_toast(ctx, "Stopping active turn…");
          },
          [&](const ResolveApprovalIntent& i) {
            ctx.bridge.resolve_approval(i.approval_id, i.approve);
            if (i.target.empty()) {
              emit_toast(ctx, i.approve ? "Action approved" : "Action denied");
            } else {
              emit_toast(ctx, std::format("{} {}", i.approve ? "Approved" : "Denied", i.target));
            }
          },
          [&](const SetLeadCompanionIntent& i) {
            ctx.bridge.set_lead_companion(i.companion);
            if (i.announce) {
              emit_toast(ctx, std::format("{} is now lead", companion_profile(i.companion).name));
            }
          },
          [&](const UpdateAgentConfigIntent& i) {
            ctx.bridge.update_agent_config(i.companion, i.model, i.effort, i.handbook);
            emit_toast(ctx, i.toast_message);
          },
          [&](const SetModelAndEffortIntent& i) {
            ctx.bridge.set_model_and_effort(i.model, i.effort);
            if (!i.model.empty()) {
              ctx.prefs.default_model = i.model;
            }
            ctx.prefs.reasoning_effort = effort_to_string(i.effort);
            if (ctx.mark_prefs_dirty) {
              ctx.mark_prefs_dirty();
            }
            emit_toast(ctx, i.toast_message);
          },
          [&](const SetContextBudgetIntent& i) {
            ctx.bridge.set_context_budget(i.tokens);
            ctx.prefs.context_budget = i.tokens;
            if (ctx.mark_prefs_dirty) {
              ctx.mark_prefs_dirty();
            }
          },
          [&](const SetPermissionPolicyIntent& i) { ctx.bridge.set_permission_policy(i.policy); },
          [&](const AddMemoryNoteIntent& i) {
            ctx.bridge.add_memory_note(i.title, i.body, i.scope);
            emit_toast(ctx, i.toast_message);
          },
          [&](const UpdateMemoryNoteIntent& i) {
            ctx.bridge.update_memory_note(i.id, i.title, i.body, i.scope, i.old_scope);
            emit_toast(ctx, "Note saved");
          },
          [&](const DeleteMemoryNoteIntent& i) {
            ctx.bridge.delete_memory_note(i.id, i.scope);
            emit_toast(ctx, "Note deleted");
          },
          [&](const BackupMemoryIntent&) { ctx.bridge.backup_memory(); },
          [&](const AddCodingThreadIntent& i) {
            ctx.bridge.add_coding_thread(i.title, i.assignee, i.summary, i.pr_tag);
            emit_toast(ctx, "Thread created");
          },
          [&](const RunCodingThreadIntent& i) {
            if (ctx.bridge.run_coding_thread(i.thread_id)) {
              emit_toast(ctx, "Running coding thread…");
              if (!i.conversation_id.empty()) {
                ctx.bridge.select_conversation(i.conversation_id);
                ctx.bridge.mark_conversation_read(i.conversation_id);
              }
              open_chat_composer(ctx);
            } else {
              emit_toast(ctx, "Wait for the active turn to finish");
            }
          },
          [&](const SettleCodingThreadIntent& i) {
            ctx.bridge.settle_coding_thread(i.thread_id);
            emit_toast(ctx, i.toast_message);
          },
          [&](const ReopenCodingThreadIntent& i) {
            ctx.bridge.reopen_coding_thread(i.thread_id);
            emit_toast(ctx, "Thread reopened");
          },
          [&](const DeleteCodingThreadIntent& i) {
            ctx.bridge.delete_coding_thread(i.thread_id);
            emit_toast(ctx, "Thread deleted");
          },
          [&](const AddRoutineIntent& i) {
            ctx.bridge.add_routine(i.title, i.trigger_desc, i.schedule_label, i.icon_kind);
            emit_toast(ctx, "Trigger added");
          },
          [&](const RunRoutineNowIntent& i) {
            if (ctx.bridge.run_routine_now(i.routine_id)) {
              emit_toast(ctx, i.title.empty() ? std::string{"Running trigger…"} : std::format("Running {}", i.title));
              open_chat_composer(ctx);
            } else {
              emit_toast(ctx, "Wait for the active turn to finish");
            }
          },
          [&](const ToggleRoutineIntent& i) { ctx.bridge.toggle_routine(i.routine_id, i.enabled); },
          [&](const DeleteRoutineIntent& i) {
            ctx.bridge.delete_routine(i.routine_id);
            emit_toast(ctx, "Trigger deleted");
          },
          [&](const AddReminderIntent& i) {
            ctx.bridge.add_reminder(i.title, i.due_at_ms);
            emit_toast(ctx, "Reminder added");
          },
          [&](const ToggleReminderIntent& i) { ctx.bridge.toggle_reminder(i.reminder_id, i.completed); },
          [&](const DeleteReminderIntent& i) {
            ctx.bridge.delete_reminder(i.reminder_id);
            emit_toast(ctx, "Reminder deleted");
          },
          [&](const RefreshUsageIntent& i) {
            ctx.bridge.refresh_usage();
            if (i.announce) {
              emit_toast(ctx, "Usage refreshed");
            }
          },
          [&](const RefreshWorkspaceFilesIntent& i) {
            ctx.bridge.refresh_workspace_files();
            emit_toast(ctx, i.toast_message);
          },
          [&](const ShowToastIntent& i) { emit_toast(ctx, i.text); },
      },
      intent);
}

}  // namespace orangutan::vkui
