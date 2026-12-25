#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "model/settings_registry.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"
#include "view/nav.hpp"

namespace orangutan::vkui {

inline constexpr std::uint64_t kPaletteSearchFocusId = widget_id("palette.search");

/// Single searchable command or jump target surfaced in the Ctrl+K Command Palette.
struct PaletteEntry {
  std::string id{};
  std::string category{};
  std::string title{};
  std::string subtitle{};
  IconKind icon{IconKind::command};
  std::optional<CompanionId> companion{};
  std::function<void()> action{};
};

/// Persistent state for the spring-animated Ctrl+K Command Palette.
struct CommandPaletteState {
  bool open{false};
  TextEditor editor{true};
  ScrollState scroll{};
  int selected_idx{0};
  std::string last_query{};
  bool scroll_to_selected{false};
  std::uint64_t prev_focus_id{0ULL};
  float last_mouse_x{-1.0F};
  float last_mouse_y{-1.0F};
  bool was_open{false};
  std::vector<std::string> recent_ids{};

  bool cache_valid{false};
  std::uint64_t cached_revision{0ULL};
  std::string cached_query{};
  bool cached_dark_mode{false};
  SettingsPage cached_settings_page{SettingsPage::appearance};
  std::vector<std::string> cached_recent_ids{};
  std::vector<PaletteEntry> cached_entries{};
};

/// Actions wired from the shell into the Command Palette.
struct CommandPaletteCallbacks {
  bool dark_mode{false};
  bool animate_companions{true};
  SettingsPage active_settings_page{SettingsPage::appearance};
  std::function<void()> on_close{};
  std::function<void(std::uint64_t)> on_set_focus{};
  std::function<void(NavView)> on_select_view{};
  std::function<void(SettingsPage, std::string_view)> on_open_settings{};
  std::function<void()> on_toggle_theme{};
  std::function<void()> on_toggle_inspector{};
  std::function<void()> on_toggle_sidebar{};
  std::function<void()> on_new_chat{};
  std::function<void(const std::string&)> on_select_conversation{};
  std::function<void(const std::string&)> on_select_thread{};
  std::function<void(const std::string&)> on_open_file{};
  std::function<void(const std::string&)> on_open_memory_note{};
};

/// Fuzzy-match score for Command Palette ranking (`-1` if no match; higher is stronger).
[[nodiscard]] int palette_fuzzy_score(std::string_view text, std::string_view query) noexcept;

/// Build ranked Command Palette entries across views, actions, conversations, threads, files, and settings.
[[nodiscard]] std::vector<PaletteEntry> build_palette_entries(const AgentSnapshot& snap,
                                                              std::string_view query,
                                                              const CommandPaletteCallbacks& cbs,
                                                              const std::vector<std::string>& recent_ids = {});

/// Render the borderless floating Command Palette modal (`Ctrl+K`).
void render_command_palette(UiCtx& ctx,
                            const AgentSnapshot& snap,
                            CommandPaletteState& state,
                            const CommandPaletteCallbacks& cbs);

}  // namespace orangutan::vkui
