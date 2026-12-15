#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

constexpr float kPi = 3.14159265F;

[[nodiscard]] Color status_color(const Theme& theme, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return theme.green;
    case AgentOnlineStatus::working:
      return theme.accent;
    case AgentOnlineStatus::waiting:
      return theme.amber;
    case AgentOnlineStatus::idle:
      return theme.muted;
  }
  return theme.muted;
}

[[nodiscard]] constexpr std::uint64_t hash_mix(std::uint64_t seed, std::uint64_t value) noexcept {
  seed ^= value + 0x9E3779B97F4A7C15ULL + (seed << 6U) + (seed >> 2U);
  return seed == 0ULL ? 1ULL : seed;
}

[[nodiscard]] std::uint64_t fallback_pos_id(std::string_view tag, float x, float y) noexcept {
  const auto qx = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(x * 0.25F)));
  const auto qy = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(y * 0.25F)));
  return hash_mix(hash_mix(widget_id(tag), qx), qy);
}

[[nodiscard]] std::uint64_t segmented_control_id(std::span<const std::string_view> labels) noexcept {
  std::uint64_t hash = widget_id("segmented_control");
  for (const std::string_view lbl : labels) {
    for (const char ch : lbl) {
      hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
      hash *= 1099511628211ULL;
    }
    hash ^= 0x1FULL;
    hash *= 1099511628211ULL;
  }
  return hash == 0ULL ? 1ULL : hash;
}

[[nodiscard]] std::size_t find_caret_line(const std::vector<WrappedLine>& lines, std::size_t caret_byte) noexcept {
  if (lines.empty()) {
    return 0;
  }
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const bool next_starts_here = (i + 1 < lines.size() && caret_byte >= lines[i + 1].byte_start);
    if (caret_byte >= lines[i].byte_start && caret_byte <= lines[i].byte_end && !next_starts_here) {
      return i;
    }
  }
  return lines.size() - 1U;
}

}  // namespace

// ---------------------------------------------------------------------------
// ScrollState
// ---------------------------------------------------------------------------

void ScrollState::set_bounds(float content_height, float viewport_height) noexcept {
  const bool viewport_resized = (last_viewport_h > 0.5F && std::abs(viewport_height - last_viewport_h) > 0.5F);
  last_viewport_h = viewport_height;
  const float prev_max = max_y;
  const float next_max = std::max(0.0F, content_height - viewport_height);
  max_y = next_max;
  if (pinned_to_bottom) {
    target_y = max_y;
    // Snap immediately on first layout, when shrinking, or during viewport resize;
    // ease smoothly only when content grows at a steady viewport (e.g. live streaming).
    if ((prev_max <= 0.5F && scroll_y <= 0.5F) || max_y < scroll_y || viewport_resized) {
      scroll_y = max_y;
      velocity_y = 0.0F;
    }
  } else {
    target_y = std::clamp(target_y, 0.0F, max_y);
    const float clamped = std::clamp(scroll_y, 0.0F, max_y);
    if (clamped != scroll_y) {
      scroll_y = clamped;
      velocity_y = 0.0F;
    }
  }
}

void ScrollState::scroll_by(float delta_y) noexcept {
  target_y = std::clamp(target_y + delta_y, 0.0F, max_y);
  if (delta_y < -0.5F) {
    pinned_to_bottom = false;
  } else if (max_y > 0.5F && target_y >= max_y - 4.0F) {
    pinned_to_bottom = true;
  }
}

void ScrollState::scroll_to(float y, bool immediate) noexcept {
  target_y = std::clamp(y, 0.0F, max_y);
  if (immediate) {
    scroll_y = target_y;
    velocity_y = 0.0F;
  }
  pinned_to_bottom = (max_y > 0.5F && target_y >= max_y - 4.0F);
}

void ScrollState::scroll_to_bottom(bool immediate) noexcept {
  pinned_to_bottom = true;
  target_y = max_y;
  if (immediate) {
    scroll_y = max_y;
    velocity_y = 0.0F;
  }
}

void ScrollState::step(float dt_sec) noexcept {
  if (!(dt_sec > 0.0F) || !std::isfinite(dt_sec)) {
    return;
  }
  Spring1D spring{
      .value = scroll_y,
      .velocity = velocity_y,
      .target = target_y,
      .initialized = true,
  };
  spring.step(dt_sec, kSpringCrisp);
  scroll_y = spring.value;
  velocity_y = spring.velocity;

  if (std::abs(target_y - scroll_y) < 0.25F && std::abs(velocity_y) < 2.0F) {
    scroll_y = target_y;
    velocity_y = 0.0F;
  }

  if (scroll_y <= 0.0F) {
    scroll_y = 0.0F;
    if (velocity_y < 0.0F) {
      velocity_y = 0.0F;
    }
  } else if (scroll_y >= max_y) {
    scroll_y = max_y;
    if (velocity_y > 0.0F) {
      velocity_y = 0.0F;
    }
  }
}

bool ScrollState::is_at_bottom(float tolerance) const noexcept {
  return max_y <= 0.5F || scroll_y >= max_y - tolerance;
}

bool ScrollState::is_animating() const noexcept {
  return std::abs(target_y - scroll_y) > 0.25F || std::abs(velocity_y) > 2.0F;
}

// ---------------------------------------------------------------------------
// UiCtx
// ---------------------------------------------------------------------------

void UiCtx::push_clip(Rect r) {
  clip_stack.push_back(intersect_rect(current_clip(), r));
  dl.push_clip(r);
}

void UiCtx::pop_clip() {
  if (!clip_stack.empty()) {
    clip_stack.pop_back();
  }
  dl.pop_clip();
}

Rect UiCtx::current_clip() const noexcept {
  return clip_stack.empty() ? Rect{0.0F, 0.0F, logical_w, logical_h} : clip_stack.back();
}

bool UiCtx::is_hovered(Rect r) const noexcept {
  const Rect clipped = intersect_rect(r, current_clip());
  return clipped.w > 0.0F && clipped.h > 0.0F && clipped.contains(mouse_x, mouse_y);
}

void UiCtx::add_hit(Rect r, std::function<void()> on_click, CursorKind cursor) {
  const Rect clipped = intersect_rect(r, current_clip());
  if (clipped.w <= 0.0F || clipped.h <= 0.0F) {
    return;
  }
  hits.push_back(HitTarget{
      .rect = clipped,
      .on_click = std::move(on_click),
      .cursor = cursor,
  });
  if (active_drag_id == 0ULL && clipped.contains(mouse_x, mouse_y)) {
    desired_cursor = cursor;
  }
}

bool UiCtx::dispatch_click(float x, float y) {
  for (auto& hit : std::views::reverse(hits)) {
    if (hit.rect.contains(x, y)) {
      if (hit.on_click) {
        hit.on_click();
      }
      return true;
    }
  }
  return false;
}

void UiCtx::register_scroll_region(Rect viewport, float* scroll_y, float max_scroll) {
  if (scroll_y == nullptr) {
    return;
  }
  const Rect clipped = intersect_rect(viewport, current_clip());
  if (clipped.w <= 0.0F || clipped.h <= 0.0F) {
    return;
  }
  scroll_regions.push_back(ScrollRegion{
      .viewport = clipped,
      .raw_scroll_y = scroll_y,
      .raw_max_scroll = std::max(0.0F, max_scroll),
      .state = nullptr,
  });
}

void UiCtx::register_scroll_region(Rect viewport, ScrollState* state) {
  if (state == nullptr) {
    return;
  }
  if (state->is_animating()) {
    request_frame(FrameDemand::active);
  }
  const Rect clipped = intersect_rect(viewport, current_clip());
  if (clipped.w <= 0.0F || clipped.h <= 0.0F) {
    return;
  }
  scroll_regions.push_back(ScrollRegion{
      .viewport = clipped,
      .raw_scroll_y = nullptr,
      .raw_max_scroll = 0.0F,
      .state = state,
  });
}

bool UiCtx::dispatch_wheel(float x, float y, float delta_y, float step_px) {
  if (std::abs(delta_y) < 1e-4F) {
    return false;
  }
  for (auto& region : std::views::reverse(scroll_regions)) {
    if (!region.viewport.contains(x, y)) {
      continue;
    }
    if (region.state != nullptr) {
      if (!region.state->can_scroll()) {
        continue;
      }
      region.state->scroll_by(-delta_y * step_px);
      return true;
    }
    if (region.raw_scroll_y != nullptr) {
      if (region.raw_max_scroll <= 0.5F) {
        continue;
      }
      *region.raw_scroll_y = std::clamp(*region.raw_scroll_y - delta_y * step_px, 0.0F, region.raw_max_scroll);
      return true;
    }
  }
  return false;
}

bool UiCtx::dispatch_wheel(float step_px) {
  return dispatch_wheel(mouse_x, mouse_y, wheel_dy, step_px);
}

void UiCtx::set_tooltip(Rect anchor, std::string text) {
  if (!text.empty()) {
    pending_tooltip = TooltipRequest{.anchor = anchor, .text = std::move(text)};
  }
}

void UiCtx::show_toast(std::string text, float duration_sec) {
  if (on_show_toast) {
    on_show_toast(text);
  }
  toast_text = std::move(text);
  toast_timer = std::max(duration_sec, 0.5F);
}

void UiCtx::copy_text(std::string_view text) {
  if (on_copy_text) {
    on_copy_text(text);
  }
}

void UiCtx::open_url(std::string_view url) {
  if (on_open_url) {
    on_open_url(url);
  }
}

// ---------------------------------------------------------------------------
// Shared Elevated Surfaces & Draggable Vertical Splitters
// ---------------------------------------------------------------------------

ContentColumn smooth_content_column(UiCtx& ctx,
                                    std::uint64_t id,
                                    Rect pane,
                                    float max_w,
                                    float min_pad,
                                    float max_pad,
                                    float scrollbar_reserve) noexcept {
  ContentColumn col = compute_content_column(pane, max_w, min_pad, max_pad, scrollbar_reserve);
  const float usable_w = std::max(0.0F, pane.w - scrollbar_reserve);
  const float min_x = pane.x + col.pad_x;
  const float max_x = std::max(min_x, pane.x + usable_w - col.pad_x - col.w);
  const float anim_x = ctx.spring_px(id, col.x, kSpringResize, true);
  col.x = std::round(std::clamp(anim_x, min_x, max_x));
  return col;
}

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
  Color default_border = th.line;
  float hl_scale = 0.0F;

  switch (tier) {
    case ElevationTier::card:
      default_fill = th.surface;
      default_border = th.line;
      hl_scale = th.dark ? 0.55F : 0.0F;
      ctx.dl.shadow(rect, radius, 6.0F, 1.5F, th.shadow.with_alpha(th.dark ? 0.22F : 0.045F));
      break;

    case ElevationTier::popover:
      default_fill = th.raised;
      default_border = th.line_strong;
      hl_scale = th.dark ? 1.0F : 0.45F;
      ctx.dl.shadow(rect, radius, 18.0F, 6.0F, th.shadow_strong.with_alpha(th.dark ? 0.46F : 0.12F));
      ctx.dl.shadow(rect, radius, 4.0F, 1.5F, th.shadow.with_alpha(th.dark ? 0.34F : 0.065F));
      break;

    case ElevationTier::modal:
      default_fill = th.bg;
      default_border = th.line_strong;
      hl_scale = th.dark ? 1.0F : 0.55F;
      ctx.dl.shadow(rect, radius, 30.0F, 12.0F, th.shadow_strong.with_alpha(th.dark ? 0.56F : 0.16F));
      ctx.dl.shadow(rect, radius, 6.0F, 2.0F, th.shadow.with_alpha(th.dark ? 0.38F : 0.08F));
      break;

    case ElevationTier::toast:
      default_fill = th.raised;
      default_border = th.accent_line;
      hl_scale = th.dark ? 0.85F : 0.40F;
      ctx.dl.shadow(rect, radius, 14.0F, 4.0F, th.shadow_strong.with_alpha(th.dark ? 0.38F : 0.10F));
      ctx.dl.shadow(rect, radius, 3.5F, 1.0F, th.shadow.with_alpha(th.dark ? 0.28F : 0.055F));
      break;
  }

  const Color fill = fill_override.value_or(default_fill);
  const Color border = border_override.value_or(default_border);
  ctx.dl.rect(rect, radius, fill, border, 1.0F);

  if (hl_scale > 0.01F && rect.w > radius * 2.0F + 6.0F && rect.h > 4.0F) {
    const float inset = std::min(radius, rect.w * 0.35F);
    const Color hl = th.top_highlight.with_alpha(th.top_highlight.a * hl_scale);
    ctx.dl.divider(std::round(rect.x + inset), std::round(rect.y + 1.0F), std::max(0.0F, rect.w - inset * 2.0F), hl, 1.0F);
  }
}

VerticalSplitterResult begin_vertical_splitter(UiCtx& ctx,
                                               const VerticalSplitterSpec& spec,
                                               float& stored_size,
                                               bool interactive) {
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
    if (ctx.double_clicked && hovered) {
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
    } else if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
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

  // Hover-intent dwell (~65ms) keeps casual pointer travel calm while drag engages instantaneously.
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

  // Soft 3px symmetric accent halo centered on [x, x+1] when engaged.
  if (act_t > 0.01F) {
    const float halo_a = act_t * (th.dark ? (0.14F + 0.14F * drg_t) : (0.10F + 0.12F * drg_t));
    ctx.dl.rect(Rect{x - 1.0F, y, 3.0F, h}, 0.0F, th.accent.with_alpha(halo_a));
  }

  // Always-crisp pixel-aligned 1px architectural hairline.
  const Color seam_col = lerp_color(th.line, th.accent, act_t * (0.58F + 0.42F * drg_t));
  ctx.dl.vdivider(x, y, h, seam_col, 1.0F);

  // Minimal rounded grip capsule centered on the seam, softly tracking cursor Y inside the pane.
  const float pad_y = std::min(36.0F, h * 0.25F);
  const bool pointer_in_y = (ctx.mouse_y >= y && ctx.mouse_y <= y + h);
  const float target_cy = pointer_in_y ? std::clamp(ctx.mouse_y, y + pad_y, y + h - pad_y) : (y + h * 0.5F);
  if (engaged && prev_act < 0.04F && ctx.motion != nullptr) {
    ctx.motion->snap_spring(grip_y_id, target_cy);
  }
  const float grip_cy = ctx.spring(grip_y_id, target_cy, kSpringCrisp, true);

  if (act_t > 0.02F && h >= 48.0F) {
    const float grip_w = 3.0F + 2.0F * drg_t;  // 3px hovered -> 5px dragged (symmetric around x+0.5)
    const float grip_h = (26.0F + 14.0F * drg_t) * (0.72F + 0.28F * act_t);
    const float grip_x = (x + 0.5F) - grip_w * 0.5F;
    const float grip_y = grip_cy - grip_h * 0.5F;
    const Rect pill{grip_x, grip_y, grip_w, grip_h};
    const Color pill_col = lerp_color(th.accent, th.accent_hover, drg_t).with_alpha(act_t * (0.86F + 0.14F * drg_t));
    ctx.dl.rect(pill, grip_w * 0.5F, pill_col);

    if (drg_t > 0.05F) {
      const float core_h = std::max(8.0F, grip_h - 14.0F);
      ctx.dl.rect(Rect{x, grip_cy - core_h * 0.5F, 1.0F, core_h}, 0.5F, th.on_accent.with_alpha(0.42F * drg_t));
    }
  }

  if (interactive) {
    const Rect gutter{x - 4.0F, y, 9.0F, h};
    if (res.hovered && !res.dragging) {
      ctx.set_tooltip(Rect{x - 4.0F, target_cy - 14.0F, 9.0F, 28.0F}, "Drag to resize · Double-click to reset");
    }
    ctx.add_hit(gutter, {}, CursorKind::ew_resize);
  }
}

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------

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
  const float track_h = std::max(28.0F, viewport.h - kMarginY * 2.0F);
  const float content_h = viewport.h + state.max_y;
  const float thumb_h = std::clamp((viewport.h / content_h) * track_h, 28.0F, track_h);
  const float travel = std::max(1.0F, track_h - thumb_h);

  const Rect hit_rect{viewport.x + viewport.w - kHitWidth, track_y, kHitWidth, track_h};
  const bool hovered = ctx.is_hovered(hit_rect);
  bool dragging = (ctx.active_drag_id == id);

  if (dragging) {
    if (ctx.mouse_down) {
      const float dy = ctx.mouse_y - ctx.drag_anchor_y;
      const float next_scroll = std::clamp(ctx.drag_initial_scroll + (dy / travel) * state.max_y, 0.0F, state.max_y);
      state.target_y = next_scroll;
      state.scroll_y = next_scroll;
      state.velocity_y = 0.0F;
      state.pinned_to_bottom = state.is_at_bottom(4.0F);
      ctx.desired_cursor = CursorKind::pointer;
    } else {
      ctx.active_drag_id = 0ULL;
      dragging = false;
    }
  } else if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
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
  const float smooth = 1.0F - std::exp(-std::clamp(ctx.dt_sec, 0.0F, 0.05F) * 16.0F);
  state.hover_alpha += (target_alpha - state.hover_alpha) * smooth;
  if (std::abs(target_alpha - state.hover_alpha) < 0.001F) {
    state.hover_alpha = target_alpha;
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

void draw_button(UiCtx& ctx,
                 Rect rect,
                 std::string_view label,
                 ButtonVariant variant,
                 std::function<void()> on_click,
                 std::optional<IconKind> icon,
                 bool enabled,
                 std::uint64_t id) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = enabled && ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;

  std::uint64_t base_id = id;
  if (base_id == 0ULL) {
    base_id = fallback_pos_id("button", rect.center_x(), rect.center_y());
    base_id = hash_mix(base_id, widget_id(label));
    base_id = hash_mix(base_id, static_cast<std::uint64_t>(variant));
    if (icon.has_value()) {
      base_id = hash_mix(base_id, static_cast<std::uint64_t>(*icon) + 1ULL);
    }
  }
  const float hover_t = enabled ? ctx.smooth(hash_mix(base_id, 1ULL), hovered ? 1.0F : 0.0F, 18.0F) : 0.0F;
  const float press_t = enabled ? ctx.smooth(hash_mix(base_id, 2ULL), pressed ? 1.0F : 0.0F, 28.0F) : 0.0F;
  const float active_t = std::max(hover_t, press_t);

  Color bg{0.0F, 0.0F, 0.0F, 0.0F};
  Color border{0.0F, 0.0F, 0.0F, 0.0F};
  Color fg = th.text;
  float border_w = 0.0F;
  FontStyle style = FontStyle::medium;

  switch (variant) {
    case ButtonVariant::primary: {
      const Color bg_hover = lerp_color(th.accent, th.accent_hover, hover_t);
      const Color bg_press = lerp_color(th.accent_hover, th.text, 0.10F);
      bg = lerp_color(bg_hover, bg_press, press_t);
      fg = th.on_accent;
      style = FontStyle::semibold;
      break;
    }

    case ButtonVariant::secondary:
      bg = lerp_color(lerp_color(th.surface, th.hover, hover_t), th.panel, press_t);
      border = lerp_color(th.line, th.line_strong, active_t);
      border_w = 1.0F;
      fg = th.text;
      style = FontStyle::medium;
      break;

    case ButtonVariant::ghost:
      bg = lerp_color(lerp_color(th.hover.with_alpha(0.0F), th.hover, hover_t), th.panel, press_t);
      fg = lerp_color(th.subtext, th.text, active_t);
      style = FontStyle::medium;
      break;

    case ButtonVariant::danger: {
      const Color bg_hover = lerp_color(th.red_soft, th.red, hover_t);
      const Color bg_press = lerp_color(th.red, th.text, 0.12F);
      bg = lerp_color(bg_hover, bg_press, press_t);
      border = th.red.with_alpha(0.32F * (1.0F - active_t));
      border_w = border.a > 0.01F ? 1.0F : 0.0F;
      fg = lerp_color(th.red, th.on_accent, active_t);
      style = FontStyle::semibold;
      break;
    }

    case ButtonVariant::subtle:
      bg = lerp_color(lerp_color(th.panel, th.hover, hover_t), th.line_soft, press_t);
      fg = th.text;
      style = FontStyle::medium;
      break;
  }

  const float inset_px = 0.5F * press_t;
  const Rect draw_rect = inset_px > 0.01F ? rect.inset(inset_px, inset_px) : rect;
  const float radius = std::min(8.0F, draw_rect.h * 0.5F);
  const float prev_opacity = ctx.dl.opacity();
  if (!enabled) {
    ctx.dl.set_opacity(prev_opacity * 0.45F);
  }

  if (bg.a > 0.005F || border_w > 0.0F) {
    ctx.dl.rect(draw_rect, radius, bg, border, border_w);
  }

  const float font_size = rect.h <= 28.0F ? type::label : type::ui;
  const float icon_size = rect.h <= 28.0F ? 13.0F : 14.5F;
  const float pad_x = label.empty() ? 0.0F : 10.0F;
  const float gap = (!label.empty() && icon.has_value()) ? 6.0F : 0.0F;
  const float icon_w = icon.has_value() ? icon_size : 0.0F;
  const float max_content_w = std::max(0.0F, draw_rect.w - pad_x * 2.0F);
  const float text_w = label.empty() ? 0.0F
                                     : std::min(ctx.atlas.measure_text(label, font_size, style),
                                                std::max(0.0F, max_content_w - icon_w - gap));
  const float group_w = icon_w + gap + text_w;
  float x = draw_rect.x + std::max(pad_x, (draw_rect.w - group_w) * 0.5F);

  if (icon.has_value()) {
    ctx.dl.icon(*icon, x + icon_size * 0.5F, draw_rect.center_y(), icon_size, fg);
    x += icon_size + gap;
  }
  if (!label.empty() && max_content_w > icon_w + gap) {
    const float avail_text_w = std::max(0.0F, draw_rect.x + draw_rect.w - pad_x - x);
    ctx.atlas
        .draw_text_centered_y(ctx.dl, x, draw_rect.y, draw_rect.h, label, font_size, fg, style, avail_text_w, true);
  }

  if (!enabled) {
    ctx.dl.set_opacity(prev_opacity);
  } else {
    ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
  }
}

void draw_icon_button(UiCtx& ctx,
                      Rect rect,
                      IconKind icon,
                      std::function<void()> on_click,
                      std::string_view tooltip,
                      bool active,
                      float icon_size,
                      float radius,
                      std::uint64_t id,
                      IconButtonVariant variant) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;

  std::uint64_t base_id = id;
  if (base_id == 0ULL) {
    base_id = fallback_pos_id("icon_btn", rect.center_x(), rect.center_y());
    base_id = hash_mix(base_id, static_cast<std::uint64_t>(icon) + 1ULL);
    if (!tooltip.empty()) {
      base_id = hash_mix(base_id, widget_id(tooltip));
    }
  }
  const float hover_t = ctx.smooth(hash_mix(base_id, 1ULL), hovered ? 1.0F : 0.0F, 20.0F);
  const float press_t = ctx.smooth(hash_mix(base_id, 2ULL), pressed ? 1.0F : 0.0F, 28.0F);
  const float active_t = ctx.smooth(hash_mix(base_id, 3ULL), active ? 1.0F : 0.0F, 20.0F);

  const float inset_px = 0.5F * press_t;
  const Rect draw_rect = inset_px > 0.01F ? rect.inset(inset_px, inset_px) : rect;
  const float r = (variant == IconButtonVariant::pill)
                      ? (std::min(draw_rect.w, draw_rect.h) * 0.5F)
                      : std::min(radius, std::min(draw_rect.w, draw_rect.h) * 0.5F);

  const Color rest_bg = (variant == IconButtonVariant::subtle) ? th.panel : th.hover.with_alpha(0.0F);
  const Color press_bg = th.dark ? th.hover : th.line_soft;
  const Color inactive_bg = lerp_color(lerp_color(rest_bg, th.hover, hover_t), press_bg, press_t);
  const Color active_bg = lerp_color(th.accent_soft, lerp_color(th.accent_soft, th.accent, 0.14F), press_t);
  const Color bg = lerp_color(inactive_bg, active_bg, active_t);
  const Color rest_border =
      (variant == IconButtonVariant::subtle) ? lerp_color(th.line_soft, th.line, hover_t) : Color{0.0F, 0.0F, 0.0F, 0.0F};
  const Color border = lerp_color(rest_border, th.accent_line.with_alpha(0.75F), active_t);
  const float border_w = border.a > 0.01F ? 1.0F : 0.0F;

  if (bg.a > 0.005F || border_w > 0.0F) {
    ctx.dl.rect(draw_rect, r, bg, border, border_w);
  }

  const Color idle_fg = lerp_color(th.subtext, th.text, std::max(hover_t, press_t));
  const Color fg = lerp_color(idle_fg, th.accent, active_t);
  const float drawn_icon_size = icon_size * (1.0F - 0.055F * press_t);
  ctx.dl.icon(icon, draw_rect.center_x(), draw_rect.center_y(), drawn_icon_size, fg);

  if (hovered && !tooltip.empty()) {
    ctx.set_tooltip(rect, std::string{tooltip});
  }
  ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
}

void draw_segmented_control(UiCtx& ctx,
                            Rect rect,
                            std::span<const std::string_view> labels,
                            int active_idx,
                            std::function<void(int)> on_change,
                            float font_size,
                            std::uint64_t id) {
  if (labels.empty() || rect.w <= 8.0F || rect.h <= 8.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float track_r = std::min(rect.h * 0.5F, kRadiusPill);
  ctx.dl.rect(rect,
              track_r,
              th.tab_track,
              th.dark ? th.line_soft : Color{0.0F, 0.0F, 0.0F, 0.0F},
              th.dark ? 1.0F : 0.0F);

  constexpr float kPad = 3.0F;
  const float inner_x = rect.x + kPad;
  const float inner_w = std::max(1.0F, rect.w - kPad * 2.0F);
  const float inner_h = std::max(1.0F, rect.h - kPad * 2.0F);
  const float seg_r = std::min(inner_h * 0.5F, concentric_radius(track_r, kPad));
  const std::uint64_t base_id = (id != 0ULL) ? id : segmented_control_id(labels);

  // Proportional sizing weighted by natural label width so mixed-length tabs (e.g. Handbook vs Files) breathe evenly.
  std::vector<float> text_widths;
  std::vector<float> weights;
  std::vector<Rect> seg_rects;
  std::vector<float> hover_ts;
  text_widths.reserve(labels.size());
  weights.reserve(labels.size());
  seg_rects.reserve(labels.size());
  hover_ts.reserve(labels.size());

  float weight_sum = 0.0F;
  for (const std::string_view lbl : labels) {
    const float tw = ctx.atlas.measure_text(lbl, font_size, FontStyle::semibold);
    text_widths.push_back(tw);
    const float w = tw + 14.0F;
    weights.push_back(w);
    weight_sum += w;
  }
  if (weight_sum <= 0.0F) {
    weight_sum = 1.0F;
  }

  float x = inner_x;
  for (std::size_t i = 0; i < labels.size(); ++i) {
    const float seg_w =
        (i + 1U == labels.size()) ? std::max(1.0F, rect.x + rect.w - kPad - x) : (inner_w * (weights[i] / weight_sum));
    seg_rects.push_back(Rect{x, rect.y + kPad, seg_w, inner_h});
    x += seg_w;
  }

  // Pass 1: Animated hover fills behind the sliding active pill.
  for (std::size_t i = 0; i < labels.size(); ++i) {
    const bool is_active = (static_cast<int>(i) == active_idx);
    const bool hovered = ctx.is_hovered(seg_rects[i]);
    const float hover_t = ctx.smooth(hash_mix(base_id, 100ULL + i), (!is_active && hovered) ? 1.0F : 0.0F, 18.0F);
    hover_ts.push_back(hover_t);
    if (hover_t > 0.005F) {
      ctx.dl.rect(seg_rects[i], seg_r, th.hover.with_alpha(0.65F * hover_t));
    }
  }

  // Pass 2: Spring-gliding active pill in track-local normalized coordinates (stays locked during resizes).
  if (active_idx >= 0 && static_cast<std::size_t>(active_idx) < seg_rects.size()) {
    const Rect& target_seg = seg_rects[static_cast<std::size_t>(active_idx)];
    const float target_norm_x = (target_seg.x - inner_x) / inner_w;
    const float target_norm_w = target_seg.w / inner_w;
    const float spring_norm_x = ctx.spring(hash_mix(base_id, 1ULL), target_norm_x, kSpringSnappy);
    const float spring_norm_w = ctx.spring(hash_mix(base_id, 2ULL), target_norm_w, kSpringSnappy);

    const float pill_w = std::clamp(spring_norm_w * inner_w, 4.0F, std::max(4.0F, rect.w - 3.0F));
    const float min_pill_x = rect.x + 1.5F;
    const float max_pill_x = std::max(min_pill_x, rect.x + rect.w - 1.5F - pill_w);
    const float pill_x = std::clamp(inner_x + spring_norm_x * inner_w, min_pill_x, max_pill_x);
    const Rect pill_rect{pill_x, rect.y + kPad, pill_w, inner_h};

    ctx.dl.shadow(pill_rect, seg_r, 4.0F, 1.0F, th.shadow.with_alpha(th.dark ? 0.28F : 0.055F));
    ctx.dl.rect(pill_rect, seg_r, th.dark ? th.raised : th.surface, th.dark ? th.line_strong : th.line_soft, 1.0F);
    if (th.dark && pill_rect.w > seg_r * 2.0F + 4.0F) {
      const float hl_in = std::min(seg_r, pill_rect.w * 0.35F);
      ctx.dl.divider(std::round(pill_rect.x + hl_in),
                     std::round(pill_rect.y + 1.0F),
                     std::max(0.0F, pill_rect.w - hl_in * 2.0F),
                     th.top_highlight.with_alpha(th.top_highlight.a * 0.75F),
                     1.0F);
    }
  }

  // Pass 3: Crisp text labels and hit targets rendered above the sliding pill.
  for (std::size_t i = 0; i < labels.size(); ++i) {
    const int idx = static_cast<int>(i);
    const Rect& seg_rect = seg_rects[i];
    const bool is_active = (idx == active_idx);
    const float active_t = ctx.smooth(hash_mix(base_id, 200ULL + i), is_active ? 1.0F : 0.0F, 20.0F);
    const FontStyle style = is_active ? FontStyle::semibold : FontStyle::medium;
    const Color fg = lerp_color(th.subtext, th.text, std::clamp(std::max(active_t, hover_ts[i]), 0.0F, 1.0F));
    const float avail_w = std::max(0.0F, seg_rect.w - 8.0F);
    const float drawn_w = std::min(text_widths[i], avail_w);
    const float tx = seg_rect.x + std::max(4.0F, (seg_rect.w - drawn_w) * 0.5F);
    ctx.atlas.draw_text_centered_y(ctx.dl, tx, seg_rect.y, seg_rect.h, labels[i], font_size, fg, style, avail_w, true);

    ctx.add_hit(
        seg_rect,
        [cb = on_change, idx]() {
          if (cb) {
            cb(idx);
          }
        },
        CursorKind::pointer);
  }
}

void draw_toggle_row_switch(UiCtx& ctx,
                            float cx,
                            float cy,
                            bool on,
                            std::function<void(bool)> on_toggle,
                            std::uint64_t id) {
  constexpr float kSwitchW = 36.0F;
  constexpr float kSwitchH = 20.0F;
  const Rect track{cx - kSwitchW * 0.5F, cy - kSwitchH * 0.5F, kSwitchW, kSwitchH};
  const Rect hit = track.expanded(3.0F, 4.0F);
  const bool hovered = ctx.is_hovered(hit);
  const bool pressed = hovered && ctx.mouse_down;

  const std::uint64_t base_id = (id != 0ULL) ? id : fallback_pos_id("toggle_switch", cx, cy);
  const float knob_spring = ctx.spring(base_id, on ? 1.0F : 0.0F, kSpringSnappy);
  const float knob_t = std::clamp(knob_spring, 0.0F, 1.0F);
  const float hover_t = ctx.smooth(hash_mix(base_id, 1ULL), hovered ? 1.0F : 0.0F, 18.0F);
  const float press_t = ctx.smooth(hash_mix(base_id, 2ULL), pressed ? 1.0F : 0.0F, 28.0F);

  const Theme& th = ctx.theme;
  if (hover_t > 0.005F) {
    const Color halo = lerp_color(th.line_strong, th.accent, knob_t).with_alpha((th.dark ? 0.26F : 0.16F) * hover_t);
    ctx.dl.rect(track.expanded(2.0F, 2.0F), (kSwitchH + 4.0F) * 0.5F, halo);
  }

  const Color on_col = lerp_color(th.accent, th.accent_hover, hover_t);
  const Color off_col = lerp_color(th.toggle_off, lerp_color(th.toggle_off, th.muted, 0.22F), hover_t);
  const Rect draw_track = press_t > 0.01F ? track.inset(0.35F * press_t, 0.35F * press_t) : track;
  ctx.dl.toggle_switch(draw_track, on, on_col, off_col, hex(0xFFFFFF), knob_t);

  ctx.add_hit(
      hit,
      [cb = std::move(on_toggle), next = !on]() {
        if (cb) {
          cb(next);
        }
      },
      CursorKind::pointer);
}

float draw_badge(UiCtx& ctx,
                 float x,
                 float y,
                 std::string_view text,
                 Color bg,
                 Color fg,
                 float font_size,
                 std::optional<Color> border) {
  constexpr float kPadX = 8.0F;
  const float tw = ctx.atlas.measure_text(text, font_size, FontStyle::medium);
  const float w = std::ceil(tw + kPadX * 2.0F);
  const float h = std::round(font_size * 1.82F);
  const Rect pill_rect{x, y, w, h};
  ctx.dl.pill(pill_rect, bg, border.value_or(Color{0.0F, 0.0F, 0.0F, 0.0F}), border.has_value() ? 1.0F : 0.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl, x + (w - tw) * 0.5F, y, h, text, font_size, fg, FontStyle::medium);
  return w;
}

float draw_unread_pill(UiCtx& ctx, float right_x, float center_y, int count) {
  if (count <= 0) {
    return 0.0F;
  }
  const std::string label = count > 99 ? "99+" : std::to_string(count);
  constexpr float kFontSize = type::meta;
  constexpr float kHeight = 18.0F;
  const float tw = ctx.atlas.measure_text(label, kFontSize, FontStyle::semibold);
  const float w = std::max(kHeight, std::ceil(tw + 11.0F));
  const Rect pill_rect{right_x - w, center_y - kHeight * 0.5F, w, kHeight};
  ctx.dl.pill(pill_rect, ctx.theme.accent);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 pill_rect.x + (w - tw) * 0.5F,
                                 pill_rect.y,
                                 pill_rect.h,
                                 label,
                                 kFontSize,
                                 ctx.theme.on_accent,
                                 FontStyle::semibold);
  return w;
}

void draw_text_box(UiCtx& ctx,
                   Rect rect,
                   TextEditor& editor,
                   std::uint64_t id,
                   std::string_view placeholder,
                   bool focused,
                   std::function<void()> on_focus,
                   float font_size,
                   bool borderless) {
  if (rect.w <= 4.0F || rect.h <= 4.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const float radius = std::min(10.0F, rect.h * 0.5F);

  if (!borderless) {
    const float focus_t = ctx.smooth(widget_id("textbox_focus", id), focused ? 1.0F : 0.0F, 18.0F);
    const float hover_t = ctx.smooth(widget_id("textbox_hover", id), hovered ? 1.0F : 0.0F, 18.0F);
    if (focus_t > 0.005F) {
      const float halo_pad = 2.0F * (0.5F + 0.5F * focus_t);
      ctx.dl.rect(rect.expanded(halo_pad, halo_pad), radius + halo_pad, th.accent.with_alpha(0.22F * focus_t));
    }
    const Color idle_border = lerp_color(th.line, th.line_strong, hover_t);
    const Color border = lerp_color(idle_border, th.accent_line, focus_t);
    ctx.dl.rect(rect, radius, th.input_bg, border, 1.0F + 0.5F * focus_t);
  }

  const float pad_x = borderless ? 2.0F : 12.0F;
  const float pad_y = borderless ? 2.0F : 6.0F;
  const Rect inner{rect.x + pad_x,
                   rect.y + pad_y,
                   std::max(1.0F, rect.w - pad_x * 2.0F),
                   std::max(1.0F, rect.h - pad_y * 2.0F)};

  const FontMetrics fm = ctx.atlas.metrics(font_size, FontStyle::regular);
  const std::string display = focused ? editor.display_text() : std::string{editor.text()};
  const bool has_ime = focused && editor.has_composition();
  const ByteRange ime_range = has_ime ? editor.composition_range() : ByteRange{};
  const std::size_t caret_byte = focused ? editor.display_cursor() : editor.cursor();
  const ByteRange sel_range = (!has_ime && focused && editor.has_selection()) ? editor.selection_range() : ByteRange{};
  const Color sel_color = th.accent.with_alpha(th.dark ? 0.36F : 0.22F);
  const bool caret_visible = focused && std::fmod(ctx.time_sec, 1.06F) < 0.56F;
  const float caret_h = std::max(fm.ascent + fm.descent * 0.65F, font_size * 1.15F);

  ctx.push_clip(inner);

  if (editor.is_single_line()) {
    const float baseline_y = rect.y + fm.baseline_offset_for_center(rect.h);
    const float line_top = baseline_y - fm.ascent;
    const float caret_local_x = ctx.atlas.caret_x_for_offset(display, caret_byte, font_size, FontStyle::regular);
    float scroll_x = 0.0F;
    if (caret_local_x > inner.w - 4.0F) {
      scroll_x = caret_local_x - (inner.w - 4.0F);
    }
    const float tx = inner.x - scroll_x;

    // Selection highlight
    if (!sel_range.empty()) {
      const float sx0 = tx + ctx.atlas.caret_x_for_offset(display, sel_range.start, font_size, FontStyle::regular);
      const float sx1 = tx + ctx.atlas.caret_x_for_offset(display, sel_range.end, font_size, FontStyle::regular);
      ctx.dl.rect(Rect{sx0, line_top, std::max(2.0F, sx1 - sx0), fm.line_height}, 3.0F, sel_color);
    }

    // Text or placeholder
    if (display.empty()) {
      ctx.atlas.draw_text_baseline(ctx.dl, inner.x, baseline_y, placeholder, font_size, th.muted, FontStyle::regular);
    } else {
      ctx.atlas.draw_text_baseline(ctx.dl, tx, baseline_y, display, font_size, th.text, FontStyle::regular);
    }

    // IME pre-edit underline
    if (has_ime && !ime_range.empty()) {
      const float ux0 = tx + ctx.atlas.caret_x_for_offset(display, ime_range.start, font_size, FontStyle::regular);
      const float ux1 = tx + ctx.atlas.caret_x_for_offset(display, ime_range.end, font_size, FontStyle::regular);
      ctx.dl.rect(Rect{ux0, baseline_y + 2.0F, std::max(2.0F, ux1 - ux0), 1.6F}, 0.8F, th.accent);
    }

    // Blinking caret
    if (caret_visible) {
      ctx.dl.rect(Rect{std::round(tx + caret_local_x), line_top + 1.0F, 1.8F, caret_h}, 0.9F, th.accent);
    }

    // Click-to-position caret & drag-to-select
    const auto hit_byte = [&ctx, &display, &editor, font_size, tx](float mx) -> std::size_t {
      const std::size_t off = ctx.atlas.hit_test_x(display, font_size, FontStyle::regular, mx - tx);
      return std::min(off, editor.size());
    };
    if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
      if (on_focus) {
        on_focus();
      }
      ctx.active_focus_id = id;
      ctx.active_drag_id = id;
      editor.click_at(hit_byte(ctx.mouse_x), ctx.shift_down);
    } else if (ctx.active_drag_id == id) {
      if (ctx.mouse_down) {
        editor.drag_to(hit_byte(ctx.mouse_x));
        ctx.desired_cursor = CursorKind::ibeam;
      } else {
        ctx.active_drag_id = 0ULL;
      }
    }
  } else {
    const std::vector<WrappedLine> lines = ctx.atlas.wrap_text(display, font_size, inner.w, FontStyle::regular);
    const std::size_t caret_line = find_caret_line(lines, caret_byte);
    const float total_h = static_cast<float>(lines.size()) * fm.line_height;

    // Vertically center single-line compact boxes (such as chat composer), top-align taller multi-line editors.
    float origin_y = inner.y;
    if (lines.size() == 1U && inner.h <= fm.line_height * 2.4F) {
      origin_y = inner.y + fm.top_offset_for_center(inner.h);
    } else if (total_h > inner.h) {
      const float caret_top = static_cast<float>(caret_line) * fm.line_height;
      const float caret_bottom = caret_top + fm.line_height;
      if (caret_bottom > inner.h) {
        origin_y = inner.y - (caret_bottom - inner.h);
      }
    }

    if (display.empty()) {
      ctx.atlas.draw_text_baseline(ctx.dl,
                                   inner.x,
                                   origin_y + fm.ascent,
                                   placeholder,
                                   font_size,
                                   th.muted,
                                   FontStyle::regular,
                                   inner.w,
                                   true);
    } else {
      if (!sel_range.empty()) {
        struct LineSel {
          std::size_t line_idx{0U};
          float x0{0.0F};
          float x1{0.0F};
          float y0{0.0F};
          float y1{0.0F};
        };
        std::vector<LineSel> sel_lines;
        const float dpr = std::max(ctx.dl.dpr(), 0.5F);
        const float min_px = 1.0F / dpr;
        const auto snap_px = [dpr](float v) noexcept -> float { return std::round(v * dpr) / dpr; };
        for (std::size_t li = 0; li < lines.size(); ++li) {
          const WrappedLine& ln = lines[li];
          const float line_y0 = origin_y + static_cast<float>(li) * fm.line_height;
          const float line_y1 = origin_y + static_cast<float>(li + 1U) * fm.line_height;
          if (line_y1 < inner.y - fm.line_height - 2.0F || line_y0 > inner.y + inner.h + fm.line_height + 2.0F) {
            continue;
          }
          if (sel_range.start < ln.byte_end + 1U && sel_range.end > ln.byte_start) {
            const std::size_t s0 = std::max(sel_range.start, ln.byte_start);
            const std::size_t s1 = std::min(sel_range.end, ln.byte_end);
            const float sx0 = snap_px(
                inner.x + ctx.atlas.caret_x_for_offset(ln.text, s0 - ln.byte_start, font_size, FontStyle::regular));
            float raw_x1 =
                inner.x + ctx.atlas.caret_x_for_offset(ln.text, s1 - ln.byte_start, font_size, FontStyle::regular);
            if (sel_range.end > ln.byte_end) {
              raw_x1 += 6.0F;
            }
            const float sx1 = snap_px(raw_x1);
            if (sx1 > sx0 + 0.25F) {
              sel_lines.push_back(LineSel{
                  .line_idx = li,
                  .x0 = sx0,
                  .x1 = std::max(sx0 + min_px, sx1),
                  .y0 = snap_px(line_y0),
                  .y1 = std::max(snap_px(line_y0) + min_px, snap_px(line_y1)),
              });
            }
          }
        }
        constexpr float kSelR = 3.0F;
        for (std::size_t si = 0; si < sel_lines.size(); ++si) {
          const LineSel& cur = sel_lines[si];
          if (cur.y1 < inner.y - 2.0F || cur.y0 > inner.y + inner.h + 2.0F) {
            continue;
          }
          float tl = kSelR;
          float tr = kSelR;
          float br = kSelR;
          float bl = kSelR;
          if (si > 0U && sel_lines[si - 1U].line_idx + 1U == cur.line_idx) {
            const LineSel& prev = sel_lines[si - 1U];
            if (prev.x1 > cur.x0 + 0.5F && prev.x0 < cur.x1 - 0.5F) {
              tl = std::clamp(prev.x0 - cur.x0, 0.0F, kSelR);
              tr = std::clamp(cur.x1 - prev.x1, 0.0F, kSelR);
            }
          }
          if (si + 1U < sel_lines.size() && cur.line_idx + 1U == sel_lines[si + 1U].line_idx) {
            const LineSel& next = sel_lines[si + 1U];
            if (next.x1 > cur.x0 + 0.5F && next.x0 < cur.x1 - 0.5F) {
              bl = std::clamp(next.x0 - cur.x0, 0.0F, kSelR);
              br = std::clamp(cur.x1 - next.x1, 0.0F, kSelR);
            }
          }
          ctx.dl.rect_radii(Rect{cur.x0, cur.y0, cur.x1 - cur.x0, cur.y1 - cur.y0}, tl, tr, br, bl, sel_color);
        }
      }

      for (std::size_t li = 0; li < lines.size(); ++li) {
        const WrappedLine& ln = lines[li];
        const float line_y = origin_y + static_cast<float>(li) * fm.line_height;
        const float baseline_y = line_y + fm.ascent;
        if (line_y + fm.line_height < inner.y - 2.0F || line_y > inner.y + inner.h + 2.0F) {
          continue;
        }

        ctx.atlas.draw_text_baseline(ctx.dl, inner.x, baseline_y, ln.text, font_size, th.text, FontStyle::regular);

        // IME pre-edit underline overlapping this wrapped line
        if (has_ime && !ime_range.empty() && ime_range.start < ln.byte_end && ime_range.end > ln.byte_start) {
          const std::size_t u0 = std::max(ime_range.start, ln.byte_start);
          const std::size_t u1 = std::min(ime_range.end, ln.byte_end);
          const float ux0 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, u0 - ln.byte_start, font_size, FontStyle::regular);
          const float ux1 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, u1 - ln.byte_start, font_size, FontStyle::regular);
          ctx.dl.rect(Rect{ux0, baseline_y + 2.0F, std::max(2.0F, ux1 - ux0), 1.6F}, 0.8F, th.accent);
        }
      }
    }

    if (caret_visible && caret_line < lines.size()) {
      const WrappedLine& cl = lines[caret_line];
      const std::size_t local_off = caret_byte >= cl.byte_start ? (caret_byte - cl.byte_start) : 0U;
      const float cx = inner.x + ctx.atlas.caret_x_for_offset(cl.text, local_off, font_size, FontStyle::regular);
      const float cy = origin_y + static_cast<float>(caret_line) * fm.line_height;
      ctx.dl.rect(Rect{std::round(cx), cy + 1.0F, 1.8F, caret_h}, 0.9F, th.accent);
    }

    const auto hit_byte = [&ctx, &lines, &editor, font_size, inner, origin_y, &fm](float mx, float my) -> std::size_t {
      if (lines.empty()) {
        return 0U;
      }
      const int max_row = static_cast<int>(lines.size()) - 1;
      const int row = std::clamp(static_cast<int>(std::floor((my - origin_y) / fm.line_height)), 0, max_row);
      const WrappedLine& ln = lines[static_cast<std::size_t>(row)];
      const std::size_t local = ctx.atlas.hit_test_x(ln.text, font_size, FontStyle::regular, mx - inner.x);
      return std::min(ln.byte_start + local, editor.size());
    };
    if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
      if (on_focus) {
        on_focus();
      }
      ctx.active_focus_id = id;
      ctx.active_drag_id = id;
      editor.click_at(hit_byte(ctx.mouse_x, ctx.mouse_y), ctx.shift_down);
    } else if (ctx.active_drag_id == id) {
      if (ctx.mouse_down) {
        editor.drag_to(hit_byte(ctx.mouse_x, ctx.mouse_y));
        ctx.desired_cursor = CursorKind::ibeam;
      } else {
        ctx.active_drag_id = 0ULL;
      }
    }
  }

  ctx.pop_clip();
  ctx.add_hit(rect, std::move(on_focus), CursorKind::ibeam);
}

void draw_search_input(UiCtx& ctx,
                       Rect rect,
                       TextEditor& editor,
                       std::uint64_t id,
                       std::string_view placeholder,
                       bool focused,
                       std::function<void()> on_focus) {
  if (rect.w <= 20.0F || rect.h <= 16.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const float radius = std::min(10.0F, rect.h * 0.5F);

  const float focus_t = ctx.smooth(widget_id("search_focus", id), focused ? 1.0F : 0.0F, 18.0F);
  const float hover_t = ctx.smooth(widget_id("search_hover", id), hovered ? 1.0F : 0.0F, 18.0F);

  if (focus_t > 0.005F) {
    const float halo_pad = 2.0F * (0.5F + 0.5F * focus_t);
    ctx.dl.rect(rect.expanded(halo_pad, halo_pad), radius + halo_pad, th.accent.with_alpha(0.22F * focus_t));
  }
  const Color bg = lerp_color(th.panel, th.input_bg, focus_t);
  const Color idle_border = lerp_color(th.line_soft, th.line_strong, hover_t);
  const Color border = lerp_color(idle_border, th.accent_line, focus_t);
  ctx.dl.rect(rect, radius, bg, border, 1.0F + 0.4F * focus_t);

  ctx.dl.icon(IconKind::search, rect.x + 14.0F, rect.center_y(), 13.5F, lerp_color(th.muted, th.accent, focus_t));

  // Full search bar background click focuses the field; inner text box and clear button stack above it.
  ctx.add_hit(rect, on_focus, CursorKind::ibeam);

  const bool show_clear = !editor.empty();
  const float right_reserve = show_clear ? 28.0F : 8.0F;
  const Rect text_rect{rect.x + 26.0F, rect.y, std::max(8.0F, rect.w - 26.0F - right_reserve), rect.h};
  draw_text_box(ctx, text_rect, editor, id, placeholder, focused, std::move(on_focus), type::ui, true);

  if (show_clear) {
    const Rect clear_btn{rect.x + rect.w - 24.0F, rect.center_y() - 9.0F, 18.0F, 18.0F};
    draw_icon_button(ctx, clear_btn, IconKind::close, [&editor]() { editor.clear(); }, "Clear", false, 10.5F, 9.0F);
  }
}

void draw_avatar_companion(UiCtx& ctx,
                           float cx,
                           float cy,
                           float size,
                           CompanionId id,
                           CompanionMood mood,
                           bool animate,
                           float bounce,
                           bool show_status_dot,
                           AgentOnlineStatus status,
                           std::optional<Color> status_cutout) {
  if (size <= 0.0F) {
    return;
  }
  if (animate || bounce > 0.01F) {
    ctx.request_frame(bounce > 0.01F ? FrameDemand::active : FrameDemand::ambient);
  }
  const float radius = size * 0.5F;
  const bool hovered = ctx.is_hovered(Rect{cx - radius, cy - radius, size, size});
  const std::uint64_t hover_id = hash_mix(fallback_pos_id("avatar_hover", cx, cy), static_cast<std::uint64_t>(id));
  const float hover_t = std::clamp(ctx.spring(hover_id, hovered ? 1.0F : 0.0F, kSpringSnappy), 0.0F, 1.10F);
  ctx.dl.companion(id, cx, cy, radius, mood, ctx.time_sec, animate, bounce, hover_t);

  if (show_status_dot) {
    const float dot_r = std::clamp(size * 0.135F, 3.4F, 5.2F);
    const float dx = cx + radius * 0.72F;
    const float dy = cy + radius * 0.72F;
    const Color cutout = status_cutout.value_or(ctx.theme.surface);
    const Color dot_col = status_color(ctx.theme, status);
    if (animate && status == AgentOnlineStatus::working) {
      const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F + static_cast<float>(id) * kPi * 0.35F);
      ctx.dl.circle(dx, dy, dot_r + 1.5F + pulse * 1.5F, dot_col.with_alpha(0.26F * (1.0F - pulse * 0.45F)));
    }
    ctx.dl.circle(dx, dy, dot_r + 1.55F, cutout);
    if (status == AgentOnlineStatus::waiting) {
      // Hollow ring for waiting state so status is distinguishable by shape as well as color.
      ctx.dl.circle(dx, dy, dot_r, cutout, dot_col, std::max(1.5F, dot_r * 0.44F));
    } else {
      ctx.dl.circle(dx, dy, dot_r, dot_col);
    }
  }
}

float measure_kbd_chip(UiCtx& ctx, std::string_view label) {
  if (label.empty()) {
    return 0.0F;
  }
  const float tw = ctx.atlas.measure_text(label, type::meta, FontStyle::mono);
  return std::max(22.0F, std::ceil(tw + 11.0F));
}

float draw_kbd_chip(UiCtx& ctx, float right_x, float center_y, std::string_view label) {
  if (label.empty()) {
    return 0.0F;
  }
  const Theme& th = ctx.theme;
  constexpr float kH = 19.0F;
  const float tw = ctx.atlas.measure_text(label, type::meta, FontStyle::mono);
  const float w = std::max(22.0F, std::ceil(tw + 11.0F));
  const Rect cap{std::round(right_x - w), std::round(center_y - kH * 0.5F), w, kH};
  const Color bg = th.dark ? th.panel : th.bg;
  const Color border = th.dark ? th.line_strong : th.line;
  ctx.dl.rect(cap, 5.0F, bg, border, 1.0F);
  ctx.dl.divider(cap.x + 3.0F, cap.y + cap.h - 2.0F, std::max(0.0F, cap.w - 6.0F), border.with_alpha(0.55F), 1.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 cap.x + (cap.w - tw) * 0.5F,
                                 cap.y - 0.5F,
                                 cap.h,
                                 label,
                                 type::meta,
                                 th.muted,
                                 FontStyle::mono);
  return w;
}

void draw_empty_state(UiCtx& ctx,
                      Rect rect,
                      IconKind icon,
                      std::string_view title,
                      std::string_view subtitle) {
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
  ctx.dl.rect(badge, badge_sz * 0.30F, th.panel, th.line_soft, 1.0F);
  ctx.dl.icon(icon, badge.center_x(), badge.center_y(), compact ? 14.0F : 17.0F, th.muted);

  const float max_w = std::max(40.0F, rect.w - 32.0F);
  const float tw = std::min(max_w, ctx.atlas.measure_text(title, type::ui, FontStyle::medium));
  ctx.atlas.draw_text_centered_y(ctx.dl,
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
    ctx.atlas.draw_text_centered_y(ctx.dl,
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

void draw_avatar_channel(UiCtx& ctx, float cx, float cy, float size, bool highlighted) {
  if (size <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float radius = size * 0.5F;
  const Color bg = highlighted ? th.accent_soft : th.panel;
  const Color border = highlighted ? th.accent_line : th.line_soft;
  const Color fg = highlighted ? th.accent : th.subtext;
  ctx.dl.circle(cx, cy, radius, bg, border, 1.0F);
  ctx.dl.icon(IconKind::hash, cx, cy, size * 0.44F, fg);
}

void draw_card(UiCtx& ctx, Rect rect, float radius, bool elevated) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  if (elevated) {
    draw_elevated_surface(ctx, rect, radius, ElevationTier::card, th.raised, th.line);
  } else {
    ctx.dl.rect(rect, radius, th.surface, th.line, 1.0F);
    if (th.dark && rect.w > radius * 2.0F + 8.0F) {
      const float inset = std::min(radius, rect.w * 0.35F);
      ctx.dl.divider(std::round(rect.x + inset),
                     std::round(rect.y + 1.0F),
                     std::max(0.0F, rect.w - inset * 2.0F),
                     th.top_highlight.with_alpha(th.top_highlight.a * 0.55F),
                     1.0F);
    }
  }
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
  ctx.atlas.draw_text_centered_y(ctx.dl, tx, rect.y, rect.h, title, type::label, fg, FontStyle::medium, max_w, true);
}

void draw_keycap_combo(UiCtx& ctx, float right_x, float center_y, std::span<const std::string_view> keys) {
  const Theme& th = ctx.theme;
  constexpr float kCapH = 24.0F;
  constexpr float kFontPt = type::meta;
  constexpr float kPlusW = 14.0F;

  float cursor_right = right_x;
  for (std::size_t rev = keys.size(); rev > 0U; --rev) {
    const std::string_view key = keys[rev - 1U];
    const float tw = ctx.atlas.measure_text(key, kFontPt, FontStyle::mono);
    const float cap_w = std::max(26.0F, std::ceil(tw + 14.0F));
    const Rect cap{cursor_right - cap_w, center_y - kCapH * 0.5F, cap_w, kCapH};

    ctx.dl.rect(cap, 5.5F, th.panel, th.line_strong, 1.0F);
    ctx.dl.divider(cap.x + 3.0F, cap.y + cap.h - 2.0F, cap.w - 6.0F, th.line_strong.with_alpha(0.45F), 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   cap.x + (cap.w - tw) * 0.5F,
                                   cap.y - 0.5F,
                                   cap.h,
                                   key,
                                   kFontPt,
                                   th.text,
                                   FontStyle::mono);

    cursor_right -= cap_w;
    if (rev > 1U) {
      const float plus_tw = ctx.atlas.measure_text("+", type::meta, FontStyle::regular);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cursor_right - kPlusW + (kPlusW - plus_tw) * 0.5F,
                                     center_y - kCapH * 0.5F,
                                     kCapH,
                                     "+",
                                     type::meta,
                                     th.muted,
                                     FontStyle::regular);
      cursor_right -= kPlusW;
    }
  }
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
  // Stack wide controls cleanly below the description on narrow windows so labels never truncate awkwardly.
  const bool stacked = draw_control && control_w > 110.0F && (w - control_w - 16.0F) < 185.0F;
  const float row_h = stacked ? (has_desc ? 96.0F : 76.0F) : (has_desc ? 60.0F : 48.0F);

  if (highlight_alpha > 0.01F) {
    const Rect flash{x - 10.0F, y + 3.0F, w + 20.0F, row_h - 6.0F};
    ctx.dl.rect(flash, 8.0F, th.accent_soft.with_alpha(highlight_alpha * 0.85F), th.accent_line.with_alpha(highlight_alpha * 0.7F), 1.0F);
  }

  if (stacked) {
    if (has_desc) {
      ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 10.0F, w, title, type::ui, th.text, FontStyle::medium);
      ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 30.0F, w, description, type::label, th.muted, FontStyle::regular);
      const Rect ctrl_rect{x, y + 52.0F, std::min(control_w, w), 34.0F};
      draw_control(ctrl_rect);
    } else {
      ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 10.0F, w, title, type::ui, th.text, FontStyle::medium);
      const Rect ctrl_rect{x, y + 34.0F, std::min(control_w, w), 34.0F};
      draw_control(ctrl_rect);
    }
  } else {
    const float clamped_ctrl_w = std::clamp(control_w, 0.0F, std::max(0.0F, w - 120.0F));
    const float text_w = std::max(60.0F, w - clamped_ctrl_w - 16.0F);

    if (has_desc) {
      ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 11.0F, text_w, title, type::ui, th.text, FontStyle::medium);
      ctx.atlas.draw_text_ellipsis(ctx.dl, x, y + 32.0F, text_w, description, type::label, th.muted, FontStyle::regular);
    } else {
      ctx.atlas.draw_text_centered_y(ctx.dl, x, y, row_h, title, type::ui, th.text, FontStyle::medium, text_w, true);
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

void draw_log_slider(UiCtx& ctx,
                     Rect rect,
                     std::uint64_t id,
                     std::span<const std::uint64_t> stops,
                     std::uint64_t current_value,
                     std::function<void(std::uint64_t)> on_change) {
  if (rect.w <= 24.0F || rect.h <= 12.0F || stops.empty()) {
    return;
  }
  const Theme& th = ctx.theme;
  const std::uint64_t slider_id = (id != 0ULL) ? id : fallback_pos_id("log_slider", rect.x, rect.y);
  constexpr float kThumbR = 7.0F;
  constexpr float kTrackH = 4.0F;
  const float track_x = rect.x + kThumbR;
  const float track_w = std::max(8.0F, rect.w - kThumbR * 2.0F);
  const float cy = rect.center_y();

  const double min_log = std::log2(static_cast<double>(std::max<std::uint64_t>(1U, stops.front())));
  const double max_log = std::log2(static_cast<double>(std::max<std::uint64_t>(stops.front() + 1U, stops.back())));
  const double span_log = std::max(0.001, max_log - min_log);

  auto norm_for = [min_log, span_log](std::uint64_t v) noexcept -> float {
    const double lv = std::log2(static_cast<double>(std::max<std::uint64_t>(1U, v)));
    return static_cast<float>(std::clamp((lv - min_log) / span_log, 0.0, 1.0));
  };

  auto nearest_stop = [&stops, min_log, span_log](float u) noexcept -> std::uint64_t {
    const double target_log = min_log + static_cast<double>(std::clamp(u, 0.0F, 1.0F)) * span_log;
    std::uint64_t best = stops.front();
    double best_dist = 1e9;
    for (const std::uint64_t s : stops) {
      const double d = std::abs(std::log2(static_cast<double>(std::max<std::uint64_t>(1U, s))) - target_log);
      if (d < best_dist) {
        best_dist = d;
        best = s;
      }
    }
    return best;
  };

  const bool hovered = ctx.is_hovered(rect);
  bool dragging = (ctx.active_drag_id == slider_id);
  if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
    ctx.active_drag_id = slider_id;
    dragging = true;
  }
  if (dragging) {
    if (ctx.mouse_down) {
      ctx.desired_cursor = CursorKind::pointer;
      ctx.request_frame(FrameDemand::active);
      const float u = std::clamp((ctx.mouse_x - track_x) / track_w, 0.0F, 1.0F);
      const std::uint64_t picked = nearest_stop(u);
      if (picked != current_value) {
        current_value = picked;
        if (on_change) {
          on_change(picked);
        }
      }
    } else {
      ctx.active_drag_id = 0ULL;
      dragging = false;
    }
  }

  const float target_t = norm_for(current_value);
  const float anim_t = std::clamp(ctx.spring(widget_id("slider.t", slider_id), target_t, kSpringCrisp), 0.0F, 1.0F);
  const float thumb_x = track_x + track_w * anim_t;

  // Base track + active fill
  ctx.dl.rect(Rect{track_x, cy - kTrackH * 0.5F, track_w, kTrackH}, kTrackH * 0.5F, th.panel, th.line_soft, 1.0F);
  if (thumb_x > track_x + 1.0F) {
    ctx.dl.rect(Rect{track_x, cy - kTrackH * 0.5F, thumb_x - track_x, kTrackH}, kTrackH * 0.5F, th.accent);
  }

  // Discrete stop ticks
  for (const std::uint64_t s : stops) {
    const float sx = track_x + track_w * norm_for(s);
    const Color tick_col = (sx <= thumb_x) ? th.on_accent.with_alpha(0.55F) : th.line_strong;
    ctx.dl.circle(sx, cy, 1.5F, tick_col);
  }

  // Thumb halo & knob
  const float active_t = ctx.smooth(widget_id("slider.act", slider_id), (hovered || dragging) ? 1.0F : 0.0F, 20.0F);
  if (active_t > 0.01F) {
    ctx.dl.circle(thumb_x, cy, kThumbR + 3.5F * active_t, th.accent.with_alpha(0.18F * active_t));
  }
  ctx.dl.circle(thumb_x, cy, kThumbR, th.surface, th.accent, 2.0F);

  ctx.add_hit(rect, {}, CursorKind::pointer);
}

void draw_select_button(UiCtx& ctx,
                        Rect rect,
                        std::string_view value_label,
                        bool open,
                        std::function<void()> on_toggle,
                        std::uint64_t id) {
  if (rect.w <= 24.0F || rect.h <= 16.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const std::uint64_t sel_id = (id != 0ULL) ? id : fallback_pos_id("select_btn", rect.x, rect.y);
  const bool hovered = ctx.is_hovered(rect);
  const float hover_t = ctx.smooth(widget_id("sel.hov", sel_id), hovered ? 1.0F : 0.0F, 18.0F);
  const float open_t = ctx.smooth(widget_id("sel.open", sel_id), open ? 1.0F : 0.0F, 20.0F);

  const Color bg = lerp_color(lerp_color(th.surface, th.hover, hover_t * 0.7F), th.input_bg, open_t);
  const Color border = lerp_color(lerp_color(th.line, th.line_strong, hover_t), th.accent_line, open_t);
  ctx.dl.rect(rect, 8.0F, bg, border, 1.0F + 0.35F * open_t);

  const float max_text_w = std::max(24.0F, rect.w - 30.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 rect.x + 10.0F,
                                 rect.y,
                                 rect.h,
                                 value_label,
                                 type::ui,
                                 th.text,
                                 FontStyle::medium,
                                 max_text_w,
                                 true);
  ctx.dl.icon(IconKind::chevron_down,
              rect.x + rect.w - 13.0F,
              rect.center_y(),
              11.5F,
              lerp_color(th.muted, th.accent, open_t));
  ctx.add_hit(rect, std::move(on_toggle), CursorKind::pointer);
}

void draw_select_popover(UiCtx& ctx,
                         Rect anchor,
                         std::span<const std::string> options,
                         std::string_view selected,
                         std::function<void(std::string)> on_select,
                         std::function<void()> on_close,
                         std::uint64_t id) {
  if (options.empty()) {
    return;
  }
  const Theme& th = ctx.theme;
  const std::uint64_t pop_id = (id != 0ULL) ? id : fallback_pos_id("select_pop", anchor.x, anchor.y);

  // Full-window transparent click catcher behind popover to dismiss on click-outside.
  ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h}, on_close, CursorKind::arrow);

  constexpr float kRowH = 30.0F;
  constexpr float kPad = 5.0F;
  constexpr float kMenuRadius = 11.0F;
  const float menu_w = std::max(anchor.w, 196.0F);
  const float menu_h = std::min(260.0F, kPad * 2.0F + static_cast<float>(options.size()) * kRowH);
  const float menu_x = std::round(std::clamp(anchor.x, 8.0F, std::max(8.0F, ctx.logical_w - menu_w - 8.0F)));
  bool opens_above = false;
  float menu_y = anchor.y + anchor.h + 4.0F;
  if (menu_y + menu_h > ctx.logical_h - 10.0F && anchor.y - menu_h - 4.0F >= 10.0F) {
    menu_y = anchor.y - menu_h - 4.0F;
    opens_above = true;
  }
  const float open_t = std::clamp(ctx.spring(widget_id("selpop.open", pop_id), 1.0F, kSpringCrisp, false), 0.0F, 1.0F);
  const float glide_y = (opens_above ? 1.0F : -1.0F) * (1.0F - open_t) * 5.0F;
  const Rect menu{menu_x, std::round(menu_y + glide_y), menu_w, menu_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, menu, kMenuRadius, ElevationTier::popover);
  ctx.add_hit(menu, {}, CursorKind::arrow);

  ctx.push_clip(menu.inset(1.0F, 1.0F));
  const float row_r = concentric_radius(kMenuRadius, kPad);
  float ry = menu.y + kPad;
  for (std::size_t i = 0U; i < options.size(); ++i) {
    const std::string& opt = options[i];
    const Rect row{menu.x + kPad, ry, menu.w - kPad * 2.0F, kRowH};
    const bool is_sel = (opt == selected);
    const bool hov = ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("selpop.row", hash_mix(pop_id, i)), hov ? 1.0F : 0.0F, 22.0F);
    if (is_sel) {
      ctx.dl.rect(row, row_r, th.accent_soft);
    } else if (hov_t > 0.01F) {
      ctx.dl.rect(row, row_r, th.hover.with_alpha(hov_t));
    }

    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   row.x + 10.0F,
                                   row.y,
                                   row.h,
                                   opt,
                                   type::ui,
                                   is_sel ? th.accent : th.text,
                                   is_sel ? FontStyle::semibold : FontStyle::regular,
                                   std::max(24.0F, row.w - 34.0F),
                                   true);
    if (is_sel) {
      ctx.dl.icon(IconKind::check, row.x + row.w - 13.0F, row.center_y(), 12.0F, th.accent);
    }
    ctx.add_hit(
        row,
        [on_select, on_close, opt]() {
          if (on_select) {
            on_select(opt);
          }
          if (on_close) {
            on_close();
          }
        },
        CursorKind::pointer);
    ry += kRowH;
  }
  ctx.pop_clip();
  ctx.dl.set_opacity(prev_op);
}

void draw_tooltip_overlay(UiCtx& ctx) {
  constexpr std::uint64_t kTooltipRiseId = widget_id("overlay.tooltip.rise");
  constexpr std::uint64_t kTooltipAlphaId = widget_id("overlay.tooltip.alpha");
  constexpr std::uint64_t kTooltipXId = widget_id("overlay.tooltip.x");
  constexpr std::uint64_t kTooltipYId = widget_id("overlay.tooltip.y");
  constexpr std::uint64_t kTooltipDwellId = widget_id("overlay.tooltip.dwell");
  constexpr std::uint64_t kTooltipWarmId = widget_id("overlay.tooltip.warm");

  const bool has_tip = ctx.pending_tooltip.has_value() && !ctx.pending_tooltip->text.empty();
  const float dwell_sec = ctx.dwell(kTooltipDwellId, has_tip, 0.34F);
  const float prev_warm = (ctx.motion != nullptr) ? ctx.motion->peek_smooth(kTooltipWarmId).value_or(0.0F) : 1.0F;
  const bool ready = has_tip && (dwell_sec >= 0.30F || prev_warm > 0.18F);
  static_cast<void>(ctx.smooth(kTooltipWarmId, ready ? 1.0F : 0.0F, ready ? 30.0F : 4.8F, true));

  if (!ready) {
    if (ctx.motion != nullptr) {
      if (ctx.motion->contains_spring(kTooltipRiseId)) {
        static_cast<void>(ctx.motion->spring(kTooltipRiseId, 0.0F, kSpringGentle, true));
      }
      if (ctx.motion->contains_smooth(kTooltipAlphaId)) {
        static_cast<void>(ctx.motion->smooth(kTooltipAlphaId, 0.0F, 24.0F, true));
      }
    }
    return;
  }
  const TooltipRequest& tip = *ctx.pending_tooltip;
  constexpr float kFontSize = type::label;
  constexpr float kPadX = 9.0F;
  constexpr float kHeight = 26.0F;
  const float tw = ctx.atlas.measure_text(tip.text, kFontSize, FontStyle::medium);
  const float w = std::min(std::ceil(tw + kPadX * 2.0F), std::max(80.0F, std::min(300.0F, ctx.logical_w - 16.0F)));

  float target_x = tip.anchor.center_x() - w * 0.5F;
  target_x = std::clamp(target_x, 8.0F, std::max(8.0F, ctx.logical_w - w - 8.0F));

  bool placed_above = true;
  float target_y = tip.anchor.y - kHeight - 7.0F;
  if (target_y < 8.0F) {
    placed_above = false;
    target_y = tip.anchor.y + tip.anchor.h + 7.0F;
  }
  target_y = std::clamp(target_y, 8.0F, std::max(8.0F, ctx.logical_h - kHeight - 8.0F));

  float draw_x = target_x;
  float draw_y = target_y;
  float alpha = 1.0F;
  if (ctx.motion != nullptr) {
    const bool emerging = ctx.motion->peek_smooth(kTooltipAlphaId).value_or(0.0F) < 0.08F;
    if (emerging) {
      ctx.motion->snap_spring(kTooltipXId, target_x);
      ctx.motion->snap_spring(kTooltipYId, target_y);
    }
    const float rise_t = ctx.motion->spring(kTooltipRiseId, 1.0F, kSpringGentle, false);
    alpha = std::clamp(ctx.motion->smooth(kTooltipAlphaId, 1.0F, 22.0F, false), 0.0F, 1.0F);
    draw_x = ctx.motion->spring(kTooltipXId, target_x, kSpringCrisp, true);
    const float base_y = ctx.motion->spring(kTooltipYId, target_y, kSpringCrisp, true);
    draw_y = base_y + (placed_above ? 1.0F : -1.0F) * (1.0F - rise_t) * 6.0F;
  }
  if (alpha <= 0.002F) {
    return;
  }

  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * alpha);

  const Rect box{std::round(draw_x), std::round(draw_y), w, kHeight};
  const Theme& th = ctx.theme;
  const Color bg = th.dark ? th.raised : hex(0x141822, 0.95F);
  const Color border = th.dark ? th.line_strong : hex(0xFFFFFF, 0.12F);
  const Color fg = th.dark ? th.text : hex(0xFFFFFF);

  draw_elevated_surface(ctx, box, 7.0F, ElevationTier::popover, bg, border);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 box.x + kPadX,
                                 box.y,
                                 box.h,
                                 tip.text,
                                 kFontSize,
                                 fg,
                                 FontStyle::medium,
                                 std::max(0.0F, box.w - kPadX * 2.0F),
                                 true);

  ctx.dl.set_opacity(prev_opacity);
}

void draw_toast_overlay(UiCtx& ctx) {
  constexpr std::uint64_t kToastRiseId = widget_id("overlay.toast.rise");
  constexpr std::uint64_t kToastAlphaId = widget_id("overlay.toast.alpha");

  if (ctx.toast_text.empty() || ctx.toast_timer <= 0.0F) {
    if (ctx.motion != nullptr) {
      ctx.motion->snap_spring(kToastRiseId, 0.0F);
      ctx.motion->snap_smooth(kToastAlphaId, 0.0F);
    }
    return;
  }

  constexpr float kExitWindow = 0.38F;
  const bool exiting = ctx.toast_timer <= kExitWindow;
  const float exit_u = std::clamp(ctx.toast_timer / kExitWindow, 0.0F, 1.0F);
  const float exit_alpha = exit_u * exit_u * (3.0F - 2.0F * exit_u);

  constexpr float kRestY = kTitlebarHeight + 12.0F;
  float alpha = std::clamp(ctx.toast_timer / 0.35F, 0.0F, 1.0F);
  float toast_y = kRestY;
  if (ctx.motion != nullptr) {
    const float rise_t = ctx.motion->spring(kToastRiseId, exiting ? 0.0F : 1.0F, kSpringGentle, false);
    const float enter_alpha =
        std::clamp(ctx.motion->smooth(kToastAlphaId, exiting ? 0.0F : 1.0F, exiting ? 14.0F : 20.0F, false),
                   0.0F,
                   1.0F);
    alpha = std::min(enter_alpha, exit_alpha);
    toast_y = kRestY - (1.0F - rise_t) * 12.0F;
  }
  if (alpha <= 0.002F) {
    return;
  }

  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * alpha);

  constexpr float kFontSize = type::ui;
  constexpr float kHeight = 36.0F;
  constexpr float kPadLeft = 28.0F;
  constexpr float kPadRight = 16.0F;
  const float tw = ctx.atlas.measure_text(ctx.toast_text, kFontSize, FontStyle::medium);
  const float max_w = std::max(120.0F, ctx.logical_w - 48.0F);
  const float w = std::min(std::ceil(tw + kPadLeft + kPadRight), max_w);
  const Rect box{std::round((ctx.logical_w - w) * 0.5F), std::round(toast_y), w, kHeight};

  const Theme& th = ctx.theme;
  draw_elevated_surface(ctx, box, 18.0F, ElevationTier::toast);
  ctx.dl.circle(box.x + 15.0F, box.center_y(), 3.5F, th.accent);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 box.x + kPadLeft,
                                 box.y,
                                 box.h,
                                 ctx.toast_text,
                                 kFontSize,
                                 th.text,
                                 FontStyle::medium,
                                 std::max(0.0F, box.w - kPadLeft - kPadRight),
                                 true);

  ctx.dl.set_opacity(prev_opacity);
}

}  // namespace orangutan::vkui
