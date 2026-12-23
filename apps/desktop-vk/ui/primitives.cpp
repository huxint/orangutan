#include "ui/primitives.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace orangutan::vkui {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

void fill_rgba(float (&dst)[4], Color c) noexcept {
  dst[0] = c.r;
  dst[1] = c.g;
  dst[2] = c.b;
  dst[3] = c.a;
}

[[nodiscard]] constexpr int canonical_icon_id(IconKind kind) noexcept {
  switch (kind) {
    case IconKind::chat:
    case IconKind::rail_chats:
    case IconKind::thread:
      return 0;
    case IconKind::memory:
    case IconKind::rail_memory:
    case IconKind::book:
      return 1;
    case IconKind::bell:
      return 2;
    case IconKind::sparkles:
      return 3;
    case IconKind::settings:
    case IconKind::rail_settings:
      return 4;
    case IconKind::plus:
      return 5;
    case IconKind::send:
    case IconKind::arrow_up:
      return 6;
    case IconKind::arrow_down:
      return 7;
    case IconKind::stop:
      return 8;
    case IconKind::sun:
      return 9;
    case IconKind::moon:
      return 10;
    case IconKind::check:
      return 11;
    case IconKind::trash:
      return 12;
    case IconKind::shield:
      return 13;
    case IconKind::rail_tasks:
    case IconKind::split_tasks:
      return 14;
    case IconKind::folder:
    case IconKind::rail_files:
      return 15;
    case IconKind::rail_agents:
    case IconKind::users:
      return 16;
    case IconKind::rail_usage:
      return 17;
    case IconKind::calendar:
    case IconKind::rail_routines:
      return 18;
    case IconKind::search:
      return 19;
    case IconKind::sidebar_left:
      return 51;
    case IconKind::sidebar_right:
      return 20;
    case IconKind::close:
      return 21;
    case IconKind::edit:
      return 22;
    case IconKind::copy:
      return 23;
    case IconKind::reply:
      return 24;
    case IconKind::smile:
      return 25;
    case IconKind::more_horiz:
      return 26;
    case IconKind::chevron_down:
      return 27;
    case IconKind::chevron_right:
      return 28;
    case IconKind::chevron_up:
      return 29;
    case IconKind::chevron_left:
      return 30;
    case IconKind::paperclip:
      return 31;
    case IconKind::refresh:
      return 32;
    case IconKind::git_branch:
      return 33;
    case IconKind::clock:
      return 34;
    case IconKind::terminal:
      return 35;
    case IconKind::file_code:
      return 36;
    case IconKind::filter:
      return 37;
    case IconKind::external_link:
      return 38;
    case IconKind::sliders:
      return 39;
    case IconKind::heart:
      return 40;
    case IconKind::thumbs_up:
      return 41;
    case IconKind::hash:
      return 42;
    case IconKind::check_circle:
      return 43;
    case IconKind::alert_circle:
      return 44;
    case IconKind::play:
      return 45;
    case IconKind::pause:
      return 46;
    case IconKind::window_min:
      return 47;
    case IconKind::window_max:
      return 48;
    case IconKind::window_restore:
      return 49;
    case IconKind::command:
      return 50;
    case IconKind::new_chat:
      return 52;
    case IconKind::pin:
      return 53;
    case IconKind::bookmark:
      return 54;
    case IconKind::rotate_ccw:
      return 55;
  }
  return 0;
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
  Rect px{r.x * dpr_, r.y * dpr_, r.w * dpr_, r.h * dpr_};
  const Rect cur = current_clip_px();
  const float x0 = std::max(cur.x, px.x);
  const float y0 = std::max(cur.y, px.y);
  const float x1 = std::min(cur.x + cur.w, px.x + px.w);
  const float y1 = std::min(cur.y + cur.h, px.y + px.h);
  clip_stack_.push_back(Rect{x0, y0, std::max(0.0F, x1 - x0), std::max(0.0F, y1 - y0)});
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
  if (c.w <= 0.0F || c.h <= 0.0F || opacity_ <= 0.001F) {
    return;
  }
  // Every SDF primitive stores its exact physical-pixel AABB in inst.rect[0..3]; cull fully clipped quads.
  if (inst.rect[2] <= 0.0F || inst.rect[3] <= 0.0F ||
      inst.rect[0] + inst.rect[2] <= c.x || inst.rect[0] >= c.x + c.w ||
      inst.rect[1] + inst.rect[3] <= c.y || inst.rect[1] >= c.y + c.h) {
    return;
  }
  inst.clip[0] = c.x;
  inst.clip[1] = c.y;
  inst.clip[2] = c.w;
  inst.clip[3] = c.h;
  inst.params[3] *= opacity_;
  instances_.push_back(inst);
}

void DrawList::rect(Rect r, float radius, Color fill, Color border, float border_w) {
  rect_radii(r, radius, radius, radius, radius, fill, border, border_w);
}

void DrawList::rect_radii(Rect r, float tl, float tr, float br, float bl, Color fill, Color border, float border_w) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  UiInstance inst{};
  inst.rect[0] = r.x * dpr_;
  inst.rect[1] = r.y * dpr_;
  inst.rect[2] = r.w * dpr_;
  inst.rect[3] = r.h * dpr_;
  inst.radii[0] = tl * dpr_;
  inst.radii[1] = tr * dpr_;
  inst.radii[2] = br * dpr_;
  inst.radii[3] = bl * dpr_;
  fill_rgba(inst.color, fill);
  fill_rgba(inst.color2, border);
  inst.params[0] = 0.0F;
  inst.params[1] = border_w * dpr_;
  inst.params[2] = 0.0F;
  inst.params[3] = 1.0F;
  emit(inst);
}

void DrawList::rect_gradient(Rect r, float radius, Color top, Color bottom) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  UiInstance inst{};
  inst.rect[0] = r.x * dpr_;
  inst.rect[1] = r.y * dpr_;
  inst.rect[2] = r.w * dpr_;
  inst.rect[3] = r.h * dpr_;
  const float rad = radius * dpr_;
  inst.radii[0] = rad;
  inst.radii[1] = rad;
  inst.radii[2] = rad;
  inst.radii[3] = rad;
  fill_rgba(inst.color, top);
  fill_rgba(inst.color2, bottom);
  inst.uv[0] = 0.0F;
  inst.params[0] = 3.0F;
  inst.params[3] = 1.0F;
  emit(inst);
}

void DrawList::rect_gradient_h(Rect r, float radius, Color left, Color right) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  UiInstance inst{};
  inst.rect[0] = r.x * dpr_;
  inst.rect[1] = r.y * dpr_;
  inst.rect[2] = r.w * dpr_;
  inst.rect[3] = r.h * dpr_;
  const float rad = radius * dpr_;
  inst.radii[0] = rad;
  inst.radii[1] = rad;
  inst.radii[2] = rad;
  inst.radii[3] = rad;
  fill_rgba(inst.color, left);
  fill_rgba(inst.color2, right);
  inst.uv[0] = 1.0F;
  inst.params[0] = 3.0F;
  inst.params[3] = 1.0F;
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
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  UiInstance inst{};
  inst.rect[0] = r.x * dpr_;
  inst.rect[1] = r.y * dpr_;
  inst.rect[2] = r.w * dpr_;
  inst.rect[3] = r.h * dpr_;
  inst.radii[0] = tl * dpr_;
  inst.radii[1] = tr * dpr_;
  inst.radii[2] = br * dpr_;
  inst.radii[3] = bl * dpr_;
  fill_rgba(inst.color, fill);
  fill_rgba(inst.color2, stripe);
  inst.uv[0] = std::max(stripe_spacing, 2.0F) * dpr_;
  inst.uv[1] = std::clamp(stripe_ratio, 0.08F, 0.92F);
  inst.uv[2] = angle_rad;
  inst.params[0] = 8.0F;
  inst.params[3] = 1.0F;
  emit(inst);
}

void DrawList::shadow(Rect r, float radius, float blur, float offset_y, Color color) {
  if (r.w <= 0.0F || r.h <= 0.0F || blur <= 0.0F) {
    return;
  }
  UiInstance inst{};
  inst.rect[0] = (r.x - blur) * dpr_;
  inst.rect[1] = (r.y + offset_y - blur) * dpr_;
  inst.rect[2] = (r.w + blur * 2.0F) * dpr_;
  inst.rect[3] = (r.h + blur * 2.0F) * dpr_;
  const float rad = radius * dpr_;
  inst.radii[0] = rad;
  inst.radii[1] = rad;
  inst.radii[2] = rad;
  inst.radii[3] = rad;
  fill_rgba(inst.color, color);
  inst.params[0] = 2.0F;
  inst.params[2] = blur * dpr_;
  inst.params[3] = 1.0F;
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

void DrawList::ellipse(float cx, float cy, float rx, float ry, Color fill, Color border, float border_w) {
  if (rx <= 0.0F || ry <= 0.0F) {
    return;
  }
  rect(Rect{cx - rx, cy - ry, rx * 2.0F, ry * 2.0F}, std::min(rx, ry), fill, border, border_w);
}

void DrawList::triangle(float x0, float y0, float x1, float y1, float x2, float y2, Color fill, float round_r) {
  const float pad = round_r + 2.0F;
  const float min_x = std::min({x0, x1, x2}) - pad;
  const float min_y = std::min({y0, y1, y2}) - pad;
  const float max_x = std::max({x0, x1, x2}) + pad;
  const float max_y = std::max({y0, y1, y2}) + pad;
  const float w = std::max(max_x - min_x, 1.0F);
  const float h = std::max(max_y - min_y, 1.0F);

  UiInstance inst{};
  inst.rect[0] = min_x * dpr_;
  inst.rect[1] = min_y * dpr_;
  inst.rect[2] = w * dpr_;
  inst.rect[3] = h * dpr_;
  inst.radii[0] = (x0 - min_x) / w;
  inst.radii[1] = (y0 - min_y) / h;
  inst.radii[2] = (x1 - min_x) / w;
  inst.radii[3] = (y1 - min_y) / h;
  fill_rgba(inst.color, fill);
  inst.color2[0] = (x2 - min_x) / w;
  inst.color2[1] = (y2 - min_y) / h;
  inst.params[0] = 4.0F;
  inst.params[2] = round_r * dpr_;
  inst.params[3] = 1.0F;
  emit(inst);
}

void DrawList::line(float x0, float y0, float x1, float y1, float thickness, Color color) {
  const float pad = thickness + 2.0F;
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  const float w = std::max(max_x - min_x, 1.0F);
  const float h = std::max(max_y - min_y, 1.0F);

  UiInstance inst{};
  inst.rect[0] = min_x * dpr_;
  inst.rect[1] = min_y * dpr_;
  inst.rect[2] = w * dpr_;
  inst.rect[3] = h * dpr_;
  inst.radii[0] = (x0 - min_x) / w;
  inst.radii[1] = (y0 - min_y) / h;
  inst.radii[2] = (x1 - min_x) / w;
  inst.radii[3] = (y1 - min_y) / h;
  fill_rgba(inst.color, color);
  inst.params[0] = 5.0F;
  inst.params[1] = thickness * dpr_;
  inst.params[3] = 1.0F;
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
  const float pad = thickness + 2.0F;
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  const float w = std::max(max_x - min_x, 1.0F);
  const float h = std::max(max_y - min_y, 1.0F);

  UiInstance inst{};
  inst.rect[0] = min_x * dpr_;
  inst.rect[1] = min_y * dpr_;
  inst.rect[2] = w * dpr_;
  inst.rect[3] = h * dpr_;
  inst.radii[0] = (x0 - min_x) / w;
  inst.radii[1] = (y0 - min_y) / h;
  inst.radii[2] = (x1 - min_x) / w;
  inst.radii[3] = (y1 - min_y) / h;
  fill_rgba(inst.color, color);
  inst.uv[0] = std::max(dash_len, 0.0F) * dpr_;
  inst.uv[1] = std::max(gap_len, 1.0F) * dpr_;
  inst.uv[2] = phase * dpr_;
  inst.params[0] = 9.0F;
  inst.params[1] = thickness * dpr_;
  inst.params[3] = 1.0F;
  emit(inst);
}

void DrawList::arc(float cx, float cy, float radius, float start_rad, float sweep_rad, float thickness, Color color) {
  const float pad = thickness + 2.0F;
  const float half = radius + pad;
  UiInstance inst{};
  inst.rect[0] = (cx - half) * dpr_;
  inst.rect[1] = (cy - half) * dpr_;
  inst.rect[2] = (half * 2.0F) * dpr_;
  inst.rect[3] = (half * 2.0F) * dpr_;
  fill_rgba(inst.color, color);
  inst.uv[0] = start_rad;
  inst.uv[1] = sweep_rad;
  inst.params[0] = 6.0F;
  inst.params[1] = thickness * dpr_;
  inst.params[2] = radius * dpr_;
  inst.params[3] = 1.0F;
  emit(inst);
}

void DrawList::glyph(Rect r, float u0, float v0, float u1, float v1, Color color, float gamma) {
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  UiInstance inst{};
  inst.rect[0] = r.x * dpr_;
  inst.rect[1] = r.y * dpr_;
  inst.rect[2] = r.w * dpr_;
  inst.rect[3] = r.h * dpr_;
  fill_rgba(inst.color, color);
  inst.uv[0] = u0;
  inst.uv[1] = v0;
  inst.uv[2] = u1;
  inst.uv[3] = v1;
  inst.params[0] = 1.0F;
  inst.params[2] = gamma;
  inst.params[3] = 1.0F;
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
  if (r.w <= 0.0F || r.h <= 0.0F) {
    return;
  }
  if (effect == GlyphRevealEffect::none ||
      (effect == GlyphRevealEffect::blur_in && effect_param_px <= 0.02F) ||
      (effect == GlyphRevealEffect::pixel_trail && effect_param_px <= 1.02F)) {
    glyph(r, u0, v0, u1, v1, color, gamma);
    return;
  }

  const float param_phys = effect_param_px * dpr_;
  const float pad_phys = (effect == GlyphRevealEffect::blur_in)
                             ? std::ceil(param_phys * 1.65F + 1.5F)
                             : std::ceil(param_phys * 0.5F + 1.0F);

  UiInstance inst{};
  inst.rect[0] = r.x * dpr_ - pad_phys;
  inst.rect[1] = r.y * dpr_ - pad_phys;
  inst.rect[2] = r.w * dpr_ + pad_phys * 2.0F;
  inst.rect[3] = r.h * dpr_ + pad_phys * 2.0F;
  inst.radii[0] = param_phys;
  inst.radii[1] = pad_phys;
  fill_rgba(inst.color, color);
  inst.uv[0] = u0;
  inst.uv[1] = v0;
  inst.uv[2] = u1;
  inst.uv[3] = v1;
  inst.params[0] = 1.0F;
  inst.params[1] = static_cast<float>(effect);
  inst.params[2] = gamma;
  inst.params[3] = 1.0F;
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
  if (size <= 0.0F || color.a <= 0.001F) {
    return;
  }
  const float s = (stroke_w > 0.0F) ? stroke_w : std::clamp(size * (1.85F / 24.0F), 1.05F, 2.15F);
  const float half = size * 0.5F;

  UiInstance inst{};
  inst.rect[0] = (cx - half) * dpr_;
  inst.rect[1] = (cy - half) * dpr_;
  inst.rect[2] = size * dpr_;
  inst.rect[3] = size * dpr_;
  fill_rgba(inst.color, color);
  inst.params[0] = 10.0F;
  inst.params[1] = (filled ? -s : s) * dpr_;
  inst.params[2] = static_cast<float>(canonical_icon_id(kind));
  inst.params[3] = 1.0F;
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
  // Expressive pure analytical 2D vector mascot (kind == 7) — razor-sharp from 18px to 128px.
  const float scale = 1.0F + hover_amount * 0.055F;
  const float half = r * 1.24F * scale;

  UiInstance inst{};
  inst.rect[0] = (cx - half) * dpr_;
  inst.rect[1] = (cy - half) * dpr_;
  inst.rect[2] = (half * 2.0F) * dpr_;
  inst.rect[3] = (half * 2.0F) * dpr_;

  inst.radii[0] = pose.look_x;
  inst.radii[1] = pose.look_y;
  inst.radii[2] = pose.hop_y;
  inst.radii[3] = pose.blink;

  inst.color[0] = static_cast<float>(variant_idx < 8U ? variant_idx : 0U);
  inst.color[1] = animate ? time_sec : 0.0F;
  inst.color[2] = static_cast<float>(mood_idx);
  inst.color[3] = dark_surface_ ? 1.0F : 0.0F;

  inst.color2[0] = pose.breath;
  inst.color2[1] = pose.tilt;
  inst.color2[2] = pose.happy;
  inst.color2[3] = hover_amount;

  inst.uv[0] = static_cast<float>(behavior_idx < 6U ? behavior_idx : 0U);
  inst.uv[1] = 0.0F;
  inst.uv[2] = 0.0F;
  inst.uv[3] = 0.0F;

  inst.params[0] = 7.0F;
  inst.params[1] = static_cast<float>(palette_idx < 10U ? palette_idx : 0U);
  inst.params[2] = static_cast<float>(accessory_idx < 8U ? accessory_idx : 0U);
  inst.params[3] = 1.0F;
  emit(inst);
}

}  // namespace orangutan::vkui
