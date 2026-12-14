#pragma once

#include <cstddef>
#include <span>

namespace orangutan::vkui::embedded_fonts {

/// Subsetted Inter 4.1 variable upright font (opsz 14..32, wght 100..900, OFL-1.1).
[[nodiscard]] std::span<const std::byte> inter_variable() noexcept;

/// Subsetted Inter 4.1 variable italic font (opsz 14..32, wght 100..900, OFL-1.1).
[[nodiscard]] std::span<const std::byte> inter_variable_italic() noexcept;

/// Subsetted JetBrains Mono 2.304 variable font (wght 100..800, OFL-1.1).
[[nodiscard]] std::span<const std::byte> jetbrains_mono_variable() noexcept;

}  // namespace orangutan::vkui::embedded_fonts
