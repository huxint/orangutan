#include "view/chat_invocations.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "view/chat_message.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kInvocationTriggerH = 28.0F;
constexpr float kInvocationLeadWidth = 32.0F;

[[nodiscard]] std::string format_invocation_telemetry(const ChatMessage& msg) {
  std::string out = format_telemetry(msg);
  if (msg.latency_ms > 0U) {
    const std::string lat = msg.latency_ms >= 1000U
                                ? std::format("{:.1f}s", static_cast<double>(msg.latency_ms) / 1000.0)
                                : std::format("{}ms", msg.latency_ms);
    if (!out.empty()) {
      out.append(" · ");
    }
    out.append(lat);
  }
  return out;
}

[[nodiscard]] std::string_view invocation_code_block_text(const ChatMessage& msg) noexcept {
  if (!msg.diff_excerpt.empty()) {
    return msg.diff_excerpt;
  }
  if (!msg.tool_output.empty()) {
    return msg.tool_output;
  }
  if (msg.kind != ChatItemKind::peer_message && !msg.tool_summary.empty()) {
    return msg.tool_summary;
  }
  return {};
}

[[nodiscard]] bool invocation_has_live_status(std::string_view status) noexcept {
  return status == "running" || status == "waiting" || status == "error" || status == "denied";
}

[[nodiscard]] float invocation_detail_width(float col_w) noexcept {
  return std::min(col_w, std::clamp(col_w - 48.0F, 220.0F, 580.0F));
}

[[nodiscard]] std::string_view terse_action_verb(std::string_view action_name) noexcept {
  if (action_name == "FileWrite") {
    return "Write";
  }
  if (action_name == "FileEdit") {
    return "Edit";
  }
  if (action_name == "FileDelete") {
    return "Delete";
  }
  if (action_name == "ShellExec") {
    return "Run";
  }
  return action_name.empty() ? std::string_view{"Action"} : action_name;
}

void draw_direction_arrow(DrawList& dl, float x0, float y, float len, Color col) {
  const float x1 = x0 + len;
  dl.line(x0, y, x1 - 1.4F, y, 1.25F, col);
  dl.line(x1 - 4.2F, y - 2.8F, x1 - 0.7F, y, 1.25F, col);
  dl.line(x1 - 4.2F, y + 2.8F, x1 - 0.7F, y, 1.25F, col);
}

void draw_invocation_status(UiCtx& ctx, float cx, float cy, std::string_view status, bool allow_ambient_anim) {
  const Theme& th = ctx.theme;
  if (status == "done") {
    ctx.dl.icon(IconKind::check, cx, cy, 11.5F, th.green);
  } else if (status == "running") {
    if (allow_ambient_anim) {
      ctx.request_frame(FrameDemand::ambient);
    }
    const float spin = allow_ambient_anim ? std::fmod(ctx.time_sec * 0.9F, 1.0F) : 0.35F;
    ctx.dl.progress_ring(cx,
                         cy,
                         4.8F,
                         0.25F + 0.55F * std::abs(std::sin(spin * 3.14159F)),
                         1.5F,
                         th.line_strong,
                         th.blue);
  } else if (status == "waiting") {
    ctx.dl.circle(cx, cy, 5.0F, th.amber_soft);
    ctx.dl.circle(cx, cy, 2.5F, th.amber);
  } else if (status == "error" || status == "denied") {
    ctx.dl.icon(IconKind::alert_circle, cx, cy, 12.0F, th.red);
  }
}

void draw_diff_preview_lines(UiCtx& ctx,
                             Rect box,
                             std::string_view text,
                             std::size_t max_lines,
                             float font_size,
                             float row_h) {
  const Theme& th = ctx.theme;
  const auto lines = view_util::split_preview_lines(text, max_lines);
  float ly = box.y + 4.0F;
  for (const std::string_view ln : lines) {
    if (ly + row_h > box.bottom() + 1.0F) {
      break;
    }
    Color lc = th.subtext;
    if (ln.starts_with("+ ")) {
      ctx.dl.rect(Rect{box.x + 2.0F, ly, std::max(0.0F, box.w - 4.0F), row_h}, 3.0F, th.green_soft.with_alpha(0.65F));
      lc = th.green;
    } else if (ln.starts_with("- ")) {
      ctx.dl.rect(Rect{box.x + 2.0F, ly, std::max(0.0F, box.w - 4.0F), row_h}, 3.0F, th.red_soft.with_alpha(0.65F));
      lc = th.red;
    }
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         box.x + 8.0F,
                         ly,
                         row_h,
                         ln,
                         font_size,
                         lc,
                         FontStyle::mono,
                         std::max(32.0F, box.w - 16.0F),
                         true);
    ly += row_h;
  }
}

}  // namespace

float measure_invocation_height(FontAtlas& atlas,
                                const ChatMessage& msg,
                                MessageRender& cache,
                                float card_w,
                                bool expanded,
                                std::uint64_t bridge_revision) {
  if (!expanded) {
    return kInvocationTriggerH;
  }
  const bool same_rev = (bridge_revision != 0ULL) && (cache.cached_card_revision == bridge_revision);
  if (cache.cached_card_valid && cache.cached_card_expanded && same_rev &&
      std::abs(cache.cached_card_w - card_w) <= 0.5F) {
    return cache.cached_card_h;
  }

  const float detail_w = invocation_detail_width(card_w);
  const float inner_w = std::max(80.0F, detail_w - 28.0F);
  float card_h = 12.0F + 24.0F;
  if (!msg.text.empty()) {
    card_h += atlas.measure_wrapped(msg.text, type::ui, inner_w, FontStyle::regular).height + 8.0F;
  }
  if (!msg.diff_excerpt.empty()) {
    const auto diff_lines = view_util::split_preview_lines(msg.diff_excerpt, 10U);
    card_h += std::min(static_cast<float>(diff_lines.size()) * 16.0F + 8.0F, 180.0F) + 14.0F;
  } else if (const std::string_view code_txt = invocation_code_block_text(msg); !code_txt.empty()) {
    const float out_h = atlas.measure_wrapped(code_txt, type::label, inner_w - 20.0F, FontStyle::mono).height;
    card_h += std::min(out_h, 200.0F) + 22.0F;
  }
  card_h += 6.0F;

  const float total_h = kInvocationTriggerH + 6.0F + card_h;
  cache.cached_card_w = card_w;
  cache.cached_card_h = total_h;
  cache.cached_card_revision = bridge_revision;
  cache.cached_card_expanded = true;
  cache.cached_card_valid = true;
  return total_h;
}

void draw_invocation_row(UiCtx& ctx,
                         const AgentSnapshot& snap,
                         ChatViewState& state,
                         std::size_t msg_index,
                         Rect area,
                         bool allow_ambient_anim) {
  if (msg_index >= snap.messages.size()) {
    return;
  }
  const ChatMessage& msg = snap.messages[msg_index];
  const Theme& th = ctx.theme;
  const bool expanded = state.expanded_exchanges.contains(msg.id);
  const std::uint64_t msg_hash = widget_id(msg.id);
  const FontMetrics lbl_fm = ctx.atlas.metrics(type::label, FontStyle::medium);
  const float baseline = area.y + lbl_fm.baseline_offset_for_center(kInvocationTriggerH);
  const float row_cy = area.y + kInvocationTriggerH * 0.5F;

  const bool show_live_status = invocation_has_live_status(msg.status);
  const bool show_ts = !msg.timestamp_label.empty() && area.w >= 340.0F;
  const float ts_w = show_ts ? ctx.atlas.measure_text(msg.timestamp_label, type::meta, FontStyle::regular) : 0.0F;
  constexpr float kRightPad = 10.0F;
  constexpr float kChevronSlot = 14.0F;
  const float status_slot = show_live_status ? 18.0F : 0.0F;
  const float ts_slot = show_ts ? (10.0F + ts_w) : 0.0F;
  const float tail_w = status_slot + ts_slot + kChevronSlot + kRightPad;

  float content_w = 0.0F;
  constexpr float kPeerAv = 16.0F;
  constexpr float kArrowW = 12.0F;
  constexpr std::string_view kDotSep = " · ";
  const float dot_sep_w = ctx.atlas.measure_text(kDotSep, type::label, FontStyle::regular);
  std::string primary_title{};
  float primary_w = 0.0F;
  float sp_w = 0.0F;
  if (msg.kind == ChatItemKind::peer_message) {
    const auto& from_p = companion_profile(msg.peer_from);
    const auto& to_p = companion_profile(msg.peer_to);
    const float from_w = ctx.atlas.measure_text(from_p.name, type::label, FontStyle::medium);
    const float to_w = ctx.atlas.measure_text(to_p.name, type::label, FontStyle::medium);
    content_w = kInvocationLeadWidth + from_w + 7.0F + kArrowW + 7.0F + kPeerAv + 5.0F + to_w;
  } else {
    primary_title =
        !msg.tool_name.empty()
            ? msg.tool_name
            : (msg.kind == ChatItemKind::routine_trigger
                   ? std::string{"Routine"}
                   : (msg.kind == ChatItemKind::agenda_turn ? std::string{"Workspace audit"} : std::string{"Tool"}));
    primary_w = ctx.atlas.measure_text(primary_title, type::label, FontStyle::medium);
    sp_w = ctx.atlas.measure_text(companion_profile(msg.speaker).name, type::label, FontStyle::regular);
    content_w = kInvocationLeadWidth + primary_w + dot_sep_w + 14.0F + 5.0F + sp_w;
  }

  const float trigger_w = std::min(area.w, std::ceil(content_w + tail_w));
  const float trigger_x = std::round(area.x + (area.w - trigger_w) * 0.5F);
  const Rect trigger_r{trigger_x, area.y, trigger_w, kInvocationTriggerH};
  const float hov = ctx.smooth(widget_id("chat.inv.hdr", msg_hash), ctx.is_hovered(trigger_r) ? 1.0F : 0.0F, 20.0F);

  if (expanded) {
    ctx.dl.pill(trigger_r, lerp_color(th.panel, th.hover, hov));
  } else if (hov > 0.005F) {
    ctx.dl.pill(trigger_r, th.hover.with_alpha(hov * (th.dark ? 0.85F : 0.90F)));
  }

  float right_x = trigger_r.x + trigger_r.w - kRightPad;
  ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
              right_x - 4.0F,
              row_cy,
              9.5F,
              lerp_color(faint_text_color(th), th.subtext, expanded ? 1.0F : hov));
  right_x -= kChevronSlot;

  if (show_live_status) {
    draw_invocation_status(ctx, right_x - 6.0F, row_cy, msg.status, allow_ambient_anim);
    right_x -= status_slot;
  }

  if (show_ts && right_x - ts_w > trigger_r.x + 80.0F) {
    const Color ts_col = lerp_color(faint_text_color(th), th.muted, expanded ? 0.85F : hov);
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
                       right_x - ts_w,
                       baseline,
                       msg.timestamp_label,
                       type::meta,
                       ts_col,
                       FontStyle::regular);
    right_x -= ts_slot;
  }

  const float lead_cx = trigger_r.x + 17.5F;
  const float content_limit_x = right_x + 0.5F;
  if (msg.kind == ChatItemKind::peer_message) {
    const auto& from_p = companion_profile(msg.peer_from);
    const auto& to_p = companion_profile(msg.peer_to);
    const float from_w = ctx.atlas.measure_text(from_p.name, type::label, FontStyle::medium);
    const Color name_col = lerp_color(th.subtext, th.text, 0.55F + 0.45F * std::max(hov, expanded ? 1.0F : 0.0F));

    draw_avatar_companion(ctx,
                          lead_cx,
                          row_cy,
                          kPeerAv,
                          msg.peer_from,
                          CompanionMood::idle,
                          allow_ambient_anim,
                          0.0F,
                          false,
                          AgentOnlineStatus::online,
                          std::nullopt,
                          widget_id("chat.inv.from", msg_hash));
    float cx = trigger_r.x + kInvocationLeadWidth;
    if (cx < content_limit_x) {
      draw_text_baseline(ctx.dl,
                         ctx.atlas,
                         cx,
                         baseline,
                         from_p.name,
                         type::label,
                         name_col,
                         FontStyle::medium,
                         content_limit_x - cx,
                         true);
      cx += from_w + 7.0F;
    }
    if (cx + kArrowW < content_limit_x) {
      draw_direction_arrow(ctx.dl, cx, row_cy, kArrowW, lerp_color(th.muted, th.accent, 0.45F + 0.55F * hov));
      cx += kArrowW + 7.0F;
    }
    if (cx + kPeerAv < content_limit_x) {
      draw_avatar_companion(ctx,
                            cx + kPeerAv * 0.5F,
                            row_cy,
                            kPeerAv,
                            msg.peer_to,
                            CompanionMood::idle,
                            allow_ambient_anim,
                            0.0F,
                            false,
                            AgentOnlineStatus::online,
                            std::nullopt,
                            widget_id("chat.inv.to", msg_hash));
      cx += kPeerAv + 5.0F;
    }
    if (cx < content_limit_x) {
      draw_text_baseline(ctx.dl,
                         ctx.atlas,
                         cx,
                         baseline,
                         to_p.name,
                         type::label,
                         name_col,
                         FontStyle::medium,
                         content_limit_x - cx,
                         true);
    }
  } else {
    const float active_t = std::max(hov, expanded ? 1.0F : 0.0F);
    if (msg.kind == ChatItemKind::routine_trigger) {
      ctx.dl.icon(IconKind::clock, lead_cx, row_cy, 14.0F, lerp_color(th.muted, th.accent, 0.25F + 0.75F * active_t));
    } else if (msg.kind == ChatItemKind::agenda_turn) {
      ctx.dl.icon(IconKind::refresh, lead_cx, row_cy, 14.0F, lerp_color(th.muted, th.blue, 0.25F + 0.75F * active_t));
    } else {
      ctx.dl.icon(IconKind::terminal, lead_cx, row_cy, 14.0F, lerp_color(th.muted, th.text, 0.35F + 0.65F * active_t));
    }

    float tx = trigger_r.x + kInvocationLeadWidth;
    const Color title_col = lerp_color(th.subtext, th.text, 0.45F + 0.55F * active_t);
    const float title_avail = std::max(32.0F, content_limit_x - tx);
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
                       tx,
                       baseline,
                       primary_title,
                       type::label,
                       title_col,
                       FontStyle::medium,
                       title_avail,
                       true);
    tx += std::min(primary_w, title_avail);

    const auto& sp = companion_profile(msg.speaker);
    if (tx + dot_sep_w + 14.0F + 5.0F + sp_w <= content_limit_x + 1.0F) {
      draw_text_baseline(ctx.dl,
                         ctx.atlas,
                         tx,
                         baseline,
                         kDotSep,
                         type::label,
                         faint_text_color(th),
                         FontStyle::regular);
      tx += dot_sep_w;
      draw_avatar_companion(ctx,
                            tx + 7.0F,
                            row_cy,
                            14.0F,
                            msg.speaker,
                            CompanionMood::idle,
                            allow_ambient_anim,
                            0.0F,
                            false,
                            AgentOnlineStatus::online,
                            std::nullopt,
                            widget_id("chat.inv.sp", msg_hash));
      tx += 19.0F;
      draw_text_baseline(ctx.dl, ctx.atlas, tx, baseline, sp.name, type::label, th.muted, FontStyle::regular);
    }
  }

  ctx.add_hit(
      trigger_r,
      [&state, id = msg.id]() {
        if (state.expanded_exchanges.contains(id)) {
          state.expanded_exchanges.erase(id);
        } else {
          state.expanded_exchanges.insert(id);
        }
      },
      CursorKind::pointer);

  if (!expanded) {
    return;
  }

  const float detail_y = area.y + kInvocationTriggerH + 6.0F;
  const float detail_w = invocation_detail_width(area.w);
  const Rect card{std::round(area.x + (area.w - detail_w) * 0.5F),
                  detail_y,
                  detail_w,
                  std::max(40.0F, area.h - kInvocationTriggerH - 6.0F)};
  ctx.dl.rect(card, 10.0F, th.panel, th.line_soft, 1.0F);

  float ey = card.y + 12.0F;
  const float inner_w = std::max(80.0F, card.w - 28.0F);

  const std::string tag_label = [&msg]() -> std::string {
    if (msg.kind == ChatItemKind::peer_message) {
      return !msg.tool_name.empty() ? msg.tool_name : std::string{"SendMessage"};
    }
    if (msg.kind == ChatItemKind::routine_trigger) {
      return "Routine";
    }
    if (msg.kind == ChatItemKind::agenda_turn) {
      return "Audit";
    }
    return "Tool";
  }();
  const Color tag_bg = (msg.kind == ChatItemKind::agenda_turn)
                           ? th.blue_soft
                           : ((msg.kind == ChatItemKind::tool_trace) ? th.hover : th.accent_soft);
  const Color tag_fg = (msg.kind == ChatItemKind::agenda_turn)
                           ? th.blue
                           : ((msg.kind == ChatItemKind::tool_trace) ? th.subtext : th.accent);
  const float tag_w = ctx.atlas.measure_text(tag_label, type::meta, FontStyle::mono) + 12.0F;
  const Rect tag_r{card.x + 14.0F, ey, tag_w, 18.0F};
  ctx.dl.rect(tag_r, 5.0F, tag_bg);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       tag_r.x + 6.0F,
                       tag_r.y,
                       tag_r.h,
                       tag_label,
                       type::meta,
                       tag_fg,
                       FontStyle::mono);

  float meta_x = tag_r.x + tag_r.w + 8.0F;
  if (!msg.status.empty()) {
    draw_invocation_status(ctx, meta_x + 5.0F, ey + 9.0F, msg.status, allow_ambient_anim);
    meta_x += 14.0F;
  }

  const std::string detail_meta = [&msg]() -> std::string {
    std::string m = format_invocation_telemetry(msg);
    if (msg.kind == ChatItemKind::peer_message) {
      const std::string route =
          std::format("{} → {}", companion_profile(msg.peer_from).name, companion_profile(msg.peer_to).name);
      return m.empty() ? route : std::format("{} · {}", route, m);
    }
    return m;
  }();
  if (!detail_meta.empty()) {
    const float meta_avail = std::max(0.0F, card.x + card.w - 40.0F - meta_x);
    if (meta_avail >= 32.0F) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           meta_x,
                           ey,
                           18.0F,
                           detail_meta,
                           type::meta,
                           faint_text_color(th),
                           FontStyle::regular,
                           meta_avail,
                           true);
    }
  }

  const std::string_view code_txt = invocation_code_block_text(msg);
  if (!code_txt.empty() || !msg.text.empty()) {
    draw_icon_button(
        ctx,
        Rect{card.x + card.w - 34.0F, ey - 1.0F, 20.0F, 20.0F},
        IconKind::copy,
        [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, msgs = snap.messages, msg_index]() {
          if (msg_index >= msgs.size()) {
            return;
          }
          const ChatMessage& m = msgs[msg_index];
          const std::string_view payload = invocation_code_block_text(m);
          trigger_copy(copy_cb, toast_cb, !payload.empty() ? payload : std::string_view{m.text}, "Copied details");
        },
        "Copy",
        false,
        12.0F,
        6.0F,
        widget_id("chat.inv.copy", msg_hash));
  }
  ey += 24.0F;

  if (!msg.text.empty()) {
    const Color body_col = (msg.kind == ChatItemKind::peer_message) ? th.text : th.subtext;
    const auto tm = draw_wrapped(ctx.dl, ctx.atlas, card.x + 14.0F, ey, msg.text, type::ui, body_col, inner_w);
    ey += tm.height + 8.0F;
  }

  if (!msg.diff_excerpt.empty()) {
    const auto diff_lines = view_util::split_preview_lines(msg.diff_excerpt, 10U);
    const float out_h = std::min(static_cast<float>(diff_lines.size()) * 16.0F + 8.0F, 180.0F);
    const Rect out_r{card.x + 14.0F, ey, inner_w, out_h};
    ctx.dl.rect(out_r, 8.0F, th.code_bg);
    ctx.push_clip(out_r.inset(4.0F, 2.0F));
    draw_diff_preview_lines(ctx, out_r, msg.diff_excerpt, 10U, type::label, 16.0F);
    ctx.pop_clip();
  } else if (!code_txt.empty()) {
    const float out_h =
        std::min(ctx.atlas.measure_wrapped(code_txt, type::label, inner_w - 20.0F, FontStyle::mono).height, 200.0F) +
        16.0F;
    const Rect out_r{card.x + 14.0F, ey, inner_w, out_h};
    ctx.dl.rect(out_r, 8.0F, th.code_bg);
    ctx.push_clip(out_r.inset(8.0F, 6.0F));
    draw_wrapped(ctx.dl,
                 ctx.atlas,
                 out_r.x + 10.0F,
                 out_r.y + 8.0F,
                 code_txt,
                 type::label,
                 th.syntax.plain,
                 inner_w - 20.0F,
                 FontStyle::mono);
    ctx.pop_clip();
  }
}

void draw_compact_team_run_strip(UiCtx& ctx,
                                 const ParallelRunView& pr,
                                 Rect card,
                                 const ChatCallbacks& cbs,
                                 bool allow_ambient_anim) {
  const Theme& th = ctx.theme;
  const std::uint64_t rid = widget_id("chat.team_strip", widget_id(pr.id.empty() ? pr.title : pr.id));
  const bool hovered = ctx.is_hovered(card);
  const float hov_t = ctx.smooth(rid, hovered ? 1.0F : 0.0F, 20.0F);

  const bool is_waiting = (pr.phase == "waiting");
  const bool is_live = (pr.phase == "planning" || pr.phase == "working" || pr.phase == "writing");
  const bool is_done = (pr.phase == "done");

  const Color bg = lerp_color(th.panel, th.hover, hov_t * 0.65F);
  const Color border = is_waiting ? th.amber.with_alpha(th.dark ? 0.36F : 0.30F)
                                  : lerp_color(th.line_soft, th.line_strong, hov_t * 0.80F);
  ctx.dl.rect(card, 12.0F, bg, border, 1.0F);

  if (hovered && !pr.query.empty()) {
    ctx.set_tooltip(card, pr.query);
  }

  const Rect icon_box{card.x + 12.0F, card.center_y() - 15.0F, 30.0F, 30.0F};
  const Color icon_bg =
      is_waiting ? th.amber_soft : (is_live ? th.blue_soft : (is_done ? th.green_soft : th.fill(1.0F)));
  const Color icon_fg = is_waiting ? th.amber : (is_live ? th.blue : (is_done ? th.green : th.subtext));
  ctx.dl.rect(icon_box, 8.0F, icon_bg);
  ctx.dl.icon(IconKind::git_branch, icon_box.center_x(), icon_box.center_y(), 14.5F, icon_fg, 1.50F);

  constexpr std::string_view kInspectLbl = "Inspect";
  const float insp_tw = ctx.atlas.measure_text(kInspectLbl, type::meta, FontStyle::semibold);
  const float insp_w = std::ceil(insp_tw + 26.0F);
  const Rect insp_pill{card.right() - 12.0F - insp_w, card.center_y() - 12.0F, insp_w, 24.0F};
  ctx.dl.pill(insp_pill, lerp_color(th.surface, th.accent_soft, hov_t));
  const Color insp_fg = lerp_color(th.subtext, th.accent, hov_t);
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       insp_pill.x + 10.0F,
                       insp_pill.y,
                       insp_pill.h,
                       kInspectLbl,
                       type::meta,
                       insp_fg,
                       FontStyle::semibold);
  ctx.dl.icon(IconKind::chevron_right, insp_pill.right() - 9.0F, insp_pill.center_y(), 9.5F, insp_fg);

  std::vector<std::pair<MascotAppearance, std::uint32_t>> mini_mascots;
  mini_mascots.reserve(4U);
  if (!pr.members.empty()) {
    for (std::size_t i = 0U; i < pr.members.size() && mini_mascots.size() < 4U; ++i) {
      mini_mascots.emplace_back(pr.members[i].appearance, static_cast<std::uint32_t>(widget_id(pr.members[i].name)));
    }
  } else {
    for (std::size_t i = 0U; i < pr.branches.size() && mini_mascots.size() < 4U; ++i) {
      mini_mascots.emplace_back(
          pr.branches[i].appearance,
          static_cast<std::uint32_t>(widget_id(pr.branches[i].id.empty() ? pr.branches[i].title : pr.branches[i].id)));
    }
  }

  float right_limit = insp_pill.x - 10.0F;
  if (!mini_mascots.empty() && card.w >= 340.0F) {
    constexpr float kAvD = 18.0F;
    constexpr float kStep = 21.0F;
    const float cluster_w = kAvD + static_cast<float>(mini_mascots.size() - 1U) * kStep;
    if (right_limit - cluster_w > icon_box.right() + 120.0F) {
      const float first_cx = right_limit - cluster_w + kAvD * 0.5F;
      for (std::size_t i = 0U; i < mini_mascots.size(); ++i) {
        const float cx = first_cx + static_cast<float>(i) * kStep;
        draw_mascot(ctx.dl,
                    mini_mascots[i].first,
                    cx,
                    card.center_y(),
                    kAvD * 0.5F,
                    is_live ? CompanionMood::working : (is_waiting ? CompanionMood::guarding : CompanionMood::idle),
                    ctx.time_sec,
                    allow_ambient_anim && is_live,
                    0.0F,
                    0.35F * hov_t,
                    mini_mascots[i].second);
      }
      if (is_live && allow_ambient_anim) {
        ctx.request_frame(FrameDemand::ambient);
      }
      right_limit -= cluster_w + 12.0F;
    }
  }

  const float tx = icon_box.right() + 12.0F;
  const float tw = std::max(40.0F, right_limit - tx);
  const std::string_view title = pr.title.empty() ? std::string_view{"Agent team"} : std::string_view{pr.title};
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       tx,
                       card.y + 8.0F,
                       20.0F,
                       title,
                       type::ui,
                       th.text,
                       FontStyle::semibold,
                       tw,
                       true);

  const std::size_t spec_n = !pr.members.empty() ? pr.members.size() : pr.branches.size();
  std::string sub;
  if (spec_n > 0U) {
    sub = spec_n == 1U ? std::string{"1 specialist"} : std::format("{} specialists", spec_n);
  }
  std::string_view phase_lbl = "Done";
  Color sub_col = th.muted;
  if (is_waiting) {
    phase_lbl = "Waiting for approval";
    sub_col = th.amber;
  } else if (pr.phase == "planning") {
    phase_lbl = "Planning team…";
    sub_col = th.blue;
  } else if (pr.phase == "writing") {
    phase_lbl = "Synthesizing answer…";
    sub_col = th.blue;
  } else if (is_live) {
    phase_lbl = "Working in parallel…";
    sub_col = th.blue;
  }
  if (!sub.empty()) {
    sub.append(" · ");
  }
  sub.append(phase_lbl);
  if (is_done && pr.total_elapsed_sec > 0.05F) {
    sub.append(std::format(" · {:.1f}s", pr.total_elapsed_sec));
  }
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       tx,
                       card.y + 29.0F,
                       18.0F,
                       sub,
                       type::meta,
                       sub_col,
                       is_waiting || is_live ? FontStyle::medium : FontStyle::regular,
                       tw,
                       true);

  ctx.add_hit(
      card,
      [cb = cbs.on_inspect_team_run, id = pr.id]() {
        if (cb) {
          cb(id);
        }
      },
      CursorKind::pointer);
}

float measure_approval_banner_h(const PendingApprovalView& appr, bool expanded) noexcept {
  constexpr float kBaseH = 48.0F;
  if (!expanded || appr.input_preview.empty()) {
    return kBaseH;
  }
  const auto lines = view_util::split_preview_lines(appr.input_preview, 6U);
  return kBaseH + 14.0F + static_cast<float>(lines.size()) * 15.0F;
}

void draw_approval_banner(UiCtx& ctx,
                          IntentQueue& intents,
                          const AgentSnapshot& snap,
                          const PendingApprovalView& appr,
                          ChatViewState& state,
                          Rect r,
                          bool allow_ambient_anim) {
  const Theme& th = ctx.theme;
  ctx.dl.rect(r, 11.0F, th.amber_soft, th.amber.with_alpha(th.dark ? 0.28F : 0.22F), 1.0F);

  constexpr float kHdrH = 48.0F;
  const Rect hdr{r.x, r.y, r.w, std::min(kHdrH, r.h)};
  const MascotAppearance req_app = appr.requester_appearance.value_or(MascotAppearance::from_legacy(appr.requester));
  const float bounce = state.pet_bounces[companion_slot(req_app.shape)];
  draw_avatar_mascot(ctx,
                     hdr.x + 21.0F,
                     hdr.center_y(),
                     22.0F,
                     req_app,
                     CompanionMood::guarding,
                     allow_ambient_anim,
                     bounce,
                     false,
                     AgentOnlineStatus::waiting,
                     std::nullopt,
                     0U,
                     widget_id("chat.appr.av", widget_id(appr.id)));

  constexpr float kBtnH = 26.0F;
  constexpr float kApproveW = 74.0F;
  constexpr float kDenyW = 54.0F;
  const float btn_y = hdr.center_y() - kBtnH * 0.5F;
  const float approve_x = hdr.x + hdr.w - 10.0F - kApproveW;
  const float deny_x = approve_x - 6.0F - kDenyW;

  float right_limit = deny_x - 8.0F;
  if (!appr.input_preview.empty()) {
    const std::string_view det_lbl = state.approval_preview_expanded ? "Hide" : "Details";
    const float det_w = std::ceil(ctx.atlas.measure_text(det_lbl, type::meta, FontStyle::medium) + 14.0F);
    const Rect det_btn{right_limit - det_w, hdr.center_y() - 11.0F, det_w, 22.0F};
    const bool dhov = ctx.is_hovered(det_btn);
    ctx.dl.pill(det_btn, dhov ? th.surface : th.surface.with_alpha(0.62F));
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         det_btn.x + 7.0F,
                         det_btn.y,
                         det_btn.h,
                         det_lbl,
                         type::meta,
                         th.text,
                         FontStyle::medium);
    ctx.add_hit(
        det_btn,
        [&state]() { state.approval_preview_expanded = !state.approval_preview_expanded; },
        CursorKind::pointer);
    right_limit = det_btn.x - 6.0F;
  }
  if (snap.pending_approvals.size() > 1U) {
    const std::string more_lbl = std::format("+{} more", snap.pending_approvals.size() - 1U);
    const float mw = std::ceil(ctx.atlas.measure_text(more_lbl, type::meta, FontStyle::semibold) + 12.0F);
    if (right_limit - mw > hdr.x + 120.0F) {
      draw_badge(ctx, right_limit - mw, hdr.center_y() - 9.5F, more_lbl, th.surface, th.amber, type::meta);
      right_limit -= mw + 6.0F;
    }
  }

  const float tx = hdr.x + 38.0F;
  const float max_right_x = right_limit - 4.0F;
  const FontMetrics fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
  const float baseline_y = hdr.y + fm.baseline_offset_for_center(hdr.h);

  float cx = tx;
  const std::string_view guard_name =
      !appr.requester_name.empty() ? std::string_view{appr.requester_name} : companion_profile(appr.requester).name;
  const float guard_w = ctx.atlas.measure_text(guard_name, type::ui, FontStyle::semibold);
  if (cx < max_right_x) {
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
                       cx,
                       baseline_y,
                       guard_name,
                       type::ui,
                       th.text,
                       FontStyle::semibold,
                       std::max(0.0F, max_right_x - cx),
                       true);
    cx += guard_w;
  }

  constexpr std::string_view kSep = " · ";
  const float sep_w = ctx.atlas.measure_text(kSep, type::ui, FontStyle::regular);
  if (cx + sep_w < max_right_x) {
    draw_text_baseline(ctx.dl, ctx.atlas, cx, baseline_y, kSep, type::ui, th.subtext, FontStyle::regular);
    cx += sep_w;
  }

  const std::string_view verb = terse_action_verb(appr.action_name);
  const float verb_w = ctx.atlas.measure_text(verb, type::ui, FontStyle::medium);
  if (cx < max_right_x) {
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
                       cx,
                       baseline_y,
                       verb,
                       type::ui,
                       th.amber,
                       FontStyle::medium,
                       std::max(0.0F, max_right_x - cx),
                       true);
    cx += verb_w + 6.0F;
  }

  if (!appr.target.empty() && cx + 20.0F < max_right_x) {
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
                       cx,
                       baseline_y,
                       appr.target,
                       type::code,
                       th.text,
                       FontStyle::mono,
                       max_right_x - cx,
                       true);
  }

  if (!appr.reason.empty()) {
    const Rect tip_zone{hdr.x + 8.0F, hdr.y + 4.0F, std::max(24.0F, right_limit - hdr.x - 10.0F), hdr.h - 8.0F};
    if (ctx.is_hovered(tip_zone)) {
      ctx.set_tooltip(tip_zone, appr.reason);
    }
  }

  draw_button(ctx,
              Rect{deny_x, btn_y, kDenyW, kBtnH},
              "Deny",
              ButtonVariant::secondary,
              [&intents, id = appr.id, target = appr.target]() {
                intents.push(ResolveApprovalIntent{.approval_id = id, .approve = false, .target = target});
              });

  draw_button(ctx,
              Rect{approve_x, btn_y, kApproveW, kBtnH},
              "Approve",
              ButtonVariant::primary,
              [&intents, id = appr.id, target = appr.target]() {
                intents.push(ResolveApprovalIntent{.approval_id = id, .approve = true, .target = target});
              });

  if (state.approval_preview_expanded && !appr.input_preview.empty() && r.h > kHdrH + 10.0F) {
    const Rect box{r.x + 10.0F, r.y + kHdrH, std::max(40.0F, r.w - 20.0F), r.h - kHdrH - 8.0F};
    ctx.dl.rect(box, 7.0F, th.surface);
    draw_diff_preview_lines(ctx, box, appr.input_preview, 6U, 11.0F, 15.0F);
  }
}

}  // namespace orangutan::vkui
