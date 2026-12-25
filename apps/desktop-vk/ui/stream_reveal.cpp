#include "ui/stream_reveal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <ranges>

namespace orangutan::vkui {
namespace {

constexpr std::size_t kMaxSegments = 256U;

[[nodiscard]] constexpr float smoothstep(float edge0, float edge1, float x) noexcept {
  if (edge1 <= edge0) {
    return x >= edge1 ? 1.0F : 0.0F;
  }
  const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0F, 1.0F);
  return t * t * (3.0F - 2.0F * t);
}

[[nodiscard]] constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

[[nodiscard]] constexpr float hash_unit_float(std::uint64_t bits) noexcept {
  // Use top 24 bits for exact IEEE-754 float uniform distribution in [0, 1).
  return static_cast<float>((bits >> 40U) & 0xFFFFFFULL) * (1.0F / 16777216.0F);
}

}  // namespace

std::uint32_t count_utf8_codepoints(std::string_view utf8) noexcept {
  return static_cast<std::uint32_t>(
      std::ranges::count_if(utf8, [](char ch) noexcept { return (static_cast<std::uint8_t>(ch) & 0xC0U) != 0x80U; }));
}

GlyphRevealSample evaluate_glyph_reveal(float age_sec, StreamRevealStyle style) noexcept {
  if (!std::isfinite(age_sec)) {
    return GlyphRevealSample{};
  }

  if (style == StreamRevealStyle::blur_in) {
    constexpr float kDur = StreamRevealConfig::kBlurInDurationSec;
    if (age_sec <= 0.0F) {
      return GlyphRevealSample{
          .effect = GlyphRevealEffect::blur_in,
          .alpha = 0.0F,
          .effect_param_px = StreamRevealConfig::kBlurInMaxRadiusPx,
          .age_sec = age_sec,
          .visible = false,
          .settled = false,
      };
    }
    if (age_sec >= kDur) {
      return GlyphRevealSample{
          .effect = GlyphRevealEffect::none,
          .alpha = 1.0F,
          .effect_param_px = 0.0F,
          .age_sec = age_sec,
          .visible = true,
          .settled = true,
      };
    }
    const float t = age_sec / kDur;
    const float alpha = smoothstep(0.0F, 0.78F, t);
    const float blur_px = StreamRevealConfig::kBlurInMaxRadiusPx * std::pow(1.0F - t, 1.8F);
    return GlyphRevealSample{
        .effect = blur_px > 0.02F ? GlyphRevealEffect::blur_in : GlyphRevealEffect::none,
        .alpha = alpha,
        .effect_param_px = blur_px > 0.02F ? blur_px : 0.0F,
        .age_sec = age_sec,
        .visible = alpha > 0.002F,
        .settled = false,
    };
  }

  // Pixel trail: low-contrast ~3px pixel block smoothly sharpening to crisp text over ~360ms.
  constexpr float kDur = StreamRevealConfig::kPixelTrailDurationSec;
  if (age_sec <= 0.0F) {
    return GlyphRevealSample{
        .effect = GlyphRevealEffect::pixel_trail,
        .alpha = 0.0F,
        .effect_param_px = StreamRevealConfig::kPixelTrailMaxCellPx,
        .age_sec = age_sec,
        .visible = false,
        .settled = false,
    };
  }
  if (age_sec >= kDur) {
    return GlyphRevealSample{
        .effect = GlyphRevealEffect::none,
        .alpha = 1.0F,
        .effect_param_px = 0.0F,
        .age_sec = age_sec,
        .visible = true,
        .settled = true,
    };
  }
  const float t = age_sec / kDur;
  const float enter = smoothstep(0.0F, 0.12F, t);
  const float contrast = 0.40F + 0.60F * smoothstep(0.10F, 0.92F, t);
  const float alpha = enter * contrast;
  const float pixel_t = std::pow(1.0F - t, 1.5F);
  const float cell_px = 1.0F + (StreamRevealConfig::kPixelTrailMaxCellPx - 1.0F) * pixel_t;
  const bool use_pixel_fx = cell_px > 1.02F;
  return GlyphRevealSample{
      .effect = use_pixel_fx ? GlyphRevealEffect::pixel_trail : GlyphRevealEffect::none,
      .alpha = alpha,
      .effect_param_px = use_pixel_fx ? cell_px : 0.0F,
      .age_sec = age_sec,
      .visible = alpha > 0.002F,
      .settled = false,
  };
}

PixelParticleBatch sample_pixel_trail_particles(std::uint64_t doc_key,
                                                std::uint32_t byte_offset,
                                                float glyph_x,
                                                float glyph_y,
                                                float glyph_w,
                                                float glyph_h,
                                                float age_sec) noexcept {
  PixelParticleBatch out{};
  if (glyph_w <= 0.0F || glyph_h <= 0.0F || !std::isfinite(age_sec) || age_sec <= 0.0F ||
      age_sec >= StreamRevealConfig::kPixelTrailParticleMaxLifetimeSec) {
    return out;
  }

  const std::uint64_t base_seed =
      splitmix64(doc_key ^ splitmix64(static_cast<std::uint64_t>(byte_offset) * 0x9E3779B97F4A7C15ULL + 1ULL));
  const std::uint8_t total_particles = static_cast<std::uint8_t>(1U + (base_seed & 1ULL));

  for (std::uint8_t i = 0U; i < total_particles; ++i) {
    const std::uint64_t h0 = splitmix64(base_seed + static_cast<std::uint64_t>(i + 1U) * 0xD6E8FEB86659FD93ULL);
    const std::uint64_t h1 = splitmix64(h0);
    const std::uint64_t h2 = splitmix64(h1);

    const float u_size = hash_unit_float(h0);
    const float u_life = hash_unit_float(h0 << 24U);
    const float u_delay = hash_unit_float(h1);
    const float u_sx = hash_unit_float(h1 << 24U);
    const float u_sy = hash_unit_float(h2);
    const float u_vx = hash_unit_float(h2 << 24U);
    const float u_vy = hash_unit_float(splitmix64(h2));

    const float delay = (i == 0U) ? 0.0F : (0.018F + u_delay * 0.032F);
    const float max_life = StreamRevealConfig::kPixelTrailParticleMaxLifetimeSec - delay;
    const float lifetime = std::min(max_life, 0.22F + u_life * 0.13F);
    if (lifetime <= 0.01F || age_sec <= delay || age_sec >= delay + lifetime) {
      continue;
    }

    const float pt = (age_sec - delay) / lifetime;
    const float drift = 1.0F - (1.0F - pt) * (1.0F - pt);
    const float fade_in = smoothstep(0.0F, 0.14F, pt);
    const float fade_out = (1.0F - pt) * (1.0F - pt);
    const float alpha = 0.56F * fade_in * fade_out;
    if (alpha <= 0.004F) {
      continue;
    }

    const float size = 2.0F + u_size;  // Strictly in [2.0, 3.0) logical px.
    const float sx = glyph_x + glyph_w * (0.20F + 0.65F * u_sx);
    const float sy = glyph_y + glyph_h * (0.15F + 0.70F * u_sy);
    const float vx = -2.2F + 8.0F * u_vx;  // Gentle horizontal scatter [-2.2, +5.8] px.
    const float vy = -5.2F + 7.2F * u_vy;  // Gentle upward-biased float [-5.2, +2.0] px.

    out.items[out.count++] = PixelParticle{
        .x = sx + vx * drift - size * 0.5F,
        .y = sy + vy * drift - size * 0.5F,
        .size = size,
        .alpha = alpha,
    };
  }
  return out;
}

void StreamRevealTracker::converge(std::uint32_t total_bytes) noexcept {
  initialized_ = true;
  was_streaming_ = false;
  known_bytes_ = total_bytes;
  settled_bytes_ = total_bytes;
  segments_.clear();
}

void StreamRevealTracker::converge() noexcept {
  converge(known_bytes_);
}

void StreamRevealTracker::detach() noexcept {
  initialized_ = false;
  was_streaming_ = false;
  segments_.clear();
  settled_bytes_ = known_bytes_;
}

void StreamRevealTracker::truncate_to(std::uint32_t total_bytes) noexcept {
  known_bytes_ = total_bytes;
  settled_bytes_ = std::min(settled_bytes_, total_bytes);
  while (!segments_.empty() && segments_.back().byte_begin >= total_bytes) {
    segments_.pop_back();
  }
  if (!segments_.empty() && segments_.back().byte_end > total_bytes) {
    RevealSegment& tail = segments_.back();
    const float old_span = static_cast<float>(tail.byte_end - tail.byte_begin);
    const float new_span = static_cast<float>(total_bytes - tail.byte_begin);
    tail.birth_end = tail.birth_start + (tail.birth_end - tail.birth_start) * (new_span / old_span);
    tail.byte_end = total_bytes;
  } else if (segments_.empty()) {
    settled_bytes_ = known_bytes_;
  }
  frontier_end_time_ = segments_.empty() ? 0.0F : segments_.back().birth_end;
}

void StreamRevealTracker::prune(float now_sec) noexcept {
  if (segments_.empty()) {
    settled_bytes_ = known_bytes_;
    return;
  }
  const float expire_before = now_sec - StreamRevealConfig::kMaxRevealWindowSec;
  std::size_t expired_count = 0U;
  while (expired_count < segments_.size() && segments_[expired_count].birth_end <= expire_before) {
    settled_bytes_ = std::max(settled_bytes_, segments_[expired_count].byte_end);
    ++expired_count;
  }
  if (expired_count > 0U) {
    segments_.erase(segments_.begin(), segments_.begin() + static_cast<std::ptrdiff_t>(expired_count));
  }
  if (segments_.empty()) {
    settled_bytes_ = known_bytes_;
  }
}

void StreamRevealTracker::observe(std::uint32_t total_bytes,
                                  std::uint32_t delta_chars,
                                  bool streaming,
                                  bool stopped,
                                  bool reduce_motion,
                                  float now_sec) {
  if (!std::isfinite(now_sec)) {
    now_sec = 0.0F;
  }

  if (stopped || reduce_motion) {
    converge(total_bytes);
    frontier_end_time_ = now_sec;
    return;
  }

  if (!initialized_) {
    // Cold attach (history message or switching back to an in-progress streaming session):
    // already-arrived bytes render crisply immediately; only subsequent frontier deltas animate.
    initialized_ = true;
    was_streaming_ = streaming;
    known_bytes_ = total_bytes;
    settled_bytes_ = total_bytes;
    frontier_end_time_ = now_sec;
    segments_.clear();
    return;
  }

  if (total_bytes < known_bytes_) {
    truncate_to(total_bytes);
  }

  prune(now_sec);

  const bool allow_new_delta = streaming || was_streaming_;
  if (total_bytes > known_bytes_) {
    if (allow_new_delta) {
      const std::uint32_t byte_begin = known_bytes_;
      const std::uint32_t byte_end = total_bytes;
      const std::uint32_t chars = delta_chars > 0U ? delta_chars : (byte_end - byte_begin);

      const float max_end = now_sec + StreamRevealConfig::kMaxFrontierLagSec;
      const float seg_start = std::clamp(std::max(now_sec, frontier_end_time_), now_sec, max_end);
      const float budget = std::max(0.0F, max_end - seg_start);
      const float desired_span = static_cast<float>(chars) * StreamRevealConfig::kBaseCharStepSec;
      const float seg_end = seg_start + std::min(desired_span, budget);

      // Keep segment list bounded under extreme high-frequency churn by retiring the oldest segment if full.
      if (segments_.size() >= kMaxSegments) {
        settled_bytes_ = std::max(settled_bytes_, segments_.front().byte_end);
        segments_.erase(segments_.begin());
      }
      segments_.push_back(RevealSegment{
          .byte_begin = byte_begin,
          .byte_end = byte_end,
          .birth_start = seg_start,
          .birth_end = seg_end,
      });
      frontier_end_time_ = seg_end;
      known_bytes_ = byte_end;
    } else {
      converge(total_bytes);
      frontier_end_time_ = now_sec;
    }
  }

  was_streaming_ = streaming;
}

void StreamRevealTracker::observe_text(std::string_view plain_text,
                                       bool streaming,
                                       bool stopped,
                                       bool reduce_motion,
                                       float now_sec) {
  const auto total_bytes =
      static_cast<std::uint32_t>(std::min<std::size_t>(plain_text.size(), std::numeric_limits<std::uint32_t>::max()));
  std::uint32_t delta_chars = 0U;
  if (initialized_ && total_bytes > known_bytes_) {
    delta_chars = count_utf8_codepoints(plain_text.substr(known_bytes_, total_bytes - known_bytes_));
  }
  observe(total_bytes, delta_chars, streaming, stopped, reduce_motion, now_sec);
}

bool StreamRevealTracker::is_active(float now_sec, StreamRevealStyle style) const noexcept {
  if (segments_.empty()) {
    return false;
  }
  return now_sec < segments_.back().birth_end + reveal_window_sec(style);
}

std::optional<float> StreamRevealTracker::birth_time(std::uint32_t byte_pos) const noexcept {
  if (segments_.empty() || byte_pos < settled_bytes_) {
    return std::nullopt;
  }
  const auto it = std::ranges::upper_bound(segments_, byte_pos, {}, &RevealSegment::byte_end);
  if (it == segments_.end()) {
    return segments_.back().birth_end;
  }
  if (byte_pos < it->byte_begin) {
    return std::nullopt;
  }
  const std::uint32_t span_bytes = it->byte_end - it->byte_begin;
  if (span_bytes <= 1U) {
    return it->birth_start;
  }
  const float frac = static_cast<float>(byte_pos - it->byte_begin) / static_cast<float>(span_bytes);
  return it->birth_start + frac * (it->birth_end - it->birth_start);
}

bool StreamRevealTracker::has_unsettled_in_range(std::uint32_t byte_begin,
                                                 std::uint32_t byte_end,
                                                 float now_sec,
                                                 StreamRevealStyle style) const noexcept {
  if (segments_.empty() || byte_end <= byte_begin || byte_end <= settled_bytes_) {
    return false;
  }
  // Birth times are monotonically non-decreasing; if the last byte in the range has finished, all earlier ones have
  // too.
  const std::optional<float> last_birth = birth_time(byte_end - 1U);
  if (!last_birth.has_value()) {
    return false;
  }
  return now_sec < *last_birth + reveal_window_sec(style);
}

GlyphRevealSample
StreamRevealTracker::sample(std::uint32_t byte_pos, float now_sec, StreamRevealStyle style) const noexcept {
  const std::optional<float> birth = birth_time(byte_pos);
  if (!birth.has_value()) {
    return GlyphRevealSample{};
  }
  return evaluate_glyph_reveal(now_sec - *birth, style);
}

}  // namespace orangutan::vkui
