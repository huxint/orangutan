#pragma once

#include <cstdint>

namespace orangutan::vkui {

/// Primary and secondary navigation destinations exposed across the desktop shell.
enum class NavView : std::uint8_t {
  chat = 0,
  agents,
  usage,
  tasks,
  memory,
  routines,
  files,
};

}  // namespace orangutan::vkui
