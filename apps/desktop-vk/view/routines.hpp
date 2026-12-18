#pragma once

#include <cstdint>
#include <functional>

#include "model/agent_bridge.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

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
                          std::function<void(std::uint64_t)> on_set_focus,
                          std::function<void()> on_after_run = {});

/// Return the active TextEditor matching focus_id in the Routines view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(RoutinesViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
