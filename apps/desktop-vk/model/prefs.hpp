#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "ui/stream_reveal.hpp"

namespace orangutan::vkui {

enum class ThemeMode : std::uint8_t {
  system = 0,
  light,
  dark,
};

enum class SendKey : std::uint8_t {
  enter = 0,
  ctrl_enter,
};

enum class MessageDetails : std::uint8_t {
  always = 0,
  hover,
};

inline constexpr std::array<float, 4> kZoomStops = {0.90F, 1.00F, 1.10F, 1.25F};

/// Persisted UI preferences saved atomically to `<state_dir>/desktop-preferences.json`.
/// Never contains credentials or session-only permission policies.
struct DesktopPreferences {
  ThemeMode theme{ThemeMode::system};
  float ui_zoom{1.00F};
  bool reduce_motion{false};
  bool animate_companions{true};
  bool sidebar_visible{true};
  bool inspector_visible{false};
  float sidebar_width{0.0F};       ///< 0 = default width; otherwise clamped to [190, 380].
  float inspector_width{0.0F};     ///< 0 = default width; otherwise clamped to [248, 440].
  float tasks_split_ratio{0.0F};   ///< 0 = default; otherwise clamped to [0.22, 0.54].
  float agents_left_width{0.0F};   ///< 0 = default; otherwise clamped to [188, 340].
  float files_tree_width{0.0F};    ///< 0 = default; otherwise clamped to [190, 420].
  float memory_left_width{0.0F};   ///< 0 = default; otherwise clamped to [220, 420].
  std::uint32_t window_width{0U};  ///< 0 = default; otherwise clamped to [720, 7680].
  std::uint32_t window_height{0U}; ///< 0 = default; otherwise clamped to [520, 4320].
  bool window_maximized{false};
  std::string last_view{};            ///< Empty = chat; otherwise "chat"|"tasks"|"routines"|"agents"|"usage"|"files"|"memory".
  std::string last_conversation_id{}; ///< Last active conversation id restored on startup if present.
  SendKey send_key{SendKey::enter};
  StreamRevealStyle stream_reveal{StreamRevealStyle::blur_in};
  bool code_line_numbers{true};
  bool collapse_long_code{true};
  MessageDetails message_details{MessageDetails::hover};
  std::string default_model{};     ///< Empty = config route primary.
  std::string reasoning_effort{};  ///< Empty = config default ("low"|"medium"|"high"|"xhigh").
  std::uint64_t context_budget{0U};  ///< 0 = config default; otherwise clamped to [16384, 2000000].

  bool operator==(const DesktopPreferences&) const = default;
};

/// Snap an arbitrary zoom ratio to the nearest supported discrete stop in `kZoomStops`.
[[nodiscard]] float snap_ui_zoom(float zoom) noexcept;

/// Step zoom up (+1) or down (-1) through `kZoomStops`.
[[nodiscard]] float step_ui_zoom(float current, int delta) noexcept;

/// Parse preferences JSON; unknown keys are ignored and invalid/out-of-range fields fall back to defaults.
[[nodiscard]] DesktopPreferences parse_preferences(std::string_view json);

/// Serialize preferences into formatted JSON.
[[nodiscard]] std::string serialize_preferences(const DesktopPreferences& prefs);

}  // namespace orangutan::vkui
