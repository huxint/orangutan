#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <optional>
#include <string_view>
#include <unordered_map>

#include "doc/markdown_ast.hpp"
#include "doc/markdown_layout.hpp"
#include "text/font_atlas.hpp"
#include "ui/stream_reveal.hpp"
#include "ui/text_editor.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

namespace orangutan::vkui::md {

/// Adapter exposing `FontAtlas` as a `TextMeasurer` for pure Markdown & OpenType MATH layout.
class FontAtlasMeasurer final : public TextMeasurer {
public:
  explicit FontAtlasMeasurer(FontAtlas& atlas) noexcept : atlas_{atlas} {}

  [[nodiscard]] float advance(std::string_view utf8, float pt, FontStyle style) override {
    return atlas_.measure_text(utf8, pt, style);
  }

  [[nodiscard]] FontMetrics metrics(float pt, FontStyle style) override {
    return atlas_.metrics(pt, style);
  }

  [[nodiscard]] MathConstants math_constants(float pt) override {
    return atlas_.math_constants(pt);
  }

  [[nodiscard]] std::uint32_t math_glyph_for_codepoint(char32_t cp, int script_level) override {
    return atlas_.math_glyph_for_codepoint(cp, script_level);
  }

  [[nodiscard]] MathGlyphMetrics math_glyph_metrics(std::uint32_t glyph_id, float pt) override {
    return atlas_.math_glyph_metrics(glyph_id, pt);
  }

  [[nodiscard]] std::vector<MathGlyphVariant>
  math_glyph_variants(std::uint32_t glyph_id, float pt, bool vertical) override {
    return atlas_.math_glyph_variants(glyph_id, pt, vertical);
  }

  [[nodiscard]] MathGlyphAssembly math_glyph_assembly(std::uint32_t glyph_id, float pt, bool vertical) override {
    return atlas_.math_glyph_assembly(glyph_id, pt, vertical);
  }

private:
  FontAtlas& atlas_;
};

/// Bounded O(1) LRU cache mapping Markdown source strings to parsed Document ASTs plus block layouts.
class MarkdownCache {
public:
  explicit MarkdownCache(std::size_t capacity = 256);

  /// Return a cached parsed Document for markdown, parsing on cache miss.
  [[nodiscard]] const Document& get_or_parse(std::string_view markdown);

  [[nodiscard]] BlockLayoutCache& layout_cache() noexcept {
    return layout_cache_;
  }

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
  BlockLayoutCache layout_cache_{4096U};
};

/// Optional streaming reveal state passed into `paint_markdown` for per-glyph Blur in / Pixel trail rendering.
struct PaintReveal {
  const StreamRevealTracker* tracker{nullptr};
  StreamRevealStyle style{StreamRevealStyle::blur_in};
  float now_sec{0.0F};
};

/// Default widget focus ID for an active Markdown interactive table filter editor.
inline constexpr std::uint64_t kMdTableFilterFocusId = widget_id("md.table.filter");

/// Optional hooks and interactive state passed into `paint_markdown`.
struct PaintOptions {
  std::uint64_t doc_key{0};
  std::function<void(std::size_t)> on_toggle_code_collapse{};
  std::function<void(std::string_view)> on_jump_footnote{};
  std::function<float(std::size_t)> get_table_scroll_x{};
  std::function<void(std::size_t, float)> set_table_scroll_x{};
  /// Optional streaming reveal context (unbroken HarfBuzz per-glyph Blur in / Pixel trail).
  PaintReveal reveal{};
  /// Unified per-block interactive UI state mutator (`block_idx`, `mutator`).
  std::function<void(std::size_t, std::function<void(BlockUiState&)>)> on_mutate_block{};
  /// Optional read-only block UI state lookup used to avoid redundant filter-query mutations.
  std::function<const BlockUiState*(std::size_t)> get_block_state{};
  /// Intelligent UI action hooks (`on_send_prompt` fires only when `allow_send_actions` is true).
  std::function<void(std::string_view)> on_send_prompt{};
  std::function<void(std::string_view)> on_prefill_prompt{};
  std::function<void(std::string_view)> on_open_file{};
  /// Interactive table filter editor state & focus hooks.
  TextEditor* filter_editor{nullptr};
  std::optional<std::size_t> active_filter_block{};
  std::uint64_t filter_focus_id{0ULL};
  std::function<void(std::uint64_t)> on_focus_filter{};
  std::function<void(std::optional<std::size_t>)> on_active_filter_block_changed{};
  /// True only in trusted Chat timelines; when false, `iui_send_prompt` safely downgrades to prefill/copy.
  bool allow_send_actions{false};
};

/// Optional view-specific hooks forwarded by `render_interactive_markdown` into `PaintOptions`.
struct InteractiveHooks {
  std::function<void(std::string_view)> on_send_prompt{};
  std::function<void(std::string_view)> on_prefill_prompt{};
  std::function<void(std::string_view)> on_open_file{};
  std::function<void(std::uint64_t)> on_focus_filter{};
  bool allow_send_actions{false};
};

/// Per-document persistent interactive state (details, tabs, tasks, table sort/filter, code/Mermaid/IUI, hscroll).
struct DocInteractionState {
  using BlockUiStateLookup = std::function<const BlockUiState*(std::size_t)>;

  std::uint64_t active_doc_key{0};
  std::unordered_map<std::size_t, bool> code_expanded{};
  std::unordered_map<std::size_t, float> scroll_x{};
  std::unordered_map<std::size_t, BlockUiState> blocks{};
  std::optional<std::size_t> active_filter_block{};
  TextEditor filter_editor{true};
  std::uint64_t epoch{0ULL};

  /// Reset block-indexed state whenever the bound document changes.
  void bind(std::uint64_t doc_key);

  /// Look up immutable per-block interactive UI state, or nullptr if untouched.
  [[nodiscard]] const BlockUiState* block_state(std::size_t idx) const noexcept;

  /// Access mutable per-block UI state, incrementing `epoch` to signal re-layout.
  [[nodiscard]] BlockUiState& mutate_block(std::size_t idx);

  /// Apply a mutation to block `idx`, syncing legacy `code_expanded` and incrementing `epoch` only on change.
  bool update_block(std::size_t idx, const std::function<void(BlockUiState&)>& fn);

  /// Build a `LayoutOptions::block_ui_state` lookup referencing this state.
  [[nodiscard]] BlockUiStateLookup block_ui_state_lookup() const;

  /// Return the stable focus ID for this document's interactive table filter editor.
  [[nodiscard]] std::uint64_t filter_focus_id() const noexcept;

  /// Return `&filter_editor` when a table filter bar is active and `focus_id` matches `filter_focus_id()`.
  [[nodiscard]] TextEditor* active_filter_editor(std::uint64_t focus_id) noexcept;

  /// Build LayoutOptions referencing this state (valid while `this` outlives layout).
  [[nodiscard]] LayoutOptions layout_options() const;

  /// Build PaintOptions referencing this state (valid while `this` outlives the frame).
  [[nodiscard]] PaintOptions paint_options(std::uint64_t doc_key,
                                           std::function<void(std::string_view)> on_jump_footnote = {});
};

/// Paint a pre-laid-out `DocLayout` at `(x, y)` with viewport culling; returns rendered height.
float paint_markdown(UiCtx& ctx,
                     const DocLayout& layout,
                     const MarkdownStyle& style,
                     float x,
                     float y,
                     const PaintOptions& options = {});

/// Compute exact laid-out width and height of a parsed Markdown document (layout-identical to `paint_markdown`).
[[nodiscard]] MarkdownMetrics measure_markdown_box(FontAtlas& atlas,
                                                   BlockLayoutCache& layout_cache,
                                                   const Document& doc,
                                                   const MarkdownStyle& style,
                                                   float max_width,
                                                   const LayoutOptions& options = {});

/// Convenience overload using an internal layout cache.
[[nodiscard]] MarkdownMetrics
measure_markdown_box(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width);

/// Compute exact rendered height of a parsed Markdown document.
[[nodiscard]] float
measure_markdown(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width);

/// Convenience overload measuring raw Markdown via MarkdownCache.
[[nodiscard]] float measure_markdown(FontAtlas& atlas,
                                     MarkdownCache& cache,
                                     std::string_view markdown,
                                     const MarkdownStyle& style,
                                     float max_width,
                                     const LayoutOptions& layout_options = {});

/// Layout and render a parsed GFM Markdown document at `(x, y)` within `max_width`; returns height.
float render_markdown(UiCtx& ctx,
                      BlockLayoutCache& layout_cache,
                      const Document& doc,
                      const MarkdownStyle& style,
                      float x,
                      float y,
                      float max_width,
                      const PaintOptions& paint_options = {},
                      const LayoutOptions& layout_options = {});

/// Convenience overload rendering a parsed Document without an external layout cache.
float render_markdown(UiCtx& ctx, const Document& doc, const MarkdownStyle& style, float x, float y, float max_width);

/// Convenience overload parsing and caching layout via MarkdownCache and rendering at `(x, y)`.
float render_markdown(UiCtx& ctx,
                      MarkdownCache& cache,
                      std::string_view markdown,
                      const MarkdownStyle& style,
                      float x,
                      float y,
                      float max_width,
                      const PaintOptions& paint_options = {},
                      const LayoutOptions& layout_options = {});

/// Layout and render Markdown with persistent per-document interaction (collapse/IUI/details/tabs/tables/footnotes).
float render_interactive_markdown(UiCtx& ctx,
                                  MarkdownCache& cache,
                                  std::string_view markdown,
                                  const MarkdownStyle& style,
                                  float x,
                                  float y,
                                  float max_width,
                                  std::uint64_t doc_key,
                                  DocInteractionState& state,
                                  ScrollState* scroll_state = nullptr,
                                  float doc_content_y = 0.0F,
                                  const InteractiveHooks& hooks = {});

}  // namespace orangutan::vkui::md
