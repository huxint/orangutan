#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "agent_bridge.hpp"
#include "desktop_model.hpp"
#include "markdown_ast.hpp"
#include "markdown_render.hpp"
#include "primitives.hpp"
#include "text_editor.hpp"
#include "widgets.hpp"

namespace orangutan::vkui {

/// Persistent UI state for the Memory & Handbook full-page view.
struct MemoryViewState {
  ScrollState scroll{};
  ScrollState list_scroll{};
  int scope_filter{0};
  TextEditor search_editor{true};
  bool creating_note{false};
  TextEditor title_editor{true};
  TextEditor body_editor{false};
  int new_scope_idx{0};
  float left_width{280.0F};
  std::string selected_note_id{};
  md::DocInteractionState md_state{};
};

/// Render the full-page SQLite FTS5 Memory & Handbook notes view.
void render_memory_view(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        Rect area,
                        MemoryViewState& state,
                        md::MarkdownCache& md_cache,
                        std::function<void(std::uint64_t)> on_set_focus);

/// Return the active TextEditor matching focus_id in the Memory view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(MemoryViewState& state, std::uint64_t focus_id);

/// Persistent UI state for the Routines & Scheduled Reminders full-page view.
struct RoutinesViewState {
  ScrollState scroll{};
  ScrollState reminders_scroll{};
  bool creating_routine{false};
  TextEditor routine_title{true};
  TextEditor routine_trigger{true};
  TextEditor reminder_title{true};
  int reminder_delay_idx{0};
  float split_ratio{0.56F};
};

/// Render the 2-column Automation Routines & Scheduled Reminders full-page view.
void render_routines_view(UiCtx& ctx,
                          AgentBridge& bridge,
                          const AgentSnapshot& snap,
                          Rect area,
                          RoutinesViewState& state,
                          std::function<void(std::uint64_t)> on_set_focus);

/// Return the active TextEditor matching focus_id in the Routines view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(RoutinesViewState& state, std::uint64_t focus_id);

/// Persistent UI state for the Workspace Files Explorer & syntax-highlighted preview view.
struct FilesViewState {
  ScrollState tree_scroll{};
  ScrollState preview_scroll{};
  TextEditor filter_editor{true};
  std::string selected_path{};
  std::string cached_path{};
  std::string cached_content{};
  bool cached_truncated{false};
  std::vector<md::CodeLine> cached_code_lines{};
  float tree_width{264.0F};
  md::DocInteractionState md_state{};
};

/// Render the 2-pane Workspace Files Explorer with live Markdown and syntax-highlighted code preview.
void render_files_view(UiCtx& ctx,
                       AgentBridge& bridge,
                       const AgentSnapshot& snap,
                       Rect area,
                       FilesViewState& state,
                       md::MarkdownCache& md_cache,
                       std::function<void(std::uint64_t)> on_set_focus);

/// Return the active TextEditor matching focus_id in the Files view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(FilesViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
