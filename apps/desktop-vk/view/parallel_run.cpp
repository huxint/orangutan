#include "view/parallel_run.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/ui_ctx.hpp"
#include "view/draw.hpp"
#include "view/parallel_run_internal.hpp"

namespace orangutan::vkui {
namespace {

using namespace parallel_run_detail;

constexpr float kPi = std::numbers::pi_v<float>;

[[nodiscard]] Color outer_shell_bg(const Theme& th) noexcept {
  return th.surface;
}

[[nodiscard]] Color inner_canvas_bg(const Theme& th) noexcept {
  return th.panel;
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

[[nodiscard]] std::string format_tokens_short(std::uint64_t tokens) {
  if (tokens >= 1'000'000ULL) {
    return std::format("{:.1f}m", static_cast<double>(tokens) / 1'000'000.0);
  }
  if (tokens >= 1'000ULL) {
    return std::format("{:.1f}k", static_cast<double>(tokens) / 1'000.0);
  }
  return std::format("{}", tokens);
}

void draw_status_pill(UiCtx& ctx,
                      float right_x,
                      float center_y,
                      std::string_view phase,
                      std::size_t working_count,
                      bool animate) {
  const Theme& th = ctx.theme;
  std::string label;
  Color bg = th.accent_soft;
  Color fg = accent_pill_fg(th);
  Color dot_col = th.accent;
  std::optional<IconKind> lead_icon;
  bool pulse_dot = false;

  if (phase == "done") {
    label = "Done";
    bg = th.green_soft;
    fg = th.green;
    lead_icon = IconKind::check;
  } else if (phase == "failed" || phase == "error") {
    label = "Failed";
    bg = th.red_soft;
    fg = th.red;
    lead_icon = IconKind::close;
  } else if (phase == "stopped") {
    label = "Stopped";
    bg = th.fill(1.2F);
    fg = th.subtext;
    lead_icon = IconKind::stop;
  } else if (phase == "waiting") {
    label = "Waiting";
    bg = th.amber_soft;
    fg = th.amber;
    dot_col = th.amber;
    pulse_dot = animate;
  } else if (phase == "planning") {
    label = "Planning";
    dot_col = th.dark ? th.blue : th.accent;
    pulse_dot = animate;
  } else if (phase == "writing") {
    label = "Writing";
    dot_col = th.dark ? th.blue : th.accent;
    pulse_dot = animate;
  } else {
    const std::size_t n = std::max<std::size_t>(1U, working_count);
    label = std::format("{} working", n);
    dot_col = th.dark ? th.blue : th.accent;
    pulse_dot = animate;
  }

  constexpr float kPillH = 24.0F;
  const float text_w = ctx.atlas.measure_text(label, type::label, FontStyle::medium);
  const float lead_w = lead_icon.has_value() ? 15.0F : 12.0F;
  const float pill_w = std::ceil(10.0F + lead_w + text_w + 11.0F);
  const Rect pill{right_x - pill_w, center_y - kPillH * 0.5F, pill_w, kPillH};

  ctx.dl.pill(pill, bg);
  if (lead_icon.has_value()) {
    ctx.dl.icon(*lead_icon, pill.x + 14.5F, pill.center_y(), 10.5F, fg, 1.65F);
  } else {
    const float dot_x = pill.x + 13.0F;
    if (pulse_dot && ctx.time_sec > 0.0F) {
      const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.2F);
      ctx.dl.circle(dot_x, pill.center_y(), 4.8F + pulse * 1.1F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.4F)));
    }
    ctx.dl.circle(dot_x, pill.center_y(), 3.0F, dot_col);
  }
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       pill.x + 10.0F + lead_w,
                       pill.y,
                       pill.h,
                       label,
                       type::label,
                       fg,
                       FontStyle::medium);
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
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       draw_r.x + (draw_r.w - tw) * 0.5F,
                       draw_r.y,
                       draw_r.h,
                       label,
                       type::label,
                       fg,
                       style);
  if (interactive) {
    ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
  }
}

}  // namespace

namespace parallel_run_detail {

Color faint_ink(const Theme& th) noexcept {
  return lerp_color(th.muted, th.surface, th.dark ? 0.22F : 0.16F);
}

Color connector_color(const Theme& th, Color surface_bg, RunStepStatus status) noexcept {
  if (status == RunStepStatus::pending) {
    return lerp_color(surface_bg, th.line_strong, th.dark ? 0.65F : 0.72F);
  }
  const Color base = semantic_color(th, status);
  return lerp_color(surface_bg, base, th.dark ? 0.56F : 0.50F);
}

IconKind step_icon_kind(RunStepIcon icon) noexcept {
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

IconKind step_icon_for_status(RunStepIcon icon, RunStepStatus status) noexcept {
  if (status == RunStepStatus::waiting_approval) {
    return IconKind::alert_circle;
  }
  if (status == RunStepStatus::failed) {
    return IconKind::close;
  }
  return step_icon_kind(icon);
}

Color step_icon_color(const Theme& th, RunStepStatus status, RunStepIcon icon) noexcept {
  switch (status) {
    case RunStepStatus::running:
      return th.dark ? th.blue : th.accent;
    case RunStepStatus::retrying:
    case RunStepStatus::waiting_approval:
      return th.amber;
    case RunStepStatus::failed:
      return th.red;
    case RunStepStatus::done:
      return (icon == RunStepIcon::check) ? th.green : lerp_color(th.muted, th.green, th.dark ? 0.35F : 0.28F);
    case RunStepStatus::pending:
      return th.muted;
  }
  return th.muted;
}

std::string format_elapsed(float sec) {
  return std::format("{:.1f}s", std::max(0.0F, sec));
}

void draw_tree_elbow(DrawList& dl, float x0, float y0, float x1, float y1, Color col, float r, float thick) {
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

void draw_spinner_arc(DrawList& dl, float cx, float cy, float radius, Color col, float time_sec, float thick) {
  dl.ring(cx, cy, radius + thick * 0.5F, thick, col.with_alpha(0.20F));
  dl.arc(cx, cy, radius, -kPi * 0.5F + time_sec * 4.6F, 3.9F, thick, col);
}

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
  draw_text_centered_y(ctx.dl, ctx.atlas, x, box_y, box_h, text, font_size, base_col, style, max_width, true);
  if (text_w <= 4.0F) {
    return;
  }

  const float sweep = std::fmod(ctx.time_sec * 120.0F, text_w + 90.0F) - 45.0F;
  const Color mid_col = lerp_color(base_col, highlight_col, 0.52F);

  ctx.dl.push_clip(Rect{x + sweep - 10.0F, box_y - 2.0F, 64.0F, box_h + 4.0F});
  draw_text_centered_y(ctx.dl, ctx.atlas, x, box_y, box_h, text, font_size, mid_col, style, max_width, true);
  ctx.dl.pop_clip();

  ctx.dl.push_clip(Rect{x + sweep, box_y - 2.0F, 36.0F, box_h + 4.0F});
  draw_text_centered_y(ctx.dl, ctx.atlas, x, box_y, box_h, text, font_size, highlight_col, style, max_width, true);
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

}  // namespace parallel_run_detail

float render_parallel_run_card(UiCtx& ctx,
                               IntentQueue& intents,
                               const ParallelRunView& run,
                               ParallelRunUiState& ui_state,
                               Rect area,
                               bool animate) {
  prune_parallel_run_ui_state(ui_state, run);

  const Theme& th = ctx.theme;
  const TreeMetrics tm = tree_metrics_for_width(area.w);
  const ResolvedRunFrame frame = resolve_run_frame(run, ui_state);
  const CardLayout lay = compute_card_layout(ctx.atlas, ctx.motion, run, ui_state, frame, area.w);
  const Rect shell{area.x, area.y, area.w, lay.total_h};

  const Rect clip = ctx.current_clip();
  const float clip_top = clip.y - 16.0F;
  const float clip_bot = clip.bottom() + 16.0F;
  if (shell.bottom() < clip_top || shell.y > clip_bot) {
    return lay.total_h;
  }

  const Color shell_bg = outer_shell_bg(th);
  const Color canvas_bg = inner_canvas_bg(th);

  // 1. Outer shell
  ctx.dl.rect(shell, kOuterRadius, shell_bg);

  // 2. Top Header
  const float hdr_pad_x = tm.compact ? 4.0F : 16.0F;
  if (shell.y + kTopHeaderH >= clip_top && shell.y <= clip_bot) {
    const float hdr_cy = shell.y + kTopHeaderH * 0.5F;
    const Rect icon_badge{shell.x + hdr_pad_x, hdr_cy - 13.0F, 26.0F, 26.0F};
    ctx.dl.rect(icon_badge, 8.0F, th.accent_soft);
    ctx.dl.icon(IconKind::git_branch, icon_badge.center_x(), icon_badge.center_y(), 14.0F, accent_pill_fg(th), 1.50F);

    draw_status_pill(ctx, shell.x + shell.w - hdr_pad_x, hdr_cy, frame.phase, frame.working_count, animate);

    const float status_reserve = tm.compact ? 92.0F : 112.0F;
    const float title_x = icon_badge.x + icon_badge.w + 9.0F;
    const float title_max_w = std::max(48.0F, shell.x + shell.w - hdr_pad_x - status_reserve - title_x);
    const FontMetrics title_fm = ctx.atlas.metrics(type::body, FontStyle::semibold);
    const float hdr_baseline = shell.y + title_fm.baseline_offset_for_center(kTopHeaderH);

    const std::string_view title_text =
        run.title.empty() ? std::string_view{"Agent team"} : std::string_view{run.title};
    const float nat_title_w = ctx.atlas.measure_text(title_text, type::body, FontStyle::semibold);
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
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
        draw_text_baseline(ctx.dl,
                           ctx.atlas,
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
  }

  // 3. Recessed execution-tree canvas
  const Rect canvas{shell.x + kInnerInsetX, shell.y + kTopHeaderH, lay.canvas_w, lay.canvas_h};
  if (canvas.bottom() >= clip_top && canvas.y <= clip_bot) {
    ctx.dl.rect(canvas, kInnerRadius, canvas_bg, th.line_soft, 1.0F);

    const float cx0 = canvas.x + tm.canvas_pad_x;
    const float canvas_right = canvas.x + canvas.w - tm.canvas_pad_x;
    const float query_y = canvas.y + kCanvasPadTop;

    if (query_y + lay.query_h >= clip_top && query_y <= clip_bot) {
      const FontMetrics query_fm = ctx.atlas.metrics(type::ui, FontStyle::medium);
      ctx.dl.circle(cx0 + tm.level0_icon_off, query_y + query_fm.ascent - query_fm.cap_height * 0.5F, 3.0F, th.text);
      draw_wrapped(ctx.dl,
                   ctx.atlas,
                   cx0 + tm.level0_text_off,
                   query_y,
                   run.query,
                   type::ui,
                   th.text,
                   std::max(60.0F, lay.inner_w - tm.level0_text_off),
                   FontStyle::medium);
    }

    if (frame.show_planning_hint) {
      const float py = query_y + lay.query_h + 6.0F;
      if (py + kSplitRowH + 32.0F >= clip_top && py <= clip_bot) {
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
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 pill.x + 22.0F,
                                 pill.y,
                                 pill.h,
                                 mem.name,
                                 type::meta,
                                 th.subtext,
                                 FontStyle::medium);
            mx += pw + 6.0F;
          }
        }
      }
    } else if (frame.show_split_line) {
      const float split_y = canvas.y + lay.split_y;
      const float split_cy = split_y + kSplitRowH * 0.5F;
      const float spine1_x = cx0 + tm.level0_icon_off;

      if (split_y + kSplitRowH >= clip_top && split_y <= clip_bot) {
        ctx.dl.icon(IconKind::git_branch, spine1_x, split_cy, 13.0F, th.muted, 1.40F);
        const std::string split_label = run.branches.size() == 1U
                                            ? std::string{"Split into 1 parallel task"}
                                            : std::format("Split into {} parallel tasks", run.branches.size());
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             cx0 + tm.level0_text_off,
                             split_y,
                             kSplitRowH,
                             split_label,
                             type::label,
                             th.muted,
                             FontStyle::regular,
                             std::max(60.0F, lay.inner_w - tm.level0_text_off),
                             true);
      }

      // Level-1 spine + rounded elbows bottom-to-top so upper fillets sit over lower color transitions.
      if (!frame.branches.empty()) {
        std::vector<float> br_cys;
        br_cys.reserve(frame.branches.size());
        for (const auto& bl : lay.branches) {
          br_cys.push_back(canvas.y + bl.y_offset + 14.0F);
        }
        const float spine_root_y = split_cy + 8.0F;
        for (std::size_t bi = frame.branches.size(); bi-- > 0U;) {
          const float seg_top = (bi == 0U) ? spine_root_y : std::max(spine_root_y, br_cys[bi - 1U] - kElbowRadius);
          if (br_cys[bi] < clip_top || seg_top > clip_bot) {
            continue;
          }
          const Color col = connector_color(th, canvas_bg, frame.branches[bi].status);
          draw_tree_elbow(ctx.dl, spine1_x, seg_top, cx0 + tm.level1_arm_end, br_cys[bi], col);
        }
      }

      // Branches
      for (std::size_t bi = 0U; bi < frame.branches.size(); ++bi) {
        const auto& br = frame.branches[bi];
        const auto& bl = lay.branches[bi];
        const ParallelRunBranch& src = *br.source;
        const float br_y = canvas.y + bl.y_offset;
        const float body_bottom = br_y + bl.header_h + bl.body_h;
        if (body_bottom < clip_top || br_y > clip_bot) {
          continue;
        }

        const float br_cy = br_y + 14.0F;
        const float br_mark_cx = cx0 + tm.level1_mark_off;

        if (br_y + bl.header_h >= clip_top && br_y <= clip_bot) {
          const Rect hdr_hit{br_mark_cx - 9.0F,
                             br_y,
                             std::max(40.0F, canvas_right - (br_mark_cx - 9.0F) + 4.0F),
                             bl.header_h};
          const bool hdr_hovered = ctx.is_hovered(hdr_hit);
          const float hdr_hov =
              ctx.smooth(widget_id("prun.branch.hov", bl.branch_hash), hdr_hovered ? 1.0F : 0.0F, 18.0F);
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

          const float chev_cx = canvas_right - 5.0F;
          ctx.dl.icon(br.expanded ? IconKind::chevron_down : IconKind::chevron_right, chev_cx, br_cy, 10.5F, th.muted);

          const std::string dur_str = format_elapsed(br.elapsed_sec);
          const float dur_w = ctx.atlas.measure_text(dur_str, type::label, FontStyle::regular);
          const float dur_x = chev_cx - 12.0F - dur_w;
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               dur_x,
                               br_y,
                               28.0F,
                               dur_str,
                               type::label,
                               th.muted,
                               FontStyle::regular);

          const float title_avail = std::max(40.0F, dur_x - 8.0F - (cx0 + tm.level1_title_off));
          const bool has_member_meta = !src.member_name.empty() || !src.member_role.empty();
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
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
            const std::string mem_line = (!src.member_name.empty() && !src.member_role.empty())
                                             ? std::format("{} · {}", src.member_name, src.member_role)
                                             : (!src.member_name.empty() ? src.member_name : src.member_role);
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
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

          ctx.add_hit(
              hdr_hit,
              [&ui_state, id = src.id, cur_expanded = br.expanded]() {
                ui_state.user_toggled[id] = true;
                ui_state.branch_expanded[id] = !cur_expanded;
              },
              CursorKind::pointer);
        }

        // Nested Level-2 body
        const float spine2_x = br_mark_cx;
        const float expand_t = bl.expand_t;
        const float summary_alpha = 1.0F - expand_t;
        const bool clip_body = (expand_t > 0.01F && expand_t < 0.99F);

        if (bl.body_h > 0.5F &&
            ((bl.show_summary && summary_alpha > 0.01F) || (!br.steps.empty() && expand_t > 0.01F))) {
          if (clip_body) {
            const float clip_top_y = br_cy + 7.5F;
            ctx.push_clip(Rect{canvas.x + 1.0F,
                               clip_top_y,
                               std::max(0.0F, canvas.w - 2.0F),
                               std::max(0.0F, body_bottom - clip_top_y)});
          }

          const float prev_opacity = ctx.dl.opacity();

          if (bl.show_summary && summary_alpha > 0.01F) {
            const float sum_y = br_y + bl.header_h;
            if (sum_y + kSummaryRowH >= clip_top && sum_y <= clip_bot) {
              ctx.dl.set_opacity(prev_opacity * summary_alpha);
              const float sum_cy = sum_y + kSummaryRowH * 0.5F;
              const Color sum_elbow_col = connector_color(th, canvas_bg, br.status);
              draw_tree_elbow(ctx.dl, spine2_x, br_cy + 8.0F, cx0 + tm.level2_arm_end, sum_cy, sum_elbow_col);

              const IconKind sum_icon = (br.status == RunStepStatus::failed) ? IconKind::alert_circle : IconKind::check;
              const Color sum_icon_col = (br.status == RunStepStatus::failed) ? th.red : th.green;
              ctx.dl.icon(sum_icon, cx0 + tm.level2_icon_off, sum_cy, 12.0F, sum_icon_col, 1.55F);
              draw_text_centered_y(ctx.dl,
                                   ctx.atlas,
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
          }

          if (!br.steps.empty() && expand_t > 0.01F) {
            ctx.dl.set_opacity(prev_opacity * expand_t);
            const bool steps_interactive = (expand_t > 0.35F);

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
              if (step_cys[si] < clip_top || seg_top > clip_bot) {
                continue;
              }
              const Color step_elbow_col = connector_color(th, canvas_bg, br.steps[si].status);
              draw_tree_elbow(ctx.dl, spine2_x, seg_top, cx0 + tm.level2_arm_end, step_cys[si], step_elbow_col);
            }

            for (std::size_t si = 0U; si < br.steps.size(); ++si) {
              const auto& st = br.steps[si];
              const float sh = (si < bl.step_heights.size()) ? bl.step_heights[si] : kStepRowH;
              const float sy = step_ys[si];
              if (sy + sh < clip_top || sy > clip_bot) {
                continue;
              }
              const bool wrap_btns = (si < bl.step_buttons_wrapped.size()) && bl.step_buttons_wrapped[si];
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
                const float text_max_w =
                    wrap_btns ? std::max(40.0F, appr_box.x + appr_box.w - 10.0F - (cx0 + tm.level2_text_off))
                              : std::max(40.0F, deny_x - 10.0F - (cx0 + tm.level2_text_off));

                draw_text_centered_y(ctx.dl,
                                     ctx.atlas,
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
                const Color icon_col = step_icon_color(th, st.status, st.icon);
                ctx.dl.icon(step_icon_for_status(st.icon, st.status),
                            cx0 + tm.level2_icon_off,
                            row_cy,
                            12.0F,
                            icon_col,
                            1.40F);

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
                  draw_text_centered_y(ctx.dl,
                                       ctx.atlas,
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
                  draw_text_centered_y(ctx.dl,
                                       ctx.atlas,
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
                  draw_text_centered_y(ctx.dl,
                                       ctx.atlas,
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

    // 4. Answer Synthesis Section
    if (lay.answer_t > 0.005F && lay.answer_visible_h > 0.5F) {
      const float ans_top = canvas.y + lay.answer_top_y;
      if (ans_top + lay.answer_visible_h >= clip_top && ans_top <= clip_bot) {
        const bool clip_answer = (lay.answer_t < 0.99F);
        if (clip_answer) {
          ctx.push_clip(Rect{canvas.x + 1.0F, ans_top, std::max(0.0F, canvas.w - 2.0F), lay.answer_visible_h});
        }
        const float prev_opacity = ctx.dl.opacity();
        ctx.dl.set_opacity(prev_opacity * lay.answer_t);

        float ay = canvas.y + lay.answer_y + 12.0F;

        if (ay + 22.0F >= clip_top && ay <= clip_bot) {
          if (frame.answer_writing) {
            ctx.dl.icon(IconKind::edit,
                        cx0 + tm.level0_icon_off,
                        ay + 11.0F,
                        13.0F,
                        th.dark ? th.blue : th.accent,
                        1.45F);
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
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 cx0 + tm.level0_text_off,
                                 ay,
                                 22.0F,
                                 "Answer",
                                 type::ui,
                                 th.text,
                                 FontStyle::semibold);
          }
        }
        ay += 22.0F;

        if (!run.answer_lead.empty()) {
          ay += 6.0F;
          if (ay + lay.answer_lead_h >= clip_top && ay <= clip_bot) {
            draw_wrapped(ctx.dl,
                         ctx.atlas,
                         cx0,
                         ay,
                         run.answer_lead,
                         type::ui,
                         th.text,
                         lay.inner_w,
                         FontStyle::medium);
          }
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
            const float step_h = ph * pt_t;
            if (ay + step_h >= clip_top && ay <= clip_bot) {
              ctx.dl.set_opacity(prev_opacity * lay.answer_t * pt_t);
              const Rect num_box{cx0, ay + badge_center_off - 9.0F, 18.0F, 18.0F};
              ctx.dl.rect(num_box, 5.0F, shell_bg);
              const std::string idx_str = std::to_string(pi + 1U);
              const float idx_w = ctx.atlas.measure_text(idx_str, type::meta, FontStyle::mono);
              draw_text_centered_y(ctx.dl,
                                   ctx.atlas,
                                   num_box.x + (num_box.w - idx_w) * 0.5F,
                                   num_box.y,
                                   num_box.h,
                                   idx_str,
                                   type::meta,
                                   th.subtext,
                                   FontStyle::mono);
              draw_wrapped(ctx.dl,
                           ctx.atlas,
                           cx0 + 28.0F,
                           ay,
                           run.answer_points[pi],
                           type::ui,
                           th.text,
                           point_w,
                           FontStyle::regular);
            }
            const float gap_after = (pi + 1U < lay.answer_point_ts.size() && lay.answer_point_ts[pi + 1U] > 0.005F)
                                        ? (6.0F * lay.answer_point_ts[pi + 1U])
                                        : 0.0F;
            ay += step_h + gap_after;
          }
        }

        ctx.dl.set_opacity(prev_opacity);
        if (clip_answer) {
          ctx.pop_clip();
        }
      }
    }
  }

  // 5. Bottom Telemetry & Action Strip
  const float strip_y = canvas.y + canvas.h;
  if (strip_y + kBottomStripH >= clip_top && strip_y <= clip_bot) {
    const float strip_cy = strip_y + kBottomStripH * 0.5F;
    const Color faint = faint_ink(th);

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
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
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
      draw_text_centered_y(ctx.dl, ctx.atlas, mx, label_y, 13.0F, m.label, type::meta, faint, FontStyle::regular);
      draw_text_centered_y(ctx.dl, ctx.atlas, mx, value_y, 18.0F, m.value, type::ui, th.text, FontStyle::semibold);
      mx += std::max(col_w, col_min) + col_gap;
    }
  }

  return lay.total_h;
}

}  // namespace orangutan::vkui
