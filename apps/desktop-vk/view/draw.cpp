#include "view/draw.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <numbers>
#include <ranges>

#include <oran/core/enum_names.hpp>

namespace orangutan::vkui {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

[[nodiscard]] MascotPose2D compute_companion_pose(const MascotAppearance& app,
                                                  CompanionMood mood,
                                                  float time_sec,
                                                  bool animate,
                                                  float pet_bounce,
                                                  float hover_amount,
                                                  float look_dx,
                                                  float look_dy,
                                                  std::uint32_t phase_seed) noexcept {
  MascotPose2D pose{};
  const float seed_f = static_cast<float>(static_cast<std::uint32_t>(app.shape) + (phase_seed % 19U) * 0.73F);
  const float phase = animate ? time_sec : 0.0F;

  if (animate) {
    // Distinct breathing cadence & blink rhythm per behavior personality
    float breath_speed = 2.1F;
    float breath_amp = 1.0F;
    float blink_base = 3.9F;
    bool double_blink = false;

    switch (app.behavior) {
      case MascotBehavior::curious:
        breath_speed = 2.3F;
        breath_amp = 1.05F;
        blink_base = 3.6F;
        double_blink = true;
        break;
      case MascotBehavior::energetic:
        breath_speed = 3.1F;
        breath_amp = 1.25F;
        blink_base = 3.2F;
        break;
      case MascotBehavior::calm:
        breath_speed = 1.25F;
        breath_amp = 0.80F;
        blink_base = 5.4F;
        break;
      case MascotBehavior::alert:
        breath_speed = 2.5F;
        breath_amp = 0.75F;
        blink_base = 4.4F;
        break;
      case MascotBehavior::playful:
        breath_speed = 2.8F;
        breath_amp = 1.15F;
        blink_base = 3.7F;
        break;
      case MascotBehavior::balanced:
        break;
    }

    pose.breath = std::sin(phase * breath_speed + seed_f * 1.17F) * breath_amp;

    const float blink_period = blink_base + std::fmod(seed_f * 0.43F, 1.3F);
    const float bt = std::fmod(phase + seed_f * 1.37F, blink_period);
    if (bt > blink_period - 0.17F) {
      const float u = (bt - (blink_period - 0.17F)) / 0.17F;
      pose.blink = std::sin(u * kPi);
    } else if (double_blink && bt > blink_period - 0.42F && bt < blink_period - 0.25F) {
      const float u = (bt - (blink_period - 0.42F)) / 0.17F;
      pose.blink = std::sin(u * kPi);
    }

    // Distinct idle signature micro-behaviors per personality
    const float period = 4.6F + std::fmod(seed_f * 0.71F, 1.8F);
    const float t_mod = std::fmod(phase + seed_f * 2.05F, period);
    const int cycle = static_cast<int>((phase + seed_f * 2.05F) / period) + static_cast<int>(app.shape) * 3;
    const float dir = ((cycle / 2) % 2 == 0) ? 1.0F : -1.0F;

    switch (app.behavior) {
      case MascotBehavior::curious: {
        // Investigative wide scanning gaze + inquisitive head cock
        if (t_mod < 1.65F) {
          const float u = t_mod / 1.65F;
          const float env = std::sin(u * kPi);
          pose.look_x += std::sin(u * kPi * 2.0F) * 0.62F * env;
          pose.look_y += -0.18F * env;
          pose.tilt += dir * 0.125F * env;
        }
        break;
      }
      case MascotBehavior::energetic: {
        // Lively frequent spring hops with squash-and-stretch
        if (t_mod < 0.85F) {
          const float u = t_mod / 0.85F;
          if (u < 0.18F) {
            pose.breath -= 2.0F * std::sin((u / 0.18F) * kPi);
          } else if (u < 0.82F) {
            const float air = (u - 0.18F) / 0.64F;
            pose.hop_y += 0.15F * std::sin(air * kPi);
            pose.tilt += dir * 0.08F * std::sin(air * kPi * 2.0F);
          } else {
            const float land = (u - 0.82F) / 0.18F;
            pose.breath -= 1.5F * std::sin(land * kPi);
          }
        }
        break;
      }
      case MascotBehavior::calm: {
        // Serene slow drift and meditative subtle tilt
        pose.tilt += 0.032F * std::sin(phase * 0.85F + seed_f);
        if (t_mod < 1.8F) {
          const float env = std::sin((t_mod / 1.8F) * kPi);
          pose.look_x += dir * 0.24F * env;
        }
        break;
      }
      case MascotBehavior::alert: {
        // Crisp perimeter check left -> right with snappy upright posture
        if (t_mod < 1.25F) {
          const float u = t_mod / 1.25F;
          const float snap = (u < 0.45F) ? std::sin((u / 0.45F) * kPi) : -std::sin(((u - 0.45F) / 0.55F) * kPi);
          pose.look_x += dir * 0.68F * snap;
          pose.tilt += dir * 0.055F * snap;
          pose.hop_y += 0.025F * std::abs(snap);
        }
        break;
      }
      case MascotBehavior::playful: {
        // Joyful double-sway + micro-happy squint grin
        if (t_mod < 1.45F) {
          const float u = t_mod / 1.45F;
          const float env = std::sin(u * kPi);
          pose.tilt += 0.11F * std::sin(u * kPi * 2.0F) * env;
          pose.hop_y += 0.085F * std::abs(std::sin(u * kPi * 2.0F));
          if (cycle % 2 == 0) {
            pose.happy = std::max(pose.happy, env * 0.85F);
          }
        }
        break;
      }
      case MascotBehavior::balanced: {
        const int action = cycle % 3;
        if (action == 0 && t_mod < 1.35F) {
          const float env = std::sin((t_mod / 1.35F) * kPi);
          pose.look_x += dir * 0.45F * env;
          pose.tilt += dir * 0.055F * env;
        } else if (action == 1 && t_mod < 1.15F) {
          const float env = std::sin((t_mod / 1.15F) * kPi);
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
        break;
      }
    }

    if (mood == CompanionMood::working) {
      pose.hop_y += 0.035F * std::abs(std::sin(phase * 4.2F + seed_f));
      pose.tilt += 0.055F * std::sin(phase * 3.6F);
    } else if (mood == CompanionMood::thinking) {
      pose.tilt += 0.065F * std::sin(phase * 1.7F + seed_f);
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

std::string format_byte_size(std::uint64_t bytes) {
  if (bytes < 1024U) {
    return std::format("{} B", bytes);
  }
  const double kb = static_cast<double>(bytes) / 1024.0;
  if (kb < 1024.0) {
    return kb >= 100.0 ? std::format("{:.0f} KB", kb) : std::format("{:.1f} KB", kb);
  }
  const double mb = kb / 1024.0;
  if (mb < 1024.0) {
    return std::format("{:.2f} MB", mb);
  }
  return std::format("{:.2f} GB", mb / 1024.0);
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
  const std::string_view name = core::enum_name(effort);
  return name == "unknown" ? std::string{"high"} : std::string{name};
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

std::string format_relative_time_ms(std::int64_t ts_ms, std::int64_t now_ms, std::string_view fallback) {
  if (ts_ms <= 0) {
    return std::string{fallback};
  }
  const std::int64_t diff_s = std::max<std::int64_t>(0, (now_ms - ts_ms) / 1000);
  if (diff_s < 45) {
    return "just now";
  }
  const std::int64_t diff_m = diff_s / 60;
  if (diff_m < 60) {
    return std::format("{}m ago", diff_m);
  }
  const std::int64_t diff_h = diff_m / 60;
  if (diff_h < 24) {
    return std::format("{}h ago", diff_h);
  }
  const std::int64_t diff_d = diff_h / 24;
  if (diff_d == 1) {
    return "yesterday";
  }
  if (diff_d < 30) {
    return std::format("{}d ago", diff_d);
  }
  return std::format("{}mo ago", diff_d / 30);
}

namespace view_util {

const ConversationSummary* find_active_conversation(const AgentSnapshot& snap) noexcept {
  if (const auto it = std::ranges::find(snap.conversations, snap.active_conversation_id, &ConversationSummary::id);
      it != snap.conversations.end()) {
    return &*it;
  }
  return snap.conversations.empty() ? nullptr : &snap.conversations.front();
}

const PendingApprovalView* active_approval_for_chat(const AgentSnapshot& snap) noexcept {
  const auto matches = [&active_id = snap.active_conversation_id](const PendingApprovalView& appr) noexcept {
    return appr.conversation_id.empty() || appr.conversation_id == active_id;
  };
  if (const auto it = std::ranges::find_if(snap.pending_approvals, matches); it != snap.pending_approvals.end()) {
    return &*it;
  }
  if (snap.pending_approval.has_value() && matches(*snap.pending_approval)) {
    return &*snap.pending_approval;
  }
  return nullptr;
}

std::vector<std::string_view> split_preview_lines(std::string_view text, std::size_t max_lines) {
  std::vector<std::string_view> out;
  out.reserve(max_lines);
  std::size_t pos = 0U;
  while (pos <= text.size() && out.size() < max_lines) {
    const std::size_t nl = text.find('\n', pos);
    const std::string_view ln = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    out.push_back(ln);
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }
  return out;
}

}  // namespace view_util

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
  if (const auto it = std::ranges::find(snap.agents, id, &AgentMemberState::id); it != snap.agents.end()) {
    return it->status;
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

MascotAppearance lead_appearance(const AgentSnapshot& snap) noexcept {
  if (const auto it = std::ranges::find(snap.agents, snap.lead_companion, &AgentMemberState::id);
      it != snap.agents.end()) {
    return it->appearance;
  }
  if (!snap.agents.empty()) {
    return snap.agents.front().appearance;
  }
  return MascotAppearance::lead_default();
}

std::string lead_display_name(const AgentSnapshot& snap) {
  if (const auto it = std::ranges::find(snap.agents, snap.lead_companion, &AgentMemberState::id);
      it != snap.agents.end() && !it->name.empty()) {
    return it->name;
  }
  if (!snap.agents.empty() && !snap.agents.front().name.empty()) {
    return snap.agents.front().name;
  }
  return std::string{companion_profile(snap.lead_companion).name};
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
  if (scroll_y <= 1.0F || viewport.w <= 2.0F || viewport.h <= fade_h) {
    return;
  }
  const float strength = std::clamp(scroll_y / 24.0F, 0.0F, 1.0F);
  dl.rect_gradient(Rect{viewport.x + 1.0F, viewport.y, viewport.w - 2.0F, fade_h},
                   0.0F,
                   surface_bg.with_alpha(strength),
                   surface_bg.with_alpha(0.0F));
}

void draw_mascot(DrawList& dl,
                 const MascotAppearance& appearance,
                 float cx,
                 float cy,
                 float radius,
                 CompanionMood mood,
                 float time_sec,
                 bool animate,
                 float pet_bounce,
                 float hover_amount,
                 std::uint32_t phase_seed) {
  if (radius <= 0.0F) {
    return;
  }
  const float look_dx = (dl.cursor_x() >= 0.0F) ? std::clamp((dl.cursor_x() - cx) / 260.0F, -1.0F, 1.0F) : 0.0F;
  const float look_dy = (dl.cursor_y() >= 0.0F) ? std::clamp((dl.cursor_y() - cy) / 260.0F, -1.0F, 1.0F) : 0.0F;
  const MascotPose2D pose = compute_companion_pose(appearance,
                                                   mood,
                                                   time_sec,
                                                   animate,
                                                   pet_bounce,
                                                   hover_amount,
                                                   look_dx,
                                                   look_dy,
                                                   phase_seed);
  dl.mascot(static_cast<std::uint8_t>(appearance.shape),
            static_cast<std::uint8_t>(mood),
            cx,
            cy,
            radius,
            time_sec,
            animate,
            hover_amount,
            pose,
            static_cast<std::uint8_t>(appearance.palette),
            static_cast<std::uint8_t>(appearance.accessory),
            static_cast<std::uint8_t>(appearance.behavior));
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
  draw_mascot(dl,
              MascotAppearance::from_legacy(id),
              cx,
              cy,
              radius,
              mood,
              time_sec,
              animate,
              pet_bounce,
              hover_amount,
              static_cast<std::uint32_t>(id));
}

void draw_avatar_mascot(UiCtx& ctx,
                        float cx,
                        float cy,
                        float size,
                        const MascotAppearance& appearance,
                        CompanionMood mood,
                        bool animate,
                        float bounce,
                        bool show_status_dot,
                        AgentOnlineStatus status,
                        std::optional<Color> status_cutout,
                        std::uint32_t phase_seed,
                        std::uint64_t hover_id) {
  if (size <= 0.0F) {
    return;
  }
  const float radius = size * 0.5F;
  const bool reduced = (ctx.motion != nullptr && ctx.motion->reduced());
  const bool eff_animate = animate && !reduced;
  const float eff_bounce = reduced ? 0.0F : bounce;
  const bool hovered = ctx.is_hovered(Rect{cx - radius, cy - radius, size, size});
  const std::uint64_t spring_key =
      (hover_id != 0ULL)
          ? widget_id("avatar_hover", hover_id)
          : hash_mix(fallback_pos_id("avatar_hover", cx, cy),
                     static_cast<std::uint64_t>(appearance.shape) ^ (static_cast<std::uint64_t>(phase_seed) << 8U));
  const float hover_t = std::clamp(ctx.spring(spring_key, hovered ? 1.0F : 0.0F, kSpringSnappy), 0.0F, 1.10F);
  const bool active_motion =
      (eff_bounce > 0.01F) || (eff_animate && (mood != CompanionMood::idle || status == AgentOnlineStatus::working ||
                                               status == AgentOnlineStatus::waiting || hover_t > 0.01F));
  if (active_motion) {
    ctx.request_frame(eff_bounce > 0.01F ? FrameDemand::active : FrameDemand::ambient);
  }
  draw_mascot(ctx.dl, appearance, cx, cy, radius, mood, ctx.time_sec, eff_animate, eff_bounce, hover_t, phase_seed);

  if (show_status_dot) {
    const float dot_r = std::clamp(size * 0.135F, 3.4F, 5.2F);
    const float dx = cx + radius * 0.72F;
    const float dy = cy + radius * 0.72F;
    const Color cutout = status_cutout.value_or(ctx.theme.surface);
    const Color dot_col = agent_status_color(ctx.theme, status);
    if (eff_animate && status == AgentOnlineStatus::working) {
      const float pulse =
          0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F + static_cast<float>(appearance.shape) * kPi * 0.35F);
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
                           std::optional<Color> status_cutout,
                           std::uint64_t hover_id) {
  draw_avatar_mascot(ctx,
                     cx,
                     cy,
                     size,
                     MascotAppearance::from_legacy(id),
                     mood,
                     animate,
                     bounce,
                     show_status_dot,
                     status,
                     status_cutout,
                     static_cast<std::uint32_t>(id),
                     hover_id);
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
