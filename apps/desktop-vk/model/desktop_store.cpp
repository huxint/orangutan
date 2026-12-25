#include "model/desktop_store.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <oran/core/enum_names.hpp>
#include <oran/core/error.hpp>
#include <oran/storage/sqlite.hpp>
#include <oran/storage/statement_cache.hpp>

namespace orangutan::vkui {
namespace {

using json = nlohmann::json;

constexpr std::string_view kSchemaSql = R"sql(
CREATE TABLE IF NOT EXISTS desktop_routines (
  id TEXT PRIMARY KEY,
  title TEXT NOT NULL,
  trigger_desc TEXT NOT NULL,
  schedule_label TEXT NOT NULL,
  enabled INTEGER NOT NULL,
  icon_kind INTEGER NOT NULL,
  last_run_label TEXT NOT NULL,
  last_run_at_ms INTEGER NOT NULL DEFAULT 0,
  conversation_id TEXT NOT NULL,
  created_at_ms INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS desktop_conversations (
  id TEXT PRIMARY KEY,
  session_id TEXT NOT NULL,
  title TEXT NOT NULL,
  kind INTEGER NOT NULL,
  subtitle TEXT NOT NULL,
  avatar_companion TEXT NOT NULL,
  preview_text TEXT NOT NULL,
  time_label TEXT NOT NULL,
  unread_count INTEGER NOT NULL DEFAULT 0,
  pinned INTEGER NOT NULL DEFAULT 0,
  members_json TEXT NOT NULL,
  updated_at_ms INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS desktop_messages (
  conversation_id TEXT NOT NULL,
  seq INTEGER NOT NULL,
  payload_json TEXT NOT NULL,
  PRIMARY KEY (conversation_id, seq)
);

CREATE TABLE IF NOT EXISTS desktop_agents (
  companion_key TEXT PRIMARY KEY,
  assigned_model TEXT NOT NULL,
  reasoning_effort INTEGER NOT NULL,
  handbook_excerpt TEXT NOT NULL,
  display_name TEXT NOT NULL DEFAULT '',
  appearance_spec TEXT NOT NULL DEFAULT ''
);

CREATE TABLE IF NOT EXISTS desktop_coding_threads (
  id TEXT PRIMARY KEY,
  payload_json TEXT NOT NULL,
  updated_at_ms INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS desktop_usage_events (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  timestamp_ms INTEGER NOT NULL,
  companion_key TEXT NOT NULL,
  tokens INTEGER NOT NULL,
  hatched_tokens INTEGER NOT NULL,
  cost_usd REAL NOT NULL,
  hatched_cost_usd REAL NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_desktop_usage_events_ts
  ON desktop_usage_events(timestamp_ms);
)sql";

constexpr std::string_view kListRoutinesSql = R"sql(
SELECT id, title, trigger_desc, schedule_label, enabled, icon_kind, last_run_label, last_run_at_ms, conversation_id
FROM desktop_routines
ORDER BY created_at_ms ASC;
)sql";

constexpr std::string_view kUpsertRoutineSql = R"sql(
INSERT OR REPLACE INTO desktop_routines
(id, title, trigger_desc, schedule_label, enabled, icon_kind, last_run_label, last_run_at_ms, conversation_id, created_at_ms)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
)sql";

constexpr std::string_view kUpdateRoutineEnabledSql = R"sql(
UPDATE desktop_routines SET enabled = ? WHERE id = ?;
)sql";

constexpr std::string_view kUpdateRoutineLastRunSql = R"sql(
UPDATE desktop_routines SET last_run_label = ?, last_run_at_ms = ? WHERE id = ?;
)sql";

constexpr std::string_view kDeleteRoutineSql = R"sql(
DELETE FROM desktop_routines WHERE id = ?;
)sql";

constexpr std::string_view kListConversationsSql = R"sql(
SELECT id, session_id, title, kind, subtitle, avatar_companion, preview_text, time_label, unread_count, pinned, members_json, updated_at_ms
FROM desktop_conversations
ORDER BY pinned DESC, updated_at_ms DESC;
)sql";

constexpr std::string_view kUpsertConversationSql = R"sql(
INSERT OR REPLACE INTO desktop_conversations
(id, session_id, title, kind, subtitle, avatar_companion, preview_text, time_label, unread_count, pinned, members_json, updated_at_ms)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
)sql";

constexpr std::string_view kDeleteConversationSql = R"sql(
DELETE FROM desktop_conversations WHERE id = ?;
)sql";

constexpr std::string_view kDeleteConversationMessagesSql = R"sql(
DELETE FROM desktop_messages WHERE conversation_id = ?;
)sql";

constexpr std::string_view kLoadAllMessagesSql = R"sql(
SELECT conversation_id, payload_json
FROM desktop_messages
ORDER BY conversation_id ASC, seq ASC;
)sql";

constexpr std::string_view kInsertMessageSql = R"sql(
INSERT INTO desktop_messages(conversation_id, seq, payload_json)
VALUES (?, ?, ?);
)sql";

constexpr std::string_view kUpsertMessageSql = R"sql(
INSERT OR REPLACE INTO desktop_messages(conversation_id, seq, payload_json)
VALUES (?, ?, ?);
)sql";

constexpr std::string_view kListAgentOverridesSql = R"sql(
SELECT companion_key, assigned_model, reasoning_effort, handbook_excerpt, display_name, appearance_spec
FROM desktop_agents;
)sql";

constexpr std::string_view kUpsertAgentOverrideSql = R"sql(
INSERT OR REPLACE INTO desktop_agents
(companion_key, assigned_model, reasoning_effort, handbook_excerpt, display_name, appearance_spec)
VALUES (?, ?, ?, ?, ?, ?);
)sql";

constexpr std::string_view kListCodingThreadsSql = R"sql(
SELECT payload_json
FROM desktop_coding_threads
ORDER BY updated_at_ms DESC
LIMIT 64;
)sql";

constexpr std::string_view kUpsertCodingThreadSql = R"sql(
INSERT OR REPLACE INTO desktop_coding_threads(id, payload_json, updated_at_ms)
VALUES (?, ?, ?);
)sql";

constexpr std::string_view kDeleteCodingThreadSql = R"sql(
DELETE FROM desktop_coding_threads WHERE id = ?;
)sql";

constexpr std::string_view kListUsageEventsSql = R"sql(
SELECT timestamp_ms, companion_key, tokens, hatched_tokens, cost_usd, hatched_cost_usd
FROM desktop_usage_events
WHERE timestamp_ms >= ?
ORDER BY timestamp_ms DESC, id DESC
LIMIT 4096;
)sql";

constexpr std::string_view kInsertUsageEventSql = R"sql(
INSERT INTO desktop_usage_events
(timestamp_ms, companion_key, tokens, hatched_tokens, cost_usd, hatched_cost_usd)
VALUES (?, ?, ?, ?, ?, ?);
)sql";

constexpr std::string_view kPruneUsageEventsSql = R"sql(
DELETE FROM desktop_usage_events WHERE timestamp_ms < ?;
)sql";

[[nodiscard]] CompanionId companion_or_default(std::string_view key,
                                               CompanionId fallback = CompanionId::oran) noexcept {
  return core::parse_enum<CompanionId>(key).value_or(fallback);
}

// SQLite columns and serialized JSON store integer enum discriminators for on-disk schema stability.
template <typename E>
[[nodiscard]] constexpr E enum_from_int(std::int64_t raw, E fallback) noexcept {
  for (const E value : core::enum_values<E>()) {
    if (static_cast<std::int64_t>(value) == raw) {
      return value;
    }
  }
  return fallback;
}

template <typename... Ts>
[[nodiscard]] std::optional<core::Error> first_error(core::Result<Ts>&... results) {
  std::optional<core::Error> err;
  auto capture = [&err](auto& result) {
    if (!err && !result) {
      err = std::move(result).error();
    }
  };
  (capture(results), ...);
  return err;
}

template <typename Fn>
[[nodiscard]] async::Awaitable<core::Result<void>> with_writer_tx(storage::Pool* pool, Fn fn) {
  auto writer = co_await pool->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  if (auto res = fn(*writer); !res) {
    co_return std::unexpected(std::move(res).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
}

template <typename... Args>
[[nodiscard]] core::Result<void>
exec_statement(storage::WriterLease& writer, std::string_view sql, std::string_view operation, const Args&... args) {
  auto cached = writer.statement_cache().acquire(writer.connection(), sql);
  if (!cached) {
    return std::unexpected(std::move(cached).error());
  }
  if (auto bound = cached->statement().bind_all(args...); !bound) {
    return std::unexpected(std::move(bound).error());
  }
  return cached->statement().expect_done(operation);
}

[[nodiscard]] async::Awaitable<core::Result<void>> noop_write() {
  co_return core::Result<void>{};
}

[[nodiscard]] json step_to_json(const ParallelRunStep& s) {
  return json{
      {"label", s.label},
      {"status", static_cast<int>(s.status)},
      {"icon", static_cast<int>(s.icon)},
      {"start", s.start_offset_sec},
      {"done", s.done_offset_sec},
  };
}

[[nodiscard]] ParallelRunStep step_from_json(const json& j) {
  return ParallelRunStep{
      .label = j.value("label", std::string{}),
      .status =
          enum_from_int<RunStepStatus>(j.value("status", static_cast<int>(RunStepStatus::done)), RunStepStatus::done),
      .icon = enum_from_int<RunStepIcon>(j.value("icon", static_cast<int>(RunStepIcon::file)), RunStepIcon::file),
      .start_offset_sec = j.value("start", 0.0F),
      .done_offset_sec = j.value("done", 0.0F),
  };
}

[[nodiscard]] json parallel_run_to_json(const ParallelRunView& pr) {
  json members = json::array();
  for (const auto& m : pr.members) {
    members.push_back(json{
        {"name", m.name},
        {"role", m.role},
        {"instructions", m.instructions},
        {"avatar", avatar_style_key(m.avatar)},
        {"avatar_key", m.avatar_key},
        {"appearance", format_appearance_spec(m.appearance)},
        {"tools", m.tools},
        {"status", static_cast<int>(m.status)},
        {"current_task", m.current_task},
    });
  }
  json branches = json::array();
  for (const auto& b : pr.branches) {
    json steps = json::array();
    for (const auto& st : b.steps) {
      steps.push_back(step_to_json(st));
    }
    branches.push_back(json{
        {"id", b.id},
        {"agent", core::enum_name(b.agent)},
        {"appearance", format_appearance_spec(b.appearance)},
        {"member_name", b.member_name},
        {"member_role", b.member_role},
        {"title", b.title},
        {"status", static_cast<int>(b.status)},
        {"elapsed", b.elapsed_sec},
        {"start", b.start_offset_sec},
        {"summary", b.summary},
        {"steps", std::move(steps)},
    });
  }
  return json{
      {"id", pr.id},
      {"title", pr.title},
      {"query", pr.query},
      {"phase", pr.phase},
      {"stopped", pr.stopped},
      {"elapsed", pr.total_elapsed_sec},
      {"sources", pr.sources_count},
      {"tokens", pr.total_tokens},
      {"members", std::move(members)},
      {"branches", std::move(branches)},
      {"answer_lead", pr.answer_lead},
      {"answer_points", pr.answer_points},
  };
}

[[nodiscard]] ParallelRunView parallel_run_from_json(const json& j) {
  ParallelRunView out{
      .id = j.value("id", std::string{}),
      .title = j.value("title", std::string{"Agent team"}),
      .query = j.value("query", std::string{}),
      .phase = j.value("phase", std::string{"done"}),
      .stopped = j.value("stopped", false),
      .total_elapsed_sec = j.value("elapsed", 0.0F),
      .sources_count = j.value("sources", 0U),
      .total_tokens = j.value("tokens", std::uint64_t{0U}),
      .members = {},
      .branches = {},
      .answer_lead = j.value("answer_lead", std::string{}),
      .answer_points = j.value("answer_points", std::vector<std::string>{}),
  };
  if (j.contains("members") && j["members"].is_array()) {
    for (const auto& mj : j["members"]) {
      if (!mj.is_object()) {
        continue;
      }
      const std::string name = mj.value("name", std::string{});
      const std::string av_key = mj.value("avatar_key", mj.value("avatar", std::string{}));
      const std::string app_spec = mj.value("appearance", std::string{});
      const MascotAppearance fallback_app = appearance_for_dynamic_name(name, av_key);
      const MascotAppearance app = app_spec.empty() ? fallback_app : parse_appearance_spec(app_spec, fallback_app);
      out.members.push_back(DynamicTeamMember{
          .name = name,
          .role = mj.value("role", std::string{}),
          .instructions = mj.value("instructions", std::string{}),
          .avatar = app.shape,
          .avatar_key = av_key.empty() ? std::string{avatar_style_key(app.shape)} : av_key,
          .appearance = app,
          .tools = mj.value("tools", std::vector<std::string>{}),
          .status = enum_from_int<RunStepStatus>(mj.value("status", static_cast<int>(RunStepStatus::done)),
                                                 RunStepStatus::done),
          .current_task = mj.value("current_task", std::string{}),
      });
    }
  }
  if (j.contains("branches") && j["branches"].is_array()) {
    for (const auto& bj : j["branches"]) {
      if (!bj.is_object()) {
        continue;
      }
      const std::string av_str = bj.value("agent", std::string{"scout"});
      const std::string m_name = bj.value("member_name", std::string{});
      const std::string app_spec = bj.value("appearance", std::string{});
      const CompanionId shape_fallback = parse_avatar_style(av_str).value_or(CompanionId::scout);
      const MascotAppearance fallback_app =
          m_name.empty() ? MascotAppearance::from_legacy(shape_fallback) : appearance_for_dynamic_name(m_name, av_str);
      const MascotAppearance app = app_spec.empty() ? fallback_app : parse_appearance_spec(app_spec, fallback_app);
      ParallelRunBranch br{
          .id = bj.value("id", std::string{}),
          .agent = app.shape,
          .appearance = app,
          .member_name = m_name,
          .member_role = bj.value("member_role", std::string{}),
          .title = bj.value("title", std::string{}),
          .status = enum_from_int<RunStepStatus>(bj.value("status", static_cast<int>(RunStepStatus::done)),
                                                 RunStepStatus::done),
          .elapsed_sec = bj.value("elapsed", 0.0F),
          .start_offset_sec = bj.value("start", 0.0F),
          .summary = bj.value("summary", std::string{}),
      };
      if (bj.contains("steps") && bj["steps"].is_array()) {
        for (const auto& sj : bj["steps"]) {
          if (sj.is_object()) {
            br.steps.push_back(step_from_json(sj));
          }
        }
      }
      out.branches.push_back(std::move(br));
    }
  }
  return out;
}

[[nodiscard]] std::string serialize_message(const ChatMessage& m) {
  json reactions = json::array();
  for (const auto& r : m.reactions) {
    reactions.push_back(json{{"key", r.key}, {"count", r.count}, {"user_reacted", r.user_reacted}});
  }
  json j{
      {"id", m.id},
      {"is_user", m.is_user},
      {"speaker", core::enum_name(m.speaker)},
      {"text", m.text},
      {"stopped", m.stopped},
      {"kind", static_cast<int>(m.kind)},
      {"created_at_ms", m.created_at_ms},
      {"timestamp_label", m.timestamp_label},
      {"date_group", m.date_group},
      {"quoted_sender", m.quoted_sender},
      {"quoted_text", m.quoted_text},
      {"ctx_used_tokens", m.ctx_used_tokens},
      {"ctx_limit_tokens", m.ctx_limit_tokens},
      {"cache_hit_pct", m.cache_hit_pct},
      {"latency_ms", m.latency_ms},
      {"reply_count", m.reply_count},
      {"reactions", std::move(reactions)},
      {"peer_from", core::enum_name(m.peer_from)},
      {"peer_to", core::enum_name(m.peer_to)},
      {"tool_name", m.tool_name},
      {"tool_summary", m.tool_summary},
      {"tool_output", m.tool_output},
      {"diff_excerpt", m.diff_excerpt},
      {"turns_count", m.turns_count},
      {"status", m.status == "running" ? std::string{"done"} : m.status},
      {"attachments", m.attachments},
  };
  if (m.parallel_run.has_value()) {
    j["parallel_run"] = parallel_run_to_json(*m.parallel_run);
  }
  return j.dump();
}

[[nodiscard]] std::optional<ChatMessage> deserialize_message(std::string_view raw) {
  const json j = json::parse(raw, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return std::nullopt;
  }
  ChatMessage m{
      .id = j.value("id", std::string{}),
      .is_user = j.value("is_user", false),
      .speaker = companion_or_default(j.value("speaker", std::string{"oran"})),
      .text = j.value("text", std::string{}),
      .streaming = false,
      .stopped = j.value("stopped", false),
      .kind = enum_from_int<ChatItemKind>(j.value("kind", 0), ChatItemKind::message),
      .created_at_ms = j.value("created_at_ms", std::int64_t{0}),
      .timestamp_label = j.value("timestamp_label", std::string{}),
      .date_group = j.value("date_group", std::string{}),
      .quoted_sender = j.value("quoted_sender", std::string{}),
      .quoted_text = j.value("quoted_text", std::string{}),
      .ctx_used_tokens = j.value("ctx_used_tokens", std::uint64_t{0U}),
      .ctx_limit_tokens = j.value("ctx_limit_tokens", std::uint64_t{0U}),
      .cache_hit_pct = j.value("cache_hit_pct", 0.0),
      .latency_ms = j.value("latency_ms", 0U),
      .reply_count = j.value("reply_count", 0U),
      .peer_from = companion_or_default(j.value("peer_from", std::string{"oran"})),
      .peer_to = companion_or_default(j.value("peer_to", std::string{"scout"}), CompanionId::scout),
      .tool_name = j.value("tool_name", std::string{}),
      .tool_summary = j.value("tool_summary", std::string{}),
      .tool_output = j.value("tool_output", std::string{}),
      .diff_excerpt = j.value("diff_excerpt", std::string{}),
      .turns_count = j.value("turns_count", 0U),
      .status = j.value("status", std::string{}),
      .attachments = j.value("attachments", std::vector<std::string>{}),
  };
  if (j.contains("reactions") && j["reactions"].is_array()) {
    for (const auto& rj : j["reactions"]) {
      if (rj.is_object()) {
        m.reactions.push_back(MessageReaction{
            .key = rj.value("key", std::string{}),
            .count = rj.value("count", 0U),
            .user_reacted = rj.value("user_reacted", false),
        });
      }
    }
  }
  if (j.contains("parallel_run") && j["parallel_run"].is_object()) {
    m.parallel_run = parallel_run_from_json(j["parallel_run"]);
  }
  return m;
}

[[nodiscard]] std::string serialize_thread(const CodingThreadView& t) {
  json steps = json::array();
  for (const auto& s : t.trace_steps) {
    steps.push_back(step_to_json(s));
  }
  const int persisted_status = t.status == CodingThreadStatus::running
                                   ? static_cast<int>(CodingThreadStatus::waiting_on_you)
                                   : static_cast<int>(t.status);
  return json{
      {"id", t.id},
      {"title", t.title},
      {"summary", t.summary},
      {"status", persisted_status},
      {"pr_tag", t.pr_tag},
      {"model_label", t.model_label},
      {"updated_at_ms", t.updated_at_ms},
      {"time_ago", t.time_ago},
      {"assignee", core::enum_name(t.assignee)},
      {"detail_markdown", t.detail_markdown},
      {"conversation_id", t.conversation_id},
      {"trace_steps", std::move(steps)},
      {"elapsed_sec", t.elapsed_sec},
  }
      .dump();
}

[[nodiscard]] std::optional<CodingThreadView> deserialize_thread(std::string_view raw) {
  const json j = json::parse(raw, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return std::nullopt;
  }
  CodingThreadView t{
      .id = j.value("id", std::string{}),
      .title = j.value("title", std::string{}),
      .summary = j.value("summary", std::string{}),
      .status = enum_from_int<CodingThreadStatus>(j.value("status", 0), CodingThreadStatus::waiting_on_you),
      .pr_tag = j.value("pr_tag", std::string{}),
      .model_label = j.value("model_label", std::string{}),
      .updated_at_ms = j.value("updated_at_ms", std::int64_t{0}),
      .time_ago = j.value("time_ago", std::string{}),
      .assignee = companion_or_default(j.value("assignee", std::string{"fern"}), CompanionId::fern),
      .detail_markdown = j.value("detail_markdown", std::string{}),
      .conversation_id = j.value("conversation_id", std::string{}),
      .elapsed_sec = j.value("elapsed_sec", 0.0F),
  };
  if (j.contains("trace_steps") && j["trace_steps"].is_array()) {
    for (const auto& sj : j["trace_steps"]) {
      if (sj.is_object()) {
        t.trace_steps.push_back(step_from_json(sj));
      }
    }
  }
  if (t.id.empty()) {
    return std::nullopt;
  }
  return t;
}

[[nodiscard]] std::string serialize_members(const std::vector<CompanionId>& members) {
  json arr = json::array();
  for (const auto id : members) {
    arr.push_back(core::enum_name(id));
  }
  return arr.dump();
}

[[nodiscard]] std::vector<CompanionId> deserialize_members(std::string_view raw) {
  std::vector<CompanionId> out;
  const json j = json::parse(raw, nullptr, false);
  if (j.is_array()) {
    for (const auto& elem : j) {
      if (elem.is_string()) {
        if (const auto id = core::parse_enum<CompanionId>(elem.get_ref<const std::string&>())) {
          out.push_back(*id);
        }
      }
    }
  }
  return out;
}

}  // namespace

DesktopStore::DesktopStore(storage::Pool& pool) noexcept : pool_{&pool} {}

async::Awaitable<core::Result<void>> DesktopStore::migrate() {
  return with_writer_tx(pool_, [](storage::WriterLease& writer) { return writer.connection().execute(kSchemaSql); });
}

async::Awaitable<core::Result<std::vector<RoutineView>>> DesktopStore::list_routines() {
  auto reader = co_await pool_->acquire_reader();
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
    auto last_run_at = stmt.column_int64(7);
    auto conv_id = stmt.required_text(8, "conversation_id");
    if (auto err =
            first_error(id, title, trigger_desc, schedule_label, enabled, icon_kind, last_run, last_run_at, conv_id)) {
      co_return std::unexpected(std::move(*err));
    }
    out.push_back(RoutineView{
        .id = std::move(*id),
        .title = std::move(*title),
        .trigger_desc = std::move(*trigger_desc),
        .schedule_label = std::move(*schedule_label),
        .enabled = *enabled != 0,
        .icon_kind = enum_from_int<RoutineIconKind>(*icon_kind, RoutineIconKind::git_branch),
        .last_run_at_ms = *last_run_at,
        .last_run_label = std::move(*last_run),
        .conversation_id = std::move(*conv_id),
    });
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_routine(RoutineView item, std::int64_t created_at_ms) {
  return with_writer_tx(pool_, [item = std::move(item), created_at_ms](storage::WriterLease& writer) {
    return exec_statement(writer,
                          kUpsertRoutineSql,
                          "upsert_routine",
                          item.id,
                          item.title,
                          item.trigger_desc,
                          item.schedule_label,
                          item.enabled,
                          static_cast<std::int64_t>(item.icon_kind),
                          item.last_run_label,
                          item.last_run_at_ms,
                          item.conversation_id,
                          created_at_ms);
  });
}

async::Awaitable<core::Result<void>> DesktopStore::update_routine_enabled(std::string id, bool enabled) {
  return with_writer_tx(pool_, [id = std::move(id), enabled](storage::WriterLease& writer) {
    return exec_statement(writer, kUpdateRoutineEnabledSql, "update_routine_enabled", enabled, id);
  });
}

async::Awaitable<core::Result<void>>
DesktopStore::update_routine_last_run(std::string id, std::string last_run_label, std::int64_t last_run_at_ms) {
  return with_writer_tx(
      pool_,
      [id = std::move(id), last_run_label = std::move(last_run_label), last_run_at_ms](storage::WriterLease& writer) {
        return exec_statement(writer,
                              kUpdateRoutineLastRunSql,
                              "update_routine_last_run",
                              last_run_label,
                              last_run_at_ms,
                              id);
      });
}

async::Awaitable<core::Result<void>> DesktopStore::delete_routine(std::string id) {
  return with_writer_tx(pool_, [id = std::move(id)](storage::WriterLease& writer) {
    return exec_statement(writer, kDeleteRoutineSql, "delete_routine", id);
  });
}

async::Awaitable<core::Result<std::vector<ConversationSummary>>> DesktopStore::list_conversations() {
  auto reader = co_await pool_->acquire_reader();
  if (!reader) {
    co_return std::unexpected(std::move(reader).error());
  }
  auto cached = reader->statement_cache().acquire(reader->connection(), kListConversationsSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  auto& stmt = cached->statement();
  std::vector<ConversationSummary> out;
  while (true) {
    auto step = stmt.step();
    if (!step) {
      co_return std::unexpected(std::move(step).error());
    }
    if (*step == storage::StepResult::done) {
      break;
    }
    auto id = stmt.required_text(0, "id");
    auto session_id = stmt.required_text(1, "session_id");
    auto title = stmt.required_text(2, "title");
    auto kind = stmt.column_int64(3);
    auto subtitle = stmt.required_text(4, "subtitle");
    auto avatar = stmt.required_text(5, "avatar_companion");
    auto preview = stmt.required_text(6, "preview_text");
    auto time_label = stmt.required_text(7, "time_label");
    auto unread_count = stmt.column_int64(8);
    auto pinned = stmt.column_int64(9);
    auto members_json = stmt.required_text(10, "members_json");
    auto updated_at = stmt.column_int64(11);
    if (auto err = first_error(id,
                               session_id,
                               title,
                               kind,
                               subtitle,
                               avatar,
                               preview,
                               time_label,
                               unread_count,
                               pinned,
                               members_json,
                               updated_at)) {
      co_return std::unexpected(std::move(*err));
    }
    out.push_back(ConversationSummary{
        .id = std::move(*id),
        .session_id = std::move(*session_id),
        .title = std::move(*title),
        .kind = enum_from_int<ConversationKind>(*kind, ConversationKind::pinned),
        .subtitle = std::move(*subtitle),
        .avatar_companion = avatar->empty() ? std::nullopt : core::parse_enum<CompanionId>(*avatar),
        .preview_text = std::move(*preview),
        .updated_at_ms = *updated_at,
        .time_label = std::move(*time_label),
        .unread_count = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *unread_count)),
        .members = deserialize_members(*members_json),
        .pinned = *pinned != 0,
    });
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_conversation(ConversationSummary conv,
                                                                       std::int64_t updated_at_ms) {
  return with_writer_tx(pool_, [conv = std::move(conv), updated_at_ms](storage::WriterLease& writer) {
    // Non-null empty literal ensures `sqlite3_bind_text` binds `""` rather than SQL NULL.
    const std::string_view avatar =
        conv.avatar_companion.has_value() ? core::enum_name(*conv.avatar_companion) : std::string_view{""};
    return exec_statement(writer,
                          kUpsertConversationSql,
                          "upsert_conversation",
                          conv.id,
                          conv.session_id,
                          conv.title,
                          static_cast<std::int64_t>(conv.kind),
                          conv.subtitle,
                          avatar,
                          conv.preview_text,
                          conv.time_label,
                          static_cast<std::int64_t>(conv.unread_count),
                          conv.pinned,
                          serialize_members(conv.members),
                          updated_at_ms);
  });
}

async::Awaitable<core::Result<void>> DesktopStore::delete_conversation(std::string id) {
  return with_writer_tx(pool_, [id = std::move(id)](storage::WriterLease& writer) -> core::Result<void> {
    if (auto res = exec_statement(writer, kDeleteConversationMessagesSql, "delete_conversation_messages", id); !res) {
      return res;
    }
    return exec_statement(writer, kDeleteConversationSql, "delete_conversation", id);
  });
}

async::Awaitable<core::Result<std::unordered_map<std::string, std::vector<ChatMessage>>>>
DesktopStore::load_all_messages() {
  auto reader = co_await pool_->acquire_reader();
  if (!reader) {
    co_return std::unexpected(std::move(reader).error());
  }
  auto cached = reader->statement_cache().acquire(reader->connection(), kLoadAllMessagesSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  auto& stmt = cached->statement();
  std::unordered_map<std::string, std::vector<ChatMessage>> out;
  while (true) {
    auto step = stmt.step();
    if (!step) {
      co_return std::unexpected(std::move(step).error());
    }
    if (*step == storage::StepResult::done) {
      break;
    }
    auto cid = stmt.required_text(0, "conversation_id");
    auto payload = stmt.required_text(1, "payload_json");
    if (auto err = first_error(cid, payload)) {
      co_return std::unexpected(std::move(*err));
    }
    if (auto msg = deserialize_message(*payload)) {
      out[*cid].push_back(std::move(*msg));
    }
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::save_conversation_messages(std::string conversation_id,
                                                                              std::vector<ChatMessage> messages) {
  return with_writer_tx(
      pool_,
      [conversation_id = std::move(conversation_id),
       messages = std::move(messages)](storage::WriterLease& writer) -> core::Result<void> {
        if (auto res =
                exec_statement(writer, kDeleteConversationMessagesSql, "clear_conversation_messages", conversation_id);
            !res) {
          return res;
        }
        auto ins = writer.statement_cache().acquire(writer.connection(), kInsertMessageSql);
        if (!ins) {
          return std::unexpected(std::move(ins).error());
        }
        auto& stmt = ins->statement();
        for (std::size_t i = 0U; i < messages.size(); ++i) {
          if (auto reset_res = stmt.reset(); !reset_res) {
            return std::unexpected(std::move(reset_res).error());
          }
          if (auto bound = stmt.bind_all(conversation_id, static_cast<std::int64_t>(i), serialize_message(messages[i]));
              !bound) {
            return std::unexpected(std::move(bound).error());
          }
          if (auto done = stmt.expect_done("insert_message"); !done) {
            return std::unexpected(std::move(done).error());
          }
        }
        return core::Result<void>{};
      });
}

async::Awaitable<core::Result<void>>
DesktopStore::upsert_message(std::string conversation_id, std::size_t seq, ChatMessage message) {
  return with_writer_tx(
      pool_,
      [conversation_id = std::move(conversation_id), seq, message = std::move(message)](storage::WriterLease& writer) {
        return exec_statement(writer,
                              kUpsertMessageSql,
                              "upsert_message",
                              conversation_id,
                              static_cast<std::int64_t>(seq),
                              serialize_message(message));
      });
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_messages(std::string conversation_id,
                                                                   std::vector<IndexedChatMessage> messages) {
  if (messages.empty()) {
    return noop_write();
  }
  return with_writer_tx(
      pool_,
      [conversation_id = std::move(conversation_id),
       messages = std::move(messages)](storage::WriterLease& writer) -> core::Result<void> {
        auto upsert = writer.statement_cache().acquire(writer.connection(), kUpsertMessageSql);
        if (!upsert) {
          return std::unexpected(std::move(upsert).error());
        }
        auto& stmt = upsert->statement();
        for (const auto& item : messages) {
          if (auto reset_res = stmt.reset(); !reset_res) {
            return std::unexpected(std::move(reset_res).error());
          }
          if (auto bound =
                  stmt.bind_all(conversation_id, static_cast<std::int64_t>(item.seq), serialize_message(item.message));
              !bound) {
            return std::unexpected(std::move(bound).error());
          }
          if (auto done = stmt.expect_done("upsert_message"); !done) {
            return std::unexpected(std::move(done).error());
          }
        }
        return core::Result<void>{};
      });
}

async::Awaitable<core::Result<std::vector<AgentOverrideRecord>>> DesktopStore::list_agent_overrides() {
  auto reader = co_await pool_->acquire_reader();
  if (!reader) {
    co_return std::unexpected(std::move(reader).error());
  }
  auto cached = reader->statement_cache().acquire(reader->connection(), kListAgentOverridesSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  auto& stmt = cached->statement();
  std::vector<AgentOverrideRecord> out;
  while (true) {
    auto step = stmt.step();
    if (!step) {
      co_return std::unexpected(std::move(step).error());
    }
    if (*step == storage::StepResult::done) {
      break;
    }
    auto key = stmt.required_text(0, "companion_key");
    auto model = stmt.required_text(1, "assigned_model");
    auto effort = stmt.column_int64(2);
    auto handbook = stmt.required_text(3, "handbook_excerpt");
    auto display_name = stmt.required_text(4, "display_name");
    auto appearance_spec = stmt.required_text(5, "appearance_spec");
    if (auto err = first_error(key, model, effort, handbook, display_name, appearance_spec)) {
      co_return std::unexpected(std::move(*err));
    }
    if (const auto id = core::parse_enum<CompanionId>(*key)) {
      out.push_back(AgentOverrideRecord{
          .companion = *id,
          .assigned_model = std::move(*model),
          .reasoning_effort = enum_from_int<ReasoningEffort>(*effort, ReasoningEffort::high),
          .handbook_excerpt = std::move(*handbook),
          .display_name = std::move(*display_name),
          .appearance_spec = std::move(*appearance_spec),
      });
    }
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_agent_override(AgentOverrideRecord override_rec) {
  return with_writer_tx(pool_, [override_rec = std::move(override_rec)](storage::WriterLease& writer) {
    return exec_statement(writer,
                          kUpsertAgentOverrideSql,
                          "upsert_agent_override",
                          core::enum_name(override_rec.companion),
                          override_rec.assigned_model,
                          static_cast<std::int64_t>(override_rec.reasoning_effort),
                          override_rec.handbook_excerpt,
                          override_rec.display_name,
                          override_rec.appearance_spec);
  });
}

async::Awaitable<core::Result<std::vector<CodingThreadView>>> DesktopStore::list_coding_threads() {
  auto reader = co_await pool_->acquire_reader();
  if (!reader) {
    co_return std::unexpected(std::move(reader).error());
  }
  auto cached = reader->statement_cache().acquire(reader->connection(), kListCodingThreadsSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  auto& stmt = cached->statement();
  std::vector<CodingThreadView> out;
  while (true) {
    auto step = stmt.step();
    if (!step) {
      co_return std::unexpected(std::move(step).error());
    }
    if (*step == storage::StepResult::done) {
      break;
    }
    auto payload = stmt.required_text(0, "payload_json");
    if (!payload) {
      co_return std::unexpected(std::move(payload).error());
    }
    if (auto thread = deserialize_thread(*payload)) {
      out.push_back(std::move(*thread));
    }
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_coding_thread(CodingThreadView thread,
                                                                        std::int64_t updated_at_ms) {
  return with_writer_tx(pool_, [thread = std::move(thread), updated_at_ms](storage::WriterLease& writer) {
    return exec_statement(writer,
                          kUpsertCodingThreadSql,
                          "upsert_coding_thread",
                          thread.id,
                          serialize_thread(thread),
                          updated_at_ms);
  });
}

async::Awaitable<core::Result<void>> DesktopStore::delete_coding_thread(std::string id) {
  return with_writer_tx(pool_, [id = std::move(id)](storage::WriterLease& writer) {
    return exec_statement(writer, kDeleteCodingThreadSql, "delete_coding_thread", id);
  });
}

async::Awaitable<core::Result<std::vector<UsageEventRecord>>> DesktopStore::list_usage_events(std::int64_t since_ms) {
  auto reader = co_await pool_->acquire_reader();
  if (!reader) {
    co_return std::unexpected(std::move(reader).error());
  }
  auto cached = reader->statement_cache().acquire(reader->connection(), kListUsageEventsSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  auto& stmt = cached->statement();
  if (auto bound = stmt.bind_all(since_ms); !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  std::vector<UsageEventRecord> out;
  while (true) {
    auto step = stmt.step();
    if (!step) {
      co_return std::unexpected(std::move(step).error());
    }
    if (*step == storage::StepResult::done) {
      break;
    }
    auto ts = stmt.column_int64(0);
    auto key = stmt.required_text(1, "companion_key");
    auto tokens = stmt.column_int64(2);
    auto hatched = stmt.column_int64(3);
    auto cost = stmt.column_double(4);
    auto hatched_cost = stmt.column_double(5);
    if (auto err = first_error(ts, key, tokens, hatched, cost, hatched_cost)) {
      co_return std::unexpected(std::move(*err));
    }
    out.push_back(UsageEventRecord{
        .timestamp_ms = *ts,
        .companion = companion_or_default(*key),
        .tokens = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *tokens)),
        .hatched_tokens = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *hatched)),
        .cost_usd = *cost,
        .hatched_cost_usd = *hatched_cost,
    });
  }
  std::ranges::reverse(out);
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::insert_usage_event(UsageEventRecord record) {
  return with_writer_tx(pool_, [record = std::move(record)](storage::WriterLease& writer) -> core::Result<void> {
    if (auto res = exec_statement(writer,
                                  kInsertUsageEventSql,
                                  "insert_usage_event",
                                  record.timestamp_ms,
                                  core::enum_name(record.companion),
                                  static_cast<std::int64_t>(record.tokens),
                                  static_cast<std::int64_t>(record.hatched_tokens),
                                  record.cost_usd,
                                  record.hatched_cost_usd);
        !res) {
      return res;
    }
    if (record.timestamp_ms > kUsageEventRetentionMs) {
      return exec_statement(writer,
                            kPruneUsageEventsSql,
                            "prune_usage_events",
                            record.timestamp_ms - kUsageEventRetentionMs);
    }
    return core::Result<void>{};
  });
}

async::Awaitable<core::Result<void>> DesktopStore::prune_usage_events(std::int64_t cutoff_ms) {
  return with_writer_tx(pool_, [cutoff_ms](storage::WriterLease& writer) {
    return exec_statement(writer, kPruneUsageEventsSql, "prune_usage_events", cutoff_ms);
  });
}

}  // namespace orangutan::vkui
