#include "doc/iui_ast.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "doc/doc_text_util.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::iui {
namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxMetrics = 32U;
constexpr std::size_t kMaxSparklinePoints = 64U;
constexpr std::size_t kMaxChartSeries = 8U;
constexpr std::size_t kMaxChartPoints = 64U;
constexpr std::size_t kMaxTabs = 12U;
constexpr std::size_t kMaxSteps = 32U;
constexpr std::size_t kMaxCards = 24U;
constexpr std::size_t kMaxCardPoints = 16U;
constexpr std::size_t kMaxActions = 16U;
constexpr std::size_t kMaxStreamingHintBytes = 42U;

[[nodiscard]] constexpr bool iequals_any(std::string_view s, std::initializer_list<std::string_view> vals) noexcept {
  for (const std::string_view v : vals) {
    if (iequals(s, v)) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] constexpr bool is_explicit_ui_tag(std::string_view lang) noexcept {
  return iequals(lang, "ui") ||
         (lang.size() > 3U && (istarts_with_ascii(lang, "ui:") || istarts_with_ascii(lang, "ui-")));
}

[[nodiscard]] constexpr IuiKind kind_from_name(std::string_view raw) noexcept {
  std::string_view s = trim_sv(raw);
  if (s.size() > 3U && (istarts_with_ascii(s, "ui:") || istarts_with_ascii(s, "ui-"))) {
    s.remove_prefix(3U);
  }
  if (iequals_any(s, {"metrics", "metric", "kpi", "kpis", "stats"})) {
    return IuiKind::metrics;
  }
  if (iequals_any(s, {"chart", "graph", "plot"})) {
    return IuiKind::chart;
  }
  if (iequals_any(s, {"tabs", "tab"})) {
    return IuiKind::tabs;
  }
  if (iequals_any(s, {"steps", "timeline", "stepper"})) {
    return IuiKind::steps;
  }
  if (iequals_any(s, {"cards", "compare", "comparison", "grid"})) {
    return IuiKind::cards;
  }
  if (iequals_any(s, {"actions", "choices", "buttons"})) {
    return IuiKind::actions;
  }
  return IuiKind::unknown;
}

/// Remove trailing commas before `}` or `]` outside quoted strings and comments so common LLM JSON slips parse.
[[nodiscard]] std::string strip_trailing_commas(std::string_view src) {
  std::string out;
  out.reserve(src.size());
  const std::size_t n = src.size();
  bool in_str = false;
  bool escaped = false;
  for (std::size_t i = 0U; i < n; ++i) {
    const char c = src[i];
    if (in_str) {
      out.push_back(c);
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        in_str = false;
      }
      continue;
    }
    if (c == '"') {
      in_str = true;
      out.push_back(c);
      continue;
    }
    if (c == '/' && i + 1U < n && src[i + 1U] == '/') {
      while (i < n && src[i] != '\n') {
        out.push_back(src[i]);
        ++i;
      }
      if (i < n) {
        out.push_back('\n');
      }
      continue;
    }
    if (c == '/' && i + 1U < n && src[i + 1U] == '*') {
      out.push_back('/');
      out.push_back('*');
      i += 2U;
      while (i < n) {
        out.push_back(src[i]);
        if (src[i] == '*' && i + 1U < n && src[i + 1U] == '/') {
          out.push_back('/');
          ++i;
          break;
        }
        ++i;
      }
      continue;
    }
    if (c == ',') {
      std::size_t j = i + 1U;
      while (j < n) {
        if (is_ascii_space(src[j])) {
          ++j;
          continue;
        }
        if (src[j] == '/' && j + 1U < n && src[j + 1U] == '/') {
          j += 2U;
          while (j < n && src[j] != '\n') {
            ++j;
          }
          continue;
        }
        if (src[j] == '/' && j + 1U < n && src[j + 1U] == '*') {
          j += 2U;
          while (j + 1U < n && !(src[j] == '*' && src[j + 1U] == '/')) {
            ++j;
          }
          j = std::min(n, j + 2U);
          continue;
        }
        break;
      }
      if (j < n && (src[j] == '}' || src[j] == ']')) {
        continue;  // Omit trailing comma.
      }
    }
    out.push_back(c);
  }
  return out;
}

[[nodiscard]] Json parse_forgiving_json(std::string_view src) {
  const std::string cleaned = strip_trailing_commas(src);
  return Json::parse(cleaned, nullptr, /*allow_exceptions=*/false, /*ignore_comments=*/true);
}

[[nodiscard]] std::string json_to_scalar_string(const Json& v) {
  if (const auto* s = v.get_ptr<const Json::string_t*>()) {
    return *s;
  }
  // Check unsigned before integer: nlohmann::json returns true for both on unsigned values.
  if (v.is_number_unsigned()) {
    if (const auto* u = v.get_ptr<const Json::number_unsigned_t*>()) {
      return std::format("{}", *u);
    }
  }
  if (v.is_number_integer()) {
    if (const auto* n = v.get_ptr<const Json::number_integer_t*>()) {
      return std::format("{}", *n);
    }
  }
  if (const auto* f = v.get_ptr<const Json::number_float_t*>()) {
    double d = *f;
    if (!std::isfinite(d)) {
      return {};
    }
    if (std::abs(d) < 1e-12) {
      d = 0.0;
    }
    if (std::abs(d) >= 1e15) {
      return std::format("{:.6g}", d);
    }
    if (std::abs(d - std::round(d)) < 1e-6) {
      return std::format("{:.0f}", d);
    }
    return std::format("{:.2f}", d);
  }
  if (const auto* b = v.get_ptr<const Json::boolean_t*>()) {
    return *b ? "true" : "false";
  }
  return {};
}

[[nodiscard]] std::string get_str(const Json& obj, std::initializer_list<std::string_view> keys) {
  if (!obj.is_object()) {
    return {};
  }
  for (const std::string_view k : keys) {
    if (const auto it = obj.find(std::string{k}); it != obj.end() && !it->is_null()) {
      std::string s = json_to_scalar_string(*it);
      if (!s.empty()) {
        return s;
      }
    }
  }
  return {};
}

[[nodiscard]] const Json* get_arr(const Json& obj, std::initializer_list<std::string_view> keys) {
  if (obj.is_array()) {
    return &obj;
  }
  if (!obj.is_object()) {
    return nullptr;
  }
  for (const std::string_view k : keys) {
    if (const auto it = obj.find(std::string{k}); it != obj.end() && it->is_array()) {
      return &(*it);
    }
  }
  return nullptr;
}

[[nodiscard]] std::optional<double> get_double(const Json& v) noexcept {
  double d = 0.0;
  if (const auto* f = v.get_ptr<const Json::number_float_t*>()) {
    d = *f;
  } else if (const auto* u = v.get_ptr<const Json::number_unsigned_t*>()) {
    d = static_cast<double>(*u);
  } else if (const auto* n = v.get_ptr<const Json::number_integer_t*>()) {
    d = static_cast<double>(*n);
  } else {
    return std::nullopt;
  }
  return std::isfinite(d) ? std::optional<double>{d} : std::nullopt;
}

[[nodiscard]] constexpr SemanticTone parse_tone(std::string_view raw, std::string_view fallback_delta = {}) noexcept {
  const std::string_view s = trim_sv(raw);
  if (iequals_any(s, {"good", "positive", "up", "ok", "success", "green", "pass"})) {
    return SemanticTone::good;
  }
  if (iequals_any(s, {"bad", "negative", "down", "error", "danger", "red", "fail"})) {
    return SemanticTone::bad;
  }
  if (iequals_any(s, {"warn", "warning", "amber", "caution", "waiting"})) {
    return SemanticTone::warn;
  }
  if (iequals_any(s, {"info", "active", "blue", "running"})) {
    return SemanticTone::info;
  }
  if (iequals_any(s, {"neutral", "muted", "flat"})) {
    return SemanticTone::neutral;
  }
  const std::string_view d = trim_sv(fallback_delta);
  if (!d.empty()) {
    if (d.front() == '+' || d.starts_with("↑") || d.starts_with("▲")) {
      return SemanticTone::good;
    }
    if (d.front() == '-' || d.starts_with("↓") || d.starts_with("▼")) {
      return SemanticTone::bad;
    }
  }
  return SemanticTone::neutral;
}

[[nodiscard]] constexpr ChartKind parse_chart_kind(std::string_view raw) noexcept {
  const std::string_view s = trim_sv(raw);
  if (iequals_any(s, {"hbar", "horizontal_bar", "horizontal-bar", "horizontal"})) {
    return ChartKind::hbar;
  }
  if (iequals_any(s, {"line", "lines"})) {
    return ChartKind::line;
  }
  if (iequals_any(s, {"area", "stacked_area", "stacked-area"})) {
    return ChartKind::area;
  }
  if (iequals_any(s, {"donut", "doughnut", "pie", "ring"})) {
    return ChartKind::donut;
  }
  return ChartKind::bar;
}

[[nodiscard]] constexpr StepStatus parse_step_status(std::string_view raw) noexcept {
  const std::string_view s = trim_sv(raw);
  if (iequals_any(s, {"done", "complete", "completed", "ok", "pass", "passed", "verified", "success"})) {
    return StepStatus::done;
  }
  if (iequals_any(s, {"active", "running", "in_progress", "in-progress", "current", "working"})) {
    return StepStatus::active;
  }
  if (iequals_any(s, {"warn", "warning", "waiting", "blocked", "review", "paused"})) {
    return StepStatus::warn;
  }
  if (iequals_any(s, {"error", "fail", "failed", "denied", "cancelled"})) {
    return StepStatus::error;
  }
  return StepStatus::pending;
}

[[nodiscard]] constexpr ActionKind parse_action_kind(std::string_view raw) noexcept {
  const std::string_view s = trim_sv(raw);
  if (iequals_any(s, {"prefill", "draft", "compose", "insert"})) {
    return ActionKind::prefill;
  }
  if (iequals_any(s, {"open_file", "open-file", "file", "open"})) {
    return ActionKind::open_file;
  }
  if (iequals_any(s, {"copy", "clipboard"})) {
    return ActionKind::copy;
  }
  if (iequals_any(s, {"open_url", "open-url", "url", "link"})) {
    return ActionKind::open_url;
  }
  return ActionKind::send;
}

[[nodiscard]] IuiBlock parse_metrics_json(const Json& j) {
  const Json* arr = get_arr(j, {"items", "metrics", "data", "kpis"});
  if (arr == nullptr || arr->empty()) {
    return {};
  }
  MetricsBlock blk{};
  blk.title = get_str(j, {"title", "heading", "name"});
  blk.items.reserve(std::min(arr->size(), kMaxMetrics));

  for (const Json& el : *arr) {
    if (blk.items.size() >= kMaxMetrics) {
      break;
    }
    if (!el.is_object()) {
      continue;
    }
    MetricItem item{};
    item.label = get_str(el, {"label", "title", "name"});
    item.value = get_str(el, {"value", "val", "metric"});
    if (item.label.empty() && item.value.empty()) {
      continue;
    }
    item.delta = get_str(el, {"delta", "change", "diff"});
    item.sub = get_str(el, {"sub", "subtitle", "caption", "note", "detail"});
    item.status = get_str(el, {"status", "badge", "state"});
    const std::string trend_str = get_str(el, {"trend", "tone", "sentiment"});
    item.tone = parse_tone(trend_str.empty() ? item.status : trend_str, item.delta);

    if (const auto it = el.find("progress"); it != el.end()) {
      if (const auto p = get_double(*it); p.has_value()) {
        double norm = *p;
        if (norm > 1.0 && norm <= 100.0) {
          norm /= 100.0;
        }
        item.progress = static_cast<float>(std::clamp(norm, 0.0, 1.0));
      }
    }
    if (const auto it = el.find("sparkline"); it != el.end() && it->is_array()) {
      item.sparkline.reserve(std::min(it->size(), kMaxSparklinePoints));
      for (const Json& pt : *it) {
        if (item.sparkline.size() >= kMaxSparklinePoints) {
          break;
        }
        if (const auto d = get_double(pt); d.has_value()) {
          item.sparkline.push_back(static_cast<float>(*d));
        }
      }
    }
    blk.items.push_back(std::move(item));
  }

  if (blk.items.empty()) {
    return {};
  }
  return IuiBlock{.kind = IuiKind::metrics, .data = std::move(blk)};
}

[[nodiscard]] IuiBlock parse_chart_json(const Json& j, bool explicit_chart_fence) {
  ChartBlock blk{};
  if (j.is_object()) {
    std::string sub_kind = get_str(j, {"chart", "kind", "chart_type", "variant"});
    if (sub_kind.empty() && explicit_chart_fence) {
      const std::string t = get_str(j, {"type"});
      if (!iequals(t, "chart")) {
        sub_kind = t;
      }
    }
    blk.chart_kind = parse_chart_kind(sub_kind);
    blk.title = get_str(j, {"title", "heading", "name"});
    blk.unit = get_str(j, {"unit", "suffix", "units"});
    if (iequals_any(trim_sv(sub_kind), {"stacked_area", "stacked-area", "stacked_bar", "stacked-bar"})) {
      blk.stacked = true;
    }
    if (const auto it = j.find("stacked"); it != j.end()) {
      if (const auto* b = it->get_ptr<const Json::boolean_t*>()) {
        blk.stacked = *b;
      }
    }

    if (const auto it = j.find("labels"); it != j.end() && it->is_array()) {
      blk.labels.reserve(std::min(it->size(), kMaxChartPoints));
      for (const Json& lv : *it) {
        if (blk.labels.size() >= kMaxChartPoints) {
          break;
        }
        blk.labels.push_back(json_to_scalar_string(lv));
      }
    }

    if (const auto it = j.find("series"); it != j.end() && it->is_array()) {
      for (const Json& sv : *it) {
        if (blk.series.size() >= kMaxChartSeries || !sv.is_object()) {
          continue;
        }
        ChartSeries s{};
        s.name = get_str(sv, {"name", "label", "title"});
        if (const auto hit = sv.find("hatched"); hit != sv.end() && hit->is_boolean()) {
          s.hatched = hit->get<bool>();
        }
        if (const auto cit = sv.find("color_index"); cit != sv.end()) {
          if (const auto* u = cit->get_ptr<const Json::number_unsigned_t*>()) {
            s.color_index = static_cast<std::uint8_t>(*u % 8U);
          }
        }
        if (const Json* vals = get_arr(sv, {"values", "data", "points"}); vals != nullptr) {
          s.values.reserve(std::min(vals->size(), kMaxChartPoints));
          for (const Json& v : *vals) {
            if (s.values.size() >= kMaxChartPoints) {
              break;
            }
            s.values.push_back(get_double(v).value_or(0.0));
          }
        }
        if (!s.values.empty()) {
          blk.series.push_back(std::move(s));
        }
      }
    }

    // Single-series shorthand: {"labels": [...], "values": [...]}
    if (blk.series.empty()) {
      if (const auto it = j.find("values"); it != j.end() && it->is_array() && !it->empty()) {
        ChartSeries s{};
        s.name = blk.title.empty() ? std::string{"Value"} : blk.title;
        s.values.reserve(std::min(it->size(), kMaxChartPoints));
        for (const Json& v : *it) {
          if (s.values.size() >= kMaxChartPoints) {
            break;
          }
          s.values.push_back(get_double(v).value_or(0.0));
        }
        if (!s.values.empty()) {
          blk.series.push_back(std::move(s));
        }
      }
    }
  }

  // Record-array shorthand: [{"label": "Core", "value": 42}, ...] or {"data": [...]}
  if (blk.series.empty()) {
    if (const Json* data_arr = get_arr(j, {"data", "items", "points"}); data_arr != nullptr && !data_arr->empty()) {
      ChartSeries s{};
      s.name = blk.title.empty() ? std::string{"Value"} : blk.title;
      std::vector<std::string> rec_labels;
      rec_labels.reserve(std::min(data_arr->size(), kMaxChartPoints));
      for (const Json& el : *data_arr) {
        if (s.values.size() >= kMaxChartPoints || !el.is_object()) {
          continue;
        }
        auto val_it = el.find("value");
        if (val_it == el.end()) {
          val_it = el.find("val");
        }
        if (val_it == el.end()) {
          continue;
        }
        const auto d = get_double(*val_it);
        if (!d.has_value()) {
          continue;
        }
        const std::size_t idx = s.values.size();
        std::string lbl = get_str(el, {"label", "name", "title", "x"});
        if (lbl.empty() && idx < blk.labels.size()) {
          lbl = blk.labels[idx];
        }
        rec_labels.push_back(std::move(lbl));
        s.values.push_back(*d);
      }
      if (!s.values.empty()) {
        blk.labels = std::move(rec_labels);
        blk.series.push_back(std::move(s));
      }
    }
  }

  if (blk.series.empty()) {
    return {};
  }

  // Pad missing labels so every point has a deterministic label.
  std::size_t max_pts = 0U;
  for (const auto& s : blk.series) {
    max_pts = std::max(max_pts, s.values.size());
  }
  if (max_pts == 0U) {
    return {};
  }
  while (blk.labels.size() < max_pts) {
    blk.labels.push_back(std::format("{}", blk.labels.size() + 1U));
  }
  return IuiBlock{.kind = IuiKind::chart, .data = std::move(blk)};
}

[[nodiscard]] IuiBlock parse_tabs_markdown(std::string_view source) {
  TabsBlock blk{};
  TabItem current{};
  bool in_tab = false;
  char nested_fence_char = 0;
  std::size_t nested_fence_len = 0U;

  std::size_t pos = 0U;
  while (pos <= source.size()) {
    const std::size_t nl = source.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? source.size() : nl;
    std::string_view line = source.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1U);
    }

    // Track nested fences inside tab bodies so `---` inside code blocks doesn't start a new tab.
    const std::string_view trimmed = trim_sv(line);
    if (nested_fence_char == 0) {
      if (trimmed.size() >= 3U && (trimmed[0] == '`' || trimmed[0] == '~')) {
        std::size_t fl = 0U;
        while (fl < trimmed.size() && trimmed[fl] == trimmed[0]) {
          ++fl;
        }
        if (fl >= 3U) {
          nested_fence_char = trimmed[0];
          nested_fence_len = fl;
        }
      }
    } else if (trimmed.size() >= nested_fence_len && trimmed[0] == nested_fence_char) {
      std::size_t fl = 0U;
      while (fl < trimmed.size() && trimmed[fl] == nested_fence_char) {
        ++fl;
      }
      if (fl >= nested_fence_len && trim_sv(trimmed.substr(fl)).empty()) {
        nested_fence_char = 0;
        nested_fence_len = 0U;
      }
    }

    bool is_tab_header = false;
    std::string_view header_rest;
    if (nested_fence_char == 0 && (line.starts_with("--- ") || line.starts_with("---\t") || line.starts_with("=== ") ||
                                   line.starts_with("===\t"))) {
      header_rest = trim_sv(line.substr(3U));
      if (!header_rest.empty()) {
        is_tab_header = true;
      }
    }

    if (is_tab_header) {
      if (in_tab && blk.tabs.size() < kMaxTabs) {
        current.content = std::string{trim_sv(current.content)};
        blk.tabs.push_back(std::move(current));
        current = TabItem{};
      }
      in_tab = true;
      // Optional `Label | Badge` shorthand.
      if (const std::size_t pipe = header_rest.find(" | "); pipe != std::string_view::npos) {
        current.label = std::string{trim_sv(header_rest.substr(0U, pipe))};
        current.badge = std::string{trim_sv(header_rest.substr(pipe + 3U))};
      } else {
        current.label = std::string{header_rest};
      }
    } else if (in_tab) {
      if (!current.content.empty()) {
        current.content.push_back('\n');
      }
      current.content.append(line);
    }

    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }

  if (in_tab && blk.tabs.size() < kMaxTabs) {
    current.content = std::string{trim_sv(current.content)};
    blk.tabs.push_back(std::move(current));
  }
  if (blk.tabs.empty()) {
    return {};
  }
  return IuiBlock{.kind = IuiKind::tabs, .data = std::move(blk)};
}

[[nodiscard]] IuiBlock parse_tabs_json(const Json& j) {
  const Json* arr = get_arr(j, {"tabs", "items", "panels"});
  if (arr == nullptr || arr->empty()) {
    return {};
  }
  TabsBlock blk{};
  blk.title = get_str(j, {"title", "heading"});
  blk.tabs.reserve(std::min(arr->size(), kMaxTabs));
  for (const Json& el : *arr) {
    if (blk.tabs.size() >= kMaxTabs || !el.is_object()) {
      continue;
    }
    TabItem tab{};
    tab.label = get_str(el, {"label", "title", "name"});
    tab.badge = get_str(el, {"badge", "tag"});
    tab.content = get_str(el, {"content", "body", "markdown", "text"});
    if (tab.label.empty()) {
      continue;
    }
    blk.tabs.push_back(std::move(tab));
  }
  if (blk.tabs.empty()) {
    return {};
  }
  return IuiBlock{.kind = IuiKind::tabs, .data = std::move(blk)};
}

[[nodiscard]] IuiBlock parse_steps_json(const Json& j) {
  const Json* arr = get_arr(j, {"steps", "items", "events", "stages"});
  if (arr == nullptr || arr->empty()) {
    return {};
  }
  StepsBlock blk{};
  blk.title = get_str(j, {"title", "heading", "name"});
  blk.steps.reserve(std::min(arr->size(), kMaxSteps));
  for (const Json& el : *arr) {
    if (blk.steps.size() >= kMaxSteps || !el.is_object()) {
      continue;
    }
    StepItem st{};
    st.title = get_str(el, {"title", "label", "name"});
    st.detail = get_str(el, {"detail", "description", "body", "subtitle", "note"});
    st.meta = get_str(el, {"meta", "time", "duration", "badge", "tag"});
    st.status = parse_step_status(get_str(el, {"status", "state"}));
    if (st.title.empty()) {
      continue;
    }
    blk.steps.push_back(std::move(st));
  }
  if (blk.steps.empty()) {
    return {};
  }
  return IuiBlock{.kind = IuiKind::steps, .data = std::move(blk)};
}

[[nodiscard]] IuiBlock parse_cards_json(const Json& j) {
  const Json* arr = get_arr(j, {"items", "cards", "options", "columns_data"});
  if (arr == nullptr || arr->empty()) {
    return {};
  }
  CardsBlock blk{};
  blk.title = get_str(j, {"title", "heading", "name"});
  if (j.is_object()) {
    if (const auto it = j.find("columns"); it != j.end()) {
      if (const auto* u = it->get_ptr<const Json::number_unsigned_t*>()) {
        blk.columns = static_cast<int>(std::clamp<std::uint64_t>(*u, 1U, 3U));
      } else if (const auto* n = it->get_ptr<const Json::number_integer_t*>()) {
        blk.columns = static_cast<int>(std::clamp<std::int64_t>(*n, 1, 3));
      }
    }
  }
  blk.items.reserve(std::min(arr->size(), kMaxCards));
  for (const Json& el : *arr) {
    if (blk.items.size() >= kMaxCards || !el.is_object()) {
      continue;
    }
    CardItem card{};
    card.title = get_str(el, {"title", "label", "name"});
    if (card.title.empty()) {
      continue;
    }
    card.badge = get_str(el, {"badge", "tag", "status"});
    card.subtitle = get_str(el, {"subtitle", "sub", "summary", "description"});
    card.footer = get_str(el, {"footer", "meta", "note"});
    card.tone = parse_tone(get_str(el, {"tone", "trend", "status"}));
    if (const auto it = el.find("recommended"); it != el.end() && it->is_boolean()) {
      card.recommended = it->get<bool>();
      if (card.recommended && card.tone == SemanticTone::neutral) {
        card.tone = SemanticTone::good;
      }
    }
    if (const Json* pts = get_arr(el, {"points", "bullets", "features", "items"}); pts != nullptr) {
      card.points.reserve(std::min(pts->size(), kMaxCardPoints));
      for (const Json& pt : *pts) {
        if (card.points.size() >= kMaxCardPoints) {
          break;
        }
        std::string s = json_to_scalar_string(pt);
        if (!s.empty()) {
          card.points.push_back(std::move(s));
        }
      }
    }
    blk.items.push_back(std::move(card));
  }
  if (blk.items.empty()) {
    return {};
  }
  return IuiBlock{.kind = IuiKind::cards, .data = std::move(blk)};
}

[[nodiscard]] IuiBlock parse_actions_json(const Json& j) {
  const Json* arr = get_arr(j, {"items", "actions", "choices", "buttons"});
  if (arr == nullptr || arr->empty()) {
    return {};
  }
  ActionsBlock blk{};
  blk.prompt = get_str(j, {"prompt", "title", "heading", "label"});
  blk.items.reserve(std::min(arr->size(), kMaxActions));
  for (const Json& el : *arr) {
    if (blk.items.size() >= kMaxActions || !el.is_object()) {
      continue;
    }
    ActionItem act{};
    act.label = get_str(el, {"label", "title", "name"});
    act.kind = parse_action_kind(get_str(el, {"kind", "action", "type"}));
    act.value = get_str(el, {"value", "payload", "prompt", "path", "url", "text", "command"});
    if (act.label.empty()) {
      continue;
    }
    if (act.value.empty()) {
      act.value = act.label;
    }
    if (const auto it = el.find("primary"); it != el.end() && it->is_boolean()) {
      act.primary = it->get<bool>();
    }
    blk.items.push_back(std::move(act));
  }
  if (blk.items.empty()) {
    return {};
  }
  return IuiBlock{.kind = IuiKind::actions, .data = std::move(blk)};
}

/// Peek `"type": "..."` inside a partial or complete JSON object for generic `ui` fences.
[[nodiscard]] IuiKind peek_json_type(std::string_view body) noexcept {
  const std::size_t pos = body.find("\"type\"");
  if (pos == std::string_view::npos) {
    return IuiKind::unknown;
  }
  std::size_t cur = pos + 6U;
  while (cur < body.size() && (is_ascii_space(body[cur]) || body[cur] == ':')) {
    ++cur;
  }
  if (cur >= body.size() || body[cur] != '"') {
    return IuiKind::unknown;
  }
  ++cur;
  const std::size_t start = cur;
  while (cur < body.size() && body[cur] != '"' && (cur - start) < 24U) {
    ++cur;
  }
  if (cur >= body.size() || body[cur] != '"') {
    return IuiKind::unknown;
  }
  return kind_from_name(body.substr(start, cur - start));
}

}  // namespace

bool is_iui_fence_language(std::string_view lang) noexcept {
  if (is_explicit_ui_tag(lang)) {
    return iequals(lang, "ui") || kind_from_name(lang) != IuiKind::unknown;
  }
  return kind_from_name(lang) != IuiKind::unknown;
}

bool should_stream_as_iui(std::string_view lang, std::string_view partial_body) noexcept {
  if (!is_iui_fence_language(lang)) {
    return false;
  }
  if (is_explicit_ui_tag(lang)) {
    return true;
  }
  const std::string_view trimmed = trim_sv(partial_body);
  if (trimmed.empty()) {
    return false;
  }
  if (trimmed.front() == '{' || trimmed.front() == '[') {
    return true;
  }
  if (kind_from_name(lang) == IuiKind::tabs && (trimmed.starts_with("--- ") || trimmed.starts_with("=== "))) {
    return true;
  }
  return false;
}

IuiKind detect_iui_kind(std::string_view lang, std::string_view body) noexcept {
  const IuiKind from_lang = kind_from_name(lang);
  if (from_lang != IuiKind::unknown) {
    return from_lang;
  }
  if (iequals(lang, "ui") && !body.empty()) {
    return peek_json_type(body);
  }
  return IuiKind::unknown;
}

std::string_view iui_badge(IuiKind kind) noexcept {
  switch (kind) {
    case IuiKind::metrics:
      return "Metrics";
    case IuiKind::chart:
      return "Chart";
    case IuiKind::tabs:
      return "Tabs";
    case IuiKind::steps:
      return "Steps";
    case IuiKind::cards:
      return "Cards";
    case IuiKind::actions:
      return "Actions";
    case IuiKind::unknown:
      return "UI";
  }
  return "UI";
}

std::string_view streaming_badge(std::string_view lang, std::string_view partial_body) noexcept {
  switch (detect_iui_kind(lang, partial_body)) {
    case IuiKind::metrics:
      return "Metrics · streaming…";
    case IuiKind::chart:
      return "Chart · streaming…";
    case IuiKind::tabs:
      return "Tabs · streaming…";
    case IuiKind::steps:
      return "Steps · streaming…";
    case IuiKind::cards:
      return "Cards · streaming…";
    case IuiKind::actions:
      return "Actions · streaming…";
    case IuiKind::unknown:
      return "UI · streaming…";
  }
  return "UI · streaming…";
}

std::vector<std::string> extract_streaming_hints(std::string_view partial_body, std::size_t max_hints) {
  std::vector<std::string> hints;
  if (partial_body.empty() || max_hints == 0U) {
    return hints;
  }
  hints.reserve(max_hints);

  // Markdown-native tab headers (`--- Label` / `=== Label`).
  std::size_t pos = 0U;
  while (pos < partial_body.size() && hints.size() < max_hints) {
    const std::size_t nl = partial_body.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? partial_body.size() : nl;
    const std::string_view line = partial_body.substr(pos, end - pos);
    if (line.starts_with("--- ") || line.starts_with("=== ")) {
      std::string_view lbl = trim_sv(line.substr(4U));
      if (const std::size_t pipe = lbl.find(" | "); pipe != std::string_view::npos) {
        lbl = trim_sv(lbl.substr(0U, pipe));
      }
      if (!lbl.empty() && !std::ranges::contains(hints, lbl)) {
        hints.emplace_back(lbl);
      }
    }
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }
  if (!hints.empty()) {
    return hints;
  }

  // Partial JSON scan for completed `"label"`, `"title"`, or `"name"` string values.
  constexpr std::array<std::string_view, 3> kKeys = {"\"label\"", "\"title\"", "\"name\""};
  std::size_t cur = 0U;
  while (cur < partial_body.size() && hints.size() < max_hints) {
    std::size_t best = std::string_view::npos;
    std::size_t key_len = 0U;
    for (const std::string_view k : kKeys) {
      const std::size_t found = partial_body.find(k, cur);
      if (found != std::string_view::npos && found < best) {
        best = found;
        key_len = k.size();
      }
    }
    if (best == std::string_view::npos) {
      break;
    }
    std::size_t p = best + key_len;
    while (p < partial_body.size() && is_ascii_space(partial_body[p])) {
      ++p;
    }
    if (p >= partial_body.size() || partial_body[p] != ':') {
      cur = best + key_len;
      continue;
    }
    ++p;
    while (p < partial_body.size() && is_ascii_space(partial_body[p])) {
      ++p;
    }
    if (p >= partial_body.size() || partial_body[p] != '"') {
      cur = p;
      continue;
    }
    ++p;
    std::string val;
    bool closed = false;
    bool truncated = false;
    while (p < partial_body.size()) {
      const char ch = partial_body[p];
      if (ch == '\\' && p + 1U < partial_body.size()) {
        const char next = partial_body[p + 1U];
        p += 2U;
        if ((next == '"' || next == '\\' || next == '/') && !truncated) {
          if (val.size() + 1U <= kMaxStreamingHintBytes) {
            val.push_back(next);
          } else {
            truncated = true;
          }
        }
        continue;
      }
      if (ch == '"') {
        ++p;
        closed = true;
        break;
      }
      const auto [cp, len] = decode_utf8_codepoint(partial_body, p);
      const std::size_t step = (len > 0U) ? len : 1U;
      if (!truncated) {
        if (cp == U'\uFFFD' && step == 1U) {
          if (val.size() + 3U <= kMaxStreamingHintBytes) {
            append_utf8_codepoint(val, cp);
          } else {
            truncated = true;
          }
        } else if (val.size() + step <= kMaxStreamingHintBytes) {
          val.append(partial_body.substr(p, step));
        } else {
          truncated = true;
        }
      }
      p += step;
    }
    if (closed && !val.empty() && !std::ranges::contains(hints, val)) {
      hints.push_back(std::move(val));
    }
    cur = p;
  }
  return hints;
}

IuiBlock parse_iui(std::string_view lang, std::string_view source) {
  if (!is_iui_fence_language(lang)) {
    return {};
  }
  const std::string_view trimmed = trim_sv(source);
  if (trimmed.empty()) {
    return {};
  }

  IuiKind kind = kind_from_name(lang);
  if (kind == IuiKind::tabs && trimmed.front() != '{' && trimmed.front() != '[') {
    return parse_tabs_markdown(trimmed);
  }

  const Json j = parse_forgiving_json(trimmed);
  if (j.is_discarded() || (!j.is_object() && !j.is_array())) {
    return {};
  }

  const bool explicit_chart = (kind == IuiKind::chart);
  if (kind == IuiKind::unknown) {
    if (!j.is_object()) {
      return {};
    }
    kind = kind_from_name(get_str(j, {"type", "component", "kind"}));
    if (kind == IuiKind::unknown) {
      return {};
    }
  }

  switch (kind) {
    case IuiKind::metrics:
      return parse_metrics_json(j);
    case IuiKind::chart:
      return parse_chart_json(j, explicit_chart);
    case IuiKind::tabs:
      return parse_tabs_json(j);
    case IuiKind::steps:
      return parse_steps_json(j);
    case IuiKind::cards:
      return parse_cards_json(j);
    case IuiKind::actions:
      return parse_actions_json(j);
    case IuiKind::unknown:
      return {};
  }
  return {};
}

}  // namespace orangutan::vkui::iui
