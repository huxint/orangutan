#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "model/prefs.hpp"
#include "model/types.hpp"

namespace orangutan::vkui {

/// Startup configuration for the in-process `AgentBridge`.
struct AgentBridgeOptions {
  std::string workspace_path{"."};
  std::string state_dir{};
  std::string config_path{};
  bool demo_mode{true};
};

/// Direct in-process bridge between the pure Vulkan UI and Orangutan's C++26
/// `oran-bootstrap` Personal Agent runtime (`AgentSession`, `Fts5Backend`,
/// `ReminderStore`, durable routines table, interactive `permission_ask_rendered`
/// approval broker, and live token/tool telemetry).
class AgentBridge {
public:
  AgentBridge();
  ~AgentBridge();

  AgentBridge(const AgentBridge&) = delete;
  AgentBridge& operator=(const AgentBridge&) = delete;

  bool start(AgentBridgeOptions opts, std::string& error_out);
  void stop();

  [[nodiscard]] std::shared_ptr<const AgentSnapshot> snapshot() const;
  [[nodiscard]] std::uint64_t revision() const noexcept;
  void set_wake_callback(std::function<void()> cb);

  void set_lead_companion(CompanionId id);
  void set_permission_policy(std::string policy);

  std::string new_conversation();
  void select_conversation(std::string id);
  void rename_conversation(std::string id, std::string title);
  void toggle_pin_conversation(std::string id);
  struct DeletedConversation {
    ConversationSummary summary{};
    std::vector<ChatMessage> messages{};
  };
  std::optional<DeletedConversation> delete_conversation(std::string id);
  void restore_conversation(ConversationSummary summary, std::vector<ChatMessage> messages);
  std::string create_channel(std::string title, std::vector<CompanionId> members = {});
  void select_agent_dm(CompanionId companion);
  void mark_conversation_read(std::string id);

  bool send_message(std::string text);
  bool send_message_with_reply(std::string text, std::string quoted_sender, std::string quoted_text);
  bool send_message_with_context(std::string text,
                                 std::string quoted_sender,
                                 std::string quoted_text,
                                 std::vector<std::string> attached_files);
  bool regenerate_last_response();
  void toggle_reaction(std::string msg_id, std::string reaction_key);
  void stop_active_turn();
  void cancel_queued_prompt(std::size_t index);
  void clear_queued_prompts();
  void resolve_approval(std::string approval_id, bool approve);
  void resolve_approval(bool approve);

  void add_memory_note(std::string title, std::string body, std::string scope = "personal");
  void update_memory_note(std::string id,
                          std::string title,
                          std::string body,
                          std::string scope = "personal",
                          std::string old_scope = {});
  std::optional<MemoryNoteView> delete_memory_note(std::string id, std::string scope = "personal");
  void restore_memory_note(MemoryNoteView note);

  void add_reminder(std::string title, std::int64_t due_at_ms);
  void toggle_reminder(std::string id, bool completed);
  std::optional<ReminderView> delete_reminder(std::string id);
  void restore_reminder(ReminderView reminder);

  void toggle_routine(std::string routine_id, bool enabled);
  void add_routine(std::string title,
                   std::string trigger_desc,
                   std::string schedule_label = {},
                   RoutineIconKind icon_kind = RoutineIconKind::git_branch);
  bool run_routine_now(std::string routine_id);
  std::optional<RoutineView> delete_routine(std::string routine_id);
  void restore_routine(RoutineView routine);

  void settle_coding_thread(std::string thread_id);
  void reopen_coding_thread(std::string thread_id);
  bool run_coding_thread(std::string thread_id);
  std::optional<CodingThreadView> delete_coding_thread(std::string thread_id);
  void restore_coding_thread(CodingThreadView thread);
  void add_coding_thread(std::string title, CompanionId assignee, std::string summary = {}, std::string pr_tag = {});

  void update_agent_config(CompanionId id,
                           std::string model,
                           ReasoningEffort effort,
                           std::optional<std::string> handbook = std::nullopt,
                           std::optional<std::string> display_name = std::nullopt,
                           std::optional<MascotAppearance> appearance = std::nullopt);
  void set_model_and_effort(std::string model, ReasoningEffort effort);
  void set_context_budget(std::uint64_t tokens);

  /// Load/save persisted desktop preferences via `io::PrivateDirectory` (no-op in showcase mode).
  [[nodiscard]] DesktopPreferences load_preferences() const;
  void save_preferences(const DesktopPreferences& prefs) const;

  /// Asynchronously back up the long-term FTS5 memory database to `<state_dir>/backups/memory-<ts>.db`.
  void backup_memory();

  void refresh_usage();
  void refresh_workspace_files();
  [[nodiscard]] std::string read_workspace_file(std::string_view rel_path) const;

  /// Populates a realistic multi-agent engineering showcase matching all desktop workflows.
  void seed_showcase_state();

  /// Deterministically truncates the showcase Markdown message to `fraction` (0..1) and marks it streaming.
  void apply_showcase_stream_cut(float fraction);

private:
  bool launch_turn(std::string text,
                   std::string quoted_sender,
                   std::string quoted_text,
                   std::vector<std::string> attached_files,
                   std::string linked_thread_id,
                   bool append_user_message,
                   std::string target_conversation_id = {});

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace orangutan::vkui
