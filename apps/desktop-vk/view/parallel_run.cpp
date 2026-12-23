#include "view/parallel_run.hpp"
#include "view/draw.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace orangutan::vkui {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

constexpr float kOuterRadius = 14.0F;
constexpr float kInnerRadius = 12.0F;
constexpr float kTopHeaderH = 46.0F;
constexpr float kBottomStripH = 50.0F;
constexpr float kInnerInsetX = 0.0F;
constexpr float kCanvasPadTop = 14.0F;
constexpr float kCanvasPadBottom = 14.0F;

constexpr float kElbowRadius = 6.0F;
constexpr float kElbowStroke = 1.35F;

constexpr float kSplitRowH = 24.0F;
constexpr float kBranchHeaderH = 28.0F;
constexpr float kBranchHeaderNamedH = 38.0F;
constexpr float kSummaryRowH = 24.0F;
constexpr float kStepRowH = 25.0F;
constexpr float kApprovalStepRowH = 32.0F;
constexpr float kBranchGap = 8.0F;
constexpr float kAutoCollapseDelaySec = 0.85F;

constexpr float kDenyBtnW = 52.0F;
constexpr float kApproveBtnW = 70.0F;
constexpr float kInlineBtnH = 24.0F;
constexpr float kInlineBtnGap = 6.0F;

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

[[nodiscard]] std::uint64_t parallel_run_hash(const ParallelRunView& run) noexcept {
  const std::string_view key = !run.id.empty()
                                   ? std::string_view{run.id}
                                   : (!run.title.empty() ? std::string_view{run.title} : std::string_view{run.query});
  return widget_id(key);
}

[[nodiscard]] std::uint64_t
parallel_branch_hash(std::uint64_t run_hash, const ParallelRunBranch& branch, std::size_t fallback_index) noexcept {
  const std::uint64_t bid = !branch.id.empty() ? widget_id(branch.id) : static_cast<std::uint64_t>(fallback_index + 1U);
  return hash_mix(run_hash, bid);
}

[[nodiscard]] float
eval_spring(MotionStore* motion, std::uint64_t id, float target, SpringPreset preset = kSpringCrisp) noexcept {
  return motion != nullptr ? motion->spring(id, target, preset, true) : target;
}

// Single tonal layer: header and telemetry strip sit directly on the chat sheet; only the execution tree is recessed.
[[nodiscard]] Color outer_shell_bg(const Theme& th) noexcept {
  return th.surface;
}

[[nodiscard]] Color inner_canvas_bg(const Theme& th) noexcept {
  return th.panel;
}

[[nodiscard]] Color faint_ink(const Theme& th) noexcept {
  return lerp_color(th.muted, th.surface, th.dark ? 0.22F : 0.16F);
}

[[nodiscard]] Color accent_pill_fg(const Theme& th) noexcept {
  return th.subtext;
}

[[nodiscard]] Color semantic_color(const Theme& th, RunStepStatus status) noexcept {
  switch (status) {
    case RunStepStatus::done:
      return th.green;
    case RunStepStatus::running:
      return th.blue;
    case RunStepStatus::retrying:
    case RunStepStatus::waiting_approval:
      return th.amber;
    case RunStepStatus::failed:
      return th.red;
    case RunStepStatus::pending:
      return th.line_strong;
  }
  return th.line_strong;
}

/// Returns an opaque blended connector color so overlapping line/arc caps never double-darken.
[[nodiscard]] Color connector_color(const Theme& th, Color surface_bg, RunStepStatus status) noexcept {
  if (status == RunStepStatus::pending) {
    return lerp_color(surface_bg, th.line_strong, th.dark ? 0.65F : 0.72F);
  }
  const Color base = semantic_color(th, status);
  return lerp_color(surface_bg, base, th.dark ? 0.56F : 0.50F);
}

[[nodiscard]] IconKind step_icon_kind(RunStepIcon icon) noexcept {
  switch (icon) {
    case RunStepIcon::search:
      return IconKind::search;
    case RunStepIcon::file:
      return IconKind::file_code;
    case RunStepIcon::terminal:
      return IconKind::terminal;
    case RunStepIcon::sliders:
      return IconKind::sliders;
    case RunStepIcon::retry:
      return IconKind::refresh;
    case RunStepIcon::shield:
      return IconKind::shield;
    case RunStepIcon::check:
      return IconKind::check;
    case RunStepIcon::chart:
      return IconKind::rail_usage;
  }
  return IconKind::search;
}

[[nodiscard]] IconKind step_icon_for_status(RunStepIcon icon, RunStepStatus status) noexcept {
  if (status == RunStepStatus::waiting_approval) {
    return IconKind::alert_circle;
  }
  if (status == RunStepStatus::failed) {
    return IconKind::close;
  }
  return step_icon_kind(icon);
}

[[nodiscard]] CompanionMood branch_mood(RunStepStatus status, bool just_finished) noexcept {
  if (just_finished) {
    return CompanionMood::celebrating;
  }
  switch (status) {
    case RunStepStatus::running:
    case RunStepStatus::retrying:
      return CompanionMood::working;
    case RunStepStatus::waiting_approval:
      return CompanionMood::guarding;
    case RunStepStatus::pending:
      return CompanionMood::thinking;
    case RunStepStatus::done:
    case RunStepStatus::failed:
      return CompanionMood::idle;
  }
  return CompanionMood::idle;
}

[[nodiscard]] std::string format_elapsed(float sec) {
  const float clamped = std::max(0.0F, sec);
  return std::format("{:.1f}s", clamped);
}

[[nodiscard]] std::string format_tokens_short(std::uint64_t tokens) {
  if (tokens >= 1'000'000ULL) {
    return std::format("{:.1f}m", static_cast<double>(tokens) / 1'000'000.0);
  }
  if (tokens >= 1'000ULL) {
    return std::format("{:.1f}k", static_cast<double>(tokens) / 1'000.0);
  }
  return std::format("{}", tokens);
}

/// Draws a precision rounded-elbow connector from vertical spine (x0, y0) curving into (x1, y1).
void draw_tree_elbow(DrawList& dl,
                     float x0,
                     float y0,
                     float x1,
                     float y1,
                     Color col,
                     float r = kElbowRadius,
                     float thick = kElbowStroke) {
  const float sx = std::floor(x0) + 0.5F;
  const float sy0 = std::floor(y0) + 0.5F;
  const float sy1 = std::floor(y1) + 0.5F;
  const float ex = std::floor(x1) + 0.5F;
  const float dy = std::max(0.0F, sy1 - sy0);
  const float dx = std::max(0.0F, ex - sx);
  const float rad = std::min({r, dy, dx});

  if (sy1 - rad > sy0 + 0.25F) {
    dl.line(sx, sy0, sx, sy1 - rad, thick, col);
  }
  if (rad > 0.5F) {
    // Screen +Y points down: angle pi = (-r, 0) left tangent, pi/2 = (0, +r) bottom tangent.
    dl.arc(sx + rad, sy1 - rad, rad, kPi * 0.5F, kPi * 0.5F, thick, col);
  }
  if (ex > sx + rad + 0.25F) {
    dl.line(sx + rad, sy1, ex, sy1, thick, col);
  }
}

/// Draws a concentric 60fps SDF spinner arc aligned identically with its background track ring.
void draw_spinner_arc(DrawList& dl, float cx, float cy, float radius, Color col, float time_sec, float thick = 1.45F) {
  dl.ring(cx, cy, radius + thick * 0.5F, thick, col.with_alpha(0.20F));
  dl.arc(cx, cy, radius, -kPi * 0.5F + time_sec * 4.6F, 3.9F, thick, col);
}

/// Draws muted text overlaid with a zero-shader clip-masked 60fps horizontal highlight shimmer sweep.
void draw_shimmer_text(UiCtx& ctx,
                       float x,
                       float box_y,
                       float box_h,
                       std::string_view text,
                       float font_size,
                       FontStyle style,
                       float max_width,
                       Color base_col,
                       Color highlight_col) {
  const float text_w = std::min(max_width, ctx.atlas.measure_text(text, font_size, style));
  ctx.atlas.draw_text_centered_y(ctx.dl, x, box_y, box_h, text, font_size, base_col, style, max_width, true);
  if (text_w <= 4.0F) {
    return;
  }

  const float sweep = std::fmod(ctx.time_sec * 120.0F, text_w + 90.0F) - 45.0F;
  const Color mid_col = lerp_color(base_col, highlight_col, 0.52F);

  ctx.dl.push_clip(Rect{x + sweep - 10.0F, box_y - 2.0F, 64.0F, box_h + 4.0F});
  ctx.atlas.draw_text_centered_y(ctx.dl, x, box_y, box_h, text, font_size, mid_col, style, max_width, true);
  ctx.dl.pop_clip();

  ctx.dl.push_clip(Rect{x + sweep, box_y - 2.0F, 36.0F, box_h + 4.0F});
  ctx.atlas.draw_text_centered_y(ctx.dl, x, box_y, box_h, text, font_size, highlight_col, style, max_width, true);
  ctx.dl.pop_clip();
}

void draw_branch_status_mark(UiCtx& ctx, float cx, float cy, RunStepStatus status, bool animate) {
  const Theme& th = ctx.theme;
  switch (status) {
    case RunStepStatus::done:
      ctx.dl.circle(cx, cy, 6.5F, th.green);
      ctx.dl.icon(IconKind::check, cx, cy, 8.2F, hex(0xFFFFFF), 1.55F);
      break;
    case RunStepStatus::running:
      draw_spinner_arc(ctx.dl, cx, cy, 5.8F, th.blue, animate ? ctx.time_sec : 0.0F);
      break;
    case RunStepStatus::retrying:
      draw_spinner_arc(ctx.dl, cx, cy, 5.8F, th.amber, animate ? ctx.time_sec : 0.0F);
      break;
    case RunStepStatus::waiting_approval:
      ctx.dl.circle(cx, cy, 7.2F, th.amber_soft, th.amber.with_alpha(th.dark ? 0.58F : 0.45F), 1.0F);
      ctx.dl.icon(IconKind::shield, cx, cy, 9.2F, th.amber, 1.35F);
      break;
    case RunStepStatus::failed:
      ctx.dl.circle(cx, cy, 6.5F, th.red);
      ctx.dl.icon(IconKind::close, cx, cy, 7.4F, hex(0xFFFFFF), 1.55F);
      break;
    case RunStepStatus::pending:
      ctx.dl.ring(cx, cy, 5.8F, 1.35F, th.line_strong);
      break;
  }
}

void draw_status_pill(UiCtx& ctx, float right_x, float center_y, std::string_view phase, std::size_t working_count) {
  const Theme& th = ctx.theme;
  std::string label;
  Color bg = th.accent_soft;
  Color fg = accent_pill_fg(th);
  Color dot_col = th.accent;
  bool use_check = false;
  bool pulse_dot = false;

  if (phase == "done") {
    label = "Done";
    bg = th.green_soft;
    fg = th.green;
    use_check = true;
  } else if (phase == "waiting") {
    label = "Waiting";
    bg = th.amber_soft;
    fg = th.amber;
    dot_col = th.amber;
    pulse_dot = true;
  } else if (phase == "planning") {
    label = "Planning";
    dot_col = th.dark ? th.blue : th.accent;
    pulse_dot = true;
  } else if (phase == "writing") {
    label = "Writing";
    dot_col = th.dark ? th.blue : th.accent;
    pulse_dot = true;
  } else {
    const std::size_t n = std::max<std::size_t>(1U, working_count);
    label = std::format("{} working", n);
    dot_col = th.dark ? th.blue : th.accent;
    pulse_dot = true;
  }

  constexpr float kPillH = 24.0F;
  const float text_w = ctx.atlas.measure_text(label, type::label, FontStyle::medium);
  const float lead_w = use_check ? 15.0F : 12.0F;
  const float pill_w = std::ceil(10.0F + lead_w + text_w + 11.0F);
  const Rect pill{right_x - pill_w, center_y - kPillH * 0.5F, pill_w, kPillH};

  ctx.dl.pill(pill, bg);
  if (use_check) {
    ctx.dl.icon(IconKind::check, pill.x + 14.5F, pill.center_y(), 10.5F, fg, 1.65F);
  } else {
    const float dot_x = pill.x + 13.0F;
    if (pulse_dot && ctx.time_sec > 0.0F) {
      const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.2F);
      ctx.dl.circle(dot_x, pill.center_y(), 4.8F + pulse * 1.1F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.4F)));
    }
    ctx.dl.circle(dot_x, pill.center_y(), 3.0F, dot_col);
  }
  ctx.atlas.draw_text_centered_y(ctx.dl, pill.x + 10.0F + lead_w, pill.y, pill.h, label, type::label, fg, FontStyle::medium);
}

void draw_inline_pill_button(UiCtx& ctx,
                             Rect rect,
                             std::string_view label,
                             bool primary,
                             std::uint64_t id,
                             std::function<void()> on_click,
                             bool interactive = true) {
  const Theme& th = ctx.theme;
  const bool hovered = interactive && ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;
  const float hov_t = interactive ? ctx.smooth(hash_mix(id, 1ULL), hovered ? 1.0F : 0.0F, 18.0F) : 0.0F;
  const float press_t = interactive ? ctx.smooth(hash_mix(id, 2ULL), pressed ? 1.0F : 0.0F, 28.0F) : 0.0F;
  const float active_t = std::max(hov_t, press_t);

  Color bg{};
  Color fg{};
  FontStyle style = FontStyle::medium;

  if (primary) {
    const Color bg_hov = lerp_color(th.accent, th.accent_hover, hov_t);
    const Color bg_press = lerp_color(th.accent_hover, th.text, 0.12F);
    bg = lerp_color(bg_hov, bg_press, press_t);
    fg = th.on_accent;
    style = FontStyle::semibold;
  } else {
    const Color base_bg = th.fill(1.15F);
    bg = lerp_color(base_bg, th.red_soft, active_t);
    fg = lerp_color(th.subtext, th.red, active_t);
    style = FontStyle::medium;
  }

  const float inset_px = 0.5F * press_t;
  const Rect draw_r = inset_px > 0.01F ? rect.inset(inset_px, inset_px) : rect;
  ctx.dl.pill(draw_r, bg);
  const float tw = ctx.atlas.measure_text(label, type::label, style);
  ctx.atlas
      .draw_text_centered_y(ctx.dl, draw_r.x + (draw_r.w - tw) * 0.5F, draw_r.y, draw_r.h, label, type::label, fg, style);
  if (interactive) {
    ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
  }
}

struct ReplayTimeline {
  float first_branch_start{1.4F};
  float writing_start{8.6F};
  float done_start{11.2F};
  float end_time{12.4F};
};

[[nodiscard]] ReplayTimeline compute_replay_timeline(const ParallelRunView& run) noexcept {
  if (run.branches.empty()) {
    const float total = std::max(run.total_elapsed_sec, 4.0F);
    return ReplayTimeline{
        .first_branch_start = 0.8F,
        .writing_start = total * 0.65F,
        .done_start = total * 0.90F,
        .end_time = total + 0.8F,
    };
  }

  float first_start = run.branches.front().start_offset_sec;
  float last_end = 0.0F;
  for (const auto& br : run.branches) {
    first_start = std::min(first_start, br.start_offset_sec);
    float br_end = br.start_offset_sec + br.elapsed_sec;
    for (const auto& step : br.steps) {
      br_end = std::max(br_end, step.done_offset_sec);
    }
    last_end = std::max(last_end, br_end);
  }
  const float writing_start = std::max(first_start + 1.0F, last_end + 0.9F);
  const float done_start = writing_start + 2.6F;
  const float end_time = std::max(run.total_elapsed_sec, done_start) + 1.1F;
  return ReplayTimeline{
      .first_branch_start = first_start,
      .writing_start = writing_start,
      .done_start = done_start,
      .end_time = end_time,
  };
}

struct ResolvedStep {
  std::string_view label{};
  RunStepStatus status{RunStepStatus::done};
  RunStepIcon icon{RunStepIcon::search};
  const PendingApprovalView* approval{nullptr};
};

struct ResolvedBranch {
  const ParallelRunBranch* source{nullptr};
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

[[nodiscard]] bool default_branch_expanded(RunStepStatus status) noexcept {
  return status == RunStepStatus::running || status == RunStepStatus::retrying ||
         status == RunStepStatus::waiting_approval || status == RunStepStatus::failed;
}

[[nodiscard]] ResolvedRunFrame resolve_run_frame(const ParallelRunView& run, const ParallelRunUiState& ui_state) {
  ResolvedRunFrame out{};
  const bool has_answer = !run.answer_lead.empty() || !run.answer_points.empty();

  if (!ui_state.replay_active) {
    out.phase = run.phase;
    out.display_elapsed_sec = run.total_elapsed_sec;
    out.display_tools = run.sources_count;
    out.display_tokens = run.total_tokens;
    out.show_split_line = !run.branches.empty();
    out.show_planning_hint = run.branches.empty() && run.phase == "planning";

    out.branches.reserve(run.branches.size());
    for (const auto& br : run.branches) {
      if (br.status == RunStepStatus::running || br.status == RunStepStatus::retrying) {
        ++out.working_count;
      }
      const bool toggled = ui_state.user_toggled.contains(br.id);
      bool expanded = default_branch_expanded(br.status);
      if (toggled) {
        const auto it = ui_state.branch_expanded.find(br.id);
        expanded = (it != ui_state.branch_expanded.end()) && it->second;
      }

      ResolvedBranch rb{
          .source = &br,
          .status = br.status,
          .elapsed_sec = br.elapsed_sec,
          .expanded = expanded,
          .just_finished = false,
          .steps = {},
      };
      rb.steps.reserve(br.steps.size());
      for (std::size_t i = 0U; i < br.steps.size(); ++i) {
        const auto& st = br.steps[i];
        const bool attach_approval = br.inline_approval.has_value() &&
                                     (st.status == RunStepStatus::waiting_approval ||
                                      (br.status == RunStepStatus::waiting_approval && i + 1U == br.steps.size()));
        rb.steps.push_back(ResolvedStep{
            .label = st.label,
            .status = st.status,
            .icon = st.icon,
            .approval = attach_approval ? &(*br.inline_approval) : nullptr,
        });
      }
      out.branches.push_back(std::move(rb));
    }

    out.show_answer = has_answer && (run.phase == "writing" || run.phase == "done");
    out.answer_writing = (run.phase == "writing");
    out.visible_answer_points = run.answer_points.size();
    return out;
  }

  // Live 12-second Akash choreography replay
  const ReplayTimeline tl = compute_replay_timeline(run);
  const float t = ui_state.replay_elapsed;
  const float progress = std::clamp(t / std::max(tl.done_start, 0.1F), 0.0F, 1.0F);
  out.display_elapsed_sec = std::min(run.total_elapsed_sec, t);
  out.display_tokens = static_cast<std::uint64_t>(std::round(static_cast<double>(run.total_tokens) * progress));

  if (t < tl.first_branch_start) {
    out.phase = "planning";
    out.show_planning_hint = true;
    return out;
  }

  out.show_split_line = !run.branches.empty();
  std::uint32_t active_or_done_steps = 0U;
  bool any_waiting = false;

  out.branches.reserve(run.branches.size());
  for (const auto& br : run.branches) {
    if (t < br.start_offset_sec) {
      continue;
    }

    float br_end = br.start_offset_sec + br.elapsed_sec;
    for (const auto& st : br.steps) {
      br_end = std::max(br_end, st.done_offset_sec);
    }

    std::vector<ResolvedStep> rsteps;
    rsteps.reserve(br.steps.size());
    bool has_running_step = false;
    bool has_retrying_step = false;
    bool has_waiting_step = false;

    for (std::size_t i = 0U; i < br.steps.size(); ++i) {
      const auto& st = br.steps[i];
      if (t < st.start_offset_sec) {
        continue;
      }
      ++active_or_done_steps;

      const bool is_approval_step =
          br.inline_approval.has_value() && (st.status == RunStepStatus::waiting_approval || i + 1U == br.steps.size());
      const bool finished_step = (t >= st.done_offset_sec);

      RunStepStatus eff_status = RunStepStatus::done;
      std::string_view eff_label = st.label;
      const PendingApprovalView* eff_approval = nullptr;

      if (is_approval_step && br.inline_approval.has_value()) {
        eff_status = RunStepStatus::waiting_approval;
        eff_approval = &(*br.inline_approval);
        has_waiting_step = true;
      } else if (!finished_step) {
        if (st.icon == RunStepIcon::retry) {
          eff_status = RunStepStatus::retrying;
          eff_label = "Rate limited, retrying";
          has_retrying_step = true;
        } else {
          eff_status = RunStepStatus::running;
          has_running_step = true;
        }
      } else {
        eff_status = (st.status == RunStepStatus::failed) ? RunStepStatus::failed : RunStepStatus::done;
      }

      rsteps.push_back(ResolvedStep{
          .label = eff_label,
          .status = eff_status,
          .icon = st.icon,
          .approval = eff_approval,
      });
    }

    RunStepStatus br_status = RunStepStatus::done;
    if (has_waiting_step) {
      br_status = RunStepStatus::waiting_approval;
      any_waiting = true;
    } else if (has_retrying_step) {
      br_status = RunStepStatus::retrying;
      ++out.working_count;
    } else if (has_running_step || t < br_end) {
      br_status = RunStepStatus::running;
      ++out.working_count;
    } else {
      br_status = (br.status == RunStepStatus::failed) ? RunStepStatus::failed : RunStepStatus::done;
    }

    const float br_elapsed = std::clamp(t - br.start_offset_sec, 0.0F, br.elapsed_sec);
    const bool just_finished = (br_status == RunStepStatus::done && t >= br_end && t < br_end + kAutoCollapseDelaySec);

    bool auto_expanded = true;
    if (br_status == RunStepStatus::done && t >= br_end + kAutoCollapseDelaySec) {
      auto_expanded = false;
    }
    const bool toggled = ui_state.user_toggled.contains(br.id);
    bool expanded = auto_expanded;
    if (toggled) {
      const auto it = ui_state.branch_expanded.find(br.id);
      expanded = (it != ui_state.branch_expanded.end()) && it->second;
    }

    out.branches.push_back(ResolvedBranch{
        .source = &br,
        .status = br_status,
        .elapsed_sec = br_elapsed,
        .expanded = expanded,
        .just_finished = just_finished,
        .steps = std::move(rsteps),
    });
  }

  out.display_tools = std::min(run.sources_count, active_or_done_steps);
  if (t >= tl.done_start) {
    out.display_tools = run.sources_count;
    out.display_tokens = run.total_tokens;
    out.display_elapsed_sec = run.total_elapsed_sec;
  }

  if (t >= tl.done_start) {
    out.phase = "done";
  } else if (t >= tl.writing_start) {
    out.phase = "writing";
  } else if (out.working_count > 0U) {
    out.phase = "working";
  } else if (any_waiting) {
    out.phase = "waiting";
  } else {
    out.phase = "working";
  }

  if (has_answer && t >= tl.writing_start) {
    out.show_answer = true;
    out.answer_writing = (t < tl.done_start);
    if (!out.answer_writing) {
      out.visible_answer_points = run.answer_points.size();
    } else {
      const float write_u =
          std::clamp((t - tl.writing_start) / std::max(0.2F, tl.done_start - tl.writing_start), 0.0F, 1.0F);
      out.visible_answer_points =
          static_cast<std::size_t>(std::floor(write_u * static_cast<float>(run.answer_points.size() + 1U)));
      out.visible_answer_points = std::min(out.visible_answer_points, run.answer_points.size());
    }
  }
  return out;
}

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

[[nodiscard]] CardLayout compute_card_layout(FontAtlas& atlas,
                                             MotionStore* motion,
                                             const ParallelRunView& run,
                                             const ParallelRunUiState& ui_state,
                                             const ResolvedRunFrame& frame,
                                             float width) {
  CardLayout lay{};
  const TreeMetrics tm = tree_metrics_for_width(width);
  lay.run_hash = parallel_run_hash(run);
  lay.canvas_w = std::max(160.0F, width - kInnerInsetX * 2.0F);
  lay.inner_w = std::max(120.0F, lay.canvas_w - tm.canvas_pad_x * 2.0F);

  float y = kCanvasPadTop;

  // Query line
  const float query_w = std::max(60.0F, lay.inner_w - tm.level0_text_off);
  if (!run.query.empty()) {
    lay.query_h = std::max(20.0F, atlas.measure_wrapped(run.query, type::ui, query_w, FontStyle::medium).height);
  } else {
    lay.query_h = 20.0F;
  }
  y += lay.query_h + 6.0F;

  if (frame.show_planning_hint) {
    y += kSplitRowH + 4.0F;
    if (!run.members.empty()) {
      y += 28.0F;
    }
  } else if (frame.show_split_line) {
    lay.split_y = y;
    y += kSplitRowH + 6.0F;
  }

  // Prime not-yet-spawned branches back toward 0 during live Replay so each branch unfolds smoothly on entry.
  if (ui_state.replay_active && motion != nullptr) {
    for (std::size_t bi = 0U; bi < run.branches.size(); ++bi) {
      if (ui_state.replay_elapsed < run.branches[bi].start_offset_sec) {
        const std::uint64_t bhash = parallel_branch_hash(lay.run_hash, run.branches[bi], bi);
        static_cast<void>(eval_spring(motion, widget_id("prun.branch", bhash), 0.0F, kSpringCrisp));
      }
    }
  }

  // Branches (critically damped spring accordions kept bit-identical between measure and render)
  const float step_avail_w = std::max(60.0F, lay.inner_w - tm.level2_text_off);
  const float approval_btns_w = kDenyBtnW + kInlineBtnGap + kApproveBtnW + 14.0F;

  lay.branches.reserve(frame.branches.size());
  for (std::size_t bi = 0U; bi < frame.branches.size(); ++bi) {
    const auto& br = frame.branches[bi];
    BranchLayout bl{};
    bl.branch_hash = parallel_branch_hash(lay.run_hash, *br.source, bi);
    bl.header_h = (!br.source->member_name.empty() || !br.source->member_role.empty()) ? kBranchHeaderNamedH
                                                                                        : kBranchHeaderH;
    bl.y_offset = y;
    y += bl.header_h;

    bl.show_summary = !br.source->summary.empty() && (!ui_state.replay_active || br.status == RunStepStatus::done ||
                                                      br.status == RunStepStatus::failed || !br.expanded);
    bl.collapsed_h = bl.show_summary ? kSummaryRowH : 0.0F;

    if (!br.steps.empty()) {
      bl.step_heights.reserve(br.steps.size());
      bl.step_buttons_wrapped.reserve(br.steps.size());
      for (const auto& st : br.steps) {
        if (st.approval != nullptr) {
          const bool wrap_btns = (step_avail_w < approval_btns_w + 130.0F);
          const float sh = wrap_btns ? 58.0F : kApprovalStepRowH;
          bl.step_heights.push_back(sh);
          bl.step_buttons_wrapped.push_back(wrap_btns);
          bl.expanded_h += sh + 3.0F;
        } else {
          bl.step_heights.push_back(kStepRowH);
          bl.step_buttons_wrapped.push_back(false);
          bl.expanded_h += kStepRowH;
        }
      }
    }

    const float target_expand = br.expanded ? 1.0F : 0.0F;
    bl.expand_t = std::clamp(eval_spring(motion, widget_id("prun.branch", bl.branch_hash), target_expand, kSpringCrisp),
                             0.0F,
                             1.0F);
    bl.body_h = bl.collapsed_h + (bl.expanded_h - bl.collapsed_h) * bl.expand_t;
    y += bl.body_h;

    if (bi + 1U < frame.branches.size()) {
      y += kBranchGap;
    }
    lay.branches.push_back(std::move(bl));
  }

  // Answer synthesis section (smoothly reveals and collapses via kSpringCrisp)
  const bool has_answer_content = !run.answer_lead.empty() || !run.answer_points.empty();
  const float target_answer = (frame.show_answer && has_answer_content) ? 1.0F : 0.0F;
  lay.answer_t =
      std::clamp(eval_spring(motion, widget_id("prun.answer", lay.run_hash), target_answer, kSpringCrisp), 0.0F, 1.0F);

  if (has_answer_content && lay.answer_t > 0.005F) {
    lay.answer_top_y = y;
    lay.answer_y = y + 12.0F;

    float ans_h = 12.0F;  // gap above hairline divider
    ans_h += 12.0F;       // space below hairline divider
    ans_h += 22.0F;       // Answer header row

    if (!run.answer_lead.empty()) {
      ans_h += 6.0F;
      lay.answer_lead_h =
          std::max(19.0F, atlas.measure_wrapped(run.answer_lead, type::ui, lay.inner_w, FontStyle::medium).height);
      ans_h += lay.answer_lead_h;
    }

    const std::size_t pts_target = frame.show_answer ? frame.visible_answer_points : run.answer_points.size();
    if (!run.answer_points.empty()) {
      const float point_w = std::max(60.0F, lay.inner_w - 28.0F);
      lay.answer_point_heights.reserve(run.answer_points.size());
      lay.answer_point_ts.reserve(run.answer_points.size());
      for (std::size_t pi = 0U; pi < run.answer_points.size(); ++pi) {
        const float pt_target = (pi < pts_target) ? 1.0F : 0.0F;
        const float pt_t = std::clamp(
            eval_spring(motion, widget_id("prun.anspt", hash_mix(lay.run_hash, pi)), pt_target, kSpringCrisp),
            0.0F,
            1.0F);
        const float ph =
            std::max(20.0F, atlas.measure_wrapped(run.answer_points[pi], type::ui, point_w, FontStyle::regular).height);
        lay.answer_point_heights.push_back(ph);
        lay.answer_point_ts.push_back(pt_t);
      }

      if (lay.answer_point_ts[0] > 0.005F) {
        ans_h += 8.0F * lay.answer_point_ts[0];
      }
      for (std::size_t pi = 0U; pi < run.answer_points.size(); ++pi) {
        const float pt_t = lay.answer_point_ts[pi];
        if (pt_t <= 0.005F) {
          continue;
        }
        const float gap_after = (pi + 1U < run.answer_points.size() && lay.answer_point_ts[pi + 1U] > 0.005F)
                                    ? (6.0F * lay.answer_point_ts[pi + 1U])
                                    : 0.0F;
        ans_h += lay.answer_point_heights[pi] * pt_t + gap_after;
      }
    }

    lay.answer_full_h = ans_h;
    lay.answer_visible_h = ans_h * lay.answer_t;
    y += lay.answer_visible_h;
  } else if (motion != nullptr && !frame.show_answer && !run.answer_points.empty()) {
    for (std::size_t pi = 0U; pi < run.answer_points.size(); ++pi) {
      static_cast<void>(eval_spring(motion, widget_id("prun.anspt", hash_mix(lay.run_hash, pi)), 0.0F, kSpringCrisp));
    }
  }

  lay.canvas_h = y + kCanvasPadBottom;
  lay.total_h = kTopHeaderH + lay.canvas_h + kBottomStripH;
  return lay;
}

[[nodiscard]] RunStepStatus trace_header_status(CodingThreadStatus status,
                                                std::span<const ParallelRunStep> steps) noexcept {
  if (std::ranges::any_of(steps, [](const ParallelRunStep& s) { return s.status == RunStepStatus::failed; })) {
    return RunStepStatus::failed;
  }
  switch (status) {
    case CodingThreadStatus::waiting_on_you:
      return RunStepStatus::waiting_approval;
    case CodingThreadStatus::running:
      return RunStepStatus::running;
    case CodingThreadStatus::settled:
      return RunStepStatus::done;
  }
  return RunStepStatus::done;
}

}  // namespace

void step_parallel_run_ui(ParallelRunUiState& state, const ParallelRunView& run, float dt_sec) noexcept {
  if (!state.replay_active) {
    return;
  }
  const float dt = std::clamp(dt_sec, 0.0F, 0.1F);
  state.replay_elapsed += dt;
  const ReplayTimeline tl = compute_replay_timeline(run);
  if (state.replay_elapsed >= tl.end_time) {
    state.replay_active = false;
    state.replay_elapsed = 0.0F;
    state.user_toggled.clear();
    state.branch_expanded.clear();
  }
}

float measure_parallel_run_card(FontAtlas& atlas,
                                const ParallelRunView& run,
                                const ParallelRunUiState& ui_state,
                                float width,
                                MotionStore* motion) {
  const ResolvedRunFrame frame = resolve_run_frame(run, ui_state);
  const CardLayout lay = compute_card_layout(atlas, motion, run, ui_state, frame, width);
  return lay.total_h;
}

float render_parallel_run_card(UiCtx& ctx,
                               IntentQueue& intents,
                               const ParallelRunView& run,
                               ParallelRunUiState& ui_state,
                               Rect area,
                               bool animate) {
  const Theme& th = ctx.theme;
  const TreeMetrics tm = tree_metrics_for_width(area.w);
  const ResolvedRunFrame frame = resolve_run_frame(run, ui_state);
  const CardLayout lay = compute_card_layout(ctx.atlas, ctx.motion, run, ui_state, frame, area.w);
  const Rect shell{area.x, area.y, area.w, lay.total_h};

  const Color shell_bg = outer_shell_bg(th);
  const Color canvas_bg = inner_canvas_bg(th);

  // 1. Outer shell (matches the chat/inspector sheet so the card reads as one layer)
  ctx.dl.rect(shell, kOuterRadius, shell_bg);

  // 2. Top Header (46px tall)
  const float hdr_pad_x = tm.compact ? 4.0F : 16.0F;
  const float hdr_cy = shell.y + kTopHeaderH * 0.5F;
  const Rect icon_badge{shell.x + hdr_pad_x, hdr_cy - 13.0F, 26.0F, 26.0F};
  const Color badge_bg = th.accent_soft;
  ctx.dl.rect(icon_badge, 8.0F, badge_bg);
  ctx.dl.icon(IconKind::git_branch, icon_badge.center_x(), icon_badge.center_y(), 14.0F, accent_pill_fg(th), 1.50F);

  draw_status_pill(ctx, shell.x + shell.w - hdr_pad_x, hdr_cy, frame.phase, frame.working_count);

  const float status_reserve = tm.compact ? 92.0F : 112.0F;
  const float title_x = icon_badge.x + icon_badge.w + 9.0F;
  const float title_max_w = std::max(48.0F, shell.x + shell.w - hdr_pad_x - status_reserve - title_x);
  const FontMetrics title_fm = ctx.atlas.metrics(type::body, FontStyle::semibold);
  const float hdr_baseline = shell.y + title_fm.baseline_offset_for_center(kTopHeaderH);

  const std::string_view title_text =
      run.title.empty() ? std::string_view{"Agent team"} : std::string_view{run.title};
  const float nat_title_w = ctx.atlas.measure_text(title_text, type::body, FontStyle::semibold);
  ctx.atlas.draw_text_baseline(ctx.dl,
                               title_x,
                               hdr_baseline,
                               title_text,
                               type::body,
                               th.text,
                               FontStyle::semibold,
                               title_max_w,
                               true);

  if (!tm.compact && !run.branches.empty()) {
    const std::string agent_count =
        run.branches.size() == 1U ? std::string{"1 specialist"} : std::format("{} specialists", run.branches.size());
    const float sub_x = title_x + std::min(nat_title_w, title_max_w) + 8.0F;
    const float rem_w = (title_x + title_max_w) - sub_x;
    if (rem_w >= 48.0F) {
      ctx.atlas.draw_text_baseline(ctx.dl,
                                   sub_x,
                                   hdr_baseline,
                                   agent_count,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular,
                                   rem_w,
                                   true);
    }
  }

  // 3. Recessed tonal execution-tree canvas (the card's only visible surface)
  const Rect canvas{shell.x + kInnerInsetX, shell.y + kTopHeaderH, lay.canvas_w, lay.canvas_h};
  ctx.dl.rect(canvas, kInnerRadius, canvas_bg, th.line_soft, 1.0F);

  const float cx0 = canvas.x + tm.canvas_pad_x;
  const float canvas_right = canvas.x + canvas.w - tm.canvas_pad_x;
  const float query_y = canvas.y + kCanvasPadTop;
  const FontMetrics query_fm = ctx.atlas.metrics(type::ui, FontStyle::medium);

  // Query line (dot optically centered on line-0 cap height)
  ctx.dl.circle(cx0 + tm.level0_icon_off, query_y + query_fm.ascent - query_fm.cap_height * 0.5F, 3.0F, th.text);
  ctx.atlas.draw_wrapped(ctx.dl,
                         cx0 + tm.level0_text_off,
                         query_y,
                         run.query,
                         type::ui,
                         th.text,
                         std::max(60.0F, lay.inner_w - tm.level0_text_off),
                         FontStyle::medium);

  // Planning shimmer state OR Split line + Parallel Branch Tree
  if (frame.show_planning_hint) {
    const float py = query_y + lay.query_h + 6.0F;
    draw_spinner_arc(ctx.dl,
                     cx0 + tm.level0_icon_off,
                     py + kSplitRowH * 0.5F,
                     5.2F,
                     th.accent,
                     animate ? ctx.time_sec : 0.0F,
                     1.35F);
    draw_shimmer_text(ctx,
                      cx0 + tm.level0_text_off,
                      py,
                      kSplitRowH,
                      "Assembling specialist team…",
                      12.0F,
                      FontStyle::regular,
                      std::max(60.0F, lay.inner_w - tm.level0_text_off),
                      th.muted,
                      th.text);
    if (!run.members.empty()) {
      float mx = cx0 + tm.level0_text_off;
      const float my = py + kSplitRowH + 4.0F;
      for (const auto& mem : run.members) {
        const float lw = ctx.atlas.measure_text(mem.name, type::meta, FontStyle::medium);
        const float pw = 24.0F + lw + 8.0F;
        if (mx + pw > canvas_right) {
          break;
        }
        const Rect pill{mx, my, pw, 22.0F};
        ctx.dl.pill(pill, th.surface);
        draw_mascot(ctx.dl,
                    mem.appearance,
                    pill.x + 12.0F,
                    pill.center_y(),
                    7.5F,
                    CompanionMood::thinking,
                    ctx.time_sec,
                    animate,
                    0.0F,
                    0.0F,
                    static_cast<std::uint32_t>(widget_id(mem.name)));
        ctx.atlas.draw_text_centered_y(
            ctx.dl, pill.x + 22.0F, pill.y, pill.h, mem.name, type::meta, th.subtext, FontStyle::medium);
        mx += pw + 6.0F;
      }
    }
  } else if (frame.show_split_line) {
    const float split_y = canvas.y + lay.split_y;
    const float split_cy = split_y + kSplitRowH * 0.5F;
    const float spine1_x = cx0 + tm.level0_icon_off;

    ctx.dl.icon(IconKind::git_branch, spine1_x, split_cy, 13.0F, th.muted, 1.40F);
    const std::string split_label = run.branches.size() == 1U
                                        ? std::string{"Split into 1 parallel task"}
                                        : std::format("Split into {} parallel tasks", run.branches.size());
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cx0 + tm.level0_text_off,
                                   split_y,
                                   kSplitRowH,
                                   split_label,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular,
                                   std::max(60.0F, lay.inner_w - tm.level0_text_off),
                                   true);

    // Draw Level-1 tree spine + rounded elbows bottom-to-top so upper fillets sit cleanly over lower color transitions.
    if (!frame.branches.empty()) {
      std::vector<float> br_cys;
      br_cys.reserve(frame.branches.size());
      for (const auto& bl : lay.branches) {
        br_cys.push_back(canvas.y + bl.y_offset + 14.0F);
      }
      const float spine_root_y = split_cy + 8.0F;
      for (std::size_t bi = frame.branches.size(); bi-- > 0U;) {
        const float seg_top = (bi == 0U) ? spine_root_y : std::max(spine_root_y, br_cys[bi - 1U] - kElbowRadius);
        const Color col = connector_color(th, canvas_bg, frame.branches[bi].status);
        draw_tree_elbow(ctx.dl, spine1_x, seg_top, cx0 + tm.level1_arm_end, br_cys[bi], col);
      }
    }

    // Draw each branch header + collapsed summary OR expanded nested step tree
    for (std::size_t bi = 0U; bi < frame.branches.size(); ++bi) {
      const auto& br = frame.branches[bi];
      const auto& bl = lay.branches[bi];
      const ParallelRunBranch& src = *br.source;
      const float br_y = canvas.y + bl.y_offset;
      const float br_cy = br_y + 14.0F;

      const float br_mark_cx = cx0 + tm.level1_mark_off;
      const Rect hdr_hit{br_mark_cx - 9.0F,
                         br_y,
                         std::max(40.0F, canvas_right - (br_mark_cx - 9.0F) + 4.0F),
                         bl.header_h};
      const bool hdr_hovered = ctx.is_hovered(hdr_hit);
      const float hdr_hov = ctx.smooth(widget_id("prun.branch.hov", bl.branch_hash), hdr_hovered ? 1.0F : 0.0F, 18.0F);
      if (hdr_hov > 0.005F) {
        ctx.dl.rect(hdr_hit, 7.0F, th.hover.with_alpha((th.dark ? 0.55F : 0.72F) * hdr_hov));
      }
      if (hdr_hovered && (!src.member_name.empty() || !src.member_role.empty())) {
        const std::string tip = (!src.member_name.empty() && !src.member_role.empty())
                                    ? std::format("{} · {}", src.member_name, src.member_role)
                                    : (!src.member_name.empty() ? src.member_name : src.member_role);
        ctx.set_tooltip(hdr_hit, tip);
      }

      draw_branch_status_mark(ctx, br_mark_cx, br_cy, br.status, animate);

      const CompanionMood mood = branch_mood(br.status, br.just_finished);
      draw_mascot(ctx.dl,
                  src.appearance,
                  cx0 + tm.level1_mascot_off,
                  br_cy,
                  tm.compact ? 8.5F : 9.0F,
                  mood,
                  ctx.time_sec,
                  animate,
                  br.just_finished ? 0.45F : 0.0F,
                  0.85F * hdr_hov,
                  static_cast<std::uint32_t>(bl.branch_hash));

      // Right-aligned tabular elapsed + chevron
      const float chev_cx = canvas_right - 5.0F;
      ctx.dl.icon(br.expanded ? IconKind::chevron_down : IconKind::chevron_right, chev_cx, br_cy, 10.5F, th.muted);

      const std::string dur_str = format_elapsed(br.elapsed_sec);
      const float dur_w = ctx.atlas.measure_text(dur_str, type::label, FontStyle::regular);
      const float dur_x = chev_cx - 12.0F - dur_w;
      ctx.atlas.draw_text_centered_y(ctx.dl, dur_x, br_y, 28.0F, dur_str, type::label, th.muted, FontStyle::regular);

      // Branch title + dynamic specialist identity line
      const float title_avail = std::max(40.0F, dur_x - 8.0F - (cx0 + tm.level1_title_off));
      const bool has_member_meta = !src.member_name.empty() || !src.member_role.empty();
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cx0 + tm.level1_title_off,
                                     br_y + (has_member_meta ? 2.0F : 0.0F),
                                     has_member_meta ? 20.0F : bl.header_h,
                                     src.title,
                                     type::ui,
                                     th.text,
                                     FontStyle::semibold,
                                     title_avail,
                                     true);
      if (has_member_meta) {
        const std::string mem_line =
            (!src.member_name.empty() && !src.member_role.empty())
                ? std::format("{} · {}", src.member_name, src.member_role)
                : (!src.member_name.empty() ? src.member_name : src.member_role);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       cx0 + tm.level1_title_off,
                                       br_y + 21.0F,
                                       15.0F,
                                       mem_line,
                                       type::meta,
                                       th.muted,
                                       FontStyle::regular,
                                       std::max(40.0F, canvas_right - 16.0F - (cx0 + tm.level1_title_off)),
                                       true);
      }

      // Full-row click toggles expand/collapse
      ctx.add_hit(
          hdr_hit,
          [&ui_state, id = src.id, cur_expanded = br.expanded]() {
            ui_state.user_toggled[id] = true;
            ui_state.branch_expanded[id] = !cur_expanded;
          },
          CursorKind::pointer);

      // Nested Level-2 body (clipped spring accordion cross-fading summary <-> step tree)
      const float spine2_x = br_mark_cx;
      const float expand_t = bl.expand_t;
      const float summary_alpha = 1.0F - expand_t;
      const bool clip_body = (expand_t > 0.01F && expand_t < 0.99F);
      const float body_bottom = br_y + bl.header_h + bl.body_h;

      if (bl.body_h > 0.5F && ((bl.show_summary && summary_alpha > 0.01F) || (!br.steps.empty() && expand_t > 0.01F))) {
        if (clip_body) {
          const float clip_top = br_cy + 7.5F;
          ctx.push_clip(
              Rect{canvas.x + 1.0F, clip_top, std::max(0.0F, canvas.w - 2.0F), std::max(0.0F, body_bottom - clip_top)});
        }

        const float prev_opacity = ctx.dl.opacity();

        if (bl.show_summary && summary_alpha > 0.01F) {
          ctx.dl.set_opacity(prev_opacity * summary_alpha);
          const float sum_y = br_y + bl.header_h;
          const float sum_cy = sum_y + kSummaryRowH * 0.5F;
          const Color sum_elbow_col = connector_color(th, canvas_bg, br.status);
          draw_tree_elbow(ctx.dl, spine2_x, br_cy + 8.0F, cx0 + tm.level2_arm_end, sum_cy, sum_elbow_col);

          const IconKind sum_icon = (br.status == RunStepStatus::failed) ? IconKind::alert_circle : IconKind::check;
          const Color sum_icon_col = (br.status == RunStepStatus::failed) ? th.red : th.green;
          ctx.dl.icon(sum_icon, cx0 + tm.level2_icon_off, sum_cy, 12.0F, sum_icon_col, 1.55F);
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         cx0 + tm.level2_text_off,
                                         sum_y,
                                         kSummaryRowH,
                                         src.summary,
                                         type::ui,
                                         th.subtext,
                                         FontStyle::regular,
                                         std::max(40.0F, canvas_right - (cx0 + tm.level2_text_off)),
                                         true);
          ctx.dl.set_opacity(prev_opacity);
        }

        if (!br.steps.empty() && expand_t > 0.01F) {
          ctx.dl.set_opacity(prev_opacity * expand_t);
          const bool steps_interactive = (expand_t > 0.35F);

          // Compute step row centers first and draw Level-2 elbows bottom-to-top for clean color shoulders.
          std::vector<float> step_ys;
          std::vector<float> step_cys;
          step_ys.reserve(br.steps.size());
          step_cys.reserve(br.steps.size());
          float scan_y = br_y + bl.header_h;
          for (std::size_t si = 0U; si < br.steps.size(); ++si) {
            const float sh = (si < bl.step_heights.size()) ? bl.step_heights[si] : kStepRowH;
            const bool wrap_btns = (si < bl.step_buttons_wrapped.size()) && bl.step_buttons_wrapped[si];
            step_ys.push_back(scan_y);
            step_cys.push_back(scan_y + (wrap_btns ? 15.0F : sh * 0.5F));
            scan_y += sh + (br.steps[si].approval != nullptr ? 3.0F : 0.0F);
          }

          const float step_spine_root = br_cy + 8.0F;
          for (std::size_t si = br.steps.size(); si-- > 0U;) {
            const float seg_top =
                (si == 0U) ? step_spine_root : std::max(step_spine_root, step_cys[si - 1U] - kElbowRadius);
            const Color step_elbow_col = connector_color(th, canvas_bg, br.steps[si].status);
            draw_tree_elbow(ctx.dl, spine2_x, seg_top, cx0 + tm.level2_arm_end, step_cys[si], step_elbow_col);
          }

          for (std::size_t si = 0U; si < br.steps.size(); ++si) {
            const auto& st = br.steps[si];
            const float sh = (si < bl.step_heights.size()) ? bl.step_heights[si] : kStepRowH;
            const bool wrap_btns = (si < bl.step_buttons_wrapped.size()) && bl.step_buttons_wrapped[si];
            const float sy = step_ys[si];
            const float row_cy = step_cys[si];

            if (st.approval != nullptr) {
              const PendingApprovalView& appr = *st.approval;
              const Rect appr_box{cx0 + tm.level2_icon_off - 9.0F,
                                  sy + 1.0F,
                                  std::max(60.0F, canvas_right - (cx0 + tm.level2_icon_off - 9.0F)),
                                  sh - 2.0F};
              ctx.dl.rect(appr_box, 8.0F, th.amber_soft);
              if (steps_interactive && !appr.reason.empty() && ctx.is_hovered(appr_box)) {
                ctx.set_tooltip(appr_box, appr.reason);
              }

              ctx.dl.icon(step_icon_kind(st.icon), cx0 + tm.level2_icon_off + 1.0F, row_cy, 12.5F, th.amber, 1.45F);

              const float approve_x = appr_box.x + appr_box.w - 6.0F - kApproveBtnW;
              const float deny_x = approve_x - kInlineBtnGap - kDenyBtnW;
              const float text_max_w = wrap_btns
                                           ? std::max(40.0F, appr_box.x + appr_box.w - 10.0F - (cx0 + tm.level2_text_off))
                                           : std::max(40.0F, deny_x - 10.0F - (cx0 + tm.level2_text_off));

              ctx.atlas.draw_text_centered_y(ctx.dl,
                                             cx0 + tm.level2_text_off,
                                             sy,
                                             wrap_btns ? 28.0F : sh,
                                             st.label,
                                             type::ui,
                                             th.text,
                                             FontStyle::medium,
                                             text_max_w,
                                             true);

              const float btn_y = wrap_btns ? (sy + 28.0F) : (row_cy - kInlineBtnH * 0.5F);
              const float btn_deny_x = wrap_btns ? (cx0 + tm.level2_text_off) : deny_x;
              const float btn_approve_x = wrap_btns ? (btn_deny_x + kDenyBtnW + kInlineBtnGap) : approve_x;
              const std::uint64_t appr_seed = hash_mix(bl.branch_hash, widget_id(appr.id));

              draw_inline_pill_button(
                  ctx,
                  Rect{btn_deny_x, btn_y, kDenyBtnW, kInlineBtnH},
                  "Deny",
                  false,
                  widget_id("prun.deny", appr_seed),
                  [&intents, &ui_state, id = appr.id, target = appr.target]() {
                    ui_state.replay_active = false;
                    intents.push(ResolveApprovalIntent{.approval_id = id, .approve = false, .target = target});
                  },
                  steps_interactive);

              draw_inline_pill_button(
                  ctx,
                  Rect{btn_approve_x, btn_y, kApproveBtnW, kInlineBtnH},
                  "Approve",
                  true,
                  widget_id("prun.approve", appr_seed),
                  [&intents, &ui_state, id = appr.id, target = appr.target]() {
                    ui_state.replay_active = false;
                    intents.push(ResolveApprovalIntent{.approval_id = id, .approve = true, .target = target});
                  },
                  steps_interactive);
            } else {
              const Color icon_col = [&]() noexcept {
                switch (st.status) {
                  case RunStepStatus::running:
                    return th.dark ? th.blue : th.accent;
                  case RunStepStatus::retrying:
                  case RunStepStatus::waiting_approval:
                    return th.amber;
                  case RunStepStatus::failed:
                    return th.red;
                  case RunStepStatus::done:
                    return (st.icon == RunStepIcon::check) ? th.green
                                                           : lerp_color(th.muted, th.green, th.dark ? 0.35F : 0.28F);
                  case RunStepStatus::pending:
                    return th.muted;
                }
                return th.muted;
              }();

              ctx.dl.icon(step_icon_for_status(st.icon, st.status), cx0 + tm.level2_icon_off, row_cy, 12.0F, icon_col, 1.40F);

              const float text_w = std::max(40.0F, canvas_right - (cx0 + tm.level2_text_off));
              if (st.status == RunStepStatus::running) {
                draw_shimmer_text(ctx,
                                  cx0 + tm.level2_text_off,
                                  sy,
                                  sh,
                                  st.label,
                                  12.2F,
                                  FontStyle::medium,
                                  text_w,
                                  th.muted,
                                  th.text);
              } else if (st.status == RunStepStatus::retrying || st.status == RunStepStatus::waiting_approval) {
                ctx.atlas.draw_text_centered_y(ctx.dl,
                                               cx0 + tm.level2_text_off,
                                               sy,
                                               sh,
                                               st.label,
                                               type::label,
                                               th.amber,
                                               FontStyle::medium,
                                               text_w,
                                               true);
              } else if (st.status == RunStepStatus::failed) {
                ctx.atlas.draw_text_centered_y(ctx.dl,
                                               cx0 + tm.level2_text_off,
                                               sy,
                                               sh,
                                               st.label,
                                               type::label,
                                               th.red,
                                               FontStyle::medium,
                                               text_w,
                                               true);
              } else {
                ctx.atlas.draw_text_centered_y(ctx.dl,
                                               cx0 + tm.level2_text_off,
                                               sy,
                                               sh,
                                               st.label,
                                               type::label,
                                               th.subtext,
                                               FontStyle::regular,
                                               text_w,
                                               true);
              }
            }
          }
          ctx.dl.set_opacity(prev_opacity);
        }

        if (clip_body) {
          ctx.pop_clip();
        }
      }
    }
  }

  // 4. Answer Synthesis Section (spring-damped entrance & smooth card breathing)
  if (lay.answer_t > 0.005F && lay.answer_visible_h > 0.5F) {
    const bool clip_answer = (lay.answer_t < 0.99F);
    if (clip_answer) {
      ctx.push_clip(
          Rect{canvas.x + 1.0F, canvas.y + lay.answer_top_y, std::max(0.0F, canvas.w - 2.0F), lay.answer_visible_h});
    }
    const float prev_opacity = ctx.dl.opacity();
    ctx.dl.set_opacity(prev_opacity * lay.answer_t);

    float ay = canvas.y + lay.answer_y + 12.0F;

    if (frame.answer_writing) {
      ctx.dl.icon(IconKind::edit, cx0 + tm.level0_icon_off, ay + 11.0F, 13.0F, th.dark ? th.blue : th.accent, 1.45F);
      draw_shimmer_text(ctx,
                        cx0 + tm.level0_text_off,
                        ay,
                        22.0F,
                        "Writing answer",
                        12.5F,
                        FontStyle::semibold,
                        std::max(60.0F, lay.inner_w - tm.level0_text_off),
                        th.muted,
                        th.text);
    } else {
      ctx.dl.icon(IconKind::check_circle, cx0 + tm.level0_icon_off, ay + 11.0F, 13.5F, th.green, 1.50F);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, cx0 + tm.level0_text_off, ay, 22.0F, "Answer", type::ui, th.text, FontStyle::semibold);
    }
    ay += 22.0F;

    if (!run.answer_lead.empty()) {
      ay += 6.0F;
      ctx.atlas.draw_wrapped(ctx.dl, cx0, ay, run.answer_lead, type::ui, th.text, lay.inner_w, FontStyle::medium);
      ay += lay.answer_lead_h;
    }

    if (!lay.answer_point_ts.empty() && lay.answer_point_ts[0] > 0.005F) {
      ay += 8.0F * lay.answer_point_ts[0];
      const float point_w = std::max(60.0F, lay.inner_w - 28.0F);
      const FontMetrics pt_fm = ctx.atlas.metrics(type::ui, FontStyle::regular);
      const float badge_center_off = pt_fm.ascent - pt_fm.cap_height * 0.5F;
      for (std::size_t pi = 0U; pi < lay.answer_point_ts.size() && pi < run.answer_points.size(); ++pi) {
        const float pt_t = lay.answer_point_ts[pi];
        if (pt_t <= 0.005F) {
          continue;
        }
        const float ph = (pi < lay.answer_point_heights.size()) ? lay.answer_point_heights[pi] : 20.0F;
        ctx.dl.set_opacity(prev_opacity * lay.answer_t * pt_t);
        const Rect num_box{cx0, ay + badge_center_off - 9.0F, 18.0F, 18.0F};
        ctx.dl.rect(num_box, 5.0F, shell_bg);
        const std::string idx_str = std::to_string(pi + 1U);
        const float idx_w = ctx.atlas.measure_text(idx_str, type::meta, FontStyle::mono);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       num_box.x + (num_box.w - idx_w) * 0.5F,
                                       num_box.y,
                                       num_box.h,
                                       idx_str,
                                       type::meta,
                                       th.subtext,
                                       FontStyle::mono);
        ctx.atlas
            .draw_wrapped(ctx.dl, cx0 + 28.0F, ay, run.answer_points[pi], type::ui, th.text, point_w, FontStyle::regular);
        const float gap_after = (pi + 1U < lay.answer_point_ts.size() && lay.answer_point_ts[pi + 1U] > 0.005F)
                                    ? (6.0F * lay.answer_point_ts[pi + 1U])
                                    : 0.0F;
        ay += ph * pt_t + gap_after;
      }
    }

    ctx.dl.set_opacity(prev_opacity);
    if (clip_answer) {
      ctx.pop_clip();
    }
  }

  // 5. Bottom Telemetry & Action Strip (50px tall inside outer shell)
  const float strip_y = canvas.y + canvas.h;
  const float strip_cy = strip_y + kBottomStripH * 0.5F;
  const Color faint = faint_ink(th);

  // Harmonized tonal Replay / Stop pill on right with smooth hover & tactile press silk
  const std::string_view btn_label = ui_state.replay_active ? "Stop" : "Replay";
  const IconKind btn_icon = ui_state.replay_active ? IconKind::stop : IconKind::play;
  const float btn_tw = ctx.atlas.measure_text(btn_label, type::label, FontStyle::medium);
  const float btn_w = std::max(tm.compact ? 70.0F : 84.0F, std::ceil(btn_tw + (tm.compact ? 30.0F : 40.0F)));
  const Rect action_btn{shell.x + shell.w - hdr_pad_x - btn_w, strip_cy - 14.0F, btn_w, 28.0F};
  const bool btn_hovered = ctx.is_hovered(action_btn);
  const bool btn_pressed = btn_hovered && ctx.mouse_down;

  const float btn_hov = ctx.smooth(widget_id("prun.replay.hov", lay.run_hash), btn_hovered ? 1.0F : 0.0F, 18.0F);
  const float btn_press = ctx.smooth(widget_id("prun.replay.press", lay.run_hash), btn_pressed ? 1.0F : 0.0F, 28.0F);
  const Color base_bg = ui_state.replay_active ? th.accent_soft : th.panel;
  const Color hov_bg = ui_state.replay_active ? lerp_color(th.accent_soft, th.accent, 0.14F) : th.hover;
  const Color press_bg = ui_state.replay_active ? lerp_color(th.accent_soft, th.accent, 0.22F) : th.fill(1.6F);
  const Color primary_bg = lerp_color(lerp_color(base_bg, hov_bg, btn_hov), press_bg, btn_press);
  const Color primary_fg = ui_state.replay_active ? accent_pill_fg(th) : th.text;

  const float press_inset = 0.5F * btn_press;
  const Rect draw_btn = press_inset > 0.01F ? action_btn.inset(press_inset, press_inset) : action_btn;
  ctx.dl.pill(draw_btn, primary_bg);
  const float content_w = 14.0F + btn_tw;
  const float bx = draw_btn.x + (draw_btn.w - content_w) * 0.5F;
  ctx.dl.icon(btn_icon, bx + 4.5F, draw_btn.center_y(), 10.0F, primary_fg);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 bx + 14.0F,
                                 draw_btn.y,
                                 draw_btn.h,
                                 btn_label,
                                 type::label,
                                 primary_fg,
                                 FontStyle::medium);

  ctx.add_hit(
      action_btn,
      [&ui_state]() {
        if (ui_state.replay_active) {
          ui_state.replay_active = false;
          ui_state.replay_elapsed = 0.0F;
        } else {
          ui_state.replay_active = true;
          ui_state.replay_elapsed = 0.0F;
          ui_state.branch_expanded.clear();
          ui_state.user_toggled.clear();
        }
      },
      CursorKind::pointer);

  // Left: 3 crisp stacked metric columns (Time, Tools, Tokens)
  struct MetricCol {
    std::string_view label;
    std::string value;
  };
  const std::array<MetricCol, 3> metrics{{
      {.label = "Time", .value = format_elapsed(frame.display_elapsed_sec)},
      {.label = "Tools", .value = std::to_string(frame.display_tools)},
      {.label = "Tokens", .value = format_tokens_short(frame.display_tokens)},
  }};

  float mx = shell.x + hdr_pad_x;
  const float max_mx = action_btn.x - 10.0F;
  const float label_y = strip_y + 9.0F;
  const float value_y = strip_y + 23.0F;
  const float col_gap = tm.compact ? 14.0F : 26.0F;
  const float col_min = tm.compact ? 32.0F : 38.0F;
  for (const auto& m : metrics) {
    const float lw = ctx.atlas.measure_text(m.label, type::meta, FontStyle::regular);
    const float vw = ctx.atlas.measure_text(m.value, type::ui, FontStyle::semibold);
    const float col_w = std::max(lw, vw);
    if (mx + col_w > max_mx) {
      break;
    }
    ctx.atlas.draw_text_centered_y(ctx.dl, mx, label_y, 13.0F, m.label, type::meta, faint, FontStyle::regular);
    ctx.atlas.draw_text_centered_y(ctx.dl, mx, value_y, 18.0F, m.value, type::ui, th.text, FontStyle::semibold);
    mx += std::max(col_w, col_min) + col_gap;
  }

  return lay.total_h;
}

float render_trace_steps_tree(UiCtx& ctx,
                              Rect area,
                              std::span<const ParallelRunStep> steps,
                              float elapsed_sec,
                              CodingThreadStatus status,
                              bool& expanded) {
  if (steps.empty() || area.w <= 60.0F) {
    return 0.0F;
  }

  const Theme& th = ctx.theme;
  constexpr float kHdrH = 36.0F;
  constexpr float kRowH = 26.0F;
  constexpr float kBodyPadTop = 8.0F;
  constexpr float kBodyPadBot = 10.0F;

  const float full_body_h = kBodyPadTop + static_cast<float>(steps.size()) * kRowH + kBodyPadBot;
  const float trace_t =
      std::clamp(ctx.spring(widget_id("tasks.trace.expand"), expanded ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  const float body_h = full_body_h * trace_t;
  const float total_h = kHdrH + body_h;
  const Rect box{area.x, area.y, area.w, total_h};
  const Color box_bg = th.panel;

  ctx.dl.rect(box, 10.0F, box_bg);

  const Rect hdr_rect{box.x, box.y, box.w, kHdrH};
  const bool hdr_hovered = ctx.is_hovered(hdr_rect);
  const float hdr_hov = ctx.smooth(widget_id("tasks.trace.hdr.hov"), hdr_hovered ? 1.0F : 0.0F, 18.0F);
  if (hdr_hov > 0.005F) {
    ctx.dl.rect(hdr_rect.inset(1.0F, 1.0F), 9.0F, th.hover.with_alpha((th.dark ? 0.45F : 0.60F) * hdr_hov));
  }

  const float hdr_cy = hdr_rect.center_y();
  const float spine_x = box.x + 20.0F;
  const RunStepStatus hdr_status = trace_header_status(status, steps);
  draw_branch_status_mark(ctx, spine_x, hdr_cy, hdr_status, true);

  const float right_edge = box.x + box.w - 14.0F;
  ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right, right_edge - 4.0F, hdr_cy, 10.5F, th.muted);

  float right_cursor = right_edge - 18.0F;
  if (elapsed_sec > 0.0F) {
    const std::string elapsed_str = format_elapsed(elapsed_sec);
    const float ew = ctx.atlas.measure_text(elapsed_str, type::label, FontStyle::regular);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   right_cursor - ew,
                                   hdr_rect.y,
                                   hdr_rect.h,
                                   elapsed_str,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular);
    right_cursor -= ew + 10.0F;
  }

  const float title_x = box.x + 36.0F;
  const FontMetrics fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
  const float hdr_base = hdr_rect.y + fm.baseline_offset_for_center(hdr_rect.h);
  const float title_w = ctx.atlas.measure_text("Execution", type::ui, FontStyle::semibold);
  ctx.atlas.draw_text_baseline(ctx.dl, title_x, hdr_base, "Execution", type::ui, th.text, FontStyle::semibold);

  const std::string count_str = steps.size() == 1U ? std::string{"1 step"} : std::format("{} steps", steps.size());
  const float count_x = title_x + title_w + 8.0F;
  if (count_x + 36.0F < right_cursor) {
    ctx.atlas.draw_text_baseline(ctx.dl,
                                 count_x,
                                 hdr_base,
                                 count_str,
                                 type::label,
                                 th.muted,
                                 FontStyle::regular,
                                 right_cursor - count_x,
                                 true);
  }

  ctx.add_hit(hdr_rect, [&expanded]() { expanded = !expanded; }, CursorKind::pointer);

  if (trace_t > 0.01F && body_h > 0.5F) {
    const bool clip_trace = (trace_t < 0.99F);
    if (clip_trace) {
      ctx.push_clip(Rect{box.x + 1.0F, box.y + kHdrH, std::max(0.0F, box.w - 2.0F), body_h});
    }
    const float prev_opacity = ctx.dl.opacity();
    ctx.dl.set_opacity(prev_opacity * trace_t);

    const float body_top = box.y + kHdrH + kBodyPadTop;
    const float spine_root_y = box.y + kHdrH + 1.0F;
    const float arm_end = spine_x + 15.0F;
    const float icon_cx = arm_end + 9.0F;
    const float label_x = icon_cx + 13.0F;

    // Draw rounded elbows bottom-to-top so upper fillets sit cleanly over lower color transitions.
    for (std::size_t i = steps.size(); i-- > 0U;) {
      const float row_cy = body_top + static_cast<float>(i) * kRowH + kRowH * 0.5F;
      const float seg_top =
          (i == 0U)
              ? spine_root_y
              : std::max(spine_root_y, body_top + static_cast<float>(i - 1U) * kRowH + kRowH * 0.5F - kElbowRadius);
      const Color elbow_col = connector_color(th, box_bg, steps[i].status);
      draw_tree_elbow(ctx.dl, spine_x, seg_top, arm_end, row_cy, elbow_col);
    }

    float sy = body_top;
    for (const auto& step : steps) {
      const float row_cy = sy + kRowH * 0.5F;

      const Color icon_col = [&]() noexcept {
        switch (step.status) {
          case RunStepStatus::running:
            return th.dark ? th.blue : th.accent;
          case RunStepStatus::retrying:
          case RunStepStatus::waiting_approval:
            return th.amber;
          case RunStepStatus::failed:
            return th.red;
          case RunStepStatus::done:
            return (step.icon == RunStepIcon::check) ? th.green
                                                     : lerp_color(th.muted, th.green, th.dark ? 0.35F : 0.28F);
          case RunStepStatus::pending:
            return th.muted;
        }
        return th.muted;
      }();

      ctx.dl.icon(step_icon_for_status(step.icon, step.status), icon_cx, row_cy, 12.0F, icon_col, 1.40F);

      float row_right = right_edge;
      const float step_dur = step.done_offset_sec - step.start_offset_sec;
      if (step_dur > 0.05F) {
        const std::string dur_s = format_elapsed(step_dur);
        const float dw = ctx.atlas.measure_text(dur_s, type::meta, FontStyle::regular);
        ctx.atlas
            .draw_text_centered_y(ctx.dl, row_right - dw, sy, kRowH, dur_s, type::meta, faint_ink(th), FontStyle::regular);
        row_right -= dw + 10.0F;
      }

      const float avail_w = std::max(40.0F, row_right - label_x);
      if (step.status == RunStepStatus::running) {
        draw_shimmer_text(ctx, label_x, sy, kRowH, step.label, 12.2F, FontStyle::medium, avail_w, th.muted, th.text);
      } else if (step.status == RunStepStatus::waiting_approval || step.status == RunStepStatus::retrying) {
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       label_x,
                                       sy,
                                       kRowH,
                                       step.label,
                                       type::label,
                                       th.amber,
                                       FontStyle::medium,
                                       avail_w,
                                       true);
      } else if (step.status == RunStepStatus::failed) {
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       label_x,
                                       sy,
                                       kRowH,
                                       step.label,
                                       type::label,
                                       th.red,
                                       FontStyle::medium,
                                       avail_w,
                                       true);
      } else {
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       label_x,
                                       sy,
                                       kRowH,
                                       step.label,
                                       type::label,
                                       th.subtext,
                                       FontStyle::regular,
                                       avail_w,
                                       true);
      }

      sy += kRowH;
    }

    ctx.dl.set_opacity(prev_opacity);
    if (clip_trace) {
      ctx.pop_clip();
    }
  }

  return total_h;
}

}  // namespace orangutan::vkui
