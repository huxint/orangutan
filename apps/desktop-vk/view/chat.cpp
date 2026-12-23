#include "view/chat.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "view/chat_composer.hpp"
#include "view/draw.hpp"
#include "view/window_chrome.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kChatScrollId = widget_id("chat.timeline.scroll");
constexpr float kMaxTimelineWidth = 760.0F;
constexpr float kSearchStripHeight = 40.0F;
constexpr float kInvocationTriggerH = 28.0F;
constexpr float kInvocationLeadWidth = 32.0F;
constexpr float kTeamStripHeight = 56.0F;

[[nodiscard]] std::int64_t chat_now_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

[[nodiscard]] std::string speaker_display_name(const AgentSnapshot& snap, CompanionId speaker) {
  if (speaker == snap.lead_companion) {
    return lead_display_name(snap);
  }
  return std::string{companion_profile(speaker).name};
}

[[nodiscard]] MascotAppearance speaker_appearance(const AgentSnapshot& snap, CompanionId speaker) noexcept {
  if (speaker == snap.lead_companion) {
    return lead_appearance(snap);
  }
  return MascotAppearance::from_legacy(speaker);
}

[[nodiscard]] constexpr bool is_compact_invocation(ChatItemKind kind) noexcept {
  return kind == ChatItemKind::peer_message || kind == ChatItemKind::routine_trigger ||
         kind == ChatItemKind::agenda_turn || kind == ChatItemKind::tool_trace;
}

[[nodiscard]] std::string collapse_preview_line(std::string_view text, std::size_t max_bytes = 140U) {
  std::string out;
  out.reserve(std::min(text.size(), max_bytes + 4U));
  bool prev_space = false;
  for (const char ch : text) {
    const bool is_ws = (ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ');
    if (is_ws) {
      if (!out.empty() && !prev_space) {
        out.push_back(' ');
      }
      prev_space = true;
    } else {
      out.push_back(ch);
      prev_space = false;
    }
    if (out.size() >= max_bytes) {
      break;
    }
  }
  if (out.size() >= max_bytes && text.size() > max_bytes) {
    std::size_t end = out.size();
    while (end > 0U && (static_cast<std::uint8_t>(out[end - 1U]) & 0xC0U) == 0x80U) {
      --end;
    }
    if (end > 0U && (static_cast<std::uint8_t>(out[end - 1U]) & 0xC0U) == 0xC0U) {
      --end;
    }
    out.resize(end);
    out.append("…");
  }
  return trim_copy(out);
}

[[nodiscard]] std::string format_telemetry(const ChatMessage& msg) {
  if (msg.ctx_used_tokens == 0U) {
    return {};
  }
  std::string out = format_tokens_compact(msg.ctx_used_tokens);
  if (msg.cache_hit_pct > 0.05) {
    out.append(std::format(" · {:.1f}% cache", msg.cache_hit_pct));
  } else {
    out.append(" ctx");
  }
  return out;
}

[[nodiscard]] Color faint_text_color(const Theme& th) noexcept {
  return lerp_color(th.muted, th.surface, th.dark ? 0.28F : 0.24F);
}

[[nodiscard]] const ConversationSummary* find_active_conversation(const AgentSnapshot& snap) noexcept {
  for (const auto& conv : snap.conversations) {
    if (conv.id == snap.active_conversation_id) {
      return &conv;
    }
  }
  return snap.conversations.empty() ? nullptr : &snap.conversations.front();
}

struct ReactionVisual {
  IconKind icon{IconKind::smile};
  Color accent{};
  Color soft_bg{};
  Color soft_border{};
  Color active_text{};
};

[[nodiscard]] ReactionVisual reaction_visual(const Theme& th, std::string_view key) noexcept {
  if (key == "heart") {
    return ReactionVisual{
        .icon = IconKind::heart,
        .accent = th.red,
        .soft_bg = th.red_soft,
        .soft_border = lerp_color(th.red_soft, th.red, th.dark ? 0.36F : 0.28F),
        .active_text = th.dark ? lerp_color(th.red, th.text, 0.22F) : lerp_color(th.red, th.text, 0.16F),
    };
  }
  if (key == "thumbs_up") {
    return ReactionVisual{
        .icon = IconKind::thumbs_up,
        .accent = th.amber,
        .soft_bg = th.amber_soft,
        .soft_border = lerp_color(th.amber_soft, th.amber, th.dark ? 0.36F : 0.28F),
        .active_text = th.dark ? lerp_color(th.amber, th.text, 0.22F) : lerp_color(th.amber, th.text, 0.28F),
    };
  }
  if (key == "sparkles") {
    return ReactionVisual{
        .icon = IconKind::sparkles,
        .accent = th.accent,
        .soft_bg = th.accent_soft,
        .soft_border = th.accent_line,
        .active_text = th.selected_text,
    };
  }
  return ReactionVisual{
      .icon = IconKind::smile,
      .accent = th.accent,
      .soft_bg = th.accent_soft,
      .soft_border = th.accent_line,
      .active_text = th.selected_text,
  };
}

[[nodiscard]] bool matches_search(const AgentSnapshot& snap, const ChatMessage& msg, std::string_view query) {
  if (query.empty()) {
    return true;
  }
  const auto& prof = companion_profile(msg.speaker);
  const std::string sp_name = speaker_display_name(snap, msg.speaker);
  if (icontains(msg.text, query) || icontains(msg.quoted_text, query) || icontains(msg.quoted_sender, query) ||
      icontains(msg.tool_name, query) || icontains(msg.tool_summary, query) || icontains(msg.tool_output, query) ||
      icontains(sp_name, query) || icontains(prof.name, query) || icontains(prof.nickname, query)) {
    return true;
  }
  if (msg.kind == ChatItemKind::peer_message) {
    const auto& from_p = companion_profile(msg.peer_from);
    const auto& to_p = companion_profile(msg.peer_to);
    if (icontains(from_p.name, query) || icontains(from_p.nickname, query) || icontains(to_p.name, query) ||
        icontains(to_p.nickname, query)) {
      return true;
    }
  }
  if (msg.parallel_run.has_value()) {
    const ParallelRunView& pr = *msg.parallel_run;
    if (icontains(pr.title, query) || icontains(pr.query, query) || icontains(pr.answer_lead, query)) {
      return true;
    }
    for (const auto& pt : pr.answer_points) {
      if (icontains(pt, query)) {
        return true;
      }
    }
    for (const auto& mem : pr.members) {
      if (icontains(mem.name, query) || icontains(mem.role, query)) {
        return true;
      }
    }
    for (const auto& br : pr.branches) {
      if (icontains(br.title, query) || icontains(br.summary, query) || icontains(br.member_name, query) ||
          icontains(br.member_role, query) || icontains(companion_profile(br.agent).name, query)) {
        return true;
      }
      for (const auto& st : br.steps) {
        if (icontains(st.label, query)) {
          return true;
        }
      }
    }
  }
  return false;
}

void trigger_copy(const std::function<void(std::string_view)>& copy_cb,
                  const std::function<void(std::string)>& toast_cb,
                  const std::string& text,
                  std::string toast_msg) {
  if (copy_cb) {
    copy_cb(text);
  }
  if (toast_cb) {
    toast_cb(std::move(toast_msg));
  }
}

struct QuoteLayout {
  float width{0.0F};
  float height{0.0F};
  std::vector<WrappedLine> lines{};
};

[[nodiscard]] QuoteLayout
measure_quote_card(FontAtlas& atlas, std::string_view sender, std::string_view text, float max_card_w) {
  QuoteLayout out{};
  if (text.empty()) {
    return out;
  }
  constexpr float kPadLeft = 12.0F;
  constexpr float kPadRight = 12.0F;
  constexpr float kPadY = 9.0F;
  const float inner_w = std::max(40.0F, max_card_w - kPadLeft - kPadRight);
  const float sender_w = sender.empty() ? 0.0F : (16.0F + atlas.measure_text(sender, type::label, FontStyle::semibold));
  const float sender_h = sender.empty() ? 0.0F : 16.0F;
  auto wrapped = atlas.wrap_text(text, type::label, inner_w, FontStyle::regular);
  if (wrapped.size() > 2U) {
    wrapped.resize(2U);
    if (!wrapped[1].text.empty()) {
      wrapped[1].text.append("…");
    }
  }
  float max_line_w = std::min(sender_w, inner_w);
  for (const auto& ln : wrapped) {
    max_line_w = std::max(max_line_w, std::min(ln.width, inner_w));
  }
  const float line_h = atlas.line_height(type::label, FontStyle::regular);
  out.width = std::min(max_card_w, std::max(max_line_w, 64.0F) + kPadLeft + kPadRight);
  out.height = kPadY * 2.0F + sender_h + (sender_h > 0.0F ? 3.0F : 0.0F) + static_cast<float>(wrapped.size()) * line_h;
  out.lines = std::move(wrapped);
  return out;
}

void draw_quote_card(UiCtx& ctx,
                     Rect r,
                     std::string_view sender,
                     const QuoteLayout& layout,
                     Color bg,
                     Color border,
                     Color bar_col,
                     Color sender_col,
                     Color body_col) {
  constexpr float kPadLeft = 12.0F;
  constexpr float kPadRight = 12.0F;
  constexpr float kPadY = 9.0F;
  ctx.dl.rect(r, 8.0F, bg, border, border.a > 0.001F ? 1.0F : 0.0F);

  float y = r.y + kPadY;
  const float inner_w = std::max(20.0F, r.w - kPadLeft - kPadRight);
  if (!sender.empty()) {
    ctx.dl.icon(IconKind::reply, r.x + kPadLeft + 5.5F, y + 8.0F, 11.0F, bar_col);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   r.x + kPadLeft + 16.0F,
                                   y,
                                   16.0F,
                                   sender,
                                   type::label,
                                   sender_col,
                                   FontStyle::semibold,
                                   std::max(16.0F, inner_w - 16.0F),
                                   true);
    y += 19.0F;
  }
  const float line_h = ctx.atlas.line_height(type::label, FontStyle::regular);
  for (std::size_t i = 0; i < layout.lines.size(); ++i) {
    ctx.atlas.draw_text_ellipsis(ctx.dl,
                                 r.x + kPadLeft,
                                 y,
                                 inner_w,
                                 layout.lines[i].text,
                                 type::label,
                                 body_col,
                                 FontStyle::regular);
    y += line_h;
  }
}

struct MeasuredItem {
  const ChatMessage* msg{nullptr};
  MessageRender* cached_md{nullptr};
  float date_h{0.0F};
  float content_y{0.0F};
  float content_h{0.0F};
  float bubble_w{0.0F};
  float bubble_h{0.0F};
  float card_w{0.0F};
  float card_h{0.0F};
  bool stream_snapped{false};
  QuoteLayout quote{};
};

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

[[nodiscard]] float
measure_invocation_height(FontAtlas& atlas, const ChatMessage& msg, float card_w, bool expanded) {
  float h = kInvocationTriggerH;
  if (!expanded) {
    return h;
  }
  const float detail_w = invocation_detail_width(card_w);
  const float inner_w = std::max(80.0F, detail_w - 28.0F);
  float card_h = 12.0F + 24.0F;  // top pad + metadata/tool-tag strip
  if (!msg.text.empty()) {
    card_h += atlas.measure_wrapped(msg.text, type::ui, inner_w, FontStyle::regular).height + 8.0F;
  }
  if (const std::string_view code_txt = invocation_code_block_text(msg); !code_txt.empty()) {
    const float out_h = atlas.measure_wrapped(code_txt, type::label, inner_w - 20.0F, FontStyle::mono).height;
    card_h += std::min(out_h, 200.0F) + 22.0F;
  }
  card_h += 6.0F;
  return h + 6.0F + card_h;
}

void draw_direction_arrow(DrawList& dl, float x0, float y, float len, Color col) {
  const float x1 = x0 + len;
  dl.line(x0, y, x1 - 1.4F, y, 1.25F, col);
  dl.line(x1 - 4.2F, y - 2.8F, x1 - 0.7F, y, 1.25F, col);
  dl.line(x1 - 4.2F, y + 2.8F, x1 - 0.7F, y, 1.25F, col);
}

void draw_invocation_status(UiCtx& ctx, float cx, float cy, std::string_view status) {
  const Theme& th = ctx.theme;
  if (status == "done") {
    ctx.dl.icon(IconKind::check, cx, cy, 11.5F, th.green);
  } else if (status == "running") {
    ctx.request_frame(FrameDemand::ambient);
    const float spin = std::fmod(ctx.time_sec * 0.9F, 1.0F);
    ctx.dl.progress_ring(cx, cy, 4.8F, 0.25F + 0.55F * std::abs(std::sin(spin * 3.14159F)), 1.5F, th.line_strong, th.blue);
  } else if (status == "waiting") {
    ctx.dl.circle(cx, cy, 5.0F, th.amber_soft);
    ctx.dl.circle(cx, cy, 2.5F, th.amber);
  } else if (status == "error" || status == "denied") {
    ctx.dl.icon(IconKind::alert_circle, cx, cy, 12.0F, th.red);
  }
}

void draw_invocation_row(UiCtx& ctx,
                         ChatViewState& state,
                         const ChatMessage& msg,
                         Rect area,
                         bool animate_companions) {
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

  // Measure tight shrink-wrapped trigger width from exact left-to-right element widths, then center in column.
  float content_w = 0.0F;
  constexpr float kPeerAv = 16.0F;
  constexpr float kArrowW = 12.0F;
  const std::string_view kDotSep = " · ";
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
    primary_title = !msg.tool_name.empty()
                        ? msg.tool_name
                        : (msg.kind == ChatItemKind::routine_trigger
                               ? std::string{"Routine"}
                               : (msg.kind == ChatItemKind::agenda_turn ? std::string{"Workspace audit"}
                                                                        : std::string{"Tool"}));
    primary_w = ctx.atlas.measure_text(primary_title, type::label, FontStyle::medium);
    sp_w = ctx.atlas.measure_text(companion_profile(msg.speaker).name, type::label, FontStyle::regular);
    content_w = kInvocationLeadWidth + primary_w + dot_sep_w + 14.0F + 5.0F + sp_w;
  }

  const float trigger_w = std::min(area.w, std::ceil(content_w + tail_w));
  const float trigger_x = std::round(area.x + (area.w - trigger_w) * 0.5F);
  const Rect trigger_r{trigger_x, area.y, trigger_w, kInvocationTriggerH};
  const float hov =
      ctx.smooth(widget_id("chat.inv.hdr", msg_hash), ctx.is_hovered(trigger_r) ? 1.0F : 0.0F, 20.0F);

  // Frameless at rest: zero box, zero border; soft whisper pill highlight on hover or when expanded.
  if (expanded) {
    ctx.dl.pill(trigger_r, lerp_color(th.panel, th.hover, hov));
  } else if (hov > 0.005F) {
    ctx.dl.pill(trigger_r, th.hover.with_alpha(hov * (th.dark ? 0.85F : 0.90F)));
  }

  // Right-anchored quiet tail inside the centered shrink-wrapped trigger (exact match to tail_w)
  float right_x = trigger_r.x + trigger_r.w - kRightPad;
  ctx.dl.icon(expanded ? IconKind::chevron_down : IconKind::chevron_right,
              right_x - 4.0F,
              row_cy,
              9.5F,
              lerp_color(faint_text_color(th), th.subtext, expanded ? 1.0F : hov));
  right_x -= kChevronSlot;

  if (show_live_status) {
    draw_invocation_status(ctx, right_x - 6.0F, row_cy, msg.status);
    right_x -= status_slot;
  }

  if (show_ts && right_x - ts_w > trigger_r.x + 80.0F) {
    const Color ts_col = lerp_color(faint_text_color(th), th.muted, expanded ? 0.85F : hov);
    ctx.atlas.draw_text_baseline(
        ctx.dl, right_x - ts_w, baseline, msg.timestamp_label, type::meta, ts_col, FontStyle::regular);
    right_x -= ts_slot;
  }

  // Leading icon / mascot optically balanced with symmetric left/right padding inside the centered trigger
  const float lead_cx = trigger_r.x + 17.5F;
  const float content_limit_x = right_x + 0.5F;
  if (msg.kind == ChatItemKind::peer_message) {
    const auto& from_p = companion_profile(msg.peer_from);
    const auto& to_p = companion_profile(msg.peer_to);
    const float from_w = ctx.atlas.measure_text(from_p.name, type::label, FontStyle::medium);
    const Color name_col = lerp_color(th.subtext, th.text, 0.55F + 0.45F * std::max(hov, expanded ? 1.0F : 0.0F));

    draw_avatar_companion(ctx, lead_cx, row_cy, kPeerAv, msg.peer_from, CompanionMood::idle, animate_companions, 0.0F, false);
    float cx = trigger_r.x + kInvocationLeadWidth;
    if (cx < content_limit_x) {
      ctx.atlas.draw_text_baseline(
          ctx.dl, cx, baseline, from_p.name, type::label, name_col, FontStyle::medium, content_limit_x - cx, true);
      cx += from_w + 7.0F;
    }
    if (cx + kArrowW < content_limit_x) {
      draw_direction_arrow(ctx.dl, cx, row_cy, kArrowW, lerp_color(th.muted, th.accent, 0.45F + 0.55F * hov));
      cx += kArrowW + 7.0F;
    }
    if (cx + kPeerAv < content_limit_x) {
      draw_avatar_companion(
          ctx, cx + kPeerAv * 0.5F, row_cy, kPeerAv, msg.peer_to, CompanionMood::idle, animate_companions, 0.0F, false);
      cx += kPeerAv + 5.0F;
    }
    if (cx < content_limit_x) {
      ctx.atlas.draw_text_baseline(
          ctx.dl, cx, baseline, to_p.name, type::label, name_col, FontStyle::medium, content_limit_x - cx, true);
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
    ctx.atlas.draw_text_baseline(
        ctx.dl, tx, baseline, primary_title, type::label, title_col, FontStyle::medium, title_avail, true);
    tx += std::min(primary_w, title_avail);

    const auto& sp = companion_profile(msg.speaker);
    if (tx + dot_sep_w + 14.0F + 5.0F + sp_w <= content_limit_x + 1.0F) {
      ctx.atlas.draw_text_baseline(ctx.dl, tx, baseline, kDotSep, type::label, faint_text_color(th), FontStyle::regular);
      tx += dot_sep_w;
      draw_avatar_companion(ctx, tx + 7.0F, row_cy, 14.0F, msg.speaker, CompanionMood::idle, animate_companions, 0.0F, false);
      tx += 19.0F;
      ctx.atlas.draw_text_baseline(ctx.dl, tx, baseline, sp.name, type::label, th.muted, FontStyle::regular);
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

  // Centered detail card directly beneath the centered lightweight trigger
  const float detail_y = area.y + kInvocationTriggerH + 6.0F;
  const float detail_w = invocation_detail_width(area.w);
  const Rect card{std::round(area.x + (area.w - detail_w) * 0.5F),
                  detail_y,
                  detail_w,
                  std::max(40.0F, area.h - kInvocationTriggerH - 6.0F)};
  ctx.dl.rect(card, 10.0F, th.panel, th.line_soft, 1.0F);

  float ey = card.y + 12.0F;
  const float inner_w = std::max(80.0F, card.w - 28.0F);

  // Detail metadata strip: mono tool tag + status + route/telemetry + Copy action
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
  ctx.atlas.draw_text_centered_y(ctx.dl, tag_r.x + 6.0F, tag_r.y, tag_r.h, tag_label, type::meta, tag_fg, FontStyle::mono);

  float meta_x = tag_r.x + tag_r.w + 8.0F;
  if (!msg.status.empty()) {
    draw_invocation_status(ctx, meta_x + 5.0F, ey + 9.0F, msg.status);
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
      ctx.atlas.draw_text_centered_y(ctx.dl,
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
  const std::string copy_payload = !code_txt.empty() ? std::string{code_txt} : msg.text;
  if (!copy_payload.empty()) {
    draw_icon_button(
        ctx,
        Rect{card.x + card.w - 34.0F, ey - 1.0F, 20.0F, 20.0F},
        IconKind::copy,
        [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, copy_payload]() {
          trigger_copy(copy_cb, toast_cb, copy_payload, "Copied details");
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
    const auto tm = ctx.atlas.draw_wrapped(ctx.dl, card.x + 14.0F, ey, msg.text, type::ui, body_col, inner_w);
    ey += tm.height + 8.0F;
  }

  if (!code_txt.empty()) {
    const float out_h =
        std::min(ctx.atlas.measure_wrapped(code_txt, type::label, inner_w - 20.0F, FontStyle::mono).height, 200.0F) +
        16.0F;
    const Rect out_r{card.x + 14.0F, ey, inner_w, out_h};
    ctx.dl.rect(out_r, 8.0F, th.code_bg);
    ctx.push_clip(out_r.inset(8.0F, 6.0F));
    ctx.atlas.draw_wrapped(ctx.dl,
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

struct PendingHoverBar {
  const ChatMessage* msg{nullptr};
  Rect bubble{};
  float header_right_x{0.0F};
  float alpha{1.0F};
  std::uint64_t msg_hash{0ULL};
  bool can_regenerate{false};
};

[[nodiscard]] std::uint32_t count_layout_codepoints_in_range(const md::DocLayout& layout,
                                                             std::uint32_t begin,
                                                             std::uint32_t end) noexcept {
  if (end <= begin || layout.blocks.empty()) {
    return 0U;
  }
  std::uint32_t chars = 0U;
  for (std::size_t bi = layout.blocks.size(); bi > 0U; --bi) {
    const std::size_t idx = bi - 1U;
    const std::uint32_t b_start = layout.block_plain_offset[idx];
    const auto b_len = static_cast<std::uint32_t>(layout.blocks[idx]->plain.size());
    const std::uint32_t b_end = b_start + b_len;
    if (b_end <= begin) {
      break;
    }
    if (b_start < end && b_len > 0U) {
      const std::uint32_t s = std::max(begin, b_start) - b_start;
      const std::uint32_t e = std::min(end, b_end) - b_start;
      if (e > s) {
        chars += count_utf8_codepoints(std::string_view{layout.blocks[idx]->plain}.substr(s, e - s));
      }
    }
  }
  return chars > 0U ? chars : (end - begin);
}

[[nodiscard]] MessageRender& resolve_message_render(ChatViewState& state,
                                                    FontAtlas& atlas,
                                                    md::MarkdownCache& md_cache,
                                                    const md::MarkdownStyle& style,
                                                    const ChatMessage& msg,
                                                    float avail_w,
                                                    float time_sec,
                                                    std::uint64_t bridge_revision) {
  MessageRender& entry = state.msg_cache[msg.id];
  entry.doc_state.bind(widget_id(msg.id));
  const std::uint64_t sh = style.style_hash();

  const bool same_revision = (bridge_revision != 0ULL) && (entry.bridge_revision == bridge_revision);
  const bool fast_unchanged = entry.parsed && (entry.text_size == msg.text.size()) &&
                              (entry.was_streaming == msg.streaming) &&
                              (same_revision || (!msg.streaming && bridge_revision != 0ULL));
  std::uint64_t h = entry.text_hash;
  bool text_changed = !entry.parsed || (entry.text_size != msg.text.size()) || (entry.was_streaming != msg.streaming);
  if (!fast_unchanged) {
    h = md::fnv1a_64(msg.text);
    text_changed = text_changed || (entry.text_hash != h);
  }
  const bool layout_changed =
      text_changed || std::abs(entry.width - avail_w) > 0.5F || (entry.style_hash != sh) ||
      (entry.applied_epoch != entry.doc_state.epoch);

  if (text_changed) {
    if (msg.streaming) {
      // Incremental streaming parse isolated from global LRU cache.
      entry.doc = md::parse_appended(entry.doc, msg.text, md::ParseOptions{.streaming = true});
    } else if (entry.was_streaming) {
      entry.doc = md::parse_appended(entry.doc, msg.text, md::ParseOptions{.streaming = false});
    } else {
      entry.doc = md::parse(msg.text, md::ParseOptions{.streaming = false});
    }
    entry.parsed = true;
    entry.text_hash = h;
    entry.text_size = msg.text.size();
    entry.was_streaming = msg.streaming;
  }
  entry.bridge_revision = bridge_revision;

  if (layout_changed) {
    md::FontAtlasMeasurer measurer{atlas};
    entry.layout = md::layout_markdown(
        entry.doc, style, avail_w, measurer, md_cache.layout_cache(), entry.doc_state.layout_options());
    entry.width = avail_w;
    entry.style_hash = sh;
    entry.applied_epoch = entry.doc_state.epoch;
  }

  const std::uint32_t total_plain = entry.layout.total_plain_bytes;
  std::uint32_t delta_chars = 0U;
  if (entry.reveal.initialized() && total_plain > entry.reveal.known_bytes()) {
    delta_chars = count_layout_codepoints_in_range(entry.layout, entry.reveal.known_bytes(), total_plain);
  }
  entry.reveal.observe(total_plain, delta_chars, msg.streaming, msg.stopped, state.reduce_motion, time_sec);

  return entry;
}

[[nodiscard]] md::PaintOptions build_message_paint_options(IntentQueue& intents,
                                                           ChatViewState& state,
                                                           const ChatCallbacks& cbs,
                                                           MessageRender& cached,
                                                           const ChatMessage& msg,
                                                           float item_content_y,
                                                           float body_offset_in_item,
                                                           float time_sec,
                                                           StreamRevealStyle reveal_style,
                                                           bool busy) {
  auto on_jump = [&state, &cached, item_content_y, body_offset_in_item](std::string_view label) {
    for (std::size_t bi = 0U; bi < cached.layout.blocks.size(); ++bi) {
      if (cached.layout.blocks[bi]->footnote_label == label) {
        state.scroll.scroll_to(item_content_y + body_offset_in_item + cached.layout.block_y[bi] - 24.0F, false);
        break;
      }
    }
  };
  md::PaintOptions opts = cached.doc_state.paint_options(widget_id(msg.id), std::move(on_jump));
  opts.allow_send_actions = true;
  opts.on_send_prompt = [&intents, &state, busy](std::string_view prompt) {
    const std::string text = trim_copy(prompt);
    if (text.empty()) {
      return;
    }
    intents.push(SendMessageIntent{.text = text});
    if (!busy) {
      state.scroll.scroll_to_bottom(false);
    }
  };
  opts.on_prefill_prompt = [&state, on_focus = cbs.on_set_focus](std::string_view prompt) {
    state.composer.set_text(prompt);
    if (on_focus) {
      on_focus(kChatComposerFocusId);
    }
  };
  opts.on_open_file = [&intents](std::string_view path) {
    intents.push(OpenWorkspaceFileIntent{.rel_path = std::string{path}});
  };
  opts.on_focus_filter = [on_focus = cbs.on_set_focus, fid = cached.doc_state.filter_focus_id()](std::uint64_t target) {
    if (on_focus) {
      on_focus(target != 0ULL ? target : fid);
    }
  };
  if (!state.reduce_motion && cached.reveal.is_active(time_sec, reveal_style)) {
    opts.reveal = md::PaintReveal{
        .tracker = &cached.reveal,
        .style = reveal_style,
        .now_sec = time_sec,
    };
  }
  return opts;
}

void draw_streaming_caret(UiCtx& ctx, const md::DocLayout& layout, float origin_x, float origin_y) {
  if (!layout.blocks.empty()) {
    const auto& tail = *layout.blocks.back();
    if (tail.is_streaming_code ||
        std::ranges::any_of(tail.decor, [](const md::LaidDecor& d) {
          return d.kind == md::LaidDecor::Kind::math_shimmer;
        })) {
      return;
    }
  }

  const float pulse = 0.32F + 0.68F * std::abs(std::sin(ctx.time_sec * 4.5F));
  float cx = origin_x;
  float cy = origin_y;
  float ch = ctx.atlas.metrics(type::body, FontStyle::regular).line_height * 0.85F;

  for (std::size_t bi = layout.blocks.size(); bi > 0U; --bi) {
    const auto& blk = *layout.blocks[bi - 1U];
    bool saw_anchor = false;
    for (std::size_t ri = blk.runs.size(); ri > 0U; --ri) {
      const auto& r = blk.runs[ri - 1U];
      if (r.role == md::RunRole::diagram_anchor || r.role == md::RunRole::math_anchor) {
        saw_anchor = true;
        continue;
      }
      if (r.selectable) {
        cx = origin_x + r.box.x + r.box.w + 2.0F;
        cy = origin_y + layout.block_y[bi - 1U] + r.box.y + 1.0F;
        ch = std::max(12.0F, r.box.h - 2.0F);
        ctx.dl.rect(Rect{cx, cy, 2.0F, ch}, 1.0F, ctx.theme.accent.with_alpha(pulse));
        return;
      }
    }
    if (saw_anchor && bi == layout.blocks.size()) {
      return;
    }
  }
  ctx.dl.rect(Rect{cx, cy + 2.0F, 2.0F, ch}, 1.0F, ctx.theme.accent.with_alpha(pulse));
}

[[nodiscard]] MeasuredItem measure_timeline_item(FontAtlas& atlas,
                                                 MotionStore* motion,
                                                 md::MarkdownCache& md_cache,
                                                 const md::MarkdownStyle& agent_md_style,
                                                 const md::MarkdownStyle& user_md_style,
                                                 const ChatMessage& msg,
                                                 ChatViewState& state,
                                                 float col_w,
                                                 float time_sec,
                                                 MessageDetails message_details,
                                                 std::uint64_t bridge_revision) {
  MeasuredItem item{};
  item.msg = &msg;
  item.date_h = msg.date_group.empty() ? 0.0F : 32.0F;

  if (msg.kind == ChatItemKind::message && msg.is_user) {
    const float max_bubble_w = std::clamp(col_w - 110.0F, 160.0F, 520.0F);
    constexpr float kPadX = 16.0F;
    constexpr float kPadTop = 11.0F;
    constexpr float kPadBottom = 9.0F;
    if (!msg.quoted_text.empty()) {
      item.quote = measure_quote_card(atlas, msg.quoted_sender, msg.quoted_text, max_bubble_w - kPadX * 2.0F);
    }
    MessageRender& cached = resolve_message_render(
        state, atlas, md_cache, user_md_style, msg, max_bubble_w - kPadX * 2.0F, time_sec, bridge_revision);
    item.cached_md = &cached;
    const float attach_h = msg.attachments.empty() ? 0.0F : 26.0F;
    const float inner_w = std::max({cached.layout.width, item.quote.width, msg.attachments.empty() ? 0.0F : 180.0F});
    item.bubble_w = std::clamp(inner_w + kPadX * 2.0F, 72.0F, max_bubble_w);
    const float body_h = std::max(cached.layout.height, 18.0F);
    item.bubble_h =
        kPadTop + kPadBottom + attach_h + (item.quote.height > 0.0F ? item.quote.height + 8.0F : 0.0F) + body_h;
    const float reply_h = msg.reply_count > 0U ? 20.0F : 0.0F;
    item.content_h = item.bubble_h + reply_h + 14.0F;
    return item;
  }

  if (msg.kind == ChatItemKind::message) {
    const float max_body_w = std::clamp(col_w - 48.0F, 180.0F, 660.0F);
    if (!msg.quoted_text.empty()) {
      item.quote = measure_quote_card(atlas, msg.quoted_sender, msg.quoted_text, max_body_w);
    }
    MessageRender& cached = resolve_message_render(
        state, atlas, md_cache, agent_md_style, msg, max_body_w, time_sec, bridge_revision);
    item.cached_md = &cached;
    const float inner_w = std::max(cached.layout.width, item.quote.width);
    item.bubble_w = std::clamp(inner_w, 120.0F, max_body_w);
    const float body_h = std::max(cached.layout.height, 18.0F);
    const float raw_body_h = (item.quote.height > 0.0F ? item.quote.height + 10.0F : 0.0F) + body_h;
    if (msg.streaming && motion != nullptr && !state.reduce_motion) {
      const std::uint64_t stream_h_id = widget_id("chat.stream.h", widget_id(msg.id));
      const std::optional<float> current = motion->peek_spring(stream_h_id);
      if (current.has_value() && raw_body_h - *current > 48.0F) {
        motion->snap_spring(stream_h_id, raw_body_h);
        item.bubble_h = raw_body_h;
        item.stream_snapped = true;
      } else {
        item.bubble_h = motion->spring(stream_h_id, raw_body_h, kSpringCrisp, true);
      }
    } else {
      item.bubble_h = raw_body_h;
    }
    const bool inline_hover_telemetry = (message_details != MessageDetails::always) && !msg.reactions.empty();
    const float telemetry_h =
        (msg.ctx_used_tokens > 0U && !inline_hover_telemetry) ? (message_details == MessageDetails::always ? 18.0F : 14.0F) : 0.0F;
    const float reactions_h = msg.reactions.empty() ? 0.0F : 30.0F;
    item.content_h = 24.0F + item.bubble_h + telemetry_h + reactions_h + 18.0F;
    return item;
  }

  if (msg.kind == ChatItemKind::parallel_run && msg.parallel_run.has_value()) {
    item.card_w = std::min(col_w, 660.0F);
    item.card_h = kTeamStripHeight;
    item.content_h = item.card_h + 12.0F;
    return item;
  }

  // Unified lightweight timeline invocations: peer_message (A -> B), routine_trigger, agenda_turn, tool_trace
  const bool expanded = state.expanded_exchanges.contains(msg.id);
  item.card_w = col_w;
  item.card_h = measure_invocation_height(atlas, msg, item.card_w, expanded);
  item.content_h = item.card_h + 10.0F;
  return item;
}

void draw_compact_team_run_strip(UiCtx& ctx,
                                 const ParallelRunView& pr,
                                 Rect card,
                                 const ChatCallbacks& cbs) {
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

  // Left icon badge
  const Rect icon_box{card.x + 12.0F, card.center_y() - 15.0F, 30.0F, 30.0F};
  const Color icon_bg = is_waiting ? th.amber_soft : (is_live ? th.blue_soft : (is_done ? th.green_soft : th.fill(1.0F)));
  const Color icon_fg = is_waiting ? th.amber : (is_live ? th.blue : (is_done ? th.green : th.subtext));
  ctx.dl.rect(icon_box, 8.0F, icon_bg);
  ctx.dl.icon(IconKind::git_branch, icon_box.center_x(), icon_box.center_y(), 14.5F, icon_fg, 1.50F);

  // Right-side "Inspect ›" pill
  constexpr std::string_view kInspectLbl = "Inspect";
  const float insp_tw = ctx.atlas.measure_text(kInspectLbl, type::meta, FontStyle::semibold);
  const float insp_w = std::ceil(insp_tw + 26.0F);
  const Rect insp_pill{card.right() - 12.0F - insp_w, card.center_y() - 12.0F, insp_w, 24.0F};
  ctx.dl.pill(insp_pill, lerp_color(th.surface, th.accent_soft, hov_t));
  const Color insp_fg = lerp_color(th.subtext, th.accent, hov_t);
  ctx.atlas.draw_text_centered_y(
      ctx.dl, insp_pill.x + 10.0F, insp_pill.y, insp_pill.h, kInspectLbl, type::meta, insp_fg, FontStyle::semibold);
  ctx.dl.icon(IconKind::chevron_right, insp_pill.right() - 9.0F, insp_pill.center_y(), 9.5F, insp_fg);

  // Cleanly spaced combinatorial specialist mini-mascots (zero face-slicing overlaps)
  std::vector<std::pair<MascotAppearance, std::uint32_t>> mini_mascots;
  if (!pr.members.empty()) {
    for (std::size_t i = 0U; i < pr.members.size() && mini_mascots.size() < 4U; ++i) {
      mini_mascots.emplace_back(pr.members[i].appearance, static_cast<std::uint32_t>(widget_id(pr.members[i].name)));
    }
  } else {
    for (std::size_t i = 0U; i < pr.branches.size() && mini_mascots.size() < 4U; ++i) {
      mini_mascots.emplace_back(pr.branches[i].appearance,
                                static_cast<std::uint32_t>(widget_id(pr.branches[i].id.empty() ? pr.branches[i].title
                                                                                               : pr.branches[i].id)));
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
                    cbs.animate_companions && is_live,
                    0.0F,
                    0.35F * hov_t,
                    mini_mascots[i].second);
      }
      if (is_live && cbs.animate_companions) {
        ctx.request_frame(FrameDemand::ambient);
      }
      right_limit -= cluster_w + 12.0F;
    }
  }

  // Title + concise subtitle
  const float tx = icon_box.right() + 12.0F;
  const float tw = std::max(40.0F, right_limit - tx);
  const std::string_view title = pr.title.empty() ? std::string_view{"Agent team"} : std::string_view{pr.title};
  ctx.atlas.draw_text_centered_y(
      ctx.dl, tx, card.y + 8.0F, 20.0F, title, type::ui, th.text, FontStyle::semibold, tw, true);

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
  ctx.atlas.draw_text_centered_y(
      ctx.dl, tx, card.y + 29.0F, 18.0F, sub, type::meta, sub_col, is_waiting || is_live ? FontStyle::medium : FontStyle::regular, tw, true);

  ctx.add_hit(
      card,
      [cb = cbs.on_inspect_team_run, id = pr.id]() {
        if (cb) {
          cb(id);
        }
      },
      CursorKind::pointer);
}

void draw_floating_hover_bar(UiCtx& ctx,
                             IntentQueue& intents,
                             const AgentSnapshot& snap,
                             ChatViewState& state,
                             const ChatCallbacks& cbs,
                             const PendingHoverBar& bar,
                             float min_y) {
  if (bar.alpha <= 0.01F) {
    return;
  }
  const Theme& th = ctx.theme;
  const ChatMessage& msg = *bar.msg;
  const bool interactive = (bar.alpha > 0.35F);
  constexpr float kBtn = 24.0F;
  constexpr float kGap = 3.0F;
  constexpr float kPadX = 6.0F;
  constexpr float kDividerW = 9.0F;
  constexpr float kBarH = 28.0F;
  const int action_count = bar.can_regenerate ? 4 : 3;
  const float bar_w =
      kPadX * 2.0F + kBtn * static_cast<float>(3 + action_count) + kGap * static_cast<float>(1 + action_count) + kDividerW;
  const float max_bx = std::max(bar.bubble.x + 8.0F, bar.bubble.x + bar.bubble.w - bar_w - 8.0F);
  const float preferred_bx = std::max(bar.bubble.x + 8.0F, bar.header_right_x + 10.0F);
  const float bx = std::clamp(preferred_bx, bar.bubble.x + 8.0F, max_bx);
  const float by = std::max(bar.bubble.y - 26.0F, min_y) + (1.0F - bar.alpha) * 3.0F;
  const Rect pill{bx, by, bar_w, kBarH};

  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * bar.alpha);

  draw_elevated_surface(ctx, pill, kBarH * 0.5F, ElevationTier::popover);

  auto is_reacted = [&msg](std::string_view key) -> bool {
    for (const auto& rx : msg.reactions) {
      if (rx.key == key && rx.user_reacted) {
        return true;
      }
    }
    return false;
  };

  float x = pill.x + kPadX;
  const float y = pill.y + (kBarH - kBtn) * 0.5F;

  const std::array<std::pair<std::string_view, std::string_view>, 3> quick_rx{{
      {"thumbs_up", "Thumbs up"},
      {"heart", "Love"},
      {"sparkles", "Insightful"},
  }};
  for (std::size_t ri = 0U; ri < quick_rx.size(); ++ri) {
    const auto& [key, tip] = quick_rx[ri];
    const Rect r{x, y, kBtn, kBtn};
    const bool active = is_reacted(key);
    const bool hovered = interactive && ctx.is_hovered(r);
    const float rx_hov =
        ctx.smooth(widget_id("chat.hbar.rx", hash_mix(bar.msg_hash, ri)), hovered ? 1.0F : 0.0F, 18.0F);
    const ReactionVisual rv = reaction_visual(th, key);
    if (active) {
      const Color act_bg = lerp_color(rv.soft_bg, rv.accent, (th.dark ? 0.14F : 0.08F) * rx_hov);
      ctx.dl.rect(r, 12.0F, act_bg);
    } else if (rx_hov > 0.005F) {
      ctx.dl.rect(r, 12.0F, th.hover.with_alpha(rx_hov));
    }
    const Color icon_col = active ? rv.accent : lerp_color(th.subtext, rv.accent, rx_hov);
    ctx.dl.icon(rv.icon, r.center_x(), r.center_y(), 13.5F, icon_col, 0.0F, active);
    if (hovered) {
      ctx.set_tooltip(r, std::string{tip});
    }
    if (interactive) {
      ctx.add_hit(
          r,
          [&intents, id = msg.id, k = std::string{key}]() {
            intents.push(ToggleReactionIntent{.message_id = id, .reaction_key = k});
          },
          CursorKind::pointer);
    }
    x += kBtn + kGap;
  }

  x += kDividerW - kGap;

  // Reply (quote-reply)
  const Rect reply_r{x, y, kBtn, kBtn};
  const std::string sender_name = speaker_display_name(snap, msg.speaker);
  const std::string snippet = collapse_preview_line(msg.text, 130U);
  if (interactive) {
    draw_icon_button(
        ctx,
        reply_r,
        IconKind::reply,
        [&state, on_focus = cbs.on_set_focus, sender_name, snippet]() {
          state.replying_to_sender = sender_name;
          state.replying_to_text = snippet;
          if (on_focus) {
            on_focus(kChatComposerFocusId);
          }
        },
        "Quote reply",
        false,
        13.0F,
        12.0F,
        widget_id("chat.hbar.reply", bar.msg_hash));
  } else {
    ctx.dl.icon(IconKind::reply, reply_r.center_x(), reply_r.center_y(), 13.0F, th.subtext);
  }
  x += kBtn + kGap;

  // Save to long-term Memory
  const Rect mem_r{x, y, kBtn, kBtn};
  const bool already_saved = state.saved_memory_msgs.contains(msg.id);
  if (interactive) {
    draw_icon_button(
        ctx,
        mem_r,
        IconKind::bookmark,
        [&intents, &state, msg_id = msg.id, sender_name, snippet, text = msg.text]() {
          const std::string title =
              snippet.empty() ? std::format("Note from {}", sender_name) : collapse_preview_line(snippet, 48U);
          intents.push(AddMemoryNoteIntent{
              .title = title,
              .body = text,
              .scope = "personal",
              .toast_message = "Saved to Memory",
          });
          state.saved_memory_msgs.insert(msg_id);
        },
        already_saved ? "Saved to Memory" : "Save to Memory",
        already_saved,
        12.5F,
        12.0F,
        widget_id("chat.hbar.mem", bar.msg_hash));
  } else {
    ctx.dl.icon(IconKind::bookmark, mem_r.center_x(), mem_r.center_y(), 12.5F, already_saved ? th.accent : th.subtext, 0.0F, already_saved);
  }
  x += kBtn + kGap;

  if (bar.can_regenerate) {
    const Rect regen_r{x, y, kBtn, kBtn};
    if (interactive) {
      draw_icon_button(
          ctx,
          regen_r,
          IconKind::rotate_ccw,
          [&intents]() { intents.push(RegenerateResponseIntent{}); },
          "Regenerate response",
          false,
          12.5F,
          12.0F,
          widget_id("chat.hbar.regen", bar.msg_hash));
    } else {
      ctx.dl.icon(IconKind::rotate_ccw, regen_r.center_x(), regen_r.center_y(), 12.5F, th.subtext);
    }
    x += kBtn + kGap;
  }

  // Copy full markdown
  const Rect copy_r{x, y, kBtn, kBtn};
  if (interactive) {
    draw_icon_button(
        ctx,
        copy_r,
        IconKind::copy,
        [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, text = msg.text]() {
          trigger_copy(copy_cb, toast_cb, text, "Copied message");
        },
        "Copy Markdown",
        false,
        13.0F,
        12.0F,
        widget_id("chat.hbar.copy", bar.msg_hash));
  } else {
    ctx.dl.icon(IconKind::copy, copy_r.center_x(), copy_r.center_y(), 13.0F, th.subtext);
  }

  ctx.dl.set_opacity(prev_opacity);
}

void draw_empty_timeline_state(UiCtx& ctx,
                               const AgentSnapshot& snap,
                               const ConversationSummary* active_conv,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect timeline_rect,
                               bool is_search_empty) {
  const Theme& th = ctx.theme;
  const float cx = timeline_rect.center_x();
  const float cy = timeline_rect.y + std::clamp(timeline_rect.h * 0.42F, 120.0F, 260.0F);

  if (is_search_empty) {
    ctx.dl.icon(IconKind::search, cx, cy - 22.0F, 24.0F, th.muted);
    const std::string_view title = "No matches";
    const float tw = ctx.atlas.measure_text(title, type::body, FontStyle::medium);
    ctx.atlas.draw_text(ctx.dl, cx - tw * 0.5F, cy + 2.0F, title, type::body, th.subtext, FontStyle::medium);
    draw_button(ctx, Rect{cx - 44.0F, cy + 30.0F, 88.0F, 28.0F}, "Clear", ButtonVariant::secondary, [&state]() {
      state.search_editor.clear();
    });
    return;
  }

  const CompanionId cid = (active_conv != nullptr && active_conv->avatar_companion.has_value())
                              ? *active_conv->avatar_companion
                              : snap.lead_companion;
  const MascotAppearance app = speaker_appearance(snap, cid);
  const std::string display_name = speaker_display_name(snap, cid);
  const auto& prof = companion_profile(app.shape);
  const std::size_t idx = companion_slot(app.shape);
  const float bounce = idx < state.pet_bounces.size() ? state.pet_bounces[idx] : 0.0F;
  const float max_pill_row_w = std::min(760.0F, std::max(220.0F, timeline_rect.w - 48.0F));
  const float top_y = std::max(timeline_rect.y + 28.0F, timeline_rect.y + timeline_rect.h * 0.42F - 96.0F);

  const Color halo_accent = appearance_accent(app);
  ctx.dl.circle(cx, top_y + 28.0F, 36.0F, halo_accent.with_alpha(th.dark ? 0.14F : 0.10F));
  draw_avatar_mascot(ctx,
                     cx,
                     top_y + 28.0F,
                     54.0F,
                     app,
                     snap.active_mood,
                     cbs.animate_companions,
                     bounce,
                     false);

  const std::string heading = std::format("Ask {} anything.", display_name);
  const float head_w = ctx.atlas.measure_text(heading, type::display, FontStyle::semibold);
  ctx.atlas.draw_text(ctx.dl,
                      cx - std::min(head_w, max_pill_row_w) * 0.5F,
                      top_y + 72.0F,
                      heading,
                      type::display,
                      th.text,
                      FontStyle::semibold);

  const float max_greet_w = std::min(460.0F, max_pill_row_w);
  const auto gm = ctx.atlas.measure_wrapped(prof.greeting, type::ui, max_greet_w, FontStyle::regular);
  ctx.atlas.draw_wrapped(ctx.dl,
                         cx - std::min(gm.width, max_greet_w) * 0.5F,
                         top_y + 106.0F,
                         prof.greeting,
                         type::ui,
                         th.muted,
                         max_greet_w,
                         FontStyle::regular);

  // Grove-style centered horizontal suggestion pills wrapping cleanly across rows.
  constexpr float kPillH = 34.0F;
  constexpr float kPillGapX = 8.0F;
  constexpr float kPillGapY = 8.0F;
  std::vector<float> pill_ws;
  pill_ws.reserve(kChatQuickPrompts.size());
  for (const auto& qp : kChatQuickPrompts) {
    const float lw = ctx.atlas.measure_text(qp.title, type::label, FontStyle::medium);
    pill_ws.push_back(std::min(max_pill_row_w, std::ceil(12.0F + 14.0F + 7.0F + lw + 14.0F)));
  }

  std::vector<std::vector<std::size_t>> rows;
  rows.emplace_back();
  float cur_w = 0.0F;
  for (std::size_t i = 0U; i < pill_ws.size(); ++i) {
    const float add_w = rows.back().empty() ? pill_ws[i] : (kPillGapX + pill_ws[i]);
    if (!rows.back().empty() && cur_w + add_w > max_pill_row_w) {
      rows.emplace_back();
      cur_w = 0.0F;
    }
    rows.back().push_back(i);
    cur_w += (rows.back().size() == 1U) ? pill_ws[i] : (kPillGapX + pill_ws[i]);
  }

  float py = top_y + 116.0F + gm.height + 16.0F;
  for (const auto& row_indices : rows) {
    float row_w = 0.0F;
    for (std::size_t j = 0U; j < row_indices.size(); ++j) {
      row_w += pill_ws[row_indices[j]] + (j > 0U ? kPillGapX : 0.0F);
    }
    float px = std::round(cx - row_w * 0.5F);
    for (const std::size_t qi : row_indices) {
      const auto& qp = kChatQuickPrompts[qi];
      const Rect r{px, py, pill_ws[qi], kPillH};
      const bool hov = ctx.is_hovered(r);
      const float hov_t = ctx.smooth(widget_id("chat.empty.pill", qi), hov ? 1.0F : 0.0F, 20.0F);
      const Color bg = lerp_color(th.dark ? th.panel : th.surface, th.hover, hov_t);
      const Color border = lerp_color(th.line, th.line_strong, hov_t);
      ctx.dl.pill(r, bg, border, 1.0F);
      ctx.dl.icon(qp.icon, r.x + 19.0F, r.center_y(), 13.0F, lerp_color(th.muted, th.text, hov_t));
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     r.x + 33.0F,
                                     r.y,
                                     r.h,
                                     qp.title,
                                     type::label,
                                     lerp_color(th.subtext, th.text, hov_t),
                                     FontStyle::medium,
                                     std::max(24.0F, r.w - 45.0F),
                                     true);
      ctx.add_hit(
          r,
          [&state, on_focus = cbs.on_set_focus, prompt = std::string{qp.prompt}]() {
            state.composer.set_text(prompt);
            if (on_focus) {
              on_focus(kChatComposerFocusId);
            }
          },
          CursorKind::pointer);
      px += r.w + kPillGapX;
    }
    py += kPillH + kPillGapY;
  }
}

}  // namespace

void converge_chat_reveals(ChatViewState& state) noexcept {
  for (auto& [_, entry] : state.msg_cache) {
    entry.reveal.converge();
  }
}

void detach_chat_reveals(ChatViewState& state) noexcept {
  for (auto& [_, entry] : state.msg_cache) {
    entry.reveal.detach();
  }
}

TextEditor* ChatViewState::active_filter_editor(std::uint64_t focus_id) noexcept {
  if (focus_id == 0ULL) {
    return nullptr;
  }
  for (auto& [_, entry] : msg_cache) {
    if (TextEditor* ed = entry.doc_state.active_filter_editor(focus_id); ed != nullptr) {
      return ed;
    }
  }
  return nullptr;
}

TextEditor* active_editor(ChatViewState& state, std::uint64_t focus_id) noexcept {
  if (focus_id == kChatComposerFocusId) {
    return &state.composer;
  }
  if (state.search_open && focus_id == kChatSearchFocusId) {
    return &state.search_editor;
  }
  if (state.quick_prompt_menu_open && state.quick_menu_tab == 1 && focus_id == kChatAttachSearchFocusId) {
    return &state.attach_search_editor;
  }
  return state.active_filter_editor(focus_id);
}

std::optional<SendMessageIntent> take_chat_composer_submission(ChatViewState& state, bool busy) {
  static_cast<void>(busy);
  const std::string trimmed = trim_copy(state.composer.text());
  if (trimmed.empty()) {
    return std::nullopt;
  }
  SendMessageIntent intent{
      .text = trimmed,
      .quoted_sender = state.replying_to_sender,
      .quoted_text = state.replying_to_text,
      .attached_files = state.attached_files,
  };
  state.composer.clear();
  state.replying_to_sender.clear();
  state.replying_to_text.clear();
  state.attached_files.clear();
  state.quick_prompt_menu_open = false;
  state.model_menu_open = false;
  state.scroll.scroll_to_bottom(false);
  return intent;
}

void render_chat_view(UiCtx& ctx,
                      IntentQueue& intents,
                      const AgentSnapshot& snap,
                      Rect area,
                      ChatViewState& state,
                      md::MarkdownCache& md_cache,
                      const ChatCallbacks& cbs) {
  if (area.w <= 40.0F || area.h <= 80.0F) {
    return;
  }

  const Theme& th = ctx.theme;
  state.inspector_open = cbs.inspector_open;

  // Decay playful mascot click bounces smoothly.
  for (float& b : state.pet_bounces) {
    if (b > 0.0F) {
      b = std::max(0.0F, b - ctx.dt_sec * 1.8F);
    }
  }

  // Preserve per-conversation drafts and scroll offsets cleanly when switching rooms.
  const bool conv_switched = (state.last_conversation_id != snap.active_conversation_id);
  std::optional<SavedScrollPos> restore_scroll{};
  if (conv_switched) {
    if (!state.last_conversation_id.empty()) {
      const bool has_draft = !state.composer.empty() || !state.attached_files.empty() ||
                             !state.replying_to_text.empty() || !state.replying_to_sender.empty();
      if (has_draft) {
        state.drafts[state.last_conversation_id] = ConversationDraft{
            .text = std::string{state.composer.text()},
            .attached_files = state.attached_files,
            .replying_to_sender = state.replying_to_sender,
            .replying_to_text = state.replying_to_text,
        };
      } else {
        state.drafts.erase(state.last_conversation_id);
      }
      state.saved_scrolls[state.last_conversation_id] = SavedScrollPos{
          .scroll_y = state.scroll.scroll_y,
          .pinned_to_bottom = state.scroll.pinned_to_bottom,
      };
    }

    state.last_conversation_id = snap.active_conversation_id;
    state.msg_cache.clear();
    state.quick_prompt_menu_open = false;
    state.model_menu_open = false;
    state.approval_preview_expanded = false;

    if (const auto dit = state.drafts.find(snap.active_conversation_id); dit != state.drafts.end()) {
      state.composer.set_text(dit->second.text, true);
      state.attached_files = dit->second.attached_files;
      state.replying_to_sender = dit->second.replying_to_sender;
      state.replying_to_text = dit->second.replying_to_text;
    } else {
      state.composer.clear();
      state.attached_files.clear();
      state.replying_to_sender.clear();
      state.replying_to_text.clear();
    }

    if (const auto sit = state.saved_scrolls.find(snap.active_conversation_id); sit != state.saved_scrolls.end()) {
      restore_scroll = sit->second;
    } else {
      state.scroll.scroll_to_bottom(true);
    }
  }

  // Drawn on top of the rounded `theme.surface` sheet provided by the shell.

  const ConversationSummary* active_conv = find_active_conversation(snap);
  const std::string active_title =
      (active_conv != nullptr && !active_conv->title.empty()) ? active_conv->title : "Orangutan Desktop";
  const std::string active_subtitle = [&]() -> std::string {
    if (active_conv != nullptr && !active_conv->subtitle.empty()) {
      return active_conv->subtitle;
    }
    if (active_conv != nullptr && !active_conv->members.empty()) {
      return std::format("{} members", active_conv->members.size());
    }
    return std::string{companion_profile(snap.lead_companion).role_title};
  }();

  const float side_margin = std::clamp(area.w * 0.045F, 12.0F, 24.0F);
  const float avail_col_w = std::min(kMaxTimelineWidth, std::max(240.0F, area.w - side_margin * 2.0F));
  // Lock Markdown measure to the settled target pane width during sidebar/inspector glides so text never re-wraps
  // across intermediate frames; always clamp within the visible pane so nothing overflows.
  const float stable_w = [&]() noexcept -> float {
    if (cbs.stable_chat_w <= 1.0F) {
      return avail_col_w;
    }
    const float stable_margin = std::clamp(cbs.stable_chat_w * 0.045F, 12.0F, 24.0F);
    const float target_col_w = std::min(kMaxTimelineWidth, std::max(240.0F, cbs.stable_chat_w - stable_margin * 2.0F));
    return std::min(avail_col_w, target_col_w);
  }();
  const float col_max_w = std::round(stable_w);
  const float target_col_x = area.x + (area.w - col_max_w) * 0.5F;
  constexpr std::uint64_t kChatColXId = widget_id("chat.col_x");
  if (conv_switched) {
    state.scroll_anchor_id.clear();
    if (ctx.motion != nullptr) {
      ctx.motion->snap_spring(kChatColXId, target_col_x);
    }
  }
  const float raw_col_x = ctx.spring_px(kChatColXId, target_col_x, kSpringResize, true);
  const float min_col_x = area.x + side_margin;
  const float max_col_x = std::max(min_col_x, area.x + area.w - side_margin - col_max_w);
  const float col_x = std::round(std::clamp(raw_col_x, min_col_x, max_col_x));
  const bool col_resized = (state.last_col_w > 0.5F && std::abs(col_max_w - state.last_col_w) > 0.5F);
  state.last_col_w = col_max_w;

  // -------------------------------------------------------------------------
  // 1. Measure Bottom Pinned Stack (Composer + optional Quote Bar + Approval)
  // -------------------------------------------------------------------------
  const ChatBottomLayout bottom_layout = measure_chat_bottom_stack(ctx, snap, state, area, col_x, col_max_w);
  const float timeline_top = area.y + kHeaderBarHeight + (state.search_open ? kSearchStripHeight : 0.0F);
  const Rect timeline_rect{area.x, timeline_top, area.w, std::max(60.0F, bottom_layout.bottom_stack_top - timeline_top - 8.0F)};
  ctx.register_scroll_region(timeline_rect, &state.scroll);

  for (const auto& msg : snap.messages) {
    if (msg.streaming) {
      ctx.request_frame(FrameDemand::active);
    }
  }
  if (snap.busy) {
    ctx.request_frame(FrameDemand::ambient);
  }

  // -------------------------------------------------------------------------
  // 2. Filter & Measure Timeline Items (exact bounds before first draw!)
  // -------------------------------------------------------------------------
  const std::int64_t now_ms = chat_now_epoch_ms();
  const std::string search_query = state.search_open ? trim_copy(state.search_editor.text()) : std::string{};
  auto agent_md_style = md::MarkdownStyle::for_agent(th);
  agent_md_style.code_line_numbers = cbs.code_line_numbers;
  agent_md_style.collapse_long_code = cbs.collapse_long_code;
  const auto user_md_style = md::MarkdownStyle::for_user_bubble(th);

  std::vector<MeasuredItem> items;
  items.reserve(snap.messages.size());
  constexpr float kTopContentPad = 20.0F;
  const float bottom_content_pad = bottom_layout.show_waiting_pill ? 48.0F : 16.0F;
  float cursor_y = kTopContentPad;

  for (const auto& msg : snap.messages) {
    if (!matches_search(snap, msg, search_query)) {
      continue;
    }
    if (!items.empty() && msg.date_group.empty() && is_compact_invocation(items.back().msg->kind) &&
        is_compact_invocation(msg.kind) && !state.expanded_exchanges.contains(items.back().msg->id)) {
      // Tighten consecutive collapsed lightweight invocations into a calm 32px vertical rhythm.
      cursor_y -= 6.0F;
      items.back().content_h -= 6.0F;
    }
    MeasuredItem m = measure_timeline_item(ctx.atlas,
                                           ctx.motion,
                                           md_cache,
                                           agent_md_style,
                                           user_md_style,
                                           msg,
                                           state,
                                           col_max_w,
                                           ctx.time_sec,
                                           cbs.message_details,
                                           cbs.bridge_revision);
    cursor_y += m.date_h;
    m.content_y = cursor_y;
    cursor_y += m.content_h;
    items.push_back(std::move(m));
  }

  const float total_content_h = cursor_y + bottom_content_pad;
  state.scroll.set_bounds(total_content_h, timeline_rect.h);
  if (restore_scroll.has_value()) {
    if (restore_scroll->pinned_to_bottom) {
      state.scroll.scroll_to_bottom(true);
    } else {
      state.scroll.pinned_to_bottom = false;
      state.scroll.scroll_to(restore_scroll->scroll_y, true);
    }
  }
  const bool any_stream_snapped =
      std::ranges::any_of(items, [](const MeasuredItem& it) noexcept { return it.stream_snapped; });
  if (any_stream_snapped && state.scroll.pinned_to_bottom) {
    state.scroll.scroll_to_bottom(true);
  }
  if (col_resized) {
    if (state.scroll.pinned_to_bottom) {
      state.scroll.scroll_to_bottom(true);
    } else if (!state.scroll_anchor_id.empty()) {
      // Browser-style scroll anchoring: lock the exact visible message at its previous screen Y so reflow above never jumps.
      for (const auto& it : items) {
        if (it.msg->id == state.scroll_anchor_id) {
          const float desired_y = state.scroll_anchor_by_ratio
                                      ? (it.content_y + state.scroll_anchor_ratio * it.content_h)
                                      : (it.content_y - state.scroll_anchor_rel_y);
          state.scroll.scroll_to(desired_y, true);
          break;
        }
      }
    }
  }
  state.scroll.step(ctx.dt_sec);

  // Capture the scroll anchor for future resizes: prefer the first message whose top lies inside the viewport;
  // fall back to proportional offset when a single tall message fills the entire viewport.
  state.scroll_anchor_id.clear();
  state.scroll_anchor_by_ratio = false;
  if (!items.empty()) {
    const float sy = state.scroll.scroll_y;
    const float sy_end = sy + timeline_rect.h;
    const MeasuredItem* top_in_view = nullptr;
    const MeasuredItem* spanning = nullptr;
    for (const auto& it : items) {
      if (it.content_y >= sy - 4.0F && it.content_y <= sy_end) {
        top_in_view = &it;
        break;
      }
      if (spanning == nullptr && it.content_y + it.content_h > sy + 8.0F) {
        spanning = &it;
      }
    }
    if (top_in_view != nullptr) {
      state.scroll_anchor_id = top_in_view->msg->id;
      state.scroll_anchor_rel_y = top_in_view->content_y - sy;
      state.scroll_anchor_by_ratio = false;
    } else if (spanning != nullptr && spanning->content_h > 1.0F) {
      state.scroll_anchor_id = spanning->msg->id;
      state.scroll_anchor_ratio = std::clamp((sy - spanning->content_y) / spanning->content_h, 0.0F, 1.0F);
      state.scroll_anchor_by_ratio = true;
    }
  }

  // -------------------------------------------------------------------------
  // 3. Render Clipped Scrollable Timeline
  // -------------------------------------------------------------------------
  std::vector<PendingHoverBar> pending_hover_bars{};
  const float min_hover_bar_y = timeline_rect.y + 8.0F;

  ctx.push_clip(timeline_rect);

  if (items.empty()) {
    draw_empty_timeline_state(ctx, snap, active_conv, state, cbs, timeline_rect, !search_query.empty());
  } else {
    const float vis_top = timeline_rect.y - 44.0F;
    const float vis_bot = timeline_rect.y + timeline_rect.h + 44.0F;

    for (const auto& item : items) {
      const ChatMessage& msg = *item.msg;
      const float screen_y = timeline_rect.y + item.content_y - state.scroll.scroll_y;
      const float date_y = screen_y - item.date_h;
      if (screen_y + item.content_h < vis_top || date_y > vis_bot) {
        continue;
      }

      // Optional centered Date / Time Pill (borderless tonal, zero flanking rules)
      if (item.date_h > 0.0F) {
        const float max_lbl_w = std::max(40.0F, col_max_w - 48.0F);
        const float tw = std::min(ctx.atlas.measure_text(msg.date_group, type::meta, FontStyle::medium), max_lbl_w);
        const float pill_w = tw + 18.0F;
        constexpr float kPillH = 20.0F;
        const Rect date_pill{
            std::round(col_x + (col_max_w - pill_w) * 0.5F),
            std::round(date_y + (item.date_h - kPillH) * 0.5F - 2.0F),
            pill_w,
            kPillH,
        };
        ctx.dl.pill(date_pill, th.fill(0.85F));
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       date_pill.x + 9.0F,
                                       date_pill.y,
                                       date_pill.h,
                                       msg.date_group,
                                       type::meta,
                                       th.muted,
                                       FontStyle::medium,
                                       max_lbl_w,
                                       true);
      }

      // ---- User Message Bubble (Right-aligned soft mist-tinted surface) ----
      if (msg.kind == ChatItemKind::message && msg.is_user) {
        const Rect bubble{col_x + col_max_w - item.bubble_w, screen_y, item.bubble_w, item.bubble_h};
        const Rect user_hover_zone{bubble.x - 42.0F, bubble.y - 2.0F, bubble.w + 42.0F, bubble.h + 4.0F};
        const std::uint64_t user_msg_hash = widget_id(msg.id);
        const float copy_alpha = ctx.smooth(widget_id("chat.user.copy", user_msg_hash),
                                            ctx.is_hovered(user_hover_zone) ? 1.0F : 0.0F,
                                            18.0F);

        ctx.dl.rect_radii(bubble, 16.0F, 16.0F, 5.0F, 16.0F, th.bubble_user);

        float body_y = bubble.y + 11.0F;
        if (!msg.attachments.empty()) {
          float ax = bubble.x + 16.0F;
          const float max_ax = bubble.x + bubble.w - 16.0F;
          const Color att_bg = th.dark ? hex(0xFFFFFF, 0.08F) : hex(0x141822, 0.06F);
          for (const auto& rel : msg.attachments) {
            const std::size_t slash = rel.find_last_of('/');
            const std::string_view base =
                (slash == std::string::npos) ? std::string_view{rel} : std::string_view{rel}.substr(slash + 1U);
            const float bw = std::min(148.0F, ctx.atlas.measure_text(base, type::meta, FontStyle::medium));
            const float pw = 20.0F + bw + 8.0F;
            if (ax + pw > max_ax && ax > bubble.x + 17.0F) {
              break;
            }
            const Rect pill{ax, body_y, std::min(pw, max_ax - ax), 20.0F};
            ctx.dl.pill(pill, att_bg);
            ctx.dl.icon(IconKind::file_code, pill.x + 10.0F, pill.center_y(), 10.5F, th.accent);
            ctx.atlas.draw_text_centered_y(ctx.dl,
                                           pill.x + 19.0F,
                                           pill.y,
                                           pill.h,
                                           base,
                                           type::meta,
                                           th.subtext,
                                           FontStyle::medium,
                                           std::max(16.0F, pill.w - 24.0F),
                                           true);
            ax += pill.w + 6.0F;
          }
          body_y += 26.0F;
        }
        if (item.quote.height > 0.0F) {
          const Rect qr{bubble.x + 16.0F, body_y, bubble.w - 32.0F, item.quote.height};
          const Color q_bg = th.dark ? hex(0xFFFFFF, 0.055F) : hex(0x141822, 0.045F);
          draw_quote_card(ctx,
                          qr,
                          msg.quoted_sender,
                          item.quote,
                          q_bg,
                          Color{0.0F, 0.0F, 0.0F, 0.0F},
                          th.accent.with_alpha(0.75F),
                          th.subtext,
                          th.muted);
          body_y += item.quote.height + 8.0F;
        }

        if (item.cached_md != nullptr) {
          if (!state.reduce_motion && item.cached_md->reveal.is_active(ctx.time_sec, cbs.stream_reveal)) {
            ctx.request_frame(FrameDemand::active);
          }
          const auto paint_opts = build_message_paint_options(intents,
                                                              state,
                                                              cbs,
                                                              *item.cached_md,
                                                              msg,
                                                              item.content_y,
                                                              body_y - screen_y,
                                                              ctx.time_sec,
                                                              cbs.stream_reveal,
                                                              snap.busy);
          md::paint_markdown(ctx, item.cached_md->layout, user_md_style, bubble.x + 16.0F, body_y, paint_opts);
          if (item.cached_md->applied_epoch != item.cached_md->doc_state.epoch) {
            ctx.request_frame(FrameDemand::active);
          }
        }

        const bool tall_bubble = bubble.h >= 56.0F;
        ctx.add_context_menu(bubble, [&state, copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, on_focus = cbs.on_set_focus, text = msg.text]() {
          std::vector<ContextMenuItem> menu;
          menu.push_back(ContextMenuItem{
              .label = "Copy message",
              .icon = IconKind::copy,
              .has_icon = true,
              .on_select = [copy_cb, toast_cb, text]() { trigger_copy(copy_cb, toast_cb, text, "Copied message"); },
          });
          menu.push_back(ContextMenuItem{
              .label = "Quote reply",
              .icon = IconKind::reply,
              .has_icon = true,
              .on_select =
                  [&state, on_focus, snippet = collapse_preview_line(text, 130U)]() {
                    state.replying_to_sender = "You";
                    state.replying_to_text = snippet;
                    if (on_focus) {
                      on_focus(kChatComposerFocusId);
                    }
                  },
          });
          return menu;
        });

        // Quiet timestamp optically aligned to left of bubble bottom line (cross-fades on 1-line bubbles to avoid Copy collision)
        const std::string user_ts = format_relative_time_ms(msg.created_at_ms, now_ms, msg.timestamp_label);
        if (!user_ts.empty()) {
          const float ts_alpha = tall_bubble ? 1.0F : (1.0F - copy_alpha);
          if (ts_alpha > 0.01F) {
            const float ts_w = ctx.atlas.measure_text(user_ts, type::meta, FontStyle::regular);
            const float ts_x = bubble.x - ts_w - 10.0F;
            if (ts_x >= col_x) {
              const Color ts_col = lerp_color(faint_text_color(th), th.muted, copy_alpha);
              const float prev_op = ctx.dl.opacity();
              ctx.dl.set_opacity(prev_op * ts_alpha);
              ctx.atlas.draw_text_centered_y(ctx.dl,
                                             ts_x,
                                             bubble.y + bubble.h - 21.0F,
                                             16.0F,
                                             user_ts,
                                             type::meta,
                                             ts_col,
                                             FontStyle::regular);
              ctx.dl.set_opacity(prev_op);
            }
          }
        }

        // Subtle copy button to the left on hover (top-left for tall bubbles, centered-left for compact bubbles)
        if (copy_alpha > 0.01F) {
          const float copy_y = tall_bubble ? (bubble.y + 6.0F) : (bubble.center_y() - 11.0F);
          const Rect copy_r{bubble.x - 30.0F, copy_y, 22.0F, 22.0F};
          const float prev_op = ctx.dl.opacity();
          ctx.dl.set_opacity(prev_op * copy_alpha);
          if (copy_alpha > 0.35F) {
            draw_icon_button(
                ctx,
                copy_r,
                IconKind::copy,
                [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, text = msg.text]() {
                  trigger_copy(copy_cb, toast_cb, text, "Copied message");
                },
                "Copy",
                false,
                12.0F,
                6.0F,
                widget_id("chat.user.copy_btn", user_msg_hash));
          } else {
            ctx.dl.icon(IconKind::copy, copy_r.center_x(), copy_r.center_y(), 12.0F, th.subtext);
          }
          ctx.dl.set_opacity(prev_op);
        }

        // Understated "N reply" caption aligned quietly under right edge of bubble
        if (msg.reply_count > 0U) {
          const std::string label = msg.reply_count == 1U ? "1 reply" : std::format("{} replies", msg.reply_count);
          const float lw = ctx.atlas.measure_text(label, type::meta, FontStyle::medium);
          const float rw = lw + 18.0F;
          const Rect reply_r{bubble.x + bubble.w - rw - 4.0F, bubble.y + bubble.h + 4.0F, rw, 16.0F};
          const float rep_hov =
              ctx.smooth(widget_id("chat.user.reply", user_msg_hash), ctx.is_hovered(reply_r) ? 1.0F : 0.0F, 18.0F);
          const Color rep_col = lerp_color(th.muted, th.accent, rep_hov);
          ctx.dl.icon(IconKind::thread, reply_r.x + 6.0F, reply_r.center_y(), 11.0F, rep_col);
          ctx.atlas.draw_text_centered_y(
              ctx.dl, reply_r.x + 16.0F, reply_r.y, reply_r.h, label, type::meta, rep_col, FontStyle::medium);
        }
        continue;
      }

      // ---- Agent Message (Left avatar + speaker + seamless natively embedded GFM Markdown) ----
      if (msg.kind == ChatItemKind::message) {
        const MascotAppearance sp_app = speaker_appearance(snap, msg.speaker);
        const std::string sp_name = speaker_display_name(snap, msg.speaker);
        const std::size_t sp_idx = companion_slot(sp_app.shape);
        const float bounce = sp_idx < state.pet_bounces.size() ? state.pet_bounces[sp_idx] : 0.0F;
        const CompanionMood mood = msg.streaming ? CompanionMood::thinking : CompanionMood::idle;

        const float av_cx = col_x + 14.0F;
        const float av_cy = screen_y + 15.0F;
        draw_avatar_mascot(ctx, av_cx, av_cy, 28.0F, sp_app, mood, cbs.animate_companions, bounce, false);
        ctx.add_hit(
            Rect{av_cx - 15.0F, av_cy - 15.0F, 30.0F, 30.0F},
            [&state, sp_idx, speaker = msg.speaker, open_agent = cbs.on_open_agent]() {
              if (sp_idx < state.pet_bounces.size()) {
                state.pet_bounces[sp_idx] = 1.0F;
              }
              if (open_agent) {
                open_agent(speaker);
              }
            },
            CursorKind::pointer);

        const float msg_x = col_x + 38.0F;
        // Speaker name + timestamp locked onto one shared typographic baseline
        const FontMetrics name_fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
        const float hdr_baseline = screen_y + name_fm.baseline_offset_for_center(18.0F);
        const float name_w = ctx.atlas.measure_text(sp_name, type::ui, FontStyle::semibold);
        ctx.atlas.draw_text_baseline(ctx.dl, msg_x, hdr_baseline, sp_name, type::ui, th.text, FontStyle::semibold);
        float hx = msg_x + name_w + 8.0F;
        const std::string agent_ts = format_relative_time_ms(msg.created_at_ms, now_ms, msg.timestamp_label);
        if (!agent_ts.empty()) {
          ctx.atlas
              .draw_text_baseline(ctx.dl, hx, hdr_baseline, agent_ts, type::meta, th.muted, FontStyle::regular);
          hx += ctx.atlas.measure_text(agent_ts, type::meta, FontStyle::regular) + 8.0F;
        }
        if (msg.streaming) {
          const float pulse = 0.45F + 0.55F * std::abs(std::sin(ctx.time_sec * 3.8F));
          ctx.dl.circle(hx + 4.0F, screen_y + 9.0F, 3.0F, th.blue.with_alpha(pulse));
          ctx.atlas
              .draw_text_baseline(ctx.dl, hx + 11.0F, hdr_baseline, "responding…", type::meta, th.blue, FontStyle::medium);
        } else if (msg.stopped) {
          draw_badge(ctx, hx, screen_y + 0.5F, "Stopped", th.panel, th.muted, type::meta, th.line_soft);
        }

        // Seamless native embed directly onto canvas: zero outer bubble box, zero border.
        const Rect body_rect{msg_x, screen_y + 24.0F, item.bubble_w, item.bubble_h};
        float body_y = body_rect.y;
        if (item.quote.height > 0.0F) {
          const Rect qr{body_rect.x, body_y, std::min(body_rect.w, item.quote.width), item.quote.height};
          const Color quote_bg = th.panel.with_alpha(th.dark ? 0.72F : 0.78F);
          draw_quote_card(ctx,
                          qr,
                          msg.quoted_sender,
                          item.quote,
                          quote_bg,
                          Color{0.0F, 0.0F, 0.0F, 0.0F},
                          th.muted,
                          th.subtext,
                          th.muted);
          body_y += item.quote.height + 10.0F;
        }

        if (item.cached_md != nullptr) {
          if (!state.reduce_motion && item.cached_md->reveal.is_active(ctx.time_sec, cbs.stream_reveal)) {
            ctx.request_frame(FrameDemand::active);
          }
          const auto paint_opts = build_message_paint_options(intents,
                                                              state,
                                                              cbs,
                                                              *item.cached_md,
                                                              msg,
                                                              item.content_y,
                                                              body_y - screen_y,
                                                              ctx.time_sec,
                                                              cbs.stream_reveal,
                                                              snap.busy);
          if (msg.streaming) {
            ctx.push_clip(Rect{body_rect.x - 2.0F, body_rect.y - 2.0F, body_rect.w + 4.0F, body_rect.h + 6.0F});
          }
          md::paint_markdown(ctx, item.cached_md->layout, agent_md_style, body_rect.x, body_y, paint_opts);
          if (item.cached_md->applied_epoch != item.cached_md->doc_state.epoch) {
            ctx.request_frame(FrameDemand::active);
          }
          if (msg.streaming) {
            draw_streaming_caret(ctx, item.cached_md->layout, body_rect.x, body_y);
            ctx.pop_clip();
          }
        }

        // Right-click native context menu on assistant message body
        bool is_latest_assistant_for_menu = false;
        if (!snap.busy && !msg.streaming) {
          for (const auto& m_tail : std::views::reverse(snap.messages)) {
            if (m_tail.kind == ChatItemKind::message && !m_tail.is_user) {
              is_latest_assistant_for_menu = (m_tail.id == msg.id);
              break;
            }
          }
        }
        ctx.add_context_menu(
            body_rect,
            [&intents,
             &state,
             copy_cb = ctx.on_copy_text,
             toast_cb = ctx.on_show_toast,
             on_focus = cbs.on_set_focus,
             msg_id = msg.id,
             sender = sp_name,
             text = msg.text,
             can_regen = is_latest_assistant_for_menu]() {
              std::vector<ContextMenuItem> menu;
              menu.push_back(ContextMenuItem{
                  .label = "Copy Markdown",
                  .icon = IconKind::copy,
                  .has_icon = true,
                  .on_select = [copy_cb, toast_cb, text]() { trigger_copy(copy_cb, toast_cb, text, "Copied message"); },
              });
              menu.push_back(ContextMenuItem{
                  .label = "Quote reply",
                  .icon = IconKind::reply,
                  .has_icon = true,
                  .on_select =
                      [&state, on_focus, sender, snippet = collapse_preview_line(text, 130U)]() {
                        state.replying_to_sender = sender;
                        state.replying_to_text = snippet;
                        if (on_focus) {
                          on_focus(kChatComposerFocusId);
                        }
                      },
              });
              menu.push_back(ContextMenuItem{
                  .label = "Save to Memory",
                  .icon = IconKind::bookmark,
                  .has_icon = true,
                  .on_select =
                      [&intents, &state, msg_id, sender, text]() {
                        const std::string snippet = collapse_preview_line(text, 48U);
                        intents.push(AddMemoryNoteIntent{
                            .title = snippet.empty() ? std::format("Note from {}", sender) : snippet,
                            .body = text,
                            .scope = "personal",
                            .toast_message = "Saved to Memory",
                        });
                        state.saved_memory_msgs.insert(msg_id);
                      },
              });
              if (can_regen) {
                menu.push_back(ContextMenuItem{
                    .label = "Regenerate response",
                    .icon = IconKind::rotate_ccw,
                    .has_icon = true,
                    .separator_before = true,
                    .on_select = [&intents]() { intents.push(RegenerateResponseIntent{}); },
                });
              }
              return menu;
            });

        // Hover zone covers speaker header + message body + footer telemetry + side copy icon
        const std::uint64_t msg_hash = widget_id(msg.id);
        const Rect hover_zone{body_rect.x - 4.0F, screen_y - 2.0F, body_rect.w + 38.0F, body_rect.h + 68.0F};
        const float bar_alpha =
            ctx.smooth(widget_id("chat.hover_bar", msg_hash), ctx.is_hovered(hover_zone) ? 1.0F : 0.0F, 18.0F);
        if (bar_alpha > 0.01F) {
          pending_hover_bars.push_back(PendingHoverBar{
              .msg = &msg,
              .bubble = body_rect,
              .header_right_x = hx,
              .alpha = bar_alpha,
              .msg_hash = msg_hash,
              .can_regenerate = is_latest_assistant_for_menu,
          });

          // Bottom-right subtle copy button
          const Rect side_copy{body_rect.x + body_rect.w + 8.0F, body_rect.y + body_rect.h - 22.0F, 24.0F, 24.0F};
          if (side_copy.x + side_copy.w <= area.x + area.w - 10.0F) {
            const float prev_op = ctx.dl.opacity();
            ctx.dl.set_opacity(prev_op * bar_alpha);
            if (bar_alpha > 0.35F) {
              draw_icon_button(
                  ctx,
                  side_copy,
                  IconKind::copy,
                  [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, text = msg.text]() {
                    trigger_copy(copy_cb, toast_cb, text, "Copied message");
                  },
                  "Copy",
                  false,
                  12.5F,
                  6.0F,
                  widget_id("chat.side_copy", msg_hash));
            } else {
              ctx.dl.icon(IconKind::copy, side_copy.center_x(), side_copy.center_y(), 12.5F, th.subtext);
            }
            ctx.dl.set_opacity(prev_op);
          }
        }

        float foot_y = body_rect.y + body_rect.h + 6.0F;
        const std::string tel = format_telemetry(msg);
        const bool inline_hover_tel = (cbs.message_details != MessageDetails::always) && !msg.reactions.empty();
        // Whisper-quiet micro-metadata: dedicated row when always visible (or no reactions); inline beside reactions on hover.
        if (!tel.empty() && !inline_hover_tel) {
          const float meta_alpha = (cbs.message_details == MessageDetails::always) ? 1.0F : bar_alpha;
          if (meta_alpha > 0.01F) {
            const float prev_op = ctx.dl.opacity();
            ctx.dl.set_opacity(prev_op * meta_alpha);
            ctx.atlas.draw_text_centered_y(ctx.dl,
                                           msg_x + 2.0F,
                                           foot_y,
                                           14.0F,
                                           tel,
                                           type::meta,
                                           faint_text_color(th),
                                           FontStyle::regular);
            ctx.dl.set_opacity(prev_op);
          }
          foot_y += (cbs.message_details == MessageDetails::always ? 16.0F : 14.0F);
        }

        // Reaction chips (harmonious 24px pills with crisp filled-active / outline-rest SDF icons)
        if (!msg.reactions.empty()) {
          constexpr float kRxH = 24.0F;
          constexpr float kRxIcon = 13.0F;
          float rx_x = msg_x;
          for (const auto& rx : msg.reactions) {
            if (rx.count == 0U) {
              continue;
            }
            const std::string cnt = std::to_string(rx.count);
            const float cw = ctx.atlas.measure_text(cnt, type::meta, FontStyle::medium);
            const float chip_w = std::ceil(10.0F + kRxIcon + 5.5F + cw + 10.0F);
            if (rx_x + chip_w > col_x + col_max_w) {
              break;
            }
            const Rect chip{rx_x, foot_y, chip_w, kRxH};
            const bool hovered = ctx.is_hovered(chip);
            const std::uint64_t chip_id = widget_id("chat.rx.chip", hash_mix(msg_hash, widget_id(rx.key)));
            const float chip_hov = ctx.smooth(chip_id, hovered ? 1.0F : 0.0F, 18.0F);
            const ReactionVisual rv = reaction_visual(th, rx.key);
            const Color rest_bg = th.fill(0.95F);
            const Color active_hov_bg = lerp_color(rv.soft_bg, rv.accent, th.dark ? 0.14F : 0.08F);
            const Color bg = rx.user_reacted ? lerp_color(rv.soft_bg, active_hov_bg, chip_hov)
                                             : lerp_color(rest_bg, th.hover, chip_hov);
            const Color icon_col = rx.user_reacted ? rv.accent : lerp_color(th.subtext, rv.accent, chip_hov);
            const Color cnt_col = rx.user_reacted ? rv.active_text : lerp_color(th.subtext, th.text, chip_hov);
            ctx.dl.pill(chip, bg);
            ctx.dl.icon(rv.icon, chip.x + 10.0F + kRxIcon * 0.5F, chip.center_y(), kRxIcon, icon_col, 0.0F, rx.user_reacted);
            ctx.atlas.draw_text_centered_y(
                ctx.dl, chip.x + 10.0F + kRxIcon + 5.5F, chip.y, chip.h, cnt, type::meta, cnt_col, FontStyle::medium);
            ctx.add_hit(
                chip,
                [&intents, id = msg.id, k = rx.key]() {
                  intents.push(ToggleReactionIntent{.message_id = id, .reaction_key = k});
                },
                CursorKind::pointer);
            rx_x += chip_w + 6.0F;
          }
          if (!tel.empty() && inline_hover_tel && bar_alpha > 0.01F) {
            const float rem_w = col_x + col_max_w - (rx_x + 6.0F);
            if (rem_w >= 48.0F) {
              const float prev_op = ctx.dl.opacity();
              ctx.dl.set_opacity(prev_op * bar_alpha);
              ctx.atlas.draw_text_centered_y(ctx.dl,
                                             rx_x + 6.0F,
                                             foot_y,
                                             kRxH,
                                             tel,
                                             type::meta,
                                             faint_text_color(th),
                                             FontStyle::regular,
                                             rem_w,
                                             true);
              ctx.dl.set_opacity(prev_op);
            }
          }
        }
        continue;
      }

      // ---- Compact Dynamic Agent Team Strip (full live tree lives in Right Inspector → Activity) ----
      if (msg.kind == ChatItemKind::parallel_run && msg.parallel_run.has_value()) {
        const Rect card{col_x + (col_max_w - item.card_w) * 0.5F, screen_y, item.card_w, item.card_h};
        draw_compact_team_run_strip(ctx, *msg.parallel_run, card, cbs);
        continue;
      }

      // ---- Unified Non-Merged Timeline Invocation (peer_message A -> B, routine_trigger, agenda_turn, tool_trace) ----
      {
        const Rect card{col_x, screen_y, item.card_w, item.card_h};
        draw_invocation_row(ctx, state, msg, card, cbs.animate_companions);
      }
    }

    // Soft top dissolve fade directly on the rounded surface sheet (replaces hard header divider).
    draw_scroll_fade(ctx.dl, timeline_rect, th.surface, state.scroll.scroll_y, 18.0F);

    // Draw deferred floating hover action bars above all bubbles & top scrim within the timeline clip.
    for (const auto& bar : pending_hover_bars) {
      draw_floating_hover_bar(ctx, intents, snap, state, cbs, bar, min_hover_bar_y);
    }
  }

  ctx.pop_clip();

  // Sleek auto-thinning scrollbar along right edge of timeline.
  draw_scrollbar(ctx, timeline_rect, state.scroll, kChatScrollId);

  // -------------------------------------------------------------------------
  // 4. Crisp 46px Top Header & Optional Search Strip (aligned with Sidebar Header)
  // -------------------------------------------------------------------------
  const Rect header_rect{area.x, area.y, area.w, kHeaderBarHeight};
  ctx.dl.line(header_rect.x,
              std::floor(header_rect.bottom()) - 0.5F,
              header_rect.right(),
              std::floor(header_rect.bottom()) - 0.5F,
              1.0F,
              th.line_soft);

  constexpr float kHdrBtn = 28.0F;
  const float btn_y = header_rect.y + std::round((header_rect.h - kHdrBtn) * 0.5F);
  const float right_edge = header_rect.right() - cbs.header_right_inset - 10.0F;
  const Rect inspector_btn{right_edge - kHdrBtn, btn_y, kHdrBtn, kHdrBtn};
  const Rect search_btn{inspector_btn.x - 4.0F - kHdrBtn, btn_y, kHdrBtn, kHdrBtn};

  const float left_shift = draw_header_sidebar_toggle(ctx,
                                                      header_rect,
                                                      cbs.show_sidebar_toggle,
                                                      cbs.sidebar_open,
                                                      cbs.on_toggle_sidebar,
                                                      widget_id("chat.hdr.sidebar"));

  const bool is_dm_room = (active_conv != nullptr && active_conv->kind == ConversationKind::employee_dm &&
                           active_conv->avatar_companion.has_value());
  float title_x = header_rect.x + 18.0F + left_shift;
  if (is_dm_room) {
    const CompanionId cid = *active_conv->avatar_companion;
    const MascotAppearance hdr_app = speaker_appearance(snap, cid);
    const float header_av_cx = header_rect.x + 26.0F + left_shift;
    const float header_av_cy = header_rect.center_y();
    const std::size_t idx = companion_slot(hdr_app.shape);
    const float bounce = idx < state.pet_bounces.size() ? state.pet_bounces[idx] : 0.0F;
    draw_avatar_mascot(ctx, header_av_cx, header_av_cy, 22.0F, hdr_app, snap.active_mood, cbs.animate_companions, bounce, false);
    const Rect av_hit{header_av_cx - 13.0F, header_av_cy - 13.0F, 26.0F, 26.0F};
    ctx.add_hit(
        av_hit,
        [&state, idx, cid, open_agent = cbs.on_open_agent]() {
          if (idx < state.pet_bounces.size()) {
            state.pet_bounces[idx] = 1.0F;
          }
          if (open_agent) {
            open_agent(cid);
          }
        },
        CursorKind::pointer);
    title_x = header_av_cx + 18.0F;
  }

  // Title (14px semibold) + workspace pill or subtle subtitle + clickable member mini-avatars
  const float max_left_x = search_btn.x - 12.0F;
  const FontMetrics title_fm = ctx.atlas.metrics(type::body, FontStyle::semibold);
  const float hdr_baseline = header_rect.y + title_fm.baseline_offset_for_center(header_rect.h);
  const float title_avail = std::max(40.0F, max_left_x - title_x);
  const float natural_title_w = ctx.atlas.measure_text(active_title, type::body, FontStyle::semibold);
  ctx.atlas.draw_text_baseline(ctx.dl,
                               title_x,
                               hdr_baseline,
                               active_title,
                               type::body,
                               th.text,
                               FontStyle::semibold,
                               title_avail,
                               true);

  float meta_x = title_x + std::min(natural_title_w, title_avail) + 10.0F;
  if (!is_dm_room && !snap.workspace_path.empty()) {
    const std::string ws = workspace_basename(snap.workspace_path);
    const float ws_w = ctx.atlas.measure_text(ws, type::meta, FontStyle::mono);
    const float pill_w = std::ceil(22.0F + ws_w + 8.0F);
    if (meta_x + pill_w < max_left_x - 8.0F) {
      const Rect ws_pill{meta_x, header_rect.center_y() - 10.5F, pill_w, 21.0F};
      ctx.dl.rect(ws_pill, 6.0F, th.fill(0.95F));
      ctx.dl.icon(IconKind::folder, ws_pill.x + 11.0F, ws_pill.center_y(), 10.5F, th.muted);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, ws_pill.x + 21.0F, ws_pill.y, ws_pill.h, ws, type::meta, th.subtext, FontStyle::mono);
      meta_x = ws_pill.right() + 10.0F;
    }
  } else if (!active_subtitle.empty() && meta_x + 40.0F < max_left_x) {
    ctx.atlas.draw_text_baseline(ctx.dl,
                                 meta_x,
                                 hdr_baseline,
                                 active_subtitle,
                                 type::label,
                                 th.muted,
                                 FontStyle::regular,
                                 max_left_x - meta_x,
                                 true);
    meta_x = max_left_x;
  }

  // Multi-member rooms: cleanly spaced clickable mascot avatars (zero face-slicing overlaps).
  if (active_conv != nullptr && active_conv->members.size() >= 2U) {
    constexpr float kMiniAv = 18.0F;
    constexpr float kMiniStep = 20.0F;
    const float cluster_w = kMiniAv + static_cast<float>(active_conv->members.size() - 1U) * kMiniStep;
    if (meta_x + cluster_w < max_left_x) {
      for (std::size_t mi = 0U; mi < active_conv->members.size(); ++mi) {
        const CompanionId cid = active_conv->members[mi];
        const float cx = meta_x + kMiniAv * 0.5F + static_cast<float>(mi) * kMiniStep;
        const float cy = header_rect.center_y();
        draw_mascot(ctx.dl,
                    speaker_appearance(snap, cid),
                    cx,
                    cy,
                    kMiniAv * 0.5F,
                    CompanionMood::idle,
                    ctx.time_sec,
                    cbs.animate_companions,
                    0.0F,
                    0.0F);
        const Rect hit{cx - kMiniAv * 0.5F, cy - kMiniAv * 0.5F, kMiniAv, kMiniAv};
        if (ctx.is_hovered(hit)) {
          ctx.set_tooltip(hit, std::format("{} · {}", speaker_display_name(snap, cid), companion_profile(cid).role_title));
        }
        ctx.add_hit(
            hit,
            [open_agent = cbs.on_open_agent, cid]() {
              if (open_agent) {
                open_agent(cid);
              }
            },
            CursorKind::pointer);
      }
    }
  }

  draw_icon_button(
      ctx,
      search_btn,
      IconKind::search,
      [&state, on_focus = cbs.on_set_focus]() {
        state.search_open = !state.search_open;
        if (state.search_open) {
          if (on_focus) {
            on_focus(kChatSearchFocusId);
          }
        } else {
          state.search_editor.clear();
          if (on_focus) {
            on_focus(kChatComposerFocusId);
          }
        }
      },
      "Search in chat (Ctrl+F)",
      state.search_open,
      14.5F,
      8.0F,
      widget_id("chat.hdr.search"));

  draw_icon_button(
      ctx,
      inspector_btn,
      IconKind::sidebar_right,
      [toggle = cbs.on_toggle_inspector]() {
        if (toggle) {
          toggle();
        }
      },
      cbs.inspector_open ? "Hide inspector (Ctrl+I)"
                         : (cbs.has_active_team ? "Show team activity in inspector (Ctrl+I)"
                                                : "Show inspector (Ctrl+I)"),
      cbs.inspector_open,
      14.5F,
      8.0F,
      widget_id("chat.hdr.inspector"));
  if (cbs.has_active_team && !cbs.inspector_open) {
    const float dot_x = inspector_btn.right() - 5.5F;
    const float dot_y = inspector_btn.y + 5.5F;
    ctx.dl.circle(dot_x, dot_y, 4.2F, th.surface);
    ctx.dl.circle(dot_x, dot_y, 2.8F, th.blue);
  }

  // Optional search bar directly beneath the borderless header
  if (state.search_open) {
    const Rect strip{area.x, area.y + kHeaderBarHeight, area.w, kSearchStripHeight};

    const float bar_w = std::min(520.0F, std::max(180.0F, area.w - 32.0F));
    const float bar_x = area.x + (area.w - bar_w) * 0.5F;
    const std::string count_str = search_query.empty()
                                      ? std::string{}
                                      : std::format("{} {}", items.size(), items.size() == 1U ? "match" : "matches");
    const float count_w =
        count_str.empty() ? 0.0F : (ctx.atlas.measure_text(count_str, type::meta, FontStyle::medium) + 12.0F);
    const Rect input_r{bar_x, strip.y + 5.0F, std::max(80.0F, bar_w - 30.0F - count_w), strip.h - 10.0F};
    draw_search_input(ctx,
                      input_r,
                      state.search_editor,
                      kChatSearchFocusId,
                      "Filter messages…",
                      ctx.active_focus_id == kChatSearchFocusId,
                      [on_focus = cbs.on_set_focus]() {
                        if (on_focus) {
                          on_focus(kChatSearchFocusId);
                        }
                      });
    if (!count_str.empty()) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     input_r.x + input_r.w + 8.0F,
                                     strip.y,
                                     strip.h,
                                     count_str,
                                     type::meta,
                                     th.muted,
                                     FontStyle::medium);
    }
    draw_icon_button(
        ctx,
        Rect{bar_x + bar_w - 24.0F, strip.center_y() - 12.0F, 24.0F, 24.0F},
        IconKind::close,
        [&state, on_focus = cbs.on_set_focus]() {
          state.search_open = false;
          state.search_editor.clear();
          if (on_focus) {
            on_focus(kChatComposerFocusId);
          }
        },
        "Close search",
        false,
        12.0F,
        7.0F);
  }

  render_chat_bottom_chrome(ctx, intents, snap, state, cbs, area, col_x, col_max_w, active_title, bottom_layout);
}

}  // namespace orangutan::vkui
