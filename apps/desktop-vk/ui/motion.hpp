#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "ui/theme.hpp"

namespace orangutan::vkui {

/// Mass-spring-damper stiffness (k) and damping (c) parameters assuming unit mass.
struct SpringPreset {
  float stiffness{420.0F};
  float damping{34.0F};
};

/// zeta ~0.75: segmented pills, toggles, rail pill, micro-overshoot.
inline constexpr SpringPreset kSpringSnappy{520.0F, 34.0F};

/// zeta ~1.00: panels, accordions, view settle (critically damped, zero bounce).
inline constexpr SpringPreset kSpringCrisp{380.0F, 39.0F};

/// zeta ~1.00: responsive window resizes, pane docking glides, column recentering (~180ms settle, zero bounce).
inline constexpr SpringPreset kSpringResize{520.0F, 45.6F};

/// zeta ~1.00: theme crossfade, toast, tooltips, popovers.
inline constexpr SpringPreset kSpringGentle{240.0F, 31.0F};

/// Single-axis spring-damper integrator using sub-stepped semi-implicit Euler.
struct Spring1D {
  static constexpr float kRestPositionEpsilon = 0.0005F;
  static constexpr float kRestVelocityEpsilon = 0.002F;
  static constexpr float kMaxFrameDt = 0.05F;
  static constexpr float kMaxSubStep = 1.0F / 240.0F;

  float value{0.0F};
  float velocity{0.0F};
  float target{0.0F};
  bool initialized{false};

  /// Immediately jump to `v` with zero velocity (ignores non-finite inputs).
  void snap(float v) noexcept {
    if (!std::isfinite(v)) {
      return;
    }
    value = v;
    target = v;
    velocity = 0.0F;
    initialized = true;
  }

  /// Advance spring state by dt_sec using unconditionally stable sub-steps (<= 1/240s).
  void step(float dt_sec, SpringPreset preset = kSpringSnappy) noexcept {
    initialized = true;
    if (!(dt_sec > 0.0F) || !std::isfinite(dt_sec) || !std::isfinite(target)) {
      return;
    }
    if (!std::isfinite(value) || !std::isfinite(velocity)) {
      value = target;
      velocity = 0.0F;
      return;
    }
    if (is_settled()) {
      value = target;
      velocity = 0.0F;
      return;
    }

    const float clamped_dt = std::min(dt_sec, kMaxFrameDt);
    const int steps = std::max(1, static_cast<int>(std::ceil(clamped_dt / kMaxSubStep)));
    const float h = clamped_dt / static_cast<float>(steps);
    const float k = std::max(0.0F, preset.stiffness);
    const float c = std::max(0.0F, preset.damping);

    for (int i = 0; i < steps; ++i) {
      const float accel = k * (target - value) - c * velocity;
      velocity += accel * h;
      value += velocity * h;
    }

    if (std::abs(target - value) < kRestPositionEpsilon && std::abs(velocity) < kRestVelocityEpsilon) {
      value = target;
      velocity = 0.0F;
    }
  }

  /// True when position and velocity are within the rest deadzone of target (or non-finite).
  [[nodiscard]] bool is_settled() const noexcept {
    if (!std::isfinite(target) || !std::isfinite(value) || !std::isfinite(velocity)) {
      return true;
    }
    return std::abs(target - value) < kRestPositionEpsilon && std::abs(velocity) < kRestVelocityEpsilon;
  }
};

/// Persistent keyed store of springs, exponential smoothers, and hover-intent dwell timers.
class MotionStore {
public:
  static constexpr std::uint64_t kStaleFrameWindow = 180ULL;
  static constexpr std::uint64_t kPruneInterval = 60ULL;

  /// Advance the frame generation, cache clamped dt_sec, and periodically prune stale keys.
  void begin_frame(float dt_sec) noexcept {
    prev_active_count_ = cur_active_count_;
    cur_active_count_ = 0U;
    ++frame_gen_;
    dt_sec_ = (dt_sec > 0.0F && std::isfinite(dt_sec)) ? std::min(dt_sec, Spring1D::kMaxFrameDt) : 0.0F;
    if (frame_gen_ % kPruneInterval == 0ULL) {
      prune_stale(kStaleFrameWindow);
    }
  }

  /// Enable or disable reduced motion (when enabled, springs & smoothers snap immediately).
  void set_reduced(bool reduced) noexcept {
    reduced_ = reduced;
  }
  [[nodiscard]] bool reduced() const noexcept {
    return reduced_;
  }

  /// Step or initialize a keyed 1D spring once per frame generation (non-finite targets are ignored).
  [[nodiscard]] float
  spring(std::uint64_t id, float target, SpringPreset preset = kSpringSnappy, bool snap_if_new = true) {
    if (!std::isfinite(target)) {
      if (const auto it = springs_.find(id); it != springs_.end()) {
        return it->second.spring.value;
      }
      return 0.0F;
    }
    SpringEntry& entry = step_spring_entry(id, target, preset, snap_if_new);
    return entry.spring.value;
  }

  /// Step or initialize a pixel-coordinate 1D spring that settles within 0.25px and velocity < 2.5px/s.
  [[nodiscard]] float
  spring_px(std::uint64_t id, float target, SpringPreset preset = kSpringResize, bool snap_if_new = true) {
    if (!std::isfinite(target)) {
      if (const auto it = springs_.find(id); it != springs_.end()) {
        return it->second.spring.value;
      }
      return 0.0F;
    }
    SpringEntry& entry = step_spring_entry(id, target, preset, snap_if_new);
    Spring1D& s = entry.spring;
    if (std::abs(s.target - s.value) < 0.25F && std::abs(s.velocity) < 2.5F) {
      s.snap(target);
      update_active(entry.active_token, false);
      return target;
    }
    return s.value;
  }

  /// Step or initialize a keyed frame-rate-independent exponential damper once per frame generation.
  [[nodiscard]] float smooth(std::uint64_t id, float target, float speed = 16.0F, bool snap_if_new = true) {
    if (!std::isfinite(target)) {
      if (const auto it = smooths_.find(id); it != smooths_.end()) {
        return it->second.value;
      }
      return 0.0F;
    }
    auto [it, inserted] = smooths_.try_emplace(id);
    SmoothEntry& entry = it->second;
    if (reduced_) {
      entry.value = target;
      entry.target = target;
      entry.last_gen = frame_gen_;
      update_active(entry.active_token, false);
      return entry.value;
    }
    if (inserted || (!snap_if_new && frame_gen_ > entry.last_gen + 2ULL)) {
      entry.target = target;
      if (snap_if_new) {
        entry.value = target;
      } else {
        entry.value = 0.0F;
        step_smooth(entry, speed);
      }
      entry.last_gen = frame_gen_;
      update_active(entry.active_token, std::abs(entry.target - entry.value) >= Spring1D::kRestPositionEpsilon);
      return entry.value;
    }

    entry.target = target;
    if (entry.last_gen != frame_gen_) {
      step_smooth(entry, speed);
      entry.last_gen = frame_gen_;
    }
    update_active(entry.active_token, std::abs(entry.target - entry.value) >= Spring1D::kRestPositionEpsilon);
    return entry.value;
  }

  /// Accumulate continuous active dwell time (in seconds) for hover-intent gating.
  /// Resets to 0 when `active` is false or after being hidden for more than 2 frames.
  [[nodiscard]] float dwell(std::uint64_t id, bool active, float max_sec = 0.5F) {
    auto [it, inserted] = dwells_.try_emplace(id);
    DwellEntry& entry = it->second;
    entry.max_sec = (std::isfinite(max_sec) && max_sec > 0.01F) ? max_sec : 0.01F;
    if (!active) {
      entry.elapsed = 0.0F;
      entry.active = false;
      entry.last_gen = frame_gen_;
      update_active(entry.active_token, false);
      return 0.0F;
    }
    if (reduced_) {
      entry.elapsed = entry.max_sec;
      entry.active = true;
      entry.last_gen = frame_gen_;
      update_active(entry.active_token, false);
      return entry.elapsed;
    }
    if (inserted || frame_gen_ > entry.last_gen + 2ULL) {
      entry.elapsed = 0.0F;
    } else if (entry.last_gen != frame_gen_) {
      entry.elapsed = std::min(entry.max_sec, entry.elapsed + dt_sec_);
    }
    entry.active = true;
    entry.last_gen = frame_gen_;
    update_active(entry.active_token, entry.elapsed + 1e-4F < entry.max_sec);
    return entry.elapsed;
  }

  /// Immediately snap a keyed spring to `value` with zero velocity.
  void snap_spring(std::uint64_t id, float value) {
    if (!std::isfinite(value)) {
      return;
    }
    SpringEntry& entry = springs_[id];
    entry.spring.snap(value);
    entry.last_gen = frame_gen_;
    update_active(entry.active_token, false);
  }

  /// Immediately snap a keyed exponential smoother to `value`.
  void snap_smooth(std::uint64_t id, float value) {
    if (!std::isfinite(value)) {
      return;
    }
    SmoothEntry& entry = smooths_[id];
    entry.value = value;
    entry.target = value;
    entry.last_gen = frame_gen_;
    update_active(entry.active_token, false);
  }

  /// Remove keys that have not been queried for more than `max_idle_frames`.
  void prune_stale(std::uint64_t max_idle_frames = kStaleFrameWindow) noexcept {
    const auto is_stale = [this, gen = frame_gen_, max_idle_frames](const auto& kv) noexcept {
      if (gen > kv.second.last_gen && (gen - kv.second.last_gen) > max_idle_frames) {
        release_active_token(kv.second.active_token);
        return true;
      }
      return false;
    };
    std::erase_if(springs_, is_stale);
    std::erase_if(smooths_, is_stale);
    std::erase_if(dwells_, is_stale);
  }

  /// Clear all stored springs, smoothers, and hover-intent dwells.
  void clear() noexcept {
    springs_.clear();
    smooths_.clear();
    dwells_.clear();
    cur_active_count_ = 0U;
    prev_active_count_ = 0U;
  }

  /// O(1) check: true when any recently touched spring, smoother, or hover-intent dwell has not settled.
  [[nodiscard]] bool has_active_motion() const noexcept {
    return (cur_active_count_ + prev_active_count_) > 0U;
  }

  [[nodiscard]] float dt_sec() const noexcept {
    return dt_sec_;
  }
  [[nodiscard]] std::uint64_t frame_gen() const noexcept {
    return frame_gen_;
  }
  [[nodiscard]] std::size_t spring_count() const noexcept {
    return springs_.size();
  }
  [[nodiscard]] std::size_t smooth_count() const noexcept {
    return smooths_.size();
  }
  [[nodiscard]] bool contains_spring(std::uint64_t id) const noexcept {
    return springs_.contains(id);
  }
  [[nodiscard]] bool contains_smooth(std::uint64_t id) const noexcept {
    return smooths_.contains(id);
  }
  [[nodiscard]] std::optional<float> peek_spring(std::uint64_t id) const noexcept {
    if (const auto it = springs_.find(id); it != springs_.end()) {
      return it->second.spring.value;
    }
    return std::nullopt;
  }
  [[nodiscard]] std::optional<float> peek_smooth(std::uint64_t id) const noexcept {
    if (const auto it = smooths_.find(id); it != smooths_.end()) {
      return it->second.value;
    }
    return std::nullopt;
  }

private:
  struct SpringEntry {
    Spring1D spring{};
    std::uint64_t last_gen{0};
    std::uint64_t active_token{0};
  };

  struct SmoothEntry {
    float value{0.0F};
    float target{0.0F};
    std::uint64_t last_gen{0};
    std::uint64_t active_token{0};
  };

  struct DwellEntry {
    float elapsed{0.0F};
    float max_sec{0.5F};
    bool active{false};
    std::uint64_t last_gen{0};
    std::uint64_t active_token{0};
  };

  void release_active_token(std::uint64_t tok) noexcept {
    const std::uint64_t cur_tok = frame_gen_ + 1ULL;
    const std::uint64_t prev_tok = frame_gen_;
    if (tok == cur_tok && cur_active_count_ > 0U) {
      --cur_active_count_;
    } else if (prev_tok > 0ULL && tok == prev_tok && prev_active_count_ > 0U) {
      --prev_active_count_;
    }
  }

  void update_active(std::uint64_t& entry_token, bool is_now_active) noexcept {
    release_active_token(entry_token);
    if (is_now_active) {
      entry_token = frame_gen_ + 1ULL;
      ++cur_active_count_;
    } else {
      entry_token = 0ULL;
    }
  }

  SpringEntry& step_spring_entry(std::uint64_t id, float target, SpringPreset preset, bool snap_if_new) {
    auto [it, inserted] = springs_.try_emplace(id);
    SpringEntry& entry = it->second;
    if (reduced_) {
      entry.spring.snap(target);
      entry.last_gen = frame_gen_;
      update_active(entry.active_token, false);
      return entry;
    }
    if (inserted || (!snap_if_new && frame_gen_ > entry.last_gen + 2ULL)) {
      if (snap_if_new) {
        entry.spring.snap(target);
      } else {
        entry.spring.snap(0.0F);
        entry.spring.target = target;
        entry.spring.step(dt_sec_, preset);
      }
      entry.last_gen = frame_gen_;
      update_active(entry.active_token, !entry.spring.is_settled());
      return entry;
    }

    entry.spring.target = target;
    if (entry.last_gen != frame_gen_) {
      entry.spring.step(dt_sec_, preset);
      entry.last_gen = frame_gen_;
    }
    update_active(entry.active_token, !entry.spring.is_settled());
    return entry;
  }

  void step_smooth(SmoothEntry& entry, float speed) const noexcept {
    if (dt_sec_ <= 0.0F) {
      return;
    }
    const float rate = std::max(0.0F, speed);
    const float alpha = 1.0F - std::exp(-rate * dt_sec_);
    entry.value += (entry.target - entry.value) * alpha;
    if (std::abs(entry.target - entry.value) < Spring1D::kRestPositionEpsilon) {
      entry.value = entry.target;
    }
  }

  std::unordered_map<std::uint64_t, SpringEntry> springs_{};
  std::unordered_map<std::uint64_t, SmoothEntry> smooths_{};
  std::unordered_map<std::uint64_t, DwellEntry> dwells_{};
  float dt_sec_{0.016F};
  std::uint64_t frame_gen_{0};
  std::size_t cur_active_count_{0U};
  std::size_t prev_active_count_{0U};
  bool reduced_{false};
};

/// Smoothly interpolate every color token in SyntaxPalette between a and b.
[[nodiscard]] inline constexpr SyntaxPalette
lerp_syntax_palette(const SyntaxPalette& a, const SyntaxPalette& b, float t) noexcept {
  const float u = std::clamp(t, 0.0F, 1.0F);
  return SyntaxPalette{
      .plain = lerp_color(a.plain, b.plain, u),
      .keyword = lerp_color(a.keyword, b.keyword, u),
      .type = lerp_color(a.type, b.type, u),
      .string = lerp_color(a.string, b.string, u),
      .number = lerp_color(a.number, b.number, u),
      .comment = lerp_color(a.comment, b.comment, u),
      .function = lerp_color(a.function, b.function, u),
      .operator_tok = lerp_color(a.operator_tok, b.operator_tok, u),
      .preprocessor = lerp_color(a.preprocessor, b.preprocessor, u),
  };
}

/// Smoothly interpolate every Color field (including syntax and chart_colors) between two themes.
[[nodiscard]] inline constexpr Theme lerp_theme(const Theme& a, const Theme& b, float t) noexcept {
  const float u = std::clamp(t, 0.0F, 1.0F);
  if (u <= 0.0F) {
    return a;
  }
  if (u >= 1.0F) {
    return b;
  }

  std::array<Color, 8> charts{};
  for (std::size_t i = 0; i < charts.size(); ++i) {
    charts[i] = lerp_color(a.chart_colors[i], b.chart_colors[i], u);
  }

  return Theme{
      .dark = (u < 0.5F) ? a.dark : b.dark,
      .bg = lerp_color(a.bg, b.bg, u),
      .rail = lerp_color(a.rail, b.rail, u),
      .sidebar = lerp_color(a.sidebar, b.sidebar, u),
      .inspector = lerp_color(a.inspector, b.inspector, u),
      .sidebar_hover = lerp_color(a.sidebar_hover, b.sidebar_hover, u),
      .surface = lerp_color(a.surface, b.surface, u),
      .raised = lerp_color(a.raised, b.raised, u),
      .panel = lerp_color(a.panel, b.panel, u),
      .hover = lerp_color(a.hover, b.hover, u),
      .input_bg = lerp_color(a.input_bg, b.input_bg, u),
      .tab_track = lerp_color(a.tab_track, b.tab_track, u),
      .toggle_off = lerp_color(a.toggle_off, b.toggle_off, u),
      .overlay = lerp_color(a.overlay, b.overlay, u),
      .scrollbar = lerp_color(a.scrollbar, b.scrollbar, u),
      .scrollbar_hover = lerp_color(a.scrollbar_hover, b.scrollbar_hover, u),
      .bubble_agent = lerp_color(a.bubble_agent, b.bubble_agent, u),
      .bubble_user = lerp_color(a.bubble_user, b.bubble_user, u),
      .bubble_user_border = lerp_color(a.bubble_user_border, b.bubble_user_border, u),
      .bubble_quote = lerp_color(a.bubble_quote, b.bubble_quote, u),
      .bubble_user_text = lerp_color(a.bubble_user_text, b.bubble_user_text, u),
      .text = lerp_color(a.text, b.text, u),
      .subtext = lerp_color(a.subtext, b.subtext, u),
      .muted = lerp_color(a.muted, b.muted, u),
      .link = lerp_color(a.link, b.link, u),
      .line = lerp_color(a.line, b.line, u),
      .line_soft = lerp_color(a.line_soft, b.line_soft, u),
      .line_strong = lerp_color(a.line_strong, b.line_strong, u),
      .selected = lerp_color(a.selected, b.selected, u),
      .selected_text = lerp_color(a.selected_text, b.selected_text, u),
      .selection = lerp_color(a.selection, b.selection, u),
      .accent = lerp_color(a.accent, b.accent, u),
      .accent_hover = lerp_color(a.accent_hover, b.accent_hover, u),
      .accent_soft = lerp_color(a.accent_soft, b.accent_soft, u),
      .accent_line = lerp_color(a.accent_line, b.accent_line, u),
      .on_accent = lerp_color(a.on_accent, b.on_accent, u),
      .green = lerp_color(a.green, b.green, u),
      .green_soft = lerp_color(a.green_soft, b.green_soft, u),
      .blue = lerp_color(a.blue, b.blue, u),
      .blue_soft = lerp_color(a.blue_soft, b.blue_soft, u),
      .red = lerp_color(a.red, b.red, u),
      .red_soft = lerp_color(a.red_soft, b.red_soft, u),
      .amber = lerp_color(a.amber, b.amber, u),
      .amber_soft = lerp_color(a.amber_soft, b.amber_soft, u),
      .code_bg = lerp_color(a.code_bg, b.code_bg, u),
      .code_header = lerp_color(a.code_header, b.code_header, u),
      .code_border = lerp_color(a.code_border, b.code_border, u),
      .syntax = lerp_syntax_palette(a.syntax, b.syntax, u),
      .chart_colors = charts,
      .chart_hatch_stripe = lerp_color(a.chart_hatch_stripe, b.chart_hatch_stripe, u),
      .shadow = lerp_color(a.shadow, b.shadow, u),
      .shadow_strong = lerp_color(a.shadow_strong, b.shadow_strong, u),
      .top_highlight = lerp_color(a.top_highlight, b.top_highlight, u),
  };
}

}  // namespace orangutan::vkui
