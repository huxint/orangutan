#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "doc/mermaid_layout.hpp"

namespace orangutan::vkui::mermaid::detail {

inline constexpr float kDiagramPad = 14.0F;
inline constexpr float kMaxNodeTextW = 168.0F;
inline constexpr float kMaxEdgeLabelW = 136.0F;
inline constexpr float kMaxSeqLabelW = 196.0F;
inline constexpr float kMaxNoteTextW = 176.0F;

struct WrappedTextLine {
  std::string text{};
  float width{0.0F};
};

struct WrappedText {
  std::vector<WrappedTextLine> lines{};
  float width{0.0F};
  float height{0.0F};
  float line_height{16.0F};
  float baseline_offset{12.0F};
};

[[nodiscard]] WrappedText
wrap_text(std::string_view text, float pt, FontStyle font, float max_w, TextMeasurer& measurer);

void emit_centered_lines(DiagramScene& scene,
                         const WrappedText& wt,
                         float cx,
                         float top_y,
                         float pt,
                         FontStyle font,
                         Color color);

void emit_left_lines(DiagramScene& scene,
                     const WrappedText& wt,
                     float left_x,
                     float top_y,
                     float pt,
                     FontStyle font,
                     Color color);

void translate_scene(DiagramScene& scene, float dx, float dy) noexcept;
void normalize_scene_bounds(DiagramScene& scene) noexcept;
void scale_scene(DiagramScene& scene, float s) noexcept;

[[nodiscard]] DiagramScene
layout_flowchart(const FlowchartDiagram& fc, const DiagramPalette& pal, TextMeasurer& measurer);

[[nodiscard]] DiagramScene
layout_sequence(const SequenceDiagram& seq, const DiagramPalette& pal, TextMeasurer& measurer);

}  // namespace orangutan::vkui::mermaid::detail
