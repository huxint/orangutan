#include "doc/markdown_layout_internal.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doc/doc_text_util.hpp"
#include "doc/iui_ast.hpp"
#include "doc/iui_layout.hpp"
#include "doc/mermaid_ast.hpp"
#include "doc/mermaid_layout.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::md {
namespace {

[[nodiscard]] Color token_color(const SyntaxPalette& pal, TokenKind kind) noexcept {
  switch (kind) {
    case TokenKind::plain:
      return pal.plain;
    case TokenKind::keyword:
      return pal.keyword;
    case TokenKind::type:
      return pal.type;
    case TokenKind::string:
      return pal.string;
    case TokenKind::number:
      return pal.number;
    case TokenKind::comment:
      return pal.comment;
    case TokenKind::function:
      return pal.function;
    case TokenKind::operator_tok:
      return pal.operator_tok;
    case TokenKind::preprocessor:
      return pal.preprocessor;
  }
  return pal.plain;
}

[[nodiscard]] bool is_diff_language(std::string_view lang) noexcept {
  return iequals(lang, "diff") || iequals(lang, "patch");
}

[[nodiscard]] bool is_mermaid_language(std::string_view lang) noexcept {
  return iequals(lang, "mermaid");
}

struct VisualCodeToken {
  TokenKind kind{TokenKind::plain};
  std::string text{};
  float width{0.0F};
};

struct VisualCodeLine {
  std::size_t source_line_1based{0};  ///< 1-based line number on first wrapped line, 0 on continuation lines.
  char diff_sign{' '};                ///< '+', '-', or ' '.
  std::vector<VisualCodeToken> tokens{};
};

[[nodiscard]] std::vector<VisualCodeLine>
wrap_code_block(TextMeasurer& measurer, const CodeBlock& block, const MarkdownStyle& style, float inner_w) {
  const float eff_w = std::max(kMinLayoutWidth, inner_w);
  const float pt = style.code_font_size;
  const bool is_diff = is_diff_language(block.language);
  std::vector<VisualCodeLine> out;

  if (block.lines.empty()) {
    out.push_back(VisualCodeLine{.source_line_1based = 1U});
    return out;
  }

  for (std::size_t line_idx = 0U; line_idx < block.lines.size(); ++line_idx) {
    const CodeLine& src_line = block.lines[line_idx];
    char sign = ' ';
    if (is_diff && !src_line.tokens.empty()) {
      const std::string_view first_tok = src_line.tokens.front().slice(block.code);
      if (!first_tok.empty()) {
        const char c0 = first_tok.front();
        if (c0 == '+' && !first_tok.starts_with("+++")) {
          sign = '+';
        } else if (c0 == '-' && !first_tok.starts_with("---")) {
          sign = '-';
        }
      }
    }

    VisualCodeLine cur{.source_line_1based = line_idx + 1U, .diff_sign = sign};
    float cur_w = 0.0F;

    if (src_line.tokens.empty()) {
      out.push_back(std::move(cur));
      continue;
    }

    for (const CodeToken& tok : src_line.tokens) {
      const std::string_view tok_text = tok.slice(block.code);
      std::string expanded;
      expanded.reserve(tok_text.size());
      for (const char c : tok_text) {
        if (c == '\t') {
          expanded.append("  ");
        } else {
          expanded.push_back(c);
        }
      }

      const float tw = measurer.advance(expanded, pt, FontStyle::mono);
      if (cur_w + tw <= eff_w + 0.25F) {
        cur.tokens.push_back(VisualCodeToken{.kind = tok.kind, .text = std::move(expanded), .width = tw});
        cur_w += tw;
        continue;
      }

      if (!cur.tokens.empty() && tw <= eff_w) {
        out.push_back(std::move(cur));
        cur = VisualCodeLine{.source_line_1based = 0U, .diff_sign = sign};
        cur.tokens.push_back(VisualCodeToken{.kind = tok.kind, .text = std::move(expanded), .width = tw});
        cur_w = tw;
        continue;
      }

      std::size_t pos = 0U;
      while (pos < expanded.size()) {
        std::size_t end = pos;
        float chunk_w = 0.0F;
        while (end < expanded.size()) {
          const auto [cp, len] = decode_utf8_codepoint(expanded, end);
          static_cast<void>(cp);
          if (len == 0U) {
            break;
          }
          const float cw = measurer.advance(std::string_view{expanded}.substr(end, len), pt, FontStyle::mono);
          if (cur_w + chunk_w + cw > eff_w + 0.25F && (cur_w > 0.0F || end > pos)) {
            break;
          }
          chunk_w += cw;
          end += len;
        }
        if (end == pos) {
          if (!cur.tokens.empty()) {
            out.push_back(std::move(cur));
            cur = VisualCodeLine{.source_line_1based = 0U, .diff_sign = sign};
            cur_w = 0.0F;
            continue;
          }
          const auto [cp, len] = decode_utf8_codepoint(expanded, pos);
          static_cast<void>(cp);
          end = pos + std::max<std::size_t>(1U, len);
        }
        const std::string_view chunk_sv = std::string_view{expanded}.substr(pos, end - pos);
        const float exact_chunk_w = measurer.advance(chunk_sv, pt, FontStyle::mono);
        cur.tokens.push_back(VisualCodeToken{.kind = tok.kind, .text = std::string{chunk_sv}, .width = exact_chunk_w});
        cur_w += exact_chunk_w;
        pos = end;
        if (pos < expanded.size()) {
          out.push_back(std::move(cur));
          cur = VisualCodeLine{.source_line_1based = 0U, .diff_sign = sign};
          cur_w = 0.0F;
        }
      }
    }
    out.push_back(std::move(cur));
  }
  return out;
}

[[nodiscard]] LaidBlock
layout_mermaid_streaming(const CodeBlock& block, const MarkdownStyle& style, float eff_w, TextMeasurer& measurer) {
  LaidBlock out{};
  out.is_streaming_code = true;

  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
  const FontMetrics cm = measurer.metrics(style.code_font_size, FontStyle::mono);
  const float line_h = std::max(cm.line_height, style.code_font_size * 1.44F);

  // Extract up to the latest 4 non-empty lines as a streaming preview.
  std::vector<std::string_view> tail_lines;
  std::size_t pos = 0U;
  while (pos <= block.code.size()) {
    const std::size_t nl = block.code.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? block.code.size() : nl;
    std::string_view sv = std::string_view{block.code}.substr(pos, end - pos);
    if (!sv.empty() && sv.back() == '\r') {
      sv.remove_suffix(1U);
    }
    if (!sv.empty()) {
      tail_lines.push_back(sv);
    }
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }
  if (tail_lines.size() > 4U) {
    tail_lines.erase(tail_lines.begin(), tail_lines.end() - 4);
  }

  const float body_h = std::max(1.0F, static_cast<float>(tail_lines.size())) * line_h + kCodePadBottom;
  const float shimmer_y = kCodeMetaTop + kCodeMetaH + 1.0F;
  const float body_top_y = shimmer_y + 7.0F;
  const float total_h = body_top_y + body_h;
  const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;

  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect,
      .rect = Rect{0.0F, 0.0F, eff_w, total_h},
      .radius = kCodeRadius,
      .fill = style.code_bg,
  });
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::math_shimmer,
      .rect = Rect{kCodePadX, shimmer_y, std::max(0.0F, eff_w - kCodePadX * 2.0F), 2.0F},
      .radius = 1.0F,
      .fill = shimmer_col,
  });

  const std::string_view badge = "mermaid · streaming…";
  out.runs.push_back(LaidRun{
      .box = Rect{kCodePadX, kCodeMetaTop, measurer.advance(badge, type::meta, FontStyle::medium), kCodeMetaH},
      .baseline = kCodeMetaTop + lm.baseline_offset_for_center(kCodeMetaH),
      .pt = type::meta,
      .font = FontStyle::medium,
      .role = RunRole::marker,
      .color = style.muted,
      .text = std::string{badge},
      .selectable = false,
  });

  const float max_line_w = std::max(40.0F, eff_w - kCodePadX * 2.0F);
  float ly = body_top_y;
  for (std::size_t idx = 0U; idx < tail_lines.size(); ++idx) {
    const std::string_view clipped = truncate_utf8_prefix(tail_lines[idx], 96U);
    if (idx > 0U) {
      out.plain.push_back('\n');
    }
    const auto p_begin = static_cast<std::uint32_t>(out.plain.size());
    out.plain.append(clipped);
    const auto p_end = static_cast<std::uint32_t>(out.plain.size());
    const float lw = std::min(max_line_w, measurer.advance(clipped, style.code_font_size, FontStyle::mono));
    out.runs.push_back(LaidRun{
        .box = Rect{kCodePadX, ly, lw, line_h},
        .baseline = ly + cm.baseline_offset_for_center(line_h),
        .pt = style.code_font_size,
        .font = FontStyle::mono,
        .role = RunRole::text,
        .color = style.muted,
        .text = std::string{clipped},
        .plain_begin = p_begin,
        .plain_end = p_end,
        .selectable = true,
    });
    ly += line_h;
  }

  out.width = eff_w;
  out.height = total_h;
  return out;
}

[[nodiscard]] LaidBlock layout_mermaid_diagram(const CodeBlock& block,
                                               const mermaid::MermaidDiagram& diag,
                                               const MarkdownStyle& style,
                                               float eff_w,
                                               TextMeasurer& measurer,
                                               bool allow_hscroll,
                                               bool allow_toggles) {
  LaidBlock out{};
  out.plain = block.code;

  const bool dark_surface = style.canvas_bg.r < 0.5F;
  const mermaid::DiagramPalette pal =
      mermaid::DiagramPalette::for_theme(dark_surface, style.on_accent, style.accent, style.canvas_bg);
  const mermaid::DiagramScene scene = mermaid::layout_mermaid(diag, pal, measurer, eff_w);

  // Reserve a top-right hover lane so Source and Copy controls stay clear of diagram elements.
  constexpr float kActionBtnH = 22.0F;
  constexpr float kActionClearance = 28.0F;
  float min_ink_y = scene.height;
  for (const auto& p : scene.primitives) {
    min_ink_y = std::min(min_ink_y, p.rect.y);
  }
  for (const auto& lbl : scene.labels) {
    min_ink_y = std::min(min_ink_y, lbl.box.y);
  }
  const float dy = (min_ink_y < kActionClearance) ? (kActionClearance - min_ink_y) : 0.0F;
  const float body_h = std::max(56.0F, dy + scene.height);
  const bool scene_wider = scene.width > eff_w + 0.5F;
  const bool overflows = allow_hscroll && scene_wider;
  const std::uint8_t sg = overflows ? 1U : 0U;
  const float dx = scene_wider ? 0.0F : std::max(0.0F, (eff_w - scene.width) * 0.5F);

  if (allow_toggles) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_mermaid_source,
        .rect = Rect{std::max(0.0F, eff_w - 114.0F), 0.0F, 54.0F, kActionBtnH},
        .label = "Source",
        .hover_only = true,
        .is_button = true,
    });
  }
  out.actions.push_back(LaidAction{
      .kind = LaidAction::Kind::copy_code,
      .rect = Rect{std::max(0.0F, eff_w - 56.0F), 0.0F, 56.0F, kActionBtnH},
      .payload = block.code,
      .label = "Copy",
      .hover_only = true,
      .is_button = true,
  });

  out.decor.reserve(scene.primitives.size());
  for (const ScenePrimitive& p : scene.primitives) {
    out.decor.push_back(LaidDecor::from_primitive(p, dx, dy, sg));
  }

  out.runs.reserve(scene.labels.size() + 1U);
  for (const SceneLabel& lbl : scene.labels) {
    out.runs.push_back(LaidRun{
        .box = lbl.box.translated(dx, dy),
        .baseline = lbl.baseline + dy,
        .pt = lbl.pt,
        .font = lbl.font,
        .role = RunRole::marker,
        .color = lbl.color,
        .text = lbl.text,
        .selectable = false,
        .scroll_group = sg,
    });
  }

  // Selectable anchor covering diagram interior so Ctrl+A / drag-select / Ctrl+C copies Mermaid source.
  if (!out.plain.empty()) {
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, 0.0F, std::max(16.0F, eff_w), body_h},
        .baseline = body_h * 0.5F,
        .pt = style.code_font_size,
        .font = FontStyle::mono,
        .role = RunRole::diagram_anchor,
        .color = style.text,
        .text = block.code,
        .plain_begin = 0U,
        .plain_end = static_cast<std::uint32_t>(out.plain.size()),
        .selectable = true,
        .scroll_group = 0U,
    });
  }

  out.width = eff_w;
  out.height = body_h;
  out.scroll_viewport_w = eff_w;
  out.scroll_content_w = overflows ? scene.width : eff_w;
  out.scroll_clip_top = kActionBtnH;
  return out;
}

[[nodiscard]] LaidBlock
layout_iui_streaming(const CodeBlock& block, const MarkdownStyle& style, float eff_w, TextMeasurer& measurer) {
  LaidBlock out{};
  out.is_streaming_code = true;
  out.plain = block.code;

  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
  const float shimmer_y = kCodeMetaTop + kCodeMetaH + 1.0F;
  const float body_top_y = shimmer_y + 10.0F;
  const std::vector<std::string> hints = iui::extract_streaming_hints(block.code, 4U);
  const float body_h = hints.empty() ? 38.0F : 34.0F;
  const float total_h = body_top_y + body_h + kCodePadBottom;
  const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;
  const Color panel = style.panel_bg.a > 0.01F ? style.panel_bg : style.code_bg;

  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect,
      .rect = Rect{0.0F, 0.0F, eff_w, total_h},
      .radius = kCodeRadius,
      .fill = panel,
  });
  // Inset shimmer bar positioned below the metadata row.
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::math_shimmer,
      .rect = Rect{kCodePadX, shimmer_y, std::max(0.0F, eff_w - kCodePadX * 2.0F), 2.0F},
      .radius = 1.0F,
      .fill = shimmer_col,
  });

  const std::string_view badge = iui::streaming_badge(block.language, block.code);
  out.runs.push_back(LaidRun{
      .box = Rect{kCodePadX, kCodeMetaTop, measurer.advance(badge, type::meta, FontStyle::medium), kCodeMetaH},
      .baseline = kCodeMetaTop + lm.baseline_offset_for_center(kCodeMetaH),
      .pt = type::meta,
      .font = FontStyle::medium,
      .role = RunRole::marker,
      .color = style.muted,
      .text = std::string{badge},
      .selectable = false,
  });

  if (!hints.empty()) {
    float hx = kCodePadX;
    const float max_x = eff_w - kCodePadX;
    for (const std::string& h : hints) {
      const float tw = measurer.advance(h, type::meta, FontStyle::medium);
      const float pw = tw + 16.0F;
      if (hx > kCodePadX && hx + pw > max_x) {
        break;
      }
      const float clipped_pw = std::min(pw, std::max(40.0F, max_x - hx));
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{hx, body_top_y, clipped_pw, 22.0F},
          .radius = kRadiusPill,
          .fill = style.rule_color.with_alpha(0.45F),
      });
      out.runs.push_back(LaidRun{
          .box = Rect{hx + 8.0F, body_top_y, std::max(10.0F, clipped_pw - 16.0F), 22.0F},
          .baseline = body_top_y + lm.baseline_offset_for_center(22.0F),
          .pt = type::meta,
          .font = FontStyle::medium,
          .role = RunRole::text,
          .color = style.muted,
          .text = h,
          .selectable = false,
      });
      hx += clipped_pw + 8.0F;
    }
  } else {
    const float avail = std::max(60.0F, eff_w - kCodePadX * 2.0F);
    const std::array<float, 3> ratios = {0.68F, 0.92F, 0.52F};
    for (std::size_t idx = 0U; idx < ratios.size(); ++idx) {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{kCodePadX, body_top_y + static_cast<float>(idx) * 12.0F, avail * ratios[idx], 6.0F},
          .radius = 3.0F,
          .fill = style.rule_color.with_alpha(0.42F),
      });
    }
  }

  if (!out.plain.empty()) {
    out.runs.push_back(LaidRun{
        .box = Rect{kCodePadX, body_top_y, std::max(16.0F, eff_w - kCodePadX * 2.0F), body_h},
        .baseline = body_top_y + 14.0F,
        .pt = style.code_font_size,
        .font = FontStyle::mono,
        .role = RunRole::diagram_anchor,
        .color = style.muted,
        .text = block.code,
        .plain_begin = 0U,
        .plain_end = static_cast<std::uint32_t>(out.plain.size()),
        .selectable = true,
    });
  }

  out.width = eff_w;
  out.height = total_h;
  return out;
}

[[nodiscard]] LaidBlock layout_iui_scene(const CodeBlock& block,
                                         const iui::IuiBlock& parsed,
                                         const MarkdownStyle& style,
                                         float eff_w,
                                         TextMeasurer& measurer,
                                         bool allow_toggles) {
  LaidBlock out{};
  const iui::IuiPalette pal = iui_palette_from_style(style);
  const iui::IuiScene scene = iui::layout_iui(parsed, pal, measurer, eff_w);

  // Reserve a 26px top-right hover lane for Source and Copy controls.
  constexpr float kActionBtnH = 22.0F;
  constexpr float kActionClearance = 26.0F;
  const float dy = allow_toggles ? kActionClearance : 0.0F;

  if (allow_toggles) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_iui_source,
        .rect = Rect{std::max(0.0F, eff_w - 114.0F), 0.0F, 54.0F, kActionBtnH},
        .label = "Source",
        .hover_only = true,
        .is_button = true,
    });
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_code,
        .rect = Rect{std::max(0.0F, eff_w - 56.0F), 0.0F, 56.0F, kActionBtnH},
        .payload = block.code,
        .label = "Copy",
        .hover_only = true,
        .is_button = true,
    });
  }

  out.decor.reserve(scene.primitives.size());
  for (const ScenePrimitive& p : scene.primitives) {
    out.decor.push_back(LaidDecor::from_primitive(p, 0.0F, dy, 0U));
  }

  out.plain = scene.plain;
  bool any_selectable_run = false;
  out.runs.reserve(scene.labels.size() + 1U);
  for (const SceneLabel& lbl : scene.labels) {
    if (lbl.selectable && lbl.plain_end > lbl.plain_begin) {
      any_selectable_run = true;
    }
    out.runs.push_back(LaidRun{
        .box = lbl.box.translated(0.0F, dy),
        .baseline = lbl.baseline + dy,
        .pt = lbl.pt,
        .font = lbl.font,
        .role = lbl.selectable ? RunRole::text : RunRole::marker,
        .color = lbl.color,
        .text = lbl.text,
        .plain_begin = lbl.plain_begin,
        .plain_end = lbl.plain_end,
        .selectable = lbl.selectable,
    });
  }

  for (const auto& tz : scene.tooltips) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::hover_tooltip,
        .rect = tz.rect.translated(0.0F, dy),
        .payload = tz.text,
        .hover_fill = tz.hover_fill,
        .is_button = false,
    });
  }

  for (const auto& ab : scene.action_buttons) {
    LaidAction::Kind ak = LaidAction::Kind::iui_send_prompt;
    std::string payload = ab.value;
    switch (ab.kind) {
      case iui::ActionKind::send:
        ak = LaidAction::Kind::iui_send_prompt;
        break;
      case iui::ActionKind::prefill:
        ak = LaidAction::Kind::iui_prefill_prompt;
        break;
      case iui::ActionKind::open_file:
        if (!is_workspace_relative_file_link(ab.value)) {
          continue;  // Reject path traversal, absolute paths, schemes, or control bytes.
        }
        payload = strip_file_link_fragment(ab.value);
        ak = LaidAction::Kind::iui_open_file;
        break;
      case iui::ActionKind::copy:
        ak = LaidAction::Kind::iui_copy_text;
        break;
      case iui::ActionKind::open_url:
        if (!is_safe_open_url(ab.value)) {
          continue;  // Enforce http://, https://, mailto: allowlist.
        }
        ak = LaidAction::Kind::open_url;
        break;
    }
    out.actions.push_back(LaidAction{
        .kind = ak,
        .rect = ab.rect.translated(0.0F, dy),
        .payload = std::move(payload),
        .label = ab.label,
        .primary = ab.primary,
        .is_button = true,
    });
  }

  if (!out.plain.empty() && !any_selectable_run) {
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, dy, std::max(16.0F, scene.width), std::max(16.0F, scene.height)},
        .baseline = dy + scene.height * 0.5F,
        .pt = style.base_font_size,
        .font = FontStyle::regular,
        .role = RunRole::diagram_anchor,
        .color = style.text,
        .text = out.plain,
        .plain_begin = 0U,
        .plain_end = static_cast<std::uint32_t>(out.plain.size()),
        .selectable = true,
    });
  }

  out.width = eff_w;
  out.height = dy + scene.height;
  return out;
}

[[nodiscard]] LaidBlock layout_iui_tabs(const CodeBlock& block,
                                        const iui::TabsBlock& tabs,
                                        const MarkdownStyle& style,
                                        float eff_w,
                                        TextMeasurer& measurer,
                                        const BlockLayoutCtx& bctx) {
  LaidBlock out{};
  if (tabs.tabs.empty()) {
    return out;
  }

  constexpr float kActionBtnH = 22.0F;
  float cur_y = bctx.allow_toggles ? 26.0F : 0.0F;

  if (bctx.allow_toggles) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_iui_source,
        .rect = Rect{std::max(0.0F, eff_w - 114.0F), 0.0F, 54.0F, kActionBtnH},
        .label = "Source",
        .hover_only = true,
        .is_button = true,
    });
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::copy_code,
        .rect = Rect{std::max(0.0F, eff_w - 56.0F), 0.0F, 56.0F, kActionBtnH},
        .payload = block.code,
        .label = "Copy",
        .hover_only = true,
        .is_button = true,
    });
  }

  if (!tabs.title.empty()) {
    const FontMetrics tfm = measurer.metrics(type::ui, FontStyle::semibold);
    out.runs.push_back(LaidRun{
        .box = Rect{0.0F, cur_y, measurer.advance(tabs.title, type::ui, FontStyle::semibold), 20.0F},
        .baseline = cur_y + tfm.baseline_offset_for_center(20.0F),
        .pt = type::ui,
        .font = FontStyle::semibold,
        .role = RunRole::marker,
        .color = style.text,
        .text = tabs.title,
        .selectable = false,
    });
    cur_y += 24.0F;
  }

  const std::uint16_t active_idx =
      static_cast<std::uint16_t>(std::min<std::size_t>(bctx.ui.active_tab, tabs.tabs.size() - 1U));
  out.active_tab = active_idx;

  // Underline tab bar that wraps overflowing tabs onto additional rows instead of dropping them.
  constexpr float kTabBarH = 30.0F;
  constexpr float kTabPadX = 10.0F;
  constexpr float kTabGap = 4.0F;
  const float bar_y = cur_y;
  const FontMetrics fm_act = measurer.metrics(type::ui, FontStyle::semibold);
  const FontMetrics fm_idle = measurer.metrics(type::ui, FontStyle::medium);
  const FontMetrics fm_badge = measurer.metrics(type::meta, FontStyle::medium);

  float tx = 0.0F;
  float row_y = bar_y;
  const std::size_t divider_slot = out.decor.size();
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::divider,
      .rect = Rect{0.0F, bar_y + kTabBarH - 1.0F, eff_w, 1.0F},
      .fill = style.rule_color.with_alpha(0.75F),
  });

  for (std::size_t ti = 0U; ti < tabs.tabs.size(); ++ti) {
    const auto& tab = tabs.tabs[ti];
    const bool is_active = (ti == active_idx);
    const FontStyle fs = is_active ? FontStyle::semibold : FontStyle::medium;
    const float lw = measurer.advance(tab.label, type::ui, fs);
    const float bw = tab.badge.empty() ? 0.0F : (measurer.advance(tab.badge, type::meta, FontStyle::medium) + 12.0F);
    const float natural_w = kTabPadX * 2.0F + lw + (bw > 0.0F ? (6.0F + bw) : 0.0F);
    if (tx > 0.0F && tx + natural_w > eff_w + 1.0F) {
      tx = 0.0F;
      row_y += kTabBarH;
    }
    const float tab_w = std::min(natural_w, eff_w);
    const Rect tab_rect{tx, row_y, tab_w, kTabBarH - 1.0F};
    out.runs.push_back(LaidRun{
        .box = Rect{tx + kTabPadX, row_y, std::min(lw, std::max(0.0F, tab_w - kTabPadX * 2.0F)), kTabBarH - 2.0F},
        .baseline = row_y + (is_active ? fm_act : fm_idle).baseline_offset_for_center(kTabBarH - 2.0F),
        .pt = type::ui,
        .font = fs,
        .role = RunRole::marker,
        .color = is_active ? style.text : style.muted,
        .text = tab.label,
        .selectable = false,
    });
    if (!tab.badge.empty() && kTabPadX * 2.0F + lw + 6.0F + bw <= tab_w + 0.5F) {
      const float bx = tx + kTabPadX + lw + 6.0F;
      const float by = row_y + (kTabBarH - 18.0F) * 0.5F;
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{bx, by, bw, 17.0F},
          .radius = kRadiusPill,
          .fill = style.hover_bg.a > 0.01F ? style.hover_bg : style.rule_color.with_alpha(0.45F),
      });
      out.runs.push_back(LaidRun{
          .box = Rect{bx + 6.0F, by, bw - 12.0F, 17.0F},
          .baseline = by + fm_badge.baseline_offset_for_center(17.0F),
          .pt = type::meta,
          .font = FontStyle::medium,
          .role = RunRole::marker,
          .color = style.muted,
          .text = tab.badge,
          .selectable = false,
      });
    }
    if (is_active) {
      out.active_tab_rect = tab_rect;
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{tx + 2.0F, row_y + kTabBarH - 2.5F, std::max(8.0F, tab_w - 4.0F), 2.5F},
          .radius = 1.25F,
          .fill = style.accent,
      });
    }
    if (bctx.allow_toggles) {
      out.actions.push_back(LaidAction{
          .kind = LaidAction::Kind::select_tab,
          .rect = tab_rect,
          .label = tab.label,
          .aux_index = static_cast<std::uint32_t>(ti),
          .hover_fill =
              style.hover_bg.a > 0.01F ? style.hover_bg.with_alpha(0.45F) : style.rule_color.with_alpha(0.25F),
          .is_button = true,
      });
    }
    tx += tab_w + kTabGap;
  }

  out.decor[divider_slot].rect.y = row_y + kTabBarH - 1.0F;

  const float body_y = row_y + kTabBarH + 12.0F;
  const Document tab_doc = parse(tabs.tabs[active_idx].content, ParseOptions{.streaming = false});
  const LaidBlock body = layout_block_sequence(tab_doc.blocks,
                                               style,
                                               eff_w,
                                               measurer,
                                               bctx.list_depth,
                                               bctx.tab_depth + 1,
                                               bctx.footnote_previews);
  merge_child_block(out, body, 0.0F, body_y);

  out.width = eff_w;
  out.height = body_y + std::max(20.0F, body.height);
  return out;
}

}  // namespace

LaidBlock layout_code_block(const CodeBlock& block,
                            const MarkdownStyle& style,
                            float eff_w,
                            TextMeasurer& measurer,
                            const BlockLayoutCtx& bctx) {
  bool valid_mermaid_source_view = false;
  if (is_mermaid_language(block.language)) {
    if (!block.closed) {
      return layout_mermaid_streaming(block, style, eff_w, measurer);
    }
    const mermaid::MermaidDiagram diag = mermaid::parse_mermaid(block.code);
    if (diag.valid()) {
      if (!bctx.mermaid_show_source) {
        return layout_mermaid_diagram(block, diag, style, eff_w, measurer, bctx.allow_hscroll, bctx.allow_toggles);
      }
      valid_mermaid_source_view = true;
    }
  }

  bool valid_iui_source_view = false;
  if (style.intelligent_ui && iui::is_iui_fence_language(block.language)) {
    if (!block.closed) {
      if (iui::should_stream_as_iui(block.language, block.code)) {
        return layout_iui_streaming(block, style, eff_w, measurer);
      }
    } else {
      const iui::IuiBlock parsed = iui::parse_iui(block.language, block.code);
      if (parsed.valid()) {
        if (!bctx.ui.expanded) {
          if (parsed.kind == iui::IuiKind::tabs) {
            if (bctx.tab_depth < kMaxNestedTabDepth) {
              if (const auto* tb = std::get_if<iui::TabsBlock>(&parsed.data)) {
                return layout_iui_tabs(block, *tb, style, eff_w, measurer, bctx);
              }
            }
          } else {
            return layout_iui_scene(block, parsed, style, eff_w, measurer, bctx.allow_toggles);
          }
        } else {
          valid_iui_source_view = true;
        }
      }
    }
  }

  LaidBlock out{};
  out.is_streaming_code = !block.closed;

  const FontMetrics cm = measurer.metrics(style.code_font_size, FontStyle::mono);
  const float line_h = std::max(cm.line_height, style.code_font_size * 1.54F);

  const std::size_t src_line_count = std::max<std::size_t>(1U, block.lines.size());
  float gutter_w = 0.0F;
  if (style.code_line_numbers) {
    const std::string widest = std::to_string(src_line_count);
    gutter_w = std::max(24.0F, measurer.advance(widest, type::meta, FontStyle::mono) + 14.0F);
  }

  const float inner_w = std::max(kMinLayoutWidth, eff_w - kCodePadX * 2.0F - gutter_w);
  const std::vector<VisualCodeLine> vlines = wrap_code_block(measurer, block, style, inner_w);

  const bool should_collapse = style.collapse_long_code && bctx.allow_toggles && !bctx.code_expanded && block.closed &&
                               vlines.size() > kCodeCollapseThreshold;
  const std::size_t visible_count = should_collapse ? kCodeCollapseThreshold : vlines.size();
  const float footer_h = should_collapse ? 32.0F : 0.0F;
  const float code_top_y = kCodeMetaTop + kCodeMetaH + 4.0F;
  const float total_h = code_top_y + static_cast<float>(visible_count) * line_h + kCodePadBottom + footer_h;
  const bool dark_surface = style.canvas_bg.r < 0.5F;

  // Unified tonal surface for the code block.
  out.decor.push_back(LaidDecor{
      .kind = LaidDecor::Kind::rect,
      .rect = Rect{0.0F, 0.0F, eff_w, total_h},
      .radius = kCodeRadius,
      .fill = style.code_bg,
  });

  // Language label (`runs[0]` anchors the streaming pulse dot painted in `markdown_render`).
  const std::string lang_label =
      block.language.empty()
          ? std::string{"code"}
          : (is_mermaid_language(block.language) ? std::string{"mermaid · diagram"} : block.language);
  const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
  const float lang_w = measurer.advance(lang_label, type::meta, FontStyle::medium);
  out.runs.push_back(LaidRun{
      .box = Rect{kCodePadX, kCodeMetaTop, lang_w, kCodeMetaH},
      .baseline = kCodeMetaTop + lm.baseline_offset_for_center(kCodeMetaH),
      .pt = type::meta,
      .font = FontStyle::medium,
      .role = RunRole::marker,
      .color = style.on_accent ? style.muted : style.muted.with_alpha(0.75F),
      .text = lang_label,
      .selectable = false,
  });

  const float hdr_btn_y = kCodeMetaTop + (kCodeMetaH - 22.0F) * 0.5F;
  float right_limit = eff_w - 74.0F;
  out.actions.push_back(LaidAction{
      .kind = LaidAction::Kind::copy_code,
      .rect = Rect{eff_w - 66.0F, hdr_btn_y, 56.0F, 22.0F},
      .payload = block.code,
      .label = "Copy",
      .is_button = true,
  });
  if (bctx.allow_toggles && valid_mermaid_source_view) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_mermaid_source,
        .rect = Rect{std::max(8.0F, eff_w - 132.0F), hdr_btn_y, 62.0F, 22.0F},
        .label = "Diagram",
        .is_button = true,
    });
    right_limit = std::max(8.0F, eff_w - 140.0F);
  } else if (bctx.allow_toggles && valid_iui_source_view) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_iui_source,
        .rect = Rect{std::max(8.0F, eff_w - 122.0F), hdr_btn_y, 52.0F, 22.0F},
        .label = "View",
        .is_button = true,
    });
    right_limit = std::max(8.0F, eff_w - 130.0F);
  } else if (style.collapse_long_code && bctx.allow_toggles && bctx.code_expanded && block.closed &&
             vlines.size() > kCodeCollapseThreshold) {
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_code_collapse,
        .rect = Rect{eff_w - 132.0F, hdr_btn_y, 62.0F, 22.0F},
        .label = "Collapse",
        .is_button = true,
    });
    right_limit = std::max(8.0F, eff_w - 140.0F);
  }

  // Reserve room for the pulsing streaming dot painted at `lang_w + 10px` (radius 3px) when unclosed.
  float meta_x = kCodePadX + lang_w + (out.is_streaming_code ? 22.0F : 10.0F);
  const FontMetrics meta_mono = measurer.metrics(type::meta, FontStyle::mono);

  if (!block.title.empty() && meta_x + 48.0F < right_limit) {
    const auto [path_sv, range_sv] = split_path_and_line_range(block.title);
    const float path_w = measurer.advance(path_sv, type::meta, FontStyle::mono);
    const float range_w = range_sv.empty() ? 0.0F : measurer.advance(range_sv, type::meta, FontStyle::mono);
    const float pill_w = 15.0F + path_w + range_w;
    if (meta_x + pill_w <= right_limit) {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::icon,
          .rect = Rect{meta_x, kCodeMetaTop + (kCodeMetaH - 11.5F) * 0.5F, 11.5F, 11.5F},
          .fill = style.muted,
          .icon = IconKind::file_code,
      });
      out.runs.push_back(LaidRun{
          .box = Rect{meta_x + 15.0F, kCodeMetaTop, path_w, kCodeMetaH},
          .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
          .pt = type::meta,
          .font = FontStyle::mono,
          .role = RunRole::marker,
          .color = style.on_accent ? style.text : lerp_color(style.text, style.muted, 0.25F),
          .text = std::string{path_sv},
          .selectable = false,
      });
      if (!range_sv.empty()) {
        out.runs.push_back(LaidRun{
            .box = Rect{meta_x + 15.0F + path_w, kCodeMetaTop, range_w, kCodeMetaH},
            .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
            .pt = type::meta,
            .font = FontStyle::mono,
            .role = RunRole::marker,
            .color = style.muted.with_alpha(0.75F),
            .text = std::string{range_sv},
            .selectable = false,
        });
      }
      if (is_workspace_relative_file_link(path_sv)) {
        out.actions.push_back(LaidAction{
            .kind = LaidAction::Kind::iui_open_file,
            .rect = Rect{meta_x - 3.0F, hdr_btn_y, pill_w + 6.0F, 22.0F},
            .payload = std::string{path_sv},
            .label = std::string{block.title},
            .hover_fill = style.hover_bg.a > 0.01F ? style.hover_bg : style.rule_color.with_alpha(0.35F),
            .is_button = false,
        });
      }
      meta_x += pill_w + 10.0F;
    }
  }

  // Inline diff +N / -M line counts.
  if (is_diff_language(block.language)) {
    std::size_t added = 0U;
    std::size_t removed = 0U;
    for (const CodeLine& src_line : block.lines) {
      if (!src_line.tokens.empty()) {
        const std::string_view t0 = src_line.tokens.front().slice(block.code);
        if (!t0.empty()) {
          if (t0.front() == '+' && !t0.starts_with("+++")) {
            ++added;
          } else if (t0.front() == '-' && !t0.starts_with("---")) {
            ++removed;
          }
        }
      }
    }
    const Color add_col = style.green.a > 0.01F ? style.green : (dark_surface ? hex(0x34D399) : hex(0x0D9468));
    const Color del_col = style.red.a > 0.01F ? style.red : (dark_surface ? hex(0xF87171) : hex(0xDC2626));
    if (added > 0U) {
      const std::string s = std::format("+{}", added);
      const float sw = measurer.advance(s, type::meta, FontStyle::mono);
      if (meta_x + sw <= right_limit) {
        out.runs.push_back(LaidRun{
            .box = Rect{meta_x, kCodeMetaTop, sw, kCodeMetaH},
            .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
            .pt = type::meta,
            .font = FontStyle::mono,
            .role = RunRole::marker,
            .color = add_col,
            .text = s,
            .selectable = false,
        });
        meta_x += sw + 6.0F;
      }
    }
    if (removed > 0U) {
      const std::string s = std::format("-{}", removed);
      const float sw = measurer.advance(s, type::meta, FontStyle::mono);
      if (meta_x + sw <= right_limit) {
        out.runs.push_back(LaidRun{
            .box = Rect{meta_x, kCodeMetaTop, sw, kCodeMetaH},
            .baseline = kCodeMetaTop + meta_mono.baseline_offset_for_center(kCodeMetaH),
            .pt = type::meta,
            .font = FontStyle::mono,
            .role = RunRole::marker,
            .color = del_col,
            .text = s,
            .selectable = false,
        });
      }
    }
  }

  const float code_origin_x = kCodePadX + gutter_w;
  const Color diff_add_bg = dark_surface ? hex(0x10B981, 0.14F) : hex(0x10B981, 0.10F);
  const Color diff_del_bg = dark_surface ? hex(0xEF4444, 0.15F) : hex(0xEF4444, 0.10F);
  const FontMetrics num_m = measurer.metrics(type::meta, FontStyle::mono);

  float line_y = code_top_y;
  for (std::size_t vi = 0U; vi < visible_count; ++vi) {
    const VisualCodeLine& vline = vlines[vi];
    if (vi > 0U && vline.source_line_1based > 0U) {
      out.plain.push_back('\n');
    }
    if (vline.diff_sign == '+') {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{0.0F, line_y, eff_w, line_h},
          .fill = diff_add_bg,
      });
    } else if (vline.diff_sign == '-') {
      out.decor.push_back(LaidDecor{
          .kind = LaidDecor::Kind::rect,
          .rect = Rect{0.0F, line_y, eff_w, line_h},
          .fill = diff_del_bg,
      });
    }

    if (style.code_line_numbers && vline.source_line_1based > 0U) {
      const std::string num_str = std::to_string(vline.source_line_1based);
      const float nw = measurer.advance(num_str, type::meta, FontStyle::mono);
      out.runs.push_back(LaidRun{
          .box = Rect{code_origin_x - 14.0F - nw, line_y, nw, line_h},
          .baseline = line_y + num_m.baseline_offset_for_center(line_h),
          .pt = type::meta,
          .font = FontStyle::mono,
          .role = RunRole::code_line_num,
          .color = style.muted.with_alpha(0.52F),
          .text = num_str,
          .selectable = false,
      });
    }

    const float baseline_y = line_y + cm.baseline_offset_for_center(line_h);
    float tx = code_origin_x;
    for (const VisualCodeToken& tok : vline.tokens) {
      const auto p_begin = static_cast<std::uint32_t>(out.plain.size());
      out.plain.append(tok.text);
      const auto p_end = static_cast<std::uint32_t>(out.plain.size());
      out.runs.push_back(LaidRun{
          .box = Rect{tx, line_y, tok.width, line_h},
          .baseline = baseline_y,
          .pt = style.code_font_size,
          .font = FontStyle::mono,
          .role = RunRole::code_token,
          .color = token_color(style.syntax, tok.kind),
          .text = tok.text,
          .plain_begin = p_begin,
          .plain_end = p_end,
          .selectable = true,
      });
      tx += tok.width;
    }
    line_y += line_h;
  }

  if (should_collapse) {
    const std::size_t hidden = vlines.size() - visible_count;
    const Rect fade_rect{0.0F, line_y - line_h * 1.4F, eff_w, line_h * 1.4F};
    out.decor.push_back(LaidDecor{
        .kind = LaidDecor::Kind::code_fade,
        .rect = fade_rect,
        .fill = style.code_bg,
    });
    const Rect btn_rect{0.0F, total_h - footer_h, eff_w, footer_h};
    out.actions.push_back(LaidAction{
        .kind = LaidAction::Kind::toggle_code_collapse,
        .rect = btn_rect,
        .label = std::format("Show {} more lines", hidden),
        .is_button = true,
    });
  }

  out.width = eff_w;
  out.height = total_h;
  return out;
}

}  // namespace orangutan::vkui::md
