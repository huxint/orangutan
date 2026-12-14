#include "markdown_render.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace orangutan::vkui::md {
namespace {

constexpr float kCodePillPadX = 4.5F;
constexpr float kCodeBlockHeaderH = 30.0F;
constexpr float kCodeBlockPadX = 12.0F;
constexpr float kCodeBlockPadY = 10.0F;
constexpr float kCodeBlockRadius = 10.0F;
constexpr float kQuotePadLeft = 14.0F;
constexpr float kQuotePadRight = 10.0F;
constexpr float kQuotePadY = 8.0F;
constexpr float kTableCellPadX = 10.0F;
constexpr float kTableCellPadY = 7.0F;
constexpr float kTableRadius = 8.0F;
constexpr float kListItemGap = 4.5F;
constexpr float kMinLayoutWidth = 40.0F;

[[nodiscard]] constexpr std::uint64_t fnv1a_salted(std::string_view input) noexcept {
  std::uint64_t hash = 0x9E3779B97F4A7C15ULL ^ 14695981039346656037ULL;
  for (std::size_t i = input.size(); i > 0U; --i) {
    hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(input[i - 1U]));
    hash *= 1099511628211ULL;
  }
  return hash;
}

[[nodiscard]] std::size_t decode_utf8(std::string_view s, std::size_t pos, char32_t& out) noexcept {
  const auto b0 = static_cast<std::uint8_t>(s[pos]);
  if (b0 < 0x80U) {
    out = b0;
    return 1U;
  }
  if ((b0 & 0xE0U) == 0xC0U && pos + 1U < s.size()) {
    out = ((static_cast<char32_t>(b0 & 0x1FU)) << 6U) | (static_cast<std::uint8_t>(s[pos + 1U]) & 0x3FU);
    return 2U;
  }
  if ((b0 & 0xF0U) == 0xE0U && pos + 2U < s.size()) {
    out = ((static_cast<char32_t>(b0 & 0x0FU)) << 12U) |
          ((static_cast<char32_t>(static_cast<std::uint8_t>(s[pos + 1U]) & 0x3FU)) << 6U) |
          (static_cast<std::uint8_t>(s[pos + 2U]) & 0x3FU);
    return 3U;
  }
  if ((b0 & 0xF8U) == 0xF0U && pos + 3U < s.size()) {
    out = ((static_cast<char32_t>(b0 & 0x07U)) << 18U) |
          ((static_cast<char32_t>(static_cast<std::uint8_t>(s[pos + 1U]) & 0x3FU)) << 12U) |
          ((static_cast<char32_t>(static_cast<std::uint8_t>(s[pos + 2U]) & 0x3FU)) << 6U) |
          (static_cast<std::uint8_t>(s[pos + 3U]) & 0x3FU);
    return 4U;
  }
  out = U'?';
  return 1U;
}

[[nodiscard]] constexpr bool is_cjk_or_wide(char32_t cp) noexcept {
  return (cp >= 0x1100U && cp <= 0x11FFU) || (cp >= 0x2E80U && cp <= 0x303FU) || (cp >= 0x3040U && cp <= 0x30FFU) ||
         (cp >= 0x3130U && cp <= 0x318FU) || (cp >= 0x3400U && cp <= 0x9FFFU) || (cp >= 0xAC00U && cp <= 0xD7AFU) ||
         (cp >= 0xF900U && cp <= 0xFAFFU) || (cp >= 0xFF00U && cp <= 0xFFEFU);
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

// ---------------------------------------------------------------------------
// Mixed-style inline flow engine
// ---------------------------------------------------------------------------

struct FlowAtom {
  InlineKind kind{InlineKind::text};
  FontStyle style{FontStyle::regular};
  float font_size{type::body};
  std::string text{};
  std::string url{};
  float width{0.0F};
  bool is_space{false};
  bool is_newline{false};
};

struct FlowRun {
  InlineKind kind{InlineKind::text};
  FontStyle style{FontStyle::regular};
  float font_size{type::body};
  std::string text{};
  std::string url{};
  float width{0.0F};
};

struct FlowLine {
  std::vector<FlowRun> runs{};
  float width{0.0F};
  float line_height{0.0F};
  float ascent{0.0F};
};

void append_broken_chunks(FontAtlas& atlas,
                          std::vector<FlowAtom>& atoms,
                          InlineKind kind,
                          FontStyle style,
                          float font_size,
                          std::string_view text,
                          std::string_view url,
                          float max_chunk_w,
                          float extra_pad_w) {
  const float limit = std::max(12.0F, max_chunk_w - extra_pad_w);
  std::size_t pos = 0U;
  while (pos < text.size()) {
    std::size_t chunk_start = pos;
    float chunk_w = 0.0F;
    while (pos < text.size()) {
      char32_t cp = 0;
      const std::size_t len = decode_utf8(text, pos, cp);
      const float cw = atlas.measure_text(text.substr(pos, len), font_size, style);
      if (pos > chunk_start && chunk_w + cw > limit) {
        break;
      }
      chunk_w += cw;
      pos += len;
    }
    atoms.push_back(FlowAtom{
        .kind = kind,
        .style = style,
        .font_size = font_size,
        .text = std::string{text.substr(chunk_start, pos - chunk_start)},
        .url = std::string{url},
        .width = chunk_w + extra_pad_w,
        .is_space = false,
        .is_newline = false,
    });
  }
}

[[nodiscard]] std::vector<FlowAtom> tokenize_inlines(FontAtlas& atlas,
                                                     std::span<const InlineSpan> spans,
                                                     const MarkdownStyle& md_style,
                                                     float font_size,
                                                     FontStyle base_style,
                                                     float max_width) {
  std::vector<FlowAtom> atoms;
  const float code_pt = std::min(md_style.code_font_size, font_size * 0.94F);

  for (const InlineSpan& span : spans) {
    if (span.kind == InlineKind::hard_break ||
        (span.kind == InlineKind::soft_break && md_style.soft_break_as_newline)) {
      atoms.push_back(FlowAtom{.kind = span.kind, .is_newline = true});
      continue;
    }
    if (span.kind == InlineKind::soft_break) {
      if (!atoms.empty() && !atoms.back().is_space && !atoms.back().is_newline) {
        const float sw = atlas.measure_text(" ", font_size, base_style);
        atoms.push_back(FlowAtom{
            .kind = InlineKind::text,
            .style = base_style,
            .font_size = font_size,
            .text = " ",
            .url = {},
            .width = sw,
            .is_space = true,
            .is_newline = false,
        });
      }
      continue;
    }
    if (span.text.empty()) {
      continue;
    }

    if (span.kind == InlineKind::inline_code) {
      const float tw = atlas.measure_text(span.text, code_pt, FontStyle::mono);
      const float pill_w = tw + kCodePillPadX * 2.0F;
      if (pill_w <= max_width) {
        atoms.push_back(FlowAtom{
            .kind = InlineKind::inline_code,
            .style = FontStyle::mono,
            .font_size = code_pt,
            .text = span.text,
            .url = {},
            .width = pill_w,
            .is_space = false,
            .is_newline = false,
        });
      } else {
        append_broken_chunks(atlas,
                             atoms,
                             InlineKind::inline_code,
                             FontStyle::mono,
                             code_pt,
                             span.text,
                             {},
                             max_width,
                             kCodePillPadX * 2.0F);
      }
      continue;
    }

    const FontStyle fstyle = font_style_for(span.kind, base_style);
    const std::string_view sv = span.text;
    std::size_t pos = 0U;
    while (pos < sv.size()) {
      char32_t cp = 0;
      const std::size_t len = decode_utf8(sv, pos, cp);
      if (cp == U' ' || cp == U'\t') {
        const std::string space_str = (cp == U'\t') ? "    " : " ";
        const float sw = atlas.measure_text(space_str, font_size, fstyle);
        atoms.push_back(FlowAtom{
            .kind = span.kind,
            .style = fstyle,
            .font_size = font_size,
            .text = space_str,
            .url = span.url,
            .width = sw,
            .is_space = true,
            .is_newline = false,
        });
        pos += len;
        continue;
      }

      if (is_cjk_or_wide(cp)) {
        const std::string_view ch_sv = sv.substr(pos, len);
        const float cw = atlas.measure_text(ch_sv, font_size, fstyle);
        atoms.push_back(FlowAtom{
            .kind = span.kind,
            .style = fstyle,
            .font_size = font_size,
            .text = std::string{ch_sv},
            .url = span.url,
            .width = cw,
            .is_space = false,
            .is_newline = false,
        });
        pos += len;
        continue;
      }

      // Collect non-space, non-CJK word run; allow clean wrap points after '/' or '-' (never splitting "://").
      const std::size_t run_start = pos;
      pos += len;
      while (pos < sv.size()) {
        char32_t next_cp = 0;
        const std::size_t next_len = decode_utf8(sv, pos, next_cp);
        if (next_cp == U' ' || next_cp == U'\t' || is_cjk_or_wide(next_cp)) {
          break;
        }
        pos += next_len;
        if (next_cp == U'/') {
          while (pos < sv.size() && sv[pos] == '/') {
            ++pos;
          }
          break;
        }
        if (next_cp == U'-') {
          break;
        }
      }

      const std::string_view word = sv.substr(run_start, pos - run_start);
      const float ww = atlas.measure_text(word, font_size, fstyle);
      if (ww <= max_width) {
        atoms.push_back(FlowAtom{
            .kind = span.kind,
            .style = fstyle,
            .font_size = font_size,
            .text = std::string{word},
            .url = span.url,
            .width = ww,
            .is_space = false,
            .is_newline = false,
        });
      } else {
        append_broken_chunks(atlas, atoms, span.kind, fstyle, font_size, word, span.url, max_width, 0.0F);
      }
    }
  }

  return atoms;
}

void push_atom_to_line(FlowLine& line, const FlowAtom& atom) {
  if (!line.runs.empty() && atom.kind != InlineKind::inline_code) {
    FlowRun& prev = line.runs.back();
    if (prev.kind == atom.kind && prev.style == atom.style && prev.url == atom.url &&
        std::abs(prev.font_size - atom.font_size) < 0.01F) {
      prev.text.append(atom.text);
      prev.width += atom.width;
      line.width += atom.width;
      return;
    }
  }
  line.runs.push_back(FlowRun{
      .kind = atom.kind,
      .style = atom.style,
      .font_size = atom.font_size,
      .text = atom.text,
      .url = atom.url,
      .width = atom.width,
  });
  line.width += atom.width;
}

void trim_trailing_space(FlowLine& line, FontAtlas& atlas) {
  while (!line.runs.empty()) {
    FlowRun& back = line.runs.back();
    if (back.kind == InlineKind::inline_code) {
      break;
    }
    while (!back.text.empty() && back.text.back() == ' ') {
      back.text.pop_back();
    }
    if (back.text.empty()) {
      line.runs.pop_back();
      continue;
    }
    back.width = atlas.measure_text(back.text, back.font_size, back.style);
    break;
  }
  line.width = 0.0F;
  for (const FlowRun& run : line.runs) {
    line.width += run.width;
  }
}

[[nodiscard]] std::vector<FlowLine> layout_inlines(FontAtlas& atlas,
                                                   std::span<const InlineSpan> spans,
                                                   const MarkdownStyle& md_style,
                                                   float font_size,
                                                   FontStyle base_style,
                                                   float max_width) {
  const float eff_w = std::max(kMinLayoutWidth, max_width);
  const FontMetrics base_m = atlas.metrics(font_size, base_style);
  const float base_lh = std::max(base_m.line_height, font_size * 1.48F);

  std::vector<FlowLine> lines;
  if (spans.empty()) {
    return lines;
  }

  const std::vector<FlowAtom> atoms = tokenize_inlines(atlas, spans, md_style, font_size, base_style, eff_w);
  FlowLine cur{.runs = {}, .width = 0.0F, .line_height = base_lh, .ascent = base_m.ascent};

  for (const FlowAtom& atom : atoms) {
    if (atom.is_newline) {
      trim_trailing_space(cur, atlas);
      lines.push_back(std::move(cur));
      cur = FlowLine{.runs = {}, .width = 0.0F, .line_height = base_lh, .ascent = base_m.ascent};
      continue;
    }
    if (atom.is_space && cur.runs.empty()) {
      continue;
    }
    if (!cur.runs.empty() && cur.width + atom.width > eff_w + 0.25F) {
      if (atom.is_space) {
        continue;
      }
      trim_trailing_space(cur, atlas);
      lines.push_back(std::move(cur));
      cur = FlowLine{.runs = {}, .width = 0.0F, .line_height = base_lh, .ascent = base_m.ascent};
    }
    push_atom_to_line(cur, atom);
  }

  if (!cur.runs.empty() || lines.empty()) {
    trim_trailing_space(cur, atlas);
    lines.push_back(std::move(cur));
  }

  return lines;
}

[[nodiscard]] float measure_inlines_unwrapped(FontAtlas& atlas,
                                              std::span<const InlineSpan> spans,
                                              const MarkdownStyle& md_style,
                                              float font_size,
                                              FontStyle base_style) {
  const float code_pt = std::min(md_style.code_font_size, font_size * 0.94F);
  float cur_w = 0.0F;
  float max_w = 0.0F;
  for (const InlineSpan& span : spans) {
    if (span.kind == InlineKind::hard_break ||
        (span.kind == InlineKind::soft_break && md_style.soft_break_as_newline)) {
      max_w = std::max(max_w, cur_w);
      cur_w = 0.0F;
      continue;
    }
    if (span.kind == InlineKind::soft_break) {
      cur_w += atlas.measure_text(" ", font_size, base_style);
      continue;
    }
    if (span.kind == InlineKind::inline_code) {
      cur_w += atlas.measure_text(span.text, code_pt, FontStyle::mono) + kCodePillPadX * 2.0F;
    } else {
      cur_w += atlas.measure_text(span.text, font_size, font_style_for(span.kind, base_style));
    }
  }
  return std::max(max_w, cur_w);
}

[[nodiscard]] MarkdownMetrics draw_or_measure_inlines(UiCtx* ctx,
                                                      FontAtlas& atlas,
                                                      std::span<const InlineSpan> spans,
                                                      const MarkdownStyle& md_style,
                                                      float x,
                                                      float y,
                                                      float max_width,
                                                      float font_size,
                                                      FontStyle base_style,
                                                      ColumnAlign align = ColumnAlign::left) {
  const std::vector<FlowLine> lines = layout_inlines(atlas, spans, md_style, font_size, base_style, max_width);
  if (lines.empty()) {
    return MarkdownMetrics{};
  }

  const FontMetrics base_m = atlas.metrics(font_size, base_style);
  const float code_pt = std::min(md_style.code_font_size, font_size * 0.94F);
  const FontMetrics code_m = atlas.metrics(code_pt, FontStyle::mono);
  const Rect clip = ctx != nullptr ? ctx->current_clip() : Rect{};

  float cur_y = y;
  float max_w = 0.0F;
  for (const FlowLine& line : lines) {
    max_w = std::max(max_w, line.width);

    if (ctx != nullptr) {
      const bool visible = (cur_y + line.line_height >= clip.y - 4.0F) && (cur_y <= clip.y + clip.h + 4.0F);
      if (visible) {
        float offset_x = 0.0F;
        if (align == ColumnAlign::center) {
          offset_x = std::max(0.0F, (max_width - line.width) * 0.5F);
        } else if (align == ColumnAlign::right) {
          offset_x = std::max(0.0F, max_width - line.width);
        }

        float rx = x + offset_x;
        const float baseline_y = cur_y + line.ascent;
        for (const FlowRun& run : line.runs) {
          if (run.kind == InlineKind::inline_code) {
            const float pill_top = baseline_y - code_m.ascent - 1.5F;
            const float pill_h = std::min(line.line_height - 1.0F, code_m.ascent + code_m.descent + 3.0F);
            const Color chip_bg = md_style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.18F} : md_style.inline_code_bg;
            const Color chip_fg = md_style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.96F} : md_style.inline_code_fg;
            const Color chip_border = md_style.on_accent ? Color{0.0F, 0.0F, 0.0F, 0.0F} : md_style.inline_code_border;
            ctx->dl.rect(Rect{rx, pill_top, run.width, pill_h},
                         4.5F,
                         chip_bg,
                         chip_border,
                         chip_border.a > 0.001F ? 1.0F : 0.0F);
            atlas.draw_text_baseline(ctx->dl,
                                     rx + kCodePillPadX,
                                     baseline_y,
                                     run.text,
                                     run.font_size,
                                     chip_fg,
                                     FontStyle::mono);
          } else if (run.kind == InlineKind::link) {
            const Rect hit_r{rx, cur_y, run.width, line.line_height};
            const bool hovered = ctx->is_hovered(hit_r);
            const Color col = hovered ? lerp_color(md_style.link, md_style.text, 0.14F) : md_style.link;
            atlas.draw_text_baseline(ctx->dl, rx, baseline_y, run.text, run.font_size, col, run.style);
            ctx->dl.rect(Rect{rx, baseline_y + 2.0F, run.width, hovered ? 1.35F : 1.0F},
                         0.0F,
                         col.with_alpha(hovered ? 0.95F : 0.72F));
            if (!run.url.empty()) {
              if (hovered && run.url != run.text) {
                ctx->set_tooltip(hit_r, run.url);
              }
              ctx->add_hit(
                  hit_r,
                  [open_fn = ctx->on_open_url, target = run.url]() {
                    if (open_fn) {
                      open_fn(target);
                    }
                  },
                  CursorKind::pointer);
            }
          } else if (run.kind == InlineKind::strikethrough) {
            const Color col = lerp_color(md_style.text, md_style.muted, 0.45F);
            atlas.draw_text_baseline(ctx->dl, rx, baseline_y, run.text, run.font_size, col, run.style);
            const float strike_y = baseline_y - base_m.x_height * 0.48F;
            ctx->dl.rect(Rect{rx, strike_y, run.width, 1.2F}, 0.0F, col.with_alpha(0.85F));
          } else {
            atlas.draw_text_baseline(ctx->dl, rx, baseline_y, run.text, run.font_size, md_style.text, run.style);
          }
          rx += run.width;
        }
      }
    }

    cur_y += line.line_height;
  }

  return MarkdownMetrics{.width = max_w, .height = cur_y - y};
}

// ---------------------------------------------------------------------------
// Syntax-highlighted fenced code block layout & rendering
// ---------------------------------------------------------------------------

struct VisualCodeSegment {
  Color color{};
  std::string text{};
  float width{0.0F};
};

struct VisualCodeLine {
  std::vector<VisualCodeSegment> segments{};
};

[[nodiscard]] std::vector<VisualCodeLine>
wrap_code_block(FontAtlas& atlas, const CodeBlock& block, const MarkdownStyle& style, float inner_w) {
  std::vector<VisualCodeLine> out;
  const float limit = std::max(kMinLayoutWidth, inner_w);
  const float pt = style.code_font_size;

  if (block.lines.empty()) {
    out.emplace_back();
    return out;
  }

  for (const CodeLine& src_line : block.lines) {
    if (src_line.tokens.empty()) {
      out.emplace_back();
      continue;
    }

    VisualCodeLine cur{};
    float cur_w = 0.0F;

    for (const CodeToken& tok : src_line.tokens) {
      if (tok.text.empty()) {
        continue;
      }
      const Color col = token_color(style.syntax, tok.kind);
      const float tw = atlas.measure_text(tok.text, pt, FontStyle::mono);

      if (cur_w + tw <= limit + 0.25F) {
        cur.segments.push_back(VisualCodeSegment{.color = col, .text = tok.text, .width = tw});
        cur_w += tw;
        continue;
      }

      if (!cur.segments.empty() && tw <= limit) {
        out.push_back(std::move(cur));
        cur = VisualCodeLine{};
        cur.segments.push_back(VisualCodeSegment{.color = col, .text = tok.text, .width = tw});
        cur_w = tw;
        continue;
      }

      // Token exceeds available width on current line (or full line); split cleanly on UTF-8 boundaries.
      const std::string_view sv = tok.text;
      std::size_t pos = 0U;
      while (pos < sv.size()) {
        const std::size_t start = pos;
        float seg_w = 0.0F;
        while (pos < sv.size()) {
          char32_t cp = 0;
          const std::size_t len = decode_utf8(sv, pos, cp);
          const float cw = atlas.measure_text(sv.substr(pos, len), pt, FontStyle::mono);
          if ((pos > start || !cur.segments.empty()) && cur_w + seg_w + cw > limit + 0.25F) {
            break;
          }
          seg_w += cw;
          pos += len;
        }
        if (pos == start) {
          out.push_back(std::move(cur));
          cur = VisualCodeLine{};
          cur_w = 0.0F;
          continue;
        }
        cur.segments.push_back(VisualCodeSegment{
            .color = col,
            .text = std::string{sv.substr(start, pos - start)},
            .width = seg_w,
        });
        cur_w += seg_w;
        if (pos < sv.size()) {
          out.push_back(std::move(cur));
          cur = VisualCodeLine{};
          cur_w = 0.0F;
        }
      }
    }

    out.push_back(std::move(cur));
  }

  return out;
}

[[nodiscard]] MarkdownMetrics draw_or_measure_code_block(UiCtx* ctx,
                                                         FontAtlas& atlas,
                                                         const CodeBlock& block,
                                                         const MarkdownStyle& style,
                                                         float x,
                                                         float y,
                                                         float max_width) {
  const float card_w = std::max(kMinLayoutWidth, max_width);
  const float inner_w = std::max(kMinLayoutWidth, card_w - kCodeBlockPadX * 2.0F);
  const FontMetrics cm = atlas.metrics(style.code_font_size, FontStyle::mono);
  const float line_h = std::max(cm.line_height, style.code_font_size * 1.48F);

  const std::vector<VisualCodeLine> wrapped = wrap_code_block(atlas, block, style, inner_w);
  const float body_h = static_cast<float>(wrapped.size()) * line_h + kCodeBlockPadY * 2.0F;
  const float total_h = kCodeBlockHeaderH + body_h;

  if (ctx != nullptr) {
    const Rect clip = ctx->current_clip();
    if (y + total_h >= clip.y - 4.0F && y <= clip.y + clip.h + 4.0F) {
      const Rect card{x, y, card_w, total_h};
      const Rect header{x, y, card_w, kCodeBlockHeaderH};

      ctx->dl.rect(card, kCodeBlockRadius, style.code_bg, style.code_border, 1.0F);
      ctx->dl.rect_radii(Rect{header.x + 1.0F, header.y + 1.0F, header.w - 2.0F, header.h - 1.0F},
                         kCodeBlockRadius - 1.0F,
                         kCodeBlockRadius - 1.0F,
                         0.0F,
                         0.0F,
                         style.code_header);
      ctx->dl.divider(x + 1.0F, y + kCodeBlockHeaderH, card_w - 2.0F, style.code_border, 1.0F);

      const std::string_view lang = block.language.empty() ? "code" : std::string_view{block.language};
      atlas.draw_text_centered_y(ctx->dl,
                                 header.x + kCodeBlockPadX,
                                 header.y,
                                 header.h,
                                 lang,
                                 type::label,
                                 style.muted,
                                 FontStyle::medium,
                                 std::max(0.0F, card_w - 92.0F),
                                 true);

      // Copy button in code header top-right (lifetime-safe: captures callbacks and code by value).
      constexpr float kCopyW = 58.0F;
      constexpr float kCopyH = 22.0F;
      const Rect copy_r{header.x + header.w - kCopyW - 6.0F, header.y + (header.h - kCopyH) * 0.5F, kCopyW, kCopyH};
      const bool copy_hov = ctx->is_hovered(copy_r);
      if (copy_hov) {
        ctx->dl.rect(copy_r, 6.0F, style.code_border.with_alpha(0.55F));
      }
      const Color copy_fg = copy_hov ? style.text : style.muted;
      ctx->dl.icon(IconKind::copy, copy_r.x + 12.0F, copy_r.center_y(), 11.5F, copy_fg);
      atlas.draw_text_centered_y(ctx->dl,
                                 copy_r.x + 22.0F,
                                 copy_r.y,
                                 copy_r.h,
                                 "Copy",
                                 type::meta,
                                 copy_fg,
                                 FontStyle::medium);
      ctx->add_hit(
          copy_r,
          [copy_fn = ctx->on_copy_text, toast_fn = ctx->on_show_toast, code = block.code]() {
            if (copy_fn) {
              copy_fn(code);
            }
            if (toast_fn) {
              toast_fn("Copied code");
            }
          },
          CursorKind::pointer);

      float line_y = y + kCodeBlockHeaderH + kCodeBlockPadY;
      for (const VisualCodeLine& vline : wrapped) {
        if (line_y + line_h >= clip.y - 4.0F && line_y <= clip.y + clip.h + 4.0F) {
          float sx = x + kCodeBlockPadX;
          const float baseline_y = line_y + cm.ascent;
          for (const VisualCodeSegment& seg : vline.segments) {
            atlas.draw_text_baseline(ctx->dl,
                                     sx,
                                     baseline_y,
                                     seg.text,
                                     style.code_font_size,
                                     seg.color,
                                     FontStyle::mono);
            sx += seg.width;
          }
        }
        line_y += line_h;
      }
    }
  }

  return MarkdownMetrics{.width = card_w, .height = total_h};
}

// ---------------------------------------------------------------------------
// GFM Table layout & rendering
// ---------------------------------------------------------------------------

[[nodiscard]] std::vector<float> compute_table_column_widths(FontAtlas& atlas,
                                                             const Table& table,
                                                             const MarkdownStyle& style,
                                                             float max_width,
                                                             float cell_font_size) {
  const std::size_t cols = table.headers.size();
  std::vector<float> widths(cols, 0.0F);
  if (cols == 0U) {
    return widths;
  }

  const float min_col = std::min(52.0F, max_width / static_cast<float>(cols));
  std::vector<float> pref(cols, min_col);

  for (std::size_t c = 0U; c < cols; ++c) {
    const float hw = measure_inlines_unwrapped(atlas, table.headers[c], style, cell_font_size, FontStyle::semibold);
    pref[c] = std::max(pref[c], hw + kTableCellPadX * 2.0F);
  }
  for (const TableRow& row : table.rows) {
    for (std::size_t c = 0U; c < std::min(cols, row.size()); ++c) {
      const float cw = measure_inlines_unwrapped(atlas, row[c], style, cell_font_size, FontStyle::regular);
      pref[c] = std::max(pref[c], cw + kTableCellPadX * 2.0F);
    }
  }

  const float pref_sum = std::accumulate(pref.begin(), pref.end(), 0.0F);
  if (pref_sum <= max_width) {
    return pref;
  }

  // Keep narrow columns at their natural width while wider columns share remaining budget proportionally.
  const float fair_share = max_width / static_cast<float>(cols);
  float assigned_sum = 0.0F;
  float excess_sum = 0.0F;
  for (std::size_t c = 0U; c < cols; ++c) {
    widths[c] = std::min(pref[c], fair_share);
    assigned_sum += widths[c];
    if (pref[c] > fair_share) {
      excess_sum += pref[c] - fair_share;
    }
  }

  const float leftover = std::max(0.0F, max_width - assigned_sum);
  if (leftover > 0.0F && excess_sum > 0.0F) {
    for (std::size_t c = 0U; c < cols; ++c) {
      if (pref[c] > fair_share) {
        widths[c] += leftover * ((pref[c] - fair_share) / excess_sum);
      }
    }
  }

  return widths;
}

[[nodiscard]] MarkdownMetrics draw_or_measure_table(UiCtx* ctx,
                                                    FontAtlas& atlas,
                                                    const Table& table,
                                                    const MarkdownStyle& style,
                                                    float x,
                                                    float y,
                                                    float max_width) {
  const std::size_t cols = table.headers.size();
  if (cols == 0U) {
    return MarkdownMetrics{};
  }

  const float eff_max_w = std::max(kMinLayoutWidth, max_width);
  const float cell_pt = style.base_font_size * 0.94F;
  const float min_row_h = atlas.metrics(cell_pt, FontStyle::regular).line_height + kTableCellPadY * 2.0F;

  const std::vector<float> col_widths = compute_table_column_widths(atlas, table, style, eff_max_w, cell_pt);
  const float table_w = std::accumulate(col_widths.begin(), col_widths.end(), 0.0F);

  auto align_for = [&table](std::size_t c) noexcept -> ColumnAlign {
    return c < table.alignments.size() ? table.alignments[c] : ColumnAlign::left;
  };

  // Precompute exact row heights using the shared inline layout engine.
  float header_h = min_row_h;
  for (std::size_t c = 0U; c < cols; ++c) {
    const float cell_w = std::max(16.0F, col_widths[c] - kTableCellPadX * 2.0F);
    const auto m = draw_or_measure_inlines(nullptr,
                                           atlas,
                                           table.headers[c],
                                           style,
                                           0.0F,
                                           0.0F,
                                           cell_w,
                                           cell_pt,
                                           FontStyle::semibold,
                                           align_for(c));
    header_h = std::max(header_h, m.height + kTableCellPadY * 2.0F);
  }

  std::vector<float> row_heights;
  row_heights.reserve(table.rows.size());
  float body_h = 0.0F;
  for (const TableRow& row : table.rows) {
    float rh = min_row_h;
    for (std::size_t c = 0U; c < std::min(cols, row.size()); ++c) {
      const float cell_w = std::max(16.0F, col_widths[c] - kTableCellPadX * 2.0F);
      const auto m = draw_or_measure_inlines(nullptr,
                                             atlas,
                                             row[c],
                                             style,
                                             0.0F,
                                             0.0F,
                                             cell_w,
                                             cell_pt,
                                             FontStyle::regular,
                                             align_for(c));
      rh = std::max(rh, m.height + kTableCellPadY * 2.0F);
    }
    row_heights.push_back(rh);
    body_h += rh;
  }

  const float total_h = header_h + body_h;

  if (ctx != nullptr) {
    const Rect clip = ctx->current_clip();
    if (y + total_h >= clip.y - 4.0F && y <= clip.y + clip.h + 4.0F) {
      // Header background tint (rounded top corners, bottom corners squared if body rows exist)
      const float bottom_r = table.rows.empty() ? (kTableRadius - 1.0F) : 0.0F;
      ctx->dl.rect_radii(Rect{x + 1.0F, y + 1.0F, std::max(0.0F, table_w - 2.0F), std::max(0.0F, header_h - 1.0F)},
                         kTableRadius - 1.0F,
                         kTableRadius - 1.0F,
                         bottom_r,
                         bottom_r,
                         style.table_header_bg);

      // Vertical column hairlines
      float vx = x;
      for (std::size_t c = 0U; c + 1U < cols; ++c) {
        vx += col_widths[c];
        ctx->dl.vdivider(vx, y + 1.0F, std::max(0.0F, total_h - 2.0F), style.table_border.with_alpha(0.55F), 1.0F);
      }

      // Header cells
      float cx = x;
      for (std::size_t c = 0U; c < cols; ++c) {
        const float cell_w = std::max(16.0F, col_widths[c] - kTableCellPadX * 2.0F);
        static_cast<void>(draw_or_measure_inlines(ctx,
                                                  atlas,
                                                  table.headers[c],
                                                  style,
                                                  cx + kTableCellPadX,
                                                  y + kTableCellPadY,
                                                  cell_w,
                                                  cell_pt,
                                                  FontStyle::semibold,
                                                  align_for(c)));
        cx += col_widths[c];
      }

      // Body rows
      float ry = y + header_h;
      for (std::size_t r = 0U; r < table.rows.size(); ++r) {
        ctx->dl.divider(x + 1.0F, ry, std::max(0.0F, table_w - 2.0F), style.table_border, 1.0F);
        const float rh = row_heights[r];
        if (ry + rh >= clip.y - 4.0F && ry <= clip.y + clip.h + 4.0F) {
          float bx = x;
          for (std::size_t c = 0U; c < std::min(cols, table.rows[r].size()); ++c) {
            const float cell_w = std::max(16.0F, col_widths[c] - kTableCellPadX * 2.0F);
            static_cast<void>(draw_or_measure_inlines(ctx,
                                                      atlas,
                                                      table.rows[r][c],
                                                      style,
                                                      bx + kTableCellPadX,
                                                      ry + kTableCellPadY,
                                                      cell_w,
                                                      cell_pt,
                                                      FontStyle::regular,
                                                      align_for(c)));
            bx += col_widths[c];
          }
        }
        ry += rh;
      }

      // Outer rounded table border drawn cleanly on top
      ctx->dl.rect(Rect{x, y, table_w, total_h}, kTableRadius, Color{0.0F, 0.0F, 0.0F, 0.0F}, style.table_border, 1.0F);
    }
  }

  return MarkdownMetrics{.width = table_w, .height = total_h};
}

// ---------------------------------------------------------------------------
// Recursive block-level layout & rendering
// ---------------------------------------------------------------------------

[[nodiscard]] MarkdownMetrics draw_or_measure_blocks(UiCtx* ctx,
                                                     FontAtlas& atlas,
                                                     std::span<const BlockNode> blocks,
                                                     const MarkdownStyle& style,
                                                     float x,
                                                     float y,
                                                     float max_width,
                                                     int list_depth);

[[nodiscard]] MarkdownMetrics draw_or_measure_block(UiCtx* ctx,
                                                    FontAtlas& atlas,
                                                    const BlockNode& block,
                                                    const MarkdownStyle& style,
                                                    float x,
                                                    float y,
                                                    float max_width,
                                                    bool is_first_block,
                                                    int list_depth) {
  const float eff_w = std::max(kMinLayoutWidth, max_width);
  return std::visit(
      [ctx, &atlas, &style, x, y, eff_w, is_first_block, list_depth](const auto& node) -> MarkdownMetrics {
        using T = std::decay_t<decltype(node)>;

        if constexpr (std::is_same_v<T, Heading>) {
          const int lvl = std::clamp(node.level, 1, 6);
          float scale = 1.02F;
          float top_pad = is_first_block ? 0.0F : 4.0F;
          float bottom_pad = 2.0F;
          FontStyle hstyle = FontStyle::semibold;
          if (lvl == 1) {
            scale = 1.48F;
            top_pad = is_first_block ? 0.0F : 10.0F;
            bottom_pad = 4.0F;
            hstyle = FontStyle::bold;
          } else if (lvl == 2) {
            scale = 1.26F;
            top_pad = is_first_block ? 0.0F : 8.0F;
            bottom_pad = 3.0F;
            hstyle = FontStyle::bold;
          } else if (lvl == 3) {
            scale = 1.12F;
            top_pad = is_first_block ? 0.0F : 6.0F;
            bottom_pad = 2.0F;
            hstyle = FontStyle::semibold;
          }
          const float pt = style.base_font_size * scale;
          const auto m = draw_or_measure_inlines(ctx, atlas, node.spans, style, x, y + top_pad, eff_w, pt, hstyle);
          return MarkdownMetrics{.width = m.width, .height = top_pad + m.height + bottom_pad};
        } else if constexpr (std::is_same_v<T, Paragraph>) {
          return draw_or_measure_inlines(ctx,
                                         atlas,
                                         node.spans,
                                         style,
                                         x,
                                         y,
                                         eff_w,
                                         style.base_font_size,
                                         FontStyle::regular);
        } else if constexpr (std::is_same_v<T, CodeBlock>) {
          return draw_or_measure_code_block(ctx, atlas, node, style, x, y, eff_w);
        } else if constexpr (std::is_same_v<T, Blockquote>) {
          MarkdownStyle qstyle = style;
          qstyle.text = lerp_color(style.text, style.muted, 0.14F);
          const float inner_w = std::max(kMinLayoutWidth, eff_w - kQuotePadLeft - kQuotePadRight);
          const auto inner_m =
              draw_or_measure_blocks(nullptr, atlas, node.blocks, qstyle, 0.0F, 0.0F, inner_w, list_depth);
          const float min_h = atlas.metrics(style.base_font_size, FontStyle::regular).line_height;
          const float total_h = std::max(inner_m.height, min_h) + kQuotePadY * 2.0F;

          if (ctx != nullptr) {
            const Rect clip = ctx->current_clip();
            if (y + total_h >= clip.y - 4.0F && y <= clip.y + clip.h + 4.0F) {
              ctx->dl.rect(Rect{x, y, eff_w, total_h}, 8.0F, style.quote_bg);
              ctx->dl.rect(Rect{x + 3.0F, y + 4.0F, 3.0F, std::max(4.0F, total_h - 8.0F)}, 1.5F, style.quote_bar);
              static_cast<void>(draw_or_measure_blocks(ctx,
                                                       atlas,
                                                       node.blocks,
                                                       qstyle,
                                                       x + kQuotePadLeft,
                                                       y + kQuotePadY,
                                                       inner_w,
                                                       list_depth));
            }
          }
          return MarkdownMetrics{.width = eff_w, .height = total_h};
        } else if constexpr (std::is_same_v<T, List>) {
          if (node.items.empty()) {
            return MarkdownMetrics{};
          }
          const FontMetrics fm = atlas.metrics(style.base_font_size, FontStyle::regular);
          const float first_line_lh = std::max(fm.line_height, style.base_font_size * 1.48F);

          // Determine uniform hanging indent across all sibling items.
          float indent = style.list_indent;
          if (node.ordered) {
            const int max_idx = node.start_index + static_cast<int>(node.items.size()) - 1;
            const std::string widest_num = std::format("{}.", std::max(1, max_idx));
            const float num_w = atlas.measure_text(widest_num, style.base_font_size, FontStyle::medium);
            indent = std::max(indent, num_w + 9.0F);
          }
          const bool has_checkbox =
              std::ranges::any_of(node.items, [](const ListItem& item) { return item.checked.has_value(); });
          if (has_checkbox) {
            indent = std::max(indent, 22.0F);
          }

          const float content_w = std::max(kMinLayoutWidth, eff_w - indent);
          float cur_y = y;
          float max_w = 0.0F;

          for (std::size_t idx = 0U; idx < node.items.size(); ++idx) {
            if (idx > 0U) {
              cur_y += kListItemGap;
            }
            const ListItem& item = node.items[idx];
            const float item_y = cur_y;

            if (ctx != nullptr) {
              const Rect clip = ctx->current_clip();
              if (item_y + first_line_lh >= clip.y - 4.0F && item_y <= clip.y + clip.h + 4.0F) {
                const float baseline_y = item_y + fm.ascent;
                const float optical_cy = baseline_y - fm.cap_height * 0.46F;

                if (item.checked.has_value()) {
                  constexpr float kBox = 14.0F;
                  const Rect cb{x + 1.0F, optical_cy - kBox * 0.5F, kBox, kBox};
                  if (*item.checked) {
                    ctx->dl.rect(cb, 3.5F, style.checkbox_checked_bg);
                    ctx->dl.icon(IconKind::check, cb.center_x(), cb.center_y(), 9.5F, style.checkbox_checked_fg);
                  } else {
                    ctx->dl.rect(cb, 3.5F, Color{0.0F, 0.0F, 0.0F, 0.0F}, style.checkbox_border, 1.3F);
                  }
                } else if (node.ordered) {
                  const std::string marker = std::format("{}.", node.start_index + static_cast<int>(idx));
                  const float mw = atlas.measure_text(marker, style.base_font_size, FontStyle::medium);
                  atlas.draw_text_baseline(ctx->dl,
                                           x + indent - 6.0F - mw,
                                           baseline_y,
                                           marker,
                                           style.base_font_size,
                                           style.muted,
                                           FontStyle::medium);
                } else {
                  const float dot_x = x + 7.5F;
                  const Color bullet_col = lerp_color(style.text, style.muted, 0.35F);
                  if (list_depth == 0) {
                    ctx->dl.circle(dot_x, optical_cy, 2.4F, bullet_col);
                  } else if (list_depth == 1) {
                    ctx->dl.ring(dot_x, optical_cy, 2.6F, 1.2F, bullet_col);
                  } else {
                    ctx->dl.rect(Rect{dot_x - 2.1F, optical_cy - 2.1F, 4.2F, 4.2F}, 0.9F, bullet_col);
                  }
                }
              }
            }

            const auto span_m = draw_or_measure_inlines(ctx,
                                                        atlas,
                                                        item.spans,
                                                        style,
                                                        x + indent,
                                                        cur_y,
                                                        content_w,
                                                        style.base_font_size,
                                                        FontStyle::regular);
            float item_h = span_m.height;
            max_w = std::max(max_w, indent + span_m.width);

            if (!item.children.empty()) {
              const float child_gap = item_h > 0.0F ? 5.0F : 0.0F;
              const auto child_m = draw_or_measure_blocks(ctx,
                                                          atlas,
                                                          item.children,
                                                          style,
                                                          x + indent,
                                                          cur_y + item_h + child_gap,
                                                          content_w,
                                                          list_depth + 1);
              item_h += child_gap + child_m.height;
              max_w = std::max(max_w, indent + child_m.width);
            }

            if (item_h <= 0.0F) {
              item_h = first_line_lh;
            }
            cur_y += item_h;
          }

          return MarkdownMetrics{.width = max_w, .height = cur_y - y};
        } else if constexpr (std::is_same_v<T, Table>) {
          return draw_or_measure_table(ctx, atlas, node, style, x, y, eff_w);
        } else if constexpr (std::is_same_v<T, ThematicBreak>) {
          constexpr float kRuleH = 17.0F;
          if (ctx != nullptr) {
            const Rect clip = ctx->current_clip();
            if (y + kRuleH >= clip.y - 4.0F && y <= clip.y + clip.h + 4.0F) {
              ctx->dl.divider(x, y + 8.0F, eff_w, style.rule_color, 1.0F);
            }
          }
          return MarkdownMetrics{.width = eff_w, .height = kRuleH};
        } else if constexpr (std::is_same_v<T, FootnoteDef>) {
          MarkdownStyle fstyle = style;
          fstyle.base_font_size = std::max(type::meta, style.base_font_size - 2.0F);
          fstyle.text = style.muted;
          const std::string prefix = "[" + node.label + "] ";
          const float pw = atlas.measure_text(prefix, fstyle.base_font_size, FontStyle::semibold);
          if (ctx != nullptr) {
            ctx->atlas.draw_text(ctx->dl, x, y, prefix, fstyle.base_font_size, style.link, FontStyle::semibold);
          }
          const auto inner = draw_or_measure_blocks(ctx, atlas, node.blocks, fstyle, x + pw, y, std::max(kMinLayoutWidth, eff_w - pw), list_depth);
          return MarkdownMetrics{.width = pw + inner.width, .height = inner.height};
        }
      },
      block.value);
}

MarkdownMetrics draw_or_measure_blocks(UiCtx* ctx,
                                       FontAtlas& atlas,
                                       std::span<const BlockNode> blocks,
                                       const MarkdownStyle& style,
                                       float x,
                                       float y,
                                       float max_width,
                                       int list_depth) {
  float cur_y = y;
  float max_w = 0.0F;
  for (std::size_t i = 0U; i < blocks.size(); ++i) {
    if (i > 0U) {
      const bool prev_para = blocks[i - 1U].is<Paragraph>();
      const bool curr_para = blocks[i].is<Paragraph>();
      cur_y += (prev_para && curr_para) ? style.paragraph_spacing : style.block_spacing;
    }
    const MarkdownMetrics m =
        draw_or_measure_block(ctx, atlas, blocks[i], style, x, cur_y, max_width, i == 0U, list_depth);
    max_w = std::max(max_w, m.width);
    cur_y += m.height;
  }
  return MarkdownMetrics{.width = max_w, .height = cur_y - y};
}

}  // namespace

// ---------------------------------------------------------------------------
// MarkdownCache
// ---------------------------------------------------------------------------

MarkdownCache::MarkdownCache(std::size_t capacity) : capacity_(std::max<std::size_t>(1U, capacity)) {
  index_.reserve(capacity_);
}

const Document& MarkdownCache::get_or_parse(std::string_view markdown) {
  const std::uint64_t h1 = fnv1a_64(markdown);
  const std::uint64_t h2 = fnv1a_salted(markdown);
  const std::size_t len = markdown.size();

  if (const auto it = index_.find(h1); it != index_.end()) {
    auto list_it = it->second;
    if (list_it->hash2 == h2 && list_it->byte_len == len) {
      if (list_it != lru_.begin()) {
        lru_.splice(lru_.begin(), lru_, list_it);
      }
      return list_it->doc;
    }
    // Primary hash collision: overwrite in place and move to front.
    list_it->hash2 = h2;
    list_it->byte_len = len;
    list_it->doc = parse(markdown);
    if (list_it != lru_.begin()) {
      lru_.splice(lru_.begin(), lru_, list_it);
    }
    return list_it->doc;
  }

  if (lru_.size() >= capacity_) {
    const std::uint64_t evict_hash = lru_.back().hash;
    index_.erase(evict_hash);
    lru_.pop_back();
  }

  lru_.push_front(Entry{
      .hash = h1,
      .hash2 = h2,
      .byte_len = len,
      .doc = parse(markdown),
  });
  index_.emplace(h1, lru_.begin());
  return lru_.front().doc;
}

void MarkdownCache::clear() noexcept {
  index_.clear();
  lru_.clear();
}

// ---------------------------------------------------------------------------
// MarkdownStyle presets
// ---------------------------------------------------------------------------

MarkdownStyle MarkdownStyle::for_agent(const Theme& theme) noexcept {
  return MarkdownStyle{
      .base_font_size = type::body,
      .code_font_size = type::code,
      .paragraph_spacing = 8.0F,
      .block_spacing = 10.0F,
      .list_indent = 20.0F,
      .max_width = 680.0F,
      .soft_break_as_newline = true,
      .on_accent = false,
      .text = theme.text,
      .muted = theme.muted,
      .link = theme.link,
      .inline_code_bg = theme.dark ? hex(0xFFFFFF, 0.10F) : hex(0x161922, 0.065F),
      .inline_code_fg = theme.dark ? hex(0xE2E8F8) : hex(0x434EC4),
      .inline_code_border = Color{0.0F, 0.0F, 0.0F, 0.0F},
      .code_bg = theme.code_bg,
      .code_header = theme.code_header,
      .code_border = theme.code_border,
      .quote_bar = theme.accent,
      .quote_bg = theme.dark ? theme.panel.with_alpha(0.72F) : theme.bubble_quote.with_alpha(0.55F),
      .table_border = theme.line,
      .table_header_bg = theme.dark ? theme.panel : theme.code_header,
      .rule_color = theme.line,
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
      .paragraph_spacing = 7.0F,
      .block_spacing = 9.0F,
      .list_indent = 18.0F,
      .max_width = 520.0F,
      .soft_break_as_newline = true,
      .on_accent = true,
      .text = theme.bubble_user_text,
      .muted = hex(0xFFFFFF, 0.78F),
      .link = hex(0xFFFFFF, 0.96F),
      .inline_code_bg = Color{1.0F, 1.0F, 1.0F, 0.18F},
      .inline_code_fg = Color{1.0F, 1.0F, 1.0F, 0.96F},
      .inline_code_border = Color{0.0F, 0.0F, 0.0F, 0.0F},
      .code_bg = hex(0x141828, 0.36F),
      .code_header = hex(0x141828, 0.48F),
      .code_border = hex(0xFFFFFF, 0.22F),
      .quote_bar = hex(0xFFFFFF, 0.72F),
      .quote_bg = hex(0xFFFFFF, 0.12F),
      .table_border = hex(0xFFFFFF, 0.28F),
      .table_header_bg = hex(0xFFFFFF, 0.16F),
      .rule_color = hex(0xFFFFFF, 0.28F),
      .checkbox_checked_bg = hex(0xFFFFFF, 0.92F),
      .checkbox_checked_fg = theme.bubble_user,
      .checkbox_border = hex(0xFFFFFF, 0.68F),
      .syntax = dark_theme().syntax,
  };
}

// ---------------------------------------------------------------------------
// Public measurement & rendering entry points
// ---------------------------------------------------------------------------

MarkdownMetrics
measure_markdown_box(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width) {
  if (doc.blocks.empty()) {
    return MarkdownMetrics{};
  }
  const float eff_w = max_width > 0.0F ? max_width : style.max_width;
  return draw_or_measure_blocks(nullptr, atlas, doc.blocks, style, 0.0F, 0.0F, eff_w, 0);
}

float measure_markdown(FontAtlas& atlas, const Document& doc, const MarkdownStyle& style, float max_width) {
  return measure_markdown_box(atlas, doc, style, max_width).height;
}

float measure_markdown(FontAtlas& atlas,
                       MarkdownCache& cache,
                       std::string_view markdown,
                       const MarkdownStyle& style,
                       float max_width) {
  return measure_markdown(atlas, cache.get_or_parse(markdown), style, max_width);
}

float render_markdown(UiCtx& ctx, const Document& doc, const MarkdownStyle& style, float x, float y, float max_width) {
  if (doc.blocks.empty()) {
    return 0.0F;
  }
  const float eff_w = max_width > 0.0F ? max_width : style.max_width;
  return draw_or_measure_blocks(&ctx, ctx.atlas, doc.blocks, style, x, y, eff_w, 0).height;
}

float render_markdown(UiCtx& ctx,
                      MarkdownCache& cache,
                      std::string_view markdown,
                      const MarkdownStyle& style,
                      float x,
                      float y,
                      float max_width) {
  return render_markdown(ctx, cache.get_or_parse(markdown), style, x, y, max_width);
}

}  // namespace orangutan::vkui::md
