#include "view/tasks.hpp"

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
#include "view/parallel_run.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kTasksFilterBarHeight = 40.0F;
constexpr float kTasksMinSplitRatio = 0.22F;
constexpr float kTasksMaxSplitRatio = 0.54F;
constexpr float kTasksMaxLeftWidth = 480.0F;
constexpr float kTasksDetailMaxWidth = 760.0F;

constexpr std::uint64_t kTasksListScrollId = widget_id("view.tasks.list_scroll");
constexpr std::uint64_t kTasksDetailScrollId = widget_id("view.tasks.detail_scroll");
constexpr std::uint64_t kTasksDetailEnterId = widget_id("view.tasks.detail_enter");
constexpr std::uint64_t kTasksNewTitleEditorId = widget_id("view.tasks.new_title");
constexpr std::uint64_t kTasksSplitterId = widget_id("view.tasks.splitter");

[[nodiscard]] std::int64_t tasks_now_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

[[nodiscard]] std::string task_assignee_name(const AgentSnapshot& snap, CompanionId assignee) {
  if (assignee == snap.lead_companion) {
    return lead_display_name(snap);
  }
  return std::string{companion_profile(assignee).name};
}

[[nodiscard]] MascotAppearance task_assignee_appearance(const AgentSnapshot& snap, CompanionId assignee) noexcept {
  if (assignee == snap.lead_companion) {
    return lead_appearance(snap);
  }
  return MascotAppearance::from_legacy(assignee);
}

[[nodiscard]] std::string format_model_name(std::string_view model) {
  return model.empty() ? std::string{} : compact_model_label(model);
}

[[nodiscard]] std::string compact_model_name_only(std::string_view model_label) {
  const std::size_t sep = model_label.find(" · ");
  const std::string_view head = (sep == std::string_view::npos) ? model_label : model_label.substr(0U, sep);
  return format_model_name(head);
}

[[nodiscard]] std::string compact_model_and_effort(std::string_view model_label) {
  const std::size_t sep = model_label.find(" · ");
  if (sep == std::string_view::npos)
    return format_model_name(model_label);
  return format_model_name(model_label.substr(0U, sep)) + std::string{model_label.substr(sep)};
}

[[nodiscard]] std::string compact_time_ago(std::string_view raw) {
  if (raw.empty())
    return {};
  if (raw == "yesterday")
    return "1d ago";
  auto replace_suffix = [](std::string_view text, std::string_view from, std::string_view to) -> std::string {
    if (text.size() > from.size() && text.ends_with(from)) {
      return std::string{text.substr(0U, text.size() - from.size())} + std::string{to};
    }
    return {};
  };
  if (auto s = replace_suffix(raw, " hours ago", "h ago"); !s.empty())
    return s;
  if (auto s = replace_suffix(raw, " hour ago", "h ago"); !s.empty())
    return s;
  if (auto s = replace_suffix(raw, " min ago", "m ago"); !s.empty())
    return s;
  if (auto s = replace_suffix(raw, " mins ago", "m ago"); !s.empty())
    return s;
  if (auto s = replace_suffix(raw, " days ago", "d ago"); !s.empty())
    return s;
  if (auto s = replace_suffix(raw, " day ago", "d ago"); !s.empty())
    return s;
  return std::string{raw};
}

struct ThreadStatusMeta {
  std::string_view label;
  IconKind icon;
  Color fg;
  Color bg;
};

[[nodiscard]] ThreadStatusMeta thread_status_meta(const Theme& th, CodingThreadStatus status) noexcept {
  switch (status) {
    case CodingThreadStatus::waiting_on_you:
      return {"Waiting", IconKind::alert_circle, th.amber, th.amber_soft};
    case CodingThreadStatus::running:
      return {"Running", IconKind::play, th.blue, th.blue_soft};
    case CodingThreadStatus::settled:
      return {"Settled", IconKind::check_circle, th.green, th.green_soft};
  }
  return {"Settled", IconKind::check_circle, th.green, th.green_soft};
}

[[nodiscard]] bool matches_thread_filter(CodingThreadStatus status, int filter_idx) noexcept {
  switch (filter_idx) {
    case 1:
      return status == CodingThreadStatus::waiting_on_you;
    case 2:
      return status == CodingThreadStatus::running;
    case 3:
      return status == CodingThreadStatus::settled;
    default:
      return true;
  }
}

}  // namespace

TextEditor* active_editor(TasksViewState& state, std::uint64_t focus_id) {
  if (state.creating_task && focus_id == kTasksNewTitleEditorId) {
    return &state.new_task_title;
  }
  return state.active_filter_editor(focus_id);
}

void render_tasks_view(UiCtx& ctx,
                       IntentQueue& intents,
                       const AgentSnapshot& snap,
                       Rect area,
                       TasksViewState& state,
                       md::MarkdownCache& md_cache,
                       const std::function<void(const std::string&)>& on_open_conversation,
                       const std::function<void(std::uint64_t)>& on_set_focus,
                       const std::function<void(std::string_view)>& on_prefill_prompt) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const Rect body_rect = area;
  const std::int64_t now_ms = tasks_now_epoch_ms();

  if (!state.trace_expanded.empty() && (snap.revision == 0U || state.last_pruned_revision != snap.revision)) {
    std::erase_if(state.trace_expanded, [&threads = snap.coding_threads](const auto& kv) {
      return !std::ranges::contains(threads, kv.first, &CodingThreadView::id);
    });
    state.last_pruned_revision = snap.revision;
  }

  if (snap.coding_threads.empty() && !state.creating_task && !snap.pending_approval.has_value() &&
      snap.pending_approvals.empty()) {
    draw_empty_state(ctx,
                     Rect{body_rect.x, body_rect.y, body_rect.w, std::max(140.0F, body_rect.h - 44.0F)},
                     IconKind::rail_tasks,
                     "No tasks yet",
                     "Track longer coding runs and delegated work here");
    constexpr float kCtaW = 132.0F;
    constexpr float kCtaH = 32.0F;
    const float cta_x = std::round(body_rect.center_x() - kCtaW * 0.5F);
    const float cta_y = std::round(body_rect.center_y() + 48.0F);
    draw_button(
        ctx,
        Rect{cta_x, cta_y, kCtaW, kCtaH},
        "New thread",
        ButtonVariant::primary,
        [&state, on_set_focus]() {
          state.creating_task = true;
          state.new_task_title.clear();
          if (on_set_focus) {
            on_set_focus(kTasksNewTitleEditorId);
          }
        },
        IconKind::plus);
    return;
  }

  const auto is_visible = [filter = state.filter_idx](const CodingThreadView& t) noexcept {
    return matches_thread_filter(t.status, filter);
  };
  const CodingThreadView* selected_thread = nullptr;
  if (const auto it = std::ranges::find_if(snap.coding_threads,
                                           [&id = state.selected_thread_id, is_visible](const CodingThreadView& t) {
                                             return t.id == id && is_visible(t);
                                           });
      it != snap.coding_threads.end()) {
    selected_thread = &(*it);
  } else if (const auto first_it = std::ranges::find_if(snap.coding_threads, is_visible);
             first_it != snap.coding_threads.end()) {
    state.selected_thread_id = first_it->id;
    selected_thread = &(*first_it);
  }

  const float min_left = std::min(std::max(224.0F, body_rect.w * kTasksMinSplitRatio), body_rect.w * 0.44F);
  const float max_left =
      std::max(min_left, std::min({body_rect.w * kTasksMaxSplitRatio, body_rect.w - 300.0F, kTasksMaxLeftWidth}));
  const float clamped_ratio = std::clamp(state.split_ratio, kTasksMinSplitRatio, kTasksMaxSplitRatio);
  float stored_left_w = std::clamp(body_rect.w * clamped_ratio, min_left, max_left);
  const float default_left_w = std::clamp(body_rect.w * 0.36F, min_left, std::min(max_left, 400.0F));
  const VerticalSplitterSpec split_spec{
      .id = kTasksSplitterId,
      .bounds = body_rect,
      .default_size = default_left_w,
      .min_size = min_left,
      .max_size = max_left,
      .anchor_right = false,
  };
  const VerticalSplitterResult split_res = begin_vertical_splitter(ctx, split_spec, stored_left_w, true);
  if (split_res.changed && body_rect.w > 1.0F) {
    state.split_ratio = std::clamp(stored_left_w / body_rect.w, kTasksMinSplitRatio, kTasksMaxSplitRatio);
  }
  const float splitter_x = split_res.divider_x;

  const float flush_left_w = std::max(40.0F, splitter_x - body_rect.x - 14.0F);
  const Rect left_pane{body_rect.x + 10.0F, body_rect.y + 4.0F, flush_left_w, std::max(40.0F, body_rect.h - 14.0F)};
  const Rect right_pane{splitter_x + 1.0F,
                        body_rect.y,
                        std::max(0.0F, body_rect.x + body_rect.w - (splitter_x + 1.0F)),
                        body_rect.h};

  const Rect filter_strip{left_pane.x, left_pane.y + 4.0F, left_pane.w, kTasksFilterBarHeight};

  constexpr std::array<std::string_view, 4> kFilterLabels{"All", "Waiting", "Running", "Settled"};
  const float seg_w = std::max(80.0F, filter_strip.w - 20.0F);
  draw_segmented_control(
      ctx,
      Rect{filter_strip.x + 10.0F, filter_strip.y + 6.0F, seg_w, 26.0F},
      kFilterLabels,
      std::clamp(state.filter_idx, 0, 3),
      [&state](int idx) { state.filter_idx = idx; },
      type::label);

  const Rect list_vp{left_pane.x,
                     filter_strip.y + kTasksFilterBarHeight,
                     left_pane.w,
                     std::max(0.0F, left_pane.y + left_pane.h - (filter_strip.y + kTasksFilterBarHeight))};
  if (list_vp.h > 8.0F) {
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(list_vp);

    const float list_x = list_vp.x;
    const float list_w = std::max(120.0F, list_vp.w - 10.0F);
    const float card_x = list_x + 10.0F;
    const float card_w = std::max(40.0F, list_vp.w - 20.0F);
    const float content_x = card_x + 10.0F;
    const float content_right = card_x + card_w - 10.0F;
    float ly = list_vp.y - state.scroll.scroll_y;
    const float list_start_y = ly;

    if (state.creating_task) {
      const float form_inner_w = std::max(80.0F, content_right - content_x);
      const float form_h = 12.0F + 32.0F + 12.0F + 28.0F + 12.0F;

      const Rect form_box{card_x, ly + 4.0F, card_w, form_h - 8.0F};
      ctx.dl.rect(form_box, 8.0F, th.panel, th.line_soft, 1.0F);

      const float fx = content_x;
      float fy = ly + 12.0F;

      draw_text_box(
          ctx,
          Rect{fx, fy, form_inner_w, 32.0F},
          state.new_task_title,
          kTasksNewTitleEditorId,
          "Thread title…",
          ctx.active_focus_id == kTasksNewTitleEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kTasksNewTitleEditorId);
            }
          },
          type::ui);
      fy += 44.0F;

      const bool can_create = !trim_copy(state.new_task_title.text()).empty();
      draw_button(
          ctx,
          Rect{fx + form_inner_w - 82.0F, fy, 82.0F, 28.0F},
          "Create",
          ButtonVariant::primary,
          [&intents, &state, lead = snap.lead_companion]() {
            const std::string title = trim_copy(state.new_task_title.text());
            if (title.empty()) {
              return;
            }
            intents.push(AddCodingThreadIntent{.title = title, .assignee = lead});
            state.new_task_title.clear();
            state.creating_task = false;
          },
          IconKind::plus,
          can_create);
      draw_button(ctx, Rect{fx + form_inner_w - 154.0F, fy, 64.0F, 28.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
        state.creating_task = false;
      });

      ly += form_h;
    }

    constexpr std::array<CodingThreadStatus, 3> kGroups{
        CodingThreadStatus::waiting_on_you,
        CodingThreadStatus::running,
        CodingThreadStatus::settled,
    };
    bool any_rendered = false;

    for (const CodingThreadStatus group_status : kGroups) {
      if (!matches_thread_filter(group_status, state.filter_idx)) {
        continue;
      }
      std::vector<const CodingThreadView*> items;
      for (const auto& t : snap.coding_threads) {
        if (t.status == group_status) {
          items.push_back(&t);
        }
      }
      const bool show_approval_row =
          (group_status == CodingThreadStatus::waiting_on_you) && snap.pending_approval.has_value();
      if (items.empty() && !show_approval_row) {
        continue;
      }
      any_rendered = true;
      const ThreadStatusMeta meta = thread_status_meta(th, group_status);
      const std::size_t group_count = items.size() + (show_approval_row ? 1U : 0U);

      const Rect grp_hdr{list_x, ly, list_vp.w, 28.0F};
      if (ly + grp_hdr.h >= list_vp.y - 4.0F && ly <= list_vp.y + list_vp.h + 4.0F) {
        const float grp_title_w = draw_text_centered_y(ctx.dl,
                                                       ctx.atlas,
                                                       card_x,
                                                       grp_hdr.y,
                                                       grp_hdr.h,
                                                       meta.label,
                                                       type::meta,
                                                       th.subtext,
                                                       FontStyle::semibold);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             card_x + 6.0F + grp_title_w,
                             grp_hdr.y,
                             grp_hdr.h,
                             std::to_string(group_count),
                             type::meta,
                             th.muted,
                             FontStyle::regular);
      }
      ly += grp_hdr.h;

      if (show_approval_row) {
        const PendingApprovalView& appr = *snap.pending_approval;
        const float approve_w =
            std::max(74.0F, std::ceil(ctx.atlas.measure_text("Approve", type::label, FontStyle::semibold) + 24.0F));
        const float deny_w =
            std::max(54.0F, std::ceil(ctx.atlas.measure_text("Deny", type::label, FontStyle::medium) + 22.0F));
        constexpr float kBtnH = 24.0F;
        const bool single_line_appr = (list_w >= approve_w + deny_w + 186.0F);
        const float appr_h = single_line_appr ? 44.0F : 64.0F;

        if (ly + appr_h >= list_vp.y - 4.0F && ly <= list_vp.y + list_vp.h + 4.0F) {
          const std::string appr_label = std::format("Approval · {} {}", appr.action_name, appr.target);
          const Rect appr_row{card_x, ly + 2.0F, card_w, appr_h - 4.0F};
          ctx.dl.rect(appr_row, 8.0F, th.amber_soft);
          if (ctx.is_hovered(appr_row) && !appr.reason.empty()) {
            ctx.set_tooltip(appr_row, appr.reason);
          }

          auto draw_callout_deny = [&ctx, &th, &intents, &appr](Rect deny_rect) {
            const bool deny_hov = ctx.is_hovered(deny_rect);
            const bool deny_prs = deny_hov && ctx.mouse_down;
            const std::uint64_t deny_id = widget_id("tasks.appr.deny", widget_id(appr.id));
            const float hov_t = ctx.smooth(hash_mix(deny_id, 1ULL), deny_hov ? 1.0F : 0.0F, 18.0F);
            const float prs_t = ctx.smooth(hash_mix(deny_id, 2ULL), deny_prs ? 1.0F : 0.0F, 28.0F);
            const Rect draw_r = prs_t > 0.01F ? deny_rect.inset(0.5F * prs_t, 0.5F * prs_t) : deny_rect;
            const Color base_bg = th.dark ? th.raised : th.surface;
            const Color bg = lerp_color(base_bg, th.hover, std::clamp(hov_t * 0.85F + prs_t * 0.35F, 0.0F, 1.0F));
            const Color border = th.dark ? th.line : th.line_soft;
            ctx.dl.rect(draw_r, std::min(8.0F, draw_r.h * 0.5F), bg, border, 1.0F);
            const float tw = ctx.atlas.measure_text("Deny", type::label, FontStyle::medium);
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 draw_r.x + (draw_r.w - tw) * 0.5F,
                                 draw_r.y,
                                 draw_r.h,
                                 "Deny",
                                 type::label,
                                 th.text,
                                 FontStyle::medium);
            ctx.add_hit(
                deny_rect,
                [&intents, id = appr.id, target = appr.target]() {
                  intents.push(ResolveApprovalIntent{.approval_id = id, .approve = false, .target = target});
                },
                CursorKind::pointer);
          };

          const float ax = content_x;
          const float right_edge = content_right;
          if (single_line_appr) {
            ctx.dl.circle(ax + 6.0F, appr_row.center_y(), 3.2F, th.amber);
            const float btn_y = appr_row.center_y() - kBtnH * 0.5F;
            const float approve_x = right_edge - approve_w;
            const float deny_x = approve_x - 6.0F - deny_w;
            const float text_max_w = std::max(40.0F, deny_x - (ax + 18.0F) - 10.0F);

            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 ax + 18.0F,
                                 appr_row.y,
                                 appr_row.h,
                                 appr_label,
                                 type::label,
                                 th.text,
                                 FontStyle::medium,
                                 text_max_w,
                                 true);
            draw_callout_deny(Rect{deny_x, btn_y, deny_w, kBtnH});
            draw_button(ctx,
                        Rect{approve_x, btn_y, approve_w, kBtnH},
                        "Approve",
                        ButtonVariant::primary,
                        [&intents, id = appr.id, target = appr.target]() {
                          intents.push(ResolveApprovalIntent{.approval_id = id, .approve = true, .target = target});
                        });
          } else {
            ctx.dl.circle(ax + 6.0F, appr_row.y + 18.0F, 3.2F, th.amber);
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 ax + 18.0F,
                                 appr_row.y + 8.0F,
                                 20.0F,
                                 appr_label,
                                 type::label,
                                 th.text,
                                 FontStyle::medium,
                                 std::max(40.0F, right_edge - (ax + 18.0F)),
                                 true);
            const float btn_y = appr_row.y + 32.0F;
            const float approve_x = right_edge - approve_w;
            const float deny_x = approve_x - 6.0F - deny_w;
            if (deny_x >= ax + 18.0F) {
              draw_callout_deny(Rect{deny_x, btn_y, deny_w, kBtnH});
              draw_button(ctx,
                          Rect{approve_x, btn_y, approve_w, kBtnH},
                          "Approve",
                          ButtonVariant::primary,
                          [&intents, id = appr.id, target = appr.target]() {
                            intents.push(ResolveApprovalIntent{.approval_id = id, .approve = true, .target = target});
                          });
            } else {
              const float half_w = std::max(54.0F, (right_edge - ax - 6.0F) * 0.5F);
              draw_callout_deny(Rect{ax, btn_y, half_w, kBtnH});
              draw_button(ctx,
                          Rect{ax + half_w + 6.0F, btn_y, half_w, kBtnH},
                          "Approve",
                          ButtonVariant::primary,
                          [&intents, id = appr.id, target = appr.target]() {
                            intents.push(ResolveApprovalIntent{.approval_id = id, .approve = true, .target = target});
                          });
            }
          }
        }

        ly += appr_h + 2.0F;
      }

      constexpr float kRowH = 56.0F;
      for (const CodingThreadView* tp : items) {
        if (ly + kRowH >= list_vp.y - 4.0F && ly <= list_vp.y + list_vp.h + 4.0F) {
          const CodingThreadView& t = *tp;
          const Rect row{list_x, ly, list_vp.w, kRowH};
          const bool is_selected = (t.id == state.selected_thread_id);
          const bool hovered = ctx.is_hovered(row);
          const std::uint64_t row_id = widget_id("tasks.thread.row", widget_id(t.id));
          const float hov_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 18.0F);

          if (is_selected) {
            const Rect sel_box{card_x, row.y + 3.0F, card_w, row.h - 6.0F};
            ctx.dl.rect(sel_box, 8.0F, th.selected);
          } else if (hov_t > 0.005F) {
            const Rect hov_box{card_x, row.y + 3.0F, card_w, row.h - 6.0F};
            ctx.dl.rect(hov_box, 8.0F, th.hover.with_alpha(0.72F * hov_t));
          }

          const float cx = content_x;
          const float cw = std::max(40.0F, content_right - content_x);

          ctx.dl.icon(meta.icon, cx + 6.0F, row.y + 18.0F, 12.2F, meta.fg);

          float pr_reserve = 0.0F;
          if (!t.pr_tag.empty()) {
            const float pw = ctx.atlas.measure_text(t.pr_tag, type::meta, FontStyle::regular);
            pr_reserve = pw + 10.0F;
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 cx + cw - pw,
                                 row.y + 8.0F,
                                 20.0F,
                                 t.pr_tag,
                                 type::meta,
                                 th.muted,
                                 FontStyle::regular);
          }

          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               cx + 18.0F,
                               row.y + 8.0F,
                               20.0F,
                               t.title,
                               type::ui,
                               is_selected ? th.selected_text : th.text,
                               is_selected ? FontStyle::semibold : FontStyle::medium,
                               std::max(30.0F, cw - 18.0F - pr_reserve),
                               true);

          std::string meta_line = task_assignee_name(snap, t.assignee);
          if (!t.model_label.empty()) {
            meta_line.append(std::format(" · {}", compact_model_name_only(t.model_label)));
          }
          const std::string short_time = compact_time_ago(format_relative_time_ms(t.updated_at_ms, now_ms, t.time_ago));
          if (!short_time.empty()) {
            meta_line.append(std::format(" · {}", short_time));
          }
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               cx + 18.0F,
                               row.y + 30.0F,
                               17.0F,
                               meta_line,
                               type::meta,
                               th.muted,
                               FontStyle::regular,
                               std::max(24.0F, cw - 18.0F),
                               true);

          ctx.add_hit(
              row,
              [&state, motion = ctx.motion, tid = t.id]() {
                if (state.selected_thread_id != tid) {
                  state.selected_thread_id = tid;
                  state.detail_scroll.scroll_to(0.0F, true);
                  if (motion != nullptr) {
                    motion->snap_spring(kTasksDetailEnterId, 0.0F);
                  }
                }
              },
              CursorKind::pointer);
        }

        ly += kRowH;
      }
    }

    if (!any_rendered && !snap.coding_threads.empty()) {
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         card_x,
                         ly + 24.0F,
                         std::max(60.0F, card_w),
                         "No matching threads",
                         type::ui,
                         th.muted,
                         FontStyle::regular);
      ly += 56.0F;
    }

    ly += 14.0F;
    const float list_content_h = ly - list_start_y;
    const float list_max_y = std::max(0.0F, list_content_h - list_vp.h);
    draw_scroll_fade(ctx.dl, list_vp, th.surface, state.scroll.scroll_y, 16.0F);
    const float list_bottom_rem = list_max_y - state.scroll.scroll_y;
    if (list_bottom_rem > 2.0F && list_vp.w > 0.0F && list_vp.h > 24.0F) {
      constexpr float kBotFadeH = 22.0F;
      const float strength = std::clamp(list_bottom_rem / 28.0F, 0.0F, 1.0F);
      ctx.dl.rect_gradient(Rect{list_vp.x, list_vp.y + list_vp.h - kBotFadeH, list_vp.w, kBotFadeH},
                           0.0F,
                           th.surface.with_alpha(0.0F),
                           th.surface.with_alpha(strength));
    }
    ctx.pop_clip();

    state.scroll.set_bounds(list_content_h, list_vp.h);
    ctx.register_scroll_region(list_vp, &state.scroll);
    draw_scrollbar(ctx, list_vp, state.scroll, kTasksListScrollId);
  }

  if (right_pane.w > 48.0F) {
    ctx.push_clip(right_pane);
    if (snap.coding_threads.empty()) {
      draw_empty_state(ctx,
                       right_pane,
                       IconKind::rail_tasks,
                       "No tasks yet",
                       "Work you delegate to companions shows up here");
    } else if (selected_thread == nullptr) {
      draw_empty_state(ctx,
                       right_pane,
                       IconKind::rail_tasks,
                       "Select a thread",
                       "Choose a coding thread from the list");
    } else {
      const CodingThreadView& sel = *selected_thread;
      const ThreadStatusMeta sel_meta = thread_status_meta(th, sel.status);
      const std::string assignee_name = task_assignee_name(snap, sel.assignee);
      const MascotAppearance assignee_app = task_assignee_appearance(snap, sel.assignee);

      const float detail_enter_t = std::clamp(ctx.spring(kTasksDetailEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
      const float detail_dy = (1.0F - detail_enter_t) * 5.0F;
      const float prev_detail_op = ctx.dl.opacity();
      if (detail_enter_t < 0.999F) {
        ctx.dl.set_opacity(prev_detail_op * (0.55F + 0.45F * detail_enter_t));
      }

      const ContentColumn col = smooth_content_column(ctx,
                                                      widget_id("tasks.detail.col_x"),
                                                      right_pane,
                                                      kTasksDetailMaxWidth,
                                                      16.0F,
                                                      40.0F,
                                                      10.0F);
      const float dx = std::round(col.x);
      const float dw = std::max(40.0F, col.w);
      float dy = right_pane.y + 20.0F + detail_dy;

      const bool can_run = (sel.status == CodingThreadStatus::waiting_on_you) && !snap.busy;
      const bool can_settle = (sel.status != CodingThreadStatus::settled);
      const bool can_reopen = (sel.status == CodingThreadStatus::settled);
      const bool can_open_chat = !sel.conversation_id.empty();
      const bool can_delete = (sel.status != CodingThreadStatus::running);
      constexpr float kActH = 28.0F;
      constexpr float kDelW = 28.0F;
      const float run_w =
          std::max(78.0F, std::ceil(ctx.atlas.measure_text("Run", type::label, FontStyle::semibold) + 44.0F));
      const float settle_w =
          std::max(90.0F, std::ceil(ctx.atlas.measure_text("Settle", type::label, FontStyle::semibold) + 44.0F));
      const float reopen_w =
          std::max(96.0F, std::ceil(ctx.atlas.measure_text("Reopen", type::label, FontStyle::medium) + 44.0F));
      const float chat_w =
          std::max(112.0F, std::ceil(ctx.atlas.measure_text("Open Chat", type::label, FontStyle::medium) + 46.0F));

      float total_act_w = 0.0F;
      auto add_act_w = [&total_act_w](float w) noexcept {
        if (total_act_w > 0.0F) {
          total_act_w += 8.0F;
        }
        total_act_w += w;
      };
      if (can_run)
        add_act_w(run_w);
      if (can_settle)
        add_act_w(settle_w);
      if (can_reopen)
        add_act_w(reopen_w);
      if (can_open_chat)
        add_act_w(chat_w);
      if (can_delete)
        add_act_w(kDelW);
      const bool inline_actions = dw >= total_act_w + 72.0F;

      const std::string_view pr_eyebrow = sel.pr_tag.empty() ? std::string_view{sel.id} : std::string_view{sel.pr_tag};
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           dx,
                           dy,
                           kActH,
                           pr_eyebrow,
                           type::label,
                           th.muted,
                           FontStyle::medium,
                           inline_actions ? std::max(40.0F, dw - total_act_w - 12.0F) : dw,
                           true);

      auto draw_detail_actions = [&ctx,
                                  &intents,
                                  &state,
                                  &sel,
                                  &on_open_conversation,
                                  can_run,
                                  can_settle,
                                  can_reopen,
                                  can_open_chat,
                                  can_delete,
                                  run_w,
                                  settle_w,
                                  reopen_w,
                                  chat_w,
                                  dx,
                                  dw,
                                  total_act_w](float start_y, bool align_right) -> float {
        float ax = align_right ? (dx + dw - total_act_w) : dx;
        float ay = start_y;
        auto place = [&ax, &ay, align_right, dx, dw](float w) noexcept -> Rect {
          const float clamped_w = std::min(w, dw);
          if (!align_right && ax > dx && ax + clamped_w > dx + dw) {
            ax = dx;
            ay += kActH + 6.0F;
          }
          const Rect r{ax, ay, clamped_w, kActH};
          ax += clamped_w + 8.0F;
          return r;
        };

        if (can_run) {
          draw_button(
              ctx,
              place(run_w),
              "Run",
              ButtonVariant::primary,
              [&intents, tid = sel.id, cid = sel.conversation_id]() {
                intents.push(RunCodingThreadIntent{.thread_id = tid, .conversation_id = cid});
              },
              IconKind::play);
        }
        if (can_settle) {
          draw_button(
              ctx,
              place(settle_w),
              "Settle",
              can_run ? ButtonVariant::secondary : ButtonVariant::primary,
              [&intents, tid = sel.id]() {
                intents.push(SettleCodingThreadIntent{.thread_id = tid, .toast_message = "Marked settled"});
              },
              IconKind::check);
        }
        if (can_reopen) {
          draw_button(
              ctx,
              place(reopen_w),
              "Reopen",
              ButtonVariant::secondary,
              [&intents, tid = sel.id]() { intents.push(ReopenCodingThreadIntent{.thread_id = tid}); },
              IconKind::rotate_ccw);
        }
        if (can_open_chat) {
          draw_button(
              ctx,
              place(chat_w),
              "Open Chat",
              ButtonVariant::secondary,
              [cb = on_open_conversation, cid = sel.conversation_id]() {
                if (cb) {
                  cb(cid);
                }
              },
              IconKind::chat);
        }
        if (can_delete) {
          draw_icon_button(
              ctx,
              place(kDelW),
              IconKind::trash,
              [&intents, &state, tid = sel.id]() {
                intents.push(DeleteCodingThreadIntent{.thread_id = tid});
                if (state.selected_thread_id == tid) {
                  state.selected_thread_id.clear();
                }
              },
              "Delete thread",
              false,
              13.5F,
              7.0F,
              widget_id("tasks.detail.del"));
        }
        return (ay - start_y) + kActH;
      };

      if (inline_actions && total_act_w > 0.0F) {
        static_cast<void>(draw_detail_actions(dy, true));
      }
      dy += kActH + 6.0F;

      const auto title_metrics =
          draw_wrapped(ctx.dl, ctx.atlas, dx, dy, sel.title, type::heading, th.text, dw, FontStyle::semibold);
      dy += title_metrics.height + 12.0F;

      if (!inline_actions && total_act_w > 0.0F) {
        const float act_rows_h = draw_detail_actions(dy, false);
        dy += act_rows_h + 12.0F;
      }

      constexpr float kMetaRowH = 24.0F;
      float mx = dx;
      float my_row = dy;
      const float max_mx = dx + dw;

      auto draw_dot_sep = [&ctx, &th](float& cursor_x, float row_y) {
        const float dot_w = ctx.atlas.measure_text("·", type::label, FontStyle::regular);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             cursor_x + 7.0F,
                             row_y,
                             kMetaRowH,
                             "·",
                             type::label,
                             th.muted,
                             FontStyle::regular);
        cursor_x += dot_w + 14.0F;
      };

      draw_avatar_mascot(ctx, mx + 9.0F, my_row + kMetaRowH * 0.5F, 18.0F, assignee_app, CompanionMood::idle, false);
      mx += 24.0F;
      const float assignee_w = draw_text_centered_y(ctx.dl,
                                                    ctx.atlas,
                                                    mx,
                                                    my_row,
                                                    kMetaRowH,
                                                    assignee_name,
                                                    type::label,
                                                    th.text,
                                                    FontStyle::medium);
      mx += assignee_w;

      const float pill_est_w = std::ceil(ctx.atlas.measure_text(sel_meta.label, type::meta, FontStyle::medium) + 16.0F);
      if (mx + 20.0F + pill_est_w > max_mx && mx > dx) {
        mx = dx;
        my_row += kMetaRowH + 4.0F;
      } else {
        draw_dot_sep(mx, my_row);
      }
      const float pill_h = std::round(10.2F * 1.82F);
      const float badge_w = draw_badge(ctx,
                                       mx,
                                       my_row + (kMetaRowH - pill_h) * 0.5F,
                                       sel_meta.label,
                                       sel_meta.bg,
                                       sel_meta.fg,
                                       type::meta);
      mx += badge_w;

      const std::string model_val = sel.model_label.empty() ? format_model_name(snap.settings.model_name)
                                                            : compact_model_and_effort(sel.model_label);
      if (!model_val.empty()) {
        const float mw = ctx.atlas.measure_text(model_val, type::label, FontStyle::regular);
        if (mx + 20.0F + mw > max_mx && mx > dx) {
          mx = dx;
          my_row += kMetaRowH + 4.0F;
        } else {
          draw_dot_sep(mx, my_row);
        }
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             mx,
                             my_row,
                             kMetaRowH,
                             model_val,
                             type::label,
                             th.subtext,
                             FontStyle::regular,
                             std::max(40.0F, max_mx - mx),
                             true);
        mx += std::min(mw, std::max(40.0F, max_mx - mx));
      }

      const std::string raw_time = format_relative_time_ms(sel.updated_at_ms, now_ms, sel.time_ago);
      const std::string time_val = raw_time.empty() ? std::string{"Just now"} : compact_time_ago(raw_time);
      const float tw = ctx.atlas.measure_text(time_val, type::label, FontStyle::regular);
      if (mx + 20.0F + tw > max_mx && mx > dx) {
        mx = dx;
        my_row += kMetaRowH + 4.0F;
      } else {
        draw_dot_sep(mx, my_row);
      }
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           mx,
                           my_row,
                           kMetaRowH,
                           time_val,
                           type::label,
                           th.muted,
                           FontStyle::regular,
                           std::max(32.0F, max_mx - mx),
                           true);

      dy = my_row + kMetaRowH + 14.0F;

      const float detail_vp_h = std::max(0.0F, right_pane.y + right_pane.h - dy);
      if (detail_vp_h > 8.0F) {
        const Rect detail_vp{right_pane.x, dy, right_pane.w, detail_vp_h};
        state.detail_scroll.step(ctx.dt_sec);
        ctx.push_clip(detail_vp);

        const float content_origin_y = detail_vp.y - state.detail_scroll.scroll_y;
        float my = content_origin_y + 20.0F;

        if (!sel.trace_steps.empty()) {
          auto [it, inserted] = state.trace_expanded.try_emplace(sel.id, true);
          static_cast<void>(inserted);
          const float trace_h =
              render_trace_steps_tree(ctx,
                                      Rect{dx, my, dw, std::max(0.0F, detail_vp.y + detail_vp.h - my)},
                                      sel.trace_steps,
                                      sel.elapsed_sec,
                                      sel.status,
                                      it->second);
          my += trace_h + 18.0F;
        }

        if (!sel.summary.empty()) {
          const auto sum_m = ctx.atlas.measure_wrapped(sel.summary, type::ui, std::max(40.0F, dw), FontStyle::regular);
          draw_wrapped(ctx.dl, ctx.atlas, dx, my, sel.summary, type::ui, th.subtext, std::max(40.0F, dw));
          my += sum_m.height + 16.0F;
        }

        if (!sel.detail_markdown.empty()) {
          md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
          md_style.base_font_size = type::body;
          md_style.paragraph_spacing = 10.0F;
          md_style.block_spacing = 12.0F;
          md_style.soft_break_as_newline = false;
          const md::InteractiveHooks md_hooks{
              .on_send_prompt = {},
              .on_prefill_prompt = on_prefill_prompt,
              .on_open_file =
                  [&intents](std::string_view path) {
                    intents.push(OpenWorkspaceFileIntent{.rel_path = std::string{path}});
                  },
              .on_focus_filter = on_set_focus,
              .allow_send_actions = false,
          };
          const std::uint64_t epoch_before = state.detail_md_state.epoch;
          const float rendered_h = md::render_interactive_markdown(ctx,
                                                                   md_cache,
                                                                   sel.detail_markdown,
                                                                   md_style,
                                                                   dx,
                                                                   my,
                                                                   dw,
                                                                   widget_id("task.md", widget_id(sel.id)),
                                                                   state.detail_md_state,
                                                                   &state.detail_scroll,
                                                                   my - content_origin_y,
                                                                   md_hooks);
          if (state.detail_md_state.epoch != epoch_before) {
            ctx.request_frame(FrameDemand::active);
          }
          my += rendered_h + 28.0F;
        } else {
          my += 28.0F;
        }

        draw_scroll_fade(ctx.dl, detail_vp, th.surface, state.detail_scroll.scroll_y, 16.0F);
        ctx.pop_clip();

        state.detail_scroll.set_bounds(my - content_origin_y + 14.0F, detail_vp.h);
        ctx.register_scroll_region(detail_vp, &state.detail_scroll);
        draw_scrollbar(ctx, detail_vp, state.detail_scroll, kTasksDetailScrollId);
      }

      ctx.dl.set_opacity(prev_detail_op);
    }
    ctx.pop_clip();
  }

  draw_vertical_splitter(ctx, split_spec, split_res, true);
}

}  // namespace orangutan::vkui
