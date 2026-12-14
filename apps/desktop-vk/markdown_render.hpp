#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <string_view>
#include <unordered_map>

#include "font_atlas.hpp"
#include "markdown_ast.hpp"
#include "theme.hpp"
#include "widgets.hpp"

namespace orangutan::vkui::md {

/// Bounded O(1) LRU cache mapping Markdown source strings to parsed Document ASTs.
class MarkdownCache {
public:
  explicit MarkdownCache(std::size_t capacity = 256);

  /// Return a cached parsed Document for markdown, parsing on cache miss.
  [[nodiscard]] const Document& get_or_parse(std::string_view markdown);

  void clear() noexcept;

  [[nodiscard]] std::size_t size() const noexcept {
    return lru_.size();
  }
  [[nodiscard]] std::size_t capacity() const noexcept {
    return capacity_;
  }

private:
  struct Entry {
    std::uint64_t hash{0};
    std::uint64_t hash2{0};
    std::size_t byte_len{0};
    Document doc{};
  };

  std::size_t capacity_{256};
  std::list<Entry> lru_;
  std::unordered_map<std::uint64_t, std::list<Entry>::iterator> index_;
};

/// Visual and typographic configuration for Markdown layout and Vulkan rendering.
struct MarkdownStyle {
  float base_font_size{type::body};
  float code_font_size{type::code};
  float paragraph_spacing{8.0F};
  float block_spacing{10.0F};
  float list_indent{20.0F};
  float max_width{680.0F};
  bool soft_break_as_newline{false};
  bool on_accent{false};

  Color text{};
  Color muted{};
  Color link{};
  Color inline_code_bg{};
  Color inline_code_fg{};
  Color inline_code_border{};
  Color code_bg{};
  Color code_header{};
  Color code_border{};
  Color quote_bar{};
  Color quote_bg{};
  Color table_border{};
  Color table_header_bg{};
  Color rule_color{};
  Color checkbox_checked_bg{};
  Color checkbox_checked_fg{};
  Color checkbox_border{};
  SyntaxPalette syntax{};

  /// Standard theme-adaptive Markdown palette for assistant bubbles, handbooks, and inspector views.
  [[nodiscard]] static MarkdownStyle for_agent(const Theme& theme) noexcept;

  /// High-contrast white-ink Markdown palette tuned for indigo user chat bubbles.
  [[nodiscard]] static MarkdownStyle for_user_bubble(const Theme& theme) noexcept;
};

/// Exact laid-out bounding dimensions of a Markdown document.
struct MarkdownMetrics {
  float width{0.0F};
  float height{0.0F};
};

/// Compute exact laid-out width and height of a parsed Markdown document (identical to render_markdown).
[[nodiscard]] MarkdownMetrics
measure_markdown_box(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width);

/// Compute exact rendered height of a parsed Markdown document (layout-identical to render_markdown).
[[nodiscard]] float
measure_markdown(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width);

/// Convenience overload measuring raw Markdown via MarkdownCache.
[[nodiscard]] float measure_markdown(FontAtlas& atlas,
                                     MarkdownCache& cache,
                                     std::string_view markdown,
                                     const MarkdownStyle& style,
                                     float max_width);

/// Render a parsed GFM Markdown document at (x, y) within max_width and return rendered height.
float render_markdown(UiCtx& ctx, const Document& doc, const MarkdownStyle& style, float x, float y, float max_width);

/// Convenience overload parsing via MarkdownCache and rendering at (x, y); returns rendered height.
float render_markdown(UiCtx& ctx,
                      MarkdownCache& cache,
                      std::string_view markdown,
                      const MarkdownStyle& style,
                      float x,
                      float y,
                      float max_width);

}  // namespace orangutan::vkui::md
