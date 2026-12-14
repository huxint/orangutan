#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace orangutan::vkui {

/// Streaming text reveal visual style selectable in Chat & Rendering preferences.
enum class StreamRevealStyle : std::uint8_t {
  blur_in = 0,
  pixel_trail,
};

/// GPU fragment shader glyph effect mode (packed into `UiInstance::params[1]`).
enum class GlyphRevealEffect : std::uint8_t {
  none = 0,
  blur_in = 1,
  pixel_trail = 2,
};

/// Pure timing and optical constants for streaming text reveal.
struct StreamRevealConfig {
  static constexpr float kBlurInDurationSec = 0.38F;
  static constexpr float kBlurInMaxRadiusPx = 1.6F;

  static constexpr float kPixelTrailDurationSec = 0.36F;
  static constexpr float kPixelTrailMaxCellPx = 3.0F;
  static constexpr float kPixelTrailParticleMaxLifetimeSec = 0.36F;

  static constexpr float kBaseCharStepSec = 0.011F;
  static constexpr float kMaxFrontierLagSec = 0.12F;
  static constexpr float kMaxRevealWindowSec = 0.38F;
};

/// Evaluated per-glyph reveal appearance at a specific timestamp.
struct GlyphRevealSample {
  GlyphRevealEffect effect{GlyphRevealEffect::none};
  float alpha{1.0F};
  float effect_param_px{0.0F};  ///< Blur sigma (logical px) for blur_in; block size (logical px) for pixel_trail.
  float age_sec{0.0F};          ///< Elapsed time since this character's scheduled birth (< 0 before birth).
  bool visible{true};
  bool settled{true};
};

/// Single deterministic square micro-pixel particle emitted by `Pixel trail`.
struct PixelParticle {
  float x{0.0F};     ///< Top-left X in logical px.
  float y{0.0F};     ///< Top-left Y in logical px.
  float size{2.0F};  ///< Square side length in logical px, strictly in [2.0, 3.0].
  float alpha{0.0F};
};

/// Fixed-capacity stack batch of alive micro-pixel particles for one glyph (zero heap allocation).
struct PixelParticleBatch {
  std::array<PixelParticle, 2> items{};
  std::uint8_t count{0U};
};

/// Contiguous plain-text byte interval mapped linearly to staggered per-character birth times.
struct RevealSegment {
  std::uint32_t byte_begin{0U};
  std::uint32_t byte_end{0U};
  float birth_start{0.0F};
  float birth_end{0.0F};
};

/// Count UTF-8 codepoints in `utf8` (leading bytes where `(byte & 0xC0) != 0x80`).
[[nodiscard]] std::uint32_t count_utf8_codepoints(std::string_view utf8) noexcept;

/// Return total active animation window in seconds for the given reveal style.
[[nodiscard]] constexpr float reveal_window_sec(StreamRevealStyle style) noexcept {
  return (style == StreamRevealStyle::pixel_trail) ? StreamRevealConfig::kPixelTrailDurationSec
                                                   : StreamRevealConfig::kBlurInDurationSec;
}

/// Pure value curve mapping glyph age (seconds since scheduled birth) to optical reveal parameters.
[[nodiscard]] GlyphRevealSample evaluate_glyph_reveal(float age_sec, StreamRevealStyle style) noexcept;

/// Pure, zero-allocation deterministic particle trajectory for `Pixel trail` keyed by `(doc_key, byte_offset)`.
[[nodiscard]] PixelParticleBatch sample_pixel_trail_particles(std::uint64_t doc_key,
                                                              std::uint32_t byte_offset,
                                                              float glyph_x,
                                                              float glyph_y,
                                                              float glyph_w,
                                                              float glyph_h,
                                                              float age_sec) noexcept;

/// Pure-logic streaming frontier pacer mapping bursty SSE deltas to smooth, lag-bounded per-character birth times.
class StreamRevealTracker {
public:
  /// Observe the latest document plain-text byte length and newly arrived UTF-8 character count.
  void observe(std::uint32_t total_bytes,
               std::uint32_t delta_chars,
               bool streaming,
               bool stopped,
               bool reduce_motion,
               float now_sec);

  /// Convenience overload computing byte length and newly arrived UTF-8 character count directly from plain text.
  void observe_text(std::string_view plain_text, bool streaming, bool stopped, bool reduce_motion, float now_sec);

  /// Immediately converge all in-flight reveals to crisp steady state with zero remaining animation.
  void converge(std::uint32_t total_bytes) noexcept;
  void converge() noexcept;

  /// Mark the tracker detached (e.g. leaving the chat view) so returning settles accumulated history cleanly.
  void detach() noexcept;

  /// Advance pruning without changing known byte length.
  void prune(float now_sec) noexcept;

  /// True while any byte in the trailing frontier has not finished animating at `now_sec`.
  [[nodiscard]] bool is_active(float now_sec, StreamRevealStyle style) const noexcept;

  /// Fast O(1)/O(log K) range test: true if any byte in `[byte_begin, byte_end)` is still animating.
  [[nodiscard]] bool has_unsettled_in_range(std::uint32_t byte_begin,
                                            std::uint32_t byte_end,
                                            float now_sec,
                                            StreamRevealStyle style) const noexcept;

  /// Scheduled birth timestamp for `byte_pos`, or `std::nullopt` if already settled before the active frontier.
  [[nodiscard]] std::optional<float> birth_time(std::uint32_t byte_pos) const noexcept;

  /// Evaluate reveal state for `byte_pos` at `now_sec`.
  [[nodiscard]] GlyphRevealSample sample(std::uint32_t byte_pos, float now_sec, StreamRevealStyle style) const noexcept;

  [[nodiscard]] std::uint32_t known_bytes() const noexcept {
    return known_bytes_;
  }
  [[nodiscard]] std::uint32_t settled_bytes() const noexcept {
    return settled_bytes_;
  }
  [[nodiscard]] bool initialized() const noexcept {
    return initialized_;
  }
  [[nodiscard]] const std::vector<RevealSegment>& segments() const noexcept {
    return segments_;
  }

private:
  void truncate_to(std::uint32_t total_bytes) noexcept;

  bool initialized_{false};
  bool was_streaming_{false};
  std::uint32_t known_bytes_{0U};
  std::uint32_t settled_bytes_{0U};
  float frontier_end_time_{0.0F};
  std::vector<RevealSegment> segments_{};
};

}  // namespace orangutan::vkui
