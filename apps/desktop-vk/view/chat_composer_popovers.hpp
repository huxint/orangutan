#pragma once

#include <optional>
#include <string>

#include "view/chat_composer.hpp"

namespace orangutan::vkui {

/// Effective model and reasoning-effort target for the active conversation (global default or DM override).
struct ActiveModelSpec {
  std::string model{};
  ReasoningEffort effort{ReasoningEffort::high};
  std::optional<CompanionId> dm_companion{};
};

/// Resolve the active model and reasoning effort for the currently selected conversation.
[[nodiscard]] ActiveModelSpec resolve_active_model_spec(const AgentSnapshot& snap);

/// Render the inline `/` slash-command and `@` specialist/file autocomplete popover above the composer.
void draw_composer_autocomplete_popover(UiCtx& ctx,
                                        IntentQueue& intents,
                                        const AgentSnapshot& snap,
                                        ChatViewState& state,
                                        const ChatCallbacks& cbs,
                                        Rect composer_rect,
                                        float bottom_stack_top);

/// Render the `+` Prompts & Attach File popover (blocking bleed when open and suppressing hits while fading out).
void draw_quick_prompt_popover(UiCtx& ctx,
                               IntentQueue& intents,
                               const AgentSnapshot& snap,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect plus_btn_rect,
                               Rect area,
                               float open_t);

/// Render the scrollable Model & Reasoning Effort popover (suppressing hits while fading out and blocking bleed).
void draw_composer_model_popover(UiCtx& ctx,
                                 IntentQueue& intents,
                                 const AgentSnapshot& snap,
                                 ChatViewState& state,
                                 const ChatCallbacks& cbs,
                                 Rect chip_rect,
                                 Rect area,
                                 float open_t);

}  // namespace orangutan::vkui
