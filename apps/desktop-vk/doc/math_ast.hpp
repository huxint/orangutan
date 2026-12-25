#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include "text/text_types.hpp"

namespace orangutan::vkui::math {

/// Hard bounds on parsed TeX matrix dimensions to prevent OOM from adversarial inputs.
inline constexpr std::size_t kMaxMatrixRows = 64U;
inline constexpr std::size_t kMaxMatrixCols = 64U;
inline constexpr std::size_t kMaxMatrixCells = 1024U;

/// TeX math atom classes driving inter-atom spacing (TeXbook Chapter 18).
enum class AtomClass : std::uint8_t {
  ord = 0,
  op,
  bin,
  rel,
  open,
  close,
  punct,
  inner,
};

/// TeX math rendering style hierarchy.
enum class MathDisplayStyle : std::uint8_t {
  display = 0,
  text,
  script,
  script_script,
};

/// Math alphabet style mapped onto Unicode Mathematical Alphanumeric Symbols (U+1D400..U+1D7FF + BMP holes).
enum class MathAlphabet : std::uint8_t {
  normal = 0,
  roman,
  bold,
  italic,
  bold_italic,
  blackboard,
  calligraphic,
  fraktur,
  sans,
  monospace,
};

/// Grid environment kinds supported by `MatrixNode`.
enum class MatrixKind : std::uint8_t {
  matrix = 0,
  pmatrix,
  bmatrix,
  Bmatrix,
  vmatrix,
  Vmatrix,
  smallmatrix,
  cases,
  dcases,
  aligned,
  gathered,
  array,
};

struct MathNode;

struct SymbolNode {
  char32_t codepoint{0};
  AtomClass atom_class{AtomClass::ord};
  bool movable_limits{false};
  bool is_large_op{false};
  bool operator==(const SymbolNode&) const = default;
};

struct OperatorNameNode {
  std::string text{};
  bool movable_limits{false};
  bool operator==(const OperatorNameNode&) const = default;
};

struct TextNode {
  std::string utf8{};
  FontStyle style{FontStyle::regular};
  bool operator==(const TextNode&) const = default;
};

struct SpaceNode {
  float em{0.0F};
  bool operator==(const SpaceNode&) const = default;
};

struct RowNode {
  std::vector<MathNode> items{};
  bool operator==(const RowNode&) const = default;
};

struct FractionNode {
  std::vector<MathNode> num{};
  std::vector<MathNode> denom{};
  bool has_bar{true};
  int style_override{0};  ///< 0 = inherit, +1 = force display (\dfrac/\dbinom), -1 = force text (\tfrac/\tbinom).
  char32_t left_delim{0};
  char32_t right_delim{0};
  bool operator==(const FractionNode&) const = default;
};

struct RadicalNode {
  std::vector<MathNode> degree{};
  std::vector<MathNode> body{};
  bool operator==(const RadicalNode&) const = default;
};

struct ScriptNode {
  std::vector<MathNode> base{};
  std::vector<MathNode> sub{};
  std::vector<MathNode> sup{};
  int limits_mode{0};  ///< 0 = auto from base, +1 = forced \limits, -1 = forced \nolimits.
  bool operator==(const ScriptNode&) const = default;
};

struct DelimitedNode {
  char32_t left_delim{0};   ///< 0 = invisible delimiter (\left.).
  char32_t right_delim{0};  ///< 0 = invisible delimiter (\right.).
  std::vector<MathNode> body{};
  float fixed_scale{0.0F};  ///< 0 = stretch to body (\left...\right); > 0 = manual \big/\Big/\bigg/\Bigg multiplier.
  bool operator==(const DelimitedNode&) const = default;
};

struct AccentNode {
  char32_t accent_cp{0};
  std::vector<MathNode> base{};
  bool stretchable{false};
  bool is_overbar{false};
  bool is_underbar{false};
  bool is_under{false};
  bool operator==(const AccentNode&) const = default;
};

struct MatrixNode {
  MatrixKind kind{MatrixKind::matrix};
  std::vector<char> col_aligns{};  ///< 'l', 'c', or 'r' per column (optional; defaults per environment).
  std::vector<bool> vlines{};      ///< vertical rules before col i (size cols + 1 when specified by array).
  std::vector<std::vector<std::vector<MathNode>>> rows{};
  bool operator==(const MatrixNode&) const = default;
};

struct StyleNode {
  MathDisplayStyle style{MathDisplayStyle::text};
  std::vector<MathNode> body{};
  bool operator==(const StyleNode&) const = default;
};

struct PhantomNode {
  std::vector<MathNode> body{};
  bool keep_width{true};
  bool keep_height{true};
  bool operator==(const PhantomNode&) const = default;
};

/// Unrecognized or unsupported TeX command preserved verbatim for visible error rendering (mono + red wavy underline).
struct ErrorNode {
  std::string raw{};
  bool operator==(const ErrorNode&) const = default;
};

using MathVariant = std::variant<SymbolNode,
                                 OperatorNameNode,
                                 TextNode,
                                 SpaceNode,
                                 RowNode,
                                 FractionNode,
                                 RadicalNode,
                                 std::unique_ptr<ScriptNode>,
                                 DelimitedNode,
                                 AccentNode,
                                 std::unique_ptr<MatrixNode>,
                                 StyleNode,
                                 PhantomNode,
                                 ErrorNode>;

struct MathNode {
  MathVariant value;

  [[nodiscard]] bool operator==(const MathNode& other) const {
    if (value.index() != other.value.index()) {
      return false;
    }
    return std::visit(
        [&other](const auto& lhs) -> bool {
          using T = std::decay_t<decltype(lhs)>;
          const auto& rhs = std::get<T>(other.value);
          if constexpr (std::is_same_v<T, std::unique_ptr<ScriptNode>> ||
                        std::is_same_v<T, std::unique_ptr<MatrixNode>>) {
            if (!lhs || !rhs) {
              return lhs == rhs;
            }
            return *lhs == *rhs;
          } else {
            return lhs == rhs;
          }
        },
        value);
  }

  template <typename T>
  [[nodiscard]] bool is() const noexcept {
    if constexpr (std::is_same_v<T, ScriptNode> || std::is_same_v<T, MatrixNode>) {
      const auto* ptr = std::get_if<std::unique_ptr<T>>(&value);
      return ptr != nullptr && *ptr != nullptr;
    } else {
      return std::holds_alternative<T>(value);
    }
  }

  template <typename T>
  [[nodiscard]] const T* as() const noexcept {
    if constexpr (std::is_same_v<T, ScriptNode> || std::is_same_v<T, MatrixNode>) {
      const auto* ptr = std::get_if<std::unique_ptr<T>>(&value);
      return (ptr != nullptr) ? ptr->get() : nullptr;
    } else {
      return std::get_if<T>(&value);
    }
  }
};

/// Top-level parsed TeX math expression with optional right-aligned `\tag{...}` equation number.
struct MathDocument {
  std::vector<MathNode> body;
  std::vector<MathNode> tag;
  bool tag_starred{false};
  bool operator==(const MathDocument&) const = default;
};

/// Map a Latin/Greek letter or digit into the requested Unicode Mathematical Alphanumeric codepoint.
[[nodiscard]] char32_t map_math_alphabet(char32_t cp, MathAlphabet alpha) noexcept;

/// Parse a TeX math expression into a pure value AST without throwing or dropping unknown commands.
[[nodiscard]] MathDocument parse_math(std::string_view tex);

}  // namespace orangutan::vkui::math
