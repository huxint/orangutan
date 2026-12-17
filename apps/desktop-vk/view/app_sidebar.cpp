#include "view/app_sidebar.hpp"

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
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");
constexpr std::uint64_t kSidebarScrollId = widget_id("shell.sidebar.scroll");
constexpr std::uint64_t kAccountMenuOpenId = widget_id("shell.account_menu.open");

/// Workspace destinations listed in the persistent sidebar beneath search (conversations live below them).
struct SidebarNavSpec {
  NavView view;
  IconKind icon;
  std::string_view label;
  std::string_view shortcut;
};

constexpr std::array<SidebarNavSpec, 4> kSidebarNavItems{{
    {.view = NavView::tasks, .icon = IconKind::rail_tasks, .label = "Tasks", .shortcut = "Ctrl+2"},
    {.view = NavView::agents, .icon = IconKind::rail_agents, .label = "Agents", .shortcut = "Ctrl+3"},
    {.view = NavView::usage, .icon = IconKind::rail_usage, .label = "Usage", .shortcut = "Ctrl+4"},
    {.view = NavView::files, .icon = IconKind::rail_files, .label = "Files", .shortcut = "Ctrl+5"},
}};

[[nodiscard]] bool is_nav_item_active(NavView current, NavView item) noexcept {
  if (item == NavView::tasks) {
    return current == NavView::tasks || current == NavView::routines;
  }
  if (item == NavView::files) {
    return current == NavView::files || current == NavView::memory;
  }
  return current == item;
}

[[nodiscard]] std::string_view compact_sidebar_title(const ConversationSummary& conv) noexcept {
  if (conv.kind == ConversationKind::employee_dm) {
    constexpr std::string_view kSep = " \xC2\xB7 ";
    if (const std::size_t pos = conv.title.find(kSep); pos != std::string_view::npos && pos > 0U) {
      return std::string_view{conv.title}.substr(0U, pos);
    }
  }
  return conv.title;
}

[[nodiscard]] std::string_view compact_sidebar_preview(const ConversationSummary& conv,
                                                       std::string_view short_title) noexcept {
  const std::string_view preview =
      conv.preview_text.empty() ? std::string_view{conv.subtitle} : std::string_view{conv.preview_text};
  if (conv.kind == ConversationKind::employee_dm && !short_title.empty() && preview.starts_with(short_title) &&
      preview.size() > short_title.size() + 2U && preview.substr(short_title.size(), 2U) == ": ") {
    return preview.substr(short_title.size() + 2U);
  }
  return preview;
}

}  // namespace

TextEditor* active_editor(AppSidebarState& state, std::uint64_t focus_id) noexcept {
  if (state.creating_channel && focus_id == kSidebarNewChannelFocusId) {
    return &state.new_channel_editor;
  }
  return nullptr;
}

void render_window_controls(UiCtx& ctx, float logical_w, const WindowControlsCallbacks& cbs) {
  const Theme& th = ctx.theme;
  const float focus_t = ctx.smooth(kWindowFocusId, cbs.window_focused ? 1.0F : 0.0F, 16.0F);
  const float cy = std::round(kHeaderBarHeight * 0.5F);
  const float right = logical_w - kWindowControlsInset;
  const Rect close_rect{
      right - kWindowControlSize, cy - kWindowControlSize * 0.5F, kWindowControlSize, kWindowControlSize};
  const Rect max_rect{
      close_rect.x - kWindowControlGap - kWindowControlSize, close_rect.y, kWindowControlSize, kWindowControlSize};
  const Rect min_rect{
      max_rect.x - kWindowControlGap - kWindowControlSize, close_rect.y, kWindowControlSize, kWindowControlSize};

  const Color idle_ink = lerp_color(th.muted.with_alpha(0.70F), th.subtext, focus_t);

  // Quiet circular controls: neutral wash on hover, a single restrained red only under the pointer on Close.
  auto draw_control = [&ctx, &th, idle_ink](Rect rect,
                                            IconKind icon,
                                            float icon_size,
                                            std::uint64_t id,
                                            bool danger,
                                            std::string_view tooltip,
                                            std::function<void()> on_click) {
    const bool hovered = ctx.is_hovered(rect);
    const bool pressed = hovered && ctx.mouse_down;
    const float hover_t = ctx.smooth(widget_id("winctl.hov", id), hovered ? 1.0F : 0.0F, 22.0F);
    const float press_t = ctx.smooth(widget_id("winctl.prs", id), pressed ? 1.0F : 0.0F, 28.0F);
    const float r = kWindowControlSize * 0.5F * (1.0F - 0.04F * press_t);
    if (hover_t > 0.005F) {
      const Color fill = danger ? lerp_color(th.red, lerp_color(th.red, th.text, 0.12F), press_t)
                                : lerp_color(th.hover, th.selected, press_t);
      ctx.dl.circle(rect.center_x(), rect.center_y(), r, fill.with_alpha(hover_t));
    }
    const Color fg = danger ? lerp_color(idle_ink, hex(0xFFFFFF), hover_t) : lerp_color(idle_ink, th.text, hover_t);
    ctx.dl.icon(icon, rect.center_x(), rect.center_y(), icon_size, fg);
    if (hovered && !tooltip.empty()) {
      ctx.set_tooltip(rect, std::string{tooltip});
    }
    ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
  };

  draw_control(min_rect, IconKind::window_min, 11.0F, 1ULL, false, "Minimize", cbs.on_minimize);
  draw_control(max_rect,
               cbs.window_maximized ? IconKind::window_restore : IconKind::window_max,
               10.5F,
               2ULL,
               false,
               cbs.window_maximized ? "Restore" : "Maximize",
               cbs.on_toggle_maximize);
  draw_control(close_rect, IconKind::close, 11.0F, 3ULL, true, "Close", cbs.on_close);
}

void render_app_sidebar(UiCtx& ctx,
                        const AgentSnapshot& snap,
                        Rect area,
                        bool in_drawer,
                        AppSidebarState& state,
                        const AppSidebarCallbacks& cbs) {
  if (area.w <= 48.0F || area.h <= 96.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const Color sidebar_bg = th.sidebar;
  ctx.dl.rect(area, 0.0F, sidebar_bg);

  constexpr float kPadX = 12.0F;
  constexpr float kRowR = 8.0F;
  const float inner_x = area.x + kPadX;
  const float inner_w = std::max(40.0F, area.w - kPadX * 2.0F);

  // 1. Header band (doubles as window drag region): ink brand mark + wordmark, collapse control on the right.
  const Rect header{area.x, area.y, area.w, kHeaderBarHeight};
  {
    constexpr float kMark = 22.0F;
    const Rect mark{inner_x + 4.0F, std::round(header.center_y() - kMark * 0.5F), kMark, kMark};
    ctx.dl.rect(mark, 7.0F, th.primary);
    ctx.dl.ring(mark.center_x(), mark.center_y(), 5.2F, 2.0F, th.on_primary);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   mark.x + mark.w + 10.0F,
                                   header.y,
                                   header.h,
                                   "Orangutan",
                                   type::body,
                                   th.text,
                                   FontStyle::semibold,
                                   std::max(24.0F, header.w - 96.0F),
                                   true);

    const Rect collapse_btn{area.x + area.w - kPadX - 28.0F, std::round(header.center_y() - 14.0F), 28.0F, 28.0F};
    draw_icon_button(ctx,
                     collapse_btn,
                     IconKind::sidebar_left,
                     cbs.on_collapse,
                     in_drawer ? "Close sidebar" : "Hide sidebar (Ctrl+B)",
                     false,
                     15.0F,
                     8.0F,
                     widget_id("sidebar.collapse"));
  }

  float y = header.y + header.h + 2.0F;

  // 2. Search field: opens the Ctrl+K command palette (jump to chats, files, agents, settings).
  {
    const Rect search{inner_x, y, inner_w, 34.0F};
    const bool hov = ctx.is_hovered(search);
    const float hov_t = ctx.smooth(widget_id("sidebar.search.hov"), (hov || cbs.palette_open) ? 1.0F : 0.0F, 18.0F);
    ctx.dl.rect(search, kRowR, th.input_bg, lerp_color(th.line, th.line_strong, hov_t), 1.0F);
    ctx.dl.icon(IconKind::search, search.x + 16.0F, search.center_y(), 13.5F, lerp_color(th.muted, th.subtext, hov_t));
    float label_max_w = std::max(24.0F, search.w - 44.0F);
    if (search.w >= 168.0F) {
      const float chip_w = draw_kbd_chip(ctx, search.x + search.w - 7.0F, search.center_y(), "Ctrl K");
      label_max_w = std::max(24.0F, search.w - 44.0F - chip_w - 8.0F);
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   search.x + 31.0F,
                                   search.y,
                                   search.h,
                                   "Search",
                                   type::ui,
                                   th.muted,
                                   FontStyle::regular,
                                   label_max_w,
                                   true);
    ctx.add_hit(search, cbs.on_open_palette, CursorKind::pointer);
    y += search.h + 10.0F;
  }

  // 3. Workspace destinations (labeled, never icon-only) with a calm neutral selection.
  std::size_t waiting_threads = 0U;
  for (const auto& t : snap.coding_threads) {
    if (t.status == CodingThreadStatus::waiting_on_you) {
      ++waiting_threads;
    }
  }
  constexpr float kNavH = 32.0F;
  for (std::size_t i = 0U; i < kSidebarNavItems.size(); ++i) {
    const SidebarNavSpec& spec = kSidebarNavItems[i];
    const Rect row{area.x + 6.0F, y, area.w - 12.0F, kNavH};
    const bool active = is_nav_item_active(cbs.active_view, spec.view);
    const bool hov = ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("sidebar.nav.hov", i), (hov && !active) ? 1.0F : 0.0F, 18.0F);
    const float act_t = ctx.smooth(widget_id("sidebar.nav.act", i), active ? 1.0F : 0.0F, 20.0F);
    if (act_t > 0.005F) {
      ctx.dl.rect(row, kRowR, th.selected.with_alpha(act_t));
    }
    if (hov_t > 0.005F) {
      ctx.dl.rect(row, kRowR, th.sidebar_hover.with_alpha(hov_t * (1.0F - act_t)));
    }
    const Color ink = lerp_color(lerp_color(th.subtext, th.text, hov_t), th.text, act_t);
    const Color icon_ink = lerp_color(lerp_color(th.muted, th.subtext, hov_t), th.text, act_t);
    ctx.dl.icon(spec.icon, row.x + 16.0F, row.center_y(), 15.5F, icon_ink);
    float label_max_w = row.w - 44.0F;
    if (spec.view == NavView::tasks && waiting_threads > 0U) {
      const std::string count = std::to_string(waiting_threads);
      const float cw = ctx.atlas.measure_text(count, type::label, FontStyle::medium);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     row.x + row.w - 12.0F - cw,
                                     row.y,
                                     row.h,
                                     count,
                                     type::label,
                                     th.amber,
                                     FontStyle::semibold);
      label_max_w -= cw + 12.0F;
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   row.x + 34.0F,
                                   row.y,
                                   row.h,
                                   spec.label,
                                   type::ui,
                                   ink,
                                   active ? FontStyle::semibold : FontStyle::medium,
                                   std::max(16.0F, label_max_w),
                                   true);
    if (hov) {
      ctx.set_tooltip(row, std::format("{} ({})", spec.label, spec.shortcut));
    }
    ctx.add_hit(
        row,
        [cb = cbs.on_select_view, next = spec.view]() {
          if (cb) {
            cb(next);
          }
        },
        CursorKind::pointer);
    y += kNavH + 2.0F;
  }
  y += 14.0F;

  // 4. Footer: account (avatar + workspace) and settings, pinned to the bottom edge.
  constexpr float kFooterH = 56.0F;
  const Rect footer{area.x, area.y + area.h - kFooterH, area.w, kFooterH};
  {
    const Rect settings_btn{footer.x + footer.w - kPadX - 30.0F, std::round(footer.center_y() - 15.0F), 30.0F, 30.0F};
    const Rect account{
        footer.x + 6.0F, footer.y + 10.0F, std::max(40.0F, settings_btn.x - 4.0F - (footer.x + 6.0F)), 36.0F};
    state.account_btn_rect = account;
    const bool acc_hov = ctx.is_hovered(account);
    const float acc_t =
        ctx.smooth(widget_id("sidebar.account.hov"), (acc_hov || state.account_menu_open) ? 1.0F : 0.0F, 18.0F);
    if (acc_t > 0.005F) {
      ctx.dl.rect(account, kRowR, th.sidebar_hover.with_alpha(acc_t));
    }
    constexpr float kAv = 26.0F;
    const float av_cx = account.x + 6.0F + kAv * 0.5F + 4.0F;
    ctx.dl.circle(av_cx, account.center_y(), kAv * 0.5F, th.selected);
    const float h_w = ctx.atlas.measure_text("H", type::label, FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(
        ctx.dl, av_cx - h_w * 0.5F, account.y, account.h, "H", type::label, th.text, FontStyle::semibold);
    const float name_x = av_cx + kAv * 0.5F + 10.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   name_x,
                                   account.y,
                                   account.h,
                                   workspace_basename(snap.workspace_path),
                                   type::ui,
                                   th.text,
                                   FontStyle::medium,
                                   std::max(16.0F, account.x + account.w - 8.0F - name_x),
                                   true);
    if (acc_hov && !state.account_menu_open) {
      ctx.set_tooltip(account, "Account, theme & help");
    }
    ctx.add_hit(account, [&state]() { state.account_menu_open = !state.account_menu_open; }, CursorKind::pointer);

    draw_icon_button(ctx,
                     settings_btn,
                     IconKind::rail_settings,
                     cbs.on_toggle_settings,
                     "Settings (Ctrl+,)",
                     cbs.settings_open,
                     15.0F,
                     8.0F,
                     widget_id("sidebar.settings"));
  }

  // 5. Conversations: pinned rooms, direct messages with agents, and channels — single-line calm rows.
  std::vector<const ConversationSummary*> pinned;
  std::vector<const ConversationSummary*> employees;
  std::vector<const ConversationSummary*> channels;
  for (const auto& conv : snap.conversations) {
    switch (conv.kind) {
      case ConversationKind::pinned:
        pinned.push_back(&conv);
        break;
      case ConversationKind::employee_dm:
        employees.push_back(&conv);
        break;
      case ConversationKind::channel:
        channels.push_back(&conv);
        break;
    }
  }

  const Rect list_vp{area.x, y, area.w, std::max(0.0F, footer.y - y)};
  if (list_vp.h > 24.0F) {
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(list_vp);
    float ly = list_vp.y - state.scroll.scroll_y;
    const float start_y = ly;

    constexpr float kRowH = 34.0F;
    constexpr float kRowGap = 1.0F;
    constexpr float kSectionH = 28.0F;
    const bool chat_active = (cbs.active_view == NavView::chat);

    auto draw_conv_row = [&ctx, &snap, &th, &list_vp, sidebar_bg, chat_active, &state, &cbs](
                             const ConversationSummary& conv, float ry) {
      if (ry + kRowH < list_vp.y - 8.0F || ry > list_vp.y + list_vp.h + 8.0F) {
        return;
      }
      const Rect row{list_vp.x + 6.0F, ry, list_vp.w - 12.0F, kRowH};
      const bool is_selected = chat_active && (conv.id == snap.active_conversation_id);
      const bool hovered = ctx.is_hovered(row);
      const std::uint64_t row_id = widget_id("sidebar.conv", widget_id(conv.id));
      const float hover_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 18.0F);
      const float select_t = ctx.smooth(widget_id("sidebar.conv.sel", row_id), is_selected ? 1.0F : 0.0F, 20.0F);
      const Color row_bg = lerp_color(lerp_color(sidebar_bg, th.sidebar_hover, hover_t), th.selected, select_t);
      if (select_t > 0.005F || hover_t > 0.005F) {
        ctx.dl.rect(row, kRowR, row_bg);
      }

      const float av_cx = row.x + 17.0F;
      const float av_cy = row.center_y();
      constexpr float kAv = 22.0F;
      const bool conv_streaming =
          (conv.id == snap.active_conversation_id) &&
          (snap.busy || std::ranges::any_of(snap.messages, [](const ChatMessage& m) { return m.streaming; }));
      if (conv_streaming) {
        ctx.request_frame(FrameDemand::ambient);
      }
      if (conv.avatar_companion.has_value() && conv.kind != ConversationKind::channel) {
        const CompanionId cid = *conv.avatar_companion;
        const bool is_dm = conv.kind == ConversationKind::employee_dm;
        const AgentOnlineStatus st = conv_streaming ? AgentOnlineStatus::working : status_for_companion(snap, cid);
        draw_avatar_companion(ctx,
                              av_cx,
                              av_cy,
                              kAv,
                              cid,
                              is_dm ? mood_for_status(st) : (conv_streaming ? CompanionMood::working : CompanionMood::idle),
                              cbs.animate_companions || conv_streaming,
                              is_dm ? state.pet_bounces[companion_slot(cid)] : 0.0F,
                              is_dm,
                              st,
                              row_bg);
      } else {
        draw_avatar_channel(ctx, av_cx, av_cy, kAv, is_selected);
      }

      const float tx = row.x + 36.0F;
      float right_edge = row.x + row.w - 10.0F;
      if (conv_streaming) {
        // Three breathing dots replace the trailing slot while the active room is responding.
        for (int di = 0; di < 3; ++di) {
          const float wave = 0.5F + 0.5F * std::sin(ctx.time_sec * 5.2F - static_cast<float>(di) * 0.9F);
          ctx.dl.circle(right_edge - 2.0F - static_cast<float>(2 - di) * 6.0F,
                        row.center_y() - wave * 1.2F,
                        1.7F,
                        th.subtext.with_alpha(0.35F + 0.55F * wave));
        }
        right_edge -= 22.0F;
      } else if (conv.unread_count > 0U) {
        const float uw = draw_unread_pill(ctx, right_edge, row.center_y(), static_cast<int>(conv.unread_count));
        right_edge -= uw + 8.0F;
      }

      const bool unread = conv.unread_count > 0U;
      const FontStyle title_style = (is_selected || unread) ? FontStyle::semibold : FontStyle::regular;
      const Color title_ink = (is_selected || unread) ? th.text : lerp_color(th.subtext, th.text, hover_t);
      const std::string_view display_title = compact_sidebar_title(conv);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     row.y,
                                     row.h,
                                     display_title,
                                     type::ui,
                                     title_ink,
                                     title_style,
                                     std::max(16.0F, right_edge - tx),
                                     true);
      if (hovered) {
        const std::string_view preview = compact_sidebar_preview(conv, display_title);
        if (!preview.empty()) {
          ctx.set_tooltip(row, std::string{preview});
        }
      }

      ctx.add_hit(
          row,
          [&state,
           on_select = cbs.on_select_conversation,
           cid = conv.id,
           avatar = conv.avatar_companion,
           kind = conv.kind]() {
            if (kind == ConversationKind::employee_dm && avatar.has_value()) {
              state.pet_bounces[companion_slot(*avatar)] = 0.75F;
            }
            if (on_select) {
              on_select(cid);
            }
          },
          CursorKind::pointer);
    };

    auto draw_section = [&ctx, &list_vp, &ly](std::string_view title, bool& expanded) {
      const Rect sec{list_vp.x + 6.0F, ly, list_vp.w - 12.0F, kSectionH};
      draw_section_header(ctx, sec, title, true, expanded, [&expanded]() { expanded = !expanded; });
      ly += kSectionH + 2.0F;
    };

    if (pinned.empty() && employees.empty() && channels.empty()) {
      ctx.atlas.draw_text(
          ctx.dl, list_vp.x + 18.0F, ly + 8.0F, "No conversations yet", type::label, th.muted, FontStyle::regular);
      ly += 40.0F;
    }

    if (!pinned.empty()) {
      draw_section("Pinned", state.pinned_expanded);
      if (state.pinned_expanded) {
        for (const ConversationSummary* cp : pinned) {
          draw_conv_row(*cp, ly);
          ly += kRowH + kRowGap;
        }
      }
      ly += 12.0F;
    }

    if (!employees.empty()) {
      draw_section("Direct messages", state.employees_expanded);
      if (state.employees_expanded) {
        for (const ConversationSummary* cp : employees) {
          draw_conv_row(*cp, ly);
          ly += kRowH + kRowGap;
        }
      }
      ly += 12.0F;
    }

    {
      const float sec_y = ly;
      draw_section("Channels", state.channels_expanded);
      const Rect add_btn{list_vp.x + list_vp.w - 6.0F - 4.0F - 24.0F, sec_y + (kSectionH - 24.0F) * 0.5F, 24.0F, 24.0F};
      draw_icon_button(
          ctx,
          add_btn,
          IconKind::plus,
          [&state, on_focus = cbs.on_set_focus, on_cancel = cbs.on_cancel_new_channel]() {
            if (!state.creating_channel) {
              state.creating_channel = true;
              state.channels_expanded = true;
              state.new_channel_editor.clear();
              if (on_focus) {
                on_focus(kSidebarNewChannelFocusId);
              }
            } else if (on_cancel) {
              on_cancel();
            } else {
              state.creating_channel = false;
              state.new_channel_editor.clear();
            }
          },
          "New channel",
          state.creating_channel,
          13.0F,
          6.0F,
          widget_id("sidebar.channels.add"));

      if (state.creating_channel) {
        const Rect input_r{list_vp.x + 12.0F, ly + 2.0F, list_vp.w - 24.0F, 32.0F};
        draw_text_box(
            ctx,
            input_r,
            state.new_channel_editor,
            kSidebarNewChannelFocusId,
            "channel-name",
            ctx.active_focus_id == kSidebarNewChannelFocusId,
            [on_focus = cbs.on_set_focus]() {
              if (on_focus) {
                on_focus(kSidebarNewChannelFocusId);
              }
            },
            type::ui,
            false);
        const float act_y = input_r.y + input_r.h + 8.0F;
        const float btn_w = std::max(40.0F, (input_r.w - 8.0F) * 0.5F);
        draw_button(
            ctx,
            Rect{input_r.x, act_y, btn_w, 28.0F},
            "Cancel",
            ButtonVariant::ghost,
            [&state, on_cancel = cbs.on_cancel_new_channel]() {
              if (on_cancel) {
                on_cancel();
              } else {
                state.creating_channel = false;
                state.new_channel_editor.clear();
              }
            });
        const bool can_create = !trim_copy(state.new_channel_editor.text()).empty();
        draw_button(ctx,
                    Rect{input_r.x + btn_w + 8.0F, act_y, btn_w, 28.0F},
                    "Create",
                    ButtonVariant::primary,
                    cbs.on_submit_new_channel,
                    std::nullopt,
                    can_create);
        ly = act_y + 28.0F + 12.0F;
      }

      if (state.channels_expanded) {
        for (const ConversationSummary* cp : channels) {
          draw_conv_row(*cp, ly);
          ly += kRowH + kRowGap;
        }
      }
    }

    ctx.pop_clip();
    state.scroll.set_bounds(ly - start_y + 12.0F, list_vp.h);
    ctx.register_scroll_region(list_vp, &state.scroll);
    draw_scrollbar(ctx, list_vp, state.scroll, kSidebarScrollId);

    // Soft hairlines appear only once the list scrolls beneath the fixed navigation block or above the footer.
    const float scrolled_t = std::clamp(state.scroll.scroll_y / 16.0F, 0.0F, 1.0F);
    if (scrolled_t > 0.01F) {
      ctx.dl.divider(area.x, list_vp.y, area.w, th.line.with_alpha(scrolled_t), 1.0F);
    }
    const float bottom_t = std::clamp((state.scroll.max_y - state.scroll.scroll_y) / 16.0F, 0.0F, 1.0F);
    if (bottom_t > 0.01F) {
      ctx.dl.divider(area.x, footer.y, area.w, th.line.with_alpha(bottom_t), 1.0F);
    }
  }
}

void render_account_menu(UiCtx& ctx,
                         const AgentSnapshot& snap,
                         AppSidebarState& state,
                         const AppSidebarCallbacks& cbs) {
  const bool open = state.account_menu_open && !cbs.modal_open;
  const float open_t = std::clamp(ctx.spring(kAccountMenuOpenId, open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (!open && open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  if (open) {
    ctx.add_hit(
        Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h},
        [&state]() { state.account_menu_open = false; },
        CursorKind::arrow);
  }

  constexpr float kPopW = 236.0F;
  constexpr float kPopH = 212.0F;
  constexpr float kPopR = 12.0F;
  const float px = std::round(std::max(8.0F, state.account_btn_rect.x));
  const float py = std::round(std::clamp(state.account_btn_rect.y - kPopH - 8.0F + (1.0F - open_t) * 6.0F,
                                         kHeaderBarHeight,
                                         std::max(kHeaderBarHeight, ctx.logical_h - kPopH - 10.0F)));
  const Rect box{px, py, kPopW, kPopH};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (open) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  // Header: workspace name
  float y = box.y + 12.0F;
  ctx.atlas.draw_text(ctx.dl, box.x + 12.0F, y, "Workspace", type::meta, th.muted, FontStyle::semibold);
  y += 16.0F;
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               box.x + 12.0F,
                               y,
                               box.w - 24.0F,
                               workspace_basename(snap.workspace_path),
                               type::code,
                               th.text,
                               FontStyle::mono);
  y += 24.0F;

  static constexpr std::array<std::string_view, 3> kThemeLabels{"System", "Light", "Dark"};
  const int cur_theme = (cbs.theme_mode == ThemeMode::light) ? 1 : ((cbs.theme_mode == ThemeMode::dark) ? 2 : 0);
  draw_segmented_control(
      ctx,
      Rect{box.x + 10.0F, y, box.w - 20.0F, 28.0F},
      kThemeLabels,
      cur_theme,
      [cb = cbs.on_set_theme_mode, toast = ctx.on_show_toast](int idx) {
        const ThemeMode mode = (idx == 1) ? ThemeMode::light : ((idx == 2) ? ThemeMode::dark : ThemeMode::system);
        if (cb) {
          cb(mode);
        }
        if (toast) {
          toast(std::format("Theme: {}", kThemeLabels[static_cast<std::size_t>(std::clamp(idx, 0, 2))]));
        }
      },
      type::meta,
      widget_id("shell.account.theme"));
  y += 37.0F;

  ctx.dl.divider(box.x + 1.0F, y, box.w - 2.0F, th.line_soft, 1.0F);
  y += 6.0F;

  const float item_r = concentric_radius(kPopR, 6.0F);
  std::uint64_t item_idx = 0ULL;
  auto draw_item = [&ctx, &th, &box, &y, open, item_r, &item_idx](IconKind icon,
                                                                  std::string_view label,
                                                                  std::string_view hint,
                                                                  std::function<void()> on_click) {
    const std::uint64_t row_id = widget_id("shell.account.row", item_idx++);
    const Rect row{box.x + 6.0F, y, box.w - 12.0F, 30.0F};
    const bool hov = open && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(row_id, hov ? 1.0F : 0.0F, 22.0F);
    if (hov_t > 0.005F) {
      ctx.dl.rect(row, item_r, th.hover.with_alpha(hov_t));
    }
    ctx.dl.icon(icon, row.x + 15.0F, row.center_y(), 13.5F, lerp_color(th.subtext, th.text, hov_t));
    ctx.atlas.draw_text_centered_y(ctx.dl, row.x + 30.0F, row.y, row.h, label, type::ui, th.text, FontStyle::medium);
    if (!hint.empty()) {
      draw_kbd_chip(ctx, row.x + row.w - 6.0F, row.center_y(), hint);
    }
    if (open) {
      ctx.add_hit(row, std::move(on_click), CursorKind::pointer);
    }
    y += 32.0F;
  };

  draw_item(IconKind::rail_settings, "Settings…", "Ctrl+,", [cb = cbs.on_open_settings_page, &state]() {
    state.account_menu_open = false;
    if (cb) {
      cb(SettingsPage::appearance);
    }
  });
  draw_item(IconKind::command, "Keyboard shortcuts", "", [cb = cbs.on_open_settings_page, &state]() {
    state.account_menu_open = false;
    if (cb) {
      cb(SettingsPage::shortcuts);
    }
  });
  draw_item(IconKind::alert_circle, "About & Diagnostics", "", [cb = cbs.on_open_settings_page, &state]() {
    state.account_menu_open = false;
    if (cb) {
      cb(SettingsPage::about);
    }
  });

  ctx.dl.set_opacity(prev_op);
}

}  // namespace orangutan::vkui
