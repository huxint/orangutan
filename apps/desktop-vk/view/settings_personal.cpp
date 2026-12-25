#include "view/settings_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <string_view>
#include <utility>

#include "doc/markdown_render.hpp"
#include "ui/widgets.hpp"

namespace orangutan::vkui::settings_detail {
namespace {

constexpr std::string_view kChatPreviewMarkdown =
    "### Streaming Typography, Math & Table Preview\n\n"
    "Inter 4.1 搭配 JetBrains Mono、STIX Two Math 与等宽数字 `tnum`：复杂度 $\\mathcal{O}(N \\log N)$，缓存命中 "
    "**99.7%**。\n\n"
    "$$\\hat{y} = \\sum_{i=1}^{n} w_i x_i + \\frac{1}{\\sqrt{2\\pi}\\,\\sigma} \\int_{-\\infty}^{x} e^{-t^2/2}\\,dt "
    "\\tag{1}$$\n\n"
    "| Target | P50 (ms) | P95 (ms) |\n"
    "| --- | ---: | ---: |\n"
    "| Vulkan UI | 1.18 | 1.84 |\n"
    "| HarfBuzz | 0.24 | 0.41 |\n\n"
    "```cpp\n"
    "auto budget = prefs.context_budget; // 200K..2M\n"
    "ctx.request_frame(FrameDemand::active);\n"
    "```";

[[nodiscard]] int zoom_to_index(float zoom) noexcept {
  const float snapped = snap_ui_zoom(zoom);
  for (std::size_t i = 0U; i < kZoomStops.size(); ++i) {
    if (std::abs(snapped - kZoomStops[i]) < 0.01F) {
      return static_cast<int>(i);
    }
  }
  return 1;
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

  const Color tile_bg = lerp_color(th.panel, th.hover, hov_t * 0.55F);
  const Color tile_border = th.accent.with_alpha(sel_t);
  ctx.dl.rect(tile, kOuterR, tile_bg, tile_border, sel_t > 0.01F ? 2.0F : 0.0F);

  const Rect win{tile.x + kInset, tile.y + kInset, std::max(8.0F, tile.w - kInset * 2.0F), tile.h - 30.0F};
  const Theme lt = light_theme();
  const Theme dt = dark_theme();

  auto draw_mini_desktop = [&ctx, &win](const Theme& pt) {
    ctx.dl.rect(win, kInnerR, pt.bg);
    const float sb_w = std::clamp(std::round(win.w * 0.28F), 16.0F, 36.0F);
    ctx.dl.rect(Rect{win.x + 4.0F, win.y + 4.5F, 5.0F, 5.0F}, 1.5F, kBrandOrange);
    ctx.dl.rect(Rect{win.x + 11.0F, win.y + 5.8F, std::max(4.0F, sb_w - 15.0F), 2.4F}, 1.0F, pt.text.with_alpha(0.65F));
    ctx.dl.rect(Rect{win.x + 3.5F, win.y + 13.0F, std::max(4.0F, sb_w - 7.0F), 8.0F},
                2.5F,
                pt.dark ? pt.panel : pt.surface);
    ctx.dl.rect(Rect{win.x + 5.0F, win.y + 24.5F, std::max(4.0F, sb_w * 0.56F), 2.0F},
                1.0F,
                pt.muted.with_alpha(0.55F));
    ctx.dl.rect(Rect{win.x + 5.0F, win.y + 30.0F, std::max(4.0F, sb_w * 0.44F), 2.0F},
                1.0F,
                pt.muted.with_alpha(0.42F));

    const float cx = win.x + sb_w + 1.0F;
    const float cw = std::max(8.0F, win.x + win.w - cx - 3.0F);
    const Rect sheet_mini{cx, win.y + 3.0F, cw, std::max(10.0F, win.h - 6.0F)};
    ctx.dl.rect(sheet_mini, 4.0F, pt.surface, pt.line_soft, 0.75F);
    ctx.dl.rect(Rect{sheet_mini.x + 4.0F, sheet_mini.y + 7.0F, std::max(4.0F, std::min(38.0F, cw - 12.0F)), 7.0F},
                3.0F,
                pt.panel);
    const float uw = std::max(4.0F, std::min(30.0F, cw - 12.0F));
    ctx.dl.rect(Rect{sheet_mini.x + cw - uw - 4.0F, sheet_mini.y + 17.5F, uw, 7.0F}, 3.0F, pt.bubble_user);
    ctx.dl.rect(Rect{sheet_mini.x + 4.0F, sheet_mini.y + sheet_mini.h - 10.0F, std::max(6.0F, cw - 8.0F), 6.5F},
                2.5F,
                pt.dark ? pt.panel : pt.surface,
                pt.line,
                0.75F);
  };

  if (mode == ThemeMode::system) {
    const float mid_x = win.x + std::round(win.w * 0.5F);
    ctx.push_clip(Rect{win.x, win.y, std::max(0.0F, mid_x - win.x), win.h});
    draw_mini_desktop(lt);
    ctx.pop_clip();
    ctx.push_clip(Rect{mid_x, win.y, std::max(0.0F, win.x + win.w - mid_x), win.h});
    draw_mini_desktop(dt);
    ctx.pop_clip();
  } else {
    const Theme& pt = (mode == ThemeMode::dark) ? dt : lt;
    draw_mini_desktop(pt);
  }

  const Rect foot{tile.x + 8.0F,
                  win.y + win.h + 2.0F,
                  std::max(16.0F, tile.w - 16.0F),
                  tile.y + tile.h - (win.y + win.h + 2.0F)};
  const IconKind ik =
      (mode == ThemeMode::dark) ? IconKind::moon : ((mode == ThemeMode::light) ? IconKind::sun : IconKind::sliders);
  ctx.dl.icon(ik, foot.x + 6.0F, foot.center_y(), 11.5F, lerp_color(th.muted, th.accent, sel_t));
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       foot.x + 16.0F,
                       foot.y,
                       foot.h,
                       label,
                       type::label,
                       selected ? th.text : th.subtext,
                       selected ? FontStyle::semibold : FontStyle::medium,
                       std::max(16.0F, foot.w - 30.0F),
                       true);

  const float check_cx = foot.x + foot.w - 6.5F;
  const float check_cy = foot.center_y();
  if (selected) {
    ctx.dl.circle(check_cx, check_cy, 6.0F, th.accent);
    ctx.dl.icon(IconKind::check, check_cx, check_cy, 8.0F, th.on_accent);
  } else {
    ctx.dl.circle(check_cx, check_cy, 5.5F, th.fill(1.2F + 0.5F * hov_t));
  }

  ctx.add_hit(tile, std::move(on_click), CursorKind::pointer);
}

}  // namespace

void render_page_appearance(UiCtx& ctx,
                            const SettingsSheetState& state,
                            const SettingsSheetCallbacks& cbs,
                            SettingsBodyCtx& bctx,
                            float x,
                            float& y,
                            float w) {
  const Theme& th = ctx.theme;
  const DesktopPreferences& prefs = cbs.prefs;

  note_setting_y(bctx, "theme", y);
  constexpr float kTileH = 90.0F;
  if (is_y_visible(bctx, y, y + 44.0F + kTileH)) {
    const float theme_hl = row_highlight_alpha(state, "theme");
    if (theme_hl > 0.01F) {
      ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 134.0F},
                  8.0F,
                  th.accent_soft.with_alpha(theme_hl * 0.85F),
                  th.accent_line.with_alpha(theme_hl * 0.7F),
                  1.0F);
    }
    draw_text(ctx.dl, ctx.atlas, x, y + 2.0F, "Theme", type::ui, th.text, FontStyle::medium);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       x,
                       y + 22.0F,
                       w,
                       "Follow your OS appearance or pin Light / Dark mode",
                       type::label,
                       th.muted);

    const float gap = w >= 420.0F ? 12.0F : 8.0F;
    const float tile_w = std::floor(std::min(168.0F, std::max(44.0F, (w - gap * 2.0F) / 3.0F)));
    const float tile_y = y + 44.0F;
    draw_theme_mode_tile(ctx,
                         Rect{x, tile_y, tile_w, kTileH},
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
                         Rect{x + tile_w + gap, tile_y, tile_w, kTileH},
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
                         Rect{x + (tile_w + gap) * 2.0F, tile_y, tile_w, kTileH},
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
  }
  y += 44.0F + kTileH + 18.0F;

  note_setting_y(bctx, "ui_zoom", y);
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

  note_setting_y(bctx, "reduce_motion", y);
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Reduce motion",
      "Snap springs immediately and disable streaming text reveal",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_reduce_motion](Rect r) {
        draw_toggle_row_switch(
            ctx,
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

  note_setting_y(bctx, "animate_companions", y);
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Companion animations",
      "Subtle idle breathing and blinks on Forest Companion avatars",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_animate_companions](Rect r) {
        draw_toggle_row_switch(
            ctx,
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
}

void render_page_chat(UiCtx& ctx,
                      const SettingsSheetState& state,
                      md::MarkdownCache& md_cache,
                      const SettingsSheetCallbacks& cbs,
                      SettingsBodyCtx& bctx,
                      float x,
                      float& y,
                      float w) {
  const Theme& th = ctx.theme;
  const DesktopPreferences& prefs = cbs.prefs;

  note_setting_y(bctx, "send_key", y);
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

  note_setting_y(bctx, "stream_reveal", y);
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

  note_setting_y(bctx, "code_line_numbers", y);
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Code line numbers",
      "Show right-aligned tabular line numbers inside fenced code blocks",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_code_line_numbers](Rect r) {
        draw_toggle_row_switch(
            ctx,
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

  note_setting_y(bctx, "collapse_long_code", y);
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Collapse long code blocks",
      "Fold fenced blocks exceeding 30 lines behind an expandable toggle",
      44.0F,
      [&ctx, &prefs, cb = cbs.on_set_collapse_long_code](Rect r) {
        draw_toggle_row_switch(
            ctx,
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

  note_setting_y(bctx, "message_details", y);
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

  y += 6.0F;
  draw_section_label(ctx, bctx, x, y, "Live rendering preview");
  md::MarkdownStyle style = md::MarkdownStyle::for_agent(th);
  style.code_line_numbers = prefs.code_line_numbers;
  style.collapse_long_code = prefs.collapse_long_code;
  style.upgraded_tables = true;
  style.paragraph_spacing = 7.0F;
  style.block_spacing = 9.0F;
  style.canvas_bg = th.panel;
  const float inner_w = std::max(80.0F, w - 28.0F);
  const md::Document& preview_doc = md_cache.get_or_parse(kChatPreviewMarkdown);
  md::FontAtlasMeasurer measurer{ctx.atlas};
  const md::DocLayout laid = md::layout_markdown(preview_doc, style, inner_w, measurer, md_cache.layout_cache());
  const Rect preview_card{x, y, w, laid.height + 20.0F};
  if (is_y_visible(bctx, preview_card.y, preview_card.bottom())) {
    draw_card(ctx, preview_card, 10.0F, false);
    static_cast<void>(md::paint_markdown(ctx,
                                         laid,
                                         style,
                                         preview_card.x + 14.0F,
                                         preview_card.y + 10.0F,
                                         md::PaintOptions{.doc_key = widget_id("settings.chat.preview_md")}));
  }
  y += preview_card.h + 10.0F;
}

}  // namespace orangutan::vkui::settings_detail
