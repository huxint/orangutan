#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "agent_bridge.hpp"
#include "desktop_model.hpp"
#include "markdown_render.hpp"
#include "parallel_run_widget.hpp"
#include "primitives.hpp"
#include "text_editor.hpp"
#include "widgets.hpp"

namespace orangutan::vkui {

/// Stable widget focus ID for the multi-line chat message composer.
inline constexpr std::uint64_t kChatComposerFocusId = widget_id("chat.composer");

/// Stable widget focus ID for the in-chat message search input.
inline constexpr std::uint64_t kChatSearchFocusId = widget_id("chat.search");

/// Persistent view state for the main conversation timeline and composer.
struct ChatViewState {
  ScrollState scroll{.pinned_to_bottom = true};
  TextEditor composer{false};
  TextEditor search_editor{true};
  bool search_open{false};
  std::string replying_to_sender{};
  std::string replying_to_text{};
  std::unordered_set<std::string> expanded_exchanges{};
  std::unordered_map<std::string, ParallelRunUiState> parallel_runs{};
  bool quick_prompt_menu_open{false};
  bool inspector_open{true};
  std::string last_conversation_id{};
  std::array<float, 6> pet_bounces{};
};

/// Host shell callbacks wired into the chat conversation pane.
struct ChatCallbacks {
  std::function<void()> on_toggle_inspector{};
  std::function<void(CompanionId)> on_open_agent{};
  std::function<void(std::uint64_t focus_id)> on_set_focus{};
  bool inspector_open{true};
  bool animate_companions{true};
};

/// Render the 48px docked header, scrollable timeline, compact approval bar, and multi-line composer.
void render_chat_view(UiCtx& ctx,
                      AgentBridge& bridge,
                      const AgentSnapshot& snap,
                      Rect area,
                      ChatViewState& state,
                      md::MarkdownCache& md_cache,
                      const ChatCallbacks& cbs);

/// Return the active TextEditor owned by ChatViewState matching focus_id, or nullptr.
[[nodiscard]] TextEditor* active_editor(ChatViewState& state, std::uint64_t focus_id) noexcept;

/// Submit the current composer text (with optional quote-reply) and reset input state.
void submit_chat_composer(AgentBridge& bridge, ChatViewState& state);

}  // namespace orangutan::vkui
