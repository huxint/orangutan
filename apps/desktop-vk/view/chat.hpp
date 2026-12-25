#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "doc/markdown_render.hpp"
#include "model/intents.hpp"
#include "model/prefs.hpp"
#include "model/types.hpp"
#include "ui/primitives.hpp"
#include "ui/stream_reveal.hpp"
#include "ui/text_editor.hpp"
#include "ui/widgets.hpp"

namespace orangutan::vkui {

/// Stable widget focus ID for the multi-line chat message composer.
inline constexpr std::uint64_t kChatComposerFocusId = widget_id("chat.composer");

/// Stable widget focus ID for the in-chat message search input.
inline constexpr std::uint64_t kChatSearchFocusId = widget_id("chat.search");

/// Cached wrapped quote-reply preview embedded inside a timeline message.
struct QuoteLayout {
  float width{0.0F};
  float height{0.0F};
  std::vector<WrappedLine> lines{};
};

/// Per-message cached incremental Markdown parse, layout tree, and interactive block state.
struct MessageRender {
  bool parsed{false};
  std::uint64_t bridge_revision{0};
  std::uint64_t text_hash{0};
  std::size_t text_size{0};
  bool was_streaming{false};
  std::uint64_t style_hash{0};
  float width{0.0F};
  std::uint64_t applied_epoch{0};
  md::Document doc{};
  md::DocLayout layout{};
  StreamRevealTracker reveal{};
  md::DocInteractionState doc_state{};

  std::uint64_t quote_hash{0};
  float quote_max_w{0.0F};
  QuoteLayout quote_layout{};

  float cached_card_w{0.0F};
  float cached_card_h{0.0F};
  std::uint64_t cached_card_revision{0};
  bool cached_card_expanded{false};
  bool cached_card_valid{false};
};

/// Stable widget focus ID for the attach-file search popover input.
inline constexpr std::uint64_t kChatAttachSearchFocusId = widget_id("chat.attach.search");

/// Per-conversation draft state preserved across conversation switches.
struct ConversationDraft {
  std::string text{};
  std::vector<std::string> attached_files{};
  std::string replying_to_sender{};
  std::string replying_to_text{};
};

/// Saved vertical scroll position for a conversation timeline.
struct SavedScrollPos {
  float scroll_y{0.0F};
  bool pinned_to_bottom{true};
};

/// Persistent view state for the main conversation timeline and composer.
struct ChatViewState {
  ScrollState scroll{.pinned_to_bottom = true};
  ScrollState model_menu_scroll{};
  TextEditor composer{false};
  TextEditor search_editor{true};
  TextEditor attach_search_editor{true};
  bool search_open{false};
  std::string replying_to_sender{};
  std::string replying_to_text{};
  std::vector<std::string> attached_files{};
  std::unordered_map<std::string, ConversationDraft> drafts{};
  std::unordered_map<std::string, SavedScrollPos> saved_scrolls{};
  std::unordered_set<std::string> saved_memory_msgs{};
  std::unordered_set<std::string> expanded_exchanges{};
  std::unordered_map<std::string, MessageRender> msg_cache{};
  bool quick_prompt_menu_open{false};
  int quick_menu_tab{0};
  bool model_menu_open{false};
  bool approval_preview_expanded{false};
  bool inspector_open{true};
  bool reduce_motion{false};
  bool celebrating_active{false};
  float celebrating_start_sec{0.0F};
  float last_col_w{0.0F};
  std::string last_conversation_id{};
  std::string scroll_anchor_id{};
  float scroll_anchor_rel_y{0.0F};
  float scroll_anchor_ratio{0.0F};
  bool scroll_anchor_by_ratio{false};
  std::array<float, kMascotShapeCount> pet_bounces{};

  /// Return the active Markdown table filter TextEditor matching focus_id across cached messages, or nullptr.
  [[nodiscard]] TextEditor* active_filter_editor(std::uint64_t focus_id) noexcept;
};

/// Host shell callbacks wired into the chat conversation pane.
struct ChatCallbacks {
  std::function<void()> on_toggle_sidebar{};
  std::function<void()> on_toggle_inspector{};
  std::function<void(const std::string& run_id)> on_inspect_team_run{};
  std::function<void(CompanionId)> on_open_agent{};
  std::function<void(std::uint64_t focus_id)> on_set_focus{};
  std::function<void(std::string_view highlight_id)> on_open_model_settings{};
  std::function<void(std::string_view slash_cmd)> on_run_slash_command{};
  bool show_sidebar_toggle{false};
  bool sidebar_open{true};
  bool inspector_open{true};
  bool has_active_team{false};
  bool animate_companions{true};
  bool code_line_numbers{true};
  bool collapse_long_code{true};
  SendKey send_key{SendKey::enter};
  StreamRevealStyle stream_reveal{StreamRevealStyle::blur_in};
  MessageDetails message_details{MessageDetails::hover};
  float stable_chat_w{0.0F};            ///< Settled target chat pane width to prevent glide re-wrap storms.
  float header_right_inset{0.0F};       ///< Reserved top-right header width for integrated OS window controls.
  std::uint64_t bridge_revision{0ULL};  ///< Current bridge snapshot revision to skip redundant message re-hashing.
};

/// Immediately converge all active streaming text reveals (e.g. on Stop/Cancel or Reduce Motion).
void converge_chat_reveals(ChatViewState& state) noexcept;

/// Mark cached streaming text reveals detached so returning to Chats settles accumulated history crisply.
void detach_chat_reveals(ChatViewState& state) noexcept;

/// Render the 46px docked header, scrollable timeline, compact approval bar, and multi-line composer.
void render_chat_view(UiCtx& ctx,
                      IntentQueue& intents,
                      const AgentSnapshot& snap,
                      Rect area,
                      ChatViewState& state,
                      md::MarkdownCache& md_cache,
                      const ChatCallbacks& cbs);

/// Return the active TextEditor owned by ChatViewState matching focus_id, or nullptr.
[[nodiscard]] TextEditor* active_editor(ChatViewState& state, std::uint64_t focus_id) noexcept;

/// Build a `SendMessageIntent` from the current composer draft and clear input state, or `std::nullopt` if empty/busy.
[[nodiscard]] std::optional<SendMessageIntent> take_chat_composer_submission(ChatViewState& state, bool busy);

}  // namespace orangutan::vkui
