#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "doc/markdown_ast.hpp"
#include "doc/markdown_render.hpp"
#include "model/types.hpp"
#include "ui/text_editor.hpp"
#include "ui/ui_ctx.hpp"

namespace orangutan::vkui {

/// Persistent UI state for the Workspace Files Explorer & syntax-highlighted preview view.
struct FilesViewState {
  ScrollState tree_scroll{};
  ScrollState preview_scroll{};
  TextEditor filter_editor{true};
  std::string selected_path{};
  std::string cached_path{};
  std::string cached_content{};
  bool cached_truncated{false};
  std::vector<md::CodeLine> cached_code_lines{};
  std::unordered_set<std::string> collapsed_dirs{};
  std::string cached_workspace_path{};
  SharedVec<WorkspaceFileEntry> cached_workspace_files{};
  SharedVec<TouchedFileEntry> cached_touched_files{};
  float tree_width{264.0F};
  md::DocInteractionState md_state{};

  /// Return the active Markdown table filter TextEditor matching focus_id, or nullptr.
  [[nodiscard]] TextEditor* active_filter_editor(std::uint64_t focus_id) noexcept {
    return md_state.active_filter_editor(focus_id);
  }
};

/// Render the 2-pane Workspace Files Explorer with live Markdown and syntax-highlighted code preview.
void render_files_view(UiCtx& ctx,
                       const std::function<std::string(std::string_view)>& read_file,
                       const AgentSnapshot& snap,
                       Rect area,
                       FilesViewState& state,
                       md::MarkdownCache& md_cache,
                       const std::function<void(std::uint64_t)>& on_set_focus,
                       const std::function<void(const std::string&)>& on_ask_in_chat = {},
                       const std::function<void(std::string_view)>& on_prefill_prompt = {},
                       const std::function<void(std::string_view)>& on_open_file = {});

/// Return the active TextEditor matching focus_id in the Files view, or nullptr if none matches.
[[nodiscard]] TextEditor* active_editor(FilesViewState& state, std::uint64_t focus_id);

}  // namespace orangutan::vkui
