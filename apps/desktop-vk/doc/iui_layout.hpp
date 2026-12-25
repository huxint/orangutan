#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "doc/iui_ast.hpp"
#include "doc/scene_primitives.hpp"
#include "text/text_types.hpp"
#include "ui/geometry.hpp"
#include "ui/theme.hpp"

namespace orangutan::vkui::iui {

/// Theme-adaptive monochrome architectural palette for native Vulkan Intelligent UI blocks.
struct IuiPalette {
  bool dark{false};
  bool on_accent{false};
  Color canvas_bg{};
  Color panel_bg{};
  Color hover_bg{};
  Color text{};
  Color subtext{};
  Color muted{};
  Color accent{};
  Color on_accent_fg{};
  Color line{};
  Color line_soft{};
  Color green{};
  Color green_soft{};
  Color blue{};
  Color blue_soft{};
  Color amber{};
  Color amber_soft{};
  Color red{};
  Color red_soft{};
  Color chart_hatch{};
  std::array<Color, 8> chart_colors{};

  [[nodiscard]] static IuiPalette from_theme(const Theme& theme) noexcept;
};

/// Paint-time hover zone in scene-local coordinates triggering an elevated tooltip and optional subtle highlight fill.
struct IuiTooltipZone {
  Rect rect{};
  std::string text{};
  Color hover_fill{};
};

/// Interactive action pill button in scene-local coordinates emitted by `ui:actions` blocks.
struct IuiActionButton {
  Rect rect{};
  ActionKind kind{ActionKind::send};
  std::string label{};
  std::string value{};
  bool primary{false};
};

/// Complete pure layout output for `metrics`, `chart`, `steps`, `cards`, or `actions` in scene-local coordinates
/// with origin `(0, 0)`.
///
/// - `primitives` use the shared `ScenePrimitive` / `aux` payload contract defined in `doc/scene_primitives.hpp`.
/// - `labels` and `plain` obey one of two selection modes so downstream adapters stay synchronized:
///   1. Label-selectable scenes (`metrics`, `steps`, `cards`, `donut`, `hbar`): every non-whitespace piece of `plain`
///      is covered by a `SceneLabel` with `selectable == true` and valid `[plain_begin, plain_end)` byte offsets.
///   2. Anchor-selectable scenes (vertical `bar`/`line`/`area` charts, `actions`): no `SceneLabel` has
///      `selectable == true`, and `plain` holds the full text summary for block-level `diagram_anchor` selection.
struct IuiScene {
  float width{0.0F};
  float height{0.0F};
  std::vector<ScenePrimitive> primitives{};
  std::vector<SceneLabel> labels{};
  std::vector<IuiTooltipZone> tooltips{};
  std::vector<IuiActionButton> action_buttons{};
  std::string plain{};
};

/// Pure layout engine: converts a parsed `IuiBlock` (`metrics`/`chart`/`steps`/`cards`/`actions`)
/// into exact SDF vector primitives, positioned labels, tooltip hit zones, and action buttons.
/// Returns an empty `IuiScene` (`width == 0`, `height == 0`) for invalid, unsupported (`tabs`), or empty blocks.
[[nodiscard]] IuiScene
layout_iui(const IuiBlock& block, const IuiPalette& palette, TextMeasurer& measurer, float max_width);

namespace detail {

[[nodiscard]] IuiScene layout_chart(const ChartBlock& blk, const IuiPalette& pal, TextMeasurer& measurer, float eff_w);

}  // namespace detail

}  // namespace orangutan::vkui::iui
