#include "view_settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kSettingsBodyScrollId = widget_id("settings.body.scroll");
constexpr std::uint64_t kSettingsSidebarScrollId = widget_id("settings.sidebar.scroll");
constexpr std::uint64_t kSettingsPageEnterId = widget_id("settings.page.enter");
constexpr std::uint64_t kModelSelectId = widget_id("settings.models.select");
constexpr std::uint64_t kCtxSliderId = widget_id("settings.models.ctx_slider");

constexpr std::array<std::uint64_t, 8> kContextStops{
    16384U,
    32768U,
    65536U,
    131072U,
    200000U,
    512000U,
    1'000'000U,
    2'000'000U,
};

constexpr std::string_view kChatPreviewMarkdown =
    "### Streaming Typography, Math & Table Preview\n\n"
    "Inter 4.1 搭配 JetBrains Mono、STIX Two Math 与等宽数字 `tnum`：复杂度 $\\mathcal{O}(N \\log N)$，缓存命中 **99.7%**。\n\n"
    "$$\\hat{y} = \\sum_{i=1}^{n} w_i x_i + \\frac{1}{\\sqrt{2\\pi}\\,\\sigma} \\int_{-\\infty}^{x} e^{-t^2/2}\\,dt \\tag{1}$$\n\n"
    "| Target | P50 (ms) | P95 (ms) |\n"
    "| --- | ---: | ---: |\n"
    "| Vulkan UI | 1.18 | 1.84 |\n"
    "| HarfBuzz | 0.24 | 0.41 |\n\n"
    "```cpp\n"
    "auto budget = prefs.context_budget; // 200K..2M\n"
    "ctx.request_frame(FrameDemand::active);\n"
    "```";

[[nodiscard]] std::string trim_copy(std::string_view sv) {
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

[[nodiscard]] std::string_view group_label(SettingsGroup g) noexcept {
  switch (g) {
    case SettingsGroup::personal:
      return "PERSONAL";
    case SettingsGroup::agent:
      return "AGENT";
    case SettingsGroup::system:
      return "SYSTEM";
  }
  return "PERSONAL";
}

[[nodiscard]] int effort_to_index(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return 0;
    case ReasoningEffort::medium:
      return 1;
    case ReasoningEffort::high:
      return 2;
    case ReasoningEffort::xhigh:
      return 3;
  }
  return 2;
}

[[nodiscard]] ReasoningEffort index_to_effort(int idx) noexcept {
  switch (idx) {
    case 0:
      return ReasoningEffort::low;
    case 1:
      return ReasoningEffort::medium;
    case 3:
      return ReasoningEffort::xhigh;
    default:
      return ReasoningEffort::high;
  }
}

[[nodiscard]] int policy_to_index(std::string_view policy) noexcept {
  if (policy == "allow") {
    return 1;
  }
  if (policy == "deny") {
    return 2;
  }
  return 0;
}

[[nodiscard]] std::string index_to_policy(int idx) {
  switch (idx) {
    case 1:
      return "allow";
    case 2:
      return "deny";
    default:
      return "ask";
  }
}

[[nodiscard]] int zoom_to_index(float zoom) noexcept {
  const float snapped = snap_ui_zoom(zoom);
  for (std::size_t i = 0U; i < kZoomStops.size(); ++i) {
    if (std::abs(snapped - kZoomStops[i]) < 0.01F) {
      return static_cast<int>(i);
    }
  }
  return 1;
}

[[nodiscard]] std::string format_context_tokens(std::uint64_t tokens) {
  if (tokens >= 1'000'000U) {
    if (tokens % 1'000'000U == 0U) {
      return std::format("{}M tokens", tokens / 1'000'000U);
    }
    return std::format("{:.1f}M tokens", static_cast<double>(tokens) / 1'000'000.0);
  }
  return std::format("{}K tokens", std::max<std::uint64_t>(1U, (tokens + 500U) / 1000U));
}

[[nodiscard]] std::string format_bytes(std::uint64_t bytes) {
  if (bytes < 1024U) {
    return std::format("{} B", bytes);
  }
  const double kb = static_cast<double>(bytes) / 1024.0;
  if (kb < 1024.0) {
    return kb >= 100.0 ? std::format("{:.0f} KB", kb) : std::format("{:.1f} KB", kb);
  }
  return std::format("{:.2f} MB", kb / 1024.0);
}

[[nodiscard]] std::string file_uri(std::string_view path) {
  if (path.empty()) {
    return {};
  }
  if (path.starts_with("file://")) {
    return std::string{path};
  }
  return std::format("file://{}", path);
}

[[nodiscard]] float row_highlight_alpha(const SettingsSheetState& state, std::string_view setting_id) noexcept {
  if (state.highlight_timer <= 0.0F || state.highlight_setting_id != setting_id) {
    return 0.0F;
  }
  return std::clamp(state.highlight_timer / 1.4F, 0.0F, 1.0F);
}

void draw_section_label(UiCtx& ctx, float x, float& y, std::string_view label) {
  ctx.atlas.draw_text(ctx.dl, x, y, label, type::meta, ctx.theme.muted, FontStyle::semibold);
  y += 22.0F;
}

/// Miniature desktop preview tile supporting System (split light/dark), Light, and Dark modes.
void draw_theme_mode_tile(UiCtx& ctx,
                          Rect tile,
                          ThemeMode mode,
                          bool selected,
                          std::string_view label,
                          std::function<void()> on_click) {
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(tile);
  const std::uint64_t tile_id = widget_id("settings.theme_tile", static_cast<std::uint64_t>(mode));
  const float hov_t = ctx.smooth(widget_id("hov", tile_id), hovered ? 1.0F : 0.0F, 20.0F);
  const float sel_t = ctx.smooth(widget_id("sel", tile_id), selected ? 1.0F : 0.0F, 22.0F);

  constexpr float kOuterR = 10.0F;
  constexpr float kInset = 5.0F;
  constexpr float kInnerR = concentric_radius(kOuterR, kInset);

  if (sel_t > 0.01F) {
    ctx.dl.rect(tile.expanded(2.0F, 2.0F), kOuterR + 2.0F, th.accent.with_alpha((th.dark ? 0.24F : 0.14F) * sel_t));
  }
  const Color tile_bg = lerp_color(lerp_color(th.surface, th.hover, hov_t * 0.55F), th.surface, sel_t);
  const Color tile_border = lerp_color(lerp_color(th.line, th.line_strong, hov_t), th.accent, sel_t);
  ctx.dl.rect(tile, kOuterR, tile_bg, tile_border, 1.0F + 0.75F * sel_t);

  const Rect win{tile.x + kInset, tile.y + kInset, tile.w - kInset * 2.0F, tile.h - 30.0F};
  const Theme lt = light_theme();
  const Theme dt = dark_theme();

  auto draw_mini_desktop = [&ctx, &win](const Theme& pt) {
    const float r = kInnerR;
    ctx.dl.rect(win, r, pt.bg);
    const float rail_w = std::clamp(std::round(win.w * 0.085F), 8.0F, 11.0F);
    const float sb_w = std::clamp(std::round(win.w * 0.24F), 20.0F, 30.0F);
    // Match outer rounded corners on the left rail so zero square corners bleed past the inner radius.
    ctx.dl.rect_radii(Rect{win.x, win.y, rail_w, win.h}, r, 0.0F, 0.0F, r, pt.rail);
    ctx.dl.vdivider(win.x + rail_w, win.y, win.h, pt.line, 1.0F);
    const float dot_w = std::max(3.0F, rail_w - 5.0F);
    const float dot_x = win.x + (rail_w - dot_w) * 0.5F;
    ctx.dl.rect(Rect{dot_x, win.y + 4.5F, dot_w, dot_w}, 1.5F, pt.accent);
    ctx.dl.rect(Rect{dot_x + 0.5F, win.y + 13.0F, std::max(2.5F, dot_w - 1.0F), 2.8F}, 1.0F, pt.accent.with_alpha(0.75F));
    ctx.dl.rect(Rect{dot_x + 0.5F, win.y + 19.0F, std::max(2.5F, dot_w - 1.0F), 2.8F}, 1.0F, pt.muted.with_alpha(0.55F));

    const float sb_x = win.x + rail_w + 1.0F;
    ctx.dl.rect(Rect{sb_x, win.y, sb_w, win.h}, 0.0F, pt.sidebar);
    ctx.dl.vdivider(sb_x + sb_w, win.y, win.h, pt.line, 1.0F);
    ctx.dl.rect(Rect{sb_x + 3.0F, win.y + 6.0F, std::max(6.0F, sb_w - 6.0F), 8.0F}, 2.5F, pt.selected);
    ctx.dl.rect(Rect{sb_x + 5.0F, win.y + 9.0F, std::max(5.0F, sb_w * 0.48F), 2.0F}, 1.0F, pt.accent);
    ctx.dl.rect(Rect{sb_x + 4.5F, win.y + 19.0F, std::max(6.0F, sb_w * 0.58F), 2.0F}, 1.0F, pt.line_strong);
    ctx.dl.rect(Rect{sb_x + 4.5F, win.y + 25.0F, std::max(5.0F, sb_w * 0.44F), 2.0F}, 1.0F, pt.line_strong);

    const float cx = sb_x + sb_w + 1.0F;
    const float cw = std::max(8.0F, win.x + win.w - cx);
    ctx.dl.divider(cx, win.y + 9.0F, cw - 1.0F, pt.line_soft, 1.0F);
    ctx.dl.rect(Rect{cx + 4.0F, win.y + 13.0F, std::max(6.0F, std::min(38.0F, cw - 12.0F)), 8.0F}, 3.5F, pt.bubble_agent);
    const float uw = std::max(6.0F, std::min(30.0F, cw - 12.0F));
    ctx.dl.rect(Rect{cx + cw - uw - 4.0F, win.y + 24.0F, uw, 8.0F}, 3.5F, pt.bubble_user, pt.bubble_user_border, 1.0F);
    ctx.dl.rect(Rect{cx + 4.0F, win.y + win.h - 9.5F, std::max(8.0F, cw - 8.0F), 5.5F}, 2.5F, pt.panel, pt.line, 1.0F);
  };

  if (mode == ThemeMode::system) {
    const float mid_x = win.x + std::round(win.w * 0.5F);
    ctx.push_clip(Rect{win.x, win.y, std::max(0.0F, mid_x - win.x), win.h});
    draw_mini_desktop(lt);
    ctx.pop_clip();
    ctx.push_clip(Rect{mid_x, win.y, std::max(0.0F, win.x + win.w - mid_x), win.h});
    draw_mini_desktop(dt);
    ctx.pop_clip();
    ctx.dl.vdivider(mid_x, win.y + 1.0F, win.h - 2.0F, th.line_strong, 1.0F);
    ctx.dl.rect(win, kInnerR, Color{0.0F, 0.0F, 0.0F, 0.0F}, th.line, 1.0F);
  } else {
    const Theme& pt = (mode == ThemeMode::dark) ? dt : lt;
    draw_mini_desktop(pt);
    ctx.dl.rect(win, kInnerR, Color{0.0F, 0.0F, 0.0F, 0.0F}, pt.line, 1.0F);
  }

  const Rect foot{tile.x + 8.0F, win.y + win.h + 2.0F, tile.w - 16.0F, tile.y + tile.h - (win.y + win.h + 2.0F)};
  const IconKind ik =
      (mode == ThemeMode::dark) ? IconKind::moon : ((mode == ThemeMode::light) ? IconKind::sun : IconKind::sliders);
  ctx.dl.icon(ik, foot.x + 6.0F, foot.center_y(), 11.5F, lerp_color(th.muted, th.accent, sel_t));
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 foot.x + 16.0F,
                                 foot.y,
                                 foot.h,
                                 label,
                                 type::label,
                                 selected ? th.text : th.subtext,
                                 selected ? FontStyle::semibold : FontStyle::medium);

  const float check_cx = foot.x + foot.w - 6.5F;
  const float check_cy = foot.center_y();
  if (selected) {
    ctx.dl.circle(check_cx, check_cy, 6.0F, th.accent);
    ctx.dl.icon(IconKind::check, check_cx, check_cy, 8.0F, th.on_accent);
  } else {
    ctx.dl.circle(check_cx, check_cy, 5.5F, th.bg, lerp_color(th.line, th.line_strong, hov_t), 1.2F);
  }

  ctx.add_hit(tile, std::move(on_click), CursorKind::pointer);
}

void render_search_results(UiCtx& ctx,
                           SettingsSheetState& state,
                           std::string_view query,
                           float x,
                           float& y,
                           float w) {
  const Theme& th = ctx.theme;
  const auto matches = search_settings(query);
  if (matches.empty()) {
    draw_empty_state(ctx,
                     Rect{x, y + 16.0F, w, 140.0F},
                     IconKind::search,
                     std::format("No settings matching \"{}\"", query),
                     "Try searching for theme, zoom, model, memory, or shortcuts");
    y += 164.0F;
    return;
  }

  constexpr float kRowH = 58.0F;
  for (std::size_t idx : matches) {
    const SettingSpec& spec = kSettingSpecs[idx];
    const SettingsPageSpec& pspec = settings_page_spec(spec.page);
    const Rect row{x - 8.0F, y, w + 16.0F, kRowH};
    const bool hov = ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("settings.search.row", idx), hov ? 1.0F : 0.0F, 22.0F);
    if (hov_t > 0.005F) {
      ctx.dl.rect(row, 8.0F, th.hover.with_alpha(0.75F * hov_t));
    }

    const Rect icon_box{x, y + (kRowH - 28.0F) * 0.5F, 28.0F, 28.0F};
    ctx.dl.rect(icon_box, 7.0F, th.panel, th.line_soft, 1.0F);
    ctx.dl.icon(pspec.icon, icon_box.center_x(), icon_box.center_y(), 13.5F, lerp_color(th.subtext, th.accent, hov_t));

    const float badge_w = ctx.atlas.measure_text(pspec.title, type::meta, FontStyle::medium) + 14.0F;
    draw_badge(ctx,
               x + w - badge_w,
               y + (kRowH - 20.0F) * 0.5F,
               pspec.title,
               th.panel,
               th.subtext,
               type::meta,
               th.line_soft);

    const float tx = x + 38.0F;
    const float text_w = std::max(60.0F, w - 38.0F - badge_w - 14.0F);
    ctx.atlas.draw_text_ellipsis(ctx.dl, tx, y + 10.0F, text_w, spec.title, type::ui, th.text, FontStyle::semibold);
    ctx.atlas.draw_text_ellipsis(ctx.dl, tx, y + 31.0F, text_w, spec.description, type::label, th.muted);

    ctx.add_hit(
        row,
        [&state, page = spec.page, sid = std::string{spec.id}]() {
          state.search_editor.clear();
          state.active_page = page;
          state.highlight_setting_id = sid;
          state.highlight_timer = 1.4F;
          state.body_scroll.scroll_to(0.0F, true);
        },
        CursorKind::pointer);

    y += kRowH;
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }
}

void render_page_appearance(UiCtx& ctx,
                            const SettingsSheetState& state,
                            const SettingsSheetCallbacks& cbs,
                            float x,
                            float& y,
                            float w) {
  const Theme& th = ctx.theme;
  const DesktopPreferences& prefs = cbs.prefs;

  // Theme mode tiles (System | Light | Dark)
  const float theme_hl = row_highlight_alpha(state, "theme");
  if (theme_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 134.0F},
                8.0F,
                th.accent_soft.with_alpha(theme_hl * 0.85F),
                th.accent_line.with_alpha(theme_hl * 0.7F),
                1.0F);
  }
  ctx.atlas.draw_text(ctx.dl, x, y + 2.0F, "Theme", type::ui, th.text, FontStyle::medium);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               x,
                               y + 22.0F,
                               w,
                               "Follow your OS appearance or pin Light / Dark mode",
                               type::label,
                               th.muted);
  y += 44.0F;

  const float gap = w >= 420.0F ? 12.0F : 8.0F;
  constexpr float kTileH = 90.0F;
  const float tile_w = std::floor(std::min(168.0F, std::max(72.0F, (w - gap * 2.0F) / 3.0F)));
  draw_theme_mode_tile(ctx,
                       Rect{x, y, tile_w, kTileH},
                       ThemeMode::system,
                       prefs.theme == ThemeMode::system,
                       "System",
                       [cb = cbs.on_set_theme_mode, toast = ctx.on_show_toast]() {
                         if (cb) {
                           cb(ThemeMode::system);
                         }
                         if (toast) {
                           toast("Theme: System");
                         }
                       });
  draw_theme_mode_tile(ctx,
                       Rect{x + tile_w + gap, y, tile_w, kTileH},
                       ThemeMode::light,
                       prefs.theme == ThemeMode::light,
                       "Light",
                       [cb = cbs.on_set_theme_mode, toast = ctx.on_show_toast]() {
                         if (cb) {
                           cb(ThemeMode::light);
                         }
                         if (toast) {
                           toast("Theme: Light");
                         }
                       });
  draw_theme_mode_tile(ctx,
                       Rect{x + (tile_w + gap) * 2.0F, y, tile_w, kTileH},
                       ThemeMode::dark,
                       prefs.theme == ThemeMode::dark,
                       "Dark",
                       [cb = cbs.on_set_theme_mode, toast = ctx.on_show_toast]() {
                         if (cb) {
                           cb(ThemeMode::dark);
                         }
                         if (toast) {
                           toast("Theme: Dark");
                         }
                       });
  y += kTileH + 18.0F;
  ctx.dl.divider(x, y, w, th.line_soft, 1.0F);

  // Interface zoom
  static constexpr std::array<std::string_view, 4> kZoomLabels{"90%", "100%", "110%", "125%"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Interface zoom",
      "Scale typography and UI density (Ctrl+= / Ctrl+- / Ctrl+0)",
      224.0F,
      [&ctx, &prefs, cb = cbs.on_set_ui_zoom, toast = ctx.on_show_toast](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kZoomLabels,
            zoom_to_index(prefs.ui_zoom),
            [cb, toast](int idx) {
              const float next = kZoomStops[static_cast<std::size_t>(std::clamp(idx, 0, 3))];
              if (cb) {
                cb(next);
              }
              if (toast) {
                toast(std::format("Zoom {}%", static_cast<int>(std::lround(next * 100.0F))));
              }
            },
            type::label,
            widget_id("settings.appearance.zoom"));
      },
      row_highlight_alpha(state, "ui_zoom"));

  // Reduce motion
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Reduce motion",
      "Snap springs immediately and disable streaming text reveal",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_reduce_motion](Rect r) {
        draw_toggle_row_switch(ctx,
                               r.x + r.w - 18.0F,
                               r.center_y(),
                               prefs.reduce_motion,
                               [cb](bool next) {
                                 if (cb) {
                                   cb(next);
                                 }
                               },
                               widget_id("settings.appearance.reduce_motion"));
      },
      row_highlight_alpha(state, "reduce_motion"));

  // Companion animations
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Companion animations",
      "Subtle idle breathing and blinks on Forest Companion avatars",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_animate_companions](Rect r) {
        draw_toggle_row_switch(ctx,
                               r.x + r.w - 18.0F,
                               r.center_y(),
                               prefs.animate_companions,
                               [cb](bool next) {
                                 if (cb) {
                                   cb(next);
                                 }
                               },
                               widget_id("settings.appearance.animate"));
      },
      row_highlight_alpha(state, "animate_companions"),
      false);

  // Typography & Tabular Numerals Live Specimen
  y += 14.0F;
  const Rect card{x, y, w, 92.0F};
  draw_card(ctx, card, 10.0F, false);
  ctx.atlas.draw_text(ctx.dl, card.x + 14.0F, card.y + 11.0F, "TYPOGRAPHY SPECIMEN", type::meta, th.muted, FontStyle::semibold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               card.x + 14.0F,
                               card.y + 31.0F,
                               card.w - 28.0F,
                               "Inter 4.1 Variable · Optical sizing + Bilingual CJK · 03:47:12  |  99.7%  |  $14.82",
                               type::body,
                               th.text,
                               FontStyle::regular);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               card.x + 14.0F,
                               card.y + 58.0F,
                               card.w - 28.0F,
                               "JetBrains Mono · std::expected<LayoutTree, Error>  // 0x5A67D8 · 1,048,576 tok",
                               type::code,
                               th.subtext,
                               FontStyle::mono);
  y += card.h + 12.0F;
}

void render_page_chat(UiCtx& ctx,
                      const SettingsSheetState& state,
                      md::MarkdownCache& md_cache,
                      const SettingsSheetCallbacks& cbs,
                      float x,
                      float& y,
                      float w) {
  const Theme& th = ctx.theme;
  const DesktopPreferences& prefs = cbs.prefs;

  static constexpr std::array<std::string_view, 2> kSendLabels{"Enter", "Ctrl+Enter"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Send shortcut",
      "Choose Enter (Shift+Enter for newline) or Ctrl+Enter to submit",
      188.0F,
      [&ctx, &prefs, cb = cbs.on_set_send_key](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kSendLabels,
            prefs.send_key == SendKey::ctrl_enter ? 1 : 0,
            [cb](int idx) {
              if (cb) {
                cb(idx == 1 ? SendKey::ctrl_enter : SendKey::enter);
              }
            },
            type::label,
            widget_id("settings.chat.send_key"));
      },
      row_highlight_alpha(state, "send_key"));

  static constexpr std::array<std::string_view, 2> kRevealLabels{"Blur in", "Pixel trail"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Streaming text reveal",
      "Entrance style for live streaming glyphs (auto-disabled under Reduce motion)",
      188.0F,
      [&ctx, &prefs, cb = cbs.on_set_stream_reveal](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kRevealLabels,
            prefs.stream_reveal == StreamRevealStyle::pixel_trail ? 1 : 0,
            [cb](int idx) {
              if (cb) {
                cb(idx == 1 ? StreamRevealStyle::pixel_trail : StreamRevealStyle::blur_in);
              }
            },
            type::label,
            widget_id("settings.chat.stream_reveal"));
      },
      row_highlight_alpha(state, "stream_reveal"));

  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Code line numbers",
      "Show right-aligned tabular line numbers inside fenced code blocks",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_code_line_numbers](Rect r) {
        draw_toggle_row_switch(ctx,
                               r.x + r.w - 18.0F,
                               r.center_y(),
                               prefs.code_line_numbers,
                               [cb](bool next) {
                                 if (cb) {
                                   cb(next);
                                 }
                               },
                               widget_id("settings.chat.code_lines"));
      },
      row_highlight_alpha(state, "code_line_numbers"));

  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Collapse long code blocks",
      "Fold fenced blocks exceeding 30 lines behind an expandable toggle",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_collapse_long_code](Rect r) {
        draw_toggle_row_switch(ctx,
                               r.x + r.w - 18.0F,
                               r.center_y(),
                               prefs.collapse_long_code,
                               [cb](bool next) {
                                 if (cb) {
                                   cb(next);
                                 }
                               },
                               widget_id("settings.chat.collapse_code"));
      },
      row_highlight_alpha(state, "collapse_long_code"));

  static constexpr std::array<std::string_view, 2> kMetaLabels{"Hover", "Always"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Message metadata",
      "Display context tokens, cache rate, and timestamps on hover or always",
      154.0F,
      [&ctx, &prefs, cb = cbs.on_set_message_details](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kMetaLabels,
            prefs.message_details == MessageDetails::always ? 1 : 0,
            [cb](int idx) {
              if (cb) {
                cb(idx == 1 ? MessageDetails::always : MessageDetails::hover);
              }
            },
            type::label,
            widget_id("settings.chat.msg_details"));
      },
      row_highlight_alpha(state, "message_details"),
      false);

  // Live Markdown Preview reflecting the live toggles above
  y += 14.0F;
  draw_section_label(ctx, x, y, "LIVE RENDERING PREVIEW");
  md::MarkdownStyle style = md::MarkdownStyle::for_agent(th);
  style.code_line_numbers = prefs.code_line_numbers;
  style.collapse_long_code = prefs.collapse_long_code;
  style.upgraded_tables = true;
  style.canvas_bg = th.surface;
  const float inner_w = std::max(120.0F, w - 28.0F);
  const float md_h = md::measure_markdown(ctx.atlas, md_cache, kChatPreviewMarkdown, style, inner_w);
  const Rect preview_card{x, y, w, md_h + 24.0F};
  draw_card(ctx, preview_card, 10.0F, false);
  static_cast<void>(md::render_markdown(ctx,
                                        md_cache,
                                        kChatPreviewMarkdown,
                                        style,
                                        preview_card.x + 14.0F,
                                        preview_card.y + 12.0F,
                                        inner_w,
                                        md::PaintOptions{.doc_key = widget_id("settings.chat.preview_md")}));
  y += preview_card.h + 12.0F;
}

void render_page_providers(UiCtx& ctx,
                           const AgentSnapshot& snap,
                           const SettingsSheetState& state,
                           float x,
                           float& y,
                           float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  if (snap.demo_mode) {
    const Rect banner{x, y, w, 46.0F};
    ctx.dl.rect(banner, 9.0F, th.amber_soft, th.amber.with_alpha(0.35F), 1.0F);
    ctx.dl.icon(IconKind::alert_circle, banner.x + 18.0F, banner.center_y(), 15.0F, th.amber);
    ctx.atlas.draw_text_centered_y(
        ctx.dl,
        banner.x + 34.0F,
        banner.y,
        banner.h,
        "Local Demo mode active — pass --config <file> to connect live HTTP provider profiles.",
        type::label,
        th.text,
        FontStyle::medium,
        std::max(40.0F, banner.w - 46.0F),
        true);
    y += banner.h + 16.0F;
  }

  // Active Route Chain
  const float route_hl = row_highlight_alpha(state, "route");
  if (route_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 64.0F},
                8.0F,
                th.accent_soft.with_alpha(route_hl * 0.85F),
                th.accent_line.with_alpha(route_hl * 0.7F),
                1.0F);
  }
  draw_section_label(ctx, x, y, "ACTIVE FAILOVER ROUTE");
  if (s.route_chain.empty()) {
    ctx.atlas.draw_text(ctx.dl, x, y, "local-demo (built-in deterministic provider)", type::ui, th.subtext);
    y += 28.0F;
  } else {
    float rx = x;
    const float max_rx = x + w;
    for (std::size_t i = 0U; i < s.route_chain.size(); ++i) {
      const bool primary = (i == 0U);
      const float est_w = ctx.atlas.measure_text(s.route_chain[i], type::label, FontStyle::medium) + 18.0F;
      if (rx > x && rx + est_w > max_rx) {
        rx = x;
        y += 28.0F;
      }
      const float pw = draw_badge(ctx,
                                  rx,
                                  y,
                                  s.route_chain[i],
                                  primary ? th.accent_soft : th.panel,
                                  primary ? th.accent : th.text,
                                  type::label,
                                  primary ? th.accent_line : th.line);
      rx += pw;
      if (i + 1U < s.route_chain.size()) {
        if (rx + 20.0F <= max_rx) {
          ctx.dl.icon(IconKind::chevron_right, rx + 10.0F, y + 11.0F, 11.0F, th.muted);
          rx += 20.0F;
        } else {
          rx = x;
          y += 28.0F;
        }
      }
    }
    y += 34.0F;
  }
  ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  y += 16.0F;

  // Configured Profiles
  const float prof_hl = row_highlight_alpha(state, "profiles");
  if (prof_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 30.0F},
                8.0F,
                th.accent_soft.with_alpha(prof_hl * 0.85F));
  }
  draw_section_label(ctx, x, y, "CONFIGURED PROFILES");

  if (s.profiles.empty()) {
    const Rect empty_card{x, y, w, 54.0F};
    draw_card(ctx, empty_card, 10.0F, false);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_card.x + 14.0F,
                                   empty_card.y,
                                   empty_card.h,
                                   "No external provider profiles configured in host config.",
                                   type::ui,
                                   th.muted);
    y += empty_card.h + 14.0F;
  } else {
    for (const ProviderProfileInfo& p : s.profiles) {
      const Rect card{x, y, w, 82.0F};
      draw_card(ctx, card, 10.0F, false);

      // Line 1: Profile name + protocol badge + credential env status badge (presence bool only; C5)
      float status_w = 0.0F;
      if (!p.api_key_env.empty()) {
        const std::string status_lbl = std::format("{} · {}", p.api_key_env, p.api_key_set ? "Set" : "Missing");
        status_w = ctx.atlas.measure_text(status_lbl, type::meta, FontStyle::medium) + 16.0F;
        draw_badge(ctx,
                   card.x + card.w - 14.0F - status_w,
                   card.y + 10.0F,
                   status_lbl,
                   p.api_key_set ? th.green_soft : th.amber_soft,
                   p.api_key_set ? th.green : th.amber,
                   type::meta);
      } else {
        status_w = ctx.atlas.measure_text("Local / No Key", type::meta, FontStyle::medium) + 16.0F;
        draw_badge(ctx, card.x + card.w - 14.0F - status_w, card.y + 10.0F, "Local / No Key", th.panel, th.muted, type::meta, th.line_soft);
      }

      const float left_limit = card.x + card.w - 22.0F - status_w;
      const float proto_w = !p.protocol.empty() ? (ctx.atlas.measure_text(p.protocol, type::meta, FontStyle::medium) + 16.0F) : 0.0F;
      const float name_max_w = std::max(40.0F, left_limit - (card.x + 14.0F) - (proto_w > 0.0F ? (proto_w + 8.0F) : 0.0F));
      const float name_w = std::min(name_max_w,
                                    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                                                 card.x + 14.0F,
                                                                 card.y + 12.0F,
                                                                 name_max_w,
                                                                 p.name,
                                                                 type::ui,
                                                                 th.text,
                                                                 FontStyle::semibold));
      if (!p.protocol.empty() && card.x + 14.0F + name_w + 8.0F + proto_w <= left_limit + 2.0F) {
        draw_badge(ctx, card.x + 14.0F + name_w + 8.0F, card.y + 10.0F, p.protocol, th.panel, th.subtext, type::meta, th.line_soft);
      }

      // Line 2: Model + Cache status
      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   card.x + 14.0F,
                                   card.y + 37.0F,
                                   std::max(80.0F, card.w - 140.0F),
                                   p.model.empty() ? "(default model)" : p.model,
                                   type::code,
                                   th.text,
                                   FontStyle::mono);
      const std::string_view cache_lbl = p.prompt_cache_enabled ? "Prompt cache on" : "Cache off";
      const float cw = ctx.atlas.measure_text(cache_lbl, type::meta, FontStyle::regular);
      ctx.atlas.draw_text(ctx.dl,
                          card.x + card.w - 14.0F - cw,
                          card.y + 38.0F,
                          cache_lbl,
                          type::meta,
                          p.prompt_cache_enabled ? th.green : th.muted);

      // Line 3: Base URL
      ctx.atlas.draw_text_ellipsis(ctx.dl,
                                   card.x + 14.0F,
                                   card.y + 57.0F,
                                   card.w - 28.0F,
                                   p.base_url.empty() ? "Default vendor endpoint" : p.base_url,
                                   type::meta,
                                   th.muted,
                                   FontStyle::mono);

      y += card.h + 10.0F;
    }
  }

  y += 6.0F;
  ctx.dl.divider(x, y, w, th.line_soft, 1.0F);

  // Configuration file row
  const std::string cfg_path = s.config_path.empty() ? std::string{"(none — local demo defaults)"} : s.config_path;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Configuration file",
      cfg_path,
      s.config_path.empty() ? 0.0F : 146.0F,
      [&ctx, path = s.config_path](Rect r) {
        if (path.empty()) {
          return;
        }
        draw_button(
            ctx,
            Rect{r.x + r.w - 138.0F, r.center_y() - 14.0F, 138.0F, 28.0F},
            "Open config",
            ButtonVariant::secondary,
            [open_fn = ctx.on_open_url, toast = ctx.on_show_toast, uri = file_uri(path)]() {
              if (open_fn) {
                open_fn(uri);
              }
              if (toast) {
                toast("Opening config file");
              }
            },
            IconKind::external_link);
      },
      row_highlight_alpha(state, "open_config"),
      false);
}

void render_page_models(UiCtx& ctx,
                        const AgentSnapshot& snap,
                        SettingsSheetState& state,
                        const SettingsSheetCallbacks& cbs,
                        float x,
                        float& y,
                        float w,
                        Rect& out_model_anchor) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  // Default model dropdown
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Default model",
      "Persisted desktop override used for new conversation turns",
      236.0F,
      [&ctx, &state, &s, &out_model_anchor](Rect r) {
        const Rect btn{r.x, r.center_y() - 15.0F, r.w, 30.0F};
        out_model_anchor = btn;
        draw_select_button(
            ctx,
            btn,
            s.model_name.empty() ? "Select model" : s.model_name,
            state.model_dropdown_open,
            [&state]() { state.model_dropdown_open = !state.model_dropdown_open; },
            kModelSelectId);
      },
      row_highlight_alpha(state, "default_model"));

  // Reasoning effort
  static constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Reasoning effort",
      "Extended thinking budget tier for supported reasoning models",
      252.0F,
      [&ctx, &s, cb = cbs.on_set_model_and_effort, toast = ctx.on_show_toast](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kEffortLabels,
            effort_to_index(s.reasoning_effort),
            [cb, toast, model = s.model_name](int idx) {
              const ReasoningEffort eff = index_to_effort(idx);
              if (cb) {
                cb(model, eff);
              }
              if (toast) {
                toast(std::format("Reasoning effort: {}", kEffortLabels[static_cast<std::size_t>(std::clamp(idx, 0, 3))]));
              }
            },
            type::label,
            widget_id("settings.models.effort"));
      },
      row_highlight_alpha(state, "reasoning_effort"));

  // Context window logarithmic slider
  const float ctx_hl = row_highlight_alpha(state, "context_budget");
  if (ctx_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y + 3.0F, w + 20.0F, 98.0F},
                8.0F,
                th.accent_soft.with_alpha(ctx_hl * 0.85F),
                th.accent_line.with_alpha(ctx_hl * 0.7F),
                1.0F);
  }
  const std::string budget_str = format_context_tokens(s.context_budget);
  const float bw = ctx.atlas.measure_text(budget_str, type::code, FontStyle::mono);
  ctx.atlas.draw_text(ctx.dl, x, y + 12.0F, "Context window", type::ui, th.text, FontStyle::medium);
  ctx.atlas.draw_text(ctx.dl, x + w - bw, y + 12.0F, budget_str, type::code, th.accent, FontStyle::mono);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               x,
                               y + 33.0F,
                               w,
                               "Automatic runtime compaction triggers as context approaches this budget",
                               type::label,
                               th.muted);

  const Rect slider_rect{x, y + 56.0F, w, 24.0F};
  draw_log_slider(
      ctx,
      slider_rect,
      kCtxSliderId,
      kContextStops,
      s.context_budget,
      [cb = cbs.on_set_context_budget](std::uint64_t next_budget) {
        if (cb) {
          cb(next_budget);
        }
      });

  // Stop labels under slider (start / mid / end)
  ctx.atlas.draw_text(ctx.dl, x, y + 81.0F, "16K", type::meta, th.muted, FontStyle::mono);
  const float mid_w = ctx.atlas.measure_text("200K", type::meta, FontStyle::mono);
  ctx.atlas.draw_text(ctx.dl, x + w * 0.51F - mid_w * 0.5F, y + 81.0F, "200K", type::meta, th.muted, FontStyle::mono);
  const float end_w = ctx.atlas.measure_text("2M", type::meta, FontStyle::mono);
  ctx.atlas.draw_text(ctx.dl, x + w - end_w, y + 81.0F, "2M", type::meta, th.muted, FontStyle::mono);
  y += 108.0F;
}

void render_page_permissions(UiCtx& ctx,
                             AgentBridge& bridge,
                             const AgentSnapshot& snap,
                             const SettingsSheetState& state,
                             float x,
                             float& y,
                             float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  // Session-only policy (Decision D3: explicitly never persisted)
  static constexpr std::array<std::string_view, 3> kPolicyLabels{"Ask", "Allow", "Deny"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Session permission policy",
      "Applies to external tool calls in this session only (never saved to disk)",
      198.0F,
      [&ctx, &bridge, &snap, toast = ctx.on_show_toast](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kPolicyLabels,
            policy_to_index(snap.permission_policy),
            [&bridge, toast](int idx) {
              const std::string p = index_to_policy(idx);
              bridge.set_permission_policy(p);
              if (toast) {
                toast(std::format("Session policy: {}", p));
              }
            },
            type::label,
            widget_id("settings.permissions.policy"));
      },
      row_highlight_alpha(state, "session_policy"));

  y += 16.0F;
  const float rules_hl = row_highlight_alpha(state, "config_rules");
  if (rules_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 30.0F}, 8.0F, th.accent_soft.with_alpha(rules_hl * 0.85F));
  }
  draw_section_label(ctx, x, y, "CONFIGURED PERMISSION RULES (READ-ONLY)");

  if (s.permission_rules.empty()) {
    const Rect empty_card{x, y, w, 52.0F};
    draw_card(ctx, empty_card, 10.0F, false);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   empty_card.x + 14.0F,
                                   empty_card.y,
                                   empty_card.h,
                                   "No explicit rules in config — session default policy governs all tools.",
                                   type::label,
                                   th.muted);
    y += empty_card.h + 14.0F;
  } else {
    // Proportional table header (fits cleanly on both compact 340px and wide 680px sheets)
    const float col0 = x;
    const float verdict_w = 68.0F;
    const float rem = std::max(120.0F, w - verdict_w);
    const float col1 = x + verdict_w;
    const float col1_w = std::round(rem * 0.30F);
    const float col2 = col1 + col1_w;
    const float col2_w = std::round(rem * 0.32F);
    const float col3 = col2 + col2_w;
    const float col3_w = std::max(40.0F, x + w - col3);
    constexpr float kHdrH = 26.0F;
    ctx.atlas.draw_text_centered_y(ctx.dl, col0, y, kHdrH, "Verdict", type::meta, th.muted, FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(ctx.dl, col1, y, kHdrH, "Tool", type::meta, th.muted, FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(ctx.dl, col2, y, kHdrH, "Capability", type::meta, th.muted, FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(ctx.dl, col3, y, kHdrH, "Pattern", type::meta, th.muted, FontStyle::semibold);
    y += kHdrH;
    ctx.dl.divider(x, y, w, th.line, 1.0F);

    constexpr float kRowH = 38.0F;
    for (const PermissionRuleInfo& rule : s.permission_rules) {
      const bool is_allow = (rule.verdict == "allow");
      const bool is_deny = (rule.verdict == "deny");
      const Color vbg = is_allow ? th.green_soft : (is_deny ? th.red_soft : th.amber_soft);
      const Color vfg = is_allow ? th.green : (is_deny ? th.red : th.amber);
      draw_badge(ctx, col0, y + (kRowH - 20.0F) * 0.5F, rule.verdict, vbg, vfg, type::meta);
      ctx.atlas.draw_text_centered_y(ctx.dl, col1, y, kRowH, rule.tool_pattern, type::code, th.text, FontStyle::mono, std::max(32.0F, col1_w - 8.0F), true);
      ctx.atlas.draw_text_centered_y(ctx.dl, col2, y, kRowH, rule.capability, type::meta, th.subtext, FontStyle::mono, std::max(32.0F, col2_w - 8.0F), true);
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     col3,
                                     y,
                                     kRowH,
                                     rule.input_pattern,
                                     type::meta,
                                     th.muted,
                                     FontStyle::mono,
                                     col3_w,
                                     true);
      y += kRowH;
      ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
    }
    y += 14.0F;
  }

  if (!s.extra_read_roots.empty() || !s.extra_write_roots.empty()) {
    draw_section_label(ctx, x, y, "EXTRA WORKSPACE ROOTS");
    for (const auto& r : s.extra_read_roots) {
      draw_badge(ctx, x, y + 2.0F, "READ", th.panel, th.subtext, type::meta, th.line_soft);
      ctx.atlas.draw_text_ellipsis(ctx.dl, x + 56.0F, y + 3.0F, std::max(40.0F, w - 56.0F), r, type::code, th.text, FontStyle::mono);
      y += 28.0F;
    }
    for (const auto& r : s.extra_write_roots) {
      draw_badge(ctx, x, y + 2.0F, "WRITE", th.amber_soft, th.amber, type::meta);
      ctx.atlas.draw_text_ellipsis(ctx.dl, x + 60.0F, y + 3.0F, std::max(40.0F, w - 60.0F), r, type::code, th.text, FontStyle::mono);
      y += 28.0F;
    }
  }
}

void render_page_memory(UiCtx& ctx,
                        AgentBridge& bridge,
                        const AgentSnapshot& snap,
                        SettingsSheetState& state,
                        const SettingsSheetCallbacks& cbs,
                        float x,
                        float& y,
                        float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  // Trigger a clean UI-thread toast whenever an async backup completes
  if (s.memory_backup_seq != state.last_seen_backup_seq) {
    state.last_seen_backup_seq = s.memory_backup_seq;
    if (!s.memory_backup_status.empty() && ctx.on_show_toast) {
      ctx.on_show_toast(s.memory_backup_status);
    }
  }

  // 3 KPI summary cards
  const float status_hl = row_highlight_alpha(state, "memory_status");
  if (status_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 82.0F},
                8.0F,
                th.accent_soft.with_alpha(status_hl * 0.85F),
                th.accent_line.with_alpha(status_hl * 0.7F),
                1.0F);
  }
  constexpr float kGap = 10.0F;
  const float kpi_w = (w - kGap * 2.0F) / 3.0F;
  constexpr float kKpiH = 70.0F;
  const float kpi_val_size = kpi_w >= 136.0F ? type::title : type::body;
  auto draw_kpi = [&ctx, &th, kpi_val_size](Rect r, std::string_view label, std::string_view value, Color val_col) {
    draw_card(ctx, r, 10.0F, false);
    ctx.atlas.draw_text_ellipsis(ctx.dl, r.x + 12.0F, r.y + 11.0F, std::max(24.0F, r.w - 24.0F), label, type::meta, th.muted, FontStyle::medium);
    ctx.atlas.draw_text_ellipsis(ctx.dl, r.x + 12.0F, r.y + 33.0F, std::max(24.0F, r.w - 24.0F), value, kpi_val_size, val_col, FontStyle::semibold);
  };
  draw_kpi(Rect{x, y, kpi_w, kKpiH}, "Recall status", s.memory_recall_enabled ? "Active (FTS5)" : "Disabled", s.memory_recall_enabled ? th.green : th.muted);
  draw_kpi(Rect{x + kpi_w + kGap, y, kpi_w, kKpiH}, "Saved notes", std::to_string(snap.notes.size()), th.text);
  draw_kpi(Rect{x + (kpi_w + kGap) * 2.0F, y, kpi_w, kKpiH}, "Recall limit", std::format("{} / turn", s.memory_recall_limit), th.text);
  y += kKpiH + 16.0F;

  // Database path row
  const std::string mem_path = snap.computer.memory_db_path.empty() ? std::string{"In-memory"} : snap.computer.memory_db_path;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Memory database",
      mem_path,
      36.0F,
      [&ctx, mem_path](Rect r) {
        draw_icon_button(
            ctx,
            Rect{r.x + r.w - 28.0F, r.center_y() - 14.0F, 28.0F, 28.0F},
            IconKind::copy,
            [copy = ctx.on_copy_text, toast = ctx.on_show_toast, mem_path]() {
              if (copy) {
                copy(mem_path);
              }
              if (toast) {
                toast("Copied path");
              }
            },
            "Copy path",
            false,
            13.5F);
      });

  // Backup memory database action row
  const std::string backup_desc =
      s.memory_backup_status.empty() ? std::string{"Write a consistent SQLite snapshot into state_dir/backups/"} : s.memory_backup_status;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Backup memory database",
      backup_desc,
      132.0F,
      [&ctx, &bridge, &s](Rect r) {
        draw_button(
            ctx,
            Rect{r.x + r.w - 126.0F, r.center_y() - 15.0F, 126.0F, 30.0F},
            s.memory_backup_in_progress ? "Backing up…" : "Back up now",
            ButtonVariant::primary,
            [&bridge]() { bridge.backup_memory(); },
            IconKind::memory,
            !s.memory_backup_in_progress);
      },
      row_highlight_alpha(state, "memory_backup"));

  y += 14.0F;
  draw_button(
      ctx,
      Rect{x, y, 196.0F, 30.0F},
      "Open Files › Memory",
      ButtonVariant::secondary,
      [cb = cbs.on_open_memory_view]() {
        if (cb) {
          cb();
        }
      },
      IconKind::external_link);
  y += 40.0F;
}

void render_page_storage(UiCtx& ctx,
                         AgentBridge& bridge,
                         const AgentSnapshot& snap,
                         const SettingsSheetState& state,
                         float x,
                         float& y,
                         float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  const std::string ws_dir = snap.workspace_path.empty() ? std::string{"."} : snap.workspace_path;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Workspace directory",
      ws_dir,
      126.0F,
      [&ctx, ws_dir](Rect r) {
        draw_icon_button(
            ctx,
            Rect{r.x + r.w - 118.0F, r.center_y() - 14.0F, 28.0F, 28.0F},
            IconKind::copy,
            [copy = ctx.on_copy_text, toast = ctx.on_show_toast, ws_dir]() {
              if (copy) {
                copy(ws_dir);
              }
              if (toast) {
                toast("Copied workspace path");
              }
            },
            "Copy path",
            false,
            13.5F);
        draw_button(
            ctx,
            Rect{r.x + r.w - 84.0F, r.center_y() - 14.0F, 84.0F, 28.0F},
            "Open",
            ButtonVariant::secondary,
            [open = ctx.on_open_url, uri = file_uri(ws_dir)]() {
              if (open) {
                open(uri);
              }
            },
            IconKind::folder);
      },
      row_highlight_alpha(state, "workspace_dir"));

  const std::string st_dir = snap.state_dir.empty() ? std::string{"In-memory"} : snap.state_dir;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "State directory",
      st_dir,
      snap.state_dir.empty() ? 36.0F : 126.0F,
      [&ctx, st_dir, has_dir = !snap.state_dir.empty()](Rect r) {
        if (!has_dir) {
          return;
        }
        draw_icon_button(
            ctx,
            Rect{r.x + r.w - 118.0F, r.center_y() - 14.0F, 28.0F, 28.0F},
            IconKind::copy,
            [copy = ctx.on_copy_text, toast = ctx.on_show_toast, st_dir]() {
              if (copy) {
                copy(st_dir);
              }
              if (toast) {
                toast("Copied state path");
              }
            },
            "Copy path",
            false,
            13.5F);
        draw_button(
            ctx,
            Rect{r.x + r.w - 84.0F, r.center_y() - 14.0F, 84.0F, 28.0F},
            "Open",
            ButtonVariant::secondary,
            [open = ctx.on_open_url, uri = file_uri(st_dir)]() {
              if (open) {
                open(uri);
              }
            },
            IconKind::folder);
      });

  y += 16.0F;
  const float files_hl = row_highlight_alpha(state, "storage_files");
  if (files_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 28.0F}, 8.0F, th.accent_soft.with_alpha(files_hl * 0.85F));
  }
  draw_section_label(ctx, x, y, "STATE DATABASES & PREFERENCES");

  const float col0 = x;
  const float col0_w = std::round(std::clamp(w * 0.34F, 110.0F, 186.0F));
  const float col1 = x + col0_w;
  constexpr float kHdrH = 24.0F;
  ctx.atlas.draw_text_centered_y(ctx.dl, col0, y, kHdrH, "Store", type::meta, th.muted, FontStyle::semibold);
  ctx.atlas.draw_text_centered_y(ctx.dl, col1, y, kHdrH, "File", type::meta, th.muted, FontStyle::semibold);
  const float sz_hdr_w = ctx.atlas.measure_text("Size", type::meta, FontStyle::semibold);
  ctx.atlas.draw_text_centered_y(ctx.dl, x + w - sz_hdr_w, y, kHdrH, "Size", type::meta, th.muted, FontStyle::semibold);
  y += kHdrH;
  ctx.dl.divider(x, y, w, th.line, 1.0F);

  std::uint64_t total_bytes = 0U;
  constexpr float kRowH = 36.0F;
  for (const StorageFileInfo& f : s.storage_files) {
    total_bytes += f.size_bytes;
    ctx.atlas.draw_text_centered_y(ctx.dl, col0, y, kRowH, f.label, type::ui, th.text, FontStyle::medium, std::max(40.0F, col0_w - 10.0F), true);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   col1,
                                   y,
                                   kRowH,
                                   f.filename,
                                   type::code,
                                   th.subtext,
                                   FontStyle::mono,
                                   std::max(40.0F, w - col0_w - 78.0F),
                                   true);
    const std::string sz_str = f.exists ? format_bytes(f.size_bytes) : std::string{"—"};
    const float sz_w = ctx.atlas.measure_text(sz_str, type::code, FontStyle::mono);
    ctx.atlas.draw_text_centered_y(ctx.dl, x + w - sz_w, y, kRowH, sz_str, type::code, f.exists ? th.text : th.muted, FontStyle::mono);
    y += kRowH;
    ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
  }

  // Total row
  const std::string total_str = format_bytes(total_bytes);
  const float tot_w = ctx.atlas.measure_text(total_str, type::code, FontStyle::mono);
  ctx.atlas.draw_text_centered_y(ctx.dl, col0, y, kRowH, "Total local state", type::label, th.muted, FontStyle::semibold);
  ctx.atlas.draw_text_centered_y(ctx.dl, x + w - tot_w, y, kRowH, total_str, type::code, th.accent, FontStyle::mono);
  y += kRowH;
  ctx.dl.divider(x, y, w, th.line_soft, 1.0F);

  // Reindex workspace action
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Reindex workspace",
      "Rescan workspace files, local DB sizes, and usage telemetry",
      126.0F,
      [&ctx, &bridge, toast = ctx.on_show_toast](Rect r) {
        draw_button(
            ctx,
            Rect{r.x + r.w - 118.0F, r.center_y() - 15.0F, 118.0F, 30.0F},
            "Reindex",
            ButtonVariant::secondary,
            [&bridge, toast]() {
              bridge.refresh_workspace_files();
              bridge.refresh_usage();
              if (toast) {
                toast("Workspace reindexed");
              }
            },
            IconKind::refresh);
      },
      row_highlight_alpha(state, "reindex"),
      false);
}

void render_page_shortcuts(UiCtx& ctx, const SettingsSheetState& state, float x, float& y, float w) {
  const Theme& th = ctx.theme;
  const float hl = row_highlight_alpha(state, "shortcuts_ref");
  if (hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 28.0F}, 8.0F, th.accent_soft.with_alpha(hl * 0.85F));
  }

  std::string_view cur_group;
  constexpr float kRowH = 40.0F;
  for (std::size_t i = 0U; i < kShortcutSpecs.size(); ++i) {
    const ShortcutSpec& sc = kShortcutSpecs[i];
    if (sc.group != cur_group) {
      if (!cur_group.empty()) {
        y += 14.0F;
      }
      cur_group = sc.group;
      std::string upper_group;
      upper_group.reserve(cur_group.size());
      for (const char ch : cur_group) {
        upper_group.push_back((ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch);
      }
      draw_section_label(ctx, x, y, upper_group);
    } else {
      ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
    }

    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   x,
                                   y,
                                   kRowH,
                                   sc.action,
                                   type::ui,
                                   th.text,
                                   FontStyle::medium,
                                   std::max(80.0F, w - 180.0F),
                                   true);
    draw_keycap_combo(ctx, x + w, y + kRowH * 0.5F, std::span<const std::string_view>{sc.keys.data(), sc.key_count});
    y += kRowH;
  }
}

void render_page_about(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       const SettingsSheetState& state,
                       const SettingsSheetCallbacks& cbs,
                       float x,
                       float& y,
                       float w) {
  const Theme& th = ctx.theme;
  const RendererInfo& ri = cbs.renderer_info;

  // Brand card
  const Rect hero{x, y, w, 66.0F};
  draw_card(ctx, hero, 10.0F, false);
  const Rect brand{hero.x + 14.0F, hero.center_y() - 17.0F, 34.0F, 34.0F};
  ctx.dl.rect(brand, 9.0F, th.accent);
  ctx.dl.ring(brand.center_x(), brand.center_y(), 9.2F, 3.2F, th.on_accent);
  const float hero_text_w = std::max(60.0F, hero.w - 74.0F);
  ctx.atlas.draw_text_ellipsis(ctx.dl, hero.x + 60.0F, hero.y + 13.0F, hero_text_w, "Orangutan Desktop", type::title, th.text, FontStyle::semibold);
  ctx.atlas.draw_text_ellipsis(ctx.dl,
                               hero.x + 60.0F,
                               hero.y + 37.0F,
                               hero_text_w,
                               "Pure C++26 · Vulkan 1.0 SDF Renderer · HarfBuzz + FreeType2 · SQLite FTS5",
                               type::label,
                               th.muted);
  y += hero.h + 16.0F;

  const float diag_hl = row_highlight_alpha(state, "diagnostics");
  if (diag_hl > 0.01F) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 28.0F}, 8.0F, th.accent_soft.with_alpha(diag_hl * 0.85F));
  }
  draw_section_label(ctx, x, y, "VULKAN & ATLAS DIAGNOSTICS");

  const std::string gpu_str = ri.device_name.empty() ? std::string{"Vulkan GPU"} : ri.device_name;
  const std::string api_str = ri.api_version.empty() ? std::string{"Vulkan 1.0"} : ri.api_version;
  const std::string drv_str = ri.driver_version.empty() ? std::string{"—"} : ri.driver_version;
  const std::string pres_str = ri.present_mode.empty() ? std::string{"FIFO"} : ri.present_mode;
  const std::string atlas_str = std::format("{} glyphs · {:.1f}% of {}×{}",
                                            ctx.atlas.glyph_count(),
                                            static_cast<double>(ctx.atlas.atlas_utilization()) * 100.0,
                                            ctx.atlas.width(),
                                            ctx.atlas.height());
  const std::string scale_str = std::format("{:.2f}× effective ({:.0f}% zoom)",
                                            static_cast<double>(ctx.dpr),
                                            static_cast<double>(cbs.prefs.ui_zoom) * 100.0);

  struct DiagRow {
    std::string_view key;
    std::string val;
  };
  const std::array<DiagRow, 7> rows{{
      {"GPU device", gpu_str},
      {"Vulkan API / Driver", std::format("{} · driver {}", api_str, drv_str)},
      {"Present mode", std::format("{} (event-driven FrameDemand)", pres_str)},
      {"Validation layer", ri.validation ? "VK_LAYER_KHRONOS_validation active" : "Off"},
      {"Glyph atlas", atlas_str},
      {"Display scale", scale_str},
      {"Runtime", std::format("{} · {} workers", snap.demo_mode ? "Local Demo" : snap.computer.connection_mode, std::max(1U, snap.computer.worker_threads))},
  }};

  constexpr float kRowH = 34.0F;
  const float key_w = std::round(std::clamp(w * 0.36F, 118.0F, 160.0F));
  for (std::size_t i = 0U; i < rows.size(); ++i) {
    if (i > 0U) {
      ctx.dl.divider(x, y, w, th.line_soft, 1.0F);
    }
    ctx.atlas.draw_text_centered_y(ctx.dl, x, y, kRowH, rows[i].key, type::label, th.subtext, FontStyle::medium, std::max(60.0F, key_w - 8.0F), true);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   x + key_w,
                                   y,
                                   kRowH,
                                   rows[i].val,
                                   type::code,
                                   th.text,
                                   FontStyle::mono,
                                   std::max(60.0F, w - key_w),
                                   true);
    y += kRowH;
  }

  // Frame-time telemetry sparkline card
  y += 14.0F;
  float p50 = 0.0F;
  float p95 = 0.0F;
  float max_ms = 0.0F;
  if (!cbs.recent_frame_times_ms.empty()) {
    std::vector<float> sorted(cbs.recent_frame_times_ms.begin(), cbs.recent_frame_times_ms.end());
    std::ranges::sort(sorted);
    p50 = sorted[sorted.size() / 2U];
    p95 = sorted[std::min(sorted.size() - 1U, (sorted.size() * 95U) / 100U)];
    max_ms = sorted.back();
  }

  const Rect chart_card{x, y, w, 96.0F};
  draw_card(ctx, chart_card, 10.0F, false);
  const std::string stats_str = cbs.recent_frame_times_ms.empty()
                                    ? std::string{"Idle / offscreen"}
                                    : std::format("p50 {:.2f} ms · p95 {:.2f} ms · max {:.2f} ms",
                                                  static_cast<double>(p50),
                                                  static_cast<double>(p95),
                                                  static_cast<double>(max_ms));
  const float sw = std::min(chart_card.w * 0.52F, ctx.atlas.measure_text(stats_str, type::meta, FontStyle::mono));
  const float hdr_title_max = std::max(60.0F, chart_card.w - 28.0F - sw - 10.0F);
  ctx.atlas.draw_text_ellipsis(ctx.dl, chart_card.x + 14.0F, chart_card.y + 10.0F, hdr_title_max, "FRAME TIME (LAST 120 FRAMES)", type::meta, th.muted, FontStyle::semibold);
  ctx.atlas.draw_text_ellipsis(ctx.dl, chart_card.x + chart_card.w - 14.0F - sw, chart_card.y + 10.0F, sw, stats_str, type::meta, th.subtext, FontStyle::mono);

  const Rect plot{chart_card.x + 14.0F, chart_card.y + 32.0F, chart_card.w - 28.0F, 50.0F};
  ctx.dl.rect(plot, 6.0F, th.panel, th.line_soft, 1.0F);
  // Subtle 16.6ms (60fps) ceiling reference line
  const float ceiling_ms = std::max(16.67F, max_ms * 1.15F);
  const float ref_y = plot.y + plot.h - (16.67F / ceiling_ms) * (plot.h - 6.0F) - 3.0F;
  ctx.dl.divider(plot.x + 4.0F, ref_y, plot.w - 8.0F, th.accent_line.with_alpha(0.55F), 1.0F);

  if (!cbs.recent_frame_times_ms.empty()) {
    const std::size_t n = cbs.recent_frame_times_ms.size();
    const float bar_step = (plot.w - 8.0F) / static_cast<float>(std::max<std::size_t>(n, 24U));
    const float bar_w = std::max(1.5F, bar_step - 1.0F);
    for (std::size_t i = 0U; i < n; ++i) {
      const float ms = cbs.recent_frame_times_ms[i];
      const float norm = std::clamp(ms / ceiling_ms, 0.04F, 1.0F);
      const float bh = norm * (plot.h - 8.0F);
      const float bx = plot.x + 4.0F + static_cast<float>(i) * bar_step;
      const Color col = (ms > 16.67F) ? th.amber : th.accent;
      ctx.dl.rect(Rect{bx, plot.y + plot.h - 4.0F - bh, bar_w, bh}, 1.0F, col.with_alpha(0.82F));
    }
  } else {
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   plot.x + 12.0F,
                                   plot.y,
                                   plot.h,
                                   "Samples populate automatically during interactive frames (16.6 ms line shown).",
                                   type::meta,
                                   th.muted);
  }
  y += chart_card.h + 14.0F;

  // Copy diagnostics button
  const std::string diag_blob = std::format(
      "Orangutan Desktop Diagnostics\n"
      "GPU: {}\n"
      "Vulkan: {} (driver {})\n"
      "Present mode: {}\n"
      "Validation: {}\n"
      "Glyph atlas: {}\n"
      "Display scale: {}\n"
      "Frame times: {}\n",
      gpu_str,
      api_str,
      drv_str,
      pres_str,
      ri.validation ? "on" : "off",
      atlas_str,
      scale_str,
      stats_str);
  draw_button(
      ctx,
      Rect{x, y, 152.0F, 30.0F},
      "Copy diagnostics",
      ButtonVariant::secondary,
      [copy = ctx.on_copy_text, toast = ctx.on_show_toast, diag_blob]() {
        if (copy) {
          copy(diag_blob);
        }
        if (toast) {
          toast("Diagnostics copied");
        }
      },
      IconKind::copy);
  y += 40.0F;
}

}  // namespace

TextEditor* active_editor(SettingsSheetState& state, std::uint64_t focus_id) noexcept {
  if (focus_id == kSettingsSearchFocusId) {
    return &state.search_editor;
  }
  return nullptr;
}

void render_settings_sheet(UiCtx& ctx,
                           AgentBridge& bridge,
                           const AgentSnapshot& snap,
                           SettingsSheetState& state,
                           md::MarkdownCache& md_cache,
                           bool is_open,
                           float open_t,
                           const SettingsSheetCallbacks& cbs) {
  if (!is_open && open_t <= 0.005F) {
    state.model_dropdown_open = false;
    return;
  }

  if (state.highlight_timer > 0.0F) {
    state.highlight_timer = std::max(0.0F, state.highlight_timer - ctx.dt_sec);
    if (state.highlight_timer > 0.0F) {
      ctx.request_frame(FrameDemand::active);
    } else {
      state.highlight_setting_id.clear();
    }
  }

  const Theme& th = ctx.theme;
  const Rect full_win{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};

  // Dimmed backdrop catching outside clicks to dismiss cleanly
  ctx.dl.rect(full_win, 0.0F, Color{0.0F, 0.0F, 0.0F, (th.dark ? 0.46F : 0.24F) * open_t});
  if (is_open) {
    ctx.add_hit(
        full_win,
        [&state, on_close = cbs.on_close]() {
          state.model_dropdown_open = false;
          if (on_close) {
            on_close();
          }
        },
        CursorKind::arrow);
  }

  const float margin_x = ctx.logical_w >= 860.0F ? 64.0F : 24.0F;
  const float margin_y = ctx.logical_h >= 620.0F ? 64.0F : 24.0F;
  const float target_sheet_w = std::min(960.0F, std::max(320.0F, ctx.logical_w - margin_x));
  const float target_sheet_h = std::min(640.0F, std::max(320.0F, ctx.logical_h - margin_y));
  const float sheet_w = std::clamp(
      std::round(ctx.spring_px(widget_id("settings.sheet_w"), target_sheet_w, kSpringResize, true)),
      320.0F,
      std::max(320.0F, ctx.logical_w - 20.0F));
  const float sheet_h = std::clamp(
      std::round(ctx.spring_px(widget_id("settings.sheet_h"), target_sheet_h, kSpringResize, true)),
      320.0F,
      std::max(320.0F, ctx.logical_h - 20.0F));
  const float sheet_x = std::round((ctx.logical_w - sheet_w) * 0.5F);
  const float sheet_y = std::round((ctx.logical_h - sheet_h) * 0.5F + (1.0F - open_t) * 12.0F);
  const Rect sheet{sheet_x, sheet_y, sheet_w, sheet_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  constexpr float kRadius = 14.0F;
  draw_elevated_surface(ctx, sheet, kRadius, ElevationTier::modal, th.bg, th.line_strong);

  if (is_open) {
    ctx.add_hit(sheet, {}, CursorKind::arrow);
  }

  // Left navigation sidebar (fluid width 168..224px, smoothly spring-adapted on resize) + Right content pane
  const float target_sidebar_w = sheet.w >= 760.0F ? 224.0F : (sheet.w >= 620.0F ? 192.0F : 168.0F);
  const float sidebar_w = std::round(
      ctx.spring_px(widget_id("settings.sidebar_w"), target_sidebar_w, kSpringResize, true));
  const Rect sidebar{sheet.x + 1.0F, sheet.y + 1.0F, sidebar_w, sheet.h - 2.0F};
  const Rect content{sidebar.x + sidebar.w + 1.0F, sheet.y + 1.0F, std::max(0.0F, sheet.w - sidebar.w - 3.0F), sheet.h - 2.0F};

  ctx.dl.rect_radii(sidebar, kRadius - 1.0F, 0.0F, 0.0F, kRadius - 1.0F, th.sidebar);
  ctx.dl.vdivider(sidebar.x + sidebar.w, sheet.y + 1.0F, sheet.h - 2.0F, th.line, 1.0F);

  // Search box at top of left sidebar
  const Rect search_rect{sidebar.x + 10.0F, sidebar.y + 10.0F, sidebar.w - 20.0F, 30.0F};
  draw_search_input(ctx,
                    search_rect,
                    state.search_editor,
                    kSettingsSearchFocusId,
                    "Search settings…",
                    is_open && ctx.active_focus_id == kSettingsSearchFocusId,
                    [on_focus = cbs.on_set_focus]() {
                      if (on_focus) {
                        on_focus(kSettingsSearchFocusId);
                      }
                    });

  const std::string query = trim_copy(state.search_editor.text());
  const bool searching = !query.empty();

  // 3-group × 9-page sidebar navigation with spring-gliding active pill inside a clipped scroll viewport
  const bool compact_h = sheet.h < 500.0F;
  const float nav_row_h = compact_h ? 27.0F : 30.0F;
  const float group_hdr_h = compact_h ? 17.0F : 20.0F;
  const float group_gap = compact_h ? 7.0F : 10.0F;
  constexpr float kNavInset = 8.0F;
  constexpr float kNavR = concentric_radius(kRadius, kNavInset);

  // Precompute local row Y offsets so the active selection pill springs cleanly between pages.
  std::array<float, kSettingsPages.size()> row_local_ys{};
  float active_local_y = 0.0F;
  float ny_calc = 4.0F;
  std::optional<SettingsGroup> calc_group;
  for (std::size_t i = 0U; i < kSettingsPages.size(); ++i) {
    const SettingsPageSpec& pspec = kSettingsPages[i];
    if (!calc_group.has_value() || *calc_group != pspec.group) {
      if (calc_group.has_value()) {
        ny_calc += group_gap;
      }
      calc_group = pspec.group;
      ny_calc += group_hdr_h;
    }
    row_local_ys[i] = ny_calc;
    if (state.active_page == pspec.page) {
      active_local_y = ny_calc;
    }
    ny_calc += nav_row_h + 2.0F;
  }
  const float nav_total_h = ny_calc + 8.0F;

  const float nav_vp_top = search_rect.y + search_rect.h + 8.0F;
  const bool show_footer = (sidebar.y + sidebar.h - nav_vp_top) >= nav_total_h + 32.0F;
  const float footer_reserve = show_footer ? 34.0F : 6.0F;
  const Rect nav_vp{sidebar.x, nav_vp_top, sidebar.w, std::max(40.0F, sidebar.y + sidebar.h - nav_vp_top - footer_reserve)};

  state.sidebar_scroll.set_bounds(nav_total_h, nav_vp.h);
  state.sidebar_scroll.step(ctx.dt_sec);

  ctx.push_clip(nav_vp);
  const float nav_origin_y = nav_vp.y - state.sidebar_scroll.scroll_y;

  if (!searching) {
    const float spring_local_y = ctx.spring(widget_id("settings.nav.sel_y"), active_local_y, kSpringSnappy);
    const Rect pill{sidebar.x + kNavInset, nav_origin_y + spring_local_y, sidebar.w - kNavInset * 2.0F, nav_row_h};
    ctx.dl.rect(pill, kNavR, th.selected, th.accent_line.with_alpha(th.dark ? 0.55F : 0.45F), 1.0F);
  }

  float ny = nav_origin_y + 4.0F;
  std::optional<SettingsGroup> last_group;
  for (std::size_t i = 0U; i < kSettingsPages.size(); ++i) {
    const SettingsPageSpec& pspec = kSettingsPages[i];
    if (!last_group.has_value() || *last_group != pspec.group) {
      if (last_group.has_value()) {
        ny += group_gap;
      }
      last_group = pspec.group;
      ctx.atlas.draw_text(ctx.dl, sidebar.x + 14.0F, ny, group_label(pspec.group), type::meta, th.muted, FontStyle::semibold);
      ny += group_hdr_h;
    }

    const Rect row{sidebar.x + kNavInset, nav_origin_y + row_local_ys[i], sidebar.w - kNavInset * 2.0F, nav_row_h};
    const bool active = !searching && (state.active_page == pspec.page);
    const bool hov = is_open && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("settings.nav.hov", static_cast<std::uint64_t>(pspec.page)),
                                   (!active && hov) ? 1.0F : 0.0F,
                                   22.0F);
    if (!active && hov_t > 0.005F) {
      ctx.dl.rect(row, kNavR, th.sidebar_hover.with_alpha(hov_t));
    }

    const Color icon_col = active ? th.accent : lerp_color(th.muted, th.text, hov_t);
    const Color text_col = active ? th.selected_text : lerp_color(th.subtext, th.text, hov_t);
    ctx.dl.icon(pspec.icon, row.x + 13.0F, row.center_y(), 13.5F, icon_col);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   row.x + 28.0F,
                                   row.y,
                                   row.h,
                                   pspec.title,
                                   type::ui,
                                   text_col,
                                   active ? FontStyle::semibold : FontStyle::medium,
                                   std::max(40.0F, row.w - 34.0F),
                                   true);

    if (is_open) {
      ctx.add_hit(
          row,
          [&state, motion = ctx.motion, page = pspec.page]() {
            state.search_editor.clear();
            state.model_dropdown_open = false;
            if (state.active_page != page) {
              state.active_page = page;
              state.body_scroll.scroll_to(0.0F, true);
              if (motion != nullptr) {
                motion->snap_spring(kSettingsPageEnterId, 0.0F);
              }
            }
          },
          CursorKind::pointer);
    }
    ny += nav_row_h + 2.0F;
  }
  ctx.pop_clip();

  if (is_open && state.sidebar_scroll.can_scroll()) {
    ctx.register_scroll_region(nav_vp, &state.sidebar_scroll);
    draw_scrollbar(ctx, nav_vp, state.sidebar_scroll, kSettingsSidebarScrollId);
  }

  // Quiet footer hint in sidebar when vertical space permits
  if (show_footer) {
    const float foot_y = sidebar.y + sidebar.h - 26.0F;
    ctx.dl.divider(sidebar.x + 12.0F, foot_y - 8.0F, sidebar.w - 24.0F, th.line_soft, 1.0F);
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 sidebar.x + 14.0F,
                                 foot_y,
                                 sidebar.w - 28.0F,
                                 "Ctrl+, toggle · Esc close",
                                 type::meta,
                                 th.muted);
  }

  // Right content header (48px on compact sheets, 52px on standard)
  const float hdr_h = compact_h ? 46.0F : 52.0F;
  const float pad_x = sheet.w >= 720.0F ? 28.0F : 18.0F;
  const Rect hdr{content.x, content.y, content.w, hdr_h};
  const SettingsPageSpec& cur_spec = settings_page_spec(state.active_page);
  const std::string_view hdr_title = searching ? std::string_view{"Search results"} : cur_spec.title;
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 hdr.x + pad_x,
                                 hdr.y,
                                 hdr.h,
                                 hdr_title,
                                 type::title,
                                 th.text,
                                 FontStyle::semibold,
                                 std::max(60.0F, hdr.w - pad_x - 48.0F),
                                 true);

  const Rect close_btn{hdr.x + hdr.w - 40.0F, hdr.center_y() - 14.0F, 28.0F, 28.0F};
  draw_icon_button(
      ctx,
      close_btn,
      IconKind::close,
      [&state, on_close = cbs.on_close]() {
        state.model_dropdown_open = false;
        if (on_close) {
          on_close();
        }
      },
      "Close (Esc)",
      false,
      14.0F,
      8.0F,
      widget_id("settings.close"));
  ctx.dl.divider(hdr.x, hdr.y + hdr.h - 1.0F, hdr.w, th.line, 1.0F);

  // Scrollable content body with subtle spring settle on page switches
  const Rect body_vp{content.x, hdr.y + hdr.h, content.w, std::max(0.0F, content.h - hdr_h)};
  state.body_scroll.step(ctx.dt_sec);
  ctx.push_clip(body_vp);

  const float page_enter_t = std::clamp(ctx.spring(kSettingsPageEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float page_dy = (1.0F - page_enter_t) * 5.0F;
  const float body_base_op = ctx.dl.opacity();
  if (page_enter_t < 0.999F) {
    ctx.dl.set_opacity(body_base_op * (0.55F + 0.45F * page_enter_t));
  }

  const float col_x = body_vp.x + pad_x;
  const float col_w = std::max(180.0F, body_vp.w - pad_x * 2.0F - 10.0F);
  float y = body_vp.y + (compact_h ? 14.0F : 18.0F) + page_dy - state.body_scroll.scroll_y;
  const float start_y = y - page_dy;

  Rect model_anchor{};
  if (searching) {
    render_search_results(ctx, state, query, col_x, y, col_w);
  } else {
    switch (state.active_page) {
      case SettingsPage::appearance:
        render_page_appearance(ctx, state, cbs, col_x, y, col_w);
        break;
      case SettingsPage::chat:
        render_page_chat(ctx, state, md_cache, cbs, col_x, y, col_w);
        break;
      case SettingsPage::providers:
        render_page_providers(ctx, snap, state, col_x, y, col_w);
        break;
      case SettingsPage::models:
        render_page_models(ctx, snap, state, cbs, col_x, y, col_w, model_anchor);
        break;
      case SettingsPage::permissions:
        render_page_permissions(ctx, bridge, snap, state, col_x, y, col_w);
        break;
      case SettingsPage::memory:
        render_page_memory(ctx, bridge, snap, state, cbs, col_x, y, col_w);
        break;
      case SettingsPage::storage:
        render_page_storage(ctx, bridge, snap, state, col_x, y, col_w);
        break;
      case SettingsPage::shortcuts:
        render_page_shortcuts(ctx, state, col_x, y, col_w);
        break;
      case SettingsPage::about:
        render_page_about(ctx, snap, state, cbs, col_x, y, col_w);
        break;
    }
  }

  y += 24.0F;
  ctx.dl.set_opacity(body_base_op);
  ctx.pop_clip();

  state.body_scroll.set_bounds(y - start_y + 18.0F, body_vp.h);
  if (is_open) {
    ctx.register_scroll_region(body_vp, &state.body_scroll);
    draw_scrollbar(ctx, body_vp, state.body_scroll, kSettingsBodyScrollId);
  }

  // Deferred model select popover rendered cleanly above the scroll clip
  if (is_open && state.model_dropdown_open && !searching && state.active_page == SettingsPage::models &&
      model_anchor.w > 0.0F) {
    std::vector<std::string> models = snap.settings.available_models;
    if (models.empty()) {
      models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
    }
    if (!snap.settings.model_name.empty() && !std::ranges::contains(models, snap.settings.model_name)) {
      models.insert(models.begin(), snap.settings.model_name);
    }
    draw_select_popover(
        ctx,
        model_anchor,
        models,
        snap.settings.model_name,
        [cb = cbs.on_set_model_and_effort, eff = snap.settings.reasoning_effort, toast = ctx.on_show_toast](std::string picked) {
          if (cb) {
            cb(picked, eff);
          }
          if (toast) {
            toast(std::format("Model: {}", picked));
          }
        },
        [&state]() { state.model_dropdown_open = false; },
        kModelSelectId);
  }

  ctx.dl.set_opacity(prev_op);
}

}  // namespace orangutan::vkui
