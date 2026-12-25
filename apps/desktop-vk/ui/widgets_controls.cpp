#include "ui/widgets.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

[[nodiscard]] std::uint64_t segmented_control_id(Rect rect, std::span<const std::string_view> labels) noexcept {
  std::uint64_t hash = fallback_pos_id("segmented_control", rect.x, rect.y);
  for (const std::string_view lbl : labels) {
    for (const char ch : lbl) {
      hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
      hash *= 1099511628211ULL;
    }
    hash ^= 0x1FULL;
    hash *= 1099511628211ULL;
  }
  return hash == 0ULL ? 1ULL : hash;
}

}  // namespace

void draw_button(UiCtx& ctx,
                 Rect rect,
                 std::string_view label,
                 ButtonVariant variant,
                 std::function<void()> on_click,
                 std::optional<IconKind> icon,
                 bool enabled,
                 std::uint64_t id) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = enabled && ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;

  std::uint64_t base_id = id;
  if (base_id == 0ULL) {
    base_id = fallback_pos_id("button", rect.center_x(), rect.center_y());
    base_id = hash_mix(base_id, widget_id(label));
    base_id = hash_mix(base_id, static_cast<std::uint64_t>(variant));
    if (icon.has_value()) {
      base_id = hash_mix(base_id, static_cast<std::uint64_t>(*icon) + 1ULL);
    }
  }
  const float hover_t = enabled ? ctx.smooth(hash_mix(base_id, 1ULL), hovered ? 1.0F : 0.0F, 18.0F) : 0.0F;
  const float press_t = enabled ? ctx.smooth(hash_mix(base_id, 2ULL), pressed ? 1.0F : 0.0F, 28.0F) : 0.0F;
  const float active_t = std::max(hover_t, press_t);

  Color bg{0.0F, 0.0F, 0.0F, 0.0F};
  Color border{0.0F, 0.0F, 0.0F, 0.0F};
  Color fg = th.text;
  float border_w = 0.0F;
  FontStyle style = FontStyle::medium;

  switch (variant) {
    case ButtonVariant::primary: {
      if (!enabled) {
        bg = th.fill(1.15F);
        fg = th.muted;
        style = FontStyle::medium;
      } else {
        const Color bg_hover = lerp_color(th.accent, th.accent_hover, hover_t);
        const Color bg_press = lerp_color(th.accent_hover, th.text, 0.10F);
        bg = lerp_color(bg_hover, bg_press, press_t);
        fg = th.on_accent;
        style = FontStyle::semibold;
      }
      break;
    }

    case ButtonVariant::secondary:
      bg = th.fill(1.20F + 0.75F * hover_t + 0.50F * press_t);
      fg = th.text;
      style = FontStyle::medium;
      break;

    case ButtonVariant::ghost:
      bg = th.fill(1.10F * hover_t + 0.55F * press_t);
      fg = lerp_color(th.subtext, th.text, active_t);
      style = FontStyle::medium;
      break;

    case ButtonVariant::danger: {
      const Color bg_hover = lerp_color(th.red_soft, th.red, hover_t);
      const Color bg_press = lerp_color(th.red, th.text, 0.12F);
      bg = lerp_color(bg_hover, bg_press, press_t);
      fg = lerp_color(th.red, th.on_accent, active_t);
      style = FontStyle::semibold;
      break;
    }

    case ButtonVariant::subtle:
      bg = th.fill(0.95F + 0.70F * hover_t + 0.45F * press_t);
      fg = th.text;
      style = FontStyle::medium;
      break;
  }

  const float inset_px = 0.5F * press_t;
  const Rect draw_rect = inset_px > 0.01F ? rect.inset(inset_px, inset_px) : rect;
  const float radius = std::min(8.0F, draw_rect.h * 0.5F);
  const float prev_opacity = ctx.dl.opacity();
  const bool dim_disabled = (!enabled && variant != ButtonVariant::primary);
  if (dim_disabled) {
    ctx.dl.set_opacity(prev_opacity * 0.45F);
  }

  if (bg.a > 0.005F || border_w > 0.0F) {
    ctx.dl.rect(draw_rect, radius, bg, border, border_w);
  }

  const float font_size = rect.h <= 28.0F ? type::label : type::ui;
  const float icon_size = rect.h <= 28.0F ? 13.0F : 14.5F;
  const float pad_x = label.empty() ? 0.0F : 10.0F;
  const float gap = (!label.empty() && icon.has_value()) ? 6.0F : 0.0F;
  const float icon_w = icon.has_value() ? icon_size : 0.0F;
  const float max_content_w = std::max(0.0F, draw_rect.w - pad_x * 2.0F);
  const float text_w = label.empty() ? 0.0F
                                     : std::min(ctx.atlas.measure_text(label, font_size, style),
                                                std::max(0.0F, max_content_w - icon_w - gap));
  const float group_w = icon_w + gap + text_w;
  float x = draw_rect.x + std::max(pad_x, (draw_rect.w - group_w) * 0.5F);

  if (icon.has_value()) {
    ctx.dl.icon(*icon, x + icon_size * 0.5F, draw_rect.center_y(), icon_size, fg);
    x += icon_size + gap;
  }
  if (!label.empty() && max_content_w > icon_w + gap) {
    const float avail_text_w = std::max(0.0F, draw_rect.x + draw_rect.w - pad_x - x);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         x,
                         draw_rect.y,
                         draw_rect.h,
                         label,
                         font_size,
                         fg,
                         style,
                         avail_text_w,
                         true);
  }

  if (dim_disabled) {
    ctx.dl.set_opacity(prev_opacity);
  }
  if (enabled) {
    ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
  }
}

void draw_icon_button(UiCtx& ctx,
                      Rect rect,
                      IconKind icon,
                      std::function<void()> on_click,
                      std::string_view tooltip,
                      bool active,
                      float icon_size,
                      float radius,
                      std::uint64_t id,
                      IconButtonVariant variant) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;

  std::uint64_t base_id = id;
  if (base_id == 0ULL) {
    base_id = fallback_pos_id("icon_btn", rect.center_x(), rect.center_y());
    base_id = hash_mix(base_id, static_cast<std::uint64_t>(icon) + 1ULL);
    if (!tooltip.empty()) {
      base_id = hash_mix(base_id, widget_id(tooltip));
    }
  }
  const float hover_t = ctx.smooth(hash_mix(base_id, 1ULL), hovered ? 1.0F : 0.0F, 20.0F);
  const float press_t = ctx.smooth(hash_mix(base_id, 2ULL), pressed ? 1.0F : 0.0F, 28.0F);
  const float active_t = ctx.smooth(hash_mix(base_id, 3ULL), active ? 1.0F : 0.0F, 20.0F);

  const float inset_px = 0.5F * press_t;
  const Rect draw_rect = inset_px > 0.01F ? rect.inset(inset_px, inset_px) : rect;
  const float r = (variant == IconButtonVariant::pill) ? (std::min(draw_rect.w, draw_rect.h) * 0.5F)
                                                       : std::min(radius, std::min(draw_rect.w, draw_rect.h) * 0.5F);

  const Color inactive_bg = (variant == IconButtonVariant::subtle) ? th.fill(1.05F + 0.75F * hover_t + 0.45F * press_t)
                                                                   : th.fill(1.25F * hover_t + 0.60F * press_t);
  const Color active_bg = th.accent.with_alpha((th.dark ? 0.18F : 0.12F) + 0.06F * press_t);
  const Color bg = lerp_color(inactive_bg, active_bg, active_t);

  if (bg.a > 0.005F) {
    ctx.dl.rect(draw_rect, r, bg);
  }

  const Color idle_fg = lerp_color(th.subtext, th.text, std::max(hover_t, press_t));
  const Color fg = lerp_color(idle_fg, th.accent, active_t);
  const float drawn_icon_size = icon_size * (1.0F - 0.055F * press_t);
  ctx.dl.icon(icon, draw_rect.center_x(), draw_rect.center_y(), drawn_icon_size, fg);

  if (hovered && !tooltip.empty()) {
    ctx.set_tooltip(rect, std::string{tooltip});
  }
  ctx.add_hit(rect, std::move(on_click), CursorKind::pointer);
}

void draw_segmented_control(UiCtx& ctx,
                            Rect rect,
                            std::span<const std::string_view> labels,
                            int active_idx,
                            std::function<void(int)> on_change,
                            float font_size,
                            std::uint64_t id) {
  if (labels.empty() || rect.w <= 8.0F || rect.h <= 8.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float track_r = std::min(rect.h * 0.5F, kRadiusPill);
  ctx.dl.rect(rect,
              track_r,
              th.dark ? th.panel : th.fill(0.95F),
              th.dark ? th.line_soft : Color{0.0F, 0.0F, 0.0F, 0.0F},
              th.dark ? 1.0F : 0.0F);

  constexpr float kPad = 3.0F;
  const float inner_x = rect.x + kPad;
  const float inner_w = std::max(1.0F, rect.w - kPad * 2.0F);
  const float inner_h = std::max(1.0F, rect.h - kPad * 2.0F);
  const float seg_r = std::min(inner_h * 0.5F, concentric_radius(track_r, kPad));
  const std::uint64_t base_id = (id != 0ULL) ? id : segmented_control_id(rect, labels);

  constexpr std::size_t kStackCap = 12U;
  std::array<float, kStackCap> stack_weights{};
  std::array<Rect, kStackCap> stack_rects{};
  std::array<float, kStackCap> stack_hover_ts{};
  std::vector<float> heap_weights;
  std::vector<Rect> heap_rects;
  std::vector<float> heap_hover_ts;

  const std::size_t n = labels.size();
  std::span<float> weights;
  std::span<Rect> seg_rects;
  std::span<float> hover_ts;
  if (n <= kStackCap) {
    weights = std::span<float>{stack_weights.data(), n};
    seg_rects = std::span<Rect>{stack_rects.data(), n};
    hover_ts = std::span<float>{stack_hover_ts.data(), n};
  } else {
    heap_weights.resize(n);
    heap_rects.resize(n);
    heap_hover_ts.resize(n);
    weights = heap_weights;
    seg_rects = heap_rects;
    hover_ts = heap_hover_ts;
  }

  float weight_sum = 0.0F;
  for (std::size_t i = 0; i < n; ++i) {
    const float tw = ctx.atlas.measure_text(labels[i], font_size, FontStyle::semibold);
    weights[i] = tw + 14.0F;
    weight_sum += weights[i];
  }
  if (weight_sum <= 0.0F) {
    weight_sum = 1.0F;
  }

  float x = inner_x;
  for (std::size_t i = 0; i < n; ++i) {
    const float seg_w =
        (i + 1U == n) ? std::max(1.0F, rect.x + rect.w - kPad - x) : (inner_w * (weights[i] / weight_sum));
    seg_rects[i] = Rect{x, rect.y + kPad, seg_w, inner_h};
    x += seg_w;
  }

  // Pass 1: Animated hover fills behind the sliding active pill.
  for (std::size_t i = 0; i < n; ++i) {
    const bool is_active = (static_cast<int>(i) == active_idx);
    const bool hovered = ctx.is_hovered(seg_rects[i]);
    const float hover_t = ctx.smooth(hash_mix(base_id, 100ULL + i), (!is_active && hovered) ? 1.0F : 0.0F, 18.0F);
    hover_ts[i] = hover_t;
    if (hover_t > 0.005F) {
      ctx.dl.rect(seg_rects[i], seg_r, th.hover.with_alpha(0.65F * hover_t));
    }
  }

  // Pass 2: Spring-gliding active pill in track-local normalized coordinates (stays locked during resizes).
  if (active_idx >= 0 && static_cast<std::size_t>(active_idx) < n) {
    const Rect& target_seg = seg_rects[static_cast<std::size_t>(active_idx)];
    const float target_norm_x = (target_seg.x - inner_x) / inner_w;
    const float target_norm_w = target_seg.w / inner_w;
    const float spring_norm_x = ctx.spring(hash_mix(base_id, 1ULL), target_norm_x, kSpringSnappy);
    const float spring_norm_w = ctx.spring(hash_mix(base_id, 2ULL), target_norm_w, kSpringSnappy);

    const float pill_w = std::clamp(spring_norm_w * inner_w, 4.0F, std::max(4.0F, rect.w - 3.0F));
    const float min_pill_x = rect.x + 1.5F;
    const float max_pill_x = std::max(min_pill_x, rect.x + rect.w - 1.5F - pill_w);
    const float pill_x = std::clamp(inner_x + spring_norm_x * inner_w, min_pill_x, max_pill_x);
    const Rect pill_rect{pill_x, rect.y + kPad, pill_w, inner_h};

    ctx.dl.shadow(pill_rect, seg_r, 4.0F, 1.0F, th.shadow.with_alpha(th.dark ? 0.30F : 0.07F));
    ctx.dl.rect(pill_rect,
                seg_r,
                th.dark ? th.raised : th.surface,
                th.dark ? th.line_strong.with_alpha(0.55F) : th.surface_edge(1.1F),
                1.0F);
  }

  // Pass 3: Text labels (centered using rendered style width) and hit targets above the sliding pill.
  for (std::size_t i = 0; i < n; ++i) {
    const int idx = static_cast<int>(i);
    const Rect& seg_rect = seg_rects[i];
    const bool is_active = (idx == active_idx);
    const float active_t = ctx.smooth(hash_mix(base_id, 200ULL + i), is_active ? 1.0F : 0.0F, 20.0F);
    const FontStyle style = is_active ? FontStyle::semibold : FontStyle::medium;
    const Color fg = lerp_color(th.subtext, th.text, std::clamp(std::max(active_t, hover_ts[i]), 0.0F, 1.0F));
    const float avail_w = std::max(0.0F, seg_rect.w - 8.0F);
    const float render_tw = is_active ? (weights[i] - 14.0F) : ctx.atlas.measure_text(labels[i], font_size, style);
    const float drawn_w = std::min(render_tw, avail_w);
    const float tx = seg_rect.x + std::max(4.0F, (seg_rect.w - drawn_w) * 0.5F);
    draw_text_centered_y(ctx.dl, ctx.atlas, tx, seg_rect.y, seg_rect.h, labels[i], font_size, fg, style, avail_w, true);

    ctx.add_hit(
        seg_rect,
        [cb = on_change, idx]() {
          if (cb) {
            cb(idx);
          }
        },
        CursorKind::pointer);
  }
}

void draw_toggle_row_switch(UiCtx& ctx,
                            float cx,
                            float cy,
                            bool on,
                            std::function<void(bool)> on_toggle,
                            std::uint64_t id) {
  constexpr float kSwitchW = 36.0F;
  constexpr float kSwitchH = 20.0F;
  const Rect track{cx - kSwitchW * 0.5F, cy - kSwitchH * 0.5F, kSwitchW, kSwitchH};
  const Rect hit = track.expanded(3.0F, 4.0F);
  const bool hovered = ctx.is_hovered(hit);
  const bool pressed = hovered && ctx.mouse_down;

  const std::uint64_t base_id = (id != 0ULL) ? id : fallback_pos_id("toggle_switch", cx, cy);
  const float knob_spring = ctx.spring(base_id, on ? 1.0F : 0.0F, kSpringSnappy);
  const float knob_t = std::clamp(knob_spring, 0.0F, 1.0F);
  const float hover_t = ctx.smooth(hash_mix(base_id, 1ULL), hovered ? 1.0F : 0.0F, 18.0F);
  const float press_t = ctx.smooth(hash_mix(base_id, 2ULL), pressed ? 1.0F : 0.0F, 28.0F);

  const Theme& th = ctx.theme;
  const Color active_base = th.dark ? lerp_color(th.green, th.green_soft, 0.30F) : th.accent;
  const Color active_hover = th.dark ? lerp_color(th.green, th.green_soft, 0.18F) : th.accent_hover;
  if (hover_t > 0.005F) {
    const Color halo = lerp_color(th.line_strong, active_base, knob_t).with_alpha((th.dark ? 0.24F : 0.16F) * hover_t);
    ctx.dl.rect(track.expanded(2.0F, 2.0F), (kSwitchH + 4.0F) * 0.5F, halo);
  }

  const Color on_col = lerp_color(active_base, active_hover, hover_t);
  const Color off_col = lerp_color(th.toggle_off, lerp_color(th.toggle_off, th.muted, 0.22F), hover_t);
  const Color knob_col = hex(0xFFFFFF);
  const Rect draw_track = press_t > 0.01F ? track.inset(0.35F * press_t, 0.35F * press_t) : track;
  ctx.dl.toggle_switch(draw_track, on, on_col, off_col, knob_col, knob_t);

  ctx.add_hit(
      hit,
      [cb = std::move(on_toggle), next = !on]() {
        if (cb) {
          cb(next);
        }
      },
      CursorKind::pointer);
}

float draw_badge(UiCtx& ctx,
                 float x,
                 float y,
                 std::string_view text,
                 Color bg,
                 Color fg,
                 float font_size,
                 std::optional<Color> border) {
  constexpr float kPadX = 8.0F;
  const float tw = ctx.atlas.measure_text(text, font_size, FontStyle::medium);
  const float w = std::ceil(tw + kPadX * 2.0F);
  const float h = std::round(font_size * 1.82F);
  const Rect pill_rect{x, y, w, h};
  ctx.dl.pill(pill_rect, bg, border.value_or(Color{0.0F, 0.0F, 0.0F, 0.0F}), border.has_value() ? 1.0F : 0.0F);
  draw_text_centered_y(ctx.dl, ctx.atlas, x + (w - tw) * 0.5F, y, h, text, font_size, fg, FontStyle::medium);
  return w;
}

float draw_unread_pill(UiCtx& ctx, float right_x, float center_y, int count) {
  if (count <= 0) {
    return 0.0F;
  }
  std::array<char, 16> num_buf{};
  std::string_view label = "99+";
  if (count <= 99) {
    const auto [ptr, ec] = std::to_chars(num_buf.data(), num_buf.data() + num_buf.size(), count);
    if (ec == std::errc{}) {
      label = std::string_view{num_buf.data(), static_cast<std::size_t>(ptr - num_buf.data())};
    }
  }
  constexpr float kFontSize = type::meta;
  constexpr float kHeight = 18.0F;
  const float tw = ctx.atlas.measure_text(label, kFontSize, FontStyle::semibold);
  const float w = std::max(kHeight, std::ceil(tw + 11.0F));
  const Rect pill_rect{right_x - w, center_y - kHeight * 0.5F, w, kHeight};
  ctx.dl.pill(pill_rect, hex(0x2563EB));
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       pill_rect.x + (w - tw) * 0.5F,
                       pill_rect.y,
                       pill_rect.h,
                       label,
                       kFontSize,
                       hex(0xFFFFFF),
                       FontStyle::semibold);
  return w;
}

float measure_kbd_chip(UiCtx& ctx, std::string_view label) {
  if (label.empty()) {
    return 0.0F;
  }
  const float tw = ctx.atlas.measure_text(label, type::meta, FontStyle::mono);
  return std::max(22.0F, std::ceil(tw + 11.0F));
}

float draw_kbd_chip(UiCtx& ctx, float right_x, float center_y, std::string_view label) {
  if (label.empty()) {
    return 0.0F;
  }
  const Theme& th = ctx.theme;
  constexpr float kH = 19.0F;
  const float tw = ctx.atlas.measure_text(label, type::meta, FontStyle::mono);
  const float w = std::max(22.0F, std::ceil(tw + 11.0F));
  const Rect cap{std::round(right_x - w), std::round(center_y - kH * 0.5F), w, kH};
  ctx.dl.rect(cap, 5.0F, th.fill(1.15F));
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       cap.x + (cap.w - tw) * 0.5F,
                       cap.y,
                       cap.h,
                       label,
                       type::meta,
                       th.muted,
                       FontStyle::mono);
  return w;
}

void draw_keycap_combo(UiCtx& ctx, float right_x, float center_y, std::span<const std::string_view> keys) {
  if (keys.empty()) {
    return;
  }
  const Theme& th = ctx.theme;
  constexpr float kCapH = 24.0F;
  constexpr float kFontPt = type::meta;
  constexpr float kPlusW = 14.0F;
  const float plus_tw = keys.size() > 1U ? ctx.atlas.measure_text("+", type::meta, FontStyle::regular) : 0.0F;

  float cursor_right = right_x;
  for (std::size_t rev = keys.size(); rev > 0U; --rev) {
    const std::string_view key = keys[rev - 1U];
    const float tw = ctx.atlas.measure_text(key, kFontPt, FontStyle::mono);
    const float cap_w = std::max(26.0F, std::ceil(tw + 14.0F));
    const Rect cap{cursor_right - cap_w, center_y - kCapH * 0.5F, cap_w, kCapH};

    ctx.dl.rect(cap, 5.5F, th.fill(1.25F));
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         cap.x + (cap.w - tw) * 0.5F,
                         cap.y,
                         cap.h,
                         key,
                         kFontPt,
                         th.text,
                         FontStyle::mono);

    cursor_right -= cap_w;
    if (rev > 1U) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           cursor_right - kPlusW + (kPlusW - plus_tw) * 0.5F,
                           center_y - kCapH * 0.5F,
                           kCapH,
                           "+",
                           type::meta,
                           th.muted,
                           FontStyle::regular);
      cursor_right -= kPlusW;
    }
  }
}

void draw_log_slider(UiCtx& ctx,
                     Rect rect,
                     std::uint64_t id,
                     std::span<const std::uint64_t> stops,
                     std::uint64_t current_value,
                     std::function<void(std::uint64_t)> on_change) {
  if (rect.w <= 24.0F || rect.h <= 12.0F || stops.empty()) {
    return;
  }
  const Theme& th = ctx.theme;
  const std::uint64_t slider_id = (id != 0ULL) ? id : fallback_pos_id("log_slider", rect.x, rect.y);
  constexpr float kThumbR = 7.0F;
  constexpr float kTrackH = 4.0F;
  const float track_x = rect.x + kThumbR;
  const float track_w = std::max(8.0F, rect.w - kThumbR * 2.0F);
  const float cy = rect.center_y();

  const double min_log = std::log2(static_cast<double>(std::max<std::uint64_t>(1U, stops.front())));
  const double max_log = std::log2(static_cast<double>(std::max<std::uint64_t>(1U, stops.back())));
  const double span_log = std::max(0.001, max_log - min_log);

  auto norm_for = [min_log, span_log](std::uint64_t v) noexcept -> float {
    const double lv = std::log2(static_cast<double>(std::max<std::uint64_t>(1U, v)));
    return static_cast<float>(std::clamp((lv - min_log) / span_log, 0.0, 1.0));
  };

  auto nearest_stop = [stops, min_log, span_log](float u) noexcept -> std::uint64_t {
    const double target_log = min_log + static_cast<double>(std::clamp(u, 0.0F, 1.0F)) * span_log;
    const auto it = std::ranges::min_element(stops, {}, [target_log](std::uint64_t s) noexcept {
      return std::abs(std::log2(static_cast<double>(std::max<std::uint64_t>(1U, s))) - target_log);
    });
    return it != stops.end() ? *it : stops.front();
  };

  const bool hovered = ctx.is_hovered(rect);
  bool dragging = (ctx.active_drag_id == slider_id);
  if (ctx.can_begin_drag() && hovered) {
    ctx.active_drag_id = slider_id;
    dragging = true;
  }
  if (dragging) {
    if (ctx.mouse_down) {
      ctx.desired_cursor = CursorKind::pointer;
      ctx.request_frame(FrameDemand::active);
      const float u = std::clamp((ctx.mouse_x - track_x) / track_w, 0.0F, 1.0F);
      const std::uint64_t picked = nearest_stop(u);
      if (picked != current_value) {
        current_value = picked;
        if (on_change) {
          on_change(picked);
        }
      }
    } else {
      ctx.active_drag_id = 0ULL;
      dragging = false;
    }
  }

  const float target_t = norm_for(current_value);
  const float anim_t = std::clamp(ctx.spring(widget_id("slider.t", slider_id), target_t, kSpringCrisp), 0.0F, 1.0F);
  const float thumb_x = track_x + track_w * anim_t;

  ctx.dl.rect(Rect{track_x, cy - kTrackH * 0.5F, track_w, kTrackH}, kTrackH * 0.5F, th.fill(1.4F));
  if (thumb_x > track_x + 1.0F) {
    ctx.dl.rect(Rect{track_x, cy - kTrackH * 0.5F, thumb_x - track_x, kTrackH}, kTrackH * 0.5F, th.accent);
  }

  for (const std::uint64_t s : stops) {
    const float sx = track_x + track_w * norm_for(s);
    const Color tick_col = (sx <= thumb_x) ? th.on_accent.with_alpha(0.55F) : th.line_strong;
    ctx.dl.circle(sx, cy, 1.5F, tick_col);
  }

  const float active_t = ctx.smooth(widget_id("slider.act", slider_id), (hovered || dragging) ? 1.0F : 0.0F, 20.0F);
  if (active_t > 0.01F) {
    ctx.dl.circle(thumb_x, cy, kThumbR + 3.5F * active_t, th.accent.with_alpha(0.18F * active_t));
  }
  ctx.dl.circle(thumb_x, cy, kThumbR, th.surface, th.accent, 2.0F);

  ctx.add_hit(rect, {}, CursorKind::pointer);
}

void draw_select_button(UiCtx& ctx,
                        Rect rect,
                        std::string_view value_label,
                        bool open,
                        std::function<void()> on_toggle,
                        std::uint64_t id) {
  if (rect.w <= 24.0F || rect.h <= 16.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const std::uint64_t sel_id = (id != 0ULL) ? id : fallback_pos_id("select_btn", rect.x, rect.y);
  const bool hovered = ctx.is_hovered(rect);
  const float hover_t = ctx.smooth(widget_id("sel.hov", sel_id), hovered ? 1.0F : 0.0F, 18.0F);
  const float open_t = ctx.smooth(widget_id("sel.open", sel_id), open ? 1.0F : 0.0F, 20.0F);

  const Color bg = th.fill(1.10F + 0.70F * hover_t + 0.45F * open_t);
  const Color ring = th.accent.with_alpha(0.50F * open_t);
  ctx.dl.rect(rect, std::min(rect.h * 0.5F, 9.0F), bg, ring, open_t > 0.01F ? 1.25F : 0.0F);

  const float max_text_w = std::max(24.0F, rect.w - 30.0F);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       rect.x + 10.0F,
                       rect.y,
                       rect.h,
                       value_label,
                       type::ui,
                       th.text,
                       FontStyle::medium,
                       max_text_w,
                       true);
  ctx.dl.icon(IconKind::chevron_down,
              rect.x + rect.w - 13.0F,
              rect.center_y(),
              11.5F,
              lerp_color(th.muted, th.accent, open_t));
  ctx.add_hit(rect, std::move(on_toggle), CursorKind::pointer);
}

}  // namespace orangutan::vkui
