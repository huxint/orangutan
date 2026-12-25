#pragma once

#include <string>
#include <unordered_map>

#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/geometry.hpp"
#include "view/trace_tree.hpp"

namespace orangutan::vkui {

class FontAtlas;
class MotionStore;
struct UiCtx;

/// Persistent per-card animation and expand/collapse state for an inline parallel run tree.
struct ParallelRunUiState {
  bool replay_active{false};
  float replay_elapsed{0.0F};
  std::unordered_map<std::string, bool> branch_expanded{};
  std::unordered_map<std::string, bool> user_toggled{};
};

/// Advances an active Replay clock before layout measurement so measure and render agree pixel-for-pixel.
void step_parallel_run_ui(ParallelRunUiState& state, const ParallelRunView& run, float dt_sec) noexcept;

/// Removes branch expand/toggle entries that no longer correspond to any branch in `run`.
void prune_parallel_run_ui_state(ParallelRunUiState& state, const ParallelRunView& run);

/// Measures the exact logical height of a nested parallel run card at the given logical width.
[[nodiscard]] float measure_parallel_run_card(FontAtlas& atlas,
                                              const ParallelRunView& run,
                                              const ParallelRunUiState& ui_state,
                                              float width,
                                              MotionStore* motion = nullptr);

/// Renders the nested dual-layer parallel run execution tree card and returns its rendered height.
float render_parallel_run_card(UiCtx& ctx,
                               IntentQueue& intents,
                               const ParallelRunView& run,
                               ParallelRunUiState& ui_state,
                               Rect area,
                               bool animate = true);

}  // namespace orangutan::vkui
