#include "view/agents.hpp"

#include <algorithm>
#include <array>
#include <chrono>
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

constexpr float kAgentsMinLeftWidth = 196.0F;
constexpr float kAgentsMaxLeftWidth = 340.0F;
constexpr float kAgentsDetailMaxWidth = 720.0F;

constexpr std::uint64_t kAgentsScrollId = widget_id("view.agents.scroll");
constexpr std::uint64_t kAgentsListScrollId = widget_id("view.agents.list_scroll");
constexpr std::uint64_t kAgentsSplitterId = widget_id("view.agents.splitter");
constexpr std::uint64_t kAgentsDetailEnterId = widget_id("view.agents.detail_enter");

constexpr std::array<std::string_view, 4> kEffortLabels{"Low", "Medium", "High", "XHigh"};

constexpr std::array<CompanionId, kMascotShapeCount> kAllShapes{{
    CompanionId::oran,
    CompanionId::scout,
    CompanionId::moss,
    CompanionId::fern,
    CompanionId::pebble,
    CompanionId::pip,
    CompanionId::owl,
    CompanionId::star,
}};

constexpr std::array<MascotPalette, 9> kStudioPalettes{{
    MascotPalette::tangerine,
    MascotPalette::amber,
    MascotPalette::emerald,
    MascotPalette::sky,
    MascotPalette::coral,
    MascotPalette::violet,
    MascotPalette::teal,
    MascotPalette::rose,
    MascotPalette::slate,
}};

constexpr std::array<MascotAccessory, kMascotAccessoryCount> kAllAccessories{{
    MascotAccessory::none,
    MascotAccessory::sprout,
    MascotAccessory::glasses,
    MascotAccessory::visor,
    MascotAccessory::halo,
    MascotAccessory::antenna,
    MascotAccessory::crown,
    MascotAccessory::star_pin,
}};

constexpr std::array<MascotBehavior, kMascotBehaviorCount> kAllBehaviors{{
    MascotBehavior::balanced,
    MascotBehavior::curious,
    MascotBehavior::energetic,
    MascotBehavior::calm,
    MascotBehavior::alert,
    MascotBehavior::playful,
}};

[[nodiscard]] std::int64_t agents_now_epoch_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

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

struct StatusVisual {
  std::string_view label;
  Color bg;
  Color fg;
};

[[nodiscard]] StatusVisual agent_status_visual(const Theme& th, AgentOnlineStatus status) noexcept {
  switch (status) {
    case AgentOnlineStatus::online:
      return {"Ready", th.panel, th.subtext};
    case AgentOnlineStatus::working:
      return {"Working", th.blue_soft, th.blue};
    case AgentOnlineStatus::waiting:
      return {"Waiting", th.amber_soft, th.amber};
    case AgentOnlineStatus::idle:
      return {"Idle", th.panel, th.muted};
  }
  return {"Idle", th.panel, th.muted};
}

[[nodiscard]] StatusVisual specialist_status_visual(const Theme& th, RunStepStatus status) noexcept {
  switch (status) {
    case RunStepStatus::done:
      return {"Done", th.green_soft, th.green};
    case RunStepStatus::running:
    case RunStepStatus::retrying:
      return {"Working", th.blue_soft, th.blue};
    case RunStepStatus::waiting_approval:
      return {"Waiting", th.amber_soft, th.amber};
    case RunStepStatus::failed:
      return {"Failed", th.red_soft, th.red};
    case RunStepStatus::pending:
      return {"Queued", th.panel, th.muted};
  }
  return {"Queued", th.panel, th.muted};
}

[[nodiscard]] std::vector<std::string> build_model_choices(const AgentSnapshot& snap, std::string_view current_model) {
  std::vector<std::string> models = snap.settings.available_models;
  if (models.empty()) {
    models = {"claude-opus-4-6", "claude-sonnet-4-6", "claude-haiku-4-5"};
  }
  if (!current_model.empty() && !std::ranges::contains(models, current_model)) {
    models.insert(models.begin(), std::string{current_model});
  }
  return models;
}

[[nodiscard]] std::string format_model_chip_label(std::string_view model) {
  return model.empty() ? std::string{} : compact_model_label(model);
}

[[nodiscard]] float measure_chip_rows_height(FontAtlas& atlas,
                                             const std::vector<std::string>& labels,
                                             float max_w,
                                             float chip_h,
                                             float gap_x,
                                             float gap_y,
                                             float pad_w = 20.0F) {
  if (labels.empty()) {
    return chip_h;
  }
  float x = 0.0F;
  int rows = 1;
  for (const auto& lbl : labels) {
    const float w = std::ceil(atlas.measure_text(lbl, type::label, FontStyle::medium) + pad_w);
    if (x > 0.0F && x + w > max_w) {
      ++rows;
      x = 0.0F;
    }
    x += w + gap_x;
  }
  return static_cast<float>(rows) * chip_h + static_cast<float>(rows - 1) * gap_y;
}

[[nodiscard]] std::string format_appearance_summary(const MascotAppearance& app) {
  const MascotPalette eff_pal = (app.palette == MascotPalette::auto_default) ? MascotPalette::tangerine : app.palette;
  if (app.accessory == MascotAccessory::none) {
    return std::format("{} · {} · {}",
                       avatar_style_label(app.shape),
                       mascot_palette_label(eff_pal),
                       mascot_behavior_label(app.behavior));
  }
  return std::format("{} · {} · {} · {}",
                     avatar_style_label(app.shape),
                     mascot_palette_label(eff_pal),
                     mascot_accessory_label(app.accessory),
                     mascot_behavior_label(app.behavior));
}

[[nodiscard]] MascotAppearance next_randomized_appearance(const MascotAppearance& cur, std::uint64_t seed) noexcept {
  std::uint64_t x = seed ^ (static_cast<std::uint64_t>(cur.shape) << 8U) ^
                    (static_cast<std::uint64_t>(cur.palette) << 16U) ^
                    (static_cast<std::uint64_t>(cur.accessory) << 24U) ^
                    (static_cast<std::uint64_t>(cur.behavior) << 32U) ^ 0x9E3779B97F4A7C15ULL;
  auto next_u64 = [&x]() noexcept -> std::uint64_t {
    x += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = x;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  };
  MascotAppearance out{};
  out.shape = kAllShapes[next_u64() % kAllShapes.size()];
  if (out.shape == cur.shape) {
    out.shape = kAllShapes[(static_cast<std::size_t>(cur.shape) + 1U) % kAllShapes.size()];
  }
  out.palette = kStudioPalettes[next_u64() % kStudioPalettes.size()];
  out.accessory = kAllAccessories[next_u64() % kAllAccessories.size()];
  out.behavior = kAllBehaviors[next_u64() % kAllBehaviors.size()];
  return out;
}

struct ThreadStatusMeta {
  std::string_view label;
  Color fg;
};

[[nodiscard]] ThreadStatusMeta thread_status_meta(const Theme& th, CodingThreadStatus status) noexcept {
  switch (status) {
    case CodingThreadStatus::waiting_on_you:
      return {"Waiting", th.amber};
    case CodingThreadStatus::running:
      return {"Running", th.blue};
    case CodingThreadStatus::settled:
      return {"Settled", th.green};
  }
  return {"Settled", th.green};
}

}  // namespace

TextEditor* active_editor(AgentsViewState& state, std::uint64_t focus_id) {
  if (focus_id == kAgentsNameEditorId) {
    return &state.name_editor;
  }
  if (focus_id == kAgentsHandbookEditorId) {
    return &state.handbook_editor;
  }
  return nullptr;
}

void render_agents_view(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        Rect area,
                        AgentsViewState& state,
                        const std::function<void(CompanionId)>& on_open_agent_dm,
                        const std::function<void(std::uint64_t)>& on_set_focus,
                        const std::function<void()>& on_open_model_defaults,
                        const std::function<void(const std::string&)>& on_open_thread,
                        const std::function<void(const std::string&)>& on_open_conversation) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const bool allow_motion = (ctx.motion == nullptr || !ctx.motion->reduced());
  for (float& bounce : state.pet_bounces) {
    if (bounce > 0.0F) {
      bounce = allow_motion ? std::max(0.0F, bounce - ctx.dt_sec * 2.6F) : 0.0F;
    }
  }

  const Theme& th = ctx.theme;
  const Rect body_rect = area;
  if (body_rect.h <= 16.0F) {
    return;
  }

  const AgentMemberState* lead = nullptr;
  if (const auto it = std::ranges::find(snap.agents, snap.lead_companion, &AgentMemberState::id);
      it != snap.agents.end()) {
    lead = &(*it);
  } else if (!snap.agents.empty()) {
    lead = &snap.agents.front();
  }

  const DynamicTeamMember* selected_specialist = nullptr;
  if (!state.selected_specialist_name.empty()) {
    if (const auto it =
            std::ranges::find(snap.recent_team_members, state.selected_specialist_name, &DynamicTeamMember::name);
        it != snap.recent_team_members.end()) {
      selected_specialist = &(*it);
    } else {
      state.selected_specialist_name.clear();
    }
  }

  std::vector<std::string> models;
  if (lead != nullptr) {
    models = build_model_choices(snap, lead->assigned_model);
    if (state.editing_agent != lead->id) {
      state.editing_model = lead->assigned_model;
      state.editing_effort = lead->reasoning_effort;
      state.editing_appearance = lead->appearance;
      if (state.editing_appearance.palette == MascotPalette::auto_default) {
        state.editing_appearance.palette = MascotPalette::tangerine;
      }
      const std::string init_name = lead->name.empty() ? std::string{companion_profile(lead->id).name} : lead->name;
      state.name_editor.set_text(init_name, true);
      state.handbook_editor.set_text(lead->handbook_excerpt, true);
      state.editing_agent = lead->id;
    }
    if (!models.empty() && (state.editing_model.empty() || !std::ranges::contains(models, state.editing_model))) {
      state.editing_model = std::ranges::contains(models, lead->assigned_model) ? lead->assigned_model : models.front();
    }
  }

  const float min_left = std::min(kAgentsMinLeftWidth, body_rect.w * 0.42F);
  const float max_left = std::clamp(body_rect.w - 340.0F, min_left, kAgentsMaxLeftWidth);
  const VerticalSplitterSpec split_spec{
      .id = kAgentsSplitterId,
      .bounds = body_rect,
      .default_size = kSidebarWidth,
      .min_size = min_left,
      .max_size = max_left,
      .anchor_right = false,
  };
  const VerticalSplitterResult split_res = begin_vertical_splitter(ctx, split_spec, state.left_width, true);
  const float splitter_x = split_res.divider_x;

  const Rect left_pane{body_rect.x + 10.0F,
                       body_rect.y + 4.0F,
                       std::max(40.0F, splitter_x - body_rect.x - 14.0F),
                       std::max(40.0F, body_rect.h - 14.0F)};
  const Rect right_pane{splitter_x + 1.0F,
                        body_rect.y,
                        std::max(0.0F, body_rect.x + body_rect.w - (splitter_x + 1.0F)),
                        body_rect.h};

  const Color left_bg = th.surface;

  state.list_scroll.step(ctx.dt_sec);
  ctx.push_clip(left_pane);

  float ly = left_pane.y + 10.0F - state.list_scroll.scroll_y;
  const float list_start_y = ly;
  const Color hover_bg = lerp_color(left_bg, th.hover, 0.72F);
  constexpr float kRowH = 58.0F;

  draw_text(ctx.dl, ctx.atlas, left_pane.x + 12.0F, ly, "Personal Agent", type::meta, th.muted, FontStyle::semibold);
  ly += 20.0F;

  if (lead != nullptr) {
    const Rect row{left_pane.x, ly, left_pane.w, kRowH};
    if (ly + kRowH >= left_pane.y - 4.0F && ly <= left_pane.y + left_pane.h + 4.0F) {
      const bool is_selected = (selected_specialist == nullptr);
      const bool hovered = ctx.is_hovered(row);
      const float hov_t = ctx.smooth(widget_id("agents.roster.lead"), (!is_selected && hovered) ? 1.0F : 0.0F, 20.0F);
      Color row_bg = is_selected ? th.selected : left_bg;
      if (is_selected) {
        ctx.dl.rect(Rect{row.x + 6.0F, row.y + 3.0F, std::max(24.0F, row.w - 12.0F), row.h - 6.0F}, 8.0F, th.selected);
      } else if (hov_t > 0.005F) {
        row_bg = lerp_color(left_bg, hover_bg, hov_t);
        ctx.dl.rect(Rect{row.x + 6.0F, row.y + 3.0F, std::max(24.0F, row.w - 12.0F), row.h - 6.0F}, 8.0F, row_bg);
      }

      const MascotAppearance preview_app = is_selected ? state.editing_appearance : lead->appearance;
      const std::size_t slot = companion_slot(preview_app.shape);
      draw_avatar_mascot(ctx,
                         row.x + 30.0F,
                         row.center_y(),
                         32.0F,
                         preview_app,
                         mood_for_status(lead->status),
                         allow_motion,
                         state.pet_bounces[slot],
                         true,
                         lead->status,
                         row_bg);

      const float tx = row.x + 56.0F;
      const float right_edge = row.x + row.w - 14.0F;
      const float avail_w = std::max(36.0F, right_edge - tx);

      const FontMetrics name_fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
      const float line1_base = row.y + 10.0F + name_fm.baseline_offset_for_center(19.0F);

      const std::string short_model = format_model_chip_label(lead->assigned_model);
      const float model_w = ctx.atlas.measure_text(short_model, type::meta, FontStyle::regular);
      float model_reserve = 0.0F;
      if (avail_w > model_w + 46.0F) {
        model_reserve = model_w + 8.0F;
        draw_text_baseline(ctx.dl,
                           ctx.atlas,
                           right_edge - model_w,
                           line1_base,
                           short_model,
                           type::meta,
                           th.muted,
                           FontStyle::regular);
      }

      const std::string live_name = trim_copy(state.name_editor.text());
      const std::string display_name = !live_name.empty() ? live_name : lead_display_name(snap);
      draw_text_baseline(ctx.dl,
                         ctx.atlas,
                         tx,
                         line1_base,
                         display_name,
                         type::ui,
                         is_selected ? th.selected_text : th.text,
                         FontStyle::semibold,
                         std::max(28.0F, avail_w - model_reserve),
                         true);

      const std::string_view role =
          lead->role_title.empty() ? std::string_view{"Personal Agent"} : std::string_view{lead->role_title};
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           tx,
                           row.y + 31.0F,
                           17.0F,
                           role,
                           type::meta,
                           th.muted,
                           FontStyle::regular,
                           avail_w,
                           true);

      ctx.add_hit(
          row,
          [&state, motion = ctx.motion, slot, allow_motion]() {
            if (!state.selected_specialist_name.empty()) {
              state.selected_specialist_name.clear();
              state.scroll.scroll_to(0.0F, true);
              if (motion != nullptr) {
                motion->snap_spring(kAgentsDetailEnterId, 0.0F);
              }
            }
            if (allow_motion) {
              state.pet_bounces[slot] = 0.55F;
            }
          },
          CursorKind::pointer);
    }
    ly += kRowH;
  }

  ly += 16.0F;
  {
    const float sec_x = left_pane.x + 12.0F;
    const float sec_w =
        draw_text(ctx.dl, ctx.atlas, sec_x, ly, "Dynamic Specialists", type::meta, th.muted, FontStyle::semibold);
    if (!snap.recent_team_members.empty()) {
      const std::string cnt = std::to_string(snap.recent_team_members.size());
      draw_text(ctx.dl, ctx.atlas, sec_x + sec_w + 6.0F, ly, cnt, type::meta, th.muted, FontStyle::regular);
    }
    ly += 22.0F;
  }

  if (snap.recent_team_members.empty()) {
    draw_wrapped(ctx.dl,
                 ctx.atlas,
                 left_pane.x + 12.0F,
                 ly + 4.0F,
                 "Specialists spawned by your personal agent during parallel tasks appear here.",
                 type::meta,
                 th.muted,
                 std::max(60.0F, left_pane.w - 24.0F),
                 FontStyle::regular);
    ly += 56.0F;
  } else {
    for (const DynamicTeamMember& m : snap.recent_team_members) {
      if (ly + kRowH >= left_pane.y - 4.0F && ly <= left_pane.y + left_pane.h + 4.0F) {
        const Rect row{left_pane.x, ly, left_pane.w, kRowH};
        const bool is_selected = (selected_specialist != nullptr && m.name == selected_specialist->name);
        const bool hovered = ctx.is_hovered(row);
        const float hov_t = ctx.smooth(widget_id("agents.roster.spec", widget_id(m.name)),
                                       (!is_selected && hovered) ? 1.0F : 0.0F,
                                       20.0F);

        Color row_bg = is_selected ? th.selected : left_bg;
        if (is_selected) {
          ctx.dl.rect(Rect{row.x + 6.0F, row.y + 3.0F, std::max(24.0F, row.w - 12.0F), row.h - 6.0F},
                      8.0F,
                      th.selected);
        } else if (hov_t > 0.005F) {
          row_bg = lerp_color(left_bg, hover_bg, hov_t);
          ctx.dl.rect(Rect{row.x + 6.0F, row.y + 3.0F, std::max(24.0F, row.w - 12.0F), row.h - 6.0F}, 8.0F, row_bg);
        }

        const bool is_live = (m.status == RunStepStatus::running || m.status == RunStepStatus::retrying);
        const AgentOnlineStatus dot_st =
            is_live ? AgentOnlineStatus::working
                    : (m.status == RunStepStatus::waiting_approval ? AgentOnlineStatus::waiting
                                                                   : AgentOnlineStatus::online);
        draw_avatar_mascot(
            ctx,
            row.x + 30.0F,
            row.center_y(),
            32.0F,
            m.appearance,
            is_live ? CompanionMood::working
                    : (m.status == RunStepStatus::waiting_approval ? CompanionMood::guarding : CompanionMood::idle),
            allow_motion && is_live,
            0.0F,
            is_live || m.status == RunStepStatus::waiting_approval,
            dot_st,
            row_bg,
            static_cast<std::uint32_t>(widget_id(m.name)));

        const float tx = row.x + 56.0F;
        const float right_edge = row.x + row.w - 14.0F;
        const float avail_w = std::max(36.0F, right_edge - tx);

        const StatusVisual sv = specialist_status_visual(th, m.status);
        const FontMetrics name_fm = ctx.atlas.metrics(type::ui, FontStyle::semibold);
        const float line1_base = row.y + 10.0F + name_fm.baseline_offset_for_center(19.0F);
        const float st_w = ctx.atlas.measure_text(sv.label, type::meta, FontStyle::medium);
        float st_reserve = 0.0F;
        if (avail_w > st_w + 46.0F) {
          st_reserve = st_w + 8.0F;
          draw_text_baseline(ctx.dl,
                             ctx.atlas,
                             right_edge - st_w,
                             line1_base,
                             sv.label,
                             type::meta,
                             sv.fg,
                             FontStyle::medium);
        }

        draw_text_baseline(ctx.dl,
                           ctx.atlas,
                           tx,
                           line1_base,
                           m.name,
                           type::ui,
                           is_selected ? th.selected_text : th.text,
                           FontStyle::semibold,
                           std::max(28.0F, avail_w - st_reserve),
                           true);

        const std::string sub = !m.role.empty() ? m.role
                                                : std::format("{} · {}",
                                                              avatar_style_label(m.appearance.shape),
                                                              mascot_behavior_label(m.appearance.behavior));
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             tx,
                             row.y + 31.0F,
                             17.0F,
                             sub,
                             type::meta,
                             th.muted,
                             FontStyle::regular,
                             avail_w,
                             true);

        ctx.add_hit(
            row,
            [&state, motion = ctx.motion, sname = m.name]() {
              if (state.selected_specialist_name != sname) {
                state.selected_specialist_name = sname;
                state.scroll.scroll_to(0.0F, true);
                if (motion != nullptr) {
                  motion->snap_spring(kAgentsDetailEnterId, 0.0F);
                }
              }
            },
            CursorKind::pointer);
      }
      ly += kRowH;
    }
  }

  ctx.pop_clip();
  state.list_scroll.set_bounds(ly - list_start_y + 12.0F, left_pane.h);
  ctx.register_scroll_region(left_pane, &state.list_scroll);
  draw_scrollbar(ctx, left_pane, state.list_scroll, kAgentsListScrollId);

  if (right_pane.w > 48.0F) {
    state.scroll.step(ctx.dt_sec);
    ctx.push_clip(right_pane);

    const float detail_enter_t = std::clamp(ctx.spring(kAgentsDetailEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
    const float detail_dy = (1.0F - detail_enter_t) * 5.0F;
    const float prev_detail_op = ctx.dl.opacity();
    if (detail_enter_t < 0.999F) {
      ctx.dl.set_opacity(prev_detail_op * (0.55F + 0.45F * detail_enter_t));
    }

    const ContentColumn col = smooth_content_column(ctx,
                                                    widget_id("agents.detail.col_x"),
                                                    right_pane,
                                                    kAgentsDetailMaxWidth,
                                                    16.0F,
                                                    40.0F,
                                                    10.0F);
    const float content_w = std::max(220.0F, col.w);
    const float ix = std::round(col.x);
    float iy = right_pane.y + 26.0F + detail_dy - state.scroll.scroll_y;
    const float detail_start_y = iy - detail_dy;
    const std::int64_t now_ms = agents_now_epoch_ms();

    if (selected_specialist != nullptr) {
      const DynamicTeamMember& m = *selected_specialist;
      const StatusVisual sv = specialist_status_visual(th, m.status);
      const Color spec_accent = appearance_accent(m.appearance);
      const bool spec_live = (m.status == RunStepStatus::running || m.status == RunStepStatus::retrying);

      constexpr float kStageSize = 72.0F;
      const Rect avatar_hit{ix, iy, kStageSize, kStageSize};
      const bool av_hovered = ctx.is_hovered(avatar_hit);
      const bool animate_spec = allow_motion && (spec_live || av_hovered);
      if (animate_spec) {
        ctx.request_frame(FrameDemand::ambient);
      }
      const float stage_alpha = th.dark ? 0.16F : 0.11F;
      ctx.dl.rect(avatar_hit, 18.0F, spec_accent.with_alpha(stage_alpha));
      draw_avatar_mascot(ctx,
                         ix + kStageSize * 0.5F,
                         iy + kStageSize * 0.5F,
                         56.0F,
                         m.appearance,
                         spec_live ? CompanionMood::working : CompanionMood::idle,
                         animate_spec,
                         0.0F,
                         false,
                         AgentOnlineStatus::online,
                         std::nullopt,
                         static_cast<std::uint32_t>(widget_id(m.name)));

      constexpr float kActBtnH = 28.0F;
      constexpr float kOpenBtnW = 104.0F;
      const bool can_open_chat = !m.conversation_id.empty() && static_cast<bool>(on_open_conversation);
      if (can_open_chat && content_w >= 380.0F) {
        draw_button(
            ctx,
            Rect{ix + content_w - kOpenBtnW, iy + (kStageSize - kActBtnH) * 0.5F, kOpenBtnW, kActBtnH},
            "Open chat",
            ButtonVariant::primary,
            [cb = on_open_conversation, cid = m.conversation_id]() { cb(cid); },
            IconKind::chat);
      }

      const float mx = ix + kStageSize + 16.0F;
      const float mw = std::max(60.0F,
                                content_w - (kStageSize + 16.0F) -
                                    (can_open_chat && content_w >= 380.0F ? kOpenBtnW + 14.0F : 0.0F));
      const float name_w = draw_text_centered_y(ctx.dl,
                                                ctx.atlas,
                                                mx,
                                                iy + 2.0F,
                                                24.0F,
                                                m.name,
                                                type::heading,
                                                th.text,
                                                FontStyle::semibold,
                                                std::max(40.0F, mw - 72.0F),
                                                true);
      if (name_w + 68.0F <= mw) {
        draw_badge(ctx, mx + name_w + 8.0F, iy + 5.0F, sv.label, sv.bg, sv.fg, type::meta);
      }
      const std::string role_line = !m.role.empty() ? m.role : std::string{"Dynamic Specialist"};
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           mx,
                           iy + 28.0F,
                           18.0F,
                           role_line,
                           type::label,
                           th.subtext,
                           FontStyle::medium,
                           mw,
                           true);
      const std::string traits = format_appearance_summary(m.appearance);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           mx,
                           iy + 48.0F,
                           18.0F,
                           traits,
                           type::meta,
                           th.muted,
                           FontStyle::regular,
                           mw,
                           true);
      iy += kStageSize + 24.0F;

      if (!m.current_task.empty()) {
        draw_text(ctx.dl, ctx.atlas, ix, iy, "Assigned task", type::ui, th.text, FontStyle::semibold);
        iy += 22.0F;
        const auto tm = draw_wrapped(ctx.dl, ctx.atlas, ix, iy, m.current_task, type::ui, th.text, content_w);
        iy += tm.height + 22.0F;
      }

      if (!m.instructions.empty()) {
        draw_text(ctx.dl, ctx.atlas, ix, iy, "Remit & instructions", type::ui, th.text, FontStyle::semibold);
        iy += 22.0F;
        const auto im = ctx.atlas.measure_wrapped(m.instructions, type::ui, std::max(60.0F, content_w - 24.0F));
        const Rect card{ix, iy, content_w, im.height + 24.0F};
        ctx.dl.rect(card, 10.0F, th.panel, th.line_soft, 1.0F);
        draw_wrapped(ctx.dl,
                     ctx.atlas,
                     card.x + 12.0F,
                     card.y + 12.0F,
                     m.instructions,
                     type::ui,
                     th.subtext,
                     std::max(60.0F, content_w - 24.0F));
        iy += card.h + 22.0F;
      }

      if (!m.tools.empty()) {
        draw_text(ctx.dl, ctx.atlas, ix, iy, "Permitted tools", type::ui, th.text, FontStyle::semibold);
        iy += 24.0F;
        float cx = ix;
        float cy_t = iy;
        for (const auto& tool : m.tools) {
          const float cw = std::ceil(ctx.atlas.measure_text(tool, type::label, FontStyle::mono) + 18.0F);
          if (cx > ix && cx + cw > ix + content_w) {
            cx = ix;
            cy_t += 30.0F;
          }
          const Rect chip{cx, cy_t, cw, 24.0F};
          ctx.dl.rect(chip, 6.0F, th.panel, th.line_soft, 1.0F);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               chip.x + 9.0F,
                               chip.y,
                               chip.h,
                               tool,
                               type::label,
                               th.text,
                               FontStyle::mono);
          cx += cw + 6.0F;
        }
        iy = cy_t + 36.0F;
      }

      if (!m.conversation_title.empty()) {
        draw_text(ctx.dl, ctx.atlas, ix, iy, "Origin conversation", type::ui, th.text, FontStyle::semibold);
        iy += 22.0F;
        draw_text_ellipsis(ctx.dl, ctx.atlas, ix, iy, content_w, m.conversation_title, type::ui, th.subtext);
        iy += 28.0F;
      }
    } else if (lead == nullptr) {
      draw_text_ellipsis(ctx.dl, ctx.atlas, ix, iy + 12.0F, content_w, "No agent configured", type::ui, th.muted);
      iy += 48.0F;
    } else {
      const AgentMemberState& sel = *lead;
      const MascotAppearance& edit_app = state.editing_appearance;
      const std::size_t slot = companion_slot(edit_app.shape);
      const StatusVisual sv = agent_status_visual(th, sel.status);
      const std::string live_name = trim_copy(state.name_editor.text());
      const std::string preview_name = live_name.empty() ? lead_display_name(snap) : live_name;
      const Color hero_accent = appearance_accent(edit_app);

      constexpr float kStageSize = 72.0F;
      constexpr float kHeroAvatarSize = 58.0F;
      const float av_cx = ix + kStageSize * 0.5F;
      const float av_cy = iy + kStageSize * 0.5F;
      const Rect avatar_hit{ix, iy, kStageSize, kStageSize};
      const bool av_hovered = ctx.is_hovered(avatar_hit);
      const float av_hov = ctx.smooth(widget_id("agents.hero.lead"), av_hovered ? 1.0F : 0.0F, 20.0F);
      const bool lead_active_status =
          (sel.status == AgentOnlineStatus::working || sel.status == AgentOnlineStatus::waiting);
      const bool animate_hero =
          allow_motion && (lead_active_status || av_hovered || av_hov > 0.01F || state.pet_bounces[slot] > 0.01F);
      if (animate_hero) {
        ctx.request_frame(state.pet_bounces[slot] > 0.01F ? FrameDemand::active : FrameDemand::ambient);
      }
      const float stage_alpha = (th.dark ? 0.15F : 0.11F) + (th.dark ? 0.10F : 0.07F) * av_hov;
      const Color stage_composited = lerp_color(th.surface, hero_accent, stage_alpha);
      ctx.dl.rect(avatar_hit, 18.0F, hero_accent.with_alpha(stage_alpha));
      if (av_hovered) {
        ctx.set_tooltip(avatar_hit, std::format("Click to say hi to {}", preview_name));
      }
      draw_avatar_mascot(ctx,
                         av_cx,
                         av_cy,
                         kHeroAvatarSize,
                         edit_app,
                         mood_for_status(sel.status),
                         animate_hero,
                         state.pet_bounces[slot],
                         true,
                         sel.status,
                         stage_composited);
      ctx.add_hit(
          avatar_hit,
          [&state, slot, allow_motion, name = preview_name, toast_fn = ctx.on_show_toast]() {
            if (allow_motion) {
              state.pet_bounces[slot] = 1.0F;
            }
            if (toast_fn) {
              toast_fn(std::format("{} says hi!", name));
            }
          },
          CursorKind::pointer);

      constexpr float kActBtnH = 28.0F;
      constexpr float kMsgBtnW = 96.0F;
      const float rand_btn_w =
          std::max(116.0F, std::ceil(ctx.atlas.measure_text("Randomize", type::label, FontStyle::medium) + 42.0F));
      const float actions_w = kMsgBtnW + 8.0F + rand_btn_w;
      const bool inline_actions = content_w >= 480.0F;
      const float act_y = iy + (kStageSize - kActBtnH) * 0.5F;

      auto trigger_randomize = [&state, now_ms, allow_motion]() {
        state.editing_appearance =
            next_randomized_appearance(state.editing_appearance, static_cast<std::uint64_t>(now_ms));
        if (allow_motion) {
          state.pet_bounces[companion_slot(state.editing_appearance.shape)] = 0.85F;
        }
      };

      if (inline_actions) {
        const float msg_x = ix + content_w - kMsgBtnW;
        draw_button(
            ctx,
            Rect{msg_x, act_y, kMsgBtnW, kActBtnH},
            "Message",
            ButtonVariant::primary,
            [cb = on_open_agent_dm, cid = sel.id]() {
              if (cb) {
                cb(cid);
              }
            },
            IconKind::chat);
        draw_button(ctx,
                    Rect{msg_x - 8.0F - rand_btn_w, act_y, rand_btn_w, kActBtnH},
                    "Randomize",
                    ButtonVariant::secondary,
                    trigger_randomize,
                    IconKind::sparkles);
      }

      const float mx = ix + kStageSize + 16.0F;
      const float mw =
          std::max(60.0F, content_w - (kStageSize + 16.0F) - (inline_actions ? (actions_w + 16.0F) : 0.0F));
      const float name_w = draw_text_centered_y(ctx.dl,
                                                ctx.atlas,
                                                mx,
                                                iy + 3.0F,
                                                24.0F,
                                                preview_name,
                                                type::heading,
                                                th.text,
                                                FontStyle::semibold,
                                                std::max(40.0F, mw - 52.0F),
                                                true);
      if (name_w + 46.0F <= mw) {
        draw_badge(ctx, mx + name_w + 8.0F, iy + 6.0F, "Lead", th.accent_soft, th.accent, type::meta);
      }
      const std::string subtitle = std::format("Personal Agent · {}", sv.label);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           mx,
                           iy + 29.0F,
                           18.0F,
                           subtitle,
                           type::label,
                           th.subtext,
                           FontStyle::medium,
                           mw,
                           true);
      const std::string trait_summary = format_appearance_summary(edit_app);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           mx,
                           iy + 49.0F,
                           18.0F,
                           trait_summary,
                           type::meta,
                           th.muted,
                           FontStyle::regular,
                           mw,
                           true);

      iy += kStageSize;
      if (!inline_actions) {
        iy += 12.0F;
        draw_button(
            ctx,
            Rect{ix, iy, kMsgBtnW, kActBtnH},
            "Message",
            ButtonVariant::primary,
            [cb = on_open_agent_dm, cid = sel.id]() {
              if (cb) {
                cb(cid);
              }
            },
            IconKind::chat);
        draw_button(ctx,
                    Rect{ix + kMsgBtnW + 8.0F, iy, rand_btn_w, kActBtnH},
                    "Randomize",
                    ButtonVariant::secondary,
                    trigger_randomize,
                    IconKind::sparkles);
        iy += kActBtnH;
      }

      iy += 24.0F;

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Name", type::ui, th.text, FontStyle::semibold);
      iy += 22.0F;
      draw_text_box(
          ctx,
          Rect{ix, iy, std::min(340.0F, content_w), 32.0F},
          state.name_editor,
          kAgentsNameEditorId,
          "Enter a custom name…",
          ctx.active_focus_id == kAgentsNameEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kAgentsNameEditorId);
            }
          },
          type::ui,
          false);
      iy += 32.0F + 22.0F;

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Shape", type::ui, th.text, FontStyle::semibold);
      iy += 22.0F;
      {
        float cx = ix;
        float cy_s = iy;
        constexpr float kChipH = 30.0F;
        for (const CompanionId shape : kAllShapes) {
          const std::string_view lbl = avatar_style_label(shape);
          const float cw = std::ceil(28.0F + ctx.atlas.measure_text(lbl, type::label, FontStyle::medium) + 12.0F);
          if (cx > ix && cx + cw > ix + content_w) {
            cx = ix;
            cy_s += kChipH + 6.0F;
          }
          const Rect r{cx, cy_s, cw, kChipH};
          const bool active = (state.editing_appearance.shape == shape);
          const bool hov = ctx.is_hovered(r);
          const float ht = ctx.smooth(widget_id("agents.shape", static_cast<std::uint64_t>(shape)),
                                      (!active && hov) ? 1.0F : 0.0F,
                                      18.0F);
          ctx.dl.rect(r,
                      8.0F,
                      active ? th.accent_soft : th.fill(0.92F + 0.65F * ht),
                      active ? th.accent.with_alpha(0.45F) : Color{},
                      active ? 1.0F : 0.0F);
          MascotAppearance mini = state.editing_appearance;
          mini.shape = shape;
          mini.accessory = (shape == CompanionId::oran) ? MascotAccessory::sprout : MascotAccessory::none;
          draw_mascot(ctx.dl, mini, r.x + 15.0F, r.center_y(), 8.0F, CompanionMood::idle, ctx.time_sec, false);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               r.x + 28.0F,
                               r.y,
                               r.h,
                               lbl,
                               type::label,
                               active ? th.accent : lerp_color(th.subtext, th.text, ht),
                               active ? FontStyle::semibold : FontStyle::medium);
          ctx.add_hit(
              r,
              [&state, shape, allow_motion]() {
                state.editing_appearance.shape = shape;
                if (allow_motion) {
                  state.pet_bounces[companion_slot(shape)] = 0.65F;
                }
              },
              CursorKind::pointer);
          cx += cw + 6.0F;
        }
        iy = cy_s + kChipH + 20.0F;
      }

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Color", type::ui, th.text, FontStyle::semibold);
      iy += 22.0F;
      {
        float cx = ix;
        float cy_c = iy;
        constexpr float kSwatch = 26.0F;
        for (const MascotPalette pal : kStudioPalettes) {
          if (cx > ix && cx + kSwatch > ix + content_w) {
            cx = ix;
            cy_c += kSwatch + 8.0F;
          }
          const Rect r{cx, cy_c, kSwatch, kSwatch};
          const bool active = (state.editing_appearance.palette == pal);
          const bool hov = ctx.is_hovered(r);
          const Color col = mascot_palette_accent(pal, state.editing_appearance.shape);
          if (active) {
            ctx.dl.ring(r.center_x(), r.center_y(), 12.5F, 1.8F, th.text);
          } else if (hov) {
            ctx.dl.ring(r.center_x(), r.center_y(), 12.5F, 1.4F, th.line_strong);
          }
          ctx.dl.circle(r.center_x(), r.center_y(), 9.2F, col);
          if (active) {
            ctx.dl.icon(IconKind::check, r.center_x(), r.center_y(), 10.0F, hex(0xFFFFFF), 1.8F);
          }
          if (hov) {
            ctx.set_tooltip(r, std::string{mascot_palette_label(pal)});
          }
          ctx.add_hit(
              r,
              [&state, pal, allow_motion]() {
                state.editing_appearance.palette = pal;
                if (allow_motion) {
                  state.pet_bounces[companion_slot(state.editing_appearance.shape)] = 0.45F;
                }
              },
              CursorKind::pointer);
          cx += kSwatch + 8.0F;
        }
        iy = cy_c + kSwatch + 20.0F;
      }

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Accessory", type::ui, th.text, FontStyle::semibold);
      iy += 22.0F;
      {
        float cx = ix;
        float cy_a = iy;
        constexpr float kChipH = 26.0F;
        for (const MascotAccessory acc : kAllAccessories) {
          const std::string_view lbl = mascot_accessory_label(acc);
          const float cw = std::ceil(ctx.atlas.measure_text(lbl, type::label, FontStyle::medium) + 20.0F);
          if (cx > ix && cx + cw > ix + content_w) {
            cx = ix;
            cy_a += kChipH + 6.0F;
          }
          const Rect r{cx, cy_a, cw, kChipH};
          const bool active = (state.editing_appearance.accessory == acc);
          const bool hov = ctx.is_hovered(r);
          const float ht = ctx.smooth(widget_id("agents.acc", static_cast<std::uint64_t>(acc)),
                                      (!active && hov) ? 1.0F : 0.0F,
                                      18.0F);
          ctx.dl.rect(r, 8.0F, active ? th.accent : th.fill(0.92F + 0.65F * ht));
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               r.x + 10.0F,
                               r.y,
                               r.h,
                               lbl,
                               type::label,
                               active ? th.on_accent : lerp_color(th.subtext, th.text, ht),
                               active ? FontStyle::semibold : FontStyle::medium);
          ctx.add_hit(
              r,
              [&state, acc, allow_motion]() {
                state.editing_appearance.accessory = acc;
                if (allow_motion) {
                  state.pet_bounces[companion_slot(state.editing_appearance.shape)] = 0.55F;
                }
              },
              CursorKind::pointer);
          cx += cw + 6.0F;
        }
        iy = cy_a + kChipH + 20.0F;
      }

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Behavior", type::ui, th.text, FontStyle::semibold);
      iy += 22.0F;
      {
        float cx = ix;
        float cy_b = iy;
        constexpr float kChipH = 26.0F;
        for (const MascotBehavior beh : kAllBehaviors) {
          const std::string_view lbl = mascot_behavior_label(beh);
          const float cw = std::ceil(ctx.atlas.measure_text(lbl, type::label, FontStyle::medium) + 20.0F);
          if (cx > ix && cx + cw > ix + content_w) {
            cx = ix;
            cy_b += kChipH + 6.0F;
          }
          const Rect r{cx, cy_b, cw, kChipH};
          const bool active = (state.editing_appearance.behavior == beh);
          const bool hov = ctx.is_hovered(r);
          const float ht = ctx.smooth(widget_id("agents.beh", static_cast<std::uint64_t>(beh)),
                                      (!active && hov) ? 1.0F : 0.0F,
                                      18.0F);
          ctx.dl.rect(r, 8.0F, active ? th.accent : th.fill(0.92F + 0.65F * ht));
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               r.x + 10.0F,
                               r.y,
                               r.h,
                               lbl,
                               type::label,
                               active ? th.on_accent : lerp_color(th.subtext, th.text, ht),
                               active ? FontStyle::semibold : FontStyle::medium);
          ctx.add_hit(
              r,
              [&state, beh, allow_motion]() {
                state.editing_appearance.behavior = beh;
                if (allow_motion) {
                  state.pet_bounces[companion_slot(state.editing_appearance.shape)] = 0.60F;
                }
              },
              CursorKind::pointer);
          cx += cw + 6.0F;
        }
        iy = cy_b + kChipH + 24.0F;
      }

      const std::string chosen_model = !state.editing_model.empty() ? state.editing_model : sel.assigned_model;
      const std::string stored_name = sel.name.empty() ? std::string{companion_profile(sel.id).name} : sel.name;
      const bool is_dirty = (chosen_model != sel.assigned_model) || (state.editing_effort != sel.reasoning_effort) ||
                            (trim_copy(state.handbook_editor.text()) != trim_copy(sel.handbook_excerpt)) ||
                            (preview_name != stored_name) || (state.editing_appearance != sel.appearance);

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Model", type::ui, th.text, FontStyle::semibold);
      if (on_open_model_defaults) {
        const bool inherits_defaults =
            (chosen_model == snap.settings.model_name && state.editing_effort == snap.settings.reasoning_effort);
        const std::string_view badge_lbl = inherits_defaults ? "Inherited from defaults" : "Custom · Global defaults";
        constexpr float kIconSize = 10.5F;
        constexpr float kIconGap = 5.0F;
        const float text_w = ctx.atlas.measure_text(badge_lbl, type::meta, FontStyle::medium);
        const float bw = std::ceil(text_w + kIconGap + kIconSize + 16.0F);
        if (bw + 72.0F < content_w) {
          const Rect link_pill{ix + content_w - bw, iy - 2.0F, bw, 20.0F};
          const bool lhov = ctx.is_hovered(link_pill);
          const Color fg = lhov ? th.accent : th.muted;
          ctx.dl.pill(link_pill, lhov ? th.accent_soft : th.fill(1.0F));
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               link_pill.x + 8.0F,
                               link_pill.y,
                               link_pill.h,
                               badge_lbl,
                               type::meta,
                               fg,
                               FontStyle::medium);
          ctx.dl.icon(IconKind::external_link,
                      link_pill.x + 8.0F + text_w + kIconGap + kIconSize * 0.5F,
                      link_pill.center_y(),
                      kIconSize,
                      fg);
          ctx.add_hit(link_pill, on_open_model_defaults, CursorKind::pointer);
        }
      }
      iy += 24.0F;

      const float chips_h = measure_chip_rows_height(ctx.atlas, models, content_w, 28.0F, 6.0F, 6.0F);
      float chip_x = ix;
      float chip_y = iy;
      for (const std::string& model : models) {
        const float cw = std::ceil(ctx.atlas.measure_text(model, type::label, FontStyle::medium) + 20.0F);
        if (chip_x > ix && chip_x + cw > ix + content_w) {
          chip_x = ix;
          chip_y += 34.0F;
        }
        const Rect chip_rect{chip_x, chip_y, cw, 28.0F};
        const bool active_m = (model == chosen_model);
        const bool hov = ctx.is_hovered(chip_rect);
        const float chip_hov =
            ctx.smooth(widget_id("agents.model.chip", widget_id(model)), (!active_m && hov) ? 1.0F : 0.0F, 18.0F);
        const Color bg = active_m ? th.accent : th.fill(0.95F + 0.70F * chip_hov);
        const Color fg = active_m ? th.on_accent : lerp_color(th.subtext, th.text, chip_hov);
        ctx.dl.rect(chip_rect, 8.0F, bg);
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             chip_rect.x + 10.0F,
                             chip_rect.y,
                             chip_rect.h,
                             model,
                             type::label,
                             fg,
                             active_m ? FontStyle::semibold : FontStyle::medium);
        ctx.add_hit(chip_rect, [&state, model]() { state.editing_model = model; }, CursorKind::pointer);
        chip_x += cw + 6.0F;
      }
      iy += chips_h + 22.0F;

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Reasoning", type::ui, th.text, FontStyle::semibold);
      iy += 24.0F;
      draw_segmented_control(
          ctx,
          Rect{ix, iy, std::min(300.0F, content_w), 30.0F},
          kEffortLabels,
          effort_to_index(state.editing_effort),
          [&state](int idx) { state.editing_effort = index_to_effort(idx); },
          type::label);
      iy += 30.0F + 22.0F;

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Instructions", type::ui, th.text, FontStyle::semibold);
      iy += 24.0F;
      constexpr float kHandbookH = 104.0F;
      draw_text_box(
          ctx,
          Rect{ix, iy, content_w, kHandbookH},
          state.handbook_editor,
          kAgentsHandbookEditorId,
          "Add standing instructions for your personal agent…",
          ctx.active_focus_id == kAgentsHandbookEditorId,
          [on_set_focus]() {
            if (on_set_focus) {
              on_set_focus(kAgentsHandbookEditorId);
            }
          },
          type::ui);
      iy += kHandbookH + 12.0F;

      const float save_w =
          std::max(84.0F, std::ceil(ctx.atlas.measure_text("Save", type::label, FontStyle::semibold) + 40.0F));
      constexpr float kSaveH = 28.0F;
      draw_button(
          ctx,
          Rect{ix + content_w - save_w, iy, save_w, kSaveH},
          "Save",
          ButtonVariant::primary,
          [&intents, &state, cid = sel.id, chosen_model, preview_name]() {
            intents.push(UpdateAgentConfigIntent{
                .companion = cid,
                .model = chosen_model,
                .effort = state.editing_effort,
                .handbook = trim_copy(state.handbook_editor.text()),
                .display_name = preview_name,
                .appearance = state.editing_appearance,
                .toast_message = std::format("Saved {}", preview_name),
            });
            state.editing_agent = cid;
          },
          IconKind::check);
      if (is_dirty) {
        constexpr float kResetW = 64.0F;
        draw_button(ctx,
                    Rect{ix + content_w - save_w - kResetW - 8.0F, iy, kResetW, kSaveH},
                    "Reset",
                    ButtonVariant::ghost,
                    [&state]() { state.editing_agent.reset(); });
      }
      iy += kSaveH + 28.0F;

      draw_text(ctx.dl, ctx.atlas, ix, iy, "Recent threads", type::ui, th.text, FontStyle::semibold);
      iy += 24.0F;
      if (snap.coding_threads.empty()) {
        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             ix,
                             iy,
                             32.0F,
                             "No recent threads",
                             type::label,
                             th.muted,
                             FontStyle::regular);
        iy += 32.0F;
      } else {
        constexpr float kThreadRowH = 38.0F;
        for (const CodingThreadView& t : snap.coding_threads) {
          if (iy + kThreadRowH >= right_pane.y - 4.0F && iy <= right_pane.y + right_pane.h + 4.0F) {
            const ThreadStatusMeta meta = thread_status_meta(th, t.status);
            const Rect trow{ix, iy, content_w, kThreadRowH};
            const bool thov = ctx.is_hovered(trow);
            const float thov_t = ctx.smooth(widget_id("agents.recent.row", widget_id(t.id)), thov ? 1.0F : 0.0F, 18.0F);
            if (thov_t > 0.005F) {
              ctx.dl.rect(trow.inset(0.0F, 2.0F), 6.0F, th.hover.with_alpha(0.65F * thov_t));
            }
            if (thov && !t.summary.empty()) {
              ctx.set_tooltip(trow, t.summary);
            }

            ctx.dl.circle(trow.x + 8.0F, trow.center_y(), 3.2F, meta.fg);

            float right_cursor = trow.x + trow.w - 6.0F;
            const std::string short_time = format_relative_time_ms(t.updated_at_ms, now_ms, t.time_ago);
            if (!short_time.empty()) {
              const float tw = ctx.atlas.measure_text(short_time, type::meta, FontStyle::regular);
              draw_text_centered_y(ctx.dl,
                                   ctx.atlas,
                                   right_cursor - tw,
                                   trow.y,
                                   trow.h,
                                   short_time,
                                   type::meta,
                                   th.muted,
                                   FontStyle::regular);
              right_cursor -= std::max(tw, 46.0F) + 12.0F;
            }
            if (!t.pr_tag.empty()) {
              const float pw = ctx.atlas.measure_text(t.pr_tag, type::meta, FontStyle::regular);
              draw_text_centered_y(ctx.dl,
                                   ctx.atlas,
                                   right_cursor - pw,
                                   trow.y,
                                   trow.h,
                                   t.pr_tag,
                                   type::meta,
                                   th.muted,
                                   FontStyle::regular);
              right_cursor -= pw + 12.0F;
            }

            const float title_avail = std::max(40.0F, right_cursor - (trow.x + 22.0F));
            draw_text_centered_y(ctx.dl,
                                 ctx.atlas,
                                 trow.x + 22.0F,
                                 trow.y,
                                 trow.h,
                                 t.title,
                                 type::ui,
                                 th.text,
                                 FontStyle::medium,
                                 title_avail,
                                 true);
            ctx.add_hit(
                trow,
                [open_thread = on_open_thread, open_dm = on_open_agent_dm, tid = t.id, cid = sel.id]() {
                  if (open_thread) {
                    open_thread(tid);
                  } else if (open_dm) {
                    open_dm(cid);
                  }
                },
                CursorKind::pointer);
          }
          iy += kThreadRowH;
        }
      }
      iy += 28.0F;
    }

    ctx.dl.set_opacity(prev_detail_op);
    draw_scroll_fade(ctx.dl, right_pane, th.surface, state.scroll.scroll_y, 16.0F);
    ctx.pop_clip();

    state.scroll.set_bounds(iy - detail_start_y + 12.0F, right_pane.h);
    ctx.register_scroll_region(right_pane, &state.scroll);
    draw_scrollbar(ctx, right_pane, state.scroll, kAgentsScrollId);
  }

  draw_vertical_splitter(ctx, split_spec, split_res, true);
}

}  // namespace orangutan::vkui
