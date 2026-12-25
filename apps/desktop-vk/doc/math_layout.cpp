#include "doc/math_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

#include "text/text_shaping.hpp"

namespace orangutan::vkui::math {

void MathBox::shift(float dx, float dy) noexcept {
  if (dx == 0.0F && dy == 0.0F) {
    return;
  }
  for (auto& g : glyphs) {
    g.x += dx;
    g.baseline_y += dy;
  }
  for (auto& t : text_runs) {
    t.x += dx;
    t.baseline_y += dy;
  }
  for (auto& r : rules) {
    r.x += dx;
    r.y += dy;
  }
  for (auto& w : wavy_lines) {
    w.x += dx;
    w.y += dy;
  }
}

void MathBox::merge_from(MathBox&& other, float dx, float dy) {
  const bool shifted = (dx != 0.0F || dy != 0.0F);
  if (glyphs.empty()) {
    glyphs = std::move(other.glyphs);
    if (shifted) {
      for (auto& g : glyphs) {
        g.x += dx;
        g.baseline_y += dy;
      }
    }
  } else if (!other.glyphs.empty()) {
    glyphs.reserve(glyphs.size() + other.glyphs.size());
    for (MathGlyphItem& g : other.glyphs) {
      g.x += dx;
      g.baseline_y += dy;
      glyphs.push_back(g);
    }
  }

  if (text_runs.empty()) {
    text_runs = std::move(other.text_runs);
    if (shifted) {
      for (auto& t : text_runs) {
        t.x += dx;
        t.baseline_y += dy;
      }
    }
  } else if (!other.text_runs.empty()) {
    text_runs.reserve(text_runs.size() + other.text_runs.size());
    for (MathTextItem& t : other.text_runs) {
      t.x += dx;
      t.baseline_y += dy;
      text_runs.push_back(std::move(t));
    }
  }

  if (rules.empty()) {
    rules = std::move(other.rules);
    if (shifted) {
      for (auto& r : rules) {
        r.x += dx;
        r.y += dy;
      }
    }
  } else if (!other.rules.empty()) {
    rules.reserve(rules.size() + other.rules.size());
    for (Rect& r : other.rules) {
      r.x += dx;
      r.y += dy;
      rules.push_back(r);
    }
  }

  if (wavy_lines.empty()) {
    wavy_lines = std::move(other.wavy_lines);
    if (shifted) {
      for (auto& w : wavy_lines) {
        w.x += dx;
        w.y += dy;
      }
    }
  } else if (!other.wavy_lines.empty()) {
    wavy_lines.reserve(wavy_lines.size() + other.wavy_lines.size());
    for (Rect& w : other.wavy_lines) {
      w.x += dx;
      w.y += dy;
      wavy_lines.push_back(w);
    }
  }
}

namespace {

struct StyleCtx {
  MathDisplayStyle style{MathDisplayStyle::text};
  bool cramped{false};

  [[nodiscard]] constexpr bool is_display() const noexcept {
    return style == MathDisplayStyle::display;
  }
  [[nodiscard]] constexpr bool is_script() const noexcept {
    return style == MathDisplayStyle::script || style == MathDisplayStyle::script_script;
  }
  [[nodiscard]] constexpr int script_level() const noexcept {
    if (style == MathDisplayStyle::script) {
      return 1;
    }
    if (style == MathDisplayStyle::script_script) {
      return 2;
    }
    return 0;
  }

  [[nodiscard]] constexpr StyleCtx for_numerator() const noexcept {
    switch (style) {
      case MathDisplayStyle::display:
        return {.style = MathDisplayStyle::text, .cramped = cramped};
      case MathDisplayStyle::text:
        return {.style = MathDisplayStyle::script, .cramped = cramped};
      case MathDisplayStyle::script:
      case MathDisplayStyle::script_script:
        return {.style = MathDisplayStyle::script_script, .cramped = cramped};
    }
    return *this;
  }

  [[nodiscard]] constexpr StyleCtx for_denominator() const noexcept {
    StyleCtx s = for_numerator();
    s.cramped = true;
    return s;
  }

  [[nodiscard]] constexpr StyleCtx for_sup() const noexcept {
    switch (style) {
      case MathDisplayStyle::display:
      case MathDisplayStyle::text:
        return {.style = MathDisplayStyle::script, .cramped = cramped};
      case MathDisplayStyle::script:
      case MathDisplayStyle::script_script:
        return {.style = MathDisplayStyle::script_script, .cramped = cramped};
    }
    return *this;
  }

  [[nodiscard]] constexpr StyleCtx for_sub() const noexcept {
    StyleCtx s = for_sup();
    s.cramped = true;
    return s;
  }

  [[nodiscard]] constexpr StyleCtx as_cramped() const noexcept {
    return {.style = style, .cramped = true};
  }
};

struct StretchedGlyph {
  MathBox box{};
  float ink_top{0.0F};     ///< Signed Y-up top of ink relative to box baseline.
  float ink_bottom{0.0F};  ///< Signed Y-up bottom of ink relative to box baseline.
  float x_min{0.0F};
  float x_max{0.0F};
};

/// TeXbook Chapter 18 inter-atom spacing in mu (1 mu = 1/18 em).
[[nodiscard]] constexpr float inter_atom_mu(AtomClass prev, AtomClass next, bool is_script_style) noexcept {
  // Space table: 0 = none, 3 = thin, 4 = med, 5 = thick; negative encodes "only in display/text style".
  // Indices: ord=0, op=1, bin=2, rel=3, open=4, close=5, punct=6, inner=7
  constexpr std::array<std::array<int, 8>, 8> kTable{{
      //        ord  op  bin  rel open close punct inner
      /* ord */ {0, 3, -4, -5, 0, 0, 0, -3},
      /* op  */ {3, 3, 0, -5, 0, 0, 0, -3},
      /* bin */ {-4, -4, 0, 0, -4, 0, 0, -4},
      /* rel */ {-5, -5, 0, 0, -5, 0, 0, -5},
      /* opn */ {0, 0, 0, 0, 0, 0, 0, 0},
      /* cls */ {0, 3, -4, -5, 0, 0, 0, -3},
      /* pct */ {-3, -3, 0, -3, -3, 0, -3, -3},
      /* inn */ {-3, 3, -4, -5, -3, 0, -3, -3},
  }};
  const int v = kTable[static_cast<std::size_t>(prev)][static_cast<std::size_t>(next)];
  if (v < 0) {
    return is_script_style ? 0.0F : static_cast<float>(-v);
  }
  return static_cast<float>(v);
}

[[nodiscard]] AtomClass node_atom_class(const MathNode& node) noexcept {
  return std::visit(
      [](const auto& n) -> AtomClass {
        using T = std::decay_t<decltype(n)>;
        if constexpr (std::is_same_v<T, SymbolNode>) {
          return n.atom_class;
        } else if constexpr (std::is_same_v<T, OperatorNameNode>) {
          return AtomClass::op;
        } else if constexpr (std::is_same_v<T, FractionNode> || std::is_same_v<T, DelimitedNode> ||
                             std::is_same_v<T, std::unique_ptr<MatrixNode>>) {
          return AtomClass::inner;
        } else if constexpr (std::is_same_v<T, std::unique_ptr<ScriptNode>>) {
          if (n != nullptr && n->base.size() == 1U) {
            return node_atom_class(n->base[0]);
          }
          return AtomClass::ord;
        } else if constexpr (std::is_same_v<T, StyleNode>) {
          if (n.body.size() == 1U) {
            return node_atom_class(n.body[0]);
          }
          return AtomClass::ord;
        } else {
          return AtomClass::ord;
        }
      },
      node.value);
}

[[nodiscard]] bool
base_wants_vertical_limits(const std::vector<MathNode>& base, int limits_mode, StyleCtx ctx) noexcept {
  if (limits_mode > 0) {
    return true;
  }
  if (limits_mode < 0) {
    return false;
  }
  if (base.size() != 1U) {
    return false;
  }
  if (const auto* acc = base[0].as<AccentNode>(); acc != nullptr) {
    if (acc->accent_cp == U'\u23DE' || acc->accent_cp == U'\u23DF') {
      return true;  // \overbrace / \underbrace always stack annotations vertically
    }
  }
  if (!ctx.is_display()) {
    return false;
  }
  if (const auto* sym = base[0].as<SymbolNode>(); sym != nullptr) {
    return sym->movable_limits;
  }
  if (const auto* op = base[0].as<OperatorNameNode>(); op != nullptr) {
    return op->movable_limits;
  }
  return false;
}

void append_flattened(std::vector<const MathNode*>& flat, std::span<const MathNode> nodes) {
  for (const auto& n : nodes) {
    if (const auto* row = n.as<RowNode>(); row != nullptr) {
      for (const auto& child : row->items) {
        flat.push_back(&child);
      }
    } else {
      flat.push_back(&n);
    }
  }
}

struct AssemblySpan {
  float min_span{0.0F};
  float max_span{0.0F};
  std::size_t count{0U};
};

/// Compute the min/max assembled span for `parts` with `rep` copies of each extender in O(parts.size()) without
/// allocating.
[[nodiscard]] AssemblySpan
measure_assembly_rep(std::span<const MathGlyphPart> parts, int rep, float min_conn) noexcept {
  AssemblySpan span{};
  const MathGlyphPart* prev = nullptr;
  for (const auto& p : parts) {
    const int copies = p.is_extender ? rep : 1;
    if (copies <= 0) {
      continue;
    }
    span.count += static_cast<std::size_t>(copies);
    const float adv = p.full_advance * static_cast<float>(copies);
    span.min_span += adv;
    span.max_span += adv;
    if (prev != nullptr) {
      const float max_ov = std::min(prev->end_connector, p.start_connector);
      const float min_ov = std::min(max_ov, min_conn);
      span.min_span -= max_ov;
      span.max_span -= min_ov;
    }
    if (copies > 1) {
      const float self_max_ov = std::min(p.end_connector, p.start_connector);
      const float self_min_ov = std::min(self_max_ov, min_conn);
      const float internal = static_cast<float>(copies - 1);
      span.min_span -= internal * self_max_ov;
      span.max_span -= internal * self_min_ov;
    }
    prev = &p;
  }
  return span;
}

class MathLayouter {
public:
  MathLayouter(float base_pt, TextMeasurer& measurer)
      : base_pt_{base_pt}, measurer_{measurer}, base_mc_{measurer.math_constants(base_pt)} {}

  [[nodiscard]] MathLayoutResult layout_document(const MathDocument& doc, bool display_mode) {
    MathLayoutResult res{};
    const StyleCtx root_ctx{
        .style = display_mode ? MathDisplayStyle::display : MathDisplayStyle::text,
        .cramped = false,
    };
    res.body = layout_seq(doc.body, root_ctx);

    if (!doc.tag.empty()) {
      res.has_tag = true;
      const StyleCtx tag_ctx{.style = MathDisplayStyle::text, .cramped = false};
      if (doc.tag_starred) {
        res.tag = layout_seq(doc.tag, tag_ctx);
      } else {
        const MathNode open_paren{.value = SymbolNode{.codepoint = U'(', .atom_class = AtomClass::open}};
        const MathNode close_paren{.value = SymbolNode{.codepoint = U')', .atom_class = AtomClass::close}};
        std::vector<const MathNode*> flat;
        flat.reserve(doc.tag.size() + 2U);
        flat.push_back(&open_paren);
        append_flattened(flat, doc.tag);
        flat.push_back(&close_paren);
        res.tag = layout_flat(flat, tag_ctx);
      }
    }
    return res;
  }

private:
  [[nodiscard]] float pt_for(StyleCtx ctx) const noexcept {
    switch (ctx.style) {
      case MathDisplayStyle::display:
      case MathDisplayStyle::text:
        return base_pt_;
      case MathDisplayStyle::script:
        return base_pt_ * base_mc_.script_scale;
      case MathDisplayStyle::script_script:
        return base_pt_ * base_mc_.script_script_scale;
    }
    return base_pt_;
  }

  [[nodiscard]] MathConstants constants_for(StyleCtx ctx) const {
    const float pt = pt_for(ctx);
    if (std::abs(pt - base_pt_) < 0.01F) {
      return base_mc_;
    }
    return measurer_.math_constants(pt);
  }

  /// Build a single math glyph box (falling back to UTF-8 UI font if missing from math font).
  [[nodiscard]] StretchedGlyph make_glyph_box(std::uint32_t gid, float pt, char32_t fallback_cp = 0) {
    StretchedGlyph out{};
    if (gid != 0U) {
      const MathGlyphMetrics gm = measurer_.math_glyph_metrics(gid, pt);
      out.box.width = gm.advance;
      out.box.ascent = gm.ascent;
      out.box.descent = gm.descent;
      out.box.italic_correction = gm.italic_correction;
      out.box.top_accent_x = gm.top_accent_x;
      out.box.is_single_char = true;
      out.box.glyphs.push_back(MathGlyphItem{.glyph_id = gid, .x = 0.0F, .baseline_y = 0.0F, .pt = pt});
      out.ink_top = gm.ink_top;
      out.ink_bottom = gm.ink_bottom;
      out.x_min = gm.x_min;
      out.x_max = gm.x_max;
      return out;
    }
    if (fallback_cp == 0) {
      return out;
    }
    // Fallback: encode codepoint as UTF-8 in regular UI font (e.g. CJK characters written outside \text{}).
    std::string utf8;
    append_utf8_codepoint(utf8, fallback_cp);
    const FontMetrics fm = measurer_.metrics(pt, FontStyle::regular);
    const float adv = measurer_.advance(utf8, pt, FontStyle::regular);
    out.box.width = adv;
    out.box.ascent = fm.ascent * 0.85F;
    out.box.descent = fm.descent;
    out.box.top_accent_x = adv * 0.5F;
    out.box.is_single_char = true;
    out.box.text_runs.push_back(MathTextItem{.utf8 = std::move(utf8),
                                             .x = 0.0F,
                                             .baseline_y = 0.0F,
                                             .pt = pt,
                                             .width = adv,
                                             .style = FontStyle::regular});
    out.ink_top = out.box.ascent;
    out.ink_bottom = -out.box.descent;
    out.x_min = 0.0F;
    out.x_max = adv;
    return out;
  }

  /// Build an extensible vertical or horizontal glyph using OpenType MATH size variants and multi-part assemblies.
  [[nodiscard]] StretchedGlyph
  build_stretched_glyph(char32_t cp, float target_span, float pt, bool vertical, int script_level = 0) {
    const std::uint32_t base_gid = measurer_.math_glyph_for_codepoint(cp, script_level);
    if (base_gid == 0U) {
      return make_glyph_box(0U, pt, cp);
    }

    // 1. Check discrete size variants first.
    const auto variants = measurer_.math_glyph_variants(base_gid, pt, vertical);
    std::uint32_t largest_var = base_gid;
    float largest_adv = 0.0F;
    for (const auto& v : variants) {
      if (v.advance >= largest_adv) {
        largest_adv = v.advance;
        largest_var = v.glyph_id;
      }
      if (v.advance >= target_span * 0.96F) {
        return make_glyph_box(v.glyph_id, pt, cp);
      }
    }

    // 2. Try OpenType multi-part GlyphAssembly when target exceeds all discrete variants.
    const MathGlyphAssembly assembly = measurer_.math_glyph_assembly(base_gid, pt, vertical);
    if (!assembly.parts.empty()) {
      const MathConstants mc = measurer_.math_constants(pt);
      const float min_conn = vertical ? mc.min_connector_overlap_v : mc.min_connector_overlap_h;
      const bool has_extender =
          std::ranges::any_of(assembly.parts, [](const MathGlyphPart& p) { return p.is_extender; });

      constexpr int kMaxExtenderRep = 64;
      const AssemblySpan span0 = measure_assembly_rep(assembly.parts, 0, min_conn);
      int best_rep = -1;
      if (!has_extender) {
        if (span0.count > 0U) {
          best_rep = 0;
        }
      } else if (span0.count > 0U && span0.max_span >= target_span) {
        best_rep = 0;
      } else {
        const AssemblySpan span1 = measure_assembly_rep(assembly.parts, 1, min_conn);
        if (span1.max_span >= target_span) {
          best_rep = 1;
        } else {
          // For rep >= 1, each extra repetition adds a constant per-extender step.
          float step_max_span = 0.0F;
          for (const auto& p : assembly.parts) {
            if (p.is_extender) {
              const float self_max_ov = std::min(p.end_connector, p.start_connector);
              const float self_min_ov = std::min(self_max_ov, min_conn);
              step_max_span += p.full_advance - self_min_ov;
            }
          }
          if (step_max_span > 1e-4F) {
            const float needed = std::ceil((target_span - span1.max_span) / step_max_span);
            if (needed >= static_cast<float>(kMaxExtenderRep - 1)) {
              best_rep = kMaxExtenderRep;
            } else if (needed > 0.0F) {
              best_rep = 1 + static_cast<int>(needed);
            } else {
              best_rep = 1;
            }
            if (best_rep < kMaxExtenderRep &&
                measure_assembly_rep(assembly.parts, best_rep, min_conn).max_span < target_span) {
              ++best_rep;
            }
          } else {
            best_rep = 1;
          }
        }
      }

      if (best_rep >= 0) {
        const AssemblySpan chosen_span = measure_assembly_rep(assembly.parts, best_rep, min_conn);
        std::vector<MathGlyphPart> chosen;
        chosen.reserve(chosen_span.count);
        for (const auto& p : assembly.parts) {
          if (p.is_extender) {
            for (int r = 0; r < best_rep; ++r) {
              chosen.push_back(p);
            }
          } else {
            chosen.push_back(p);
          }
        }

        if (!chosen.empty()) {
          const float slack = std::max(0.0F, chosen_span.max_span - chosen_span.min_span);
          const float excess = std::clamp(chosen_span.max_span - target_span, 0.0F, slack);
          const float ratio = slack > 0.001F ? (excess / slack) : 0.0F;

          StretchedGlyph out{};
          out.box.italic_correction = assembly.italic_correction;
          out.box.glyphs.reserve(chosen.size());
          float pen = 0.0F;
          float max_w = 0.0F;
          float ink_top = -1e9F;
          float ink_bot = 1e9F;
          float x_min = 1e9F;
          float x_max = -1e9F;

          for (std::size_t i = 0; i < chosen.size(); ++i) {
            const MathGlyphMetrics gm = measurer_.math_glyph_metrics(chosen[i].glyph_id, pt);
            if (vertical) {
              // Vertical parts stack bottom-to-top: pen increases upward -> baseline_y = -pen in Y-down coords.
              out.box.glyphs.push_back(MathGlyphItem{
                  .glyph_id = chosen[i].glyph_id,
                  .x = 0.0F,
                  .baseline_y = -pen,
                  .pt = pt,
              });
              max_w = std::max(max_w, gm.advance);
              ink_top = std::max(ink_top, pen + gm.ink_top);
              ink_bot = std::min(ink_bot, pen + gm.ink_bottom);
              x_min = std::min(x_min, gm.x_min);
              x_max = std::max(x_max, gm.x_max);
            } else {
              // Horizontal parts stack left-to-right.
              out.box.glyphs.push_back(MathGlyphItem{
                  .glyph_id = chosen[i].glyph_id,
                  .x = pen,
                  .baseline_y = 0.0F,
                  .pt = pt,
              });
              ink_top = std::max(ink_top, gm.ink_top);
              ink_bot = std::min(ink_bot, gm.ink_bottom);
              x_min = std::min(x_min, pen + gm.x_min);
              x_max = std::max(x_max, pen + gm.x_max);
            }

            if (i + 1 < chosen.size()) {
              const float max_ov = std::min(chosen[i].end_connector, chosen[i + 1].start_connector);
              const float min_ov = std::min(max_ov, min_conn);
              const float ov = min_ov + ratio * (max_ov - min_ov);
              pen += chosen[i].full_advance - ov;
            } else {
              pen += chosen[i].full_advance;
            }
          }

          out.box.width = vertical ? max_w : pen;
          out.ink_top = ink_top > -1e8F ? ink_top : pen;
          out.ink_bottom = ink_bot < 1e8F ? ink_bot : 0.0F;
          out.box.ascent = std::max(0.0F, out.ink_top);
          out.box.descent = std::max(0.0F, -out.ink_bottom);
          out.x_min = x_min < 1e8F ? x_min : 0.0F;
          out.x_max = x_max > -1e8F ? x_max : out.box.width;
          out.box.top_accent_x = out.box.width * 0.5F;
          return out;
        }
      }
    }

    // Fallback to tallest/widest discrete variant available.
    return make_glyph_box(largest_var, pt, cp);
  }

  /// Build a vertical delimiter centered optically on `axis_height`.
  [[nodiscard]] MathBox make_centered_delimiter(char32_t cp, float target_h, float pt, float axis_height) {
    if (cp == 0) {
      return MathBox{};
    }
    StretchedGlyph sg = build_stretched_glyph(cp, target_h, pt, /*vertical=*/true);
    const float current_center_up = (sg.ink_top + sg.ink_bottom) * 0.5F;
    const float shift_up = axis_height - current_center_up;
    sg.box.shift(0.0F, -shift_up);
    sg.box.ascent = std::max(0.0F, sg.ink_top + shift_up);
    sg.box.descent = std::max(0.0F, -(sg.ink_bottom + shift_up));
    return std::move(sg.box);
  }

  /// Wrap `inner` with stretched left and/or right delimiters symmetric around `axis_height`.
  [[nodiscard]] MathBox wrap_delimiters(MathBox inner, char32_t left_d, char32_t right_d, StyleCtx ctx) {
    const float pt = pt_for(ctx);
    const MathConstants mc = constants_for(ctx);
    const float half = std::max(inner.ascent - mc.axis_height, inner.descent + mc.axis_height);
    const float target_h = std::max({pt * 0.94F, inner.ascent + inner.descent, 2.0F * half}) * 1.04F;
    const float pad = pt * 0.06F;

    MathBox out{};
    float pen_x = 0.0F;
    if (left_d != 0) {
      MathBox lb = make_centered_delimiter(left_d, target_h, pt, mc.axis_height);
      const float lb_w = lb.width;
      out.ascent = std::max(out.ascent, lb.ascent);
      out.descent = std::max(out.descent, lb.descent);
      out.merge_from(std::move(lb), pen_x, 0.0F);
      pen_x += lb_w + pad;
    }

    const float inner_w = inner.width;
    out.ascent = std::max(out.ascent, inner.ascent);
    out.descent = std::max(out.descent, inner.descent);
    out.merge_from(std::move(inner), pen_x, 0.0F);
    pen_x += inner_w;

    if (right_d != 0) {
      pen_x += pad;
      MathBox rb = make_centered_delimiter(right_d, target_h, pt, mc.axis_height);
      const float rb_w = rb.width;
      out.ascent = std::max(out.ascent, rb.ascent);
      out.descent = std::max(out.descent, rb.descent);
      out.merge_from(std::move(rb), pen_x, 0.0F);
      pen_x += rb_w;
    }
    out.width = pen_x;
    out.top_accent_x = pen_x * 0.5F;
    return out;
  }

  [[nodiscard]] MathBox layout_seq(std::span<const MathNode> nodes, StyleCtx ctx) {
    if (nodes.empty()) {
      return MathBox{};
    }
    // Flatten immediate RowNodes so inter-atom spacing and unary-minus resolution work across braces seamlessly.
    std::vector<const MathNode*> flat;
    flat.reserve(nodes.size());
    append_flattened(flat, nodes);
    return layout_flat(flat, ctx);
  }

  [[nodiscard]] MathBox layout_flat(std::span<const MathNode* const> flat, StyleCtx ctx) {
    MathBox out{};
    if (flat.empty()) {
      return out;
    }

    // Resolve atom classes with TeX binary-to-unary conversion (TeXbook Rule 5 & 6).
    std::vector<AtomClass> classes(flat.size(), AtomClass::ord);
    std::vector<bool> is_space(flat.size(), false);
    for (std::size_t i = 0; i < flat.size(); ++i) {
      is_space[i] = flat[i]->is<SpaceNode>();
      classes[i] = node_atom_class(*flat[i]);
    }

    std::optional<AtomClass> prev_non_space;
    for (std::size_t i = 0; i < flat.size(); ++i) {
      if (is_space[i]) {
        continue;
      }
      if (classes[i] == AtomClass::bin) {
        const bool prev_forces_ord = !prev_non_space.has_value() || *prev_non_space == AtomClass::bin ||
                                     *prev_non_space == AtomClass::op || *prev_non_space == AtomClass::rel ||
                                     *prev_non_space == AtomClass::open || *prev_non_space == AtomClass::punct;
        std::optional<AtomClass> next_non_space;
        for (std::size_t j = i + 1; j < flat.size(); ++j) {
          if (!is_space[j]) {
            next_non_space = classes[j];
            break;
          }
        }
        const bool next_forces_ord = !next_non_space.has_value() || *next_non_space == AtomClass::rel ||
                                     *next_non_space == AtomClass::close || *next_non_space == AtomClass::punct;
        if (prev_forces_ord || next_forces_ord) {
          classes[i] = AtomClass::ord;
        }
      }
      prev_non_space = classes[i];
    }

    const float pt = pt_for(ctx);
    const float mu = pt / 18.0F;
    float pen_x = 0.0F;
    std::optional<AtomClass> last_class;

    for (std::size_t i = 0; i < flat.size(); ++i) {
      if (const auto* sp = flat[i]->as<SpaceNode>(); sp != nullptr) {
        pen_x = std::max(0.0F, pen_x + sp->em * pt);
        continue;
      }
      if (last_class.has_value()) {
        pen_x += inter_atom_mu(*last_class, classes[i], ctx.is_script()) * mu;
      }
      MathBox child = layout_node(*flat[i], ctx);
      const float child_w = child.width;
      out.ascent = std::max(out.ascent, child.ascent);
      out.descent = std::max(out.descent, child.descent);
      if (flat.size() == 1U) {
        out.italic_correction = child.italic_correction;
        out.top_accent_x = child.top_accent_x;
        out.is_single_char = child.is_single_char;
      } else {
        out.italic_correction = child.italic_correction;
      }
      out.merge_from(std::move(child), pen_x, 0.0F);
      pen_x += child_w;
      last_class = classes[i];
    }

    out.width = pen_x;
    if (flat.size() > 1U) {
      out.top_accent_x = pen_x * 0.5F;
      out.is_single_char = false;
    }
    return out;
  }

  [[nodiscard]] MathBox layout_node(const MathNode& node, StyleCtx ctx) {
    return std::visit(
        [this, ctx](const auto& n) -> MathBox {
          using T = std::decay_t<decltype(n)>;
          if constexpr (std::is_same_v<T, SymbolNode>) {
            return layout_symbol(n, ctx);
          } else if constexpr (std::is_same_v<T, OperatorNameNode>) {
            return layout_operator_name(n, ctx);
          } else if constexpr (std::is_same_v<T, TextNode>) {
            return layout_text(n, ctx);
          } else if constexpr (std::is_same_v<T, SpaceNode>) {
            return MathBox{.width = std::max(0.0F, n.em * pt_for(ctx))};
          } else if constexpr (std::is_same_v<T, RowNode>) {
            return layout_seq(n.items, ctx);
          } else if constexpr (std::is_same_v<T, FractionNode>) {
            return layout_fraction(n, ctx);
          } else if constexpr (std::is_same_v<T, RadicalNode>) {
            return layout_radical(n, ctx);
          } else if constexpr (std::is_same_v<T, std::unique_ptr<ScriptNode>>) {
            return (n != nullptr) ? layout_script(*n, ctx) : MathBox{};
          } else if constexpr (std::is_same_v<T, DelimitedNode>) {
            return layout_delimited(n, ctx);
          } else if constexpr (std::is_same_v<T, AccentNode>) {
            return layout_accent(n, ctx);
          } else if constexpr (std::is_same_v<T, std::unique_ptr<MatrixNode>>) {
            return (n != nullptr) ? layout_matrix(*n, ctx) : MathBox{};
          } else if constexpr (std::is_same_v<T, StyleNode>) {
            return layout_seq(n.body, StyleCtx{.style = n.style, .cramped = ctx.cramped});
          } else if constexpr (std::is_same_v<T, PhantomNode>) {
            const MathBox inner = layout_seq(n.body, ctx);
            return MathBox{
                .width = n.keep_width ? inner.width : 0.0F,
                .ascent = n.keep_height ? inner.ascent : 0.0F,
                .descent = n.keep_height ? inner.descent : 0.0F,
            };
          } else if constexpr (std::is_same_v<T, ErrorNode>) {
            return layout_error(n, ctx);
          }
        },
        node.value);
  }

  [[nodiscard]] MathBox layout_symbol(const SymbolNode& sym, StyleCtx ctx) {
    const float pt = pt_for(ctx);
    const MathConstants mc = constants_for(ctx);

    if (sym.is_large_op && ctx.is_display()) {
      // Pick the display-size variant (e.g. ∑.s1, ∫.dsp) and center it vertically on the math axis.
      const std::uint32_t base_gid = measurer_.math_glyph_for_codepoint(sym.codepoint, 0);
      const auto variants = measurer_.math_glyph_variants(base_gid, pt, /*vertical=*/true);
      std::uint32_t chosen = base_gid;
      for (const auto& v : variants) {
        chosen = v.glyph_id;
        if (v.advance >= mc.display_operator_min_height * 0.90F) {
          break;
        }
      }
      StretchedGlyph sg = make_glyph_box(chosen, pt, sym.codepoint);
      const float current_center_up = (sg.ink_top + sg.ink_bottom) * 0.5F;
      const float shift_up = mc.axis_height - current_center_up;
      sg.box.shift(0.0F, -shift_up);
      sg.box.ascent = std::max(0.0F, sg.ink_top + shift_up);
      sg.box.descent = std::max(0.0F, -(sg.ink_bottom + shift_up));
      sg.box.is_single_char = false;  // Tall display operators position scripts from ascent/descent, not x-height.
      return std::move(sg.box);
    }

    const std::uint32_t gid = measurer_.math_glyph_for_codepoint(sym.codepoint, ctx.script_level());
    StretchedGlyph sg = make_glyph_box(gid, pt, sym.codepoint);
    if (sym.is_large_op) {
      const float current_center_up = (sg.ink_top + sg.ink_bottom) * 0.5F;
      const float shift_up = mc.axis_height - current_center_up;
      sg.box.shift(0.0F, -shift_up);
      sg.box.ascent = std::max(0.0F, sg.ink_top + shift_up);
      sg.box.descent = std::max(0.0F, -(sg.ink_bottom + shift_up));
      sg.box.is_single_char = false;
    }
    return std::move(sg.box);
  }

  [[nodiscard]] MathBox layout_operator_name(const OperatorNameNode& op, StyleCtx ctx) {
    const float pt = pt_for(ctx);
    MathBox out{};
    float pen_x = 0.0F;
    std::size_t pos = 0;
    while (pos < op.text.size()) {
      const auto [cp, len] = decode_utf8_codepoint(op.text, pos);
      pos += len;
      if (cp == U' ') {
        pen_x += pt * 0.22F;
        continue;
      }
      const std::uint32_t gid = measurer_.math_glyph_for_codepoint(cp, ctx.script_level());
      StretchedGlyph sg = make_glyph_box(gid, pt, cp);
      const float gw = sg.box.width;
      out.ascent = std::max(out.ascent, sg.box.ascent);
      out.descent = std::max(out.descent, sg.box.descent);
      out.merge_from(std::move(sg.box), pen_x, 0.0F);
      pen_x += gw;
    }
    out.width = pen_x;
    out.top_accent_x = pen_x * 0.5F;
    return out;
  }

  [[nodiscard]] MathBox layout_text(const TextNode& txt, StyleCtx ctx) {
    const float pt = pt_for(ctx);
    const FontMetrics fm = measurer_.metrics(pt, txt.style);
    const float w = measurer_.advance(txt.utf8, pt, txt.style);
    MathBox out{};
    out.width = w;
    out.ascent = fm.ascent * 0.85F;
    out.descent = fm.descent;
    out.top_accent_x = w * 0.5F;
    if (!txt.utf8.empty()) {
      out.text_runs.push_back(MathTextItem{
          .utf8 = txt.utf8,
          .x = 0.0F,
          .baseline_y = 0.0F,
          .pt = pt,
          .width = w,
          .style = txt.style,
          .is_error = false,
      });
    }
    return out;
  }

  [[nodiscard]] MathBox layout_error(const ErrorNode& err, StyleCtx ctx) {
    const float pt = std::max(9.0F, pt_for(ctx) * 0.90F);
    const FontMetrics fm = measurer_.metrics(pt, FontStyle::mono);
    const float w = measurer_.advance(err.raw, pt, FontStyle::mono);
    MathBox out{};
    out.width = w;
    out.ascent = fm.ascent * 0.88F;
    out.descent = fm.descent + 3.0F;
    out.top_accent_x = w * 0.5F;
    out.text_runs.push_back(MathTextItem{
        .utf8 = err.raw,
        .x = 0.0F,
        .baseline_y = 0.0F,
        .pt = pt,
        .width = w,
        .style = FontStyle::mono,
        .is_error = true,
    });
    out.wavy_lines.push_back(Rect{0.0F, 2.0F, w, 2.2F});
    return out;
  }

  [[nodiscard]] MathBox layout_fraction(const FractionNode& fn, StyleCtx ctx) {
    StyleCtx frac_ctx = ctx;
    if (fn.style_override > 0) {
      frac_ctx.style = MathDisplayStyle::display;
    } else if (fn.style_override < 0) {
      frac_ctx.style = MathDisplayStyle::text;
    }

    const float pt = pt_for(frac_ctx);
    const MathConstants mc = constants_for(frac_ctx);
    const bool disp = frac_ctx.is_display();

    MathBox num = layout_seq(fn.num, frac_ctx.for_numerator());
    MathBox denom = layout_seq(fn.denom, frac_ctx.for_denominator());

    const float axis = mc.axis_height;
    const float theta = fn.has_bar ? mc.fraction_rule_thickness : 0.0F;
    const float bar_top_up = axis + theta * 0.5F;
    const float bar_bot_up = axis - theta * 0.5F;

    float u = 0.0F;
    float v = 0.0F;
    if (fn.has_bar) {
      const float num_min_gap = disp ? mc.fraction_num_display_gap_min : mc.fraction_num_gap_min;
      const float denom_min_gap = disp ? mc.fraction_denom_display_gap_min : mc.fraction_denom_gap_min;
      u = disp ? mc.fraction_num_display_shift_up : mc.fraction_num_shift_up;
      v = disp ? mc.fraction_denom_display_shift_down : mc.fraction_denom_shift_down;
      u = std::max(u, bar_top_up + num_min_gap + num.descent);
      v = std::max(v, denom.ascent - bar_bot_up + denom_min_gap);
    } else {
      const float stack_gap = disp ? mc.stack_display_gap_min : mc.stack_gap_min;
      u = disp ? mc.stack_top_display_shift_up : mc.stack_top_shift_up;
      v = disp ? mc.stack_bottom_display_shift_down : mc.stack_bottom_shift_down;
      const float cur_gap = (u - num.descent) - (denom.ascent - v);
      if (cur_gap < stack_gap) {
        const float half_def = (stack_gap - cur_gap) * 0.5F;
        u += half_def;
        v += half_def;
      }
    }

    const float side_pad = fn.has_bar ? pt * 0.10F : 0.0F;
    const float num_w = num.width;
    const float num_asc = num.ascent;
    const float denom_w = denom.width;
    const float denom_desc = denom.descent;
    const float content_w = std::max(num_w, denom_w);
    const float bar_w = content_w + side_pad * 2.0F;
    const float outer_pad = fn.has_bar ? pt * 0.08F : 0.0F;

    MathBox out{};
    out.merge_from(std::move(num), outer_pad + (bar_w - num_w) * 0.5F, -u);
    out.merge_from(std::move(denom), outer_pad + (bar_w - denom_w) * 0.5F, +v);
    if (fn.has_bar) {
      out.rules.push_back(Rect{outer_pad, -bar_top_up, bar_w, theta});
    }
    out.width = bar_w + outer_pad * 2.0F;
    out.ascent = std::max(bar_top_up, u + num_asc);
    out.descent = std::max(-bar_bot_up, v + denom_desc);
    out.top_accent_x = out.width * 0.5F;

    if (fn.left_delim != 0 || fn.right_delim != 0) {
      return wrap_delimiters(std::move(out), fn.left_delim, fn.right_delim, frac_ctx);
    }
    return out;
  }

  [[nodiscard]] MathBox layout_radical(const RadicalNode& rn, StyleCtx ctx) {
    const float pt = pt_for(ctx);
    const MathConstants mc = constants_for(ctx);
    MathBox body = layout_seq(rn.body, ctx.as_cramped());

    const float body_w = body.width;
    const float body_asc = body.ascent;
    const float body_desc = body.descent;
    const float gap = ctx.is_display() ? mc.radical_display_vertical_gap : mc.radical_vertical_gap;
    const float rule_t = mc.radical_rule_thickness;
    const float min_inner_h = body_asc + body_desc + gap + rule_t;

    StretchedGlyph rad = build_stretched_glyph(U'\u221A', min_inner_h, pt, /*vertical=*/true, ctx.script_level());
    const float rad_w = rad.box.width;
    const float rad_h = std::max(min_inner_h, rad.ink_top - rad.ink_bottom);
    const float extra = std::max(0.0F, rad_h - min_inner_h);
    const float vinculum_top_up = body_asc + gap + rule_t + extra * 0.5F;
    const float rad_shift_up = vinculum_top_up - rad.ink_top;
    const float rad_bottom_up = rad.ink_bottom + rad_shift_up;

    MathBox out{};
    float rad_x = 0.0F;
    if (!rn.degree.empty()) {
      MathBox deg = layout_seq(rn.degree, StyleCtx{.style = MathDisplayStyle::script_script, .cramped = false});
      const float deg_x = std::max(0.0F, mc.radical_kern_before_degree);
      const float deg_bottom_up = rad_bottom_up + rad_h * mc.radical_degree_bottom_raise_percent;
      const float deg_base_up = deg_bottom_up + deg.descent;
      const float deg_w = deg.width;
      out.ascent = std::max(out.ascent, deg_base_up + deg.ascent);
      out.descent = std::max(out.descent, -(deg_base_up - deg.descent));
      out.merge_from(std::move(deg), deg_x, -deg_base_up);
      rad_x = std::max(0.0F, deg_x + deg_w + mc.radical_kern_after_degree);
    }

    const float body_pad = pt * 0.08F;
    out.merge_from(std::move(rad.box), rad_x, -rad_shift_up);
    out.merge_from(std::move(body), rad_x + rad_w + body_pad * 0.5F, 0.0F);
    // Join vinculum bar seamlessly into the top-right corner of the radical sign.
    const float bar_x = rad_x + rad_w - rule_t * 0.5F;
    const float bar_w = body_w + body_pad + rule_t * 0.5F;
    out.rules.push_back(Rect{bar_x, -vinculum_top_up, bar_w, rule_t});

    out.width = rad_x + rad_w + body_w + body_pad;
    out.ascent = std::max({out.ascent, vinculum_top_up + mc.radical_extra_ascender, body_asc + gap + rule_t});
    out.descent = std::max({out.descent, body_desc, std::max(0.0F, -rad_bottom_up)});
    out.top_accent_x = out.width * 0.5F;
    return out;
  }

  [[nodiscard]] MathBox layout_script(const ScriptNode& sn, StyleCtx ctx) {
    const float pt = pt_for(ctx);
    const MathConstants mc = constants_for(ctx);

    MathBox base = layout_seq(sn.base, ctx);
    const bool has_sub = !sn.sub.empty();
    const bool has_sup = !sn.sup.empty();
    if (!has_sub && !has_sup) {
      return base;
    }

    MathBox sub = has_sub ? layout_seq(sn.sub, ctx.for_sub()) : MathBox{};
    MathBox sup = has_sup ? layout_seq(sn.sup, ctx.for_sup()) : MathBox{};

    const float base_w = base.width;
    const float base_asc = base.ascent;
    const float base_desc = base.descent;
    const float base_ic = base.italic_correction;
    const float base_top_acc = base.top_accent_x;
    const bool base_single = base.is_single_char;
    const float sup_w = sup.width;
    const float sup_asc = sup.ascent;
    const float sup_desc = sup.descent;
    const float sub_w = sub.width;
    const float sub_asc = sub.ascent;
    const float sub_desc = sub.descent;

    // Case 1: Vertically stacked limits (`\sum_{k=1}^n`, `\lim_{x\to 0}`, `\overset`, `\overbrace^{...}`).
    if (base_wants_vertical_limits(sn.base, sn.limits_mode, ctx)) {
      const float total_w = std::max({base_w, sup_w, sub_w});
      MathBox out{};
      const float bx = (total_w - base_w) * 0.5F;
      out.merge_from(std::move(base), bx, 0.0F);
      out.ascent = base_asc;
      out.descent = base_desc;

      const float ic_shift = base_ic * 0.5F;
      if (has_sup) {
        const float u_shift =
            std::max(base_asc + mc.upper_limit_gap_min + sup_desc, base_asc + mc.upper_limit_baseline_rise_min);
        const float ux = std::clamp((total_w - sup_w) * 0.5F + ic_shift, 0.0F, std::max(0.0F, total_w - sup_w));
        out.merge_from(std::move(sup), ux, -u_shift);
        out.ascent = std::max(out.ascent, u_shift + sup_asc);
      }
      if (has_sub) {
        const float l_shift =
            std::max(base_desc + mc.lower_limit_gap_min + sub_asc, base_desc + mc.lower_limit_baseline_drop_min);
        const float lx = std::clamp((total_w - sub_w) * 0.5F - ic_shift, 0.0F, std::max(0.0F, total_w - sub_w));
        out.merge_from(std::move(sub), lx, +l_shift);
        out.descent = std::max(out.descent, l_shift + sub_desc);
      }
      out.width = total_w;
      out.top_accent_x = total_w * 0.5F;
      return out;
    }

    // Case 2: Side superscript / subscript (OpenType MATH / TeXbook Rule 18).
    float u = 0.0F;
    float v = 0.0F;
    if (!base_single) {
      u = std::max(0.0F, base_asc - mc.sup_baseline_drop_max);
      v = std::max(0.0F, base_desc + mc.sub_baseline_drop_min);
    }

    if (has_sup) {
      const float u_min = ctx.cramped ? mc.sup_shift_up_cramped : mc.sup_shift_up;
      u = std::max({u, u_min, sup_desc + mc.sup_bottom_min});
    }
    if (has_sub) {
      v = std::max({v, mc.sub_shift_down, sub_asc - mc.sub_top_max});
    }

    if (has_sup && has_sub) {
      const float gap = (u - sup_desc) - (sub_asc - v);
      if (gap < mc.sub_sup_gap_min) {
        float deficit = mc.sub_sup_gap_min - gap;
        const float room_up = std::max(0.0F, mc.sup_bottom_max_with_sub - (u - sup_desc));
        const float push_up = std::min(deficit, room_up);
        u += push_up;
        deficit -= push_up;
        v += deficit;
      }
    }

    const bool base_is_large_op =
        (sn.base.size() == 1U && sn.base[0].is<SymbolNode>() && sn.base[0].as<SymbolNode>()->is_large_op);
    const float sup_x = base_w + base_ic;
    const float sub_x = base_is_large_op ? std::max(0.0F, base_w - std::min(base_ic * 0.5F, pt * 0.14F)) : base_w;

    MathBox out{};
    out.merge_from(std::move(base), 0.0F, 0.0F);
    out.ascent = base_asc;
    out.descent = base_desc;
    float max_x = base_w;

    if (has_sup) {
      out.merge_from(std::move(sup), sup_x, -u);
      out.ascent = std::max(out.ascent, u + sup_asc);
      out.descent = std::max(out.descent, std::max(0.0F, sup_desc - u));
      max_x = std::max(max_x, sup_x + sup_w);
    }
    if (has_sub) {
      out.merge_from(std::move(sub), sub_x, +v);
      out.ascent = std::max(out.ascent, std::max(0.0F, sub_asc - v));
      out.descent = std::max(out.descent, v + sub_desc);
      max_x = std::max(max_x, sub_x + sub_w);
    }
    out.width = max_x + mc.space_after_script;
    out.top_accent_x = base_top_acc;
    return out;
  }

  [[nodiscard]] MathBox layout_delimited(const DelimitedNode& dn, StyleCtx ctx) {
    if (dn.fixed_scale > 0.0F) {
      const float pt = pt_for(ctx);
      const MathConstants mc = constants_for(ctx);
      return make_centered_delimiter(dn.left_delim, pt * dn.fixed_scale, pt, mc.axis_height);
    }
    MathBox inner = layout_seq(dn.body, ctx);
    return wrap_delimiters(std::move(inner), dn.left_delim, dn.right_delim, ctx);
  }

  [[nodiscard]] MathBox layout_accent(const AccentNode& acc, StyleCtx ctx) {
    const float pt = pt_for(ctx);
    const MathConstants mc = constants_for(ctx);
    MathBox base = layout_seq(acc.base, acc.is_under ? ctx : ctx.as_cramped());

    if (acc.is_overbar) {
      const float rule_t = mc.overbar_rule_thickness;
      const float top_up = base.ascent + mc.overbar_vertical_gap + rule_t;
      MathBox out = std::move(base);
      out.rules.push_back(Rect{0.0F, -top_up, out.width, rule_t});
      out.ascent = top_up + mc.overbar_extra_ascender;
      return out;
    }

    if (acc.is_underbar) {
      const float rule_t = mc.underbar_rule_thickness;
      const float top_down = base.descent + mc.underbar_vertical_gap;
      MathBox out = std::move(base);
      out.rules.push_back(Rect{0.0F, top_down, out.width, rule_t});
      out.descent = top_down + rule_t + mc.underbar_extra_descender;
      return out;
    }

    const float base_w = base.width;
    const float base_asc = base.ascent;
    const float base_desc = base.descent;
    const float base_ic = base.italic_correction;
    const float base_top_acc = base.top_accent_x;

    StretchedGlyph ag{};
    if (acc.stretchable) {
      ag = build_stretched_glyph(acc.accent_cp,
                                 std::max(base_w, pt * 0.50F),
                                 pt,
                                 /*vertical=*/false,
                                 ctx.script_level());
    } else {
      const std::uint32_t gid = measurer_.math_glyph_for_codepoint(acc.accent_cp, ctx.script_level());
      ag = make_glyph_box(gid, pt, acc.accent_cp);
    }

    const float acc_ink_center = (ag.x_min + ag.x_max) * 0.5F;
    const float base_anchor = acc.stretchable ? (base_w * 0.5F) : base_top_acc;
    float ax = base_anchor - acc_ink_center;
    float base_dx = 0.0F;
    if (ax + ag.x_min < 0.0F) {
      base_dx = -(ax + ag.x_min);
      ax += base_dx;
    }

    MathBox out{};
    out.merge_from(std::move(base), base_dx, 0.0F);
    out.ascent = base_asc;
    out.descent = base_desc;
    out.italic_correction = base_ic;

    if (acc.is_under) {
      // Underbrace / under-accent: place ink top cleanly below base.descent + gap.
      const float gap = pt * 0.14F;
      const float dy = base_desc + gap + ag.ink_top;
      out.merge_from(std::move(ag.box), ax, dy);
      out.descent = std::max(out.descent, dy - ag.ink_bottom + pt * 0.06F);
    } else {
      float shift_up = 0.0F;
      if (!acc.stretchable && ag.ink_bottom > pt * 0.25F) {
        // Non-stretching combining diacritic designed at accentBaseHeight (e.g. \hat, \tilde, \bar, \vec).
        shift_up = std::max(0.0F, base_asc - mc.accent_base_height);
      } else {
        // Wide/stretching top accent or arrow (\widehat, \overrightarrow, \overbrace): position ink bottom above base.
        const float gap = pt * 0.12F;
        shift_up = (base_asc + gap) - ag.ink_bottom;
      }
      out.merge_from(std::move(ag.box), ax, -shift_up);
      out.ascent = std::max(out.ascent, ag.ink_top + shift_up + pt * 0.04F);
    }

    out.width = std::max(base_dx + base_w, ax + ag.x_max);
    out.top_accent_x = base_dx + base_anchor;
    return out;
  }

  [[nodiscard]] MathBox layout_matrix(const MatrixNode& mat, StyleCtx ctx) {
    if (mat.rows.empty()) {
      return MathBox{};
    }

    StyleCtx cell_ctx = ctx;
    if (mat.kind == MatrixKind::smallmatrix) {
      cell_ctx.style = MathDisplayStyle::script;
    } else if (mat.kind == MatrixKind::dcases || mat.kind == MatrixKind::aligned || mat.kind == MatrixKind::gathered) {
      cell_ctx.style = MathDisplayStyle::display;
    } else {
      cell_ctx.style = MathDisplayStyle::text;
    }

    const float pt = pt_for(cell_ctx);
    const MathConstants mc = constants_for(ctx);
    const std::size_t row_count = mat.rows.size();
    std::size_t col_count = 0U;
    for (const auto& r : mat.rows) {
      col_count = std::max(col_count, r.size());
    }
    if (col_count == 0U) {
      return MathBox{};
    }

    // Keep each row sparse (`mat.rows[r].size()`) instead of dense `col_count` allocation.
    std::vector<std::vector<MathBox>> cells(row_count);
    std::vector<float> col_w(col_count, 0.0F);
    std::vector<float> row_asc(row_count, pt * 0.72F);
    std::vector<float> row_desc(row_count, pt * 0.28F);

    for (std::size_t r = 0; r < row_count; ++r) {
      const std::size_t rcols = mat.rows[r].size();
      cells[r].reserve(rcols);
      for (std::size_t c = 0; c < rcols; ++c) {
        MathBox box = layout_seq(mat.rows[r][c], cell_ctx);
        col_w[c] = std::max(col_w[c], box.width);
        row_asc[r] = std::max(row_asc[r], box.ascent);
        row_desc[r] = std::max(row_desc[r], box.descent);
        cells[r].push_back(std::move(box));
      }
    }

    const float row_gap =
        (mat.kind == MatrixKind::smallmatrix)
            ? (pt * 0.22F)
            : ((mat.kind == MatrixKind::cases || mat.kind == MatrixKind::dcases || mat.kind == MatrixKind::aligned)
                   ? (pt * 0.48F)
                   : (pt * 0.36F));

    const MatrixKind kind = mat.kind;
    auto col_gap_after = [col_count, kind, pt](std::size_t c) noexcept -> float {
      if (c + 1 >= col_count) {
        return 0.0F;
      }
      if (kind == MatrixKind::smallmatrix) {
        return pt * 0.45F;
      }
      if (kind == MatrixKind::cases || kind == MatrixKind::dcases) {
        return pt * 1.05F;
      }
      if (kind == MatrixKind::aligned) {
        // Pairwise (r, l) columns meet cleanly around `=`, while separate equation columns have wide gap.
        return ((c % 2U) == 0U) ? (pt * 0.26F) : (pt * 1.40F);
      }
      return pt * 0.85F;
    };

    auto align_for_col = [&mat, kind](std::size_t c) noexcept -> char {
      if (c < mat.col_aligns.size()) {
        return mat.col_aligns[c];
      }
      if (kind == MatrixKind::cases || kind == MatrixKind::dcases) {
        return 'l';
      }
      if (kind == MatrixKind::aligned) {
        return ((c % 2U) == 0U) ? 'r' : 'l';
      }
      return 'c';
    };

    std::vector<float> col_x(col_count, 0.0F);
    float total_w = 0.0F;
    for (std::size_t c = 0; c < col_count; ++c) {
      if (c < mat.vlines.size() && mat.vlines[c]) {
        total_w += pt * 0.30F;
      }
      col_x[c] = total_w;
      total_w += col_w[c];
      if (c + 1 < col_count) {
        const bool has_vline = (c + 1 < mat.vlines.size() && mat.vlines[c + 1]);
        total_w += has_vline ? (pt * 0.35F) : col_gap_after(c);
      }
    }
    if (col_count < mat.vlines.size() && mat.vlines[col_count]) {
      total_w += pt * 0.35F;
    }

    float total_h = 0.0F;
    std::vector<float> row_baseline_from_top(row_count, 0.0F);
    for (std::size_t r = 0; r < row_count; ++r) {
      if (r > 0) {
        total_h += row_gap;
      }
      row_baseline_from_top[r] = total_h + row_asc[r];
      total_h += row_asc[r] + row_desc[r];
    }

    // Center the grid vertically on the math axis: top = -(axis + total_h / 2).
    const float top_y = -(mc.axis_height + total_h * 0.5F);
    MathBox inner{};
    inner.width = total_w;
    inner.ascent = mc.axis_height + total_h * 0.5F;
    inner.descent = std::max(0.0F, total_h * 0.5F - mc.axis_height);
    inner.top_accent_x = total_w * 0.5F;

    for (std::size_t r = 0; r < row_count; ++r) {
      const float by = top_y + row_baseline_from_top[r];
      for (std::size_t c = 0; c < cells[r].size(); ++c) {
        MathBox& cell = cells[r][c];
        const char al = align_for_col(c);
        float dx = col_x[c];
        if (al == 'c') {
          dx += (col_w[c] - cell.width) * 0.5F;
        } else if (al == 'r') {
          dx += (col_w[c] - cell.width);
        }
        inner.merge_from(std::move(cell), dx, by);
      }
    }

    // Optional vertical rules for `\begin{array}{c|c}`.
    if (mat.kind == MatrixKind::array && !mat.vlines.empty()) {
      const float rule_w = std::max(0.85F, mc.fraction_rule_thickness * 0.85F);
      for (std::size_t i = 0; i < mat.vlines.size() && i <= col_count; ++i) {
        if (!mat.vlines[i]) {
          continue;
        }
        float vx = 0.0F;
        if (i == 0) {
          vx = pt * 0.12F;
        } else if (i == col_count) {
          vx = total_w - pt * 0.12F;
        } else {
          vx = (col_x[i - 1] + col_w[i - 1] + col_x[i]) * 0.5F;
        }
        inner.rules.push_back(Rect{vx, top_y, rule_w, total_h});
      }
    }

    switch (mat.kind) {
      case MatrixKind::pmatrix:
        return wrap_delimiters(std::move(inner), U'(', U')', ctx);
      case MatrixKind::bmatrix:
        return wrap_delimiters(std::move(inner), U'[', U']', ctx);
      case MatrixKind::Bmatrix:
        return wrap_delimiters(std::move(inner), U'{', U'}', ctx);
      case MatrixKind::vmatrix:
        return wrap_delimiters(std::move(inner), U'|', U'|', ctx);
      case MatrixKind::Vmatrix:
        return wrap_delimiters(std::move(inner), U'\u2016', U'\u2016', ctx);
      case MatrixKind::cases:
      case MatrixKind::dcases:
        return wrap_delimiters(std::move(inner), U'{', 0, ctx);
      case MatrixKind::matrix:
      case MatrixKind::smallmatrix:
      case MatrixKind::aligned:
      case MatrixKind::gathered:
      case MatrixKind::array:
        return inner;
    }
    return inner;
  }

  float base_pt_{14.0F};
  TextMeasurer& measurer_;
  MathConstants base_mc_{};
};

}  // namespace

MathLayoutResult layout_math(const MathDocument& doc, float base_pt, bool display_mode, TextMeasurer& measurer) {
  MathLayouter layouter{base_pt, measurer};
  return layouter.layout_document(doc, display_mode);
}

MathLayoutResult layout_math(std::string_view tex, float base_pt, bool display_mode, TextMeasurer& measurer) {
  return layout_math(parse_math(tex), base_pt, display_mode, measurer);
}

}  // namespace orangutan::vkui::math
