#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "desktop_model.hpp"
#include "font_atlas.hpp"
#include "motion.hpp"
#include "primitives.hpp"
#include "text_editor.hpp"
#include "theme.hpp"

namespace orangutan::vkui {

/// Pointer cursor hint requested by the topmost hovered interactive widget.
enum class CursorKind : std::uint8_t {
  arrow = 0,
  pointer,
  ibeam,
  ew_resize,
};

/// Visual hierarchy variants for reusable push buttons.
enum class ButtonVariant : std::uint8_t {
  primary = 0,
  secondary,
  ghost,
  danger,
  subtle,
};

/// Visual variants for reusable icon-only buttons.
enum class IconButtonVariant : std::uint8_t {
  ghost = 0,
  subtle,
  pill,
};

/// Optical surface elevation levels for layered shadow + dark-mode top highlight rendering.
enum class ElevationTier : std::uint8_t {
  card = 0,
  popover,
  modal,
  toast,
};

/// Configuration for a unified draggable vertical pane splitter.
struct VerticalSplitterSpec {
  std::uint64_t id{0ULL};
  Rect bounds{};
  float default_size{248.0F};
  float min_size{180.0F};
  float max_size{420.0F};
  bool anchor_right{false};
};

/// Per-frame geometry and interaction results for a draggable vertical pane splitter.
struct VerticalSplitterResult {
  float divider_x{0.0F};
  float size{0.0F};
  bool hovered{false};
  bool dragging{false};
  bool changed{false};
  bool drag_ended{false};
  bool reset_triggered{false};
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

/// Compute a stable non-zero 64-bit widget identifier salted with an item index.
[[nodiscard]] constexpr std::uint64_t widget_id(std::string_view key, std::uint64_t index) noexcept {
  std::uint64_t hash = widget_id(key);
  hash ^= index + 0x9E3779B97F4A7C15ULL + (hash << 6U) + (hash >> 2U);
  return hash == 0ULL ? 1ULL : hash;
}

/// Return the axis-aligned intersection of two rectangles (clamped to non-negative extent).
[[nodiscard]] constexpr Rect intersect_rect(Rect a, Rect b) noexcept {
  const float x0 = a.x > b.x ? a.x : b.x;
  const float y0 = a.y > b.y ? a.y : b.y;
  const float ax1 = a.x + a.w;
  const float bx1 = b.x + b.w;
  const float ay1 = a.y + a.h;
  const float by1 = b.y + b.h;
  const float x1 = ax1 < bx1 ? ax1 : bx1;
  const float y1 = ay1 < by1 ? ay1 : by1;
  return Rect{x0, y0, x1 > x0 ? x1 - x0 : 0.0F, y1 > y0 ? y1 - y0 : 0.0F};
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

  void set_bounds(float content_height, float viewport_height) noexcept;
  void scroll_by(float delta_y) noexcept;
  void scroll_to(float y, bool immediate = false) noexcept;
  void scroll_to_bottom(bool immediate = false) noexcept;
  void step(float dt_sec) noexcept;

  [[nodiscard]] bool is_at_bottom(float tolerance = 8.0F) const noexcept;
  [[nodiscard]] bool is_animating() const noexcept;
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

/// Deferred hover tooltip anchored to a widget rectangle.
struct TooltipRequest {
  Rect anchor{};
  std::string text{};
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

  std::uint64_t active_focus_id{0};
  std::uint64_t active_drag_id{0};
  float drag_anchor_y{0.0F};
  float drag_initial_scroll{0.0F};

  CursorKind desired_cursor{CursorKind::arrow};
  FrameDemand frame_demand{FrameDemand::idle};
  TextSelection* text_selection{nullptr};
  bool selection_hit_this_frame{false};
  std::optional<TooltipRequest> pending_tooltip{};

  std::string toast_text{};
  float toast_timer{0.0F};

  std::function<void(std::string_view)> on_copy_text{};
  std::function<void(std::string_view)> on_open_url{};
  std::function<void(std::string)> on_show_toast{};

  std::vector<Rect> clip_stack{};
  std::vector<HitTarget> hits{};
  std::vector<ScrollRegion> scroll_regions{};

  /// Push a logical clip rectangle onto both the GPU DrawList and hit-test clip stack.
  void push_clip(Rect r);

  /// Pop the topmost clip rectangle from both the GPU DrawList and hit-test clip stack.
  void pop_clip();

  /// Active intersected clip rectangle in logical coordinates.
  [[nodiscard]] Rect current_clip() const noexcept;

  /// True when the mouse lies inside the clip-intersected rectangle.
  [[nodiscard]] bool is_hovered(Rect r) const noexcept;

  /// Register a clip-intersected Z-ordered click target; updates cursor when hovered.
  void add_hit(Rect r, std::function<void()> on_click, CursorKind cursor = CursorKind::pointer);

  /// Dispatch a click in reverse painter order (topmost clipped target wins).
  bool dispatch_click(float x, float y);

  /// Register a wheel-scrollable pane bound to a raw float scroll offset.
  void register_scroll_region(Rect viewport, float* scroll_y, float max_scroll);

  /// Register a wheel-scrollable pane bound to a smooth ScrollState.
  void register_scroll_region(Rect viewport, ScrollState* state);

  /// Dispatch a mouse wheel event to the topmost scroll region under (x, y).
  bool dispatch_wheel(float x, float y, float delta_y, float step_px = 48.0F);

  /// Dispatch the frame's stored wheel_dy at (mouse_x, mouse_y).
  bool dispatch_wheel(float step_px = 48.0F);

  /// Queue a floating tooltip rendered above everything at end of frame.
  void set_tooltip(Rect anchor, std::string text);

  /// Display a floating toast banner and forward to on_show_toast if connected.
  void show_toast(std::string text, float duration_sec = 2.6F);

  /// Copy UTF-8 text to the host clipboard callback if connected.
  void copy_text(std::string_view text);

  /// Open an external URL via the host callback if connected.
  void open_url(std::string_view url);

  /// Escalate frame scheduling demand for the current frame.
  void request_frame(FrameDemand demand) noexcept {
    if (static_cast<std::uint8_t>(demand) > static_cast<std::uint8_t>(frame_demand)) {
      frame_demand = demand;
    }
  }

  /// Evaluate a keyed spring-damper animation, returning target when motion is unbound.
  [[nodiscard]] float
  spring(std::uint64_t id, float target, SpringPreset preset = kSpringSnappy, bool snap_if_new = true) const noexcept {
    return motion != nullptr ? motion->spring(id, target, preset, snap_if_new) : target;
  }

  /// Evaluate a pixel-coordinate spring animation settling within 0.25px, snapping 1:1 during live window resize.
  [[nodiscard]] float
  spring_px(std::uint64_t id, float target, SpringPreset preset = kSpringResize, bool snap_if_new = true) const noexcept {
    if (motion == nullptr) {
      return target;
    }
    if (window_resizing) {
      motion->snap_spring(id, target);
      return target;
    }
    return motion->spring_px(id, target, preset, snap_if_new);
  }

  /// Evaluate a keyed frame-rate-independent exponential smoother, returning target when unbound.
  [[nodiscard]] float
  smooth(std::uint64_t id, float target, float speed = 16.0F, bool snap_if_new = true) const noexcept {
    return motion != nullptr ? motion->smooth(id, target, speed, snap_if_new) : target;
  }

  /// Accumulate continuous active dwell time for hover-intent gating, returning max_sec when unbound.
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

/// Render a layered-shadow elevated surface with crisp hairline border and subtle dark-mode top inner highlight.
void draw_elevated_surface(UiCtx& ctx,
                           Rect rect,
                           float radius,
                           ElevationTier tier,
                           std::optional<Color> fill_override = std::nullopt,
                           std::optional<Color> border_override = std::nullopt);

/// Update a draggable vertical pane splitter (9px hit gutter, 1:1 drag, double-click spring reset to default).
[[nodiscard]] VerticalSplitterResult begin_vertical_splitter(UiCtx& ctx,
                                                             const VerticalSplitterSpec& spec,
                                                             float& stored_size,
                                                             bool interactive = true);

/// Paint a pixel-aligned hairline splitter with hover-intent accent rail and cursor-tracking minimal grip capsule.
void draw_vertical_splitter(UiCtx& ctx,
                            const VerticalSplitterSpec& spec,
                            const VerticalSplitterResult& res,
                            bool interactive = true);

/// Draw a sleek auto-thinning draggable vertical scrollbar along the right edge of viewport.
void draw_scrollbar(UiCtx& ctx, Rect viewport, ScrollState& state, std::uint64_t id);

/// Draw an optically centered push button with optional leading vector icon.
void draw_button(UiCtx& ctx,
                 Rect rect,
                 std::string_view label,
                 ButtonVariant variant,
                 std::function<void()> on_click,
                 std::optional<IconKind> icon = std::nullopt,
                 bool enabled = true,
                 std::uint64_t id = 0ULL);

/// Draw a crisp square/rounded icon-only button with optional hover tooltip, tactile press feedback, and variant style.
void draw_icon_button(UiCtx& ctx,
                      Rect rect,
                      IconKind icon,
                      std::function<void()> on_click,
                      std::string_view tooltip = {},
                      bool active = false,
                      float icon_size = 16.0F,
                      float radius = 8.0F,
                      std::uint64_t id = 0ULL,
                      IconButtonVariant variant = IconButtonVariant::ghost);

/// Draw a pill-track segmented control with proportionally balanced segment widths.
void draw_segmented_control(UiCtx& ctx,
                            Rect rect,
                            std::span<const std::string_view> labels,
                            int active_idx,
                            std::function<void(int)> on_change,
                            float font_size = type::ui,
                            std::uint64_t id = 0ULL);

/// Draw a compact animated-style toggle switch centered at (cx, cy).
void draw_toggle_row_switch(UiCtx& ctx,
                            float cx,
                            float cy,
                            bool on,
                            std::function<void(bool)> on_toggle,
                            std::uint64_t id = 0ULL);

/// Draw a pill badge at (x, y) and return its rendered logical width.
float draw_badge(UiCtx& ctx,
                 float x,
                 float y,
                 std::string_view text,
                 Color bg,
                 Color fg,
                 float font_size = type::meta,
                 std::optional<Color> border = std::nullopt);

/// Draw a right-aligned indigo unread count pill centered vertically at center_y; returns width.
float draw_unread_pill(UiCtx& ctx, float right_x, float center_y, int count);

/// Draw a rounded search input box with leading search icon and inline clear button.
void draw_search_input(UiCtx& ctx,
                       Rect rect,
                       TextEditor& editor,
                       std::uint64_t id,
                       std::string_view placeholder,
                       bool focused,
                       std::function<void()> on_focus);

/// Draw a single- or multi-line interactive TextEditor field with selection, caret, and IME pre-edit.
void draw_text_box(UiCtx& ctx,
                   Rect rect,
                   TextEditor& editor,
                   std::uint64_t id,
                   std::string_view placeholder,
                   bool focused,
                   std::function<void()> on_focus,
                   float font_size = type::body,
                   bool borderless = false);

/// Draw an expressive 2D vector companion mascot with optional bottom-right cutout status indicator.
void draw_avatar_companion(UiCtx& ctx,
                           float cx,
                           float cy,
                           float size,
                           CompanionId id,
                           CompanionMood mood,
                           bool animate,
                           float bounce = 0.0F,
                           bool show_status_dot = false,
                           AgentOnlineStatus status = AgentOnlineStatus::online,
                           std::optional<Color> status_cutout = std::nullopt);

/// Measure logical width of a compact inline keyboard shortcut keycap chip.
[[nodiscard]] float measure_kbd_chip(UiCtx& ctx, std::string_view label);

/// Draw a compact right-aligned inline keycap chip centered vertically at center_y; returns width.
float draw_kbd_chip(UiCtx& ctx, float right_x, float center_y, std::string_view label);

/// Draw a calm, centered empty state with soft tinted icon badge, title, and optional quiet subtitle.
void draw_empty_state(UiCtx& ctx,
                      Rect rect,
                      IconKind icon,
                      std::string_view title,
                      std::string_view subtitle = {});

/// Draw a crisp circular `#` channel avatar badge.
void draw_avatar_channel(UiCtx& ctx, float cx, float cy, float size, bool highlighted = false);

/// Draw a clean flat surface panel with a crisp 1px hairline border (zero drop shadow).
void draw_card(UiCtx& ctx, Rect rect, float radius = 12.0F, bool elevated = false);

/// Draw a subtle collapsible or static section header row.
void draw_section_header(UiCtx& ctx,
                         Rect rect,
                         std::string_view title,
                         bool collapsible,
                         bool expanded,
                         std::function<void()> on_toggle = {});

/// Draw right-aligned keyboard keycaps (e.g. `Ctrl` + `Shift` + `T`) centered vertically at `center_y`.
void draw_keycap_combo(UiCtx& ctx, float right_x, float center_y, std::span<const std::string_view> keys);

/// Draw a standard Settings row with title, optional description, jump-highlight flash, and right-aligned control.
void draw_settings_row(UiCtx& ctx,
                       float x,
                       float& y,
                       float w,
                       std::string_view title,
                       std::string_view description,
                       float control_w,
                       const std::function<void(Rect control_rect)>& draw_control,
                       float highlight_alpha = 0.0F,
                       bool bottom_divider = true);

/// Draw a logarithmic discrete-stop slider (e.g. context window 16K..2M).
void draw_log_slider(UiCtx& ctx,
                     Rect rect,
                     std::uint64_t id,
                     std::span<const std::uint64_t> stops,
                     std::uint64_t current_value,
                     std::function<void(std::uint64_t)> on_change);

/// Draw a compact select trigger button with current value label and chevron.
void draw_select_button(UiCtx& ctx,
                        Rect rect,
                        std::string_view value_label,
                        bool open,
                        std::function<void()> on_toggle,
                        std::uint64_t id = 0ULL);

/// Draw a floating select popover menu anchored to `anchor` (call outside scroll clip).
void draw_select_popover(UiCtx& ctx,
                         Rect anchor,
                         std::span<const std::string> options,
                         std::string_view selected,
                         std::function<void(std::string)> on_select,
                         std::function<void()> on_close,
                         std::uint64_t id = 0ULL);

/// Draw the frame's deferred hover tooltip on top of all UI layers.
void draw_tooltip_overlay(UiCtx& ctx);

/// Draw the frame's floating toast notification banner on top of all UI layers.
void draw_toast_overlay(UiCtx& ctx);

}  // namespace orangutan::vkui
