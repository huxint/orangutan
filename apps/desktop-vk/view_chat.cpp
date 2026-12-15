#include "view_chat.hpp"

#include <algorithm>
#include <array>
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

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kChatScrollId = widget_id("chat.timeline.scroll");
constexpr std::uint64_t kQuickPromptOpenId = widget_id("chat.quick_prompt.open");
constexpr std::uint64_t kModelMenuOpenId = widget_id("chat.model_menu.open");
constexpr float kMaxTimelineWidth = 760.0F;
constexpr float kSearchStripHeight = 40.0F;
constexpr float kApprovalBarHeight = 44.0F;
constexpr float kComposerSingleLineH = 44.0F;
constexpr float kInvocationTriggerH = 28.0F;
constexpr float kInvocationLeadWidth = 32.0F;

[[nodiscard]] constexpr std::uint64_t hash_mix(std::uint64_t seed, std::uint64_t value) noexcept {
  seed ^= value + 0x9E3779B97F4A7C15ULL + (seed << 6U) + (seed >> 2U);
  return seed == 0ULL ? 1ULL : seed;
}

[[nodiscard]] constexpr bool is_compact_invocation(ChatItemKind kind) noexcept {
  return kind == ChatItemKind::peer_message || kind == ChatItemKind::routine_trigger ||
         kind == ChatItemKind::agenda_turn || kind == ChatItemKind::tool_trace;
}

struct QuickPromptItem {
  IconKind icon{IconKind::sparkles};
  std::string_view title{};
  std::string_view prompt{};
};

constexpr std::array<QuickPromptItem, 4> kQuickPrompts{{
    {
        .icon = IconKind::sparkles,
        .title = "Summarize workspace status",
        .prompt = "Summarize current workspace status, open coding threads, and test health.",
    },
    {
        .icon = IconKind::git_branch,
        .title = "Review recent diff & tests",
        .prompt = "Review the most recent changes, check edge cases, and report verification status.",
    },
    {
        .icon = IconKind::split_tasks,
        .title = "Plan parallel sub-tasks",
        .prompt = "Break down our next milestone into clean parallel sub-tasks across the team.",
    },
    {
        .icon = IconKind::shield,
        .title = "Audit permissions & routines",
        .prompt = "Audit pending approvals, active routines, and safety boundaries.",
    },
}};

[[nodiscard]] std::string trim_whitespace(std::string_view sv) {
  std::size_t start = 0U;
  while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n')) {
    ++start;
  }
  std::size_t end = sv.size();
  while (end > start && (sv[end - 1U] == ' ' || sv[end - 1U] == '\t' || sv[end - 1U] == '\r' || sv[end - 1U] == '\n')) {
    --end;
  }
  return std::string{sv.substr(start, end - start)};
}

[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool icontains(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (needle.size() > haystack.size()) {
    return false;
  }
  const auto match =
      std::ranges::search(haystack, needle, [](char a, char b) noexcept { return ascii_lower(a) == ascii_lower(b); });
  return !match.empty();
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
  return trim_whitespace(out);
}

[[nodiscard]] std::string format_tokens_compact(std::uint64_t tokens) {
  if (tokens >= 1'000'000'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000'000'000.0;
    return (tokens % 1'000'000'000ULL == 0ULL) ? std::format("{:.0f}B", v) : std::format("{:.1f}B", v);
  }
  if (tokens >= 1'000'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000'000.0;
    return (tokens % 1'000'000ULL == 0ULL) ? std::format("{:.0f}M", v) : std::format("{:.1f}M", v);
  }
  if (tokens >= 100'000ULL) {
    return std::format("{:.0f}K", static_cast<double>(tokens) / 1'000.0);
  }
  if (tokens >= 1'000ULL) {
    const double v = static_cast<double>(tokens) / 1'000.0;
    return (tokens % 1'000ULL == 0ULL) ? std::format("{:.0f}K", v) : std::format("{:.1f}K", v);
  }
  return std::format("{}", tokens);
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
  return lerp_color(th.muted, th.bg, th.dark ? 0.28F : 0.24F);
}

[[nodiscard]] std::string_view effort_label(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return "low";
    case ReasoningEffort::medium:
      return "med";
    case ReasoningEffort::high:
      return "high";
    case ReasoningEffort::xhigh:
      return "xhigh";
  }
  return "high";
}

[[nodiscard]] std::string compact_model_label(std::string_view model) {
  std::string_view short_name = model;
  if (short_name.starts_with("claude-")) {
    short_name.remove_prefix(7U);
  } else if (short_name.starts_with("orangutan-")) {
    short_name.remove_prefix(10U);
  }
  if (short_name.empty()) {
    short_name = "agent";
  }
  return std::string{short_name};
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

[[nodiscard]] bool matches_search(const ChatMessage& msg, std::string_view query) {
  if (query.empty()) {
    return true;
  }
  const auto& prof = companion_profile(msg.speaker);
  if (icontains(msg.text, query) || icontains(msg.quoted_text, query) || icontains(msg.quoted_sender, query) ||
      icontains(msg.tool_name, query) || icontains(msg.tool_summary, query) || icontains(msg.tool_output, query) ||
      icontains(prof.name, query) || icontains(prof.nickname, query)) {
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
    for (const auto& br : pr.branches) {
      if (icontains(br.title, query) || icontains(br.summary, query) ||
          icontains(companion_profile(br.agent).name, query)) {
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

[[nodiscard]] bool has_inline_parallel_approval(const AgentSnapshot& snap, std::string_view approval_id) noexcept {
  if (approval_id.empty()) {
    return false;
  }
  for (const auto& msg : snap.messages) {
    if (msg.kind != ChatItemKind::parallel_run || !msg.parallel_run.has_value()) {
      continue;
    }
    for (const auto& br : msg.parallel_run->branches) {
      if (br.inline_approval.has_value() && br.inline_approval->id == approval_id) {
        return true;
      }
    }
  }
  return false;
}

void whisper_shadow(UiCtx& ctx, Rect r, float radius) {
  const Color col = ctx.theme.shadow.with_alpha(ctx.theme.dark ? 0.22F : 0.042F);
  ctx.dl.shadow(r, radius, 8.0F, 2.0F, col);
}

void trigger_toast(const std::function<void(std::string)>& toast_cb, std::string text) {
  if (toast_cb) {
    toast_cb(std::move(text));
  }
}

void trigger_copy(const std::function<void(std::string_view)>& copy_cb,
                  const std::function<void(std::string)>& toast_cb,
                  const std::string& text,
                  std::string toast_msg) {
  if (copy_cb) {
    copy_cb(text);
  }
  trigger_toast(toast_cb, std::move(toast_msg));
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
    ctx.dl.progress_ring(cx, cy, 4.8F, 0.25F + 0.55F * std::abs(std::sin(spin * 3.14159F)), 1.5F, th.line_strong, th.accent);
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
  const Color card_bg = th.dark ? th.panel : lerp_color(th.bg, th.panel, 0.62F);
  ctx.dl.rect(card, 10.0F, card_bg, th.line_soft, 1.0F);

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
                                                    float time_sec) {
  MessageRender& entry = state.msg_cache[msg.id];
  const std::uint64_t h = md::fnv1a_64(msg.text);
  const std::uint64_t sh = style.style_hash();

  const bool text_changed =
      (entry.text_hash != h) || (entry.text_size != msg.text.size()) || (entry.was_streaming != msg.streaming);
  const bool layout_changed =
      text_changed || std::abs(entry.width - avail_w) > 0.5F || (entry.style_hash != sh) ||
      (entry.applied_epoch != entry.layout_epoch);

  if (text_changed) {
    if (msg.streaming) {
      // Incremental streaming parse isolated from global LRU cache.
      entry.doc = md::parse_appended(entry.doc, msg.text, md::ParseOptions{.streaming = true});
    } else if (entry.was_streaming) {
      entry.doc = md::parse_appended(entry.doc, msg.text, md::ParseOptions{.streaming = false});
    } else {
      entry.doc = md::parse(msg.text, md::ParseOptions{.streaming = false});
    }
    entry.text_hash = h;
    entry.text_size = msg.text.size();
    entry.was_streaming = msg.streaming;
  }

  if (layout_changed) {
    md::FontAtlasMeasurer measurer{atlas};
    md::LayoutOptions lopt{};
    if (!entry.code_expanded.empty()) {
      lopt.is_code_expanded = [&entry](std::size_t bi) {
        const auto it = entry.code_expanded.find(bi);
        return it != entry.code_expanded.end() && it->second;
      };
    }
    entry.layout = md::layout_markdown(entry.doc, style, avail_w, measurer, md_cache.layout_cache(), lopt);
    entry.width = avail_w;
    entry.style_hash = sh;
    entry.applied_epoch = entry.layout_epoch;
  }

  const std::uint32_t total_plain = entry.layout.total_plain_bytes;
  std::uint32_t delta_chars = 0U;
  if (entry.reveal.initialized() && total_plain > entry.reveal.known_bytes()) {
    delta_chars = count_layout_codepoints_in_range(entry.layout, entry.reveal.known_bytes(), total_plain);
  }
  entry.reveal.observe(total_plain, delta_chars, msg.streaming, msg.stopped, state.reduce_motion, time_sec);

  return entry;
}

[[nodiscard]] md::PaintOptions build_message_paint_options(ChatViewState& state,
                                                           MessageRender& cached,
                                                           const ChatMessage& msg,
                                                           float item_content_y,
                                                           float body_offset_in_item,
                                                           float time_sec,
                                                           StreamRevealStyle reveal_style) {
  md::PaintOptions opts{};
  opts.doc_key = widget_id(msg.id);
  opts.on_toggle_code_collapse = [&cached](std::size_t bi) {
    cached.code_expanded[bi] = !cached.code_expanded[bi];
    ++cached.layout_epoch;
  };
  opts.get_table_scroll_x = [&cached](std::size_t bi) -> float {
    const auto it = cached.table_scroll_x.find(bi);
    return it != cached.table_scroll_x.end() ? it->second : 0.0F;
  };
  opts.set_table_scroll_x = [&cached](std::size_t bi, float sx) {
    cached.table_scroll_x[bi] = sx;
  };
  opts.on_jump_footnote = [&state, &cached, item_content_y, body_offset_in_item](std::string_view label) {
    for (std::size_t bi = 0U; bi < cached.layout.blocks.size(); ++bi) {
      if (cached.layout.blocks[bi]->footnote_label == label) {
        state.scroll.scroll_to(item_content_y + body_offset_in_item + cached.layout.block_y[bi] - 24.0F, false);
        break;
      }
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
  const float pulse = 0.32F + 0.68F * std::abs(std::sin(ctx.time_sec * 4.5F));
  float cx = origin_x;
  float cy = origin_y;
  float ch = ctx.atlas.metrics(type::body, FontStyle::regular).line_height * 0.85F;

  for (std::size_t bi = layout.blocks.size(); bi > 0U; --bi) {
    const auto& blk = *layout.blocks[bi - 1U];
    for (std::size_t ri = blk.runs.size(); ri > 0U; --ri) {
      const auto& r = blk.runs[ri - 1U];
      if (r.selectable) {
        cx = origin_x + r.box.x + r.box.w + 2.0F;
        cy = origin_y + layout.block_y[bi - 1U] + r.box.y + 1.0F;
        ch = std::max(12.0F, r.box.h - 2.0F);
        ctx.dl.rect(Rect{cx, cy, 2.0F, ch}, 1.0F, ctx.theme.accent.with_alpha(pulse));
        return;
      }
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
                                                 MessageDetails message_details) {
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
    MessageRender& cached =
        resolve_message_render(state, atlas, md_cache, user_md_style, msg, max_bubble_w - kPadX * 2.0F, time_sec);
    item.cached_md = &cached;
    const float inner_w = std::max(cached.layout.width, item.quote.width);
    item.bubble_w = std::clamp(inner_w + kPadX * 2.0F, 72.0F, max_bubble_w);
    const float body_h = std::max(cached.layout.height, 18.0F);
    item.bubble_h = kPadTop + kPadBottom + (item.quote.height > 0.0F ? item.quote.height + 8.0F : 0.0F) + body_h;
    const float reply_h = msg.reply_count > 0U ? 20.0F : 0.0F;
    item.content_h = item.bubble_h + reply_h + 14.0F;
    return item;
  }

  if (msg.kind == ChatItemKind::message) {
    const float max_body_w = std::clamp(col_w - 48.0F, 180.0F, 660.0F);
    if (!msg.quoted_text.empty()) {
      item.quote = measure_quote_card(atlas, msg.quoted_sender, msg.quoted_text, max_body_w);
    }
    MessageRender& cached =
        resolve_message_render(state, atlas, md_cache, agent_md_style, msg, max_body_w, time_sec);
    item.cached_md = &cached;
    const float inner_w = std::max(cached.layout.width, item.quote.width);
    item.bubble_w = std::clamp(inner_w, 120.0F, max_body_w);
    const float body_h = std::max(cached.layout.height, 18.0F);
    const float raw_body_h = (item.quote.height > 0.0F ? item.quote.height + 10.0F : 0.0F) + body_h;
    if (msg.streaming && motion != nullptr && !state.reduce_motion) {
      item.bubble_h =
          motion->spring(widget_id("chat.stream.h", widget_id(msg.id)), raw_body_h, kSpringCrisp, true);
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
    item.card_w = std::min(col_w, 740.0F);
    const ParallelRunUiState empty_ui{};
    const auto it = state.parallel_runs.find(msg.id);
    const ParallelRunUiState& ui = (it != state.parallel_runs.end()) ? it->second : empty_ui;
    item.card_h = measure_parallel_run_card(atlas, *msg.parallel_run, ui, item.card_w, motion);
    item.content_h = item.card_h + 14.0F;
    return item;
  }

  // Unified lightweight timeline invocations: peer_message (A -> B), routine_trigger, agenda_turn, tool_trace
  const bool expanded = state.expanded_exchanges.contains(msg.id);
  item.card_w = col_w;
  item.card_h = measure_invocation_height(atlas, msg, item.card_w, expanded);
  item.content_h = item.card_h + 10.0F;
  return item;
}

void draw_floating_hover_bar(UiCtx& ctx,
                             AgentBridge& bridge,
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
  const float bar_w = kPadX * 2.0F + kBtn * 5.0F + kGap * 3.0F + kDividerW;
  const float max_bx = std::max(bar.bubble.x + 8.0F, bar.bubble.x + bar.bubble.w - bar_w - 8.0F);
  const float preferred_bx = std::max(bar.bubble.x + 8.0F, bar.header_right_x + 10.0F);
  const float bx = std::clamp(preferred_bx, bar.bubble.x + 8.0F, max_bx);
  const float by = std::max(bar.bubble.y - 26.0F, min_y) + (1.0F - bar.alpha) * 3.0F;
  const Rect pill{bx, by, bar_w, kBarH};

  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * bar.alpha);

  whisper_shadow(ctx, pill, kBarH * 0.5F);
  ctx.dl.pill(pill, th.raised, th.line, 1.0F);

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
          [&bridge, id = msg.id, k = std::string{key}]() { bridge.toggle_reaction(id, k); },
          CursorKind::pointer);
    }
    x += kBtn + kGap;
  }

  ctx.dl.vdivider(x + 2.0F, pill.y + 8.0F, kBarH - 16.0F, th.line_soft, 1.0F);
  x += kDividerW - kGap;

  // Reply (quote-reply)
  const Rect reply_r{x, y, kBtn, kBtn};
  const std::string sender_name{companion_profile(msg.speaker).name};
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
  const auto& prof = companion_profile(cid);
  const auto idx = static_cast<std::size_t>(cid);
  const float bounce = idx < state.pet_bounces.size() ? state.pet_bounces[idx] : 0.0F;
  draw_avatar_companion(ctx,
                        cx,
                        cy - 40.0F,
                        56.0F,
                        cid,
                        snap.active_mood,
                        cbs.animate_companions,
                        bounce,
                        true,
                        AgentOnlineStatus::online);

  const float name_w = ctx.atlas.measure_text(prof.name, type::title, FontStyle::semibold);
  ctx.atlas.draw_text(ctx.dl, cx - name_w * 0.5F, cy + 4.0F, prof.name, type::title, th.text, FontStyle::semibold);

  const float max_greet_w = std::min(420.0F, std::max(180.0F, timeline_rect.w - 64.0F));
  const auto gm = ctx.atlas.measure_wrapped(prof.greeting, type::ui, max_greet_w, FontStyle::regular);
  ctx.atlas.draw_wrapped(ctx.dl,
                         cx - std::min(gm.width, max_greet_w) * 0.5F,
                         cy + 28.0F,
                         prof.greeting,
                         type::ui,
                         th.subtext,
                         max_greet_w,
                         FontStyle::regular);

  // Starter suggestion pills
  float py = cy + 38.0F + gm.height + 16.0F;
  const float pill_w = std::min(340.0F, std::max(180.0F, timeline_rect.w - 64.0F));
  for (std::size_t i = 0; i < 3U && i < kQuickPrompts.size(); ++i) {
    const auto& qp = kQuickPrompts[i];
    const Rect r{cx - pill_w * 0.5F, py, pill_w, 34.0F};
    draw_button(
        ctx,
        r,
        qp.title,
        ButtonVariant::secondary,
        [&state, on_focus = cbs.on_set_focus, prompt = std::string{qp.prompt}]() {
          state.composer.set_text(prompt);
          if (on_focus) {
            on_focus(kChatComposerFocusId);
          }
        },
        qp.icon);
    py += 42.0F;
  }
}

void draw_approval_banner(UiCtx& ctx,
                          AgentBridge& bridge,
                          const PendingApprovalView& appr,
                          ChatViewState& state,
                          const ChatCallbacks& cbs,
                          Rect r) {
  const Theme& th = ctx.theme;
  const Color bg =
      th.dark ? lerp_color(th.surface, th.amber_soft, 0.44F) : lerp_color(th.surface, th.amber_soft, 0.52F);
  const Color border = lerp_color(th.line, th.amber, th.dark ? 0.38F : 0.32F);
  ctx.dl.rect(r, 10.0F, bg, border, 1.0F);

  const float bounce = state.pet_bounces[static_cast<std::size_t>(CompanionId::pebble)];
  draw_avatar_companion(ctx,
                        r.x + 21.0F,
                        r.center_y(),
                        22.0F,
                        CompanionId::pebble,
                        CompanionMood::guarding,
                        cbs.animate_companions,
                        bounce,
                        false);

  constexpr float kBtnH = 26.0F;
  constexpr float kApproveW = 74.0F;
  constexpr float kDenyW = 54.0F;
  const float btn_y = r.center_y() - kBtnH * 0.5F;
  const float approve_x = r.x + r.w - 10.0F - kApproveW;
  const float deny_x = approve_x - 6.0F - kDenyW;

  // Single terse line: Pebble · Write RELEASE_CHECKLIST.md
  const float tx = r.x + 38.0F;
  const float max_right_x = deny_x - 10.0F;
  const FontMetrics fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
  const float baseline_y = r.y + fm.baseline_offset_for_center(r.h);

  float cx = tx;
  const std::string_view guard_name = "Pebble";
  const float guard_w = ctx.atlas.measure_text(guard_name, type::ui, FontStyle::semibold);
  if (cx < max_right_x) {
    ctx.atlas.draw_text_baseline(ctx.dl,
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

  const std::string_view sep = " · ";
  const float sep_w = ctx.atlas.measure_text(sep, type::ui, FontStyle::regular);
  if (cx + sep_w < max_right_x) {
    ctx.atlas.draw_text_baseline(ctx.dl, cx, baseline_y, sep, type::ui, th.subtext, FontStyle::regular);
    cx += sep_w;
  }

  const std::string_view verb = terse_action_verb(appr.action_name);
  const float verb_w = ctx.atlas.measure_text(verb, type::ui, FontStyle::medium);
  if (cx < max_right_x) {
    ctx.atlas.draw_text_baseline(ctx.dl,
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
    ctx.atlas.draw_text_baseline(ctx.dl,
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
    const Rect tip_zone{r.x + 8.0F, r.y + 4.0F, std::max(24.0F, deny_x - r.x - 14.0F), r.h - 8.0F};
    if (ctx.is_hovered(tip_zone)) {
      ctx.set_tooltip(tip_zone, appr.reason);
    }
  }

  draw_button(ctx,
              Rect{deny_x, btn_y, kDenyW, kBtnH},
              "Deny",
              ButtonVariant::secondary,
              [&bridge, id = appr.id, toast_cb = ctx.on_show_toast]() {
                bridge.resolve_approval(id, false);
                trigger_toast(toast_cb, "Action denied");
              });

  draw_button(ctx,
              Rect{approve_x, btn_y, kApproveW, kBtnH},
              "Approve",
              ButtonVariant::primary,
              [&bridge, id = appr.id, toast_cb = ctx.on_show_toast]() {
                bridge.resolve_approval(id, true);
                trigger_toast(toast_cb, "Action approved");
              });
}

void draw_quick_prompt_popover(UiCtx& ctx,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect plus_btn_rect,
                               Rect area,
                               float open_t) {
  if (open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool interactive = state.quick_prompt_menu_open;
  if (interactive) {
    ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h},
                [&state]() { state.quick_prompt_menu_open = false; },
                CursorKind::arrow);
  }

  constexpr float kPopW = 284.0F;
  constexpr float kPopR = 12.0F;
  constexpr float kRowH = 38.0F;
  constexpr float kHeaderH = 30.0F;
  const float pop_w = std::min(kPopW, std::max(200.0F, area.w - 24.0F));
  const float pop_h = kHeaderH + static_cast<float>(kQuickPrompts.size()) * kRowH + 12.0F;
  const float px = std::round(
      std::clamp(plus_btn_rect.x, area.x + 12.0F, std::max(area.x + 12.0F, area.x + area.w - pop_w - 12.0F)));
  const float base_py = std::max(kTitlebarHeight + 8.0F, plus_btn_rect.y - pop_h - 10.0F);
  const Rect box{px, std::round(base_py + (1.0F - open_t) * 6.0F), pop_w, pop_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (interactive) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 box.x + 12.0F,
                                 box.y + 4.0F,
                                 kHeaderH - 4.0F,
                                 "QUICK PROMPTS",
                                 type::meta,
                                 th.muted,
                                 FontStyle::semibold);
  if (interactive) {
    draw_icon_button(
        ctx,
        Rect{box.x + box.w - 26.0F, box.y + 5.0F, 20.0F, 20.0F},
        IconKind::close,
        [&state]() { state.quick_prompt_menu_open = false; },
        "Close",
        false,
        10.5F,
        6.0F,
        widget_id("chat.quick_prompt.close"));
  }
  ctx.dl.divider(box.x + 1.0F, box.y + kHeaderH, box.w - 2.0F, th.line_soft, 1.0F);

  const float row_r = concentric_radius(kPopR, 6.0F);
  float y = box.y + kHeaderH + 5.0F;
  for (std::size_t qi = 0U; qi < kQuickPrompts.size(); ++qi) {
    const auto& item = kQuickPrompts[qi];
    const Rect row{box.x + 6.0F, y, box.w - 12.0F, kRowH - 2.0F};
    const bool hovered = interactive && ctx.is_hovered(row);
    const float row_hov = ctx.smooth(widget_id("chat.quick_prompt", qi), hovered ? 1.0F : 0.0F, 22.0F);
    if (row_hov > 0.005F) {
      ctx.dl.rect(row, row_r, th.hover.with_alpha(row_hov));
    }
    ctx.dl.icon(item.icon, row.x + 16.0F, row.center_y(), 14.0F, lerp_color(th.subtext, th.accent, row_hov));
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   row.x + 34.0F,
                                   row.y,
                                   row.h,
                                   item.title,
                                   type::ui,
                                   th.text,
                                   FontStyle::medium,
                                   row.w - 42.0F,
                                   true);
    if (interactive) {
      ctx.add_hit(
          row,
          [&state, on_focus = cbs.on_set_focus, text = std::string{item.prompt}]() {
            state.composer.set_text(text);
            state.quick_prompt_menu_open = false;
            if (on_focus) {
              on_focus(kChatComposerFocusId);
            }
          },
          CursorKind::pointer);
    }
    y += kRowH;
  }

  ctx.dl.set_opacity(prev_op);
}

[[nodiscard]] int effort_to_idx(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return 0;
    case ReasoningEffort::medium:
      return 1;
    case ReasoningEffort::high:
      return 2;
    case ReasoningEffort::xhigh:
      return 3;
  }
  return 2;
}

[[nodiscard]] ReasoningEffort idx_to_effort(int idx) noexcept {
  switch (idx) {
    case 0:
      return ReasoningEffort::low;
    case 1:
      return ReasoningEffort::medium;
    case 3:
      return ReasoningEffort::xhigh;
    default:
      return ReasoningEffort::high;
  }
}

void draw_composer_model_popover(UiCtx& ctx,
                                 AgentBridge& bridge,
                                 const AgentSnapshot& snap,
                                 ChatViewState& state,
                                 const ChatCallbacks& cbs,
                                 Rect chip_rect,
                                 Rect area,
                                 float open_t) {
  if (open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool interactive = state.model_menu_open;
  if (interactive) {
    ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h},
                [&state]() { state.model_menu_open = false; },
                CursorKind::arrow);
  }

  std::vector<std::string> models = snap.settings.available_models;
  if (models.empty()) {
    models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
  }
  if (!snap.settings.model_name.empty() && !std::ranges::contains(models, snap.settings.model_name)) {
    models.insert(models.begin(), snap.settings.model_name);
  }

  constexpr float kPopW = 264.0F;
  constexpr float kPopR = 12.0F;
  constexpr float kRowH = 29.0F;
  constexpr float kEffortBlockH = 62.0F;
  constexpr float kFooterH = 34.0F;
  const float pop_w = std::min(kPopW, std::max(216.0F, area.w - 24.0F));
  const float list_h = std::min(180.0F, static_cast<float>(models.size()) * kRowH);
  const float pop_h = 26.0F + list_h + 10.0F + kEffortBlockH + kFooterH;
  const float px = std::round(std::clamp(chip_rect.x + chip_rect.w - pop_w,
                                         area.x + 12.0F,
                                         std::max(area.x + 12.0F, area.x + area.w - pop_w - 12.0F)));
  const float base_py = std::max(kTitlebarHeight + 8.0F, chip_rect.y - pop_h - 10.0F);
  const Rect box{px, std::round(base_py + (1.0F - open_t) * 6.0F), pop_w, pop_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (interactive) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  float y = box.y + 9.0F;
  ctx.atlas.draw_text(ctx.dl, box.x + 12.0F, y, "MODEL", type::meta, th.muted, FontStyle::semibold);
  y += 18.0F;

  const auto apply_model_effort = [&bridge, cb = cbs.on_set_model_and_effort](std::string model, ReasoningEffort eff) {
    if (cb) {
      cb(std::move(model), eff);
    } else {
      bridge.set_model_and_effort(std::move(model), eff);
    }
  };

  const float row_r = concentric_radius(kPopR, 6.0F);
  for (std::size_t i = 0U; i < models.size() && y + kRowH <= box.y + 27.0F + list_h + 1.0F; ++i) {
    const std::string& m = models[i];
    const Rect row{box.x + 6.0F, y, box.w - 12.0F, kRowH};
    const bool active = (m == snap.settings.model_name);
    const bool hov = interactive && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("chat.model_pop.row", i), (!active && hov) ? 1.0F : 0.0F, 22.0F);
    if (active) {
      ctx.dl.rect(row, row_r, th.accent_soft);
    } else if (hov_t > 0.005F) {
      ctx.dl.rect(row, row_r, th.hover.with_alpha(hov_t));
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   row.x + 10.0F,
                                   row.y,
                                   row.h,
                                   m,
                                   type::ui,
                                   active ? th.accent : th.text,
                                   active ? FontStyle::semibold : FontStyle::regular,
                                   std::max(40.0F, row.w - 32.0F),
                                   true);
    if (active) {
      ctx.dl.icon(IconKind::check, row.x + row.w - 13.0F, row.center_y(), 12.0F, th.accent);
    }
    if (interactive) {
      ctx.add_hit(
          row,
          [apply_model_effort, &state, m, eff = snap.settings.reasoning_effort, toast = ctx.on_show_toast]() {
            apply_model_effort(m, eff);
            state.model_menu_open = false;
            trigger_toast(toast, std::format("Model: {}", m));
          },
          CursorKind::pointer);
    }
    y += kRowH;
  }

  y += 5.0F;
  ctx.dl.divider(box.x + 1.0F, y, box.w - 2.0F, th.line_soft, 1.0F);
  y += 9.0F;

  ctx.atlas.draw_text(ctx.dl, box.x + 12.0F, y, "REASONING EFFORT", type::meta, th.muted, FontStyle::semibold);
  y += 18.0F;

  static constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Med", "High", "XHigh"};
  draw_segmented_control(
      ctx,
      Rect{box.x + 10.0F, y, box.w - 20.0F, 26.0F},
      kEffortLabels,
      effort_to_idx(snap.settings.reasoning_effort),
      [apply_model_effort, model = snap.settings.model_name, toast = ctx.on_show_toast](int idx) {
        const ReasoningEffort eff = idx_to_effort(idx);
        apply_model_effort(model, eff);
        trigger_toast(toast, std::format("Effort: {}", effort_label(eff)));
      },
      type::meta,
      widget_id("chat.composer.effort"));

  const Rect foot{box.x + 1.0F, box.y + box.h - kFooterH, box.w - 2.0F, kFooterH - 1.0F};
  ctx.dl.divider(foot.x, foot.y, foot.w, th.line_soft, 1.0F);
  const bool fhov = interactive && ctx.is_hovered(foot);
  const float fhov_t = ctx.smooth(widget_id("chat.model_pop.foot"), fhov ? 1.0F : 0.0F, 22.0F);
  if (fhov_t > 0.005F) {
    ctx.dl.rect_radii(foot, 0.0F, 0.0F, kPopR - 1.0F, kPopR - 1.0F, th.hover.with_alpha(fhov_t));
  }
  ctx.dl.icon(IconKind::sliders, foot.x + 16.0F, foot.center_y(), 12.5F, lerp_color(th.muted, th.accent, fhov_t));
  ctx.atlas.draw_text_centered_y(ctx.dl,
                                 foot.x + 29.0F,
                                 foot.y,
                                 foot.h,
                                 "Model Defaults & Budget…",
                                 type::label,
                                 lerp_color(th.subtext, th.accent, fhov_t),
                                 FontStyle::medium);
  if (interactive) {
    ctx.add_hit(
        foot,
        [&state, open_settings = cbs.on_open_model_settings]() {
          state.model_menu_open = false;
          if (open_settings) {
            open_settings("default_model");
          }
        },
        CursorKind::pointer);
  }

  ctx.dl.set_opacity(prev_op);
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

TextEditor* active_editor(ChatViewState& state, std::uint64_t focus_id) noexcept {
  if (focus_id == kChatComposerFocusId) {
    return &state.composer;
  }
  if (state.search_open && focus_id == kChatSearchFocusId) {
    return &state.search_editor;
  }
  return nullptr;
}

bool submit_chat_composer(AgentBridge& bridge, ChatViewState& state) {
  const std::string trimmed = trim_whitespace(state.composer.text());
  if (trimmed.empty()) {
    return false;
  }
  const bool sent = !state.replying_to_text.empty()
                        ? bridge.send_message_with_reply(trimmed, state.replying_to_sender, state.replying_to_text)
                        : bridge.send_message(trimmed);
  if (!sent) {
    return false;
  }
  state.composer.clear();
  state.replying_to_sender.clear();
  state.replying_to_text.clear();
  state.quick_prompt_menu_open = false;
  state.model_menu_open = false;
  state.scroll.scroll_to_bottom(false);
  return true;
}

void render_chat_view(UiCtx& ctx,
                      AgentBridge& bridge,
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

  // Reset scroll pinning and per-message layout cache cleanly when switching rooms.
  const bool conv_switched = (state.last_conversation_id != snap.active_conversation_id);
  if (conv_switched) {
    state.last_conversation_id = snap.active_conversation_id;
    state.msg_cache.clear();
    state.scroll.scroll_to_bottom(true);
    state.quick_prompt_menu_open = false;
    state.model_menu_open = false;
  }

  // Pure minimalist conversation canvas.
  ctx.dl.rect(area, 0.0F, th.bg);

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
  const bool composer_focused = (ctx.active_focus_id == kChatComposerFocusId);
  const bool show_model_chip = col_max_w >= 340.0F;
  const bool show_ctx_ring = col_max_w >= 390.0F;
  const std::string model_chip_text = compact_model_label(snap.settings.model_name);
  const float model_chip_w =
      show_model_chip ? std::min(132.0F, ctx.atlas.measure_text(model_chip_text, type::meta, FontStyle::medium) + 26.0F)
                      : 0.0F;
  const float ctx_ring_reserve = show_ctx_ring ? 26.0F : 0.0F;
  const float editor_left_pad = 42.0F;
  const float editor_right_pad = 44.0F + (show_model_chip ? model_chip_w + 8.0F + ctx_ring_reserve : 0.0F);
  const float editor_w = std::max(80.0F, col_max_w - editor_left_pad - editor_right_pad);

  const std::string composer_display =
      composer_focused ? state.composer.display_text() : std::string{state.composer.text()};
  const auto composer_lines = ctx.atlas.wrap_text(composer_display, type::body, std::max(40.0F, editor_w - 4.0F));
  const std::size_t clamped_lines = std::clamp<std::size_t>(composer_lines.size(), 1U, 5U);
  const float composer_line_h = ctx.atlas.line_height(type::body, FontStyle::regular);
  const float editor_h = std::max(30.0F, static_cast<float>(clamped_lines) * composer_line_h + 6.0F);
  const bool has_quote_reply = !state.replying_to_text.empty();
  const float quote_bar_h = has_quote_reply ? 38.0F : 0.0F;
  const float composer_h = (clamped_lines == 1U && !has_quote_reply)
                               ? kComposerSingleLineH
                               : std::max(kComposerSingleLineH, editor_h + 14.0F + quote_bar_h);

  constexpr float kBottomPad = 14.0F;
  const Rect composer_rect{col_x, area.y + area.h - kBottomPad - composer_h, col_max_w, composer_h};

  float bottom_stack_top = composer_rect.y;
  const bool approval_inlined =
      snap.pending_approval.has_value() && has_inline_parallel_approval(snap, snap.pending_approval->id);
  const bool show_bottom_approval = snap.pending_approval.has_value() && !approval_inlined;
  std::optional<Rect> approval_rect{};
  if (show_bottom_approval) {
    approval_rect = Rect{col_x, composer_rect.y - 8.0F - kApprovalBarHeight, col_max_w, kApprovalBarHeight};
    bottom_stack_top = approval_rect->y;
  }

  // Never triple-stack bottom chrome: hide the redundant waiting banner whenever an approval gate is active.
  const bool show_waiting_pill =
      !snap.pending_approval.has_value() && (snap.busy || !snap.waiting_agent_banner.empty());
  const float timeline_top = area.y + kHeaderBarHeight + (state.search_open ? kSearchStripHeight : 0.0F);
  const Rect timeline_rect{area.x, timeline_top, area.w, std::max(60.0F, bottom_stack_top - timeline_top - 8.0F)};
  ctx.register_scroll_region(timeline_rect, &state.scroll);

  // Advance any active Parallel Run replay clocks before measuring so layout and draw agree exactly.
  for (const auto& msg : snap.messages) {
    if (msg.streaming) {
      ctx.request_frame(FrameDemand::active);
    }
    if (msg.kind == ChatItemKind::parallel_run && msg.parallel_run.has_value()) {
      if (const auto it = state.parallel_runs.find(msg.id); it != state.parallel_runs.end()) {
        step_parallel_run_ui(it->second, *msg.parallel_run, ctx.dt_sec);
        if (it->second.replay_active) {
          ctx.request_frame(FrameDemand::active);
        }
      }
    }
  }
  if (snap.busy) {
    ctx.request_frame(FrameDemand::ambient);
  }

  // -------------------------------------------------------------------------
  // 2. Filter & Measure Timeline Items (exact bounds before first draw!)
  // -------------------------------------------------------------------------
  const std::string search_query = state.search_open ? trim_whitespace(state.search_editor.text()) : std::string{};
  auto agent_md_style = md::MarkdownStyle::for_agent(th);
  agent_md_style.code_line_numbers = cbs.code_line_numbers;
  agent_md_style.collapse_long_code = cbs.collapse_long_code;
  const auto user_md_style = md::MarkdownStyle::for_user_bubble(th);

  std::vector<MeasuredItem> items;
  items.reserve(snap.messages.size());
  constexpr float kTopContentPad = 20.0F;
  const float bottom_content_pad = show_waiting_pill ? 48.0F : 16.0F;
  float cursor_y = kTopContentPad;

  for (const auto& msg : snap.messages) {
    if (!matches_search(msg, search_query)) {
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
                                           cbs.message_details);
    cursor_y += m.date_h;
    m.content_y = cursor_y;
    cursor_y += m.content_h;
    items.push_back(std::move(m));
  }

  const float total_content_h = cursor_y + bottom_content_pad;
  state.scroll.set_bounds(total_content_h, timeline_rect.h);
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

      // Optional centered Date / Time Divider with whisper flanking hairlines
      if (item.date_h > 0.0F) {
        const float max_lbl_w = std::max(40.0F, col_max_w - 48.0F);
        const float tw = std::min(ctx.atlas.measure_text(msg.date_group, type::meta, FontStyle::medium), max_lbl_w);
        const float tx = col_x + (col_max_w - tw) * 0.5F;
        const float line_y = std::floor(date_y + (item.date_h - 4.0F) * 0.5F) + 0.5F;
        const Color rule_col = th.line_soft.with_alpha(th.dark ? 0.72F : 0.85F);
        const float left_w = tx - 14.0F - col_x;
        if (left_w > 16.0F) {
          ctx.dl.divider(col_x, line_y, left_w, rule_col, 1.0F);
          ctx.dl.divider(tx + tw + 14.0F, line_y, left_w, rule_col, 1.0F);
        }
        ctx.atlas.draw_text_centered_y(ctx.dl,
                                       tx,
                                       date_y + 2.0F,
                                       item.date_h - 6.0F,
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

        const Color b_border = lerp_color(th.bubble_user_border, th.line_strong, 0.35F * copy_alpha);
        ctx.dl.rect_radii(bubble, 16.0F, 16.0F, 5.0F, 16.0F, th.bubble_user, b_border, 1.0F);
        if (th.dark) {
          ctx.dl.divider(bubble.x + 15.0F, bubble.y + 1.0F, std::max(0.0F, bubble.w - 30.0F), th.top_highlight, 1.0F);
        }

        float body_y = bubble.y + 11.0F;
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
          const auto paint_opts = build_message_paint_options(
              state, *item.cached_md, msg, item.content_y, body_y - screen_y, ctx.time_sec, cbs.stream_reveal);
          md::paint_markdown(ctx, item.cached_md->layout, user_md_style, bubble.x + 16.0F, body_y, paint_opts);
        }

        const bool tall_bubble = bubble.h >= 56.0F;

        // Quiet timestamp optically aligned to left of bubble bottom line (cross-fades on 1-line bubbles to avoid Copy collision)
        if (!msg.timestamp_label.empty()) {
          const float ts_alpha = tall_bubble ? 1.0F : (1.0F - copy_alpha);
          if (ts_alpha > 0.01F) {
            const float ts_w = ctx.atlas.measure_text(msg.timestamp_label, type::meta, FontStyle::regular);
            const float ts_x = bubble.x - ts_w - 10.0F;
            if (ts_x >= col_x) {
              const Color ts_col = lerp_color(faint_text_color(th), th.muted, copy_alpha);
              const float prev_op = ctx.dl.opacity();
              ctx.dl.set_opacity(prev_op * ts_alpha);
              ctx.atlas.draw_text_centered_y(ctx.dl,
                                             ts_x,
                                             bubble.y + bubble.h - 21.0F,
                                             16.0F,
                                             msg.timestamp_label,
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
        const auto& prof = companion_profile(msg.speaker);
        const auto sp_idx = static_cast<std::size_t>(msg.speaker);
        const float bounce = sp_idx < state.pet_bounces.size() ? state.pet_bounces[sp_idx] : 0.0F;
        const CompanionMood mood = msg.streaming ? CompanionMood::thinking : CompanionMood::idle;

        const float av_cx = col_x + 14.0F;
        const float av_cy = screen_y + 15.0F;
        draw_avatar_companion(ctx, av_cx, av_cy, 28.0F, msg.speaker, mood, cbs.animate_companions, bounce, false);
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
        const float name_w = ctx.atlas.measure_text(prof.name, type::ui, FontStyle::semibold);
        ctx.atlas.draw_text_baseline(ctx.dl, msg_x, hdr_baseline, prof.name, type::ui, th.text, FontStyle::semibold);
        float hx = msg_x + name_w + 8.0F;
        if (!msg.timestamp_label.empty()) {
          ctx.atlas
              .draw_text_baseline(ctx.dl, hx, hdr_baseline, msg.timestamp_label, type::meta, th.muted, FontStyle::regular);
          hx += ctx.atlas.measure_text(msg.timestamp_label, type::meta, FontStyle::regular) + 8.0F;
        }
        if (msg.streaming) {
          const float pulse = 0.45F + 0.55F * std::abs(std::sin(ctx.time_sec * 3.8F));
          ctx.dl.circle(hx + 4.0F, screen_y + 9.0F, 3.0F, th.accent.with_alpha(pulse));
          ctx.atlas
              .draw_text_baseline(ctx.dl, hx + 11.0F, hdr_baseline, "responding…", type::meta, th.accent, FontStyle::medium);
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
          const auto paint_opts = build_message_paint_options(
              state, *item.cached_md, msg, item.content_y, body_y - screen_y, ctx.time_sec, cbs.stream_reveal);
          if (msg.streaming) {
            ctx.push_clip(Rect{body_rect.x - 2.0F, body_rect.y - 2.0F, body_rect.w + 4.0F, body_rect.h + 6.0F});
          }
          md::paint_markdown(ctx, item.cached_md->layout, agent_md_style, body_rect.x, body_y, paint_opts);
          if (msg.streaming) {
            draw_streaming_caret(ctx, item.cached_md->layout, body_rect.x, body_y);
            ctx.pop_clip();
          }
        }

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
            const Color rest_bg = th.dark ? hex(0xFFFFFF, 0.032F) : th.surface;
            const Color active_hov_bg = lerp_color(rv.soft_bg, rv.accent, th.dark ? 0.14F : 0.08F);
            const Color bg = rx.user_reacted ? lerp_color(rv.soft_bg, active_hov_bg, chip_hov)
                                             : lerp_color(rest_bg, th.hover, chip_hov);
            const Color border = rx.user_reacted ? lerp_color(rv.soft_border, rv.accent, 0.35F * chip_hov)
                                                 : lerp_color(th.line_soft, th.line, chip_hov);
            const Color icon_col = rx.user_reacted ? rv.accent : lerp_color(th.subtext, rv.accent, chip_hov);
            const Color cnt_col = rx.user_reacted ? rv.active_text : lerp_color(th.subtext, th.text, chip_hov);
            ctx.dl.pill(chip, bg, border, 1.0F);
            ctx.dl.icon(rv.icon, chip.x + 10.0F + kRxIcon * 0.5F, chip.center_y(), kRxIcon, icon_col, 0.0F, rx.user_reacted);
            ctx.atlas.draw_text_centered_y(
                ctx.dl, chip.x + 10.0F + kRxIcon + 5.5F, chip.y, chip.h, cnt, type::meta, cnt_col, FontStyle::medium);
            ctx.add_hit(
                chip,
                [&bridge, id = msg.id, k = rx.key]() { bridge.toggle_reaction(id, k); },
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

      // ---- Parallel Run Living Execution Tree Card ----
      if (msg.kind == ChatItemKind::parallel_run && msg.parallel_run.has_value()) {
        auto& ui = state.parallel_runs[msg.id];
        const Rect card{col_x + (col_max_w - item.card_w) * 0.5F, screen_y, item.card_w, item.card_h};
        render_parallel_run_card(ctx, bridge, *msg.parallel_run, ui, card, cbs.animate_companions);
        continue;
      }

      // ---- Unified Non-Merged Timeline Invocation (peer_message A -> B, routine_trigger, agenda_turn, tool_trace) ----
      {
        const Rect card{col_x, screen_y, item.card_w, item.card_h};
        draw_invocation_row(ctx, state, msg, card, cbs.animate_companions);
      }
    }

    // Top-edge whisper dissolve scrim right beneath docked header (or search strip) when scrolled.
    if (state.scroll.scroll_y > 2.0F) {
      const float scrim_alpha = std::clamp(state.scroll.scroll_y / 24.0F, 0.0F, 1.0F);
      ctx.dl.rect_gradient(Rect{area.x, timeline_top, area.w, 14.0F},
                           0.0F,
                           th.bg.with_alpha(scrim_alpha),
                           th.bg.with_alpha(0.0F));
    }

    // Draw deferred floating hover action bars above all bubbles & top scrim within the timeline clip.
    for (const auto& bar : pending_hover_bars) {
      draw_floating_hover_bar(ctx, bridge, state, cbs, bar, min_hover_bar_y);
    }
  }

  ctx.pop_clip();

  // Sleek auto-thinning scrollbar along right edge of timeline.
  draw_scrollbar(ctx, timeline_rect, state.scroll, kChatScrollId);

  // -------------------------------------------------------------------------
  // 4. Docked 48px Flat Top Header & Optional Docked Search Strip
  // -------------------------------------------------------------------------
  const Rect header_rect{area.x, area.y, area.w, kHeaderBarHeight};
  ctx.dl.rect(header_rect, 0.0F, th.bg);
  ctx.dl.divider(header_rect.x, header_rect.y + header_rect.h - 1.0F, header_rect.w, th.line, 1.0F);

  constexpr float kHdrBtn = 28.0F;
  const float btn_y = header_rect.y + (header_rect.h - kHdrBtn) * 0.5F;
  const Rect inspector_btn{header_rect.x + header_rect.w - 10.0F - kHdrBtn, btn_y, kHdrBtn, kHdrBtn};
  const Rect search_btn{inspector_btn.x - 4.0F - kHdrBtn, btn_y, kHdrBtn, kHdrBtn};

  // Smoothly slide in a left Chats sidebar toggle whenever the sidebar is collapsed or in compact drawer mode.
  const float sb_toggle_t =
      std::clamp(ctx.smooth(kChatHeaderSbToggleId, cbs.show_sidebar_toggle ? 1.0F : 0.0F, 22.0F), 0.0F, 1.0F);
  const float left_shift = std::round(sb_toggle_t * 34.0F);
  if (sb_toggle_t > 0.02F) {
    const Rect sidebar_btn{header_rect.x + 10.0F, btn_y, kHdrBtn, kHdrBtn};
    const float prev_op = ctx.dl.opacity();
    ctx.dl.set_opacity(prev_op * sb_toggle_t);
    draw_icon_button(
        ctx,
        sidebar_btn,
        IconKind::sidebar_left,
        [toggle = cbs.on_toggle_sidebar]() {
          if (toggle) {
            toggle();
          }
        },
        cbs.sidebar_open ? "Hide chats (Ctrl+B)" : "Show chats (Ctrl+B)",
        cbs.sidebar_open,
        14.5F,
        8.0F,
        widget_id("chat.hdr.sidebar"));
    ctx.dl.set_opacity(prev_op);
  }

  const float header_av_cx = header_rect.x + 28.0F + left_shift;
  const float header_av_cy = header_rect.center_y();
  const bool use_channel_icon =
      (active_conv != nullptr && (active_conv->kind == ConversationKind::channel || !active_conv->avatar_companion));
  if (use_channel_icon) {
    draw_avatar_channel(ctx, header_av_cx, header_av_cy, 24.0F, false);
  } else {
    const CompanionId cid = (active_conv != nullptr && active_conv->avatar_companion.has_value())
                                ? *active_conv->avatar_companion
                                : snap.lead_companion;
    const auto idx = static_cast<std::size_t>(cid);
    const float bounce = idx < state.pet_bounces.size() ? state.pet_bounces[idx] : 0.0F;
    draw_avatar_companion(ctx,
                          header_av_cx,
                          header_av_cy,
                          24.0F,
                          cid,
                          snap.active_mood,
                          cbs.animate_companions,
                          bounce,
                          false);
    const Rect av_hit{header_av_cx - 14.0F, header_av_cy - 14.0F, 28.0F, 28.0F};
    ctx.add_hit(
        av_hit,
        [&state,
         idx,
         cid,
         open_agent = cbs.on_open_agent,
         is_dm = (active_conv != nullptr && active_conv->kind == ConversationKind::employee_dm)]() {
          if (idx < state.pet_bounces.size()) {
            state.pet_bounces[idx] = 1.0F;
          }
          if (is_dm && open_agent) {
            open_agent(cid);
          }
        },
        CursorKind::pointer);
  }

  // Title (14px semibold) + 8px gap + muted secondary label (12px) on one shared baseline
  const float title_x = header_rect.x + 48.0F + left_shift;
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

  if (!active_subtitle.empty()) {
    const float sub_x = title_x + std::min(natural_title_w, title_avail) + 8.0F;
    if (sub_x + 36.0F < max_left_x) {
      ctx.atlas.draw_text_baseline(ctx.dl,
                                   sub_x,
                                   hdr_baseline,
                                   active_subtitle,
                                   type::label,
                                   th.muted,
                                   FontStyle::regular,
                                   max_left_x - sub_x,
                                   true);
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
      cbs.inspector_open ? "Hide inspector (Ctrl+I)" : "Show inspector (Ctrl+I)",
      cbs.inspector_open,
      14.5F,
      8.0F,
      widget_id("chat.hdr.inspector"));

  // Optional docked search bar cleanly below the 48px top header
  if (state.search_open) {
    const Rect strip{area.x, area.y + kHeaderBarHeight, area.w, kSearchStripHeight};
    ctx.dl.rect(strip, 0.0F, th.bg);
    ctx.dl.divider(strip.x, strip.y + strip.h - 1.0F, strip.w, th.line_soft, 1.0F);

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

  // -------------------------------------------------------------------------
  // 5. Floating Waiting / Busy Pill & Scroll-to-Bottom FAB
  // -------------------------------------------------------------------------
  if (show_waiting_pill) {
    const std::string text = snap.busy ? snap.status_line : snap.waiting_agent_banner;
    const float tw = ctx.atlas.measure_text(text, type::label, FontStyle::medium);
    const float wp_w = std::min(col_max_w - 60.0F, tw + 42.0F);
    const Rect wp{area.x + (area.w - wp_w) * 0.5F, bottom_stack_top - 42.0F, wp_w, 32.0F};
    const float hov = ctx.smooth(widget_id("chat.waiting.pill"), ctx.is_hovered(wp) ? 1.0F : 0.0F, 18.0F);
    whisper_shadow(ctx, wp, 16.0F);
    ctx.dl.pill(wp, lerp_color(th.raised, th.hover, hov), th.line, 1.0F);

    if (snap.busy) {
      const float spin = std::fmod(ctx.time_sec * 0.85F, 1.0F);
      ctx.dl.progress_ring(wp.x + 17.0F,
                           wp.center_y(),
                           6.0F,
                           0.25F + 0.55F * std::abs(std::sin(spin * 3.14159F)),
                           1.8F,
                           th.line,
                           th.accent);
    } else {
      ctx.dl.icon(IconKind::arrow_down, wp.x + 17.0F, wp.center_y(), 12.5F, th.subtext);
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   wp.x + 30.0F,
                                   wp.y,
                                   wp.h,
                                   text,
                                   type::label,
                                   th.text,
                                   FontStyle::medium,
                                   wp.w - 42.0F,
                                   true);
    ctx.add_hit(wp, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
  }

  if (!state.scroll.is_at_bottom(12.0F)) {
    const bool any_streaming = snap.busy || std::ranges::any_of(snap.messages, [](const ChatMessage& m) {
                                 return m.streaming;
                               });
    if (any_streaming) {
      constexpr std::string_view kNewLabel = "New content";
      const float lw = ctx.atlas.measure_text(kNewLabel, type::meta, FontStyle::semibold);
      const float pill_w = lw + 34.0F;
      const float pill_h = 30.0F;
      const float pill_x = std::min(area.x + area.w - pill_w - 16.0F, col_x + col_max_w - pill_w);
      const float pill_y = bottom_stack_top - pill_h - 10.0F;
      const Rect pill{pill_x, pill_y, pill_w, pill_h};
      const bool hov = ctx.is_hovered(pill);
      const float hov_t = ctx.smooth(widget_id("chat.scroll_fab"), hov ? 1.0F : 0.0F, 18.0F);
      whisper_shadow(ctx, pill, pill_h * 0.5F);
      ctx.dl.pill(pill, lerp_color(th.accent, th.accent_hover, hov_t));
      ctx.dl.icon(IconKind::arrow_down, pill.x + 14.0F, pill.center_y(), 12.5F, th.on_accent);
      ctx.atlas.draw_text_centered_y(ctx.dl, pill.x + 24.0F, pill.y, pill.h, kNewLabel, type::meta, th.on_accent, FontStyle::semibold);
      ctx.add_hit(pill, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
    } else {
      const float fab_size = 34.0F;
      const float fab_x = std::min(area.x + area.w - fab_size - 16.0F, col_x + col_max_w - fab_size);
      const float fab_y = bottom_stack_top - fab_size - 10.0F;
      const Rect fab{fab_x, fab_y, fab_size, fab_size};
      const bool hov = ctx.is_hovered(fab);
      const float fab_hov = ctx.smooth(widget_id("chat.scroll_fab"), hov ? 1.0F : 0.0F, 18.0F);
      whisper_shadow(ctx, fab, fab_size * 0.5F);
      ctx.dl.circle(fab.center_x(),
                    fab.center_y(),
                    fab_size * 0.5F,
                    lerp_color(th.raised, th.hover, fab_hov),
                    th.line,
                    1.0F);
      ctx.dl.icon(IconKind::arrow_down, fab.center_x(), fab.center_y(), 14.0F, th.text);
      if (hov) {
        ctx.set_tooltip(fab, "Jump to latest");
      }
      ctx.add_hit(fab, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
    }
  }

  // -------------------------------------------------------------------------
  // 6. Interactive Permission Approval Banner (when pending)
  // -------------------------------------------------------------------------
  if (approval_rect.has_value() && snap.pending_approval.has_value()) {
    draw_approval_banner(ctx, bridge, *snap.pending_approval, state, cbs, *approval_rect);
  }

  // -------------------------------------------------------------------------
  // 7. Clean 44px Rounded Pill / Multi-Line Composer Bar
  // -------------------------------------------------------------------------
  const float comp_radius = (clamped_lines == 1U && !has_quote_reply) ? (composer_h * 0.5F) : 16.0F;
  const float comp_focus_t = ctx.smooth(widget_id("chat.composer.focus"), composer_focused ? 1.0F : 0.0F, 20.0F);
  const float comp_hov_t = ctx.smooth(widget_id("chat.composer.hov"), ctx.is_hovered(composer_rect) ? 1.0F : 0.0F, 18.0F);
  if (comp_focus_t > 0.005F) {
    const float halo_pad = 2.0F * (0.5F + 0.5F * comp_focus_t);
    ctx.dl.rect(composer_rect.expanded(halo_pad, halo_pad),
                comp_radius + halo_pad,
                th.accent.with_alpha((th.dark ? 0.20F : 0.10F) * comp_focus_t));
  }
  const Color comp_border =
      lerp_color(lerp_color(th.line, th.line_strong, comp_hov_t), th.accent_line, comp_focus_t);
  ctx.dl.rect(composer_rect, comp_radius, th.input_bg, comp_border, 1.0F + 0.35F * comp_focus_t);

  float row_top = composer_rect.y + (has_quote_reply ? 8.0F : 5.0F);
  if (has_quote_reply) {
    const Rect qbar{composer_rect.x + 12.0F, row_top, composer_rect.w - 24.0F, 32.0F};
    ctx.dl.rect(qbar, 10.0F, th.panel, th.line_soft, 1.0F);
    ctx.dl.icon(IconKind::reply, qbar.x + 14.0F, qbar.center_y(), 11.5F, th.accent);

    const std::string prefix = std::format("Replying to {}: ", state.replying_to_sender);
    const float pw = ctx.atlas.measure_text(prefix, type::label, FontStyle::semibold);
    const float qx = qbar.x + 25.0F;
    const float max_qw = std::max(40.0F, qbar.w - 54.0F);
    ctx.atlas
        .draw_text_centered_y(ctx.dl, qx, qbar.y, qbar.h, prefix, type::label, th.accent, FontStyle::semibold, max_qw, true);
    if (pw < max_qw) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     qx + pw,
                                     qbar.y,
                                     qbar.h,
                                     state.replying_to_text,
                                     type::label,
                                     th.subtext,
                                     FontStyle::regular,
                                     max_qw - pw,
                                     true);
    }
    draw_icon_button(
        ctx,
        Rect{qbar.x + qbar.w - 24.0F, qbar.center_y() - 9.0F, 18.0F, 18.0F},
        IconKind::close,
        [&state]() {
          state.replying_to_sender.clear();
          state.replying_to_text.clear();
        },
        "Cancel reply",
        false,
        10.5F,
        9.0F);
    row_top += quote_bar_h;
  }

  const float controls_cy = composer_rect.y + composer_rect.h - 22.0F;
  const Rect plus_btn{composer_rect.x + 8.0F, controls_cy - 14.0F, 28.0F, 28.0F};
  draw_icon_button(
      ctx,
      plus_btn,
      IconKind::plus,
      [&state]() {
        state.quick_prompt_menu_open = !state.quick_prompt_menu_open;
        if (state.quick_prompt_menu_open) {
          state.model_menu_open = false;
        }
      },
      "Quick prompts",
      state.quick_prompt_menu_open,
      14.5F,
      14.0F);

  const Rect send_btn{composer_rect.x + composer_rect.w - 37.0F, controls_cy - 15.0F, 30.0F, 30.0F};
  Rect model_chip_rect{};
  const float chip_vis_t = ctx.smooth(widget_id("chat.composer.chip_vis"), show_model_chip ? 1.0F : 0.0F, 20.0F);
  const float ring_vis_t =
      ctx.smooth(widget_id("chat.composer.ring_vis"), (show_model_chip && show_ctx_ring) ? 1.0F : 0.0F, 20.0F);
  const float comp_chip_w =
      std::min(132.0F, ctx.atlas.measure_text(model_chip_text, type::meta, FontStyle::medium) + 26.0F);
  if (chip_vis_t > 0.02F) {
    // 1. Clickable Model & Effort Chip (smoothly fades across narrow resize widths)
    const float prev_op = ctx.dl.opacity();
    if (chip_vis_t < 0.995F) {
      ctx.dl.set_opacity(prev_op * chip_vis_t);
    }
    const Rect chip{send_btn.x - 8.0F - comp_chip_w, controls_cy - 11.0F, comp_chip_w, 22.0F};
    model_chip_rect = chip;
    const bool chip_hov = show_model_chip && ctx.is_hovered(chip);
    const float chip_t =
        ctx.smooth(widget_id("chat.composer.model_chip"), (chip_hov || state.model_menu_open) ? 1.0F : 0.0F, 18.0F);
    const Color chip_bg = state.model_menu_open ? th.accent_soft : lerp_color(th.panel, th.hover, chip_t);
    const Color chip_border = state.model_menu_open ? th.accent_line : Color{0.0F, 0.0F, 0.0F, 0.0F};
    ctx.dl.pill(chip, chip_bg, chip_border, state.model_menu_open ? 1.0F : 0.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   chip.x + 8.0F,
                                   chip.y,
                                   chip.h,
                                   model_chip_text,
                                   type::meta,
                                   state.model_menu_open ? th.accent : lerp_color(th.muted, th.text, chip_t),
                                   FontStyle::medium,
                                   std::max(24.0F, chip.w - 22.0F),
                                   true);
    ctx.dl.icon(IconKind::chevron_down,
                chip.x + chip.w - 9.0F,
                chip.center_y(),
                9.5F,
                state.model_menu_open ? th.accent : lerp_color(th.muted, th.subtext, chip_t));
    if (chip_hov && !state.model_menu_open) {
      ctx.set_tooltip(chip,
                      std::format("{} · {} effort (click to switch)",
                                  snap.settings.model_name,
                                  effort_label(snap.settings.reasoning_effort)));
    }
    if (show_model_chip) {
      ctx.add_hit(
          chip,
          [&state]() {
            state.model_menu_open = !state.model_menu_open;
            if (state.model_menu_open) {
              state.quick_prompt_menu_open = false;
            }
          },
          CursorKind::pointer);
    }
    ctx.dl.set_opacity(prev_op);

    // 2. Context Usage Progress Ring beside model chip (track latest main conversation message, not sub-run deltas)
    if (ring_vis_t > 0.02F) {
      const float prev_ring_op = ctx.dl.opacity();
      if (ring_vis_t < 0.995F) {
        ctx.dl.set_opacity(prev_ring_op * ring_vis_t);
      }
      std::uint64_t ctx_used = 0U;
      for (const auto& m : std::views::reverse(snap.messages)) {
        if (m.kind == ChatItemKind::message && m.ctx_used_tokens > 0U) {
          ctx_used = m.ctx_used_tokens;
          break;
        }
      }
      if (ctx_used == 0U) {
        for (const auto& m : std::views::reverse(snap.messages)) {
          if (m.ctx_used_tokens > 0U) {
            ctx_used = m.ctx_used_tokens;
            break;
          }
        }
      }
      const std::uint64_t ctx_budget = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
      const float ctx_ratio = std::clamp(
          static_cast<float>(static_cast<double>(ctx_used) / static_cast<double>(ctx_budget)), 0.0F, 1.0F);
      const Rect ring_r{chip.x - 24.0F, controls_cy - 10.0F, 20.0F, 20.0F};
      const bool ring_hov = show_ctx_ring && ctx.is_hovered(ring_r);
      const Color ring_fg = (ctx_ratio > 0.90F) ? th.red : ((ctx_ratio > 0.70F) ? th.amber : th.accent);
      if (ring_hov) {
        ctx.dl.circle(ring_r.center_x(), ring_r.center_y(), 10.0F, th.hover);
      }
      ctx.dl.progress_ring(ring_r.center_x(),
                           ring_r.center_y(),
                           6.5F,
                           std::max(ctx_used > 0U ? 0.04F : 0.0F, ctx_ratio),
                           2.0F,
                           th.line_strong,
                           ring_fg);
      if (ring_hov) {
        ctx.set_tooltip(ring_r,
                        std::format("{} / {} tokens ({:.0f}%)",
                                    format_tokens_compact(ctx_used),
                                    format_tokens_compact(ctx_budget),
                                    static_cast<double>(ctx_ratio) * 100.0));
      }
      ctx.dl.set_opacity(prev_ring_op);
      if (show_ctx_ring) {
        ctx.add_hit(
            ring_r,
            [open_settings = cbs.on_open_model_settings]() {
              if (open_settings) {
                open_settings("context_budget");
              }
            },
            CursorKind::pointer);
      }
    }
  }

  // Borderless auto-growing multi-line TextEditor in center of composer
  const Rect editor_rect{composer_rect.x + editor_left_pad,
                         row_top,
                         editor_w,
                         std::max(30.0F, composer_rect.y + composer_rect.h - 5.0F - row_top)};
  const std::string placeholder = std::format("Message {}…", active_title);
  draw_text_box(
      ctx,
      editor_rect,
      state.composer,
      kChatComposerFocusId,
      placeholder,
      composer_focused,
      [on_focus = cbs.on_set_focus]() {
        if (on_focus) {
          on_focus(kChatComposerFocusId);
        }
      },
      type::body,
      true);

  // Crisp 30px circular Send (↑) or Stop (■) primary action button with tactile hover/press feedback
  if (snap.busy) {
    const bool hov = ctx.is_hovered(send_btn);
    const bool prs = hov && ctx.mouse_down;
    const float hov_t = ctx.smooth(widget_id("chat.stop.hov"), hov ? 1.0F : 0.0F, 20.0F);
    const float prs_t = ctx.smooth(widget_id("chat.stop.prs"), prs ? 1.0F : 0.0F, 28.0F);
    const float btn_r = 15.0F * (1.0F - 0.05F * prs_t);
    ctx.dl.circle(send_btn.center_x(),
                  send_btn.center_y(),
                  btn_r,
                  lerp_color(th.red, lerp_color(th.red, th.text, 0.14F), std::max(hov_t, prs_t)));
    ctx.dl.icon(IconKind::stop, send_btn.center_x(), send_btn.center_y(), 12.0F * (1.0F - 0.05F * prs_t), th.on_accent);
    if (hov) {
      ctx.set_tooltip(send_btn, "Stop generation (Esc)");
    }
    ctx.add_hit(
        send_btn,
        [&bridge, &state, toast_cb = ctx.on_show_toast]() {
          converge_chat_reveals(state);
          bridge.stop_active_turn();
          trigger_toast(toast_cb, "Stopping active turn…");
        },
        CursorKind::pointer);
  } else {
    const bool has_text = !trim_whitespace(state.composer.text()).empty();
    const bool hov = has_text && ctx.is_hovered(send_btn);
    const bool prs = hov && ctx.mouse_down;
    const float ready_t = ctx.smooth(widget_id("chat.send.ready"), has_text ? 1.0F : 0.0F, 22.0F);
    const float hov_t = ctx.smooth(widget_id("chat.send.hov"), hov ? 1.0F : 0.0F, 20.0F);
    const float prs_t = ctx.smooth(widget_id("chat.send.prs"), prs ? 1.0F : 0.0F, 28.0F);
    const float btn_r = 15.0F * (1.0F - 0.05F * prs_t);
    const Color active_bg = lerp_color(lerp_color(th.accent, th.accent_hover, hov_t), lerp_color(th.accent_hover, th.text, 0.10F), prs_t);
    const Color bg = lerp_color(th.panel, active_bg, ready_t);
    const Color fg = lerp_color(th.muted, th.on_accent, ready_t);
    ctx.dl.circle(send_btn.center_x(),
                  send_btn.center_y(),
                  btn_r,
                  bg,
                  th.line_soft.with_alpha(1.0F - ready_t),
                  ready_t < 0.99F ? 1.0F : 0.0F);
    ctx.dl.icon(IconKind::send, send_btn.center_x(), send_btn.center_y(), 13.5F * (1.0F - 0.05F * prs_t), fg);
    if (has_text) {
      if (ctx.is_hovered(send_btn)) {
        ctx.set_tooltip(send_btn, cbs.send_key == SendKey::ctrl_enter ? "Send (Ctrl+Enter)" : "Send (Enter)");
      }
      ctx.add_hit(
          send_btn,
          [&bridge, &state, show_toast = ctx.on_show_toast]() {
            if (!submit_chat_composer(bridge, state) && show_toast) {
              show_toast("Wait for the current response to finish");
            }
          },
          CursorKind::pointer);
    }
  }

  // Topmost spring-animated composer popovers (Quick-Prompt & Model/Effort selector)
  const float qp_open_t =
      std::clamp(ctx.spring(kQuickPromptOpenId, state.quick_prompt_menu_open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (state.quick_prompt_menu_open || qp_open_t > 0.005F) {
    draw_quick_prompt_popover(ctx, state, cbs, plus_btn, area, qp_open_t);
  }
  const bool model_menu_active = state.model_menu_open && model_chip_rect.w > 0.0F;
  const float mm_open_t =
      std::clamp(ctx.spring(kModelMenuOpenId, model_menu_active ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if ((model_menu_active || mm_open_t > 0.005F) && model_chip_rect.w > 0.0F) {
    draw_composer_model_popover(ctx, bridge, snap, state, cbs, model_chip_rect, area, mm_open_t);
  }
}

}  // namespace orangutan::vkui
