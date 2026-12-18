#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "doc/markdown_render.hpp"
#include "model/agent_bridge.hpp"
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
};

/// Render the full-page SQLite FTS5 Memory & Handbook notes view.
void render_memory_view(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        Rect area,
                        MemoryViewState& state,
                        md::MarkdownCache& md_cache,
                        std::function<void(std::uint64_t)> on_set_focus);

/// Return the active TextEditor matching focus_id in the Memory view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(MemoryViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
