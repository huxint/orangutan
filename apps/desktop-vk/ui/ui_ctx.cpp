#include "ui/ui_ctx.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

namespace orangutan::vkui {

void UiCtx::reset(float w, float h, float scale_dpr, float now_sec, float dt) noexcept {
  logical_w = w;
  logical_h = h;
  dpr = scale_dpr;
  time_sec = now_sec;
  dt_sec = dt;
  window_resizing = false;
  wheel_consumed = false;
  input_blocked = false;
  desired_cursor = CursorKind::arrow;
  frame_demand = FrameDemand::idle;
  selection_hit_this_frame = false;
  pending_tooltip.reset();
  active_ime_rect.reset();
  clip_stack.clear();
  hits.clear();
  context_menus.clear();
  scroll_regions.clear();
}

void UiCtx::adopt_buffers(UiCtxBuffers& storage) noexcept {
  clip_stack.swap(storage.clip_stack);
  hits.swap(storage.hits);
  context_menus.swap(storage.context_menus);
  scroll_regions.swap(storage.scroll_regions);
  clip_stack.clear();
  hits.clear();
  context_menus.clear();
  scroll_regions.clear();
}

void UiCtx::release_buffers(UiCtxBuffers& storage) noexcept {
  clip_stack.clear();
  hits.clear();
  context_menus.clear();
  scroll_regions.clear();
  clip_stack.swap(storage.clip_stack);
  hits.swap(storage.hits);
  context_menus.swap(storage.context_menus);
  scroll_regions.swap(storage.scroll_regions);
}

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
  if (input_blocked) {
    return false;
  }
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
  if (!input_blocked && active_drag_id == 0ULL && clipped.contains(mouse_x, mouse_y)) {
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
