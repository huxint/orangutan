#include "doc/math_ast.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <oran/core/enum_names.hpp>

#include "doc/doc_text_util.hpp"
#include "doc/math_tables.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::math {
namespace {

constexpr int kMaxMathDepth = 32;

struct ScopedCounter {
  int& count;
  explicit ScopedCounter(int& target) noexcept : count{target} {
    ++count;
  }
  ScopedCounter(const ScopedCounter&) = delete;
  ScopedCounter& operator=(const ScopedCounter&) = delete;
  ~ScopedCounter() noexcept {
    --count;
  }
};

[[nodiscard]] std::optional<MatrixKind> parse_matrix_env_name(std::string_view env) noexcept {
  if (const auto canonical = core::parse_enum<MatrixKind>(env); canonical.has_value()) {
    return canonical;
  }
  if (env == "align" || env == "align*" || env == "split" || env == "eqnarray" || env == "eqnarray*") {
    return MatrixKind::aligned;
  }
  if (env == "gather" || env == "gather*" || env == "multline" || env == "multline*") {
    return MatrixKind::gathered;
  }
  return std::nullopt;
}

class MathParser {
public:
  explicit MathParser(std::string_view src) noexcept : src_{src} {}

  [[nodiscard]] MathDocument parse_document() {
    MathDocument doc{};
    doc.body = parse_sequence(MathAlphabet::normal, 0, StopMode::eof);
    doc.tag = std::move(tag_);
    doc.tag_starred = tag_starred_;
    return doc;
  }

private:
  enum class StopMode : std::uint8_t {
    eof = 0,
    brace,
    right_delim,
    end_env,
    bracket,
  };

  struct StopResult {
    bool hit_ampersand{false};
    bool hit_row_break{false};
    bool hit_end_env{false};
    bool hit_right{false};
    char32_t right_delim{0};
  };

  void skip_ws_and_comments() noexcept {
    while (pos_ < src_.size()) {
      if (is_ascii_space(src_[pos_])) {
        ++pos_;
      } else if (src_[pos_] == '%') {
        while (pos_ < src_.size() && src_[pos_] != '\n') {
          ++pos_;
        }
      } else {
        break;
      }
    }
  }

  [[nodiscard]] std::string_view read_control_sequence() noexcept {
    // Assumes src_[pos_] == '\\'
    ++pos_;
    if (pos_ >= src_.size()) {
      return {};
    }
    if (is_ascii_alpha(src_[pos_])) {
      const std::size_t start = pos_;
      while (pos_ < src_.size() && is_ascii_alpha(src_[pos_])) {
        ++pos_;
      }
      return src_.substr(start, pos_ - start);
    }
    const std::string_view single = src_.substr(pos_, 1);
    ++pos_;
    return single;
  }

  /// Read raw balanced brace text `{ ... }` (used for `\text{...}`, `\begin{...}`, `\operatorname{...}`).
  [[nodiscard]] std::string read_braced_raw() {
    skip_ws_and_comments();
    if (pos_ >= src_.size()) {
      return {};
    }
    if (src_[pos_] != '{') {
      const std::size_t len = decode_utf8_codepoint(src_, pos_).len;
      const std::string out{src_.substr(pos_, len)};
      pos_ += len;
      return out;
    }
    ++pos_;
    std::string out;
    int brace_depth = 1;
    while (pos_ < src_.size() && brace_depth > 0) {
      const char ch = src_[pos_];
      if (ch == '\\' && pos_ + 1 < src_.size()) {
        const char nx = src_[pos_ + 1];
        if (nx == '\\') {
          // Consume escaped backslash pairs together so `\\}` still closes the brace.
          out.append("\\\\");
          pos_ += 2;
          continue;
        }
        if (nx == '{' || nx == '}' || nx == '%' || nx == '$' || nx == '&' || nx == '_' || nx == '#') {
          out.push_back(nx);
          pos_ += 2;
          continue;
        }
      }
      if (ch == '{') {
        ++brace_depth;
        out.push_back(ch);
        ++pos_;
      } else if (ch == '}') {
        --brace_depth;
        if (brace_depth > 0) {
          out.push_back(ch);
        }
        ++pos_;
      } else {
        out.push_back(ch);
        ++pos_;
      }
    }
    return out;
  }

  /// Read a delimiter token after `\left`, `\right`, `\big`, `\Big`, `\bigg`, `\Bigg`, `\middle`.
  [[nodiscard]] char32_t read_delimiter() noexcept {
    skip_ws_and_comments();
    if (pos_ >= src_.size()) {
      return 0;
    }
    const char ch = src_[pos_];
    if (ch == '.') {
      ++pos_;
      return 0;  // Invisible delimiter
    }
    if (ch == '(' || ch == ')' || ch == '[' || ch == ']' || ch == '|' || ch == '/' || ch == '<' || ch == '>') {
      ++pos_;
      if (ch == '<') {
        return U'\u27E8';
      }
      if (ch == '>') {
        return U'\u27E9';
      }
      return static_cast<char32_t>(static_cast<unsigned char>(ch));
    }
    if (ch == '\\') {
      const std::size_t save = pos_;
      const std::string_view cmd = read_control_sequence();
      if (const char32_t cp = find_delimiter_cmd(cmd); cp != 0) {
        return cp;
      }
      // Unrecognized token after delimiter command: rewind so caller doesn't drop it.
      pos_ = save;
      return 0;
    }
    return 0;
  }

  /// Parse a single mandatory TeX argument: either `{ ... }` or one single atom.
  [[nodiscard]] std::vector<MathNode> parse_arg(MathAlphabet alpha, int depth) {
    skip_ws_and_comments();
    if (pos_ >= src_.size() || depth >= kMaxMathDepth) {
      return {};
    }
    if (src_[pos_] == '{') {
      ++pos_;
      return parse_sequence(alpha, depth + 1, StopMode::brace);
    }
    if (auto atom = parse_atom(alpha, depth + 1); atom.has_value()) {
      std::vector<MathNode> out;
      out.push_back(std::move(*atom));
      return out;
    }
    return {};
  }

  /// Parse a sequence of math items until the active `StopMode` terminator (or infix `\over`/`\choose`/`\atop`).
  [[nodiscard]] std::vector<MathNode> parse_sequence(MathAlphabet alpha,
                                                     int depth,
                                                     StopMode stop,
                                                     StopResult* stop_out = nullptr,
                                                     bool stop_on_amp = false,
                                                     bool stop_on_row_break = false) {
    std::vector<MathNode> items;
    if (depth > kMaxMathDepth) {
      return items;
    }

    std::optional<ScopedCounter> brace_guard;
    if (stop == StopMode::brace) {
      brace_guard.emplace(open_braces_);
    }
    std::optional<ScopedCounter> env_guard;
    if (stop == StopMode::end_env) {
      env_guard.emplace(open_envs_);
    }
    std::optional<ScopedCounter> amp_guard;
    if (stop_on_amp) {
      amp_guard.emplace(open_amp_cells_);
    }
    std::optional<ScopedCounter> row_guard;
    if (stop_on_row_break) {
      row_guard.emplace(open_row_breaks_);
    }

    MathAlphabet cur_alpha = alpha;
    std::optional<MathDisplayStyle> active_style;

    // Optional infix fraction capture (`a \over b`, `n \choose k`, `a \atop b`).
    bool saw_infix = false;
    bool infix_bar = true;
    char32_t infix_left = 0;
    char32_t infix_right = 0;
    std::vector<MathNode> infix_num;

    auto wrap_style = [&active_style](std::vector<MathNode> seq) -> std::vector<MathNode> {
      if (active_style.has_value()) {
        std::vector<MathNode> wrapped;
        wrapped.push_back(MathNode{.value = StyleNode{.style = *active_style, .body = std::move(seq)}});
        return wrapped;
      }
      return seq;
    };

    while (pos_ < src_.size()) {
      skip_ws_and_comments();
      if (pos_ >= src_.size()) {
        break;
      }

      const char ch = src_[pos_];
      if (ch == '}') {
        if (stop == StopMode::brace) {
          ++pos_;
          break;
        }
        if (stop == StopMode::right_delim && open_braces_ > 0) {
          // Leave `}` for the enclosing braced group instead of swallowing it into an unclosed `\left`.
          break;
        }
      }
      if (stop == StopMode::bracket && ch == ']') {
        ++pos_;
        break;
      }
      if (ch == '&') {
        if (stop_on_amp) {
          ++pos_;
          if (stop_out != nullptr) {
            stop_out->hit_ampersand = true;
          }
          break;
        }
        if (stop == StopMode::right_delim && open_amp_cells_ > 0) {
          break;
        }
      }

      // Peek for control sequences that terminate the current sequence or switch style/infix.
      if (ch == '\\') {
        const std::size_t save = pos_;
        const std::string_view cmd = read_control_sequence();

        if (cmd == "\\" || cmd == "cr") {
          if (stop == StopMode::right_delim && open_row_breaks_ > 0) {
            pos_ = save;
            break;
          }
          // Optional `[skip]` height argument after `\\[4pt]`.
          skip_ws_and_comments();
          if (pos_ < src_.size() && src_[pos_] == '[') {
            const std::size_t end_br = src_.find(']', pos_ + 1);
            if (end_br != std::string_view::npos && end_br - pos_ <= 16) {
              pos_ = end_br + 1;
            }
          }
          if (stop_on_row_break) {
            if (stop_out != nullptr) {
              stop_out->hit_row_break = true;
            }
            break;
          }
          // Outside environments, treat `\\` as a slight separator rather than an error.
          items.push_back(MathNode{.value = SpaceNode{.em = 0.5F}});
          continue;
        }

        if (cmd == "right") {
          if (stop == StopMode::right_delim) {
            const char32_t rd = read_delimiter();
            if (stop_out != nullptr) {
              stop_out->hit_right = true;
              stop_out->right_delim = rd;
            }
            break;
          }
          // Stray `\right` outside `\left`: consume its delimiter cleanly.
          const char32_t rd = read_delimiter();
          if (rd != 0) {
            items.push_back(MathNode{.value = SymbolNode{.codepoint = rd, .atom_class = AtomClass::close}});
          }
          continue;
        }

        if (cmd == "end") {
          if (stop == StopMode::end_env) {
            static_cast<void>(read_braced_raw());
            if (stop_out != nullptr) {
              stop_out->hit_end_env = true;
            }
            break;
          }
          if (stop == StopMode::right_delim && open_envs_ > 0) {
            pos_ = save;
            break;
          }
          const std::string env = read_braced_raw();
          items.push_back(MathNode{.value = ErrorNode{.raw = "\\end{" + env + "}"}});
          continue;
        }

        if (cmd == "over" || cmd == "choose" || cmd == "atop") {
          if (!saw_infix) {
            saw_infix = true;
            infix_bar = (cmd == "over");
            infix_left = (cmd == "choose") ? U'(' : 0;
            infix_right = (cmd == "choose") ? U')' : 0;
            infix_num = std::move(items);
            items.clear();
          }
          continue;
        }

        if (cmd == "displaystyle") {
          active_style = MathDisplayStyle::display;
          continue;
        }
        if (cmd == "textstyle") {
          active_style = MathDisplayStyle::text;
          continue;
        }
        if (cmd == "scriptstyle") {
          active_style = MathDisplayStyle::script;
          continue;
        }
        if (cmd == "scriptscriptstyle") {
          active_style = MathDisplayStyle::script_script;
          continue;
        }

        // Legacy TeX font switches inside groups: `{\rm d}`, `{\bf x}`, `{\it f}`, `{\cal L}`.
        if (cmd == "rm") {
          cur_alpha = MathAlphabet::roman;
          continue;
        }
        if (cmd == "bf") {
          cur_alpha = MathAlphabet::bold;
          continue;
        }
        if (cmd == "it") {
          cur_alpha = MathAlphabet::italic;
          continue;
        }
        if (cmd == "cal") {
          cur_alpha = MathAlphabet::calligraphic;
          continue;
        }
        if (cmd == "sf") {
          cur_alpha = MathAlphabet::sans;
          continue;
        }
        if (cmd == "tt") {
          cur_alpha = MathAlphabet::monospace;
          continue;
        }

        // Equation tag: `\tag{1}` or `\tag*{[1]}` (extracted to MathDocument::tag).
        if (cmd == "tag") {
          bool starred = false;
          if (pos_ < src_.size() && src_[pos_] == '*') {
            starred = true;
            ++pos_;
          }
          tag_ = parse_arg(MathAlphabet::roman, depth + 1);
          tag_starred_ = starred;
          continue;
        }

        // `\nonumber` / `\notag` / `\label{...}`: non-visual metadata commands.
        if (cmd == "nonumber" || cmd == "notag") {
          continue;
        }
        if (cmd == "label") {
          static_cast<void>(read_braced_raw());
          continue;
        }

        // Rewind to parse as a normal atom + optional scripts.
        pos_ = save;
      }

      // Stray `}` at top level: consume without infinite loop.
      if (ch == '}') {
        ++pos_;
        continue;
      }

      // Bare script with empty base (e.g., `{}_n C_k` or `^2`).
      if (ch == '^' || ch == '_' || ch == '\'') {
        MathNode script = parse_scripts(std::nullopt, cur_alpha, depth);
        items.push_back(std::move(script));
        continue;
      }

      auto atom = parse_atom(cur_alpha, depth);
      if (!atom.has_value()) {
        // Safety fallback to guarantee forward progress.
        ++pos_;
        continue;
      }

      // Check for trailing `\limits` / `\nolimits`, prime `'`, subscript `_`, or superscript `^`.
      items.push_back(attach_scripts_if_present(std::move(*atom), cur_alpha, depth));
    }

    if (saw_infix) {
      FractionNode fn{
          .num = std::move(infix_num),
          .denom = std::move(items),
          .has_bar = infix_bar,
          .style_override = 0,
          .left_delim = infix_left,
          .right_delim = infix_right,
      };
      std::vector<MathNode> wrapped;
      wrapped.push_back(MathNode{.value = std::move(fn)});
      return wrap_style(std::move(wrapped));
    }
    return wrap_style(std::move(items));
  }

  [[nodiscard]] MathNode attach_scripts_if_present(MathNode base, MathAlphabet alpha, int depth) {
    int limits_mode = 0;
    // Consume optional `\limits` or `\nolimits` right after an operator.
    for (;;) {
      const std::size_t save = pos_;
      skip_ws_and_comments();
      if (pos_ < src_.size() && src_[pos_] == '\\') {
        const std::string_view cmd = read_control_sequence();
        if (cmd == "limits") {
          limits_mode = +1;
          continue;
        }
        if (cmd == "nolimits") {
          limits_mode = -1;
          continue;
        }
      }
      pos_ = save;
      break;
    }

    const std::size_t save_ws = pos_;
    skip_ws_and_comments();
    if (pos_ >= src_.size() || (src_[pos_] != '^' && src_[pos_] != '_' && src_[pos_] != '\'')) {
      pos_ = save_ws;
      if (limits_mode != 0) {
        auto sn = std::make_unique<ScriptNode>();
        sn->base.push_back(std::move(base));
        sn->limits_mode = limits_mode;
        return MathNode{.value = std::move(sn)};
      }
      return base;
    }
    return parse_scripts(std::move(base), alpha, depth, limits_mode);
  }

  [[nodiscard]] MathNode
  parse_scripts(std::optional<MathNode> base, MathAlphabet alpha, int depth, int limits_mode = 0) {
    auto sn = std::make_unique<ScriptNode>();
    sn->limits_mode = limits_mode;
    if (base.has_value()) {
      sn->base.push_back(std::move(*base));
    }

    while (pos_ < src_.size()) {
      const std::size_t save = pos_;
      skip_ws_and_comments();
      if (pos_ >= src_.size()) {
        pos_ = save;
        break;
      }
      const char ch = src_[pos_];
      if (ch == '\'') {
        while (pos_ < src_.size() && src_[pos_] == '\'') {
          sn->sup.push_back(MathNode{.value = SymbolNode{.codepoint = U'\u2032', .atom_class = AtomClass::ord}});
          ++pos_;
        }
        continue;
      }
      if (ch == '^') {
        ++pos_;
        auto arg = parse_arg(alpha, depth);
        for (auto& n : arg) {
          sn->sup.push_back(std::move(n));
        }
        continue;
      }
      if (ch == '_') {
        ++pos_;
        auto arg = parse_arg(alpha, depth);
        for (auto& n : arg) {
          sn->sub.push_back(std::move(n));
        }
        continue;
      }
      pos_ = save;
      break;
    }
    return MathNode{.value = std::move(sn)};
  }

  [[nodiscard]] std::optional<MathNode> parse_atom(MathAlphabet alpha, int depth) {
    skip_ws_and_comments();
    if (pos_ >= src_.size() || depth > kMaxMathDepth) {
      return std::nullopt;
    }

    const char ch = src_[pos_];

    // Braced group `{ ... }`
    if (ch == '{') {
      ++pos_;
      std::vector<MathNode> inner = parse_sequence(alpha, depth + 1, StopMode::brace);
      if (inner.size() == 1U) {
        return std::move(inner[0]);
      }
      return MathNode{.value = RowNode{.items = std::move(inner)}};
    }

    // Control sequence `\...`
    if (ch == '\\') {
      return parse_command(alpha, depth);
    }

    // Non-breaking space `~`
    if (ch == '~') {
      ++pos_;
      return MathNode{.value = SpaceNode{.em = 0.333F}};
    }

    // ASCII characters & UTF-8 codepoints
    const auto [cp, len] = decode_utf8_codepoint(src_, pos_);
    pos_ += len;

    if (cp == U'-') {
      return MathNode{.value = SymbolNode{.codepoint = U'\u2212', .atom_class = AtomClass::bin}};  // true minus −
    }
    if (cp == U'+') {
      return MathNode{.value = SymbolNode{.codepoint = U'+', .atom_class = AtomClass::bin}};
    }
    if (cp == U'*') {
      return MathNode{.value = SymbolNode{.codepoint = U'\u2217', .atom_class = AtomClass::bin}};  // math asterisk ∗
    }
    if (cp == U'=' || cp == U'<' || cp == U'>') {
      return MathNode{.value = SymbolNode{.codepoint = cp, .atom_class = AtomClass::rel}};
    }
    if (cp == U':') {
      return MathNode{.value = SymbolNode{.codepoint = U':', .atom_class = AtomClass::rel}};
    }
    if (cp == U'(' || cp == U'[') {
      return MathNode{.value = SymbolNode{.codepoint = cp, .atom_class = AtomClass::open}};
    }
    if (cp == U')' || cp == U']') {
      return MathNode{.value = SymbolNode{.codepoint = cp, .atom_class = AtomClass::close}};
    }
    if (cp == U',' || cp == U';') {
      return MathNode{.value = SymbolNode{.codepoint = cp, .atom_class = AtomClass::punct}};
    }
    if (cp == U'|') {
      return MathNode{.value = SymbolNode{.codepoint = U'|', .atom_class = AtomClass::ord}};
    }

    const char32_t mapped = map_math_alphabet(cp, alpha);
    return MathNode{.value = SymbolNode{.codepoint = mapped, .atom_class = AtomClass::ord}};
  }

  [[nodiscard]] std::optional<MathNode> parse_command(MathAlphabet alpha, int depth) {
    const std::string_view cmd = read_control_sequence();
    if (cmd.empty()) {
      return MathNode{.value = ErrorNode{.raw = "\\"}};
    }

    // Single-character escapes & spacing
    if (cmd == ",") {
      return MathNode{.value = SpaceNode{.em = 3.0F / 18.0F}};
    }
    if (cmd == ":" || cmd == ">") {
      return MathNode{.value = SpaceNode{.em = 4.0F / 18.0F}};
    }
    if (cmd == ";") {
      return MathNode{.value = SpaceNode{.em = 5.0F / 18.0F}};
    }
    if (cmd == "!") {
      return MathNode{.value = SpaceNode{.em = -3.0F / 18.0F}};
    }
    if (cmd == " ") {
      return MathNode{.value = SpaceNode{.em = 0.25F}};
    }
    if (cmd == "thinspace") {
      return MathNode{.value = SpaceNode{.em = 3.0F / 18.0F}};
    }
    if (cmd == "medspace") {
      return MathNode{.value = SpaceNode{.em = 4.0F / 18.0F}};
    }
    if (cmd == "thickspace") {
      return MathNode{.value = SpaceNode{.em = 5.0F / 18.0F}};
    }
    if (cmd == "enspace") {
      return MathNode{.value = SpaceNode{.em = 0.5F}};
    }
    if (cmd == "quad") {
      return MathNode{.value = SpaceNode{.em = 1.0F}};
    }
    if (cmd == "qquad") {
      return MathNode{.value = SpaceNode{.em = 2.0F}};
    }
    if (cmd == "{") {
      return MathNode{.value = SymbolNode{.codepoint = U'{', .atom_class = AtomClass::open}};
    }
    if (cmd == "}") {
      return MathNode{.value = SymbolNode{.codepoint = U'}', .atom_class = AtomClass::close}};
    }
    if (cmd == "|") {
      return MathNode{.value = SymbolNode{.codepoint = U'\u2016', .atom_class = AtomClass::ord}};
    }
    if (cmd == "%" || cmd == "$" || cmd == "&" || cmd == "#" || cmd == "_") {
      return MathNode{.value = SymbolNode{.codepoint = static_cast<char32_t>(static_cast<unsigned char>(cmd[0])),
                                          .atom_class = AtomClass::ord}};
    }

    // Fractions & binomials
    if (cmd == "frac" || cmd == "dfrac" || cmd == "tfrac" || cmd == "cfrac") {
      FractionNode fn{};
      fn.num = parse_arg(alpha, depth);
      fn.denom = parse_arg(alpha, depth);
      fn.has_bar = true;
      fn.style_override = (cmd == "dfrac" || cmd == "cfrac") ? +1 : (cmd == "tfrac" ? -1 : 0);
      return MathNode{.value = std::move(fn)};
    }
    if (cmd == "binom" || cmd == "dbinom" || cmd == "tbinom") {
      FractionNode fn{};
      fn.num = parse_arg(alpha, depth);
      fn.denom = parse_arg(alpha, depth);
      fn.has_bar = false;
      fn.style_override = (cmd == "dbinom") ? +1 : (cmd == "tbinom" ? -1 : 0);
      fn.left_delim = U'(';
      fn.right_delim = U')';
      return MathNode{.value = std::move(fn)};
    }

    // Radicals: `\sqrt{x}` and `\sqrt[n]{x}`
    if (cmd == "sqrt") {
      RadicalNode rn{};
      skip_ws_and_comments();
      if (pos_ < src_.size() && src_[pos_] == '[') {
        ++pos_;
        rn.degree = parse_sequence(alpha, depth + 1, StopMode::bracket);
      }
      rn.body = parse_arg(alpha, depth);
      return MathNode{.value = std::move(rn)};
    }

    // Auto-stretched delimiters: `\left <d> ... \right <d>`
    if (cmd == "left") {
      const char32_t ld = read_delimiter();
      StopResult sr{};
      std::vector<MathNode> body = parse_sequence(alpha, depth + 1, StopMode::right_delim, &sr);
      return MathNode{.value = DelimitedNode{
                          .left_delim = ld,
                          .right_delim = sr.hit_right ? sr.right_delim : 0,
                          .body = std::move(body),
                          .fixed_scale = 0.0F,
                      }};
    }

    // Manual delimiter sizing: `\big`, `\Big`, `\bigg`, `\Bigg` (+ l/r/m variants) and `\middle`
    if (cmd == "big" || cmd == "bigl" || cmd == "bigr" || cmd == "bigm" || cmd == "Big" || cmd == "Bigl" ||
        cmd == "Bigr" || cmd == "Bigm" || cmd == "bigg" || cmd == "biggl" || cmd == "biggr" || cmd == "biggm" ||
        cmd == "Bigg" || cmd == "Biggl" || cmd == "Biggr" || cmd == "Biggm" || cmd == "middle") {
      float scale = 1.25F;
      if (cmd.starts_with("Bigg")) {
        scale = 2.40F;
      } else if (cmd.starts_with("bigg")) {
        scale = 1.95F;
      } else if (cmd.starts_with("Big")) {
        scale = 1.55F;
      } else if (cmd == "middle") {
        scale = 1.55F;
      }
      const char32_t d = read_delimiter();
      return MathNode{.value = DelimitedNode{.left_delim = d, .right_delim = 0, .body = {}, .fixed_scale = scale}};
    }

    // Alphabet style wrappers
    auto parse_alphabet_cmd = [this, depth](MathAlphabet target) -> MathNode {
      std::vector<MathNode> inner = parse_arg(target, depth);
      if (inner.size() == 1U) {
        return std::move(inner[0]);
      }
      return MathNode{.value = RowNode{.items = std::move(inner)}};
    };
    if (cmd == "mathrm" || cmd == "mathup") {
      return parse_alphabet_cmd(MathAlphabet::roman);
    }
    if (cmd == "mathbf" || cmd == "boldsymbol" || cmd == "bm" || cmd == "symbf") {
      return parse_alphabet_cmd(MathAlphabet::bold);
    }
    if (cmd == "mathit") {
      return parse_alphabet_cmd(MathAlphabet::italic);
    }
    if (cmd == "mathbb" || cmd == "Bbb") {
      return parse_alphabet_cmd(MathAlphabet::blackboard);
    }
    if (cmd == "mathcal" || cmd == "mathscr") {
      return parse_alphabet_cmd(MathAlphabet::calligraphic);
    }
    if (cmd == "mathfrak") {
      return parse_alphabet_cmd(MathAlphabet::fraktur);
    }
    if (cmd == "mathsf") {
      return parse_alphabet_cmd(MathAlphabet::sans);
    }
    if (cmd == "mathtt") {
      return parse_alphabet_cmd(MathAlphabet::monospace);
    }

    // Prose text mode inside math (supports CJK + spaces cleanly via UI font)
    if (cmd == "text" || cmd == "textrm" || cmd == "mbox" || cmd == "hbox" || cmd == "textbf" || cmd == "textit" ||
        cmd == "texttt" || cmd == "textsf") {
      FontStyle fs = FontStyle::regular;
      if (cmd == "textbf") {
        fs = FontStyle::bold;
      } else if (cmd == "textit") {
        fs = FontStyle::italic;
      } else if (cmd == "texttt") {
        fs = FontStyle::mono;
      }
      return MathNode{.value = TextNode{.utf8 = read_braced_raw(), .style = fs}};
    }

    // Custom upright operator name: `\operatorname{ReLU}` or `\operatorname*{argmin}`
    if (cmd == "operatorname") {
      bool movable = false;
      if (pos_ < src_.size() && src_[pos_] == '*') {
        movable = true;
        ++pos_;
      }
      return MathNode{.value = OperatorNameNode{.text = read_braced_raw(), .movable_limits = movable}};
    }

    // `\bmod` and `\pmod{m}`
    if (cmd == "bmod") {
      return MathNode{.value = OperatorNameNode{.text = "mod", .movable_limits = false}};
    }
    if (cmd == "pmod") {
      RowNode row{};
      row.items.push_back(MathNode{.value = SpaceNode{.em = 0.5F}});
      row.items.push_back(MathNode{.value = SymbolNode{.codepoint = U'(', .atom_class = AtomClass::open}});
      row.items.push_back(MathNode{.value = OperatorNameNode{.text = "mod", .movable_limits = false}});
      row.items.push_back(MathNode{.value = SpaceNode{.em = 0.25F}});
      for (auto& n : parse_arg(alpha, depth)) {
        row.items.push_back(std::move(n));
      }
      row.items.push_back(MathNode{.value = SymbolNode{.codepoint = U')', .atom_class = AtomClass::close}});
      return MathNode{.value = std::move(row)};
    }

    // `\overset{top}{base}` and `\underset{bot}{base}`
    if (cmd == "overset" || cmd == "underset") {
      auto script = parse_arg(alpha, depth);
      auto base = parse_arg(alpha, depth);
      auto sn = std::make_unique<ScriptNode>();
      sn->base = std::move(base);
      sn->limits_mode = +1;
      if (cmd == "overset") {
        sn->sup = std::move(script);
      } else {
        sn->sub = std::move(script);
      }
      return MathNode{.value = std::move(sn)};
    }

    // `\substack{a \\ b}` -> compact single-column centered matrix (`&` does not terminate lines)
    if (cmd == "substack") {
      skip_ws_and_comments();
      if (pos_ < src_.size() && src_[pos_] == '{') {
        ++pos_;
        auto mn = std::make_unique<MatrixNode>();
        mn->kind = MatrixKind::smallmatrix;
        for (;;) {
          StopResult sr{};
          std::vector<MathNode> line =
              parse_sequence(alpha, depth + 1, StopMode::brace, &sr, /*stop_on_amp=*/false, /*stop_on_row_break=*/true);
          if ((!line.empty() || sr.hit_row_break) && mn->rows.size() < kMaxMatrixRows) {
            std::vector<std::vector<MathNode>> row;
            row.push_back(std::move(line));
            mn->rows.push_back(std::move(row));
          }
          if (!sr.hit_row_break) {
            break;
          }
        }
        return MathNode{.value = std::move(mn)};
      }
      return MathNode{.value = RowNode{.items = parse_arg(alpha, depth)}};
    }

    // `\phantom{...}`, `\hphantom{...}`, `\vphantom{...}`
    if (cmd == "phantom" || cmd == "hphantom" || cmd == "vphantom") {
      return MathNode{.value = PhantomNode{
                          .body = parse_arg(alpha, depth),
                          .keep_width = (cmd != "vphantom"),
                          .keep_height = (cmd != "hphantom"),
                      }};
    }

    // `\not` negation combinator (`\not=`, `\not\in`, `\not\subset`, ...)
    if (cmd == "not") {
      const std::size_t save = pos_;
      if (auto next = parse_atom(alpha, depth + 1); next.has_value()) {
        if (const auto* sym = next->as<SymbolNode>(); sym != nullptr) {
          if (const char32_t neg = negate_symbol(sym->codepoint); neg != 0) {
            return MathNode{.value = SymbolNode{.codepoint = neg, .atom_class = sym->atom_class}};
          }
        }
      }
      pos_ = save;
      return MathNode{.value = SymbolNode{.codepoint = U'/', .atom_class = AtomClass::rel}};
    }

    // Accents & horizontal decorations
    if (const AccentEntry* acc = find_accent(cmd); acc != nullptr) {
      return MathNode{.value = AccentNode{
                          .accent_cp = acc->cp,
                          .base = parse_arg(alpha, depth),
                          .stretchable = acc->stretchable,
                          .is_overbar = acc->is_overbar,
                          .is_underbar = acc->is_underbar,
                          .is_under = acc->is_under,
                      }};
    }

    // Environments: `\begin{matrix|pmatrix|bmatrix|Bmatrix|vmatrix|Vmatrix|smallmatrix|cases|aligned|gathered|array}`
    if (cmd == "begin") {
      const std::string env = read_braced_raw();
      const auto kind = parse_matrix_env_name(env);
      if (!kind.has_value()) {
        return MathNode{.value = ErrorNode{.raw = "\\begin{" + env + "}"}};
      }
      auto mn = std::make_unique<MatrixNode>();
      mn->kind = *kind;
      if (*kind == MatrixKind::array) {
        const std::string spec = read_braced_raw();
        bool next_vline = false;
        for (const char c : spec) {
          if (c == '|') {
            next_vline = true;
          } else if ((c == 'l' || c == 'c' || c == 'r') && mn->col_aligns.size() < kMaxMatrixCols) {
            mn->vlines.push_back(next_vline);
            next_vline = false;
            mn->col_aligns.push_back(c);
          }
        }
        mn->vlines.push_back(next_vline);
      }

      std::vector<std::vector<MathNode>> cur_row;
      std::size_t total_cells = 0U;
      while (pos_ < src_.size()) {
        StopResult sr{};
        std::vector<MathNode> cell =
            parse_sequence(alpha, depth + 1, StopMode::end_env, &sr, /*stop_on_amp=*/true, /*stop_on_row_break=*/true);
        const bool can_add_row = mn->rows.size() < kMaxMatrixRows;
        const bool can_add_cell = can_add_row && cur_row.size() < kMaxMatrixCols && total_cells < kMaxMatrixCells;
        if (sr.hit_ampersand) {
          if (can_add_cell) {
            cur_row.push_back(std::move(cell));
            ++total_cells;
          }
          continue;
        }
        if (sr.hit_row_break) {
          if (can_add_cell) {
            cur_row.push_back(std::move(cell));
            ++total_cells;
          }
          if (can_add_row && !cur_row.empty()) {
            mn->rows.push_back(std::move(cur_row));
          }
          cur_row.clear();
          continue;
        }
        if ((!cell.empty() || !cur_row.empty()) && can_add_row) {
          if (can_add_cell) {
            cur_row.push_back(std::move(cell));
            ++total_cells;
          }
          if (!cur_row.empty()) {
            mn->rows.push_back(std::move(cur_row));
          }
        }
        break;
      }
      return MathNode{.value = std::move(mn)};
    }

    // Named upright math operators (`\sin`, `\lim`, `\log`, ...)
    if (const NamedOpEntry* op = find_named_op(cmd); op != nullptr) {
      return MathNode{.value =
                          OperatorNameNode{.text = std::string{op->display}, .movable_limits = op->movable_limits}};
    }

    // Greek letters, binary/relational operators, arrows, large operators, symbols
    if (const SymbolEntry* sym = find_symbol(cmd); sym != nullptr) {
      char32_t cp = sym->cp;
      if (is_lowercase_greek(cp)) {
        if (alpha == MathAlphabet::normal || alpha == MathAlphabet::italic) {
          cp = map_lowercase_greek_italic(cp);
        } else if (alpha == MathAlphabet::bold) {
          cp = map_lowercase_greek_bold(cp, false);
        } else if (alpha == MathAlphabet::bold_italic) {
          cp = map_lowercase_greek_bold(cp, true);
        }
      } else if (cp >= U'\u0393' && cp <= U'\u03A9') {
        if (alpha == MathAlphabet::bold) {
          cp = U'\U0001D6A8' + (cp - U'\u0391');
        } else if (alpha == MathAlphabet::italic) {
          cp = U'\U0001D6E2' + (cp - U'\u0391');
        } else if (alpha == MathAlphabet::bold_italic) {
          cp = U'\U0001D71C' + (cp - U'\u0391');
        }
      }
      return MathNode{.value = SymbolNode{
                          .codepoint = cp,
                          .atom_class = sym->atom_class,
                          .movable_limits = sym->movable_limits,
                          .is_large_op = sym->is_large_op,
                      }};
    }

    // Unsupported command: preserve verbatim as ErrorNode (never silently dropped).
    std::string raw = "\\";
    raw.append(cmd);
    return MathNode{.value = ErrorNode{.raw = std::move(raw)}};
  }

  std::string_view src_;
  std::size_t pos_{0};
  int open_braces_{0};
  int open_envs_{0};
  int open_amp_cells_{0};
  int open_row_breaks_{0};
  std::vector<MathNode> tag_;
  bool tag_starred_{false};
};

}  // namespace

MathDocument parse_math(std::string_view tex) {
  MathParser parser{tex};
  return parser.parse_document();
}

}  // namespace orangutan::vkui::math
