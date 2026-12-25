#include "ui/widgets.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace orangutan::vkui {

void draw_elevated_surface(UiCtx& ctx,
                           Rect rect,
                           float radius,
                           ElevationTier tier,
                           std::optional<Color> fill_override,
                           std::optional<Color> border_override) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  Color default_fill = th.surface;
  Color default_border{0.0F, 0.0F, 0.0F, 0.0F};
  float border_w = 0.0F;

  switch (tier) {
    case ElevationTier::card:
      default_fill = th.panel;
      break;

    case ElevationTier::popover:
      default_fill = th.raised;
      default_border = th.surface_edge(1.15F);
      border_w = 1.0F;
      ctx.dl.shadow(rect, radius, 18.0F, 6.0F, th.shadow_strong.with_alpha(th.dark ? 0.44F : 0.11F));
      ctx.dl.shadow(rect, radius, 4.0F, 1.5F, th.shadow.with_alpha(th.dark ? 0.30F : 0.055F));
      break;

    case ElevationTier::modal:
      default_fill = th.surface;
      default_border = th.surface_edge(1.25F);
      border_w = 1.0F;
      ctx.dl.shadow(rect, radius, 30.0F, 12.0F, th.shadow_strong.with_alpha(th.dark ? 0.54F : 0.15F));
      ctx.dl.shadow(rect, radius, 6.0F, 2.0F, th.shadow.with_alpha(th.dark ? 0.34F : 0.075F));
      break;

    case ElevationTier::toast:
      default_fill = th.raised;
      default_border = th.surface_edge(1.2F);
      border_w = 1.0F;
      ctx.dl.shadow(rect, radius, 14.0F, 4.0F, th.shadow_strong.with_alpha(th.dark ? 0.36F : 0.095F));
      ctx.dl.shadow(rect, radius, 3.5F, 1.0F, th.shadow.with_alpha(th.dark ? 0.24F : 0.05F));
      break;
  }

  const Color fill = fill_override.value_or(default_fill);
  const Color border = border_override.value_or(default_border);
  if (border.a <= 0.005F) {
    border_w = 0.0F;
  } else if (border_override.has_value()) {
    border_w = 1.0F;
  }
  ctx.dl.rect(rect, radius, fill, border, border_w);
}

VerticalSplitterResult
begin_vertical_splitter(UiCtx& ctx, const VerticalSplitterSpec& spec, float& stored_size, bool interactive) {
  VerticalSplitterResult res{};
  const float min_s = std::max(0.0F, spec.min_size);
  const float max_s = std::max(min_s, spec.max_size);
  const float def_s = std::clamp(spec.default_size, min_s, max_s);
  // Clamp only the effective target so temporary narrow windows never clobber the user's preferred pane width.
  const float target_size = std::clamp(stored_size, min_s, max_s);

  const std::uint64_t width_spring_id = widget_id("splitter.width", spec.id);
  const std::uint64_t bounds_w_id = widget_id("splitter.bounds_w", spec.id);
  if (ctx.motion != nullptr) {
    const float prev_bounds_w = ctx.motion->peek_smooth(bounds_w_id).value_or(spec.bounds.w);
    ctx.motion->snap_smooth(bounds_w_id, spec.bounds.w);
    const float bounds_delta = std::abs(prev_bounds_w - spec.bounds.w);
    if (bounds_delta > 0.5F && bounds_delta < 48.0F) {
      // Track small continuous OS edge drags 1:1 without rubber-band lag, while allowing
      // large discrete window jumps (maximize, restore, half-screen snap) to glide smoothly.
      ctx.motion->snap_spring(width_spring_id, target_size);
    }
  }
  float anim_size = std::clamp(ctx.spring_px(width_spring_id, target_size, kSpringResize, true), min_s, max_s);

  auto compute_div_x = [&spec](float sz) noexcept -> float {
    return spec.anchor_right ? std::round(spec.bounds.x + spec.bounds.w - sz) : std::round(spec.bounds.x + sz);
  };

  float div_x = compute_div_x(anim_size);
  const Rect gutter{div_x - 4.5F, spec.bounds.y, 9.0F, spec.bounds.h};
  bool dragging = interactive && (ctx.active_drag_id == spec.id);
  const bool hovered = interactive && spec.bounds.h > 0.0F && ctx.is_hovered(gutter);

  if (interactive) {
    if (ctx.double_clicked && hovered && !ctx.input_blocked) {
      if (std::abs(stored_size - def_s) > 0.5F) {
        stored_size = def_s;
        res.changed = true;
      }
      ctx.active_drag_id = 0ULL;
      dragging = false;
      res.reset_triggered = true;
      ctx.request_frame(FrameDemand::active);
    } else if (dragging) {
      if (ctx.mouse_down) {
        const float raw =
            spec.anchor_right ? ((spec.bounds.x + spec.bounds.w) - ctx.mouse_x) : (ctx.mouse_x - spec.bounds.x);
        const float next_s = std::clamp(raw, min_s, max_s);
        if (std::abs(next_s - stored_size) > 0.01F) {
          stored_size = next_s;
          res.changed = true;
        }
        if (ctx.motion != nullptr) {
          ctx.motion->snap_spring(width_spring_id, next_s);
        }
        anim_size = next_s;
        div_x = compute_div_x(anim_size);
        ctx.desired_cursor = CursorKind::ew_resize;
        ctx.request_frame(FrameDemand::active);
      } else {
        ctx.active_drag_id = 0ULL;
        dragging = false;
        res.drag_ended = true;
      }
    } else if (ctx.can_begin_drag() && hovered) {
      ctx.active_drag_id = spec.id;
      dragging = true;
      ctx.desired_cursor = CursorKind::ew_resize;
      ctx.request_frame(FrameDemand::active);
    }
  } else if (ctx.active_drag_id == spec.id) {
    ctx.active_drag_id = 0ULL;
    dragging = false;
  }

  res.divider_x = div_x;
  res.size = anim_size;
  res.hovered = hovered;
  res.dragging = dragging;
  return res;
}

void draw_vertical_splitter(UiCtx& ctx,
                            const VerticalSplitterSpec& spec,
                            const VerticalSplitterResult& res,
                            bool interactive) {
  if (spec.bounds.h <= 1.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float x = std::round(res.divider_x);
  const float y = spec.bounds.y;
  const float h = spec.bounds.h;

  // Hover-intent dwell (~65ms) prevents casual pointer travel from flashing the grip while drag engages immediately.
  const float hover_dwell =
      ctx.dwell(widget_id("splitter.dwell", spec.id), interactive && res.hovered && !res.dragging, 0.08F);
  const bool intent_hovered = interactive && res.hovered && hover_dwell >= 0.065F;
  const bool engaged = res.dragging || intent_hovered;

  const std::uint64_t act_id = widget_id("splitter.act", spec.id);
  const std::uint64_t drg_id = widget_id("splitter.drg", spec.id);
  const std::uint64_t grip_y_id = widget_id("splitter.grip_y", spec.id);

  const float prev_act = (ctx.motion != nullptr) ? ctx.motion->peek_smooth(act_id).value_or(0.0F) : 0.0F;
  const float act_t = ctx.smooth(act_id, engaged ? 1.0F : 0.0F, engaged ? 22.0F : 16.0F);
  const float drg_t = ctx.smooth(drg_id, res.dragging ? 1.0F : 0.0F, 24.0F);

  const float pad_y = std::min(36.0F, h * 0.25F);
  const bool pointer_in_y = (ctx.mouse_y >= y && ctx.mouse_y <= y + h);
  const float target_cy = pointer_in_y ? std::clamp(ctx.mouse_y, y + pad_y, y + h - pad_y) : (y + h * 0.5F);
  if (engaged && prev_act < 0.04F && ctx.motion != nullptr) {
    ctx.motion->snap_spring(grip_y_id, target_cy);
  }
  const float grip_cy = ctx.spring(grip_y_id, target_cy, kSpringCrisp, true);

  if (act_t > 0.02F && h >= 48.0F) {
    const float grip_w = 3.0F + 1.5F * drg_t;
    const float grip_h = (28.0F + 16.0F * drg_t) * (0.72F + 0.28F * act_t);
    const float grip_x = (x + 0.5F) - grip_w * 0.5F;
    const float grip_y = grip_cy - grip_h * 0.5F;
    const Rect pill{grip_x, grip_y, grip_w, grip_h};
    const Color pill_col = lerp_color(th.accent, th.accent_hover, drg_t).with_alpha(act_t * (0.76F + 0.22F * drg_t));
    ctx.dl.rect(pill, grip_w * 0.5F, pill_col);
  }

  if (interactive) {
    const Rect gutter{x - 4.0F, y, 9.0F, h};
    if (res.hovered && !res.dragging) {
      ctx.set_tooltip(Rect{x - 4.0F, target_cy - 14.0F, 9.0F, 28.0F}, "Drag to resize · Double-click to reset");
    }
    ctx.add_hit(gutter, {}, CursorKind::ew_resize);
  }
}

void draw_scrollbar(UiCtx& ctx, Rect viewport, ScrollState& state, std::uint64_t id) {
  if (!state.can_scroll() || viewport.w <= 14.0F || viewport.h <= 24.0F) {
    if (ctx.active_drag_id == id) {
      ctx.active_drag_id = 0ULL;
    }
    return;
  }

  constexpr float kMarginY = 6.0F;
  constexpr float kHitWidth = 12.0F;
  const float track_y = viewport.y + kMarginY;
  const float track_h = viewport.h - kMarginY * 2.0F;
  if (track_h < 12.0F) {
    if (ctx.active_drag_id == id) {
      ctx.active_drag_id = 0ULL;
    }
    return;
  }
  const float content_h = viewport.h + state.max_y;
  const float max_thumb_h = track_h * 0.85F;
  const float min_thumb_h = std::min(28.0F, max_thumb_h);
  const float thumb_h = std::clamp((viewport.h / content_h) * track_h, min_thumb_h, max_thumb_h);
  const float travel = track_h - thumb_h;

  const Rect hit_rect{viewport.x + viewport.w - kHitWidth, track_y, kHitWidth, track_h};
  const bool hovered = ctx.is_hovered(hit_rect);
  bool dragging = (ctx.active_drag_id == id);

  if (dragging) {
    if (ctx.mouse_down) {
      const float dy = ctx.mouse_y - ctx.drag_anchor_y;
      const float next_scroll =
          (travel > 0.5F) ? std::clamp(ctx.drag_initial_scroll + (dy / travel) * state.max_y, 0.0F, state.max_y)
                          : state.scroll_y;
      state.target_y = next_scroll;
      state.scroll_y = next_scroll;
      state.velocity_y = 0.0F;
      state.pinned_to_bottom = state.is_at_bottom(4.0F);
      ctx.desired_cursor = CursorKind::pointer;
    } else {
      ctx.active_drag_id = 0ULL;
      dragging = false;
    }
  } else if (ctx.can_begin_drag() && hovered && travel > 0.5F) {
    const float current_t = std::clamp(state.scroll_y / state.max_y, 0.0F, 1.0F);
    const float current_thumb_y = track_y + current_t * travel;
    if (ctx.mouse_y < current_thumb_y || ctx.mouse_y > current_thumb_y + thumb_h) {
      const float target_t = std::clamp((ctx.mouse_y - track_y - thumb_h * 0.5F) / travel, 0.0F, 1.0F);
      state.scroll_to(target_t * state.max_y, true);
    }
    ctx.active_drag_id = id;
    ctx.drag_anchor_y = ctx.mouse_y;
    ctx.drag_initial_scroll = state.scroll_y;
    ctx.desired_cursor = CursorKind::pointer;
    dragging = true;
  }

  const float target_alpha = (hovered || dragging) ? 1.0F : 0.0F;
  if (ctx.motion != nullptr) {
    state.hover_alpha = ctx.smooth(widget_id("scrollbar.hover", id), target_alpha, 16.0F, true);
  } else {
    const float smooth = 1.0F - std::exp(-std::clamp(ctx.dt_sec, 0.0F, 0.05F) * 16.0F);
    state.hover_alpha += (target_alpha - state.hover_alpha) * smooth;
    if (std::abs(target_alpha - state.hover_alpha) < 0.001F) {
      state.hover_alpha = target_alpha;
    } else {
      ctx.request_frame(FrameDemand::active);
    }
  }

  const float thumb_w = 4.0F + state.hover_alpha * 3.0F;
  const float ratio = std::clamp(state.scroll_y / state.max_y, 0.0F, 1.0F);
  const float thumb_y = track_y + ratio * travel;
  const float thumb_x = viewport.x + viewport.w - thumb_w - 3.0F;
  const Color thumb_col = lerp_color(ctx.theme.scrollbar, ctx.theme.scrollbar_hover, state.hover_alpha);

  ctx.dl.rect(Rect{thumb_x, thumb_y, thumb_w, thumb_h}, thumb_w * 0.5F, thumb_col);

  if (hovered || dragging) {
    ctx.add_hit(hit_rect, {}, CursorKind::pointer);
  }
}

void draw_empty_state(UiCtx& ctx, Rect rect, IconKind icon, std::string_view title, std::string_view subtitle) {
  if (rect.w < 64.0F || rect.h < 48.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool compact = rect.h < 120.0F || rect.w < 220.0F;
  const float badge_sz = compact ? 30.0F : 38.0F;
  const bool has_sub = !subtitle.empty() && rect.h >= 88.0F;
  const float block_h = badge_sz + 10.0F + 20.0F + (has_sub ? 20.0F : 0.0F);
  const float top_y = std::round(rect.y + std::max(10.0F, (rect.h - block_h) * 0.45F));
  const float cx = std::round(rect.center_x());

  const Rect badge{cx - badge_sz * 0.5F, top_y, badge_sz, badge_sz};
  ctx.dl.rect(badge, badge_sz * 0.5F, th.fill(1.15F));
  ctx.dl.icon(icon, badge.center_x(), badge.center_y(), compact ? 14.0F : 17.0F, th.muted);

  const float max_w = std::max(40.0F, rect.w - 32.0F);
  const float tw = std::min(max_w, ctx.atlas.measure_text(title, type::ui, FontStyle::medium));
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       cx - tw * 0.5F,
                       top_y + badge_sz + 10.0F,
                       20.0F,
                       title,
                       type::ui,
                       th.subtext,
                       FontStyle::medium,
                       max_w,
                       true);

  if (has_sub) {
    const float sw = std::min(max_w, ctx.atlas.measure_text(subtitle, type::label, FontStyle::regular));
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         cx - sw * 0.5F,
                         top_y + badge_sz + 30.0F,
                         18.0F,
                         subtitle,
                         type::label,
                         th.muted,
                         FontStyle::regular,
                         max_w,
                         true);
  }
}

void draw_card(UiCtx& ctx, Rect rect, float radius, bool elevated) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  ctx.dl.rect(rect, radius, elevated ? th.raised : th.panel, th.line_soft, 1.0F);
}

void draw_section_header(UiCtx& ctx,
                         Rect rect,
                         std::string_view title,
                         bool collapsible,
                         bool expanded,
                         std::function<void()> on_toggle) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = collapsible && ctx.is_hovered(rect);
  const float hover_t = collapsible ? ctx.smooth(hash_mix(fallback_pos_id("sec_hdr", rect.x, rect.y), widget_id(title)),
                                                 hovered ? 1.0F : 0.0F,
                                                 18.0F)
                                    : 0.0F;
  if (hover_t > 0.005F) {
    ctx.dl.rect(rect, 6.0F, th.hover.with_alpha(0.60F * hover_t));
  }

  const Color fg = lerp_color(th.muted, th.subtext, hover_t);
  float tx = rect.x + 2.0F;
  if (collapsible) {
    ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right, rect.x + 9.0F, rect.center_y(), 10.5F, fg);
    tx = rect.x + 20.0F;
    ctx.add_hit(rect, std::move(on_toggle), CursorKind::pointer);
  }
  const float max_w = std::max(0.0F, rect.x + rect.w - tx - 4.0F);
  draw_text_centered_y(ctx.dl, ctx.atlas, tx, rect.y, rect.h, title, type::label, fg, FontStyle::medium, max_w, true);
}

void draw_settings_row(UiCtx& ctx,
                       float x,
                       float& y,
                       float w,
                       std::string_view title,
                       std::string_view description,
                       float control_w,
                       const std::function<void(Rect control_rect)>& draw_control,
                       float highlight_alpha,
                       bool bottom_divider) {
  const Theme& th = ctx.theme;
  const bool has_desc = !description.empty();
  // Stack wide controls below the description on narrow windows so labels do not starve.
  const bool stacked = draw_control && control_w > 110.0F && (w - control_w - 16.0F) < 185.0F;
  const float row_h = stacked ? (has_desc ? 96.0F : 76.0F) : (has_desc ? 60.0F : 48.0F);

  if (highlight_alpha > 0.01F) {
    const Rect flash{x - 10.0F, y + 3.0F, w + 20.0F, row_h - 6.0F};
    ctx.dl.rect(flash, 8.0F, th.accent.with_alpha(0.14F * highlight_alpha));
  }

  if (stacked) {
    if (has_desc) {
      draw_text_ellipsis(ctx.dl, ctx.atlas, x, y + 10.0F, w, title, type::ui, th.text, FontStyle::medium);
      draw_text_ellipsis(ctx.dl, ctx.atlas, x, y + 30.0F, w, description, type::label, th.muted, FontStyle::regular);
      const Rect ctrl_rect{x, y + 52.0F, std::min(control_w, w), 34.0F};
      draw_control(ctrl_rect);
    } else {
      draw_text_ellipsis(ctx.dl, ctx.atlas, x, y + 10.0F, w, title, type::ui, th.text, FontStyle::medium);
      const Rect ctrl_rect{x, y + 34.0F, std::min(control_w, w), 34.0F};
      draw_control(ctrl_rect);
    }
  } else {
    const float clamped_ctrl_w = std::clamp(control_w, 0.0F, std::max(0.0F, w - 120.0F));
    const float text_w = std::max(60.0F, w - clamped_ctrl_w - 16.0F);

    if (has_desc) {
      draw_text_ellipsis(ctx.dl, ctx.atlas, x, y + 11.0F, text_w, title, type::ui, th.text, FontStyle::medium);
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         x,
                         y + 32.0F,
                         text_w,
                         description,
                         type::label,
                         th.muted,
                         FontStyle::regular);
    } else {
      draw_text_centered_y(ctx.dl, ctx.atlas, x, y, row_h, title, type::ui, th.text, FontStyle::medium, text_w, true);
    }

    if (draw_control && clamped_ctrl_w > 0.0F) {
      const Rect ctrl_rect{x + w - clamped_ctrl_w, y, clamped_ctrl_w, row_h};
      draw_control(ctrl_rect);
    }
  }

  y += row_h;
  if (bottom_divider) {
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }
}

}  // namespace orangutan::vkui
