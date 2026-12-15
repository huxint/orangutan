#pragma once

#include <algorithm>

namespace orangutan::vkui {

struct Rect {
  float x{0.0F};
  float y{0.0F};
  float w{0.0F};
  float h{0.0F};

  [[nodiscard]] constexpr float right() const noexcept {
    return x + w;
  }

  [[nodiscard]] constexpr float bottom() const noexcept {
    return y + h;
  }

  [[nodiscard]] constexpr bool contains(float px, float py) const noexcept {
    return px >= x && py >= y && px <= x + w && py <= y + h;
  }

  [[nodiscard]] constexpr Rect inset(float dx, float dy) const noexcept {
    return Rect{x + dx, y + dy, w - dx * 2.0F, h - dy * 2.0F};
  }

  [[nodiscard]] constexpr Rect inset(float d) const noexcept {
    return inset(d, d);
  }

  [[nodiscard]] constexpr Rect expanded(float dx, float dy) const noexcept {
    return Rect{x - dx, y - dy, w + dx * 2.0F, h + dy * 2.0F};
  }

  [[nodiscard]] constexpr Rect translated(float dx, float dy) const noexcept {
    return Rect{x + dx, y + dy, w, h};
  }

  [[nodiscard]] constexpr float center_x() const noexcept {
    return x + w * 0.5F;
  }

  [[nodiscard]] constexpr float center_y() const noexcept {
    return y + h * 0.5F;
  }

  [[nodiscard]] constexpr bool intersects(Rect o) const noexcept {
    return x < o.x + o.w && x + w > o.x && y < o.y + o.h && y + h > o.y;
  }
};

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

/// Rect-cutting layout helpers (remove a strip from `r` and return it).
[[nodiscard]] constexpr Rect cut_left(Rect& r, float w) noexcept {
  const float taken = w < r.w ? (w > 0.0F ? w : 0.0F) : (r.w > 0.0F ? r.w : 0.0F);
  const Rect strip{r.x, r.y, taken, r.h};
  r.x += taken;
  r.w -= taken;
  return strip;
}

[[nodiscard]] constexpr Rect cut_right(Rect& r, float w) noexcept {
  const float taken = w < r.w ? (w > 0.0F ? w : 0.0F) : (r.w > 0.0F ? r.w : 0.0F);
  const Rect strip{r.x + r.w - taken, r.y, taken, r.h};
  r.w -= taken;
  return strip;
}

[[nodiscard]] constexpr Rect cut_top(Rect& r, float h) noexcept {
  const float taken = h < r.h ? (h > 0.0F ? h : 0.0F) : (r.h > 0.0F ? r.h : 0.0F);
  const Rect strip{r.x, r.y, r.w, taken};
  r.y += taken;
  r.h -= taken;
  return strip;
}

[[nodiscard]] constexpr Rect cut_bottom(Rect& r, float h) noexcept {
  const float taken = h < r.h ? (h > 0.0F ? h : 0.0F) : (r.h > 0.0F ? r.h : 0.0F);
  const Rect strip{r.x, r.y + r.h - taken, r.w, taken};
  r.h -= taken;
  return strip;
}

[[nodiscard]] constexpr Rect center_rect(Rect outer, float w, float h) noexcept {
  return Rect{outer.x + (outer.w - w) * 0.5F, outer.y + (outer.h - h) * 0.5F, w, h};
}

/// Fluid reading column computed inside a pane: tightens margins on narrow viewports,
/// caps line length to max_w on wide viewports, and centers harmoniously on ultrawide monitors.
struct ContentColumn {
  float x{0.0F};
  float w{0.0F};
  float pad_x{0.0F};
};

[[nodiscard]] constexpr ContentColumn compute_content_column(Rect pane,
                                                             float max_w,
                                                             float min_pad = 16.0F,
                                                             float max_pad = 40.0F,
                                                             float scrollbar_reserve = 10.0F) noexcept {
  const float usable_pane_w = pane.w > scrollbar_reserve ? (pane.w - scrollbar_reserve) : 0.0F;
  const float raw_pad = usable_pane_w * 0.045F;
  const float pad_x = raw_pad < min_pad ? min_pad : (raw_pad > max_pad ? max_pad : raw_pad);
  const float avail_w = usable_pane_w > pad_x * 2.0F ? (usable_pane_w - pad_x * 2.0F) : 0.0F;
  const float col_w = avail_w < max_w ? avail_w : max_w;
  const float col_x = pane.x + (usable_pane_w - col_w) * 0.5F;
  return ContentColumn{.x = col_x, .w = col_w, .pad_x = pad_x};
}

}  // namespace orangutan::vkui
