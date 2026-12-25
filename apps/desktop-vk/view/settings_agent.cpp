#include "view/settings_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "ui/widgets.hpp"

namespace orangutan::vkui::settings_detail {
namespace {

constexpr std::array<std::uint64_t, 8> kContextStops{
    16384U,
    32768U,
    65536U,
    131072U,
    200000U,
    512000U,
    1'000'000U,
    2'000'000U,
};

[[nodiscard]] int effort_to_index(ReasoningEffort effort) noexcept {
  switch (effort) {
    case ReasoningEffort::low:
      return 0;
    case ReasoningEffort::medium:
      return 1;
    case ReasoningEffort::high:
      return 2;
    case ReasoningEffort::xhigh:
      return 3;
  }
  return 2;
}

[[nodiscard]] ReasoningEffort index_to_effort(int idx) noexcept {
  switch (idx) {
    case 0:
      return ReasoningEffort::low;
    case 1:
      return ReasoningEffort::medium;
    case 3:
      return ReasoningEffort::xhigh;
    default:
      return ReasoningEffort::high;
  }
}

[[nodiscard]] int policy_to_index(std::string_view policy) noexcept {
  if (policy == "allow") {
    return 1;
  }
  if (policy == "deny") {
    return 2;
  }
  return 0;
}

[[nodiscard]] std::string index_to_policy(int idx) {
  switch (idx) {
    case 1:
      return "allow";
    case 2:
      return "deny";
    default:
      return "ask";
  }
}

[[nodiscard]] std::string format_context_tokens(std::uint64_t tokens) {
  if (tokens >= 1'000'000U) {
    if (tokens % 1'000'000U == 0U) {
      return std::format("{}M tokens", tokens / 1'000'000U);
    }
    return std::format("{:.1f}M tokens", static_cast<double>(tokens) / 1'000'000.0);
  }
  return std::format("{}K tokens", std::max<std::uint64_t>(1U, (tokens + 500U) / 1000U));
}

}  // namespace

void render_page_providers(UiCtx& ctx,
                           const AgentSnapshot& snap,
                           const SettingsSheetState& state,
                           SettingsBodyCtx& bctx,
                           float x,
                           float& y,
                           float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  if (snap.demo_mode) {
    const Rect banner{x, y, w, 46.0F};
    if (is_y_visible(bctx, banner.y, banner.bottom())) {
      ctx.dl.rect(banner, 9.0F, th.amber_soft);
      ctx.dl.icon(IconKind::alert_circle, banner.x + 18.0F, banner.center_y(), 15.0F, th.amber);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           banner.x + 34.0F,
                           banner.y,
                           banner.h,
                           "Local Demo mode active — pass --config <file> to connect live HTTP provider profiles.",
                           type::label,
                           th.text,
                           FontStyle::medium,
                           std::max(40.0F, banner.w - 46.0F),
                           true);
    }
    y += banner.h + 16.0F;
  }

  note_setting_y(bctx, "route", y);
  const float route_hl = row_highlight_alpha(state, "route");
  if (route_hl > 0.01F && is_y_visible(bctx, y - 4.0F, y + 60.0F)) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 64.0F},
                8.0F,
                th.accent_soft.with_alpha(route_hl * 0.85F),
                th.accent_line.with_alpha(route_hl * 0.7F),
                1.0F);
  }
  draw_section_label(ctx, bctx, x, y, "Active failover route");
  if (s.route_chain.empty()) {
    if (is_y_visible(bctx, y, y + 28.0F)) {
      draw_text(ctx.dl, ctx.atlas, x, y, "local-demo (built-in deterministic provider)", type::ui, th.subtext);
    }
    y += 28.0F;
  } else {
    float rx = x;
    const float max_rx = x + w;
    for (std::size_t i = 0U; i < s.route_chain.size(); ++i) {
      const bool primary = (i == 0U);
      const float est_w = ctx.atlas.measure_text(s.route_chain[i], type::label, FontStyle::medium) + 18.0F;
      if (rx > x && rx + est_w > max_rx) {
        rx = x;
        y += 28.0F;
      }
      if (is_y_visible(bctx, y, y + 24.0F)) {
        const float pw = draw_badge(ctx,
                                    rx,
                                    y,
                                    s.route_chain[i],
                                    primary ? th.accent_soft : th.panel,
                                    primary ? th.accent : th.text,
                                    type::label);
        rx += pw;
      } else {
        rx += est_w;
      }
      if (i + 1U < s.route_chain.size()) {
        if (rx + 20.0F <= max_rx) {
          if (is_y_visible(bctx, y, y + 24.0F)) {
            ctx.dl.icon(IconKind::chevron_right, rx + 10.0F, y + 11.0F, 11.0F, th.muted);
          }
          rx += 20.0F;
        } else {
          rx = x;
          y += 28.0F;
        }
      }
    }
    y += 34.0F;
  }
  y += 14.0F;

  note_setting_y(bctx, "profiles", y);
  const float prof_hl = row_highlight_alpha(state, "profiles");
  if (prof_hl > 0.01F && is_y_visible(bctx, y - 4.0F, y + 26.0F)) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 30.0F}, 8.0F, th.accent_soft.with_alpha(prof_hl * 0.85F));
  }
  draw_section_label(ctx, bctx, x, y, "Configured profiles");

  if (s.profiles.empty()) {
    const Rect empty_card{x, y, w, 54.0F};
    if (is_y_visible(bctx, empty_card.y, empty_card.bottom())) {
      draw_card(ctx, empty_card, 10.0F, false);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           empty_card.x + 14.0F,
                           empty_card.y,
                           empty_card.h,
                           "No external provider profiles configured in host config.",
                           type::ui,
                           th.muted,
                           FontStyle::regular,
                           std::max(40.0F, empty_card.w - 28.0F),
                           true);
    }
    y += empty_card.h + 14.0F;
  } else {
    for (const ProviderProfileInfo& p : s.profiles) {
      const Rect card{x, y, w, 82.0F};
      if (is_y_visible(bctx, card.y, card.bottom())) {
        draw_card(ctx, card, 10.0F, false);

        // Line 1: Profile name + protocol badge + credential env status (presence bool only; C5)
        float status_w = 0.0F;
        if (!p.api_key_env.empty()) {
          const std::string status_lbl = std::format("{} · {}", p.api_key_env, p.api_key_set ? "Set" : "Missing");
          status_w = ctx.atlas.measure_text(status_lbl, type::meta, FontStyle::medium) + 16.0F;
          draw_badge(ctx,
                     card.x + card.w - 14.0F - status_w,
                     card.y + 10.0F,
                     status_lbl,
                     p.api_key_set ? th.green_soft : th.amber_soft,
                     p.api_key_set ? th.green : th.amber,
                     type::meta);
        } else {
          status_w = ctx.atlas.measure_text("Local / No Key", type::meta, FontStyle::medium) + 16.0F;
          draw_badge(ctx,
                     card.x + card.w - 14.0F - status_w,
                     card.y + 10.0F,
                     "Local / No Key",
                     th.surface,
                     th.muted,
                     type::meta);
        }

        const float left_limit = card.x + card.w - 22.0F - status_w;
        const float proto_w =
            !p.protocol.empty() ? (ctx.atlas.measure_text(p.protocol, type::meta, FontStyle::medium) + 16.0F) : 0.0F;
        const float name_max_w =
            std::max(40.0F, left_limit - (card.x + 14.0F) - (proto_w > 0.0F ? (proto_w + 8.0F) : 0.0F));
        const float name_w = std::min(name_max_w,
                                      draw_text_ellipsis(ctx.dl,
                                                         ctx.atlas,
                                                         card.x + 14.0F,
                                                         card.y + 12.0F,
                                                         name_max_w,
                                                         p.name,
                                                         type::ui,
                                                         th.text,
                                                         FontStyle::semibold));
        if (!p.protocol.empty() && card.x + 14.0F + name_w + 8.0F + proto_w <= left_limit + 2.0F) {
          draw_badge(ctx,
                     card.x + 14.0F + name_w + 8.0F,
                     card.y + 10.0F,
                     p.protocol,
                     th.surface,
                     th.subtext,
                     type::meta);
        }

        // Line 2: Model + Cache status
        draw_text_ellipsis(ctx.dl,
                           ctx.atlas,
                           card.x + 14.0F,
                           card.y + 37.0F,
                           std::max(60.0F, card.w - 140.0F),
                           p.model.empty() ? "(default model)" : p.model,
                           type::code,
                           th.text,
                           FontStyle::mono);
        const std::string_view cache_lbl = p.prompt_cache_enabled ? "Prompt cache on" : "Cache off";
        const float cw = ctx.atlas.measure_text(cache_lbl, type::meta, FontStyle::regular);
        draw_text(ctx.dl,
                  ctx.atlas,
                  card.x + card.w - 14.0F - cw,
                  card.y + 38.0F,
                  cache_lbl,
                  type::meta,
                  p.prompt_cache_enabled ? th.green : th.muted);

        // Line 3: Sanitized Base URL (strips any userinfo/query credentials; C5)
        const std::string safe_url =
            p.base_url.empty() ? std::string{"Default vendor endpoint"} : sanitize_display_url(p.base_url);
        draw_text_ellipsis(ctx.dl,
                           ctx.atlas,
                           card.x + 14.0F,
                           card.y + 57.0F,
                           std::max(40.0F, card.w - 28.0F),
                           safe_url,
                           type::meta,
                           th.muted,
                           FontStyle::mono);
      }
      y += card.h + 10.0F;
    }
  }

  y += 12.0F;

  note_setting_y(bctx, "open_config", y);
  const std::string cfg_path = s.config_path.empty() ? std::string{"(none — local demo defaults)"} : s.config_path;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Configuration file",
      cfg_path,
      s.config_path.empty() ? 0.0F : 146.0F,
      [&ctx, path = s.config_path](Rect r) {
        if (path.empty()) {
          return;
        }
        const float bw = std::min(138.0F, r.w);
        draw_button(
            ctx,
            Rect{r.x + r.w - bw, r.center_y() - 14.0F, bw, 28.0F},
            "Open config",
            ButtonVariant::secondary,
            [open_fn = ctx.on_open_url, toast = ctx.on_show_toast, uri = file_uri(path)]() {
              if (open_fn) {
                open_fn(uri);
              }
              if (toast) {
                toast("Opening config file");
              }
            },
            IconKind::external_link);
      },
      row_highlight_alpha(state, "open_config"),
      false);
}

void render_page_models(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        SettingsSheetState& state,
                        SettingsBodyCtx& bctx,
                        float x,
                        float& y,
                        float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  note_setting_y(bctx, "default_model", y);
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Default model",
      "Persisted desktop override used for new conversation turns",
      236.0F,
      [&ctx, &state, &s, &bctx](Rect r) {
        const Rect btn{r.x, r.center_y() - 15.0F, r.w, 30.0F};
        bctx.model_anchor = btn;
        draw_select_button(
            ctx,
            btn,
            s.model_name.empty() ? "Select model" : s.model_name,
            state.model_dropdown_open,
            [&state]() { state.model_dropdown_open = !state.model_dropdown_open; },
            kModelSelectId);
      },
      row_highlight_alpha(state, "default_model"));

  note_setting_y(bctx, "reasoning_effort", y);
  static constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Reasoning effort",
      "Extended thinking budget tier for supported reasoning models",
      252.0F,
      [&ctx, &intents, &s](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kEffortLabels,
            effort_to_index(s.reasoning_effort),
            [&intents, model = s.model_name](int idx) {
              const ReasoningEffort eff = index_to_effort(idx);
              intents.push(SetModelAndEffortIntent{
                  .model = model,
                  .effort = eff,
                  .toast_message = std::format("Reasoning effort: {}",
                                               kEffortLabels[static_cast<std::size_t>(std::clamp(idx, 0, 3))]),
              });
            },
            type::label,
            widget_id("settings.models.effort"));
      },
      row_highlight_alpha(state, "reasoning_effort"));

  note_setting_y(bctx, "context_budget", y);
  if (is_y_visible(bctx, y, y + 108.0F)) {
    const float ctx_hl = row_highlight_alpha(state, "context_budget");
    if (ctx_hl > 0.01F) {
      ctx.dl.rect(Rect{x - 10.0F, y + 3.0F, w + 20.0F, 98.0F},
                  8.0F,
                  th.accent_soft.with_alpha(ctx_hl * 0.85F),
                  th.accent_line.with_alpha(ctx_hl * 0.7F),
                  1.0F);
    }
    const std::string budget_str = format_context_tokens(s.context_budget);
    const float bw = ctx.atlas.measure_text(budget_str, type::code, FontStyle::mono);
    draw_text(ctx.dl, ctx.atlas, x, y + 12.0F, "Context window", type::ui, th.text, FontStyle::medium);
    draw_text(ctx.dl, ctx.atlas, x + w - bw, y + 12.0F, budget_str, type::code, th.accent, FontStyle::mono);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       x,
                       y + 33.0F,
                       w,
                       "Automatic runtime compaction triggers as context approaches this budget",
                       type::label,
                       th.muted);

    const Rect slider_rect{x, y + 56.0F, w, 24.0F};
    draw_log_slider(
        ctx,
        slider_rect,
        kCtxSliderId,
        kContextStops,
        s.context_budget,
        [&intents](std::uint64_t next_budget) { intents.push(SetContextBudgetIntent{.tokens = next_budget}); });

    constexpr float kSliderThumbR = 7.0F;
    const float track_x = slider_rect.x + kSliderThumbR;
    const float track_w = std::max(8.0F, slider_rect.w - kSliderThumbR * 2.0F);
    const double min_log = std::log2(static_cast<double>(kContextStops.front()));
    const double max_log = std::log2(static_cast<double>(kContextStops.back()));
    const float norm_200k = static_cast<float>((std::log2(200000.0) - min_log) / std::max(0.001, max_log - min_log));
    const float mid_x = track_x + track_w * norm_200k;

    draw_text(ctx.dl, ctx.atlas, x, y + 81.0F, "16K", type::meta, th.muted, FontStyle::mono);
    const float mid_w = ctx.atlas.measure_text("200K", type::meta, FontStyle::mono);
    draw_text(ctx.dl,
              ctx.atlas,
              std::round(mid_x - mid_w * 0.5F),
              y + 81.0F,
              "200K",
              type::meta,
              th.muted,
              FontStyle::mono);
    const float end_w = ctx.atlas.measure_text("2M", type::meta, FontStyle::mono);
    draw_text(ctx.dl, ctx.atlas, x + w - end_w, y + 81.0F, "2M", type::meta, th.muted, FontStyle::mono);
  }
  y += 108.0F;
}

void render_page_permissions(UiCtx& ctx,
                             IntentQueue& intents,
                             const AgentSnapshot& snap,
                             const SettingsSheetState& state,
                             SettingsBodyCtx& bctx,
                             float x,
                             float& y,
                             float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  // Session-only policy (never persisted to disk).
  note_setting_y(bctx, "session_policy", y);
  static constexpr std::array<std::string_view, 3> kPolicyLabels{"Ask", "Allow", "Deny"};
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Session permission policy",
      "Applies to external tool calls in this session only (never saved to disk)",
      198.0F,
      [&ctx, &intents, &snap](Rect r) {
        draw_segmented_control(
            ctx,
            Rect{r.x, r.center_y() - 14.0F, r.w, 28.0F},
            kPolicyLabels,
            policy_to_index(snap.permission_policy),
            [&intents](int idx) {
              const std::string p = index_to_policy(idx);
              intents.push(SetPermissionPolicyIntent{.policy = p});
              intents.push(ShowToastIntent{.text = std::format("Session policy: {}", p)});
            },
            type::label,
            widget_id("settings.permissions.policy"));
      },
      row_highlight_alpha(state, "session_policy"));

  y += 16.0F;
  note_setting_y(bctx, "config_rules", y);
  const float rules_hl = row_highlight_alpha(state, "config_rules");
  if (rules_hl > 0.01F && is_y_visible(bctx, y - 4.0F, y + 26.0F)) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 30.0F}, 8.0F, th.accent_soft.with_alpha(rules_hl * 0.85F));
  }
  draw_section_label(ctx, bctx, x, y, "Configured permission rules (read-only)");

  if (s.permission_rules.empty()) {
    const Rect empty_card{x, y, w, 52.0F};
    if (is_y_visible(bctx, empty_card.y, empty_card.bottom())) {
      draw_card(ctx, empty_card, 10.0F, false);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           empty_card.x + 14.0F,
                           empty_card.y,
                           empty_card.h,
                           "No explicit rules in config — session default policy governs all tools.",
                           type::label,
                           th.muted,
                           FontStyle::regular,
                           std::max(40.0F, empty_card.w - 28.0F),
                           true);
    }
    y += empty_card.h + 14.0F;
  } else {
    const float col0 = x;
    const float verdict_w = std::min(68.0F, w * 0.30F);
    const float rem = std::max(60.0F, w - verdict_w);
    const float col1 = x + verdict_w;
    const float col1_w = std::round(rem * 0.30F);
    const float col2 = col1 + col1_w;
    const float col2_w = std::round(rem * 0.32F);
    const float col3 = col2 + col2_w;
    const float col3_w = std::max(24.0F, x + w - col3);
    constexpr float kHdrH = 26.0F;
    if (is_y_visible(bctx, y, y + kHdrH)) {
      draw_text_centered_y(ctx.dl, ctx.atlas, col0, y, kHdrH, "Verdict", type::meta, th.muted, FontStyle::semibold);
      draw_text_centered_y(ctx.dl, ctx.atlas, col1, y, kHdrH, "Tool", type::meta, th.muted, FontStyle::semibold);
      draw_text_centered_y(ctx.dl, ctx.atlas, col2, y, kHdrH, "Capability", type::meta, th.muted, FontStyle::semibold);
      draw_text_centered_y(ctx.dl, ctx.atlas, col3, y, kHdrH, "Pattern", type::meta, th.muted, FontStyle::semibold);
    }
    y += kHdrH + 4.0F;

    constexpr float kRowH = 38.0F;
    for (const PermissionRuleInfo& rule : s.permission_rules) {
      if (is_y_visible(bctx, y, y + kRowH)) {
        const bool is_allow = (rule.verdict == "allow");
        const bool is_deny = (rule.verdict == "deny");
        const Color vbg = is_allow ? th.green_soft : (is_deny ? th.red_soft : th.amber_soft);
        const Color vfg = is_allow ? th.green : (is_deny ? th.red : th.amber);
        draw_badge(ctx, col0, y + (kRowH - 20.0F) * 0.5F, rule.verdict, vbg, vfg, type::meta);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             col1,
                             y,
                             kRowH,
                             rule.tool_pattern,
                             type::code,
                             th.text,
                             FontStyle::mono,
                             std::max(24.0F, col1_w - 8.0F),
                             true);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             col2,
                             y,
                             kRowH,
                             rule.capability,
                             type::meta,
                             th.subtext,
                             FontStyle::mono,
                             std::max(24.0F, col2_w - 8.0F),
                             true);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             col3,
                             y,
                             kRowH,
                             rule.input_pattern,
                             type::meta,
                             th.muted,
                             FontStyle::mono,
                             col3_w,
                             true);
      }
      y += kRowH;
    }
    y += 14.0F;
  }

  if (!s.extra_read_roots.empty() || !s.extra_write_roots.empty()) {
    draw_section_label(ctx, bctx, x, y, "Extra workspace roots");
    for (const auto& r : s.extra_read_roots) {
      if (is_y_visible(bctx, y, y + 28.0F)) {
        draw_badge(ctx, x, y + 2.0F, "READ", th.panel, th.subtext, type::meta);
        draw_text_ellipsis(ctx.dl,
                           ctx.atlas,
                           x + 56.0F,
                           y + 3.0F,
                           std::max(40.0F, w - 56.0F),
                           r,
                           type::code,
                           th.text,
                           FontStyle::mono);
      }
      y += 28.0F;
    }
    for (const auto& r : s.extra_write_roots) {
      if (is_y_visible(bctx, y, y + 28.0F)) {
        draw_badge(ctx, x, y + 2.0F, "WRITE", th.amber_soft, th.amber, type::meta);
        draw_text_ellipsis(ctx.dl,
                           ctx.atlas,
                           x + 60.0F,
                           y + 3.0F,
                           std::max(40.0F, w - 60.0F),
                           r,
                           type::code,
                           th.text,
                           FontStyle::mono);
      }
      y += 28.0F;
    }
  }
}

}  // namespace orangutan::vkui::settings_detail
