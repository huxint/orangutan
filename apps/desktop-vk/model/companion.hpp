#pragma once

#include <cstdint>
#include <string_view>

#include "ui/theme.hpp"

namespace orangutan::vkui {

/// Forest Companion identity across the desktop domain model and views.
enum class CompanionId : std::uint8_t {
  oran = 0,
  scout,
  moss,
  fern,
  pebble,
  pip,
};

/// Expressive animation mood for a Forest Companion avatar.
enum class CompanionMood : std::uint8_t {
  idle = 0,
  thinking,
  working,
  guarding,
  celebrating,
};

/// Static metadata and visual accent identity for each Forest Companion.
struct CompanionProfile {
  CompanionId id;
  std::string_view key;
  std::string_view name;
  std::string_view nickname;
  std::string_view role_title;
  std::string_view task_focus;
  std::string_view greeting;
  Color accent;
  Color soft;
};

[[nodiscard]] const CompanionProfile& companion_profile(CompanionId id) noexcept;

}  // namespace orangutan::vkui
