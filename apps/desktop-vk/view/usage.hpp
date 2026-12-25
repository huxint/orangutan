#pragma once

#include <functional>

#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/primitives.hpp"
#include "ui/widgets.hpp"

namespace orangutan::vkui {

/// Persistent UI state for the Token Usage & Cost Analytics full-page view.
struct UsageViewState {
  UsageRange range{UsageRange::d7};
  UsageMetric metric{UsageMetric::tokens};
  ScrollState scroll{};
  int hovered_bucket{-1};
};

/// Render the full-page Token Usage & Cost Analytics view (stacked hatched chart + shared-scale agent sparklines).
void render_usage_view(UiCtx& ctx,
                       IntentQueue& intents,
                       const AgentSnapshot& snap,
                       Rect area,
                       UsageViewState& state,
                       const std::function<void(CompanionId)>& on_open_agent);

}  // namespace orangutan::vkui
