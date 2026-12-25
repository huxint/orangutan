#include "doc/iui_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doc/iui_rich_text.hpp"
#include "doc/scene_primitives.hpp"

namespace orangutan::vkui::iui::detail {
namespace {

constexpr float kTileRadius = kRadiusMd;  // 10px
constexpr float kHatchAngleRad = 0.78539816F;

/// Clean 4-step axis ceiling (`0 / 25% / 50% / 75% / 100%`).
[[nodiscard]] double nice_axis_ceiling(double raw_max) noexcept {
  if (!(raw_max > 0.0) || !std::isfinite(raw_max)) {
    return 4.0;
  }
  const double exp10 = std::pow(10.0, std::floor(std::log10(raw_max)));
  const double norm = raw_max / exp10;
  constexpr std::array<double, 6> kSteps = {1.0, 2.0, 4.0, 5.0, 8.0, 10.0};
  for (const double s : kSteps) {
    if (norm <= s) {
      return s * exp10;
    }
  }
  return 10.0 * exp10;
}

[[nodiscard]] double nice_tick_step(double req_step) noexcept {
  if (!(req_step > 0.0) || !std::isfinite(req_step)) {
    return 1.0;
  }
  const double exp10 = std::pow(10.0, std::floor(std::log10(req_step)));
  const double norm = req_step / exp10;
  constexpr std::array<double, 7> kSteps = {1.0, 2.0, 2.5, 4.0, 5.0, 8.0, 10.0};
  for (const double s : kSteps) {
    if (norm <= s) {
      return s * exp10;
    }
  }
  return 10.0 * exp10;
}

struct AxisRange {
  double min_v{0.0};
  double max_v{4.0};
};

/// Compute a 4-interval axis `[min_v, max_v]` encompassing `[raw_min, raw_max]` with `0` aligned to a tick gridline.
[[nodiscard]] AxisRange compute_axis_range(double raw_min, double raw_max) noexcept {
  if (!std::isfinite(raw_min)) {
    raw_min = 0.0;
  }
  if (!std::isfinite(raw_max)) {
    raw_max = 0.0;
  }
  if (raw_min >= 0.0) {
    return AxisRange{.min_v = 0.0, .max_v = nice_axis_ceiling(raw_max)};
  }
  if (raw_max <= 0.0) {
    return AxisRange{.min_v = -nice_axis_ceiling(-raw_min), .max_v = 0.0};
  }
  // Mixed negative and positive values: split 4 intervals into `neg_ticks` below zero and `4 - neg_ticks` above zero.
  double best_step = 0.0;
  int best_neg_ticks = 2;
  for (int neg_ticks = 1; neg_ticks <= 3; ++neg_ticks) {
    const int pos_ticks = 4 - neg_ticks;
    const double req = std::max(-raw_min / static_cast<double>(neg_ticks), raw_max / static_cast<double>(pos_ticks));
    const double step = nice_tick_step(req);
    if (best_step <= 0.0 || step < best_step) {
      best_step = step;
      best_neg_ticks = neg_ticks;
    }
  }
  return AxisRange{
      .min_v = -best_step * static_cast<double>(best_neg_ticks),
      .max_v = best_step * static_cast<double>(4 - best_neg_ticks),
  };
}

void push_triangle_if_visible(IuiScene& scene, float x0, float y0, float x1, float y1, float x2, float y2, Color fill) {
  const float min_x = std::min({x0, x1, x2});
  const float min_y = std::min({y0, y1, y2});
  const float max_x = std::max({x0, x1, x2});
  const float max_y = std::max({y0, y1, y2});
  if (max_x - min_x < 0.1F || max_y - min_y < 0.1F) {
    return;
  }
  scene.primitives.push_back(make_scene_triangle(x0, y0, x1, y1, x2, y2, fill));
}

void push_ring_padded(IuiScene& scene, float cx, float cy, float radius, float thickness, Color col) {
  ScenePrimitive ring = make_scene_ring(cx, cy, radius, thickness, col);
  const float outer = radius + thickness * 0.5F + 1.5F;
  ring.rect = Rect{cx - outer, cy - outer, outer * 2.0F, outer * 2.0F};
  scene.primitives.push_back(ring);
}

[[nodiscard]] std::string series_display_name(const ChartBlock& blk, std::size_t s) {
  if (s < blk.series.size() && !blk.series[s].name.empty()) {
    return blk.series[s].name;
  }
  return std::format("S{}", s + 1U);
}

[[nodiscard]] std::string point_label_at(const ChartBlock& blk, std::size_t i) {
  if (i < blk.labels.size()) {
    return blk.labels[i];
  }
  return std::format("{}", i + 1U);
}

[[nodiscard]] double raw_val_at(const ChartBlock& blk, std::size_t s, std::size_t i) noexcept {
  if (s >= blk.series.size() || i >= blk.series[s].values.size()) {
    return 0.0;
  }
  const double v = blk.series[s].values[i];
  return std::isfinite(v) ? v : 0.0;
}

[[nodiscard]] Color series_color(const ChartBlock& blk, const IuiPalette& pal, std::size_t idx) noexcept {
  const std::uint8_t ci = (idx < blk.series.size() && blk.series[idx].color_index.has_value())
                              ? *blk.series[idx].color_index
                              : static_cast<std::uint8_t>(idx);
  return pal.chart_colors[ci % pal.chart_colors.size()];
}

void push_bar_primitive(IuiScene& scene, Rect r, float radius, Color col, bool hatched, Color hatch_col) {
  if (hatched) {
    scene.primitives.push_back(make_scene_rect_hatched(r, radius, col, hatch_col, 5.5F, 0.38F, kHatchAngleRad));
  } else {
    scene.primitives.push_back(make_scene_rect(r, radius, col));
  }
}

void layout_donut_chart(IuiScene& scene,
                        const ChartBlock& blk,
                        const IuiPalette& pal,
                        TextMeasurer& measurer,
                        std::size_t n_pts,
                        float inner_x,
                        float inner_w,
                        float& cur_y,
                        float pad_y) {
  double raw_sum = 0.0;
  double pos_total = 0.0;
  std::size_t positive_slices = 0U;
  for (std::size_t i = 0U; i < n_pts; ++i) {
    const double v = raw_val_at(blk, 0U, i);
    raw_sum += v;
    if (v > 0.0) {
      pos_total += v;
      ++positive_slices;
    }
  }

  const bool side_by_side = inner_w >= 380.0F;
  const float outer_r = side_by_side ? std::clamp(inner_w * 0.145F, 44.0F, 64.0F) : std::min(52.0F, inner_w * 0.38F);
  const float thick = std::clamp(outer_r * 0.28F, 10.0F, 16.0F);
  const float mid_r = outer_r - thick * 0.5F;
  const float cx = side_by_side ? (inner_x + outer_r + 10.0F) : (inner_x + inner_w * 0.5F);
  const float cy = cur_y + outer_r + 4.0F;

  // Quiet track ring underneath for optical precision.
  push_ring_padded(scene, cx, cy, mid_r, thick, pal.line_soft.with_alpha(0.55F));

  constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
  float angle = -std::numbers::pi_v<float> * 0.5F;
  // Account for `sdArc`'s rounded semicircular endcap subtending `halfThick / mid_r` rad at each end.
  const float cap_angle = (thick * 0.52F) / std::max(10.0F, mid_r);
  const float desired_trim = cap_angle + 0.025F;

  if (pos_total > 0.0) {
    for (std::size_t i = 0U; i < n_pts; ++i) {
      const double v = raw_val_at(blk, 0U, i);
      if (v <= 0.0) {
        continue;
      }
      const float frac = static_cast<float>(v / pos_total);
      const float full_sweep = frac * kTwoPi;
      const Color col = pal.chart_colors[i % pal.chart_colors.size()];
      float start_a = angle;
      float draw_sweep = full_sweep;
      if (positive_slices > 1U) {
        const float trim = std::min(full_sweep * 0.32F, desired_trim);
        start_a += trim;
        draw_sweep = std::max(0.015F, full_sweep - trim * 2.0F);
      }
      scene.primitives.push_back(make_scene_arc(cx, cy, mid_r, start_a, draw_sweep, thick, col));
      angle += full_sweep;
    }
  }

  // Centered KPI total inside the ring (`raw_sum` keeps all-zero donuts at "0" instead of "1").
  const float hole_diam = std::max(28.0F, (outer_r - thick) * 1.9F);
  const float tot_pt = outer_r >= 56.0F ? type::title : type::body;
  const std::string total_str =
      truncate_text(measurer, format_compact_number(raw_sum, blk.unit), tot_pt, FontStyle::bold, hole_diam);
  const float tot_w = measurer.advance(total_str, tot_pt, FontStyle::bold);
  push_label(scene,
             measurer,
             cx - tot_w * 0.5F,
             cy - tot_pt * 0.85F,
             tot_pt * 1.25F,
             total_str,
             tot_pt,
             FontStyle::bold,
             pal.text,
             false,
             tot_w);
  const std::string total_cap = "Total";
  const float cap_w = measurer.advance(total_cap, type::meta, FontStyle::regular);
  push_label(scene,
             measurer,
             cx - cap_w * 0.5F,
             cy + 4.0F,
             14.0F,
             total_cap,
             type::meta,
             FontStyle::regular,
             pal.muted,
             false,
             cap_w);

  // Tabular legend rows.
  const float leg_x = side_by_side ? (cx + outer_r + 28.0F) : inner_x;
  const float leg_w = side_by_side ? std::max(80.0F, inner_x + inner_w - leg_x) : inner_w;
  constexpr float kRowH = 24.0F;
  const float total_leg_h = static_cast<float>(n_pts) * kRowH;
  float ly =
      side_by_side ? (cur_y + std::max(0.0F, (outer_r * 2.0F + 8.0F - total_leg_h) * 0.5F)) : (cy + outer_r + 16.0F);

  bool uniform_one_decimal = false;
  for (std::size_t i = 0U; i < n_pts; ++i) {
    const double v = raw_val_at(blk, 0U, i);
    if (std::abs(v) < 100.0 && std::abs(v - std::round(v)) >= 1e-4) {
      uniform_one_decimal = true;
      break;
    }
  }

  for (std::size_t i = 0U; i < n_pts; ++i) {
    const double v = raw_val_at(blk, 0U, i);
    const double pct = (pos_total > 0.0 && v > 0.0) ? (v / pos_total) * 100.0 : 0.0;
    const Color col = pal.chart_colors[i % pal.chart_colors.size()];
    const std::string raw_lbl = point_label_at(blk, i);
    const std::string val_s = format_compact_number(v, blk.unit, uniform_one_decimal);
    const std::string pct_s = std::format("{:.1f}%", pct);

    scene.primitives.push_back(make_scene_rect(Rect{leg_x, ly + (kRowH - 8.0F) * 0.5F, 8.0F, 8.0F}, 2.5F, col));

    const float pct_w = measurer.advance(pct_s, type::meta, FontStyle::medium);
    const float val_w = measurer.advance(val_s, type::label, FontStyle::semibold);
    const float right_reserve = pct_w + val_w + 18.0F;
    const float lbl_budget = std::max(0.0F, leg_w - 16.0F - right_reserve);
    const std::string lbl = truncate_text(measurer, raw_lbl, type::label, FontStyle::medium, lbl_budget);

    push_label(scene, measurer, leg_x + 15.0F, ly, kRowH, lbl, type::label, FontStyle::medium, pal.text);
    const float val_x = std::max(leg_x + 15.0F, leg_x + leg_w - pct_w - 10.0F - val_w);
    const float pct_x = std::max(val_x, leg_x + leg_w - pct_w);
    push_label(scene, measurer, val_x, ly, kRowH, val_s, type::label, FontStyle::semibold, pal.text, true, val_w);
    push_label(scene, measurer, pct_x, ly, kRowH, pct_s, type::meta, FontStyle::medium, pal.muted, true, pct_w);
    if (!scene.plain.empty() && scene.plain.back() != '\n') {
      scene.plain.push_back('\n');
    }

    scene.tooltips.push_back(IuiTooltipZone{
        .rect = Rect{leg_x - 4.0F, ly, leg_w + 8.0F, kRowH},
        .text = std::format("{}: {} ({:.1f}%)", raw_lbl, val_s, pct),
        .hover_fill = pal.hover_bg.with_alpha(0.55F),
    });
    ly += kRowH;
  }

  cur_y = std::max(cy + outer_r + 8.0F, ly) + pad_y;
}

void layout_hbar_chart(IuiScene& scene,
                       const ChartBlock& blk,
                       const IuiPalette& pal,
                       TextMeasurer& measurer,
                       std::size_t n_pts,
                       float inner_x,
                       float inner_w,
                       float& cur_y,
                       float pad_y) {
  const std::size_t n_ser = blk.series.size();
  const bool multi_group = (n_ser > 1U && !blk.stacked);

  double raw_min = 0.0;
  double raw_max = 0.0;
  double pos_sum_s0 = 0.0;
  for (std::size_t i = 0U; i < n_pts; ++i) {
    if (blk.stacked) {
      double pos_sum = 0.0;
      double neg_sum = 0.0;
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const double v = raw_val_at(blk, s, i);
        if (v >= 0.0) {
          pos_sum += v;
        } else {
          neg_sum += v;
        }
      }
      raw_max = std::max(raw_max, pos_sum);
      raw_min = std::min(raw_min, neg_sum);
    } else {
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const double v = raw_val_at(blk, s, i);
        raw_max = std::max(raw_max, v);
        raw_min = std::min(raw_min, v);
      }
    }
    const double v0 = raw_val_at(blk, 0U, i);
    if (v0 > 0.0) {
      pos_sum_s0 += v0;
    }
  }

  const AxisRange axis = compute_axis_range(raw_min, raw_max);
  const double span = axis.max_v - axis.min_v;

  float max_lbl_w = 40.0F;
  float max_val_w = 34.0F;
  for (std::size_t i = 0U; i < n_pts; ++i) {
    max_lbl_w = std::max(max_lbl_w, measurer.advance(point_label_at(blk, i), type::label, FontStyle::medium));
    if (multi_group) {
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const std::string vs = format_compact_number(raw_val_at(blk, s, i), blk.unit);
        max_val_w = std::max(max_val_w, measurer.advance(vs, type::meta, FontStyle::semibold));
      }
    } else {
      double row_sum = 0.0;
      for (std::size_t s = 0U; s < n_ser; ++s) {
        row_sum += raw_val_at(blk, s, i);
      }
      const std::string vs = format_compact_number(row_sum, blk.unit);
      max_val_w = std::max(max_val_w, measurer.advance(vs, type::meta, FontStyle::semibold));
    }
  }

  const float val_col_w = std::min(max_val_w, inner_w * 0.30F);
  const float label_col_w = std::min(max_lbl_w + 8.0F, inner_w * 0.34F);
  const float bar_x = inner_x + label_col_w + 8.0F;
  const float bar_max_w = std::max(24.0F, inner_w - label_col_w - val_col_w - 18.0F);
  const float zero_x = bar_x + static_cast<float>((-axis.min_v / span) * static_cast<double>(bar_max_w));

  const float bar_h = multi_group ? 12.0F : 16.0F;
  const float row_h = multi_group ? (static_cast<float>(n_ser) * (bar_h + 3.0F) + 8.0F) : 28.0F;
  const float bars_top_y = cur_y;

  for (std::size_t i = 0U; i < n_pts; ++i) {
    const float ry = cur_y;
    const std::string raw_lbl = point_label_at(blk, i);
    const std::string lbl = truncate_text(measurer, raw_lbl, type::label, FontStyle::medium, label_col_w);
    push_label(scene, measurer, inner_x, ry, row_h, lbl, type::label, FontStyle::medium, pal.text);

    std::string tip = raw_lbl;
    if (!multi_group) {
      const float by = ry + (row_h - bar_h) * 0.5F;
      scene.primitives.push_back(
          make_scene_rect(Rect{bar_x, by, bar_max_w, bar_h}, 4.0F, pal.line_soft.with_alpha(0.55F)));
      float acc_pos_x = zero_x;
      float acc_neg_x = zero_x;
      double row_sum = 0.0;
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const double v = raw_val_at(blk, s, i);
        row_sum += v;
        const float bw = static_cast<float>((std::abs(v) / span) * static_cast<double>(bar_max_w));
        if (bw > 0.5F) {
          const Color col = (n_ser == 1U) ? pal.chart_colors[i % pal.chart_colors.size()] : series_color(blk, pal, s);
          float bx = zero_x;
          float draw_bw = bw;
          if (v >= 0.0) {
            bx = acc_pos_x;
            draw_bw = std::min(draw_bw, std::max(0.0F, bar_x + bar_max_w - bx));
            acc_pos_x += draw_bw;
          } else {
            draw_bw = std::min(draw_bw, std::max(0.0F, acc_neg_x - bar_x));
            acc_neg_x -= draw_bw;
            bx = acc_neg_x;
          }
          if (draw_bw > 0.5F) {
            push_bar_primitive(scene, Rect{bx, by, draw_bw, bar_h}, 4.0F, col, blk.series[s].hatched, pal.chart_hatch);
          }
        }
        if (n_ser > 1U) {
          tip.append(std::format("\n{}: {}", series_display_name(blk, s), format_compact_number(v, blk.unit)));
        }
      }
      const std::string raw_vs = format_compact_number(row_sum, blk.unit);
      const std::string vs = truncate_text(measurer, raw_vs, type::meta, FontStyle::semibold, val_col_w);
      push_label(scene,
                 measurer,
                 bar_x + bar_max_w + 10.0F,
                 ry,
                 row_h,
                 vs,
                 type::meta,
                 FontStyle::semibold,
                 pal.subtext);
      if (n_ser == 1U) {
        if (pos_sum_s0 > 0.0 && row_sum >= 0.0 && axis.min_v >= 0.0) {
          const double share = (row_sum / pos_sum_s0) * 100.0;
          tip = std::format("{}: {} ({:.1f}%)", raw_lbl, raw_vs, share);
        } else {
          tip = std::format("{}: {}", raw_lbl, raw_vs);
        }
      }
    } else {
      float by = ry + 4.0F;
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const double v = raw_val_at(blk, s, i);
        scene.primitives.push_back(
            make_scene_rect(Rect{bar_x, by, bar_max_w, bar_h}, 3.0F, pal.line_soft.with_alpha(0.42F)));
        if (std::abs(v) > 0.0) {
          const float raw_bw = static_cast<float>((std::abs(v) / span) * static_cast<double>(bar_max_w));
          float draw_bw = std::max(2.0F, raw_bw);
          float bx = zero_x;
          if (v >= 0.0) {
            draw_bw = std::min(draw_bw, std::max(0.0F, bar_x + bar_max_w - bx));
          } else {
            draw_bw = std::min(draw_bw, std::max(0.0F, zero_x - bar_x));
            bx = zero_x - draw_bw;
          }
          if (draw_bw > 0.5F) {
            push_bar_primitive(scene,
                               Rect{bx, by, draw_bw, bar_h},
                               3.0F,
                               series_color(blk, pal, s),
                               blk.series[s].hatched,
                               pal.chart_hatch);
          }
        }
        const std::string raw_vs = format_compact_number(v, blk.unit);
        const std::string vs = truncate_text(measurer, raw_vs, type::meta, FontStyle::semibold, val_col_w);
        push_label(scene,
                   measurer,
                   bar_x + bar_max_w + 10.0F,
                   by - 1.0F,
                   bar_h + 2.0F,
                   vs,
                   type::meta,
                   FontStyle::semibold,
                   pal.subtext);
        tip.append(std::format("\n{}: {}", series_display_name(blk, s), raw_vs));
        by += bar_h + 3.0F;
      }
    }

    if (!scene.plain.empty() && scene.plain.back() != '\n') {
      scene.plain.push_back('\n');
    }
    scene.tooltips.push_back(IuiTooltipZone{
        .rect = Rect{inner_x - 4.0F, ry, inner_w + 8.0F, row_h},
        .text = std::move(tip),
        .hover_fill = pal.hover_bg.with_alpha(0.45F),
    });
    cur_y += row_h + 2.0F;
  }

  if (axis.min_v < 0.0 && cur_y > bars_top_y + 2.0F) {
    scene.primitives.push_back(make_scene_line(zero_x, bars_top_y, zero_x, cur_y - 2.0F, 1.0F, pal.line));
  }

  cur_y += pad_y - 2.0F;
}

void layout_cartesian_chart(IuiScene& scene,
                            const ChartBlock& blk,
                            const IuiPalette& pal,
                            TextMeasurer& measurer,
                            std::size_t n_pts,
                            float inner_x,
                            float inner_w,
                            float& cur_y,
                            float pad_y) {
  const std::size_t n_ser = blk.series.size();
  const bool stack_series = blk.stacked && (blk.chart_kind == ChartKind::bar || blk.chart_kind == ChartKind::area);

  double raw_min = 0.0;
  double raw_max = 0.0;
  for (std::size_t i = 0U; i < n_pts; ++i) {
    if (stack_series) {
      double pos_sum = 0.0;
      double neg_sum = 0.0;
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const double v = raw_val_at(blk, s, i);
        if (v >= 0.0) {
          pos_sum += v;
        } else {
          neg_sum += v;
        }
      }
      raw_max = std::max(raw_max, pos_sum);
      raw_min = std::min(raw_min, neg_sum);
    } else {
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const double v = raw_val_at(blk, s, i);
        raw_max = std::max(raw_max, v);
        raw_min = std::min(raw_min, v);
      }
    }
  }

  const AxisRange axis = compute_axis_range(raw_min, raw_max);
  const double span = axis.max_v - axis.min_v;

  constexpr int kTicks = 4;
  float y_axis_w = 28.0F;
  std::array<std::string, kTicks + 1> tick_labels{};
  std::array<double, kTicks + 1> tick_values{};
  const float max_y_axis_w = std::max(28.0F, inner_w * 0.35F);
  for (int t = 0; t <= kTicks; ++t) {
    const double tv = axis.min_v + span * (static_cast<double>(t) / static_cast<double>(kTicks));
    const auto idx = static_cast<std::size_t>(t);
    tick_values[idx] = tv;
    tick_labels[idx] = truncate_text(measurer, format_compact_number(tv), type::meta, FontStyle::regular, max_y_axis_w);
    y_axis_w = std::max(y_axis_w, measurer.advance(tick_labels[idx], type::meta, FontStyle::regular));
  }
  y_axis_w = std::min(y_axis_w, max_y_axis_w);

  const float plot_x = inner_x + y_axis_w + 10.0F;
  const float plot_y = cur_y + 4.0F;
  const float plot_w = std::max(24.0F, inner_x + inner_w - plot_x - 4.0F);
  const float plot_h = 152.0F;
  const float plot_bottom = plot_y + plot_h;

  const auto y_for = [plot_bottom, plot_h, min_v = axis.min_v, span](double v) noexcept -> float {
    const double norm = (v - min_v) / span;
    return plot_bottom - static_cast<float>(norm * static_cast<double>(plot_h));
  };
  const float zero_y = y_for(0.0);

  // Horizontal 4-step gridlines (solid at zero, dashed elsewhere) + right-aligned tabular Y ticks.
  for (int t = 0; t <= kTicks; ++t) {
    const auto idx = static_cast<std::size_t>(t);
    const float frac = static_cast<float>(t) / static_cast<float>(kTicks);
    const float gy = plot_bottom - frac * plot_h;
    if (std::abs(tick_values[idx]) <= span * 1e-6) {
      scene.primitives.push_back(make_scene_divider(plot_x, gy, plot_w, pal.line, 1.0F));
    } else {
      scene.primitives.push_back(
          make_scene_dashed_line(plot_x, gy, plot_x + plot_w, gy, 1.0F, pal.line.with_alpha(0.65F), 3.0F, 4.0F));
    }
    const auto& tl = tick_labels[idx];
    const float tw = measurer.advance(tl, type::meta, FontStyle::regular);
    push_label(scene,
               measurer,
               std::max(inner_x, plot_x - 8.0F - tw),
               gy - 7.0F,
               14.0F,
               tl,
               type::meta,
               FontStyle::regular,
               pal.muted,
               false,
               tw);
  }

  const float slot_w = plot_w / static_cast<float>(std::max<std::size_t>(1U, n_pts));

  if (blk.chart_kind == ChartKind::bar) {
    const float group_pad = std::min(18.0F, slot_w * 0.18F);
    const float group_w = std::max(1.0F, slot_w - group_pad * 2.0F);
    const float inner_gap = (n_ser > 1U && !blk.stacked) ? std::min(4.0F, group_w * 0.08F) : 0.0F;
    const float bar_w =
        blk.stacked
            ? group_w
            : std::max(1.0F, (group_w - inner_gap * static_cast<float>(n_ser - 1U)) / static_cast<float>(n_ser));

    for (std::size_t i = 0U; i < n_pts; ++i) {
      const float gx = plot_x + static_cast<float>(i) * slot_w + group_pad;
      const std::string raw_lbl = point_label_at(blk, i);
      double pos_acc = 0.0;
      double neg_acc = 0.0;
      std::string tip = raw_lbl;
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const double v = raw_val_at(blk, s, i);
        const Color col = (n_ser == 1U) ? pal.chart_colors[i % pal.chart_colors.size()] : series_color(blk, pal, s);
        const float bx = blk.stacked ? gx : (gx + static_cast<float>(s) * (bar_w + inner_gap));
        float y0 = zero_y;
        float y1 = zero_y;
        if (blk.stacked) {
          if (v >= 0.0) {
            y0 = y_for(pos_acc + v);
            y1 = y_for(pos_acc);
            pos_acc += v;
          } else {
            y0 = y_for(neg_acc);
            y1 = y_for(neg_acc + v);
            neg_acc += v;
          }
        } else if (v >= 0.0) {
          y0 = y_for(v);
          y1 = zero_y;
        } else {
          y0 = zero_y;
          y1 = y_for(v);
        }
        const float bh = y1 - y0;
        if (bh > 0.5F) {
          push_bar_primitive(scene,
                             Rect{bx, y0, bar_w, bh},
                             std::min(4.0F, bar_w * 0.35F),
                             col,
                             blk.series[s].hatched,
                             pal.chart_hatch);
        }
        const std::string vs = format_compact_number(v, blk.unit);
        if (n_ser > 1U) {
          tip.append(std::format("\n{}: {}", series_display_name(blk, s), vs));
        } else {
          tip = std::format("{}: {}", raw_lbl, vs);
        }
      }
      scene.tooltips.push_back(IuiTooltipZone{
          .rect = Rect{plot_x + static_cast<float>(i) * slot_w, plot_y, slot_w, plot_h},
          .text = std::move(tip),
          .hover_fill = pal.text.with_alpha(pal.dark ? 0.055F : 0.04F),
      });
    }
  } else {
    // `line`, `area`, and `stacked_area` charts.
    const auto x_for = [n_pts, plot_x, plot_w, slot_w](std::size_t i) noexcept -> float {
      if (n_pts <= 1U) {
        return plot_x + plot_w * 0.5F;
      }
      return plot_x + (static_cast<float>(i) + 0.5F) * slot_w;
    };

    std::vector<double> prev_pos(n_pts, 0.0);
    std::vector<double> prev_neg(n_pts, 0.0);
    std::vector<float> px(n_pts);
    std::vector<float> py(n_pts);
    std::vector<float> base_y(n_pts);
    for (std::size_t i = 0U; i < n_pts; ++i) {
      px[i] = x_for(i);
    }

    for (std::size_t s = 0U; s < n_ser; ++s) {
      const Color col = series_color(blk, pal, s);
      const Color fill_col = col.with_alpha(pal.dark ? 0.17F : 0.12F);
      for (std::size_t i = 0U; i < n_pts; ++i) {
        const double v = raw_val_at(blk, s, i);
        if (stack_series) {
          if (v >= 0.0) {
            base_y[i] = y_for(prev_pos[i]);
            prev_pos[i] += v;
            py[i] = y_for(prev_pos[i]);
          } else {
            base_y[i] = y_for(prev_neg[i]);
            prev_neg[i] += v;
            py[i] = y_for(prev_neg[i]);
          }
        } else {
          base_y[i] = zero_y;
          py[i] = y_for(v);
        }
      }

      if (blk.chart_kind == ChartKind::area && n_pts >= 2U) {
        for (std::size_t i = 0U; i + 1U < n_pts; ++i) {
          const float d0 = py[i] - base_y[i];
          const float d1 = py[i + 1U] - base_y[i + 1U];
          if (d0 * d1 < 0.0F) {
            const float denom = d0 - d1;
            const float t = (std::abs(denom) > 1e-6F) ? std::clamp(d0 / denom, 0.0F, 1.0F) : 0.5F;
            const float xm = px[i] + t * (px[i + 1U] - px[i]);
            const float ym = base_y[i] + t * (base_y[i + 1U] - base_y[i]);
            push_triangle_if_visible(scene, px[i], py[i], xm, ym, px[i], base_y[i], fill_col);
            push_triangle_if_visible(scene, xm, ym, px[i + 1U], py[i + 1U], px[i + 1U], base_y[i + 1U], fill_col);
          } else {
            push_triangle_if_visible(scene, px[i], py[i], px[i + 1U], py[i + 1U], px[i + 1U], base_y[i + 1U], fill_col);
            push_triangle_if_visible(scene, px[i], py[i], px[i + 1U], base_y[i + 1U], px[i], base_y[i], fill_col);
          }
        }
      }
      for (std::size_t i = 0U; i + 1U < n_pts; ++i) {
        scene.primitives.push_back(make_scene_line(px[i], py[i], px[i + 1U], py[i + 1U], 2.0F, col));
      }
      for (std::size_t i = 0U; i < n_pts; ++i) {
        scene.primitives.push_back(make_scene_circle(px[i], py[i], 3.2F, col, pal.panel_bg, 1.2F));
      }
    }

    for (std::size_t i = 0U; i < n_pts; ++i) {
      const std::string raw_lbl = point_label_at(blk, i);
      std::string tip = raw_lbl;
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const std::string vs = format_compact_number(raw_val_at(blk, s, i), blk.unit);
        if (n_ser > 1U) {
          tip.append(std::format("\n{}: {}", series_display_name(blk, s), vs));
        } else {
          tip = std::format("{}: {}", raw_lbl, vs);
        }
      }
      scene.tooltips.push_back(IuiTooltipZone{
          .rect = Rect{plot_x + static_cast<float>(i) * slot_w, plot_y, slot_w, plot_h},
          .text = std::move(tip),
          .hover_fill = pal.text.with_alpha(pal.dark ? 0.055F : 0.04F),
      });
    }
  }

  // X-axis category labels with automatic stride skipping to prevent overlap.
  const std::size_t max_labels = std::max<std::size_t>(1U, static_cast<std::size_t>(plot_w / 54.0F));
  const std::size_t stride = std::max<std::size_t>(1U, (n_pts + max_labels - 1U) / max_labels);
  const float x_lbl_y = plot_bottom + 6.0F;
  for (std::size_t i = 0U; i < n_pts; i += stride) {
    const float cx = plot_x + (static_cast<float>(i) + 0.5F) * slot_w;
    const float avail = std::max(12.0F, std::min(plot_w, slot_w * static_cast<float>(stride) - 4.0F));
    const std::string lbl = truncate_text(measurer, point_label_at(blk, i), type::meta, FontStyle::regular, avail);
    const float lw = measurer.advance(lbl, type::meta, FontStyle::regular);
    const float lx = std::clamp(cx - lw * 0.5F, plot_x, std::max(plot_x, plot_x + plot_w - lw));
    push_label(scene, measurer, lx, x_lbl_y, 16.0F, lbl, type::meta, FontStyle::regular, pal.muted, false, lw);
  }

  // Populate full plain-text summary for block-level `diagram_anchor` selection/copy.
  for (std::size_t i = 0U; i < n_pts; ++i) {
    if (!scene.plain.empty() && scene.plain.back() != '\n') {
      scene.plain.push_back('\n');
    }
    scene.plain.append(point_label_at(blk, i));
    for (std::size_t s = 0U; s < n_ser; ++s) {
      scene.plain.push_back('\t');
      scene.plain.append(format_compact_number(raw_val_at(blk, s, i), blk.unit));
    }
  }

  cur_y = x_lbl_y + 18.0F + pad_y;
}

}  // namespace

IuiScene layout_chart(const ChartBlock& blk, const IuiPalette& pal, TextMeasurer& measurer, float eff_w) {
  if (blk.series.empty()) {
    return {};
  }
  std::size_t max_val_pts = 0U;
  for (const ChartSeries& s : blk.series) {
    max_val_pts = std::max(max_val_pts, s.values.size());
  }
  if (max_val_pts == 0U) {
    return {};
  }
  const std::size_t n_pts = std::max(blk.labels.size(), max_val_pts);

  IuiScene scene{};
  constexpr float kPadX = 16.0F;
  constexpr float kPadY = 14.0F;

  // Placeholder card rect at index 0; height finalized at the end.
  scene.primitives.push_back(
      make_scene_rect(Rect{0.0F, 0.0F, eff_w, 120.0F}, kTileRadius, pal.panel_bg, pal.line_soft, 1.0F));

  const float inner_x = kPadX;
  const float inner_w = std::max(60.0F, eff_w - kPadX * 2.0F);
  float cur_y = kPadY;

  // Vertical Cartesian charts (`bar`/`line`/`area`) have no selectable row labels, so their title stays
  // non-selectable and feeds `scene.plain` directly so `markdown_layout` emits a full-block `diagram_anchor`.
  const bool title_selectable = (blk.chart_kind == ChartKind::donut || blk.chart_kind == ChartKind::hbar);

  if (!blk.title.empty() || !blk.unit.empty()) {
    float unit_w = 0.0F;
    if (!blk.unit.empty()) {
      const float unit_budget = blk.title.empty() ? inner_w : (inner_w * 0.42F);
      const std::string unit_lbl = truncate_text(measurer, blk.unit, type::meta, FontStyle::medium, unit_budget);
      if (!unit_lbl.empty()) {
        unit_w = measurer.advance(unit_lbl, type::meta, FontStyle::medium);
        push_label(scene,
                   measurer,
                   std::max(inner_x, inner_x + inner_w - unit_w),
                   cur_y + 1.0F,
                   18.0F,
                   unit_lbl,
                   type::meta,
                   FontStyle::medium,
                   pal.muted,
                   false,
                   unit_w);
        unit_w += 10.0F;
      }
    }
    if (!blk.title.empty()) {
      const float title_budget = std::max(0.0F, inner_w - unit_w);
      const std::string t = truncate_text(measurer, blk.title, type::ui, FontStyle::semibold, title_budget);
      push_label(scene, measurer, inner_x, cur_y, 20.0F, t, type::ui, FontStyle::semibold, pal.text, title_selectable);
      if (title_selectable) {
        if (!scene.plain.empty()) {
          scene.plain.push_back('\n');
        }
      } else {
        scene.plain.append(blk.title);
        scene.plain.push_back('\n');
      }
    }
    cur_y += 26.0F;
  }

  // Multi-series wrapped legend (for bar/hbar/line/area when >1 series).
  if (blk.chart_kind != ChartKind::donut && blk.series.size() > 1U) {
    float lx = inner_x;
    const float max_item_txt_w = std::max(24.0F, inner_w - 14.0F);
    for (std::size_t s = 0U; s < blk.series.size(); ++s) {
      const std::string raw_name = blk.series[s].name.empty() ? std::format("Series {}", s + 1U) : blk.series[s].name;
      const std::string sname = truncate_text(measurer, raw_name, type::meta, FontStyle::medium, max_item_txt_w);
      const float name_w = measurer.advance(sname, type::meta, FontStyle::medium);
      const float sw = 14.0F + name_w;
      if (lx > inner_x && lx + sw > inner_x + inner_w + 0.5F) {
        lx = inner_x;
        cur_y += 18.0F;
      }
      const Color col = series_color(blk, pal, s);
      if (blk.series[s].hatched) {
        scene.primitives.push_back(make_scene_rect_hatched(Rect{lx, cur_y + 4.0F, 8.0F, 8.0F},
                                                           2.0F,
                                                           col,
                                                           pal.chart_hatch,
                                                           4.5F,
                                                           0.40F,
                                                           kHatchAngleRad));
      } else {
        scene.primitives.push_back(make_scene_rect(Rect{lx, cur_y + 4.0F, 8.0F, 8.0F}, 2.0F, col));
      }
      push_label(scene,
                 measurer,
                 lx + 14.0F,
                 cur_y,
                 16.0F,
                 sname,
                 type::meta,
                 FontStyle::medium,
                 pal.subtext,
                 false,
                 name_w);
      lx += sw + 14.0F;
    }
    cur_y += 24.0F;
  }

  if (blk.chart_kind == ChartKind::donut) {
    layout_donut_chart(scene, blk, pal, measurer, n_pts, inner_x, inner_w, cur_y, kPadY);
  } else if (blk.chart_kind == ChartKind::hbar) {
    layout_hbar_chart(scene, blk, pal, measurer, n_pts, inner_x, inner_w, cur_y, kPadY);
  } else {
    layout_cartesian_chart(scene, blk, pal, measurer, n_pts, inner_x, inner_w, cur_y, kPadY);
  }

  scene.primitives[0].rect.h = cur_y;
  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

}  // namespace orangutan::vkui::iui::detail
