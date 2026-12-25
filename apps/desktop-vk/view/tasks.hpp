#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "doc/markdown_render.hpp"
#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

/// Persistent UI state for the Multi-Agent Tasks & Coding Threads full-page view.
struct TasksViewState {
  ScrollState scroll{};
  ScrollState detail_scroll{};
  int filter_idx{0};
  std::string selected_thread_id{};
  bool creating_task{false};
  TextEditor new_task_title{true};
  float split_ratio{0.38F};
  std::unordered_map<std::string, bool> trace_expanded{};
  std::uint64_t last_pruned_revision{0U};
  md::DocInteractionState detail_md_state{};

  /// Return the active Markdown table filter TextEditor matching focus_id, or nullptr.
  [[nodiscard]] TextEditor* active_filter_editor(std::uint64_t focus_id) noexcept {
    return detail_md_state.active_filter_editor(focus_id);
  }
};

/// Render the split-pane Multi-Agent Tasks & Coding Threads board with approval guard and Markdown detail.
void render_tasks_view(UiCtx& ctx,
                       IntentQueue& intents,
                       const AgentSnapshot& snap,
                       Rect area,
                       TasksViewState& state,
                       md::MarkdownCache& md_cache,
                       const std::function<void(const std::string&)>& on_open_conversation,
                       const std::function<void(std::uint64_t)>& on_set_focus,
                       const std::function<void(std::string_view)>& on_prefill_prompt = {});

/// Return the active TextEditor matching focus_id in the Tasks view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(TasksViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
