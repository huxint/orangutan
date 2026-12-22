#include "doc/markdown_ast.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <ranges>
#include <utility>

namespace orangutan::vkui::md {

namespace {

constexpr int MAX_BLOCK_DEPTH = 16;

[[nodiscard]] constexpr bool is_ascii_space(char ch) noexcept {
  return ch == ' ' || ch == '\t';
}

[[nodiscard]] constexpr bool is_ascii_alpha(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

[[nodiscard]] constexpr bool is_ascii_digit(char ch) noexcept {
  return ch >= '0' && ch <= '9';
}

[[nodiscard]] constexpr bool is_ascii_alnum(char ch) noexcept {
  return is_ascii_alpha(ch) || is_ascii_digit(ch);
}

[[nodiscard]] constexpr bool is_ascii_hex(char ch) noexcept {
  return is_ascii_digit(ch) || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

[[nodiscard]] constexpr bool is_ident_start(char ch) noexcept {
  return is_ascii_alpha(ch) || ch == '_' || static_cast<unsigned char>(ch) >= 0x80U;
}

[[nodiscard]] constexpr bool is_ident_continue(char ch) noexcept {
  return is_ascii_alnum(ch) || ch == '_' || static_cast<unsigned char>(ch) >= 0x80U;
}

[[nodiscard]] constexpr char to_ascii_lower(char ch) noexcept {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char ch : sv) {
    out.push_back(to_ascii_lower(ch));
  }
  return out;
}

[[nodiscard]] std::string_view trim_spaces(std::string_view sv) noexcept {
  while (!sv.empty() && is_ascii_space(sv.front())) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && is_ascii_space(sv.back())) {
    sv.remove_suffix(1);
  }
  return sv;
}

[[nodiscard]] std::size_t count_leading_spaces(std::string_view line) noexcept {
  std::size_t col = 0;
  for (const char ch : line) {
    if (ch == ' ') {
      ++col;
    } else if (ch == '\t') {
      col += 4 - (col % 4);
    } else {
      break;
    }
  }
  return col;
}

[[nodiscard]] std::string_view strip_indent(std::string_view line, std::size_t target_cols) noexcept {
  std::size_t col = 0;
  std::size_t idx = 0;
  while (idx < line.size() && col < target_cols) {
    if (line[idx] == ' ') {
      ++col;
      ++idx;
    } else if (line[idx] == '\t') {
      col += 4 - (col % 4);
      ++idx;
    } else {
      break;
    }
  }
  return line.substr(idx);
}

[[nodiscard]] bool is_blank_line(std::string_view line) noexcept {
  return std::ranges::all_of(line, [](char ch) { return is_ascii_space(ch); });
}

[[nodiscard]] std::string_view trim_leading_spaces(std::string_view sv) noexcept {
  while (!sv.empty() && is_ascii_space(sv.front())) {
    sv.remove_prefix(1);
  }
  return sv;
}

// ---------------------------------------------------------------------------
// Minimal HTML tag sanitizer (GitHub README cleanup; preserves C++ generics)
// ---------------------------------------------------------------------------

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

struct HtmlTagMatch {
  std::string name;
  std::string_view attrs;
  std::size_t end{0};
  bool closing{false};
  bool self_closing{false};
  bool has_attrs{false};
  bool uppercase_single{false};
};

[[nodiscard]] std::optional<std::size_t> match_html_comment(std::string_view text, std::size_t pos) noexcept {
  if (!text.substr(pos).starts_with("<!--")) {
    return std::nullopt;
  }
  const std::size_t close = text.find("-->", pos + 4);
  if (close == std::string_view::npos) {
    return std::nullopt;
  }
  return close + 3;
}

[[nodiscard]] std::optional<HtmlTagMatch> match_html_tag(std::string_view text, std::size_t pos) {
  if (pos >= text.size() || text[pos] != '<') {
    return std::nullopt;
  }
  std::size_t cur = pos + 1;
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
  const bool valid_delim = (after_name == '>' || after_name == '/' || is_ascii_space(after_name) ||
                            after_name == '\n' || after_name == '\r');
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
    const bool only_ws = std::ranges::all_of(attrs, [](char c) { return is_ascii_space(c) || c == '\n' || c == '\r'; });
    if (!only_ws) {
      return std::nullopt;
    }
    attrs = {};
  }

  bool self_closing = false;
  if (!closing) {
    while (!attrs.empty() && (is_ascii_space(attrs.back()) || attrs.back() == '\n' || attrs.back() == '\r')) {
      attrs.remove_suffix(1);
    }
    if (!attrs.empty() && attrs.back() == '/') {
      self_closing = true;
      attrs.remove_suffix(1);
    }
    while (!attrs.empty() && (is_ascii_space(attrs.front()) || attrs.front() == '\n' || attrs.front() == '\r')) {
      attrs.remove_prefix(1);
    }
    while (!attrs.empty() && (is_ascii_space(attrs.back()) || attrs.back() == '\n' || attrs.back() == '\r')) {
      attrs.remove_suffix(1);
    }
  }

  return HtmlTagMatch{
      .name = std::move(lower_name),
      .attrs = attrs,
      .end = close_pos + 1,
      .closing = closing,
      .self_closing = self_closing,
      .has_attrs = !attrs.empty(),
      .uppercase_single = (raw_name.size() == 1U && raw_name[0] >= 'A' && raw_name[0] <= 'Z'),
  };
}

[[nodiscard]] std::optional<std::string_view> extract_html_attr(std::string_view attrs, std::string_view key) {
  std::size_t i = 0;
  while (i < attrs.size()) {
    while (i < attrs.size() && (is_ascii_space(attrs[i]) || attrs[i] == '\n' || attrs[i] == '\r')) {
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
    while (i < attrs.size() && (is_ascii_space(attrs[i]) || attrs[i] == '\n' || attrs[i] == '\r')) {
      ++i;
    }
    if (i >= attrs.size() || attrs[i] != '=') {
      continue;
    }
    ++i;
    while (i < attrs.size() && (is_ascii_space(attrs[i]) || attrs[i] == '\n' || attrs[i] == '\r')) {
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
      while (i < attrs.size() && !is_ascii_space(attrs[i]) && attrs[i] != '\n' && attrs[i] != '\r') {
        ++i;
      }
      val = attrs.substr(vstart, i - vstart);
    }
    if (found_key.size() == key.size() && to_lower_ascii(found_key) == key) {
      return val;
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::string decode_basic_html_entities(std::string_view sv) {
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
        i += 5;
        continue;
      }
      if (rest.starts_with("&lt;")) {
        out.push_back('<');
        i += 4;
        continue;
      }
      if (rest.starts_with("&gt;")) {
        out.push_back('>');
        i += 4;
        continue;
      }
      if (rest.starts_with("&quot;")) {
        out.push_back('"');
        i += 6;
        continue;
      }
      if (rest.starts_with("&#39;") || rest.starts_with("&apos;")) {
        out.push_back('\'');
        i += rest.starts_with("&#39;") ? 5U : 6U;
        continue;
      }
      if (rest.starts_with("&nbsp;")) {
        out.push_back(' ');
        i += 6;
        continue;
      }
      if (rest.starts_with("&middot;")) {
        out.append("·");
        i += 8;
        continue;
      }
    }
    out.push_back(sv[i]);
    ++i;
  }
  return out;
}

[[nodiscard]] bool is_badge_image_url(std::string_view url) {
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

[[nodiscard]] bool is_preceded_by_ident(std::string_view text, std::size_t pos) noexcept {
  if (pos == 0U) {
    return false;
  }
  const char prev = text[pos - 1U];
  return is_ascii_alnum(prev) || prev == '_' || prev == ':';
}

struct HtmlCloseSpan {
  std::size_t start{0};
  std::size_t end{0};
};

[[nodiscard]] std::optional<HtmlCloseSpan>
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
    pos = lt + 1;
  }
  return std::nullopt;
}

[[nodiscard]] bool contains_html_img_tag(std::string_view text) {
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
    pos = lt + 1;
  }
  return false;
}

[[nodiscard]] std::vector<std::string_view> split_lines(std::string_view input) {
  std::vector<std::string_view> lines;
  if (input.empty()) {
    return lines;
  }
  std::size_t start = 0;
  while (start <= input.size()) {
    std::size_t pos = start;
    while (pos < input.size() && input[pos] != '\n' && input[pos] != '\r') {
      ++pos;
    }
    lines.push_back(input.substr(start, pos - start));
    if (pos >= input.size()) {
      break;
    }
    if (input[pos] == '\r' && pos + 1 < input.size() && input[pos + 1] == '\n') {
      start = pos + 2;
    } else {
      start = pos + 1;
    }
    if (start == input.size()) {
      break;
    }
  }
  return lines;
}

void split_lines_with_ranges(std::string_view input,
                             std::uint32_t base_offset,
                             std::vector<std::string_view>& lines,
                             std::vector<std::pair<std::uint32_t, std::uint32_t>>& ranges) {
  lines.clear();
  ranges.clear();
  if (input.empty()) {
    return;
  }
  std::size_t start = 0;
  while (start <= input.size()) {
    std::size_t pos = start;
    while (pos < input.size() && input[pos] != '\n' && input[pos] != '\r') {
      ++pos;
    }
    std::size_t next_start = pos;
    if (pos < input.size()) {
      if (input[pos] == '\r' && pos + 1 < input.size() && input[pos + 1] == '\n') {
        next_start = pos + 2;
      } else {
        next_start = pos + 1;
      }
    }
    lines.push_back(input.substr(start, pos - start));
    ranges.emplace_back(base_offset + static_cast<std::uint32_t>(start),
                        base_offset + static_cast<std::uint32_t>(next_start));
    if (pos >= input.size() || next_start == input.size()) {
      break;
    }
    start = next_start;
  }
}

// ---------------------------------------------------------------------------
// Multi-language syntax tokenizer
// ---------------------------------------------------------------------------

enum class LangId : std::uint8_t {
  generic = 0,
  cpp,
  python,
  js_ts,
  rust,
  shell,
  json,
  yaml,
  sql,
  glsl,
  lua,
};

[[nodiscard]] LangId detect_language(std::string_view raw_lang) {
  const std::string lang = to_lower_ascii(trim_spaces(raw_lang));
  if (lang == "c" || lang == "h" || lang == "cpp" || lang == "c++" || lang == "cxx" || lang == "cc" || lang == "hpp" ||
      lang == "hxx" || lang == "hh" || lang == "inl") {
    return LangId::cpp;
  }
  if (lang == "py" || lang == "python" || lang == "python3" || lang == "pyi") {
    return LangId::python;
  }
  if (lang == "js" || lang == "javascript" || lang == "jsx" || lang == "mjs" || lang == "cjs" || lang == "ts" ||
      lang == "typescript" || lang == "tsx") {
    return LangId::js_ts;
  }
  if (lang == "rs" || lang == "rust") {
    return LangId::rust;
  }
  if (lang == "sh" || lang == "bash" || lang == "zsh" || lang == "shell" || lang == "fish" || lang == "console") {
    return LangId::shell;
  }
  if (lang == "json" || lang == "jsonc" || lang == "ui" || lang == "ui:metrics" || lang == "ui:chart" ||
      lang == "ui:steps" || lang == "ui:cards" || lang == "ui:actions" || lang == "ui-metrics" ||
      lang == "ui-chart" || lang == "ui-steps" || lang == "ui-cards" || lang == "ui-actions" ||
      lang == "metrics" || lang == "kpi" || lang == "chart" || lang == "steps" || lang == "timeline" ||
      lang == "cards" || lang == "compare" || lang == "actions" || lang == "choices") {
    return LangId::json;
  }
  if (lang == "yaml" || lang == "yml") {
    return LangId::yaml;
  }
  if (lang == "sql" || lang == "sqlite" || lang == "postgres" || lang == "postgresql" || lang == "mysql") {
    return LangId::sql;
  }
  if (lang == "glsl" || lang == "vert" || lang == "frag" || lang == "comp" || lang == "geom" || lang == "tesc" ||
      lang == "tese" || lang == "shader") {
    return LangId::glsl;
  }
  if (lang == "lua") {
    return LangId::lua;
  }
  return LangId::generic;
}

constexpr auto CPP_KEYWORDS = std::to_array<std::string_view>({
    "alignas",
    "alignof",
    "and",
    "asm",
    "auto",
    "break",
    "case",
    "catch",
    "class",
    "co_await",
    "co_return",
    "co_yield",
    "concept",
    "const",
    "const_cast",
    "consteval",
    "constexpr",
    "constinit",
    "continue",
    "decltype",
    "default",
    "delete",
    "do",
    "dynamic_cast",
    "else",
    "enum",
    "explicit",
    "export",
    "extern",
    "false",
    "final",
    "for",
    "friend",
    "goto",
    "if",
    "import",
    "inline",
    "module",
    "mutable",
    "namespace",
    "new",
    "noexcept",
    "not",
    "nullptr",
    "operator",
    "or",
    "override",
    "private",
    "protected",
    "public",
    "reinterpret_cast",
    "requires",
    "return",
    "sizeof",
    "static",
    "static_assert",
    "static_cast",
    "struct",
    "switch",
    "template",
    "this",
    "thread_local",
    "throw",
    "true",
    "try",
    "typedef",
    "typeid",
    "typename",
    "union",
    "using",
    "virtual",
    "volatile",
    "while",
});
static_assert(std::ranges::is_sorted(CPP_KEYWORDS));

constexpr auto CPP_TYPES = std::to_array<std::string_view>({
    "array",    "bool",     "byte",     "char",     "char16_t",   "char32_t",      "char8_t",       "deque",
    "double",   "expected", "float",    "function", "int",        "int16_t",       "int32_t",       "int64_t",
    "int8_t",   "long",     "map",      "optional", "pair",       "ptrdiff_t",     "set",           "shared_ptr",
    "short",    "signed",   "size_t",   "span",     "std",        "string",        "string_view",   "tuple",
    "uint16_t", "uint32_t", "uint64_t", "uint8_t",  "unique_ptr", "unordered_map", "unordered_set", "unsigned",
    "variant",  "vector",   "void",     "wchar_t",
});
static_assert(std::ranges::is_sorted(CPP_TYPES));

constexpr auto PYTHON_KEYWORDS = std::to_array<std::string_view>({
    "False",  "None",     "True",   "and", "as",    "assert", "async",  "await",    "break", "case",
    "class",  "continue", "def",    "del", "elif",  "else",   "except", "finally",  "for",   "from",
    "global", "if",       "import", "in",  "is",    "lambda", "match",  "nonlocal", "not",   "or",
    "pass",   "raise",    "return", "try", "while", "with",   "yield",
});
static_assert(std::ranges::is_sorted(PYTHON_KEYWORDS));

constexpr auto PYTHON_TYPES = std::to_array<std::string_view>({
    "Any",  "Callable", "Dict",      "List", "Optional", "Sequence", "Set",  "Tuple", "Union", "bool",  "bytes",
    "dict", "float",    "frozenset", "int",  "list",     "object",   "self", "set",   "str",   "tuple", "type",
});
static_assert(std::ranges::is_sorted(PYTHON_TYPES));

constexpr auto JS_KEYWORDS = std::to_array<std::string_view>({
    "abstract",  "as",       "async",      "await",     "break",  "case",     "catch",     "class",     "const",
    "continue",  "debugger", "declare",    "default",   "delete", "do",       "else",      "enum",      "export",
    "extends",   "false",    "finally",    "for",       "from",   "function", "get",       "if",        "implements",
    "import",    "in",       "instanceof", "interface", "keyof",  "let",      "namespace", "new",       "null",
    "of",        "override", "private",    "protected", "public", "readonly", "return",    "satisfies", "set",
    "static",    "super",    "switch",     "this",      "throw",  "true",     "try",       "type",      "typeof",
    "undefined", "var",      "void",       "while",     "with",   "yield",
});
static_assert(std::ranges::is_sorted(JS_KEYWORDS));

constexpr auto JS_TYPES = std::to_array<std::string_view>({
    "Array",  "BigInt", "Date",   "Error",   "Map",   "Object", "Promise", "Record", "RegExp", "Set",
    "Symbol", "any",    "bigint", "boolean", "never", "number", "object",  "string", "symbol", "unknown",
});
static_assert(std::ranges::is_sorted(JS_TYPES));

constexpr auto RUST_KEYWORDS = std::to_array<std::string_view>({
    "as",     "async", "await", "break",  "const", "continue", "crate", "dyn",    "else",   "enum",
    "extern", "false", "fn",    "for",    "if",    "impl",     "in",    "let",    "loop",   "match",
    "mod",    "move",  "mut",   "pub",    "ref",   "return",   "self",  "static", "struct", "super",
    "trait",  "true",  "type",  "unsafe", "use",   "where",    "while",
});
static_assert(std::ranges::is_sorted(RUST_KEYWORDS));

constexpr auto RUST_TYPES = std::to_array<std::string_view>({
    "Arc", "Box",  "Err", "Ok",  "Option", "Rc", "Result", "Self", "Some", "String", "Vec", "bool", "char", "f32",
    "f64", "i128", "i16", "i32", "i64",    "i8", "isize",  "str",  "u128", "u16",    "u32", "u64",  "u8",   "usize",
});
static_assert(std::ranges::is_sorted(RUST_TYPES));

constexpr auto SHELL_KEYWORDS = std::to_array<std::string_view>({
    "break",  "case", "continue", "do",       "done", "elif", "else",  "esac",     "export",
    "false",  "fi",   "for",      "function", "if",   "in",   "local", "readonly", "return",
    "select", "set",  "shift",    "source",   "then", "true", "unset", "until",    "while",
});
static_assert(std::ranges::is_sorted(SHELL_KEYWORDS));

constexpr auto SHELL_BUILTINS = std::to_array<std::string_view>({
    "awk",  "cat", "cd",   "chmod", "cp",   "curl", "echo",  "eval",  "exec",   "exit",
    "find", "git", "grep", "head",  "ls",   "make", "mkdir", "mv",    "printf", "pwd",
    "read", "rm",  "sed",  "sort",  "tail", "test", "tr",    "xargs", "xmake",
});
static_assert(std::ranges::is_sorted(SHELL_BUILTINS));

constexpr auto JSON_KEYWORDS = std::to_array<std::string_view>({
    "false",
    "null",
    "true",
});
static_assert(std::ranges::is_sorted(JSON_KEYWORDS));

constexpr auto YAML_KEYWORDS = std::to_array<std::string_view>({
    "false",
    "no",
    "null",
    "off",
    "on",
    "true",
    "yes",
    "~",
});
static_assert(std::ranges::is_sorted(YAML_KEYWORDS));

constexpr auto SQL_KEYWORDS = std::to_array<std::string_view>({
    "add",    "all",     "alter",       "and",        "as",        "asc",     "begin",    "between", "by",
    "case",   "check",   "commit",      "conflict",   "create",    "default", "delete",   "desc",    "distinct",
    "drop",   "else",    "end",         "exists",     "false",     "foreign", "from",     "group",   "having",
    "in",     "index",   "inner",       "insert",     "into",      "is",      "join",     "key",     "left",
    "like",   "limit",   "not",         "null",       "offset",    "on",      "or",       "order",   "outer",
    "pragma", "primary", "recursive",   "references", "returning", "right",   "rollback", "select",  "set",
    "table",  "then",    "transaction", "true",       "union",     "unique",  "update",   "using",   "values",
    "view",   "virtual", "when",        "where",      "with",
});
static_assert(std::ranges::is_sorted(SQL_KEYWORDS));

constexpr auto SQL_TYPES = std::to_array<std::string_view>({
    "bigint",  "blob", "bool",  "boolean", "char", "date",     "decimal", "double",    "float", "int",
    "integer", "json", "jsonb", "numeric", "real", "smallint", "text",    "timestamp", "uuid",  "varchar",
});
static_assert(std::ranges::is_sorted(SQL_TYPES));

constexpr auto GLSL_KEYWORDS = std::to_array<std::string_view>({
    "attribute", "break",     "buffer",  "case",     "centroid", "coherent",      "const",  "continue",   "default",
    "discard",   "do",        "else",    "false",    "flat",     "for",           "highp",  "if",         "in",
    "inout",     "invariant", "layout",  "lowp",     "mediump",  "noperspective", "out",    "patch",      "precise",
    "readonly",  "restrict",  "return",  "sample",   "shared",   "smooth",        "struct", "subroutine", "switch",
    "true",      "uniform",   "varying", "volatile", "while",    "writeonly",
});
static_assert(std::ranges::is_sorted(GLSL_KEYWORDS));

constexpr auto GLSL_TYPES = std::to_array<std::string_view>({
    "bool",        "bvec2", "bvec3", "bvec4", "double", "dvec2", "dvec3", "dvec4",     "float",
    "int",         "ivec2", "ivec3", "ivec4", "mat2",   "mat3",  "mat4",  "sampler2D", "sampler3D",
    "samplerCube", "uint",  "uvec2", "uvec3", "uvec4",  "vec2",  "vec3",  "vec4",      "void",
});
static_assert(std::ranges::is_sorted(GLSL_TYPES));

constexpr auto LUA_KEYWORDS = std::to_array<std::string_view>({
    "and", "break", "do",  "else", "elseif", "end",    "false",  "for",  "function", "goto",  "if",
    "in",  "local", "nil", "not",  "or",     "repeat", "return", "then", "true",     "until", "while",
});
static_assert(std::ranges::is_sorted(LUA_KEYWORDS));

constexpr auto LUA_TYPES = std::to_array<std::string_view>({
    "coroutine", "io",     "ipairs", "math",  "next",     "os",       "package", "pairs", "pcall",  "print",
    "require",   "select", "string", "table", "tonumber", "tostring", "type",    "utf8",  "xpcall",
});
static_assert(std::ranges::is_sorted(LUA_TYPES));

constexpr auto GENERIC_KEYWORDS = std::to_array<std::string_view>({
    "break",  "case",   "class",  "const",    "continue", "default", "else",  "enum", "false",
    "fn",     "for",    "func",   "function", "if",       "import",  "in",    "let",  "null",
    "return", "struct", "switch", "true",     "type",     "var",     "while",
});
static_assert(std::ranges::is_sorted(GENERIC_KEYWORDS));

struct LangSpec {
  LangId id{LangId::generic};
  std::string_view line_comment{};
  std::string_view block_comment_open{};
  std::string_view block_comment_close{};
  bool has_preprocessor{false};
  bool single_quote_string{true};
  bool double_quote_string{true};
  bool backtick_string{false};
  bool triple_quote_string{false};
  bool case_insensitive_keywords{false};
  bool dollar_vars{false};
  std::span<const std::string_view> keywords{};
  std::span<const std::string_view> types{};
};

[[nodiscard]] LangSpec spec_for(LangId id) noexcept {
  switch (id) {
    case LangId::cpp:
      return LangSpec{
          .id = id,
          .line_comment = "//",
          .block_comment_open = "/*",
          .block_comment_close = "*/",
          .has_preprocessor = true,
          .keywords = CPP_KEYWORDS,
          .types = CPP_TYPES,
      };
    case LangId::python:
      return LangSpec{
          .id = id,
          .line_comment = "#",
          .triple_quote_string = true,
          .keywords = PYTHON_KEYWORDS,
          .types = PYTHON_TYPES,
      };
    case LangId::js_ts:
      return LangSpec{
          .id = id,
          .line_comment = "//",
          .block_comment_open = "/*",
          .block_comment_close = "*/",
          .backtick_string = true,
          .keywords = JS_KEYWORDS,
          .types = JS_TYPES,
      };
    case LangId::rust:
      return LangSpec{
          .id = id,
          .line_comment = "//",
          .block_comment_open = "/*",
          .block_comment_close = "*/",
          .keywords = RUST_KEYWORDS,
          .types = RUST_TYPES,
      };
    case LangId::shell:
      return LangSpec{
          .id = id,
          .line_comment = "#",
          .backtick_string = true,
          .dollar_vars = true,
          .keywords = SHELL_KEYWORDS,
          .types = SHELL_BUILTINS,
      };
    case LangId::json:
      return LangSpec{
          .id = id,
          .line_comment = "//",
          .block_comment_open = "/*",
          .block_comment_close = "*/",
          .single_quote_string = false,
          .keywords = JSON_KEYWORDS,
      };
    case LangId::yaml:
      return LangSpec{
          .id = id,
          .line_comment = "#",
          .keywords = YAML_KEYWORDS,
      };
    case LangId::sql:
      return LangSpec{
          .id = id,
          .line_comment = "--",
          .block_comment_open = "/*",
          .block_comment_close = "*/",
          .case_insensitive_keywords = true,
          .keywords = SQL_KEYWORDS,
          .types = SQL_TYPES,
      };
    case LangId::glsl:
      return LangSpec{
          .id = id,
          .line_comment = "//",
          .block_comment_open = "/*",
          .block_comment_close = "*/",
          .has_preprocessor = true,
          .single_quote_string = false,
          .keywords = GLSL_KEYWORDS,
          .types = GLSL_TYPES,
      };
    case LangId::lua:
      return LangSpec{
          .id = id,
          .line_comment = "--",
          .block_comment_open = "--[[",
          .block_comment_close = "]]",
          .keywords = LUA_KEYWORDS,
          .types = LUA_TYPES,
      };
    case LangId::generic:
      return LangSpec{
          .id = id,
          .line_comment = "//",
          .block_comment_open = "/*",
          .block_comment_close = "*/",
          .keywords = GENERIC_KEYWORDS,
      };
  }
  return LangSpec{};
}

enum class LexerState : std::uint8_t {
  normal = 0,
  block_comment,
  triple_double_string,
  triple_single_string,
  backtick_string,
};

void push_token(std::vector<CodeToken>& out, TokenKind kind, std::string_view text) {
  if (text.empty()) {
    return;
  }
  if (!out.empty() && out.back().kind == kind) {
    out.back().text.append(text);
  } else {
    out.push_back(CodeToken{.kind = kind, .text = std::string(text)});
  }
}

[[nodiscard]] bool is_operator_char(char ch) noexcept {
  constexpr std::string_view kOps = "+-*/%=!<>&|^~?:.,;()[]{}@\\";
  return kOps.contains(ch);
}

[[nodiscard]] bool is_pascal_type_name(std::string_view ident) noexcept {
  if (ident.size() < 2 || ident[0] < 'A' || ident[0] > 'Z') {
    return false;
  }
  return std::ranges::any_of(ident.substr(1), [](char ch) { return ch >= 'a' && ch <= 'z'; });
}

[[nodiscard]] std::size_t
scan_quoted_string(std::string_view line, std::size_t start, char quote, bool sql_doubled_quote) noexcept {
  std::size_t i = start + 1;
  while (i < line.size()) {
    if (sql_doubled_quote && line[i] == quote) {
      if (i + 1 < line.size() && line[i + 1] == quote) {
        i += 2;
        continue;
      }
      return i + 1;
    }
    if (!sql_doubled_quote && line[i] == '\\' && i + 1 < line.size()) {
      i += 2;
      continue;
    }
    if (line[i] == quote) {
      return i + 1;
    }
    ++i;
  }
  return line.size();
}

[[nodiscard]] std::size_t scan_number(std::string_view line, std::size_t start, LangId lang) noexcept {
  std::size_t i = start;
  if (line[i] == '0' && i + 1 < line.size() &&
      (line[i + 1] == 'x' || line[i + 1] == 'X' || line[i + 1] == 'b' || line[i + 1] == 'B' || line[i + 1] == 'o' ||
       line[i + 1] == 'O')) {
    i += 2;
    while (i < line.size() && (is_ascii_hex(line[i]) || line[i] == '_' || (lang == LangId::cpp && line[i] == '\''))) {
      ++i;
    }
  } else {
    while (i < line.size() && (is_ascii_digit(line[i]) || line[i] == '_' || (lang == LangId::cpp && line[i] == '\''))) {
      ++i;
    }
    if (i < line.size() && line[i] == '.' && i + 1 < line.size() && is_ascii_digit(line[i + 1])) {
      ++i;
      while (i < line.size() && (is_ascii_digit(line[i]) || line[i] == '_')) {
        ++i;
      }
    }
    if (i < line.size() && (line[i] == 'e' || line[i] == 'E')) {
      std::size_t exp = i + 1;
      if (exp < line.size() && (line[exp] == '+' || line[exp] == '-')) {
        ++exp;
      }
      if (exp < line.size() && is_ascii_digit(line[exp])) {
        i = exp + 1;
        while (i < line.size() && (is_ascii_digit(line[i]) || line[i] == '_')) {
          ++i;
        }
      }
    }
  }
  // Numeric type suffixes like u32, ULL, f, F, i64.
  while (i < line.size() && is_ascii_alnum(line[i])) {
    ++i;
  }
  return i;
}

[[nodiscard]] bool next_non_space_is(std::string_view line, std::size_t pos, char target) noexcept {
  while (pos < line.size() && is_ascii_space(line[pos])) {
    ++pos;
  }
  return pos < line.size() && line[pos] == target;
}

[[nodiscard]] CodeLine tokenize_yaml_line(std::string_view line) {
  CodeLine out;
  std::size_t i = 0;

  while (i < line.size() && is_ascii_space(line[i])) {
    ++i;
  }
  if (i > 0) {
    push_token(out.tokens, TokenKind::plain, line.substr(0, i));
  }
  if (i >= line.size()) {
    return out;
  }

  const std::string_view rest = line.substr(i);
  if (rest == "---" || rest == "...") {
    push_token(out.tokens, TokenKind::preprocessor, rest);
    return out;
  }
  if (line[i] == '#') {
    push_token(out.tokens, TokenKind::comment, rest);
    return out;
  }

  // Optional list dash prefix "- "
  if (line[i] == '-' && (i + 1 == line.size() || is_ascii_space(line[i + 1]))) {
    push_token(out.tokens, TokenKind::operator_tok, line.substr(i, 1));
    ++i;
    const std::size_t ws_start = i;
    while (i < line.size() && is_ascii_space(line[i])) {
      ++i;
    }
    if (i > ws_start) {
      push_token(out.tokens, TokenKind::plain, line.substr(ws_start, i - ws_start));
    }
  }

  // Detect mapping key: "<key>:" followed by whitespace or EOL (not inside quotes).
  if (i < line.size() && line[i] != '#' && line[i] != '"' && line[i] != '\'') {
    std::size_t colon = i;
    while (colon < line.size() && line[colon] != ':' && line[colon] != '#') {
      ++colon;
    }
    if (colon > i && colon < line.size() && line[colon] == ':' &&
        (colon + 1 == line.size() || is_ascii_space(line[colon + 1]))) {
      push_token(out.tokens, TokenKind::type, line.substr(i, colon - i));
      push_token(out.tokens, TokenKind::operator_tok, line.substr(colon, 1));
      i = colon + 1;
    }
  }

  // Tokenize remainder (values, strings, booleans, numbers, comments).
  while (i < line.size()) {
    if (is_ascii_space(line[i])) {
      const std::size_t start = i;
      while (i < line.size() && is_ascii_space(line[i])) {
        ++i;
      }
      push_token(out.tokens, TokenKind::plain, line.substr(start, i - start));
      continue;
    }
    if (line[i] == '#') {
      push_token(out.tokens, TokenKind::comment, line.substr(i));
      break;
    }
    if (line[i] == '"' || line[i] == '\'') {
      const std::size_t end = scan_quoted_string(line, i, line[i], false);
      push_token(out.tokens, TokenKind::string, line.substr(i, end - i));
      i = end;
      continue;
    }
    if (line[i] == '[' || line[i] == ']' || line[i] == '{' || line[i] == '}' || line[i] == ',') {
      push_token(out.tokens, TokenKind::operator_tok, line.substr(i, 1));
      ++i;
      continue;
    }
    if (is_ascii_digit(line[i]) ||
        ((line[i] == '-' || line[i] == '+') && i + 1 < line.size() && is_ascii_digit(line[i + 1]))) {
      const std::size_t num_start = i;
      if (line[i] == '-' || line[i] == '+') {
        ++i;
      }
      const std::size_t num_end = scan_number(line, i, LangId::yaml);
      if (num_end == line.size() || is_ascii_space(line[num_end]) || line[num_end] == ',' || line[num_end] == ']' ||
          line[num_end] == '}' || line[num_end] == '#') {
        push_token(out.tokens, TokenKind::number, line.substr(num_start, num_end - num_start));
        i = num_end;
        continue;
      }
      i = num_start;
    }
    const std::size_t start = i;
    while (i < line.size() && !is_ascii_space(line[i]) && line[i] != ',' && line[i] != ']' && line[i] != '}' &&
           line[i] != '#') {
      ++i;
    }
    const std::string_view word = line.substr(start, i - start);
    const std::string lowered = to_lower_ascii(word);
    if (std::ranges::binary_search(YAML_KEYWORDS, std::string_view{lowered})) {
      push_token(out.tokens, TokenKind::keyword, word);
    } else {
      push_token(out.tokens, TokenKind::string, word);
    }
  }
  return out;
}

[[nodiscard]] CodeLine tokenize_line_with_spec(std::string_view line, const LangSpec& spec, LexerState& state) {
  if (spec.id == LangId::yaml) {
    return tokenize_yaml_line(line);
  }

  CodeLine out;
  std::size_t i = 0;

  // Continue active multi-line state from previous line.
  if (state == LexerState::block_comment) {
    const std::size_t close = line.find(spec.block_comment_close);
    if (close == std::string_view::npos) {
      push_token(out.tokens, TokenKind::comment, line);
      return out;
    }
    const std::size_t end = close + spec.block_comment_close.size();
    push_token(out.tokens, TokenKind::comment, line.substr(0, end));
    state = LexerState::normal;
    i = end;
  } else if (state == LexerState::triple_double_string || state == LexerState::triple_single_string) {
    const std::string_view delim = (state == LexerState::triple_double_string) ? "\"\"\"" : "'''";
    const std::size_t close = line.find(delim);
    if (close == std::string_view::npos) {
      push_token(out.tokens, TokenKind::string, line);
      return out;
    }
    const std::size_t end = close + 3;
    push_token(out.tokens, TokenKind::string, line.substr(0, end));
    state = LexerState::normal;
    i = end;
  } else if (state == LexerState::backtick_string) {
    while (i < line.size()) {
      if (line[i] == '\\' && i + 1 < line.size()) {
        i += 2;
        continue;
      }
      if (line[i] == '`') {
        ++i;
        state = LexerState::normal;
        break;
      }
      ++i;
    }
    push_token(out.tokens, TokenKind::string, line.substr(0, i));
    if (i >= line.size()) {
      return out;
    }
  }

  bool at_line_start = (i == 0);
  bool after_include = false;

  while (i < line.size()) {
    const char ch = line[i];

    if (is_ascii_space(ch)) {
      const std::size_t start = i;
      while (i < line.size() && is_ascii_space(line[i])) {
        ++i;
      }
      push_token(out.tokens, TokenKind::plain, line.substr(start, i - start));
      continue;
    }

    // Shebang in shell scripts.
    if (spec.id == LangId::shell && at_line_start && line.substr(i).starts_with("#!")) {
      push_token(out.tokens, TokenKind::preprocessor, line.substr(i));
      break;
    }

    // C / C++ / GLSL preprocessor directives.
    if (spec.has_preprocessor && at_line_start && ch == '#') {
      at_line_start = false;
      std::size_t end = i + 1;
      while (end < line.size() && is_ascii_space(line[end])) {
        ++end;
      }
      const std::size_t dir_start = end;
      while (end < line.size() && is_ident_continue(line[end])) {
        ++end;
      }
      const std::string_view directive = line.substr(dir_start, end - dir_start);
      push_token(out.tokens, TokenKind::preprocessor, line.substr(i, end - i));
      after_include = (directive == "include");
      i = end;
      continue;
    }

    // Angle-bracket header right after #include.
    if (after_include && ch == '<') {
      after_include = false;
      const std::size_t close = line.find('>', i + 1);
      const std::size_t end = (close == std::string_view::npos) ? line.size() : close + 1;
      push_token(out.tokens, TokenKind::string, line.substr(i, end - i));
      i = end;
      continue;
    }
    after_include = false;

    // Rust attributes #[...] / #![...] and Python decorators @name.
    if (spec.id == LangId::rust && ch == '#' &&
        (line.substr(i).starts_with("#[") || line.substr(i).starts_with("#!["))) {
      at_line_start = false;
      const std::size_t close = line.find(']', i + 2);
      const std::size_t end = (close == std::string_view::npos) ? line.size() : close + 1;
      push_token(out.tokens, TokenKind::preprocessor, line.substr(i, end - i));
      i = end;
      continue;
    }
    if (spec.id == LangId::python && at_line_start && ch == '@') {
      at_line_start = false;
      std::size_t end = i + 1;
      while (end < line.size() && (is_ident_continue(line[end]) || line[end] == '.')) {
        ++end;
      }
      push_token(out.tokens, TokenKind::preprocessor, line.substr(i, end - i));
      i = end;
      continue;
    }

    at_line_start = false;

    // Block comment start (check before line comment so Lua "--[[" beats "--").
    if (!spec.block_comment_open.empty() && line.substr(i).starts_with(spec.block_comment_open)) {
      const std::size_t body_start = i + spec.block_comment_open.size();
      const std::size_t close = line.find(spec.block_comment_close, body_start);
      if (close == std::string_view::npos) {
        push_token(out.tokens, TokenKind::comment, line.substr(i));
        state = LexerState::block_comment;
        break;
      }
      const std::size_t end = close + spec.block_comment_close.size();
      push_token(out.tokens, TokenKind::comment, line.substr(i, end - i));
      i = end;
      continue;
    }

    // Line comment.
    if (!spec.line_comment.empty() && line.substr(i).starts_with(spec.line_comment)) {
      push_token(out.tokens, TokenKind::comment, line.substr(i));
      break;
    }
    if (spec.id == LangId::generic && ch == '#') {
      push_token(out.tokens, TokenKind::comment, line.substr(i));
      break;
    }

    // Python triple-quoted strings (with optional f/r/b/u prefix).
    if (spec.triple_quote_string) {
      std::size_t q = i;
      if (q + 1 < line.size() &&
          (ch == 'f' || ch == 'F' || ch == 'r' || ch == 'R' || ch == 'b' || ch == 'B' || ch == 'u' || ch == 'U')) {
        if (line[q + 1] == '"' || line[q + 1] == '\'') {
          ++q;
        }
      }
      if (line.substr(q).starts_with("\"\"\"") || line.substr(q).starts_with("'''")) {
        const std::string_view delim = line.substr(q, 3);
        const std::size_t close = line.find(delim, q + 3);
        if (close == std::string_view::npos) {
          push_token(out.tokens, TokenKind::string, line.substr(i));
          state = (delim[0] == '"') ? LexerState::triple_double_string : LexerState::triple_single_string;
          break;
        }
        const std::size_t end = close + 3;
        push_token(out.tokens, TokenKind::string, line.substr(i, end - i));
        i = end;
        continue;
      }
      if (q > i && (line[q] == '"' || line[q] == '\'')) {
        const std::size_t end = scan_quoted_string(line, q, line[q], false);
        push_token(out.tokens, TokenKind::string, line.substr(i, end - i));
        i = end;
        continue;
      }
    }

    // Double-quoted strings (and JSON property keys).
    if (spec.double_quote_string && ch == '"') {
      const std::size_t end = scan_quoted_string(line, i, '"', false);
      const TokenKind kind =
          (spec.id == LangId::json && next_non_space_is(line, end, ':')) ? TokenKind::type : TokenKind::string;
      push_token(out.tokens, kind, line.substr(i, end - i));
      i = end;
      continue;
    }

    // Single-quoted strings / char literals (careful with Rust lifetimes like 'a / 'static).
    if (spec.single_quote_string && ch == '\'') {
      if (spec.id == LangId::rust) {
        if (i + 2 < line.size() && line[i + 1] != '\\' && line[i + 2] == '\'') {
          push_token(out.tokens, TokenKind::string, line.substr(i, 3));
          i += 3;
          continue;
        }
        if (i + 3 < line.size() && line[i + 1] == '\\' && line[i + 3] == '\'') {
          push_token(out.tokens, TokenKind::string, line.substr(i, 4));
          i += 4;
          continue;
        }
        if (i + 1 < line.size() && is_ident_start(line[i + 1])) {
          std::size_t end = i + 2;
          while (end < line.size() && is_ident_continue(line[end])) {
            ++end;
          }
          push_token(out.tokens, TokenKind::type, line.substr(i, end - i));
          i = end;
          continue;
        }
      }
      const std::size_t end = scan_quoted_string(line, i, '\'', spec.id == LangId::sql);
      push_token(out.tokens, TokenKind::string, line.substr(i, end - i));
      i = end;
      continue;
    }

    // Backtick template / command substitution strings.
    if (spec.backtick_string && ch == '`') {
      std::size_t end = i + 1;
      bool closed = false;
      while (end < line.size()) {
        if (line[end] == '\\' && end + 1 < line.size()) {
          end += 2;
          continue;
        }
        if (line[end] == '`') {
          ++end;
          closed = true;
          break;
        }
        ++end;
      }
      push_token(out.tokens, TokenKind::string, line.substr(i, end - i));
      if (!closed && spec.id == LangId::js_ts) {
        state = LexerState::backtick_string;
      }
      i = end;
      continue;
    }

    // Shell $VAR / ${VAR}.
    if (spec.dollar_vars && ch == '$') {
      std::size_t end = i + 1;
      if (end < line.size() && line[end] == '{') {
        const std::size_t close = line.find('}', end + 1);
        end = (close == std::string_view::npos) ? line.size() : close + 1;
      } else {
        while (end < line.size() && (is_ascii_alnum(line[end]) || line[end] == '_' || line[end] == '?' ||
                                     line[end] == '@' || line[end] == '#' || line[end] == '*')) {
          ++end;
        }
      }
      push_token(out.tokens, TokenKind::type, line.substr(i, end - i));
      i = end;
      continue;
    }

    // Numbers (including negative numbers in JSON).
    if (is_ascii_digit(ch) ||
        (spec.id == LangId::json && ch == '-' && i + 1 < line.size() && is_ascii_digit(line[i + 1]))) {
      const std::size_t num_start = i;
      if (ch == '-') {
        ++i;
      }
      const std::size_t end = scan_number(line, i, spec.id);
      push_token(out.tokens, TokenKind::number, line.substr(num_start, end - num_start));
      i = end;
      continue;
    }

    // Identifiers, keywords, types, and function calls.
    if (is_ident_start(ch)) {
      const std::size_t start = i;
      ++i;
      while (i < line.size() && is_ident_continue(line[i])) {
        ++i;
      }
      const std::string_view word = line.substr(start, i - start);
      const bool followed_by_paren = next_non_space_is(line, i, '(');
      const bool is_rust_macro = (spec.id == LangId::rust && i < line.size() && line[i] == '!');

      TokenKind kind = TokenKind::plain;
      if (spec.case_insensitive_keywords) {
        const std::string lowered = to_lower_ascii(word);
        if (std::ranges::binary_search(spec.keywords, std::string_view{lowered})) {
          kind = TokenKind::keyword;
        } else if (std::ranges::binary_search(spec.types, std::string_view{lowered})) {
          kind = TokenKind::type;
        } else if (followed_by_paren) {
          kind = TokenKind::function;
        }
      } else {
        if (std::ranges::binary_search(spec.keywords, word)) {
          kind = TokenKind::keyword;
        } else if (spec.id == LangId::shell && std::ranges::binary_search(spec.types, word)) {
          kind = TokenKind::function;
        } else if (std::ranges::binary_search(spec.types, word)) {
          kind = TokenKind::type;
        } else if (is_rust_macro) {
          kind = TokenKind::function;
          ++i;
        } else if (followed_by_paren) {
          kind = TokenKind::function;
        } else if (is_pascal_type_name(word) && spec.id != LangId::shell && spec.id != LangId::json) {
          kind = TokenKind::type;
        }
      }
      push_token(out.tokens, kind, line.substr(start, i - start));
      continue;
    }

    // Operators and punctuation.
    if (is_operator_char(ch)) {
      const std::size_t start = i;
      ++i;
      while (i < line.size() && is_operator_char(line[i]) &&
             (spec.line_comment.empty() || !line.substr(i).starts_with(spec.line_comment)) &&
             (spec.block_comment_open.empty() || !line.substr(i).starts_with(spec.block_comment_open))) {
        ++i;
      }
      push_token(out.tokens, TokenKind::operator_tok, line.substr(start, i - start));
      continue;
    }

    // Any remaining character (preserve losslessly).
    push_token(out.tokens, TokenKind::plain, line.substr(i, 1));
    ++i;
  }

  return out;
}

// ---------------------------------------------------------------------------
// Inline parser (GFM emphasis, code spans, links, bare URL auto-links)
// ---------------------------------------------------------------------------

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
  if (pos == 0) {
    return true;
  }
  const unsigned char prev = static_cast<unsigned char>(text[pos - 1]);
  if (prev >= 0x80U) {
    return true;
  }
  const char ch = text[pos - 1];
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
    const char last = text[end - 1];
    if (last == '.' || last == ',' || last == ';' || last == ':' || last == '!' || last == '?' || last == '*' ||
        last == '_') {
      --end;
      continue;
    }
    if (last == ')') {
      const std::string_view slice = text.substr(start, end - start);
      const auto opens = std::ranges::count(slice, '(');
      const auto closes = std::ranges::count(slice, ')');
      if (closes > opens) {
        --end;
        continue;
      }
    }
    if (last == ']') {
      const std::string_view slice = text.substr(start, end - start);
      const auto opens = std::ranges::count(slice, '[');
      const auto closes = std::ranges::count(slice, ']');
      if (closes > opens) {
        --end;
        continue;
      }
    }
    if (last == '}') {
      const std::string_view slice = text.substr(start, end - start);
      const auto opens = std::ranges::count(slice, '{');
      const auto closes = std::ranges::count(slice, '}');
      if (closes > opens) {
        --end;
        continue;
      }
    }
    break;
  }
  return end;
}

[[nodiscard]] std::size_t
find_matching_backticks(std::string_view text, std::size_t from, std::size_t run_len) noexcept {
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

/// Find closing single `$` following Pandoc/GitHub inline math rules (protects currency like "$5 and $10").
[[nodiscard]] std::size_t find_closing_inline_dollar(std::string_view text, std::size_t open_pos) noexcept {
  if (open_pos + 2 >= text.size() || text[open_pos] != '$' || text[open_pos + 1] == '$') {
    return std::string_view::npos;
  }
  const char after_open = text[open_pos + 1];
  if (after_open == ' ' || after_open == '\t' || after_open == '\n' || after_open == '\r') {
    return std::string_view::npos;
  }
  std::size_t j = open_pos + 1;
  while (j < text.size()) {
    if (text[j] == '\\' && j + 1 < text.size()) {
      j += 2;
      continue;
    }
    if (text[j] == '$') {
      // Unescaped `$` inside inline math is invalid: either this closes the span or the opener is literal currency.
      if (j + 1 < text.size() && text[j + 1] == '$') {
        return std::string_view::npos;
      }
      const char before_close = text[j - 1];
      const bool prev_ws = (before_close == ' ' || before_close == '\t' || before_close == '\n' || before_close == '\r');
      const bool next_digit = (j + 1 < text.size() && is_ascii_digit(text[j + 1]));
      if (j > open_pos + 1 && !prev_ws && !next_digit) {
        return j;
      }
      return std::string_view::npos;
    }
    ++j;
  }
  return std::string_view::npos;
}

/// Find closing unescaped `$$` starting from `from`.
[[nodiscard]] std::size_t find_closing_double_dollar(std::string_view text, std::size_t from) noexcept {
  std::size_t j = from;
  while (j + 1 < text.size()) {
    if (text[j] == '\\' && j + 1 < text.size()) {
      j += 2;
      continue;
    }
    if (text[j] == '$' && text[j + 1] == '$') {
      return j;
    }
    ++j;
  }
  return std::string_view::npos;
}

/// Find closing unescaped `\)` starting from `from` (respecting `\\` pairs).
[[nodiscard]] std::size_t find_closing_paren_math(std::string_view text, std::size_t from) noexcept {
  std::size_t j = from;
  while (j + 1 < text.size()) {
    if (text[j] == '\\') {
      if (text[j + 1] == ')') {
        return j;
      }
      j += 2;
      continue;
    }
    ++j;
  }
  return std::string_view::npos;
}

/// Find unescaped closing `\]` starting from `from` (respecting `\\` pairs).
[[nodiscard]] std::size_t find_closing_bracket_math(std::string_view text, std::size_t from) noexcept {
  std::size_t j = from;
  while (j + 1 < text.size()) {
    if (text[j] == '\\') {
      if (text[j + 1] == ']') {
        return j;
      }
      j += 2;
      continue;
    }
    ++j;
  }
  return std::string_view::npos;
}

/// Extract destination URL from inside `(...)`, handling `<url with spaces>` before stripping optional title.
[[nodiscard]] std::string_view parse_link_destination(std::string_view raw) noexcept {
  raw = trim_spaces(raw);
  if (raw.empty()) {
    return raw;
  }
  if (raw.front() == '<') {
    const std::size_t close = raw.find('>', 1U);
    if (close != std::string_view::npos) {
      return raw.substr(1U, close - 1U);
    }
  }
  if (const std::size_t sp = raw.find(' '); sp != std::string_view::npos) {
    raw = raw.substr(0U, sp);
  }
  return raw;
}

/// Scan from an opening `[` at `open_pos` to its matching `]`, skipping backslash escapes and backtick code spans.
[[nodiscard]] std::size_t scan_matching_bracket(std::string_view text, std::size_t open_pos) noexcept {
  std::size_t bracket_depth = 1;
  std::size_t j = open_pos + 1;
  while (j < text.size() && bracket_depth > 0) {
    if (text[j] == '\\' && j + 1 < text.size()) {
      j += 2;
      continue;
    }
    if (text[j] == '`') {
      std::size_t ticks = 0;
      while (j + ticks < text.size() && text[j + ticks] == '`') {
        ++ticks;
      }
      const std::size_t close = find_matching_backticks(text, j + ticks, ticks);
      j = (close != std::string_view::npos) ? (close + ticks) : (j + ticks);
      continue;
    }
    if (text[j] == '[') {
      ++bracket_depth;
    } else if (text[j] == ']') {
      --bracket_depth;
      if (bracket_depth == 0) {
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
    if (text[j] == '\\' && j + 1 < text.size()) {
      j += 2;
      continue;
    }
    if (text[j] == '`') {
      std::size_t ticks = 0;
      while (j + ticks < text.size() && text[j + ticks] == '`') {
        ++ticks;
      }
      const std::size_t close = find_matching_backticks(text, j + ticks, ticks);
      j = (close != std::string_view::npos) ? (close + ticks) : (j + ticks);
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
  const bool left_word = pos > 0 && is_ascii_alnum(text[pos - 1]);
  const bool right_word = (pos + len) < text.size() && is_ascii_alnum(text[pos + len]);
  return left_word && right_word;
}

[[nodiscard]] std::size_t find_closing_delim(std::string_view text, std::size_t from, std::string_view delim) noexcept {
  const char marker = delim[0];
  std::size_t i = from;
  while (i + delim.size() <= text.size()) {
    if (text[i] == '\\' && i + 1 < text.size()) {
      i += 2;
      continue;
    }
    if (text[i] == '`') {
      std::size_t ticks = 0;
      while (i + ticks < text.size() && text[i + ticks] == '`') {
        ++ticks;
      }
      const std::size_t close = find_matching_backticks(text, i + ticks, ticks);
      if (close != std::string_view::npos) {
        i = close + ticks;
        continue;
      }
      i += ticks;
      continue;
    }
    if (text[i] == '$') {
      if (i + 1 < text.size() && text[i + 1] == '$') {
        const std::size_t close = find_closing_double_dollar(text, i + 2);
        if (close != std::string_view::npos) {
          i = close + 2;
          continue;
        }
      } else {
        const std::size_t close = find_closing_inline_dollar(text, i);
        if (close != std::string_view::npos) {
          i = close + 1;
          continue;
        }
      }
    }
    if (text[i] == marker) {
      std::size_t run = 0;
      while (i + run < text.size() && text[i + run] == marker) {
        ++run;
      }
      const bool prev_is_space = (i > from && (is_ascii_space(text[i - 1]) || text[i - 1] == '\n'));
      const bool intraword = (marker == '_') && is_intraword_underscore(text, i, run);
      if (!prev_is_space && !intraword && i > from) {
        if (run == delim.size()) {
          return i;
        }
        // Handle "***" closing an inner delimiter + outer delimiter (e.g., "**a *b***" or "*a **b***").
        if (run == 3 && delim.size() < 3 && (marker == '*' || marker == '_')) {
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
                        bool close_unmatched = false) {
  if (depth > 8) {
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

  const auto match_bracket_at = [&](std::size_t open_pos) -> std::size_t {
    if (!bracket_matches.empty()) {
      return open_pos < bracket_matches.size() ? bracket_matches[open_pos] : std::string_view::npos;
    }
    const std::size_t close = scan_matching_bracket(text, open_pos);
    if (close != std::string_view::npos) {
      return close;
    }
    const std::string_view rest = text.substr(open_pos + 1);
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

    // Newline -> hard_break (trailing "\\" or 2+ spaces) or soft_break.
    if (ch == '\n') {
      bool hard = false;
      if (!out.empty() && out.back().kind == active_style && !out.back().text.empty()) {
        std::size_t trailing_spaces = 0;
        while (trailing_spaces < out.back().text.size() &&
               out.back().text[out.back().text.size() - 1 - trailing_spaces] == ' ') {
          ++trailing_spaces;
        }
        if (trailing_spaces >= 2) {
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
    if (ch == '\\' && i + 1 < text.size()) {
      if (text[i + 1] == '\n') {
        append_span(out, InlineKind::hard_break, "");
        i += 2;
        continue;
      }
      if (text[i + 1] == '(' && !no_close_paren_math) {
        const std::size_t close = find_closing_paren_math(text, i + 2);
        if (close != std::string_view::npos) {
          const std::string_view inner = trim_spaces(text.substr(i + 2, close - (i + 2)));
          if (!inner.empty()) {
            append_span(out, InlineKind::math_inline, inner);
          }
          i = close + 2;
          continue;
        }
        no_close_paren_math = true;
      }
      if (text[i + 1] == '[' && !no_close_bracket_math) {
        const std::size_t close = find_closing_bracket_math(text, i + 2);
        if (close != std::string_view::npos) {
          const std::string_view inner = trim_spaces(text.substr(i + 2, close - (i + 2)));
          if (!inner.empty()) {
            append_span(out, InlineKind::math_inline, inner);
          }
          i = close + 2;
          continue;
        }
        no_close_bracket_math = true;
      }
      if (is_escapable_punct(text[i + 1])) {
        append_span(out, active_style, text.substr(i + 1, 1));
        i += 2;
        continue;
      }
    }

    // Inline math: `$...$` (Pandoc rules) or mid-paragraph `$$...$$`. Unclosed `$` stays literal while streaming.
    if (ch == '$') {
      if (i + 1 < text.size() && text[i + 1] == '$') {
        std::size_t run = 0;
        while (i + run < text.size() && text[i + run] == '$') {
          ++run;
        }
        if (run == 2 && !no_close_dollar2) {
          const std::size_t close = find_closing_double_dollar(text, i + 2);
          if (close != std::string_view::npos) {
            const std::string_view inner = trim_spaces(text.substr(i + 2, close - (i + 2)));
            if (!inner.empty()) {
              append_span(out, InlineKind::math_inline, inner);
              i = close + 2;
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
          append_span(out, InlineKind::math_inline, text.substr(i + 1, close - (i + 1)));
          i = close + 1;
          continue;
        }
        // Only disable future `$` rescans if no further `$` exists at all; currency like "$5 and $10, $x$" still matches `$x$`.
        if (text.find('$', i + 1) == std::string_view::npos) {
          no_close_dollar1 = true;
        }
      }
      append_span(out, active_style, text.substr(i, 1));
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
      const std::size_t close = already_unclosed ? std::string_view::npos : find_matching_backticks(text, i + ticks, ticks);
      if (close != std::string_view::npos) {
        std::string_view inner = text.substr(i + ticks, close - (i + ticks));
        if (inner.size() >= 2 && inner.front() == ' ' && inner.back() == ' ' &&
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
    if (ch == '<' && (text.substr(i + 1).starts_with("https://") || text.substr(i + 1).starts_with("http://"))) {
      const std::size_t close = text.find('>', i + 1);
      if (close != std::string_view::npos) {
        const std::string_view url = text.substr(i + 1, close - (i + 1));
        const bool has_space =
            std::ranges::any_of(url, [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '<'; });
        const std::size_t scheme_len = url.starts_with("https://") ? 8U : 7U;
        if (!has_space && url.size() > scheme_len) {
          append_span(out, InlineKind::link, url, url);
          i = close + 1;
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
            const std::string_view clean_alt = trim_spaces(*alt);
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
            const std::vector<InlineSpan> inner_spans = parse_inlines(inner);
            const std::string display = std::string(trim_spaces(plain_text(inner_spans)));
            const std::string clean_href = decode_basic_html_entities(trim_spaces(*href));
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

        // Strip simple structural/wrapper tags and unmatched closing tags cleanly.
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
    if (ch == '[' && i + 2 < text.size() && text[i + 1] == '^') {
      std::size_t j = i + 2;
      while (j < text.size() && text[j] != ']' && text[j] != '[' && !is_ascii_space(text[j]) && text[j] != '\n') {
        ++j;
      }
      if (j > i + 2 && j < text.size() && text[j] == ']' && (j + 1 >= text.size() || text[j + 1] != '(')) {
        append_span(out, InlineKind::footnote_ref, text.substr(i + 2, j - (i + 2)));
        i = j + 1;
        continue;
      }
    }

    // Markdown image: ![alt](url) -> strip badge images, otherwise degrade cleanly to clickable link (no stray '!').
    if (ch == '!' && i + 1 < text.size() && text[i + 1] == '[' && !no_close_bracket) {
      const std::size_t j = match_bracket_at(i + 1);
      if (j != std::string_view::npos && j + 1 < text.size() && text[j + 1] == '(') {
        std::size_t paren_depth = 1;
        std::size_t k = j + 2;
        while (k < text.size() && paren_depth > 0) {
          if (text[k] == '\\' && k + 1 < text.size()) {
            k += 2;
            continue;
          }
          if (text[k] == '(') {
            ++paren_depth;
          } else if (text[k] == ')') {
            --paren_depth;
            if (paren_depth == 0) {
              break;
            }
          }
          ++k;
        }
        if (paren_depth == 0) {
          const std::string_view raw_alt = text.substr(i + 2, j - (i + 2));
          const std::string_view raw_url = parse_link_destination(text.substr(j + 2, k - (j + 2)));
          if (!is_badge_image_url(raw_url)) {
            const std::string display = std::string(trim_spaces(plain_text(parse_inlines(raw_alt))));
            if (!raw_url.empty()) {
              append_span(out, InlineKind::link, display.empty() ? raw_url : std::string_view{display}, raw_url);
            } else if (!display.empty()) {
              append_span(out, active_style, display);
            }
          }
          i = k + 1;
          continue;
        }
        if (close_unmatched) {
          const std::string_view raw_alt = text.substr(i + 2, j - (i + 2));
          const std::string display = std::string(trim_spaces(plain_text(parse_inlines(raw_alt))));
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
      if (j != std::string_view::npos && j + 1 < text.size() && text[j + 1] == '(') {
        std::size_t paren_depth = 1;
        std::size_t k = j + 2;
        while (k < text.size() && paren_depth > 0) {
          if (text[k] == '\\' && k + 1 < text.size()) {
            k += 2;
            continue;
          }
          if (text[k] == '(') {
            ++paren_depth;
          } else if (text[k] == ')') {
            --paren_depth;
            if (paren_depth == 0) {
              break;
            }
          }
          ++k;
        }
        if (paren_depth == 0) {
          const std::string_view raw_label = text.substr(i + 1, j - (i + 1));
          const std::string_view raw_url = parse_link_destination(text.substr(j + 2, k - (j + 2)));
          const std::vector<InlineSpan> label_spans = parse_inlines(raw_label);
          const std::string display = plain_text(label_spans);
          const bool stripped_badge_image = display.empty() && trim_spaces(raw_label).starts_with("![");
          if (!stripped_badge_image) {
            append_span(out, InlineKind::link, display.empty() ? raw_url : std::string_view{display}, raw_url);
          }
          i = k + 1;
          continue;
        }
        if (close_unmatched) {
          const std::string_view raw_label = text.substr(i + 1, j - (i + 1));
          const std::string display = plain_text(parse_inlines(raw_label));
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
      if (i + 2 < text.size() && !is_ascii_space(text[i + 2])) {
        const std::size_t close = find_closing_delim(text, i + 2, "~~");
        if (close != std::string_view::npos) {
          parse_inlines_impl(text.substr(i + 2, close - (i + 2)), InlineKind::strikethrough, depth + 1, out);
          i = close + 2;
          continue;
        }
        if (close_unmatched) {
          parse_inlines_impl(text.substr(i + 2), InlineKind::strikethrough, depth + 1, out, true);
          i = text.size();
          continue;
        }
        no_close_tilde2 = true;
      } else if (close_unmatched && i + 2 == text.size()) {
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

      const auto try_delim = [text, &i, active_style, depth, &out, is_under, close_unmatched](std::string_view delim,
                                                                                              InlineKind style,
                                                                                              bool& failed_flag) -> bool {
        if (failed_flag || !text.substr(i).starts_with(delim)) {
          return false;
        }
        const std::size_t body_start = i + delim.size();
        if (body_start >= text.size() || is_ascii_space(text[body_start]) || text[body_start] == '\n') {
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

      const auto try_triple = [text, &i, active_style, depth, &out, is_under, close_unmatched](
                                  std::string_view d3,
                                  std::string_view d2,
                                  std::string_view d1,
                                  bool& fail3,
                                  bool& fail2,
                                  bool& fail1) -> bool {
        if (i + 3 >= text.size() || is_ascii_space(text[i + 3]) || text[i + 3] == '\n') {
          return false;
        }
        if (is_under && is_intraword_underscore(text, i, 3)) {
          return false;
        }
        if (!fail3) {
          const std::size_t c3 = find_closing_delim(text, i + 3, d3);
          if (c3 != std::string_view::npos) {
            const InlineKind merged = combine_emphasis(active_style, InlineKind::bold_italic);
            parse_inlines_impl(text.substr(i + 3, c3 - (i + 3)), merged, depth + 1, out);
            i = c3 + 3;
            return true;
          }
          if (!close_unmatched) {
            fail3 = true;
          }
        }
        const std::size_t c2 = fail2 ? std::string_view::npos : find_closing_delim(text, i + 3, d2);
        const std::size_t c1 = fail1 ? std::string_view::npos : find_closing_delim(text, i + 3, d1);
        if (c2 != std::string_view::npos && c1 != std::string_view::npos) {
          if (c2 < c1) {
            const InlineKind merged = combine_emphasis(active_style, InlineKind::italic);
            parse_inlines_impl(text.substr(i + 1, c1 - (i + 1)), merged, depth + 1, out);
            i = c1 + 1;
            return true;
          }
          const InlineKind merged = combine_emphasis(active_style, InlineKind::bold);
          parse_inlines_impl(text.substr(i + 2, c2 - (i + 2)), merged, depth + 1, out);
          i = c2 + 2;
          return true;
        }
        if (c2 != std::string_view::npos) {
          append_span(out, active_style, text.substr(i, 1));
          const InlineKind merged = combine_emphasis(active_style, InlineKind::bold);
          parse_inlines_impl(text.substr(i + 3, c2 - (i + 3)), merged, depth + 1, out);
          i = c2 + 2;
          return true;
        }
        if (c1 != std::string_view::npos) {
          append_span(out, active_style, text.substr(i, 2));
          const InlineKind merged = combine_emphasis(active_style, InlineKind::italic);
          parse_inlines_impl(text.substr(i + 3, c1 - (i + 3)), merged, depth + 1, out);
          i = c1 + 1;
          return true;
        }
        if (close_unmatched) {
          const InlineKind merged = combine_emphasis(active_style, InlineKind::bold_italic);
          parse_inlines_impl(text.substr(i + 3), merged, depth + 1, out, true);
          i = text.size();
          return true;
        }
        fail2 = true;
        fail1 = true;
        return false;
      };

      bool matched = false;
      if (!is_under) {
        if (run_len == 3) {
          matched = try_triple("***", "**", "*", no_close_star3, no_close_star2, no_close_star1);
        } else if (run_len == 2) {
          matched = try_delim("**", InlineKind::bold, no_close_star2);
        } else if (run_len == 1) {
          matched = try_delim("*", InlineKind::italic, no_close_star1);
        }
      } else {
        if (run_len == 3) {
          matched = try_triple("___", "__", "_", no_close_under3, no_close_under2, no_close_under1);
        } else if (run_len == 2) {
          matched = try_delim("__", InlineKind::bold, no_close_under2);
        } else if (run_len == 1) {
          matched = try_delim("_", InlineKind::italic, no_close_under1);
        }
      }
      if (matched) {
        continue;
      }
      // In streaming mode, suppress lone trailing `*`/`**`/`***` markers waiting for the next token.
      if (close_unmatched && !is_under && run_len <= 3 && i + run_len == text.size()) {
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

// ---------------------------------------------------------------------------
// Block parser helpers
// ---------------------------------------------------------------------------

struct FenceOpen {
  char marker{0};
  std::size_t length{0};
  std::size_t indent{0};
  std::string language;
  std::string meta;
  std::string title;
};

[[nodiscard]] std::string extract_code_block_title(std::string_view meta) {
  const std::string_view trimmed = trim_spaces(meta);
  if (trimmed.empty()) {
    return {};
  }

  // Match explicit `title="..."`, `file="..."`, `path="..."`, or `filename="..."` (quoted or unquoted).
  constexpr std::array<std::string_view, 4> kKeys = {"title=", "file=", "path=", "filename="};
  for (std::size_t pos = 0U; pos < trimmed.size();) {
    while (pos < trimmed.size() && is_ascii_space(trimmed[pos])) {
      ++pos;
    }
    if (pos >= trimmed.size()) {
      break;
    }
    const std::size_t tok_start = pos;
    bool matched_key = false;
    for (const std::string_view key : kKeys) {
      if (trimmed.size() - pos > key.size() && to_lower_ascii(trimmed.substr(pos, key.size())) == key) {
        pos += key.size();
        if (pos < trimmed.size() && (trimmed[pos] == '"' || trimmed[pos] == '\'')) {
          const char q = trimmed[pos++];
          const std::size_t vstart = pos;
          while (pos < trimmed.size() && trimmed[pos] != q) {
            ++pos;
          }
          const std::string_view val = trim_spaces(trimmed.substr(vstart, pos - vstart));
          if (!val.empty()) {
            return std::string{val};
          }
          if (pos < trimmed.size() && trimmed[pos] == q) {
            ++pos;
          }
        } else {
          const std::size_t vstart = pos;
          while (pos < trimmed.size() && !is_ascii_space(trimmed[pos])) {
            ++pos;
          }
          const std::string_view val = trim_spaces(trimmed.substr(vstart, pos - vstart));
          if (!val.empty()) {
            return std::string{val};
          }
        }
        matched_key = true;
        break;
      }
    }
    if (matched_key) {
      continue;
    }
    while (pos < trimmed.size() && !is_ascii_space(trimmed[pos])) {
      ++pos;
    }
    const std::string_view tok = trimmed.substr(tok_start, pos - tok_start);
    if (!tok.contains('=') && (tok.contains('/') || tok.contains('.'))) {
      return std::string{tok};
    }
  }
  return {};
}

[[nodiscard]] std::optional<FenceOpen> match_fence_open(std::string_view line) {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3) {
    return std::nullopt;
  }
  const std::string_view trimmed = strip_indent(line, indent);
  if (trimmed.size() < 3 || (trimmed[0] != '`' && trimmed[0] != '~')) {
    return std::nullopt;
  }
  const char marker = trimmed[0];
  std::size_t len = 0;
  while (len < trimmed.size() && trimmed[len] == marker) {
    ++len;
  }
  if (len < 3) {
    return std::nullopt;
  }
  const std::string_view info = trim_spaces(trimmed.substr(len));
  // Backtick fence info strings cannot contain backticks (prevents matching inline ```code```).
  if (marker == '`' && info.contains('`')) {
    return std::nullopt;
  }
  std::size_t lang_end = 0;
  while (lang_end < info.size() && !is_ascii_space(info[lang_end])) {
    ++lang_end;
  }
  const std::string_view meta = trim_spaces(info.substr(lang_end));
  return FenceOpen{
      .marker = marker,
      .length = len,
      .indent = indent,
      .language = std::string(info.substr(0, lang_end)),
      .meta = std::string(meta),
      .title = extract_code_block_title(meta),
  };
}

[[nodiscard]] bool match_fence_close(std::string_view line, char marker, std::size_t min_len) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3) {
    return false;
  }
  const std::string_view trimmed = strip_indent(line, indent);
  std::size_t len = 0;
  while (len < trimmed.size() && trimmed[len] == marker) {
    ++len;
  }
  if (len < min_len) {
    return false;
  }
  return is_blank_line(trimmed.substr(len));
}

[[nodiscard]] bool is_thematic_break(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3) {
    return false;
  }
  const std::string_view trimmed = trim_spaces(strip_indent(line, indent));
  if (trimmed.size() < 3) {
    return false;
  }
  const char marker = trimmed[0];
  if (marker != '-' && marker != '*' && marker != '_') {
    return false;
  }
  std::size_t count = 0;
  for (const char ch : trimmed) {
    if (ch == marker) {
      ++count;
    } else if (!is_ascii_space(ch)) {
      return false;
    }
  }
  return count >= 3;
}

struct HeadingMatch {
  int level{1};
  std::string_view content;
};

[[nodiscard]] std::optional<HeadingMatch> match_atx_heading(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3) {
    return std::nullopt;
  }
  const std::string_view trimmed = strip_indent(line, indent);
  if (trimmed.empty() || trimmed[0] != '#') {
    return std::nullopt;
  }
  std::size_t level = 0;
  while (level < trimmed.size() && trimmed[level] == '#') {
    ++level;
  }
  if (level == 0 || level > 6) {
    return std::nullopt;
  }
  if (level < trimmed.size() && !is_ascii_space(trimmed[level])) {
    return std::nullopt;
  }
  std::string_view content = trim_spaces(trimmed.substr(level));
  // Strip optional closing '#' sequence preceded by space.
  std::size_t end = content.size();
  while (end > 0 && content[end - 1] == '#') {
    --end;
  }
  if (end < content.size() && (end == 0 || is_ascii_space(content[end - 1]))) {
    content = trim_spaces(content.substr(0, end));
  }
  return HeadingMatch{.level = static_cast<int>(level), .content = content};
}

[[nodiscard]] bool is_blockquote_line(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3) {
    return false;
  }
  const std::string_view trimmed = strip_indent(line, indent);
  return !trimmed.empty() && trimmed[0] == '>';
}

[[nodiscard]] std::string_view strip_blockquote_prefix(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  std::string_view trimmed = strip_indent(line, indent);
  if (!trimmed.empty() && trimmed[0] == '>') {
    trimmed.remove_prefix(1);
    if (!trimmed.empty() && trimmed[0] == ' ') {
      trimmed.remove_prefix(1);
    }
  }
  return trimmed;
}

struct ListMarker {
  bool ordered{false};
  int number{1};
  std::size_t indent{0};
  std::size_t content_indent{0};
  std::string_view rest;
};

[[nodiscard]] std::optional<ListMarker> match_list_marker(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  const std::string_view trimmed = strip_indent(line, indent);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  // Unordered marker: -, *, + followed by space/tab (thematic break must be checked first).
  if ((trimmed[0] == '-' || trimmed[0] == '*' || trimmed[0] == '+') && trimmed.size() >= 2 &&
      is_ascii_space(trimmed[1])) {
    std::size_t after = 1;
    std::size_t extra_spaces = 0;
    while (after < trimmed.size() && is_ascii_space(trimmed[after])) {
      extra_spaces += (trimmed[after] == '\t') ? 4U : 1U;
      ++after;
    }
    return ListMarker{
        .ordered = false,
        .number = 1,
        .indent = indent,
        .content_indent = indent + 1 + std::min<std::size_t>(extra_spaces, 4U),
        .rest = trimmed.substr(after),
    };
  }

  // Ordered marker: 1..9 digits + '.' or ')' + space/tab.
  std::size_t digits = 0;
  while (digits < trimmed.size() && digits < 9 && is_ascii_digit(trimmed[digits])) {
    ++digits;
  }
  if (digits > 0 && digits + 1 < trimmed.size() && (trimmed[digits] == '.' || trimmed[digits] == ')') &&
      is_ascii_space(trimmed[digits + 1])) {
    int num = 1;
    const auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + digits, num);
    if (ec != std::errc{} || ptr != trimmed.data() + digits) {
      num = 1;
    }
    std::size_t after = digits + 1;
    std::size_t extra_spaces = 0;
    while (after < trimmed.size() && is_ascii_space(trimmed[after])) {
      extra_spaces += (trimmed[after] == '\t') ? 4U : 1U;
      ++after;
    }
    return ListMarker{
        .ordered = true,
        .number = num,
        .indent = indent,
        .content_indent = indent + digits + 1 + std::min<std::size_t>(extra_spaces, 4U),
        .rest = trimmed.substr(after),
    };
  }
  return std::nullopt;
}

[[nodiscard]] std::vector<std::string> split_table_cells(std::string_view line) {
  std::string_view s = trim_spaces(line);
  if (!s.empty() && s.front() == '|') {
    s.remove_prefix(1);
  }
  if (!s.empty() && s.back() == '|') {
    // Only strip trailing pipe if it is not escaped.
    std::size_t backslashes = 0;
    std::size_t k = s.size() - 1;
    while (k > 0 && s[k - 1] == '\\') {
      ++backslashes;
      --k;
    }
    if ((backslashes % 2U) == 0U) {
      s.remove_suffix(1);
    }
  }

  std::vector<std::string> cells;
  std::string current;
  std::size_t i = 0;
  while (i < s.size()) {
    if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == '|') {
      current.push_back('|');
      i += 2;
      continue;
    }
    if (s[i] == '`') {
      std::size_t ticks = 0;
      while (i + ticks < s.size() && s[i + ticks] == '`') {
        ++ticks;
      }
      const std::size_t close = find_matching_backticks(s, i + ticks, ticks);
      if (close != std::string_view::npos) {
        current.append(s.substr(i, close + ticks - i));
        i = close + ticks;
        continue;
      }
      current.append(s.substr(i, ticks));
      i += ticks;
      continue;
    }
    if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == '(') {
      const std::size_t close = find_closing_paren_math(s, i + 2);
      if (close != std::string_view::npos) {
        current.append(s.substr(i, close + 2 - i));
        i = close + 2;
        continue;
      }
    }
    if (s[i] == '$') {
      if (i + 1 < s.size() && s[i + 1] == '$') {
        const std::size_t close = find_closing_double_dollar(s, i + 2);
        if (close != std::string_view::npos) {
          current.append(s.substr(i, close + 2 - i));
          i = close + 2;
          continue;
        }
      } else {
        const std::size_t close = find_closing_inline_dollar(s, i);
        if (close != std::string_view::npos) {
          current.append(s.substr(i, close + 1 - i));
          i = close + 1;
          continue;
        }
      }
    }
    if (s[i] == '|') {
      cells.emplace_back(trim_spaces(current));
      current.clear();
      ++i;
      continue;
    }
    current.push_back(s[i]);
    ++i;
  }
  cells.emplace_back(trim_spaces(current));
  return cells;
}

[[nodiscard]] std::optional<std::vector<ColumnAlign>> parse_table_delimiter(std::string_view line) {
  if (!line.contains('|')) {
    return std::nullopt;
  }
  const std::vector<std::string> cells = split_table_cells(line);
  if (cells.empty()) {
    return std::nullopt;
  }
  std::vector<ColumnAlign> aligns;
  aligns.reserve(cells.size());
  for (const std::string& raw : cells) {
    const std::string_view cell = trim_spaces(raw);
    if (cell.empty()) {
      return std::nullopt;
    }
    std::size_t start = 0;
    std::size_t end = cell.size();
    const bool left_colon = (cell.front() == ':');
    if (left_colon) {
      ++start;
    }
    const bool right_colon = (end > start && cell.back() == ':');
    if (right_colon) {
      --end;
    }
    if (end <= start) {
      return std::nullopt;
    }
    for (std::size_t i = start; i < end; ++i) {
      if (cell[i] != '-') {
        return std::nullopt;
      }
    }
    if (left_colon && right_colon) {
      aligns.push_back(ColumnAlign::center);
    } else if (right_colon) {
      aligns.push_back(ColumnAlign::right);
    } else {
      aligns.push_back(ColumnAlign::left);
    }
  }
  return aligns;
}

[[nodiscard]] bool is_html_hr_line(std::string_view line) {
  const std::string_view trimmed = trim_spaces(line);
  if (trimmed.empty() || trimmed[0] != '<') {
    return false;
  }
  const auto tag = match_html_tag(trimmed, 0);
  return tag.has_value() && !tag->closing && tag->name == "hr" && tag->end == trimmed.size();
}

[[nodiscard]] bool is_pure_html_wrapper_line(std::string_view line) {
  const std::string_view trimmed = trim_spaces(line);
  if (trimmed.empty() || trimmed[0] != '<') {
    return false;
  }
  std::size_t pos = 0;
  bool saw_item = false;
  while (pos < trimmed.size()) {
    while (pos < trimmed.size() && is_ascii_space(trimmed[pos])) {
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

[[nodiscard]] bool try_skip_html_comment_block(const std::vector<std::string_view>& lines, std::size_t& idx) noexcept {
  const std::string_view trimmed = trim_spaces(lines[idx]);
  if (!trimmed.starts_with("<!--")) {
    return false;
  }
  if (const auto end = match_html_comment(trimmed, 0); end.has_value() && is_blank_line(trimmed.substr(*end))) {
    ++idx;
    return true;
  }
  std::size_t scan = idx + 1;
  while (scan < lines.size()) {
    if (lines[scan].contains("-->")) {
      idx = scan + 1;
      return true;
    }
    ++scan;
  }
  return false;
}

[[nodiscard]] bool try_skip_html_banner_block(const std::vector<std::string_view>& lines, std::size_t& idx) {
  const std::string_view first = trim_spaces(lines[idx]);
  if (first.empty() || first[0] != '<') {
    return false;
  }
  const auto open = match_html_tag(first, 0);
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
      scan = lt + 1;
    }
    if (found_close) {
      break;
    }
  }
  if (!found_close) {
    return false;
  }

  // Verify the entire container contains only tags/whitespace and at least one <img> (pure hero/badge banner).
  std::size_t pos = 0;
  bool saw_img = false;
  while (pos < joined.size()) {
    const char c = joined[pos];
    if (is_ascii_space(c) || c == '\n' || c == '\r') {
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
  idx = end_line + 1;
  return true;
}

[[nodiscard]] std::vector<InlineSpan> parse_inlines_opts(std::string_view text, bool close_unmatched) {
  std::vector<InlineSpan> out;
  parse_inlines_impl(text, InlineKind::text, 0, out, close_unmatched);
  return out;
}

[[nodiscard]] std::optional<int> match_setext_underline(std::string_view line) noexcept {
  const std::size_t lead = count_leading_spaces(line);
  if (lead > 3 || lead >= line.size()) {
    return std::nullopt;
  }
  const char marker = line[lead];
  if (marker != '=' && marker != '-') {
    return std::nullopt;
  }
  std::size_t pos = lead;
  while (pos < line.size() && line[pos] == marker) {
    ++pos;
  }
  const std::size_t count = pos - lead;
  if (count < 3) {
    return std::nullopt;
  }
  while (pos < line.size()) {
    if (!is_ascii_space(line[pos])) {
      return std::nullopt;
    }
    ++pos;
  }
  return marker == '=' ? 1 : 2;
}

[[nodiscard]] std::optional<AlertKind> match_alert_marker(std::string_view line) noexcept {
  const std::string_view trimmed = trim_spaces(line);
  if (trimmed.size() < 6 || !trimmed.starts_with("[!") || trimmed.back() != ']') {
    return std::nullopt;
  }
  const std::string_view tag = trimmed.substr(2, trimmed.size() - 3);
  auto ieq = [](std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
      return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
      const char ca = (a[i] >= 'a' && a[i] <= 'z') ? static_cast<char>(a[i] - 'a' + 'A') : a[i];
      if (ca != b[i]) {
        return false;
      }
    }
    return true;
  };
  if (ieq(tag, "NOTE")) {
    return AlertKind::note;
  }
  if (ieq(tag, "TIP")) {
    return AlertKind::tip;
  }
  if (ieq(tag, "IMPORTANT")) {
    return AlertKind::important;
  }
  if (ieq(tag, "WARNING")) {
    return AlertKind::warning;
  }
  if (ieq(tag, "CAUTION")) {
    return AlertKind::caution;
  }
  return std::nullopt;
}

struct FootnoteDefMatch {
  std::string label;
  std::string_view rest;
};

[[nodiscard]] std::optional<FootnoteDefMatch> match_footnote_def(std::string_view line) {
  const std::size_t lead = count_leading_spaces(line);
  if (lead > 3 || lead + 4 >= line.size() || line[lead] != '[' || line[lead + 1] != '^') {
    return std::nullopt;
  }
  std::size_t pos = lead + 2;
  while (pos < line.size() && line[pos] != ']' && line[pos] != '[' && !is_ascii_space(line[pos])) {
    ++pos;
  }
  if (pos == lead + 2 || pos + 1 >= line.size() || line[pos] != ']' || line[pos + 1] != ':') {
    return std::nullopt;
  }
  std::size_t rest_pos = pos + 2;
  if (rest_pos < line.size() && (line[rest_pos] == ' ' || line[rest_pos] == '\t')) {
    ++rest_pos;
  }
  return FootnoteDefMatch{
      .label = std::string{line.substr(lead + 2, pos - (lead + 2))},
      .rest = line.substr(rest_pos),
  };
}

[[nodiscard]] bool is_all_blank_from(const std::vector<std::string_view>& lines, std::size_t idx) noexcept {
  while (idx < lines.size()) {
    if (!is_blank_line(lines[idx])) {
      return false;
    }
    ++idx;
  }
  return true;
}

[[nodiscard]] bool is_whitespace_only_spans(std::span<const InlineSpan> spans) noexcept {
  return std::ranges::all_of(spans, [](const InlineSpan& s) {
    return s.kind == InlineKind::soft_break || s.kind == InlineKind::hard_break ||
           (s.kind == InlineKind::text && is_blank_line(s.text));
  });
}

struct MathBlockOpen {
  bool is_bracket{false};       ///< true for `\[...\]`, false for `$$...$$`.
  bool single_line{false};      ///< true if closed cleanly on the same line.
  std::string_view first_body;  ///< Interior TeX on the opening line (already trimmed for single-line).
};

[[nodiscard]] std::optional<MathBlockOpen> match_math_block_open(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3) {
    return std::nullopt;
  }
  const std::string_view trimmed = strip_indent(line, indent);
  if (trimmed.starts_with("$$") && (trimmed.size() == 2 || trimmed[2] != '$')) {
    const std::string_view after = trimmed.substr(2);
    const std::size_t close = find_closing_double_dollar(after, 0);
    if (close != std::string_view::npos) {
      // Single-line display math only if nothing non-blank follows the closing `$$`.
      if (!is_blank_line(after.substr(close + 2))) {
        return std::nullopt;
      }
      return MathBlockOpen{
          .is_bracket = false,
          .single_line = true,
          .first_body = trim_spaces(after.substr(0, close)),
      };
    }
    return MathBlockOpen{
        .is_bracket = false,
        .single_line = false,
        .first_body = trim_spaces(after),
    };
  }
  if (trimmed.starts_with("\\[")) {
    const std::string_view after = trimmed.substr(2);
    const std::size_t close = find_closing_bracket_math(after, 0);
    if (close != std::string_view::npos) {
      if (!is_blank_line(after.substr(close + 2))) {
        return std::nullopt;
      }
      return MathBlockOpen{
          .is_bracket = true,
          .single_line = true,
          .first_body = trim_spaces(after.substr(0, close)),
      };
    }
    return MathBlockOpen{
        .is_bracket = true,
        .single_line = false,
        .first_body = trim_spaces(after),
    };
  }
  return std::nullopt;
}

struct DetailsOpenMatch {
  bool default_open{false};
  std::string_view remainder{};
};

[[nodiscard]] bool html_attrs_has_open(std::string_view attrs) {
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
    if (to_lower_ascii(key) == "open") {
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

[[nodiscard]] std::optional<DetailsOpenMatch> match_details_open(std::string_view line) {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3U) {
    return std::nullopt;
  }
  const std::string_view trimmed = trim_spaces(strip_indent(line, indent));
  const auto tag = match_html_tag(trimmed, 0U);
  if (!tag.has_value() || tag->closing || tag->self_closing || tag->name != "details") {
    return std::nullopt;
  }
  return DetailsOpenMatch{
      .default_open = html_attrs_has_open(tag->attrs),
      .remainder = trim_spaces(trimmed.substr(tag->end)),
  };
}

[[nodiscard]] bool is_details_close_line(std::string_view line) {
  const std::string_view trimmed = trim_spaces(line);
  const auto tag = match_html_tag(trimmed, 0U);
  return tag.has_value() && tag->closing && tag->name == "details" && trim_spaces(trimmed.substr(tag->end)).empty();
}

[[nodiscard]] bool starts_non_paragraph_block(const std::vector<std::string_view>& lines, std::size_t idx) {
  const std::string_view line = lines[idx];
  if (is_blank_line(line) || is_thematic_break(line) || is_html_hr_line(line) || is_pure_html_wrapper_line(line) ||
      match_details_open(line).has_value() || is_details_close_line(line) ||
      match_atx_heading(line).has_value() || match_fence_open(line).has_value() ||
      match_math_block_open(line).has_value() || is_blockquote_line(line) || match_footnote_def(line).has_value()) {
    return true;
  }
  if (std::size_t probe = idx; try_skip_html_banner_block(lines, probe)) {
    return true;
  }
  if (const auto lm = match_list_marker(line); lm.has_value() && lm->indent <= 3) {
    return true;
  }
  if (idx + 1 < lines.size() && line.contains('|')) {
    if (const auto aligns = parse_table_delimiter(lines[idx + 1]); aligns.has_value()) {
      const auto header_cells = split_table_cells(line);
      if (header_cells.size() == aligns->size()) {
        return true;
      }
    }
  }
  return false;
}

[[nodiscard]] std::vector<BlockNode>
parse_blocks(const std::vector<std::string_view>& lines,
             std::span<const std::pair<std::uint32_t, std::uint32_t>> ranges,
             int depth,
             bool streaming_tail);

[[nodiscard]] ListItem
parse_list_item(const std::vector<std::string_view>& item_lines, int depth, bool streaming_tail) {
  ListItem item;
  if (item_lines.empty()) {
    return item;
  }

  std::string_view first = item_lines[0];
  // Task list checkbox: "[ ]", "[x]", "[X]" followed by space or EOL.
  if (first.size() >= 3 && first[0] == '[' && (first[1] == ' ' || first[1] == 'x' || first[1] == 'X') &&
      first[2] == ']' && (first.size() == 3 || is_ascii_space(first[3]))) {
    item.checked = (first[1] == 'x' || first[1] == 'X');
    first.remove_prefix(3);
    if (!first.empty() && is_ascii_space(first.front())) {
      first.remove_prefix(1);
    }
  }

  if (item_lines.size() == 1) {
    item.spans = parse_inlines_opts(first, streaming_tail);
    return item;
  }

  // Split leading inline paragraph lines of this item from nested sub-blocks.
  std::string lead_text(first);
  std::size_t child_start = 1;
  while (child_start < item_lines.size()) {
    const std::string_view ln = item_lines[child_start];
    if (is_blank_line(ln) || is_thematic_break(ln) || match_atx_heading(ln).has_value() ||
        match_fence_open(ln).has_value() || match_math_block_open(ln).has_value() || is_blockquote_line(ln) ||
        match_list_marker(ln).has_value()) {
      break;
    }
    if (child_start + 1 < item_lines.size() && ln.contains('|')) {
      if (const auto aligns = parse_table_delimiter(item_lines[child_start + 1]);
          aligns.has_value() && split_table_cells(ln).size() == aligns->size()) {
        break;
      }
    }
    lead_text.push_back('\n');
    lead_text.append(ln);
    ++child_start;
  }

  const bool has_children = child_start < item_lines.size() && !is_all_blank_from(item_lines, child_start);
  item.spans = parse_inlines_opts(lead_text, streaming_tail && !has_children);

  if (child_start < item_lines.size()) {
    std::vector<std::string_view> sub_lines(item_lines.begin() + static_cast<std::ptrdiff_t>(child_start),
                                            item_lines.end());
    item.children = parse_blocks(sub_lines, {}, depth + 1, streaming_tail);
  }
  return item;
}

[[nodiscard]] std::vector<BlockNode>
parse_blocks(const std::vector<std::string_view>& lines,
             std::span<const std::pair<std::uint32_t, std::uint32_t>> ranges,
             int depth,
             bool streaming_tail) {
  std::vector<BlockNode> blocks;
  std::size_t i = 0;

  auto emit_block = [&](BlockVariant val, std::size_t start_line, std::size_t end_line_excl) {
    BlockNode node{.value = std::move(val)};
    if (depth == 0 && start_line < ranges.size() && end_line_excl > start_line && end_line_excl <= ranges.size()) {
      node.source_begin = ranges[start_line].first;
      node.source_end = ranges[end_line_excl - 1U].second;
    }
    blocks.push_back(std::move(node));
  };

  while (i < lines.size()) {
    if (is_blank_line(lines[i])) {
      ++i;
      continue;
    }

    const std::size_t block_start = i;

    // HTML comments, pure hero/badge <img> blocks, <hr>, and structural wrapper lines.
    if (try_skip_html_comment_block(lines, i) || try_skip_html_banner_block(lines, i)) {
      continue;
    }
    if (is_html_hr_line(lines[i])) {
      ++i;
      emit_block(ThematicBreak{}, block_start, i);
      continue;
    }
    // Collapsible <details [open]><summary>...</summary> ... </details> disclosure block.
    if (depth < MAX_BLOCK_DEPTH) {
      if (const auto dopen = match_details_open(lines[i]); dopen.has_value()) {
        std::vector<std::string_view> inner_lines;
        bool closed = false;
        int nested = 1;

        auto consume_line_tail = [&](std::string_view sv) -> bool {
          if (sv.empty()) {
            return false;
          }
          std::size_t cur = 0U;
          while (cur < sv.size()) {
            const std::size_t lt = sv.find('<', cur);
            if (lt == std::string_view::npos) {
              break;
            }
            if (const auto tag = match_html_tag(sv, lt); tag.has_value() && tag->name == "details") {
              if (tag->closing) {
                --nested;
                if (nested == 0) {
                  const std::string_view before = trim_spaces(sv.substr(0U, lt));
                  if (!before.empty()) {
                    inner_lines.push_back(before);
                  }
                  closed = true;
                  return true;
                }
              } else if (!tag->self_closing) {
                ++nested;
              }
              cur = tag->end;
              continue;
            }
            cur = lt + 1U;
          }
          inner_lines.push_back(sv);
          return false;
        };

        ++i;
        if (!dopen->remainder.empty()) {
          consume_line_tail(dopen->remainder);
        }
        while (!closed && i < lines.size()) {
          consume_line_tail(lines[i]);
          ++i;
        }

        // Extract optional leading <summary>...</summary> from inner_lines.
        std::vector<InlineSpan> summary_spans;
        std::vector<std::string_view> body_lines;
        bool found_summary = false;
        bool in_summary = false;
        std::string summary_raw;

        for (std::size_t li = 0U; li < inner_lines.size(); ++li) {
          const std::string_view ln = inner_lines[li];
          if (!found_summary && !in_summary) {
            if (is_blank_line(ln)) {
              continue;
            }
            const std::string_view tr = trim_spaces(ln);
            if (const auto stag = match_html_tag(tr, 0U);
                stag.has_value() && !stag->closing && !stag->self_closing && stag->name == "summary") {
              const std::string_view after = tr.substr(stag->end);
              if (const auto cspan = find_matching_html_close(after, 0U, "summary"); cspan.has_value()) {
                summary_raw = std::string(trim_spaces(after.substr(0U, cspan->start)));
                found_summary = true;
                const std::string_view tail = trim_spaces(after.substr(cspan->end));
                if (!tail.empty()) {
                  body_lines.push_back(tail);
                }
              } else {
                summary_raw = std::string(trim_spaces(after));
                in_summary = true;
              }
              continue;
            }
            found_summary = true;
            body_lines.push_back(ln);
          } else if (in_summary) {
            if (const auto cspan = find_matching_html_close(ln, 0U, "summary"); cspan.has_value()) {
              const std::string_view pre = trim_spaces(ln.substr(0U, cspan->start));
              if (!pre.empty()) {
                if (!summary_raw.empty()) {
                  summary_raw.push_back(' ');
                }
                summary_raw.append(pre);
              }
              in_summary = false;
              found_summary = true;
              const std::string_view tail = trim_spaces(ln.substr(cspan->end));
              if (!tail.empty()) {
                body_lines.push_back(tail);
              }
            } else {
              const std::string_view piece = trim_spaces(ln);
              if (!piece.empty()) {
                if (!summary_raw.empty()) {
                  summary_raw.push_back(' ');
                }
                summary_raw.append(piece);
              }
            }
          } else {
            body_lines.push_back(ln);
          }
        }

        const bool is_final = streaming_tail && is_all_blank_from(lines, i);
        if (!summary_raw.empty()) {
          summary_spans = parse_inlines_opts(summary_raw, is_final && body_lines.empty());
        }
        std::vector<BlockNode> body_blocks = parse_blocks(body_lines, {}, depth + 1, is_final);

        if (closed && body_blocks.empty()) {
          // Closed <details> whose body contained only stripped HTML banners collapses cleanly to its summary.
          if (!is_whitespace_only_spans(summary_spans)) {
            emit_block(Paragraph{.spans = std::move(summary_spans)}, block_start, i);
          }
        } else {
          if (is_whitespace_only_spans(summary_spans)) {
            summary_spans = {InlineSpan{.kind = InlineKind::text, .text = "Details", .url = {}}};
          }
          emit_block(DetailsBlock{
                         .summary = std::move(summary_spans),
                         .blocks = std::move(body_blocks),
                         .default_open = dopen->default_open,
                         .closed = closed,
                     },
                     block_start,
                     i);
        }
        continue;
      }
    }
    if (is_details_close_line(lines[i])) {
      ++i;
      continue;
    }

    if (is_pure_html_wrapper_line(lines[i])) {
      ++i;
      continue;
    }

    // Fenced code block (``` or ~~~); ```math emits a display MathBlock.
    if (const auto fence = match_fence_open(lines[i]); fence.has_value()) {
      ++i;
      std::string code;
      bool closed = false;
      bool first_line = true;
      while (i < lines.size()) {
        if (match_fence_close(lines[i], fence->marker, fence->length)) {
          closed = true;
          ++i;
          break;
        }
        if (!first_line) {
          code.push_back('\n');
        }
        code.append(fence->indent > 0U ? strip_indent(lines[i], fence->indent) : lines[i]);
        first_line = false;
        ++i;
      }
      if (to_lower_ascii(fence->language) == "math") {
        emit_block(MathBlock{.tex = std::string(trim_spaces(code)), .closed = closed}, block_start, i);
      } else {
        CodeBlock cb{
            .language = fence->language,
            .meta = fence->meta,
            .title = fence->title,
            .code = std::move(code),
            .lines = {},
            .closed = closed,
        };
        cb.lines = tokenize_code(cb.code, cb.language);
        emit_block(std::move(cb), block_start, i);
      }
      continue;
    }

    // Display math block: `$$ ... $$` or `\[ ... \]`.
    if (const auto mopen = match_math_block_open(lines[i]); mopen.has_value()) {
      ++i;
      if (mopen->single_line) {
        emit_block(MathBlock{.tex = std::string(mopen->first_body), .closed = true}, block_start, i);
        continue;
      }
      std::string tex;
      if (!mopen->first_body.empty()) {
        tex.append(mopen->first_body);
      }
      bool closed = false;
      std::string_view trailing_suffix;
      std::size_t closing_line = block_start;
      while (i < lines.size()) {
        const std::string_view cur = lines[i];
        const std::size_t close_pos =
            mopen->is_bracket ? find_closing_bracket_math(cur, 0) : find_closing_double_dollar(cur, 0);
        if (close_pos != std::string_view::npos) {
          const std::string_view prefix = trim_spaces(cur.substr(0, close_pos));
          if (!prefix.empty()) {
            if (!tex.empty()) {
              tex.push_back('\n');
            }
            tex.append(prefix);
          }
          trailing_suffix = trim_spaces(cur.substr(close_pos + 2));
          closing_line = i;
          closed = true;
          ++i;
          break;
        }
        if (!tex.empty()) {
          tex.push_back('\n');
        }
        tex.append(cur);
        ++i;
      }
      emit_block(MathBlock{.tex = std::move(tex), .closed = closed}, block_start, i);
      if (!trailing_suffix.empty()) {
        const bool is_final = streaming_tail && is_all_blank_from(lines, i);
        std::vector<InlineSpan> spans = parse_inlines_opts(trailing_suffix, is_final);
        if (!is_whitespace_only_spans(spans)) {
          emit_block(Paragraph{.spans = std::move(spans)}, closing_line, i);
        }
      }
      continue;
    }

    // Thematic break (must be checked before unordered list markers like "---" / "***").
    if (is_thematic_break(lines[i])) {
      ++i;
      emit_block(ThematicBreak{}, block_start, i);
      continue;
    }

    // ATX heading (# .. ######).
    if (const auto heading = match_atx_heading(lines[i]); heading.has_value()) {
      ++i;
      const bool is_final = streaming_tail && is_all_blank_from(lines, i);
      emit_block(Heading{.level = heading->level, .spans = parse_inlines_opts(heading->content, is_final)},
                 block_start,
                 i);
      continue;
    }

    // Footnote definition: [^label]: body (+ indented continuations).
    if (depth < MAX_BLOCK_DEPTH) {
      if (const auto fn = match_footnote_def(lines[i]); fn.has_value()) {
        std::vector<std::string_view> fn_lines;
        if (!fn->rest.empty()) {
          fn_lines.push_back(fn->rest);
        }
        ++i;
        while (i < lines.size()) {
          if (is_blank_line(lines[i])) {
            std::size_t look = i;
            while (look < lines.size() && is_blank_line(lines[look])) {
              ++look;
            }
            if (look < lines.size() && (count_leading_spaces(lines[look]) >= 2 || lines[look].starts_with('\t'))) {
              while (i < look) {
                fn_lines.emplace_back();
                ++i;
              }
              continue;
            }
            break;
          }
          if (lines[i].starts_with('\t')) {
            fn_lines.push_back(lines[i].substr(1));
            ++i;
            continue;
          }
          if (const std::size_t sp = count_leading_spaces(lines[i]); sp >= 2) {
            fn_lines.push_back(strip_indent(lines[i], std::min<std::size_t>(sp, 4)));
            ++i;
            continue;
          }
          break;
        }
        const bool is_final = streaming_tail && is_all_blank_from(lines, i);
        emit_block(FootnoteDef{.label = fn->label, .blocks = parse_blocks(fn_lines, {}, depth + 1, is_final)},
                   block_start,
                   i);
        continue;
      }
    }

    // Blockquote (> ...), with optional GFM Alert header (> [!NOTE] .. > [!CAUTION]).
    if (depth < MAX_BLOCK_DEPTH && is_blockquote_line(lines[i])) {
      std::vector<std::string_view> quoted;
      while (i < lines.size() && is_blockquote_line(lines[i])) {
        quoted.push_back(strip_blockquote_prefix(lines[i]));
        ++i;
      }
      std::optional<AlertKind> alert;
      if (!quoted.empty()) {
        if (const auto matched_alert = match_alert_marker(quoted[0]); matched_alert.has_value()) {
          alert = *matched_alert;
          quoted.erase(quoted.begin());
        }
      }
      const bool is_final = streaming_tail && is_all_blank_from(lines, i);
      emit_block(Blockquote{.alert = alert, .blocks = parse_blocks(quoted, {}, depth + 1, is_final)}, block_start, i);
      continue;
    }

    // GFM Table (header row + delimiter row + optional body rows).
    if (i + 1 < lines.size() && lines[i].contains('|')) {
      if (const auto aligns = parse_table_delimiter(lines[i + 1]); aligns.has_value()) {
        const std::vector<std::string> header_strs = split_table_cells(lines[i]);
        if (header_strs.size() == aligns->size()) {
          Table table;
          table.alignments = *aligns;
          table.headers.reserve(header_strs.size());
          for (const std::string& cell : header_strs) {
            table.headers.push_back(parse_inlines(cell));
          }
          i += 2;
          std::vector<std::vector<std::string>> raw_rows;
          while (i < lines.size() && !is_blank_line(lines[i]) && lines[i].contains('|') &&
                 !match_fence_open(lines[i]).has_value() && !match_math_block_open(lines[i]).has_value() &&
                 !match_atx_heading(lines[i]).has_value() && !is_blockquote_line(lines[i]) &&
                 !is_thematic_break(lines[i])) {
            raw_rows.push_back(split_table_cells(lines[i]));
            ++i;
          }
          const bool is_final = streaming_tail && is_all_blank_from(lines, i);
          const std::size_t col_count = table.headers.size();
          table.rows.reserve(raw_rows.size());
          for (std::size_t r = 0; r < raw_rows.size(); ++r) {
            const auto& row_strs = raw_rows[r];
            const bool is_last_row = is_final && (r + 1 == raw_rows.size());
            std::size_t last_nonempty_col = col_count;
            if (is_last_row) {
              for (std::size_t c = std::min(col_count, row_strs.size()); c > 0; --c) {
                if (!row_strs[c - 1].empty()) {
                  last_nonempty_col = c - 1;
                  break;
                }
              }
            }
            TableRow row;
            row.reserve(col_count);
            for (std::size_t c = 0; c < col_count; ++c) {
              if (c < row_strs.size()) {
                row.push_back(parse_inlines_opts(row_strs[c], is_last_row && c == last_nonempty_col));
              } else {
                row.emplace_back();
              }
            }
            table.rows.push_back(std::move(row));
          }
          emit_block(std::move(table), block_start, i);
          continue;
        }
      }
    }

    // Ordered / unordered list (with task checkboxes and nested blocks/lists).
    if (depth < MAX_BLOCK_DEPTH) {
      if (const auto first_marker = match_list_marker(lines[i]);
          first_marker.has_value() && first_marker->indent <= 3) {
        List list;
        list.ordered = first_marker->ordered;
        list.start_index = first_marker->ordered ? first_marker->number : 1;
        const std::size_t base_indent = first_marker->indent;
        const std::size_t nest_indent = base_indent + 2U;
        std::vector<std::vector<std::string_view>> collected_items;

        while (i < lines.size()) {
          const auto marker = match_list_marker(lines[i]);
          if (!marker.has_value() || marker->indent < base_indent || marker->indent >= nest_indent ||
              marker->indent > 3U || marker->ordered != list.ordered || is_thematic_break(lines[i])) {
            break;
          }
          const std::size_t content_indent = marker->content_indent;
          std::vector<std::string_view> item_lines;
          item_lines.push_back(marker->rest);
          ++i;

          while (i < lines.size()) {
            if (is_blank_line(lines[i])) {
              // Look ahead past blank lines to see if this item continues with indented content.
              std::size_t look = i;
              while (look < lines.size() && is_blank_line(lines[look])) {
                ++look;
              }
              if (look >= lines.size()) {
                i = look;
                break;
              }
              const std::size_t next_indent = count_leading_spaces(lines[look]);
              const auto next_lm = match_list_marker(lines[look]);
              const bool indented_continuation =
                  (next_indent >= content_indent) ||
                  (next_lm.has_value() && next_lm->indent >= nest_indent && !is_thematic_break(lines[look]));
              if (indented_continuation) {
                while (i < look) {
                  item_lines.emplace_back();
                  ++i;
                }
                continue;
              }
              if (next_lm.has_value() && next_lm->indent >= base_indent && next_lm->indent < nest_indent &&
                  next_lm->indent <= 3U && next_lm->ordered == list.ordered && !is_thematic_break(lines[look])) {
                i = look;
                break;
              }
              i = look;
              break;
            }

            if (is_thematic_break(lines[i])) {
              break;
            }
            const std::size_t line_indent = count_leading_spaces(lines[i]);
            if (const auto sub_lm = match_list_marker(lines[i]); sub_lm.has_value()) {
              if (sub_lm->indent >= nest_indent) {
                const std::size_t strip_cols = std::min(content_indent, sub_lm->indent);
                item_lines.push_back(strip_indent(lines[i], strip_cols));
                ++i;
                continue;
              }
              break;
            }
            if (line_indent >= content_indent) {
              item_lines.push_back(strip_indent(lines[i], content_indent));
              ++i;
              continue;
            }
            // Lazy continuation line (non-block line directly after text without blank line).
            if (match_atx_heading(lines[i]).has_value() || match_fence_open(lines[i]).has_value() ||
                match_math_block_open(lines[i]).has_value() || is_blockquote_line(lines[i]) ||
                match_footnote_def(lines[i]).has_value()) {
              break;
            }
            if (item_lines.empty() || is_blank_line(item_lines.back())) {
              break;
            }
            item_lines.push_back(trim_spaces(lines[i]));
            ++i;
          }

          collected_items.push_back(std::move(item_lines));
        }

        const bool is_final_list = streaming_tail && is_all_blank_from(lines, i);
        list.items.reserve(collected_items.size());
        for (std::size_t k = 0; k < collected_items.size(); ++k) {
          const bool item_tail = is_final_list && (k + 1 == collected_items.size());
          list.items.push_back(parse_list_item(collected_items[k], depth, item_tail));
        }

        emit_block(std::move(list), block_start, i);
        continue;
      }
    }

    // Paragraph (or Setext Heading if immediately underlined by === / ---).
    std::string para_text;
    bool first_line = true;
    std::optional<int> setext_level;
    while (i < lines.size()) {
      if (!first_line) {
        if (const auto lvl = match_setext_underline(lines[i]); lvl.has_value()) {
          setext_level = *lvl;
          ++i;
          break;
        }
        if (starts_non_paragraph_block(lines, i)) {
          break;
        }
      }
      if (!first_line) {
        para_text.push_back('\n');
      }
      para_text.append(trim_leading_spaces(lines[i]));
      first_line = false;
      ++i;
    }
    const bool is_final = streaming_tail && is_all_blank_from(lines, i);
    std::vector<InlineSpan> spans = parse_inlines_opts(para_text, is_final);
    if (!is_whitespace_only_spans(spans)) {
      if (setext_level.has_value()) {
        emit_block(Heading{.level = *setext_level, .spans = std::move(spans)}, block_start, i);
      } else {
        emit_block(Paragraph{.spans = std::move(spans)}, block_start, i);
      }
    }
  }

  return blocks;
}

void append_blocks_plain_text(std::span<const BlockNode> blocks, std::string& out) {
  for (std::size_t idx = 0; idx < blocks.size(); ++idx) {
    if (idx > 0 && !out.empty() && out.back() != '\n') {
      out.push_back('\n');
    }
    std::visit(
        [&out](const auto& node) {
          using T = std::decay_t<decltype(node)>;
          if constexpr (std::is_same_v<T, Heading> || std::is_same_v<T, Paragraph>) {
            out.append(plain_text(node.spans));
          } else if constexpr (std::is_same_v<T, CodeBlock>) {
            out.append(node.code);
          } else if constexpr (std::is_same_v<T, Blockquote>) {
            append_blocks_plain_text(node.blocks, out);
          } else if constexpr (std::is_same_v<T, List>) {
            for (std::size_t li = 0; li < node.items.size(); ++li) {
              if (li > 0 && !out.empty() && out.back() != '\n') {
                out.push_back('\n');
              }
              out.append(plain_text(node.items[li].spans));
              if (!node.items[li].children.empty()) {
                if (!out.empty() && out.back() != '\n') {
                  out.push_back('\n');
                }
                append_blocks_plain_text(node.items[li].children, out);
              }
            }
          } else if constexpr (std::is_same_v<T, Table>) {
            for (std::size_t c = 0; c < node.headers.size(); ++c) {
              if (c > 0) {
                out.push_back('\t');
              }
              out.append(plain_text(node.headers[c]));
            }
            for (const TableRow& row : node.rows) {
              out.push_back('\n');
              for (std::size_t c = 0; c < row.size(); ++c) {
                if (c > 0) {
                  out.push_back('\t');
                }
                out.append(plain_text(row[c]));
              }
            }
          } else if constexpr (std::is_same_v<T, ThematicBreak>) {
            out.append("---");
          } else if constexpr (std::is_same_v<T, FootnoteDef>) {
            out.push_back('[');
            out.push_back('^');
            out.append(node.label);
            out.append("]: ");
            append_blocks_plain_text(node.blocks, out);
          } else if constexpr (std::is_same_v<T, MathBlock>) {
            out.append(node.tex);
          } else if constexpr (std::is_same_v<T, DetailsBlock>) {
            out.append(plain_text(node.summary));
            if (!node.blocks.empty()) {
              if (!out.empty() && out.back() != '\n') {
                out.push_back('\n');
              }
              append_blocks_plain_text(node.blocks, out);
            }
          }
        },
        blocks[idx].value);
  }
}

}  // namespace

std::vector<InlineSpan> parse_inlines(std::string_view text) {
  std::vector<InlineSpan> out;
  parse_inlines_impl(text, InlineKind::text, 0, out);
  return out;
}

std::vector<CodeLine> tokenize_code(std::string_view code, std::string_view language) {
  const LangSpec spec = spec_for(detect_language(language));
  const std::vector<std::string_view> raw_lines = split_lines(code);
  std::vector<CodeLine> out;
  out.reserve(raw_lines.size());
  LexerState state = LexerState::normal;
  for (const std::string_view line : raw_lines) {
    out.push_back(tokenize_line_with_spec(line, spec, state));
  }
  return out;
}

Document parse(std::string_view markdown, ParseOptions options) {
  Document doc;
  doc.source_hash = fnv1a_64(markdown);
  doc.source_size = markdown.size();
  doc.streaming = options.streaming;
  std::vector<std::string_view> lines;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
  split_lines_with_ranges(markdown, 0U, lines, ranges);
  doc.blocks = parse_blocks(lines, ranges, 0, options.streaming);
  return doc;
}

Document parse_appended(const Document& previous, std::string_view markdown, ParseOptions options) {
  if (previous.blocks.size() < 3U || markdown.size() < previous.source_size) {
    return parse(markdown, options);
  }
  if (markdown.size() == previous.source_size && fnv1a_64(markdown) == previous.source_hash) {
    if (previous.streaming == options.streaming) {
      return previous;
    }
  }
  if (fnv1a_64(markdown.substr(0, previous.source_size)) != previous.source_hash) {
    return parse(markdown, options);
  }

  // Keep every top-level block strictly before the second-to-last block; reparse from blocks[keep_count].source_begin
  // so setext underlines, table delimiters, list continuations, and streaming-tail closing always match full parse.
  std::size_t keep_count = previous.blocks.size() - 2U;
  while (keep_count > 0U && previous.blocks[keep_count].source_begin < previous.blocks[keep_count - 1U].source_end) {
    --keep_count;
  }
  if (keep_count == 0U) {
    return parse(markdown, options);
  }
  const std::uint32_t reparse_offset = previous.blocks[keep_count].source_begin;
  if (reparse_offset == 0U || reparse_offset > markdown.size()) {
    return parse(markdown, options);
  }
  // Guard: ensure reparse_offset starts at a clean line boundary (and no open HTML banner crosses it).
  if (markdown[reparse_offset - 1U] != '\n' && markdown[reparse_offset - 1U] != '\r') {
    return parse(markdown, options);
  }

  Document doc;
  doc.source_hash = fnv1a_64(markdown);
  doc.source_size = markdown.size();
  doc.streaming = options.streaming;
  doc.blocks.reserve(previous.blocks.size() + 2U);
  for (std::size_t k = 0; k < keep_count; ++k) {
    doc.blocks.push_back(previous.blocks[k]);
  }

  std::vector<std::string_view> tail_lines;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> tail_ranges;
  split_lines_with_ranges(markdown.substr(reparse_offset), reparse_offset, tail_lines, tail_ranges);
  std::vector<BlockNode> tail_blocks = parse_blocks(tail_lines, tail_ranges, 0, options.streaming);
  for (auto& b : tail_blocks) {
    doc.blocks.push_back(std::move(b));
  }
  return doc;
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

std::string plain_text(const Document& doc) {
  std::string out;
  append_blocks_plain_text(doc.blocks, out);
  return out;
}

}  // namespace orangutan::vkui::md
