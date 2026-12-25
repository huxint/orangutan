#include "doc/mermaid_ast.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <ranges>
#include <span>
#include <unordered_map>
#include <utility>

#include "doc/doc_text_util.hpp"

namespace orangutan::vkui::mermaid {
namespace {

constexpr std::size_t kMaxFlowNodes = 256U;
constexpr std::size_t kMaxFlowEdges = 1024U;
constexpr std::size_t kMaxSubgraphs = 64U;
constexpr std::size_t kMaxSeqParticipants = 256U;
constexpr std::size_t kMaxSeqSteps = 512U;
constexpr std::size_t kMaxSeqFragments = 64U;
constexpr std::size_t kMaxSeqSectionsPerFrag = 64U;
constexpr std::size_t kMaxActivationDepth = 32U;
constexpr std::size_t kMaxSeqActivations = 1024U;

[[nodiscard]] bool istarts_with_word(std::string_view sv, std::string_view word) noexcept {
  if (sv.size() < word.size()) {
    return false;
  }
  if (!iequals(sv.substr(0U, word.size()), word)) {
    return false;
  }
  if (sv.size() == word.size()) {
    return true;
  }
  const char next = sv[word.size()];
  return is_ascii_space(next) || next == ':' || next == ';' || next == '{' || next == '"';
}

/// True when `s[pos]` is preceded by an odd number of consecutive backslashes within `s[min_pos..pos)`.
[[nodiscard]] bool is_escaped_at(std::string_view s, std::size_t pos, std::size_t min_pos = 0U) noexcept {
  std::size_t backslashes = 0U;
  std::size_t k = pos;
  while (k > min_pos && s[k - 1U] == '\\') {
    ++backslashes;
    --k;
  }
  return (backslashes % 2U) == 1U;
}

[[nodiscard]] std::string unquote_and_clean_label(std::string_view raw) {
  raw = trim_sv(raw);
  if (raw.size() >= 2U && ((raw.front() == '"' && raw.back() == '"') || (raw.front() == '\'' && raw.back() == '\''))) {
    raw = raw.substr(1U, raw.size() - 2U);
  }
  std::string out;
  out.reserve(raw.size());
  for (std::size_t i = 0U; i < raw.size();) {
    // Convert <br>, <br/>, <br /> (case-insensitive) into '\n'.
    if (raw[i] == '<') {
      const std::size_t close = raw.find('>', i + 1U);
      if (close != std::string_view::npos && close - i <= 8U) {
        const std::string_view tag = trim_sv(raw.substr(i + 1U, close - i - 1U));
        if (iequals(tag, "br") || iequals(tag, "br/") || iequals(tag, "br /")) {
          out.push_back('\n');
          i = close + 1U;
          continue;
        }
      }
    }
    // Convert escaped \n, \", and \\ inside labels.
    if (raw[i] == '\\' && i + 1U < raw.size()) {
      if (raw[i + 1U] == 'n') {
        out.push_back('\n');
        i += 2U;
        continue;
      }
      if (raw[i + 1U] == '"' || raw[i + 1U] == '\\') {
        out.push_back(raw[i + 1U]);
        i += 2U;
        continue;
      }
    }
    // Common HTML entities emitted by Mermaid authors.
    if (raw[i] == '&') {
      const std::string_view rem = raw.substr(i);
      if (rem.starts_with("&lt;")) {
        out.push_back('<');
        i += 4U;
        continue;
      }
      if (rem.starts_with("&gt;")) {
        out.push_back('>');
        i += 4U;
        continue;
      }
      if (rem.starts_with("&amp;")) {
        out.push_back('&');
        i += 5U;
        continue;
      }
      if (rem.starts_with("&quot;")) {
        out.push_back('"');
        i += 6U;
        continue;
      }
      if (rem.starts_with("&nbsp;")) {
        out.push_back(' ');
        i += 6U;
        continue;
      }
    }
    out.push_back(raw[i]);
    ++i;
  }
  return out;
}

/// Strip `%%` comments outside quoted strings on a single line.
[[nodiscard]] std::string_view strip_line_comment(std::string_view line) noexcept {
  bool in_quotes = false;
  for (std::size_t i = 0U; i < line.size(); ++i) {
    if (line[i] == '"' && !is_escaped_at(line, i)) {
      in_quotes = !in_quotes;
    } else if (!in_quotes && line[i] == '%' && i + 1U < line.size() && line[i + 1U] == '%') {
      return line.substr(0U, i);
    }
  }
  return line;
}

/// Preprocess Mermaid source into trimmed non-empty line views (stripping BOM, frontmatter, comments).
[[nodiscard]] std::vector<std::string_view> preprocess_lines(std::string_view source) {
  if (source.starts_with("\xEF\xBB\xBF")) {
    source.remove_prefix(3U);
  }
  std::vector<std::string_view> raw_lines;
  std::size_t pos = 0U;
  while (pos <= source.size()) {
    const std::size_t nl = source.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? source.size() : nl;
    std::string_view line = source.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1U);
    }
    raw_lines.push_back(line);
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }

  // Skip leading YAML frontmatter `--- ... ---` if present.
  std::size_t start_idx = 0U;
  while (start_idx < raw_lines.size() && trim_sv(raw_lines[start_idx]).empty()) {
    ++start_idx;
  }
  if (start_idx < raw_lines.size() && trim_sv(raw_lines[start_idx]) == "---") {
    for (std::size_t j = start_idx + 1U; j < raw_lines.size(); ++j) {
      if (trim_sv(raw_lines[j]) == "---") {
        start_idx = j + 1U;
        break;
      }
    }
  }

  std::vector<std::string_view> out;
  out.reserve(raw_lines.size() - start_idx);
  for (std::size_t i = start_idx; i < raw_lines.size(); ++i) {
    const std::string_view cleaned = trim_sv(strip_line_comment(raw_lines[i]));
    if (!cleaned.empty()) {
      out.push_back(cleaned);
    }
  }
  return out;
}

/// Split a single flowchart line on `;` outside quotes and bracket pairs.
[[nodiscard]] std::vector<std::string_view> split_statements(std::string_view line) {
  std::vector<std::string_view> out;
  bool in_quotes = false;
  int paren_depth = 0;
  int bracket_depth = 0;
  int brace_depth = 0;
  std::size_t start = 0U;
  for (std::size_t i = 0U; i < line.size(); ++i) {
    const char ch = line[i];
    if (ch == '"' && !is_escaped_at(line, i)) {
      in_quotes = !in_quotes;
      continue;
    }
    if (in_quotes) {
      continue;
    }
    if (ch == '(') {
      ++paren_depth;
    } else if (ch == ')' && paren_depth > 0) {
      --paren_depth;
    } else if (ch == '[') {
      ++bracket_depth;
    } else if (ch == ']' && bracket_depth > 0) {
      --bracket_depth;
    } else if (ch == '{') {
      ++brace_depth;
    } else if (ch == '}' && brace_depth > 0) {
      --brace_depth;
    } else if (ch == ';' && paren_depth == 0 && bracket_depth == 0 && brace_depth == 0) {
      const std::string_view part = trim_sv(line.substr(start, i - start));
      if (!part.empty()) {
        out.push_back(part);
      }
      start = i + 1U;
    }
  }
  const std::string_view tail = trim_sv(line.substr(start));
  if (!tail.empty()) {
    out.push_back(tail);
  }
  return out;
}

[[nodiscard]] std::optional<FlowDirection> parse_direction_token(std::string_view tok) noexcept {
  tok = trim_sv(tok);
  if (iequals(tok, "TD") || iequals(tok, "TB")) {
    return FlowDirection::td;
  }
  if (iequals(tok, "BT")) {
    return FlowDirection::bt;
  }
  if (iequals(tok, "LR")) {
    return FlowDirection::lr;
  }
  if (iequals(tok, "RL")) {
    return FlowDirection::rl;
  }
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// Flowchart / Graph parser
// ---------------------------------------------------------------------------

struct FlowBuilder {
  FlowchartDiagram diagram{};
  std::unordered_map<std::string, std::size_t> node_index{};
  std::unordered_map<std::string, std::size_t> subgraph_index{};
  std::vector<std::size_t> subgraph_stack{};
  int skipped_subgraph_depth{0};

  [[nodiscard]] std::string current_subgraph() const {
    return subgraph_stack.empty() ? std::string{} : diagram.subgraphs[subgraph_stack.back()].id;
  }

  [[nodiscard]] std::string unique_subgraph_id(std::string base_id) const {
    if (base_id.empty()) {
      base_id = std::format("__sg_{}", diagram.subgraphs.size());
    }
    if (!subgraph_index.contains(base_id)) {
      return base_id;
    }
    std::size_t suffix = 2U;
    std::string cand = std::format("{}_{}", base_id, suffix);
    while (subgraph_index.contains(cand)) {
      ++suffix;
      cand = std::format("{}_{}", base_id, suffix);
    }
    return cand;
  }

  void open_subgraph(std::string raw_id, std::string title) {
    if (skipped_subgraph_depth > 0 || diagram.subgraphs.size() >= kMaxSubgraphs) {
      ++skipped_subgraph_depth;
      return;
    }
    std::string id = unique_subgraph_id(std::move(raw_id));
    const std::size_t sg_idx = diagram.subgraphs.size();
    diagram.subgraphs.push_back(FlowSubgraph{
        .id = id,
        .title = std::move(title),
        .parent_id = current_subgraph(),
    });
    subgraph_index.emplace(std::move(id), sg_idx);
    subgraph_stack.push_back(sg_idx);
  }

  void close_subgraph() noexcept {
    if (skipped_subgraph_depth > 0) {
      --skipped_subgraph_depth;
    } else if (!subgraph_stack.empty()) {
      subgraph_stack.pop_back();
    }
  }

  void set_current_direction(FlowDirection dir) noexcept {
    if (skipped_subgraph_depth > 0) {
      return;
    }
    if (!subgraph_stack.empty()) {
      diagram.subgraphs[subgraph_stack.back()].direction = dir;
    } else {
      diagram.direction = dir;
    }
  }

  [[nodiscard]] std::optional<std::size_t> upsert_node(std::string_view id_sv,
                                                       std::optional<std::string> explicit_label,
                                                       std::optional<NodeShape> explicit_shape,
                                                       NodeShape default_shape = NodeShape::rect) {
    const std::string id{id_sv};
    if (const auto it = node_index.find(id); it != node_index.end()) {
      FlowNode& existing = diagram.nodes[it->second];
      if (explicit_label.has_value() || explicit_shape.has_value()) {
        if (explicit_label.has_value() && !explicit_label->empty()) {
          existing.label = std::move(*explicit_label);
        }
        if (explicit_shape.has_value()) {
          existing.shape = *explicit_shape;
        }
        existing.explicit_def = true;
      }
      if (existing.subgraph_id.empty() && !subgraph_stack.empty()) {
        existing.subgraph_id = current_subgraph();
      }
      return it->second;
    }
    if (diagram.nodes.size() >= kMaxFlowNodes) {
      return std::nullopt;
    }

    const std::size_t idx = diagram.nodes.size();
    FlowNode node{
        .id = id,
        .label = explicit_label.has_value() ? std::move(*explicit_label) : id,
        .shape = explicit_shape.value_or(default_shape),
        .subgraph_id = current_subgraph(),
        .explicit_def = explicit_label.has_value() || explicit_shape.has_value(),
    };
    diagram.nodes.push_back(std::move(node));
    node_index.emplace(id, idx);
    return idx;
  }
};

struct ShapeDelimiter {
  std::string_view open;
  std::string_view close;
  NodeShape shape;
};

constexpr std::array<ShapeDelimiter, 13> kShapeDelimiters{{
    {.open = "(((", .close = ")))", .shape = NodeShape::double_circle},
    {.open = "([", .close = "])", .shape = NodeShape::stadium},
    {.open = "[(", .close = ")]", .shape = NodeShape::cylinder},
    {.open = "[[", .close = "]]", .shape = NodeShape::subroutine},
    {.open = "((", .close = "))", .shape = NodeShape::circle},
    {.open = "{{", .close = "}}", .shape = NodeShape::hexagon},
    {.open = "[/", .close = "/]", .shape = NodeShape::parallelogram},
    {.open = "[\\", .close = "\\]", .shape = NodeShape::parallelogram},
    {.open = "[/", .close = "\\]", .shape = NodeShape::parallelogram},
    {.open = "[\\", .close = "/]", .shape = NodeShape::parallelogram},
    {.open = "[", .close = "]", .shape = NodeShape::rect},
    {.open = "(", .close = ")", .shape = NodeShape::rounded},
    {.open = "{", .close = "}", .shape = NodeShape::diamond},
}};

[[nodiscard]] bool starts_edge_at(std::string_view s, std::size_t pos) noexcept {
  const std::string_view rem = s.substr(pos);
  return rem.starts_with("--") || rem.starts_with("-.") || rem.starts_with("==") || rem.starts_with("<--") ||
         rem.starts_with("<-.") || rem.starts_with("<==") || rem.starts_with("o--") || rem.starts_with("x--");
}

/// Find matching closing delimiter starting after `open` at `content_start`, honoring quotes and nested brackets.
[[nodiscard]] std::size_t
find_closing_delim(std::string_view s, std::size_t content_start, std::string_view close) noexcept {
  auto scan = [s, content_start, close](bool honor_quotes) noexcept -> std::size_t {
    bool in_quotes = false;
    int nested = 0;
    const char open_ch = (close.back() == ']') ? '[' : ((close.back() == ')') ? '(' : '{');
    const char close_ch = close.back();
    for (std::size_t i = content_start; i < s.size(); ++i) {
      if (honor_quotes && s[i] == '"' && !is_escaped_at(s, i, content_start)) {
        in_quotes = !in_quotes;
        continue;
      }
      if (in_quotes) {
        continue;
      }
      if (nested == 0 && s.substr(i).starts_with(close)) {
        return i;
      }
      if (s[i] == open_ch) {
        ++nested;
      } else if (s[i] == close_ch && nested > 0) {
        --nested;
      }
    }
    return std::string_view::npos;
  };
  if (const std::size_t pos = scan(true); pos != std::string_view::npos) {
    return pos;
  }
  return scan(false);
}

struct ParsedNodeRef {
  std::string id{};
  std::optional<std::string> label{};
  std::optional<NodeShape> shape{};
};

void skip_spaces(std::string_view s, std::size_t& pos) noexcept {
  while (pos < s.size() && is_ascii_space(s[pos])) {
    ++pos;
  }
}

void skip_class_suffix(std::string_view s, std::size_t& pos) noexcept {
  if (pos + 3U <= s.size() && s.substr(pos, 3U) == ":::") {
    pos += 3U;
    while (pos < s.size() && (is_ascii_alnum(s[pos]) || s[pos] == '_' || s[pos] == '-')) {
      if (s[pos] == '-' && starts_edge_at(s, pos)) {
        break;
      }
      ++pos;
    }
  }
}

[[nodiscard]] std::optional<ParsedNodeRef> parse_flow_node_ref(std::string_view s, std::size_t& pos) {
  skip_spaces(s, pos);
  if (pos >= s.size() || starts_edge_at(s, pos)) {
    return std::nullopt;
  }

  const std::size_t id_start = pos;
  while (pos < s.size()) {
    const unsigned char uch = static_cast<unsigned char>(s[pos]);
    const char ch = s[pos];
    if (is_ascii_space(ch) || ch == '[' || ch == '(' || ch == '{' || ch == '&' || ch == ';' || ch == '|' || ch == '=') {
      break;
    }
    if (ch == ':' && pos + 2U < s.size() && s[pos + 1U] == ':' && s[pos + 2U] == ':') {
      break;
    }
    if (ch == '-') {
      if (starts_edge_at(s, pos) || pos + 1U >= s.size()) {
        break;
      }
      const char next = s[pos + 1U];
      if (!is_ascii_alnum(next) && next != '_' && static_cast<unsigned char>(next) < 0x80U) {
        break;
      }
    }
    if (ch == '.' && (pos + 1U >= s.size() || s[pos + 1U] == '-' || s[pos + 1U] == '.')) {
      break;
    }
    if (ch == '<' || ch == '>') {
      break;
    }
    if (uch >= 0x80U || is_ascii_alnum(ch) || ch == '_' || ch == '-' || ch == '.' || ch == '/') {
      ++pos;
      continue;
    }
    break;
  }

  if (pos == id_start) {
    return std::nullopt;
  }
  ParsedNodeRef ref{.id = std::string{s.substr(id_start, pos - id_start)}};

  if (pos < s.size() && (s[pos] == '[' || s[pos] == '(' || s[pos] == '{')) {
    for (const auto& delim : kShapeDelimiters) {
      if (!s.substr(pos).starts_with(delim.open)) {
        continue;
      }
      const std::size_t content_start = pos + delim.open.size();
      const std::size_t close_pos = find_closing_delim(s, content_start, delim.close);
      if (close_pos != std::string_view::npos) {
        ref.shape = delim.shape;
        ref.label = unquote_and_clean_label(s.substr(content_start, close_pos - content_start));
        pos = close_pos + delim.close.size();
        break;
      }
    }
  }
  skip_class_suffix(s, pos);
  return ref;
}

struct ParsedEdgeOp {
  EdgeStyle style{EdgeStyle::solid};
  ArrowHead start_arrow{ArrowHead::none};
  ArrowHead end_arrow{ArrowHead::normal};
  std::string label{};
};

[[nodiscard]] std::optional<ParsedEdgeOp> parse_flow_edge_op(std::string_view s, std::size_t& pos) {
  skip_spaces(s, pos);
  if (pos >= s.size()) {
    return std::nullopt;
  }
  const std::size_t save = pos;
  ParsedEdgeOp op{};

  // Optional start arrow / marker (`<`, `o`, `x`) only when immediately followed by `--`, `-.`, or `==`.
  if (pos + 2U < s.size() && (s.substr(pos + 1U).starts_with("--") || s.substr(pos + 1U).starts_with("-.") ||
                              s.substr(pos + 1U).starts_with("=="))) {
    if (s[pos] == '<') {
      op.start_arrow = ArrowHead::normal;
      ++pos;
    } else if (s[pos] == 'o') {
      op.start_arrow = ArrowHead::circle;
      ++pos;
    } else if (s[pos] == 'x') {
      op.start_arrow = ArrowHead::cross;
      ++pos;
    }
  }

  auto parse_pipe_label = [s, &pos, &op]() {
    std::size_t p = pos;
    skip_spaces(s, p);
    if (p < s.size() && s[p] == '|') {
      const std::size_t end_pipe = s.find('|', p + 1U);
      if (end_pipe != std::string_view::npos) {
        op.label = unquote_and_clean_label(s.substr(p + 1U, end_pipe - p - 1U));
        pos = end_pipe + 1U;
      }
    }
  };

  auto consume_end_marker = [s, &pos]() noexcept -> ArrowHead {
    if (pos < s.size()) {
      if (s[pos] == '>') {
        ++pos;
        return ArrowHead::normal;
      }
      if (s[pos] == 'o' && (pos + 1U >= s.size() || is_ascii_space(s[pos + 1U]))) {
        ++pos;
        return ArrowHead::circle;
      }
      if (s[pos] == 'x' && (pos + 1U >= s.size() || is_ascii_space(s[pos + 1U]))) {
        ++pos;
        return ArrowHead::cross;
      }
    }
    return ArrowHead::none;
  };

  // 1. Dotted/dashed edges: `-.->`, `-..->`, `-.-`, `-. label .->`, `-. label .-`
  if (s.substr(pos).starts_with("-.")) {
    op.style = EdgeStyle::dashed;
    pos += 2U;
    std::size_t scan = pos;
    while (scan < s.size() && (s[scan] == '.' || s[scan] == '-')) {
      ++scan;
    }
    if (scan < s.size() && (s[scan] == '>' || s[scan] == 'o' || s[scan] == 'x')) {
      pos = scan;
      op.end_arrow = consume_end_marker();
      parse_pipe_label();
      return op;
    }
    if (scan > pos && s[scan - 1U] == '-' && (scan >= s.size() || is_ascii_space(s[scan]) || s[scan] == '|')) {
      pos = scan;
      op.end_arrow = ArrowHead::none;
      parse_pipe_label();
      return op;
    }
    const std::size_t end_arrow_pos = s.find(".->", pos);
    const std::size_t end_open_pos = s.find(".-", pos);
    if (end_arrow_pos != std::string_view::npos &&
        (end_open_pos == std::string_view::npos || end_arrow_pos <= end_open_pos)) {
      op.label = unquote_and_clean_label(s.substr(pos, end_arrow_pos - pos));
      pos = end_arrow_pos + 3U;
      op.end_arrow = ArrowHead::normal;
      return op;
    }
    if (end_open_pos != std::string_view::npos) {
      op.label = unquote_and_clean_label(s.substr(pos, end_open_pos - pos));
      pos = end_open_pos + 2U;
      op.end_arrow = consume_end_marker();
      return op;
    }
    pos = save;
    return std::nullopt;
  }

  // 2. Thick edges: `==>`, `===>`, `===`, `== label ==>`, `== label ===`
  if (s.substr(pos).starts_with("==")) {
    op.style = EdgeStyle::thick;
    pos += 2U;
    if (pos < s.size() && (s[pos] == '=' || s[pos] == '>' || s[pos] == 'o' || s[pos] == 'x')) {
      while (pos < s.size() && s[pos] == '=') {
        ++pos;
      }
      op.end_arrow = consume_end_marker();
      parse_pipe_label();
      return op;
    }
    const std::size_t end_arrow_pos = s.find("==>", pos);
    const std::size_t end_open_pos = s.find("===", pos);
    if (end_arrow_pos != std::string_view::npos &&
        (end_open_pos == std::string_view::npos || end_arrow_pos <= end_open_pos)) {
      op.label = unquote_and_clean_label(s.substr(pos, end_arrow_pos - pos));
      pos = end_arrow_pos + 3U;
      op.end_arrow = ArrowHead::normal;
      return op;
    }
    if (end_open_pos != std::string_view::npos) {
      op.label = unquote_and_clean_label(s.substr(pos, end_open_pos - pos));
      pos = end_open_pos + 3U;
      op.end_arrow = ArrowHead::none;
      return op;
    }
    pos = save;
    return std::nullopt;
  }

  // 3. Solid edges: `-->`, `---->`, `---`, `--o`, `--x`, `-- label -->`, `-- label ---`
  if (s.substr(pos).starts_with("--")) {
    op.style = EdgeStyle::solid;
    pos += 2U;
    if (pos < s.size() && (s[pos] == '-' || s[pos] == '>' || s[pos] == 'o' || s[pos] == 'x')) {
      while (pos < s.size() && s[pos] == '-') {
        ++pos;
      }
      op.end_arrow = consume_end_marker();
      parse_pipe_label();
      return op;
    }
    const std::size_t end_arrow_pos = s.find("-->", pos);
    const std::size_t end_open_pos = s.find("---", pos);
    if (end_arrow_pos != std::string_view::npos &&
        (end_open_pos == std::string_view::npos || end_arrow_pos <= end_open_pos)) {
      op.label = unquote_and_clean_label(s.substr(pos, end_arrow_pos - pos));
      pos = end_arrow_pos + 3U;
      op.end_arrow = ArrowHead::normal;
      return op;
    }
    if (end_open_pos != std::string_view::npos) {
      op.label = unquote_and_clean_label(s.substr(pos, end_open_pos - pos));
      pos = end_open_pos + 3U;
      op.end_arrow = ArrowHead::none;
      return op;
    }
    if (op.start_arrow != ArrowHead::none) {
      op.end_arrow = ArrowHead::none;
      parse_pipe_label();
      return op;
    }
    pos = save;
    return std::nullopt;
  }

  pos = save;
  return std::nullopt;
}

[[nodiscard]] std::vector<ParsedNodeRef> parse_flow_node_group(std::string_view s, std::size_t& pos) {
  std::vector<ParsedNodeRef> group;
  if (auto first = parse_flow_node_ref(s, pos); first.has_value()) {
    group.push_back(std::move(*first));
  } else {
    return group;
  }
  while (true) {
    std::size_t p = pos;
    skip_spaces(s, p);
    if (p >= s.size() || s[p] != '&') {
      break;
    }
    ++p;
    if (auto next = parse_flow_node_ref(s, p); next.has_value()) {
      if (group.size() < kMaxFlowNodes) {
        group.push_back(std::move(*next));
      }
      pos = p;
    } else {
      break;
    }
  }
  return group;
}

void parse_subgraph_header(FlowBuilder& b, std::string_view rest) {
  rest = trim_sv(rest);
  std::string id;
  std::string title;

  if (rest.empty()) {
    id = std::format("__sg_{}", b.diagram.subgraphs.size());
  } else if (rest.front() == '"') {
    title = unquote_and_clean_label(rest);
    id = std::format("__sg_{}", b.diagram.subgraphs.size());
  } else {
    const std::size_t lb = rest.find('[');
    const std::size_t rb =
        (lb != std::string_view::npos) ? find_closing_delim(rest, lb + 1U, "]") : std::string_view::npos;
    if (lb != std::string_view::npos && rb != std::string_view::npos && lb > 0U) {
      id = std::string{trim_sv(rest.substr(0U, lb))};
      title = unquote_and_clean_label(rest.substr(lb + 1U, rb - lb - 1U));
    } else {
      id = std::string{rest};
      title = unquote_and_clean_label(rest);
    }
  }

  b.open_subgraph(std::move(id), std::move(title));
}

/// Remove implicitly created placeholder nodes that shadow a subgraph/composite-state ID
/// (e.g. `Idle --> Active` where `Active` is a `FlowSubgraph` container).
void prune_subgraph_shadow_nodes(FlowchartDiagram& diagram) {
  if (diagram.subgraphs.empty()) {
    return;
  }
  std::erase_if(diagram.nodes, [&diagram](const FlowNode& node) {
    if (node.explicit_def || !node.descriptions.empty()) {
      return false;
    }
    return std::ranges::any_of(diagram.subgraphs, [&node](const FlowSubgraph& sg) { return sg.id == node.id; });
  });
}

[[nodiscard]] MermaidDiagram parse_flowchart(std::span<const std::string_view> lines, std::string_view header_rest) {
  FlowBuilder b{};
  b.diagram.kind = DiagramKind::flowchart;
  if (const auto dir = parse_direction_token(header_rest); dir.has_value()) {
    b.diagram.direction = *dir;
  }

  for (std::size_t li = 1U; li < lines.size(); ++li) {
    for (const std::string_view stmt : split_statements(lines[li])) {
      if (stmt.empty()) {
        continue;
      }
      if (istarts_with_word(stmt, "classDef") || istarts_with_word(stmt, "class") || istarts_with_word(stmt, "style") ||
          istarts_with_word(stmt, "linkStyle") || istarts_with_word(stmt, "click") ||
          istarts_with_word(stmt, "accTitle") || istarts_with_word(stmt, "accDescr")) {
        continue;
      }
      if (iequals(stmt, "end")) {
        b.close_subgraph();
        continue;
      }
      if (istarts_with_word(stmt, "subgraph")) {
        parse_subgraph_header(b, stmt.substr(8U));
        continue;
      }
      if (istarts_with_word(stmt, "direction")) {
        if (const auto dir = parse_direction_token(stmt.substr(9U)); dir.has_value()) {
          b.set_current_direction(*dir);
        }
        continue;
      }

      std::size_t pos = 0U;
      auto lhs = parse_flow_node_group(stmt, pos);
      if (lhs.empty()) {
        continue;
      }
      for (const auto& n : lhs) {
        static_cast<void>(b.upsert_node(n.id, n.label, n.shape));
      }

      while (true) {
        auto op = parse_flow_edge_op(stmt, pos);
        if (!op.has_value()) {
          break;
        }
        auto rhs = parse_flow_node_group(stmt, pos);
        if (rhs.empty()) {
          break;
        }
        for (const auto& n : rhs) {
          static_cast<void>(b.upsert_node(n.id, n.label, n.shape));
        }
        for (const auto& src : lhs) {
          if (b.diagram.edges.size() >= kMaxFlowEdges) {
            break;
          }
          if (!b.node_index.contains(src.id) && !b.subgraph_index.contains(src.id)) {
            continue;
          }
          for (const auto& dst : rhs) {
            if (b.diagram.edges.size() >= kMaxFlowEdges) {
              break;
            }
            if (!b.node_index.contains(dst.id) && !b.subgraph_index.contains(dst.id)) {
              continue;
            }
            b.diagram.edges.push_back(FlowEdge{
                .from = src.id,
                .to = dst.id,
                .label = op->label,
                .style = op->style,
                .start_arrow = op->start_arrow,
                .end_arrow = op->end_arrow,
            });
          }
        }
        lhs = std::move(rhs);
      }
    }
  }

  prune_subgraph_shadow_nodes(b.diagram);
  if (b.diagram.nodes.empty()) {
    return MermaidDiagram{};
  }
  return MermaidDiagram{
      .kind = DiagramKind::flowchart,
      .data = std::move(b.diagram),
  };
}

// ---------------------------------------------------------------------------
// State Diagram parser (`stateDiagram` / `stateDiagram-v2`)
// ---------------------------------------------------------------------------

[[nodiscard]] MermaidDiagram parse_state_diagram(std::span<const std::string_view> lines) {
  FlowBuilder b{};
  b.diagram.kind = DiagramKind::state;
  b.diagram.direction = FlowDirection::td;

  std::unordered_map<std::string, std::string> scope_start_id{};
  std::unordered_map<std::string, std::string> scope_end_id{};
  int pseudo_counter = 0;

  auto resolve_state_endpoint =
      [&b, &scope_start_id, &scope_end_id, &pseudo_counter](std::string_view raw,
                                                            bool is_source) -> std::optional<std::string> {
    raw = trim_sv(raw);
    if (raw == "[*]") {
      const std::string scope = b.current_subgraph();
      auto& map = is_source ? scope_start_id : scope_end_id;
      if (const auto it = map.find(scope); it != map.end()) {
        return it->second;
      }
      const std::string pid =
          is_source ? std::format("__start_{}", pseudo_counter++) : std::format("__end_{}", pseudo_counter++);
      if (!b.upsert_node(pid,
                         std::string{},
                         is_source ? NodeShape::start_dot : NodeShape::end_bullseye,
                         NodeShape::rounded)
               .has_value()) {
        return std::nullopt;
      }
      map.emplace(scope, pid);
      return pid;
    }
    const std::string id{raw};
    if (b.subgraph_index.contains(id)) {
      return id;
    }
    if (!b.upsert_node(id, std::nullopt, std::nullopt, NodeShape::rounded).has_value()) {
      return std::nullopt;
    }
    return id;
  };

  for (std::size_t li = 1U; li < lines.size(); ++li) {
    const std::string_view line = trim_sv(lines[li]);
    if (line.empty()) {
      continue;
    }

    if (istarts_with_word(line, "classDef") || istarts_with_word(line, "class") || istarts_with_word(line, "style") ||
        istarts_with_word(line, "accTitle") || istarts_with_word(line, "accDescr") || line == "--") {
      continue;
    }

    if (line == "}") {
      b.close_subgraph();
      continue;
    }

    if (istarts_with_word(line, "direction")) {
      if (const auto dir = parse_direction_token(line.substr(9U)); dir.has_value()) {
        b.set_current_direction(*dir);
      }
      continue;
    }

    // Note: `note right of S : text` or multiline `note right of S ... end note`
    if (istarts_with_word(line, "note")) {
      std::string_view rest = trim_sv(line.substr(4U));
      bool on_left = false;
      if (istarts_with_word(rest, "left")) {
        on_left = true;
        rest = trim_sv(rest.substr(4U));
      } else if (istarts_with_word(rest, "right")) {
        rest = trim_sv(rest.substr(5U));
      }
      if (istarts_with_word(rest, "of")) {
        rest = trim_sv(rest.substr(2U));
      }
      const std::size_t colon = rest.find(':');
      if (colon != std::string_view::npos) {
        const std::string target{trim_sv(rest.substr(0U, colon))};
        const std::string text = unquote_and_clean_label(rest.substr(colon + 1U));
        if (!target.empty() && !text.empty() && b.diagram.notes.size() < kMaxFlowNodes) {
          b.diagram.notes.push_back(FlowNote{.target_id = target, .text = text, .on_left = on_left});
        }
      } else {
        const std::string target{trim_sv(rest)};
        std::string body;
        while (li + 1U < lines.size()) {
          ++li;
          const std::string_view nl = trim_sv(lines[li]);
          if (iequals(nl, "end note")) {
            break;
          }
          if (!body.empty()) {
            body.push_back('\n');
          }
          body.append(unquote_and_clean_label(nl));
        }
        if (!target.empty() && !body.empty() && b.diagram.notes.size() < kMaxFlowNodes) {
          b.diagram.notes.push_back(FlowNote{.target_id = target, .text = std::move(body), .on_left = on_left});
        }
      }
      continue;
    }

    // `state ...` declarations (composite `{`, `"Label" as id`, `<<choice>>`, `<<fork>>`, `<<join>>`)
    if (istarts_with_word(line, "state")) {
      std::string_view rest = trim_sv(line.substr(5U));
      const bool opens_block = !rest.empty() && rest.back() == '{';
      if (opens_block) {
        rest = trim_sv(rest.substr(0U, rest.size() - 1U));
      }

      std::string id;
      std::string label;
      NodeShape shape = NodeShape::rounded;

      if (const std::size_t st_pos = rest.find("<<"); st_pos != std::string_view::npos) {
        const std::size_t st_end = rest.find(">>", st_pos + 2U);
        const std::string_view stereotype = (st_end != std::string_view::npos)
                                                ? trim_sv(rest.substr(st_pos + 2U, st_end - st_pos - 2U))
                                                : std::string_view{};
        id = std::string{trim_sv(rest.substr(0U, st_pos))};
        if (iequals(stereotype, "choice")) {
          shape = NodeShape::diamond;
          label = "";
        } else if (iequals(stereotype, "fork") || iequals(stereotype, "join")) {
          shape = NodeShape::rect;
          label = "";
        }
        if (!id.empty()) {
          static_cast<void>(b.upsert_node(id, label, shape, NodeShape::rounded));
        }
        continue;
      }

      if (!rest.empty() && rest.front() == '"') {
        std::size_t close_q = std::string_view::npos;
        for (std::size_t qi = 1U; qi < rest.size(); ++qi) {
          if (rest[qi] == '"' && !is_escaped_at(rest, qi, 1U)) {
            close_q = qi;
            break;
          }
        }
        if (close_q != std::string_view::npos) {
          label = unquote_and_clean_label(rest.substr(0U, close_q + 1U));
          const std::string_view after = trim_sv(rest.substr(close_q + 1U));
          if (istarts_with_word(after, "as")) {
            id = std::string{trim_sv(after.substr(2U))};
          } else {
            id = label;
          }
        }
      } else {
        // Bare `state id`.
        id = std::string{trim_sv(rest)};
        label = id;
      }

      if (opens_block) {
        if (id.empty()) {
          id = std::format("__state_sg_{}", b.diagram.subgraphs.size());
        }
        std::string title = label.empty() ? id : std::move(label);
        b.open_subgraph(std::move(id), std::move(title));
      } else if (!id.empty()) {
        static_cast<void>(b.upsert_node(id, label.empty() ? id : label, NodeShape::rounded, NodeShape::rounded));
      }
      continue;
    }

    // Transition: `From --> To [: label]` or `From -> To [: label]`
    std::size_t arrow_pos = line.find("-->");
    std::size_t arrow_len = 3U;
    if (arrow_pos == std::string_view::npos) {
      arrow_pos = line.find("->");
      arrow_len = 2U;
    }
    if (arrow_pos != std::string_view::npos) {
      const std::string_view lhs_sv = trim_sv(line.substr(0U, arrow_pos));
      const std::string_view rhs_all = trim_sv(line.substr(arrow_pos + arrow_len));
      std::string label;
      std::string_view rhs_sv = rhs_all;
      if (const std::size_t colon = rhs_all.find(':'); colon != std::string_view::npos) {
        rhs_sv = trim_sv(rhs_all.substr(0U, colon));
        label = unquote_and_clean_label(rhs_all.substr(colon + 1U));
      }
      if (!lhs_sv.empty() && !rhs_sv.empty() && b.diagram.edges.size() < kMaxFlowEdges) {
        const auto from_id = resolve_state_endpoint(lhs_sv, true);
        const auto to_id = resolve_state_endpoint(rhs_sv, false);
        if (from_id.has_value() && to_id.has_value()) {
          b.diagram.edges.push_back(FlowEdge{
              .from = *from_id,
              .to = *to_id,
              .label = std::move(label),
              .style = EdgeStyle::solid,
              .start_arrow = ArrowHead::none,
              .end_arrow = ArrowHead::normal,
          });
        }
      }
      continue;
    }

    // State description: `s1 : detail text`
    if (const std::size_t colon = line.find(':'); colon != std::string_view::npos) {
      const std::string_view sid = trim_sv(line.substr(0U, colon));
      const std::string desc = unquote_and_clean_label(line.substr(colon + 1U));
      if (!sid.empty() && sid != "[*]" && !desc.empty()) {
        if (const auto idx = b.upsert_node(sid, std::nullopt, std::nullopt, NodeShape::rounded); idx.has_value()) {
          b.diagram.nodes[*idx].descriptions.push_back(desc);
        }
      }
    }
  }

  prune_subgraph_shadow_nodes(b.diagram);
  if (b.diagram.nodes.empty()) {
    return MermaidDiagram{};
  }
  return MermaidDiagram{
      .kind = DiagramKind::state,
      .data = std::move(b.diagram),
  };
}

// ---------------------------------------------------------------------------
// Sequence Diagram parser (`sequenceDiagram`)
// ---------------------------------------------------------------------------

struct SeqArrowSpec {
  std::string_view token;
  bool dashed;
  ArrowHead start_arrow;
  ArrowHead end_arrow;
};

constexpr std::array<SeqArrowSpec, 10> kSeqArrows{{
    {.token = "<<-->>", .dashed = true, .start_arrow = ArrowHead::normal, .end_arrow = ArrowHead::normal},
    {.token = "<<->>", .dashed = false, .start_arrow = ArrowHead::normal, .end_arrow = ArrowHead::normal},
    {.token = "-->>", .dashed = true, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::normal},
    {.token = "->>", .dashed = false, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::normal},
    {.token = "--x", .dashed = true, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::cross},
    {.token = "-x", .dashed = false, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::cross},
    {.token = "--)", .dashed = true, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::open},
    {.token = "-)", .dashed = false, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::open},
    {.token = "-->", .dashed = true, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::open},
    {.token = "->", .dashed = false, .start_arrow = ArrowHead::none, .end_arrow = ArrowHead::open},
}};

struct SeqArrowMatch {
  std::size_t pos{0U};
  const SeqArrowSpec* spec{nullptr};
  int priority{-1};
};

[[nodiscard]] bool is_arrow_punct(char ch) noexcept {
  return ch == '>' || ch == '<' || ch == ')' || ch == '-';
}

/// Locate the real sequence arrow in `head` without matching `-x` inside hyphenated IDs like `service-x ->> DB`.
[[nodiscard]] std::optional<SeqArrowMatch> find_seq_arrow(std::string_view head) noexcept {
  SeqArrowMatch best{};
  for (std::size_t pos = 1U; pos < head.size(); ++pos) {
    const std::string_view rem = head.substr(pos);
    const SeqArrowSpec* matched = nullptr;
    for (const auto& spec : kSeqArrows) {
      if (!rem.starts_with(spec.token)) {
        continue;
      }
      // Skip suffixes of already-visited longer arrows (e.g. `->>` inside `-->>` or `-x` inside `--x`).
      if (spec.token.starts_with('-') && (head[pos - 1U] == '-' || head[pos - 1U] == '<')) {
        continue;
      }
      if (matched == nullptr || spec.token.size() > matched->token.size()) {
        matched = &spec;
      }
    }
    if (matched == nullptr) {
      continue;
    }

    const std::string_view from_sv = trim_sv(head.substr(0U, pos));
    if (from_sv.empty()) {
      continue;
    }
    const std::size_t after_pos = pos + matched->token.size();
    std::string_view to_sv = trim_sv(head.substr(after_pos));
    if (to_sv.empty()) {
      continue;
    }
    if (to_sv.front() == '+' || to_sv.front() == '-') {
      // Reject `-x` splitting right before another arrow such as `service-x ->> DB` (`to_sv == "->> DB"`).
      if (to_sv.size() > 1U && is_arrow_punct(to_sv[1U])) {
        continue;
      }
      to_sv = trim_sv(to_sv.substr(1U));
    }
    if (to_sv.empty() || is_arrow_punct(to_sv.front())) {
      continue;
    }

    int prio = 3;
    if (matched->token == "--x") {
      prio = 2;
    } else if (matched->token == "-x") {
      const bool space_before = is_ascii_space(head[pos - 1U]);
      const bool sep_after = (after_pos < head.size()) &&
                             (is_ascii_space(head[after_pos]) || head[after_pos] == '+' || head[after_pos] == '-');
      if (space_before) {
        prio = 2;
      } else if (sep_after) {
        prio = 1;
      } else {
        prio = 0;
      }
    }

    if (best.spec == nullptr || prio > best.priority) {
      best = SeqArrowMatch{.pos = pos, .spec = matched, .priority = prio};
    }
  }
  if (best.spec == nullptr) {
    return std::nullopt;
  }
  return best;
}

[[nodiscard]] MermaidDiagram parse_sequence_diagram(std::span<const std::string_view> lines) {
  SequenceDiagram seq{};
  std::unordered_map<std::string, std::size_t> part_index{};

  auto ensure_participant = [&seq,
                             &part_index](std::string_view id_sv,
                                          std::optional<std::string> label = std::nullopt,
                                          std::optional<bool> is_actor = std::nullopt) -> std::optional<std::size_t> {
    const std::string id{trim_sv(id_sv)};
    if (const auto it = part_index.find(id); it != part_index.end()) {
      if (label.has_value() && !label->empty()) {
        seq.participants[it->second].label = std::move(*label);
      }
      if (is_actor.has_value()) {
        seq.participants[it->second].is_actor = *is_actor;
      }
      return it->second;
    }
    if (seq.participants.size() >= kMaxSeqParticipants) {
      return std::nullopt;
    }
    const std::size_t idx = seq.participants.size();
    seq.participants.push_back(SeqParticipant{
        .id = id,
        .label = (label.has_value() && !label->empty()) ? std::move(*label) : id,
        .is_actor = is_actor.value_or(false),
    });
    part_index.emplace(id, idx);
    return idx;
  };

  struct OpenActivation {
    std::size_t start_step{0U};
    std::uint32_t depth{0U};
  };
  std::unordered_map<std::size_t, std::vector<OpenActivation>> active_stacks{};
  std::vector<std::size_t> frag_stack{};
  int skipped_frag_depth = 0;
  int box_depth = 0;
  std::uint32_t msg_counter = 0U;

  auto push_activation = [&active_stacks](std::size_t pidx, std::size_t step_idx) {
    auto& st = active_stacks[pidx];
    if (st.size() >= kMaxActivationDepth) {
      return;
    }
    const auto depth = static_cast<std::uint32_t>(st.size());
    st.push_back(OpenActivation{.start_step = step_idx, .depth = depth});
  };

  auto pop_activation = [&active_stacks, &seq](std::size_t pidx, std::size_t end_step) {
    auto& st = active_stacks[pidx];
    if (st.empty()) {
      return;
    }
    const OpenActivation top = st.back();
    st.pop_back();
    if (seq.activations.size() < kMaxSeqActivations) {
      seq.activations.push_back(SeqActivation{
          .participant = pidx,
          .start_step = top.start_step,
          .end_step = std::max(end_step, top.start_step + 1U),
          .depth = top.depth,
      });
    }
  };

  for (std::size_t li = 1U; li < lines.size(); ++li) {
    const std::string_view line = trim_sv(lines[li]);
    if (line.empty()) {
      continue;
    }

    if (iequals(line, "autonumber")) {
      seq.autonumber = true;
      continue;
    }
    if (istarts_with_word(line, "title") || istarts_with_word(line, "accTitle") ||
        istarts_with_word(line, "accDescr") || istarts_with_word(line, "destroy") || istarts_with_word(line, "link") ||
        istarts_with_word(line, "links")) {
      continue;
    }

    if (istarts_with_word(line, "box")) {
      ++box_depth;
      continue;
    }

    std::string_view decl = line;
    if (istarts_with_word(decl, "create")) {
      decl = trim_sv(decl.substr(6U));
    }
    if (istarts_with_word(decl, "participant") || istarts_with_word(decl, "actor")) {
      const bool is_actor = istarts_with_word(decl, "actor");
      const std::string_view rest = trim_sv(decl.substr(is_actor ? 5U : 11U));
      std::string_view id_sv = rest;
      std::string label;
      for (std::size_t k = 0U; k + 4U <= rest.size(); ++k) {
        if (is_ascii_space(rest[k]) && iequals(rest.substr(k + 1U, 2U), "as") && is_ascii_space(rest[k + 3U])) {
          id_sv = trim_sv(rest.substr(0U, k));
          label = unquote_and_clean_label(rest.substr(k + 4U));
          break;
        }
      }
      if (!id_sv.empty()) {
        static_cast<void>(
            ensure_participant(id_sv,
                               label.empty() ? std::nullopt : std::optional<std::string>{std::move(label)},
                               is_actor));
      }
      continue;
    }

    if (istarts_with_word(line, "activate")) {
      const std::string_view id_sv = trim_sv(line.substr(8U));
      if (!id_sv.empty()) {
        if (const auto pidx = ensure_participant(id_sv); pidx.has_value()) {
          const std::size_t start = seq.steps.empty() ? 0U : (seq.steps.size() - 1U);
          push_activation(*pidx, start);
        }
      }
      continue;
    }
    if (istarts_with_word(line, "deactivate")) {
      const std::string_view id_sv = trim_sv(line.substr(10U));
      if (!id_sv.empty()) {
        if (const auto pidx = ensure_participant(id_sv); pidx.has_value()) {
          pop_activation(*pidx, seq.steps.size());
        }
      }
      continue;
    }

    auto open_fragment = [&seq, &frag_stack, &skipped_frag_depth, line](SeqFragmentKind kind, std::size_t kw_len) {
      if (skipped_frag_depth > 0 || seq.fragments.size() >= kMaxSeqFragments) {
        ++skipped_frag_depth;
        return;
      }
      const std::size_t fidx = seq.fragments.size();
      seq.fragments.push_back(SeqFragment{
          .kind = kind,
          .label = unquote_and_clean_label(line.substr(kw_len)),
          .start_step = seq.steps.size(),
          .end_step = seq.steps.size(),
          .depth = static_cast<std::uint32_t>(frag_stack.size()),
      });
      frag_stack.push_back(fidx);
    };

    if (istarts_with_word(line, "loop")) {
      open_fragment(SeqFragmentKind::loop_box, 4U);
      continue;
    }
    if (istarts_with_word(line, "alt")) {
      open_fragment(SeqFragmentKind::alt_box, 3U);
      continue;
    }
    if (istarts_with_word(line, "opt")) {
      open_fragment(SeqFragmentKind::opt_box, 3U);
      continue;
    }
    if (istarts_with_word(line, "par")) {
      open_fragment(SeqFragmentKind::par_box, 3U);
      continue;
    }
    if (istarts_with_word(line, "critical")) {
      open_fragment(SeqFragmentKind::critical_box, 8U);
      continue;
    }
    if (istarts_with_word(line, "break")) {
      open_fragment(SeqFragmentKind::break_box, 5U);
      continue;
    }
    if (istarts_with_word(line, "rect")) {
      open_fragment(SeqFragmentKind::rect_box, 4U);
      continue;
    }
    if (istarts_with_word(line, "else") || istarts_with_word(line, "and") || istarts_with_word(line, "option")) {
      if (skipped_frag_depth == 0 && !frag_stack.empty()) {
        auto& sections = seq.fragments[frag_stack.back()].sections;
        if (sections.size() < kMaxSeqSectionsPerFrag) {
          const std::size_t kw_len =
              istarts_with_word(line, "option") ? 6U : (istarts_with_word(line, "else") ? 4U : 3U);
          sections.push_back(SeqFragmentSection{
              .start_step = seq.steps.size(),
              .label = unquote_and_clean_label(line.substr(kw_len)),
          });
        }
      }
      continue;
    }
    if (iequals(line, "end")) {
      if (skipped_frag_depth > 0) {
        --skipped_frag_depth;
      } else if (!frag_stack.empty()) {
        seq.fragments[frag_stack.back()].end_step = seq.steps.size();
        frag_stack.pop_back();
      } else if (box_depth > 0) {
        --box_depth;
      }
      continue;
    }

    // Notes: `Note left of A: ...`, `Note right of A: ...`, `Note over A,B: ...`
    if (istarts_with_word(line, "note")) {
      if (seq.steps.size() >= kMaxSeqSteps) {
        continue;
      }
      std::string_view rest = trim_sv(line.substr(4U));
      SeqNotePlacement place = SeqNotePlacement::right_of;
      if (istarts_with_word(rest, "left")) {
        place = SeqNotePlacement::left_of;
        rest = trim_sv(rest.substr(4U));
        if (istarts_with_word(rest, "of")) {
          rest = trim_sv(rest.substr(2U));
        }
      } else if (istarts_with_word(rest, "right")) {
        place = SeqNotePlacement::right_of;
        rest = trim_sv(rest.substr(5U));
        if (istarts_with_word(rest, "of")) {
          rest = trim_sv(rest.substr(2U));
        }
      } else if (istarts_with_word(rest, "over")) {
        place = SeqNotePlacement::over;
        rest = trim_sv(rest.substr(4U));
      }
      if (const std::size_t colon = rest.find(':'); colon != std::string_view::npos) {
        const std::string_view targets = trim_sv(rest.substr(0U, colon));
        const std::string text = unquote_and_clean_label(rest.substr(colon + 1U));
        if (!targets.empty()) {
          std::optional<std::size_t> p0;
          std::optional<std::size_t> p1;
          if (const std::size_t comma = targets.find(','); comma != std::string_view::npos) {
            p0 = ensure_participant(targets.substr(0U, comma));
            p1 = ensure_participant(targets.substr(comma + 1U));
          } else {
            p0 = ensure_participant(targets);
            p1 = p0;
          }
          if (p0.has_value() && p1.has_value()) {
            seq.steps.push_back(SeqNote{
                .placement = place,
                .p0 = std::min(*p0, *p1),
                .p1 = std::max(*p0, *p1),
                .text = text,
            });
          }
        }
      }
      continue;
    }

    // Message line: `From <arrow> [+/-] To [: label]`
    if (seq.steps.size() >= kMaxSeqSteps) {
      continue;
    }
    const std::size_t colon = line.find(':');
    const std::string_view head = (colon != std::string_view::npos) ? trim_sv(line.substr(0U, colon)) : line;
    const std::string label =
        (colon != std::string_view::npos) ? unquote_and_clean_label(line.substr(colon + 1U)) : std::string{};

    if (const auto match = find_seq_arrow(head); match.has_value()) {
      const std::string_view from_sv = trim_sv(head.substr(0U, match->pos));
      std::string_view to_sv = trim_sv(head.substr(match->pos + match->spec->token.size()));
      bool activate_target = false;
      bool deactivate_source = false;
      if (!to_sv.empty() && to_sv.front() == '+') {
        activate_target = true;
        to_sv = trim_sv(to_sv.substr(1U));
      } else if (!to_sv.empty() && to_sv.front() == '-') {
        deactivate_source = true;
        to_sv = trim_sv(to_sv.substr(1U));
      }
      if (!from_sv.empty() && !to_sv.empty()) {
        const auto from_idx = ensure_participant(from_sv);
        const auto to_idx = ensure_participant(to_sv);
        if (from_idx.has_value() && to_idx.has_value()) {
          const std::size_t step_idx = seq.steps.size();
          const std::uint32_t num = seq.autonumber ? ++msg_counter : 0U;
          seq.steps.push_back(SeqMessage{
              .from = *from_idx,
              .to = *to_idx,
              .label = label,
              .dashed = match->spec->dashed,
              .start_arrow = match->spec->start_arrow,
              .end_arrow = match->spec->end_arrow,
              .number = num,
          });
          if (activate_target) {
            push_activation(*to_idx, step_idx);
          }
          if (deactivate_source) {
            pop_activation(*from_idx, step_idx + 1U);
          }
        }
      }
    }
  }

  for (const std::size_t fidx : frag_stack) {
    seq.fragments[fidx].end_step = seq.steps.size();
  }
  for (auto& [pidx, st] : active_stacks) {
    while (!st.empty()) {
      const OpenActivation top = st.back();
      st.pop_back();
      if (seq.activations.size() < kMaxSeqActivations) {
        seq.activations.push_back(SeqActivation{
            .participant = pidx,
            .start_step = top.start_step,
            .end_step = std::max(seq.steps.size(), top.start_step + 1U),
            .depth = top.depth,
        });
      }
    }
  }

  if (seq.participants.empty()) {
    return MermaidDiagram{};
  }
  return MermaidDiagram{
      .kind = DiagramKind::sequence,
      .data = std::move(seq),
  };
}

}  // namespace

std::string_view diagram_badge(DiagramKind kind) noexcept {
  switch (kind) {
    case DiagramKind::flowchart:
      return "mermaid · flowchart";
    case DiagramKind::sequence:
      return "mermaid · sequence";
    case DiagramKind::state:
      return "mermaid · state";
    case DiagramKind::unknown:
      break;
  }
  return "mermaid · diagram";
}

MermaidDiagram parse_mermaid(std::string_view source) {
  const std::vector<std::string_view> lines = preprocess_lines(source);
  if (lines.empty()) {
    return MermaidDiagram{};
  }

  const std::string_view header = lines[0];
  if (istarts_with_word(header, "flowchart")) {
    return parse_flowchart(lines, header.substr(9U));
  }
  if (istarts_with_word(header, "graph")) {
    return parse_flowchart(lines, header.substr(5U));
  }
  if (istarts_with_word(header, "sequenceDiagram")) {
    return parse_sequence_diagram(lines);
  }
  if (istarts_with_word(header, "stateDiagram-v2") || istarts_with_word(header, "stateDiagram")) {
    return parse_state_diagram(lines);
  }
  return MermaidDiagram{};
}

}  // namespace orangutan::vkui::mermaid
