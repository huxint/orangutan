#pragma once

#include <span>
#include <string>
#include <unordered_map>

#include "model/agent_bridge.hpp"
#include "model/types.hpp"
#include "text/font_atlas.hpp"
#include "ui/primitives.hpp"
#include "ui/widgets.hpp"

namespace orangutan::vkui {

/// Persistent per-card animation and expand/collapse state for an inline parallel run tree.
struct ParallelRunUiState {
  bool replay_active{false};
  float replay_elapsed{0.0F};
  std::unordered_map<std::string, bool> branch_expanded{};
  std::unordered_map<std::string, bool> user_toggled{};
};

/// Advances an active Replay clock before layout measurement so measure and render agree pixel-for-pixel.
void step_parallel_run_ui(ParallelRunUiState& state, const ParallelRunView& run, float dt_sec) noexcept;

/// Measures the exact logical height of a nested parallel run card at the given logical width.
[[nodiscard]] float measure_parallel_run_card(FontAtlas& atlas,
                                              const ParallelRunView& run,
                                              const ParallelRunUiState& ui_state,
                                              float width,
                                              MotionStore* motion = nullptr);

/// Renders the nested dual-layer parallel run execution tree card and returns its rendered height.
float render_parallel_run_card(UiCtx& ctx,
                               AgentBridge& bridge,
                               const ParallelRunView& run,
                               ParallelRunUiState& ui_state,
                               Rect area,
                               bool animate = true);

/// Renders a collapsible rounded-elbow execution trace tree for Tasks and returns its consumed height.
float render_trace_steps_tree(UiCtx& ctx,
                              Rect area,
                              std::span<const ParallelRunStep> steps,
                              float elapsed_sec,
                              CodingThreadStatus status,
                              bool& expanded);

}  // namespace orangutan::vkui
