#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

#include "text/text_types.hpp"
#include "ui/geometry.hpp"
#include "ui/icons.hpp"
#include "ui/theme.hpp"

namespace orangutan::vkui {

/// Shared GPU-ready 2D analytical SDF primitive kinds used by Mermaid, Intelligent UI, and Markdown scenes.
enum class ScenePrimitiveKind : std::uint8_t {
  rect = 0,
  rect_gradient,
  rect_hatched,
  divider,
  circle,
  ring,
  line,
  dashed_line,
  triangle,
  arc,
  icon,
};

/// Single GPU-ready 2D analytical SDF primitive in scene-local coordinates.
/// `rect` is always a positive axis-aligned bounding box for uniform culling and translation.
/// Per-kind `aux` payload:
/// - `rect_gradient`: `aux[0]` = gradient mode (0 = vertical, 1 = horizontal, 2 = diagonal).
/// - `rect_hatched`:  `aux[0]` = stripe_spacing, `aux[1]` = stripe_ratio, `aux[2]` = angle_rad.
/// - `line`:          `aux[0..3]` = `(x0, y0, x1, y1)` relative to `(rect.x, rect.y)`.
/// - `dashed_line`:   `aux[0..3]` = `(x0, y0, x1, y1)` relative to `(rect.x, rect.y)`,
///                    `aux[4]` = dash_len, `aux[5]` = gap_len.
/// - `triangle`:      `aux[0..5]` = `(x0, y0, x1, y1, x2, y2)` relative to `(rect.x, rect.y)`.
/// - `arc`:           `aux[0]` = start_rad, `aux[1]` = sweep_rad (centered at `rect.center()`).
struct ScenePrimitive {
  ScenePrimitiveKind kind{ScenePrimitiveKind::rect};
  Rect rect{};
  std::array<float, 6> aux{};
  float radius{0.0F};
  Color fill{};
  Color border{};
  float border_w{0.0F};
  IconKind icon{IconKind::check};
};

/// Positioned text label in scene-local coordinates shared across diagram and Intelligent UI scenes.
struct SceneLabel {
  Rect box{};
  float baseline{0.0F};
  float pt{type::body};
  FontStyle font{FontStyle::regular};
  Color color{};
  std::string text{};
  bool selectable{true};
  std::uint32_t plain_begin{0U};
  std::uint32_t plain_end{0U};
};

[[nodiscard]] constexpr ScenePrimitive
make_scene_rect(Rect r, float radius, Color fill, Color border = Color{0, 0, 0, 0}, float border_w = 0.0F) noexcept {
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::rect,
      .rect = r,
      .radius = radius,
      .fill = fill,
      .border = border,
      .border_w = border_w,
  };
}

[[nodiscard]] constexpr ScenePrimitive
make_scene_rect_gradient(Rect r, float radius, Color c0, Color c1, float mode = 0.0F) noexcept {
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::rect_gradient,
      .rect = r,
      .aux = {mode, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F},
      .radius = radius,
      .fill = c0,
      .border = c1,
  };
}

[[nodiscard]] constexpr ScenePrimitive make_scene_rect_hatched(Rect r,
                                                               float radius,
                                                               Color fill,
                                                               Color stripe,
                                                               float stripe_spacing = 6.0F,
                                                               float stripe_ratio = 0.38F,
                                                               float angle_rad = 0.78539816F) noexcept {
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::rect_hatched,
      .rect = r,
      .aux = {stripe_spacing, stripe_ratio, angle_rad, 0.0F, 0.0F, 0.0F},
      .radius = radius,
      .fill = fill,
      .border = stripe,
  };
}

[[nodiscard]] constexpr ScenePrimitive
make_scene_divider(float x, float y, float w, Color color, float thickness = 1.0F) noexcept {
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::divider,
      .rect = Rect{x, y, w, thickness},
      .fill = color,
      .border_w = thickness,
  };
}

[[nodiscard]] constexpr ScenePrimitive make_scene_circle(float cx,
                                                         float cy,
                                                         float radius,
                                                         Color fill,
                                                         Color border = Color{0, 0, 0, 0},
                                                         float border_w = 0.0F) noexcept {
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::circle,
      .rect = Rect{cx - radius, cy - radius, radius * 2.0F, radius * 2.0F},
      .radius = radius,
      .fill = fill,
      .border = border,
      .border_w = border_w,
  };
}

[[nodiscard]] constexpr ScenePrimitive
make_scene_ring(float cx, float cy, float radius, float thickness, Color color) noexcept {
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::ring,
      .rect = Rect{cx - radius, cy - radius, radius * 2.0F, radius * 2.0F},
      .radius = radius,
      .fill = color,
      .border = color,
      .border_w = thickness,
  };
}

[[nodiscard]] constexpr ScenePrimitive
make_scene_line(float x0, float y0, float x1, float y1, float thickness, Color color) noexcept {
  const float pad = thickness + 1.0F;
  const float rx = std::min(x0, x1) - pad;
  const float ry = std::min(y0, y1) - pad;
  const float rw = std::max(1.0F, std::max(x0, x1) + pad - rx);
  const float rh = std::max(1.0F, std::max(y0, y1) + pad - ry);
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::line,
      .rect = Rect{rx, ry, rw, rh},
      .aux = {x0 - rx, y0 - ry, x1 - rx, y1 - ry, 0.0F, 0.0F},
      .fill = color,
      .border_w = thickness,
  };
}

[[nodiscard]] constexpr ScenePrimitive make_scene_dashed_line(float x0,
                                                              float y0,
                                                              float x1,
                                                              float y1,
                                                              float thickness,
                                                              Color color,
                                                              float dash_len = 5.0F,
                                                              float gap_len = 4.0F) noexcept {
  const float pad = thickness + 1.0F;
  const float rx = std::min(x0, x1) - pad;
  const float ry = std::min(y0, y1) - pad;
  const float rw = std::max(1.0F, std::max(x0, x1) + pad - rx);
  const float rh = std::max(1.0F, std::max(y0, y1) + pad - ry);
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::dashed_line,
      .rect = Rect{rx, ry, rw, rh},
      .aux = {x0 - rx, y0 - ry, x1 - rx, y1 - ry, dash_len, gap_len},
      .fill = color,
      .border_w = thickness,
  };
}

[[nodiscard]] constexpr ScenePrimitive make_scene_triangle(float x0,
                                                           float y0,
                                                           float x1,
                                                           float y1,
                                                           float x2,
                                                           float y2,
                                                           Color fill,
                                                           float round_r = 0.0F) noexcept {
  const float pad = round_r + 1.0F;
  const float rx = std::min({x0, x1, x2}) - pad;
  const float ry = std::min({y0, y1, y2}) - pad;
  const float rw = std::max(1.0F, std::max({x0, x1, x2}) + pad - rx);
  const float rh = std::max(1.0F, std::max({y0, y1, y2}) + pad - ry);
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::triangle,
      .rect = Rect{rx, ry, rw, rh},
      .aux = {x0 - rx, y0 - ry, x1 - rx, y1 - ry, x2 - rx, y2 - ry},
      .radius = round_r,
      .fill = fill,
  };
}

[[nodiscard]] constexpr ScenePrimitive make_scene_arc(float cx,
                                                      float cy,
                                                      float radius,
                                                      float start_rad,
                                                      float sweep_rad,
                                                      float thickness,
                                                      Color color) noexcept {
  const float half = radius + thickness + 1.0F;
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::arc,
      .rect = Rect{cx - half, cy - half, half * 2.0F, half * 2.0F},
      .aux = {start_rad, sweep_rad, 0.0F, 0.0F, 0.0F, 0.0F},
      .radius = radius,
      .fill = color,
      .border_w = thickness,
  };
}

[[nodiscard]] constexpr ScenePrimitive
make_scene_icon(IconKind icon, float cx, float cy, float size, Color color, float stroke_w = 0.0F) noexcept {
  const float half = size * 0.5F;
  return ScenePrimitive{
      .kind = ScenePrimitiveKind::icon,
      .rect = Rect{cx - half, cy - half, size, size},
      .radius = size,
      .fill = color,
      .border_w = stroke_w,
      .icon = icon,
  };
}

}  // namespace orangutan::vkui
