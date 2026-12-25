#include "view/memory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kMemScrollId = widget_id("view.memory.scroll");
constexpr std::uint64_t kMemListScrollId = widget_id("view.memory.list_scroll");
constexpr std::uint64_t kMemSplitterId = widget_id("view.memory.splitter");
constexpr std::uint64_t kMemDetailEnterId = widget_id("view.memory.detail_enter");
constexpr std::uint64_t kMemSearchEditorId = widget_id("view.memory.search");
constexpr std::uint64_t kMemTitleEditorId = widget_id("view.memory.new_title");
constexpr std::uint64_t kMemBodyEditorId = widget_id("view.memory.new_body");
constexpr float kSubBarHeight = 38.0F;

[[nodiscard]] std::string flatten_preview(std::string_view body) {
  std::string out;
  out.reserve(std::min<std::size_t>(body.size(), 160U));
  bool prev_space = true;
  for (const char ch : body) {
    if (out.size() >= 156U)
      break;
    if (ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ') {
      if (!prev_space) {
        out.push_back(' ');
        prev_space = true;
      }
      continue;
    }
    if (out.empty() && (ch == '#' || ch == '-' || ch == '*' || ch == '>'))
      continue;
    out.push_back(ch);
    prev_space = false;
  }
  while (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

}  // namespace

TextEditor* active_editor(MemoryViewState& state, std::uint64_t focus_id) {
  if (focus_id == kMemSearchEditorId) {
    return &state.search_editor;
  }
  if (state.creating_note) {
    if (focus_id == kMemTitleEditorId) {
      return &state.title_editor;
    }
    if (focus_id == kMemBodyEditorId) {
      return &state.body_editor;
    }
  }
  return state.active_filter_editor(focus_id);
}

void render_memory_view(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        Rect area,
                        MemoryViewState& state,
                        md::MarkdownCache& md_cache,
                        const std::function<void(std::uint64_t)>& on_set_focus,
                        const std::function<void(std::string_view)>& on_prefill_prompt) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;

  const std::string_view query = state.search_editor.text();
  std::vector<std::size_t> matched_indices;
  matched_indices.reserve(snap.notes.size());
  for (std::size_t i = 0U; i < snap.notes.size(); ++i) {
    const MemoryNoteView& note = snap.notes[i];
    if (state.scope_filter == 1 && note.scope != "personal") {
      continue;
    }
    if (state.scope_filter == 2 && note.scope != "shared") {
      continue;
    }
    if (!query.empty() && !icontains(note.title, query) && !icontains(note.body, query)) {
      continue;
    }
    matched_indices.push_back(i);
  }

  // Preserve `selected_note_id` across transient search/scope filters; only replace or clear it if the note is gone.
  const bool selected_still_exists =
      !state.selected_note_id.empty() && std::ranges::contains(snap.notes, state.selected_note_id, &MemoryNoteView::id);
  std::optional<std::size_t> selected_idx;
  if (const auto it = std::ranges::find_if(
          matched_indices,
          [&notes = snap.notes, &id = state.selected_note_id](std::size_t idx) { return notes[idx].id == id; });
      it != matched_indices.end()) {
    selected_idx = *it;
  } else if (!matched_indices.empty()) {
    selected_idx = matched_indices.front();
    if (!selected_still_exists) {
      state.selected_note_id = snap.notes[*selected_idx].id;
    }
  } else if (!selected_still_exists) {
    state.selected_note_id.clear();
  }

  const float min_left = std::min(220.0F, area.w * 0.36F);
  const float max_left = std::max(min_left, std::min(420.0F, area.w - 300.0F));
  const VerticalSplitterSpec split_spec{
      .id = kMemSplitterId,
      .bounds = area,
      .default_size = 280.0F,
      .min_size = min_left,
      .max_size = max_left,
      .anchor_right = false,
  };
  const VerticalSplitterResult split_res = begin_vertical_splitter(ctx, split_spec, state.left_width, true);
  const float splitter_x = split_res.divider_x;

  const Rect left_pane{area.x + 10.0F,
                       area.y + 4.0F,
                       std::max(40.0F, splitter_x - area.x - 14.0F),
                       std::max(40.0F, area.h - 14.0F)};
  const Rect right_pane{splitter_x + 1.0F, area.y, std::max(0.0F, area.x + area.w - (splitter_x + 1.0F)), area.h};

  constexpr float kInset = 10.0F;
  const float ctrl_w = std::max(40.0F, left_pane.w - kInset * 2.0F);
  constexpr std::array<std::string_view, 3> kScopeFilters{"All", "Personal", "Shared"};
  const Rect scope_rect{left_pane.x + kInset, left_pane.y + kInset, ctrl_w, 28.0F};
  draw_segmented_control(
      ctx,
      scope_rect,
      kScopeFilters,
      std::clamp(state.scope_filter, 0, 2),
      [&state](int idx) { state.scope_filter = idx; },
      type::label);

  const Rect search_rect{left_pane.x + kInset, scope_rect.y + scope_rect.h + 8.0F, ctrl_w, 30.0F};
  draw_search_input(ctx,
                    search_rect,
                    state.search_editor,
                    kMemSearchEditorId,
                    "Search…",
                    ctx.active_focus_id == kMemSearchEditorId,
                    [on_set_focus]() {
                      if (on_set_focus) {
                        on_set_focus(kMemSearchEditorId);
                      }
                    });

  const float list_top = search_rect.y + search_rect.h + 8.0F;

  const Rect list_vp{left_pane.x, list_top, left_pane.w, std::max(0.0F, left_pane.y + left_pane.h - list_top - 4.0F)};
  state.list_scroll.step(ctx.dt_sec);
  ctx.push_clip(list_vp);

  constexpr float kNoteRowH = 62.0F;
  float ly = list_vp.y - state.list_scroll.scroll_y;
  const float list_start_y = ly;

  if (matched_indices.empty()) {
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       list_vp.x + 16.0F,
                       ly + 16.0F,
                       std::max(40.0F, list_vp.w - 32.0F),
                       snap.notes.empty() ? "No notes yet" : "No matching notes",
                       type::ui,
                       th.muted);
    ly += 44.0F;
  } else {
    for (const std::size_t note_idx : matched_indices) {
      const MemoryNoteView& note = snap.notes[note_idx];
      const bool selected = !state.creating_note && selected_idx.has_value() && (note_idx == *selected_idx);

      if (ly + kNoteRowH >= list_vp.y - 4.0F && ly <= list_vp.y + list_vp.h + 4.0F) {
        const Rect row_r{list_vp.x, ly, list_vp.w, kNoteRowH};
        const bool hovered = ctx.is_hovered(row_r);

        if (selected) {
          const Rect sel_box{row_r.x + 6.0F, row_r.y + 3.0F, std::max(24.0F, row_r.w - 12.0F), row_r.h - 6.0F};
          ctx.dl.rect(sel_box, 8.0F, th.selected);
        } else if (hovered) {
          const Rect hov_box{row_r.x + 6.0F, row_r.y + 3.0F, std::max(24.0F, row_r.w - 12.0F), row_r.h - 6.0F};
          ctx.dl.rect(hov_box, 8.0F, th.hover.with_alpha(0.68F));
        }

        const bool is_shared = (note.scope == "shared");
        const Color scope_col = is_shared ? th.accent : th.green;
        const std::string_view scope_lbl = is_shared ? "Shared" : "Personal";
        const float scope_tw = ctx.atlas.measure_text(scope_lbl, type::meta, FontStyle::medium);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             row_r.x + row_r.w - 14.0F - scope_tw,
                             row_r.y + 10.0F,
                             20.0F,
                             scope_lbl,
                             type::meta,
                             scope_col.with_alpha(0.88F),
                             FontStyle::medium);

        const float title_x = row_r.x + 14.0F;
        const float title_avail = std::max(32.0F, row_r.w - 14.0F - scope_tw - 24.0F);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             title_x,
                             row_r.y + 10.0F,
                             20.0F,
                             note.title,
                             type::ui,
                             selected ? th.selected_text : th.text,
                             FontStyle::semibold,
                             title_avail,
                             true);

        const std::string preview = note.body.empty() ? "Empty" : flatten_preview(note.body);
        draw_text_ellipsis(ctx.dl,
                           ctx.atlas,
                           title_x,
                           row_r.y + 34.0F,
                           std::max(32.0F, row_r.w - 28.0F),
                           preview,
                           type::label,
                           th.muted,
                           note.body.empty() ? FontStyle::italic : FontStyle::regular);

        ctx.add_hit(
            row_r,
            [&state, motion = ctx.motion, notes = snap.notes, note_idx]() {
              if (note_idx >= notes.size()) {
                return;
              }
              const std::string& id = notes[note_idx].id;
              if (state.selected_note_id != id) {
                state.selected_note_id = id;
                if (motion != nullptr) {
                  motion->snap_spring(kMemDetailEnterId, 0.0F);
                }
              }
              state.creating_note = false;
              state.editing_note_id.clear();
              state.editing_original_scope.clear();
              state.scroll.scroll_to(0.0F, true);
            },
            CursorKind::pointer);
      }
      ly += kNoteRowH;
    }
  }

  ly += 12.0F;
  ctx.pop_clip();

  state.list_scroll.set_bounds(ly - list_start_y, list_vp.h);
  ctx.register_scroll_region(list_vp, &state.list_scroll);
  draw_scrollbar(ctx, list_vp, state.list_scroll, kMemListScrollId);

  if (right_pane.w > 40.0F) {
    const ContentColumn col =
        smooth_content_column(ctx, widget_id("memory.detail.col_x"), right_pane, 740.0F, 16.0F, 44.0F, 10.0F);
    const float doc_w = std::max(180.0F, col.w);
    const float doc_x = std::round(col.x);

    if (state.creating_note) {
      const bool is_editing = !state.editing_note_id.empty();
      const Rect dhead{right_pane.x, right_pane.y, right_pane.w, kSubBarHeight};
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           doc_x,
                           dhead.y,
                           dhead.h,
                           is_editing ? "Edit note" : "New note",
                           type::ui,
                           th.text,
                           FontStyle::semibold);
      constexpr std::array<std::string_view, 2> kNewScopes{"Personal", "Shared"};
      const float scope_seg_w = std::min(156.0F, std::max(116.0F, doc_w * 0.30F));
      draw_segmented_control(
          ctx,
          Rect{doc_x + doc_w - scope_seg_w, dhead.y + (kSubBarHeight - 26.0F) * 0.5F, scope_seg_w, 26.0F},
          kNewScopes,
          std::clamp(state.new_scope_idx, 0, 1),
          [&state](int idx) { state.new_scope_idx = idx; },
          type::meta);

      const Rect body_vp{right_pane.x,
                         dhead.y + kSubBarHeight,
                         right_pane.w,
                         std::max(0.0F, right_pane.h - kSubBarHeight)};
      state.scroll.step(ctx.dt_sec);
      ctx.push_clip(body_vp);

      float ry = body_vp.y + 24.0F - state.scroll.scroll_y;
      const float start_ry = ry;

      draw_text(ctx.dl, ctx.atlas, doc_x, ry, "Title", type::label, th.subtext, FontStyle::medium);
      ry += 20.0F;
      draw_text_box(
          ctx,
          Rect{doc_x, ry, doc_w, 34.0F},
          state.title_editor,
          kMemTitleEditorId,
          "Note title",
          ctx.active_focus_id == kMemTitleEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kMemTitleEditorId);
            }
          },
          type::ui);
      ry += 48.0F;

      draw_text(ctx.dl, ctx.atlas, doc_x, ry, "Content", type::label, th.subtext, FontStyle::medium);
      ry += 20.0F;
      const float body_h = std::clamp(body_vp.h - 200.0F, 160.0F, 380.0F);
      draw_text_box(
          ctx,
          Rect{doc_x, ry, doc_w, body_h},
          state.body_editor,
          kMemBodyEditorId,
          "Markdown…",
          ctx.active_focus_id == kMemBodyEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kMemBodyEditorId);
            }
          },
          type::ui);
      ry += body_h + 16.0F;

      const bool has_title = !trim_copy(state.title_editor.text()).empty();
      const bool has_body = !trim_copy(state.body_editor.text()).empty();
      const bool can_save = has_title && has_body;
      if (has_title && !has_body) {
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             doc_x,
                             ry,
                             30.0F,
                             "Add note content to save",
                             type::meta,
                             th.amber,
                             FontStyle::regular);
      }
      draw_button(
          ctx,
          Rect{doc_x + doc_w - 92.0F, ry, 92.0F, 30.0F},
          "Save",
          ButtonVariant::primary,
          [&intents, &state]() {
            const std::string title = trim_copy(state.title_editor.text());
            const std::string body = trim_copy(state.body_editor.text());
            if (title.empty() || body.empty()) {
              return;
            }
            const std::string scope = (state.new_scope_idx == 1) ? "shared" : "personal";
            if (!state.editing_note_id.empty()) {
              intents.push(UpdateMemoryNoteIntent{
                  .id = state.editing_note_id,
                  .title = title,
                  .body = body,
                  .scope = scope,
                  .old_scope = state.editing_original_scope,
              });
            } else {
              intents.push(AddMemoryNoteIntent{
                  .title = title,
                  .body = body,
                  .scope = scope,
                  .toast_message = "Note saved",
              });
            }
            state.title_editor.clear();
            state.body_editor.clear();
            state.editing_note_id.clear();
            state.editing_original_scope.clear();
            state.creating_note = false;
          },
          IconKind::check,
          can_save);
      draw_button(ctx, Rect{doc_x + doc_w - 174.0F, ry, 74.0F, 30.0F}, "Cancel", ButtonVariant::ghost, [&state]() {
        state.creating_note = false;
        state.editing_note_id.clear();
        state.editing_original_scope.clear();
      });

      ry += 52.0F;
      ctx.pop_clip();

      state.scroll.set_bounds(ry - start_ry + 24.0F, body_vp.h);
      ctx.register_scroll_region(body_vp, &state.scroll);
      draw_scrollbar(ctx, body_vp, state.scroll, kMemScrollId);
    } else if (!selected_idx.has_value()) {
      ctx.push_clip(right_pane);
      if (snap.notes.empty()) {
        draw_empty_state(ctx,
                         Rect{right_pane.x, right_pane.y, right_pane.w, std::max(140.0F, right_pane.h - 48.0F)},
                         IconKind::memory,
                         "No memory notes yet",
                         "Save persistent preferences, decisions, and workspace conventions");
        constexpr float kCtaW = 118.0F;
        draw_button(
            ctx,
            Rect{right_pane.center_x() - kCtaW * 0.5F, right_pane.center_y() + 46.0F, kCtaW, 32.0F},
            "New note",
            ButtonVariant::primary,
            [&state, on_set_focus]() {
              state.creating_note = true;
              state.editing_note_id.clear();
              state.editing_original_scope.clear();
              state.title_editor.clear();
              state.body_editor.clear();
              if (on_set_focus) {
                on_set_focus(kMemTitleEditorId);
              }
            },
            IconKind::plus);
      } else {
        draw_empty_state(ctx, right_pane, IconKind::search, "No matching notes", "Try another search query or scope");
      }
      ctx.pop_clip();
    } else {
      const std::size_t note_idx = *selected_idx;
      const MemoryNoteView& note = snap.notes[note_idx];
      const bool is_shared = (note.scope == "shared");

      const Rect dhead{right_pane.x, right_pane.y, right_pane.w, kSubBarHeight};
      const float col_right = doc_x + doc_w;
      const float act_y = dhead.y + (kSubBarHeight - 26.0F) * 0.5F;

      draw_badge(ctx,
                 doc_x,
                 dhead.center_y() - 9.5F,
                 is_shared ? "Shared" : "Personal",
                 is_shared ? th.accent_soft : th.green_soft,
                 is_shared ? th.accent : th.green,
                 type::meta);

      constexpr float kCopyBtnW = 72.0F;

      draw_icon_button(
          ctx,
          Rect{col_right - 26.0F, act_y, 26.0F, 26.0F},
          IconKind::trash,
          [&intents, &state, notes = snap.notes, note_idx]() {
            if (note_idx >= notes.size()) {
              return;
            }
            const MemoryNoteView& n = notes[note_idx];
            intents.push(DeleteMemoryNoteIntent{.id = n.id, .scope = n.scope});
            if (state.selected_note_id == n.id) {
              state.selected_note_id.clear();
            }
          },
          "Delete",
          false,
          13.5F,
          7.0F,
          widget_id("mem.note.del"));

      draw_button(
          ctx,
          Rect{col_right - 26.0F - 6.0F - kCopyBtnW, act_y, kCopyBtnW, 26.0F},
          "Copy",
          ButtonVariant::secondary,
          [copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast, notes = snap.notes, note_idx]() {
            if (note_idx >= notes.size()) {
              return;
            }
            const MemoryNoteView& n = notes[note_idx];
            if (copy_fn) {
              if (n.body.empty()) {
                copy_fn(n.title);
              } else {
                copy_fn(std::format("{}\n\n{}", n.title, n.body));
              }
            }
            if (toast_fn) {
              toast_fn("Copied");
            }
          },
          IconKind::copy);

      draw_icon_button(
          ctx,
          Rect{col_right - 26.0F - 6.0F - kCopyBtnW - 6.0F - 26.0F, act_y, 26.0F, 26.0F},
          IconKind::edit,
          [&state, notes = snap.notes, note_idx, on_set_focus]() {
            if (note_idx >= notes.size()) {
              return;
            }
            const MemoryNoteView& n = notes[note_idx];
            state.creating_note = true;
            state.editing_note_id = n.id;
            state.editing_original_scope = n.scope;
            state.new_scope_idx = (n.scope == "shared") ? 1 : 0;
            state.title_editor.set_text(n.title);
            state.body_editor.set_text(n.body);
            state.scroll.scroll_to(0.0F, true);
            if (on_set_focus) {
              on_set_focus(kMemBodyEditorId);
            }
          },
          "Edit note",
          false,
          13.5F,
          7.0F,
          widget_id("mem.note.edit"));

      const Rect reader_vp{right_pane.x,
                           dhead.y + kSubBarHeight,
                           right_pane.w,
                           std::max(0.0F, right_pane.h - kSubBarHeight)};
      state.scroll.step(ctx.dt_sec);
      ctx.push_clip(reader_vp);

      const float enter_t = std::clamp(ctx.spring(kMemDetailEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
      const float enter_dy = (1.0F - enter_t) * 5.0F;
      const float prev_op = ctx.dl.opacity();
      if (enter_t < 0.999F) {
        ctx.dl.set_opacity(prev_op * (0.55F + 0.45F * enter_t));
      }

      float ry = reader_vp.y + 26.0F + enter_dy - state.scroll.scroll_y;
      const float start_ry = ry - enter_dy;

      const auto title_m =
          draw_wrapped(ctx.dl, ctx.atlas, doc_x, ry, note.title, type::heading, th.text, doc_w, FontStyle::bold);
      ry += title_m.height + 16.0F;

      if (note.body.empty()) {
        draw_text(ctx.dl, ctx.atlas, doc_x, ry, "Empty note", type::body, th.muted, FontStyle::italic);
        ry += 28.0F;
      } else {
        md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
        md_style.soft_break_as_newline = false;
        md_style.base_font_size = type::body;
        const md::InteractiveHooks md_hooks{
            .on_send_prompt = {},
            .on_prefill_prompt = on_prefill_prompt,
            .on_open_file =
                [&intents](std::string_view path) {
                  intents.push(OpenWorkspaceFileIntent{.rel_path = std::string{path}});
                },
            .on_focus_filter = on_set_focus,
            .allow_send_actions = false,
        };
        const std::uint64_t epoch_before = state.md_state.epoch;
        const float md_h = md::render_interactive_markdown(ctx,
                                                           md_cache,
                                                           note.body,
                                                           md_style,
                                                           doc_x,
                                                           ry,
                                                           doc_w,
                                                           widget_id("mem.note", widget_id(note.id)),
                                                           state.md_state,
                                                           &state.scroll,
                                                           (ry - start_ry) + 28.0F,
                                                           md_hooks);
        if (state.md_state.epoch != epoch_before) {
          ctx.request_frame(FrameDemand::active);
        }
        ry += md_h;
      }

      ry += 32.0F;
      ctx.dl.set_opacity(prev_op);
      draw_scroll_fade(ctx.dl, reader_vp, th.surface, state.scroll.scroll_y, 16.0F);
      ctx.pop_clip();

      state.scroll.set_bounds(ry - start_ry + 28.0F, reader_vp.h);
      ctx.register_scroll_region(reader_vp, &state.scroll);
      draw_scrollbar(ctx, reader_vp, state.scroll, kMemScrollId);
    }
  }

  draw_vertical_splitter(ctx, split_spec, split_res, true);
}

}  // namespace orangutan::vkui
