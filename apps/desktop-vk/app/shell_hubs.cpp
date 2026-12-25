#include "app/shell.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kInspectorSplitterId = widget_id("shell.splitter.inspector");

struct InspectorSplit {
  float inspector_w{0.0F};
  float eff_inspector_w{0.0F};
  float chat_w{0.0F};
  float max_inspector_w{PrefBounds::kInspectorWidth.max};
};

[[nodiscard]] InspectorSplit
compute_inspector_split(float main_w, float inspector_t, float pref_inspector_w, float min_chat_w) noexcept {
  constexpr float kMinInsp = PrefBounds::kInspectorWidth.min;
  constexpr float kMaxInsp = PrefBounds::kInspectorWidth.max;

  InspectorSplit out{};
  if (main_w <= 0.0F) {
    return out;
  }
  const float insp_t = std::clamp(inspector_t, 0.0F, 1.0F);
  const float avail_insp = std::max(0.0F, main_w - min_chat_w);
  const float desired_insp = PrefBounds::kInspectorWidth.clamp(pref_inspector_w);
  float full_insp = insp_t > 0.001F ? std::min(desired_insp, std::max(kMinInsp, avail_insp)) : 0.0F;
  float eff_insp = full_insp * insp_t;
  if (eff_insp > avail_insp) {
    eff_insp = avail_insp;
    if (insp_t > 0.001F) {
      full_insp = std::max(kMinInsp, avail_insp);
    }
  }
  out.inspector_w = std::round(full_insp);
  out.eff_inspector_w = std::round(eff_insp);
  out.max_inspector_w = std::clamp(avail_insp, kMinInsp, kMaxInsp);
  out.chat_w = std::max(0.0F, main_w - out.eff_inspector_w);
  return out;
}

}  // namespace

SidebarCallbacks DesktopApp::build_sidebar_callbacks() {
  return SidebarCallbacks{
      .active_view = view_,
      .settings_open = settings_open_,
      .modal_open = modal_open(),
      .window_focused = window_focused_,
      .dark_mode = dark_mode_,
      .theme_mode = prefs_.theme,
      .animate_companions = animate_companions_ && window_focused_,
      .on_select_view = [this](NavView next) { set_view(next); },
      .on_open_palette = [this]() { open_command_palette(); },
      .on_toggle_sidebar = [this]() { toggle_sidebar(); },
      .on_toggle_settings =
          [this]() {
            if (settings_open_) {
              close_settings();
            } else {
              open_settings(settings_state_.active_page);
            }
          },
      .on_toggle_theme =
          [this]() {
            set_dark_mode(!dark_mode_);
            show_toast(dark_mode_ ? "Dark mode" : "Light mode");
          },
      .on_set_theme_mode =
          [this](ThemeMode mode) {
            set_theme_mode(mode);
            const char* lbl = (mode == ThemeMode::light) ? "Light" : ((mode == ThemeMode::dark) ? "Dark" : "System");
            show_toast(std::format("Theme: {}", lbl));
          },
      .on_open_settings_page = [this](SettingsPage p) { open_settings(p); },
      .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
      .on_after_select =
          [this]() {
            if (active_drawer_ == OverlayDrawer::sidebar) {
              active_drawer_ = OverlayDrawer::none;
            }
            if (view_ == NavView::chat) {
              active_focus_id_ = kChatComposerFocusId;
            }
          },
      .on_new_chat = [this]() { start_new_chat(); },
      .on_submit_new_channel = [this]() { submit_new_channel(); },
      .on_commit_rename = [this]() { commit_sidebar_rename(); },
  };
}

InspectorCallbacks DesktopApp::make_inspector_callbacks(bool is_drawer) {
  return InspectorCallbacks{
      .on_close =
          [this, is_drawer]() {
            if (is_drawer) {
              active_drawer_ = OverlayDrawer::none;
            } else {
              inspector_visible_ = false;
              mark_prefs_dirty();
            }
            chat_state_.inspector_open = inspector_effectively_open();
            active_drag_id_ = 0ULL;
          },
      .on_select_agent_dm =
          [this, is_drawer](CompanionId cid) {
            dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = false});
            if (is_drawer) {
              active_drawer_ = OverlayDrawer::none;
            }
            active_focus_id_ = kChatComposerFocusId;
          },
      .on_open_memory_view = [this]() { set_view(NavView::memory); },
      .on_open_memory_note =
          [this](const std::string& note_id) {
            memory_state_.selected_note_id = note_id;
            memory_state_.creating_note = false;
            memory_state_.editing_note_id.clear();
            memory_state_.editing_original_scope.clear();
            memory_state_.scroll.scroll_to(0.0F, true);
            set_view(NavView::memory);
          },
      .on_open_files_view = [this]() { set_view(NavView::files); },
      .on_open_file = [this](const std::string& rel_path) { open_workspace_file(rel_path); },
      .on_open_agents_view = [this]() { set_view(NavView::agents); },
      .animate_companions = animate_companions_ && window_focused_,
      .show_close_button = is_drawer,
      .header_right_inset = is_drawer ? 0.0F : kWindowControlsReserve,
  };
}

void DesktopApp::render_chat_workspace(UiCtx& ctx,
                                       const AgentSnapshot& snap,
                                       Rect main_area,
                                       bool docked_sidebar_target,
                                       float target_main_w) {
  if (main_area.w <= 40.0F || main_area.h <= 40.0F) {
    return;
  }

  const bool docked_inspector_target = inspector_is_docked(size_class_);
  const float inspector_open_t =
      std::clamp(motion_.spring(kInspectorOpenId, docked_inspector_target ? 1.0F : 0.0F, kSpringResize), 0.0F, 1.0F);
  const bool drawer_capturing = active_drawer_ != OverlayDrawer::none;
  const bool insp_interactive = !drawer_capturing && docked_inspector_target && inspector_open_t > 0.98F;

  const float insp_gap = std::round(kShellGap * inspector_open_t);
  const float usable_w = std::max(0.0F, main_area.w - insp_gap);
  const float target_usable_w = std::max(0.0F, target_main_w - (docked_inspector_target ? kShellGap : 0.0F));

  const InspectorSplit bounds_w = compute_inspector_split(usable_w, inspector_open_t, inspector_width_, kMinChatWidth);
  const VerticalSplitterSpec insp_spec{
      .id = kInspectorSplitterId,
      .bounds = Rect{main_area.x, main_area.y, std::max(0.0F, main_area.w - insp_gap * 0.5F), main_area.h},
      .default_size = kInspectorWidth,
      .min_size = std::min(PrefBounds::kInspectorWidth.min, bounds_w.max_inspector_w),
      .max_size = bounds_w.max_inspector_w,
      .anchor_right = true,
  };
  VerticalSplitterResult insp_res = begin_vertical_splitter(ctx, insp_spec, inspector_width_, insp_interactive);
  if (insp_res.drag_ended || insp_res.reset_triggered) {
    mark_prefs_dirty();
  }

  const InspectorSplit w = compute_inspector_split(usable_w, inspector_open_t, insp_res.size, kMinChatWidth);
  const InspectorSplit target_w =
      compute_inspector_split(target_usable_w, docked_inspector_target ? 1.0F : 0.0F, insp_res.size, kMinChatWidth);

  const Rect chat_rect{main_area.x, main_area.y, w.chat_w, main_area.h};
  const float insp_x = std::round(chat_rect.right() + insp_gap);
  const Rect inspector_clip{insp_x, main_area.y, w.eff_inspector_w, main_area.h};
  insp_res.divider_x = std::round(chat_rect.right() + insp_gap * 0.5F);

  const bool eff_inspector_open = inspector_effectively_open();
  const bool eff_sidebar_open = sidebar_effectively_open();
  chat_state_.inspector_open = eff_inspector_open;

  if (chat_rect.w > 0.0F && chat_rect.h > 0.0F) {
    draw_sheet(ctx, chat_rect, kSheetRadius);
    const bool active_team_now = snap.active_team_run.has_value() &&
                                 (snap.active_team_run->phase == "planning" ||
                                  snap.active_team_run->phase == "working" || snap.active_team_run->phase == "waiting");
    ChatCallbacks chat_cbs{
        .on_toggle_sidebar = [this]() { toggle_sidebar(); },
        .on_toggle_inspector = [this]() { toggle_inspector(); },
        .on_inspect_team_run = [this](const std::string& run_id) { inspect_team_run(run_id); },
        .on_open_agent =
            [this](CompanionId cid) {
              dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = false});
              active_focus_id_ = kChatComposerFocusId;
            },
        .on_set_focus = [this](std::uint64_t fid) { set_focus(fid); },
        .on_open_model_settings =
            [this](std::string_view highlight_id) { open_settings(SettingsPage::models, highlight_id); },
        .on_run_slash_command = [this](std::string_view cmd) { run_slash_command(cmd); },
        .show_sidebar_toggle = !docked_sidebar_target,
        .sidebar_open = eff_sidebar_open,
        .inspector_open = eff_inspector_open,
        .has_active_team = active_team_now,
        .animate_companions = animate_companions_ && window_focused_,
        .code_line_numbers = prefs_.code_line_numbers,
        .collapse_long_code = prefs_.collapse_long_code,
        .send_key = prefs_.send_key,
        .stream_reveal = prefs_.stream_reveal,
        .message_details = prefs_.message_details,
        .stable_chat_w = target_w.chat_w,
        .header_right_inset = std::round(kWindowControlsReserve * (1.0F - inspector_open_t)),
        .bridge_revision = snap.revision,
    };
    render_chat_view(ctx, intent_queue_, snap, chat_rect, chat_state_, md_cache_, chat_cbs);
  }

  if (w.eff_inspector_w >= 1.0F && inspector_clip.h > 0.0F) {
    const Rect full_inspector{inspector_clip.x, inspector_clip.y, w.inspector_w, main_area.h};
    const InspectorCallbacks insp_cbs = make_inspector_callbacks(false);
    const bool gliding = inspector_open_t > 0.005F && inspector_open_t < 0.995F;
    const float prev_op = ctx.dl.opacity();
    ctx.push_clip(inspector_clip);
    if (gliding) {
      ctx.dl.set_opacity(prev_op * (0.45F + 0.55F * inspector_open_t));
    }
    draw_sheet(ctx, full_inspector, kSheetRadius);
    render_inspector_view(ctx, intent_queue_, snap, full_inspector, inspector_state_, md_cache_, insp_cbs);
    if (gliding) {
      ctx.dl.set_opacity(prev_op);
    }
    ctx.pop_clip();
    draw_vertical_splitter(ctx, insp_spec, insp_res, insp_interactive);
  }
}

void DesktopApp::render_tasks_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_routines = (view_ == NavView::routines);

  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x,
              std::floor(header.bottom()) - 0.5F,
              header.right(),
              std::floor(header.bottom()) - 0.5F,
              1.0F,
              th.line_soft);
  const float left_shift =
      draw_header_sidebar_toggle(ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() {
        toggle_sidebar();
      });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_x = header.x + pad_x + left_shift;
  const float title_w = draw_text_centered_y(ctx.dl,
                                             ctx.atlas,
                                             title_x,
                                             header.y,
                                             header.h,
                                             "Tasks",
                                             type::body,
                                             th.text,
                                             FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Threads", "Routines"};
  constexpr float kSegW = 152.0F;
  const float seg_x = title_x + title_w + 14.0F;
  const float right_limit = header.right() - kWindowControlsReserve - 8.0F;
  if (seg_x + kSegW + 84.0F < right_limit) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, kSegW, kCtrlH},
        kModeLabels,
        on_routines ? 1 : 0,
        [this](int idx) { set_view(idx == 0 ? NavView::tasks : NavView::routines); },
        type::label);
  }

  const bool creating = on_routines ? routines_state_.creating_routine : tasks_state_.creating_task;
  constexpr float kBtnW = 74.0F;
  const Rect new_btn{right_limit - kBtnW, ctrl_y, kBtnW, kCtrlH};
  draw_button(
      ctx,
      new_btn,
      creating ? "Close" : "New",
      creating ? ButtonVariant::secondary : ButtonVariant::primary,
      [this, on_routines]() {
        if (on_routines) {
          routines_state_.creating_routine = !routines_state_.creating_routine;
          if (routines_state_.creating_routine) {
            routines_state_.routine_title.clear();
            routines_state_.routine_trigger.clear();
            routines_state_.scroll.scroll_to(0.0F, false);
            set_focus(kRoutineNewTitleFocusId);
          }
        } else {
          tasks_state_.creating_task = !tasks_state_.creating_task;
          if (tasks_state_.creating_task) {
            tasks_state_.new_task_title.clear();
            set_focus(kTasksNewTitleFocusId);
          }
        }
      },
      creating ? IconKind::close : IconKind::plus);

  std::string count_text;
  if (on_routines) {
    const auto active_n =
        static_cast<std::size_t>(std::ranges::count_if(snap.routines, [](const RoutineView& r) { return r.enabled; }));
    count_text = std::format("{} active", active_n);
  } else {
    std::size_t waiting_n = 0U;
    std::size_t running_n = 0U;
    for (const auto& t : snap.coding_threads) {
      if (t.status == CodingThreadStatus::waiting_on_you) {
        ++waiting_n;
      } else if (t.status == CodingThreadStatus::running) {
        ++running_n;
      }
    }
    if (waiting_n > 0U && running_n > 0U) {
      count_text = std::format("{} waiting · {} running", waiting_n, running_n);
    } else if (waiting_n > 0U) {
      count_text = std::format("{} waiting", waiting_n);
    } else if (running_n > 0U) {
      count_text = std::format("{} running", running_n);
    } else {
      count_text = std::format("{} threads", snap.coding_threads.size());
    }
  }

  const float count_w = ctx.atlas.measure_text(count_text, type::label, FontStyle::regular);
  const float count_left_min = seg_x + kSegW + 14.0F;
  if (new_btn.x - 14.0F - count_w > count_left_min) {
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         new_btn.x - 14.0F - count_w,
                         header.y,
                         header.h,
                         count_text,
                         type::label,
                         th.muted,
                         FontStyle::regular);
  }

  const Rect body_clip{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  const float body_enter_t = std::clamp(motion_.spring(kHubBodyEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float body_offset_y = (1.0F - body_enter_t) * 6.0F;
  const Rect body = body_offset_y > 0.05F ? body_clip.translated(0.0F, body_offset_y) : body_clip;
  const float prev_op = ctx.dl.opacity();
  const bool animating_body = body_enter_t < 0.999F;
  if (animating_body) {
    ctx.push_clip(body_clip);
    ctx.dl.set_opacity(prev_op * std::clamp(0.45F + 0.55F * body_enter_t, 0.0F, 1.0F));
  }
  if (on_routines) {
    render_routines_view(ctx, intent_queue_, snap, body, routines_state_, [this](std::uint64_t fid) {
      set_focus(fid);
    });
  } else {
    render_tasks_view(
        ctx,
        intent_queue_,
        snap,
        body,
        tasks_state_,
        md_cache_,
        [this](const std::string& conv_id) {
          if (!conv_id.empty()) {
            dispatch(SelectConversationIntent{.conversation_id = conv_id, .mark_read = true});
          }
          set_view(NavView::chat);
        },
        [this](std::uint64_t fid) { set_focus(fid); },
        [this](std::string_view prompt) { prefill_chat_composer(prompt); });
  }
  if (animating_body) {
    ctx.dl.set_opacity(prev_op);
    ctx.pop_clip();
  }
}

void DesktopApp::render_agents_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x,
              std::floor(header.bottom()) - 0.5F,
              header.right(),
              std::floor(header.bottom()) - 0.5F,
              1.0F,
              th.line_soft);
  const float left_shift =
      draw_header_sidebar_toggle(ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() {
        toggle_sidebar();
      });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  const float title_x = header.x + pad_x + left_shift;
  const float title_w = draw_text_centered_y(ctx.dl,
                                             ctx.atlas,
                                             title_x,
                                             header.y,
                                             header.h,
                                             "Agents",
                                             type::body,
                                             th.text,
                                             FontStyle::semibold);

  const std::string count_text =
      snap.recent_team_members.empty()
          ? std::string{"Personal Agent"}
          : std::format("1 lead · {} {}",
                        snap.recent_team_members.size(),
                        snap.recent_team_members.size() == 1U ? "specialist" : "specialists");
  const float right_limit = header.right() - kWindowControlsReserve - 12.0F;
  const float count_w = ctx.atlas.measure_text(count_text, type::label, FontStyle::regular);
  if (right_limit - count_w > title_x + title_w + 16.0F) {
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         right_limit - count_w,
                         header.y,
                         header.h,
                         count_text,
                         type::label,
                         th.muted,
                         FontStyle::regular);
  }

  const Rect body{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  const float prev_agents_left = agents_state_.left_width;
  render_agents_view(
      ctx,
      intent_queue_,
      snap,
      body,
      agents_state_,
      [this](CompanionId cid) { dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = true}); },
      [this](std::uint64_t fid) { set_focus(fid); },
      [this]() { open_settings(SettingsPage::models, "default_model"); },
      [this](const std::string& tid) {
        tasks_state_.selected_thread_id = tid;
        set_view(NavView::tasks);
      },
      [this](const std::string& conv_id) {
        if (!conv_id.empty()) {
          dispatch(SelectConversationIntent{.conversation_id = conv_id, .mark_read = true});
        }
        set_view(NavView::chat);
      });
  if (std::abs(agents_state_.left_width - prev_agents_left) > 0.5F) {
    mark_prefs_dirty();
  }
}

void DesktopApp::render_usage_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x,
              std::floor(header.bottom()) - 0.5F,
              header.right(),
              std::floor(header.bottom()) - 0.5F,
              1.0F,
              th.line_soft);
  const float left_shift =
      draw_header_sidebar_toggle(ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() {
        toggle_sidebar();
      });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  const float title_x = header.x + pad_x + left_shift;
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       title_x,
                       header.y,
                       header.h,
                       "Usage",
                       type::body,
                       th.text,
                       FontStyle::semibold);

  const Rect body{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  render_usage_view(ctx, intent_queue_, snap, body, usage_state_, [this](CompanionId cid) {
    dispatch(SelectAgentDmIntent{.companion = cid, .open_chat = true});
  });
}

void DesktopApp::render_files_hub(UiCtx& ctx, const AgentSnapshot& snap, Rect sheet, bool show_sidebar_toggle) {
  if (sheet.w <= 40.0F || sheet.h <= kHeaderBarHeight) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool on_memory = (view_ == NavView::memory);

  const Rect header{sheet.x, sheet.y, sheet.w, kHeaderBarHeight};
  ctx.dl.line(header.x,
              std::floor(header.bottom()) - 0.5F,
              header.right(),
              std::floor(header.bottom()) - 0.5F,
              1.0F,
              th.line_soft);
  const float left_shift =
      draw_header_sidebar_toggle(ctx, header, show_sidebar_toggle, sidebar_effectively_open(), [this]() {
        toggle_sidebar();
      });
  const float pad_x = sheet.w >= 680.0F ? 20.0F : 14.0F;
  constexpr float kCtrlH = 28.0F;
  const float ctrl_y = header.y + (header.h - kCtrlH) * 0.5F;

  const float title_x = header.x + pad_x + left_shift;
  const float title_w = draw_text_centered_y(ctx.dl,
                                             ctx.atlas,
                                             title_x,
                                             header.y,
                                             header.h,
                                             "Library",
                                             type::body,
                                             th.text,
                                             FontStyle::semibold);

  constexpr std::array<std::string_view, 2> kModeLabels{"Workspace", "Memory"};
  constexpr float kSegW = 166.0F;
  const float seg_x = title_x + title_w + 14.0F;
  const float right_limit = header.right() - kWindowControlsReserve - 8.0F;
  if (seg_x + kSegW + 96.0F < right_limit) {
    draw_segmented_control(
        ctx,
        Rect{seg_x, ctrl_y, kSegW, kCtrlH},
        kModeLabels,
        on_memory ? 1 : 0,
        [this](int idx) { set_view(idx == 0 ? NavView::files : NavView::memory); },
        type::label);
  }

  const float meta_left_min = seg_x + kSegW + 14.0F;
  if (on_memory) {
    const bool creating = memory_state_.creating_note;
    constexpr float kBtnW = 96.0F;
    const Rect new_btn{right_limit - kBtnW, ctrl_y, kBtnW, kCtrlH};
    draw_button(
        ctx,
        new_btn,
        creating ? "Close" : "New note",
        creating ? ButtonVariant::secondary : ButtonVariant::primary,
        [this]() {
          memory_state_.creating_note = !memory_state_.creating_note;
          memory_state_.editing_note_id.clear();
          memory_state_.editing_original_scope.clear();
          if (memory_state_.creating_note) {
            memory_state_.title_editor.clear();
            memory_state_.body_editor.clear();
            memory_state_.scroll.scroll_to(0.0F, true);
            set_focus(kMemoryNewTitleFocusId);
          }
        },
        creating ? IconKind::close : IconKind::plus);

    const std::string count_text = std::format("{} {}", snap.notes.size(), snap.notes.size() == 1U ? "note" : "notes");
    const float count_w = ctx.atlas.measure_text(count_text, type::label, FontStyle::regular);
    if (new_btn.x - 14.0F - count_w > meta_left_min) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           new_btn.x - 14.0F - count_w,
                           header.y,
                           header.h,
                           count_text,
                           type::label,
                           th.muted,
                           FontStyle::regular);
    }
  } else {
    const bool compact_refresh = (right_limit - meta_left_min < 120.0F);
    const float btn_w = compact_refresh ? 28.0F : 84.0F;
    const Rect refresh_btn{right_limit - btn_w, ctrl_y, btn_w, kCtrlH};
    if (compact_refresh) {
      draw_icon_button(
          ctx,
          refresh_btn,
          IconKind::refresh,
          [this]() {
            intent_queue_.push(RefreshWorkspaceFilesIntent{.toast_message = "Workspace refreshed"});
            files_state_.cached_path.clear();
          },
          "Refresh workspace",
          false,
          14.0F,
          8.0F,
          widget_id("files.hdr.refresh"),
          IconButtonVariant::subtle);
    } else {
      draw_button(
          ctx,
          refresh_btn,
          "Refresh",
          ButtonVariant::secondary,
          [this]() {
            intent_queue_.push(RefreshWorkspaceFilesIntent{.toast_message = "Workspace refreshed"});
            files_state_.cached_path.clear();
          },
          IconKind::refresh);
    }

    const std::string repo = workspace_basename(snap.workspace_path);
    const float avail_meta_w = std::max(0.0F, refresh_btn.x - 14.0F - meta_left_min);
    if (avail_meta_w > 48.0F) {
      const float repo_w = std::min(avail_meta_w, ctx.atlas.measure_text(repo, type::code, FontStyle::mono));
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           refresh_btn.x - 14.0F - repo_w,
                           header.y,
                           header.h,
                           repo,
                           type::code,
                           th.muted,
                           FontStyle::mono,
                           avail_meta_w,
                           true);
    }
  }

  const Rect body_clip{sheet.x, sheet.y + kHeaderBarHeight, sheet.w, std::max(0.0F, sheet.h - kHeaderBarHeight)};
  const float body_enter_t = std::clamp(motion_.spring(kHubBodyEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float body_offset_y = (1.0F - body_enter_t) * 6.0F;
  const Rect body = body_offset_y > 0.05F ? body_clip.translated(0.0F, body_offset_y) : body_clip;
  const float prev_op = ctx.dl.opacity();
  const bool animating_body = body_enter_t < 0.999F;
  if (animating_body) {
    ctx.push_clip(body_clip);
    ctx.dl.set_opacity(prev_op * std::clamp(0.45F + 0.55F * body_enter_t, 0.0F, 1.0F));
  }
  if (on_memory) {
    render_memory_view(
        ctx,
        intent_queue_,
        snap,
        body,
        memory_state_,
        md_cache_,
        [this](std::uint64_t fid) { set_focus(fid); },
        [this](std::string_view prompt) { prefill_chat_composer(prompt); });
  } else {
    render_files_view(
        ctx,
        [this](std::string_view rel_path) {
          auto res = bridge_.read_workspace_file(rel_path);
          return res ? std::move(*res) : std::format("[{}]", res.error().message());
        },
        snap,
        body,
        files_state_,
        md_cache_,
        [this](std::uint64_t fid) { set_focus(fid); },
        [this](const std::string& rel_path) {
          if (!rel_path.empty() && !std::ranges::contains(chat_state_.attached_files, rel_path)) {
            if (chat_state_.attached_files.size() >= 4U) {
              chat_state_.attached_files.erase(chat_state_.attached_files.begin());
            }
            chat_state_.attached_files.push_back(rel_path);
          }
          set_view(NavView::chat);
          active_focus_id_ = kChatComposerFocusId;
          const std::size_t slash = rel_path.find_last_of('/');
          const std::string_view base =
              (slash == std::string::npos) ? std::string_view{rel_path} : std::string_view{rel_path}.substr(slash + 1U);
          show_toast(std::format("Attached {} to Chat", base));
        },
        [this](std::string_view prompt) { prefill_chat_composer(prompt); },
        [this](std::string_view path) { intent_queue_.push(OpenWorkspaceFileIntent{.rel_path = std::string{path}}); });
  }
  if (animating_body) {
    ctx.dl.set_opacity(prev_op);
    ctx.pop_clip();
  }
}

}  // namespace orangutan::vkui
