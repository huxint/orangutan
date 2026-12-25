#include "doc/markdown_layout_internal.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "doc/doc_text_util.hpp"
#include "doc/iui_ast.hpp"
#include "doc/math_layout.hpp"

namespace orangutan::vkui::md {
namespace {

static_assert(static_cast<std::uint8_t>(LaidDecor::Kind::rect) == static_cast<std::uint8_t>(ScenePrimitiveKind::rect));
static_assert(static_cast<std::uint8_t>(LaidDecor::Kind::icon) == static_cast<std::uint8_t>(ScenePrimitiveKind::icon));

struct HashAcc {
  Hash128 h{};

  void mix_u64(std::uint64_t v) noexcept {
    h.lo ^= v;
    h.lo *= 1099511628211ULL;
    h.hi ^= v + 0x9E3779B97F4A7C15ULL + (h.hi << 6U) + (h.hi >> 2U);
    h.hi *= 0x9E3779B185EBCA87ULL;
  }

  void mix_bytes(std::string_view sv) noexcept {
    mix_u64(sv.size());
    h = fnv1a_128_update(h, sv);
  }

  void mix_float(float f) noexcept {
    mix_u64(std::bit_cast<std::uint32_t>(f));
  }

  void mix_color(Color c) noexcept {
    mix_float(c.r);
    mix_float(c.g);
    mix_float(c.b);
    mix_float(c.a);
  }

  [[nodiscard]] std::uint64_t fold64() const noexcept {
    return h.lo ^ (h.hi * 0x9E3779B97F4A7C15ULL);
  }
};

void hash_inlines_fallback(HashAcc& acc, std::span<const InlineSpan> spans) noexcept {
  acc.mix_u64(spans.size());
  for (const auto& sp : spans) {
    acc.mix_u64(static_cast<std::uint64_t>(sp.kind));
    acc.mix_bytes(sp.text);
    acc.mix_bytes(sp.url);
  }
}

/// Fallback structural hash used only when a caller constructs a `BlockNode` outside `md::parse`.
void hash_block_fallback(HashAcc& acc, const BlockNode& block) noexcept {
  acc.mix_u64(block.value.index());
  std::visit(
      [&acc](const auto& node) {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, Heading>) {
          acc.mix_u64(static_cast<std::uint64_t>(node.level));
          hash_inlines_fallback(acc, node.spans);
        } else if constexpr (std::is_same_v<T, Paragraph>) {
          hash_inlines_fallback(acc, node.spans);
        } else if constexpr (std::is_same_v<T, CodeBlock>) {
          acc.mix_bytes(node.language);
          acc.mix_bytes(node.meta);
          acc.mix_bytes(node.title);
          acc.mix_bytes(node.code);
          acc.mix_u64(node.closed ? 1U : 0U);
        } else if constexpr (std::is_same_v<T, Blockquote>) {
          acc.mix_u64(node.alert.has_value() ? (static_cast<std::uint64_t>(*node.alert) + 1U) : 0U);
          acc.mix_u64(node.blocks.size());
          for (const auto& child : node.blocks) {
            hash_block_fallback(acc, child);
          }
        } else if constexpr (std::is_same_v<T, List>) {
          acc.mix_u64(node.ordered ? 1U : 0U);
          acc.mix_u64(static_cast<std::uint64_t>(node.start_index));
          acc.mix_u64(node.items.size());
          for (const auto& item : node.items) {
            acc.mix_u64(item.checked.has_value() ? (*item.checked ? 2U : 1U) : 0U);
            hash_inlines_fallback(acc, item.spans);
            acc.mix_u64(item.children.size());
            for (const auto& child : item.children) {
              hash_block_fallback(acc, child);
            }
          }
        } else if constexpr (std::is_same_v<T, Table>) {
          acc.mix_u64(node.headers.size());
          for (const auto& cell : node.headers) {
            hash_inlines_fallback(acc, cell);
          }
          for (const auto al : node.alignments) {
            acc.mix_u64(static_cast<std::uint64_t>(al));
          }
          acc.mix_u64(node.rows.size());
          for (const auto& row : node.rows) {
            acc.mix_u64(row.size());
            for (const auto& cell : row) {
              hash_inlines_fallback(acc, cell);
            }
          }
        } else if constexpr (std::is_same_v<T, ThematicBreak>) {
          acc.mix_u64(0x7468656D61746963ULL);
        } else if constexpr (std::is_same_v<T, FootnoteDef>) {
          acc.mix_bytes(node.label);
          acc.mix_u64(node.blocks.size());
          for (const auto& child : node.blocks) {
            hash_block_fallback(acc, child);
          }
        } else if constexpr (std::is_same_v<T, MathBlock>) {
          acc.mix_bytes(node.tex);
          acc.mix_u64(node.closed ? 1U : 0U);
        } else if constexpr (std::is_same_v<T, DetailsBlock>) {
          hash_inlines_fallback(acc, node.summary);
          acc.mix_u64(node.default_open ? 2U : 0U);
          acc.mix_u64(node.closed ? 1U : 0U);
          acc.mix_u64(node.blocks.size());
          for (const auto& child : node.blocks) {
            hash_block_fallback(acc, child);
          }
        }
      },
      block.value);
}

[[nodiscard]] std::uint64_t hash_block_ui_state(const BlockUiState& ui, std::uint64_t footnote_hash) noexcept {
  HashAcc acc{};
  acc.mix_u64(ui.expanded ? 1U : 0U);
  acc.mix_u64(static_cast<std::uint64_t>(static_cast<std::int64_t>(ui.sort_col)));
  acc.mix_u64(static_cast<std::uint64_t>(static_cast<std::int64_t>(ui.sort_dir)));
  acc.mix_u64(ui.filter_open ? 1U : 0U);
  acc.mix_bytes(ui.filter_query);
  acc.mix_u64(ui.active_tab);
  acc.mix_u64(ui.task_toggle_mask);
  acc.mix_u64(footnote_hash);
  return acc.fold64();
}

void append_blocks_plain_text(std::string& out, std::span<const BlockNode> blocks) {
  auto append_sep = [&out]() {
    if (!out.empty() && out.back() != ' ') {
      out.push_back(' ');
    }
  };
  for (const BlockNode& bn : blocks) {
    std::visit(
        [&out, &append_sep](const auto& node) {
          using T = std::decay_t<decltype(node)>;
          if constexpr (std::is_same_v<T, Heading> || std::is_same_v<T, Paragraph>) {
            append_sep();
            out.append(plain_text(node.spans));
          } else if constexpr (std::is_same_v<T, CodeBlock>) {
            append_sep();
            out.append(node.code);
          } else if constexpr (std::is_same_v<T, Blockquote> || std::is_same_v<T, FootnoteDef>) {
            append_blocks_plain_text(out, node.blocks);
          } else if constexpr (std::is_same_v<T, List>) {
            for (const auto& item : node.items) {
              append_sep();
              out.append(plain_text(item.spans));
              append_blocks_plain_text(out, item.children);
            }
          } else if constexpr (std::is_same_v<T, Table>) {
            for (const auto& cell : node.headers) {
              append_sep();
              out.append(plain_text(cell));
            }
            for (const auto& row : node.rows) {
              for (const auto& cell : row) {
                append_sep();
                out.append(plain_text(cell));
              }
            }
          } else if constexpr (std::is_same_v<T, MathBlock>) {
            append_sep();
            out.append(node.tex);
          } else if constexpr (std::is_same_v<T, DetailsBlock>) {
            append_sep();
            out.append(plain_text(node.summary));
            append_blocks_plain_text(out, node.blocks);
          }
        },
        bn.value);
  }
}

struct AlertVisual {
  std::string_view title;
  Color accent;
  IconKind icon;
};

[[nodiscard]] AlertVisual alert_visual_for(AlertKind kind, const MarkdownStyle& style) noexcept {
  const bool dark_surface = style.text.r > 0.5F && !style.on_accent;
  switch (kind) {
    case AlertKind::note: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0x60A5FA) : hex(0x2563EB));
      return {.title = "Note", .accent = c, .icon = IconKind::alert_circle};
    }
    case AlertKind::tip: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0x34D399) : hex(0x059669));
      return {.title = "Tip", .accent = c, .icon = IconKind::sparkles};
    }
    case AlertKind::important: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0xA78BFA) : hex(0x7C3AED));
      return {.title = "Important", .accent = c, .icon = IconKind::bell};
    }
    case AlertKind::warning: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0xFBBF24) : hex(0xD97706));
      return {.title = "Warning", .accent = c, .icon = IconKind::shield};
    }
    case AlertKind::caution: {
      const Color c = style.on_accent ? hex(0xFFFFFF, 0.92F) : (dark_surface ? hex(0xF87171) : hex(0xDC2626));
      return {.title = "Caution", .accent = c, .icon = IconKind::alert_circle};
    }
  }
  return {.title = "Note", .accent = style.accent, .icon = IconKind::alert_circle};
}

}  // namespace

iui::IuiPalette iui_palette_from_style(const MarkdownStyle& style) noexcept {
  const bool dark = style.canvas_bg.r < 0.5F;
  const Color sub = lerp_color(style.text, style.muted, 0.35F);
  const Color on_acc = dark ? hex(0x111113) : hex(0xFFFFFF);
  const Color panel = style.panel_bg.a > 0.01F ? style.panel_bg : style.code_bg;
  const Color hover = style.hover_bg.a > 0.01F ? style.hover_bg : lerp_color(panel, style.text, dark ? 0.08F : 0.05F);
  const Color green = style.green.a > 0.01F ? style.green : (dark ? hex(0x34D399) : hex(0x0D9468));
  const Color green_soft = style.green_soft.a > 0.01F ? style.green_soft : (dark ? hex(0x152A23) : hex(0xE8F6F0));
  const Color blue = style.blue.a > 0.01F ? style.blue : (dark ? hex(0x60A5FA) : hex(0x2563EB));
  const Color blue_soft = style.blue_soft.a > 0.01F ? style.blue_soft : (dark ? hex(0x17253B) : hex(0xEBF3FF));
  const Color amber = style.amber.a > 0.01F ? style.amber : (dark ? hex(0xFBBF24) : hex(0xD97706));
  const Color amber_soft = style.amber_soft.a > 0.01F ? style.amber_soft : (dark ? hex(0x2E2414) : hex(0xFEF4E2));
  const Color red = style.red.a > 0.01F ? style.red : (dark ? hex(0xF87171) : hex(0xDC2626));
  const Color red_soft = style.red_soft.a > 0.01F ? style.red_soft : (dark ? hex(0x33191D) : hex(0xFDEEEE));
  const Color hatch =
      style.chart_hatch.a > 0.01F ? style.chart_hatch : (dark ? hex(0x0B0B0D, 0.48F) : hex(0xFFFFFF, 0.56F));
  std::array<Color, 8> charts = style.chart_colors;
  if (charts[0].a <= 0.01F) {
    charts = (dark ? dark_theme() : light_theme()).chart_colors;
  }
  return iui::IuiPalette{
      .dark = dark,
      .on_accent = style.on_accent,
      .canvas_bg = style.canvas_bg,
      .panel_bg = panel,
      .hover_bg = hover,
      .text = style.text,
      .subtext = sub,
      .muted = style.muted,
      .accent = style.accent,
      .on_accent_fg = on_acc,
      .line = style.rule_color,
      .line_soft = style.rule_color.with_alpha(0.60F),
      .green = green,
      .green_soft = green_soft,
      .blue = blue,
      .blue_soft = blue_soft,
      .amber = amber,
      .amber_soft = amber_soft,
      .red = red,
      .red_soft = red_soft,
      .chart_hatch = hatch,
      .chart_colors = charts,
  };
}

float inter_block_gap(const BlockNode& prev, const BlockNode& next, const MarkdownStyle& style) noexcept {
  if (prev.is<Heading>()) {
    return style.paragraph_spacing * 0.75F;
  }
  if (prev.is<Paragraph>() && next.is<Paragraph>()) {
    return style.paragraph_spacing;
  }
  if (next.is<Table>() && style.upgraded_tables) {
    return std::max(4.0F, style.block_spacing - 10.0F);
  }
  return style.block_spacing;
}

void merge_child_block(LaidBlock& dst, const LaidBlock& child, float dx, float dy) {
  if (!child.plain.empty()) {
    if (!dst.plain.empty() && dst.plain.back() != '\n') {
      dst.plain.push_back('\n');
    }
  }
  const auto actual_base = static_cast<std::uint32_t>(dst.plain.size());
  dst.plain.append(child.plain);

  // Nested blocks share the parent block viewport; clear scroll_group so nested content never clips out.
  for (LaidDecor d : child.decor) {
    d.rect = d.rect.translated(dx, dy);
    d.scroll_group = 0U;
    if (d.plain_end > d.plain_begin) {
      d.plain_begin += actual_base;
      d.plain_end += actual_base;
    }
    dst.decor.push_back(d);
  }
  for (LaidRun r : child.runs) {
    r.box = r.box.translated(dx, dy);
    r.baseline += dy;
    r.scroll_group = 0U;
    if (r.plain_end > r.plain_begin) {
      r.plain_begin += actual_base;
      r.plain_end += actual_base;
    }
    dst.runs.push_back(std::move(r));
  }
  for (LaidMathGlyph mg : child.math_glyphs) {
    mg.x += dx;
    mg.baseline_y += dy;
    mg.scroll_group = 0U;
    mg.plain_begin += actual_base;
    mg.plain_end += actual_base;
    dst.math_glyphs.push_back(mg);
  }
  for (LaidAction a : child.actions) {
    a.rect = a.rect.translated(dx, dy);
    a.scroll_group = 0U;
    dst.actions.push_back(std::move(a));
  }
}

LaidBlock layout_block_sequence(std::span<const BlockNode> blocks,
                                const MarkdownStyle& style,
                                float max_width,
                                TextMeasurer& measurer,
                                int list_depth,
                                int tab_depth,
                                const std::unordered_map<std::string, std::string>* footnote_previews) {
  LaidBlock combined{};
  float cur_y = 0.0F;
  float max_w = 0.0F;
  for (std::size_t i = 0U; i < blocks.size(); ++i) {
    if (i > 0U) {
      cur_y += inter_block_gap(blocks[i - 1U], blocks[i], style);
    }
    const BlockLayoutCtx child_ctx{
        .is_first_block = (i == 0U),
        .list_depth = list_depth,
        .tab_depth = tab_depth,
        .code_expanded = true,
        .mermaid_show_source = false,
        .allow_hscroll = false,
        .allow_toggles = false,
        .footnote_previews = footnote_previews,
    };
    const LaidBlock child = layout_single_block(blocks[i], style, max_width, measurer, child_ctx);
    merge_child_block(combined, child, 0.0F, cur_y);
    max_w = std::max(max_w, child.width);
    cur_y += child.height;
  }
  combined.width = max_w;
  combined.height = cur_y;
  return combined;
}

LaidBlock layout_single_block(const BlockNode& block,
                              const MarkdownStyle& style,
                              float max_width,
                              TextMeasurer& measurer,
                              const BlockLayoutCtx& bctx) {
  const float eff_w = std::max(kMinLayoutWidth, max_width);
  const bool is_first_block = bctx.is_first_block;
  const int list_depth = bctx.list_depth;
  const int tab_depth = bctx.tab_depth;

  return std::visit(
      [&style, &measurer, &bctx, eff_w, is_first_block, list_depth, tab_depth](const auto& node) -> LaidBlock {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, Heading>) {
          float scale = 1.0F;
          float top_pad = 0.0F;
          FontStyle hstyle = FontStyle::bold;
          MarkdownStyle h_md = style;
          switch (node.level) {
            case 1:
              scale = 1.58F;
              top_pad = is_first_block ? 0.0F : 18.0F;
              break;
            case 2:
              scale = 1.32F;
              top_pad = is_first_block ? 0.0F : 14.0F;
              break;
            case 3:
              scale = 1.16F;
              top_pad = is_first_block ? 0.0F : 10.0F;
              hstyle = FontStyle::semibold;
              break;
            case 4:
              scale = 1.05F;
              top_pad = is_first_block ? 0.0F : 6.0F;
              hstyle = FontStyle::semibold;
              break;
            default:
              scale = 0.96F;
              top_pad = is_first_block ? 0.0F : 4.0F;
              hstyle = FontStyle::semibold;
              if (!style.on_accent) {
                h_md.text = lerp_color(style.text, style.muted, 0.35F);
              }
              break;
          }
          LaidBlock out{};
          const float pt = style.base_font_size * scale;
          const auto m = emit_inlines(out,
                                      measurer,
                                      node.spans,
                                      h_md,
                                      0.0F,
                                      top_pad,
                                      eff_w,
                                      pt,
                                      hstyle,
                                      ColumnAlign::left,
                                      0U,
                                      bctx.footnote_previews);
          out.width = m.width;
          out.height = top_pad + m.height;
          return out;
        } else if constexpr (std::is_same_v<T, Paragraph>) {
          LaidBlock out{};
          out.is_paragraph = true;
          const auto m = emit_inlines(out,
                                      measurer,
                                      node.spans,
                                      style,
                                      0.0F,
                                      0.0F,
                                      eff_w,
                                      style.base_font_size,
                                      FontStyle::regular,
                                      ColumnAlign::left,
                                      0U,
                                      bctx.footnote_previews);
          out.width = m.width;
          out.height = m.height;
          return out;
        } else if constexpr (std::is_same_v<T, CodeBlock>) {
          return layout_code_block(node, style, eff_w, measurer, bctx);
        } else if constexpr (std::is_same_v<T, Blockquote>) {
          LaidBlock out{};
          const float min_h = measurer.metrics(style.base_font_size, FontStyle::regular).line_height;

          if (node.alert.has_value()) {
            // Hanging-icon callout layout.
            constexpr float kAlertBodyX = 20.0F;
            const float inner_w = std::max(kMinLayoutWidth, eff_w - kAlertBodyX);
            const AlertVisual av = alert_visual_for(*node.alert, style);
            const float title_h = 20.0F;
            const LaidBlock children = layout_block_sequence(node.blocks,
                                                             style,
                                                             inner_w,
                                                             measurer,
                                                             list_depth,
                                                             tab_depth,
                                                             bctx.footnote_previews);
            const float total_h =
                kQuotePadY * 2.0F + title_h + (children.height > 0.0F ? (4.0F + children.height) : 0.0F);
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::icon,
                .rect = Rect{0.0F, kQuotePadY + 3.0F, 14.0F, 14.0F},
                .fill = av.accent,
                .icon = av.icon,
            });
            const FontMetrics tm = measurer.metrics(type::label, FontStyle::semibold);
            const float tw = measurer.advance(av.title, type::label, FontStyle::semibold);
            out.runs.push_back(LaidRun{
                .box = Rect{kAlertBodyX, kQuotePadY, tw, title_h},
                .baseline = kQuotePadY + tm.baseline_offset_for_center(title_h),
                .pt = type::label,
                .font = FontStyle::semibold,
                .role = RunRole::alert_title,
                .color = av.accent,
                .text = std::string{av.title},
                .selectable = false,
            });
            merge_child_block(out, children, kAlertBodyX, kQuotePadY + title_h + 4.0F);
            out.width = std::max(kAlertBodyX + tw, kAlertBodyX + children.width);
            out.height = total_h;
            return out;
          }

          // Indented blockquote with softened ink.
          const float inner_w = std::max(kMinLayoutWidth, eff_w - kQuoteIndent);
          MarkdownStyle qstyle = style;
          qstyle.text = style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.86F} : lerp_color(style.text, style.muted, 0.34F);
          const LaidBlock children = layout_block_sequence(node.blocks,
                                                           qstyle,
                                                           inner_w,
                                                           measurer,
                                                           list_depth,
                                                           tab_depth,
                                                           bctx.footnote_previews);
          const float total_h = std::max(children.height, min_h) + kQuotePadY * 2.0F;
          merge_child_block(out, children, kQuoteIndent, kQuotePadY);
          out.width = kQuoteIndent + children.width;
          out.height = total_h;
          return out;
        } else if constexpr (std::is_same_v<T, List>) {
          LaidBlock out{};
          const FontMetrics fm = measurer.metrics(style.base_font_size, FontStyle::regular);
          const float first_line_lh = std::max(fm.line_height, style.base_font_size * 1.56F);
          const Color marker_col = style.bullet_accent.a > 0.01F ? style.bullet_accent : style.muted;

          const std::uint64_t task_mask = bctx.ui.task_toggle_mask;
          auto effective_task_checked = [list_depth, task_mask](std::size_t idx, bool base) noexcept -> bool {
            if (list_depth == 0 && idx < 64U) {
              return base ^ (((task_mask >> idx) & 1ULL) != 0ULL);
            }
            return base;
          };

          std::size_t task_total = 0U;
          std::size_t task_done = 0U;
          for (std::size_t idx = 0U; idx < node.items.size(); ++idx) {
            if (node.items[idx].checked.has_value()) {
              ++task_total;
              if (effective_task_checked(idx, *node.items[idx].checked)) {
                ++task_done;
              }
            }
          }

          float indent = style.list_indent;
          if (node.ordered) {
            const int max_num = node.start_index + std::max(0, static_cast<int>(node.items.size()) - 1);
            const std::string widest_num = std::format("{}.", max_num);
            const float num_w = measurer.advance(widest_num, style.base_font_size, FontStyle::semibold);
            indent = std::max(indent, num_w + 10.0F);
          } else if (task_total > 0U) {
            indent = std::max(indent, 24.0F);
          }

          const float content_w = std::max(kMinLayoutWidth, eff_w - indent);
          float cur_y = 0.0F;
          float max_w = 0.0F;

          // Inline completion strip above top-level task lists with at least 2 task items.
          if (list_depth == 0 && task_total >= 2U && !style.on_accent) {
            const float bar_w = std::min(180.0F, eff_w * 0.42F);
            const float frac = static_cast<float>(task_done) / static_cast<float>(task_total);
            const int pct = static_cast<int>(std::lround(frac * 100.0F));
            const Color done_col = style.green.a > 0.01F ? style.green : style.accent;
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::rect,
                .rect = Rect{0.0F, 8.0F, bar_w, 3.5F},
                .radius = 2.0F,
                .fill = style.rule_color.with_alpha(0.65F),
            });
            if (frac > 0.005F) {
              out.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{0.0F, 8.0F, std::max(4.0F, bar_w * frac), 3.5F},
                  .radius = 2.0F,
                  .fill = (task_done == task_total) ? done_col : style.accent,
              });
            }
            const std::string summary = std::format("{} / {} · {}%", task_done, task_total, pct);
            const FontMetrics sm = measurer.metrics(type::meta, FontStyle::medium);
            const float sw = measurer.advance(summary, type::meta, FontStyle::medium);
            out.runs.push_back(LaidRun{
                .box = Rect{bar_w + 10.0F, 0.0F, sw, 19.0F},
                .baseline = sm.baseline_offset_for_center(19.0F),
                .pt = type::meta,
                .font = FontStyle::medium,
                .role = RunRole::marker,
                .color = (task_done == task_total) ? done_col : style.muted,
                .text = summary,
                .selectable = false,
            });
            max_w = std::max(max_w, bar_w + 10.0F + sw);
            cur_y = 24.0F;
          }

          for (std::size_t idx = 0U; idx < node.items.size(); ++idx) {
            if (idx > 0U) {
              cur_y += kListItemGap;
              if (!out.plain.empty() && out.plain.back() != '\n') {
                out.plain.push_back('\n');
              }
            }
            const ListItem& item = node.items[idx];
            bool item_checked = false;
            if (item.checked.has_value()) {
              item_checked = effective_task_checked(idx, *item.checked);
              constexpr float kBox = 14.5F;
              const Rect box_r{1.0F, cur_y + (first_line_lh - kBox) * 0.5F, kBox, kBox};
              out.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::checkbox,
                  .rect = box_r,
                  .radius = 4.5F,
                  .fill = item_checked ? style.checkbox_checked_bg
                                       : (style.on_accent ? Color{1.0F, 1.0F, 1.0F, 0.08F} : style.code_bg),
                  .border = item_checked ? style.checkbox_checked_fg : style.checkbox_border,
                  .border_w = 1.4F,
                  .checked = item_checked,
              });
              if (bctx.allow_toggles && list_depth == 0 && idx < 64U) {
                out.actions.push_back(LaidAction{
                    .kind = LaidAction::Kind::toggle_task_item,
                    .rect = Rect{box_r.x - 3.0F, box_r.y - 3.0F, kBox + 6.0F, kBox + 6.0F},
                    .aux_index = static_cast<std::uint32_t>(idx),
                    .is_button = true,
                });
              }
            } else if (node.ordered) {
              const std::string marker = std::format("{}.", node.start_index + static_cast<int>(idx));
              const float mw = measurer.advance(marker, style.base_font_size, FontStyle::semibold);
              out.runs.push_back(LaidRun{
                  .box = Rect{std::max(0.0F, indent - mw - 7.0F), cur_y, mw, first_line_lh},
                  .baseline = cur_y + fm.baseline_offset_for_center(first_line_lh),
                  .pt = style.base_font_size,
                  .font = FontStyle::semibold,
                  .role = RunRole::marker,
                  .color = marker_col,
                  .text = marker,
                  .selectable = false,
              });
            } else {
              const float cx = 8.0F;
              const float cy = cur_y + first_line_lh * 0.52F;
              if (list_depth == 0) {
                out.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::circle,
                    .rect = Rect{cx - 2.4F, cy - 2.4F, 4.8F, 4.8F},
                    .fill = marker_col,
                });
              } else if (list_depth == 1) {
                out.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::circle,
                    .rect = Rect{cx - 2.5F, cy - 2.5F, 5.0F, 5.0F},
                    .border = marker_col,
                    .border_w = 1.25F,
                });
              } else {
                out.decor.push_back(LaidDecor{
                    .kind = LaidDecor::Kind::rect,
                    .rect = Rect{cx - 2.2F, cy - 2.2F, 4.4F, 4.4F},
                    .radius = 1.2F,
                    .fill = style.muted,
                });
              }
            }

            MarkdownStyle item_style = style;
            if (item_checked && !style.on_accent) {
              item_style.text = lerp_color(style.text, style.muted, 0.36F);
            }

            float item_h = 0.0F;
            if (!item.spans.empty()) {
              const auto lead_m = emit_inlines(out,
                                               measurer,
                                               item.spans,
                                               item_style,
                                               indent,
                                               cur_y,
                                               content_w,
                                               style.base_font_size,
                                               FontStyle::regular,
                                               ColumnAlign::left,
                                               0U,
                                               bctx.footnote_previews);
              item_h += lead_m.height;
              max_w = std::max(max_w, indent + lead_m.width);
            }
            if (!item.children.empty()) {
              if (item_h > 0.0F) {
                item_h += kListItemGap;
              }
              const LaidBlock child_blk = layout_block_sequence(item.children,
                                                                style,
                                                                content_w,
                                                                measurer,
                                                                list_depth + 1,
                                                                tab_depth,
                                                                bctx.footnote_previews);
              merge_child_block(out, child_blk, indent, cur_y + item_h);
              item_h += child_blk.height;
              max_w = std::max(max_w, indent + child_blk.width);
            }
            if (item_h <= 0.0F) {
              item_h = first_line_lh;
            }
            cur_y += item_h;
          }
          out.width = max_w;
          out.height = cur_y;
          return out;
        } else if constexpr (std::is_same_v<T, Table>) {
          return layout_table(node, style, eff_w, measurer, bctx);
        } else if constexpr (std::is_same_v<T, ThematicBreak>) {
          LaidBlock out{};
          out.decor.push_back(LaidDecor{
              .kind = LaidDecor::Kind::divider,
              .rect = Rect{0.0F, 9.5F, eff_w, 1.0F},
              .fill = style.rule_color.with_alpha(0.55F),
          });
          out.plain = "---";
          out.width = eff_w;
          out.height = 20.0F;
          return out;
        } else if constexpr (std::is_same_v<T, FootnoteDef>) {
          LaidBlock out{};
          out.footnote_label = node.label;
          MarkdownStyle fstyle = style;
          fstyle.base_font_size = std::max(type::meta, style.base_font_size - 2.0F);
          fstyle.text = style.muted;
          const std::string prefix = "[" + node.label + "]";
          const FontMetrics fm = measurer.metrics(fstyle.base_font_size, FontStyle::semibold);
          const float lh = std::max(fm.line_height, fstyle.base_font_size * 1.48F);
          const float pw = measurer.advance(prefix, fstyle.base_font_size, FontStyle::semibold) + 8.0F;
          out.runs.push_back(LaidRun{
              .box = Rect{0.0F, 0.0F, pw - 4.0F, lh},
              .baseline = fm.baseline_offset_for_center(lh),
              .pt = fstyle.base_font_size,
              .font = FontStyle::semibold,
              .role = RunRole::footnote_label,
              .color = style.link,
              .text = prefix,
              .selectable = false,
          });
          const LaidBlock body = layout_block_sequence(node.blocks,
                                                       fstyle,
                                                       std::max(kMinLayoutWidth, eff_w - pw),
                                                       measurer,
                                                       list_depth,
                                                       tab_depth,
                                                       bctx.footnote_previews);
          merge_child_block(out, body, pw, 0.0F);
          out.width = pw + body.width;
          out.height = std::max(lh, body.height);
          return out;
        } else if constexpr (std::is_same_v<T, MathBlock>) {
          LaidBlock out{};
          out.plain = node.tex;
          const auto plain_len = static_cast<std::uint32_t>(out.plain.size());

          if (!node.closed) {
            constexpr float kPadY = 6.0F;
            const float pt = style.code_font_size;
            const FontMetrics fm = measurer.metrics(pt, FontStyle::mono);
            const float lh = std::max(fm.line_height, pt * 1.48F);
            const std::string_view label = "Math · streaming…";
            const FontMetrics lm = measurer.metrics(type::meta, FontStyle::medium);
            const float header_h = 20.0F;
            const float shimmer_y = kPadY + header_h + 2.0F;
            const float body_y = shimmer_y + 8.0F;
            const float body_h = node.tex.empty() ? 14.0F : (lh + 4.0F);
            const float total_h = body_y + body_h + kPadY;
            const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;

            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::math_shimmer,
                .rect = Rect{0.0F, shimmer_y, eff_w, 2.0F},
                .radius = 1.0F,
                .fill = shimmer_col,
            });
            out.runs.push_back(LaidRun{
                .box = Rect{0.0F, kPadY, measurer.advance(label, type::meta, FontStyle::medium), header_h},
                .baseline = kPadY + lm.baseline_offset_for_center(header_h),
                .pt = type::meta,
                .font = FontStyle::medium,
                .role = RunRole::marker,
                .color = style.muted,
                .text = std::string{label},
                .selectable = false,
            });
            if (!node.tex.empty()) {
              const std::string_view preview = truncate_utf8_prefix(node.tex, 120U);
              const float pw = std::min(eff_w, measurer.advance(preview, pt, FontStyle::mono));
              out.runs.push_back(LaidRun{
                  .box = Rect{0.0F, body_y, pw, lh},
                  .baseline = body_y + fm.baseline_offset_for_center(lh),
                  .pt = pt,
                  .font = FontStyle::mono,
                  .role = RunRole::text,
                  .color = style.muted,
                  .text = std::string{preview},
                  .selectable = false,
              });
              out.runs.push_back(LaidRun{
                  .box = Rect{0.0F, body_y, std::max(16.0F, pw), lh},
                  .baseline = body_y + fm.baseline_offset_for_center(lh),
                  .pt = pt,
                  .font = FontStyle::mono,
                  .role = RunRole::math_anchor,
                  .color = style.muted,
                  .text = node.tex,
                  .plain_begin = 0U,
                  .plain_end = plain_len,
                  .selectable = true,
              });
            }
            out.width = eff_w;
            out.height = total_h;
            return out;
          }

          const float display_pt = style.base_font_size * 1.20F;
          const math::MathLayoutResult res = math::layout_math(node.tex, display_pt, /*display_mode=*/true, measurer);

          constexpr float kPadX = 12.0F;
          constexpr float kPadY = 12.0F;
          const float inner_w = std::max(kMinLayoutWidth, eff_w - kPadX * 2.0F);
          const float body_asc = std::max(res.body.ascent, display_pt * 0.72F);
          const float body_desc = std::max(res.body.descent, display_pt * 0.24F);
          const float eq_asc = res.has_tag ? std::max(body_asc, res.tag.ascent) : body_asc;
          const float eq_desc = res.has_tag ? std::max(body_desc, res.tag.descent) : body_desc;
          const float top_pad = res.has_tag ? std::max(kPadY, 26.0F - std::max(0.0F, eq_asc - res.tag.ascent)) : kPadY;
          const float total_h = std::max(40.0F, top_pad + kPadY + eq_asc + eq_desc);
          const float baseline_y = top_pad + eq_asc;

          const float tag_gap = 18.0F;
          const float tag_reserve = res.has_tag ? (res.tag.width + tag_gap) : 0.0F;
          const float needed_w = res.body.width + tag_reserve;
          const bool eq_wider = needed_w > inner_w + 0.5F;
          const bool overflows = bctx.allow_hscroll && eq_wider;
          const std::uint8_t sg = overflows ? 1U : 0U;

          float eq_x = kPadX;
          float tag_x = eff_w - kPadX - res.tag.width;
          if (!eq_wider) {
            if (res.has_tag) {
              if (res.body.width + tag_reserve * 2.0F <= inner_w) {
                eq_x = (eff_w - res.body.width) * 0.5F;
              } else {
                eq_x = kPadX + std::max(0.0F, (inner_w - tag_reserve - res.body.width) * 0.5F);
              }
            } else {
              eq_x = (eff_w - res.body.width) * 0.5F;
            }
          } else {
            tag_x = kPadX + res.body.width + tag_gap;
          }

          const Color err_col = math_error_color(style);
          emit_math_box(out, res.body, eq_x, baseline_y, style.text, err_col, 0U, plain_len, sg);
          if (res.has_tag) {
            emit_math_box(out, res.tag, tag_x, baseline_y, style.muted, err_col, 0U, 0U, sg);
          }

          if (plain_len > 0U) {
            out.runs.push_back(LaidRun{
                .box = Rect{eq_x, top_pad, std::max(16.0F, res.body.width), std::max(16.0F, eq_asc + eq_desc)},
                .baseline = baseline_y,
                .pt = display_pt,
                .font = FontStyle::regular,
                .role = RunRole::math_anchor,
                .color = style.text,
                .text = node.tex,
                .plain_begin = 0U,
                .plain_end = plain_len,
                .selectable = true,
                .scroll_group = sg,
            });
          }

          if (!node.tex.empty()) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::copy_math,
                .rect = Rect{std::max(0.0F, eff_w - 68.0F), 0.0F, 68.0F, 21.0F},
                .payload = node.tex,
                .label = "Copy TeX",
                .hover_only = true,
                .is_button = true,
            });
          }

          out.width = eff_w;
          out.height = total_h;
          out.scroll_viewport_w = eff_w;
          out.scroll_content_w = overflows ? (needed_w + kPadX * 2.0F) : eff_w;
          out.scroll_clip_top = 0.0F;
          return out;
        } else if constexpr (std::is_same_v<T, DetailsBlock>) {
          LaidBlock out{};
          const bool is_open = !node.closed || (node.default_open != bctx.ui.expanded);
          constexpr float kHeaderPadY = 4.0F;
          constexpr float kBodyX = 24.0F;
          const float summary_w = std::max(kMinLayoutWidth, eff_w - kBodyX);
          const auto sm = emit_inlines(out,
                                       measurer,
                                       node.summary,
                                       style,
                                       kBodyX,
                                       kHeaderPadY,
                                       summary_w,
                                       style.base_font_size,
                                       FontStyle::semibold,
                                       ColumnAlign::left,
                                       0U,
                                       bctx.footnote_previews);
          const float header_h = std::max(28.0F, sm.height + kHeaderPadY * 2.0F);
          out.decor.push_back(LaidDecor{
              .kind = LaidDecor::Kind::icon,
              .rect = Rect{5.0F, (header_h - 12.0F) * 0.5F, 12.0F, 12.0F},
              .fill = style.muted,
              .icon = is_open ? IconKind::chevron_down : IconKind::chevron_right,
          });
          if (bctx.allow_toggles && node.closed) {
            out.actions.push_back(LaidAction{
                .kind = LaidAction::Kind::toggle_details,
                .rect = Rect{0.0F, 0.0F, eff_w, header_h},
                .label = plain_text(node.summary),
                .hover_fill =
                    style.hover_bg.a > 0.01F ? style.hover_bg.with_alpha(0.60F) : style.rule_color.with_alpha(0.30F),
                .is_button = true,
            });
          }

          float total_h = header_h;
          if (!node.closed) {
            const Color shimmer_col = style.blue.a > 0.01F ? style.blue : style.accent;
            out.decor.push_back(LaidDecor{
                .kind = LaidDecor::Kind::math_shimmer,
                .rect = Rect{kBodyX, header_h + 1.0F, std::max(0.0F, eff_w - kBodyX), 2.0F},
                .radius = 1.0F,
                .fill = shimmer_col,
            });
            total_h += 6.0F;
          }

          if (is_open && !node.blocks.empty()) {
            const float body_top = total_h + 4.0F;
            const LaidBlock body = layout_block_sequence(node.blocks,
                                                         style,
                                                         std::max(kMinLayoutWidth, eff_w - kBodyX),
                                                         measurer,
                                                         list_depth,
                                                         tab_depth,
                                                         bctx.footnote_previews);
            if (body.height > 0.0F) {
              out.decor.push_back(LaidDecor{
                  .kind = LaidDecor::Kind::rect,
                  .rect = Rect{10.25F, body_top, 1.5F, body.height},
                  .radius = 0.75F,
                  .fill = style.rule_color.with_alpha(0.65F),
              });
              merge_child_block(out, body, kBodyX, body_top);
              total_h = body_top + body.height + 2.0F;
            }
          }

          out.width = eff_w;
          out.height = total_h;
          return out;
        }
      },
      block.value);
}

std::uint64_t MarkdownStyle::style_hash() const noexcept {
  HashAcc acc{};
  acc.mix_float(base_font_size);
  acc.mix_float(code_font_size);
  acc.mix_float(paragraph_spacing);
  acc.mix_float(block_spacing);
  acc.mix_float(list_indent);
  acc.mix_u64((soft_break_as_newline ? 1U : 0U) | (on_accent ? 2U : 0U) | (code_line_numbers ? 4U : 0U) |
              (collapse_long_code ? 8U : 0U) | (upgraded_tables ? 16U : 0U) | (intelligent_ui ? 32U : 0U) |
              (smart_table_cells ? 64U : 0U));
  acc.mix_color(canvas_bg);
  acc.mix_color(panel_bg);
  acc.mix_color(hover_bg);
  acc.mix_color(text);
  acc.mix_color(muted);
  acc.mix_color(link);
  acc.mix_color(accent);
  acc.mix_color(inline_code_fg);
  acc.mix_color(code_bg);
  acc.mix_color(rule_color);
  acc.mix_color(bullet_accent);
  acc.mix_color(checkbox_checked_bg);
  acc.mix_color(checkbox_checked_fg);
  acc.mix_color(checkbox_border);
  acc.mix_color(green);
  acc.mix_color(green_soft);
  acc.mix_color(blue);
  acc.mix_color(blue_soft);
  acc.mix_color(amber);
  acc.mix_color(amber_soft);
  acc.mix_color(red);
  acc.mix_color(red_soft);
  acc.mix_color(chart_hatch);
  for (const Color& c : chart_colors) {
    acc.mix_color(c);
  }
  acc.mix_color(syntax.plain);
  acc.mix_color(syntax.keyword);
  acc.mix_color(syntax.type);
  acc.mix_color(syntax.string);
  acc.mix_color(syntax.number);
  acc.mix_color(syntax.comment);
  acc.mix_color(syntax.function);
  acc.mix_color(syntax.operator_tok);
  acc.mix_color(syntax.preprocessor);
  return acc.fold64();
}

MarkdownStyle MarkdownStyle::for_agent(const Theme& theme) noexcept {
  return MarkdownStyle{
      .base_font_size = type::body,
      .code_font_size = type::code,
      .paragraph_spacing = 10.0F,
      .block_spacing = 14.0F,
      .list_indent = 22.0F,
      .max_width = 680.0F,
      .soft_break_as_newline = true,
      .on_accent = false,
      .code_line_numbers = true,
      .collapse_long_code = true,
      .upgraded_tables = true,
      .intelligent_ui = true,
      .smart_table_cells = true,
      .canvas_bg = theme.surface,
      .panel_bg = theme.panel,
      .hover_bg = theme.hover,
      .text = theme.text,
      .muted = theme.muted,
      .link = theme.link,
      .accent = theme.accent,
      .inline_code_fg = theme.dark ? hex(0xF08AA4) : hex(0xB83254),
      .code_bg = theme.code_bg,
      .rule_color = theme.line,
      .bullet_accent = lerp_color(theme.muted, theme.text, 0.15F),
      .checkbox_checked_bg = theme.accent,
      .checkbox_checked_fg = theme.on_accent,
      .checkbox_border = theme.line_strong,
      .green = theme.green,
      .green_soft = theme.green_soft,
      .blue = theme.blue,
      .blue_soft = theme.blue_soft,
      .amber = theme.amber,
      .amber_soft = theme.amber_soft,
      .red = theme.red,
      .red_soft = theme.red_soft,
      .chart_hatch = theme.chart_hatch_stripe,
      .chart_colors = theme.chart_colors,
      .syntax = theme.syntax,
  };
}

MarkdownStyle MarkdownStyle::for_user_bubble(const Theme& theme) noexcept {
  return MarkdownStyle{
      .base_font_size = type::body,
      .code_font_size = type::code,
      .paragraph_spacing = 8.0F,
      .block_spacing = 10.0F,
      .list_indent = 18.0F,
      .max_width = 520.0F,
      .soft_break_as_newline = true,
      .on_accent = false,
      .code_line_numbers = false,
      .collapse_long_code = false,
      .upgraded_tables = false,
      .intelligent_ui = false,
      .smart_table_cells = false,
      .canvas_bg = theme.bubble_user,
      .panel_bg = theme.panel,
      .hover_bg = theme.hover,
      .text = theme.bubble_user_text,
      .muted = theme.muted,
      .link = theme.link,
      .accent = theme.accent,
      .inline_code_fg = theme.dark ? hex(0xF08AA4) : hex(0xB83254),
      .code_bg = theme.dark ? hex(0x17171B) : hex(0xE8E8EC),
      .rule_color = theme.bubble_user_border,
      .bullet_accent = lerp_color(theme.muted, theme.text, 0.15F),
      .checkbox_checked_bg = theme.accent,
      .checkbox_checked_fg = theme.on_accent,
      .checkbox_border = theme.line_strong,
      .green = theme.green,
      .green_soft = theme.green_soft,
      .blue = theme.blue,
      .blue_soft = theme.blue_soft,
      .amber = theme.amber,
      .amber_soft = theme.amber_soft,
      .red = theme.red,
      .red_soft = theme.red_soft,
      .chart_hatch = theme.chart_hatch_stripe,
      .chart_colors = theme.chart_colors,
      .syntax = theme.syntax,
  };
}

BlockLayoutCache::BlockLayoutCache(std::size_t capacity) : capacity_{std::max<std::size_t>(16U, capacity)} {}

std::shared_ptr<const LaidBlock> BlockLayoutCache::find(const Key& key) {
  if (const auto it = index_.find(key); it != index_.end()) {
    lru_.splice(lru_.begin(), lru_, it->second);
    ++hits_;
    return it->second->block;
  }
  ++misses_;
  return nullptr;
}

void BlockLayoutCache::insert(const Key& key, std::shared_ptr<const LaidBlock> block) {
  if (const auto it = index_.find(key); it != index_.end()) {
    it->second->block = std::move(block);
    lru_.splice(lru_.begin(), lru_, it->second);
    return;
  }
  if (lru_.size() >= capacity_) {
    index_.erase(lru_.back().key);
    lru_.pop_back();
  }
  lru_.push_front(Entry{.key = key, .block = std::move(block)});
  index_.emplace(key, lru_.begin());
}

void BlockLayoutCache::clear() noexcept {
  index_.clear();
  lru_.clear();
}

DocLayout layout_markdown(const Document& doc,
                          const MarkdownStyle& style,
                          float max_width,
                          TextMeasurer& measurer,
                          BlockLayoutCache& cache,
                          const LayoutOptions& options) {
  DocLayout out{};
  if (doc.blocks.empty()) {
    return out;
  }

  const float eff_w = std::max(kMinLayoutWidth, max_width > 0.0F ? max_width : style.max_width);
  const auto width_half_px = static_cast<std::uint32_t>(std::lround(eff_w * 2.0F));
  const std::uint64_t sh = style.style_hash();

  // Pre-collect truncated footnote previews for hover tooltips on `[^n]` references.
  std::unordered_map<std::string, std::string> footnote_previews;
  HashAcc fn_acc{};
  for (const BlockNode& bn : doc.blocks) {
    if (const auto* fn = bn.as<FootnoteDef>()) {
      std::string txt;
      append_blocks_plain_text(txt, fn->blocks);
      for (char& ch : txt) {
        if (ch == '\n' || ch == '\r' || ch == '\t') {
          ch = ' ';
        }
      }
      const std::string_view trimmed = trim_sv(txt);
      const std::string_view clipped = truncate_utf8_prefix(trimmed, 180U);
      std::string preview{clipped};
      if (clipped.size() < trimmed.size()) {
        preview.append("…");
      }
      fn_acc.mix_bytes(fn->label);
      fn_acc.mix_bytes(preview);
      footnote_previews.emplace(fn->label, std::move(preview));
    }
  }
  const std::uint64_t fn_hash = footnote_previews.empty() ? 0ULL : fn_acc.fold64();

  out.blocks.reserve(doc.blocks.size());
  out.block_y.reserve(doc.blocks.size());
  out.block_plain_offset.reserve(doc.blocks.size());

  float cur_y = 0.0F;
  float max_w = 0.0F;
  std::uint32_t plain_cursor = 0U;

  for (std::size_t i = 0U; i < doc.blocks.size(); ++i) {
    if (i > 0U) {
      cur_y += inter_block_gap(doc.blocks[i - 1U], doc.blocks[i], style);
    }

    const BlockNode& bn = doc.blocks[i];
    const bool is_first = (i == 0U);
    BlockUiState ui{};
    if (options.block_ui_state) {
      if (const BlockUiState* ptr = options.block_ui_state(i); ptr != nullptr) {
        ui = *ptr;
      }
    }
    if (!ui.expanded && options.is_code_expanded) {
      ui.expanded = options.is_code_expanded(i);
    }
    const bool code_expanded = ui.expanded;
    const std::uint32_t ctx_bits = (is_first ? 1U : 0U) | (code_expanded ? 2U : 0U);

    // Scope footnote preview hash to blocks that actually reference footnotes so streaming inside a FootnoteDef
    // preserves cache hits for unrelated blocks.
    const bool uses_footnotes = bn.has_footnote_ref || (style.intelligent_ui && bn.is<CodeBlock>() &&
                                                        iui::is_iui_fence_language(bn.as<CodeBlock>()->language) &&
                                                        bn.as<CodeBlock>()->code.contains("[^"));
    const std::uint64_t st_hash = hash_block_ui_state(ui, uses_footnotes ? fn_hash : 0ULL);

    std::uint64_t h1 = bn.content_hash;
    std::uint64_t h2 = bn.content_hash_hi;
    if (h1 == 0ULL && h2 == 0ULL) {
      HashAcc fallback{};
      hash_block_fallback(fallback, bn);
      h1 = fallback.h.lo;
      h2 = fallback.h.hi;
    }

    const BlockLayoutCache::Key key{
        .block_h1 = h1,
        .block_h2 = h2,
        .style_hash = sh,
        .state_hash = st_hash,
        .width_half_px = width_half_px,
        .context_bits = ctx_bits,
    };

    std::shared_ptr<const LaidBlock> laid = cache.find(key);
    if (!laid) {
      const BlockLayoutCtx bctx{
          .is_first_block = is_first,
          .list_depth = 0,
          .tab_depth = 0,
          .code_expanded = code_expanded,
          .mermaid_show_source = code_expanded,
          .allow_hscroll = true,
          .allow_toggles = true,
          .ui = ui,
          .footnote_previews = (uses_footnotes && !footnote_previews.empty()) ? &footnote_previews : nullptr,
      };
      laid = std::make_shared<LaidBlock>(layout_single_block(bn, style, eff_w, measurer, bctx));
      cache.insert(key, laid);
    }

    if (i > 0U && plain_cursor > 0U && !laid->plain.empty()) {
      ++plain_cursor;  // '\n' between blocks in document plain-text coordinates
    }
    if (!laid->footnote_label.empty()) {
      out.footnote_targets.push_back(FootnoteTarget{.label = laid->footnote_label, .y = cur_y});
    }
    out.block_y.push_back(cur_y);
    out.block_plain_offset.push_back(plain_cursor);
    plain_cursor += static_cast<std::uint32_t>(laid->plain.size());

    max_w = std::max(max_w, laid->width);
    cur_y += laid->height;
    out.blocks.push_back(std::move(laid));
  }

  out.total_plain_bytes = plain_cursor;
  out.width = max_w;
  out.height = cur_y;
  return out;
}

}  // namespace orangutan::vkui::md
