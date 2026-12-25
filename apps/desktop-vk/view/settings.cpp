#include "view/settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"
#include "view/settings_internal.hpp"

namespace orangutan::vkui {
namespace {

using namespace settings_detail;

constexpr std::uint64_t kSettingsBodyScrollId = widget_id("settings.body.scroll");
constexpr std::uint64_t kSettingsSidebarScrollId = widget_id("settings.sidebar.scroll");
constexpr std::uint64_t kSettingsPageEnterId = widget_id("settings.page.enter");

class ScopedSuppressOverlayInput {
public:
  explicit ScopedSuppressOverlayInput(UiCtx& ctx) noexcept
      : ctx_{ctx}, saved_hits_{ctx.hits.size()}, saved_context_menus_{ctx.context_menus.size()},
        saved_scroll_regions_{ctx.scroll_regions.size()}, saved_input_blocked_{ctx.input_blocked},
        saved_wheel_consumed_{ctx.wheel_consumed}, saved_cursor_{ctx.desired_cursor},
        saved_tooltip_{std::move(ctx.pending_tooltip)}, saved_ime_rect_{ctx.active_ime_rect} {
    ctx_.input_blocked = true;
  }

  ScopedSuppressOverlayInput(const ScopedSuppressOverlayInput&) = delete;
  ScopedSuppressOverlayInput& operator=(const ScopedSuppressOverlayInput&) = delete;

  ~ScopedSuppressOverlayInput() noexcept {
    if (ctx_.hits.size() > saved_hits_) {
      ctx_.hits.resize(saved_hits_);
    }
    if (ctx_.context_menus.size() > saved_context_menus_) {
      ctx_.context_menus.resize(saved_context_menus_);
    }
    if (ctx_.scroll_regions.size() > saved_scroll_regions_) {
      ctx_.scroll_regions.resize(saved_scroll_regions_);
    }
    ctx_.input_blocked = saved_input_blocked_;
    ctx_.wheel_consumed = saved_wheel_consumed_;
    ctx_.desired_cursor = saved_cursor_;
    ctx_.pending_tooltip = std::move(saved_tooltip_);
    ctx_.active_ime_rect = saved_ime_rect_;
  }

private:
  UiCtx& ctx_;
  std::size_t saved_hits_;
  std::size_t saved_context_menus_;
  std::size_t saved_scroll_regions_;
  bool saved_input_blocked_;
  bool saved_wheel_consumed_;
  CursorKind saved_cursor_;
  std::optional<TooltipRequest> saved_tooltip_;
  std::optional<Rect> saved_ime_rect_;
};

[[nodiscard]] std::string_view group_label(SettingsGroup g) noexcept {
  switch (g) {
    case SettingsGroup::personal:
      return "Personal";
    case SettingsGroup::agent:
      return "Agent";
    case SettingsGroup::system:
      return "System";
  }
  return "Personal";
}

void render_search_results(UiCtx& ctx,
                           SettingsSheetState& state,
                           const SettingsBodyCtx& bctx,
                           std::string_view query,
                           float x,
                           float& y,
                           float w) {
  const Theme& th = ctx.theme;
  const auto matches = search_settings(query);
  if (matches.empty()) {
    if (is_y_visible(bctx, y + 16.0F, y + 156.0F)) {
      draw_empty_state(ctx,
                       Rect{x, y + 16.0F, w, 140.0F},
                       IconKind::search,
                       std::format("No settings matching \"{}\"", query),
                       "Try searching for theme, zoom, model, memory, or shortcuts");
    }
    y += 164.0F;
    return;
  }

  constexpr float kRowH = 58.0F;
  for (std::size_t idx : matches) {
    if (is_y_visible(bctx, y, y + kRowH)) {
      const SettingSpec& spec = kSettingSpecs[idx];
      const SettingsPageSpec& pspec = settings_page_spec(spec.page);
      const Rect row{x - 8.0F, y, w + 16.0F, kRowH};
      const bool hov = ctx.is_hovered(row);
      const float hov_t = ctx.smooth(widget_id("settings.search.row", idx), hov ? 1.0F : 0.0F, 22.0F);
      if (hov_t > 0.005F) {
        ctx.dl.rect(row, 8.0F, th.hover.with_alpha(0.75F * hov_t));
      }

      const Rect icon_box{x, y + (kRowH - 28.0F) * 0.5F, 28.0F, 28.0F};
      ctx.dl.rect(icon_box, 7.0F, th.panel);
      ctx.dl.icon(pspec.icon,
                  icon_box.center_x(),
                  icon_box.center_y(),
                  13.5F,
                  lerp_color(th.subtext, th.accent, hov_t));

      const float badge_w = ctx.atlas.measure_text(pspec.title, type::meta, FontStyle::medium) + 14.0F;
      draw_badge(ctx, x + w - badge_w, y + (kRowH - 20.0F) * 0.5F, pspec.title, th.panel, th.subtext, type::meta);

      const float tx = x + 38.0F;
      const float text_w = std::max(40.0F, w - 38.0F - badge_w - 14.0F);
      draw_text_ellipsis(ctx.dl, ctx.atlas, tx, y + 10.0F, text_w, spec.title, type::ui, th.text, FontStyle::semibold);
      draw_text_ellipsis(ctx.dl, ctx.atlas, tx, y + 31.0F, text_w, spec.description, type::label, th.muted);

      ctx.add_hit(
          row,
          [&state, page = spec.page, sid = std::string{spec.id}]() {
            state.search_editor.clear();
            state.last_search_query.clear();
            state.active_page = page;
            state.highlight_setting_id = sid;
            state.highlight_timer = 1.4F;
            state.pending_highlight_scroll = true;
            state.last_scrolled_highlight_id.clear();
          },
          CursorKind::pointer);
    }

    y += kRowH + 2.0F;
  }
}

}  // namespace

namespace settings_detail {

float row_highlight_alpha(const SettingsSheetState& state, std::string_view setting_id) noexcept {
  if (state.highlight_timer <= 0.0F || state.highlight_setting_id != setting_id) {
    return 0.0F;
  }
  return std::clamp(state.highlight_timer / 1.4F, 0.0F, 1.0F);
}

void draw_section_label(UiCtx& ctx, const SettingsBodyCtx& bctx, float x, float& y, std::string_view label) {
  if (is_y_visible(bctx, y, y + 22.0F)) {
    draw_text(ctx.dl, ctx.atlas, x, y, label, type::label, ctx.theme.subtext, FontStyle::semibold);
  }
  y += 22.0F;
}

std::string format_bytes(std::uint64_t bytes) {
  if (bytes < 1024U) {
    return std::format("{} B", bytes);
  }
  const double kb = static_cast<double>(bytes) / 1024.0;
  if (kb < 1024.0) {
    return kb >= 100.0 ? std::format("{:.0f} KB", kb) : std::format("{:.1f} KB", kb);
  }
  return std::format("{:.2f} MB", kb / 1024.0);
}

std::string file_uri(std::string_view path) {
  if (path.empty()) {
    return {};
  }
  if (path.starts_with("file://")) {
    return std::string{path};
  }
  std::error_code ec;
  std::filesystem::path p{path};
  if (p.is_relative()) {
    const auto resolved = std::filesystem::weakly_canonical(p, ec);
    if (!ec && !resolved.empty()) {
      p = resolved;
    } else {
      ec.clear();
      const auto abs = std::filesystem::absolute(p, ec);
      if (!ec && !abs.empty()) {
        p = abs;
      }
    }
  }
  return std::format("file://{}", p.generic_string());
}

std::string sanitize_display_url(std::string_view url) {
  if (url.empty()) {
    return {};
  }
  // Drop query and fragment first so tokens in query params never surface in UI.
  const std::size_t q_or_frag = url.find_first_of("?#");
  const std::string_view base = (q_or_frag == std::string_view::npos) ? url : url.substr(0U, q_or_frag);

  const std::size_t scheme_sep = base.find("://");
  if (scheme_sep == std::string_view::npos) {
    return std::string{base};
  }
  const std::size_t auth_start = scheme_sep + 3U;
  const std::size_t path_start = base.find('/', auth_start);
  const std::string_view authority = (path_start == std::string_view::npos)
                                         ? base.substr(auth_start)
                                         : base.substr(auth_start, path_start - auth_start);
  const std::size_t at_pos = authority.rfind('@');
  if (at_pos == std::string_view::npos) {
    return std::string{base};
  }
  std::string out;
  out.reserve(base.size() - (at_pos + 1U));
  out.append(base.substr(0U, auth_start));
  out.append(base.substr(auth_start + at_pos + 1U));
  return out;
}

}  // namespace settings_detail

TextEditor* active_editor(SettingsSheetState& state, std::uint64_t focus_id) noexcept {
  if (focus_id == kSettingsSearchFocusId) {
    return &state.search_editor;
  }
  return nullptr;
}

void render_settings_sheet(UiCtx& ctx,
                           IntentQueue& intents,
                           const AgentSnapshot& snap,
                           SettingsSheetState& state,
                           md::MarkdownCache& md_cache,
                           bool is_open,
                           float open_t,
                           const SettingsSheetCallbacks& cbs) {
  if (!is_open && open_t <= 0.005F) {
    state.model_dropdown_open = false;
    state.cached_diag_blob.clear();
    state.cached_diag_key = 0ULL;
    return;
  }

  std::optional<ScopedSuppressOverlayInput> suppress_input;
  if (!is_open) {
    state.model_dropdown_open = false;
    suppress_input.emplace(ctx);
  }

  if (state.highlight_timer > 0.0F) {
    state.highlight_timer = std::max(0.0F, state.highlight_timer - ctx.dt_sec);
    if (state.highlight_timer > 0.0F) {
      ctx.request_frame(FrameDemand::active);
    } else {
      state.highlight_setting_id.clear();
      state.last_scrolled_highlight_id.clear();
      state.pending_highlight_scroll = false;
    }
  }
  if (!state.highlight_setting_id.empty() && state.highlight_setting_id != state.last_scrolled_highlight_id) {
    state.pending_highlight_scroll = true;
  }

  const Theme& th = ctx.theme;
  const Rect full_win{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};

  ctx.dl.rect(full_win, 0.0F, Color{0.0F, 0.0F, 0.0F, (th.dark ? 0.46F : 0.24F) * open_t});
  if (is_open) {
    ctx.scroll_regions.clear();
    ctx.add_hit(
        full_win,
        [&state, on_close = cbs.on_close]() {
          state.model_dropdown_open = false;
          if (on_close) {
            on_close();
          }
        },
        CursorKind::arrow);
    ctx.add_context_menu(full_win, []() { return std::vector<ContextMenuItem>{}; });
  }

  const float margin_x = ctx.logical_w >= 860.0F ? 64.0F : 24.0F;
  const float margin_y = ctx.logical_h >= 620.0F ? 64.0F : 24.0F;
  const float target_sheet_w = std::min(960.0F, std::max(320.0F, ctx.logical_w - margin_x));
  const float target_sheet_h = std::min(640.0F, std::max(320.0F, ctx.logical_h - margin_y));
  const float sheet_w =
      std::clamp(std::round(ctx.spring_px(widget_id("settings.sheet_w"), target_sheet_w, kSpringResize, true)),
                 320.0F,
                 std::max(320.0F, ctx.logical_w - 20.0F));
  const float sheet_h =
      std::clamp(std::round(ctx.spring_px(widget_id("settings.sheet_h"), target_sheet_h, kSpringResize, true)),
                 320.0F,
                 std::max(320.0F, ctx.logical_h - 20.0F));
  const float sheet_x = std::round((ctx.logical_w - sheet_w) * 0.5F);
  const float sheet_y = std::round((ctx.logical_h - sheet_h) * 0.5F + (1.0F - open_t) * 12.0F);
  const Rect sheet{sheet_x, sheet_y, sheet_w, sheet_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  constexpr float kRadius = 14.0F;
  draw_elevated_surface(ctx, sheet, kRadius, ElevationTier::modal, th.surface);

  if (is_open) {
    ctx.add_hit(sheet, {}, CursorKind::arrow);
  }

  const float target_sidebar_w =
      sheet.w >= 760.0F
          ? 224.0F
          : (sheet.w >= 620.0F
                 ? 192.0F
                 : (sheet.w >= 460.0F ? 168.0F : std::clamp(std::round(sheet.w * 0.34F), 116.0F, 160.0F)));
  const float sidebar_w =
      std::clamp(std::round(ctx.spring_px(widget_id("settings.sidebar_w"), target_sidebar_w, kSpringResize, true)),
                 116.0F,
                 std::max(116.0F, sheet.w * 0.44F));
  const Rect sidebar{sheet.x + 1.0F, sheet.y + 1.0F, sidebar_w, sheet.h - 2.0F};
  const Rect content{sidebar.x + sidebar.w, sheet.y + 1.0F, std::max(0.0F, sheet.w - sidebar.w - 2.0F), sheet.h - 2.0F};

  ctx.dl.rect_radii(sidebar, kRadius - 1.0F, 0.0F, 0.0F, kRadius - 1.0F, th.bg);

  const Rect search_rect{sidebar.x + 10.0F, sidebar.y + 10.0F, std::max(24.0F, sidebar.w - 20.0F), 30.0F};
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
  if (query != state.last_search_query) {
    state.last_search_query = query;
    state.body_scroll.scroll_to(0.0F, true);
  }

  const bool model_popover_open =
      is_open && state.model_dropdown_open && !searching && state.active_page == SettingsPage::models;

  // 3-group × 9-page sidebar navigation
  const bool compact_h = sheet.h < 500.0F;
  const float nav_row_h = compact_h ? 27.0F : 30.0F;
  const float group_hdr_h = compact_h ? 17.0F : 20.0F;
  const float group_gap = compact_h ? 7.0F : 10.0F;
  constexpr float kNavInset = 8.0F;
  constexpr float kNavR = concentric_radius(kRadius, kNavInset);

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
  const Rect nav_vp{sidebar.x,
                    nav_vp_top,
                    sidebar.w,
                    std::max(40.0F, sidebar.y + sidebar.h - nav_vp_top - footer_reserve)};

  state.sidebar_scroll.set_bounds(nav_total_h, nav_vp.h);
  state.sidebar_scroll.step(ctx.dt_sec);

  ctx.push_clip(nav_vp);
  const float nav_origin_y = nav_vp.y - state.sidebar_scroll.scroll_y;

  if (!searching) {
    const float spring_local_y = ctx.spring(widget_id("settings.nav.sel_y"), active_local_y, kSpringSnappy);
    const Rect pill{sidebar.x + kNavInset, nav_origin_y + spring_local_y, sidebar.w - kNavInset * 2.0F, nav_row_h};
    ctx.dl.rect(pill, kNavR, th.selected);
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
      draw_text(ctx.dl,
                ctx.atlas,
                sidebar.x + 14.0F,
                ny,
                group_label(pspec.group),
                type::meta,
                th.muted,
                FontStyle::semibold);
      ny += group_hdr_h;
    }

    const Rect row{sidebar.x + kNavInset, nav_origin_y + row_local_ys[i], sidebar.w - kNavInset * 2.0F, nav_row_h};
    const bool active = !searching && (state.active_page == pspec.page);
    const bool hov = is_open && !model_popover_open && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("settings.nav.hov", static_cast<std::uint64_t>(pspec.page)),
                                   (!active && hov) ? 1.0F : 0.0F,
                                   22.0F);
    if (!active && hov_t > 0.005F) {
      ctx.dl.rect(row, kNavR, th.sidebar_hover.with_alpha(hov_t));
    }

    const Color icon_col = active ? th.accent : lerp_color(th.muted, th.text, hov_t);
    const Color text_col = active ? th.selected_text : lerp_color(th.subtext, th.text, hov_t);
    ctx.dl.icon(pspec.icon, row.x + 13.0F, row.center_y(), 13.5F, icon_col);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         row.x + 28.0F,
                         row.y,
                         row.h,
                         pspec.title,
                         type::ui,
                         text_col,
                         active ? FontStyle::semibold : FontStyle::medium,
                         std::max(32.0F, row.w - 34.0F),
                         true);

    if (is_open) {
      ctx.add_hit(
          row,
          [&state, motion = ctx.motion, page = pspec.page]() {
            state.search_editor.clear();
            state.last_search_query.clear();
            state.model_dropdown_open = false;
            if (state.active_page != page) {
              state.active_page = page;
              state.body_scroll.scroll_to(0.0F, true);
              state.pending_highlight_scroll = false;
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

  if (is_open && !model_popover_open && state.sidebar_scroll.can_scroll()) {
    ctx.register_scroll_region(nav_vp, &state.sidebar_scroll);
    draw_scrollbar(ctx, nav_vp, state.sidebar_scroll, kSettingsSidebarScrollId);
  }

  if (show_footer) {
    const float foot_y = sidebar.y + sidebar.h - 26.0F;
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       sidebar.x + 14.0F,
                       foot_y,
                       std::max(24.0F, sidebar.w - 28.0F),
                       "Ctrl+, toggle · Esc close",
                       type::meta,
                       th.muted);
  }

  // Right content header
  const float hdr_h = compact_h ? 46.0F : 52.0F;
  const float pad_x = sheet.w >= 720.0F ? 28.0F : (content.w >= 260.0F ? 18.0F : 12.0F);
  const Rect hdr{content.x, content.y, content.w, hdr_h};
  const SettingsPageSpec& cur_spec = settings_page_spec(state.active_page);
  const std::string_view hdr_title = searching ? std::string_view{"Search results"} : cur_spec.title;
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       hdr.x + pad_x,
                       hdr.y,
                       hdr.h,
                       hdr_title,
                       type::title,
                       th.text,
                       FontStyle::semibold,
                       std::max(40.0F, hdr.w - pad_x - 48.0F),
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

  const bool prev_input_blocked = ctx.input_blocked;
  if (model_popover_open) {
    ctx.input_blocked = true;
  }

  const Rect body_vp{content.x, hdr.y + hdr.h, content.w, std::max(0.0F, content.h - hdr_h)};
  state.body_scroll.step(ctx.dt_sec);
  const float rendered_scroll_y = state.body_scroll.scroll_y;
  ctx.push_clip(body_vp);

  const float page_enter_t = std::clamp(ctx.spring(kSettingsPageEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
  const float page_dy = (1.0F - page_enter_t) * 5.0F;
  const float body_base_op = ctx.dl.opacity();
  if (page_enter_t < 0.999F) {
    ctx.dl.set_opacity(body_base_op * (0.55F + 0.45F * page_enter_t));
  }

  const float col_x = body_vp.x + pad_x;
  const float scrollbar_pad = body_vp.w > 220.0F ? 10.0F : 4.0F;
  const float col_w = std::max(0.0F, body_vp.w - pad_x * 2.0F - scrollbar_pad);
  float y = body_vp.y + (compact_h ? 14.0F : 18.0F) + page_dy - rendered_scroll_y;
  const float start_y = y - page_dy;

  const Rect clip = ctx.current_clip();
  SettingsBodyCtx bctx{
      .start_y = start_y,
      .clip_top = clip.y - 16.0F,
      .clip_bot = clip.bottom() + 16.0F,
      .highlight_setting_id = state.highlight_setting_id,
      .highlight_target_offset = std::nullopt,
      .model_anchor = {},
  };

  if (col_w > 24.0F) {
    if (searching) {
      render_search_results(ctx, state, bctx, query, col_x, y, col_w);
    } else {
      switch (state.active_page) {
        case SettingsPage::appearance:
          render_page_appearance(ctx, state, cbs, bctx, col_x, y, col_w);
          break;
        case SettingsPage::chat:
          render_page_chat(ctx, state, md_cache, cbs, bctx, col_x, y, col_w);
          break;
        case SettingsPage::providers:
          render_page_providers(ctx, snap, state, bctx, col_x, y, col_w);
          break;
        case SettingsPage::models:
          render_page_models(ctx, intents, snap, state, bctx, col_x, y, col_w);
          break;
        case SettingsPage::permissions:
          render_page_permissions(ctx, intents, snap, state, bctx, col_x, y, col_w);
          break;
        case SettingsPage::memory:
          render_page_memory(ctx, intents, snap, state, cbs, bctx, col_x, y, col_w);
          break;
        case SettingsPage::storage:
          render_page_storage(ctx, intents, snap, state, bctx, col_x, y, col_w);
          break;
        case SettingsPage::shortcuts:
          render_page_shortcuts(ctx, state, bctx, col_x, y, col_w);
          break;
        case SettingsPage::about:
          render_page_about(ctx, snap, state, cbs, bctx, col_x, y, col_w);
          break;
      }
    }
  }

  y += 24.0F;
  ctx.dl.set_opacity(body_base_op);
  const float body_content_h = y - start_y + 18.0F;
  const float body_max_y = std::max(0.0F, body_content_h - body_vp.h);
  draw_scroll_fade(ctx.dl, body_vp, th.surface, rendered_scroll_y, 16.0F);
  const float bottom_rem = body_max_y - rendered_scroll_y;
  if (bottom_rem > 2.0F && body_vp.w > 0.0F && body_vp.h > 24.0F) {
    constexpr float kBotFadeH = 22.0F;
    const float strength = std::clamp(bottom_rem / 28.0F, 0.0F, 1.0F);
    ctx.dl.rect_gradient(Rect{body_vp.x, body_vp.y + body_vp.h - kBotFadeH, body_vp.w, kBotFadeH},
                         0.0F,
                         th.surface.with_alpha(0.0F),
                         th.surface.with_alpha(strength));
  }
  ctx.pop_clip();

  state.body_scroll.set_bounds(body_content_h, body_vp.h);
  if (!searching && state.pending_highlight_scroll && bctx.highlight_target_offset.has_value()) {
    const float target_scroll = std::max(0.0F, *bctx.highlight_target_offset - 24.0F);
    state.body_scroll.scroll_to(target_scroll, true);
    state.pending_highlight_scroll = false;
    state.last_scrolled_highlight_id = state.highlight_setting_id;
  }
  if (std::abs(state.body_scroll.scroll_y - rendered_scroll_y) > 0.5F) {
    ctx.request_frame(FrameDemand::active);
  }

  if (is_open) {
    if (!model_popover_open) {
      ctx.register_scroll_region(body_vp, &state.body_scroll);
    }
    draw_scrollbar(ctx, body_vp, state.body_scroll, kSettingsBodyScrollId);
  }
  ctx.input_blocked = prev_input_blocked;

  // Deferred model select popover anchored strictly within the clipped body viewport
  if (model_popover_open && bctx.model_anchor.w > 0.0F) {
    const Rect clipped_anchor = intersect_rect(bctx.model_anchor, body_vp);
    if (clipped_anchor.w <= 4.0F || clipped_anchor.h <= 4.0F) {
      state.model_dropdown_open = false;
    } else {
      std::vector<std::string> models = snap.settings.available_models;
      if (models.empty()) {
        models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
      }
      if (!snap.settings.model_name.empty() && !std::ranges::contains(models, snap.settings.model_name)) {
        models.insert(models.begin(), snap.settings.model_name);
      }
      draw_select_popover(
          ctx,
          clipped_anchor,
          models,
          snap.settings.model_name,
          [&intents, eff = snap.settings.reasoning_effort](std::string picked) {
            intents.push(SetModelAndEffortIntent{
                .model = picked,
                .effort = eff,
                .toast_message = std::format("Model: {}", picked),
            });
          },
          [&state]() { state.model_dropdown_open = false; },
          kModelSelectId);
    }
  }

  ctx.dl.set_opacity(prev_op);
}

}  // namespace orangutan::vkui
