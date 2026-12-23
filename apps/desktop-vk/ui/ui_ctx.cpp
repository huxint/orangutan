#include "ui/ui_ctx.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

namespace orangutan::vkui {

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

void UiCtx::add_context_menu(Rect r, std::function<std::vector<ContextMenuItem>()> build_items) {
  const Rect clipped = intersect_rect(r, current_clip());
  if (clipped.w <= 0.0F || clipped.h <= 0.0F || !build_items) {
    return;
  }
  context_menus.push_back(ContextMenuTarget{
      .rect = clipped,
      .build_items = std::move(build_items),
  });
}

bool UiCtx::dispatch_click(float x, float y) {
  return dispatch_click(x, y, x, y);
}

bool UiCtx::dispatch_click(float press_x, float press_y, float release_x, float release_y) {
  for (auto& hit : std::views::reverse(hits)) {
    if (hit.rect.contains(release_x, release_y)) {
      if (hit.rect.contains(press_x, press_y)) {
        if (hit.on_click) {
          hit.on_click();
        }
        return true;
      }
      return false;
    }
  }
  return false;
}

std::vector<ContextMenuItem> UiCtx::query_context_menu(float x, float y) const {
  for (const auto& target : std::views::reverse(context_menus)) {
    if (target.rect.contains(x, y) && target.build_items) {
      return target.build_items();
    }
  }
  return {};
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

}  // namespace orangutan::vkui
