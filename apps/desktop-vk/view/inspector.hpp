#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/ui_ctx.hpp"
#include "view/parallel_run.hpp"

namespace orangutan::vkui {

namespace md {
class MarkdownCache;
}  // namespace md

/// Persistent state for the collapsible 3-tab conversation-scoped right inspector.
struct InspectorViewState {
  InspectorTab active_tab{InspectorTab::coding};
  ScrollState scroll{};
  std::string last_conversation_id{};
  std::string selected_team_run_id{};
  std::unordered_map<std::string, ParallelRunUiState> team_run_ui{};
  std::unordered_set<std::string> expanded_tools{};
  std::unordered_set<std::string> expanded_files{};
};

/// Host shell callbacks wired into the right context inspector.
struct InspectorCallbacks {
  std::function<void()> on_close{};
  std::function<void(CompanionId)> on_select_agent_dm{};
  std::function<void()> on_open_memory_view{};
  std::function<void(const std::string&)> on_open_memory_note{};
  std::function<void()> on_open_files_view{};
  std::function<void(const std::string&)> on_open_file{};
  std::function<void()> on_open_agents_view{};
  bool animate_companions{true};
  bool show_close_button{true};
  float header_right_inset{0.0F};
};

/// Render the collapsible 3-tab conversation-scoped right inspector (Activity, Context, Members).
void render_inspector_view(UiCtx& ctx,
                           IntentQueue& intents,
                           const AgentSnapshot& snap,
                           Rect area,
                           InspectorViewState& state,
                           md::MarkdownCache& md_cache,
                           const InspectorCallbacks& cbs);

}  // namespace orangutan::vkui
