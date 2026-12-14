#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

#include "agent_bridge.hpp"
#include "desktop_model.hpp"
#include "markdown_render.hpp"
#include "primitives.hpp"
#include "text_editor.hpp"
#include "widgets.hpp"

namespace orangutan::vkui {

/// Persistent UI state for the Agents Team Studio full-page master-detail view.
struct AgentsViewState {
  ScrollState scroll{};
  ScrollState list_scroll{};
  CompanionId selected_agent{CompanionId::oran};
  float left_width{248.0F};
  std::optional<CompanionId> editing_agent{};
  TextEditor handbook_editor{false};
  int editing_model_idx{0};
  ReasoningEffort editing_effort{ReasoningEffort::high};
  float pet_bounces[6]{};
};

/// Render the full-page Agents Team Studio (animated 2D mascots, status, inline configuration).
void render_agents_view(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        Rect area,
                        AgentsViewState& state,
                        std::function<void(CompanionId)> on_open_agent_dm,
                        std::function<void(std::uint64_t)> on_set_focus,
                        std::function<void()> on_open_model_defaults = {});

/// Return the active TextEditor matching focus_id in the Agents view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(AgentsViewState& state, std::uint64_t focus_id);

/// Persistent UI state for the Multi-Agent Tasks & Coding Threads full-page view.
struct TasksViewState {
  ScrollState scroll{};
  ScrollState detail_scroll{};
  int filter_idx{0};
  std::string selected_thread_id{};
  bool creating_task{false};
  TextEditor new_task_title{true};
  CompanionId new_task_assignee{CompanionId::scout};
  float split_ratio{0.38F};
  std::unordered_map<std::string, bool> trace_expanded{};
  md::DocInteractionState detail_md_state{};
};

/// Render the split-pane Multi-Agent Tasks & Coding Threads board with approval guard and Markdown detail.
void render_tasks_view(UiCtx& ctx,
                       AgentBridge& bridge,
                       const AgentSnapshot& snap,
                       Rect area,
                       TasksViewState& state,
                       md::MarkdownCache& md_cache,
                       std::function<void(const std::string&)> on_open_conversation,
                       std::function<void(std::uint64_t)> on_set_focus);

/// Return the active TextEditor matching focus_id in the Tasks view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(TasksViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
