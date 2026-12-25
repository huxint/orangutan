#include "doc/math_tables.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace orangutan::vkui::math {
namespace {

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

constexpr auto kNamedOps = std::to_array<NamedOpEntry>({
    {"Pr", "Pr", true},          {"arccos", "arccos", false}, {"arcsin", "arcsin", false}, {"arctan", "arctan", false},
    {"arg", "arg", false},       {"cos", "cos", false},       {"cosh", "cosh", false},     {"cot", "cot", false},
    {"coth", "coth", false},     {"csc", "csc", false},       {"deg", "deg", false},       {"det", "det", true},
    {"dim", "dim", false},       {"exp", "exp", false},       {"gcd", "gcd", true},        {"hom", "hom", false},
    {"inf", "inf", true},        {"ker", "ker", false},       {"lg", "lg", false},         {"lim", "lim", true},
    {"liminf", "lim inf", true}, {"limsup", "lim sup", true}, {"ln", "ln", false},         {"log", "log", false},
    {"max", "max", true},        {"min", "min", true},        {"sec", "sec", false},       {"sin", "sin", false},
    {"sinh", "sinh", false},     {"sup", "sup", true},        {"tan", "tan", false},       {"tanh", "tanh", false},
});
static_assert(std::ranges::is_sorted(kNamedOps, {}, &NamedOpEntry::cmd));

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

constexpr auto kDelimiters = std::to_array<DelimiterEntry>({
    {"Downarrow", U'\u21D3'},
    {"Uparrow", U'\u21D1'},
    {"Updownarrow", U'\u21D5'},
    {"Vert", U'\u2016'},
    {"backslash", U'\\'},
    {"downarrow", U'\u2193'},
    {"lVert", U'\u2016'},
    {"langle", U'\u27E8'},
    {"lbrace", U'{'},
    {"lbrack", U'['},
    {"lceil", U'\u2308'},
    {"lfloor", U'\u230A'},
    {"lvert", U'|'},
    {"rVert", U'\u2016'},
    {"rangle", U'\u27E9'},
    {"rbrace", U'}'},
    {"rbrack", U']'},
    {"rceil", U'\u2309'},
    {"rfloor", U'\u230B'},
    {"rvert", U'|'},
    {"uparrow", U'\u2191'},
    {"updownarrow", U'\u2195'},
    {"vert", U'|'},
    {"{", U'{'},
    {"|", U'\u2016'},
    {"}", U'}'},
});
static_assert(std::ranges::is_sorted(kDelimiters, {}, &DelimiterEntry::cmd));

}  // namespace

const SymbolEntry* find_symbol(std::string_view name) noexcept {
  const auto it = std::ranges::lower_bound(kSymbols, name, {}, &SymbolEntry::name);
  if (it != kSymbols.end() && it->name == name) {
    return &(*it);
  }
  return nullptr;
}

const NamedOpEntry* find_named_op(std::string_view cmd) noexcept {
  const auto it = std::ranges::lower_bound(kNamedOps, cmd, {}, &NamedOpEntry::cmd);
  if (it != kNamedOps.end() && it->cmd == cmd) {
    return &(*it);
  }
  return nullptr;
}

const AccentEntry* find_accent(std::string_view cmd) noexcept {
  const auto it = std::ranges::lower_bound(kAccents, cmd, {}, &AccentEntry::cmd);
  if (it != kAccents.end() && it->cmd == cmd) {
    return &(*it);
  }
  return nullptr;
}

char32_t find_delimiter_cmd(std::string_view cmd) noexcept {
  const auto it = std::ranges::lower_bound(kDelimiters, cmd, {}, &DelimiterEntry::cmd);
  if (it != kDelimiters.end() && it->cmd == cmd) {
    return it->cp;
  }
  return 0;
}

bool is_lowercase_greek(char32_t cp) noexcept {
  return (cp >= U'\u03B1' && cp <= U'\u03C9') || cp == U'\u03D1' || cp == U'\u03D5' || cp == U'\u03D6' ||
         cp == U'\u03F0' || cp == U'\u03F1' || cp == U'\u03F5';
}

char32_t map_lowercase_greek_italic(char32_t cp) noexcept {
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

char32_t map_lowercase_greek_bold(char32_t cp, bool italic) noexcept {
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

char32_t negate_symbol(char32_t cp) noexcept {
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

}  // namespace orangutan::vkui::math
