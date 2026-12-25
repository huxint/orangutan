#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "model/types.hpp"
#include "ui/ui_ctx.hpp"
#include "view/parallel_run.hpp"

namespace orangutan::vkui::parallel_run_detail {

inline constexpr float kOuterRadius = 14.0F;
inline constexpr float kInnerRadius = 12.0F;
inline constexpr float kTopHeaderH = 46.0F;
inline constexpr float kBottomStripH = 50.0F;
inline constexpr float kInnerInsetX = 0.0F;
inline constexpr float kCanvasPadTop = 14.0F;
inline constexpr float kCanvasPadBottom = 14.0F;

inline constexpr float kElbowRadius = 6.0F;
inline constexpr float kElbowStroke = 1.35F;

inline constexpr float kSplitRowH = 24.0F;
inline constexpr float kBranchHeaderH = 28.0F;
inline constexpr float kBranchHeaderNamedH = 38.0F;
inline constexpr float kSummaryRowH = 24.0F;
inline constexpr float kStepRowH = 25.0F;
inline constexpr float kApprovalStepRowH = 32.0F;
inline constexpr float kBranchGap = 8.0F;
inline constexpr float kAutoCollapseDelaySec = 0.85F;

inline constexpr float kDenyBtnW = 52.0F;
inline constexpr float kApproveBtnW = 70.0F;
inline constexpr float kInlineBtnH = 24.0F;
inline constexpr float kInlineBtnGap = 6.0F;

struct TreeMetrics {
  bool compact{false};
  float canvas_pad_x{16.0F};
  float level0_icon_off{7.0F};
  float level0_text_off{20.0F};
  float level1_arm_end{22.0F};
  float level1_mark_off{31.0F};
  float level1_mascot_off{50.0F};
  float level1_title_off{64.0F};
  float level2_arm_end{46.0F};
  float level2_icon_off{55.0F};
  float level2_text_off{68.0F};
};

struct ReplayTimeline {
  float first_branch_start{1.4F};
  float writing_start{8.6F};
  float done_start{11.2F};
  float end_time{12.4F};
};

struct ResolvedStep {
  std::string_view label{};
  RunStepStatus status{RunStepStatus::done};
  RunStepIcon icon{RunStepIcon::search};
  const PendingApprovalView* approval{nullptr};
};

struct ResolvedBranch {
  const ParallelRunBranch* source{nullptr};
  std::size_t source_index{0U};
  RunStepStatus status{RunStepStatus::done};
  float elapsed_sec{0.0F};
  bool expanded{false};
  bool just_finished{false};
  std::vector<ResolvedStep> steps{};
};

struct ResolvedRunFrame {
  std::string phase{"done"};
  std::size_t working_count{0U};
  float display_elapsed_sec{0.0F};
  std::uint32_t display_tools{0U};
  std::uint64_t display_tokens{0U};
  bool show_split_line{false};
  bool show_planning_hint{false};
  std::vector<ResolvedBranch> branches{};
  bool show_answer{false};
  bool answer_writing{false};
  std::size_t visible_answer_points{0U};
};

struct BranchLayout {
  std::uint64_t branch_hash{0ULL};
  float y_offset{0.0F};
  float header_h{kBranchHeaderH};
  float collapsed_h{0.0F};
  float expanded_h{0.0F};
  float body_h{0.0F};
  float expand_t{0.0F};
  bool show_summary{false};
  std::vector<float> step_heights{};
  std::vector<bool> step_buttons_wrapped{};
};

struct CardLayout {
  std::uint64_t run_hash{0ULL};
  float canvas_w{0.0F};
  float inner_w{0.0F};
  float query_h{20.0F};
  float split_y{0.0F};
  std::vector<BranchLayout> branches{};
  float answer_top_y{0.0F};
  float answer_y{0.0F};
  float answer_t{0.0F};
  float answer_full_h{0.0F};
  float answer_visible_h{0.0F};
  float answer_lead_h{0.0F};
  std::vector<float> answer_point_heights{};
  std::vector<float> answer_point_ts{};
  float canvas_h{0.0F};
  float total_h{0.0F};
};

[[nodiscard]] constexpr TreeMetrics tree_metrics_for_width(float width) noexcept {
  if (width < 460.0F) {
    return TreeMetrics{
        .compact = true,
        .canvas_pad_x = 10.0F,
        .level0_icon_off = 6.0F,
        .level0_text_off = 17.0F,
        .level1_arm_end = 16.0F,
        .level1_mark_off = 24.0F,
        .level1_mascot_off = 40.0F,
        .level1_title_off = 52.0F,
        .level2_arm_end = 35.0F,
        .level2_icon_off = 43.0F,
        .level2_text_off = 55.0F,
    };
  }
  return TreeMetrics{};
}

[[nodiscard]] std::uint64_t parallel_run_hash(const ParallelRunView& run) noexcept;
[[nodiscard]] std::uint64_t
parallel_branch_hash(std::uint64_t run_hash, const ParallelRunBranch& branch, std::size_t source_index) noexcept;

[[nodiscard]] ReplayTimeline compute_replay_timeline(const ParallelRunView& run) noexcept;
[[nodiscard]] ResolvedRunFrame resolve_run_frame(const ParallelRunView& run, const ParallelRunUiState& ui_state);
[[nodiscard]] CardLayout compute_card_layout(FontAtlas& atlas,
                                             MotionStore* motion,
                                             const ParallelRunView& run,
                                             const ParallelRunUiState& ui_state,
                                             const ResolvedRunFrame& frame,
                                             float width);

[[nodiscard]] Color faint_ink(const Theme& th) noexcept;
[[nodiscard]] Color connector_color(const Theme& th, Color surface_bg, RunStepStatus status) noexcept;
[[nodiscard]] IconKind step_icon_kind(RunStepIcon icon) noexcept;
[[nodiscard]] IconKind step_icon_for_status(RunStepIcon icon, RunStepStatus status) noexcept;
[[nodiscard]] Color step_icon_color(const Theme& th, RunStepStatus status, RunStepIcon icon) noexcept;
[[nodiscard]] std::string format_elapsed(float sec);

void draw_tree_elbow(DrawList& dl,
                     float x0,
                     float y0,
                     float x1,
                     float y1,
                     Color col,
                     float r = kElbowRadius,
                     float thick = kElbowStroke);
void draw_spinner_arc(DrawList& dl, float cx, float cy, float radius, Color col, float time_sec, float thick = 1.45F);
void draw_shimmer_text(UiCtx& ctx,
                       float x,
                       float box_y,
                       float box_h,
                       std::string_view text,
                       float font_size,
                       FontStyle style,
                       float max_width,
                       Color base_col,
                       Color highlight_col);
void draw_branch_status_mark(UiCtx& ctx, float cx, float cy, RunStepStatus status, bool animate);

}  // namespace orangutan::vkui::parallel_run_detail
