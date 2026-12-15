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
  }
  return 0;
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
