#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "ui/icons.hpp"

namespace orangutan::vkui {

enum class SettingsPage : std::uint8_t {
  appearance = 0,
  chat,
  providers,
  models,
  permissions,
  memory,
  storage,
  shortcuts,
  about,
};

enum class SettingsGroup : std::uint8_t {
  personal = 0,
  agent,
  system,
};

struct SettingsPageSpec {
  SettingsPage page{SettingsPage::appearance};
  SettingsGroup group{SettingsGroup::personal};
  std::string_view slug{};
  std::string_view title{};
  IconKind icon{IconKind::settings};
};

inline constexpr std::array<SettingsPageSpec, 9> kSettingsPages = {{
    {SettingsPage::appearance, SettingsGroup::personal, "appearance", "Appearance", IconKind::sun},
    {SettingsPage::chat, SettingsGroup::personal, "chat", "Chat & Rendering", IconKind::chat},
    {SettingsPage::providers, SettingsGroup::agent, "providers", "Providers", IconKind::sparkles},
    {SettingsPage::models, SettingsGroup::agent, "models", "Model Defaults", IconKind::sliders},
    {SettingsPage::permissions, SettingsGroup::agent, "permissions", "Permissions", IconKind::shield},
    {SettingsPage::memory, SettingsGroup::agent, "memory", "Memory", IconKind::memory},
    {SettingsPage::storage, SettingsGroup::system, "storage", "Workspace & Storage", IconKind::folder},
    {SettingsPage::shortcuts, SettingsGroup::system, "shortcuts", "Shortcuts", IconKind::command},
    {SettingsPage::about, SettingsGroup::system, "about", "About & Diagnostics", IconKind::alert_circle},
}};

struct SettingSpec {
  SettingsPage page{SettingsPage::appearance};
  std::string_view id{};
  std::string_view title{};
  std::string_view description{};
  std::string_view keywords{};
};

inline constexpr std::array<SettingSpec, 24> kSettingSpecs = {{
    // Personal -> Appearance
    {SettingsPage::appearance,
     "theme",
     "Theme",
     "Follow system appearance or pin Light / Dark mode",
     "dark light system color mode"},
    {SettingsPage::appearance,
     "ui_zoom",
     "Interface zoom",
     "Scale typography and chrome (90% – 125%)",
     "scale dpi font size magnification"},
    {SettingsPage::appearance,
     "reduce_motion",
     "Reduce motion",
     "Snap spring transitions and disable streaming text reveal",
     "accessibility animation spring instant"},
    {SettingsPage::appearance,
     "animate_companions",
     "Companion animations",
     "Subtle idle breathing and blinks on Forest Companions",
     "mascot pet avatar idle"},

    // Personal -> Chat & Rendering
    {SettingsPage::chat,
     "send_key",
     "Send shortcut",
     "Choose Enter or Ctrl+Enter to submit messages",
     "keyboard composer newline submit"},
    {SettingsPage::chat,
     "stream_reveal",
     "Streaming text reveal",
     "Choose Blur in or Pixel trail entrance animation for live streaming replies",
     "streaming blur pixel trail animation reveal"},
    {SettingsPage::chat,
     "code_line_numbers",
     "Code line numbers",
     "Display tabular line numbers inside fenced code blocks",
     "markdown gutter syntax monospace"},
    {SettingsPage::chat,
     "collapse_long_code",
     "Collapse long code blocks",
     "Fold code blocks over 30 lines with an expand toggle",
     "markdown fold truncate"},
    {SettingsPage::chat,
     "message_details",
     "Message metadata",
     "Show tokens, cache hit rate, and copy action on hover or always",
     "footer telemetry tokens hover"},

    // Agent -> Providers
    {SettingsPage::providers,
     "route",
     "Active route",
     "Primary and fallback provider profiles from config",
     "endpoint fallback failover"},
    {SettingsPage::providers,
     "profiles",
     "Configured profiles",
     "Provider endpoints and environment variable credential status",
     "api key env base url anthropic openai deepseek"},
    {SettingsPage::providers,
     "open_config",
     "Configuration file",
     "Open host JSON configuration file in your system editor",
     "json config path"},

    // Agent -> Model Defaults
    {SettingsPage::models,
     "default_model",
     "Default model",
     "Preferred model for new turns (persisted desktop override)",
     "llm claude gpt deepseek"},
    {SettingsPage::models,
     "reasoning_effort",
     "Reasoning effort",
     "Thinking budget tier: Low, Medium, High, or XHigh",
     "thinking budget extended"},
    {SettingsPage::models,
     "context_budget",
     "Context window",
     "Token budget before runtime automatic compaction triggers",
     "tokens compact limit window"},

    // Agent -> Permissions
    {SettingsPage::permissions,
     "session_policy",
     "Session permission policy",
     "Ask, Allow, or Deny external tool calls (this session only)",
     "safety guard approval allow deny"},
    {SettingsPage::permissions,
     "config_rules",
     "Configured permission rules",
     "Read-only rule table materialized from host config",
     "filewrite fileedit shellexec pattern"},

    // Agent -> Memory
    {SettingsPage::memory,
     "memory_status",
     "Long-term memory",
     "SQLite FTS5 store status, note count, and recall limit",
     "fts5 notes handbook recall"},
    {SettingsPage::memory,
     "memory_backup",
     "Backup memory database",
     "Write a consistent SQLite snapshot to the backups directory",
     "snapshot export sqlite backup"},

    // System -> Workspace & Storage
    {SettingsPage::storage,
     "workspace_dir",
     "Workspace directory",
     "Root workspace bound by pinned directory authority",
     "folder project path"},
    {SettingsPage::storage,
     "storage_files",
     "State databases",
     "Local SQLite databases and desktop preferences file sizes",
     "sqlite db audit sessions personal"},
    {SettingsPage::storage,
     "reindex",
     "Reindex workspace",
     "Rescan workspace files and refresh usage telemetry",
     "reload refresh scan"},

    // System -> Shortcuts
    {SettingsPage::shortcuts,
     "shortcuts_ref",
     "Keyboard shortcuts",
     "Global navigation, editing, zoom, and modal keybindings",
     "hotkeys keys ctrl"},

    // System -> About & Diagnostics
    {SettingsPage::about,
     "diagnostics",
     "Vulkan & frame diagnostics",
     "GPU device, driver, FIFO present mode, atlas utilization, and frame times",
     "vulkan gpu fps latency p95"},
}};

struct ShortcutSpec {
  std::string_view group{};
  std::string_view action{};
  std::array<std::string_view, 3> keys{};
  std::size_t key_count{0};
};

inline constexpr std::array<ShortcutSpec, 20> kShortcutSpecs = {{
    {"Navigation", "Command Palette", {"Ctrl", "K", ""}, 2},
    {"Navigation", "Settings", {"Ctrl", ",", ""}, 2},
    {"Navigation", "Chats", {"Ctrl", "1", ""}, 2},
    {"Navigation", "Tasks (Threads & Routines)", {"Ctrl", "2", ""}, 2},
    {"Navigation", "Agents", {"Ctrl", "3", ""}, 2},
    {"Navigation", "Library (Workspace)", {"Ctrl", "4", ""}, 2},
    {"Navigation", "Memory Notes", {"Ctrl", "5", ""}, 2},
    {"Navigation", "Usage & Cost", {"Ctrl", "6", ""}, 2},
    {"Workspace", "New Chat", {"Ctrl", "N", ""}, 2},
    {"Workspace", "Toggle Sidebar", {"Ctrl", "B", ""}, 2},
    {"Workspace", "Toggle Right Inspector", {"Ctrl", "I", ""}, 2},
    {"Workspace", "Search in View", {"Ctrl", "F", ""}, 2},
    {"Workspace", "Close Overlay / Inspector", {"Ctrl", "W", ""}, 2},
    {"Workspace", "Quit Desktop", {"Ctrl", "Q", ""}, 2},
    {"Appearance", "Toggle Light / Dark Theme", {"Ctrl", "Shift", "T"}, 3},
    {"Appearance", "Toggle Fullscreen", {"F11", "", ""}, 1},
    {"Appearance", "Zoom In / Out / Reset", {"Ctrl", "+/-/0", ""}, 2},
    {"Chat & Text", "Copy Selection / Latest Reply", {"Ctrl", "Shift", "C"}, 3},
    {"Chat & Text", "Copy Selected Markdown Text", {"Ctrl", "C", ""}, 2},
    {"Chat & Text", "Dismiss Modal / Stop Active Turn", {"Esc", "", ""}, 1},
}};

/// Return page spec for a `SettingsPage`.
[[nodiscard]] const SettingsPageSpec& settings_page_spec(SettingsPage page) noexcept;

/// Pure ranked search over `kSettingSpecs`, returning indices into `kSettingSpecs`.
[[nodiscard]] std::vector<std::size_t> search_settings(std::string_view query);

}  // namespace orangutan::vkui
