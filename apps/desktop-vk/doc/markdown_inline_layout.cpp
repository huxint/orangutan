#include "doc/markdown_layout_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doc/doc_text_util.hpp"
#include "doc/math_layout.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::md {
namespace {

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
  bool broke_at_space{false};
};

[[nodiscard]] constexpr bool is_ascii_control(char ch) noexcept {
  const auto b = static_cast<unsigned char>(ch);
  return b < 0x20U || b == 0x7FU;
}

[[nodiscard]] constexpr int hex_nibble(char ch) noexcept {
  if (ch >= '0' && ch <= '9') {
    return ch - '0';
  }
  if (ch >= 'a' && ch <= 'f') {
    return 10 + (ch - 'a');
  }
  if (ch >= 'A' && ch <= 'F') {
    return 10 + (ch - 'A');
  }
  return -1;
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
  std::size_t pos = 0U;
  while (pos < text.size()) {
    std::size_t chunk_end = pos;
    float chunk_w = 0.0F;
    while (chunk_end < text.size()) {
      const auto [cp, len] = decode_utf8_codepoint(text, chunk_end);
      static_cast<void>(cp);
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
      static_cast<void>(cp);
      chunk_end = pos + std::max<std::size_t>(1U, len);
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
    std::size_t pos = 0U;
    while (pos < sv.size()) {
      if (is_ascii_hspace(sv[pos])) {
        std::size_t end = pos;
        while (end < sv.size() && is_ascii_hspace(sv[end])) {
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
        if (is_ascii_hspace(sv[pos])) {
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

bool finalize_flow_line(TextMeasurer& measurer, FlowLine& line) {
  bool trimmed_space = false;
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
    if (back.text.size() != orig) {
      trimmed_space = true;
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
  // match the actual HarfBuzz draw advance.
  float total_w = 0.0F;
  for (FlowRun& run : line.runs) {
    if (run.merged && run.kind != InlineKind::footnote_ref && run.kind != InlineKind::math_inline) {
      run.width = measurer.advance(run.text, run.font_size, run.style) + run.pad_x * 2.0F;
      run.merged = false;
    }
    total_w += run.width;
  }
  line.width = total_w;
  return trimmed_space;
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
      static_cast<void>(finalize_flow_line(measurer, cur));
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
      const bool trimmed = finalize_flow_line(measurer, cur);
      cur.broke_at_space = trimmed || atom.is_space;
      lines.push_back(std::move(cur));
      cur = FlowLine{};
      cur.height = base_lh;
      if (atom.is_space) {
        continue;
      }
    }
    push_atom_to_line(cur, atom, base_lh, base_baseline);
  }

  static_cast<void>(finalize_flow_line(measurer, cur));
  if (!cur.runs.empty() || !lines.empty()) {
    lines.push_back(std::move(cur));
  }
  return lines;
}

/// Decode one path segment without allocating, rejecting control bytes, separators, and `..` traversal.
[[nodiscard]] bool is_safe_path_segment(std::string_view seg, bool allow_dot) noexcept {
  if (seg.empty()) {
    return false;
  }
  std::array<char, 3> head{};
  std::size_t decoded_len = 0U;
  std::size_t i = 0U;
  while (i < seg.size()) {
    char ch = seg[i];
    if (ch == '%' && i + 2U < seg.size()) {
      const int hi = hex_nibble(seg[i + 1U]);
      const int lo = hex_nibble(seg[i + 2U]);
      if (hi >= 0 && lo >= 0) {
        const auto byte = static_cast<unsigned char>((hi << 4) | lo);
        ch = static_cast<char>(byte);
        if (byte < 0x20U || byte == 0x7FU || ch == '/' || ch == '\\') {
          return false;
        }
        i += 3U;
      } else {
        ++i;
      }
    } else {
      if (is_ascii_control(ch) || ch == '\\') {
        return false;
      }
      ++i;
    }
    if (decoded_len < head.size()) {
      head[decoded_len] = ch;
    }
    ++decoded_len;
  }
  if (decoded_len == 2U && head[0] == '.' && head[1] == '.') {
    return false;
  }
  if (!allow_dot && decoded_len == 1U && head[0] == '.') {
    return false;
  }
  return true;
}

}  // namespace

bool is_safe_open_url(std::string_view url) noexcept {
  if (url.empty() || is_ascii_space(url.front()) || is_ascii_space(url.back())) {
    return false;
  }
  for (const char ch : url) {
    if (is_ascii_control(ch)) {
      return false;
    }
  }
  if (istarts_with_ascii(url, "http://")) {
    const std::string_view rest = url.substr(7U);
    return !rest.empty() && rest.front() != '/' && !is_ascii_space(rest.front());
  }
  if (istarts_with_ascii(url, "https://")) {
    const std::string_view rest = url.substr(8U);
    return !rest.empty() && rest.front() != '/' && !is_ascii_space(rest.front());
  }
  if (istarts_with_ascii(url, "mailto:")) {
    const std::string_view rest = url.substr(7U);
    return !rest.empty() && !is_ascii_space(rest.front());
  }
  return false;
}

std::pair<std::string_view, std::string_view> split_path_and_line_range(std::string_view title) noexcept {
  const std::size_t colon = title.rfind(':');
  if (colon == std::string_view::npos || colon == 0U || colon + 1U >= title.size()) {
    return {title, {}};
  }
  const std::string_view tail = title.substr(colon + 1U);
  bool digits_only = true;
  bool saw_digit = false;
  for (const char ch : tail) {
    if (is_ascii_digit(ch)) {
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

std::string strip_file_link_fragment(std::string_view url) {
  std::string_view path = url;
  if (const std::size_t h = path.find('#'); h != std::string_view::npos) {
    path = path.substr(0U, h);
  }
  return std::string{split_path_and_line_range(path).first};
}

bool is_workspace_relative_file_link(std::string_view url) noexcept {
  if (url.empty() || url.front() == '#' || url.front() == '/' || url.front() == '~' || url.contains('\\') ||
      url.contains("://") || istarts_with_ascii(url, "mailto:")) {
    return false;
  }
  for (const char ch : url) {
    if (is_ascii_control(ch)) {
      return false;
    }
  }

  std::string_view path = url;
  if (const std::size_t hash_pos = path.find('#'); hash_pos != std::string_view::npos) {
    path = path.substr(0U, hash_pos);
  }
  if (path.contains(':')) {
    path = split_path_and_line_range(path).first;
    if (path.contains(':')) {
      return false;
    }
  }
  if (path.empty() || path.back() == '/') {
    return false;
  }

  bool has_slash = false;
  std::size_t seg_start = 0U;
  while (seg_start <= path.size()) {
    const std::size_t slash = path.find('/', seg_start);
    const bool is_last = (slash == std::string_view::npos);
    const std::string_view seg = is_last ? path.substr(seg_start) : path.substr(seg_start, slash - seg_start);
    if (!is_safe_path_segment(seg, /*allow_dot=*/!is_last)) {
      return false;
    }
    if (is_last) {
      break;
    }
    has_slash = true;
    seg_start = slash + 1U;
  }

  if (has_slash) {
    return true;
  }

  const std::size_t dot = path.rfind('.');
  if (dot != std::string_view::npos && dot > 0U && dot + 1U < path.size()) {
    const std::string_view ext = path.substr(dot + 1U);
    constexpr std::array<std::string_view, 18> kExts = {"cpp",
                                                        "hpp",
                                                        "h",
                                                        "c",
                                                        "cc",
                                                        "md",
                                                        "lua",
                                                        "json",
                                                        "frag",
                                                        "vert",
                                                        "sh",
                                                        "py",
                                                        "rs",
                                                        "ts",
                                                        "tsx",
                                                        "txt",
                                                        "yml",
                                                        "yaml"};
    return std::ranges::any_of(kExts, [ext](std::string_view k) noexcept { return iequals(ext, k); });
  }
  return path == "Makefile" || path == "README" || path == "LICENSE";
}

bool contains_cjk_text(std::string_view sv) noexcept {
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

bool icontains_ascii(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (needle.size() > haystack.size()) {
    return false;
  }
  return !std::ranges::search(haystack, needle, {}, to_lower_ascii_char, to_lower_ascii_char).empty();
}

std::string_view truncate_utf8_prefix(std::string_view sv, std::size_t max_bytes) noexcept {
  if (sv.size() <= max_bytes) {
    return sv;
  }
  std::size_t cut = max_bytes;
  while (cut > 0U && (static_cast<unsigned char>(sv[cut]) & 0xC0U) == 0x80U) {
    --cut;
  }
  return sv.substr(0U, cut);
}

Color math_error_color(const MarkdownStyle& style) noexcept {
  if (style.on_accent) {
    return hex(0xFDE047);
  }
  const bool dark_surface = style.text.r > 0.5F;
  return dark_surface ? hex(0xFB7185) : hex(0xDC2626);
}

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

InlineBounds measure_inlines_bounds(TextMeasurer& measurer,
                                    std::span<const InlineSpan> spans,
                                    const MarkdownStyle& md_style,
                                    float font_size,
                                    FontStyle base_style) {
  const float fn_pt = footnote_ref_pt(font_size);
  float min_word = 0.0F;
  float max_w = 0.0F;
  float cur_w = 0.0F;

  for (const InlineSpan& span : spans) {
    if (span.kind == InlineKind::hard_break ||
        (span.kind == InlineKind::soft_break && md_style.soft_break_as_newline)) {
      max_w = std::max(max_w, cur_w);
      cur_w = 0.0F;
      continue;
    }
    if (span.kind == InlineKind::soft_break) {
      cur_w += measurer.advance(" ", font_size, base_style);
      continue;
    }
    if (span.text.empty()) {
      continue;
    }
    if (span.kind == InlineKind::footnote_ref) {
      const float w = measurer.advance("[" + span.text + "]", fn_pt, FontStyle::semibold) + kFootnoteRefPadX;
      min_word = std::max(min_word, w);
      cur_w += w;
      continue;
    }
    if (span.kind == InlineKind::math_inline) {
      const float w = math::layout_math(span.text, font_size * 1.07F, false, measurer).body.width + 4.0F;
      min_word = std::max(min_word, w);
      cur_w += w;
      continue;
    }
    if (span.kind == InlineKind::inline_code) {
      const float w = measurer.advance(span.text, font_size, FontStyle::mono);
      min_word = std::max(min_word, w);
      cur_w += w;
      continue;
    }

    const FontStyle fstyle = font_style_for(span.kind, base_style);
    const std::string_view sv = span.text;
    std::size_t pos = 0U;
    std::size_t atom_count = 0U;
    float atom_sum = 0.0F;
    while (pos < sv.size()) {
      if (is_ascii_hspace(sv[pos])) {
        const char lead = sv[pos];
        while (pos < sv.size() && is_ascii_hspace(sv[pos])) {
          ++pos;
        }
        atom_sum += measurer.advance(lead == '\t' ? std::string_view{"  "} : std::string_view{" "}, font_size, fstyle);
        ++atom_count;
        continue;
      }
      const auto [cp, len] = decode_utf8_codepoint(sv, pos);
      if (is_cjk_or_wide(cp)) {
        const float cw = measurer.advance(sv.substr(pos, len), font_size, fstyle);
        min_word = std::max(min_word, cw);
        atom_sum += cw;
        ++atom_count;
        pos += len;
        continue;
      }
      const std::size_t word_start = pos;
      while (pos < sv.size()) {
        if (is_ascii_hspace(sv[pos])) {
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
      const float ww = measurer.advance(sv.substr(word_start, pos - word_start), font_size, fstyle);
      min_word = std::max(min_word, ww);
      atom_sum += ww;
      ++atom_count;
    }
    cur_w += (atom_count == 1U) ? atom_sum : std::max(atom_sum, measurer.advance(sv, font_size, fstyle));
  }

  return InlineBounds{.min_word = min_word, .unwrapped = std::max(max_w, cur_w)};
}

MarkdownMetrics emit_inlines(LaidBlock& out,
                             TextMeasurer& measurer,
                             std::span<const InlineSpan> spans,
                             const MarkdownStyle& md_style,
                             float origin_x,
                             float origin_y,
                             float max_width,
                             float font_size,
                             FontStyle base_style,
                             ColumnAlign align,
                             std::uint8_t scroll_group,
                             const std::unordered_map<std::string, std::string>* footnote_previews) {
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
      const FlowLine& prev = lines[li - 1U];
      if (prev.explicit_break) {
        out.plain.push_back('\n');
      } else if (prev.broke_at_space && out.plain.back() != ' ') {
        out.plain.push_back(' ');
      }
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
        const float sup_baseline =
            sup_y + measurer.metrics(run.font_size, run.style).baseline_offset_for_center(chip_h);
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
            .is_button = true,
        });
      } else if (run.kind == InlineKind::link) {
        const Rect line_rect{rx, cur_y, run.width, line.height};
        const Rect link_rect{rx, cur_y + 1.0F, run.width, line.height - 2.0F};
        const bool is_file_link = !run.url.empty() && is_workspace_relative_file_link(run.url);
        const bool is_http_link = !is_file_link && !run.url.empty() && is_safe_open_url(run.url);
        if (is_file_link || is_http_link) {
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
          if (is_file_link) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::iui_open_file,
                .rect = link_rect,
                .payload = strip_file_link_fragment(run.url),
                .label = run.text,
                .scroll_group = scroll_group,
                .is_button = false,
            });
          } else {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::open_url,
                .rect = link_rect,
                .payload = run.url,
                .label = run.text,
                .scroll_group = scroll_group,
                .is_button = false,
            });
          }
        } else {
          // Blocked URI schemes and traversal links degrade to plain selectable text without emitting actions.
          out.runs.push_back(LaidRun{
              .box = line_rect,
              .baseline = baseline_y,
              .pt = run.font_size,
              .font = run.style,
              .role = RunRole::text,
              .color = md_style.text,
              .text = run.text,
              .plain_begin = p_begin,
              .plain_end = p_end,
              .selectable = true,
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

}  // namespace orangutan::vkui::md
