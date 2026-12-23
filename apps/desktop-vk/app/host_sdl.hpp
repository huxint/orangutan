#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "model/agent_bridge.hpp"
#include "model/prefs.hpp"
#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "view/nav.hpp"

namespace orangutan::vkui {

/// Parsed CLI options driving either headless offscreen PNG capture or the interactive SDL3/Vulkan host.
struct LaunchOptions {
  std::string workspace_path{"."};
  std::string state_dir{};
  std::string config_path{};
  std::string screenshot_path{};
  std::string conversation_id{};
  NavView initial_view{NavView::chat};
  InspectorTab inspector_tab{InspectorTab::coding};
  bool show_inspector{false};
  UsageRange usage_range{UsageRange::d7};
  UsageMetric usage_metric{UsageMetric::tokens};
  std::uint32_t width{1440U};
  std::uint32_t height{900U};
  bool explicit_size{false};
  bool explicit_view{false};
  bool dark_mode{false};
  bool explicit_theme{false};
  bool demo_mode{true};
  bool showcase{false};
  bool palette_open{false};
  std::optional<SettingsPage> initial_settings_page{};
  bool validate{false};
  bool help{false};
  float screenshot_time{0.0F};
  float stream_cut{-1.0F};
  std::optional<StreamRevealStyle> stream_reveal{};
};

/// Render a deterministic headless Vulkan offscreen frame directly to PNG and return exit status (0 on success).
[[nodiscard]] int run_offscreen_capture(AgentBridge& bridge, const LaunchOptions& opts);

/// Launch the interactive Wayland/X11 SDL3 + pure-Vulkan desktop window loop and return exit status.
[[nodiscard]] int run_sdl_window(AgentBridge& bridge, const LaunchOptions& opts);

}  // namespace orangutan::vkui
