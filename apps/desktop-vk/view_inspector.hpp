#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "agent_bridge.hpp"
#include "desktop_model.hpp"
#include "markdown_render.hpp"
#include "primitives.hpp"
#include "text_editor.hpp"
#include "widgets.hpp"

namespace orangutan::vkui {

/// Stable widget focus ID for the inline new-routine title editor.
inline constexpr std::uint64_t kInspectorRoutineTitleFocusId = widget_id("inspector.routine.title");

/// Stable widget focus ID for the inline new-routine trigger description editor.
inline constexpr std::uint64_t kInspectorRoutineTriggerFocusId = widget_id("inspector.routine.trigger");

/// Persistent state for the collapsible 3-tab contextual right inspector.
struct InspectorViewState {
  InspectorTab active_tab{InspectorTab::coding};
  ScrollState scroll{};
  bool waiting_expanded{true};
  bool settled_expanded{true};
  std::string selected_thread_id{};
  bool creating_routine{false};
  TextEditor new_routine_title{true};
  TextEditor new_routine_trigger{true};
  md::DocInteractionState detail_md_state{};
};

/// Host shell callbacks wired into the right context inspector.
struct InspectorCallbacks {
  std::function<void()> on_close{};
  std::function<void(CompanionId)> on_select_agent_dm{};
  std::function<void()> on_open_routines_view{};
  std::function<void(const std::string&)> on_open_file{};
  std::function<void(std::uint64_t focus_id)> on_set_focus{};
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

/// Return the active TextEditor owned by InspectorViewState matching focus_id, or nullptr.
[[nodiscard]] TextEditor* active_editor(InspectorViewState& state, std::uint64_t focus_id) noexcept;

}  // namespace orangutan::vkui
