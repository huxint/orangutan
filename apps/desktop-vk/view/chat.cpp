#include "view/chat.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "view/chat_composer.hpp"
#include "view/chat_invocations.hpp"
#include "view/chat_message.hpp"
#include "view/draw.hpp"
#include "view/window_chrome.hpp"

namespace orangutan::vkui {
namespace {

constexpr std::uint64_t kChatScrollId = widget_id("chat.timeline.scroll");
constexpr float kMaxTimelineWidth = 760.0F;
constexpr float kSearchStripHeight = 40.0F;
constexpr float kCelebrateDurationSec = 1.8F;
constexpr std::size_t kMaxExpandedExchanges = 128U;
constexpr std::size_t kMaxSavedMemoryMsgs = 256U;

[[nodiscard]] std::int64_t chat_now_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void prune_conversation_maps(ChatViewState& state, const AgentSnapshot& snap) {
  if (state.drafts.size() <= snap.conversations.size() && state.saved_scrolls.size() <= snap.conversations.size()) {
    return;
  }
  std::unordered_set<std::string_view> live_convs;
  live_convs.reserve(snap.conversations.size());
  for (const auto& conv : snap.conversations) {
    live_convs.insert(conv.id);
  }
  std::erase_if(state.drafts, [&live_convs](const auto& kv) noexcept { return !live_convs.contains(kv.first); });
  std::erase_if(state.saved_scrolls, [&live_convs](const auto& kv) noexcept { return !live_convs.contains(kv.first); });
}

void prune_message_caches(ChatViewState& state, const AgentSnapshot& snap) {
  const bool prune_cache = state.msg_cache.size() > snap.messages.size() + 8U;
  const bool prune_expanded = state.expanded_exchanges.size() > kMaxExpandedExchanges;
  const bool prune_saved = state.saved_memory_msgs.size() > kMaxSavedMemoryMsgs;
  if (!prune_cache && !prune_expanded && !prune_saved) {
    return;
  }
  std::unordered_set<std::string_view> live_msgs;
  live_msgs.reserve(snap.messages.size());
  for (const auto& msg : snap.messages) {
    live_msgs.insert(msg.id);
  }
  if (prune_cache) {
    std::erase_if(state.msg_cache, [&live_msgs](const auto& kv) noexcept { return !live_msgs.contains(kv.first); });
  }
  if (prune_expanded) {
    std::erase_if(state.expanded_exchanges,
                  [&live_msgs](const std::string& id) noexcept { return !live_msgs.contains(id); });
  }
  if (prune_saved) {
    std::erase_if(state.saved_memory_msgs,
                  [&live_msgs](const std::string& id) noexcept { return !live_msgs.contains(id); });
  }
}

[[nodiscard]] CompanionMood
resolve_effective_mood(ChatViewState& state, CompanionMood raw_mood, float time_sec, bool allow_ambient_anim) noexcept {
  if (raw_mood != CompanionMood::celebrating) {
    state.celebrating_active = false;
    state.celebrating_start_sec = 0.0F;
    return raw_mood;
  }
  if (!state.celebrating_active || time_sec < state.celebrating_start_sec) {
    state.celebrating_active = true;
    state.celebrating_start_sec = time_sec;
  }
  if (!allow_ambient_anim || (time_sec - state.celebrating_start_sec) >= kCelebrateDurationSec) {
    return CompanionMood::idle;
  }
  return CompanionMood::celebrating;
}

[[nodiscard]] MeasuredItem measure_timeline_item(FontAtlas& atlas,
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
  if (msg.kind == ChatItemKind::message) {
    return measure_chat_message_item(atlas,
                                     motion,
                                     md_cache,
                                     agent_md_style,
                                     user_md_style,
                                     msg,
                                     msg_index,
                                     state,
                                     col_w,
                                     time_sec,
                                     message_details,
                                     bridge_revision);
  }

  MeasuredItem item{};
  item.msg_index = msg_index;
  item.msg = &msg;
  item.date_h = msg.date_group.empty() ? 0.0F : 32.0F;

  if (msg.kind == ChatItemKind::parallel_run && msg.parallel_run.has_value()) {
    item.card_w = std::min(col_w, 660.0F);
    item.card_h = kTeamStripHeight;
    item.content_h = item.card_h + 12.0F;
    return item;
  }

  const bool expanded = state.expanded_exchanges.contains(msg.id);
  item.card_w = col_w;
  if (expanded) {
    MessageRender& cache = state.msg_cache[msg.id];
    item.card_h = measure_invocation_height(atlas, msg, cache, item.card_w, true, bridge_revision);
  } else {
    item.card_h = 28.0F;
  }
  item.content_h = item.card_h + 10.0F;
  return item;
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
  const bool reduced_motion = state.reduce_motion || (ctx.motion != nullptr && ctx.motion->reduced());
  const bool allow_ambient_anim = cbs.animate_companions && !reduced_motion;
  const std::uint64_t effective_revision = (cbs.bridge_revision != 0ULL) ? cbs.bridge_revision : snap.revision;

  for (float& b : state.pet_bounces) {
    if (reduced_motion) {
      b = 0.0F;
    } else if (b > 0.0F) {
      b = std::max(0.0F, b - ctx.dt_sec * 1.8F);
    }
  }

  const CompanionMood effective_mood =
      resolve_effective_mood(state, snap.active_mood, ctx.time_sec, allow_ambient_anim);

  // Preserve per-conversation drafts and scroll offsets cleanly across room switches; discard stale room state.
  const bool conv_switched = (state.last_conversation_id != snap.active_conversation_id);
  std::optional<SavedScrollPos> restore_scroll{};
  if (conv_switched) {
    if (!state.last_conversation_id.empty()) {
      const bool prev_conv_exists = std::ranges::any_of(
          snap.conversations,
          [&prev_id = state.last_conversation_id](const ConversationSummary& c) noexcept { return c.id == prev_id; });
      if (prev_conv_exists) {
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
      } else {
        state.drafts.erase(state.last_conversation_id);
        state.saved_scrolls.erase(state.last_conversation_id);
      }
    }

    if (ctx.text_selection != nullptr) {
      ctx.text_selection->clear();
    }
    const bool focus_was_stale = (ctx.active_focus_id == kChatSearchFocusId) ||
                                 (ctx.active_focus_id == kChatAttachSearchFocusId) ||
                                 (state.active_filter_editor(ctx.active_focus_id) != nullptr);
    if (focus_was_stale) {
      ctx.active_focus_id = kChatComposerFocusId;
      if (cbs.on_set_focus) {
        cbs.on_set_focus(kChatComposerFocusId);
      }
    }

    state.last_conversation_id = snap.active_conversation_id;
    state.msg_cache.clear();
    state.search_open = false;
    state.search_editor.clear();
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

  prune_conversation_maps(state, snap);
  prune_message_caches(state, snap);

  const ConversationSummary* active_conv = view_util::find_active_conversation(snap);
  const std::string active_title =
      (active_conv != nullptr && !active_conv->title.empty()) ? active_conv->title : "Orangutan Desktop";
  const std::string active_subtitle = [active_conv, lead = snap.lead_companion]() -> std::string {
    if (active_conv != nullptr && !active_conv->subtitle.empty()) {
      return active_conv->subtitle;
    }
    if (active_conv != nullptr && !active_conv->members.empty()) {
      return std::format("{} members", active_conv->members.size());
    }
    return std::string{companion_profile(lead).role_title};
  }();

  const float side_margin = std::clamp(area.w * 0.045F, 12.0F, 24.0F);
  const float avail_col_w = std::min(kMaxTimelineWidth, std::max(240.0F, area.w - side_margin * 2.0F));
  // Lock Markdown measure across both opening and closing sidebar/inspector glides so text wraps once at settle.
  const float stable_w = [avail_col_w,
                          stable_chat_w = cbs.stable_chat_w,
                          prev_col_w = state.last_col_w,
                          window_resizing = ctx.window_resizing]() noexcept -> float {
    if (stable_chat_w <= 1.0F || window_resizing) {
      return avail_col_w;
    }
    const float stable_margin = std::clamp(stable_chat_w * 0.045F, 12.0F, 24.0F);
    const float target_col_w = std::min(kMaxTimelineWidth, std::max(240.0F, stable_chat_w - stable_margin * 2.0F));
    if (target_col_w <= avail_col_w + 0.5F) {
      return std::min(avail_col_w, target_col_w);
    }
    if (prev_col_w > 0.5F && prev_col_w <= avail_col_w) {
      return prev_col_w;
    }
    return avail_col_w;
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

  // 1. Measure Bottom Pinned Stack
  const ChatBottomLayout bottom_layout = measure_chat_bottom_stack(ctx, snap, state, area, col_x, col_max_w);
  const float timeline_top = area.y + kHeaderBarHeight + (state.search_open ? kSearchStripHeight : 0.0F);
  const Rect timeline_rect{area.x,
                           timeline_top,
                           area.w,
                           std::max(60.0F, bottom_layout.bottom_stack_top - timeline_top - 8.0F)};
  ctx.register_scroll_region(timeline_rect, &state.scroll);

  if (allow_ambient_anim) {
    if (std::ranges::any_of(snap.messages, [](const ChatMessage& m) noexcept { return m.streaming; })) {
      ctx.request_frame(FrameDemand::active);
    } else if (snap.busy) {
      ctx.request_frame(FrameDemand::ambient);
    }
  }

  // 2. Filter & Measure Timeline Items (exact bounds before first draw)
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

  for (std::size_t mi = 0U; mi < snap.messages.size(); ++mi) {
    const ChatMessage& msg = snap.messages[mi];
    if (!search_query.empty() && !matches_search(snap, msg, search_query)) {
      continue;
    }
    if (!items.empty() && msg.date_group.empty() && is_compact_invocation(items.back().msg->kind) &&
        is_compact_invocation(msg.kind) && !state.expanded_exchanges.contains(items.back().msg->id)) {
      // Tighten consecutive collapsed invocations into a 32px vertical rhythm.
      cursor_y -= 6.0F;
      items.back().content_h -= 6.0F;
    }
    MeasuredItem m = measure_timeline_item(ctx.atlas,
                                           ctx.motion,
                                           md_cache,
                                           agent_md_style,
                                           user_md_style,
                                           msg,
                                           mi,
                                           state,
                                           col_max_w,
                                           ctx.time_sec,
                                           cbs.message_details,
                                           effective_revision);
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
      // Lock the anchored visible message at its previous screen Y so reflow above never jumps.
      if (const auto it = std::ranges::find_if(
              items,
              [&anchor = state.scroll_anchor_id](const MeasuredItem& m) noexcept { return m.msg->id == anchor; });
          it != items.end()) {
        const float desired_y = state.scroll_anchor_by_ratio
                                    ? (it->content_y + state.scroll_anchor_ratio * it->content_h)
                                    : (it->content_y - state.scroll_anchor_rel_y);
        state.scroll.scroll_to(desired_y, true);
      }
    }
  }
  state.scroll.step(ctx.dt_sec);

  // Capture the scroll anchor for future resizes via O(log N) binary search over monotonic item positions.
  state.scroll_anchor_id.clear();
  state.scroll_anchor_by_ratio = false;
  if (!items.empty()) {
    const float sy = state.scroll.scroll_y;
    const float sy_end = sy + timeline_rect.h;
    const auto start_it = std::ranges::lower_bound(items, sy - 4.0F, {}, [](const MeasuredItem& it) noexcept {
      return it.content_y + it.content_h;
    });
    const MeasuredItem* top_in_view = nullptr;
    const MeasuredItem* spanning = nullptr;
    for (auto it = start_it; it != items.end(); ++it) {
      if (it->content_y > sy_end) {
        break;
      }
      if (it->content_y >= sy - 4.0F) {
        top_in_view = &*it;
        break;
      }
      if (spanning == nullptr && it->content_y + it->content_h > sy + 8.0F) {
        spanning = &*it;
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

  std::string_view latest_assistant_id{};
  if (!snap.busy) {
    if (const auto tail = std::ranges::find_last_if(
            snap.messages,
            [](const ChatMessage& m) noexcept { return m.kind == ChatItemKind::message && !m.is_user; });
        !tail.empty()) {
      latest_assistant_id = tail.front().id;
    }
  }

  // 3. Render Clipped Scrollable Timeline
  std::vector<PendingHoverBar> pending_hover_bars{};
  const float min_hover_bar_y = timeline_rect.y + 8.0F;

  ctx.push_clip(timeline_rect);

  if (items.empty()) {
    draw_empty_timeline_state(ctx,
                              snap,
                              active_conv,
                              state,
                              cbs,
                              timeline_rect,
                              effective_mood,
                              allow_ambient_anim,
                              !search_query.empty());
  } else {
    const float vis_top = timeline_rect.y - 44.0F;
    const float vis_bot = timeline_rect.y + timeline_rect.h + 44.0F;
    const float vis_content_top = state.scroll.scroll_y - 44.0F;
    const auto first_vis = std::ranges::lower_bound(items, vis_content_top, {}, [](const MeasuredItem& it) noexcept {
      return it.content_y + it.content_h;
    });

    for (auto it = first_vis; it != items.end(); ++it) {
      const MeasuredItem& item = *it;
      const ChatMessage& msg = *item.msg;
      const float screen_y = timeline_rect.y + item.content_y - state.scroll.scroll_y;
      const float date_y = screen_y - item.date_h;
      if (date_y > vis_bot) {
        break;
      }
      if (screen_y + item.content_h < vis_top) {
        continue;
      }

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
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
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

      if (msg.kind == ChatItemKind::message && msg.is_user) {
        draw_user_message(ctx, intents, snap, state, cbs, item, user_md_style, col_x, col_max_w, screen_y, now_ms);
        continue;
      }

      if (msg.kind == ChatItemKind::message) {
        draw_agent_message(ctx,
                           intents,
                           snap,
                           state,
                           cbs,
                           item,
                           agent_md_style,
                           area,
                           col_x,
                           col_max_w,
                           screen_y,
                           min_hover_bar_y,
                           now_ms,
                           latest_assistant_id,
                           allow_ambient_anim,
                           pending_hover_bars);
        continue;
      }

      if (msg.kind == ChatItemKind::parallel_run && msg.parallel_run.has_value()) {
        const Rect card{col_x + (col_max_w - item.card_w) * 0.5F, screen_y, item.card_w, item.card_h};
        draw_compact_team_run_strip(ctx, *msg.parallel_run, card, cbs, allow_ambient_anim);
        continue;
      }

      const Rect card{col_x, screen_y, item.card_w, item.card_h};
      draw_invocation_row(ctx, snap, state, item.msg_index, card, allow_ambient_anim);
    }

    draw_scroll_fade(ctx.dl, timeline_rect, th.surface, state.scroll.scroll_y, 18.0F);

    for (const auto& bar : pending_hover_bars) {
      draw_floating_hover_bar(ctx, intents, snap, state, cbs, bar);
    }
  }

  ctx.pop_clip();
  draw_scrollbar(ctx, timeline_rect, state.scroll, kChatScrollId);

  // 4. 46px Top Header & Optional Search Strip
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
    draw_avatar_mascot(ctx,
                       header_av_cx,
                       header_av_cy,
                       22.0F,
                       hdr_app,
                       effective_mood,
                       allow_ambient_anim,
                       bounce,
                       false,
                       AgentOnlineStatus::online,
                       std::nullopt,
                       0U,
                       widget_id("chat.hdr.av"));
    const Rect av_hit{header_av_cx - 13.0F, header_av_cy - 13.0F, 26.0F, 26.0F};
    ctx.add_hit(
        av_hit,
        [&state, idx, cid, open_agent = cbs.on_open_agent]() {
          if (!state.reduce_motion && idx < state.pet_bounces.size()) {
            state.pet_bounces[idx] = 1.0F;
          }
          if (open_agent) {
            open_agent(cid);
          }
        },
        CursorKind::pointer);
    title_x = header_av_cx + 18.0F;
  }

  const float max_left_x = search_btn.x - 12.0F;
  const FontMetrics title_fm = ctx.atlas.metrics(type::body, FontStyle::semibold);
  const float hdr_baseline = header_rect.y + title_fm.baseline_offset_for_center(header_rect.h);
  const float title_avail = std::max(40.0F, max_left_x - title_x);
  const float natural_title_w = ctx.atlas.measure_text(active_title, type::body, FontStyle::semibold);
  draw_text_baseline(ctx.dl,
                     ctx.atlas,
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
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           ws_pill.x + 21.0F,
                           ws_pill.y,
                           ws_pill.h,
                           ws,
                           type::meta,
                           th.subtext,
                           FontStyle::mono);
      meta_x = ws_pill.right() + 10.0F;
    }
  } else if (!active_subtitle.empty() && meta_x + 40.0F < max_left_x) {
    draw_text_baseline(ctx.dl,
                       ctx.atlas,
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
                    allow_ambient_anim,
                    0.0F,
                    0.0F);
        const Rect hit{cx - kMiniAv * 0.5F, cy - kMiniAv * 0.5F, kMiniAv, kMiniAv};
        if (ctx.is_hovered(hit)) {
          ctx.set_tooltip(hit,
                          std::format("{} · {}", speaker_display_name(snap, cid), companion_profile(cid).role_title));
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
      cbs.inspector_open
          ? "Hide inspector (Ctrl+I)"
          : (cbs.has_active_team ? "Show team activity in inspector (Ctrl+I)" : "Show inspector (Ctrl+I)"),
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
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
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
