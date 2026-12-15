#include "markdown_layout.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <ranges>
#include <utility>

#include "math_layout.hpp"
#include "mermaid_ast.hpp"
#include "mermaid_layout.hpp"
#include "text_shaping.hpp"

namespace orangutan::vkui::md {
namespace {

constexpr float kCodeHeaderH = 34.0F;
constexpr float kCodePadX = 14.0F;
constexpr float kCodePadY = 13.0F;
constexpr float kCodeCardRadius = 10.0F;
constexpr float kQuotePadL = 14.0F;
constexpr float kQuotePadR = 14.0F;
constexpr float kQuotePadY = 10.0F;
constexpr float kTableCellPadX = 14.0F;
constexpr float kTableCellPadY = 9.0F;
constexpr float kTableMinColW = 56.0F;
constexpr float kListItemGap = 6.0F;
constexpr float kMinLayoutWidth = 40.0F;
constexpr std::size_t kCodeCollapseThreshold = 30U;

void emit_card_frame(LaidBlock& out,
                     float w,
                     float h,
                     float radius,
                     const MarkdownStyle& style,
                     Color fill,
                     Color border,
                     bool with_top_highlight = true) {
  if (style.card_shadows && !style.on_accent && style.shadow_color.a > 0.002F) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::shadow,
        .rect = Rect{0.0F, 0.0F, w, h},
        .aux = {6.0F, 1.5F, 0.0F, 0.0F, 0.0F, 0.0F},
        .radius = radius,
        .fill = style.shadow_color,
    });
  }
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect,
      .rect = Rect{0.0F, 0.0F, w, h},
      .radius = radius,
      .fill = fill,
      .border = border,
      .border_w = 1.0F,
  });
  if (with_top_highlight && !style.on_accent && style.top_highlight.a > 0.005F && w > radius * 2.0F + 6.0F) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{radius, 1.0F, std::max(0.0F, w - radius * 2.0F), 1.0F},
        .fill = style.top_highlight,
    });
  }
}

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
        }
      },
      block.value);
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
  Color bg;
  IconKind icon;
};

[[nodiscard]] AlertVisual alert_visual_for(AlertKind kind, const MarkdownStyle& style) noexcept {
  const bool dark_surface = style.text.r > 0.5F && !style.on_accent;
  const float bg_alpha = style.on_accent ? 0.16F : (dark_surface ? 0.14F : 0.09F);
  switch (kind) {
    case AlertKind::note: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.90F) : (dark_surface ? hex(0x60A5FA) : hex(0x2563EB));
      return {.title = "Note", .accent = c, .bg = c.with_alpha(bg_alpha), .icon = IconKind::alert_circle};
    }
    case AlertKind::tip: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.90F) : (dark_surface ? hex(0x34D399) : hex(0x059669));
      return {.title = "Tip", .accent = c, .bg = c.with_alpha(bg_alpha), .icon = IconKind::sparkles};
    }
    case AlertKind::important: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.90F) : (dark_surface ? hex(0xA78BFA) : hex(0x7C3AED));
      return {.title = "Important", .accent = c, .bg = c.with_alpha(bg_alpha), .icon = IconKind::bell};
    }
    case AlertKind::warning: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.90F) : (dark_surface ? hex(0xFBBF24) : hex(0xD97706));
      return {.title = "Warning", .accent = c, .bg = c.with_alpha(bg_alpha), .icon = IconKind::shield};
    }
    case AlertKind::caution: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.90F) : (dark_surface ? hex(0xF87171) : hex(0xDC2626));
      return {.title = "Caution", .accent = c, .bg = c.with_alpha(bg_alpha), .icon = IconKind::alert_circle};
    }
  }
  return {.title = "Note", .accent = style.quote_bar, .bg = style.quote_bg, .icon = IconKind::alert_circle};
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
  std::shared_ptr<math::MathBox> math_box{};
};

struct FlowRun {
  InlineKind kind{InlineKind::text};
  FontStyle style{FontStyle::regular};
  float font_size{type::body};
  std::string text{};
  std::string url{};
  float width{0.0F};
  float pad_x{0.0F};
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
      char32_t cp = 0;
      const std::size_t len = decode_utf8_codepoint(text, chunk_end, cp);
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
      char32_t cp = 0;
      const std::size_t len = decode_utf8_codepoint(text, pos, cp);
      chunk_end = pos + std::max<std::size_t>(1U, len);
      chunk_w = measurer.advance(text.substr(pos, chunk_end - pos), font_size, style);
    }
    atoms.push_back(FlowAtom{
        .kind = kind,
        .style = style,
        .font_size = font_size,
        .text = std::string{text.substr(pos, chunk_end - pos)},
        .url = url,
        .width = chunk_w + pad_x * 2.0F,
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
  const float code_pt = std::min(md_style.code_font_size, font_size * 0.94F);
  const float fn_pt = std::max(type::meta - 1.0F, font_size * 0.78F);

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
          .width = tw + 4.0F,
          .pad_x = 2.0F,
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
      constexpr float kPadX = 5.0F;
      const float tw = measurer.advance(span.text, code_pt, FontStyle::mono);
      if (tw + kPadX * 2.0F <= max_width) {
        atoms.push_back(FlowAtom{
            .kind = InlineKind::inline_code,
            .style = FontStyle::mono,
            .font_size = code_pt,
            .text = span.text,
            .url = span.url,
            .width = tw + kPadX * 2.0F,
            .pad_x = kPadX,
        });
      } else {
        append_broken_chunks(
            measurer, atoms, InlineKind::inline_code, FontStyle::mono, code_pt, span.text, span.url, max_width, kPadX);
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

      char32_t cp = 0;
      const std::size_t len = decode_utf8_codepoint(sv, pos, cp);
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
        });
        pos += len;
        continue;
      }

      const std::size_t word_start = pos;
      while (pos < sv.size()) {
        if (sv[pos] == ' ' || sv[pos] == '\t') {
          break;
        }
        char32_t next_cp = 0;
        const std::size_t next_len = decode_utf8_codepoint(sv, pos, next_cp);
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

void trim_trailing_space(TextMeasurer& measurer, FlowLine& line) {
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
      line.width = std::max(0.0F, line.width - back.width);
      line.runs.pop_back();
      continue;
    }
    if (back.text.size() != orig) {
      const float old_w = back.width;
      back.width = measurer.advance(back.text, back.font_size, back.style);
      line.width = std::max(0.0F, line.width - (old_w - back.width));
    }
    break;
  }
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

  for (const FlowAtom& atom : atoms) {
    if (atom.is_newline) {
      trim_trailing_space(measurer, cur);
      cur.explicit_break = true;
      lines.push_back(std::move(cur));
      cur = FlowLine{};
      cur.height = base_lh;
      continue;
    }
    if (atom.is_space && cur.runs.empty()) {
      continue;
    }
    if (!cur.runs.empty() && cur.width + atom.width > eff_w + 0.25F) {
      trim_trailing_space(measurer, cur);
      lines.push_back(std::move(cur));
      cur = FlowLine{};
      cur.height = base_lh;
      if (atom.is_space) {
        continue;
      }
    }
    push_atom_to_line(cur, atom, base_lh, base_baseline);
  }

  trim_trailing_space(measurer, cur);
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
  const float code_pt = std::min(md_style.code_font_size, font_size * 0.94F);
  const float fn_pt = std::max(type::meta - 1.0F, font_size * 0.78F);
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
      cur_w += measurer.advance("[" + span.text + "]", fn_pt, FontStyle::semibold) + 4.0F;
      continue;
    }
    if (span.kind == InlineKind::math_inline) {
      cur_w += math::layout_math(span.text, font_size * 1.07F, false, measurer).body.width + 4.0F;
      continue;
    }

    if (span.kind == InlineKind::inline_code) {
      cur_w += measurer.advance(span.text, code_pt, FontStyle::mono) + 10.0F;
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
                             std::uint8_t scroll_group = 0U) {
  const std::vector<FlowLine> lines = layout_inlines(measurer, spans, md_style, font_size, base_style, max_width);
  if (lines.empty()) {
    return MarkdownMetrics{};
  }

  const FontMetrics base_m = measurer.metrics(font_size, base_style);
  const float base_lh = std::max(base_m.line_height, font_size * 1.56F);
  const float code_pt = std::min(md_style.code_font_size, font_size * 0.94F);
  const FontMetrics code_m = measurer.metrics(code_pt, FontStyle::mono);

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
        const float chip_h = std::max(code_m.ascent + code_m.descent + 2.0F, run.font_size * 1.38F);
        const float chip_y = baseline_y - code_m.baseline_offset_for_center(chip_h);
        const Color chip_bg = md_style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.16F} : md_style.inline_code_bg;
        const Color chip_fg = md_style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.96F} : md_style.inline_code_fg;
        out.runs.push_back(LaidRun{
            .box = Rect{rx, chip_y, run.width, chip_h},
            .baseline = baseline_y,
            .pt = run.font_size,
            .font = run.style,
            .role = RunRole::inline_code,
            .color = chip_fg,
            .bg = chip_bg,
            .border = md_style.inline_code_border,
            .text = run.text,
            .plain_begin = p_begin,
            .plain_end = p_end,
            .selectable = true,
            .scroll_group = scroll_group,
        });
      } else if (run.kind == InlineKind::footnote_ref) {
        const float chip_h = run.font_size * 1.36F;
        const float sup_y = cur_y + std::max(0.0F, (line.height - chip_h) * 0.18F);
        const float sup_baseline = sup_y + measurer.metrics(run.font_size, run.style).baseline_offset_for_center(chip_h);
        const Rect chip_rect{rx, sup_y, run.width, chip_h};
        out.runs.push_back(LaidRun{
            .box = chip_rect,
            .baseline = sup_baseline,
            .pt = run.font_size,
            .font = run.style,
            .role = RunRole::footnote_ref,
            .color = md_style.link,
            .bg = md_style.link.with_alpha(md_style.on_accent ? 0.20F : 0.11F),
            .border = md_style.link.with_alpha(md_style.on_accent ? 0.36F : 0.26F),
            .text = run.text,
            .url = run.url,
            .plain_begin = p_begin,
            .plain_end = p_end,
            .selectable = true,
            .scroll_group = scroll_group,
        });
        out.actions.push_back(LaidAction{
            .kind = LaidAction::Kind::jump_footnote,
            .rect = chip_rect,
            .payload = run.url,
            .label = run.text,
            .scroll_group = scroll_group,
        });
      } else if (run.kind == InlineKind::link) {
        const Rect link_rect{rx, cur_y + 1.0F, run.width, line.height - 2.0F};
        out.runs.push_back(LaidRun{
            .box = link_rect,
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
          out.actions.push_back(LaidAction{
              .kind = LaidAction::Kind::open_url,
              .rect = link_rect,
              .payload = run.url,
              .label = run.text,
              .scroll_group = scroll_group,
          });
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
    if (is_diff && !src_line.tokens.empty() && !src_line.tokens.front().text.empty()) {
      const char c0 = src_line.tokens.front().text.front();
      if (c0 == '+' && !src_line.tokens.front().text.starts_with("+++")) {
        sign = '+';
      } else if (c0 == '-' && !src_line.tokens.front().text.starts_with("---")) {
        sign = '-';
      }
    }

    VisualCodeLine cur{.source_line_1based = line_idx + 1U, .diff_sign = sign};
    float cur_w = 0.0F;

    if (src_line.tokens.empty()) {
      out.push_back(std::move(cur));
      continue;
    }

    for (const CodeToken& tok : src_line.tokens) {
      std::string expanded;
      expanded.reserve(tok.text.size());
      for (const char c : tok.text) {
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
          char32_t cp = 0;
          const std::size_t len = decode_utf8_codepoint(expanded, end, cp);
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
          char32_t cp = 0;
          const std::size_t len = decode_utf8_codepoint(expanded, pos, cp);
          end = pos + std::max<std::size_t>(1U, len);
          chunk_w = measurer.advance(std::string_view{expanded}.substr(pos, end - pos), pt, FontStyle::mono);
        }
        cur.tokens.push_back(
            VisualCodeToken{.kind = tok.kind, .text = expanded.substr(pos, end - pos), .width = chunk_w});
        cur_w += chunk_w;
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

[[nodiscard]] std::string format_table_tsv(const Table& table) {
  std::string out;
  auto append_row = [&out](const std::vector<TableCell>& cells) {
    for (std::size_t c = 0; c < cells.size(); ++c) {
      if (c > 0) {
        out.push_back('\t');
      }
      out.append(plain_text(cells[c]));
    }
  };
  append_row(table.headers);
  for (const auto& row : table.rows) {
    out.push_back('\n');
    append_row(row);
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
                                              int list_depth) {
  LaidBlock combined{};
  float cur_y = 0.0F;
  float max_w = 0.0F;
  for (std::size_t i = 0; i < blocks.size(); ++i) {
    if (i > 0) {
      const bool both_para = blocks[i - 1].is<Paragraph>() && blocks[i].is<Paragraph>();
      cur_y += both_para ? style.paragraph_spacing : style.block_spacing;
    }
    const BlockLayoutCtx child_ctx{
        .is_first_block = (i == 0),
        .list_depth = list_depth,
        .code_expanded = true,
        .mermaid_show_source = false,
        .allow_hscroll = false,
        .allow_toggles = false,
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

  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::semibold);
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

  const float body_h = kCodePadY * 2.0F + std::max(1.0F, static_cast<float>(tail_lines.size())) * line_h + 6.0F;
  const float total_h = kCodeHeaderH + body_h;

  emit_card_frame(out, eff_w, total_h, kCodeCardRadius, style, style.code_bg, style.code_border, false);
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect_radii,
      .rect = Rect{1.0F, 1.0F, std::max(0.0F, eff_w - 2.0F), kCodeHeaderH - 1.0F},
      .aux = {kCodeCardRadius - 1.0F, kCodeCardRadius - 1.0F, 0.0F, 0.0F, 0.0F, 0.0F},
      .fill = style.code_header,
  });
  if (!style.on_accent && style.top_highlight.a > 0.005F && eff_w > kCodeCardRadius * 2.0F + 6.0F) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{kCodeCardRadius, 1.0F, std::max(0.0F, eff_w - kCodeCardRadius * 2.0F), 1.0F},
        .fill = style.top_highlight,
    });
  }
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::divider,
      .rect = Rect{1.0F, kCodeHeaderH - 1.0F, std::max(0.0F, eff_w - 2.0F), 1.0F},
      .fill = style.code_border,
  });
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::math_shimmer,
      .rect = Rect{1.0F, kCodeHeaderH, std::max(0.0F, eff_w - 2.0F), 2.0F},
      .radius = 1.0F,
      .fill = style.quote_bar,
  });

  const std::string_view badge = "mermaid · streaming…";
  out.runs.push_back(LaidRun{
      .box = Rect{14.0F, 0.0F, measurer.advance(badge, type::meta, FontStyle::semibold), kCodeHeaderH},
      .baseline = lm.baseline_offset_for_center(kCodeHeaderH),
      .pt = type::meta,
      .font = FontStyle::semibold,
      .role = RunRole::marker,
      .color = style.muted,
      .text = std::string{badge},
      .selectable = false,
  });

  const float max_line_w = std::max(40.0F, eff_w - kCodePadX * 2.0F);
  float ly = kCodeHeaderH + kCodePadY + 3.0F;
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

  const bool dark_surface = style.code_bg.r < 0.5F;
  const mermaid::DiagramPalette pal =
      mermaid::DiagramPalette::for_theme(dark_surface, style.on_accent, style.quote_bar, style.code_bg);
  const mermaid::DiagramScene scene = mermaid::layout_mermaid(diag, pal, measurer, eff_w);

  const float body_h = std::max(64.0F, scene.height);
  const float total_h = kCodeHeaderH + body_h;
  const bool scene_wider = scene.width > eff_w + 0.5F;
  const bool overflows = allow_hscroll && scene_wider;
  const std::uint8_t sg = overflows ? 1U : 0U;
  const float dx = scene_wider ? 0.0F : std::max(0.0F, (eff_w - scene.width) * 0.5F);
  const float dy = kCodeHeaderH;

  // Card frame & crisp top-only rounded header bar
  emit_card_frame(out, eff_w, total_h, kCodeCardRadius, style, style.code_bg, style.code_border, false);
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect_radii,
      .rect = Rect{1.0F, 1.0F, std::max(0.0F, eff_w - 2.0F), kCodeHeaderH - 1.0F},
      .aux = {kCodeCardRadius - 1.0F, kCodeCardRadius - 1.0F, 0.0F, 0.0F, 0.0F, 0.0F},
      .fill = style.code_header,
  });
  if (!style.on_accent && style.top_highlight.a > 0.005F && eff_w > kCodeCardRadius * 2.0F + 6.0F) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{kCodeCardRadius, 1.0F, std::max(0.0F, eff_w - kCodeCardRadius * 2.0F), 1.0F},
        .fill = style.top_highlight,
    });
  }
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::divider,
      .rect = Rect{1.0F, kCodeHeaderH - 1.0F, std::max(0.0F, eff_w - 2.0F), 1.0F},
      .fill = style.code_border,
  });

  // Header badge (`mermaid · flowchart`, `mermaid · sequence`, `mermaid · state`)
  const std::string_view badge = mermaid::diagram_badge(diag.kind);
  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::semibold);
  out.runs.push_back(LaidRun{
      .box = Rect{14.0F, 0.0F, measurer.advance(badge, type::meta, FontStyle::semibold), kCodeHeaderH},
      .baseline = lm.baseline_offset_for_center(kCodeHeaderH),
      .pt = type::meta,
      .font = FontStyle::semibold,
      .role = RunRole::marker,
      .color = style.muted,
      .text = std::string{badge},
      .selectable = false,
  });

  // Header buttons: `Source` toggle (top-level only) + `Copy`
  const float btn_y = (kCodeHeaderH - 22.0F) * 0.5F;
  if (allow_toggles) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_mermaid_source,
        .rect = Rect{std::max(8.0F, eff_w - 134.0F), btn_y, 60.0F, 22.0F},
        .label = "Source",
    });
  }
  out.actions.push_back(LaidAction{
      .kind = LaidAction::Kind::copy_code,
      .rect = Rect{std::max(8.0F, eff_w - 68.0F), btn_y, 60.0F, 22.0F},
      .payload = block.code,
      .label = "Copy",
  });

  // Convert vector primitives into LaidDecor in exact back-to-front order.
  out.decor.reserve(out.decor.size() + scene.primitives.size());
  for (const auto& p : scene.primitives) {
    LaidDecor d{
        .rect = p.rect.translated(dx, dy),
        .aux = p.aux,
        .radius = p.radius,
        .fill = p.fill,
        .border = p.border,
        .border_w = p.border_w,
        .scroll_group = sg,
    };
    switch (p.kind) {
      case mermaid::DiagramPrimitive::Kind::rect:
        d.kind = LaidDecor::Kind::rect;
        break;
      case mermaid::DiagramPrimitive::Kind::circle:
        d.kind = LaidDecor::Kind::circle;
        break;
      case mermaid::DiagramPrimitive::Kind::line:
        d.kind = LaidDecor::Kind::line;
        break;
      case mermaid::DiagramPrimitive::Kind::dashed_line:
        d.kind = LaidDecor::Kind::dashed_line;
        break;
      case mermaid::DiagramPrimitive::Kind::triangle:
        d.kind = LaidDecor::Kind::triangle;
        break;
      case mermaid::DiagramPrimitive::Kind::arc:
        d.kind = LaidDecor::Kind::arc;
        break;
    }
    out.decor.push_back(d);
  }

  // Convert text labels into non-selectable runs drawn cleanly above primitives.
  out.runs.reserve(out.runs.size() + scene.labels.size() + 1U);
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
        .box = Rect{1.0F, dy, std::max(16.0F, eff_w - 2.0F), body_h},
        .baseline = dy + body_h * 0.5F,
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
  out.height = total_h;
  out.scroll_viewport_w = eff_w;
  out.scroll_content_w = overflows ? scene.width : eff_w;
  out.scroll_clip_top = kCodeHeaderH;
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

  LaidBlock out{};
  out.is_streaming_code = !block.closed;

  const FontMetrics cm = measurer.metrics(style.code_font_size, FontStyle::mono);
  const float line_h = std::max(cm.line_height, style.code_font_size * 1.54F);

  const std::size_t src_line_count = std::max<std::size_t>(1U, block.lines.size());
  float gutter_w = 0.0F;
  if (style.code_line_numbers) {
    const std::string widest = std::to_string(src_line_count);
    gutter_w = std::max(28.0F, measurer.advance(widest, type::meta, FontStyle::mono) + 18.0F);
  }

  const float inner_w = std::max(kMinLayoutWidth, eff_w - kCodePadX * 2.0F - gutter_w);
  const std::vector<VisualCodeLine> vlines = wrap_code_block(measurer, block, style, inner_w);

  const bool should_collapse =
      style.collapse_long_code && bctx.allow_toggles && !bctx.code_expanded && block.closed &&
      vlines.size() > kCodeCollapseThreshold;
  const std::size_t visible_count = should_collapse ? kCodeCollapseThreshold : vlines.size();
  const float footer_h = should_collapse ? 34.0F : 0.0F;
  const float body_h = kCodePadY * 2.0F + static_cast<float>(visible_count) * line_h + footer_h;
  const float total_h = kCodeHeaderH + body_h;
  const bool dark_surface = style.code_bg.r < 0.5F;

  // Card background & crisp top-only rounded header bar
  emit_card_frame(out, eff_w, total_h, kCodeCardRadius, style, style.code_bg, style.code_border, false);
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect_radii,
      .rect = Rect{1.0F, 1.0F, std::max(0.0F, eff_w - 2.0F), kCodeHeaderH - 1.0F},
      .aux = {kCodeCardRadius - 1.0F, kCodeCardRadius - 1.0F, 0.0F, 0.0F, 0.0F, 0.0F},
      .fill = style.code_header,
  });
  if (!style.on_accent && style.top_highlight.a > 0.005F && eff_w > kCodeCardRadius * 2.0F + 6.0F) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{kCodeCardRadius, 1.0F, std::max(0.0F, eff_w - kCodeCardRadius * 2.0F), 1.0F},
        .fill = style.top_highlight,
    });
  }
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::divider,
      .rect = Rect{1.0F, kCodeHeaderH - 1.0F, std::max(0.0F, eff_w - 2.0F), 1.0F},
      .fill = style.code_border,
  });

  // Subtle line-number gutter well & hairline separator
  if (style.code_line_numbers && !style.on_accent) {
    const float gutter_right = kCodePadX + gutter_w - 8.0F;
    const float gutter_h = std::max(0.0F, total_h - kCodeHeaderH - footer_h - 1.0F);
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::rect_radii,
        .rect = Rect{1.0F, kCodeHeaderH, std::max(0.0F, gutter_right - 1.0F), gutter_h},
        .aux = {0.0F, 0.0F, 0.0F, should_collapse ? 0.0F : (kCodeCardRadius - 1.0F), 0.0F, 0.0F},
        .fill = style.code_header.with_alpha(dark_surface ? 0.42F : 0.48F),
    });
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::vdivider,
        .rect = Rect{gutter_right, kCodeHeaderH, 1.0F, gutter_h},
        .fill = style.code_border.with_alpha(0.65F),
    });
  }

  // Language label (runs[0] so streaming pulse dot anchors cleanly beside it)
  const std::string lang_label = block.language.empty()
                                     ? std::string{"code"}
                                     : ((block.language == "mermaid" || block.language == "Mermaid")
                                            ? std::string{"mermaid · diagram"}
                                            : block.language);
  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::semibold);
  const float lang_w = measurer.advance(lang_label, type::meta, FontStyle::semibold);
  out.runs.push_back(LaidRun{
      .box = Rect{14.0F, 0.0F, lang_w, kCodeHeaderH},
      .baseline = lm.baseline_offset_for_center(kCodeHeaderH),
      .pt = type::meta,
      .font = FontStyle::semibold,
      .role = RunRole::marker,
      .color = style.on_accent ? style.text : lerp_color(style.muted, style.text, 0.35F),
      .text = lang_label,
      .selectable = false,
  });

  // Quiet line count metadata beside language badge when closed and spacious
  if (block.closed && eff_w >= 280.0F) {
    const std::string lines_meta =
        src_line_count == 1U ? std::string{"· 1 line"} : std::format("· {} lines", src_line_count);
    const float meta_w = measurer.advance(lines_meta, type::meta, FontStyle::regular);
    const float meta_x = 14.0F + lang_w + 6.0F;
    if (meta_x + meta_w < eff_w - 142.0F) {
      out.runs.push_back(LaidRun{
          .box = Rect{meta_x, 0.0F, meta_w, kCodeHeaderH},
          .baseline = lm.baseline_offset_for_center(kCodeHeaderH),
          .pt = type::meta,
          .font = FontStyle::regular,
          .role = RunRole::marker,
          .color = style.muted.with_alpha(0.76F),
          .text = lines_meta,
          .selectable = false,
      });
    }
  }

  // Copy button action in header (plus Diagram toggle for Mermaid source view, or Collapse for expanded long blocks)
  const float hdr_btn_y = (kCodeHeaderH - 22.0F) * 0.5F;
  out.actions.push_back(LaidAction{
      .kind = LaidAction::Kind::copy_code,
      .rect = Rect{eff_w - 68.0F, hdr_btn_y, 60.0F, 22.0F},
      .payload = block.code,
      .label = "Copy",
  });
  if (bctx.allow_toggles && valid_mermaid_source_view) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_mermaid_source,
        .rect = Rect{std::max(8.0F, eff_w - 138.0F), hdr_btn_y, 66.0F, 22.0F},
        .label = "Diagram",
    });
  } else if (style.collapse_long_code && bctx.allow_toggles && bctx.code_expanded && block.closed &&
             vlines.size() > kCodeCollapseThreshold) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_code_collapse,
        .rect = Rect{eff_w - 138.0F, hdr_btn_y, 66.0F, 22.0F},
        .label = "Collapse",
    });
  }

  const float code_origin_x = kCodePadX + gutter_w;
  const Color diff_add_bg = dark_surface ? hex(0x10B981, 0.14F) : hex(0x10B981, 0.11F);
  const Color diff_del_bg = dark_surface ? hex(0xEF4444, 0.15F) : hex(0xEF4444, 0.11F);
  const FontMetrics num_m = measurer.metrics(type::meta, FontStyle::mono);

  float line_y = kCodeHeaderH + kCodePadY;
  for (std::size_t vi = 0U; vi < visible_count; ++vi) {
    const VisualCodeLine& vline = vlines[vi];
    if (vi > 0U && vline.source_line_1based > 0U) {
      out.plain.push_back('\n');
    }
    if (vline.diff_sign == '+') {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{1.0F, line_y, std::max(0.0F, eff_w - 2.0F), line_h},
          .fill = diff_add_bg,
      });
    } else if (vline.diff_sign == '-') {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{1.0F, line_y, std::max(0.0F, eff_w - 2.0F), line_h},
          .fill = diff_del_bg,
      });
    }

    if (style.code_line_numbers && vline.source_line_1based > 0U) {
      const std::string num_str = std::to_string(vline.source_line_1based);
      const float nw = measurer.advance(num_str, type::meta, FontStyle::mono);
      out.runs.push_back(LaidRun{
          .box = Rect{kCodePadX + gutter_w - 16.0F - nw, line_y, nw, line_h},
          .baseline = line_y + num_m.baseline_offset_for_center(line_h),
          .pt = type::meta,
          .font = FontStyle::mono,
          .role = RunRole::code_line_num,
          .color = style.muted.with_alpha(0.58F),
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
    const Rect fade_rect{1.0F, line_y - line_h * 1.4F, std::max(0.0F, eff_w - 2.0F), line_h * 1.4F};
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::code_fade,
        .rect = fade_rect,
        .fill = style.code_bg,
    });
    const Rect btn_rect{1.0F, total_h - footer_h, std::max(0.0F, eff_w - 2.0F), footer_h - 1.0F};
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

[[nodiscard]] LaidBlock
layout_table(const Table& table, const MarkdownStyle& style, float eff_w, TextMeasurer& measurer, bool allow_hscroll) {
  LaidBlock out{};
  if (table.headers.empty()) {
    return out;
  }
  const std::size_t cols = table.headers.size();
  const float cell_pt = std::max(type::meta, style.base_font_size * 0.94F);
  const float min_row_h = measurer.metrics(cell_pt, FontStyle::regular).line_height + kTableCellPadY * 2.0F;

  std::vector<float> min_ws(cols, kTableMinColW);
  std::vector<float> max_ws(cols, kTableMinColW);
  std::vector<bool> numeric_cols(cols, false);

  for (std::size_t c = 0; c < cols; ++c) {
    numeric_cols[c] = style.upgraded_tables && is_numeric_column(table, c);
    const float h_max = measure_inlines_unwrapped(measurer, table.headers[c], style, cell_pt, FontStyle::semibold);
    const float h_min = measure_inlines_min_word(measurer, table.headers[c], style, cell_pt, FontStyle::semibold);
    max_ws[c] = std::max(max_ws[c], h_max + kTableCellPadX * 2.0F);
    // Keep concise headers (including CJK titles) on a single crisp line when possible.
    const float header_floor = std::min(h_max + kTableCellPadX * 2.0F, 120.0F);
    min_ws[c] = std::max({min_ws[c], header_floor, std::min(h_min + kTableCellPadX * 2.0F, 160.0F)});
    for (const TableRow& row : table.rows) {
      if (c < row.size()) {
        const float r_max = measure_inlines_unwrapped(measurer, row[c], style, cell_pt, FontStyle::regular);
        const float r_min = measure_inlines_min_word(measurer, row[c], style, cell_pt, FontStyle::regular);
        max_ws[c] = std::max(max_ws[c], r_max + kTableCellPadX * 2.0F);
        min_ws[c] = std::max(min_ws[c], std::min(r_min + kTableCellPadX * 2.0F, 160.0F));
      }
    }
  }

  const std::vector<float> col_ws =
      compute_auto_table_widths(min_ws, max_ws, eff_w, style.upgraded_tables && allow_hscroll);
  float total_table_w = 0.0F;
  for (const float w : col_ws) {
    total_table_w += w;
  }
  const float viewport_w = allow_hscroll ? std::min(total_table_w, eff_w) : total_table_w;
  const std::uint8_t sg = (allow_hscroll && total_table_w > viewport_w + 0.5F) ? 1U : 0U;

  // Build rows in a single pass: lay out each cell into a temporary block, find max height, then emit shifted.
  struct RowScratch {
    std::vector<LaidBlock> cells;
    float height{0.0F};
  };

  auto build_row = [&](const std::vector<TableCell>& cells, FontStyle fstyle, bool is_header) -> RowScratch {
    RowScratch rs{};
    rs.cells.reserve(cols);
    float max_h = min_row_h;
    for (std::size_t c = 0; c < cols; ++c) {
      LaidBlock cell_blk{};
      ColumnAlign al = c < table.alignments.size() ? table.alignments[c] : ColumnAlign::left;
      if (numeric_cols[c] && al == ColumnAlign::left) {
        al = ColumnAlign::right;
      }
      const float cell_w = std::max(16.0F, col_ws[c] - kTableCellPadX * 2.0F);
      if (c < cells.size()) {
        const auto m = emit_inlines(
            cell_blk, measurer, cells[c], style, 0.0F, 0.0F, cell_w, cell_pt, fstyle, al, sg);
        max_h = std::max(max_h, m.height + kTableCellPadY * 2.0F);
      }
      cell_blk.width = col_ws[c];
      cell_blk.height = max_h;
      static_cast<void>(is_header);
      rs.cells.push_back(std::move(cell_blk));
    }
    rs.height = max_h;
    return rs;
  };

  const RowScratch header_row = build_row(table.headers, FontStyle::semibold, true);
  std::vector<RowScratch> body_rows;
  body_rows.reserve(table.rows.size());
  for (const TableRow& row : table.rows) {
    body_rows.push_back(build_row(row, FontStyle::regular, false));
  }

  float total_h = header_row.height;
  for (const auto& br : body_rows) {
    total_h += br.height;
  }

  // Card frame, crisp top-only rounded header fill, subtle zebra striping, and refined horizontal hairlines.
  constexpr float kTableRadius = 10.0F;
  emit_card_frame(out,
                  viewport_w,
                  total_h,
                  kTableRadius,
                  style,
                  style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.06F} : style.code_bg,
                  style.table_border,
                  false);
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect_radii,
      .rect = Rect{1.0F, 1.0F, std::max(0.0F, total_table_w - 2.0F), header_row.height - 1.0F},
      .aux = {kTableRadius - 1.0F, kTableRadius - 1.0F, 0.0F, 0.0F, 0.0F, 0.0F},
      .fill = style.table_header_bg,
      .scroll_group = sg,
  });
  if (!style.on_accent && style.top_highlight.a > 0.005F && viewport_w > kTableRadius * 2.0F + 6.0F) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{kTableRadius, 1.0F, std::max(0.0F, viewport_w - kTableRadius * 2.0F), 1.0F},
        .fill = style.top_highlight,
    });
  }

  if (!style.upgraded_tables) {
    float vx = 0.0F;
    for (std::size_t c = 0; c + 1 < cols; ++c) {
      vx += col_ws[c];
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{vx, 1.0F, 1.0F, std::max(0.0F, total_h - 2.0F)},
          .fill = style.table_border.with_alpha(0.65F),
          .scroll_group = sg,
      });
    }
  }

  auto emit_row_scratch = [&](const RowScratch& rs, float row_y, bool is_first_row) {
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
      const float dx = cx + kTableCellPadX;
      const float dy = row_y + kTableCellPadY;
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
      cx += col_ws[c];
    }
  };

  float cur_y = 0.0F;
  emit_row_scratch(header_row, cur_y, true);
  cur_y += header_row.height;

  for (std::size_t r = 0; r < body_rows.size(); ++r) {
    const bool is_last_row = (r + 1U == body_rows.size());
    if (style.upgraded_tables && (r % 2U == 1U) && style.table_stripe_bg.a > 0.002F) {
      const float stripe_h = is_last_row ? std::max(0.0F, body_rows[r].height - 1.0F) : body_rows[r].height;
      out.decor.push_back(LaidDecor{
          .kind = is_last_row ? LaidDecor::Kind::rect_radii : LaidDecor::Kind::rect,
          .rect = Rect{1.0F, cur_y, std::max(0.0F, total_table_w - 2.0F), stripe_h},
          .aux = {0.0F, 0.0F, is_last_row ? (kTableRadius - 1.0F) : 0.0F, is_last_row ? (kTableRadius - 1.0F) : 0.0F, 0.0F, 0.0F},
          .fill = style.table_stripe_bg,
          .scroll_group = sg,
      });
    }
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{1.0F, cur_y, std::max(0.0F, total_table_w - 2.0F), 1.0F},
        .fill = style.table_border.with_alpha(r == 0 ? 1.0F : 0.58F),
        .scroll_group = sg,
    });
    emit_row_scratch(body_rows[r], cur_y, false);
    cur_y += body_rows[r].height;
  }

  if (style.upgraded_tables) {
    const float btn_h = 20.0F;
    const float btn_y = std::max(2.0F, (header_row.height - btn_h) * 0.5F);
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_table_md,
        .rect = Rect{viewport_w - 86.0F, btn_y, 38.0F, btn_h},
        .payload = format_table_markdown(table),
        .label = "MD",
    });
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_table_tsv,
        .rect = Rect{viewport_w - 44.0F, btn_y, 40.0F, btn_h},
        .payload = format_table_tsv(table),
        .label = "TSV",
    });
  }

  out.width = viewport_w;
  out.height = total_h;
  out.scroll_content_w = total_table_w;
  out.scroll_viewport_w = viewport_w;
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
          float rule_pad = 0.0F;
          FontStyle hstyle = FontStyle::bold;
          MarkdownStyle h_md = style;
          const bool draw_rule = style.heading_rules && !style.on_accent && style.base_font_size >= 13.0F;
          switch (node.level) {
            case 1:
              scale = 1.56F;
              top_pad = is_first_block ? 0.0F : 14.0F;
              rule_pad = draw_rule ? 8.0F : 0.0F;
              break;
            case 2:
              scale = 1.30F;
              top_pad = is_first_block ? 0.0F : 12.0F;
              rule_pad = draw_rule ? 7.0F : 0.0F;
              break;
            case 3:
              scale = 1.14F;
              top_pad = is_first_block ? 0.0F : 8.0F;
              hstyle = FontStyle::semibold;
              break;
            case 4:
              scale = 1.04F;
              top_pad = is_first_block ? 0.0F : 4.0F;
              hstyle = FontStyle::semibold;
              break;
            default:
              scale = 0.96F;
              top_pad = is_first_block ? 0.0F : 3.0F;
              hstyle = FontStyle::semibold;
              if (!style.on_accent) {
                h_md.text = lerp_color(style.text, style.muted, 0.35F);
              }
              break;
          }
          LaidBlock out{};
          const float pt = style.base_font_size * scale;
          const auto m = emit_inlines(out, measurer, node.spans, h_md, 0.0F, top_pad, eff_w, pt, hstyle);
          if (rule_pad > 0.0F) {
            const float rule_y = top_pad + m.height + rule_pad - 2.0F;
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::divider,
                .rect = Rect{0.0F, rule_y, eff_w, 1.0F},
                .fill = style.rule_color.with_alpha(node.level == 1 ? 0.85F : 0.58F),
            });
            out.width = std::max(m.width, std::min(eff_w, m.width + 24.0F));
            out.height = top_pad + m.height + rule_pad;
          } else {
            out.width = m.width;
            out.height = top_pad + m.height;
          }
          return out;
        } else if constexpr (std::is_same_v<T, Paragraph>) {
          LaidBlock out{};
          out.is_paragraph = true;
          const auto m =
              emit_inlines(out, measurer, node.spans, style, 0.0F, 0.0F, eff_w, style.base_font_size, FontStyle::regular);
          out.width = m.width;
          out.height = m.height;
          return out;
        } else if constexpr (std::is_same_v<T, CodeBlock>) {
          return layout_code_block(node, style, eff_w, measurer, bctx);
        } else if constexpr (std::is_same_v<T, Blockquote>) {
          LaidBlock out{};
          const float inner_w = std::max(kMinLayoutWidth, eff_w - kQuotePadL - kQuotePadR);
          const float min_h = measurer.metrics(style.base_font_size, FontStyle::regular).line_height;

          if (node.alert.has_value()) {
            const AlertVisual av = alert_visual_for(*node.alert, style);
            const float title_h = 20.0F;
            const LaidBlock children = layout_block_sequence(node.blocks, style, inner_w, measurer, list_depth);
            const float total_h =
                kQuotePadY * 2.0F + title_h + (children.height > 0.0F ? (6.0F + children.height) : 0.0F);
            emit_card_frame(out, eff_w, total_h, 9.0F, style, av.bg, av.accent.with_alpha(0.24F), false);
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::icon,
                .rect = Rect{kQuotePadL, kQuotePadY + 3.0F, 14.0F, 14.0F},
                .fill = av.accent,
                .icon = av.icon,
            });
            const FontMetrics tm = measurer.metrics(type::label, FontStyle::semibold);
            const float tw = measurer.advance(av.title, type::label, FontStyle::semibold);
            out.runs.push_back(LaidRun{
                .box = Rect{kQuotePadL + 20.0F, kQuotePadY, tw, title_h},
                .baseline = kQuotePadY + tm.baseline_offset_for_center(title_h),
                .pt = type::label,
                .font = FontStyle::semibold,
                .role = RunRole::alert_title,
                .color = av.accent,
                .text = std::string{av.title},
                .selectable = false,
            });
            merge_child_block(out, children, kQuotePadL, kQuotePadY + title_h + 6.0F);
            out.width = eff_w;
            out.height = total_h;
            return out;
          }

          MarkdownStyle qstyle = style;
          qstyle.text = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.88F} : lerp_color(style.text, style.muted, 0.28F);
          const LaidBlock children = layout_block_sequence(node.blocks, qstyle, inner_w, measurer, list_depth);
          const float total_h = std::max(children.height, min_h) + kQuotePadY * 2.0F;

          out.decor.push_back(LaidDecor{
              .kind = LaidDecor::Kind::rect,
              .rect = Rect{0.0F, 0.0F, eff_w, total_h},
              .radius = 9.0F,
              .fill = style.quote_bg,
              .border = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.16F} : style.code_border.with_alpha(0.75F),
              .border_w = 1.0F,
          });
          merge_child_block(out, children, kQuotePadL, kQuotePadY);
          out.width = eff_w;
          out.height = total_h;
          return out;
        } else if constexpr (std::is_same_v<T, List>) {
          LaidBlock out{};
          const FontMetrics fm = measurer.metrics(style.base_font_size, FontStyle::regular);
          const float first_line_lh = std::max(fm.line_height, style.base_font_size * 1.56F);
          const Color marker_col = style.bullet_accent.a > 0.01F ? style.bullet_accent : style.muted;

          float indent = style.list_indent;
          if (node.ordered) {
            const int max_num = node.start_index + std::max(0, static_cast<int>(node.items.size()) - 1);
            const std::string widest_num = std::format("{}.", max_num);
            const float num_w = measurer.advance(widest_num, style.base_font_size, FontStyle::semibold);
            indent = std::max(indent, num_w + 10.0F);
          } else if (std::ranges::any_of(node.items, [](const ListItem& it) { return it.checked.has_value(); })) {
            indent = std::max(indent, 24.0F);
          }

          const float content_w = std::max(kMinLayoutWidth, eff_w - indent);
          float cur_y = 0.0F;
          float max_w = 0.0F;

          for (std::size_t idx = 0; idx < node.items.size(); ++idx) {
            if (idx > 0) {
              cur_y += kListItemGap;
              if (!out.plain.empty() && out.plain.back() != '\n') {
                out.plain.push_back('\n');
              }
            }
            const ListItem& item = node.items[idx];
            if (item.checked.has_value()) {
              constexpr float kBox = 14.5F;
              out.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::checkbox,
                  .rect = Rect{1.0F, cur_y + (first_line_lh - kBox) * 0.5F, kBox, kBox},
                  .radius = 4.5F,
                  .fill = *item.checked ? style.checkbox_checked_bg
                                        : (style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.08F} : style.code_bg),
                  .border = *item.checked ? style.checkbox_checked_fg : style.checkbox_border,
                  .border_w = 1.4F,
                  .checked = *item.checked,
              });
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

            float item_h = 0.0F;
            if (!item.spans.empty()) {
              const auto lead_m = emit_inlines(
                  out, measurer, item.spans, style, indent, cur_y, content_w, style.base_font_size, FontStyle::regular);
              item_h += lead_m.height;
              max_w = std::max(max_w, indent + lead_m.width);
            }
            if (!item.children.empty()) {
              if (item_h > 0.0F) {
                item_h += kListItemGap;
              }
              const LaidBlock child_blk =
                  layout_block_sequence(item.children, style, content_w, measurer, list_depth + 1);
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
          return layout_table(node, style, eff_w, measurer, bctx.allow_hscroll);
        } else if constexpr (std::is_same_v<T, ThematicBreak>) {
          LaidBlock out{};
          out.decor.push_back(LaidDecor{
              .kind = LaidDecor::Kind::divider,
              .rect = Rect{0.0F, 9.5F, eff_w, 1.0F},
              .fill = style.rule_color.with_alpha(0.75F),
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
          const LaidBlock body =
              layout_block_sequence(node.blocks, fstyle, std::max(kMinLayoutWidth, eff_w - pw), measurer, list_depth);
          merge_child_block(out, body, pw, 0.0F);
          out.width = pw + body.width;
          out.height = std::max(lh, body.height);
          return out;
        } else if constexpr (std::is_same_v<T, MathBlock>) {
          LaidBlock out{};
          out.plain = node.tex;
          const auto plain_len = static_cast<std::uint32_t>(out.plain.size());

          // Unclosed streaming `$$` / `\[` block: render a calm shimmer placeholder with live raw TeX.
          if (!node.closed) {
            constexpr float kPadX = 14.0F;
            constexpr float kPadY = 10.0F;
            const float pt = style.code_font_size;
            const FontMetrics fm = measurer.metrics(pt, FontStyle::mono);
            const float lh = std::max(fm.line_height, pt * 1.48F);
            const std::string_view label = "Math · streaming…";
            const FontMetrics lm = measurer.metrics(type::meta, FontStyle::semibold);
            const float header_h = 22.0F;
            const float body_h = node.tex.empty() ? 18.0F : (lh + 4.0F);
            const float total_h = kPadY * 2.0F + header_h + body_h;

            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::rect,
                .rect = Rect{0.0F, 0.0F, eff_w, total_h},
                .radius = 8.0F,
                .fill = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.08F} : style.code_bg,
                .border = style.code_border,
                .border_w = 1.0F,
            });
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::math_shimmer,
                .rect = Rect{1.0F, 1.0F, std::max(0.0F, eff_w - 2.0F), 3.0F},
                .radius = 1.5F,
                .fill = style.quote_bar,
            });
            out.runs.push_back(LaidRun{
                .box = Rect{kPadX, kPadY, measurer.advance(label, type::meta, FontStyle::semibold), header_h},
                .baseline = kPadY + lm.baseline_offset_for_center(header_h),
                .pt = type::meta,
                .font = FontStyle::semibold,
                .role = RunRole::marker,
                .color = style.muted,
                .text = std::string{label},
                .selectable = false,
            });
            if (!node.tex.empty()) {
              const std::string_view preview = truncate_utf8_prefix(node.tex, 120U);
              const float pw = std::min(eff_w - kPadX * 2.0F, measurer.advance(preview, pt, FontStyle::mono));
              out.runs.push_back(LaidRun{
                  .box = Rect{kPadX, kPadY + header_h, pw, lh},
                  .baseline = kPadY + header_h + fm.baseline_offset_for_center(lh),
                  .pt = pt,
                  .font = FontStyle::mono,
                  .role = RunRole::text,
                  .color = style.muted,
                  .text = std::string{preview},
                  .selectable = false,
              });
              out.runs.push_back(LaidRun{
                  .box = Rect{kPadX, kPadY + header_h, std::max(16.0F, pw), lh},
                  .baseline = kPadY + header_h + fm.baseline_offset_for_center(lh),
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

          // Closed display math block: full TeX box-model layout via STIX Two Math inside an elevated editorial card.
          const float display_pt = style.base_font_size * 1.20F;
          const math::MathLayoutResult res = math::layout_math(node.tex, display_pt, /*display_mode=*/true, measurer);

          constexpr float kPadX = 20.0F;
          constexpr float kPadY = 18.0F;
          const float inner_w = std::max(kMinLayoutWidth, eff_w - kPadX * 2.0F);
          const float body_asc = std::max(res.body.ascent, display_pt * 0.72F);
          const float body_desc = std::max(res.body.descent, display_pt * 0.24F);
          const float eq_asc = res.has_tag ? std::max(body_asc, res.tag.ascent) : body_asc;
          const float eq_desc = res.has_tag ? std::max(body_desc, res.tag.descent) : body_desc;
          const float total_h = std::max(52.0F, kPadY * 2.0F + eq_asc + eq_desc);
          const float baseline_y = kPadY + eq_asc;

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

          const Color card_fill = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.08F} : style.code_bg;
          const Color card_border = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.22F} : style.code_border;
          emit_card_frame(out, eff_w, total_h, 10.0F, style, card_fill, card_border, true);

          const Color err_col = math_error_color(style);
          emit_math_box(out, res.body, eq_x, baseline_y, style.text, err_col, 0U, plain_len, sg);
          if (res.has_tag) {
            emit_math_box(out, res.tag, tag_x, baseline_y, style.muted, err_col, 0U, 0U, sg);
          }

          // Selectable anchor covering the equation so drag-select / Ctrl+C copies the raw TeX cleanly.
          if (plain_len > 0U) {
            out.runs.push_back(LaidRun{
                .box = Rect{eq_x, kPadY, std::max(16.0F, res.body.width), std::max(16.0F, eq_asc + eq_desc)},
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

          // Hover Copy TeX pill button in top-right corner.
          if (!node.tex.empty()) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::copy_math,
                .rect = Rect{std::max(8.0F, eff_w - 76.0F), 6.0F, 70.0F, 21.0F},
                .payload = node.tex,
                .label = "Copy TeX",
            });
          }

          out.width = eff_w;
          out.height = total_h;
          out.scroll_viewport_w = eff_w;
          out.scroll_content_w = overflows ? (needed_w + kPadX * 2.0F) : eff_w;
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
            (collapse_long_code ? 8U : 0U) | (upgraded_tables ? 16U : 0U) | (card_shadows ? 32U : 0U) |
            (heading_rules ? 64U : 0U));
  h.mix_color(text);
  h.mix_color(muted);
  h.mix_color(link);
  h.mix_color(inline_code_bg);
  h.mix_color(inline_code_fg);
  h.mix_color(inline_code_border);
  h.mix_color(code_bg);
  h.mix_color(code_header);
  h.mix_color(code_border);
  h.mix_color(quote_bar);
  h.mix_color(quote_bg);
  h.mix_color(table_border);
  h.mix_color(table_header_bg);
  h.mix_color(table_stripe_bg);
  h.mix_color(rule_color);
  h.mix_color(bullet_accent);
  h.mix_color(shadow_color);
  h.mix_color(top_highlight);
  h.mix_color(checkbox_checked_bg);
  h.mix_color(checkbox_checked_fg);
  h.mix_color(checkbox_border);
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
      .card_shadows = true,
      .heading_rules = true,
      .text = theme.text,
      .muted = theme.muted,
      .link = theme.link,
      .inline_code_bg = theme.inline_code_bg,
      .inline_code_fg = theme.dark ? hex(0xCBD4FF) : hex(0x323E8A),
      .inline_code_border = theme.dark ? hex(0x343F5E) : hex(0xD8DFEE),
      .code_bg = theme.code_bg,
      .code_header = theme.code_header,
      .code_border = theme.code_border,
      .quote_bar = theme.accent,
      .quote_bg = theme.dark ? hex(0x141926, 0.85F) : hex(0xFFFFFF, 0.78F),
      .table_border = theme.code_border,
      .table_header_bg = theme.code_header,
      .table_stripe_bg = theme.dark ? hex(0xFFFFFF, 0.025F) : hex(0x161922, 0.022F),
      .rule_color = theme.line,
      .bullet_accent = lerp_color(theme.muted, theme.accent, 0.45F),
      .shadow_color = theme.dark ? hex(0x000000, 0.24F) : hex(0x141822, 0.042F),
      .top_highlight = theme.dark ? theme.top_highlight.with_alpha(theme.top_highlight.a * 0.70F) : Color{0, 0, 0, 0},
      .checkbox_checked_bg = theme.accent,
      .checkbox_checked_fg = theme.on_accent,
      .checkbox_border = theme.line_strong,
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
      .on_accent = true,
      .code_line_numbers = false,
      .collapse_long_code = false,
      .upgraded_tables = false,
      .card_shadows = false,
      .heading_rules = false,
      .text = theme.bubble_user_text,
      .muted = hex(0xFFFFFF, 0.78F),
      .link = hex(0xFFFFFF, 0.96F),
      .inline_code_bg = Color{1.0F, 1.0F, 1.0F, 0.18F},
      .inline_code_fg = Color{1.0F, 1.0F, 1.0F, 0.96F},
      .inline_code_border = Color{1.0F, 1.0F, 1.0F, 0.14F},
      .code_bg = hex(0x141828, 0.36F),
      .code_header = hex(0x141828, 0.48F),
      .code_border = hex(0xFFFFFF, 0.22F),
      .quote_bar = hex(0xFFFFFF, 0.72F),
      .quote_bg = hex(0xFFFFFF, 0.12F),
      .table_border = hex(0xFFFFFF, 0.28F),
      .table_header_bg = hex(0xFFFFFF, 0.16F),
      .table_stripe_bg = Color{0, 0, 0, 0},
      .rule_color = hex(0xFFFFFF, 0.28F),
      .bullet_accent = hex(0xFFFFFF, 0.80F),
      .shadow_color = Color{0, 0, 0, 0},
      .top_highlight = Color{0, 0, 0, 0},
      .checkbox_checked_bg = hex(0xFFFFFF, 0.92F),
      .checkbox_checked_fg = theme.bubble_user,
      .checkbox_border = hex(0xFFFFFF, 0.68F),
      .syntax = dark_theme().syntax,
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

  // CSS auto-table distribution: every column gets min_w, and remaining width distributes proportionally to (max - min).
  const float extra_avail = eff_w - sum_min;
  const float extra_demand = std::max(1.0F, sum_max - sum_min);
  for (std::size_t c = 0; c < cols; ++c) {
    const float mn = std::max(kTableMinColW, min_widths[c]);
    const float mx = std::max(mn, max_widths[c]);
    out[c] = mn + extra_avail * ((mx - mn) / extra_demand);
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

  out.blocks.reserve(doc.blocks.size());
  out.block_y.reserve(doc.blocks.size());
  out.block_plain_offset.reserve(doc.blocks.size());

  float cur_y = 0.0F;
  float max_w = 0.0F;
  std::uint32_t plain_cursor = 0U;

  for (std::size_t i = 0; i < doc.blocks.size(); ++i) {
    if (i > 0) {
      const bool both_para = doc.blocks[i - 1].is<Paragraph>() && doc.blocks[i].is<Paragraph>();
      cur_y += both_para ? style.paragraph_spacing : style.block_spacing;
    }

    const bool is_first = (i == 0U);
    const bool code_expanded = options.is_code_expanded ? options.is_code_expanded(i) : false;
    const std::uint32_t ctx_bits = (is_first ? 1U : 0U) | (code_expanded ? 2U : 0U);

    HashPair hp{};
    hash_block(hp, doc.blocks[i]);
    const BlockLayoutCache::Key key{
        .block_h1 = hp.h1,
        .block_h2 = hp.h2,
        .style_hash = sh,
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
    char32_t cp = 0;
    const std::size_t len = decode_utf8_codepoint(utf8, pos, cp);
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

}  // namespace orangutan::vkui::md
