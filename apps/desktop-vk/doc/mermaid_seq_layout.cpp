#include "doc/mermaid_layout_internal.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "doc/mermaid_shapes.hpp"

namespace orangutan::vkui::mermaid::detail {
namespace {

constexpr float kActBarW = 10.0F;
constexpr float kActDepthShift = 3.5F;
constexpr float kActStrokePad = 0.5F;
constexpr float kMinFragW = 120.0F;

[[nodiscard]] std::string_view fragment_tag_name(SeqFragmentKind kind) noexcept {
  switch (kind) {
    case SeqFragmentKind::loop_box:
      return "loop";
    case SeqFragmentKind::alt_box:
      return "alt";
    case SeqFragmentKind::opt_box:
      return "opt";
    case SeqFragmentKind::par_box:
      return "par";
    case SeqFragmentKind::critical_box:
      return "critical";
    case SeqFragmentKind::break_box:
      return "break";
    case SeqFragmentKind::rect_box:
      return "rect";
  }
  return "group";
}

}  // namespace

DiagramScene layout_sequence(const SequenceDiagram& seq, const DiagramPalette& pal, TextMeasurer& measurer) {
  DiagramScene scene{};
  if (seq.participants.empty()) {
    return scene;
  }

  const std::size_t n_part = seq.participants.size();
  const std::size_t n_step = seq.steps.size();
  const std::size_t n_frag = seq.fragments.size();

  // 1. Measure participant header boxes / actor labels.
  std::vector<WrappedText> part_wt(n_part);
  std::vector<float> part_w(n_part, 92.0F);
  float max_header_h = 38.0F;
  for (std::size_t i = 0U; i < n_part; ++i) {
    part_wt[i] = wrap_text(seq.participants[i].label, type::label, FontStyle::semibold, 140.0F, measurer);
    if (seq.participants[i].is_actor) {
      part_w[i] = std::max(74.0F, part_wt[i].width + 18.0F);
      max_header_h = std::max(max_header_h, 38.0F + part_wt[i].height + 6.0F);
    } else {
      part_w[i] = std::max(92.0F, part_wt[i].width + 26.0F);
      max_header_h = std::max(max_header_h, std::max(36.0F, part_wt[i].height + 16.0F));
    }
  }

  std::vector<WrappedText> step_wt(n_step);
  for (std::size_t s = 0U; s < n_step; ++s) {
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      const std::string text = (msg->number > 0U && !msg->label.empty())
                                   ? std::format("{}. {}", msg->number, msg->label)
                                   : (msg->number > 0U ? std::format("{}.", msg->number) : msg->label);
      step_wt[s] = wrap_text(text, type::meta, FontStyle::medium, kMaxSeqLabelW, measurer);
    } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
      step_wt[s] = wrap_text(note->text, type::meta, FontStyle::regular, kMaxNoteTextW, measurer);
    }
  }

  // 2. Compute adjacent lifeline spacing.
  std::vector<float> gap(n_part > 1U ? n_part - 1U : 0U, 0.0F);
  for (std::size_t i = 0U; i + 1U < n_part; ++i) {
    gap[i] = (part_w[i] + part_w[i + 1U]) * 0.5F + 30.0F;
  }
  for (std::size_t s = 0U; s < n_step; ++s) {
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      if (msg->from != msg->to) {
        const std::size_t lo = std::min(msg->from, msg->to);
        const std::size_t hi = std::max(msg->from, msg->to);
        if (hi == lo + 1U && lo < gap.size()) {
          gap[lo] = std::max(gap[lo], step_wt[s].width + 38.0F);
        }
      } else if (msg->from + 1U < n_part) {
        gap[msg->from] = std::max(gap[msg->from], step_wt[s].width + 58.0F);
      }
    } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
      const float nw = std::max(84.0F, step_wt[s].width + 24.0F);
      if (note->placement == SeqNotePlacement::right_of && note->p0 + 1U < n_part) {
        gap[note->p0] = std::max(gap[note->p0], nw + 34.0F);
      } else if (note->placement == SeqNotePlacement::left_of && note->p0 > 0U && note->p0 - 1U < gap.size()) {
        gap[note->p0 - 1U] = std::max(gap[note->p0 - 1U], nw + 34.0F);
      } else if (note->placement == SeqNotePlacement::over) {
        const std::size_t p0 = std::min(note->p0, n_part - 1U);
        const std::size_t p1 = std::min(note->p1, n_part - 1U);
        if (p0 == p1) {
          const float half_need = nw * 0.5F + 16.0F;
          if (p0 > 0U) {
            gap[p0 - 1U] = std::max(gap[p0 - 1U], half_need);
          }
          if (p0 + 1U < n_part) {
            gap[p0] = std::max(gap[p0], half_need);
          }
        } else {
          float cur_span = 0.0F;
          for (std::size_t i = p0; i < p1; ++i) {
            cur_span += gap[i];
          }
          const float needed_span = nw - 56.0F;
          if (cur_span < needed_span) {
            const float add_each = (needed_span - cur_span) / static_cast<float>(p1 - p0);
            for (std::size_t i = p0; i < p1; ++i) {
              gap[i] += add_each;
            }
          }
        }
      }
    }
  }

  std::vector<float> col_x(n_part, 0.0F);
  col_x[0] = part_w[0] * 0.5F;
  for (std::size_t i = 1U; i < n_part; ++i) {
    col_x[i] = col_x[i - 1U] + gap[i - 1U];
  }

  // 3. Step vertically through messages, notes, and fragment headers/sections/footers.
  std::vector<float> step_top(n_step, 0.0F);
  std::vector<float> step_mid(n_step, 0.0F);
  std::vector<float> step_bot(n_step, 0.0F);

  std::vector<float> frag_top_y(n_frag, 0.0F);
  std::vector<float> frag_bot_y(n_frag, 0.0F);
  std::vector<std::uint8_t> frag_opened(n_frag, 0U);
  std::vector<std::uint8_t> frag_closed(n_frag, 0U);
  std::vector<std::vector<float>> frag_sec_y(n_frag);

  float cur_y = max_header_h + 18.0F;
  for (std::size_t s = 0U; s < n_step; ++s) {
    for (std::size_t fi = 0U; fi < n_frag; ++fi) {
      if (seq.fragments[fi].start_step == s) {
        frag_top_y[fi] = cur_y;
        frag_opened[fi] = 1U;
        cur_y += 24.0F;
      }
    }
    for (std::size_t fi = 0U; fi < n_frag; ++fi) {
      for (const auto& sec : seq.fragments[fi].sections) {
        if (sec.start_step == s) {
          frag_sec_y[fi].push_back(cur_y);
          cur_y += 22.0F;
        }
      }
    }

    step_top[s] = cur_y;
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      const float lh = std::max(14.0F, step_wt[s].height);
      if (msg->from == msg->to) {
        step_mid[s] = cur_y + 8.0F;
        cur_y += std::max(34.0F, lh + 18.0F);
      } else {
        step_mid[s] = cur_y + lh + 5.0F;
        cur_y = step_mid[s] + 12.0F;
      }
    } else {
      const float nh = std::max(26.0F, step_wt[s].height + 12.0F);
      step_mid[s] = cur_y + nh * 0.5F;
      cur_y += nh + 12.0F;
    }
    step_bot[s] = cur_y;

    for (std::size_t fi = 0U; fi < n_frag; ++fi) {
      if (seq.fragments[fi].end_step == s + 1U) {
        cur_y += 8.0F;
        frag_bot_y[fi] = cur_y;
        frag_closed[fi] = 1U;
        cur_y += 10.0F;
      }
    }
  }
  for (std::size_t fi = 0U; fi < n_frag; ++fi) {
    if (frag_opened[fi] == 0U) {
      frag_top_y[fi] = cur_y;
      cur_y += 32.0F;
      frag_bot_y[fi] = cur_y;
      cur_y += 10.0F;
    } else if (frag_closed[fi] == 0U) {
      cur_y += 8.0F;
      frag_bot_y[fi] = cur_y;
      cur_y += 10.0F;
    }
  }

  const float lifeline_top = max_header_h;
  const float lifeline_bot = std::max(cur_y + 10.0F, lifeline_top + 40.0F);
  const bool draw_footer_boxes = (n_step >= 8U);

  // Return exact outer left or right X edge of any stacked activation bars on participant `p` at step `s`.
  // Nested bars shift right by `depth * kActDepthShift`, so the left and right bar faces are asymmetric around `col_x`.
  auto active_bar_edge_x = [&seq, &col_x](std::size_t p, std::size_t s, bool right_side) noexcept -> float {
    float left_edge = col_x[p];
    float right_edge = col_x[p];
    bool any = false;
    for (const auto& act : seq.activations) {
      if (act.participant == p && s >= act.start_step && s < act.end_step) {
        const float bx = col_x[p] - kActBarW * 0.5F + static_cast<float>(act.depth) * kActDepthShift;
        const float bar_l = bx - kActStrokePad;
        const float bar_r = bx + kActBarW + kActStrokePad;
        if (!any) {
          left_edge = bar_l;
          right_edge = bar_r;
          any = true;
        } else {
          left_edge = std::min(left_edge, bar_l);
          right_edge = std::max(right_edge, bar_r);
        }
      }
    }
    return right_side ? right_edge : left_edge;
  };

  // -------------------------------------------------------------------------
  // Emit sequence primitives in strict back-to-front visual z-order
  // -------------------------------------------------------------------------

  // 1. Control fragments (`loop` / `alt` / `opt` / `par` / `rect`)
  const FontMetrics tm = measurer.metrics(type::meta, FontStyle::semibold);
  const float tag_h = 20.0F;
  const float tag_base_off = tm.baseline_offset_for_center(tag_h);
  const float sec_base_off = tm.baseline_offset_for_center(18.0F);

  for (std::size_t fi = 0U; fi < n_frag; ++fi) {
    const SeqFragment& frag = seq.fragments[fi];
    std::size_t min_p = n_part;
    std::size_t max_p = 0U;
    for (std::size_t s = frag.start_step; s < std::min(frag.end_step, n_step); ++s) {
      if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
        min_p = std::min({min_p, msg->from, msg->to});
        max_p = std::max({max_p, msg->from, msg->to});
      } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
        min_p = std::min({min_p, note->p0, note->p1});
        max_p = std::max({max_p, note->p0, note->p1});
      }
    }
    if (min_p > max_p || max_p >= n_part) {
      min_p = 0U;
      max_p = n_part - 1U;
    }
    const float raw_x0 = col_x[min_p] - part_w[min_p] * 0.5F - 14.0F;
    const float raw_x1 = col_x[max_p] + part_w[max_p] * 0.5F + 14.0F;
    const float raw_w = raw_x1 - raw_x0;
    const float max_inset = std::max(0.0F, (raw_w - kMinFragW) * 0.5F);
    const float inset = std::min(static_cast<float>(frag.depth) * 6.0F, max_inset);
    const float fx0 = raw_x0 + inset;
    const float fx1 = raw_x1 - inset;
    const float fw = std::max(kMinFragW, fx1 - fx0);
    const float fcx = (raw_x0 + raw_x1) * 0.5F;
    const float fy0 = frag_top_y[fi];
    const float fy1 = frag_bot_y[fi];
    const Rect fr{(fx1 - fx0 >= kMinFragW) ? fx0 : (fcx - kMinFragW * 0.5F), fy0, fw, std::max(28.0F, fy1 - fy0)};

    emit_rect(scene, fr, 6.0F, pal.fragment_fill, pal.fragment_border, 1.0F);
    scene.container_boxes.push_back(DiagramContainerBox{.id = std::format("frag_{}", fi), .rect = fr});

    const std::string_view tag = fragment_tag_name(frag.kind);
    const float tag_w = measurer.advance(tag, type::meta, FontStyle::semibold) + 16.0F;
    emit_rect(scene, Rect{fr.x + 1.0F, fr.y + 1.0F, tag_w, tag_h}, 5.0F, pal.fragment_tag_bg);
    scene.labels.push_back(SceneLabel{
        .box = Rect{fr.x + 9.0F, fr.y + 1.0F, tag_w - 16.0F, tag_h},
        .baseline = fr.y + 1.0F + tag_base_off,
        .pt = type::meta,
        .font = FontStyle::semibold,
        .color = pal.fragment_tag_fg,
        .text = std::string{tag},
        .selectable = false,
    });
    if (!frag.label.empty()) {
      const std::string cond = std::format("[{}]", frag.label);
      const float cw = measurer.advance(cond, type::meta, FontStyle::medium);
      scene.labels.push_back(SceneLabel{
          .box = Rect{fr.x + tag_w + 8.0F, fr.y + 1.0F, cw, tag_h},
          .baseline = fr.y + 1.0F + tag_base_off,
          .pt = type::meta,
          .font = FontStyle::medium,
          .color = pal.muted,
          .text = cond,
          .selectable = false,
      });
    }

    const auto& sec_ys = frag_sec_y[fi];
    for (std::size_t si = 0U; si < sec_ys.size() && si < frag.sections.size(); ++si) {
      const float sy = sec_ys[si];
      emit_dashed_line(scene, fr.x + 1.0F, sy, fr.x + fr.w - 1.0F, sy, 1.15F, pal.fragment_border, 5.0F, 4.0F);
      if (!frag.sections[si].label.empty()) {
        const std::string slabel = std::format("[{}]", frag.sections[si].label);
        const float sw = measurer.advance(slabel, type::meta, FontStyle::medium);
        scene.labels.push_back(SceneLabel{
            .box = Rect{fr.x + 10.0F, sy + 3.0F, sw, 18.0F},
            .baseline = sy + 3.0F + sec_base_off,
            .pt = type::meta,
            .font = FontStyle::medium,
            .color = pal.muted,
            .text = slabel,
            .selectable = false,
        });
      }
    }
  }

  // 2. Dashed participant lifelines
  for (std::size_t i = 0U; i < n_part; ++i) {
    emit_dashed_line(scene, col_x[i], lifeline_top, col_x[i], lifeline_bot, 1.25F, pal.node_border, 5.0F, 4.5F);
  }

  // 3. Activation bars aligned with message Y coordinates
  for (const auto& act : seq.activations) {
    if (act.participant >= n_part || n_step == 0U) {
      continue;
    }
    const std::size_t s0 = std::min(act.start_step, n_step - 1U);
    const std::size_t s1 = std::min(std::max(act.end_step, s0 + 1U) - 1U, n_step - 1U);
    const float y0 = step_mid[s0] - 2.0F;
    const float y1 = std::max(y0 + 18.0F, step_mid[s1] + 6.0F);
    const float bx = col_x[act.participant] - kActBarW * 0.5F + static_cast<float>(act.depth) * kActDepthShift;
    emit_rect(scene, Rect{bx, y0, kActBarW, y1 - y0}, 2.5F, pal.accent_fill, pal.accent_border, 1.2F);
  }

  // 4. Participant headers (and bottom mirror boxes for tall diagrams)
  auto emit_participant_box =
      [&scene, &seq, &col_x, &part_w, &part_wt, &pal, max_header_h](std::size_t i, float top_y, bool record_box) {
        const Rect box{col_x[i] - part_w[i] * 0.5F, top_y, part_w[i], max_header_h};
        if (seq.participants[i].is_actor) {
          emit_actor_icon(scene, col_x[i], top_y + 2.0F, pal.accent_border, pal.accent_fill);
          emit_centered_lines(scene, part_wt[i], col_x[i], top_y + 39.0F, type::label, FontStyle::semibold, pal.text);
        } else {
          const float bh = std::max(36.0F, part_wt[i].height + 16.0F);
          const Rect r{col_x[i] - part_w[i] * 0.5F, top_y + (max_header_h - bh), part_w[i], bh};
          emit_rect(scene, r, 7.0F, pal.node_fill, pal.node_border, 1.25F);
          emit_centered_lines(scene,
                              part_wt[i],
                              r.center_x(),
                              r.y + (r.h - part_wt[i].height) * 0.5F,
                              type::label,
                              FontStyle::semibold,
                              pal.text);
        }
        if (record_box) {
          scene.node_boxes.push_back(DiagramNodeBox{.id = seq.participants[i].id, .rect = box});
        }
      };

  for (std::size_t i = 0U; i < n_part; ++i) {
    emit_participant_box(i, 0.0F, /*record_box=*/true);
    if (draw_footer_boxes) {
      emit_participant_box(i, lifeline_bot, /*record_box=*/false);
    }
  }

  // 5. Messages & notes
  for (std::size_t s = 0U; s < n_step; ++s) {
    if (const auto* msg = std::get_if<SeqMessage>(&seq.steps[s])) {
      if (msg->from >= n_part || msg->to >= n_part) {
        continue;
      }
      const EdgeStyle estyle = msg->dashed ? EdgeStyle::dashed : EdgeStyle::solid;
      if (msg->from == msg->to) {
        const float x0 = active_bar_edge_x(msg->from, s, /*right_side=*/true);
        const float y0 = step_mid[s];
        const float y1 = y0 + 20.0F;
        const float loop_x = x0 + 36.0F;
        const float start_x = (msg->start_arrow == ArrowHead::normal) ? (x0 + 6.5F) : x0;
        emit_styled_segment(scene, Pt{start_x, y0}, Pt{loop_x, y0}, estyle, pal.edge_stroke);
        emit_styled_segment(scene, Pt{loop_x, y0}, Pt{loop_x, y1}, estyle, pal.edge_stroke);
        const float end_x = (msg->end_arrow == ArrowHead::normal) ? (x0 + 6.5F) : x0;
        emit_styled_segment(scene, Pt{loop_x, y1}, Pt{end_x, y1}, estyle, pal.edge_stroke);
        if (msg->start_arrow != ArrowHead::none) {
          emit_arrowhead(scene, Pt{x0, y0}, Pt{-1.0F, 0.0F}, msg->start_arrow, pal.edge_stroke, 1.5F);
        }
        emit_arrowhead(scene, Pt{x0, y1}, Pt{-1.0F, 0.0F}, msg->end_arrow, pal.edge_stroke, 1.5F);
        if (!step_wt[s].lines.empty()) {
          emit_left_lines(scene,
                          step_wt[s],
                          loop_x + 8.0F,
                          (y0 + y1) * 0.5F - step_wt[s].height * 0.5F,
                          type::meta,
                          FontStyle::medium,
                          pal.text);
        }
      } else {
        const bool going_right = (msg->to > msg->from);
        const float dir = going_right ? 1.0F : -1.0F;
        const float x_start = active_bar_edge_x(msg->from, s, /*right_side=*/going_right);
        const float x_end = active_bar_edge_x(msg->to, s, /*right_side=*/!going_right);
        const float y = step_mid[s];

        const float line_x0 = (msg->start_arrow == ArrowHead::normal) ? (x_start + dir * 6.5F) : x_start;
        const float line_x1 = (msg->end_arrow == ArrowHead::normal) ? (x_end - dir * 6.5F) : x_end;
        emit_styled_segment(scene, Pt{line_x0, y}, Pt{line_x1, y}, estyle, pal.edge_stroke);
        emit_arrowhead(scene, Pt{x_end, y}, Pt{dir, 0.0F}, msg->end_arrow, pal.edge_stroke, 1.5F);
        if (msg->start_arrow != ArrowHead::none) {
          emit_arrowhead(scene, Pt{x_start, y}, Pt{-dir, 0.0F}, msg->start_arrow, pal.edge_stroke, 1.5F);
        }
        if (!step_wt[s].lines.empty()) {
          const float cx = (x_start + x_end) * 0.5F;
          const float ly = y - step_wt[s].height - 5.0F;
          emit_centered_lines(scene, step_wt[s], cx, ly, type::meta, FontStyle::medium, pal.text);
        }
      }
    } else if (const auto* note = std::get_if<SeqNote>(&seq.steps[s])) {
      const std::size_t p0 = std::min(note->p0, n_part - 1U);
      const std::size_t p1 = std::min(note->p1, n_part - 1U);
      const float nw = std::max(84.0F, step_wt[s].width + 22.0F);
      const float nh = std::max(28.0F, step_wt[s].height + 14.0F);
      const float ny = step_top[s];
      Rect nr{};
      if (note->placement == SeqNotePlacement::left_of) {
        nr = Rect{col_x[p0] - nw - 14.0F, ny, nw, nh};
      } else if (note->placement == SeqNotePlacement::right_of) {
        nr = Rect{col_x[p0] + 14.0F, ny, nw, nh};
      } else {
        const float cx = (col_x[p0] + col_x[p1]) * 0.5F;
        const float span_w = std::max(nw, (col_x[p1] - col_x[p0]) + 56.0F);
        nr = Rect{cx - span_w * 0.5F, ny, span_w, nh};
      }
      emit_note_box(scene, nr, step_wt[s], pal);
    }
  }

  normalize_scene_bounds(scene);
  return scene;
}

}  // namespace orangutan::vkui::mermaid::detail
