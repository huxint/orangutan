#include "doc/iui_layout.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doc/iui_rich_text.hpp"
#include "doc/scene_primitives.hpp"

namespace orangutan::vkui::iui {
namespace {

constexpr float kMinWidth = 180.0F;
constexpr float kTileRadius = kRadiusMd;  // 10px

struct ToneColors {
  Color fg{};
  Color bg{};
};

[[nodiscard]] ToneColors tone_colors(SemanticTone tone, const IuiPalette& pal) noexcept {
  switch (tone) {
    case SemanticTone::good:
      return {.fg = pal.green, .bg = pal.green_soft};
    case SemanticTone::info:
      return {.fg = pal.blue, .bg = pal.blue_soft};
    case SemanticTone::warn:
      return {.fg = pal.amber, .bg = pal.amber_soft};
    case SemanticTone::bad:
      return {.fg = pal.red, .bg = pal.red_soft};
    case SemanticTone::neutral:
      return {.fg = pal.muted, .bg = pal.hover_bg};
  }
  return {.fg = pal.muted, .bg = pal.hover_bg};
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

[[nodiscard]] float measure_pill_w(TextMeasurer& measurer, std::string_view text, bool with_dot = false) {
  if (text.empty()) {
    return 0.0F;
  }
  return 14.0F + (with_dot ? 9.0F : 0.0F) + measurer.advance(text, type::meta, FontStyle::semibold);
}

void push_pill(IuiScene& scene,
               TextMeasurer& measurer,
               float x,
               float y,
               float h,
               std::string text,
               Color bg,
               Color fg,
               bool with_dot = false) {
  if (text.empty()) {
    return;
  }
  const float pad_x = 7.0F;
  const float dot_space = with_dot ? 9.0F : 0.0F;
  const float tw = measurer.advance(text, type::meta, FontStyle::semibold);
  const float w = pad_x * 2.0F + dot_space + tw;
  scene.primitives.push_back(make_scene_rect(Rect{x, y, w, h}, kRadiusPill, bg));
  if (with_dot) {
    scene.primitives.push_back(make_scene_circle(x + pad_x + 2.5F, y + h * 0.5F, 2.5F, fg));
  }
  push_label(scene,
             measurer,
             x + pad_x + dot_space,
             y,
             h,
             std::move(text),
             type::meta,
             FontStyle::semibold,
             fg,
             true,
             tw);
}

// ---------------------------------------------------------------------------
// 1. Metrics / KPI Grid Layout (with Sparkline Area Fill + Delta Pills)
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene
layout_metrics(const MetricsBlock& blk, const IuiPalette& pal, TextMeasurer& measurer, float eff_w) {
  if (blk.items.empty()) {
    return {};
  }

  IuiScene scene{};
  float cur_y = 0.0F;

  if (!blk.title.empty()) {
    const std::string title = truncate_text(measurer, blk.title, type::ui, FontStyle::semibold, eff_w);
    push_label(scene, measurer, 0.0F, cur_y, 20.0F, title, type::ui, FontStyle::semibold, pal.text);
    if (!scene.plain.empty()) {
      scene.plain.push_back('\n');
    }
    cur_y += 26.0F;
  }

  const std::size_t n = blk.items.size();
  constexpr float kGap = 10.0F;
  std::size_t cols = 1U;
  if (eff_w >= 560.0F) {
    cols = (n == 3U) ? 3U : std::min<std::size_t>(n, 4U);
  } else if (eff_w >= 340.0F) {
    cols = std::min<std::size_t>(n, 2U);
  }
  while (cols > 1U && (eff_w - kGap * static_cast<float>(cols - 1U)) / static_cast<float>(cols) < 132.0F) {
    --cols;
  }
  const float tile_w = (eff_w - kGap * static_cast<float>(cols - 1U)) / static_cast<float>(cols);
  const float val_pt = tile_w < 156.0F ? 18.0F : 20.0F;
  constexpr float kPadX = 14.0F;
  constexpr float kPadY = 12.0F;

  for (std::size_t row_start = 0U; row_start < n; row_start += cols) {
    const std::size_t row_end = std::min(n, row_start + cols);
    if (row_start > 0U) {
      cur_y += kGap;
    }

    // Equalize tile heights per row based on presence of secondary row / progress bar.
    bool any_bottom = false;
    bool any_progress = false;
    for (std::size_t i = row_start; i < row_end; ++i) {
      const auto& it = blk.items[i];
      if (!it.delta.empty() || !it.sub.empty()) {
        any_bottom = true;
      }
      if (it.progress.has_value()) {
        any_progress = true;
      }
    }

    const float label_h = 16.0F;
    const float value_h = val_pt * 1.32F;
    const float bottom_h = any_bottom ? 20.0F : 0.0F;
    const float prog_h = any_progress ? 10.0F : 0.0F;
    const float tile_h = kPadY * 2.0F + label_h + 6.0F + value_h + (any_bottom ? (6.0F + bottom_h) : 0.0F) + prog_h;

    for (std::size_t i = row_start; i < row_end; ++i) {
      const std::size_t c = i - row_start;
      const float tx = static_cast<float>(c) * (tile_w + kGap);
      const float ty = cur_y;
      const MetricItem& item = blk.items[i];
      const ToneColors tc = tone_colors(item.tone, pal);

      // Calm recessed monochrome tile with whisper edge.
      scene.primitives.push_back(
          make_scene_rect(Rect{tx, ty, tile_w, tile_h}, kTileRadius, pal.panel_bg, pal.line_soft, 1.0F));

      const float inner_x = tx + kPadX;
      const float inner_w = std::max(40.0F, tile_w - kPadX * 2.0F);
      float iy = ty + kPadY;

      // Top row: muted label + optional status badge pill on right.
      float status_w = 0.0F;
      if (!item.status.empty()) {
        status_w = measure_pill_w(measurer, item.status, true);
        if (status_w < inner_w * 0.55F) {
          push_pill(scene, measurer, inner_x + inner_w - status_w, iy - 1.0F, 18.0F, item.status, tc.bg, tc.fg, true);
          status_w += 6.0F;
        } else {
          status_w = 0.0F;
        }
      }
      const std::string lbl = truncate_text(measurer, item.label, type::meta, FontStyle::medium, inner_w - status_w);
      push_label(scene, measurer, inner_x, iy, label_h, lbl, type::meta, FontStyle::medium, pal.muted);
      iy += label_h + 6.0F;

      // Middle row: bold tabular KPI value + optional sparkline with translucent area fill & terminal dot.
      const bool draw_spark = item.sparkline.size() >= 2U && inner_w >= 120.0F;
      const float spark_w = draw_spark ? std::clamp(inner_w * 0.34F, 44.0F, 68.0F) : 0.0F;
      const float val_budget = draw_spark ? std::max(40.0F, inner_w - spark_w - 8.0F) : inner_w;
      const std::string val_txt = truncate_text(measurer, item.value, val_pt, FontStyle::bold, val_budget);
      push_label(scene, measurer, inner_x, iy, value_h, val_txt, val_pt, FontStyle::bold, pal.text);

      if (draw_spark) {
        const float sx0 = inner_x + inner_w - spark_w;
        const float sy0 = iy + 2.0F;
        const float sh = std::max(16.0F, value_h - 4.0F);
        const auto [mn_it, mx_it] = std::ranges::minmax_element(item.sparkline);
        const float mn = *mn_it;
        const float mx = *mx_it;
        const float span = std::max(1e-4F, mx - mn);
        const Color spark_col = (item.tone == SemanticTone::good)
                                    ? pal.green
                                    : ((item.tone == SemanticTone::bad)
                                           ? pal.red
                                           : ((item.tone == SemanticTone::warn) ? pal.amber : pal.chart_colors[0]));
        const Color area_col = spark_col.with_alpha(pal.dark ? 0.16F : 0.12F);

        const std::size_t pts = item.sparkline.size();
        const float step_x = spark_w / static_cast<float>(pts - 1U);
        const float base_y = sy0 + sh;
        std::vector<float> px(pts);
        std::vector<float> py(pts);
        for (std::size_t k = 0U; k < pts; ++k) {
          px[k] = sx0 + static_cast<float>(k) * step_x;
          const float norm = (item.sparkline[k] - mn) / span;
          py[k] = sy0 + 2.0F + (1.0F - norm) * (sh - 4.0F);
        }
        // Subtle translucent area fill under sparkline via paired triangles.
        for (std::size_t k = 0U; k + 1U < pts; ++k) {
          push_triangle_if_visible(scene, px[k], py[k], px[k + 1U], py[k + 1U], px[k + 1U], base_y, area_col);
          push_triangle_if_visible(scene, px[k], py[k], px[k + 1U], base_y, px[k], base_y, area_col);
        }
        for (std::size_t k = 0U; k + 1U < pts; ++k) {
          scene.primitives.push_back(make_scene_line(px[k], py[k], px[k + 1U], py[k + 1U], 1.65F, spark_col));
        }
        // Crisp terminal point dot.
        scene.primitives.push_back(make_scene_circle(px.back(), py.back(), 2.6F, spark_col));
        scene.tooltips.push_back(IuiTooltipZone{
            .rect = Rect{sx0 - 2.0F, sy0 - 2.0F, spark_w + 4.0F, sh + 4.0F},
            .text = std::format("{} · min {} · max {} · latest {}",
                                item.label,
                                format_compact_number(mn),
                                format_compact_number(mx),
                                format_compact_number(item.sparkline.back())),
            .hover_fill = pal.hover_bg.with_alpha(0.35F),
        });
      }

      iy += value_h;

      // Bottom metadata row: delta pill + secondary caption.
      if (any_bottom) {
        iy += 6.0F;
        float bx = inner_x;
        if (!item.delta.empty()) {
          const float delta_txt_budget = std::max(0.0F, inner_w - 14.0F);
          const std::string delta_txt =
              truncate_text(measurer, item.delta, type::meta, FontStyle::semibold, delta_txt_budget);
          if (!delta_txt.empty()) {
            const float dw = measure_pill_w(measurer, delta_txt, false);
            push_pill(scene, measurer, bx, iy + 1.0F, 18.0F, delta_txt, tc.bg, tc.fg, false);
            bx += dw + 6.0F;
          }
        }
        if (!item.sub.empty()) {
          const float rem = std::max(0.0F, inner_x + inner_w - bx);
          if (rem >= 24.0F) {
            const std::string sub = truncate_text(measurer, item.sub, type::meta, FontStyle::regular, rem);
            push_label(scene, measurer, bx, iy, bottom_h, sub, type::meta, FontStyle::regular, pal.muted);
          }
        }
        iy += bottom_h;
      }

      // Optional thin progress bar pinned near tile bottom.
      if (item.progress.has_value()) {
        const float py_bar = ty + tile_h - kPadY - 3.5F;
        const float frac = std::clamp(*item.progress, 0.0F, 1.0F);
        scene.primitives.push_back(make_scene_rect(Rect{inner_x, py_bar, inner_w, 3.5F}, 2.0F, pal.line_soft));
        const Color fill_col =
            (frac >= 0.99F || item.tone == SemanticTone::good)
                ? pal.green
                : ((item.tone == SemanticTone::bad) ? pal.red
                                                    : ((item.tone == SemanticTone::warn) ? pal.amber : pal.blue));
        if (frac > 0.005F) {
          const float fill_w = std::min(inner_w, std::max(4.0F, inner_w * frac));
          scene.primitives.push_back(make_scene_rect(Rect{inner_x, py_bar, fill_w, 3.5F}, 2.0F, fill_col));
        }
      }

      if (!scene.plain.empty() && scene.plain.back() != '\n') {
        scene.plain.push_back('\n');
      }
    }
    cur_y += tile_h;
  }

  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

// ---------------------------------------------------------------------------
// 2. Frameless Status-Coded Vertical Steps / Timeline Layout
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene layout_steps(const StepsBlock& blk, const IuiPalette& pal, TextMeasurer& measurer, float eff_w) {
  if (blk.steps.empty()) {
    return {};
  }

  IuiScene scene{};
  float cur_y = 0.0F;

  if (!blk.title.empty()) {
    const std::string title = truncate_text(measurer, blk.title, type::ui, FontStyle::semibold, eff_w);
    push_label(scene, measurer, 0.0F, cur_y, 20.0F, title, type::ui, FontStyle::semibold, pal.text);
    if (!scene.plain.empty()) {
      scene.plain.push_back('\n');
    }
    cur_y += 28.0F;
  }

  constexpr float kNodeCx = 10.0F;
  constexpr float kNodeR = 9.0F;
  constexpr float kBodyX = 30.0F;
  constexpr float kStepGap = 14.0F;
  const float body_w = std::max(40.0F, eff_w - kBodyX);
  const FontMetrics title_fm = measurer.metrics(type::body, FontStyle::semibold);
  const float title_lh = std::max(title_fm.line_height, type::body * 1.42F);
  const FontMetrics detail_fm = measurer.metrics(type::ui, FontStyle::regular);
  const float detail_lh = std::max(detail_fm.line_height, type::ui * 1.48F);

  std::vector<float> node_cys;
  node_cys.reserve(blk.steps.size());

  // First pass: measure step blocks & node centers so vertical connector rails render behind nodes.
  struct StepLayoutScratch {
    float top_y{0.0F};
    float node_cy{0.0F};
    std::vector<RichLine> detail_lines{};
    std::string meta_txt{};
    float meta_w{0.0F};
  };
  std::vector<StepLayoutScratch> rows;
  rows.reserve(blk.steps.size());

  const float max_meta_w = body_w * 0.45F;
  for (std::size_t i = 0U; i < blk.steps.size(); ++i) {
    const StepItem& st = blk.steps[i];
    StepLayoutScratch sc{};
    sc.top_y = cur_y;
    sc.node_cy = cur_y + title_lh * 0.5F;
    if (!st.meta.empty()) {
      sc.meta_txt = truncate_text(measurer, st.meta, type::meta, FontStyle::medium, max_meta_w);
      if (!sc.meta_txt.empty()) {
        sc.meta_w = measurer.advance(sc.meta_txt, type::meta, FontStyle::medium);
      }
    }
    float h = title_lh;
    if (!st.detail.empty()) {
      sc.detail_lines = wrap_rich_text(measurer, st.detail, type::ui, body_w);
      h += 3.0F + static_cast<float>(sc.detail_lines.size()) * detail_lh;
    }
    node_cys.push_back(sc.node_cy);
    rows.push_back(std::move(sc));
    cur_y += h + (i + 1U < blk.steps.size() ? kStepGap : 0.0F);
  }

  // Emit vertical connector rails behind status nodes.
  for (std::size_t i = 0U; i + 1U < blk.steps.size(); ++i) {
    const float y0 = node_cys[i] + kNodeR + 2.0F;
    const float y1 = node_cys[i + 1U] - kNodeR - 2.0F;
    if (y1 > y0 + 1.0F) {
      const Color rail_col = (blk.steps[i].status == StepStatus::done) ? pal.green.with_alpha(0.65F) : pal.line;
      scene.primitives.push_back(make_scene_line(kNodeCx, y0, kNodeCx, y1, 1.5F, rail_col));
    }
  }

  // Emit status nodes + text runs.
  for (std::size_t i = 0U; i < blk.steps.size(); ++i) {
    const StepItem& st = blk.steps[i];
    const auto& sc = rows[i];
    const float cy = sc.node_cy;

    Color meta_col = pal.muted;
    Color title_col = pal.text;
    switch (st.status) {
      case StepStatus::done:
        scene.primitives.push_back(make_scene_circle(kNodeCx, cy, kNodeR, pal.green));
        scene.primitives.push_back(make_scene_icon(IconKind::check, kNodeCx, cy, 11.0F, hex(0xFFFFFF)));
        meta_col = pal.green;
        break;
      case StepStatus::active:
        scene.primitives.push_back(make_scene_circle(kNodeCx, cy, kNodeR, pal.blue_soft));
        push_ring_padded(scene, kNodeCx, cy, kNodeR - 1.0F, 1.8F, pal.blue);
        scene.primitives.push_back(make_scene_circle(kNodeCx, cy, 3.2F, pal.blue));
        meta_col = pal.blue;
        break;
      case StepStatus::warn:
        scene.primitives.push_back(make_scene_circle(kNodeCx, cy, kNodeR, pal.amber_soft));
        push_ring_padded(scene, kNodeCx, cy, kNodeR - 1.0F, 1.8F, pal.amber);
        scene.primitives.push_back(make_scene_circle(kNodeCx, cy, 3.2F, pal.amber));
        meta_col = pal.amber;
        break;
      case StepStatus::error:
        scene.primitives.push_back(make_scene_circle(kNodeCx, cy, kNodeR, pal.red));
        scene.primitives.push_back(make_scene_icon(IconKind::close, kNodeCx, cy, 11.0F, hex(0xFFFFFF)));
        meta_col = pal.red;
        break;
      case StepStatus::pending:
        scene.primitives.push_back(make_scene_circle(kNodeCx, cy, kNodeR, pal.canvas_bg));
        push_ring_padded(scene, kNodeCx, cy, kNodeR - 1.0F, 1.5F, pal.line);
        title_col = lerp_color(pal.text, pal.muted, 0.30F);
        break;
    }

    const float meta_reserve = sc.meta_w > 0.0F ? (sc.meta_w + 10.0F) : 0.0F;
    const float title_budget = std::max(24.0F, body_w - meta_reserve);
    const std::string title_txt = truncate_text(measurer, st.title, type::body, FontStyle::semibold, title_budget);
    push_label(scene, measurer, kBodyX, sc.top_y, title_lh, title_txt, type::body, FontStyle::semibold, title_col);

    if (!sc.meta_txt.empty()) {
      push_label(scene,
                 measurer,
                 std::max(kBodyX, eff_w - sc.meta_w),
                 sc.top_y,
                 title_lh,
                 sc.meta_txt,
                 type::meta,
                 FontStyle::medium,
                 meta_col,
                 true,
                 sc.meta_w);
    }

    float dy = sc.top_y + title_lh + 3.0F;
    for (const RichLine& dline : sc.detail_lines) {
      push_rich_line(scene, measurer, kBodyX, dy, detail_lh, dline, type::ui, pal, pal.subtext);
      dy += detail_lh;
    }
    if (!scene.plain.empty() && scene.plain.back() != '\n') {
      scene.plain.push_back('\n');
    }
  }

  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

// ---------------------------------------------------------------------------
// 3. Structured Comparison / Feature Cards Grid (Equalized Row Heights)
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene layout_cards(const CardsBlock& blk, const IuiPalette& pal, TextMeasurer& measurer, float eff_w) {
  if (blk.items.empty()) {
    return {};
  }

  IuiScene scene{};
  float cur_y = 0.0F;

  if (!blk.title.empty()) {
    const std::string title = truncate_text(measurer, blk.title, type::ui, FontStyle::semibold, eff_w);
    push_label(scene, measurer, 0.0F, cur_y, 20.0F, title, type::ui, FontStyle::semibold, pal.text);
    if (!scene.plain.empty()) {
      scene.plain.push_back('\n');
    }
    cur_y += 26.0F;
  }

  const std::size_t n = blk.items.size();
  constexpr float kGap = 12.0F;
  std::size_t cols = (blk.columns > 0) ? static_cast<std::size_t>(std::clamp(blk.columns, 1, 3)) : (n == 3U ? 3U : 2U);
  cols = std::max<std::size_t>(1U, std::min(cols, n));
  if (eff_w < 460.0F) {
    cols = 1U;
  } else if (cols == 3U && eff_w < 620.0F) {
    cols = 2U;
  }
  const float card_w = (eff_w - kGap * static_cast<float>(cols - 1U)) / static_cast<float>(cols);
  constexpr float kPadX = 14.0F;
  constexpr float kPadY = 14.0F;
  const float inner_w = std::max(24.0F, card_w - kPadX * 2.0F);
  const float sub_lh = std::max(measurer.metrics(type::label, FontStyle::regular).line_height, type::label * 1.45F);
  const float pt_lh = std::max(measurer.metrics(type::ui, FontStyle::regular).line_height, type::ui * 1.45F);

  struct CardMeasure {
    std::vector<RichLine> sub_lines{};
    std::vector<std::vector<RichLine>> point_lines{};
    float height{0.0F};
  };

  for (std::size_t row_start = 0U; row_start < n; row_start += cols) {
    const std::size_t row_end = std::min(n, row_start + cols);
    if (row_start > 0U) {
      cur_y += kGap;
    }

    std::vector<CardMeasure> meas;
    meas.reserve(row_end - row_start);
    float row_h = 0.0F;

    for (std::size_t i = row_start; i < row_end; ++i) {
      const CardItem& item = blk.items[i];
      CardMeasure cm{};
      float h = kPadY + 20.0F;  // title row
      if (!item.subtitle.empty()) {
        cm.sub_lines = wrap_rich_text(measurer, item.subtitle, type::label, inner_w);
        h += 4.0F + static_cast<float>(cm.sub_lines.size()) * sub_lh;
      }
      if (!item.points.empty()) {
        h += 8.0F;
        cm.point_lines.reserve(item.points.size());
        for (std::size_t pi = 0U; pi < item.points.size(); ++pi) {
          auto pl = wrap_rich_text(measurer, item.points[pi], type::ui, std::max(24.0F, inner_w - 14.0F));
          h += static_cast<float>(pl.size()) * pt_lh + (pi + 1U < item.points.size() ? 4.0F : 0.0F);
          cm.point_lines.push_back(std::move(pl));
        }
      }
      if (!item.footer.empty()) {
        h += 12.0F + 1.0F + 8.0F + 16.0F;
      }
      h += kPadY;
      cm.height = h;
      row_h = std::max(row_h, h);
      meas.push_back(std::move(cm));
    }

    for (std::size_t i = row_start; i < row_end; ++i) {
      const std::size_t c = i - row_start;
      const CardItem& item = blk.items[i];
      const CardMeasure& cm = meas[c];
      const float cx = static_cast<float>(c) * (card_w + kGap);
      const float cy = cur_y;
      const ToneColors tc = tone_colors(item.tone, pal);
      const bool highlight = item.recommended || item.tone == SemanticTone::good;
      const Color border_col = highlight ? pal.green.with_alpha(0.55F) : pal.line_soft;

      scene.primitives.push_back(make_scene_rect(Rect{cx, cy, card_w, row_h},
                                                 kTileRadius,
                                                 pal.panel_bg,
                                                 border_col,
                                                 highlight ? 1.25F : 1.0F));

      const float ix = cx + kPadX;
      float iy = cy + kPadY;

      float badge_w = 0.0F;
      if (!item.badge.empty()) {
        badge_w = measure_pill_w(measurer, item.badge, false);
        if (badge_w < inner_w * 0.55F) {
          push_pill(scene, measurer, ix + inner_w - badge_w, iy + 1.0F, 18.0F, item.badge, tc.bg, tc.fg, false);
          badge_w += 8.0F;
        } else {
          badge_w = 0.0F;
        }
      }
      const std::string title_txt =
          truncate_text(measurer, item.title, type::ui, FontStyle::semibold, std::max(0.0F, inner_w - badge_w));
      push_label(scene, measurer, ix, iy, 20.0F, title_txt, type::ui, FontStyle::semibold, pal.text);
      iy += 20.0F;

      if (!cm.sub_lines.empty()) {
        iy += 4.0F;
        for (const RichLine& sl : cm.sub_lines) {
          push_rich_line(scene, measurer, ix, iy, sub_lh, sl, type::label, pal, pal.muted);
          iy += sub_lh;
        }
      }

      if (!cm.point_lines.empty()) {
        iy += 8.0F;
        const Color dot_col = highlight ? pal.green : pal.muted;
        for (std::size_t pi = 0U; pi < cm.point_lines.size(); ++pi) {
          scene.primitives.push_back(make_scene_circle(ix + 4.0F, iy + pt_lh * 0.5F, 2.0F, dot_col));
          for (const RichLine& pl : cm.point_lines[pi]) {
            push_rich_line(scene, measurer, ix + 14.0F, iy, pt_lh, pl, type::ui, pal, pal.subtext);
            iy += pt_lh;
          }
          if (pi + 1U < cm.point_lines.size()) {
            iy += 4.0F;
          }
        }
      }

      if (!item.footer.empty()) {
        const float foot_div_y = cy + row_h - kPadY - 24.0F;
        scene.primitives.push_back(make_scene_divider(ix, foot_div_y, inner_w, pal.line_soft, 1.0F));
        const std::string ft = truncate_text(measurer, item.footer, type::meta, FontStyle::medium, inner_w);
        push_label(scene, measurer, ix, foot_div_y + 8.0F, 16.0F, ft, type::meta, FontStyle::medium, pal.muted);
      }

      if (!scene.plain.empty() && scene.plain.back() != '\n') {
        scene.plain.push_back('\n');
      }
    }

    cur_y += row_h;
  }

  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

// ---------------------------------------------------------------------------
// 4. Interactive Action Pill Strip (`ui:actions` / `ui:choices`)
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene
layout_actions(const ActionsBlock& blk, const IuiPalette& pal, TextMeasurer& measurer, float eff_w) {
  if (blk.items.empty()) {
    return {};
  }

  IuiScene scene{};
  float cur_y = 0.0F;
  float prompt_w = 0.0F;

  // Action buttons are emitted in `action_buttons` rather than `labels`, so keep `prompt` non-selectable and write
  // both prompt and button labels into `scene.plain` for unified block-level `diagram_anchor` selection.
  if (!blk.prompt.empty()) {
    const std::string p = truncate_text(measurer, blk.prompt, type::meta, FontStyle::medium, eff_w);
    prompt_w = measurer.advance(p, type::meta, FontStyle::medium);
    push_label(scene, measurer, 0.0F, cur_y, 18.0F, p, type::meta, FontStyle::medium, pal.muted, false, prompt_w);
    scene.plain.append(blk.prompt);
    scene.plain.push_back('\n');
    cur_y += 22.0F;
  }

  constexpr float kBtnH = 30.0F;
  constexpr float kGapX = 8.0F;
  constexpr float kGapY = 8.0F;
  constexpr float kPadLeft = 11.0F;
  constexpr float kIconSlot = 18.0F;
  constexpr float kPadRight = 12.0F;

  float bx = 0.0F;
  float max_right = prompt_w;
  for (const ActionItem& act : blk.items) {
    const float max_txt_w = std::max(16.0F, eff_w - kPadLeft - kIconSlot - kPadRight);
    const std::string lbl = truncate_text(measurer, act.label, type::label, FontStyle::medium, max_txt_w);
    const float bw =
        std::min(eff_w, kPadLeft + kIconSlot + measurer.advance(lbl, type::label, FontStyle::medium) + kPadRight);
    if (bx > 0.0F && bx + bw > eff_w + 0.5F) {
      bx = 0.0F;
      cur_y += kBtnH + kGapY;
    }
    scene.action_buttons.push_back(IuiActionButton{
        .rect = Rect{bx, cur_y, bw, kBtnH},
        .kind = act.kind,
        .label = lbl,
        .value = act.value,
        .primary = act.primary,
    });
    if (!scene.plain.empty() && scene.plain.back() != '\n') {
      scene.plain.append(" · ");
    }
    scene.plain.append(act.label);
    bx += bw + kGapX;
    max_right = std::max(max_right, bx - kGapX);
  }

  scene.width = std::min(eff_w, std::max(max_right, 80.0F));
  scene.height = cur_y + kBtnH;
  return scene;
}

}  // namespace

IuiPalette IuiPalette::from_theme(const Theme& theme) noexcept {
  return IuiPalette{
      .dark = theme.dark,
      .on_accent = false,
      .canvas_bg = theme.surface,
      .panel_bg = theme.panel,
      .hover_bg = theme.hover,
      .text = theme.text,
      .subtext = theme.subtext,
      .muted = theme.muted,
      .accent = theme.accent,
      .on_accent_fg = theme.on_accent,
      .line = theme.line,
      .line_soft = theme.line_soft,
      .green = theme.green,
      .green_soft = theme.green_soft,
      .blue = theme.blue,
      .blue_soft = theme.blue_soft,
      .amber = theme.amber,
      .amber_soft = theme.amber_soft,
      .red = theme.red,
      .red_soft = theme.red_soft,
      .chart_hatch = theme.chart_hatch_stripe,
      .chart_colors = theme.chart_colors,
  };
}

IuiScene layout_iui(const IuiBlock& block, const IuiPalette& palette, TextMeasurer& measurer, float max_width) {
  if (!block.valid()) {
    return {};
  }
  const float eff_w = std::max(kMinWidth, max_width);
  switch (block.kind) {
    case IuiKind::metrics:
      if (const auto* m = std::get_if<MetricsBlock>(&block.data)) {
        return layout_metrics(*m, palette, measurer, eff_w);
      }
      break;
    case IuiKind::chart:
      if (const auto* c = std::get_if<ChartBlock>(&block.data)) {
        return detail::layout_chart(*c, palette, measurer, eff_w);
      }
      break;
    case IuiKind::steps:
      if (const auto* s = std::get_if<StepsBlock>(&block.data)) {
        return layout_steps(*s, palette, measurer, eff_w);
      }
      break;
    case IuiKind::cards:
      if (const auto* cd = std::get_if<CardsBlock>(&block.data)) {
        return layout_cards(*cd, palette, measurer, eff_w);
      }
      break;
    case IuiKind::actions:
      if (const auto* a = std::get_if<ActionsBlock>(&block.data)) {
        return layout_actions(*a, palette, measurer, eff_w);
      }
      break;
    case IuiKind::tabs:
    case IuiKind::unknown:
      break;
  }
  return {};
}

}  // namespace orangutan::vkui::iui
