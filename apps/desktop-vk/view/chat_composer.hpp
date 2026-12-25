#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "view/chat.hpp"

namespace orangutan::vkui {

/// Pre-built starter / quick-prompt suggestion offered in the empty state and composer `+` menu.
struct QuickPromptItem {
  IconKind icon{IconKind::sparkles};
  std::string_view title{};
  std::string_view prompt{};
};

inline constexpr std::array<QuickPromptItem, 4> kChatQuickPrompts{{
    {
        .icon = IconKind::sparkles,
        .title = "Summarize workspace",
        .prompt = "Summarize current workspace status, open coding threads, and test health.",
    },
    {
        .icon = IconKind::git_branch,
        .title = "Review diff & tests",
        .prompt = "Review the most recent changes, check edge cases, and report verification status.",
    },
    {
        .icon = IconKind::split_tasks,
        .title = "Plan parallel tasks",
        .prompt = "Break down our next milestone into clean parallel sub-tasks across the team.",
    },
    {
        .icon = IconKind::shield,
        .title = "Audit permissions",
        .prompt = "Audit pending approvals, active routines, and safety boundaries.",
    },
}};

/// Precomputed vertical geometry for the bottom-pinned chat stack (composer, queued prompts, quote bar, approval).
struct ChatBottomLayout {
  Rect composer_rect{};
  std::optional<Rect> queued_bar_rect{};
  std::optional<Rect> approval_rect{};
  float bottom_stack_top{0.0F};
  bool show_waiting_pill{false};
  bool show_model_chip{false};
  bool show_ctx_ring{false};
  std::string model_chip_text{};
  float editor_left_pad{14.0F};
  float editor_w{80.0F};
  float editor_h{34.0F};
  std::size_t clamped_lines{1U};
  bool has_quote_reply{false};
  float quote_bar_h{0.0F};
  bool has_attachments{false};
  float attachments_bar_h{0.0F};
};

/// Measure the bottom-pinned composer, quote-reply bar, and pending approval gate before timeline layout.
[[nodiscard]] ChatBottomLayout measure_chat_bottom_stack(UiCtx& ctx,
                                                         const AgentSnapshot& snap,
                                                         const ChatViewState& state,
                                                         Rect area,
                                                         float col_x,
                                                         float col_max_w);

/// Render the floating status pill, scroll-to-bottom FAB, approval gate, elevated card composer, and its popovers.
void render_chat_bottom_chrome(UiCtx& ctx,
                               IntentQueue& intents,
                               const AgentSnapshot& snap,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect area,
                               float col_x,
                               float col_max_w,
                               std::string_view active_title,
                               const ChatBottomLayout& layout);

/// True when `raw_input` is a single-token recognized desktop slash command handled by the shell.
[[nodiscard]] bool is_known_slash_command(std::string_view raw_input) noexcept;

}  // namespace orangutan::vkui
