#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <format>
#include <future>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace bridge_detail {

using json = nlohmann::json;

[[nodiscard]] std::int64_t now_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

[[nodiscard]] std::string make_id() {
  if (auto tid = core::generate_turn_id()) {
    return core::format_turn_id_hex(*tid);
  }
  return std::to_string(now_ms());
}

[[nodiscard]] std::tm local_tm(std::int64_t epoch_ms) noexcept {
  const auto secs = static_cast<std::time_t>(epoch_ms / 1000LL);
  std::tm out{};
  localtime_r(&secs, &out);
  return out;
}

[[nodiscard]] std::string format_clock_12h(std::int64_t epoch_ms) {
  const auto tm_val = local_tm(epoch_ms);
  const bool pm = tm_val.tm_hour >= 12;
  int h12 = tm_val.tm_hour % 12;
  if (h12 == 0) {
    h12 = 12;
  }
  return std::format("{:02d}:{:02d} {}", h12, tm_val.tm_min, pm ? "PM" : "AM");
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
      return 0U;  // indigo/blue primary builder
    case CompanionId::oran:
      return 1U;  // coral/orange lead
    case CompanionId::scout:
      return 2U;  // emerald researcher
    case CompanionId::pebble:
      return 3U;  // amber guardian
    case CompanionId::moss:
      return 4U;  // plum/rose memory curator
    case CompanionId::pip:
      return 5U;  // teal cadence/routines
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

[[nodiscard]] CompanionId companion_from_agent_key(std::string_view key, CompanionId fallback) noexcept {
  for (const auto id : kAllCompanions) {
    if (companion_profile(id).key == key) {
      return id;
    }
  }
  return fallback;
}

[[nodiscard]] std::uint32_t thinking_budget_for_effort(ReasoningEffort effort) noexcept {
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

[[nodiscard]] std::string_view effort_display_tag(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return "low";
    case ReasoningEffort::medium:
      return "medium";
    case ReasoningEffort::high:
      return "high";
    case ReasoningEffort::xhigh:
      return "xhigh";
  }
  return "high";
}

[[nodiscard]] std::string format_model_effort_label(std::string_view model, ReasoningEffort effort) {
  return std::format("{} · {}", model, effort_display_tag(effort));
}

[[nodiscard]] RoutineIconKind icon_kind_from_int(std::int64_t raw) noexcept {
  switch (raw) {
    case 0:
      return RoutineIconKind::git_branch;
    case 1:
      return RoutineIconKind::clock;
    case 2:
      return RoutineIconKind::calendar;
    case 3:
      return RoutineIconKind::sparkles;
    case 4:
      return RoutineIconKind::terminal;
    default:
      return RoutineIconKind::git_branch;
  }
}

[[nodiscard]] std::string truncate_utf8(std::string_view text, std::size_t max_bytes) {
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

[[nodiscard]] std::string summarize_target(std::string_view tool_name, std::string_view input_json) {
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

[[nodiscard]] std::string format_approval_preview(std::string_view tool_name, std::string_view input_json) {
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

[[nodiscard]] std::string extract_file_diff_excerpt(std::string_view tool_name, std::string_view input_json) {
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

[[nodiscard]] CompanionId companion_for_team_member(std::string_view member_name, CompanionId fallback) noexcept {
  if (member_name.empty()) {
    return fallback;
  }
  return avatar_for_dynamic_name(member_name);
}

[[nodiscard]] std::vector<AgentMemberState> default_agent_members(std::string_view default_model) {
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
          .total_tokens = 0,
          .total_cost_usd = 0.0,
          .enabled = true,
      },
  };
}

[[nodiscard]] ConversationSummary make_lead_conversation(std::string id,
                                                         CompanionId lead,
                                                         std::int64_t ts_ms,
                                                         bool pinned) {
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

[[nodiscard]] UsageRangeSeries
build_usage_series(UsageRange range, std::int64_t now_epoch_ms, const std::vector<UsageEventRecord>& events) {
  // Readable densities: hourly bars for 24h, quarter-day bars for 7d, daily bars for 30d.
  std::size_t slot_count = 28U;
  std::int64_t slot_ms = 6LL * kHourMs;
  if (range == UsageRange::h24) {
    slot_count = 24U;
    slot_ms = kHourMs;
  } else if (range == UsageRange::d30) {
    slot_count = 30U;
    slot_ms = 24LL * kHourMs;
  }

  const std::int64_t end_aligned = ((now_epoch_ms / slot_ms) + 1LL) * slot_ms;
  const std::int64_t start_ms = end_aligned - static_cast<std::int64_t>(slot_count) * slot_ms;

  UsageRangeSeries series;
  series.range = range;
  series.buckets.resize(slot_count);

  std::string last_date_label;
  for (std::size_t i = 0; i < slot_count; ++i) {
    const std::int64_t bucket_start = start_ms + static_cast<std::int64_t>(i) * slot_ms;
    auto& b = series.buckets[i];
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

  // Per-bucket, per-companion accumulators.
  struct Cell {
    std::uint64_t tokens{0};
    std::uint64_t hatched_tokens{0};
    double cost_usd{0.0};
    double hatched_cost_usd{0.0};
  };
  std::vector<std::array<Cell, kCompanionCount>> grid(slot_count);

  for (const auto& ev : events) {
    if (ev.timestamp_ms < start_ms || ev.timestamp_ms >= end_aligned) {
      continue;
    }
    const auto slot = static_cast<std::size_t>((ev.timestamp_ms - start_ms) / slot_ms);
    if (slot >= slot_count) {
      continue;
    }
    auto& cell = grid[slot][companion_index(ev.companion)];
    cell.tokens += ev.tokens;
    cell.hatched_tokens += ev.hatched_tokens;
    cell.cost_usd += ev.cost_usd;
    cell.hatched_cost_usd += ev.hatched_cost_usd;
  }

  std::array<std::uint64_t, kCompanionCount> agent_total_tokens{};
  std::array<std::uint64_t, kCompanionCount> agent_hatched_tokens{};
  std::array<double, kCompanionCount> agent_total_cost{};

  for (std::size_t i = 0; i < slot_count; ++i) {
    auto& bucket = series.buckets[i];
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

  series.agents.reserve(kCompanionCount);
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
    for (std::size_t i = 0; i < slot_count; ++i) {
      const auto& cell = grid[i][cidx];
      const std::uint64_t slot_tokens = cell.tokens + cell.hatched_tokens;
      const double slot_cost = cell.cost_usd + cell.hatched_cost_usd;
      row.sparkline.push_back(static_cast<float>(static_cast<double>(slot_tokens) / token_scale));
      row.cost_sparkline.push_back(static_cast<float>(slot_cost / cost_scale));
      row.raw_bucket_tokens.push_back(slot_tokens);
    }
    series.agents.push_back(std::move(row));
  }

  std::ranges::sort(series.agents, [](const AgentUsageSummary& a, const AgentUsageSummary& b) {
    if (a.total_tokens != b.total_tokens) {
      return a.total_tokens > b.total_tokens;
    }
    return static_cast<std::uint8_t>(a.companion_id) < static_cast<std::uint8_t>(b.companion_id);
  });

  return series;
}

[[nodiscard]] TokenUsageSnapshot build_usage_snapshot(std::int64_t now_epoch_ms,
                                                      const std::vector<UsageEventRecord>& events) {
  return TokenUsageSnapshot{
      .range_24h = build_usage_series(UsageRange::h24, now_epoch_ms, events),
      .range_7d = build_usage_series(UsageRange::d7, now_epoch_ms, events),
      .range_30d = build_usage_series(UsageRange::d30, now_epoch_ms, events),
      .last_refreshed_label = format_clock_12h(now_epoch_ms),
  };
}

/// Deterministic realistic multi-agent workload trace for showcase analytics (30 days of bursts).

[[nodiscard]] std::string format_backup_timestamp() {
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

[[nodiscard]] provider::Route
resolve_route_for_model(const config::Config& cfg, provider::Route base, std::string_view model) {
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
    std::erase_if(base.fallbacks, [&](const provider::ModelTarget& fb) { return fb.profile == matched->name; });
    if (!previous_primary.profile.empty() && previous_primary.profile != matched->name &&
        !std::ranges::any_of(base.fallbacks,
                             [&](const provider::ModelTarget& fb) { return fb.profile == previous_primary.profile; })) {
      base.fallbacks.insert(base.fallbacks.begin(), previous_primary);
    }
  } else {
    base.primary.model = std::string{model};
  }
  return base;
}

}  // namespace bridge_detail

using namespace bridge_detail;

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

  const auto scanned_files = scan_workspace_entries(workspace_abs);
  const auto start_ts = now_ms();

  {
    Impl::StateWrite lock{*impl_};
    const auto first_id = make_id();
    impl_->state.demo_mode = opts.demo_mode;
    impl_->state.model_name = impl_->route.primary.model;
    impl_->state.workspace_path = workspace_abs.string();
    impl_->state.state_dir = state_dir.string();
    impl_->state.active_conversation_id = first_id;
    impl_->state.conversations = {
        make_lead_conversation(first_id, CompanionId::oran, start_ts, false),
    };
    impl_->conv_messages[first_id] = {};
    impl_->state.agents = default_agent_members(opts.demo_mode ? std::string_view{} : impl_->route.primary.model);
    impl_->state.workspace_files = scanned_files;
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
        .storage_files = collect_storage_files(state_dir),
    };
    populate_config_settings(impl_->cfg, impl_->route, impl_->state.settings);
    impl_->rebuild_usage_locked(start_ts);
  }

  if (auto r = impl_->runtime->start(); !r) {
    error_out = std::string{r.error().message()};
    return false;
  }
  impl_->started = true;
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

  // Restore persisted conversations before start() returns: an asynchronous restore would race early user actions
  // (new chat, first send) and replace their in-memory state with an older on-disk view.
  asio::co_spawn(*impl_->strand, impl_->load_persisted_state(), asio::use_future).get();

  {
    std::string init_conv_id;
    std::string init_sid;
    CompanionId init_lead = CompanionId::oran;
    {
      std::lock_guard lock{impl_->mu};
      init_conv_id = impl_->state.active_conversation_id;
      init_lead = impl_->state.lead_companion;
      for (const auto& c : impl_->state.conversations) {
        if (c.id == init_conv_id) {
          init_sid = c.session_id;
          break;
        }
      }
    }
    if (!init_conv_id.empty() && !init_sid.empty()) {
      impl_->refresh_session_context_async(std::move(init_conv_id), std::move(init_sid), init_lead);
    }
  }

  asio::co_spawn(
      *impl_->strand,
      [this, poll_cancel = impl_->reminder_poll_cancel]() -> async::Awaitable<void> {
        co_await impl_->refresh_memory_and_reminders();
        asio::co_spawn(*impl_->strand, impl_->run_reminder_poller(poll_cancel), asio::detached);
      },
      asio::detached);

  return true;
}

void AgentBridge::stop() {
  if (!impl_->started) {
    return;
  }
  std::shared_ptr<asio::cancellation_signal> poll_cancel;
  {
    std::lock_guard lock{impl_->mu};
    impl_->wake = nullptr;
    poll_cancel = std::move(impl_->reminder_poll_cancel);
  }
  if (poll_cancel && impl_->strand.has_value()) {
    asio::post(*impl_->strand, [poll_cancel]() { poll_cancel->emit(asio::cancellation_type::terminal); });
  }
  stop_active_turn();
  if (impl_->background_tasks && impl_->strand.has_value()) {
    static_cast<void>(asio::co_spawn(*impl_->strand, impl_->background_tasks->shutdown(), asio::use_future).get());
  }
  if (impl_->strand.has_value()) {
    static_cast<void>(asio::co_spawn(
                          *impl_->strand,
                          [this]() -> async::Awaitable<void> {
                            if (impl_->stream_flush_timer.has_value()) {
                              impl_->stream_flush_timer->cancel();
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
  impl_->started = false;
}

std::shared_ptr<const AgentSnapshot> AgentBridge::snapshot() const {
  std::lock_guard lock{impl_->mu};
  const std::uint64_t rev = impl_->revision.load(std::memory_order_acquire);
  if (impl_->published && impl_->published_revision == rev) {
    return impl_->published;
  }
  impl_->published = std::make_shared<AgentSnapshot>(impl_->state);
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
  impl_->state.permission_policy = policy;
  impl_->state.settings.permission_policy = std::move(policy);
}

std::string AgentBridge::new_conversation() {
  std::optional<ConversationSummary> to_persist;
  std::string created_id;
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    // Reuse the active conversation if it is already an empty untitled chat not running an active turn.
    if (!impl_->state.active_conversation_id.empty() &&
        impl_->state.active_conversation_id != impl_->active_turn_conv_id) {
      const auto active_it = std::ranges::find(impl_->state.conversations,
                                               impl_->state.active_conversation_id,
                                               &ConversationSummary::id);
      if (active_it != impl_->state.conversations.end() &&
          (active_it->title == "New conversation" || active_it->title == "新的协作对话") &&
          impl_->conv_messages[active_it->id].empty()) {
        return active_it->id;
      }
    }
    const auto id = make_id();
    const auto lead = impl_->state.lead_companion;
    ConversationSummary conv = make_lead_conversation(id, lead, ts, false);
    auto insert_it = std::ranges::find_if(impl_->state.conversations, [](const ConversationSummary& c) {
      return !(c.kind == ConversationKind::pinned && c.pinned);
    });
    impl_->state.conversations.insert(insert_it, conv);
    impl_->state.active_conversation_id = id;
    impl_->conv_messages[id] = {};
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
    impl_->state.active_conversation_id = id;
    for (auto& c : impl_->state.conversations) {
      if (c.id == id) {
        if (c.unread_count > 0U) {
          c.unread_count = 0U;
          if (impl_->can_persist_locked()) {
            cleared_unread_conv = c;
            cleared_ts = c.updated_at_ms > 0 ? c.updated_at_ms : now_ms();
          }
        }
        session_id_hex = c.session_id;
        if (c.avatar_companion.has_value()) {
          impl_->state.lead_companion = *c.avatar_companion;
        }
        break;
      }
    }
    lead = impl_->state.lead_companion;
    impl_->sync_active_conversation_views_locked(id);
    impl_->rebuild_recent_team_members_locked();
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
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    for (auto& c : impl_->state.conversations) {
      if (c.id == id) {
        c.title = std::move(title);
        if (impl_->can_persist_locked()) {
          to_persist = c;
        }
        break;
      }
    }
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
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    for (auto& c : impl_->state.conversations) {
      if (c.id == id) {
        c.pinned = !c.pinned;
        if (impl_->can_persist_locked()) {
          to_persist = c;
        }
        break;
      }
    }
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
  std::optional<std::string> clear_msgs_id;
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.busy && id == impl_->active_turn_conv_id) {
      return std::nullopt;
    }
    const auto it = std::ranges::find(impl_->state.conversations, id, &ConversationSummary::id);
    if (it == impl_->state.conversations.end()) {
      return std::nullopt;
    }
    deleted = DeletedConversation{
        .summary = *it,
        .messages = impl_->conv_messages.contains(id) ? impl_->conv_messages[id] : std::vector<ChatMessage>{},
    };
    impl_->state.conversations.erase(it);
    impl_->conv_messages.erase(id);
    impl_->conv_session_context.erase(id);
    impl_->conv_recalled_notes.erase(id);
    impl_->conv_touched_files.erase(id);
    impl_->conv_team_runs.erase(id);
    if (impl_->can_persist_locked()) {
      delete_id = id;
    }
    if (impl_->state.conversations.empty()) {
      const auto fresh_id = make_id();
      ConversationSummary fresh = make_lead_conversation(fresh_id, CompanionId::oran, ts, false);
      impl_->state.conversations.push_back(fresh);
      impl_->conv_messages[fresh_id] = {};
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
  if (clear_msgs_id.has_value()) {
    impl_->persist_messages_async(std::move(*clear_msgs_id), {});
  }
  return deleted;
}

void AgentBridge::restore_conversation(ConversationSummary summary, std::vector<ChatMessage> messages) {
  if (summary.id.empty()) {
    return;
  }
  const std::int64_t ts = summary.updated_at_ms > 0 ? summary.updated_at_ms : now_ms();
  const std::string cid = summary.id;
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    std::erase_if(impl_->state.conversations, [&](const ConversationSummary& c) { return c.id == cid; });
    auto insert_it = summary.pinned
                         ? impl_->state.conversations.begin()
                         : std::ranges::find_if(impl_->state.conversations,
                                                [](const ConversationSummary& c) { return !c.pinned; });
    impl_->state.conversations.insert(insert_it, summary);
    impl_->conv_messages[cid] = messages;
    for (const auto& m : std::views::reverse(messages)) {
      if (m.kind == ChatItemKind::parallel_run && m.parallel_run.has_value()) {
        impl_->conv_team_runs[cid] = *m.parallel_run;
        break;
      }
    }
    impl_->state.active_conversation_id = cid;
    impl_->sync_active_conversation_views_locked(cid);
    impl_->rebuild_recent_team_members_locked();
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->persist_conversation_async(std::move(summary), ts);
    impl_->persist_messages_async(cid, std::move(messages));
  }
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
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    const auto id = make_id();
    const auto lead = members.front();
    const auto subtitle = members.size() == 1U ? std::string{companion_profile(lead).name}
                                               : std::format("{} members", members.size());
    ConversationSummary ch{
        .id = id,
        .session_id = id,
        .title = title,
        .kind = ConversationKind::channel,
        .subtitle = subtitle,
        .avatar_companion = lead,
        .preview_text = "Topic created",
        .updated_at_ms = ts,
        .time_label = format_clock_12h(ts),
        .unread_count = 0U,
        .members = std::move(members),
        .pinned = false,
    };
    impl_->state.conversations.push_back(ch);
    impl_->conv_messages[id] = {};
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
      it->unread_count = 0U;
      selected_id = it->id;
      selected_sid = it->session_id;
      impl_->state.active_conversation_id = it->id;
      impl_->sync_active_conversation_views_locked(it->id);
    } else if (!impl_->state.conversations.empty()) {
      const auto active_it = std::ranges::find(impl_->state.conversations,
                                               impl_->state.active_conversation_id,
                                               &ConversationSummary::id);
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
    for (auto& c : impl_->state.conversations) {
      if (c.id == id) {
        if (c.unread_count > 0U) {
          c.unread_count = 0U;
          if (impl_->can_persist_locked()) {
            to_persist = c;
            ts = c.updated_at_ms > 0 ? c.updated_at_ms : now_ms();
          }
        }
        break;
      }
    }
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

bool AgentBridge::launch_turn(std::string text,
                              std::string quoted_sender,
                              std::string quoted_text,
                              std::vector<std::string> attached_files,
                              std::string linked_thread_id,
                              bool append_user_message,
                              std::string target_conversation_id) {
  auto& impl = *impl_;
  using namespace bridge_detail;
  if (text.empty() || !impl.started) {
    return false;
  }

  // Deduplicate and cap workspace attachments cleanly at the boundary.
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

  // Build prompt payload sent to AgentSession while keeping the displayed user message concise.
  std::string prompt_payload;
  if (!quoted_text.empty()) {
    prompt_payload.append(std::format("> Replying to {}: {}\n\n",
                                      quoted_sender.empty() ? std::string_view{"previous message"}
                                                            : std::string_view{quoted_sender},
                                      truncate_utf8(quoted_text, 400U)));
  }
  for (const auto& rel_path : clean_attachments) {
    const std::string content = read_workspace_file(rel_path);
    if (!content.empty()) {
      prompt_payload.append(std::format("<attached_file path=\"{}\">\n{}\n</attached_file>\n\n",
                                        rel_path,
                                        truncate_utf8(content, 6144U)));
    }
  }
  prompt_payload.append(text);

  std::string conv_id;
  std::string conv_session_id;
  bool is_dm_conv = false;
  const std::string assistant_msg_id = make_id();
  CompanionId lead = CompanionId::oran;
  const auto turn_start_ms = now_ms();
  const auto ts_label = format_clock_12h(turn_start_ms);
  auto cancel = std::make_shared<asio::cancellation_signal>();

  std::optional<ConversationSummary> conv_to_persist;
  std::optional<std::vector<ChatMessage>> msgs_to_replace;
  std::vector<IndexedChatMessage> msgs_to_upsert;
  std::size_t turn_start_assistant_seq = 0U;

  {
    AgentBridge::Impl::StateWrite lock{impl};
    if (impl.state.busy) {
      return false;
    }
    impl.state.busy = true;
    impl.state.active_mood = CompanionMood::thinking;
    impl.state.waiting_agent_banner.clear();
    lead = impl.state.lead_companion;
    conv_id = target_conversation_id.empty() ? impl.state.active_conversation_id : std::move(target_conversation_id);
    impl.state.active_turn_conversation_id = conv_id;
    impl.active_turn_conv_id = conv_id;
    impl.active_turn_msg_id = assistant_msg_id;
    impl.active_turn_thread_id = linked_thread_id;
    impl.active_turn_lead = lead;
    impl.active_turn_start_ms = turn_start_ms;
    impl.active_cancel = cancel;
    impl.inflight_tools.clear();
    impl.pending_stream_conv_id = conv_id;
    impl.pending_stream_msg_id = assistant_msg_id;
    impl.pending_stream_text.clear();
    impl.stream_has_published = false;

    for (auto& c : impl.state.conversations) {
      if (c.id == conv_id) {
        if (c.session_id.empty() || !core::parse_turn_id_hex(c.session_id)) {
          c.session_id = core::parse_turn_id_hex(c.id) ? c.id : make_id();
        }
        conv_session_id = c.session_id;
        is_dm_conv = (c.kind == ConversationKind::employee_dm);
        if (c.title == "New conversation" || c.title == "和 Oran 聊聊" || c.title == "新的协作对话") {
          c.title = truncate_utf8(text, 36U);
        }
        c.preview_text = std::format("You: {}", truncate_utf8(text, 48U));
        c.updated_at_ms = turn_start_ms;
        c.time_label = ts_label;
        if (impl.can_persist_locked()) {
          conv_to_persist = c;
        }
        break;
      }
    }
    if (conv_session_id.empty()) {
      conv_session_id = core::parse_turn_id_hex(conv_id) ? conv_id : make_id();
    }
    impl.active_turn_session_id = conv_session_id;

    auto& list = impl.conv_messages[conv_id];
    const std::size_t user_seq = list.size();
    if (append_user_message) {
      const bool need_date_header = list.empty();
      list.push_back(ChatMessage{
          .id = make_id(),
          .is_user = true,
          .speaker = lead,
          .text = text,
          .streaming = false,
          .kind = ChatItemKind::message,
          .created_at_ms = turn_start_ms,
          .timestamp_label = ts_label,
          .date_group = need_date_header ? "Today" : std::string{},
          .quoted_sender = std::move(quoted_sender),
          .quoted_text = std::move(quoted_text),
          .attachments = std::move(clean_attachments),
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
        .ctx_limit_tokens = impl.state.settings.context_budget,
    });
    if (impl.state.active_conversation_id == conv_id) {
      impl.state.messages = list;
    }
    for (auto& a : impl.state.agents) {
      if (a.id == lead) {
        a.status = AgentOnlineStatus::working;
        a.current_task = truncate_utf8(text, 56U);
      }
    }
    impl.state.status_line = std::format("{} is working…", companion_profile(lead).name);
    if (impl.can_persist_locked()) {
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
  }

  if (conv_to_persist.has_value()) {
    impl.persist_conversation_async(std::move(*conv_to_persist), turn_start_ms);
  }
  if (msgs_to_replace.has_value()) {
    impl.persist_messages_async(conv_id, std::move(*msgs_to_replace));
  } else if (!msgs_to_upsert.empty()) {
    impl.persist_messages_upsert_async(conv_id, std::move(msgs_to_upsert));
  }

  asio::co_spawn(
      *impl.strand,
      [this,
       &impl,
       conv_id,
       conv_session_id,
       is_dm_conv,
       assistant_msg_id,
       turn_start_assistant_seq,
       linked_thread_id = std::move(linked_thread_id),
       text = std::move(text),
       prompt_payload = std::move(prompt_payload),
       lead,
       turn_start_ms,
       cancel]() -> async::Awaitable<void> {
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

        UiSink sink{};
        sink.self = &impl;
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
          std::lock_guard lock{impl.mu};
          policy = impl.state.permission_policy;
          ctx_budget = impl.state.settings.context_budget;
          effort = impl.state.settings.reasoning_effort;
          active_route = impl.route;
          const auto& prof = companion_profile(lead);
          agent_overlay = std::format("You are {}, {}.", prof.name, prof.role_title);
          for (const auto& a : impl.state.agents) {
            if (a.id == lead) {
              if (!a.handbook_excerpt.empty()) {
                agent_overlay.append("\nWorking guidelines: ");
                agent_overlay.append(a.handbook_excerpt);
              }
              if (is_dm_conv || !linked_thread_id.empty()) {
                effort = a.reasoning_effort;
                if (!impl.state.demo_mode && !a.assigned_model.empty()) {
                  active_route = resolve_route_for_model(impl.cfg, std::move(active_route), a.assigned_model);
                }
              }
              break;
            }
          }
          agent_overlay.append("\n\n");
          agent_overlay.append(kDesktopIntelligentUiGuidance);
        }
        active_route.primary.thinking_budget = thinking_budget_for_effort(effort);

        agent::ContextOptions ctx_opts{};
        ctx_opts.max_tokens = static_cast<std::size_t>(std::clamp<std::uint64_t>(ctx_budget, 16384U, 2'000'000U));

        auto session = bootstrap::AgentSession::create(bootstrap::AgentSessionOptions{
            .executor = *impl.strand,
            .blocking_executor = impl.runtime->cpu_executor(),
            .assembly = &*impl.assembly,
            .config = &impl.cfg,
            .provider = impl.provider_ptr,
            .route = active_route,
            .mode = policy == "allow" ? permission::Mode::permissive
                                      : (policy == "deny" ? permission::Mode::sandboxed : permission::Mode::default_),
            .scope_key = std::string{kPersonalScopeKey},
            .agent_key = std::string{companion_profile(lead).key},
            .identity = "owner",
            .origin = "desktop-vk",
            .per_agent_overlay = std::move(agent_overlay),
            .thinking_budget = thinking_budget_for_effort(effort),
            .context = ctx_opts,
            .stream = true,
            .session_id = sid,
            .event_sink = &sink,
            .background_tasks = impl.background_tasks.get(),
        });

        std::string final_text;
        bool ok = false;
        bool cancelled = false;
        if (!session) {
          final_text = std::format("Could not create session: {}", session.error().message());
        } else {
          auto res = co_await asio::co_spawn(*impl.strand,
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

        const auto end_ms = now_ms();
        const auto elapsed_ms = static_cast<std::uint32_t>(std::max<std::int64_t>(1, end_ms - turn_start_ms));

        std::optional<ConversationSummary> final_conv;
        std::optional<std::vector<ChatMessage>> final_replace_msgs;
        std::vector<IndexedChatMessage> final_upserts;
        std::optional<CodingThreadView> finished_thread;
        std::optional<AgentBridge::Impl::QueuedTurn> next_queued;

        {
          AgentBridge::Impl::StateWrite lock{impl};
          auto& msgs = impl.conv_messages[conv_id];
          std::string response_preview;
          std::string full_reply_text;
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
              m.timestamp_label = format_clock_12h(end_ms);
              if (m.latency_ms == 0U) {
                m.latency_ms = elapsed_ms;
              }
              full_reply_text = m.text;
              response_preview = truncate_utf8(m.text, 54U);
              break;
            }
          }

          const bool finished_in_background = (impl.state.active_conversation_id != conv_id);
          for (auto& c : impl.state.conversations) {
            if (c.id == conv_id) {
              c.preview_text = std::format("{}: {}", companion_profile(lead).name, response_preview);
              c.updated_at_ms = end_ms;
              c.time_label = format_clock_12h(end_ms);
              if (finished_in_background) {
                ++c.unread_count;
              }
              if (impl.can_persist_locked()) {
                final_conv = c;
              }
              break;
            }
          }

          if (!linked_thread_id.empty()) {
            const float total_sec = std::max(0.1F, static_cast<float>(elapsed_ms) / 1000.0F);
            for (auto& th : impl.state.coding_threads) {
              if (th.id == linked_thread_id) {
                th.status = ok ? CodingThreadStatus::settled : CodingThreadStatus::waiting_on_you;
                th.summary = response_preview.empty() ? "Completed in workspace" : response_preview;
                th.detail_markdown = full_reply_text;
                th.updated_at_ms = end_ms;
                th.time_ago = "just now";
                th.elapsed_sec = total_sec;
                for (auto& st : th.trace_steps) {
                  if (st.status == RunStepStatus::running || st.status == RunStepStatus::pending) {
                    st.status = ok ? RunStepStatus::done : RunStepStatus::failed;
                    st.done_offset_sec = total_sec;
                  }
                }
                if (impl.can_persist_locked()) {
                  finished_thread = th;
                }
                break;
              }
            }
          }

          if (impl.state.active_conversation_id == conv_id) {
            impl.state.messages = msgs;
          }
          if (impl.can_persist_locked()) {
            if (turn_start_assistant_seq < msgs.size()) {
              final_upserts.reserve(msgs.size() - turn_start_assistant_seq);
              for (std::size_t seq = turn_start_assistant_seq; seq < msgs.size(); ++seq) {
                final_upserts.push_back(IndexedChatMessage{.seq = seq, .message = msgs[seq]});
              }
            } else {
              final_replace_msgs = msgs;
            }
          }
          for (auto& a : impl.state.agents) {
            if (a.id == lead) {
              a.status = AgentOnlineStatus::online;
              a.current_task = ok ? "Completed turn" : "Turn paused";
            }
          }
          impl.state.busy = false;
          impl.state.active_turn_conversation_id.clear();
          impl.state.active_mood = ok ? CompanionMood::celebrating : CompanionMood::idle;
          impl.state.status_line = ok ? "Completed turn" : "Paused";
          ++impl.state.attention_seq;
          impl.active_cancel.reset();
          impl.active_turn_conv_id.clear();
          impl.active_turn_session_id.clear();
          impl.active_turn_msg_id.clear();
          impl.active_turn_thread_id.clear();
          impl.inflight_tools.clear();
          impl.pending_stream_conv_id.clear();
          impl.pending_stream_msg_id.clear();
          impl.stream_has_published = false;

          if (!cancelled && !impl.queued_turns.empty()) {
            next_queued = std::move(impl.queued_turns.front());
            impl.queued_turns.pop_front();
            impl.sync_queued_prompts_locked();
          }
        }

        impl.sync_team_board_on_strand(conv_id, conv_session_id, lead);
        impl.refresh_session_context_async(conv_id, conv_session_id, lead);

        if (final_conv.has_value()) {
          impl.persist_conversation_async(std::move(*final_conv), end_ms);
        }
        if (!final_upserts.empty()) {
          impl.persist_messages_upsert_async(conv_id, std::move(final_upserts));
        } else if (final_replace_msgs.has_value()) {
          impl.persist_messages_async(conv_id, std::move(*final_replace_msgs));
        }
        if (finished_thread.has_value()) {
          impl.persist_coding_thread_async(std::move(*finished_thread), end_ms);
        }
        co_await impl.refresh_memory_and_reminders();

        if (next_queued.has_value() && impl.started) {
          static_cast<void>(launch_turn(std::move(next_queued->text),
                                        std::move(next_queued->quoted_sender),
                                        std::move(next_queued->quoted_text),
                                        std::move(next_queued->attached_files),
                                        {},
                                        true,
                                        std::move(next_queued->conv_id)));
        }
      },
      asio::detached);
  return true;
}

bool AgentBridge::send_message_with_context(std::string text,
                                            std::string quoted_sender,
                                            std::string quoted_text,
                                            std::vector<std::string> attached_files) {
  if (text.empty() || !impl_->started) {
    return false;
  }
  {
    Impl::StateWrite lock{*impl_};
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
  }
  return launch_turn(std::move(text),
                     std::move(quoted_sender),
                     std::move(quoted_text),
                     std::move(attached_files),
                     {},
                     true);
}

void AgentBridge::cancel_queued_prompt(std::size_t index) {
  Impl::StateWrite lock{*impl_};
  if (index < impl_->queued_turns.size()) {
    impl_->queued_turns.erase(impl_->queued_turns.begin() + static_cast<std::ptrdiff_t>(index));
    impl_->sync_queued_prompts_locked();
  }
}

void AgentBridge::clear_queued_prompts() {
  Impl::StateWrite lock{*impl_};
  impl_->queued_turns.clear();
  impl_->sync_queued_prompts_locked();
}

bool AgentBridge::regenerate_last_response() {
  if (!impl_->started) {
    return false;
  }
  std::string text;
  std::string quoted_sender;
  std::string quoted_text;
  std::vector<std::string> attachments;
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.busy) {
      return false;
    }
    const std::string conv_id = impl_->state.active_conversation_id;
    auto& list = impl_->conv_messages[conv_id];
    std::size_t last_user_idx = list.size();
    for (std::size_t i = list.size(); i-- > 0U;) {
      if (list[i].is_user && list[i].kind == ChatItemKind::message) {
        last_user_idx = i;
        break;
      }
    }
    if (last_user_idx >= list.size() || list[last_user_idx].text.empty()) {
      return false;
    }
    text = list[last_user_idx].text;
    quoted_sender = list[last_user_idx].quoted_sender;
    quoted_text = list[last_user_idx].quoted_text;
    attachments = list[last_user_idx].attachments;
    list.resize(last_user_idx + 1U);
    impl_->state.messages = list;
  }
  return launch_turn(std::move(text),
                     std::move(quoted_sender),
                     std::move(quoted_text),
                     std::move(attachments),
                     {},
                     false);
}

void AgentBridge::toggle_reaction(std::string msg_id, std::string reaction_key) {
  if (msg_id.empty() || reaction_key.empty()) {
    return;
  }
  auto apply_toggle = [&](ChatMessage& m) {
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
    for (auto& [cid, list] : impl_->conv_messages) {
      for (std::size_t seq = 0U; seq < list.size(); ++seq) {
        if (list[seq].id == msg_id) {
          apply_toggle(list[seq]);
          if (cid == impl_->state.active_conversation_id) {
            impl_->state.messages = list;
          }
          if (impl_->can_persist_locked()) {
            to_persist = ReactionUpsert{.conv_id = cid, .seq = seq, .message = list[seq]};
          }
          break;
        }
      }
      if (to_persist.has_value()) {
        break;
      }
    }
  }
  if (to_persist.has_value()) {
    impl_->persist_message_upsert_async(std::move(to_persist->conv_id),
                                        to_persist->seq,
                                        std::move(to_persist->message));
  }
}

void AgentBridge::stop_active_turn() {
  if (!impl_->started) {
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this]() -> async::Awaitable<void> {
        std::shared_ptr<asio::cancellation_signal> cancel;
        std::vector<std::shared_ptr<asio::steady_timer>> timers;
        {
          Impl::StateWrite lock{*impl_};
          cancel = impl_->active_cancel;
          impl_->queued_turns.clear();
          impl_->sync_queued_prompts_locked();
          for (auto& [_, g] : impl_->approval_gates) {
            g.decision = false;
            if (g.timer) {
              timers.push_back(g.timer);
            }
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
                            [&](const PendingApprovalView& p) { return p.id == approval_id; }) ||
        (impl_->state.pending_approval.has_value() && impl_->state.pending_approval->id == approval_id);
    const bool updated_parallel = impl_->resolve_parallel_runs_locked(approval_id, approve);
    if (impl_->showcase_pinned && (matches_pending || updated_parallel)) {
      std::erase_if(impl_->state.pending_approvals, [&](const PendingApprovalView& p) { return p.id == approval_id; });
      if (!impl_->state.pending_approvals.empty()) {
        impl_->state.pending_approval = impl_->state.pending_approvals.front();
      } else {
        impl_->state.pending_approval.reset();
        impl_->state.waiting_agent_banner.clear();
      }
      for (auto& tl : impl_->state.computer.recent_tools) {
        if (tl.id == "tl-2") {
          tl.status = approve ? "done" : "denied";
          tl.output_excerpt = approve ? "Written RELEASE_CHECKLIST.md" : "Write denied by user";
          tl.duration_ms = approve ? 42U : 0U;
        }
      }
      impl_->state.active_mood = approve ? CompanionMood::celebrating : CompanionMood::idle;
      impl_->state.status_line = approve ? "Approved RELEASE_CHECKLIST.md write" : "Declined write action";
      return;
    }
  }
  if (!impl_->started) {
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this, approval_id = std::move(approval_id), approve]() -> async::Awaitable<void> {
        std::shared_ptr<asio::steady_timer> timer;
        {
          Impl::StateWrite lock{*impl_};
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
    Impl::StateWrite lock{*impl_};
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
  if (!impl_->started || title.empty() || body.empty()) {
    return;
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      impl_->state.notes.insert(impl_->state.notes.begin(),
                                MemoryNoteView{.id = make_id(), .scope = scope, .title = title, .body = body});
      return;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this, title = std::move(title), body = std::move(body), scope = std::move(scope)]() -> async::Awaitable<void> {
        if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
          const auto now = core::time::now_utc();
          const std::string sk = scope == "shared" ? std::string{kSharedScopeKey} : std::string{kPersonalScopeKey};
          memory::longterm::Record rec{
              .key = memory::longterm::RecordKey{.id = make_id(), .scope_key = sk},
              .kind = scope == "shared" ? memory::longterm::RecordKind::project : memory::longterm::RecordKind::user,
              .title = title,
              .body = body,
              .created_at = now,
              .updated_at = now,
              .last_read_at = now,
              .importance = 0.7,
              .tags = {},
              .linked_record_ids = {},
              .shadow = false,
          };
          if (auto res = co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                 backend->upsert(std::move(rec)),
                                                 asio::use_awaitable);
              !res) {
            impl_->report_storage_error("save note", res.error());
          }
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

void AgentBridge::update_memory_note(std::string id,
                                     std::string title,
                                     std::string body,
                                     std::string scope,
                                     std::string old_scope) {
  if (!impl_->started || id.empty() || title.empty() || body.empty()) {
    return;
  }
  if (old_scope.empty()) {
    old_scope = scope;
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      for (auto& n : impl_->state.notes) {
        if (n.id == id) {
          n.title = title;
          n.body = body;
          n.scope = scope;
          return;
        }
      }
      return;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this,
       id = std::move(id),
       title = std::move(title),
       body = std::move(body),
       scope = std::move(scope),
       old_scope = std::move(old_scope)]() -> async::Awaitable<void> {
        if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
          const auto now = core::time::now_utc();
          const std::string new_sk = scope == "shared" ? std::string{kSharedScopeKey} : std::string{kPersonalScopeKey};
          const std::string old_sk =
              old_scope == "shared" ? std::string{kSharedScopeKey} : std::string{kPersonalScopeKey};

          auto existing = co_await asio::co_spawn(
              impl_->runtime->cpu_executor(),
              backend->get(memory::longterm::RecordKey{.id = id, .scope_key = old_sk}),
              asio::use_awaitable);
          if (old_sk != new_sk) {
            static_cast<void>(co_await asio::co_spawn(
                impl_->runtime->cpu_executor(),
                backend->remove(memory::longterm::RecordKey{.id = id, .scope_key = old_sk}),
                asio::use_awaitable));
          }
          memory::longterm::Record rec{
              .key = memory::longterm::RecordKey{.id = id, .scope_key = new_sk},
              .kind = scope == "shared" ? memory::longterm::RecordKind::project : memory::longterm::RecordKind::user,
              .title = title,
              .body = body,
              .created_at = existing ? existing->created_at : now,
              .updated_at = now,
              .last_read_at = now,
              .importance = existing ? existing->importance : 0.7,
              .tags = existing ? existing->tags : std::vector<std::string>{},
              .linked_record_ids = existing ? existing->linked_record_ids : std::vector<std::string>{},
              .shadow = false,
          };
          if (auto res = co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                 backend->upsert(std::move(rec)),
                                                 asio::use_awaitable);
              !res) {
            impl_->report_storage_error("update note", res.error());
          }
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

std::optional<MemoryNoteView> AgentBridge::delete_memory_note(std::string id, std::string scope) {
  if (!impl_->started) {
    return std::nullopt;
  }
  std::optional<MemoryNoteView> deleted;
  {
    Impl::StateWrite lock{*impl_};
    const auto it = std::ranges::find(impl_->state.notes, id, &MemoryNoteView::id);
    if (it != impl_->state.notes.end()) {
      deleted = *it;
    }
    if (impl_->showcase_pinned) {
      std::erase_if(impl_->state.notes, [&](const MemoryNoteView& n) { return n.id == id; });
      return deleted;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this, id = std::move(id), scope = std::move(scope)]() -> async::Awaitable<void> {
        if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
          const std::string sk = scope == "shared" ? std::string{kSharedScopeKey} : std::string{kPersonalScopeKey};
          if (auto res = co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                 backend->remove(memory::longterm::RecordKey{.id = id, .scope_key = sk}),
                                                 asio::use_awaitable);
              !res) {
            impl_->report_storage_error("delete note", res.error());
          }
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
  return deleted;
}

void AgentBridge::restore_memory_note(MemoryNoteView note) {
  if (note.title.empty() || note.body.empty()) {
    return;
  }
  add_memory_note(std::move(note.title), std::move(note.body), note.scope.empty() ? "personal" : std::move(note.scope));
}

void AgentBridge::add_reminder(std::string title, std::int64_t due_at_ms) {
  if (!impl_->started || title.empty()) {
    return;
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      impl_->state.reminders.insert(
          impl_->state.reminders.begin(),
          ReminderView{.id = make_id(), .title = title, .due_at_ms = due_at_ms, .completed = false});
      return;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this, title = std::move(title), due_at_ms]() -> async::Awaitable<void> {
        personal::Reminder rem{
            .id = make_id(),
            .title = title,
            .due_at_ms = due_at_ms,
            .completed = false,
            .notified = false,
            .created_at_ms = now_ms(),
        };
        if (auto res = co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                               impl_->reminders->add(std::move(rem)),
                                               asio::use_awaitable);
            !res) {
          impl_->report_storage_error("add reminder", res.error());
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

void AgentBridge::toggle_reminder(std::string id, bool completed) {
  if (!impl_->started) {
    return;
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      for (auto& r : impl_->state.reminders) {
        if (r.id == id) {
          r.completed = completed;
          break;
        }
      }
      return;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this, id = std::move(id), completed]() -> async::Awaitable<void> {
        if (auto res = co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                               impl_->reminders->mark_completed(id, completed),
                                               asio::use_awaitable);
            !res) {
          impl_->report_storage_error("toggle reminder", res.error());
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

std::optional<ReminderView> AgentBridge::delete_reminder(std::string id) {
  if (!impl_->started) {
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
      std::erase_if(impl_->state.reminders, [&](const ReminderView& r) { return r.id == id; });
      return deleted;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this, id = std::move(id)]() -> async::Awaitable<void> {
        if (auto res =
                co_await asio::co_spawn(impl_->runtime->cpu_executor(), impl_->reminders->remove(id), asio::use_awaitable);
            !res) {
          impl_->report_storage_error("delete reminder", res.error());
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
  return deleted;
}

void AgentBridge::restore_reminder(ReminderView reminder) {
  if (reminder.title.empty()) {
    return;
  }
  add_reminder(std::move(reminder.title), reminder.due_at_ms);
}

void AgentBridge::toggle_routine(std::string routine_id, bool enabled) {
  if (routine_id.empty()) {
    return;
  }
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    for (auto& r : impl_->state.routines) {
      if (r.id == routine_id) {
        r.enabled = enabled;
        break;
      }
    }
    persist = impl_->started && !impl_->showcase_pinned;
  }
  if (!persist) {
    return;
  }
  impl_->enqueue_write([this, routine_id = std::move(routine_id), enabled]() -> async::Awaitable<void> {
    if (auto res = co_await impl_->desktop_store->update_routine_enabled(routine_id, enabled); !res) {
      impl_->report_storage_error("toggle trigger", res.error());
    }
    co_await impl_->refresh_memory_and_reminders();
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

  const auto ts = now_ms();
  RoutineView item{
      .id = make_id(),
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
    impl_->state.routines.insert(impl_->state.routines.begin(), item);
    persist = impl_->can_persist_locked();
  }
  if (!persist) {
    return;
  }
  impl_->enqueue_write([this, item = std::move(item), ts]() mutable -> async::Awaitable<void> {
    if (auto res = co_await impl_->desktop_store->upsert_routine(std::move(item), ts); !res) {
      impl_->report_storage_error("save trigger", res.error());
    }
    co_await impl_->refresh_memory_and_reminders();
  });
}

bool AgentBridge::run_routine_now(std::string routine_id) {
  if (routine_id.empty() || !impl_->started) {
    return false;
  }
  std::string title;
  std::string trigger_desc;
  std::string target_conv_id;
  const auto run_ts = now_ms();
  std::string run_label = format_clock_12h(run_ts);
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.busy) {
      return false;
    }
    const auto it = std::ranges::find(impl_->state.routines, routine_id, &RoutineView::id);
    if (it == impl_->state.routines.end()) {
      return false;
    }
    title = it->title;
    trigger_desc = it->trigger_desc;
    target_conv_id = it->conversation_id;
    it->last_run_at_ms = run_ts;
    it->last_run_label = run_label;
    persist = impl_->can_persist_locked();

    if (!target_conv_id.empty()) {
      const bool exists = std::ranges::any_of(impl_->state.conversations,
                                              [&](const ConversationSummary& c) { return c.id == target_conv_id; });
      if (exists) {
        impl_->state.active_conversation_id = target_conv_id;
        impl_->sync_active_conversation_views_locked(target_conv_id);
      }
    }
  }
  if (persist) {
    impl_->enqueue_write([this,
                          routine_id = std::move(routine_id),
                          run_label = std::move(run_label),
                          run_ts]() mutable -> async::Awaitable<void> {
      if (auto res = co_await impl_->desktop_store->update_routine_last_run(
              std::move(routine_id), std::move(run_label), run_ts);
          !res) {
        impl_->report_storage_error("update trigger run", res.error());
      }
    });
  }
  return send_message_with_context(std::format("Run routine \"{}\": {}", title, trigger_desc), {}, {}, {});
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
    if (it != impl_->state.routines.end()) {
      deleted = *it;
      impl_->state.routines.erase(it);
    }
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->enqueue_write([this, routine_id = std::move(routine_id)]() -> async::Awaitable<void> {
      if (auto res = co_await impl_->desktop_store->delete_routine(routine_id); !res) {
        impl_->report_storage_error("delete trigger", res.error());
      }
      co_await impl_->refresh_memory_and_reminders();
    });
  }
  return deleted;
}

void AgentBridge::restore_routine(RoutineView routine) {
  if (routine.id.empty() || routine.title.empty()) {
    return;
  }
  const auto ts = now_ms();
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    std::erase_if(impl_->state.routines, [&](const RoutineView& r) { return r.id == routine.id; });
    impl_->state.routines.insert(impl_->state.routines.begin(), routine);
    persist = impl_->can_persist_locked();
  }
  if (persist) {
    impl_->enqueue_write([this, item = std::move(routine), ts]() mutable -> async::Awaitable<void> {
      if (auto res = co_await impl_->desktop_store->upsert_routine(std::move(item), ts); !res) {
        impl_->report_storage_error("restore trigger", res.error());
      }
      co_await impl_->refresh_memory_and_reminders();
    });
  }
}

void AgentBridge::settle_coding_thread(std::string thread_id) {
  std::optional<CodingThreadView> to_persist;
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    for (auto& t : impl_->state.coding_threads) {
      if (t.id == thread_id) {
        t.status = CodingThreadStatus::settled;
        t.updated_at_ms = ts;
        t.time_ago = "just now";
        for (auto& step : t.trace_steps) {
          if (step.status != RunStepStatus::done && step.status != RunStepStatus::failed) {
            step.status = RunStepStatus::done;
          }
        }
        if (impl_->can_persist_locked()) {
          to_persist = t;
        }
        break;
      }
    }
  }
  if (to_persist.has_value()) {
    impl_->persist_coding_thread_async(std::move(*to_persist), ts);
  }
}

void AgentBridge::reopen_coding_thread(std::string thread_id) {
  std::optional<CodingThreadView> to_persist;
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    for (auto& t : impl_->state.coding_threads) {
      if (t.id == thread_id) {
        t.status = CodingThreadStatus::waiting_on_you;
        t.updated_at_ms = ts;
        t.time_ago = "just now";
        if (impl_->can_persist_locked()) {
          to_persist = t;
        }
        break;
      }
    }
  }
  if (to_persist.has_value()) {
    impl_->persist_coding_thread_async(std::move(*to_persist), ts);
  }
}

bool AgentBridge::run_coding_thread(std::string thread_id) {
  if (thread_id.empty() || !impl_->started) {
    return false;
  }
  std::string prompt;
  std::optional<CodingThreadView> to_persist;
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.busy) {
      return false;
    }
    const auto it = std::ranges::find(impl_->state.coding_threads, thread_id, &CodingThreadView::id);
    if (it == impl_->state.coding_threads.end()) {
      return false;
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
        std::ranges::any_of(impl_->state.conversations,
                            [&](const ConversationSummary& c) { return c.id == it->conversation_id; });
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
  }
  if (to_persist.has_value()) {
    impl_->persist_coding_thread_async(std::move(*to_persist), ts);
  }
  return launch_turn(std::move(prompt), {}, {}, {}, std::move(thread_id), true);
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
    if (it != impl_->state.coding_threads.end()) {
      deleted = *it;
      impl_->state.coding_threads.erase(it);
    }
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
  const std::int64_t ts = thread.updated_at_ms > 0 ? thread.updated_at_ms : now_ms();
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    std::erase_if(impl_->state.coding_threads, [&](const CodingThreadView& t) { return t.id == thread.id; });
    impl_->state.coding_threads.insert(impl_->state.coding_threads.begin(), thread);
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
  const auto ts = now_ms();
  {
    Impl::StateWrite lock{*impl_};
    std::string model = impl_->state.settings.model_name;
    ReasoningEffort effort = impl_->state.settings.reasoning_effort;
    for (const auto& a : impl_->state.agents) {
      if (a.id == assignee) {
        model = a.assigned_model;
        effort = a.reasoning_effort;
        break;
      }
    }
    CodingThreadView created{
        .id = make_id(),
        .title = std::move(title),
        .summary = summary.empty() ? "Queued from desktop workspace" : std::move(summary),
        .status = CodingThreadStatus::waiting_on_you,
        .pr_tag = std::move(pr_tag),
        .model_label = format_model_effort_label(model, effort),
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
    impl_->state.coding_threads.insert(impl_->state.coding_threads.begin(), created);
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
    auto it = std::ranges::find(impl_->state.agents, id, &AgentMemberState::id);
    const auto clean_name = [&](std::string raw, std::string_view fallback) -> std::string {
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
      return truncate_utf8(out, 48U);
    };
    const auto& prof = companion_profile(id);
    if (it == impl_->state.agents.end()) {
      const MascotAppearance def_app =
          (id == CompanionId::oran) ? MascotAppearance::lead_default() : MascotAppearance::from_legacy(id);
      impl_->state.agents.push_back(AgentMemberState{
          .id = id,
          .name = display_name.has_value() ? clean_name(std::move(*display_name), prof.name) : std::string{prof.name},
          .role_title = std::string{prof.role_title},
          .appearance = appearance.value_or(def_app),
          .status = AgentOnlineStatus::online,
          .assigned_model = model.empty() ? impl_->state.settings.model_name : model,
          .reasoning_effort = effort,
          .handbook_excerpt = handbook.value_or(std::string{}),
          .current_task = "Ready",
      });
      it = std::prev(impl_->state.agents.end());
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
      impl_->route = resolve_route_for_model(impl_->cfg, std::move(impl_->route), model);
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
  impl_->route.primary.thinking_budget = thinking_budget_for_effort(effort);
}

void AgentBridge::set_context_budget(std::uint64_t tokens) {
  Impl::StateWrite lock{*impl_};
  impl_->state.settings.context_budget = std::clamp<std::uint64_t>(tokens, 16384U, 2'000'000U);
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
  auto dir = io::PrivateDirectory::open(state_dir);
  if (!dir) {
    return;
  }
  static_cast<void>(dir->write("desktop-preferences.json", serialize_preferences(prefs)));
}

void AgentBridge::backup_memory() {
  std::filesystem::path state_dir;
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.settings.memory_backup_in_progress) {
      return;
    }
    state_dir = impl_->state.state_dir;
    if (state_dir.empty() || !impl_->assembly.has_value() || !impl_->started || !impl_->runtime) {
      impl_->state.settings.memory_backup_ok = false;
      impl_->state.settings.memory_backup_status = "Memory store unavailable";
      ++impl_->state.settings.memory_backup_seq;
      return;
    }
    impl_->state.settings.memory_backup_in_progress = true;
    impl_->state.settings.memory_backup_status = "Creating SQLite snapshot…";
  }

  const std::filesystem::path dest = state_dir / "backups" / std::format("memory-{}.db", format_backup_timestamp());
  asio::co_spawn(
      *impl_->strand,
      [this, state_dir, dest]() -> async::Awaitable<void> {
        auto res = co_await impl_->assembly->backup_longterm_memory(dest);
        auto files = collect_storage_files(state_dir);
        Impl::StateWrite lock{*impl_};
        impl_->state.settings.memory_backup_in_progress = false;
        impl_->state.settings.storage_files = std::move(files);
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
  impl_->rebuild_usage_locked(now_ms());
}


}  // namespace orangutan::vkui
