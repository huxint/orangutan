#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

inline constexpr std::uint64_t kAgentsNameEditorId = widget_id("view.agents.name");
inline constexpr std::uint64_t kAgentsHandbookEditorId = widget_id("view.agents.handbook");

/// Persistent UI state for the Agents Studio (Lead Personal Agent customizer + Dynamic Team Specialists).
struct AgentsViewState {
  ScrollState scroll{};
  ScrollState list_scroll{};
  CompanionId selected_agent{CompanionId::oran};
  std::string selected_specialist_name{};  ///< Empty = Lead Personal Agent selected; non-empty = dynamic specialist.
  float left_width{248.0F};
  std::optional<CompanionId> editing_agent{};
  TextEditor name_editor{true};
  TextEditor handbook_editor{false};
  MascotAppearance editing_appearance{MascotAppearance::lead_default()};
  int editing_model_idx{0};
  ReasoningEffort editing_effort{ReasoningEffort::high};
  std::array<float, kMascotShapeCount> pet_bounces{};
};

/// Render the full-page Agents Studio (customizable Lead Agent + dynamic team specialists).
void render_agents_view(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        Rect area,
                        AgentsViewState& state,
                        std::function<void(CompanionId)> on_open_agent_dm,
                        std::function<void(std::uint64_t)> on_set_focus,
                        std::function<void()> on_open_model_defaults = {},
                        std::function<void(const std::string&)> on_open_thread = {},
                        std::function<void(const std::string&)> on_open_conversation = {});

/// Return the active TextEditor matching focus_id in the Agents view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(AgentsViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
