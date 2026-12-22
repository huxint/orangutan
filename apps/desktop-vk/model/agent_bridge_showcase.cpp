#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orangutan::vkui {
namespace bridge_detail {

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


}  // namespace bridge_detail

void AgentBridge::seed_showcase_state() {
  Impl::StateWrite lock{*impl_};
  impl_->showcase_pinned = true;
  const auto ts = bridge_detail::now_ms();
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
          .preview_text = "Fern: Vulkan SDF shaders & Intelligent UI landed",
          .time_label = "03:47 PM",
          .unread_count = 0U,
          .members = {CompanionId::oran, CompanionId::scout, CompanionId::fern, CompanionId::pebble},
          .pinned = true,
      },
      ConversationSummary{
          .id = "room-iui",
          .title = "Intelligent UI Lab",
          .kind = ConversationKind::pinned,
          .subtitle = "4 members",
          .avatar_companion = CompanionId::fern,
          .preview_text = "Fern: Metrics, charts, tabs, steps, cards & actions",
          .time_label = "03:52 PM",
          .unread_count = 0U,
          .members = {CompanionId::oran, CompanionId::fern, CompanionId::scout, CompanionId::moss},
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
      .requester = CompanionId::pebble,
      .conversation_id = cid,
  };
  impl_->state.waiting_agent_banner = "Pebble is waiting for an answer";

  // 2. Active Conversation Timeline (Rich Markdown, Quotes, Telemetry, Unified Non-Merged
  //    Invocations: Audit, A -> B Peer Messages, Routine Trigger, and Live Parallel Run Tree)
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
          .status = "done",
      },
      ChatMessage{
          .id = "m-peer-1",
          .is_user = false,
          .speaker = CompanionId::oran,
          .text = "Before we merge the Usage chart, verify whether hatched coding-thread bars blow past "
                  "the 16k UiInstance SSBO cap on 84 stacked buckets.",
          .streaming = false,
          .kind = ChatItemKind::peer_message,
          .timestamp_label = "10:57 PM",
          .peer_from = CompanionId::oran,
          .peer_to = CompanionId::scout,
          .tool_name = "SendMessage",
          .tool_summary = "Verify hatched coding-thread bars vs 16k UiInstance SSBO cap",
          .status = "done",
      },
      ChatMessage{
          .id = "m-peer-2",
          .is_user = false,
          .speaker = CompanionId::scout,
          .text = "Measured worst case: 84 buckets × 6 agents × 2 layers + sparklines + markdown = 9,420 "
                  "instances. Dynamic SSBO growth to 65,536 keeps 6.9× headroom at 1.4ms frame time.",
          .streaming = false,
          .kind = ChatItemKind::peer_message,
          .timestamp_label = "10:58 PM",
          .peer_from = CompanionId::scout,
          .peer_to = CompanionId::oran,
          .tool_name = "SendMessage",
          .tool_summary = "9,420 worst-case instances · 6.9× headroom at 1.4ms frame time",
          .status = "done",
      },
      ChatMessage{
          .id = "m-routine-1",
          .is_user = false,
          .speaker = CompanionId::pip,
          .text = "Scheduled Vulkan shader build and KHRONOS validation pass completed with zero warnings.",
          .streaming = false,
          .kind = ChatItemKind::routine_trigger,
          .timestamp_label = "11:30 AM",
          .date_group = "Today",
          .latency_ms = 2400U,
          .tool_name = "Vulkan build & validation",
          .tool_summary = "xmake build -j4 orangutan-desktop · VK_LAYER_KHRONOS_validation clean",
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
                  "```ui:metrics\n"
                  "{\"items\":["
                  "{\"label\":\"Frame Time (p95)\",\"value\":\"1.4 ms\",\"delta\":\"-38%\",\"trend\":\"good\",\"sparkline\":[2.4,2.2,2.0,1.9,1.7,1.5,1.4]},"
                  "{\"label\":\"Prompt Cache Hit\",\"value\":\"99.7%\",\"delta\":\"+18.7%\",\"trend\":\"good\",\"progress\":0.997},"
                  "{\"label\":\"Runtime RSS\",\"value\":\"68 MB\",\"delta\":\"-24%\",\"trend\":\"good\",\"sparkline\":[92,89,85,80,74,70,68]}"
                  "]}\n"
                  "```\n\n"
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
                  "```cpp title=\"apps/desktop-vk/view/usage.cpp:42-48\"\n"
                  "auto series = bridge.snapshot().usage.series(UsageRange::d7);\n"
                  "std::ranges::sort(series.agents, std::ranges::greater{}, &AgentUsageSummary::total_tokens);\n"
                  "if (auto preview = bridge.read_workspace_file(\"apps/desktop-vk/model/types.hpp\"); "
                  "!preview.empty()) {\n"
                  "  render_code_inspector(preview);\n"
                  "}\n"
                  "```\n\n"
                  "| Component | Frame Budget | Delta | Memory | Status |\n"
                  "| :--- | ---: | ---: | ---: | :--- |\n"
                  "| SDF UI + Hatched Bars | 0.9ms | -35% | 2.4MB | Ready |\n"
                  "| HarfBuzz + Inter `tnum` | 0.3ms | -18% | 1.3MB | Ready |\n"
                  "| 2D SDF Mascots (×6) | 0.5ms | -12% | 0.2MB | Verified |\n\n"
                  "> [!TIP]\n"
                  "> Select any Markdown text across messages, files, or tables and press `Ctrl+C` to copy clean text[^1].\n\n"
                  "```ui:actions\n"
                  "{\"prompt\":\"Quick follow-ups\",\"items\":["
                  "{\"label\":\"Inspect types.hpp\",\"kind\":\"open_file\",\"value\":\"apps/desktop-vk/model/types.hpp\",\"primary\":true},"
                  "{\"label\":\"Compare light & dark builds\",\"kind\":\"send\",\"value\":\"Run a visual regression pass across light and dark showcase views.\"},"
                  "{\"label\":\"Copy build command\",\"kind\":\"copy\",\"value\":\"xmake build -j4 orangutan-desktop && xmake test -j4\"}"
                  "]}\n"
                  "```\n\n"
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

  // Dedicated Intelligent UI Lab room exercising all 6 explicit blocks and every implicit upgrade.
  impl_->conv_messages["room-iui"] = {
      ChatMessage{
          .id = "iui-user-1",
          .is_user = true,
          .speaker = CompanionId::fern,
          .text = "整理一份纯 Vulkan Markdown Intelligent UI 工程简报：包含指标卡、分组柱状图/面积图/环图、原生标签页、流水线步骤、方案对比、快捷操作，以及智能表格、任务列表、折叠诊断与代码差异。",
          .streaming = false,
          .kind = ChatItemKind::message,
          .timestamp_label = "03:50 PM",
          .date_group = "Today",
          .reply_count = 1U,
      },
      ChatMessage{
          .id = "iui-fern-1",
          .is_user = false,
          .speaker = CompanionId::fern,
          .text =
              "### Intelligent UI Engine — Pure-Vulkan Engineering Briefing\n\n"
              "All six declarative blocks and implicit GFM upgrades run inside the single-pass GLSL 450 SDF "
              "pipeline with zero browser shell and zero shader churn[^1]. See "
              "[desktop-ui.md](docs/design-docs/desktop-ui.md) for the full contract.\n\n"
              "```ui:metrics\n"
              "{\"title\":\"Pure-Vulkan Engine Telemetry\",\"items\":["
              "{\"label\":\"Frame Time (p95)\",\"value\":\"1.4 ms\",\"delta\":\"-38%\",\"trend\":\"good\",\"sparkline\":[2.4,2.2,2.0,1.9,1.7,1.5,1.4]},"
              "{\"label\":\"Prompt Cache Hit\",\"value\":\"99.7%\",\"delta\":\"+18.7%\",\"trend\":\"good\",\"progress\":0.997},"
              "{\"label\":\"Glyph Atlas Load\",\"value\":\"61%\",\"delta\":\"+4.2%\",\"trend\":\"neutral\",\"progress\":0.61},"
              "{\"label\":\"SSBO Headroom\",\"value\":\"6.9x\",\"delta\":\"+140%\",\"trend\":\"good\",\"sparkline\":[1.8,2.4,3.1,4.2,5.0,6.1,6.9]}"
              "]}\n"
              "```\n\n"
              "```ui:chart\n"
              "{\"chart\":\"bar\",\"title\":\"Pipeline Stage Latency (Before vs After)\",\"unit\":\"ms\","
              "\"labels\":[\"AST Parse\",\"HarfBuzz\",\"Layout\",\"SDF Emit\",\"GPU Draw\"],\"series\":["
              "{\"name\":\"v1.9 Baseline\",\"values\":[0.62,0.58,0.85,0.44,1.10],\"hatched\":true},"
              "{\"name\":\"v2.0 Native\",\"values\":[0.21,0.30,0.42,0.18,0.68]}"
              "]}\n"
              "```\n\n"
              "#### Subsystem Matrix (Sortable & Filterable)\n\n"
              "| Module | Coverage | Delta | Budget | Status |\n"
              "| :--- | ---: | ---: | ---: | :--- |\n"
              "| `iui_ast` JSON & Tabs | 98% | +14.2% | 0.12ms | Verified |\n"
              "| `iui_layout` Charts & KPIs | 94% | +11.8% | 0.28ms | Ready |\n"
              "| `markdown_layout` Tables | 96% | -22.5% | 0.34ms | 已验证 |\n"
              "| `markdown_render` SDF Paint | 91% | -31.0% | 0.41ms | Ready |\n"
              "| `desktop_store` Upsert WAL | 100% | -68.0% | 0.19ms | 就绪 |\n"
              "| `agent_bridge` Coalescer | 88% | -74.0% | 0.08ms | Running |\n"
              "| `chat` Action Wiring | 76% | +9.5% | 0.15ms | 进行中 |\n"
              "| `release_gate` Sign-off | 60% | -5.0% | 0.05ms | Waiting |\n\n"
              "````ui:tabs\n"
              "--- C++26 Core | Zero GPU\n"
              "Pure value transformations inside `desktop-vk-core` keep unit tests instant and deterministic:\n\n"
              "- `iui_ast.{hpp,cpp}` parses forgiving JSON (`allow_exceptions = false`) and Markdown tab sections.\n"
              "- `iui_layout.{hpp,cpp}` emits pure `IuiScene` geometry over `TextMeasurer`.\n\n"
              "```cpp title=\"apps/desktop-vk/doc/iui_ast.hpp:1-12\"\n"
              "enum class IuiKind : std::uint8_t {\n"
              "  unknown = 0, metrics, chart, tabs, steps, cards, actions\n"
              "};\n"
              "```\n"
              "--- Vulkan SDF | 112 B\n"
              "Every Intelligent UI visual maps 1:1 to existing `DrawList` SDF primitives (`rect_gradient`, "
              "`rect_hatched`, `ring`, `arc`, `triangle`) with zero shader pipeline churn:\n\n"
              "- `UiInstance` stays locked at **112 bytes** (`std430` aligned).\n"
              "- Single instanced pass draws rounded tiles, hatched bars, sparklines, and donut arcs.\n"
              "--- SQLite WAL | Incremental\n"
              "`DesktopStore` shares the non-owning `storage::Pool` in `personal.db`:\n\n"
              "- `upsert_message(conv_id, seq, msg)` updates single rows in $\\mathcal{O}(\\log N)$ without "
              "rewriting conversation history.\n"
              "- All writes serialize through one strand-owned FIFO queue to preserve row ordering.\n"
              "````\n\n"
              "```ui:chart\n"
              "{\"chart\":\"area\",\"title\":\"Streaming Token Throughput\",\"unit\":\"tok/s\","
              "\"labels\":[\"0s\",\"2s\",\"4s\",\"6s\",\"8s\",\"10s\",\"12s\"],\"series\":["
              "{\"name\":\"Provider In\",\"values\":[48,112,165,184,172,190,145]},"
              "{\"name\":\"UI Coalesced\",\"values\":[48,110,162,180,170,188,145]}"
              "]}\n"
              "```\n\n"
              "```ui:chart\n"
              "{\"chart\":\"donut\",\"title\":\"Desktop Runtime RSS Breakdown\",\"unit\":\"MB\",\"data\":["
              "{\"label\":\"Glyph Atlas (R8)\",\"value\":18.4},"
              "{\"label\":\"Vulkan Swapchain\",\"value\":16.2},"
              "{\"label\":\"SQLite & FTS5\",\"value\":12.8},"
              "{\"label\":\"Markdown Cache\",\"value\":9.6},"
              "{\"label\":\"Agent Runtime\",\"value\":11.0}"
              "]}\n"
              "```\n\n"
              "```ui:steps\n"
              "{\"title\":\"Release Verification Pipeline\",\"steps\":["
              "{\"title\":\"AST & Intelligent UI Layout Tests\",\"status\":\"done\",\"meta\":\"1.2s\",\"detail\":\"`test-desktop-core` and `test-desktop-model` passed with **0 warnings**.\"},"
              "{\"title\":\"Incremental SQLite & Streaming Coalescer\",\"status\":\"done\",\"meta\":\"0.9s\",\"detail\":\"Verified FIFO write ordering and zero lost tokens across burst streams.\"},"
              "{\"title\":\"Vulkan 1.0 Validation & Offscreen Audit\",\"status\":\"active\",\"meta\":\"running\",\"detail\":\"Capturing Light, Dark, Compact, and `--stream-cut` frames via `VK_LAYER_KHRONOS_validation`.\"},"
              "{\"title\":\"Tag v2.0.0 & Publish Release Notes\",\"status\":\"pending\",\"meta\":\"queued\",\"detail\":\"Awaiting final visual sign-off on `room-iui` and approval gate.\"}"
              "]}\n"
              "```\n\n"
              "```ui:cards\n"
              "{\"title\":\"Rendering Architecture Comparison\",\"columns\":2,\"items\":["
              "{\"title\":\"Pure-Vulkan Native SDF\",\"badge\":\"Recommended\",\"tone\":\"good\",\"recommended\":true,"
              "\"subtitle\":\"Single-pass instanced GLSL 450 + HarfBuzz\","
              "\"points\":[\"**1.4 ms** p95 frame time at 1440x900\",\"**68 MB** total RSS with embedded Inter & STIX Math\",\"Streaming-safe `parse_appended` with zero DOM reflow\"],"
              "\"footer\":\"Zero browser runtime · 112 B UiInstance\"},"
              "{\"title\":\"Embedded WebView / Electron\",\"badge\":\"Baseline\",\"tone\":\"neutral\","
              "\"subtitle\":\"Chromium compositor + IPC bridge\","
              "\"points\":[\"12–18 ms paint latency under dense markdown\",\"~340 MB baseline RSS before workspace load\",\"Requires HTML sanitization and process IPC serialization\"],"
              "\"footer\":\"Higher memory footprint & cold-start lag\"}"
              "]}\n"
              "```\n\n"
              "#### Rollout Checklist\n\n"
              "- [x] Register `iui_ast` and `iui_layout` inside `desktop-vk-core`\n"
              "- [x] Enable incremental `upsert_message` persistence in `personal.db`\n"
              "- [x] Verify prompt-cache stability (`99.7%`) with static desktop overlay\n"
              "- [ ] Complete Light, Dark, and Compact visual sign-off on `room-iui`\n\n"
              "<details>\n"
              "<summary>Diagnostic Trace — Offscreen Validation Pass (42ms)</summary>\n\n"
              "- Swapchain target: `1440x900` RGBA8 offscreen capture under `VK_LAYER_KHRONOS_validation`\n"
              "- Peak `UiInstance` count: `3,184` / `65,536` (**4.9%** utilization)\n"
              "- Glyph atlas occupancy: `61.2%` across Inter 4.1, JetBrains Mono, STIX Two Math, and Noto Sans CJK\n"
              "</details>\n\n"
              "```diff title=\"apps/desktop-vk/shaders/ui.frag:182-194\"\n"
              "- vec4 hatch = mix(base_col, stripe_col, 0.5);\n"
              "- out_color = hatch;\n"
              "+ float phase = fract((local_pos.x + local_pos.y) / stripe_spacing);\n"
              "+ float aa = max(fwidth(phase), 0.02);\n"
              "+ float band = smoothstep(ratio - aa, ratio + aa, phase);\n"
              "+ out_color = mix(stripe_col, base_col, band);\n"
              "```\n\n"
              "```ui:actions\n"
              "{\"prompt\":\"Interactive lab actions\",\"items\":["
              "{\"label\":\"Open Desktop UI Spec\",\"kind\":\"open_file\",\"value\":\"docs/design-docs/desktop-ui.md\",\"primary\":true},"
              "{\"label\":\"Run Full Validation\",\"kind\":\"send\",\"value\":\"Run `make ci` and inspect Light/Dark offscreen screenshots for `room-iui`.\"},"
              "{\"label\":\"Draft Benchmark Prompt\",\"kind\":\"prefill\",\"value\":\"Compare p95 layout times for `room-iui` across 820px and 1440px widths: \"},"
              "{\"label\":\"Copy Capture Command\",\"kind\":\"copy\",\"value\":\"build/linux/x86_64/release/orangutan-desktop --validate --showcase --conversation room-iui --screenshot /tmp/room-iui.png\"}"
              "]}\n"
              "```\n\n"
              "[^1]: All Intelligent UI components fall back cleanly to syntax-highlighted code if JSON validation fails, "
              "and display animated skeleton shimmers while streaming unclosed.\n",
          .streaming = false,
          .kind = ChatItemKind::message,
          .timestamp_label = "03:52 PM",
          .quoted_sender = "You",
          .quoted_text = "整理一份纯 Vulkan Markdown Intelligent UI 工程简报：包含指标卡、分组柱状图/面积图/环图、原生标签页、流水线步骤、方案对比与快捷操作。",
          .ctx_used_tokens = 264800U,
          .ctx_limit_tokens = 1'000'000U,
          .cache_hit_pct = 99.7,
          .latency_ms = 1140U,
          .reactions =
              {
                  MessageReaction{.key = "sparkles", .count = 2U, .user_reacted = true},
                  MessageReaction{.key = "thumbs_up", .count = 1U, .user_reacted = false},
              },
      },
  };
  impl_->conv_session_context["room-iui"] = SessionContextView{
      .saved_messages = 4,
      .summarized_messages = 0,
      .last_input_tokens = 9800U,
      .last_output_tokens = 2450U,
      .last_cache_read_tokens = 9770U,
      .last_model = "claude-opus-4-6",
      .served_profile = "anthropic-primary",
      .valid = true,
  };
  impl_->conv_recalled_notes["room-iui"] = {
      RecalledMemoryHit{
          .id = "n2",
          .title = "Orangutan 原生桌面端视觉原则",
          .scope = "shared",
          .source = "MemoryRecall",
          .score = 0.96,
      },
  };
  impl_->conv_touched_files["room-iui"] = {
      TouchedFileEntry{
          .rel_path = "apps/desktop-vk/shaders/ui.frag",
          .action = "edit",
          .diff_excerpt = "- vec4 hatch = mix(base_col, stripe_col, 0.5);\n+ float aa = max(fwidth(phase), 0.02);",
          .agent = CompanionId::fern,
          .time_label = "03:51 PM",
      },
  };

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
          .tool_name = "CI Workflow Scan",
          .tool_summary = "7-day build cache hit ratio & workflow duration audit",
          .status = "done",
      },
      ChatMessage{
          .id = "ci-2",
          .is_user = false,
          .speaker = CompanionId::pip,
          .text = "Scheduled hourly CI cost check completed with spend within daily target.",
          .kind = ChatItemKind::routine_trigger,
          .timestamp_label = "03:00 AM",
          .date_group = "Thu, Dec 10",
          .tool_name = "CI Spend Audit",
          .tool_summary = "Daily spend $11.09 · workflow duration -40%",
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

  for (const auto cid_emp : bridge_detail::kAllCompanions) {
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
  impl_->usage_records = bridge_detail::generate_showcase_usage_events(ts);
  impl_->state.agents = bridge_detail::default_agent_members({});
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
          .conversation_id = cid,
      },
      ToolExecutionEntry{
          .id = "tl-2",
          .tool_name = "FileWrite",
          .target = "RELEASE_CHECKLIST.md",
          .status = "running",
          .output_excerpt = "Waiting for Pebble approval gate…",
          .diff_excerpt = "+ # v2.0 Release Checklist\n+ - [x] Vulkan 1.0 validation 0 errors\n+ - [x] 17/17 C++26 "
                          "test suites passing",
          .duration_ms = 0U,
          .time_label = "03:46 PM",
          .agent = CompanionId::pebble,
          .conversation_id = cid,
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
          .conversation_id = cid,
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
          .conversation_id = cid,
      },
  };

  impl_->state.active_session_context = SessionContextView{
      .saved_messages = 14,
      .summarized_messages = 6,
      .last_input_tokens = 14200U,
      .last_output_tokens = 3400U,
      .last_cache_read_tokens = 14140U,
      .last_model = "claude-opus-4-6",
      .served_profile = "anthropic-primary",
      .valid = true,
  };
  impl_->conv_session_context[cid] = impl_->state.active_session_context;

  impl_->state.recalled_notes = {
      RecalledMemoryHit{
          .id = "n1",
          .title = "回复风格偏好",
          .scope = "personal",
          .source = "MemoryRecall",
          .score = 0.94,
      },
      RecalledMemoryHit{
          .id = "n2",
          .title = "Orangutan 原生桌面端视觉原则",
          .scope = "shared",
          .source = "MemoryRecall",
          .score = 0.87,
      },
  };
  impl_->conv_recalled_notes[cid] = impl_->state.recalled_notes;

  impl_->state.touched_files = {
      TouchedFileEntry{
          .rel_path = "apps/desktop-vk/shaders/ui.frag",
          .action = "edit",
          .diff_excerpt = "- vec4 hatch = mix(col, stripe, 0.5);\n+ float aa = max(fwidth(phase), 0.02);\n+ base_col = "
                          "mix(stripe_col, base_col, smoothstep(ratio - aa, ratio + aa, phase));",
          .agent = CompanionId::fern,
          .time_label = "03:44 PM",
      },
      TouchedFileEntry{
          .rel_path = "RELEASE_CHECKLIST.md",
          .action = "write",
          .diff_excerpt = "+ # v2.0 Release Checklist\n+ - [x] Vulkan 1.0 validation 0 errors",
          .agent = CompanionId::pebble,
          .time_label = "03:46 PM",
      },
  };
  impl_->conv_touched_files[cid] = impl_->state.touched_files;

  if (impl_->state.workspace_files.empty() && !impl_->state.workspace_path.empty()) {
    impl_->state.workspace_files = bridge_detail::scan_workspace_entries(impl_->state.workspace_path);
  }

  impl_->state.active_mood = CompanionMood::guarding;
  impl_->state.status_line = "小队并行推进中 · 等待确认写入";
}

void AgentBridge::apply_showcase_stream_cut(float fraction) {
  const float clamped = std::clamp(fraction, 0.05F, 1.0F);
  Impl::StateWrite lock{*impl_};
  auto cut_list = [this, clamped](std::vector<ChatMessage>& msgs, CompanionId& cut_speaker) -> bool {
    auto last_assistant = std::ranges::find_last_if(msgs, [](const ChatMessage& m) {
      return !m.is_user && m.kind == ChatItemKind::message && !m.text.empty();
    });
    auto it = last_assistant.begin();
    if (it == msgs.end()) {
      it = std::ranges::find_if(msgs, [](const ChatMessage& m) { return m.id == "m-fern-1"; });
    }
    if (it == msgs.end()) {
      return false;
    }
    if (impl_->showcase_stream_msg_id != it->id || impl_->showcase_stream_full_text.empty()) {
      impl_->showcase_stream_msg_id = it->id;
      impl_->showcase_stream_full_text = it->text;
    }
    const std::string& full = impl_->showcase_stream_full_text;
    ChatMessage target = std::move(*it);
    cut_speaker = target.speaker;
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

  CompanionId cut_speaker = CompanionId::fern;
  if (cut_list(impl_->state.messages, cut_speaker)) {
    impl_->conv_messages[impl_->state.active_conversation_id] = impl_->state.messages;
    impl_->state.busy = true;
    impl_->state.active_mood = CompanionMood::working;
    impl_->state.status_line = std::format("{} 正在流式输出技术方案…", companion_profile(cut_speaker).name);
  }
}

}  // namespace orangutan::vkui
