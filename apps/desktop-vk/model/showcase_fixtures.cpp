#include "model/showcase_fixtures.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "model/agent_bridge_internal.hpp"

namespace orangutan::vkui {
namespace bridge_detail {

std::vector<UsageEventRecord> generate_showcase_usage_events(std::int64_t now_epoch_ms) {
  std::vector<UsageEventRecord> events;
  events.reserve(2200U);

  auto pseudo = [](std::uint64_t x) noexcept -> double {
    x ^= x >> 30U;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27U;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31U;
    return static_cast<double>(x & 0xFFFFULL) / 65535.0;
  };

  struct AgentProfileWeight {
    CompanionId id;
    double base_weight;
    double hatch_ratio;
    double usd_per_m;
  };
  constexpr std::array<AgentProfileWeight, kCompanionCount> kWeights{{
      {CompanionId::fern, 1.45, 0.44, 4.2},
      {CompanionId::oran, 0.98, 0.28, 7.5},
      {CompanionId::scout, 0.72, 0.22, 3.6},
      {CompanionId::pebble, 0.46, 0.16, 6.2},
      {CompanionId::moss, 0.34, 0.08, 1.4},
      {CompanionId::pip, 0.22, 0.05, 1.1},
      {CompanionId::owl, 0.31, 0.14, 5.2},
      {CompanionId::star, 0.18, 0.06, 2.4},
  }};

  constexpr int kTotalHours = 30 * 24;
  for (int h = 0; h < kTotalHours; ++h) {
    const int hours_ago = kTotalHours - 1 - h;
    const std::int64_t ts = now_epoch_ms - static_cast<std::int64_t>(hours_ago) * kHourMs;
    const int hour_of_day = h % 24;
    const double diurnal = (hour_of_day >= 9 && hour_of_day <= 22) ? 1.0 : 0.16;

    double sprint = 0.45;
    if (hours_ago >= 6 && hours_ago <= 18) {
      sprint = 2.6;
    } else if (hours_ago >= 38 && hours_ago <= 52) {
      sprint = 3.2;
    } else if (hours_ago >= 62 && hours_ago <= 74) {
      sprint = 1.9;
    } else if (hours_ago >= 112 && hours_ago <= 126) {
      sprint = 1.65;
    } else if (hours_ago >= 200 && hours_ago <= 230) {
      sprint = 1.8;
    } else if (hours_ago >= 420 && hours_ago <= 450) {
      sprint = 2.1;
    }

    for (std::size_t a = 0U; a < kWeights.size(); ++a) {
      const auto& w = kWeights[a];
      const double r = pseudo(static_cast<std::uint64_t>(h) * 31ULL + a * 997ULL + 17ULL);
      // Leave quiet hourly slots so sparklines preserve realistic peaks and gaps.
      const double threshold = (hours_ago < 24) ? 0.34 : 0.48;
      if (r < threshold) {
        continue;
      }
      const double burst = std::pow((r - threshold) / (1.0 - threshold), 1.65);
      const double raw_tokens = (280000.0 + burst * 5400000.0) * w.base_weight * diurnal * sprint;
      const auto total_tok = static_cast<std::uint64_t>(std::max(12000.0, raw_tokens));
      const double hatch_jitter = 0.75 + 0.5 * pseudo(static_cast<std::uint64_t>(h) * 73ULL + a * 131ULL);
      const double h_ratio = std::clamp(w.hatch_ratio * hatch_jitter, 0.0, 0.72);
      const auto hatched_tok = static_cast<std::uint64_t>(static_cast<double>(total_tok) * h_ratio);
      const auto solid_tok = total_tok - hatched_tok;
      const double solid_cost = (static_cast<double>(solid_tok) / 1'000'000.0) * w.usd_per_m;
      const double hatched_cost = (static_cast<double>(hatched_tok) / 1'000'000.0) * w.usd_per_m * 1.15;
      events.push_back(UsageEventRecord{
          .timestamp_ms = ts,
          .companion = w.id,
          .tokens = solid_tok,
          .hatched_tokens = hatched_tok,
          .cost_usd = solid_cost,
          .hatched_cost_usd = hatched_cost,
      });
    }
  }
  return events;
}

}  // namespace bridge_detail

void apply_showcase_approval_resolution(AgentSnapshot& state, std::string_view approval_id, bool approve) {
  std::string resolved_target = "RELEASE_CHECKLIST.md";
  auto next_approvals = state.pending_approvals.copy_vec();
  if (const auto it = std::ranges::find(next_approvals, approval_id, &PendingApprovalView::id);
      it != next_approvals.end()) {
    if (!it->target.empty()) {
      resolved_target = it->target;
    }
    next_approvals.erase(it);
  }
  state.pending_approvals = SharedVec<PendingApprovalView>::from(std::move(next_approvals));

  if (!state.pending_approvals.empty()) {
    state.pending_approval = state.pending_approvals.front();
  } else {
    state.pending_approval.reset();
    state.waiting_agent_banner.clear();
  }

  auto next_tools = state.computer.recent_tools.copy_vec();
  bool tools_changed = false;
  for (auto& tl : next_tools) {
    if (tl.status == "running" && (tl.target == resolved_target || tl.id == "tl-2")) {
      tl.status = approve ? "done" : "denied";
      tl.output_excerpt = approve ? std::format("Written {}", resolved_target) : "Write denied by user";
      tl.duration_ms = approve ? 42U : 0U;
      tools_changed = true;
    }
  }
  if (tools_changed) {
    state.computer.recent_tools = SharedVec<ToolExecutionEntry>::from(std::move(next_tools));
  }

  state.active_mood = approve ? CompanionMood::celebrating : CompanionMood::idle;
  state.status_line = approve ? std::format("Approved {} write", resolved_target) : "Declined write action";
}

}  // namespace orangutan::vkui
