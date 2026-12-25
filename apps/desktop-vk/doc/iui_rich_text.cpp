#include "doc/iui_rich_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doc/doc_text_util.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::iui {
namespace {

/// Collect UTF-8 codepoint boundary offsets in `sv` (always starting with `0` and ending with `sv.size()`).
[[nodiscard]] std::vector<std::size_t> utf8_boundaries(std::string_view sv) {
  std::vector<std::size_t> bounds;
  bounds.reserve(sv.size() + 1U);
  bounds.push_back(0U);
  std::size_t pos = 0U;
  while (pos < sv.size()) {
    const std::size_t len = decode_utf8_codepoint(sv, pos).len;
    pos += (len > 0U) ? len : 1U;
    bounds.push_back(pos);
  }
  return bounds;
}

/// Binary-search the largest prefix of `sv` (using precomputed `bounds`) whose advance is `<= budget`.
[[nodiscard]] std::size_t largest_fitting_prefix_idx(TextMeasurer& measurer,
                                                     std::string_view sv,
                                                     const std::vector<std::size_t>& bounds,
                                                     std::size_t start_idx,
                                                     float pt,
                                                     FontStyle font,
                                                     float budget) {
  const std::size_t base_off = bounds[start_idx];
  std::size_t lo = start_idx;
  std::size_t hi = bounds.size() - 1U;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo + 1U) / 2U;
    const std::string_view candidate = sv.substr(base_off, bounds[mid] - base_off);
    if (measurer.advance(candidate, pt, font) <= budget) {
      lo = mid;
    } else {
      hi = mid - 1U;
    }
  }
  return lo;
}

}  // namespace

Color rich_color(RichStyle st, const IuiPalette& pal, Color base_color) noexcept {
  switch (st) {
    case RichStyle::bold:
      return pal.text;
    case RichStyle::code:
      if (pal.on_accent) {
        return pal.on_accent_fg;
      }
      return pal.dark ? hex(0xF08AA4) : hex(0xB83254);
    case RichStyle::italic:
    case RichStyle::plain:
      return base_color;
  }
  return base_color;
}

std::string format_compact_number(double v, std::string_view unit, bool fixed_one_decimal) {
  if (!std::isfinite(v)) {
    return "0";
  }
  if (std::abs(v) < 1e-12) {
    v = 0.0;
  }
  const double av = std::abs(v);
  std::string num;
  if (av >= 1e15) {
    num = std::format("{:.3g}", v);
  } else if (av >= 1'000'000'000'000.0) {
    num = std::format("{:.2f}T", v / 1'000'000'000'000.0);
  } else if (av >= 1'000'000'000.0) {
    num = std::format("{:.2f}B", v / 1'000'000'000.0);
  } else if (av >= 1'000'000.0) {
    num = std::format("{:.1f}M", v / 1'000'000.0);
  } else if (av >= 10'000.0) {
    num = std::format("{:.1f}K", v / 1'000.0);
  } else if (fixed_one_decimal) {
    num = std::format("{:.1f}", v);
  } else if (av >= 1'000.0 && std::abs(v - std::round(v)) < 1e-4) {
    num = std::format("{:.0f}", v);
  } else if (std::abs(v - std::round(v)) < 1e-4) {
    num = std::format("{:.0f}", v);
  } else if (av >= 100.0) {
    num = std::format("{:.1f}", v);
  } else {
    num = std::format("{:.2f}", v);
    while (num.size() > 2U && num.back() == '0' && num.contains('.')) {
      num.pop_back();
    }
    if (!num.empty() && num.back() == '.') {
      num.pop_back();
    }
  }
  if (!unit.empty()) {
    if (unit == "%") {
      num.push_back('%');
    } else if (unit == "$") {
      if (num.starts_with('-')) {
        return std::format("-${}", std::string_view{num}.substr(1U));
      }
      return std::format("${}", num);
    } else {
      num.push_back(' ');
      num.append(unit);
    }
  }
  return num;
}

std::string truncate_text(TextMeasurer& measurer, std::string_view text, float pt, FontStyle font, float max_w) {
  if (text.empty() || max_w <= 6.0F) {
    return {};
  }
  if (measurer.advance(text, pt, font) <= max_w + 0.25F) {
    return std::string{text};
  }
  const float ell_w = measurer.advance("…", pt, font);
  if (ell_w > max_w + 0.25F) {
    return {};
  }
  const float budget = std::max(0.0F, max_w - ell_w);
  const std::vector<std::size_t> bounds = utf8_boundaries(text);
  const std::size_t best_idx = largest_fitting_prefix_idx(measurer, text, bounds, 0U, pt, font, budget);
  std::string out(text.substr(0U, bounds[best_idx]));
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  out.append("…");
  return out;
}

std::vector<RichSpan> parse_inline_markdown(std::string_view input) {
  std::vector<RichSpan> spans;
  if (input.empty()) {
    return spans;
  }
  if (!input.contains('`') && !input.contains('*') && !input.contains('\\')) {
    spans.push_back(RichSpan{.style = RichStyle::plain, .text = std::string{input}});
    return spans;
  }

  std::string plain_buf;
  auto flush_plain = [&spans, &plain_buf]() {
    if (!plain_buf.empty()) {
      spans.push_back(RichSpan{.style = RichStyle::plain, .text = std::move(plain_buf)});
      plain_buf.clear();
    }
  };

  std::size_t pos = 0U;
  while (pos < input.size()) {
    const char ch = input[pos];
    if (ch == '\\' && pos + 1U < input.size() && (input[pos + 1U] == '*' || input[pos + 1U] == '`')) {
      plain_buf.push_back(input[pos + 1U]);
      pos += 2U;
      continue;
    }

    if (ch == '`') {
      const std::size_t close = input.find('`', pos + 1U);
      if (close != std::string_view::npos && close > pos + 1U) {
        flush_plain();
        spans.push_back(
            RichSpan{.style = RichStyle::code, .text = std::string{input.substr(pos + 1U, close - pos - 1U)}});
        pos = close + 1U;
        continue;
      }
      if (close == pos + 1U) {
        plain_buf.append("``");
        pos += 2U;
        continue;
      }
      plain_buf.push_back(ch);
      ++pos;
      continue;
    }

    if (ch == '*' && pos + 1U < input.size() && input[pos + 1U] == '*') {
      if (pos + 2U < input.size() && !is_ascii_space(input[pos + 2U])) {
        std::size_t search = pos + 2U;
        std::size_t close = std::string_view::npos;
        while (search + 1U < input.size()) {
          const std::size_t cand = input.find("**", search);
          if (cand == std::string_view::npos) {
            break;
          }
          if (cand > pos + 2U && !is_ascii_space(input[cand - 1U])) {
            close = cand;
            break;
          }
          search = cand + 1U;
        }
        if (close != std::string_view::npos) {
          flush_plain();
          spans.push_back(
              RichSpan{.style = RichStyle::bold, .text = std::string{input.substr(pos + 2U, close - pos - 2U)}});
          pos = close + 2U;
          continue;
        }
      }
      plain_buf.append("**");
      pos += 2U;
      continue;
    }

    if (ch == '*' && pos + 1U < input.size() && input[pos + 1U] != '*' && !is_ascii_space(input[pos + 1U])) {
      std::size_t close = std::string_view::npos;
      for (std::size_t c = pos + 2U; c < input.size(); ++c) {
        if (input[c] == '*') {
          const bool doubled_next = (c + 1U < input.size() && input[c + 1U] == '*');
          const bool doubled_prev = (input[c - 1U] == '*');
          if (doubled_next) {
            ++c;
            continue;
          }
          if (!doubled_prev && !is_ascii_space(input[c - 1U])) {
            close = c;
            break;
          }
        }
      }
      if (close != std::string_view::npos) {
        flush_plain();
        spans.push_back(
            RichSpan{.style = RichStyle::italic, .text = std::string{input.substr(pos + 1U, close - pos - 1U)}});
        pos = close + 1U;
        continue;
      }
    }

    plain_buf.push_back(ch);
    ++pos;
  }

  flush_plain();
  return spans;
}

std::vector<RichLine> wrap_rich_text(TextMeasurer& measurer, std::string_view text, float pt, float max_w) {
  std::vector<RichLine> lines;
  if (text.empty()) {
    return lines;
  }
  const float eff_w = std::max(24.0F, max_w);
  const std::vector<RichSpan> spans = parse_inline_markdown(text);

  struct RichAtom {
    RichStyle style{RichStyle::plain};
    std::string_view text{};
    float width{-1.0F};
    bool is_newline{false};
    bool is_ws{false};
    bool breakable_before{true};
  };

  std::vector<RichAtom> atoms;
  bool prev_was_non_ws = false;
  for (const RichSpan& span : spans) {
    const std::string_view sv = span.text;
    std::size_t pos = 0U;
    while (pos < sv.size()) {
      if (sv[pos] == '\n') {
        atoms.push_back(RichAtom{.style = span.style, .text = sv.substr(pos, 1U), .is_newline = true});
        prev_was_non_ws = false;
        ++pos;
        continue;
      }
      if (sv[pos] == ' ' || sv[pos] == '\t') {
        const std::size_t s = pos;
        while (pos < sv.size() && (sv[pos] == ' ' || sv[pos] == '\t')) {
          ++pos;
        }
        atoms.push_back(RichAtom{.style = span.style, .text = sv.substr(s, pos - s), .is_ws = true});
        prev_was_non_ws = false;
        continue;
      }
      const auto [cp, len] = decode_utf8_codepoint(sv, pos);
      if (len == 0U) {
        break;
      }
      if (is_cjk_or_wide(cp)) {
        atoms.push_back(RichAtom{.style = span.style, .text = sv.substr(pos, len), .breakable_before = true});
        prev_was_non_ws = true;
        pos += len;
        continue;
      }
      const std::size_t s = pos;
      pos += len;
      while (pos < sv.size() && sv[pos] != ' ' && sv[pos] != '\t' && sv[pos] != '\n') {
        const auto [ncp, nlen] = decode_utf8_codepoint(sv, pos);
        if (nlen == 0U || is_cjk_or_wide(ncp)) {
          break;
        }
        pos += nlen;
      }
      atoms.push_back(
          RichAtom{.style = span.style, .text = sv.substr(s, pos - s), .breakable_before = !prev_was_non_ws});
      prev_was_non_ws = true;
    }
  }

  auto measure_atom = [&measurer, pt](RichAtom& atom) -> float {
    if (atom.width < 0.0F) {
      atom.width = measurer.advance(atom.text, pt, rich_font_style(atom.style));
    }
    return atom.width;
  };

  RichLine cur{};
  cur.leading_space = true;
  float cur_w = 0.0F;

  auto append_piece = [&cur, &cur_w](RichStyle style, std::string_view piece, float piece_w) {
    if (piece.empty()) {
      return;
    }
    if (!cur.runs.empty() && cur.runs.back().style == style) {
      StyledRun& back = cur.runs.back();
      back.text.append(piece);
      back.width += piece_w;
    } else {
      cur.runs.push_back(StyledRun{.style = style, .text = std::string{piece}, .width = piece_w});
    }
    cur_w += piece_w;
  };

  auto trim_and_flush = [&cur, &cur_w, &lines, &measurer, pt](bool force_next_space) {
    bool trimmed_ws = false;
    while (!cur.runs.empty()) {
      StyledRun& back = cur.runs.back();
      while (!back.text.empty() && (back.text.back() == ' ' || back.text.back() == '\t')) {
        back.text.pop_back();
        trimmed_ws = true;
      }
      if (back.text.empty()) {
        cur.runs.pop_back();
      } else {
        break;
      }
    }
    // Re-shape each merged run once per line for exact HarfBuzz advance reused by `push_rich_line`.
    for (StyledRun& run : cur.runs) {
      run.width = measurer.advance(run.text, pt, rich_font_style(run.style));
    }
    lines.push_back(std::move(cur));
    cur = RichLine{};
    cur.leading_space = force_next_space || trimmed_ws;
    cur_w = 0.0F;
  };

  std::size_t i = 0U;
  while (i < atoms.size()) {
    RichAtom& a = atoms[i];
    if (a.is_newline) {
      trim_and_flush(true);
      ++i;
      continue;
    }
    if (a.is_ws) {
      if (!cur.runs.empty()) {
        append_piece(a.style, a.text, measure_atom(a));
      }
      ++i;
      continue;
    }

    // Group contiguous non-breakable atoms across style boundaries so punctuation (e.g. `.` after `**bold**` or
    // `` `code` ``) never orphans onto a new line.
    std::size_t cluster_end = i + 1U;
    while (cluster_end < atoms.size() && !atoms[cluster_end].is_ws && !atoms[cluster_end].is_newline &&
           !atoms[cluster_end].breakable_before) {
      ++cluster_end;
    }

    float cluster_w = 0.0F;
    for (std::size_t k = i; k < cluster_end; ++k) {
      cluster_w += measure_atom(atoms[k]);
    }

    if (!cur.runs.empty() && cur_w + cluster_w > eff_w + 0.25F) {
      trim_and_flush(false);
    }

    for (std::size_t k = i; k < cluster_end; ++k) {
      RichAtom& ca = atoms[k];
      const FontStyle fs = rich_font_style(ca.style);
      const float aw = measure_atom(ca);
      if (!cur.runs.empty() && cur_w + aw > eff_w + 0.25F) {
        trim_and_flush(false);
      }
      if (cur.runs.empty() && aw > eff_w + 0.25F) {
        // Break an overlong unspaced token at UTF-8 codepoint boundaries using O(log L) binary search per segment.
        const std::vector<std::size_t> bounds = utf8_boundaries(ca.text);
        std::size_t start_idx = 0U;
        while (start_idx + 1U < bounds.size()) {
          std::size_t end_idx = largest_fitting_prefix_idx(measurer, ca.text, bounds, start_idx, pt, fs, eff_w + 0.25F);
          if (end_idx == start_idx) {
            end_idx = start_idx + 1U;
          }
          const std::string_view piece = ca.text.substr(bounds[start_idx], bounds[end_idx] - bounds[start_idx]);
          append_piece(ca.style, piece, measurer.advance(piece, pt, fs));
          if (end_idx + 1U < bounds.size()) {
            trim_and_flush(false);
          }
          start_idx = end_idx;
        }
      } else {
        append_piece(ca.style, ca.text, aw);
      }
    }
    i = cluster_end;
  }

  if (!cur.runs.empty() || lines.empty()) {
    trim_and_flush(true);
  }
  return lines;
}

void push_label(IuiScene& scene,
                TextMeasurer& measurer,
                float x,
                float y,
                float box_h,
                std::string text,
                float pt,
                FontStyle font,
                Color col,
                bool selectable,
                float premeasured_w) {
  if (text.empty()) {
    return;
  }
  const FontMetrics fm = measurer.metrics(pt, font);
  const float w = premeasured_w >= 0.0F ? premeasured_w : measurer.advance(text, pt, font);
  const float h = box_h > 0.0F ? box_h : std::max(fm.line_height, pt * 1.38F);
  std::uint32_t pb = 0U;
  std::uint32_t pe = 0U;
  if (selectable) {
    if (!scene.plain.empty() && scene.plain.back() != '\n' && scene.plain.back() != '\t' && scene.plain.back() != ' ') {
      scene.plain.push_back(' ');
    }
    pb = static_cast<std::uint32_t>(scene.plain.size());
    scene.plain.append(text);
    pe = static_cast<std::uint32_t>(scene.plain.size());
  }
  scene.labels.push_back(SceneLabel{
      .box = Rect{x, y, w, h},
      .baseline = y + fm.baseline_offset_for_center(h),
      .pt = pt,
      .font = font,
      .color = col,
      .text = std::move(text),
      .selectable = selectable,
      .plain_begin = pb,
      .plain_end = pe,
  });
}

void push_rich_line(IuiScene& scene,
                    TextMeasurer& measurer,
                    float x,
                    float y,
                    float line_h,
                    const RichLine& line,
                    float pt,
                    const IuiPalette& pal,
                    Color base_color) {
  const FontMetrics base_fm = measurer.metrics(pt, FontStyle::regular);
  const float baseline = y + base_fm.baseline_offset_for_center(line_h);
  float rx = x;
  bool first_on_line = true;
  for (const StyledRun& run : line.runs) {
    if (run.text.empty()) {
      continue;
    }
    const FontStyle fs = rich_font_style(run.style);
    const Color col = rich_color(run.style, pal, base_color);
    const float w = run.width > 0.0F ? run.width : measurer.advance(run.text, pt, fs);
    if (first_on_line && line.leading_space && !scene.plain.empty() && scene.plain.back() != '\n' &&
        scene.plain.back() != '\t' && scene.plain.back() != ' ') {
      scene.plain.push_back(' ');
    }
    const auto pb = static_cast<std::uint32_t>(scene.plain.size());
    scene.plain.append(run.text);
    const auto pe = static_cast<std::uint32_t>(scene.plain.size());
    scene.labels.push_back(SceneLabel{
        .box = Rect{rx, y, w, line_h},
        .baseline = baseline,
        .pt = pt,
        .font = fs,
        .color = col,
        .text = run.text,
        .selectable = true,
        .plain_begin = pb,
        .plain_end = pe,
    });
    rx += w;
    first_on_line = false;
  }
}

}  // namespace orangutan::vkui::iui
