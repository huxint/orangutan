#pragma once

#include <array>

namespace orangutan::vkui {

/// GPU std430 instance record matching `UiInstance` in `shaders/ui.vert` and `shaders/ui.frag` (112 bytes).
struct alignas(16) UiInstance {
  std::array<float, 4> rect{0.0F, 0.0F, 0.0F, 0.0F};
  std::array<float, 4> clip{0.0F, 0.0F, 16384.0F, 16384.0F};
  std::array<float, 4> radii{0.0F, 0.0F, 0.0F, 0.0F};
  std::array<float, 4> color{0.0F, 0.0F, 0.0F, 0.0F};
  std::array<float, 4> color2{0.0F, 0.0F, 0.0F, 0.0F};
  std::array<float, 4> uv{0.0F, 0.0F, 0.0F, 0.0F};
  std::array<float, 4> params{0.0F, 0.0F, 0.0F, 1.0F};
};

static_assert(sizeof(UiInstance) == 112);

}  // namespace orangutan::vkui
