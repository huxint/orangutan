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
/// Unified top header band: every pane header doubles as the borderless window's drag region (no separate titlebar).
inline constexpr float kHeaderBarHeight = 52.0F;
inline constexpr float kSidebarWidth = 264.0F;
inline constexpr float kInspectorWidth = 312.0F;
inline constexpr float kComposerMinHeight = 44.0F;
inline constexpr float kWindowCornerRadius = 12.0F;
/// Window controls (minimize / maximize / close) cluster reserved at the top-right of the header band.
inline constexpr float kWindowControlSize = 28.0F;
inline constexpr float kWindowControlGap = 6.0F;
inline constexpr float kWindowControlsInset = 14.0F;
inline constexpr float kWindowControlsWidth = kWindowControlSize * 3.0F + kWindowControlGap * 2.0F + kWindowControlsInset;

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

  // Core canvas & chrome surfaces
  Color bg{};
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

  // Ink primary actions (send, create, approve): graphite in light, porcelain in dark.
  Color primary{};
  Color primary_hover{};
  Color on_primary{};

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

/// Paper & ink light theme: warm-neutral paper surfaces, graphite ink, and a single calm cobalt accent.
[[nodiscard]] inline constexpr Theme light_theme() noexcept {
  return Theme{
      .dark = false,
      .bg = hex(0xFFFFFF),
      .sidebar = hex(0xF7F7F5),
      .inspector = hex(0xFBFBFA),
      .sidebar_hover = hex(0xEDEDEA),
      .surface = hex(0xFFFFFF),
      .raised = hex(0xFFFFFF),
      .panel = hex(0xF4F4F2),
      .hover = hex(0xF0F0ED),
      .input_bg = hex(0xFFFFFF),
      .tab_track = hex(0xEFEFEC),
      .toggle_off = hex(0xD5D5D0),
      .overlay = hex(0x10100F, 0.26F),
      .scrollbar = hex(0x7E7E78, 0.30F),
      .scrollbar_hover = hex(0x4E4E49, 0.52F),
      .bubble_agent = hex(0xF6F6F4),
      .bubble_user = hex(0xF3F3F0),
      .bubble_user_border = hex(0xF3F3F0),
      .bubble_quote = hex(0xEBEBE7),
      .bubble_user_text = hex(0x1B1B19),
      .text = hex(0x1B1B19),
      .subtext = hex(0x4B4B46),
      .muted = hex(0x6F6F69),
      .link = hex(0x2F55CF),
      .line = hex(0xE7E7E3),
      .line_soft = hex(0xEFEFEC),
      .line_strong = hex(0xD3D3CD),
      .selected = hex(0xEAEAE6),
      .selected_text = hex(0x1B1B19),
      .selection = hex(0x3B5CD9, 0.20F),
      .accent = hex(0x3B5CD9),
      .accent_hover = hex(0x3150C4),
      .accent_soft = hex(0xEEF1FC),
      .accent_line = hex(0xC6D0F5),
      .on_accent = hex(0xFFFFFF),
      .primary = hex(0x1B1B19),
      .primary_hover = hex(0x34342F),
      .on_primary = hex(0xFFFFFF),
      .green = hex(0x15805A),
      .green_soft = hex(0xEAF5EF),
      .blue = hex(0x2563EB),
      .blue_soft = hex(0xECF3FE),
      .red = hex(0xD3313F),
      .red_soft = hex(0xFCEFEF),
      .amber = hex(0xB86A00),
      .amber_soft = hex(0xFCF4E4),
      .code_bg = hex(0xF7F7F5),
      .code_header = hex(0xF1F1EE),
      .code_border = hex(0xEAEAE6),
      .syntax =
          SyntaxPalette{
              .plain = hex(0x22221F),
              .keyword = hex(0x8A3DC4),
              .type = hex(0x0A6E95),
              .string = hex(0x1D7A4C),
              .number = hex(0xB0510A),
              .comment = hex(0x85857E),
              .function = hex(0x3150C4),
              .operator_tok = hex(0x5A5A54),
              .preprocessor = hex(0xB02468),
          },
      .chart_colors = {{
          hex(0x3B6FD8),  // 0: cobalt
          hex(0xE0703C),  // 1: terracotta
          hex(0x2E9E77),  // 2: jade
          hex(0xD9A12E),  // 3: ochre
          hex(0xC9708F),  // 4: dusty rose
          hex(0x4E8A3E),  // 5: moss
          hex(0x6E63D9),  // 6: violet
          hex(0xA3A39C),  // 7: stone ("others")
      }},
      .chart_hatch_stripe = hex(0xFFFFFF, 0.56F),
      .shadow = hex(0x1B1B19, 0.06F),
      .shadow_strong = hex(0x1B1B19, 0.14F),
      .top_highlight = hex(0xFFFFFF, 0.72F),
  };
}

/// Graphite dark theme: neutral charcoal surfaces (no navy cast), porcelain ink, luminous cobalt accent.
[[nodiscard]] inline constexpr Theme dark_theme() noexcept {
  return Theme{
      .dark = true,
      .bg = hex(0x161617),
      .sidebar = hex(0x1B1B1D),
      .inspector = hex(0x19191B),
      .sidebar_hover = hex(0x252528),
      .surface = hex(0x1D1D1F),
      .raised = hex(0x242427),
      .panel = hex(0x1F1F22),
      .hover = hex(0x29292C),
      .input_bg = hex(0x1C1C1E),
      .tab_track = hex(0x131314),
      .toggle_off = hex(0x3A3A3F),
      .overlay = hex(0x000000, 0.56F),
      .scrollbar = hex(0x9C9CA3, 0.26F),
      .scrollbar_hover = hex(0xCBCBD1, 0.46F),
      .bubble_agent = hex(0x1E1E21),
      .bubble_user = hex(0x252528),
      .bubble_user_border = hex(0x252528),
      .bubble_quote = hex(0x2C2C30),
      .bubble_user_text = hex(0xECECEE),
      .text = hex(0xECECEE),
      .subtext = hex(0xB3B3B9),
      .muted = hex(0x8C8C94),
      .link = hex(0x93A8FF),
      .line = hex(0x2A2A2E),
      .line_soft = hex(0x222225),
      .line_strong = hex(0x3A3A3F),
      .selected = hex(0x2A2A2E),
      .selected_text = hex(0xECECEE),
      .selection = hex(0x7D93FF, 0.30F),
      .accent = hex(0x6B84F2),
      .accent_hover = hex(0x7C92F6),
      .accent_soft = hex(0x22273B),
      .accent_line = hex(0x3F4A7E),
      .on_accent = hex(0xFFFFFF),
      .primary = hex(0xECECEE),
      .primary_hover = hex(0xFFFFFF),
      .on_primary = hex(0x161617),
      .green = hex(0x3FCF8E),
      .green_soft = hex(0x16281F),
      .blue = hex(0x60A5FA),
      .blue_soft = hex(0x172435),
      .red = hex(0xFF6B76),
      .red_soft = hex(0x32191C),
      .amber = hex(0xF2B544),
      .amber_soft = hex(0x2D2413),
      .code_bg = hex(0x1C1C1F),
      .code_header = hex(0x212124),
      .code_border = hex(0x2A2A2E),
      .syntax =
          SyntaxPalette{
              .plain = hex(0xE3E3E6),
              .keyword = hex(0xC79BF5),
              .type = hex(0x5CC8EE),
              .string = hex(0x6AD3A1),
              .number = hex(0xF0A95A),
              .comment = hex(0x7C7C85),
              .function = hex(0x93A8FF),
              .operator_tok = hex(0xA0A0A8),
              .preprocessor = hex(0xF07BB4),
          },
      .chart_colors = {{
          hex(0x5D93F0),  // 0: luminous cobalt
          hex(0xEE8655),  // 1: luminous terracotta
          hex(0x4CC79A),  // 2: luminous jade
          hex(0xEDBB55),  // 3: luminous ochre
          hex(0xE08EAD),  // 4: luminous rose
          hex(0x72B85E),  // 5: luminous moss
          hex(0x8E86F5),  // 6: luminous violet
          hex(0x6E6E76),  // 7: graphite ("others")
      }},
      .chart_hatch_stripe = hex(0x161617, 0.48F),
      .shadow = hex(0x000000, 0.38F),
      .shadow_strong = hex(0x000000, 0.58F),
      .top_highlight = hex(0xFFFFFF, 0.06F),
  };
}

[[nodiscard]] inline constexpr Theme theme_for(ThemePreset preset) noexcept {
  return preset == ThemePreset::dark ? dark_theme() : light_theme();
}

/// Neutral keyboard-focus hairline: a darkened rule (never a tinted glow) so focus reads as ink, not brand color.
[[nodiscard]] constexpr Color focus_border_color(const Theme& th) noexcept {
  return lerp_color(th.line_strong, th.muted, th.dark ? 0.45F : 0.55F);
}

/// Soft neutral focus halo drawn just outside a focused field.
[[nodiscard]] constexpr Color focus_halo_color(const Theme& th) noexcept {
  return th.text.with_alpha(th.dark ? 0.10F : 0.055F);
}

}  // namespace orangutan::vkui
