#include "view/inspector_internal.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui::inspector_detail {

float draw_context_tab(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       InspectorViewState& state,
                       const InspectorCallbacks& cbs,
                       float x,
                       float start_y,
                       float content_w) {
  const Theme& th = ctx.theme;
  const Rect clip = ctx.current_clip();
  const float clip_top = clip.y - 12.0F;
  const float clip_bot = clip.bottom() + 12.0F;
  float cy = start_y;

  // 1. Session & compaction telemetry
  if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
    draw_section_heading(ctx, Rect{x, cy, content_w, kSectionHeaderH}, "Session", "", th.muted);
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  constexpr float kSessionCardH = 88.0F;
  const Rect session_card{x, cy, content_w, kSessionCardH};
  if (session_card.bottom() >= clip_top && session_card.y <= clip_bot) {
    const SessionContextView& sc = snap.active_session_context;
    std::uint64_t ctx_used = sc.last_input_tokens + sc.last_output_tokens + sc.last_cache_read_tokens;
    std::uint64_t ctx_limit = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
    double cache_pct = 0.0;
    if (sc.last_input_tokens + sc.last_cache_read_tokens > 0U) {
      cache_pct = 100.0 * static_cast<double>(sc.last_cache_read_tokens) /
                  static_cast<double>(sc.last_input_tokens + sc.last_cache_read_tokens);
    }
    if (ctx_used == 0U) {
      for (const auto& m : std::views::reverse(snap.messages)) {
        if (m.ctx_used_tokens > 0U) {
          ctx_used = m.ctx_used_tokens;
          if (m.ctx_limit_tokens > 0U) {
            ctx_limit = m.ctx_limit_tokens;
          }
          cache_pct = m.cache_hit_pct;
          break;
        }
      }
    }
    const float usage_ratio =
        ctx_limit > 0U ? std::clamp(static_cast<float>(ctx_used) / static_cast<float>(ctx_limit), 0.0F, 1.0F) : 0.0F;
    const std::string model_label = compact_model_label(sc.last_model.empty() ? std::string_view{snap.model_name}
                                                                              : std::string_view{sc.last_model});

    draw_inspector_card(ctx, session_card);

    const float sx = session_card.x + 12.0F;
    const float sw = std::max(40.0F, session_card.w - 24.0F);

    float top_right_w = 0.0F;
    if (cache_pct > 0.5) {
      const std::string cache_str = std::format("{:.1f}% cache", cache_pct);
      top_right_w = ctx.atlas.measure_text(cache_str, type::meta, FontStyle::semibold);
      draw_text(ctx.dl,
                ctx.atlas,
                sx + sw - top_right_w,
                session_card.y + 13.0F,
                cache_str,
                type::meta,
                th.green,
                FontStyle::semibold);
    }
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       sx,
                       session_card.y + 11.0F,
                       std::max(40.0F, sw - top_right_w - 8.0F),
                       model_label,
                       type::ui,
                       th.text,
                       FontStyle::semibold);

    const Rect bar{sx, session_card.y + 36.0F, sw, 4.0F};
    ctx.dl.rect(bar, 2.0F, th.fill(1.15F));
    if (usage_ratio > 0.002F) {
      const Color bar_col = usage_ratio > 0.85F ? th.red : (usage_ratio > 0.65F ? th.amber : th.accent);
      ctx.dl.rect(Rect{bar.x, bar.y, std::max(4.0F, bar.w * usage_ratio), bar.h}, 2.0F, bar_col);
    }

    const std::string tok_str =
        ctx_used > 0U ? std::format("{} / {} tokens", format_tokens_compact(ctx_used), format_tokens_compact(ctx_limit))
                      : std::format("{} budget", format_tokens_compact(ctx_limit));
    const std::string pct_str = std::format("{:.0f}%", usage_ratio * 100.0F);
    const float pct_w = ctx.atlas.measure_text(pct_str, type::meta, FontStyle::medium);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       sx,
                       session_card.y + 46.0F,
                       std::max(40.0F, sw - pct_w - 8.0F),
                       tok_str,
                       type::meta,
                       th.muted);
    draw_text(ctx.dl,
              ctx.atlas,
              sx + sw - pct_w,
              session_card.y + 46.0F,
              pct_str,
              type::meta,
              th.subtext,
              FontStyle::medium);

    std::string footer_meta;
    if (sc.valid && sc.saved_messages > 0) {
      footer_meta = sc.summarized_messages > 0
                        ? std::format("{} saved · {} compacted", sc.saved_messages, sc.summarized_messages)
                        : std::format("{} messages saved", sc.saved_messages);
    } else {
      footer_meta = "New session";
    }
    if (!sc.served_profile.empty()) {
      footer_meta = std::format("{} · {}", footer_meta, sc.served_profile);
    }
    draw_text_ellipsis(ctx.dl, ctx.atlas, sx, session_card.y + 65.0F, sw, footer_meta, type::meta, th.muted);
  }
  cy += kSessionCardH + kSectionGap;

  // 2. Recalled memory for this conversation
  const float mem_reserve = cbs.on_open_memory_view ? 24.0F : 0.0F;
  const std::string mem_cnt = snap.recalled_notes.empty() ? std::string{} : std::to_string(snap.recalled_notes.size());
  if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
    draw_section_heading(ctx,
                         Rect{x, cy, content_w, kSectionHeaderH},
                         "Recalled memory",
                         mem_cnt,
                         th.muted,
                         mem_reserve);
    if (cbs.on_open_memory_view) {
      draw_icon_button(ctx,
                       Rect{x + content_w - 20.0F, cy, 20.0F, 20.0F},
                       IconKind::external_link,
                       cbs.on_open_memory_view,
                       "Open Memory in Library",
                       false,
                       11.5F,
                       5.0F,
                       widget_id("insp.mem.open"));
    }
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  if (snap.recalled_notes.empty()) {
    if (cy + 24.0F >= clip_top && cy <= clip_bot) {
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         x + 2.0F,
                         cy + 2.0F,
                         content_w - 4.0F,
                         "No memory notes recalled in this chat yet",
                         type::label,
                         th.muted);
    }
    cy += 24.0F + kSectionGap;
  } else {
    constexpr float kNoteRowH = 40.0F;
    const Rect card{x, cy, content_w, 8.0F + static_cast<float>(snap.recalled_notes.size()) * kNoteRowH};
    if (card.bottom() >= clip_top && card.y <= clip_bot) {
      draw_inspector_card(ctx, card);
      float ry = card.y + 4.0F;
      for (std::size_t i = 0U; i < snap.recalled_notes.size(); ++i) {
        if (ry + kNoteRowH >= clip_top && ry <= clip_bot) {
          const RecalledMemoryHit& hit = snap.recalled_notes[i];
          const Rect row{card.x + 6.0F, ry, std::max(40.0F, card.w - 12.0F), kNoteRowH};
          const bool hov = ctx.is_hovered(row);
          const std::uint64_t row_key = !hit.id.empty() ? widget_id(hit.id) : static_cast<std::uint64_t>(i);
          const float hov_t = ctx.smooth(widget_id("insp.rec.hov", row_key), hov ? 1.0F : 0.0F, 20.0F);
          if (hov_t > 0.005F) {
            ctx.dl.rect(row, 7.0F, th.hover.with_alpha(hov_t * 0.72F));
          }
          const bool shared = (hit.scope == "shared");
          const std::string_view scope_lbl = shared ? "Shared" : "Personal";
          const float scope_w = ctx.atlas.measure_text(scope_lbl, type::meta, FontStyle::medium);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               row.x + row.w - scope_w - 8.0F,
                               row.y,
                               row.h,
                               scope_lbl,
                               type::meta,
                               shared ? th.accent : th.green,
                               FontStyle::medium);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               row.x + 8.0F,
                               row.y,
                               row.h,
                               hit.title,
                               type::label,
                               th.text,
                               FontStyle::medium,
                               std::max(32.0F, row.w - scope_w - 22.0F),
                               true);
          if (cbs.on_open_memory_note && !hit.id.empty()) {
            ctx.add_hit(row, [cb = cbs.on_open_memory_note, id = hit.id]() { cb(id); }, CursorKind::pointer);
          }
        }
        ry += kNoteRowH;
      }
    }
    cy += card.h + kSectionGap;
  }

  // 3. Files touched in this conversation
  const float file_reserve = cbs.on_open_files_view ? 24.0F : 0.0F;
  const std::string file_cnt = snap.touched_files.empty() ? std::string{} : std::to_string(snap.touched_files.size());
  if (cy + kSectionHeaderH >= clip_top && cy <= clip_bot) {
    draw_section_heading(ctx,
                         Rect{x, cy, content_w, kSectionHeaderH},
                         "Files touched",
                         file_cnt,
                         th.muted,
                         file_reserve);
    if (cbs.on_open_files_view) {
      draw_icon_button(ctx,
                       Rect{x + content_w - 20.0F, cy, 20.0F, 20.0F},
                       IconKind::external_link,
                       cbs.on_open_files_view,
                       "Open Workspace in Library",
                       false,
                       11.5F,
                       5.0F,
                       widget_id("insp.files.open"));
    }
  }
  cy += kSectionHeaderH + kSectionHeaderGap;

  if (snap.touched_files.empty()) {
    if (cy + 24.0F >= clip_top && cy <= clip_bot) {
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         x + 2.0F,
                         cy + 2.0F,
                         content_w - 4.0F,
                         "No files modified in this chat yet",
                         type::label,
                         th.muted);
    }
    cy += 24.0F;
  } else {
    constexpr float kFileRowH = 44.0F;
    std::vector<float> heights;
    heights.reserve(snap.touched_files.size());
    float total_h = 0.0F;
    for (const auto& f : snap.touched_files) {
      const bool expanded = state.expanded_files.contains(f.rel_path);
      const float extra = (expanded && !f.diff_excerpt.empty()) ? (measure_code_block_h(f.diff_excerpt) + 28.0F) : 0.0F;
      heights.push_back(kFileRowH + extra);
      total_h += kFileRowH + extra;
    }
    const Rect card{x, cy, content_w, total_h + 8.0F};
    if (card.bottom() >= clip_top && card.y <= clip_bot) {
      draw_inspector_card(ctx, card);

      float ry = card.y + 4.0F;
      for (std::size_t i = 0U; i < snap.touched_files.size(); ++i) {
        const float rh = heights[i];
        if (ry + rh >= clip_top && ry <= clip_bot) {
          const TouchedFileEntry& f = snap.touched_files[i];
          const Rect row{card.x + 6.0F, ry, std::max(40.0F, card.w - 12.0F), rh};
          const Rect hdr{row.x, row.y, row.w, kFileRowH};
          const bool has_diff = !f.diff_excerpt.empty();
          const bool expanded = has_diff && state.expanded_files.contains(f.rel_path);
          const bool hov = ctx.is_hovered(hdr);
          const std::uint64_t row_key = !f.rel_path.empty() ? widget_id(f.rel_path) : static_cast<std::uint64_t>(i);
          const float hov_t = ctx.smooth(widget_id("insp.file.hov", row_key), hov ? 1.0F : 0.0F, 20.0F);
          if (hov_t > 0.005F) {
            ctx.dl.rect(hdr, 7.0F, th.hover.with_alpha(hov_t * 0.72F));
          }

          ctx.dl.icon(IconKind::file_code, hdr.x + 12.0F, hdr.y + 15.0F, 12.5F, th.accent);

          const std::string_view badge_lbl = (f.action == "write") ? "write" : "edit";
          const float bw = ctx.atlas.measure_text(badge_lbl, type::meta, FontStyle::medium) + 12.0F;
          float right_x = hdr.x + hdr.w - 6.0F;
          if (has_diff) {
            ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
                        right_x - 5.0F,
                        hdr.y + 15.0F,
                        10.0F,
                        th.muted);
            right_x -= 14.0F;
          }
          draw_badge(ctx,
                     right_x - bw,
                     hdr.y + 6.0F,
                     badge_lbl,
                     f.action == "write" ? th.green_soft : th.accent_soft,
                     f.action == "write" ? th.green : th.accent,
                     type::meta);

          const float tx = hdr.x + 26.0F;
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               tx,
                               hdr.y + 6.0F,
                               18.0F,
                               path_basename(f.rel_path),
                               type::label,
                               th.text,
                               FontStyle::semibold,
                               std::max(32.0F, right_x - bw - 8.0F - tx),
                               true);
          const std::string_view dir = path_dirname(f.rel_path);
          const std::string sub = dir.empty() ? f.time_label : std::format("{} · {}", dir, f.time_label);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               tx,
                               hdr.y + 24.0F,
                               16.0F,
                               sub,
                               type::meta,
                               th.muted,
                               FontStyle::regular,
                               std::max(32.0F, hdr.w - 32.0F),
                               true);

          ctx.add_hit(
              hdr,
              [&state, path = f.rel_path, has_diff, open_cb = cbs.on_open_file]() {
                if (has_diff) {
                  if (!state.expanded_files.erase(path)) {
                    state.expanded_files.insert(path);
                  }
                } else if (open_cb) {
                  open_cb(path);
                }
              },
              CursorKind::pointer);

          if (expanded) {
            const float bh = measure_code_block_h(f.diff_excerpt);
            const Rect code_box{row.x + 6.0F, hdr.y + kFileRowH + 2.0F, std::max(40.0F, row.w - 12.0F), bh};
            draw_diff_or_output_block(ctx, code_box, f.diff_excerpt, true);
            if (cbs.on_open_file) {
              const Rect link_r{code_box.x, code_box.y + bh + 4.0F, code_box.w, 18.0F};
              const bool lhov = ctx.is_hovered(link_r);
              draw_text_centered_y(ctx.dl,
                                   ctx.atlas,
                                   link_r.x + 2.0F,
                                   link_r.y,
                                   link_r.h,
                                   "Open in Library →",
                                   type::meta,
                                   lhov ? th.accent : th.muted,
                                   FontStyle::medium);
              ctx.add_hit(link_r, [cb = cbs.on_open_file, path = f.rel_path]() { cb(path); }, CursorKind::pointer);
            }
          }
        }
        ry += rh;
      }
    }
    cy += card.h;
  }

  return cy - start_y + 12.0F;
}

}  // namespace orangutan::vkui::inspector_detail
