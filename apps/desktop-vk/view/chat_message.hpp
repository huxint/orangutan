#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "view/chat.hpp"

namespace orangutan::vkui {

/// Pre-measured timeline row geometry referencing an immutable `ChatMessage` and cached Markdown layout.
struct MeasuredItem {
  std::size_t msg_index{0U};
  const ChatMessage* msg{nullptr};
  MessageRender* cached_md{nullptr};
  const QuoteLayout* quote{nullptr};
  float date_h{0.0F};
  float content_y{0.0F};
  float content_h{0.0F};
  float bubble_w{0.0F};
  float bubble_h{0.0F};
  float card_w{0.0F};
  float card_h{0.0F};
  bool stream_snapped{false};
};

/// Deferred floating hover action bar rendered above all timeline bubbles within the timeline clip.
struct PendingHoverBar {
  std::size_t msg_index{0U};
  const ChatMessage* msg{nullptr};
  Rect bubble{};
  Rect bar_rect{};
  float alpha{1.0F};
  std::uint64_t msg_hash{0ULL};
  bool can_regenerate{false};
};

[[nodiscard]] std::string speaker_display_name(const AgentSnapshot& snap, CompanionId speaker);
[[nodiscard]] MascotAppearance speaker_appearance(const AgentSnapshot& snap, CompanionId speaker) noexcept;
[[nodiscard]] std::string collapse_preview_line(std::string_view text, std::size_t max_bytes = 140U);
[[nodiscard]] std::string format_telemetry(const ChatMessage& msg);
[[nodiscard]] Color faint_text_color(const Theme& th) noexcept;
[[nodiscard]] bool matches_search(const AgentSnapshot& snap, const ChatMessage& msg, std::string_view query);

void trigger_copy(const std::function<void(std::string_view)>& copy_cb,
                  const std::function<void(std::string)>& toast_cb,
                  std::string_view text,
                  std::string_view toast_msg);

/// Measure a user or assistant timeline message and update its cached Markdown / quote layout.
[[nodiscard]] MeasuredItem measure_chat_message_item(FontAtlas& atlas,
                                                     MotionStore* motion,
                                                     md::MarkdownCache& md_cache,
                                                     const md::MarkdownStyle& agent_md_style,
                                                     const md::MarkdownStyle& user_md_style,
                                                     const ChatMessage& msg,
                                                     std::size_t msg_index,
                                                     ChatViewState& state,
                                                     float col_w,
                                                     float time_sec,
                                                     MessageDetails message_details,
                                                     std::uint64_t bridge_revision);

/// Render a right-aligned user chat message bubble with attachments, quote card, copy button, and context menu.
void draw_user_message(UiCtx& ctx,
                       IntentQueue& intents,
                       const AgentSnapshot& snap,
                       ChatViewState& state,
                       const ChatCallbacks& cbs,
                       const MeasuredItem& item,
                       const md::MarkdownStyle& user_md_style,
                       float col_x,
                       float col_max_w,
                       float screen_y,
                       std::int64_t now_ms);

/// Render an assistant message with avatar, header, natively embedded Markdown, reactions, and hover bar registration.
void draw_agent_message(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        ChatViewState& state,
                        const ChatCallbacks& cbs,
                        const MeasuredItem& item,
                        const md::MarkdownStyle& agent_md_style,
                        Rect area,
                        float col_x,
                        float col_max_w,
                        float screen_y,
                        float min_hover_bar_y,
                        std::int64_t now_ms,
                        std::string_view latest_assistant_id,
                        bool allow_ambient_anim,
                        std::vector<PendingHoverBar>& pending_hover_bars);

/// Render a deferred floating hover reaction & action bar above timeline messages.
void draw_floating_hover_bar(UiCtx& ctx,
                             IntentQueue& intents,
                             const AgentSnapshot& snap,
                             ChatViewState& state,
                             const ChatCallbacks& cbs,
                             const PendingHoverBar& bar);

/// Render the centered empty-conversation hero or empty search-filter state.
void draw_empty_timeline_state(UiCtx& ctx,
                               const AgentSnapshot& snap,
                               const ConversationSummary* active_conv,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect timeline_rect,
                               CompanionMood effective_mood,
                               bool allow_ambient_anim,
                               bool is_search_empty);

}  // namespace orangutan::vkui
