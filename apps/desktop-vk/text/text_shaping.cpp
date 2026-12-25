#include "text/text_shaping.hpp"

#include <algorithm>
#include <cmath>

namespace orangutan::vkui {
namespace {

[[nodiscard]] constexpr bool is_utf8_continuation(std::uint8_t b) noexcept {
  return (b & 0xC0U) == 0x80U;
}

}  // namespace

DecodedCodepoint decode_utf8_codepoint(std::string_view utf8, std::size_t pos) noexcept {
  if (pos >= utf8.size()) {
    return DecodedCodepoint{.cp = 0, .len = 0};
  }
  const auto b0 = static_cast<std::uint8_t>(utf8[pos]);
  if (b0 < 0x80U) {
    return DecodedCodepoint{.cp = static_cast<char32_t>(b0), .len = 1};
  }
  if (b0 >= 0xC2U && b0 <= 0xDFU && pos + 1U < utf8.size()) {
    const auto b1 = static_cast<std::uint8_t>(utf8[pos + 1U]);
    if (is_utf8_continuation(b1)) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x1FU) << 6U) | static_cast<char32_t>(b1 & 0x3FU);
      return DecodedCodepoint{.cp = cp, .len = 2};
    }
  } else if ((b0 & 0xF0U) == 0xE0U && pos + 2U < utf8.size()) {
    const auto b1 = static_cast<std::uint8_t>(utf8[pos + 1U]);
    const auto b2 = static_cast<std::uint8_t>(utf8[pos + 2U]);
    if (is_utf8_continuation(b1) && is_utf8_continuation(b2)) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x0FU) << 12U) | (static_cast<char32_t>(b1 & 0x3FU) << 6U) |
                          static_cast<char32_t>(b2 & 0x3FU);
      if (cp >= 0x0800U && (cp < 0xD800U || cp > 0xDFFFU)) {
        return DecodedCodepoint{.cp = cp, .len = 3};
      }
    }
  } else if (b0 >= 0xF0U && b0 <= 0xF4U && pos + 3U < utf8.size()) {
    const auto b1 = static_cast<std::uint8_t>(utf8[pos + 1U]);
    const auto b2 = static_cast<std::uint8_t>(utf8[pos + 2U]);
    const auto b3 = static_cast<std::uint8_t>(utf8[pos + 3U]);
    if (is_utf8_continuation(b1) && is_utf8_continuation(b2) && is_utf8_continuation(b3)) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x07U) << 18U) | (static_cast<char32_t>(b1 & 0x3FU) << 12U) |
                          (static_cast<char32_t>(b2 & 0x3FU) << 6U) | static_cast<char32_t>(b3 & 0x3FU);
      if (cp >= 0x10000U && cp <= 0x10FFFFU) {
        return DecodedCodepoint{.cp = cp, .len = 4};
      }
    }
  }
  return DecodedCodepoint{.cp = 0xFFFDU, .len = 1};
}

void append_utf8_codepoint(std::string& out, char32_t cp) {
  if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
    cp = 0xFFFDU;
  }
  if (cp < 0x80U) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800U) {
    out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
    out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
  } else if (cp < 0x10000U) {
    out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
    out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
  } else {
    out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
    out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
  }
}

bool is_cjk_script(char32_t cp) noexcept {
  return (cp >= 0x1100U && cp <= 0x11FFU) ||  // Hangul Jamo
         (cp >= 0x3040U && cp <= 0x30FFU) ||  // Hiragana & Katakana
         (cp >= 0x3130U && cp <= 0x318FU) ||  // Hangul Compatibility Jamo
         (cp >= 0x3400U && cp <= 0x4DBFU) ||  // CJK Unified Ideographs Ext A
         (cp >= 0x4E00U && cp <= 0x9FFFU) ||  // CJK Unified Ideographs
         (cp >= 0xAC00U && cp <= 0xD7AFU) ||  // Hangul Syllables
         (cp >= 0xF900U && cp <= 0xFAFFU) ||  // CJK Compatibility Ideographs
         (cp >= 0x20000U && cp <= 0x3134FU);  // CJK Unified Ideographs Ext B..G
}

bool is_latin_or_digit(char32_t cp) noexcept {
  if ((cp >= U'0' && cp <= U'9') || (cp >= U'A' && cp <= U'Z') || (cp >= U'a' && cp <= U'z')) {
    return true;
  }
  return cp >= 0x00C0U && cp <= 0x024FU && cp != 0x00D7U && cp != 0x00F7U;
}

bool is_cjk_or_wide(char32_t cp) noexcept {
  return is_cjk_script(cp) || (cp >= 0x2E80U && cp <= 0x303FU) ||  // CJK radicals & punctuation
         (cp >= 0xFF00U && cp <= 0xFFEFU);                         // Fullwidth forms
}

void fill_numeric_tnum_ranges(std::string_view utf8, std::vector<ByteSpan>& out) {
  out.clear();
  auto is_digit = [](char c) noexcept {
    return c >= '0' && c <= '9';
  };
  auto is_sep = [](char c) noexcept {
    return c == '.' || c == ',' || c == ':';
  };

  const std::size_t n = utf8.size();
  std::size_t i = 0;
  while (i < n) {
    bool start_num = is_digit(utf8[i]);
    if (!start_num && (utf8[i] == '+' || utf8[i] == '-') && i + 1 < n && is_digit(utf8[i + 1])) {
      const bool prev_boundary = (i == 0) || utf8[i - 1] == ' ' || utf8[i - 1] == '\t' || utf8[i - 1] == '(' ||
                                 utf8[i - 1] == '[' || utf8[i - 1] == '\n';
      start_num = prev_boundary;
    }
    if (!start_num) {
      ++i;
      continue;
    }
    const std::size_t begin = i;
    ++i;
    while (i < n) {
      if (is_digit(utf8[i])) {
        ++i;
      } else if (is_sep(utf8[i]) && i + 1 < n && is_digit(utf8[i + 1])) {
        ++i;
      } else {
        break;
      }
    }
    out.push_back(ByteSpan{.start = static_cast<std::uint32_t>(begin), .end = static_cast<std::uint32_t>(i)});
  }
}

std::vector<ByteSpan> numeric_tnum_ranges(std::string_view utf8) {
  std::vector<ByteSpan> ranges;
  fill_numeric_tnum_ranges(utf8, ranges);
  return ranges;
}

void fill_cjk_latin_gaps(std::string_view utf8, std::vector<std::uint32_t>& out) {
  out.clear();
  bool has_prev = false;
  bool prev_cjk = false;
  bool prev_lat = false;
  std::size_t pos = 0;
  while (pos < utf8.size()) {
    const DecodedCodepoint dec = decode_utf8_codepoint(utf8, pos);
    if (dec.len == 0U) {
      break;
    }
    const bool cur_cjk = is_cjk_script(dec.cp);
    const bool cur_lat = is_latin_or_digit(dec.cp);
    if (has_prev && ((prev_cjk && cur_lat) || (prev_lat && cur_cjk))) {
      out.push_back(static_cast<std::uint32_t>(pos));
    }
    has_prev = true;
    prev_cjk = cur_cjk;
    prev_lat = cur_lat;
    pos += dec.len;
  }
}

std::vector<std::uint32_t> cjk_latin_gaps(std::string_view utf8) {
  std::vector<std::uint32_t> gaps;
  fill_cjk_latin_gaps(utf8, gaps);
  return gaps;
}

float inter_tracking_em(float px) noexcept {
  const float clamped = std::clamp(px, 6.0F, 96.0F);
  return -0.0223F + 0.185F * std::exp(-0.1745F * clamped);
}

float shaped_caret_x(const ShapedLine& line, std::string_view utf8, std::size_t byte_offset) noexcept {
  const std::size_t clamped = std::min(byte_offset, utf8.size());
  if (clamped == 0U || line.glyphs.empty()) {
    return 0.0F;
  }
  if (clamped >= utf8.size()) {
    return line.width;
  }

  std::size_t i = 0;
  while (i < line.glyphs.size()) {
    const std::uint32_t cluster_start = line.glyphs[i].cluster;
    const float x0 = line.glyphs[i].x;
    float adv = 0.0F;
    while (i < line.glyphs.size() && line.glyphs[i].cluster == cluster_start) {
      adv += line.glyphs[i].advance;
      ++i;
    }
    const std::size_t cluster_end =
        (i < line.glyphs.size()) ? static_cast<std::size_t>(line.glyphs[i].cluster) : utf8.size();
    if (clamped <= cluster_start) {
      return x0;
    }
    if (clamped < cluster_end && cluster_end > cluster_start) {
      // Interpolate linearly inside multi-codepoint clusters (e.g., grapheme clusters / ligatures).
      const float frac = static_cast<float>(clamped - cluster_start) / static_cast<float>(cluster_end - cluster_start);
      return x0 + adv * frac;
    }
  }
  return line.width;
}

std::size_t shaped_hit_test_x(const ShapedLine& line, std::string_view utf8, float local_x) noexcept {
  if (local_x <= 0.0F || utf8.empty() || line.glyphs.empty()) {
    return 0U;
  }
  if (local_x >= line.width) {
    return utf8.size();
  }

  std::size_t i = 0;
  while (i < line.glyphs.size()) {
    const std::uint32_t cluster_start = line.glyphs[i].cluster;
    const float x0 = line.glyphs[i].x;
    float adv = 0.0F;
    while (i < line.glyphs.size() && line.glyphs[i].cluster == cluster_start) {
      adv += line.glyphs[i].advance;
      ++i;
    }
    const std::size_t cluster_end =
        (i < line.glyphs.size()) ? static_cast<std::size_t>(line.glyphs[i].cluster) : utf8.size();
    const float next_x = (i < line.glyphs.size()) ? line.glyphs[i].x : line.width;
    const float span_w = std::max(adv, next_x - x0);
    if (local_x < x0 + span_w * 0.5F) {
      return static_cast<std::size_t>(cluster_start);
    }
    if (local_x < next_x) {
      return cluster_end;
    }
  }
  return utf8.size();
}

}  // namespace orangutan::vkui
