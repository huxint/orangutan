#include "view/chat_composer_popovers.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

/// Suppresses interactive registration (hits, context menus, scroll regions, IME/tooltip) while a popover fades out.
class ScopedFadeOutGuard {
public:
  ScopedFadeOutGuard(UiCtx& ctx, bool active) noexcept
      : ctx_{ctx}, active_{active}, prev_blocked_{ctx.input_blocked}, hits_before_{ctx.hits.size()},
        menus_before_{ctx.context_menus.size()}, scrolls_before_{ctx.scroll_regions.size()},
        prev_ime_{ctx.active_ime_rect}, prev_tooltip_{ctx.pending_tooltip} {
    if (active_) {
      ctx_.input_blocked = true;
    }
  }
  ScopedFadeOutGuard(const ScopedFadeOutGuard&) = delete;
  ScopedFadeOutGuard& operator=(const ScopedFadeOutGuard&) = delete;
  ~ScopedFadeOutGuard() noexcept {
    if (active_) {
      ctx_.hits.resize(hits_before_);
      ctx_.context_menus.resize(menus_before_);
      ctx_.scroll_regions.resize(scrolls_before_);
      ctx_.active_ime_rect = prev_ime_;
      ctx_.pending_tooltip = prev_tooltip_;
      ctx_.input_blocked = prev_blocked_;
    }
  }

private:
  UiCtx& ctx_;
  bool active_{false};
  bool prev_blocked_{false};
  std::size_t hits_before_{0U};
  std::size_t menus_before_{0U};
  std::size_t scrolls_before_{0U};
  std::optional<Rect> prev_ime_{};
  std::optional<TooltipRequest> prev_tooltip_{};
};

[[nodiscard]] int effort_to_idx(ReasoningEffort effort) noexcept {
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

[[nodiscard]] ReasoningEffort idx_to_effort(int idx) noexcept {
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

struct SlashSpec {
  std::string_view cmd;
  std::string_view desc;
  IconKind icon;
};

constexpr std::array<SlashSpec, 10> kSlashSpecs{{
    {"/new", "Start a fresh conversation", IconKind::new_chat},
    {"/tasks", "Open Tasks & Threads", IconKind::rail_tasks},
    {"/routines", "Open Routines & Reminders", IconKind::rail_routines},
    {"/agents", "Customize personal agent & team", IconKind::rail_agents},
    {"/usage", "Open Usage & Cost analytics", IconKind::rail_usage},
    {"/library", "Open Workspace files", IconKind::rail_files},
    {"/memory", "Open Memory notes", IconKind::rail_memory},
    {"/inspector", "Toggle Right Inspector", IconKind::sidebar_right},
    {"/theme", "Toggle Light / Dark mode", IconKind::sun},
    {"/settings", "Open Settings", IconKind::rail_settings},
}};

constexpr std::array<std::string_view, 12> kKnownSlashCommands{{
    "/new",
    "/tasks",
    "/routines",
    "/agents",
    "/usage",
    "/library",
    "/files",
    "/memory",
    "/inspector",
    "/theme",
    "/settings",
    "/clear",
}};

[[nodiscard]] bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
  return a.size() == b.size() &&
         std::ranges::equal(a, b, [](char x, char y) noexcept { return ascii_lower(x) == ascii_lower(y); });
}

}  // namespace

bool is_known_slash_command(std::string_view raw_input) noexcept {
  while (!raw_input.empty() && (raw_input.front() == ' ' || raw_input.front() == '\t' || raw_input.front() == '\r' ||
                                raw_input.front() == '\n')) {
    raw_input.remove_prefix(1U);
  }
  while (!raw_input.empty() && (raw_input.back() == ' ' || raw_input.back() == '\t' || raw_input.back() == '\r' ||
                                raw_input.back() == '\n')) {
    raw_input.remove_suffix(1U);
  }
  if (!raw_input.starts_with('/') || raw_input.contains('\n') || raw_input.contains(' ') || raw_input.contains('\t')) {
    return false;
  }
  return std::ranges::any_of(kKnownSlashCommands,
                             [raw_input](std::string_view cmd) noexcept { return iequals_ascii(raw_input, cmd); });
}

ActiveModelSpec resolve_active_model_spec(const AgentSnapshot& snap) {
  ActiveModelSpec out{
      .model = snap.settings.model_name,
      .effort = snap.settings.reasoning_effort,
      .dm_companion = std::nullopt,
  };
  if (const auto conv_it = std::ranges::find(snap.conversations, snap.active_conversation_id, &ConversationSummary::id);
      conv_it != snap.conversations.end() && conv_it->kind == ConversationKind::employee_dm &&
      conv_it->avatar_companion.has_value()) {
    out.dm_companion = *conv_it->avatar_companion;
    if (const auto agent_it = std::ranges::find(snap.agents, *out.dm_companion, &AgentMemberState::id);
        agent_it != snap.agents.end()) {
      if (!agent_it->assigned_model.empty()) {
        out.model = agent_it->assigned_model;
      }
      out.effort = agent_it->reasoning_effort;
    }
  }
  return out;
}

void draw_composer_autocomplete_popover(UiCtx& ctx,
                                        IntentQueue& intents,
                                        const AgentSnapshot& snap,
                                        ChatViewState& state,
                                        const ChatCallbacks& cbs,
                                        Rect composer_rect,
                                        float bottom_stack_top) {
  const Theme& th = ctx.theme;
  const std::string_view draft = state.composer.text();
  struct AutoItem {
    std::string label;
    std::string detail;
    IconKind icon;
    std::function<void()> on_pick;
  };
  std::vector<AutoItem> auto_items;

  if (draft.starts_with('/') && !draft.contains('\n') && !draft.contains(' ')) {
    for (const auto& sp : kSlashSpecs) {
      if (istarts_with(sp.cmd, draft) || view_util::contains_icase(sp.desc, draft.substr(1U))) {
        auto_items.push_back(AutoItem{
            .label = std::string{sp.cmd},
            .detail = std::string{sp.desc},
            .icon = sp.icon,
            .on_pick =
                [&state, on_slash = cbs.on_run_slash_command, cmd = std::string{sp.cmd}]() {
                  state.composer.clear();
                  if (on_slash) {
                    on_slash(cmd);
                  }
                },
        });
      }
    }
  } else if (!draft.empty()) {
    const std::size_t at_pos = draft.find_last_of('@');
    if (at_pos != std::string_view::npos && (at_pos == 0U || draft[at_pos - 1U] == ' ' || draft[at_pos - 1U] == '\n')) {
      const std::string_view tok = draft.substr(at_pos + 1U);
      if (!tok.contains(' ') && !tok.contains('\n')) {
        if (snap.active_team_run.has_value()) {
          for (const auto& m : snap.active_team_run->members) {
            if (tok.empty() || view_util::contains_icase(m.name, tok) || view_util::contains_icase(m.role, tok)) {
              auto_items.push_back(AutoItem{
                  .label = "@" + m.name,
                  .detail = m.role.empty() ? "Active specialist" : m.role,
                  .icon = IconKind::rail_agents,
                  .on_pick =
                      [&state, at_pos, name = m.name]() {
                        std::string next{state.composer.text().substr(0U, at_pos)};
                        next.append("@").append(name).append(" ");
                        state.composer.set_text(next, false);
                      },
              });
            }
          }
        }
        for (const auto& f : snap.workspace_files) {
          if (f.is_dir) {
            continue;
          }
          if (tok.empty() || view_util::contains_icase(f.name, tok) || view_util::contains_icase(f.rel_path, tok)) {
            auto_items.push_back(AutoItem{
                .label = f.name,
                .detail = f.rel_path,
                .icon = IconKind::file_code,
                .on_pick =
                    [&intents, &state, at_pos, rel = f.rel_path]() {
                      std::string next{state.composer.text().substr(0U, at_pos)};
                      state.composer.set_text(next, false);
                      if (!std::ranges::contains(state.attached_files, rel)) {
                        if (state.attached_files.size() >= 4U) {
                          intents.push(ShowToastIntent{.text = "Up to 4 files can be attached per turn"});
                        } else {
                          state.attached_files.push_back(rel);
                        }
                      }
                    },
            });
            if (auto_items.size() >= 7U) {
              break;
            }
          }
        }
      }
    }
  }

  if (auto_items.empty()) {
    return;
  }

  constexpr float kRowH = 30.0F;
  const std::size_t vis = std::min<std::size_t>(auto_items.size(), 6U);
  const float pop_w = std::min(360.0F, composer_rect.w);
  const float pop_h = static_cast<float>(vis) * kRowH + 10.0F;
  const Rect pop{composer_rect.x, std::max(kTopDragBandHeight + 8.0F, bottom_stack_top - pop_h - 8.0F), pop_w, pop_h};
  draw_elevated_surface(ctx, pop, 10.0F, ElevationTier::popover, th.raised);
  ctx.add_hit(pop, {}, CursorKind::arrow);
  ctx.add_context_menu(pop, []() { return std::vector<ContextMenuItem>{}; });
  if (ctx.is_hovered(pop) && std::abs(ctx.wheel_dy) > 1e-4F) {
    ctx.wheel_consumed = true;
  }

  float py = pop.y + 5.0F;
  for (std::size_t ai = 0U; ai < vis; ++ai) {
    const Rect row{pop.x + 5.0F, py, pop.w - 10.0F, kRowH};
    const bool hov = ctx.is_hovered(row);
    if (hov) {
      ctx.dl.rect(row, 6.0F, th.hover);
    }
    ctx.dl.icon(auto_items[ai].icon, row.x + 14.0F, row.center_y(), 12.5F, hov ? th.accent : th.subtext);
    const float lbl_w = draw_text_centered_y(ctx.dl,
                                             ctx.atlas,
                                             row.x + 28.0F,
                                             row.y,
                                             row.h,
                                             auto_items[ai].label,
                                             type::label,
                                             th.text,
                                             FontStyle::semibold,
                                             row.w * 0.48F,
                                             true);
    const float det_x = row.x + 36.0F + lbl_w;
    if (det_x + 32.0F < row.right()) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           det_x,
                           row.y,
                           row.h,
                           auto_items[ai].detail,
                           type::meta,
                           th.muted,
                           FontStyle::regular,
                           row.right() - det_x - 6.0F,
                           true);
    }
    ctx.add_hit(row, std::move(auto_items[ai].on_pick), CursorKind::pointer);
    py += kRowH;
  }
}

void draw_quick_prompt_popover(UiCtx& ctx,
                               IntentQueue& intents,
                               const AgentSnapshot& snap,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect plus_btn_rect,
                               Rect area,
                               float open_t) {
  if (open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool interactive = state.quick_prompt_menu_open;
  const ScopedFadeOutGuard fade_guard{ctx, !interactive};

  if (interactive) {
    const Rect backdrop{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};
    ctx.add_hit(backdrop, [&state]() { state.quick_prompt_menu_open = false; }, CursorKind::arrow);
    ctx.add_context_menu(backdrop, []() { return std::vector<ContextMenuItem>{}; });
    if (std::abs(ctx.wheel_dy) > 1e-4F) {
      ctx.wheel_consumed = true;
    }
  }

  const std::string file_filter = trim_copy(state.attach_search_editor.text());
  std::vector<const WorkspaceFileEntry*> attachable;
  attachable.reserve(12U);
  for (const auto& entry : snap.workspace_files) {
    if (entry.is_dir) {
      continue;
    }
    if (!file_filter.empty() && !view_util::contains_icase(entry.rel_path, file_filter) &&
        !view_util::contains_icase(entry.name, file_filter)) {
      continue;
    }
    attachable.push_back(&entry);
    if (attachable.size() >= 10U) {
      break;
    }
  }

  constexpr float kPopW = 320.0F;
  constexpr float kPopR = 12.0F;
  constexpr float kRowH = 32.0F;
  constexpr float kHeaderH = 38.0F;
  const float search_h = (state.quick_menu_tab == 1) ? 34.0F : 0.0F;
  const float pop_w = std::min(kPopW, std::max(220.0F, area.w - 24.0F));
  const std::size_t row_count =
      (state.quick_menu_tab == 0) ? kChatQuickPrompts.size() : std::max<std::size_t>(1U, attachable.size());
  const float pop_h = kHeaderH + search_h + static_cast<float>(row_count) * kRowH + 12.0F;
  const float px = std::round(
      std::clamp(plus_btn_rect.x, area.x + 12.0F, std::max(area.x + 12.0F, area.x + area.w - pop_w - 12.0F)));
  const float base_py = std::max(kTopDragBandHeight + 8.0F, plus_btn_rect.y - pop_h - 10.0F);
  const Rect box{px, std::round(base_py + (1.0F - open_t) * 6.0F), pop_w, pop_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (interactive) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  static constexpr std::array<std::string_view, 2> kMenuTabs{"Prompts", "Attach file"};
  draw_segmented_control(
      ctx,
      Rect{box.x + 8.0F, box.y + 7.0F, box.w - 38.0F, 24.0F},
      kMenuTabs,
      state.quick_menu_tab,
      [&state, on_focus = cbs.on_set_focus](int idx) {
        state.quick_menu_tab = idx;
        if (idx == 1 && on_focus) {
          on_focus(kChatAttachSearchFocusId);
        }
      },
      type::meta,
      widget_id("chat.quick_prompt.tabs"));
  if (interactive) {
    draw_icon_button(
        ctx,
        Rect{box.x + box.w - 26.0F, box.y + 9.0F, 20.0F, 20.0F},
        IconKind::close,
        [&state]() { state.quick_prompt_menu_open = false; },
        "Close",
        false,
        10.5F,
        6.0F,
        widget_id("chat.quick_prompt.close"));
  }

  const float row_r = concentric_radius(kPopR, 6.0F);
  float y = box.y + kHeaderH + 2.0F;

  if (state.quick_menu_tab == 1) {
    draw_search_input(ctx,
                      Rect{box.x + 8.0F, y, box.w - 16.0F, 28.0F},
                      state.attach_search_editor,
                      kChatAttachSearchFocusId,
                      "Filter workspace files…",
                      interactive && ctx.active_focus_id == kChatAttachSearchFocusId,
                      [on_focus = cbs.on_set_focus]() {
                        if (on_focus) {
                          on_focus(kChatAttachSearchFocusId);
                        }
                      });
    y += search_h;
  }

  if (state.quick_menu_tab == 0) {
    for (std::size_t qi = 0U; qi < kChatQuickPrompts.size(); ++qi) {
      const auto& item = kChatQuickPrompts[qi];
      const Rect row{box.x + 6.0F, y, box.w - 12.0F, kRowH - 2.0F};
      const bool hovered = interactive && ctx.is_hovered(row);
      const float row_hov = ctx.smooth(widget_id("chat.quick_prompt", qi), hovered ? 1.0F : 0.0F, 22.0F);
      if (row_hov > 0.005F) {
        ctx.dl.rect(row, row_r, th.hover.with_alpha(row_hov));
      }
      ctx.dl.icon(item.icon, row.x + 15.0F, row.center_y(), 13.5F, lerp_color(th.subtext, th.accent, row_hov));
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           row.x + 32.0F,
                           row.y,
                           row.h,
                           item.title,
                           type::ui,
                           th.text,
                           FontStyle::medium,
                           row.w - 40.0F,
                           true);
      if (interactive) {
        ctx.add_hit(
            row,
            [&state, on_focus = cbs.on_set_focus, text = std::string{item.prompt}]() {
              state.composer.set_text(text);
              state.quick_prompt_menu_open = false;
              if (on_focus) {
                on_focus(kChatComposerFocusId);
              }
            },
            CursorKind::pointer);
      }
      y += kRowH;
    }
  } else if (attachable.empty()) {
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         box.x + 14.0F,
                         y,
                         kRowH,
                         "No workspace files indexed",
                         type::label,
                         th.muted,
                         FontStyle::regular);
  } else {
    for (std::size_t fi = 0U; fi < attachable.size(); ++fi) {
      const WorkspaceFileEntry& entry = *attachable[fi];
      const bool attached = std::ranges::contains(state.attached_files, entry.rel_path);
      const Rect row{box.x + 6.0F, y, box.w - 12.0F, kRowH - 2.0F};
      const bool hovered = interactive && ctx.is_hovered(row);
      const float row_hov = ctx.smooth(widget_id("chat.attach_file", fi), hovered ? 1.0F : 0.0F, 22.0F);
      if (attached) {
        ctx.dl.rect(row, row_r, th.accent_soft);
      } else if (row_hov > 0.005F) {
        ctx.dl.rect(row, row_r, th.hover.with_alpha(row_hov));
      }
      ctx.dl.icon(IconKind::file_code,
                  row.x + 15.0F,
                  row.center_y(),
                  13.0F,
                  attached ? th.accent : lerp_color(th.muted, th.accent, row_hov));
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           row.x + 32.0F,
                           row.y,
                           row.h,
                           entry.rel_path,
                           type::label,
                           attached ? th.accent : th.text,
                           attached ? FontStyle::medium : FontStyle::regular,
                           row.w - 54.0F,
                           true);
      if (attached) {
        ctx.dl.icon(IconKind::check, row.x + row.w - 14.0F, row.center_y(), 11.5F, th.accent);
      }
      if (interactive) {
        ctx.add_hit(
            row,
            [&intents, &state, rel = entry.rel_path]() {
              if (const auto it = std::ranges::find(state.attached_files, rel); it != state.attached_files.end()) {
                state.attached_files.erase(it);
              } else if (state.attached_files.size() >= 4U) {
                intents.push(ShowToastIntent{.text = "Up to 4 files can be attached per turn"});
              } else {
                state.attached_files.push_back(rel);
              }
            },
            CursorKind::pointer);
      }
      y += kRowH;
    }
  }

  ctx.dl.set_opacity(prev_op);
}

void draw_composer_model_popover(UiCtx& ctx,
                                 IntentQueue& intents,
                                 const AgentSnapshot& snap,
                                 ChatViewState& state,
                                 const ChatCallbacks& cbs,
                                 Rect chip_rect,
                                 Rect area,
                                 float open_t) {
  if (open_t <= 0.005F) {
    return;
  }
  const Theme& th = ctx.theme;
  const bool interactive = state.model_menu_open;
  const ScopedFadeOutGuard fade_guard{ctx, !interactive};

  if (interactive) {
    const Rect backdrop{0.0F, 0.0F, ctx.logical_w, ctx.logical_h};
    ctx.add_hit(backdrop, [&state]() { state.model_menu_open = false; }, CursorKind::arrow);
    ctx.add_context_menu(backdrop, []() { return std::vector<ContextMenuItem>{}; });
  }

  const ActiveModelSpec active_spec = resolve_active_model_spec(snap);
  std::vector<std::string> models = snap.settings.available_models;
  if (models.empty()) {
    models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
  }
  if (!active_spec.model.empty() && !std::ranges::contains(models, active_spec.model)) {
    models.insert(models.begin(), active_spec.model);
  }

  constexpr float kPopW = 264.0F;
  constexpr float kPopR = 12.0F;
  constexpr float kRowH = 29.0F;
  constexpr float kMaxListH = 180.0F;
  constexpr float kEffortBlockH = 62.0F;
  constexpr float kFooterH = 36.0F;
  const float pop_w = std::min(kPopW, std::max(216.0F, area.w - 24.0F));
  const float total_list_h = static_cast<float>(models.size()) * kRowH;
  const float list_h = std::min(kMaxListH, total_list_h);
  const float pop_h = 26.0F + list_h + 10.0F + kEffortBlockH + kFooterH;
  const float px = std::round(std::clamp(chip_rect.x + chip_rect.w - pop_w,
                                         area.x + 12.0F,
                                         std::max(area.x + 12.0F, area.x + area.w - pop_w - 12.0F)));
  const float base_py = std::max(kTopDragBandHeight + 8.0F, chip_rect.y - pop_h - 10.0F);
  const Rect box{px, std::round(base_py + (1.0F - open_t) * 6.0F), pop_w, pop_h};

  const float prev_op = ctx.dl.opacity();
  ctx.dl.set_opacity(prev_op * open_t);

  draw_elevated_surface(ctx, box, kPopR, ElevationTier::popover);
  if (interactive) {
    ctx.add_hit(box, {}, CursorKind::arrow);
  }

  float y = box.y + 9.0F;
  const std::string model_hdr = active_spec.dm_companion.has_value()
                                    ? std::format("Model · {}", companion_profile(*active_spec.dm_companion).name)
                                    : std::string{"Model"};
  draw_text(ctx.dl, ctx.atlas, box.x + 12.0F, y, model_hdr, type::meta, th.muted, FontStyle::semibold);
  y += 18.0F;

  const auto apply_model_effort =
      [&intents, dm = active_spec.dm_companion](std::string model, ReasoningEffort eff, std::string toast_msg) {
        if (dm.has_value()) {
          intents.push(UpdateAgentConfigIntent{
              .companion = *dm,
              .model = std::move(model),
              .effort = eff,
              .handbook = std::nullopt,
              .toast_message = std::move(toast_msg),
          });
        } else {
          intents.push(SetModelAndEffortIntent{
              .model = std::move(model),
              .effort = eff,
              .toast_message = std::move(toast_msg),
          });
        }
      };

  const Rect list_viewport{box.x + 4.0F, y, box.w - 8.0F, list_h};
  state.model_menu_scroll.set_bounds(total_list_h, list_h);
  if (interactive) {
    if (state.model_menu_scroll.can_scroll() && ctx.is_hovered(list_viewport) && std::abs(ctx.wheel_dy) > 1e-4F) {
      state.model_menu_scroll.scroll_by(-ctx.wheel_dy * 36.0F);
      ctx.request_frame(FrameDemand::active);
    }
    if (std::abs(ctx.wheel_dy) > 1e-4F) {
      ctx.wheel_consumed = true;
    }
  }
  state.model_menu_scroll.step(ctx.dt_sec);
  if (state.model_menu_scroll.is_animating()) {
    ctx.request_frame(FrameDemand::active);
  }

  const float row_r = concentric_radius(kPopR, 6.0F);
  const float scrollbar_reserve = state.model_menu_scroll.can_scroll() ? 8.0F : 0.0F;
  ctx.push_clip(list_viewport);
  for (std::size_t i = 0U; i < models.size(); ++i) {
    const float row_y = list_viewport.y + static_cast<float>(i) * kRowH - state.model_menu_scroll.scroll_y;
    if (row_y + kRowH < list_viewport.y - 2.0F) {
      continue;
    }
    if (row_y > list_viewport.bottom() + 2.0F) {
      break;
    }
    const std::string& m = models[i];
    const Rect row{box.x + 6.0F, row_y, box.w - 12.0F - scrollbar_reserve, kRowH};
    const bool active = (m == active_spec.model);
    const bool hov = interactive && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("chat.model_pop.row", i), (!active && hov) ? 1.0F : 0.0F, 22.0F);
    if (active) {
      ctx.dl.rect(row, row_r, th.accent_soft);
    } else if (hov_t > 0.005F) {
      ctx.dl.rect(row, row_r, th.hover.with_alpha(hov_t));
    }
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         row.x + 10.0F,
                         row.y,
                         row.h,
                         m,
                         type::ui,
                         active ? th.accent : th.text,
                         active ? FontStyle::semibold : FontStyle::regular,
                         std::max(40.0F, row.w - 32.0F),
                         true);
    if (active) {
      ctx.dl.icon(IconKind::check, row.x + row.w - 13.0F, row.center_y(), 12.0F, th.accent);
    }
    if (interactive) {
      ctx.add_hit(
          row,
          [apply_model_effort, &state, m, eff = active_spec.effort]() {
            apply_model_effort(m, eff, std::format("Model: {}", m));
            state.model_menu_open = false;
          },
          CursorKind::pointer);
    }
  }
  ctx.pop_clip();
  if (state.model_menu_scroll.can_scroll()) {
    draw_scrollbar(ctx, list_viewport, state.model_menu_scroll, widget_id("chat.model_pop.scroll"));
  }

  y = list_viewport.bottom() + 12.0F;
  draw_text(ctx.dl, ctx.atlas, box.x + 12.0F, y, "Reasoning effort", type::meta, th.muted, FontStyle::semibold);
  y += 18.0F;

  static constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Med", "High", "XHigh"};
  draw_segmented_control(
      ctx,
      Rect{box.x + 10.0F, y, box.w - 20.0F, 26.0F},
      kEffortLabels,
      effort_to_idx(active_spec.effort),
      [apply_model_effort, model = active_spec.model](int idx) {
        const ReasoningEffort eff = idx_to_effort(idx);
        apply_model_effort(model, eff, std::format("Effort: {}", effort_short_label(eff)));
      },
      type::meta,
      widget_id("chat.composer.effort"));

  const Rect foot{box.x + 6.0F, box.y + box.h - kFooterH + 2.0F, box.w - 12.0F, kFooterH - 8.0F};
  const bool fhov = interactive && ctx.is_hovered(foot);
  const float fhov_t = ctx.smooth(widget_id("chat.model_pop.foot"), fhov ? 1.0F : 0.0F, 22.0F);
  if (fhov_t > 0.005F) {
    ctx.dl.rect(foot, row_r, th.hover.with_alpha(fhov_t));
  }
  ctx.dl.icon(IconKind::sliders, foot.x + 11.0F, foot.center_y(), 12.5F, lerp_color(th.muted, th.accent, fhov_t));
  draw_text_centered_y(ctx.dl,
                       ctx.atlas,
                       foot.x + 25.0F,
                       foot.y,
                       foot.h,
                       "Model Defaults & Budget…",
                       type::label,
                       lerp_color(th.subtext, th.accent, fhov_t),
                       FontStyle::medium);
  if (interactive) {
    ctx.add_hit(
        foot,
        [&state, open_settings = cbs.on_open_model_settings]() {
          state.model_menu_open = false;
          if (open_settings) {
            open_settings("default_model");
          }
        },
        CursorKind::pointer);
  }

  ctx.dl.set_opacity(prev_op);
}

}  // namespace orangutan::vkui
