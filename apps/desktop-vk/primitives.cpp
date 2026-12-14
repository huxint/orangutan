#include "primitives.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace orangutan::vkui {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

constexpr std::array<CompanionProfile, 6> kProfiles{{
    {
        .id = CompanionId::oran,
        .key = "oran",
        .name = "Oran",
        .nickname = "小橙",
        .role_title = "主伙伴 · 领队",
        .task_focus = "理解你的目标、把复杂想法拆解为子任务并统筹小队协作",
        .greeting = "嗨！今天想一起推进什么事？直接说，我们来拆分落地。",
        .accent = hex(0xEF6E38),
        .soft = hex(0xFDF0EA),
    },
    {
        .id = CompanionId::scout,
        .key = "scout",
        .name = "Scout",
        .nickname = "阿探",
        .role_title = "调研队员",
        .task_focus = "接手调研、对比方案、摸清上下文与关键线索的子任务",
        .greeting = "需要查资料、翻线索或对比方案？把探索任务分给我吧！",
        .accent = hex(0xD99B1E),
        .soft = hex(0xFDF6E4),
    },
    {
        .id = CompanionId::moss,
        .key = "moss",
        .name = "Moss",
        .nickname = "小苔",
        .role_title = "沉淀队员",
        .task_focus = "接手整理纪要、提炼偏好与沉淀长期知识的子任务",
        .greeting = "重要的想法和偏好，我会安静整理成清晰的笔记留下来。",
        .accent = hex(0x2F9E6E),
        .soft = hex(0xE8F7F0),
    },
    {
        .id = CompanionId::fern,
        .key = "fern",
        .name = "Fern",
        .nickname = "小蕨",
        .role_title = "执行队员",
        .task_focus = "接手起草文案、编写改动与推动方案成形的落地子任务",
        .greeting = "拆好步骤就交给我动手实现，干净利落交付给你。",
        .accent = hex(0x3B82F6),
        .soft = hex(0xEBF3FF),
    },
    {
        .id = CompanionId::pebble,
        .key = "pebble",
        .name = "Pebble",
        .nickname = "石墩",
        .role_title = "把关队员",
        .task_focus = "接手复核细节、检查边界风险与关键操作确认的子任务",
        .greeting = "涉及关键改动或外部动作前，我都会帮你稳稳把关。",
        .accent = hex(0xDC4C3E),
        .soft = hex(0xFDEEEB),
    },
    {
        .id = CompanionId::pip,
        .key = "pip",
        .name = "Pip",
        .nickname = "啾啾",
        .role_title = "节奏队员",
        .task_focus = "接手里程碑跟进、时间提醒与收尾闭环的小队子任务",
        .greeting = "啾啾！日程、跟进和轻量提醒都交给我，绝不漏掉重要节点。",
        .accent = hex(0x7C56E5),
        .soft = hex(0xF2EEFD),
    },
}};

void fill_rgba(float (&dst)[4], Color c) noexcept {
  dst[0] = c.r;
  dst[1] = c.g;
  dst[2] = c.b;
  dst[3] = c.a;
}

struct MascotPose2D {
  float look_x{0.0F};
  float look_y{0.0F};
  float hop_y{0.0F};
  float blink{0.0F};
  float breath{0.0F};
  float tilt{0.0F};
  float happy{0.0F};
};

[[nodiscard]] MascotPose2D compute_mascot_pose(CompanionId id,
                                               CompanionMood mood,
                                               float time_sec,
                                               bool animate,
                                               float pet_bounce,
                                               float hover_amount,
                                               float look_dx,
                                               float look_dy) noexcept {
  MascotPose2D pose{};
  const float idx_f = static_cast<float>(id);
  const float phase = animate ? time_sec : 0.0F;

  if (animate) {
    // Calm organic breathing wave
    pose.breath = std::sin(phase * 2.1F + idx_f * 1.17F);

    // Periodic smooth blinking (~every 3.9-5.1s, 170ms duration)
    const float blink_period = 3.9F + std::fmod(idx_f * 0.43F, 1.2F);
    const float bt = std::fmod(phase + idx_f * 1.37F, blink_period);
    if (bt > blink_period - 0.17F) {
      const float u = (bt - (blink_period - 0.17F)) / 0.17F;
      pose.blink = std::sin(u * kPi);
    }

    // Staggered subtle idle micro-motion every ~5.2-6.8s
    const float period = 5.2F + std::fmod(idx_f * 0.71F, 1.6F);
    const float t_mod = std::fmod(phase + idx_f * 2.05F, period);
    const int cycle = static_cast<int>((phase + idx_f * 2.05F) / period) + static_cast<int>(id) * 3;
    const int action = cycle % 3;

    if (action == 0 && t_mod < 1.35F) {
      const float env = std::sin((t_mod / 1.35F) * kPi);
      const float dir = ((cycle / 3) % 2 == 0) ? 1.0F : -1.0F;
      pose.look_x += dir * 0.45F * env;
      pose.tilt += dir * 0.055F * env;
    } else if (action == 1 && t_mod < 1.15F) {
      const float env = std::sin((t_mod / 1.15F) * kPi);
      const float dir = ((cycle / 3) % 2 == 0) ? 1.0F : -1.0F;
      pose.tilt += dir * 0.085F * env * env;
    } else if (action == 2 && t_mod < 0.72F) {
      const float u = t_mod / 0.72F;
      if (u < 0.20F) {
        pose.breath -= 1.8F * std::sin((u / 0.20F) * kPi);
      } else if (u < 0.80F) {
        const float air = (u - 0.20F) / 0.60F;
        pose.hop_y += 0.12F * std::sin(air * kPi);
        pose.tilt += 0.045F * std::sin(air * kPi * 2.0F);
      } else {
        const float land = (u - 0.80F) / 0.20F;
        pose.breath -= 1.4F * std::sin(land * kPi);
      }
    }

    // Mood-responsive liveliness
    if (mood == CompanionMood::working) {
      pose.hop_y += 0.035F * std::abs(std::sin(phase * 4.2F + idx_f));
      pose.tilt += 0.055F * std::sin(phase * 3.6F);
    } else if (mood == CompanionMood::thinking) {
      pose.tilt += 0.065F * std::sin(phase * 1.7F + idx_f);
      pose.breath *= 0.7F;
    } else if (mood == CompanionMood::celebrating) {
      pose.hop_y += 0.10F * std::abs(std::sin(phase * 5.2F));
      pose.tilt += 0.08F * std::sin(phase * 5.2F);
      pose.happy = 1.0F;
    }
  }

  // Real-time 2D cursor gaze tracking + hover & click-to-pet delight
  pose.look_x = std::clamp(pose.look_x + std::clamp(look_dx, -1.0F, 1.0F) * 0.75F, -1.0F, 1.0F);
  pose.look_y = std::clamp(pose.look_y + std::clamp(look_dy, -1.0F, 1.0F) * 0.65F, -1.0F, 1.0F);

  if (hover_amount > 0.0F) {
    pose.tilt += 0.06F * hover_amount;
    pose.hop_y += 0.03F * hover_amount;
  }
  if (pet_bounce > 0.0F) {
    const float s = std::sin(pet_bounce * kPi);
    pose.hop_y += 0.16F * s;
    pose.tilt += 0.12F * std::sin(pet_bounce * kPi * 2.0F);
    pose.happy = std::max(pose.happy, s);
  }
  return pose;
}

}  // namespace

const CompanionProfile& companion_profile(CompanionId id) noexcept {
  const auto idx = static_cast<std::size_t>(id);
  return kProfiles[idx < kProfiles.size() ? idx : 0];
}

void DrawList::clear(float viewport_w, float viewport_h, float dpr) noexcept {
  dpr_ = std::max(dpr, 0.5F);
  opacity_ = 1.0F;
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
         3.0F,
         1.0F,
         Color{0.08F, 0.10F, 0.16F, 0.18F});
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

void DrawList::icon(IconKind kind, float cx, float cy, float size, Color color, float stroke_w) {
  const float r = size * 0.5F;
  const float s = stroke_w > 0.0F ? stroke_w : std::clamp(size * 0.097F, 1.35F, 2.2F);
  const Color none{0.0F, 0.0F, 0.0F, 0.0F};

  switch (kind) {
    // ------------------------------------------------------------------------
    // Rail & Primary Navigation Icons (uniform optical box & crisp Lucide feel)
    // ------------------------------------------------------------------------
    case IconKind::chat:
    case IconKind::rail_chats:
      rect_radii(Rect{cx - r * 0.78F, cy - r * 0.66F, r * 1.56F, r * 1.14F},
                 r * 0.30F,
                 r * 0.30F,
                 r * 0.30F,
                 r * 0.08F,
                 none,
                 color,
                 s);
      line(cx - r * 0.72F, cy + r * 0.42F, cx - r * 0.72F, cy + r * 0.76F, s, color);
      line(cx - r * 0.72F, cy + r * 0.76F, cx - r * 0.32F, cy + r * 0.44F, s, color);
      break;

    case IconKind::rail_agents:
      ring(cx, cy - r * 0.34F, r * 0.34F, s, color);
      arc(cx, cy + r * 0.88F, r * 0.68F, kPi * 1.16F, kPi * 0.68F, s, color);
      break;

    case IconKind::rail_usage:
      line(cx - r * 0.82F, cy, cx - r * 0.44F, cy, s, color);
      line(cx - r * 0.44F, cy, cx - r * 0.18F, cy - r * 0.66F, s, color);
      line(cx - r * 0.18F, cy - r * 0.66F, cx + r * 0.18F, cy + r * 0.66F, s, color);
      line(cx + r * 0.18F, cy + r * 0.66F, cx + r * 0.44F, cy, s, color);
      line(cx + r * 0.44F, cy, cx + r * 0.82F, cy, s, color);
      break;

    case IconKind::rail_tasks:
      rect(Rect{cx - r * 0.76F, cy - r * 0.68F, r * 1.52F, r * 1.36F}, r * 0.22F, none, color, s);
      line(cx - r * 0.24F, cy - r * 0.62F, cx - r * 0.24F, cy + r * 0.62F, s, color);
      line(cx + r * 0.24F, cy - r * 0.62F, cx + r * 0.24F, cy + r * 0.62F, s, color);
      break;

    case IconKind::memory:
    case IconKind::rail_memory:
      rect(Rect{cx - r * 0.68F, cy - r * 0.78F, r * 1.36F, r * 1.56F}, r * 0.22F, none, color, s);
      line(cx - r * 0.34F, cy - r * 0.30F, cx + r * 0.34F, cy - r * 0.30F, s, color);
      line(cx - r * 0.34F, cy + r * 0.06F, cx + r * 0.34F, cy + r * 0.06F, s, color);
      line(cx - r * 0.34F, cy + r * 0.40F, cx + r * 0.10F, cy + r * 0.40F, s, color);
      break;

    case IconKind::calendar:
    case IconKind::rail_routines:
      rect(Rect{cx - r * 0.74F, cy - r * 0.58F, r * 1.48F, r * 1.32F}, r * 0.22F, none, color, s);
      line(cx - r * 0.70F, cy - r * 0.14F, cx + r * 0.70F, cy - r * 0.14F, s, color);
      line(cx - r * 0.34F, cy - r * 0.78F, cx - r * 0.34F, cy - r * 0.44F, s, color);
      line(cx + r * 0.34F, cy - r * 0.78F, cx + r * 0.34F, cy - r * 0.44F, s, color);
      circle(cx - r * 0.28F, cy + r * 0.26F, s * 0.55F, color);
      circle(cx + r * 0.28F, cy + r * 0.26F, s * 0.55F, color);
      break;

    case IconKind::folder:
    case IconKind::rail_files:
      rect_radii(Rect{cx - r * 0.78F, cy - r * 0.44F, r * 1.56F, r * 1.12F},
                 r * 0.10F,
                 r * 0.22F,
                 r * 0.22F,
                 r * 0.22F,
                 none,
                 color,
                 s);
      line(cx - r * 0.74F, cy - r * 0.44F, cx - r * 0.74F, cy - r * 0.62F, s, color);
      line(cx - r * 0.74F, cy - r * 0.62F, cx - r * 0.18F, cy - r * 0.62F, s, color);
      line(cx - r * 0.18F, cy - r * 0.62F, cx - r * 0.02F, cy - r * 0.44F, s, color);
      break;

    case IconKind::settings:
    case IconKind::rail_settings:
      ring(cx, cy, r * 0.62F, s, color);
      for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * (kPi / 4.0F);
        line(cx + std::cos(a) * r * 0.56F,
             cy + std::sin(a) * r * 0.56F,
             cx + std::cos(a) * r * 0.74F,
             cy + std::sin(a) * r * 0.74F,
             s * 1.15F,
             color);
      }
      break;

    // ------------------------------------------------------------------------
    // Legacy & Semantic Icons
    // ------------------------------------------------------------------------
    case IconKind::bell:
      arc(cx, cy - r * 0.08F, r * 0.54F, kPi, kPi, s, color);
      line(cx - r * 0.54F, cy - r * 0.08F, cx - r * 0.66F, cy + r * 0.42F, s, color);
      line(cx + r * 0.54F, cy - r * 0.08F, cx + r * 0.66F, cy + r * 0.42F, s, color);
      line(cx - r * 0.76F, cy + r * 0.42F, cx + r * 0.76F, cy + r * 0.42F, s, color);
      arc(cx, cy + r * 0.50F, r * 0.20F, 0.15F, kPi - 0.30F, s, color);
      break;

    case IconKind::sparkles:
      triangle(cx, cy - r * 0.84F, cx + r * 0.22F, cy, cx - r * 0.22F, cy, color, 0.4F);
      triangle(cx, cy + r * 0.84F, cx - r * 0.22F, cy, cx + r * 0.22F, cy, color, 0.4F);
      triangle(cx - r * 0.84F, cy, cx, cy - r * 0.22F, cx, cy + r * 0.22F, color, 0.4F);
      triangle(cx + r * 0.84F, cy, cx, cy + r * 0.22F, cx, cy - r * 0.22F, color, 0.4F);
      break;

    case IconKind::plus:
      line(cx - r * 0.64F, cy, cx + r * 0.64F, cy, s, color);
      line(cx, cy - r * 0.64F, cx, cy + r * 0.64F, s, color);
      break;

    case IconKind::send:
    case IconKind::arrow_up:
      line(cx, cy + r * 0.66F, cx, cy - r * 0.60F, s, color);
      line(cx - r * 0.48F, cy - r * 0.14F, cx, cy - r * 0.62F, s, color);
      line(cx + r * 0.48F, cy - r * 0.14F, cx, cy - r * 0.62F, s, color);
      break;

    case IconKind::arrow_down:
      line(cx, cy - r * 0.66F, cx, cy + r * 0.60F, s, color);
      line(cx - r * 0.48F, cy + r * 0.14F, cx, cy + r * 0.62F, s, color);
      line(cx + r * 0.48F, cy + r * 0.14F, cx, cy + r * 0.62F, s, color);
      break;

    case IconKind::stop:
      rect(Rect{cx - r * 0.46F, cy - r * 0.46F, r * 0.92F, r * 0.92F}, r * 0.18F, color);
      break;

    case IconKind::sun:
      ring(cx, cy, r * 0.36F, s, color);
      for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * (kPi / 4.0F);
        line(cx + std::cos(a) * r * 0.56F,
             cy + std::sin(a) * r * 0.56F,
             cx + std::cos(a) * r * 0.80F,
             cy + std::sin(a) * r * 0.80F,
             s,
             color);
      }
      break;

    case IconKind::moon:
      arc(cx, cy, r * 0.64F, 0.05F, kPi * 1.40F, s, color);
      arc(cx + r * 0.38F, cy - r * 0.44F, r * 0.52F, kPi * 0.34F, kPi * 0.78F, s, color);
      break;

    case IconKind::check:
      line(cx - r * 0.56F, cy + r * 0.04F, cx - r * 0.14F, cy + r * 0.46F, s, color);
      line(cx - r * 0.14F, cy + r * 0.46F, cx + r * 0.62F, cy - r * 0.42F, s, color);
      break;

    case IconKind::trash:
      line(cx - r * 0.68F, cy - r * 0.44F, cx + r * 0.68F, cy - r * 0.44F, s, color);
      rect(Rect{cx - r * 0.48F, cy - r * 0.40F, r * 0.96F, r * 1.12F}, r * 0.16F, none, color, s);
      line(cx - r * 0.22F, cy - r * 0.72F, cx + r * 0.22F, cy - r * 0.72F, s, color);
      line(cx - r * 0.18F, cy - r * 0.12F, cx - r * 0.18F, cy + r * 0.42F, s * 0.9F, color);
      line(cx + r * 0.18F, cy - r * 0.12F, cx + r * 0.18F, cy + r * 0.42F, s * 0.9F, color);
      break;

    case IconKind::shield:
      line(cx, cy - r * 0.76F, cx - r * 0.64F, cy - r * 0.50F, s, color);
      line(cx, cy - r * 0.76F, cx + r * 0.64F, cy - r * 0.50F, s, color);
      line(cx - r * 0.64F, cy - r * 0.50F, cx - r * 0.56F, cy + r * 0.14F, s, color);
      line(cx + r * 0.64F, cy - r * 0.50F, cx + r * 0.56F, cy + r * 0.14F, s, color);
      line(cx - r * 0.56F, cy + r * 0.14F, cx, cy + r * 0.76F, s, color);
      line(cx + r * 0.56F, cy + r * 0.14F, cx, cy + r * 0.76F, s, color);
      break;

    case IconKind::split_tasks:
      circle(cx - r * 0.54F, cy, r * 0.20F, color);
      circle(cx + r * 0.54F, cy - r * 0.46F, r * 0.18F, color);
      circle(cx + r * 0.54F, cy + r * 0.46F, r * 0.18F, color);
      line(cx - r * 0.34F, cy, cx + r * 0.36F, cy - r * 0.42F, s, color);
      line(cx - r * 0.34F, cy, cx + r * 0.36F, cy + r * 0.42F, s, color);
      break;

    // ------------------------------------------------------------------------
    // Chrome, Toolbar, Inspector & Controls Icons
    // ------------------------------------------------------------------------
    case IconKind::search:
      ring(cx - r * 0.12F, cy - r * 0.12F, r * 0.54F, s, color);
      line(cx + r * 0.28F, cy + r * 0.28F, cx + r * 0.74F, cy + r * 0.74F, s, color);
      break;

    case IconKind::sidebar_right:
      rect(Rect{cx - r * 0.78F, cy - r * 0.66F, r * 1.56F, r * 1.32F}, r * 0.22F, none, color, s);
      line(cx + r * 0.24F, cy - r * 0.60F, cx + r * 0.24F, cy + r * 0.60F, s, color);
      break;

    case IconKind::close:
      line(cx - r * 0.54F, cy - r * 0.54F, cx + r * 0.54F, cy + r * 0.54F, s, color);
      line(cx + r * 0.54F, cy - r * 0.54F, cx - r * 0.54F, cy + r * 0.54F, s, color);
      break;

    case IconKind::edit:
      line(cx - r * 0.62F, cy + r * 0.64F, cx - r * 0.52F, cy + r * 0.22F, s, color);
      line(cx - r * 0.52F, cy + r * 0.22F, cx + r * 0.34F, cy - r * 0.64F, s, color);
      line(cx + r * 0.34F, cy - r * 0.64F, cx + r * 0.66F, cy - r * 0.32F, s, color);
      line(cx + r * 0.66F, cy - r * 0.32F, cx - r * 0.20F, cy + r * 0.54F, s, color);
      line(cx - r * 0.20F, cy + r * 0.54F, cx - r * 0.62F, cy + r * 0.64F, s, color);
      break;

    case IconKind::copy:
      rect(Rect{cx - r * 0.22F, cy - r * 0.22F, r * 0.96F, r * 0.98F}, r * 0.18F, none, color, s);
      line(cx - r * 0.68F, cy + r * 0.24F, cx - r * 0.68F, cy - r * 0.54F, s, color);
      arc(cx - r * 0.50F, cy - r * 0.54F, r * 0.18F, kPi, kPi * 0.5F, s, color);
      line(cx - r * 0.50F, cy - r * 0.72F, cx + r * 0.24F, cy - r * 0.72F, s, color);
      break;

    case IconKind::reply:
      line(cx - r * 0.68F, cy - r * 0.16F, cx - r * 0.26F, cy - r * 0.56F, s, color);
      line(cx - r * 0.68F, cy - r * 0.16F, cx - r * 0.26F, cy + r * 0.24F, s, color);
      line(cx - r * 0.64F, cy - r * 0.16F, cx + r * 0.24F, cy - r * 0.16F, s, color);
      arc(cx + r * 0.24F, cy + r * 0.30F, r * 0.46F, -kPi * 0.5F, kPi * 0.62F, s, color);
      break;

    case IconKind::thread:
      rect_radii(Rect{cx - r * 0.76F, cy - r * 0.64F, r * 1.52F, r * 1.12F},
                 r * 0.28F,
                 r * 0.28F,
                 r * 0.28F,
                 r * 0.10F,
                 none,
                 color,
                 s);
      line(cx - r * 0.70F, cy + r * 0.42F, cx - r * 0.70F, cy + r * 0.74F, s, color);
      line(cx - r * 0.70F, cy + r * 0.74F, cx - r * 0.30F, cy + r * 0.44F, s, color);
      line(cx - r * 0.36F, cy - r * 0.22F, cx + r * 0.36F, cy - r * 0.22F, s * 0.9F, color);
      line(cx - r * 0.36F, cy + r * 0.10F, cx + r * 0.16F, cy + r * 0.10F, s * 0.9F, color);
      break;

    case IconKind::smile:
      ring(cx, cy, r * 0.76F, s, color);
      circle(cx - r * 0.26F, cy - r * 0.16F, s * 0.62F, color);
      circle(cx + r * 0.26F, cy - r * 0.16F, s * 0.62F, color);
      arc(cx, cy + r * 0.02F, r * 0.38F, kPi * 0.20F, kPi * 0.60F, s, color);
      break;

    case IconKind::more_horiz:
      circle(cx - r * 0.56F, cy, s * 0.72F, color);
      circle(cx, cy, s * 0.72F, color);
      circle(cx + r * 0.56F, cy, s * 0.72F, color);
      break;

    case IconKind::chevron_down:
      line(cx - r * 0.52F, cy - r * 0.22F, cx, cy + r * 0.30F, s, color);
      line(cx, cy + r * 0.30F, cx + r * 0.52F, cy - r * 0.22F, s, color);
      break;

    case IconKind::chevron_right:
      line(cx - r * 0.22F, cy - r * 0.52F, cx + r * 0.30F, cy, s, color);
      line(cx + r * 0.30F, cy, cx - r * 0.22F, cy + r * 0.52F, s, color);
      break;

    case IconKind::chevron_up:
      line(cx - r * 0.52F, cy + r * 0.22F, cx, cy - r * 0.30F, s, color);
      line(cx, cy - r * 0.30F, cx + r * 0.52F, cy + r * 0.22F, s, color);
      break;

    case IconKind::chevron_left:
      line(cx + r * 0.22F, cy - r * 0.52F, cx - r * 0.30F, cy, s, color);
      line(cx - r * 0.30F, cy, cx + r * 0.22F, cy + r * 0.52F, s, color);
      break;

    case IconKind::paperclip:
      line(cx + r * 0.088F, cy - r * 0.512F, cx - r * 0.50F, cy + r * 0.076F, s, color);
      arc(cx + r * 0.30F, cy - r * 0.30F, r * 0.30F, -kPi * 0.75F, kPi, s, color);
      line(cx + r * 0.512F, cy - r * 0.088F, cx - r * 0.10F, cy + r * 0.524F, s, color);
      arc(cx - r * 0.241F, cy + r * 0.383F, r * 0.20F, kPi * 0.25F, kPi, s, color);
      line(cx - r * 0.383F, cy + r * 0.241F, cx + r * 0.18F, cy - r * 0.322F, s, color);
      break;

    case IconKind::refresh:
      arc(cx, cy, r * 0.62F, -kPi * 0.85F, kPi * 0.78F, s, color);
      line(cx + r * 0.60F, cy - r * 0.14F, cx + r * 0.64F, cy - r * 0.46F, s, color);
      line(cx + r * 0.60F, cy - r * 0.14F, cx + r * 0.32F, cy - r * 0.16F, s, color);
      arc(cx, cy, r * 0.62F, kPi * 0.15F, kPi * 0.78F, s, color);
      line(cx - r * 0.60F, cy + r * 0.14F, cx - r * 0.64F, cy + r * 0.46F, s, color);
      line(cx - r * 0.60F, cy + r * 0.14F, cx - r * 0.32F, cy + r * 0.16F, s, color);
      break;

    case IconKind::git_branch:
      ring(cx - r * 0.40F, cy - r * 0.52F, r * 0.22F, s, color);
      ring(cx - r * 0.40F, cy + r * 0.52F, r * 0.22F, s, color);
      ring(cx + r * 0.42F, cy - r * 0.32F, r * 0.22F, s, color);
      line(cx - r * 0.40F, cy - r * 0.30F, cx - r * 0.40F, cy + r * 0.30F, s, color);
      arc(cx + r * 0.02F, cy - r * 0.10F, r * 0.40F, 0.0F, kPi * 0.50F, s, color);
      line(cx - r * 0.40F, cy + r * 0.30F, cx + r * 0.02F, cy + r * 0.30F, s, color);
      break;

    case IconKind::clock:
      ring(cx, cy, r * 0.76F, s, color);
      line(cx, cy - r * 0.42F, cx, cy, s, color);
      line(cx, cy, cx + r * 0.34F, cy + r * 0.20F, s, color);
      break;

    case IconKind::terminal:
      rect(Rect{cx - r * 0.78F, cy - r * 0.66F, r * 1.56F, r * 1.32F}, r * 0.22F, none, color, s);
      line(cx - r * 0.44F, cy - r * 0.24F, cx - r * 0.14F, cy + r * 0.02F, s, color);
      line(cx - r * 0.14F, cy + r * 0.02F, cx - r * 0.44F, cy + r * 0.28F, s, color);
      line(cx + r * 0.04F, cy + r * 0.28F, cx + r * 0.46F, cy + r * 0.28F, s, color);
      break;

    case IconKind::book:
      rect(Rect{cx - r * 0.66F, cy - r * 0.76F, r * 1.32F, r * 1.52F}, r * 0.18F, none, color, s);
      line(cx - r * 0.34F, cy - r * 0.72F, cx - r * 0.34F, cy + r * 0.72F, s, color);
      line(cx - r * 0.06F, cy - r * 0.28F, cx + r * 0.38F, cy - r * 0.28F, s * 0.9F, color);
      line(cx - r * 0.06F, cy + r * 0.04F, cx + r * 0.38F, cy + r * 0.04F, s * 0.9F, color);
      break;

    case IconKind::users:
      ring(cx - r * 0.24F, cy - r * 0.32F, r * 0.28F, s, color);
      arc(cx - r * 0.24F, cy + r * 0.80F, r * 0.58F, kPi * 1.15F, kPi * 0.70F, s, color);
      ring(cx + r * 0.36F, cy - r * 0.24F, r * 0.22F, s, color);
      arc(cx + r * 0.38F, cy + r * 0.76F, r * 0.46F, kPi * 1.32F, kPi * 0.50F, s, color);
      break;

    case IconKind::file_code:
      rect(Rect{cx - r * 0.66F, cy - r * 0.78F, r * 1.32F, r * 1.56F}, r * 0.20F, none, color, s);
      line(cx - r * 0.14F, cy - r * 0.22F, cx - r * 0.38F, cy + r * 0.04F, s * 0.95F, color);
      line(cx - r * 0.38F, cy + r * 0.04F, cx - r * 0.14F, cy + r * 0.30F, s * 0.95F, color);
      line(cx + r * 0.14F, cy - r * 0.22F, cx + r * 0.38F, cy + r * 0.04F, s * 0.95F, color);
      line(cx + r * 0.38F, cy + r * 0.04F, cx + r * 0.14F, cy + r * 0.30F, s * 0.95F, color);
      break;

    case IconKind::filter:
      line(cx - r * 0.74F, cy - r * 0.58F, cx + r * 0.74F, cy - r * 0.58F, s, color);
      line(cx - r * 0.74F, cy - r * 0.58F, cx - r * 0.18F, cy + r * 0.10F, s, color);
      line(cx + r * 0.74F, cy - r * 0.58F, cx + r * 0.18F, cy + r * 0.10F, s, color);
      line(cx - r * 0.18F, cy + r * 0.10F, cx - r * 0.18F, cy + r * 0.68F, s, color);
      line(cx + r * 0.18F, cy + r * 0.10F, cx + r * 0.18F, cy + r * 0.52F, s, color);
      line(cx - r * 0.18F, cy + r * 0.68F, cx + r * 0.18F, cy + r * 0.52F, s, color);
      break;

    case IconKind::external_link:
      line(cx - r * 0.06F, cy - r * 0.66F, cx - r * 0.64F, cy - r * 0.66F, s, color);
      line(cx - r * 0.64F, cy - r * 0.66F, cx - r * 0.64F, cy + r * 0.64F, s, color);
      line(cx - r * 0.64F, cy + r * 0.64F, cx + r * 0.64F, cy + r * 0.64F, s, color);
      line(cx + r * 0.64F, cy + r * 0.64F, cx + r * 0.64F, cy + r * 0.08F, s, color);
      line(cx + r * 0.18F, cy - r * 0.66F, cx + r * 0.68F, cy - r * 0.66F, s, color);
      line(cx + r * 0.68F, cy - r * 0.66F, cx + r * 0.68F, cy - r * 0.16F, s, color);
      line(cx - r * 0.06F, cy + r * 0.08F, cx + r * 0.64F, cy - r * 0.62F, s, color);
      break;

    case IconKind::sliders:
      line(cx - r * 0.74F, cy - r * 0.46F, cx + r * 0.74F, cy - r * 0.46F, s, color);
      circle(cx - r * 0.24F, cy - r * 0.46F, r * 0.18F, color);
      line(cx - r * 0.74F, cy, cx + r * 0.74F, cy, s, color);
      circle(cx + r * 0.30F, cy, r * 0.18F, color);
      line(cx - r * 0.74F, cy + r * 0.46F, cx + r * 0.74F, cy + r * 0.46F, s, color);
      circle(cx - r * 0.12F, cy + r * 0.46F, r * 0.18F, color);
      break;

    case IconKind::heart:
      arc(cx - r * 0.34F, cy - r * 0.22F, r * 0.34F, kPi * 0.85F, kPi * 1.15F, s, color);
      arc(cx + r * 0.34F, cy - r * 0.22F, r * 0.34F, kPi * 1.00F, kPi * 1.15F, s, color);
      line(cx - r * 0.64F, cy - r * 0.07F, cx, cy + r * 0.66F, s, color);
      line(cx + r * 0.64F, cy - r * 0.07F, cx, cy + r * 0.66F, s, color);
      break;

    case IconKind::thumbs_up:
      rect(Rect{cx - r * 0.74F, cy - r * 0.10F, r * 0.36F, r * 0.76F}, r * 0.10F, none, color, s);
      line(cx - r * 0.36F, cy - r * 0.08F, cx - r * 0.08F, cy - r * 0.66F, s, color);
      line(cx - r * 0.08F, cy - r * 0.66F, cx + r * 0.14F, cy - r * 0.62F, s, color);
      line(cx + r * 0.14F, cy - r * 0.62F, cx + r * 0.06F, cy - r * 0.16F, s, color);
      line(cx + r * 0.06F, cy - r * 0.16F, cx + r * 0.62F, cy - r * 0.16F, s, color);
      line(cx + r * 0.62F, cy - r * 0.16F, cx + r * 0.48F, cy + r * 0.60F, s, color);
      line(cx + r * 0.48F, cy + r * 0.60F, cx - r * 0.36F, cy + r * 0.60F, s, color);
      break;

    case IconKind::hash:
      line(cx - r * 0.22F, cy - r * 0.68F, cx - r * 0.36F, cy + r * 0.68F, s, color);
      line(cx + r * 0.36F, cy - r * 0.68F, cx + r * 0.22F, cy + r * 0.68F, s, color);
      line(cx - r * 0.68F, cy - r * 0.24F, cx + r * 0.68F, cy - r * 0.24F, s, color);
      line(cx - r * 0.68F, cy + r * 0.24F, cx + r * 0.68F, cy + r * 0.24F, s, color);
      break;

    case IconKind::check_circle:
      ring(cx, cy, r * 0.76F, s, color);
      line(cx - r * 0.36F, cy + r * 0.02F, cx - r * 0.10F, cy + r * 0.28F, s, color);
      line(cx - r * 0.10F, cy + r * 0.28F, cx + r * 0.38F, cy - r * 0.24F, s, color);
      break;

    case IconKind::alert_circle:
      ring(cx, cy, r * 0.76F, s, color);
      line(cx, cy - r * 0.36F, cx, cy + r * 0.08F, s, color);
      circle(cx, cy + r * 0.38F, s * 0.62F, color);
      break;

    case IconKind::play:
      triangle(cx - r * 0.40F, cy - r * 0.56F, cx + r * 0.62F, cy, cx - r * 0.40F, cy + r * 0.56F, color, r * 0.12F);
      break;

    case IconKind::pause:
      rect(Rect{cx - r * 0.48F, cy - r * 0.58F, r * 0.34F, r * 1.16F}, r * 0.12F, color);
      rect(Rect{cx + r * 0.14F, cy - r * 0.58F, r * 0.34F, r * 1.16F}, r * 0.12F, color);
      break;
  }
}

void DrawList::companion(CompanionId id,
                         float cx,
                         float cy,
                         float r,
                         CompanionMood mood,
                         float time_sec,
                         bool animate,
                         float pet_bounce,
                         float hover_amount) {
  if (r <= 0.0F) {
    return;
  }
  const auto idx = static_cast<std::size_t>(id);
  const float look_dx = (cursor_x_ >= 0.0F) ? std::clamp((cursor_x_ - cx) / 260.0F, -1.0F, 1.0F) : 0.0F;
  const float look_dy = (cursor_y_ >= 0.0F) ? std::clamp((cursor_y_ - cy) / 260.0F, -1.0F, 1.0F) : 0.0F;
  const auto pose = compute_mascot_pose(id, mood, time_sec, animate, pet_bounce, hover_amount, look_dx, look_dy);

  // Expressive pure analytical 2D vector mascot (kind == 7) — razor-sharp from 18px to 128px!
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

  inst.color[0] = static_cast<float>(idx < 6U ? idx : 0U);
  inst.color[1] = animate ? time_sec : 0.0F;
  inst.color[2] = static_cast<float>(mood);
  inst.color[3] = dark_surface_ ? 1.0F : 0.0F;

  inst.color2[0] = pose.breath;
  inst.color2[1] = pose.tilt;
  inst.color2[2] = pose.happy;
  inst.color2[3] = hover_amount;

  inst.params[0] = 7.0F;
  inst.params[1] = 0.0F;
  inst.params[2] = 0.0F;
  inst.params[3] = 1.0F;
  emit(inst);
}

}  // namespace orangutan::vkui
