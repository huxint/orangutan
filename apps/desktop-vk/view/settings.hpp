#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include "model/intents.hpp"
#include "model/prefs.hpp"
#include "model/renderer_info.hpp"
#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

namespace md {
class MarkdownCache;
}  // namespace md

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

  std::string last_search_query{};
  bool pending_highlight_scroll{false};
  std::string last_scrolled_highlight_id{};
  std::string cached_diag_blob{};
  std::uint64_t cached_diag_key{0ULL};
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
  std::function<void()> on_open_memory_view{};

  DesktopPreferences prefs{};
  bool effective_dark{false};
  RendererInfo renderer_info{};
  std::span<const float> recent_frame_times_ms{};
};

/// Render the spring-animated modal Settings overlay sheet (3 groups × 9 pages + cross-page search).
void render_settings_sheet(UiCtx& ctx,
                           IntentQueue& intents,
                           const AgentSnapshot& snap,
                           SettingsSheetState& state,
                           md::MarkdownCache& md_cache,
                           bool is_open,
                           float open_t,
                           const SettingsSheetCallbacks& cbs);

/// Return the Settings search TextEditor if focused, otherwise nullptr.
[[nodiscard]] TextEditor* active_editor(SettingsSheetState& state, std::uint64_t focus_id) noexcept;

}  // namespace orangutan::vkui
