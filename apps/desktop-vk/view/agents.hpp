#pragma once

#include <cstdint>
#include <functional>
#include <optional>

#include "model/agent_bridge.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

/// Persistent UI state for the Agents Team Studio full-page master-detail view.
struct AgentsViewState {
  ScrollState scroll{};
  ScrollState list_scroll{};
  CompanionId selected_agent{CompanionId::oran};
  float left_width{248.0F};
  std::optional<CompanionId> editing_agent{};
  TextEditor handbook_editor{false};
  int editing_model_idx{0};
  ReasoningEffort editing_effort{ReasoningEffort::high};
  float pet_bounces[6]{};
};

/// Render the full-page Agents Team Studio (animated 2D mascots, status, inline configuration).
void render_agents_view(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        Rect area,
                        AgentsViewState& state,
                        std::function<void(CompanionId)> on_open_agent_dm,
                        std::function<void(std::uint64_t)> on_set_focus,
                        std::function<void()> on_open_model_defaults = {},
                        std::function<void(const std::string&)> on_open_thread = {});

/// Return the active TextEditor matching focus_id in the Agents view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(AgentsViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
