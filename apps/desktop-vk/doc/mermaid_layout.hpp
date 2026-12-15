#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "doc/mermaid_ast.hpp"
#include "text/text_types.hpp"
#include "ui/geometry.hpp"
#include "ui/theme.hpp"

namespace orangutan::vkui::mermaid {

/// Theme-adaptive palette for native Vulkan Mermaid diagrams.
/// Node fills are always opaque (alpha == 1.0) so composite polygons render seamlessly without AA cracks.
struct DiagramPalette {
  Color canvas_bg{};
  Color node_fill{};
  Color node_border{};
  Color accent_fill{};
  Color accent_border{};
  Color decision_fill{};
  Color decision_border{};
  Color storage_fill{};
  Color storage_border{};
  Color subgraph_fill{};
  Color subgraph_border{};
  Color edge_stroke{};
  Color edge_label_bg{};
  Color edge_label_border{};
  Color note_fill{};
  Color note_border{};
  Color fragment_fill{};
  Color fragment_border{};
  Color fragment_tag_bg{};
  Color fragment_tag_fg{};
  Color text{};
  Color muted{};

  [[nodiscard]] static DiagramPalette for_theme(bool dark, bool on_accent, Color accent, Color canvas) noexcept;
};

/// A single GPU-ready vector primitive in diagram-local coordinates.
/// `rect` is ALWAYS a positive axis-aligned bounding box so viewport culling and translation work uniformly.
struct DiagramPrimitive {
  enum class Kind : std::uint8_t {
    rect = 0,
    circle,
    line,
    dashed_line,
    triangle,
    arc,
  };

  Kind kind{Kind::rect};
  Rect rect{};
  /// Coordinates relative to (rect.x, rect.y):
  /// - line:        (x0, y0, x1, y1, 0, 0)
  /// - dashed_line: (x0, y0, x1, y1, dash_len, gap_len)
  /// - triangle:    (x0, y0, x1, y1, x2, y2)
  /// - arc:         (start_rad, sweep_rad, 0, 0, 0, 0) centered at rect.center()
  std::array<float, 6> aux{};
  float radius{0.0F};
  Color fill{};
  Color border{};
  float border_w{0.0F};
};

struct DiagramLabel {
  Rect box{};
  float baseline{0.0F};
  float pt{type::label};
  FontStyle font{FontStyle::medium};
  Color color{};
  std::string text{};
};

/// Laid-out bounding box of a diagram node or participant (exposed for geometric tests).
struct DiagramNodeBox {
  std::string id{};
  Rect rect{};
  std::string subgraph_id{};
};

/// Laid-out bounding box of a subgraph / composite state / sequence fragment (exposed for geometric tests).
struct DiagramContainerBox {
  std::string id{};
  Rect rect{};
};

struct DiagramScene {
  float width{0.0F};
  float height{0.0F};
  std::vector<DiagramPrimitive> primitives{};
  std::vector<DiagramLabel> labels{};
  std::vector<DiagramNodeBox> node_boxes{};
  std::vector<DiagramContainerBox> container_boxes{};
};

/// Pure value layout: transforms a parsed `MermaidDiagram` into exact vector primitives & positioned labels.
/// When `max_width > 0` and the natural width exceeds `max_width` moderately (up to ~1.28x), scales vector
/// coordinates & typography cleanly to fit without horizontal clipping; wider diagrams remain scrollable.
[[nodiscard]] DiagramScene layout_mermaid(const MermaidDiagram& diagram,
                                          const DiagramPalette& palette,
                                          TextMeasurer& measurer,
                                          float max_width = 0.0F);

}  // namespace orangutan::vkui::mermaid
