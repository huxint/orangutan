#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include "doc/markdown_render.hpp"
#include "gfx/vk_renderer.hpp"
#include "model/agent_bridge.hpp"
#include "model/prefs.hpp"
#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "ui/primitives.hpp"
#include "ui/text_editor.hpp"
#include "ui/widgets.hpp"

namespace orangutan::vkui {

inline constexpr std::uint64_t kSettingsSearchFocusId = widget_id("settings.search");

/// Persistent UI state for the centered modal Settings overlay sheet.
struct SettingsSheetState {
  SettingsPage active_page{SettingsPage::appearance};
  TextEditor search_editor{true};
  ScrollState sidebar_scroll{};
  ScrollState body_scroll{};
  std::string highlight_setting_id{};
  float highlight_timer{0.0F};
  bool model_dropdown_open{false};
  std::uint64_t last_seen_backup_seq{0U};
};

/// Host callbacks and live diagnostics passed into the Settings overlay sheet.
struct SettingsSheetCallbacks {
  std::function<void()> on_close{};
  std::function<void(std::uint64_t)> on_set_focus{};
  std::function<void(ThemeMode)> on_set_theme_mode{};
  std::function<void(float)> on_set_ui_zoom{};
  std::function<void(bool)> on_set_reduce_motion{};
  std::function<void(bool)> on_set_animate_companions{};
  std::function<void(SendKey)> on_set_send_key{};
  std::function<void(StreamRevealStyle)> on_set_stream_reveal{};
  std::function<void(bool)> on_set_code_line_numbers{};
  std::function<void(bool)> on_set_collapse_long_code{};
  std::function<void(MessageDetails)> on_set_message_details{};
  std::function<void(std::string, ReasoningEffort)> on_set_model_and_effort{};
  std::function<void(std::uint64_t)> on_set_context_budget{};
  std::function<void()> on_open_memory_view{};

  DesktopPreferences prefs{};
  bool effective_dark{false};
  RendererInfo renderer_info{};
  std::span<const float> recent_frame_times_ms{};
};

/// Render the spring-animated modal Settings overlay sheet (3 groups × 9 pages + cross-page search).
void render_settings_sheet(UiCtx& ctx,
                           AgentBridge& bridge,
                           const AgentSnapshot& snap,
                           SettingsSheetState& state,
                           md::MarkdownCache& md_cache,
                           bool is_open,
                           float open_t,
                           const SettingsSheetCallbacks& cbs);

/// Return the Settings search TextEditor if focused, otherwise nullptr.
[[nodiscard]] TextEditor* active_editor(SettingsSheetState& state, std::uint64_t focus_id) noexcept;

}  // namespace orangutan::vkui
