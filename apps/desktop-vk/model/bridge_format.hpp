#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "model/types.hpp"

namespace orangutan::vkui::bridge_detail {

inline constexpr std::string_view kPersonalScopeKey = "personal:owner";
inline constexpr std::string_view kSharedScopeKey = "workspace:shared";
inline constexpr std::string_view kAgentKey = "oran";
inline constexpr std::size_t kCompanionCount = kMascotShapeCount;
inline constexpr std::size_t kMaxWorkspaceEntries = 1024U;
inline constexpr std::uint8_t kMaxWorkspaceDepth = 3U;
inline constexpr std::size_t kMaxPreviewBytes = 32U * 1024U;
inline constexpr std::size_t kMaxRecentTools = 40U;
inline constexpr std::int64_t kHourMs = 3600LL * 1000LL;
inline constexpr std::int64_t kDayMs = 24LL * kHourMs;

inline constexpr std::string_view kDesktopIntelligentUiGuidance =
    "Desktop Intelligent UI (Orangutan Desktop only):\n"
    "Standard GFM renders with sortable/filterable tables (automatic % bars, signed +/- deltas, and status badges), "
    "<details><summary> disclosures, interactive task lists, file-titled/diff code fences, LaTeX math, and Mermaid.\n"
    "Six optional fenced blocks are also rendered natively when structured visuals improve scannability:\n"
    "- ```ui:metrics``` JSON: "
    "{\"items\":[{\"label\",\"value\",\"delta\",\"trend\":\"good|bad|neutral\",\"sparkline\":[],\"progress\":0..1}]}\n"
    "- ```ui:chart``` JSON: "
    "{\"chart\":\"bar|hbar|line|area|donut\",\"title\",\"unit\",\"labels\":[],\"series\":[{\"name\",\"values\":[]}]}\n"
    "- ```ui:tabs``` Markdown sections separated by `--- Tab Label` (use 4-backtick fence if containing code blocks)\n"
    "- ```ui:steps``` JSON: "
    "{\"steps\":[{\"title\",\"status\":\"done|active|warn|error|pending\",\"meta\",\"detail\"}]}\n"
    "- ```ui:cards``` JSON: "
    "{\"columns\":2,\"items\":[{\"title\",\"subtitle\",\"badge\",\"recommended\":true,\"points\":[],\"footer\"}]}\n"
    "- ```ui:actions``` JSON: "
    "{\"prompt\",\"items\":[{\"label\",\"kind\":\"send|prefill|open_file|copy|open_url\",\"value\",\"primary\":true}]}"
    "\n"
    "Editorial restraint: keep routine answers in concise prose; use Intelligent UI blocks only for real metrics, "
    "charts, multi-option comparisons, pipelines, or actionable next steps, and never fabricate data.\n"
    "Dynamic Agent Teams: there is no fixed built-in team. When a task benefits from parallel specialists, call "
    "TeamCreate / TeamMemberAdd and invent each specialist's name, optional short role, and combinatorial look "
    "(avatar: sprout|fox|cloud|droplet|shield|spark|owl|star; color: tangerine|amber|emerald|sky|coral|violet|teal|"
    "rose|slate; accessory: none|sprout|glasses|visor|halo|antenna|crown|star_pin; behavior: balanced|curious|"
    "energetic|calm|alert|playful).";

inline constexpr std::array<CompanionId, kCompanionCount> kAllCompanions{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
    CompanionId::owl,
    CompanionId::star,
};

[[nodiscard]] std::int64_t now_ms() noexcept;
[[nodiscard]] std::string make_id();
[[nodiscard]] std::string format_clock_12h(std::int64_t epoch_ms);
[[nodiscard]] std::string format_backup_timestamp();
[[nodiscard]] CompanionId companion_from_agent_key(std::string_view key, CompanionId fallback) noexcept;
[[nodiscard]] std::uint32_t thinking_budget_for_effort(ReasoningEffort effort) noexcept;
[[nodiscard]] std::string format_model_effort_label(std::string_view model, ReasoningEffort effort);
[[nodiscard]] std::string truncate_utf8(std::string_view text, std::size_t max_bytes);
[[nodiscard]] std::string summarize_target(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] std::string format_approval_preview(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] std::string extract_file_diff_excerpt(std::string_view tool_name, std::string_view input_json);
[[nodiscard]] CompanionId companion_for_team_member(std::string_view member_name, CompanionId fallback) noexcept;
[[nodiscard]] std::vector<AgentMemberState> default_agent_members(std::string_view default_model);
[[nodiscard]] ConversationSummary
make_lead_conversation(std::string id, CompanionId lead, std::int64_t ts_ms, bool pinned);

}  // namespace orangutan::vkui::bridge_detail
