#include "view/chat_composer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include "ui/widgets.hpp"
#include "view/chat_composer_popovers.hpp"
#include "view/chat_invocations.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kQuickPromptOpenId = widget_id("chat.quick_prompt.open");
constexpr std::uint64_t kModelMenuOpenId = widget_id("chat.model_menu.open");
constexpr float kComposerToolbarH = 38.0F;
constexpr float kComposerCardRadius = 16.0F;

[[nodiscard]] std::uint64_t latest_ctx_used_tokens(const AgentSnapshot& snap) noexcept {
  if (const auto it = std::ranges::find_last_if(
          snap.messages,
          [](const ChatMessage& m) noexcept { return m.kind == ChatItemKind::message && m.ctx_used_tokens > 0U; });
      !it.empty()) {
    return it.front().ctx_used_tokens;
  }
  if (const auto it = std::ranges::find_last_if(snap.messages,
                                                [](const ChatMessage& m) noexcept { return m.ctx_used_tokens > 0U; });
      !it.empty()) {
    return it.front().ctx_used_tokens;
  }
  return 0U;
}

}  // namespace

ChatBottomLayout measure_chat_bottom_stack(UiCtx& ctx,
                                           const AgentSnapshot& snap,
                                           const ChatViewState& state,
                                           Rect area,
                                           float col_x,
                                           float col_max_w) {
  ChatBottomLayout out{};
  const bool composer_focused = (ctx.active_focus_id == kChatComposerFocusId);
  const ActiveModelSpec active_spec = resolve_active_model_spec(snap);
  const std::uint64_t ctx_used = latest_ctx_used_tokens(snap);
  const std::uint64_t ctx_budget = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
  out.show_model_chip = col_max_w >= 260.0F;
  // The context meter only earns its space once the session is at least half full.
  out.show_ctx_ring = col_max_w >= 340.0F && ctx_used * 2U >= ctx_budget;
  out.model_chip_text = compact_model_label(active_spec.model);

  out.editor_left_pad = 14.0F;
  out.editor_w = std::max(80.0F, col_max_w - out.editor_left_pad * 2.0F);

  const bool has_ime = composer_focused && state.composer.has_composition();
  const float wrap_w = std::max(40.0F, out.editor_w - 4.0F);
  const std::string ime_display = has_ime ? state.composer.display_text() : std::string{};
  const std::string_view composer_display = has_ime ? std::string_view{ime_display} : state.composer.text();
  const auto& cached_lines =
      resolve_wrapped_lines(ctx.atlas, state.composer, composer_display, has_ime, wrap_w, type::body);
  out.clamped_lines = std::clamp<std::size_t>(cached_lines.size(), 1U, 5U);
  const float composer_line_h = ctx.atlas.line_height(type::body, FontStyle::regular);
  out.editor_h = std::max(32.0F, static_cast<float>(out.clamped_lines) * composer_line_h + 8.0F);

  out.has_quote_reply = !state.replying_to_text.empty();
  out.quote_bar_h = out.has_quote_reply ? 36.0F : 0.0F;
  out.has_attachments = !state.attached_files.empty();
  out.attachments_bar_h = out.has_attachments ? 28.0F : 0.0F;

  constexpr float kCardTopPad = 10.0F;
  constexpr float kCardBottomPad = 4.0F;
  const float composer_h =
      kCardTopPad + out.attachments_bar_h + out.quote_bar_h + out.editor_h + kComposerToolbarH + kCardBottomPad;

  constexpr float kBottomPad = 14.0F;
  out.composer_rect = Rect{col_x, area.y + area.h - kBottomPad - composer_h, col_max_w, composer_h};
  out.bottom_stack_top = out.composer_rect.y;

  if (!snap.queued_prompts.empty()) {
    constexpr float kQueuedBarH = 30.0F;
    out.queued_bar_rect = Rect{col_x, out.bottom_stack_top - 6.0F - kQueuedBarH, col_max_w, kQueuedBarH};
    out.bottom_stack_top = out.queued_bar_rect->y;
  }

  const PendingApprovalView* active_appr = view_util::active_approval_for_chat(snap);
  if (active_appr != nullptr) {
    const float appr_h = measure_approval_banner_h(*active_appr, state.approval_preview_expanded);
    out.approval_rect = Rect{col_x, out.bottom_stack_top - 8.0F - appr_h, col_max_w, appr_h};
    out.bottom_stack_top = out.approval_rect->y;
  }

  out.show_waiting_pill = (active_appr == nullptr) && (snap.busy || !snap.waiting_agent_banner.empty());
  return out;
}

void render_chat_bottom_chrome(UiCtx& ctx,
                               IntentQueue& intents,
                               const AgentSnapshot& snap,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect area,
                               float col_x,
                               float col_max_w,
                               std::string_view active_title,
                               const ChatBottomLayout& layout) {
  const Theme& th = ctx.theme;
  const bool composer_focused = (ctx.active_focus_id == kChatComposerFocusId);
  const bool reduced_motion = state.reduce_motion || (ctx.motion != nullptr && ctx.motion->reduced());
  const bool allow_ambient_anim = cbs.animate_companions && !reduced_motion;

  // 1. Floating Waiting / Busy Pill & Scroll-to-Bottom FAB
  if (layout.show_waiting_pill) {
    const std::string& text = snap.busy ? snap.status_line : snap.waiting_agent_banner;
    const float tw = ctx.atlas.measure_text(text, type::label, FontStyle::medium);
    const float wp_w = std::min(col_max_w - 60.0F, tw + 42.0F);
    const Rect wp{area.x + (area.w - wp_w) * 0.5F, layout.bottom_stack_top - 42.0F, wp_w, 32.0F};
    const float hov = ctx.smooth(widget_id("chat.waiting.pill"), ctx.is_hovered(wp) ? 1.0F : 0.0F, 18.0F);
    draw_elevated_surface(ctx, wp, 16.0F, ElevationTier::popover, lerp_color(th.raised, th.hover, hov));

    if (snap.busy) {
      const float spin = allow_ambient_anim ? std::fmod(ctx.time_sec * 0.85F, 1.0F) : 0.35F;
      ctx.dl.progress_ring(wp.x + 17.0F,
                           wp.center_y(),
                           6.0F,
                           0.25F + 0.55F * std::abs(std::sin(spin * 3.14159F)),
                           1.8F,
                           th.fill(1.6F),
                           th.accent);
    } else {
      ctx.dl.icon(IconKind::arrow_down, wp.x + 17.0F, wp.center_y(), 12.5F, th.subtext);
    }
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         wp.x + 30.0F,
                         wp.y,
                         wp.h,
                         text,
                         type::label,
                         th.text,
                         FontStyle::medium,
                         wp.w - 42.0F,
                         true);
    ctx.add_hit(wp, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
  }

  if (!state.scroll.pinned_to_bottom && !state.scroll.is_at_bottom(12.0F)) {
    const bool any_streaming =
        snap.busy || std::ranges::any_of(snap.messages, [](const ChatMessage& m) noexcept { return m.streaming; });
    // Offset FAB cleanly above the floating waiting pill so they never collide on narrower viewports.
    const float fab_bottom_y =
        layout.show_waiting_pill ? (layout.bottom_stack_top - 50.0F) : (layout.bottom_stack_top - 10.0F);
    const float min_fab_y = area.y + kHeaderBarHeight + 8.0F;
    if (any_streaming) {
      constexpr std::string_view kNewLabel = "New content";
      const float lw = ctx.atlas.measure_text(kNewLabel, type::meta, FontStyle::semibold);
      const float pill_w = lw + 34.0F;
      constexpr float kPillH = 30.0F;
      const float pill_x = std::min(area.x + area.w - pill_w - 16.0F, col_x + col_max_w - pill_w);
      const float pill_y = std::max(min_fab_y, fab_bottom_y - kPillH);
      const Rect pill{pill_x, pill_y, pill_w, kPillH};
      const bool hov = ctx.is_hovered(pill);
      const float hov_t = ctx.smooth(widget_id("chat.scroll_fab"), hov ? 1.0F : 0.0F, 18.0F);
      draw_elevated_surface(ctx,
                            pill,
                            kPillH * 0.5F,
                            ElevationTier::popover,
                            lerp_color(th.accent, th.accent_hover, hov_t),
                            Color{0.0F, 0.0F, 0.0F, 0.0F});
      ctx.dl.icon(IconKind::arrow_down, pill.x + 14.0F, pill.center_y(), 12.5F, th.on_accent);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           pill.x + 24.0F,
                           pill.y,
                           pill.h,
                           kNewLabel,
                           type::meta,
                           th.on_accent,
                           FontStyle::semibold);
      ctx.add_hit(pill, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
    } else {
      constexpr float kFabSize = 34.0F;
      const float fab_x = std::min(area.x + area.w - kFabSize - 16.0F, col_x + col_max_w - kFabSize);
      const float fab_y = std::max(min_fab_y, fab_bottom_y - kFabSize);
      const Rect fab{fab_x, fab_y, kFabSize, kFabSize};
      const bool hov = ctx.is_hovered(fab);
      const float fab_hov = ctx.smooth(widget_id("chat.scroll_fab"), hov ? 1.0F : 0.0F, 18.0F);
      draw_elevated_surface(ctx,
                            fab,
                            kFabSize * 0.5F,
                            ElevationTier::popover,
                            lerp_color(th.raised, th.hover, fab_hov));
      ctx.dl.icon(IconKind::arrow_down, fab.center_x(), fab.center_y(), 14.0F, th.text);
      if (hov) {
        ctx.set_tooltip(fab, "Jump to latest");
      }
      ctx.add_hit(fab, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
    }
  }

  // 2. Interactive Permission Approval Banner
  if (layout.approval_rect.has_value()) {
    if (const PendingApprovalView* appr = view_util::active_approval_for_chat(snap); appr != nullptr) {
      draw_approval_banner(ctx, intents, snap, *appr, state, *layout.approval_rect, allow_ambient_anim);
    }
  }

  // 2.5. Queued Follow-Up Prompt Strip
  if (layout.queued_bar_rect.has_value() && !snap.queued_prompts.empty()) {
    const Rect qstrip = *layout.queued_bar_rect;
    float qx = qstrip.x + 2.0F;
    const std::string hdr_lbl = std::format("Queued ({})", snap.queued_prompts.size());
    const float hw = ctx.atlas.measure_text(hdr_lbl, type::meta, FontStyle::semibold);
    draw_text_centered_y(ctx.dl, ctx.atlas, qx, qstrip.y, qstrip.h, hdr_lbl, type::meta, th.muted, FontStyle::semibold);
    qx += hw + 8.0F;

    for (std::size_t qi = 0U; qi < snap.queued_prompts.size(); ++qi) {
      const std::string& qp = snap.queued_prompts[qi];
      const float max_pw = std::min(190.0F, qstrip.right() - qx);
      if (max_pw < 56.0F) {
        break;
      }
      const float tw = std::min(max_pw - 28.0F, ctx.atlas.measure_text(qp, type::meta, FontStyle::regular));
      const float pw = std::ceil(tw + 28.0F);
      const Rect pill{qx, qstrip.y + 3.0F, pw, 24.0F};
      ctx.dl.pill(pill, th.panel, th.line_soft, 1.0F);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           pill.x + 9.0F,
                           pill.y,
                           pill.h,
                           qp,
                           type::meta,
                           th.text,
                           FontStyle::regular,
                           tw + 2.0F,
                           true);
      draw_icon_button(
          ctx,
          Rect{pill.right() - 19.0F, pill.center_y() - 8.0F, 16.0F, 16.0F},
          IconKind::close,
          [&intents, qi]() { intents.push(CancelQueuedPromptIntent{.index = qi}); },
          "Remove queued message",
          false,
          8.5F,
          8.0F,
          widget_id("chat.queued.rm", qi));
      qx += pw + 6.0F;
    }
  }

  // 3. Elevated 2-Row Card Composer
  const Rect composer_rect = layout.composer_rect;
  const float comp_focus_t = ctx.smooth(widget_id("chat.composer.focus"), composer_focused ? 1.0F : 0.0F, 20.0F);
  const float comp_hov_t =
      ctx.smooth(widget_id("chat.composer.hov"), ctx.is_hovered(composer_rect) ? 1.0F : 0.0F, 18.0F);
  const Color card_bg = th.dark ? th.panel : th.surface;
  const Color rest_border = lerp_color(th.line, th.line_strong, comp_hov_t);
  const Color active_border = lerp_color(rest_border, th.text.with_alpha(th.dark ? 0.34F : 0.30F), comp_focus_t);
  if (!th.dark) {
    ctx.dl.shadow(composer_rect, kComposerCardRadius, 12.0F, 3.0F, th.shadow.with_alpha(0.05F + 0.03F * comp_focus_t));
  }
  ctx.dl.rect(composer_rect, kComposerCardRadius, card_bg, active_border, comp_focus_t > 0.1F ? 1.25F : 1.0F);

  float row_top = composer_rect.y + 10.0F;
  if (layout.has_attachments) {
    float ax = composer_rect.x + 14.0F;
    const float max_ax = composer_rect.x + composer_rect.w - 14.0F;
    for (std::size_t ai = 0U; ai < state.attached_files.size(); ++ai) {
      const std::string& rel = state.attached_files[ai];
      const std::string_view name = view_util::path_basename(rel);
      const float nw = std::min(156.0F, ctx.atlas.measure_text(name, type::meta, FontStyle::medium));
      const float pill_w = 22.0F + nw + 22.0F;
      if (ax + pill_w > max_ax) {
        break;
      }
      const Rect pill{ax, row_top, pill_w, 22.0F};
      ctx.dl.pill(pill, th.panel, th.line_soft, 1.0F);
      ctx.dl.icon(IconKind::file_code, pill.x + 11.0F, pill.center_y(), 11.0F, th.subtext);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           pill.x + 21.0F,
                           pill.y,
                           pill.h,
                           name,
                           type::meta,
                           th.text,
                           FontStyle::medium,
                           nw + 2.0F,
                           true);
      draw_icon_button(
          ctx,
          Rect{pill.x + pill.w - 19.0F, pill.center_y() - 8.0F, 16.0F, 16.0F},
          IconKind::close,
          [&state, rel]() { std::erase(state.attached_files, rel); },
          std::format("Remove {}", rel),
          false,
          8.5F,
          8.0F,
          widget_id("chat.attach.rm", ai));
      ax += pill_w + 6.0F;
    }
    row_top += layout.attachments_bar_h;
  }
  if (layout.has_quote_reply) {
    const Rect qbar{composer_rect.x + 12.0F, row_top, composer_rect.w - 24.0F, 30.0F};
    ctx.dl.rect(qbar, 8.0F, th.fill(0.95F));
    ctx.dl.icon(IconKind::reply, qbar.x + 14.0F, qbar.center_y(), 11.5F, th.subtext);

    const std::string prefix = std::format("Replying to {}: ", state.replying_to_sender);
    const float pw = ctx.atlas.measure_text(prefix, type::label, FontStyle::semibold);
    const float qx = qbar.x + 25.0F;
    const float max_qw = std::max(40.0F, qbar.w - 54.0F);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         qx,
                         qbar.y,
                         qbar.h,
                         prefix,
                         type::label,
                         th.text,
                         FontStyle::semibold,
                         max_qw,
                         true);
    if (pw < max_qw) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           qx + pw,
                           qbar.y,
                           qbar.h,
                           state.replying_to_text,
                           type::label,
                           th.muted,
                           FontStyle::regular,
                           max_qw - pw,
                           true);
    }
    draw_icon_button(
        ctx,
        Rect{qbar.x + qbar.w - 24.0F, qbar.center_y() - 9.0F, 18.0F, 18.0F},
        IconKind::close,
        [&state]() {
          state.replying_to_sender.clear();
          state.replying_to_text.clear();
        },
        "Cancel reply",
        false,
        10.5F,
        9.0F);
    row_top += layout.quote_bar_h;
  }

  const Rect editor_rect{composer_rect.x + layout.editor_left_pad, row_top, layout.editor_w, layout.editor_h};
  const std::string placeholder = std::format("Message {}…", active_title);
  draw_text_box(
      ctx,
      editor_rect,
      state.composer,
      kChatComposerFocusId,
      placeholder,
      composer_focused,
      [on_focus = cbs.on_set_focus]() {
        if (on_focus) {
          on_focus(kChatComposerFocusId);
        }
      },
      type::body,
      true);

  const float toolbar_cy = composer_rect.bottom() - 4.0F - kComposerToolbarH * 0.5F;
  const Rect plus_btn{composer_rect.x + 10.0F, toolbar_cy - 14.0F, 28.0F, 28.0F};
  {
    const bool phov = ctx.is_hovered(plus_btn);
    const float phov_t =
        ctx.smooth(widget_id("chat.comp.plus"), (phov || state.quick_prompt_menu_open) ? 1.0F : 0.0F, 20.0F);
    ctx.dl.rect(plus_btn,
                14.0F,
                state.quick_prompt_menu_open ? th.accent_soft : lerp_color(card_bg, th.hover, phov_t),
                lerp_color(th.line, th.line_strong, phov_t),
                1.0F);
    ctx.dl.icon(IconKind::plus,
                plus_btn.center_x(),
                plus_btn.center_y(),
                13.5F,
                lerp_color(th.subtext, th.text, phov_t));
    if (phov && !state.quick_prompt_menu_open) {
      ctx.set_tooltip(plus_btn, "Prompts & attach file");
    }
    ctx.add_hit(
        plus_btn,
        [&state]() {
          state.quick_prompt_menu_open = !state.quick_prompt_menu_open;
          if (state.quick_prompt_menu_open) {
            state.model_menu_open = false;
          }
        },
        CursorKind::pointer);
  }

  const ActiveModelSpec active_spec = resolve_active_model_spec(snap);
  const Rect send_btn{composer_rect.right() - 10.0F - 30.0F, toolbar_cy - 15.0F, 30.0F, 30.0F};
  Rect model_chip_rect{};
  float left_tool_x = plus_btn.right() + 8.0F;

  const float chip_vis_t = ctx.smooth(widget_id("chat.composer.chip_vis"), layout.show_model_chip ? 1.0F : 0.0F, 20.0F);
  const float ring_vis_t = ctx.smooth(widget_id("chat.composer.ring_vis"),
                                      (layout.show_model_chip && layout.show_ctx_ring) ? 1.0F : 0.0F,
                                      20.0F);
  if (chip_vis_t > 0.02F) {
    const float prev_op = ctx.dl.opacity();
    if (chip_vis_t < 0.995F) {
      ctx.dl.set_opacity(prev_op * chip_vis_t);
    }
    const float sep_x = std::floor(left_tool_x) + 0.5F;
    ctx.dl.line(sep_x, toolbar_cy - 7.0F, sep_x, toolbar_cy + 7.0F, 1.0F, th.line_soft);
    left_tool_x += 9.0F;

    const std::string chip_label =
        composer_rect.w >= 440.0F
            ? std::format("{} · {}", layout.model_chip_text, effort_short_label(active_spec.effort))
            : layout.model_chip_text;
    const float comp_chip_w =
        std::min(196.0F, ctx.atlas.measure_text(chip_label, type::meta, FontStyle::medium) + 28.0F);
    const Rect chip{left_tool_x, toolbar_cy - 13.0F, comp_chip_w, 26.0F};
    model_chip_rect = chip;
    const bool chip_hov = layout.show_model_chip && ctx.is_hovered(chip);
    const float chip_t =
        ctx.smooth(widget_id("chat.composer.model_chip"), (chip_hov || state.model_menu_open) ? 1.0F : 0.0F, 18.0F);
    const Color chip_bg = state.model_menu_open ? th.accent_soft : lerp_color(card_bg, th.hover, chip_t);
    const Color chip_border = lerp_color(th.line, th.line_strong, chip_t);
    ctx.dl.pill(chip, chip_bg, chip_border, 1.0F);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         chip.x + 10.0F,
                         chip.y,
                         chip.h,
                         chip_label,
                         type::meta,
                         lerp_color(th.subtext, th.text, chip_t),
                         FontStyle::medium,
                         std::max(24.0F, chip.w - 24.0F),
                         true);
    ctx.dl.icon(IconKind::chevron_down,
                chip.right() - 10.0F,
                chip.center_y(),
                9.0F,
                lerp_color(th.muted, th.text, chip_t));
    if (chip_hov && !state.model_menu_open) {
      ctx.set_tooltip(
          chip,
          std::format("{} · {} effort (click to switch)", active_spec.model, effort_short_label(active_spec.effort)));
    }
    if (layout.show_model_chip) {
      ctx.add_hit(
          chip,
          [&state]() {
            state.model_menu_open = !state.model_menu_open;
            if (state.model_menu_open) {
              state.quick_prompt_menu_open = false;
              state.model_menu_scroll.scroll_to(0.0F, true);
            }
          },
          CursorKind::pointer);
    }
    ctx.dl.set_opacity(prev_op);
    left_tool_x = chip.right() + 8.0F;

    if (ring_vis_t > 0.02F) {
      const float prev_ring_op = ctx.dl.opacity();
      if (ring_vis_t < 0.995F) {
        ctx.dl.set_opacity(prev_ring_op * ring_vis_t);
      }
      const std::uint64_t ctx_used = latest_ctx_used_tokens(snap);
      const std::uint64_t ctx_budget = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
      const float ctx_ratio =
          std::clamp(static_cast<float>(static_cast<double>(ctx_used) / static_cast<double>(ctx_budget)), 0.0F, 1.0F);
      const Rect ring_r{left_tool_x, toolbar_cy - 10.0F, 20.0F, 20.0F};
      const bool ring_hov = layout.show_ctx_ring && ctx.is_hovered(ring_r);
      const Color ring_fg = (ctx_ratio > 0.90F) ? th.red : ((ctx_ratio > 0.70F) ? th.amber : th.blue);
      if (ring_hov) {
        ctx.dl.circle(ring_r.center_x(), ring_r.center_y(), 10.0F, th.hover);
      }
      ctx.dl.progress_ring(ring_r.center_x(),
                           ring_r.center_y(),
                           6.5F,
                           std::max(ctx_used > 0U ? 0.04F : 0.0F, ctx_ratio),
                           2.0F,
                           th.fill(1.8F),
                           ring_fg);
      if (ring_hov) {
        ctx.set_tooltip(ring_r,
                        std::format("{} / {} tokens ({:.0f}%)",
                                    format_compact_tokens(ctx_used),
                                    format_compact_tokens(ctx_budget),
                                    static_cast<double>(ctx_ratio) * 100.0));
      }
      ctx.dl.set_opacity(prev_ring_op);
      if (layout.show_ctx_ring) {
        ctx.add_hit(
            ring_r,
            [open_settings = cbs.on_open_model_settings]() {
              if (open_settings) {
                open_settings("context_budget");
              }
            },
            CursorKind::pointer);
      }
      left_tool_x = ring_r.right() + 6.0F;
    }
  }

  if (!snap.busy && composer_rect.w >= 430.0F) {
    const std::string_view hint = (cbs.send_key == SendKey::ctrl_enter) ? "Ctrl+Enter ↵" : "Enter ↵";
    const float hw = ctx.atlas.measure_text(hint, 10.5F, FontStyle::regular);
    if (send_btn.x - 10.0F - hw > left_tool_x + 10.0F) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           send_btn.x - 10.0F - hw,
                           toolbar_cy - 10.0F,
                           20.0F,
                           hint,
                           10.5F,
                           th.muted.with_alpha(0.75F),
                           FontStyle::regular);
    }
  }

  const bool has_text = !trim_copy(state.composer.text()).empty();
  if (snap.busy) {
    if (has_text) {
      const Rect queue_btn{send_btn.x - 36.0F, send_btn.y, 30.0F, 30.0F};
      const bool qhov = ctx.is_hovered(queue_btn);
      const float qhov_t = ctx.smooth(widget_id("chat.queue.hov"), qhov ? 1.0F : 0.0F, 20.0F);
      ctx.dl.circle(queue_btn.center_x(), queue_btn.center_y(), 15.0F, lerp_color(th.accent, th.accent_hover, qhov_t));
      ctx.dl.icon(IconKind::send, queue_btn.center_x(), queue_btn.center_y(), 13.0F, th.on_accent);
      if (qhov) {
        ctx.set_tooltip(queue_btn, "Queue follow-up message (Enter)");
      }
      ctx.add_hit(
          queue_btn,
          [&intents, &state]() {
            if (auto intent = take_chat_composer_submission(state, false)) {
              intents.push(std::move(*intent));
            }
          },
          CursorKind::pointer);
    }
    const bool hov = ctx.is_hovered(send_btn);
    const bool prs = hov && ctx.mouse_down;
    const float hov_t = ctx.smooth(widget_id("chat.stop.hov"), hov ? 1.0F : 0.0F, 20.0F);
    const float prs_t = ctx.smooth(widget_id("chat.stop.prs"), prs ? 1.0F : 0.0F, 28.0F);
    const float btn_r = 15.0F * (1.0F - 0.05F * prs_t);
    ctx.dl.circle(send_btn.center_x(),
                  send_btn.center_y(),
                  btn_r,
                  lerp_color(th.red, lerp_color(th.red, th.text, 0.14F), std::max(hov_t, prs_t)));
    ctx.dl.icon(IconKind::stop, send_btn.center_x(), send_btn.center_y(), 11.5F * (1.0F - 0.05F * prs_t), th.on_accent);
    if (hov) {
      ctx.set_tooltip(send_btn, "Stop generation (Esc)");
    }
    ctx.add_hit(
        send_btn,
        [&intents, &state]() {
          converge_chat_reveals(state);
          intents.push(StopActiveTurnIntent{});
        },
        CursorKind::pointer);
  } else {
    const bool hov = has_text && ctx.is_hovered(send_btn);
    const bool prs = hov && ctx.mouse_down;
    const float ready_t = ctx.smooth(widget_id("chat.send.ready"), has_text ? 1.0F : 0.0F, 22.0F);
    const float hov_t = ctx.smooth(widget_id("chat.send.hov"), hov ? 1.0F : 0.0F, 20.0F);
    const float prs_t = ctx.smooth(widget_id("chat.send.prs"), prs ? 1.0F : 0.0F, 28.0F);
    const float btn_r = 15.0F * (1.0F - 0.05F * prs_t);
    const Color active_bg =
        lerp_color(lerp_color(th.accent, th.accent_hover, hov_t), lerp_color(th.accent_hover, th.text, 0.10F), prs_t);
    const Color bg = lerp_color(th.fill(1.25F), active_bg, ready_t);
    const Color fg = lerp_color(th.muted, th.on_accent, ready_t);
    ctx.dl.circle(send_btn.center_x(), send_btn.center_y(), btn_r, bg);
    ctx.dl.icon(IconKind::send, send_btn.center_x(), send_btn.center_y(), 13.5F * (1.0F - 0.05F * prs_t), fg);
    if (has_text) {
      if (ctx.is_hovered(send_btn)) {
        ctx.set_tooltip(send_btn, cbs.send_key == SendKey::ctrl_enter ? "Send (Ctrl+Enter)" : "Send (Enter)");
      }
      ctx.add_hit(
          send_btn,
          [&intents, &state, on_slash = cbs.on_run_slash_command]() {
            const std::string raw = trim_copy(state.composer.text());
            if (is_known_slash_command(raw) && on_slash) {
              state.composer.clear();
              on_slash(raw);
              return;
            }
            if (auto intent = take_chat_composer_submission(state, false)) {
              intents.push(std::move(*intent));
            }
          },
          CursorKind::pointer);
    }
  }

  if (composer_focused && !state.quick_prompt_menu_open && !state.model_menu_open) {
    draw_composer_autocomplete_popover(ctx, intents, snap, state, cbs, composer_rect, layout.bottom_stack_top);
  }

  const float qp_open_t =
      std::clamp(ctx.spring(kQuickPromptOpenId, state.quick_prompt_menu_open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (state.quick_prompt_menu_open || qp_open_t > 0.005F) {
    draw_quick_prompt_popover(ctx, intents, snap, state, cbs, plus_btn, area, qp_open_t);
  }
  const bool model_menu_active = state.model_menu_open && model_chip_rect.w > 0.0F;
  const float mm_open_t =
      std::clamp(ctx.spring(kModelMenuOpenId, model_menu_active ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if ((model_menu_active || mm_open_t > 0.005F) && model_chip_rect.w > 0.0F) {
    draw_composer_model_popover(ctx, intents, snap, state, cbs, model_chip_rect, area, mm_open_t);
  }
}

}  // namespace orangutan::vkui
