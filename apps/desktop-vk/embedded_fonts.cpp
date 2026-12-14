#include "embedded_fonts.hpp"

namespace orangutan::vkui::embedded_fonts {
namespace {

constexpr unsigned char kInterVariable[] = {
#embed <InterVariable.ttf>
};

constexpr unsigned char kInterVariableItalic[] = {
#embed <InterVariable-Italic.ttf>
};

constexpr unsigned char kJetBrainsMonoVariable[] = {
#embed <JetBrainsMono-Variable.ttf>
};

}  // namespace

std::span<const std::byte> inter_variable() noexcept {
  return std::as_bytes(std::span{kInterVariable});
}

std::span<const std::byte> inter_variable_italic() noexcept {
  return std::as_bytes(std::span{kInterVariableItalic});
}

std::span<const std::byte> jetbrains_mono_variable() noexcept {
  return std::as_bytes(std::span{kJetBrainsMonoVariable});
}

}  // namespace orangutan::vkui::embedded_fonts
