#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "doc/markdown_render.hpp"
#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

/// Persistent UI state for the Memory & Handbook full-page view.
struct MemoryViewState {
  ScrollState scroll{};
  ScrollState list_scroll{};
  int scope_filter{0};
  TextEditor search_editor{true};
  bool creating_note{false};
  std::string editing_note_id{};
  std::string editing_original_scope{};
  TextEditor title_editor{true};
  TextEditor body_editor{false};
  int new_scope_idx{0};
  float left_width{280.0F};
  std::string selected_note_id{};
  md::DocInteractionState md_state{};

  /// Return the active Markdown table filter TextEditor matching focus_id, or nullptr.
  [[nodiscard]] TextEditor* active_filter_editor(std::uint64_t focus_id) noexcept {
    return creating_note ? nullptr : md_state.active_filter_editor(focus_id);
  }
};

/// Render the full-page SQLite FTS5 Memory & Handbook notes view.
void render_memory_view(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        Rect area,
                        MemoryViewState& state,
                        md::MarkdownCache& md_cache,
                        const std::function<void(std::uint64_t)>& on_set_focus,
                        const std::function<void(std::string_view)>& on_prefill_prompt = {});

/// Return the active TextEditor matching focus_id in the Memory view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(MemoryViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
