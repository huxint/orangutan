#pragma once

#include <cstdint>
#include <functional>
#include <span>

#include "model/types.hpp"
#include "ui/geometry.hpp"

namespace orangutan::vkui {

struct UiCtx;

/// Renders a collapsible rounded-elbow execution trace tree and returns its consumed height.
/// Pass a non-zero `widget_salt` (e.g. `widget_id(thread.id)`) so multiple trees maintain independent springs.
float render_trace_steps_tree(UiCtx& ctx,
                              Rect area,
                              std::span<const ParallelRunStep> steps,
                              float elapsed_sec,
                              CodingThreadStatus status,
                              bool expanded,
                              std::function<void()> on_toggle,
                              std::uint64_t widget_salt = 0ULL);

/// Compatibility overload toggling `expanded` in place; `expanded` must outlive `ctx.dispatch_click()`.
float render_trace_steps_tree(UiCtx& ctx,
                              Rect area,
                              std::span<const ParallelRunStep> steps,
                              float elapsed_sec,
                              CodingThreadStatus status,
                              bool& expanded,
                              std::uint64_t widget_salt = 0ULL);

}  // namespace orangutan::vkui
