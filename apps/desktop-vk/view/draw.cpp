#include "view/draw.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <numbers>
#include <ranges>

namespace orangutan::vkui {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

[[nodiscard]] std::uint64_t pos_id(std::string_view tag, float x, float y) noexcept {
  const auto qx = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(x * 0.25F)));
  const auto qy = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(y * 0.25F)));
  return hash_mix(hash_mix(widget_id(tag), qx), qy);
}

[[nodiscard]] MascotPose2D compute_companion_pose(CompanionId id,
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
    pose.breath = std::sin(phase * 2.1F + idx_f * 1.17F);

    const float blink_period = 3.9F + std::fmod(idx_f * 0.43F, 1.2F);
    const float bt = std::fmod(phase + idx_f * 1.37F, blink_period);
    if (bt > blink_period - 0.17F) {
      const float u = (bt - (blink_period - 0.17F)) / 0.17F;
      pose.blink = std::sin(u * kPi);
    }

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

bool icontains(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (needle.size() > haystack.size()) {
    return false;
  }
  const auto found =
      std::ranges::search(haystack, needle, [](char a, char b) noexcept { return ascii_lower(a) == ascii_lower(b); });
  return !found.empty();
}

bool istarts_with(std::string_view haystack, std::string_view prefix) noexcept {
  if (prefix.empty()) {
    return true;
  }
  if (prefix.size() > haystack.size()) {
    return false;
  }
  return std::ranges::equal(haystack.substr(0U, prefix.size()), prefix, [](char a, char b) noexcept {
    return ascii_lower(a) == ascii_lower(b);
  });
}

std::string trim_copy(std::string_view sv) {
  std::size_t start = 0U;
  while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n')) {
    ++start;
  }
  std::size_t end = sv.size();
  while (end > start && (sv[end - 1U] == ' ' || sv[end - 1U] == '\t' || sv[end - 1U] == '\r' || sv[end - 1U] == '\n')) {
    --end;
  }
  return std::string{sv.substr(start, end - start)};
}

std::string workspace_basename(std::string_view ws_path) {
  while (ws_path.size() > 1U && (ws_path.back() == '/' || ws_path.back() == '\\')) {
    ws_path.remove_suffix(1U);
  }
  if (ws_path.empty() || ws_path == ".") {
    return "workspace";
  }
  const std::string name = std::filesystem::path{ws_path}.filename().string();
  return name.empty() ? "workspace" : name;
}

std::string format_tokens_compact(std::uint64_t tokens) {
  if (tokens >= 1'000'000'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000'000'000.0;
    return (tokens % 1'000'000'000ULL == 0ULL) ? std::format("{:.0f}B", v) : std::format("{:.1f}B", v);
  }
  if (tokens >= 1'000'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000'000.0;
    return (tokens % 1'000'000ULL == 0ULL) ? std::format("{:.0f}M", v) : std::format("{:.1f}M", v);
  }
  if (tokens >= 100'000ULL) {
    return std::format("{:.0f}K", static_cast<double>(tokens) / 1'000.0);
  }
  if (tokens >= 1'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000.0;
    return (tokens % 1'000ULL == 0ULL) ? std::format("{:.0f}K", v) : std::format("{:.1f}K", v);
  }
  return std::format("{}", tokens);
}

std::string compact_model_label(std::string_view model) {
  std::string_view short_name = model;
  if (short_name.starts_with("claude-")) {
    short_name.remove_prefix(7U);
  } else if (short_name.starts_with("orangutan-")) {
    short_name.remove_prefix(10U);
  }
  if (short_name.empty()) {
    short_name = "agent";
  }
  return std::string{short_name};
}

std::string effort_to_string(ReasoningEffort effort) {
  switch (effort) {
    case ReasoningEffort::low:
      return "low";
    case ReasoningEffort::medium:
      return "medium";
    case ReasoningEffort::high:
      return "high";
    case ReasoningEffort::xhigh:
      return "xhigh";
  }
  return "high";
}

std::string_view effort_short_label(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return "low";
    case ReasoningEffort::medium:
      return "med";
    case ReasoningEffort::high:
      return "high";
    case ReasoningEffort::xhigh:
      return "xhigh";
  }
  return "high";
}

Color agent_status_color(const Theme& theme, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return theme.green;
    case AgentOnlineStatus::working:
      return theme.blue;
    case AgentOnlineStatus::waiting:
      return theme.amber;
    case AgentOnlineStatus::idle:
      return theme.muted;
  }
  return theme.muted;
}

AgentOnlineStatus status_for_companion(const AgentSnapshot& snap, CompanionId id) noexcept {
  for (const auto& agent : snap.agents) {
    if (agent.id == id) {
      return agent.status;
    }
  }
  return AgentOnlineStatus::online;
}

CompanionMood mood_for_status(AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::working:
      return CompanionMood::working;
    case AgentOnlineStatus::waiting:
      return CompanionMood::guarding;
    case AgentOnlineStatus::online:
    case AgentOnlineStatus::idle:
      return CompanionMood::idle;
  }
  return CompanionMood::idle;
}

void draw_sheet(UiCtx& ctx, Rect rect, float radius) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const float r = std::min(radius, std::min(rect.w, rect.h) * 0.5F);
  const Theme& th = ctx.theme;
  if (!th.dark) {
    ctx.dl.shadow(rect, r, 6.0F, 1.0F, th.shadow.with_alpha(0.035F));
  }
  ctx.dl.rect(rect, r, th.surface, th.line_soft, 1.0F);
}

void draw_scroll_fade(DrawList& dl, Rect viewport, Color surface_bg, float scroll_y, float fade_h) {
  if (scroll_y <= 1.0F || viewport.w <= 0.0F || viewport.h <= fade_h) {
    return;
  }
  const float strength = std::clamp(scroll_y / 24.0F, 0.0F, 1.0F);
  dl.rect_gradient(Rect{viewport.x, viewport.y, viewport.w, fade_h},
                   0.0F,
                   surface_bg.with_alpha(strength),
                   surface_bg.with_alpha(0.0F));
}

void draw_companion(DrawList& dl,
                    CompanionId id,
                    float cx,
                    float cy,
                    float radius,
                    CompanionMood mood,
                    float time_sec,
                    bool animate,
                    float pet_bounce,
                    float hover_amount) {
  if (radius <= 0.0F) {
    return;
  }
  const float look_dx = (dl.cursor_x() >= 0.0F) ? std::clamp((dl.cursor_x() - cx) / 260.0F, -1.0F, 1.0F) : 0.0F;
  const float look_dy = (dl.cursor_y() >= 0.0F) ? std::clamp((dl.cursor_y() - cy) / 260.0F, -1.0F, 1.0F) : 0.0F;
  const MascotPose2D pose =
      compute_companion_pose(id, mood, time_sec, animate, pet_bounce, hover_amount, look_dx, look_dy);
  dl.mascot(static_cast<std::uint8_t>(id),
            static_cast<std::uint8_t>(mood),
            cx,
            cy,
            radius,
            time_sec,
            animate,
            hover_amount,
            pose);
}

void draw_avatar_companion(UiCtx& ctx,
                           float cx,
                           float cy,
                           float size,
                           CompanionId id,
                           CompanionMood mood,
                           bool animate,
                           float bounce,
                           bool show_status_dot,
                           AgentOnlineStatus status,
                           std::optional<Color> status_cutout) {
  if (size <= 0.0F) {
    return;
  }
  if (animate || bounce > 0.01F) {
    ctx.request_frame(bounce > 0.01F ? FrameDemand::active : FrameDemand::ambient);
  }
  const float radius = size * 0.5F;
  const bool hovered = ctx.is_hovered(Rect{cx - radius, cy - radius, size, size});
  const std::uint64_t hover_id = hash_mix(pos_id("avatar_hover", cx, cy), static_cast<std::uint64_t>(id));
  const float hover_t = std::clamp(ctx.spring(hover_id, hovered ? 1.0F : 0.0F, kSpringSnappy), 0.0F, 1.10F);
  draw_companion(ctx.dl, id, cx, cy, radius, mood, ctx.time_sec, animate, bounce, hover_t);

  if (show_status_dot) {
    const float dot_r = std::clamp(size * 0.135F, 3.4F, 5.2F);
    const float dx = cx + radius * 0.72F;
    const float dy = cy + radius * 0.72F;
    const Color cutout = status_cutout.value_or(ctx.theme.surface);
    const Color dot_col = agent_status_color(ctx.theme, status);
    if (animate && status == AgentOnlineStatus::working) {
      const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F + static_cast<float>(id) * kPi * 0.35F);
      ctx.dl.circle(dx, dy, dot_r + 1.5F + pulse * 1.5F, dot_col.with_alpha(0.26F * (1.0F - pulse * 0.45F)));
    }
    ctx.dl.circle(dx, dy, dot_r + 1.55F, cutout);
    if (status == AgentOnlineStatus::waiting) {
      ctx.dl.circle(dx, dy, dot_r, cutout, dot_col, std::max(1.5F, dot_r * 0.44F));
    } else {
      ctx.dl.circle(dx, dy, dot_r, dot_col);
    }
  }
}

void draw_avatar_channel(UiCtx& ctx, float cx, float cy, float size, bool highlighted) {
  if (size <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float radius = size * 0.5F;
  const Color bg = highlighted ? th.accent_soft : th.fill(1.15F);
  const Color fg = highlighted ? th.accent : th.subtext;
  ctx.dl.circle(cx, cy, radius, bg);
  ctx.dl.icon(IconKind::hash, cx, cy, size * 0.44F, fg);
}

}  // namespace orangutan::vkui
