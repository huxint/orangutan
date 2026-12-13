#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace {

constexpr float kPi = 3.14159265F;

[[nodiscard]] Color status_color(const Theme& theme, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return theme.green;
    case AgentOnlineStatus::working:
      return theme.accent;
    case AgentOnlineStatus::waiting:
      return theme.amber;
    case AgentOnlineStatus::idle:
      return theme.muted;
  }
  return theme.muted;
}

[[nodiscard]] std::size_t find_caret_line(const std::vector<WrappedLine>& lines, std::size_t caret_byte) noexcept {
  if (lines.empty()) {
    return 0;
  }
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const bool next_starts_here = (i + 1 < lines.size() && caret_byte >= lines[i + 1].byte_start);
    if (caret_byte >= lines[i].byte_start && caret_byte <= lines[i].byte_end && !next_starts_here) {
      return i;
    }
  }
  return lines.size() - 1U;
}

}  // namespace

// ---------------------------------------------------------------------------
// ScrollState
// ---------------------------------------------------------------------------

void ScrollState::set_bounds(float content_height, float viewport_height) noexcept {
  const float next_max = std::max(0.0F, content_height - viewport_height);
  const bool settled = std::abs(target_y - scroll_y) < 1.0F;
  max_y = next_max;
  if (pinned_to_bottom) {
    target_y = max_y;
    if (settled) {
      scroll_y = max_y;
    }
  } else {
    target_y = std::clamp(target_y, 0.0F, max_y);
    scroll_y = std::clamp(scroll_y, 0.0F, max_y);
  }
}

void ScrollState::scroll_by(float delta_y) noexcept {
  target_y = std::clamp(target_y + delta_y, 0.0F, max_y);
  if (delta_y < -0.5F) {
    pinned_to_bottom = false;
  } else if (max_y > 0.5F && target_y >= max_y - 4.0F) {
    pinned_to_bottom = true;
  }
}

void ScrollState::scroll_to(float y, bool immediate) noexcept {
  target_y = std::clamp(y, 0.0F, max_y);
  if (immediate) {
    scroll_y = target_y;
  }
  pinned_to_bottom = (max_y > 0.5F && target_y >= max_y - 4.0F);
}

void ScrollState::scroll_to_bottom(bool immediate) noexcept {
  pinned_to_bottom = true;
  target_y = max_y;
  if (immediate) {
    scroll_y = max_y;
  }
}

void ScrollState::step(float dt_sec) noexcept {
  const float dt = std::clamp(dt_sec, 0.0F, 0.1F);
  const float alpha = 1.0F - std::exp(-dt * 18.0F);
  scroll_y += (target_y - scroll_y) * alpha;
  if (std::abs(target_y - scroll_y) < 0.25F) {
    scroll_y = target_y;
  }
  scroll_y = std::clamp(scroll_y, 0.0F, max_y);
}

bool ScrollState::is_at_bottom(float tolerance) const noexcept {
  return max_y <= 0.5F || scroll_y >= max_y - tolerance;
}

// ---------------------------------------------------------------------------
// UiCtx
// ---------------------------------------------------------------------------

void UiCtx::push_clip(Rect r) {
  clip_stack.push_back(intersect_rect(current_clip(), r));
  dl.push_clip(r);
}

void UiCtx::pop_clip() {
  if (!clip_stack.empty()) {
    clip_stack.pop_back();
  }
  dl.pop_clip();
}

Rect UiCtx::current_clip() const noexcept {
  return clip_stack.empty() ? Rect{0.0F, 0.0F, logical_w, logical_h} : clip_stack.back();
}

bool UiCtx::is_hovered(Rect r) const noexcept {
  const Rect clipped = intersect_rect(r, current_clip());
  return clipped.w > 0.0F && clipped.h > 0.0F && clipped.contains(mouse_x, mouse_y);
}

void UiCtx::add_hit(Rect r, std::function<void()> on_click, CursorKind cursor) {
  const Rect clipped = intersect_rect(r, current_clip());
  if (clipped.w <= 0.0F || clipped.h <= 0.0F) {
    return;
  }
  hits.push_back(HitTarget{
      .rect = clipped,
      .on_click = std::move(on_click),
      .cursor = cursor,
  });
  if (active_drag_id == 0ULL && clipped.contains(mouse_x, mouse_y)) {
    desired_cursor = cursor;
  }
}

bool UiCtx::dispatch_click(float x, float y) {
  for (auto& hit : std::views::reverse(hits)) {
    if (hit.rect.contains(x, y)) {
      if (hit.on_click) {
        hit.on_click();
      }
      return true;
    }
  }
  return false;
}

void UiCtx::register_scroll_region(Rect viewport, float* scroll_y, float max_scroll) {
  if (scroll_y == nullptr) {
    return;
  }
  const Rect clipped = intersect_rect(viewport, current_clip());
  if (clipped.w <= 0.0F || clipped.h <= 0.0F) {
    return;
  }
  scroll_regions.push_back(ScrollRegion{
      .viewport = clipped,
      .raw_scroll_y = scroll_y,
      .raw_max_scroll = std::max(0.0F, max_scroll),
      .state = nullptr,
  });
}

void UiCtx::register_scroll_region(Rect viewport, ScrollState* state) {
  if (state == nullptr) {
    return;
  }
  const Rect clipped = intersect_rect(viewport, current_clip());
  if (clipped.w <= 0.0F || clipped.h <= 0.0F) {
    return;
  }
  scroll_regions.push_back(ScrollRegion{
      .viewport = clipped,
      .raw_scroll_y = nullptr,
      .raw_max_scroll = 0.0F,
      .state = state,
  });
}

bool UiCtx::dispatch_wheel(float x, float y, float delta_y, float step_px) {
  if (std::abs(delta_y) < 1e-4F) {
    return false;
  }
  for (auto& region : std::views::reverse(scroll_regions)) {
    if (!region.viewport.contains(x, y)) {
      continue;
    }
    if (region.state != nullptr) {
      if (!region.state->can_scroll()) {
        continue;
      }
      region.state->scroll_by(-delta_y * step_px);
      return true;
    }
    if (region.raw_scroll_y != nullptr) {
      if (region.raw_max_scroll <= 0.5F) {
        continue;
      }
      *region.raw_scroll_y = std::clamp(*region.raw_scroll_y - delta_y * step_px, 0.0F, region.raw_max_scroll);
      return true;
    }
  }
  return false;
}

bool UiCtx::dispatch_wheel(float step_px) {
  return dispatch_wheel(mouse_x, mouse_y, wheel_dy, step_px);
}

void UiCtx::set_tooltip(Rect anchor, std::string text) {
  if (!text.empty()) {
    pending_tooltip = TooltipRequest{.anchor = anchor, .text = std::move(text)};
  }
}

void UiCtx::show_toast(std::string text, float duration_sec) {
  if (on_show_toast) {
    on_show_toast(text);
  }
  toast_text = std::move(text);
  toast_timer = std::max(duration_sec, 0.5F);
}

void UiCtx::copy_text(std::string_view text) {
  if (on_copy_text) {
    on_copy_text(text);
  }
}

void UiCtx::open_url(std::string_view url) {
  if (on_open_url) {
    on_open_url(url);
  }
}

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------

void draw_scrollbar(UiCtx& ctx, Rect viewport, ScrollState& state, std::uint64_t id) {
  if (!state.can_scroll() || viewport.w <= 14.0F || viewport.h <= 24.0F) {
    if (ctx.active_drag_id == id) {
      ctx.active_drag_id = 0ULL;
    }
    return;
  }

  constexpr float kMarginY = 6.0F;
  constexpr float kHitWidth = 12.0F;
  const float track_y = viewport.y + kMarginY;
  const float track_h = std::max(28.0F, viewport.h - kMarginY * 2.0F);
  const float content_h = viewport.h + state.max_y;
  const float thumb_h = std::clamp((viewport.h / content_h) * track_h, 28.0F, track_h);
  const float travel = std::max(1.0F, track_h - thumb_h);

  const Rect hit_rect{viewport.x + viewport.w - kHitWidth, track_y, kHitWidth, track_h};
  const bool hovered = ctx.is_hovered(hit_rect);
  bool dragging = (ctx.active_drag_id == id);

  if (dragging) {
    if (ctx.mouse_down) {
      const float dy = ctx.mouse_y - ctx.drag_anchor_y;
      const float next_scroll = std::clamp(ctx.drag_initial_scroll + (dy / travel) * state.max_y, 0.0F, state.max_y);
      state.target_y = next_scroll;
      state.scroll_y = next_scroll;
      state.pinned_to_bottom = state.is_at_bottom(4.0F);
      ctx.desired_cursor = CursorKind::pointer;
    } else {
      ctx.active_drag_id = 0ULL;
      dragging = false;
    }
  } else if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
    const float current_t = std::clamp(state.scroll_y / state.max_y, 0.0F, 1.0F);
    const float current_thumb_y = track_y + current_t * travel;
    if (ctx.mouse_y < current_thumb_y || ctx.mouse_y > current_thumb_y + thumb_h) {
      const float target_t = std::clamp((ctx.mouse_y - track_y - thumb_h * 0.5F) / travel, 0.0F, 1.0F);
      state.scroll_to(target_t * state.max_y, true);
    }
    ctx.active_drag_id = id;
    ctx.drag_anchor_y = ctx.mouse_y;
    ctx.drag_initial_scroll = state.scroll_y;
    ctx.desired_cursor = CursorKind::pointer;
    dragging = true;
  }

  const float target_alpha = (hovered || dragging) ? 1.0F : 0.0F;
  const float smooth = 1.0F - std::exp(-std::clamp(ctx.dt_sec, 0.0F, 0.1F) * 16.0F);
  state.hover_alpha += (target_alpha - state.hover_alpha) * smooth;

  const float thumb_w = 4.0F + state.hover_alpha * 2.5F;
  const float ratio = std::clamp(state.scroll_y / state.max_y, 0.0F, 1.0F);
  const float thumb_y = track_y + ratio * travel;
  const float thumb_x = viewport.x + viewport.w - thumb_w - 3.0F;
  const Color thumb_col = lerp_color(ctx.theme.scrollbar, ctx.theme.scrollbar_hover, state.hover_alpha);

  ctx.dl.rect(Rect{thumb_x, thumb_y, thumb_w, thumb_h}, thumb_w * 0.5F, thumb_col);

  if (hovered || dragging) {
    ctx.add_hit(hit_rect, {}, CursorKind::pointer);
  }
}

void draw_button(UiCtx& ctx,
                 Rect rect,
                 std::string_view label,
                 ButtonVariant variant,
                 std::function<void()> on_click,
                 std::optional<IconKind> icon,
                 bool enabled) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = enabled && ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;

  Color bg{0.0F, 0.0F, 0.0F, 0.0F};
  Color border{0.0F, 0.0F, 0.0F, 0.0F};
  Color fg = th.text;
  float border_w = 0.0F;
  FontStyle style = FontStyle::medium;
  bool emit_shadow = false;
  Color shadow_col = th.shadow;

  switch (variant) {
    case ButtonVariant::primary:
      bg = pressed ? lerp_color(th.accent_hover, th.text, 0.10F) : (hovered ? th.accent_hover : th.accent);
      fg = th.on_accent;
      style = FontStyle::semibold;
      emit_shadow = enabled;
      shadow_col = th.accent.with_alpha(th.dark ? 0.24F : 0.18F);
      break;

    case ButtonVariant::secondary:
      bg = pressed ? th.panel : (hovered ? th.hover : th.surface);
      border = hovered ? th.line_strong : th.line;
      border_w = 1.0F;
      fg = th.text;
      style = FontStyle::medium;
      emit_shadow = enabled && !th.dark;
      shadow_col = th.shadow.with_alpha(0.55F);
      break;

    case ButtonVariant::ghost:
      bg = pressed ? th.panel : (hovered ? th.hover : Color{0.0F, 0.0F, 0.0F, 0.0F});
      fg = hovered ? th.text : th.subtext;
      style = FontStyle::medium;
      break;

    case ButtonVariant::danger:
      if (hovered || pressed) {
        bg = pressed ? lerp_color(th.red, th.text, 0.12F) : th.red;
        fg = th.on_accent;
      } else {
        bg = th.red_soft;
        border = th.red.with_alpha(0.32F);
        border_w = 1.0F;
        fg = th.red;
      }
      style = FontStyle::semibold;
      break;

    case ButtonVariant::subtle:
      bg = pressed ? th.line_soft : (hovered ? th.hover : th.panel);
      fg = th.text;
      style = FontStyle::medium;
      break;
  }

  const float radius = std::min(8.0F, rect.h * 0.5F);
  const float prev_opacity = ctx.dl.opacity();
  if (!enabled) {
    ctx.dl.set_opacity(prev_opacity * 0.45F);
  }

  if (emit_shadow) {
    ctx.dl.shadow(rect, radius, 8.0F, 1.5F, shadow_col);
  }
  if (bg.a > 0.0F || border_w > 0.0F) {
    ctx.dl.rect(rect, radius, bg, border, border_w);
  }

  const float font_size = rect.h <= 28.0F ? 12.0F : 13.0F;
  const float icon_size = rect.h <= 28.0F ? 13.0F : 14.5F;
  const float pad_x = label.empty() ? 0.0F : 10.0F;
  const float gap = (!label.empty() && icon.has_value()) ? 6.0F : 0.0F;
  const float icon_w = icon.has_value() ? icon_size : 0.0F;
  const float max_content_w = std::max(0.0F, rect.w - pad_x * 2.0F);
  const float text_w = label.empty() ? 0.0F
                                     : std::min(ctx.atlas.measure_text(label, font_size, style),
                                                std::max(0.0F, max_content_w - icon_w - gap));
  const float group_w = icon_w + gap + text_w;
  float x = rect.x + std::max(pad_x, (rect.w - group_w) * 0.5F);

  if (icon.has_value()) {
    ctx.dl.icon(*icon, x + icon_size * 0.5F, rect.center_y(), icon_size, fg);
    x += icon_size + gap;
  }
  if (!label.empty() && max_content_w > icon_w + gap) {
    const float avail_text_w = std::max(0.0F, rect.x + rect.w - pad_x - x);
    ctx.atlas.draw_text_centered_y(ctx.dl, x, rect.y, rect.h, label, font_size, fg, style, avail_text_w, true);
  }

  if (!enabled) {
    ctx.dl.set_opacity(prev_opacity);
  } else {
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
                      float radius) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const bool pressed = hovered && ctx.mouse_down;
  const float r = std::min(radius, std::min(rect.w, rect.h) * 0.5F);

  if (active) {
    const Color bg = pressed ? lerp_color(th.accent_soft, th.accent, 0.12F) : th.accent_soft;
    ctx.dl.rect(rect, r, bg, th.accent_line.with_alpha(0.65F), 1.0F);
  } else if (hovered || pressed) {
    ctx.dl.rect(rect, r, pressed ? th.panel : th.hover);
  }

  const Color fg = active ? th.accent : (hovered ? th.text : th.subtext);
  ctx.dl.icon(icon, rect.center_x(), rect.center_y(), icon_size, fg);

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
                            float font_size) {
  if (labels.empty() || rect.w <= 8.0F || rect.h <= 8.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float track_r = std::min(rect.h * 0.5F, kRadiusPill);
  ctx.dl.rect(rect, track_r, th.tab_track);

  constexpr float kPad = 3.0F;
  const float inner_w = std::max(1.0F, rect.w - kPad * 2.0F);
  const float inner_h = std::max(1.0F, rect.h - kPad * 2.0F);
  const float seg_r = std::min(inner_h * 0.5F, std::max(2.0F, track_r - 2.0F));

  // Proportional sizing weighted by natural label width so mixed-length tabs (e.g. Handbook vs Files) breathe evenly.
  std::vector<float> text_widths;
  std::vector<float> weights;
  text_widths.reserve(labels.size());
  weights.reserve(labels.size());
  float weight_sum = 0.0F;
  for (const std::string_view lbl : labels) {
    const float tw = ctx.atlas.measure_text(lbl, font_size, FontStyle::semibold);
    text_widths.push_back(tw);
    const float w = tw + 14.0F;
    weights.push_back(w);
    weight_sum += w;
  }
  if (weight_sum <= 0.0F) {
    weight_sum = 1.0F;
  }

  float x = rect.x + kPad;
  for (std::size_t i = 0; i < labels.size(); ++i) {
    const int idx = static_cast<int>(i);
    const float seg_w =
        (i + 1U == labels.size()) ? std::max(1.0F, rect.x + rect.w - kPad - x) : (inner_w * (weights[i] / weight_sum));
    const Rect seg_rect{x, rect.y + kPad, seg_w, inner_h};
    const bool is_active = (idx == active_idx);
    const bool hovered = ctx.is_hovered(seg_rect);

    if (is_active) {
      ctx.dl.shadow(seg_rect, seg_r, 5.0F, 1.0F, th.shadow.with_alpha(th.dark ? 0.45F : 0.65F));
      ctx.dl.rect(seg_rect, seg_r, th.surface, th.line_soft, 1.0F);
    } else if (hovered) {
      ctx.dl.rect(seg_rect, seg_r, th.hover.with_alpha(0.65F));
    }

    const FontStyle style = is_active ? FontStyle::semibold : FontStyle::medium;
    const Color fg = is_active ? th.text : (hovered ? th.text : th.subtext);
    const float avail_w = std::max(0.0F, seg_rect.w - 8.0F);
    const float drawn_w = std::min(text_widths[i], avail_w);
    const float tx = seg_rect.x + std::max(4.0F, (seg_rect.w - drawn_w) * 0.5F);
    ctx.atlas.draw_text_centered_y(ctx.dl, tx, seg_rect.y, seg_rect.h, labels[i], font_size, fg, style, avail_w, true);

    ctx.add_hit(
        seg_rect,
        [cb = on_change, idx]() {
          if (cb) {
            cb(idx);
          }
        },
        CursorKind::pointer);
    x += seg_w;
  }
}

void draw_toggle_row_switch(UiCtx& ctx, float cx, float cy, bool on, std::function<void(bool)> on_toggle) {
  constexpr float kSwitchW = 36.0F;
  constexpr float kSwitchH = 20.0F;
  const Rect track{cx - kSwitchW * 0.5F, cy - kSwitchH * 0.5F, kSwitchW, kSwitchH};
  const Rect hit = track.expanded(3.0F, 4.0F);
  const bool hovered = ctx.is_hovered(hit);

  const Theme& th = ctx.theme;
  const Color on_col = hovered ? th.accent_hover : th.accent;
  const Color off_col = hovered ? lerp_color(th.toggle_off, th.muted, 0.22F) : th.toggle_off;
  ctx.dl.toggle_switch(track, on, on_col, off_col, hex(0xFFFFFF));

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
  ctx.atlas.draw_text_centered_y(ctx.dl, x + (w - tw) * 0.5F, y, h, text, font_size, fg, FontStyle::medium);
  return w;
}

float draw_unread_pill(UiCtx& ctx, float right_x, float center_y, int count) {
  if (count <= 0) {
    return 0.0F;
  }
  const std::string label = count > 99 ? "99+" : std::to_string(count);
  constexpr float kFontSize = 10.5F;
  constexpr float kHeight = 18.0F;
  const float tw = ctx.atlas.measure_text(label, kFontSize, FontStyle::semibold);
  const float w = std::max(kHeight, std::ceil(tw + 11.0F));
  const Rect pill_rect{right_x - w, center_y - kHeight * 0.5F, w, kHeight};
  ctx.dl.pill(pill_rect, ctx.theme.accent);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 pill_rect.x + (w - tw) * 0.5F,
                                 pill_rect.y,
                                 pill_rect.h,
                                 label,
                                 kFontSize,
                                 ctx.theme.on_accent,
                                 FontStyle::semibold);
  return w;
}

void draw_text_box(UiCtx& ctx,
                   Rect rect,
                   TextEditor& editor,
                   std::uint64_t id,
                   std::string_view placeholder,
                   bool focused,
                   std::function<void()> on_focus,
                   float font_size,
                   bool borderless) {
  if (rect.w <= 4.0F || rect.h <= 4.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const float radius = std::min(10.0F, rect.h * 0.5F);

  if (!borderless) {
    if (focused) {
      ctx.dl.rect(rect.expanded(2.0F, 2.0F), radius + 2.0F, th.accent.with_alpha(th.dark ? 0.22F : 0.12F));
    }
    const Color border = focused ? th.accent_line : (hovered ? th.line_strong : th.line);
    ctx.dl.rect(rect, radius, th.input_bg, border, focused ? 1.5F : 1.0F);
  }

  const float pad_x = borderless ? 2.0F : 12.0F;
  const float pad_y = borderless ? 2.0F : 6.0F;
  const Rect inner{rect.x + pad_x,
                   rect.y + pad_y,
                   std::max(1.0F, rect.w - pad_x * 2.0F),
                   std::max(1.0F, rect.h - pad_y * 2.0F)};

  const FontMetrics fm = ctx.atlas.metrics(font_size, FontStyle::regular);
  const std::string display = focused ? editor.display_text() : std::string{editor.text()};
  const bool has_ime = focused && editor.has_composition();
  const ByteRange ime_range = has_ime ? editor.composition_range() : ByteRange{};
  const std::size_t caret_byte = focused ? editor.display_cursor() : editor.cursor();
  const ByteRange sel_range = (!has_ime && focused && editor.has_selection()) ? editor.selection_range() : ByteRange{};
  const Color sel_color = th.accent.with_alpha(th.dark ? 0.36F : 0.22F);
  const bool caret_visible = focused && std::fmod(ctx.time_sec, 1.06F) < 0.56F;
  const float caret_h = std::max(fm.ascent + fm.descent * 0.65F, font_size * 1.15F);

  ctx.push_clip(inner);

  if (editor.is_single_line()) {
    const float baseline_y = rect.y + fm.baseline_offset_for_center(rect.h);
    const float line_top = baseline_y - fm.ascent;
    const float caret_local_x = ctx.atlas.caret_x_for_offset(display, caret_byte, font_size, FontStyle::regular);
    float scroll_x = 0.0F;
    if (caret_local_x > inner.w - 4.0F) {
      scroll_x = caret_local_x - (inner.w - 4.0F);
    }
    const float tx = inner.x - scroll_x;

    // Selection highlight
    if (!sel_range.empty()) {
      const float sx0 = tx + ctx.atlas.caret_x_for_offset(display, sel_range.start, font_size, FontStyle::regular);
      const float sx1 = tx + ctx.atlas.caret_x_for_offset(display, sel_range.end, font_size, FontStyle::regular);
      ctx.dl.rect(Rect{sx0, line_top, std::max(2.0F, sx1 - sx0), fm.line_height}, 3.0F, sel_color);
    }

    // Text or placeholder
    if (display.empty()) {
      ctx.atlas.draw_text_baseline(ctx.dl, inner.x, baseline_y, placeholder, font_size, th.muted, FontStyle::regular);
    } else {
      ctx.atlas.draw_text_baseline(ctx.dl, tx, baseline_y, display, font_size, th.text, FontStyle::regular);
    }

    // IME pre-edit underline
    if (has_ime && !ime_range.empty()) {
      const float ux0 = tx + ctx.atlas.caret_x_for_offset(display, ime_range.start, font_size, FontStyle::regular);
      const float ux1 = tx + ctx.atlas.caret_x_for_offset(display, ime_range.end, font_size, FontStyle::regular);
      ctx.dl.rect(Rect{ux0, baseline_y + 2.0F, std::max(2.0F, ux1 - ux0), 1.6F}, 0.8F, th.accent);
    }

    // Blinking caret
    if (caret_visible) {
      ctx.dl.rect(Rect{std::round(tx + caret_local_x), line_top + 1.0F, 1.8F, caret_h}, 0.9F, th.accent);
    }

    // Click-to-position caret & drag-to-select
    const auto hit_byte = [&ctx, &display, &editor, font_size, tx](float mx) -> std::size_t {
      const std::size_t off = ctx.atlas.hit_test_x(display, font_size, FontStyle::regular, mx - tx);
      return std::min(off, editor.size());
    };
    if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
      if (on_focus) {
        on_focus();
      }
      ctx.active_focus_id = id;
      ctx.active_drag_id = id;
      editor.click_at(hit_byte(ctx.mouse_x), ctx.shift_down);
    } else if (ctx.active_drag_id == id) {
      if (ctx.mouse_down) {
        editor.drag_to(hit_byte(ctx.mouse_x));
        ctx.desired_cursor = CursorKind::ibeam;
      } else {
        ctx.active_drag_id = 0ULL;
      }
    }
  } else {
    const std::vector<WrappedLine> lines = ctx.atlas.wrap_text(display, font_size, inner.w, FontStyle::regular);
    const std::size_t caret_line = find_caret_line(lines, caret_byte);
    const float total_h = static_cast<float>(lines.size()) * fm.line_height;

    // Vertically center single-line compact boxes (such as chat composer), top-align taller multi-line editors.
    float origin_y = inner.y;
    if (lines.size() == 1U && inner.h <= fm.line_height * 2.4F) {
      origin_y = inner.y + fm.top_offset_for_center(inner.h);
    } else if (total_h > inner.h) {
      const float caret_top = static_cast<float>(caret_line) * fm.line_height;
      const float caret_bottom = caret_top + fm.line_height;
      if (caret_bottom > inner.h) {
        origin_y = inner.y - (caret_bottom - inner.h);
      }
    }

    if (display.empty()) {
      ctx.atlas.draw_text_baseline(ctx.dl,
                                   inner.x,
                                   origin_y + fm.ascent,
                                   placeholder,
                                   font_size,
                                   th.muted,
                                   FontStyle::regular,
                                   inner.w,
                                   true);
    } else {
      for (std::size_t li = 0; li < lines.size(); ++li) {
        const WrappedLine& ln = lines[li];
        const float line_y = origin_y + static_cast<float>(li) * fm.line_height;
        const float baseline_y = line_y + fm.ascent;
        if (line_y + fm.line_height < inner.y - 2.0F || line_y > inner.y + inner.h + 2.0F) {
          continue;
        }

        // Selection range overlapping this wrapped line
        if (!sel_range.empty() && sel_range.start < ln.byte_end + 1U && sel_range.end > ln.byte_start) {
          const std::size_t s0 = std::max(sel_range.start, ln.byte_start);
          const std::size_t s1 = std::min(sel_range.end, ln.byte_end);
          const float sx0 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, s0 - ln.byte_start, font_size, FontStyle::regular);
          float sx1 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, s1 - ln.byte_start, font_size, FontStyle::regular);
          if (sel_range.end > ln.byte_end) {
            sx1 += 6.0F;
          }
          if (sx1 > sx0) {
            ctx.dl.rect(Rect{sx0, line_y, sx1 - sx0, fm.line_height}, 3.0F, sel_color);
          }
        }

        ctx.atlas.draw_text_baseline(ctx.dl, inner.x, baseline_y, ln.text, font_size, th.text, FontStyle::regular);

        // IME pre-edit underline overlapping this wrapped line
        if (has_ime && !ime_range.empty() && ime_range.start < ln.byte_end && ime_range.end > ln.byte_start) {
          const std::size_t u0 = std::max(ime_range.start, ln.byte_start);
          const std::size_t u1 = std::min(ime_range.end, ln.byte_end);
          const float ux0 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, u0 - ln.byte_start, font_size, FontStyle::regular);
          const float ux1 =
              inner.x + ctx.atlas.caret_x_for_offset(ln.text, u1 - ln.byte_start, font_size, FontStyle::regular);
          ctx.dl.rect(Rect{ux0, baseline_y + 2.0F, std::max(2.0F, ux1 - ux0), 1.6F}, 0.8F, th.accent);
        }
      }
    }

    if (caret_visible && caret_line < lines.size()) {
      const WrappedLine& cl = lines[caret_line];
      const std::size_t local_off = caret_byte >= cl.byte_start ? (caret_byte - cl.byte_start) : 0U;
      const float cx = inner.x + ctx.atlas.caret_x_for_offset(cl.text, local_off, font_size, FontStyle::regular);
      const float cy = origin_y + static_cast<float>(caret_line) * fm.line_height;
      ctx.dl.rect(Rect{std::round(cx), cy + 1.0F, 1.8F, caret_h}, 0.9F, th.accent);
    }

    const auto hit_byte = [&ctx, &lines, &editor, font_size, inner, origin_y, &fm](float mx, float my) -> std::size_t {
      if (lines.empty()) {
        return 0U;
      }
      const int max_row = static_cast<int>(lines.size()) - 1;
      const int row = std::clamp(static_cast<int>(std::floor((my - origin_y) / fm.line_height)), 0, max_row);
      const WrappedLine& ln = lines[static_cast<std::size_t>(row)];
      const std::size_t local = ctx.atlas.hit_test_x(ln.text, font_size, FontStyle::regular, mx - inner.x);
      return std::min(ln.byte_start + local, editor.size());
    };
    if (ctx.mouse_pressed && hovered && ctx.active_drag_id == 0ULL) {
      if (on_focus) {
        on_focus();
      }
      ctx.active_focus_id = id;
      ctx.active_drag_id = id;
      editor.click_at(hit_byte(ctx.mouse_x, ctx.mouse_y), ctx.shift_down);
    } else if (ctx.active_drag_id == id) {
      if (ctx.mouse_down) {
        editor.drag_to(hit_byte(ctx.mouse_x, ctx.mouse_y));
        ctx.desired_cursor = CursorKind::ibeam;
      } else {
        ctx.active_drag_id = 0ULL;
      }
    }
  }

  ctx.pop_clip();
  ctx.add_hit(rect, std::move(on_focus), CursorKind::ibeam);
}

void draw_search_input(UiCtx& ctx,
                       Rect rect,
                       TextEditor& editor,
                       std::uint64_t id,
                       std::string_view placeholder,
                       bool focused,
                       std::function<void()> on_focus) {
  if (rect.w <= 20.0F || rect.h <= 16.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = ctx.is_hovered(rect);
  const float radius = std::min(10.0F, rect.h * 0.5F);

  if (focused) {
    ctx.dl.rect(rect.expanded(2.0F, 2.0F), radius + 2.0F, th.accent.with_alpha(th.dark ? 0.20F : 0.11F));
  }
  const Color bg = focused ? th.input_bg : th.panel;
  const Color border = focused ? th.accent_line : (hovered ? th.line_strong : th.line_soft);
  ctx.dl.rect(rect, radius, bg, border, focused ? 1.4F : 1.0F);

  ctx.dl.icon(IconKind::search, rect.x + 14.0F, rect.center_y(), 13.5F, focused ? th.accent : th.muted);

  // Full search bar background click focuses the field; inner text box and clear button stack above it.
  ctx.add_hit(rect, on_focus, CursorKind::ibeam);

  const bool show_clear = !editor.empty();
  const float right_reserve = show_clear ? 28.0F : 8.0F;
  const Rect text_rect{rect.x + 26.0F, rect.y, std::max(8.0F, rect.w - 26.0F - right_reserve), rect.h};
  draw_text_box(ctx, text_rect, editor, id, placeholder, focused, std::move(on_focus), 12.5F, true);

  if (show_clear) {
    const Rect clear_btn{rect.x + rect.w - 24.0F, rect.center_y() - 9.0F, 18.0F, 18.0F};
    draw_icon_button(ctx, clear_btn, IconKind::close, [&editor]() { editor.clear(); }, "Clear", false, 10.5F, 9.0F);
  }
}

void draw_avatar_companion(UiCtx& ctx,
                           float cx,
                           float cy,
                           float size,
                           CompanionId id,
                           CompanionMood mood,
                           bool animate,
                           float bounce,
                           bool show_status_dot,
                           AgentOnlineStatus status) {
  if (size <= 0.0F) {
    return;
  }
  const float radius = size * 0.5F;
  const bool hovered = ctx.is_hovered(Rect{cx - radius, cy - radius, size, size});
  ctx.dl.companion(id, cx, cy, radius, mood, ctx.time_sec, animate, bounce, hovered ? 1.0F : 0.0F);

  if (show_status_dot) {
    const float dot_r = std::clamp(size * 0.14F, 3.5F, 5.5F);
    const float dx = cx + radius * 0.70F;
    const float dy = cy + radius * 0.70F;
    Color dot_col = status_color(ctx.theme, status);
    if (animate && status == AgentOnlineStatus::working) {
      const float pulse = 0.5F + 0.5F * std::sin(ctx.time_sec * 4.5F + static_cast<float>(id) * kPi * 0.35F);
      ctx.dl.circle(dx, dy, dot_r + 1.5F + pulse * 1.5F, dot_col.with_alpha(0.24F * (1.0F - pulse * 0.45F)));
    }
    ctx.dl.circle(dx, dy, dot_r + 1.6F, ctx.theme.surface);
    ctx.dl.circle(dx, dy, dot_r, dot_col);
  }
}

void draw_avatar_channel(UiCtx& ctx, float cx, float cy, float size, bool highlighted) {
  if (size <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const float radius = size * 0.5F;
  const Color bg = highlighted ? th.accent_soft : th.panel;
  const Color border = highlighted ? th.accent_line : th.line_soft;
  const Color fg = highlighted ? th.accent : th.subtext;
  ctx.dl.circle(cx, cy, radius, bg, border, 1.0F);
  ctx.dl.icon(IconKind::hash, cx, cy, size * 0.44F, fg);
}

void draw_card(UiCtx& ctx, Rect rect, float radius, bool elevated) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  if (elevated) {
    ctx.dl.shadow(rect, radius, 14.0F, 3.0F, th.shadow);
  }
  ctx.dl.rect(rect, radius, elevated ? th.raised : th.surface, th.line, 1.0F);
}

void draw_section_header(UiCtx& ctx,
                         Rect rect,
                         std::string_view title,
                         bool collapsible,
                         bool expanded,
                         std::function<void()> on_toggle) {
  if (rect.w <= 0.0F || rect.h <= 0.0F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool hovered = collapsible && ctx.is_hovered(rect);
  if (hovered) {
    ctx.dl.rect(rect, 6.0F, th.hover.with_alpha(0.60F));
  }

  const Color fg = hovered ? th.subtext : th.muted;
  float tx = rect.x + 2.0F;
  if (collapsible) {
    ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right, rect.x + 9.0F, rect.center_y(), 10.5F, fg);
    tx = rect.x + 20.0F;
    ctx.add_hit(rect, std::move(on_toggle), CursorKind::pointer);
  }
  const float max_w = std::max(0.0F, rect.x + rect.w - tx - 4.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl, tx, rect.y, rect.h, title, 11.5F, fg, FontStyle::medium, max_w, true);
}

void draw_tooltip_overlay(UiCtx& ctx) {
  if (!ctx.pending_tooltip.has_value() || ctx.pending_tooltip->text.empty()) {
    return;
  }
  const TooltipRequest& tip = *ctx.pending_tooltip;
  constexpr float kFontSize = 11.5F;
  constexpr float kPadX = 9.0F;
  constexpr float kHeight = 26.0F;
  const float tw = ctx.atlas.measure_text(tip.text, kFontSize, FontStyle::medium);
  const float w = std::min(std::ceil(tw + kPadX * 2.0F), std::max(80.0F, std::min(300.0F, ctx.logical_w - 16.0F)));

  float x = tip.anchor.center_x() - w * 0.5F;
  x = std::clamp(x, 8.0F, std::max(8.0F, ctx.logical_w - w - 8.0F));

  float y = tip.anchor.y - kHeight - 7.0F;
  if (y < 8.0F) {
    y = tip.anchor.y + tip.anchor.h + 7.0F;
  }
  y = std::clamp(y, 8.0F, std::max(8.0F, ctx.logical_h - kHeight - 8.0F));

  const Rect box{x, y, w, kHeight};
  const Theme& th = ctx.theme;
  const Color bg = th.dark ? th.raised : hex(0x161922, 0.94F);
  const Color border = th.dark ? th.line_strong : hex(0xFFFFFF, 0.10F);
  const Color fg = th.dark ? th.text : hex(0xFFFFFF);

  ctx.dl.shadow(box, 7.0F, 12.0F, 3.0F, th.shadow_strong);
  ctx.dl.rect(box, 7.0F, bg, border, 1.0F);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 box.x + kPadX,
                                 box.y,
                                 box.h,
                                 tip.text,
                                 kFontSize,
                                 fg,
                                 FontStyle::medium,
                                 std::max(0.0F, box.w - kPadX * 2.0F),
                                 true);
}

void draw_toast_overlay(UiCtx& ctx) {
  if (ctx.toast_text.empty() || ctx.toast_timer <= 0.0F) {
    return;
  }
  const float alpha = std::clamp(ctx.toast_timer / 0.35F, 0.0F, 1.0F);
  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * alpha);

  constexpr float kFontSize = 12.5F;
  constexpr float kHeight = 36.0F;
  constexpr float kPadLeft = 28.0F;
  constexpr float kPadRight = 16.0F;
  const float tw = ctx.atlas.measure_text(ctx.toast_text, kFontSize, FontStyle::medium);
  const float max_w = std::max(120.0F, ctx.logical_w - 48.0F);
  const float w = std::min(std::ceil(tw + kPadLeft + kPadRight), max_w);
  const Rect box{(ctx.logical_w - w) * 0.5F, 18.0F, w, kHeight};

  const Theme& th = ctx.theme;
  ctx.dl.shadow(box, 18.0F, 16.0F, 4.0F, th.shadow_strong);
  ctx.dl.rect(box, 18.0F, th.raised, th.accent_line, 1.0F);
  ctx.dl.circle(box.x + 15.0F, box.center_y(), 3.5F, th.accent);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 box.x + kPadLeft,
                                 box.y,
                                 box.h,
                                 ctx.toast_text,
                                 kFontSize,
                                 th.text,
                                 FontStyle::medium,
                                 std::max(0.0F, box.w - kPadLeft - kPadRight),
                                 true);

  ctx.dl.set_opacity(prev_opacity);
}

}  // namespace orangutan::vkui
