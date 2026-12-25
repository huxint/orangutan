#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <asio/as_tuple.hpp>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/co_spawn.hpp>
#include <asio/detached.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/use_awaitable.hpp>
#include <asio/use_future.hpp>
#include <nlohmann/json.hpp>

#include <oran/core/enum_names.hpp>
#include <oran/core/time.hpp>
#include <oran/core/turn_id.hpp>
#include <oran/io/private_directory.hpp>
#include <oran/memory.hpp>

namespace orangutan::vkui {
namespace bridge_detail {
namespace {

using json = nlohmann::json;

[[nodiscard]] std::tm local_tm(std::int64_t epoch_ms) noexcept {
  const auto secs = static_cast<std::time_t>(epoch_ms / 1000LL);
  std::tm out{};
  localtime_r(&secs, &out);
  return out;
}

[[nodiscard]] std::string format_short_date(std::int64_t epoch_ms) {
  const auto tm_val = local_tm(epoch_ms);
  return std::format("{}/{}", tm_val.tm_mon + 1, tm_val.tm_mday);
}

[[nodiscard]] std::string format_hour_24(std::int64_t epoch_ms) {
  const auto tm_val = local_tm(epoch_ms);
  return std::format("{:02d}:00", tm_val.tm_hour);
}

[[nodiscard]] std::string format_bucket_tooltip(std::int64_t epoch_ms) {
  const auto tm_val = local_tm(epoch_ms);
  return std::format("{:02d}/{:02d} {:02d}:00", tm_val.tm_mon + 1, tm_val.tm_mday, tm_val.tm_hour);
}

[[nodiscard]] std::uint8_t companion_color_index(CompanionId id) noexcept {
  switch (id) {
    case CompanionId::fern:
      return 0U;
    case CompanionId::oran:
      return 1U;
    case CompanionId::scout:
      return 2U;
    case CompanionId::pebble:
      return 3U;
    case CompanionId::moss:
      return 4U;
    case CompanionId::pip:
      return 5U;
    case CompanionId::owl:
      return 2U;
    case CompanionId::star:
      return 4U;
  }
  return 0U;
}

[[nodiscard]] std::size_t companion_index(CompanionId id) noexcept {
  const auto idx = static_cast<std::size_t>(id);
  return idx < kCompanionCount ? idx : 0U;
}

struct UsageCell {
  std::uint64_t tokens{0U};
  std::uint64_t hatched_tokens{0U};
  double cost_usd{0.0};
  double hatched_cost_usd{0.0};
};

struct RangeAccumulator {
  UsageRange range{UsageRange::d7};
  std::size_t slot_count{28U};
  std::int64_t slot_ms{6LL * kHourMs};
  std::int64_t end_aligned{0};
  std::int64_t start_ms{0};
  std::vector<std::array<UsageCell, kCompanionCount>> grid;

  RangeAccumulator(UsageRange r, std::size_t slots, std::int64_t step_ms, std::int64_t now_epoch_ms)
      : range{r}, slot_count{slots}, slot_ms{step_ms}, end_aligned{((now_epoch_ms / step_ms) + 1LL) * step_ms},
        start_ms{end_aligned - static_cast<std::int64_t>(slots) * step_ms}, grid(slots) {}

  void add(const UsageEventRecord& ev) noexcept {
    if (ev.timestamp_ms < start_ms || ev.timestamp_ms >= end_aligned) {
      return;
    }
    const auto slot = static_cast<std::size_t>((ev.timestamp_ms - start_ms) / slot_ms);
    if (slot >= slot_count) {
      return;
    }
    auto& cell = grid[slot][companion_index(ev.companion)];
    cell.tokens += ev.tokens;
    cell.hatched_tokens += ev.hatched_tokens;
    cell.cost_usd += ev.cost_usd;
    cell.hatched_cost_usd += ev.hatched_cost_usd;
  }

  [[nodiscard]] UsageRangeSeries finalize() const {
    UsageRangeSeries series;
    series.range = range;

    std::vector<UsageBucket> buckets(slot_count);
    std::string last_date_label;
    for (std::size_t i = 0U; i < slot_count; ++i) {
      const std::int64_t bucket_start = start_ms + static_cast<std::int64_t>(i) * slot_ms;
      auto& b = buckets[i];
      b.label = format_bucket_tooltip(bucket_start);
      if (range == UsageRange::h24) {
        if (i % 6U == 0U) {
          b.date_tick = format_hour_24(bucket_start);
        }
      } else if (range == UsageRange::d7) {
        const auto d = format_short_date(bucket_start);
        if (d != last_date_label) {
          b.date_tick = d;
          last_date_label = d;
        }
      } else {
        if (i % 5U == 0U) {
          b.date_tick = format_short_date(bucket_start);
        }
      }
    }

    std::array<std::uint64_t, kCompanionCount> agent_total_tokens{};
    std::array<std::uint64_t, kCompanionCount> agent_hatched_tokens{};
    std::array<double, kCompanionCount> agent_total_cost{};

    for (std::size_t i = 0U; i < slot_count; ++i) {
      auto& bucket = buckets[i];
      for (const auto cid : kAllCompanions) {
        const std::size_t cidx = companion_index(cid);
        const auto& cell = grid[i][cidx];
        const std::uint64_t slot_tokens = cell.tokens + cell.hatched_tokens;
        const double slot_cost = cell.cost_usd + cell.hatched_cost_usd;
        if (slot_tokens > 0U || slot_cost > 0.0) {
          bucket.per_agent.push_back(AgentBucketUsage{
              .companion_id = cid,
              .color_index = companion_color_index(cid),
              .tokens = cell.tokens,
              .hatched_tokens = cell.hatched_tokens,
              .cost_usd = cell.cost_usd,
              .hatched_cost_usd = cell.hatched_cost_usd,
          });
        }
        bucket.total_tokens += slot_tokens;
        bucket.total_hatched_tokens += cell.hatched_tokens;
        bucket.total_cost_usd += slot_cost;

        agent_total_tokens[cidx] += slot_tokens;
        agent_hatched_tokens[cidx] += cell.hatched_tokens;
        agent_total_cost[cidx] += slot_cost;
        series.max_agent_bucket_tokens = std::max(series.max_agent_bucket_tokens, slot_tokens);
        series.max_agent_bucket_cost_usd = std::max(series.max_agent_bucket_cost_usd, slot_cost);
      }
      series.grand_total_tokens += bucket.total_tokens;
      series.grand_total_hatched_tokens += bucket.total_hatched_tokens;
      series.grand_total_cost_usd += bucket.total_cost_usd;
      series.max_bucket_tokens = std::max(series.max_bucket_tokens, bucket.total_tokens);
      series.max_bucket_cost_usd = std::max(series.max_bucket_cost_usd, bucket.total_cost_usd);
    }

    const double token_scale =
        series.max_agent_bucket_tokens > 0U ? static_cast<double>(series.max_agent_bucket_tokens) : 1.0;
    const double cost_scale = series.max_agent_bucket_cost_usd > 0.0 ? series.max_agent_bucket_cost_usd : 1.0;

    std::vector<AgentUsageSummary> agents;
    agents.reserve(kCompanionCount);
    for (const auto cid : kAllCompanions) {
      const std::size_t cidx = companion_index(cid);
      if (cid != CompanionId::oran && agent_total_tokens[cidx] == 0U && agent_total_cost[cidx] <= 0.0) {
        continue;
      }
      const auto& prof = companion_profile(cid);
      AgentUsageSummary row{
          .agent_name = cid == CompanionId::oran ? std::string{"Oran"} : std::format("Team · {}", prof.name),
          .companion_id = cid,
          .color_index = companion_color_index(cid),
          .total_tokens = agent_total_tokens[cidx],
          .hatched_tokens = agent_hatched_tokens[cidx],
          .total_cost_usd = agent_total_cost[cidx],
          .share_pct = series.grand_total_tokens > 0U ? (100.0 * static_cast<double>(agent_total_tokens[cidx]) /
                                                         static_cast<double>(series.grand_total_tokens))
                                                      : 0.0,
      };
      row.sparkline.reserve(slot_count);
      row.cost_sparkline.reserve(slot_count);
      row.raw_bucket_tokens.reserve(slot_count);
      for (std::size_t i = 0U; i < slot_count; ++i) {
        const auto& cell = grid[i][cidx];
        const std::uint64_t slot_tokens = cell.tokens + cell.hatched_tokens;
        const double slot_cost = cell.cost_usd + cell.hatched_cost_usd;
        row.sparkline.push_back(static_cast<float>(static_cast<double>(slot_tokens) / token_scale));
        row.cost_sparkline.push_back(static_cast<float>(slot_cost / cost_scale));
        row.raw_bucket_tokens.push_back(slot_tokens);
      }
      agents.push_back(std::move(row));
    }

    std::ranges::sort(agents, [](const AgentUsageSummary& a, const AgentUsageSummary& b) {
      if (a.total_tokens != b.total_tokens) {
        return a.total_tokens > b.total_tokens;
      }
      return static_cast<std::uint8_t>(a.companion_id) < static_cast<std::uint8_t>(b.companion_id);
    });

    series.buckets = SharedVec<UsageBucket>::from(std::move(buckets));
    series.agents = SharedVec<AgentUsageSummary>::from(std::move(agents));
    return series;
  }
};

}  // namespace

std::int64_t now_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string make_id() {
  if (auto tid = core::generate_turn_id()) {
    return core::format_turn_id_hex(*tid);
  }
  return std::to_string(now_ms());
}

std::string format_clock_12h(std::int64_t epoch_ms) {
  const auto tm_val = local_tm(epoch_ms);
  const bool pm = tm_val.tm_hour >= 12;
  int h12 = tm_val.tm_hour % 12;
  if (h12 == 0) {
    h12 = 12;
  }
  return std::format("{:02d}:{:02d} {}", h12, tm_val.tm_min, pm ? "PM" : "AM");
}

std::string format_backup_timestamp() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm tm_buf{};
  localtime_r(&tt, &tm_buf);
  return std::format("{:04d}{:02d}{:02d}-{:02d}{:02d}{:02d}",
                     tm_buf.tm_year + 1900,
                     tm_buf.tm_mon + 1,
                     tm_buf.tm_mday,
                     tm_buf.tm_hour,
                     tm_buf.tm_min,
                     tm_buf.tm_sec);
}

CompanionId companion_from_agent_key(std::string_view key, CompanionId fallback) noexcept {
  for (const auto id : kAllCompanions) {
    if (companion_profile(id).key == key) {
      return id;
    }
  }
  return fallback;
}

std::uint32_t thinking_budget_for_effort(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return 2048U;
    case ReasoningEffort::medium:
      return 8192U;
    case ReasoningEffort::high:
      return 16384U;
    case ReasoningEffort::xhigh:
      return 32768U;
  }
  return 16384U;
}

std::string format_model_effort_label(std::string_view model, ReasoningEffort effort) {
  return std::format("{} · {}", model, core::enum_name(effort));
}

std::string truncate_utf8(std::string_view text, std::size_t max_bytes) {
  if (text.size() <= max_bytes) {
    return std::string{text};
  }
  std::size_t end = max_bytes;
  while (end > 0U && (static_cast<std::uint8_t>(text[end]) & 0xC0U) == 0x80U) {
    --end;
  }
  std::string out{text.substr(0, end)};
  out.append("…");
  return out;
}

std::string summarize_target(std::string_view tool_name, std::string_view input_json) {
  auto parsed = json::parse(input_json, nullptr, false);
  if (parsed.is_object()) {
    if (parsed.contains("path") && parsed["path"].is_string()) {
      return parsed["path"].get<std::string>();
    }
    if (parsed.contains("command") && parsed["command"].is_string()) {
      return truncate_utf8(parsed["command"].get<std::string>(), 72U);
    }
    if (parsed.contains("title") && parsed["title"].is_string()) {
      return truncate_utf8(parsed["title"].get<std::string>(), 72U);
    }
    if (parsed.contains("query") && parsed["query"].is_string()) {
      return truncate_utf8(parsed["query"].get<std::string>(), 72U);
    }
  }
  return std::string{tool_name};
}

std::string format_approval_preview(std::string_view tool_name, std::string_view input_json) {
  auto parsed = json::parse(input_json, nullptr, false);
  if (parsed.is_object()) {
    if (tool_name == "ShellExec" && parsed.contains("command") && parsed["command"].is_string()) {
      return truncate_utf8(parsed["command"].get<std::string>(), 1024U);
    }
    if (tool_name == "FileEdit" || tool_name == "FileWrite") {
      std::string out;
      if (parsed.contains("path") && parsed["path"].is_string()) {
        out = parsed["path"].get<std::string>();
      }
      const std::string diff = extract_file_diff_excerpt(tool_name, input_json);
      if (!diff.empty()) {
        if (!out.empty()) {
          out.push_back('\n');
        }
        out.append(diff);
      }
      if (!out.empty()) {
        return truncate_utf8(out, 1024U);
      }
    }
    return truncate_utf8(parsed.dump(2), 1024U);
  }
  return truncate_utf8(input_json, 1024U);
}

std::string extract_file_diff_excerpt(std::string_view tool_name, std::string_view input_json) {
  if (tool_name != "FileEdit" && tool_name != "FileWrite") {
    return {};
  }
  auto parsed = json::parse(input_json, nullptr, false);
  if (!parsed.is_object()) {
    return {};
  }
  auto append_prefixed = [](std::string& out, std::string_view text, std::string_view prefix, std::size_t max_lines) {
    std::size_t line_count = 0U;
    std::size_t pos = 0U;
    while (pos <= text.size() && line_count < max_lines) {
      const std::size_t nl = text.find('\n', pos);
      const std::string_view line = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
      if (!out.empty()) {
        out.push_back('\n');
      }
      out.append(prefix);
      out.append(truncate_utf8(line, 96U));
      ++line_count;
      if (nl == std::string_view::npos) {
        break;
      }
      pos = nl + 1U;
    }
    if (pos < text.size() && line_count >= max_lines) {
      out.append("\n…");
    }
  };

  std::string out;
  if (tool_name == "FileEdit") {
    if (parsed.contains("old_string") && parsed["old_string"].is_string()) {
      append_prefixed(out, parsed["old_string"].get<std::string>(), "- ", 5U);
    }
    if (parsed.contains("new_string") && parsed["new_string"].is_string()) {
      append_prefixed(out, parsed["new_string"].get<std::string>(), "+ ", 6U);
    }
  } else if (tool_name == "FileWrite") {
    if (parsed.contains("content") && parsed["content"].is_string()) {
      append_prefixed(out, parsed["content"].get<std::string>(), "+ ", 8U);
    }
  }
  return truncate_utf8(out, 560U);
}

CompanionId companion_for_team_member(std::string_view member_name, CompanionId fallback) noexcept {
  if (member_name.empty()) {
    return fallback;
  }
  return avatar_for_dynamic_name(member_name);
}

std::vector<AgentMemberState> default_agent_members(std::string_view default_model) {
  const auto& prof = companion_profile(CompanionId::oran);
  return {
      AgentMemberState{
          .id = CompanionId::oran,
          .name = std::string{prof.name},
          .role_title = std::string{prof.role_title},
          .status = AgentOnlineStatus::online,
          .assigned_model = default_model.empty() ? std::string{"claude-opus-4-6"} : std::string{default_model},
          .reasoning_effort = ReasoningEffort::high,
          .handbook_excerpt =
              "Lead personal agent. Handles tasks directly and spins up dynamic specialist teams with fitting "
              "names, roles, and avatars when parallel work helps.",
          .current_task = "Ready to help",
          .total_tokens = 0U,
          .total_cost_usd = 0.0,
          .enabled = true,
      },
  };
}

ConversationSummary make_lead_conversation(std::string id, CompanionId lead, std::int64_t ts_ms, bool pinned) {
  const auto& prof = companion_profile(lead);
  return ConversationSummary{
      .id = id,
      .session_id = id,
      .title = "New conversation",
      .kind = ConversationKind::pinned,
      .subtitle = std::string{prof.name},
      .avatar_companion = lead,
      .preview_text = "Ready to start a workspace task",
      .updated_at_ms = ts_ms,
      .time_label = format_clock_12h(ts_ms),
      .unread_count = 0U,
      .members = {lead},
      .pinned = pinned,
  };
}

TokenUsageSnapshot build_usage_snapshot(std::int64_t now_epoch_ms, const std::vector<UsageEventRecord>& events) {
  RangeAccumulator acc_24h{UsageRange::h24, 24U, kHourMs, now_epoch_ms};
  RangeAccumulator acc_7d{UsageRange::d7, 28U, 6LL * kHourMs, now_epoch_ms};
  RangeAccumulator acc_30d{UsageRange::d30, 30U, kDayMs, now_epoch_ms};

  for (const auto& ev : events) {
    acc_24h.add(ev);
    acc_7d.add(ev);
    acc_30d.add(ev);
  }

  return TokenUsageSnapshot{
      .range_24h = acc_24h.finalize(),
      .range_7d = acc_7d.finalize(),
      .range_30d = acc_30d.finalize(),
      .last_refreshed_label = format_clock_12h(now_epoch_ms),
  };
}

provider::Route resolve_route_for_model(const config::Config& cfg, provider::Route base, std::string_view model) {
  if (model.empty()) {
    return base;
  }
  const config::ProfileConfig* matched = nullptr;
  for (const auto& p : cfg.profiles()) {
    if (p.model == model) {
      matched = &p;
      if (p.name == base.primary.profile) {
        break;
      }
    }
  }
  if (matched != nullptr) {
    const provider::ModelTarget previous_primary = base.primary;
    base.primary.profile = matched->name;
    base.primary.model = matched->model;
    std::erase_if(base.fallbacks, [matched](const provider::ModelTarget& fb) { return fb.profile == matched->name; });
    if (!previous_primary.profile.empty() && previous_primary.profile != matched->name &&
        !std::ranges::any_of(base.fallbacks, [&previous_primary](const provider::ModelTarget& fb) {
          return fb.profile == previous_primary.profile;
        })) {
      base.fallbacks.insert(base.fallbacks.begin(), previous_primary);
    }
  } else {
    base.primary.model = std::string{model};
  }
  return base;
}

}  // namespace bridge_detail

namespace {

[[nodiscard]] std::string normalize_note_scope(std::string_view scope) {
  return scope == "shared" ? std::string{"shared"} : std::string{"personal"};
}

[[nodiscard]] std::string scope_key_for_note(std::string_view scope) {
  return scope == "shared" ? std::string{bridge_detail::kSharedScopeKey}
                           : std::string{bridge_detail::kPersonalScopeKey};
}

[[nodiscard]] core::Time epoch_ms_to_time(std::int64_t epoch_ms, core::Time fallback) noexcept {
  if (epoch_ms <= 0) {
    return fallback;
  }
  return core::Time{core::Time::time_point{std::chrono::milliseconds{epoch_ms}}};
}

}  // namespace

AgentBridge::Impl::ActiveTurnGuard::~ActiveTurnGuard() {
  if (owner == nullptr) {
    return;
  }
  std::shared_ptr<asio::steady_timer> waiter;
  {
    std::lock_guard lock{owner->mu};
    if (owner->active_turns > 0U) {
      --owner->active_turns;
    }
    if (owner->active_turns == 0U) {
      waiter = std::move(owner->turn_done_waiter);
    }
  }
  if (waiter) {
    if (owner->strand.has_value()) {
      asio::post(*owner->strand, [waiter = std::move(waiter)]() { waiter->cancel(); });
    } else {
      waiter->cancel();
    }
  }
}

AgentBridge::Impl::PreparedTurn AgentBridge::Impl::begin_turn_locked(std::string text,
                                                                     std::string quoted_sender,
                                                                     std::string quoted_text,
                                                                     std::vector<std::string> attached_files,
                                                                     std::string linked_thread_id,
                                                                     bool append_user_message,
                                                                     std::string target_conversation_id) {
  std::vector<std::string> clean_attachments;
  clean_attachments.reserve(std::min<std::size_t>(attached_files.size(), 4U));
  for (auto& path : attached_files) {
    if (!path.empty() && !std::ranges::contains(clean_attachments, path)) {
      clean_attachments.push_back(std::move(path));
      if (clean_attachments.size() >= 4U) {
        break;
      }
    }
  }

  const std::string assistant_msg_id = bridge_detail::make_id();
  const auto turn_start_ms = bridge_detail::now_ms();
  const auto ts_label = bridge_detail::format_clock_12h(turn_start_ms);
  auto cancel = std::make_shared<asio::cancellation_signal>();

  ++active_turns;
  auto guard = std::make_shared<ActiveTurnGuard>(*this);
  active_turn_cancelled.store(false, std::memory_order_release);

  state.busy = true;
  state.active_mood = CompanionMood::thinking;
  state.waiting_agent_banner.clear();

  const CompanionId lead = state.lead_companion;
  std::string conv_id =
      target_conversation_id.empty() ? state.active_conversation_id : std::move(target_conversation_id);
  state.active_turn_conversation_id = conv_id;
  active_turn_conv_id = conv_id;
  active_turn_msg_id = assistant_msg_id;
  active_turn_thread_id = linked_thread_id;
  active_turn_lead = lead;
  active_turn_start_ms = turn_start_ms;
  active_cancel = cancel;
  inflight_tools.clear();
  pending_stream_conv_id = conv_id;
  pending_stream_msg_id = assistant_msg_id;
  pending_stream_text.clear();
  stream_has_published = false;

  std::string conv_session_id;
  bool is_dm_conv = false;
  std::optional<ConversationSummary> conv_to_persist;
  if (std::ranges::find(state.conversations, conv_id, &ConversationSummary::id) != state.conversations.end()) {
    bridge_detail::cow_update(
        state.conversations,
        [this, &conv_id, &conv_session_id, &is_dm_conv, &text, turn_start_ms, &ts_label, &conv_to_persist](
            std::vector<ConversationSummary>& convs) {
          const auto it = std::ranges::find(convs, conv_id, &ConversationSummary::id);
          if (it == convs.end()) {
            return;
          }
          if (it->session_id.empty() || !core::parse_turn_id_hex(it->session_id)) {
            it->session_id = core::parse_turn_id_hex(it->id) ? it->id : bridge_detail::make_id();
          }
          conv_session_id = it->session_id;
          is_dm_conv = (it->kind == ConversationKind::employee_dm);
          if (it->title == "New conversation") {
            it->title = bridge_detail::truncate_utf8(text, 36U);
          }
          it->preview_text = std::format("You: {}", bridge_detail::truncate_utf8(text, 48U));
          it->updated_at_ms = turn_start_ms;
          it->time_label = ts_label;
          if (can_persist_locked()) {
            conv_to_persist = *it;
          }
        });
  }
  if (conv_session_id.empty()) {
    conv_session_id = core::parse_turn_id_hex(conv_id) ? conv_id : bridge_detail::make_id();
  }
  active_turn_session_id = conv_session_id;

  std::size_t user_seq = 0U;
  std::size_t turn_start_assistant_seq = 0U;
  std::optional<std::vector<ChatMessage>> msgs_to_replace;
  std::vector<IndexedChatMessage> msgs_to_upsert;

  mutate_conv_messages_locked(
      conv_id,
      [this,
       &user_seq,
       append_user_message,
       lead,
       &text,
       turn_start_ms,
       &ts_label,
       &quoted_sender,
       &quoted_text,
       &clean_attachments,
       &turn_start_assistant_seq,
       &assistant_msg_id,
       &msgs_to_upsert,
       &msgs_to_replace](std::vector<ChatMessage>& list) {
        user_seq = list.size();
        if (append_user_message) {
          const bool need_date_header = list.empty();
          list.push_back(ChatMessage{
              .id = bridge_detail::make_id(),
              .is_user = true,
              .speaker = lead,
              .text = text,
              .streaming = false,
              .kind = ChatItemKind::message,
              .created_at_ms = turn_start_ms,
              .timestamp_label = ts_label,
              .date_group = need_date_header ? "Today" : std::string{},
              .quoted_sender = quoted_sender,
              .quoted_text = quoted_text,
              .attachments = clean_attachments,
          });
        }
        turn_start_assistant_seq = list.size();
        list.push_back(ChatMessage{
            .id = assistant_msg_id,
            .is_user = false,
            .speaker = lead,
            .text = {},
            .streaming = true,
            .kind = ChatItemKind::message,
            .created_at_ms = turn_start_ms,
            .timestamp_label = ts_label,
            .ctx_limit_tokens = state.settings.context_budget,
        });
        if (can_persist_locked()) {
          if (append_user_message) {
            msgs_to_upsert.reserve(2U);
            msgs_to_upsert.push_back(IndexedChatMessage{.seq = user_seq, .message = list[user_seq]});
            msgs_to_upsert.push_back(
                IndexedChatMessage{.seq = turn_start_assistant_seq, .message = list[turn_start_assistant_seq]});
          } else {
            // Regenerate truncated prior trailing messages, so full replace deletes removed rows cleanly.
            msgs_to_replace = list;
          }
        }
      });

  bridge_detail::cow_update(state.agents, [lead, &text](std::vector<AgentMemberState>& agents) {
    for (auto& a : agents) {
      if (a.id == lead) {
        a.status = AgentOnlineStatus::working;
        a.current_task = bridge_detail::truncate_utf8(text, 56U);
      }
    }
  });
  state.status_line = std::format("{} is working…", companion_profile(lead).name);

  return PreparedTurn{
      .conv_id = std::move(conv_id),
      .conv_session_id = std::move(conv_session_id),
      .is_dm_conv = is_dm_conv,
      .assistant_msg_id = assistant_msg_id,
      .turn_start_assistant_seq = turn_start_assistant_seq,
      .linked_thread_id = std::move(linked_thread_id),
      .text = std::move(text),
      .quoted_sender = std::move(quoted_sender),
      .quoted_text = std::move(quoted_text),
      .clean_attachments = std::move(clean_attachments),
      .lead = lead,
      .turn_start_ms = turn_start_ms,
      .cancel = std::move(cancel),
      .turn_guard = std::move(guard),
      .conv_to_persist = std::move(conv_to_persist),
      .msgs_to_replace = std::move(msgs_to_replace),
      .msgs_to_upsert = std::move(msgs_to_upsert),
  };
}

void AgentBridge::Impl::dispatch_prepared_turn(AgentBridge& bridge, PreparedTurn prepared) {
  if (prepared.conv_to_persist.has_value()) {
    persist_conversation_async(std::move(*prepared.conv_to_persist), prepared.turn_start_ms);
  }
  if (prepared.msgs_to_replace.has_value()) {
    persist_messages_async(prepared.conv_id, std::move(*prepared.msgs_to_replace));
  } else if (!prepared.msgs_to_upsert.empty()) {
    persist_messages_upsert_async(prepared.conv_id, std::move(prepared.msgs_to_upsert));
  }

  asio::co_spawn(
      *strand,
      [this,
       &bridge,
       conv_id = std::move(prepared.conv_id),
       conv_session_id = std::move(prepared.conv_session_id),
       is_dm_conv = prepared.is_dm_conv,
       assistant_msg_id = std::move(prepared.assistant_msg_id),
       turn_start_assistant_seq = prepared.turn_start_assistant_seq,
       linked_thread_id = std::move(prepared.linked_thread_id),
       text = std::move(prepared.text),
       quoted_sender = std::move(prepared.quoted_sender),
       quoted_text = std::move(prepared.quoted_text),
       clean_attachments = std::move(prepared.clean_attachments),
       lead = prepared.lead,
       turn_start_ms = prepared.turn_start_ms,
       cancel = std::move(prepared.cancel),
       turn_guard = std::move(prepared.turn_guard)]() -> async::Awaitable<void> {
        static_cast<void>(turn_guard);

        struct UiSink final : provider::EventSink {
          AgentBridge::Impl* self;
          std::string conv_id;
          std::string msg_id;

          void on_text_delta(std::string_view delta) override {
            self->enqueue_stream_delta(conv_id, msg_id, delta);
          }

          void on_tool_start(std::string_view, std::string_view) override {
            self->flush_pending_stream_now();
          }

          void on_done(core::StopReason) override {
            self->flush_pending_stream_now();
          }
        };

        std::string prompt_payload;
        if (!quoted_text.empty()) {
          prompt_payload.append(std::format("> Replying to {}: {}\n\n",
                                            quoted_sender.empty() ? std::string_view{"previous message"}
                                                                  : std::string_view{quoted_sender},
                                            bridge_detail::truncate_utf8(quoted_text, 400U)));
        }
        if (!clean_attachments.empty() && !stopping.load(std::memory_order_acquire) &&
            !active_turn_cancelled.load(std::memory_order_acquire)) {
          auto attached_blocks = co_await asio::co_spawn(
              runtime->cpu_executor(),
              [&bridge, files = clean_attachments]() -> async::Awaitable<std::string> {
                std::string blocks;
                for (const auto& rel_path : files) {
                  auto content = bridge.read_workspace_file(rel_path);
                  if (content && !content->empty()) {
                    blocks.append(std::format("<attached_file path=\"{}\">\n{}\n</attached_file>\n\n",
                                              rel_path,
                                              bridge_detail::truncate_utf8(*content, 6144U)));
                  }
                }
                co_return blocks;
              },
              asio::use_awaitable);
          prompt_payload.append(attached_blocks);
        }
        prompt_payload.append(text);

        std::string final_text;
        bool ok = false;
        bool cancelled =
            stopping.load(std::memory_order_acquire) || active_turn_cancelled.load(std::memory_order_acquire);

        if (cancelled) {
          final_text = "(Stopped active turn)";
        } else {
          UiSink sink{};
          sink.self = this;
          sink.conv_id = conv_id;
          sink.msg_id = assistant_msg_id;

          auto parsed_sid = core::parse_turn_id_hex(conv_session_id);
          core::TurnId sid = parsed_sid ? *parsed_sid : core::TurnId{};

          std::string policy;
          std::uint64_t ctx_budget = 200000U;
          ReasoningEffort effort = ReasoningEffort::high;
          provider::Route active_route;
          std::string agent_overlay;
          {
            std::lock_guard lock{mu};
            policy = state.permission_policy;
            ctx_budget = state.settings.context_budget;
            effort = state.settings.reasoning_effort;
            active_route = route;
            const auto& prof = companion_profile(lead);
            agent_overlay = std::format("You are {}, {}.", prof.name, prof.role_title);
            for (const auto& a : state.agents) {
              if (a.id == lead) {
                if (!a.handbook_excerpt.empty()) {
                  agent_overlay.append("\nWorking guidelines: ");
                  agent_overlay.append(a.handbook_excerpt);
                }
                if (is_dm_conv || !linked_thread_id.empty()) {
                  effort = a.reasoning_effort;
                  if (!state.demo_mode && !a.assigned_model.empty()) {
                    active_route =
                        bridge_detail::resolve_route_for_model(cfg, std::move(active_route), a.assigned_model);
                  }
                }
                break;
              }
            }
            agent_overlay.append("\n\n");
            agent_overlay.append(bridge_detail::kDesktopIntelligentUiGuidance);
          }
          active_route.primary.thinking_budget = bridge_detail::thinking_budget_for_effort(effort);

          agent::ContextOptions ctx_opts{};
          ctx_opts.max_tokens = static_cast<std::size_t>(std::clamp<std::uint64_t>(ctx_budget, 16384U, 2'000'000U));

          auto session = bootstrap::AgentSession::create(bootstrap::AgentSessionOptions{
              .executor = *strand,
              .blocking_executor = runtime->cpu_executor(),
              .assembly = &*assembly,
              .config = &cfg,
              .provider = provider_ptr,
              .route = active_route,
              .mode = policy == "allow" ? permission::Mode::permissive
                                        : (policy == "deny" ? permission::Mode::sandboxed : permission::Mode::default_),
              .scope_key = std::string{bridge_detail::kPersonalScopeKey},
              .agent_key = std::string{companion_profile(lead).key},
              .identity = "owner",
              .origin = "desktop-vk",
              .per_agent_overlay = std::move(agent_overlay),
              .thinking_budget = bridge_detail::thinking_budget_for_effort(effort),
              .context = ctx_opts,
              .stream = true,
              .session_id = sid,
              .event_sink = &sink,
              .background_tasks = background_tasks.get(),
          });

          if (!session) {
            final_text = std::format("Could not create session: {}", session.error().message());
          } else {
            auto res = co_await asio::co_spawn(*strand,
                                               (*session)->run_prompt(agent::PromptRequest{.prompt = prompt_payload}),
                                               asio::bind_cancellation_slot(cancel->slot(), asio::use_awaitable));
            if (res) {
              ok = true;
              final_text = std::move(res->text);
            } else if (res.error().kind() == core::ErrorKind::cancelled) {
              cancelled = true;
              final_text = "(Stopped active turn)";
            } else {
              final_text = std::format("Turn interrupted: {}", res.error().message());
            }
          }
        }

        const auto end_ms = bridge_detail::now_ms();
        const auto elapsed_ms = static_cast<std::uint32_t>(std::max<std::int64_t>(1, end_ms - turn_start_ms));

        std::optional<ConversationSummary> final_conv;
        std::optional<std::vector<ChatMessage>> final_replace_msgs;
        std::vector<IndexedChatMessage> final_upserts;
        std::optional<CodingThreadView> finished_thread;

        {
          StateWrite lock{*this};
          std::string response_preview;
          std::string full_reply_text;

          mutate_conv_messages_locked(conv_id,
                                      [this,
                                       &assistant_msg_id,
                                       cancelled,
                                       &final_text,
                                       ok,
                                       end_ms,
                                       elapsed_ms,
                                       &full_reply_text,
                                       &response_preview,
                                       turn_start_assistant_seq,
                                       &final_upserts,
                                       &final_replace_msgs](std::vector<ChatMessage>& msgs) {
                                        for (auto& m : msgs) {
                                          if (m.id == assistant_msg_id) {
                                            if (cancelled) {
                                              m.stopped = true;
                                              if (m.text.empty()) {
                                                m.text = final_text;
                                              }
                                            } else if (m.text.empty() || !ok) {
                                              m.text = final_text;
                                            }
                                            m.streaming = false;
                                            m.created_at_ms = end_ms;
                                            m.timestamp_label = bridge_detail::format_clock_12h(end_ms);
                                            if (m.latency_ms == 0U) {
                                              m.latency_ms = elapsed_ms;
                                            }
                                            full_reply_text = m.text;
                                            response_preview = bridge_detail::truncate_utf8(m.text, 54U);
                                            break;
                                          }
                                        }
                                        if (can_persist_locked()) {
                                          if (turn_start_assistant_seq < msgs.size()) {
                                            final_upserts.reserve(msgs.size() - turn_start_assistant_seq);
                                            for (std::size_t seq = turn_start_assistant_seq; seq < msgs.size(); ++seq) {
                                              final_upserts.push_back(
                                                  IndexedChatMessage{.seq = seq, .message = msgs[seq]});
                                            }
                                          } else {
                                            final_replace_msgs = msgs;
                                          }
                                        }
                                      });

          const bool finished_in_background = (state.active_conversation_id != conv_id);
          if (std::ranges::find(state.conversations, conv_id, &ConversationSummary::id) != state.conversations.end()) {
            bridge_detail::cow_update(
                state.conversations,
                [this, &conv_id, lead, &response_preview, end_ms, finished_in_background, &final_conv](
                    std::vector<ConversationSummary>& convs) {
                  const auto it = std::ranges::find(convs, conv_id, &ConversationSummary::id);
                  if (it == convs.end()) {
                    return;
                  }
                  it->preview_text = std::format("{}: {}", companion_profile(lead).name, response_preview);
                  it->updated_at_ms = end_ms;
                  it->time_label = bridge_detail::format_clock_12h(end_ms);
                  if (finished_in_background) {
                    ++it->unread_count;
                  }
                  if (can_persist_locked()) {
                    final_conv = *it;
                  }
                });
          }

          if (!linked_thread_id.empty()) {
            const float total_sec = std::max(0.1F, static_cast<float>(elapsed_ms) / 1000.0F);
            bridge_detail::cow_update(
                state.coding_threads,
                [this, &linked_thread_id, ok, &response_preview, &full_reply_text, end_ms, total_sec, &finished_thread](
                    std::vector<CodingThreadView>& threads) {
                  const auto it = std::ranges::find(threads, linked_thread_id, &CodingThreadView::id);
                  if (it == threads.end()) {
                    return;
                  }
                  it->status = ok ? CodingThreadStatus::settled : CodingThreadStatus::waiting_on_you;
                  it->summary = response_preview.empty() ? "Completed in workspace" : response_preview;
                  it->detail_markdown = full_reply_text;
                  it->updated_at_ms = end_ms;
                  it->time_ago = "just now";
                  it->elapsed_sec = total_sec;
                  for (auto& st : it->trace_steps) {
                    if (st.status == RunStepStatus::running || st.status == RunStepStatus::pending) {
                      st.status = ok ? RunStepStatus::done : RunStepStatus::failed;
                      st.done_offset_sec = total_sec;
                    }
                  }
                  if (can_persist_locked()) {
                    finished_thread = *it;
                  }
                });
          }

          bridge_detail::cow_update(state.agents, [lead, ok](std::vector<AgentMemberState>& agents) {
            for (auto& a : agents) {
              if (a.id == lead) {
                a.status = AgentOnlineStatus::online;
                a.current_task = ok ? "Completed turn" : "Turn paused";
              }
            }
          });
          state.busy = false;
          state.active_turn_conversation_id.clear();
          state.active_mood = ok ? CompanionMood::celebrating : CompanionMood::idle;
          state.status_line = ok ? "Completed turn" : "Paused";
          ++state.attention_seq;
          active_cancel.reset();
          active_turn_conv_id.clear();
          active_turn_session_id.clear();
          active_turn_msg_id.clear();
          active_turn_thread_id.clear();
          inflight_tools.clear();
          pending_stream_conv_id.clear();
          pending_stream_msg_id.clear();
          stream_has_published = false;
        }

        const bool is_stopping = stopping.load(std::memory_order_acquire);
        if (!is_stopping) {
          sync_team_board_on_strand(conv_id, conv_session_id, lead);
          refresh_session_context_async(conv_id, conv_session_id, lead);
        }

        if (final_conv.has_value()) {
          persist_conversation_async(std::move(*final_conv), end_ms);
        }
        if (!final_upserts.empty()) {
          persist_messages_upsert_async(conv_id, std::move(final_upserts));
        } else if (final_replace_msgs.has_value()) {
          persist_messages_async(conv_id, std::move(*final_replace_msgs));
        }
        if (finished_thread.has_value()) {
          persist_coding_thread_async(std::move(*finished_thread), end_ms);
        }

        if (!cancelled && !is_stopping) {
          launch_next_queued_turn(bridge);
        }
      },
      asio::detached);
}

void AgentBridge::Impl::launch_next_queued_turn(AgentBridge& bridge) {
  std::optional<PreparedTurn> prepared;
  {
    StateWrite lock{*this};
    if (!started.load(std::memory_order_acquire) || stopping.load(std::memory_order_acquire) || state.busy ||
        queued_turns.empty()) {
      lock.cancel();
      return;
    }
    QueuedTurn next = std::move(queued_turns.front());
    queued_turns.pop_front();
    sync_queued_prompts_locked();
    prepared = begin_turn_locked(std::move(next.text),
                                 std::move(next.quoted_sender),
                                 std::move(next.quoted_text),
                                 std::move(next.attached_files),
                                 {},
                                 true,
                                 std::move(next.conv_id));
  }
  dispatch_prepared_turn(bridge, std::move(*prepared));
}

AgentBridge::AgentBridge() : impl_{std::make_unique<Impl>()} {}

AgentBridge::~AgentBridge() {
  stop();
}

bool AgentBridge::start(AgentBridgeOptions opts, std::string& error_out) {
  std::error_code fs_ec;
  const auto workspace_abs = std::filesystem::weakly_canonical(opts.workspace_path, fs_ec);
  if (fs_ec || !std::filesystem::is_directory(workspace_abs)) {
    error_out = std::format("invalid workspace directory '{}'", opts.workspace_path);
    return false;
  }
  const auto state_dir =
      opts.state_dir.empty() ? (workspace_abs / ".orangutan") : std::filesystem::path{opts.state_dir};
  std::filesystem::create_directories(state_dir, fs_ec);

  if (!opts.config_path.empty()) {
    auto loaded = config::Config::load_file(opts.config_path);
    if (!loaded) {
      error_out = std::string{loaded.error().message()};
      return false;
    }
    impl_->cfg = std::move(*loaded);
  } else {
    auto loaded = config::Config::parse(R"({"runtime":{"workers":4,"prompt":{"active_tools":"defaults"}}})");
    if (!loaded) {
      error_out = std::string{loaded.error().message()};
      return false;
    }
    impl_->cfg = std::move(*loaded);
    opts.demo_mode = true;
  }

  const auto worker_count = static_cast<std::size_t>(std::max<std::int64_t>(2, impl_->cfg.runtime().workers));
  impl_->runtime = std::make_unique<async::Runtime>(async::RuntimeConfig{
      .io_workers = 1,
      .cpu_workers = worker_count,
  });
  impl_->strand.emplace(impl_->runtime->make_strand());
  impl_->stream_flush_timer.emplace(*impl_->strand);

  const auto audit_db = (state_dir / "audit.db").string();
  const auto sessions_db = (state_dir / "sessions.db").string();
  const auto memory_db = (state_dir / "memory.db").string();
  const auto personal_db = (state_dir / "personal.db").string();

  auto built_assembly = bootstrap::RuntimeAssembly::build(workspace_abs.string(),
                                                          impl_->runtime->cpu_executor(),
                                                          bootstrap::RuntimeAssemblyOptions{
                                                              .audit_db_path = audit_db,
                                                              .sessions_db_path = sessions_db,
                                                              .longterm_memory_db_path = memory_db,
                                                          });
  if (!built_assembly) {
    error_out = std::string{built_assembly.error().message()};
    return false;
  }
  impl_->assembly.emplace(std::move(*built_assembly));

  const auto max_bg = std::min<std::size_t>(4U, std::max<std::size_t>(1U, worker_count - 1U));
  if (auto created_bg = bootstrap::BackgroundTasks::create(*impl_->strand,
                                                           *impl_->assembly,
                                                           impl_->cfg,
                                                           bootstrap::BackgroundTaskOptions{
                                                               .max_running = max_bg,
                                                               .automatic_delivery = false,
                                                               .enable_teams = true,
                                                           })) {
    impl_->background_tasks = std::move(*created_bg);
  }

  auto pool = storage::Pool::open(impl_->runtime->cpu_executor(),
                                  storage::PoolOptions{
                                      .path = personal_db,
                                      .reader_count = 1,
                                      .statement_cache_capacity = 32,
                                  });
  if (!pool) {
    error_out = std::string{pool.error().message()};
    return false;
  }
  impl_->personal_pool.emplace(std::move(*pool));
  impl_->reminders = std::make_unique<personal::ReminderStore>(*impl_->personal_pool);
  impl_->desktop_store = std::make_unique<DesktopStore>(*impl_->personal_pool);

  std::vector<std::string> avail_models;
  if (opts.demo_mode) {
    impl_->provider_ptr = &impl_->demo_provider;
    impl_->route.primary.profile = "local-demo";
    impl_->route.primary.model = "orangutan-local-demo";
    avail_models = {"orangutan-local-demo",
                    "claude-opus-4-6",
                    "claude-sonnet-4-6",
                    "claude-haiku-4-5",
                    "gpt-5.4",
                    "gemini-2.5-pro"};
  } else {
    auto http_built = bootstrap::HttpProviderBackend::build(
        impl_->cfg,
        bootstrap::HttpProviderBackendOptions{
            .blocking_executor = impl_->runtime->cpu_executor(),
            .request_timeout = std::chrono::milliseconds{impl_->cfg.runtime().request_timeout_ms},
            .max_stream_bytes = static_cast<std::uint64_t>(impl_->cfg.runtime().stream.max_bytes),
        });
    if (!http_built) {
      error_out = std::string{http_built.error().message()};
      return false;
    }
    impl_->http_backend.emplace(std::move(*http_built));
    impl_->provider_ptr = &impl_->http_backend->system();
    impl_->route = impl_->http_backend->route();
    for (const auto& p : impl_->cfg.profiles()) {
      if (!p.model.empty() && !std::ranges::contains(avail_models, p.model)) {
        avail_models.push_back(p.model);
      }
    }
    if (!impl_->route.primary.model.empty() && !std::ranges::contains(avail_models, impl_->route.primary.model)) {
      avail_models.insert(avail_models.begin(), impl_->route.primary.model);
    }
  }

  impl_->wire_hooks();

  auto scanned_files = bridge_detail::scan_workspace_entries(workspace_abs);
  auto storage_files = bridge_detail::collect_storage_files(state_dir);
  const auto start_ts = bridge_detail::now_ms();

  {
    Impl::StateWrite lock{*impl_};
    const auto first_id = bridge_detail::make_id();
    impl_->state.demo_mode = opts.demo_mode;
    impl_->state.model_name = impl_->route.primary.model;
    impl_->state.workspace_path = workspace_abs.string();
    impl_->state.state_dir = state_dir.string();
    impl_->state.active_conversation_id = first_id;
    impl_->state.conversations = SharedVec<ConversationSummary>::from({
        bridge_detail::make_lead_conversation(first_id, CompanionId::oran, start_ts, false),
    });
    impl_->conv_messages[first_id] = SharedVec<ChatMessage>{};
    impl_->state.messages = SharedVec<ChatMessage>{};
    impl_->state.agents = SharedVec<AgentMemberState>::from(
        bridge_detail::default_agent_members(opts.demo_mode ? std::string_view{} : impl_->route.primary.model));
    impl_->state.workspace_files = SharedVec<WorkspaceFileEntry>::from(std::move(scanned_files));
    impl_->state.computer = ComputerTelemetry{
        .workspace_root = workspace_abs.string(),
        .state_dir = state_dir.string(),
        .audit_db_path = audit_db,
        .sessions_db_path = sessions_db,
        .memory_db_path = memory_db,
        .personal_db_path = personal_db,
        .active_provider = impl_->route.primary.profile,
        .connection_mode = opts.demo_mode ? "Local Demo" : "Live HTTP",
        .worker_threads = static_cast<std::uint32_t>(worker_count),
        .total_tool_calls = 0U,
        .total_turns = 0U,
        .recent_tools = {},
    };
    impl_->state.settings = DesktopSettingsView{
        .model_name = impl_->route.primary.model,
        .provider_name = impl_->route.primary.profile,
        .reasoning_effort = ReasoningEffort::high,
        .permission_policy = impl_->state.permission_policy,
        .context_budget = 200000U,
        .config_path = opts.config_path,
        .available_models = std::move(avail_models),
        .storage_files = SharedVec<StorageFileInfo>::from(std::move(storage_files)),
    };
    bridge_detail::populate_config_settings(impl_->cfg, impl_->route, impl_->state.settings);
    impl_->rebuild_usage_locked(start_ts);
    impl_->active_turns = 0U;
    impl_->turn_done_waiter.reset();
  }

  if (auto r = impl_->runtime->start(); !r) {
    error_out = std::string{r.error().message()};
    return false;
  }
  impl_->stopping.store(false, std::memory_order_release);
  impl_->active_turn_cancelled.store(false, std::memory_order_release);
  impl_->started.store(true, std::memory_order_release);
  impl_->reminder_poll_cancel = std::make_shared<asio::cancellation_signal>();

  // Ensure SQLite schemas exist before start() returns so early user writes never race migration.
  if (auto r = asio::co_spawn(impl_->runtime->cpu_executor(), impl_->reminders->migrate(), asio::use_future).get();
      !r) {
    impl_->report_storage_error("migrate reminders", r.error());
  }
  if (auto r = asio::co_spawn(impl_->runtime->cpu_executor(), impl_->desktop_store->migrate(), asio::use_future).get();
      !r) {
    impl_->report_storage_error("migrate desktop", r.error());
  }

  // Restore persisted conversations before start() returns so early user actions cannot race restore.
  asio::co_spawn(*impl_->strand, impl_->load_persisted_state(), asio::use_future).get();

  {
    std::string init_conv_id;
    std::string init_sid;
    CompanionId init_lead = CompanionId::oran;
    {
      std::lock_guard lock{impl_->mu};
      init_conv_id = impl_->state.active_conversation_id;
      init_lead = impl_->state.lead_companion;
      const auto it = std::ranges::find(impl_->state.conversations, init_conv_id, &ConversationSummary::id);
      if (it != impl_->state.conversations.end()) {
        init_sid = it->session_id;
      }
    }
    if (!init_conv_id.empty() && !init_sid.empty()) {
      impl_->refresh_session_context_async(std::move(init_conv_id), std::move(init_sid), init_lead);
    }
  }

  asio::co_spawn(
      *impl_->strand,
      [this, poll_cancel = impl_->reminder_poll_cancel]() -> async::Awaitable<void> {
        co_await impl_->refresh_all_personal_stores();
        if (!impl_->stopping.load(std::memory_order_acquire)) {
          asio::co_spawn(*impl_->strand, impl_->run_reminder_poller(poll_cancel), asio::detached);
        }
      },
      asio::detached);

  return true;
}

void AgentBridge::stop() {
  if (!impl_->started.load(std::memory_order_acquire)) {
    return;
  }

  std::shared_ptr<asio::cancellation_signal> poll_cancel;
  {
    std::lock_guard lock{impl_->mu};
    impl_->stopping.store(true, std::memory_order_release);
    impl_->active_turn_cancelled.store(true, std::memory_order_release);
    impl_->wake = nullptr;
    poll_cancel = std::move(impl_->reminder_poll_cancel);
    impl_->queued_turns.clear();
    impl_->sync_queued_prompts_locked();
  }

  if (impl_->strand.has_value()) {
    if (poll_cancel) {
      asio::post(*impl_->strand, [poll_cancel]() { poll_cancel->emit(asio::cancellation_type::terminal); });
    }

    // Cancel any active turn, deny open approval gates, and stop the stream coalesce timer on *strand.
    static_cast<void>(asio::co_spawn(
                          *impl_->strand,
                          [this]() -> async::Awaitable<void> {
                            std::shared_ptr<asio::cancellation_signal> cancel;
                            std::vector<std::shared_ptr<asio::steady_timer>> gates;
                            {
                              std::lock_guard lock{impl_->mu};
                              cancel = impl_->active_cancel;
                              for (auto& [_, g] : impl_->approval_gates) {
                                g.decision = false;
                                if (g.timer) {
                                  gates.push_back(g.timer);
                                }
                              }
                            }
                            for (auto& t : gates) {
                              t->cancel();
                            }
                            if (cancel) {
                              cancel->emit(asio::cancellation_type::terminal);
                            }
                            if (impl_->stream_flush_timer.has_value()) {
                              impl_->stream_flush_timer->cancel();
                            }
                            co_return;
                          },
                          asio::use_future)
                          .get());

    if (impl_->background_tasks) {
      static_cast<void>(asio::co_spawn(*impl_->strand, impl_->background_tasks->shutdown(), asio::use_future).get());
    }

    // Await active-turn completion gate on *strand BEFORE draining pending SQLite writes so an in-flight
    // turn cannot finish after drain_pending_writes() and drop its final persist_* writes.
    static_cast<void>(asio::co_spawn(
                          *impl_->strand,
                          [this]() -> async::Awaitable<void> {
                            while (true) {
                              std::shared_ptr<asio::cancellation_signal> cancel;
                              std::vector<std::shared_ptr<asio::steady_timer>> gates;
                              std::shared_ptr<asio::steady_timer> wait_timer;
                              {
                                std::lock_guard lock{impl_->mu};
                                if (impl_->active_turns == 0U) {
                                  break;
                                }
                                cancel = impl_->active_cancel;
                                for (auto& [_, g] : impl_->approval_gates) {
                                  g.decision = false;
                                  if (g.timer) {
                                    gates.push_back(g.timer);
                                  }
                                }
                                wait_timer = std::make_shared<asio::steady_timer>(*impl_->strand);
                                wait_timer->expires_after(std::chrono::milliseconds{3000});
                                impl_->turn_done_waiter = wait_timer;
                              }
                              for (auto& t : gates) {
                                t->cancel();
                              }
                              if (cancel) {
                                cancel->emit(asio::cancellation_type::terminal);
                              }
                              auto [ec] = co_await wait_timer->async_wait(asio::as_tuple(asio::use_awaitable));
                              if (!ec) {
                                break;
                              }
                            }
                            co_return;
                          },
                          asio::use_future)
                          .get());
  }

  impl_->drain_pending_writes();
  if (impl_->runtime) {
    static_cast<void>(impl_->runtime->stop_and_join());
  }
  impl_->stream_flush_timer.reset();
  impl_->background_tasks.reset();
  impl_->started.store(false, std::memory_order_release);
  impl_->stopping.store(false, std::memory_order_release);
}

std::shared_ptr<const AgentSnapshot> AgentBridge::snapshot() const {
  std::lock_guard lock{impl_->mu};
  const std::uint64_t rev = impl_->revision.load(std::memory_order_acquire);
  if (impl_->published && impl_->published_revision == rev) {
    return impl_->published;
  }
  auto next = std::make_shared<AgentSnapshot>(impl_->state);
  next->revision = rev;
  impl_->published = std::move(next);
  impl_->published_revision = rev;
  return impl_->published;
}

std::uint64_t AgentBridge::revision() const noexcept {
  return impl_->revision.load(std::memory_order_acquire);
}

void AgentBridge::set_wake_callback(std::function<void()> cb) {
  std::lock_guard lock{impl_->mu};
  impl_->wake = std::move(cb);
}

void AgentBridge::set_lead_companion(CompanionId id) {
  Impl::StateWrite lock{*impl_};
  impl_->state.lead_companion = id;
  const auto& p = companion_profile(id);
  impl_->state.status_line = std::format("{} is ready", p.name);
}

void AgentBridge::set_permission_policy(std::string policy) {
  if (policy != "ask" && policy != "allow" && policy != "deny") {
    return;
  }
  Impl::StateWrite lock{*impl_};
  if (impl_->state.permission_policy == policy && impl_->state.settings.permission_policy == policy) {
    lock.cancel();
    return;
  }
  impl_->state.permission_policy = policy;
  impl_->state.settings.permission_policy = std::move(policy);
}

std::string AgentBridge::new_conversation() {
  std::optional<ConversationSummary> to_persist;
  std::string created_id;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    // Reuse the active conversation if it is already an empty untitled chat not running an active turn.
    if (!impl_->state.active_conversation_id.empty() &&
        impl_->state.active_conversation_id != impl_->active_turn_conv_id) {
      const auto active_it =
          std::ranges::find(impl_->state.conversations, impl_->state.active_conversation_id, &ConversationSummary::id);
      const auto msg_it = impl_->conv_messages.find(impl_->state.active_conversation_id);
      const bool empty_msgs = (msg_it == impl_->conv_messages.end()) || msg_it->second.empty();
      if (active_it != impl_->state.conversations.end() && active_it->title == "New conversation" && empty_msgs) {
        lock.cancel();
        return active_it->id;
      }
    }
    const auto id = bridge_detail::make_id();
    const auto lead = impl_->state.lead_companion;
    ConversationSummary conv = bridge_detail::make_lead_conversation(id, lead, ts, false);
    bridge_detail::cow_update(impl_->state.conversations, [&conv](std::vector<ConversationSummary>& convs) {
      auto insert_it = std::ranges::find_if(convs, [](const ConversationSummary& c) {
        return !(c.kind == ConversationKind::pinned && c.pinned);
      });
      convs.insert(insert_it, conv);
    });
    impl_->state.active_conversation_id = id;
    impl_->conv_messages[id] = SharedVec<ChatMessage>{};
    impl_->sync_active_conversation_views_locked(id);
    if (!impl_->state.busy) {
      impl_->state.active_mood = CompanionMood::idle;
      impl_->state.status_line = "Ready";
    }
    created_id = id;
    if (impl_->can_persist_locked()) {
      to_persist = std::move(conv);
    }
  }
  if (to_persist.has_value()) {
    impl_->persist_conversation_async(std::move(*to_persist), ts);
  }
  return created_id;
}

void AgentBridge::select_conversation(std::string id) {
  std::string session_id_hex;
  CompanionId lead = CompanionId::oran;
  std::optional<ConversationSummary> cleared_unread_conv;
  std::int64_t cleared_ts = 0;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.conversations, id, &ConversationSummary::id);
    const bool already_active = (impl_->state.active_conversation_id == id);
    const bool had_unread = (it != impl_->state.conversations.end() && it->unread_count > 0U);
    if (it != impl_->state.conversations.end()) {
      session_id_hex = it->session_id;
      if (it->avatar_companion.has_value()) {
        impl_->state.lead_companion = *it->avatar_companion;
      }
    }
    if (already_active && !had_unread) {
      lead = impl_->state.lead_companion;
      lock.cancel();
    } else {
      impl_->state.active_conversation_id = id;
      if (had_unread) {
        bridge_detail::cow_update(
            impl_->state.conversations,
            [this, &id, &cleared_unread_conv, &cleared_ts](std::vector<ConversationSummary>& convs) {
              const auto mut_it = std::ranges::find(convs, id, &ConversationSummary::id);
              if (mut_it != convs.end() && mut_it->unread_count > 0U) {
                mut_it->unread_count = 0U;
                if (impl_->can_persist_locked()) {
                  cleared_unread_conv = *mut_it;
                  cleared_ts = mut_it->updated_at_ms > 0 ? mut_it->updated_at_ms : bridge_detail::now_ms();
                }
              }
            });
      }
      lead = impl_->state.lead_companion;
      impl_->sync_active_conversation_views_locked(id);
      impl_->rebuild_recent_team_members_locked();
    }
  }
  if (cleared_unread_conv.has_value()) {
    impl_->persist_conversation_async(std::move(*cleared_unread_conv), cleared_ts);
  }
  if (!session_id_hex.empty()) {
    impl_->refresh_session_context_async(std::move(id), std::move(session_id_hex), lead);
  }
}

void AgentBridge::rename_conversation(std::string id, std::string title) {
  while (!title.empty() && std::isspace(static_cast<unsigned char>(title.front())) != 0) {
    title.erase(title.begin());
  }
  while (!title.empty() && std::isspace(static_cast<unsigned char>(title.back())) != 0) {
    title.pop_back();
  }
  if (id.empty() || title.empty()) {
    return;
  }
  std::optional<ConversationSummary> to_persist;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.conversations, id, &ConversationSummary::id);
    if (it == impl_->state.conversations.end() || it->title == title) {
      lock.cancel();
      return;
    }
    bridge_detail::cow_update(impl_->state.conversations,
                              [this, &id, &title, &to_persist](std::vector<ConversationSummary>& convs) {
                                const auto mut_it = std::ranges::find(convs, id, &ConversationSummary::id);
                                if (mut_it != convs.end()) {
                                  mut_it->title = std::move(title);
                                  if (impl_->can_persist_locked()) {
                                    to_persist = *mut_it;
                                  }
                                }
                              });
  }
  if (to_persist.has_value()) {
    impl_->persist_conversation_async(std::move(*to_persist), ts);
  }
}

void AgentBridge::toggle_pin_conversation(std::string id) {
  if (id.empty()) {
    return;
  }
  std::optional<ConversationSummary> to_persist;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (std::ranges::find(impl_->state.conversations, id, &ConversationSummary::id) ==
        impl_->state.conversations.end()) {
      lock.cancel();
      return;
    }
    bridge_detail::cow_update(impl_->state.conversations,
                              [this, &id, &to_persist](std::vector<ConversationSummary>& convs) {
                                const auto mut_it = std::ranges::find(convs, id, &ConversationSummary::id);
                                if (mut_it != convs.end()) {
                                  mut_it->pinned = !mut_it->pinned;
                                  if (impl_->can_persist_locked()) {
                                    to_persist = *mut_it;
                                  }
                                }
                              });
  }
  if (to_persist.has_value()) {
    impl_->persist_conversation_async(std::move(*to_persist), ts);
  }
}

std::optional<AgentBridge::DeletedConversation> AgentBridge::delete_conversation(std::string id) {
  if (id.empty()) {
    return std::nullopt;
  }
  std::optional<DeletedConversation> deleted;
  std::optional<std::string> delete_id;
  std::optional<ConversationSummary> persist_replacement;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.busy && id == impl_->active_turn_conv_id) {
      lock.cancel();
      return std::nullopt;
    }
    const auto it = std::ranges::find(impl_->state.conversations, id, &ConversationSummary::id);
    if (it == impl_->state.conversations.end()) {
      lock.cancel();
      return std::nullopt;
    }
    const auto msg_it = impl_->conv_messages.find(id);
    deleted = DeletedConversation{
        .summary = *it,
        .messages = msg_it != impl_->conv_messages.end() ? msg_it->second.copy_vec() : std::vector<ChatMessage>{},
    };
    bridge_detail::cow_update(impl_->state.conversations, [&id](std::vector<ConversationSummary>& convs) {
      std::erase_if(convs, [&id](const ConversationSummary& c) { return c.id == id; });
    });
    impl_->conv_messages.erase(id);
    impl_->conv_session_context.erase(id);
    impl_->conv_recalled_notes.erase(id);
    impl_->conv_touched_files.erase(id);
    impl_->conv_team_runs.erase(id);

    const std::size_t erased_queued =
        std::erase_if(impl_->queued_turns, [&id](const Impl::QueuedTurn& q) { return q.conv_id == id; });
    if (erased_queued > 0U) {
      impl_->sync_queued_prompts_locked();
    }

    if (impl_->can_persist_locked()) {
      delete_id = id;
    }
    if (impl_->state.conversations.empty()) {
      const auto fresh_id = bridge_detail::make_id();
      ConversationSummary fresh = bridge_detail::make_lead_conversation(fresh_id, CompanionId::oran, ts, false);
      impl_->state.conversations = SharedVec<ConversationSummary>::from({fresh});
      impl_->conv_messages[fresh_id] = SharedVec<ChatMessage>{};
      if (impl_->can_persist_locked()) {
        persist_replacement = std::move(fresh);
      }
    }
    if (impl_->state.active_conversation_id == id) {
      const auto& next = impl_->state.conversations.front();
      impl_->state.active_conversation_id = next.id;
      if (next.avatar_companion.has_value()) {
        impl_->state.lead_companion = *next.avatar_companion;
      }
      impl_->sync_active_conversation_views_locked(next.id);
    }
    impl_->rebuild_recent_team_members_locked();
  }
  if (delete_id.has_value()) {
    impl_->persist_delete_conversation_async(std::move(*delete_id));
  }
  if (persist_replacement.has_value()) {
    impl_->persist_conversation_async(std::move(*persist_replacement), ts);
  }
  return deleted;
}

void AgentBridge::restore_conversation(ConversationSummary summary, SharedVec<ChatMessage> messages) {
  if (summary.id.empty()) {
    return;
  }
  const std::int64_t ts = summary.updated_at_ms > 0 ? summary.updated_at_ms : bridge_detail::now_ms();
  const std::string cid = summary.id;
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    bridge_detail::cow_update(impl_->state.conversations, [&cid, &summary](std::vector<ConversationSummary>& convs) {
      std::erase_if(convs, [&cid](const ConversationSummary& c) { return c.id == cid; });
      auto insert_it = summary.pinned
                           ? convs.begin()
                           : std::ranges::find_if(convs, [](const ConversationSummary& c) { return !c.pinned; });
      convs.insert(insert_it, summary);
    });
    impl_->conv_messages[cid] = messages;
    for (const auto& m : std::views::reverse(messages)) {
      if (m.kind == ChatItemKind::parallel_run && m.parallel_run.has_value()) {
        impl_->conv_team_runs[cid] = *m.parallel_run;
        break;
      }
    }
    impl_->state.active_conversation_id = cid;
    if (summary.avatar_companion.has_value()) {
      impl_->state.lead_companion = *summary.avatar_companion;
    }
    impl_->sync_active_conversation_views_locked(cid);
    impl_->rebuild_recent_team_members_locked();
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->persist_conversation_async(std::move(summary), ts);
    impl_->persist_messages_async(cid, messages.copy_vec());
  }
}

void AgentBridge::restore_conversation(ConversationSummary summary, std::vector<ChatMessage> messages) {
  restore_conversation(std::move(summary), SharedVec<ChatMessage>::from(std::move(messages)));
}

std::string AgentBridge::create_channel(std::string title, std::vector<CompanionId> members) {
  if (title.empty()) {
    title = "#new-topic";
  }
  if (members.empty()) {
    members = {CompanionId::oran};
  }
  std::optional<ConversationSummary> to_persist;
  std::string created_id;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    const auto id = bridge_detail::make_id();
    const auto lead = members.front();
    const auto subtitle =
        members.size() == 1U ? std::string{companion_profile(lead).name} : std::format("{} members", members.size());
    ConversationSummary ch{
        .id = id,
        .session_id = id,
        .title = std::move(title),
        .kind = ConversationKind::channel,
        .subtitle = subtitle,
        .avatar_companion = lead,
        .preview_text = "Topic created",
        .updated_at_ms = ts,
        .time_label = bridge_detail::format_clock_12h(ts),
        .unread_count = 0U,
        .members = std::move(members),
        .pinned = false,
    };
    bridge_detail::cow_update(impl_->state.conversations,
                              [&ch](std::vector<ConversationSummary>& convs) { convs.push_back(ch); });
    impl_->conv_messages[id] = SharedVec<ChatMessage>{};
    impl_->state.active_conversation_id = id;
    impl_->sync_active_conversation_views_locked(id);
    impl_->state.lead_companion = lead;
    created_id = id;
    if (impl_->can_persist_locked()) {
      to_persist = std::move(ch);
    }
  }
  if (to_persist.has_value()) {
    impl_->persist_conversation_async(std::move(*to_persist), ts);
  }
  return created_id;
}

void AgentBridge::select_agent_dm(CompanionId companion) {
  std::string selected_id;
  std::string selected_sid;
  {
    Impl::StateWrite lock{*impl_};
    impl_->state.lead_companion = companion;
    const auto it = std::ranges::find_if(impl_->state.conversations, [companion](const ConversationSummary& c) {
      return c.kind == ConversationKind::employee_dm && c.avatar_companion == companion;
    });
    if (it != impl_->state.conversations.end()) {
      selected_id = it->id;
      selected_sid = it->session_id;
      if (it->unread_count > 0U) {
        bridge_detail::cow_update(impl_->state.conversations, [&selected_id](std::vector<ConversationSummary>& convs) {
          const auto mut_it = std::ranges::find(convs, selected_id, &ConversationSummary::id);
          if (mut_it != convs.end()) {
            mut_it->unread_count = 0U;
          }
        });
      }
      impl_->state.active_conversation_id = selected_id;
      impl_->sync_active_conversation_views_locked(selected_id);
    } else if (!impl_->state.conversations.empty()) {
      const auto active_it =
          std::ranges::find(impl_->state.conversations, impl_->state.active_conversation_id, &ConversationSummary::id);
      const auto& target =
          (active_it != impl_->state.conversations.end()) ? *active_it : impl_->state.conversations.front();
      selected_id = target.id;
      selected_sid = target.session_id;
      impl_->state.active_conversation_id = target.id;
      impl_->sync_active_conversation_views_locked(target.id);
    }
  }
  if (!selected_id.empty() && !selected_sid.empty()) {
    impl_->refresh_session_context_async(std::move(selected_id), std::move(selected_sid), companion);
  }
}

void AgentBridge::mark_conversation_read(std::string id) {
  std::optional<ConversationSummary> to_persist;
  std::int64_t ts = 0;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.conversations, id, &ConversationSummary::id);
    if (it == impl_->state.conversations.end() || it->unread_count == 0U) {
      lock.cancel();
      return;
    }
    bridge_detail::cow_update(impl_->state.conversations,
                              [this, &id, &to_persist, &ts](std::vector<ConversationSummary>& convs) {
                                const auto mut_it = std::ranges::find(convs, id, &ConversationSummary::id);
                                if (mut_it != convs.end() && mut_it->unread_count > 0U) {
                                  mut_it->unread_count = 0U;
                                  if (impl_->can_persist_locked()) {
                                    to_persist = *mut_it;
                                    ts = mut_it->updated_at_ms > 0 ? mut_it->updated_at_ms : bridge_detail::now_ms();
                                  }
                                }
                              });
  }
  if (to_persist.has_value()) {
    impl_->persist_conversation_async(std::move(*to_persist), ts);
  }
}

bool AgentBridge::send_message(std::string text) {
  return send_message_with_context(std::move(text), {}, {}, {});
}

bool AgentBridge::send_message_with_reply(std::string text, std::string quoted_sender, std::string quoted_text) {
  return send_message_with_context(std::move(text), std::move(quoted_sender), std::move(quoted_text), {});
}

bool AgentBridge::send_message_with_context(std::string text,
                                            std::string quoted_sender,
                                            std::string quoted_text,
                                            std::vector<std::string> attached_files) {
  if (text.empty() || !impl_->started.load(std::memory_order_acquire) ||
      impl_->stopping.load(std::memory_order_acquire)) {
    return false;
  }
  std::optional<Impl::PreparedTurn> prepared;
  {
    Impl::StateWrite lock{*impl_};
    if (!impl_->started.load(std::memory_order_acquire) || impl_->stopping.load(std::memory_order_acquire)) {
      lock.cancel();
      return false;
    }
    if (impl_->state.busy) {
      impl_->queued_turns.push_back(Impl::QueuedTurn{
          .conv_id = impl_->state.active_conversation_id,
          .text = std::move(text),
          .quoted_sender = std::move(quoted_sender),
          .quoted_text = std::move(quoted_text),
          .attached_files = std::move(attached_files),
      });
      impl_->sync_queued_prompts_locked();
      return true;
    }
    prepared = impl_->begin_turn_locked(std::move(text),
                                        std::move(quoted_sender),
                                        std::move(quoted_text),
                                        std::move(attached_files),
                                        {},
                                        true,
                                        {});
  }
  impl_->dispatch_prepared_turn(*this, std::move(*prepared));
  return true;
}

void AgentBridge::cancel_queued_prompt(std::size_t index) {
  Impl::StateWrite lock{*impl_};
  if (index >= impl_->queued_turns.size()) {
    lock.cancel();
    return;
  }
  impl_->queued_turns.erase(impl_->queued_turns.begin() + static_cast<std::ptrdiff_t>(index));
  impl_->sync_queued_prompts_locked();
}

void AgentBridge::clear_queued_prompts() {
  Impl::StateWrite lock{*impl_};
  if (impl_->queued_turns.empty()) {
    lock.cancel();
    return;
  }
  impl_->queued_turns.clear();
  impl_->sync_queued_prompts_locked();
}

bool AgentBridge::regenerate_last_response() {
  if (!impl_->started.load(std::memory_order_acquire) || impl_->stopping.load(std::memory_order_acquire)) {
    return false;
  }
  std::optional<Impl::PreparedTurn> prepared;
  {
    Impl::StateWrite lock{*impl_};
    if (!impl_->started.load(std::memory_order_acquire) || impl_->stopping.load(std::memory_order_acquire) ||
        impl_->state.busy) {
      lock.cancel();
      return false;
    }
    const std::string conv_id = impl_->state.active_conversation_id;
    const auto msg_it = impl_->conv_messages.find(conv_id);
    if (msg_it == impl_->conv_messages.end()) {
      lock.cancel();
      return false;
    }
    const auto& list = msg_it->second;
    std::size_t last_user_idx = list.size();
    for (std::size_t i = list.size(); i-- > 0U;) {
      if (list[i].is_user && list[i].kind == ChatItemKind::message) {
        last_user_idx = i;
        break;
      }
    }
    if (last_user_idx >= list.size() || list[last_user_idx].text.empty()) {
      lock.cancel();
      return false;
    }
    std::string text = list[last_user_idx].text;
    std::string quoted_sender = list[last_user_idx].quoted_sender;
    std::string quoted_text = list[last_user_idx].quoted_text;
    std::vector<std::string> attachments = list[last_user_idx].attachments;
    impl_->mutate_conv_messages_locked(conv_id, [last_user_idx](std::vector<ChatMessage>& msgs) {
      msgs.resize(last_user_idx + 1U);
    });
    prepared = impl_->begin_turn_locked(std::move(text),
                                        std::move(quoted_sender),
                                        std::move(quoted_text),
                                        std::move(attachments),
                                        {},
                                        false,
                                        conv_id);
  }
  impl_->dispatch_prepared_turn(*this, std::move(*prepared));
  return true;
}

void AgentBridge::toggle_reaction(std::string msg_id, std::string reaction_key) {
  if (msg_id.empty() || reaction_key.empty()) {
    return;
  }
  auto apply_toggle = [&reaction_key](ChatMessage& m) {
    auto it = std::ranges::find(m.reactions, reaction_key, &MessageReaction::key);
    if (it != m.reactions.end()) {
      if (it->user_reacted) {
        it->user_reacted = false;
        if (it->count > 1U) {
          --it->count;
        } else {
          m.reactions.erase(it);
        }
      } else {
        it->user_reacted = true;
        ++it->count;
      }
    } else {
      m.reactions.push_back(MessageReaction{
          .key = reaction_key,
          .count = 1U,
          .user_reacted = true,
      });
    }
  };

  struct ReactionUpsert {
    std::string conv_id;
    std::size_t seq{0U};
    ChatMessage message{};
  };
  std::optional<ReactionUpsert> to_persist;
  {
    Impl::StateWrite lock{*impl_};
    std::string matched_cid;
    std::size_t matched_seq = 0U;
    for (const auto& [cid, list] : impl_->conv_messages) {
      for (std::size_t seq = 0U; seq < list.size(); ++seq) {
        if (list[seq].id == msg_id) {
          matched_cid = cid;
          matched_seq = seq;
          break;
        }
      }
      if (!matched_cid.empty()) {
        break;
      }
    }
    if (matched_cid.empty()) {
      lock.cancel();
      return;
    }
    impl_->mutate_conv_messages_locked(
        matched_cid,
        [this, &apply_toggle, matched_seq, &to_persist, &matched_cid](std::vector<ChatMessage>& msgs) {
          apply_toggle(msgs[matched_seq]);
          if (impl_->can_persist_locked()) {
            to_persist = ReactionUpsert{.conv_id = matched_cid, .seq = matched_seq, .message = msgs[matched_seq]};
          }
        });
  }
  if (to_persist.has_value()) {
    impl_->persist_message_upsert_async(std::move(to_persist->conv_id),
                                        to_persist->seq,
                                        std::move(to_persist->message));
  }
}

void AgentBridge::stop_active_turn() {
  if (!impl_->started.load(std::memory_order_acquire) || !impl_->strand.has_value()) {
    return;
  }
  impl_->active_turn_cancelled.store(true, std::memory_order_release);
  asio::co_spawn(
      *impl_->strand,
      [this]() -> async::Awaitable<void> {
        std::shared_ptr<asio::cancellation_signal> cancel;
        std::vector<std::shared_ptr<asio::steady_timer>> timers;
        {
          Impl::StateWrite lock{*impl_};
          cancel = impl_->active_cancel;
          const bool had_queued = !impl_->queued_turns.empty();
          if (had_queued) {
            impl_->queued_turns.clear();
            impl_->sync_queued_prompts_locked();
          }
          for (auto& [_, g] : impl_->approval_gates) {
            g.decision = false;
            if (g.timer) {
              timers.push_back(g.timer);
            }
          }
          if (!had_queued) {
            lock.cancel();
          }
        }
        for (auto& t : timers) {
          t->cancel();
        }
        if (cancel) {
          cancel->emit(asio::cancellation_type::terminal);
        }
        co_return;
      },
      asio::detached);
}

void AgentBridge::resolve_approval(std::string approval_id, bool approve) {
  if (approval_id.empty()) {
    return;
  }
  {
    Impl::StateWrite lock{*impl_};
    const bool matches_pending =
        std::ranges::any_of(impl_->state.pending_approvals,
                            [&approval_id](const PendingApprovalView& p) { return p.id == approval_id; }) ||
        (impl_->state.pending_approval.has_value() && impl_->state.pending_approval->id == approval_id);
    const bool updated_parallel = impl_->resolve_parallel_runs_locked(approval_id, approve);
    if (impl_->showcase_pinned && (matches_pending || updated_parallel)) {
      apply_showcase_approval_resolution(impl_->state, approval_id, approve);
      return;
    }
    if (!updated_parallel) {
      lock.cancel();
    }
  }
  if (!impl_->started.load(std::memory_order_acquire) || !impl_->strand.has_value()) {
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this, approval_id = std::move(approval_id), approve]() -> async::Awaitable<void> {
        std::shared_ptr<asio::steady_timer> timer;
        {
          std::lock_guard lock{impl_->mu};
          if (auto it = impl_->approval_gates.find(approval_id); it != impl_->approval_gates.end()) {
            it->second.decision = approve;
            timer = it->second.timer;
          }
        }
        if (timer) {
          timer->cancel();
        }
        co_return;
      },
      asio::detached);
}

void AgentBridge::resolve_approval(bool approve) {
  std::string approval_id;
  {
    std::lock_guard lock{impl_->mu};
    if (impl_->state.pending_approval.has_value()) {
      approval_id = impl_->state.pending_approval->id;
    } else {
      for (const auto& m : impl_->state.messages) {
        if (m.kind == ChatItemKind::parallel_run && m.parallel_run.has_value()) {
          for (const auto& br : m.parallel_run->branches) {
            if (br.inline_approval.has_value()) {
              approval_id = br.inline_approval->id;
              break;
            }
          }
        }
        if (!approval_id.empty()) {
          break;
        }
      }
    }
  }
  if (!approval_id.empty()) {
    resolve_approval(std::move(approval_id), approve);
  }
}

void AgentBridge::add_memory_note(std::string title, std::string body, std::string scope) {
  if (!impl_->started.load(std::memory_order_acquire) || title.empty() || body.empty()) {
    return;
  }
  scope = normalize_note_scope(scope);
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      bridge_detail::cow_update(impl_->state.notes, [&scope, &title, &body](std::vector<MemoryNoteView>& notes) {
        notes.insert(notes.begin(),
                     MemoryNoteView{
                         .id = bridge_detail::make_id(),
                         .scope = scope,
                         .title = title,
                         .body = body,
                         .created_at_ms = bridge_detail::now_ms(),
                     });
      });
      return;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this, title = std::move(title), body = std::move(body), scope = std::move(scope)]() mutable
                           -> async::Awaitable<void> {
    if (impl_->assembly.has_value()) {
      if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
        const auto now = core::time::now_utc();
        const std::string sk = scope_key_for_note(scope);
        memory::longterm::Record rec{
            .key = memory::longterm::RecordKey{.id = bridge_detail::make_id(), .scope_key = sk},
            .kind = scope == "shared" ? memory::longterm::RecordKind::project : memory::longterm::RecordKind::user,
            .title = std::move(title),
            .body = std::move(body),
            .created_at = now,
            .updated_at = now,
            .last_read_at = now,
            .importance = 0.7,
            .tags = {},
            .linked_record_ids = {},
            .shadow = false,
        };
        if (auto res = co_await backend->upsert(std::move(rec)); !res) {
          impl_->report_storage_error("save note", res.error());
        }
      }
    }
    co_await impl_->refresh_memory_notes_on_cpu();
  });
}

void AgentBridge::update_memory_note(std::string id,
                                     std::string title,
                                     std::string body,
                                     std::string scope,
                                     std::string old_scope) {
  if (!impl_->started.load(std::memory_order_acquire) || id.empty() || title.empty() || body.empty()) {
    return;
  }
  scope = normalize_note_scope(scope);
  old_scope = old_scope.empty() ? scope : normalize_note_scope(old_scope);
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      const auto it = std::ranges::find_if(impl_->state.notes, [&id, &old_scope](const MemoryNoteView& n) {
        return n.id == id && n.scope == old_scope;
      });
      if (it == impl_->state.notes.end()) {
        lock.cancel();
        return;
      }
      bridge_detail::cow_update(impl_->state.notes,
                                [&id, &old_scope, &title, &body, &scope](std::vector<MemoryNoteView>& notes) {
                                  for (auto& n : notes) {
                                    if (n.id == id && n.scope == old_scope) {
                                      n.title = title;
                                      n.body = body;
                                      n.scope = scope;
                                      break;
                                    }
                                  }
                                });
      return;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this,
                        id = std::move(id),
                        title = std::move(title),
                        body = std::move(body),
                        scope = std::move(scope),
                        old_scope = std::move(old_scope)]() mutable -> async::Awaitable<void> {
    if (impl_->assembly.has_value()) {
      if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
        const auto now = core::time::now_utc();
        const std::string new_sk = scope_key_for_note(scope);
        const std::string old_sk = scope_key_for_note(old_scope);

        auto existing = co_await backend->get(memory::longterm::RecordKey{.id = id, .scope_key = old_sk});
        memory::longterm::Record rec{
            .key = memory::longterm::RecordKey{.id = id, .scope_key = new_sk},
            .kind = scope == "shared" ? memory::longterm::RecordKind::project : memory::longterm::RecordKind::user,
            .title = std::move(title),
            .body = std::move(body),
            .created_at = existing ? existing->created_at : now,
            .updated_at = now,
            .last_read_at = now,
            .importance = existing ? existing->importance : 0.7,
            .tags = existing ? existing->tags : std::vector<std::string>{},
            .linked_record_ids = existing ? existing->linked_record_ids : std::vector<std::string>{},
            .shadow = false,
        };
        // Upsert into the target scope first; remove the source scope only after commit succeeds.
        auto upsert_res = co_await backend->upsert(std::move(rec));
        if (!upsert_res) {
          impl_->report_storage_error("update note", upsert_res.error());
        } else if (old_sk != new_sk) {
          if (auto rm_res = co_await backend->remove(memory::longterm::RecordKey{.id = id, .scope_key = old_sk});
              !rm_res) {
            impl_->report_storage_error("remove moved note", rm_res.error());
          }
        }
      }
    }
    co_await impl_->refresh_memory_notes_on_cpu();
  });
}

std::optional<MemoryNoteView> AgentBridge::delete_memory_note(std::string id, std::string scope) {
  if (!impl_->started.load(std::memory_order_acquire) || id.empty()) {
    return std::nullopt;
  }
  scope = normalize_note_scope(scope);
  std::optional<MemoryNoteView> deleted;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find_if(impl_->state.notes, [&id, &scope](const MemoryNoteView& n) {
      return n.id == id && n.scope == scope;
    });
    if (it != impl_->state.notes.end()) {
      deleted = *it;
    }
    if (impl_->showcase_pinned) {
      if (!deleted.has_value()) {
        lock.cancel();
        return std::nullopt;
      }
      bridge_detail::cow_update(impl_->state.notes, [&id, &scope](std::vector<MemoryNoteView>& notes) {
        std::erase_if(notes, [&id, &scope](const MemoryNoteView& n) { return n.id == id && n.scope == scope; });
      });
      return deleted;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this, id = std::move(id), scope = std::move(scope)]() mutable -> async::Awaitable<void> {
    if (impl_->assembly.has_value()) {
      if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
        const std::string sk = scope_key_for_note(scope);
        if (auto res = co_await backend->remove(memory::longterm::RecordKey{.id = id, .scope_key = sk}); !res) {
          impl_->report_storage_error("delete note", res.error());
        }
      }
    }
    co_await impl_->refresh_memory_notes_on_cpu();
  });
  return deleted;
}

void AgentBridge::restore_memory_note(MemoryNoteView note) {
  if (!impl_->started.load(std::memory_order_acquire) || note.title.empty() || note.body.empty()) {
    return;
  }
  note.scope = normalize_note_scope(note.scope);
  if (note.id.empty()) {
    note.id = bridge_detail::make_id();
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      bridge_detail::cow_update(impl_->state.notes, [&note](std::vector<MemoryNoteView>& notes) {
        std::erase_if(notes, [&note](const MemoryNoteView& n) { return n.id == note.id && n.scope == note.scope; });
        notes.insert(notes.begin(), note);
      });
      return;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this, note = std::move(note)]() mutable -> async::Awaitable<void> {
    if (impl_->assembly.has_value()) {
      if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
        const auto now = core::time::now_utc();
        const std::string sk = scope_key_for_note(note.scope);
        memory::longterm::Record rec{
            .key = memory::longterm::RecordKey{.id = std::move(note.id), .scope_key = sk},
            .kind = note.scope == "shared" ? memory::longterm::RecordKind::project : memory::longterm::RecordKind::user,
            .title = std::move(note.title),
            .body = std::move(note.body),
            .created_at = epoch_ms_to_time(note.created_at_ms, now),
            .updated_at = now,
            .last_read_at = now,
            .importance = note.importance > 0.0 ? note.importance : 0.7,
            .tags = std::move(note.tags),
            .linked_record_ids = std::move(note.linked_record_ids),
            .shadow = false,
        };
        if (auto res = co_await backend->upsert(std::move(rec)); !res) {
          impl_->report_storage_error("restore note", res.error());
        }
      }
    }
    co_await impl_->refresh_memory_notes_on_cpu();
  });
}

void AgentBridge::add_reminder(std::string title, std::int64_t due_at_ms) {
  if (!impl_->started.load(std::memory_order_acquire) || title.empty()) {
    return;
  }
  const auto created_at_ms = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      bridge_detail::cow_update(impl_->state.reminders,
                                [&title, due_at_ms, created_at_ms](std::vector<ReminderView>& reminders) {
                                  reminders.insert(reminders.begin(),
                                                   ReminderView{
                                                       .id = bridge_detail::make_id(),
                                                       .title = title,
                                                       .due_at_ms = due_at_ms,
                                                       .completed = false,
                                                       .created_at_ms = created_at_ms,
                                                   });
                                });
      return;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this, title = std::move(title), due_at_ms, created_at_ms]() mutable -> async::Awaitable<void> {
    if (impl_->reminders != nullptr) {
      personal::Reminder rem{
          .id = bridge_detail::make_id(),
          .title = std::move(title),
          .due_at_ms = due_at_ms,
          .completed = false,
          .notified = false,
          .created_at_ms = created_at_ms,
      };
      if (auto res = co_await impl_->reminders->add(std::move(rem)); !res) {
        impl_->report_storage_error("add reminder", res.error());
      }
    }
    co_await impl_->refresh_reminders_on_cpu();
  });
}

void AgentBridge::toggle_reminder(std::string id, bool completed) {
  if (!impl_->started.load(std::memory_order_acquire) || id.empty()) {
    return;
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      const auto it = std::ranges::find(impl_->state.reminders, id, &ReminderView::id);
      if (it == impl_->state.reminders.end() || it->completed == completed) {
        lock.cancel();
        return;
      }
      bridge_detail::cow_update(impl_->state.reminders, [&id, completed](std::vector<ReminderView>& reminders) {
        const auto mut_it = std::ranges::find(reminders, id, &ReminderView::id);
        if (mut_it != reminders.end()) {
          mut_it->completed = completed;
        }
      });
      return;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this, id = std::move(id), completed]() mutable -> async::Awaitable<void> {
    if (impl_->reminders != nullptr) {
      if (auto res = co_await impl_->reminders->mark_completed(std::move(id), completed); !res) {
        impl_->report_storage_error("toggle reminder", res.error());
      }
    }
    co_await impl_->refresh_reminders_on_cpu();
  });
}

std::optional<ReminderView> AgentBridge::delete_reminder(std::string id) {
  if (!impl_->started.load(std::memory_order_acquire) || id.empty()) {
    return std::nullopt;
  }
  std::optional<ReminderView> deleted;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.reminders, id, &ReminderView::id);
    if (it != impl_->state.reminders.end()) {
      deleted = *it;
    }
    if (impl_->showcase_pinned) {
      if (!deleted.has_value()) {
        lock.cancel();
        return std::nullopt;
      }
      bridge_detail::cow_update(impl_->state.reminders, [&id](std::vector<ReminderView>& reminders) {
        std::erase_if(reminders, [&id](const ReminderView& r) { return r.id == id; });
      });
      return deleted;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this, id = std::move(id)]() mutable -> async::Awaitable<void> {
    if (impl_->reminders != nullptr) {
      if (auto res = co_await impl_->reminders->remove(std::move(id)); !res) {
        impl_->report_storage_error("delete reminder", res.error());
      }
    }
    co_await impl_->refresh_reminders_on_cpu();
  });
  return deleted;
}

void AgentBridge::restore_reminder(ReminderView reminder) {
  if (!impl_->started.load(std::memory_order_acquire) || reminder.title.empty()) {
    return;
  }
  if (reminder.id.empty()) {
    reminder.id = bridge_detail::make_id();
  }
  if (reminder.created_at_ms <= 0) {
    reminder.created_at_ms = bridge_detail::now_ms();
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      bridge_detail::cow_update(impl_->state.reminders, [&reminder](std::vector<ReminderView>& reminders) {
        std::erase_if(reminders, [&reminder](const ReminderView& r) { return r.id == reminder.id; });
        reminders.insert(reminders.begin(), reminder);
      });
      return;
    }
    lock.cancel();
  }
  impl_->enqueue_write([this, reminder = std::move(reminder)]() mutable -> async::Awaitable<void> {
    if (impl_->reminders != nullptr) {
      personal::Reminder rem{
          .id = std::move(reminder.id),
          .title = std::move(reminder.title),
          .due_at_ms = reminder.due_at_ms,
          .completed = reminder.completed,
          .notified = reminder.completed,
          .created_at_ms = reminder.created_at_ms,
      };
      if (auto res = co_await impl_->reminders->add(std::move(rem)); !res) {
        impl_->report_storage_error("restore reminder", res.error());
      }
    }
    co_await impl_->refresh_reminders_on_cpu();
  });
}

void AgentBridge::toggle_routine(std::string routine_id, bool enabled) {
  if (routine_id.empty()) {
    return;
  }
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.routines, routine_id, &RoutineView::id);
    if (it == impl_->state.routines.end()) {
      lock.cancel();
      return;
    }
    bridge_detail::cow_update(impl_->state.routines, [&routine_id, enabled](std::vector<RoutineView>& routines) {
      const auto mut_it = std::ranges::find(routines, routine_id, &RoutineView::id);
      if (mut_it != routines.end()) {
        mut_it->enabled = enabled;
      }
    });
    persist = impl_->can_persist_locked();
  }
  if (!persist) {
    return;
  }
  impl_->enqueue_write([this, routine_id = std::move(routine_id), enabled]() mutable -> async::Awaitable<void> {
    if (impl_->desktop_store != nullptr) {
      if (auto res = co_await impl_->desktop_store->update_routine_enabled(std::move(routine_id), enabled); !res) {
        impl_->report_storage_error("toggle trigger", res.error());
      }
    }
    co_await impl_->refresh_routines_on_cpu();
  });
}

void AgentBridge::add_routine(std::string title,
                              std::string trigger_desc,
                              std::string schedule_label,
                              RoutineIconKind icon_kind) {
  if (title.empty()) {
    return;
  }
  if (trigger_desc.empty()) {
    trigger_desc = "Manual or scheduled trigger · workspace";
  }
  if (schedule_label.empty()) {
    schedule_label = "On trigger";
  }

  const auto ts = bridge_detail::now_ms();
  RoutineView item{
      .id = bridge_detail::make_id(),
      .title = std::move(title),
      .trigger_desc = std::move(trigger_desc),
      .schedule_label = std::move(schedule_label),
      .enabled = true,
      .icon_kind = icon_kind,
      .last_run_at_ms = 0,
      .last_run_label = "Never",
      .conversation_id = {},
  };

  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    item.conversation_id = impl_->state.active_conversation_id;
    bridge_detail::cow_update(impl_->state.routines,
                              [&item](std::vector<RoutineView>& routines) { routines.insert(routines.begin(), item); });
    persist = impl_->can_persist_locked();
  }
  if (!persist) {
    return;
  }
  impl_->enqueue_write([this, item = std::move(item), ts]() mutable -> async::Awaitable<void> {
    if (impl_->desktop_store != nullptr) {
      if (auto res = co_await impl_->desktop_store->upsert_routine(std::move(item), ts); !res) {
        impl_->report_storage_error("save trigger", res.error());
      }
    }
    co_await impl_->refresh_routines_on_cpu();
  });
}

bool AgentBridge::run_routine_now(std::string routine_id) {
  if (routine_id.empty() || !impl_->started.load(std::memory_order_acquire) ||
      impl_->stopping.load(std::memory_order_acquire)) {
    return false;
  }
  const auto run_ts = bridge_detail::now_ms();
  std::string run_label = bridge_detail::format_clock_12h(run_ts);
  bool persist = false;
  std::optional<Impl::PreparedTurn> prepared;
  {
    Impl::StateWrite lock{*impl_};
    if (!impl_->started.load(std::memory_order_acquire) || impl_->stopping.load(std::memory_order_acquire) ||
        impl_->state.busy) {
      lock.cancel();
      return false;
    }
    const auto it = std::ranges::find(impl_->state.routines, routine_id, &RoutineView::id);
    if (it == impl_->state.routines.end()) {
      lock.cancel();
      return false;
    }
    const std::string title = it->title;
    const std::string trigger_desc = it->trigger_desc;
    const std::string target_conv_id = it->conversation_id;

    bridge_detail::cow_update(impl_->state.routines,
                              [&routine_id, run_ts, &run_label](std::vector<RoutineView>& routines) {
                                const auto mut_it = std::ranges::find(routines, routine_id, &RoutineView::id);
                                if (mut_it != routines.end()) {
                                  mut_it->last_run_at_ms = run_ts;
                                  mut_it->last_run_label = run_label;
                                }
                              });
    persist = impl_->can_persist_locked();

    if (!target_conv_id.empty() &&
        std::ranges::find(impl_->state.conversations, target_conv_id, &ConversationSummary::id) !=
            impl_->state.conversations.end()) {
      impl_->state.active_conversation_id = target_conv_id;
      impl_->sync_active_conversation_views_locked(target_conv_id);
    }

    prepared = impl_->begin_turn_locked(std::format("Run routine \"{}\": {}", title, trigger_desc),
                                        {},
                                        {},
                                        {},
                                        {},
                                        true,
                                        impl_->state.active_conversation_id);
  }
  if (persist) {
    impl_->enqueue_write([this, routine_id = std::move(routine_id), run_label = std::move(run_label), run_ts]() mutable
                             -> async::Awaitable<void> {
      if (impl_->desktop_store != nullptr) {
        if (auto res = co_await impl_->desktop_store->update_routine_last_run(std::move(routine_id),
                                                                              std::move(run_label),
                                                                              run_ts);
            !res) {
          impl_->report_storage_error("update trigger run", res.error());
        }
      }
    });
  }
  impl_->dispatch_prepared_turn(*this, std::move(*prepared));
  return true;
}

std::optional<RoutineView> AgentBridge::delete_routine(std::string routine_id) {
  if (routine_id.empty()) {
    return std::nullopt;
  }
  std::optional<RoutineView> deleted;
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.routines, routine_id, &RoutineView::id);
    if (it == impl_->state.routines.end()) {
      lock.cancel();
      return std::nullopt;
    }
    deleted = *it;
    bridge_detail::cow_update(impl_->state.routines, [&routine_id](std::vector<RoutineView>& routines) {
      std::erase_if(routines, [&routine_id](const RoutineView& r) { return r.id == routine_id; });
    });
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->enqueue_write([this, routine_id = std::move(routine_id)]() mutable -> async::Awaitable<void> {
      if (impl_->desktop_store != nullptr) {
        if (auto res = co_await impl_->desktop_store->delete_routine(std::move(routine_id)); !res) {
          impl_->report_storage_error("delete trigger", res.error());
        }
      }
      co_await impl_->refresh_routines_on_cpu();
    });
  }
  return deleted;
}

void AgentBridge::restore_routine(RoutineView routine) {
  if (routine.id.empty() || routine.title.empty()) {
    return;
  }
  const auto ts = bridge_detail::now_ms();
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    bridge_detail::cow_update(impl_->state.routines, [&routine](std::vector<RoutineView>& routines) {
      std::erase_if(routines, [&routine](const RoutineView& r) { return r.id == routine.id; });
      routines.insert(routines.begin(), routine);
    });
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->enqueue_write([this, item = std::move(routine), ts]() mutable -> async::Awaitable<void> {
      if (impl_->desktop_store != nullptr) {
        if (auto res = co_await impl_->desktop_store->upsert_routine(std::move(item), ts); !res) {
          impl_->report_storage_error("restore trigger", res.error());
        }
      }
      co_await impl_->refresh_routines_on_cpu();
    });
  }
}

void AgentBridge::settle_coding_thread(std::string thread_id) {
  std::optional<CodingThreadView> to_persist;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (std::ranges::find(impl_->state.coding_threads, thread_id, &CodingThreadView::id) ==
        impl_->state.coding_threads.end()) {
      lock.cancel();
      return;
    }
    bridge_detail::cow_update(impl_->state.coding_threads,
                              [this, &thread_id, ts, &to_persist](std::vector<CodingThreadView>& threads) {
                                const auto it = std::ranges::find(threads, thread_id, &CodingThreadView::id);
                                if (it == threads.end()) {
                                  return;
                                }
                                it->status = CodingThreadStatus::settled;
                                it->updated_at_ms = ts;
                                it->time_ago = "just now";
                                for (auto& step : it->trace_steps) {
                                  if (step.status != RunStepStatus::done && step.status != RunStepStatus::failed) {
                                    step.status = RunStepStatus::done;
                                  }
                                }
                                if (impl_->can_persist_locked()) {
                                  to_persist = *it;
                                }
                              });
  }
  if (to_persist.has_value()) {
    impl_->persist_coding_thread_async(std::move(*to_persist), ts);
  }
}

void AgentBridge::reopen_coding_thread(std::string thread_id) {
  std::optional<CodingThreadView> to_persist;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (std::ranges::find(impl_->state.coding_threads, thread_id, &CodingThreadView::id) ==
        impl_->state.coding_threads.end()) {
      lock.cancel();
      return;
    }
    bridge_detail::cow_update(impl_->state.coding_threads,
                              [this, &thread_id, ts, &to_persist](std::vector<CodingThreadView>& threads) {
                                const auto it = std::ranges::find(threads, thread_id, &CodingThreadView::id);
                                if (it == threads.end()) {
                                  return;
                                }
                                it->status = CodingThreadStatus::waiting_on_you;
                                it->updated_at_ms = ts;
                                it->time_ago = "just now";
                                if (impl_->can_persist_locked()) {
                                  to_persist = *it;
                                }
                              });
  }
  if (to_persist.has_value()) {
    impl_->persist_coding_thread_async(std::move(*to_persist), ts);
  }
}

bool AgentBridge::run_coding_thread(std::string thread_id) {
  if (thread_id.empty() || !impl_->started.load(std::memory_order_acquire) ||
      impl_->stopping.load(std::memory_order_acquire)) {
    return false;
  }
  std::optional<CodingThreadView> to_persist;
  std::optional<Impl::PreparedTurn> prepared;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (!impl_->started.load(std::memory_order_acquire) || impl_->stopping.load(std::memory_order_acquire) ||
        impl_->state.busy) {
      lock.cancel();
      return false;
    }
    if (std::ranges::find(impl_->state.coding_threads, thread_id, &CodingThreadView::id) ==
        impl_->state.coding_threads.end()) {
      lock.cancel();
      return false;
    }

    std::string prompt;
    bridge_detail::cow_update(impl_->state.coding_threads,
                              [this, &thread_id, ts, &prompt, &to_persist](std::vector<CodingThreadView>& threads) {
                                const auto it = std::ranges::find(threads, thread_id, &CodingThreadView::id);
                                if (it == threads.end()) {
                                  return;
                                }
                                it->status = CodingThreadStatus::running;
                                it->updated_at_ms = ts;
                                it->time_ago = "running";
                                it->trace_steps.clear();
                                it->trace_steps.push_back(ParallelRunStep{
                                    .label = std::format("Starting thread: {}", it->title),
                                    .status = RunStepStatus::running,
                                    .icon = RunStepIcon::sliders,
                                    .start_offset_sec = 0.0F,
                                    .done_offset_sec = 0.0F,
                                });
                                impl_->state.lead_companion = it->assignee;
                                const bool conv_exists =
                                    !it->conversation_id.empty() &&
                                    std::ranges::find(impl_->state.conversations,
                                                      it->conversation_id,
                                                      &ConversationSummary::id) != impl_->state.conversations.end();
                                if (conv_exists) {
                                  impl_->state.active_conversation_id = it->conversation_id;
                                  impl_->sync_active_conversation_views_locked(it->conversation_id);
                                } else {
                                  it->conversation_id = impl_->state.active_conversation_id;
                                }
                                prompt = it->summary.empty() || it->summary == "Queued from desktop workspace"
                                             ? std::format("Work on coding thread: {}", it->title)
                                             : std::format("Work on coding thread \"{}\": {}", it->title, it->summary);
                                if (impl_->can_persist_locked()) {
                                  to_persist = *it;
                                }
                              });

    prepared = impl_->begin_turn_locked(std::move(prompt),
                                        {},
                                        {},
                                        {},
                                        std::move(thread_id),
                                        true,
                                        impl_->state.active_conversation_id);
  }
  if (to_persist.has_value()) {
    impl_->persist_coding_thread_async(std::move(*to_persist), ts);
  }
  impl_->dispatch_prepared_turn(*this, std::move(*prepared));
  return true;
}

std::optional<CodingThreadView> AgentBridge::delete_coding_thread(std::string thread_id) {
  if (thread_id.empty()) {
    return std::nullopt;
  }
  std::optional<CodingThreadView> deleted;
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.coding_threads, thread_id, &CodingThreadView::id);
    if (it == impl_->state.coding_threads.end()) {
      lock.cancel();
      return std::nullopt;
    }
    deleted = *it;
    bridge_detail::cow_update(impl_->state.coding_threads, [&thread_id](std::vector<CodingThreadView>& threads) {
      std::erase_if(threads, [&thread_id](const CodingThreadView& t) { return t.id == thread_id; });
    });
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->persist_delete_coding_thread_async(std::move(thread_id));
  }
  return deleted;
}

void AgentBridge::restore_coding_thread(CodingThreadView thread) {
  if (thread.id.empty() || thread.title.empty()) {
    return;
  }
  const std::int64_t ts = thread.updated_at_ms > 0 ? thread.updated_at_ms : bridge_detail::now_ms();
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    bridge_detail::cow_update(impl_->state.coding_threads, [&thread](std::vector<CodingThreadView>& threads) {
      std::erase_if(threads, [&thread](const CodingThreadView& t) { return t.id == thread.id; });
      threads.insert(threads.begin(), thread);
    });
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->persist_coding_thread_async(std::move(thread), ts);
  }
}

void AgentBridge::add_coding_thread(std::string title, CompanionId assignee, std::string summary, std::string pr_tag) {
  if (title.empty()) {
    return;
  }
  std::optional<CodingThreadView> to_persist;
  const auto ts = bridge_detail::now_ms();
  {
    Impl::StateWrite lock{*impl_};
    std::string model = impl_->state.settings.model_name;
    ReasoningEffort effort = impl_->state.settings.reasoning_effort;
    const auto agent_it = std::ranges::find(impl_->state.agents, assignee, &AgentMemberState::id);
    if (agent_it != impl_->state.agents.end()) {
      model = agent_it->assigned_model;
      effort = agent_it->reasoning_effort;
    }
    CodingThreadView created{
        .id = bridge_detail::make_id(),
        .title = std::move(title),
        .summary = summary.empty() ? "Queued from desktop workspace" : std::move(summary),
        .status = CodingThreadStatus::waiting_on_you,
        .pr_tag = std::move(pr_tag),
        .model_label = bridge_detail::format_model_effort_label(model, effort),
        .updated_at_ms = ts,
        .time_ago = "just now",
        .assignee = assignee,
        .detail_markdown = {},
        .conversation_id = impl_->state.active_conversation_id,
        .trace_steps =
            {
                ParallelRunStep{
                    .label = "Queued coding thread in desktop workspace",
                    .status = RunStepStatus::pending,
                    .icon = RunStepIcon::file,
                    .start_offset_sec = 0.0F,
                    .done_offset_sec = 0.0F,
                },
            },
        .elapsed_sec = 0.0F,
    };
    bridge_detail::cow_update(impl_->state.coding_threads, [&created](std::vector<CodingThreadView>& threads) {
      threads.insert(threads.begin(), created);
    });
    if (impl_->can_persist_locked()) {
      to_persist = std::move(created);
    }
  }
  if (to_persist.has_value()) {
    impl_->persist_coding_thread_async(std::move(*to_persist), ts);
  }
}

void AgentBridge::update_agent_config(CompanionId id,
                                      std::string model,
                                      ReasoningEffort effort,
                                      std::optional<std::string> handbook,
                                      std::optional<std::string> display_name,
                                      std::optional<MascotAppearance> appearance) {
  std::optional<AgentOverrideRecord> to_persist;
  {
    Impl::StateWrite lock{*impl_};
    const auto clean_name = [](std::string raw, std::string_view fallback) -> std::string {
      std::size_t s = 0U;
      while (s < raw.size() && (raw[s] == ' ' || raw[s] == '\t' || raw[s] == '\r' || raw[s] == '\n')) {
        ++s;
      }
      std::size_t e = raw.size();
      while (e > s && (raw[e - 1U] == ' ' || raw[e - 1U] == '\t' || raw[e - 1U] == '\r' || raw[e - 1U] == '\n')) {
        --e;
      }
      std::string out = raw.substr(s, e - s);
      if (out.empty()) {
        return std::string{fallback};
      }
      return bridge_detail::truncate_utf8(out, 48U);
    };
    const auto& prof = companion_profile(id);
    bridge_detail::cow_update(
        impl_->state.agents,
        [this, id, &model, effort, &handbook, &display_name, &appearance, &clean_name, &prof, &to_persist](
            std::vector<AgentMemberState>& agents) {
          auto it = std::ranges::find(agents, id, &AgentMemberState::id);
          if (it == agents.end()) {
            const MascotAppearance def_app =
                (id == CompanionId::oran) ? MascotAppearance::lead_default() : MascotAppearance::from_legacy(id);
            agents.push_back(AgentMemberState{
                .id = id,
                .name =
                    display_name.has_value() ? clean_name(std::move(*display_name), prof.name) : std::string{prof.name},
                .role_title = std::string{prof.role_title},
                .appearance = appearance.value_or(def_app),
                .status = AgentOnlineStatus::online,
                .assigned_model = model.empty() ? impl_->state.settings.model_name : model,
                .reasoning_effort = effort,
                .handbook_excerpt = handbook.value_or(std::string{}),
                .current_task = "Ready",
            });
            it = std::prev(agents.end());
          } else {
            if (!model.empty()) {
              it->assigned_model = std::move(model);
            }
            it->reasoning_effort = effort;
            if (handbook.has_value()) {
              it->handbook_excerpt = std::move(*handbook);
            }
            if (display_name.has_value()) {
              it->name = clean_name(std::move(*display_name), prof.name);
            }
            if (appearance.has_value()) {
              it->appearance = *appearance;
            }
          }
          if (impl_->can_persist_locked()) {
            to_persist = AgentOverrideRecord{
                .companion = it->id,
                .assigned_model = it->assigned_model,
                .reasoning_effort = it->reasoning_effort,
                .handbook_excerpt = it->handbook_excerpt,
                .display_name = it->name,
                .appearance_spec = format_appearance_spec(it->appearance),
            };
          }
        });
  }
  if (to_persist.has_value()) {
    impl_->persist_agent_override_async(std::move(*to_persist));
  }
}

void AgentBridge::set_model_and_effort(std::string model, ReasoningEffort effort) {
  Impl::StateWrite lock{*impl_};
  if (!model.empty()) {
    impl_->state.model_name = model;
    impl_->state.settings.model_name = model;
    if (!impl_->state.demo_mode) {
      impl_->route = bridge_detail::resolve_route_for_model(impl_->cfg, std::move(impl_->route), model);
      if (!impl_->route.primary.profile.empty()) {
        impl_->state.settings.provider_name = impl_->route.primary.profile;
        impl_->state.computer.active_provider = impl_->route.primary.profile;
      }
      impl_->state.settings.route_chain.clear();
      if (!impl_->route.primary.profile.empty()) {
        impl_->state.settings.route_chain.push_back(impl_->route.primary.profile);
      }
      for (const auto& fb : impl_->route.fallbacks) {
        if (!fb.profile.empty()) {
          impl_->state.settings.route_chain.push_back(fb.profile);
        }
      }
    }
  }
  impl_->state.settings.reasoning_effort = effort;
  impl_->route.primary.thinking_budget = bridge_detail::thinking_budget_for_effort(effort);
}

void AgentBridge::set_context_budget(std::uint64_t tokens) {
  const std::uint64_t clamped = std::clamp<std::uint64_t>(tokens, 16384U, 2'000'000U);
  Impl::StateWrite lock{*impl_};
  if (impl_->state.settings.context_budget == clamped) {
    lock.cancel();
    return;
  }
  impl_->state.settings.context_budget = clamped;
}

DesktopPreferences AgentBridge::load_preferences() const {
  std::string state_dir;
  bool showcase = false;
  {
    std::lock_guard lock{impl_->mu};
    state_dir = impl_->state.state_dir;
    showcase = impl_->showcase_pinned;
  }
  if (showcase || state_dir.empty()) {
    return DesktopPreferences{};
  }
  auto dir = io::PrivateDirectory::open(state_dir);
  if (!dir) {
    return DesktopPreferences{};
  }
  auto raw = dir->read("desktop-preferences.json", 65536U);
  if (!raw || !raw->has_value()) {
    return DesktopPreferences{};
  }
  return parse_preferences(**raw);
}

void AgentBridge::save_preferences(const DesktopPreferences& prefs) const {
  std::string state_dir;
  bool showcase = false;
  {
    std::lock_guard lock{impl_->mu};
    state_dir = impl_->state.state_dir;
    showcase = impl_->showcase_pinned;
  }
  if (showcase || state_dir.empty()) {
    return;
  }
  std::string payload = serialize_preferences(prefs);
  if (impl_->started.load(std::memory_order_acquire) && !impl_->stopping.load(std::memory_order_acquire) &&
      impl_->runtime != nullptr && impl_->strand.has_value()) {
    impl_->enqueue_write([state_dir = std::move(state_dir), payload = std::move(payload)]() -> async::Awaitable<void> {
      if (auto dir = io::PrivateDirectory::open(state_dir)) {
        static_cast<void>(dir->write("desktop-preferences.json", payload));
      }
      co_return;
    });
    return;
  }
  if (auto dir = io::PrivateDirectory::open(state_dir)) {
    static_cast<void>(dir->write("desktop-preferences.json", payload));
  }
}

void AgentBridge::backup_memory() {
  std::filesystem::path state_dir;
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.settings.memory_backup_in_progress) {
      lock.cancel();
      return;
    }
    state_dir = impl_->state.state_dir;
    if (state_dir.empty() || !impl_->assembly.has_value() || !impl_->started.load(std::memory_order_acquire) ||
        impl_->stopping.load(std::memory_order_acquire) || !impl_->runtime || !impl_->strand.has_value()) {
      impl_->state.settings.memory_backup_ok = false;
      impl_->state.settings.memory_backup_status = "Memory store unavailable";
      ++impl_->state.settings.memory_backup_seq;
      return;
    }
    impl_->state.settings.memory_backup_in_progress = true;
    impl_->state.settings.memory_backup_status = "Creating SQLite snapshot…";
  }

  const std::filesystem::path dest =
      state_dir / "backups" / std::format("memory-{}.db", bridge_detail::format_backup_timestamp());
  asio::co_spawn(
      *impl_->strand,
      [this, state_dir, dest]() -> async::Awaitable<void> {
        auto res = co_await impl_->assembly->backup_longterm_memory(dest);
        auto files = co_await asio::co_spawn(
            impl_->runtime->cpu_executor(),
            [state_dir]() -> async::Awaitable<std::vector<StorageFileInfo>> {
              co_return bridge_detail::collect_storage_files(state_dir);
            },
            asio::use_awaitable);
        Impl::StateWrite lock{*impl_};
        impl_->state.settings.memory_backup_in_progress = false;
        impl_->state.settings.storage_files = SharedVec<StorageFileInfo>::from(std::move(files));
        if (res) {
          impl_->state.settings.memory_backup_ok = true;
          impl_->state.settings.memory_backup_status = std::format("Saved {}", dest.filename().string());
        } else {
          impl_->state.settings.memory_backup_ok = false;
          impl_->state.settings.memory_backup_status = std::string{res.error().message()};
        }
        ++impl_->state.settings.memory_backup_seq;
      },
      asio::detached);
}

void AgentBridge::refresh_usage() {
  Impl::StateWrite lock{*impl_};
  impl_->rebuild_usage_locked(bridge_detail::now_ms());
}

}  // namespace orangutan::vkui
