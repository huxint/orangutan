#include "doc/mermaid_layout.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doc/mermaid_layout_internal.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::mermaid {
namespace detail {

WrappedText wrap_text(std::string_view text, float pt, FontStyle font, float max_w, TextMeasurer& measurer) {
  const FontMetrics fm = measurer.metrics(pt, font);
  const float lh = std::max(fm.line_height, pt * 1.38F);
  WrappedText out{
      .line_height = lh,
      .baseline_offset = fm.baseline_offset_for_center(lh),
  };
  if (text.empty()) {
    return out;
  }

  auto push_line = [&out, &measurer, pt, font](std::string line, float known_w) {
    const float w = (known_w >= 0.0F) ? known_w : (line.empty() ? 0.0F : measurer.advance(line, pt, font));
    out.width = std::max(out.width, w);
    out.lines.push_back(WrappedTextLine{.text = std::move(line), .width = w});
  };

  auto push_wrapped_paragraph = [&out, &measurer, &push_line, pt, font, max_w](std::string_view para) {
    if (para.empty()) {
      out.lines.push_back(WrappedTextLine{});
      return;
    }
    const float para_w = measurer.advance(para, pt, font);
    if (para_w <= max_w) {
      push_line(std::string{para}, para_w);
      return;
    }

    // Break into UTF-8 tokens (ASCII words + spaces + individual CJK characters).
    std::vector<std::string_view> tokens;
    std::size_t pos = 0U;
    while (pos < para.size()) {
      const auto [cp, len] = decode_utf8_codepoint(para, pos);
      if (len == 0U) {
        break;
      }
      if (cp == U' ' || cp == U'\t' || is_cjk_or_wide(cp)) {
        tokens.push_back(para.substr(pos, len));
        pos += len;
      } else {
        const std::size_t start = pos;
        pos += len;
        while (pos < para.size()) {
          const auto [ncp, nlen] = decode_utf8_codepoint(para, pos);
          if (nlen == 0U || ncp == U' ' || ncp == U'\t' || is_cjk_or_wide(ncp)) {
            break;
          }
          pos += nlen;
        }
        tokens.push_back(para.substr(start, pos - start));
      }
    }

    std::string cur;
    float cur_w = -1.0F;
    auto flush_cur = [&cur, &cur_w, &push_line]() {
      bool trimmed = false;
      while (!cur.empty() && cur.back() == ' ') {
        cur.pop_back();
        trimmed = true;
      }
      if (!cur.empty()) {
        push_line(std::move(cur), trimmed ? -1.0F : cur_w);
      }
      cur.clear();
      cur_w = -1.0F;
    };

    for (const std::string_view tok : tokens) {
      if (cur.empty()) {
        if (tok == " " || tok == "\t") {
          continue;
        }
        cur.assign(tok);
        cur_w = -1.0F;
        continue;
      }
      std::string cand = cur;
      cand.append(tok);
      const float cand_w = measurer.advance(cand, pt, font);
      if (cand_w <= max_w) {
        cur = std::move(cand);
        cur_w = cand_w;
      } else {
        flush_cur();
        if (tok != " " && tok != "\t") {
          cur.assign(tok);
          cur_w = -1.0F;
        }
      }
    }
    flush_cur();
  };

  std::size_t pos = 0U;
  while (pos <= text.size()) {
    const std::size_t nl = text.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
    push_wrapped_paragraph(text.substr(pos, end - pos));
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }

  out.height = static_cast<float>(out.lines.size()) * lh;
  return out;
}

void emit_centered_lines(DiagramScene& scene,
                         const WrappedText& wt,
                         float cx,
                         float top_y,
                         float pt,
                         FontStyle font,
                         Color color) {
  float ly = top_y;
  for (const auto& line : wt.lines) {
    if (!line.text.empty()) {
      scene.labels.push_back(SceneLabel{
          .box = Rect{cx - line.width * 0.5F, ly, line.width, wt.line_height},
          .baseline = ly + wt.baseline_offset,
          .pt = pt,
          .font = font,
          .color = color,
          .text = line.text,
          .selectable = false,
      });
    }
    ly += wt.line_height;
  }
}

void emit_left_lines(DiagramScene& scene,
                     const WrappedText& wt,
                     float left_x,
                     float top_y,
                     float pt,
                     FontStyle font,
                     Color color) {
  float ly = top_y;
  for (const auto& line : wt.lines) {
    if (!line.text.empty()) {
      scene.labels.push_back(SceneLabel{
          .box = Rect{left_x, ly, line.width, wt.line_height},
          .baseline = ly + wt.baseline_offset,
          .pt = pt,
          .font = font,
          .color = color,
          .text = line.text,
          .selectable = false,
      });
    }
    ly += wt.line_height;
  }
}

void translate_scene(DiagramScene& scene, float dx, float dy) noexcept {
  for (auto& p : scene.primitives) {
    p.rect = p.rect.translated(dx, dy);
  }
  for (auto& l : scene.labels) {
    l.box = l.box.translated(dx, dy);
    l.baseline += dy;
  }
  for (auto& nb : scene.node_boxes) {
    nb.rect = nb.rect.translated(dx, dy);
  }
  for (auto& cb : scene.container_boxes) {
    cb.rect = cb.rect.translated(dx, dy);
  }
}

void normalize_scene_bounds(DiagramScene& scene) noexcept {
  float min_x = 1e9F;
  float min_y = 1e9F;
  float max_x = -1e9F;
  float max_y = -1e9F;
  for (const auto& p : scene.primitives) {
    min_x = std::min(min_x, p.rect.x);
    min_y = std::min(min_y, p.rect.y);
    max_x = std::max(max_x, p.rect.x + p.rect.w);
    max_y = std::max(max_y, p.rect.y + p.rect.h);
  }
  for (const auto& l : scene.labels) {
    min_x = std::min(min_x, l.box.x);
    min_y = std::min(min_y, l.box.y);
    max_x = std::max(max_x, l.box.x + l.box.w);
    max_y = std::max(max_y, l.box.y + l.box.h);
  }
  if (min_x < max_x && min_y < max_y) {
    translate_scene(scene, kDiagramPad - min_x, kDiagramPad - min_y);
    scene.width = (max_x - min_x) + kDiagramPad * 2.0F;
    scene.height = (max_y - min_y) + kDiagramPad * 2.0F;
  }
}

void scale_scene(DiagramScene& scene, float s) noexcept {
  auto scale_rect = [s](Rect& r) noexcept {
    r.x *= s;
    r.y *= s;
    r.w *= s;
    r.h *= s;
  };
  for (auto& p : scene.primitives) {
    scale_rect(p.rect);
    p.radius *= s;
    if (p.border_w > 0.0F) {
      p.border_w = std::max(0.85F, p.border_w * s);
    }
    if (p.kind == ScenePrimitiveKind::line || p.kind == ScenePrimitiveKind::dashed_line ||
        p.kind == ScenePrimitiveKind::triangle) {
      for (float& v : p.aux) {
        v *= s;
      }
    }
  }
  for (auto& l : scene.labels) {
    scale_rect(l.box);
    l.baseline *= s;
    l.pt *= s;
  }
  for (auto& nb : scene.node_boxes) {
    scale_rect(nb.rect);
  }
  for (auto& cb : scene.container_boxes) {
    scale_rect(cb.rect);
  }
  scene.width *= s;
  scene.height *= s;
}

}  // namespace detail

DiagramPalette DiagramPalette::for_theme(bool dark, bool on_accent, Color /*accent*/, Color canvas) noexcept {
  if (on_accent) {
    const Color solid_base = hex(0x3B45A8);
    return DiagramPalette{
        .canvas_bg = solid_base,
        .node_fill = hex(0x4954BD),
        .node_border = hex(0xFFFFFF, 0.55F),
        .accent_fill = hex(0x5560CE),
        .accent_border = hex(0xFFFFFF, 0.85F),
        .decision_fill = hex(0x695999),
        .decision_border = hex(0xFDE68A, 0.85F),
        .storage_fill = hex(0x3B668E),
        .storage_border = hex(0xA7F3D0, 0.80F),
        .subgraph_fill = hex(0x283180, 0.45F),
        .subgraph_border = hex(0xFFFFFF, 0.35F),
        .edge_stroke = hex(0xFFFFFF, 0.78F),
        .edge_label_bg = solid_base,
        .edge_label_border = Color{0, 0, 0, 0},
        .note_fill = hex(0x5C579E),
        .note_border = hex(0xFDE68A, 0.75F),
        .fragment_fill = hex(0x283180, 0.35F),
        .fragment_border = hex(0xFFFFFF, 0.38F),
        .fragment_tag_bg = hex(0xFFFFFF, 0.22F),
        .fragment_tag_fg = hex(0xFFFFFF),
        .text = hex(0xFFFFFF),
        .muted = hex(0xE0E5FF),
    };
  }

  if (dark) {
    const Color solid_bg = (canvas.a >= 0.99F) ? canvas : hex(0x121215);
    return DiagramPalette{
        .canvas_bg = solid_bg,
        .node_fill = hex(0x18181C),
        .node_border = hex(0x32323A),
        .accent_fill = hex(0x1F1F25),
        .accent_border = hex(0x52525E),
        .decision_fill = hex(0x221E17),
        .decision_border = hex(0xA68953),
        .storage_fill = hex(0x14221D),
        .storage_border = hex(0x469278),
        .subgraph_fill = hex(0x16161A, 0.82F),
        .subgraph_border = hex(0x282830),
        .edge_stroke = hex(0x848490),
        .edge_label_bg = solid_bg,
        .edge_label_border = Color{0, 0, 0, 0},
        .note_fill = hex(0x221E17),
        .note_border = hex(0x9E824B),
        .fragment_fill = hex(0x17171C, 0.62F),
        .fragment_border = hex(0x2C2C34),
        .fragment_tag_bg = hex(0x24242B),
        .fragment_tag_fg = hex(0xE4E4EA),
        .text = hex(0xF3F3F5),
        .muted = hex(0x9A9AA6),
    };
  }

  const Color solid_bg = (canvas.a >= 0.99F) ? canvas : hex(0xFFFFFF);
  return DiagramPalette{
      .canvas_bg = solid_bg,
      .node_fill = hex(0xFFFFFF),
      .node_border = hex(0xD4D4DA),
      .accent_fill = hex(0xF5F5F7),
      .accent_border = hex(0x9E9EA8),
      .decision_fill = hex(0xFBF8F1),
      .decision_border = hex(0xC9A469),
      .storage_fill = hex(0xF2FAF6),
      .storage_border = hex(0x5DA88E),
      .subgraph_fill = hex(0xFAFAFB, 0.85F),
      .subgraph_border = hex(0xE4E4E8),
      .edge_stroke = hex(0x767680),
      .edge_label_bg = solid_bg,
      .edge_label_border = Color{0, 0, 0, 0},
      .note_fill = hex(0xFBF8F1),
      .note_border = hex(0xCFAF74),
      .fragment_fill = hex(0xFAFAFB, 0.70F),
      .fragment_border = hex(0xE2E2E7),
      .fragment_tag_bg = hex(0xEFEFF2),
      .fragment_tag_fg = hex(0x27272A),
      .text = hex(0x111113),
      .muted = hex(0x64646E),
  };
}

DiagramScene
layout_mermaid(const MermaidDiagram& diagram, const DiagramPalette& palette, TextMeasurer& measurer, float max_width) {
  if (!diagram.valid()) {
    return DiagramScene{};
  }
  DiagramScene scene{};
  if (const auto* fc = std::get_if<FlowchartDiagram>(&diagram.data)) {
    scene = detail::layout_flowchart(*fc, palette, measurer);
  } else if (const auto* seq = std::get_if<SequenceDiagram>(&diagram.data)) {
    scene = detail::layout_sequence(*seq, palette, measurer);
  }
  // Scale moderately wide diagrams (up to ~1.30x viewport) to fit without clipping; wider ones scroll.
  if (max_width > 40.0F && scene.width > max_width + 0.5F) {
    const float ratio = max_width / scene.width;
    if (ratio >= 0.76F) {
      detail::scale_scene(scene, ratio);
    }
  }
  return scene;
}

}  // namespace orangutan::vkui::mermaid
