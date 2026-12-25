#include "doc/markdown_ast.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "doc/doc_text_util.hpp"
#include "doc/markdown_ast_internal.hpp"
#include "doc/markdown_html.hpp"

namespace orangutan::vkui::md {

namespace {

constexpr int MAX_BLOCK_DEPTH = 16;

struct SplitLinesResult {
  std::vector<std::string_view> lines;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
};

[[nodiscard]] SplitLinesResult split_lines_with_ranges(std::string_view input, std::uint32_t base_offset) {
  SplitLinesResult result;
  if (input.empty()) {
    return result;
  }
  std::size_t start = 0;
  while (start <= input.size()) {
    std::size_t pos = start;
    while (pos < input.size() && input[pos] != '\n' && input[pos] != '\r') {
      ++pos;
    }
    std::size_t next_start = pos;
    if (pos < input.size()) {
      if (input[pos] == '\r' && pos + 1U < input.size() && input[pos + 1U] == '\n') {
        next_start = pos + 2U;
      } else {
        next_start = pos + 1U;
      }
    }
    result.lines.push_back(input.substr(start, pos - start));
    result.ranges.emplace_back(base_offset + static_cast<std::uint32_t>(start),
                               base_offset + static_cast<std::uint32_t>(next_start));
    if (pos >= input.size() || next_start == input.size()) {
      break;
    }
    start = next_start;
  }
  return result;
}

// ---------------------------------------------------------------------------
// Precomputed BlockNode structural hash & footnote-ref propagation
// ---------------------------------------------------------------------------

struct BlockHashAcc {
  Hash128 h{};

  void mix_u64(std::uint64_t v) noexcept {
    h.lo ^= v;
    h.lo *= 1099511628211ULL;
    h.hi ^= (v ^ 0x9E3779B97F4A7C15ULL);
    h.hi *= 0x9E3779B185EBCA87ULL;
  }

  void mix_bytes(std::string_view sv) noexcept {
    mix_u64(sv.size());
    h = fnv1a_128_update(h, sv);
  }
};

void hash_inlines(BlockHashAcc& acc, std::span<const InlineSpan> spans, bool& has_fn_ref) noexcept {
  acc.mix_u64(spans.size());
  for (const InlineSpan& sp : spans) {
    if (sp.kind == InlineKind::footnote_ref) {
      has_fn_ref = true;
    }
    acc.mix_u64(static_cast<std::uint64_t>(sp.kind));
    acc.mix_bytes(sp.text);
    acc.mix_bytes(sp.url);
  }
}

void hash_child_blocks(BlockHashAcc& acc, std::span<const BlockNode> children, bool& has_fn_ref) noexcept {
  acc.mix_u64(children.size());
  for (const BlockNode& child : children) {
    acc.mix_u64(child.content_hash);
    acc.mix_u64(child.content_hash_hi);
    if (child.has_footnote_ref) {
      has_fn_ref = true;
    }
  }
}

void finalize_block_node(BlockNode& node) noexcept {
  BlockHashAcc acc{};
  bool has_fn_ref = false;
  acc.mix_u64(node.value.index());
  std::visit(
      [&acc, &has_fn_ref](const auto& inner) noexcept {
        using T = std::decay_t<decltype(inner)>;
        if constexpr (std::is_same_v<T, Heading>) {
          acc.mix_u64(static_cast<std::uint64_t>(inner.level));
          hash_inlines(acc, inner.spans, has_fn_ref);
        } else if constexpr (std::is_same_v<T, Paragraph>) {
          hash_inlines(acc, inner.spans, has_fn_ref);
        } else if constexpr (std::is_same_v<T, CodeBlock>) {
          acc.mix_bytes(inner.language);
          acc.mix_bytes(inner.meta);
          acc.mix_bytes(inner.title);
          acc.mix_bytes(inner.code);
          acc.mix_u64(inner.closed ? 1U : 0U);
        } else if constexpr (std::is_same_v<T, Blockquote>) {
          acc.mix_u64(inner.alert.has_value() ? (static_cast<std::uint64_t>(*inner.alert) + 1U) : 0U);
          hash_child_blocks(acc, inner.blocks, has_fn_ref);
        } else if constexpr (std::is_same_v<T, List>) {
          acc.mix_u64(inner.ordered ? 1U : 0U);
          acc.mix_u64(static_cast<std::uint64_t>(inner.start_index));
          acc.mix_u64(inner.items.size());
          for (const ListItem& item : inner.items) {
            acc.mix_u64(item.checked.has_value() ? (*item.checked ? 2U : 1U) : 0U);
            hash_inlines(acc, item.spans, has_fn_ref);
            hash_child_blocks(acc, item.children, has_fn_ref);
          }
        } else if constexpr (std::is_same_v<T, Table>) {
          acc.mix_u64(inner.headers.size());
          for (const TableCell& cell : inner.headers) {
            hash_inlines(acc, cell, has_fn_ref);
          }
          for (const ColumnAlign al : inner.alignments) {
            acc.mix_u64(static_cast<std::uint64_t>(al));
          }
          acc.mix_u64(inner.rows.size());
          for (const TableRow& row : inner.rows) {
            acc.mix_u64(row.size());
            for (const TableCell& cell : row) {
              hash_inlines(acc, cell, has_fn_ref);
            }
          }
        } else if constexpr (std::is_same_v<T, ThematicBreak>) {
          acc.mix_u64(0x7468656D61746963ULL);
        } else if constexpr (std::is_same_v<T, FootnoteDef>) {
          acc.mix_bytes(inner.label);
          hash_child_blocks(acc, inner.blocks, has_fn_ref);
        } else if constexpr (std::is_same_v<T, MathBlock>) {
          acc.mix_bytes(inner.tex);
          acc.mix_u64(inner.closed ? 1U : 0U);
        } else if constexpr (std::is_same_v<T, DetailsBlock>) {
          hash_inlines(acc, inner.summary, has_fn_ref);
          acc.mix_u64(inner.default_open ? 2U : 0U);
          acc.mix_u64(inner.closed ? 1U : 0U);
          hash_child_blocks(acc, inner.blocks, has_fn_ref);
        }
      },
      node.value);
  node.content_hash = acc.h.lo;
  node.content_hash_hi = acc.h.hi;
  node.has_footnote_ref = has_fn_ref;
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
  const std::string_view trimmed = trim_hspace(meta);
  if (trimmed.empty()) {
    return {};
  }

  // Match explicit `title="..."`, `file="..."`, `path="..."`, or `filename="..."` (quoted or unquoted).
  constexpr std::array<std::string_view, 4> kKeys = {"title=", "file=", "path=", "filename="};
  for (std::size_t pos = 0U; pos < trimmed.size();) {
    while (pos < trimmed.size() && is_ascii_hspace(trimmed[pos])) {
      ++pos;
    }
    if (pos >= trimmed.size()) {
      break;
    }
    const std::size_t tok_start = pos;
    bool matched_key = false;
    for (const std::string_view key : kKeys) {
      if (trimmed.size() - pos > key.size() && iequals(trimmed.substr(pos, key.size()), key)) {
        pos += key.size();
        if (pos < trimmed.size() && (trimmed[pos] == '"' || trimmed[pos] == '\'')) {
          const char q = trimmed[pos++];
          const std::size_t vstart = pos;
          while (pos < trimmed.size() && trimmed[pos] != q) {
            ++pos;
          }
          const std::string_view val = trim_hspace(trimmed.substr(vstart, pos - vstart));
          if (!val.empty()) {
            return std::string{val};
          }
          if (pos < trimmed.size() && trimmed[pos] == q) {
            ++pos;
          }
        } else {
          const std::size_t vstart = pos;
          while (pos < trimmed.size() && !is_ascii_hspace(trimmed[pos])) {
            ++pos;
          }
          const std::string_view val = trim_hspace(trimmed.substr(vstart, pos - vstart));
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
    while (pos < trimmed.size() && !is_ascii_hspace(trimmed[pos])) {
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
  if (indent > 3U) {
    return std::nullopt;
  }
  const std::string_view trimmed = strip_indent(line, indent);
  if (trimmed.size() < 3U || (trimmed[0] != '`' && trimmed[0] != '~')) {
    return std::nullopt;
  }
  const char marker = trimmed[0];
  std::size_t len = 0;
  while (len < trimmed.size() && trimmed[len] == marker) {
    ++len;
  }
  if (len < 3U) {
    return std::nullopt;
  }
  const std::string_view info = trim_hspace(trimmed.substr(len));
  // Backtick fence info strings cannot contain backticks (prevents matching inline ```code```).
  if (marker == '`' && info.contains('`')) {
    return std::nullopt;
  }
  std::size_t lang_end = 0;
  while (lang_end < info.size() && !is_ascii_hspace(info[lang_end])) {
    ++lang_end;
  }
  const std::string_view meta = trim_hspace(info.substr(lang_end));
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
  if (indent > 3U) {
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
  if (indent > 3U) {
    return false;
  }
  const std::string_view trimmed = trim_hspace(strip_indent(line, indent));
  if (trimmed.size() < 3U) {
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
    } else if (!is_ascii_hspace(ch)) {
      return false;
    }
  }
  return count >= 3U;
}

struct HeadingMatch {
  int level{1};
  std::string_view content;
};

[[nodiscard]] std::optional<HeadingMatch> match_atx_heading(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3U) {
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
  if (level == 0U || level > 6U) {
    return std::nullopt;
  }
  if (level < trimmed.size() && !is_ascii_hspace(trimmed[level])) {
    return std::nullopt;
  }
  std::string_view content = trim_hspace(trimmed.substr(level));
  // Strip optional closing '#' sequence preceded by space.
  std::size_t end = content.size();
  while (end > 0U && content[end - 1U] == '#') {
    --end;
  }
  if (end < content.size() && (end == 0U || is_ascii_hspace(content[end - 1U]))) {
    content = trim_hspace(content.substr(0, end));
  }
  return HeadingMatch{.level = static_cast<int>(level), .content = content};
}

[[nodiscard]] bool is_blockquote_line(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3U) {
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
  if ((trimmed[0] == '-' || trimmed[0] == '*' || trimmed[0] == '+') && trimmed.size() >= 2U &&
      is_ascii_hspace(trimmed[1])) {
    std::size_t after = 1;
    std::size_t extra_spaces = 0;
    while (after < trimmed.size() && is_ascii_hspace(trimmed[after])) {
      extra_spaces += (trimmed[after] == '\t') ? 4U : 1U;
      ++after;
    }
    return ListMarker{
        .ordered = false,
        .number = 1,
        .indent = indent,
        .content_indent = indent + 1U + std::min<std::size_t>(extra_spaces, 4U),
        .rest = trimmed.substr(after),
    };
  }

  std::size_t digits = 0;
  while (digits < trimmed.size() && digits < 9U && is_ascii_digit(trimmed[digits])) {
    ++digits;
  }
  if (digits > 0U && digits + 1U < trimmed.size() && (trimmed[digits] == '.' || trimmed[digits] == ')') &&
      is_ascii_hspace(trimmed[digits + 1U])) {
    int num = 1;
    const auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + digits, num);
    if (ec != std::errc{} || ptr != trimmed.data() + digits) {
      num = 1;
    }
    std::size_t after = digits + 1U;
    std::size_t extra_spaces = 0;
    while (after < trimmed.size() && is_ascii_hspace(trimmed[after])) {
      extra_spaces += (trimmed[after] == '\t') ? 4U : 1U;
      ++after;
    }
    return ListMarker{
        .ordered = true,
        .number = num,
        .indent = indent,
        .content_indent = indent + digits + 1U + std::min<std::size_t>(extra_spaces, 4U),
        .rest = trimmed.substr(after),
    };
  }
  return std::nullopt;
}

[[nodiscard]] std::vector<std::string> split_table_cells(std::string_view line) {
  std::string_view s = trim_hspace(line);
  if (!s.empty() && s.front() == '|') {
    s.remove_prefix(1);
  }
  if (!s.empty() && s.back() == '|') {
    std::size_t backslashes = 0;
    std::size_t k = s.size() - 1U;
    while (k > 0U && s[k - 1U] == '\\') {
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
    if (s[i] == '\\' && i + 1U < s.size()) {
      if (s[i + 1U] == '\\') {
        // Consume escaped backslash pairs so `\\|` terminates the cell instead of escaping `|`.
        current.append("\\\\");
        i += 2U;
        continue;
      }
      if (s[i + 1U] == '|') {
        current.push_back('|');
        i += 2U;
        continue;
      }
      if (s[i + 1U] == '(') {
        const std::size_t close = find_closing_paren_math(s, i + 2U);
        if (close != std::string_view::npos) {
          current.append(s.substr(i, close + 2U - i));
          i = close + 2U;
          continue;
        }
      }
    }
    if (s[i] == '`') {
      const std::size_t end = skip_backtick_span(s, i);
      current.append(s.substr(i, end - i));
      i = end;
      continue;
    }
    if (s[i] == '$') {
      if (i + 1U < s.size() && s[i + 1U] == '$') {
        const std::size_t close = find_closing_double_dollar(s, i + 2U);
        if (close != std::string_view::npos) {
          current.append(s.substr(i, close + 2U - i));
          i = close + 2U;
          continue;
        }
      } else {
        const std::size_t close = find_closing_inline_dollar(s, i);
        if (close != std::string_view::npos) {
          current.append(s.substr(i, close + 1U - i));
          i = close + 1U;
          continue;
        }
      }
    }
    if (s[i] == '|') {
      cells.emplace_back(trim_hspace(current));
      current.clear();
      ++i;
      continue;
    }
    current.push_back(s[i]);
    ++i;
  }
  cells.emplace_back(trim_hspace(current));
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
    const std::string_view cell = trim_hspace(raw);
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
    if (!std::ranges::all_of(cell.substr(start, end - start), [](char ch) { return ch == '-'; })) {
      return std::nullopt;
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

[[nodiscard]] std::optional<int> match_setext_underline(std::string_view line) noexcept {
  const std::size_t lead = count_leading_spaces(line);
  if (lead > 3U || lead >= line.size()) {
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
  if (pos - lead < 3U) {
    return std::nullopt;
  }
  if (!is_blank_line(line.substr(pos))) {
    return std::nullopt;
  }
  return marker == '=' ? 1 : 2;
}

[[nodiscard]] std::optional<AlertKind> match_alert_marker(std::string_view line) noexcept {
  const std::string_view trimmed = trim_hspace(line);
  if (trimmed.size() < 6U || !trimmed.starts_with("[!") || trimmed.back() != ']') {
    return std::nullopt;
  }
  const std::string_view tag = trimmed.substr(2U, trimmed.size() - 3U);
  if (iequals(tag, "NOTE")) {
    return AlertKind::note;
  }
  if (iequals(tag, "TIP")) {
    return AlertKind::tip;
  }
  if (iequals(tag, "IMPORTANT")) {
    return AlertKind::important;
  }
  if (iequals(tag, "WARNING")) {
    return AlertKind::warning;
  }
  if (iequals(tag, "CAUTION")) {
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
  if (lead > 3U || lead + 4U >= line.size() || line[lead] != '[' || line[lead + 1U] != '^') {
    return std::nullopt;
  }
  std::size_t pos = lead + 2U;
  while (pos < line.size() && line[pos] != ']' && line[pos] != '[' && !is_ascii_hspace(line[pos])) {
    ++pos;
  }
  if (pos == lead + 2U || pos + 1U >= line.size() || line[pos] != ']' || line[pos + 1U] != ':') {
    return std::nullopt;
  }
  std::size_t rest_pos = pos + 2U;
  if (rest_pos < line.size() && is_ascii_hspace(line[rest_pos])) {
    ++rest_pos;
  }
  return FootnoteDefMatch{
      .label = std::string{line.substr(lead + 2U, pos - (lead + 2U))},
      .rest = line.substr(rest_pos),
  };
}

[[nodiscard]] bool is_all_blank_from(std::span<const std::string_view> lines, std::size_t idx) noexcept {
  return idx >= lines.size() || std::ranges::all_of(lines.subspan(idx), is_blank_line);
}

struct MathBlockOpen {
  bool is_bracket{false};
  bool single_line{false};
  std::string_view first_body;
};

[[nodiscard]] std::optional<MathBlockOpen> match_math_block_open(std::string_view line) noexcept {
  const std::size_t indent = count_leading_spaces(line);
  if (indent > 3U) {
    return std::nullopt;
  }
  const std::string_view trimmed = strip_indent(line, indent);
  if (trimmed.starts_with("$$") && (trimmed.size() == 2U || trimmed[2] != '$')) {
    const std::string_view after = trimmed.substr(2U);
    const std::size_t close = find_closing_double_dollar(after, 0U);
    if (close != std::string_view::npos) {
      if (!is_blank_line(after.substr(close + 2U))) {
        return std::nullopt;
      }
      return MathBlockOpen{
          .is_bracket = false,
          .single_line = true,
          .first_body = trim_hspace(after.substr(0, close)),
      };
    }
    return MathBlockOpen{
        .is_bracket = false,
        .single_line = false,
        .first_body = trim_hspace(after),
    };
  }
  if (trimmed.starts_with("\\[")) {
    const std::string_view after = trimmed.substr(2U);
    const std::size_t close = find_closing_bracket_math(after, 0U);
    if (close != std::string_view::npos) {
      if (!is_blank_line(after.substr(close + 2U))) {
        return std::nullopt;
      }
      return MathBlockOpen{
          .is_bracket = true,
          .single_line = true,
          .first_body = trim_hspace(after.substr(0, close)),
      };
    }
    return MathBlockOpen{
        .is_bracket = true,
        .single_line = false,
        .first_body = trim_hspace(after),
    };
  }
  return std::nullopt;
}

[[nodiscard]] bool starts_non_paragraph_block(std::span<const std::string_view> lines, std::size_t idx) {
  const std::string_view line = lines[idx];
  if (is_blank_line(line) || is_thematic_break(line) || is_html_hr_line(line) || is_pure_html_wrapper_line(line) ||
      match_details_open(line).has_value() || is_details_close_line(line) || match_atx_heading(line).has_value() ||
      match_fence_open(line).has_value() || match_math_block_open(line).has_value() || is_blockquote_line(line) ||
      match_footnote_def(line).has_value()) {
    return true;
  }
  if (std::size_t probe = idx; try_skip_html_banner_block(lines, probe)) {
    return true;
  }
  if (const auto lm = match_list_marker(line); lm.has_value() && lm->indent <= 3U) {
    return true;
  }
  if (idx + 1U < lines.size() && line.contains('|')) {
    if (const auto aligns = parse_table_delimiter(lines[idx + 1U]); aligns.has_value()) {
      if (split_table_cells(line).size() == aligns->size()) {
        return true;
      }
    }
  }
  return false;
}

struct DetailsScanner {
  std::vector<std::string_view> inner_lines;
  std::string_view trailing_after_close{};
  std::optional<std::pair<char, std::size_t>> open_fence{};
  int nested{1};
  bool closed{false};
  bool in_html_comment{false};

  bool consume_line(std::string_view sv, bool is_full_line) {
    if (sv.empty()) {
      if (is_full_line) {
        inner_lines.push_back(sv);
      }
      return false;
    }

    std::size_t cur = 0U;
    if (in_html_comment) {
      const std::size_t close_comment = sv.find("-->");
      if (close_comment == std::string_view::npos) {
        inner_lines.push_back(sv);
        return false;
      }
      in_html_comment = false;
      cur = close_comment + 3U;
    } else if (open_fence.has_value()) {
      if (is_full_line && match_fence_close(sv, open_fence->first, open_fence->second)) {
        open_fence.reset();
      }
      inner_lines.push_back(sv);
      return false;
    } else if (is_full_line) {
      if (const auto fo = match_fence_open(sv); fo.has_value()) {
        open_fence = std::pair{fo->marker, fo->length};
        inner_lines.push_back(sv);
        return false;
      }
    }

    while (cur < sv.size()) {
      if (sv[cur] == '`') {
        cur = skip_backtick_span(sv, cur);
        continue;
      }
      if (sv[cur] == '<') {
        if (sv.substr(cur).starts_with("<!--")) {
          if (const auto cend = match_html_comment(sv, cur); cend.has_value()) {
            cur = *cend;
            continue;
          }
          in_html_comment = true;
          break;
        }
        if (const auto tag = match_html_tag(sv, cur); tag.has_value() && tag->name == "details") {
          if (tag->closing) {
            --nested;
            if (nested == 0) {
              const std::string_view before = trim_hspace(sv.substr(0U, cur));
              if (!before.empty()) {
                inner_lines.push_back(before);
              }
              trailing_after_close = trim_hspace(sv.substr(tag->end));
              closed = true;
              return true;
            }
          } else if (!tag->self_closing) {
            ++nested;
          }
          cur = tag->end;
          continue;
        }
      }
      ++cur;
    }
    inner_lines.push_back(sv);
    return false;
  }
};

struct ParseBlocksResult {
  std::vector<BlockNode> blocks;
  std::optional<std::uint32_t> unclosed_html_comment_offset{};
};

[[nodiscard]] ParseBlocksResult parse_blocks(std::span<const std::string_view> lines,
                                             std::span<const std::pair<std::uint32_t, std::uint32_t>> ranges,
                                             int depth,
                                             bool streaming_tail);

[[nodiscard]] ListItem parse_list_item(std::span<const std::string_view> item_lines, int depth, bool streaming_tail) {
  ListItem item;
  if (item_lines.empty()) {
    return item;
  }

  std::string_view first = item_lines[0];
  if (first.size() >= 3U && first[0] == '[' && (first[1] == ' ' || first[1] == 'x' || first[1] == 'X') &&
      first[2] == ']' && (first.size() == 3U || is_ascii_hspace(first[3]))) {
    item.checked = (first[1] == 'x' || first[1] == 'X');
    first.remove_prefix(3);
    if (!first.empty() && is_ascii_hspace(first.front())) {
      first.remove_prefix(1);
    }
  }

  if (item_lines.size() == 1U) {
    item.spans = parse_inlines_opts(first, streaming_tail);
    return item;
  }

  std::string lead_text(first);
  std::size_t child_start = 1U;
  while (child_start < item_lines.size()) {
    const std::string_view ln = item_lines[child_start];
    if (is_blank_line(ln) || is_thematic_break(ln) || is_html_hr_line(ln) || match_details_open(ln).has_value() ||
        match_atx_heading(ln).has_value() || match_fence_open(ln).has_value() ||
        match_math_block_open(ln).has_value() || is_blockquote_line(ln) || match_list_marker(ln).has_value()) {
      break;
    }
    if (child_start + 1U < item_lines.size() && ln.contains('|')) {
      if (const auto aligns = parse_table_delimiter(item_lines[child_start + 1U]);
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
    item.children = parse_blocks(item_lines.subspan(child_start), {}, depth + 1, streaming_tail).blocks;
  }
  return item;
}

[[nodiscard]] ParseBlocksResult parse_blocks(std::span<const std::string_view> lines,
                                             std::span<const std::pair<std::uint32_t, std::uint32_t>> ranges,
                                             int depth,
                                             bool streaming_tail) {
  ParseBlocksResult result;
  std::size_t i = 0;

  const auto emit_block =
      [&blocks = result.blocks, ranges, depth](BlockVariant val, std::size_t start_line, std::size_t end_line_excl) {
        BlockNode node{.value = std::move(val)};
        if (depth == 0 && start_line < ranges.size() && end_line_excl > start_line && end_line_excl <= ranges.size()) {
          node.source_begin = ranges[start_line].first;
          node.source_end = ranges[end_line_excl - 1U].second;
        }
        finalize_block_node(node);
        blocks.push_back(std::move(node));
      };

  while (i < lines.size()) {
    if (is_blank_line(lines[i])) {
      ++i;
      continue;
    }

    const std::size_t block_start = i;

    // HTML comments, pure hero/badge <img> blocks, <hr>, and structural wrapper lines.
    if (try_skip_html_comment_block(lines, i)) {
      continue;
    }
    if (depth == 0 && !result.unclosed_html_comment_offset.has_value() && i < ranges.size() &&
        is_unclosed_html_comment_start(lines[i])) {
      result.unclosed_html_comment_offset = ranges[i].first;
    }
    if (try_skip_html_banner_block(lines, i)) {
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
        DetailsScanner scanner;
        std::size_t closing_line = block_start;
        ++i;
        if (!dopen->remainder.empty()) {
          scanner.consume_line(dopen->remainder, false);
        }
        while (!scanner.closed && i < lines.size()) {
          closing_line = i;
          scanner.consume_line(lines[i], true);
          ++i;
        }

        // Extract optional leading <summary>...</summary> from inner_lines.
        std::vector<InlineSpan> summary_spans;
        std::vector<std::string_view> body_lines;
        bool found_summary = false;
        std::string summary_raw;

        for (std::size_t li = 0U; li < scanner.inner_lines.size(); ++li) {
          const std::string_view ln = scanner.inner_lines[li];
          if (!found_summary) {
            if (is_blank_line(ln)) {
              continue;
            }
            const std::string_view tr = trim_hspace(ln);
            if (const auto stag = match_html_tag(tr, 0U);
                stag.has_value() && !stag->closing && !stag->self_closing && stag->name == "summary") {
              const std::string_view after = tr.substr(stag->end);
              if (const auto cspan = find_matching_html_close(after, 0U, "summary"); cspan.has_value()) {
                summary_raw = std::string(trim_hspace(after.substr(0U, cspan->start)));
                found_summary = true;
                const std::string_view tail = trim_hspace(after.substr(cspan->end));
                if (!tail.empty()) {
                  body_lines.push_back(tail);
                }
                continue;
              }
              // Look ahead for `</summary>` before any blank line or fenced code block; without one,
              // keep `<summary>` to its opening line so an unclosed tag never swallows the body.
              std::optional<std::pair<std::size_t, HtmlCloseSpan>> close_line;
              for (std::size_t k = li + 1U; k < scanner.inner_lines.size(); ++k) {
                if (is_blank_line(scanner.inner_lines[k]) || match_fence_open(scanner.inner_lines[k]).has_value()) {
                  break;
                }
                if (const auto cspan = find_matching_html_close(scanner.inner_lines[k], 0U, "summary");
                    cspan.has_value()) {
                  close_line = std::pair{k, *cspan};
                  break;
                }
              }
              summary_raw = std::string(trim_hspace(after));
              found_summary = true;
              if (close_line.has_value()) {
                const auto [end_li, cspan] = *close_line;
                for (std::size_t k = li + 1U; k < end_li; ++k) {
                  const std::string_view piece = trim_hspace(scanner.inner_lines[k]);
                  if (!piece.empty()) {
                    if (!summary_raw.empty()) {
                      summary_raw.push_back(' ');
                    }
                    summary_raw.append(piece);
                  }
                }
                const std::string_view pre = trim_hspace(scanner.inner_lines[end_li].substr(0U, cspan.start));
                if (!pre.empty()) {
                  if (!summary_raw.empty()) {
                    summary_raw.push_back(' ');
                  }
                  summary_raw.append(pre);
                }
                const std::string_view tail = trim_hspace(scanner.inner_lines[end_li].substr(cspan.end));
                if (!tail.empty()) {
                  body_lines.push_back(tail);
                }
                li = end_li;
              }
              continue;
            }
            found_summary = true;
            body_lines.push_back(ln);
          } else {
            body_lines.push_back(ln);
          }
        }

        const bool has_trailing = !scanner.trailing_after_close.empty();
        const bool is_final = streaming_tail && !has_trailing && is_all_blank_from(lines, i);
        if (!summary_raw.empty()) {
          summary_spans = parse_inlines_opts(summary_raw, is_final && body_lines.empty());
        }
        std::vector<BlockNode> body_blocks = parse_blocks(body_lines, {}, depth + 1, is_final).blocks;

        if (scanner.closed && body_blocks.empty()) {
          if (!is_whitespace_only_spans(summary_spans)) {
            emit_block(Paragraph{.spans = std::move(summary_spans)}, block_start, i);
          }
        } else {
          if (is_whitespace_only_spans(summary_spans)) {
            summary_spans = {InlineSpan{.kind = InlineKind::text, .text = "Details", .url = {}}};
          }
          emit_block(
              DetailsBlock{
                  .summary = std::move(summary_spans),
                  .blocks = std::move(body_blocks),
                  .default_open = dopen->default_open,
                  .closed = scanner.closed,
              },
              block_start,
              i);
        }
        if (has_trailing) {
          const bool tail_is_final = streaming_tail && is_all_blank_from(lines, i);
          std::vector<InlineSpan> tail_spans = parse_inlines_opts(scanner.trailing_after_close, tail_is_final);
          if (!is_whitespace_only_spans(tail_spans)) {
            emit_block(Paragraph{.spans = std::move(tail_spans)}, closing_line, i);
          }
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
      if (iequals(fence->language, "math")) {
        emit_block(MathBlock{.tex = std::string(trim_hspace(code)), .closed = closed}, block_start, i);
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
            mopen->is_bracket ? find_closing_bracket_math(cur, 0U) : find_closing_double_dollar(cur, 0U);
        if (close_pos != std::string_view::npos) {
          const std::string_view prefix = trim_hspace(cur.substr(0, close_pos));
          if (!prefix.empty()) {
            if (!tex.empty()) {
              tex.push_back('\n');
            }
            tex.append(prefix);
          }
          trailing_suffix = trim_hspace(cur.substr(close_pos + 2U));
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

    // Thematic break (checked before unordered list markers like "---" / "***").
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
            if (look < lines.size() && (count_leading_spaces(lines[look]) >= 2U || lines[look].starts_with('\t'))) {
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
          if (const std::size_t sp = count_leading_spaces(lines[i]); sp >= 2U) {
            fn_lines.push_back(strip_indent(lines[i], std::min<std::size_t>(sp, 4U)));
            ++i;
            continue;
          }
          break;
        }
        const bool is_final = streaming_tail && is_all_blank_from(lines, i);
        emit_block(FootnoteDef{.label = fn->label, .blocks = parse_blocks(fn_lines, {}, depth + 1, is_final).blocks},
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
      emit_block(Blockquote{.alert = alert, .blocks = parse_blocks(quoted, {}, depth + 1, is_final).blocks},
                 block_start,
                 i);
      continue;
    }

    // GFM Table (header row + delimiter row + optional body rows).
    if (i + 1U < lines.size() && lines[i].contains('|')) {
      if (const auto aligns = parse_table_delimiter(lines[i + 1U]); aligns.has_value()) {
        const std::vector<std::string> header_strs = split_table_cells(lines[i]);
        if (header_strs.size() == aligns->size()) {
          Table table;
          table.alignments = *aligns;
          table.headers.reserve(header_strs.size());
          for (const std::string& cell : header_strs) {
            table.headers.push_back(parse_inlines(cell));
          }
          i += 2U;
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
            const bool is_last_row = is_final && (r + 1U == raw_rows.size());
            std::size_t last_nonempty_col = col_count;
            if (is_last_row) {
              for (std::size_t c = std::min(col_count, row_strs.size()); c > 0U; --c) {
                if (!row_strs[c - 1U].empty()) {
                  last_nonempty_col = c - 1U;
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
          first_marker.has_value() && first_marker->indent <= 3U) {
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
          std::optional<std::pair<char, std::size_t>> open_fence;
          ++i;

          while (i < lines.size()) {
            if (is_blank_line(lines[i])) {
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
              const bool indented_continuation = (next_indent >= content_indent) ||
                                                 (!open_fence.has_value() && next_lm.has_value() &&
                                                  next_lm->indent >= nest_indent && !is_thematic_break(lines[look]));
              if (indented_continuation) {
                while (i < look) {
                  item_lines.emplace_back();
                  ++i;
                }
                continue;
              }
              i = look;
              break;
            }

            const std::size_t line_indent = count_leading_spaces(lines[i]);
            if (open_fence.has_value()) {
              if (line_indent < content_indent) {
                break;
              }
              const std::string_view stripped = strip_indent(lines[i], content_indent);
              if (match_fence_close(stripped, open_fence->first, open_fence->second)) {
                open_fence.reset();
              }
              item_lines.push_back(stripped);
              ++i;
              continue;
            }

            if (is_thematic_break(lines[i])) {
              break;
            }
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
              const std::string_view stripped = strip_indent(lines[i], content_indent);
              if (const auto fo = match_fence_open(stripped); fo.has_value()) {
                open_fence = std::pair{fo->marker, fo->length};
              }
              item_lines.push_back(stripped);
              ++i;
              continue;
            }
            // Lazy continuation line: stop before any block-starting construct (tables, <details>, headings, etc.).
            if (starts_non_paragraph_block(lines, i) || item_lines.empty() || is_blank_line(item_lines.back())) {
              break;
            }
            item_lines.push_back(trim_hspace(lines[i]));
            ++i;
          }

          collected_items.push_back(std::move(item_lines));
        }

        const bool is_final_list = streaming_tail && is_all_blank_from(lines, i);
        list.items.reserve(collected_items.size());
        for (std::size_t k = 0; k < collected_items.size(); ++k) {
          const bool item_tail = is_final_list && (k + 1U == collected_items.size());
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
      para_text.append(trim_leading_hspace(lines[i]));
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

  return result;
}

void append_blocks_plain_text(std::span<const BlockNode> blocks, std::string& out) {
  for (std::size_t idx = 0; idx < blocks.size(); ++idx) {
    if (idx > 0U && !out.empty() && out.back() != '\n') {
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
              if (li > 0U && !out.empty() && out.back() != '\n') {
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
              if (c > 0U) {
                out.push_back('\t');
              }
              out.append(plain_text(node.headers[c]));
            }
            for (const TableRow& row : node.rows) {
              out.push_back('\n');
              for (std::size_t c = 0; c < row.size(); ++c) {
                if (c > 0U) {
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

struct IncrementalPlan {
  bool unchanged{false};
  std::size_t keep_count{0};
  std::uint32_t reparse_offset{0};
  std::uint64_t new_hash{0};
};

[[nodiscard]] std::optional<IncrementalPlan>
plan_incremental_reparse(const Document& previous, std::string_view markdown, ParseOptions options) noexcept {
  if (previous.blocks.size() < 3U || markdown.size() < previous.source_size) {
    return std::nullopt;
  }
  if (fnv1a_64(markdown.substr(0, previous.source_size)) != previous.source_hash) {
    return std::nullopt;
  }
  if (markdown.size() == previous.source_size && previous.streaming == options.streaming) {
    return IncrementalPlan{.unchanged = true, .new_hash = previous.source_hash};
  }

  const std::uint64_t new_hash = fnv1a_64_update(previous.source_hash, markdown.substr(previous.source_size));

  // Keep every top-level block strictly before the second-to-last block so setext underlines,
  // table delimiters, list continuations, and streaming-tail closing always match full parse.
  std::size_t keep_count = previous.blocks.size() - 2U;
  while (keep_count > 0U && previous.blocks[keep_count].source_begin < previous.blocks[keep_count - 1U].source_end) {
    --keep_count;
  }

  // If an earlier kept block began an unclosed `<!--` and the newly appended bytes introduce `-->`
  // (including a `-->` split across the chunk boundary), rewind to that comment so full-parse equivalence holds.
  if (previous.unclosed_html_comment_offset.has_value()) {
    const std::size_t probe_start = (previous.source_size >= 2U) ? (previous.source_size - 2U) : 0U;
    if (markdown.substr(probe_start).contains("-->")) {
      const std::uint32_t comment_off = *previous.unclosed_html_comment_offset;
      while (keep_count > 0U && previous.blocks[keep_count - 1U].source_end > comment_off) {
        --keep_count;
      }
      if (keep_count == 0U || previous.blocks[keep_count].source_begin > comment_off) {
        return std::nullopt;
      }
    }
  }

  if (keep_count == 0U) {
    return std::nullopt;
  }
  const std::uint32_t reparse_offset = previous.blocks[keep_count].source_begin;
  if (reparse_offset == 0U || reparse_offset > markdown.size()) {
    return std::nullopt;
  }
  if (markdown[reparse_offset - 1U] != '\n' && markdown[reparse_offset - 1U] != '\r') {
    return std::nullopt;
  }
  return IncrementalPlan{
      .unchanged = false,
      .keep_count = keep_count,
      .reparse_offset = reparse_offset,
      .new_hash = new_hash,
  };
}

}  // namespace

Document parse(std::string_view markdown, ParseOptions options) {
  Document doc;
  doc.source_hash = fnv1a_64(markdown);
  doc.source_size = markdown.size();
  doc.streaming = options.streaming;
  const auto [lines, ranges] = split_lines_with_ranges(markdown, 0U);
  ParseBlocksResult parsed = parse_blocks(lines, ranges, 0, options.streaming);
  doc.blocks = std::move(parsed.blocks);
  doc.unclosed_html_comment_offset = parsed.unclosed_html_comment_offset;
  return doc;
}

Document parse_appended(const Document& previous, std::string_view markdown, ParseOptions options) {
  const auto plan = plan_incremental_reparse(previous, markdown, options);
  if (!plan.has_value()) {
    return parse(markdown, options);
  }
  if (plan->unchanged) {
    return previous;
  }

  Document doc;
  doc.source_hash = plan->new_hash;
  doc.source_size = markdown.size();
  doc.streaming = options.streaming;
  doc.blocks.reserve(previous.blocks.size() + 2U);
  for (std::size_t k = 0; k < plan->keep_count; ++k) {
    doc.blocks.push_back(previous.blocks[k]);
  }

  const auto [tail_lines, tail_ranges] =
      split_lines_with_ranges(markdown.substr(plan->reparse_offset), plan->reparse_offset);
  ParseBlocksResult tail = parse_blocks(tail_lines, tail_ranges, 0, options.streaming);
  for (BlockNode& b : tail.blocks) {
    doc.blocks.push_back(std::move(b));
  }
  if (previous.unclosed_html_comment_offset.has_value() &&
      *previous.unclosed_html_comment_offset < plan->reparse_offset) {
    doc.unclosed_html_comment_offset = previous.unclosed_html_comment_offset;
  } else {
    doc.unclosed_html_comment_offset = tail.unclosed_html_comment_offset;
  }
  return doc;
}

Document parse_appended(Document&& previous, std::string_view markdown, ParseOptions options) {
  const auto plan = plan_incremental_reparse(previous, markdown, options);
  if (!plan.has_value()) {
    return parse(markdown, options);
  }
  if (plan->unchanged) {
    return std::move(previous);
  }

  previous.blocks.erase(previous.blocks.begin() + static_cast<std::ptrdiff_t>(plan->keep_count), previous.blocks.end());
  previous.source_hash = plan->new_hash;
  previous.source_size = markdown.size();
  previous.streaming = options.streaming;

  const auto [tail_lines, tail_ranges] =
      split_lines_with_ranges(markdown.substr(plan->reparse_offset), plan->reparse_offset);
  ParseBlocksResult tail = parse_blocks(tail_lines, tail_ranges, 0, options.streaming);
  previous.blocks.reserve(previous.blocks.size() + tail.blocks.size());
  for (BlockNode& b : tail.blocks) {
    previous.blocks.push_back(std::move(b));
  }
  if (!previous.unclosed_html_comment_offset.has_value() ||
      *previous.unclosed_html_comment_offset >= plan->reparse_offset) {
    previous.unclosed_html_comment_offset = tail.unclosed_html_comment_offset;
  }
  return std::move(previous);
}

std::string plain_text(const Document& doc) {
  std::string out;
  append_blocks_plain_text(doc.blocks, out);
  return out;
}

}  // namespace orangutan::vkui::md
