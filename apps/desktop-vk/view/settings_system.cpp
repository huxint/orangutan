#include "view/settings_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ui/widgets.hpp"
#include "view/window_chrome.hpp"

namespace orangutan::vkui::settings_detail {
namespace {

/// Typography & tabular-numeral live specimen shown on the About & Diagnostics page.
void draw_typography_specimen(UiCtx& ctx, const SettingsBodyCtx& bctx, float x, float& y, float w) {
  const Theme& th = ctx.theme;
  const Rect card{x, y, w, 92.0F};
  if (is_y_visible(bctx, card.y, card.bottom())) {
    draw_card(ctx, card, 10.0F, false);
    draw_text(ctx.dl,
              ctx.atlas,
              card.x + 14.0F,
              card.y + 11.0F,
              "Typography specimen",
              type::meta,
              th.muted,
              FontStyle::semibold);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       card.x + 14.0F,
                       card.y + 31.0F,
                       std::max(40.0F, card.w - 28.0F),
                       "Inter 4.1 Variable · Optical sizing + Bilingual CJK · 03:47:12  |  99.7%  |  $14.82",
                       type::body,
                       th.text,
                       FontStyle::regular);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       card.x + 14.0F,
                       card.y + 58.0F,
                       std::max(40.0F, card.w - 28.0F),
                       "JetBrains Mono · std::expected<LayoutTree, Error>  // 0x5A67D8 · 1,048,576 tok",
                       type::code,
                       th.subtext,
                       FontStyle::mono);
  }
  y += card.h + 16.0F;
}

}  // namespace

void render_page_memory(UiCtx& ctx,
                        IntentQueue& intents,
                        const AgentSnapshot& snap,
                        SettingsSheetState& state,
                        const SettingsSheetCallbacks& cbs,
                        SettingsBodyCtx& bctx,
                        float x,
                        float& y,
                        float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  if (s.memory_backup_seq != state.last_seen_backup_seq) {
    state.last_seen_backup_seq = s.memory_backup_seq;
    if (!s.memory_backup_status.empty() && ctx.on_show_toast) {
      ctx.on_show_toast(s.memory_backup_status);
    }
  }

  note_setting_y(bctx, "memory_status", y);
  constexpr float kKpiH = 70.0F;
  if (is_y_visible(bctx, y - 4.0F, y + kKpiH)) {
    const float status_hl = row_highlight_alpha(state, "memory_status");
    if (status_hl > 0.01F) {
      ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 82.0F},
                  8.0F,
                  th.accent_soft.with_alpha(status_hl * 0.85F),
                  th.accent_line.with_alpha(status_hl * 0.7F),
                  1.0F);
    }
    constexpr float kGap = 10.0F;
    const float kpi_w = std::max(44.0F, (w - kGap * 2.0F) / 3.0F);
    const float kpi_val_size = kpi_w >= 136.0F ? type::title : type::body;
    auto draw_kpi = [&ctx, &th, kpi_val_size](Rect r, std::string_view label, std::string_view value, Color val_col) {
      draw_card(ctx, r, 10.0F, false);
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         r.x + 12.0F,
                         r.y + 11.0F,
                         std::max(24.0F, r.w - 24.0F),
                         label,
                         type::meta,
                         th.muted,
                         FontStyle::medium);
      draw_text_ellipsis(ctx.dl,
                         ctx.atlas,
                         r.x + 12.0F,
                         r.y + 33.0F,
                         std::max(24.0F, r.w - 24.0F),
                         value,
                         kpi_val_size,
                         val_col,
                         FontStyle::semibold);
    };
    draw_kpi(Rect{x, y, kpi_w, kKpiH},
             "Recall status",
             s.memory_recall_enabled ? "Active (FTS5)" : "Disabled",
             s.memory_recall_enabled ? th.green : th.muted);
    draw_kpi(Rect{x + kpi_w + kGap, y, kpi_w, kKpiH}, "Saved notes", std::to_string(snap.notes.size()), th.text);
    draw_kpi(Rect{x + (kpi_w + kGap) * 2.0F, y, kpi_w, kKpiH},
             "Recall limit",
             std::format("{} / turn", s.memory_recall_limit),
             th.text);
  }
  y += kKpiH + 16.0F;

  const std::string mem_path =
      snap.computer.memory_db_path.empty() ? std::string{"In-memory"} : snap.computer.memory_db_path;
  draw_settings_row(ctx, x, y, w, "Memory database", mem_path, 36.0F, [&ctx, mem_path](Rect r) {
    draw_icon_button(
        ctx,
        Rect{r.x + r.w - 28.0F, r.center_y() - 14.0F, 28.0F, 28.0F},
        IconKind::copy,
        [copy = ctx.on_copy_text, toast = ctx.on_show_toast, mem_path]() {
          if (copy) {
            copy(mem_path);
          }
          if (toast) {
            toast("Copied path");
          }
        },
        "Copy path",
        false,
        13.5F);
  });

  note_setting_y(bctx, "memory_backup", y);
  const std::string backup_desc = s.memory_backup_status.empty()
                                      ? std::string{"Write a consistent SQLite snapshot into state_dir/backups/"}
                                      : s.memory_backup_status;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Backup memory database",
      backup_desc,
      132.0F,
      [&ctx, &intents, &s](Rect r) {
        const float bw = std::min(126.0F, r.w);
        draw_button(
            ctx,
            Rect{r.x + r.w - bw, r.center_y() - 15.0F, bw, 30.0F},
            s.memory_backup_in_progress ? "Backing up…" : "Back up now",
            ButtonVariant::primary,
            [&intents]() { intents.push(BackupMemoryIntent{}); },
            IconKind::memory,
            !s.memory_backup_in_progress);
      },
      row_highlight_alpha(state, "memory_backup"));

  y += 14.0F;
  if (is_y_visible(bctx, y, y + 30.0F)) {
    draw_button(
        ctx,
        Rect{x, y, std::min(204.0F, w), 30.0F},
        "Open Library › Memory",
        ButtonVariant::secondary,
        [cb = cbs.on_open_memory_view]() {
          if (cb) {
            cb();
          }
        },
        IconKind::external_link);
  }
  y += 40.0F;
}

void render_page_storage(UiCtx& ctx,
                         IntentQueue& intents,
                         const AgentSnapshot& snap,
                         const SettingsSheetState& state,
                         SettingsBodyCtx& bctx,
                         float x,
                         float& y,
                         float w) {
  const Theme& th = ctx.theme;
  const DesktopSettingsView& s = snap.settings;

  note_setting_y(bctx, "workspace_dir", y);
  const std::string ws_dir = snap.workspace_path.empty() ? std::string{"."} : snap.workspace_path;
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Workspace directory",
      ws_dir,
      126.0F,
      [&ctx, ws_dir](Rect r) {
        draw_icon_button(
            ctx,
            Rect{r.x + r.w - 118.0F, r.center_y() - 14.0F, 28.0F, 28.0F},
            IconKind::copy,
            [copy = ctx.on_copy_text, toast = ctx.on_show_toast, ws_dir]() {
              if (copy) {
                copy(ws_dir);
              }
              if (toast) {
                toast("Copied workspace path");
              }
            },
            "Copy path",
            false,
            13.5F);
        draw_button(
            ctx,
            Rect{r.x + r.w - 84.0F, r.center_y() - 14.0F, 84.0F, 28.0F},
            "Open",
            ButtonVariant::secondary,
            [open = ctx.on_open_url, uri = file_uri(ws_dir)]() {
              if (open) {
                open(uri);
              }
            },
            IconKind::folder);
      },
      row_highlight_alpha(state, "workspace_dir"));

  const std::string st_dir = snap.state_dir.empty() ? std::string{"In-memory"} : snap.state_dir;
  draw_settings_row(ctx,
                    x,
                    y,
                    w,
                    "State directory",
                    st_dir,
                    snap.state_dir.empty() ? 36.0F : 126.0F,
                    [&ctx, st_dir, has_dir = !snap.state_dir.empty()](Rect r) {
                      if (!has_dir) {
                        return;
                      }
                      draw_icon_button(
                          ctx,
                          Rect{r.x + r.w - 118.0F, r.center_y() - 14.0F, 28.0F, 28.0F},
                          IconKind::copy,
                          [copy = ctx.on_copy_text, toast = ctx.on_show_toast, st_dir]() {
                            if (copy) {
                              copy(st_dir);
                            }
                            if (toast) {
                              toast("Copied state path");
                            }
                          },
                          "Copy path",
                          false,
                          13.5F);
                      draw_button(
                          ctx,
                          Rect{r.x + r.w - 84.0F, r.center_y() - 14.0F, 84.0F, 28.0F},
                          "Open",
                          ButtonVariant::secondary,
                          [open = ctx.on_open_url, uri = file_uri(st_dir)]() {
                            if (open) {
                              open(uri);
                            }
                          },
                          IconKind::folder);
                    });

  y += 16.0F;
  note_setting_y(bctx, "storage_files", y);
  const float files_hl = row_highlight_alpha(state, "storage_files");
  if (files_hl > 0.01F && is_y_visible(bctx, y - 4.0F, y + 24.0F)) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 28.0F}, 8.0F, th.accent_soft.with_alpha(files_hl * 0.85F));
  }
  draw_section_label(ctx, bctx, x, y, "State databases & preferences");

  const float col0 = x;
  const float col0_w = std::round(std::clamp(w * 0.34F, 72.0F, 186.0F));
  const float col1 = x + col0_w;
  constexpr float kHdrH = 24.0F;
  if (is_y_visible(bctx, y, y + kHdrH)) {
    draw_text_centered_y(ctx.dl, ctx.atlas, col0, y, kHdrH, "Store", type::meta, th.muted, FontStyle::semibold);
    draw_text_centered_y(ctx.dl, ctx.atlas, col1, y, kHdrH, "File", type::meta, th.muted, FontStyle::semibold);
    const float sz_hdr_w = ctx.atlas.measure_text("Size", type::meta, FontStyle::semibold);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         x + w - sz_hdr_w,
                         y,
                         kHdrH,
                         "Size",
                         type::meta,
                         th.muted,
                         FontStyle::semibold);
  }
  y += kHdrH + 4.0F;

  std::uint64_t total_bytes = 0U;
  constexpr float kRowH = 36.0F;
  for (const StorageFileInfo& f : s.storage_files) {
    total_bytes += f.size_bytes;
    if (is_y_visible(bctx, y, y + kRowH)) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           col0,
                           y,
                           kRowH,
                           f.label,
                           type::ui,
                           th.text,
                           FontStyle::medium,
                           std::max(32.0F, col0_w - 10.0F),
                           true);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           col1,
                           y,
                           kRowH,
                           f.filename,
                           type::code,
                           th.subtext,
                           FontStyle::mono,
                           std::max(32.0F, w - col0_w - 78.0F),
                           true);
      const std::string sz_str = f.exists ? format_bytes(f.size_bytes) : std::string{"—"};
      const float sz_w = ctx.atlas.measure_text(sz_str, type::code, FontStyle::mono);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           x + w - sz_w,
                           y,
                           kRowH,
                           sz_str,
                           type::code,
                           f.exists ? th.text : th.muted,
                           FontStyle::mono);
    }
    y += kRowH;
  }

  if (is_y_visible(bctx, y, y + kRowH)) {
    const std::string total_str = format_bytes(total_bytes);
    const float tot_w = ctx.atlas.measure_text(total_str, type::code, FontStyle::mono);
    draw_text_centered_y(ctx.dl,
                         ctx.atlas,
                         col0,
                         y,
                         kRowH,
                         "Total local state",
                         type::label,
                         th.muted,
                         FontStyle::semibold);
    draw_text_centered_y(ctx.dl, ctx.atlas, x + w - tot_w, y, kRowH, total_str, type::code, th.accent, FontStyle::mono);
  }
  y += kRowH + 8.0F;

  note_setting_y(bctx, "reindex", y);
  draw_settings_row(
      ctx,
      x,
      y,
      w,
      "Reindex workspace",
      "Rescan workspace files, local DB sizes, and usage telemetry",
      126.0F,
      [&ctx, &intents](Rect r) {
        const float bw = std::min(118.0F, r.w);
        draw_button(
            ctx,
            Rect{r.x + r.w - bw, r.center_y() - 15.0F, bw, 30.0F},
            "Reindex",
            ButtonVariant::secondary,
            [&intents]() {
              intents.push(RefreshWorkspaceFilesIntent{});
              intents.push(RefreshUsageIntent{});
              intents.push(ShowToastIntent{.text = "Workspace reindexed"});
            },
            IconKind::refresh);
      },
      row_highlight_alpha(state, "reindex"),
      false);
}

void render_page_shortcuts(UiCtx& ctx,
                           const SettingsSheetState& state,
                           SettingsBodyCtx& bctx,
                           float x,
                           float& y,
                           float w) {
  const Theme& th = ctx.theme;
  note_setting_y(bctx, "shortcuts_ref", y);
  const float hl = row_highlight_alpha(state, "shortcuts_ref");
  if (hl > 0.01F && is_y_visible(bctx, y - 4.0F, y + 24.0F)) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 28.0F}, 8.0F, th.accent_soft.with_alpha(hl * 0.85F));
  }

  std::string_view cur_group;
  constexpr float kRowH = 40.0F;
  for (const ShortcutSpec& sc : kShortcutSpecs) {
    if (sc.group != cur_group) {
      if (!cur_group.empty()) {
        y += 14.0F;
      }
      cur_group = sc.group;
      draw_section_label(ctx, bctx, x, y, cur_group);
    }

    if (is_y_visible(bctx, y, y + kRowH)) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           x,
                           y,
                           kRowH,
                           sc.action,
                           type::ui,
                           th.text,
                           FontStyle::medium,
                           std::max(40.0F, w - 180.0F),
                           true);
      draw_keycap_combo(ctx, x + w, y + kRowH * 0.5F, std::span<const std::string_view>{sc.keys.data(), sc.key_count});
    }
    y += kRowH;
  }
}

void render_page_about(UiCtx& ctx,
                       const AgentSnapshot& snap,
                       SettingsSheetState& state,
                       const SettingsSheetCallbacks& cbs,
                       SettingsBodyCtx& bctx,
                       float x,
                       float& y,
                       float w) {
  const Theme& th = ctx.theme;
  const RendererInfo& ri = cbs.renderer_info;

  const Rect hero{x, y, w, 66.0F};
  if (is_y_visible(bctx, hero.y, hero.bottom())) {
    draw_card(ctx, hero, 10.0F, false);
    const Rect brand{hero.x + 14.0F, hero.center_y() - 17.0F, 34.0F, 34.0F};
    draw_brand_mark(ctx, brand, 1.0F);
    const float hero_text_w = std::max(40.0F, hero.w - 74.0F);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       hero.x + 60.0F,
                       hero.y + 13.0F,
                       hero_text_w,
                       "Orangutan Desktop",
                       type::title,
                       th.text,
                       FontStyle::semibold);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       hero.x + 60.0F,
                       hero.y + 37.0F,
                       hero_text_w,
                       "Pure C++26 · Vulkan 1.0 SDF Renderer · HarfBuzz + FreeType2 · SQLite FTS5",
                       type::label,
                       th.muted);
  }
  y += hero.h + 16.0F;

  draw_typography_specimen(ctx, bctx, x, y, w);

  note_setting_y(bctx, "diagnostics", y);
  const float diag_hl = row_highlight_alpha(state, "diagnostics");
  if (diag_hl > 0.01F && is_y_visible(bctx, y - 4.0F, y + 24.0F)) {
    ctx.dl.rect(Rect{x - 10.0F, y - 4.0F, w + 20.0F, 28.0F}, 8.0F, th.accent_soft.with_alpha(diag_hl * 0.85F));
  }
  draw_section_label(ctx, bctx, x, y, "Vulkan & atlas diagnostics");

  const std::string gpu_str = ri.device_name.empty() ? std::string{"Vulkan GPU"} : ri.device_name;
  const std::string api_str = ri.api_version.empty() ? std::string{"Vulkan 1.0"} : ri.api_version;
  const std::string drv_str = ri.driver_version.empty() ? std::string{"—"} : ri.driver_version;
  const std::string pres_str = ri.present_mode.empty() ? std::string{"FIFO"} : ri.present_mode;
  const std::string atlas_str = std::format("{} glyphs · {:.1f}% of {}×{}",
                                            ctx.atlas.glyph_count(),
                                            static_cast<double>(ctx.atlas.atlas_utilization()) * 100.0,
                                            ctx.atlas.width(),
                                            ctx.atlas.height());
  const std::string scale_str = std::format("{:.2f}× effective ({:.0f}% zoom)",
                                            static_cast<double>(ctx.dpr),
                                            static_cast<double>(cbs.prefs.ui_zoom) * 100.0);

  struct DiagRow {
    std::string_view key;
    std::string val;
  };
  const std::array<DiagRow, 7> rows{{
      {"GPU device", gpu_str},
      {"Vulkan API / Driver", std::format("{} · driver {}", api_str, drv_str)},
      {"Present mode", std::format("{} (event-driven FrameDemand)", pres_str)},
      {"Validation layer", ri.validation ? "VK_LAYER_KHRONOS_validation active" : "Off"},
      {"Glyph atlas", atlas_str},
      {"Display scale", scale_str},
      {"Runtime",
       std::format("{} · {} workers",
                   snap.demo_mode ? "Local Demo" : snap.computer.connection_mode,
                   std::max(1U, snap.computer.worker_threads))},
  }};

  constexpr float kRowH = 34.0F;
  const float key_w = std::round(std::clamp(w * 0.36F, 80.0F, 160.0F));
  for (const DiagRow& row : rows) {
    if (is_y_visible(bctx, y, y + kRowH)) {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           x,
                           y,
                           kRowH,
                           row.key,
                           type::label,
                           th.subtext,
                           FontStyle::medium,
                           std::max(40.0F, key_w - 8.0F),
                           true);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           x + key_w,
                           y,
                           kRowH,
                           row.val,
                           type::code,
                           th.text,
                           FontStyle::mono,
                           std::max(40.0F, w - key_w),
                           true);
    }
    y += kRowH;
  }

  y += 14.0F;
  float p50 = 0.0F;
  float p95 = 0.0F;
  float max_ms = 0.0F;
  if (!cbs.recent_frame_times_ms.empty()) {
    std::vector<float> sorted(cbs.recent_frame_times_ms.begin(), cbs.recent_frame_times_ms.end());
    std::ranges::sort(sorted);
    p50 = sorted[sorted.size() / 2U];
    p95 = sorted[std::min(sorted.size() - 1U, (sorted.size() * 95U) / 100U)];
    max_ms = sorted.back();
  }

  const std::string stats_str = cbs.recent_frame_times_ms.empty()
                                    ? std::string{"Idle / offscreen"}
                                    : std::format("p50 {:.2f} ms · p95 {:.2f} ms · max {:.2f} ms",
                                                  static_cast<double>(p50),
                                                  static_cast<double>(p95),
                                                  static_cast<double>(max_ms));

  const Rect chart_card{x, y, w, 96.0F};
  if (is_y_visible(bctx, chart_card.y, chart_card.bottom())) {
    draw_card(ctx, chart_card, 10.0F, false);
    const float sw = std::min(chart_card.w * 0.52F, ctx.atlas.measure_text(stats_str, type::meta, FontStyle::mono));
    const float hdr_title_max = std::max(40.0F, chart_card.w - 28.0F - sw - 10.0F);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       chart_card.x + 14.0F,
                       chart_card.y + 10.0F,
                       hdr_title_max,
                       "FRAME TIME (LAST 120 FRAMES)",
                       type::meta,
                       th.muted,
                       FontStyle::semibold);
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       chart_card.x + chart_card.w - 14.0F - sw,
                       chart_card.y + 10.0F,
                       sw,
                       stats_str,
                       type::meta,
                       th.subtext,
                       FontStyle::mono);

    const Rect plot{chart_card.x + 14.0F, chart_card.y + 32.0F, std::max(16.0F, chart_card.w - 28.0F), 50.0F};
    ctx.dl.rect(plot, 6.0F, th.surface);

    if (!cbs.recent_frame_times_ms.empty()) {
      const float ceiling_ms = std::max(16.67F, max_ms * 1.15F);
      const float ref_y = plot.y + plot.h - (16.67F / ceiling_ms) * (plot.h - 6.0F) - 3.0F;
      ctx.dl.divider(plot.x + 4.0F, ref_y, std::max(0.0F, plot.w - 8.0F), th.accent_line.with_alpha(0.55F), 1.0F);

      const std::size_t n = cbs.recent_frame_times_ms.size();
      const float bar_step = std::max(1.0F, (plot.w - 8.0F) / static_cast<float>(std::max<std::size_t>(n, 24U)));
      const float bar_w = std::max(1.5F, bar_step - 1.0F);
      for (std::size_t i = 0U; i < n; ++i) {
        const float ms = cbs.recent_frame_times_ms[i];
        const float norm = std::clamp(ms / ceiling_ms, 0.04F, 1.0F);
        const float bh = norm * (plot.h - 8.0F);
        const float bx = plot.x + 4.0F + static_cast<float>(i) * bar_step;
        const Color col = (ms > 16.67F) ? th.amber : th.accent;
        ctx.dl.rect(Rect{bx, plot.y + plot.h - 4.0F - bh, bar_w, bh}, 1.0F, col.with_alpha(0.82F));
      }
    } else {
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           plot.x + 12.0F,
                           plot.y,
                           plot.h,
                           "Samples populate automatically during interactive frames.",
                           type::meta,
                           th.muted,
                           FontStyle::regular,
                           std::max(24.0F, plot.w - 24.0F),
                           true);
    }
  }
  y += chart_card.h + 14.0F;

  if (is_y_visible(bctx, y, y + 30.0F)) {
    std::uint64_t diag_key = widget_id(gpu_str);
    diag_key = hash_mix(diag_key, widget_id(api_str));
    diag_key = hash_mix(diag_key, widget_id(drv_str));
    diag_key = hash_mix(diag_key, widget_id(pres_str));
    diag_key = hash_mix(diag_key, ri.validation ? 1ULL : 0ULL);
    diag_key = hash_mix(diag_key, widget_id(atlas_str));
    diag_key = hash_mix(diag_key, widget_id(scale_str));
    diag_key = hash_mix(diag_key, widget_id(stats_str));
    if (state.cached_diag_key != diag_key || state.cached_diag_blob.empty()) {
      state.cached_diag_key = diag_key;
      state.cached_diag_blob = std::format("Orangutan Desktop Diagnostics\n"
                                           "GPU: {}\n"
                                           "Vulkan: {} (driver {})\n"
                                           "Present mode: {}\n"
                                           "Validation: {}\n"
                                           "Glyph atlas: {}\n"
                                           "Display scale: {}\n"
                                           "Frame times: {}\n",
                                           gpu_str,
                                           api_str,
                                           drv_str,
                                           pres_str,
                                           ri.validation ? "on" : "off",
                                           atlas_str,
                                           scale_str,
                                           stats_str);
    }
    draw_button(
        ctx,
        Rect{x, y, std::min(152.0F, w), 30.0F},
        "Copy diagnostics",
        ButtonVariant::secondary,
        [&state, copy = ctx.on_copy_text, toast = ctx.on_show_toast]() {
          if (copy) {
            copy(state.cached_diag_blob);
          }
          if (toast) {
            toast("Diagnostics copied");
          }
        },
        IconKind::copy);
  }
  y += 40.0F;
}

}  // namespace orangutan::vkui::settings_detail
