#include "doc/math_ast.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "text/text_shaping.hpp"

namespace orangutan::vkui::math {
namespace {

constexpr int kMaxMathDepth = 32;

struct SymbolEntry {
  std::string_view name;
  char32_t cp;
  AtomClass atom_class;
  bool movable_limits{false};
  bool is_large_op{false};
};

// Strictly sorted lexicographically by `name` (enforced by static_assert).
constexpr auto kSymbols = std::to_array<SymbolEntry>({
    {"Box", U'\u25A1', AtomClass::ord},
    {"Delta", U'\u0394', AtomClass::ord},
    {"Diamond", U'\u25C7', AtomClass::ord},
    {"Downarrow", U'\u21D3', AtomClass::rel},
    {"Gamma", U'\u0393', AtomClass::ord},
    {"Im", U'\u2111', AtomClass::ord},
    {"Lambda", U'\u039B', AtomClass::ord},
    {"Leftarrow", U'\u21D0', AtomClass::rel},
    {"Leftrightarrow", U'\u21D4', AtomClass::rel},
    {"Longleftarrow", U'\u27F8', AtomClass::rel},
    {"Longleftrightarrow", U'\u27FA', AtomClass::rel},
    {"Longrightarrow", U'\u27F9', AtomClass::rel},
    {"Omega", U'\u03A9', AtomClass::ord},
    {"P", U'\u00B6', AtomClass::ord},
    {"Phi", U'\u03A6', AtomClass::ord},
    {"Pi", U'\u03A0', AtomClass::ord},
    {"Psi", U'\u03A8', AtomClass::ord},
    {"Re", U'\u211C', AtomClass::ord},
    {"Rightarrow", U'\u21D2', AtomClass::rel},
    {"S", U'\u00A7', AtomClass::ord},
    {"Sigma", U'\u03A3', AtomClass::ord},
    {"Theta", U'\u0398', AtomClass::ord},
    {"Uparrow", U'\u21D1', AtomClass::rel},
    {"Updownarrow", U'\u21D5', AtomClass::rel},
    {"Upsilon", U'\u03A5', AtomClass::ord},
    {"Vert", U'\u2016', AtomClass::ord},
    {"Xi", U'\u039E', AtomClass::ord},
    {"aleph", U'\u2135', AtomClass::ord},
    {"alpha", U'\u03B1', AtomClass::ord},
    {"amalg", U'\u2A3F', AtomClass::bin},
    {"angle", U'\u2220', AtomClass::ord},
    {"approx", U'\u2248', AtomClass::rel},
    {"ast", U'\u2217', AtomClass::bin},
    {"asymp", U'\u224D', AtomClass::rel},
    {"backslash", U'\\', AtomClass::ord},
    {"because", U'\u2235', AtomClass::rel},
    {"beta", U'\u03B2', AtomClass::ord},
    {"beth", U'\u2136', AtomClass::ord},
    {"bigcap", U'\u22C2', AtomClass::op, true, true},
    {"bigcirc", U'\u25EF', AtomClass::bin},
    {"bigcup", U'\u22C3', AtomClass::op, true, true},
    {"bigodot", U'\u2A00', AtomClass::op, true, true},
    {"bigoplus", U'\u2A01', AtomClass::op, true, true},
    {"bigotimes", U'\u2A02', AtomClass::op, true, true},
    {"bigsqcup", U'\u2A06', AtomClass::op, true, true},
    {"biguplus", U'\u2A04', AtomClass::op, true, true},
    {"bigvee", U'\u22C1', AtomClass::op, true, true},
    {"bigwedge", U'\u22C0', AtomClass::op, true, true},
    {"blacksquare", U'\u25A0', AtomClass::ord},
    {"bot", U'\u22A5', AtomClass::ord},
    {"bowtie", U'\u22C8', AtomClass::rel},
    {"bullet", U'\u2219', AtomClass::bin},
    {"cap", U'\u2229', AtomClass::bin},
    {"cdot", U'\u22C5', AtomClass::bin},
    {"cdots", U'\u22EF', AtomClass::ord},
    {"checkmark", U'\u2713', AtomClass::ord},
    {"chi", U'\u03C7', AtomClass::ord},
    {"circ", U'\u2218', AtomClass::bin},
    {"clubsuit", U'\u2663', AtomClass::ord},
    {"colon", U':', AtomClass::punct},
    {"cong", U'\u2245', AtomClass::rel},
    {"coprod", U'\u2210', AtomClass::op, true, true},
    {"cup", U'\u222A', AtomClass::bin},
    {"dag", U'\u2020', AtomClass::ord},
    {"dagger", U'\u2020', AtomClass::bin},
    {"dashv", U'\u22A3', AtomClass::rel},
    {"ddag", U'\u2021', AtomClass::ord},
    {"ddagger", U'\u2021', AtomClass::bin},
    {"ddots", U'\u22F1', AtomClass::ord},
    {"degree", U'\u00B0', AtomClass::ord},
    {"delta", U'\u03B4', AtomClass::ord},
    {"diamond", U'\u22C4', AtomClass::bin},
    {"diamondsuit", U'\u2662', AtomClass::ord},
    {"div", U'\u00F7', AtomClass::bin},
    {"doteq", U'\u2250', AtomClass::rel},
    {"dots", U'\u2026', AtomClass::ord},
    {"dotsb", U'\u22EF', AtomClass::ord},
    {"dotsc", U'\u2026', AtomClass::ord},
    {"dotsi", U'\u22EF', AtomClass::ord},
    {"dotsm", U'\u22EF', AtomClass::ord},
    {"downarrow", U'\u2193', AtomClass::rel},
    {"ell", U'\u2113', AtomClass::ord},
    {"emptyset", U'\u2205', AtomClass::ord},
    {"epsilon", U'\u03F5', AtomClass::ord},
    {"equiv", U'\u2261', AtomClass::rel},
    {"eta", U'\u03B7', AtomClass::ord},
    {"eth", U'\u00F0', AtomClass::ord},
    {"exists", U'\u2203', AtomClass::ord},
    {"flat", U'\u266D', AtomClass::ord},
    {"forall", U'\u2200', AtomClass::ord},
    {"frown", U'\u2322', AtomClass::rel},
    {"gamma", U'\u03B3', AtomClass::ord},
    {"ge", U'\u2265', AtomClass::rel},
    {"geq", U'\u2265', AtomClass::rel},
    {"geqslant", U'\u2A7E', AtomClass::rel},
    {"gets", U'\u2190', AtomClass::rel},
    {"gg", U'\u226B', AtomClass::rel},
    {"hbar", U'\u210F', AtomClass::ord},
    {"heartsuit", U'\u2661', AtomClass::ord},
    {"hookleftarrow", U'\u21A9', AtomClass::rel},
    {"hookrightarrow", U'\u21AA', AtomClass::rel},
    {"hslash", U'\u210F', AtomClass::ord},
    {"iff", U'\u27FA', AtomClass::rel},
    {"iiint", U'\u222D', AtomClass::op, false, true},
    {"iint", U'\u222C', AtomClass::op, false, true},
    {"imath", U'\u0131', AtomClass::ord},
    {"impliedby", U'\u27F8', AtomClass::rel},
    {"implies", U'\u27F9', AtomClass::rel},
    {"in", U'\u2208', AtomClass::rel},
    {"infty", U'\u221E', AtomClass::ord},
    {"int", U'\u222B', AtomClass::op, false, true},
    {"iota", U'\u03B9', AtomClass::ord},
    {"jmath", U'\u0237', AtomClass::ord},
    {"kappa", U'\u03BA', AtomClass::ord},
    {"lVert", U'\u2016', AtomClass::open},
    {"lambda", U'\u03BB', AtomClass::ord},
    {"land", U'\u2227', AtomClass::bin},
    {"langle", U'\u27E8', AtomClass::open},
    {"lbrace", U'{', AtomClass::open},
    {"lbrack", U'[', AtomClass::open},
    {"lceil", U'\u2308', AtomClass::open},
    {"ldots", U'\u2026', AtomClass::ord},
    {"le", U'\u2264', AtomClass::rel},
    {"leadsto", U'\u21DD', AtomClass::rel},
    {"leftarrow", U'\u2190', AtomClass::rel},
    {"leftharpoondown", U'\u21BD', AtomClass::rel},
    {"leftharpoonup", U'\u21BC', AtomClass::rel},
    {"leftrightarrow", U'\u2194', AtomClass::rel},
    {"leq", U'\u2264', AtomClass::rel},
    {"leqslant", U'\u2A7D', AtomClass::rel},
    {"lfloor", U'\u230A', AtomClass::open},
    {"ll", U'\u226A', AtomClass::rel},
    {"lnot", U'\u00AC', AtomClass::ord},
    {"longleftarrow", U'\u27F5', AtomClass::rel},
    {"longleftrightarrow", U'\u27F7', AtomClass::rel},
    {"longmapsto", U'\u27FC', AtomClass::rel},
    {"longrightarrow", U'\u27F6', AtomClass::rel},
    {"lor", U'\u2228', AtomClass::bin},
    {"lozenge", U'\u25CA', AtomClass::ord},
    {"lvert", U'|', AtomClass::open},
    {"mapsto", U'\u21A6', AtomClass::rel},
    {"measuredangle", U'\u2221', AtomClass::ord},
    {"mho", U'\u2127', AtomClass::ord},
    {"mid", U'\u2223', AtomClass::rel},
    {"models", U'\u22A7', AtomClass::rel},
    {"mp", U'\u2213', AtomClass::bin},
    {"mu", U'\u03BC', AtomClass::ord},
    {"nabla", U'\u2207', AtomClass::ord},
    {"natural", U'\u266E', AtomClass::ord},
    {"ne", U'\u2260', AtomClass::rel},
    {"nearrow", U'\u2197', AtomClass::rel},
    {"neg", U'\u00AC', AtomClass::ord},
    {"neq", U'\u2260', AtomClass::rel},
    {"nexists", U'\u2204', AtomClass::ord},
    {"ni", U'\u220B', AtomClass::rel},
    {"nmid", U'\u2224', AtomClass::rel},
    {"notin", U'\u2209', AtomClass::rel},
    {"nsubseteq", U'\u2288', AtomClass::rel},
    {"nu", U'\u03BD', AtomClass::ord},
    {"nwarrow", U'\u2196', AtomClass::rel},
    {"odot", U'\u2299', AtomClass::bin},
    {"oint", U'\u222E', AtomClass::op, false, true},
    {"omega", U'\u03C9', AtomClass::ord},
    {"ominus", U'\u2296', AtomClass::bin},
    {"oplus", U'\u2295', AtomClass::bin},
    {"oslash", U'\u2298', AtomClass::bin},
    {"otimes", U'\u2297', AtomClass::bin},
    {"owns", U'\u220B', AtomClass::rel},
    {"parallel", U'\u2225', AtomClass::rel},
    {"partial", U'\u2202', AtomClass::ord},
    {"perp", U'\u22A5', AtomClass::rel},
    {"phi", U'\u03D5', AtomClass::ord},
    {"pi", U'\u03C0', AtomClass::ord},
    {"pm", U'\u00B1', AtomClass::bin},
    {"prec", U'\u227A', AtomClass::rel},
    {"preceq", U'\u2AAF', AtomClass::rel},
    {"prime", U'\u2032', AtomClass::ord},
    {"prod", U'\u220F', AtomClass::op, true, true},
    {"propto", U'\u221D', AtomClass::rel},
    {"psi", U'\u03C8', AtomClass::ord},
    {"rVert", U'\u2016', AtomClass::close},
    {"rangle", U'\u27E9', AtomClass::close},
    {"rbrace", U'}', AtomClass::close},
    {"rbrack", U']', AtomClass::close},
    {"rceil", U'\u2309', AtomClass::close},
    {"rfloor", U'\u230B', AtomClass::close},
    {"rho", U'\u03C1', AtomClass::ord},
    {"rightarrow", U'\u2192', AtomClass::rel},
    {"rightharpoondown", U'\u21C1', AtomClass::rel},
    {"rightharpoonup", U'\u21C0', AtomClass::rel},
    {"rightleftharpoons", U'\u21CC', AtomClass::rel},
    {"rvert", U'|', AtomClass::close},
    {"searrow", U'\u2198', AtomClass::rel},
    {"setminus", U'\u2216', AtomClass::bin},
    {"sharp", U'\u266F', AtomClass::ord},
    {"sigma", U'\u03C3', AtomClass::ord},
    {"sim", U'\u223C', AtomClass::rel},
    {"simeq", U'\u2243', AtomClass::rel},
    {"smallsetminus", U'\u2216', AtomClass::bin},
    {"smile", U'\u2323', AtomClass::rel},
    {"spadesuit", U'\u2660', AtomClass::ord},
    {"sqcap", U'\u2293', AtomClass::bin},
    {"sqcup", U'\u2294', AtomClass::bin},
    {"sqsubset", U'\u228F', AtomClass::rel},
    {"sqsubseteq", U'\u2291', AtomClass::rel},
    {"sqsupset", U'\u2290', AtomClass::rel},
    {"sqsupseteq", U'\u2292', AtomClass::rel},
    {"square", U'\u25A1', AtomClass::ord},
    {"star", U'\u22C6', AtomClass::bin},
    {"subset", U'\u2282', AtomClass::rel},
    {"subseteq", U'\u2286', AtomClass::rel},
    {"subsetneq", U'\u228A', AtomClass::rel},
    {"succ", U'\u227B', AtomClass::rel},
    {"succeq", U'\u2AB0', AtomClass::rel},
    {"sum", U'\u2211', AtomClass::op, true, true},
    {"supset", U'\u2283', AtomClass::rel},
    {"supseteq", U'\u2287', AtomClass::rel},
    {"surd", U'\u221A', AtomClass::ord},
    {"swarrow", U'\u2199', AtomClass::rel},
    {"tau", U'\u03C4', AtomClass::ord},
    {"therefore", U'\u2234', AtomClass::rel},
    {"theta", U'\u03B8', AtomClass::ord},
    {"times", U'\u00D7', AtomClass::bin},
    {"to", U'\u2192', AtomClass::rel},
    {"top", U'\u22A4', AtomClass::ord},
    {"triangle", U'\u25B3', AtomClass::ord},
    {"triangleleft", U'\u25C3', AtomClass::bin},
    {"triangleq", U'\u225C', AtomClass::rel},
    {"triangleright", U'\u25B9', AtomClass::bin},
    {"uparrow", U'\u2191', AtomClass::rel},
    {"updownarrow", U'\u2195', AtomClass::rel},
    {"uplus", U'\u228E', AtomClass::bin},
    {"upsilon", U'\u03C5', AtomClass::ord},
    {"vDash", U'\u22A8', AtomClass::rel},
    {"varDelta", U'\U0001D6E5', AtomClass::ord},
    {"varGamma", U'\U0001D6E4', AtomClass::ord},
    {"varLambda", U'\U0001D6EC', AtomClass::ord},
    {"varOmega", U'\U0001D6FA', AtomClass::ord},
    {"varPhi", U'\U0001D6F7', AtomClass::ord},
    {"varPi", U'\U0001D6F1', AtomClass::ord},
    {"varPsi", U'\U0001D6F9', AtomClass::ord},
    {"varSigma", U'\U0001D6F4', AtomClass::ord},
    {"varTheta", U'\U0001D6E9', AtomClass::ord},
    {"varUpsilon", U'\U0001D6F6', AtomClass::ord},
    {"varXi", U'\U0001D6EF', AtomClass::ord},
    {"varepsilon", U'\u03B5', AtomClass::ord},
    {"varkappa", U'\u03F0', AtomClass::ord},
    {"varnothing", U'\u2205', AtomClass::ord},
    {"varphi", U'\u03C6', AtomClass::ord},
    {"varpi", U'\u03D6', AtomClass::ord},
    {"varrho", U'\u03F1', AtomClass::ord},
    {"varsigma", U'\u03C2', AtomClass::ord},
    {"vartheta", U'\u03D1', AtomClass::ord},
    {"vdash", U'\u22A2', AtomClass::rel},
    {"vdots", U'\u22EE', AtomClass::ord},
    {"vee", U'\u2228', AtomClass::bin},
    {"vert", U'|', AtomClass::ord},
    {"wedge", U'\u2227', AtomClass::bin},
    {"wp", U'\u2118', AtomClass::ord},
    {"wr", U'\u2240', AtomClass::bin},
    {"xi", U'\u03BE', AtomClass::ord},
    {"zeta", U'\u03B6', AtomClass::ord},
});
static_assert(std::ranges::is_sorted(kSymbols, {}, &SymbolEntry::name));

struct NamedOpEntry {
  std::string_view cmd;
  std::string_view display;
  bool movable_limits{false};
};

constexpr auto kNamedOps = std::to_array<NamedOpEntry>({
    {"Pr", "Pr", true},
    {"arccos", "arccos", false},
    {"arcsin", "arcsin", false},
    {"arctan", "arctan", false},
    {"arg", "arg", false},
    {"cos", "cos", false},
    {"cosh", "cosh", false},
    {"cot", "cot", false},
    {"coth", "coth", false},
    {"csc", "csc", false},
    {"deg", "deg", false},
    {"det", "det", true},
    {"dim", "dim", false},
    {"exp", "exp", false},
    {"gcd", "gcd", true},
    {"hom", "hom", false},
    {"inf", "inf", true},
    {"ker", "ker", false},
    {"lg", "lg", false},
    {"lim", "lim", true},
    {"liminf", "lim inf", true},
    {"limsup", "lim sup", true},
    {"ln", "ln", false},
    {"log", "log", false},
    {"max", "max", true},
    {"min", "min", true},
    {"sec", "sec", false},
    {"sin", "sin", false},
    {"sinh", "sinh", false},
    {"sup", "sup", true},
    {"tan", "tan", false},
    {"tanh", "tanh", false},
});
static_assert(std::ranges::is_sorted(kNamedOps, {}, &NamedOpEntry::cmd));

struct AccentEntry {
  std::string_view cmd;
  char32_t cp;
  bool stretchable{false};
  bool is_overbar{false};
  bool is_underbar{false};
  bool is_under{false};
};

constexpr auto kAccents = std::to_array<AccentEntry>({
    {"acute", U'\u0301', false, false, false, false},
    {"bar", U'\u0304', false, false, false, false},
    {"breve", U'\u0306', false, false, false, false},
    {"check", U'\u030C', false, false, false, false},
    {"ddot", U'\u0308', false, false, false, false},
    {"dot", U'\u0307', false, false, false, false},
    {"grave", U'\u0300', false, false, false, false},
    {"hat", U'\u0302', false, false, false, false},
    {"overbrace", U'\u23DE', true, false, false, false},
    {"overleftarrow", U'\u2190', true, false, false, false},
    {"overline", U'\u0304', true, true, false, false},
    {"overrightarrow", U'\u2192', true, false, false, false},
    {"tilde", U'\u0303', false, false, false, false},
    {"underbrace", U'\u23DF', true, false, false, true},
    {"underline", U'\u0332', true, false, true, true},
    {"vec", U'\u20D7', false, false, false, false},
    {"widehat", U'\u0302', true, false, false, false},
    {"widetilde", U'\u0303', true, false, false, false},
});
static_assert(std::ranges::is_sorted(kAccents, {}, &AccentEntry::cmd));

[[nodiscard]] const SymbolEntry* find_symbol(std::string_view name) noexcept {
  const auto it = std::ranges::lower_bound(kSymbols, name, {}, &SymbolEntry::name);
  if (it != kSymbols.end() && it->name == name) {
    return &(*it);
  }
  return nullptr;
}

[[nodiscard]] const NamedOpEntry* find_named_op(std::string_view cmd) noexcept {
  const auto it = std::ranges::lower_bound(kNamedOps, cmd, {}, &NamedOpEntry::cmd);
  if (it != kNamedOps.end() && it->cmd == cmd) {
    return &(*it);
  }
  return nullptr;
}

[[nodiscard]] const AccentEntry* find_accent(std::string_view cmd) noexcept {
  const auto it = std::ranges::lower_bound(kAccents, cmd, {}, &AccentEntry::cmd);
  if (it != kAccents.end() && it->cmd == cmd) {
    return &(*it);
  }
  return nullptr;
}

[[nodiscard]] constexpr bool is_ascii_alpha(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

[[nodiscard]] constexpr bool is_ws(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

[[nodiscard]] constexpr bool is_lowercase_greek(char32_t cp) noexcept {
  return (cp >= U'\u03B1' && cp <= U'\u03C9') || cp == U'\u03D1' || cp == U'\u03D5' || cp == U'\u03D6' ||
         cp == U'\u03F0' || cp == U'\u03F1' || cp == U'\u03F5';
}

[[nodiscard]] constexpr char32_t map_lowercase_greek_italic(char32_t cp) noexcept {
  if (cp >= U'\u03B1' && cp <= U'\u03C9') {
    return U'\U0001D6FC' + (cp - U'\u03B1');
  }
  switch (cp) {
    case U'\u03F5':  // epsilon
      return U'\U0001D716';
    case U'\u03D1':  // vartheta
      return U'\U0001D717';
    case U'\u03F0':  // varkappa
      return U'\U0001D718';
    case U'\u03D5':  // phi
      return U'\U0001D719';
    case U'\u03F1':  // varrho
      return U'\U0001D71A';
    case U'\u03D6':  // varpi
      return U'\U0001D71B';
    default:
      return cp;
  }
}

[[nodiscard]] constexpr char32_t map_lowercase_greek_bold(char32_t cp, bool italic) noexcept {
  const char32_t base = italic ? U'\U0001D736' : U'\U0001D6C2';
  if (cp >= U'\u03B1' && cp <= U'\u03C9') {
    return base + (cp - U'\u03B1');
  }
  const char32_t extra = italic ? U'\U0001D750' : U'\U0001D6DC';
  switch (cp) {
    case U'\u03F5':
      return extra + 0U;
    case U'\u03D1':
      return extra + 1U;
    case U'\u03F0':
      return extra + 2U;
    case U'\u03D5':
      return extra + 3U;
    case U'\u03F1':
      return extra + 4U;
    case U'\u03D6':
      return extra + 5U;
    default:
      return cp;
  }
}

[[nodiscard]] constexpr char32_t negate_symbol(char32_t cp) noexcept {
  switch (cp) {
    case U'=':
      return U'\u2260';  // ≠
    case U'<':
      return U'\u226E';  // ≮
    case U'>':
      return U'\u226F';  // ≯
    case U'\u2208':
      return U'\u2209';  // ∉
    case U'\u2261':
      return U'\u2262';  // ≢
    case U'\u223C':
      return U'\u2241';  // ≁
    case U'\u2248':
      return U'\u2249';  // ≉
    case U'\u2282':
      return U'\u2284';  // ⊄
    case U'\u2283':
      return U'\u2285';  // ⊅
    case U'\u2286':
      return U'\u2288';  // ⊈
    case U'\u2287':
      return U'\u2289';  // ⊉
    case U'\u2264':
      return U'\u2270';  // ≰
    case U'\u2265':
      return U'\u2271';  // ≱
    case U'\u2223':
      return U'\u2224';  // ∤
    default:
      return 0;
  }
}

[[nodiscard]] std::optional<MatrixKind> parse_matrix_env_name(std::string_view env) noexcept {
  if (env == "matrix") {
    return MatrixKind::matrix;
  }
  if (env == "pmatrix") {
    return MatrixKind::pmatrix;
  }
  if (env == "bmatrix") {
    return MatrixKind::bmatrix;
  }
  if (env == "Bmatrix") {
    return MatrixKind::Bmatrix;
  }
  if (env == "vmatrix") {
    return MatrixKind::vmatrix;
  }
  if (env == "Vmatrix") {
    return MatrixKind::Vmatrix;
  }
  if (env == "smallmatrix") {
    return MatrixKind::smallmatrix;
  }
  if (env == "cases") {
    return MatrixKind::cases;
  }
  if (env == "dcases") {
    return MatrixKind::dcases;
  }
  if (env == "aligned" || env == "align" || env == "align*" || env == "split" || env == "eqnarray" ||
      env == "eqnarray*") {
    return MatrixKind::aligned;
  }
  if (env == "gathered" || env == "gather" || env == "gather*" || env == "multline" || env == "multline*") {
    return MatrixKind::gathered;
  }
  if (env == "array") {
    return MatrixKind::array;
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
      if (is_ws(src_[pos_])) {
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
      char32_t cp = 0;
      const std::size_t len = decode_utf8_codepoint(src_, pos_, cp);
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
      if (cmd == "{") {
        return U'{';
      }
      if (cmd == "}") {
        return U'}';
      }
      if (cmd == "|") {
        return U'\u2016';  // ‖
      }
      if (cmd == "langle") {
        return U'\u27E8';
      }
      if (cmd == "rangle") {
        return U'\u27E9';
      }
      if (cmd == "lfloor") {
        return U'\u230A';
      }
      if (cmd == "rfloor") {
        return U'\u230B';
      }
      if (cmd == "lceil") {
        return U'\u2308';
      }
      if (cmd == "rceil") {
        return U'\u2309';
      }
      if (cmd == "lvert" || cmd == "rvert" || cmd == "vert") {
        return U'|';
      }
      if (cmd == "lVert" || cmd == "rVert" || cmd == "Vert") {
        return U'\u2016';
      }
      if (cmd == "lbrace") {
        return U'{';
      }
      if (cmd == "rbrace") {
        return U'}';
      }
      if (cmd == "lbrack") {
        return U'[';
      }
      if (cmd == "rbrack") {
        return U']';
      }
      if (cmd == "backslash") {
        return U'\\';
      }
      if (cmd == "uparrow") {
        return U'\u2191';
      }
      if (cmd == "downarrow") {
        return U'\u2193';
      }
      if (cmd == "updownarrow") {
        return U'\u2195';
      }
      if (cmd == "Uparrow") {
        return U'\u21D1';
      }
      if (cmd == "Downarrow") {
        return U'\u21D3';
      }
      if (cmd == "Updownarrow") {
        return U'\u21D5';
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
      return {std::move(*atom)};
    }
    return {};
  }

  /// Parse a sequence of math items until the active `StopMode` terminator (or infix `\over`/`\choose`/`\atop`).
  [[nodiscard]] std::vector<MathNode>
  parse_sequence(MathAlphabet alpha, int depth, StopMode stop, StopResult* stop_out = nullptr, bool stop_on_cell = false) {
    std::vector<MathNode> items;
    if (depth > kMaxMathDepth) {
      return items;
    }

    MathAlphabet cur_alpha = alpha;
    std::optional<MathDisplayStyle> active_style;

    // Optional infix fraction capture (`a \over b`, `n \choose k`, `a \atop b`).
    bool saw_infix = false;
    bool infix_bar = true;
    char32_t infix_left = 0;
    char32_t infix_right = 0;
    std::vector<MathNode> infix_num;

    auto wrap_style = [&](std::vector<MathNode> seq) -> std::vector<MathNode> {
      if (active_style.has_value()) {
        return {MathNode{.value = StyleNode{.style = *active_style, .body = std::move(seq)}}};
      }
      return seq;
    };

    while (pos_ < src_.size()) {
      skip_ws_and_comments();
      if (pos_ >= src_.size()) {
        break;
      }

      const char ch = src_[pos_];
      if (stop == StopMode::brace && ch == '}') {
        ++pos_;
        break;
      }
      if (stop == StopMode::bracket && ch == ']') {
        ++pos_;
        break;
      }
      if (stop_on_cell && ch == '&') {
        ++pos_;
        if (stop_out != nullptr) {
          stop_out->hit_ampersand = true;
        }
        break;
      }

      // Peek for control sequences that terminate the current sequence or switch style/infix.
      if (ch == '\\') {
        const std::size_t save = pos_;
        const std::string_view cmd = read_control_sequence();

        if (cmd == "\\" || cmd == "cr") {
          // Optional `[skip]` height argument after `\\[4pt]`.
          skip_ws_and_comments();
          if (pos_ < src_.size() && src_[pos_] == '[') {
            const std::size_t end_br = src_.find(']', pos_ + 1);
            if (end_br != std::string_view::npos && end_br - pos_ <= 16) {
              pos_ = end_br + 1;
            }
          }
          if (stop_on_cell) {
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
        ScriptNode sn{};
        sn.base.push_back(std::move(base));
        sn.limits_mode = limits_mode;
        return MathNode{.value = std::move(sn)};
      }
      return base;
    }
    return parse_scripts(std::move(base), alpha, depth, limits_mode);
  }

  [[nodiscard]] MathNode
  parse_scripts(std::optional<MathNode> base, MathAlphabet alpha, int depth, int limits_mode = 0) {
    ScriptNode sn{};
    sn.limits_mode = limits_mode;
    if (base.has_value()) {
      sn.base.push_back(std::move(*base));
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
          sn.sup.push_back(MathNode{.value = SymbolNode{.codepoint = U'\u2032', .atom_class = AtomClass::ord}});
          ++pos_;
        }
        continue;
      }
      if (ch == '^') {
        ++pos_;
        auto arg = parse_arg(alpha, depth);
        for (auto& n : arg) {
          sn.sup.push_back(std::move(n));
        }
        continue;
      }
      if (ch == '_') {
        ++pos_;
        auto arg = parse_arg(alpha, depth);
        for (auto& n : arg) {
          sn.sub.push_back(std::move(n));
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
    char32_t cp = 0;
    const std::size_t len = decode_utf8_codepoint(src_, pos_, cp);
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
      return MathNode{
          .value = SymbolNode{.codepoint = static_cast<char32_t>(static_cast<unsigned char>(cmd[0])),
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
    auto parse_alphabet_cmd = [&](MathAlphabet target) -> MathNode {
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
      ScriptNode sn{};
      sn.base = std::move(base);
      sn.limits_mode = +1;
      if (cmd == "overset") {
        sn.sup = std::move(script);
      } else {
        sn.sub = std::move(script);
      }
      return MathNode{.value = std::move(sn)};
    }

    // `\substack{a \\ b}` -> compact single-column centered matrix
    if (cmd == "substack") {
      skip_ws_and_comments();
      if (pos_ < src_.size() && src_[pos_] == '{') {
        ++pos_;
        MatrixNode mn{.kind = MatrixKind::smallmatrix};
        for (;;) {
          StopResult sr{};
          std::vector<MathNode> line = parse_sequence(alpha, depth + 1, StopMode::brace, &sr, /*stop_on_cell=*/true);
          if (!line.empty() || sr.hit_row_break) {
            mn.rows.push_back({std::move(line)});
          }
          if (!sr.hit_row_break) {
            break;
          }
        }
        return MathNode{.value = std::move(mn)};
      }
      return MathNode{.value = RowNode{.items = parse_arg(alpha, depth)}};
    }

    // `\phantom{...}`
    if (cmd == "phantom" || cmd == "hphantom") {
      return MathNode{.value = PhantomNode{.body = parse_arg(alpha, depth)}};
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
      MatrixNode mn{.kind = *kind};
      if (*kind == MatrixKind::array) {
        const std::string spec = read_braced_raw();
        bool next_vline = false;
        for (const char c : spec) {
          if (c == '|') {
            next_vline = true;
          } else if (c == 'l' || c == 'c' || c == 'r') {
            mn.vlines.push_back(next_vline);
            next_vline = false;
            mn.col_aligns.push_back(c);
          }
        }
        mn.vlines.push_back(next_vline);
      }

      std::vector<std::vector<MathNode>> cur_row;
      while (pos_ < src_.size()) {
        StopResult sr{};
        std::vector<MathNode> cell = parse_sequence(alpha, depth + 1, StopMode::end_env, &sr, /*stop_on_cell=*/true);
        if (sr.hit_ampersand) {
          cur_row.push_back(std::move(cell));
          continue;
        }
        if (sr.hit_row_break) {
          cur_row.push_back(std::move(cell));
          mn.rows.push_back(std::move(cur_row));
          cur_row.clear();
          continue;
        }
        if (!cell.empty() || !cur_row.empty()) {
          cur_row.push_back(std::move(cell));
          mn.rows.push_back(std::move(cur_row));
        }
        break;
      }
      return MathNode{.value = std::move(mn)};
    }

    // Named upright math operators (`\sin`, `\lim`, `\log`, ...)
    if (const NamedOpEntry* op = find_named_op(cmd); op != nullptr) {
      return MathNode{.value = OperatorNameNode{.text = std::string{op->display}, .movable_limits = op->movable_limits}};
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

    // Unsupported command: preserve verbatim as ErrorNode (never silently dropped!).
    std::string raw = "\\";
    raw.append(cmd);
    return MathNode{.value = ErrorNode{.raw = std::move(raw)}};
  }

  std::string_view src_;
  std::size_t pos_{0};
  std::vector<MathNode> tag_;
  bool tag_starred_{false};
};

}  // namespace

char32_t map_math_alphabet(char32_t cp, MathAlphabet alpha) noexcept {
  const bool is_upper = (cp >= U'A' && cp <= U'Z');
  const bool is_lower = (cp >= U'a' && cp <= U'z');
  const bool is_digit = (cp >= U'0' && cp <= U'9');

  switch (alpha) {
    case MathAlphabet::roman:
      return cp;

    case MathAlphabet::normal:
    case MathAlphabet::italic:
      if (is_upper) {
        return U'\U0001D434' + (cp - U'A');
      }
      if (is_lower) {
        if (cp == U'h') {
          return U'\u210E';  // Unicode BMP hole: PLANCK CONSTANT (italic h)
        }
        return U'\U0001D44E' + (cp - U'a');
      }
      return cp;

    case MathAlphabet::bold:
      if (is_upper) {
        return U'\U0001D400' + (cp - U'A');
      }
      if (is_lower) {
        return U'\U0001D41A' + (cp - U'a');
      }
      if (is_digit) {
        return U'\U0001D7CE' + (cp - U'0');
      }
      return cp;

    case MathAlphabet::bold_italic:
      if (is_upper) {
        return U'\U0001D468' + (cp - U'A');
      }
      if (is_lower) {
        return U'\U0001D482' + (cp - U'a');
      }
      if (is_digit) {
        return U'\U0001D7CE' + (cp - U'0');
      }
      return cp;

    case MathAlphabet::blackboard:
      if (is_upper) {
        switch (cp) {
          case U'C':
            return U'\u2102';
          case U'H':
            return U'\u210D';
          case U'N':
            return U'\u2115';
          case U'P':
            return U'\u2119';
          case U'Q':
            return U'\u211A';
          case U'R':
            return U'\u211D';
          case U'Z':
            return U'\u2124';
          default:
            return U'\U0001D538' + (cp - U'A');
        }
      }
      if (is_lower) {
        return U'\U0001D552' + (cp - U'a');
      }
      if (is_digit) {
        return U'\U0001D7D8' + (cp - U'0');
      }
      return cp;

    case MathAlphabet::calligraphic:
      if (is_upper) {
        switch (cp) {
          case U'B':
            return U'\u212C';
          case U'E':
            return U'\u2130';
          case U'F':
            return U'\u2131';
          case U'H':
            return U'\u210B';
          case U'I':
            return U'\u2110';
          case U'L':
            return U'\u2112';
          case U'M':
            return U'\u2133';
          case U'R':
            return U'\u211B';
          default:
            return U'\U0001D49C' + (cp - U'A');
        }
      }
      if (is_lower) {
        switch (cp) {
          case U'e':
            return U'\u212F';
          case U'g':
            return U'\u210A';
          case U'o':
            return U'\u2134';
          default:
            return U'\U0001D4B6' + (cp - U'a');
        }
      }
      return cp;

    case MathAlphabet::fraktur:
      if (is_upper) {
        switch (cp) {
          case U'C':
            return U'\u212D';
          case U'H':
            return U'\u210C';
          case U'I':
            return U'\u2111';
          case U'R':
            return U'\u211C';
          case U'Z':
            return U'\u2128';
          default:
            return U'\U0001D504' + (cp - U'A');
        }
      }
      if (is_lower) {
        return U'\U0001D51E' + (cp - U'a');
      }
      return cp;

    case MathAlphabet::sans:
      if (is_upper) {
        return U'\U0001D5A0' + (cp - U'A');
      }
      if (is_lower) {
        return U'\U0001D5BA' + (cp - U'a');
      }
      if (is_digit) {
        return U'\U0001D7E2' + (cp - U'0');
      }
      return cp;

    case MathAlphabet::monospace:
      if (is_upper) {
        return U'\U0001D670' + (cp - U'A');
      }
      if (is_lower) {
        return U'\U0001D68A' + (cp - U'a');
      }
      if (is_digit) {
        return U'\U0001D7F6' + (cp - U'0');
      }
      return cp;
  }
  return cp;
}

MathDocument parse_math(std::string_view tex) {
  MathParser parser{tex};
  return parser.parse_document();
}

}  // namespace orangutan::vkui::math
