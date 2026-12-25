#include "view/sidebar.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"
#include "view/window_chrome.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kChatComposerFocusId = widget_id("chat.composer");
constexpr std::uint64_t kSidebarScrollId = widget_id("shell.sidebar.scroll");
constexpr std::uint64_t kWindowFocusId = widget_id("win.focus");
constexpr std::uint64_t kAccountMenuOpenId = widget_id("shell.account_menu.open");

class ScopedSuppressOverlayInput {
public:
  explicit ScopedSuppressOverlayInput(UiCtx& ctx) noexcept
      : ctx_{ctx}, saved_hits_{ctx.hits.size()}, saved_context_menus_{ctx.context_menus.size()},
        saved_scroll_regions_{ctx.scroll_regions.size()}, saved_input_blocked_{ctx.input_blocked},
        saved_wheel_consumed_{ctx.wheel_consumed}, saved_cursor_{ctx.desired_cursor},
        saved_tooltip_{std::move(ctx.pending_tooltip)}, saved_ime_rect_{ctx.active_ime_rect} {
    ctx_.input_blocked = true;
  }

  ScopedSuppressOverlayInput(const ScopedSuppressOverlayInput&) = delete;
  ScopedSuppressOverlayInput& operator=(const ScopedSuppressOverlayInput&) = delete;

  ~ScopedSuppressOverlayInput() noexcept {
    if (ctx_.hits.size() > saved_hits_) {
      ctx_.hits.resize(saved_hits_);
    }
    if (ctx_.context_menus.size() > saved_context_menus_) {
      ctx_.context_menus.resize(saved_context_menus_);
    }
    if (ctx_.scroll_regions.size() > saved_scroll_regions_) {
      ctx_.scroll_regions.resize(saved_scroll_regions_);
    }
    ctx_.input_blocked = saved_input_blocked_;
    ctx_.wheel_consumed = saved_wheel_consumed_;
    ctx_.desired_cursor = saved_cursor_;
    ctx_.pending_tooltip = std::move(saved_tooltip_);
    ctx_.active_ime_rect = saved_ime_rect_;
  }

private:
  UiCtx& ctx_;
  std::size_t saved_hits_;
  std::size_t saved_context_menus_;
  std::size_t saved_scroll_regions_;
  bool saved_input_blocked_;
  bool saved_wheel_consumed_;
  CursorKind saved_cursor_;
  std::optional<TooltipRequest> saved_tooltip_;
  std::optional<Rect> saved_ime_rect_;
};

void restore_view_focus(const std::function<void(std::uint64_t)>& on_focus, NavView active_view) {
  if (on_focus) {
    on_focus(active_view == NavView::chat ? kChatComposerFocusId : 0ULL);
  }
}

[[nodiscard]] std::int64_t sidebar_now_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

struct NavRowSpec {
  NavView view;
  IconKind icon;
  std::string_view label;
};

constexpr std::array<NavRowSpec, 4> kPrimaryNavRows{{
    {.view = NavView::tasks, .icon = IconKind::rail_tasks, .label = "Tasks"},
    {.view = NavView::agents, .icon = IconKind::rail_agents, .label = "Agents"},
    {.view = NavView::usage, .icon = IconKind::rail_usage, .label = "Usage"},
    {.view = NavView::files, .icon = IconKind::rail_files, .label = "Library"},
}};

[[nodiscard]] bool is_nav_active(NavView current, NavView item) noexcept {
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

void sort_pinned_first(std::vector<const ConversationSummary*>& items) {
  std::ranges::stable_partition(items, [](const ConversationSummary* c) { return c->pinned; });
}

/// Draw a subtle elevated neutral selection card on light chrome, or crisp tonal surface on dark chrome.
void draw_sidebar_selected_card(UiCtx& ctx, Rect rect, float radius, float strength) {
  if (strength <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  if (!th.dark) {
    ctx.dl.shadow(rect, radius, 4.0F, 1.0F, th.shadow.with_alpha(0.055F * strength));
    ctx.dl.rect(rect, radius, th.surface.with_alpha(strength), th.line_soft.with_alpha(strength), 1.0F);
  } else {
    ctx.dl.rect(rect, radius, th.selected.with_alpha(strength), th.line.with_alpha(0.65F * strength), 1.0F);
  }
}

/// Draw up to 3 cleanly spaced companion mini-avatars right-aligned at `right_x` for multi-member rooms only.
float draw_companion_cluster(UiCtx& ctx,
                             const AgentSnapshot& snap,
                             const ConversationSummary& conv,
                             float right_x,
                             float cy,
                             bool animate) {
  if (conv.members.size() <= 1U) {
    return 0.0F;
  }
  const std::size_t count = std::min<std::size_t>(3U, conv.members.size());
  constexpr float kAvSize = 15.0F;
  constexpr float kStep = 17.5F;
  const float cluster_w = kAvSize + static_cast<float>(count - 1U) * kStep;
  const float first_cx = right_x - cluster_w + kAvSize * 0.5F;

  for (std::size_t i = 0U; i < count; ++i) {
    const float cx = first_cx + static_cast<float>(i) * kStep;
    const CompanionId cid = conv.members[i];
    const MascotAppearance app =
        (cid == snap.lead_companion) ? lead_appearance(snap) : MascotAppearance::from_legacy(cid);
    draw_mascot(ctx.dl, app, cx, cy, kAvSize * 0.5F, CompanionMood::idle, ctx.time_sec, animate, 0.0F, 0.0F);
  }
  return cluster_w;
}

}  // namespace

TextEditor* active_editor(SidebarState& state, std::uint64_t focus_id) noexcept {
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

void render_sidebar(UiCtx& ctx,
                    IntentQueue& intents,
                    const AgentSnapshot& snap,
                    Rect area,
                    SidebarState& state,
                    const SidebarCallbacks& cbs) {
  if (area.w <= 64.0F || area.h <= 120.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  const Color sb_bg = th.bg;
  ctx.dl.rect(area, 0.0F, sb_bg);

  const float focus_t = ctx.smooth(kWindowFocusId, cbs.window_focused ? 1.0F : 0.0F, 16.0F);

  // -------------------------------------------------------------------------
  // 1. Unified Brand Header (aligned pixel-for-pixel with Main Sheet Header)
  // -------------------------------------------------------------------------
  const Rect header{area.x, area.y + kShellGap, area.w, kHeaderBarHeight};
  constexpr float kBrandSize = 22.0F;
  const Rect brand_r{header.x + 14.0F, header.y + std::round((header.h - kBrandSize) * 0.5F), kBrandSize, kBrandSize};
  draw_brand_mark(ctx, brand_r, focus_t);

  constexpr float kHdrBtn = 28.0F;
  const float hdr_btn_y = header.y + std::round((header.h - kHdrBtn) * 0.5F);
  const Rect collapse_btn{header.x + header.w - 10.0F - kHdrBtn, hdr_btn_y, kHdrBtn, kHdrBtn};
  const Rect palette_btn{collapse_btn.x - 2.0F - kHdrBtn, hdr_btn_y, kHdrBtn, kHdrBtn};

  const float wm_x = brand_r.right() + 9.0F;
  const float wm_max_w = std::max(24.0F, palette_btn.x - 8.0F - wm_x);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       wm_x,
                       header.y,
                       header.h,
                       "Orangutan",
                       type::body,
                       lerp_color(th.muted, th.text, 0.40F + 0.60F * focus_t),
                       FontStyle::semibold,
                       wm_max_w,
                       true);

  draw_icon_button(ctx,
                   palette_btn,
                   IconKind::search,
                   cbs.on_open_palette,
                   "Search or jump (Ctrl+K)",
                   false,
                   14.5F,
                   7.0F,
                   widget_id("sidebar.hdr.palette"));

  draw_icon_button(ctx,
                   collapse_btn,
                   IconKind::sidebar_left,
                   cbs.on_toggle_sidebar,
                   "Hide sidebar (Ctrl+B)",
                   false,
                   14.5F,
                   7.0F,
                   widget_id("sidebar.hdr.collapse"));

  float top_y = header.bottom() + 4.0F;

  // -------------------------------------------------------------------------
  // 2. Lead Personal Agent Card (Customizable name + combinatorial mascot)
  // -------------------------------------------------------------------------
  const CompanionId lead_id = snap.lead_companion;
  const MascotAppearance lead_app = lead_appearance(snap);
  const std::string lead_name = lead_display_name(snap);
  const AgentOnlineStatus lead_st = status_for_companion(snap, lead_id);
  const ConversationSummary* lead_dm = nullptr;
  for (const auto& c : snap.conversations) {
    if (c.kind == ConversationKind::employee_dm && c.avatar_companion == lead_id) {
      lead_dm = &c;
      break;
    }
  }
  const bool lead_selected =
      (cbs.active_view == NavView::chat) && (lead_dm != nullptr) && (lead_dm->id == snap.active_conversation_id);
  const bool lead_busy = (lead_st == AgentOnlineStatus::working || lead_st == AgentOnlineStatus::waiting);

  {
    const Rect card{area.x + 10.0F, top_y, std::max(40.0F, area.w - 20.0F), 52.0F};
    const bool hov = ctx.is_hovered(card);
    const float hov_t = ctx.smooth(widget_id("sidebar.lead.hov"), (!lead_selected && hov) ? 1.0F : 0.0F, 20.0F);
    const float sel_t = ctx.smooth(widget_id("sidebar.lead.sel"), lead_selected ? 1.0F : 0.0F, 20.0F);
    const Color rest_bg = th.dark ? th.panel.with_alpha(0.72F) : th.surface.with_alpha(0.72F);
    const Color hov_bg = th.dark ? th.panel : th.surface;
    const Color card_bg = lerp_color(lerp_color(rest_bg, hov_bg, hov_t), th.dark ? th.selected : th.surface, sel_t);
    const Color card_border = lerp_color(th.line_soft, th.line, std::max(hov_t, sel_t));

    if (!th.dark && (sel_t > 0.01F || hov_t > 0.01F)) {
      ctx.dl.shadow(card, 10.0F, 4.0F, 1.0F, th.shadow.with_alpha(0.05F * std::max(sel_t, hov_t)));
    }
    ctx.dl.rect(card, 10.0F, card_bg, card_border, 1.0F);

    if (lead_busy && cbs.window_focused) {
      ctx.request_frame(FrameDemand::ambient);
    }
    draw_avatar_mascot(ctx,
                       card.x + 22.0F,
                       card.center_y(),
                       28.0F,
                       lead_app,
                       mood_for_status(lead_st),
                       cbs.animate_companions || (lead_busy && cbs.window_focused),
                       state.pet_bounces[companion_slot(lead_app.shape)],
                       lead_busy,
                       lead_st,
                       card_bg);

    const std::string_view st_label = (lead_st == AgentOnlineStatus::working)
                                          ? "Working"
                                          : ((lead_st == AgentOnlineStatus::waiting) ? "Waiting" : "Ready");
    const Color st_col = (lead_st == AgentOnlineStatus::working)
                             ? th.blue
                             : ((lead_st == AgentOnlineStatus::waiting) ? th.amber : th.muted);
    const float st_w = ctx.atlas.measure_text(st_label, type::meta, FontStyle::medium);
    const float tx = card.x + 42.0F;
    const float right_x = card.right() - 10.0F;
    const FontMetrics name_fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
    const float l1_base = card.y + 8.0F + name_fm.baseline_offset_for_center(17.0F);

    draw_text_baseline(ctx.dl, ctx.atlas, right_x - st_w, l1_base, st_label, type::meta, st_col, FontStyle::medium);
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
                       tx,
                       l1_base,
                       lead_name,
                       type::ui,
                       th.text,
                       FontStyle::semibold,
                       std::max(24.0F, right_x - st_w - 8.0F - tx),
                       true);

    std::string lead_sub_owned{};
    if (snap.active_team_run.has_value() && snap.active_team_run->phase != "done" &&
        !snap.active_team_run->members.empty()) {
      const std::size_t n_spec = snap.active_team_run->members.size();
      lead_sub_owned =
          n_spec == 1U ? std::string{"Coordinating 1 specialist"} : std::format("Coordinating {} specialists", n_spec);
    } else if (lead_dm != nullptr && !lead_dm->preview_text.empty()) {
      lead_sub_owned = std::string{compact_sidebar_preview(*lead_dm, lead_name)};
    } else {
      lead_sub_owned = "Personal Agent";
    }
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         tx,
                         card.y + 27.0F,
                         17.0F,
                         lead_sub_owned,
                         type::meta,
                         th.muted,
                         FontStyle::regular,
                         std::max(24.0F, right_x - tx),
                         true);

    ctx.add_hit(
        card,
        [&intents, &state, lead_id, lead_shape = lead_app.shape, after = cbs.on_after_select]() {
          state.renaming_conv_id.clear();
          state.pet_bounces[companion_slot(lead_shape)] = 0.85F;
          intents.push(SelectAgentDmIntent{.companion = lead_id, .open_chat = true});
          if (after) {
            after();
          }
        },
        CursorKind::pointer);
    top_y = card.bottom() + 10.0F;
  }

  // -------------------------------------------------------------------------
  // 3. Labeled Primary Navigation Rows (Tasks, Agents, Usage, Library)
  // -------------------------------------------------------------------------
  std::uint32_t attention_count = !snap.pending_approvals.empty()
                                      ? static_cast<std::uint32_t>(snap.pending_approvals.size())
                                      : (snap.pending_approval.has_value() ? 1U : 0U);
  for (const auto& t : snap.coding_threads) {
    if (t.status == CodingThreadStatus::waiting_on_you) {
      ++attention_count;
    }
  }

  constexpr float kNavRowH = 32.0F;
  constexpr float kNavGap = 2.0F;
  for (std::size_t i = 0U; i < kPrimaryNavRows.size(); ++i) {
    const NavRowSpec& spec = kPrimaryNavRows[i];
    const Rect row{area.x + 10.0F, top_y, std::max(40.0F, area.w - 20.0F), kNavRowH};
    const bool active = !cbs.settings_open && is_nav_active(cbs.active_view, spec.view);
    const bool hov = ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("sidebar.nav.hov", i), (!active && hov) ? 1.0F : 0.0F, 20.0F);
    const float act_t = ctx.smooth(widget_id("sidebar.nav.act", i), active ? 1.0F : 0.0F, 20.0F);

    if (hov_t > 0.005F) {
      ctx.dl.rect(row, 8.0F, th.sidebar_hover.with_alpha(hov_t));
    }
    draw_sidebar_selected_card(ctx, row, 8.0F, act_t);

    const Color fg = lerp_color(th.subtext, th.text, std::max(act_t, hov_t));
    ctx.dl.icon(spec.icon, row.x + 16.0F, row.center_y(), 15.0F, fg);

    float right_reserve = 10.0F;
    if (spec.view == NavView::tasks && attention_count > 0U) {
      const std::string cnt = attention_count > 99U ? std::string{"99+"} : std::to_string(attention_count);
      const float tw = ctx.atlas.measure_text(cnt, 10.5F, FontStyle::semibold);
      const float bw = std::max(18.0F, std::ceil(tw + 10.0F));
      const Rect badge{row.right() - 8.0F - bw, row.center_y() - 9.0F, bw, 18.0F};
      ctx.dl.pill(badge, th.amber_soft);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           badge.x + (badge.w - tw) * 0.5F,
                           badge.y,
                           badge.h,
                           cnt,
                           10.5F,
                           th.amber,
                           FontStyle::semibold);
      right_reserve = bw + 14.0F;
    } else if (spec.view == NavView::agents && !snap.recent_team_members.empty()) {
      const std::string cnt = std::to_string(1U + snap.recent_team_members.size());
      const float tw = ctx.atlas.measure_text(cnt, type::meta, FontStyle::regular);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           row.right() - 10.0F - tw,
                           row.y,
                           row.h,
                           cnt,
                           type::meta,
                           th.muted,
                           FontStyle::regular);
      right_reserve = tw + 16.0F;
    }

    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         row.x + 34.0F,
                         row.y,
                         row.h,
                         spec.label,
                         type::ui,
                         fg,
                         active ? FontStyle::semibold : FontStyle::medium,
                         std::max(24.0F, row.w - 34.0F - right_reserve),
                         true);

    ctx.add_hit(
        row,
        [cb = cbs.on_select_view, next = spec.view, after = cbs.on_after_select]() {
          if (cb) {
            cb(next);
          }
          if (after) {
            after();
          }
        },
        CursorKind::pointer);
    top_y += kNavRowH + kNavGap;
  }

  // Reserve pinned bottom footer before computing scrollable conversations viewport.
  constexpr float kFooterH = 44.0F;
  const Rect footer{area.x, area.y + area.h - kShellGap - kFooterH, area.w, kFooterH};

  top_y += 10.0F;

  // -------------------------------------------------------------------------
  // 4. Conversations Section Header + Inline Search / New Channel Controls
  // -------------------------------------------------------------------------
  {
    constexpr float kSecH = 26.0F;
    constexpr float kActBtn = 22.0F;
    const Rect add_ch_btn{area.x + area.w - 10.0F - kActBtn, top_y + 2.0F, kActBtn, kActBtn};
    const Rect new_chat_btn{add_ch_btn.x - 2.0F - kActBtn, top_y + 2.0F, kActBtn, kActBtn};
    const Rect filter_btn{new_chat_btn.x - 2.0F - kActBtn, top_y + 2.0F, kActBtn, kActBtn};

    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         area.x + 14.0F,
                         top_y,
                         kSecH,
                         "Conversations",
                         type::meta,
                         th.muted,
                         FontStyle::semibold,
                         std::max(32.0F, filter_btn.x - (area.x + 18.0F)),
                         true);

    draw_icon_button(
        ctx,
        filter_btn,
        IconKind::filter,
        [&state, on_focus = cbs.on_set_focus, active_view = cbs.active_view]() {
          state.search_open = !state.search_open;
          if (state.search_open) {
            state.creating_channel = false;
            state.renaming_conv_id.clear();
            if (on_focus) {
              on_focus(kSidebarSearchFocusId);
            }
          } else {
            state.search_editor.clear();
            restore_view_focus(on_focus, active_view);
          }
        },
        "Filter conversations",
        state.search_open,
        12.0F,
        6.0F,
        widget_id("sidebar.conv.filter"));

    draw_icon_button(
        ctx,
        new_chat_btn,
        IconKind::new_chat,
        [&intents, &state, on_new = cbs.on_new_chat, on_after = cbs.on_after_select]() {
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
        12.5F,
        6.0F,
        widget_id("sidebar.conv.new"));

    draw_icon_button(
        ctx,
        add_ch_btn,
        IconKind::plus,
        [&state, on_focus = cbs.on_set_focus, active_view = cbs.active_view]() {
          state.creating_channel = !state.creating_channel;
          if (state.creating_channel) {
            state.search_open = false;
            state.renaming_conv_id.clear();
            state.new_channel_editor.clear();
            if (on_focus) {
              on_focus(kSidebarNewChannelFocusId);
            }
          } else {
            restore_view_focus(on_focus, active_view);
          }
        },
        "New channel",
        state.creating_channel,
        12.0F,
        6.0F,
        widget_id("sidebar.conv.add_channel"));

    top_y += kSecH + 2.0F;
  }

  if (state.search_open && top_y + 36.0F < footer.y) {
    const Rect search_rect{area.x + 10.0F, top_y + 2.0F, std::max(40.0F, area.w - 20.0F), 30.0F};
    draw_search_input(ctx,
                      search_rect,
                      state.search_editor,
                      kSidebarSearchFocusId,
                      "Filter chats…",
                      ctx.active_focus_id == kSidebarSearchFocusId,
                      [on_focus = cbs.on_set_focus]() {
                        if (on_focus) {
                          on_focus(kSidebarSearchFocusId);
                        }
                      });
    top_y += 38.0F;
  }

  if (state.creating_channel && top_y + 102.0F < footer.y) {
    const Rect form{area.x + 10.0F, top_y + 4.0F, std::max(40.0F, area.w - 20.0F), 96.0F};
    ctx.dl.rect(form, 10.0F, th.dark ? th.panel : th.surface, th.line_soft, 1.0F);
    draw_text(ctx.dl,
              ctx.atlas,
              form.x + 10.0F,
              form.y + 8.0F,
              "New channel",
              type::label,
              th.subtext,
              FontStyle::semibold);

    const Rect input_r{form.x + 8.0F, form.y + 26.0F, std::max(24.0F, form.w - 16.0F), 28.0F};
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

    const float act_y = form.y + 62.0F;
    const float btn_w = std::max(40.0F, (form.w - 22.0F) * 0.5F);
    draw_button(ctx,
                Rect{form.x + 8.0F, act_y, btn_w, 26.0F},
                "Cancel",
                ButtonVariant::ghost,
                [&state, on_focus = cbs.on_set_focus, active_view = cbs.active_view]() {
                  state.creating_channel = false;
                  state.new_channel_editor.clear();
                  restore_view_focus(on_focus, active_view);
                });
    const bool can_create = !trim_copy(state.new_channel_editor.text()).empty();
    draw_button(ctx,
                Rect{form.x + 14.0F + btn_w, act_y, btn_w, 26.0F},
                "Create",
                ButtonVariant::primary,
                cbs.on_submit_new_channel,
                std::nullopt,
                can_create);
    top_y += form.h + 10.0F;
  }

  // -------------------------------------------------------------------------
  // 5. Scrollable Conversations List (Needs you -> Pinned -> Recent)
  // -------------------------------------------------------------------------
  const std::int64_t now_ms = sidebar_now_epoch_ms();
  const std::string filter_q = state.search_open ? trim_copy(state.search_editor.text()) : std::string{};
  auto conv_needs_you = [&snap](const ConversationSummary& conv) -> bool {
    for (const auto& appr : snap.pending_approvals) {
      if (!appr.conversation_id.empty()) {
        if (appr.conversation_id == conv.id) {
          return true;
        }
      } else if (conv.id == snap.active_conversation_id) {
        return true;
      }
    }
    if (snap.pending_approvals.empty() && snap.pending_approval.has_value()) {
      if (!snap.pending_approval->conversation_id.empty()) {
        if (snap.pending_approval->conversation_id == conv.id) {
          return true;
        }
      } else if (conv.id == snap.active_conversation_id) {
        return true;
      }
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
      // Lead companion DM lives in the pinned Lead Card above unless unread/searched.
      if (conv.avatar_companion == lead_id && conv.unread_count == 0U && filter_q.empty()) {
        continue;
      }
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

  const Rect list_vp{area.x, top_y, area.w, std::max(0.0F, footer.y - 4.0F - top_y)};
  if (list_vp.h > 20.0F) {
    constexpr float kRowH = 50.0F;
    constexpr float kRowGap = 2.0F;
    constexpr float kSubSecH = 22.0F;

    float list_content_h = 0.0F;
    if (needs_you.empty() && pinned.empty() && recent.empty()) {
      list_content_h = !filter_q.empty() ? 140.0F : 30.0F;
    } else {
      bool has_group = false;
      if (!needs_you.empty()) {
        list_content_h += kSubSecH + 2.0F + static_cast<float>(needs_you.size()) * (kRowH + kRowGap);
        has_group = true;
      }
      if (!pinned.empty()) {
        if (has_group) {
          list_content_h += 8.0F;
        }
        list_content_h += kSubSecH + 2.0F + static_cast<float>(pinned.size()) * (kRowH + kRowGap);
        has_group = true;
      }
      if (!recent.empty()) {
        if (has_group) {
          list_content_h += 8.0F + kSubSecH + 2.0F;
        }
        list_content_h += static_cast<float>(recent.size()) * (kRowH + kRowGap);
      }
    }
    state.scroll.set_bounds(list_content_h + 10.0F, list_vp.h);
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(list_vp);

    float y = list_vp.y + 2.0F - state.scroll.scroll_y;

    auto draw_conv_row = [&ctx, &intents, &snap, &th, &state, &cbs, &list_vp, &conv_needs_you, now_ms](
                             const ConversationSummary& conv,
                             float ry) {
      if (ry + kRowH < list_vp.y - 8.0F || ry > list_vp.y + list_vp.h + 8.0F) {
        return;
      }

      const Rect row{list_vp.x + 10.0F, ry, std::max(40.0F, list_vp.w - 20.0F), kRowH};
      const bool is_selected = (cbs.active_view == NavView::chat) && (conv.id == snap.active_conversation_id);
      const bool is_renaming = (state.renaming_conv_id == conv.id);
      const bool show_row_actions = (conv.kind != ConversationKind::employee_dm) && !is_renaming;
      const bool can_delete = !snap.busy || (snap.active_turn_conversation_id != conv.id);
      const bool hovered = ctx.is_hovered(row);
      const std::uint64_t row_id = widget_id("sidebar.conv", widget_id(conv.id));
      const float hover_t = ctx.smooth(row_id, (!is_selected && hovered) ? 1.0F : 0.0F, 18.0F);
      const float action_t =
          ctx.smooth(widget_id("sidebar.conv.act", row_id), (show_row_actions && hovered) ? 1.0F : 0.0F, 20.0F);
      const float select_t = ctx.smooth(widget_id("sidebar.conv.sel", row_id), is_selected ? 1.0F : 0.0F, 20.0F);

      if (hover_t > 0.005F) {
        ctx.dl.rect(row, 9.0F, th.sidebar_hover.with_alpha(hover_t));
      }
      draw_sidebar_selected_card(ctx, row, 9.0F, select_t);

      const float tx = row.x + 10.0F;
      const float right_edge = row.x + row.w - 10.0F;
      const float avail_w = std::max(24.0F, right_edge - tx);

      if (!is_renaming) {
        ctx.add_hit(
            row,
            [&intents,
             &state,
             select_view = cbs.on_select_view,
             after = cbs.on_after_select,
             cid = conv.id,
             avatar = conv.avatar_companion,
             kind = conv.kind]() {
              state.renaming_conv_id.clear();
              intents.push(SelectConversationIntent{.conversation_id = cid, .mark_read = true});
              if (select_view) {
                select_view(NavView::chat);
              }
              if (kind == ConversationKind::employee_dm && avatar.has_value()) {
                state.pet_bounces[companion_slot(*avatar)] = 0.75F;
              }
              if (after) {
                after();
              }
            },
            CursorKind::pointer);
        if (show_row_actions) {
          ctx.add_context_menu(
              row,
              [&intents,
               &state,
               on_focus = cbs.on_set_focus,
               cid = conv.id,
               title = conv.title,
               pinned = conv.pinned,
               can_delete]() {
                std::vector<ContextMenuItem> menu;
                menu.push_back(ContextMenuItem{
                    .label = pinned ? "Unpin" : "Pin to top",
                    .icon = IconKind::pin,
                    .has_icon = true,
                    .on_select = [&intents,
                                  cid]() { intents.push(TogglePinConversationIntent{.conversation_id = cid}); },
                });
                menu.push_back(ContextMenuItem{
                    .label = "Rename",
                    .icon = IconKind::edit,
                    .has_icon = true,
                    .on_select =
                        [&state, cid, title, on_focus]() {
                          state.renaming_conv_id = cid;
                          state.rename_editor.set_text(title);
                          if (on_focus) {
                            on_focus(kSidebarRenameFocusId);
                          }
                        },
                });
                if (can_delete) {
                  menu.push_back(ContextMenuItem{
                      .label = "Delete",
                      .icon = IconKind::trash,
                      .has_icon = true,
                      .destructive = true,
                      .separator_before = true,
                      .on_select =
                          [&intents, cid, title]() {
                            intents.push(DeleteConversationIntent{.conversation_id = cid, .title = title});
                          },
                  });
                }
                return menu;
              });
        }
      }

      const std::string_view display_title = compact_sidebar_title(conv);
      const bool conv_streaming =
          !snap.active_turn_conversation_id.empty()
              ? (snap.busy && snap.active_turn_conversation_id == conv.id)
              : (conv.id == snap.active_conversation_id &&
                 (snap.busy || std::ranges::any_of(snap.messages, [](const ChatMessage& m) { return m.streaming; })));
      if (conv_streaming && cbs.window_focused) {
        ctx.request_frame(FrameDemand::ambient);
      }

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
        const float line1_baseline = row.y + 7.0F + title_fm.baseline_offset_for_center(17.0F);
        const float line1_cy = row.y + 15.5F;

        float right_reserve = 0.0F;
        if (action_t < 0.98F) {
          const float prev_op = ctx.dl.opacity();
          ctx.dl.set_opacity(prev_op * (1.0F - action_t));
          const float cluster_w = draw_companion_cluster(ctx, snap, conv, right_edge, line1_cy, cbs.animate_companions);
          if (cluster_w > 0.0F) {
            right_reserve += cluster_w + 8.0F;
          }
          ctx.dl.set_opacity(prev_op);
        }

        if (action_t > 0.02F) {
          const float prev_op = ctx.dl.opacity();
          ctx.dl.set_opacity(prev_op * action_t);
          constexpr float kActBtn = 20.0F;
          constexpr float kActGap = 2.0F;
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

        const float title_max_w = std::max(24.0F, avail_w - right_reserve);
        draw_text_baseline(ctx.dl,
                           ctx.atlas,
                           tx,
                           line1_baseline,
                           display_title,
                           type::ui,
                           is_selected ? th.text : lerp_color(th.text, th.subtext, 0.08F),
                           title_style,
                           title_max_w,
                           true);
      }

      // Line 2: subtle preview on left, unread pill / waiting dot / quiet timestamp on right.
      float line2_right_reserve = 0.0F;
      const bool row_waiting = conv_needs_you(conv);
      const float line2_cy = row.y + 34.5F;
      if (conv.unread_count > 0U) {
        line2_right_reserve = draw_unread_pill(ctx, right_edge, line2_cy, static_cast<int>(conv.unread_count)) + 8.0F;
      } else if (row_waiting) {
        ctx.dl.circle(right_edge - 4.0F, line2_cy, 3.5F, th.amber);
        line2_right_reserve = 14.0F;
      } else if (const std::string time_lbl = format_relative_time_ms(conv.updated_at_ms, now_ms, conv.time_label);
                 !time_lbl.empty()) {
        const float time_w = ctx.atlas.measure_text(time_lbl, 10.5F, FontStyle::regular);
        if (time_w + 48.0F < avail_w) {
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               right_edge - time_w,
                               row.y + 26.0F,
                               17.0F,
                               time_lbl,
                               10.5F,
                               th.muted,
                               FontStyle::regular);
          line2_right_reserve = time_w + 8.0F;
        }
      }

      const float preview_max_w = std::max(20.0F, avail_w - line2_right_reserve);
      if (conv_streaming) {
        for (int di = 0; di < 3; ++di) {
          const float wave = 0.5F + 0.5F * std::sin(ctx.time_sec * 5.2F - static_cast<float>(di) * 0.9F);
          ctx.dl.circle(tx + 3.0F + static_cast<float>(di) * 6.0F,
                        line2_cy - wave * 1.4F,
                        1.8F,
                        th.blue.with_alpha(0.45F + 0.55F * wave));
        }
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             tx + 22.0F,
                             row.y + 26.0F,
                             17.0F,
                             "responding…",
                             type::label,
                             th.blue,
                             FontStyle::medium,
                             std::max(20.0F, preview_max_w - 22.0F),
                             true);
      } else {
        const std::string_view preview = compact_sidebar_preview(conv, display_title);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             tx,
                             row.y + 26.0F,
                             17.0F,
                             preview,
                             type::meta,
                             th.muted,
                             FontStyle::regular,
                             preview_max_w,
                             true);
      }
    };

    if (needs_you.empty() && pinned.empty() && recent.empty()) {
      if (!filter_q.empty()) {
        draw_empty_state(ctx,
                         Rect{list_vp.x, y, list_vp.w, std::min(140.0F, list_vp.h)},
                         IconKind::search,
                         "No matching chats",
                         "Try another keyword");
        y += 140.0F;
      } else {
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             list_vp.x + 14.0F,
                             y + 4.0F,
                             26.0F,
                             "No conversations yet",
                             type::label,
                             th.muted,
                             FontStyle::regular);
        y += 30.0F;
      }
    } else {
      bool drew_group = false;
      if (!needs_you.empty()) {
        if (y + kSubSecH >= list_vp.y - 4.0F && y <= list_vp.bottom() + 4.0F) {
          const Rect sec{list_vp.x + 14.0F, y, std::max(40.0F, list_vp.w - 28.0F), kSubSecH};
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               sec.x,
                               sec.y,
                               sec.h,
                               "Needs you",
                               type::meta,
                               th.amber,
                               FontStyle::semibold);
          const std::string cnt = std::to_string(needs_you.size());
          const float cw = ctx.atlas.measure_text(cnt, type::meta, FontStyle::semibold);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               sec.right() - cw,
                               sec.y,
                               sec.h,
                               cnt,
                               type::meta,
                               th.amber,
                               FontStyle::semibold);
        }
        y += kSubSecH + 2.0F;
        for (const ConversationSummary* cp : needs_you) {
          draw_conv_row(*cp, y);
          y += kRowH + kRowGap;
        }
        drew_group = true;
      }

      if (!pinned.empty()) {
        if (drew_group) {
          y += 8.0F;
        }
        if (y + kSubSecH >= list_vp.y - 4.0F && y <= list_vp.bottom() + 4.0F) {
          const Rect sec{list_vp.x + 14.0F, y, std::max(40.0F, list_vp.w - 28.0F), kSubSecH};
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               sec.x,
                               sec.y,
                               sec.h,
                               "Pinned",
                               type::meta,
                               th.muted,
                               FontStyle::semibold);
        }
        y += kSubSecH + 2.0F;
        for (const ConversationSummary* cp : pinned) {
          draw_conv_row(*cp, y);
          y += kRowH + kRowGap;
        }
        drew_group = true;
      }

      if (!recent.empty()) {
        if (drew_group) {
          y += 8.0F;
          if (y + kSubSecH >= list_vp.y - 4.0F && y <= list_vp.bottom() + 4.0F) {
            const Rect sec{list_vp.x + 14.0F, y, std::max(40.0F, list_vp.w - 28.0F), kSubSecH};
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 sec.x,
                                 sec.y,
                                 sec.h,
                                 "Recent",
                                 type::meta,
                                 th.muted,
                                 FontStyle::semibold);
          }
          y += kSubSecH + 2.0F;
        }
        for (const ConversationSummary* cp : recent) {
          draw_conv_row(*cp, y);
          y += kRowH + kRowGap;
        }
      }
    }

    draw_scroll_fade(ctx.dl, list_vp, sb_bg, state.scroll.scroll_y);
    ctx.pop_clip();

    ctx.register_scroll_region(list_vp, &state.scroll);
    draw_scrollbar(ctx, list_vp, state.scroll, kSidebarScrollId);
  }

  // -------------------------------------------------------------------------
  // 6. Pinned Bottom Footer (Settings + Quick Theme Toggle + Workspace Menu)
  // -------------------------------------------------------------------------
  ctx.dl.line(footer.x + 12.0F,
              std::floor(footer.y) + 0.5F,
              footer.right() - 12.0F,
              std::floor(footer.y) + 0.5F,
              1.0F,
              th.line);

  constexpr float kFootBtn = 28.0F;
  const float foot_btn_y = footer.y + std::round((footer.h - kFootBtn) * 0.5F);
  const Rect more_btn{footer.right() - 10.0F - kFootBtn, foot_btn_y, kFootBtn, kFootBtn};
  const Rect theme_btn{more_btn.x - 2.0F - kFootBtn, foot_btn_y, kFootBtn, kFootBtn};
  state.footer_menu_rect = more_btn;

  const Rect settings_row{footer.x + 10.0F,
                          footer.y + std::round((footer.h - 32.0F) * 0.5F),
                          std::max(48.0F, theme_btn.x - 6.0F - (footer.x + 10.0F)),
                          32.0F};
  const bool set_hov = ctx.is_hovered(settings_row);
  const float set_hov_t =
      ctx.smooth(widget_id("sidebar.foot.settings.hov"), (!cbs.settings_open && set_hov) ? 1.0F : 0.0F, 20.0F);
  const float set_act_t = ctx.smooth(widget_id("sidebar.foot.settings.act"), cbs.settings_open ? 1.0F : 0.0F, 20.0F);
  if (set_hov_t > 0.005F) {
    ctx.dl.rect(settings_row, 8.0F, th.sidebar_hover.with_alpha(set_hov_t));
  }
  draw_sidebar_selected_card(ctx, settings_row, 8.0F, set_act_t);
  const Color set_fg = lerp_color(th.subtext, th.text, std::max(set_act_t, set_hov_t));
  ctx.dl.icon(IconKind::rail_settings, settings_row.x + 16.0F, settings_row.center_y(), 15.0F, set_fg);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       settings_row.x + 34.0F,
                       settings_row.y,
                       settings_row.h,
                       "Settings",
                       type::ui,
                       set_fg,
                       cbs.settings_open ? FontStyle::semibold : FontStyle::medium,
                       std::max(24.0F, settings_row.w - 40.0F),
                       true);
  if (set_hov) {
    ctx.set_tooltip(settings_row, "Settings (Ctrl+,)");
  }
  ctx.add_hit(settings_row, cbs.on_toggle_settings, CursorKind::pointer);

  draw_icon_button(ctx,
                   theme_btn,
                   cbs.dark_mode ? IconKind::sun : IconKind::moon,
                   cbs.on_toggle_theme,
                   cbs.dark_mode ? "Switch to Light (Ctrl+Shift+T)" : "Switch to Dark (Ctrl+Shift+T)",
                   false,
                   14.0F,
                   7.0F,
                   widget_id("sidebar.foot.theme"));

  draw_icon_button(
      ctx,
      more_btn,
      IconKind::more_horiz,
      [&state]() { state.account_menu_open = !state.account_menu_open; },
      "Workspace & Appearance",
      state.account_menu_open,
      14.0F,
      7.0F,
      widget_id("sidebar.foot.more"));
}

void render_sidebar_workspace_menu(UiCtx& ctx,
                                   const AgentSnapshot& snap,
                                   SidebarState& state,
                                   const SidebarCallbacks& cbs) {
  const bool open = state.account_menu_open && !cbs.modal_open;
  const float open_t = std::clamp(ctx.spring(kAccountMenuOpenId, open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (!open && open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  std::optional<ScopedSuppressOverlayInput> suppress_input;
  if (!open) {
    suppress_input.emplace(ctx);
  } else {
    const Rect full_win{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};
    ctx.wheel_consumed = true;
    ctx.add_hit(full_win, [&state]() { state.account_menu_open = false; }, CursorKind::arrow);
    ctx.add_context_menu(full_win, []() { return std::vector<ContextMenuItem>{}; });
  }

  constexpr float kPopW = 236.0F;
  constexpr float kPopH = 208.0F;
  constexpr float kPopR = 12.0F;
  const float anchor_x = state.footer_menu_rect.w > 0.0F ? (state.footer_menu_rect.right() - kPopW) : 12.0F;
  const float px = std::round(std::clamp(anchor_x, 10.0F, std::max(10.0F, ctx.logical_w - kPopW - 10.0F)));
  const float anchor_y =
      state.footer_menu_rect.h > 0.0F ? (state.footer_menu_rect.y - kPopH - 8.0F) : (ctx.logical_h - kPopH - 56.0F);
  const float py =
      std::round(std::clamp(anchor_y, 44.0F, std::max(44.0F, ctx.logical_h - kPopH - 10.0F)) + (1.0F - open_t) * 6.0F);
  const Rect box{px, py, kPopW, kPopH};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (open) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  float y = box.y + 12.0F;
  draw_text(ctx.dl, ctx.atlas, box.x + 12.0F, y, "Workspace", type::meta, th.muted, FontStyle::semibold);
  y += 16.0F;
  draw_text_ellipsis(ctx.dl,
                     ctx.atlas,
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
      widget_id("sidebar.account.theme"));
  y += 38.0F;

  const float item_r = concentric_radius(kPopR, 6.0F);
  std::uint64_t item_idx = 0ULL;
  auto draw_item = [&ctx, &th, &box, &y, open, item_r, &item_idx](IconKind icon,
                                                                  std::string_view label,
                                                                  std::string_view hint,
                                                                  std::function<void()> on_click) {
    const std::uint64_t row_id = widget_id("sidebar.account.row", item_idx++);
    const Rect row{box.x + 6.0F, y, box.w - 12.0F, 30.0F};
    const bool hov = open && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(row_id, hov ? 1.0F : 0.0F, 22.0F);
    if (hov_t > 0.005F) {
      ctx.dl.rect(row, item_r, th.fill(1.25F * hov_t));
    }
    ctx.dl.icon(icon, row.x + 15.0F, row.center_y(), 13.5F, lerp_color(th.subtext, th.text, hov_t));
    draw_text_centered_y(ctx.dl, ctx.atlas, row.x + 30.0F, row.y, row.h, label, type::ui, th.text, FontStyle::medium);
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
