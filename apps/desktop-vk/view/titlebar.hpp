#pragma once

#include <functional>

#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

/// Persistent layout hit-test state for the borderless custom titlebar.
struct TitlebarState {
  Rect search_rect{};
  Rect controls_rect{};

  /// True when a logical point lies in the draggable empty region of the titlebar.
  [[nodiscard]] bool
  is_drag_point(float x, float y, float logical_w, bool modal_open, bool maximized = false) const noexcept;
};

/// Callbacks and inputs wired into the borderless custom titlebar.
struct TitlebarCallbacks {
  bool window_focused{true};
  bool window_maximized{false};
  bool palette_open{false};
  bool double_clicked{false};
  std::function<void()> on_open_palette{};
  std::function<void()> on_minimize{};
  std::function<void()> on_toggle_maximize{};
  std::function<void()> on_close{};
};

/// Render the borderless pure-Vulkan CSD titlebar directly on outer chrome (`theme.bg`, zero bottom divider).
void render_titlebar(UiCtx& ctx, Rect area, TitlebarState& state, const TitlebarCallbacks& cbs);

}  // namespace orangutan::vkui
