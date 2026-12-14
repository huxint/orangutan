#include "view_usage.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

constexpr float kMaxContentWidth = 1160.0F;
constexpr float kHeaderHeight = 54.0F;
constexpr float kFilterBarHeight = 44.0F;
constexpr float kCardPadX = 22.0F;
constexpr float kCardPadY = 16.0F;
constexpr float kChartPlotHeight = 224.0F;
constexpr float kYAxisWidth = 54.0F;
constexpr float kAgentRowHeight = 42.0F;
constexpr std::size_t kMaxLegendAgents = 6U;

constexpr std::uint64_t kUsageScrollId = widget_id("view.usage.scroll");

[[nodiscard]] std::string trim_trailing_dot_zero(std::string s) {
  if (s.size() >= 2U && s.ends_with(".0")) {
    s.resize(s.size() - 2U);
  }
  return s;
}

[[nodiscard]] std::string format_tokens_compact(double value, bool trim_zero) {
  if (value <= 0.0) {
    return "0";
  }
  auto fmt_unit = [trim_zero](double scaled, std::string_view suffix) -> std::string {
    std::string num = std::format("{:.1f}", scaled);
    if (trim_zero) {
      num = trim_trailing_dot_zero(std::move(num));
    }
    num.append(suffix);
    return num;
  };
  if (value >= 1'000'000'000.0) {
    return fmt_unit(value / 1'000'000'000.0, "B");
  }
  if (value >= 1'000'000.0) {
    return fmt_unit(value / 1'000'000.0, "M");
  }
  if (value >= 1'000.0) {
    return fmt_unit(value / 1'000.0, "K");
  }
  return std::format("{:.0f}", value);
}

[[nodiscard]] std::string format_tokens_row(std::uint64_t tokens) {
  return format_tokens_compact(static_cast<double>(tokens), false);
}

[[nodiscard]] std::string format_cost_row(double usd) {
  if (usd <= 0.0) {
    return "$0.00";
  }
  if (usd < 0.01) {
    return "<$0.01";
  }
  const std::string raw = std::format("{:.2f}", usd);
  const std::size_t dot = raw.find('.');
  const std::size_t int_len = (dot == std::string::npos) ? raw.size() : dot;
  if (int_len <= 3U) {
    return "$" + raw;
  }
  std::string out;
  out.reserve(raw.size() + 3U);
  out.push_back('$');
  for (std::size_t i = 0U; i < int_len; ++i) {
    if (i > 0U && (int_len - i) % 3U == 0U) {
      out.push_back(',');
    }
    out.push_back(raw[i]);
  }
  if (dot != std::string::npos) {
    out.append(raw.substr(dot));
  }
  return out;
}

[[nodiscard]] std::string format_cost_axis(double usd) {
  if (usd <= 0.0) {
    return "$0";
  }
  if (usd >= 10.0) {
    const double rounded = std::round(usd);
    if (std::abs(usd - rounded) < 0.01) {
      return std::format("${:.0f}", rounded);
    }
    return std::format("${:.1f}", usd);
  }
  if (usd >= 1.0) {
    const double rounded = std::round(usd);
    if (std::abs(usd - rounded) < 0.01) {
      return std::format("${:.0f}", rounded);
    }
    return std::format("${:.2f}", usd);
  }
  return std::format("${:.2f}", usd);
}

[[nodiscard]] std::string format_share_pct(double pct) {
  if (pct <= 0.05) {
    return "0%";
  }
  if (pct < 1.0) {
    return "<1%";
  }
  return std::format("{:.0f}%", std::round(pct));
}

/// Choose a clean chart ceiling divisible by 4 so 0 / 25% / 50% / 75% / 100% ticks stay crisp.
[[nodiscard]] double nice_axis_ceiling(double raw_max, bool is_cost) noexcept {
  if (raw_max <= 0.0) {
    return is_cost ? 4.0 : 1000.0;
  }
  const double exp10 = std::pow(10.0, std::floor(std::log10(raw_max)));
  const double norm = raw_max / exp10;
  constexpr std::array<double, 6> kNiceSteps{1.0, 2.0, 4.0, 5.0, 8.0, 10.0};
  for (const double step : kNiceSteps) {
    if (norm <= step) {
      return step * exp10;
    }
  }
  return 10.0 * exp10;
}

[[nodiscard]] int range_to_index(UsageRange r) noexcept {
  switch (r) {
    case UsageRange::h24:
      return 0;
    case UsageRange::d7:
      return 1;
    case UsageRange::d30:
      return 2;
  }
  return 1;
}

[[nodiscard]] UsageRange index_to_range(int idx) noexcept {
  switch (idx) {
    case 0:
      return UsageRange::h24;
    case 2:
      return UsageRange::d30;
    default:
      return UsageRange::d7;
  }
}

struct LegendEntry {
  std::string label;
  Color color;
  bool hatched{false};
  float width{0.0F};
};

[[nodiscard]] std::vector<LegendEntry>
build_legend_entries(FontAtlas& atlas, const Theme& th, std::span<const AgentUsageSummary* const> agents) {
  std::vector<LegendEntry> items;
  items.reserve(kMaxLegendAgents + 2U);

  const std::size_t shown = std::min(agents.size(), kMaxLegendAgents);
  for (std::size_t i = 0U; i < shown; ++i) {
    const auto& agent = *agents[i];
    const float tw = atlas.measure_text(agent.agent_name, 11.5F, FontStyle::regular);
    items.push_back(LegendEntry{
        .label = agent.agent_name,
        .color = th.chart_colors[agent.color_index % th.chart_colors.size()],
        .hatched = false,
        .width = 8.0F + 6.0F + tw,
    });
  }
  if (agents.size() > kMaxLegendAgents) {
    std::string others = std::format("{} others", agents.size() - kMaxLegendAgents);
    const float tw = atlas.measure_text(others, 11.5F, FontStyle::regular);
    items.push_back(LegendEntry{
        .label = std::move(others),
        .color = th.chart_colors[7],
        .hatched = false,
        .width = 8.0F + 6.0F + tw,
    });
  }

  constexpr std::string_view kHatchedLabel = "Hatched: Coding threads";
  const float htw = atlas.measure_text(kHatchedLabel, 11.5F, FontStyle::regular);
  items.push_back(LegendEntry{
      .label = std::string{kHatchedLabel},
      .color = th.muted.with_alpha(0.75F),
      .hatched = true,
      .width = 8.0F + 6.0F + htw,
  });
  return items;
}

[[nodiscard]] float measure_legend_height(const std::vector<LegendEntry>& items, float max_w) noexcept {
  if (items.empty()) {
    return 0.0F;
  }
  constexpr float kGapX = 16.0F;
  constexpr float kRowH = 20.0F;
  float x = 0.0F;
  int rows = 1;
  for (const auto& item : items) {
    if (x > 0.0F && x + item.width > max_w) {
      ++rows;
      x = 0.0F;
    }
    x += item.width + kGapX;
  }
  return static_cast<float>(rows) * kRowH;
}

struct HoverPopoverInfo {
  bool visible{false};
  Rect anchor{};
  int bucket_index{-1};
};

void draw_bucket_popover(UiCtx& ctx,
                         Rect bounds,
                         const UsageRangeSeries& series,
                         int bucket_idx,
                         Rect anchor,
                         bool is_cost) {
  if (bucket_idx < 0 || static_cast<std::size_t>(bucket_idx) >= series.buckets.size()) {
    return;
  }
  const UsageBucket& bucket = series.buckets[static_cast<std::size_t>(bucket_idx)];
  const Theme& th = ctx.theme;

  struct ContribRow {
    std::string name;
    Color color;
    double value{0.0};
    double hatched{0.0};
  };
  std::vector<ContribRow> rows;
  rows.reserve(bucket.per_agent.size());
  double total_hatched_cost = 0.0;
  for (const auto& seg : bucket.per_agent) {
    const double val =
        is_cost ? (seg.cost_usd + seg.hatched_cost_usd) : static_cast<double>(seg.tokens + seg.hatched_tokens);
    const double hval = is_cost ? seg.hatched_cost_usd : static_cast<double>(seg.hatched_tokens);
    total_hatched_cost += seg.hatched_cost_usd;
    if (val <= 0.0) {
      continue;
    }
    rows.push_back(ContribRow{
        .name = std::string{companion_profile(seg.companion_id).name},
        .color = th.chart_colors[seg.color_index % th.chart_colors.size()],
        .value = val,
        .hatched = hval,
    });
  }
  std::ranges::sort(rows, [](const ContribRow& a, const ContribRow& b) { return a.value > b.value; });
  constexpr std::size_t kMaxRows = 5U;
  const std::size_t shown_rows = std::min(rows.size(), kMaxRows);

  const double hatched_total = is_cost ? total_hatched_cost : static_cast<double>(bucket.total_hatched_tokens);
  const bool show_hatched_footer = hatched_total > 0.0;

  constexpr float kPopW = 244.0F;
  constexpr float kPadX = 14.0F;
  constexpr float kPadY = 12.0F;
  constexpr float kHeaderH = 22.0F;
  constexpr float kRowH = 21.0F;
  const float body_h = shown_rows > 0U ? static_cast<float>(shown_rows) * kRowH : 22.0F;
  const float footer_h = show_hatched_footer ? 24.0F : 0.0F;
  const float pop_h = kPadY * 2.0F + kHeaderH + 10.0F + body_h + footer_h;

  float px = anchor.x + anchor.w + 12.0F;
  if (px + kPopW > bounds.x + bounds.w - 12.0F) {
    px = anchor.x - kPopW - 12.0F;
  }
  px = std::clamp(px, bounds.x + 10.0F, std::max(bounds.x + 10.0F, bounds.x + bounds.w - kPopW - 10.0F));

  float py = anchor.y + 8.0F;
  if (py + pop_h > bounds.y + bounds.h - 10.0F) {
    py = bounds.y + bounds.h - pop_h - 10.0F;
  }
  py = std::max(bounds.y + 10.0F, py);

  const Rect box{px, py, kPopW, pop_h};
  const Color pop_shadow = th.dark ? hex(0x000000, 0.28F) : hex(0x161922, 0.045F);
  ctx.dl.shadow(box, 8.0F, 9.0F, 2.0F, pop_shadow);
  ctx.dl.rect(box, 8.0F, th.raised, th.line, 1.0F);

  const std::string total_str =
      is_cost ? format_cost_row(bucket.total_cost_usd) : format_tokens_row(bucket.total_tokens);
  const float total_w = ctx.atlas.measure_text(total_str, 12.5F, FontStyle::semibold);

  float y = box.y + kPadY;
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 box.x + kPadX,
                                 y,
                                 kHeaderH,
                                 bucket.label,
                                 12.0F,
                                 th.text,
                                 FontStyle::semibold,
                                 std::max(10.0F, kPopW - kPadX * 2.0F - total_w - 8.0F),
                                 true);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 box.x + kPopW - kPadX - total_w,
                                 y,
                                 kHeaderH,
                                 total_str,
                                 12.5F,
                                 th.accent,
                                 FontStyle::semibold);
  y += kHeaderH + 4.0F;
  ctx.dl.divider(box.x + kPadX, y, kPopW - kPadX * 2.0F, th.line_soft, 1.0F);
  y += 6.0F;

  if (shown_rows == 0U) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   box.x + kPadX,
                                   y,
                                   20.0F,
                                   "No activity in this slot",
                                   11.5F,
                                   th.muted,
                                   FontStyle::regular);
    return;
  }

  for (std::size_t i = 0U; i < shown_rows; ++i) {
    const auto& row = rows[i];
    const std::string val_str =
        is_cost ? format_cost_row(row.value) : format_tokens_row(static_cast<std::uint64_t>(row.value));
    const float vw = ctx.atlas.measure_text(val_str, 11.5F, FontStyle::medium);

    ctx.dl.rect(Rect{box.x + kPadX, y + (kRowH - 8.0F) * 0.5F, 8.0F, 8.0F}, 2.5F, row.color);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   box.x + kPadX + 14.0F,
                                   y,
                                   kRowH,
                                   row.name,
                                   11.8F,
                                   th.subtext,
                                   FontStyle::medium,
                                   std::max(10.0F, kPopW - kPadX * 2.0F - 18.0F - vw),
                                   true);
    ctx.atlas
        .draw_text_centered_y(ctx.dl, box.x + kPopW - kPadX - vw, y, kRowH, val_str, 11.5F, th.text, FontStyle::medium);
    y += kRowH;
  }

  if (show_hatched_footer) {
    y += 4.0F;
    ctx.dl.divider(box.x + kPadX, y, kPopW - kPadX * 2.0F, th.line_soft, 1.0F);
    y += 4.0F;
    const std::string hatch_str =
        is_cost ? format_cost_row(hatched_total) : format_tokens_row(static_cast<std::uint64_t>(hatched_total));
    const float hw = ctx.atlas.measure_text(hatch_str, 11.0F, FontStyle::medium);
    ctx.dl.rect_hatched(Rect{box.x + kPadX, y + 4.0F, 8.0F, 8.0F},
                        2.0F,
                        th.muted.with_alpha(0.75F),
                        th.chart_hatch_stripe,
                        3.5F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   box.x + kPadX + 14.0F,
                                   y,
                                   16.0F,
                                   "Coding threads",
                                   11.0F,
                                   th.muted,
                                   FontStyle::regular);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   box.x + kPopW - kPadX - hw,
                                   y,
                                   16.0F,
                                   hatch_str,
                                   11.0F,
                                   th.subtext,
                                   FontStyle::medium);
  }
}

}  // namespace

void render_usage_view(UiCtx& ctx,
                       AgentBridge& bridge,
                       const AgentSnapshot& snap,
                       Rect area,
                       UsageViewState& state,
                       std::function<void(CompanionId)> on_open_agent) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const bool is_cost = (state.metric == UsageMetric::cost);
  const UsageRangeSeries& series = snap.usage.series(state.range);

  // Full canvas background (crisp light-tinted rail canvas in light mode, obsidian bg in dark mode).
  const Color canvas_bg = th.dark ? th.bg : th.rail;
  ctx.dl.rect(area, 0.0F, canvas_bg);

  // Unified architectural margin grid: Header, Filter bar, and Analytics panels share ONE exact left/right edge.
  const float pad_x = std::clamp((area.w - kMaxContentWidth) * 0.5F, 28.0F, 96.0F);
  const float content_x = std::round(area.x + pad_x);
  const float content_w = std::max(260.0F, std::round(area.w - pad_x * 2.0F));
  const float content_right = content_x + content_w;

  // -------------------------------------------------------------------------
  // Sleek 54px Pinned Header Strip
  // -------------------------------------------------------------------------
  const Rect header_rect{area.x, area.y, area.w, kHeaderHeight};
  ctx.dl.rect(header_rect, 0.0F, th.surface);

  constexpr float kRefreshW = 96.0F;
  constexpr float kRefreshH = 30.0F;
  const float title_max_w = std::max(80.0F, content_w - kRefreshW - 16.0F);

  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               content_x,
                               area.y + 8.0F,
                               title_max_w,
                               "Token usage",
                               17.0F,
                               th.text,
                               FontStyle::semibold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               content_x,
                               area.y + 31.5F,
                               title_max_w,
                               "Each agent's model usage by hour, and why it ran.",
                               12.0F,
                               th.muted,
                               FontStyle::regular);

  const Rect refresh_btn{content_right - kRefreshW, area.y + (kHeaderHeight - kRefreshH) * 0.5F, kRefreshW, kRefreshH};
  draw_button(
      ctx,
      refresh_btn,
      "Refresh",
      ButtonVariant::secondary,
      [&bridge, toast_fn = ctx.on_show_toast]() {
        bridge.refresh_usage();
        if (toast_fn) {
          toast_fn("Usage refreshed");
        }
      },
      IconKind::refresh);

  ctx.dl.divider(area.x, area.y + kHeaderHeight - 1.0F, area.w, th.line, 1.0F);

  // -------------------------------------------------------------------------
  // Pinned Filter Pill Bar (aligned flush to content_x .. content_right)
  // -------------------------------------------------------------------------
  const Rect filter_rect{area.x, area.y + kHeaderHeight, area.w, kFilterBarHeight};
  ctx.dl.rect(filter_rect, 0.0F, th.surface);

  constexpr std::array<std::string_view, 3> kRangeLabels{"24 hours", "7 days", "30 days"};
  constexpr std::array<std::string_view, 2> kMetricLabels{"Cost", "Tokens"};

  constexpr float kPillH = 30.0F;
  const float pill_y = filter_rect.y + (kFilterBarHeight - kPillH) * 0.5F;
  const float range_w = std::min(224.0F, content_w * 0.62F);
  const float metric_w = std::min(128.0F, content_w - range_w - 10.0F);

  draw_segmented_control(
      ctx,
      Rect{content_x, pill_y, range_w, kPillH},
      kRangeLabels,
      range_to_index(state.range),
      [&state](int idx) {
        state.range = index_to_range(idx);
        state.hovered_bucket = -1;
      },
      12.2F);

  draw_segmented_control(
      ctx,
      Rect{content_x + range_w + 10.0F, pill_y, std::max(84.0F, metric_w), kPillH},
      kMetricLabels,
      is_cost ? 0 : 1,
      [&state](int idx) { state.metric = (idx == 0) ? UsageMetric::cost : UsageMetric::tokens; },
      12.2F);

  // Subtle right-aligned aggregate summary locked to content_right.
  const float controls_right = content_x + range_w + 10.0F + metric_w;
  const float summary_avail = content_right - controls_right - 16.0F;
  if (summary_avail > 140.0F) {
    std::string summary = is_cost ? std::format("Total {} · {}",
                                                format_cost_row(series.grand_total_cost_usd),
                                                format_tokens_row(series.grand_total_tokens))
                                  : std::format("Total {} tokens · {}",
                                                format_tokens_row(series.grand_total_tokens),
                                                format_cost_row(series.grand_total_cost_usd));
    if (!snap.usage.last_refreshed_label.empty() && summary_avail > 270.0F) {
      summary.append(std::format(" · {}", snap.usage.last_refreshed_label));
    }
    const float sw = std::min(ctx.atlas.measure_text(summary, 12.0F, FontStyle::regular), summary_avail);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   content_right - sw,
                                   filter_rect.y,
                                   kFilterBarHeight,
                                   summary,
                                   12.0F,
                                   th.muted,
                                   FontStyle::regular,
                                   summary_avail,
                                   true);
  }

  ctx.dl.divider(area.x, filter_rect.y + kFilterBarHeight - 1.0F, area.w, th.line, 1.0F);

  // -------------------------------------------------------------------------
  // Scrollable Analytics Canvas (aligned flush to content_x .. content_right)
  // -------------------------------------------------------------------------
  const float body_top = area.y + kHeaderHeight + kFilterBarHeight;
  const Rect viewport{area.x, body_top, area.w, std::max(0.0F, area.h - (kHeaderHeight + kFilterBarHeight))};
  if (viewport.h <= 8.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);

  // Sort agents for active metric (descending by cost in Cost mode, tokens in Tokens mode).
  std::vector<const AgentUsageSummary*> sorted_agents;
  sorted_agents.reserve(series.agents.size());
  for (const auto& agent : series.agents) {
    sorted_agents.push_back(&agent);
  }
  if (is_cost) {
    std::ranges::sort(sorted_agents, [](const AgentUsageSummary* a, const AgentUsageSummary* b) {
      if (a->total_cost_usd != b->total_cost_usd) {
        return a->total_cost_usd > b->total_cost_usd;
      }
      return a->total_tokens > b->total_tokens;
    });
  }

  // Build global companion stacking order (largest aggregate agent at bottom of each bar).
  std::array<std::size_t, 6> stack_rank{0U, 1U, 2U, 3U, 4U, 5U};
  for (std::size_t i = 0U; i < sorted_agents.size(); ++i) {
    const auto idx = static_cast<std::size_t>(sorted_agents[i]->companion_id);
    if (idx < stack_rank.size()) {
      stack_rank[idx] = i;
    }
  }

  const std::vector<LegendEntry> legend_items = build_legend_entries(ctx.atlas, th, sorted_agents);
  const float inner_w = std::max(120.0F, content_w - kCardPadX * 2.0F);
  const float legend_h = measure_legend_height(legend_items, inner_w);

  HoverPopoverInfo popover{};
  int next_hovered = -1;

  ctx.push_clip(viewport);

  float cursor_y = viewport.y + 16.0F - state.scroll.scroll_y;
  const float start_y = cursor_y;

  // -------------------------------------------------------------------------
  // Panel 1: "All agents" Stacked Vertical Bar Chart (flat hairline panel)
  // -------------------------------------------------------------------------
  constexpr float kCardHeaderH = 40.0F;
  constexpr float kXAxisH = 22.0F;
  const float chart_card_h =
      kCardPadY + kCardHeaderH + 12.0F + kChartPlotHeight + kXAxisH + 10.0F + legend_h + kCardPadY;
  const Rect chart_card{content_x, cursor_y, content_w, chart_card_h};
  draw_card(ctx, chart_card, 10.0F, false);

  const float cx = chart_card.x + kCardPadX;
  float cy = chart_card.y + kCardPadY;
  ctx.atlas.draw_text(ctx.dl, cx, cy, "All agents", 15.0F, th.text, FontStyle::semibold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               cx,
                               cy + 20.0F,
                               inner_w,
                               "Stacked by agent. Hover or tap a bar for the breakdown.",
                               12.2F,
                               th.muted,
                               FontStyle::regular);
  cy += kCardHeaderH + 12.0F;

  const Rect plot_rect{cx + kYAxisWidth + 4.0F, cy, std::max(60.0F, inner_w - kYAxisWidth - 4.0F), kChartPlotHeight};
  const double raw_max = is_cost ? series.max_bucket_cost_usd : static_cast<double>(series.max_bucket_tokens);
  const double axis_max = nice_axis_ceiling(raw_max, is_cost);

  // Y-axis ticks & dashed horizontal gridlines (5 ticks: 0%, 25%, 50%, 75%, 100%).
  for (int t = 0; t <= 4; ++t) {
    const float frac = static_cast<float>(t) * 0.25F;
    const float gy = std::round(plot_rect.y + plot_rect.h * (1.0F - frac));
    if (t == 0) {
      ctx.dl.divider(plot_rect.x, gy, plot_rect.w, th.line, 1.0F);
    } else {
      ctx.dl.dashed_line(plot_rect.x, gy, plot_rect.x + plot_rect.w, gy, 1.0F, th.line_soft, 3.5F, 3.5F);
    }

    const double tick_val = axis_max * static_cast<double>(frac);
    const std::string lbl = is_cost ? format_cost_axis(tick_val) : format_tokens_compact(tick_val, true);
    const float lw = ctx.atlas.measure_text(lbl, 11.0F, FontStyle::regular);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   plot_rect.x - 10.0F - lw,
                                   gy - 8.0F,
                                   16.0F,
                                   lbl,
                                   11.0F,
                                   th.muted,
                                   FontStyle::regular);
  }

  // Stacked bars
  const std::size_t bucket_count = series.buckets.size();
  if (bucket_count == 0U || raw_max <= 0.0) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   plot_rect.x + 12.0F,
                                   plot_rect.y,
                                   plot_rect.h,
                                   "No model usage recorded in this time window yet.",
                                   13.0F,
                                   th.muted,
                                   FontStyle::regular);
  } else {
    const float slot_w = plot_rect.w / static_cast<float>(bucket_count);
    const float bar_gap = slot_w >= 10.0F ? 2.5F : (slot_w >= 4.5F ? 1.2F : 0.6F);
    const float bar_w = std::max(1.5F, slot_w - bar_gap);
    const float bar_inset = (slot_w - bar_w) * 0.5F;
    const float baseline_y = plot_rect.y + plot_rect.h;

    std::vector<const AgentBucketUsage*> ordered;
    ordered.reserve(6U);

    for (std::size_t i = 0U; i < bucket_count; ++i) {
      const UsageBucket& bucket = series.buckets[i];
      const float col_x = plot_rect.x + static_cast<float>(i) * slot_w;
      const Rect col_rect{col_x, plot_rect.y, slot_w, plot_rect.h};
      const bool col_hovered = ctx.is_hovered(col_rect);
      if (col_hovered) {
        next_hovered = static_cast<int>(i);
        popover.visible = true;
        popover.bucket_index = static_cast<int>(i);
        popover.anchor = col_rect;
        ctx.dl.rect(col_rect, 3.0F, th.accent.with_alpha(th.dark ? 0.14F : 0.07F));
      }

      if (bucket.per_agent.empty()) {
        continue;
      }

      ordered.clear();
      for (const auto& seg : bucket.per_agent) {
        ordered.push_back(&seg);
      }
      std::ranges::sort(ordered, [&stack_rank](const AgentBucketUsage* a, const AgentBucketUsage* b) {
        const auto ia = static_cast<std::size_t>(a->companion_id);
        const auto ib = static_cast<std::size_t>(b->companion_id);
        const std::size_t ra = ia < stack_rank.size() ? stack_rank[ia] : 99U;
        const std::size_t rb = ib < stack_rank.size() ? stack_rank[ib] : 99U;
        return ra < rb;
      });

      // Pre-collect drawable sub-segments (solid + hatched) so only the topmost gets rounded top corners.
      struct DrawSeg {
        float h{0.0F};
        Color col{};
        bool hatched{false};
      };
      std::vector<DrawSeg> draw_segs;
      draw_segs.reserve(ordered.size() * 2U);

      for (const AgentBucketUsage* seg : ordered) {
        const double solid_v = is_cost ? seg->cost_usd : static_cast<double>(seg->tokens);
        const double hatch_v = is_cost ? seg->hatched_cost_usd : static_cast<double>(seg->hatched_tokens);
        const Color col = th.chart_colors[seg->color_index % th.chart_colors.size()];
        if (solid_v > 0.0) {
          const float h = static_cast<float>((solid_v / axis_max) * static_cast<double>(plot_rect.h));
          if (h >= 0.4F) {
            draw_segs.push_back(DrawSeg{.h = h, .col = col, .hatched = false});
          }
        }
        if (hatch_v > 0.0) {
          const float h = static_cast<float>((hatch_v / axis_max) * static_cast<double>(plot_rect.h));
          if (h >= 0.4F) {
            draw_segs.push_back(DrawSeg{.h = h, .col = col, .hatched = true});
          }
        }
      }

      float stack_bottom = baseline_y;
      const float bx = col_x + bar_inset;
      for (std::size_t s = 0U; s < draw_segs.size(); ++s) {
        const DrawSeg& ds = draw_segs[s];
        const bool is_top = (s + 1U == draw_segs.size());
        const float seg_h = std::min(ds.h, std::max(0.0F, stack_bottom - plot_rect.y));
        if (seg_h <= 0.25F) {
          continue;
        }
        const float seg_y = stack_bottom - seg_h;
        const Rect seg_rect{bx, seg_y, bar_w, seg_h};
        const float top_r = is_top ? std::min(2.2F, std::min(bar_w * 0.4F, seg_h * 0.45F)) : 0.0F;
        if (ds.hatched) {
          ctx.dl.rect_hatched_radii(seg_rect, top_r, top_r, 0.0F, 0.0F, ds.col, th.chart_hatch_stripe, 5.0F, 0.40F);
        } else {
          ctx.dl.rect_radii(seg_rect, top_r, top_r, 0.0F, 0.0F, ds.col);
        }
        stack_bottom = seg_y;
      }
    }

    // X-axis date ticks (collision-free spacing).
    float last_tick_right_x = plot_rect.x - 100.0F;
    const float tick_y = plot_rect.y + plot_rect.h + 5.0F;
    for (std::size_t i = 0U; i < bucket_count; ++i) {
      const auto& tick = series.buckets[i].date_tick;
      if (tick.empty()) {
        continue;
      }
      const float tw = ctx.atlas.measure_text(tick, 11.0F, FontStyle::regular);
      const float center_x = plot_rect.x + (static_cast<float>(i) + 0.5F) * slot_w;
      const float tx =
          std::clamp(center_x - tw * 0.5F, plot_rect.x, std::max(plot_rect.x, plot_rect.x + plot_rect.w - tw));
      if (tx < last_tick_right_x + 12.0F) {
        continue;
      }
      ctx.atlas.draw_text(ctx.dl, tx, tick_y, tick, 11.0F, th.muted, FontStyle::regular);
      last_tick_right_x = tx + tw;
    }
  }

  // Wrapping legend row
  float lx = cx;
  float ly = plot_rect.y + plot_rect.h + kXAxisH + 10.0F;
  constexpr float kLegendGapX = 16.0F;
  constexpr float kLegendRowH = 20.0F;
  for (const auto& item : legend_items) {
    if (lx > cx && lx + item.width > cx + inner_w) {
      lx = cx;
      ly += kLegendRowH;
    }
    const Rect swatch{lx, ly + (kLegendRowH - 8.5F) * 0.5F, 8.5F, 8.5F};
    if (item.hatched) {
      ctx.dl.rect_hatched(swatch, 2.2F, item.color, th.chart_hatch_stripe, 3.6F, 0.42F);
    } else {
      ctx.dl.rect(swatch, 2.2F, item.color);
    }
    ctx.atlas
        .draw_text_centered_y(ctx.dl, lx + 14.0F, ly, kLegendRowH, item.label, 11.5F, th.subtext, FontStyle::regular);
    lx += item.width + kLegendGapX;
  }

  cursor_y += chart_card_h + 14.0F;

  // -------------------------------------------------------------------------
  // Panel 2: "Agents" Shared-Scale Sparkline Rows (flat hairline panel)
  // -------------------------------------------------------------------------
  const float rows_h = series.agents.empty() ? 48.0F : static_cast<float>(series.agents.size()) * kAgentRowHeight;
  const float agents_card_h = kCardPadY + kCardHeaderH + 8.0F + rows_h + kCardPadY;
  const Rect agents_card{content_x, cursor_y, content_w, agents_card_h};
  draw_card(ctx, agents_card, 10.0F, false);

  float ay = agents_card.y + kCardPadY;
  ctx.atlas.draw_text(ctx.dl, cx, ay, "Agents", 15.0F, th.text, FontStyle::semibold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               cx,
                               ay + 20.0F,
                               inner_w,
                               "Every row uses the same scale. Open an agent to see why it ran.",
                               12.2F,
                               th.muted,
                               FontStyle::regular);
  ay += kCardHeaderH + 8.0F;

  if (series.agents.empty()) {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cx,
                                   ay,
                                   48.0F,
                                   "No agent activity recorded yet.",
                                   13.0F,
                                   th.muted,
                                   FontStyle::regular);
  } else {
    const float left_col_w = std::clamp(inner_w * 0.18F, 140.0F, 188.0F);
    const float right_col_w = std::clamp(inner_w * 0.15F, 114.0F, 148.0F);
    const float spark_x = cx + left_col_w + 12.0F;
    const float spark_w = std::max(40.0F, inner_w - left_col_w - right_col_w - 24.0F);

    for (std::size_t r = 0U; r < sorted_agents.size(); ++r) {
      const AgentUsageSummary& row = *sorted_agents[r];
      if (r > 0U) {
        ctx.dl.divider(cx, ay, inner_w, th.line_soft, 1.0F);
      }
      const Rect row_rect{cx - 8.0F, ay + 2.0F, inner_w + 16.0F, kAgentRowHeight - 4.0F};
      const bool row_hovered = ctx.is_hovered(row_rect);
      if (row_hovered) {
        ctx.dl.rect(row_rect, 8.0F, th.hover.with_alpha(0.75F));
      }

      // Left: 20px mini 2D mascot + medium agent name
      draw_avatar_companion(ctx, cx + 12.0F, row_rect.center_y(), 20.0F, row.companion_id, CompanionMood::idle, false);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cx + 30.0F,
                                     row_rect.y,
                                     row_rect.h,
                                     row.agent_name,
                                     13.2F,
                                     row_hovered ? th.accent : th.text,
                                     FontStyle::medium,
                                     std::max(24.0F, left_col_w - 32.0F),
                                     true);

      // Middle: shared-scale vertical-bar sparkline (optically lifted ~3px to align with row text & totals)
      const auto& spark = is_cost ? row.cost_sparkline : row.sparkline;
      constexpr float kSparkH = 22.0F;
      const float spark_bottom = row_rect.center_y() + kSparkH * 0.5F - 3.0F;
      ctx.dl.divider(spark_x, spark_bottom, spark_w, th.line_soft.with_alpha(0.75F), 1.0F);

      if (!spark.empty()) {
        const Color bar_col = th.chart_colors[row.color_index % th.chart_colors.size()];
        const float sw = spark_w / static_cast<float>(spark.size());
        const float gap = sw >= 6.0F ? 1.5F : 0.8F;
        const float bw = std::max(1.2F, sw - gap);
        const float inset = (sw - bw) * 0.5F;
        for (std::size_t b = 0U; b < spark.size(); ++b) {
          const float v = std::clamp(spark[b], 0.0F, 1.0F);
          if (v <= 0.0005F) {
            continue;
          }
          const float bh = std::max(1.6F, v * kSparkH);
          const float bx = spark_x + static_cast<float>(b) * sw + inset;
          ctx.dl.rect(Rect{bx, spark_bottom - bh, bw, bh}, std::min(1.2F, bw * 0.4F), bar_col);
        }
      }

      // Right: formatted total + muted share percentage
      const std::string total_str = is_cost ? format_cost_row(row.total_cost_usd) : format_tokens_row(row.total_tokens);
      const double pct =
          is_cost
              ? (series.grand_total_cost_usd > 0.0 ? (100.0 * row.total_cost_usd / series.grand_total_cost_usd) : 0.0)
              : row.share_pct;
      const std::string pct_str = format_share_pct(pct);

      const float pct_w = ctx.atlas.measure_text(pct_str, 12.0F, FontStyle::regular);
      const float tot_w = ctx.atlas.measure_text(total_str, 13.0F, FontStyle::semibold);
      const float right_edge = cx + inner_w;
      constexpr float kPctColW = 42.0F;

      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     right_edge - pct_w,
                                     row_rect.y,
                                     row_rect.h,
                                     pct_str,
                                     12.0F,
                                     th.muted,
                                     FontStyle::regular);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     right_edge - kPctColW - tot_w,
                                     row_rect.y,
                                     row_rect.h,
                                     total_str,
                                     13.0F,
                                     th.text,
                                     FontStyle::semibold);

      ctx.add_hit(
          row_rect,
          [cb = on_open_agent, cid = row.companion_id]() {
            if (cb) {
              cb(cid);
            }
          },
          CursorKind::pointer);

      ay += kAgentRowHeight;
    }
  }

  cursor_y += agents_card_h + 28.0F;

  ctx.pop_clip();

  state.hovered_bucket = next_hovered;
  const float total_content_h = cursor_y - start_y + 22.0F;
  state.scroll.set_bounds(total_content_h, viewport.h);
  ctx.register_scroll_region(viewport, &state.scroll);
  draw_scrollbar(ctx, viewport, state.scroll, kUsageScrollId);

  // Render floating hover breakdown popover on top of all clipped cards.
  if (popover.visible) {
    draw_bucket_popover(ctx, area, series, popover.bucket_index, popover.anchor, is_cost);
  }
}

}  // namespace orangutan::vkui
