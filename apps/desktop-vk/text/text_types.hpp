#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace orangutan::vkui {

enum class FontStyle : std::uint8_t {
  regular = 0,
  medium,
  semibold,
  bold,
  italic,
  bold_italic,
  mono,
};

struct FontMetrics {
  float ascent{0.0F};
  float descent{0.0F};
  float cap_height{0.0F};
  float x_height{0.0F};
  float line_height{0.0F};

  /// Baseline Y offset from box top so cap-height sits optically centered inside box_h.
  [[nodiscard]] constexpr float baseline_offset_for_center(float box_h) const noexcept {
    return (box_h + cap_height) * 0.5F;
  }

  /// Top-of-line Y offset from box top so cap-height sits optically centered inside box_h.
  [[nodiscard]] constexpr float top_offset_for_center(float box_h) const noexcept {
    return baseline_offset_for_center(box_h) - ascent;
  }
};

/// Dimensions of a wrapped multi-line text block in logical pixels.
struct TextBlockMetrics {
  float width{0.0F};
  float height{0.0F};
  std::size_t line_count{0};
};

/// Owned visual line produced by text wrapping (shared between FontAtlas and TextEditor wrap cache).
struct WrappedLine {
  std::string text{};
  std::size_t byte_start{0};
  std::size_t byte_end{0};
  float width{0.0F};
};

/// Non-owning visual line slice yielded during zero-allocation wrapped text traversal.
struct WrappedLineView {
  std::string_view text{};
  std::size_t byte_start{0};
  std::size_t byte_end{0};
  float width{0.0F};
};

/// OpenType MATH table constants scaled to logical pixels at a requested font size.
struct MathConstants {
  float axis_height{0.0F};
  float accent_base_height{0.0F};
  float flattened_accent_base_height{0.0F};
  float display_operator_min_height{0.0F};
  float script_scale{0.70F};
  float script_script_scale{0.55F};

  float sub_shift_down{0.0F};
  float sub_top_max{0.0F};
  float sub_baseline_drop_min{0.0F};
  float sup_shift_up{0.0F};
  float sup_shift_up_cramped{0.0F};
  float sup_bottom_min{0.0F};
  float sup_baseline_drop_max{0.0F};
  float sub_sup_gap_min{0.0F};
  float sup_bottom_max_with_sub{0.0F};
  float space_after_script{0.0F};

  float upper_limit_gap_min{0.0F};
  float upper_limit_baseline_rise_min{0.0F};
  float lower_limit_gap_min{0.0F};
  float lower_limit_baseline_drop_min{0.0F};

  float stack_top_shift_up{0.0F};
  float stack_top_display_shift_up{0.0F};
  float stack_bottom_shift_down{0.0F};
  float stack_bottom_display_shift_down{0.0F};
  float stack_gap_min{0.0F};
  float stack_display_gap_min{0.0F};

  float fraction_num_shift_up{0.0F};
  float fraction_num_display_shift_up{0.0F};
  float fraction_denom_shift_down{0.0F};
  float fraction_denom_display_shift_down{0.0F};
  float fraction_num_gap_min{0.0F};
  float fraction_num_display_gap_min{0.0F};
  float fraction_rule_thickness{0.0F};
  float fraction_denom_gap_min{0.0F};
  float fraction_denom_display_gap_min{0.0F};

  float radical_vertical_gap{0.0F};
  float radical_display_vertical_gap{0.0F};
  float radical_rule_thickness{0.0F};
  float radical_extra_ascender{0.0F};
  float radical_kern_before_degree{0.0F};
  float radical_kern_after_degree{0.0F};
  float radical_degree_bottom_raise_percent{0.55F};

  float overbar_vertical_gap{0.0F};
  float overbar_rule_thickness{0.0F};
  float overbar_extra_ascender{0.0F};
  float underbar_vertical_gap{0.0F};
  float underbar_rule_thickness{0.0F};
  float underbar_extra_descender{0.0F};

  float min_connector_overlap_v{0.0F};
  float min_connector_overlap_h{0.0F};

  /// Exact STIX Two Math proportional constants for pure layout tests and fallback when MATH data is unavailable.
  [[nodiscard]] static constexpr MathConstants default_for_pt(float pt) noexcept {
    return MathConstants{
        .axis_height = pt * 0.258F,
        .accent_base_height = pt * 0.480F,
        .flattened_accent_base_height = pt * 0.656F,
        .display_operator_min_height = pt * 1.800F,
        .script_scale = 0.70F,
        .script_script_scale = 0.55F,
        .sub_shift_down = pt * 0.210F,
        .sub_top_max = pt * 0.368F,
        .sub_baseline_drop_min = pt * 0.160F,
        .sup_shift_up = pt * 0.360F,
        .sup_shift_up_cramped = pt * 0.252F,
        .sup_bottom_min = pt * 0.120F,
        .sup_baseline_drop_max = pt * 0.230F,
        .sub_sup_gap_min = pt * 0.150F,
        .sup_bottom_max_with_sub = pt * 0.380F,
        .space_after_script = pt * 0.040F,
        .upper_limit_gap_min = pt * 0.135F,
        .upper_limit_baseline_rise_min = pt * 0.300F,
        .lower_limit_gap_min = pt * 0.135F,
        .lower_limit_baseline_drop_min = pt * 0.670F,
        .stack_top_shift_up = pt * 0.470F,
        .stack_top_display_shift_up = pt * 0.780F,
        .stack_bottom_shift_down = pt * 0.385F,
        .stack_bottom_display_shift_down = pt * 0.690F,
        .stack_gap_min = pt * 0.150F,
        .stack_display_gap_min = pt * 0.300F,
        .fraction_num_shift_up = pt * 0.585F,
        .fraction_num_display_shift_up = pt * 0.640F,
        .fraction_denom_shift_down = pt * 0.585F,
        .fraction_denom_display_shift_down = pt * 0.640F,
        .fraction_num_gap_min = pt * 0.068F,
        .fraction_num_display_gap_min = pt * 0.150F,
        .fraction_rule_thickness = pt * 0.068F,
        .fraction_denom_gap_min = pt * 0.068F,
        .fraction_denom_display_gap_min = pt * 0.150F,
        .radical_vertical_gap = pt * 0.085F,
        .radical_display_vertical_gap = pt * 0.170F,
        .radical_rule_thickness = pt * 0.068F,
        .radical_extra_ascender = pt * 0.078F,
        .radical_kern_before_degree = pt * 0.065F,
        .radical_kern_after_degree = -pt * 0.335F,
        .radical_degree_bottom_raise_percent = 0.55F,
        .overbar_vertical_gap = pt * 0.175F,
        .overbar_rule_thickness = pt * 0.068F,
        .overbar_extra_ascender = pt * 0.068F,
        .underbar_vertical_gap = pt * 0.175F,
        .underbar_rule_thickness = pt * 0.068F,
        .underbar_extra_descender = pt * 0.068F,
        .min_connector_overlap_v = pt * 0.050F,
        .min_connector_overlap_h = pt * 0.050F,
    };
  }
};

/// Exact ink & typographic metrics of a single OpenType MATH glyph at a logical point size.
struct MathGlyphMetrics {
  std::uint32_t glyph_id{0U};
  float advance{0.0F};
  float ascent{0.0F};             ///< Positive extent above baseline (clamped >= 0).
  float descent{0.0F};            ///< Positive extent below baseline (clamped >= 0).
  float ink_top{0.0F};            ///< Signed Y-up top of ink relative to baseline.
  float ink_bottom{0.0F};         ///< Signed Y-up bottom of ink relative to baseline.
  float x_min{0.0F};              ///< Leftmost ink edge relative to glyph origin.
  float x_max{0.0F};              ///< Rightmost ink edge relative to glyph origin.
  float italic_correction{0.0F};  ///< OpenType MATH italics correction.
  float top_accent_x{0.0F};       ///< Horizontal attachment point for top accents.
};

struct MathGlyphVariant {
  std::uint32_t glyph_id{0U};
  float advance{0.0F};  ///< Total vertical (or horizontal) span of the variant.
};

struct MathGlyphPart {
  std::uint32_t glyph_id{0U};
  float start_connector{0.0F};
  float end_connector{0.0F};
  float full_advance{0.0F};
  bool is_extender{false};
};

struct MathGlyphAssembly {
  std::vector<MathGlyphPart> parts{};
  float italic_correction{0.0F};
};

/// Pure text & OpenType MATH measurement interface so Markdown and Math layout run independently of FreeType/Vulkan.
class TextMeasurer {
public:
  virtual ~TextMeasurer() = default;
  [[nodiscard]] virtual float advance(std::string_view utf8, float pt, FontStyle style) = 0;
  [[nodiscard]] virtual FontMetrics metrics(float pt, FontStyle style) = 0;

  // OpenType MATH queries with deterministic STIX-proportional defaults for pure unit tests.
  [[nodiscard]] virtual MathConstants math_constants(float pt) {
    return MathConstants::default_for_pt(pt);
  }
  [[nodiscard]] virtual std::uint32_t math_glyph_for_codepoint(char32_t cp, int /*script_level*/) {
    return static_cast<std::uint32_t>(cp);
  }
  [[nodiscard]] virtual MathGlyphMetrics math_glyph_metrics(std::uint32_t glyph_id, float pt) {
    const float adv = pt * 0.56F;
    return MathGlyphMetrics{
        .glyph_id = glyph_id,
        .advance = adv,
        .ascent = pt * 0.68F,
        .descent = pt * 0.18F,
        .ink_top = pt * 0.68F,
        .ink_bottom = -pt * 0.18F,
        .x_min = 0.0F,
        .x_max = adv,
        .italic_correction = 0.0F,
        .top_accent_x = adv * 0.5F,
    };
  }
  [[nodiscard]] virtual std::vector<MathGlyphVariant>
  math_glyph_variants(std::uint32_t glyph_id, float pt, bool /*vertical*/) {
    return {MathGlyphVariant{.glyph_id = glyph_id, .advance = pt * 0.94F}};
  }
  [[nodiscard]] virtual MathGlyphAssembly
  math_glyph_assembly(std::uint32_t /*glyph_id*/, float /*pt*/, bool /*vertical*/) {
    return {};
  }
};

}  // namespace orangutan::vkui
