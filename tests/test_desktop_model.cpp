// tests/test_desktop_model.cpp — Durable SQLite persistence (`DesktopStore`) and
// `AgentBridge` lifecycle, session partitioning, and restart-recovery tests.

#define CATCH_CONFIG_MAIN

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <ranges>
#include <string>
#include <unordered_set>
#include <vector>

#include <asio/co_spawn.hpp>
#include <asio/use_future.hpp>
#include <catch2/catch_all.hpp>

#include <oran/async.hpp>
#include <oran/config.hpp>
#include <oran/core/error.hpp>
#include <oran/core/turn_id.hpp>
#include <oran/provider/system.hpp>
#include <oran/storage/pool.hpp>
#include <oran/storage/sqlite.hpp>

#include "doc/iui_ast.hpp"
#include "doc/markdown_ast.hpp"
#include "model/agent_bridge.hpp"
#include "model/bridge_format.hpp"
#include "model/desktop_store.hpp"
#include "model/prefs.hpp"
#include "reminders.hpp"
#include "text/text_shaping.hpp"

namespace orangutan::vkui::bridge_detail {
// Declared here rather than including `model/agent_bridge_internal.hpp` so tests
// stay decoupled from `AgentBridge::Impl` and its Asio/bootstrap internals.
[[nodiscard]] provider::Route
resolve_route_for_model(const config::Config& cfg, provider::Route base, std::string_view model);
}  // namespace orangutan::vkui::bridge_detail

namespace {

namespace fs = std::filesystem;
using namespace orangutan;
using namespace orangutan::vkui;

struct TempDir {
  fs::path path;

  explicit TempDir(std::string_view tag) {
    const auto id = core::generate_turn_id();
    const std::string suffix = id ? core::format_turn_id_hex(*id) : std::string{"fallback"};
    path = fs::temp_directory_path() / ("orangutan-" + std::string{tag} + "-" + suffix);
    fs::create_directories(path);
  }

  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
};

struct BridgeWatcher {
  std::mutex mu;
  std::condition_variable cv;
  bool woken{false};

  void attach(AgentBridge& bridge) {
    bridge.set_wake_callback([this]() {
      {
        std::lock_guard lock{mu};
        woken = true;
      }
      cv.notify_all();
    });
  }

  template <typename Pred>
  bool wait_until(AgentBridge& bridge, Pred pred, std::chrono::milliseconds timeout = std::chrono::milliseconds{5000}) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
      if (pred(*bridge.snapshot())) {
        return true;
      }
      std::unique_lock lock{mu};
      if (!cv.wait_until(lock, deadline, [this]() { return woken; })) {
        return pred(*bridge.snapshot());
      }
      woken = false;
    }
  }
};

}  // namespace

TEST_CASE("DesktopStore coexists with ReminderStore and persists conversations, messages, agents, threads, routines, "
          "and usage",
          "[unit][desktop-model][sqlite]") {
  TempDir tmp{"desktop-store"};
  async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 2}};
  REQUIRE(rt.start().has_value());

  auto pool = storage::Pool::open(rt.cpu_executor(),
                                  storage::PoolOptions{
                                      .path = (tmp.path / "personal.db").string(),
                                      .reader_count = 1,
                                      .statement_cache_capacity = 32,
                                  });
  REQUIRE(pool.has_value());

  personal::ReminderStore reminders{*pool};
  DesktopStore store{*pool};

  auto run = [&](auto awaitable) {
    return asio::co_spawn(rt.cpu_executor(), std::move(awaitable), asio::use_future).get();
  };

  // Migrating both stores on the same personal.db must succeed without schema_migrations conflict.
  REQUIRE(run(reminders.migrate()).has_value());
  REQUIRE(run(store.migrate()).has_value());
  REQUIRE(run(store.migrate()).has_value());  // idempotent

  // ReminderStore continues working untouched alongside DesktopStore.
  REQUIRE(run(reminders.add(personal::Reminder{
                  .id = "rem-1",
                  .title = "Check release build",
                  .due_at_ms = 1'700'000'000'000LL,
                  .completed = false,
                  .notified = false,
                  .created_at_ms = 1'699'999'000'000LL,
              }))
              .has_value());
  auto listed_rems = run(reminders.list());
  REQUIRE(listed_rems.has_value());
  REQUIRE(listed_rems->size() == 1U);

  // Conversations & messages round-trip, normalizing transient streaming=true -> false.
  const std::string sid_a = core::format_turn_id_hex(*core::generate_turn_id());
  const std::string sid_b = core::format_turn_id_hex(*core::generate_turn_id());

  REQUIRE(run(store.upsert_conversation(
                  ConversationSummary{
                      .id = "conv-a",
                      .session_id = sid_a,
                      .title = "Architecture Review",
                      .kind = ConversationKind::pinned,
                      .subtitle = "4 members",
                      .avatar_companion = CompanionId::oran,
                      .preview_text = "Oran: Looks clean",
                      .time_label = "09:15 AM",
                      .members = {CompanionId::oran, CompanionId::fern},
                      .pinned = true,
                  },
                  2000LL))
              .has_value());
  REQUIRE(run(store.upsert_conversation(
                  ConversationSummary{
                      .id = "conv-b",
                      .session_id = sid_b,
                      .title = "#vulkan",
                      .kind = ConversationKind::channel,
                      .subtitle = "2 members",
                      .avatar_companion = CompanionId::scout,
                      .preview_text = "Channel created",
                      .time_label = "09:10 AM",
                      .members = {CompanionId::scout, CompanionId::pebble},
                      .pinned = false,
                  },
                  1000LL))
              .has_value());

  std::vector<ChatMessage> msgs_a{
      ChatMessage{
          .id = "m-1",
          .is_user = true,
          .speaker = CompanionId::oran,
          .text = "Inspect ui.frag",
          .streaming = false,
          .kind = ChatItemKind::message,
          .timestamp_label = "09:14 AM",
          .attachments = {"apps/desktop-vk/shaders/ui.frag"},
      },
      ChatMessage{
          .id = "m-2",
          .is_user = false,
          .speaker = CompanionId::fern,
          .text = {},
          .streaming = true,
          .kind = ChatItemKind::tool_trace,
          .tool_name = "FileRead",
          .tool_summary = "apps/desktop-vk/shaders/ui.frag",
          .tool_output = "#version 450",
          .status = "running",
      },
      ChatMessage{
          .id = "m-3",
          .is_user = false,
          .speaker = CompanionId::oran,
          .text = "All SDF icons compile cleanly.",
          .streaming = true,
          .kind = ChatItemKind::message,
          .ctx_used_tokens = 4200U,
          .ctx_limit_tokens = 200000U,
          .cache_hit_pct = 94.5,
          .latency_ms = 310U,
          .reactions = {MessageReaction{.key = "thumbs_up", .count = 1U, .user_reacted = true}},
      },
  };
  REQUIRE(run(store.save_conversation_messages("conv-a", msgs_a)).has_value());
  REQUIRE(run(store.save_conversation_messages("conv-b",
                                               {ChatMessage{.id = "mb-1", .is_user = true, .text = "hi channel"}}))
              .has_value());

  auto convs = run(store.list_conversations());
  REQUIRE(convs.has_value());
  REQUIRE(convs->size() == 2U);
  REQUIRE((*convs)[0].id == "conv-a");  // pinned first
  REQUIRE((*convs)[0].session_id == sid_a);
  REQUIRE((*convs)[0].pinned);
  REQUIRE((*convs)[0].members == std::vector<CompanionId>{CompanionId::oran, CompanionId::fern});

  auto all_msgs = run(store.load_all_messages());
  REQUIRE(all_msgs.has_value());
  REQUIRE(all_msgs->at("conv-a").size() == 3U);
  REQUIRE(all_msgs->at("conv-a")[0].attachments == std::vector<std::string>{"apps/desktop-vk/shaders/ui.frag"});
  REQUIRE_FALSE(all_msgs->at("conv-a")[1].streaming);
  REQUIRE(all_msgs->at("conv-a")[1].status == "done");  // transient running normalized
  REQUIRE_FALSE(all_msgs->at("conv-a")[2].streaming);
  REQUIRE(all_msgs->at("conv-a")[2].reactions.size() == 1U);
  REQUIRE(all_msgs->at("conv-a")[2].reactions[0].key == "thumbs_up");

  // Deleting conv-b cascades to desktop_messages while leaving conv-a intact.
  REQUIRE(run(store.delete_conversation("conv-b")).has_value());
  auto convs_after_del = run(store.list_conversations());
  REQUIRE(convs_after_del.has_value());
  REQUIRE(convs_after_del->size() == 1U);
  auto msgs_after_del = run(store.load_all_messages());
  REQUIRE(msgs_after_del.has_value());
  REQUIRE_FALSE(msgs_after_del->contains("conv-b"));
  REQUIRE(msgs_after_del->at("conv-a").size() == 3U);

  // Per-agent override round-trip.
  REQUIRE(run(store.upsert_agent_override(AgentOverrideRecord{
                  .companion = CompanionId::fern,
                  .assigned_model = "claude-opus-4-6",
                  .reasoning_effort = ReasoningEffort::xhigh,
                  .handbook_excerpt = "Prefer analytical SDFs.",
              }))
              .has_value());
  auto overrides = run(store.list_agent_overrides());
  REQUIRE(overrides.has_value());
  REQUIRE(overrides->size() == 1U);
  REQUIRE((*overrides)[0].companion == CompanionId::fern);
  REQUIRE((*overrides)[0].assigned_model == "claude-opus-4-6");
  REQUIRE((*overrides)[0].reasoning_effort == ReasoningEffort::xhigh);
  REQUIRE((*overrides)[0].handbook_excerpt == "Prefer analytical SDFs.");

  // Coding threads normalize transient running -> waiting_on_you and support delete.
  REQUIRE(run(store.upsert_coding_thread(
                  CodingThreadView{
                      .id = "ct-1",
                      .title = "Verify SDF icons",
                      .summary = "In progress",
                      .status = CodingThreadStatus::running,
                      .assignee = CompanionId::fern,
                      .conversation_id = "conv-a",
                  },
                  5000LL))
              .has_value());
  auto threads = run(store.list_coding_threads());
  REQUIRE(threads.has_value());
  REQUIRE(threads->size() == 1U);
  REQUIRE((*threads)[0].status == CodingThreadStatus::waiting_on_you);
  REQUIRE(run(store.delete_coding_thread("ct-1")).has_value());
  REQUIRE(run(store.list_coding_threads())->empty());

  // Routines update_routine_last_run + enable toggle.
  REQUIRE(run(store.upsert_routine(
                  RoutineView{
                      .id = "rt-1",
                      .title = "Nightly CI",
                      .trigger_desc = "Run xmake test",
                      .schedule_label = "Daily",
                      .enabled = true,
                      .icon_kind = RoutineIconKind::clock,
                      .last_run_label = "Never",
                      .conversation_id = "conv-a",
                  },
                  1000LL))
              .has_value());
  REQUIRE(run(store.update_routine_last_run("rt-1", "10:30 PM")).has_value());
  REQUIRE(run(store.update_routine_enabled("rt-1", false)).has_value());
  auto routines = run(store.list_routines());
  REQUIRE(routines.has_value());
  REQUIRE(routines->size() == 1U);
  REQUIRE((*routines)[0].last_run_label == "10:30 PM");
  REQUIRE_FALSE((*routines)[0].enabled);

  // Usage events filter strictly by since_ms.
  REQUIRE(run(store.insert_usage_event(UsageEventRecord{.timestamp_ms = 1000LL,
                                                        .companion = CompanionId::oran,
                                                        .tokens = 100U,
                                                        .cost_usd = 0.01}))
              .has_value());
  REQUIRE(run(store.insert_usage_event(UsageEventRecord{.timestamp_ms = 9000LL,
                                                        .companion = CompanionId::scout,
                                                        .tokens = 500U,
                                                        .cost_usd = 0.05}))
              .has_value());
  auto recent_usage = run(store.list_usage_events(5000LL));
  REQUIRE(recent_usage.has_value());
  REQUIRE(recent_usage->size() == 1U);
  REQUIRE((*recent_usage)[0].companion == CompanionId::scout);
  REQUIRE((*recent_usage)[0].tokens == 500U);

  REQUIRE(rt.stop_and_join().has_value());
}

TEST_CASE("AgentBridge assigns unique valid TurnId sessions to all DMs and recovers full state across restarts",
          "[integration][desktop-model][bridge]") {
  TempDir workspace{"desktop-ws"};
  TempDir state{"desktop-state"};

  // Create a workspace file to test context attachment.
  {
    std::ofstream ofs{workspace.path / "NOTES.md"};
    ofs << "# Workspace Notes\nVulkan validation must stay at 0 errors.\n";
  }

  std::string custom_conv_id;
  std::string channel_id;
  std::string note_id;

  // Session 1: boot bridge, exercise real workflows, verify state, and shut down cleanly.
  {
    AgentBridge bridge;
    BridgeWatcher watcher;
    watcher.attach(bridge);
    std::string err;
    REQUIRE(bridge.start(
        AgentBridgeOptions{
            .workspace_path = workspace.path.string(),
            .state_dir = state.path.string(),
            .demo_mode = true,
        },
        err));

    // Wait for initial DB migration + refresh to complete.
    auto snap0 = bridge.snapshot();
    // Clean single-lead workspace conversation seeded on fresh start (no fixed preset teammate DMs).
    REQUIRE(snap0->conversations.size() == 1U);

    // Every seeded conversation must have a unique, parseable hex TurnId session_id.
    std::unordered_set<std::string> seen_sids;
    for (const auto& c : snap0->conversations) {
      INFO("conv=" << c.id << " session_id=" << c.session_id);
      REQUIRE_FALSE(c.session_id.empty());
      REQUIRE(core::parse_turn_id_hex(c.session_id).has_value());
      REQUIRE(seen_sids.insert(c.session_id).second);
    }

    // Create, rename, and pin a new conversation.
    custom_conv_id = bridge.new_conversation();
    REQUIRE_FALSE(custom_conv_id.empty());
    bridge.rename_conversation(custom_conv_id, "Release Prep");
    bridge.toggle_pin_conversation(custom_conv_id);

    // Send a message with an attached workspace file and wait deterministically for demo turn completion.
    REQUIRE(bridge.send_message_with_context("Review attached notes", {}, {}, {"NOTES.md"}));
    REQUIRE(watcher.wait_until(bridge, [&](const AgentSnapshot& s) {
      return !s.busy && s.messages.size() >= 2U && !s.messages.back().streaming && !s.messages.back().text.empty();
    }));

    const auto after_send = bridge.snapshot();
    REQUIRE(after_send->messages.front().attachments == std::vector<std::string>{"NOTES.md"});
    const std::string first_assistant_id = after_send->messages.back().id;

    // Real inspect_session() populates active_session_context with persisted transcript counts.
    REQUIRE(watcher.wait_until(bridge, [](const AgentSnapshot& s) {
      return s.active_session_context.valid && s.active_session_context.saved_messages >= 2;
    }));

    // Regenerate replaces the latest assistant message cleanly while preserving the user message & attachments.
    REQUIRE(bridge.regenerate_last_response());
    REQUIRE(watcher.wait_until(bridge, [&](const AgentSnapshot& s) {
      return !s.busy && s.messages.size() >= 2U && s.messages.back().id != first_assistant_id &&
             !s.messages.back().streaming && !s.messages.back().text.empty();
    }));
    REQUIRE(bridge.snapshot()->messages.front().attachments == std::vector<std::string>{"NOTES.md"});

    // Create custom channel with specific companion members.
    channel_id = bridge.create_channel("#shaders", {CompanionId::fern, CompanionId::pebble});
    REQUIRE_FALSE(channel_id.empty());

    // Update Fern's per-agent config (persisted to desktop_agents).
    bridge.update_agent_config(CompanionId::fern,
                               "claude-opus-4-6",
                               ReasoningEffort::xhigh,
                               "Keep shaders branch-lean.");

    // Add and then edit a Memory note (moving scope from personal -> shared).
    bridge.add_memory_note("Design Rule", "Keep generous whitespace.", "personal");
    REQUIRE(watcher.wait_until(bridge, [](const AgentSnapshot& s) { return !s.notes.empty(); }));
    note_id = bridge.snapshot()->notes.front().id;
    bridge.update_memory_note(note_id, "Design Rule v2", "Generous whitespace & calm contrast.", "shared", "personal");
    REQUIRE(watcher.wait_until(bridge, [&](const AgentSnapshot& s) {
      return std::ranges::any_of(s.notes, [&](const MemoryNoteView& n) {
        return n.id == note_id && n.title == "Design Rule v2" && n.scope == "shared";
      });
    }));

    // Add and run a coding thread, verifying it settles with markdown output.
    bridge.add_coding_thread("Audit shader icons", CompanionId::fern, "Verify new icons");
    const std::string thread_id = bridge.snapshot()->coding_threads.front().id;
    REQUIRE(bridge.run_coding_thread(thread_id));
    REQUIRE(watcher.wait_until(bridge, [&](const AgentSnapshot& s) {
      if (s.busy)
        return false;
      const auto it = std::ranges::find(s.coding_threads, thread_id, &CodingThreadView::id);
      return it != s.coding_threads.end() && it->status == CodingThreadStatus::settled && !it->detail_markdown.empty();
    }));

    // Add a routine and wait for SQLite persistence.
    bridge.add_routine("Daily Check", "Summarize workspace health", "Daily");
    REQUIRE(watcher.wait_until(bridge, [](const AgentSnapshot& s) { return !s.routines.empty(); }));

    // Allow queued async DB writes on strand/cpu pool to commit before stopping.
    bridge.stop();
  }

  // Session 2: fresh AgentBridge on the same state_dir recovers persisted state from SQLite.
  {
    AgentBridge bridge;
    BridgeWatcher watcher;
    watcher.attach(bridge);
    std::string err;
    REQUIRE(bridge.start(
        AgentBridgeOptions{
            .workspace_path = workspace.path.string(),
            .state_dir = state.path.string(),
            .demo_mode = true,
        },
        err));

    REQUIRE(watcher.wait_until(bridge, [&](const AgentSnapshot& s) {
      const bool has_conv =
          std::ranges::any_of(s.conversations, [&](const ConversationSummary& c) { return c.id == custom_conv_id; });
      const bool has_note = !s.notes.empty();
      const bool has_routine = !s.routines.empty();
      return has_conv && has_note && has_routine;
    }));

    const auto recovered = bridge.snapshot();
    const auto conv_it = std::ranges::find(recovered->conversations, custom_conv_id, &ConversationSummary::id);
    REQUIRE(conv_it != recovered->conversations.end());
    REQUIRE(conv_it->title == "Release Prep");
    REQUIRE(conv_it->pinned);

    const auto ch_it = std::ranges::find(recovered->conversations, channel_id, &ConversationSummary::id);
    REQUIRE(ch_it != recovered->conversations.end());
    REQUIRE(ch_it->members == std::vector<CompanionId>{CompanionId::fern, CompanionId::pebble});

    // Switching to recovered conversation restores its messages & attachment pills.
    bridge.select_conversation(custom_conv_id);
    const auto after_sel = bridge.snapshot();
    REQUIRE(after_sel->messages.size() >= 2U);
    REQUIRE(after_sel->messages.front().attachments == std::vector<std::string>{"NOTES.md"});

    // Per-agent override survived restart.
    const auto fern_it = std::ranges::find(after_sel->agents, CompanionId::fern, &AgentMemberState::id);
    REQUIRE(fern_it != after_sel->agents.end());
    REQUIRE(fern_it->assigned_model == "claude-opus-4-6");
    REQUIRE(fern_it->reasoning_effort == ReasoningEffort::xhigh);
    REQUIRE(fern_it->handbook_excerpt == "Keep shaders branch-lean.");

    // Edited memory note survived restart in shared scope.
    const auto note_it = std::ranges::find(after_sel->notes, note_id, &MemoryNoteView::id);
    REQUIRE(note_it != after_sel->notes.end());
    REQUIRE(note_it->title == "Design Rule v2");
    REQUIRE(note_it->scope == "shared");

    // Coding thread survived restart.
    REQUIRE_FALSE(after_sel->coding_threads.empty());
    REQUIRE(after_sel->coding_threads.front().title == "Audit shader icons");
    REQUIRE(after_sel->coding_threads.front().status == CodingThreadStatus::settled);

    // Usage telemetry survived restart.
    REQUIRE(after_sel->usage.range_7d.grand_total_tokens > 0U);

    bridge.stop();
  }
}

TEST_CASE("resolve_route_for_model updates both primary profile and model across configured providers",
          "[unit][desktop-model][routing]") {
  constexpr std::string_view kConfigJson = R"({
    "profiles": {
      "anthropic-primary": {
        "provider": "anthropic",
        "protocol": "anthropic_messages",
        "model": "claude-opus-4-6",
        "base_url": "https://api.anthropic.com",
        "api_key_env": "ANTHROPIC_API_KEY"
      },
      "openai-fallback": {
        "provider": "openai",
        "protocol": "openai_responses",
        "model": "gpt-5.4",
        "base_url": "https://api.openai.com/v1",
        "api_key_env": "OPENAI_API_KEY"
      }
    },
    "routes": {
      "default": {
        "primary": "anthropic-primary",
        "fallbacks": ["openai-fallback"]
      }
    }
  })";

  auto cfg_res = config::Config::parse(kConfigJson);
  REQUIRE(cfg_res.has_value());

  provider::Route base{};
  base.primary.profile = "anthropic-primary";
  base.primary.model = "claude-opus-4-6";
  provider::ModelTarget fb{};
  fb.profile = "openai-fallback";
  fb.model = "gpt-5.4";
  base.fallbacks.push_back(std::move(fb));

  // Switching to another profile's model promotes that profile to primary and demotes the old primary to fallback.
  const provider::Route switched = bridge_detail::resolve_route_for_model(*cfg_res, base, "gpt-5.4");
  REQUIRE(switched.primary.profile == "openai-fallback");
  REQUIRE(switched.primary.model == "gpt-5.4");
  REQUIRE(switched.fallbacks.size() == 1U);
  REQUIRE(switched.fallbacks[0].profile == "anthropic-primary");
  REQUIRE(switched.fallbacks[0].model == "claude-opus-4-6");

  // Switching back restores anthropic-primary as primary with openai-fallback intact.
  const provider::Route restored = bridge_detail::resolve_route_for_model(*cfg_res, switched, "claude-opus-4-6");
  REQUIRE(restored.primary.profile == "anthropic-primary");
  REQUIRE(restored.primary.model == "claude-opus-4-6");
  REQUIRE(restored.fallbacks.size() == 1U);
  REQUIRE(restored.fallbacks[0].profile == "openai-fallback");

  // Unlisted custom model keeps the active primary profile.
  const provider::Route custom = bridge_detail::resolve_route_for_model(*cfg_res, base, "claude-custom-preview");
  REQUIRE(custom.primary.profile == "anthropic-primary");
  REQUIRE(custom.primary.model == "claude-custom-preview");
}

TEST_CASE("extract_file_diff_excerpt and companion_for_team_member project real file diffs and specialist roles",
          "[unit][desktop-model][telemetry]") {
  const std::string edit_diff = bridge_detail::extract_file_diff_excerpt(
      "FileEdit",
      R"({"path":"src/foo.cpp","old_string":"int a = 1;","new_string":"int a = 2;\nint b = 3;"})");
  REQUIRE(edit_diff.contains("- int a = 1;"));
  REQUIRE(edit_diff.contains("+ int a = 2;"));
  REQUIRE(edit_diff.contains("+ int b = 3;"));

  const std::string write_diff =
      bridge_detail::extract_file_diff_excerpt("FileWrite", R"({"path":"NOTES.md","content":"# Title\nBody"})");
  REQUIRE(write_diff.contains("+ # Title"));
  REQUIRE(write_diff.contains("+ Body"));

  REQUIRE(bridge_detail::extract_file_diff_excerpt("ShellExec", R"({"command":"ls"})").empty());

  REQUIRE(bridge_detail::companion_for_team_member("fern", CompanionId::oran) == CompanionId::fern);
  const CompanionId spec_a = bridge_detail::companion_for_team_member("shader-auditor", CompanionId::oran);
  const CompanionId spec_b = bridge_detail::companion_for_team_member("shader-auditor", CompanionId::oran);
  REQUIRE(spec_a == spec_b);
}

TEST_CASE("kDesktopIntelligentUiGuidance documents all six canonical ui:* blocks with editorial restraint",
          "[unit][desktop-model][prompt]") {
  const std::string_view guidance = bridge_detail::kDesktopIntelligentUiGuidance;
  REQUIRE_FALSE(guidance.empty());
  REQUIRE(guidance.contains("ui:metrics"));
  REQUIRE(guidance.contains("ui:chart"));
  REQUIRE(guidance.contains("ui:tabs"));
  REQUIRE(guidance.contains("ui:steps"));
  REQUIRE(guidance.contains("ui:cards"));
  REQUIRE(guidance.contains("ui:actions"));
  REQUIRE(guidance.contains("bar|hbar|line|area|donut"));
  REQUIRE(guidance.contains("send|prefill|open_file|copy|open_url"));
  REQUIRE(guidance.contains("Editorial restraint"));
  REQUIRE(guidance.contains("never fabricate"));
  REQUIRE(guidance.contains("<details><summary>"));
}

TEST_CASE("Showcase room-iui covers all six ui:* kinds, implicit upgrades, and lossless apply_showcase_stream_cut",
          "[unit][desktop-model][showcase]") {
  AgentBridge bridge;
  bridge.seed_showcase_state();

  const auto snap0 = bridge.snapshot();
  const auto room_it = std::ranges::find(snap0->conversations, std::string{"room-iui"}, &ConversationSummary::id);
  REQUIRE(room_it != snap0->conversations.end());
  REQUIRE(room_it->title == "Intelligent UI Lab");
  REQUIRE(room_it->pinned);
  REQUIRE(room_it->kind == ConversationKind::pinned);

  bridge.select_conversation("room-iui");
  const auto snap_iui = bridge.snapshot();
  REQUIRE(snap_iui->active_conversation_id == "room-iui");
  REQUIRE(snap_iui->messages.size() >= 2U);
  REQUIRE(snap_iui->active_session_context.valid);
  REQUIRE_FALSE(snap_iui->recalled_notes.empty());
  REQUIRE_FALSE(snap_iui->touched_files.empty());

  const ChatMessage& briefing = snap_iui->messages.back();
  REQUIRE(briefing.id == "iui-fern-1");
  REQUIRE_FALSE(briefing.is_user);
  REQUIRE_FALSE(briefing.text.empty());

  const md::Document doc = md::parse(briefing.text);
  std::unordered_set<iui::IuiKind> seen_iui_kinds;
  std::unordered_set<iui::ChartKind> seen_chart_kinds;
  bool has_filterable_table = false;
  bool has_task_list = false;
  bool has_details = false;
  bool has_titled_diff = false;
  bool has_footnote_def = false;

  for (const md::BlockNode& bn : doc.blocks) {
    if (const auto* cb = bn.as<md::CodeBlock>()) {
      if (iui::is_iui_fence_language(cb->language)) {
        const iui::IuiBlock parsed = iui::parse_iui(cb->language, cb->code);
        REQUIRE(parsed.valid());
        seen_iui_kinds.insert(parsed.kind);
        if (const auto* ch = std::get_if<iui::ChartBlock>(&parsed.data)) {
          seen_chart_kinds.insert(ch->chart_kind);
        }
      } else if (cb->language == "diff" && !cb->title.empty()) {
        has_titled_diff = true;
      }
    } else if (const auto* tbl = bn.as<md::Table>()) {
      if (tbl->rows.size() >= 6U) {
        has_filterable_table = true;
      }
    } else if (const auto* lst = bn.as<md::List>()) {
      const auto task_items =
          std::ranges::count_if(lst->items, [](const md::ListItem& it) { return it.checked.has_value(); });
      if (task_items >= 2) {
        has_task_list = true;
      }
    } else if (bn.is<md::DetailsBlock>()) {
      has_details = true;
    } else if (bn.is<md::FootnoteDef>()) {
      has_footnote_def = true;
    }
  }

  REQUIRE(seen_iui_kinds.contains(iui::IuiKind::metrics));
  REQUIRE(seen_iui_kinds.contains(iui::IuiKind::chart));
  REQUIRE(seen_iui_kinds.contains(iui::IuiKind::tabs));
  REQUIRE(seen_iui_kinds.contains(iui::IuiKind::steps));
  REQUIRE(seen_iui_kinds.contains(iui::IuiKind::cards));
  REQUIRE(seen_iui_kinds.contains(iui::IuiKind::actions));
  REQUIRE(seen_chart_kinds.contains(iui::ChartKind::bar));
  REQUIRE(seen_chart_kinds.contains(iui::ChartKind::area));
  REQUIRE(seen_chart_kinds.contains(iui::ChartKind::donut));
  REQUIRE(has_filterable_table);
  REQUIRE(has_task_list);
  REQUIRE(has_details);
  REQUIRE(has_titled_diff);
  REQUIRE(has_footnote_def);

  // apply_showcase_stream_cut truncates active conversation ("room-iui") cleanly on UTF-8 boundaries and restores
  // at 1.0F.
  const std::string full_text = briefing.text;

  auto is_valid_utf8 = [](std::string_view sv) noexcept {
    std::size_t pos = 0U;
    while (pos < sv.size()) {
      const std::size_t len = decode_utf8_codepoint(sv, pos).len;
      if (len == 0U || pos + len > sv.size()) {
        return false;
      }
      pos += len;
    }
    return true;
  };

  bridge.apply_showcase_stream_cut(0.35F);
  const auto snap_cut1 = bridge.snapshot();
  REQUIRE(snap_cut1->active_conversation_id == "room-iui");
  REQUIRE(snap_cut1->busy);
  REQUIRE(snap_cut1->messages.back().id == "iui-fern-1");
  REQUIRE(snap_cut1->messages.back().streaming);
  const std::string cut1_text = snap_cut1->messages.back().text;
  REQUIRE_FALSE(cut1_text.empty());
  REQUIRE(cut1_text.size() < full_text.size());
  REQUIRE(full_text.starts_with(cut1_text));
  REQUIRE(is_valid_utf8(cut1_text));

  bridge.apply_showcase_stream_cut(0.68F);
  const auto snap_cut2 = bridge.snapshot();
  const std::string cut2_text = snap_cut2->messages.back().text;
  REQUIRE(cut2_text.size() > cut1_text.size());
  REQUIRE(cut2_text.size() < full_text.size());
  REQUIRE(full_text.starts_with(cut2_text));
  REQUIRE(is_valid_utf8(cut2_text));

  bridge.apply_showcase_stream_cut(1.0F);
  const auto snap_restored = bridge.snapshot();
  REQUIRE(snap_restored->messages.back().id == "iui-fern-1");
  REQUIRE(snap_restored->messages.back().text == full_text);

  // Regression: seed_showcase_state() must unconditionally register and activate "room-desktop" even after start()
  // initializes a generated conversation ID (matching CLI `--showcase --conversation room-desktop`).
  {
    TempDir ws{"showcase-rd-ws"};
    TempDir st{"showcase-rd-state"};
    AgentBridge started_bridge;
    std::string err;
    REQUIRE(started_bridge.start(
        AgentBridgeOptions{
            .workspace_path = ws.path.string(),
            .state_dir = st.path.string(),
            .demo_mode = true,
        },
        err));
    const auto pre_snap = started_bridge.snapshot();
    REQUIRE_FALSE(pre_snap->active_conversation_id.empty());
    REQUIRE(pre_snap->active_conversation_id != "room-desktop");

    started_bridge.seed_showcase_state();
    const auto seeded = started_bridge.snapshot();
    REQUIRE(seeded->active_conversation_id == "room-desktop");
    REQUIRE(std::ranges::any_of(seeded->conversations,
                                [](const ConversationSummary& c) { return c.id == "room-desktop"; }));
    started_bridge.select_conversation("room-iui");
    REQUIRE(started_bridge.snapshot()->active_conversation_id == "room-iui");
    started_bridge.select_conversation("room-desktop");
    const auto back_rd = started_bridge.snapshot();
    REQUIRE(back_rd->active_conversation_id == "room-desktop");
    REQUIRE_FALSE(back_rd->messages.empty());
    started_bridge.stop();
  }
}

TEST_CASE("DesktopStore upsert_message and upsert_messages persist incrementally without erasing siblings",
          "[unit][desktop-model][sqlite]") {
  TempDir tmp{"desktop-store-incremental"};
  const std::string db_path = (tmp.path / "personal.db").string();

  // Phase 1: open DB, seed two conversations, and perform single & batch incremental upserts.
  {
    async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 2}};
    REQUIRE(rt.start().has_value());

    auto pool = storage::Pool::open(rt.cpu_executor(),
                                    storage::PoolOptions{
                                        .path = db_path,
                                        .reader_count = 1,
                                        .statement_cache_capacity = 32,
                                    });
    REQUIRE(pool.has_value());

    DesktopStore store{*pool};
    auto run = [&rt](auto awaitable) {
      return asio::co_spawn(rt.cpu_executor(), std::move(awaitable), asio::use_future).get();
    };

    REQUIRE(run(store.migrate()).has_value());
    const std::string sid_a = core::format_turn_id_hex(*core::generate_turn_id());
    const std::string sid_b = core::format_turn_id_hex(*core::generate_turn_id());
    REQUIRE(run(store.upsert_conversation(ConversationSummary{.id = "conv-inc", .session_id = sid_a, .title = "Inc"},
                                          1000LL))
                .has_value());
    REQUIRE(run(store.upsert_conversation(ConversationSummary{.id = "conv-sib", .session_id = sid_b, .title = "Sib"},
                                          1000LL))
                .has_value());

    REQUIRE(run(store.save_conversation_messages("conv-inc",
                                                 {
                                                     ChatMessage{.id = "m-0", .is_user = true, .text = "initial 0"},
                                                     ChatMessage{.id = "m-1", .is_user = false, .text = "initial 1"},
                                                     ChatMessage{.id = "m-2", .is_user = false, .text = "initial 2"},
                                                 }))
                .has_value());
    REQUIRE(run(store.save_conversation_messages(
                    "conv-sib",
                    {ChatMessage{.id = "sib-0", .is_user = true, .text = "sibling stays intact"}}))
                .has_value());

    // Single-row in-place upsert on seq 1 updates only row 1 and normalizes streaming=true -> false.
    REQUIRE(run(store.upsert_message(
                    "conv-inc",
                    1U,
                    ChatMessage{
                        .id = "m-1",
                        .is_user = false,
                        .text = "updated 1",
                        .streaming = true,
                        .reactions = {MessageReaction{.key = "sparkles", .count = 2U, .user_reacted = true}},
                    }))
                .has_value());

    auto after_single = run(store.load_all_messages());
    REQUIRE(after_single.has_value());
    REQUIRE(after_single->at("conv-inc").size() == 3U);
    REQUIRE(after_single->at("conv-inc")[0].text == "initial 0");
    REQUIRE(after_single->at("conv-inc")[1].text == "updated 1");
    REQUIRE_FALSE(after_single->at("conv-inc")[1].streaming);
    REQUIRE(after_single->at("conv-inc")[1].reactions.size() == 1U);
    REQUIRE(after_single->at("conv-inc")[1].reactions[0].key == "sparkles");
    REQUIRE(after_single->at("conv-inc")[2].text == "initial 2");
    REQUIRE(after_single->at("conv-sib").size() == 1U);
    REQUIRE(after_single->at("conv-sib")[0].text == "sibling stays intact");

    // Append seq 3 via upsert_message without touching seqs 0..2.
    REQUIRE(run(store.upsert_message("conv-inc", 3U, ChatMessage{.id = "m-3", .is_user = true, .text = "appended 3"}))
                .has_value());

    // Batch upsert updates seq 0 & seq 2 and appends seq 4 in one transaction while leaving seq 1 & seq 3 untouched.
    REQUIRE(run(store.upsert_messages(
                    "conv-inc",
                    {
                        IndexedChatMessage{.seq = 0U,
                                           .message = ChatMessage{.id = "m-0", .is_user = true, .text = "batch 0"}},
                        IndexedChatMessage{.seq = 2U,
                                           .message = ChatMessage{.id = "m-2", .is_user = false, .text = "batch 2"}},
                        IndexedChatMessage{.seq = 4U,
                                           .message = ChatMessage{.id = "m-4", .is_user = false, .text = "batch 4"}},
                    }))
                .has_value());

    // Empty batch is a clean no-op.
    REQUIRE(run(store.upsert_messages("conv-inc", {})).has_value());

    REQUIRE(rt.stop_and_join().has_value());
  }

  // Phase 2: reopen SQLite pool from disk and verify every incremental write survived reload.
  {
    async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 1}};
    REQUIRE(rt.start().has_value());

    auto pool = storage::Pool::open(rt.cpu_executor(),
                                    storage::PoolOptions{
                                        .path = db_path,
                                        .reader_count = 1,
                                        .statement_cache_capacity = 16,
                                    });
    REQUIRE(pool.has_value());

    DesktopStore store{*pool};
    auto loaded = asio::co_spawn(rt.cpu_executor(), store.load_all_messages(), asio::use_future).get();
    REQUIRE(loaded.has_value());

    const auto& inc = loaded->at("conv-inc");
    REQUIRE(inc.size() == 5U);
    REQUIRE(inc[0].id == "m-0");
    REQUIRE(inc[0].text == "batch 0");
    REQUIRE(inc[1].id == "m-1");
    REQUIRE(inc[1].text == "updated 1");
    REQUIRE(inc[1].reactions.size() == 1U);
    REQUIRE(inc[2].id == "m-2");
    REQUIRE(inc[2].text == "batch 2");
    REQUIRE(inc[3].id == "m-3");
    REQUIRE(inc[3].text == "appended 3");
    REQUIRE(inc[4].id == "m-4");
    REQUIRE(inc[4].text == "batch 4");

    const auto& sib = loaded->at("conv-sib");
    REQUIRE(sib.size() == 1U);
    REQUIRE(sib[0].id == "sib-0");
    REQUIRE(sib[0].text == "sibling stays intact");

    REQUIRE(rt.stop_and_join().has_value());
  }
}

TEST_CASE("Lead agent customization, instruction clear, and undo restores persist cleanly",
          "[unit][desktop-model][sqlite]") {
  TempDir ws{"lead-custom-ws"};
  TempDir st{"lead-custom-state"};

  // Set then clear handbook instructions, customize the lead name and appearance,
  // and verify undo-restore persistence across restart.
  const MascotAppearance custom_app{
      .shape = CompanionId::owl,
      .palette = MascotPalette::violet,
      .accessory = MascotAccessory::crown,
      .behavior = MascotBehavior::playful,
  };
  std::string restored_conv_id;
  std::string restored_thread_id;
  {
    AgentBridge bridge;
    std::string err;
    REQUIRE(bridge.start(
        AgentBridgeOptions{
            .workspace_path = ws.path.string(),
            .state_dir = st.path.string(),
            .demo_mode = true,
        },
        err));

    bridge.update_agent_config(CompanionId::oran,
                               "claude-sonnet-4-6",
                               ReasoningEffort::high,
                               std::string{"initial instruction"});
    const auto s0 = bridge.snapshot();
    REQUIRE(s0->agents.size() == 1U);
    REQUIRE(s0->agents[0].handbook_excerpt == "initial instruction");

    // Customize Lead Agent name + combinatorial appearance + clear handbook to empty string!
    bridge.update_agent_config(CompanionId::oran,
                               "claude-opus-4-6",
                               ReasoningEffort::xhigh,
                               std::string{},
                               std::string{"Nova"},
                               custom_app);
    const auto s1 = bridge.snapshot();
    REQUIRE(s1->agents.size() == 1U);
    REQUIRE(s1->agents[0].name == "Nova");
    REQUIRE(s1->agents[0].appearance == custom_app);
    REQUIRE(s1->agents[0].handbook_excerpt.empty());
    REQUIRE(s1->agents[0].assigned_model == "claude-opus-4-6");
    REQUIRE(s1->agents[0].reasoning_effort == ReasoningEffort::xhigh);

    // Delete & Undo restore a conversation and a coding thread.
    bridge.create_channel("#undo-room", {CompanionId::oran});
    const auto s_chan = bridge.snapshot();
    const auto chan_it = std::ranges::find_if(s_chan->conversations,
                                              [](const ConversationSummary& c) { return c.title == "#undo-room"; });
    REQUIRE(chan_it != s_chan->conversations.end());
    const ConversationSummary saved_conv = *chan_it;
    restored_conv_id = saved_conv.id;
    const auto saved_msgs = s_chan->messages;

    bridge.delete_conversation(saved_conv.id);
    REQUIRE_FALSE(std::ranges::any_of(bridge.snapshot()->conversations,
                                      [&](const ConversationSummary& c) { return c.id == saved_conv.id; }));
    bridge.restore_conversation(saved_conv, saved_msgs);
    REQUIRE(std::ranges::any_of(bridge.snapshot()->conversations, [&](const ConversationSummary& c) {
      return c.id == saved_conv.id && c.title == "#undo-room";
    }));

    bridge.add_coding_thread("Verify Undo thread", CompanionId::oran, "summary");
    const auto s_thr = bridge.snapshot();
    REQUIRE(s_thr->coding_threads.size() == 1U);
    const CodingThreadView saved_thr = s_thr->coding_threads.front();
    restored_thread_id = saved_thr.id;
    bridge.delete_coding_thread(saved_thr.id);
    REQUIRE(bridge.snapshot()->coding_threads.empty());
    bridge.restore_coding_thread(saved_thr);
    REQUIRE(bridge.snapshot()->coding_threads.size() == 1U);
    REQUIRE(bridge.snapshot()->coding_threads.front().id == restored_thread_id);

    bridge.stop();
  }

  // Restart AgentBridge and verify custom lead overrides, cleared instructions, and restored rows survive.
  {
    AgentBridge bridge;
    std::string err;
    REQUIRE(bridge.start(
        AgentBridgeOptions{
            .workspace_path = ws.path.string(),
            .state_dir = st.path.string(),
            .demo_mode = true,
        },
        err));
    const auto s_reload = bridge.snapshot();
    REQUIRE(s_reload->agents.size() == 1U);
    REQUIRE(s_reload->agents[0].name == "Nova");
    REQUIRE(s_reload->agents[0].appearance == custom_app);
    REQUIRE(s_reload->agents[0].handbook_excerpt.empty());
    REQUIRE(std::ranges::any_of(s_reload->conversations, [&](const ConversationSummary& c) {
      return c.id == restored_conv_id && c.title == "#undo-room";
    }));
    REQUIRE(std::ranges::any_of(s_reload->coding_threads,
                                [&](const CodingThreadView& t) { return t.id == restored_thread_id; }));
    bridge.stop();
  }
}

TEST_CASE(
    "DesktopStore persists diff_excerpt and rich conversation, routine, thread, and override records across reopen",
    "[unit][desktop-model][sqlite]") {
  TempDir tmp{"desktop-store-diff-rich"};
  const std::string db_path = (tmp.path / "personal.db").string();
  const std::string edit_diff = "--- a/apps/desktop-vk/model/desktop_store.cpp\n"
                                "+++ b/apps/desktop-vk/model/desktop_store.cpp\n"
                                "- {\"tool_output\", m.tool_output},\n"
                                "+ {\"tool_output\", m.tool_output},\n"
                                "+ {\"diff_excerpt\", m.diff_excerpt},";
  const std::string write_diff = "+ // UTF-8 check: café ✓\n+ int value = 42;";

  {
    async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 2}};
    REQUIRE(rt.start().has_value());
    auto pool = storage::Pool::open(rt.cpu_executor(),
                                    storage::PoolOptions{
                                        .path = db_path,
                                        .reader_count = 1,
                                        .statement_cache_capacity = 32,
                                    });
    REQUIRE(pool.has_value());
    DesktopStore store{*pool};
    auto run = [&rt](auto awaitable) {
      return asio::co_spawn(rt.cpu_executor(), std::move(awaitable), asio::use_future).get();
    };
    REQUIRE(run(store.migrate()).has_value());

    const std::string sid = core::format_turn_id_hex(*core::generate_turn_id());
    REQUIRE(run(store.upsert_conversation(
                    ConversationSummary{
                        .id = "conv-rich",
                        .session_id = sid,
                        .title = "Diff Persistence",
                        .kind = ConversationKind::employee_dm,
                        .subtitle = "Lead session",
                        .avatar_companion = std::nullopt,
                        .preview_text = "Patched desktop_store.cpp",
                        .time_label = "14:20",
                        .unread_count = 3U,
                        .members = {CompanionId::oran, CompanionId::owl, CompanionId::star},
                        .pinned = false,
                    },
                    4200LL))
                .has_value());

    ParallelRunView pr{
        .id = "pr-1",
        .title = "Audit store",
        .query = "Check diff_excerpt serialization",
        .phase = "done",
        .stopped = false,
        .total_elapsed_sec = 4.5F,
        .sources_count = 2U,
        .total_tokens = 9800U,
        .members = {DynamicTeamMember{
            .name = "store-auditor",
            .role = "Auditor",
            .instructions = "Inspect SQLite persistence",
            .avatar = CompanionId::owl,
            .avatar_key = "owl",
            .appearance = MascotAppearance{.shape = CompanionId::owl,
                                           .palette = MascotPalette::sky,
                                           .accessory = MascotAccessory::glasses,
                                           .behavior = MascotBehavior::calm},
            .tools = {"FileRead", "FileEdit"},
            .status = RunStepStatus::done,
            .current_task = "Completed audit",
        }},
        .branches = {ParallelRunBranch{
            .id = "br-1",
            .agent = CompanionId::owl,
            .appearance = MascotAppearance{.shape = CompanionId::owl,
                                           .palette = MascotPalette::sky,
                                           .accessory = MascotAccessory::glasses,
                                           .behavior = MascotBehavior::calm},
            .member_name = "store-auditor",
            .member_role = "Auditor",
            .title = "Verify serialization",
            .status = RunStepStatus::done,
            .elapsed_sec = 2.1F,
            .start_offset_sec = 0.2F,
            .summary = "diff_excerpt persisted",
            .steps = {ParallelRunStep{
                .label = "Read desktop_store.cpp",
                .status = RunStepStatus::done,
                .icon = RunStepIcon::file,
                .start_offset_sec = 0.2F,
                .done_offset_sec = 1.4F,
            }},
        }},
        .answer_lead = "Serialized cleanly.",
        .answer_points = {"Added diff_excerpt field"},
    };

    REQUIRE(run(store.save_conversation_messages("conv-rich",
                                                 {
                                                     ChatMessage{
                                                         .id = "m-diff-save",
                                                         .is_user = false,
                                                         .speaker = CompanionId::fern,
                                                         .text = "Edited desktop_store.cpp",
                                                         .stopped = true,
                                                         .kind = ChatItemKind::tool_trace,
                                                         .created_at_ms = 1'700'000'001'000LL,
                                                         .timestamp_label = "14:20",
                                                         .date_group = "Today",
                                                         .quoted_sender = "Oran",
                                                         .quoted_text = "Fix persistence",
                                                         .reply_count = 2U,
                                                         .peer_from = CompanionId::oran,
                                                         .peer_to = CompanionId::fern,
                                                         .tool_name = "FileEdit",
                                                         .tool_summary = "apps/desktop-vk/model/desktop_store.cpp",
                                                         .tool_output = "ok",
                                                         .diff_excerpt = edit_diff,
                                                         .turns_count = 4U,
                                                         .status = "done",
                                                     },
                                                     ChatMessage{
                                                         .id = "m-parallel",
                                                         .is_user = false,
                                                         .speaker = CompanionId::owl,
                                                         .text = "Parallel summary",
                                                         .kind = ChatItemKind::parallel_run,
                                                         .parallel_run = pr,
                                                     },
                                                 }))
                .has_value());

    // Incremental single upsert persists diff_excerpt as well.
    REQUIRE(run(store.upsert_message("conv-rich",
                                     2U,
                                     ChatMessage{
                                         .id = "m-diff-upsert",
                                         .is_user = false,
                                         .speaker = CompanionId::star,
                                         .kind = ChatItemKind::tool_trace,
                                         .tool_name = "FileWrite",
                                         .diff_excerpt = write_diff,
                                         .status = "done",
                                     }))
                .has_value());

    // Legacy message rows lacking a "diff_excerpt" key must still deserialize cleanly with empty diff_excerpt.
    auto insert_legacy = [&pool]() -> async::Awaitable<core::Result<void>> {
      auto writer = co_await pool->acquire_writer();
      if (!writer) {
        co_return std::unexpected(std::move(writer).error());
      }
      co_return writer->connection().execute(
          R"sql(INSERT INTO desktop_messages(conversation_id, seq, payload_json)
                VALUES ('conv-rich', 3, '{"id":"m-legacy","is_user":true,"speaker":"oran","text":"legacy row"}');)sql");
    };
    REQUIRE(run(insert_legacy()).has_value());

    // Routine last_run_at_ms, icon kind, and delete path.
    REQUIRE(run(store.upsert_routine(
                    RoutineView{
                        .id = "rt-keep",
                        .title = "Keep routine",
                        .trigger_desc = "Check status",
                        .schedule_label = "Hourly",
                        .enabled = true,
                        .icon_kind = RoutineIconKind::terminal,
                        .last_run_label = "Never",
                        .conversation_id = "conv-rich",
                    },
                    1000LL))
                .has_value());
    REQUIRE(run(store.upsert_routine(
                    RoutineView{
                        .id = "rt-drop",
                        .title = "Drop routine",
                        .trigger_desc = "Delete me",
                        .schedule_label = "Manual",
                        .enabled = true,
                        .icon_kind = RoutineIconKind::sparkles,
                        .last_run_label = "Never",
                        .conversation_id = "conv-rich",
                    },
                    2000LL))
                .has_value());
    REQUIRE(run(store.update_routine_last_run("rt-keep", "14:21", 1'700'000'123'000LL)).has_value());
    REQUIRE(run(store.delete_routine("rt-drop")).has_value());

    // Coding thread with trace steps and settled status.
    REQUIRE(run(store.upsert_coding_thread(
                    CodingThreadView{
                        .id = "ct-settled",
                        .title = "Persist diff excerpts",
                        .summary = "Verified round-trip",
                        .status = CodingThreadStatus::settled,
                        .pr_tag = "#142",
                        .model_label = "claude-opus-4-6",
                        .updated_at_ms = 9000LL,
                        .time_ago = "just now",
                        .assignee = CompanionId::owl,
                        .detail_markdown = "## Summary\nAll good.",
                        .conversation_id = "conv-rich",
                        .trace_steps = {ParallelRunStep{
                            .label = "Run test-desktop-model",
                            .status = RunStepStatus::done,
                            .icon = RunStepIcon::terminal,
                            .start_offset_sec = 0.0F,
                            .done_offset_sec = 1.2F,
                        }},
                        .elapsed_sec = 1.2F,
                    },
                    9000LL))
                .has_value());

    // Lead override with custom display name, appearance spec, and empty handbook.
    REQUIRE(run(store.upsert_agent_override(AgentOverrideRecord{
                    .companion = CompanionId::oran,
                    .assigned_model = "claude-sonnet-4-6",
                    .reasoning_effort = ReasoningEffort::medium,
                    .handbook_excerpt = {},
                    .display_name = "Nova",
                    .appearance_spec = "owl:violet:crown:playful",
                }))
                .has_value());

    REQUIRE(rt.stop_and_join().has_value());
  }

  // Reopen database from disk and verify every field survived intact.
  {
    async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 1}};
    REQUIRE(rt.start().has_value());
    auto pool = storage::Pool::open(rt.cpu_executor(),
                                    storage::PoolOptions{
                                        .path = db_path,
                                        .reader_count = 1,
                                        .statement_cache_capacity = 16,
                                    });
    REQUIRE(pool.has_value());
    DesktopStore store{*pool};
    auto run = [&rt](auto awaitable) {
      return asio::co_spawn(rt.cpu_executor(), std::move(awaitable), asio::use_future).get();
    };

    auto convs = run(store.list_conversations());
    REQUIRE(convs.has_value());
    REQUIRE(convs->size() == 1U);
    REQUIRE((*convs)[0].kind == ConversationKind::employee_dm);
    REQUIRE_FALSE((*convs)[0].avatar_companion.has_value());
    REQUIRE((*convs)[0].unread_count == 3U);
    REQUIRE((*convs)[0].members == std::vector<CompanionId>{CompanionId::oran, CompanionId::owl, CompanionId::star});

    auto all_msgs = run(store.load_all_messages());
    REQUIRE(all_msgs.has_value());
    const auto& msgs = all_msgs->at("conv-rich");
    REQUIRE(msgs.size() == 4U);
    REQUIRE(msgs[0].id == "m-diff-save");
    REQUIRE(msgs[0].diff_excerpt == edit_diff);
    REQUIRE(msgs[0].stopped);
    REQUIRE(msgs[0].quoted_sender == "Oran");
    REQUIRE(msgs[0].quoted_text == "Fix persistence");
    REQUIRE(msgs[0].peer_from == CompanionId::oran);
    REQUIRE(msgs[0].peer_to == CompanionId::fern);
    REQUIRE(msgs[0].reply_count == 2U);
    REQUIRE(msgs[0].turns_count == 4U);

    REQUIRE(msgs[1].id == "m-parallel");
    REQUIRE(msgs[1].kind == ChatItemKind::parallel_run);
    REQUIRE(msgs[1].parallel_run.has_value());
    REQUIRE(msgs[1].parallel_run->branches.size() == 1U);
    REQUIRE(msgs[1].parallel_run->branches[0].steps.size() == 1U);
    REQUIRE(msgs[1].parallel_run->branches[0].steps[0].icon == RunStepIcon::file);

    REQUIRE(msgs[2].id == "m-diff-upsert");
    REQUIRE(msgs[2].speaker == CompanionId::star);
    REQUIRE(msgs[2].diff_excerpt == write_diff);

    REQUIRE(msgs[3].id == "m-legacy");
    REQUIRE(msgs[3].text == "legacy row");
    REQUIRE(msgs[3].diff_excerpt.empty());

    auto routines = run(store.list_routines());
    REQUIRE(routines.has_value());
    REQUIRE(routines->size() == 1U);
    REQUIRE((*routines)[0].id == "rt-keep");
    REQUIRE((*routines)[0].icon_kind == RoutineIconKind::terminal);
    REQUIRE((*routines)[0].last_run_at_ms == 1'700'000'123'000LL);
    REQUIRE((*routines)[0].last_run_label == "14:21");

    auto threads = run(store.list_coding_threads());
    REQUIRE(threads.has_value());
    REQUIRE(threads->size() == 1U);
    REQUIRE((*threads)[0].status == CodingThreadStatus::settled);
    REQUIRE((*threads)[0].assignee == CompanionId::owl);
    REQUIRE((*threads)[0].pr_tag == "#142");
    REQUIRE((*threads)[0].trace_steps.size() == 1U);
    REQUIRE((*threads)[0].trace_steps[0].icon == RunStepIcon::terminal);

    auto overrides = run(store.list_agent_overrides());
    REQUIRE(overrides.has_value());
    REQUIRE(overrides->size() == 1U);
    REQUIRE((*overrides)[0].companion == CompanionId::oran);
    REQUIRE((*overrides)[0].reasoning_effort == ReasoningEffort::medium);
    REQUIRE((*overrides)[0].display_name == "Nova");
    REQUIRE((*overrides)[0].appearance_spec == "owl:violet:crown:playful");
    REQUIRE((*overrides)[0].handbook_excerpt.empty());

    REQUIRE(rt.stop_and_join().has_value());
  }
}

TEST_CASE(
    "DesktopStore list_usage_events returns newest 4096 rows chronologically and prune_usage_events trims old rows",
    "[unit][desktop-model][sqlite]") {
  TempDir tmp{"desktop-store-usage-cap"};
  async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 2}};
  REQUIRE(rt.start().has_value());

  auto pool = storage::Pool::open(rt.cpu_executor(),
                                  storage::PoolOptions{
                                      .path = (tmp.path / "personal.db").string(),
                                      .reader_count = 1,
                                      .statement_cache_capacity = 32,
                                  });
  REQUIRE(pool.has_value());

  DesktopStore store{*pool};
  auto run = [&rt](auto awaitable) {
    return asio::co_spawn(rt.cpu_executor(), std::move(awaitable), asio::use_future).get();
  };
  REQUIRE(run(store.migrate()).has_value());

  // Bulk-seed 4,195 rows inside a single transaction to avoid 4,195 separate disk fsyncs,
  // then insert 5 final rows (including an equal-timestamp tie) via DesktopStore::insert_usage_event.
  constexpr std::int64_t kTotalRows = 4200;
  constexpr std::int64_t kSeededRows = 4195;
  auto seed_bulk = [&pool]() -> async::Awaitable<core::Result<void>> {
    auto writer = co_await pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    auto tx = storage::Transaction::begin(writer->connection());
    if (!tx) {
      co_return std::unexpected(std::move(tx).error());
    }
    auto stmt = writer->connection().prepare(
        "INSERT INTO desktop_usage_events(timestamp_ms, companion_key, tokens, hatched_tokens, cost_usd, "
        "hatched_cost_usd) VALUES (?, 'oran', ?, 0, 0.001, 0.0);");
    if (!stmt) {
      co_return std::unexpected(std::move(stmt).error());
    }
    for (std::int64_t i = 1; i <= kSeededRows; ++i) {
      if (auto r = stmt->reset(); !r) {
        co_return std::unexpected(std::move(r).error());
      }
      if (auto b = stmt->bind_all(i * 100LL, i); !b) {
        co_return std::unexpected(std::move(b).error());
      }
      if (auto d = stmt->expect_done("seed_usage"); !d) {
        co_return std::unexpected(std::move(d).error());
      }
    }
    co_return tx->commit();
  };
  REQUIRE(run(seed_bulk()).has_value());

  for (std::int64_t i = kSeededRows + 1; i <= kTotalRows - 1; ++i) {
    REQUIRE(run(store.insert_usage_event(UsageEventRecord{
                    .timestamp_ms = i * 100LL,
                    .companion = CompanionId::scout,
                    .tokens = static_cast<std::uint64_t>(i),
                    .cost_usd = 0.002,
                }))
                .has_value());
  }
  // Equal-timestamp tie with row 4199 must preserve insertion order after reversing.
  REQUIRE(run(store.insert_usage_event(UsageEventRecord{
                  .timestamp_ms = (kTotalRows - 1) * 100LL,
                  .companion = CompanionId::owl,
                  .tokens = static_cast<std::uint64_t>(kTotalRows),
                  .cost_usd = 0.003,
              }))
              .has_value());

  auto events = run(store.list_usage_events(0LL));
  REQUIRE(events.has_value());
  REQUIRE(events->size() == kMaxListedUsageEvents);

  // Oldest 104 rows (1..104) are dropped; newest 4,096 rows (105..4200) are returned in ascending order.
  constexpr std::int64_t kFirstExpectedToken = kTotalRows - static_cast<std::int64_t>(kMaxListedUsageEvents) + 1;
  REQUIRE(events->front().tokens == static_cast<std::uint64_t>(kFirstExpectedToken));
  REQUIRE(events->front().timestamp_ms == kFirstExpectedToken * 100LL);
  REQUIRE((*events)[events->size() - 2U].tokens == static_cast<std::uint64_t>(kTotalRows - 1));
  REQUIRE((*events)[events->size() - 2U].companion == CompanionId::scout);
  REQUIRE(events->back().tokens == static_cast<std::uint64_t>(kTotalRows));
  REQUIRE(events->back().companion == CompanionId::owl);
  for (std::size_t i = 1U; i < events->size(); ++i) {
    REQUIRE((*events)[i - 1U].timestamp_ms <= (*events)[i].timestamp_ms);
  }

  // Explicit prune_usage_events deletes rows strictly older than cutoff_ms and keeps cutoff_ms itself.
  constexpr std::int64_t kCutoffMs = 419600LL;  // keeps rows 4196..4200 (5 rows)
  REQUIRE(run(store.prune_usage_events(kCutoffMs)).has_value());
  auto after_prune = run(store.list_usage_events(0LL));
  REQUIRE(after_prune.has_value());
  REQUIRE(after_prune->size() == 5U);
  REQUIRE(after_prune->front().timestamp_ms == kCutoffMs);
  REQUIRE(after_prune->back().tokens == static_cast<std::uint64_t>(kTotalRows));

  // insert_usage_event prunes entries older than kUsageEventRetentionMs relative to record.timestamp_ms.
  constexpr std::int64_t kNowMs = 1'750'000'000'000LL;
  constexpr std::int64_t kRecentMs = kNowMs - 10'000LL;
  REQUIRE(run(store.insert_usage_event(UsageEventRecord{
                  .timestamp_ms = kRecentMs,
                  .companion = CompanionId::fern,
                  .tokens = 777U,
              }))
              .has_value());
  REQUIRE(run(store.insert_usage_event(UsageEventRecord{
                  .timestamp_ms = kNowMs,
                  .companion = CompanionId::oran,
                  .tokens = 888U,
              }))
              .has_value());
  auto after_retention = run(store.list_usage_events(0LL));
  REQUIRE(after_retention.has_value());
  REQUIRE(after_retention->size() == 2U);
  REQUIRE((*after_retention)[0].timestamp_ms == kRecentMs);
  REQUIRE((*after_retention)[0].tokens == 777U);
  REQUIRE((*after_retention)[1].timestamp_ms == kNowMs);
  REQUIRE((*after_retention)[1].tokens == 888U);

  REQUIRE(rt.stop_and_join().has_value());
}

TEST_CASE("DesktopStore propagates SQLite column-read errors instead of silently skipping corrupt rows",
          "[unit][desktop-model][sqlite]") {
  TempDir tmp{"desktop-store-c4-errors"};
  async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 1}};
  REQUIRE(rt.start().has_value());

  auto pool = storage::Pool::open(rt.cpu_executor(),
                                  storage::PoolOptions{
                                      .path = (tmp.path / "corrupt.db").string(),
                                      .reader_count = 1,
                                      .statement_cache_capacity = 16,
                                  });
  REQUIRE(pool.has_value());

  // Construct tables without NOT NULL so we can insert NULL into required columns to exercise C4 error propagation.
  auto seed_null_rows = [&pool]() -> async::Awaitable<core::Result<void>> {
    auto writer = co_await pool->acquire_writer();
    if (!writer) {
      co_return std::unexpected(std::move(writer).error());
    }
    co_return writer->connection().execute(R"sql(
      CREATE TABLE desktop_routines (
        id TEXT, title TEXT, trigger_desc TEXT, schedule_label TEXT,
        enabled INTEGER, icon_kind INTEGER, last_run_label TEXT, last_run_at_ms INTEGER,
        conversation_id TEXT, created_at_ms INTEGER
      );
      INSERT INTO desktop_routines VALUES ('r1', NULL, 't', 's', 1, 0, 'Never', 0, 'c1', 1);

      CREATE TABLE desktop_conversations (
        id TEXT, session_id TEXT, title TEXT, kind INTEGER, subtitle TEXT,
        avatar_companion TEXT, preview_text TEXT, time_label TEXT, unread_count INTEGER,
        pinned INTEGER, members_json TEXT, updated_at_ms INTEGER
      );
      INSERT INTO desktop_conversations VALUES ('c1', NULL, 't', 0, 's', 'oran', 'p', 'now', 0, 0, '[]', 1);

      CREATE TABLE desktop_messages (conversation_id TEXT, seq INTEGER, payload_json TEXT);
      INSERT INTO desktop_messages VALUES ('c1', 0, NULL);

      CREATE TABLE desktop_agents (
        companion_key TEXT, assigned_model TEXT, reasoning_effort INTEGER,
        handbook_excerpt TEXT, display_name TEXT, appearance_spec TEXT
      );
      INSERT INTO desktop_agents VALUES ('oran', NULL, 2, '', '', '');

      CREATE TABLE desktop_coding_threads (id TEXT, payload_json TEXT, updated_at_ms INTEGER);
      INSERT INTO desktop_coding_threads VALUES ('t1', NULL, 1);

      CREATE TABLE desktop_usage_events (
        id INTEGER PRIMARY KEY AUTOINCREMENT, timestamp_ms INTEGER, companion_key TEXT,
        tokens INTEGER, hatched_tokens INTEGER, cost_usd REAL, hatched_cost_usd REAL
      );
      INSERT INTO desktop_usage_events(timestamp_ms, companion_key, tokens, hatched_tokens, cost_usd, hatched_cost_usd)
      VALUES (1000, NULL, 10, 0, 0.01, 0.0);
    )sql");
  };

  auto run = [&rt](auto awaitable) {
    return asio::co_spawn(rt.cpu_executor(), std::move(awaitable), asio::use_future).get();
  };
  REQUIRE(run(seed_null_rows()).has_value());

  DesktopStore store{*pool};
  REQUIRE_FALSE(run(store.list_routines()).has_value());
  REQUIRE_FALSE(run(store.list_conversations()).has_value());
  REQUIRE_FALSE(run(store.load_all_messages()).has_value());
  REQUIRE_FALSE(run(store.list_agent_overrides()).has_value());
  REQUIRE_FALSE(run(store.list_coding_threads()).has_value());
  REQUIRE_FALSE(run(store.list_usage_events(0LL)).has_value());

  REQUIRE(rt.stop_and_join().has_value());
}

TEST_CASE(
    "DesktopPreferences enforces PrefBounds ranges, 0-default sentinels, and enum validation across JSON round-trip",
    "[unit][desktop-model][prefs]") {
  SECTION("PrefBounds contains and clamp enforce exact inclusive boundaries and exclude 0 default sentinel") {
    REQUIRE_FALSE(PrefBounds::kSidebarWidth.contains(0.0F));
    REQUIRE(PrefBounds::kSidebarWidth.contains(PrefBounds::kSidebarWidth.min));
    REQUIRE(PrefBounds::kSidebarWidth.contains(PrefBounds::kSidebarWidth.max));
    REQUIRE(PrefBounds::kSidebarWidth.clamp(0.0F) == Catch::Approx(PrefBounds::kSidebarWidth.min));
    REQUIRE(PrefBounds::kSidebarWidth.clamp(999.0F) == Catch::Approx(PrefBounds::kSidebarWidth.max));

    REQUIRE_FALSE(PrefBounds::kTasksSplitRatio.contains(0.0F));
    REQUIRE(PrefBounds::kTasksSplitRatio.contains(0.22F));
    REQUIRE(PrefBounds::kTasksSplitRatio.contains(0.54F));
    REQUIRE(PrefBounds::kTasksSplitRatio.clamp(0.10F) == Catch::Approx(0.22F));
    REQUIRE(PrefBounds::kTasksSplitRatio.clamp(0.90F) == Catch::Approx(0.54F));

    REQUIRE_FALSE(PrefBounds::kContextBudget.contains(0U));
    REQUIRE(PrefBounds::kContextBudget.contains(PrefBounds::kContextBudget.min));
    REQUIRE(PrefBounds::kContextBudget.contains(PrefBounds::kContextBudget.max));
    REQUIRE(PrefBounds::kContextBudget.clamp(100U) == PrefBounds::kContextBudget.min);
    REQUIRE(PrefBounds::kContextBudget.clamp(9'000'000U) == PrefBounds::kContextBudget.max);
  }

  SECTION("exact min, max, and 0-default sentinels survive serialize -> parse round-trip") {
    DesktopPreferences at_min{};
    at_min.sidebar_width = PrefBounds::kSidebarWidth.min;
    at_min.inspector_width = PrefBounds::kInspectorWidth.min;
    at_min.tasks_split_ratio = PrefBounds::kTasksSplitRatio.min;
    at_min.agents_left_width = PrefBounds::kAgentsLeftWidth.min;
    at_min.files_tree_width = PrefBounds::kFilesTreeWidth.min;
    at_min.memory_left_width = PrefBounds::kMemoryLeftWidth.min;
    at_min.window_width = PrefBounds::kWindowWidth.min;
    at_min.window_height = PrefBounds::kWindowHeight.min;
    at_min.context_budget = PrefBounds::kContextBudget.min;
    REQUIRE(parse_preferences(serialize_preferences(at_min)) == at_min);

    DesktopPreferences at_max{};
    at_max.sidebar_width = PrefBounds::kSidebarWidth.max;
    at_max.inspector_width = PrefBounds::kInspectorWidth.max;
    at_max.tasks_split_ratio = PrefBounds::kTasksSplitRatio.max;
    at_max.agents_left_width = PrefBounds::kAgentsLeftWidth.max;
    at_max.files_tree_width = PrefBounds::kFilesTreeWidth.max;
    at_max.memory_left_width = PrefBounds::kMemoryLeftWidth.max;
    at_max.window_width = PrefBounds::kWindowWidth.max;
    at_max.window_height = PrefBounds::kWindowHeight.max;
    at_max.context_budget = PrefBounds::kContextBudget.max;
    REQUIRE(parse_preferences(serialize_preferences(at_max)) == at_max);

    DesktopPreferences sentinels{};
    const std::string sentinel_json = serialize_preferences(sentinels);
    const DesktopPreferences parsed_sentinels = parse_preferences(sentinel_json);
    REQUIRE(parsed_sentinels == sentinels);
    REQUIRE(parsed_sentinels.sidebar_width == 0.0F);
    REQUIRE(parsed_sentinels.tasks_split_ratio == 0.0F);
    REQUIRE(parsed_sentinels.window_width == 0U);
    REQUIRE(parsed_sentinels.context_budget == 0U);
  }

  SECTION("out-of-bounds, negative, tiny underflow, and invalid enum/slug inputs fall back to defaults") {
    const std::string bad = R"({
      "sidebar_width": 189.5,
      "inspector_width": 440.5,
      "tasks_split_ratio": 1e-300,
      "agents_left_width": -12.0,
      "files_tree_width": 189.0,
      "memory_left_width": 219.0,
      "window_width": 719,
      "window_height": 4321,
      "context_budget": 2000001,
      "last_view": "settings",
      "reasoning_effort": "maximum"
    })";
    const DesktopPreferences parsed = parse_preferences(bad);
    const DesktopPreferences def{};
    REQUIRE(parsed == def);

    for (const std::string_view effort : {"", "low", "medium", "high", "xhigh"}) {
      DesktopPreferences p{};
      p.reasoning_effort = std::string{effort};
      REQUIRE(parse_preferences(serialize_preferences(p)).reasoning_effort == effort);
    }
    for (const std::string_view slug : {"", "chat", "tasks", "routines", "agents", "usage", "files", "memory"}) {
      DesktopPreferences p{};
      p.last_view = std::string{slug};
      REQUIRE(parse_preferences(serialize_preferences(p)).last_view == slug);
    }

    DesktopPreferences max_str{};
    max_str.default_model = std::string(PrefBounds::kMaxStringPrefLen, 'm');
    max_str.last_conversation_id = std::string(PrefBounds::kMaxStringPrefLen, 'c');
    REQUIRE(parse_preferences(serialize_preferences(max_str)) == max_str);

    DesktopPreferences over_str{};
    over_str.default_model = std::string(PrefBounds::kMaxStringPrefLen + 1U, 'm');
    over_str.last_conversation_id = std::string(PrefBounds::kMaxStringPrefLen + 1U, 'c');
    const DesktopPreferences parsed_over = parse_preferences(serialize_preferences(over_str));
    REQUIRE(parsed_over.default_model.empty());
    REQUIRE(parsed_over.last_conversation_id.empty());
  }
}

TEST_CASE("AgentSnapshot shares unchanged SharedVec slices and increments revision monotonically",
          "[unit][desktop-model][bridge][cow]") {
  SECTION("SharedVec preserves non-null empty backing, copy sharing, and valid moved-from state") {
    const SharedVec<int> empty_a;
    const SharedVec<int> empty_b = SharedVec<int>::from({});
    REQUIRE(empty_a.empty());
    REQUIRE(empty_b.empty());
    REQUIRE(empty_a == empty_b);

    auto populated = SharedVec<int>::from({10, 20, 30});
    const SharedVec<int> copied = populated;
    REQUIRE(copied.data() == populated.data());
    REQUIRE(copied.size() == 3U);
    REQUIRE(copied[1] == 20);

    const SharedVec<int> moved = std::move(populated);
    REQUIRE(moved.data() == copied.data());
    REQUIRE(populated.empty());
    REQUIRE(populated.size() == 0U);
  }

  SECTION("AgentBridge publishes cached snapshots, bumps revision monotonically, and shares unchanged slices") {
    AgentBridge bridge;
    bridge.seed_showcase_state();

    const auto s1 = bridge.snapshot();
    const auto s2 = bridge.snapshot();
    REQUIRE(s1 != nullptr);
    REQUIRE(s1.get() == s2.get());
    REQUIRE(s1->revision == bridge.revision());
    REQUIRE(s1->revision == s2->revision);
    REQUIRE_FALSE(s1->conversations.empty());
    REQUIRE_FALSE(s1->messages.empty());
    REQUIRE_FALSE(s1->agents.empty());

    // Mutating permission policy bumps revision once and leaves all SharedVec slices O(1)-shared.
    bridge.set_permission_policy("allow");
    const auto s3 = bridge.snapshot();
    REQUIRE(s3.get() != s1.get());
    REQUIRE(s3->revision > s1->revision);
    REQUIRE(s3->revision == bridge.revision());
    REQUIRE(s3->permission_policy == "allow");
    REQUIRE(s3->conversations.data() == s1->conversations.data());
    REQUIRE(s3->messages.data() == s1->messages.data());
    REQUIRE(s3->agents.data() == s1->agents.data());
    REQUIRE(s3->notes.data() == s1->notes.data());

    // Repeating the same policy is a cancelled StateWrite no-op: revision and cached pointer stay unchanged.
    bridge.set_permission_policy("allow");
    REQUIRE(bridge.revision() == s3->revision);
    REQUIRE(bridge.snapshot().get() == s3.get());

    // Mutating one SharedVec slice replaces only that slice while keeping sibling slices shared.
    const std::string target_conv_id = s3->conversations.front().id;
    bridge.rename_conversation(target_conv_id, "Renamed CoW Check");
    const auto s4 = bridge.snapshot();
    REQUIRE(s4->revision > s3->revision);
    REQUIRE(s4->revision == bridge.revision());
    REQUIRE(s4->conversations.data() != s3->conversations.data());
    REQUIRE(s4->conversations.front().title == "Renamed CoW Check");
    REQUIRE(s4->messages.data() == s3->messages.data());
    REQUIRE(s4->agents.data() == s3->agents.data());
    REQUIRE(s4->notes.data() == s3->notes.data());
  }
}

TEST_CASE("AgentBridge::read_workspace_file returns core::Result and rejects missing, binary, and escaping paths",
          "[unit][desktop-model][bridge][workspace]") {
  TempDir workspace{"bridge-read-ws"};
  TempDir outside{"bridge-read-outside"};
  TempDir state{"bridge-read-state"};

  fs::create_directories(workspace.path / "docs");
  {
    std::ofstream ofs{workspace.path / "docs" / "hello.md"};
    ofs << "# Hello\nWorkspace content.\n";
  }
  {
    std::ofstream ofs{workspace.path / "blob.bin", std::ios::binary};
    const char bytes[] = {'\x89', 'P', 'N', 'G', '\0', '\x01', '\x02'};
    ofs.write(bytes, sizeof(bytes));
  }
  {
    std::ofstream ofs{outside.path / "secret.txt"};
    ofs << "outside secret\n";
  }
  std::error_code sym_ec;
  fs::create_symlink(outside.path / "secret.txt", workspace.path / "escape.txt", sym_ec);

  AgentBridge bridge;
  std::string err;
  REQUIRE(bridge.start(
      AgentBridgeOptions{
          .workspace_path = workspace.path.string(),
          .state_dir = state.path.string(),
          .demo_mode = true,
      },
      err));

  // Valid workspace-relative regular text file succeeds.
  const auto ok = bridge.read_workspace_file("docs/hello.md");
  REQUIRE(ok.has_value());
  REQUIRE(*ok == "# Hello\nWorkspace content.\n");

  // Missing file and directory return not_found.
  const auto missing = bridge.read_workspace_file("docs/missing.md");
  REQUIRE_FALSE(missing.has_value());
  REQUIRE(missing.error().kind() == core::ErrorKind::not_found);

  const auto dir_res = bridge.read_workspace_file("docs");
  REQUIRE_FALSE(dir_res.has_value());
  REQUIRE(dir_res.error().kind() == core::ErrorKind::not_found);

  // Empty path and binary file return invalid_argument.
  const auto empty = bridge.read_workspace_file("");
  REQUIRE_FALSE(empty.has_value());
  REQUIRE(empty.error().kind() == core::ErrorKind::invalid_argument);

  const auto binary = bridge.read_workspace_file("blob.bin");
  REQUIRE_FALSE(binary.has_value());
  REQUIRE(binary.error().kind() == core::ErrorKind::invalid_argument);

  // Absolute paths, `..` traversal, and escaping symlinks return permission_denied.
  const auto abs_path = bridge.read_workspace_file((workspace.path / "docs" / "hello.md").string());
  REQUIRE_FALSE(abs_path.has_value());
  REQUIRE(abs_path.error().kind() == core::ErrorKind::permission_denied);

  const auto trav_direct = bridge.read_workspace_file("../secret.txt");
  REQUIRE_FALSE(trav_direct.has_value());
  REQUIRE(trav_direct.error().kind() == core::ErrorKind::permission_denied);

  const auto trav_nested = bridge.read_workspace_file("docs/../../secret.txt");
  REQUIRE_FALSE(trav_nested.has_value());
  REQUIRE(trav_nested.error().kind() == core::ErrorKind::permission_denied);

  if (!sym_ec) {
    const auto symlink_escape = bridge.read_workspace_file("escape.txt");
    REQUIRE_FALSE(symlink_escape.has_value());
    REQUIRE(symlink_escape.error().kind() == core::ErrorKind::permission_denied);
  }

  bridge.stop();
}

TEST_CASE("AgentBridge delete_conversation prunes queued turns, restore_conversation syncs lead_companion, and stop "
          "unwinds cleanly",
          "[integration][desktop-model][bridge][lifecycle]") {
  // Calling stop() on an unstarted bridge must be a safe no-op.
  {
    AgentBridge unstarted;
    unstarted.stop();
    REQUIRE_FALSE(unstarted.send_message("ignored"));
  }

  TempDir workspace{"bridge-lifecycle-ws"};
  TempDir state{"bridge-lifecycle-state"};

  AgentBridge bridge;
  BridgeWatcher watcher;
  watcher.attach(bridge);
  std::string err;
  REQUIRE(bridge.start(
      AgentBridgeOptions{
          .workspace_path = workspace.path.string(),
          .state_dir = state.path.string(),
          .demo_mode = true,
      },
      err));

  const std::string active_conv_id = bridge.snapshot()->active_conversation_id;
  const std::string pruned_conv_id = bridge.create_channel("#prune-target", {CompanionId::fern});
  const std::string kept_conv_id = bridge.create_channel("#keep-target", {CompanionId::owl});
  bridge.select_conversation(active_conv_id);

  // Trigger a FileWrite tool call under default "ask" policy so the active turn pauses deterministically
  // on the approval gate while we queue follow-up turns in sibling conversations.
  REQUIRE(bridge.send_message("write workspace notes"));
  REQUIRE(watcher.wait_until(bridge, [&](const AgentSnapshot& s) { return s.busy && s.pending_approval.has_value(); }));

  // Deleting the conversation owning the active turn is rejected.
  REQUIRE_FALSE(bridge.delete_conversation(active_conv_id).has_value());

  // Queue turns against two sibling conversations while busy.
  bridge.select_conversation(pruned_conv_id);
  REQUIRE(bridge.send_message("queued prompt for pruned conv"));
  bridge.select_conversation(kept_conv_id);
  REQUIRE(bridge.send_message("queued prompt for kept conv"));

  const auto before_delete = bridge.snapshot();
  REQUIRE(before_delete->lead_companion == CompanionId::owl);
  REQUIRE(before_delete->queued_prompts.size() == 2U);

  // Deleting pruned_conv_id removes only its queued prompt and leaves kept_conv_id's prompt intact.
  const auto deleted = bridge.delete_conversation(pruned_conv_id);
  REQUIRE(deleted.has_value());
  REQUIRE(deleted->summary.avatar_companion == CompanionId::fern);

  const auto after_delete = bridge.snapshot();
  REQUIRE(after_delete->queued_prompts.size() == 1U);
  REQUIRE(after_delete->queued_prompts[0] == "queued prompt for kept conv");
  REQUIRE(after_delete->lead_companion == CompanionId::owl);

  // Restoring pruned_conv_id activates it and synchronizes lead_companion to its avatar companion.
  bridge.restore_conversation(deleted->summary, deleted->messages);
  const auto after_restore = bridge.snapshot();
  REQUIRE(after_restore->active_conversation_id == pruned_conv_id);
  REQUIRE(after_restore->lead_companion == CompanionId::fern);

  // stop() cleanly cancels the approval-blocked active turn, clears queued prompts, and joins without hanging.
  bridge.stop();
  bridge.stop();  // idempotent second stop
  REQUIRE_FALSE(bridge.send_message("after stop"));
  REQUIRE(bridge.snapshot()->queued_prompts.empty());
}
