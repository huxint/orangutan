#include "view/chat_sidebar.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "ui/widgets.hpp"
#include "view/chat.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kSidebarScrollId = widget_id("shell.sidebar.scroll");

constexpr std::array<CompanionId, 6U> kSidebarCompanions{{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
}};

[[nodiscard]] std::string_view compact_sidebar_title(const ConversationSummary& conv) noexcept {
  if (conv.kind == ConversationKind::employee_dm) {
    constexpr std::string_view kSep = " \xC2\xB7 ";
    if (const std::size_t pos = conv.title.find(kSep); pos != std::string::npos && pos > 0U) {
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

void draw_channel_streaming_dot(UiCtx& ctx, float av_cx, float av_cy, float avatar_size, Color row_bg) {
  const float radius = avatar_size * 0.5F;
  constexpr float kDotRadius = 3.6F;
  const float dx = av_cx + radius * 0.72F;
  const float dy = av_cy + radius * 0.72F;
  const Color dot_col = ctx.theme.accent;
  const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F);
  ctx.dl.circle(dx, dy, kDotRadius + 1.5F + pulse * 1.4F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.45F)));
  ctx.dl.circle(dx, dy, kDotRadius + 1.55F, row_bg);
  ctx.dl.circle(dx, dy, kDotRadius, dot_col);
}

void sort_pinned_first(std::vector<const ConversationSummary*>& items) {
  std::ranges::stable_partition(items, [](const ConversationSummary* c) { return c->pinned; });
}

}  // namespace

TextEditor* active_editor(ChatSidebarState& state, std::uint64_t focus_id) noexcept {
  if (state.search_open && focus_id == kSidebarSearchFocusId) {
    return &state.search_editor;
  }
  if (state.creating_channel && focus_id == kSidebarNewChannelFocusId) {
    return &state.new_channel_editor;
  }
  if (!state.renaming_conv_id.empty() && focus_id == kSidebarRenameFocusId) {
    return &state.rename_editor;
  }
  return nullptr;
}

void render_chat_sidebar(UiCtx& ctx,
                         IntentQueue& intents,
                         const AgentSnapshot& snap,
                         Rect area,
                         ChatSidebarState& state,
                         const ChatSidebarCallbacks& cbs) {
  if (area.w <= 48.0F || area.h <= 64.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const Color sidebar_bg = th.bg;
  ctx.dl.rect(area, 0.0F, sidebar_bg);

  for (float& bounce : state.pet_bounces) {
    if (bounce > 0.0F) {
      bounce = std::max(0.0F, bounce - ctx.dt_sec * 2.6F);
    }
  }

  // Clean borderless 44px section header (Chats + Filter + New Chat)
  const Rect header{area.x, area.y, area.w, 44.0F};
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 header.x + 12.0F,
                                 header.y,
                                 header.h,
                                 "Chats",
                                 type::title,
                                 th.text,
                                 FontStyle::semibold,
                                 std::max(40.0F, header.w - 84.0F),
                                 true);

  const float btn_y = header.y + (header.h - 28.0F) * 0.5F;
  const Rect new_chat_btn{header.x + header.w - 10.0F - 28.0F, btn_y, 28.0F, 28.0F};
  const Rect search_btn{new_chat_btn.x - 4.0F - 28.0F, btn_y, 28.0F, 28.0F};

  draw_icon_button(
      ctx,
      search_btn,
      IconKind::search,
      [&state, on_focus = cbs.on_set_focus]() {
        state.search_open = !state.search_open;
        if (state.search_open) {
          state.creating_channel = false;
          state.renaming_conv_id.clear();
          if (on_focus) {
            on_focus(kSidebarSearchFocusId);
          }
        } else {
          state.search_editor.clear();
          if (on_focus) {
            on_focus(kChatComposerFocusId);
          }
        }
      },
      "Filter chats",
      state.search_open,
      14.5F,
      8.0F,
      widget_id("sidebar.hdr.search"));

  draw_icon_button(
      ctx,
      new_chat_btn,
      IconKind::new_chat,
      [&intents, &state, on_new = cbs.on_new_chat, on_after = cbs.on_after_select, busy = snap.busy]() {
        if (busy) {
          intents.push(ShowToastIntent{.text = "Finish or stop the current turn first"});
          return;
        }
        state.creating_channel = false;
        state.renaming_conv_id.clear();
        if (on_new) {
          on_new();
        } else {
          intents.push(NewConversationIntent{});
          if (on_after) {
            on_after();
          }
        }
      },
      "New chat (Ctrl+N)",
      false,
      14.5F,
      8.0F,
      widget_id("sidebar.hdr.new_chat"));

  float top_y = header.y + header.h;

  // Compact Forest Companions quick-jump & live-mood strip (replaces 6 permanent DM rows)
  {
    constexpr float kStripH = 42.0F;
    const Rect strip{area.x + 8.0F, top_y + 2.0F, std::max(40.0F, area.w - 16.0F), kStripH};
    const float slot_w = std::min(36.0F, strip.w / static_cast<float>(kSidebarCompanions.size()));
    const float start_x = strip.x + (strip.w - slot_w * static_cast<float>(kSidebarCompanions.size())) * 0.5F;

    std::optional<CompanionId> active_dm_companion;
    for (const auto& conv : snap.conversations) {
      if (conv.id == snap.active_conversation_id && conv.kind == ConversationKind::employee_dm) {
        active_dm_companion = conv.avatar_companion;
        break;
      }
    }

    for (std::size_t ci = 0U; ci < kSidebarCompanions.size(); ++ci) {
      const CompanionId cid = kSidebarCompanions[ci];
      const AgentOnlineStatus st = status_for_companion(snap, cid);
      const bool active_dm = (active_dm_companion == cid);
      const bool busy_or_waiting = (st == AgentOnlineStatus::working || st == AgentOnlineStatus::waiting);
      const Rect hit{start_x + static_cast<float>(ci) * slot_w, strip.y + 4.0F, slot_w, 34.0F};
      const bool hov = ctx.is_hovered(hit);
      const float hov_t = ctx.smooth(widget_id("sidebar.strip.hov", ci), (!active_dm && hov) ? 1.0F : 0.0F, 20.0F);
      const Color halo_bg = active_dm ? th.selected : lerp_color(sidebar_bg, th.sidebar_hover, hov_t);
      if (active_dm || hov_t > 0.005F) {
        ctx.dl.circle(hit.center_x(), hit.center_y(), 16.0F, halo_bg);
      }
      if (busy_or_waiting) {
        ctx.request_frame(FrameDemand::ambient);
      }
      draw_avatar_companion(ctx,
                            hit.center_x(),
                            hit.center_y(),
                            26.0F,
                            cid,
                            mood_for_status(st),
                            cbs.animate_companions || busy_or_waiting,
                            state.pet_bounces[companion_slot(cid)],
                            busy_or_waiting,
                            st,
                            halo_bg);

      std::uint32_t dm_unread = 0U;
      for (const auto& conv : snap.conversations) {
        if (conv.kind == ConversationKind::employee_dm && conv.avatar_companion == cid) {
          dm_unread = conv.unread_count;
          break;
        }
      }
      if (dm_unread > 0U && !busy_or_waiting) {
        const float px = hit.center_x() + 9.5F;
        const float py = hit.center_y() - 9.5F;
        ctx.dl.circle(px, py, 4.0F, halo_bg);
        ctx.dl.circle(px, py, 2.7F, th.accent);
      }

      if (hov) {
        const auto& prof = companion_profile(cid);
        std::string tip = std::format("{} · {}", prof.name, prof.role_title);
        for (const auto& a : snap.agents) {
          if (a.id == cid && !a.current_task.empty() && busy_or_waiting) {
            tip = std::format("{} — {}", prof.name, a.current_task);
            break;
          }
        }
        ctx.set_tooltip(hit, std::move(tip));
      }
      ctx.add_hit(
          hit,
          [&intents, &state, cid, after = cbs.on_after_select]() {
            state.renaming_conv_id.clear();
            state.pet_bounces[companion_slot(cid)] = 0.75F;
            intents.push(SelectAgentDmIntent{.companion = cid, .open_chat = false});
            if (after) {
              after();
            }
          },
          CursorKind::pointer);
    }
    top_y += kStripH + 4.0F;
  }

  // Optional inline borderless search input
  if (state.search_open) {
    const Rect search_rect{area.x + 8.0F, top_y + 4.0F, std::max(40.0F, area.w - 16.0F), 30.0F};
    draw_search_input(ctx,
                      search_rect,
                      state.search_editor,
                      kSidebarSearchFocusId,
                      "Search…",
                      ctx.active_focus_id == kSidebarSearchFocusId,
                      [on_focus = cbs.on_set_focus]() {
                        if (on_focus) {
                          on_focus(kSidebarSearchFocusId);
                        }
                      });
    top_y += 42.0F;
  }

  // Optional inline borderless tonal new-channel form with companion member picker
  if (state.creating_channel) {
    const Rect form{area.x + 8.0F, top_y + 4.0F, std::max(40.0F, area.w - 16.0F), 132.0F};
    ctx.dl.rect(form, 10.0F, th.fill(1.1F));
    ctx.atlas.draw_text(ctx.dl, form.x + 10.0F, form.y + 8.0F, "New channel", type::label, th.subtext, FontStyle::semibold);

    const Rect input_r{form.x + 8.0F, form.y + 26.0F, std::max(24.0F, form.w - 16.0F), 30.0F};
    draw_text_box(
        ctx,
        input_r,
        state.new_channel_editor,
        kSidebarNewChannelFocusId,
        "#channel-name",
        ctx.active_focus_id == kSidebarNewChannelFocusId,
        [on_focus = cbs.on_set_focus]() {
          if (on_focus) {
            on_focus(kSidebarNewChannelFocusId);
          }
        },
        type::ui,
        false);

    // Compact Forest Companion member toggles (always keep >= 1 selected)
    const float av_row_y = form.y + 64.0F;
    const float slot_w = std::min(30.0F, (form.w - 16.0F) / 6.0F);
    const float row_start_x = form.x + 8.0F + ((form.w - 16.0F) - slot_w * 6.0F) * 0.5F;
    for (std::size_t ci = 0U; ci < kSidebarCompanions.size(); ++ci) {
      const CompanionId cid = kSidebarCompanions[ci];
      const bool picked = state.new_channel_members[ci];
      const Rect hit{row_start_x + static_cast<float>(ci) * slot_w, av_row_y, slot_w, 26.0F};
      const bool hov = ctx.is_hovered(hit);
      if (picked) {
        ctx.dl.circle(hit.center_x(), hit.center_y(), 12.0F, th.accent_soft, th.accent.with_alpha(0.65F), 1.2F);
      } else if (hov) {
        ctx.dl.circle(hit.center_x(), hit.center_y(), 12.0F, th.hover);
      }
      const float prev_op = ctx.dl.opacity();
      ctx.dl.set_opacity(prev_op * (picked ? 1.0F : 0.42F));
      draw_avatar_companion(ctx, hit.center_x(), hit.center_y(), 19.0F, cid, CompanionMood::idle, false, 0.0F, false);
      ctx.dl.set_opacity(prev_op);
      if (hov) {
        const auto& prof = companion_profile(cid);
        ctx.set_tooltip(hit, std::format("{} ({})", prof.name, picked ? "included" : "click to add"));
      }
      ctx.add_hit(
          hit,
          [&state, ci]() {
            const std::size_t count = static_cast<std::size_t>(std::ranges::count(state.new_channel_members, true));
            if (state.new_channel_members[ci] && count <= 1U) {
              return;
            }
            state.new_channel_members[ci] = !state.new_channel_members[ci];
          },
          CursorKind::pointer);
    }

    const float act_y = form.y + 98.0F;
    const float btn_w = std::max(40.0F, (form.w - 22.0F) * 0.5F);
    draw_button(ctx, Rect{form.x + 8.0F, act_y, btn_w, 26.0F}, "Cancel", ButtonVariant::ghost, [&state, on_focus = cbs.on_set_focus]() {
      state.creating_channel = false;
      state.new_channel_editor.clear();
      if (on_focus) {
        on_focus(kChatComposerFocusId);
      }
    });
    const bool can_create = !trim_copy(state.new_channel_editor.text()).empty();
    draw_button(
        ctx,
        Rect{form.x + 14.0F + btn_w, act_y, btn_w, 26.0F},
        "Create",
        ButtonVariant::primary,
        cbs.on_submit_new_channel,
        std::nullopt,
        can_create);
    top_y += form.h + 12.0F;
  }

  // Partition conversations by attention priority: Needs you -> Pinned -> Recent.
  // Dormant companion DMs stay accessible in one click via the companion strip above instead of
  // permanently occupying 6 sidebar rows.
  const std::string filter_q = state.search_open ? trim_copy(state.search_editor.text()) : std::string{};
  auto conv_needs_you = [&snap](const ConversationSummary& conv) -> bool {
    if (snap.pending_approval.has_value()) {
      if (!snap.pending_approval->conversation_id.empty() && snap.pending_approval->conversation_id == conv.id) {
        return true;
      }
      if (conv.kind == ConversationKind::employee_dm && conv.avatar_companion == snap.pending_approval->requester) {
        return true;
      }
    }
    if (conv.kind == ConversationKind::employee_dm && conv.avatar_companion.has_value() &&
        status_for_companion(snap, *conv.avatar_companion) == AgentOnlineStatus::waiting) {
      return true;
    }
    return false;
  };

  std::vector<const ConversationSummary*> needs_you;
  std::vector<const ConversationSummary*> pinned;
  std::vector<const ConversationSummary*> recent;
  needs_you.reserve(snap.conversations.size());
  pinned.reserve(snap.conversations.size());
  recent.reserve(snap.conversations.size());

  for (const auto& conv : snap.conversations) {
    if (!filter_q.empty() && !icontains(conv.title, filter_q) && !icontains(conv.subtitle, filter_q) &&
        !icontains(conv.preview_text, filter_q)) {
      continue;
    }
    if (conv_needs_you(conv)) {
      needs_you.push_back(&conv);
      continue;
    }
    if (conv.kind == ConversationKind::employee_dm) {
      const bool active_or_unread =
          (conv.id == snap.active_conversation_id) || conv.unread_count > 0U || !filter_q.empty();
      if (active_or_unread) {
        recent.push_back(&conv);
      }
      continue;
    }
    if (conv.pinned) {
      pinned.push_back(&conv);
    } else {
      recent.push_back(&conv);
    }
  }
  sort_pinned_first(pinned);

  const Rect list_vp{area.x, top_y, area.w, std::max(0.0F, area.y + area.h - top_y - kShellGap)};
  if (list_vp.h <= 12.0F) {
    return;
  }

  state.scroll.step(ctx.dt_sec);
  ctx.push_clip(list_vp);

  float y = list_vp.y + 4.0F - state.scroll.scroll_y;
  const float start_y = y;

  constexpr float kRowH = 52.0F;
  constexpr float kRowGap = 2.0F;
  constexpr float kSectionH = 26.0F;
  constexpr float kTitleTimeGap = 6.0F;
  const Color selected_bg = lerp_color(sidebar_bg, th.dark ? th.panel : th.surface, th.dark ? 0.92F : 0.85F);

  auto draw_conv_row = [&ctx, &intents, &snap, &th, &state, &cbs, &list_vp, &conv_needs_you, sidebar_bg, selected_bg](
                           const ConversationSummary& conv,
                           float ry) {
    if (ry + kRowH < list_vp.y - 8.0F || ry > list_vp.y + list_vp.h + 8.0F) {
      return;
    }

    const Rect row{list_vp.x + 6.0F, ry, std::max(40.0F, list_vp.w - 14.0F), kRowH};
    const bool is_selected = (conv.id == snap.active_conversation_id);
    const bool is_renaming = (state.renaming_conv_id == conv.id);
    const bool show_row_actions = (conv.kind != ConversationKind::employee_dm) && !is_renaming;
    const bool hovered = ctx.is_hovered(row);
    const std::uint64_t row_id = widget_id("sidebar.conv", widget_id(conv.id));
    const float hover_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 18.0F);
    const float action_t =
        ctx.smooth(widget_id("sidebar.conv.act", row_id), (show_row_actions && hovered) ? 1.0F : 0.0F, 20.0F);
    const float select_t = ctx.smooth(widget_id("sidebar.conv.sel", row_id), is_selected ? 1.0F : 0.0F, 20.0F);
    const Color hover_bg = lerp_color(sidebar_bg, th.sidebar_hover, hover_t);
    const Color row_bg = lerp_color(hover_bg, selected_bg, select_t);

    if (select_t > 0.005F || hover_t > 0.005F) {
      ctx.dl.rect(row, 9.0F, row_bg);
    }

    const float av_cx = row.x + 20.0F;
    const float av_cy = row.center_y();
    const bool conv_streaming =
        is_selected && (snap.busy || std::ranges::any_of(snap.messages, [](const ChatMessage& m) { return m.streaming; }));
    if (conv_streaming) {
      ctx.request_frame(FrameDemand::ambient);
    }
    if (conv.kind == ConversationKind::employee_dm && conv.avatar_companion.has_value()) {
      const CompanionId cid = *conv.avatar_companion;
      const AgentOnlineStatus st = conv_streaming ? AgentOnlineStatus::working : status_for_companion(snap, cid);
      const bool show_dot = (st == AgentOnlineStatus::working || st == AgentOnlineStatus::waiting);
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            28.0F,
                            cid,
                            mood_for_status(st),
                            cbs.animate_companions || conv_streaming,
                            state.pet_bounces[companion_slot(cid)],
                            show_dot,
                            st,
                            row_bg);
    } else if (conv.kind == ConversationKind::pinned && conv.avatar_companion.has_value()) {
      const CompanionId cid = *conv.avatar_companion;
      draw_avatar_companion(ctx,
                            av_cx,
                            av_cy,
                            28.0F,
                            cid,
                            conv_streaming ? CompanionMood::working : CompanionMood::idle,
                            cbs.animate_companions || conv_streaming,
                            0.0F,
                            conv_streaming,
                            AgentOnlineStatus::working,
                            row_bg);
    } else {
      draw_avatar_channel(ctx, av_cx, av_cy, 28.0F, is_selected);
      if (conv_streaming) {
        draw_channel_streaming_dot(ctx, av_cx, av_cy, 28.0F, row_bg);
      }
    }

    const float tx = row.x + 41.0F;
    const float right_edge = row.x + row.w - 8.0F;
    const float avail_w = std::max(24.0F, right_edge - tx);

    // Register base row click before overlaying hover action buttons so buttons take priority.
    if (!is_renaming) {
      ctx.add_hit(
          row,
          [&intents,
           &state,
           after = cbs.on_after_select,
           cid = conv.id,
           avatar = conv.avatar_companion,
           kind = conv.kind]() {
            state.renaming_conv_id.clear();
            intents.push(SelectConversationIntent{.conversation_id = cid, .mark_read = true});
            if (kind == ConversationKind::employee_dm && avatar.has_value()) {
              state.pet_bounces[companion_slot(*avatar)] = 0.75F;
            }
            if (after) {
              after();
            }
          },
          CursorKind::pointer);
    }

    const std::string_view display_title = compact_sidebar_title(conv);
    if (is_renaming) {
      const Rect edit_r{tx - 2.0F, row.y + 4.0F, std::max(40.0F, avail_w - 22.0F), 24.0F};
      draw_text_box(
          ctx,
          edit_r,
          state.rename_editor,
          kSidebarRenameFocusId,
          "Chat title…",
          ctx.active_focus_id == kSidebarRenameFocusId,
          [on_focus = cbs.on_set_focus]() {
            if (on_focus) {
              on_focus(kSidebarRenameFocusId);
            }
          },
          type::ui,
          false);
      draw_icon_button(
          ctx,
          Rect{right_edge - 20.0F, row.y + 6.0F, 20.0F, 20.0F},
          IconKind::check,
          [&intents, &state, commit = cbs.on_commit_rename]() {
            if (commit) {
              commit();
            } else {
              intents.push(RenameConversationIntent{
                  .conversation_id = state.renaming_conv_id,
                  .title = trim_copy(state.rename_editor.text()),
              });
              state.renaming_conv_id.clear();
            }
          },
          "Save title",
          false,
          11.5F,
          6.0F,
          widget_id("sidebar.rename.save", row_id));
    } else {
      const FontStyle title_style = is_selected ? FontStyle::semibold : FontStyle::medium;
      const FontMetrics title_fm = ctx.atlas.metrics(type::ui, title_style);
      const float line1_baseline = row.y + 7.0F + title_fm.baseline_offset_for_center(18.0F);

      float right_reserve = 0.0F;
      const bool row_waiting = conv_needs_you(conv);
      if (action_t < 0.98F) {
        const float prev_op = ctx.dl.opacity();
        ctx.dl.set_opacity(prev_op * (1.0F - action_t));
        float rx = right_edge;
        if (row_waiting) {
          ctx.dl.circle(rx - 4.0F, row.y + 16.0F, 3.4F, th.amber);
          rx -= 12.0F;
          right_reserve += 12.0F;
        }
        if (!conv.time_label.empty()) {
          const float time_w = ctx.atlas.measure_text(conv.time_label, type::meta, FontStyle::regular);
          if (time_w + 34.0F < avail_w - right_reserve) {
            ctx.atlas.draw_text_baseline(ctx.dl,
                                         rx - time_w,
                                         line1_baseline,
                                         conv.time_label,
                                         type::meta,
                                         th.muted,
                                         FontStyle::regular);
            right_reserve += time_w + kTitleTimeGap;
          }
        }
        ctx.dl.set_opacity(prev_op);
      }

      if (action_t > 0.02F) {
        const float prev_op = ctx.dl.opacity();
        ctx.dl.set_opacity(prev_op * action_t);
        constexpr float kActBtn = 20.0F;
        constexpr float kActGap = 2.0F;
        const bool can_delete = !snap.busy;
        const float acts_w = can_delete ? (kActBtn * 3.0F + kActGap * 2.0F) : (kActBtn * 2.0F + kActGap);
        right_reserve = std::max(right_reserve, acts_w + 4.0F);
        float ax = right_edge - acts_w;
        const float ay = row.y + 6.0F;

        if (action_t > 0.35F) {
          draw_icon_button(
              ctx,
              Rect{ax, ay, kActBtn, kActBtn},
              IconKind::pin,
              [&intents, cid = conv.id]() { intents.push(TogglePinConversationIntent{.conversation_id = cid}); },
              conv.pinned ? "Unpin" : "Pin to top",
              conv.pinned,
              11.0F,
              6.0F,
              widget_id("sidebar.act.pin", row_id));
          ax += kActBtn + kActGap;

          draw_icon_button(
              ctx,
              Rect{ax, ay, kActBtn, kActBtn},
              IconKind::edit,
              [&state, cid = conv.id, title = conv.title, on_focus = cbs.on_set_focus]() {
                state.renaming_conv_id = cid;
                state.rename_editor.set_text(title);
                if (on_focus) {
                  on_focus(kSidebarRenameFocusId);
                }
              },
              "Rename",
              false,
              11.0F,
              6.0F,
              widget_id("sidebar.act.rename", row_id));
          ax += kActBtn + kActGap;

          if (can_delete) {
            draw_icon_button(
                ctx,
                Rect{ax, ay, kActBtn, kActBtn},
                IconKind::trash,
                [&intents, cid = conv.id, title = conv.title]() {
                  intents.push(DeleteConversationIntent{.conversation_id = cid, .title = title});
                },
                "Delete",
                false,
                11.0F,
                6.0F,
                widget_id("sidebar.act.del", row_id));
          }
        }
        ctx.dl.set_opacity(prev_op);
      }

      const float title_max_w = std::max(20.0F, avail_w - right_reserve);
      ctx.atlas.draw_text_baseline(ctx.dl,
                                   tx,
                                   line1_baseline,
                                   display_title,
                                   type::ui,
                                   is_selected ? th.text : lerp_color(th.text, th.subtext, 0.12F),
                                   title_style,
                                   title_max_w,
                                   true);
    }

    float unread_w = 0.0F;
    if (conv.unread_count > 0U) {
      unread_w = draw_unread_pill(ctx, right_edge, row.y + 36.0F, static_cast<int>(conv.unread_count));
    }
    const float preview_max_w = std::max(20.0F, avail_w - (unread_w > 0.0F ? unread_w + 10.0F : 0.0F));
    if (conv_streaming) {
      for (int di = 0; di < 3; ++di) {
        const float wave = 0.5F + 0.5F * std::sin(ctx.time_sec * 5.2F - static_cast<float>(di) * 0.9F);
        ctx.dl.circle(tx + 3.0F + static_cast<float>(di) * 6.0F,
                      row.y + 36.0F - wave * 1.4F,
                      1.8F,
                      th.accent.with_alpha(0.45F + 0.55F * wave));
      }
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx + 22.0F,
                                     row.y + 27.0F,
                                     18.0F,
                                     "responding…",
                                     type::label,
                                     th.accent,
                                     FontStyle::medium,
                                     std::max(20.0F, preview_max_w - 22.0F),
                                     true);
    } else {
      const std::string_view preview = compact_sidebar_preview(conv, display_title);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     tx,
                                     row.y + 27.0F,
                                     18.0F,
                                     preview,
                                     type::label,
                                     th.muted,
                                     FontStyle::regular,
                                     preview_max_w,
                                     true);
    }
  };

  if (needs_you.empty() && pinned.empty() && recent.empty() && !filter_q.empty()) {
    draw_empty_state(ctx,
                     Rect{list_vp.x, y, list_vp.w, std::min(160.0F, list_vp.h)},
                     IconKind::search,
                     "No matching chats",
                     "Try another keyword");
    y += 140.0F;
  } else {
    bool drew_section = false;
    if (!needs_you.empty()) {
      const Rect sec_hdr{list_vp.x + 12.0F, y, std::max(40.0F, list_vp.w - 24.0F), kSectionH};
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     sec_hdr.x,
                                     sec_hdr.y,
                                     sec_hdr.h,
                                     "Needs you",
                                     type::label,
                                     th.amber,
                                     FontStyle::semibold);
      const std::string cnt = std::to_string(needs_you.size());
      const float cw = ctx.atlas.measure_text(cnt, type::meta, FontStyle::semibold);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     sec_hdr.x + sec_hdr.w - cw,
                                     sec_hdr.y,
                                     sec_hdr.h,
                                     cnt,
                                     type::meta,
                                     th.amber,
                                     FontStyle::semibold);
      y += kSectionH + 2.0F;
      for (const ConversationSummary* cp : needs_you) {
        draw_conv_row(*cp, y);
        y += kRowH + kRowGap;
      }
      drew_section = true;
    }

    if (!pinned.empty()) {
      if (drew_section) {
        y += 10.0F;
      }
      const Rect sec_hdr{list_vp.x + 12.0F, y, std::max(40.0F, list_vp.w - 24.0F), kSectionH};
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     sec_hdr.x,
                                     sec_hdr.y,
                                     sec_hdr.h,
                                     "Pinned",
                                     type::label,
                                     th.muted,
                                     FontStyle::semibold);
      y += kSectionH + 2.0F;
      for (const ConversationSummary* cp : pinned) {
        draw_conv_row(*cp, y);
        y += kRowH + kRowGap;
      }
      drew_section = true;
    }

    if (filter_q.empty() || !recent.empty()) {
      if (drew_section) {
        y += 10.0F;
      }
      const Rect sec_hdr{list_vp.x + 10.0F, y, std::max(40.0F, list_vp.w - 46.0F), kSectionH};
      draw_section_header(ctx, sec_hdr, "Conversations", true, state.channels_expanded, [&state]() {
        state.channels_expanded = !state.channels_expanded;
      });
      draw_icon_button(
          ctx,
          Rect{list_vp.x + list_vp.w - 30.0F, y + 2.0F, 22.0F, 22.0F},
          IconKind::plus,
          [&state, on_focus = cbs.on_set_focus]() {
            state.creating_channel = !state.creating_channel;
            if (state.creating_channel) {
              state.search_open = false;
              state.renaming_conv_id.clear();
              state.new_channel_editor.clear();
              state.channels_expanded = true;
              if (on_focus) {
                on_focus(kSidebarNewChannelFocusId);
              }
            } else if (on_focus) {
              on_focus(kChatComposerFocusId);
            }
          },
          "New channel",
          state.creating_channel,
          12.0F,
          6.0F,
          widget_id("sidebar.channels.add"));
      y += kSectionH + 2.0F;
      if (state.channels_expanded || !filter_q.empty()) {
        if (recent.empty()) {
          ctx.atlas.draw_text_centered_y(ctx.dl,
                                         list_vp.x + 16.0F,
                                         y,
                                         28.0F,
                                         "No other conversations yet",
                                         type::label,
                                         th.muted.with_alpha(0.75F),
                                         FontStyle::regular);
          y += 28.0F;
        } else {
          for (const ConversationSummary* cp : recent) {
            draw_conv_row(*cp, y);
            y += kRowH + kRowGap;
          }
        }
      }
    }
  }

  draw_scroll_fade(ctx.dl, list_vp, sidebar_bg, state.scroll.scroll_y);
  ctx.pop_clip();

  state.scroll.set_bounds(y - start_y + 14.0F, list_vp.h);
  ctx.register_scroll_region(list_vp, &state.scroll);
  draw_scrollbar(ctx, list_vp, state.scroll, kSidebarScrollId);
}

}  // namespace orangutan::vkui
