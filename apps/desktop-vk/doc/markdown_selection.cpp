#include "doc/markdown_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "text/text_shaping.hpp"

namespace orangutan::vkui::md {
namespace {

enum class WordCharClass : std::uint8_t {
  space,
  word,
  cjk,
  punct
};

[[nodiscard]] WordCharClass classify_word_char(char32_t cp) noexcept {
  if (cp == U' ' || cp == U'\t' || cp == U'\n' || cp == U'\r') {
    return WordCharClass::space;
  }
  if (is_cjk_script(cp)) {
    return WordCharClass::cjk;
  }
  if (is_latin_or_digit(cp) || cp == U'_') {
    return WordCharClass::word;
  }
  return WordCharClass::punct;
}

[[nodiscard]] constexpr bool is_utf8_cont(char ch) noexcept {
  return (static_cast<unsigned char>(ch) & 0xC0U) == 0x80U;
}

/// Find the start byte offset of the codepoint ending at `pos` (`pos > 0`), matching `decode_utf8_codepoint`.
[[nodiscard]] std::size_t utf8_prev_codepoint_start(std::string_view utf8, std::size_t pos) noexcept {
  std::size_t p = pos - 1U;
  std::size_t steps = 0U;
  while (p > 0U && steps < 3U && is_utf8_cont(utf8[p])) {
    --p;
    ++steps;
  }
  const auto [cp, len] = decode_utf8_codepoint(utf8, p);
  static_cast<void>(cp);
  return (p + len == pos) ? p : (pos - 1U);
}

/// Snap `byte_offset` to the starting byte of its containing UTF-8 codepoint without allocating.
[[nodiscard]] std::size_t utf8_snap_codepoint_start(std::string_view utf8, std::size_t byte_offset) noexcept {
  const std::size_t n = utf8.size();
  if (byte_offset >= n) {
    return utf8_prev_codepoint_start(utf8, n);
  }
  if (!is_utf8_cont(utf8[byte_offset])) {
    return byte_offset;
  }
  std::size_t p = byte_offset;
  std::size_t steps = 0U;
  while (p > 0U && steps < 3U && is_utf8_cont(utf8[p])) {
    --p;
    ++steps;
  }
  const auto [cp, len] = decode_utf8_codepoint(utf8, p);
  static_cast<void>(cp);
  return (p + len > byte_offset) ? p : byte_offset;
}

}  // namespace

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
  for (std::size_t i = 0U; i < layout.blocks.size(); ++i) {
    const auto& blk = *layout.blocks[i];
    const std::uint32_t b_start = layout.block_plain_offset[i];
    const std::uint32_t b_end = b_start + static_cast<std::uint32_t>(blk.plain.size());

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
    const std::uint32_t local_end =
        std::min<std::uint32_t>(static_cast<std::uint32_t>(blk.plain.size()), clamped_end - b_start);
    out.append(std::string_view{blk.plain}.substr(local_start, local_end - local_start));
  }
  return out;
}

bool plain_text_equals(const DocLayout& layout,
                       std::uint32_t begin,
                       std::uint32_t end,
                       std::string_view expected) noexcept {
  if (begin >= end || layout.blocks.empty()) {
    return expected.empty();
  }
  const std::uint32_t clamped_end = std::min(end, layout.total_plain_bytes);
  if (begin >= clamped_end) {
    return expected.empty();
  }
  if (static_cast<std::size_t>(clamped_end - begin) != expected.size()) {
    return false;
  }

  std::size_t cursor = 0U;
  for (std::size_t i = 0U; i < layout.blocks.size(); ++i) {
    const auto& blk = *layout.blocks[i];
    const std::uint32_t b_start = layout.block_plain_offset[i];
    const std::uint32_t b_end = b_start + static_cast<std::uint32_t>(blk.plain.size());

    if (i > 0U && b_start > 0U && !blk.plain.empty()) {
      const std::uint32_t sep_pos = b_start - 1U;
      if (sep_pos >= begin && sep_pos < clamped_end) {
        if (cursor >= expected.size() || expected[cursor] != '\n') {
          return false;
        }
        ++cursor;
      }
    }
    if (b_end <= begin) {
      continue;
    }
    if (b_start >= clamped_end) {
      break;
    }
    const std::uint32_t local_start = begin > b_start ? (begin - b_start) : 0U;
    const std::uint32_t local_end =
        std::min<std::uint32_t>(static_cast<std::uint32_t>(blk.plain.size()), clamped_end - b_start);
    const std::string_view slice = std::string_view{blk.plain}.substr(local_start, local_end - local_start);
    if (cursor + slice.size() > expected.size() || expected.substr(cursor, slice.size()) != slice) {
      return false;
    }
    cursor += slice.size();
  }
  return cursor == expected.size();
}

std::pair<std::uint32_t, std::uint32_t> word_bounds_at(std::string_view utf8, std::uint32_t byte_offset) noexcept {
  if (utf8.empty()) {
    return {0U, 0U};
  }
  const std::size_t target = utf8_snap_codepoint_start(utf8, byte_offset);
  const auto [hit_cp, hit_len] = decode_utf8_codepoint(utf8, target);
  if (hit_len == 0U) {
    return {0U, 0U};
  }

  const WordCharClass cls = classify_word_char(hit_cp);
  std::size_t left = target;
  while (left > 0U) {
    const std::size_t prev = utf8_prev_codepoint_start(utf8, left);
    const auto [pcp, plen] = decode_utf8_codepoint(utf8, prev);
    if (plen == 0U || classify_word_char(pcp) != cls) {
      break;
    }
    left = prev;
  }

  std::size_t right = target + hit_len;
  while (right < utf8.size()) {
    const auto [ncp, nlen] = decode_utf8_codepoint(utf8, right);
    if (nlen == 0U || classify_word_char(ncp) != cls) {
      break;
    }
    right += nlen;
  }

  return {static_cast<std::uint32_t>(left), static_cast<std::uint32_t>(right)};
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
