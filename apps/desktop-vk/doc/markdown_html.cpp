#include "doc/markdown_html.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include "doc/doc_text_util.hpp"
#include "doc/markdown_ast_internal.hpp"

namespace orangutan::vkui::md {

namespace {

constexpr auto HTML_KNOWN_TAGS = std::to_array<std::string_view>({
    "a",       "article", "aside",  "b",          "blockquote", "br",     "center",  "code",    "del",
    "details", "div",     "em",     "figcaption", "figure",     "footer", "h1",      "h2",      "h3",
    "h4",      "h5",      "h6",     "header",     "hr",         "i",      "img",     "ins",     "kbd",
    "li",      "main",    "mark",   "nav",        "ol",         "p",      "picture", "pre",     "s",
    "section", "small",   "source", "span",       "strike",     "strong", "sub",     "summary", "sup",
    "table",   "tbody",   "td",     "th",         "thead",      "tr",     "u",       "ul",
});
static_assert(std::ranges::is_sorted(HTML_KNOWN_TAGS));

constexpr auto HTML_BLOCK_WRAPPER_TAGS = std::to_array<std::string_view>({
    "article",
    "aside",
    "center",
    "div",
    "figcaption",
    "figure",
    "footer",
    "header",
    "main",
    "nav",
    "p",
    "picture",
    "section",
    "source",
});
static_assert(std::ranges::is_sorted(HTML_BLOCK_WRAPPER_TAGS));

[[nodiscard]] bool html_attrs_has_open(std::string_view attrs) noexcept {
  std::size_t pos = 0U;
  while (pos < attrs.size()) {
    while (pos < attrs.size() && is_ascii_space(attrs[pos])) {
      ++pos;
    }
    const std::size_t start = pos;
    while (pos < attrs.size() && (is_ascii_alnum(attrs[pos]) || attrs[pos] == '-' || attrs[pos] == '_')) {
      ++pos;
    }
    const std::string_view key = attrs.substr(start, pos - start);
    if (key.empty()) {
      if (pos < attrs.size()) {
        ++pos;
      }
      continue;
    }
    if (iequals(key, "open")) {
      return true;
    }
    while (pos < attrs.size() && is_ascii_space(attrs[pos])) {
      ++pos;
    }
    if (pos < attrs.size() && attrs[pos] == '=') {
      ++pos;
      while (pos < attrs.size() && is_ascii_space(attrs[pos])) {
        ++pos;
      }
      if (pos < attrs.size() && (attrs[pos] == '"' || attrs[pos] == '\'')) {
        const char q = attrs[pos++];
        while (pos < attrs.size() && attrs[pos] != q) {
          ++pos;
        }
        if (pos < attrs.size()) {
          ++pos;
        }
      } else {
        while (pos < attrs.size() && !is_ascii_space(attrs[pos])) {
          ++pos;
        }
      }
    }
  }
  return false;
}

}  // namespace

std::optional<std::size_t> match_html_comment(std::string_view text, std::size_t pos) noexcept {
  if (!text.substr(pos).starts_with("<!--")) {
    return std::nullopt;
  }
  const std::size_t close = text.find("-->", pos + 4U);
  if (close == std::string_view::npos) {
    return std::nullopt;
  }
  return close + 3U;
}

std::optional<HtmlTagMatch> match_html_tag(std::string_view text, std::size_t pos) {
  if (pos >= text.size() || text[pos] != '<') {
    return std::nullopt;
  }
  std::size_t cur = pos + 1U;
  bool closing = false;
  if (cur < text.size() && text[cur] == '/') {
    closing = true;
    ++cur;
  }
  if (cur >= text.size() || !is_ascii_alpha(text[cur])) {
    return std::nullopt;
  }
  const std::size_t name_start = cur;
  while (cur < text.size() && is_ascii_alnum(text[cur]) && (cur - name_start) < 16U) {
    ++cur;
  }
  const std::string_view raw_name = text.substr(name_start, cur - name_start);
  if (cur >= text.size()) {
    return std::nullopt;
  }
  const char after_name = text[cur];
  const bool valid_delim = (after_name == '>' || after_name == '/' || is_ascii_space(after_name));
  if (!valid_delim) {
    return std::nullopt;
  }

  std::string lower_name = to_lower_ascii(raw_name);
  if (!std::ranges::binary_search(HTML_KNOWN_TAGS, std::string_view{lower_name})) {
    return std::nullopt;
  }

  const std::size_t attrs_start = cur;
  char in_quote = 0;
  std::size_t close_pos = std::string_view::npos;
  while (cur < text.size()) {
    const char c = text[cur];
    if (in_quote != 0) {
      if (c == in_quote) {
        in_quote = 0;
      }
      ++cur;
      continue;
    }
    if (c == '"' || c == '\'') {
      in_quote = c;
      ++cur;
      continue;
    }
    if (c == '<') {
      return std::nullopt;
    }
    if (c == '>') {
      close_pos = cur;
      break;
    }
    ++cur;
  }
  if (close_pos == std::string_view::npos) {
    return std::nullopt;
  }

  std::string_view attrs = text.substr(attrs_start, close_pos - attrs_start);
  if (closing) {
    if (!std::ranges::all_of(attrs, is_ascii_space)) {
      return std::nullopt;
    }
    attrs = {};
  }

  bool self_closing = false;
  if (!closing) {
    attrs = trim_right_sv(attrs);
    if (!attrs.empty() && attrs.back() == '/') {
      self_closing = true;
      attrs.remove_suffix(1);
    }
    attrs = trim_sv(attrs);
  }

  return HtmlTagMatch{
      .name = std::move(lower_name),
      .attrs = attrs,
      .end = close_pos + 1U,
      .closing = closing,
      .self_closing = self_closing,
      .has_attrs = !attrs.empty(),
      .uppercase_single = (raw_name.size() == 1U && is_ascii_upper(raw_name[0])),
  };
}

std::optional<std::string_view> extract_html_attr(std::string_view attrs, std::string_view key) noexcept {
  std::size_t i = 0;
  while (i < attrs.size()) {
    while (i < attrs.size() && is_ascii_space(attrs[i])) {
      ++i;
    }
    if (i >= attrs.size()) {
      break;
    }
    const std::size_t kstart = i;
    while (i < attrs.size() && (is_ascii_alnum(attrs[i]) || attrs[i] == '-' || attrs[i] == '_' || attrs[i] == ':')) {
      ++i;
    }
    const std::string_view found_key = attrs.substr(kstart, i - kstart);
    if (found_key.empty()) {
      ++i;
      continue;
    }
    while (i < attrs.size() && is_ascii_space(attrs[i])) {
      ++i;
    }
    if (i >= attrs.size() || attrs[i] != '=') {
      continue;
    }
    ++i;
    while (i < attrs.size() && is_ascii_space(attrs[i])) {
      ++i;
    }
    if (i >= attrs.size()) {
      break;
    }
    std::string_view val;
    if (attrs[i] == '"' || attrs[i] == '\'') {
      const char q = attrs[i++];
      const std::size_t vstart = i;
      while (i < attrs.size() && attrs[i] != q) {
        ++i;
      }
      val = attrs.substr(vstart, i - vstart);
      if (i < attrs.size() && attrs[i] == q) {
        ++i;
      }
    } else {
      const std::size_t vstart = i;
      while (i < attrs.size() && !is_ascii_space(attrs[i])) {
        ++i;
      }
      val = attrs.substr(vstart, i - vstart);
    }
    if (iequals(found_key, key)) {
      return val;
    }
  }
  return std::nullopt;
}

std::string decode_basic_html_entities(std::string_view sv) {
  if (!sv.contains('&')) {
    return std::string(sv);
  }
  std::string out;
  out.reserve(sv.size());
  std::size_t i = 0;
  while (i < sv.size()) {
    if (sv[i] == '&') {
      const std::string_view rest = sv.substr(i);
      if (rest.starts_with("&amp;")) {
        out.push_back('&');
        i += 5U;
        continue;
      }
      if (rest.starts_with("&lt;")) {
        out.push_back('<');
        i += 4U;
        continue;
      }
      if (rest.starts_with("&gt;")) {
        out.push_back('>');
        i += 4U;
        continue;
      }
      if (rest.starts_with("&quot;")) {
        out.push_back('"');
        i += 6U;
        continue;
      }
      if (rest.starts_with("&#39;") || rest.starts_with("&apos;")) {
        out.push_back('\'');
        i += rest.starts_with("&#39;") ? 5U : 6U;
        continue;
      }
      if (rest.starts_with("&nbsp;")) {
        out.push_back(' ');
        i += 6U;
        continue;
      }
      if (rest.starts_with("&middot;")) {
        out.append("·");
        i += 8U;
        continue;
      }
    }
    out.push_back(sv[i]);
    ++i;
  }
  return out;
}

bool is_badge_image_url(std::string_view url) {
  const std::string lower = to_lower_ascii(url);
  constexpr auto kBadgePatterns = std::to_array<std::string_view>({
      "img.shields.io",
      "shields.io/badge",
      "shields.io/github",
      "badgen.net",
      "badge.svg",
      "badge.fury.io",
      "codecov.io",
      "coveralls.io",
      "/actions/workflows/",
      "travis-ci.",
      "circleci.com",
  });
  return std::ranges::any_of(kBadgePatterns, [&lower](std::string_view pat) { return lower.contains(pat); });
}

bool is_preceded_by_ident(std::string_view text, std::size_t pos) noexcept {
  if (pos == 0U) {
    return false;
  }
  const char prev = text[pos - 1U];
  return is_ascii_alnum(prev) || prev == '_' || prev == ':';
}

std::optional<HtmlCloseSpan>
find_matching_html_close(std::string_view text, std::size_t from, std::string_view tag_name) {
  int depth = 1;
  std::size_t pos = from;
  while (pos < text.size()) {
    const std::size_t lt = text.find('<', pos);
    if (lt == std::string_view::npos) {
      return std::nullopt;
    }
    if (const auto comment_end = match_html_comment(text, lt); comment_end.has_value()) {
      pos = *comment_end;
      continue;
    }
    if (const auto tag = match_html_tag(text, lt); tag.has_value()) {
      if (tag->name == tag_name) {
        if (tag->closing) {
          --depth;
          if (depth == 0) {
            return HtmlCloseSpan{.start = lt, .end = tag->end};
          }
        } else if (!tag->self_closing) {
          ++depth;
        }
      }
      pos = tag->end;
      continue;
    }
    pos = lt + 1U;
  }
  return std::nullopt;
}

bool contains_html_img_tag(std::string_view text) {
  std::size_t pos = 0;
  while (pos < text.size()) {
    const std::size_t lt = text.find('<', pos);
    if (lt == std::string_view::npos) {
      return false;
    }
    if (const auto tag = match_html_tag(text, lt); tag.has_value()) {
      if (tag->name == "img") {
        return true;
      }
      pos = tag->end;
      continue;
    }
    pos = lt + 1U;
  }
  return false;
}

bool is_html_hr_line(std::string_view line) {
  const std::string_view trimmed = trim_hspace(line);
  if (trimmed.empty() || trimmed[0] != '<') {
    return false;
  }
  const auto tag = match_html_tag(trimmed, 0U);
  return tag.has_value() && !tag->closing && tag->name == "hr" && tag->end == trimmed.size();
}

bool is_pure_html_wrapper_line(std::string_view line) {
  const std::string_view trimmed = trim_hspace(line);
  if (trimmed.empty() || trimmed[0] != '<') {
    return false;
  }
  std::size_t pos = 0;
  bool saw_item = false;
  while (pos < trimmed.size()) {
    while (pos < trimmed.size() && is_ascii_hspace(trimmed[pos])) {
      ++pos;
    }
    if (pos >= trimmed.size()) {
      break;
    }
    if (const auto comment_end = match_html_comment(trimmed, pos); comment_end.has_value()) {
      pos = *comment_end;
      saw_item = true;
      continue;
    }
    const auto tag = match_html_tag(trimmed, pos);
    if (!tag.has_value() || !std::ranges::binary_search(HTML_BLOCK_WRAPPER_TAGS, std::string_view{tag->name})) {
      return false;
    }
    if (tag->name.size() == 1U && !tag->closing && !tag->has_attrs && tag->uppercase_single) {
      return false;
    }
    pos = tag->end;
    saw_item = true;
  }
  return saw_item;
}

bool is_unclosed_html_comment_start(std::string_view line) noexcept {
  const std::string_view trimmed = trim_hspace(line);
  return trimmed.starts_with("<!--") && !match_html_comment(trimmed, 0U).has_value();
}

bool try_skip_html_comment_block(std::span<const std::string_view> lines, std::size_t& idx) noexcept {
  const std::string_view trimmed = trim_hspace(lines[idx]);
  if (!trimmed.starts_with("<!--")) {
    return false;
  }
  if (const auto end = match_html_comment(trimmed, 0U); end.has_value()) {
    if (is_blank_line(trimmed.substr(*end))) {
      ++idx;
      return true;
    }
    // Single-line comment followed by visible content belongs to inline parsing, not a multi-line comment block.
    return false;
  }
  std::size_t scan = idx + 1U;
  while (scan < lines.size()) {
    if (lines[scan].contains("-->")) {
      idx = scan + 1U;
      return true;
    }
    ++scan;
  }
  return false;
}

bool try_skip_html_banner_block(std::span<const std::string_view> lines, std::size_t& idx) {
  const std::string_view first = trim_hspace(lines[idx]);
  if (first.empty() || first[0] != '<') {
    return false;
  }
  const auto open = match_html_tag(first, 0U);
  if (!open.has_value() || open->closing || open->self_closing) {
    return false;
  }
  if (open->name != "p" && open->name != "div" && open->name != "center" && open->name != "figure" &&
      open->name != "picture") {
    return false;
  }
  if (open->name.size() == 1U && !open->has_attrs && open->uppercase_single) {
    return false;
  }

  std::string joined;
  constexpr std::size_t kMaxBannerLines = 32U;
  const std::size_t limit = std::min(lines.size(), idx + kMaxBannerLines);
  std::size_t end_line = idx;
  bool found_close = false;
  int depth = 0;

  for (std::size_t ln = idx; ln < limit; ++ln) {
    if (ln > idx && is_blank_line(lines[ln])) {
      return false;
    }
    if (!joined.empty()) {
      joined.push_back('\n');
    }
    joined.append(lines[ln]);

    std::size_t scan = 0;
    const std::string_view cur = lines[ln];
    while (scan < cur.size()) {
      const std::size_t lt = cur.find('<', scan);
      if (lt == std::string_view::npos) {
        break;
      }
      if (const auto comment_end = match_html_comment(cur, lt); comment_end.has_value()) {
        scan = *comment_end;
        continue;
      }
      if (const auto tag = match_html_tag(cur, lt); tag.has_value()) {
        if (tag->name == open->name) {
          if (tag->closing) {
            --depth;
            if (depth == 0) {
              end_line = ln;
              found_close = true;
            }
          } else if (!tag->self_closing) {
            ++depth;
          }
        }
        scan = tag->end;
        continue;
      }
      scan = lt + 1U;
    }
    if (found_close) {
      break;
    }
  }
  if (!found_close) {
    return false;
  }

  // Verify the entire container holds only tags/whitespace and at least one <img>.
  std::size_t pos = 0;
  bool saw_img = false;
  while (pos < joined.size()) {
    if (is_ascii_space(joined[pos])) {
      ++pos;
      continue;
    }
    if (const auto comment_end = match_html_comment(joined, pos); comment_end.has_value()) {
      pos = *comment_end;
      continue;
    }
    const auto tag = match_html_tag(joined, pos);
    if (!tag.has_value()) {
      return false;
    }
    if (tag->name == "img") {
      saw_img = true;
    } else if (tag->name != "a" && tag->name != "br" &&
               !std::ranges::binary_search(HTML_BLOCK_WRAPPER_TAGS, std::string_view{tag->name})) {
      return false;
    }
    pos = tag->end;
  }

  if (!saw_img) {
    return false;
  }
  idx = end_line + 1U;
  return true;
}

std::optional<DetailsOpenMatch> match_details_open(std::string_view line) {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3U) {
    return std::nullopt;
  }
  const std::string_view trimmed = trim_hspace(strip_indent(line, indent));
  const auto tag = match_html_tag(trimmed, 0U);
  if (!tag.has_value() || tag->closing || tag->self_closing || tag->name != "details") {
    return std::nullopt;
  }
  return DetailsOpenMatch{
      .default_open = html_attrs_has_open(tag->attrs),
      .remainder = trim_hspace(trimmed.substr(tag->end)),
  };
}

bool is_details_close_line(std::string_view line) {
  const std::string_view trimmed = trim_hspace(line);
  const auto tag = match_html_tag(trimmed, 0U);
  return tag.has_value() && tag->closing && tag->name == "details" && trim_hspace(trimmed.substr(tag->end)).empty();
}

}  // namespace orangutan::vkui::md
