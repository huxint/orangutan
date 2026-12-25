#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "model/companion.hpp"
#include "model/types.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

// ---------------------------------------------------------------------------
// Shared Pure String & Formatting Helpers
// ---------------------------------------------------------------------------

[[nodiscard]] constexpr char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool icontains(std::string_view haystack, std::string_view needle) noexcept;
[[nodiscard]] bool istarts_with(std::string_view haystack, std::string_view prefix) noexcept;
[[nodiscard]] std::string trim_copy(std::string_view sv);
[[nodiscard]] std::string workspace_basename(std::string_view ws_path);
[[nodiscard]] std::string format_tokens_compact(std::uint64_t tokens);
[[nodiscard]] inline std::string format_compact_tokens(std::uint64_t tokens) {
  return format_tokens_compact(tokens);
}
[[nodiscard]] std::string format_byte_size(std::uint64_t bytes);
[[nodiscard]] std::string compact_model_label(std::string_view model);
[[nodiscard]] std::string effort_to_string(ReasoningEffort effort);
[[nodiscard]] std::string_view effort_short_label(ReasoningEffort effort) noexcept;

/// Format an epoch-ms timestamp relative to `now_ms` ("just now", "4m ago", "2h ago", "yesterday", "3d ago").
[[nodiscard]] std::string
format_relative_time_ms(std::int64_t ts_ms, std::int64_t now_ms, std::string_view fallback = {});

/// Scoped shared view helpers (kept in `view_util` to avoid unqualified collisions with view-local helpers).
namespace view_util {

[[nodiscard]] inline std::string format_compact_tokens(std::uint64_t tokens) {
  return orangutan::vkui::format_tokens_compact(tokens);
}

[[nodiscard]] inline std::string format_byte_size(std::uint64_t bytes) {
  return orangutan::vkui::format_byte_size(bytes);
}

[[nodiscard]] inline bool contains_icase(std::string_view haystack, std::string_view needle) noexcept {
  return orangutan::vkui::icontains(haystack, needle);
}

[[nodiscard]] constexpr std::string_view path_basename(std::string_view path) noexcept {
  while (path.size() > 1U && (path.back() == '/' || path.back() == '\\')) {
    path.remove_suffix(1U);
  }
  const std::size_t pos = path.find_last_of("/\\");
  return (pos == std::string_view::npos) ? path : path.substr(pos + 1U);
}

[[nodiscard]] const ConversationSummary* find_active_conversation(const AgentSnapshot& snap) noexcept;
[[nodiscard]] const PendingApprovalView* active_approval_for_chat(const AgentSnapshot& snap) noexcept;
[[nodiscard]] std::vector<std::string_view> split_preview_lines(std::string_view text, std::size_t max_lines = 6U);

}  // namespace view_util

// ---------------------------------------------------------------------------
// Domain Presence & Companion Helpers
// ---------------------------------------------------------------------------

[[nodiscard]] constexpr std::size_t companion_slot(CompanionId id) noexcept {
  const auto idx = static_cast<std::size_t>(id);
  return idx < kMascotShapeCount ? idx : 0U;
}

[[nodiscard]] Color agent_status_color(const Theme& theme, AgentOnlineStatus status) noexcept;
[[nodiscard]] AgentOnlineStatus status_for_companion(const AgentSnapshot& snap, CompanionId id) noexcept;
[[nodiscard]] CompanionMood mood_for_status(AgentOnlineStatus status) noexcept;
[[nodiscard]] MascotAppearance lead_appearance(const AgentSnapshot& snap) noexcept;
[[nodiscard]] std::string lead_display_name(const AgentSnapshot& snap);

// ---------------------------------------------------------------------------
// Shared Architectural Surface & Domain Drawing Helpers
// ---------------------------------------------------------------------------

/// Paint a calm rounded architectural content sheet (`theme.surface`) over the outer chrome canvas.
void draw_sheet(UiCtx& ctx, Rect rect, float radius = kSheetRadius);

/// Paint a subtle top fade feather over a scrolled viewport so content dissolves cleanly without a hard hairline.
void draw_scroll_fade(DrawList& dl, Rect viewport, Color surface_bg, float scroll_y, float fade_h = 18.0F);

/// Render an animated combinatorial 2D vector mascot directly onto a DrawList.
void draw_mascot(DrawList& dl,
                 const MascotAppearance& appearance,
                 float cx,
                 float cy,
                 float radius,
                 CompanionMood mood,
                 float time_sec,
                 bool animate = true,
                 float pet_bounce = 0.0F,
                 float hover_amount = 0.0F,
                 std::uint32_t phase_seed = 0U);

/// Render an animated 2D vector mascot by silhouette ID directly onto a DrawList.
void draw_companion(DrawList& dl,
                    CompanionId id,
                    float cx,
                    float cy,
                    float radius,
                    CompanionMood mood,
                    float time_sec,
                    bool animate = true,
                    float pet_bounce = 0.0F,
                    float hover_amount = 0.0F);

/// Render an interactive combinatorial mascot avatar with optional bottom-right cutout presence dot.
/// Pass a non-zero `hover_id` for scrolling lists so the hover spring stays stable across scroll offsets.
void draw_avatar_mascot(UiCtx& ctx,
                        float cx,
                        float cy,
                        float size,
                        const MascotAppearance& appearance,
                        CompanionMood mood,
                        bool animate,
                        float bounce = 0.0F,
                        bool show_status_dot = false,
                        AgentOnlineStatus status = AgentOnlineStatus::online,
                        std::optional<Color> status_cutout = std::nullopt,
                        std::uint32_t phase_seed = 0U,
                        std::uint64_t hover_id = 0ULL);

/// Render an interactive companion avatar with optional bottom-right cutout presence dot.
void draw_avatar_companion(UiCtx& ctx,
                           float cx,
                           float cy,
                           float size,
                           CompanionId id,
                           CompanionMood mood,
                           bool animate,
                           float bounce = 0.0F,
                           bool show_status_dot = false,
                           AgentOnlineStatus status = AgentOnlineStatus::online,
                           std::optional<Color> status_cutout = std::nullopt,
                           std::uint64_t hover_id = 0ULL);

/// Render a borderless tonal circular `#` channel badge.
void draw_avatar_channel(UiCtx& ctx, float cx, float cy, float size, bool highlighted = false);

}  // namespace orangutan::vkui
