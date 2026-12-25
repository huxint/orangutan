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

[[nodiscard]] int score_candidate(std::string_view title,
                                  std::string_view subtitle,
                                  std::string_view category,
                                  std::string_view extra_match,
                                  std::string_view query) noexcept {
  if (query.empty()) {
    return 0;
  }
  const int s_title = palette_fuzzy_score(title, query);
  const int s_sub = palette_fuzzy_score(subtitle, query);
  const int s_cat = palette_fuzzy_score(category, query);
  const int s_extra = extra_match.empty() ? -1 : palette_fuzzy_score(extra_match, query);
  return std::max({s_title >= 0 ? s_title + 300 : -1,
                   s_sub >= 0 ? s_sub + 100 : -1,
                   s_cat >= 0 ? s_cat : -1,
                   s_extra >= 0 ? s_extra - 50 : -1});
}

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

int palette_fuzzy_score(std::string_view text, std::string_view query) noexcept {
  if (query.empty()) {
    return 0;
  }
  if (text.empty()) {
    return -1;
  }
  if (istarts_with(text, query)) {
    return 1000 - static_cast<int>(std::min<std::size_t>(text.size(), 200U));
  }
  if (icontains(text, query)) {
    return 600 - static_cast<int>(std::min<std::size_t>(text.size(), 200U));
  }
  // Ordered subsequence match with word-boundary and consecutive-run bonuses.
  std::size_t qi = 0U;
  int score = 100;
  int consecutive = 0;
  for (std::size_t ti = 0U; ti < text.size() && qi < query.size(); ++ti) {
    if (ascii_lower(text[ti]) == ascii_lower(query[qi])) {
      ++qi;
      ++consecutive;
      score += consecutive * 12;
      if (ti == 0U || text[ti - 1U] == ' ' || text[ti - 1U] == '/' || text[ti - 1U] == '_' || text[ti - 1U] == '-') {
        score += 24;
      }
    } else {
      consecutive = 0;
    }
  }
  return (qi == query.size()) ? score : -1;
}

std::vector<PaletteEntry> build_palette_entries(const AgentSnapshot& snap,
                                                std::string_view query,
                                                const CommandPaletteCallbacks& cbs,
                                                const std::vector<std::string>& recent_ids) {
  struct ScoredEntry {
    PaletteEntry entry;
    int score{0};
  };
  std::vector<ScoredEntry> scored;
  scored.reserve(32U + snap.conversations.size() + snap.coding_threads.size());

  auto push_if_match = [&scored, query](PaletteEntry entry, std::string_view extra_match = {}) {
    const int best = score_candidate(entry.title, entry.subtitle, entry.category, extra_match, query);
    if (best >= 0) {
      scored.push_back(ScoredEntry{.entry = std::move(entry), .score = best});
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
      {.view = NavView::usage, .title = "Usage", .subtitle = "Analytics & Cost", .icon = IconKind::rail_usage},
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
          .title = "Toggle Sidebar",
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
  if (query.empty()) {
    std::size_t default_files = 0U;
    for (const WorkspaceFileEntry& file : snap.workspace_files) {
      if (file.is_dir) {
        continue;
      }
      const std::string entry_id = "file." + file.rel_path;
      const bool is_recent = std::ranges::contains(recent_ids, entry_id);
      if (default_files >= max_files && !is_recent) {
        continue;
      }
      if (!is_recent) {
        ++default_files;
      }
      scored.push_back(ScoredEntry{
          .entry =
              PaletteEntry{
                  .id = entry_id,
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
              },
          .score = 0,
      });
    }
  } else {
    struct RankedFile {
      const WorkspaceFileEntry* file;
      int score;
    };
    std::vector<RankedFile> ranked_files;
    ranked_files.reserve(std::min<std::size_t>(snap.workspace_files.size(), 64U));
    for (const WorkspaceFileEntry& file : snap.workspace_files) {
      if (file.is_dir) {
        continue;
      }
      const int score = score_candidate(file.name, file.rel_path, "File", file.rel_path, query);
      if (score >= 0) {
        ranked_files.push_back(RankedFile{.file = &file, .score = score});
      }
    }
    std::ranges::stable_sort(ranked_files,
                             [](const RankedFile& a, const RankedFile& b) noexcept { return a.score > b.score; });
    const std::size_t keep = std::min(max_files, ranked_files.size());
    for (std::size_t i = 0U; i < keep; ++i) {
      const WorkspaceFileEntry& file = *ranked_files[i].file;
      scored.push_back(ScoredEntry{
          .entry =
              PaletteEntry{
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
              },
          .score = ranked_files[i].score,
      });
    }
  }

  const std::size_t max_notes = query.empty() ? 3U : 10U;
  if (query.empty()) {
    std::size_t default_notes = 0U;
    for (const MemoryNoteView& note : snap.notes) {
      const std::string entry_id = "note." + note.id;
      const bool is_recent = std::ranges::contains(recent_ids, entry_id);
      if (default_notes >= max_notes && !is_recent) {
        continue;
      }
      if (!is_recent) {
        ++default_notes;
      }
      scored.push_back(ScoredEntry{
          .entry =
              PaletteEntry{
                  .id = entry_id,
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
              },
          .score = 0,
      });
    }
  } else {
    struct RankedNote {
      const MemoryNoteView* note;
      int score;
    };
    std::vector<RankedNote> ranked_notes;
    ranked_notes.reserve(std::min<std::size_t>(snap.notes.size(), 32U));
    for (const MemoryNoteView& note : snap.notes) {
      const std::string_view sub = note.scope == "shared" ? "Shared" : "Personal";
      const int score = score_candidate(note.title, sub, "Memory", note.body, query);
      if (score >= 0) {
        ranked_notes.push_back(RankedNote{.note = &note, .score = score});
      }
    }
    std::ranges::stable_sort(ranked_notes,
                             [](const RankedNote& a, const RankedNote& b) noexcept { return a.score > b.score; });
    const std::size_t keep = std::min(max_notes, ranked_notes.size());
    for (std::size_t i = 0U; i < keep; ++i) {
      const MemoryNoteView& note = *ranked_notes[i].note;
      scored.push_back(ScoredEntry{
          .entry =
              PaletteEntry{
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
              },
          .score = ranked_notes[i].score,
      });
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
    std::ranges::stable_sort(scored,
                             [](const ScoredEntry& a, const ScoredEntry& b) noexcept { return a.score > b.score; });
  } else if (!recent_ids.empty()) {
    auto recency_rank = [&recent_ids](const std::string& id) noexcept -> std::size_t {
      const auto it = std::ranges::find(recent_ids, id);
      return it != recent_ids.end() ? static_cast<std::size_t>(it - recent_ids.begin()) : recent_ids.size();
    };
    std::ranges::stable_sort(scored, [&recency_rank](const ScoredEntry& a, const ScoredEntry& b) noexcept {
      return recency_rank(a.entry.id) < recency_rank(b.entry.id);
    });
  }

  std::vector<PaletteEntry> out;
  out.reserve(scored.size());
  for (auto& se : scored) {
    out.push_back(std::move(se.entry));
  }
  return out;
}

void render_command_palette(UiCtx& ctx,
                            const AgentSnapshot& snap,
                            CommandPaletteState& state,
                            const CommandPaletteCallbacks& cbs) {
  const float palette_t = std::clamp(ctx.spring(kPaletteOpenId, state.open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (!state.open && palette_t <= 0.005F) {
    state.was_open = false;
    state.last_mouse_x = -1.0F;
    state.last_mouse_y = -1.0F;
    state.cache_valid = false;
    state.cached_entries.clear();
    return;
  }

  std::optional<ScopedSuppressOverlayInput> suppress_input;
  if (!state.open) {
    state.was_open = false;
    state.last_mouse_x = -1.0F;
    state.last_mouse_y = -1.0F;
    suppress_input.emplace(ctx);
  }

  const Theme& th = ctx.theme;
  const Rect full_win{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};

  ctx.dl.rect(full_win, 0.0F, Color{0.0F, 0.0F, 0.0F, (th.dark ? 0.42F : 0.22F) * palette_t});
  if (state.open) {
    ctx.scroll_regions.clear();
    ctx.add_hit(full_win, cbs.on_close, CursorKind::arrow);
    ctx.add_context_menu(full_win, []() { return std::vector<ContextMenuItem>{}; });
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

  const bool cache_hit = state.cache_valid && snap.revision != 0ULL && state.cached_revision == snap.revision &&
                         state.cached_query == query && state.cached_dark_mode == cbs.dark_mode &&
                         state.cached_settings_page == cbs.active_settings_page &&
                         state.cached_recent_ids == state.recent_ids;
  if (!cache_hit) {
    state.cached_entries = build_palette_entries(snap, query, cbs, state.recent_ids);
    state.cached_revision = snap.revision;
    state.cached_query = query;
    state.cached_dark_mode = cbs.dark_mode;
    state.cached_settings_page = cbs.active_settings_page;
    state.cached_recent_ids = state.recent_ids;
    state.cache_valid = (snap.revision != 0ULL);
  }
  const std::vector<PaletteEntry>& entries = state.cached_entries;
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

  bool mouse_moved = false;
  if (state.open) {
    if (!state.was_open) {
      state.was_open = true;
    } else if (state.last_mouse_x >= 0.0F && state.last_mouse_y >= 0.0F) {
      mouse_moved =
          std::abs(ctx.mouse_x - state.last_mouse_x) > 0.5F || std::abs(ctx.mouse_y - state.last_mouse_y) > 0.5F;
    }
    state.last_mouse_x = ctx.mouse_x;
    state.last_mouse_y = ctx.mouse_y;
  }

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
    const Rect sel_rect{list_vp.x + kRowInset,
                        list_vp.y + kListPadY - state.scroll.scroll_y + anim_sel_y,
                        row_w,
                        kRowH};
    ctx.dl.rect(sel_rect, kRowRadius, th.accent.with_alpha(th.dark ? 0.16F : 0.10F));

    for (int i = 0; i < count; ++i) {
      const float ry = list_vp.y + kListPadY - state.scroll.scroll_y + static_cast<float>(i) * (kRowH + kRowGap);
      if (ry + kRowH < list_vp.y - 4.0F || ry > list_vp.y + list_vp.h + 4.0F) {
        continue;
      }
      const PaletteEntry& entry = entries[static_cast<std::size_t>(i)];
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
        draw_avatar_companion(ctx,
                              icon_cx,
                              icon_cy,
                              22.0F,
                              *entry.companion,
                              CompanionMood::idle,
                              cbs.animate_companions);
      } else {
        ctx.dl.icon(entry.icon, icon_cx, icon_cy, 15.0F, selected ? th.accent : th.subtext);
      }

      float right_edge = row.x + row.w - 10.0F;
      const float cat_w = ctx.atlas.measure_text(entry.category, type::meta, FontStyle::medium) + 12.0F;
      const Rect cat_pill{right_edge - cat_w, row.center_y() - 9.5F, cat_w, 19.0F};
      ctx.dl.rect(cat_pill, 5.5F, selected ? th.surface : th.fill(1.0F));
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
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
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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
            [&state, eid = entry.id, on_close = cbs.on_close, act = entry.action]() {
              std::erase(state.recent_ids, eid);
              state.recent_ids.insert(state.recent_ids.begin(), eid);
              if (state.recent_ids.size() > 6U) {
                state.recent_ids.resize(6U);
              }
              state.cache_valid = false;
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
  const std::string_view hint_lbl = footer.w >= 380.0F ? std::string_view{"↑↓ Navigate · Enter Open · Esc Close"}
                                                       : std::string_view{"↑↓ · Enter · Esc"};
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       footer.x + 14.0F,
                       footer.y,
                       footer.h,
                       hint_lbl,
                       type::meta,
                       th.muted,
                       FontStyle::regular);
  const std::string count_lbl = std::format("{} {}", count, count == 1 ? "result" : "results");
  const float count_w = ctx.atlas.measure_text(count_lbl, type::meta, FontStyle::mono);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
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
