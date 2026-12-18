#include "view/command_palette.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kPaletteOpenId = widget_id("palette.open");
constexpr std::uint64_t kPaletteSelYId = widget_id("palette.sel_y");
constexpr std::uint64_t kPaletteCardWId = widget_id("palette.card_w");
constexpr std::uint64_t kPaletteTopYId = widget_id("palette.top_y");
constexpr std::uint64_t kPaletteScrollId = widget_id("palette.scroll");

[[nodiscard]] std::string_view compact_conv_title(const ConversationSummary& conv) noexcept {
  if (conv.kind == ConversationKind::employee_dm) {
    constexpr std::string_view kSep = " \xC2\xB7 ";
    if (const std::size_t pos = conv.title.find(kSep); pos != std::string::npos && pos > 0U) {
      return std::string_view{conv.title}.substr(0U, pos);
    }
  }
  return conv.title;
}

}  // namespace

std::vector<PaletteEntry>
build_palette_entries(const AgentSnapshot& snap, std::string_view query, const CommandPaletteCallbacks& cbs) {
  std::vector<PaletteEntry> raw;
  raw.reserve(32U + snap.conversations.size() + snap.coding_threads.size());

  auto push_if_match = [&raw, query](PaletteEntry entry, std::string_view extra_match = {}) {
    if (query.empty() || icontains(entry.title, query) || icontains(entry.subtitle, query) ||
        icontains(entry.category, query) || (!extra_match.empty() && icontains(extra_match, query))) {
      raw.push_back(std::move(entry));
    }
  };

  struct ViewEntrySpec {
    NavView view;
    std::string_view title;
    std::string_view subtitle;
    IconKind icon;
  };
  constexpr std::array<ViewEntrySpec, 7> kViewSpecs{{
      {.view = NavView::chat, .title = "Chats", .subtitle = "Ctrl+1", .icon = IconKind::rail_chats},
      {.view = NavView::tasks, .title = "Tasks", .subtitle = "Ctrl+2", .icon = IconKind::rail_tasks},
      {.view = NavView::routines, .title = "Routines", .subtitle = "Tasks · Routines", .icon = IconKind::rail_routines},
      {.view = NavView::agents, .title = "Agents", .subtitle = "Ctrl+3", .icon = IconKind::rail_agents},
      {.view = NavView::usage, .title = "Usage", .subtitle = "Agents · Usage", .icon = IconKind::rail_usage},
      {.view = NavView::files, .title = "Library", .subtitle = "Ctrl+4", .icon = IconKind::rail_files},
      {.view = NavView::memory, .title = "Memory", .subtitle = "Library · Memory", .icon = IconKind::rail_memory},
  }};
  for (const ViewEntrySpec& vs : kViewSpecs) {
    push_if_match(PaletteEntry{
        .id = std::format("view.{}", static_cast<int>(vs.view)),
        .category = "View",
        .title = std::string{vs.title},
        .subtitle = std::string{vs.subtitle},
        .icon = vs.icon,
        .companion = std::nullopt,
        .action =
            [cb = cbs.on_select_view, next = vs.view]() {
              if (cb) {
                cb(next);
              }
            },
    });
  }

  push_if_match(
      PaletteEntry{
          .id = "action.new_chat",
          .category = "Action",
          .title = "New Chat",
          .subtitle = "Ctrl+N",
          .icon = IconKind::new_chat,
          .companion = std::nullopt,
          .action = cbs.on_new_chat,
      },
      "create compose conversation start fresh");

  push_if_match(
      PaletteEntry{
          .id = "action.settings",
          .category = "Action",
          .title = "Open Settings",
          .subtitle = "Ctrl+,",
          .icon = IconKind::rail_settings,
          .companion = std::nullopt,
          .action =
              [cb = cbs.on_open_settings, page = cbs.active_settings_page]() {
                if (cb) {
                  cb(page, {});
                }
              },
      },
      "preferences options config");

  push_if_match(
      PaletteEntry{
          .id = "action.theme",
          .category = "Action",
          .title = cbs.dark_mode ? "Switch to Light theme" : "Switch to Dark theme",
          .subtitle = "Ctrl+Shift+T",
          .icon = cbs.dark_mode ? IconKind::sun : IconKind::moon,
          .companion = std::nullopt,
          .action = cbs.on_toggle_theme,
      },
      "appearance dark light mode color");

  push_if_match(
      PaletteEntry{
          .id = "action.inspector",
          .category = "Action",
          .title = "Toggle Right Inspector",
          .subtitle = "Ctrl+I",
          .icon = IconKind::sidebar_right,
          .companion = std::nullopt,
          .action = cbs.on_toggle_inspector,
      },
      "panel threads context team");

  push_if_match(
      PaletteEntry{
          .id = "action.sidebar",
          .category = "Action",
          .title = "Toggle Chats Sidebar",
          .subtitle = "Ctrl+B",
          .icon = IconKind::sidebar_left,
          .companion = std::nullopt,
          .action = cbs.on_toggle_sidebar,
      },
      "panel conversations rooms channels");

  for (const ConversationSummary& conv : snap.conversations) {
    std::string role_hint = conv.subtitle;
    if (conv.avatar_companion.has_value() && role_hint.empty()) {
      role_hint = std::string{companion_profile(*conv.avatar_companion).role_title};
    }
    const IconKind conv_icon = (conv.kind == ConversationKind::channel) ? IconKind::hash : IconKind::chat;
    push_if_match(
        PaletteEntry{
            .id = "conv." + conv.id,
            .category = (conv.kind == ConversationKind::employee_dm) ? "Agent" : "Chat",
            .title = std::string{compact_conv_title(conv)},
            .subtitle = role_hint,
            .icon = conv_icon,
            .companion = conv.avatar_companion,
            .action =
                [cb = cbs.on_select_conversation, cid = conv.id]() {
                  if (cb) {
                    cb(cid);
                  }
                },
        },
        conv.title);
  }

  for (const CodingThreadView& thread : snap.coding_threads) {
    const std::string sub = !thread.pr_tag.empty() ? thread.pr_tag : thread.model_label;
    push_if_match(
        PaletteEntry{
            .id = "thread." + thread.id,
            .category = "Thread",
            .title = thread.title,
            .subtitle = sub,
            .icon = IconKind::git_branch,
            .companion = thread.assignee,
            .action =
                [cb = cbs.on_select_thread, tid = thread.id]() {
                  if (cb) {
                    cb(tid);
                  }
                },
        },
        thread.summary);
  }

  const std::size_t max_files = query.empty() ? 5U : 12U;
  std::size_t files_added = 0U;
  for (const WorkspaceFileEntry& file : snap.workspace_files) {
    if (file.is_dir) {
      continue;
    }
    if (!query.empty() && !icontains(file.name, query) && !icontains(file.rel_path, query) &&
        !icontains("File", query)) {
      continue;
    }
    raw.push_back(PaletteEntry{
        .id = "file." + file.rel_path,
        .category = "File",
        .title = file.name,
        .subtitle = file.rel_path,
        .icon = IconKind::file_code,
        .companion = std::nullopt,
        .action =
            [cb = cbs.on_open_file, rel = file.rel_path]() {
              if (cb) {
                cb(rel);
              }
            },
    });
    ++files_added;
    if (files_added >= max_files) {
      break;
    }
  }

  const std::size_t max_notes = query.empty() ? 3U : 10U;
  std::size_t notes_added = 0U;
  for (const MemoryNoteView& note : snap.notes) {
    if (!query.empty() && !icontains(note.title, query) && !icontains(note.body, query) &&
        !icontains("Memory", query)) {
      continue;
    }
    raw.push_back(PaletteEntry{
        .id = "note." + note.id,
        .category = "Memory",
        .title = note.title,
        .subtitle = note.scope == "shared" ? "Shared" : "Personal",
        .icon = IconKind::memory,
        .companion = std::nullopt,
        .action =
            [cb = cbs.on_open_memory_note, nid = note.id]() {
              if (cb) {
                cb(nid);
              }
            },
    });
    ++notes_added;
    if (notes_added >= max_notes) {
      break;
    }
  }

  for (const SettingSpec& spec : kSettingSpecs) {
    const SettingsPageSpec& pspec = settings_page_spec(spec.page);
    const std::string extra = std::format("{} {} {}", spec.keywords, spec.description, pspec.slug);
    push_if_match(
        PaletteEntry{
            .id = std::format("settings.{}.{}", pspec.slug, spec.id),
            .category = "Setting",
            .title = std::string{spec.title},
            .subtitle = std::string{pspec.title},
            .icon = pspec.icon,
            .companion = std::nullopt,
            .action =
                [cb = cbs.on_open_settings, page = spec.page, sid = std::string{spec.id}]() {
                  if (cb) {
                    cb(page, sid);
                  }
                },
        },
        extra);
  }

  if (!query.empty()) {
    auto rank_entry = [query](const PaletteEntry& e) noexcept -> int {
      if (istarts_with(e.title, query)) {
        return 0;
      }
      if (icontains(e.title, query)) {
        return 1;
      }
      if (icontains(e.subtitle, query)) {
        return 2;
      }
      return 3;
    };
    std::ranges::stable_sort(raw, [&rank_entry](const PaletteEntry& a, const PaletteEntry& b) noexcept {
      return rank_entry(a) < rank_entry(b);
    });
  }

  return raw;
}

void render_command_palette(UiCtx& ctx,
                            const AgentSnapshot& snap,
                            CommandPaletteState& state,
                            const CommandPaletteCallbacks& cbs) {
  const float palette_t =
      std::clamp(ctx.spring(kPaletteOpenId, state.open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (!state.open && palette_t <= 0.005F) {
    return;
  }

  const Theme& th = ctx.theme;
  const Rect full_win{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};

  ctx.dl.rect(full_win, 0.0F, Color{0.0F, 0.0F, 0.0F, (th.dark ? 0.42F : 0.22F) * palette_t});
  if (state.open) {
    ctx.add_hit(full_win, cbs.on_close, CursorKind::arrow);
  }

  const std::string query = trim_copy(state.editor.text());
  if (query != state.last_query) {
    state.last_query = query;
    state.selected_idx = 0;
    state.scroll.scroll_to(0.0F, true);
    if (ctx.motion != nullptr) {
      ctx.motion->snap_spring(kPaletteSelYId, 0.0F);
    }
  }

  std::vector<PaletteEntry> entries = build_palette_entries(snap, query, cbs);
  const int count = static_cast<int>(entries.size());
  state.selected_idx = count > 0 ? std::clamp(state.selected_idx, 0, count - 1) : 0;

  constexpr float kCardRadius = 14.0F;
  constexpr float kRowInset = 8.0F;
  constexpr float kRowRadius = concentric_radius(kCardRadius, kRowInset);
  constexpr float kHeaderH = 50.0F;
  constexpr float kFooterH = 30.0F;
  constexpr float kRowH = 38.0F;
  constexpr float kRowGap = 2.0F;
  constexpr float kListPadY = 6.0F;

  const float target_card_w = std::min(580.0F, std::max(280.0F, ctx.logical_w - 32.0F));
  const float target_top_offset = std::round(std::clamp(ctx.logical_h * 0.11F, 44.0F, 88.0F));
  const float card_w =
      std::min(ctx.logical_w - 24.0F, std::round(ctx.spring_px(kPaletteCardWId, target_card_w, kSpringResize, true)));
  const float top_offset = std::round(ctx.spring_px(kPaletteTopYId, target_top_offset, kSpringResize, true));
  constexpr float kVisibleRows = 8.0F;
  constexpr float kIdealListH = kListPadY * 2.0F + kVisibleRows * kRowH + (kVisibleRows - 1.0F) * kRowGap;
  const float max_list_h =
      std::max(120.0F, std::min(kIdealListH, ctx.logical_h - top_offset - kHeaderH - kFooterH - 24.0F));
  const float content_h = (count > 0) ? (kListPadY * 2.0F + static_cast<float>(count) * kRowH +
                                         static_cast<float>(std::max(0, count - 1)) * kRowGap)
                                      : 108.0F;
  const float list_h = std::min(max_list_h, content_h);
  const float card_h = kHeaderH + list_h + kFooterH;
  const float card_x = std::round((ctx.logical_w - card_w) * 0.5F);
  const float card_y = std::round(top_offset + (1.0F - palette_t) * 10.0F);
  const Rect card{card_x, card_y, card_w, card_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * palette_t);

  draw_elevated_surface(ctx, card, kCardRadius, ElevationTier::modal, th.surface);

  if (state.open) {
    ctx.add_hit(card, {}, CursorKind::arrow);
  }

  // Header: command icon + auto-focused search input + quiet Esc cap (zero hard divider below)
  const Rect header{card.x, card.y, card.w, kHeaderH};
  ctx.dl.icon(IconKind::command, header.x + 22.0F, header.center_y(), 15.0F, th.accent);

  const float esc_w = measure_kbd_chip(ctx, "Esc");
  const Rect esc_badge{header.x + header.w - 14.0F - esc_w, header.center_y() - 10.0F, esc_w, 20.0F};
  draw_kbd_chip(ctx, header.x + header.w - 14.0F, header.center_y(), "Esc");
  if (state.open) {
    ctx.add_hit(esc_badge, cbs.on_close, CursorKind::pointer);
  }

  const Rect input_rect{header.x + 40.0F,
                        header.y + 7.0F,
                        std::max(80.0F, esc_badge.x - (header.x + 40.0F) - 8.0F),
                        36.0F};
  draw_text_box(
      ctx,
      input_rect,
      state.editor,
      kPaletteSearchFocusId,
      "Jump to view, room, agent, file…",
      state.open && ctx.active_focus_id == kPaletteSearchFocusId,
      [on_focus = cbs.on_set_focus]() {
        if (on_focus) {
          on_focus(kPaletteSearchFocusId);
        }
      },
      type::body,
      true);

  // Results list viewport
  const Rect list_vp{card.x + 1.0F, header.y + header.h, card.w - 2.0F, list_h};
  state.scroll.set_bounds(content_h, list_vp.h);
  if (state.scroll_to_selected && count > 0) {
    const float item_top = kListPadY + static_cast<float>(state.selected_idx) * (kRowH + kRowGap);
    const float item_bottom = item_top + kRowH;
    if (item_top < state.scroll.target_y + kListPadY) {
      state.scroll.scroll_to(std::max(0.0F, item_top - kListPadY), false);
    } else if (item_bottom > state.scroll.target_y + list_vp.h - kListPadY) {
      state.scroll.scroll_to(item_bottom - list_vp.h + kListPadY, false);
    }
    state.scroll_to_selected = false;
  }
  state.scroll.step(ctx.dt_sec);

  const bool mouse_moved =
      std::abs(ctx.mouse_x - state.last_mouse_x) > 0.5F || std::abs(ctx.mouse_y - state.last_mouse_y) > 0.5F;
  state.last_mouse_x = ctx.mouse_x;
  state.last_mouse_y = ctx.mouse_y;

  ctx.push_clip(list_vp);
  if (count == 0) {
    draw_empty_state(ctx, list_vp, IconKind::search, "No matching results", "Try a view, room, agent, or setting");
  } else {
    if (state.open && mouse_moved && list_vp.contains(ctx.mouse_x, ctx.mouse_y)) {
      const float rel_y = (ctx.mouse_y - list_vp.y) + state.scroll.scroll_y - kListPadY;
      const int hov_idx = static_cast<int>(std::floor(rel_y / (kRowH + kRowGap)));
      if (hov_idx >= 0 && hov_idx < count) {
        state.selected_idx = hov_idx;
      }
    }

    const float row_right_pad = state.scroll.can_scroll() ? 14.0F : kRowInset;
    const float row_w = std::max(40.0F, list_vp.w - kRowInset - row_right_pad);
    const float target_sel_y = static_cast<float>(state.selected_idx) * (kRowH + kRowGap);
    const float anim_sel_y = ctx.spring(kPaletteSelYId, target_sel_y, kSpringSnappy);
    const Rect sel_rect{list_vp.x + kRowInset, list_vp.y + kListPadY - state.scroll.scroll_y + anim_sel_y, row_w, kRowH};
    ctx.dl.rect(sel_rect, kRowRadius, th.accent.with_alpha(th.dark ? 0.16F : 0.10F));

    for (int i = 0; i < count; ++i) {
      const float ry = list_vp.y + kListPadY - state.scroll.scroll_y + static_cast<float>(i) * (kRowH + kRowGap);
      if (ry + kRowH < list_vp.y - 4.0F || ry > list_vp.y + list_vp.h + 4.0F) {
        continue;
      }
      PaletteEntry& entry = entries[static_cast<std::size_t>(i)];
      const Rect row{list_vp.x + kRowInset, ry, row_w, kRowH};
      const bool selected = (i == state.selected_idx);
      const bool hovered = state.open && ctx.is_hovered(row);
      const float row_hov_t =
          ctx.smooth(widget_id("palette.row.hov", widget_id(entry.id)), (!selected && hovered) ? 1.0F : 0.0F, 20.0F);
      if (row_hov_t > 0.005F) {
        ctx.dl.rect(row, kRowRadius, th.fill(1.15F * row_hov_t));
      }

      const float icon_cx = row.x + 19.0F;
      const float icon_cy = row.center_y();
      if (entry.companion.has_value() && entry.category != "Thread") {
        draw_avatar_companion(ctx, icon_cx, icon_cy, 22.0F, *entry.companion, CompanionMood::idle, cbs.animate_companions);
      } else {
        ctx.dl.icon(entry.icon, icon_cx, icon_cy, 15.0F, selected ? th.accent : th.subtext);
      }

      float right_edge = row.x + row.w - 10.0F;
      const float cat_w = ctx.atlas.measure_text(entry.category, type::meta, FontStyle::medium) + 12.0F;
      const Rect cat_pill{right_edge - cat_w, row.center_y() - 9.5F, cat_w, 19.0F};
      ctx.dl.rect(cat_pill, 5.5F, selected ? th.surface : th.fill(1.0F));
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     cat_pill.x + 6.0F,
                                     cat_pill.y,
                                     cat_pill.h,
                                     entry.category,
                                     type::meta,
                                     selected ? th.accent : th.muted,
                                     FontStyle::medium);
      right_edge = cat_pill.x - 8.0F;

      const float title_x = row.x + 38.0F;
      const float total_text_w = std::max(40.0F, right_edge - title_x);
      float sub_w = 0.0F;
      if (!entry.subtitle.empty() && total_text_w > 140.0F) {
        const FontStyle sub_style = (entry.category == "View" || entry.category == "Action" || entry.category == "File")
                                        ? FontStyle::mono
                                        : FontStyle::regular;
        const float max_sub_w = std::min(190.0F, total_text_w * 0.46F);
        const float nat_sub_w = ctx.atlas.measure_text(entry.subtitle, type::meta, sub_style);
        sub_w = std::min(nat_sub_w, max_sub_w);
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       right_edge - sub_w,
                                       row.y,
                                       row.h,
                                       entry.subtitle,
                                       type::meta,
                                       th.muted,
                                       sub_style,
                                       sub_w,
                                       true);
      }

      const float title_max_w = std::max(40.0F, total_text_w - (sub_w > 0.0F ? (sub_w + 12.0F) : 0.0F));
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     title_x,
                                     row.y,
                                     row.h,
                                     entry.title,
                                     type::ui,
                                     selected ? th.selected_text : th.text,
                                     selected ? FontStyle::semibold : FontStyle::medium,
                                     title_max_w,
                                     true);

      if (state.open) {
        ctx.add_hit(
            row,
            [on_close = cbs.on_close, act = std::move(entry.action)]() {
              if (on_close) {
                on_close();
              }
              if (act) {
                act();
              }
            },
            CursorKind::pointer);
      }
    }
  }
  ctx.pop_clip();

  if (state.open) {
    ctx.register_scroll_region(list_vp, &state.scroll);
    draw_scrollbar(ctx, list_vp, state.scroll, kPaletteScrollId);
  }

  // Quiet tonal footer strip (no hard divider line)
  const Rect footer{card.x + 1.0F, list_vp.y + list_vp.h, card.w - 2.0F, kFooterH - 1.0F};
  ctx.dl.rect_radii(footer, 0.0F, 0.0F, kCardRadius - 1.0F, kCardRadius - 1.0F, th.fill(0.75F));
  const std::string_view hint_lbl =
      footer.w >= 380.0F ? std::string_view{"↑↓ Navigate · Enter Open · Esc Close"}
                         : std::string_view{"↑↓ · Enter · Esc"};
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 footer.x + 14.0F,
                                 footer.y,
                                 footer.h,
                                 hint_lbl,
                                 type::meta,
                                 th.muted,
                                 FontStyle::regular);
  const std::string count_lbl = std::format("{} {}", count, count == 1 ? "result" : "results");
  const float count_w = ctx.atlas.measure_text(count_lbl, type::meta, FontStyle::mono);
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 footer.x + footer.w - 14.0F - count_w,
                                 footer.y,
                                 footer.h,
                                 count_lbl,
                                 type::meta,
                                 th.muted,
                                 FontStyle::mono);

  ctx.dl.set_opacity(prev_op);
}

}  // namespace orangutan::vkui
