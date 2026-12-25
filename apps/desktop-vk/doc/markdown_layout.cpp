#include "doc/markdown_layout.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <ranges>
#include <utility>

#include "doc/iui_ast.hpp"
#include "doc/iui_layout.hpp"
#include "doc/math_layout.hpp"
#include "doc/mermaid_ast.hpp"
#include "doc/mermaid_layout.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::md {
namespace {

constexpr float kCodeMetaTop = 6.0F;
constexpr float kCodeMetaH = 24.0F;
constexpr float kCodePadX = 16.0F;
constexpr float kCodePadBottom = 14.0F;
constexpr float kCodeRadius = 10.0F;
constexpr float kQuoteIndent = 16.0F;
constexpr float kQuotePadY = 3.0F;
constexpr float kTableColPad = 12.0F;
constexpr float kTableCellPadY = 8.0F;
constexpr float kTableMinColW = 56.0F;
constexpr float kListItemGap = 6.0F;
constexpr float kMinLayoutWidth = 40.0F;
constexpr std::size_t kCodeCollapseThreshold = 30U;

// ---------------------------------------------------------------------------
// Deterministic block & style hashing for BlockLayoutCache
// ---------------------------------------------------------------------------

struct HashPair {
  std::uint64_t h1{14695981039346656037ULL};
  std::uint64_t h2{0x9E3779B97F4A7C15ULL ^ 14695981039346656037ULL};

  void mix_u64(std::uint64_t v) noexcept {
    h1 ^= v;
    h1 *= 1099511628211ULL;
    h2 ^= v + 0x9E3779B97F4A7C15ULL + (h2 << 6U) + (h2 >> 2U);
    h2 *= 1099511628211ULL;
  }

  void mix_bytes(std::string_view sv) noexcept {
    mix_u64(sv.size());
    for (const char ch : sv) {
      const auto b = static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
      h1 ^= b;
      h1 *= 1099511628211ULL;
      h2 ^= (b + 31U);
      h2 *= 1099511628211ULL;
    }
  }

  void mix_float(float f) noexcept {
    mix_u64(std::bit_cast<std::uint32_t>(f));
  }

  void mix_color(Color c) noexcept {
    mix_float(c.r);
    mix_float(c.g);
    mix_float(c.b);
    mix_float(c.a);
  }
};

void hash_inlines(HashPair& h, std::span<const InlineSpan> spans) noexcept {
  h.mix_u64(spans.size());
  for (const auto& sp : spans) {
    h.mix_u64(static_cast<std::uint64_t>(sp.kind));
    h.mix_bytes(sp.text);
    h.mix_bytes(sp.url);
  }
}

void hash_block(HashPair& h, const BlockNode& block) noexcept {
  h.mix_u64(block.value.index());
  std::visit(
      [&h](const auto& node) {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, Heading>) {
          h.mix_u64(static_cast<std::uint64_t>(node.level));
          hash_inlines(h, node.spans);
        } else if constexpr (std::is_same_v<T, Paragraph>) {
          hash_inlines(h, node.spans);
        } else if constexpr (std::is_same_v<T, CodeBlock>) {
          h.mix_bytes(node.language);
          h.mix_bytes(node.meta);
          h.mix_bytes(node.title);
          h.mix_bytes(node.code);
          h.mix_u64(node.closed ? 1U : 0U);
        } else if constexpr (std::is_same_v<T, Blockquote>) {
          h.mix_u64(node.alert.has_value() ? (static_cast<std::uint64_t>(*node.alert) + 1U) : 0U);
          h.mix_u64(node.blocks.size());
          for (const auto& child : node.blocks) {
            hash_block(h, child);
          }
        } else if constexpr (std::is_same_v<T, List>) {
          h.mix_u64(node.ordered ? 1U : 0U);
          h.mix_u64(static_cast<std::uint64_t>(node.start_index));
          h.mix_u64(node.items.size());
          for (const auto& item : node.items) {
            h.mix_u64(item.checked.has_value() ? (*item.checked ? 2U : 1U) : 0U);
            hash_inlines(h, item.spans);
            h.mix_u64(item.children.size());
            for (const auto& child : item.children) {
              hash_block(h, child);
            }
          }
        } else if constexpr (std::is_same_v<T, Table>) {
          h.mix_u64(node.headers.size());
          for (const auto& cell : node.headers) {
            hash_inlines(h, cell);
          }
          for (const auto al : node.alignments) {
            h.mix_u64(static_cast<std::uint64_t>(al));
          }
          h.mix_u64(node.rows.size());
          for (const auto& row : node.rows) {
            h.mix_u64(row.size());
            for (const auto& cell : row) {
              hash_inlines(h, cell);
            }
          }
        } else if constexpr (std::is_same_v<T, ThematicBreak>) {
          h.mix_u64(0x7468656D61746963ULL);
        } else if constexpr (std::is_same_v<T, FootnoteDef>) {
          h.mix_bytes(node.label);
          h.mix_u64(node.blocks.size());
          for (const auto& child : node.blocks) {
            hash_block(h, child);
          }
        } else if constexpr (std::is_same_v<T, MathBlock>) {
          h.mix_bytes(node.tex);
          h.mix_u64(node.closed ? 1U : 0U);
        } else if constexpr (std::is_same_v<T, DetailsBlock>) {
          hash_inlines(h, node.summary);
          h.mix_u64(node.default_open ? 2U : 0U);
          h.mix_u64(node.closed ? 1U : 0U);
          h.mix_u64(node.blocks.size());
          for (const auto& child : node.blocks) {
            hash_block(h, child);
          }
        }
      },
      block.value);
}

[[nodiscard]] std::uint64_t hash_block_ui_state(const BlockUiState& ui, std::uint64_t footnote_hash) noexcept {
  HashPair h{};
  h.mix_u64(ui.expanded ? 1U : 0U);
  h.mix_u64(static_cast<std::uint64_t>(static_cast<std::int64_t>(ui.sort_col)));
  h.mix_u64(static_cast<std::uint64_t>(static_cast<std::int64_t>(ui.sort_dir)));
  h.mix_u64(ui.filter_open ? 1U : 0U);
  h.mix_bytes(ui.filter_query);
  h.mix_u64(ui.active_tab);
  h.mix_u64(ui.task_toggle_mask);
  h.mix_u64(footnote_hash);
  return h.h1 ^ (h.h2 * 0x9E3779B97F4A7C15ULL);
}

[[nodiscard]] bool is_workspace_relative_file_link(std::string_view url) noexcept {
  if (url.empty() || url.front() == '#' || url.front() == '/' || url.contains("://") || url.starts_with("mailto:") ||
      url.contains("..")) {
    return false;
  }
  std::string_view path = url;
  if (const std::size_t hash_pos = path.find('#'); hash_pos != std::string_view::npos) {
    path = path.substr(0U, hash_pos);
  }
  if (const std::size_t col_pos = path.find(':'); col_pos != std::string_view::npos) {
    path = path.substr(0U, col_pos);
  }
  if (path.empty()) {
    return false;
  }
  if (path.contains('/')) {
    return true;
  }
  const std::size_t dot = path.rfind('.');
  if (dot != std::string_view::npos && dot > 0U && dot + 1U < path.size()) {
    const std::string_view ext = path.substr(dot + 1U);
    constexpr std::array<std::string_view, 18> kExts = {"cpp", "hpp", "h",   "c",    "cc",  "md",
                                                        "lua", "json", "frag", "vert", "sh",  "py",
                                                        "rs",  "ts",  "tsx", "txt",  "yml", "yaml"};
    return std::ranges::contains(kExts, ext);
  }
  return path == "Makefile" || path == "README" || path == "LICENSE";
}

[[nodiscard]] std::pair<std::string_view, std::string_view> split_path_and_line_range(std::string_view title) noexcept {
  const std::size_t colon = title.rfind(':');
  if (colon == std::string_view::npos || colon == 0U || colon + 1U >= title.size()) {
    return {title, {}};
  }
  const std::string_view tail = title.substr(colon + 1U);
  bool digits_only = true;
  bool saw_digit = false;
  for (const char ch : tail) {
    if (ch >= '0' && ch <= '9') {
      saw_digit = true;
    } else if (ch == '-' || ch == 'L' || ch == 'l') {
      continue;
    } else {
      digits_only = false;
      break;
    }
  }
  if (digits_only && saw_digit) {
    return {title.substr(0U, colon), title.substr(colon)};
  }
  return {title, {}};
}

[[nodiscard]] std::string strip_file_link_fragment(std::string_view url) {
  std::string_view path = url;
  if (const std::size_t h = path.find('#'); h != std::string_view::npos) {
    path = path.substr(0U, h);
  }
  return std::string{split_path_and_line_range(path).first};
}

[[nodiscard]] bool contains_cjk_text(std::string_view sv) noexcept {
  std::size_t pos = 0U;
  while (pos < sv.size()) {
    const auto [cp, len] = decode_utf8_codepoint(sv, pos);
    if (len == 0U) {
      break;
    }
    if (is_cjk_or_wide(cp)) {
      return true;
    }
    pos += len;
  }
  return false;
}

[[nodiscard]] bool icontains_ascii(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (needle.size() > haystack.size()) {
    return false;
  }
  auto lower = [](char c) noexcept -> char {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  };
  for (std::size_t i = 0U; i + needle.size() <= haystack.size(); ++i) {
    bool match = true;
    for (std::size_t j = 0U; j < needle.size(); ++j) {
      if (lower(haystack[i + j]) != lower(needle[j])) {
        match = false;
        break;
      }
    }
    if (match) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] std::string to_lower_ascii_str(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char c : sv) {
    out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
  }
  return out;
}

[[nodiscard]] std::string_view trim_cell_sv(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
    sv.remove_prefix(1U);
  }
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
    sv.remove_suffix(1U);
  }
  return sv;
}

[[nodiscard]] iui::IuiPalette iui_palette_from_style(const MarkdownStyle& style) noexcept {
  const bool dark = style.canvas_bg.r < 0.5F;
  const Color sub = lerp_color(style.text, style.muted, 0.35F);
  const Color on_acc = dark ? hex(0x111113) : hex(0xFFFFFF);
  const Color panel = style.panel_bg.a > 0.01F ? style.panel_bg : style.code_bg;
  const Color hover = style.hover_bg.a > 0.01F ? style.hover_bg : lerp_color(panel, style.text, dark ? 0.08F : 0.05F);
  const Color green = style.green.a > 0.01F ? style.green : (dark ? hex(0x34D399) : hex(0x0D9468));
  const Color green_soft = style.green_soft.a > 0.01F ? style.green_soft : (dark ? hex(0x152A23) : hex(0xE8F6F0));
  const Color blue = style.blue.a > 0.01F ? style.blue : (dark ? hex(0x60A5FA) : hex(0x2563EB));
  const Color blue_soft = style.blue_soft.a > 0.01F ? style.blue_soft : (dark ? hex(0x17253B) : hex(0xEBF3FF));
  const Color amber = style.amber.a > 0.01F ? style.amber : (dark ? hex(0xFBBF24) : hex(0xD97706));
  const Color amber_soft = style.amber_soft.a > 0.01F ? style.amber_soft : (dark ? hex(0x2E2414) : hex(0xFEF4E2));
  const Color red = style.red.a > 0.01F ? style.red : (dark ? hex(0xF87171) : hex(0xDC2626));
  const Color red_soft = style.red_soft.a > 0.01F ? style.red_soft : (dark ? hex(0x33191D) : hex(0xFDEEEE));
  const Color hatch = style.chart_hatch.a > 0.01F ? style.chart_hatch : (dark ? hex(0x0B0B0D, 0.48F) : hex(0xFFFFFF, 0.56F));
  std::array<Color, 8> charts = style.chart_colors;
  if (charts[0].a <= 0.01F) {
    charts = (dark ? dark_theme() : light_theme()).chart_colors;
  }
  return iui::IuiPalette{
      .dark = dark,
      .on_accent = style.on_accent,
      .canvas_bg = style.canvas_bg,
      .panel_bg = panel,
      .hover_bg = hover,
      .text = style.text,
      .subtext = sub,
      .muted = style.muted,
      .accent = style.accent,
      .on_accent_fg = on_acc,
      .line = style.rule_color,
      .line_soft = style.rule_color.with_alpha(0.60F),
      .green = green,
      .green_soft = green_soft,
      .blue = blue,
      .blue_soft = blue_soft,
      .amber = amber,
      .amber_soft = amber_soft,
      .red = red,
      .red_soft = red_soft,
      .chart_hatch = hatch,
      .chart_colors = charts,
  };
}

[[nodiscard]] constexpr FontStyle font_style_for(InlineKind kind, FontStyle base_style) noexcept {
  switch (kind) {
    case InlineKind::bold:
      return FontStyle::bold;
    case InlineKind::italic:
      return (base_style == FontStyle::bold || base_style == FontStyle::semibold) ? FontStyle::bold_italic
                                                                                  : FontStyle::italic;
    case InlineKind::bold_italic:
      return FontStyle::bold_italic;
    case InlineKind::inline_code:
    case InlineKind::math_inline:
      return FontStyle::mono;
    case InlineKind::link:
    case InlineKind::footnote_ref:
      return base_style == FontStyle::regular ? FontStyle::medium : base_style;
    case InlineKind::text:
    case InlineKind::strikethrough:
    case InlineKind::soft_break:
    case InlineKind::hard_break:
      return base_style;
  }
  return base_style;
}

[[nodiscard]] Color token_color(const SyntaxPalette& pal, TokenKind kind) noexcept {
  switch (kind) {
    case TokenKind::plain:
      return pal.plain;
    case TokenKind::keyword:
      return pal.keyword;
    case TokenKind::type:
      return pal.type;
    case TokenKind::string:
      return pal.string;
    case TokenKind::number:
      return pal.number;
    case TokenKind::comment:
      return pal.comment;
    case TokenKind::function:
      return pal.function;
    case TokenKind::operator_tok:
      return pal.operator_tok;
    case TokenKind::preprocessor:
      return pal.preprocessor;
  }
  return pal.plain;
}

[[nodiscard]] bool is_diff_language(std::string_view lang) noexcept {
  return lang == "diff" || lang == "patch" || lang == "DIFF";
}

struct AlertVisual {
  std::string_view title;
  Color accent;
  IconKind icon;
};

[[nodiscard]] AlertVisual alert_visual_for(AlertKind kind, const MarkdownStyle& style) noexcept {
  const bool dark_surface = style.text.r > 0.5F && !style.on_accent;
  switch (kind) {
    case AlertKind::note: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0x60A5FA) : hex(0x2563EB));
      return {.title = "Note", .accent = c, .icon = IconKind::alert_circle};
    }
    case AlertKind::tip: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0x34D399) : hex(0x059669));
      return {.title = "Tip", .accent = c, .icon = IconKind::sparkles};
    }
    case AlertKind::important: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0xA78BFA) : hex(0x7C3AED));
      return {.title = "Important", .accent = c, .icon = IconKind::bell};
    }
    case AlertKind::warning: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0xFBBF24) : hex(0xD97706));
      return {.title = "Warning", .accent = c, .icon = IconKind::shield};
    }
    case AlertKind::caution: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0xF87171) : hex(0xDC2626));
      return {.title = "Caution", .accent = c, .icon = IconKind::alert_circle};
    }
  }
  return {.title = "Note", .accent = style.accent, .icon = IconKind::alert_circle};
}

// ---------------------------------------------------------------------------
// Inline flow layout
// ---------------------------------------------------------------------------

struct FlowAtom {
  InlineKind kind{InlineKind::text};
  FontStyle style{FontStyle::regular};
  float font_size{type::body};
  std::string text{};
  std::string url{};
  float width{0.0F};
  float pad_x{0.0F};
  bool is_space{false};
  bool is_newline{false};
  bool glue_to_prev{false};
  std::shared_ptr<math::MathBox> math_box{};
};

[[nodiscard]] bool is_closing_punct_cp(char32_t cp) noexcept {
  switch (cp) {
    case U'.':
    case U',':
    case U';':
    case U':':
    case U'!':
    case U'?':
    case U')':
    case U']':
    case U'}':
    case U'\u3002':  // 。
    case U'\uFF0C':  // ，
    case U'\uFF1B':  // ；
    case U'\uFF1A':  // ：
    case U'\uFF01':  // ！
    case U'\uFF1F':  // ？
    case U'\u3001':  // 、
    case U'\uFF09':  // ）
    case U'\u3011':  // 】
    case U'\u300D':  // 」
    case U'\u300F':  // 』
    case U'\u300B':  // 》
    case U'\u201D':  // ”
    case U'\u2019':  // ’
      return true;
    default:
      return false;
  }
}

[[nodiscard]] bool starts_with_closing_punct(std::string_view sv) noexcept {
  if (sv.empty()) {
    return false;
  }
  const auto [cp, len] = decode_utf8_codepoint(sv, 0U);
  return len > 0U && is_closing_punct_cp(cp);
}

[[nodiscard]] constexpr float footnote_ref_pt(float font_size) noexcept {
  const float scaled = font_size * 0.72F;
  return scaled < 9.8F ? 9.8F : scaled;
}

[[nodiscard]] float inter_block_gap(const BlockNode& prev, const BlockNode& next, const MarkdownStyle& style) noexcept {
  if (prev.is<Heading>()) {
    return style.paragraph_spacing * 0.75F;
  }
  if (prev.is<Paragraph>() && next.is<Paragraph>()) {
    return style.paragraph_spacing;
  }
  if (next.is<Table>() && style.upgraded_tables) {
    return std::max(4.0F, style.block_spacing - 10.0F);
  }
  return style.block_spacing;
}

struct FlowRun {
  InlineKind kind{InlineKind::text};
  FontStyle style{FontStyle::regular};
  float font_size{type::body};
  std::string text{};
  std::string url{};
  float width{0.0F};
  float pad_x{0.0F};
  bool merged{false};
  std::shared_ptr<math::MathBox> math_box{};
};

struct FlowLine {
  std::vector<FlowRun> runs{};
  float width{0.0F};
  float height{0.0F};
  float extra_above{0.0F};
  float extra_below{0.0F};
  bool explicit_break{false};
};

/// Emit a laid-out `math::MathBox` into `out` at `(origin_x, baseline_y)` in block-local coordinates.
void emit_math_box(LaidBlock& out,
                   const math::MathBox& mbox,
                   float origin_x,
                   float baseline_y,
                   Color ink_color,
                   Color error_color,
                   std::uint32_t plain_begin,
                   std::uint32_t plain_end,
                   std::uint8_t scroll_group) {
  out.math_glyphs.reserve(out.math_glyphs.size() + mbox.glyphs.size());
  for (const auto& g : mbox.glyphs) {
    out.math_glyphs.push_back(LaidMathGlyph{
        .glyph_id = g.glyph_id,
        .x = origin_x + g.x,
        .baseline_y = baseline_y + g.baseline_y,
        .pt = g.pt,
        .color = ink_color,
        .plain_begin = plain_begin,
        .plain_end = plain_end,
        .scroll_group = scroll_group,
    });
  }
  for (const auto& t : mbox.text_runs) {
    out.runs.push_back(LaidRun{
        .box = Rect{origin_x + t.x, baseline_y + t.baseline_y - t.pt * 0.9F, t.width, t.pt * 1.25F},
        .baseline = baseline_y + t.baseline_y,
        .pt = t.pt,
        .font = t.style,
        .role = RunRole::math_text,
        .color = t.is_error ? error_color : ink_color,
        .text = t.utf8,
        .plain_begin = plain_begin,
        .plain_end = plain_end,
        .selectable = false,
        .scroll_group = scroll_group,
    });
  }
  for (const Rect& r : mbox.rules) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::rect,
        .rect = r.translated(origin_x, baseline_y),
        .fill = ink_color,
        .plain_begin = plain_begin,
        .plain_end = plain_end,
        .scroll_group = scroll_group,
    });
  }
  for (const Rect& w : mbox.wavy_lines) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::wavy_underline,
        .rect = w.translated(origin_x, baseline_y),
        .fill = error_color.with_alpha(0.78F),
        .plain_begin = plain_begin,
        .plain_end = plain_end,
        .scroll_group = scroll_group,
    });
  }
}

[[nodiscard]] Color math_error_color(const MarkdownStyle& style) noexcept {
  if (style.on_accent) {
    return hex(0xFDE047);
  }
  const bool dark_surface = style.text.r > 0.5F;
  return dark_surface ? hex(0xFB7185) : hex(0xDC2626);
}

void append_broken_chunks(TextMeasurer& measurer,
                          std::vector<FlowAtom>& atoms,
                          InlineKind kind,
                          FontStyle style,
                          float font_size,
                          std::string_view text,
                          const std::string& url,
                          float max_width,
                          float pad_x) {
  const float avail = std::max(kMinLayoutWidth, max_width - pad_x * 2.0F);
  std::size_t pos = 0;
  while (pos < text.size()) {
    std::size_t chunk_end = pos;
    float chunk_w = 0.0F;
    while (chunk_end < text.size()) {
      const auto [cp, len] = decode_utf8_codepoint(text, chunk_end);
      if (len == 0U) {
        break;
      }
      const float cw = measurer.advance(text.substr(chunk_end, len), font_size, style);
      if (chunk_end > pos && chunk_w + cw > avail) {
        break;
      }
      chunk_w += cw;
      chunk_end += len;
    }
    if (chunk_end == pos) {
      const auto [cp, len] = decode_utf8_codepoint(text, pos);
      chunk_end = pos + std::max<std::size_t>(1U, len);
      chunk_w = measurer.advance(text.substr(pos, chunk_end - pos), font_size, style);
    }
    const std::string_view chunk_sv = text.substr(pos, chunk_end - pos);
    const float exact_w = measurer.advance(chunk_sv, font_size, style);
    atoms.push_back(FlowAtom{
        .kind = kind,
        .style = style,
        .font_size = font_size,
        .text = std::string{chunk_sv},
        .url = url,
        .width = exact_w + pad_x * 2.0F,
        .pad_x = pad_x,
        .is_space = false,
        .is_newline = false,
    });
    pos = chunk_end;
  }
}

[[nodiscard]] std::vector<FlowAtom> tokenize_inlines(TextMeasurer& measurer,
                                                     std::span<const InlineSpan> spans,
                                                     const MarkdownStyle& md_style,
                                                     float font_size,
                                                     FontStyle base_style,
                                                     float max_width) {
  std::vector<FlowAtom> atoms;
  const float fn_pt = footnote_ref_pt(font_size);

  auto prev_is_content = [&atoms]() noexcept -> bool {
    return !atoms.empty() && !atoms.back().is_space && !atoms.back().is_newline;
  };

  for (const InlineSpan& span : spans) {
    if (span.kind == InlineKind::hard_break) {
      atoms.push_back(FlowAtom{.is_newline = true});
      continue;
    }
    if (span.kind == InlineKind::soft_break) {
      if (md_style.soft_break_as_newline) {
        atoms.push_back(FlowAtom{.is_newline = true});
      } else {
        const float sw = measurer.advance(" ", font_size, base_style);
        atoms.push_back(FlowAtom{
            .kind = InlineKind::text,
            .style = base_style,
            .font_size = font_size,
            .text = " ",
            .width = sw,
            .is_space = true,
        });
      }
      continue;
    }

    if (span.text.empty()) {
      continue;
    }

    if (span.kind == InlineKind::footnote_ref) {
      const std::string display = "[" + span.text + "]";
      const float tw = measurer.advance(display, fn_pt, FontStyle::semibold);
      atoms.push_back(FlowAtom{
          .kind = InlineKind::footnote_ref,
          .style = FontStyle::semibold,
          .font_size = fn_pt,
          .text = display,
          .url = span.text,
          .width = tw + kFootnoteRefPadX,
          .pad_x = kFootnoteRefPadX,
          .glue_to_prev = prev_is_content(),
      });
      continue;
    }

    if (span.kind == InlineKind::math_inline) {
      constexpr float kMathPadX = 2.0F;
      const float math_pt = font_size * 1.07F;
      auto res = math::layout_math(span.text, math_pt, /*display_mode=*/false, measurer);
      auto box_ptr = std::make_shared<math::MathBox>(std::move(res.body));
      atoms.push_back(FlowAtom{
          .kind = InlineKind::math_inline,
          .style = base_style,
          .font_size = math_pt,
          .text = span.text,
          .width = box_ptr->width + kMathPadX * 2.0F,
          .pad_x = kMathPadX,
          .math_box = std::move(box_ptr),
      });
      continue;
    }

    if (span.kind == InlineKind::inline_code) {
      const float tw = measurer.advance(span.text, font_size, FontStyle::mono);
      if (tw <= max_width) {
        atoms.push_back(FlowAtom{
            .kind = InlineKind::inline_code,
            .style = FontStyle::mono,
            .font_size = font_size,
            .text = span.text,
            .url = span.url,
            .width = tw,
            .pad_x = 0.0F,
        });
      } else {
        append_broken_chunks(measurer,
                             atoms,
                             InlineKind::inline_code,
                             FontStyle::mono,
                             font_size,
                             span.text,
                             span.url,
                             max_width,
                             0.0F);
      }
      continue;
    }

    const FontStyle fstyle = font_style_for(span.kind, base_style);
    const std::string_view sv = span.text;
    std::size_t pos = 0;
    while (pos < sv.size()) {
      if (sv[pos] == ' ' || sv[pos] == '\t') {
        std::size_t end = pos;
        while (end < sv.size() && (sv[end] == ' ' || sv[end] == '\t')) {
          ++end;
        }
        const std::string_view space_str = (sv[pos] == '\t') ? std::string_view{"  "} : std::string_view{" "};
        const float sw = measurer.advance(space_str, font_size, fstyle);
        atoms.push_back(FlowAtom{
            .kind = span.kind,
            .style = fstyle,
            .font_size = font_size,
            .text = std::string{space_str},
            .url = span.url,
            .width = sw,
            .is_space = true,
        });
        pos = end;
        continue;
      }

      const auto [cp, len] = decode_utf8_codepoint(sv, pos);
      if (is_cjk_or_wide(cp)) {
        const std::string_view ch_sv = sv.substr(pos, len);
        const float cw = measurer.advance(ch_sv, font_size, fstyle);
        atoms.push_back(FlowAtom{
            .kind = span.kind,
            .style = fstyle,
            .font_size = font_size,
            .text = std::string{ch_sv},
            .url = span.url,
            .width = cw,
            .glue_to_prev = prev_is_content() && is_closing_punct_cp(cp),
        });
        pos += len;
        continue;
      }

      const std::size_t word_start = pos;
      while (pos < sv.size()) {
        if (sv[pos] == ' ' || sv[pos] == '\t') {
          break;
        }
        const auto [next_cp, next_len] = decode_utf8_codepoint(sv, pos);
        if (is_cjk_or_wide(next_cp)) {
          break;
        }
        pos += next_len;
        if (next_cp == U'/' && pos < sv.size() && sv[pos] != '/') {
          break;
        }
        if (next_cp == U'-' && pos - word_start >= 4U) {
          break;
        }
      }
      const std::string_view word = sv.substr(word_start, pos - word_start);
      const float ww = measurer.advance(word, font_size, fstyle);
      if (ww <= max_width) {
        atoms.push_back(FlowAtom{
            .kind = span.kind,
            .style = fstyle,
            .font_size = font_size,
            .text = std::string{word},
            .url = span.url,
            .width = ww,
            .glue_to_prev = prev_is_content() && starts_with_closing_punct(word),
        });
      } else {
        append_broken_chunks(measurer, atoms, span.kind, fstyle, font_size, word, span.url, max_width, 0.0F);
      }
    }
  }
  return atoms;
}

void push_atom_to_line(FlowLine& line, const FlowAtom& atom, float base_lh, float base_baseline) {
  if (!line.runs.empty() && atom.kind != InlineKind::inline_code && atom.kind != InlineKind::footnote_ref &&
      atom.kind != InlineKind::math_inline) {
    FlowRun& prev = line.runs.back();
    if (prev.kind == atom.kind && prev.style == atom.style && prev.url == atom.url &&
        std::abs(prev.font_size - atom.font_size) < 0.01F) {
      prev.text.append(atom.text);
      prev.width += atom.width;
      prev.merged = true;
      line.width += atom.width;
      return;
    }
  }
  if (atom.kind == InlineKind::math_inline && atom.math_box) {
    const float avail_above = std::max(0.0F, base_baseline - 2.0F);
    const float avail_below = std::max(0.0F, (base_lh - base_baseline) - 2.0F);
    line.extra_above = std::max(line.extra_above, std::max(0.0F, atom.math_box->ascent - avail_above));
    line.extra_below = std::max(line.extra_below, std::max(0.0F, atom.math_box->descent - avail_below));
    line.height = base_lh + line.extra_above + line.extra_below;
  }
  line.runs.push_back(FlowRun{
      .kind = atom.kind,
      .style = atom.style,
      .font_size = atom.font_size,
      .text = atom.text,
      .url = atom.url,
      .width = atom.width,
      .pad_x = atom.pad_x,
      .math_box = atom.math_box,
  });
  line.width += atom.width;
}

void finalize_flow_line(TextMeasurer& measurer, FlowLine& line) {
  while (!line.runs.empty()) {
    FlowRun& back = line.runs.back();
    if (back.kind == InlineKind::inline_code || back.kind == InlineKind::footnote_ref ||
        back.kind == InlineKind::math_inline) {
      break;
    }
    const std::size_t orig = back.text.size();
    while (!back.text.empty() && back.text.back() == ' ') {
      back.text.pop_back();
    }
    if (back.text.empty()) {
      line.runs.pop_back();
      continue;
    }
    if (back.text.size() != orig) {
      back.merged = true;
    }
    break;
  }

  // Re-measure merged runs as whole strings so kerning, Inter dynamic tracking, and CJK-Latin gaps
  // match the actual HarfBuzz draw advance (eliminating drift gaps between adjacent runs).
  float total_w = 0.0F;
  for (FlowRun& run : line.runs) {
    if (run.merged && run.kind != InlineKind::footnote_ref && run.kind != InlineKind::math_inline) {
      run.width = measurer.advance(run.text, run.font_size, run.style) + run.pad_x * 2.0F;
      run.merged = false;
    }
    total_w += run.width;
  }
  line.width = total_w;
}

[[nodiscard]] std::vector<FlowLine> layout_inlines(TextMeasurer& measurer,
                                                   std::span<const InlineSpan> spans,
                                                   const MarkdownStyle& md_style,
                                                   float font_size,
                                                   FontStyle base_style,
                                                   float max_width) {
  const float eff_w = std::max(kMinLayoutWidth, max_width);
  const FontMetrics base_m = measurer.metrics(font_size, base_style);
  const float base_lh = std::max(base_m.line_height, font_size * 1.56F);
  const float base_baseline = base_m.baseline_offset_for_center(base_lh);

  std::vector<FlowLine> lines;
  if (spans.empty()) {
    return lines;
  }

  const std::vector<FlowAtom> atoms = tokenize_inlines(measurer, spans, md_style, font_size, base_style, eff_w);
  FlowLine cur{};
  cur.height = base_lh;

  for (std::size_t i = 0U; i < atoms.size(); ++i) {
    const FlowAtom& atom = atoms[i];
    if (atom.is_newline) {
      finalize_flow_line(measurer, cur);
      cur.explicit_break = true;
      lines.push_back(std::move(cur));
      cur = FlowLine{};
      cur.height = base_lh;
      continue;
    }
    if (atom.is_space && cur.runs.empty()) {
      continue;
    }
    float group_w = atom.width;
    if (!atom.is_space) {
      for (std::size_t j = i + 1U; j < atoms.size() && atoms[j].glue_to_prev; ++j) {
        if (group_w + atoms[j].width > eff_w) {
          break;
        }
        group_w += atoms[j].width;
      }
    }
    if (!cur.runs.empty() && cur.width + group_w > eff_w + 0.25F) {
      finalize_flow_line(measurer, cur);
      lines.push_back(std::move(cur));
      cur = FlowLine{};
      cur.height = base_lh;
      if (atom.is_space) {
        continue;
      }
    }
    push_atom_to_line(cur, atom, base_lh, base_baseline);
  }

  finalize_flow_line(measurer, cur);
  if (!cur.runs.empty() || !lines.empty()) {
    lines.push_back(std::move(cur));
  }
  return lines;
}

[[nodiscard]] float measure_inlines_unwrapped(TextMeasurer& measurer,
                                              std::span<const InlineSpan> spans,
                                              const MarkdownStyle& md_style,
                                              float font_size,
                                              FontStyle base_style) {
  const float fn_pt = footnote_ref_pt(font_size);
  float max_w = 0.0F;
  float cur_w = 0.0F;
  for (const InlineSpan& span : spans) {
    if (span.kind == InlineKind::hard_break || (span.kind == InlineKind::soft_break && md_style.soft_break_as_newline)) {
      max_w = std::max(max_w, cur_w);
      cur_w = 0.0F;
      continue;
    }
    if (span.kind == InlineKind::soft_break) {
      cur_w += measurer.advance(" ", font_size, base_style);
      continue;
    }
    if (span.kind == InlineKind::footnote_ref) {
      cur_w += measurer.advance("[" + span.text + "]", fn_pt, FontStyle::semibold) + kFootnoteRefPadX;
      continue;
    }
    if (span.kind == InlineKind::math_inline) {
      cur_w += math::layout_math(span.text, font_size * 1.07F, false, measurer).body.width + 4.0F;
      continue;
    }

    if (span.kind == InlineKind::inline_code) {
      cur_w += measurer.advance(span.text, font_size, FontStyle::mono);
    } else {
      cur_w += measurer.advance(span.text, font_size, font_style_for(span.kind, base_style));
    }
  }
  return std::max(max_w, cur_w);
}

/// Minimum intrinsic width of an inline sequence (widest unbreakable word/code pill) for CSS auto-table sizing.
[[nodiscard]] float measure_inlines_min_word(TextMeasurer& measurer,
                                             std::span<const InlineSpan> spans,
                                             const MarkdownStyle& md_style,
                                             float font_size,
                                             FontStyle base_style) {
  const auto atoms = tokenize_inlines(measurer, spans, md_style, font_size, base_style, 10000.0F);
  float max_atom = 0.0F;
  for (const auto& a : atoms) {
    if (!a.is_space && !a.is_newline) {
      max_atom = std::max(max_atom, a.width);
    }
  }
  return max_atom;
}

/// Emit laid-out inline runs into `out` block at `(origin_x, origin_y)`, updating `out.plain` and returning box size.
MarkdownMetrics emit_inlines(LaidBlock& out,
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
                             const std::unordered_map<std::string, std::string>* footnote_previews = nullptr) {
  const std::vector<FlowLine> lines = layout_inlines(measurer, spans, md_style, font_size, base_style, max_width);
  if (lines.empty()) {
    return MarkdownMetrics{};
  }

  const FontMetrics base_m = measurer.metrics(font_size, base_style);
  const float base_lh = std::max(base_m.line_height, font_size * 1.56F);

  float cur_y = origin_y;
  float max_line_w = 0.0F;

  for (std::size_t li = 0U; li < lines.size(); ++li) {
    const FlowLine& line = lines[li];
    max_line_w = std::max(max_line_w, line.width);
    if (li > 0U && !out.plain.empty() && out.plain.back() != '\n' && out.plain.back() != '\t') {
      out.plain.push_back(lines[li - 1U].explicit_break ? '\n' : ' ');
    }

    float rx = origin_x;
    if (align == ColumnAlign::center) {
      rx = origin_x + std::max(0.0F, (max_width - line.width) * 0.5F);
    } else if (align == ColumnAlign::right) {
      rx = origin_x + std::max(0.0F, max_width - line.width);
    }
    const float baseline_y = cur_y + line.extra_above + base_m.baseline_offset_for_center(base_lh);

    for (const FlowRun& run : line.runs) {
      const auto p_begin = static_cast<std::uint32_t>(out.plain.size());
      out.plain.append(run.text);
      const auto p_end = static_cast<std::uint32_t>(out.plain.size());

      if (run.kind == InlineKind::math_inline && run.math_box) {
        const float box_top = std::min(cur_y, baseline_y - run.math_box->ascent - 1.0F);
        const float box_bot = std::max(cur_y + line.height, baseline_y + run.math_box->descent + 1.0F);
        emit_math_box(out,
                      *run.math_box,
                      rx + run.pad_x,
                      baseline_y,
                      md_style.text,
                      math_error_color(md_style),
                      p_begin,
                      p_end,
                      scroll_group);
        out.runs.push_back(LaidRun{
            .box = Rect{rx, box_top, run.width, std::max(1.0F, box_bot - box_top)},
            .baseline = baseline_y,
            .pt = run.font_size,
            .font = run.style,
            .role = RunRole::math_anchor,
            .color = md_style.text,
            .text = run.text,
            .plain_begin = p_begin,
            .plain_end = p_end,
            .selectable = true,
            .scroll_group = scroll_group,
        });
      } else if (run.kind == InlineKind::inline_code) {
        // Pure typographic inline code: zero background box, zero pill padding, distinctive monospace ink directly on canvas.
        out.runs.push_back(LaidRun{
            .box = Rect{rx, cur_y, run.width, line.height},
            .baseline = baseline_y,
            .pt = run.font_size,
            .font = run.style,
            .role = RunRole::inline_code,
            .color = md_style.inline_code_fg,
            .text = run.text,
            .plain_begin = p_begin,
            .plain_end = p_end,
            .selectable = true,
            .scroll_group = scroll_group,
        });
      } else if (run.kind == InlineKind::footnote_ref) {
        const float chip_h = run.font_size * 1.24F;
        const float sup_y = cur_y + std::max(0.0F, (line.height - chip_h) * 0.06F);
        const float sup_baseline = sup_y + measurer.metrics(run.font_size, run.style).baseline_offset_for_center(chip_h);
        const Rect chip_rect{rx, sup_y, run.width, chip_h};
        out.runs.push_back(LaidRun{
            .box = Rect{rx, cur_y, run.width, line.height},
            .baseline = sup_baseline,
            .pt = run.font_size,
            .font = run.style,
            .role = RunRole::footnote_ref,
            .color = md_style.link,
            .text = run.text,
            .url = run.url,
            .plain_begin = p_begin,
            .plain_end = p_end,
            .selectable = true,
            .scroll_group = scroll_group,
        });
        std::string preview_lbl = run.text;
        if (footnote_previews != nullptr) {
          if (const auto it = footnote_previews->find(run.url); it != footnote_previews->end() && !it->second.empty()) {
            preview_lbl = it->second;
          }
        }
        out.actions.push_back(LaidAction{
            .kind = LaidAction::Kind::jump_footnote,
            .rect = chip_rect,
            .payload = run.url,
            .label = std::move(preview_lbl),
            .scroll_group = scroll_group,
        });
      } else if (run.kind == InlineKind::link) {
        const Rect line_rect{rx, cur_y, run.width, line.height};
        const Rect link_rect{rx, cur_y + 1.0F, run.width, line.height - 2.0F};
        out.runs.push_back(LaidRun{
            .box = line_rect,
            .baseline = baseline_y,
            .pt = run.font_size,
            .font = run.style,
            .role = RunRole::link,
            .color = md_style.link,
            .text = run.text,
            .url = run.url,
            .plain_begin = p_begin,
            .plain_end = p_end,
            .selectable = true,
            .scroll_group = scroll_group,
        });
        if (!run.url.empty()) {
          if (is_workspace_relative_file_link(run.url)) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::iui_open_file,
                .rect = link_rect,
                .payload = strip_file_link_fragment(run.url),
                .label = run.text,
                .scroll_group = scroll_group,
            });
          } else {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::open_url,
                .rect = link_rect,
                .payload = run.url,
                .label = run.text,
                .scroll_group = scroll_group,
            });
          }
        }
      } else {
        const bool is_strike = (run.kind == InlineKind::strikethrough);
        out.runs.push_back(LaidRun{
            .box = Rect{rx, cur_y, run.width, line.height},
            .baseline = baseline_y,
            .pt = run.font_size,
            .font = run.style,
            .role = is_strike ? RunRole::strikethrough : RunRole::text,
            .color = is_strike ? md_style.muted : md_style.text,
            .text = run.text,
            .plain_begin = p_begin,
            .plain_end = p_end,
            .selectable = true,
            .scroll_group = scroll_group,
        });
      }
      rx += run.width;
    }
    cur_y += line.height;
  }

  return MarkdownMetrics{.width = max_line_w, .height = cur_y - origin_y};
}

// ---------------------------------------------------------------------------
// Block layout helpers (single-pass pure builders)
// ---------------------------------------------------------------------------

struct VisualCodeToken {
  TokenKind kind{TokenKind::plain};
  std::string text{};
  float width{0.0F};
};

struct VisualCodeLine {
  std::size_t source_line_1based{0};  ///< 1-based line number on first wrapped line, 0 on continuation lines.
  char diff_sign{' '};                ///< '+', '-', or ' '.
  std::vector<VisualCodeToken> tokens{};
};

[[nodiscard]] std::vector<VisualCodeLine>
wrap_code_block(TextMeasurer& measurer, const CodeBlock& block, const MarkdownStyle& style, float inner_w) {
  const float eff_w = std::max(kMinLayoutWidth, inner_w);
  const float pt = style.code_font_size;
  const bool is_diff = is_diff_language(block.language);
  std::vector<VisualCodeLine> out;

  if (block.lines.empty()) {
    out.push_back(VisualCodeLine{.source_line_1based = 1U});
    return out;
  }

  for (std::size_t line_idx = 0U; line_idx < block.lines.size(); ++line_idx) {
    const CodeLine& src_line = block.lines[line_idx];
    char sign = ' ';
    if (is_diff && !src_line.tokens.empty()) {
      const std::string_view first_tok = src_line.tokens.front().slice(block.code);
      if (!first_tok.empty()) {
        const char c0 = first_tok.front();
        if (c0 == '+' && !first_tok.starts_with("+++")) {
          sign = '+';
        } else if (c0 == '-' && !first_tok.starts_with("---")) {
          sign = '-';
        }
      }
    }

    VisualCodeLine cur{.source_line_1based = line_idx + 1U, .diff_sign = sign};
    float cur_w = 0.0F;

    if (src_line.tokens.empty()) {
      out.push_back(std::move(cur));
      continue;
    }

    for (const CodeToken& tok : src_line.tokens) {
      const std::string_view tok_text = tok.slice(block.code);
      std::string expanded;
      expanded.reserve(tok_text.size());
      for (const char c : tok_text) {
        if (c == '\t') {
          expanded.append("  ");
        } else {
          expanded.push_back(c);
        }
      }

      const float tw = measurer.advance(expanded, pt, FontStyle::mono);
      if (cur_w + tw <= eff_w + 0.25F) {
        cur.tokens.push_back(VisualCodeToken{.kind = tok.kind, .text = std::move(expanded), .width = tw});
        cur_w += tw;
        continue;
      }

      if (!cur.tokens.empty() && tw <= eff_w) {
        out.push_back(std::move(cur));
        cur = VisualCodeLine{.source_line_1based = 0U, .diff_sign = sign};
        cur.tokens.push_back(VisualCodeToken{.kind = tok.kind, .text = std::move(expanded), .width = tw});
        cur_w = tw;
        continue;
      }

      std::size_t pos = 0;
      while (pos < expanded.size()) {
        std::size_t end = pos;
        float chunk_w = 0.0F;
        while (end < expanded.size()) {
          const auto [cp, len] = decode_utf8_codepoint(expanded, end);
          if (len == 0U) {
            break;
          }
          const float cw = measurer.advance(std::string_view{expanded}.substr(end, len), pt, FontStyle::mono);
          if (cur_w + chunk_w + cw > eff_w + 0.25F && (cur_w > 0.0F || end > pos)) {
            break;
          }
          chunk_w += cw;
          end += len;
        }
        if (end == pos) {
          if (!cur.tokens.empty()) {
            out.push_back(std::move(cur));
            cur = VisualCodeLine{.source_line_1based = 0U, .diff_sign = sign};
            cur_w = 0.0F;
            continue;
          }
          const auto [cp, len] = decode_utf8_codepoint(expanded, pos);
          end = pos + std::max<std::size_t>(1U, len);
          chunk_w = measurer.advance(std::string_view{expanded}.substr(pos, end - pos), pt, FontStyle::mono);
        }
        const std::string_view chunk_sv = std::string_view{expanded}.substr(pos, end - pos);
        const float exact_chunk_w = measurer.advance(chunk_sv, pt, FontStyle::mono);
        cur.tokens.push_back(
            VisualCodeToken{.kind = tok.kind, .text = std::string{chunk_sv}, .width = exact_chunk_w});
        cur_w += exact_chunk_w;
        pos = end;
        if (pos < expanded.size()) {
          out.push_back(std::move(cur));
          cur = VisualCodeLine{.source_line_1based = 0U, .diff_sign = sign};
          cur_w = 0.0F;
        }
      }
    }
    out.push_back(std::move(cur));
  }
  return out;
}

[[nodiscard]] std::string format_table_markdown(const Table& table) {
  std::string out;
  auto append_row = [&out](const std::vector<TableCell>& cells) {
    out.push_back('|');
    for (const auto& cell : cells) {
      out.push_back(' ');
      out.append(plain_text(cell));
      out.append(" |");
    }
    out.push_back('\n');
  };
  append_row(table.headers);
  out.push_back('|');
  for (std::size_t c = 0; c < table.headers.size(); ++c) {
    const ColumnAlign al = c < table.alignments.size() ? table.alignments[c] : ColumnAlign::left;
    if (al == ColumnAlign::center) {
      out.append(" :---: |");
    } else if (al == ColumnAlign::right) {
      out.append(" ---: |");
    } else {
      out.append(" :--- |");
    }
  }
  out.push_back('\n');
  for (const auto& row : table.rows) {
    append_row(row);
  }
  if (!out.empty() && out.back() == '\n') {
    out.pop_back();
  }
  return out;
}

[[nodiscard]] std::string_view truncate_utf8_prefix(std::string_view sv, std::size_t max_bytes) noexcept {
  if (sv.size() <= max_bytes) {
    return sv;
  }
  std::size_t cut = max_bytes;
  while (cut > 0U && (static_cast<unsigned char>(sv[cut]) & 0xC0U) == 0x80U) {
    --cut;
  }
  return sv.substr(0U, cut);
}

void merge_child_block(LaidBlock& dst, const LaidBlock& child, float dx, float dy) {
  if (!child.plain.empty()) {
    if (!dst.plain.empty() && dst.plain.back() != '\n') {
      dst.plain.push_back('\n');
    }
  }
  const auto actual_base = static_cast<std::uint32_t>(dst.plain.size());
  dst.plain.append(child.plain);

  // Nested blocks live inside a parent block without nested scroll viewports; force scroll_group 0 so nothing hides.
  for (LaidDecor d : child.decor) {
    d.rect = d.rect.translated(dx, dy);
    d.scroll_group = 0U;
    if (d.plain_end > d.plain_begin) {
      d.plain_begin += actual_base;
      d.plain_end += actual_base;
    }
    dst.decor.push_back(std::move(d));
  }
  for (LaidRun r : child.runs) {
    r.box = r.box.translated(dx, dy);
    r.baseline += dy;
    r.scroll_group = 0U;
    if (r.plain_end > r.plain_begin) {
      r.plain_begin += actual_base;
      r.plain_end += actual_base;
    }
    dst.runs.push_back(std::move(r));
  }
  for (LaidMathGlyph mg : child.math_glyphs) {
    mg.x += dx;
    mg.baseline_y += dy;
    mg.scroll_group = 0U;
    mg.plain_begin += actual_base;
    mg.plain_end += actual_base;
    dst.math_glyphs.push_back(mg);
  }
  for (LaidAction a : child.actions) {
    a.rect = a.rect.translated(dx, dy);
    a.scroll_group = 0U;
    dst.actions.push_back(std::move(a));
  }
}

struct BlockLayoutCtx {
  bool is_first_block{false};
  int list_depth{0};
  bool code_expanded{false};
  bool mermaid_show_source{false};
  bool allow_hscroll{true};
  bool allow_toggles{true};
  BlockUiState ui{};
  const std::unordered_map<std::string, std::string>* footnote_previews{nullptr};
};

[[nodiscard]] LaidBlock layout_single_block(const BlockNode& block,
                                            const MarkdownStyle& style,
                                            float max_width,
                                            TextMeasurer& measurer,
                                            const BlockLayoutCtx& bctx);

[[nodiscard]] LaidBlock layout_block_sequence(std::span<const BlockNode> blocks,
                                              const MarkdownStyle& style,
                                              float max_width,
                                              TextMeasurer& measurer,
                                              int list_depth,
                                              const std::unordered_map<std::string, std::string>* footnote_previews = nullptr) {
  LaidBlock combined{};
  float cur_y = 0.0F;
  float max_w = 0.0F;
  for (std::size_t i = 0; i < blocks.size(); ++i) {
    if (i > 0) {
      cur_y += inter_block_gap(blocks[i - 1], blocks[i], style);
    }
    const BlockLayoutCtx child_ctx{
        .is_first_block = (i == 0),
        .list_depth = list_depth,
        .code_expanded = true,
        .mermaid_show_source = false,
        .allow_hscroll = false,
        .allow_toggles = false,
        .footnote_previews = footnote_previews,
    };
    const LaidBlock child = layout_single_block(blocks[i], style, max_width, measurer, child_ctx);
    merge_child_block(combined, child, 0.0F, cur_y);
    max_w = std::max(max_w, child.width);
    cur_y += child.height;
  }
  combined.width = max_w;
  combined.height = cur_y;
  return combined;
}

[[nodiscard]] bool is_mermaid_language(std::string_view lang) noexcept {
  if (lang.size() != 7U) {
    return false;
  }
  constexpr std::string_view kTarget = "mermaid";
  for (std::size_t i = 0U; i < 7U; ++i) {
    const unsigned char a = static_cast<unsigned char>(lang[i]);
    const unsigned char lower = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a - 'A' + 'a') : a;
    if (lower != static_cast<unsigned char>(kTarget[i])) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] LaidBlock layout_mermaid_streaming(const CodeBlock& block,
                                                 const MarkdownStyle& style,
                                                 float eff_w,
                                                 TextMeasurer& measurer) {
  LaidBlock out{};
  out.is_streaming_code = true;
  out.plain = block.code;

  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
  const FontMetrics cm = measurer.metrics(style.code_font_size, FontStyle::mono);
  const float line_h = std::max(cm.line_height, style.code_font_size * 1.44F);

  // Extract up to the latest 4 non-empty lines as a calm streaming preview.
  std::vector<std::string_view> tail_lines;
  std::size_t pos = 0U;
  while (pos <= block.code.size()) {
    const std::size_t nl = block.code.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? block.code.size() : nl;
    std::string_view sv = std::string_view{block.code}.substr(pos, end - pos);
    if (!sv.empty() && sv.back() == '\r') {
      sv.remove_suffix(1U);
    }
    if (!sv.empty()) {
      tail_lines.push_back(sv);
    }
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }
  if (tail_lines.size() > 4U) {
    tail_lines.erase(tail_lines.begin(), tail_lines.end() - 4);
  }

  const float body_h = std::max(1.0F, static_cast<float>(tail_lines.size())) * line_h + kCodePadBottom;
  const float shimmer_y = kCodeMetaTop + kCodeMetaH + 1.0F;
  const float body_top_y = shimmer_y + 7.0F;
  const float total_h = body_top_y + body_h;
  const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;

  // Borderless subtle surface while streaming, with inset shimmer bar cleanly below metadata row.
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect,
      .rect = Rect{0.0F, 0.0F, eff_w, total_h},
      .radius = kCodeRadius,
      .fill = style.code_bg,
  });
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::math_shimmer,
      .rect = Rect{kCodePadX, shimmer_y, std::max(0.0F, eff_w - kCodePadX * 2.0F), 2.0F},
      .radius = 1.0F,
      .fill = shimmer_col,
  });

  const std::string_view badge = "mermaid · streaming…";
  out.runs.push_back(LaidRun{
      .box = Rect{kCodePadX, kCodeMetaTop, measurer.advance(badge, type::meta, FontStyle::medium), kCodeMetaH},
      .baseline = kCodeMetaTop + lm.baseline_offset_for_center(kCodeMetaH),
      .pt = type::meta,
      .font = FontStyle::medium,
      .role = RunRole::marker,
      .color = style.muted,
      .text = std::string{badge},
      .selectable = false,
  });

  const float max_line_w = std::max(40.0F, eff_w - kCodePadX * 2.0F);
  float ly = body_top_y;
  out.plain.clear();
  for (std::size_t idx = 0U; idx < tail_lines.size(); ++idx) {
    const std::string_view sv = tail_lines[idx];
    const std::string_view clipped = truncate_utf8_prefix(sv, 96U);
    if (idx > 0U) {
      out.plain.push_back('\n');
    }
    const auto p_begin = static_cast<std::uint32_t>(out.plain.size());
    out.plain.append(clipped);
    const auto p_end = static_cast<std::uint32_t>(out.plain.size());
    const float lw = std::min(max_line_w, measurer.advance(clipped, style.code_font_size, FontStyle::mono));
    out.runs.push_back(LaidRun{
        .box = Rect{kCodePadX, ly, lw, line_h},
        .baseline = ly + cm.baseline_offset_for_center(line_h),
        .pt = style.code_font_size,
        .font = FontStyle::mono,
        .role = RunRole::text,
        .color = style.muted,
        .text = std::string{clipped},
        .plain_begin = p_begin,
        .plain_end = p_end,
        .selectable = true,
    });
    ly += line_h;
  }

  out.width = eff_w;
  out.height = total_h;
  return out;
}

[[nodiscard]] LaidBlock layout_mermaid_diagram(const CodeBlock& block,
                                               const mermaid::MermaidDiagram& diag,
                                               const MarkdownStyle& style,
                                               float eff_w,
                                               TextMeasurer& measurer,
                                               bool allow_hscroll,
                                               bool allow_toggles) {
  LaidBlock out{};
  out.plain = block.code;

  const bool dark_surface = style.canvas_bg.r < 0.5F;
  const mermaid::DiagramPalette pal =
      mermaid::DiagramPalette::for_theme(dark_surface, style.on_accent, style.accent, style.canvas_bg);
  const mermaid::DiagramScene scene = mermaid::layout_mermaid(diag, pal, measurer, eff_w);

  // Reserve a clean in-block top-right hover lane so Source / Copy never overlap diagram nodes, containers, or back-edges.
  constexpr float kActionBtnH = 22.0F;
  constexpr float kActionClearance = 28.0F;
  float min_ink_y = scene.height;
  for (const auto& p : scene.primitives) {
    min_ink_y = std::min(min_ink_y, p.rect.y);
  }
  for (const auto& lbl : scene.labels) {
    min_ink_y = std::min(min_ink_y, lbl.box.y);
  }
  const float dy = (min_ink_y < kActionClearance) ? (kActionClearance - min_ink_y) : 0.0F;
  const float body_h = std::max(56.0F, dy + scene.height);
  const bool scene_wider = scene.width > eff_w + 0.5F;
  const bool overflows = allow_hscroll && scene_wider;
  const std::uint8_t sg = overflows ? 1U : 0U;
  const float dx = scene_wider ? 0.0F : std::max(0.0F, (eff_w - scene.width) * 0.5F);

  if (allow_toggles) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_mermaid_source,
        .rect = Rect{std::max(0.0F, eff_w - 114.0F), 0.0F, 54.0F, kActionBtnH},
        .label = "Source",
        .hover_only = true,
    });
  }
  out.actions.push_back(LaidAction{
      .kind = LaidAction::Kind::copy_code,
      .rect = Rect{std::max(0.0F, eff_w - 56.0F), 0.0F, 56.0F, kActionBtnH},
      .payload = block.code,
      .label = "Copy",
      .hover_only = true,
  });

  // Convert vector primitives into LaidDecor in exact back-to-front order.
  out.decor.reserve(scene.primitives.size());
  for (const auto& p : scene.primitives) {
    LaidDecor d{
        .rect = p.rect.translated(dx, dy),
        .aux = p.aux,
        .radius = p.radius,
        .fill = p.fill,
        .border = p.border,
        .border_w = p.border_w,
        .icon = p.icon,
        .scroll_group = sg,
    };
    switch (p.kind) {
      case ScenePrimitiveKind::rect:
        d.kind = LaidDecor::Kind::rect;
        break;
      case ScenePrimitiveKind::rect_gradient:
        d.kind = LaidDecor::Kind::rect_gradient;
        break;
      case ScenePrimitiveKind::rect_hatched:
        d.kind = LaidDecor::Kind::rect_hatched;
        break;
      case ScenePrimitiveKind::divider:
        d.kind = LaidDecor::Kind::divider;
        break;
      case ScenePrimitiveKind::circle:
        d.kind = LaidDecor::Kind::circle;
        break;
      case ScenePrimitiveKind::ring:
        d.kind = LaidDecor::Kind::ring;
        break;
      case ScenePrimitiveKind::line:
        d.kind = LaidDecor::Kind::line;
        break;
      case ScenePrimitiveKind::dashed_line:
        d.kind = LaidDecor::Kind::dashed_line;
        break;
      case ScenePrimitiveKind::triangle:
        d.kind = LaidDecor::Kind::triangle;
        break;
      case ScenePrimitiveKind::arc:
        d.kind = LaidDecor::Kind::arc;
        break;
      case ScenePrimitiveKind::icon:
        d.kind = LaidDecor::Kind::icon;
        break;
    }
    out.decor.push_back(d);
  }

  // Convert text labels into non-selectable runs drawn cleanly above primitives.
  out.runs.reserve(scene.labels.size() + 1U);
  for (const auto& lbl : scene.labels) {
    out.runs.push_back(LaidRun{
        .box = lbl.box.translated(dx, dy),
        .baseline = lbl.baseline + dy,
        .pt = lbl.pt,
        .font = lbl.font,
        .role = RunRole::marker,
        .color = lbl.color,
        .text = lbl.text,
        .selectable = false,
        .scroll_group = sg,
    });
  }

  // Selectable anchor covering diagram interior so Ctrl+A / drag-select / Ctrl+C copies Mermaid source.
  if (!out.plain.empty()) {
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, 0.0F, std::max(16.0F, eff_w), body_h},
        .baseline = body_h * 0.5F,
        .pt = style.code_font_size,
        .font = FontStyle::mono,
        .role = RunRole::diagram_anchor,
        .color = style.text,
        .text = block.code,
        .plain_begin = 0U,
        .plain_end = static_cast<std::uint32_t>(out.plain.size()),
        .selectable = true,
        .scroll_group = 0U,
    });
  }

  out.width = eff_w;
  out.height = body_h;
  out.scroll_viewport_w = eff_w;
  out.scroll_content_w = overflows ? scene.width : eff_w;
  out.scroll_clip_top = kActionBtnH;
  return out;
}

[[nodiscard]] LaidBlock layout_iui_streaming(const CodeBlock& block,
                                             const MarkdownStyle& style,
                                             float eff_w,
                                             TextMeasurer& measurer) {
  LaidBlock out{};
  out.is_streaming_code = true;
  out.plain = block.code;

  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
  const float shimmer_y = kCodeMetaTop + kCodeMetaH + 1.0F;
  const float body_top_y = shimmer_y + 10.0F;
  const std::vector<std::string> hints = iui::extract_streaming_hints(block.code, 4U);
  const float body_h = hints.empty() ? 38.0F : 34.0F;
  const float total_h = body_top_y + body_h + kCodePadBottom;
  const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;
  const Color panel = style.panel_bg.a > 0.01F ? style.panel_bg : style.code_bg;

  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect,
      .rect = Rect{0.0F, 0.0F, eff_w, total_h},
      .radius = kCodeRadius,
      .fill = panel,
  });
  // Quiet inset shimmer bar cleanly below metadata row (never flush at y=0).
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::math_shimmer,
      .rect = Rect{kCodePadX, shimmer_y, std::max(0.0F, eff_w - kCodePadX * 2.0F), 2.0F},
      .radius = 1.0F,
      .fill = shimmer_col,
  });

  const std::string_view badge = iui::streaming_badge(block.language, block.code);
  out.runs.push_back(LaidRun{
      .box = Rect{kCodePadX, kCodeMetaTop, measurer.advance(badge, type::meta, FontStyle::medium), kCodeMetaH},
      .baseline = kCodeMetaTop + lm.baseline_offset_for_center(kCodeMetaH),
      .pt = type::meta,
      .font = FontStyle::medium,
      .role = RunRole::marker,
      .color = style.muted,
      .text = std::string{badge},
      .selectable = false,
  });

  if (!hints.empty()) {
    float hx = kCodePadX;
    const float max_x = eff_w - kCodePadX;
    for (const std::string& h : hints) {
      const float tw = measurer.advance(h, type::meta, FontStyle::medium);
      const float pw = tw + 16.0F;
      if (hx > kCodePadX && hx + pw > max_x) {
        break;
      }
      const float clipped_pw = std::min(pw, std::max(40.0F, max_x - hx));
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{hx, body_top_y, clipped_pw, 22.0F},
          .radius = kRadiusPill,
          .fill = style.rule_color.with_alpha(0.45F),
      });
      out.runs.push_back(LaidRun{
          .box = Rect{hx + 8.0F, body_top_y, std::max(10.0F, clipped_pw - 16.0F), 22.0F},
          .baseline = body_top_y + lm.baseline_offset_for_center(22.0F),
          .pt = type::meta,
          .font = FontStyle::medium,
          .role = RunRole::text,
          .color = style.muted,
          .text = h,
          .selectable = false,
      });
      hx += clipped_pw + 8.0F;
    }
  } else {
    // Calm 3-bar progressive skeleton.
    const float avail = std::max(60.0F, eff_w - kCodePadX * 2.0F);
    const std::array<float, 3> ratios = {0.68F, 0.92F, 0.52F};
    for (std::size_t idx = 0U; idx < ratios.size(); ++idx) {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{kCodePadX, body_top_y + static_cast<float>(idx) * 12.0F, avail * ratios[idx], 6.0F},
          .radius = 3.0F,
          .fill = style.rule_color.with_alpha(0.42F),
      });
    }
  }

  if (!out.plain.empty()) {
    out.runs.push_back(LaidRun{
        .box = Rect{kCodePadX, body_top_y, std::max(16.0F, eff_w - kCodePadX * 2.0F), body_h},
        .baseline = body_top_y + 14.0F,
        .pt = style.code_font_size,
        .font = FontStyle::mono,
        .role = RunRole::diagram_anchor,
        .color = style.muted,
        .text = block.code,
        .plain_begin = 0U,
        .plain_end = static_cast<std::uint32_t>(out.plain.size()),
        .selectable = true,
    });
  }

  out.width = eff_w;
  out.height = total_h;
  return out;
}

[[nodiscard]] LaidBlock layout_iui_scene(const CodeBlock& block,
                                         const iui::IuiBlock& parsed,
                                         const MarkdownStyle& style,
                                         float eff_w,
                                         TextMeasurer& measurer,
                                         bool allow_toggles) {
  LaidBlock out{};
  const iui::IuiPalette pal = iui_palette_from_style(style);
  const iui::IuiScene scene = iui::layout_iui(parsed, pal, measurer, eff_w);

  // Reserve a dedicated 26px top-right hover lane so Source / Copy never overlap cards, charts, or titles.
  constexpr float kActionBtnH = 22.0F;
  constexpr float kActionClearance = 26.0F;
  const float dy = allow_toggles ? kActionClearance : 0.0F;

  if (allow_toggles) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_iui_source,
        .rect = Rect{std::max(0.0F, eff_w - 114.0F), 0.0F, 54.0F, kActionBtnH},
        .label = "Source",
        .hover_only = true,
    });
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_code,
        .rect = Rect{std::max(0.0F, eff_w - 56.0F), 0.0F, 56.0F, kActionBtnH},
        .payload = block.code,
        .label = "Copy",
        .hover_only = true,
    });
  }

  out.decor.reserve(scene.primitives.size());
  for (const auto& p : scene.primitives) {
    LaidDecor d{
        .rect = p.rect.translated(0.0F, dy),
        .aux = p.aux,
        .radius = p.radius,
        .fill = p.fill,
        .border = p.border,
        .border_w = p.border_w,
        .icon = p.icon,
    };
    switch (p.kind) {
      case ScenePrimitiveKind::rect:
        d.kind = LaidDecor::Kind::rect;
        break;
      case ScenePrimitiveKind::rect_gradient:
        d.kind = LaidDecor::Kind::rect_gradient;
        break;
      case ScenePrimitiveKind::rect_hatched:
        d.kind = LaidDecor::Kind::rect_hatched;
        break;
      case ScenePrimitiveKind::divider:
        d.kind = LaidDecor::Kind::divider;
        break;
      case ScenePrimitiveKind::circle:
        d.kind = LaidDecor::Kind::circle;
        break;
      case ScenePrimitiveKind::ring:
        d.kind = LaidDecor::Kind::ring;
        break;
      case ScenePrimitiveKind::line:
        d.kind = LaidDecor::Kind::line;
        break;
      case ScenePrimitiveKind::dashed_line:
        d.kind = LaidDecor::Kind::dashed_line;
        break;
      case ScenePrimitiveKind::triangle:
        d.kind = LaidDecor::Kind::triangle;
        break;
      case ScenePrimitiveKind::arc:
        d.kind = LaidDecor::Kind::arc;
        break;
      case ScenePrimitiveKind::icon:
        d.kind = LaidDecor::Kind::icon;
        break;
    }
    out.decor.push_back(d);
  }

  out.plain = scene.plain;
  bool any_selectable_run = false;
  out.runs.reserve(scene.labels.size() + 1U);
  for (const auto& lbl : scene.labels) {
    if (lbl.selectable && lbl.plain_end > lbl.plain_begin) {
      any_selectable_run = true;
    }
    out.runs.push_back(LaidRun{
        .box = lbl.box.translated(0.0F, dy),
        .baseline = lbl.baseline + dy,
        .pt = lbl.pt,
        .font = lbl.font,
        .role = lbl.selectable ? RunRole::text : RunRole::marker,
        .color = lbl.color,
        .text = lbl.text,
        .plain_begin = lbl.plain_begin,
        .plain_end = lbl.plain_end,
        .selectable = lbl.selectable,
    });
  }

  for (const auto& tz : scene.tooltips) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::hover_tooltip,
        .rect = tz.rect.translated(0.0F, dy),
        .payload = tz.text,
        .hover_fill = tz.hover_fill,
    });
  }

  for (const auto& ab : scene.action_buttons) {
    LaidAction::Kind ak = LaidAction::Kind::iui_send_prompt;
    switch (ab.kind) {
      case iui::ActionKind::send:
        ak = LaidAction::Kind::iui_send_prompt;
        break;
      case iui::ActionKind::prefill:
        ak = LaidAction::Kind::iui_prefill_prompt;
        break;
      case iui::ActionKind::open_file:
        ak = LaidAction::Kind::iui_open_file;
        break;
      case iui::ActionKind::copy:
        ak = LaidAction::Kind::iui_copy_text;
        break;
      case iui::ActionKind::open_url:
        ak = LaidAction::Kind::open_url;
        break;
    }
    out.actions.push_back(LaidAction{
        .kind = ak,
        .rect = ab.rect.translated(0.0F, dy),
        .payload = ab.value,
        .label = ab.label,
        .primary = ab.primary,
    });
  }

  if (!out.plain.empty() && !any_selectable_run) {
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, dy, std::max(16.0F, scene.width), std::max(16.0F, scene.height)},
        .baseline = dy + scene.height * 0.5F,
        .pt = style.base_font_size,
        .font = FontStyle::regular,
        .role = RunRole::diagram_anchor,
        .color = style.text,
        .text = out.plain,
        .plain_begin = 0U,
        .plain_end = static_cast<std::uint32_t>(out.plain.size()),
        .selectable = true,
    });
  }

  out.width = eff_w;
  out.height = dy + scene.height;
  return out;
}

[[nodiscard]] LaidBlock layout_iui_tabs(const CodeBlock& block,
                                        const iui::TabsBlock& tabs,
                                        const MarkdownStyle& style,
                                        float eff_w,
                                        TextMeasurer& measurer,
                                        const BlockLayoutCtx& bctx) {
  LaidBlock out{};
  if (tabs.tabs.empty()) {
    return out;
  }

  constexpr float kActionBtnH = 22.0F;
  float cur_y = bctx.allow_toggles ? 26.0F : 0.0F;

  if (bctx.allow_toggles) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_iui_source,
        .rect = Rect{std::max(0.0F, eff_w - 114.0F), 0.0F, 54.0F, kActionBtnH},
        .label = "Source",
        .hover_only = true,
    });
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_code,
        .rect = Rect{std::max(0.0F, eff_w - 56.0F), 0.0F, 56.0F, kActionBtnH},
        .payload = block.code,
        .label = "Copy",
        .hover_only = true,
    });
  }

  if (!tabs.title.empty()) {
    const FontMetrics tfm = measurer.metrics(type::ui, FontStyle::semibold);
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, cur_y, measurer.advance(tabs.title, type::ui, FontStyle::semibold), 20.0F},
        .baseline = cur_y + tfm.baseline_offset_for_center(20.0F),
        .pt = type::ui,
        .font = FontStyle::semibold,
        .role = RunRole::marker,
        .color = style.text,
        .text = tabs.title,
        .selectable = false,
    });
    cur_y += 24.0F;
  }

  const std::uint16_t active_idx =
      static_cast<std::uint16_t>(std::min<std::size_t>(bctx.ui.active_tab, tabs.tabs.size() - 1U));
  out.active_tab = active_idx;

  // Editorial underline tab bar over crisp 1px baseline hairline.
  constexpr float kTabBarH = 30.0F;
  constexpr float kTabPadX = 10.0F;
  constexpr float kTabGap = 4.0F;
  const float bar_y = cur_y;
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::divider,
      .rect = Rect{0.0F, bar_y + kTabBarH - 1.0F, eff_w, 1.0F},
      .fill = style.rule_color.with_alpha(0.75F),
  });

  const FontMetrics fm_act = measurer.metrics(type::ui, FontStyle::semibold);
  const FontMetrics fm_idle = measurer.metrics(type::ui, FontStyle::medium);
  const FontMetrics fm_badge = measurer.metrics(type::meta, FontStyle::medium);
  float tx = 0.0F;

  for (std::size_t ti = 0U; ti < tabs.tabs.size(); ++ti) {
    const auto& tab = tabs.tabs[ti];
    const bool is_active = (ti == active_idx);
    const FontStyle fs = is_active ? FontStyle::semibold : FontStyle::medium;
    const float lw = measurer.advance(tab.label, type::ui, fs);
    const float bw = tab.badge.empty() ? 0.0F : (measurer.advance(tab.badge, type::meta, FontStyle::medium) + 12.0F);
    const float tab_w = kTabPadX * 2.0F + lw + (bw > 0.0F ? (6.0F + bw) : 0.0F);
    if (tx + tab_w > eff_w + 1.0F && ti > 0U) {
      break;
    }
    const Rect tab_rect{tx, bar_y, tab_w, kTabBarH - 1.0F};
    out.runs.push_back(LaidRun{
        .box = Rect{tx + kTabPadX, bar_y, lw, kTabBarH - 2.0F},
        .baseline = bar_y + (is_active ? fm_act : fm_idle).baseline_offset_for_center(kTabBarH - 2.0F),
        .pt = type::ui,
        .font = fs,
        .role = RunRole::marker,
        .color = is_active ? style.text : style.muted,
        .text = tab.label,
        .selectable = false,
    });
    if (!tab.badge.empty()) {
      const float bx = tx + kTabPadX + lw + 6.0F;
      const float by = bar_y + (kTabBarH - 18.0F) * 0.5F;
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{bx, by, bw, 17.0F},
          .radius = kRadiusPill,
          .fill = style.hover_bg.a > 0.01F ? style.hover_bg : style.rule_color.with_alpha(0.45F),
      });
      out.runs.push_back(LaidRun{
          .box = Rect{bx + 6.0F, by, bw - 12.0F, 17.0F},
          .baseline = by + fm_badge.baseline_offset_for_center(17.0F),
          .pt = type::meta,
          .font = FontStyle::medium,
          .role = RunRole::marker,
          .color = style.muted,
          .text = tab.badge,
          .selectable = false,
      });
    }
    if (is_active) {
      out.active_tab_rect = tab_rect;
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{tx + 2.0F, bar_y + kTabBarH - 2.5F, std::max(8.0F, tab_w - 4.0F), 2.5F},
          .radius = 1.25F,
          .fill = style.accent,
      });
    }
    if (bctx.allow_toggles) {
      out.actions.push_back(LaidAction{
          .kind = LaidAction::Kind::select_tab,
          .rect = tab_rect,
          .label = tab.label,
          .aux_index = static_cast<std::uint32_t>(ti),
          .hover_fill = style.hover_bg.a > 0.01F ? style.hover_bg.with_alpha(0.45F) : style.rule_color.with_alpha(0.25F),
      });
    }
    tx += tab_w + kTabGap;
  }

  const float body_y = bar_y + kTabBarH + 12.0F;
  const Document tab_doc = parse(tabs.tabs[active_idx].content, ParseOptions{.streaming = false});
  const LaidBlock body =
      layout_block_sequence(tab_doc.blocks, style, eff_w, measurer, bctx.list_depth, bctx.footnote_previews);
  merge_child_block(out, body, 0.0F, body_y);

  out.width = eff_w;
  out.height = body_y + std::max(20.0F, body.height);
  return out;
}

[[nodiscard]] LaidBlock layout_code_block(const CodeBlock& block,
                                          const MarkdownStyle& style,
                                          float eff_w,
                                          TextMeasurer& measurer,
                                          const BlockLayoutCtx& bctx) {
  bool valid_mermaid_source_view = false;
  if (is_mermaid_language(block.language)) {
    if (!block.closed) {
      return layout_mermaid_streaming(block, style, eff_w, measurer);
    }
    const mermaid::MermaidDiagram diag = mermaid::parse_mermaid(block.code);
    if (diag.valid()) {
      if (!bctx.mermaid_show_source) {
        return layout_mermaid_diagram(block, diag, style, eff_w, measurer, bctx.allow_hscroll, bctx.allow_toggles);
      }
      valid_mermaid_source_view = true;
    }
  }

  bool valid_iui_source_view = false;
  if (style.intelligent_ui && iui::is_iui_fence_language(block.language)) {
    if (!block.closed) {
      if (iui::should_stream_as_iui(block.language, block.code)) {
        return layout_iui_streaming(block, style, eff_w, measurer);
      }
    } else {
      const iui::IuiBlock parsed = iui::parse_iui(block.language, block.code);
      if (parsed.valid()) {
        if (!bctx.ui.expanded) {
          if (parsed.kind == iui::IuiKind::tabs) {
            if (const auto* tb = std::get_if<iui::TabsBlock>(&parsed.data)) {
              return layout_iui_tabs(block, *tb, style, eff_w, measurer, bctx);
            }
          }
          return layout_iui_scene(block, parsed, style, eff_w, measurer, bctx.allow_toggles);
        }
        valid_iui_source_view = true;
      }
    }
  }

  LaidBlock out{};
  out.is_streaming_code = !block.closed;

  const FontMetrics cm = measurer.metrics(style.code_font_size, FontStyle::mono);
  const float line_h = std::max(cm.line_height, style.code_font_size * 1.54F);

  const std::size_t src_line_count = std::max<std::size_t>(1U, block.lines.size());
  float gutter_w = 0.0F;
  if (style.code_line_numbers) {
    const std::string widest = std::to_string(src_line_count);
    gutter_w = std::max(24.0F, measurer.advance(widest, type::meta, FontStyle::mono) + 14.0F);
  }

  const float inner_w = std::max(kMinLayoutWidth, eff_w - kCodePadX * 2.0F - gutter_w);
  const std::vector<VisualCodeLine> vlines = wrap_code_block(measurer, block, style, inner_w);

  const bool should_collapse =
      style.collapse_long_code && bctx.allow_toggles && !bctx.code_expanded && block.closed &&
      vlines.size() > kCodeCollapseThreshold;
  const std::size_t visible_count = should_collapse ? kCodeCollapseThreshold : vlines.size();
  const float footer_h = should_collapse ? 32.0F : 0.0F;
  const float code_top_y = kCodeMetaTop + kCodeMetaH + 4.0F;
  const float total_h = code_top_y + static_cast<float>(visible_count) * line_h + kCodePadBottom + footer_h;
  const bool dark_surface = style.canvas_bg.r < 0.5F;

  // Single unified borderless tonal surface — zero borders, zero header divider, zero gutter wall.
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect,
      .rect = Rect{0.0F, 0.0F, eff_w, total_h},
      .radius = kCodeRadius,
      .fill = style.code_bg,
  });

  // Quiet integrated language label (`runs[0]` anchors streaming pulse dot)
  const std::string lang_label = block.language.empty()
                                     ? std::string{"code"}
                                     : ((block.language == "mermaid" || block.language == "Mermaid")
                                            ? std::string{"mermaid · diagram"}
                                            : block.language);
  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
  const float lang_w = measurer.advance(lang_label, type::meta, FontStyle::medium);
  out.runs.push_back(LaidRun{
      .box = Rect{kCodePadX, kCodeMetaTop, lang_w, kCodeMetaH},
      .baseline = kCodeMetaTop + lm.baseline_offset_for_center(kCodeMetaH),
      .pt = type::meta,
      .font = FontStyle::medium,
      .role = RunRole::marker,
      .color = style.on_accent ? style.muted : style.muted.with_alpha(0.75F),
      .text = lang_label,
      .selectable = false,
  });

  // Borderless ghost Copy button in top-right metadata row (+ Diagram / View / Collapse when applicable)
  const float hdr_btn_y = kCodeMetaTop + (kCodeMetaH - 22.0F) * 0.5F;
  float right_limit = eff_w - 74.0F;
  out.actions.push_back(LaidAction{
      .kind = LaidAction::Kind::copy_code,
      .rect = Rect{eff_w - 66.0F, hdr_btn_y, 56.0F, 22.0F},
      .payload = block.code,
      .label = "Copy",
  });
  if (bctx.allow_toggles && valid_mermaid_source_view) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_mermaid_source,
        .rect = Rect{std::max(8.0F, eff_w - 132.0F), hdr_btn_y, 62.0F, 22.0F},
        .label = "Diagram",
    });
    right_limit = std::max(8.0F, eff_w - 140.0F);
  } else if (bctx.allow_toggles && valid_iui_source_view) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_iui_source,
        .rect = Rect{std::max(8.0F, eff_w - 122.0F), hdr_btn_y, 52.0F, 22.0F},
        .label = "View",
    });
    right_limit = std::max(8.0F, eff_w - 130.0F);
  } else if (style.collapse_long_code && bctx.allow_toggles && bctx.code_expanded && block.closed &&
             vlines.size() > kCodeCollapseThreshold) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_code_collapse,
        .rect = Rect{eff_w - 132.0F, hdr_btn_y, 62.0F, 22.0F},
        .label = "Collapse",
    });
    right_limit = std::max(8.0F, eff_w - 140.0F);
  }

  // Optional clickable file-path + line-range metadata pill and typographic diff +/- stats.
  float meta_x = kCodePadX + lang_w + 10.0F;
  const FontMetrics meta_mono = measurer.metrics(type::meta, FontStyle::mono);

  if (!block.title.empty() && meta_x + 48.0F < right_limit) {
    const auto [path_sv, range_sv] = split_path_and_line_range(block.title);
    const float path_w = measurer.advance(path_sv, type::meta, FontStyle::mono);
    const float range_w = range_sv.empty() ? 0.0F : measurer.advance(range_sv, type::meta, FontStyle::mono);
    const float pill_w = 15.0F + path_w + range_w;
    if (meta_x + pill_w <= right_limit) {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::icon,
          .rect = Rect{meta_x, kCodeMetaTop + (kCodeMetaH - 11.5F) * 0.5F, 11.5F, 11.5F},
          .fill = style.muted,
          .icon = IconKind::file_code,
      });
      out.runs.push_back(LaidRun{
          .box = Rect{meta_x + 15.0F, kCodeMetaTop, path_w, kCodeMetaH},
          .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
          .pt = type::meta,
          .font = FontStyle::mono,
          .role = RunRole::marker,
          .color = style.on_accent ? style.text : lerp_color(style.text, style.muted, 0.25F),
          .text = std::string{path_sv},
          .selectable = false,
      });
      if (!range_sv.empty()) {
        out.runs.push_back(LaidRun{
            .box = Rect{meta_x + 15.0F + path_w, kCodeMetaTop, range_w, kCodeMetaH},
            .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
            .pt = type::meta,
            .font = FontStyle::mono,
            .role = RunRole::marker,
            .color = style.muted.with_alpha(0.75F),
            .text = std::string{range_sv},
            .selectable = false,
        });
      }
      if (is_workspace_relative_file_link(path_sv)) {
        out.actions.push_back(LaidAction{
            .kind = LaidAction::Kind::iui_open_file,
            .rect = Rect{meta_x - 3.0F, hdr_btn_y, pill_w + 6.0F, 22.0F},
            .payload = std::string{path_sv},
            .label = std::string{block.title},
            .hover_fill = style.hover_bg.a > 0.01F ? style.hover_bg : style.rule_color.with_alpha(0.35F),
        });
      }
      meta_x += pill_w + 10.0F;
    }
  }

  // Typographic diff +N / -M counts (zero extra box rects so code surface stays frameless).
  if (is_diff_language(block.language)) {
    std::size_t added = 0U;
    std::size_t removed = 0U;
    for (const CodeLine& src_line : block.lines) {
      if (!src_line.tokens.empty()) {
        const std::string_view t0 = src_line.tokens.front().slice(block.code);
        if (!t0.empty()) {
          if (t0.front() == '+' && !t0.starts_with("+++")) {
            ++added;
          } else if (t0.front() == '-' && !t0.starts_with("---")) {
            ++removed;
          }
        }
      }
    }
    const Color add_col = style.green.a > 0.01F ? style.green : (dark_surface ? hex(0x34D399) : hex(0x0D9468));
    const Color del_col = style.red.a > 0.01F ? style.red : (dark_surface ? hex(0xF87171) : hex(0xDC2626));
    if (added > 0U) {
      const std::string s = std::format("+{}", added);
      const float sw = measurer.advance(s, type::meta, FontStyle::mono);
      if (meta_x + sw <= right_limit) {
        out.runs.push_back(LaidRun{
            .box = Rect{meta_x, kCodeMetaTop, sw, kCodeMetaH},
            .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
            .pt = type::meta,
            .font = FontStyle::mono,
            .role = RunRole::marker,
            .color = add_col,
            .text = s,
            .selectable = false,
        });
        meta_x += sw + 6.0F;
      }
    }
    if (removed > 0U) {
      const std::string s = std::format("-{}", removed);
      const float sw = measurer.advance(s, type::meta, FontStyle::mono);
      if (meta_x + sw <= right_limit) {
        out.runs.push_back(LaidRun{
            .box = Rect{meta_x, kCodeMetaTop, sw, kCodeMetaH},
            .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
            .pt = type::meta,
            .font = FontStyle::mono,
            .role = RunRole::marker,
            .color = del_col,
            .text = s,
            .selectable = false,
        });
      }
    }
  }

  const float code_origin_x = kCodePadX + gutter_w;
  const Color diff_add_bg = dark_surface ? hex(0x10B981, 0.14F) : hex(0x10B981, 0.10F);
  const Color diff_del_bg = dark_surface ? hex(0xEF4444, 0.15F) : hex(0xEF4444, 0.10F);
  const FontMetrics num_m = measurer.metrics(type::meta, FontStyle::mono);

  float line_y = code_top_y;
  for (std::size_t vi = 0U; vi < visible_count; ++vi) {
    const VisualCodeLine& vline = vlines[vi];
    if (vi > 0U && vline.source_line_1based > 0U) {
      out.plain.push_back('\n');
    }
    if (vline.diff_sign == '+') {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{0.0F, line_y, eff_w, line_h},
          .fill = diff_add_bg,
      });
    } else if (vline.diff_sign == '-') {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{0.0F, line_y, eff_w, line_h},
          .fill = diff_del_bg,
      });
    }

    if (style.code_line_numbers && vline.source_line_1based > 0U) {
      const std::string num_str = std::to_string(vline.source_line_1based);
      const float nw = measurer.advance(num_str, type::meta, FontStyle::mono);
      out.runs.push_back(LaidRun{
          .box = Rect{code_origin_x - 14.0F - nw, line_y, nw, line_h},
          .baseline = line_y + num_m.baseline_offset_for_center(line_h),
          .pt = type::meta,
          .font = FontStyle::mono,
          .role = RunRole::code_line_num,
          .color = style.muted.with_alpha(0.52F),
          .text = num_str,
          .selectable = false,
      });
    }

    const float baseline_y = line_y + cm.baseline_offset_for_center(line_h);
    float tx = code_origin_x;
    for (const VisualCodeToken& tok : vline.tokens) {
      const auto p_begin = static_cast<std::uint32_t>(out.plain.size());
      out.plain.append(tok.text);
      const auto p_end = static_cast<std::uint32_t>(out.plain.size());
      out.runs.push_back(LaidRun{
          .box = Rect{tx, line_y, tok.width, line_h},
          .baseline = baseline_y,
          .pt = style.code_font_size,
          .font = FontStyle::mono,
          .role = RunRole::code_token,
          .color = token_color(style.syntax, tok.kind),
          .text = tok.text,
          .plain_begin = p_begin,
          .plain_end = p_end,
          .selectable = true,
      });
      tx += tok.width;
    }
    line_y += line_h;
  }

  if (should_collapse) {
    const std::size_t hidden = vlines.size() - visible_count;
    const Rect fade_rect{0.0F, line_y - line_h * 1.4F, eff_w, line_h * 1.4F};
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::code_fade,
        .rect = fade_rect,
        .fill = style.code_bg,
    });
    const Rect btn_rect{0.0F, total_h - footer_h, eff_w, footer_h};
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_code_collapse,
        .rect = btn_rect,
        .label = std::format("Show {} more lines", hidden),
    });
  }

  out.width = eff_w;
  out.height = total_h;
  return out;
}

enum class SmartCellKind : std::uint8_t {
  none = 0,
  status_good,
  status_info,
  status_warn,
  status_bad,
  delta_pos,
  delta_neg,
  pct_bar,
};

struct SmartCellMatch {
  SmartCellKind kind{SmartCellKind::none};
  float pct_fraction{0.0F};
};

[[nodiscard]] bool is_plain_single_cell(const TableCell& cell) noexcept {
  return !cell.empty() && std::ranges::all_of(cell, [](const InlineSpan& sp) {
           return sp.kind == InlineKind::text || sp.kind == InlineKind::bold;
         });
}

[[nodiscard]] std::optional<float> parse_unsigned_pct(std::string_view raw) noexcept {
  const std::string_view sv = trim_cell_sv(raw);
  if (sv.size() < 2U || sv.back() != '%' || sv.front() == '+' || sv.front() == '-') {
    return std::nullopt;
  }
  const std::string_view num = sv.substr(0U, sv.size() - 1U);
  double val = 0.0;
  const auto [ptr, ec] = std::from_chars(num.data(), num.data() + num.size(), val);
  if (ec != std::errc{} || ptr != num.data() + num.size() || !std::isfinite(val) || val < 0.0 || val > 100.0) {
    return std::nullopt;
  }
  return static_cast<float>(val / 100.0);
}

[[nodiscard]] SmartCellMatch classify_smart_table_cell(std::string_view raw, bool allow_pct_bar) {
  const std::string_view sv = trim_cell_sv(raw);
  if (sv.empty() || sv.size() > 32U) {
    return {};
  }

  // Exact EN/ZH semantic status words.
  const std::string low = to_lower_ascii_str(sv);
  constexpr std::array<std::string_view, 14> kGood = {"ready", "pass",   "passed", "done",   "verified",
                                                      "active", "ok",    "green",  "merged", "online",
                                                      "就绪",   "通过",   "已完成", "已验证"};
  constexpr std::array<std::string_view, 7> kInfo = {"running", "in progress", "building", "streaming",
                                                     "beta",    "进行中",      "运行中"};
  constexpr std::array<std::string_view, 10> kWarn = {"pending", "waiting", "warn",   "warning", "review",
                                                      "draft",   "partial", "待确认", "等待中",  "警告"};
  constexpr std::array<std::string_view, 10> kBad = {"fail",   "failed",  "error", "blocked", "denied",
                                                     "critical", "offline", "失败",  "错误",    "已阻止"};
  if (std::ranges::contains(kGood, std::string_view{low})) {
    return {.kind = SmartCellKind::status_good};
  }
  if (std::ranges::contains(kInfo, std::string_view{low})) {
    return {.kind = SmartCellKind::status_info};
  }
  if (std::ranges::contains(kWarn, std::string_view{low})) {
    return {.kind = SmartCellKind::status_warn};
  }
  if (std::ranges::contains(kBad, std::string_view{low})) {
    return {.kind = SmartCellKind::status_bad};
  }

  // Signed delta pills: `+12.4%`, `-40%`, `+3.2x`, `↑ 18%`, `↓ 5%`, `+14ms`.
  const bool arrow_up = sv.starts_with("↑") || sv.starts_with("▲");
  const bool arrow_down = sv.starts_with("↓") || sv.starts_with("▼");
  const bool plus_lead = sv.front() == '+';
  const bool minus_lead = sv.front() == '-';
  if (arrow_up || arrow_down || plus_lead || minus_lead) {
    std::string_view rest = sv;
    if (arrow_up || arrow_down) {
      rest.remove_prefix(3U);  // 3-byte UTF-8 arrow
    } else {
      rest.remove_prefix(1U);
    }
    rest = trim_cell_sv(rest);
    if (!rest.empty() && ((rest.front() >= '0' && rest.front() <= '9') || rest.front() == '$')) {
      const bool has_unit_or_pct = rest.ends_with('%') || rest.ends_with('x') || rest.ends_with('X') ||
                                   rest.ends_with("ms") || rest.ends_with('s') || rest.ends_with("MB") ||
                                   rest.ends_with("KB") || rest.ends_with("GB");
      // Require explicit `%`/unit or arrow on leading `-` so plain negative numbers don't turn into pills.
      if (arrow_up || plus_lead || (minus_lead && has_unit_or_pct) || arrow_down) {
        if (parse_sortable_number(rest).has_value()) {
          return {.kind = (arrow_up || plus_lead) ? SmartCellKind::delta_pos : SmartCellKind::delta_neg};
        }
      }
    }
  }

  if (allow_pct_bar) {
    if (const auto frac = parse_unsigned_pct(sv); frac.has_value()) {
      return {.kind = SmartCellKind::pct_bar, .pct_fraction = *frac};
    }
  }
  return {};
}

[[nodiscard]] LaidBlock layout_table(const Table& table,
                                     const MarkdownStyle& style,
                                     float eff_w,
                                     TextMeasurer& measurer,
                                     const BlockLayoutCtx& bctx) {
  LaidBlock out{};
  if (table.headers.empty()) {
    return out;
  }
  const bool allow_hscroll = bctx.allow_hscroll;
  const std::size_t cols = table.headers.size();
  const float cell_pt = std::max(type::meta, style.base_font_size * 0.94F);
  const float hdr_pt = std::max(type::meta, style.base_font_size * 0.89F);
  const float cell_line_h = measurer.metrics(cell_pt, FontStyle::regular).line_height;
  const float hdr_line_h = measurer.metrics(hdr_pt, FontStyle::semibold).line_height;
  constexpr float kTableActionH = 18.0F;
  const bool can_sort = style.upgraded_tables && bctx.allow_toggles && table.rows.size() >= 3U;
  const bool can_filter = style.upgraded_tables && bctx.allow_toggles && table.rows.size() >= 6U;
  const bool filter_open = can_filter && bctx.ui.filter_open;
  constexpr float kFilterBarH = 26.0F;
  constexpr float kFilterBandH = 32.0F;
  const float header_pad_top = (style.upgraded_tables ? 19.0F : kTableCellPadY) + (filter_open ? kFilterBandH : 0.0F);
  constexpr float kHeaderPadBot = 7.0F;
  MarkdownStyle hdr_style = style;
  if (!style.on_accent) {
    hdr_style.text = lerp_color(style.text, style.muted, 0.26F);
  }

  // Apply interactive filter & sort over row indices without mutating the AST.
  std::vector<std::size_t> visible_rows;
  visible_rows.reserve(table.rows.size());
  for (std::size_t r = 0U; r < table.rows.size(); ++r) {
    if (filter_open && !bctx.ui.filter_query.empty()) {
      bool matched = false;
      for (const TableCell& cell : table.rows[r]) {
        if (icontains_ascii(plain_text(cell), bctx.ui.filter_query)) {
          matched = true;
          break;
        }
      }
      if (!matched) {
        continue;
      }
    }
    visible_rows.push_back(r);
  }
  if (can_sort && bctx.ui.sort_col >= 0 && static_cast<std::size_t>(bctx.ui.sort_col) < cols &&
      bctx.ui.sort_dir != 0) {
    const std::size_t scol = static_cast<std::size_t>(bctx.ui.sort_col);
    const bool desc = (bctx.ui.sort_dir < 0);
    std::ranges::stable_sort(visible_rows, [&](std::size_t ra, std::size_t rb) {
      const std::string sa = scol < table.rows[ra].size() ? plain_text(table.rows[ra][scol]) : std::string{};
      const std::string sb = scol < table.rows[rb].size() ? plain_text(table.rows[rb][scol]) : std::string{};
      const int cmp = compare_table_cell_text(sa, sb);
      return desc ? (cmp > 0) : (cmp < 0);
    });
  }

  // Pre-scan columns for smart inline percentage micro-bars (need >= 2 unsigned % cells and zero signed deltas).
  const bool smart_cells = style.upgraded_tables && style.smart_table_cells && !style.on_accent;
  std::vector<bool> pct_bar_cols(cols, false);
  if (smart_cells) {
    for (std::size_t c = 0U; c < cols; ++c) {
      std::size_t pct_cnt = 0U;
      bool has_delta = false;
      for (const TableRow& row : table.rows) {
        if (c < row.size() && is_plain_single_cell(row[c])) {
          const std::string txt = plain_text(row[c]);
          if (parse_unsigned_pct(txt).has_value()) {
            ++pct_cnt;
          } else {
            const auto sc = classify_smart_table_cell(txt, false).kind;
            if (sc == SmartCellKind::delta_pos || sc == SmartCellKind::delta_neg) {
              has_delta = true;
            }
          }
        }
      }
      pct_bar_cols[c] = (pct_cnt >= 2U && !has_delta);
    }
  }

  auto pad_left = [](std::size_t c) noexcept -> float { return c == 0U ? 0.0F : kTableColPad; };
  auto pad_right = [cols](std::size_t c) noexcept -> float { return (c + 1U == cols) ? 0.0F : kTableColPad; };

  std::vector<float> min_ws(cols, kTableMinColW);
  std::vector<float> max_ws(cols, kTableMinColW);
  std::vector<bool> numeric_cols(cols, false);

  for (std::size_t c = 0; c < cols; ++c) {
    const float hpad = pad_left(c) + pad_right(c);
    numeric_cols[c] = style.upgraded_tables && is_numeric_column(table, c);
    const float sort_extra = (can_sort && bctx.ui.sort_col == static_cast<std::int16_t>(c) && bctx.ui.sort_dir != 0)
                                 ? 14.0F
                                 : 0.0F;
    const float h_max =
        measure_inlines_unwrapped(measurer, table.headers[c], hdr_style, hdr_pt, FontStyle::semibold) + sort_extra;
    const float h_min = measure_inlines_min_word(measurer, table.headers[c], hdr_style, hdr_pt, FontStyle::semibold);
    // Small +3px slack absorbs minor HarfBuzz whole-string vs word-atom kerning differences so fitting cells never wrap spuriously.
    max_ws[c] = std::max(max_ws[c], h_max + hpad + 3.0F);
    // Keep concise headers (including CJK titles) on a single crisp line when possible.
    const float header_floor = std::min(h_max + hpad + 3.0F, 120.0F);
    min_ws[c] = std::max({min_ws[c], header_floor, std::min(h_min + hpad + 3.0F, 160.0F)});

    std::vector<float> body_unwrapped;
    body_unwrapped.reserve(table.rows.size());
    bool col_has_cjk = contains_cjk_text(plain_text(table.headers[c]));

    for (const TableRow& row : table.rows) {
      if (c < row.size()) {
        float extra_smart = 0.0F;
        const std::string ptxt = plain_text(row[c]);
        if (!col_has_cjk && contains_cjk_text(ptxt)) {
          col_has_cjk = true;
        }
        if (smart_cells && is_plain_single_cell(row[c])) {
          const auto m = classify_smart_table_cell(ptxt, pct_bar_cols[c]);
          if (m.kind == SmartCellKind::pct_bar) {
            extra_smart = 46.0F;
          } else if (m.kind == SmartCellKind::status_good || m.kind == SmartCellKind::status_info ||
                     m.kind == SmartCellKind::status_warn || m.kind == SmartCellKind::status_bad) {
            extra_smart = 22.0F;
          } else if (m.kind == SmartCellKind::delta_pos || m.kind == SmartCellKind::delta_neg) {
            extra_smart = 14.0F;
          }
        }
        const float r_max = measure_inlines_unwrapped(measurer, row[c], style, cell_pt, FontStyle::regular) + extra_smart;
        const float r_min = measure_inlines_min_word(measurer, row[c], style, cell_pt, FontStyle::regular);
        if (r_max > 0.5F) {
          body_unwrapped.push_back(r_max + hpad + 3.0F);
        }
        max_ws[c] = std::max(max_ws[c], r_max + hpad + 3.0F);
        min_ws[c] = std::max(min_ws[c], std::min(r_min + hpad + 3.0F, 160.0F));
      }
    }

    // Fix CJK table column starvation (#7 P0 #1): because CJK characters tokenize as 1-char atoms,
    // lift short-cell CJK column floors toward their median unwrapped width (capped at 140px).
    if (col_has_cjk && !body_unwrapped.empty()) {
      const std::size_t mid = body_unwrapped.size() / 2U;
      std::ranges::nth_element(body_unwrapped, body_unwrapped.begin() + static_cast<std::ptrdiff_t>(mid));
      const float med_w = body_unwrapped[mid];
      if (med_w <= 156.0F) {
        min_ws[c] = std::max(min_ws[c], std::min(med_w, 140.0F));
      }
    }
  }

  std::vector<float> col_ws =
      compute_auto_table_widths(min_ws, max_ws, eff_w, style.upgraded_tables && allow_hscroll);
  float total_table_w = 0.0F;
  for (const float w : col_ws) {
    total_table_w += w;
  }
  // Align standard Markdown tables cleanly across the full reading column (flush left & flush right, zero dead gap).
  if (style.upgraded_tables && !style.on_accent && total_table_w > 0.5F && total_table_w < eff_w - 0.5F) {
    const float extra = eff_w - total_table_w;
    std::vector<float> weights(cols, 1.0F);
    float sum_w = 0.0F;
    for (std::size_t c = 0; c < cols; ++c) {
      weights[c] = numeric_cols[c] ? std::max(28.0F, col_ws[c] * 0.40F) : std::max(col_ws[c], 90.0F);
      sum_w += weights[c];
    }
    if (sum_w > 0.5F) {
      float acc = 0.0F;
      for (std::size_t c = 0; c + 1U < cols; ++c) {
        col_ws[c] = std::round(col_ws[c] + extra * (weights[c] / sum_w));
        acc += col_ws[c];
      }
      col_ws[cols - 1U] = std::max(kTableMinColW, eff_w - acc);
      total_table_w = acc + col_ws[cols - 1U];
    }
  }
  const float viewport_w = allow_hscroll ? std::min(total_table_w, eff_w) : total_table_w;
  const std::uint8_t sg = (allow_hscroll && total_table_w > viewport_w + 0.5F) ? 1U : 0U;

  const iui::IuiPalette pal = iui_palette_from_style(style);

  // Build rows in a single pass: lay out each cell into a temporary block, find max height, then emit shifted.
  struct RowScratch {
    std::vector<LaidBlock> cells;
    float height{0.0F};
  };

  auto build_row = [&](const std::vector<TableCell>& cells,
                       const MarkdownStyle& row_style,
                       float row_pt,
                       float row_line_h,
                       FontStyle fstyle,
                       float pad_top,
                       float pad_bot,
                       bool is_header) -> RowScratch {
    RowScratch rs{};
    rs.cells.reserve(cols);
    float max_h = row_line_h + pad_top + pad_bot;
    for (std::size_t c = 0; c < cols; ++c) {
      LaidBlock cell_blk{};
      ColumnAlign al = c < table.alignments.size() ? table.alignments[c] : ColumnAlign::left;
      if (numeric_cols[c] && al == ColumnAlign::left) {
        al = ColumnAlign::right;
      }
      const float cell_w = std::max(16.0F, col_ws[c] - pad_left(c) - pad_right(c));
      if (c < cells.size()) {
        bool emitted_smart = false;
        if (!is_header && smart_cells && is_plain_single_cell(cells[c])) {
          const std::string ptxt = plain_text(cells[c]);
          const SmartCellMatch sm = classify_smart_table_cell(ptxt, pct_bar_cols[c]);
          if (sm.kind == SmartCellKind::status_good || sm.kind == SmartCellKind::status_info ||
              sm.kind == SmartCellKind::status_warn || sm.kind == SmartCellKind::status_bad ||
              sm.kind == SmartCellKind::delta_pos || sm.kind == SmartCellKind::delta_neg) {
            const bool is_status = (sm.kind != SmartCellKind::delta_pos && sm.kind != SmartCellKind::delta_neg);
            Color fg = pal.green;
            Color bg = pal.green_soft;
            if (sm.kind == SmartCellKind::status_info) {
              fg = pal.blue;
              bg = pal.blue_soft;
            } else if (sm.kind == SmartCellKind::status_warn) {
              fg = pal.amber;
              bg = pal.amber_soft;
            } else if (sm.kind == SmartCellKind::status_bad || sm.kind == SmartCellKind::delta_neg) {
              fg = pal.red;
              bg = pal.red_soft;
            }
            const FontMetrics pm = measurer.metrics(type::meta, FontStyle::semibold);
            const float tw = measurer.advance(ptxt, type::meta, FontStyle::semibold);
            const float dot_w = is_status ? 9.0F : 0.0F;
            const float pill_w = 14.0F + dot_w + tw;
            const float pill_h = 19.0F;
            if (pill_w <= cell_w + 1.0F) {
              float px = 0.0F;
              if (al == ColumnAlign::right) {
                px = std::max(0.0F, cell_w - pill_w);
              } else if (al == ColumnAlign::center) {
                px = std::max(0.0F, (cell_w - pill_w) * 0.5F);
              }
              const float py = std::max(0.0F, (row_line_h - pill_h) * 0.5F);
              cell_blk.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{px, py, pill_w, pill_h},
                  .radius = kRadiusPill,
                  .fill = bg,
                  .scroll_group = sg,
              });
              if (is_status) {
                cell_blk.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::circle,
                    .rect = Rect{px + 7.0F, py + (pill_h - 5.0F) * 0.5F, 5.0F, 5.0F},
                    .fill = fg,
                    .scroll_group = sg,
                });
              }
              cell_blk.plain = ptxt;
              cell_blk.runs.push_back(LaidRun{
                  .box = Rect{px + 7.0F + dot_w, py, tw, pill_h},
                  .baseline = py + pm.baseline_offset_for_center(pill_h),
                  .pt = type::meta,
                  .font = FontStyle::semibold,
                  .role = RunRole::text,
                  .color = fg,
                  .text = ptxt,
                  .plain_begin = 0U,
                  .plain_end = static_cast<std::uint32_t>(ptxt.size()),
                  .selectable = true,
                  .scroll_group = sg,
              });
              max_h = std::max(max_h, std::max(row_line_h, pill_h) + pad_top + pad_bot);
              emitted_smart = true;
            }
          } else if (sm.kind == SmartCellKind::pct_bar) {
            const FontMetrics cm_reg = measurer.metrics(row_pt, FontStyle::regular);
            const float tw = measurer.advance(ptxt, row_pt, FontStyle::regular);
            constexpr float kBarW = 38.0F;
            constexpr float kBarGap = 8.0F;
            if (tw + kBarW + kBarGap <= cell_w + 1.0F) {
              const float total_w = kBarW + kBarGap + tw;
              float sx = 0.0F;
              if (al == ColumnAlign::right) {
                sx = std::max(0.0F, cell_w - total_w);
              } else if (al == ColumnAlign::center) {
                sx = std::max(0.0F, (cell_w - total_w) * 0.5F);
              }
              const float by = (row_line_h - 4.0F) * 0.5F;
              cell_blk.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{sx, by, kBarW, 4.0F},
                  .radius = 2.0F,
                  .fill = style.rule_color.with_alpha(0.65F),
                  .scroll_group = sg,
              });
              if (sm.pct_fraction > 0.005F) {
                cell_blk.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::rect,
                    .rect = Rect{sx, by, std::max(3.0F, kBarW * sm.pct_fraction), 4.0F},
                    .radius = 2.0F,
                    .fill = pal.blue,
                    .scroll_group = sg,
                });
              }
              cell_blk.plain = ptxt;
              cell_blk.runs.push_back(LaidRun{
                  .box = Rect{sx + kBarW + kBarGap, 0.0F, tw, row_line_h},
                  .baseline = cm_reg.baseline_offset_for_center(row_line_h),
                  .pt = row_pt,
                  .font = FontStyle::regular,
                  .role = RunRole::text,
                  .color = row_style.text,
                  .text = ptxt,
                  .plain_begin = 0U,
                  .plain_end = static_cast<std::uint32_t>(ptxt.size()),
                  .selectable = true,
                  .scroll_group = sg,
              });
              max_h = std::max(max_h, row_line_h + pad_top + pad_bot);
              emitted_smart = true;
            }
          }
        }
        if (!emitted_smart) {
          const bool active_sort =
              is_header && can_sort && bctx.ui.sort_col == static_cast<std::int16_t>(c) && bctx.ui.sort_dir != 0;
          const float text_w = active_sort ? std::max(16.0F, cell_w - 14.0F) : cell_w;
          const auto m = emit_inlines(
              cell_blk, measurer, cells[c], row_style, 0.0F, 0.0F, text_w, row_pt, fstyle, al, sg, bctx.footnote_previews);
          if (active_sort && !cell_blk.runs.empty()) {
            const LaidRun& last_r = cell_blk.runs.back();
            const float icon_x = (al == ColumnAlign::right)
                                     ? std::max(0.0F, last_r.box.x - 13.0F)
                                     : std::min(cell_w - 10.0F, last_r.box.x + last_r.box.w + 4.0F);
            cell_blk.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::icon,
                .rect = Rect{icon_x, last_r.box.y + (last_r.box.h - 10.0F) * 0.5F, 10.0F, 10.0F},
                .fill = style.accent,
                .icon = bctx.ui.sort_dir > 0 ? IconKind::chevron_up : IconKind::chevron_down,
                .scroll_group = sg,
            });
          }
          max_h = std::max(max_h, m.height + pad_top + pad_bot);
        }
      }
      cell_blk.width = col_ws[c];
      cell_blk.height = max_h;
      rs.cells.push_back(std::move(cell_blk));
    }
    rs.height = max_h;
    return rs;
  };

  const RowScratch header_row =
      build_row(table.headers, hdr_style, hdr_pt, hdr_line_h, FontStyle::semibold, header_pad_top, kHeaderPadBot, true);
  std::vector<RowScratch> body_rows;
  body_rows.reserve(visible_rows.size());
  for (const std::size_t ri : visible_rows) {
    body_rows.push_back(
        build_row(table.rows[ri], style, cell_pt, cell_line_h, FontStyle::regular, kTableCellPadY, kTableCellPadY, false));
  }

  float total_h = header_row.height;
  for (const auto& br : body_rows) {
    total_h += br.height;
  }

  // Push top-right Copy action FIRST so actions.front() stays copy_table_md (and actions.size() == 1 on small tables).
  if (style.upgraded_tables) {
    constexpr float kBtnW = 56.0F;
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_table_md,
        .rect = Rect{std::max(0.0F, viewport_w - kBtnW), 0.0F, kBtnW, kTableActionH},
        .payload = format_table_markdown(table),
        .label = "Copy",
        .hover_only = true,
    });
    if (can_filter) {
      constexpr float kFilterBtnW = 58.0F;
      out.actions.push_back(LaidAction{
          .kind = LaidAction::Kind::toggle_table_filter,
          .rect = Rect{std::max(0.0F, viewport_w - kBtnW - kFilterBtnW - 4.0F), 0.0F, kFilterBtnW, kTableActionH},
          .label = filter_open ? "Hide" : "Filter",
          .hover_only = !filter_open,
      });
    }
  }

  if (filter_open) {
    out.table_filter_rect = Rect{0.0F, kTableActionH + 4.0F, std::min(viewport_w, 280.0F), kFilterBarH};
    out.table_filter_count = std::format("{} / {}", visible_rows.size(), table.rows.size());
  }

  // Open frameless booktabs typography: zero outer box, zero vertical grid, zero header fill; clean horizontal hairlines only.
  auto emit_row_scratch = [&](const RowScratch& rs, float row_y, float pad_top, bool is_first_row) {
    if (!is_first_row) {
      out.plain.push_back('\n');
    }
    float cx = 0.0F;
    for (std::size_t c = 0; c < cols; ++c) {
      if (c > 0) {
        out.plain.push_back('\t');
      }
      const auto cell_plain_base = static_cast<std::uint32_t>(out.plain.size());
      out.plain.append(rs.cells[c].plain);
      const float dx = cx + pad_left(c);
      const float dy = row_y + pad_top;
      for (LaidDecor d : rs.cells[c].decor) {
        d.rect = d.rect.translated(dx, dy);
        out.decor.push_back(d);
      }
      for (LaidRun r : rs.cells[c].runs) {
        r.box = r.box.translated(dx, dy);
        r.baseline += dy;
        if (r.plain_end > r.plain_begin) {
          r.plain_begin += cell_plain_base;
          r.plain_end += cell_plain_base;
        }
        out.runs.push_back(std::move(r));
      }
      for (LaidMathGlyph mg : rs.cells[c].math_glyphs) {
        mg.x += dx;
        mg.baseline_y += dy;
        mg.plain_begin += cell_plain_base;
        mg.plain_end += cell_plain_base;
        out.math_glyphs.push_back(mg);
      }
      for (LaidAction a : rs.cells[c].actions) {
        a.rect = a.rect.translated(dx, dy);
        out.actions.push_back(std::move(a));
      }
      if (is_first_row && can_sort) {
        out.actions.push_back(LaidAction{
            .kind = LaidAction::Kind::sort_table_col,
            .rect = Rect{cx, row_y + header_pad_top - 3.0F, col_ws[c], header_row.height - header_pad_top + 3.0F},
            .label = plain_text(table.headers[c]),
            .scroll_group = sg,
            .aux_index = static_cast<std::uint32_t>(c),
            .hover_fill = pal.hover_bg.with_alpha(0.55F),
        });
      }
      cx += col_ws[c];
    }
  };

  float cur_y = 0.0F;
  emit_row_scratch(header_row, cur_y, header_pad_top, true);
  cur_y += header_row.height;

  const Color mid_rule_col =
      style.on_accent ? style.rule_color : lerp_color(style.rule_color, style.muted, 0.20F);
  for (std::size_t r = 0; r < body_rows.size(); ++r) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{0.0F, cur_y, total_table_w, 1.0F},
        .fill = r == 0 ? mid_rule_col : style.rule_color.with_alpha(0.60F),
        .scroll_group = sg,
    });
    emit_row_scratch(body_rows[r], cur_y, kTableCellPadY, false);
    cur_y += body_rows[r].height;
  }
  if (!body_rows.empty()) {
    // Emit closing bottom hairline LAST so `decor.back()` is always the closing divider.
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{0.0F, cur_y, total_table_w, 1.0F},
        .fill = style.rule_color.with_alpha(0.55F),
        .scroll_group = sg,
    });
    total_h += 1.0F;
  } else if (filter_open) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{0.0F, cur_y, total_table_w, 1.0F},
        .fill = mid_rule_col,
        .scroll_group = sg,
    });
    const FontMetrics em = measurer.metrics(type::label, FontStyle::regular);
    const std::string empty_msg = "No matching rows";
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, cur_y + 10.0F, measurer.advance(empty_msg, type::label, FontStyle::regular), 20.0F},
        .baseline = cur_y + 10.0F + em.baseline_offset_for_center(20.0F),
        .pt = type::label,
        .font = FontStyle::regular,
        .role = RunRole::marker,
        .color = style.muted,
        .text = empty_msg,
        .selectable = false,
        .scroll_group = sg,
    });
    total_h += 38.0F;
  }

  out.width = viewport_w;
  out.height = total_h;
  out.scroll_content_w = total_table_w;
  out.scroll_viewport_w = viewport_w;
  out.scroll_clip_top = style.upgraded_tables ? (filter_open ? (kTableActionH + kFilterBandH) : kTableActionH) : 0.0F;
  return out;
}

[[nodiscard]] LaidBlock layout_single_block(const BlockNode& block,
                                            const MarkdownStyle& style,
                                            float max_width,
                                            TextMeasurer& measurer,
                                            const BlockLayoutCtx& bctx) {
  const float eff_w = std::max(kMinLayoutWidth, max_width);
  const bool is_first_block = bctx.is_first_block;
  const int list_depth = bctx.list_depth;
  return std::visit(
      [&](const auto& node) -> LaidBlock {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, Heading>) {
          float scale = 1.0F;
          float top_pad = 0.0F;
          FontStyle hstyle = FontStyle::bold;
          MarkdownStyle h_md = style;
          switch (node.level) {
            case 1:
              scale = 1.58F;
              top_pad = is_first_block ? 0.0F : 18.0F;
              break;
            case 2:
              scale = 1.32F;
              top_pad = is_first_block ? 0.0F : 14.0F;
              break;
            case 3:
              scale = 1.16F;
              top_pad = is_first_block ? 0.0F : 10.0F;
              hstyle = FontStyle::semibold;
              break;
            case 4:
              scale = 1.05F;
              top_pad = is_first_block ? 0.0F : 6.0F;
              hstyle = FontStyle::semibold;
              break;
            default:
              scale = 0.96F;
              top_pad = is_first_block ? 0.0F : 4.0F;
              hstyle = FontStyle::semibold;
              if (!style.on_accent) {
                h_md.text = lerp_color(style.text, style.muted, 0.35F);
              }
              break;
          }
          LaidBlock out{};
          const float pt = style.base_font_size * scale;
          const auto m = emit_inlines(
              out, measurer, node.spans, h_md, 0.0F, top_pad, eff_w, pt, hstyle, ColumnAlign::left, 0U, bctx.footnote_previews);
          out.width = m.width;
          out.height = top_pad + m.height;
          return out;
        } else if constexpr (std::is_same_v<T, Paragraph>) {
          LaidBlock out{};
          out.is_paragraph = true;
          const auto m = emit_inlines(out,
                                      measurer,
                                      node.spans,
                                      style,
                                      0.0F,
                                      0.0F,
                                      eff_w,
                                      style.base_font_size,
                                      FontStyle::regular,
                                      ColumnAlign::left,
                                      0U,
                                      bctx.footnote_previews);
          out.width = m.width;
          out.height = m.height;
          return out;
        } else if constexpr (std::is_same_v<T, CodeBlock>) {
          return layout_code_block(node, style, eff_w, measurer, bctx);
        } else if constexpr (std::is_same_v<T, Blockquote>) {
          LaidBlock out{};
          const float min_h = measurer.metrics(style.base_font_size, FontStyle::regular).line_height;

          if (node.alert.has_value()) {
            // Native hanging-icon editorial callout: zero box, zero border, zero vertical bar.
            constexpr float kAlertBodyX = 20.0F;
            const float inner_w = std::max(kMinLayoutWidth, eff_w - kAlertBodyX);
            const AlertVisual av = alert_visual_for(*node.alert, style);
            const float title_h = 20.0F;
            const LaidBlock children =
                layout_block_sequence(node.blocks, style, inner_w, measurer, list_depth, bctx.footnote_previews);
            const float total_h =
                kQuotePadY * 2.0F + title_h + (children.height > 0.0F ? (4.0F + children.height) : 0.0F);
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::icon,
                .rect = Rect{0.0F, kQuotePadY + 3.0F, 14.0F, 14.0F},
                .fill = av.accent,
                .icon = av.icon,
            });
            const FontMetrics tm = measurer.metrics(type::label, FontStyle::semibold);
            const float tw = measurer.advance(av.title, type::label, FontStyle::semibold);
            out.runs.push_back(LaidRun{
                .box = Rect{kAlertBodyX, kQuotePadY, tw, title_h},
                .baseline = kQuotePadY + tm.baseline_offset_for_center(title_h),
                .pt = type::label,
                .font = FontStyle::semibold,
                .role = RunRole::alert_title,
                .color = av.accent,
                .text = std::string{av.title},
                .selectable = false,
            });
            merge_child_block(out, children, kAlertBodyX, kQuotePadY + title_h + 4.0F);
            out.width = std::max(kAlertBodyX + tw, kAlertBodyX + children.width);
            out.height = total_h;
            return out;
          }

          // Pure editorial blockquote: clean indentation + softened ink, zero box, zero border, zero bar.
          const float inner_w = std::max(kMinLayoutWidth, eff_w - kQuoteIndent);
          MarkdownStyle qstyle = style;
          qstyle.text = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.86F} : lerp_color(style.text, style.muted, 0.34F);
          const LaidBlock children =
              layout_block_sequence(node.blocks, qstyle, inner_w, measurer, list_depth, bctx.footnote_previews);
          const float total_h = std::max(children.height, min_h) + kQuotePadY * 2.0F;
          merge_child_block(out, children, kQuoteIndent, kQuotePadY);
          out.width = kQuoteIndent + children.width;
          out.height = total_h;
          return out;
        } else if constexpr (std::is_same_v<T, List>) {
          LaidBlock out{};
          const FontMetrics fm = measurer.metrics(style.base_font_size, FontStyle::regular);
          const float first_line_lh = std::max(fm.line_height, style.base_font_size * 1.56F);
          const Color marker_col = style.bullet_accent.a > 0.01F ? style.bullet_accent : style.muted;

          auto effective_task_checked = [&](std::size_t idx, bool base) noexcept -> bool {
            if (list_depth == 0 && idx < 64U) {
              return base ^ (((bctx.ui.task_toggle_mask >> idx) & 1ULL) != 0ULL);
            }
            return base;
          };

          std::size_t task_total = 0U;
          std::size_t task_done = 0U;
          for (std::size_t idx = 0U; idx < node.items.size(); ++idx) {
            if (node.items[idx].checked.has_value()) {
              ++task_total;
              if (effective_task_checked(idx, *node.items[idx].checked)) {
                ++task_done;
              }
            }
          }

          float indent = style.list_indent;
          if (node.ordered) {
            const int max_num = node.start_index + std::max(0, static_cast<int>(node.items.size()) - 1);
            const std::string widest_num = std::format("{}.", max_num);
            const float num_w = measurer.advance(widest_num, style.base_font_size, FontStyle::semibold);
            indent = std::max(indent, num_w + 10.0F);
          } else if (task_total > 0U) {
            indent = std::max(indent, 24.0F);
          }

          const float content_w = std::max(kMinLayoutWidth, eff_w - indent);
          float cur_y = 0.0F;
          float max_w = 0.0F;

          // Quiet inline completion strip above top-level task lists (>= 2 task items).
          if (list_depth == 0 && task_total >= 2U && !style.on_accent) {
            const float bar_w = std::min(180.0F, eff_w * 0.42F);
            const float frac = static_cast<float>(task_done) / static_cast<float>(task_total);
            const int pct = static_cast<int>(std::lround(frac * 100.0F));
            const Color done_col = style.green.a > 0.01F ? style.green : style.accent;
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::rect,
                .rect = Rect{0.0F, 8.0F, bar_w, 3.5F},
                .radius = 2.0F,
                .fill = style.rule_color.with_alpha(0.65F),
            });
            if (frac > 0.005F) {
              out.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{0.0F, 8.0F, std::max(4.0F, bar_w * frac), 3.5F},
                  .radius = 2.0F,
                  .fill = (task_done == task_total) ? done_col : style.accent,
              });
            }
            const std::string summary = std::format("{} / {} · {}%", task_done, task_total, pct);
            const FontMetrics sm = measurer.metrics(type::meta, FontStyle::medium);
            const float sw = measurer.advance(summary, type::meta, FontStyle::medium);
            out.runs.push_back(LaidRun{
                .box = Rect{bar_w + 10.0F, 0.0F, sw, 19.0F},
                .baseline = sm.baseline_offset_for_center(19.0F),
                .pt = type::meta,
                .font = FontStyle::medium,
                .role = RunRole::marker,
                .color = (task_done == task_total) ? done_col : style.muted,
                .text = summary,
                .selectable = false,
            });
            max_w = std::max(max_w, bar_w + 10.0F + sw);
            cur_y = 24.0F;
          }

          for (std::size_t idx = 0; idx < node.items.size(); ++idx) {
            if (idx > 0) {
              cur_y += kListItemGap;
              if (!out.plain.empty() && out.plain.back() != '\n') {
                out.plain.push_back('\n');
              }
            }
            const ListItem& item = node.items[idx];
            bool item_checked = false;
            if (item.checked.has_value()) {
              item_checked = effective_task_checked(idx, *item.checked);
              constexpr float kBox = 14.5F;
              const Rect box_r{1.0F, cur_y + (first_line_lh - kBox) * 0.5F, kBox, kBox};
              out.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::checkbox,
                  .rect = box_r,
                  .radius = 4.5F,
                  .fill = item_checked ? style.checkbox_checked_bg
                                       : (style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.08F} : style.code_bg),
                  .border = item_checked ? style.checkbox_checked_fg : style.checkbox_border,
                  .border_w = 1.4F,
                  .checked = item_checked,
              });
              if (bctx.allow_toggles && list_depth == 0 && idx < 64U) {
                out.actions.push_back(LaidAction{
                    .kind = LaidAction::Kind::toggle_task_item,
                    .rect = Rect{box_r.x - 3.0F, box_r.y - 3.0F, kBox + 6.0F, kBox + 6.0F},
                    .aux_index = static_cast<std::uint32_t>(idx),
                });
              }
            } else if (node.ordered) {
              const std::string marker = std::format("{}.", node.start_index + static_cast<int>(idx));
              const float mw = measurer.advance(marker, style.base_font_size, FontStyle::semibold);
              out.runs.push_back(LaidRun{
                  .box = Rect{std::max(0.0F, indent - mw - 7.0F), cur_y, mw, first_line_lh},
                  .baseline = cur_y + fm.baseline_offset_for_center(first_line_lh),
                  .pt = style.base_font_size,
                  .font = FontStyle::semibold,
                  .role = RunRole::marker,
                  .color = marker_col,
                  .text = marker,
                  .selectable = false,
              });
            } else {
              const float cx = 8.0F;
              const float cy = cur_y + first_line_lh * 0.52F;
              if (list_depth == 0) {
                out.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::circle,
                    .rect = Rect{cx - 2.4F, cy - 2.4F, 4.8F, 4.8F},
                    .fill = marker_col,
                });
              } else if (list_depth == 1) {
                out.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::circle,
                    .rect = Rect{cx - 2.5F, cy - 2.5F, 5.0F, 5.0F},
                    .border = marker_col,
                    .border_w = 1.25F,
                });
              } else {
                out.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::rect,
                    .rect = Rect{cx - 2.2F, cy - 2.2F, 4.4F, 4.4F},
                    .radius = 1.2F,
                    .fill = style.muted,
                });
              }
            }

            MarkdownStyle item_style = style;
            if (item_checked && !style.on_accent) {
              item_style.text = lerp_color(style.text, style.muted, 0.36F);
            }

            float item_h = 0.0F;
            if (!item.spans.empty()) {
              const auto lead_m = emit_inlines(out,
                                               measurer,
                                               item.spans,
                                               item_style,
                                               indent,
                                               cur_y,
                                               content_w,
                                               style.base_font_size,
                                               FontStyle::regular,
                                               ColumnAlign::left,
                                               0U,
                                               bctx.footnote_previews);
              item_h += lead_m.height;
              max_w = std::max(max_w, indent + lead_m.width);
            }
            if (!item.children.empty()) {
              if (item_h > 0.0F) {
                item_h += kListItemGap;
              }
              const LaidBlock child_blk =
                  layout_block_sequence(item.children, style, content_w, measurer, list_depth + 1, bctx.footnote_previews);
              merge_child_block(out, child_blk, indent, cur_y + item_h);
              item_h += child_blk.height;
              max_w = std::max(max_w, indent + child_blk.width);
            }
            if (item_h <= 0.0F) {
              item_h = first_line_lh;
            }
            cur_y += item_h;
          }
          out.width = max_w;
          out.height = cur_y;
          return out;
        } else if constexpr (std::is_same_v<T, Table>) {
          return layout_table(node, style, eff_w, measurer, bctx);
        } else if constexpr (std::is_same_v<T, ThematicBreak>) {
          LaidBlock out{};
          out.decor.push_back(LaidDecor{
              .kind = LaidDecor::Kind::divider,
              .rect = Rect{0.0F, 9.5F, eff_w, 1.0F},
              .fill = style.rule_color.with_alpha(0.55F),
          });
          out.plain = "---";
          out.width = eff_w;
          out.height = 20.0F;
          return out;
        } else if constexpr (std::is_same_v<T, FootnoteDef>) {
          LaidBlock out{};
          out.footnote_label = node.label;
          MarkdownStyle fstyle = style;
          fstyle.base_font_size = std::max(type::meta, style.base_font_size - 2.0F);
          fstyle.text = style.muted;
          const std::string prefix = "[" + node.label + "]";
          const FontMetrics fm = measurer.metrics(fstyle.base_font_size, FontStyle::semibold);
          const float lh = std::max(fm.line_height, fstyle.base_font_size * 1.48F);
          const float pw = measurer.advance(prefix, fstyle.base_font_size, FontStyle::semibold) + 8.0F;
          out.runs.push_back(LaidRun{
              .box = Rect{0.0F, 0.0F, pw - 4.0F, lh},
              .baseline = fm.baseline_offset_for_center(lh),
              .pt = fstyle.base_font_size,
              .font = FontStyle::semibold,
              .role = RunRole::footnote_label,
              .color = style.link,
              .text = prefix,
              .selectable = false,
          });
          const LaidBlock body = layout_block_sequence(
              node.blocks, fstyle, std::max(kMinLayoutWidth, eff_w - pw), measurer, list_depth, bctx.footnote_previews);
          merge_child_block(out, body, pw, 0.0F);
          out.width = pw + body.width;
          out.height = std::max(lh, body.height);
          return out;
        } else if constexpr (std::is_same_v<T, MathBlock>) {
          LaidBlock out{};
          out.plain = node.tex;
          const auto plain_len = static_cast<std::uint32_t>(out.plain.size());

          // Unclosed streaming `$$` / `\[` block: quiet inset shimmer cleanly below header label.
          if (!node.closed) {
            constexpr float kPadY = 6.0F;
            const float pt = style.code_font_size;
            const FontMetrics fm = measurer.metrics(pt, FontStyle::mono);
            const float lh = std::max(fm.line_height, pt * 1.48F);
            const std::string_view label = "Math · streaming…";
            const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
            const float header_h = 20.0F;
            const float shimmer_y = kPadY + header_h + 2.0F;
            const float body_y = shimmer_y + 8.0F;
            const float body_h = node.tex.empty() ? 14.0F : (lh + 4.0F);
            const float total_h = body_y + body_h + kPadY;
            const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;

            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::math_shimmer,
                .rect = Rect{0.0F, shimmer_y, eff_w, 2.0F},
                .radius = 1.0F,
                .fill = shimmer_col,
            });
            out.runs.push_back(LaidRun{
                .box = Rect{0.0F, kPadY, measurer.advance(label, type::meta, FontStyle::medium), header_h},
                .baseline = kPadY + lm.baseline_offset_for_center(header_h),
                .pt = type::meta,
                .font = FontStyle::medium,
                .role = RunRole::marker,
                .color = style.muted,
                .text = std::string{label},
                .selectable = false,
            });
            if (!node.tex.empty()) {
              const std::string_view preview = truncate_utf8_prefix(node.tex, 120U);
              const float pw = std::min(eff_w, measurer.advance(preview, pt, FontStyle::mono));
              out.runs.push_back(LaidRun{
                  .box = Rect{0.0F, body_y, pw, lh},
                  .baseline = body_y + fm.baseline_offset_for_center(lh),
                  .pt = pt,
                  .font = FontStyle::mono,
                  .role = RunRole::text,
                  .color = style.muted,
                  .text = std::string{preview},
                  .selectable = false,
              });
              out.runs.push_back(LaidRun{
                  .box = Rect{0.0F, body_y, std::max(16.0F, pw), lh},
                  .baseline = body_y + fm.baseline_offset_for_center(lh),
                  .pt = pt,
                  .font = FontStyle::mono,
                  .role = RunRole::math_anchor,
                  .color = style.muted,
                  .text = node.tex,
                  .plain_begin = 0U,
                  .plain_end = plain_len,
                  .selectable = true,
              });
            }
            out.width = eff_w;
            out.height = total_h;
            return out;
          }

          // Closed display math block: native frameless TeX typesetting directly on canvas.
          const float display_pt = style.base_font_size * 1.20F;
          const math::MathLayoutResult res = math::layout_math(node.tex, display_pt, /*display_mode=*/true, measurer);

          constexpr float kPadX = 12.0F;
          constexpr float kPadY = 12.0F;
          const float inner_w = std::max(kMinLayoutWidth, eff_w - kPadX * 2.0F);
          const float body_asc = std::max(res.body.ascent, display_pt * 0.72F);
          const float body_desc = std::max(res.body.descent, display_pt * 0.24F);
          const float eq_asc = res.has_tag ? std::max(body_asc, res.tag.ascent) : body_asc;
          const float eq_desc = res.has_tag ? std::max(body_desc, res.tag.descent) : body_desc;
          const float top_pad =
              res.has_tag ? std::max(kPadY, 26.0F - std::max(0.0F, eq_asc - res.tag.ascent)) : kPadY;
          const float total_h = std::max(40.0F, top_pad + kPadY + eq_asc + eq_desc);
          const float baseline_y = top_pad + eq_asc;

          const float tag_gap = 18.0F;
          const float tag_reserve = res.has_tag ? (res.tag.width + tag_gap) : 0.0F;
          const float needed_w = res.body.width + tag_reserve;
          const bool eq_wider = needed_w > inner_w + 0.5F;
          const bool overflows = bctx.allow_hscroll && eq_wider;
          const std::uint8_t sg = overflows ? 1U : 0U;

          float eq_x = kPadX;
          float tag_x = eff_w - kPadX - res.tag.width;
          if (!eq_wider) {
            if (res.has_tag) {
              if (res.body.width + tag_reserve * 2.0F <= inner_w) {
                eq_x = (eff_w - res.body.width) * 0.5F;
              } else {
                eq_x = kPadX + std::max(0.0F, (inner_w - tag_reserve - res.body.width) * 0.5F);
              }
            } else {
              eq_x = (eff_w - res.body.width) * 0.5F;
            }
          } else {
            tag_x = kPadX + res.body.width + tag_gap;
          }

          const Color err_col = math_error_color(style);
          emit_math_box(out, res.body, eq_x, baseline_y, style.text, err_col, 0U, plain_len, sg);
          if (res.has_tag) {
            emit_math_box(out, res.tag, tag_x, baseline_y, style.muted, err_col, 0U, 0U, sg);
          }

          // Selectable anchor covering the equation so drag-select / Ctrl+C copies the raw TeX cleanly.
          if (plain_len > 0U) {
            out.runs.push_back(LaidRun{
                .box = Rect{eq_x, top_pad, std::max(16.0F, res.body.width), std::max(16.0F, eq_asc + eq_desc)},
                .baseline = baseline_y,
                .pt = display_pt,
                .font = FontStyle::regular,
                .role = RunRole::math_anchor,
                .color = style.text,
                .text = node.tex,
                .plain_begin = 0U,
                .plain_end = plain_len,
                .selectable = true,
                .scroll_group = sg,
            });
          }

          // Hover Copy TeX ghost button in top-right corner.
          if (!node.tex.empty()) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::copy_math,
                .rect = Rect{std::max(0.0F, eff_w - 68.0F), 0.0F, 68.0F, 21.0F},
                .payload = node.tex,
                .label = "Copy TeX",
                .hover_only = true,
            });
          }

          out.width = eff_w;
          out.height = total_h;
          out.scroll_viewport_w = eff_w;
          out.scroll_content_w = overflows ? (needed_w + kPadX * 2.0F) : eff_w;
          out.scroll_clip_top = 0.0F;
          return out;
        } else if constexpr (std::is_same_v<T, DetailsBlock>) {
          LaidBlock out{};
          const bool is_open = !node.closed || (node.default_open != bctx.ui.expanded);
          constexpr float kHeaderPadY = 4.0F;
          constexpr float kBodyX = 24.0F;
          const float summary_w = std::max(kMinLayoutWidth, eff_w - kBodyX);
          const auto sm = emit_inlines(out,
                                       measurer,
                                       node.summary,
                                       style,
                                       kBodyX,
                                       kHeaderPadY,
                                       summary_w,
                                       style.base_font_size,
                                       FontStyle::semibold,
                                       ColumnAlign::left,
                                       0U,
                                       bctx.footnote_previews);
          const float header_h = std::max(28.0F, sm.height + kHeaderPadY * 2.0F);
          out.decor.push_back(LaidDecor{
              .kind = LaidDecor::Kind::icon,
              .rect = Rect{5.0F, (header_h - 12.0F) * 0.5F, 12.0F, 12.0F},
              .fill = style.muted,
              .icon = is_open ? IconKind::chevron_down : IconKind::chevron_right,
          });
          if (bctx.allow_toggles && node.closed) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::toggle_details,
                .rect = Rect{0.0F, 0.0F, eff_w, header_h},
                .label = plain_text(node.summary),
                .hover_fill = style.hover_bg.a > 0.01F ? style.hover_bg.with_alpha(0.60F) : style.rule_color.with_alpha(0.30F),
            });
          }

          float total_h = header_h;
          if (!node.closed) {
            const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::math_shimmer,
                .rect = Rect{kBodyX, header_h + 1.0F, std::max(0.0F, eff_w - kBodyX), 2.0F},
                .radius = 1.0F,
                .fill = shimmer_col,
            });
            total_h += 6.0F;
          }

          if (is_open && !node.blocks.empty()) {
            const float body_top = total_h + 4.0F;
            const LaidBlock body = layout_block_sequence(
                node.blocks, style, std::max(kMinLayoutWidth, eff_w - kBodyX), measurer, list_depth, bctx.footnote_previews);
            if (body.height > 0.0F) {
              out.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{10.25F, body_top, 1.5F, body.height},
                  .radius = 0.75F,
                  .fill = style.rule_color.with_alpha(0.65F),
              });
              merge_child_block(out, body, kBodyX, body_top);
              total_h = body_top + body.height + 2.0F;
            }
          }

          out.width = eff_w;
          out.height = total_h;
          return out;
        }
      },
      block.value);
}

}  // namespace

// ---------------------------------------------------------------------------
// MarkdownStyle presets & hash
// ---------------------------------------------------------------------------

std::uint64_t MarkdownStyle::style_hash() const noexcept {
  HashPair h{};
  h.mix_float(base_font_size);
  h.mix_float(code_font_size);
  h.mix_float(paragraph_spacing);
  h.mix_float(block_spacing);
  h.mix_float(list_indent);
  h.mix_u64((soft_break_as_newline ? 1U : 0U) | (on_accent ? 2U : 0U) | (code_line_numbers ? 4U : 0U) |
            (collapse_long_code ? 8U : 0U) | (upgraded_tables ? 16U : 0U) | (intelligent_ui ? 32U : 0U) |
            (smart_table_cells ? 64U : 0U));
  h.mix_color(canvas_bg);
  h.mix_color(panel_bg);
  h.mix_color(hover_bg);
  h.mix_color(text);
  h.mix_color(muted);
  h.mix_color(link);
  h.mix_color(accent);
  h.mix_color(inline_code_fg);
  h.mix_color(code_bg);
  h.mix_color(rule_color);
  h.mix_color(bullet_accent);
  h.mix_color(checkbox_checked_bg);
  h.mix_color(checkbox_checked_fg);
  h.mix_color(checkbox_border);
  h.mix_color(green);
  h.mix_color(green_soft);
  h.mix_color(blue);
  h.mix_color(blue_soft);
  h.mix_color(amber);
  h.mix_color(amber_soft);
  h.mix_color(red);
  h.mix_color(red_soft);
  h.mix_color(chart_hatch);
  for (const Color& c : chart_colors) {
    h.mix_color(c);
  }
  h.mix_color(syntax.plain);
  h.mix_color(syntax.keyword);
  h.mix_color(syntax.type);
  h.mix_color(syntax.string);
  h.mix_color(syntax.number);
  h.mix_color(syntax.comment);
  h.mix_color(syntax.function);
  h.mix_color(syntax.operator_tok);
  h.mix_color(syntax.preprocessor);
  return h.h1 ^ (h.h2 * 0x9E3779B97F4A7C15ULL);
}

MarkdownStyle MarkdownStyle::for_agent(const Theme& theme) noexcept {
  return MarkdownStyle{
      .base_font_size = type::body,
      .code_font_size = type::code,
      .paragraph_spacing = 10.0F,
      .block_spacing = 14.0F,
      .list_indent = 22.0F,
      .max_width = 680.0F,
      .soft_break_as_newline = true,
      .on_accent = false,
      .code_line_numbers = true,
      .collapse_long_code = true,
      .upgraded_tables = true,
      .intelligent_ui = true,
      .smart_table_cells = true,
      .canvas_bg = theme.surface,
      .panel_bg = theme.panel,
      .hover_bg = theme.hover,
      .text = theme.text,
      .muted = theme.muted,
      .link = theme.link,
      .accent = theme.accent,
      .inline_code_fg = theme.dark ? hex(0xF08AA4) : hex(0xB83254),
      .code_bg = theme.code_bg,
      .rule_color = theme.line,
      .bullet_accent = lerp_color(theme.muted, theme.text, 0.15F),
      .checkbox_checked_bg = theme.accent,
      .checkbox_checked_fg = theme.on_accent,
      .checkbox_border = theme.line_strong,
      .green = theme.green,
      .green_soft = theme.green_soft,
      .blue = theme.blue,
      .blue_soft = theme.blue_soft,
      .amber = theme.amber,
      .amber_soft = theme.amber_soft,
      .red = theme.red,
      .red_soft = theme.red_soft,
      .chart_hatch = theme.chart_hatch_stripe,
      .chart_colors = theme.chart_colors,
      .syntax = theme.syntax,
  };
}

MarkdownStyle MarkdownStyle::for_user_bubble(const Theme& theme) noexcept {
  return MarkdownStyle{
      .base_font_size = type::body,
      .code_font_size = type::code,
      .paragraph_spacing = 8.0F,
      .block_spacing = 10.0F,
      .list_indent = 18.0F,
      .max_width = 520.0F,
      .soft_break_as_newline = true,
      .on_accent = false,
      .code_line_numbers = false,
      .collapse_long_code = false,
      .upgraded_tables = false,
      .intelligent_ui = false,
      .smart_table_cells = false,
      .canvas_bg = theme.bubble_user,
      .panel_bg = theme.panel,
      .hover_bg = theme.hover,
      .text = theme.bubble_user_text,
      .muted = theme.muted,
      .link = theme.link,
      .accent = theme.accent,
      .inline_code_fg = theme.dark ? hex(0xF08AA4) : hex(0xB83254),
      .code_bg = theme.dark ? hex(0x17171B) : hex(0xE8E8EC),
      .rule_color = theme.bubble_user_border,
      .bullet_accent = lerp_color(theme.muted, theme.text, 0.15F),
      .checkbox_checked_bg = theme.accent,
      .checkbox_checked_fg = theme.on_accent,
      .checkbox_border = theme.line_strong,
      .green = theme.green,
      .green_soft = theme.green_soft,
      .blue = theme.blue,
      .blue_soft = theme.blue_soft,
      .amber = theme.amber,
      .amber_soft = theme.amber_soft,
      .red = theme.red,
      .red_soft = theme.red_soft,
      .chart_hatch = theme.chart_hatch_stripe,
      .chart_colors = theme.chart_colors,
      .syntax = theme.syntax,
  };
}

// ---------------------------------------------------------------------------
// BlockLayoutCache
// ---------------------------------------------------------------------------

BlockLayoutCache::BlockLayoutCache(std::size_t capacity) : capacity_{std::max<std::size_t>(16U, capacity)} {}

std::shared_ptr<const LaidBlock> BlockLayoutCache::find(const Key& key) {
  if (const auto it = index_.find(key); it != index_.end()) {
    lru_.splice(lru_.begin(), lru_, it->second);
    ++hits_;
    return it->second->block;
  }
  ++misses_;
  return nullptr;
}

void BlockLayoutCache::insert(const Key& key, std::shared_ptr<const LaidBlock> block) {
  if (const auto it = index_.find(key); it != index_.end()) {
    it->second->block = std::move(block);
    lru_.splice(lru_.begin(), lru_, it->second);
    return;
  }
  if (lru_.size() >= capacity_) {
    index_.erase(lru_.back().key);
    lru_.pop_back();
  }
  lru_.push_front(Entry{.key = key, .block = std::move(block)});
  index_.emplace(key, lru_.begin());
}

void BlockLayoutCache::clear() noexcept {
  index_.clear();
  lru_.clear();
}

// ---------------------------------------------------------------------------
// Public pure layout & table/selection helpers
// ---------------------------------------------------------------------------

bool is_numeric_column(const Table& table, std::size_t col) noexcept {
  std::size_t non_empty = 0U;
  std::size_t numeric = 0U;

  auto looks_numeric = [](std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
      sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t')) {
      sv.remove_suffix(1);
    }
    if (sv.empty()) {
      return false;
    }
    // Optional leading sign / currency / ~ / ≈
    if (sv.front() == '+' || sv.front() == '-' || sv.front() == '$' || sv.front() == '~') {
      sv.remove_prefix(1);
    }
    if (sv.empty() || sv.front() < '0' || sv.front() > '9') {
      return false;
    }
    std::size_t i = 0U;
    while (i < sv.size() && ((sv[i] >= '0' && sv[i] <= '9') || sv[i] == '.' || sv[i] == ',' || sv[i] == ':' ||
                             sv[i] == '/' || sv[i] == '_')) {
      ++i;
    }
    // Optional short unit suffix (%, K, M, G, B, KB, MB, GB, ms, s, us, ns, px, x, h, m, d)
    const std::string_view suffix = sv.substr(i);
    if (suffix.empty()) {
      return true;
    }
    if (suffix.size() > 3U) {
      return false;
    }
    return std::ranges::all_of(suffix, [](char c) {
      return c == '%' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    });
  };

  for (const TableRow& row : table.rows) {
    if (col >= row.size()) {
      continue;
    }
    const std::string txt = plain_text(row[col]);
    std::string_view sv = txt;
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
      sv.remove_prefix(1);
    }
    if (sv.empty()) {
      continue;
    }
    ++non_empty;
    if (looks_numeric(sv)) {
      ++numeric;
    }
  }
  return non_empty > 0U && (numeric * 5U >= non_empty * 4U);  // >= 80%
}

std::optional<double> parse_sortable_number(std::string_view text) noexcept {
  std::string_view sv = trim_cell_sv(text);
  if (sv.empty()) {
    return std::nullopt;
  }
  double sign = 1.0;
  if (sv.starts_with("↑") || sv.starts_with("▲")) {
    sv.remove_prefix(3U);
    sv = trim_cell_sv(sv);
  } else if (sv.starts_with("↓") || sv.starts_with("▼")) {
    sign = -1.0;
    sv.remove_prefix(3U);
    sv = trim_cell_sv(sv);
  }
  if (!sv.empty() && (sv.front() == '~' || sv.front() == '$' || sv.front() == '+')) {
    sv.remove_prefix(1U);
  } else if (!sv.empty() && sv.front() == '-') {
    sign *= -1.0;
    sv.remove_prefix(1U);
  }
  if (!sv.empty() && sv.front() == '$') {
    sv.remove_prefix(1U);
  }
  if (sv.empty() || sv.front() < '0' || sv.front() > '9') {
    return std::nullopt;
  }
  std::array<char, 64> buf{};
  std::size_t out_n = 0U;
  std::size_t pos = 0U;
  bool seen_dot = false;
  while (pos < sv.size()) {
    const char c = sv[pos];
    if (c >= '0' && c <= '9') {
      if (out_n < buf.size() - 1U) {
        buf[out_n++] = c;
      }
      ++pos;
    } else if (c == '.' && !seen_dot) {
      seen_dot = true;
      if (out_n < buf.size() - 1U) {
        buf[out_n++] = c;
      }
      ++pos;
    } else if (c == ',' || c == '_') {
      ++pos;
    } else {
      break;
    }
  }
  if (out_n == 0U) {
    return std::nullopt;
  }
  double val = 0.0;
  const auto [ptr, ec] = std::from_chars(buf.data(), buf.data() + out_n, val);
  if (ec != std::errc{} || ptr != buf.data() + out_n || !std::isfinite(val)) {
    return std::nullopt;
  }

  const std::string_view unit = trim_cell_sv(sv.substr(pos));
  double mult = 1.0;
  if (!unit.empty()) {
    if (unit == "%" || unit == "x" || unit == "X" || unit == "px") {
      mult = 1.0;
    } else if (unit == "ns") {
      mult = 1e-9;
    } else if (unit == "us" || unit == "µs") {
      mult = 1e-6;
    } else if (unit == "ms") {
      mult = 1e-3;
    } else if (unit == "s") {
      mult = 1.0;
    } else if (unit == "m" || unit == "min") {
      mult = 60.0;
    } else if (unit == "h" || unit == "hr") {
      mult = 3600.0;
    } else if (unit == "B") {
      mult = 1.0;
    } else if (unit == "KB" || unit == "KiB" || unit == "k" || unit == "K") {
      mult = 1e3;
    } else if (unit == "MB" || unit == "MiB" || unit == "M") {
      mult = 1e6;
    } else if (unit == "GB" || unit == "GiB" || unit == "G") {
      mult = 1e9;
    } else if (unit == "TB" || unit == "TiB" || unit == "T") {
      mult = 1e12;
    } else {
      return std::nullopt;
    }
  }
  return sign * val * mult;
}

int compare_table_cell_text(std::string_view a, std::string_view b) noexcept {
  const auto na = parse_sortable_number(a);
  const auto nb = parse_sortable_number(b);
  if (na.has_value() && nb.has_value()) {
    if (*na < *nb) {
      return -1;
    }
    if (*na > *nb) {
      return 1;
    }
    return 0;
  }
  const std::string_view ta = trim_cell_sv(a);
  const std::string_view tb = trim_cell_sv(b);
  const std::size_t n = std::min(ta.size(), tb.size());
  for (std::size_t i = 0U; i < n; ++i) {
    unsigned char ca = static_cast<unsigned char>(ta[i]);
    unsigned char cb = static_cast<unsigned char>(tb[i]);
    if (ca >= 'A' && ca <= 'Z') {
      ca = static_cast<unsigned char>(ca - 'A' + 'a');
    }
    if (cb >= 'A' && cb <= 'Z') {
      cb = static_cast<unsigned char>(cb - 'A' + 'a');
    }
    if (ca != cb) {
      return ca < cb ? -1 : 1;
    }
  }
  if (ta.size() != tb.size()) {
    return ta.size() < tb.size() ? -1 : 1;
  }
  return 0;
}

std::vector<float> compute_auto_table_widths(std::span<const float> min_widths,
                                             std::span<const float> max_widths,
                                             float avail_width,
                                             bool allow_overflow) {
  const std::size_t cols = min_widths.size();
  std::vector<float> out(cols, kTableMinColW);
  if (cols == 0U) {
    return out;
  }

  float sum_min = 0.0F;
  float sum_max = 0.0F;
  for (std::size_t c = 0; c < cols; ++c) {
    const float mn = std::max(kTableMinColW, min_widths[c]);
    const float mx = std::max(mn, max_widths[c]);
    sum_min += mn;
    sum_max += mx;
    out[c] = mx;
  }

  const float eff_w = std::max(kMinLayoutWidth, avail_width);
  if (sum_max <= eff_w) {
    return out;
  }

  // If minimum intrinsic widths already exceed available width:
  if (sum_min >= eff_w) {
    if (allow_overflow) {
      for (std::size_t c = 0; c < cols; ++c) {
        out[c] = std::max(kTableMinColW, min_widths[c]);
      }
      return out;
    }
    // Squeeze proportionally down to eff_w (legacy non-scrolling behavior).
    const float scale = eff_w / sum_min;
    for (std::size_t c = 0; c < cols; ++c) {
      out[c] = std::max(28.0F, std::max(kTableMinColW, min_widths[c]) * scale);
    }
    return out;
  }

  // Water-filling auto-table distribution with per-column excess cap (`0.60 * eff_w`) so one giant prose column
  // cannot starve short CJK or metric sibling columns.
  std::vector<float> mins(cols);
  std::vector<float> maxs(cols);
  for (std::size_t c = 0; c < cols; ++c) {
    mins[c] = std::max(kTableMinColW, min_widths[c]);
    maxs[c] = std::max(mins[c], max_widths[c]);
    out[c] = mins[c];
  }
  const float excess_cap = eff_w * 0.60F;
  float remaining = eff_w - sum_min;
  for (int pass = 0; pass < 4 && remaining > 0.25F; ++pass) {
    float demand_sum = 0.0F;
    for (std::size_t c = 0; c < cols; ++c) {
      const float rem_c = std::max(0.0F, maxs[c] - out[c]);
      demand_sum += std::min(rem_c, excess_cap);
    }
    if (demand_sum <= 0.1F) {
      break;
    }
    float used = 0.0F;
    for (std::size_t c = 0; c < cols; ++c) {
      const float rem_c = std::max(0.0F, maxs[c] - out[c]);
      if (rem_c <= 0.0F) {
        continue;
      }
      const float w = std::min(rem_c, excess_cap);
      const float add = std::min(rem_c, remaining * (w / demand_sum));
      out[c] += add;
      used += add;
    }
    if (used <= 0.01F) {
      break;
    }
    remaining -= used;
  }
  return out;
}

DocLayout layout_markdown(const Document& doc,
                          const MarkdownStyle& style,
                          float max_width,
                          TextMeasurer& measurer,
                          BlockLayoutCache& cache,
                          const LayoutOptions& options) {
  DocLayout out{};
  if (doc.blocks.empty()) {
    return out;
  }

  const float eff_w = std::max(kMinLayoutWidth, max_width > 0.0F ? max_width : style.max_width);
  const auto width_half_px = static_cast<std::uint32_t>(std::lround(eff_w * 2.0F));
  const std::uint64_t sh = style.style_hash();

  // Pre-collect truncated footnote definition previews so hovering `[^n]` displays instant tooltip text.
  std::unordered_map<std::string, std::string> footnote_previews;
  HashPair fn_hp{};
  for (const BlockNode& bn : doc.blocks) {
    if (const auto* fn = bn.as<FootnoteDef>()) {
      Document tmp{};
      tmp.blocks = fn->blocks;
      std::string txt = plain_text(tmp);
      for (char& ch : txt) {
        if (ch == '\n' || ch == '\r' || ch == '\t') {
          ch = ' ';
        }
      }
      const std::string_view clipped = truncate_utf8_prefix(trim_cell_sv(txt), 180U);
      std::string preview{clipped};
      if (clipped.size() < trim_cell_sv(txt).size()) {
        preview.append("…");
      }
      fn_hp.mix_bytes(fn->label);
      fn_hp.mix_bytes(preview);
      footnote_previews.emplace(fn->label, std::move(preview));
    }
  }
  const std::uint64_t fn_hash = footnote_previews.empty() ? 0ULL : (fn_hp.h1 ^ (fn_hp.h2 * 0x9E3779B97F4A7C15ULL));

  out.blocks.reserve(doc.blocks.size());
  out.block_y.reserve(doc.blocks.size());
  out.block_plain_offset.reserve(doc.blocks.size());

  float cur_y = 0.0F;
  float max_w = 0.0F;
  std::uint32_t plain_cursor = 0U;

  for (std::size_t i = 0; i < doc.blocks.size(); ++i) {
    if (i > 0) {
      cur_y += inter_block_gap(doc.blocks[i - 1], doc.blocks[i], style);
    }

    const bool is_first = (i == 0U);
    BlockUiState ui{};
    if (options.block_ui_state) {
      if (const BlockUiState* ptr = options.block_ui_state(i); ptr != nullptr) {
        ui = *ptr;
      }
    }
    if (!ui.expanded && options.is_code_expanded) {
      ui.expanded = options.is_code_expanded(i);
    }
    const bool code_expanded = ui.expanded;
    const std::uint32_t ctx_bits = (is_first ? 1U : 0U) | (code_expanded ? 2U : 0U);
    const std::uint64_t st_hash = hash_block_ui_state(ui, fn_hash);

    HashPair hp{};
    hash_block(hp, doc.blocks[i]);
    const BlockLayoutCache::Key key{
        .block_h1 = hp.h1,
        .block_h2 = hp.h2,
        .style_hash = sh,
        .state_hash = st_hash,
        .width_half_px = width_half_px,
        .context_bits = ctx_bits,
    };

    std::shared_ptr<const LaidBlock> laid = cache.find(key);
    if (!laid) {
      const BlockLayoutCtx bctx{
          .is_first_block = is_first,
          .list_depth = 0,
          .code_expanded = code_expanded,
          .mermaid_show_source = code_expanded,
          .allow_hscroll = true,
          .allow_toggles = true,
          .ui = ui,
          .footnote_previews = footnote_previews.empty() ? nullptr : &footnote_previews,
      };
      laid = std::make_shared<LaidBlock>(layout_single_block(doc.blocks[i], style, eff_w, measurer, bctx));
      cache.insert(key, laid);
    }

    if (i > 0U && plain_cursor > 0U && !laid->plain.empty()) {
      ++plain_cursor;  // '\n' between blocks in document plain-text coordinates
    }
    out.block_y.push_back(cur_y);
    out.block_plain_offset.push_back(plain_cursor);
    plain_cursor += static_cast<std::uint32_t>(laid->plain.size());

    max_w = std::max(max_w, laid->width);
    cur_y += laid->height;
    out.blocks.push_back(std::move(laid));
  }

  out.total_plain_bytes = plain_cursor;
  out.width = max_w;
  out.height = cur_y;
  return out;
}

std::string extract_plain_text(const DocLayout& layout, std::uint32_t begin, std::uint32_t end) {
  if (begin >= end || layout.blocks.empty()) {
    return {};
  }
  const std::uint32_t clamped_end = std::min(end, layout.total_plain_bytes);
  if (begin >= clamped_end) {
    return {};
  }

  std::string out;
  out.reserve(clamped_end - begin);
  for (std::size_t i = 0; i < layout.blocks.size(); ++i) {
    const auto& blk = *layout.blocks[i];
    const std::uint32_t b_start = layout.block_plain_offset[i];
    const std::uint32_t b_end = b_start + static_cast<std::uint32_t>(blk.plain.size());

    // Emit inter-block '\n' if the selection spans across the separator right before this block.
    if (i > 0U && b_start > 0U && !blk.plain.empty()) {
      const std::uint32_t sep_pos = b_start - 1U;
      if (sep_pos >= begin && sep_pos < clamped_end) {
        out.push_back('\n');
      }
    }
    if (b_end <= begin) {
      continue;
    }
    if (b_start >= clamped_end) {
      break;
    }
    const std::uint32_t local_start = begin > b_start ? (begin - b_start) : 0U;
    const std::uint32_t local_end = std::min<std::uint32_t>(static_cast<std::uint32_t>(blk.plain.size()), clamped_end - b_start);
    out.append(std::string_view{blk.plain}.substr(local_start, local_end - local_start));
  }
  return out;
}

std::pair<std::uint32_t, std::uint32_t> word_bounds_at(std::string_view utf8, std::uint32_t byte_offset) noexcept {
  if (utf8.empty()) {
    return {0U, 0U};
  }
  const std::size_t n = utf8.size();
  // Snap byte_offset to a UTF-8 codepoint start.
  std::size_t target = std::min<std::size_t>(byte_offset, n);
  if (target == n) {
    --target;
  }
  while (target > 0U && (static_cast<unsigned char>(utf8[target]) & 0xC0U) == 0x80U) {
    --target;
  }

  enum class CharClass : std::uint8_t { space, word, cjk, punct };
  auto classify = [](char32_t cp) noexcept -> CharClass {
    if (cp == U' ' || cp == U'\t' || cp == U'\n' || cp == U'\r') {
      return CharClass::space;
    }
    if (is_cjk_script(cp)) {
      return CharClass::cjk;
    }
    if (is_latin_or_digit(cp) || cp == U'_') {
      return CharClass::word;
    }
    return CharClass::punct;
  };

  // Decode codepoints once to locate contiguous same-class span cleanly.
  struct CpSpan {
    std::uint32_t start{0};
    std::uint32_t end{0};
    CharClass cls{CharClass::punct};
  };
  std::vector<CpSpan> cps;
  std::size_t pos = 0U;
  std::size_t hit_idx = 0U;
  while (pos < n) {
    const auto [cp, len] = decode_utf8_codepoint(utf8, pos);
    if (len == 0U) {
      break;
    }
    if (pos <= target && target < pos + len) {
      hit_idx = cps.size();
    }
    cps.push_back(CpSpan{
        .start = static_cast<std::uint32_t>(pos),
        .end = static_cast<std::uint32_t>(pos + len),
        .cls = classify(cp),
    });
    pos += len;
  }
  if (cps.empty()) {
    return {0U, 0U};
  }
  const CharClass cls = cps[hit_idx].cls;
  std::size_t left = hit_idx;
  std::size_t right = hit_idx;
  while (left > 0U && cps[left - 1U].cls == cls) {
    --left;
  }
  while (right + 1U < cps.size() && cps[right + 1U].cls == cls) {
    ++right;
  }
  return {cps[left].start, cps[right].end};
}

std::vector<SelectionHighlightRect>
compute_block_selection_rects(const LaidBlock& block,
                              std::uint32_t doc_plain_offset,
                              std::uint32_t sel_start,
                              std::uint32_t sel_end,
                              std::uint8_t scroll_group,
                              const std::function<float(const LaidRun&, std::uint32_t)>& caret_x_fn,
                              float corner_radius,
                              float min_local_y,
                              float max_local_y) {
  std::vector<SelectionHighlightRect> out;
  if (sel_end <= sel_start || block.runs.empty()) {
    return out;
  }

  struct Span {
    float x0{0.0F};
    float y0{0.0F};
    float x1{0.0F};
    float y1{0.0F};
    std::uint32_t sel_begin{0U};
    std::uint32_t sel_end{0U};
  };

  std::vector<Span> spans;
  float max_span_h = 0.0F;
  for (const LaidRun& run : block.runs) {
    if (run.scroll_group != scroll_group || !run.selectable || run.plain_end <= run.plain_begin) {
      continue;
    }
    if (run.box.y + run.box.h < min_local_y || run.box.y > max_local_y) {
      continue;
    }
    const std::uint32_t r0 = doc_plain_offset + run.plain_begin;
    const std::uint32_t r1 = doc_plain_offset + run.plain_end;
    const std::uint32_t s0 = std::max(r0, sel_start);
    const std::uint32_t s1 = std::min(r1, sel_end);
    if (s0 >= s1) {
      continue;
    }

    float x0 = run.box.x;
    float x1 = run.box.x + run.box.w;
    if (run.role == RunRole::math_anchor || run.role == RunRole::diagram_anchor) {
      const float len = static_cast<float>(std::max<std::uint32_t>(1U, r1 - r0));
      x0 = run.box.x + run.box.w * (static_cast<float>(s0 - r0) / len);
      x1 = run.box.x + run.box.w * (static_cast<float>(s1 - r0) / len);
    } else {
      const float pad_x = (run.role == RunRole::footnote_ref) ? kFootnoteRefPadX : 0.0F;
      const float text_x = run.box.x + pad_x;
      if (s0 > r0) {
        x0 = text_x + (caret_x_fn ? caret_x_fn(run, s0 - r0) : 0.0F);
      } else if (pad_x > 0.0F && sel_start == r0) {
        x0 = text_x;
      }
      if (s1 < r1) {
        x1 = text_x + (caret_x_fn ? caret_x_fn(run, s1 - r0) : run.box.w);
      }
      x0 = std::clamp(x0, run.box.x, run.box.x + run.box.w);
      x1 = std::clamp(x1, run.box.x, run.box.x + run.box.w);
    }
    if (x1 <= x0 + 0.25F) {
      continue;
    }

    const float y0 = run.box.y;
    const float y1 = run.box.y + run.box.h;

    if (!spans.empty()) {
      Span& prev = spans.back();
      const bool plain_contiguous = (prev.sel_end == s0);
      const bool same_visual_line = (y0 < prev.y1 - 1.0F) && (prev.y0 < y1 - 1.0F);
      const bool flows_right = (x0 >= prev.x1 - 2.0F) && (x0 <= prev.x1 + 8.0F);
      if (plain_contiguous && same_visual_line && flows_right) {
        prev.x1 = std::max(prev.x1, x1);
        prev.y0 = std::min(prev.y0, y0);
        prev.y1 = std::max(prev.y1, y1);
        prev.sel_end = s1;
        max_span_h = std::max(max_span_h, prev.y1 - prev.y0);
        continue;
      }
    }

    max_span_h = std::max(max_span_h, y1 - y0);
    spans.push_back(Span{.x0 = x0, .y0 = y0, .x1 = x1, .y1 = y1, .sel_begin = s0, .sel_end = s1});
  }

  if (spans.empty()) {
    return out;
  }

  std::ranges::sort(spans, [](const Span& a, const Span& b) noexcept {
    if (a.y0 != b.y0) {
      return a.y0 < b.y0;
    }
    return a.x0 < b.x0;
  });

  const float max_r = std::max(0.0F, corner_radius);
  out.reserve(spans.size());
  for (std::size_t i = 0U; i < spans.size(); ++i) {
    const Span& cur = spans[i];
    float tl = max_r;
    float tr = max_r;
    float br = max_r;
    float bl = max_r;

    for (std::size_t j = i; j > 0U; --j) {
      const Span& nb = spans[j - 1U];
      if (cur.y0 - nb.y0 > max_span_h + 2.0F) {
        break;
      }
      if (std::abs(nb.y1 - cur.y0) <= 1.5F && nb.x1 > cur.x0 + 0.5F && nb.x0 < cur.x1 - 0.5F) {
        tl = std::min(tl, std::clamp(nb.x0 - cur.x0, 0.0F, max_r));
        tr = std::min(tr, std::clamp(cur.x1 - nb.x1, 0.0F, max_r));
      }
    }

    for (std::size_t j = i + 1U; j < spans.size(); ++j) {
      const Span& nb = spans[j];
      if (nb.y0 - cur.y1 > 1.5F) {
        break;
      }
      if (std::abs(nb.y0 - cur.y1) <= 1.5F && nb.x1 > cur.x0 + 0.5F && nb.x0 < cur.x1 - 0.5F) {
        bl = std::min(bl, std::clamp(nb.x0 - cur.x0, 0.0F, max_r));
        br = std::min(br, std::clamp(cur.x1 - nb.x1, 0.0F, max_r));
      }
    }

    out.push_back(SelectionHighlightRect{
        .rect = Rect{cur.x0, cur.y0, cur.x1 - cur.x0, cur.y1 - cur.y0},
        .tl = tl,
        .tr = tr,
        .br = br,
        .bl = bl,
    });
  }

  return out;
}

}  // namespace orangutan::vkui::md
