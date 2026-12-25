#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "model/intents.hpp"
#include "model/types.hpp"
#include "ui/ui_ctx.hpp"
#include "view/settings.hpp"

namespace orangutan::vkui::settings_detail {

inline constexpr std::uint64_t kModelSelectId = widget_id("settings.models.select");
inline constexpr std::uint64_t kCtxSliderId = widget_id("settings.models.ctx_slider");

struct SettingsBodyCtx {
  float start_y{0.0F};
  float clip_top{0.0F};
  float clip_bot{0.0F};
  std::string_view highlight_setting_id{};
  std::optional<float> highlight_target_offset{};
  Rect model_anchor{};
};

[[nodiscard]] inline bool is_y_visible(const SettingsBodyCtx& bctx, float y0, float y1) noexcept {
  return y1 >= bctx.clip_top && y0 <= bctx.clip_bot;
}

inline void note_setting_y(SettingsBodyCtx& bctx, std::string_view setting_id, float current_y) noexcept {
  if (!bctx.highlight_setting_id.empty() && bctx.highlight_setting_id == setting_id &&
      !bctx.highlight_target_offset.has_value()) {
    bctx.highlight_target_offset = current_y - bctx.start_y;
  }
}

[[nodiscard]] float row_highlight_alpha(const SettingsSheetState& state, std::string_view setting_id) noexcept;
void draw_section_label(UiCtx& ctx, const SettingsBodyCtx& bctx, float x, float& y, std::string_view label);
[[nodiscard]] std::string format_bytes(std::uint64_t bytes);
[[nodiscard]] std::string file_uri(std::string_view path);
[[nodiscard]] std::string sanitize_display_url(std::string_view url);

// Personal group (`settings_personal.cpp`)
void render_page_appearance(UiCtx& ctx,
                            const SettingsSheetState& state,
                            const SettingsSheetCallbacks& cbs,
                            SettingsBodyCtx& bctx,
                            float x,
                            float& y,
                            float w);

void render_page_chat(UiCtx& ctx,
                      const SettingsSheetState& state,
                      md::MarkdownCache& md_cache,
                      const SettingsSheetCallbacks& cbs,
                      SettingsBodyCtx& bctx,
                      float x,
                      float& y,
                      float w);

// Agent group (`settings_agent.cpp`)
void render_page_providers(UiCtx& ctx,
                           const AgentSnapshot& snap,
                           const SettingsSheetState& state,
                           SettingsBodyCtx& bctx,
                           float x,
                           float& y,
                           float w);

void render_page_models(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        SettingsSheetState& state,
                        SettingsBodyCtx& bctx,
                        float x,
                        float& y,
                        float w);

void render_page_permissions(UiCtx& ctx,
                             IntentQueue& intents,
                             const AgentSnapshot& snap,
                             const SettingsSheetState& state,
                             SettingsBodyCtx& bctx,
                             float x,
                             float& y,
                             float w);

// System group (`settings_system.cpp`)
void render_page_memory(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        SettingsSheetState& state,
                        const SettingsSheetCallbacks& cbs,
                        SettingsBodyCtx& bctx,
                        float x,
                        float& y,
                        float w);

void render_page_storage(UiCtx& ctx,
                         IntentQueue& intents,
                         const AgentSnapshot& snap,
                         const SettingsSheetState& state,
                         SettingsBodyCtx& bctx,
                         float x,
                         float& y,
                         float w);

void render_page_shortcuts(UiCtx& ctx,
                           const SettingsSheetState& state,
                           SettingsBodyCtx& bctx,
                           float x,
                           float& y,
                           float w);

void render_page_about(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       SettingsSheetState& state,
                       const SettingsSheetCallbacks& cbs,
                       SettingsBodyCtx& bctx,
                       float x,
                       float& y,
                       float w);

}  // namespace orangutan::vkui::settings_detail
