#pragma once

#include <functional>
#include <string>

#include "doc/markdown_render.hpp"
#include "model/agent_bridge.hpp"
#include "model/types.hpp"
#include "ui/primitives.hpp"
#include "ui/widgets.hpp"

namespace orangutan::vkui {

/// Persistent state for the collapsible 3-tab contextual right inspector.
struct InspectorViewState {
  InspectorTab active_tab{InspectorTab::coding};
  ScrollState scroll{};
  bool waiting_expanded{true};
  bool settled_expanded{true};
  bool show_all_settled{false};
  std::string selected_thread_id{};
  md::DocInteractionState detail_md_state{};
};

/// Host shell callbacks wired into the right context inspector.
struct InspectorCallbacks {
  std::function<void()> on_close{};
  std::function<void(CompanionId)> on_select_agent_dm{};
  std::function<void()> on_open_memory_view{};
  std::function<void(const std::string&)> on_open_memory_note{};
  std::function<void()> on_open_files_view{};
  std::function<void(const std::string&)> on_open_file{};
  bool animate_companions{true};
};

/// Render the collapsible 3-tab contextual right inspector (Threads, Context, Team).
void render_inspector_view(UiCtx& ctx,
                           AgentBridge& bridge,
                           const AgentSnapshot& snap,
                           Rect area,
                           InspectorViewState& state,
                           md::MarkdownCache& md_cache,
                           const InspectorCallbacks& cbs);

}  // namespace orangutan::vkui
