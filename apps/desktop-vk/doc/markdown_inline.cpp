#include "doc/markdown_ast.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "doc/doc_text_util.hpp"
#include "doc/markdown_ast_internal.hpp"
#include "doc/markdown_html.hpp"

namespace orangutan::vkui::md {

namespace {

constexpr int MAX_INLINE_DEPTH = 8;

[[nodiscard]] constexpr bool is_coalescible_inline(InlineKind kind) noexcept {
  return kind == InlineKind::text || kind == InlineKind::bold || kind == InlineKind::italic ||
         kind == InlineKind::bold_italic || kind == InlineKind::strikethrough;
}

void append_span(std::vector<InlineSpan>& out, InlineKind kind, std::string_view text, std::string_view url = {}) {
  if (is_coalescible_inline(kind) && text.empty()) {
    return;
  }
  if (is_coalescible_inline(kind) && !out.empty() && out.back().kind == kind) {
    out.back().text.append(text);
    return;
  }
  out.push_back(InlineSpan{
      .kind = kind,
      .text = std::string(text),
      .url = std::string(url),
  });
}

[[nodiscard]] constexpr bool is_escapable_punct(char ch) noexcept {
  constexpr std::string_view kPunct = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
  return kPunct.contains(ch);
}

[[nodiscard]] bool can_start_bare_url(std::string_view text, std::size_t pos) noexcept {
  if (pos == 0U) {
    return true;
  }
  const unsigned char prev = static_cast<unsigned char>(text[pos - 1U]);
  if (prev >= 0x80U) {
    return true;
  }
  const char ch = text[pos - 1U];
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '(' || ch == '[' || ch == '{' || ch == '<' || ch == ':' ||
         ch == ',' || ch == ';' || ch == '"' || ch == '\'';
}

[[nodiscard]] std::size_t scan_bare_url_end(std::string_view text, std::size_t start) noexcept {
  std::size_t end = start;
  while (end < text.size()) {
    const unsigned char byte = static_cast<unsigned char>(text[end]);
    if (byte <= 0x20U || byte >= 0x7FU) {
      break;
    }
    const char ch = text[end];
    if (ch == '<' || ch == '>' || ch == '"' || ch == '\'' || ch == '`') {
      break;
    }
    ++end;
  }

  // Strip trailing sentence punctuation while preserving balanced parentheses/brackets.
  while (end > start) {
    const char last = text[end - 1U];
    if (last == '.' || last == ',' || last == ';' || last == ':' || last == '!' || last == '?' || last == '*' ||
        last == '_') {
      --end;
      continue;
    }
    if (last == ')' || last == ']' || last == '}') {
      const char opener = (last == ')') ? '(' : ((last == ']') ? '[' : '{');
      const std::string_view slice = text.substr(start, end - start);
      if (std::ranges::count(slice, last) > std::ranges::count(slice, opener)) {
        --end;
        continue;
      }
    }
    break;
  }
  return end;
}

/// Extract destination URL from inside `(...)`, handling `<url with spaces/parens>` before stripping an optional title.
[[nodiscard]] std::string_view parse_link_destination(std::string_view raw) noexcept {
  raw = trim_hspace(raw);
  if (raw.empty()) {
    return raw;
  }
  if (raw.front() == '<') {
    std::size_t pos = 1U;
    while (pos < raw.size()) {
      if (raw[pos] == '\\' && pos + 1U < raw.size()) {
        pos += 2U;
        continue;
      }
      if (raw[pos] == '>') {
        return raw.substr(1U, pos - 1U);
      }
      ++pos;
    }
  }
  for (std::size_t pos = 0U; pos < raw.size(); ++pos) {
    if (is_ascii_space(raw[pos])) {
      return raw.substr(0U, pos);
    }
  }
  return raw;
}

/// Scan from `(` at `open_paren` to its closing `)`, honoring `<url)with)parens>` destinations and balanced parens.
[[nodiscard]] std::size_t scan_link_parens(std::string_view text, std::size_t open_paren) noexcept {
  std::size_t k = open_paren + 1U;
  while (k < text.size() && is_ascii_space(text[k])) {
    ++k;
  }
  if (k < text.size() && text[k] == '<') {
    std::size_t p = k + 1U;
    bool found_angle = false;
    while (p < text.size()) {
      if (text[p] == '\\' && p + 1U < text.size()) {
        p += 2U;
        continue;
      }
      if (text[p] == '\n' || text[p] == '<') {
        break;
      }
      if (text[p] == '>') {
        found_angle = true;
        ++p;
        break;
      }
      ++p;
    }
    if (found_angle) {
      k = p;
      char quote = 0;
      std::size_t paren_depth = 1U;
      while (k < text.size() && paren_depth > 0U) {
        if (text[k] == '\\' && k + 1U < text.size()) {
          k += 2U;
          continue;
        }
        if (quote != 0) {
          if (text[k] == quote) {
            quote = 0;
          }
          ++k;
          continue;
        }
        if (text[k] == '"' || text[k] == '\'') {
          quote = text[k];
          ++k;
          continue;
        }
        if (text[k] == '(') {
          ++paren_depth;
        } else if (text[k] == ')') {
          --paren_depth;
          if (paren_depth == 0U) {
            return k;
          }
        }
        ++k;
      }
      return std::string_view::npos;
    }
  }

  std::size_t paren_depth = 1U;
  k = open_paren + 1U;
  while (k < text.size() && paren_depth > 0U) {
    if (text[k] == '\\' && k + 1U < text.size()) {
      k += 2U;
      continue;
    }
    if (text[k] == '(') {
      ++paren_depth;
    } else if (text[k] == ')') {
      --paren_depth;
      if (paren_depth == 0U) {
        return k;
      }
    }
    ++k;
  }
  return std::string_view::npos;
}

/// Scan from an opening `[` at `open_pos` to its matching `]`, skipping backslash escapes and backtick code spans.
[[nodiscard]] std::size_t scan_matching_bracket(std::string_view text, std::size_t open_pos) noexcept {
  std::size_t bracket_depth = 1U;
  std::size_t j = open_pos + 1U;
  while (j < text.size() && bracket_depth > 0U) {
    if (text[j] == '\\' && j + 1U < text.size()) {
      j += 2U;
      continue;
    }
    if (text[j] == '`') {
      j = skip_backtick_span(text, j);
      continue;
    }
    if (text[j] == '[') {
      ++bracket_depth;
    } else if (text[j] == ']') {
      --bracket_depth;
      if (bracket_depth == 0U) {
        return j;
      }
    }
    ++j;
  }
  return std::string_view::npos;
}

/// O(N) stack pre-pass matching every `[` to its closing `]` (used lazily only after an unbalanced `[`).
[[nodiscard]] std::vector<std::size_t> build_bracket_match_table(std::string_view text) {
  std::vector<std::size_t> matches(text.size(), std::string_view::npos);
  std::vector<std::size_t> stack;
  std::size_t j = 0;
  while (j < text.size()) {
    if (text[j] == '\\' && j + 1U < text.size()) {
      j += 2U;
      continue;
    }
    if (text[j] == '`') {
      j = skip_backtick_span(text, j);
      continue;
    }
    if (text[j] == '[') {
      stack.push_back(j);
    } else if (text[j] == ']' && !stack.empty()) {
      matches[stack.back()] = j;
      stack.pop_back();
    }
    ++j;
  }
  return matches;
}

[[nodiscard]] bool is_intraword_underscore(std::string_view text, std::size_t pos, std::size_t len) noexcept {
  const bool left_word = pos > 0U && is_ascii_alnum(text[pos - 1U]);
  const bool right_word = (pos + len) < text.size() && is_ascii_alnum(text[pos + len]);
  return left_word && right_word;
}

[[nodiscard]] std::size_t find_closing_delim(std::string_view text, std::size_t from, std::string_view delim) noexcept {
  const char marker = delim[0];
  std::size_t i = from;
  while (i + delim.size() <= text.size()) {
    if (text[i] == '\\' && i + 1U < text.size()) {
      i += 2U;
      continue;
    }
    if (text[i] == '`') {
      i = skip_backtick_span(text, i);
      continue;
    }
    if (text[i] == '$') {
      if (i + 1U < text.size() && text[i + 1U] == '$') {
        const std::size_t close = find_closing_double_dollar(text, i + 2U);
        if (close != std::string_view::npos) {
          i = close + 2U;
          continue;
        }
      } else {
        const std::size_t close = find_closing_inline_dollar(text, i);
        if (close != std::string_view::npos) {
          i = close + 1U;
          continue;
        }
      }
    }
    if (text[i] == marker) {
      std::size_t run = 0;
      while (i + run < text.size() && text[i + run] == marker) {
        ++run;
      }
      const bool prev_is_space = (i > from && (is_ascii_hspace(text[i - 1U]) || text[i - 1U] == '\n'));
      const bool intraword = (marker == '_') && is_intraword_underscore(text, i, run);
      if (!prev_is_space && !intraword && i > from) {
        if (run == delim.size()) {
          return i;
        }
        // Handle "***" closing an inner delimiter + outer delimiter (e.g., "**a *b***" or "*a **b***").
        if (run == 3U && delim.size() < 3U && (marker == '*' || marker == '_')) {
          return i + (run - delim.size());
        }
      }
      i += run;
      continue;
    }
    ++i;
  }
  return std::string_view::npos;
}

[[nodiscard]] InlineKind combine_emphasis(InlineKind outer, InlineKind inner) noexcept {
  if (outer == InlineKind::text) {
    return inner;
  }
  if ((outer == InlineKind::bold && inner == InlineKind::italic) ||
      (outer == InlineKind::italic && inner == InlineKind::bold)) {
    return InlineKind::bold_italic;
  }
  if (outer == InlineKind::bold_italic) {
    return InlineKind::bold_italic;
  }
  return inner;
}

void parse_inlines_impl(std::string_view text,
                        InlineKind active_style,
                        int depth,
                        std::vector<InlineSpan>& out,
                        bool close_unmatched = false);

[[nodiscard]] std::vector<InlineSpan> parse_inlines_nested(std::string_view text, int depth) {
  std::vector<InlineSpan> nested;
  parse_inlines_impl(text, InlineKind::text, depth, nested);
  return nested;
}

void parse_inlines_impl(std::string_view text,
                        InlineKind active_style,
                        int depth,
                        std::vector<InlineSpan>& out,
                        bool close_unmatched) {
  if (depth > MAX_INLINE_DEPTH) {
    append_span(out, active_style, text);
    return;
  }

  // Linear-time guards so unclosed delimiters never cause quadratic rescans.
  std::uint32_t no_close_backtick_mask = 0U;
  bool no_close_star3 = false;
  bool no_close_star2 = false;
  bool no_close_star1 = false;
  bool no_close_under3 = false;
  bool no_close_under2 = false;
  bool no_close_under1 = false;
  bool no_close_tilde2 = false;
  bool no_close_bracket = false;
  bool no_close_dollar1 = false;
  bool no_close_dollar2 = false;
  bool no_close_paren_math = false;
  bool no_close_bracket_math = false;
  std::vector<std::size_t> bracket_matches;

  const auto match_bracket_at = [text, &bracket_matches, &no_close_bracket](std::size_t open_pos) -> std::size_t {
    if (!bracket_matches.empty()) {
      return open_pos < bracket_matches.size() ? bracket_matches[open_pos] : std::string_view::npos;
    }
    const std::size_t close = scan_matching_bracket(text, open_pos);
    if (close != std::string_view::npos) {
      return close;
    }
    const std::string_view rest = text.substr(open_pos + 1U);
    if (!rest.contains("](")) {
      no_close_bracket = true;
      return std::string_view::npos;
    }
    bracket_matches = build_bracket_match_table(text);
    return open_pos < bracket_matches.size() ? bracket_matches[open_pos] : std::string_view::npos;
  };

  std::size_t i = 0;
  while (i < text.size()) {
    const char ch = text[i];

    // Newline -> hard_break (2+ trailing spaces) or soft_break.
    if (ch == '\n') {
      bool hard = false;
      if (!out.empty() && out.back().kind == active_style && !out.back().text.empty()) {
        std::size_t trailing_spaces = 0;
        while (trailing_spaces < out.back().text.size() &&
               out.back().text[out.back().text.size() - 1U - trailing_spaces] == ' ') {
          ++trailing_spaces;
        }
        if (trailing_spaces >= 2U) {
          out.back().text.resize(out.back().text.size() - trailing_spaces);
          if (out.back().text.empty()) {
            out.pop_back();
          }
          hard = true;
        }
      }
      append_span(out, hard ? InlineKind::hard_break : InlineKind::soft_break, "");
      ++i;
      continue;
    }

    // Backslash escape, LaTeX inline math `\(...\)` / `\[...\]`, or hard line break ("\\\n").
    if (ch == '\\' && i + 1U < text.size()) {
      if (text[i + 1U] == '\n') {
        append_span(out, InlineKind::hard_break, "");
        i += 2U;
        continue;
      }
      if (text[i + 1U] == '(' && !no_close_paren_math) {
        const std::size_t close = find_closing_paren_math(text, i + 2U);
        if (close != std::string_view::npos) {
          const std::string_view inner = trim_hspace(text.substr(i + 2U, close - (i + 2U)));
          if (!inner.empty()) {
            append_span(out, InlineKind::math_inline, inner);
          }
          i = close + 2U;
          continue;
        }
        no_close_paren_math = true;
      }
      if (text[i + 1U] == '[' && !no_close_bracket_math) {
        const std::size_t close = find_closing_bracket_math(text, i + 2U);
        if (close != std::string_view::npos) {
          const std::string_view inner = trim_hspace(text.substr(i + 2U, close - (i + 2U)));
          if (!inner.empty()) {
            append_span(out, InlineKind::math_inline, inner);
          }
          i = close + 2U;
          continue;
        }
        no_close_bracket_math = true;
      }
      if (is_escapable_punct(text[i + 1U])) {
        append_span(out, active_style, text.substr(i + 1U, 1U));
        i += 2U;
        continue;
      }
    }

    // Inline math: `$...$` (Pandoc rules) or mid-paragraph `$$...$$`. Unclosed `$` stays literal while streaming.
    if (ch == '$') {
      if (i + 1U < text.size() && text[i + 1U] == '$') {
        std::size_t run = 0;
        while (i + run < text.size() && text[i + run] == '$') {
          ++run;
        }
        if (run == 2U && !no_close_dollar2) {
          const std::size_t close = find_closing_double_dollar(text, i + 2U);
          if (close != std::string_view::npos) {
            const std::string_view inner = trim_hspace(text.substr(i + 2U, close - (i + 2U)));
            if (!inner.empty()) {
              append_span(out, InlineKind::math_inline, inner);
              i = close + 2U;
              continue;
            }
          } else {
            no_close_dollar2 = true;
          }
        }
        append_span(out, active_style, text.substr(i, run));
        i += run;
        continue;
      }
      if (!no_close_dollar1) {
        const std::size_t close = find_closing_inline_dollar(text, i);
        if (close != std::string_view::npos) {
          append_span(out, InlineKind::math_inline, text.substr(i + 1U, close - (i + 1U)));
          i = close + 1U;
          continue;
        }
        // Only disable future `$` rescans if no further `$` exists; currency like "$5 and $10, $x$" still matches
        // `$x$`.
        if (!text.substr(i + 1U).contains('$')) {
          no_close_dollar1 = true;
        }
      }
      append_span(out, active_style, text.substr(i, 1U));
      ++i;
      continue;
    }

    // Inline code span (`...` or ``...``).
    if (ch == '`') {
      std::size_t ticks = 0;
      while (i + ticks < text.size() && text[i + ticks] == '`') {
        ++ticks;
      }
      const std::uint32_t bit = ticks < 32U ? (1U << ticks) : 1U;
      const bool already_unclosed = (no_close_backtick_mask & bit) != 0U;
      const std::size_t close =
          already_unclosed ? std::string_view::npos : find_matching_backticks(text, i + ticks, ticks);
      if (close != std::string_view::npos) {
        std::string_view inner = text.substr(i + ticks, close - (i + ticks));
        if (inner.size() >= 2U && inner.front() == ' ' && inner.back() == ' ' &&
            std::ranges::any_of(inner, [](char c) { return c != ' '; })) {
          inner.remove_prefix(1);
          inner.remove_suffix(1);
        }
        append_span(out, InlineKind::inline_code, inner);
        i = close + ticks;
        continue;
      }
      if (close_unmatched) {
        std::string_view inner = text.substr(i + ticks);
        if (!inner.empty() && inner.front() == ' ') {
          inner.remove_prefix(1);
        }
        if (!inner.empty()) {
          append_span(out, InlineKind::inline_code, inner);
        }
        i = text.size();
        continue;
      }
      if (ticks < 32U) {
        no_close_backtick_mask |= bit;
      }
      append_span(out, active_style, text.substr(i, ticks));
      i += ticks;
      continue;
    }

    // Angle-bracket autolink: <https://...> or <http://...>.
    if (ch == '<' && (text.substr(i + 1U).starts_with("https://") || text.substr(i + 1U).starts_with("http://"))) {
      const std::size_t close = text.find('>', i + 1U);
      if (close != std::string_view::npos) {
        const std::string_view url = text.substr(i + 1U, close - (i + 1U));
        const bool has_space =
            std::ranges::any_of(url, [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '<'; });
        const std::size_t scheme_len = url.starts_with("https://") ? 8U : 7U;
        if (!has_space && url.size() > scheme_len) {
          append_span(out, InlineKind::link, url, url);
          i = close + 1U;
          continue;
        }
      }
    }

    // Inline HTML sanitization (only matches known HTML tags; C++ generics remain untouched).
    if (ch == '<') {
      if (const auto comment_end = match_html_comment(text, i); comment_end.has_value()) {
        i = *comment_end;
        continue;
      }
      if (const auto tag = match_html_tag(text, i); tag.has_value()) {
        const bool single_char_cpp_guard = (tag->name.size() == 1U && !tag->closing && !tag->has_attrs &&
                                            (tag->uppercase_single || is_preceded_by_ident(text, i)));

        if (!tag->closing && tag->name == "br") {
          append_span(out, InlineKind::hard_break, "");
          i = tag->end;
          if (i < text.size() && text[i] == '\n') {
            ++i;
          }
          continue;
        }

        if (!tag->closing && tag->name == "img") {
          const auto src = extract_html_attr(tag->attrs, "src");
          const auto alt = extract_html_attr(tag->attrs, "alt");
          const bool badge = src.has_value() && is_badge_image_url(*src);
          if (!badge && alt.has_value()) {
            const std::string_view clean_alt = trim_hspace(*alt);
            if (!clean_alt.empty()) {
              append_span(out, active_style, decode_basic_html_entities(clean_alt));
            }
          }
          i = tag->end;
          continue;
        }

        if (!tag->closing && tag->name == "a" && !single_char_cpp_guard) {
          const auto href = extract_html_attr(tag->attrs, "href");
          const auto close = find_matching_html_close(text, tag->end, "a");
          if (href.has_value() && close.has_value()) {
            const std::string_view inner = text.substr(tag->end, close->start - tag->end);
            const std::vector<InlineSpan> inner_spans = parse_inlines_nested(inner, depth + 1);
            const std::string display = std::string(trim_hspace(plain_text(inner_spans)));
            const std::string clean_href = decode_basic_html_entities(trim_hspace(*href));
            if (!display.empty() && !clean_href.empty()) {
              append_span(out, InlineKind::link, display, clean_href);
            } else if (!display.empty()) {
              append_span(out, active_style, display);
            } else if (!contains_html_img_tag(inner) && !clean_href.empty()) {
              append_span(out, InlineKind::link, clean_href, clean_href);
            }
            i = close->end;
            continue;
          }
        }

        if (!tag->closing && !single_char_cpp_guard &&
            (tag->name == "strong" || tag->name == "b" || tag->name == "em" || tag->name == "i" ||
             tag->name == "code" || tag->name == "kbd" || tag->name == "del" || tag->name == "s" ||
             tag->name == "strike")) {
          if (const auto close = find_matching_html_close(text, tag->end, tag->name); close.has_value()) {
            const std::string_view inner = text.substr(tag->end, close->start - tag->end);
            if (tag->name == "code" || tag->name == "kbd") {
              const std::string decoded = decode_basic_html_entities(inner);
              if (!decoded.empty()) {
                append_span(out, InlineKind::inline_code, decoded);
              }
            } else {
              InlineKind styled = InlineKind::bold;
              if (tag->name == "em" || tag->name == "i") {
                styled = combine_emphasis(active_style, InlineKind::italic);
              } else if (tag->name == "strong" || tag->name == "b") {
                styled = combine_emphasis(active_style, InlineKind::bold);
              } else {
                styled = InlineKind::strikethrough;
              }
              parse_inlines_impl(inner, styled, depth + 1, out);
            }
            i = close->end;
            continue;
          }
        }

        const bool is_paired_format =
            (tag->name == "a" || tag->name == "strong" || tag->name == "b" || tag->name == "em" || tag->name == "i" ||
             tag->name == "code" || tag->name == "kbd" || tag->name == "del" || tag->name == "s" ||
             tag->name == "strike");
        if (tag->closing || (!single_char_cpp_guard && !is_paired_format)) {
          i = tag->end;
          continue;
        }
      }
    }

    // Footnote reference: [^label] (must not be followed by '(' link target).
    if (ch == '[' && i + 2U < text.size() && text[i + 1U] == '^') {
      std::size_t j = i + 2U;
      while (j < text.size() && text[j] != ']' && text[j] != '[' && !is_ascii_hspace(text[j]) && text[j] != '\n') {
        ++j;
      }
      if (j > i + 2U && j < text.size() && text[j] == ']' && (j + 1U >= text.size() || text[j + 1U] != '(')) {
        append_span(out, InlineKind::footnote_ref, text.substr(i + 2U, j - (i + 2U)));
        i = j + 1U;
        continue;
      }
    }

    // Markdown image: ![alt](url) -> strip badge images, otherwise degrade to clickable link.
    if (ch == '!' && i + 1U < text.size() && text[i + 1U] == '[' && !no_close_bracket) {
      const std::size_t j = match_bracket_at(i + 1U);
      if (j != std::string_view::npos && j + 1U < text.size() && text[j + 1U] == '(') {
        const std::size_t k = scan_link_parens(text, j + 1U);
        if (k != std::string_view::npos) {
          const std::string_view raw_alt = text.substr(i + 2U, j - (i + 2U));
          const std::string_view raw_url = parse_link_destination(text.substr(j + 2U, k - (j + 2U)));
          if (!is_badge_image_url(raw_url)) {
            const std::string display = std::string(trim_hspace(plain_text(parse_inlines_nested(raw_alt, depth + 1))));
            if (!raw_url.empty()) {
              append_span(out, InlineKind::link, display.empty() ? raw_url : std::string_view{display}, raw_url);
            } else if (!display.empty()) {
              append_span(out, active_style, display);
            }
          }
          i = k + 1U;
          continue;
        }
        if (close_unmatched) {
          const std::string_view raw_alt = text.substr(i + 2U, j - (i + 2U));
          const std::string display = std::string(trim_hspace(plain_text(parse_inlines_nested(raw_alt, depth + 1))));
          if (!display.empty()) {
            append_span(out, InlineKind::link, display, "");
          }
          i = text.size();
          continue;
        }
      }
    }

    // Markdown link: [label](url).
    if (ch == '[' && !no_close_bracket) {
      const std::size_t j = match_bracket_at(i);
      if (j != std::string_view::npos && j + 1U < text.size() && text[j + 1U] == '(') {
        const std::size_t k = scan_link_parens(text, j + 1U);
        if (k != std::string_view::npos) {
          const std::string_view raw_label = text.substr(i + 1U, j - (i + 1U));
          const std::string_view raw_url = parse_link_destination(text.substr(j + 2U, k - (j + 2U)));
          const std::vector<InlineSpan> label_spans = parse_inlines_nested(raw_label, depth + 1);
          const std::string display = plain_text(label_spans);
          const bool stripped_badge_image = display.empty() && trim_hspace(raw_label).starts_with("![");
          if (!stripped_badge_image) {
            append_span(out, InlineKind::link, display.empty() ? raw_url : std::string_view{display}, raw_url);
          }
          i = k + 1U;
          continue;
        }
        if (close_unmatched) {
          const std::string_view raw_label = text.substr(i + 1U, j - (i + 1U));
          const std::string display = plain_text(parse_inlines_nested(raw_label, depth + 1));
          if (!display.empty()) {
            append_span(out, InlineKind::link, display, "");
          }
          i = text.size();
          continue;
        }
      }
    }

    // Bare HTTP(S) URL auto-linking.
    if (ch == 'h' && can_start_bare_url(text, i) &&
        (text.substr(i).starts_with("https://") || text.substr(i).starts_with("http://"))) {
      const std::size_t scheme_len = text.substr(i).starts_with("https://") ? 8U : 7U;
      const std::size_t url_end = scan_bare_url_end(text, i);
      if (url_end > i + scheme_len) {
        const std::string_view url = text.substr(i, url_end - i);
        append_span(out, InlineKind::link, url, url);
        i = url_end;
        continue;
      }
    }

    // Strikethrough: ~~...~~.
    if (ch == '~' && !no_close_tilde2 && text.substr(i).starts_with("~~")) {
      if (i + 2U < text.size() && !is_ascii_hspace(text[i + 2U])) {
        const std::size_t close = find_closing_delim(text, i + 2U, "~~");
        if (close != std::string_view::npos) {
          parse_inlines_impl(text.substr(i + 2U, close - (i + 2U)), InlineKind::strikethrough, depth + 1, out);
          i = close + 2U;
          continue;
        }
        if (close_unmatched) {
          parse_inlines_impl(text.substr(i + 2U), InlineKind::strikethrough, depth + 1, out, true);
          i = text.size();
          continue;
        }
        no_close_tilde2 = true;
      } else if (close_unmatched && i + 2U == text.size()) {
        i = text.size();
        continue;
      }
    }

    // Emphasis: *** / ** / * and ___ / __ / _.
    if (ch == '*' || ch == '_') {
      const bool is_under = (ch == '_');
      std::size_t run_len = 0;
      while (i + run_len < text.size() && text[i + run_len] == ch) {
        ++run_len;
      }

      const auto try_delim =
          [text, &i, active_style, depth, &out, is_under, close_unmatched](std::string_view delim,
                                                                           InlineKind style,
                                                                           bool& failed_flag) -> bool {
        if (failed_flag || !text.substr(i).starts_with(delim)) {
          return false;
        }
        const std::size_t body_start = i + delim.size();
        if (body_start >= text.size() || is_ascii_hspace(text[body_start]) || text[body_start] == '\n') {
          return false;
        }
        if (is_under && is_intraword_underscore(text, i, delim.size())) {
          return false;
        }
        const std::size_t close = find_closing_delim(text, body_start, delim);
        if (close == std::string_view::npos) {
          if (close_unmatched) {
            const InlineKind merged = combine_emphasis(active_style, style);
            parse_inlines_impl(text.substr(body_start), merged, depth + 1, out, true);
            i = text.size();
            return true;
          }
          failed_flag = true;
          return false;
        }
        const InlineKind merged = combine_emphasis(active_style, style);
        parse_inlines_impl(text.substr(body_start, close - body_start), merged, depth + 1, out);
        i = close + delim.size();
        return true;
      };

      const auto try_triple = [text, &i, active_style, depth, &out, is_under, close_unmatched](std::string_view d3,
                                                                                               std::string_view d2,
                                                                                               std::string_view d1,
                                                                                               bool& fail3,
                                                                                               bool& fail2,
                                                                                               bool& fail1) -> bool {
        if (i + 3U >= text.size() || is_ascii_hspace(text[i + 3U]) || text[i + 3U] == '\n') {
          return false;
        }
        if (is_under && is_intraword_underscore(text, i, 3U)) {
          return false;
        }
        if (!fail3) {
          const std::size_t c3 = find_closing_delim(text, i + 3U, d3);
          if (c3 != std::string_view::npos) {
            const InlineKind merged = combine_emphasis(active_style, InlineKind::bold_italic);
            parse_inlines_impl(text.substr(i + 3U, c3 - (i + 3U)), merged, depth + 1, out);
            i = c3 + 3U;
            return true;
          }
          if (!close_unmatched) {
            fail3 = true;
          }
        }
        const std::size_t c2 = fail2 ? std::string_view::npos : find_closing_delim(text, i + 3U, d2);
        const std::size_t c1 = fail1 ? std::string_view::npos : find_closing_delim(text, i + 3U, d1);
        if (c2 != std::string_view::npos && c1 != std::string_view::npos) {
          if (c2 < c1) {
            const InlineKind merged = combine_emphasis(active_style, InlineKind::italic);
            parse_inlines_impl(text.substr(i + 1U, c1 - (i + 1U)), merged, depth + 1, out);
            i = c1 + 1U;
            return true;
          }
          const InlineKind merged = combine_emphasis(active_style, InlineKind::bold);
          parse_inlines_impl(text.substr(i + 2U, c2 - (i + 2U)), merged, depth + 1, out);
          i = c2 + 2U;
          return true;
        }
        if (c2 != std::string_view::npos) {
          append_span(out, active_style, text.substr(i, 1U));
          const InlineKind merged = combine_emphasis(active_style, InlineKind::bold);
          parse_inlines_impl(text.substr(i + 3U, c2 - (i + 3U)), merged, depth + 1, out);
          i = c2 + 2U;
          return true;
        }
        if (c1 != std::string_view::npos) {
          append_span(out, active_style, text.substr(i, 2U));
          const InlineKind merged = combine_emphasis(active_style, InlineKind::italic);
          parse_inlines_impl(text.substr(i + 3U, c1 - (i + 3U)), merged, depth + 1, out);
          i = c1 + 1U;
          return true;
        }
        if (close_unmatched) {
          const InlineKind merged = combine_emphasis(active_style, InlineKind::bold_italic);
          parse_inlines_impl(text.substr(i + 3U), merged, depth + 1, out, true);
          i = text.size();
          return true;
        }
        fail2 = true;
        fail1 = true;
        return false;
      };

      bool matched = false;
      if (!is_under) {
        if (run_len == 3U) {
          matched = try_triple("***", "**", "*", no_close_star3, no_close_star2, no_close_star1);
        } else if (run_len == 2U) {
          matched = try_delim("**", InlineKind::bold, no_close_star2);
        } else if (run_len == 1U) {
          matched = try_delim("*", InlineKind::italic, no_close_star1);
        }
      } else {
        if (run_len == 3U) {
          matched = try_triple("___", "__", "_", no_close_under3, no_close_under2, no_close_under1);
        } else if (run_len == 2U) {
          matched = try_delim("__", InlineKind::bold, no_close_under2);
        } else if (run_len == 1U) {
          matched = try_delim("_", InlineKind::italic, no_close_under1);
        }
      }
      if (matched) {
        continue;
      }
      // In streaming mode, suppress lone trailing `*`/`**`/`***` markers waiting for the next token.
      if (close_unmatched && !is_under && run_len <= 3U && i + run_len == text.size()) {
        i = text.size();
        continue;
      }
      append_span(out, active_style, text.substr(i, run_len));
      i += run_len;
      continue;
    }

    // Plain character — batch run up to next potentially special character.
    const std::size_t start = i;
    ++i;
    while (i < text.size()) {
      const char next = text[i];
      if (next == '\n' || next == '\\' || next == '`' || next == '<' || next == '[' || next == '!' || next == '~' ||
          next == '*' || next == '_' || next == 'h' || next == '$') {
        break;
      }
      ++i;
    }
    append_span(out, active_style, text.substr(start, i - start));
  }
}

}  // namespace

std::size_t find_matching_backticks(std::string_view text, std::size_t from, std::size_t run_len) noexcept {
  std::size_t i = from;
  while (i < text.size()) {
    if (text[i] == '`') {
      const std::size_t start = i;
      while (i < text.size() && text[i] == '`') {
        ++i;
      }
      if (i - start == run_len) {
        return start;
      }
    } else {
      ++i;
    }
  }
  return std::string_view::npos;
}

std::size_t skip_backtick_span(std::string_view text, std::size_t pos) noexcept {
  std::size_t ticks = 0;
  while (pos + ticks < text.size() && text[pos + ticks] == '`') {
    ++ticks;
  }
  const std::size_t close = find_matching_backticks(text, pos + ticks, ticks);
  return (close != std::string_view::npos) ? (close + ticks) : (pos + ticks);
}

std::size_t find_closing_inline_dollar(std::string_view text, std::size_t open_pos) noexcept {
  if (open_pos + 2U >= text.size() || text[open_pos] != '$' || text[open_pos + 1U] == '$') {
    return std::string_view::npos;
  }
  if (is_ascii_space(text[open_pos + 1U])) {
    return std::string_view::npos;
  }
  std::size_t j = open_pos + 1U;
  while (j < text.size()) {
    if (text[j] == '\\' && j + 1U < text.size()) {
      j += 2U;
      continue;
    }
    if (text[j] == '`') {
      j = skip_backtick_span(text, j);
      continue;
    }
    if (text[j] == '$') {
      if (j + 1U < text.size() && text[j + 1U] == '$') {
        return std::string_view::npos;
      }
      const bool prev_ws = is_ascii_space(text[j - 1U]);
      const bool next_digit = (j + 1U < text.size() && is_ascii_digit(text[j + 1U]));
      if (j > open_pos + 1U && !prev_ws && !next_digit) {
        return j;
      }
      return std::string_view::npos;
    }
    ++j;
  }
  return std::string_view::npos;
}

std::size_t find_closing_double_dollar(std::string_view text, std::size_t from) noexcept {
  std::size_t j = from;
  while (j + 1U < text.size()) {
    if (text[j] == '\\' && j + 1U < text.size()) {
      j += 2U;
      continue;
    }
    if (text[j] == '`') {
      j = skip_backtick_span(text, j);
      continue;
    }
    if (text[j] == '$' && text[j + 1U] == '$') {
      return j;
    }
    ++j;
  }
  return std::string_view::npos;
}

std::size_t find_closing_paren_math(std::string_view text, std::size_t from) noexcept {
  std::size_t j = from;
  while (j + 1U < text.size()) {
    if (text[j] == '\\') {
      if (text[j + 1U] == ')') {
        return j;
      }
      j += 2U;
      continue;
    }
    if (text[j] == '`') {
      j = skip_backtick_span(text, j);
      continue;
    }
    ++j;
  }
  return std::string_view::npos;
}

std::size_t find_closing_bracket_math(std::string_view text, std::size_t from) noexcept {
  std::size_t j = from;
  while (j + 1U < text.size()) {
    if (text[j] == '\\') {
      if (text[j + 1U] == ']') {
        return j;
      }
      j += 2U;
      continue;
    }
    if (text[j] == '`') {
      j = skip_backtick_span(text, j);
      continue;
    }
    ++j;
  }
  return std::string_view::npos;
}

std::vector<InlineSpan> parse_inlines_opts(std::string_view text, bool close_unmatched) {
  std::vector<InlineSpan> out;
  parse_inlines_impl(text, InlineKind::text, 0, out, close_unmatched);
  return out;
}

bool is_whitespace_only_spans(std::span<const InlineSpan> spans) noexcept {
  return std::ranges::all_of(spans, [](const InlineSpan& s) {
    return s.kind == InlineKind::soft_break || s.kind == InlineKind::hard_break ||
           (s.kind == InlineKind::text && is_blank_line(s.text));
  });
}

std::vector<InlineSpan> parse_inlines(std::string_view text) {
  std::vector<InlineSpan> out;
  parse_inlines_impl(text, InlineKind::text, 0, out);
  return out;
}

std::string plain_text(std::span<const InlineSpan> spans) {
  std::string out;
  for (const InlineSpan& span : spans) {
    if (span.kind == InlineKind::soft_break || span.kind == InlineKind::hard_break) {
      out.push_back('\n');
    } else {
      out.append(span.text);
    }
  }
  return out;
}

}  // namespace orangutan::vkui::md
