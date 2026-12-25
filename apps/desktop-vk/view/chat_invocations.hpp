#pragma once

#include <cstddef>
#include <cstdint>

#include "view/chat.hpp"

namespace orangutan::vkui {

/// Fixed height of the compact Agent Team run strip embedded in the chat timeline.
inline constexpr float kTeamStripHeight = 56.0F;

/// True for lightweight collapsible timeline invocation entries (peer calls, routines, audits, tools).
[[nodiscard]] constexpr bool is_compact_invocation(ChatItemKind kind) noexcept {
  return kind == ChatItemKind::peer_message || kind == ChatItemKind::routine_trigger ||
         kind == ChatItemKind::agenda_turn || kind == ChatItemKind::tool_trace;
}

/// Measure a collapsible timeline invocation row, reusing cached expanded height across unchanged frames.
[[nodiscard]] float measure_invocation_height(FontAtlas& atlas,
                                              const ChatMessage& msg,
                                              MessageRender& cache,
                                              float card_w,
                                              bool expanded,
                                              std::uint64_t bridge_revision);

/// Render a centered collapsible invocation trigger and its optional expanded detail/diff card.
void draw_invocation_row(UiCtx& ctx,
                         const AgentSnapshot& snap,
                         ChatViewState& state,
                         std::size_t msg_index,
                         Rect area,
                         bool allow_ambient_anim);

/// Render the clickable compact Agent Team run strip that opens the right inspector Activity tab.
void draw_compact_team_run_strip(UiCtx& ctx,
                                 const ParallelRunView& pr,
                                 Rect card,
                                 const ChatCallbacks& cbs,
                                 bool allow_ambient_anim);

/// Measure the permission approval banner height including optional redacted command/diff preview.
[[nodiscard]] float measure_approval_banner_h(const PendingApprovalView& appr, bool expanded) noexcept;

/// Render the interactive permission approval banner with expandable redacted diff/command preview.
void draw_approval_banner(UiCtx& ctx,
                          IntentQueue& intents,
                          const AgentSnapshot& snap,
                          const PendingApprovalView& appr,
                          ChatViewState& state,
                          Rect r,
                          bool allow_ambient_anim);

}  // namespace orangutan::vkui
