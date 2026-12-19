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

// Shared desktop shell geometry, responsive breakpoints, 8pt spacing scale, concentric radii & typography tokens.
inline constexpr float kHeaderBarHeight = 46.0F;
inline constexpr float kSidebarWidth = 256.0F;
inline constexpr float kInspectorWidth = 304.0F;
inline constexpr float kComposerMinHeight = 84.0F;
inline constexpr float kShellGap = 6.0F;
inline constexpr float kSheetRadius = 10.0F;
inline constexpr float kWindowCornerRadius = 14.0F;
inline constexpr float kTopDragBandHeight = kShellGap + kHeaderBarHeight;

// Warm Oran signature brand colors (reserved strictly for brand mark & window icon).
inline constexpr Color kBrandOrange = hex(0xEA582A);
inline constexpr Color kBrandOrangeLight = hex(0xF3774B);

/// Responsive window-width tier driving adaptive multi-pane docking and slide-over drawers.
enum class WindowSizeClass : std::uint8_t {
  compact = 0,  // < 860px logical width
  medium,       // 860px..1159px logical width
  expanded,     // >= 1160px logical width
};

inline constexpr float kBreakpointMedium = 860.0F;
inline constexpr float kBreakpointExpanded = 1160.0F;
inline constexpr float kBreakpointHysteresis = 16.0F;

[[nodiscard]] constexpr WindowSizeClass classify_window_width(float logical_w) noexcept {
  if (logical_w < kBreakpointMedium) {
    return WindowSizeClass::compact;
  }
  if (logical_w < kBreakpointExpanded) {
    return WindowSizeClass::medium;
  }
  return WindowSizeClass::expanded;
}

/// Hysteresis-guarded tier classifier preventing rapid breakpoint oscillation during live edge drags.
[[nodiscard]] constexpr WindowSizeClass classify_window_width_hysteresis(float logical_w,
                                                                         WindowSizeClass current,
                                                                         float margin = kBreakpointHysteresis) noexcept {
  const float m = margin > 0.0F ? margin : 0.0F;
  switch (current) {
    case WindowSizeClass::compact:
      if (logical_w >= kBreakpointExpanded + m) {
        return WindowSizeClass::expanded;
      }
      if (logical_w >= kBreakpointMedium + m) {
        return WindowSizeClass::medium;
      }
      return WindowSizeClass::compact;
    case WindowSizeClass::medium:
      if (logical_w < kBreakpointMedium - m) {
        return WindowSizeClass::compact;
      }
      if (logical_w >= kBreakpointExpanded + m) {
        return WindowSizeClass::expanded;
      }
      return WindowSizeClass::medium;
    case WindowSizeClass::expanded:
      if (logical_w < kBreakpointMedium - m) {
        return WindowSizeClass::compact;
      }
      if (logical_w < kBreakpointExpanded - m) {
        return WindowSizeClass::medium;
      }
      return WindowSizeClass::expanded;
  }
  return classify_window_width(logical_w);
}

namespace space {
inline constexpr float xs = 4.0F;
inline constexpr float sm = 8.0F;
inline constexpr float md = 12.0F;
inline constexpr float lg = 16.0F;
inline constexpr float xl = 24.0F;
inline constexpr float xxl = 32.0F;
}  // namespace space

inline constexpr float kRadiusXs = 4.0F;
inline constexpr float kRadiusSm = 6.0F;
inline constexpr float kRadiusMd = 10.0F;
inline constexpr float kRadiusLg = 14.0F;
inline constexpr float kRadiusXl = 18.0F;
inline constexpr float kRadiusPill = 999.0F;

/// Optical concentric inner radius for nested rounded containers (R_inner = max(min_r, R_outer - inset)).
[[nodiscard]] constexpr float concentric_radius(float outer_radius, float inset, float min_radius = 2.0F) noexcept {
  const float r = outer_radius - inset;
  return r > min_radius ? r : min_radius;
}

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

  // Core architectural surfaces: outer chrome (`bg`/`rail`/`sidebar`) vs inset rounded sheets (`surface`)
  // and quiet nested tonal containers (`panel`, `raised`).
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
  Color bubble_user_border{};
  Color bubble_quote{};
  Color bubble_user_text{};

  // Ink hierarchy
  Color text{};
  Color subtext{};
  Color muted{};
  Color link{};

  // Semantic data rules (tables, chart axes) — avoided for chrome dividers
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
  SyntaxPalette syntax{};

  // 8-color multi-agent analytics palette & hatch overlay
  std::array<Color, 8> chart_colors{};
  Color chart_hatch_stripe{};

  // Whisper-soft elevation shadows & subtle specular token
  Color shadow{};
  Color shadow_strong{};
  Color top_highlight{};

  /// Quiet tonal container fill over any surface; `k` scales visual prominence cleanly without borders.
  [[nodiscard]] constexpr Color fill(float k = 1.0F) const noexcept {
    return text.with_alpha((dark ? 0.06F : 0.045F) * k);
  }

  /// Whisper-faint 1px edge reserved strictly for floating overlays (popovers, modals, window frame).
  [[nodiscard]] constexpr Color surface_edge(float k = 1.0F) const noexcept {
    return text.with_alpha((dark ? 0.065F : 0.055F) * k);
  }

  /// Subtle hairline for semantic data rules (Markdown booktabs tables, chart baselines).
  [[nodiscard]] constexpr Color hairline(float k = 1.0F) const noexcept {
    return line.with_alpha(0.55F * k);
  }
};

[[nodiscard]] inline constexpr Theme light_theme() noexcept {
  // Architectural monochrome light palette: crisp neutral outer chrome (`#F1F1F3`) framing pure white sheets
  // (`#FFFFFF`) and whisper-light recessed panels (`#F7F7F8`), letting typography and Forest Companions shine.
  return Theme{
      .dark = false,
      .bg = hex(0xF1F1F3),
      .rail = hex(0xF1F1F3),
      .sidebar = hex(0xF1F1F3),
      .inspector = hex(0xFFFFFF),
      .sidebar_hover = hex(0xE6E6EA),
      .surface = hex(0xFFFFFF),
      .raised = hex(0xFFFFFF),
      .panel = hex(0xF7F7F8),
      .hover = hex(0xEEEEF0),
      .input_bg = hex(0xF6F6F8),
      .tab_track = hex(0xEFEFF1),
      .toggle_off = hex(0xD4D4D8),
      .overlay = hex(0x09090B, 0.24F),
      .scrollbar = hex(0x71717A, 0.26F),
      .scrollbar_hover = hex(0x3F3F46, 0.48F),
      .bubble_agent = hex(0xF7F7F8),
      .bubble_user = hex(0xF2F2F4),
      .bubble_user_border = hex(0xE4E4E7),
      .bubble_quote = hex(0xECECEF),
      .bubble_user_text = hex(0x111113),
      .text = hex(0x111113),
      .subtext = hex(0x45454C),
      .muted = hex(0x6C6C75),
      .link = hex(0x2563EB),
      .line = hex(0xE4E4E7),
      .line_soft = hex(0xECECEF),
      .line_strong = hex(0xCECED4),
      .selected = hex(0xEAEAEF),
      .selected_text = hex(0x111113),
      .selection = hex(0x2563EB, 0.16F),
      .accent = hex(0x18181B),
      .accent_hover = hex(0x27272A),
      .accent_soft = hex(0xEEEEF0),
      .accent_line = hex(0xD4D4D8),
      .on_accent = hex(0xFFFFFF),
      .green = hex(0x0D9468),
      .green_soft = hex(0xE8F6F0),
      .blue = hex(0x2563EB),
      .blue_soft = hex(0xEBF3FF),
      .red = hex(0xDC2626),
      .red_soft = hex(0xFDEEEE),
      .amber = hex(0xD97706),
      .amber_soft = hex(0xFEF4E2),
      .code_bg = hex(0xF7F7F8),
      .code_header = hex(0xF1F1F3),
      .code_border = hex(0xE5E5E8),
      .syntax =
          SyntaxPalette{
              .plain = hex(0x1C1C20),
              .keyword = hex(0x7C3AED),
              .type = hex(0x0284C7),
              .string = hex(0x0D8A5F),
              .number = hex(0xC2410C),
              .comment = hex(0x767680),
              .function = hex(0x2563EB),
              .operator_tok = hex(0x52525B),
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
          hex(0x9A9AA4),  // 7: neutral zinc
      }},
      .chart_hatch_stripe = hex(0xFFFFFF, 0.56F),
      .shadow = hex(0x09090B, 0.055F),
      .shadow_strong = hex(0x09090B, 0.12F),
      .top_highlight = hex(0xFFFFFF, 0.70F),
  };
}

[[nodiscard]] inline constexpr Theme dark_theme() noexcept {
  // Neutral obsidian dark palette: deep `#0B0B0D` outer chrome framing `#121215` architectural sheets,
  // with `#1A1A1E` recessed panels and `#232329` elevated surfaces — zero blue/navy cast.
  return Theme{
      .dark = true,
      .bg = hex(0x0B0B0D),
      .rail = hex(0x0B0B0D),
      .sidebar = hex(0x0B0B0D),
      .inspector = hex(0x121215),
      .sidebar_hover = hex(0x16161A),
      .surface = hex(0x121215),
      .raised = hex(0x232329),
      .panel = hex(0x1A1A1E),
      .hover = hex(0x222227),
      .input_bg = hex(0x19191D),
      .tab_track = hex(0x17171B),
      .toggle_off = hex(0x34343B),
      .overlay = hex(0x000000, 0.60F),
      .scrollbar = hex(0x8E8E98, 0.28F),
      .scrollbar_hover = hex(0xB8B8C2, 0.50F),
      .bubble_agent = hex(0x1A1A1E),
      .bubble_user = hex(0x202025),
      .bubble_user_border = hex(0x2E2E35),
      .bubble_quote = hex(0x24242A),
      .bubble_user_text = hex(0xF3F3F5),
      .text = hex(0xF3F3F5),
      .subtext = hex(0xADADB6),
      .muted = hex(0x84848E),
      .link = hex(0x60A5FA),
      .line = hex(0x26262C),
      .line_soft = hex(0x1E1E24),
      .line_strong = hex(0x3A3A43),
      .selected = hex(0x232329),
      .selected_text = hex(0xF4F4F6),
      .selection = hex(0x60A5FA, 0.26F),
      .accent = hex(0xF4F4F6),
      .accent_hover = hex(0xE2E2E6),
      .accent_soft = hex(0x24242A),
      .accent_line = hex(0x3E3E48),
      .on_accent = hex(0x111113),
      .green = hex(0x34D399),
      .green_soft = hex(0x152A23),
      .blue = hex(0x60A5FA),
      .blue_soft = hex(0x17253B),
      .red = hex(0xF87171),
      .red_soft = hex(0x33191D),
      .amber = hex(0xFBBF24),
      .amber_soft = hex(0x2E2414),
      .code_bg = hex(0x18181C),
      .code_header = hex(0x1C1C21),
      .code_border = hex(0x25252B),
      .syntax =
          SyntaxPalette{
              .plain = hex(0xE8E8EE),
              .keyword = hex(0xC09AF8),
              .type = hex(0x56CCF2),
              .string = hex(0x5ED9A6),
              .number = hex(0xF6AD55),
              .comment = hex(0x7A7A86),
              .function = hex(0x7AB2FF),
              .operator_tok = hex(0x9E9EA8),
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
          hex(0x767682),  // 7: muted zinc
      }},
      .chart_hatch_stripe = hex(0x0B0B0D, 0.48F),
      .shadow = hex(0x000000, 0.40F),
      .shadow_strong = hex(0x000000, 0.62F),
      .top_highlight = hex(0xFFFFFF, 0.06F),
  };
}

[[nodiscard]] inline constexpr Theme theme_for(ThemePreset preset) noexcept {
  return preset == ThemePreset::dark ? dark_theme() : light_theme();
}

}  // namespace orangutan::vkui
