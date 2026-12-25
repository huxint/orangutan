#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "doc/iui_layout.hpp"
#include "doc/markdown_layout.hpp"
#include "doc/math_layout.hpp"

namespace orangutan::vkui::md {

inline constexpr float kCodeMetaTop = 6.0F;
inline constexpr float kCodeMetaH = 24.0F;
inline constexpr float kCodePadX = 16.0F;
inline constexpr float kCodePadBottom = 14.0F;
inline constexpr float kCodeRadius = 10.0F;
inline constexpr float kQuoteIndent = 16.0F;
inline constexpr float kQuotePadY = 3.0F;
inline constexpr float kTableColPad = 12.0F;
inline constexpr float kTableCellPadY = 8.0F;
inline constexpr float kTableMinColW = 56.0F;
inline constexpr float kListItemGap = 6.0F;
inline constexpr float kMinLayoutWidth = 40.0F;
inline constexpr std::size_t kCodeCollapseThreshold = 30U;
inline constexpr int kMaxNestedTabDepth = 4;

struct BlockLayoutCtx {
  bool is_first_block{false};
  int list_depth{0};
  int tab_depth{0};
  bool code_expanded{false};
  bool mermaid_show_source{false};
  bool allow_hscroll{true};
  bool allow_toggles{true};
  BlockUiState ui{};
  const std::unordered_map<std::string, std::string>* footnote_previews{nullptr};
};

struct InlineBounds {
  float min_word{0.0F};
  float unwrapped{0.0F};
};

[[nodiscard]] std::pair<std::string_view, std::string_view> split_path_and_line_range(std::string_view title) noexcept;
[[nodiscard]] std::string strip_file_link_fragment(std::string_view url);
[[nodiscard]] bool contains_cjk_text(std::string_view sv) noexcept;
[[nodiscard]] bool icontains_ascii(std::string_view haystack, std::string_view needle) noexcept;
[[nodiscard]] std::string_view truncate_utf8_prefix(std::string_view sv, std::size_t max_bytes) noexcept;
[[nodiscard]] iui::IuiPalette iui_palette_from_style(const MarkdownStyle& style) noexcept;
[[nodiscard]] Color math_error_color(const MarkdownStyle& style) noexcept;
[[nodiscard]] float inter_block_gap(const BlockNode& prev, const BlockNode& next, const MarkdownStyle& style) noexcept;

void emit_math_box(LaidBlock& out,
                   const math::MathBox& mbox,
                   float origin_x,
                   float baseline_y,
                   Color ink_color,
                   Color error_color,
                   std::uint32_t plain_begin,
                   std::uint32_t plain_end,
                   std::uint8_t scroll_group);

[[nodiscard]] InlineBounds measure_inlines_bounds(TextMeasurer& measurer,
                                                  std::span<const InlineSpan> spans,
                                                  const MarkdownStyle& md_style,
                                                  float font_size,
                                                  FontStyle base_style);

[[nodiscard]] MarkdownMetrics
emit_inlines(LaidBlock& out,
             TextMeasurer& measurer,
             std::span<const InlineSpan> spans,
             const MarkdownStyle& md_style,
             float origin_x,
             float origin_y,
             float max_width,
             float font_size,
             FontStyle base_style,
             ColumnAlign align = ColumnAlign::left,
             std::uint8_t scroll_group = 0U,
             const std::unordered_map<std::string, std::string>* footnote_previews = nullptr);

void merge_child_block(LaidBlock& dst, const LaidBlock& child, float dx, float dy);

[[nodiscard]] LaidBlock layout_single_block(const BlockNode& block,
                                            const MarkdownStyle& style,
                                            float max_width,
                                            TextMeasurer& measurer,
                                            const BlockLayoutCtx& bctx);

[[nodiscard]] LaidBlock
layout_block_sequence(std::span<const BlockNode> blocks,
                      const MarkdownStyle& style,
                      float max_width,
                      TextMeasurer& measurer,
                      int list_depth,
                      int tab_depth = 0,
                      const std::unordered_map<std::string, std::string>* footnote_previews = nullptr);

[[nodiscard]] LaidBlock layout_code_block(const CodeBlock& block,
                                          const MarkdownStyle& style,
                                          float eff_w,
                                          TextMeasurer& measurer,
                                          const BlockLayoutCtx& bctx);

[[nodiscard]] LaidBlock layout_table(const Table& table,
                                     const MarkdownStyle& style,
                                     float eff_w,
                                     TextMeasurer& measurer,
                                     const BlockLayoutCtx& bctx);

}  // namespace orangutan::vkui::md
