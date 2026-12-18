#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "model/agent_bridge.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

inline constexpr std::uint64_t kSidebarSearchFocusId = widget_id("shell.sidebar.search");
inline constexpr std::uint64_t kSidebarNewChannelFocusId = widget_id("shell.sidebar.new_channel");
inline constexpr std::uint64_t kSidebarRenameFocusId = widget_id("shell.sidebar.rename");

/// Persistent state for the Chats / Companions / Channels sidebar.
struct ChatSidebarState {
  ScrollState scroll{};
  bool search_open{false};
  TextEditor search_editor{true};
  bool creating_channel{false};
  TextEditor new_channel_editor{true};
  std::array<bool, 6> new_channel_members{true, true, false, true, false, false};
  std::string renaming_conv_id{};
  TextEditor rename_editor{true};
  bool employees_expanded{true};
  bool channels_expanded{true};
  std::array<float, 6> pet_bounces{};
};

/// Callbacks wired from the shell into the Chats sidebar.
struct ChatSidebarCallbacks {
  bool animate_companions{true};
  std::function<void(std::uint64_t)> on_set_focus{};
  std::function<void()> on_after_select{};
  std::function<void()> on_new_chat{};
  std::function<void()> on_submit_new_channel{};
  std::function<void()> on_commit_rename{};
};

/// Return the active TextEditor matching focus_id inside the Chats sidebar, or nullptr.
[[nodiscard]] TextEditor* active_editor(ChatSidebarState& state, std::uint64_t focus_id) noexcept;

/// Render the borderless Chats sidebar directly on outer chrome (`theme.bg`, zero header/row dividers).
void render_chat_sidebar(UiCtx& ctx,
                         AgentBridge& bridge,
                         const AgentSnapshot& snap,
                         Rect area,
                         ChatSidebarState& state,
                         const ChatSidebarCallbacks& cbs);

}  // namespace orangutan::vkui
