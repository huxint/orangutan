#pragma once

#include <array>
#include <cstdint>

namespace orangutan::vkui {

struct Color {
  float r{0.0F};
  float g{0.0F};
  float b{0.0F};
  float a{1.0F};

  [[nodiscard]] constexpr Color with_alpha(float alpha) const noexcept {
    return Color{r, g, b, alpha};
  }
};

[[nodiscard]] constexpr Color hex(std::uint32_t rgb, float alpha = 1.0F) noexcept {
  return Color{
      static_cast<float>((rgb >> 16U) & 0xFFU) / 255.0F,
      static_cast<float>((rgb >> 8U) & 0xFFU) / 255.0F,
      static_cast<float>(rgb & 0xFFU) / 255.0F,
      alpha,
  };
}

[[nodiscard]] constexpr Color lerp_color(Color a, Color b, float t) noexcept {
  const float u = t < 0.0F ? 0.0F : (t > 1.0F ? 1.0F : t);
  return Color{
      a.r + (b.r - a.r) * u,
      a.g + (b.g - a.g) * u,
      a.b + (b.b - a.b) * u,
      a.a + (b.a - a.a) * u,
  };
}

// Shared Cumora-inspired desktop layout geometry, spacing, radii & typography scale.
inline constexpr float kRailWidth = 56.0F;
inline constexpr float kSidebarWidth = 244.0F;
inline constexpr float kInspectorWidth = 296.0F;
inline constexpr float kTopBarHeight = 52.0F;
inline constexpr float kComposerMinHeight = 52.0F;

namespace space {
inline constexpr float xs = 4.0F;
inline constexpr float sm = 8.0F;
inline constexpr float md = 12.0F;
inline constexpr float lg = 16.0F;
inline constexpr float xl = 24.0F;
}  // namespace space

inline constexpr float kRadiusXs = 4.0F;
inline constexpr float kRadiusSm = 6.0F;
inline constexpr float kRadiusMd = 10.0F;
inline constexpr float kRadiusLg = 14.0F;
inline constexpr float kRadiusXl = 18.0F;
inline constexpr float kRadiusPill = 999.0F;

namespace type {
inline constexpr float meta = 11.0F;     // timestamps, badges, keycaps, captions
inline constexpr float label = 12.0F;    // list rows, chips, section labels
inline constexpr float ui = 13.0F;       // default chrome text
inline constexpr float body = 14.0F;     // markdown body, settings labels
inline constexpr float title = 16.0F;    // pane titles, markdown H3
inline constexpr float heading = 20.0F;  // markdown H1/H2, sheet titles
inline constexpr float display = 24.0F;  // empty states
inline constexpr float code = 12.5F;     // monospace code & numeric tables
}  // namespace type

enum class ThemePreset : std::uint8_t {
  light = 0,
  dark,
};

struct SyntaxPalette {
  Color plain{};
  Color keyword{};
  Color type{};
  Color string{};
  Color number{};
  Color comment{};
  Color function{};
  Color operator_tok{};
  Color preprocessor{};
};

struct Theme {
  bool dark{false};

  // Core canvas & chrome surfaces
  Color bg{};
  Color rail{};
  Color sidebar{};
  Color inspector{};
  Color sidebar_hover{};
  Color surface{};
  Color raised{};
  Color panel{};
  Color hover{};
  Color input_bg{};
  Color tab_track{};
  Color toggle_off{};
  Color overlay{};
  Color scrollbar{};
  Color scrollbar_hover{};

  // Conversation bubbles
  Color bubble_agent{};
  Color bubble_user{};
  Color bubble_quote{};
  Color bubble_user_text{};

  // Ink hierarchy
  Color text{};
  Color subtext{};
  Color muted{};
  Color link{};

  // Hairline borders
  Color line{};
  Color line_soft{};
  Color line_strong{};

  // Selection & refined indigo accent
  Color selected{};
  Color selected_text{};
  Color selection{};

  Color accent{};
  Color accent_hover{};
  Color accent_soft{};
  Color accent_line{};
  Color on_accent{};

  // Semantic accents (emerald, sky, rose, amber)
  Color green{};
  Color green_soft{};
  Color blue{};
  Color blue_soft{};
  Color red{};
  Color red_soft{};
  Color amber{};
  Color amber_soft{};

  // Code blocks & syntax tokens
  Color code_bg{};
  Color code_header{};
  Color code_border{};
  Color inline_code_bg{};
  SyntaxPalette syntax{};

  // 8-color multi-agent analytics palette & hatch overlay
  std::array<Color, 8> chart_colors{};
  Color chart_hatch_stripe{};

  // Whisper-soft elevation shadows
  Color shadow{};
  Color shadow_strong{};
};

[[nodiscard]] inline constexpr Theme light_theme() noexcept {
  return Theme{
      .dark = false,
      .bg = hex(0xFFFFFF),
      .rail = hex(0xF8F9FB),
      .sidebar = hex(0xF8F9FB),
      .inspector = hex(0xF8F9FB),
      .sidebar_hover = hex(0xEFF1F6),
      .surface = hex(0xFFFFFF),
      .raised = hex(0xFFFFFF),
      .panel = hex(0xF5F6FA),
      .hover = hex(0xF0F2F7),
      .input_bg = hex(0xFFFFFF),
      .tab_track = hex(0xEFF1F6),
      .toggle_off = hex(0xD5DAE6),
      .overlay = hex(0x161922, 0.24F),
      .scrollbar = hex(0x838B9E, 0.34F),
      .scrollbar_hover = hex(0x4B5264, 0.52F),
      .bubble_agent = hex(0xF2F4F8),
      .bubble_user = hex(0x5C6AE2),
      .bubble_quote = hex(0xE6E9F2),
      .bubble_user_text = hex(0xFFFFFF),
      .text = hex(0x161922),
      .subtext = hex(0x4B5264),
      .muted = hex(0x838B9E),
      .link = hex(0x5A67D8),
      .line = hex(0xE6E8F0),
      .line_soft = hex(0xEEF0F6),
      .line_strong = hex(0xCBD0DE),
      .selected = hex(0xEEF0FD),
      .selected_text = hex(0x434EC4),
      .selection = hex(0x4F5BD5, 0.22F),
      .accent = hex(0x5A67D8),
      .accent_hover = hex(0x4D59C8),
      .accent_soft = hex(0xEEF0FD),
      .accent_line = hex(0xCBD1FA),
      .on_accent = hex(0xFFFFFF),
      .green = hex(0x0D9468),
      .green_soft = hex(0xE8F8F1),
      .blue = hex(0x2563EB),
      .blue_soft = hex(0xEBF4FF),
      .red = hex(0xE11D48),
      .red_soft = hex(0xFFF0F3),
      .amber = hex(0xD97706),
      .amber_soft = hex(0xFEF7E6),
      .code_bg = hex(0xF7F8FC),
      .code_header = hex(0xF0F2F8),
      .code_border = hex(0xE6E8F0),
      .inline_code_bg = hex(0xEFF1F7),
      .syntax =
          SyntaxPalette{
              .plain = hex(0x1E2433),
              .keyword = hex(0x7C3AED),
              .type = hex(0x0284C7),
              .string = hex(0x0D8A5F),
              .number = hex(0xC2410C),
              .comment = hex(0x838B9E),
              .function = hex(0x4353C8),
              .operator_tok = hex(0x5B6478),
              .preprocessor = hex(0xBE185D),
          },
      .chart_colors = {{
          hex(0x3B7DDD),  // 0: royal blue
          hex(0xE2703A),  // 1: terracotta orange
          hex(0x39AB82),  // 2: fresh emerald
          hex(0xE5A93B),  // 3: golden ochre
          hex(0xD87A9E),  // 4: dusty rose
          hex(0x3D8F40),  // 5: forest green
          hex(0x6C66E8),  // 6: indigo violet
          hex(0x9BA3B4),  // 7: neutral slate ("others")
      }},
      .chart_hatch_stripe = hex(0xFFFFFF, 0.56F),
      .shadow = hex(0x161922, 0.07F),
      .shadow_strong = hex(0x161922, 0.13F),
  };
}

[[nodiscard]] inline constexpr Theme dark_theme() noexcept {
  return Theme{
      .dark = true,
      .bg = hex(0x0F1117),
      .rail = hex(0x141720),
      .sidebar = hex(0x141720),
      .inspector = hex(0x141720),
      .sidebar_hover = hex(0x1C212F),
      .surface = hex(0x1A1E29),
      .raised = hex(0x252B3C),
      .panel = hex(0x181C27),
      .hover = hex(0x282E40),
      .input_bg = hex(0x161A24),
      .tab_track = hex(0x131722),
      .toggle_off = hex(0x343B52),
      .overlay = hex(0x000000, 0.54F),
      .scrollbar = hex(0x747E96, 0.34F),
      .scrollbar_hover = hex(0xB0B8CC, 0.50F),
      .bubble_agent = hex(0x232838),
      .bubble_user = hex(0x5C6AE2),
      .bubble_quote = hex(0x2B3145),
      .bubble_user_text = hex(0xFFFFFF),
      .text = hex(0xEEF1F8),
      .subtext = hex(0xB0B8CC),
      .muted = hex(0x747E96),
      .link = hex(0x8D99FA),
      .line = hex(0x2B3144),
      .line_soft = hex(0x212636),
      .line_strong = hex(0x3D465F),
      .selected = hex(0x222947),
      .selected_text = hex(0xBAC4FF),
      .selection = hex(0x7E89F6, 0.32F),
      .accent = hex(0x6370E8),
      .accent_hover = hex(0x7480F2),
      .accent_soft = hex(0x212744),
      .accent_line = hex(0x475299),
      .on_accent = hex(0xFFFFFF),
      .green = hex(0x34D399),
      .green_soft = hex(0x163029),
      .blue = hex(0x60A5FA),
      .blue_soft = hex(0x182942),
      .red = hex(0xFB7185),
      .red_soft = hex(0x381B25),
      .amber = hex(0xFBBF24),
      .amber_soft = hex(0x332917),
      .code_bg = hex(0x141822),
      .code_header = hex(0x1B202E),
      .code_border = hex(0x2B3144),
      .inline_code_bg = hex(0x23293A),
      .syntax =
          SyntaxPalette{
              .plain = hex(0xE4E8F4),
              .keyword = hex(0xC09AF8),
              .type = hex(0x56CCF2),
              .string = hex(0x5ED9A6),
              .number = hex(0xF6AD55),
              .comment = hex(0x6E7891),
              .function = hex(0x8B9BFF),
              .operator_tok = hex(0x9BA5BD),
              .preprocessor = hex(0xF472B6),
          },
      .chart_colors = {{
          hex(0x5A99F2),  // 0: luminous blue
          hex(0xF08754),  // 1: luminous coral-orange
          hex(0x4CC99B),  // 2: luminous mint-emerald
          hex(0xF2BD57),  // 3: luminous ochre
          hex(0xE68FB2),  // 4: luminous rose
          hex(0x5BB85E),  // 5: luminous leaf green
          hex(0x8C87F8),  // 6: luminous indigo
          hex(0x6E778C),  // 7: muted slate ("others")
      }},
      .chart_hatch_stripe = hex(0x0F1117, 0.48F),
      .shadow = hex(0x000000, 0.36F),
      .shadow_strong = hex(0x000000, 0.54F),
  };
}

[[nodiscard]] inline constexpr Theme theme_for(ThemePreset preset) noexcept {
  return preset == ThemePreset::dark ? dark_theme() : light_theme();
}

enum class CompanionId : std::uint8_t {
  oran = 0,
  scout,
  moss,
  fern,
  pebble,
  pip,
};

enum class CompanionMood : std::uint8_t {
  idle = 0,
  thinking,
  working,
  guarding,
  celebrating,
};

}  // namespace orangutan::vkui
