#include "doc/mermaid_layout.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <numeric>
#include <queue>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "text/text_shaping.hpp"

namespace orangutan::vkui::mermaid {
namespace {

constexpr float kDiagramPad = 14.0F;
constexpr float kMaxNodeTextW = 168.0F;
constexpr float kMaxEdgeLabelW = 136.0F;
constexpr float kMaxSeqLabelW = 196.0F;
constexpr float kMaxNoteTextW = 176.0F;

// ---------------------------------------------------------------------------
// Pure primitive emitters (all store exact positive AABB in `rect`)
// ---------------------------------------------------------------------------

void emit_rect(DiagramScene& scene,
               Rect r,
               float radius,
               Color fill,
               Color border = Color{0, 0, 0, 0},
               float border_w = 0.0F) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  scene.primitives.push_back(DiagramPrimitive{
      .kind = DiagramPrimitive::Kind::rect,
      .rect = r,
      .radius = radius,
      .fill = fill,
      .border = border,
      .border_w = border_w,
  });
}

void emit_circle(DiagramScene& scene,
                 float cx,
                 float cy,
                 float r,
                 Color fill,
                 Color border = Color{0, 0, 0, 0},
                 float border_w = 0.0F) {
  if (r <= 0.0F) {
    return;
  }
  scene.primitives.push_back(DiagramPrimitive{
      .kind = DiagramPrimitive::Kind::circle,
      .rect = Rect{cx - r, cy - r, r * 2.0F, r * 2.0F},
      .radius = r,
      .fill = fill,
      .border = border,
      .border_w = border_w,
  });
}

void emit_line(DiagramScene& scene, float x0, float y0, float x1, float y1, float thickness, Color color) {
  const float pad = thickness + 1.0F;
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  scene.primitives.push_back(DiagramPrimitive{
      .kind = DiagramPrimitive::Kind::line,
      .rect = Rect{min_x, min_y, std::max(1.0F, max_x - min_x), std::max(1.0F, max_y - min_y)},
      .aux = {x0 - min_x, y0 - min_y, x1 - min_x, y1 - min_y, 0.0F, 0.0F},
      .fill = color,
      .border_w = thickness,
  });
}

void emit_dashed_line(DiagramScene& scene,
                      float x0,
                      float y0,
                      float x1,
                      float y1,
                      float thickness,
                      Color color,
                      float dash_len = 5.0F,
                      float gap_len = 4.0F) {
  const float pad = thickness + 1.0F;
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  scene.primitives.push_back(DiagramPrimitive{
      .kind = DiagramPrimitive::Kind::dashed_line,
      .rect = Rect{min_x, min_y, std::max(1.0F, max_x - min_x), std::max(1.0F, max_y - min_y)},
      .aux = {x0 - min_x, y0 - min_y, x1 - min_x, y1 - min_y, dash_len, gap_len},
      .fill = color,
      .border_w = thickness,
  });
}

void emit_triangle(DiagramScene& scene,
                   float x0,
                   float y0,
                   float x1,
                   float y1,
                   float x2,
                   float y2,
                   Color fill,
                   float round_r = 0.0F) {
  const float pad = round_r + 1.5F;
  const float min_x = std::min({x0, x1, x2}) - pad;
  const float min_y = std::min({y0, y1, y2}) - pad;
  const float max_x = std::max({x0, x1, x2}) + pad;
  const float max_y = std::max({y0, y1, y2}) + pad;
  scene.primitives.push_back(DiagramPrimitive{
      .kind = DiagramPrimitive::Kind::triangle,
      .rect = Rect{min_x, min_y, std::max(1.0F, max_x - min_x), std::max(1.0F, max_y - min_y)},
      .aux = {x0 - min_x, y0 - min_y, x1 - min_x, y1 - min_y, x2 - min_x, y2 - min_y},
      .radius = round_r,
      .fill = fill,
  });
}

// ---------------------------------------------------------------------------
// Text wrapping & label emission helpers
// ---------------------------------------------------------------------------

struct WrappedText {
  std::vector<std::string> lines{};
  float width{0.0F};
  float height{0.0F};
  float line_height{16.0F};
};

[[nodiscard]] WrappedText wrap_text(std::string_view text,
                                    float pt,
                                    FontStyle font,
                                    float max_w,
                                    TextMeasurer& measurer) {
  const FontMetrics fm = measurer.metrics(pt, font);
  const float lh = std::max(fm.line_height, pt * 1.38F);
  WrappedText out{.line_height = lh};
  if (text.empty()) {
    return out;
  }

  auto push_wrapped_paragraph = [&](std::string_view para) {
    if (para.empty()) {
      out.lines.emplace_back();
      return;
    }
    if (measurer.advance(para, pt, font) <= max_w) {
      out.lines.emplace_back(para);
      return;
    }

    // Break into UTF-8 tokens (ASCII words + spaces + individual CJK characters).
    std::vector<std::string_view> tokens;
    std::size_t pos = 0U;
    while (pos < para.size()) {
      char32_t cp = 0;
      const std::size_t len = decode_utf8_codepoint(para, pos, cp);
      if (len == 0U) {
        break;
      }
      if (cp == U' ' || cp == U'\t') {
        tokens.push_back(para.substr(pos, len));
        pos += len;
      } else if (is_cjk_or_wide(cp)) {
        tokens.push_back(para.substr(pos, len));
        pos += len;
      } else {
        const std::size_t start = pos;
        pos += len;
        while (pos < para.size()) {
          char32_t ncp = 0;
          const std::size_t nlen = decode_utf8_codepoint(para, pos, ncp);
          if (nlen == 0U || ncp == U' ' || ncp == U'\t' || is_cjk_or_wide(ncp)) {
            break;
          }
          pos += nlen;
        }
        tokens.push_back(para.substr(start, pos - start));
      }
    }

    std::string cur;
    for (const std::string_view tok : tokens) {
      if (cur.empty()) {
        if (tok == " " || tok == "\t") {
          continue;
        }
        cur.assign(tok);
        continue;
      }
      std::string cand = cur;
      cand.append(tok);
      if (measurer.advance(cand, pt, font) <= max_w) {
        cur = std::move(cand);
      } else {
        while (!cur.empty() && cur.back() == ' ') {
          cur.pop_back();
        }
        if (!cur.empty()) {
          out.lines.push_back(std::move(cur));
        }
        cur.clear();
        if (tok != " " && tok != "\t") {
          cur.assign(tok);
        }
      }
    }
    while (!cur.empty() && cur.back() == ' ') {
      cur.pop_back();
    }
    if (!cur.empty()) {
      out.lines.push_back(std::move(cur));
    }
  };

  std::size_t pos = 0U;
  while (pos <= text.size()) {
    const std::size_t nl = text.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
    push_wrapped_paragraph(text.substr(pos, end - pos));
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }

  for (const auto& line : out.lines) {
    out.width = std::max(out.width, measurer.advance(line, pt, font));
  }
  out.height = static_cast<float>(out.lines.size()) * lh;
  return out;
}

void emit_centered_lines(DiagramScene& scene,
                         const WrappedText& wt,
                         float cx,
                         float top_y,
                         float pt,
                         FontStyle font,
                         Color color,
                         TextMeasurer& measurer) {
  const FontMetrics fm = measurer.metrics(pt, font);
  float ly = top_y;
  for (const auto& line : wt.lines) {
    if (!line.empty()) {
      const float lw = measurer.advance(line, pt, font);
      scene.labels.push_back(DiagramLabel{
          .box = Rect{cx - lw * 0.5F, ly, lw, wt.line_height},
          .baseline = ly + fm.baseline_offset_for_center(wt.line_height),
          .pt = pt,
          .font = font,
          .color = color,
          .text = line,
      });
    }
    ly += wt.line_height;
  }
}

void emit_left_lines(DiagramScene& scene,
                     const WrappedText& wt,
                     float left_x,
                     float top_y,
                     float pt,
                     FontStyle font,
                     Color color,
                     TextMeasurer& measurer) {
  const FontMetrics fm = measurer.metrics(pt, font);
  float ly = top_y;
  for (const auto& line : wt.lines) {
    if (!line.empty()) {
      const float lw = measurer.advance(line, pt, font);
      scene.labels.push_back(DiagramLabel{
          .box = Rect{left_x, ly, lw, wt.line_height},
          .baseline = ly + fm.baseline_offset_for_center(wt.line_height),
          .pt = pt,
          .font = font,
          .color = color,
          .text = line,
      });
    }
    ly += wt.line_height;
  }
}

// ---------------------------------------------------------------------------
// Arrowhead & vector geometry helpers
// ---------------------------------------------------------------------------

struct Pt {
  float x{0.0F};
  float y{0.0F};
};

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

/// Emit a multi-point curve or rounded-corner path with continuous arc-length dashing and crisp arrowhead trimming.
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

  // Straight 2-point dashed edge uses the SDF dashed_line shader directly; multi-segment curves use arc-length dashing.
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
    // Use native dashed_line on long straight runs so straight rails stay pixel-crisp and emit dashed_line primitives.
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

[[nodiscard]] std::vector<Pt> sample_cubic_bezier(Pt p0, Pt c1, Pt c2, Pt p3, int steps = 14) {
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

/// Convert an orthogonal or polyline corner list into a smooth path with rounded quadratic/circular corner fillets.
[[nodiscard]] std::vector<Pt> sample_rounded_polyline(const std::vector<Pt>& corners, float max_r = 12.0F) {
  if (corners.size() <= 2U) {
    return corners;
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

enum class PortFace : std::uint8_t { right = 0, left, bottom, top };

/// Exact shape-aware boundary port point along a cardinal face with perpendicular spread offset.
[[nodiscard]] Pt shape_port_point(Rect box, NodeShape shape, PortFace face, float offset) noexcept {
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

/// Exact intersection of the ray from `origin` (inside `box`) toward `target` with the shape's outer border.
[[nodiscard]] Pt clip_ray_to_shape(Rect box, NodeShape shape, Pt origin, Pt target) noexcept {
  const float cx = box.center_x();
  const float cy = box.center_y();
  const float hw = std::max(1.0F, box.w * 0.5F);
  const float hh = std::max(1.0F, box.h * 0.5F);

  // Clamp shifted parallel-track origin comfortably inside the shape interior.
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
    // Ray-circle intersection from (ox - cx, oy - cy) along (dx, dy).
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
  // Exact AABB slab exit from interior point (ox, oy) along (dx, dy).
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

void emit_node_shape(DiagramScene& scene,
                     Rect r,
                     NodeShape shape,
                     const DiagramPalette& pal,
                     bool is_state_diagram) {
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
      // Seal shared midline against SDF 50%/50% anti-aliasing seam (opaque fill => 100% seamless).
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
      // 1. Bottom rounded cap with crisp architectural border
      emit_rect(scene, Rect{r.x, r.y + r.h - ry * 2.0F, r.w, ry * 2.0F}, ry, pal.storage_fill, pal.storage_border, 1.15F);
      // 2. Solid body covering top arc of bottom cap cleanly
      emit_rect(scene, Rect{r.x + 0.6F, r.y + ry, std::max(1.0F, r.w - 1.2F), std::max(1.0F, r.h - ry * 2.0F + 0.6F)},
                0.0F,
                pal.storage_fill);
      // 3. Left & right vertical walls
      emit_line(scene, r.x + 0.6F, r.y + ry, r.x + 0.6F, r.y + r.h - ry, 1.15F, pal.storage_border);
      emit_line(scene, r.x + r.w - 0.6F, r.y + ry, r.x + r.w - 0.6F, r.y + r.h - ry, 1.15F, pal.storage_border);
      // 4. Top cap gently tinted for clean drum depth
      const Color top_fill = lerp_color(pal.storage_fill, pal.storage_border, 0.10F);
      emit_rect(scene, Rect{r.x, r.y, r.w, ry * 2.0F}, ry, top_fill, pal.storage_border, 1.15F);
      break;
    }
  }
}

void emit_note_box(DiagramScene& scene,
                   Rect r,
                   const WrappedText& wt,
                   const DiagramPalette& pal,
                   TextMeasurer& measurer) {
  const float fold = 8.0F;
  emit_rect(scene, r, 4.0F, pal.note_fill, pal.note_border, 1.15F);
  // Subtle folded top-right dog-ear highlight
  const Color fold_col = lerp_color(pal.note_fill, pal.note_border, 0.28F);
  emit_triangle(scene,
                r.x + r.w - fold,
                r.y + 1.0F,
                r.x + r.w - 1.0F,
                r.y + fold,
                r.x + r.w - fold,
                r.y + fold,
                fold_col);
  emit_left_lines(scene, wt, r.x + 10.0F, r.y + (r.h - wt.height) * 0.5F, type::meta, FontStyle::regular, pal.text, measurer);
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

void translate_scene(DiagramScene& scene, float dx, float dy) noexcept {
  for (auto& p : scene.primitives) {
    p.rect = p.rect.translated(dx, dy);
  }
  for (auto& l : scene.labels) {
    l.box = l.box.translated(dx, dy);
    l.baseline += dy;
  }
  for (auto& nb : scene.node_boxes) {
    nb.rect = nb.rect.translated(dx, dy);
  }
  for (auto& cb : scene.container_boxes) {
    cb.rect = cb.rect.translated(dx, dy);
  }
}

void scale_scene(DiagramScene& scene, float s) noexcept {
  auto scale_rect = [s](Rect& r) noexcept {
    r.x *= s;
    r.y *= s;
    r.w *= s;
    r.h *= s;
  };
  for (auto& p : scene.primitives) {
    scale_rect(p.rect);
    p.radius *= s;
    p.border_w = std::max(0.85F, p.border_w * s);
    if (p.kind == DiagramPrimitive::Kind::line || p.kind == DiagramPrimitive::Kind::dashed_line ||
        p.kind == DiagramPrimitive::Kind::triangle) {
      for (float& v : p.aux) {
        v *= s;
      }
    }
  }
  for (auto& l : scene.labels) {
    scale_rect(l.box);
    l.baseline *= s;
    l.pt *= s;
  }
  for (auto& nb : scene.node_boxes) {
    scale_rect(nb.rect);
  }
  for (auto& cb : scene.container_boxes) {
    scale_rect(cb.rect);
  }
  scene.width *= s;
  scene.height *= s;
}

// ---------------------------------------------------------------------------
// Sugiyama Layered Graph Layout (Flowchart + State Diagram)
// ---------------------------------------------------------------------------

[[nodiscard]] DiagramScene layout_flowchart(const FlowchartDiagram& fc,
                                            const DiagramPalette& pal,
                                            TextMeasurer& measurer) {
  DiagramScene scene{};
  if (fc.nodes.empty()) {
    return scene;
  }

  const bool is_state = (fc.kind == DiagramKind::state);
  const bool horizontal = (fc.direction == FlowDirection::lr || fc.direction == FlowDirection::rl);
  const bool reversed_axis = (fc.direction == FlowDirection::bt || fc.direction == FlowDirection::rl);

  // Map node & subgraph IDs to dense indices.
  std::unordered_map<std::string, std::size_t> node_id_to_idx;
  node_id_to_idx.reserve(fc.nodes.size());
  for (std::size_t i = 0U; i < fc.nodes.size(); ++i) {
    node_id_to_idx.emplace(fc.nodes[i].id, i);
  }

  std::unordered_map<std::string, std::size_t> sg_id_to_idx;
  sg_id_to_idx.reserve(fc.subgraphs.size());
  for (std::size_t i = 0U; i < fc.subgraphs.size(); ++i) {
    sg_id_to_idx.emplace(fc.subgraphs[i].id, i);
  }

  // Collect all descendant leaf nodes for each subgraph (for subgraph-targeted edges & container bounds).
  auto belongs_to_sg = [&](std::size_t node_idx, const std::string& target_sg) -> bool {
    std::string cur = fc.nodes[node_idx].subgraph_id;
    int guard = 0;
    while (!cur.empty() && guard++ < 16) {
      if (cur == target_sg) {
        return true;
      }
      const auto it = sg_id_to_idx.find(cur);
      if (it == sg_id_to_idx.end()) {
        break;
      }
      cur = fc.subgraphs[it->second].parent_id;
    }
    return false;
  };

  std::vector<std::vector<std::size_t>> sg_members(fc.subgraphs.size());
  for (std::size_t s = 0U; s < fc.subgraphs.size(); ++s) {
    for (std::size_t i = 0U; i < fc.nodes.size(); ++i) {
      if (belongs_to_sg(i, fc.subgraphs[s].id)) {
        sg_members[s].push_back(i);
      }
    }
  }

  auto pick_sg_anchor = [&](std::size_t sg_idx, bool prefer_entry) -> std::optional<std::size_t> {
    const auto& members = sg_members[sg_idx];
    if (members.empty()) {
      return std::nullopt;
    }
    if (prefer_entry) {
      for (const std::size_t m : members) {
        if (fc.nodes[m].shape == NodeShape::start_dot) {
          return m;
        }
      }
      return members.front();
    }
    for (const std::size_t m : members) {
      if (fc.nodes[m].shape == NodeShape::end_bullseye) {
        return m;
      }
    }
    return members.back();
  };

  // Build layout node table (real nodes first, dummy nodes appended later).
  struct LayoutNode {
    bool is_dummy{false};
    std::size_t orig_idx{0U};
    std::string id{};
    std::string subgraph_id{};
    NodeShape shape{NodeShape::rect};
    WrappedText label_wt{};
    std::vector<WrappedText> desc_wts{};
    float w{0.0F};
    float h{0.0F};
    int layer{0};
    int order{0};
    float primary{0.0F};
    float secondary{0.0F};
    Rect rect{};
  };

  std::vector<LayoutNode> lnodes;
  lnodes.reserve(fc.nodes.size() * 2U);

  for (std::size_t i = 0U; i < fc.nodes.size(); ++i) {
    const FlowNode& fn = fc.nodes[i];
    LayoutNode ln{
        .is_dummy = false,
        .orig_idx = i,
        .id = fn.id,
        .subgraph_id = fn.subgraph_id,
        .shape = fn.shape,
    };
    const float label_pt = type::label;
    const FontStyle label_font = (fn.shape == NodeShape::diamond || is_state) ? FontStyle::semibold : FontStyle::medium;
    ln.label_wt = wrap_text(fn.label, label_pt, label_font, kMaxNodeTextW, measurer);
    float desc_w = 0.0F;
    float desc_h = 0.0F;
    for (const auto& d : fn.descriptions) {
      WrappedText dwt = wrap_text(d, type::meta, FontStyle::regular, kMaxNodeTextW, measurer);
      desc_w = std::max(desc_w, dwt.width);
      desc_h += dwt.height + 2.0F;
      ln.desc_wts.push_back(std::move(dwt));
    }

    const float tw = std::max(ln.label_wt.width, desc_w);
    const float th = ln.label_wt.height + (ln.desc_wts.empty() ? 0.0F : (10.0F + desc_h));

    switch (fn.shape) {
      case NodeShape::start_dot:
        ln.w = 16.0F;
        ln.h = 16.0F;
        break;
      case NodeShape::end_bullseye:
        ln.w = 22.0F;
        ln.h = 22.0F;
        break;
      case NodeShape::diamond:
        ln.w = std::max(106.0F, tw + 58.0F);
        ln.h = std::max(54.0F, th + 38.0F);
        break;
      case NodeShape::circle: {
        const float d = std::max(52.0F, std::hypot(tw, th) + 22.0F);
        ln.w = d;
        ln.h = d;
        break;
      }
      case NodeShape::double_circle: {
        const float d = std::max(60.0F, std::hypot(tw, th) + 30.0F);
        ln.w = d;
        ln.h = d;
        break;
      }
      case NodeShape::stadium:
        ln.w = std::max(86.0F, tw + 36.0F);
        ln.h = std::max(36.0F, th + 18.0F);
        break;
      case NodeShape::subroutine:
        ln.w = std::max(96.0F, tw + 42.0F);
        ln.h = std::max(36.0F, th + 18.0F);
        break;
      case NodeShape::cylinder:
        ln.w = std::max(88.0F, tw + 30.0F);
        ln.h = std::max(50.0F, th + 30.0F);
        break;
      case NodeShape::hexagon:
        ln.w = std::max(94.0F, tw + 44.0F);
        ln.h = std::max(38.0F, th + 18.0F);
        break;
      case NodeShape::parallelogram:
        ln.w = std::max(94.0F, tw + 40.0F);
        ln.h = std::max(38.0F, th + 18.0F);
        break;
      case NodeShape::rect:
      case NodeShape::rounded:
        ln.w = std::max(78.0F, tw + 28.0F);
        ln.h = std::max(36.0F, th + 18.0F);
        break;
    }
    lnodes.push_back(std::move(ln));
  }

  // Resolve edges to dense indices (mapping subgraph endpoints cleanly onto anchor nodes).
  struct LayoutEdge {
    std::size_t orig_idx{0U};
    std::size_t src{0U};
    std::size_t dst{0U};
    std::optional<std::size_t> src_sg{};
    std::optional<std::size_t> dst_sg{};
    bool is_self_loop{false};
    bool reversed{false};
    WrappedText label_wt{};
    std::vector<std::size_t> chain{};  ///< Ordered from DAG source -> dummies -> DAG target.
  };

  std::vector<LayoutEdge> ledges;
  ledges.reserve(fc.edges.size());
  for (std::size_t ei = 0U; ei < fc.edges.size(); ++ei) {
    const FlowEdge& fe = fc.edges[ei];
    std::optional<std::size_t> s_node;
    std::optional<std::size_t> s_sg;
    if (const auto it = node_id_to_idx.find(fe.from); it != node_id_to_idx.end()) {
      s_node = it->second;
    } else if (const auto sit = sg_id_to_idx.find(fe.from); sit != sg_id_to_idx.end()) {
      s_sg = sit->second;
      s_node = pick_sg_anchor(sit->second, /*prefer_entry=*/false);
    }

    std::optional<std::size_t> d_node;
    std::optional<std::size_t> d_sg;
    if (const auto it = node_id_to_idx.find(fe.to); it != node_id_to_idx.end()) {
      d_node = it->second;
    } else if (const auto sit = sg_id_to_idx.find(fe.to); sit != sg_id_to_idx.end()) {
      d_sg = sit->second;
      d_node = pick_sg_anchor(sit->second, /*prefer_entry=*/true);
    }

    if (!s_node.has_value() || !d_node.has_value()) {
      continue;
    }
    LayoutEdge le{
        .orig_idx = ei,
        .src = *s_node,
        .dst = *d_node,
        .src_sg = s_sg,
        .dst_sg = d_sg,
        .is_self_loop = (*s_node == *d_node && !s_sg.has_value() && !d_sg.has_value()),
        .label_wt = wrap_text(fe.label, type::meta, FontStyle::medium, kMaxEdgeLabelW, measurer),
    };
    ledges.push_back(std::move(le));
  }

  const std::size_t real_count = lnodes.size();

  // Phase 1: DFS cycle breaking (starting from 0-in-degree roots first).
  std::vector<std::vector<std::size_t>> orig_out(real_count);
  std::vector<int> orig_indeg(real_count, 0);
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    if (ledges[ei].is_self_loop) {
      continue;
    }
    orig_out[ledges[ei].src].push_back(ei);
    ++orig_indeg[ledges[ei].dst];
  }

  std::vector<std::uint8_t> color(real_count, 0U);  // 0=unvisited, 1=visiting, 2=visited
  auto dfs_cycle = [&](auto&& self, std::size_t u) -> void {
    color[u] = 1U;
    for (const std::size_t ei : orig_out[u]) {
      const std::size_t v = ledges[ei].dst;
      if (color[v] == 1U) {
        ledges[ei].reversed = true;
      } else if (color[v] == 0U) {
        self(self, v);
      }
    }
    color[u] = 2U;
  };

  for (std::size_t i = 0U; i < real_count; ++i) {
    if (orig_indeg[i] == 0 && color[i] == 0U) {
      dfs_cycle(dfs_cycle, i);
    }
  }
  for (std::size_t i = 0U; i < real_count; ++i) {
    if (color[i] == 0U) {
      dfs_cycle(dfs_cycle, i);
    }
  }

  // Phase 2: Longest-path layer assignment on acyclic DAG (with Kahn's topological sort).
  std::vector<std::vector<std::size_t>> dag_out(real_count);
  std::vector<int> dag_indeg(real_count, 0);
  for (const auto& le : ledges) {
    if (le.is_self_loop) {
      continue;
    }
    const std::size_t u = le.reversed ? le.dst : le.src;
    const std::size_t v = le.reversed ? le.src : le.dst;
    if (u == v) {
      continue;
    }
    dag_out[u].push_back(v);
    ++dag_indeg[v];
  }

  std::queue<std::size_t> q;
  for (std::size_t i = 0U; i < real_count; ++i) {
    if (dag_indeg[i] == 0) {
      q.push(i);
    }
  }
  std::vector<std::size_t> topo;
  topo.reserve(real_count);
  while (!q.empty()) {
    const std::size_t u = q.front();
    q.pop();
    topo.push_back(u);
    for (const std::size_t v : dag_out[u]) {
      lnodes[v].layer = std::max(lnodes[v].layer, lnodes[u].layer + 1);
      if (--dag_indeg[v] == 0) {
        q.push(v);
      }
    }
  }
  // Source tightening: pull pure source nodes closer to their earliest child to keep trees compact.
  for (std::size_t i = 0U; i < real_count; ++i) {
    if (orig_indeg[i] == 0 && !dag_out[i].empty() && lnodes[i].shape != NodeShape::start_dot) {
      int min_child = std::numeric_limits<int>::max();
      for (const std::size_t v : dag_out[i]) {
        min_child = std::min(min_child, lnodes[v].layer);
      }
      if (min_child != std::numeric_limits<int>::max() && min_child > lnodes[i].layer + 1) {
        lnodes[i].layer = min_child - 1;
      }
    }
  }

  int max_layer = 0;
  for (std::size_t i = 0U; i < real_count; ++i) {
    max_layer = std::max(max_layer, lnodes[i].layer);
  }

  // Phase 3: Insert dummy routing waypoints for forward edges spanning > 1 layer.
  // Long back-edges (`le.reversed`) route cleanly along a dedicated outer bus so they never distort inner layer alignment.
  for (auto& le : ledges) {
    if (le.is_self_loop) {
      continue;
    }
    const std::size_t u = le.reversed ? le.dst : le.src;
    const std::size_t v = le.reversed ? le.src : le.dst;
    le.chain.push_back(u);
    if (!le.reversed && lnodes[v].layer > lnodes[u].layer + 1) {
      const std::string common_sg = (lnodes[u].subgraph_id == lnodes[v].subgraph_id) ? lnodes[u].subgraph_id : std::string{};
      for (int L = lnodes[u].layer + 1; L < lnodes[v].layer; ++L) {
        const std::size_t didx = lnodes.size();
        lnodes.push_back(LayoutNode{
            .is_dummy = true,
            .subgraph_id = common_sg,
            .w = 10.0F,
            .h = 10.0F,
            .layer = L,
        });
        le.chain.push_back(didx);
      }
    }
    le.chain.push_back(v);
  }

  // Build layer buckets and adjacency between consecutive layers for crossing minimization.
  const std::size_t layer_count = static_cast<std::size_t>(max_layer) + 1U;
  std::vector<std::vector<std::size_t>> layers(layer_count);
  for (std::size_t i = 0U; i < lnodes.size(); ++i) {
    layers[static_cast<std::size_t>(lnodes[i].layer)].push_back(i);
  }

  // Group initial order by subgraph so sibling subgraph members start adjacent.
  for (auto& bucket : layers) {
    std::ranges::stable_sort(bucket, [&](std::size_t a, std::size_t b) {
      return lnodes[a].subgraph_id < lnodes[b].subgraph_id;
    });
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      lnodes[bucket[k]].order = static_cast<int>(k);
    }
  }

  std::vector<std::vector<std::size_t>> up_adj(lnodes.size());
  std::vector<std::vector<std::size_t>> down_adj(lnodes.size());
  for (const auto& le : ledges) {
    for (std::size_t k = 0U; k + 1U < le.chain.size(); ++k) {
      const std::size_t a = le.chain[k];
      const std::size_t b = le.chain[k + 1U];
      if (lnodes[b].layer == lnodes[a].layer + 1) {
        down_adj[a].push_back(b);
        up_adj[b].push_back(a);
      }
    }
  }

  // Phase 4: Crossing minimization (6 barycenter sweeps + subgraph cohesion + adjacent swaps).
  auto refresh_orders = [&]() {
    for (const auto& bucket : layers) {
      for (std::size_t k = 0U; k < bucket.size(); ++k) {
        lnodes[bucket[k]].order = static_cast<int>(k);
      }
    }
  };

  auto sort_layer_by_neighbors = [&](std::size_t L, const std::vector<std::vector<std::size_t>>& adj) {
    auto& bucket = layers[L];
    if (bucket.size() <= 1U) {
      return;
    }
    std::vector<float> score(bucket.size(), 0.0F);
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      const std::size_t u = bucket[k];
      if (adj[u].empty()) {
        score[k] = static_cast<float>(k);
      } else {
        float sum = 0.0F;
        for (const std::size_t nb : adj[u]) {
          sum += static_cast<float>(lnodes[nb].order);
        }
        score[k] = sum / static_cast<float>(adj[u].size());
      }
    }
    // Keep same-subgraph nodes clustered together by blending toward subgraph mean barycenter.
    std::unordered_map<std::string, std::pair<float, int>> sg_avg;
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      const std::string& sg = lnodes[bucket[k]].subgraph_id;
      if (!sg.empty()) {
        sg_avg[sg].first += score[k];
        sg_avg[sg].second += 1;
      }
    }
    std::vector<std::pair<float, std::size_t>> keyed;
    keyed.reserve(bucket.size());
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      float s = score[k];
      const std::string& sg = lnodes[bucket[k]].subgraph_id;
      if (!sg.empty() && sg_avg[sg].second > 1) {
        const float mean = sg_avg[sg].first / static_cast<float>(sg_avg[sg].second);
        s = mean + (s - mean) * 0.15F;
      }
      keyed.emplace_back(s, bucket[k]);
    }
    std::ranges::stable_sort(keyed, [](const auto& a, const auto& b) { return a.first < b.first; });
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      bucket[k] = keyed[k].second;
      lnodes[bucket[k]].order = static_cast<int>(k);
    }
  };

  for (int sweep = 0; sweep < 3; ++sweep) {
    for (std::size_t L = 1U; L < layer_count; ++L) {
      sort_layer_by_neighbors(L, up_adj);
    }
    for (std::size_t L = layer_count; L-- > 1U;) {
      sort_layer_by_neighbors(L - 1U, down_adj);
    }
  }
  refresh_orders();

  // Phase 5: Coordinate assignment (primary axis = layers, secondary axis = siblings).
  auto node_prim = [&](std::size_t i) noexcept -> float { return horizontal ? lnodes[i].w : lnodes[i].h; };
  auto node_sec = [&](std::size_t i) noexcept -> float { return horizontal ? lnodes[i].h : lnodes[i].w; };

  std::vector<float> layer_thick(layer_count, 0.0F);
  for (std::size_t L = 0U; L < layer_count; ++L) {
    for (const std::size_t i : layers[L]) {
      layer_thick[L] = std::max(layer_thick[L], node_prim(i));
    }
    layer_thick[L] = std::max(layer_thick[L], 16.0F);
  }

  // Compute inter-layer gaps considering forward edge labels and subgraph entry/exit boundaries.
  std::vector<float> layer_gap(layer_count, horizontal ? 54.0F : 44.0F);
  for (const auto& le : ledges) {
    if (le.is_self_loop || le.reversed || le.label_wt.lines.empty() || le.chain.size() < 2U) {
      continue;
    }
    const std::size_t mid_seg = (le.chain.size() - 1U) / 2U;
    const std::size_t L = static_cast<std::size_t>(std::min(lnodes[le.chain[mid_seg]].layer, lnodes[le.chain[mid_seg + 1U]].layer));
    if (L + 1U < layer_count) {
      const float needed = horizontal ? (le.label_wt.width + 36.0F) : (le.label_wt.height + 32.0F);
      layer_gap[L] = std::max(layer_gap[L], needed);
    }
  }
  // Extra breathing room when a subgraph begins on layer L+1 or ends on layer L.
  std::vector<std::unordered_set<std::string>> layer_sgs(layer_count);
  for (std::size_t L = 0U; L < layer_count; ++L) {
    for (const std::size_t i : layers[L]) {
      if (!lnodes[i].subgraph_id.empty()) {
        layer_sgs[L].insert(lnodes[i].subgraph_id);
      }
    }
  }
  for (std::size_t L = 0U; L + 1U < layer_count; ++L) {
    bool boundary = false;
    for (const auto& sg : layer_sgs[L + 1U]) {
      if (!layer_sgs[L].contains(sg)) {
        boundary = true;
        break;
      }
    }
    if (!boundary) {
      for (const auto& sg : layer_sgs[L]) {
        if (!layer_sgs[L + 1U].contains(sg)) {
          boundary = true;
          break;
        }
      }
    }
    if (boundary) {
      layer_gap[L] += horizontal ? 24.0F : 30.0F;
    }
  }

  std::vector<float> layer_p(layer_count, 0.0F);
  float cur_p = 0.0F;
  for (std::size_t L = 0U; L < layer_count; ++L) {
    layer_p[L] = cur_p + layer_thick[L] * 0.5F;
    cur_p += layer_thick[L] + (L + 1U < layer_count ? layer_gap[L] : 0.0F);
  }
  const float total_p = cur_p;
  for (std::size_t L = 0U; L < layer_count; ++L) {
    const float p = reversed_axis ? (total_p - layer_p[L]) : layer_p[L];
    for (const std::size_t i : layers[L]) {
      lnodes[i].primary = p;
    }
  }

  // Secondary coordinate initial compact placement (centered per layer).
  auto sibling_gap = [&](std::size_t a, std::size_t b) -> float {
    float g = (lnodes[a].is_dummy || lnodes[b].is_dummy) ? 18.0F : (horizontal ? 22.0F : 28.0F);
    if (lnodes[a].subgraph_id != lnodes[b].subgraph_id) {
      g += 42.0F;  // Reserve clean corridor outside subgraph borders & title headers!
    }
    return g;
  };

  for (std::size_t L = 0U; L < layer_count; ++L) {
    const auto& bucket = layers[L];
    if (bucket.empty()) {
      continue;
    }
    float x = 0.0F;
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      const std::size_t i = bucket[k];
      if (k > 0U) {
        x += sibling_gap(bucket[k - 1U], i);
      }
      lnodes[i].secondary = x + node_sec(i) * 0.5F;
      x += node_sec(i);
    }
    const float mid = x * 0.5F;
    for (const std::size_t i : bucket) {
      lnodes[i].secondary -= mid;
    }
  }

  // Iterative neighbor alignment with strict non-overlapping constraint enforcement & exact barycenter centering.
  auto enforce_layer_separation = [&](std::size_t L) {
    const auto& bucket = layers[L];
    if (bucket.size() <= 1U) {
      return;
    }
    // Capture desired barycenter target before separation packing so packing never drifts downward.
    float target_sum = 0.0F;
    int target_cnt = 0;
    for (const std::size_t u : bucket) {
      if (!up_adj[u].empty() || !down_adj[u].empty()) {
        float nb_sum = 0.0F;
        int nb_cnt = 0;
        for (const std::size_t nb : up_adj[u]) {
          nb_sum += lnodes[nb].secondary;
          ++nb_cnt;
        }
        for (const std::size_t nb : down_adj[u]) {
          nb_sum += lnodes[nb].secondary;
          ++nb_cnt;
        }
        target_sum += nb_sum / static_cast<float>(nb_cnt);
        ++target_cnt;
      }
    }
    const float desired_center = (target_cnt > 0) ? (target_sum / static_cast<float>(target_cnt)) : 0.0F;

    // Forward push to guarantee minimum sibling gaps without overlap.
    for (std::size_t k = 1U; k < bucket.size(); ++k) {
      const std::size_t prev = bucket[k - 1U];
      const std::size_t cur = bucket[k];
      const float min_s = lnodes[prev].secondary + (node_sec(prev) + node_sec(cur)) * 0.5F + sibling_gap(prev, cur);
      if (lnodes[cur].secondary < min_s) {
        lnodes[cur].secondary = min_s;
      }
    }
    // Re-center the packed bucket's span midpoint directly onto the desired barycenter so branches stay symmetric.
    const float lo = lnodes[bucket.front()].secondary - node_sec(bucket.front()) * 0.5F;
    const float hi = lnodes[bucket.back()].secondary + node_sec(bucket.back()) * 0.5F;
    const float shift = desired_center - (lo + hi) * 0.5F;
    for (const std::size_t u : bucket) {
      lnodes[u].secondary += shift;
    }
  };

  for (int iter = 0; iter < 4; ++iter) {
    for (std::size_t L = 1U; L < layer_count; ++L) {
      for (const std::size_t u : layers[L]) {
        if (!up_adj[u].empty()) {
          float avg = 0.0F;
          for (const std::size_t nb : up_adj[u]) {
            avg += lnodes[nb].secondary;
          }
          lnodes[u].secondary = avg / static_cast<float>(up_adj[u].size());
        }
      }
      enforce_layer_separation(L);
    }
    for (std::size_t L = layer_count; L-- > 1U;) {
      for (const std::size_t u : layers[L - 1U]) {
        if (!down_adj[u].empty()) {
          float avg = 0.0F;
          for (const std::size_t nb : down_adj[u]) {
            avg += lnodes[nb].secondary;
          }
          lnodes[u].secondary = avg / static_cast<float>(down_adj[u].size());
        }
      }
      enforce_layer_separation(L - 1U);
    }
  }

  // Finalize node rectangles in (x, y) coordinates.
  for (auto& ln : lnodes) {
    const float cx = horizontal ? ln.primary : ln.secondary;
    const float cy = horizontal ? ln.secondary : ln.primary;
    ln.rect = Rect{cx - ln.w * 0.5F, cy - ln.h * 0.5F, ln.w, ln.h};
  }

  // Compute subgraph bounding boxes bottom-up (so outer subgraphs enclose nested subgraphs cleanly).
  std::vector<Rect> sg_rects(fc.subgraphs.size());
  std::vector<bool> sg_valid(fc.subgraphs.size(), false);
  // Process in reverse declaration order (nested subgraphs appear after parents).
  for (std::size_t s = fc.subgraphs.size(); s-- > 0U;) {
    float min_x = 1e9F;
    float min_y = 1e9F;
    float max_x = -1e9F;
    float max_y = -1e9F;
    bool any = false;
    for (const std::size_t mi : sg_members[s]) {
      const Rect& r = lnodes[mi].rect;
      min_x = std::min(min_x, r.x);
      min_y = std::min(min_y, r.y);
      max_x = std::max(max_x, r.x + r.w);
      max_y = std::max(max_y, r.y + r.h);
      any = true;
    }
    for (std::size_t child = 0U; child < fc.subgraphs.size(); ++child) {
      if (sg_valid[child] && fc.subgraphs[child].parent_id == fc.subgraphs[s].id) {
        const Rect& r = sg_rects[child];
        min_x = std::min(min_x, r.x);
        min_y = std::min(min_y, r.y);
        max_x = std::max(max_x, r.x + r.w);
        max_y = std::max(max_y, r.y + r.h);
        any = true;
      }
    }
    if (any) {
      const float pad_x = 16.0F;
      const float pad_top = fc.subgraphs[s].title.empty() ? 14.0F : 32.0F;
      const float pad_bot = is_state ? 26.0F : 16.0F;
      const float title_w =
          fc.subgraphs[s].title.empty() ? 0.0F : (measurer.advance(fc.subgraphs[s].title, type::meta, FontStyle::semibold) + 28.0F);
      const float cur_w = (max_x - min_x) + pad_x * 2.0F;
      const float final_w = std::max(cur_w, title_w);
      const float extra_x = (final_w - cur_w) * 0.5F;
      sg_rects[s] = Rect{min_x - pad_x - extra_x, min_y - pad_top, final_w, (max_y - min_y) + pad_top + pad_bot};
      sg_valid[s] = true;
    }
  }

  // -------------------------------------------------------------------------
  // Emit primitives in strict back-to-front visual z-order
  // -------------------------------------------------------------------------

  // 1. Subgraph / composite state frames (outer before inner).
  for (std::size_t s = 0U; s < fc.subgraphs.size(); ++s) {
    if (!sg_valid[s]) {
      continue;
    }
    const Rect& sr = sg_rects[s];
    emit_rect(scene, sr, is_state ? 12.0F : 10.0F, pal.subgraph_fill, pal.subgraph_border, 1.0F);
    if (!fc.subgraphs[s].title.empty()) {
      if (is_state) {
        emit_line(scene, sr.x + 1.0F, sr.y + 26.0F, sr.x + sr.w - 1.0F, sr.y + 26.0F, 1.0F, pal.subgraph_border);
      }
      const FontMetrics tm = measurer.metrics(type::meta, FontStyle::semibold);
      const float tw = measurer.advance(fc.subgraphs[s].title, type::meta, FontStyle::semibold);
      scene.labels.push_back(DiagramLabel{
          .box = Rect{sr.x + 12.0F, sr.y + 4.0F, tw, 20.0F},
          .baseline = sr.y + 4.0F + tm.baseline_offset_for_center(20.0F),
          .pt = type::meta,
          .font = FontStyle::semibold,
          .color = pal.muted,
          .text = fc.subgraphs[s].title,
      });
    }
    scene.container_boxes.push_back(DiagramContainerBox{.id = fc.subgraphs[s].id, .rect = sr});
  }

  // 2. Edges + arrowheads + de-collided edge labels (collected for pill emission after nodes or before labels).
  struct PendingEdgeLabel {
    Rect pill{};
    WrappedText wt{};
  };
  std::vector<PendingEdgeLabel> edge_labels;

  // Group parallel edges between the same unordered endpoint pair so bidirectional/parallel arrows separate cleanly.
  struct PairKey {
    std::size_t a;
    std::size_t b;
    bool operator==(const PairKey&) const noexcept = default;
  };
  struct PairHash {
    std::size_t operator()(PairKey k) const noexcept {
      return (k.a * 1315423911ULL) ^ (k.b + 0x9E3779B9ULL);
    }
  };
  std::unordered_map<PairKey, std::vector<std::size_t>, PairHash> pair_groups;
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    if (!ledges[ei].is_self_loop) {
      const std::size_t a = std::min(ledges[ei].src, ledges[ei].dst);
      const std::size_t b = std::max(ledges[ei].src, ledges[ei].dst);
      pair_groups[PairKey{a, b}].push_back(ei);
    }
  }

  // Spread forward fan-out / fan-in ports smoothly per node sorted by opposite endpoint so arrows never collide.
  std::vector<std::vector<std::size_t>> node_fwd_out(real_count);
  std::vector<std::vector<std::size_t>> node_fwd_in(real_count);
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    const LayoutEdge& le = ledges[ei];
    if (le.is_self_loop || le.reversed) {
      continue;
    }
    const auto& grp = pair_groups[PairKey{std::min(le.src, le.dst), std::max(le.src, le.dst)}];
    if (grp.size() > 1U) {
      continue;
    }
    if (le.src < real_count && !le.src_sg.has_value()) {
      node_fwd_out[le.src].push_back(ei);
    }
    if (le.dst < real_count && !le.dst_sg.has_value()) {
      node_fwd_in[le.dst].push_back(ei);
    }
  }
  auto edge_port_offset = [&](const std::vector<std::size_t>& list, std::size_t ei, float face_span, bool sort_by_dst) -> float {
    if (list.size() <= 1U) {
      return 0.0F;
    }
    std::vector<std::size_t> sorted = list;
    std::ranges::stable_sort(sorted, [&](std::size_t a, std::size_t b) {
      const Rect& ra = lnodes[sort_by_dst ? ledges[a].dst : ledges[a].src].rect;
      const Rect& rb = lnodes[sort_by_dst ? ledges[b].dst : ledges[b].src].rect;
      return horizontal ? (ra.center_y() < rb.center_y()) : (ra.center_x() < rb.center_x());
    });
    const auto it = std::ranges::find(sorted, ei);
    const std::size_t rank = (it != sorted.end()) ? static_cast<std::size_t>(it - sorted.begin()) : 0U;
    const float spacing = std::min(12.0F, (face_span * 0.48F) / static_cast<float>(sorted.size() - 1U));
    return (static_cast<float>(rank) - 0.5F * static_cast<float>(sorted.size() - 1U)) * spacing;
  };

  auto place_edge_label = [&](Pt mid, const WrappedText& wt, float parallel_offset, Pt seg_dir) {
    if (wt.lines.empty()) {
      return;
    }
    const float pw = wt.width + 12.0F;
    const float ph = wt.height + 5.0F;
    float pill_cx = mid.x;
    float pill_cy = mid.y;
    if (std::abs(parallel_offset) > 0.1F) {
      const float push = (parallel_offset > 0.0F ? 1.0F : -1.0F) * (ph * 0.48F + 2.0F);
      pill_cx += (-seg_dir.y) * push;
      pill_cy += (seg_dir.x) * push;
    }
    Rect pill{pill_cx - pw * 0.5F, pill_cy - ph * 0.5F, pw, ph};
    for (int attempt = 0; attempt < 6; ++attempt) {
      bool hit = false;
      for (const auto& prev : edge_labels) {
        if (pill.expanded(2.0F, 2.0F).intersects(prev.pill)) {
          pill.y += (attempt % 2 == 0) ? (ph + 4.0F) : -(ph + 4.0F) * static_cast<float>(attempt);
          hit = true;
          break;
        }
      }
      if (!hit) {
        break;
      }
    }
    edge_labels.push_back(PendingEdgeLabel{.pill = pill, .wt = wt});
  };

  int back_lane_idx = 0;
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    const LayoutEdge& le = ledges[ei];
    const FlowEdge& fe = fc.edges[le.orig_idx];
    const float stroke_w = (fe.style == EdgeStyle::thick) ? 1.85F : 1.25F;

    if (le.is_self_loop) {
      const Rect& nr = lnodes[le.src].rect;
      const float loop_out = 28.0F;
      std::vector<Pt> corners;
      if (horizontal) {
        const float x0 = nr.center_x() - 10.0F;
        const float x1 = nr.center_x() + 10.0F;
        const float y_base = nr.y + nr.h;
        corners = {Pt{x0, y_base}, Pt{x0, y_base + loop_out}, Pt{x1, y_base + loop_out}, Pt{x1, y_base}};
      } else {
        const float y0 = nr.center_y() - 10.0F;
        const float y1 = nr.center_y() + 10.0F;
        const float x_base = nr.x + nr.w;
        corners = {Pt{x_base, y0}, Pt{x_base + loop_out, y0}, Pt{x_base + loop_out, y1}, Pt{x_base, y1}};
      }
      const std::vector<Pt> smooth = sample_rounded_polyline(corners, 9.0F);
      emit_polyline_styled(scene, smooth, fe.style, pal.edge_stroke, 0.0F, fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);
      const Pt last_a = corners[corners.size() - 2U];
      const Pt last_b = corners.back();
      const float d = std::max(1e-4F, std::hypot(last_b.x - last_a.x, last_b.y - last_a.y));
      emit_arrowhead(scene, last_b, Pt{(last_b.x - last_a.x) / d, (last_b.y - last_a.y) / d}, fe.end_arrow, pal.edge_stroke, stroke_w);
      if (!le.label_wt.lines.empty()) {
        const Pt mid{(corners[1].x + corners[2].x) * 0.5F, (corners[1].y + corners[2].y) * 0.5F};
        const float pw = le.label_wt.width + 12.0F;
        const float ph = le.label_wt.height + 5.0F;
        const Rect pill = horizontal ? Rect{mid.x - pw * 0.5F, mid.y + 4.0F, pw, ph}
                                     : Rect{mid.x + 6.0F, mid.y - ph * 0.5F, pw, ph};
        edge_labels.push_back(PendingEdgeLabel{.pill = pill, .wt = le.label_wt});
      }
      continue;
    }

    // Build ordered polyline from original source -> target.
    std::vector<std::size_t> ordered_chain = le.chain;
    if (le.reversed) {
      std::ranges::reverse(ordered_chain);
    }
    if (ordered_chain.size() < 2U) {
      continue;
    }

    const auto& grp = pair_groups[PairKey{std::min(le.src, le.dst), std::max(le.src, le.dst)}];
    const Rect src_rect = (le.src_sg.has_value() && sg_valid[*le.src_sg]) ? sg_rects[*le.src_sg] : lnodes[ordered_chain.front()].rect;
    const NodeShape src_shape = le.src_sg.has_value() ? NodeShape::rect : lnodes[ordered_chain.front()].shape;
    const Rect dst_rect = (le.dst_sg.has_value() && sg_valid[*le.dst_sg]) ? sg_rects[*le.dst_sg] : lnodes[ordered_chain.back()].rect;
    const NodeShape dst_shape = le.dst_sg.has_value() ? NodeShape::rect : lnodes[ordered_chain.back()].shape;

    // 2A. Dedicated clean rounded-corner outer bus for cycle back-edges (never slices through subgraphs or nodes).
    if (le.reversed && grp.size() == 1U) {
      std::vector<Pt> corners;
      Pt label_mid{};
      if (horizontal) {
        const float span_x0 = std::min(src_rect.x, dst_rect.x) - 10.0F;
        const float span_x1 = std::max(src_rect.x + src_rect.w, dst_rect.x + dst_rect.w) + 10.0F;
        float top_bound = std::min(src_rect.y, dst_rect.y);
        for (std::size_t i = 0U; i < real_count; ++i) {
          const Rect& r = lnodes[i].rect;
          if (r.x + r.w >= span_x0 && r.x <= span_x1) {
            top_bound = std::min(top_bound, r.y);
          }
        }
        for (std::size_t s = 0U; s < fc.subgraphs.size(); ++s) {
          if (sg_valid[s] && sg_rects[s].x + sg_rects[s].w >= span_x0 && sg_rects[s].x <= span_x1) {
            top_bound = std::min(top_bound, sg_rects[s].y);
          }
        }
        const float lane_y = top_bound - 22.0F - static_cast<float>(back_lane_idx++) * 24.0F;
        // Shift horizontal back-edge vertical drops cleanly past any subgraph title sitting above the target port.
        auto clear_sg_title_offset = [&](Rect nr, NodeShape nsh) -> float {
          const float cx = nr.center_x();
          float off = 0.0F;
          for (std::size_t s = 0U; s < fc.subgraphs.size(); ++s) {
            if (!sg_valid[s] || fc.subgraphs[s].title.empty()) {
              continue;
            }
            const Rect& sr = sg_rects[s];
            if (sr.y < nr.y && sr.y + sr.h > nr.y) {
              const float tw = measurer.advance(fc.subgraphs[s].title, type::meta, FontStyle::semibold);
              const float tx0 = sr.x + 8.0F;
              const float tx1 = sr.x + 12.0F + tw + 8.0F;
              if (cx + off >= tx0 && cx + off <= tx1) {
                const float max_off = (nsh == NodeShape::stadium) ? std::max(0.0F, nr.w * 0.5F - nr.h * 0.5F)
                                                                  : std::max(0.0F, nr.w * 0.5F - 12.0F);
                const float needed = tx1 - cx;
                if (needed <= max_off) {
                  off = needed;
                } else {
                  off = max_off;
                }
              }
            }
          }
          return off;
        };
        const Pt p0 = shape_port_point(src_rect, src_shape, PortFace::top, clear_sg_title_offset(src_rect, src_shape));
        const Pt p3 = shape_port_point(dst_rect, dst_shape, PortFace::top, clear_sg_title_offset(dst_rect, dst_shape));
        corners = {p0, Pt{p0.x, lane_y}, Pt{p3.x, lane_y}, p3};
        label_mid = Pt{(p0.x + p3.x) * 0.5F, lane_y};
      } else {
        const float span_y0 = std::min(src_rect.y, dst_rect.y) - 10.0F;
        const float span_y1 = std::max(src_rect.y + src_rect.h, dst_rect.y + dst_rect.h) + 10.0F;
        float right_bound = std::max(src_rect.x + src_rect.w, dst_rect.x + dst_rect.w);
        for (std::size_t i = 0U; i < real_count; ++i) {
          const Rect& r = lnodes[i].rect;
          if (r.y + r.h >= span_y0 && r.y <= span_y1) {
            right_bound = std::max(right_bound, r.x + r.w);
          }
        }
        for (std::size_t s = 0U; s < fc.subgraphs.size(); ++s) {
          if (sg_valid[s] && sg_rects[s].y + sg_rects[s].h >= span_y0 && sg_rects[s].y <= span_y1) {
            right_bound = std::max(right_bound, sg_rects[s].x + sg_rects[s].w);
          }
        }
        const float lane_x = right_bound + 24.0F + static_cast<float>(back_lane_idx++) * 24.0F;
        const Pt p0 = shape_port_point(src_rect, src_shape, PortFace::right, 0.0F);
        const Pt p3 = shape_port_point(dst_rect, dst_shape, PortFace::right, 0.0F);
        corners = {p0, Pt{lane_x, p0.y}, Pt{lane_x, p3.y}, p3};
        label_mid = Pt{lane_x, (p0.y + p3.y) * 0.5F};
      }

      const std::vector<Pt> smooth = sample_rounded_polyline(corners, 12.0F);
      emit_polyline_styled(scene,
                           smooth,
                           fe.style,
                           pal.edge_stroke,
                           fe.start_arrow == ArrowHead::normal ? 5.5F : 0.0F,
                           fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);
      if (fe.start_arrow != ArrowHead::none) {
        const Pt dir = horizontal ? Pt{0.0F, 1.0F} : Pt{-1.0F, 0.0F};
        emit_arrowhead(scene, corners.front(), dir, fe.start_arrow, pal.edge_stroke, stroke_w);
      }
      if (fe.end_arrow != ArrowHead::none) {
        const Pt dir = horizontal ? Pt{0.0F, 1.0F} : Pt{-1.0F, 0.0F};
        emit_arrowhead(scene, corners.back(), dir, fe.end_arrow, pal.edge_stroke, stroke_w);
      }
      place_edge_label(label_mid, le.label_wt, 0.0F, Pt{1.0F, 0.0F});
      continue;
    }

    // 2B. Parallel / bidirectional pair (e.g. `Streaming <-> ToolWait`): crisp separated parallel tracks.
    if (grp.size() > 1U) {
      const auto it = std::ranges::find(grp, ei);
      const std::size_t rank = (it != grp.end()) ? static_cast<std::size_t>(it - grp.begin()) : 0U;
      float parallel_offset = (static_cast<float>(rank) - 0.5F * static_cast<float>(grp.size() - 1U)) * 15.0F;
      if (le.src > le.dst) {
        parallel_offset = -parallel_offset;
      }

      Pt p0{src_rect.center_x(), src_rect.center_y()};
      Pt p1{dst_rect.center_x(), dst_rect.center_y()};
      const float dx = p1.x - p0.x;
      const float dy = p1.y - p0.y;
      const float d = std::max(1e-4F, std::hypot(dx, dy));
      const float nx = -dy / d;
      const float ny = dx / d;
      p0.x += nx * parallel_offset;
      p0.y += ny * parallel_offset;
      p1.x += nx * parallel_offset;
      p1.y += ny * parallel_offset;
      p0 = clip_ray_to_shape(src_rect, src_shape, p0, p1);
      p1 = clip_ray_to_shape(dst_rect, dst_shape, p1, p0);

      emit_polyline_styled(scene,
                           {p0, p1},
                           fe.style,
                           pal.edge_stroke,
                           fe.start_arrow == ArrowHead::normal ? 5.5F : 0.0F,
                           fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);
      const float sd = std::max(1e-4F, std::hypot(p1.x - p0.x, p1.y - p0.y));
      const Pt udir{(p1.x - p0.x) / sd, (p1.y - p0.y) / sd};
      if (fe.start_arrow != ArrowHead::none) {
        emit_arrowhead(scene, p0, Pt{-udir.x, -udir.y}, fe.start_arrow, pal.edge_stroke, stroke_w);
      }
      if (fe.end_arrow != ArrowHead::none) {
        emit_arrowhead(scene, p1, udir, fe.end_arrow, pal.edge_stroke, stroke_w);
      }
      place_edge_label(Pt{(p0.x + p1.x) * 0.5F, (p0.y + p1.y) * 0.5F}, le.label_wt, parallel_offset, udir);
      continue;
    }

    // 2C. Standard forward edge: cardinal port spreading + silky Cubic Bezier S-curve (or smooth multi-hop curve).
    const PortFace out_face = horizontal ? (reversed_axis ? PortFace::left : PortFace::right)
                                         : (reversed_axis ? PortFace::top : PortFace::bottom);
    const PortFace in_face = horizontal ? (reversed_axis ? PortFace::right : PortFace::left)
                                        : (reversed_axis ? PortFace::bottom : PortFace::top);
    const float out_off = (!le.src_sg.has_value() && le.src < real_count)
                              ? edge_port_offset(node_fwd_out[le.src], ei, horizontal ? src_rect.h : src_rect.w, true)
                              : 0.0F;
    const float in_off = (!le.dst_sg.has_value() && le.dst < real_count)
                             ? edge_port_offset(node_fwd_in[le.dst], ei, horizontal ? dst_rect.h : dst_rect.w, false)
                             : 0.0F;

    const Pt p_start = shape_port_point(src_rect, src_shape, out_face, out_off);
    const Pt p_end = shape_port_point(dst_rect, dst_shape, in_face, in_off);
    const Pt axis_dir = horizontal ? Pt{reversed_axis ? -1.0F : 1.0F, 0.0F}
                                   : Pt{0.0F, reversed_axis ? -1.0F : 1.0F};

    std::vector<Pt> curve_pts;
    Pt label_mid{};
    if (ordered_chain.size() == 2U) {
      const float primary_span = horizontal ? std::abs(p_end.x - p_start.x) : std::abs(p_end.y - p_start.y);
      const float cross_span = horizontal ? std::abs(p_end.y - p_start.y) : std::abs(p_end.x - p_start.x);
      if (cross_span < 1.5F) {
        curve_pts = {p_start, p_end};
        label_mid = Pt{(p_start.x + p_end.x) * 0.5F, (p_start.y + p_end.y) * 0.5F};
      } else {
        const float ctrl = std::clamp(primary_span * 0.50F, 18.0F, 72.0F);
        const Pt c1{p_start.x + axis_dir.x * ctrl, p_start.y + axis_dir.y * ctrl};
        const Pt c2{p_end.x - axis_dir.x * ctrl, p_end.y - axis_dir.y * ctrl};
        curve_pts = sample_cubic_bezier(p_start, c1, c2, p_end, 14);
        label_mid = curve_pts[curve_pts.size() / 2U];
      }
    } else {
      // Multi-layer forward edge through dummy waypoints: smooth rounded polyline with orthogonal end ports.
      std::vector<Pt> raw;
      raw.reserve(ordered_chain.size() + 2U);
      raw.push_back(p_start);
      for (std::size_t k = 1U; k + 1U < ordered_chain.size(); ++k) {
        const Rect& dr = lnodes[ordered_chain[k]].rect;
        raw.push_back(Pt{dr.center_x(), dr.center_y()});
      }
      raw.push_back(p_end);
      curve_pts = sample_rounded_polyline(raw, 14.0F);
      label_mid = curve_pts[curve_pts.size() / 2U];
    }

    emit_polyline_styled(scene,
                         curve_pts,
                         fe.style,
                         pal.edge_stroke,
                         fe.start_arrow == ArrowHead::normal ? 5.5F : 0.0F,
                         fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);

    if (fe.start_arrow != ArrowHead::none && curve_pts.size() >= 2U) {
      const float dx = curve_pts[0].x - curve_pts[1].x;
      const float dy = curve_pts[0].y - curve_pts[1].y;
      const float d = std::max(1e-4F, std::hypot(dx, dy));
      emit_arrowhead(scene, curve_pts.front(), Pt{dx / d, dy / d}, fe.start_arrow, pal.edge_stroke, stroke_w);
    }
    if (fe.end_arrow != ArrowHead::none && curve_pts.size() >= 2U) {
      const Pt prev = curve_pts[curve_pts.size() - 2U];
      const Pt tip = curve_pts.back();
      const float dx = tip.x - prev.x;
      const float dy = tip.y - prev.y;
      const float d = std::max(1e-4F, std::hypot(dx, dy));
      emit_arrowhead(scene, tip, Pt{dx / d, dy / d}, fe.end_arrow, pal.edge_stroke, stroke_w);
    }
    place_edge_label(label_mid, le.label_wt, 0.0F, axis_dir);
  }

  // 3. Real nodes (drawn AFTER edges so opaque fills cleanly cover edge entry stubs).
  for (std::size_t i = 0U; i < real_count; ++i) {
    const LayoutNode& ln = lnodes[i];
    emit_node_shape(scene, ln.rect, ln.shape, pal, is_state);
    scene.node_boxes.push_back(DiagramNodeBox{.id = ln.id, .rect = ln.rect, .subgraph_id = ln.subgraph_id});

    if (ln.shape == NodeShape::start_dot || ln.shape == NodeShape::end_bullseye) {
      continue;
    }

    const FontStyle label_font = (ln.shape == NodeShape::diamond || is_state) ? FontStyle::semibold : FontStyle::medium;
    if (ln.desc_wts.empty()) {
      const float top_y = (ln.shape == NodeShape::cylinder)
                              ? (ln.rect.y + 12.0F + (ln.rect.h - 16.0F - ln.label_wt.height) * 0.5F)
                              : (ln.rect.y + (ln.rect.h - ln.label_wt.height) * 0.5F);
      emit_centered_lines(scene, ln.label_wt, ln.rect.center_x(), top_y, type::label, label_font, pal.text, measurer);
    } else {
      // State box with header title, hairline divider, and muted descriptions below.
      const float title_y = ln.rect.y + 8.0F;
      emit_centered_lines(scene, ln.label_wt, ln.rect.center_x(), title_y, type::label, label_font, pal.text, measurer);
      const float div_y = title_y + ln.label_wt.height + 5.0F;
      emit_line(scene, ln.rect.x + 1.0F, div_y, ln.rect.x + ln.rect.w - 1.0F, div_y, 1.0F, pal.node_border);
      float dy = div_y + 5.0F;
      for (const auto& dwt : ln.desc_wts) {
        emit_centered_lines(scene, dwt, ln.rect.center_x(), dy, type::meta, FontStyle::regular, pal.muted, measurer);
        dy += dwt.height + 2.0F;
      }
    }
  }

  // 4. Edge label knockout badges + text (borderless unless palette explicitly supplies a stroke).
  // Match the exact surface directly beneath each label (canvas or enclosing subgraph) so zero patch edges show.
  const Color sg_opaque = lerp_color(pal.canvas_bg, pal.subgraph_fill.with_alpha(1.0F), pal.subgraph_fill.a);
  for (const auto& el : edge_labels) {
    bool inside_sg = false;
    for (std::size_t s = 0U; s < fc.subgraphs.size(); ++s) {
      if (sg_valid[s] && sg_rects[s].contains(el.pill.center_x(), el.pill.center_y())) {
        inside_sg = true;
        break;
      }
    }
    const Color knockout_bg = (inside_sg && pal.edge_label_border.a <= 0.01F) ? sg_opaque : pal.edge_label_bg;
    emit_rect(scene,
              el.pill,
              4.0F,
              knockout_bg,
              pal.edge_label_border,
              pal.edge_label_border.a > 0.01F ? 1.0F : 0.0F);
    emit_centered_lines(scene,
                        el.wt,
                        el.pill.center_x(),
                        el.pill.y + (el.pill.h - el.wt.height) * 0.5F,
                        type::meta,
                        FontStyle::medium,
                        pal.muted,
                        measurer);
  }

  // 5. State / flow notes attached to target nodes.
  for (const auto& note : fc.notes) {
    const auto it = node_id_to_idx.find(note.target_id);
    if (it == node_id_to_idx.end()) {
      continue;
    }
    const Rect& tr = lnodes[it->second].rect;
    const WrappedText wt = wrap_text(note.text, type::meta, FontStyle::regular, kMaxNoteTextW, measurer);
    const float nw = std::max(84.0F, wt.width + 22.0F);
    const float nh = std::max(28.0F, wt.height + 14.0F);
    const float nx = note.on_left ? (tr.x - nw - 26.0F) : (tr.x + tr.w + 26.0F);
    const float ny = tr.center_y() - nh * 0.5F;
    const Rect nr{nx, ny, nw, nh};
    emit_dashed_line(scene,
                     note.on_left ? (nr.x + nr.w) : (tr.x + tr.w),
                     tr.center_y(),
                     note.on_left ? tr.x : nr.x,
                     nr.center_y(),
                     1.15F,
                     pal.note_border,
                     3.5F,
                     3.5F);
    emit_note_box(scene, nr, wt, pal, measurer);
  }

  // Normalize all geometry to positive coordinates with uniform padding.
  float min_x = 1e9F;
  float min_y = 1e9F;
  float max_x = -1e9F;
  float max_y = -1e9F;
  for (const auto& p : scene.primitives) {
    min_x = std::min(min_x, p.rect.x);
    min_y = std::min(min_y, p.rect.y);
    max_x = std::max(max_x, p.rect.x + p.rect.w);
    max_y = std::max(max_y, p.rect.y + p.rect.h);
  }
  for (const auto& l : scene.labels) {
    min_x = std::min(min_x, l.box.x);
    min_y = std::min(min_y, l.box.y);
    max_x = std::max(max_x, l.box.x + l.box.w);
    max_y = std::max(max_y, l.box.y + l.box.h);
  }
  if (min_x < max_x && min_y < max_y) {
    translate_scene(scene, kDiagramPad - min_x, kDiagramPad - min_y);
    scene.width = (max_x - min_x) + kDiagramPad * 2.0F;
    scene.height = (max_y - min_y) + kDiagramPad * 2.0F;
  }
  return scene;
}

// ---------------------------------------------------------------------------
// Sequence Diagram Layout
// ---------------------------------------------------------------------------

[[nodiscard]] std::string_view fragment_tag_name(SeqFragmentKind kind) noexcept {
  switch (kind) {
    case SeqFragmentKind::loop_box:
      return "loop";
    case SeqFragmentKind::alt_box:
      return "alt";
    case SeqFragmentKind::opt_box:
      return "opt";
    case SeqFragmentKind::par_box:
      return "par";
    case SeqFragmentKind::critical_box:
      return "critical";
    case SeqFragmentKind::break_box:
      return "break";
    case SeqFragmentKind::rect_box:
      return "rect";
  }
  return "group";
}

[[nodiscard]] DiagramScene layout_sequence(const SequenceDiagram& seq,
                                           const DiagramPalette& pal,
                                           TextMeasurer& measurer) {
  DiagramScene scene{};
  if (seq.participants.empty()) {
    return scene;
  }

  const std::size_t n_part = seq.participants.size();
  const std::size_t n_step = seq.steps.size();

  // 1. Measure participant header boxes / actor labels.
  std::vector<WrappedText> part_wt(n_part);
  std::vector<float> part_w(n_part, 92.0F);
  float max_header_h = 38.0F;
  for (std::size_t i = 0U; i < n_part; ++i) {
    part_wt[i] = wrap_text(seq.participants[i].label, type::label, FontStyle::semibold, 140.0F, measurer);
    if (seq.participants[i].is_actor) {
      part_w[i] = std::max(74.0F, part_wt[i].width + 18.0F);
      max_header_h = std::max(max_header_h, 38.0F + part_wt[i].height + 6.0F);
    } else {
      part_w[i] = std::max(92.0F, part_wt[i].width + 26.0F);
      max_header_h = std::max(max_header_h, std::max(36.0F, part_wt[i].height + 16.0F));
    }
  }

  // Pre-wrap all step labels / notes so horizontal spacing and row heights are exact.
  std::vector<WrappedText> step_wt(n_step);
  for (std::size_t s = 0U; s < n_step; ++s) {
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      const std::string text =
          (msg->number > 0U && !msg->label.empty())
              ? std::format("{}. {}", msg->number, msg->label)
              : (msg->number > 0U ? std::format("{}.", msg->number) : msg->label);
      step_wt[s] = wrap_text(text, type::meta, FontStyle::medium, kMaxSeqLabelW, measurer);
    } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
      step_wt[s] = wrap_text(note->text, type::meta, FontStyle::regular, kMaxNoteTextW, measurer);
    }
  }

  // 2. Compute adjacent lifeline spacing.
  std::vector<float> gap(n_part > 1U ? n_part - 1U : 0U, 0.0F);
  for (std::size_t i = 0U; i + 1U < n_part; ++i) {
    gap[i] = (part_w[i] + part_w[i + 1U]) * 0.5F + 30.0F;
  }
  for (std::size_t s = 0U; s < n_step; ++s) {
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      if (msg->from != msg->to) {
        const std::size_t lo = std::min(msg->from, msg->to);
        const std::size_t hi = std::max(msg->from, msg->to);
        if (hi == lo + 1U) {
          gap[lo] = std::max(gap[lo], step_wt[s].width + 38.0F);
        }
      } else if (msg->from + 1U < n_part) {
        gap[msg->from] = std::max(gap[msg->from], step_wt[s].width + 58.0F);
      }
    } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
      const float nw = std::max(84.0F, step_wt[s].width + 24.0F);
      if (note->placement == SeqNotePlacement::right_of && note->p0 + 1U < n_part) {
        gap[note->p0] = std::max(gap[note->p0], nw + 34.0F);
      } else if (note->placement == SeqNotePlacement::left_of && note->p0 > 0U) {
        gap[note->p0 - 1U] = std::max(gap[note->p0 - 1U], nw + 34.0F);
      }
    }
  }

  // Compute column center X coordinates.
  std::vector<float> col_x(n_part, 0.0F);
  col_x[0] = part_w[0] * 0.5F;
  for (std::size_t i = 1U; i < n_part; ++i) {
    col_x[i] = col_x[i - 1U] + gap[i - 1U];
  }

  // 3. Step vertically through messages, notes, and fragment headers/sections/footers.
  std::vector<float> step_top(n_step, 0.0F);
  std::vector<float> step_mid(n_step, 0.0F);
  std::vector<float> step_bot(n_step, 0.0F);

  std::unordered_map<std::size_t, float> frag_top_y;
  std::unordered_map<std::size_t, std::vector<float>> frag_sec_y;
  std::unordered_map<std::size_t, float> frag_bot_y;

  float cur_y = max_header_h + 18.0F;
  for (std::size_t s = 0U; s < n_step; ++s) {
    // Fragments opening at step `s`
    for (std::size_t fi = 0U; fi < seq.fragments.size(); ++fi) {
      if (seq.fragments[fi].start_step == s) {
        frag_top_y[fi] = cur_y;
        cur_y += 24.0F;
      }
    }
    // Fragment `else` / `and` / `option` dividers at step `s`
    for (std::size_t fi = 0U; fi < seq.fragments.size(); ++fi) {
      for (const auto& sec : seq.fragments[fi].sections) {
        if (sec.start_step == s) {
          frag_sec_y[fi].push_back(cur_y);
          cur_y += 22.0F;
        }
      }
    }

    step_top[s] = cur_y;
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      const float lh = std::max(14.0F, step_wt[s].height);
      if (msg->from == msg->to) {
        step_mid[s] = cur_y + 8.0F;
        cur_y += std::max(34.0F, lh + 18.0F);
      } else {
        step_mid[s] = cur_y + lh + 5.0F;
        cur_y = step_mid[s] + 12.0F;
      }
    } else {
      const float nh = std::max(26.0F, step_wt[s].height + 12.0F);
      step_mid[s] = cur_y + nh * 0.5F;
      cur_y += nh + 12.0F;
    }
    step_bot[s] = cur_y;

    // Fragments closing after step `s`
    for (std::size_t fi = 0U; fi < seq.fragments.size(); ++fi) {
      if (seq.fragments[fi].end_step == s + 1U) {
        cur_y += 8.0F;
        frag_bot_y[fi] = cur_y;
        cur_y += 10.0F;
      }
    }
  }
  // Handle empty fragments (`start_step == end_step == n_step`).
  for (std::size_t fi = 0U; fi < seq.fragments.size(); ++fi) {
    if (!frag_top_y.contains(fi)) {
      frag_top_y[fi] = cur_y;
      cur_y += 32.0F;
      frag_bot_y[fi] = cur_y;
      cur_y += 10.0F;
    } else if (!frag_bot_y.contains(fi)) {
      cur_y += 8.0F;
      frag_bot_y[fi] = cur_y;
      cur_y += 10.0F;
    }
  }

  const float lifeline_top = max_header_h;
  const float lifeline_bot = std::max(cur_y + 10.0F, lifeline_top + 40.0F);
  const bool draw_footer_boxes = (n_step >= 8U);

  // Helper: check if participant `p` has an active bar at step `s`, returning half-width offset.
  auto active_bar_offset = [&](std::size_t p, std::size_t s) -> float {
    float max_off = 0.0F;
    for (const auto& act : seq.activations) {
      if (act.participant == p && s >= act.start_step && s < act.end_step) {
        max_off = std::max(max_off, 5.5F + static_cast<float>(act.depth) * 3.5F);
      }
    }
    return max_off;
  };

  // -------------------------------------------------------------------------
  // Emit sequence primitives in strict back-to-front visual z-order
  // -------------------------------------------------------------------------

  // 1. Control fragments (`loop` / `alt` / `opt` / `par` / `rect`)
  for (std::size_t fi = 0U; fi < seq.fragments.size(); ++fi) {
    const SeqFragment& frag = seq.fragments[fi];
    std::size_t min_p = n_part;
    std::size_t max_p = 0U;
    for (std::size_t s = frag.start_step; s < std::min(frag.end_step, n_step); ++s) {
      if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
        min_p = std::min({min_p, msg->from, msg->to});
        max_p = std::max({max_p, msg->from, msg->to});
      } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
        min_p = std::min({min_p, note->p0, note->p1});
        max_p = std::max({max_p, note->p0, note->p1});
      }
    }
    if (min_p > max_p) {
      min_p = 0U;
      max_p = n_part - 1U;
    }
    const float inset = static_cast<float>(frag.depth) * 6.0F;
    const float fx0 = col_x[min_p] - part_w[min_p] * 0.5F - 14.0F + inset;
    const float fx1 = col_x[max_p] + part_w[max_p] * 0.5F + 14.0F - inset;
    const float fy0 = frag_top_y[fi];
    const float fy1 = frag_bot_y[fi];
    const Rect fr{fx0, fy0, std::max(120.0F, fx1 - fx0), std::max(28.0F, fy1 - fy0)};

    emit_rect(scene, fr, 6.0F, pal.fragment_fill, pal.fragment_border, 1.0F);
    scene.container_boxes.push_back(DiagramContainerBox{.id = std::format("frag_{}", fi), .rect = fr});

    // Top-left tag pill (`alt`, `loop`, `opt`, ...)
    const std::string_view tag = fragment_tag_name(frag.kind);
    const FontMetrics tm = measurer.metrics(type::meta, FontStyle::semibold);
    const float tag_w = measurer.advance(tag, type::meta, FontStyle::semibold) + 16.0F;
    const float tag_h = 20.0F;
    emit_rect(scene, Rect{fr.x + 1.0F, fr.y + 1.0F, tag_w, tag_h}, 5.0F, pal.fragment_tag_bg);
    scene.labels.push_back(DiagramLabel{
        .box = Rect{fr.x + 9.0F, fr.y + 1.0F, tag_w - 16.0F, tag_h},
        .baseline = fr.y + 1.0F + tm.baseline_offset_for_center(tag_h),
        .pt = type::meta,
        .font = FontStyle::semibold,
        .color = pal.fragment_tag_fg,
        .text = std::string{tag},
    });
    if (!frag.label.empty()) {
      const std::string cond = std::format("[{}]", frag.label);
      const float cw = measurer.advance(cond, type::meta, FontStyle::medium);
      scene.labels.push_back(DiagramLabel{
          .box = Rect{fr.x + tag_w + 8.0F, fr.y + 1.0F, cw, tag_h},
          .baseline = fr.y + 1.0F + tm.baseline_offset_for_center(tag_h),
          .pt = type::meta,
          .font = FontStyle::medium,
          .color = pal.muted,
          .text = cond,
      });
    }

    // `else` / `and` / `option` horizontal dashed dividers
    if (const auto sit = frag_sec_y.find(fi); sit != frag_sec_y.end()) {
      for (std::size_t si = 0U; si < sit->second.size() && si < frag.sections.size(); ++si) {
        const float sy = sit->second[si];
        emit_dashed_line(scene, fr.x + 1.0F, sy, fr.x + fr.w - 1.0F, sy, 1.15F, pal.fragment_border, 5.0F, 4.0F);
        if (!frag.sections[si].label.empty()) {
          const std::string slabel = std::format("[{}]", frag.sections[si].label);
          const float sw = measurer.advance(slabel, type::meta, FontStyle::medium);
          scene.labels.push_back(DiagramLabel{
              .box = Rect{fr.x + 10.0F, sy + 3.0F, sw, 18.0F},
              .baseline = sy + 3.0F + tm.baseline_offset_for_center(18.0F),
              .pt = type::meta,
              .font = FontStyle::medium,
              .color = pal.muted,
              .text = slabel,
          });
        }
      }
    }
  }

  // 2. Dashed participant lifelines
  for (std::size_t i = 0U; i < n_part; ++i) {
    emit_dashed_line(scene, col_x[i], lifeline_top, col_x[i], lifeline_bot, 1.25F, pal.node_border, 5.0F, 4.5F);
  }

  // 3. Activation bars aligned with message Y coordinates
  for (const auto& act : seq.activations) {
    if (act.participant >= n_part || n_step == 0U) {
      continue;
    }
    const std::size_t s0 = std::min(act.start_step, n_step - 1U);
    const std::size_t s1 = std::min(std::max(act.end_step, s0 + 1U) - 1U, n_step - 1U);
    const float y0 = step_mid[s0] - 2.0F;
    const float y1 = std::max(y0 + 18.0F, step_mid[s1] + 6.0F);
    const float bar_w = 10.0F;
    const float bx = col_x[act.participant] - bar_w * 0.5F + static_cast<float>(act.depth) * 3.5F;
    emit_rect(scene, Rect{bx, y0, bar_w, y1 - y0}, 2.5F, pal.accent_fill, pal.accent_border, 1.2F);
  }

  // 4. Participant headers (and bottom mirror boxes for tall diagrams)
  auto emit_participant_box = [&](std::size_t i, float top_y, bool record_box) {
    const Rect box{col_x[i] - part_w[i] * 0.5F, top_y, part_w[i], max_header_h};
    if (seq.participants[i].is_actor) {
      emit_actor_icon(scene, col_x[i], top_y + 2.0F, pal.accent_border, pal.accent_fill);
      emit_centered_lines(scene, part_wt[i], col_x[i], top_y + 39.0F, type::label, FontStyle::semibold, pal.text, measurer);
    } else {
      const float bh = std::max(36.0F, part_wt[i].height + 16.0F);
      const Rect r{col_x[i] - part_w[i] * 0.5F, top_y + (max_header_h - bh), part_w[i], bh};
      emit_rect(scene, r, 7.0F, pal.node_fill, pal.node_border, 1.25F);
      emit_centered_lines(scene,
                          part_wt[i],
                          r.center_x(),
                          r.y + (r.h - part_wt[i].height) * 0.5F,
                          type::label,
                          FontStyle::semibold,
                          pal.text,
                          measurer);
    }
    if (record_box) {
      scene.node_boxes.push_back(DiagramNodeBox{.id = seq.participants[i].id, .rect = box});
    }
  };

  for (std::size_t i = 0U; i < n_part; ++i) {
    emit_participant_box(i, 0.0F, /*record_box=*/true);
    if (draw_footer_boxes) {
      emit_participant_box(i, lifeline_bot, /*record_box=*/false);
    }
  }

  // 5. Messages & notes
  for (std::size_t s = 0U; s < n_step; ++s) {
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      const EdgeStyle estyle = msg->dashed ? EdgeStyle::dashed : EdgeStyle::solid;
      if (msg->from == msg->to) {
        // Self-message right loop
        const float off = active_bar_offset(msg->from, s);
        const float x0 = col_x[msg->from] + off;
        const float y0 = step_mid[s];
        const float y1 = y0 + 20.0F;
        const float loop_x = x0 + 36.0F;
        emit_styled_segment(scene, Pt{x0, y0}, Pt{loop_x, y0}, estyle, pal.edge_stroke);
        emit_styled_segment(scene, Pt{loop_x, y0}, Pt{loop_x, y1}, estyle, pal.edge_stroke);
        const float end_x = (msg->end_arrow == ArrowHead::normal) ? (x0 + 6.5F) : x0;
        emit_styled_segment(scene, Pt{loop_x, y1}, Pt{end_x, y1}, estyle, pal.edge_stroke);
        emit_arrowhead(scene, Pt{x0, y1}, Pt{-1.0F, 0.0F}, msg->end_arrow, pal.edge_stroke, 1.5F);
        if (!step_wt[s].lines.empty()) {
          emit_left_lines(scene,
                          step_wt[s],
                          loop_x + 8.0F,
                          (y0 + y1) * 0.5F - step_wt[s].height * 0.5F,
                          type::meta,
                          FontStyle::medium,
                          pal.text,
                          measurer);
        }
      } else {
        const bool going_right = (msg->to > msg->from);
        const float dir = going_right ? 1.0F : -1.0F;
        const float x_start = col_x[msg->from] + dir * active_bar_offset(msg->from, s);
        const float x_end = col_x[msg->to] - dir * active_bar_offset(msg->to, s);
        const float y = step_mid[s];

        const float line_x0 = (msg->start_arrow == ArrowHead::normal) ? (x_start + dir * 6.5F) : x_start;
        const float line_x1 = (msg->end_arrow == ArrowHead::normal) ? (x_end - dir * 6.5F) : x_end;
        emit_styled_segment(scene, Pt{line_x0, y}, Pt{line_x1, y}, estyle, pal.edge_stroke);
        emit_arrowhead(scene, Pt{x_end, y}, Pt{dir, 0.0F}, msg->end_arrow, pal.edge_stroke, 1.5F);
        if (msg->start_arrow != ArrowHead::none) {
          emit_arrowhead(scene, Pt{x_start, y}, Pt{-dir, 0.0F}, msg->start_arrow, pal.edge_stroke, 1.5F);
        }
        if (!step_wt[s].lines.empty()) {
          const float cx = (x_start + x_end) * 0.5F;
          const float ly = y - step_wt[s].height - 5.0F;
          emit_centered_lines(scene, step_wt[s], cx, ly, type::meta, FontStyle::medium, pal.text, measurer);
        }
      }
    } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
      const float nw = std::max(84.0F, step_wt[s].width + 22.0F);
      const float nh = std::max(28.0F, step_wt[s].height + 14.0F);
      const float ny = step_top[s];
      Rect nr{};
      if (note->placement == SeqNotePlacement::left_of) {
        nr = Rect{col_x[note->p0] - nw - 14.0F, ny, nw, nh};
      } else if (note->placement == SeqNotePlacement::right_of) {
        nr = Rect{col_x[note->p0] + 14.0F, ny, nw, nh};
      } else {
        const float cx = (col_x[note->p0] + col_x[note->p1]) * 0.5F;
        const float span_w = std::max(nw, (col_x[note->p1] - col_x[note->p0]) + 56.0F);
        nr = Rect{cx - span_w * 0.5F, ny, span_w, nh};
      }
      emit_note_box(scene, nr, step_wt[s], pal, measurer);
    }
  }

  // Normalize all geometry cleanly to (kDiagramPad, kDiagramPad).
  float min_x = 1e9F;
  float min_y = 1e9F;
  float max_x = -1e9F;
  float max_y = -1e9F;
  for (const auto& p : scene.primitives) {
    min_x = std::min(min_x, p.rect.x);
    min_y = std::min(min_y, p.rect.y);
    max_x = std::max(max_x, p.rect.x + p.rect.w);
    max_y = std::max(max_y, p.rect.y + p.rect.h);
  }
  for (const auto& l : scene.labels) {
    min_x = std::min(min_x, l.box.x);
    min_y = std::min(min_y, l.box.y);
    max_x = std::max(max_x, l.box.x + l.box.w);
    max_y = std::max(max_y, l.box.y + l.box.h);
  }
  if (min_x < max_x && min_y < max_y) {
    translate_scene(scene, kDiagramPad - min_x, kDiagramPad - min_y);
    scene.width = (max_x - min_x) + kDiagramPad * 2.0F;
    scene.height = (max_y - min_y) + kDiagramPad * 2.0F;
  }
  return scene;
}

}  // namespace

DiagramPalette DiagramPalette::for_theme(bool dark, bool on_accent, Color accent, Color canvas) noexcept {
  if (on_accent) {
    // Crisp high-contrast palette over user indigo bubble.
    const Color solid_base = hex(0x3B45A8);
    return DiagramPalette{
        .canvas_bg = solid_base,
        .node_fill = hex(0x4954BD),
        .node_border = hex(0xFFFFFF, 0.55F),
        .accent_fill = hex(0x5560CE),
        .accent_border = hex(0xFFFFFF, 0.85F),
        .decision_fill = hex(0x695999),
        .decision_border = hex(0xFDE68A, 0.85F),
        .storage_fill = hex(0x3B668E),
        .storage_border = hex(0xA7F3D0, 0.80F),
        .subgraph_fill = hex(0x283180, 0.45F),
        .subgraph_border = hex(0xFFFFFF, 0.35F),
        .edge_stroke = hex(0xFFFFFF, 0.78F),
        .edge_label_bg = solid_base,
        .edge_label_border = Color{0, 0, 0, 0},
        .note_fill = hex(0x5C579E),
        .note_border = hex(0xFDE68A, 0.75F),
        .fragment_fill = hex(0x283180, 0.35F),
        .fragment_border = hex(0xFFFFFF, 0.38F),
        .fragment_tag_bg = hex(0xFFFFFF, 0.22F),
        .fragment_tag_fg = hex(0xFFFFFF),
        .text = hex(0xFFFFFF),
        .muted = hex(0xE0E5FF),
    };
  }

  if (dark) {
    const Color solid_bg = (canvas.a >= 0.99F) ? canvas : hex(0x0D1016);
    return DiagramPalette{
        .canvas_bg = solid_bg,
        .node_fill = hex(0x151A26),
        .node_border = hex(0x2E374E),
        .accent_fill = hex(0x1B213D),
        .accent_border = accent.a > 0.1F ? lerp_color(hex(0x6C7AE0), accent, 0.25F) : hex(0x6C7AE0),
        .decision_fill = hex(0x211D16),
        .decision_border = hex(0xA68953),
        .storage_fill = hex(0x13221D),
        .storage_border = hex(0x469278),
        .subgraph_fill = hex(0x111622, 0.82F),
        .subgraph_border = hex(0x232C42),
        .edge_stroke = hex(0x7B88A4),
        .edge_label_bg = solid_bg,
        .edge_label_border = Color{0, 0, 0, 0},
        .note_fill = hex(0x221E16),
        .note_border = hex(0x9E824B),
        .fragment_fill = hex(0x111622, 0.58F),
        .fragment_border = hex(0x28324A),
        .fragment_tag_bg = hex(0x1E2646),
        .fragment_tag_fg = hex(0xB4BEFF),
        .text = hex(0xEEF2FA),
        .muted = hex(0x94A0BA),
    };
  }

  const Color solid_bg = (canvas.a >= 0.99F) ? canvas : hex(0xFFFFFF);
  return DiagramPalette{
      .canvas_bg = solid_bg,
      .node_fill = hex(0xFFFFFF),
      .node_border = hex(0xCFD6E4),
      .accent_fill = hex(0xF3F5FF),
      .accent_border = accent.a > 0.1F ? lerp_color(hex(0x8894E6), accent, 0.25F) : hex(0x8894E6),
      .decision_fill = hex(0xFBF8F1),
      .decision_border = hex(0xC9A469),
      .storage_fill = hex(0xF2FAF6),
      .storage_border = hex(0x5DA88E),
      .subgraph_fill = hex(0xF7F9FC, 0.82F),
      .subgraph_border = hex(0xE1E6F0),
      .edge_stroke = hex(0x7B869E),
      .edge_label_bg = solid_bg,
      .edge_label_border = Color{0, 0, 0, 0},
      .note_fill = hex(0xFBF8F1),
      .note_border = hex(0xCFAF74),
      .fragment_fill = hex(0xF7F9FC, 0.65F),
      .fragment_border = hex(0xDCE2EE),
      .fragment_tag_bg = hex(0xEEF0FD),
      .fragment_tag_fg = hex(0x4A56C4),
      .text = hex(0x161B26),
      .muted = hex(0x5E687E),
  };
}

DiagramScene layout_mermaid(const MermaidDiagram& diagram,
                            const DiagramPalette& palette,
                            TextMeasurer& measurer,
                            float max_width) {
  if (!diagram.valid()) {
    return DiagramScene{};
  }
  DiagramScene scene{};
  if (const auto* fc = std::get_if<FlowchartDiagram>(&diagram.data)) {
    scene = layout_flowchart(*fc, palette, measurer);
  } else if (const auto* seq = std::get_if<SequenceDiagram>(&diagram.data)) {
    scene = layout_sequence(*seq, palette, measurer);
  }
  // Gently fit moderately wide diagrams (up to ~1.30x viewport) via crisp vector scaling so 4-5 stage
  // LR graphs display cleanly without right-edge clipping; larger diagrams keep full scale & scroll.
  if (max_width > 40.0F && scene.width > max_width + 0.5F) {
    const float ratio = max_width / scene.width;
    if (ratio >= 0.76F) {
      scale_scene(scene, ratio);
    }
  }
  return scene;
}

}  // namespace orangutan::vkui::mermaid
