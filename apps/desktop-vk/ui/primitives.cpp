#include "ui/primitives.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace orangutan::vkui {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kAlphaEpsilon = 0.001F;

[[nodiscard]] constexpr std::array<float, 4> to_rgba(Color c) noexcept {
  return {c.r, c.g, c.b, c.a};
}

}  // namespace

void DrawList::clear(float viewport_w, float viewport_h, float dpr) noexcept {
  dpr_ = std::max(dpr, 0.5F);
  opacity_ = 1.0F;
  window_corner_radius_px_ = 0.0F;
  root_clip_ = Rect{0.0F, 0.0F, viewport_w * dpr_, viewport_h * dpr_};
  clip_stack_.clear();
  instances_.clear();
}

void DrawList::set_opacity(float opacity) noexcept {
  opacity_ = std::clamp(opacity, 0.0F, 1.0F);
}

void DrawList::push_clip(Rect r) {
  const Rect px{r.x * dpr_, r.y * dpr_, r.w * dpr_, r.h * dpr_};
  clip_stack_.push_back(intersect_rect(current_clip_px(), px));
}

void DrawList::pop_clip() {
  if (!clip_stack_.empty()) {
    clip_stack_.pop_back();
  }
}

Rect DrawList::current_clip_px() const noexcept {
  return clip_stack_.empty() ? root_clip_ : clip_stack_.back();
}

void DrawList::emit(UiInstance inst) {
  const Rect c = current_clip_px();
  if (c.w <= 0.0F || c.h <= 0.0F || opacity_ <= kAlphaEpsilon) {
    return;
  }
  // Every SDF primitive stores its physical-pixel AABB in inst.rect; cull quads outside the clip rect.
  if (inst.rect[2] <= 0.0F || inst.rect[3] <= 0.0F || inst.rect[0] + inst.rect[2] <= c.x || inst.rect[0] >= c.x + c.w ||
      inst.rect[1] + inst.rect[3] <= c.y || inst.rect[1] >= c.y + c.h) {
    return;
  }
  inst.clip = {c.x, c.y, c.w, c.h};
  inst.params[3] *= opacity_;
  instances_.push_back(inst);
}

void DrawList::rect(Rect r, float radius, Color fill, Color border, float border_w) {
  rect_radii(r, radius, radius, radius, radius, fill, border, border_w);
}

void DrawList::rect_radii(Rect r, float tl, float tr, float br, float bl, Color fill, Color border, float border_w) {
  if (r.w <= 0.0F || r.h <= 0.0F || (fill.a <= kAlphaEpsilon && (border_w <= 0.0F || border.a <= kAlphaEpsilon))) {
    return;
  }
  UiInstance inst{};
  inst.rect = {r.x * dpr_, r.y * dpr_, r.w * dpr_, r.h * dpr_};
  inst.radii = {tl * dpr_, tr * dpr_, br * dpr_, bl * dpr_};
  inst.color = to_rgba(fill);
  inst.color2 = to_rgba(border);
  inst.params = {0.0F, border_w * dpr_, 0.0F, 1.0F};
  emit(inst);
}

void DrawList::rect_gradient(Rect r, float radius, Color top, Color bottom) {
  if (r.w <= 0.0F || r.h <= 0.0F || (top.a <= kAlphaEpsilon && bottom.a <= kAlphaEpsilon)) {
    return;
  }
  UiInstance inst{};
  inst.rect = {r.x * dpr_, r.y * dpr_, r.w * dpr_, r.h * dpr_};
  const float rad = radius * dpr_;
  inst.radii = {rad, rad, rad, rad};
  inst.color = to_rgba(top);
  inst.color2 = to_rgba(bottom);
  inst.uv[0] = 0.0F;
  inst.params = {3.0F, 0.0F, 0.0F, 1.0F};
  emit(inst);
}

void DrawList::rect_gradient_h(Rect r, float radius, Color left, Color right) {
  if (r.w <= 0.0F || r.h <= 0.0F || (left.a <= kAlphaEpsilon && right.a <= kAlphaEpsilon)) {
    return;
  }
  UiInstance inst{};
  inst.rect = {r.x * dpr_, r.y * dpr_, r.w * dpr_, r.h * dpr_};
  const float rad = radius * dpr_;
  inst.radii = {rad, rad, rad, rad};
  inst.color = to_rgba(left);
  inst.color2 = to_rgba(right);
  inst.uv[0] = 1.0F;
  inst.params = {3.0F, 0.0F, 0.0F, 1.0F};
  emit(inst);
}

void DrawList::rect_hatched(Rect r,
                            float radius,
                            Color fill,
                            Color stripe,
                            float stripe_spacing,
                            float stripe_ratio,
                            float angle_rad) {
  rect_hatched_radii(r, radius, radius, radius, radius, fill, stripe, stripe_spacing, stripe_ratio, angle_rad);
}

void DrawList::rect_hatched_radii(Rect r,
                                  float tl,
                                  float tr,
                                  float br,
                                  float bl,
                                  Color fill,
                                  Color stripe,
                                  float stripe_spacing,
                                  float stripe_ratio,
                                  float angle_rad) {
  if (r.w <= 0.0F || r.h <= 0.0F || (fill.a <= kAlphaEpsilon && stripe.a <= kAlphaEpsilon)) {
    return;
  }
  UiInstance inst{};
  inst.rect = {r.x * dpr_, r.y * dpr_, r.w * dpr_, r.h * dpr_};
  inst.radii = {tl * dpr_, tr * dpr_, br * dpr_, bl * dpr_};
  inst.color = to_rgba(fill);
  inst.color2 = to_rgba(stripe);
  inst.uv = {std::max(stripe_spacing, 2.0F) * dpr_, std::clamp(stripe_ratio, 0.08F, 0.92F), angle_rad, 0.0F};
  inst.params = {8.0F, 0.0F, 0.0F, 1.0F};
  emit(inst);
}

void DrawList::shadow(Rect r, float radius, float blur, float offset_y, Color color) {
  if (r.w <= 0.0F || r.h <= 0.0F || blur <= 0.0F || color.a <= kAlphaEpsilon) {
    return;
  }
  UiInstance inst{};
  inst.rect = {(r.x - blur) * dpr_,
               (r.y + offset_y - blur) * dpr_,
               (r.w + blur * 2.0F) * dpr_,
               (r.h + blur * 2.0F) * dpr_};
  const float rad = radius * dpr_;
  inst.radii = {rad, rad, rad, rad};
  inst.color = to_rgba(color);
  inst.params = {2.0F, 0.0F, blur * dpr_, 1.0F};
  emit(inst);
}

void DrawList::circle(float cx, float cy, float radius, Color fill, Color border, float border_w) {
  if (radius <= 0.0F) {
    return;
  }
  rect(Rect{cx - radius, cy - radius, radius * 2.0F, radius * 2.0F}, radius, fill, border, border_w);
}

void DrawList::ring(float cx, float cy, float radius, float thickness, Color color) {
  if (radius <= 0.0F || thickness <= 0.0F) {
    return;
  }
  circle(cx, cy, radius, Color{0, 0, 0, 0}, color, thickness);
}

void DrawList::triangle(float x0, float y0, float x1, float y1, float x2, float y2, Color fill, float round_r) {
  if (fill.a <= kAlphaEpsilon) {
    return;
  }
  const float pad = round_r + 2.0F;
  const float min_x = std::min({x0, x1, x2}) - pad;
  const float min_y = std::min({y0, y1, y2}) - pad;
  const float max_x = std::max({x0, x1, x2}) + pad;
  const float max_y = std::max({y0, y1, y2}) + pad;
  const float w = std::max(max_x - min_x, 1.0F);
  const float h = std::max(max_y - min_y, 1.0F);

  UiInstance inst{};
  inst.rect = {min_x * dpr_, min_y * dpr_, w * dpr_, h * dpr_};
  inst.radii = {(x0 - min_x) / w, (y0 - min_y) / h, (x1 - min_x) / w, (y1 - min_y) / h};
  inst.color = to_rgba(fill);
  inst.color2 = {(x2 - min_x) / w, (y2 - min_y) / h, 0.0F, 0.0F};
  inst.params = {4.0F, 0.0F, round_r * dpr_, 1.0F};
  emit(inst);
}

void DrawList::line(float x0, float y0, float x1, float y1, float thickness, Color color) {
  if (thickness <= 0.0F || color.a <= kAlphaEpsilon) {
    return;
  }
  const float pad = thickness + 2.0F;
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  const float w = std::max(max_x - min_x, 1.0F);
  const float h = std::max(max_y - min_y, 1.0F);

  UiInstance inst{};
  inst.rect = {min_x * dpr_, min_y * dpr_, w * dpr_, h * dpr_};
  inst.radii = {(x0 - min_x) / w, (y0 - min_y) / h, (x1 - min_x) / w, (y1 - min_y) / h};
  inst.color = to_rgba(color);
  inst.params = {5.0F, thickness * dpr_, 0.0F, 1.0F};
  emit(inst);
}

void DrawList::dashed_line(float x0,
                           float y0,
                           float x1,
                           float y1,
                           float thickness,
                           Color color,
                           float dash_len,
                           float gap_len,
                           float phase) {
  if (thickness <= 0.0F || color.a <= kAlphaEpsilon) {
    return;
  }
  const float pad = thickness + 2.0F;
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  const float w = std::max(max_x - min_x, 1.0F);
  const float h = std::max(max_y - min_y, 1.0F);

  UiInstance inst{};
  inst.rect = {min_x * dpr_, min_y * dpr_, w * dpr_, h * dpr_};
  inst.radii = {(x0 - min_x) / w, (y0 - min_y) / h, (x1 - min_x) / w, (y1 - min_y) / h};
  inst.color = to_rgba(color);
  inst.uv = {std::max(dash_len, 0.0F) * dpr_, std::max(gap_len, 1.0F) * dpr_, phase * dpr_, 0.0F};
  inst.params = {9.0F, thickness * dpr_, 0.0F, 1.0F};
  emit(inst);
}

void DrawList::arc(float cx, float cy, float radius, float start_rad, float sweep_rad, float thickness, Color color) {
  if (radius <= 0.0F || thickness <= 0.0F || std::abs(sweep_rad) <= 1e-5F || color.a <= kAlphaEpsilon) {
    return;
  }
  if (sweep_rad < 0.0F) {
    start_rad += sweep_rad;
    sweep_rad = -sweep_rad;
  }
  const float pad = thickness + 2.0F;
  const float half = radius + pad;
  UiInstance inst{};
  inst.rect = {(cx - half) * dpr_, (cy - half) * dpr_, (half * 2.0F) * dpr_, (half * 2.0F) * dpr_};
  inst.color = to_rgba(color);
  inst.uv = {start_rad, sweep_rad, 0.0F, 0.0F};
  inst.params = {6.0F, thickness * dpr_, radius * dpr_, 1.0F};
  emit(inst);
}

void DrawList::glyph(Rect r, float u0, float v0, float u1, float v1, Color color, float gamma) {
  if (r.w <= 0.0F || r.h <= 0.0F || color.a <= kAlphaEpsilon) {
    return;
  }
  UiInstance inst{};
  inst.rect = {r.x * dpr_, r.y * dpr_, r.w * dpr_, r.h * dpr_};
  inst.color = to_rgba(color);
  inst.uv = {u0, v0, u1, v1};
  inst.params = {1.0F, 0.0F, gamma, 1.0F};
  emit(inst);
}

void DrawList::glyph_fx(Rect r,
                        float u0,
                        float v0,
                        float u1,
                        float v1,
                        Color color,
                        GlyphRevealEffect effect,
                        float effect_param_px,
                        float gamma) {
  if (r.w <= 0.0F || r.h <= 0.0F || color.a <= kAlphaEpsilon) {
    return;
  }
  if (effect == GlyphRevealEffect::none || (effect == GlyphRevealEffect::blur_in && effect_param_px <= 0.02F) ||
      (effect == GlyphRevealEffect::pixel_trail && effect_param_px <= 1.02F)) {
    glyph(r, u0, v0, u1, v1, color, gamma);
    return;
  }

  const float param_phys = effect_param_px * dpr_;
  const float pad_phys = (effect == GlyphRevealEffect::blur_in) ? std::ceil(param_phys * 1.65F + 1.5F)
                                                                : std::ceil(param_phys * 0.5F + 1.0F);

  UiInstance inst{};
  inst.rect = {r.x * dpr_ - pad_phys,
               r.y * dpr_ - pad_phys,
               r.w * dpr_ + pad_phys * 2.0F,
               r.h * dpr_ + pad_phys * 2.0F};
  inst.radii = {param_phys, pad_phys, 0.0F, 0.0F};
  inst.color = to_rgba(color);
  inst.uv = {u0, v0, u1, v1};
  inst.params = {1.0F, static_cast<float>(effect), gamma, 1.0F};
  emit(inst);
}

void DrawList::pill(Rect r, Color fill, Color border, float border_w) {
  rect(r, std::min(r.w, r.h) * 0.5F, fill, border, border_w);
}

void DrawList::divider(float x, float y, float w, Color color, float thickness) {
  rect(Rect{x, y, w, thickness}, 0.0F, color);
}

void DrawList::vdivider(float x, float y, float h, Color color, float thickness) {
  rect(Rect{x, y, thickness, h}, 0.0F, color);
}

void DrawList::toggle_switch(Rect r, bool enabled, Color on_track, Color off_track, Color thumb, float knob_t) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  const float t = knob_t >= 0.0F ? std::clamp(knob_t, 0.0F, 1.0F) : (enabled ? 1.0F : 0.0F);
  const Color track = lerp_color(off_track, on_track, t);
  const float rad = r.h * 0.5F;
  rect(r, rad, track);

  const float pad = std::max(2.0F, r.h * 0.11F);
  const float knob_r = std::max(1.0F, rad - pad);
  const float kx0 = r.x + pad + knob_r;
  const float kx1 = r.x + r.w - pad - knob_r;
  const float kx = kx0 + (kx1 - kx0) * t;
  const float ky = r.y + rad;
  shadow(Rect{kx - knob_r, ky - knob_r, knob_r * 2.0F, knob_r * 2.0F},
         knob_r,
         2.0F,
         1.0F,
         Color{0.08F, 0.10F, 0.16F, 0.10F});
  circle(kx, ky, knob_r, thumb);
}

void DrawList::progress_ring(float cx,
                             float cy,
                             float radius,
                             float progress,
                             float thickness,
                             Color track_color,
                             Color fill_color) {
  if (radius <= 0.0F || thickness <= 0.0F) {
    return;
  }
  ring(cx, cy, radius + thickness * 0.5F, thickness, track_color);
  const float clamped = std::clamp(progress, 0.0F, 1.0F);
  if (clamped > 0.005F) {
    arc(cx, cy, radius, -kPi * 0.5F, clamped * kPi * 2.0F, thickness, fill_color);
  }
}

void DrawList::icon(IconKind kind, float cx, float cy, float size, Color color, float stroke_w, bool filled) {
  if (size <= 0.0F || color.a <= kAlphaEpsilon) {
    return;
  }
  const float s = (stroke_w > 0.0F) ? stroke_w : std::clamp(size * (1.85F / 24.0F), 1.05F, 2.15F);
  const float half = size * 0.5F;

  UiInstance inst{};
  inst.rect = {(cx - half) * dpr_, (cy - half) * dpr_, size * dpr_, size * dpr_};
  inst.color = to_rgba(color);
  inst.params = {10.0F, (filled ? -s : s) * dpr_, static_cast<float>(canonical_icon_id(kind)), 1.0F};
  emit(inst);
}

void DrawList::mascot(std::uint8_t variant_idx,
                      std::uint8_t mood_idx,
                      float cx,
                      float cy,
                      float r,
                      float time_sec,
                      bool animate,
                      float hover_amount,
                      const MascotPose2D& pose,
                      std::uint8_t palette_idx,
                      std::uint8_t accessory_idx,
                      std::uint8_t behavior_idx) {
  if (r <= 0.0F) {
    return;
  }
  const float scale = 1.0F + hover_amount * 0.055F;
  const float half = r * 1.24F * scale;

  UiInstance inst{};
  inst.rect = {(cx - half) * dpr_, (cy - half) * dpr_, (half * 2.0F) * dpr_, (half * 2.0F) * dpr_};
  inst.radii = {pose.look_x, pose.look_y, pose.hop_y, pose.blink};
  inst.color = {
      static_cast<float>(variant_idx < 8U ? variant_idx : 0U),
      animate ? time_sec : 0.0F,
      static_cast<float>(mood_idx),
      dark_surface_ ? 1.0F : 0.0F,
  };
  inst.color2 = {pose.breath, pose.tilt, pose.happy, hover_amount};
  inst.uv = {static_cast<float>(behavior_idx < 6U ? behavior_idx : 0U), 0.0F, 0.0F, 0.0F};
  inst.params = {
      7.0F,
      static_cast<float>(palette_idx < 10U ? palette_idx : 0U),
      static_cast<float>(accessory_idx < 8U ? accessory_idx : 0U),
      1.0F,
  };
  emit(inst);
}

}  // namespace orangutan::vkui
