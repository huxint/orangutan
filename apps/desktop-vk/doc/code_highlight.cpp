#include "doc/code_highlight.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ranges>
#include <span>
#include <string>
#include <string_view>

#include "doc/doc_text_util.hpp"

namespace orangutan::vkui::md {

namespace {

[[nodiscard]] constexpr bool is_ident_start(char ch) noexcept {
  return is_ascii_alpha(ch) || ch == '_' || static_cast<unsigned char>(ch) >= 0x80U;
}

[[nodiscard]] constexpr bool is_ident_continue(char ch) noexcept {
  return is_ascii_alnum(ch) || ch == '_' || static_cast<unsigned char>(ch) >= 0x80U;
}

[[nodiscard]] constexpr std::string_view trim_hspace_local(std::string_view sv) noexcept {
  while (!sv.empty() && is_ascii_hspace(sv.front())) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && is_ascii_hspace(sv.back())) {
    sv.remove_suffix(1);
  }
  return sv;
}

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
  const std::string lang = to_lower_ascii(trim_hspace_local(raw_lang));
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
      lang == "ui:steps" || lang == "ui:cards" || lang == "ui:actions" || lang == "ui-metrics" || lang == "ui-chart" ||
      lang == "ui-steps" || lang == "ui-cards" || lang == "ui-actions" || lang == "metrics" || lang == "kpi" ||
      lang == "chart" || lang == "steps" || lang == "timeline" || lang == "cards" || lang == "compare" ||
      lang == "actions" || lang == "choices") {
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

void push_token(std::vector<CodeToken>& out, TokenKind kind, std::size_t offset, std::size_t length) {
  if (length == 0U || offset > std::numeric_limits<std::uint32_t>::max()) {
    return;
  }
  const auto off32 = static_cast<std::uint32_t>(offset);
  const auto len32 = static_cast<std::uint32_t>(
      std::min<std::size_t>(length, static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) - offset));
  if (!out.empty() && out.back().kind == kind &&
      static_cast<std::size_t>(out.back().offset) + static_cast<std::size_t>(out.back().length) == offset) {
    out.back().length += len32;
  } else {
    out.push_back(CodeToken{.offset = off32, .length = len32, .kind = kind});
  }
}

[[nodiscard]] bool is_operator_char(char ch) noexcept {
  constexpr std::string_view kOps = "+-*/%=!<>&|^~?:.,;()[]{}@\\";
  return kOps.contains(ch);
}

[[nodiscard]] bool is_pascal_type_name(std::string_view ident) noexcept {
  if (ident.size() < 2U || !is_ascii_upper(ident[0])) {
    return false;
  }
  return std::ranges::any_of(ident.substr(1), is_ascii_lower);
}

[[nodiscard]] std::size_t
scan_quoted_string(std::string_view line, std::size_t start, char quote, bool sql_doubled_quote) noexcept {
  std::size_t i = start + 1U;
  while (i < line.size()) {
    if (sql_doubled_quote && line[i] == quote) {
      if (i + 1U < line.size() && line[i + 1U] == quote) {
        i += 2U;
        continue;
      }
      return i + 1U;
    }
    if (!sql_doubled_quote && line[i] == '\\' && i + 1U < line.size()) {
      i += 2U;
      continue;
    }
    if (line[i] == quote) {
      return i + 1U;
    }
    ++i;
  }
  return line.size();
}

[[nodiscard]] std::size_t scan_number(std::string_view line, std::size_t start, LangId lang) noexcept {
  std::size_t i = start;
  if (line[i] == '0' && i + 1U < line.size() &&
      (line[i + 1U] == 'x' || line[i + 1U] == 'X' || line[i + 1U] == 'b' || line[i + 1U] == 'B' ||
       line[i + 1U] == 'o' || line[i + 1U] == 'O')) {
    i += 2U;
    while (i < line.size() &&
           (is_ascii_xdigit(line[i]) || line[i] == '_' || (lang == LangId::cpp && line[i] == '\''))) {
      ++i;
    }
  } else {
    while (i < line.size() && (is_ascii_digit(line[i]) || line[i] == '_' || (lang == LangId::cpp && line[i] == '\''))) {
      ++i;
    }
    if (i < line.size() && line[i] == '.' && i + 1U < line.size() && is_ascii_digit(line[i + 1U])) {
      ++i;
      while (i < line.size() && (is_ascii_digit(line[i]) || line[i] == '_')) {
        ++i;
      }
    }
    if (i < line.size() && (line[i] == 'e' || line[i] == 'E')) {
      std::size_t exp = i + 1U;
      if (exp < line.size() && (line[exp] == '+' || line[exp] == '-')) {
        ++exp;
      }
      if (exp < line.size() && is_ascii_digit(line[exp])) {
        i = exp + 1U;
        while (i < line.size() && (is_ascii_digit(line[i]) || line[i] == '_')) {
          ++i;
        }
      }
    }
  }
  while (i < line.size() && is_ascii_alnum(line[i])) {
    ++i;
  }
  return i;
}

[[nodiscard]] bool next_non_space_is(std::string_view line, std::size_t pos, char target) noexcept {
  while (pos < line.size() && is_ascii_hspace(line[pos])) {
    ++pos;
  }
  return pos < line.size() && line[pos] == target;
}

[[nodiscard]] CodeLine tokenize_yaml_line(std::string_view line, std::size_t line_base) {
  CodeLine out;
  std::size_t i = 0;

  while (i < line.size() && is_ascii_hspace(line[i])) {
    ++i;
  }
  if (i > 0U) {
    push_token(out.tokens, TokenKind::plain, line_base, i);
  }
  if (i >= line.size()) {
    return out;
  }

  const std::string_view rest = line.substr(i);
  if (rest == "---" || rest == "...") {
    push_token(out.tokens, TokenKind::preprocessor, line_base + i, rest.size());
    return out;
  }
  if (line[i] == '#') {
    push_token(out.tokens, TokenKind::comment, line_base + i, rest.size());
    return out;
  }

  if (line[i] == '-' && (i + 1U == line.size() || is_ascii_hspace(line[i + 1U]))) {
    push_token(out.tokens, TokenKind::operator_tok, line_base + i, 1U);
    ++i;
    const std::size_t ws_start = i;
    while (i < line.size() && is_ascii_hspace(line[i])) {
      ++i;
    }
    if (i > ws_start) {
      push_token(out.tokens, TokenKind::plain, line_base + ws_start, i - ws_start);
    }
  }

  if (i < line.size() && line[i] != '#' && line[i] != '"' && line[i] != '\'') {
    std::size_t colon = i;
    while (colon < line.size() && line[colon] != ':' && line[colon] != '#') {
      ++colon;
    }
    if (colon > i && colon < line.size() && line[colon] == ':' &&
        (colon + 1U == line.size() || is_ascii_hspace(line[colon + 1U]))) {
      push_token(out.tokens, TokenKind::type, line_base + i, colon - i);
      push_token(out.tokens, TokenKind::operator_tok, line_base + colon, 1U);
      i = colon + 1U;
    }
  }

  while (i < line.size()) {
    if (is_ascii_hspace(line[i])) {
      const std::size_t start = i;
      while (i < line.size() && is_ascii_hspace(line[i])) {
        ++i;
      }
      push_token(out.tokens, TokenKind::plain, line_base + start, i - start);
      continue;
    }
    if (line[i] == '#') {
      push_token(out.tokens, TokenKind::comment, line_base + i, line.size() - i);
      break;
    }
    if (line[i] == '"' || line[i] == '\'') {
      const std::size_t end = scan_quoted_string(line, i, line[i], false);
      push_token(out.tokens, TokenKind::string, line_base + i, end - i);
      i = end;
      continue;
    }
    if (line[i] == '[' || line[i] == ']' || line[i] == '{' || line[i] == '}' || line[i] == ',') {
      push_token(out.tokens, TokenKind::operator_tok, line_base + i, 1U);
      ++i;
      continue;
    }
    if (is_ascii_digit(line[i]) ||
        ((line[i] == '-' || line[i] == '+') && i + 1U < line.size() && is_ascii_digit(line[i + 1U]))) {
      const std::size_t num_start = i;
      if (line[i] == '-' || line[i] == '+') {
        ++i;
      }
      const std::size_t num_end = scan_number(line, i, LangId::yaml);
      if (num_end == line.size() || is_ascii_hspace(line[num_end]) || line[num_end] == ',' || line[num_end] == ']' ||
          line[num_end] == '}' || line[num_end] == '#') {
        push_token(out.tokens, TokenKind::number, line_base + num_start, num_end - num_start);
        i = num_end;
        continue;
      }
      i = num_start;
    }
    const std::size_t start = i;
    while (i < line.size() && !is_ascii_hspace(line[i]) && line[i] != ',' && line[i] != ']' && line[i] != '}' &&
           line[i] != '#') {
      ++i;
    }
    const std::string_view word = line.substr(start, i - start);
    const bool is_kw = std::ranges::any_of(YAML_KEYWORDS, [word](std::string_view kw) { return iequals(word, kw); });
    push_token(out.tokens, is_kw ? TokenKind::keyword : TokenKind::string, line_base + start, word.size());
  }
  return out;
}

[[nodiscard]] CodeLine
tokenize_line_with_spec(std::string_view line, std::size_t line_base, const LangSpec& spec, LexerState& state) {
  if (spec.id == LangId::yaml) {
    return tokenize_yaml_line(line, line_base);
  }

  CodeLine out;
  std::size_t i = 0;

  // Continue active multi-line state from previous line.
  if (state == LexerState::block_comment) {
    const std::size_t close = line.find(spec.block_comment_close);
    if (close == std::string_view::npos) {
      push_token(out.tokens, TokenKind::comment, line_base, line.size());
      return out;
    }
    const std::size_t end = close + spec.block_comment_close.size();
    push_token(out.tokens, TokenKind::comment, line_base, end);
    state = LexerState::normal;
    i = end;
  } else if (state == LexerState::triple_double_string || state == LexerState::triple_single_string) {
    const std::string_view delim = (state == LexerState::triple_double_string) ? "\"\"\"" : "'''";
    const std::size_t close = line.find(delim);
    if (close == std::string_view::npos) {
      push_token(out.tokens, TokenKind::string, line_base, line.size());
      return out;
    }
    const std::size_t end = close + 3U;
    push_token(out.tokens, TokenKind::string, line_base, end);
    state = LexerState::normal;
    i = end;
  } else if (state == LexerState::backtick_string) {
    while (i < line.size()) {
      if (line[i] == '\\' && i + 1U < line.size()) {
        i += 2U;
        continue;
      }
      if (line[i] == '`') {
        ++i;
        state = LexerState::normal;
        break;
      }
      ++i;
    }
    push_token(out.tokens, TokenKind::string, line_base, i);
    if (i >= line.size()) {
      return out;
    }
  }

  bool at_line_start = (i == 0U);
  bool after_include = false;

  while (i < line.size()) {
    const char ch = line[i];

    if (is_ascii_hspace(ch)) {
      const std::size_t start = i;
      while (i < line.size() && is_ascii_hspace(line[i])) {
        ++i;
      }
      push_token(out.tokens, TokenKind::plain, line_base + start, i - start);
      continue;
    }

    if (spec.id == LangId::shell && at_line_start && line.substr(i).starts_with("#!")) {
      push_token(out.tokens, TokenKind::preprocessor, line_base + i, line.size() - i);
      break;
    }

    if (spec.has_preprocessor && at_line_start && ch == '#') {
      at_line_start = false;
      std::size_t end = i + 1U;
      while (end < line.size() && is_ascii_hspace(line[end])) {
        ++end;
      }
      const std::size_t dir_start = end;
      while (end < line.size() && is_ident_continue(line[end])) {
        ++end;
      }
      const std::string_view directive = line.substr(dir_start, end - dir_start);
      push_token(out.tokens, TokenKind::preprocessor, line_base + i, end - i);
      after_include = (directive == "include");
      i = end;
      continue;
    }

    if (after_include && ch == '<') {
      after_include = false;
      const std::size_t close = line.find('>', i + 1U);
      const std::size_t end = (close == std::string_view::npos) ? line.size() : close + 1U;
      push_token(out.tokens, TokenKind::string, line_base + i, end - i);
      i = end;
      continue;
    }
    after_include = false;

    if (spec.id == LangId::rust && ch == '#' &&
        (line.substr(i).starts_with("#[") || line.substr(i).starts_with("#!["))) {
      at_line_start = false;
      const std::size_t close = line.find(']', i + 2U);
      const std::size_t end = (close == std::string_view::npos) ? line.size() : close + 1U;
      push_token(out.tokens, TokenKind::preprocessor, line_base + i, end - i);
      i = end;
      continue;
    }
    if (spec.id == LangId::python && at_line_start && ch == '@') {
      at_line_start = false;
      std::size_t end = i + 1U;
      while (end < line.size() && (is_ident_continue(line[end]) || line[end] == '.')) {
        ++end;
      }
      push_token(out.tokens, TokenKind::preprocessor, line_base + i, end - i);
      i = end;
      continue;
    }

    at_line_start = false;

    // Check block comment before line comment so Lua "--[[" beats "--".
    if (!spec.block_comment_open.empty() && line.substr(i).starts_with(spec.block_comment_open)) {
      const std::size_t body_start = i + spec.block_comment_open.size();
      const std::size_t close = line.find(spec.block_comment_close, body_start);
      if (close == std::string_view::npos) {
        push_token(out.tokens, TokenKind::comment, line_base + i, line.size() - i);
        state = LexerState::block_comment;
        break;
      }
      const std::size_t end = close + spec.block_comment_close.size();
      push_token(out.tokens, TokenKind::comment, line_base + i, end - i);
      i = end;
      continue;
    }

    if (!spec.line_comment.empty() && line.substr(i).starts_with(spec.line_comment)) {
      push_token(out.tokens, TokenKind::comment, line_base + i, line.size() - i);
      break;
    }
    if (spec.id == LangId::generic && ch == '#') {
      push_token(out.tokens, TokenKind::comment, line_base + i, line.size() - i);
      break;
    }

    if (spec.triple_quote_string) {
      std::size_t q = i;
      if (q + 1U < line.size() &&
          (ch == 'f' || ch == 'F' || ch == 'r' || ch == 'R' || ch == 'b' || ch == 'B' || ch == 'u' || ch == 'U')) {
        if (line[q + 1U] == '"' || line[q + 1U] == '\'') {
          ++q;
        }
      }
      if (line.substr(q).starts_with("\"\"\"") || line.substr(q).starts_with("'''")) {
        const std::string_view delim = line.substr(q, 3U);
        const std::size_t close = line.find(delim, q + 3U);
        if (close == std::string_view::npos) {
          push_token(out.tokens, TokenKind::string, line_base + i, line.size() - i);
          state = (delim[0] == '"') ? LexerState::triple_double_string : LexerState::triple_single_string;
          break;
        }
        const std::size_t end = close + 3U;
        push_token(out.tokens, TokenKind::string, line_base + i, end - i);
        i = end;
        continue;
      }
      if (q > i && (line[q] == '"' || line[q] == '\'')) {
        const std::size_t end = scan_quoted_string(line, q, line[q], false);
        push_token(out.tokens, TokenKind::string, line_base + i, end - i);
        i = end;
        continue;
      }
    }

    if (spec.double_quote_string && ch == '"') {
      const std::size_t end = scan_quoted_string(line, i, '"', false);
      const TokenKind kind =
          (spec.id == LangId::json && next_non_space_is(line, end, ':')) ? TokenKind::type : TokenKind::string;
      push_token(out.tokens, kind, line_base + i, end - i);
      i = end;
      continue;
    }

    if (spec.single_quote_string && ch == '\'') {
      if (spec.id == LangId::rust) {
        if (i + 2U < line.size() && line[i + 1U] != '\\' && line[i + 2U] == '\'') {
          push_token(out.tokens, TokenKind::string, line_base + i, 3U);
          i += 3U;
          continue;
        }
        if (i + 3U < line.size() && line[i + 1U] == '\\' && line[i + 3U] == '\'') {
          push_token(out.tokens, TokenKind::string, line_base + i, 4U);
          i += 4U;
          continue;
        }
        if (i + 1U < line.size() && is_ident_start(line[i + 1U])) {
          std::size_t end = i + 2U;
          while (end < line.size() && is_ident_continue(line[end])) {
            ++end;
          }
          push_token(out.tokens, TokenKind::type, line_base + i, end - i);
          i = end;
          continue;
        }
      }
      const std::size_t end = scan_quoted_string(line, i, '\'', spec.id == LangId::sql);
      push_token(out.tokens, TokenKind::string, line_base + i, end - i);
      i = end;
      continue;
    }

    if (spec.backtick_string && ch == '`') {
      std::size_t end = i + 1U;
      bool closed = false;
      while (end < line.size()) {
        if (line[end] == '\\' && end + 1U < line.size()) {
          end += 2U;
          continue;
        }
        if (line[end] == '`') {
          ++end;
          closed = true;
          break;
        }
        ++end;
      }
      push_token(out.tokens, TokenKind::string, line_base + i, end - i);
      if (!closed && spec.id == LangId::js_ts) {
        state = LexerState::backtick_string;
      }
      i = end;
      continue;
    }

    if (spec.dollar_vars && ch == '$') {
      std::size_t end = i + 1U;
      if (end < line.size() && line[end] == '{') {
        const std::size_t close = line.find('}', end + 1U);
        end = (close == std::string_view::npos) ? line.size() : close + 1U;
      } else {
        while (end < line.size() && (is_ascii_alnum(line[end]) || line[end] == '_' || line[end] == '?' ||
                                     line[end] == '@' || line[end] == '#' || line[end] == '*')) {
          ++end;
        }
      }
      push_token(out.tokens, TokenKind::type, line_base + i, end - i);
      i = end;
      continue;
    }

    if (is_ascii_digit(ch) ||
        (spec.id == LangId::json && ch == '-' && i + 1U < line.size() && is_ascii_digit(line[i + 1U]))) {
      const std::size_t num_start = i;
      if (ch == '-') {
        ++i;
      }
      const std::size_t end = scan_number(line, i, spec.id);
      push_token(out.tokens, TokenKind::number, line_base + num_start, end - num_start);
      i = end;
      continue;
    }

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
      push_token(out.tokens, kind, line_base + start, i - start);
      continue;
    }

    if (is_operator_char(ch)) {
      const std::size_t start = i;
      ++i;
      while (i < line.size() && is_operator_char(line[i]) &&
             (spec.line_comment.empty() || !line.substr(i).starts_with(spec.line_comment)) &&
             (spec.block_comment_open.empty() || !line.substr(i).starts_with(spec.block_comment_open))) {
        ++i;
      }
      push_token(out.tokens, TokenKind::operator_tok, line_base + start, i - start);
      continue;
    }

    push_token(out.tokens, TokenKind::plain, line_base + i, 1U);
    ++i;
  }

  return out;
}

}  // namespace

std::vector<CodeLine> tokenize_code(std::string_view code, std::string_view language) {
  if (code.empty()) {
    return {};
  }
  const LangSpec spec = spec_for(detect_language(language));
  std::vector<CodeLine> out;
  LexerState state = LexerState::normal;
  std::size_t start = 0;
  while (start <= code.size()) {
    std::size_t pos = start;
    while (pos < code.size() && code[pos] != '\n' && code[pos] != '\r') {
      ++pos;
    }
    out.push_back(tokenize_line_with_spec(code.substr(start, pos - start), start, spec, state));
    if (pos >= code.size()) {
      break;
    }
    if (code[pos] == '\r' && pos + 1U < code.size() && code[pos + 1U] == '\n') {
      start = pos + 2U;
    } else {
      start = pos + 1U;
    }
    if (start == code.size()) {
      break;
    }
  }
  return out;
}

}  // namespace orangutan::vkui::md
