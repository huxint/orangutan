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

/// Map a logical `IconKind` (including aliased rail/toolbar icons) to its GPU SDF shader icon ID.
[[nodiscard]] constexpr int canonical_icon_id(IconKind kind) noexcept {
  switch (kind) {
    case IconKind::chat:
    case IconKind::rail_chats:
    case IconKind::thread:
      return 0;
    case IconKind::memory:
    case IconKind::rail_memory:
    case IconKind::book:
      return 1;
    case IconKind::bell:
      return 2;
    case IconKind::sparkles:
      return 3;
    case IconKind::settings:
    case IconKind::rail_settings:
      return 4;
    case IconKind::plus:
      return 5;
    case IconKind::send:
    case IconKind::arrow_up:
      return 6;
    case IconKind::arrow_down:
      return 7;
    case IconKind::stop:
      return 8;
    case IconKind::sun:
      return 9;
    case IconKind::moon:
      return 10;
    case IconKind::check:
      return 11;
    case IconKind::trash:
      return 12;
    case IconKind::shield:
      return 13;
    case IconKind::rail_tasks:
    case IconKind::split_tasks:
      return 14;
    case IconKind::folder:
    case IconKind::rail_files:
      return 15;
    case IconKind::rail_agents:
    case IconKind::users:
      return 16;
    case IconKind::rail_usage:
      return 17;
    case IconKind::calendar:
    case IconKind::rail_routines:
      return 18;
    case IconKind::search:
      return 19;
    case IconKind::sidebar_left:
      return 51;
    case IconKind::sidebar_right:
      return 20;
    case IconKind::close:
      return 21;
    case IconKind::edit:
      return 22;
    case IconKind::copy:
      return 23;
    case IconKind::reply:
      return 24;
    case IconKind::smile:
      return 25;
    case IconKind::more_horiz:
      return 26;
    case IconKind::chevron_down:
      return 27;
    case IconKind::chevron_right:
      return 28;
    case IconKind::chevron_up:
      return 29;
    case IconKind::chevron_left:
      return 30;
    case IconKind::paperclip:
      return 31;
    case IconKind::refresh:
      return 32;
    case IconKind::git_branch:
      return 33;
    case IconKind::clock:
      return 34;
    case IconKind::terminal:
      return 35;
    case IconKind::file_code:
      return 36;
    case IconKind::filter:
      return 37;
    case IconKind::external_link:
      return 38;
    case IconKind::sliders:
      return 39;
    case IconKind::heart:
      return 40;
    case IconKind::thumbs_up:
      return 41;
    case IconKind::hash:
      return 42;
    case IconKind::check_circle:
      return 43;
    case IconKind::alert_circle:
      return 44;
    case IconKind::play:
      return 45;
    case IconKind::pause:
      return 46;
    case IconKind::window_min:
      return 47;
    case IconKind::window_max:
      return 48;
    case IconKind::window_restore:
      return 49;
    case IconKind::command:
      return 50;
    case IconKind::new_chat:
      return 52;
    case IconKind::pin:
      return 53;
    case IconKind::bookmark:
      return 54;
    case IconKind::rotate_ccw:
      return 55;
  }
  return 0;
}

}  // namespace orangutan::vkui
