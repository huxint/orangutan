#include "view/files.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ui/widgets.hpp"
#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

constexpr float kSubBarHeight = 38.0F;
constexpr std::size_t kMaxPreviewBytes = 32U * 1024U;
constexpr std::uint64_t kFilesTreeScrollId = widget_id("view.files.tree_scroll");
constexpr std::uint64_t kFilesPreviewScrollId = widget_id("view.files.preview_scroll");
constexpr std::uint64_t kFilesPreviewEnterId = widget_id("view.files.preview_enter");
constexpr std::uint64_t kFilesFilterEditorId = widget_id("view.files.filter");
constexpr std::uint64_t kFilesSplitterId = widget_id("view.files.splitter");

[[nodiscard]] bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
  return a.size() == b.size() &&
         std::ranges::equal(a, b, [](char x, char y) noexcept { return ascii_lower(x) == ascii_lower(y); });
}

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char c : sv)
    out.push_back(ascii_lower(c));
  return out;
}

[[nodiscard]] std::string format_file_size(std::uint64_t bytes) {
  if (bytes < 1024U)
    return std::format("{} B", bytes);
  const double kb = static_cast<double>(bytes) / 1024.0;
  if (kb < 1024.0)
    return kb >= 100.0 ? std::format("{:.0f} KB", kb) : std::format("{:.1f} KB", kb);
  return std::format("{:.1f} MB", kb / 1024.0);
}

struct FileLangInfo {
  std::string_view tag;
  bool is_markdown{false};
};

[[nodiscard]] FileLangInfo detect_file_language(std::string_view rel_path) {
  const std::size_t dot = rel_path.rfind('.');
  const std::size_t slash = rel_path.rfind('/');
  if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
    return {"text", false};
  }
  const std::string ext = to_lower_ascii(rel_path.substr(dot + 1U));
  if (ext == "md" || ext == "markdown")
    return {"md", true};
  if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "hpp" || ext == "hh" || ext == "hxx" || ext == "h" ||
      ext == "c")
    return {"cpp", false};
  if (ext == "lua")
    return {"lua", false};
  if (ext == "json")
    return {"json", false};
  if (ext == "py")
    return {"python", false};
  if (ext == "sh" || ext == "bash" || ext == "zsh")
    return {"bash", false};
  if (ext == "yml" || ext == "yaml")
    return {"yaml", false};
  if (ext == "toml")
    return {"toml", false};
  if (ext == "vert" || ext == "frag" || ext == "glsl" || ext == "comp")
    return {"glsl", false};
  if (ext == "rs")
    return {"rust", false};
  if (ext == "ts" || ext == "tsx")
    return {"ts", false};
  if (ext == "js" || ext == "jsx")
    return {"js", false};
  if (ext == "sql")
    return {"sql", false};
  return {"text", false};
}

[[nodiscard]] Color syntax_color_for(const SyntaxPalette& pal, md::TokenKind kind) noexcept {
  switch (kind) {
    case md::TokenKind::plain:
      return pal.plain;
    case md::TokenKind::keyword:
      return pal.keyword;
    case md::TokenKind::type:
      return pal.type;
    case md::TokenKind::string:
      return pal.string;
    case md::TokenKind::number:
      return pal.number;
    case md::TokenKind::comment:
      return pal.comment;
    case md::TokenKind::function:
      return pal.function;
    case md::TokenKind::operator_tok:
      return pal.operator_tok;
    case md::TokenKind::preprocessor:
      return pal.preprocessor;
  }
  return pal.plain;
}

[[nodiscard]] std::string_view expand_tabs_view(std::string_view sv, std::string& scratch) {
  if (!sv.contains('\t')) {
    return sv;
  }
  scratch.clear();
  scratch.reserve(sv.size() + 8U);
  for (const char c : sv) {
    if (c == '\t') {
      scratch.append("  ");
    } else {
      scratch.push_back(c);
    }
  }
  return scratch;
}

}  // namespace

TextEditor* active_editor(FilesViewState& state, std::uint64_t focus_id) {
  if (focus_id == kFilesFilterEditorId) {
    return &state.filter_editor;
  }
  return state.active_filter_editor(focus_id);
}

void render_files_view(UiCtx& ctx,
                       const std::function<std::string(std::string_view)>& read_file,
                       const AgentSnapshot& snap,
                       Rect area,
                       FilesViewState& state,
                       md::MarkdownCache& md_cache,
                       const std::function<void(std::uint64_t)>& on_set_focus,
                       const std::function<void(const std::string&)>& on_ask_in_chat,
                       const std::function<void(std::string_view)>& on_prefill_prompt,
                       const std::function<void(std::string_view)>& on_open_file) {
  if (area.w <= 40.0F || area.h <= 40.0F) {
    return;
  }

  const Theme& th = ctx.theme;

  bool workspace_refreshed = false;
  if (state.cached_workspace_path != snap.workspace_path) {
    state.cached_workspace_path = snap.workspace_path;
    state.cached_path.clear();
    state.collapsed_dirs.clear();
    workspace_refreshed = true;
  }

  if (state.cached_workspace_files.data() != snap.workspace_files.data()) {
    state.cached_workspace_files = snap.workspace_files;
    workspace_refreshed = true;
    if (!state.collapsed_dirs.empty()) {
      std::unordered_set<std::string_view> live_dirs;
      for (const WorkspaceFileEntry& entry : snap.workspace_files) {
        if (entry.is_dir) {
          live_dirs.insert(entry.rel_path);
        }
      }
      std::erase_if(state.collapsed_dirs, [&live_dirs](const std::string& dir) { return !live_dirs.contains(dir); });
    }
  }

  // Auto-select root README.md first, then nested README.md, else first readable file.
  if (state.selected_path.empty() && !snap.workspace_files.empty()) {
    std::string nested_readme;
    std::string fallback;
    for (const auto& entry : snap.workspace_files) {
      if (entry.is_dir) {
        continue;
      }
      if (iequals_ascii(entry.rel_path, "readme.md")) {
        state.selected_path = entry.rel_path;
        break;
      }
      if (nested_readme.empty() && iequals_ascii(entry.name, "readme.md")) {
        nested_readme = entry.rel_path;
      }
      if (fallback.empty()) {
        fallback = entry.rel_path;
      }
    }
    if (state.selected_path.empty()) {
      state.selected_path = !nested_readme.empty() ? std::move(nested_readme) : std::move(fallback);
    }
  }

  bool file_touched = false;
  if (state.cached_touched_files.data() != snap.touched_files.data()) {
    state.cached_touched_files = snap.touched_files;
    if (!state.selected_path.empty() &&
        std::ranges::contains(snap.touched_files, state.selected_path, &TouchedFileEntry::rel_path)) {
      file_touched = true;
    }
  }

  const FileLangInfo lang = detect_file_language(state.selected_path);
  if (state.selected_path.empty()) {
    state.cached_path.clear();
    state.cached_content.clear();
    state.cached_code_lines.clear();
    state.cached_truncated = false;
  } else {
    const bool path_changed = (state.cached_path != state.selected_path);
    if (path_changed || workspace_refreshed || file_touched) {
      const auto entry_it = std::ranges::find(snap.workspace_files, state.selected_path, &WorkspaceFileEntry::rel_path);
      const WorkspaceFileEntry* selected_entry =
          (entry_it != snap.workspace_files.end() && !entry_it->is_dir) ? &(*entry_it) : nullptr;

      std::string next_content = read_file ? read_file(state.selected_path) : std::string{};
      // `read_workspace_file` caps text previews at `kMaxPreviewBytes` and appends a footer past that offset.
      const bool size_exceeded = (selected_entry != nullptr && selected_entry->size_bytes > kMaxPreviewBytes);
      const bool next_truncated =
          (next_content.size() > kMaxPreviewBytes) || (size_exceeded && next_content.size() >= kMaxPreviewBytes);
      const bool content_changed = path_changed || (next_content != state.cached_content);

      state.cached_content = std::move(next_content);
      state.cached_path = state.selected_path;
      state.cached_truncated = next_truncated;
      if (lang.is_markdown) {
        state.cached_code_lines.clear();
      } else if (content_changed || (state.cached_code_lines.empty() && !state.cached_content.empty())) {
        state.cached_code_lines = md::tokenize_code(state.cached_content, lang.tag);
      }
      if (path_changed) {
        state.preview_scroll.scroll_to(0.0F, true);
      }
    }
  }

  const float min_tree = std::min(190.0F, area.w * 0.35F);
  const float max_tree = std::max(min_tree, std::min(420.0F, area.w - 260.0F));
  const VerticalSplitterSpec split_spec{
      .id = kFilesSplitterId,
      .bounds = area,
      .default_size = 264.0F,
      .min_size = min_tree,
      .max_size = max_tree,
      .anchor_right = false,
  };
  const VerticalSplitterResult split_res = begin_vertical_splitter(ctx, split_spec, state.tree_width, true);
  const float splitter_x = split_res.divider_x;

  const Rect tree_pane{area.x + 10.0F,
                       area.y + 4.0F,
                       std::max(40.0F, splitter_x - area.x - 14.0F),
                       std::max(40.0F, area.h - 14.0F)};
  const Rect preview_pane{splitter_x + 1.0F, area.y, std::max(0.0F, area.x + area.w - (splitter_x + 1.0F)), area.h};

  constexpr float kFilterPad = 10.0F;
  const Rect filter_box{tree_pane.x + kFilterPad,
                        tree_pane.y + kFilterPad,
                        std::max(40.0F, tree_pane.w - kFilterPad * 2.0F),
                        30.0F};
  draw_search_input(ctx,
                    filter_box,
                    state.filter_editor,
                    kFilesFilterEditorId,
                    "Filter…",
                    ctx.active_focus_id == kFilesFilterEditorId,
                    [on_set_focus]() {
                      if (on_set_focus) {
                        on_set_focus(kFilesFilterEditorId);
                      }
                    });

  const float tree_list_y = filter_box.y + filter_box.h + 8.0F;

  const Rect tree_vp{tree_pane.x,
                     tree_list_y,
                     tree_pane.w,
                     std::max(0.0F, tree_pane.y + tree_pane.h - tree_list_y - 4.0F)};
  state.tree_scroll.step(ctx.dt_sec);
  ctx.push_clip(tree_vp);

  const std::string_view filter_q = state.filter_editor.text();
  const bool filtering = !filter_q.empty();

  std::string ancestor_buf;
  auto has_collapsed_ancestor = [&state, &ancestor_buf](std::string_view rel_path) -> bool {
    if (state.collapsed_dirs.empty()) {
      return false;
    }
    std::size_t pos = rel_path.find('/');
    while (pos != std::string_view::npos) {
      ancestor_buf.assign(rel_path.substr(0U, pos));
      if (state.collapsed_dirs.contains(ancestor_buf)) {
        return true;
      }
      pos = rel_path.find('/', pos + 1U);
    }
    return false;
  };

  std::vector<const WorkspaceFileEntry*> visible_entries;
  visible_entries.reserve(snap.workspace_files.size());
  for (const auto& entry : snap.workspace_files) {
    if (filtering) {
      if (entry.is_dir || !icontains(entry.rel_path, filter_q)) {
        continue;
      }
    } else if (has_collapsed_ancestor(entry.rel_path)) {
      continue;
    }
    visible_entries.push_back(&entry);
  }

  constexpr float kRowH = 28.0F;
  float ty = tree_vp.y + 6.0F - state.tree_scroll.scroll_y;
  const float tree_start_y = ty;

  if (visible_entries.empty()) {
    draw_text_ellipsis(ctx.dl,
                       ctx.atlas,
                       tree_vp.x + 14.0F,
                       ty + 8.0F,
                       std::max(40.0F, tree_vp.w - 28.0F),
                       snap.workspace_files.empty() ? "No files" : "No matching files",
                       type::ui,
                       th.muted);
    ty += 34.0F;
  } else {
    for (const WorkspaceFileEntry* ep : visible_entries) {
      const WorkspaceFileEntry& entry = *ep;
      if (ty + kRowH >= tree_vp.y - 4.0F && ty <= tree_vp.y + tree_vp.h + 4.0F) {
        const Rect row_r{tree_vp.x + 6.0F, ty, std::max(20.0F, tree_vp.w - 16.0F), kRowH - 2.0F};
        const bool selected = (!entry.is_dir && entry.rel_path == state.selected_path);
        const bool collapsed = entry.is_dir && state.collapsed_dirs.contains(entry.rel_path);
        const bool hovered = ctx.is_hovered(row_r);

        if (selected) {
          ctx.dl.rect(row_r, 7.0F, th.selected);
        } else if (hovered) {
          ctx.dl.rect(row_r, 7.0F, th.hover.with_alpha(0.68F));
        }

        const float indent = filtering ? 0.0F : std::min(static_cast<float>(entry.depth) * 14.0F, 56.0F);
        float ix = row_r.x + 10.0F + indent;
        if (!filtering && entry.is_dir) {
          ctx.dl.icon(collapsed ? IconKind::chevron_right : IconKind::chevron_down,
                      ix + 2.0F,
                      row_r.center_y(),
                      9.0F,
                      th.muted);
          ix += 11.0F;
        }
        const bool is_md = iequals_ascii(entry.extension, ".md") || iequals_ascii(entry.extension, "md");
        const IconKind ik = entry.is_dir ? IconKind::folder : (is_md ? IconKind::book : IconKind::file_code);
        const Color icon_col = entry.is_dir ? th.amber : (selected ? th.accent : th.muted);
        ctx.dl.icon(ik, ix + 6.0F, row_r.center_y(), 13.0F, icon_col);

        std::string size_str;
        float size_w = 0.0F;
        if (!entry.is_dir) {
          size_str = format_file_size(entry.size_bytes);
          size_w = ctx.atlas.measure_text(size_str, type::meta, FontStyle::regular) + 8.0F;
        }

        const std::string_view label = filtering ? std::string_view{entry.rel_path} : std::string_view{entry.name};
        const Color text_col = selected ? th.selected_text : (entry.is_dir ? th.subtext : th.text);
        const FontStyle style = (selected || entry.is_dir) ? FontStyle::medium : FontStyle::regular;

        draw_text_centered_y(ctx.dl,
                             ctx.atlas,
                             ix + 18.0F,
                             row_r.y,
                             row_r.h,
                             label,
                             type::label,
                             text_col,
                             style,
                             std::max(24.0F, row_r.x + row_r.w - (ix + 18.0F) - size_w - 6.0F),
                             true);

        if (entry.is_dir) {
          ctx.add_hit(
              row_r,
              [&state, path = entry.rel_path]() {
                if (state.collapsed_dirs.contains(path)) {
                  state.collapsed_dirs.erase(path);
                } else {
                  state.collapsed_dirs.insert(path);
                }
              },
              CursorKind::pointer);
        } else {
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               row_r.x + row_r.w - size_w,
                               row_r.y,
                               row_r.h,
                               size_str,
                               type::meta,
                               th.muted);
          ctx.add_hit(
              row_r,
              [&state, motion = ctx.motion, path = entry.rel_path]() {
                if (state.selected_path != path) {
                  state.selected_path = path;
                  state.preview_scroll.scroll_to(0.0F, true);
                  if (motion != nullptr) {
                    motion->snap_spring(kFilesPreviewEnterId, 0.0F);
                  }
                }
              },
              CursorKind::pointer);
        }
      }
      ty += kRowH;
    }
  }

  ty += 12.0F;
  ctx.pop_clip();

  state.tree_scroll.set_bounds(ty - tree_start_y + 6.0F, tree_vp.h);
  ctx.register_scroll_region(tree_vp, &state.tree_scroll);
  draw_scrollbar(ctx, tree_vp, state.tree_scroll, kFilesTreeScrollId);

  if (preview_pane.w > 40.0F) {
    if (state.selected_path.empty()) {
      const std::string_view hint = "No file selected";
      const float hw = ctx.atlas.measure_text(hint, type::ui, FontStyle::regular);
      draw_text(ctx.dl,
                ctx.atlas,
                preview_pane.center_x() - hw * 0.5F,
                preview_pane.center_y() - 6.0F,
                hint,
                type::ui,
                th.muted);
    } else {
      const Rect phead{preview_pane.x, preview_pane.y, preview_pane.w, kSubBarHeight};
      const Rect pvp{preview_pane.x,
                     phead.y + kSubBarHeight,
                     preview_pane.w,
                     std::max(0.0F, preview_pane.h - kSubBarHeight)};

      const ContentColumn md_col =
          lang.is_markdown
              ? smooth_content_column(ctx, widget_id("files.preview.col_x"), pvp, 820.0F, 16.0F, 40.0F, 12.0F)
              : ContentColumn{.x = phead.x + 14.0F, .w = std::max(40.0F, phead.w - 28.0F)};
      const float md_w = std::max(120.0F, md_col.w);
      const float md_x = std::round(md_col.x);
      const float head_left = lang.is_markdown ? md_x : (phead.x + 14.0F);
      const float head_right = lang.is_markdown ? (md_x + md_w) : (phead.x + phead.w - 14.0F);
      const float head_w = std::max(40.0F, head_right - head_left);

      constexpr float kCopyBtnW = 76.0F;
      const float ask_btn_w =
          std::max(114.0F, std::ceil(ctx.atlas.measure_text("Ask in Chat", type::label, FontStyle::medium) + 46.0F));
      const bool show_ask_btn = static_cast<bool>(on_ask_in_chat) && head_w >= 340.0F;
      const float ask_reserve = show_ask_btn ? (ask_btn_w + 8.0F) : 0.0F;
      const float trunc_w = state.cached_truncated ? 92.0F : 0.0F;
      const float right_reserve = kCopyBtnW + ask_reserve + trunc_w + 14.0F;

      ctx.dl.icon(lang.is_markdown ? IconKind::book : IconKind::file_code,
                  head_left + 7.0F,
                  phead.center_y(),
                  13.5F,
                  th.muted);
      draw_text_centered_y(ctx.dl,
                           ctx.atlas,
                           head_left + 20.0F,
                           phead.y,
                           phead.h,
                           state.selected_path,
                           type::ui,
                           th.text,
                           FontStyle::medium,
                           std::max(40.0F, head_w - 20.0F - right_reserve),
                           true);

      float rx = head_right;
      rx -= kCopyBtnW;
      draw_button(
          ctx,
          Rect{rx, phead.y + (kSubBarHeight - 26.0F) * 0.5F, kCopyBtnW, 26.0F},
          "Copy",
          ButtonVariant::secondary,
          [&state, copy_fn = ctx.on_copy_text, toast_fn = ctx.on_show_toast]() {
            if (copy_fn) {
              copy_fn(state.cached_content);
            }
            if (toast_fn) {
              toast_fn("Copied");
            }
          },
          IconKind::copy);

      if (show_ask_btn) {
        rx -= 8.0F + ask_btn_w;
        draw_button(
            ctx,
            Rect{rx, phead.y + (kSubBarHeight - 26.0F) * 0.5F, ask_btn_w, 26.0F},
            "Ask in Chat",
            ButtonVariant::secondary,
            [ask_cb = on_ask_in_chat, path = state.selected_path]() {
              if (ask_cb) {
                ask_cb(path);
              }
            },
            IconKind::chat);
      }

      if (state.cached_truncated && head_w > 420.0F) {
        draw_badge(ctx, rx - 86.0F, phead.center_y() - 9.0F, "32 KB cap", th.amber_soft, th.amber, type::meta);
      }

      state.preview_scroll.step(ctx.dt_sec);
      ctx.push_clip(pvp);

      const float enter_t = std::clamp(ctx.spring(kFilesPreviewEnterId, 1.0F, kSpringCrisp), 0.0F, 1.0F);
      const float enter_dy = (1.0F - enter_t) * 5.0F;
      const float prev_op = ctx.dl.opacity();
      if (enter_t < 0.999F) {
        ctx.dl.set_opacity(prev_op * (0.55F + 0.45F * enter_t));
      }

      float content_h = 0.0F;

      if (state.cached_content.empty()) {
        draw_text(ctx.dl,
                  ctx.atlas,
                  pvp.x + 24.0F,
                  pvp.y + 20.0F + enter_dy,
                  "Empty file",
                  type::ui,
                  th.muted,
                  FontStyle::italic);
        content_h = 56.0F;
      } else if (lang.is_markdown) {
        const float md_y = pvp.y + 20.0F + enter_dy - state.preview_scroll.scroll_y;
        md::MarkdownStyle md_style = md::MarkdownStyle::for_agent(th);
        md_style.soft_break_as_newline = false;
        const md::InteractiveHooks md_hooks{
            .on_send_prompt = {},
            .on_prefill_prompt = on_prefill_prompt,
            .on_open_file = on_open_file,
            .on_focus_filter = on_set_focus,
            .allow_send_actions = false,
        };
        const std::uint64_t epoch_before = state.md_state.epoch;
        const float rendered_h = md::render_interactive_markdown(ctx,
                                                                 md_cache,
                                                                 state.cached_content,
                                                                 md_style,
                                                                 md_x,
                                                                 md_y,
                                                                 md_w,
                                                                 widget_id("files.md", widget_id(state.selected_path)),
                                                                 state.md_state,
                                                                 &state.preview_scroll,
                                                                 20.0F,
                                                                 md_hooks);
        if (state.md_state.epoch != epoch_before) {
          ctx.request_frame(FrameDemand::active);
        }
        content_h = rendered_h + 44.0F;
      } else {
        constexpr float kCodeFontSize = type::code;
        constexpr float kLineH = 19.5F;
        constexpr float kPadTop = 12.0F;
        constexpr float kPadBottom = 24.0F;
        constexpr float kGutterW = 52.0F;

        const Rect code_card{pvp.x + 12.0F,
                             pvp.y + 4.0F,
                             std::max(60.0F, pvp.w - 24.0F),
                             std::max(40.0F, pvp.h - 14.0F)};
        ctx.dl.rect(code_card, 10.0F, th.code_bg);
        ctx.dl.rect_radii(Rect{code_card.x, code_card.y, kGutterW, code_card.h},
                          10.0F,
                          0.0F,
                          0.0F,
                          10.0F,
                          th.code_header);

        const std::size_t line_count = state.cached_code_lines.size();
        content_h = kPadTop + static_cast<float>(line_count) * kLineH + kPadBottom;

        const float scroll_y = state.preview_scroll.scroll_y;
        const std::size_t first_line =
            scroll_y > kPadTop ? static_cast<std::size_t>((scroll_y - kPadTop) / kLineH) : 0U;
        const std::size_t max_visible = static_cast<std::size_t>(std::ceil(code_card.h / kLineH)) + 2U;
        const std::size_t end_line = std::min(line_count, first_line + max_visible);

        const Rect code_clip{code_card.x + kGutterW + 2.0F,
                             code_card.y,
                             std::max(10.0F, code_card.w - kGutterW - 14.0F),
                             code_card.h};

        ctx.push_clip(code_card);
        std::array<char, 24> line_num_buf{};
        for (std::size_t li = first_line; li < end_line; ++li) {
          const float line_y = code_card.y + kPadTop + static_cast<float>(li) * kLineH - scroll_y;
          const auto [end_ptr, ec] =
              std::to_chars(line_num_buf.data(), line_num_buf.data() + line_num_buf.size(), li + 1U);
          const std::string_view line_num =
              (ec == std::errc{})
                  ? std::string_view{line_num_buf.data(), static_cast<std::size_t>(end_ptr - line_num_buf.data())}
                  : std::string_view{};
          const float num_w = ctx.atlas.measure_text(line_num, type::meta, FontStyle::mono);
          draw_text_centered_y(ctx.dl,
                               ctx.atlas,
                               code_card.x + kGutterW - 10.0F - num_w,
                               line_y,
                               kLineH,
                               line_num,
                               type::meta,
                               th.muted,
                               FontStyle::mono);
        }

        ctx.push_clip(code_clip);
        const float code_origin_x = code_card.x + kGutterW + 12.0F;
        const float code_max_x = code_clip.x + code_clip.w;
        std::string tab_scratch;
        for (std::size_t li = first_line; li < end_line; ++li) {
          const float line_y = code_card.y + kPadTop + static_cast<float>(li) * kLineH - scroll_y;
          float tx = code_origin_x;
          for (const md::CodeToken& tok : state.cached_code_lines[li].tokens) {
            const std::string_view tok_text = tok.slice(state.cached_content);
            if (tok_text.empty() || tx >= code_max_x) {
              continue;
            }
            const std::string_view clean = expand_tabs_view(tok_text, tab_scratch);
            const Color col = syntax_color_for(th.syntax, tok.kind);
            tx +=
                draw_text_centered_y(ctx.dl, ctx.atlas, tx, line_y, kLineH, clean, kCodeFontSize, col, FontStyle::mono);
          }
        }
        ctx.pop_clip();
        ctx.pop_clip();
      }

      ctx.dl.set_opacity(prev_op);
      if (lang.is_markdown) {
        draw_scroll_fade(ctx.dl, pvp, th.surface, state.preview_scroll.scroll_y, 16.0F);
      }
      ctx.pop_clip();

      state.preview_scroll.set_bounds(content_h, pvp.h);
      ctx.register_scroll_region(pvp, &state.preview_scroll);
      draw_scrollbar(ctx, pvp, state.preview_scroll, kFilesPreviewScrollId);
    }
  }

  draw_vertical_splitter(ctx, split_spec, split_res, true);
}

}  // namespace orangutan::vkui
