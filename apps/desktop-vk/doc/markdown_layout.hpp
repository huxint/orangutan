#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "doc/markdown_ast.hpp"
#include "text/text_types.hpp"
#include "ui/geometry.hpp"
#include "ui/icons.hpp"
#include "ui/theme.hpp"

namespace orangutan::vkui::md {

using TextMeasurer = orangutan::vkui::TextMeasurer;

inline constexpr float kFootnoteRefPadX = 1.5F;
inline constexpr float kInlineCodePadX = 4.0F;   ///< Horizontal inset of inline code text inside its neutral chip.
inline constexpr float kInlineCodeScale = 0.9F;  ///< Inline monospace size relative to the surrounding prose.

/// Visual and typographic configuration for Markdown layout and Vulkan rendering.
struct MarkdownStyle {
  float base_font_size{type::body};
  float code_font_size{type::code};
  float paragraph_spacing{10.0F};
  float block_spacing{14.0F};
  float list_indent{22.0F};
  float max_width{680.0F};
  bool soft_break_as_newline{false};
  bool on_accent{false};
  bool code_line_numbers{true};
  bool collapse_long_code{true};
  bool upgraded_tables{true};

  Color canvas_bg{};
  Color text{};
  Color muted{};
  Color link{};
  Color accent{};
  Color inline_code_fg{};
  Color inline_code_bg{};
  Color code_bg{};
  Color rule_color{};
  Color bullet_accent{};
  Color checkbox_checked_bg{};
  Color checkbox_checked_fg{};
  Color checkbox_border{};
  SyntaxPalette syntax{};

  /// Stable content hash of layout- and appearance-relevant style fields for BlockLayoutCache keys.
  [[nodiscard]] std::uint64_t style_hash() const noexcept;

  /// Standard theme-adaptive Markdown palette for assistant bubbles, handbooks, and inspector views.
  [[nodiscard]] static MarkdownStyle for_agent(const Theme& theme) noexcept;

  /// Neutral Markdown palette tuned for borderless user chat bubbles.
  [[nodiscard]] static MarkdownStyle for_user_bubble(const Theme& theme) noexcept;
};

/// Exact laid-out bounding dimensions of a Markdown document.
struct MarkdownMetrics {
  float width{0.0F};
  float height{0.0F};
};

enum class RunRole : std::uint8_t {
  text = 0,
  inline_code,
  link,
  strikethrough,
  code_token,
  code_line_num,
  marker,
  alert_title,
  footnote_ref,
  footnote_label,
  math_anchor,
  math_text,
  diagram_anchor,
};

/// Horizontal text inset of a laid run inside its box (chip padding for inline code and footnote refs).
[[nodiscard]] constexpr float run_text_pad_x(RunRole role) noexcept {
  if (role == RunRole::footnote_ref) {
    return kFootnoteRefPadX;
  }
  if (role == RunRole::inline_code) {
    return kInlineCodePadX;
  }
  return 0.0F;
}

/// Positioned OpenType MATH glyph inside a laid-out Markdown block (STIX Two Math).
struct LaidMathGlyph {
  std::uint32_t glyph_id{0U};
  float x{0.0F};
  float baseline_y{0.0F};
  float pt{type::body};
  Color color{};
  std::uint32_t plain_begin{0U};
  std::uint32_t plain_end{0U};
  std::uint8_t scroll_group{0U};
};

struct LaidRun {
  Rect box{};                 ///< Local to block origin (0, 0).
  float baseline{0.0F};       ///< Local baseline Y.
  float pt{type::body};       ///< Logical font size in pt.
  FontStyle font{FontStyle::regular};
  RunRole role{RunRole::text};
  Color color{};
  std::string text{};
  std::string url{};            ///< Link target or footnote label.
  std::uint32_t plain_begin{0};
  std::uint32_t plain_end{0};
  bool selectable{true};
  std::uint8_t scroll_group{0};  ///< 0 = normal; 1 = horizontally scrollable block interior (tables).
};

struct LaidDecor {
  enum class Kind : std::uint8_t {
    rect = 0,
    divider,
    circle,
    checkbox,
    icon,
    code_fade,
    wavy_underline,
    math_shimmer,
    line,
    dashed_line,
    triangle,
    arc,
  };
  Kind kind{Kind::rect};
  Rect rect{};
  std::array<float, 6> aux{};  ///< Per-kind local payload (line/triangle coords, arc angles, dash lengths).
  float radius{0.0F};
  Color fill{};
  Color border{};
  float border_w{0.0F};
  bool checked{false};
  IconKind icon{IconKind::alert_circle};
  std::uint32_t plain_begin{0U};
  std::uint32_t plain_end{0U};
  std::uint8_t scroll_group{0};
};

struct LaidAction {
  enum class Kind : std::uint8_t {
    copy_code = 0,
    copy_table_md,
    toggle_code_collapse,
    open_url,
    jump_footnote,
    copy_math,
    toggle_mermaid_source,
  };
  Kind kind{Kind::open_url};
  Rect rect{};
  std::string payload{};
  std::string label{};
  std::uint8_t scroll_group{0};
  bool hover_only{false};
};

struct LaidBlock {
  float width{0.0F};               ///< Natural shrink-wrap width for bubble sizing.
  float height{0.0F};              ///< Exact block height.
  float scroll_content_w{0.0F};    ///< > scroll_viewport_w when horizontally scrollable (e.g. wide table/diagram).
  float scroll_viewport_w{0.0F};
  float scroll_clip_top{0.0F};     ///< Local top Y offset for horizontal scroll viewport & edge fades.
  bool is_paragraph{false};
  bool is_streaming_code{false};
  std::string footnote_label{};      ///< Non-empty for FootnoteDef target blocks.
  std::vector<LaidRun> runs{};
  std::vector<LaidMathGlyph> math_glyphs{};
  std::vector<LaidDecor> decor{};
  std::vector<LaidAction> actions{};
  std::string plain{};               ///< Block plain text matching run [plain_begin, plain_end).
};

struct DocLayout {
  std::vector<std::shared_ptr<const LaidBlock>> blocks;
  std::vector<float> block_y;
  std::vector<std::uint32_t> block_plain_offset;
  std::uint32_t total_plain_bytes{0};
  float width{0.0F};
  float height{0.0F};
};

/// Bounded O(1) LRU cache mapping individual Markdown blocks + layout context to immutable `LaidBlock` trees.
class BlockLayoutCache {
public:
  explicit BlockLayoutCache(std::size_t capacity = 4096U);

  struct Key {
    std::uint64_t block_h1{0};
    std::uint64_t block_h2{0};
    std::uint64_t style_hash{0};
    std::uint32_t width_half_px{0};
    std::uint32_t context_bits{0};
    bool operator==(const Key&) const noexcept = default;
  };

  struct KeyHash {
    [[nodiscard]] std::size_t operator()(const Key& k) const noexcept {
      std::uint64_t h = k.block_h1 ^ (k.block_h2 * 0x9E3779B97F4A7C15ULL);
      h ^= k.style_hash * 0xBF58476D1CE4E5B9ULL;
      h ^= (static_cast<std::uint64_t>(k.width_half_px) << 32U) | k.context_bits;
      h ^= h >> 33U;
      h *= 0xFF51AFD7ED558CCDULL;
      h ^= h >> 33U;
      return static_cast<std::size_t>(h);
    }
  };

  [[nodiscard]] std::shared_ptr<const LaidBlock> find(const Key& key);
  void insert(const Key& key, std::shared_ptr<const LaidBlock> block);
  void clear() noexcept;

  [[nodiscard]] std::size_t size() const noexcept {
    return lru_.size();
  }
  [[nodiscard]] std::uint64_t hit_count() const noexcept {
    return hits_;
  }
  [[nodiscard]] std::uint64_t miss_count() const noexcept {
    return misses_;
  }
  void reset_stats() noexcept {
    hits_ = 0U;
    misses_ = 0U;
  }

private:
  struct Entry {
    Key key{};
    std::shared_ptr<const LaidBlock> block;
  };
  std::size_t capacity_{4096U};
  std::list<Entry> lru_;
  std::unordered_map<Key, std::list<Entry>::iterator, KeyHash> index_;
  std::uint64_t hits_{0U};
  std::uint64_t misses_{0U};
};

struct LayoutOptions {
  /// Optional predicate returning whether a collapsible code block at top-level index `idx` is expanded.
  std::function<bool(std::size_t)> is_code_expanded{};
};

/// Pure value layout: builds a `DocLayout` from a parsed `Document`, caching per top-level block.
[[nodiscard]] DocLayout layout_markdown(const Document& doc,
                                        const MarkdownStyle& style,
                                        float max_width,
                                        TextMeasurer& measurer,
                                        BlockLayoutCache& cache,
                                        const LayoutOptions& options = {});

/// Pure helper: true if >= 80% of non-empty cells in column `col` look numeric (digits, currency, %, units).
[[nodiscard]] bool is_numeric_column(const Table& table, std::size_t col) noexcept;

/// Pure helper: compute CSS auto-table column widths given min/max intrinsic widths and available width.
[[nodiscard]] std::vector<float> compute_auto_table_widths(std::span<const float> min_widths,
                                                           std::span<const float> max_widths,
                                                           float avail_width,
                                                           bool allow_overflow);

/// Merged visual-line selection highlight rectangle with per-corner radii in block-local coordinates.
struct SelectionHighlightRect {
  Rect rect{};
  float tl{0.0F};
  float tr{0.0F};
  float br{0.0F};
  float bl{0.0F};
};

/// Pure helper: extract flat plain text over `[begin, end)` in document plain-text coordinates.
[[nodiscard]] std::string extract_plain_text(const DocLayout& layout, std::uint32_t begin, std::uint32_t end);

/// Pure helper: return UTF-8 word boundaries `[start, end)` around `byte_offset` for double-click selection.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> word_bounds_at(std::string_view utf8, std::uint32_t byte_offset) noexcept;

/// Pure helper: merge selected runs in `block` (for `scroll_group`) into continuous visual-line highlight rects.
/// `caret_x_fn(run, local_byte_offset)` is invoked only when a selection endpoint falls strictly inside a non-anchor run.
[[nodiscard]] std::vector<SelectionHighlightRect>
compute_block_selection_rects(const LaidBlock& block,
                              std::uint32_t doc_plain_offset,
                              std::uint32_t sel_start,
                              std::uint32_t sel_end,
                              std::uint8_t scroll_group,
                              const std::function<float(const LaidRun&, std::uint32_t)>& caret_x_fn,
                              float corner_radius = 3.0F,
                              float min_local_y = -1e9F,
                              float max_local_y = 1e9F);

}  // namespace orangutan::vkui::md
