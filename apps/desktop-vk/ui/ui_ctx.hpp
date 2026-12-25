#pragma once

#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "text/font_atlas.hpp"
#include "ui/geometry.hpp"
#include "ui/motion.hpp"
#include "ui/primitives.hpp"
#include "ui/text_render.hpp"
#include "ui/theme.hpp"

namespace orangutan::vkui {

/// Pointer cursor hint requested by the topmost hovered interactive widget.
enum class CursorKind : std::uint8_t {
  arrow = 0,
  pointer,
  ibeam,
  ew_resize,
};

/// Compute a stable non-zero 64-bit FNV-1a widget identifier from a string key.
[[nodiscard]] constexpr std::uint64_t widget_id(std::string_view key) noexcept {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const char ch : key) {
    hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
    hash *= 1099511628211ULL;
  }
  return hash == 0ULL ? 1ULL : hash;
}

/// Mix an integer salt into a non-zero 64-bit widget identifier.
[[nodiscard]] constexpr std::uint64_t hash_mix(std::uint64_t seed, std::uint64_t value) noexcept {
  seed ^= value + 0x9E3779B97F4A7C15ULL + (seed << 6U) + (seed >> 2U);
  return seed == 0ULL ? 1ULL : seed;
}

/// Compute a stable non-zero 64-bit widget identifier salted with an item index.
[[nodiscard]] constexpr std::uint64_t widget_id(std::string_view key, std::uint64_t index) noexcept {
  return hash_mix(widget_id(key), index);
}

/// Fallback position-quantized widget identifier used when a widget caller omits an explicit `id`.
[[nodiscard]] inline std::uint64_t fallback_pos_id(std::string_view tag, float x, float y) noexcept {
  const auto qx = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(x * 0.25F)));
  const auto qy = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(y * 0.25F)));
  return hash_mix(hash_mix(widget_id(tag), qx), qy);
}

/// Smoothly interpolated vertical scroll state supporting chat bottom-pinning.
struct ScrollState {
  float scroll_y{0.0F};
  float target_y{0.0F};
  float max_y{0.0F};
  bool pinned_to_bottom{false};
  float hover_alpha{0.0F};
  float velocity_y{0.0F};
  float last_viewport_h{0.0F};

  void set_bounds(float content_height, float viewport_height) noexcept {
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

  void scroll_by(float delta_y) noexcept {
    target_y = std::clamp(target_y + delta_y, 0.0F, max_y);
    if (max_y > 0.5F && delta_y < -0.5F) {
      pinned_to_bottom = false;
    } else if (max_y > 0.5F && target_y >= max_y - 4.0F) {
      pinned_to_bottom = true;
    }
  }

  void scroll_to(float y, bool immediate = false) noexcept {
    target_y = std::clamp(y, 0.0F, max_y);
    if (immediate) {
      scroll_y = target_y;
      velocity_y = 0.0F;
    }
    pinned_to_bottom = (max_y > 0.5F && target_y >= max_y - 4.0F);
  }

  void scroll_to_bottom(bool immediate = false) noexcept {
    pinned_to_bottom = true;
    target_y = max_y;
    if (immediate) {
      scroll_y = max_y;
      velocity_y = 0.0F;
    }
  }

  void step(float dt_sec) noexcept {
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

  [[nodiscard]] bool is_at_bottom(float tolerance = 8.0F) const noexcept {
    return max_y <= 0.5F || scroll_y >= max_y - tolerance;
  }
  [[nodiscard]] bool is_animating() const noexcept {
    return std::abs(target_y - scroll_y) >= 0.25F || std::abs(velocity_y) >= 2.0F;
  }
  [[nodiscard]] bool can_scroll() const noexcept {
    return max_y > 0.5F;
  }
};

/// Frame scheduling demand reported by views & widgets during a render pass.
enum class FrameDemand : std::uint8_t {
  idle = 0,     ///< No active animations; sleep until OS event, wake callback, or caret blink.
  ambient = 1,  ///< Subtle background motion (mascots, status pulses); pace at ~30fps.
  active = 2,   ///< Springs, scrolls, drags, or live text streaming; render at full swapchain pace.
};

/// App-wide read-only text selection over laid-out Markdown documents.
struct TextSelection {
  std::uint64_t doc_key{0ULL};
  std::uint32_t anchor{0U};
  std::uint32_t focus{0U};
  std::uint32_t total_bytes{0U};
  std::string selected_text{};
  bool select_all_pending{false};
  bool press_tracking{false};
  float press_x{0.0F};
  float press_y{0.0F};

  [[nodiscard]] bool has_selection() const noexcept {
    return doc_key != 0ULL && anchor != focus;
  }
  [[nodiscard]] std::uint32_t start() const noexcept {
    return anchor < focus ? anchor : focus;
  }
  [[nodiscard]] std::uint32_t end() const noexcept {
    return anchor < focus ? focus : anchor;
  }
  void clear() noexcept {
    doc_key = 0ULL;
    anchor = 0U;
    focus = 0U;
    total_bytes = 0U;
    selected_text.clear();
    select_all_pending = false;
    press_tracking = false;
  }
};

/// Clip-intersected Z-ordered click target registered during a frame.
struct HitTarget {
  Rect rect{};
  std::function<void()> on_click{};
  CursorKind cursor{CursorKind::pointer};
};

/// Clip-intersected wheel scroll target registered during a frame.
struct ScrollRegion {
  Rect viewport{};
  float* raw_scroll_y{nullptr};
  float raw_max_scroll{0.0F};
  ScrollState* state{nullptr};
};

/// One item in a native right-click context menu.
struct ContextMenuItem {
  std::string label{};
  IconKind icon{IconKind::check};
  bool has_icon{false};
  bool destructive{false};
  bool enabled{true};
  bool separator_before{false};
  std::function<void()> on_select{};
};

/// Clip-intersected Z-ordered right-click context-menu target registered during a frame.
struct ContextMenuTarget {
  Rect rect{};
  std::function<std::vector<ContextMenuItem>()> build_items{};
};

/// Deferred hover tooltip anchored to a widget rectangle.
struct TooltipRequest {
  Rect anchor{};
  std::string text{};
};

/// Persistent reusable backing vectors for `UiCtx` to avoid per-frame heap reallocations.
struct UiCtxBuffers {
  std::vector<Rect> clip_stack{};
  std::vector<HitTarget> hits{};
  std::vector<ContextMenuTarget> context_menus{};
  std::vector<ScrollRegion> scroll_regions{};
};

/// Immediate-mode per-frame UI context shared across all desktop views and widgets.
struct UiCtx {
  DrawList& dl;
  FontAtlas& atlas;
  const Theme& theme;
  MotionStore* motion{nullptr};

  float logical_w{0.0F};
  float logical_h{0.0F};
  float dpr{1.0F};
  float time_sec{0.0F};
  float dt_sec{0.016F};
  bool window_resizing{false};

  float mouse_x{-1.0F};
  float mouse_y{-1.0F};
  bool mouse_down{false};
  bool mouse_pressed{false};
  bool mouse_released{false};
  bool double_clicked{false};
  bool shift_down{false};
  float wheel_dx{0.0F};
  float wheel_dy{0.0F};
  bool wheel_consumed{false};
  /// True while a deferred in-view popover is open above background widgets; suppresses background hover & drag start.
  bool input_blocked{false};

  std::uint64_t active_focus_id{0};
  std::uint64_t active_drag_id{0};
  float drag_anchor_y{0.0F};
  float drag_initial_scroll{0.0F};

  CursorKind desired_cursor{CursorKind::arrow};
  FrameDemand frame_demand{FrameDemand::idle};
  TextSelection* text_selection{nullptr};
  bool selection_hit_this_frame{false};
  std::optional<TooltipRequest> pending_tooltip{};
  std::optional<Rect> active_ime_rect{};

  std::string toast_text{};
  float toast_timer{0.0F};
  std::string toast_action_label{};
  std::function<void()> toast_action_cb{};

  std::function<void(std::string_view)> on_copy_text{};
  std::function<std::string()> on_paste_text{};
  std::function<void(std::string_view)> on_set_primary_selection{};
  std::function<void(std::string_view)> on_open_url{};
  std::function<void(std::string)> on_show_toast{};

  std::vector<Rect> clip_stack{};
  std::vector<HitTarget> hits{};
  std::vector<ContextMenuTarget> context_menus{};
  std::vector<ScrollRegion> scroll_regions{};

  /// Reset per-frame state while preserving vector capacities across frames.
  void reset(float w, float h, float scale_dpr, float now_sec, float dt) noexcept;
  /// Swap persistent buffer capacities in before rendering and back out after click dispatch.
  void adopt_buffers(UiCtxBuffers& storage) noexcept;
  void release_buffers(UiCtxBuffers& storage) noexcept;

  void push_clip(Rect r);
  void pop_clip();
  [[nodiscard]] Rect current_clip() const noexcept;
  [[nodiscard]] bool is_hovered(Rect r) const noexcept;
  /// True when a widget may initiate a mouse press/drag (not blocked by an active popover or another drag).
  [[nodiscard]] bool can_begin_drag() const noexcept {
    return !input_blocked && mouse_pressed && active_drag_id == 0ULL;
  }
  void add_hit(Rect r, std::function<void()> on_click, CursorKind cursor = CursorKind::pointer);
  /// Register a right-click context-menu target.
  /// Lifetime contract: `build_items` and any `ContextMenuItem::on_select` closures it returns may be invoked on a
  /// subsequent frame while the menu remains open; captured state must remain alive across frames (e.g. persistent view
  /// state or owned values).
  void add_context_menu(Rect r, std::function<std::vector<ContextMenuItem>()> build_items);
  bool dispatch_click(float x, float y);
  bool dispatch_click(float press_x, float press_y, float release_x, float release_y);
  [[nodiscard]] std::vector<ContextMenuItem> query_context_menu(float x, float y) const;

  void register_scroll_region(Rect viewport, float* scroll_y, float max_scroll);
  void register_scroll_region(Rect viewport, ScrollState* state);
  bool dispatch_wheel(float x, float y, float delta_y, float step_px = 48.0F);
  bool dispatch_wheel(float step_px = 48.0F);

  void set_tooltip(Rect anchor, std::string text);
  void show_toast(std::string text, float duration_sec = 2.6F);
  void copy_text(std::string_view text);
  void open_url(std::string_view url);

  void request_frame(FrameDemand demand) noexcept {
    if (static_cast<std::uint8_t>(demand) > static_cast<std::uint8_t>(frame_demand)) {
      frame_demand = demand;
    }
  }

  [[nodiscard]] float
  spring(std::uint64_t id, float target, SpringPreset preset = kSpringSnappy, bool snap_if_new = true) const noexcept {
    return motion != nullptr ? motion->spring(id, target, preset, snap_if_new) : target;
  }

  [[nodiscard]] float spring_px(std::uint64_t id,
                                float target,
                                SpringPreset preset = kSpringResize,
                                bool snap_if_new = true) const noexcept {
    if (motion == nullptr) {
      return target;
    }
    if (window_resizing) {
      motion->snap_spring(id, target);
      return target;
    }
    return motion->spring_px(id, target, preset, snap_if_new);
  }

  [[nodiscard]] float
  smooth(std::uint64_t id, float target, float speed = 16.0F, bool snap_if_new = true) const noexcept {
    return motion != nullptr ? motion->smooth(id, target, speed, snap_if_new) : target;
  }

  [[nodiscard]] float dwell(std::uint64_t id, bool active, float max_sec = 0.5F) const noexcept {
    if (motion == nullptr) {
      return active ? max_sec : 0.0F;
    }
    return motion->dwell(id, active, max_sec);
  }
};

/// Fluid reading column with spring-smoothed horizontal centering clamped strictly within the pane.
[[nodiscard]] ContentColumn smooth_content_column(UiCtx& ctx,
                                                  std::uint64_t id,
                                                  Rect pane,
                                                  float max_w,
                                                  float min_pad = 16.0F,
                                                  float max_pad = 40.0F,
                                                  float scrollbar_reserve = 10.0F) noexcept;

}  // namespace orangutan::vkui
