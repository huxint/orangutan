#pragma once

#include <string>

namespace orangutan::vkui {

/// Vulkan hardware and runtime diagnostics displayed in Settings -> About & Diagnostics.
struct RendererInfo {
  std::string device_name{};
  std::string driver_version{};
  std::string api_version{};
  std::string present_mode{"FIFO"};
  bool validation{false};
};

}  // namespace orangutan::vkui
