#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "doc/iui_ast.hpp"
#include "text/text_types.hpp"
#include "ui/geometry.hpp"
#include "ui/icons.hpp"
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

/// Single GPU-ready 2D analytical SDF primitive in scene-local coordinates.
/// `rect` is always a positive axis-aligned bounding box for uniform culling and translation.
struct IuiPrimitive {
  enum class Kind : std::uint8_t {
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

  Kind kind{Kind::rect};
  Rect rect{};
  std::array<float, 6> aux{};
  float radius{0.0F};
  Color fill{};
  Color border{};
  float border_w{0.0F};
  IconKind icon{IconKind::check};
};

/// Positioned text label inside an Intelligent UI scene.
struct IuiLabel {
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

/// Paint-time hover zone triggering an elevated tooltip and optional subtle highlight fill.
struct IuiTooltipZone {
  Rect rect{};
  std::string text{};
  Color hover_fill{};
};

/// Interactive action pill button emitted by `ui:actions` blocks.
struct IuiActionButton {
  Rect rect{};
  ActionKind kind{ActionKind::send};
  std::string label{};
  std::string value{};
  bool primary{false};
};

/// Complete pure layout output for `metrics`, `chart`, `steps`, `cards`, or `actions`.
struct IuiScene {
  float width{0.0F};
  float height{0.0F};
  std::vector<IuiPrimitive> primitives{};
  std::vector<IuiLabel> labels{};
  std::vector<IuiTooltipZone> tooltips{};
  std::vector<IuiActionButton> action_buttons{};
  std::string plain{};
};

/// Pure layout engine: converts a parsed `IuiBlock` (`metrics`/`chart`/`steps`/`cards`/`actions`)
/// into exact SDF vector primitives, positioned labels, tooltip hit zones, and action buttons.
[[nodiscard]] IuiScene layout_iui(const IuiBlock& block,
                                  const IuiPalette& palette,
                                  TextMeasurer& measurer,
                                  float max_width);

}  // namespace orangutan::vkui::iui
