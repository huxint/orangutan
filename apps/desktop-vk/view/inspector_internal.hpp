#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/ui_ctx.hpp"
#include "view/inspector.hpp"

namespace orangutan::vkui::inspector_detail {

inline constexpr float kSectionHeaderH = 22.0F;
inline constexpr float kSectionHeaderGap = 6.0F;
inline constexpr float kSectionGap = 18.0F;
inline constexpr float kCardRadius = 10.0F;
inline constexpr float kDiffLineH = 16.0F;

[[nodiscard]] std::string format_duration_ms(std::uint32_t ms);
[[nodiscard]] std::string_view path_basename(std::string_view p) noexcept;
[[nodiscard]] std::string_view path_dirname(std::string_view p) noexcept;
[[nodiscard]] std::vector<std::string_view> split_lines_bounded(std::string_view text, std::size_t max_lines = 10U);
[[nodiscard]] const PendingApprovalView* active_approval_for_chat(const AgentSnapshot& snap) noexcept;
[[nodiscard]] std::size_t count_approvals_for_chat(const AgentSnapshot& snap) noexcept;
[[nodiscard]] std::vector<const ParallelRunView*> collect_chat_team_runs(const AgentSnapshot& snap);
[[nodiscard]] const ParallelRunView* select_inspected_team_run(const AgentSnapshot& snap,
                                                               const InspectorViewState& state);

void draw_inspector_card(UiCtx& ctx, Rect r);
void draw_section_heading(UiCtx& ctx,
                          Rect r,
                          std::string_view title,
                          std::string_view right_meta,
                          Color meta_col,
                          float right_reserve = 0.0F);
void draw_diff_or_output_block(UiCtx& ctx, Rect box, std::string_view text, bool is_diff);
[[nodiscard]] float measure_code_block_h(std::string_view text) noexcept;

float draw_activity_tab(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        InspectorViewState& state,
                        const InspectorCallbacks& cbs,
                        float x,
                        float start_y,
                        float content_w);

float draw_context_tab(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       InspectorViewState& state,
                       const InspectorCallbacks& cbs,
                       float x,
                       float start_y,
                       float content_w);

float draw_members_tab(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       const InspectorViewState& state,
                       const InspectorCallbacks& cbs,
                       float x,
                       float start_y,
                       float content_w);

}  // namespace orangutan::vkui::inspector_detail
