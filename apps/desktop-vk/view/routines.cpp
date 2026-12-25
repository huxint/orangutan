#include "view/routines.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kPaneHeaderHeight = 40.0F;
constexpr std::uint64_t kRoutinesScrollId = widget_id("view.routines.scroll");
constexpr std::uint64_t kRemindersScrollId = widget_id("view.routines.reminders_scroll");
constexpr std::uint64_t kRoutineTitleEditorId = widget_id("view.routines.new_title");
constexpr std::uint64_t kRoutineTriggerEditorId = widget_id("view.routines.new_trigger");
constexpr std::uint64_t kReminderTitleEditorId = widget_id("view.routines.reminder_title");

[[nodiscard]] std::int64_t current_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

[[nodiscard]] std::string format_due_label(std::int64_t due_at_ms, bool completed, std::int64_t now_ms) {
  if (completed)
    return "Done";
  if (due_at_ms <= 0)
    return "Scheduled";
  const std::int64_t diff_ms = due_at_ms - now_ms;
  if (diff_ms <= 0)
    return "Overdue";
  constexpr std::int64_t kMinMs = 60LL * 1000LL;
  constexpr std::int64_t kHourMs = 60LL * kMinMs;
  constexpr std::int64_t kDayMs = 24LL * kHourMs;
  if (diff_ms < kHourMs)
    return std::format("In {}m", std::max<std::int64_t>(1LL, diff_ms / kMinMs));
  if (diff_ms < kDayMs)
    return std::format("In {}h", std::max<std::int64_t>(1LL, diff_ms / kHourMs));
  return std::format("In {}d", std::max<std::int64_t>(1LL, (diff_ms + kDayMs / 2LL) / kDayMs));
}

[[nodiscard]] std::string format_routine_meta(const RoutineView& r, std::int64_t now_ms) {
  constexpr std::string_view kDotSep = " \xC2\xB7 ";
  std::string out;
  const bool has_schedule = !r.schedule_label.empty() && r.schedule_label != "Custom";
  if (has_schedule) {
    out = r.schedule_label;
    if (const std::size_t sep = r.trigger_desc.find(kDotSep); sep != std::string::npos) {
      const std::string_view scope = std::string_view{r.trigger_desc}.substr(sep + kDotSep.size());
      if (!scope.empty()) {
        out.append(kDotSep);
        out.append(scope);
      }
    }
  } else if (!r.trigger_desc.empty()) {
    out = r.trigger_desc;
  } else {
    out = r.schedule_label;
  }
  const std::string last_run = format_relative_time_ms(r.last_run_at_ms, now_ms, r.last_run_label);
  if (!last_run.empty()) {
    if (!out.empty())
      out.append(kDotSep);
    out.append(last_run);
  }
  return out;
}

[[nodiscard]] IconKind routine_icon(RoutineIconKind kind) noexcept {
  switch (kind) {
    case RoutineIconKind::git_branch:
      return IconKind::git_branch;
    case RoutineIconKind::clock:
      return IconKind::clock;
    case RoutineIconKind::calendar:
      return IconKind::calendar;
    case RoutineIconKind::sparkles:
      return IconKind::sparkles;
    case RoutineIconKind::terminal:
      return IconKind::terminal;
  }
  return IconKind::git_branch;
}

void draw_pane_sub_header(UiCtx& ctx, Rect bar, std::string_view title, std::string_view count_text, float pad_x) {
  const Theme& th = ctx.theme;
  const float title_w = draw_text_centered_y(ctx.dl,
                                             ctx.atlas,
                                             bar.x + pad_x,
                                             bar.y,
                                             bar.h,
                                             title,
                                             type::ui,
                                             th.text,
                                             FontStyle::semibold);
  if (!count_text.empty()) {
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         bar.x + pad_x + title_w + 8.0F,
                         bar.y,
                         bar.h,
                         count_text,
                         type::label,
                         th.muted,
                         FontStyle::regular);
  }
}

}  // namespace

TextEditor* active_editor(RoutinesViewState& state, std::uint64_t focus_id) {
  if (focus_id == kReminderTitleEditorId) {
    return &state.reminder_title;
  }
  if (state.creating_routine) {
    if (focus_id == kRoutineTitleEditorId) {
      return &state.routine_title;
    }
    if (focus_id == kRoutineTriggerEditorId) {
      return &state.routine_trigger;
    }
  }
  return nullptr;
}

void render_routines_view(UiCtx& ctx,
                          IntentQueue& intents,
                          const AgentSnapshot& snap,
                          Rect area,
                          RoutinesViewState& state,
                          const std::function<void(std::uint64_t)>& on_set_focus) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const std::int64_t now_ms = current_epoch_ms();

  const float min_left = std::min(std::max(280.0F, area.w * 0.34F), area.w * 0.48F);
  const float max_left = std::max(min_left, std::min(area.w * 0.72F, area.w - 260.0F));
  float stored_left_w = std::clamp(area.w * std::clamp(state.split_ratio, 0.34F, 0.72F), min_left, max_left);
  const VerticalSplitterSpec split_spec{
      .id = widget_id("view.routines.splitter"),
      .bounds = area,
      .default_size = std::clamp(area.w * 0.56F, min_left, max_left),
      .min_size = min_left,
      .max_size = max_left,
      .anchor_right = false,
  };
  const VerticalSplitterResult split_res = begin_vertical_splitter(ctx, split_spec, stored_left_w, true);
  if (split_res.changed && area.w > 1.0F) {
    state.split_ratio = std::clamp(stored_left_w / area.w, 0.34F, 0.72F);
  }
  const float divider_x = split_res.divider_x;
  const Rect left_pane{area.x, area.y, std::max(0.0F, divider_x - area.x), area.h};
  const Rect right_pane{divider_x + 4.0F, area.y, std::max(0.0F, area.x + area.w - (divider_x + 4.0F)), area.h};

  const ContentColumn left_col =
      smooth_content_column(ctx, widget_id("routines.left.col_x"), left_pane, 760.0F, 14.0F, 28.0F, 10.0F);
  const float left_x = std::round(left_col.x);
  const float left_w = std::max(120.0F, left_col.w);
  const float left_hdr_pad = std::max(14.0F, left_x - left_pane.x);

  const auto active_routines =
      static_cast<std::size_t>(std::ranges::count_if(snap.routines, [](const RoutineView& r) { return r.enabled; }));
  draw_pane_sub_header(ctx,
                       Rect{left_pane.x, left_pane.y, left_pane.w, kPaneHeaderHeight},
                       "Triggers",
                       std::format("{} active", active_routines),
                       left_hdr_pad);

  const Rect trig_vp{left_pane.x,
                     left_pane.y + kPaneHeaderHeight,
                     left_pane.w,
                     std::max(0.0F, left_pane.h - kPaneHeaderHeight)};
  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(trig_vp);

  float ly = trig_vp.y - state.scroll.scroll_y;
  const float left_start_y = ly;

  if (state.creating_routine) {
    constexpr float kDrawerH = 148.0F;
    const Rect drawer{left_x - 10.0F, ly + 4.0F, left_w + 20.0F, kDrawerH - 8.0F};
    ctx.dl.rect(drawer, 10.0F, th.panel);

    const float fx = left_x;
    const float fw = left_w;
    float fy = drawer.y + 14.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, 32.0F},
        state.routine_title,
        kRoutineTitleEditorId,
        "Trigger title",
        ctx.active_focus_id == kRoutineTitleEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kRoutineTitleEditorId);
          }
        },
        type::ui);
    fy += 40.0F;

    draw_text_box(
        ctx,
        Rect{fx, fy, fw, 32.0F},
        state.routine_trigger,
        kRoutineTriggerEditorId,
        "Schedule or condition",
        ctx.active_focus_id == kRoutineTriggerEditorId,
        [on_set_focus]() {
          if (on_set_focus) {
            on_set_focus(kRoutineTriggerEditorId);
          }
        },
        type::ui);
    fy += 42.0F;

    const bool can_add = !trim_copy(state.routine_title.text()).empty();
    draw_button(
        ctx,
        Rect{fx + fw - 84.0F, fy, 84.0F, 28.0F},
        "Add",
        ButtonVariant::primary,
        [&intents, &state]() {
          const std::string title = trim_copy(state.routine_title.text());
          if (title.empty()) {
            return;
          }
          std::string trig = trim_copy(state.routine_trigger.text());
          if (trig.empty()) {
            trig = "Manual trigger";
          }
          intents.push(AddRoutineIntent{
              .title = title,
              .trigger_desc = trig,
              .schedule_label = "Custom",
              .icon_kind = RoutineIconKind::git_branch,
          });
          state.routine_title.clear();
          state.routine_trigger.clear();
          state.creating_routine = false;
        },
        IconKind::plus,
        can_add);
    draw_button(ctx, Rect{fx + fw - 162.0F, fy, 70.0F, 28.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
      state.creating_routine = false;
    });

    ly += kDrawerH + 6.0F;
  }

  if (snap.routines.empty()) {
    draw_text(ctx.dl, ctx.atlas, left_x, ly + 20.0F, "No triggers configured", type::ui, th.muted);
    ly += 52.0F;
  } else {
    constexpr float kRowH = 66.0F;
    constexpr float kIconWell = 30.0F;
    constexpr float kBtnW = 24.0F;
    constexpr float kSwitchHalfW = 18.0F;
    constexpr float kCtrlGap = 10.0F;
    constexpr float kRightCtrlW = kBtnW + kCtrlGap + (kSwitchHalfW * 2.0F) + kCtrlGap + kBtnW + 12.0F;

    for (std::size_t i = 0U; i < snap.routines.size(); ++i) {
      const RoutineView& r = snap.routines[i];
      const Rect row{trig_vp.x, ly, trig_vp.w, kRowH};

      if (ly + kRowH >= trig_vp.y - 4.0F && ly <= trig_vp.y + trig_vp.h + 4.0F) {
        if (ctx.is_hovered(row)) {
          ctx.dl.rect(Rect{left_x - 10.0F, row.y + 3.0F, left_w + 20.0F, row.h - 6.0F},
                      8.0F,
                      th.hover.with_alpha(0.55F));
        }

        const Rect icon_well{left_x, row.center_y() - kIconWell * 0.5F, kIconWell, kIconWell};
        ctx.dl.rect(icon_well, 8.0F, r.enabled ? th.accent_soft : th.panel);
        ctx.dl.icon(routine_icon(r.icon_kind),
                    icon_well.center_x(),
                    icon_well.center_y(),
                    14.5F,
                    r.enabled ? th.accent : th.muted);

        const float tx = icon_well.x + icon_well.w + 14.0F;
        const float text_w = std::max(60.0F, left_w - kIconWell - 14.0F - kRightCtrlW);
        draw_text_ellipsis(ctx.dl,
                           ctx.atlas,
                           tx,
                           row.y + 14.0F,
                           text_w,
                           r.title,
                           type::ui,
                           r.enabled ? th.text : th.subtext,
                           FontStyle::semibold);

        const std::string meta = format_routine_meta(r, now_ms);
        if (!meta.empty()) {
          draw_text_ellipsis(ctx.dl,
                             ctx.atlas,
                             tx,
                             row.y + 36.0F,
                             text_w,
                             meta,
                             type::label,
                             th.muted,
                             FontStyle::regular);
        }

        const float switch_cy = row.center_y();
        const float right_edge = left_x + left_w;
        const float trash_x = right_edge - kBtnW;
        const float switch_cx = trash_x - kCtrlGap - kSwitchHalfW;
        const float play_x = switch_cx - kSwitchHalfW - kCtrlGap - kBtnW;

        const std::uint64_t routine_hash = widget_id(r.id);
        draw_icon_button(
            ctx,
            Rect{play_x, switch_cy - 12.0F, kBtnW, 24.0F},
            IconKind::play,
            [&intents, routines = snap.routines, idx = i]() {
              if (idx < routines.size()) {
                intents.push(RunRoutineNowIntent{.routine_id = routines[idx].id, .title = routines[idx].title});
              }
            },
            "Run now in Chat",
            false,
            11.0F,
            7.0F,
            widget_id("routines.run", routine_hash));

        draw_toggle_row_switch(ctx,
                               switch_cx,
                               switch_cy,
                               r.enabled,
                               [&intents, routines = snap.routines, idx = i](bool next) {
                                 if (idx >= routines.size()) {
                                   return;
                                 }
                                 intents.push(ToggleRoutineIntent{.routine_id = routines[idx].id, .enabled = next});
                                 intents.push(ShowToastIntent{
                                     .text = std::format("{} {}", next ? "Enabled" : "Paused", routines[idx].title),
                                 });
                               });

        draw_icon_button(
            ctx,
            Rect{trash_x, switch_cy - 12.0F, kBtnW, 24.0F},
            IconKind::trash,
            [&intents, routines = snap.routines, idx = i]() {
              if (idx < routines.size()) {
                intents.push(DeleteRoutineIntent{.routine_id = routines[idx].id});
              }
            },
            "Delete",
            false,
            13.0F,
            7.0F,
            widget_id("routines.del", routine_hash));
      }

      ly += kRowH;
    }
  }

  ly += 16.0F;
  draw_scroll_fade(ctx.dl, trig_vp, th.surface, state.scroll.scroll_y, 16.0F);
  ctx.pop_clip();

  state.scroll.set_bounds(ly - left_start_y, trig_vp.h);
  ctx.register_scroll_region(trig_vp, &state.scroll);
  draw_scrollbar(ctx, trig_vp, state.scroll, kRoutinesScrollId);

  if (right_pane.w <= 40.0F) {
    draw_vertical_splitter(ctx, split_spec, split_res, true);
    return;
  }

  const ContentColumn right_col =
      smooth_content_column(ctx, widget_id("routines.right.col_x"), right_pane, 560.0F, 14.0F, 24.0F, 10.0F);
  const float qa_x = std::round(right_col.x);
  const float qa_w = std::max(80.0F, right_col.w);
  const float right_hdr_pad = std::max(14.0F, qa_x - right_pane.x);

  const auto open_reminders = static_cast<std::size_t>(
      std::ranges::count_if(snap.reminders, [](const ReminderView& rem) { return !rem.completed; }));
  draw_pane_sub_header(ctx,
                       Rect{right_pane.x, right_pane.y, right_pane.w, kPaneHeaderHeight},
                       "Reminders",
                       std::format("{} open", open_reminders),
                       right_hdr_pad);

  float qy = right_pane.y + kPaneHeaderHeight + 12.0F;

  draw_text_box(
      ctx,
      Rect{qa_x, qy, qa_w, 32.0F},
      state.reminder_title,
      kReminderTitleEditorId,
      "Remind me…",
      ctx.active_focus_id == kReminderTitleEditorId,
      [on_set_focus]() {
        if (on_set_focus) {
          on_set_focus(kReminderTitleEditorId);
        }
      },
      type::ui);
  qy += 40.0F;

  constexpr std::array<std::string_view, 3> kDelayLabelsWide{"+30m", "+2h", "Tomorrow"};
  constexpr std::array<std::string_view, 3> kDelayLabelsCompact{"+30m", "+2h", "+1d"};
  constexpr float kAddBtnW = 58.0F;
  const float delay_w = std::min(228.0F, std::max(132.0F, qa_w - kAddBtnW - 8.0F));
  const auto& delay_labels = (delay_w >= 176.0F) ? kDelayLabelsWide : kDelayLabelsCompact;
  draw_segmented_control(
      ctx,
      Rect{qa_x, qy, delay_w, 28.0F},
      delay_labels,
      std::clamp(state.reminder_delay_idx, 0, 2),
      [&state](int idx) { state.reminder_delay_idx = idx; },
      type::label);

  const bool can_add_rem = !trim_copy(state.reminder_title.text()).empty();
  draw_button(
      ctx,
      Rect{qa_x + qa_w - kAddBtnW, qy, kAddBtnW, 28.0F},
      "Add",
      ButtonVariant::primary,
      [&intents, &state]() {
        const std::string title = trim_copy(state.reminder_title.text());
        if (title.empty()) {
          return;
        }
        std::int64_t offset_ms = 30LL * 60LL * 1000LL;
        if (state.reminder_delay_idx == 1) {
          offset_ms = 2LL * 60LL * 60LL * 1000LL;
        } else if (state.reminder_delay_idx == 2) {
          offset_ms = 24LL * 60LL * 60LL * 1000LL;
        }
        intents.push(AddReminderIntent{.title = title, .due_at_ms = current_epoch_ms() + offset_ms});
        state.reminder_title.clear();
      },
      std::nullopt,
      can_add_rem);

  const float rem_list_top = qy + 28.0F + 12.0F;

  const Rect rem_vp{right_pane.x,
                    rem_list_top,
                    right_pane.w,
                    std::max(0.0F, right_pane.y + right_pane.h - rem_list_top)};
  state.reminders_scroll.step(ctx.dt_sec);
  ctx.push_clip(rem_vp);

  float ry = rem_vp.y - state.reminders_scroll.scroll_y;
  const float right_start_y = ry;

  if (snap.reminders.empty()) {
    draw_text(ctx.dl, ctx.atlas, qa_x, ry + 18.0F, "No reminders", type::ui, th.muted);
    ry += 48.0F;
  } else {
    constexpr float kRemRowH = 54.0F;
    for (std::size_t i = 0U; i < snap.reminders.size(); ++i) {
      const ReminderView& rem = snap.reminders[i];
      const Rect row{rem_vp.x, ry, rem_vp.w, kRemRowH};

      if (ry + kRemRowH >= rem_vp.y - 4.0F && ry <= rem_vp.y + rem_vp.h + 4.0F) {
        const bool row_hov = ctx.is_hovered(row);
        if (row_hov) {
          ctx.dl.rect(Rect{qa_x - 8.0F, row.y + 2.0F, qa_w + 16.0F, row.h - 4.0F}, 8.0F, th.hover.with_alpha(0.65F));
        }

        const Rect cb_rect{qa_x, row.center_y() - 8.5F, 17.0F, 17.0F};
        if (rem.completed) {
          ctx.dl.rect(cb_rect, 4.5F, th.accent);
          ctx.dl.icon(IconKind::check, cb_rect.center_x(), cb_rect.center_y(), 10.5F, th.on_accent);
        } else {
          ctx.dl.rect(cb_rect, 4.5F, th.surface, row_hov ? th.accent : th.line_strong, 1.3F);
        }

        ctx.add_hit(
            Rect{row.x, row.y, std::max(40.0F, (qa_x + qa_w - 28.0F) - row.x), row.h},
            [&intents, reminders = snap.reminders, idx = i, next = !rem.completed]() {
              if (idx < reminders.size()) {
                intents.push(ToggleReminderIntent{.reminder_id = reminders[idx].id, .completed = next});
              }
            },
            CursorKind::pointer);

        const float text_x = cb_rect.x + cb_rect.w + 10.0F;
        const float text_max_w = std::max(40.0F, (qa_x + qa_w - 30.0F) - text_x);
        const float drawn_tw = draw_text_ellipsis(ctx.dl,
                                                  ctx.atlas,
                                                  text_x,
                                                  row.y + 9.0F,
                                                  text_max_w,
                                                  rem.title,
                                                  type::ui,
                                                  rem.completed ? th.muted : th.text,
                                                  rem.completed ? FontStyle::regular : FontStyle::medium);
        if (rem.completed) {
          const FontMetrics fm = ctx.atlas.metrics(type::ui, FontStyle::regular);
          const float strike_y = std::round(row.y + 9.0F + fm.ascent - fm.cap_height * 0.42F);
          ctx.dl.divider(text_x, strike_y, std::min(drawn_tw, text_max_w), th.muted, 1.0F);
        }

        const std::string due = format_due_label(rem.due_at_ms, rem.completed, now_ms);
        const Color due_col = (due == "Overdue") ? th.red : th.muted;
        draw_text(ctx.dl, ctx.atlas, text_x, row.y + 29.0F, due, type::meta, due_col, FontStyle::regular);

        draw_icon_button(
            ctx,
            Rect{qa_x + qa_w - 24.0F, row.center_y() - 12.0F, 24.0F, 24.0F},
            IconKind::trash,
            [&intents, reminders = snap.reminders, idx = i]() {
              if (idx < reminders.size()) {
                intents.push(DeleteReminderIntent{.reminder_id = reminders[idx].id});
              }
            },
            "Delete",
            false,
            13.0F,
            7.0F,
            widget_id("reminders.del", widget_id(rem.id)));
      }

      ry += kRemRowH;
    }
  }

  ry += 16.0F;
  ctx.pop_clip();

  state.reminders_scroll.set_bounds(ry - right_start_y, rem_vp.h);
  ctx.register_scroll_region(rem_vp, &state.reminders_scroll);
  draw_scrollbar(ctx, rem_vp, state.reminders_scroll, kRemindersScrollId);
  draw_vertical_splitter(ctx, split_spec, split_res, true);
}

}  // namespace orangutan::vkui
