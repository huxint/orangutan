#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

/// Visual hierarchy variants for reusable borderless tonal push buttons.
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

/// Optical surface elevation levels for layered shadows (used for floating overlays & popovers).
enum class ElevationTier : std::uint8_t {
  card = 0,
  popover,
  modal,
  toast,
};

/// Configuration for a quiet draggable vertical pane splitter (invisible at rest, grip fades in on hover/drag).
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

/// Render a layered-shadow elevated surface with whisper edge for floating overlays (popovers, modals, toasts).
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

/// Paint a line-free splitter: invisible at rest, revealing a minimal rounded accent grip capsule on hover/drag.
void draw_vertical_splitter(UiCtx& ctx,
                            const VerticalSplitterSpec& spec,
                            const VerticalSplitterResult& res,
                            bool interactive = true);

/// Draw a sleek auto-thinning draggable vertical scrollbar along the right edge of viewport.
void draw_scrollbar(UiCtx& ctx, Rect viewport, ScrollState& state, std::uint64_t id);

/// Draw an optically centered borderless tonal push button with optional leading vector icon.
void draw_button(UiCtx& ctx,
                 Rect rect,
                 std::string_view label,
                 ButtonVariant variant,
                 std::function<void()> on_click,
                 std::optional<IconKind> icon = std::nullopt,
                 bool enabled = true,
                 std::uint64_t id = 0ULL);

/// Draw a crisp borderless icon-only button with optional hover tooltip and tactile press feedback.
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

/// Draw a borderless tonal pill-track segmented control with spring-gliding thumb.
void draw_segmented_control(UiCtx& ctx,
                            Rect rect,
                            std::span<const std::string_view> labels,
                            int active_idx,
                            std::function<void(int)> on_change,
                            float font_size = type::ui,
                            std::uint64_t id = 0ULL);

/// Draw a compact animated toggle switch centered at (cx, cy).
void draw_toggle_row_switch(UiCtx& ctx,
                            float cx,
                            float cy,
                            bool on,
                            std::function<void(bool)> on_toggle,
                            std::uint64_t id = 0ULL);

/// Draw a borderless tonal pill badge at (x, y) and return its rendered logical width.
float draw_badge(UiCtx& ctx,
                 float x,
                 float y,
                 std::string_view text,
                 Color bg,
                 Color fg,
                 float font_size = type::meta,
                 std::optional<Color> border = std::nullopt);

/// Draw a right-aligned accent unread count pill centered vertically at center_y; returns width.
float draw_unread_pill(UiCtx& ctx, float right_x, float center_y, int count);

/// Draw a borderless tonal search input capsule with leading search icon and inline clear button.
void draw_search_input(UiCtx& ctx,
                       Rect rect,
                       TextEditor& editor,
                       std::uint64_t id,
                       std::string_view placeholder,
                       bool focused,
                       std::function<void()> on_focus);

/// Draw a single- or multi-line interactive TextEditor field with tonal fill, selection, caret, and IME pre-edit.
void draw_text_box(UiCtx& ctx,
                   Rect rect,
                   TextEditor& editor,
                   std::uint64_t id,
                   std::string_view placeholder,
                   bool focused,
                   std::function<void()> on_focus,
                   float font_size = type::body,
                   bool borderless = false);

/// Measure logical width of a compact inline keyboard shortcut keycap chip.
[[nodiscard]] float measure_kbd_chip(UiCtx& ctx, std::string_view label);

/// Draw a compact right-aligned borderless tonal keycap chip centered vertically at center_y; returns width.
float draw_kbd_chip(UiCtx& ctx, float right_x, float center_y, std::string_view label);

/// Draw a calm, centered empty state with soft tonal icon badge, title, and optional quiet subtitle.
void draw_empty_state(UiCtx& ctx,
                      Rect rect,
                      IconKind icon,
                      std::string_view title,
                      std::string_view subtitle = {});

/// Draw a calm borderless tonal container card (`th.panel` / `th.surface`).
void draw_card(UiCtx& ctx, Rect rect, float radius = 12.0F, bool elevated = false);

/// Draw a subtle collapsible or static section header row.
void draw_section_header(UiCtx& ctx,
                         Rect rect,
                         std::string_view title,
                         bool collapsible,
                         bool expanded,
                         std::function<void()> on_toggle = {});

/// Draw right-aligned borderless keyboard keycaps (e.g. `Ctrl` + `Shift` + `T`) centered vertically at `center_y`.
void draw_keycap_combo(UiCtx& ctx, float right_x, float center_y, std::span<const std::string_view> keys);

/// Draw a clean Settings row with title, optional description, jump-highlight flash, and right-aligned control.
void draw_settings_row(UiCtx& ctx,
                       float x,
                       float& y,
                       float w,
                       std::string_view title,
                       std::string_view description,
                       float control_w,
                       const std::function<void(Rect control_rect)>& draw_control,
                       float highlight_alpha = 0.0F,
                       bool bottom_divider = false);

/// Draw a logarithmic discrete-stop slider (e.g. context window 16K..2M).
void draw_log_slider(UiCtx& ctx,
                     Rect rect,
                     std::uint64_t id,
                     std::span<const std::uint64_t> stops,
                     std::uint64_t current_value,
                     std::function<void(std::uint64_t)> on_change);

/// Draw a borderless tonal select trigger button with current value label and chevron.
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

/// Draw the frame's floating toast notification banner (with optional Undo/action button) on top of all UI layers.
void draw_toast_overlay(UiCtx& ctx);

/// Draw a floating native right-click context menu anchored at `(anchor_x, anchor_y)` clamped inside the viewport.
void draw_context_menu_overlay(UiCtx& ctx,
                               float anchor_x,
                               float anchor_y,
                               const std::vector<ContextMenuItem>& items,
                               std::function<void()> on_close);

}  // namespace orangutan::vkui
