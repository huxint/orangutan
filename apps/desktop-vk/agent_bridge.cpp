#include "agent_bridge.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <asio/as_tuple.hpp>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/co_spawn.hpp>
#include <asio/detached.hpp>
#include <asio/steady_timer.hpp>
#include <asio/use_awaitable.hpp>
#include <nlohmann/json.hpp>

#include <oran/async.hpp>
#include <oran/bootstrap.hpp>
#include <oran/config.hpp>
#include <oran/core/enum_names.hpp>
#include <oran/core/time.hpp>
#include <oran/core/turn_id.hpp>
#include <oran/hook.hpp>
#include <oran/io/private_directory.hpp>
#include <oran/memory.hpp>
#include <oran/storage/pool.hpp>
#include <oran/storage/sqlite.hpp>
#include <oran/storage/statement_cache.hpp>

#include "../personal/local_provider.hpp"
#include "../personal/reminders.hpp"
#include "primitives.hpp"

namespace orangutan::vkui {
namespace {

using json = nlohmann::json;

constexpr std::string_view kPersonalScopeKey = "personal:owner";
constexpr std::string_view kSharedScopeKey = "workspace:shared";
constexpr std::string_view kAgentKey = "oran";
constexpr std::size_t kCompanionCount = 6U;
constexpr std::size_t kMaxWorkspaceEntries = 1024U;
constexpr std::uint8_t kMaxWorkspaceDepth = 3U;
constexpr std::size_t kMaxPreviewBytes = 32U * 1024U;
constexpr std::size_t kMaxRecentTools = 40U;
constexpr std::int64_t kHourMs = 3600LL * 1000LL;
constexpr std::int64_t kDayMs = 24LL * kHourMs;

constexpr std::array<CompanionId, kCompanionCount> kAllCompanions{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
};

constexpr std::array<std::string_view, 10> kSkippedDirs{
    ".git",
    "build",
    "node_modules",
    ".xmake",
    ".cache",
    ".orangutan",
    ".venv",
    "__pycache__",
    "target",
    "dist",
};

constexpr std::string_view kCreateRoutinesTableSql = R"sql(
CREATE TABLE IF NOT EXISTS desktop_routines (
  id TEXT PRIMARY KEY,
  title TEXT NOT NULL,
  trigger_desc TEXT NOT NULL,
  schedule_label TEXT NOT NULL DEFAULT '',
  enabled INTEGER NOT NULL DEFAULT 1,
  icon_kind INTEGER NOT NULL DEFAULT 0,
  last_run_label TEXT NOT NULL DEFAULT 'Never',
  conversation_id TEXT NOT NULL DEFAULT '',
  created_at_ms INTEGER NOT NULL
);
)sql";

constexpr std::string_view kListRoutinesSql = R"sql(
SELECT id, title, trigger_desc, schedule_label, enabled, icon_kind, last_run_label, conversation_id
FROM desktop_routines
ORDER BY created_at_ms DESC
LIMIT 100
)sql";

constexpr std::string_view kInsertRoutineSql = R"sql(
INSERT INTO desktop_routines(
  id, title, trigger_desc, schedule_label, enabled, icon_kind, last_run_label, conversation_id, created_at_ms
) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
)sql";

constexpr std::string_view kUpdateRoutineEnabledSql = R"sql(
UPDATE desktop_routines SET enabled = ? WHERE id = ?
)sql";

constexpr std::string_view kDeleteRoutineSql = R"sql(
DELETE FROM desktop_routines WHERE id = ?
)sql";

struct UsageEventRecord {
  std::int64_t timestamp_ms{0};
  CompanionId companion{CompanionId::oran};
  std::uint64_t tokens{0};
  std::uint64_t hatched_tokens{0};
  double cost_usd{0.0};
  double hatched_cost_usd{0.0};
};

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
[[nodiscard]] std::vector<UsageEventRecord> generate_showcase_usage_events(std::int64_t now_epoch_ms) {
  std::vector<UsageEventRecord> events;
  events.reserve(1600U);

  auto pseudo = [](std::uint64_t x) noexcept -> double {
    x ^= x >> 30U;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27U;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31U;
    return static_cast<double>(x & 0xFFFFULL) / 65535.0;
  };

  struct AgentProfileWeight {
    CompanionId id;
    double base_weight;
    double hatch_ratio;
    double usd_per_m;
  };
  constexpr std::array<AgentProfileWeight, kCompanionCount> kWeights{{
      {CompanionId::fern, 1.45, 0.44, 4.2},
      {CompanionId::oran, 0.98, 0.28, 7.5},
      {CompanionId::scout, 0.72, 0.22, 3.6},
      {CompanionId::pebble, 0.46, 0.16, 6.2},
      {CompanionId::moss, 0.34, 0.08, 1.4},
      {CompanionId::pip, 0.22, 0.05, 1.1},
  }};

  // Generate 720 hourly points covering 30 days, with dramatic engineering bursts in the recent 7 days.
  constexpr int kTotalHours = 30 * 24;
  for (int h = 0; h < kTotalHours; ++h) {
    const int hours_ago = kTotalHours - 1 - h;
    const std::int64_t ts = now_epoch_ms - static_cast<std::int64_t>(hours_ago) * kHourMs;
    const int hour_of_day = h % 24;

    // Quiet overnight, intense bursts during daytime sprints.
    const double diurnal = (hour_of_day >= 9 && hour_of_day <= 22) ? 1.0 : 0.16;

    // Major release-sprint surges ~14h ago, ~44h ago, ~68h ago, ~118h ago, ~180h ago.
    double sprint = 0.45;
    if (hours_ago >= 6 && hours_ago <= 18) {
      sprint = 2.6;
    } else if (hours_ago >= 38 && hours_ago <= 52) {
      sprint = 3.2;
    } else if (hours_ago >= 62 && hours_ago <= 74) {
      sprint = 1.9;
    } else if (hours_ago >= 112 && hours_ago <= 126) {
      sprint = 1.65;
    } else if (hours_ago >= 200 && hours_ago <= 230) {
      sprint = 1.8;
    } else if (hours_ago >= 420 && hours_ago <= 450) {
      sprint = 2.1;
    }

    for (std::size_t a = 0; a < kWeights.size(); ++a) {
      const auto& w = kWeights[a];
      const double r = pseudo(static_cast<std::uint64_t>(h) * 31ULL + a * 997ULL + 17ULL);
      // Sparse quiet slots so sparklines show authentic peaks & gaps like Cumora.
      const double threshold = (hours_ago < 24) ? 0.34 : 0.48;
      if (r < threshold) {
        continue;
      }
      const double burst = std::pow((r - threshold) / (1.0 - threshold), 1.65);
      const double raw_tokens = (280000.0 + burst * 5400000.0) * w.base_weight * diurnal * sprint;
      const auto total_tok = static_cast<std::uint64_t>(std::max(12000.0, raw_tokens));
      const double hatch_jitter = 0.75 + 0.5 * pseudo(static_cast<std::uint64_t>(h) * 73ULL + a * 131ULL);
      const double h_ratio = std::clamp(w.hatch_ratio * hatch_jitter, 0.0, 0.72);
      const auto hatched_tok = static_cast<std::uint64_t>(static_cast<double>(total_tok) * h_ratio);
      const auto solid_tok = total_tok - hatched_tok;
      const double solid_cost = (static_cast<double>(solid_tok) / 1'000'000.0) * w.usd_per_m;
      const double hatched_cost = (static_cast<double>(hatched_tok) / 1'000'000.0) * w.usd_per_m * 1.15;
      events.push_back(UsageEventRecord{
          .timestamp_ms = ts,
          .companion = w.id,
          .tokens = solid_tok,
          .hatched_tokens = hatched_tok,
          .cost_usd = solid_cost,
          .hatched_cost_usd = hatched_cost,
      });
    }
  }
  return events;
}

void scan_dir_recursive(const std::filesystem::path& root,
                        const std::filesystem::path& dir,
                        std::uint8_t depth,
                        std::size_t entry_limit,
                        std::vector<WorkspaceFileEntry>& out) {
  if (depth > kMaxWorkspaceDepth || out.size() >= entry_limit) {
    return;
  }
  std::error_code ec;
  std::vector<std::filesystem::directory_entry> entries;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) {
      break;
    }
    const auto name = entry.path().filename().string();
    if (name.empty() || std::ranges::contains(kSkippedDirs, std::string_view{name})) {
      continue;
    }
    if (name.starts_with('.') && name != ".clang-format" && name != ".clang-tidy") {
      continue;
    }
    entries.push_back(entry);
  }

  std::ranges::sort(entries, [](const auto& a, const auto& b) {
    std::error_code eca;
    std::error_code ecb;
    const bool da = a.is_directory(eca);
    const bool db = b.is_directory(ecb);
    if (da != db) {
      return da;
    }
    return a.path().filename().string() < b.path().filename().string();
  });

  // At workspace root, reserve capacity for root-level files (e.g. README.md) so deep subdirectories never starve them.
  std::size_t sub_limit = entry_limit;
  if (depth == 0U) {
    std::size_t root_files = 0U;
    for (const auto& entry : entries) {
      std::error_code file_ec;
      if (!entry.is_directory(file_ec) && !file_ec) {
        ++root_files;
      }
    }
    sub_limit = (entry_limit > root_files) ? (entry_limit - root_files) : 0U;
  }

  for (const auto& entry : entries) {
    std::error_code item_ec;
    const bool is_dir = entry.is_directory(item_ec);
    if (item_ec) {
      continue;
    }
    const std::size_t limit_for_entry = (depth == 0U && is_dir) ? sub_limit : entry_limit;
    if (out.size() >= limit_for_entry) {
      if (depth == 0U && is_dir) {
        continue;
      }
      break;
    }
    const auto rel = std::filesystem::relative(entry.path(), root, item_ec);
    if (item_ec) {
      continue;
    }
    const auto parent = rel.has_parent_path() ? rel.parent_path().generic_string() : std::string{};
    const std::uint64_t sz =
        (!is_dir && entry.is_regular_file(item_ec)) ? static_cast<std::uint64_t>(entry.file_size(item_ec)) : 0U;
    out.push_back(WorkspaceFileEntry{
        .rel_path = rel.generic_string(),
        .name = entry.path().filename().string(),
        .parent_dir = parent,
        .is_dir = is_dir,
        .size_bytes = sz,
        .extension = is_dir ? std::string{} : entry.path().extension().string(),
        .depth = depth,
    });
    if (is_dir && depth < kMaxWorkspaceDepth) {
      scan_dir_recursive(root, entry.path(), static_cast<std::uint8_t>(depth + 1U), sub_limit, out);
    }
  }
}

[[nodiscard]] std::vector<WorkspaceFileEntry> scan_workspace_entries(const std::filesystem::path& root) {
  std::vector<WorkspaceFileEntry> out;
  out.reserve(256U);
  scan_dir_recursive(root, root, 0U, kMaxWorkspaceEntries, out);
  return out;
}

[[nodiscard]] bool is_path_within_root(const std::filesystem::path& root, const std::filesystem::path& candidate) {
  auto rit = root.begin();
  auto cit = candidate.begin();
  for (; rit != root.end(); ++rit, ++cit) {
    if (cit == candidate.end() || *rit != *cit) {
      return false;
    }
  }
  return cit != candidate.end();
}

/// Check only whether an environment variable is non-empty; never read/store/log its secret value (C5).
[[nodiscard]] bool env_var_is_set(const std::string& env_name) noexcept {
  if (env_name.empty()) {
    return false;
  }
  const char* val = std::getenv(env_name.c_str());
  return val != nullptr && val[0] != '\0';
}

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

[[nodiscard]] std::vector<StorageFileInfo> collect_storage_files(const std::filesystem::path& state_dir) {
  struct FileSpec {
    std::string_view label;
    std::string_view filename;
  };
  constexpr std::array<FileSpec, 5> kSpecs{{
      {"Audit Log", "audit.db"},
      {"Sessions", "sessions.db"},
      {"Long-Term Memory", "memory.db"},
      {"Personal & Routines", "personal.db"},
      {"Desktop Preferences", "desktop-preferences.json"},
  }};

  std::vector<StorageFileInfo> out;
  out.reserve(kSpecs.size());
  for (const auto& spec : kSpecs) {
    const std::filesystem::path p = state_dir / spec.filename;
    std::error_code ec;
    const bool exists = std::filesystem::is_regular_file(p, ec) && !ec;
    std::uint64_t bytes = 0U;
    if (exists) {
      bytes = static_cast<std::uint64_t>(std::filesystem::file_size(p, ec));
      if (ec) {
        bytes = 0U;
      }
    }
    out.push_back(StorageFileInfo{
        .label = std::string{spec.label},
        .filename = std::string{spec.filename},
        .path = p.string(),
        .size_bytes = bytes,
        .exists = exists,
    });
  }
  return out;
}

void populate_config_settings(const config::Config& cfg,
                              const provider::Route& active_route,
                              DesktopSettingsView& dst) {
  dst.route_chain.clear();
  if (!active_route.primary.profile.empty()) {
    dst.route_chain.push_back(active_route.primary.profile);
  }
  for (const auto& fb : active_route.fallbacks) {
    if (!fb.profile.empty()) {
      dst.route_chain.push_back(fb.profile);
    }
  }
  if (dst.route_chain.empty() && !cfg.routes().empty()) {
    const auto& r0 = cfg.routes().front();
    if (!r0.primary_profile.empty()) {
      dst.route_chain.push_back(r0.primary_profile);
    }
    for (const auto& fb : r0.fallback_profiles) {
      dst.route_chain.push_back(fb);
    }
  }

  dst.profiles.clear();
  for (const auto& p : cfg.profiles()) {
    dst.profiles.push_back(ProviderProfileInfo{
        .name = p.name,
        .provider = p.provider,
        .protocol = p.protocol.value_or(p.provider),
        .model = p.model,
        .base_url = p.base_url,
        .api_key_env = p.api_key_env,
        .api_key_set = env_var_is_set(p.api_key_env),
        .prompt_cache_enabled = !p.cache.has_value() || p.cache->enabled,
    });
  }

  dst.permission_rules.clear();
  for (const auto& rule : cfg.permissions().rules) {
    dst.permission_rules.push_back(PermissionRuleInfo{
        .verdict = std::string{core::enum_name(rule.verdict)},
        .tool_pattern = rule.tool_pattern,
        .capability = rule.capability.has_value() ? std::string{core::enum_name(*rule.capability)} : std::string{"*"},
        .input_pattern = rule.input_pattern.value_or("*"),
    });
  }
  dst.extra_read_roots = cfg.permissions().workspace.extra_read_roots;
  dst.extra_write_roots = cfg.permissions().workspace.extra_write_roots;
  dst.memory_recall_enabled = cfg.memory().longterm.recall.enabled;
  dst.memory_recall_limit = cfg.memory().longterm.recall.limit;
}

}  // namespace

struct AgentBridge::Impl {
  mutable std::mutex mu;
  AgentSnapshot state;
  std::atomic<std::uint64_t> revision{1U};
  mutable std::shared_ptr<const AgentSnapshot> published;
  mutable std::uint64_t published_revision{0U};
  std::function<void()> wake;

  struct StateWrite {
    Impl& impl;
    std::unique_lock<std::mutex> lock;
    explicit StateWrite(Impl& target) : impl{target}, lock{target.mu} {}
    StateWrite(const StateWrite&) = delete;
    StateWrite& operator=(const StateWrite&) = delete;
    ~StateWrite() {
      impl.revision.fetch_add(1U, std::memory_order_release);
      std::function<void()> cb = impl.wake;
      lock.unlock();
      if (cb) {
        cb();
      }
    }
  };

  std::unique_ptr<async::Runtime> runtime;
  std::optional<asio::strand<asio::any_io_executor>> strand;
  config::Config cfg;
  std::optional<bootstrap::RuntimeAssembly> assembly;
  std::optional<storage::Pool> personal_pool;
  std::unique_ptr<personal::ReminderStore> reminders;
  std::optional<bootstrap::HttpProviderBackend> http_backend;
  personal::LocalDemoProvider demo_provider;
  provider::System* provider_ptr{nullptr};
  provider::Route route;

  std::unordered_map<std::string, std::vector<ChatMessage>> conv_messages;
  std::vector<UsageEventRecord> usage_records;
  std::shared_ptr<asio::cancellation_signal> active_cancel;
  std::string active_turn_conv_id;
  std::string active_turn_msg_id;
  std::string showcase_stream_full_text;
  bool active_turn_recorded_usage{false};

  struct ApprovalGate {
    std::shared_ptr<asio::steady_timer> timer;
    std::optional<bool> decision;
  };
  std::unordered_map<std::string, ApprovalGate> approval_gates;
  bool started{false};
  bool showcase_pinned{false};

  async::Awaitable<core::Result<void>> migrate_routines() {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    if (auto exec = writer->connection().execute(kCreateRoutinesTableSql); !exec) {
      co_return std::unexpected(std::move(exec).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  async::Awaitable<core::Result<std::vector<RoutineView>>> list_routines_db() {
    auto reader = co_await personal_pool->acquire_reader();
    if (!reader) {
      co_return std::unexpected(std::move(reader).error());
    }
    auto cached = reader->statement_cache().acquire(reader->connection(), kListRoutinesSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    auto& stmt = cached->statement();
    std::vector<RoutineView> out;
    while (true) {
      auto step = stmt.step();
      if (!step) {
        co_return std::unexpected(std::move(step).error());
      }
      if (*step == storage::StepResult::done) {
        break;
      }
      auto id = stmt.required_text(0, "id");
      auto title = stmt.required_text(1, "title");
      auto trigger_desc = stmt.required_text(2, "trigger_desc");
      auto schedule_label = stmt.required_text(3, "schedule_label");
      auto enabled = stmt.column_int64(4);
      auto icon_kind = stmt.column_int64(5);
      auto last_run = stmt.required_text(6, "last_run_label");
      auto conv_id = stmt.required_text(7, "conversation_id");
      if (!id || !title || !trigger_desc || !schedule_label || !enabled || !icon_kind || !last_run || !conv_id) {
        continue;
      }
      out.push_back(RoutineView{
          .id = std::move(*id),
          .title = std::move(*title),
          .trigger_desc = std::move(*trigger_desc),
          .schedule_label = std::move(*schedule_label),
          .enabled = *enabled != 0,
          .icon_kind = icon_kind_from_int(*icon_kind),
          .last_run_label = std::move(*last_run),
          .conversation_id = std::move(*conv_id),
      });
    }
    co_return out;
  }

  async::Awaitable<core::Result<void>> insert_routine_db(RoutineView item) {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    auto cached = writer->statement_cache().acquire(writer->connection(), kInsertRoutineSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    auto& stmt = cached->statement();
    if (auto bound = stmt.bind_all(item.id,
                                   item.title,
                                   item.trigger_desc,
                                   item.schedule_label,
                                   item.enabled,
                                   static_cast<std::int64_t>(item.icon_kind),
                                   item.last_run_label,
                                   item.conversation_id,
                                   now_ms());
        !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = stmt.expect_done("insert_routine"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  async::Awaitable<core::Result<void>> update_routine_enabled_db(std::string id, bool enabled) {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    auto cached = writer->statement_cache().acquire(writer->connection(), kUpdateRoutineEnabledSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    if (auto bound = cached->statement().bind_all(enabled, id); !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = cached->statement().expect_done("update_routine_enabled"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  async::Awaitable<core::Result<void>> delete_routine_db(std::string id) {
    auto writer = co_await personal_pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    auto cached = writer->statement_cache().acquire(writer->connection(), kDeleteRoutineSql);
    if (!cached) {
      co_return std::unexpected(std::move(cached).error());
    }
    if (auto bound = cached->statement().bind_all(id); !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = cached->statement().expect_done("delete_routine"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
    if (auto committed = tx->commit(); !committed) {
      co_return std::unexpected(std::move(committed).error());
    }
    co_return core::Result<void>{};
  }

  void sync_agent_totals_locked() {
    const auto& week = state.usage.range_7d;
    for (auto& agent : state.agents) {
      const auto it = std::ranges::find(week.agents, agent.id, &AgentUsageSummary::companion_id);
      if (it != week.agents.end()) {
        agent.total_tokens = it->total_tokens;
        agent.total_cost_usd = it->total_cost_usd;
      }
    }
  }

  void rebuild_usage_locked(std::int64_t ts_ms) {
    state.usage = build_usage_snapshot(ts_ms, usage_records);
    sync_agent_totals_locked();
  }

  bool resolve_parallel_runs_locked(std::string_view approval_id, bool allow) {
    bool updated = false;
    for (auto& [cid, list] : conv_messages) {
      if (resolve_parallel_run_approval(list, approval_id, allow)) {
        updated = true;
        if (cid == state.active_conversation_id) {
          state.messages = list;
        }
      }
    }
    if (resolve_parallel_run_approval(state.messages, approval_id, allow)) {
      updated = true;
    }
    return updated;
  }

  void wire_hooks() {
    auto& bus = assembly->hook_bus();

    bus.subscribe(
        hook::Sink{
            .id = "vk-desktop-approval-gate",
            .observe = {},
            .decide = [this](hook::Event,
                             hook::PayloadPtr payload) -> async::Awaitable<core::Result<hook::HookDecision>> {
              const auto* ask = std::get_if<hook::PermissionAskRenderedPayload>(payload.get());
              if (ask == nullptr) {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::proceed};
              }
              std::string policy;
              {
                StateWrite lock{*this};
                policy = state.permission_policy;
              }
              if (policy == "allow") {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::proceed};
              }
              if (policy == "deny") {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::veto, .reason = "denied_by_policy"};
              }

              const auto aid = make_id();
              auto timer = std::make_shared<asio::steady_timer>(*strand);
              timer->expires_at(std::chrono::steady_clock::time_point::max());
              {
                StateWrite lock{*this};
                approval_gates[aid] = ApprovalGate{.timer = timer, .decision = std::nullopt};
                state.active_mood = CompanionMood::guarding;
                state.status_line = "石墩正在等你确认关键操作";
                state.waiting_agent_banner = "Pebble is waiting for an answer";
                for (auto& a : state.agents) {
                  if (a.id == CompanionId::pebble) {
                    a.status = AgentOnlineStatus::waiting;
                    a.current_task = std::format("Awaiting approval: {}", ask->tool_name);
                  }
                }
                state.pending_approval = PendingApprovalView{
                    .id = aid,
                    .action_name = ask->tool_name,
                    .target = summarize_target(ask->tool_name, ask->input_json),
                    .reason = ask->decision_reason,
                };
              }

              auto [ec] = co_await timer->async_wait(asio::as_tuple(asio::use_awaitable));
              static_cast<void>(ec);

              bool approved = false;
              {
                StateWrite lock{*this};
                if (auto it = approval_gates.find(aid); it != approval_gates.end()) {
                  approved = it->second.decision.value_or(false);
                  approval_gates.erase(it);
                }
                if (state.pending_approval && state.pending_approval->id == aid) {
                  state.pending_approval.reset();
                }
                static_cast<void>(resolve_parallel_runs_locked(aid, approved));
                state.waiting_agent_banner.clear();
                for (auto& a : state.agents) {
                  if (a.id == CompanionId::pebble) {
                    a.status = AgentOnlineStatus::online;
                    a.current_task = approved ? "Approved workspace action" : "Blocked unapproved action";
                  }
                }
                state.active_mood = CompanionMood::working;
                state.status_line = approved ? "已确认，小队继续推进中…" : "已取消该操作";
              }
              if (approved) {
                co_return hook::HookDecision{.kind = hook::HookDecisionKind::proceed};
              }
              co_return hook::HookDecision{.kind = hook::HookDecisionKind::veto, .reason = "declined_in_desktop"};
            },
            .trusted_local = true,
        },
        {hook::Event::permission_ask_rendered});

    bus.subscribe(
        hook::Sink{
            .id = "vk-desktop-telemetry",
            .observe = [this](hook::Event ev, hook::PayloadPtr payload) -> async::Awaitable<void> {
              if (ev == hook::Event::memory_write_after || ev == hook::Event::memory_forget) {
                co_await refresh_memory_and_reminders();
                co_return;
              }

              if (ev == hook::Event::tool_before) {
                if (const auto* tb = std::get_if<hook::ToolBeforePayload>(payload.get()); tb != nullptr) {
                  const auto target = summarize_target(tb->tool_name, tb->input_json);
                  const auto ts_label = format_clock_12h(now_ms());
                  StateWrite lock{*this};
                  const auto who = companion_from_agent_key(tb->who.agent_key, state.lead_companion);
                  ++state.computer.total_tool_calls;
                  state.computer.recent_tools.insert(state.computer.recent_tools.begin(),
                                                     ToolExecutionEntry{
                                                         .id = make_id(),
                                                         .tool_name = tb->tool_name,
                                                         .target = target,
                                                         .status = "running",
                                                         .output_excerpt = {},
                                                         .duration_ms = 0U,
                                                         .time_label = ts_label,
                                                         .agent = who,
                                                     });
                  if (state.computer.recent_tools.size() > kMaxRecentTools) {
                    state.computer.recent_tools.resize(kMaxRecentTools);
                  }
                  for (auto& a : state.agents) {
                    if (a.id == who) {
                      a.status = AgentOnlineStatus::working;
                      a.current_task = std::format("{} · {}", tb->tool_name, target);
                    }
                  }
                }
                co_return;
              }

              if (ev == hook::Event::tool_after) {
                if (const auto* ta = std::get_if<hook::ToolAfterPayload>(payload.get()); ta != nullptr) {
                  const auto target = summarize_target(ta->tool_name, ta->input_json);
                  const auto dur_ms = static_cast<std::uint32_t>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(ta->duration).count());
                  const auto excerpt =
                      ta->succeeded ? truncate_utf8(ta->output_text, 320U) : truncate_utf8(ta->error_message, 320U);
                  StateWrite lock{*this};
                  const auto who = companion_from_agent_key(ta->who.agent_key, state.lead_companion);
                  auto it = std::ranges::find_if(state.computer.recent_tools, [&](const ToolExecutionEntry& e) {
                    return e.tool_name == ta->tool_name && e.status == "running";
                  });
                  if (it != state.computer.recent_tools.end()) {
                    it->status = ta->succeeded ? "done" : (ta->error_kind == "permission_denied" ? "denied" : "error");
                    it->duration_ms = dur_ms;
                    it->output_excerpt = excerpt;
                  } else {
                    state.computer.recent_tools.insert(state.computer.recent_tools.begin(),
                                                       ToolExecutionEntry{
                                                           .id = make_id(),
                                                           .tool_name = ta->tool_name,
                                                           .target = target,
                                                           .status = ta->succeeded ? "done" : "error",
                                                           .output_excerpt = excerpt,
                                                           .duration_ms = dur_ms,
                                                           .time_label = format_clock_12h(now_ms()),
                                                           .agent = who,
                                                       });
                    if (state.computer.recent_tools.size() > kMaxRecentTools) {
                      state.computer.recent_tools.resize(kMaxRecentTools);
                    }
                  }

                  // Record workspace-modifying tools as live coding threads.
                  if (ta->tool_name == "FileWrite" || ta->tool_name == "ShellExec" || ta->tool_name == "FileEdit") {
                    const float elapsed = std::max(0.1F, static_cast<float>(dur_ms) / 1000.0F);
                    const float split = elapsed * 0.35F;
                    state.coding_threads.insert(
                        state.coding_threads.begin(),
                        CodingThreadView{
                            .id = make_id(),
                            .title = std::format("{}: {}", ta->tool_name, target),
                            .summary = excerpt.empty() ? "Executed in local workspace" : truncate_utf8(excerpt, 96U),
                            .status = ta->succeeded ? CodingThreadStatus::settled : CodingThreadStatus::waiting_on_you,
                            .pr_tag = {},
                            .model_label =
                                format_model_effort_label(state.settings.model_name, state.settings.reasoning_effort),
                            .time_ago = "just now",
                            .assignee = who,
                            .detail_markdown = excerpt,
                            .conversation_id = active_turn_conv_id,
                            .trace_steps =
                                {
                                    ParallelRunStep{
                                        .label = "Evaluating workspace permission rule",
                                        .status = RunStepStatus::done,
                                        .icon = RunStepIcon::shield,
                                        .start_offset_sec = 0.0F,
                                        .done_offset_sec = split,
                                    },
                                    ParallelRunStep{
                                        .label = std::format("{} · {}", ta->tool_name, target),
                                        .status = ta->succeeded ? RunStepStatus::done : RunStepStatus::failed,
                                        .icon =
                                            ta->tool_name == "ShellExec" ? RunStepIcon::terminal : RunStepIcon::file,
                                        .start_offset_sec = split,
                                        .done_offset_sec = elapsed,
                                    },
                                },
                            .elapsed_sec = elapsed,
                        });
                    if (state.coding_threads.size() > 32U) {
                      state.coding_threads.resize(32U);
                    }
                  }
                }
                co_return;
              }

              if (ev == hook::Event::provider_response) {
                if (const auto* pr = std::get_if<hook::ProviderResponsePayload>(payload.get()); pr != nullptr) {
                  const auto ts = now_ms();
                  const std::uint64_t total_in =
                      pr->usage.input_tokens + pr->usage.cache_creation_tokens + pr->usage.cache_read_tokens;
                  const std::uint64_t total_tok = total_in + pr->usage.output_tokens;
                  const double cache_pct =
                      total_in > 0U
                          ? (100.0 * static_cast<double>(pr->usage.cache_read_tokens) / static_cast<double>(total_in))
                          : 0.0;
                  const auto lat_ms = static_cast<std::uint32_t>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(pr->duration).count());
                  const double cost =
                      pr->usage.cost_estimate.value_or((static_cast<double>(pr->usage.input_tokens) * 3.0 +
                                                        static_cast<double>(pr->usage.output_tokens) * 15.0 +
                                                        static_cast<double>(pr->usage.cache_read_tokens) * 0.3) /
                                                       1'000'000.0);

                  StateWrite lock{*this};
                  ++state.computer.total_turns;
                  const auto who = companion_from_agent_key(pr->who.agent_key, state.lead_companion);
                  if (total_tok > 0U) {
                    active_turn_recorded_usage = true;
                    const bool is_coding_turn = !state.subtasks.empty() && state.subtasks.size() > 1U;
                    const std::uint64_t hatched = is_coding_turn ? total_tok / 3U : 0U;
                    const std::uint64_t solid = total_tok - hatched;
                    const double hatched_cost = is_coding_turn ? cost / 3.0 : 0.0;
                    usage_records.push_back(UsageEventRecord{
                        .timestamp_ms = ts,
                        .companion = who,
                        .tokens = solid,
                        .hatched_tokens = hatched,
                        .cost_usd = cost - hatched_cost,
                        .hatched_cost_usd = hatched_cost,
                    });
                    rebuild_usage_locked(ts);

                    if (!active_turn_conv_id.empty() && !active_turn_msg_id.empty()) {
                      auto& msgs = conv_messages[active_turn_conv_id];
                      for (auto& m : msgs) {
                        if (m.id == active_turn_msg_id) {
                          m.ctx_used_tokens = total_tok;
                          m.ctx_limit_tokens = state.settings.context_budget;
                          m.cache_hit_pct = cache_pct;
                          m.latency_ms = lat_ms;
                          break;
                        }
                      }
                      if (state.active_conversation_id == active_turn_conv_id) {
                        state.messages = msgs;
                      }
                    }
                  }
                }
              }
              co_return;
            },
            .decide = {},
            .trusted_local = true,
        },
        {hook::Event::memory_write_after,
         hook::Event::memory_forget,
         hook::Event::tool_before,
         hook::Event::tool_after,
         hook::Event::provider_response});
  }

  async::Awaitable<void> refresh_memory_and_reminders() {
    std::vector<MemoryNoteView> notes;
    if (auto* backend = assembly->longterm_memory_backend(); backend != nullptr) {
      for (const auto& [scope_key, label] : std::array<std::pair<std::string, std::string>, 2>{
               {{std::string{kPersonalScopeKey}, "personal"}, {std::string{kSharedScopeKey}, "shared"}}}) {
        constexpr std::size_t kPage = 20U;
        for (std::size_t offset = 0U; offset < 60U; offset += kPage) {
          auto entries = co_await asio::co_spawn(
              runtime->cpu_executor(),
              backend->list(memory::longterm::IndexRequest{.scope_key = scope_key, .limit = kPage, .offset = offset}),
              asio::use_awaitable);
          if (!entries || entries->empty()) {
            break;
          }
          const bool more = entries->size() > kPage;
          const std::size_t take = std::min(entries->size(), kPage);
          for (std::size_t i = 0; i < take; ++i) {
            auto full =
                co_await asio::co_spawn(runtime->cpu_executor(), backend->get((*entries)[i].key), asio::use_awaitable);
            if (!full || full->shadow) {
              continue;
            }
            notes.push_back(MemoryNoteView{
                .id = full->key.id,
                .scope = label,
                .title = full->title,
                .body = full->body,
            });
          }
          if (!more) {
            break;
          }
        }
      }
    }

    std::vector<ReminderView> rems;
    if (reminders != nullptr) {
      auto listed = co_await asio::co_spawn(runtime->cpu_executor(), reminders->list(), asio::use_awaitable);
      if (listed) {
        for (const auto& r : *listed) {
          rems.push_back(ReminderView{
              .id = r.id,
              .title = r.title,
              .due_at_ms = r.due_at_ms,
              .completed = r.completed,
          });
        }
      }
    }

    std::vector<RoutineView> routines;
    if (personal_pool.has_value()) {
      auto listed = co_await asio::co_spawn(runtime->cpu_executor(), list_routines_db(), asio::use_awaitable);
      if (listed) {
        routines = std::move(*listed);
      }
    }

    StateWrite lock{*this};
    if (!showcase_pinned) {
      state.notes = std::move(notes);
      state.reminders = std::move(rems);
      if (!routines.empty() || state.routines.empty()) {
        state.routines = std::move(routines);
      }
    }
  }
};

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

void AgentBridge::refresh_workspace_files() {
  std::filesystem::path root;
  std::filesystem::path state_dir;
  {
    std::lock_guard lock{impl_->mu};
    root = impl_->state.workspace_path;
    state_dir = impl_->state.state_dir;
  }
  if (root.empty()) {
    return;
  }
  if (!impl_->started || !impl_->runtime) {
    auto scanned = scan_workspace_entries(root);
    auto files = state_dir.empty() ? std::vector<StorageFileInfo>{} : collect_storage_files(state_dir);
    Impl::StateWrite lock{*impl_};
    impl_->state.workspace_files = std::move(scanned);
    if (!files.empty()) {
      impl_->state.settings.storage_files = std::move(files);
    }
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this, root = std::move(root), state_dir = std::move(state_dir)]() -> async::Awaitable<void> {
        auto scanned = co_await asio::co_spawn(
            impl_->runtime->cpu_executor(),
            [root]() -> async::Awaitable<std::vector<WorkspaceFileEntry>> { co_return scan_workspace_entries(root); },
            asio::use_awaitable);
        auto files = state_dir.empty() ? std::vector<StorageFileInfo>{} : collect_storage_files(state_dir);
        Impl::StateWrite lock{*impl_};
        impl_->state.workspace_files = std::move(scanned);
        if (!files.empty()) {
          impl_->state.settings.storage_files = std::move(files);
        }
      },
      asio::detached);
}

std::string AgentBridge::read_workspace_file(std::string_view rel_path) const {
  if (rel_path.empty()) {
    return {};
  }
  std::filesystem::path req_path{rel_path};
  if (req_path.is_absolute()) {
    return "[Access denied: path must be workspace-relative]";
  }
  for (const auto& part : req_path) {
    if (part == "..") {
      return "[Access denied: path traversal is not permitted]";
    }
  }

  std::filesystem::path root;
  {
    std::lock_guard lock{impl_->mu};
    root = impl_->state.workspace_path;
  }
  if (root.empty()) {
    return {};
  }

  std::error_code ec;
  const auto canonical_root = std::filesystem::weakly_canonical(root, ec);
  if (ec) {
    return "[Unable to resolve workspace root]";
  }
  const auto candidate = std::filesystem::weakly_canonical(canonical_root / req_path, ec);
  if (ec || !is_path_within_root(canonical_root, candidate)) {
    return "[Access denied: target escapes workspace boundary]";
  }
  if (!std::filesystem::is_regular_file(candidate, ec) || ec) {
    return "[Not a readable regular file]";
  }

  const auto file_size = std::filesystem::file_size(candidate, ec);
  if (ec) {
    return "[Failed to inspect file size]";
  }

  std::ifstream in{candidate, std::ios::binary};
  if (!in.is_open()) {
    return "[Failed to open file]";
  }

  const std::size_t to_read = static_cast<std::size_t>(std::min<std::uintmax_t>(file_size, kMaxPreviewBytes));
  std::string buf(to_read, '\0');
  if (to_read > 0U) {
    in.read(buf.data(), static_cast<std::streamsize>(to_read));
    buf.resize(static_cast<std::size_t>(in.gcount()));
  }

  const std::size_t probe_len = std::min<std::size_t>(buf.size(), 1024U);
  if (std::string_view{buf.data(), probe_len}.contains('\0')) {
    return std::format("[Binary file · {:.1f} KB — text preview unavailable]", static_cast<double>(file_size) / 1024.0);
  }

  if (file_size > kMaxPreviewBytes) {
    buf.append(
        std::format("\n\n... [truncated at 32 KB · total {:.1f} KB] ...", static_cast<double>(file_size) / 1024.0));
  }
  return buf;
}

void AgentBridge::seed_showcase_state() {
  Impl::StateWrite lock{*impl_};
  impl_->showcase_pinned = true;
  const auto ts = now_ms();
  const std::string cid =
      impl_->state.active_conversation_id.empty() ? "room-desktop" : impl_->state.active_conversation_id;
  impl_->state.active_conversation_id = cid;
  impl_->state.model_name = "claude-opus-4-6";
  impl_->state.settings.model_name = "claude-opus-4-6";
  impl_->state.settings.provider_name = "anthropic-primary";
  impl_->state.settings.reasoning_effort = ReasoningEffort::xhigh;
  impl_->state.settings.context_budget = 1'000'000U;
  impl_->state.settings.config_path = "/home/user/.config/orangutan/config.json";
  impl_->state.settings.route_chain = {"anthropic-primary", "openai-fallback", "local-ollama"};
  impl_->state.settings.profiles = {
      ProviderProfileInfo{
          .name = "anthropic-primary",
          .provider = "anthropic",
          .protocol = "anthropic_messages",
          .model = "claude-opus-4-6",
          .base_url = "https://api.anthropic.com",
          .api_key_env = "ANTHROPIC_API_KEY",
          .api_key_set = true,
          .prompt_cache_enabled = true,
      },
      ProviderProfileInfo{
          .name = "openai-fallback",
          .provider = "openai",
          .protocol = "openai_responses",
          .model = "gpt-5.4",
          .base_url = "https://api.openai.com/v1",
          .api_key_env = "OPENAI_API_KEY",
          .api_key_set = false,
          .prompt_cache_enabled = true,
      },
      ProviderProfileInfo{
          .name = "local-ollama",
          .provider = "ollama",
          .protocol = "openai_chat_completions",
          .model = "qwen3-coder-32b",
          .base_url = "http://127.0.0.1:11434/v1",
          .api_key_env = "",
          .api_key_set = false,
          .prompt_cache_enabled = false,
      },
  };
  impl_->state.settings.permission_rules = {
      PermissionRuleInfo{.verdict = "allow", .tool_pattern = "FileRead", .capability = "read_file", .input_pattern = "*"},
      PermissionRuleInfo{.verdict = "allow", .tool_pattern = "ListDir", .capability = "list_directory", .input_pattern = "*"},
      PermissionRuleInfo{.verdict = "ask", .tool_pattern = "FileWrite", .capability = "write_file", .input_pattern = "*"},
      PermissionRuleInfo{.verdict = "ask", .tool_pattern = "ShellExec", .capability = "spawn_subprocess", .input_pattern = "git *|xmake *"},
      PermissionRuleInfo{.verdict = "deny", .tool_pattern = "ShellExec", .capability = "spawn_subprocess", .input_pattern = "rm -rf *"},
  };
  impl_->state.settings.extra_read_roots = {"/usr/include/vulkan"};
  impl_->state.settings.extra_write_roots = {};
  impl_->state.settings.memory_recall_enabled = true;
  impl_->state.settings.memory_recall_limit = 20;
  impl_->state.settings.storage_files = {
      StorageFileInfo{.label = "Audit Log", .filename = "audit.db", .path = impl_->state.computer.audit_db_path, .size_bytes = 286720U, .exists = true},
      StorageFileInfo{.label = "Sessions", .filename = "sessions.db", .path = impl_->state.computer.sessions_db_path, .size_bytes = 1482752U, .exists = true},
      StorageFileInfo{.label = "Long-Term Memory", .filename = "memory.db", .path = impl_->state.computer.memory_db_path, .size_bytes = 94208U, .exists = true},
      StorageFileInfo{.label = "Personal & Routines", .filename = "personal.db", .path = impl_->state.computer.personal_db_path, .size_bytes = 65536U, .exists = true},
      StorageFileInfo{.label = "Desktop Preferences", .filename = "desktop-preferences.json", .path = impl_->state.state_dir + "/desktop-preferences.json", .size_bytes = 412U, .exists = true},
  };

  // 1. Multi-agent Conversations: Pinned Rooms, Employee DMs, and Channels
  impl_->state.conversations = {
      ConversationSummary{
          .id = cid,
          .title = "Orangutan Desktop",
          .kind = ConversationKind::pinned,
          .subtitle = "4 members",
          .avatar_companion = CompanionId::oran,
          .preview_text = "Fern: Vulkan SDF shaders & GFM tables landed",
          .time_label = "03:47 PM",
          .unread_count = 0U,
          .members = {CompanionId::oran, CompanionId::scout, CompanionId::fern, CompanionId::pebble},
          .pinned = true,
      },
      ConversationSummary{
          .id = "room-release",
          .title = "v2.0 Release Room",
          .kind = ConversationKind::pinned,
          .subtitle = "6 members",
          .avatar_companion = CompanionId::pip,
          .preview_text = "Pip: 16/16 C++26 test suites green · tag ready",
          .time_label = "Fri",
          .unread_count = 0U,
          .members = {CompanionId::oran,
                      CompanionId::scout,
                      CompanionId::moss,
                      CompanionId::fern,
                      CompanionId::pebble,
                      CompanionId::pip},
          .pinned = true,
      },
      ConversationSummary{
          .id = "dm-oran",
          .title = "Oran · 小橙",
          .kind = ConversationKind::employee_dm,
          .subtitle = "Lead Architect & Orchestrator",
          .avatar_companion = CompanionId::oran,
          .preview_text = "Oran: 已拆解 4 条并行子任务推进中",
          .time_label = "03:47 PM",
          .unread_count = 0U,
          .members = {CompanionId::oran},
      },
      ConversationSummary{
          .id = "dm-fern",
          .title = "Fern · 小蕨",
          .kind = ConversationKind::employee_dm,
          .subtitle = "C++26 & Vulkan Implementation",
          .avatar_companion = CompanionId::fern,
          .preview_text = "Fern: 两个 PR 就绪：hatched SDF 与流式 Markdown",
          .time_label = "03:23 AM",
          .unread_count = 0U,
          .members = {CompanionId::fern},
      },
      ConversationSummary{
          .id = "dm-scout",
          .title = "Scout · 阿探",
          .kind = ConversationKind::employee_dm,
          .subtitle = "Codebase Researcher & Profiler",
          .avatar_companion = CompanionId::scout,
          .preview_text = "Scout: Vulkan validation 0 errors · cache 99.7%",
          .time_label = "09:13 AM",
          .unread_count = 2U,
          .members = {CompanionId::scout},
      },
      ConversationSummary{
          .id = "dm-moss",
          .title = "Moss · 小苔",
          .kind = ConversationKind::employee_dm,
          .subtitle = "Memory & Handbook Curator",
          .avatar_companion = CompanionId::moss,
          .preview_text = "Moss: SQLite FTS5 已沉淀 6 条团队长期约定",
          .time_label = "Fri",
          .unread_count = 0U,
          .members = {CompanionId::moss},
      },
      ConversationSummary{
          .id = "dm-pebble",
          .title = "Pebble · 石墩",
          .kind = ConversationKind::employee_dm,
          .subtitle = "Security & Approval Guardian",
          .avatar_companion = CompanionId::pebble,
          .preview_text = "Pebble: 等待你确认写入 RELEASE_CHECKLIST.md",
          .time_label = "Thu",
          .unread_count = 1U,
          .members = {CompanionId::pebble},
      },
      ConversationSummary{
          .id = "dm-pip",
          .title = "Pip · 啾啾",
          .kind = ConversationKind::employee_dm,
          .subtitle = "Routines & Release Cadence",
          .avatar_companion = CompanionId::pip,
          .preview_text = "Pip: 每晚 CI 汇总与 PR 合并触发器已开启",
          .time_label = "Sun",
          .unread_count = 0U,
          .members = {CompanionId::pip},
      },
      ConversationSummary{
          .id = "ch-ci-ops",
          .title = "#ci-credit-keeper",
          .kind = ConversationKind::channel,
          .subtitle = "2 members",
          .avatar_companion = CompanionId::scout,
          .preview_text = "Scout: CI 重复任务削减 40%，月省约 $70",
          .time_label = "Dec 10",
          .unread_count = 0U,
          .members = {CompanionId::scout, CompanionId::pip},
      },
      ConversationSummary{
          .id = "ch-vk-perf",
          .title = "#vulkan-rendering",
          .kind = ConversationKind::channel,
          .subtitle = "3 members",
          .avatar_companion = CompanionId::fern,
          .preview_text = "Fern: SSBO 65536 实例压测帧耗时 1.4ms",
          .time_label = "Dec 9",
          .unread_count = 0U,
          .members = {CompanionId::oran, CompanionId::fern, CompanionId::scout},
      },
  };

  // Pending Pebble approval gate is initialized first so the inline parallel run branch stays synced.
  impl_->state.pending_approval = PendingApprovalView{
      .id = "appr-demo",
      .action_name = "FileWrite",
      .target = "RELEASE_CHECKLIST.md",
      .reason = "小蕨请求将整理好的发布清单写入当前工作区",
  };
  impl_->state.waiting_agent_banner = "Pebble is waiting for an answer";

  // 2. Active Conversation Timeline (Rich Markdown, Quotes, Telemetry, Agenda Turn, Peer Exchange,
  //    Routine Trigger, and Live Parallel Run Tree)
  ParallelRunView showcase_run = make_showcase_parallel_run(impl_->state.pending_approval);
  const std::string showcase_run_phase = showcase_run.phase;
  const std::string showcase_run_title = showcase_run.title;
  const std::uint64_t showcase_run_tokens = showcase_run.total_tokens;
  const auto showcase_run_latency_ms = static_cast<std::uint32_t>(showcase_run.total_elapsed_sec * 1000.0F);
  const auto showcase_run_branches = static_cast<std::uint32_t>(showcase_run.branches.size());

  std::vector<ChatMessage> desktop_timeline{
      ChatMessage{
          .id = "m-agenda-1",
          .is_user = false,
          .speaker = CompanionId::scout,
          .text =
              "Audited 15 C++26 runtime libraries, Vulkan SDF shader validation, and prompt-cache prefix stability.",
          .streaming = false,
          .kind = ChatItemKind::agenda_turn,
          .timestamp_label = "11:32 PM",
          .date_group = "Yesterday",
          .ctx_used_tokens = 311100U,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 99.2,
          .latency_ms = 1180U,
          .tool_name = "WorkspaceAudit",
          .tool_summary = "16/16 suites green · 0 validation warnings · 68 MB RSS",
          .turns_count = 1U,
          .status = "done",
      },
      ChatMessage{
          .id = "m-peer-1",
          .is_user = false,
          .speaker = CompanionId::oran,
          .text = "Exchanged 3 messages with Scout on hatched coding-thread metrics and SSBO headroom.",
          .streaming = false,
          .kind = ChatItemKind::peer_exchange,
          .timestamp_label = "10:58 PM",
          .peer_from = CompanionId::oran,
          .peer_to = CompanionId::scout,
          .time_range = "10:57 - 10:58 PM",
          .exchange_entries =
              {
                  PeerExchangeEntry{
                      .from = CompanionId::oran,
                      .to = CompanionId::scout,
                      .timestamp_label = "10:57 PM",
                      .text = "Before we merge the Usage chart, verify whether hatched coding-thread bars blow past "
                              "the 16k UiInstance SSBO cap on 84 stacked buckets.",
                      .original_text = "合并 Usage 图表前，先核实 84 根堆叠斜纹柱会不会撞到 16k UiInstance 上限。",
                  },
                  PeerExchangeEntry{
                      .from = CompanionId::scout,
                      .to = CompanionId::oran,
                      .timestamp_label = "10:58 PM",
                      .text = "Measured worst case: 84 buckets × 6 agents × 2 layers + sparklines + markdown = 9,420 "
                              "instances. Dynamic SSBO growth to 65,536 keeps 6.9× headroom at 1.4ms frame time.",
                      .original_text = "最坏情况 9,420 个实例；动态扩容至 65,536 后留有 6.9 倍余量，单帧 1.4ms。",
                  },
                  PeerExchangeEntry{
                      .from = CompanionId::oran,
                      .to = CompanionId::scout,
                      .timestamp_label = "10:58 PM",
                      .text = "Great. Pin the prompt-cache breakpoint above the tool catalogue too so cache hit stays "
                              "≥ 99% across coding sub-threads.",
                      .original_text = "好，把 prompt-cache 断点也钉在工具表上方，确保命中率保持在 99% 以上。",
                  },
              },
          .turns_count = 3U,
          .status = "done",
      },
      ChatMessage{
          .id = "m-routine-1",
          .is_user = false,
          .speaker = CompanionId::pip,
          .text = "Vulkan shader build & validation check passed twice with zero warnings.",
          .streaming = false,
          .kind = ChatItemKind::routine_trigger,
          .timestamp_label = "11:30 AM",
          .date_group = "Today",
          .time_range = "09:00 - 11:30 AM",
          .tool_name = "Vulkan build & validation check",
          .tool_summary = "xmake build -j4 orangutan-desktop · VK_LAYER_KHRONOS_validation clean",
          .turns_count = 2U,
          .status = "done",
      },
      ChatMessage{
          .id = "m-user-1",
          .is_user = true,
          .speaker = CompanionId::oran,
          .text = "帮我推进 Orangutan 原生桌面端 v2.0：补齐流式 Markdown（代码块 + 表格 + 引用）、多智能体 Token Usage "
                  "斜纹堆叠图，以及右侧 Coding / Routines 检视器。",
          .streaming = false,
          .kind = ChatItemKind::message,
          .timestamp_label = "03:21 PM",
          .reply_count = 1U,
      },
      ChatMessage{
          .id = "m-fern-1",
          .is_user = false,
          .speaker = CompanionId::fern,
          .text = "### Native Desktop v2.0 — Two PRs Ready\n\n"
                  "Done! We split the milestone across **4 parallel threads** and published preview artifacts at "
                  "https://orangutan.local/artifacts/vk-desktop-v2 for review:\n\n"
                  "- **Vulkan SDF & Typography**: Upgraded `FontAtlas` with *regular/medium/bold/italic/mono* + CJK "
                  "fallback, STIX Two Math OpenType `MATH`, and true cap-height optical centering.\n"
                  "- **Markdown & Math Core**: Added streaming-safe GFM AST parsing (tables, task lists, "
                  "syntax-highlighted fences, inline $e^{i\\pi}+1=0$ & display LaTeX) and UTF-8 `TextEditor`.\n"
                  "- **Runtime Telemetry**: Hooked live `provider_response` and `tool_after` events directly into "
                  "`TokenUsageSnapshot`.\n\n"
                  "$$\n"
                  "\\mathcal{L}(\\theta) = \\frac{1}{N} \\sum_{i=1}^{N} \\left( \\hat{y}_i - y_i \\right)^2 + "
                  "\\lambda \\| \\vec{\\theta} \\|_2^2, \\quad "
                  "\\mathbf{H} = \\begin{pmatrix} \\alpha & \\beta \\\\ \\gamma & \\delta \\end{pmatrix} \\tag{1}\n"
                  "$$\n\n"
                  "```mermaid\n"
                  "flowchart LR\n"
                  "  subgraph pipeline[\"Render Pipeline\"]\n"
                  "    md([Markdown AST]) --> chk{Math / Mermaid?}\n"
                  "    chk -->|Yes| eng[Native Engine]\n"
                  "    chk -->|No| txt[HarfBuzz Layout]\n"
                  "  end\n"
                  "  eng & txt ==> gpu[(Vulkan SDF)]\n"
                  "  gpu -. cache .-> md\n"
                  "```\n\n"
                  "```mermaid\n"
                  "stateDiagram-v2\n"
                  "  direction LR\n"
                  "  [*] --> Idle\n"
                  "  state \"Active Turn\" as Active {\n"
                  "    [*] --> Streaming\n"
                  "    Streaming --> ToolWait : tool_call\n"
                  "    ToolWait --> Streaming : result\n"
                  "  }\n"
                  "  Idle --> Active : submit\n"
                  "  Idle : FIFO low-power\n"
                  "  Active --> [*] : done\n"
                  "```\n\n"
                  "```cpp\n"
                  "auto series = bridge.snapshot().usage.series(UsageRange::d7);\n"
                  "std::ranges::sort(series.agents, std::ranges::greater{}, &AgentUsageSummary::total_tokens);\n"
                  "if (auto preview = bridge.read_workspace_file(\"apps/desktop-vk/desktop_model.hpp\"); "
                  "!preview.empty()) {\n"
                  "  render_code_inspector(preview);\n"
                  "}\n"
                  "```\n\n"
                  "| Component | Frame Budget | Memory | Status |\n"
                  "| :--- | :--- | :--- | ---: |\n"
                  "| SDF UI + Hatched Bars | 0.9ms | 2.4MB | Ready |\n"
                  "| HarfBuzz + Inter `tnum` | 0.3ms | 1.3MB | Ready |\n"
                  "| 2D SDF Mascots (×6) | 0.5ms | 0.2MB | Verified |\n\n"
                  "> [!TIP]\n"
                  "> Select any Markdown text across messages, files, or tables and press `Ctrl+C` to copy clean text[^1].\n\n"
                  "[^1]: Table selections preserve tab-separated columns for direct spreadsheet paste.\n",
          .streaming = false,
          .kind = ChatItemKind::message,
          .timestamp_label = "03:22 PM",
          .quoted_sender = "You",
          .quoted_text = "补齐流式 Markdown（代码块 + 表格 + 引用）、多智能体 Token Usage 斜纹堆叠图，以及右侧检视器。",
          .ctx_used_tokens = 457200U,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 99.7,
          .latency_ms = 1420U,
          .reactions =
              {
                  MessageReaction{.key = "thumbs_up", .count = 2U, .user_reacted = true},
                  MessageReaction{.key = "heart", .count = 1U, .user_reacted = false},
                  MessageReaction{.key = "sparkles", .count = 1U, .user_reacted = false},
              },
      },
      ChatMessage{
          .id = "m-user-2",
          .is_user = true,
          .speaker = CompanionId::oran,
          .text = "很干净！把 `RELEASE_CHECKLIST.md` 写进工作区之前让石墩弹一次确认，顺便把 PR "
                  "合并后的自动化触发器也持久化到本地 SQLite。",
          .streaming = false,
          .kind = ChatItemKind::message,
          .timestamp_label = "03:46 PM",
          .date_group = "24 min later",
          .reply_count = 1U,
      },
      ChatMessage{
          .id = "m-oran-2",
          .is_user = false,
          .speaker = CompanionId::oran,
          .text = "收到！**全部按你的偏好落地**：\n\n"
                  "1. `desktop_routines` 已接入 `personal.db`，右侧 **Routines** 开关会实时落盘保存。\n"
                  "2. 小苔 (Moss) 已将「先给结论、保持轻量清晰」更新至本机 FTS5 Handbook，检索复杂度 $\\mathcal{O}(\\log N)$。\n"
                  "3. 石墩 (Pebble) 已在下方挂起 `FileWrite(RELEASE_CHECKLIST.md)` 的确认门禁，预算缩放按分段函数执行：\n\n"
                  "$$w(t) = \\begin{cases} \\dfrac{1}{\\sqrt{2\\pi}\\,\\sigma} e^{-t^2 / 2\\sigma^2}, & t \\ge 0 \\\\ 0, & t < 0 \\end{cases} \\tag{2}$$\n\n"
                  "```mermaid\n"
                  "sequenceDiagram\n"
                  "  actor U as You\n"
                  "  participant O as Oran\n"
                  "  participant P as Pebble\n"
                  "  U->>+O: Write RELEASE_CHECKLIST.md\n"
                  "  O->>P: Request FileWrite gate\n"
                  "  alt Approved\n"
                  "    P-->>O: Allow & audit\n"
                  "    O-->>-U: Saved + SQLite trigger\n"
                  "  else Denied\n"
                  "    P--xO: Block write\n"
                  "  end\n"
                  "```",
          .streaming = false,
          .kind = ChatItemKind::message,
          .timestamp_label = "03:47 PM",
          .quoted_sender = "You",
          .quoted_text = "把 RELEASE_CHECKLIST.md 写进工作区之前让石墩弹一次确认，顺便把触发器持久化到本地 SQLite。",
          .ctx_used_tokens = 482900U,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 99.5,
          .latency_ms = 940U,
          .reactions = {MessageReaction{.key = "thumbs_up", .count = 1U, .user_reacted = false}},
      },
      ChatMessage{
          .id = "m-parallel-1",
          .is_user = false,
          .speaker = CompanionId::oran,
          .text = "Desktop v2.0 is ready to ship.",
          .streaming = false,
          .kind = ChatItemKind::parallel_run,
          .timestamp_label = "03:47 PM",
          .ctx_used_tokens = showcase_run_tokens,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 99.6,
          .latency_ms = showcase_run_latency_ms,
          .tool_name = showcase_run_title,
          .tool_summary = "3 parallel branches · 9 sources · 17.6k tokens",
          .turns_count = showcase_run_branches,
          .status = showcase_run_phase,
          .parallel_run = std::move(showcase_run),
      },
  };

  impl_->state.messages = desktop_timeline;
  impl_->conv_messages[cid] = std::move(desktop_timeline);

  // Additional rich channel threads so switching rooms in sidebar feels alive!
  impl_->conv_messages["ch-ci-ops"] = {
      ChatMessage{
          .id = "ci-1",
          .is_user = false,
          .speaker = CompanionId::scout,
          .text = "Scanned 7 days of CI workflow runs and build cache hit ratios.",
          .kind = ChatItemKind::agenda_turn,
          .timestamp_label = "11:32 PM",
          .date_group = "Wed, Dec 9",
          .ctx_used_tokens = 311100U,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 99.2,
          .turns_count = 1U,
          .status = "done",
      },
      ChatMessage{
          .id = "ci-2",
          .is_user = false,
          .speaker = CompanionId::pip,
          .text = "Hourly CI cost check completed.",
          .kind = ChatItemKind::routine_trigger,
          .timestamp_label = "03:00 AM",
          .date_group = "Thu, Dec 10",
          .time_range = "12:00 - 3:00 AM",
          .tool_name = "CI Spend Audit",
          .turns_count = 2U,
          .status = "done",
      },
      ChatMessage{
          .id = "ci-3",
          .is_user = false,
          .speaker = CompanionId::scout,
          .text = "Daily CI cost summary after deduplicating duplicate merge jobs:\n\n"
                  "- Daily spend held steady at **$11.09** (vs $10.49 baseline) despite **2× commit volume**.\n"
                  "- Average minutes per workflow run dropped from **32 min → 19 min (-40%)**.\n"
                  "- Remaining item: `main` merge commits re-run tests that already passed on PR (22 runs today). "
                  "Ready to trim on your go-ahead.",
          .timestamp_label = "03:07 AM",
          .ctx_used_tokens = 328400U,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 99.4,
          .latency_ms = 860U,
          .reactions = {MessageReaction{.key = "thumbs_up", .count = 2U, .user_reacted = true}},
      },
  };

  impl_->conv_messages["room-release"] = {
      ChatMessage{
          .id = "rel-1",
          .is_user = false,
          .speaker = CompanionId::pip,
          .text = "All 16 C++26 test suites and `orangutan-desktop --validate` passed. Tag `v2.0.0` is staged "
                  "pending release checklist sign-off.",
          .timestamp_label = "02:15 PM",
          .date_group = "Today",
          .ctx_used_tokens = 194500U,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 98.9,
      },
  };

  for (const auto cid_emp : kAllCompanions) {
    const auto& p = companion_profile(cid_emp);
    impl_->conv_messages[std::format("dm-{}", p.key)] = {
        ChatMessage{
            .id = std::format("dm-msg-{}", p.key),
            .is_user = false,
            .speaker = cid_emp,
            .text = std::format("{} — {}", p.greeting, p.task_focus),
            .timestamp_label = "09:15 AM",
            .date_group = "Today",
            .ctx_used_tokens = 96400U,
            .ctx_limit_tokens = 1'000'000U,
            .cache_hit_pct = 98.6,
        },
    };
  }

  // 3. Parallel Sub-Tasks & Pebble Approval Gate
  impl_->state.subtasks = {
      SubTaskCard{.id = "st1",
                  .assignee = CompanionId::scout,
                  .title = "核查仓库与测试状态",
                  .status = "done",
                  .detail = "16/16 核心测试通过 · 0 警告"},
      SubTaskCard{.id = "st2",
                  .assignee = CompanionId::fern,
                  .title = "起草 v2.0 发布清单",
                  .status = "running",
                  .detail = "等待写入工作区确认"},
      SubTaskCard{.id = "st3",
                  .assignee = CompanionId::moss,
                  .title = "沉淀中文结论偏好",
                  .status = "done",
                  .detail = "已写入本地 SQLite FTS5"},
      SubTaskCard{.id = "st4",
                  .assignee = CompanionId::pip,
                  .title = "安排 20:00 复查与触发器",
                  .status = "done",
                  .detail = "已加入提醒与 Routines"},
  };

  // 4. Coding Threads (Waiting on you + Running + Settled — matching Cumora Screenshots 0 & 1)
  impl_->state.coding_threads = {
      CodingThreadView{
          .id = "ct-36",
          .title = "desktop-vk: diagonal hatched SDF shader for coding threads",
          .summary = "Stripe AA tuning in light/dark · 0 Vulkan errors",
          .status = CodingThreadStatus::waiting_on_you,
          .pr_tag = "#36",
          .model_label = "claude-opus-4-6 · xhigh",
          .time_ago = "2 hours ago",
          .assignee = CompanionId::fern,
          .detail_markdown =
              "Added an analytical diagonal hatch mode directly inside `ui.frag` by reusing the existing "
              "`params.xy` packing, keeping `UiInstance` locked at **112 bytes** (`std430` aligned) with zero "
              "extra draw calls or pipeline permutations.\n\n"
              "### Verification\n\n"
              "- [x] Analytical `fwidth`-based stripe anti-aliasing verified in Light & Dark themes\n"
              "- [x] `static_assert(sizeof(UiInstance) == 112)` holds across GCC 16.1 & SPIR-V shaders\n"
              "- [x] Offscreen 1440×900 capture clean under `VK_LAYER_KHRONOS_validation` (0 warnings)\n"
              "- [ ] Final visual sign-off on high-DPI 2x scaling before merging to `main`\n\n"
              "```glsl\n"
              "float phase = fract((local_pos.x + local_pos.y) / stripe_spacing);\n"
              "float aa = max(fwidth(phase), 0.02);\n"
              "float band = smoothstep(ratio - aa, ratio + aa, phase);\n"
              "base_col = mix(stripe_col, base_col, band);\n"
              "```",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-221",
          .title = "agent-runtime: wire provider_response cache metrics & routines DB",
          .summary = "Persists desktop_routines in personal.db · live ctx/cache",
          .status = CodingThreadStatus::waiting_on_you,
          .pr_tag = "#221",
          .model_label = "claude-sonnet-4-6 · high",
          .time_ago = "5 hours ago",
          .assignee = CompanionId::oran,
          .detail_markdown =
              "Connected `provider_response`, `tool_before`, and `tool_after` hook sinks directly to "
              "`AgentBridge` so live context usage, prompt-cache hit ratios, and cost telemetry update on every "
              "turn. Automated routines now migrate and persist cleanly inside `personal.db`.\n\n"
              "### Verification\n\n"
              "- [x] `desktop_routines` WAL migration runs idempotently on `cpu_executor()`\n"
              "- [x] Toggle & delete mutations commit transactionally via `oran-storage` `Result<T>`\n"
              "- [x] Prompt-cache hit rate tracked accurately across multi-turn coding threads\n"
              "- [ ] Confirm `FileWrite(RELEASE_CHECKLIST.md)` approval gate before release tag\n\n"
              "```cpp\n"
              "auto writer = co_await personal_pool->acquire_writer();\n"
              "auto tx = storage::Transaction::begin(writer->connection());\n"
              "co_await upsert_routine_locked(writer->statement_cache(), item);\n"
              "co_return tx->commit();\n"
              "```",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-228",
          .title = "md-ast: streaming unclosed code fences & GFM table alignment",
          .summary = "Running fuzz pass over 480 edge-case transcripts",
          .status = CodingThreadStatus::running,
          .pr_tag = "#228",
          .model_label = "claude-sonnet-4-6 · high",
          .time_ago = "12 min ago",
          .assignee = CompanionId::scout,
          .detail_markdown =
              "Hardened incremental streaming Markdown parsing so partially-arrived code fences, CJK word "
              "boundaries, and multi-column GFM tables never flicker or drop characters mid-token.\n\n"
              "### Verification\n\n"
              "- [x] Unclosed triple-backtick blocks render with live syntax highlighting while streaming\n"
              "- [x] GFM left/center/right column alignment parsed with zero regex allocations\n"
              "- [x] UTF-8 boundary tests green for mixed CJK + inline code spans\n"
              "- [ ] Complete 480-transcript fuzz sweep under ASan + UBSan\n\n"
              "```cpp\n"
              "auto doc = md::parse(stream_buffer);\n"
              "if (!doc.blocks.empty() && doc.blocks.back().is<md::CodeBlock>()) {\n"
              "  render_streaming_fence(*doc.blocks.back().as<md::CodeBlock>());\n"
              "}\n"
              "```",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-219",
          .title = "vk-renderer: dynamic SSBO growth up to 65,536 instances",
          .summary = "Zero frame drops on dense analytics + long timelines",
          .status = CodingThreadStatus::settled,
          .pr_tag = "#219",
          .model_label = "claude-opus-4-6 · xhigh",
          .time_ago = "16 hours ago",
          .assignee = CompanionId::fern,
          .detail_markdown =
              "Replaced the fixed 16k `UiInstance` storage buffer with geometric power-of-two growth up to "
              "**65,536 instances** per frame, deferred-destroying retired buffers after in-flight fence "
              "completion so dense 84-bucket stacked charts stay locked at **1.4 ms**.\n\n"
              "### Verification\n\n"
              "- [x] Stress-tested 84 stacked buckets × 6 agents × 2 layers + full Markdown timeline\n"
              "- [x] Descriptor set rebinds cleanly with zero validation hazards across swapchain resize\n"
              "- [x] Frame budget stays under 1.5 ms on RTX 3050 (6.9× instance headroom)\n\n"
              "```cpp\n"
              "const auto needed = std::bit_ceil(std::max<std::size_t>(count, kMinInstances));\n"
              "if (needed > capacity_ && needed <= kMaxInstances) {\n"
              "  grow_instance_ssbo(frame_slot, needed);\n"
              "}\n"
              "```",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-217",
          .title = "font-atlas: multi-style FreeType2 + Fontconfig CJK fallback",
          .summary = "Regular/Medium/Bold/Italic/Mono with cap-height centering",
          .status = CodingThreadStatus::settled,
          .pr_tag = "#217",
          .model_label = "claude-sonnet-4-6 · high",
          .time_ago = "18 hours ago",
          .assignee = CompanionId::fern,
          .detail_markdown =
              "Unified FreeType2 rasterization across all 7 `FontStyle` slots with automatic Fontconfig CJK "
              "fallback and exact cap-height optical centering helpers (`draw_text_centered_y`).",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-214",
          .title = "text-editor: UTF-8 multi-line cursor, selection & 128-step undo",
          .summary = "Never splits CJK codepoints; full IME composition support",
          .status = CodingThreadStatus::settled,
          .pr_tag = "#214",
          .model_label = "claude-sonnet-4-6 · high",
          .time_ago = "19 hours ago",
          .assignee = CompanionId::oran,
          .detail_markdown =
              "Implemented pure value-based UTF-8 editing with word-wise navigation, mouse drag selection, "
              "128-step undo/redo snapshots, and live SDL3 IME pre-edit underlines.",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-210",
          .title = "ci: deduplicate lint/build/test matrix on merge commits",
          .summary = "Cut average run duration from 32m to 19m (-40%)",
          .status = CodingThreadStatus::settled,
          .pr_tag = "#210",
          .model_label = "claude-opus-4-6 · xhigh",
          .time_ago = "yesterday",
          .assignee = CompanionId::scout,
          .detail_markdown =
              "Eliminated redundant re-runs between merge-queue checks and post-merge pushes, cutting median "
              "CI wall time by 40% while keeping every sanitizer and contract gate intact.",
          .conversation_id = "ch-ci-ops",
      },
      CodingThreadView{
          .id = "ct-206",
          .title = "memory: SQLite FTS5 recall scoring & shadow filtering",
          .summary = "Cross-session handbook recall stays under 4ms p99",
          .status = CodingThreadStatus::settled,
          .pr_tag = "#206",
          .model_label = "claude-sonnet-4-6 · medium",
          .time_ago = "yesterday",
          .assignee = CompanionId::moss,
          .detail_markdown =
              "Tuned BM25 + bilingual CJK trigram matching in `memory.db` and filtered stale shadow entries "
              "before context assembly so handbook retrieval stays deterministic and fast.",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-201",
          .title = "provider: stable prompt-cache breakpoint pinning (99.7% hit)",
          .summary = "Eliminates cache invalidation on dynamic reminder updates",
          .status = CodingThreadStatus::settled,
          .pr_tag = "#201",
          .model_label = "claude-opus-4-6 · xhigh",
          .time_ago = "2 days ago",
          .assignee = CompanionId::oran,
          .detail_markdown =
              "Pinned the immutable system prompt and tool schema prefix above dynamic session reminders, "
              "lifting multi-turn cache hit rate from 81% to **99.7%** across agent loops.",
          .conversation_id = cid,
      },
      CodingThreadView{
          .id = "ct-198",
          .title = "permission: signed approval replay window & TTL enforcement",
          .summary = "Verified zero bypass paths across delegated sub-agents",
          .status = CodingThreadStatus::settled,
          .pr_tag = "#198",
          .model_label = "claude-opus-4-6 · xhigh",
          .time_ago = "3 days ago",
          .assignee = CompanionId::pebble,
          .detail_markdown =
              "Enforced single-use approval tokens with strict TTL expiry across both lead and delegated "
              "child agents so external file writes and shell commands cannot outlive user consent.",
          .conversation_id = cid,
      },
  };
  apply_showcase_coding_thread_traces(impl_->state.coding_threads);

  // 5. Routines & Automated Triggers (matching Cumora Screenshot 4)
  impl_->state.routines = {
      RoutineView{
          .id = "rt-1",
          .title = "desktop-vk main merge → Validate & PNG snapshot",
          .trigger_desc = "When a pull request merges · orangutan/desktop",
          .schedule_label = "On PR merge",
          .enabled = true,
          .icon_kind = RoutineIconKind::git_branch,
          .last_run_label = "2h ago",
          .conversation_id = cid,
      },
      RoutineView{
          .id = "rt-2",
          .title = "Nightly C++26 CI & sanitizer regression sweep",
          .trigger_desc = "Every night at 02:00 · orangutan/core",
          .schedule_label = "Daily 02:00",
          .enabled = true,
          .icon_kind = RoutineIconKind::clock,
          .last_run_label = "10h ago",
          .conversation_id = "ch-ci-ops",
      },
      RoutineView{
          .id = "rt-3",
          .title = "FTS5 Handbook digest & preference sync",
          .trigger_desc = "Every Sunday 09:00 · workspace/docs",
          .schedule_label = "Weekly Sun",
          .enabled = true,
          .icon_kind = RoutineIconKind::sparkles,
          .last_run_label = "2d ago",
          .conversation_id = cid,
      },
      RoutineView{
          .id = "rt-4",
          .title = "Token budget & CI credit anomaly guard",
          .trigger_desc = "When hourly spend exceeds $5.00 · all agents",
          .schedule_label = "Spend alert",
          .enabled = false,
          .icon_kind = RoutineIconKind::terminal,
          .last_run_label = "4d ago",
          .conversation_id = "ch-ci-ops",
      },
  };

  // 6. Handbook Notes (FTS5) & Reminders
  impl_->state.notes = {
      MemoryNoteView{
          .id = "n1",
          .scope = "personal",
          .title = "回复风格偏好",
          .body = "优先用中文先给结论，关键数字和代码差异紧跟其后，保持直接清爽、避免废话。",
      },
      MemoryNoteView{
          .id = "n2",
          .scope = "shared",
          .title = "Orangutan 原生桌面端视觉原则",
          .body = "纯白画布 + 微冷灰导航与检视栏 + 克制靛蓝主色 + FreeType 大写高度光学居中 + 零重阴影堆砌。",
      },
      MemoryNoteView{
          .id = "n3",
          .scope = "shared",
          .title = "小队按任务而非按工具分工",
          .body = "复杂目标拆分为并行子任务交由 Oran/Scout/Fern/Moss/Pebble/Pip 协作，高危写入统一由石墩把关。",
      },
      MemoryNoteView{
          .id = "n4",
          .scope = "personal",
          .title = "C++26 工程红线",
          .body = "仅使用 std::expected / std::print / std::ranges / Asio 协程；禁止 std::thread 与裸 malloc。",
      },
  };
  impl_->state.reminders = {
      ReminderView{.id = "r1",
                   .title = "今晚 20:00 复查 v2.0 发布检查清单",
                   .due_at_ms = ts + 3600000LL,
                   .completed = false},
      ReminderView{.id = "r2",
                   .title = "和石墩一起复核权限默认策略与 TTL",
                   .due_at_ms = ts + 7200000LL,
                   .completed = false},
      ReminderView{.id = "r3",
                   .title = "确认 16 个 C++26 单元测试与 Vulkan 校验全绿",
                   .due_at_ms = ts - 1800000LL,
                   .completed = true},
  };

  // 7. Token Usage & Cost Analytics (24h, 7d, 30d with hatched coding threads) + synced AgentMemberState
  impl_->usage_records = generate_showcase_usage_events(ts);
  impl_->state.agents = default_agent_members({});
  for (auto& a : impl_->state.agents) {
    if (a.id == CompanionId::fern) {
      a.status = AgentOnlineStatus::working;
      a.current_task = "Implementing Vulkan SDF hatched bars (#36)";
    } else if (a.id == CompanionId::pebble) {
      a.status = AgentOnlineStatus::waiting;
      a.current_task = "Waiting approval: FileWrite(RELEASE_CHECKLIST.md)";
    } else if (a.id == CompanionId::oran) {
      a.current_task = "Coordinating Desktop v2.0 release";
    } else if (a.id == CompanionId::scout) {
      a.current_task = "Auditing prompt cache (99.7%) & CI spend";
    }
  }
  impl_->rebuild_usage_locked(ts);

  // 8. Computer Telemetry (Recent Tool Executions) & Live Workspace Files
  impl_->state.computer.total_tool_calls = 48U;
  impl_->state.computer.total_turns = 126U;
  impl_->state.computer.recent_tools = {
      ToolExecutionEntry{
          .id = "tl-1",
          .tool_name = "ShellExec",
          .target = "xmake build -j4 orangutan-desktop",
          .status = "done",
          .output_excerpt = "[100%]: build ok, spent 2.81s · 0 warnings",
          .duration_ms = 2810U,
          .time_label = "03:45 PM",
          .agent = CompanionId::fern,
      },
      ToolExecutionEntry{
          .id = "tl-2",
          .tool_name = "FileWrite",
          .target = "RELEASE_CHECKLIST.md",
          .status = "running",
          .output_excerpt = "Waiting for Pebble approval gate…",
          .duration_ms = 0U,
          .time_label = "03:46 PM",
          .agent = CompanionId::pebble,
      },
      ToolExecutionEntry{
          .id = "tl-3",
          .tool_name = "MemoryRemember",
          .target = "personal:owner / 回复风格偏好",
          .status = "done",
          .output_excerpt = "Upserted into memory.db (FTS5 indexed in 1.2ms)",
          .duration_ms = 4U,
          .time_label = "03:22 PM",
          .agent = CompanionId::moss,
      },
      ToolExecutionEntry{
          .id = "tl-4",
          .tool_name = "ShellExec",
          .target = "xmake test -j4",
          .status = "done",
          .output_excerpt = "16/16 test targets passed (100%)",
          .duration_ms = 4120U,
          .time_label = "03:19 PM",
          .agent = CompanionId::scout,
      },
  };

  if (impl_->state.workspace_files.empty() && !impl_->state.workspace_path.empty()) {
    impl_->state.workspace_files = scan_workspace_entries(impl_->state.workspace_path);
  }

  impl_->state.active_mood = CompanionMood::guarding;
  impl_->state.status_line = "小队并行推进中 · 等待确认写入";
}

void AgentBridge::apply_showcase_stream_cut(float fraction) {
  const float clamped = std::clamp(fraction, 0.05F, 1.0F);
  Impl::StateWrite lock{*impl_};
  auto cut_list = [this, clamped](std::vector<ChatMessage>& msgs) -> bool {
    const auto it = std::ranges::find_if(msgs, [](const ChatMessage& m) { return m.id == "m-fern-1"; });
    if (it == msgs.end()) {
      return false;
    }
    if (impl_->showcase_stream_full_text.empty()) {
      impl_->showcase_stream_full_text = it->text;
    }
    const std::string& full = impl_->showcase_stream_full_text;
    ChatMessage target = std::move(*it);
    msgs.erase(it);
    std::size_t cut_pos = static_cast<std::size_t>(std::floor(static_cast<float>(full.size()) * clamped));
    cut_pos = std::min(cut_pos, full.size());
    while (cut_pos < full.size() && (static_cast<unsigned char>(full[cut_pos]) & 0xC0U) == 0x80U) {
      ++cut_pos;
    }
    target.text.assign(full.data(), cut_pos);
    target.streaming = true;
    target.reactions.clear();
    target.ctx_used_tokens = 0U;
    msgs.push_back(std::move(target));
    return true;
  };

  if (cut_list(impl_->state.messages)) {
    impl_->conv_messages[impl_->state.active_conversation_id] = impl_->state.messages;
    impl_->state.busy = true;
    impl_->state.active_mood = CompanionMood::working;
    impl_->state.status_line = "Fern 正在流式输出技术方案…";
  }
}

}  // namespace orangutan::vkui
