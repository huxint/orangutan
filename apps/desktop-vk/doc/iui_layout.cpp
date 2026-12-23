#include "doc/iui_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "text/text_shaping.hpp"

namespace orangutan::vkui::iui {
namespace {

constexpr float kMinWidth = 180.0F;
constexpr float kTileRadius = kRadiusMd;  // 10px

struct ToneColors {
  Color fg{};
  Color bg{};
};

[[nodiscard]] ToneColors tone_colors(SemanticTone tone, const IuiPalette& pal) noexcept {
  switch (tone) {
    case SemanticTone::good:
      return {.fg = pal.green, .bg = pal.green_soft};
    case SemanticTone::info:
      return {.fg = pal.blue, .bg = pal.blue_soft};
    case SemanticTone::warn:
      return {.fg = pal.amber, .bg = pal.amber_soft};
    case SemanticTone::bad:
      return {.fg = pal.red, .bg = pal.red_soft};
    case SemanticTone::neutral:
      return {.fg = pal.muted, .bg = pal.hover_bg};
  }
  return {.fg = pal.muted, .bg = pal.hover_bg};
}

[[nodiscard]] std::string format_compact_number(double v, std::string_view unit = {}, bool fixed_one_decimal = false) {
  if (!std::isfinite(v)) {
    return "0";
  }
  const double av = std::abs(v);
  std::string num;
  if (av >= 1'000'000'000.0) {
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
      return std::format("${}", num);
    } else {
      num.push_back(' ');
      num.append(unit);
    }
  }
  return num;
}

/// Clean 4-step axis ceiling matching `view/usage.cpp` (`0 / 25% / 50% / 75% / 100%`).
[[nodiscard]] double nice_axis_ceiling(double raw_max) noexcept {
  if (!(raw_max > 0.0) || !std::isfinite(raw_max)) {
    return 4.0;
  }
  const double exp10 = std::pow(10.0, std::floor(std::log10(raw_max)));
  const double norm = raw_max / exp10;
  constexpr std::array<double, 6> kSteps = {1.0, 2.0, 4.0, 5.0, 8.0, 10.0};
  for (const double s : kSteps) {
    if (norm <= s) {
      return s * exp10;
    }
  }
  return 10.0 * exp10;
}

[[nodiscard]] std::string truncate_text(TextMeasurer& measurer,
                                        std::string_view text,
                                        float pt,
                                        FontStyle font,
                                        float max_w) {
  if (text.empty() || max_w <= 6.0F) {
    return {};
  }
  if (measurer.advance(text, pt, font) <= max_w + 0.25F) {
    return std::string{text};
  }
  const float ell_w = measurer.advance("…", pt, font);
  const float budget = std::max(0.0F, max_w - ell_w);
  std::size_t pos = 0U;
  std::size_t best = 0U;
  while (pos < text.size()) {
    char32_t cp = 0;
    const std::size_t len = decode_utf8_codepoint(text, pos, cp);
    if (len == 0U) {
      break;
    }
    const std::size_t next = pos + len;
    if (measurer.advance(text.substr(0U, next), pt, font) > budget) {
      break;
    }
    best = next;
    pos = next;
  }
  std::string out(text.substr(0U, best));
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  out.append("…");
  return out;
}

enum class RichStyle : std::uint8_t {
  plain = 0,
  bold,
  italic,
  code,
};

struct RichSpan {
  RichStyle style{RichStyle::plain};
  std::string text{};
};

struct StyledRun {
  RichStyle style{RichStyle::plain};
  std::string text{};
  float width{0.0F};
};

struct RichLine {
  std::vector<StyledRun> runs{};
};

[[nodiscard]] constexpr FontStyle rich_font_style(RichStyle st) noexcept {
  switch (st) {
    case RichStyle::bold:
      return FontStyle::semibold;
    case RichStyle::italic:
      return FontStyle::italic;
    case RichStyle::code:
      return FontStyle::mono;
    case RichStyle::plain:
      return FontStyle::regular;
  }
  return FontStyle::regular;
}

[[nodiscard]] Color rich_color(RichStyle st, const IuiPalette& pal, Color base_color) noexcept {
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

[[nodiscard]] constexpr bool is_ascii_space(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

[[nodiscard]] std::vector<RichSpan> parse_inline_markdown(std::string_view input) {
  std::vector<RichSpan> spans;
  if (input.empty()) {
    return spans;
  }
  if (!input.contains('`') && !input.contains('*') && !input.contains('\\')) {
    spans.push_back(RichSpan{.style = RichStyle::plain, .text = std::string{input}});
    return spans;
  }

  std::string plain_buf;
  auto flush_plain = [&]() {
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
        spans.push_back(RichSpan{.style = RichStyle::code, .text = std::string{input.substr(pos + 1U, close - pos - 1U)}});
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

[[nodiscard]] std::vector<RichLine> wrap_rich_text(TextMeasurer& measurer,
                                                   std::string_view text,
                                                   float pt,
                                                   float max_w) {
  std::vector<RichLine> lines;
  if (text.empty()) {
    return lines;
  }
  const float eff_w = std::max(24.0F, max_w);
  const std::vector<RichSpan> spans = parse_inline_markdown(text);

  struct RichAtom {
    RichStyle style{RichStyle::plain};
    std::string_view text{};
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
      char32_t cp = 0;
      const std::size_t len = decode_utf8_codepoint(sv, pos, cp);
      if (len == 0U) {
        break;
      }
      if (is_cjk_or_wide(cp)) {
        atoms.push_back(
            RichAtom{.style = span.style, .text = sv.substr(pos, len), .breakable_before = true});
        prev_was_non_ws = true;
        pos += len;
        continue;
      }
      const std::size_t s = pos;
      pos += len;
      while (pos < sv.size() && sv[pos] != ' ' && sv[pos] != '\t' && sv[pos] != '\n') {
        char32_t ncp = 0;
        const std::size_t nlen = decode_utf8_codepoint(sv, pos, ncp);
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

  RichLine cur{};
  float cur_w = 0.0F;

  auto append_piece = [&](RichStyle style, std::string_view piece) {
    if (piece.empty()) {
      return;
    }
    const FontStyle fs = rich_font_style(style);
    if (!cur.runs.empty() && cur.runs.back().style == style) {
      StyledRun& back = cur.runs.back();
      const float old_w = back.width;
      back.text.append(piece);
      back.width = measurer.advance(back.text, pt, fs);
      cur_w += (back.width - old_w);
    } else {
      const float w = measurer.advance(piece, pt, fs);
      cur.runs.push_back(StyledRun{.style = style, .text = std::string{piece}, .width = w});
      cur_w += w;
    }
  };

  auto trim_and_flush = [&]() {
    while (!cur.runs.empty()) {
      StyledRun& back = cur.runs.back();
      while (!back.text.empty() && (back.text.back() == ' ' || back.text.back() == '\t')) {
        back.text.pop_back();
      }
      if (back.text.empty()) {
        cur.runs.pop_back();
      } else {
        back.width = measurer.advance(back.text, pt, rich_font_style(back.style));
        break;
      }
    }
    lines.push_back(std::move(cur));
    cur = RichLine{};
    cur_w = 0.0F;
  };

  std::size_t i = 0U;
  while (i < atoms.size()) {
    const RichAtom& a = atoms[i];
    if (a.is_newline) {
      trim_and_flush();
      ++i;
      continue;
    }
    if (a.is_ws) {
      if (!cur.runs.empty()) {
        append_piece(a.style, a.text);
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
      cluster_w += measurer.advance(atoms[k].text, pt, rich_font_style(atoms[k].style));
    }

    if (!cur.runs.empty() && cur_w + cluster_w > eff_w + 0.25F) {
      trim_and_flush();
    }

    for (std::size_t k = i; k < cluster_end; ++k) {
      const RichAtom& ca = atoms[k];
      const FontStyle fs = rich_font_style(ca.style);
      const float aw = measurer.advance(ca.text, pt, fs);
      if (!cur.runs.empty() && cur_w + aw > eff_w + 0.25F) {
        trim_and_flush();
      }
      if (cur.runs.empty() && aw > eff_w + 0.25F) {
        // Break an overlong unspaced token cleanly at UTF-8 codepoint boundaries.
        std::size_t p = 0U;
        while (p < ca.text.size()) {
          std::size_t end = p;
          while (end < ca.text.size()) {
            char32_t cp = 0;
            const std::size_t clen = decode_utf8_codepoint(ca.text, end, cp);
            if (clen == 0U) {
              break;
            }
            if (end > p && measurer.advance(ca.text.substr(p, end + clen - p), pt, fs) > eff_w + 0.25F) {
              break;
            }
            end += clen;
          }
          if (end == p) {
            char32_t cp = 0;
            end = p + std::max<std::size_t>(1U, decode_utf8_codepoint(ca.text, p, cp));
          }
          append_piece(ca.style, ca.text.substr(p, end - p));
          if (end < ca.text.size()) {
            trim_and_flush();
          }
          p = end;
        }
      } else {
        append_piece(ca.style, ca.text);
      }
    }
    i = cluster_end;
  }

  if (!cur.runs.empty() || lines.empty()) {
    trim_and_flush();
  }
  return lines;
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
    const float w = measurer.advance(run.text, pt, fs);
    if (first_on_line && !scene.plain.empty() && scene.plain.back() != '\n' && scene.plain.back() != '\t' &&
        scene.plain.back() != ' ') {
      scene.plain.push_back(' ');
    }
    const auto pb = static_cast<std::uint32_t>(scene.plain.size());
    scene.plain.append(run.text);
    const auto pe = static_cast<std::uint32_t>(scene.plain.size());
    scene.labels.push_back(IuiLabel{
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

void push_line(IuiScene& scene, float x0, float y0, float x1, float y1, float thickness, Color col) {
  const float pad = std::max(1.0F, thickness);
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  scene.primitives.push_back(IuiPrimitive{
      .kind = IuiPrimitive::Kind::line,
      .rect = Rect{min_x, min_y, std::max(1.0F, max_x - min_x), std::max(1.0F, max_y - min_y)},
      .aux = {x0 - min_x, y0 - min_y, x1 - min_x, y1 - min_y, 0.0F, 0.0F},
      .fill = col,
      .border_w = thickness,
  });
}

void push_dashed_line(IuiScene& scene,
                      float x0,
                      float y0,
                      float x1,
                      float y1,
                      float thickness,
                      Color col,
                      float dash_len = 4.0F,
                      float gap_len = 4.0F) {
  const float pad = std::max(1.0F, thickness);
  const float min_x = std::min(x0, x1) - pad;
  const float min_y = std::min(y0, y1) - pad;
  const float max_x = std::max(x0, x1) + pad;
  const float max_y = std::max(y0, y1) + pad;
  scene.primitives.push_back(IuiPrimitive{
      .kind = IuiPrimitive::Kind::dashed_line,
      .rect = Rect{min_x, min_y, std::max(1.0F, max_x - min_x), std::max(1.0F, max_y - min_y)},
      .aux = {x0 - min_x, y0 - min_y, x1 - min_x, y1 - min_y, dash_len, gap_len},
      .fill = col,
      .border_w = thickness,
  });
}

void push_triangle(IuiScene& scene, float x0, float y0, float x1, float y1, float x2, float y2, Color fill) {
  const float min_x = std::min({x0, x1, x2});
  const float min_y = std::min({y0, y1, y2});
  const float max_x = std::max({x0, x1, x2});
  const float max_y = std::max({y0, y1, y2});
  if (max_x - min_x < 0.1F || max_y - min_y < 0.1F) {
    return;
  }
  scene.primitives.push_back(IuiPrimitive{
      .kind = IuiPrimitive::Kind::triangle,
      .rect = Rect{min_x, min_y, max_x - min_x, max_y - min_y},
      .aux = {x0 - min_x, y0 - min_y, x1 - min_x, y1 - min_y, x2 - min_x, y2 - min_y},
      .fill = fill,
  });
}

void push_arc(IuiScene& scene,
              float cx,
              float cy,
              float radius,
              float start_rad,
              float sweep_rad,
              float thickness,
              Color fill) {
  const float outer = radius + thickness * 0.5F + 1.5F;
  scene.primitives.push_back(IuiPrimitive{
      .kind = IuiPrimitive::Kind::arc,
      .rect = Rect{cx - outer, cy - outer, outer * 2.0F, outer * 2.0F},
      .aux = {start_rad, sweep_rad, 0.0F, 0.0F, 0.0F, 0.0F},
      .radius = radius,
      .fill = fill,
      .border_w = thickness,
  });
}

void push_ring(IuiScene& scene, float cx, float cy, float radius, float thickness, Color col) {
  const float outer = radius + thickness * 0.5F + 1.5F;
  scene.primitives.push_back(IuiPrimitive{
      .kind = IuiPrimitive::Kind::ring,
      .rect = Rect{cx - outer, cy - outer, outer * 2.0F, outer * 2.0F},
      .radius = radius,
      .fill = col,
      .border_w = thickness,
  });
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
                bool selectable = true) {
  if (text.empty()) {
    return;
  }
  const FontMetrics fm = measurer.metrics(pt, font);
  const float w = measurer.advance(text, pt, font);
  const float h = box_h > 0.0F ? box_h : std::max(fm.line_height, pt * 1.38F);
  std::uint32_t pb = 0U;
  std::uint32_t pe = 0U;
  if (selectable) {
    if (!scene.plain.empty() && scene.plain.back() != '\n' && scene.plain.back() != '\t' &&
        scene.plain.back() != ' ') {
      scene.plain.push_back(' ');
    }
    pb = static_cast<std::uint32_t>(scene.plain.size());
    scene.plain.append(text);
    pe = static_cast<std::uint32_t>(scene.plain.size());
  }
  scene.labels.push_back(IuiLabel{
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

void push_pill(IuiScene& scene,
               TextMeasurer& measurer,
               float x,
               float y,
               float h,
               std::string text,
               Color bg,
               Color fg,
               bool with_dot = false) {
  if (text.empty()) {
    return;
  }
  const float pad_x = 7.0F;
  const float dot_space = with_dot ? 9.0F : 0.0F;
  const float tw = measurer.advance(text, type::meta, FontStyle::semibold);
  const float w = pad_x * 2.0F + dot_space + tw;
  scene.primitives.push_back(IuiPrimitive{
      .kind = IuiPrimitive::Kind::rect,
      .rect = Rect{x, y, w, h},
      .radius = kRadiusPill,
      .fill = bg,
  });
  if (with_dot) {
    scene.primitives.push_back(IuiPrimitive{
        .kind = IuiPrimitive::Kind::circle,
        .rect = Rect{x + pad_x, y + (h - 5.0F) * 0.5F, 5.0F, 5.0F},
        .fill = fg,
    });
  }
  push_label(scene, measurer, x + pad_x + dot_space, y, h, std::move(text), type::meta, FontStyle::semibold, fg, true);
}

[[nodiscard]] float measure_pill_w(TextMeasurer& measurer, std::string_view text, bool with_dot = false) {
  if (text.empty()) {
    return 0.0F;
  }
  return 14.0F + (with_dot ? 9.0F : 0.0F) + measurer.advance(text, type::meta, FontStyle::semibold);
}

// ---------------------------------------------------------------------------
// 1. Metrics / KPI Grid Layout (with Sparkline Area Fill + Delta Pills)
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene layout_metrics(const MetricsBlock& blk,
                                      const IuiPalette& pal,
                                      TextMeasurer& measurer,
                                      float eff_w) {
  IuiScene scene{};
  float cur_y = 0.0F;

  if (!blk.title.empty()) {
    push_label(scene, measurer, 0.0F, cur_y, 20.0F, blk.title, type::ui, FontStyle::semibold, pal.text);
    scene.plain.push_back('\n');
    cur_y += 26.0F;
  }

  const std::size_t n = blk.items.size();
  constexpr float kGap = 10.0F;
  std::size_t cols = 1U;
  if (eff_w >= 560.0F) {
    cols = (n == 3U) ? 3U : std::min<std::size_t>(n, 4U);
  } else if (eff_w >= 340.0F) {
    cols = std::min<std::size_t>(n, 2U);
  }
  while (cols > 1U && (eff_w - kGap * static_cast<float>(cols - 1U)) / static_cast<float>(cols) < 132.0F) {
    --cols;
  }
  const float tile_w = (eff_w - kGap * static_cast<float>(cols - 1U)) / static_cast<float>(cols);
  const float val_pt = tile_w < 156.0F ? 18.0F : 20.0F;
  constexpr float kPadX = 14.0F;
  constexpr float kPadY = 12.0F;

  for (std::size_t row_start = 0U; row_start < n; row_start += cols) {
    const std::size_t row_end = std::min(n, row_start + cols);
    if (row_start > 0U) {
      cur_y += kGap;
    }

    // Equalize tile heights per row based on presence of secondary row / progress bar.
    bool any_bottom = false;
    bool any_progress = false;
    for (std::size_t i = row_start; i < row_end; ++i) {
      const auto& it = blk.items[i];
      if (!it.delta.empty() || !it.sub.empty()) {
        any_bottom = true;
      }
      if (it.progress.has_value()) {
        any_progress = true;
      }
    }

    const float label_h = 16.0F;
    const float value_h = val_pt * 1.32F;
    const float bottom_h = any_bottom ? 20.0F : 0.0F;
    const float prog_h = any_progress ? 10.0F : 0.0F;
    const float tile_h = kPadY * 2.0F + label_h + 6.0F + value_h + (any_bottom ? (6.0F + bottom_h) : 0.0F) + prog_h;

    for (std::size_t i = row_start; i < row_end; ++i) {
      const std::size_t c = i - row_start;
      const float tx = static_cast<float>(c) * (tile_w + kGap);
      const float ty = cur_y;
      const MetricItem& item = blk.items[i];
      const ToneColors tc = tone_colors(item.tone, pal);

      // Calm recessed monochrome tile with whisper edge.
      scene.primitives.push_back(IuiPrimitive{
          .kind = IuiPrimitive::Kind::rect,
          .rect = Rect{tx, ty, tile_w, tile_h},
          .radius = kTileRadius,
          .fill = pal.panel_bg,
          .border = pal.line_soft,
          .border_w = 1.0F,
      });

      const float inner_x = tx + kPadX;
      const float inner_w = std::max(40.0F, tile_w - kPadX * 2.0F);
      float iy = ty + kPadY;

      // Top row: muted label + optional status badge pill on right.
      float status_w = 0.0F;
      if (!item.status.empty()) {
        status_w = measure_pill_w(measurer, item.status, true);
        if (status_w < inner_w * 0.55F) {
          push_pill(scene,
                    measurer,
                    inner_x + inner_w - status_w,
                    iy - 1.0F,
                    18.0F,
                    item.status,
                    tc.bg,
                    tc.fg,
                    true);
          status_w += 6.0F;
        } else {
          status_w = 0.0F;
        }
      }
      const std::string lbl = truncate_text(measurer, item.label, type::meta, FontStyle::medium, inner_w - status_w);
      push_label(scene, measurer, inner_x, iy, label_h, lbl, type::meta, FontStyle::medium, pal.muted);
      iy += label_h + 6.0F;

      // Middle row: bold tabular KPI value + optional sparkline with translucent area fill & terminal dot.
      const bool draw_spark = item.sparkline.size() >= 2U && inner_w >= 120.0F;
      const float spark_w = draw_spark ? std::clamp(inner_w * 0.34F, 44.0F, 68.0F) : 0.0F;
      const float val_budget = draw_spark ? std::max(40.0F, inner_w - spark_w - 8.0F) : inner_w;
      const std::string val_txt = truncate_text(measurer, item.value, val_pt, FontStyle::bold, val_budget);
      push_label(scene, measurer, inner_x, iy, value_h, val_txt, val_pt, FontStyle::bold, pal.text);

      if (draw_spark) {
        const float sx0 = inner_x + inner_w - spark_w;
        const float sy0 = iy + 2.0F;
        const float sh = std::max(16.0F, value_h - 4.0F);
        const auto [mn_it, mx_it] = std::ranges::minmax_element(item.sparkline);
        const float mn = *mn_it;
        const float mx = *mx_it;
        const float span = std::max(1e-4F, mx - mn);
        const Color spark_col = (item.tone == SemanticTone::good)
                                    ? pal.green
                                    : ((item.tone == SemanticTone::bad)
                                           ? pal.red
                                           : ((item.tone == SemanticTone::warn) ? pal.amber : pal.chart_colors[0]));
        const Color area_col = spark_col.with_alpha(pal.dark ? 0.16F : 0.12F);

        const std::size_t pts = item.sparkline.size();
        const float step_x = spark_w / static_cast<float>(pts - 1U);
        const float base_y = sy0 + sh;
        std::vector<float> px(pts);
        std::vector<float> py(pts);
        for (std::size_t k = 0U; k < pts; ++k) {
          px[k] = sx0 + static_cast<float>(k) * step_x;
          const float norm = (item.sparkline[k] - mn) / span;
          py[k] = sy0 + 2.0F + (1.0F - norm) * (sh - 4.0F);
        }
        // Subtle translucent area fill under sparkline via paired triangles.
        for (std::size_t k = 0U; k + 1U < pts; ++k) {
          push_triangle(scene, px[k], py[k], px[k + 1U], py[k + 1U], px[k + 1U], base_y, area_col);
          push_triangle(scene, px[k], py[k], px[k + 1U], base_y, px[k], base_y, area_col);
        }
        for (std::size_t k = 0U; k + 1U < pts; ++k) {
          push_line(scene, px[k], py[k], px[k + 1U], py[k + 1U], 1.65F, spark_col);
        }
        // Crisp terminal point dot.
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{px.back() - 2.6F, py.back() - 2.6F, 5.2F, 5.2F},
            .fill = spark_col,
        });
        scene.tooltips.push_back(IuiTooltipZone{
            .rect = Rect{sx0 - 2.0F, sy0 - 2.0F, spark_w + 4.0F, sh + 4.0F},
            .text = std::format("{} · min {} · max {} · latest {}",
                                item.label,
                                format_compact_number(mn),
                                format_compact_number(mx),
                                format_compact_number(item.sparkline.back())),
            .hover_fill = pal.hover_bg.with_alpha(0.35F),
        });
      }

      iy += value_h;

      // Bottom metadata row: delta pill + secondary caption.
      if (any_bottom) {
        iy += 6.0F;
        float bx = inner_x;
        if (!item.delta.empty()) {
          const float dw = measure_pill_w(measurer, item.delta, false);
          push_pill(scene, measurer, bx, iy + 1.0F, 18.0F, item.delta, tc.bg, tc.fg, false);
          bx += dw + 6.0F;
        }
        if (!item.sub.empty()) {
          const float rem = std::max(0.0F, inner_x + inner_w - bx);
          if (rem >= 24.0F) {
            const std::string sub = truncate_text(measurer, item.sub, type::meta, FontStyle::regular, rem);
            push_label(scene, measurer, bx, iy, bottom_h, sub, type::meta, FontStyle::regular, pal.muted);
          }
        }
        iy += bottom_h;
      }

      // Optional thin progress bar pinned near tile bottom.
      if (item.progress.has_value()) {
        const float py_bar = ty + tile_h - kPadY - 3.5F;
        const float frac = std::clamp(*item.progress, 0.0F, 1.0F);
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::rect,
            .rect = Rect{inner_x, py_bar, inner_w, 3.5F},
            .radius = 2.0F,
            .fill = pal.line_soft,
        });
        const Color fill_col = (frac >= 0.99F || item.tone == SemanticTone::good)
                                   ? pal.green
                                   : ((item.tone == SemanticTone::bad)
                                          ? pal.red
                                          : ((item.tone == SemanticTone::warn) ? pal.amber : pal.blue));
        if (frac > 0.005F) {
          scene.primitives.push_back(IuiPrimitive{
              .kind = IuiPrimitive::Kind::rect,
              .rect = Rect{inner_x, py_bar, std::max(4.0F, inner_w * frac), 3.5F},
              .radius = 2.0F,
              .fill = fill_col,
          });
        }
      }

      if (!scene.plain.empty() && scene.plain.back() != '\n') {
        scene.plain.push_back('\n');
      }
    }
    cur_y += tile_h;
  }

  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

// ---------------------------------------------------------------------------
// 2. Native Pure-Vulkan Chart Layout (bar, hbar, line, area, donut)
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene layout_chart(const ChartBlock& blk,
                                    const IuiPalette& pal,
                                    TextMeasurer& measurer,
                                    float eff_w) {
  IuiScene scene{};
  constexpr float kPadX = 16.0F;
  constexpr float kPadY = 14.0F;

  // Placeholder card rect at index 0; height finalized at the end.
  scene.primitives.push_back(IuiPrimitive{
      .kind = IuiPrimitive::Kind::rect,
      .rect = Rect{0.0F, 0.0F, eff_w, 120.0F},
      .radius = kTileRadius,
      .fill = pal.panel_bg,
      .border = pal.line_soft,
      .border_w = 1.0F,
  });

  const float inner_x = kPadX;
  const float inner_w = std::max(120.0F, eff_w - kPadX * 2.0F);
  float cur_y = kPadY;

  // Title + optional unit pill on right.
  if (!blk.title.empty() || !blk.unit.empty()) {
    float unit_w = 0.0F;
    if (!blk.unit.empty()) {
      const std::string unit_lbl = blk.unit;
      unit_w = measurer.advance(unit_lbl, type::meta, FontStyle::medium);
      push_label(scene,
                 measurer,
                 inner_x + inner_w - unit_w,
                 cur_y + 1.0F,
                 18.0F,
                 unit_lbl,
                 type::meta,
                 FontStyle::medium,
                 pal.muted,
                 false);
      unit_w += 10.0F;
    }
    if (!blk.title.empty()) {
      const std::string t = truncate_text(measurer, blk.title, type::ui, FontStyle::semibold, inner_w - unit_w);
      push_label(scene, measurer, inner_x, cur_y, 20.0F, t, type::ui, FontStyle::semibold, pal.text);
      scene.plain.push_back('\n');
    }
    cur_y += 26.0F;
  }

  const auto series_color = [&](std::size_t idx) noexcept -> Color {
    const std::uint8_t ci =
        (idx < blk.series.size() && blk.series[idx].color_index.has_value())
            ? *blk.series[idx].color_index
            : static_cast<std::uint8_t>(idx);
    return pal.chart_colors[ci % pal.chart_colors.size()];
  };

  // Multi-series wrapped legend (for bar/hbar/line/area when >1 series).
  if (blk.chart_kind != ChartKind::donut && blk.series.size() > 1U) {
    float lx = inner_x;
    for (std::size_t s = 0U; s < blk.series.size(); ++s) {
      const std::string sname = blk.series[s].name.empty() ? std::format("Series {}", s + 1U) : blk.series[s].name;
      const float sw = 8.0F + 6.0F + measurer.advance(sname, type::meta, FontStyle::medium);
      if (lx > inner_x && lx + sw > inner_x + inner_w) {
        lx = inner_x;
        cur_y += 18.0F;
      }
      const Color col = series_color(s);
      if (blk.series[s].hatched) {
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::rect_hatched,
            .rect = Rect{lx, cur_y + 4.0F, 8.0F, 8.0F},
            .aux = {4.5F, 0.40F, 0.78539816F, 0.0F, 0.0F, 0.0F},
            .radius = 2.0F,
            .fill = col,
            .border = pal.chart_hatch,
        });
      } else {
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::rect,
            .rect = Rect{lx, cur_y + 4.0F, 8.0F, 8.0F},
            .radius = 2.0F,
            .fill = col,
        });
      }
      push_label(scene, measurer, lx + 14.0F, cur_y, 16.0F, sname, type::meta, FontStyle::medium, pal.subtext, false);
      lx += sw + 14.0F;
    }
    cur_y += 24.0F;
  }

  const std::size_t n_pts = blk.labels.size();
  const auto val_at = [&](std::size_t s, std::size_t i) noexcept -> double {
    if (s >= blk.series.size() || i >= blk.series[s].values.size()) {
      return 0.0;
    }
    const double v = blk.series[s].values[i];
    return std::isfinite(v) ? std::max(0.0, v) : 0.0;
  };

  if (blk.chart_kind == ChartKind::donut) {
    // Donut / Ring chart with crisp angular gap, centered total KPI, and right-aligned tabular legend.
    double total = 0.0;
    for (std::size_t i = 0U; i < n_pts; ++i) {
      total += val_at(0U, i);
    }
    if (total <= 0.0) {
      total = 1.0;
    }

    const bool side_by_side = inner_w >= 380.0F;
    const float outer_r = side_by_side ? std::clamp(inner_w * 0.145F, 44.0F, 64.0F) : 52.0F;
    const float thick = std::clamp(outer_r * 0.28F, 11.0F, 16.0F);
    const float mid_r = outer_r - thick * 0.5F;
    const float cx = side_by_side ? (inner_x + outer_r + 10.0F) : (inner_x + inner_w * 0.5F);
    const float cy = cur_y + outer_r + 4.0F;

    // Quiet track ring underneath for optical precision.
    push_ring(scene, cx, cy, mid_r, thick, pal.line_soft.with_alpha(0.55F));

    std::size_t positive_slices = 0U;
    for (std::size_t i = 0U; i < n_pts; ++i) {
      if (val_at(0U, i) > 0.0) {
        ++positive_slices;
      }
    }

    constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
    float angle = -std::numbers::pi_v<float> * 0.5F;
    // Account for `sdArc`'s rounded semicircular endcap subtending `halfThick / mid_r` rad at each end.
    const float cap_angle = (thick * 0.52F) / std::max(10.0F, mid_r);
    const float desired_trim = cap_angle + 0.025F;

    for (std::size_t i = 0U; i < n_pts; ++i) {
      const double v = val_at(0U, i);
      if (v <= 0.0) {
        continue;
      }
      const float frac = static_cast<float>(v / total);
      const float full_sweep = frac * kTwoPi;
      const Color col = pal.chart_colors[i % pal.chart_colors.size()];
      float start_a = angle;
      float draw_sweep = full_sweep;
      if (positive_slices > 1U) {
        const float trim = std::min(full_sweep * 0.32F, desired_trim);
        start_a += trim;
        draw_sweep = std::max(0.015F, full_sweep - trim * 2.0F);
      }
      push_arc(scene, cx, cy, mid_r, start_a, draw_sweep, thick, col);
      angle += full_sweep;
    }

    // Centered KPI total inside the ring.
    const std::string total_str = format_compact_number(total, blk.unit);
    const float tot_pt = outer_r >= 56.0F ? type::title : type::body;
    const float tot_w = measurer.advance(total_str, tot_pt, FontStyle::bold);
    push_label(scene, measurer, cx - tot_w * 0.5F, cy - tot_pt * 0.85F, tot_pt * 1.25F, total_str, tot_pt, FontStyle::bold, pal.text, false);
    const std::string total_cap = "Total";
    const float cap_w = measurer.advance(total_cap, type::meta, FontStyle::regular);
    push_label(scene, measurer, cx - cap_w * 0.5F, cy + 4.0F, 14.0F, total_cap, type::meta, FontStyle::regular, pal.muted, false);

    // Tabular legend rows.
    const float leg_x = side_by_side ? (cx + outer_r + 28.0F) : inner_x;
    const float leg_w = side_by_side ? std::max(120.0F, inner_x + inner_w - leg_x) : inner_w;
    constexpr float kRowH = 24.0F;
    const float total_leg_h = static_cast<float>(n_pts) * kRowH;
    float ly = side_by_side ? (cur_y + std::max(0.0F, (outer_r * 2.0F + 8.0F - total_leg_h) * 0.5F))
                            : (cy + outer_r + 16.0F);

    bool uniform_one_decimal = false;
    for (std::size_t i = 0U; i < n_pts; ++i) {
      const double v = val_at(0U, i);
      if (v < 100.0 && std::abs(v - std::round(v)) >= 1e-4) {
        uniform_one_decimal = true;
        break;
      }
    }

    for (std::size_t i = 0U; i < n_pts; ++i) {
      const double v = val_at(0U, i);
      const double pct = (v / total) * 100.0;
      const Color col = pal.chart_colors[i % pal.chart_colors.size()];
      const std::string val_s = format_compact_number(v, blk.unit, uniform_one_decimal);
      const std::string pct_s = std::format("{:.1f}%", pct);

      scene.primitives.push_back(IuiPrimitive{
          .kind = IuiPrimitive::Kind::rect,
          .rect = Rect{leg_x, ly + (kRowH - 8.0F) * 0.5F, 8.0F, 8.0F},
          .radius = 2.5F,
          .fill = col,
      });

      const float pct_w = measurer.advance(pct_s, type::meta, FontStyle::medium);
      const float val_w = measurer.advance(val_s, type::label, FontStyle::semibold);
      const float right_reserve = pct_w + val_w + 18.0F;
      const std::string lbl = truncate_text(measurer, blk.labels[i], type::label, FontStyle::medium, std::max(40.0F, leg_w - 16.0F - right_reserve));

      push_label(scene, measurer, leg_x + 15.0F, ly, kRowH, lbl, type::label, FontStyle::medium, pal.text);
      push_label(scene, measurer, leg_x + leg_w - pct_w - 10.0F - val_w, ly, kRowH, val_s, type::label, FontStyle::semibold, pal.text);
      push_label(scene, measurer, leg_x + leg_w - pct_w, ly, kRowH, pct_s, type::meta, FontStyle::medium, pal.muted);
      scene.plain.push_back('\n');

      scene.tooltips.push_back(IuiTooltipZone{
          .rect = Rect{leg_x - 4.0F, ly, leg_w + 8.0F, kRowH},
          .text = std::format("{}: {} ({:.1f}%)", blk.labels[i], val_s, pct),
          .hover_fill = pal.hover_bg.with_alpha(0.55F),
      });
      ly += kRowH;
    }

    cur_y = std::max(cy + outer_r + 8.0F, ly) + kPadY;
  } else if (blk.chart_kind == ChartKind::hbar) {
    // Horizontal ranked bar chart (great for long labels / CJK / file names).
    double raw_max = 0.0;
    double sum_total = 0.0;
    for (std::size_t i = 0U; i < n_pts; ++i) {
      double row_v = 0.0;
      for (std::size_t s = 0U; s < blk.series.size(); ++s) {
        row_v = blk.stacked ? (row_v + val_at(s, i)) : std::max(row_v, val_at(s, i));
      }
      raw_max = std::max(raw_max, row_v);
      sum_total += val_at(0U, i);
    }
    const double ceil_v = nice_axis_ceiling(raw_max);

    float max_lbl_w = 56.0F;
    float max_val_w = 38.0F;
    for (std::size_t i = 0U; i < n_pts; ++i) {
      max_lbl_w = std::max(max_lbl_w, measurer.advance(blk.labels[i], type::label, FontStyle::medium));
      double tip_v = 0.0;
      for (std::size_t s = 0U; s < blk.series.size(); ++s) {
        tip_v = blk.stacked ? (tip_v + val_at(s, i)) : std::max(tip_v, val_at(s, i));
      }
      max_val_w = std::max(max_val_w, measurer.advance(format_compact_number(tip_v, blk.unit), type::meta, FontStyle::semibold));
    }
    const float label_col_w = std::min(max_lbl_w + 8.0F, inner_w * 0.34F);
    const float bar_x = inner_x + label_col_w + 8.0F;
    const float bar_max_w = std::max(60.0F, inner_w - label_col_w - max_val_w - 22.0F);

    const std::size_t n_ser = blk.series.size();
    const bool multi_group = (n_ser > 1U && !blk.stacked);
    const float bar_h = multi_group ? 10.0F : 16.0F;
    const float row_h = multi_group ? (static_cast<float>(n_ser) * (bar_h + 3.0F) + 8.0F) : 28.0F;

    for (std::size_t i = 0U; i < n_pts; ++i) {
      const float ry = cur_y;
      const std::string lbl = truncate_text(measurer, blk.labels[i], type::label, FontStyle::medium, label_col_w);
      push_label(scene, measurer, inner_x, ry, row_h, lbl, type::label, FontStyle::medium, pal.text);

      std::string tip = blk.labels[i];
      if (!multi_group) {
        const float by = ry + (row_h - bar_h) * 0.5F;
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::rect,
            .rect = Rect{bar_x, by, bar_max_w, bar_h},
            .radius = 4.0F,
            .fill = pal.line_soft.with_alpha(0.55F),
        });
        float acc_x = bar_x;
        double row_sum = 0.0;
        for (std::size_t s = 0U; s < n_ser; ++s) {
          const double v = val_at(s, i);
          row_sum += v;
          const float bw = static_cast<float>((v / ceil_v) * static_cast<double>(bar_max_w));
          if (bw > 0.5F) {
            const Color col = (n_ser == 1U) ? pal.chart_colors[i % pal.chart_colors.size()] : series_color(s);
            if (blk.series[s].hatched) {
              scene.primitives.push_back(IuiPrimitive{
                  .kind = IuiPrimitive::Kind::rect_hatched,
                  .rect = Rect{acc_x, by, bw, bar_h},
                  .aux = {5.5F, 0.38F, 0.78539816F, 0.0F, 0.0F, 0.0F},
                  .radius = 4.0F,
                  .fill = col,
                  .border = pal.chart_hatch,
              });
            } else {
              scene.primitives.push_back(IuiPrimitive{
                  .kind = IuiPrimitive::Kind::rect,
                  .rect = Rect{acc_x, by, bw, bar_h},
                  .radius = 4.0F,
                  .fill = col,
              });
            }
            acc_x += bw;
          }
          if (n_ser > 1U) {
            tip.append(std::format("\n{}: {}", blk.series[s].name, format_compact_number(v, blk.unit)));
          }
        }
        const std::string vs = format_compact_number(row_sum, blk.unit);
        push_label(scene, measurer, bar_x + bar_max_w + 10.0F, ry, row_h, vs, type::meta, FontStyle::semibold, pal.subtext);
        if (n_ser == 1U) {
          const double share = sum_total > 0.0 ? (row_sum / sum_total) * 100.0 : 0.0;
          tip = std::format("{}: {} ({:.1f}%)", blk.labels[i], vs, share);
        }
      } else {
        float by = ry + 4.0F;
        for (std::size_t s = 0U; s < n_ser; ++s) {
          const double v = val_at(s, i);
          const float bw = std::max(2.0F, static_cast<float>((v / ceil_v) * static_cast<double>(bar_max_w)));
          const Color col = series_color(s);
          scene.primitives.push_back(IuiPrimitive{
              .kind = IuiPrimitive::Kind::rect,
              .rect = Rect{bar_x, by, bw, bar_h},
              .radius = 3.0F,
              .fill = col,
          });
          tip.append(std::format("\n{}: {}", blk.series[s].name, format_compact_number(v, blk.unit)));
          by += bar_h + 3.0F;
        }
        const std::string vs = format_compact_number(val_at(n_ser - 1U, i), blk.unit);
        push_label(scene, measurer, bar_x + bar_max_w + 10.0F, ry, row_h, vs, type::meta, FontStyle::semibold, pal.subtext);
      }

      scene.plain.push_back('\n');
      scene.tooltips.push_back(IuiTooltipZone{
          .rect = Rect{inner_x - 4.0F, ry, inner_w + 8.0F, row_h},
          .text = std::move(tip),
          .hover_fill = pal.hover_bg.with_alpha(0.45F),
      });
      cur_y += row_h + 2.0F;
    }
    cur_y += kPadY - 2.0F;
  } else {
    // Vertical Cartesian charts: `bar` (grouped/stacked), `line`, `area`.
    double raw_max = 0.0;
    for (std::size_t i = 0U; i < n_pts; ++i) {
      if (blk.stacked && blk.chart_kind == ChartKind::bar) {
        double sum = 0.0;
        for (std::size_t s = 0U; s < blk.series.size(); ++s) {
          sum += val_at(s, i);
        }
        raw_max = std::max(raw_max, sum);
      } else {
        for (std::size_t s = 0U; s < blk.series.size(); ++s) {
          raw_max = std::max(raw_max, val_at(s, i));
        }
      }
    }
    const double ceil_v = nice_axis_ceiling(raw_max);

    constexpr int kTicks = 4;
    float y_axis_w = 28.0F;
    std::array<std::string, kTicks + 1> tick_labels{};
    for (int t = 0; t <= kTicks; ++t) {
      const double tv = ceil_v * (static_cast<double>(t) / static_cast<double>(kTicks));
      tick_labels[static_cast<std::size_t>(t)] = format_compact_number(tv);
      y_axis_w = std::max(y_axis_w, measurer.advance(tick_labels[static_cast<std::size_t>(t)], type::meta, FontStyle::regular));
    }

    const float plot_x = inner_x + y_axis_w + 10.0F;
    const float plot_y = cur_y + 4.0F;
    const float plot_w = std::max(80.0F, inner_x + inner_w - plot_x - 4.0F);
    const float plot_h = 152.0F;
    const float plot_bottom = plot_y + plot_h;

    // Horizontal 4-step dashed gridlines + baseline + right-aligned tabular Y ticks.
    for (int t = 0; t <= kTicks; ++t) {
      const float frac = static_cast<float>(t) / static_cast<float>(kTicks);
      const float gy = plot_bottom - frac * plot_h;
      if (t == 0) {
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::divider,
            .rect = Rect{plot_x, gy, plot_w, 1.0F},
            .fill = pal.line,
        });
      } else {
        push_dashed_line(scene, plot_x, gy, plot_x + plot_w, gy, 1.0F, pal.line.with_alpha(0.65F), 3.0F, 4.0F);
      }
      const auto& tl = tick_labels[static_cast<std::size_t>(t)];
      const float tw = measurer.advance(tl, type::meta, FontStyle::regular);
      push_label(scene, measurer, plot_x - 8.0F - tw, gy - 7.0F, 14.0F, tl, type::meta, FontStyle::regular, pal.muted, false);
    }

    const std::size_t n_ser = blk.series.size();
    const float slot_w = plot_w / static_cast<float>(std::max<std::size_t>(1U, n_pts));

    if (blk.chart_kind == ChartKind::bar) {
      const float group_pad = std::clamp(slot_w * 0.18F, 4.0F, 18.0F);
      const float group_w = std::max(8.0F, slot_w - group_pad * 2.0F);
      const float inner_gap = (n_ser > 1U && !blk.stacked) ? std::min(4.0F, group_w * 0.08F) : 0.0F;
      const float bar_w =
          blk.stacked ? group_w
                      : std::max(4.0F, (group_w - inner_gap * static_cast<float>(n_ser - 1U)) / static_cast<float>(n_ser));

      for (std::size_t i = 0U; i < n_pts; ++i) {
        const float gx = plot_x + static_cast<float>(i) * slot_w + group_pad;
        float stack_y = plot_bottom;
        std::string tip = blk.labels[i];
        for (std::size_t s = 0U; s < n_ser; ++s) {
          const double v = val_at(s, i);
          const float bh = static_cast<float>((v / ceil_v) * static_cast<double>(plot_h));
          const Color col = (n_ser == 1U) ? pal.chart_colors[i % pal.chart_colors.size()] : series_color(s);
          const float bx = blk.stacked ? gx : (gx + static_cast<float>(s) * (bar_w + inner_gap));
          const float by = blk.stacked ? (stack_y - bh) : (plot_bottom - bh);
          if (bh > 0.5F) {
            if (blk.series[s].hatched) {
              scene.primitives.push_back(IuiPrimitive{
                  .kind = IuiPrimitive::Kind::rect_hatched,
                  .rect = Rect{bx, by, bar_w, bh},
                  .aux = {5.5F, 0.38F, 0.78539816F, 0.0F, 0.0F, 0.0F},
                  .radius = std::min(4.0F, bar_w * 0.35F),
                  .fill = col,
                  .border = pal.chart_hatch,
              });
            } else {
              scene.primitives.push_back(IuiPrimitive{
                  .kind = IuiPrimitive::Kind::rect,
                  .rect = Rect{bx, by, bar_w, bh},
                  .radius = std::min(4.0F, bar_w * 0.35F),
                  .fill = col,
              });
            }
          }
          if (blk.stacked) {
            stack_y -= bh;
          }
          const std::string vs = format_compact_number(v, blk.unit);
          if (n_ser > 1U) {
            tip.append(std::format("\n{}: {}", blk.series[s].name.empty() ? std::format("S{}", s + 1U) : blk.series[s].name, vs));
          } else {
            tip = std::format("{}: {}", blk.labels[i], vs);
          }
        }
        scene.tooltips.push_back(IuiTooltipZone{
            .rect = Rect{plot_x + static_cast<float>(i) * slot_w, plot_y, slot_w, plot_h},
            .text = std::move(tip),
            .hover_fill = pal.text.with_alpha(pal.dark ? 0.055F : 0.04F),
        });
      }
    } else {
      // `line` and `area` charts.
      const auto x_for = [&](std::size_t i) noexcept -> float {
        if (n_pts <= 1U) {
          return plot_x + plot_w * 0.5F;
        }
        return plot_x + (static_cast<float>(i) + 0.5F) * slot_w;
      };
      for (std::size_t s = 0U; s < n_ser; ++s) {
        const Color col = series_color(s);
        const Color fill_col = col.with_alpha(pal.dark ? 0.17F : 0.12F);
        std::vector<float> px(n_pts);
        std::vector<float> py(n_pts);
        for (std::size_t i = 0U; i < n_pts; ++i) {
          px[i] = x_for(i);
          py[i] = plot_bottom - static_cast<float>((val_at(s, i) / ceil_v) * static_cast<double>(plot_h));
        }
        if (blk.chart_kind == ChartKind::area && n_pts >= 2U) {
          for (std::size_t i = 0U; i + 1U < n_pts; ++i) {
            push_triangle(scene, px[i], py[i], px[i + 1U], py[i + 1U], px[i + 1U], plot_bottom, fill_col);
            push_triangle(scene, px[i], py[i], px[i + 1U], plot_bottom, px[i], plot_bottom, fill_col);
          }
        }
        for (std::size_t i = 0U; i + 1U < n_pts; ++i) {
          push_line(scene, px[i], py[i], px[i + 1U], py[i + 1U], 2.0F, col);
        }
        for (std::size_t i = 0U; i < n_pts; ++i) {
          scene.primitives.push_back(IuiPrimitive{
              .kind = IuiPrimitive::Kind::circle,
              .rect = Rect{px[i] - 3.2F, py[i] - 3.2F, 6.4F, 6.4F},
              .fill = col,
              .border = pal.panel_bg,
              .border_w = 1.2F,
          });
        }
      }
      for (std::size_t i = 0U; i < n_pts; ++i) {
        std::string tip = blk.labels[i];
        for (std::size_t s = 0U; s < n_ser; ++s) {
          const std::string vs = format_compact_number(val_at(s, i), blk.unit);
          if (n_ser > 1U) {
            tip.append(std::format("\n{}: {}", blk.series[s].name.empty() ? std::format("S{}", s + 1U) : blk.series[s].name, vs));
          } else {
            tip = std::format("{}: {}", blk.labels[i], vs);
          }
        }
        scene.tooltips.push_back(IuiTooltipZone{
            .rect = Rect{plot_x + static_cast<float>(i) * slot_w, plot_y, slot_w, plot_h},
            .text = std::move(tip),
            .hover_fill = pal.text.with_alpha(pal.dark ? 0.055F : 0.04F),
        });
      }
    }

    // X-axis category labels with automatic stride skipping to prevent overlap.
    const std::size_t max_labels = std::max<std::size_t>(1U, static_cast<std::size_t>(plot_w / 54.0F));
    const std::size_t stride = std::max<std::size_t>(1U, (n_pts + max_labels - 1U) / max_labels);
    const float x_lbl_y = plot_bottom + 6.0F;
    for (std::size_t i = 0U; i < n_pts; i += stride) {
      const float cx = plot_x + (static_cast<float>(i) + 0.5F) * slot_w;
      const float avail = slot_w * static_cast<float>(stride) - 4.0F;
      const std::string lbl = truncate_text(measurer, blk.labels[i], type::meta, FontStyle::regular, std::max(28.0F, avail));
      const float lw = measurer.advance(lbl, type::meta, FontStyle::regular);
      const float lx = std::clamp(cx - lw * 0.5F, plot_x, std::max(plot_x, plot_x + plot_w - lw));
      push_label(scene, measurer, lx, x_lbl_y, 16.0F, lbl, type::meta, FontStyle::regular, pal.muted, false);
    }

    // Populate clean plain-text data summary for selection/copy.
    for (std::size_t i = 0U; i < n_pts; ++i) {
      if (!scene.plain.empty() && scene.plain.back() != '\n') {
        scene.plain.push_back('\n');
      }
      scene.plain.append(blk.labels[i]);
      for (std::size_t s = 0U; s < n_ser; ++s) {
        scene.plain.push_back('\t');
        scene.plain.append(format_compact_number(val_at(s, i), blk.unit));
      }
    }

    cur_y = x_lbl_y + 18.0F + kPadY;
  }

  scene.primitives[0].rect.h = cur_y;
  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

// ---------------------------------------------------------------------------
// 3. Frameless Status-Coded Vertical Steps / Timeline Layout
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene layout_steps(const StepsBlock& blk,
                                    const IuiPalette& pal,
                                    TextMeasurer& measurer,
                                    float eff_w) {
  IuiScene scene{};
  float cur_y = 0.0F;

  if (!blk.title.empty()) {
    push_label(scene, measurer, 0.0F, cur_y, 20.0F, blk.title, type::ui, FontStyle::semibold, pal.text);
    scene.plain.push_back('\n');
    cur_y += 28.0F;
  }

  constexpr float kNodeCx = 10.0F;
  constexpr float kNodeR = 9.0F;
  constexpr float kBodyX = 30.0F;
  constexpr float kStepGap = 14.0F;
  const float body_w = std::max(80.0F, eff_w - kBodyX);
  const FontMetrics title_fm = measurer.metrics(type::body, FontStyle::semibold);
  const float title_lh = std::max(title_fm.line_height, type::body * 1.42F);
  const FontMetrics detail_fm = measurer.metrics(type::ui, FontStyle::regular);
  const float detail_lh = std::max(detail_fm.line_height, type::ui * 1.48F);

  std::vector<float> node_cys;
  node_cys.reserve(blk.steps.size());

  // First pass: measure step blocks & node centers so vertical connector rails render behind nodes.
  struct StepLayoutScratch {
    float top_y{0.0F};
    float node_cy{0.0F};
    std::vector<RichLine> detail_lines{};
    float meta_w{0.0F};
  };
  std::vector<StepLayoutScratch> rows;
  rows.reserve(blk.steps.size());

  for (std::size_t i = 0U; i < blk.steps.size(); ++i) {
    const StepItem& st = blk.steps[i];
    StepLayoutScratch sc{};
    sc.top_y = cur_y;
    sc.node_cy = cur_y + title_lh * 0.5F;
    sc.meta_w = st.meta.empty() ? 0.0F : (measurer.advance(st.meta, type::meta, FontStyle::medium) + 10.0F);
    float h = title_lh;
    if (!st.detail.empty()) {
      sc.detail_lines = wrap_rich_text(measurer, st.detail, type::ui, body_w);
      h += 3.0F + static_cast<float>(sc.detail_lines.size()) * detail_lh;
    }
    node_cys.push_back(sc.node_cy);
    rows.push_back(std::move(sc));
    cur_y += h + (i + 1U < blk.steps.size() ? kStepGap : 0.0F);
  }

  // Emit vertical connector rails behind status nodes.
  for (std::size_t i = 0U; i + 1U < blk.steps.size(); ++i) {
    const float y0 = node_cys[i] + kNodeR + 2.0F;
    const float y1 = node_cys[i + 1U] - kNodeR - 2.0F;
    if (y1 > y0 + 1.0F) {
      const Color rail_col = (blk.steps[i].status == StepStatus::done) ? pal.green.with_alpha(0.65F) : pal.line;
      push_line(scene, kNodeCx, y0, kNodeCx, y1, 1.5F, rail_col);
    }
  }

  // Emit status nodes + text runs.
  for (std::size_t i = 0U; i < blk.steps.size(); ++i) {
    const StepItem& st = blk.steps[i];
    const auto& sc = rows[i];
    const float cy = sc.node_cy;

    Color meta_col = pal.muted;
    Color title_col = pal.text;
    switch (st.status) {
      case StepStatus::done:
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{kNodeCx - kNodeR, cy - kNodeR, kNodeR * 2.0F, kNodeR * 2.0F},
            .fill = pal.green,
        });
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::icon,
            .rect = Rect{kNodeCx - 5.5F, cy - 5.5F, 11.0F, 11.0F},
            .fill = hex(0xFFFFFF),
            .icon = IconKind::check,
        });
        meta_col = pal.green;
        break;
      case StepStatus::active:
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{kNodeCx - kNodeR, cy - kNodeR, kNodeR * 2.0F, kNodeR * 2.0F},
            .fill = pal.blue_soft,
        });
        push_ring(scene, kNodeCx, cy, kNodeR - 1.0F, 1.8F, pal.blue);
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{kNodeCx - 3.2F, cy - 3.2F, 6.4F, 6.4F},
            .fill = pal.blue,
        });
        meta_col = pal.blue;
        break;
      case StepStatus::warn:
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{kNodeCx - kNodeR, cy - kNodeR, kNodeR * 2.0F, kNodeR * 2.0F},
            .fill = pal.amber_soft,
        });
        push_ring(scene, kNodeCx, cy, kNodeR - 1.0F, 1.8F, pal.amber);
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{kNodeCx - 3.2F, cy - 3.2F, 6.4F, 6.4F},
            .fill = pal.amber,
        });
        meta_col = pal.amber;
        break;
      case StepStatus::error:
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{kNodeCx - kNodeR, cy - kNodeR, kNodeR * 2.0F, kNodeR * 2.0F},
            .fill = pal.red,
        });
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::icon,
            .rect = Rect{kNodeCx - 5.5F, cy - 5.5F, 11.0F, 11.0F},
            .fill = hex(0xFFFFFF),
            .icon = IconKind::close,
        });
        meta_col = pal.red;
        break;
      case StepStatus::pending:
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::circle,
            .rect = Rect{kNodeCx - kNodeR, cy - kNodeR, kNodeR * 2.0F, kNodeR * 2.0F},
            .fill = pal.canvas_bg,
        });
        push_ring(scene, kNodeCx, cy, kNodeR - 1.0F, 1.5F, pal.line);
        title_col = lerp_color(pal.text, pal.muted, 0.30F);
        break;
    }

    const float title_budget = std::max(60.0F, body_w - sc.meta_w);
    const std::string title_txt = truncate_text(measurer, st.title, type::body, FontStyle::semibold, title_budget);
    push_label(scene, measurer, kBodyX, sc.top_y, title_lh, title_txt, type::body, FontStyle::semibold, title_col);

    if (!st.meta.empty()) {
      const float mw = measurer.advance(st.meta, type::meta, FontStyle::medium);
      push_label(scene, measurer, eff_w - mw, sc.top_y, title_lh, st.meta, type::meta, FontStyle::medium, meta_col);
    }

    float dy = sc.top_y + title_lh + 3.0F;
    for (const RichLine& dline : sc.detail_lines) {
      push_rich_line(scene, measurer, kBodyX, dy, detail_lh, dline, type::ui, pal, pal.subtext);
      dy += detail_lh;
    }
    if (!scene.plain.empty() && scene.plain.back() != '\n') {
      scene.plain.push_back('\n');
    }
  }

  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

// ---------------------------------------------------------------------------
// 4. Structured Comparison / Feature Cards Grid (Equalized Row Heights)
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene layout_cards(const CardsBlock& blk,
                                    const IuiPalette& pal,
                                    TextMeasurer& measurer,
                                    float eff_w) {
  IuiScene scene{};
  float cur_y = 0.0F;

  if (!blk.title.empty()) {
    push_label(scene, measurer, 0.0F, cur_y, 20.0F, blk.title, type::ui, FontStyle::semibold, pal.text);
    scene.plain.push_back('\n');
    cur_y += 26.0F;
  }

  const std::size_t n = blk.items.size();
  constexpr float kGap = 12.0F;
  std::size_t cols =
      (blk.columns > 0) ? static_cast<std::size_t>(std::clamp(blk.columns, 1, 3)) : (n == 3U ? 3U : 2U);
  cols = std::min(cols, n);
  if (eff_w < 460.0F) {
    cols = 1U;
  } else if (cols == 3U && eff_w < 620.0F) {
    cols = 2U;
  }
  const float card_w = (eff_w - kGap * static_cast<float>(cols - 1U)) / static_cast<float>(cols);
  constexpr float kPadX = 14.0F;
  constexpr float kPadY = 14.0F;
  const float inner_w = std::max(60.0F, card_w - kPadX * 2.0F);
  const float sub_lh = std::max(measurer.metrics(type::label, FontStyle::regular).line_height, type::label * 1.45F);
  const float pt_lh = std::max(measurer.metrics(type::ui, FontStyle::regular).line_height, type::ui * 1.45F);

  struct CardMeasure {
    std::vector<RichLine> sub_lines{};
    std::vector<std::vector<RichLine>> point_lines{};
    float height{0.0F};
  };

  for (std::size_t row_start = 0U; row_start < n; row_start += cols) {
    const std::size_t row_end = std::min(n, row_start + cols);
    if (row_start > 0U) {
      cur_y += kGap;
    }

    std::vector<CardMeasure> meas;
    meas.reserve(row_end - row_start);
    float row_h = 0.0F;

    for (std::size_t i = row_start; i < row_end; ++i) {
      const CardItem& item = blk.items[i];
      CardMeasure cm{};
      float h = kPadY + 20.0F;  // title row
      if (!item.subtitle.empty()) {
        cm.sub_lines = wrap_rich_text(measurer, item.subtitle, type::label, inner_w);
        h += 4.0F + static_cast<float>(cm.sub_lines.size()) * sub_lh;
      }
      if (!item.points.empty()) {
        h += 8.0F;
        cm.point_lines.reserve(item.points.size());
        for (std::size_t pi = 0U; pi < item.points.size(); ++pi) {
          auto pl = wrap_rich_text(measurer, item.points[pi], type::ui, std::max(40.0F, inner_w - 14.0F));
          h += static_cast<float>(pl.size()) * pt_lh + (pi + 1U < item.points.size() ? 4.0F : 0.0F);
          cm.point_lines.push_back(std::move(pl));
        }
      }
      if (!item.footer.empty()) {
        h += 12.0F + 1.0F + 8.0F + 16.0F;
      }
      h += kPadY;
      cm.height = h;
      row_h = std::max(row_h, h);
      meas.push_back(std::move(cm));
    }

    for (std::size_t i = row_start; i < row_end; ++i) {
      const std::size_t c = i - row_start;
      const CardItem& item = blk.items[i];
      const CardMeasure& cm = meas[c];
      const float cx = static_cast<float>(c) * (card_w + kGap);
      const float cy = cur_y;
      const ToneColors tc = tone_colors(item.tone, pal);
      const bool highlight = item.recommended || item.tone == SemanticTone::good;
      const Color border_col = highlight ? pal.green.with_alpha(0.55F) : pal.line_soft;

      scene.primitives.push_back(IuiPrimitive{
          .kind = IuiPrimitive::Kind::rect,
          .rect = Rect{cx, cy, card_w, row_h},
          .radius = kTileRadius,
          .fill = pal.panel_bg,
          .border = border_col,
          .border_w = highlight ? 1.25F : 1.0F,
      });

      const float ix = cx + kPadX;
      float iy = cy + kPadY;

      float badge_w = 0.0F;
      if (!item.badge.empty()) {
        badge_w = measure_pill_w(measurer, item.badge, false);
        if (badge_w < inner_w * 0.55F) {
          push_pill(scene, measurer, ix + inner_w - badge_w, iy + 1.0F, 18.0F, item.badge, tc.bg, tc.fg, false);
          badge_w += 8.0F;
        } else {
          badge_w = 0.0F;
        }
      }
      const std::string title_txt = truncate_text(measurer, item.title, type::ui, FontStyle::semibold, inner_w - badge_w);
      push_label(scene, measurer, ix, iy, 20.0F, title_txt, type::ui, FontStyle::semibold, pal.text);
      iy += 20.0F;

      if (!cm.sub_lines.empty()) {
        iy += 4.0F;
        for (const RichLine& sl : cm.sub_lines) {
          push_rich_line(scene, measurer, ix, iy, sub_lh, sl, type::label, pal, pal.muted);
          iy += sub_lh;
        }
      }

      if (!cm.point_lines.empty()) {
        iy += 8.0F;
        const Color dot_col = highlight ? pal.green : pal.muted;
        for (std::size_t pi = 0U; pi < cm.point_lines.size(); ++pi) {
          scene.primitives.push_back(IuiPrimitive{
              .kind = IuiPrimitive::Kind::circle,
              .rect = Rect{ix + 2.0F, iy + pt_lh * 0.5F - 2.0F, 4.0F, 4.0F},
              .fill = dot_col,
          });
          for (const RichLine& pl : cm.point_lines[pi]) {
            push_rich_line(scene, measurer, ix + 14.0F, iy, pt_lh, pl, type::ui, pal, pal.subtext);
            iy += pt_lh;
          }
          if (pi + 1U < cm.point_lines.size()) {
            iy += 4.0F;
          }
        }
      }

      if (!item.footer.empty()) {
        const float foot_div_y = cy + row_h - kPadY - 24.0F;
        scene.primitives.push_back(IuiPrimitive{
            .kind = IuiPrimitive::Kind::divider,
            .rect = Rect{ix, foot_div_y, inner_w, 1.0F},
            .fill = pal.line_soft,
        });
        const std::string ft = truncate_text(measurer, item.footer, type::meta, FontStyle::medium, inner_w);
        push_label(scene, measurer, ix, foot_div_y + 8.0F, 16.0F, ft, type::meta, FontStyle::medium, pal.muted);
      }

      if (!scene.plain.empty() && scene.plain.back() != '\n') {
        scene.plain.push_back('\n');
      }
    }

    cur_y += row_h;
  }

  scene.width = eff_w;
  scene.height = cur_y;
  return scene;
}

// ---------------------------------------------------------------------------
// 5. Interactive Action Pill Strip (`ui:actions` / `ui:choices`)
// ---------------------------------------------------------------------------

[[nodiscard]] IuiScene layout_actions(const ActionsBlock& blk,
                                      const IuiPalette& pal,
                                      TextMeasurer& measurer,
                                      float eff_w) {
  IuiScene scene{};
  float cur_y = 0.0F;

  if (!blk.prompt.empty()) {
    push_label(scene, measurer, 0.0F, cur_y, 18.0F, blk.prompt, type::meta, FontStyle::medium, pal.muted);
    scene.plain.push_back('\n');
    cur_y += 22.0F;
  }

  constexpr float kBtnH = 30.0F;
  constexpr float kGapX = 8.0F;
  constexpr float kGapY = 8.0F;
  constexpr float kPadLeft = 11.0F;
  constexpr float kIconSlot = 18.0F;
  constexpr float kPadRight = 12.0F;

  float bx = 0.0F;
  float max_right = 0.0F;
  for (const ActionItem& act : blk.items) {
    const float max_txt_w = std::max(40.0F, eff_w - kPadLeft - kIconSlot - kPadRight);
    const std::string lbl = truncate_text(measurer, act.label, type::label, FontStyle::medium, max_txt_w);
    const float bw = std::min(eff_w, kPadLeft + kIconSlot + measurer.advance(lbl, type::label, FontStyle::medium) + kPadRight);
    if (bx > 0.0F && bx + bw > eff_w + 0.5F) {
      bx = 0.0F;
      cur_y += kBtnH + kGapY;
    }
    scene.action_buttons.push_back(IuiActionButton{
        .rect = Rect{bx, cur_y, bw, kBtnH},
        .kind = act.kind,
        .label = lbl,
        .value = act.value,
        .primary = act.primary,
    });
    if (!scene.plain.empty() && scene.plain.back() != '\n') {
      scene.plain.append(" · ");
    }
    scene.plain.append(act.label);
    bx += bw + kGapX;
    max_right = std::max(max_right, bx - kGapX);
  }

  scene.width = std::min(eff_w, std::max(max_right, 80.0F));
  scene.height = cur_y + (blk.items.empty() ? 0.0F : kBtnH);
  return scene;
}

}  // namespace

IuiPalette IuiPalette::from_theme(const Theme& theme) noexcept {
  return IuiPalette{
      .dark = theme.dark,
      .on_accent = false,
      .canvas_bg = theme.surface,
      .panel_bg = theme.panel,
      .hover_bg = theme.hover,
      .text = theme.text,
      .subtext = theme.subtext,
      .muted = theme.muted,
      .accent = theme.accent,
      .on_accent_fg = theme.on_accent,
      .line = theme.line,
      .line_soft = theme.line_soft,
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
  };
}

IuiScene layout_iui(const IuiBlock& block,
                    const IuiPalette& palette,
                    TextMeasurer& measurer,
                    float max_width) {
  if (!block.valid()) {
    return {};
  }
  const float eff_w = std::max(kMinWidth, max_width);
  switch (block.kind) {
    case IuiKind::metrics:
      if (const auto* m = std::get_if<MetricsBlock>(&block.data)) {
        return layout_metrics(*m, palette, measurer, eff_w);
      }
      break;
    case IuiKind::chart:
      if (const auto* c = std::get_if<ChartBlock>(&block.data)) {
        return layout_chart(*c, palette, measurer, eff_w);
      }
      break;
    case IuiKind::steps:
      if (const auto* s = std::get_if<StepsBlock>(&block.data)) {
        return layout_steps(*s, palette, measurer, eff_w);
      }
      break;
    case IuiKind::cards:
      if (const auto* cd = std::get_if<CardsBlock>(&block.data)) {
        return layout_cards(*cd, palette, measurer, eff_w);
      }
      break;
    case IuiKind::actions:
      if (const auto* a = std::get_if<ActionsBlock>(&block.data)) {
        return layout_actions(*a, palette, measurer, eff_w);
      }
      break;
    case IuiKind::tabs:
    case IuiKind::unknown:
      break;
  }
  return {};
}

}  // namespace orangutan::vkui::iui
