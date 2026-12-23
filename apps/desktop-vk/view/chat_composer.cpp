#include "view/chat_composer.hpp"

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

constexpr std::uint64_t kQuickPromptOpenId = widget_id("chat.quick_prompt.open");
constexpr std::uint64_t kModelMenuOpenId = widget_id("chat.model_menu.open");
constexpr float kComposerToolbarH = 38.0F;
constexpr float kComposerCardRadius = 16.0F;

[[nodiscard]] std::string_view terse_action_verb(std::string_view action_name) noexcept {
  if (action_name == "FileWrite") {
    return "Write";
  }
  if (action_name == "FileEdit") {
    return "Edit";
  }
  if (action_name == "FileDelete") {
    return "Delete";
  }
  if (action_name == "ShellExec") {
    return "Run";
  }
  return action_name.empty() ? std::string_view{"Action"} : action_name;
}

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

struct ActiveModelSpec {
  std::string model{};
  ReasoningEffort effort{ReasoningEffort::high};
  std::optional<CompanionId> dm_companion{};
};

[[nodiscard]] ActiveModelSpec resolve_active_model_spec(const AgentSnapshot& snap) {
  ActiveModelSpec out{
      .model = snap.settings.model_name,
      .effort = snap.settings.reasoning_effort,
      .dm_companion = std::nullopt,
  };
  for (const auto& c : snap.conversations) {
    if (c.id == snap.active_conversation_id) {
      if (c.kind == ConversationKind::employee_dm && c.avatar_companion.has_value()) {
        out.dm_companion = *c.avatar_companion;
        for (const auto& a : snap.agents) {
          if (a.id == *c.avatar_companion) {
            if (!a.assigned_model.empty()) {
              out.model = a.assigned_model;
            }
            out.effort = a.reasoning_effort;
            break;
          }
        }
      }
      break;
    }
  }
  return out;
}

[[nodiscard]] std::uint64_t latest_ctx_used_tokens(const AgentSnapshot& snap) noexcept {
  for (const auto& m : std::views::reverse(snap.messages)) {
    if (m.kind == ChatItemKind::message && m.ctx_used_tokens > 0U) {
      return m.ctx_used_tokens;
    }
  }
  for (const auto& m : std::views::reverse(snap.messages)) {
    if (m.ctx_used_tokens > 0U) {
      return m.ctx_used_tokens;
    }
  }
  return 0U;
}

[[nodiscard]] std::string_view file_basename(std::string_view rel_path) noexcept {
  const std::size_t pos = rel_path.find_last_of('/');
  return (pos == std::string_view::npos) ? rel_path : rel_path.substr(pos + 1U);
}

[[nodiscard]] std::vector<std::string_view> split_preview_lines(std::string_view text, std::size_t max_lines = 6U) {
  std::vector<std::string_view> out;
  std::size_t pos = 0U;
  while (pos <= text.size() && out.size() < max_lines) {
    const std::size_t nl = text.find('\n', pos);
    const std::string_view ln = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    out.push_back(ln);
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }
  return out;
}

[[nodiscard]] const PendingApprovalView* active_approval_for_chat(const AgentSnapshot& snap) noexcept {
  for (const auto& a : snap.pending_approvals) {
    if (a.conversation_id.empty() || a.conversation_id == snap.active_conversation_id) {
      return &a;
    }
  }
  if (snap.pending_approval.has_value() &&
      (snap.pending_approval->conversation_id.empty() ||
       snap.pending_approval->conversation_id == snap.active_conversation_id)) {
    return &*snap.pending_approval;
  }
  return nullptr;
}

[[nodiscard]] float measure_approval_banner_h(const PendingApprovalView& appr, bool expanded) noexcept {
  constexpr float kBaseH = 48.0F;
  if (!expanded || appr.input_preview.empty()) {
    return kBaseH;
  }
  const auto lines = split_preview_lines(appr.input_preview, 6U);
  return kBaseH + 14.0F + static_cast<float>(lines.size()) * 15.0F;
}

void draw_approval_banner(UiCtx& ctx,
                          IntentQueue& intents,
                          const AgentSnapshot& snap,
                          const PendingApprovalView& appr,
                          ChatViewState& state,
                          const ChatCallbacks& cbs,
                          Rect r) {
  const Theme& th = ctx.theme;
  // Borderless warm tonal approval surface
  ctx.dl.rect(r, 11.0F, th.amber_soft, th.amber.with_alpha(th.dark ? 0.28F : 0.22F), 1.0F);

  constexpr float kHdrH = 48.0F;
  const Rect hdr{r.x, r.y, r.w, std::min(kHdrH, r.h)};
  const MascotAppearance req_app = appr.requester_appearance.value_or(MascotAppearance::from_legacy(appr.requester));
  const float bounce = state.pet_bounces[companion_slot(req_app.shape)];
  draw_avatar_mascot(ctx,
                     hdr.x + 21.0F,
                     hdr.center_y(),
                     22.0F,
                     req_app,
                     CompanionMood::guarding,
                     cbs.animate_companions,
                     bounce,
                     false);

  constexpr float kBtnH = 26.0F;
  constexpr float kApproveW = 74.0F;
  constexpr float kDenyW = 54.0F;
  const float btn_y = hdr.center_y() - kBtnH * 0.5F;
  const float approve_x = hdr.x + hdr.w - 10.0F - kApproveW;
  const float deny_x = approve_x - 6.0F - kDenyW;

  float right_limit = deny_x - 8.0F;
  if (!appr.input_preview.empty()) {
    const std::string_view det_lbl = state.approval_preview_expanded ? "Hide" : "Details";
    const float det_w = std::ceil(ctx.atlas.measure_text(det_lbl, type::meta, FontStyle::medium) + 14.0F);
    const Rect det_btn{right_limit - det_w, hdr.center_y() - 11.0F, det_w, 22.0F};
    const bool dhov = ctx.is_hovered(det_btn);
    ctx.dl.pill(det_btn, dhov ? th.surface : th.surface.with_alpha(0.62F));
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   det_btn.x + 7.0F,
                                   det_btn.y,
                                   det_btn.h,
                                   det_lbl,
                                   type::meta,
                                   th.text,
                                   FontStyle::medium);
    ctx.add_hit(det_btn, [&state]() { state.approval_preview_expanded = !state.approval_preview_expanded; }, CursorKind::pointer);
    right_limit = det_btn.x - 6.0F;
  }
  if (snap.pending_approvals.size() > 1U) {
    const std::string more_lbl = std::format("+{} more", snap.pending_approvals.size() - 1U);
    const float mw = std::ceil(ctx.atlas.measure_text(more_lbl, type::meta, FontStyle::semibold) + 12.0F);
    if (right_limit - mw > hdr.x + 120.0F) {
      draw_badge(ctx, right_limit - mw, hdr.center_y() - 9.5F, more_lbl, th.surface, th.amber, type::meta);
      right_limit -= mw + 6.0F;
    }
  }

  const float tx = hdr.x + 38.0F;
  const float max_right_x = right_limit - 4.0F;
  const FontMetrics fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
  const float baseline_y = hdr.y + fm.baseline_offset_for_center(hdr.h);

  float cx = tx;
  const std::string_view guard_name =
      !appr.requester_name.empty() ? std::string_view{appr.requester_name} : companion_profile(appr.requester).name;
  const float guard_w = ctx.atlas.measure_text(guard_name, type::ui, FontStyle::semibold);
  if (cx < max_right_x) {
    ctx.atlas.draw_text_baseline(ctx.dl,
                                 cx,
                                 baseline_y,
                                 guard_name,
                                 type::ui,
                                 th.text,
                                 FontStyle::semibold,
                                 std::max(0.0F, max_right_x - cx),
                                 true);
    cx += guard_w;
  }

  const std::string_view sep = " · ";
  const float sep_w = ctx.atlas.measure_text(sep, type::ui, FontStyle::regular);
  if (cx + sep_w < max_right_x) {
    ctx.atlas.draw_text_baseline(ctx.dl, cx, baseline_y, sep, type::ui, th.subtext, FontStyle::regular);
    cx += sep_w;
  }

  const std::string_view verb = terse_action_verb(appr.action_name);
  const float verb_w = ctx.atlas.measure_text(verb, type::ui, FontStyle::medium);
  if (cx < max_right_x) {
    ctx.atlas.draw_text_baseline(ctx.dl,
                                 cx,
                                 baseline_y,
                                 verb,
                                 type::ui,
                                 th.amber,
                                 FontStyle::medium,
                                 std::max(0.0F, max_right_x - cx),
                                 true);
    cx += verb_w + 6.0F;
  }

  if (!appr.target.empty() && cx + 20.0F < max_right_x) {
    ctx.atlas.draw_text_baseline(ctx.dl,
                                 cx,
                                 baseline_y,
                                 appr.target,
                                 type::code,
                                 th.text,
                                 FontStyle::mono,
                                 max_right_x - cx,
                                 true);
  }

  if (!appr.reason.empty()) {
    const Rect tip_zone{hdr.x + 8.0F, hdr.y + 4.0F, std::max(24.0F, right_limit - hdr.x - 10.0F), hdr.h - 8.0F};
    if (ctx.is_hovered(tip_zone)) {
      ctx.set_tooltip(tip_zone, appr.reason);
    }
  }

  draw_button(ctx, Rect{deny_x, btn_y, kDenyW, kBtnH}, "Deny", ButtonVariant::secondary, [&intents, id = appr.id, target = appr.target]() {
    intents.push(ResolveApprovalIntent{.approval_id = id, .approve = false, .target = target});
  });

  draw_button(ctx,
              Rect{approve_x, btn_y, kApproveW, kBtnH},
              "Approve",
              ButtonVariant::primary,
              [&intents, id = appr.id, target = appr.target]() {
                intents.push(ResolveApprovalIntent{.approval_id = id, .approve = true, .target = target});
              });

  // Expandable redacted command / diff preview box
  if (state.approval_preview_expanded && !appr.input_preview.empty() && r.h > kHdrH + 10.0F) {
    const Rect box{r.x + 10.0F, r.y + kHdrH, std::max(40.0F, r.w - 20.0F), r.h - kHdrH - 8.0F};
    ctx.dl.rect(box, 7.0F, th.surface);
    const auto lines = split_preview_lines(appr.input_preview, 6U);
    float ly = box.y + 4.0F;
    for (const std::string_view ln : lines) {
      Color lc = th.subtext;
      if (ln.starts_with("+ ")) {
        ctx.dl.rect(Rect{box.x + 2.0F, ly, box.w - 4.0F, 15.0F}, 3.0F, th.green_soft.with_alpha(0.65F));
        lc = th.green;
      } else if (ln.starts_with("- ")) {
        ctx.dl.rect(Rect{box.x + 2.0F, ly, box.w - 4.0F, 15.0F}, 3.0F, th.red_soft.with_alpha(0.65F));
        lc = th.red;
      }
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     box.x + 8.0F,
                                     ly,
                                     15.0F,
                                     ln,
                                     11.0F,
                                     lc,
                                     FontStyle::mono,
                                     std::max(32.0F, box.w - 16.0F),
                                     true);
      ly += 15.0F;
    }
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
  if (interactive) {
    ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h},
                [&state]() { state.quick_prompt_menu_open = false; },
                CursorKind::arrow);
  }

  const std::string file_filter = trim_copy(state.attach_search_editor.text());
  std::vector<const WorkspaceFileEntry*> attachable;
  attachable.reserve(12U);
  for (const auto& entry : snap.workspace_files) {
    if (entry.is_dir) {
      continue;
    }
    if (!file_filter.empty() && !icontains(entry.rel_path, file_filter) && !icontains(entry.name, file_filter)) {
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
  draw_segmented_control(ctx,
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
      ctx.atlas.draw_text_centered_y(ctx.dl,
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
    ctx.atlas.draw_text_centered_y(
        ctx.dl, box.x + 14.0F, y, kRowH, "No workspace files indexed", type::label, th.muted, FontStyle::regular);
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
      ctx.atlas.draw_text_centered_y(ctx.dl,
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
  if (interactive) {
    ctx.add_hit(Rect{0.0F, 0.0F, ctx.logical_w, ctx.logical_h},
                [&state]() { state.model_menu_open = false; },
                CursorKind::arrow);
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
  constexpr float kEffortBlockH = 62.0F;
  constexpr float kFooterH = 36.0F;
  const float pop_w = std::min(kPopW, std::max(216.0F, area.w - 24.0F));
  const float list_h = std::min(180.0F, static_cast<float>(models.size()) * kRowH);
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
  ctx.atlas.draw_text(ctx.dl, box.x + 12.0F, y, model_hdr, type::meta, th.muted, FontStyle::semibold);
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

  const float row_r = concentric_radius(kPopR, 6.0F);
  for (std::size_t i = 0U; i < models.size() && y + kRowH <= box.y + 27.0F + list_h + 1.0F; ++i) {
    const std::string& m = models[i];
    const Rect row{box.x + 6.0F, y, box.w - 12.0F, kRowH};
    const bool active = (m == active_spec.model);
    const bool hov = interactive && ctx.is_hovered(row);
    const float hov_t = ctx.smooth(widget_id("chat.model_pop.row", i), (!active && hov) ? 1.0F : 0.0F, 22.0F);
    if (active) {
      ctx.dl.rect(row, row_r, th.accent_soft);
    } else if (hov_t > 0.005F) {
      ctx.dl.rect(row, row_r, th.hover.with_alpha(hov_t));
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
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
    y += kRowH;
  }

  y += 12.0F;
  ctx.atlas.draw_text(ctx.dl, box.x + 12.0F, y, "Reasoning effort", type::meta, th.muted, FontStyle::semibold);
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
  ctx.atlas.draw_text_centered_y(ctx.dl,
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

}  // namespace

ChatBottomLayout measure_chat_bottom_stack(UiCtx& ctx,
                                           const AgentSnapshot& snap,
                                           const ChatViewState& state,
                                           Rect area,
                                           float col_x,
                                           float col_max_w) {
  ChatBottomLayout out{};
  const bool composer_focused = (ctx.active_focus_id == kChatComposerFocusId);
  const ActiveModelSpec active_spec = resolve_active_model_spec(snap);
  const std::uint64_t ctx_used = latest_ctx_used_tokens(snap);
  const std::uint64_t ctx_budget = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
  out.show_model_chip = col_max_w >= 260.0F;
  // The context meter only earns its space once the session is at least half full.
  out.show_ctx_ring = col_max_w >= 340.0F && ctx_used * 2U >= ctx_budget;
  out.model_chip_text = compact_model_label(active_spec.model);

  out.editor_left_pad = 14.0F;
  out.editor_w = std::max(80.0F, col_max_w - out.editor_left_pad * 2.0F);

  const bool has_ime = composer_focused && state.composer.has_composition();
  const float wrap_w = std::max(40.0F, out.editor_w - 4.0F);
  const float dpr = ctx.atlas.dpr();
  const auto* cached_lines = state.composer.cached_wrap(has_ime, wrap_w, type::body, dpr);
  if (cached_lines == nullptr) {
    const std::string ime_display = has_ime ? state.composer.display_text() : std::string{};
    const std::string_view composer_display = has_ime ? std::string_view{ime_display} : state.composer.text();
    auto wrapped = ctx.atlas.wrap_text(composer_display, type::body, wrap_w, FontStyle::regular);
    std::vector<TextEditor::CachedWrappedLine> cached;
    cached.reserve(wrapped.size());
    for (auto& ln : wrapped) {
      cached.push_back(TextEditor::CachedWrappedLine{
          .text = std::move(ln.text),
          .byte_start = ln.byte_start,
          .byte_end = ln.byte_end,
          .width = ln.width,
      });
    }
    cached_lines = &state.composer.store_wrap_cache(has_ime, wrap_w, type::body, dpr, std::move(cached));
  }
  out.clamped_lines = std::clamp<std::size_t>(cached_lines->size(), 1U, 5U);
  const float composer_line_h = ctx.atlas.line_height(type::body, FontStyle::regular);
  out.editor_h = std::max(32.0F, static_cast<float>(out.clamped_lines) * composer_line_h + 8.0F);

  out.has_quote_reply = !state.replying_to_text.empty();
  out.quote_bar_h = out.has_quote_reply ? 36.0F : 0.0F;
  out.has_attachments = !state.attached_files.empty();
  out.attachments_bar_h = out.has_attachments ? 28.0F : 0.0F;

  constexpr float kCardTopPad = 10.0F;
  constexpr float kCardBottomPad = 4.0F;
  const float composer_h =
      kCardTopPad + out.attachments_bar_h + out.quote_bar_h + out.editor_h + kComposerToolbarH + kCardBottomPad;

  constexpr float kBottomPad = 14.0F;
  out.composer_rect = Rect{col_x, area.y + area.h - kBottomPad - composer_h, col_max_w, composer_h};
  out.bottom_stack_top = out.composer_rect.y;

  if (!snap.queued_prompts.empty()) {
    constexpr float kQueuedBarH = 30.0F;
    out.queued_bar_rect = Rect{col_x, out.bottom_stack_top - 6.0F - kQueuedBarH, col_max_w, kQueuedBarH};
    out.bottom_stack_top = out.queued_bar_rect->y;
  }

  if (const PendingApprovalView* appr = active_approval_for_chat(snap); appr != nullptr) {
    const float appr_h = measure_approval_banner_h(*appr, state.approval_preview_expanded);
    out.approval_rect = Rect{col_x, out.bottom_stack_top - 8.0F - appr_h, col_max_w, appr_h};
    out.bottom_stack_top = out.approval_rect->y;
  }

  out.show_waiting_pill = (active_approval_for_chat(snap) == nullptr) && (snap.busy || !snap.waiting_agent_banner.empty());
  return out;
}

void render_chat_bottom_chrome(UiCtx& ctx,
                               IntentQueue& intents,
                               const AgentSnapshot& snap,
                               ChatViewState& state,
                               const ChatCallbacks& cbs,
                               Rect area,
                               float col_x,
                               float col_max_w,
                               std::string_view active_title,
                               const ChatBottomLayout& layout) {
  const Theme& th = ctx.theme;
  const bool composer_focused = (ctx.active_focus_id == kChatComposerFocusId);

  // 1. Floating Waiting / Busy Pill & Scroll-to-Bottom FAB
  if (layout.show_waiting_pill) {
    const std::string text = snap.busy ? snap.status_line : snap.waiting_agent_banner;
    const float tw = ctx.atlas.measure_text(text, type::label, FontStyle::medium);
    const float wp_w = std::min(col_max_w - 60.0F, tw + 42.0F);
    const Rect wp{area.x + (area.w - wp_w) * 0.5F, layout.bottom_stack_top - 42.0F, wp_w, 32.0F};
    const float hov = ctx.smooth(widget_id("chat.waiting.pill"), ctx.is_hovered(wp) ? 1.0F : 0.0F, 18.0F);
    draw_elevated_surface(ctx, wp, 16.0F, ElevationTier::popover, lerp_color(th.raised, th.hover, hov));

    if (snap.busy) {
      const float spin = std::fmod(ctx.time_sec * 0.85F, 1.0F);
      ctx.dl.progress_ring(wp.x + 17.0F,
                           wp.center_y(),
                           6.0F,
                           0.25F + 0.55F * std::abs(std::sin(spin * 3.14159F)),
                           1.8F,
                           th.fill(1.6F),
                           th.accent);
    } else {
      ctx.dl.icon(IconKind::arrow_down, wp.x + 17.0F, wp.center_y(), 12.5F, th.subtext);
    }
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   wp.x + 30.0F,
                                   wp.y,
                                   wp.h,
                                   text,
                                   type::label,
                                   th.text,
                                   FontStyle::medium,
                                   wp.w - 42.0F,
                                   true);
    ctx.add_hit(wp, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
  }

  if (!state.scroll.pinned_to_bottom && !state.scroll.is_at_bottom(12.0F)) {
    const bool any_streaming = snap.busy || std::ranges::any_of(snap.messages, [](const ChatMessage& m) {
                                 return m.streaming;
                               });
    if (any_streaming) {
      constexpr std::string_view kNewLabel = "New content";
      const float lw = ctx.atlas.measure_text(kNewLabel, type::meta, FontStyle::semibold);
      const float pill_w = lw + 34.0F;
      const float pill_h = 30.0F;
      const float pill_x = std::min(area.x + area.w - pill_w - 16.0F, col_x + col_max_w - pill_w);
      const float pill_y = layout.bottom_stack_top - pill_h - 10.0F;
      const Rect pill{pill_x, pill_y, pill_w, pill_h};
      const bool hov = ctx.is_hovered(pill);
      const float hov_t = ctx.smooth(widget_id("chat.scroll_fab"), hov ? 1.0F : 0.0F, 18.0F);
      draw_elevated_surface(ctx,
                            pill,
                            pill_h * 0.5F,
                            ElevationTier::popover,
                            lerp_color(th.accent, th.accent_hover, hov_t),
                            Color{0.0F, 0.0F, 0.0F, 0.0F});
      ctx.dl.icon(IconKind::arrow_down, pill.x + 14.0F, pill.center_y(), 12.5F, th.on_accent);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, pill.x + 24.0F, pill.y, pill.h, kNewLabel, type::meta, th.on_accent, FontStyle::semibold);
      ctx.add_hit(pill, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
    } else {
      const float fab_size = 34.0F;
      const float fab_x = std::min(area.x + area.w - fab_size - 16.0F, col_x + col_max_w - fab_size);
      const float fab_y = layout.bottom_stack_top - fab_size - 10.0F;
      const Rect fab{fab_x, fab_y, fab_size, fab_size};
      const bool hov = ctx.is_hovered(fab);
      const float fab_hov = ctx.smooth(widget_id("chat.scroll_fab"), hov ? 1.0F : 0.0F, 18.0F);
      draw_elevated_surface(ctx, fab, fab_size * 0.5F, ElevationTier::popover, lerp_color(th.raised, th.hover, fab_hov));
      ctx.dl.icon(IconKind::arrow_down, fab.center_x(), fab.center_y(), 14.0F, th.text);
      if (hov) {
        ctx.set_tooltip(fab, "Jump to latest");
      }
      ctx.add_hit(fab, [&state]() { state.scroll.scroll_to_bottom(false); }, CursorKind::pointer);
    }
  }

  // 2. Interactive Permission Approval Banner (when pending for active conversation)
  if (layout.approval_rect.has_value()) {
    if (const PendingApprovalView* appr = active_approval_for_chat(snap); appr != nullptr) {
      draw_approval_banner(ctx, intents, snap, *appr, state, cbs, *layout.approval_rect);
    }
  }

  // 2.5. Queued Follow-Up Prompt Strip (when prompts are queued behind an active turn)
  if (layout.queued_bar_rect.has_value() && !snap.queued_prompts.empty()) {
    const Rect qstrip = *layout.queued_bar_rect;
    float qx = qstrip.x + 2.0F;
    const std::string hdr_lbl = std::format("Queued ({})", snap.queued_prompts.size());
    const float hw = ctx.atlas.measure_text(hdr_lbl, type::meta, FontStyle::semibold);
    ctx.atlas.draw_text_centered_y(ctx.dl, qx, qstrip.y, qstrip.h, hdr_lbl, type::meta, th.muted, FontStyle::semibold);
    qx += hw + 8.0F;

    for (std::size_t qi = 0U; qi < snap.queued_prompts.size(); ++qi) {
      const std::string& qp = snap.queued_prompts[qi];
      const float max_pw = std::min(190.0F, qstrip.right() - qx);
      if (max_pw < 56.0F) {
        break;
      }
      const float tw = std::min(max_pw - 28.0F, ctx.atlas.measure_text(qp, type::meta, FontStyle::regular));
      const float pw = std::ceil(tw + 28.0F);
      const Rect pill{qx, qstrip.y + 3.0F, pw, 24.0F};
      ctx.dl.pill(pill, th.panel, th.line_soft, 1.0F);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, pill.x + 9.0F, pill.y, pill.h, qp, type::meta, th.text, FontStyle::regular, tw + 2.0F, true);
      draw_icon_button(
          ctx,
          Rect{pill.right() - 19.0F, pill.center_y() - 8.0F, 16.0F, 16.0F},
          IconKind::close,
          [&intents, qi]() { intents.push(CancelQueuedPromptIntent{.index = qi}); },
          "Remove queued message",
          false,
          8.5F,
          8.0F,
          widget_id("chat.queued.rm", qi));
      qx += pw + 6.0F;
    }
  }

  // 3. Grove + Eta Elevated 2-Row Card Composer
  const Rect composer_rect = layout.composer_rect;
  const float comp_focus_t = ctx.smooth(widget_id("chat.composer.focus"), composer_focused ? 1.0F : 0.0F, 20.0F);
  const float comp_hov_t =
      ctx.smooth(widget_id("chat.composer.hov"), ctx.is_hovered(composer_rect) ? 1.0F : 0.0F, 18.0F);
  const Color card_bg = th.dark ? th.panel : th.surface;
  const Color rest_border = lerp_color(th.line, th.line_strong, comp_hov_t);
  const Color active_border = lerp_color(rest_border, th.text.with_alpha(th.dark ? 0.34F : 0.30F), comp_focus_t);
  if (!th.dark) {
    ctx.dl.shadow(composer_rect,
                  kComposerCardRadius,
                  12.0F,
                  3.0F,
                  th.shadow.with_alpha(0.05F + 0.03F * comp_focus_t));
  }
  ctx.dl.rect(composer_rect, kComposerCardRadius, card_bg, active_border, comp_focus_t > 0.1F ? 1.25F : 1.0F);

  float row_top = composer_rect.y + 10.0F;
  if (layout.has_attachments) {
    float ax = composer_rect.x + 14.0F;
    const float max_ax = composer_rect.x + composer_rect.w - 14.0F;
    for (std::size_t ai = 0U; ai < state.attached_files.size(); ++ai) {
      const std::string& rel = state.attached_files[ai];
      const std::string_view name = file_basename(rel);
      const float nw = std::min(156.0F, ctx.atlas.measure_text(name, type::meta, FontStyle::medium));
      const float pill_w = 22.0F + nw + 22.0F;
      if (ax + pill_w > max_ax) {
        break;
      }
      const Rect pill{ax, row_top, pill_w, 22.0F};
      ctx.dl.pill(pill, th.panel, th.line_soft, 1.0F);
      ctx.dl.icon(IconKind::file_code, pill.x + 11.0F, pill.center_y(), 11.0F, th.subtext);
      ctx.atlas.draw_text_centered_y(
          ctx.dl, pill.x + 21.0F, pill.y, pill.h, name, type::meta, th.text, FontStyle::medium, nw + 2.0F, true);
      draw_icon_button(
          ctx,
          Rect{pill.x + pill.w - 19.0F, pill.center_y() - 8.0F, 16.0F, 16.0F},
          IconKind::close,
          [&state, rel]() { std::erase(state.attached_files, rel); },
          std::format("Remove {}", rel),
          false,
          8.5F,
          8.0F,
          widget_id("chat.attach.rm", ai));
      ax += pill_w + 6.0F;
    }
    row_top += layout.attachments_bar_h;
  }
  if (layout.has_quote_reply) {
    const Rect qbar{composer_rect.x + 12.0F, row_top, composer_rect.w - 24.0F, 30.0F};
    ctx.dl.rect(qbar, 8.0F, th.fill(0.95F));
    ctx.dl.icon(IconKind::reply, qbar.x + 14.0F, qbar.center_y(), 11.5F, th.subtext);

    const std::string prefix = std::format("Replying to {}: ", state.replying_to_sender);
    const float pw = ctx.atlas.measure_text(prefix, type::label, FontStyle::semibold);
    const float qx = qbar.x + 25.0F;
    const float max_qw = std::max(40.0F, qbar.w - 54.0F);
    ctx.atlas.draw_text_centered_y(
        ctx.dl, qx, qbar.y, qbar.h, prefix, type::label, th.text, FontStyle::semibold, max_qw, true);
    if (pw < max_qw) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     qx + pw,
                                     qbar.y,
                                     qbar.h,
                                     state.replying_to_text,
                                     type::label,
                                     th.muted,
                                     FontStyle::regular,
                                     max_qw - pw,
                                     true);
    }
    draw_icon_button(
        ctx,
        Rect{qbar.x + qbar.w - 24.0F, qbar.center_y() - 9.0F, 18.0F, 18.0F},
        IconKind::close,
        [&state]() {
          state.replying_to_sender.clear();
          state.replying_to_text.clear();
        },
        "Cancel reply",
        false,
        10.5F,
        9.0F);
    row_top += layout.quote_bar_h;
  }

  // Row 1: Full-width spacious multi-line writing area
  const Rect editor_rect{composer_rect.x + layout.editor_left_pad, row_top, layout.editor_w, layout.editor_h};
  const std::string placeholder = std::format("Message {}…", active_title);
  draw_text_box(
      ctx,
      editor_rect,
      state.composer,
      kChatComposerFocusId,
      placeholder,
      composer_focused,
      [on_focus = cbs.on_set_focus]() {
        if (on_focus) {
          on_focus(kChatComposerFocusId);
        }
      },
      type::body,
      true);

  // Row 2: Integrated bottom toolbar (left: circular +, model selector pill, ctx ring; right: shortcut hint, send/stop)
  const float toolbar_cy = composer_rect.bottom() - 4.0F - kComposerToolbarH * 0.5F;
  const Rect plus_btn{composer_rect.x + 10.0F, toolbar_cy - 14.0F, 28.0F, 28.0F};
  {
    const bool phov = ctx.is_hovered(plus_btn);
    const float phov_t =
        ctx.smooth(widget_id("chat.comp.plus"), (phov || state.quick_prompt_menu_open) ? 1.0F : 0.0F, 20.0F);
    ctx.dl.rect(plus_btn,
                14.0F,
                state.quick_prompt_menu_open ? th.accent_soft : lerp_color(card_bg, th.hover, phov_t),
                lerp_color(th.line, th.line_strong, phov_t),
                1.0F);
    ctx.dl.icon(IconKind::plus,
                plus_btn.center_x(),
                plus_btn.center_y(),
                13.5F,
                lerp_color(th.subtext, th.text, phov_t));
    if (phov && !state.quick_prompt_menu_open) {
      ctx.set_tooltip(plus_btn, "Prompts & attach file");
    }
    ctx.add_hit(
        plus_btn,
        [&state]() {
          state.quick_prompt_menu_open = !state.quick_prompt_menu_open;
          if (state.quick_prompt_menu_open) {
            state.model_menu_open = false;
          }
        },
        CursorKind::pointer);
  }

  const ActiveModelSpec active_spec = resolve_active_model_spec(snap);
  const Rect send_btn{composer_rect.right() - 10.0F - 30.0F, toolbar_cy - 15.0F, 30.0F, 30.0F};
  Rect model_chip_rect{};
  float left_tool_x = plus_btn.right() + 8.0F;

  const float chip_vis_t = ctx.smooth(widget_id("chat.composer.chip_vis"), layout.show_model_chip ? 1.0F : 0.0F, 20.0F);
  const float ring_vis_t = ctx.smooth(
      widget_id("chat.composer.ring_vis"), (layout.show_model_chip && layout.show_ctx_ring) ? 1.0F : 0.0F, 20.0F);
  if (chip_vis_t > 0.02F) {
    const float prev_op = ctx.dl.opacity();
    if (chip_vis_t < 0.995F) {
      ctx.dl.set_opacity(prev_op * chip_vis_t);
    }
    const float sep_x = std::floor(left_tool_x) + 0.5F;
    ctx.dl.line(sep_x, toolbar_cy - 7.0F, sep_x, toolbar_cy + 7.0F, 1.0F, th.line_soft);
    left_tool_x += 9.0F;

    const std::string chip_label =
        composer_rect.w >= 440.0F
            ? std::format("{} · {}", layout.model_chip_text, effort_short_label(active_spec.effort))
            : layout.model_chip_text;
    const float comp_chip_w = std::min(196.0F, ctx.atlas.measure_text(chip_label, type::meta, FontStyle::medium) + 28.0F);
    const Rect chip{left_tool_x, toolbar_cy - 13.0F, comp_chip_w, 26.0F};
    model_chip_rect = chip;
    const bool chip_hov = layout.show_model_chip && ctx.is_hovered(chip);
    const float chip_t =
        ctx.smooth(widget_id("chat.composer.model_chip"), (chip_hov || state.model_menu_open) ? 1.0F : 0.0F, 18.0F);
    const Color chip_bg = state.model_menu_open ? th.accent_soft : lerp_color(card_bg, th.hover, chip_t);
    const Color chip_border = lerp_color(th.line, th.line_strong, chip_t);
    ctx.dl.pill(chip, chip_bg, chip_border, 1.0F);
    ctx.atlas.draw_text_centered_y(ctx.dl,
                                   chip.x + 10.0F,
                                   chip.y,
                                   chip.h,
                                   chip_label,
                                   type::meta,
                                   lerp_color(th.subtext, th.text, chip_t),
                                   FontStyle::medium,
                                   std::max(24.0F, chip.w - 24.0F),
                                   true);
    ctx.dl.icon(IconKind::chevron_down,
                chip.right() - 10.0F,
                chip.center_y(),
                9.0F,
                lerp_color(th.muted, th.text, chip_t));
    if (chip_hov && !state.model_menu_open) {
      ctx.set_tooltip(chip,
                      std::format("{} · {} effort (click to switch)",
                                  active_spec.model,
                                  effort_short_label(active_spec.effort)));
    }
    if (layout.show_model_chip) {
      ctx.add_hit(
          chip,
          [&state]() {
            state.model_menu_open = !state.model_menu_open;
            if (state.model_menu_open) {
              state.quick_prompt_menu_open = false;
            }
          },
          CursorKind::pointer);
    }
    ctx.dl.set_opacity(prev_op);
    left_tool_x = chip.right() + 8.0F;

    if (ring_vis_t > 0.02F) {
      const float prev_ring_op = ctx.dl.opacity();
      if (ring_vis_t < 0.995F) {
        ctx.dl.set_opacity(prev_ring_op * ring_vis_t);
      }
      const std::uint64_t ctx_used = latest_ctx_used_tokens(snap);
      const std::uint64_t ctx_budget = snap.settings.context_budget > 0U ? snap.settings.context_budget : 200000U;
      const float ctx_ratio = std::clamp(
          static_cast<float>(static_cast<double>(ctx_used) / static_cast<double>(ctx_budget)), 0.0F, 1.0F);
      const Rect ring_r{left_tool_x, toolbar_cy - 10.0F, 20.0F, 20.0F};
      const bool ring_hov = layout.show_ctx_ring && ctx.is_hovered(ring_r);
      const Color ring_fg = (ctx_ratio > 0.90F) ? th.red : ((ctx_ratio > 0.70F) ? th.amber : th.blue);
      if (ring_hov) {
        ctx.dl.circle(ring_r.center_x(), ring_r.center_y(), 10.0F, th.hover);
      }
      ctx.dl.progress_ring(ring_r.center_x(),
                           ring_r.center_y(),
                           6.5F,
                           std::max(ctx_used > 0U ? 0.04F : 0.0F, ctx_ratio),
                           2.0F,
                           th.fill(1.8F),
                           ring_fg);
      if (ring_hov) {
        ctx.set_tooltip(ring_r,
                        std::format("{} / {} tokens ({:.0f}%)",
                                    format_tokens_compact(ctx_used),
                                    format_tokens_compact(ctx_budget),
                                    static_cast<double>(ctx_ratio) * 100.0));
      }
      ctx.dl.set_opacity(prev_ring_op);
      if (layout.show_ctx_ring) {
        ctx.add_hit(
            ring_r,
            [open_settings = cbs.on_open_model_settings]() {
              if (open_settings) {
                open_settings("context_budget");
              }
            },
            CursorKind::pointer);
      }
      left_tool_x = ring_r.right() + 6.0F;
    }
  }

  // Quiet right-side shortcut hint before Send button (when room permits)
  if (!snap.busy && composer_rect.w >= 430.0F) {
    const std::string_view hint = (cbs.send_key == SendKey::ctrl_enter) ? "Ctrl+Enter ↵" : "Enter ↵";
    const float hw = ctx.atlas.measure_text(hint, 10.5F, FontStyle::regular);
    if (send_btn.x - 10.0F - hw > left_tool_x + 10.0F) {
      ctx.atlas.draw_text_centered_y(ctx.dl,
                                     send_btn.x - 10.0F - hw,
                                     toolbar_cy - 10.0F,
                                     20.0F,
                                     hint,
                                     10.5F,
                                     th.muted.with_alpha(0.75F),
                                     FontStyle::regular);
    }
  }

  // Circular monochrome Send (↑) or Stop (■) + optional Queue button while busy
  const bool has_text = !trim_copy(state.composer.text()).empty();
  if (snap.busy) {
    if (has_text) {
      const Rect queue_btn{send_btn.x - 36.0F, send_btn.y, 30.0F, 30.0F};
      const bool qhov = ctx.is_hovered(queue_btn);
      const float qhov_t = ctx.smooth(widget_id("chat.queue.hov"), qhov ? 1.0F : 0.0F, 20.0F);
      ctx.dl.circle(queue_btn.center_x(), queue_btn.center_y(), 15.0F, lerp_color(th.accent, th.accent_hover, qhov_t));
      ctx.dl.icon(IconKind::send, queue_btn.center_x(), queue_btn.center_y(), 13.0F, th.on_accent);
      if (qhov) {
        ctx.set_tooltip(queue_btn, "Queue follow-up message (Enter)");
      }
      ctx.add_hit(
          queue_btn,
          [&intents, &state]() {
            if (auto intent = take_chat_composer_submission(state, false)) {
              intents.push(std::move(*intent));
            }
          },
          CursorKind::pointer);
    }
    const bool hov = ctx.is_hovered(send_btn);
    const bool prs = hov && ctx.mouse_down;
    const float hov_t = ctx.smooth(widget_id("chat.stop.hov"), hov ? 1.0F : 0.0F, 20.0F);
    const float prs_t = ctx.smooth(widget_id("chat.stop.prs"), prs ? 1.0F : 0.0F, 28.0F);
    const float btn_r = 15.0F * (1.0F - 0.05F * prs_t);
    ctx.dl.circle(send_btn.center_x(),
                  send_btn.center_y(),
                  btn_r,
                  lerp_color(th.red, lerp_color(th.red, th.text, 0.14F), std::max(hov_t, prs_t)));
    ctx.dl.icon(IconKind::stop, send_btn.center_x(), send_btn.center_y(), 11.5F * (1.0F - 0.05F * prs_t), th.on_accent);
    if (hov) {
      ctx.set_tooltip(send_btn, "Stop generation (Esc)");
    }
    ctx.add_hit(
        send_btn,
        [&intents, &state]() {
          converge_chat_reveals(state);
          intents.push(StopActiveTurnIntent{});
        },
        CursorKind::pointer);
  } else {
    const bool hov = has_text && ctx.is_hovered(send_btn);
    const bool prs = hov && ctx.mouse_down;
    const float ready_t = ctx.smooth(widget_id("chat.send.ready"), has_text ? 1.0F : 0.0F, 22.0F);
    const float hov_t = ctx.smooth(widget_id("chat.send.hov"), hov ? 1.0F : 0.0F, 20.0F);
    const float prs_t = ctx.smooth(widget_id("chat.send.prs"), prs ? 1.0F : 0.0F, 28.0F);
    const float btn_r = 15.0F * (1.0F - 0.05F * prs_t);
    const Color active_bg =
        lerp_color(lerp_color(th.accent, th.accent_hover, hov_t), lerp_color(th.accent_hover, th.text, 0.10F), prs_t);
    const Color bg = lerp_color(th.fill(1.25F), active_bg, ready_t);
    const Color fg = lerp_color(th.muted, th.on_accent, ready_t);
    ctx.dl.circle(send_btn.center_x(), send_btn.center_y(), btn_r, bg);
    ctx.dl.icon(IconKind::send, send_btn.center_x(), send_btn.center_y(), 13.5F * (1.0F - 0.05F * prs_t), fg);
    if (has_text) {
      if (ctx.is_hovered(send_btn)) {
        ctx.set_tooltip(send_btn, cbs.send_key == SendKey::ctrl_enter ? "Send (Ctrl+Enter)" : "Send (Enter)");
      }
      ctx.add_hit(
          send_btn,
          [&intents, &state, on_slash = cbs.on_run_slash_command]() {
            const std::string raw = trim_copy(state.composer.text());
            if (raw.starts_with('/') && !raw.contains('\n') && on_slash) {
              state.composer.clear();
              on_slash(raw);
              return;
            }
            if (auto intent = take_chat_composer_submission(state, false)) {
              intents.push(std::move(*intent));
            }
          },
          CursorKind::pointer);
    }
  }

  // Inline `/` Slash Command & `@` File/Specialist Autocomplete Popover
  if (composer_focused && !state.quick_prompt_menu_open && !state.model_menu_open) {
    const std::string_view draft = state.composer.text();
    struct AutoItem {
      std::string label;
      std::string detail;
      IconKind icon;
      std::function<void()> on_pick;
    };
    std::vector<AutoItem> auto_items;

    if (draft.starts_with('/') && !draft.contains('\n') && !draft.contains(' ')) {
      struct SlashSpec {
        std::string_view cmd;
        std::string_view desc;
        IconKind icon;
      };
      static constexpr std::array<SlashSpec, 10> kSlashSpecs{{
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
      for (const auto& sp : kSlashSpecs) {
        if (istarts_with(sp.cmd, draft) || icontains(sp.desc, draft.substr(1U))) {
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
              if (tok.empty() || icontains(m.name, tok) || icontains(m.role, tok)) {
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
            if (tok.empty() || icontains(f.name, tok) || icontains(f.rel_path, tok)) {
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

    if (!auto_items.empty()) {
      constexpr float kRowH = 30.0F;
      const std::size_t vis = std::min<std::size_t>(auto_items.size(), 6U);
      const float pop_w = std::min(360.0F, composer_rect.w);
      const float pop_h = static_cast<float>(vis) * kRowH + 10.0F;
      const Rect pop{composer_rect.x, std::max(kTopDragBandHeight + 8.0F, layout.bottom_stack_top - pop_h - 8.0F), pop_w, pop_h};
      draw_elevated_surface(ctx, pop, 10.0F, ElevationTier::popover, th.raised);
      ctx.add_hit(pop, {}, CursorKind::arrow);
      float py = pop.y + 5.0F;
      for (std::size_t ai = 0U; ai < vis; ++ai) {
        const Rect row{pop.x + 5.0F, py, pop.w - 10.0F, kRowH};
        const bool hov = ctx.is_hovered(row);
        if (hov) {
          ctx.dl.rect(row, 6.0F, th.hover);
        }
        ctx.dl.icon(auto_items[ai].icon, row.x + 14.0F, row.center_y(), 12.5F, hov ? th.accent : th.subtext);
        const float lbl_w = ctx.atlas.draw_text_centered_y(
            ctx.dl, row.x + 28.0F, row.y, row.h, auto_items[ai].label, type::label, th.text, FontStyle::semibold, row.w * 0.48F, true);
        const float det_x = row.x + 36.0F + lbl_w;
        if (det_x + 32.0F < row.right()) {
          ctx.atlas.draw_text_centered_y(ctx.dl,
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
  }

  // Topmost spring-animated composer popovers
  const float qp_open_t =
      std::clamp(ctx.spring(kQuickPromptOpenId, state.quick_prompt_menu_open ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if (state.quick_prompt_menu_open || qp_open_t > 0.005F) {
    draw_quick_prompt_popover(ctx, intents, snap, state, cbs, plus_btn, area, qp_open_t);
  }
  const bool model_menu_active = state.model_menu_open && model_chip_rect.w > 0.0F;
  const float mm_open_t =
      std::clamp(ctx.spring(kModelMenuOpenId, model_menu_active ? 1.0F : 0.0F, kSpringCrisp), 0.0F, 1.0F);
  if ((model_menu_active || mm_open_t > 0.005F) && model_chip_rect.w > 0.0F) {
    draw_composer_model_popover(ctx, intents, snap, state, cbs, model_chip_rect, area, mm_open_t);
  }
}

}  // namespace orangutan::vkui
