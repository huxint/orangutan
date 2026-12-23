#include "model/desktop_store.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <oran/core/error.hpp>
#include <oran/core/turn_id.hpp>
#include <oran/storage/sqlite.hpp>
#include <oran/storage/statement_cache.hpp>

namespace orangutan::vkui {
namespace {

using json = nlohmann::json;

constexpr std::array<CompanionId, kMascotShapeCount> kAllCompanions{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
    CompanionId::owl,
    CompanionId::star,
};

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
ORDER BY timestamp_ms ASC
LIMIT 4096;
)sql";

constexpr std::string_view kInsertUsageEventSql = R"sql(
INSERT INTO desktop_usage_events
(timestamp_ms, companion_key, tokens, hatched_tokens, cost_usd, hatched_cost_usd)
VALUES (?, ?, ?, ?, ?, ?);
)sql";

[[nodiscard]] std::optional<CompanionId> parse_companion_key(std::string_view key) noexcept {
  for (const auto id : kAllCompanions) {
    if (companion_profile(id).key == key) {
      return id;
    }
  }
  return std::nullopt;
}

[[nodiscard]] CompanionId companion_or_default(std::string_view key, CompanionId fallback = CompanionId::oran) noexcept {
  return parse_companion_key(key).value_or(fallback);
}

[[nodiscard]] std::string_view companion_key_str(CompanionId id) noexcept {
  return companion_profile(id).key;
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

[[nodiscard]] ConversationKind conv_kind_from_int(std::int64_t raw) noexcept {
  switch (raw) {
    case 0:
      return ConversationKind::pinned;
    case 1:
      return ConversationKind::employee_dm;
    case 2:
      return ConversationKind::channel;
    default:
      return ConversationKind::pinned;
  }
}

[[nodiscard]] ReasoningEffort effort_from_int(std::int64_t raw) noexcept {
  switch (raw) {
    case 0:
      return ReasoningEffort::low;
    case 1:
      return ReasoningEffort::medium;
    case 2:
      return ReasoningEffort::high;
    case 3:
      return ReasoningEffort::xhigh;
    default:
      return ReasoningEffort::high;
  }
}

[[nodiscard]] ChatItemKind chat_item_kind_from_int(int raw) noexcept {
  switch (raw) {
    case 0:
      return ChatItemKind::message;
    case 1:
      return ChatItemKind::agenda_turn;
    case 2:
      return ChatItemKind::peer_message;
    case 3:
      return ChatItemKind::routine_trigger;
    case 4:
      return ChatItemKind::tool_trace;
    case 5:
      return ChatItemKind::parallel_run;
    default:
      return ChatItemKind::message;
  }
}

[[nodiscard]] RunStepStatus step_status_from_int(int raw) noexcept {
  switch (raw) {
    case 0:
      return RunStepStatus::pending;
    case 1:
      return RunStepStatus::running;
    case 2:
      return RunStepStatus::retrying;
    case 3:
      return RunStepStatus::waiting_approval;
    case 4:
      return RunStepStatus::done;
    case 5:
      return RunStepStatus::failed;
    default:
      return RunStepStatus::done;
  }
}

[[nodiscard]] RunStepIcon step_icon_from_int(int raw) noexcept {
  switch (raw) {
    case 0:
      return RunStepIcon::search;
    case 1:
      return RunStepIcon::file;
    case 2:
      return RunStepIcon::terminal;
    case 3:
      return RunStepIcon::sliders;
    case 4:
      return RunStepIcon::retry;
    case 5:
      return RunStepIcon::shield;
    case 6:
      return RunStepIcon::check;
    case 7:
      return RunStepIcon::chart;
    default:
      return RunStepIcon::file;
  }
}

[[nodiscard]] CodingThreadStatus thread_status_from_int(int raw) noexcept {
  switch (raw) {
    case 0:
      return CodingThreadStatus::waiting_on_you;
    case 1:
      return CodingThreadStatus::running;
    case 2:
      return CodingThreadStatus::settled;
    default:
      return CodingThreadStatus::waiting_on_you;
  }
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
      .status = step_status_from_int(j.value("status", static_cast<int>(RunStepStatus::done))),
      .icon = step_icon_from_int(j.value("icon", static_cast<int>(RunStepIcon::file))),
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
        {"agent", companion_key_str(b.agent)},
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
          .status = step_status_from_int(mj.value("status", static_cast<int>(RunStepStatus::done))),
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
      const MascotAppearance fallback_app = m_name.empty() ? MascotAppearance::from_legacy(shape_fallback)
                                                           : appearance_for_dynamic_name(m_name, av_str);
      const MascotAppearance app = app_spec.empty() ? fallback_app : parse_appearance_spec(app_spec, fallback_app);
      ParallelRunBranch br{
          .id = bj.value("id", std::string{}),
          .agent = app.shape,
          .appearance = app,
          .member_name = m_name,
          .member_role = bj.value("member_role", std::string{}),
          .title = bj.value("title", std::string{}),
          .status = step_status_from_int(bj.value("status", static_cast<int>(RunStepStatus::done))),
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
      {"speaker", companion_key_str(m.speaker)},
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
      {"peer_from", companion_key_str(m.peer_from)},
      {"peer_to", companion_key_str(m.peer_to)},
      {"tool_name", m.tool_name},
      {"tool_summary", m.tool_summary},
      {"tool_output", m.tool_output},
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
      .kind = chat_item_kind_from_int(j.value("kind", 0)),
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
      {"assignee", companion_key_str(t.assignee)},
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
      .status = thread_status_from_int(j.value("status", 0)),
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
    arr.push_back(companion_key_str(id));
  }
  return arr.dump();
}

[[nodiscard]] std::vector<CompanionId> deserialize_members(std::string_view raw) {
  std::vector<CompanionId> out;
  const json j = json::parse(raw, nullptr, false);
  if (j.is_array()) {
    for (const auto& elem : j) {
      if (elem.is_string()) {
        if (const auto id = parse_companion_key(elem.get<std::string>())) {
          out.push_back(*id);
        }
      }
    }
  }
  return out;
}

[[nodiscard]] core::Result<std::vector<std::string>> table_columns(storage::Connection& conn,
                                                                   std::string_view table_name) {
  auto stmt = conn.prepare("PRAGMA table_info(" + std::string{table_name} + ");");
  if (!stmt) {
    return std::unexpected(std::move(stmt).error());
  }
  std::vector<std::string> cols;
  while (true) {
    auto step = stmt->step();
    if (!step) {
      return std::unexpected(std::move(step).error());
    }
    if (*step == storage::StepResult::done) {
      break;
    }
    auto name = stmt->required_text(1, "name");
    if (name) {
      cols.push_back(std::move(*name));
    }
  }
  return cols;
}

[[nodiscard]] std::string make_turn_id_hex_fallback(std::int64_t seed) {
  if (auto tid = core::generate_turn_id()) {
    return core::format_turn_id_hex(*tid);
  }
  core::TurnId fallback{};
  for (std::size_t i = 0U; i < fallback.size(); ++i) {
    fallback[i] = static_cast<std::byte>((static_cast<std::uint64_t>(seed) >> ((i % 8U) * 8U)) ^ (i + 1U));
  }
  return core::format_turn_id_hex(fallback);
}

[[nodiscard]] bool has_column(const std::vector<std::string>& cols, std::string_view name) noexcept {
  return std::ranges::contains(cols, name);
}

[[nodiscard]] std::string clip_preview_utf8(std::string_view text, std::size_t max_bytes = 56U) {
  std::string out;
  out.reserve(std::min(text.size(), max_bytes));
  for (const char ch : text) {
    if (ch == '\r' || ch == '\n' || ch == '\t') {
      if (!out.empty() && out.back() != ' ') {
        out.push_back(' ');
      }
    } else {
      out.push_back(ch);
    }
    if (out.size() >= max_bytes + 4U) {
      break;
    }
  }
  if (out.size() <= max_bytes) {
    return out;
  }
  std::size_t end = max_bytes;
  while (end > 0U && (static_cast<std::uint8_t>(out[end]) & 0xC0U) == 0x80U) {
    --end;
  }
  out.resize(end);
  out.append("…");
  return out;
}

}  // namespace

DesktopStore::DesktopStore(storage::Pool& pool) noexcept : pool_{&pool} {}

async::Awaitable<core::Result<void>> DesktopStore::migrate() {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto& conn = writer->connection();
  auto tx = storage::Transaction::begin(conn);
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }

  auto msg_cols = table_columns(conn, "desktop_messages");
  if (!msg_cols) {
    co_return std::unexpected(std::move(msg_cols).error());
  }
  auto conv_cols = table_columns(conn, "desktop_conversations");
  if (!conv_cols) {
    co_return std::unexpected(std::move(conv_cols).error());
  }
  auto routine_cols = table_columns(conn, "desktop_routines");
  if (!routine_cols) {
    co_return std::unexpected(std::move(routine_cols).error());
  }
  auto agent_cols = table_columns(conn, "desktop_agents");
  if (!agent_cols) {
    co_return std::unexpected(std::move(agent_cols).error());
  }

  struct LegacyConvRow {
    std::string id;
    std::string title;
    std::int64_t updated_at_ms{0};
  };
  std::unordered_map<std::string, std::vector<ChatMessage>> migrated_msgs;
  std::vector<LegacyConvRow> migrated_convs;

  // Migrate legacy `desktop_messages` FIRST so any legacy FOREIGN KEY referencing
  // `desktop_conversations` is dropped cleanly before rebuilding `desktop_conversations`.
  if (!msg_cols->empty() && !has_column(*msg_cols, "payload_json")) {
    auto stmt = conn.prepare(
        "SELECT id, conversation_id, is_user, speaker, text, created_at_ms "
        "FROM desktop_messages ORDER BY created_at_ms ASC, rowid ASC;");
    if (!stmt) {
      co_return std::unexpected(std::move(stmt).error());
    }
    while (true) {
      auto step = stmt->step();
      if (!step) {
        co_return std::unexpected(std::move(step).error());
      }
      if (*step == storage::StepResult::done) {
        break;
      }
      auto id = stmt->required_text(0, "id");
      auto conv_id = stmt->required_text(1, "conversation_id");
      auto is_user = stmt->column_int64(2);
      auto speaker = stmt->required_text(3, "speaker");
      auto text = stmt->required_text(4, "text");
      auto created_at = stmt->column_int64(5);
      if (!id || !conv_id || !is_user || !speaker || !text || !created_at) {
        continue;
      }
      migrated_msgs[*conv_id].push_back(ChatMessage{
          .id = std::move(*id),
          .is_user = *is_user != 0,
          .speaker = parse_avatar_style(*speaker).value_or(CompanionId::oran),
          .text = std::move(*text),
          .streaming = false,
          .kind = ChatItemKind::message,
          .created_at_ms = *created_at,
      });
    }
    if (auto drop = conn.execute("DROP TABLE desktop_messages;"); !drop) {
      co_return std::unexpected(std::move(drop).error());
    }
  }

  const bool legacy_convs = !conv_cols->empty() && !has_column(*conv_cols, "session_id");
  if (legacy_convs) {
    auto stmt = conn.prepare("SELECT id, title, updated_at_ms FROM desktop_conversations ORDER BY updated_at_ms DESC;");
    if (!stmt) {
      co_return std::unexpected(std::move(stmt).error());
    }
    while (true) {
      auto step = stmt->step();
      if (!step) {
        co_return std::unexpected(std::move(step).error());
      }
      if (*step == storage::StepResult::done) {
        break;
      }
      auto id = stmt->required_text(0, "id");
      auto title = stmt->required_text(1, "title");
      auto updated_at = stmt->column_int64(2);
      if (!id || !title || !updated_at) {
        continue;
      }
      migrated_convs.push_back(LegacyConvRow{
          .id = std::move(*id),
          .title = std::move(*title),
          .updated_at_ms = *updated_at,
      });
    }
    if (auto drop = conn.execute("DROP TABLE desktop_conversations;"); !drop) {
      co_return std::unexpected(std::move(drop).error());
    }
  }

  if (auto exec = conn.execute(kSchemaSql); !exec) {
    co_return std::unexpected(std::move(exec).error());
  }

  // Incremental column upgrades on existing v2 tables.
  if (!conv_cols->empty() && !legacy_convs && !has_column(*conv_cols, "unread_count")) {
    if (auto alt = conn.execute("ALTER TABLE desktop_conversations ADD COLUMN unread_count INTEGER NOT NULL DEFAULT 0;");
        !alt) {
      co_return std::unexpected(std::move(alt).error());
    }
  }
  if (!routine_cols->empty() && !has_column(*routine_cols, "last_run_at_ms")) {
    if (auto alt = conn.execute("ALTER TABLE desktop_routines ADD COLUMN last_run_at_ms INTEGER NOT NULL DEFAULT 0;");
        !alt) {
      co_return std::unexpected(std::move(alt).error());
    }
  }
  if (!agent_cols->empty() && !has_column(*agent_cols, "display_name")) {
    if (auto alt = conn.execute("ALTER TABLE desktop_agents ADD COLUMN display_name TEXT NOT NULL DEFAULT '';"); !alt) {
      co_return std::unexpected(std::move(alt).error());
    }
  }
  if (!agent_cols->empty() && !has_column(*agent_cols, "appearance_spec")) {
    if (auto alt = conn.execute("ALTER TABLE desktop_agents ADD COLUMN appearance_spec TEXT NOT NULL DEFAULT '';");
        !alt) {
      co_return std::unexpected(std::move(alt).error());
    }
  }

  if (!migrated_convs.empty()) {
    auto ins_conv = conn.prepare(kUpsertConversationSql);
    if (!ins_conv) {
      co_return std::unexpected(std::move(ins_conv).error());
    }
    for (const auto& lc : migrated_convs) {
      if (auto r = ins_conv->reset(); !r) {
        co_return std::unexpected(std::move(r).error());
      }
      const std::string sid =
          core::parse_turn_id_hex(lc.id).has_value() ? lc.id : make_turn_id_hex_fallback(lc.updated_at_ms);
      std::string preview;
      if (const auto mit = migrated_msgs.find(lc.id); mit != migrated_msgs.end() && !mit->second.empty()) {
        const auto& last = mit->second.back();
        preview = last.is_user ? ("You: " + clip_preview_utf8(last.text)) : clip_preview_utf8(last.text);
      }
      if (auto bound = ins_conv->bind_all(lc.id,
                                          sid,
                                          lc.title.empty() ? std::string{"Imported chat"} : lc.title,
                                          static_cast<std::int64_t>(ConversationKind::pinned),
                                          std::string{"Oran"},
                                          std::string{"oran"},
                                          preview,
                                          std::string{},
                                          static_cast<std::int64_t>(0),
                                          false,
                                          serialize_members({CompanionId::oran}),
                                          lc.updated_at_ms);
          !bound) {
        co_return std::unexpected(std::move(bound).error());
      }
      if (auto done = ins_conv->expect_done("migrate_conversation"); !done) {
        co_return std::unexpected(std::move(done).error());
      }
    }
  }

  if (!migrated_msgs.empty()) {
    auto ins_msg = conn.prepare(kInsertMessageSql);
    if (!ins_msg) {
      co_return std::unexpected(std::move(ins_msg).error());
    }
    for (const auto& [cid, list] : migrated_msgs) {
      for (std::size_t seq = 0U; seq < list.size(); ++seq) {
        if (auto r = ins_msg->reset(); !r) {
          co_return std::unexpected(std::move(r).error());
        }
        if (auto bound = ins_msg->bind_all(cid, static_cast<std::int64_t>(seq), serialize_message(list[seq])); !bound) {
          co_return std::unexpected(std::move(bound).error());
        }
        if (auto done = ins_msg->expect_done("migrate_message"); !done) {
          co_return std::unexpected(std::move(done).error());
        }
      }
    }
  }

  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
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
    if (!id || !title || !trigger_desc || !schedule_label || !enabled || !icon_kind || !last_run || !last_run_at ||
        !conv_id) {
      continue;
    }
    out.push_back(RoutineView{
        .id = std::move(*id),
        .title = std::move(*title),
        .trigger_desc = std::move(*trigger_desc),
        .schedule_label = std::move(*schedule_label),
        .enabled = *enabled != 0,
        .icon_kind = icon_kind_from_int(*icon_kind),
        .last_run_at_ms = *last_run_at,
        .last_run_label = std::move(*last_run),
        .conversation_id = std::move(*conv_id),
    });
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_routine(RoutineView item, std::int64_t created_at_ms) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  auto cached = writer->statement_cache().acquire(writer->connection(), kUpsertRoutineSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  if (auto bound = cached->statement().bind_all(item.id,
                                                item.title,
                                                item.trigger_desc,
                                                item.schedule_label,
                                                item.enabled,
                                                static_cast<std::int64_t>(item.icon_kind),
                                                item.last_run_label,
                                                item.last_run_at_ms,
                                                item.conversation_id,
                                                created_at_ms);
      !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  if (auto done = cached->statement().expect_done("upsert_routine"); !done) {
    co_return std::unexpected(std::move(done).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
}

async::Awaitable<core::Result<void>> DesktopStore::update_routine_enabled(std::string id, bool enabled) {
  auto writer = co_await pool_->acquire_writer();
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

async::Awaitable<core::Result<void>> DesktopStore::update_routine_last_run(std::string id,
                                                                           std::string last_run_label,
                                                                           std::int64_t last_run_at_ms) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  auto cached = writer->statement_cache().acquire(writer->connection(), kUpdateRoutineLastRunSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  if (auto bound = cached->statement().bind_all(last_run_label, last_run_at_ms, id); !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  if (auto done = cached->statement().expect_done("update_routine_last_run"); !done) {
    co_return std::unexpected(std::move(done).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
}

async::Awaitable<core::Result<void>> DesktopStore::delete_routine(std::string id) {
  auto writer = co_await pool_->acquire_writer();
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
    if (!id || !session_id || !title || !kind || !subtitle || !avatar || !preview || !time_label || !unread_count ||
        !pinned || !members_json || !updated_at) {
      continue;
    }
    out.push_back(ConversationSummary{
        .id = std::move(*id),
        .session_id = std::move(*session_id),
        .title = std::move(*title),
        .kind = conv_kind_from_int(*kind),
        .subtitle = std::move(*subtitle),
        .avatar_companion = avatar->empty() ? std::nullopt : parse_companion_key(*avatar),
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
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  auto cached = writer->statement_cache().acquire(writer->connection(), kUpsertConversationSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  const std::string avatar =
      conv.avatar_companion.has_value() ? std::string{companion_key_str(*conv.avatar_companion)} : std::string{};
  if (auto bound = cached->statement().bind_all(conv.id,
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
      !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  if (auto done = cached->statement().expect_done("upsert_conversation"); !done) {
    co_return std::unexpected(std::move(done).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
}

async::Awaitable<core::Result<void>> DesktopStore::delete_conversation(std::string id) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  {
    auto del_msgs = writer->statement_cache().acquire(writer->connection(), kDeleteConversationMessagesSql);
    if (!del_msgs) {
      co_return std::unexpected(std::move(del_msgs).error());
    }
    if (auto bound = del_msgs->statement().bind_all(id); !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = del_msgs->statement().expect_done("delete_conversation_messages"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
  }
  {
    auto del_conv = writer->statement_cache().acquire(writer->connection(), kDeleteConversationSql);
    if (!del_conv) {
      co_return std::unexpected(std::move(del_conv).error());
    }
    if (auto bound = del_conv->statement().bind_all(id); !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = del_conv->statement().expect_done("delete_conversation"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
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
    if (!cid || !payload) {
      continue;
    }
    if (auto msg = deserialize_message(*payload)) {
      out[*cid].push_back(std::move(*msg));
    }
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::save_conversation_messages(std::string conversation_id,
                                                                              std::vector<ChatMessage> messages) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  {
    auto del = writer->statement_cache().acquire(writer->connection(), kDeleteConversationMessagesSql);
    if (!del) {
      co_return std::unexpected(std::move(del).error());
    }
    if (auto bound = del->statement().bind_all(conversation_id); !bound) {
      co_return std::unexpected(std::move(bound).error());
    }
    if (auto done = del->statement().expect_done("clear_conversation_messages"); !done) {
      co_return std::unexpected(std::move(done).error());
    }
  }
  {
    auto ins = writer->statement_cache().acquire(writer->connection(), kInsertMessageSql);
    if (!ins) {
      co_return std::unexpected(std::move(ins).error());
    }
    auto& stmt = ins->statement();
    for (std::size_t i = 0U; i < messages.size(); ++i) {
      if (auto reset_res = stmt.reset(); !reset_res) {
        co_return std::unexpected(std::move(reset_res).error());
      }
      if (auto bound = stmt.bind_all(conversation_id, static_cast<std::int64_t>(i), serialize_message(messages[i]));
          !bound) {
        co_return std::unexpected(std::move(bound).error());
      }
      if (auto done = stmt.expect_done("insert_message"); !done) {
        co_return std::unexpected(std::move(done).error());
      }
    }
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_message(std::string conversation_id,
                                                                  std::size_t seq,
                                                                  ChatMessage message) {
  std::vector<IndexedChatMessage> batch;
  batch.push_back(IndexedChatMessage{.seq = seq, .message = std::move(message)});
  co_return co_await upsert_messages(std::move(conversation_id), std::move(batch));
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_messages(std::string conversation_id,
                                                                   std::vector<IndexedChatMessage> messages) {
  if (messages.empty()) {
    co_return core::Result<void>{};
  }
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  {
    auto upsert = writer->statement_cache().acquire(writer->connection(), kUpsertMessageSql);
    if (!upsert) {
      co_return std::unexpected(std::move(upsert).error());
    }
    auto& stmt = upsert->statement();
    for (const auto& item : messages) {
      if (auto reset_res = stmt.reset(); !reset_res) {
        co_return std::unexpected(std::move(reset_res).error());
      }
      if (auto bound = stmt.bind_all(conversation_id,
                                     static_cast<std::int64_t>(item.seq),
                                     serialize_message(item.message));
          !bound) {
        co_return std::unexpected(std::move(bound).error());
      }
      if (auto done = stmt.expect_done("upsert_message"); !done) {
        co_return std::unexpected(std::move(done).error());
      }
    }
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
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
    if (!key || !model || !effort || !handbook || !display_name || !appearance_spec) {
      continue;
    }
    if (const auto id = parse_companion_key(*key)) {
      out.push_back(AgentOverrideRecord{
          .companion = *id,
          .assigned_model = std::move(*model),
          .reasoning_effort = effort_from_int(*effort),
          .handbook_excerpt = std::move(*handbook),
          .display_name = std::move(*display_name),
          .appearance_spec = std::move(*appearance_spec),
      });
    }
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_agent_override(AgentOverrideRecord override_rec) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  auto cached = writer->statement_cache().acquire(writer->connection(), kUpsertAgentOverrideSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  if (auto bound = cached->statement().bind_all(std::string{companion_key_str(override_rec.companion)},
                                                override_rec.assigned_model,
                                                static_cast<std::int64_t>(override_rec.reasoning_effort),
                                                override_rec.handbook_excerpt,
                                                override_rec.display_name,
                                                override_rec.appearance_spec);
      !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  if (auto done = cached->statement().expect_done("upsert_agent_override"); !done) {
    co_return std::unexpected(std::move(done).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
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
      continue;
    }
    if (auto thread = deserialize_thread(*payload)) {
      out.push_back(std::move(*thread));
    }
  }
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::upsert_coding_thread(CodingThreadView thread,
                                                                        std::int64_t updated_at_ms) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  auto cached = writer->statement_cache().acquire(writer->connection(), kUpsertCodingThreadSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  if (auto bound = cached->statement().bind_all(thread.id, serialize_thread(thread), updated_at_ms); !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  if (auto done = cached->statement().expect_done("upsert_coding_thread"); !done) {
    co_return std::unexpected(std::move(done).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
}

async::Awaitable<core::Result<void>> DesktopStore::delete_coding_thread(std::string id) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  auto cached = writer->statement_cache().acquire(writer->connection(), kDeleteCodingThreadSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  if (auto bound = cached->statement().bind_all(id); !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  if (auto done = cached->statement().expect_done("delete_coding_thread"); !done) {
    co_return std::unexpected(std::move(done).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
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
    if (!ts || !key || !tokens || !hatched || !cost || !hatched_cost) {
      continue;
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
  co_return out;
}

async::Awaitable<core::Result<void>> DesktopStore::insert_usage_event(UsageEventRecord record) {
  auto writer = co_await pool_->acquire_writer();
  if (!writer) {
    co_return std::unexpected(std::move(writer).error());
  }
  auto tx = storage::Transaction::begin(writer->connection());
  if (!tx) {
    co_return std::unexpected(std::move(tx).error());
  }
  auto cached = writer->statement_cache().acquire(writer->connection(), kInsertUsageEventSql);
  if (!cached) {
    co_return std::unexpected(std::move(cached).error());
  }
  if (auto bound = cached->statement().bind_all(record.timestamp_ms,
                                                std::string{companion_key_str(record.companion)},
                                                static_cast<std::int64_t>(record.tokens),
                                                static_cast<std::int64_t>(record.hatched_tokens),
                                                record.cost_usd,
                                                record.hatched_cost_usd);
      !bound) {
    co_return std::unexpected(std::move(bound).error());
  }
  if (auto done = cached->statement().expect_done("insert_usage_event"); !done) {
    co_return std::unexpected(std::move(done).error());
  }
  if (auto committed = tx->commit(); !committed) {
    co_return std::unexpected(std::move(committed).error());
  }
  co_return core::Result<void>{};
}

}  // namespace orangutan::vkui
