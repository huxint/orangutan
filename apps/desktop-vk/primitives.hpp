#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "stream_reveal.hpp"
#include "theme.hpp"

namespace orangutan::vkui {

struct Rect {
  float x{0.0F};
  float y{0.0F};
  float w{0.0F};
  float h{0.0F};

  [[nodiscard]] constexpr bool contains(float px, float py) const noexcept {
    return px >= x && py >= y && px <= x + w && py <= y + h;
  }

  [[nodiscard]] constexpr Rect inset(float dx, float dy) const noexcept {
    return Rect{x + dx, y + dy, w - dx * 2.0F, h - dy * 2.0F};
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

// Matches std430 UiInstance in shaders/ui.vert & ui.frag (112 bytes).
struct alignas(16) UiInstance {
  float rect[4]{0.0F, 0.0F, 0.0F, 0.0F};
  float clip[4]{0.0F, 0.0F, 16384.0F, 16384.0F};
  float radii[4]{0.0F, 0.0F, 0.0F, 0.0F};
  float color[4]{0.0F, 0.0F, 0.0F, 0.0F};
  float color2[4]{0.0F, 0.0F, 0.0F, 0.0F};
  float uv[4]{0.0F, 0.0F, 0.0F, 0.0F};
  float params[4]{0.0F, 0.0F, 0.0F, 1.0F};
};

static_assert(sizeof(UiInstance) == 112);

enum class IconKind : std::uint8_t {
  // Core legacy & common icons
  chat = 0,
  memory,
  bell,
  sparkles,
  settings,
  plus,
  send,
  stop,
  sun,
  moon,
  check,
  trash,
  shield,
  split_tasks,
  folder,

  // Primary navigation rail icons
  rail_chats,
  rail_agents,
  rail_usage,
  rail_tasks,
  rail_memory,
  rail_routines,
  rail_files,
  rail_settings,

  // Chrome, actions, chat toolbar & inspector icons
  search,
  sidebar_left,
  sidebar_right,
  close,
  edit,
  copy,
  reply,
  thread,
  smile,
  more_horiz,
  chevron_down,
  chevron_right,
  chevron_up,
  chevron_left,
  arrow_down,
  arrow_up,
  paperclip,
  refresh,
  git_branch,
  clock,
  calendar,
  terminal,
  book,
  users,
  file_code,
  filter,
  external_link,
  sliders,
  heart,
  thumbs_up,
  hash,
  check_circle,
  alert_circle,
  play,
  pause,

  // Native borderless titlebar & command palette icons
  window_min,
  window_max,
  window_restore,
  command,
};

struct CompanionProfile {
  CompanionId id;
  std::string_view key;
  std::string_view name;
  std::string_view nickname;
  std::string_view role_title;
  std::string_view task_focus;
  std::string_view greeting;
  Color accent;
  Color soft;
};

[[nodiscard]] const CompanionProfile& companion_profile(CompanionId id) noexcept;

class DrawList {
public:
  void clear(float viewport_w, float viewport_h, float dpr = 1.0F) noexcept;

  void push_clip(Rect r);
  void pop_clip();

  void set_opacity(float opacity) noexcept;
  [[nodiscard]] float opacity() const noexcept {
    return opacity_;
  }

  // Analytical 2D SDF primitives
  void rect(Rect r, float radius, Color fill, Color border = Color{0, 0, 0, 0}, float border_w = 0.0F);
  void rect_radii(Rect r,
                  float tl,
                  float tr,
                  float br,
                  float bl,
                  Color fill,
                  Color border = Color{0, 0, 0, 0},
                  float border_w = 0.0F);
  void rect_gradient(Rect r, float radius, Color top, Color bottom);
  void rect_gradient_h(Rect r, float radius, Color left, Color right);
  void rect_hatched(Rect r,
                    float radius,
                    Color fill,
                    Color stripe,
                    float stripe_spacing = 6.0F,
                    float stripe_ratio = 0.38F,
                    float angle_rad = 0.78539816F);
  void rect_hatched_radii(Rect r,
                          float tl,
                          float tr,
                          float br,
                          float bl,
                          Color fill,
                          Color stripe,
                          float stripe_spacing = 6.0F,
                          float stripe_ratio = 0.38F,
                          float angle_rad = 0.78539816F);
  void shadow(Rect r, float radius, float blur, float offset_y, Color color);
  void circle(float cx, float cy, float radius, Color fill, Color border = Color{0, 0, 0, 0}, float border_w = 0.0F);
  void ring(float cx, float cy, float radius, float thickness, Color color);
  void
  ellipse(float cx, float cy, float rx, float ry, Color fill, Color border = Color{0, 0, 0, 0}, float border_w = 0.0F);
  void triangle(float x0, float y0, float x1, float y1, float x2, float y2, Color fill, float round_r = 0.0F);
  void line(float x0, float y0, float x1, float y1, float thickness, Color color);
  void dashed_line(float x0,
                   float y0,
                   float x1,
                   float y1,
                   float thickness,
                   Color color,
                   float dash_len = 4.0F,
                   float gap_len = 4.0F,
                   float phase = 0.0F);
  void arc(float cx, float cy, float radius, float start_rad, float sweep_rad, float thickness, Color color);
  void glyph(Rect r, float u0, float v0, float u1, float v1, Color color, float gamma = 0.86F);
  void glyph_fx(Rect r,
                float u0,
                float v0,
                float u1,
                float v1,
                Color color,
                GlyphRevealEffect effect,
                float effect_param_px,
                float gamma = 0.86F);

  // Crisp composite UI helpers
  void pill(Rect r, Color fill, Color border = Color{0, 0, 0, 0}, float border_w = 0.0F);
  void divider(float x, float y, float w, Color color, float thickness = 1.0F);
  void vdivider(float x, float y, float h, Color color, float thickness = 1.0F);
  void toggle_switch(Rect r, bool enabled, Color on_track, Color off_track, Color thumb, float knob_t = -1.0F);
  void
  progress_ring(float cx, float cy, float radius, float progress, float thickness, Color track_color, Color fill_color);

  // Unified optically-balanced SDF vector icon renderer (uniform ~1.85/24 optical stroke, optional filled variant)
  void icon(IconKind kind, float cx, float cy, float size, Color color, float stroke_w = 0.0F, bool filled = false);

  void set_dark_surface(bool dark) noexcept {
    dark_surface_ = dark;
  }
  void set_cursor(float x, float y) noexcept {
    cursor_x_ = x;
    cursor_y_ = y;
  }
  void set_window_corner_radius(float logical_radius) noexcept {
    window_corner_radius_px_ = logical_radius > 0.0F ? (logical_radius * dpr_) : 0.0F;
  }

  /// Renders an expressive animated 2D vector mascot via pure analytical 2D SDFs.
  void companion(CompanionId id,
                 float cx,
                 float cy,
                 float radius,
                 CompanionMood mood,
                 float time_sec,
                 bool animate = true,
                 float pet_bounce = 0.0F,
                 float hover_amount = 0.0F);

  [[nodiscard]] const std::vector<UiInstance>& instances() const noexcept {
    return instances_;
  }
  [[nodiscard]] float dpr() const noexcept {
    return dpr_;
  }
  [[nodiscard]] float window_corner_radius_px() const noexcept {
    return window_corner_radius_px_;
  }

private:
  [[nodiscard]] Rect current_clip_px() const noexcept;
  void emit(UiInstance inst);

  float dpr_{1.0F};
  float opacity_{1.0F};
  float window_corner_radius_px_{0.0F};
  bool dark_surface_{false};
  float cursor_x_{-1.0F};
  float cursor_y_{-1.0F};
  Rect root_clip_{0.0F, 0.0F, 16384.0F, 16384.0F};
  std::vector<Rect> clip_stack_;
  std::vector<UiInstance> instances_;
};

}  // namespace orangutan::vkui
