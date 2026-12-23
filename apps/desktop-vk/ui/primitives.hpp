#pragma once

#include <cstdint>
#include <vector>

#include "ui/geometry.hpp"
#include "ui/icons.hpp"
#include "ui/stream_reveal.hpp"
#include "ui/theme.hpp"

namespace orangutan::vkui {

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

/// Generic 2D vector mascot pose fed to the GPU analytical SDF mascot shader (`kind == 7`).
struct MascotPose2D {
  float look_x{0.0F};
  float look_y{0.0F};
  float hop_y{0.0F};
  float blink{0.0F};
  float breath{0.0F};
  float tilt{0.0F};
  float happy{0.0F};
};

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

  /// Emits an analytical 2D SDF vector mascot instance (`variant_idx` 0..7, `mood_idx` 0..4)
  /// with optional studio palette (`0..9`), accessory (`0..7`), and behavior energy (`0..5`).
  void mascot(std::uint8_t variant_idx,
              std::uint8_t mood_idx,
              float cx,
              float cy,
              float radius,
              float time_sec,
              bool animate,
              float hover_amount,
              const MascotPose2D& pose,
              std::uint8_t palette_idx = 0U,
              std::uint8_t accessory_idx = 0U,
              std::uint8_t behavior_idx = 0U);

  void set_dark_surface(bool dark) noexcept {
    dark_surface_ = dark;
  }
  void set_cursor(float x, float y) noexcept {
    cursor_x_ = x;
    cursor_y_ = y;
  }
  [[nodiscard]] float cursor_x() const noexcept {
    return cursor_x_;
  }
  [[nodiscard]] float cursor_y() const noexcept {
    return cursor_y_;
  }
  void set_window_corner_radius(float logical_radius) noexcept {
    window_corner_radius_px_ = logical_radius > 0.0F ? (logical_radius * dpr_) : 0.0F;
  }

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
