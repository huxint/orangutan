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
#include <oran/core/turn_id.hpp>
#include <oran/storage/pool.hpp>

#include "doc/iui_ast.hpp"
#include "doc/markdown_ast.hpp"
#include "model/agent_bridge.hpp"
#include "model/agent_bridge_internal.hpp"
#include "model/desktop_store.hpp"
#include "reminders.hpp"
#include "text/text_shaping.hpp"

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

    // Regression: every conversation (including dm-*) must have a unique, parseable hex TurnId session_id.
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

  // Session 2: fresh AgentBridge on the exact same state_dir recovers everything from SQLite!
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
      char32_t cp = 0;
      const std::size_t len = decode_utf8_codepoint(sv, pos, cp);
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
    REQUIRE(std::ranges::any_of(seeded->conversations, [](const ConversationSummary& c) {
      return c.id == "room-desktop";
    }));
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

TEST_CASE("Lead agent customization, instruction clear, legacy migration, and undo restores persist cleanly",
          "[unit][desktop-model][sqlite]") {
  TempDir ws{"lead-custom-ws"};
  TempDir st{"lead-custom-state"};

  // 1. Pre-create a legacy desktop_agents table without display_name / appearance_spec columns to verify ALTER TABLE migration.
  {
    async::Runtime rt{async::RuntimeConfig{.io_workers = 1, .cpu_workers = 1}};
    REQUIRE(rt.start().has_value());
    auto pool = storage::Pool::open(rt.cpu_executor(),
                                    storage::PoolOptions{
                                        .path = (st.path / "personal.db").string(),
                                        .reader_count = 1,
                                        .statement_cache_capacity = 16,
                                    });
    REQUIRE(pool.has_value());
    auto res = asio::co_spawn(
                   rt.cpu_executor(),
                   [&pool]() -> async::Awaitable<core::Result<void>> {
                     auto writer = co_await pool->acquire_writer();
                     if (!writer) {
                       co_return std::unexpected(std::move(writer).error());
                     }
                     co_return writer->connection().execute(
                         "CREATE TABLE desktop_agents ("
                         "  companion_key TEXT PRIMARY KEY,"
                         "  assigned_model TEXT NOT NULL,"
                         "  reasoning_effort INTEGER NOT NULL DEFAULT 2,"
                         "  handbook_excerpt TEXT NOT NULL DEFAULT ''"
                         ");"
                         "INSERT INTO desktop_agents (companion_key, assigned_model, reasoning_effort, handbook_excerpt) "
                         "VALUES ('oran', 'claude-sonnet-4-6', 2, 'initial instruction');");
                   },
                   asio::use_future)
                   .get();
    REQUIRE(res.has_value());
    REQUIRE(rt.stop_and_join().has_value());
  }

  // 2. Start AgentBridge: verify legacy row migrated cleanly, then customize Lead name, combinatorial appearance,
  // clear instructions to empty string, and test Undo restore for conversation & coding thread.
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
    const auto chan_it = std::ranges::find_if(s_chan->conversations, [](const ConversationSummary& c) {
      return c.title == "#undo-room";
    });
    REQUIRE(chan_it != s_chan->conversations.end());
    const ConversationSummary saved_conv = *chan_it;
    restored_conv_id = saved_conv.id;
    const auto saved_msgs = s_chan->messages;

    bridge.delete_conversation(saved_conv.id);
    REQUIRE_FALSE(std::ranges::any_of(bridge.snapshot()->conversations, [&](const ConversationSummary& c) {
      return c.id == saved_conv.id;
    }));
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

  // 3. Restart AgentBridge and verify Lead custom name, combinatorial appearance, cleared instructions, and restored rows survived!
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
    REQUIRE(std::ranges::any_of(s_reload->coding_threads, [&](const CodingThreadView& t) {
      return t.id == restored_thread_id;
    }));
    bridge.stop();
  }
}
