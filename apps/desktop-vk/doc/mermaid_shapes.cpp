#include "doc/mermaid_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <ranges>
#include <utility>

namespace orangutan::vkui::mermaid::detail {

void emit_rect(DiagramScene& scene, Rect r, float radius, Color fill, Color border, float border_w) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  scene.primitives.push_back(make_scene_rect(r, radius, fill, border, border_w));
}

void emit_circle(DiagramScene& scene, float cx, float cy, float r, Color fill, Color border, float border_w) {
  if (r <= 0.0F) {
    return;
  }
  scene.primitives.push_back(make_scene_circle(cx, cy, r, fill, border, border_w));
}

void emit_line(DiagramScene& scene, float x0, float y0, float x1, float y1, float thickness, Color color) {
  scene.primitives.push_back(make_scene_line(x0, y0, x1, y1, thickness, color));
}

void emit_dashed_line(DiagramScene& scene,
                      float x0,
                      float y0,
                      float x1,
                      float y1,
                      float thickness,
                      Color color,
                      float dash_len,
                      float gap_len) {
  scene.primitives.push_back(make_scene_dashed_line(x0, y0, x1, y1, thickness, color, dash_len, gap_len));
}

void emit_triangle(DiagramScene& scene,
                   float x0,
                   float y0,
                   float x1,
                   float y1,
                   float x2,
                   float y2,
                   Color fill,
                   float round_r) {
  scene.primitives.push_back(make_scene_triangle(x0, y0, x1, y1, x2, y2, fill, round_r));
}

void emit_arrowhead(DiagramScene& scene, Pt tip, Pt unit_dir, ArrowHead head, Color color, float stroke_w) {
  if (head == ArrowHead::none) {
    return;
  }
  const float ux = unit_dir.x;
  const float uy = unit_dir.y;
  const float px = -uy;
  const float py = ux;

  switch (head) {
    case ArrowHead::normal: {
      const float len = 7.6F + (stroke_w - 1.25F) * 1.1F;
      const float half_w = 3.5F + (stroke_w - 1.25F) * 0.65F;
      const Pt base{tip.x - ux * len, tip.y - uy * len};
      emit_triangle(scene,
                    tip.x,
                    tip.y,
                    base.x + px * half_w,
                    base.y + py * half_w,
                    base.x - px * half_w,
                    base.y - py * half_w,
                    color,
                    0.45F);
      break;
    }
    case ArrowHead::open: {
      const float len = 8.0F;
      const float half_w = 4.5F;
      const Pt base{tip.x - ux * len, tip.y - uy * len};
      emit_line(scene, tip.x, tip.y, base.x + px * half_w, base.y + py * half_w, stroke_w, color);
      emit_line(scene, tip.x, tip.y, base.x - px * half_w, base.y - py * half_w, stroke_w, color);
      break;
    }
    case ArrowHead::cross: {
      const Pt c{tip.x - ux * 5.0F, tip.y - uy * 5.0F};
      const float d = 4.2F;
      emit_line(scene, c.x - d, c.y - d, c.x + d, c.y + d, stroke_w + 0.2F, color);
      emit_line(scene, c.x - d, c.y + d, c.x + d, c.y - d, stroke_w + 0.2F, color);
      break;
    }
    case ArrowHead::circle: {
      const Pt c{tip.x - ux * 3.5F, tip.y - uy * 3.5F};
      emit_circle(scene, c.x, c.y, 3.5F, color);
      break;
    }
    case ArrowHead::none:
      break;
  }
}

void emit_styled_segment(DiagramScene& scene, Pt a, Pt b, EdgeStyle style, Color color) {
  const float thick = (style == EdgeStyle::thick) ? 1.85F : 1.25F;
  if (style == EdgeStyle::dashed) {
    emit_dashed_line(scene, a.x, a.y, b.x, b.y, thick, color, 5.0F, 3.8F);
  } else {
    emit_line(scene, a.x, a.y, b.x, b.y, thick, color);
  }
}

void emit_polyline_styled(DiagramScene& scene,
                          std::vector<Pt> pts,
                          EdgeStyle style,
                          Color color,
                          float trim_start,
                          float trim_end) {
  if (pts.size() < 2U) {
    return;
  }
  auto trim_front = [](std::vector<Pt>& p, float dist) {
    while (dist > 0.01F && p.size() >= 2U) {
      const float dx = p[1].x - p[0].x;
      const float dy = p[1].y - p[0].y;
      const float seg = std::hypot(dx, dy);
      if (seg <= dist + 0.01F && p.size() > 2U) {
        dist -= seg;
        p.erase(p.begin());
      } else if (seg > 1e-4F) {
        const float t = std::min(0.85F, dist / seg);
        p[0].x += dx * t;
        p[0].y += dy * t;
        break;
      } else {
        break;
      }
    }
  };
  if (trim_start > 0.0F) {
    trim_front(pts, trim_start);
  }
  if (trim_end > 0.0F) {
    std::ranges::reverse(pts);
    trim_front(pts, trim_end);
    std::ranges::reverse(pts);
  }
  if (pts.size() < 2U) {
    return;
  }

  const float thick = (style == EdgeStyle::thick) ? 1.85F : 1.25F;
  if (style != EdgeStyle::dashed) {
    for (std::size_t k = 0U; k + 1U < pts.size(); ++k) {
      if (std::hypot(pts[k + 1U].x - pts[k].x, pts[k + 1U].y - pts[k].y) >= 0.35F) {
        emit_line(scene, pts[k].x, pts[k].y, pts[k + 1U].x, pts[k + 1U].y, thick, color);
      }
    }
    return;
  }

  if (pts.size() == 2U) {
    emit_dashed_line(scene, pts[0].x, pts[0].y, pts[1].x, pts[1].y, thick, color, 5.0F, 3.8F);
    return;
  }
  constexpr float kDash = 5.0F;
  constexpr float kGap = 3.8F;
  constexpr float kPeriod = kDash + kGap;
  float phase = 0.0F;
  for (std::size_t k = 0U; k + 1U < pts.size(); ++k) {
    const Pt a = pts[k];
    const Pt b = pts[k + 1U];
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len = std::hypot(dx, dy);
    if (len < 0.25F) {
      continue;
    }
    // Native dashed_line on long straight runs keeps straight rails crisp and emits dashed_line primitives.
    if (len >= 24.0F) {
      emit_dashed_line(scene, a.x, a.y, b.x, b.y, thick, color, kDash, kGap);
      phase = std::fmod(phase + len, kPeriod);
      continue;
    }
    float pos = 0.0F;
    while (pos < len - 0.05F) {
      const float in_period = std::fmod(phase, kPeriod);
      const bool drawing = in_period < kDash;
      const float rem = drawing ? (kDash - in_period) : (kPeriod - in_period);
      const float step = std::min(rem, len - pos);
      if (drawing && step > 0.35F) {
        const float t0 = pos / len;
        const float t1 = (pos + step) / len;
        emit_line(scene, a.x + dx * t0, a.y + dy * t0, a.x + dx * t1, a.y + dy * t1, thick, color);
      }
      pos += step;
      phase = std::fmod(phase + step, kPeriod);
    }
  }
}

std::vector<Pt> sample_cubic_bezier(Pt p0, Pt c1, Pt c2, Pt p3, int steps) {
  std::vector<Pt> out;
  out.reserve(static_cast<std::size_t>(steps) + 1U);
  for (int i = 0; i <= steps; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(steps);
    const float u = 1.0F - t;
    const float b0 = u * u * u;
    const float b1 = 3.0F * u * u * t;
    const float b2 = 3.0F * u * t * t;
    const float b3 = t * t * t;
    out.push_back(Pt{
        b0 * p0.x + b1 * c1.x + b2 * c2.x + b3 * p3.x,
        b0 * p0.y + b1 * c1.y + b2 * c2.y + b3 * p3.y,
    });
  }
  return out;
}

std::vector<Pt> sample_rounded_polyline(std::span<const Pt> corners, float max_r) {
  if (corners.size() <= 2U) {
    return std::vector<Pt>{corners.begin(), corners.end()};
  }
  std::vector<Pt> out;
  out.reserve(corners.size() * 6U);
  out.push_back(corners.front());
  for (std::size_t i = 1U; i + 1U < corners.size(); ++i) {
    const Pt prev = corners[i - 1U];
    const Pt curr = corners[i];
    const Pt next = corners[i + 1U];
    const float d0 = std::hypot(curr.x - prev.x, curr.y - prev.y);
    const float d1 = std::hypot(next.x - curr.x, next.y - curr.y);
    const float r = std::min({max_r, d0 * 0.45F, d1 * 0.45F});
    if (r < 1.5F) {
      out.push_back(curr);
      continue;
    }
    const Pt enter{curr.x - ((curr.x - prev.x) / d0) * r, curr.y - ((curr.y - prev.y) / d0) * r};
    const Pt exit{curr.x + ((next.x - curr.x) / d1) * r, curr.y + ((next.y - curr.y) / d1) * r};
    constexpr int kArcSteps = 6;
    for (int s = 0; s <= kArcSteps; ++s) {
      const float t = static_cast<float>(s) / static_cast<float>(kArcSteps);
      const float u = 1.0F - t;
      out.push_back(Pt{
          u * u * enter.x + 2.0F * u * t * curr.x + t * t * exit.x,
          u * u * enter.y + 2.0F * u * t * curr.y + t * t * exit.y,
      });
    }
  }
  out.push_back(corners.back());
  return out;
}

Pt shape_port_point(Rect box, NodeShape shape, PortFace face, float offset) noexcept {
  const float cx = box.center_x();
  const float cy = box.center_y();
  const float hw = std::max(1.0F, box.w * 0.5F);
  const float hh = std::max(1.0F, box.h * 0.5F);

  if (shape == NodeShape::circle || shape == NodeShape::double_circle || shape == NodeShape::start_dot ||
      shape == NodeShape::end_bullseye) {
    const float r = std::min(hw, hh);
    const float off = std::clamp(offset, -r * 0.65F, r * 0.65F);
    const float reach = std::sqrt(std::max(0.0F, r * r - off * off));
    switch (face) {
      case PortFace::right:
        return Pt{cx + reach, cy + off};
      case PortFace::left:
        return Pt{cx - reach, cy + off};
      case PortFace::bottom:
        return Pt{cx + off, cy + reach};
      case PortFace::top:
        return Pt{cx + off, cy - reach};
    }
  }

  if (shape == NodeShape::diamond) {
    switch (face) {
      case PortFace::right: {
        const float dy = std::clamp(offset, -hh * 0.48F, hh * 0.48F);
        return Pt{cx + hw * (1.0F - std::abs(dy) / hh), cy + dy};
      }
      case PortFace::left: {
        const float dy = std::clamp(offset, -hh * 0.48F, hh * 0.48F);
        return Pt{cx - hw * (1.0F - std::abs(dy) / hh), cy + dy};
      }
      case PortFace::bottom: {
        const float dx = std::clamp(offset, -hw * 0.48F, hw * 0.48F);
        return Pt{cx + dx, cy + hh * (1.0F - std::abs(dx) / hw)};
      }
      case PortFace::top: {
        const float dx = std::clamp(offset, -hw * 0.48F, hw * 0.48F);
        return Pt{cx + dx, cy - hh * (1.0F - std::abs(dx) / hw)};
      }
    }
  }

  if (shape == NodeShape::stadium) {
    const float r = std::min(hw, hh);
    switch (face) {
      case PortFace::right: {
        const float dy = std::clamp(offset, -r * 0.65F, r * 0.65F);
        const float dx = std::sqrt(std::max(0.0F, r * r - dy * dy));
        return Pt{(box.x + box.w - r) + dx, cy + dy};
      }
      case PortFace::left: {
        const float dy = std::clamp(offset, -r * 0.65F, r * 0.65F);
        const float dx = std::sqrt(std::max(0.0F, r * r - dy * dy));
        return Pt{(box.x + r) - dx, cy + dy};
      }
      case PortFace::bottom:
        return Pt{std::clamp(cx + offset, box.x + r, box.x + box.w - r), box.y + box.h};
      case PortFace::top:
        return Pt{std::clamp(cx + offset, box.x + r, box.x + box.w - r), box.y};
    }
  }

  const float top_pad = (shape == NodeShape::cylinder) ? std::min(13.0F, box.h * 0.28F) : std::min(8.0F, hh * 0.45F);
  const float bot_pad = (shape == NodeShape::cylinder) ? std::min(9.0F, box.h * 0.20F) : std::min(8.0F, hh * 0.45F);
  const float side_pad = std::min(10.0F, hw * 0.45F);
  switch (face) {
    case PortFace::right:
      return Pt{box.x + box.w, std::clamp(cy + offset, box.y + top_pad, box.y + box.h - bot_pad)};
    case PortFace::left:
      return Pt{box.x, std::clamp(cy + offset, box.y + top_pad, box.y + box.h - bot_pad)};
    case PortFace::bottom:
      return Pt{std::clamp(cx + offset, box.x + side_pad, box.x + box.w - side_pad), box.y + box.h};
    case PortFace::top:
      return Pt{std::clamp(cx + offset, box.x + side_pad, box.x + box.w - side_pad), box.y};
  }
  return Pt{cx, cy};
}

Pt clip_ray_to_shape(Rect box, NodeShape shape, Pt origin, Pt target) noexcept {
  const float cx = box.center_x();
  const float cy = box.center_y();
  const float hw = std::max(1.0F, box.w * 0.5F);
  const float hh = std::max(1.0F, box.h * 0.5F);

  const float ox = std::clamp(origin.x, box.x + std::min(6.0F, hw * 0.4F), box.x + box.w - std::min(6.0F, hw * 0.4F));
  const float oy = std::clamp(origin.y, box.y + std::min(6.0F, hh * 0.4F), box.y + box.h - std::min(6.0F, hh * 0.4F));
  const float dx = target.x - ox;
  const float dy = target.y - oy;
  const float dist = std::hypot(dx, dy);
  if (dist < 1e-4F) {
    return Pt{ox, oy};
  }

  if (shape == NodeShape::circle || shape == NodeShape::double_circle || shape == NodeShape::start_dot ||
      shape == NodeShape::end_bullseye) {
    const float r = std::min(hw, hh);
    const float lx = ox - cx;
    const float ly = oy - cy;
    const float a = dx * dx + dy * dy;
    const float b = 2.0F * (lx * dx + ly * dy);
    const float c = lx * lx + ly * ly - r * r;
    const float disc = b * b - 4.0F * a * c;
    if (disc >= 0.0F) {
      const float t = (-b + std::sqrt(disc)) / (2.0F * a);
      if (t > 0.0F) {
        return Pt{ox + dx * t, oy + dy * t};
      }
    }
    return Pt{cx + (dx / dist) * r, cy + (dy / dist) * r};
  }
  if (shape == NodeShape::diamond) {
    const float rdx = target.x - cx;
    const float rdy = target.y - cy;
    const float denom = std::abs(rdx) / hw + std::abs(rdy) / hh;
    const float t = (denom > 1e-5F) ? (1.0F / denom) : 0.0F;
    return Pt{cx + rdx * t, cy + rdy * t};
  }
  float t = 1e9F;
  if (dx > 1e-5F) {
    t = std::min(t, (box.x + box.w - ox) / dx);
  } else if (dx < -1e-5F) {
    t = std::min(t, (box.x - ox) / dx);
  }
  if (dy > 1e-5F) {
    t = std::min(t, (box.y + box.h - oy) / dy);
  } else if (dy < -1e-5F) {
    t = std::min(t, (box.y - oy) / dy);
  }
  if (t > 1e8F) {
    return Pt{ox, oy};
  }
  return Pt{ox + dx * t, oy + dy * t};
}

void emit_node_shape(DiagramScene& scene, Rect r, NodeShape shape, const DiagramPalette& pal, bool is_state_diagram) {
  const float cx = r.center_x();
  const float cy = r.center_y();

  switch (shape) {
    case NodeShape::start_dot:
      emit_circle(scene, cx, cy, r.w * 0.5F, pal.accent_border);
      break;
    case NodeShape::end_bullseye:
      emit_circle(scene, cx, cy, r.w * 0.5F, pal.canvas_bg, pal.accent_border, 1.5F);
      emit_circle(scene, cx, cy, r.w * 0.27F, pal.accent_border);
      break;
    case NodeShape::rect:
      emit_rect(scene, r, 7.0F, pal.node_fill, pal.node_border, 1.15F);
      break;
    case NodeShape::rounded:
      emit_rect(scene, r, is_state_diagram ? 10.0F : 9.0F, pal.node_fill, pal.node_border, 1.15F);
      break;
    case NodeShape::stadium:
      emit_rect(scene, r, r.h * 0.5F, pal.accent_fill, pal.accent_border, 1.15F);
      break;
    case NodeShape::subroutine:
      emit_rect(scene, r, 7.0F, pal.node_fill, pal.node_border, 1.15F);
      emit_line(scene, r.x + 8.5F, r.y + 1.0F, r.x + 8.5F, r.y + r.h - 1.0F, 1.1F, pal.node_border);
      emit_line(scene, r.x + r.w - 8.5F, r.y + 1.0F, r.x + r.w - 8.5F, r.y + r.h - 1.0F, 1.1F, pal.node_border);
      break;
    case NodeShape::diamond: {
      const Pt top{cx, r.y};
      const Pt right{r.x + r.w, cy};
      const Pt bottom{cx, r.y + r.h};
      const Pt left{r.x, cy};
      emit_triangle(scene, top.x, top.y, right.x, right.y, left.x, left.y, pal.decision_fill);
      emit_triangle(scene, bottom.x, bottom.y, left.x, left.y, right.x, right.y, pal.decision_fill);
      // Seal shared midline against SDF 50%/50% anti-aliasing seam (opaque fill renders seamlessly).
      emit_line(scene, left.x + 2.5F, cy, right.x - 2.5F, cy, 2.0F, pal.decision_fill);
      emit_line(scene, top.x, top.y, right.x, right.y, 1.15F, pal.decision_border);
      emit_line(scene, right.x, right.y, bottom.x, bottom.y, 1.15F, pal.decision_border);
      emit_line(scene, bottom.x, bottom.y, left.x, left.y, 1.15F, pal.decision_border);
      emit_line(scene, left.x, left.y, top.x, top.y, 1.15F, pal.decision_border);
      break;
    }
    case NodeShape::hexagon: {
      const float bev = std::min(14.0F, r.w * 0.22F);
      const float x0 = r.x;
      const float x1 = r.x + bev;
      const float x2 = r.x + r.w - bev;
      const float x3 = r.x + r.w;
      const float y0 = r.y;
      const float y1 = r.y + r.h;
      emit_rect(scene, Rect{x1, y0, std::max(1.0F, x2 - x1), r.h}, 0.0F, pal.accent_fill);
      emit_triangle(scene, x0, cy, x1, y0, x1, y1, pal.accent_fill);
      emit_triangle(scene, x3, cy, x2, y1, x2, y0, pal.accent_fill);
      emit_line(scene, x1, y0 + 1.5F, x1, y1 - 1.5F, 2.0F, pal.accent_fill);
      emit_line(scene, x2, y0 + 1.5F, x2, y1 - 1.5F, 2.0F, pal.accent_fill);
      emit_line(scene, x1, y0, x2, y0, 1.3F, pal.accent_border);
      emit_line(scene, x2, y0, x3, cy, 1.3F, pal.accent_border);
      emit_line(scene, x3, cy, x2, y1, 1.3F, pal.accent_border);
      emit_line(scene, x2, y1, x1, y1, 1.3F, pal.accent_border);
      emit_line(scene, x1, y1, x0, cy, 1.3F, pal.accent_border);
      emit_line(scene, x0, cy, x1, y0, 1.3F, pal.accent_border);
      break;
    }
    case NodeShape::parallelogram: {
      const float sl = std::min(12.0F, r.w * 0.18F);
      const Pt tl{r.x + sl, r.y};
      const Pt tr{r.x + r.w, r.y};
      const Pt br{r.x + r.w - sl, r.y + r.h};
      const Pt bl{r.x, r.y + r.h};
      emit_triangle(scene, tl.x, tl.y, tr.x, tr.y, br.x, br.y, pal.node_fill);
      emit_triangle(scene, tl.x, tl.y, br.x, br.y, bl.x, bl.y, pal.node_fill);
      emit_line(scene, tl.x + 1.5F, tl.y + 1.5F, br.x - 1.5F, br.y - 1.5F, 2.0F, pal.node_fill);
      emit_line(scene, tl.x, tl.y, tr.x, tr.y, 1.25F, pal.node_border);
      emit_line(scene, tr.x, tr.y, br.x, br.y, 1.25F, pal.node_border);
      emit_line(scene, br.x, br.y, bl.x, bl.y, 1.25F, pal.node_border);
      emit_line(scene, bl.x, bl.y, tl.x, tl.y, 1.25F, pal.node_border);
      break;
    }
    case NodeShape::circle:
      emit_circle(scene, cx, cy, r.w * 0.5F, pal.accent_fill, pal.accent_border, 1.35F);
      break;
    case NodeShape::double_circle:
      emit_circle(scene, cx, cy, r.w * 0.5F, pal.accent_fill, pal.accent_border, 1.35F);
      emit_circle(scene, cx, cy, std::max(4.0F, r.w * 0.5F - 4.2F), Color{0, 0, 0, 0}, pal.accent_border, 1.2F);
      break;
    case NodeShape::cylinder: {
      const float ry = std::min(5.5F, r.h * 0.15F);
      emit_rect(scene,
                Rect{r.x, r.y + r.h - ry * 2.0F, r.w, ry * 2.0F},
                ry,
                pal.storage_fill,
                pal.storage_border,
                1.15F);
      emit_rect(scene,
                Rect{r.x + 0.6F, r.y + ry, std::max(1.0F, r.w - 1.2F), std::max(1.0F, r.h - ry * 2.0F + 0.6F)},
                0.0F,
                pal.storage_fill);
      emit_line(scene, r.x + 0.6F, r.y + ry, r.x + 0.6F, r.y + r.h - ry, 1.15F, pal.storage_border);
      emit_line(scene, r.x + r.w - 0.6F, r.y + ry, r.x + r.w - 0.6F, r.y + r.h - ry, 1.15F, pal.storage_border);
      const Color top_fill = lerp_color(pal.storage_fill, pal.storage_border, 0.10F);
      emit_rect(scene, Rect{r.x, r.y, r.w, ry * 2.0F}, ry, top_fill, pal.storage_border, 1.15F);
      break;
    }
  }
}

void emit_note_box(DiagramScene& scene, Rect r, const WrappedText& wt, const DiagramPalette& pal) {
  const float fold = 8.0F;
  emit_rect(scene, r, 4.0F, pal.note_fill, pal.note_border, 1.15F);
  const Color fold_col = lerp_color(pal.note_fill, pal.note_border, 0.28F);
  emit_triangle(scene,
                r.x + r.w - fold,
                r.y + 1.0F,
                r.x + r.w - 1.0F,
                r.y + fold,
                r.x + r.w - fold,
                r.y + fold,
                fold_col);
  emit_left_lines(scene, wt, r.x + 10.0F, r.y + (r.h - wt.height) * 0.5F, type::meta, FontStyle::regular, pal.text);
}

void emit_actor_icon(DiagramScene& scene, float cx, float top_y, Color stroke, Color head_fill) {
  const float head_r = 6.5F;
  const float head_cy = top_y + head_r + 1.0F;
  const float neck_y = head_cy + head_r;
  const float torso_bot = neck_y + 11.5F;
  const float arm_y = neck_y + 4.5F;
  emit_circle(scene, cx, head_cy, head_r, head_fill, stroke, 1.5F);
  emit_line(scene, cx, neck_y, cx, torso_bot, 1.5F, stroke);
  emit_line(scene, cx - 9.0F, arm_y, cx + 9.0F, arm_y, 1.5F, stroke);
  emit_line(scene, cx, torso_bot, cx - 7.5F, torso_bot + 9.5F, 1.5F, stroke);
  emit_line(scene, cx, torso_bot, cx + 7.5F, torso_bot + 9.5F, 1.5F, stroke);
}

}  // namespace orangutan::vkui::mermaid::detail
