#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "model/agent_bridge.hpp"
#include "model/intents.hpp"
#include "model/prefs.hpp"
#include "view/nav.hpp"

namespace orangutan::vkui {

/// Shell-owned side-effect boundary injected into `dispatch_intent()`.
struct DispatchContext {
  AgentBridge& bridge;
  DesktopPreferences& prefs;
  std::function<void()> mark_prefs_dirty{};
  std::function<void(std::string)> show_toast{};
  std::function<void(std::string, std::string, std::function<void()>)> show_action_toast{};
  std::function<void(NavView)> set_view{};
  std::function<void(std::uint64_t)> set_focus{};
  std::function<void()> converge_chat_reveals{};
  std::function<void(const std::string&)> open_workspace_file{};
};

/// Execute a single declarative UI intent against `AgentBridge` and shell state.
void dispatch_intent(const DesktopIntent& intent, DispatchContext& ctx);

}  // namespace orangutan::vkui
