#include "view/chat_message.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <ranges>
#include <utility>

#include "view/chat_composer.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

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

[[nodiscard]] const QuoteLayout* resolve_quote_layout(FontAtlas& atlas,
                                                      MessageRender& entry,
                                                      std::string_view sender,
                                                      std::string_view text,
                                                      float max_card_w) {
  if (text.empty()) {
    return nullptr;
  }
  const std::uint64_t qh = hash_mix(md::fnv1a_64(sender), md::fnv1a_64(text));
  if (entry.quote_hash == qh && std::abs(entry.quote_max_w - max_card_w) <= 0.5F && entry.quote_layout.height > 0.0F) {
    return &entry.quote_layout;
  }

  QuoteLayout out{};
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

  entry.quote_hash = qh;
  entry.quote_max_w = max_card_w;
  entry.quote_layout = std::move(out);
  return &entry.quote_layout;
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
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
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
  for (const auto& line : layout.lines) {
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       r.x + kPadLeft,
                       y,
                       inner_w,
                       line.text,
                       type::label,
                       body_col,
                       FontStyle::regular);
    y += line_h;
  }
}

[[nodiscard]] std::uint32_t
count_layout_codepoints_in_range(const md::DocLayout& layout, std::uint32_t begin, std::uint32_t end) noexcept {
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
  const std::uint64_t doc_key = widget_id(msg.id);
  if (entry.doc_state.active_doc_key != doc_key) {
    entry.doc_state.bind(doc_key);
  }
  const std::uint64_t sh = style.style_hash();

  // Only skip content hashing when the snapshot revision itself has not changed; on any new revision
  // (or unversioned snapshot), re-hash so same-length edits cannot slip past the cache.
  const bool same_revision = (bridge_revision != 0ULL) && (entry.bridge_revision == bridge_revision);
  const bool fast_unchanged =
      entry.parsed && same_revision && (entry.text_size == msg.text.size()) && (entry.was_streaming == msg.streaming);
  std::uint64_t h = entry.text_hash;
  bool text_changed = !entry.parsed || (entry.text_size != msg.text.size()) || (entry.was_streaming != msg.streaming);
  if (!fast_unchanged) {
    h = md::fnv1a_64(msg.text);
    text_changed = text_changed || (entry.text_hash != h);
  }
  const bool layout_changed = text_changed || std::abs(entry.width - avail_w) > 0.5F || (entry.style_hash != sh) ||
                              (entry.applied_epoch != entry.doc_state.epoch);

  if (text_changed) {
    if (msg.streaming) {
      entry.doc = md::parse_appended(std::move(entry.doc), msg.text, md::ParseOptions{.streaming = true});
    } else if (!entry.doc.blocks.empty()) {
      entry.doc = {};
    }
    entry.parsed = true;
    entry.text_hash = h;
    entry.text_size = msg.text.size();
    entry.was_streaming = msg.streaming;
  }
  entry.bridge_revision = bridge_revision;

  if (layout_changed) {
    const md::Document& doc = msg.streaming ? entry.doc : md_cache.get_or_parse(msg.text);
    md::FontAtlasMeasurer measurer{atlas};
    entry.layout =
        md::layout_markdown(doc, style, avail_w, measurer, md_cache.layout_cache(), entry.doc_state.layout_options());
    entry.width = avail_w;
    entry.style_hash = sh;
    entry.applied_epoch = entry.doc_state.epoch;
  }

  const std::uint32_t total_plain = entry.layout.total_plain_bytes;
  if (msg.streaming || !entry.reveal.initialized() || entry.reveal.known_bytes() != total_plain) {
    std::uint32_t delta_chars = 0U;
    if (entry.reveal.initialized() && total_plain > entry.reveal.known_bytes()) {
      delta_chars = count_layout_codepoints_in_range(entry.layout, entry.reveal.known_bytes(), total_plain);
    }
    entry.reveal.observe(total_plain, delta_chars, msg.streaming, msg.stopped, state.reduce_motion, time_sec);
  }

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
    if (tail.is_streaming_code || std::ranges::any_of(tail.decor, [](const md::LaidDecor& d) {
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

[[nodiscard]] Rect compute_hover_bar_rect(Rect bubble,
                                          float header_right_x,
                                          bool can_regenerate,
                                          float min_y,
                                          float max_right_x) noexcept {
  constexpr float kBtn = 24.0F;
  constexpr float kGap = 3.0F;
  constexpr float kPadX = 6.0F;
  constexpr float kDividerW = 9.0F;
  constexpr float kBarH = 28.0F;
  const int action_count = can_regenerate ? 4 : 3;
  const float bar_w = kPadX * 2.0F + kBtn * static_cast<float>(3 + action_count) +
                      kGap * static_cast<float>(1 + action_count) + kDividerW;
  const float min_bx = bubble.x + 8.0F;
  const float bubble_max_bx = bubble.x + bubble.w - bar_w - 8.0F;
  const float pane_max_bx = max_right_x - bar_w - 8.0F;
  const float max_bx = std::max(min_bx, std::min(std::max(min_bx, bubble_max_bx), pane_max_bx));
  const float preferred_bx = std::max(min_bx, header_right_x + 10.0F);
  const float bx = std::clamp(preferred_bx, min_bx, max_bx);
  const float by = std::max(bubble.y - 26.0F, min_y);
  return Rect{bx, by, bar_w, kBarH};
}

}  // namespace

std::string speaker_display_name(const AgentSnapshot& snap, CompanionId speaker) {
  if (speaker == snap.lead_companion) {
    return lead_display_name(snap);
  }
  return std::string{companion_profile(speaker).name};
}

MascotAppearance speaker_appearance(const AgentSnapshot& snap, CompanionId speaker) noexcept {
  if (speaker == snap.lead_companion) {
    return lead_appearance(snap);
  }
  return MascotAppearance::from_legacy(speaker);
}

std::string collapse_preview_line(std::string_view text, std::size_t max_bytes) {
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

std::string format_telemetry(const ChatMessage& msg) {
  if (msg.ctx_used_tokens == 0U) {
    return {};
  }
  std::string out = format_compact_tokens(msg.ctx_used_tokens);
  if (msg.cache_hit_pct > 0.05) {
    out.append(std::format(" · {:.1f}% cache", msg.cache_hit_pct));
  } else {
    out.append(" ctx");
  }
  return out;
}

Color faint_text_color(const Theme& th) noexcept {
  return lerp_color(th.muted, th.surface, th.dark ? 0.28F : 0.24F);
}

bool matches_search(const AgentSnapshot& snap, const ChatMessage& msg, std::string_view query) {
  if (query.empty()) {
    return true;
  }
  const auto& prof = companion_profile(msg.speaker);
  const std::string sp_name = speaker_display_name(snap, msg.speaker);
  if (view_util::contains_icase(msg.text, query) || view_util::contains_icase(msg.quoted_text, query) ||
      view_util::contains_icase(msg.quoted_sender, query) || view_util::contains_icase(msg.tool_name, query) ||
      view_util::contains_icase(msg.tool_summary, query) || view_util::contains_icase(msg.tool_output, query) ||
      view_util::contains_icase(sp_name, query) || view_util::contains_icase(prof.name, query) ||
      view_util::contains_icase(prof.nickname, query)) {
    return true;
  }
  if (msg.kind == ChatItemKind::peer_message) {
    const auto& from_p = companion_profile(msg.peer_from);
    const auto& to_p = companion_profile(msg.peer_to);
    if (view_util::contains_icase(from_p.name, query) || view_util::contains_icase(from_p.nickname, query) ||
        view_util::contains_icase(to_p.name, query) || view_util::contains_icase(to_p.nickname, query)) {
      return true;
    }
  }
  if (msg.parallel_run.has_value()) {
    const ParallelRunView& pr = *msg.parallel_run;
    if (view_util::contains_icase(pr.title, query) || view_util::contains_icase(pr.query, query) ||
        view_util::contains_icase(pr.answer_lead, query)) {
      return true;
    }
    if (std::ranges::any_of(pr.answer_points,
                            [query](std::string_view pt) noexcept { return view_util::contains_icase(pt, query); })) {
      return true;
    }
    if (std::ranges::any_of(pr.members, [query](const DynamicTeamMember& mem) noexcept {
          return view_util::contains_icase(mem.name, query) || view_util::contains_icase(mem.role, query);
        })) {
      return true;
    }
    if (std::ranges::any_of(pr.branches, [query](const ParallelRunBranch& br) noexcept {
          return view_util::contains_icase(br.title, query) || view_util::contains_icase(br.summary, query) ||
                 view_util::contains_icase(br.member_name, query) || view_util::contains_icase(br.member_role, query) ||
                 view_util::contains_icase(companion_profile(br.agent).name, query) ||
                 std::ranges::any_of(br.steps, [query](const ParallelRunStep& st) noexcept {
                   return view_util::contains_icase(st.label, query);
                 });
        })) {
      return true;
    }
  }
  return false;
}

void trigger_copy(const std::function<void(std::string_view)>& copy_cb,
                  const std::function<void(std::string)>& toast_cb,
                  std::string_view text,
                  std::string_view toast_msg) {
  if (copy_cb) {
    copy_cb(text);
  }
  if (toast_cb) {
    toast_cb(std::string{toast_msg});
  }
}

MeasuredItem measure_chat_message_item(FontAtlas& atlas,
                                       MotionStore* motion,
                                       md::MarkdownCache& md_cache,
                                       const md::MarkdownStyle& agent_md_style,
                                       const md::MarkdownStyle& user_md_style,
                                       const ChatMessage& msg,
                                       std::size_t msg_index,
                                       ChatViewState& state,
                                       float col_w,
                                       float time_sec,
                                       MessageDetails message_details,
                                       std::uint64_t bridge_revision) {
  MeasuredItem item{};
  item.msg_index = msg_index;
  item.msg = &msg;
  item.date_h = msg.date_group.empty() ? 0.0F : 32.0F;

  if (msg.is_user) {
    const float max_bubble_w = std::clamp(col_w - 110.0F, 160.0F, 520.0F);
    constexpr float kPadX = 16.0F;
    constexpr float kPadTop = 11.0F;
    constexpr float kPadBottom = 9.0F;
    MessageRender& cached = resolve_message_render(state,
                                                   atlas,
                                                   md_cache,
                                                   user_md_style,
                                                   msg,
                                                   max_bubble_w - kPadX * 2.0F,
                                                   time_sec,
                                                   bridge_revision);
    item.cached_md = &cached;
    item.quote = resolve_quote_layout(atlas, cached, msg.quoted_sender, msg.quoted_text, max_bubble_w - kPadX * 2.0F);
    const float quote_w = item.quote != nullptr ? item.quote->width : 0.0F;
    const float quote_h = item.quote != nullptr ? item.quote->height : 0.0F;
    const float attach_h = msg.attachments.empty() ? 0.0F : 26.0F;
    const float inner_w = std::max({cached.layout.width, quote_w, msg.attachments.empty() ? 0.0F : 180.0F});
    item.bubble_w = std::clamp(inner_w + kPadX * 2.0F, 72.0F, max_bubble_w);
    const float body_h = std::max(cached.layout.height, 18.0F);
    item.bubble_h = kPadTop + kPadBottom + attach_h + (quote_h > 0.0F ? quote_h + 8.0F : 0.0F) + body_h;
    const float reply_h = msg.reply_count > 0U ? 20.0F : 0.0F;
    item.content_h = item.bubble_h + reply_h + 14.0F;
    return item;
  }

  const float max_body_w = std::clamp(col_w - 48.0F, 180.0F, 660.0F);
  MessageRender& cached =
      resolve_message_render(state, atlas, md_cache, agent_md_style, msg, max_body_w, time_sec, bridge_revision);
  item.cached_md = &cached;
  item.quote = resolve_quote_layout(atlas, cached, msg.quoted_sender, msg.quoted_text, max_body_w);
  const float quote_w = item.quote != nullptr ? item.quote->width : 0.0F;
  const float quote_h = item.quote != nullptr ? item.quote->height : 0.0F;
  const float inner_w = std::max(cached.layout.width, quote_w);
  item.bubble_w = std::clamp(inner_w, 120.0F, max_body_w);
  const float body_h = std::max(cached.layout.height, 18.0F);
  const float raw_body_h = (quote_h > 0.0F ? quote_h + 10.0F : 0.0F) + body_h;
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
  const float telemetry_h = (msg.ctx_used_tokens > 0U && !inline_hover_telemetry)
                                ? (message_details == MessageDetails::always ? 18.0F : 14.0F)
                                : 0.0F;
  const float reactions_h = msg.reactions.empty() ? 0.0F : 30.0F;
  item.content_h = 24.0F + item.bubble_h + telemetry_h + reactions_h + 18.0F;
  return item;
}

void draw_user_message(UiCtx& ctx,
                       IntentQueue& intents,
                       const AgentSnapshot& snap,
                       ChatViewState& state,
                       const ChatCallbacks& cbs,
                       const MeasuredItem& item,
                       const md::MarkdownStyle& user_md_style,
                       float col_x,
                       float col_max_w,
                       float screen_y,
                       std::int64_t now_ms) {
  const Theme& th = ctx.theme;
  const ChatMessage& msg = *item.msg;
  const Rect bubble{col_x + col_max_w - item.bubble_w, screen_y, item.bubble_w, item.bubble_h};
  const Rect user_hover_zone{bubble.x - 42.0F, bubble.y - 2.0F, bubble.w + 42.0F, bubble.h + 4.0F};
  const std::uint64_t user_msg_hash = widget_id(msg.id);
  const float copy_alpha =
      ctx.smooth(widget_id("chat.user.copy", user_msg_hash), ctx.is_hovered(user_hover_zone) ? 1.0F : 0.0F, 18.0F);

  ctx.dl.rect_radii(bubble, 16.0F, 16.0F, 5.0F, 16.0F, th.bubble_user);

  float body_y = bubble.y + 11.0F;
  if (!msg.attachments.empty()) {
    float ax = bubble.x + 16.0F;
    const float max_ax = bubble.x + bubble.w - 16.0F;
    const Color att_bg = th.dark ? hex(0xFFFFFF, 0.08F) : hex(0x141822, 0.06F);
    for (const auto& rel : msg.attachments) {
      const std::string_view base = view_util::path_basename(rel);
      const float bw = std::min(148.0F, ctx.atlas.measure_text(base, type::meta, FontStyle::medium));
      const float pw = 20.0F + bw + 8.0F;
      if (ax + pw > max_ax && ax > bubble.x + 17.0F) {
        break;
      }
      const Rect pill{ax, body_y, std::min(pw, max_ax - ax), 20.0F};
      ctx.dl.pill(pill, att_bg);
      ctx.dl.icon(IconKind::file_code, pill.x + 10.0F, pill.center_y(), 10.5F, th.accent);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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
  if (item.quote != nullptr && item.quote->height > 0.0F) {
    const Rect qr{bubble.x + 16.0F, body_y, bubble.w - 32.0F, item.quote->height};
    const Color q_bg = th.dark ? hex(0xFFFFFF, 0.055F) : hex(0x141822, 0.045F);
    draw_quote_card(ctx,
                    qr,
                    msg.quoted_sender,
                    *item.quote,
                    q_bg,
                    Color{0.0F, 0.0F, 0.0F, 0.0F},
                    th.accent.with_alpha(0.75F),
                    th.subtext,
                    th.muted);
    body_y += item.quote->height + 8.0F;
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
  const std::size_t msg_idx = item.msg_index;
  ctx.add_context_menu(bubble,
                       [&state,
                        copy_cb = ctx.on_copy_text,
                        toast_cb = ctx.on_show_toast,
                        on_focus = cbs.on_set_focus,
                        msgs = snap.messages,
                        msg_idx]() {
                         std::vector<ContextMenuItem> menu;
                         if (msg_idx >= msgs.size()) {
                           return menu;
                         }
                         menu.push_back(ContextMenuItem{
                             .label = "Copy message",
                             .icon = IconKind::copy,
                             .has_icon = true,
                             .on_select =
                                 [copy_cb, toast_cb, msgs, msg_idx]() {
                                   if (msg_idx < msgs.size()) {
                                     trigger_copy(copy_cb, toast_cb, msgs[msg_idx].text, "Copied message");
                                   }
                                 },
                         });
                         menu.push_back(ContextMenuItem{
                             .label = "Quote reply",
                             .icon = IconKind::reply,
                             .has_icon = true,
                             .on_select =
                                 [&state, on_focus, msgs, msg_idx]() {
                                   if (msg_idx >= msgs.size()) {
                                     return;
                                   }
                                   state.replying_to_sender = "You";
                                   state.replying_to_text = collapse_preview_line(msgs[msg_idx].text, 130U);
                                   if (on_focus) {
                                     on_focus(kChatComposerFocusId);
                                   }
                                 },
                         });
                         return menu;
                       });

  // Cross-fade timestamp on single-line bubbles so it does not collide with the hover Copy button.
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
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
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
          [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, msgs = snap.messages, msg_idx]() {
            if (msg_idx < msgs.size()) {
              trigger_copy(copy_cb, toast_cb, msgs[msg_idx].text, "Copied message");
            }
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

  if (msg.reply_count > 0U) {
    const std::string label = msg.reply_count == 1U ? "1 reply" : std::format("{} replies", msg.reply_count);
    const float lw = ctx.atlas.measure_text(label, type::meta, FontStyle::medium);
    const float rw = lw + 18.0F;
    const Rect reply_r{bubble.x + bubble.w - rw - 4.0F, bubble.y + bubble.h + 4.0F, rw, 16.0F};
    const float rep_hov =
        ctx.smooth(widget_id("chat.user.reply", user_msg_hash), ctx.is_hovered(reply_r) ? 1.0F : 0.0F, 18.0F);
    const Color rep_col = lerp_color(th.muted, th.accent, rep_hov);
    ctx.dl.icon(IconKind::thread, reply_r.x + 6.0F, reply_r.center_y(), 11.0F, rep_col);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         reply_r.x + 16.0F,
                         reply_r.y,
                         reply_r.h,
                         label,
                         type::meta,
                         rep_col,
                         FontStyle::medium);
  }
}

void draw_agent_message(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        ChatViewState& state,
                        const ChatCallbacks& cbs,
                        const MeasuredItem& item,
                        const md::MarkdownStyle& agent_md_style,
                        Rect area,
                        float col_x,
                        float col_max_w,
                        float screen_y,
                        float min_hover_bar_y,
                        std::int64_t now_ms,
                        std::string_view latest_assistant_id,
                        bool allow_ambient_anim,
                        std::vector<PendingHoverBar>& pending_hover_bars) {
  const Theme& th = ctx.theme;
  const ChatMessage& msg = *item.msg;
  const std::uint64_t msg_hash = widget_id(msg.id);
  const std::size_t msg_idx = item.msg_index;

  const MascotAppearance sp_app = speaker_appearance(snap, msg.speaker);
  const std::string sp_name = speaker_display_name(snap, msg.speaker);
  const std::size_t sp_idx = companion_slot(sp_app.shape);
  const float bounce = sp_idx < state.pet_bounces.size() ? state.pet_bounces[sp_idx] : 0.0F;
  const CompanionMood mood = msg.streaming ? CompanionMood::thinking : CompanionMood::idle;

  const float av_cx = col_x + 14.0F;
  const float av_cy = screen_y + 15.0F;
  draw_avatar_mascot(ctx,
                     av_cx,
                     av_cy,
                     28.0F,
                     sp_app,
                     mood,
                     allow_ambient_anim,
                     bounce,
                     false,
                     AgentOnlineStatus::online,
                     std::nullopt,
                     0U,
                     widget_id("chat.msg.av", msg_hash));
  ctx.add_hit(
      Rect{av_cx - 15.0F, av_cy - 15.0F, 30.0F, 30.0F},
      [&state, sp_idx, speaker = msg.speaker, open_agent = cbs.on_open_agent]() {
        if (!state.reduce_motion && sp_idx < state.pet_bounces.size()) {
          state.pet_bounces[sp_idx] = 1.0F;
        }
        if (open_agent) {
          open_agent(speaker);
        }
      },
      CursorKind::pointer);

  const float msg_x = col_x + 38.0F;
  const FontMetrics name_fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
  const float hdr_baseline = screen_y + name_fm.baseline_offset_for_center(18.0F);
  const float name_w = ctx.atlas.measure_text(sp_name, type::ui, FontStyle::semibold);
  draw_text_baseline(ctx.dl, ctx.atlas, msg_x, hdr_baseline, sp_name, type::ui, th.text, FontStyle::semibold);
  float hx = msg_x + name_w + 8.0F;
  const std::string agent_ts = format_relative_time_ms(msg.created_at_ms, now_ms, msg.timestamp_label);
  if (!agent_ts.empty()) {
    draw_text_baseline(ctx.dl, ctx.atlas, hx, hdr_baseline, agent_ts, type::meta, th.muted, FontStyle::regular);
    hx += ctx.atlas.measure_text(agent_ts, type::meta, FontStyle::regular) + 8.0F;
  }
  if (msg.streaming) {
    const float pulse = allow_ambient_anim ? (0.45F + 0.55F * std::abs(std::sin(ctx.time_sec * 3.8F))) : 0.85F;
    ctx.dl.circle(hx + 4.0F, screen_y + 9.0F, 3.0F, th.blue.with_alpha(pulse));
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
                       hx + 11.0F,
                       hdr_baseline,
                       "responding…",
                       type::meta,
                       th.blue,
                       FontStyle::medium);
  } else if (msg.stopped) {
    draw_badge(ctx, hx, screen_y + 0.5F, "Stopped", th.panel, th.muted, type::meta, th.line_soft);
  }

  const Rect body_rect{msg_x, screen_y + 24.0F, item.bubble_w, item.bubble_h};
  float body_y = body_rect.y;
  if (item.quote != nullptr && item.quote->height > 0.0F) {
    const Rect qr{body_rect.x, body_y, std::min(body_rect.w, item.quote->width), item.quote->height};
    const Color quote_bg = th.panel.with_alpha(th.dark ? 0.72F : 0.78F);
    draw_quote_card(ctx,
                    qr,
                    msg.quoted_sender,
                    *item.quote,
                    quote_bg,
                    Color{0.0F, 0.0F, 0.0F, 0.0F},
                    th.muted,
                    th.subtext,
                    th.muted);
    body_y += item.quote->height + 10.0F;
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

  const bool can_regenerate =
      !snap.busy && !msg.streaming && !latest_assistant_id.empty() && (msg.id == latest_assistant_id);
  ctx.add_context_menu(body_rect,
                       [&intents,
                        &state,
                        copy_cb = ctx.on_copy_text,
                        toast_cb = ctx.on_show_toast,
                        on_focus = cbs.on_set_focus,
                        msgs = snap.messages,
                        msg_idx,
                        sender = sp_name,
                        can_regen = can_regenerate]() {
                         std::vector<ContextMenuItem> menu;
                         if (msg_idx >= msgs.size()) {
                           return menu;
                         }
                         menu.push_back(ContextMenuItem{
                             .label = "Copy Markdown",
                             .icon = IconKind::copy,
                             .has_icon = true,
                             .on_select =
                                 [copy_cb, toast_cb, msgs, msg_idx]() {
                                   if (msg_idx < msgs.size()) {
                                     trigger_copy(copy_cb, toast_cb, msgs[msg_idx].text, "Copied message");
                                   }
                                 },
                         });
                         menu.push_back(ContextMenuItem{
                             .label = "Quote reply",
                             .icon = IconKind::reply,
                             .has_icon = true,
                             .on_select =
                                 [&state, on_focus, sender, msgs, msg_idx]() {
                                   if (msg_idx >= msgs.size()) {
                                     return;
                                   }
                                   state.replying_to_sender = sender;
                                   state.replying_to_text = collapse_preview_line(msgs[msg_idx].text, 130U);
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
                                 [&intents, &state, sender, msgs, msg_idx]() {
                                   if (msg_idx >= msgs.size()) {
                                     return;
                                   }
                                   const ChatMessage& m = msgs[msg_idx];
                                   const std::string snippet = collapse_preview_line(m.text, 48U);
                                   intents.push(AddMemoryNoteIntent{
                                       .title = snippet.empty() ? std::format("Note from {}", sender) : snippet,
                                       .body = m.text,
                                       .scope = "personal",
                                       .toast_message = "Saved to Memory",
                                   });
                                   state.saved_memory_msgs.insert(m.id);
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

  // Ensure the hover region spans the full floating hover bar even on short replies so every action remains reachable.
  const Rect bar_rect = compute_hover_bar_rect(body_rect, hx, can_regenerate, min_hover_bar_y, area.right());
  const Rect msg_hover_zone{body_rect.x - 4.0F, screen_y - 2.0F, body_rect.w + 38.0F, body_rect.h + 68.0F};
  const bool bar_hovered = ctx.is_hovered(msg_hover_zone) || ctx.is_hovered(bar_rect.expanded(4.0F, 4.0F));
  const float bar_alpha = ctx.smooth(widget_id("chat.hover_bar", msg_hash), bar_hovered ? 1.0F : 0.0F, 18.0F);
  if (bar_alpha > 0.01F) {
    pending_hover_bars.push_back(PendingHoverBar{
        .msg_index = msg_idx,
        .msg = &msg,
        .bubble = body_rect,
        .bar_rect = bar_rect,
        .alpha = bar_alpha,
        .msg_hash = msg_hash,
        .can_regenerate = can_regenerate,
    });

    const Rect side_copy{body_rect.x + body_rect.w + 8.0F, body_rect.y + body_rect.h - 22.0F, 24.0F, 24.0F};
    if (side_copy.x + side_copy.w <= area.x + area.w - 10.0F) {
      const float prev_op = ctx.dl.opacity();
      ctx.dl.set_opacity(prev_op * bar_alpha);
      if (bar_alpha > 0.35F) {
        draw_icon_button(
            ctx,
            side_copy,
            IconKind::copy,
            [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, msgs = snap.messages, msg_idx]() {
              if (msg_idx < msgs.size()) {
                trigger_copy(copy_cb, toast_cb, msgs[msg_idx].text, "Copied message");
              }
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
  if (!tel.empty() && !inline_hover_tel) {
    const float meta_alpha = (cbs.message_details == MessageDetails::always) ? 1.0F : bar_alpha;
    if (meta_alpha > 0.01F) {
      const float prev_op = ctx.dl.opacity();
      ctx.dl.set_opacity(prev_op * meta_alpha);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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
      const Color bg =
          rx.user_reacted ? lerp_color(rv.soft_bg, active_hov_bg, chip_hov) : lerp_color(rest_bg, th.hover, chip_hov);
      const Color icon_col = rx.user_reacted ? rv.accent : lerp_color(th.subtext, rv.accent, chip_hov);
      const Color cnt_col = rx.user_reacted ? rv.active_text : lerp_color(th.subtext, th.text, chip_hov);
      ctx.dl.pill(chip, bg);
      ctx.dl.icon(rv.icon, chip.x + 10.0F + kRxIcon * 0.5F, chip.center_y(), kRxIcon, icon_col, 0.0F, rx.user_reacted);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           chip.x + 10.0F + kRxIcon + 5.5F,
                           chip.y,
                           chip.h,
                           cnt,
                           type::meta,
                           cnt_col,
                           FontStyle::medium);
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
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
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
}

void draw_floating_hover_bar(UiCtx& ctx,
                             IntentQueue& intents,
                             const AgentSnapshot& snap,
                             ChatViewState& state,
                             const ChatCallbacks& cbs,
                             const PendingHoverBar& bar) {
  if (bar.alpha <= 0.01F || bar.msg == nullptr) {
    return;
  }
  const Theme& th = ctx.theme;
  const ChatMessage& msg = *bar.msg;
  const std::size_t msg_idx = bar.msg_index;
  const bool interactive = (bar.alpha > 0.35F);
  constexpr float kBtn = 24.0F;
  constexpr float kGap = 3.0F;
  constexpr float kPadX = 6.0F;
  constexpr float kDividerW = 9.0F;
  constexpr float kBarH = 28.0F;
  const Rect pill{bar.bar_rect.x, bar.bar_rect.y + (1.0F - bar.alpha) * 3.0F, bar.bar_rect.w, kBarH};

  const float prev_opacity = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_opacity * bar.alpha);

  draw_elevated_surface(ctx, pill, kBarH * 0.5F, ElevationTier::popover);

  auto is_reacted = [&msg](std::string_view key) noexcept -> bool {
    return std::ranges::any_of(msg.reactions,
                               [key](const MessageReaction& rx) noexcept { return rx.key == key && rx.user_reacted; });
  };

  float x = pill.x + kPadX;
  const float y = pill.y + (kBarH - kBtn) * 0.5F;

  constexpr std::array<std::pair<std::string_view, std::string_view>, 3> kQuickRx{{
      {"thumbs_up", "Thumbs up"},
      {"heart", "Love"},
      {"sparkles", "Insightful"},
  }};
  for (std::size_t ri = 0U; ri < kQuickRx.size(); ++ri) {
    const auto& [key, tip] = kQuickRx[ri];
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

  const Rect reply_r{x, y, kBtn, kBtn};
  const std::string sender_name = speaker_display_name(snap, msg.speaker);
  if (interactive) {
    draw_icon_button(
        ctx,
        reply_r,
        IconKind::reply,
        [&state, on_focus = cbs.on_set_focus, sender_name, msgs = snap.messages, msg_idx]() {
          if (msg_idx >= msgs.size()) {
            return;
          }
          state.replying_to_sender = sender_name;
          state.replying_to_text = collapse_preview_line(msgs[msg_idx].text, 130U);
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

  const Rect mem_r{x, y, kBtn, kBtn};
  const bool already_saved = state.saved_memory_msgs.contains(msg.id);
  if (interactive) {
    draw_icon_button(
        ctx,
        mem_r,
        IconKind::bookmark,
        [&intents, &state, sender_name, msgs = snap.messages, msg_idx]() {
          if (msg_idx >= msgs.size()) {
            return;
          }
          const ChatMessage& m = msgs[msg_idx];
          const std::string snippet = collapse_preview_line(m.text, 48U);
          intents.push(AddMemoryNoteIntent{
              .title = snippet.empty() ? std::format("Note from {}", sender_name) : snippet,
              .body = m.text,
              .scope = "personal",
              .toast_message = "Saved to Memory",
          });
          state.saved_memory_msgs.insert(m.id);
        },
        already_saved ? "Saved to Memory" : "Save to Memory",
        already_saved,
        12.5F,
        12.0F,
        widget_id("chat.hbar.mem", bar.msg_hash));
  } else {
    ctx.dl.icon(IconKind::bookmark,
                mem_r.center_x(),
                mem_r.center_y(),
                12.5F,
                already_saved ? th.accent : th.subtext,
                0.0F,
                already_saved);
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

  const Rect copy_r{x, y, kBtn, kBtn};
  if (interactive) {
    draw_icon_button(
        ctx,
        copy_r,
        IconKind::copy,
        [copy_cb = ctx.on_copy_text, toast_cb = ctx.on_show_toast, msgs = snap.messages, msg_idx]() {
          if (msg_idx < msgs.size()) {
            trigger_copy(copy_cb, toast_cb, msgs[msg_idx].text, "Copied message");
          }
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
                               CompanionMood effective_mood,
                               bool allow_ambient_anim,
                               bool is_search_empty) {
  const Theme& th = ctx.theme;
  const float cx = timeline_rect.center_x();
  const float cy = timeline_rect.y + std::clamp(timeline_rect.h * 0.42F, 120.0F, 260.0F);

  if (is_search_empty) {
    ctx.dl.icon(IconKind::search, cx, cy - 22.0F, 24.0F, th.muted);
    constexpr std::string_view kTitle = "No matches";
    const float tw = ctx.atlas.measure_text(kTitle, type::body, FontStyle::medium);
    draw_text(ctx.dl, ctx.atlas, cx - tw * 0.5F, cy + 2.0F, kTitle, type::body, th.subtext, FontStyle::medium);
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
                     effective_mood,
                     allow_ambient_anim,
                     bounce,
                     false,
                     AgentOnlineStatus::online,
                     std::nullopt,
                     0U,
                     widget_id("chat.empty.av"));

  const std::string heading = std::format("Ask {} anything.", display_name);
  const float head_w = ctx.atlas.measure_text(heading, type::display, FontStyle::semibold);
  draw_text(ctx.dl,
            ctx.atlas,
            cx - std::min(head_w, max_pill_row_w) * 0.5F,
            top_y + 72.0F,
            heading,
            type::display,
            th.text,
            FontStyle::semibold);

  const float max_greet_w = std::min(460.0F, max_pill_row_w);
  const auto gm = ctx.atlas.measure_wrapped(prof.greeting, type::ui, max_greet_w, FontStyle::regular);
  draw_wrapped(ctx.dl,
               ctx.atlas,
               cx - std::min(gm.width, max_greet_w) * 0.5F,
               top_y + 106.0F,
               prof.greeting,
               type::ui,
               th.muted,
               max_greet_w,
               FontStyle::regular);

  // Centered horizontal suggestion pills wrapping across rows.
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
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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

}  // namespace orangutan::vkui
