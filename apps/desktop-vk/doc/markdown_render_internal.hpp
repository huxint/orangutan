#pragma once

#include <algorithm>
#include <cstdint>

#include "doc/markdown_render.hpp"

namespace orangutan::vkui::md {

[[nodiscard]] inline Rect block_hscroll_clip(const LaidBlock& blk, float x, float by) noexcept {
  const float top_in = std::max(0.0F, blk.scroll_clip_top);
  return Rect{x, by + top_in, std::max(0.0F, blk.scroll_viewport_w), std::max(0.0F, blk.height - top_in)};
}

[[nodiscard]] constexpr float run_text_pad_x(RunRole role) noexcept {
  return role == RunRole::footnote_ref ? kFootnoteRefPadX : 0.0F;
}

/// Resolve a pointer coordinate inside `layout` to a document plain-text byte offset.
[[nodiscard]] std::uint32_t hit_test_doc(const DocLayout& layout,
                                         FontAtlas& atlas,
                                         float origin_x,
                                         float origin_y,
                                         float mx,
                                         float my,
                                         const PaintOptions& options);

/// True when the pointer lies over a standalone button/control rather than selectable text or inline links.
[[nodiscard]] bool pointer_over_button_action(const DocLayout& layout,
                                              float origin_x,
                                              float origin_y,
                                              float mx,
                                              float my,
                                              const PaintOptions& options);

/// Update read-only Markdown drag, double-click, Shift-click, and Ctrl+A selection; returns true if selection should
/// paint.
[[nodiscard]] bool
handle_markdown_selection(UiCtx& ctx, const DocLayout& layout, float x, float y, const PaintOptions& options);

/// Paint pixel-snapped merged visual-line selection highlights for one scroll group of `blk`.
void draw_block_selection_highlights(UiCtx& ctx,
                                     const LaidBlock& blk,
                                     float ox,
                                     float oy,
                                     std::uint32_t doc_off,
                                     const TextSelection& sel,
                                     const MarkdownStyle& style,
                                     std::uint8_t scroll_group,
                                     const Rect& clip);

}  // namespace orangutan::vkui::md
