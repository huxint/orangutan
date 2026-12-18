#pragma once

#include <cstdint>

namespace orangutan::vkui {

/// Logical SDF vector icon identifiers evaluated on a uniform 24x24 optical grid.
enum class IconKind : std::uint8_t {
  // Core & common icons
  chat = 0,
  memory,
  bell,
  sparkles,
  settings,
  plus,
  send,
  stop,
  sun,
  moon,
  check,
  trash,
  shield,
  split_tasks,
  folder,

  // Primary navigation rail icons
  rail_chats,
  rail_agents,
  rail_usage,
  rail_tasks,
  rail_memory,
  rail_routines,
  rail_files,
  rail_settings,

  // Chrome, actions, chat toolbar & inspector icons
  search,
  sidebar_left,
  sidebar_right,
  close,
  edit,
  copy,
  reply,
  thread,
  smile,
  more_horiz,
  chevron_down,
  chevron_right,
  chevron_up,
  chevron_left,
  arrow_down,
  arrow_up,
  paperclip,
  refresh,
  git_branch,
  clock,
  calendar,
  terminal,
  book,
  users,
  file_code,
  filter,
  external_link,
  sliders,
  heart,
  thumbs_up,
  hash,
  check_circle,
  alert_circle,
  play,
  pause,

  // Native borderless titlebar & command palette icons
  window_min,
  window_max,
  window_restore,
  command,

  // Compose, organization, memory & retry icons
  new_chat,
  pin,
  bookmark,
  rotate_ccw,
};

}  // namespace orangutan::vkui
