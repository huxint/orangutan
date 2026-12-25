#include "doc/markdown_layout_internal.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doc/doc_text_util.hpp"

namespace orangutan::vkui::md {
namespace {

enum class SmartCellKind : std::uint8_t {
  none = 0,
  status_good,
  status_info,
  status_warn,
  status_bad,
  delta_pos,
  delta_neg,
  pct_bar,
};

struct SmartCellMatch {
  SmartCellKind kind{SmartCellKind::none};
  float pct_fraction{0.0F};
};

[[nodiscard]] bool is_plain_single_cell(const TableCell& cell) noexcept {
  return !cell.empty() && std::ranges::all_of(cell, [](const InlineSpan& sp) noexcept {
    return sp.kind == InlineKind::text || sp.kind == InlineKind::bold;
  });
}

[[nodiscard]] bool looks_numeric_cell(std::string_view sv) noexcept {
  sv = trim_sv(sv);
  if (sv.empty()) {
    return false;
  }
  // Optional leading sign, currency symbol, or tilde.
  if (sv.front() == '+' || sv.front() == '-' || sv.front() == '$' || sv.front() == '~') {
    sv.remove_prefix(1U);
  }
  if (sv.empty() || !is_ascii_digit(sv.front())) {
    return false;
  }
  std::size_t i = 0U;
  while (i < sv.size() &&
         (is_ascii_digit(sv[i]) || sv[i] == '.' || sv[i] == ',' || sv[i] == ':' || sv[i] == '/' || sv[i] == '_')) {
    ++i;
  }
  const std::string_view suffix = sv.substr(i);
  if (suffix.empty()) {
    return true;
  }
  if (suffix.size() > 3U) {
    return false;
  }
  return std::ranges::all_of(suffix, [](char c) noexcept { return c == '%' || is_ascii_alpha(c); });
}

[[nodiscard]] std::optional<float> parse_unsigned_pct(std::string_view raw) noexcept {
  const std::string_view sv = trim_sv(raw);
  if (sv.size() < 2U || sv.back() != '%' || sv.front() == '+' || sv.front() == '-') {
    return std::nullopt;
  }
  const std::string_view num = sv.substr(0U, sv.size() - 1U);
  double val = 0.0;
  const auto [ptr, ec] = std::from_chars(num.data(), num.data() + num.size(), val);
  if (ec != std::errc{} || ptr != num.data() + num.size() || !std::isfinite(val) || val < 0.0 || val > 100.0) {
    return std::nullopt;
  }
  return static_cast<float>(val / 100.0);
}

[[nodiscard]] SmartCellMatch classify_smart_table_cell(std::string_view raw, bool allow_pct_bar) noexcept {
  const std::string_view sv = trim_sv(raw);
  if (sv.empty() || sv.size() > 32U) {
    return {};
  }

  constexpr std::array<std::string_view, 14> kGood = {"ready",
                                                      "pass",
                                                      "passed",
                                                      "done",
                                                      "verified",
                                                      "active",
                                                      "ok",
                                                      "green",
                                                      "merged",
                                                      "online",
                                                      "就绪",
                                                      "通过",
                                                      "已完成",
                                                      "已验证"};
  constexpr std::array<std::string_view, 7> kInfo =
      {"running", "in progress", "building", "streaming", "beta", "进行中", "运行中"};
  constexpr std::array<std::string_view, 10> kWarn =
      {"pending", "waiting", "warn", "warning", "review", "draft", "partial", "待确认", "等待中", "警告"};
  constexpr std::array<std::string_view, 10> kBad =
      {"fail", "failed", "error", "blocked", "denied", "critical", "offline", "失败", "错误", "已阻止"};
  const auto matches_any = [sv](std::span<const std::string_view> list) noexcept {
    return std::ranges::any_of(list, [sv](std::string_view word) noexcept { return iequals(sv, word); });
  };
  if (matches_any(kGood)) {
    return {.kind = SmartCellKind::status_good};
  }
  if (matches_any(kInfo)) {
    return {.kind = SmartCellKind::status_info};
  }
  if (matches_any(kWarn)) {
    return {.kind = SmartCellKind::status_warn};
  }
  if (matches_any(kBad)) {
    return {.kind = SmartCellKind::status_bad};
  }

  const bool arrow_up = sv.starts_with("↑") || sv.starts_with("▲");
  const bool arrow_down = sv.starts_with("↓") || sv.starts_with("▼");
  const bool plus_lead = sv.front() == '+';
  const bool minus_lead = sv.front() == '-';
  if (arrow_up || arrow_down || plus_lead || minus_lead) {
    std::string_view rest = sv;
    rest.remove_prefix((arrow_up || arrow_down) ? 3U : 1U);
    rest = trim_sv(rest);
    if (!rest.empty() && (is_ascii_digit(rest.front()) || rest.front() == '$')) {
      const bool has_unit_or_pct = rest.ends_with('%') || rest.ends_with('x') || rest.ends_with('X') ||
                                   rest.ends_with("ms") || rest.ends_with('s') || rest.ends_with("MB") ||
                                   rest.ends_with("KB") || rest.ends_with("GB");
      // Require an explicit `%`, unit, or arrow on leading `-` so plain negative numbers stay numeric text.
      if (arrow_up || plus_lead || (minus_lead && has_unit_or_pct) || arrow_down) {
        if (parse_sortable_number(rest).has_value()) {
          return {.kind = (arrow_up || plus_lead) ? SmartCellKind::delta_pos : SmartCellKind::delta_neg};
        }
      }
    }
  }

  if (allow_pct_bar) {
    if (const auto frac = parse_unsigned_pct(sv); frac.has_value()) {
      return {.kind = SmartCellKind::pct_bar, .pct_fraction = *frac};
    }
  }
  return {};
}

[[nodiscard]] int compare_ascii_ci(std::string_view ta, std::string_view tb) noexcept {
  const std::size_t n = std::min(ta.size(), tb.size());
  for (std::size_t i = 0U; i < n; ++i) {
    const auto ca = static_cast<unsigned char>(to_lower_ascii_char(ta[i]));
    const auto cb = static_cast<unsigned char>(to_lower_ascii_char(tb[i]));
    if (ca != cb) {
      return ca < cb ? -1 : 1;
    }
  }
  if (ta.size() != tb.size()) {
    return ta.size() < tb.size() ? -1 : 1;
  }
  return 0;
}

void append_escaped_table_cell(std::string& out, std::string_view raw) {
  std::size_t i = 0U;
  while (i < raw.size()) {
    if (raw[i] == '\r') {
      if (i + 1U < raw.size() && raw[i + 1U] == '\n') {
        ++i;
      }
      out.append("<br>");
      ++i;
      continue;
    }
    if (raw[i] == '\n') {
      out.append("<br>");
      ++i;
      continue;
    }
    if (raw[i] == '\\') {
      std::size_t run_end = i;
      while (run_end < raw.size() && raw[run_end] == '\\') {
        ++run_end;
      }
      const std::size_t bs_count = run_end - i;
      if (run_end < raw.size() && raw[run_end] == '|') {
        // Double backslashes immediately preceding `|` so GFM re-parsing preserves literal `\` + `|`.
        out.append(bs_count * 2U, '\\');
        out.append("\\|");
        i = run_end + 1U;
      } else {
        out.append(bs_count, '\\');
        i = run_end;
      }
      continue;
    }
    if (raw[i] == '|') {
      out.append("\\|");
      ++i;
      continue;
    }
    out.push_back(raw[i]);
    ++i;
  }
}

struct CellMeta {
  std::string plain{};
  SmartCellMatch smart{};
  std::optional<float> pct_fraction{};
  bool plain_single{false};
};

}  // namespace

std::string format_table_markdown(const Table& table) {
  std::string out;
  auto append_row = [&out](const std::vector<TableCell>& cells) {
    out.push_back('|');
    for (const auto& cell : cells) {
      out.push_back(' ');
      const std::string text = plain_text(cell);
      append_escaped_table_cell(out, text);
      out.append(" |");
    }
    out.push_back('\n');
  };
  append_row(table.headers);
  out.push_back('|');
  for (std::size_t c = 0U; c < table.headers.size(); ++c) {
    const ColumnAlign al = c < table.alignments.size() ? table.alignments[c] : ColumnAlign::left;
    if (al == ColumnAlign::center) {
      out.append(" :---: |");
    } else if (al == ColumnAlign::right) {
      out.append(" ---: |");
    } else {
      out.append(" :--- |");
    }
  }
  out.push_back('\n');
  for (const auto& row : table.rows) {
    append_row(row);
  }
  if (!out.empty() && out.back() == '\n') {
    out.pop_back();
  }
  return out;
}

bool is_numeric_column(const Table& table, std::size_t col) noexcept {
  std::size_t non_empty = 0U;
  std::size_t numeric = 0U;
  for (const TableRow& row : table.rows) {
    if (col >= row.size()) {
      continue;
    }
    const std::string txt = plain_text(row[col]);
    const std::string_view sv = trim_sv(txt);
    if (sv.empty()) {
      continue;
    }
    ++non_empty;
    if (looks_numeric_cell(sv)) {
      ++numeric;
    }
  }
  return non_empty > 0U && (numeric * 5U >= non_empty * 4U);  // >= 80%
}

std::optional<double> parse_sortable_number(std::string_view text) noexcept {
  std::string_view sv = trim_sv(text);
  if (sv.empty()) {
    return std::nullopt;
  }
  double sign = 1.0;
  if (sv.starts_with("↑") || sv.starts_with("▲")) {
    sv.remove_prefix(3U);
    sv = trim_sv(sv);
  } else if (sv.starts_with("↓") || sv.starts_with("▼")) {
    sign = -1.0;
    sv.remove_prefix(3U);
    sv = trim_sv(sv);
  }
  if (!sv.empty() && (sv.front() == '~' || sv.front() == '$' || sv.front() == '+')) {
    sv.remove_prefix(1U);
  } else if (!sv.empty() && sv.front() == '-') {
    sign *= -1.0;
    sv.remove_prefix(1U);
  }
  if (!sv.empty() && sv.front() == '$') {
    sv.remove_prefix(1U);
  }
  if (sv.empty() || !is_ascii_digit(sv.front())) {
    return std::nullopt;
  }
  std::array<char, 64> buf{};
  std::size_t out_n = 0U;
  std::size_t pos = 0U;
  bool seen_dot = false;
  while (pos < sv.size()) {
    const char c = sv[pos];
    if (is_ascii_digit(c)) {
      if (out_n < buf.size() - 1U) {
        buf[out_n++] = c;
      }
      ++pos;
    } else if (c == '.' && !seen_dot) {
      seen_dot = true;
      if (out_n < buf.size() - 1U) {
        buf[out_n++] = c;
      }
      ++pos;
    } else if (c == ',' || c == '_') {
      ++pos;
    } else {
      break;
    }
  }
  if (out_n == 0U) {
    return std::nullopt;
  }
  double val = 0.0;
  const auto [ptr, ec] = std::from_chars(buf.data(), buf.data() + out_n, val);
  if (ec != std::errc{} || ptr != buf.data() + out_n || !std::isfinite(val)) {
    return std::nullopt;
  }

  const std::string_view unit = trim_sv(sv.substr(pos));
  double mult = 1.0;
  if (!unit.empty()) {
    if (unit == "%" || unit == "x" || unit == "X" || unit == "px") {
      mult = 1.0;
    } else if (unit == "ns") {
      mult = 1e-9;
    } else if (unit == "us" || unit == "µs") {
      mult = 1e-6;
    } else if (unit == "ms") {
      mult = 1e-3;
    } else if (unit == "s") {
      mult = 1.0;
    } else if (unit == "m" || unit == "min") {
      mult = 60.0;
    } else if (unit == "h" || unit == "hr") {
      mult = 3600.0;
    } else if (unit == "B") {
      mult = 1.0;
    } else if (unit == "KB" || unit == "KiB" || unit == "k" || unit == "K") {
      mult = 1e3;
    } else if (unit == "MB" || unit == "MiB" || unit == "M") {
      mult = 1e6;
    } else if (unit == "GB" || unit == "GiB" || unit == "G") {
      mult = 1e9;
    } else if (unit == "TB" || unit == "TiB" || unit == "T") {
      mult = 1e12;
    } else {
      return std::nullopt;
    }
  }
  return sign * val * mult;
}

int compare_table_cell_text(std::string_view a, std::string_view b) noexcept {
  const auto na = parse_sortable_number(a);
  const auto nb = parse_sortable_number(b);
  if (na.has_value() && nb.has_value()) {
    if (*na < *nb) {
      return -1;
    }
    if (*na > *nb) {
      return 1;
    }
    return 0;
  }
  return compare_ascii_ci(trim_sv(a), trim_sv(b));
}

std::vector<float> compute_auto_table_widths(std::span<const float> min_widths,
                                             std::span<const float> max_widths,
                                             float avail_width,
                                             bool allow_overflow) {
  const std::size_t cols = min_widths.size();
  std::vector<float> out(cols, kTableMinColW);
  if (cols == 0U) {
    return out;
  }

  float sum_min = 0.0F;
  float sum_max = 0.0F;
  for (std::size_t c = 0U; c < cols; ++c) {
    const float mn = std::max(kTableMinColW, min_widths[c]);
    const float mx = std::max(mn, max_widths[c]);
    sum_min += mn;
    sum_max += mx;
    out[c] = mx;
  }

  const float eff_w = std::max(kMinLayoutWidth, avail_width);
  if (sum_max <= eff_w) {
    return out;
  }

  if (sum_min >= eff_w) {
    if (allow_overflow) {
      for (std::size_t c = 0U; c < cols; ++c) {
        out[c] = std::max(kTableMinColW, min_widths[c]);
      }
      return out;
    }
    // Squeeze proportionally down to eff_w when horizontal scrolling is disabled.
    const float scale = eff_w / sum_min;
    for (std::size_t c = 0U; c < cols; ++c) {
      out[c] = std::max(28.0F, std::max(kTableMinColW, min_widths[c]) * scale);
    }
    return out;
  }

  // Water-filling distribution with a per-column excess cap (`0.60 * eff_w`) so one wide prose column
  // cannot starve short CJK or metric sibling columns.
  std::vector<float> mins(cols);
  std::vector<float> maxs(cols);
  for (std::size_t c = 0U; c < cols; ++c) {
    mins[c] = std::max(kTableMinColW, min_widths[c]);
    maxs[c] = std::max(mins[c], max_widths[c]);
    out[c] = mins[c];
  }
  const float excess_cap = eff_w * 0.60F;
  float remaining = eff_w - sum_min;
  for (int pass = 0; pass < 4 && remaining > 0.25F; ++pass) {
    float demand_sum = 0.0F;
    for (std::size_t c = 0U; c < cols; ++c) {
      const float rem_c = std::max(0.0F, maxs[c] - out[c]);
      demand_sum += std::min(rem_c, excess_cap);
    }
    if (demand_sum <= 0.1F) {
      break;
    }
    float used = 0.0F;
    for (std::size_t c = 0U; c < cols; ++c) {
      const float rem_c = std::max(0.0F, maxs[c] - out[c]);
      if (rem_c <= 0.0F) {
        continue;
      }
      const float w = std::min(rem_c, excess_cap);
      const float add = std::min(rem_c, remaining * (w / demand_sum));
      out[c] += add;
      used += add;
    }
    if (used <= 0.01F) {
      break;
    }
    remaining -= used;
  }
  return out;
}

LaidBlock layout_table(const Table& table,
                       const MarkdownStyle& style,
                       float eff_w,
                       TextMeasurer& measurer,
                       const BlockLayoutCtx& bctx) {
  LaidBlock out{};
  if (table.headers.empty()) {
    return out;
  }
  const bool allow_hscroll = bctx.allow_hscroll;
  const std::size_t cols = table.headers.size();
  const std::size_t row_count = table.rows.size();
  const float cell_pt = std::max(type::meta, style.base_font_size * 0.94F);
  const float hdr_pt = std::max(type::meta, style.base_font_size * 0.89F);
  const float cell_line_h = measurer.metrics(cell_pt, FontStyle::regular).line_height;
  const float hdr_line_h = measurer.metrics(hdr_pt, FontStyle::semibold).line_height;
  constexpr float kTableActionH = 18.0F;
  const bool can_sort = style.upgraded_tables && bctx.allow_toggles && row_count >= 3U;
  const bool can_filter = style.upgraded_tables && bctx.allow_toggles && row_count >= 6U;
  const bool filter_open = can_filter && bctx.ui.filter_open;
  constexpr float kFilterBarH = 26.0F;
  constexpr float kFilterBandH = 32.0F;
  const float header_pad_top = (style.upgraded_tables ? 19.0F : kTableCellPadY) + (filter_open ? kFilterBandH : 0.0F);
  constexpr float kHeaderPadBot = 7.0F;
  MarkdownStyle hdr_style = style;
  if (!style.on_accent) {
    hdr_style.text = lerp_color(style.text, style.muted, 0.26F);
  }

  const bool smart_cells = style.upgraded_tables && style.smart_table_cells && !style.on_accent;
  const bool filtering = filter_open && !bctx.ui.filter_query.empty();

  // Single-pass cell text extraction, numeric/pct-bar classification, CJK scan, and row filtering.
  std::vector<CellMeta> grid(row_count * cols);
  std::vector<std::size_t> non_empty_cnt(cols, 0U);
  std::vector<std::size_t> numeric_cnt(cols, 0U);
  std::vector<std::size_t> pct_cnt(cols, 0U);
  std::vector<bool> has_delta(cols, false);
  std::vector<bool> col_has_cjk(cols, false);
  std::vector<std::string> header_plain(cols);
  for (std::size_t c = 0U; c < cols; ++c) {
    header_plain[c] = plain_text(table.headers[c]);
    col_has_cjk[c] = contains_cjk_text(header_plain[c]);
  }

  std::vector<std::size_t> visible_rows;
  visible_rows.reserve(row_count);
  for (std::size_t r = 0U; r < row_count; ++r) {
    const TableRow& row = table.rows[r];
    bool row_matched = !filtering;
    for (std::size_t c = 0U; c < row.size(); ++c) {
      std::string txt = plain_text(row[c]);
      if (filtering && !row_matched && icontains_ascii(txt, bctx.ui.filter_query)) {
        row_matched = true;
      }
      if (c >= cols) {
        continue;
      }
      CellMeta& meta = grid[r * cols + c];
      const std::string_view trimmed = trim_sv(txt);
      if (!trimmed.empty()) {
        ++non_empty_cnt[c];
        if (style.upgraded_tables && looks_numeric_cell(trimmed)) {
          ++numeric_cnt[c];
        }
        if (!col_has_cjk[c] && contains_cjk_text(trimmed)) {
          col_has_cjk[c] = true;
        }
      }
      if (smart_cells && is_plain_single_cell(row[c])) {
        meta.plain_single = true;
        meta.pct_fraction = parse_unsigned_pct(trimmed);
        if (meta.pct_fraction.has_value()) {
          ++pct_cnt[c];
        } else {
          meta.smart = classify_smart_table_cell(trimmed, false);
          if (meta.smart.kind == SmartCellKind::delta_pos || meta.smart.kind == SmartCellKind::delta_neg) {
            has_delta[c] = true;
          }
        }
      }
      meta.plain = std::move(txt);
    }
    if (row_matched) {
      visible_rows.push_back(r);
    }
  }

  std::vector<bool> numeric_cols(cols, false);
  std::vector<bool> pct_bar_cols(cols, false);
  for (std::size_t c = 0U; c < cols; ++c) {
    numeric_cols[c] = style.upgraded_tables && non_empty_cnt[c] > 0U && (numeric_cnt[c] * 5U >= non_empty_cnt[c] * 4U);
    pct_bar_cols[c] = smart_cells && pct_cnt[c] >= 2U && !has_delta[c];
    if (pct_bar_cols[c]) {
      for (std::size_t r = 0U; r < row_count; ++r) {
        CellMeta& meta = grid[r * cols + c];
        if (meta.pct_fraction.has_value()) {
          meta.smart = SmartCellMatch{.kind = SmartCellKind::pct_bar, .pct_fraction = *meta.pct_fraction};
        }
      }
    }
  }

  // Sort using precomputed per-row sort keys (zero allocations or number re-parses in comparator).
  if (can_sort && bctx.ui.sort_col >= 0 && static_cast<std::size_t>(bctx.ui.sort_col) < cols && bctx.ui.sort_dir != 0) {
    const std::size_t scol = static_cast<std::size_t>(bctx.ui.sort_col);
    const bool desc = (bctx.ui.sort_dir < 0);
    struct SortKey {
      std::optional<double> num{};
      std::string_view trimmed{};
    };
    std::vector<SortKey> keys(row_count);
    for (const std::size_t r : visible_rows) {
      const std::string_view raw = grid[r * cols + scol].plain;
      keys[r] = SortKey{.num = parse_sortable_number(raw), .trimmed = trim_sv(raw)};
    }
    std::ranges::stable_sort(visible_rows, [&keys, desc](std::size_t ra, std::size_t rb) noexcept {
      const SortKey& ka = keys[ra];
      const SortKey& kb = keys[rb];
      int cmp = 0;
      if (ka.num.has_value() && kb.num.has_value()) {
        cmp = (*ka.num < *kb.num) ? -1 : ((*ka.num > *kb.num) ? 1 : 0);
      } else {
        cmp = compare_ascii_ci(ka.trimmed, kb.trimmed);
      }
      return desc ? (cmp > 0) : (cmp < 0);
    });
  }

  auto pad_left = [](std::size_t c) noexcept -> float {
    return c == 0U ? 0.0F : kTableColPad;
  };
  auto pad_right = [cols](std::size_t c) noexcept -> float {
    return (c + 1U == cols) ? 0.0F : kTableColPad;
  };

  std::vector<float> min_ws(cols, kTableMinColW);
  std::vector<float> max_ws(cols, kTableMinColW);
  std::vector<float> body_unwrapped;
  body_unwrapped.reserve(row_count);

  for (std::size_t c = 0U; c < cols; ++c) {
    const float hpad = pad_left(c) + pad_right(c);
    const float sort_extra =
        (can_sort && bctx.ui.sort_col == static_cast<std::int16_t>(c) && bctx.ui.sort_dir != 0) ? 14.0F : 0.0F;
    const InlineBounds hb = measure_inlines_bounds(measurer, table.headers[c], hdr_style, hdr_pt, FontStyle::semibold);
    const float h_max = hb.unwrapped + sort_extra;
    // Small +3px slack absorbs minor HarfBuzz whole-string vs word-atom kerning differences.
    max_ws[c] = std::max(max_ws[c], h_max + hpad + 3.0F);
    const float header_floor = std::min(h_max + hpad + 3.0F, 120.0F);
    min_ws[c] = std::max({min_ws[c], header_floor, std::min(hb.min_word + hpad + 3.0F, 160.0F)});

    body_unwrapped.clear();
    for (std::size_t r = 0U; r < row_count; ++r) {
      if (c >= table.rows[r].size()) {
        continue;
      }
      const CellMeta& meta = grid[r * cols + c];
      float extra_smart = 0.0F;
      switch (meta.smart.kind) {
        case SmartCellKind::pct_bar:
          extra_smart = 46.0F;
          break;
        case SmartCellKind::status_good:
        case SmartCellKind::status_info:
        case SmartCellKind::status_warn:
        case SmartCellKind::status_bad:
          extra_smart = 22.0F;
          break;
        case SmartCellKind::delta_pos:
        case SmartCellKind::delta_neg:
          extra_smart = 14.0F;
          break;
        case SmartCellKind::none:
          break;
      }
      const InlineBounds rb = measure_inlines_bounds(measurer, table.rows[r][c], style, cell_pt, FontStyle::regular);
      const float r_max = rb.unwrapped + extra_smart;
      if (r_max > 0.5F) {
        body_unwrapped.push_back(r_max + hpad + 3.0F);
      }
      max_ws[c] = std::max(max_ws[c], r_max + hpad + 3.0F);
      min_ws[c] = std::max(min_ws[c], std::min(rb.min_word + hpad + 3.0F, 160.0F));
    }

    // CJK characters tokenize as 1-char atoms; lift short-cell CJK column floors toward their median unwrapped width
    // (capped at 140px) so wide Latin prose columns cannot starve CJK sibling columns.
    if (col_has_cjk[c] && !body_unwrapped.empty()) {
      const std::size_t mid = body_unwrapped.size() / 2U;
      std::ranges::nth_element(body_unwrapped, body_unwrapped.begin() + static_cast<std::ptrdiff_t>(mid));
      const float med_w = body_unwrapped[mid];
      if (med_w <= 156.0F) {
        min_ws[c] = std::max(min_ws[c], std::min(med_w, 140.0F));
      }
    }
  }

  std::vector<float> col_ws = compute_auto_table_widths(min_ws, max_ws, eff_w, style.upgraded_tables && allow_hscroll);
  float total_table_w = 0.0F;
  for (const float w : col_ws) {
    total_table_w += w;
  }
  // Expand upgraded tables proportionally to fill the reading column.
  if (style.upgraded_tables && !style.on_accent && total_table_w > 0.5F && total_table_w < eff_w - 0.5F) {
    const float extra = eff_w - total_table_w;
    std::vector<float> weights(cols, 1.0F);
    float sum_w = 0.0F;
    for (std::size_t c = 0U; c < cols; ++c) {
      weights[c] = numeric_cols[c] ? std::max(28.0F, col_ws[c] * 0.40F) : std::max(col_ws[c], 90.0F);
      sum_w += weights[c];
    }
    if (sum_w > 0.5F) {
      float acc = 0.0F;
      for (std::size_t c = 0U; c + 1U < cols; ++c) {
        col_ws[c] = std::round(col_ws[c] + extra * (weights[c] / sum_w));
        acc += col_ws[c];
      }
      col_ws[cols - 1U] = std::max(kTableMinColW, eff_w - acc);
      total_table_w = acc + col_ws[cols - 1U];
    }
  }
  const float viewport_w = allow_hscroll ? std::min(total_table_w, eff_w) : total_table_w;
  const std::uint8_t sg = (allow_hscroll && total_table_w > viewport_w + 0.5F) ? 1U : 0U;

  const iui::IuiPalette pal = iui_palette_from_style(style);

  struct RowScratch {
    std::vector<LaidBlock> cells;
    float height{0.0F};
  };

  auto build_row = [&table,
                    &style,
                    &measurer,
                    &bctx,
                    &grid,
                    &numeric_cols,
                    &col_ws,
                    &pal,
                    &pad_left,
                    &pad_right,
                    cols,
                    can_sort,
                    smart_cells,
                    sg](const std::vector<TableCell>& cells,
                        std::optional<std::size_t> row_idx,
                        const MarkdownStyle& row_style,
                        float row_pt,
                        float row_line_h,
                        FontStyle fstyle,
                        float pad_top,
                        float pad_bot,
                        bool is_header) -> RowScratch {
    RowScratch rs{};
    rs.cells.reserve(cols);
    float max_h = row_line_h + pad_top + pad_bot;
    for (std::size_t c = 0U; c < cols; ++c) {
      LaidBlock cell_blk{};
      ColumnAlign al = c < table.alignments.size() ? table.alignments[c] : ColumnAlign::left;
      if (numeric_cols[c] && al == ColumnAlign::left) {
        al = ColumnAlign::right;
      }
      const float cell_w = std::max(16.0F, col_ws[c] - pad_left(c) - pad_right(c));
      if (c < cells.size()) {
        bool emitted_smart = false;
        if (!is_header && smart_cells && row_idx.has_value()) {
          const CellMeta& meta = grid[*row_idx * cols + c];
          const SmartCellMatch& sm = meta.smart;
          if (sm.kind == SmartCellKind::status_good || sm.kind == SmartCellKind::status_info ||
              sm.kind == SmartCellKind::status_warn || sm.kind == SmartCellKind::status_bad ||
              sm.kind == SmartCellKind::delta_pos || sm.kind == SmartCellKind::delta_neg) {
            const bool is_status = (sm.kind != SmartCellKind::delta_pos && sm.kind != SmartCellKind::delta_neg);
            Color fg = pal.green;
            Color bg = pal.green_soft;
            if (sm.kind == SmartCellKind::status_info) {
              fg = pal.blue;
              bg = pal.blue_soft;
            } else if (sm.kind == SmartCellKind::status_warn) {
              fg = pal.amber;
              bg = pal.amber_soft;
            } else if (sm.kind == SmartCellKind::status_bad || sm.kind == SmartCellKind::delta_neg) {
              fg = pal.red;
              bg = pal.red_soft;
            }
            const FontMetrics pm = measurer.metrics(type::meta, FontStyle::semibold);
            const float tw = measurer.advance(meta.plain, type::meta, FontStyle::semibold);
            const float dot_w = is_status ? 9.0F : 0.0F;
            const float pill_w = 14.0F + dot_w + tw;
            const float pill_h = 19.0F;
            if (pill_w <= cell_w + 1.0F) {
              float px = 0.0F;
              if (al == ColumnAlign::right) {
                px = std::max(0.0F, cell_w - pill_w);
              } else if (al == ColumnAlign::center) {
                px = std::max(0.0F, (cell_w - pill_w) * 0.5F);
              }
              const float py = std::max(0.0F, (row_line_h - pill_h) * 0.5F);
              cell_blk.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{px, py, pill_w, pill_h},
                  .radius = kRadiusPill,
                  .fill = bg,
                  .scroll_group = sg,
              });
              if (is_status) {
                cell_blk.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::circle,
                    .rect = Rect{px + 7.0F, py + (pill_h - 5.0F) * 0.5F, 5.0F, 5.0F},
                    .fill = fg,
                    .scroll_group = sg,
                });
              }
              cell_blk.plain = meta.plain;
              cell_blk.runs.push_back(LaidRun{
                  .box = Rect{px + 7.0F + dot_w, py, tw, pill_h},
                  .baseline = py + pm.baseline_offset_for_center(pill_h),
                  .pt = type::meta,
                  .font = FontStyle::semibold,
                  .role = RunRole::text,
                  .color = fg,
                  .text = meta.plain,
                  .plain_begin = 0U,
                  .plain_end = static_cast<std::uint32_t>(meta.plain.size()),
                  .selectable = true,
                  .scroll_group = sg,
              });
              max_h = std::max(max_h, std::max(row_line_h, pill_h) + pad_top + pad_bot);
              emitted_smart = true;
            }
          } else if (sm.kind == SmartCellKind::pct_bar) {
            const FontMetrics cm_reg = measurer.metrics(row_pt, FontStyle::regular);
            const float tw = measurer.advance(meta.plain, row_pt, FontStyle::regular);
            constexpr float kBarW = 38.0F;
            constexpr float kBarGap = 8.0F;
            if (tw + kBarW + kBarGap <= cell_w + 1.0F) {
              const float total_w = kBarW + kBarGap + tw;
              float sx = 0.0F;
              if (al == ColumnAlign::right) {
                sx = std::max(0.0F, cell_w - total_w);
              } else if (al == ColumnAlign::center) {
                sx = std::max(0.0F, (cell_w - total_w) * 0.5F);
              }
              const float by = (row_line_h - 4.0F) * 0.5F;
              cell_blk.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{sx, by, kBarW, 4.0F},
                  .radius = 2.0F,
                  .fill = style.rule_color.with_alpha(0.65F),
                  .scroll_group = sg,
              });
              if (sm.pct_fraction > 0.005F) {
                cell_blk.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::rect,
                    .rect = Rect{sx, by, std::max(3.0F, kBarW * sm.pct_fraction), 4.0F},
                    .radius = 2.0F,
                    .fill = pal.blue,
                    .scroll_group = sg,
                });
              }
              cell_blk.plain = meta.plain;
              cell_blk.runs.push_back(LaidRun{
                  .box = Rect{sx + kBarW + kBarGap, 0.0F, tw, row_line_h},
                  .baseline = cm_reg.baseline_offset_for_center(row_line_h),
                  .pt = row_pt,
                  .font = FontStyle::regular,
                  .role = RunRole::text,
                  .color = row_style.text,
                  .text = meta.plain,
                  .plain_begin = 0U,
                  .plain_end = static_cast<std::uint32_t>(meta.plain.size()),
                  .selectable = true,
                  .scroll_group = sg,
              });
              max_h = std::max(max_h, row_line_h + pad_top + pad_bot);
              emitted_smart = true;
            }
          }
        }
        if (!emitted_smart) {
          const bool active_sort =
              is_header && can_sort && bctx.ui.sort_col == static_cast<std::int16_t>(c) && bctx.ui.sort_dir != 0;
          const float chevron_reserve = active_sort ? std::min(14.0F, std::max(0.0F, cell_w - 16.0F)) : 0.0F;
          const float text_w = std::max(16.0F, cell_w - chevron_reserve);
          const float text_ox = (active_sort && al == ColumnAlign::right) ? chevron_reserve : 0.0F;
          const auto m = emit_inlines(cell_blk,
                                      measurer,
                                      cells[c],
                                      row_style,
                                      text_ox,
                                      0.0F,
                                      text_w,
                                      row_pt,
                                      fstyle,
                                      al,
                                      sg,
                                      bctx.footnote_previews);
          if (active_sort && !cell_blk.runs.empty()) {
            const LaidRun& last_r = cell_blk.runs.back();
            float icon_x = 0.0F;
            if (al == ColumnAlign::right) {
              float line_min_x = last_r.box.x;
              for (const LaidRun& r : cell_blk.runs) {
                if (std::abs(r.box.y - last_r.box.y) <= 1.5F) {
                  line_min_x = std::min(line_min_x, r.box.x);
                }
              }
              icon_x = std::max(0.0F, line_min_x - 13.0F);
            } else {
              icon_x = std::min(cell_w - 10.0F, last_r.box.x + last_r.box.w + 4.0F);
            }
            cell_blk.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::icon,
                .rect = Rect{icon_x, last_r.box.y + (last_r.box.h - 10.0F) * 0.5F, 10.0F, 10.0F},
                .fill = style.accent,
                .icon = bctx.ui.sort_dir > 0 ? IconKind::chevron_up : IconKind::chevron_down,
                .scroll_group = sg,
            });
          }
          max_h = std::max(max_h, m.height + pad_top + pad_bot);
        }
      }
      cell_blk.width = col_ws[c];
      cell_blk.height = max_h;
      rs.cells.push_back(std::move(cell_blk));
    }
    rs.height = max_h;
    return rs;
  };

  const RowScratch header_row = build_row(table.headers,
                                          std::nullopt,
                                          hdr_style,
                                          hdr_pt,
                                          hdr_line_h,
                                          FontStyle::semibold,
                                          header_pad_top,
                                          kHeaderPadBot,
                                          true);
  std::vector<RowScratch> body_rows;
  body_rows.reserve(visible_rows.size());
  for (const std::size_t ri : visible_rows) {
    body_rows.push_back(build_row(table.rows[ri],
                                  ri,
                                  style,
                                  cell_pt,
                                  cell_line_h,
                                  FontStyle::regular,
                                  kTableCellPadY,
                                  kTableCellPadY,
                                  false));
  }

  float total_h = header_row.height;
  for (const auto& br : body_rows) {
    total_h += br.height;
  }

  // Push top-right Copy action first so `actions.front()` stays `copy_table_md`.
  if (style.upgraded_tables) {
    constexpr float kBtnW = 56.0F;
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_table_md,
        .rect = Rect{std::max(0.0F, viewport_w - kBtnW), 0.0F, kBtnW, kTableActionH},
        .payload = format_table_markdown(table),
        .label = "Copy",
        .hover_only = true,
        .is_button = true,
    });
    if (can_filter) {
      constexpr float kFilterBtnW = 58.0F;
      out.actions.push_back(LaidAction{
          .kind = LaidAction::Kind::toggle_table_filter,
          .rect = Rect{std::max(0.0F, viewport_w - kBtnW - kFilterBtnW - 4.0F), 0.0F, kFilterBtnW, kTableActionH},
          .label = filter_open ? "Hide" : "Filter",
          .hover_only = !filter_open,
          .is_button = true,
      });
    }
  }

  if (filter_open) {
    out.table_filter_rect = Rect{0.0F, kTableActionH + 4.0F, std::min(viewport_w, 280.0F), kFilterBarH};
    out.table_filter_count = std::format("{} / {}", visible_rows.size(), row_count);
  }

  // Booktabs-style horizontal rules between header and body rows.
  auto emit_row_scratch =
      [&out, &col_ws, &header_plain, &header_row, &pal, &pad_left, cols, can_sort, header_pad_top, sg](
          const RowScratch& rs,
          float row_y,
          float pad_top,
          bool is_first_row) {
        if (!is_first_row) {
          out.plain.push_back('\n');
        }
        float cx = 0.0F;
        for (std::size_t c = 0U; c < cols; ++c) {
          if (c > 0U) {
            out.plain.push_back('\t');
          }
          const auto cell_plain_base = static_cast<std::uint32_t>(out.plain.size());
          out.plain.append(rs.cells[c].plain);
          const float dx = cx + pad_left(c);
          const float dy = row_y + pad_top;
          for (LaidDecor d : rs.cells[c].decor) {
            d.rect = d.rect.translated(dx, dy);
            out.decor.push_back(d);
          }
          for (LaidRun r : rs.cells[c].runs) {
            r.box = r.box.translated(dx, dy);
            r.baseline += dy;
            if (r.plain_end > r.plain_begin) {
              r.plain_begin += cell_plain_base;
              r.plain_end += cell_plain_base;
            }
            out.runs.push_back(std::move(r));
          }
          for (LaidMathGlyph mg : rs.cells[c].math_glyphs) {
            mg.x += dx;
            mg.baseline_y += dy;
            mg.plain_begin += cell_plain_base;
            mg.plain_end += cell_plain_base;
            out.math_glyphs.push_back(mg);
          }
          for (LaidAction a : rs.cells[c].actions) {
            a.rect = a.rect.translated(dx, dy);
            out.actions.push_back(std::move(a));
          }
          if (is_first_row && can_sort) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::sort_table_col,
                .rect = Rect{cx, row_y + header_pad_top - 3.0F, col_ws[c], header_row.height - header_pad_top + 3.0F},
                .label = header_plain[c],
                .scroll_group = sg,
                .aux_index = static_cast<std::uint32_t>(c),
                .hover_fill = pal.hover_bg.with_alpha(0.55F),
                .is_button = true,
            });
          }
          cx += col_ws[c];
        }
      };

  float cur_y = 0.0F;
  emit_row_scratch(header_row, cur_y, header_pad_top, true);
  cur_y += header_row.height;

  const Color mid_rule_col = style.on_accent ? style.rule_color : lerp_color(style.rule_color, style.muted, 0.20F);
  for (std::size_t r = 0U; r < body_rows.size(); ++r) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{0.0F, cur_y, total_table_w, 1.0F},
        .fill = r == 0U ? mid_rule_col : style.rule_color.with_alpha(0.60F),
        .scroll_group = sg,
    });
    emit_row_scratch(body_rows[r], cur_y, kTableCellPadY, false);
    cur_y += body_rows[r].height;
  }
  if (!body_rows.empty()) {
    // Emit closing bottom hairline last so `decor.back()` is always the closing divider.
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{0.0F, cur_y, total_table_w, 1.0F},
        .fill = style.rule_color.with_alpha(0.55F),
        .scroll_group = sg,
    });
    total_h += 1.0F;
  } else if (filter_open) {
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::divider,
        .rect = Rect{0.0F, cur_y, total_table_w, 1.0F},
        .fill = mid_rule_col,
        .scroll_group = sg,
    });
    const FontMetrics em = measurer.metrics(type::label, FontStyle::regular);
    const std::string empty_msg = "No matching rows";
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, cur_y + 10.0F, measurer.advance(empty_msg, type::label, FontStyle::regular), 20.0F},
        .baseline = cur_y + 10.0F + em.baseline_offset_for_center(20.0F),
        .pt = type::label,
        .font = FontStyle::regular,
        .role = RunRole::marker,
        .color = style.muted,
        .text = empty_msg,
        .selectable = false,
        .scroll_group = sg,
    });
    total_h += 38.0F;
  }

  out.width = viewport_w;
  out.height = total_h;
  out.scroll_content_w = total_table_w;
  out.scroll_viewport_w = viewport_w;
  out.scroll_clip_top = style.upgraded_tables ? (filter_open ? (kTableActionH + kFilterBandH) : kTableActionH) : 0.0F;
  return out;
}

}  // namespace orangutan::vkui::md
