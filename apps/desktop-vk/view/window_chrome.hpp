#pragma once

#include <cstdint>
#include <functional>

#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

/// Width reserved on the right side of whichever top-right pane header hosts the OS window controls.
inline constexpr float kWindowControlsReserve = 116.0F;

/// Motion key for the smooth left sidebar-expand button slide-in across all workspace headers.
inline constexpr std::uint64_t kHeaderSidebarToggleId = widget_id("shell.hdr.sb_toggle_t");

/// Host OS callbacks wired into the integrated borderless CSD window controls.
struct WindowChromeCallbacks {
  bool window_focused{true};
  bool window_maximized{false};
  std::function<void()> on_minimize{};
  std::function<void()> on_toggle_maximize{};
  std::function<void()> on_close{};
};

/// Draw the warm Oran vermilion-orange brand squircle with a crisp inner ring.
void draw_brand_mark(UiCtx& ctx, Rect rect, float focus_t = 1.0F);

/// Draw the integrated Minimize / Maximize-Restore / Close SDF controls anchored to the right edge of `header`.
void draw_window_controls(UiCtx& ctx, Rect header, const WindowChromeCallbacks& cbs, bool draw_separator = true);

/// Smoothly slide in a left sidebar-expand button inside `header` when the sidebar is collapsed; returns left shift px.
[[nodiscard]] float draw_header_sidebar_toggle(UiCtx& ctx,
                                               Rect header,
                                               bool show_toggle,
                                               bool sidebar_open,
                                               std::function<void()> on_toggle,
                                               std::uint64_t btn_id = widget_id("shell.hdr.sidebar"));

}  // namespace orangutan::vkui
