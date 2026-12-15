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
inline constexpr float kTitlebarHeight = 42.0F;
inline constexpr float kRailWidth = 56.0F;
inline constexpr float kHeaderBarHeight = 48.0F;
inline constexpr float kSidebarWidth = 244.0F;
inline constexpr float kInspectorWidth = 296.0F;
inline constexpr float kComposerMinHeight = 44.0F;
inline constexpr float kShellGap = 8.0F;
inline constexpr float kSheetRadius = 12.0F;
inline constexpr float kWindowCornerRadius = 14.0F;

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
  // Paper-inspired calm light palette: cool alabaster chrome (`#ECEEF3`) framing luminous white sheets (`#FFFFFF`),
  // with quiet nested tonal panels (`#F3F5F9`) so structure reads cleanly through surface contrast alone.
  return Theme{
      .dark = false,
      .bg = hex(0xECEEF3),
      .rail = hex(0xECEEF3),
      .sidebar = hex(0xECEEF3),
      .inspector = hex(0xFFFFFF),
      .sidebar_hover = hex(0xE2E5EE),
      .surface = hex(0xFFFFFF),
      .raised = hex(0xFFFFFF),
      .panel = hex(0xF3F5FA),
      .hover = hex(0xE9ECF4),
      .input_bg = hex(0xF2F4F9),
      .tab_track = hex(0xECEFF6),
      .toggle_off = hex(0xCFD6E4),
      .overlay = hex(0x111521, 0.22F),
      .scrollbar = hex(0x7B8499, 0.28F),
      .scrollbar_hover = hex(0x495268, 0.50F),
      .bubble_agent = hex(0xF5F7FB),
      .bubble_user = hex(0xEFF2FA),
      .bubble_user_border = hex(0xDFE5F4),
      .bubble_quote = hex(0xEAEFF8),
      .bubble_user_text = hex(0x141822),
      .text = hex(0x141822),
      .subtext = hex(0x424B5F),
      .muted = hex(0x606A80),
      .link = hex(0x5260D6),
      .line = hex(0xE1E5EF),
      .line_soft = hex(0xECEFF6),
      .line_strong = hex(0xC7CDDC),
      .selected = hex(0xE6E9F8),
      .selected_text = hex(0x3F4BC4),
      .selection = hex(0x4F5BD5, 0.20F),
      .accent = hex(0x5664DC),
      .accent_hover = hex(0x4956CC),
      .accent_soft = hex(0xE9ECFD),
      .accent_line = hex(0xC6CDFA),
      .on_accent = hex(0xFFFFFF),
      .green = hex(0x0D9468),
      .green_soft = hex(0xE7F6F0),
      .blue = hex(0x2563EB),
      .blue_soft = hex(0xEBF4FF),
      .red = hex(0xE11D48),
      .red_soft = hex(0xFCEEF2),
      .amber = hex(0xD97706),
      .amber_soft = hex(0xFDF4E1),
      .code_bg = hex(0xF4F6FA),
      .code_header = hex(0xEFF1F7),
      .code_border = hex(0xE4E8F1),
      .syntax =
          SyntaxPalette{
              .plain = hex(0x1E2433),
              .keyword = hex(0x7C3AED),
              .type = hex(0x0284C7),
              .string = hex(0x0D8A5F),
              .number = hex(0xC2410C),
              .comment = hex(0x778096),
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
          hex(0x9BA3B4),  // 7: neutral slate
      }},
      .chart_hatch_stripe = hex(0xFFFFFF, 0.56F),
      .shadow = hex(0x141822, 0.06F),
      .shadow_strong = hex(0x141822, 0.13F),
      .top_highlight = hex(0xFFFFFF, 0.65F),
  };
}

[[nodiscard]] inline constexpr Theme dark_theme() noexcept {
  // Obsidian-slate dark palette: deep `#0B0D13` outer chrome framing `#131722` architectural sheets,
  // with `#1B2130` tonal panels and `#22293B` elevated surfaces so hierarchy reads clearly with zero grid lines.
  return Theme{
      .dark = true,
      .bg = hex(0x0B0D13),
      .rail = hex(0x0B0D13),
      .sidebar = hex(0x0B0D13),
      .inspector = hex(0x131722),
      .sidebar_hover = hex(0x171C29),
      .surface = hex(0x131722),
      .raised = hex(0x212738),
      .panel = hex(0x1B2130),
      .hover = hex(0x232A3D),
      .input_bg = hex(0x1B2130),
      .tab_track = hex(0x181D2B),
      .toggle_off = hex(0x333B52),
      .overlay = hex(0x04060A, 0.58F),
      .scrollbar = hex(0x828CA6, 0.28F),
      .scrollbar_hover = hex(0xB6BFD4, 0.50F),
      .bubble_agent = hex(0x1A202F),
      .bubble_user = hex(0x1D2337),
      .bubble_user_border = hex(0x2B3452),
      .bubble_quote = hex(0x22293C),
      .bubble_user_text = hex(0xEEF1F8),
      .text = hex(0xEEF1F8),
      .subtext = hex(0xB2BAD0),
      .muted = hex(0x7E88A2),
      .link = hex(0x8F9CFA),
      .line = hex(0x242B3E),
      .line_soft = hex(0x1C2232),
      .line_strong = hex(0x36405A),
      .selected = hex(0x1F2744),
      .selected_text = hex(0xC4CDFF),
      .selection = hex(0x7E89F6, 0.30F),
      .accent = hex(0x6B78EE),
      .accent_hover = hex(0x7B88F6),
      .accent_soft = hex(0x1F2745),
      .accent_line = hex(0x4B57A3),
      .on_accent = hex(0xFFFFFF),
      .green = hex(0x34D399),
      .green_soft = hex(0x162E28),
      .blue = hex(0x60A5FA),
      .blue_soft = hex(0x182840),
      .red = hex(0xFB7185),
      .red_soft = hex(0x361B25),
      .amber = hex(0xFBBF24),
      .amber_soft = hex(0x302617),
      .code_bg = hex(0x191F2E),
      .code_header = hex(0x1D2435),
      .code_border = hex(0x242C40),
      .syntax =
          SyntaxPalette{
              .plain = hex(0xE4E8F4),
              .keyword = hex(0xC09AF8),
              .type = hex(0x56CCF2),
              .string = hex(0x5ED9A6),
              .number = hex(0xF6AD55),
              .comment = hex(0x77819B),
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
          hex(0x6E778C),  // 7: muted slate
      }},
      .chart_hatch_stripe = hex(0x0B0D13, 0.48F),
      .shadow = hex(0x000000, 0.38F),
      .shadow_strong = hex(0x000000, 0.58F),
      .top_highlight = hex(0xFFFFFF, 0.06F),
  };
}

[[nodiscard]] inline constexpr Theme theme_for(ThemePreset preset) noexcept {
  return preset == ThemePreset::dark ? dark_theme() : light_theme();
}

}  // namespace orangutan::vkui
