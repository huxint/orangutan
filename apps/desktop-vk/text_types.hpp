#pragma once

#include <cstdint>

namespace orangutan::vkui {

enum class FontStyle : std::uint8_t {
  regular = 0,
  medium,
  semibold,
  bold,
  italic,
  bold_italic,
  mono,
};

struct FontMetrics {
  float ascent{0.0F};
  float descent{0.0F};
  float cap_height{0.0F};
  float x_height{0.0F};
  float line_height{0.0F};

  /// Baseline Y offset from box top so cap-height sits optically centered inside box_h.
  [[nodiscard]] constexpr float baseline_offset_for_center(float box_h) const noexcept {
    return (box_h + cap_height) * 0.5F;
  }

  /// Top-of-line Y offset from box top so cap-height sits optically centered inside box_h.
  [[nodiscard]] constexpr float top_offset_for_center(float box_h) const noexcept {
    return baseline_offset_for_center(box_h) - ascent;
  }
};

}  // namespace orangutan::vkui
