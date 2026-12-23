#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "model/companion.hpp"
#include "model/types.hpp"

namespace orangutan::vkui {

// ---------------------------------------------------------------------------
// Declarative UI Intents
//
// Views emit these pure value actions into an `IntentQueue` instead of
// mutating `AgentBridge` directly, keeping `desktop-vk-view` free of runtime,
// SQLite, and Asio dependencies.
// ---------------------------------------------------------------------------

struct NewConversationIntent {};

struct SelectConversationIntent {
  std::string conversation_id{};
  bool mark_read{true};
};

struct RenameConversationIntent {
  std::string conversation_id{};
  std::string title{};
};

struct TogglePinConversationIntent {
  std::string conversation_id{};
};

struct DeleteConversationIntent {
  std::string conversation_id{};
  std::string title{};
};

struct CreateChannelIntent {
  std::string title{};
  std::vector<CompanionId> members{};
};

struct SelectAgentDmIntent {
  CompanionId companion{CompanionId::oran};
  bool open_chat{true};
};

struct SendMessageIntent {
  std::string text{};
  std::string quoted_sender{};
  std::string quoted_text{};
  std::vector<std::string> attached_files{};
};

struct RegenerateResponseIntent {};

struct ToggleReactionIntent {
  std::string message_id{};
  std::string reaction_key{};
};

struct StopActiveTurnIntent {};

struct CancelQueuedPromptIntent {
  std::size_t index{0U};
};

struct ClearQueuedPromptsIntent {};

struct ResolveApprovalIntent {
  std::string approval_id{};
  bool approve{false};
  std::string target{};
};

struct SetLeadCompanionIntent {
  CompanionId companion{CompanionId::oran};
  bool announce{true};
};

struct UpdateAgentConfigIntent {
  CompanionId companion{CompanionId::oran};
  std::string model{};
  ReasoningEffort effort{ReasoningEffort::high};
  std::optional<std::string> handbook{};
  std::optional<std::string> display_name{};
  std::optional<MascotAppearance> appearance{};
  std::string toast_message{};
};

struct SetModelAndEffortIntent {
  std::string model{};
  ReasoningEffort effort{ReasoningEffort::high};
  std::string toast_message{};
};

struct SetContextBudgetIntent {
  std::uint64_t tokens{200000U};
};

struct SetPermissionPolicyIntent {
  std::string policy{};
};

struct AddMemoryNoteIntent {
  std::string title{};
  std::string body{};
  std::string scope{"personal"};
  std::string toast_message{};
};

struct UpdateMemoryNoteIntent {
  std::string id{};
  std::string title{};
  std::string body{};
  std::string scope{"personal"};
  std::string old_scope{};
};

struct DeleteMemoryNoteIntent {
  std::string id{};
  std::string scope{"personal"};
};

struct BackupMemoryIntent {};

struct AddCodingThreadIntent {
  std::string title{};
  CompanionId assignee{CompanionId::scout};
  std::string summary{};
  std::string pr_tag{};
};

struct RunCodingThreadIntent {
  std::string thread_id{};
  std::string conversation_id{};
};

struct SettleCodingThreadIntent {
  std::string thread_id{};
  std::string toast_message{};
};

struct ReopenCodingThreadIntent {
  std::string thread_id{};
};

struct DeleteCodingThreadIntent {
  std::string thread_id{};
};

struct AddRoutineIntent {
  std::string title{};
  std::string trigger_desc{};
  std::string schedule_label{"Custom"};
  RoutineIconKind icon_kind{RoutineIconKind::git_branch};
};

struct RunRoutineNowIntent {
  std::string routine_id{};
  std::string title{};
};

struct ToggleRoutineIntent {
  std::string routine_id{};
  bool enabled{true};
};

struct DeleteRoutineIntent {
  std::string routine_id{};
};

struct AddReminderIntent {
  std::string title{};
  std::int64_t due_at_ms{0};
};

struct ToggleReminderIntent {
  std::string reminder_id{};
  bool completed{false};
};

struct DeleteReminderIntent {
  std::string reminder_id{};
};

struct RefreshUsageIntent {
  bool announce{false};
};

struct RefreshWorkspaceFilesIntent {
  std::string toast_message{};
};

struct OpenWorkspaceFileIntent {
  std::string rel_path{};
};

struct ShowToastIntent {
  std::string text{};
};

using DesktopIntent = std::variant<NewConversationIntent,
                                   SelectConversationIntent,
                                   RenameConversationIntent,
                                   TogglePinConversationIntent,
                                   DeleteConversationIntent,
                                   CreateChannelIntent,
                                   SelectAgentDmIntent,
                                   SendMessageIntent,
                                   RegenerateResponseIntent,
                                   ToggleReactionIntent,
                                   StopActiveTurnIntent,
                                   CancelQueuedPromptIntent,
                                   ClearQueuedPromptsIntent,
                                   ResolveApprovalIntent,
                                   SetLeadCompanionIntent,
                                   UpdateAgentConfigIntent,
                                   SetModelAndEffortIntent,
                                   SetContextBudgetIntent,
                                   SetPermissionPolicyIntent,
                                   AddMemoryNoteIntent,
                                   UpdateMemoryNoteIntent,
                                   DeleteMemoryNoteIntent,
                                   BackupMemoryIntent,
                                   AddCodingThreadIntent,
                                   RunCodingThreadIntent,
                                   SettleCodingThreadIntent,
                                   ReopenCodingThreadIntent,
                                   DeleteCodingThreadIntent,
                                   AddRoutineIntent,
                                   RunRoutineNowIntent,
                                   ToggleRoutineIntent,
                                   DeleteRoutineIntent,
                                   AddReminderIntent,
                                   ToggleReminderIntent,
                                   DeleteReminderIntent,
                                   RefreshUsageIntent,
                                   RefreshWorkspaceFilesIntent,
                                   OpenWorkspaceFileIntent,
                                   ShowToastIntent>;

/// Per-frame ordered queue of user intents emitted by views and drained by the app shell.
class IntentQueue {
public:
  void push(DesktopIntent intent) {
    pending_.push_back(std::move(intent));
  }

  template <typename T>
  void emplace(T&& intent) {
    pending_.emplace_back(std::forward<T>(intent));
  }

  [[nodiscard]] bool empty() const noexcept {
    return pending_.empty();
  }

  [[nodiscard]] std::size_t size() const noexcept {
    return pending_.size();
  }

  [[nodiscard]] std::vector<DesktopIntent> take() noexcept {
    std::vector<DesktopIntent> out;
    out.swap(pending_);
    return out;
  }

  void clear() noexcept {
    pending_.clear();
  }

private:
  std::vector<DesktopIntent> pending_{};
};

}  // namespace orangutan::vkui
