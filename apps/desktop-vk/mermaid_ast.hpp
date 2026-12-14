#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace orangutan::vkui::mermaid {

enum class DiagramKind : std::uint8_t {
  unknown = 0,
  flowchart,
  sequence,
  state,
};

enum class FlowDirection : std::uint8_t {
  td = 0,  ///< Top-to-down (TD / TB)
  bt,      ///< Bottom-to-top
  lr,      ///< Left-to-right
  rl,      ///< Right-to-left
};

enum class NodeShape : std::uint8_t {
  rect = 0,       ///< [label]
  rounded,        ///< (label) or state box
  stadium,        ///< ([label])
  diamond,        ///< {label} or <<choice>>
  circle,         ///< ((label))
  double_circle,  ///< (((label)))
  cylinder,       ///< [(label)]
  subroutine,     ///< [[label]]
  hexagon,        ///< {{label}}
  parallelogram,  ///< [/label/]
  start_dot,      ///< State diagram [*] source
  end_bullseye,   ///< State diagram [*] target
};

enum class EdgeStyle : std::uint8_t {
  solid = 0,
  dashed,
  thick,
};

enum class ArrowHead : std::uint8_t {
  none = 0,
  normal,  ///< Filled triangular arrow
  open,    ///< Open chevron arrow
  cross,   ///< X terminator
  circle,  ///< Small circle endpoint
};

struct FlowNode {
  std::string id{};
  std::string label{};
  NodeShape shape{NodeShape::rect};
  std::string subgraph_id{};
  std::vector<std::string> descriptions{};  ///< State diagram `s1 : detail` lines.
  bool explicit_def{false};                 ///< True once defined with an explicit shape/label.

  bool operator==(const FlowNode&) const = default;
};

struct FlowEdge {
  std::string from{};
  std::string to{};
  std::string label{};
  EdgeStyle style{EdgeStyle::solid};
  ArrowHead start_arrow{ArrowHead::none};
  ArrowHead end_arrow{ArrowHead::normal};

  bool operator==(const FlowEdge&) const = default;
};

struct FlowSubgraph {
  std::string id{};
  std::string title{};
  std::string parent_id{};
  std::optional<FlowDirection> direction{};

  bool operator==(const FlowSubgraph&) const = default;
};

struct FlowNote {
  std::string target_id{};
  std::string text{};
  bool on_left{false};

  bool operator==(const FlowNote&) const = default;
};

struct FlowchartDiagram {
  DiagramKind kind{DiagramKind::flowchart};  ///< flowchart or state
  FlowDirection direction{FlowDirection::td};
  std::vector<FlowNode> nodes{};
  std::vector<FlowEdge> edges{};
  std::vector<FlowSubgraph> subgraphs{};
  std::vector<FlowNote> notes{};

  bool operator==(const FlowchartDiagram&) const = default;
};

struct SeqParticipant {
  std::string id{};
  std::string label{};
  bool is_actor{false};

  bool operator==(const SeqParticipant&) const = default;
};

struct SeqMessage {
  std::size_t from{0U};
  std::size_t to{0U};
  std::string label{};
  bool dashed{false};
  ArrowHead start_arrow{ArrowHead::none};
  ArrowHead end_arrow{ArrowHead::normal};
  std::uint32_t number{0U};  ///< 1-based when autonumber is enabled; 0 otherwise.

  bool operator==(const SeqMessage&) const = default;
};

enum class SeqNotePlacement : std::uint8_t {
  left_of = 0,
  right_of,
  over,
};

struct SeqNote {
  SeqNotePlacement placement{SeqNotePlacement::right_of};
  std::size_t p0{0U};
  std::size_t p1{0U};
  std::string text{};

  bool operator==(const SeqNote&) const = default;
};

using SeqStep = std::variant<SeqMessage, SeqNote>;

enum class SeqFragmentKind : std::uint8_t {
  loop_box = 0,
  alt_box,
  opt_box,
  par_box,
  critical_box,
  break_box,
  rect_box,
};

struct SeqFragmentSection {
  std::size_t start_step{0U};
  std::string label{};

  bool operator==(const SeqFragmentSection&) const = default;
};

struct SeqFragment {
  SeqFragmentKind kind{SeqFragmentKind::loop_box};
  std::string label{};
  std::size_t start_step{0U};
  std::size_t end_step{0U};  ///< Exclusive step index.
  std::uint32_t depth{0U};
  std::vector<SeqFragmentSection> sections{};

  bool operator==(const SeqFragment&) const = default;
};

struct SeqActivation {
  std::size_t participant{0U};
  std::size_t start_step{0U};
  std::size_t end_step{0U};  ///< Exclusive step index (clamped >= start_step + 1).
  std::uint32_t depth{0U};

  bool operator==(const SeqActivation&) const = default;
};

struct SequenceDiagram {
  std::vector<SeqParticipant> participants{};
  std::vector<SeqStep> steps{};
  std::vector<SeqFragment> fragments{};
  std::vector<SeqActivation> activations{};
  bool autonumber{false};

  bool operator==(const SequenceDiagram&) const = default;
};

using DiagramVariant = std::variant<std::monostate, FlowchartDiagram, SequenceDiagram>;

struct MermaidDiagram {
  DiagramKind kind{DiagramKind::unknown};
  DiagramVariant data{};

  bool operator==(const MermaidDiagram&) const = default;

  [[nodiscard]] bool valid() const noexcept {
    return kind != DiagramKind::unknown && !std::holds_alternative<std::monostate>(data);
  }
};

/// Human-readable short badge tag for a parsed diagram kind (e.g. "mermaid · flowchart").
[[nodiscard]] std::string_view diagram_badge(DiagramKind kind) noexcept;

/// Parse a Mermaid source block (flowchart/graph, sequenceDiagram, stateDiagram[-v2]).
/// Returns `DiagramKind::unknown` for unsupported diagram types or empty/unparseable sources.
[[nodiscard]] MermaidDiagram parse_mermaid(std::string_view source);

}  // namespace orangutan::vkui::mermaid
