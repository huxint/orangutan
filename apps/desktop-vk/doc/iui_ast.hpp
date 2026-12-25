#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace orangutan::vkui::iui {

/// Supported declarative Intelligent UI block categories.
enum class IuiKind : std::uint8_t {
  unknown = 0,
  metrics,
  chart,
  tabs,
  steps,
  cards,
  actions,
};

/// Restrained semantic tone used for deltas, badges, and highlighted cards.
enum class SemanticTone : std::uint8_t {
  neutral = 0,
  good,
  info,
  warn,
  bad,
};

/// Native pure-Vulkan chart variants rendered through analytical 2D SDFs.
enum class ChartKind : std::uint8_t {
  bar = 0,
  hbar,
  line,
  area,
  donut,
};

/// Status indicator state for `ui:steps` / `ui:timeline` items.
enum class StepStatus : std::uint8_t {
  pending = 0,
  active,
  done,
  warn,
  error,
};

/// Safe interactive action categories for `ui:actions` / `ui:choices` buttons.
enum class ActionKind : std::uint8_t {
  send = 0,
  prefill,
  open_file,
  copy,
  open_url,
};

struct MetricItem {
  std::string label{};
  std::string value{};
  std::string delta{};
  std::string sub{};
  std::string status{};
  SemanticTone tone{SemanticTone::neutral};
  std::optional<float> progress{};  ///< Normalized [0.0, 1.0].
  std::vector<float> sparkline{};

  bool operator==(const MetricItem&) const = default;
};

struct MetricsBlock {
  std::string title{};
  std::vector<MetricItem> items{};

  bool operator==(const MetricsBlock&) const = default;
};

struct ChartSeries {
  std::string name{};
  std::vector<double> values{};
  bool hatched{false};
  std::optional<std::uint8_t> color_index{};

  bool operator==(const ChartSeries&) const = default;
};

struct ChartBlock {
  ChartKind chart_kind{ChartKind::bar};
  std::string title{};
  std::string unit{};
  bool stacked{false};  ///< True for explicit `"stacked": true` or `"stacked_area"` / `"stacked_bar"` variants.
  std::vector<std::string> labels{};
  std::vector<ChartSeries> series{};

  bool operator==(const ChartBlock&) const = default;
};

struct TabItem {
  std::string label{};
  std::string badge{};
  std::string content{};  ///< Raw Markdown body laid out recursively by `markdown_layout`.

  bool operator==(const TabItem&) const = default;
};

struct TabsBlock {
  std::string title{};
  std::vector<TabItem> tabs{};

  bool operator==(const TabsBlock&) const = default;
};

struct StepItem {
  std::string title{};
  std::string detail{};
  std::string meta{};
  StepStatus status{StepStatus::pending};

  bool operator==(const StepItem&) const = default;
};

struct StepsBlock {
  std::string title{};
  std::vector<StepItem> steps{};

  bool operator==(const StepsBlock&) const = default;
};

struct CardItem {
  std::string title{};
  std::string badge{};
  std::string subtitle{};
  std::vector<std::string> points{};
  std::string footer{};
  SemanticTone tone{SemanticTone::neutral};
  bool recommended{false};

  bool operator==(const CardItem&) const = default;
};

struct CardsBlock {
  std::string title{};
  int columns{0};  ///< 0 = automatic responsive column count (2 or 3).
  std::vector<CardItem> items{};

  bool operator==(const CardsBlock&) const = default;
};

struct ActionItem {
  std::string label{};
  ActionKind kind{ActionKind::send};
  std::string value{};
  bool primary{false};

  bool operator==(const ActionItem&) const = default;
};

struct ActionsBlock {
  std::string prompt{};
  std::vector<ActionItem> items{};

  bool operator==(const ActionsBlock&) const = default;
};

using IuiVariant =
    std::variant<std::monostate, MetricsBlock, ChartBlock, TabsBlock, StepsBlock, CardsBlock, ActionsBlock>;

struct IuiBlock {
  IuiKind kind{IuiKind::unknown};
  IuiVariant data{};

  bool operator==(const IuiBlock&) const = default;

  [[nodiscard]] bool valid() const noexcept {
    return kind != IuiKind::unknown && !std::holds_alternative<std::monostate>(data);
  }
};

/// True when `lang` is an explicit `ui` / `ui:*` / `ui-*` tag or a recognized Intelligent UI alias.
[[nodiscard]] bool is_iui_fence_language(std::string_view lang) noexcept;

/// True when an unclosed streaming fence should display the Intelligent UI streaming placeholder.
/// Explicit `ui`/`ui:*` tags always stream as IUI; bare aliases stream as IUI once structured syntax starts.
[[nodiscard]] bool should_stream_as_iui(std::string_view lang, std::string_view partial_body) noexcept;

/// Resolve the logical IUI component kind from fence language tag (and optional JSON `"type"` peek).
[[nodiscard]] IuiKind detect_iui_kind(std::string_view lang, std::string_view body = {}) noexcept;

/// Quiet display label for a parsed Intelligent UI block (e.g. "Metrics", "Chart").
[[nodiscard]] std::string_view iui_badge(IuiKind kind) noexcept;

/// Streaming badge text for an unclosed Intelligent UI fence (e.g. "Metrics · streaming…").
[[nodiscard]] std::string_view streaming_badge(std::string_view lang, std::string_view partial_body) noexcept;

/// Best-effort partial hint extractor for streaming Intelligent UI blocks (never fails on partial JSON).
/// Truncates long hints strictly on valid UTF-8 codepoint boundaries (<= 42 bytes per hint).
[[nodiscard]] std::vector<std::string> extract_streaming_hints(std::string_view partial_body,
                                                               std::size_t max_hints = 4U);

/// Parse a closed Intelligent UI fenced block. Returns `IuiKind::unknown` on invalid schema for safe code fallback.
[[nodiscard]] IuiBlock parse_iui(std::string_view lang, std::string_view source);

}  // namespace orangutan::vkui::iui
