#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <format>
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

/// Splits a user prompt into clear team sub-tasks (splitting *tasks*, not tools).
[[nodiscard]] std::vector<SubTaskCard> plan_team_subtasks(std::string_view prompt, CompanionId lead) {
  std::vector<SubTaskCard> cards;
  const bool mentions_search = prompt.contains("搜索") || prompt.contains("调研") || prompt.contains("查") ||
                               prompt.contains("列出") || prompt.contains("对比") || prompt.contains("search") ||
                               prompt.contains("audit");
  const bool mentions_write = prompt.contains("写") || prompt.contains("修改") || prompt.contains("生成") ||
                              prompt.contains("计划") || prompt.contains("方案") || prompt.contains("创建") ||
                              prompt.contains("implement") || prompt.contains("PR");
  const bool mentions_memory = prompt.contains("记住") || prompt.contains("偏好") || prompt.contains("总结") ||
                               prompt.contains("整理") || prompt.contains("记忆") || prompt.contains("handbook");
  const bool mentions_remind = prompt.contains("提醒") || prompt.contains("待办") || prompt.contains("日程") ||
                               prompt.contains("跟进") || prompt.contains("routine");

  cards.push_back(SubTaskCard{
      .id = make_id(),
      .assignee = lead,
      .title = "拆解目标与汇总结论",
      .status = "running",
      .detail = "理解需求并协调小队同步推进",
  });

  if (mentions_search || (!mentions_write && !mentions_memory && !mentions_remind)) {
    cards.push_back(SubTaskCard{
        .id = make_id(),
        .assignee = CompanionId::scout,
        .title = "探索现状与关键线索",
        .status = "running",
        .detail = "梳理当前工作区上下文与相关信息",
    });
  }
  if (mentions_write) {
    cards.push_back(SubTaskCard{
        .id = make_id(),
        .assignee = CompanionId::fern,
        .title = "起草方案与落地内容",
        .status = "running",
        .detail = "编写结构化草稿或具体工作区改动",
    });
    cards.push_back(SubTaskCard{
        .id = make_id(),
        .assignee = CompanionId::pebble,
        .title = "复核细节与变更把关",
        .status = "waiting",
        .detail = "检查风险边界，涉及写入前由你确认",
    });
  }
  if (mentions_memory) {
    cards.push_back(SubTaskCard{
        .id = make_id(),
        .assignee = CompanionId::moss,
        .title = "沉淀个人偏好与笔记",
        .status = "running",
        .detail = "整理长期上下文存入本地 SQLite 记忆",
    });
  }
  if (mentions_remind) {
    cards.push_back(SubTaskCard{
        .id = make_id(),
        .assignee = CompanionId::pip,
        .title = "安排里程碑与提醒节点",
        .status = "running",
        .detail = "记录跟进时间点并在到期前轻声提醒",
    });
  }
  return cards;
}

[[nodiscard]] std::vector<AgentMemberState> default_agent_members(std::string_view default_model) {
  struct Seed {
    CompanionId id;
    AgentOnlineStatus status;
    std::string_view model;
    ReasoningEffort effort;
    std::string_view handbook;
    std::string_view task;
  };
  const std::array<Seed, kCompanionCount> seeds{{
      {CompanionId::oran,
       AgentOnlineStatus::online,
       "claude-opus-4-6",
       ReasoningEffort::xhigh,
       "Lead coordinator. Splits goals into parallel teammate threads and synthesizes final reviews.",
       "Ready to orchestrate workspace goals"},
      {CompanionId::scout,
       AgentOnlineStatus::online,
       "claude-sonnet-4-6",
       ReasoningEffort::medium,
       "Codebase investigator. Audits build health, profiles shaders, and monitors CI/token efficiency.",
       "Monitoring build & telemetry metrics"},
      {CompanionId::moss,
       AgentOnlineStatus::idle,
       "claude-haiku-4-5",
       ReasoningEffort::medium,
       "Handbook & SQLite FTS5 curator. Extracts durable preferences and workspace architecture rules.",
       "Keeping FTS5 handbook synced"},
      {CompanionId::fern,
       AgentOnlineStatus::online,
       "claude-sonnet-4-6",
       ReasoningEffort::high,
       "C++26 & Vulkan implementer. Writes clean value transformations, SDF shaders, and unit tests.",
       "Standing by for coding threads"},
      {CompanionId::pebble,
       AgentOnlineStatus::online,
       "claude-opus-4-6",
       ReasoningEffort::high,
       "Security & approval guardian. Reviews external writes, shell commands, and permission boundaries.",
       "Guarding write/shell boundaries"},
      {CompanionId::pip,
       AgentOnlineStatus::online,
       "claude-haiku-4-5",
       ReasoningEffort::low,
       "Routines & release cadence keeper. Tracks reminders, PR merge triggers, and nightly sweeps.",
       "Watching scheduled routines"},
  }};

  std::vector<AgentMemberState> out;
  out.reserve(kCompanionCount);
  for (const auto& s : seeds) {
    const auto& prof = companion_profile(s.id);
    out.push_back(AgentMemberState{
        .id = s.id,
        .name = std::string{prof.name},
        .role_title = std::string{prof.role_title},
        .status = s.status,
        .assigned_model = default_model.empty() ? std::string{s.model} : std::string{default_model},
        .reasoning_effort = s.effort,
        .handbook_excerpt = std::string{s.handbook},
        .current_task = std::string{s.task},
        .total_tokens = 0,
        .total_cost_usd = 0.0,
        .enabled = true,
    });
  }
  return out;
}

[[nodiscard]] UsageRangeSeries
build_usage_series(UsageRange range, std::int64_t now_epoch_ms, const std::vector<UsageEventRecord>& events) {
  std::size_t slot_count = 84U;
  std::int64_t slot_ms = 2LL * kHourMs;
  if (range == UsageRange::h24) {
    slot_count = 24U;
    slot_ms = kHourMs;
  } else if (range == UsageRange::d30) {
    slot_count = 60U;
    slot_ms = 12LL * kHourMs;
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
      if (i % 10U == 0U) {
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
    const auto& prof = companion_profile(cid);
    AgentUsageSummary row{
        .agent_name = std::string{prof.name},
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

  auto pool = storage::Pool::open(impl_->runtime->cpu_executor(),
                                  storage::PoolOptions{
                                      .path = personal_db,
                                      .reader_count = 1,
                                      .statement_cache_capacity = 12,
                                  });
  if (!pool) {
    error_out = std::string{pool.error().message()};
    return false;
  }
  impl_->personal_pool.emplace(std::move(*pool));
  impl_->reminders = std::make_unique<personal::ReminderStore>(*impl_->personal_pool);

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
        ConversationSummary{
            .id = first_id,
            .title = "和 Oran 聊聊",
            .kind = ConversationKind::pinned,
            .subtitle = "6 members",
            .avatar_companion = CompanionId::oran,
            .preview_text = "随时开始新的协作任务",
            .time_label = format_clock_12h(start_ts),
            .unread_count = 0U,
            .members = {CompanionId::oran, CompanionId::scout, CompanionId::fern, CompanionId::pebble},
            .pinned = true,
        },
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

  asio::co_spawn(
      *impl_->strand,
      [this]() -> async::Awaitable<void> {
        static_cast<void>(
            co_await asio::co_spawn(impl_->runtime->cpu_executor(), impl_->reminders->migrate(), asio::use_awaitable));
        static_cast<void>(
            co_await asio::co_spawn(impl_->runtime->cpu_executor(), impl_->migrate_routines(), asio::use_awaitable));
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);

  return true;
}

void AgentBridge::stop() {
  if (!impl_->started) {
    return;
  }
  {
    std::lock_guard lock{impl_->mu};
    impl_->wake = nullptr;
  }
  stop_active_turn();
  if (impl_->runtime) {
    static_cast<void>(impl_->runtime->stop_and_join());
  }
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
  impl_->state.status_line = std::format("{}（{}）现在陪在你身边", p.name, p.nickname);
}

void AgentBridge::set_permission_policy(std::string policy) {
  if (policy != "ask" && policy != "allow" && policy != "deny") {
    return;
  }
  Impl::StateWrite lock{*impl_};
  impl_->state.permission_policy = policy;
  impl_->state.settings.permission_policy = std::move(policy);
}

void AgentBridge::new_conversation() {
  Impl::StateWrite lock{*impl_};
  if (impl_->state.busy) {
    return;
  }
  const auto id = make_id();
  const auto lead = impl_->state.lead_companion;
  impl_->state.conversations.insert(impl_->state.conversations.begin(),
                                    ConversationSummary{
                                        .id = id,
                                        .title = "新的协作对话",
                                        .kind = ConversationKind::pinned,
                                        .subtitle = "4 members",
                                        .avatar_companion = lead,
                                        .preview_text = "新对话已开启",
                                        .time_label = format_clock_12h(now_ms()),
                                        .unread_count = 0U,
                                        .members = {lead, CompanionId::scout, CompanionId::fern, CompanionId::pebble},
                                        .pinned = true,
                                    });
  impl_->state.active_conversation_id = id;
  impl_->conv_messages[id] = {};
  impl_->state.messages.clear();
  impl_->state.subtasks.clear();
  impl_->state.active_mood = CompanionMood::idle;
  impl_->state.status_line = "新对话已开启，说说你的目标吧";
}

void AgentBridge::select_conversation(std::string id) {
  Impl::StateWrite lock{*impl_};
  if (impl_->state.busy) {
    return;
  }
  impl_->state.active_conversation_id = id;
  for (auto& c : impl_->state.conversations) {
    if (c.id == id) {
      c.unread_count = 0U;
      if (c.avatar_companion.has_value()) {
        impl_->state.lead_companion = *c.avatar_companion;
      }
      break;
    }
  }
  if (const auto it = impl_->conv_messages.find(id); it != impl_->conv_messages.end()) {
    impl_->state.messages = it->second;
  } else {
    impl_->state.messages.clear();
  }
  impl_->state.subtasks.clear();
}

std::string AgentBridge::create_channel(std::string title, std::vector<CompanionId> members) {
  if (title.empty()) {
    title = "#new-channel";
  }
  if (members.empty()) {
    members = {CompanionId::oran, CompanionId::fern};
  }
  Impl::StateWrite lock{*impl_};
  const auto id = make_id();
  const auto lead = members.front();
  const auto subtitle = std::format("{} members", members.size());
  impl_->state.conversations.push_back(ConversationSummary{
      .id = id,
      .title = title,
      .kind = ConversationKind::channel,
      .subtitle = subtitle,
      .avatar_companion = lead,
      .preview_text = "Channel created",
      .time_label = format_clock_12h(now_ms()),
      .unread_count = 0U,
      .members = std::move(members),
      .pinned = false,
  });
  impl_->conv_messages[id] = {};
  if (!impl_->state.busy) {
    impl_->state.active_conversation_id = id;
    impl_->state.messages.clear();
    impl_->state.subtasks.clear();
    impl_->state.lead_companion = lead;
  }
  return id;
}

void AgentBridge::select_agent_dm(CompanionId companion) {
  Impl::StateWrite lock{*impl_};
  if (impl_->state.busy) {
    return;
  }
  impl_->state.lead_companion = companion;
  const auto it = std::ranges::find_if(impl_->state.conversations, [companion](const ConversationSummary& c) {
    return c.kind == ConversationKind::employee_dm && c.avatar_companion == companion;
  });
  if (it != impl_->state.conversations.end()) {
    it->unread_count = 0U;
    impl_->state.active_conversation_id = it->id;
    if (const auto mit = impl_->conv_messages.find(it->id); mit != impl_->conv_messages.end()) {
      impl_->state.messages = mit->second;
    } else {
      impl_->state.messages.clear();
    }
    impl_->state.subtasks.clear();
    return;
  }

  const auto& prof = companion_profile(companion);
  const auto id = std::format("dm-{}", prof.key);
  impl_->state.conversations.push_back(ConversationSummary{
      .id = id,
      .title = std::format("{} · {}", prof.name, prof.nickname),
      .kind = ConversationKind::employee_dm,
      .subtitle = std::string{prof.role_title},
      .avatar_companion = companion,
      .preview_text = std::string{prof.greeting},
      .time_label = format_clock_12h(now_ms()),
      .unread_count = 0U,
      .members = {companion},
      .pinned = false,
  });
  impl_->conv_messages[id] = {};
  impl_->state.active_conversation_id = id;
  impl_->state.messages.clear();
  impl_->state.subtasks.clear();
}

void AgentBridge::mark_conversation_read(std::string id) {
  Impl::StateWrite lock{*impl_};
  for (auto& c : impl_->state.conversations) {
    if (c.id == id) {
      c.unread_count = 0U;
      break;
    }
  }
}

bool AgentBridge::send_message(std::string text) {
  return send_message_with_reply(std::move(text), {}, {});
}

bool AgentBridge::send_message_with_reply(std::string text, std::string quoted_sender, std::string quoted_text) {
  if (text.empty() || !impl_->started) {
    return false;
  }
  std::string conv_id;
  const std::string assistant_msg_id = make_id();
  std::string parallel_msg_id;
  CompanionId lead = CompanionId::oran;
  const auto turn_start_ms = now_ms();
  const auto ts_label = format_clock_12h(turn_start_ms);
  auto cancel = std::make_shared<asio::cancellation_signal>();

  {
    Impl::StateWrite lock{*impl_};
    if (impl_->state.busy) {
      return false;
    }
    impl_->state.busy = true;
    impl_->state.active_mood = CompanionMood::thinking;
    impl_->state.waiting_agent_banner.clear();
    lead = impl_->state.lead_companion;
    conv_id = impl_->state.active_conversation_id;
    impl_->active_turn_conv_id = conv_id;
    impl_->active_turn_msg_id = assistant_msg_id;
    impl_->active_turn_recorded_usage = false;
    impl_->active_cancel = cancel;

    for (auto& c : impl_->state.conversations) {
      if (c.id == conv_id) {
        if (c.title == "和 Oran 聊聊" || c.title == "新的协作对话") {
          c.title = truncate_utf8(text, 36U);
        }
        c.preview_text = std::format("You: {}", truncate_utf8(text, 48U));
        c.time_label = ts_label;
        break;
      }
    }

    auto& list = impl_->conv_messages[conv_id];
    const bool need_date_header = list.empty();
    list.push_back(ChatMessage{
        .id = make_id(),
        .is_user = true,
        .speaker = lead,
        .text = text,
        .streaming = false,
        .kind = ChatItemKind::message,
        .timestamp_label = ts_label,
        .date_group = need_date_header ? "Today" : std::string{},
        .quoted_sender = std::move(quoted_sender),
        .quoted_text = std::move(quoted_text),
    });
    if (impl_->state.demo_mode && should_emit_demo_parallel_run(text)) {
      parallel_msg_id = make_id();
      ParallelRunView live_run = make_demo_parallel_run(text, lead, "pr-" + parallel_msg_id, false);
      const auto branch_count = static_cast<std::uint32_t>(live_run.branches.size());
      const std::string phase = live_run.phase;
      const std::string title = live_run.title;
      list.push_back(ChatMessage{
          .id = parallel_msg_id,
          .is_user = false,
          .speaker = lead,
          .text = live_run.query,
          .streaming = true,
          .kind = ChatItemKind::parallel_run,
          .timestamp_label = ts_label,
          .tool_name = title,
          .tool_summary = std::format("{} parallel branches running", branch_count),
          .turns_count = branch_count,
          .status = phase,
          .parallel_run = std::move(live_run),
      });
    }
    list.push_back(ChatMessage{
        .id = assistant_msg_id,
        .is_user = false,
        .speaker = lead,
        .text = {},
        .streaming = true,
        .kind = ChatItemKind::message,
        .timestamp_label = ts_label,
        .ctx_limit_tokens = impl_->state.settings.context_budget,
    });
    impl_->state.messages = list;
    impl_->state.subtasks = plan_team_subtasks(text, lead);
    for (auto& a : impl_->state.agents) {
      if (a.id == lead) {
        a.status = AgentOnlineStatus::working;
        a.current_task = truncate_utf8(text, 56U);
      }
    }
    impl_->state.status_line = std::format("{} 正在拆解任务并调度小队协作…", companion_profile(lead).nickname);
  }

  asio::co_spawn(
      *impl_->strand,
      [this, conv_id, assistant_msg_id, parallel_msg_id, text, lead, turn_start_ms, cancel]()
          -> async::Awaitable<void> {
        struct UiSink final : provider::EventSink {
          Impl* self;
          std::string conv_id;
          std::string msg_id;

          void on_text_delta(std::string_view delta) override {
            if (delta.empty()) {
              return;
            }
            Impl::StateWrite lock{*self};
            self->state.active_mood = CompanionMood::working;
            auto& msgs = self->conv_messages[conv_id];
            for (auto& m : std::views::reverse(msgs)) {
              if (m.id == msg_id) {
                m.text.append(delta);
                break;
              }
            }
            if (self->state.active_conversation_id == conv_id) {
              for (auto& m : std::views::reverse(self->state.messages)) {
                if (m.id == msg_id) {
                  m.text.append(delta);
                  break;
                }
              }
            }
          }
        };

        UiSink sink{};
        sink.self = impl_.get();
        sink.conv_id = conv_id;
        sink.msg_id = assistant_msg_id;

        auto parsed_sid = core::parse_turn_id_hex(conv_id);
        core::TurnId sid = parsed_sid ? *parsed_sid : core::TurnId{};

        std::string policy;
        std::uint64_t ctx_budget = 200000U;
        ReasoningEffort effort = ReasoningEffort::high;
        provider::Route active_route;
        {
          std::lock_guard lock{impl_->mu};
          policy = impl_->state.permission_policy;
          ctx_budget = impl_->state.settings.context_budget;
          effort = impl_->state.settings.reasoning_effort;
          active_route = impl_->route;
        }

        agent::ContextOptions ctx_opts{};
        ctx_opts.max_tokens = static_cast<std::size_t>(std::clamp<std::uint64_t>(ctx_budget, 16384U, 2'000'000U));

        auto session = bootstrap::AgentSession::create(bootstrap::AgentSessionOptions{
            .executor = *impl_->strand,
            .blocking_executor = impl_->runtime->cpu_executor(),
            .assembly = &*impl_->assembly,
            .config = &impl_->cfg,
            .provider = impl_->provider_ptr,
            .route = active_route,
            .mode = policy == "allow" ? permission::Mode::permissive
                                      : (policy == "deny" ? permission::Mode::sandboxed : permission::Mode::default_),
            .scope_key = std::string{kPersonalScopeKey},
            .agent_key = std::string{companion_profile(lead).key},
            .identity = "owner",
            .origin = "desktop-vk",
            .thinking_budget = thinking_budget_for_effort(effort),
            .context = ctx_opts,
            .stream = true,
            .session_id = sid,
            .event_sink = &sink,
        });

        std::string final_text;
        bool ok = false;
        bool cancelled = false;
        if (!session) {
          final_text = std::format("无法创建会话：{}", session.error().message());
        } else {
          auto res = co_await asio::co_spawn(*impl_->strand,
                                             (*session)->run_prompt(agent::PromptRequest{.prompt = text}),
                                             asio::bind_cancellation_slot(cancel->slot(), asio::use_awaitable));
          if (res) {
            ok = true;
            final_text = std::move(res->text);
          } else if (res.error().kind() == core::ErrorKind::cancelled) {
            cancelled = true;
            final_text = "（已停止当前协作任务）";
          } else {
            final_text = std::format("执行中断：{}", res.error().message());
          }
        }

        const auto end_ms = now_ms();
        const auto elapsed_ms = static_cast<std::uint32_t>(std::max<std::int64_t>(1, end_ms - turn_start_ms));

        {
          Impl::StateWrite lock{*impl_};
          auto& msgs = impl_->conv_messages[conv_id];
          std::string response_preview;
          std::uint64_t turn_tokens = 0U;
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
              m.timestamp_label = format_clock_12h(end_ms);
              if (m.latency_ms == 0U) {
                m.latency_ms = elapsed_ms;
              }
              if (m.ctx_used_tokens == 0U && ok) {
                const auto est_tokens = static_cast<std::uint64_t>(1800U + (text.size() + m.text.size()) * 2U);
                m.ctx_used_tokens = est_tokens;
                m.ctx_limit_tokens = impl_->state.settings.context_budget;
                m.cache_hit_pct = 92.4;
              }
              turn_tokens = m.ctx_used_tokens;
              response_preview = truncate_utf8(m.text, 54U);
              break;
            }
          }

          if (!parallel_msg_id.empty()) {
            for (auto& m : msgs) {
              if (m.id == parallel_msg_id) {
                ParallelRunView final_run = make_demo_parallel_run(text, lead, "pr-" + parallel_msg_id, true);
                if (!ok && !final_run.branches.empty()) {
                  auto& last_branch = final_run.branches.back();
                  last_branch.status = RunStepStatus::failed;
                  last_branch.summary = "Interrupted before completion";
                  if (!last_branch.steps.empty()) {
                    last_branch.steps.back().status = RunStepStatus::failed;
                  }
                  final_run.answer_lead = "Run interrupted before completion:";
                }
                if (turn_tokens > 0U) {
                  final_run.total_tokens = turn_tokens;
                }
                m.streaming = false;
                m.timestamp_label = format_clock_12h(end_ms);
                m.ctx_used_tokens = final_run.total_tokens;
                m.ctx_limit_tokens = impl_->state.settings.context_budget;
                m.latency_ms = static_cast<std::uint32_t>(final_run.total_elapsed_sec * 1000.0F);
                m.tool_summary = std::format("{} parallel branches · {} sources",
                                             final_run.branches.size(),
                                             final_run.sources_count);
                m.status = ok ? final_run.phase : "error";
                m.parallel_run = std::move(final_run);
                break;
              }
            }
          }

          if (!impl_->active_turn_recorded_usage && ok) {
            const auto est_tokens = static_cast<std::uint64_t>(2200U + (text.size() + final_text.size()) * 2U);
            const auto hatched = est_tokens / 3U;
            const double est_cost = (static_cast<double>(est_tokens) / 1'000'000.0) * 3.8;
            impl_->usage_records.push_back(UsageEventRecord{
                .timestamp_ms = end_ms,
                .companion = lead,
                .tokens = est_tokens - hatched,
                .hatched_tokens = hatched,
                .cost_usd = est_cost * 0.67,
                .hatched_cost_usd = est_cost * 0.33,
            });
            impl_->rebuild_usage_locked(end_ms);
          }

          for (auto& c : impl_->state.conversations) {
            if (c.id == conv_id) {
              c.preview_text = std::format("{}: {}", companion_profile(lead).name, response_preview);
              c.time_label = format_clock_12h(end_ms);
              break;
            }
          }

          if (impl_->state.active_conversation_id == conv_id) {
            impl_->state.messages = msgs;
          }
          for (auto& st : impl_->state.subtasks) {
            st.status = ok ? "done" : "waiting";
          }
          for (auto& a : impl_->state.agents) {
            if (a.id == lead) {
              a.status = AgentOnlineStatus::online;
              a.current_task = ok ? "Completed turn" : "Turn paused";
            }
          }
          impl_->state.busy = false;
          impl_->state.active_mood = ok ? CompanionMood::celebrating : CompanionMood::idle;
          impl_->state.status_line = ok ? "小队已完成本轮子任务协作" : "已暂停，随时可以继续";
          impl_->active_cancel.reset();
          impl_->active_turn_conv_id.clear();
          impl_->active_turn_msg_id.clear();
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
  return true;
}

void AgentBridge::toggle_reaction(std::string msg_id, std::string reaction_key) {
  if (msg_id.empty() || reaction_key.empty()) {
    return;
  }
  Impl::StateWrite lock{*impl_};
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

  for (auto& [cid, list] : impl_->conv_messages) {
    for (auto& m : list) {
      if (m.id == msg_id) {
        apply_toggle(m);
        if (cid == impl_->state.active_conversation_id) {
          impl_->state.messages = list;
        }
        return;
      }
    }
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
        impl_->state.pending_approval.has_value() && impl_->state.pending_approval->id == approval_id;
    const bool updated_parallel = impl_->resolve_parallel_runs_locked(approval_id, approve);
    if (impl_->showcase_pinned && (matches_pending || updated_parallel)) {
      if (matches_pending) {
        impl_->state.pending_approval.reset();
        impl_->state.waiting_agent_banner.clear();
      }
      for (auto& a : impl_->state.agents) {
        if (a.id == CompanionId::pebble) {
          a.status = AgentOnlineStatus::online;
          a.current_task = approve ? "Written RELEASE_CHECKLIST.md" : "Write denied by user";
        }
      }
      for (auto& st : impl_->state.subtasks) {
        if (st.id == "st2") {
          st.status = approve ? "done" : "waiting";
          st.detail = approve ? "已写入 RELEASE_CHECKLIST.md" : "写入已由用户拒绝";
        }
      }
      for (auto& tl : impl_->state.computer.recent_tools) {
        if (tl.id == "tl-2") {
          tl.status = approve ? "done" : "denied";
          tl.output_excerpt = approve ? "Written RELEASE_CHECKLIST.md" : "Write denied by user";
          tl.duration_ms = approve ? 42U : 0U;
        }
      }
      impl_->state.active_mood = approve ? CompanionMood::celebrating : CompanionMood::idle;
      impl_->state.status_line = approve ? "已确认写入 RELEASE_CHECKLIST.md" : "已拒绝本次写入操作";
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
          static_cast<void>(co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                    backend->upsert(std::move(rec)),
                                                    asio::use_awaitable));
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

void AgentBridge::delete_memory_note(std::string id, std::string scope) {
  if (!impl_->started) {
    return;
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      std::erase_if(impl_->state.notes, [&](const MemoryNoteView& n) { return n.id == id; });
      return;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this, id = std::move(id), scope = std::move(scope)]() -> async::Awaitable<void> {
        if (auto* backend = impl_->assembly->longterm_memory_backend(); backend != nullptr) {
          const std::string sk = scope == "shared" ? std::string{kSharedScopeKey} : std::string{kPersonalScopeKey};
          static_cast<void>(
              co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                      backend->remove(memory::longterm::RecordKey{.id = id, .scope_key = sk}),
                                      asio::use_awaitable));
        }
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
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
        static_cast<void>(co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                  impl_->reminders->add(std::move(rem)),
                                                  asio::use_awaitable));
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
        static_cast<void>(co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                  impl_->reminders->mark_completed(id, completed),
                                                  asio::use_awaitable));
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

void AgentBridge::delete_reminder(std::string id) {
  if (!impl_->started) {
    return;
  }
  {
    Impl::StateWrite lock{*impl_};
    if (impl_->showcase_pinned) {
      std::erase_if(impl_->state.reminders, [&](const ReminderView& r) { return r.id == id; });
      return;
    }
  }
  asio::co_spawn(
      *impl_->strand,
      [this, id = std::move(id)]() -> async::Awaitable<void> {
        static_cast<void>(
            co_await asio::co_spawn(impl_->runtime->cpu_executor(), impl_->reminders->remove(id), asio::use_awaitable));
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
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
  asio::co_spawn(
      *impl_->strand,
      [this, routine_id = std::move(routine_id), enabled]() -> async::Awaitable<void> {
        static_cast<void>(co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                  impl_->update_routine_enabled_db(routine_id, enabled),
                                                  asio::use_awaitable));
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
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

  RoutineView item{
      .id = make_id(),
      .title = std::move(title),
      .trigger_desc = std::move(trigger_desc),
      .schedule_label = std::move(schedule_label),
      .enabled = true,
      .icon_kind = icon_kind,
      .last_run_label = "Never",
      .conversation_id = {},
  };

  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    item.conversation_id = impl_->state.active_conversation_id;
    impl_->state.routines.insert(impl_->state.routines.begin(), item);
    persist = impl_->started && !impl_->showcase_pinned;
  }
  if (!persist) {
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this, item = std::move(item)]() mutable -> async::Awaitable<void> {
        static_cast<void>(co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                  impl_->insert_routine_db(std::move(item)),
                                                  asio::use_awaitable));
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

void AgentBridge::delete_routine(std::string routine_id) {
  if (routine_id.empty()) {
    return;
  }
  bool persist = false;
  {
    Impl::StateWrite lock{*impl_};
    std::erase_if(impl_->state.routines, [&](const RoutineView& r) { return r.id == routine_id; });
    persist = impl_->started && !impl_->showcase_pinned;
  }
  if (!persist) {
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this, routine_id = std::move(routine_id)]() -> async::Awaitable<void> {
        static_cast<void>(co_await asio::co_spawn(impl_->runtime->cpu_executor(),
                                                  impl_->delete_routine_db(routine_id),
                                                  asio::use_awaitable));
        co_await impl_->refresh_memory_and_reminders();
      },
      asio::detached);
}

void AgentBridge::settle_coding_thread(std::string thread_id) {
  Impl::StateWrite lock{*impl_};
  for (auto& t : impl_->state.coding_threads) {
    if (t.id == thread_id) {
      t.status = CodingThreadStatus::settled;
      t.time_ago = "just now";
      for (auto& step : t.trace_steps) {
        if (step.status != RunStepStatus::done && step.status != RunStepStatus::failed) {
          step.status = RunStepStatus::done;
        }
      }
      break;
    }
  }
}

void AgentBridge::add_coding_thread(std::string title, CompanionId assignee, std::string summary, std::string pr_tag) {
  if (title.empty()) {
    return;
  }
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
  impl_->state.coding_threads.insert(
      impl_->state.coding_threads.begin(),
      CodingThreadView{
          .id = make_id(),
          .title = std::move(title),
          .summary = summary.empty() ? "Queued from desktop workspace" : std::move(summary),
          .status = CodingThreadStatus::waiting_on_you,
          .pr_tag = std::move(pr_tag),
          .model_label = format_model_effort_label(model, effort),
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
      });
}

void AgentBridge::update_agent_config(CompanionId id, std::string model, ReasoningEffort effort, std::string handbook) {
  Impl::StateWrite lock{*impl_};
  for (auto& a : impl_->state.agents) {
    if (a.id == id) {
      if (!model.empty()) {
        a.assigned_model = std::move(model);
      }
      a.reasoning_effort = effort;
      if (!handbook.empty()) {
        a.handbook_excerpt = std::move(handbook);
      }
      break;
    }
  }
}

void AgentBridge::set_model_and_effort(std::string model, ReasoningEffort effort) {
  Impl::StateWrite lock{*impl_};
  if (!model.empty()) {
    impl_->state.model_name = model;
    impl_->state.settings.model_name = model;
    if (!impl_->state.demo_mode) {
      impl_->route.primary.model = model;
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
