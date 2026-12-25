#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "doc/mermaid_layout_internal.hpp"

namespace orangutan::vkui::mermaid::detail {

struct Pt {
  float x{0.0F};
  float y{0.0F};
};

enum class PortFace : std::uint8_t {
  right = 0,
  left,
  bottom,
  top
};

void emit_rect(DiagramScene& scene,
               Rect r,
               float radius,
               Color fill,
               Color border = Color{0, 0, 0, 0},
               float border_w = 0.0F);

void emit_circle(DiagramScene& scene,
                 float cx,
                 float cy,
                 float r,
                 Color fill,
                 Color border = Color{0, 0, 0, 0},
                 float border_w = 0.0F);

void emit_line(DiagramScene& scene, float x0, float y0, float x1, float y1, float thickness, Color color);

void emit_dashed_line(DiagramScene& scene,
                      float x0,
                      float y0,
                      float x1,
                      float y1,
                      float thickness,
                      Color color,
                      float dash_len = 5.0F,
                      float gap_len = 4.0F);

void emit_triangle(DiagramScene& scene,
                   float x0,
                   float y0,
                   float x1,
                   float y1,
                   float x2,
                   float y2,
                   Color fill,
                   float round_r = 0.0F);

void emit_arrowhead(DiagramScene& scene, Pt tip, Pt unit_dir, ArrowHead head, Color color, float stroke_w);

void emit_styled_segment(DiagramScene& scene, Pt a, Pt b, EdgeStyle style, Color color);

/// Emit a multi-point curve or rounded-corner path with continuous arc-length dashing and crisp arrowhead trimming.
void emit_polyline_styled(DiagramScene& scene,
                          std::vector<Pt> pts,
                          EdgeStyle style,
                          Color color,
                          float trim_start,
                          float trim_end);

[[nodiscard]] std::vector<Pt> sample_cubic_bezier(Pt p0, Pt c1, Pt c2, Pt p3, int steps = 14);

/// Convert an orthogonal or polyline corner list into a smooth path with rounded corner fillets.
[[nodiscard]] std::vector<Pt> sample_rounded_polyline(std::span<const Pt> corners, float max_r = 12.0F);

/// Exact shape-aware boundary port point along a cardinal face with perpendicular spread offset.
[[nodiscard]] Pt shape_port_point(Rect box, NodeShape shape, PortFace face, float offset) noexcept;

/// Exact intersection of the ray from `origin` (inside `box`) toward `target` with the shape's outer border.
[[nodiscard]] Pt clip_ray_to_shape(Rect box, NodeShape shape, Pt origin, Pt target) noexcept;

void emit_node_shape(DiagramScene& scene, Rect r, NodeShape shape, const DiagramPalette& pal, bool is_state_diagram);

void emit_note_box(DiagramScene& scene, Rect r, const WrappedText& wt, const DiagramPalette& pal);

void emit_actor_icon(DiagramScene& scene, float cx, float top_y, Color stroke, Color head_fill);

}  // namespace orangutan::vkui::mermaid::detail
