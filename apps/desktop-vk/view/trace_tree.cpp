#include "view/trace_tree.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <utility>

#include "ui/ui_ctx.hpp"
#include "view/parallel_run_internal.hpp"

namespace orangutan::vkui {
namespace {

using namespace parallel_run_detail;

[[nodiscard]] RunStepStatus trace_header_status(CodingThreadStatus status,
                                                std::span<const ParallelRunStep> steps) noexcept {
  if (std::ranges::any_of(steps, [](const ParallelRunStep& s) noexcept { return s.status == RunStepStatus::failed; })) {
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

[[nodiscard]] std::uint64_t derive_trace_salt(std::span<const ParallelRunStep> steps) noexcept {
  if (steps.empty()) {
    return 1ULL;
  }
  const ParallelRunStep& first = steps.front();
  return hash_mix(widget_id(first.label), static_cast<std::uint64_t>(first.icon) + 1ULL);
}

}  // namespace

float render_trace_steps_tree(UiCtx& ctx,
                              Rect area,
                              std::span<const ParallelRunStep> steps,
                              float elapsed_sec,
                              CodingThreadStatus status,
                              bool expanded,
                              std::function<void()> on_toggle,
                              std::uint64_t widget_salt) {
  if (steps.empty() || area.w <= 60.0F) {
    return 0.0F;
  }

  const std::uint64_t salt = (widget_salt != 0ULL) ? widget_salt : derive_trace_salt(steps);
  const Theme& th = ctx.theme;
  constexpr float kHdrH = 36.0F;
  constexpr float kRowH = 26.0F;
  constexpr float kBodyPadTop = 8.0F;
  constexpr float kBodyPadBot = 10.0F;

  const float full_body_h = kBodyPadTop + static_cast<float>(steps.size()) * kRowH + kBodyPadBot;
  const float trace_t =
      std::clamp(ctx.spring(widget_id("tasks.trace.expand", salt), expanded ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  const float body_h = full_body_h * trace_t;
  const float total_h = kHdrH + body_h;
  const Rect box{area.x, area.y, area.w, total_h};

  const Rect clip = ctx.current_clip();
  const float clip_top = clip.y - 12.0F;
  const float clip_bot = clip.bottom() + 12.0F;
  if (box.bottom() < clip_top || box.y > clip_bot) {
    return total_h;
  }

  const Color box_bg = th.panel;
  ctx.dl.rect(box, 10.0F, box_bg);

  const Rect hdr_rect{box.x, box.y, box.w, kHdrH};
  const float spine_x = box.x + 20.0F;
  const float right_edge = box.x + box.w - 14.0F;

  if (hdr_rect.bottom() >= clip_top && hdr_rect.y <= clip_bot) {
    const bool hdr_hovered = ctx.is_hovered(hdr_rect);
    const float hdr_hov = ctx.smooth(widget_id("tasks.trace.hdr.hov", salt), hdr_hovered ? 1.0F : 0.0F, 18.0F);
    if (hdr_hov > 0.005F) {
      ctx.dl.rect(hdr_rect.inset(1.0F, 1.0F), 9.0F, th.hover.with_alpha((th.dark ? 0.45F : 0.60F) * hdr_hov));
    }

    const float hdr_cy = hdr_rect.center_y();
    const RunStepStatus hdr_status = trace_header_status(status, steps);
    draw_branch_status_mark(ctx, spine_x, hdr_cy, hdr_status, true);

    ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
                right_edge - 4.0F,
                hdr_cy,
                10.5F,
                th.muted);

    float right_cursor = right_edge - 18.0F;
    if (elapsed_sec > 0.0F) {
      const std::string elapsed_str = format_elapsed(elapsed_sec);
      const float ew = ctx.atlas.measure_text(elapsed_str, type::label, FontStyle::regular);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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
    draw_text_baseline(ctx.dl, ctx.atlas, title_x, hdr_base, "Execution", type::ui, th.text, FontStyle::semibold);

    const std::string count_str = steps.size() == 1U ? std::string{"1 step"} : std::format("{} steps", steps.size());
    const float count_x = title_x + title_w + 8.0F;
    if (count_x + 36.0F < right_cursor) {
      draw_text_baseline(ctx.dl,
                         ctx.atlas,
                         count_x,
                         hdr_base,
                         count_str,
                         type::label,
                         th.muted,
                         FontStyle::regular,
                         right_cursor - count_x,
                         true);
    }

    if (on_toggle) {
      ctx.add_hit(hdr_rect, std::move(on_toggle), CursorKind::pointer);
    }
  }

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

    for (std::size_t i = steps.size(); i-- > 0U;) {
      const float row_cy = body_top + static_cast<float>(i) * kRowH + kRowH * 0.5F;
      const float seg_top =
          (i == 0U)
              ? spine_root_y
              : std::max(spine_root_y, body_top + static_cast<float>(i - 1U) * kRowH + kRowH * 0.5F - kElbowRadius);
      if (row_cy < clip_top || seg_top > clip_bot) {
        continue;
      }
      const Color elbow_col = connector_color(th, box_bg, steps[i].status);
      draw_tree_elbow(ctx.dl, spine_x, seg_top, arm_end, row_cy, elbow_col);
    }

    float sy = body_top;
    for (const auto& step : steps) {
      if (sy + kRowH >= clip_top && sy <= clip_bot) {
        const float row_cy = sy + kRowH * 0.5F;
        const Color icon_col = step_icon_color(th, step.status, step.icon);
        ctx.dl.icon(step_icon_for_status(step.icon, step.status), icon_cx, row_cy, 12.0F, icon_col, 1.40F);

        float row_right = right_edge;
        const float step_dur = step.done_offset_sec - step.start_offset_sec;
        if (step_dur > 0.05F) {
          const std::string dur_s = format_elapsed(step_dur);
          const float dw = ctx.atlas.measure_text(dur_s, type::meta, FontStyle::regular);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               row_right - dw,
                               sy,
                               kRowH,
                               dur_s,
                               type::meta,
                               faint_ink(th),
                               FontStyle::regular);
          row_right -= dw + 10.0F;
        }

        const float avail_w = std::max(40.0F, row_right - label_x);
        if (step.status == RunStepStatus::running) {
          draw_shimmer_text(ctx, label_x, sy, kRowH, step.label, 12.2F, FontStyle::medium, avail_w, th.muted, th.text);
        } else if (step.status == RunStepStatus::waiting_approval || step.status == RunStepStatus::retrying) {
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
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
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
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
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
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

float render_trace_steps_tree(UiCtx& ctx,
                              Rect area,
                              std::span<const ParallelRunStep> steps,
                              float elapsed_sec,
                              CodingThreadStatus status,
                              bool& expanded,
                              std::uint64_t widget_salt) {
  const std::uint64_t salt = (widget_salt != 0ULL) ? widget_salt : derive_trace_salt(steps);
  return render_trace_steps_tree(
      ctx,
      area,
      steps,
      elapsed_sec,
      status,
      expanded,
      [expanded_ptr = &expanded]() noexcept { *expanded_ptr = !*expanded_ptr; },
      salt);
}

}  // namespace orangutan::vkui
