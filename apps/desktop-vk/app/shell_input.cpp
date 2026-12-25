#include "app/shell.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "view/draw.hpp"

namespace orangutan::vkui {
namespace {

bool close_doc_table_filter(md::DocInteractionState& ds) noexcept {
  if (!ds.active_filter_block.has_value()) {
    return false;
  }
  const std::size_t bi = *ds.active_filter_block;
  ds.filter_editor.clear();
  static_cast<void>(ds.update_block(bi, [](md::BlockUiState& st) {
    st.filter_open = false;
    st.filter_query.clear();
  }));
  ds.active_filter_block.reset();
  return true;
}

}  // namespace

TextEditor* DesktopApp::active_editor_ptr() noexcept {
  if (palette_state_.open) {
    return &palette_state_.editor;
  }
  if (settings_open_) {
    return active_editor(settings_state_, active_focus_id_);
  }
  if (active_focus_id_ == 0ULL) {
    return nullptr;
  }
  if (sidebar_effectively_open()) {
    if (TextEditor* sb_ed = active_editor(sidebar_state_, active_focus_id_); sb_ed != nullptr) {
      return sb_ed;
    }
  }
  switch (view_) {
    case NavView::chat:
      return active_editor(chat_state_, active_focus_id_);
    case NavView::agents:
      return active_editor(agents_state_, active_focus_id_);
    case NavView::tasks:
      return active_editor(tasks_state_, active_focus_id_);
    case NavView::memory:
      return active_editor(memory_state_, active_focus_id_);
    case NavView::routines:
      return active_editor(routines_state_, active_focus_id_);
    case NavView::files:
      return active_editor(files_state_, active_focus_id_);
    case NavView::usage:
      return nullptr;
  }
  return nullptr;
}

bool DesktopApp::close_active_table_filter() noexcept {
  switch (view_) {
    case NavView::chat: {
      for (auto& [_, entry] : chat_state_.msg_cache) {
        if (entry.doc_state.active_filter_editor(active_focus_id_) != nullptr) {
          static_cast<void>(close_doc_table_filter(entry.doc_state));
          active_focus_id_ = kChatComposerFocusId;
          return true;
        }
      }
      for (auto& [_, entry] : chat_state_.msg_cache) {
        if (close_doc_table_filter(entry.doc_state)) {
          return true;
        }
      }
      return false;
    }
    case NavView::files: {
      const bool focused = (active_focus_id_ == files_state_.md_state.filter_focus_id());
      if (close_doc_table_filter(files_state_.md_state)) {
        if (focused) {
          active_focus_id_ = 0ULL;
        }
        return true;
      }
      return false;
    }
    case NavView::memory: {
      const bool focused = (active_focus_id_ == memory_state_.md_state.filter_focus_id());
      if (close_doc_table_filter(memory_state_.md_state)) {
        if (focused) {
          active_focus_id_ = 0ULL;
        }
        return true;
      }
      return false;
    }
    case NavView::tasks: {
      const bool focused = (active_focus_id_ == tasks_state_.detail_md_state.filter_focus_id());
      if (close_doc_table_filter(tasks_state_.detail_md_state)) {
        if (focused) {
          active_focus_id_ = 0ULL;
        }
        return true;
      }
      return false;
    }
    case NavView::agents:
    case NavView::routines:
    case NavView::usage:
      return false;
  }
  return false;
}

void DesktopApp::copy_latest_assistant_message() {
  const auto snap_ptr = bridge_.snapshot();
  if (!snap_ptr) {
    return;
  }
  for (const auto& msg : std::views::reverse(snap_ptr->messages)) {
    if (!msg.is_user && !msg.text.empty()) {
      if (on_set_clipboard_) {
        on_set_clipboard_(msg.text);
      }
      show_toast("Copied latest response");
      return;
    }
  }
}

void DesktopApp::scroll_active_view_page(float pages) {
  auto scroll_vp = [pages](ScrollState& st) {
    const float page_px = std::max(180.0F, st.last_viewport_h > 0.5F ? st.last_viewport_h * 0.85F : 320.0F);
    st.scroll_by(-pages * page_px);
  };
  switch (view_) {
    case NavView::chat:
      scroll_vp(chat_state_.scroll);
      break;
    case NavView::agents:
      scroll_vp(agents_state_.scroll);
      break;
    case NavView::usage:
      scroll_vp(usage_state_.scroll);
      break;
    case NavView::tasks:
      scroll_vp(tasks_state_.detail_scroll);
      break;
    case NavView::memory:
      scroll_vp(memory_state_.scroll);
      break;
    case NavView::routines:
      scroll_vp(routines_state_.scroll);
      break;
    case NavView::files:
      scroll_vp(files_state_.preview_scroll);
      break;
  }
}

void DesktopApp::on_mouse_move(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
}

void DesktopApp::on_mouse_down(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
  mouse_press_x_ = x;
  mouse_press_y_ = y;
  mouse_down_ = true;
  pending_mouse_pressed_ = true;
  drag_started_during_press_ = false;

  const float dt_click = time_sec_ - last_click_time_sec_;
  const float dist = std::hypot(x - last_click_x_, y - last_click_y_);
  if (dt_click >= 0.0F && dt_click <= 0.35F && dist <= 6.0F) {
    pending_double_click_ = true;
    last_click_time_sec_ = -10.0F;
  } else {
    pending_double_click_ = false;
    last_click_time_sec_ = time_sec_;
    last_click_x_ = x;
    last_click_y_ = y;
  }
}

void DesktopApp::on_mouse_up(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
  mouse_down_ = false;
  pending_mouse_released_ = true;
  mouse_release_x_ = x;
  mouse_release_y_ = y;
}

void DesktopApp::on_right_click(float x, float y) {
  mouse_x_ = x;
  mouse_y_ = y;
  sidebar_state_.account_menu_open = false;
  context_menu_open_ = false;
  context_menu_items_.clear();
  for (const auto& target : std::views::reverse(last_context_menus_)) {
    if (target.rect.contains(x, y) && target.build_items) {
      auto items = target.build_items();
      if (!items.empty()) {
        context_menu_items_ = std::move(items);
        context_menu_x_ = x;
        context_menu_y_ = y;
        context_menu_open_ = true;
        last_frame_demand_ = FrameDemand::active;
      }
      break;
    }
  }
}

void DesktopApp::on_middle_click(float x, float y, std::string_view primary_text) {
  mouse_x_ = x;
  mouse_y_ = y;
  if (primary_text.empty()) {
    return;
  }
  on_paste(primary_text);
  last_frame_demand_ = FrameDemand::active;
}

void DesktopApp::on_file_dropped(std::string_view host_path) {
  if (host_path.empty()) {
    return;
  }
  const auto snap = bridge_.snapshot();
  if (!snap || snap->workspace_path.empty()) {
    return;
  }
  std::error_code root_ec;
  const auto ws_root = std::filesystem::weakly_canonical(std::filesystem::path{snap->workspace_path}, root_ec);
  std::error_code target_ec;
  const auto target = std::filesystem::weakly_canonical(std::filesystem::path{host_path}, target_ec);
  std::error_code dir_ec;
  if (root_ec || target_ec || std::filesystem::is_directory(target, dir_ec) || dir_ec) {
    show_toast("Drop a workspace file to attach it");
    return;
  }
  std::error_code rel_ec;
  const auto rel = std::filesystem::relative(target, ws_root, rel_ec);
  // Inspect path components rather than string prefix so workspace files like "..notes.md" are accepted.
  const bool escapes_workspace =
      rel_ec || rel.empty() || rel.is_absolute() ||
      std::ranges::any_of(rel, [](const std::filesystem::path& part) { return part == ".."; });
  const std::string rel_str = rel.generic_string();
  if (escapes_workspace || rel_str.empty() || rel_str == ".") {
    show_toast("File is outside the current workspace");
    return;
  }
  if (!std::ranges::contains(chat_state_.attached_files, rel_str)) {
    if (chat_state_.attached_files.size() >= 4U) {
      chat_state_.attached_files.erase(chat_state_.attached_files.begin());
    }
    chat_state_.attached_files.push_back(rel_str);
  }
  set_view(NavView::chat);
  active_focus_id_ = kChatComposerFocusId;
  show_toast(std::format("Attached {}", target.filename().string()));
  last_frame_demand_ = FrameDemand::active;
}

void DesktopApp::on_window_geometry_changed(int width, int height, bool maximized) noexcept {
  if (!persist_preferences_) {
    return;
  }
  bool changed = false;
  if (prefs_.window_maximized != maximized) {
    prefs_.window_maximized = maximized;
    changed = true;
  }
  if (!maximized && width > 0 && height > 0) {
    const auto w = static_cast<std::uint32_t>(width);
    const auto h = static_cast<std::uint32_t>(height);
    if (PrefBounds::kWindowWidth.contains(w) && PrefBounds::kWindowHeight.contains(h) &&
        (prefs_.window_width != w || prefs_.window_height != h)) {
      prefs_.window_width = w;
      prefs_.window_height = h;
      changed = true;
    }
  }
  if (changed) {
    mark_prefs_dirty();
  }
}

void DesktopApp::on_mouse_leave() noexcept {
  if (!mouse_down_ && active_drag_id_ == 0ULL) {
    mouse_x_ = -1.0F;
    mouse_y_ = -1.0F;
  }
}

void DesktopApp::on_mouse_wheel(float dy, float dx) {
  pending_wheel_dy_ += dy;
  pending_wheel_dx_ += dx;
}

void DesktopApp::on_modifiers_changed(bool shift_down) noexcept {
  shift_down_ = shift_down;
}

void DesktopApp::on_window_focus_changed(bool focused) noexcept {
  window_focused_ = focused;
  if (!focused && !mouse_down_ && active_drag_id_ == 0ULL) {
    mouse_x_ = -1.0F;
    mouse_y_ = -1.0F;
  }
}

void DesktopApp::on_text_input(std::string_view utf8) {
  if (utf8.empty()) {
    return;
  }
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && !modal_open() && view_ == NavView::chat) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->insert_text(utf8);
  }
}

void DesktopApp::on_text_editing(std::string_view composition) {
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && !modal_open() && view_ == NavView::chat && !composition.empty()) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->set_composition(composition);
  }
}

void DesktopApp::on_paste(std::string_view utf8) {
  if (utf8.empty()) {
    return;
  }
  TextEditor* ed = active_editor_ptr();
  if (ed == nullptr && !modal_open() && view_ == NavView::chat) {
    active_focus_id_ = kChatComposerFocusId;
    ed = &chat_state_.composer;
  }
  if (ed != nullptr) {
    ed->paste(utf8);
  }
}

void DesktopApp::on_key_down(const KeyEvent& ev) {
  shift_down_ = ev.shift;

  if (ev.code == KeyCode::f11) {
    if (on_toggle_fullscreen_) {
      on_toggle_fullscreen_();
    }
    return;
  }

  // Global shortcuts: Ctrl+K, Ctrl+,, Ctrl+Q, Ctrl+W, Ctrl+Shift+T, Ctrl+=/-/0
  if (ev.ctrl && !ev.alt && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
    if (!ev.shift && c == 'q') {
      if (on_window_close_) {
        on_window_close_();
      }
      return;
    }
    if (!ev.shift && c == 'w') {
      if (context_menu_open_) {
        context_menu_open_ = false;
      } else if (palette_state_.open) {
        close_command_palette();
      } else if (settings_open_) {
        close_settings();
      } else if (active_drawer_ != OverlayDrawer::none) {
        active_drawer_ = OverlayDrawer::none;
      } else if (view_ == NavView::chat && inspector_visible_) {
        inspector_visible_ = false;
        chat_state_.inspector_open = false;
        mark_prefs_dirty();
      }
      return;
    }
    if (!ev.shift && c == 'k') {
      if (palette_state_.open) {
        close_command_palette();
      } else {
        open_command_palette();
      }
      return;
    }
    if (!ev.shift && c == ',') {
      if (settings_open_) {
        close_settings();
      } else {
        open_settings(settings_state_.active_page);
      }
      return;
    }
    if (ev.shift && c == 't') {
      set_dark_mode(!dark_mode_);
      show_toast(dark_mode_ ? "Dark mode" : "Light mode");
      return;
    }
    if (!ev.shift && (c == '=' || c == '+')) {
      set_ui_zoom(step_ui_zoom(prefs_.ui_zoom, +1));
      show_toast(std::format("Zoom {}%", static_cast<int>(std::lround(prefs_.ui_zoom * 100.0F))));
      return;
    }
    if (!ev.shift && c == '-') {
      set_ui_zoom(step_ui_zoom(prefs_.ui_zoom, -1));
      show_toast(std::format("Zoom {}%", static_cast<int>(std::lround(prefs_.ui_zoom * 100.0F))));
      return;
    }
    if (!ev.shift && c == '0') {
      set_ui_zoom(1.0F);
      show_toast("Zoom 100%");
      return;
    }
  }

  // Modal Command Palette keyboard navigation
  if (palette_state_.open) {
    if (ev.code == KeyCode::escape) {
      close_command_palette();
      return;
    }
    if (ev.code == KeyCode::up || ev.code == KeyCode::down || ev.code == KeyCode::enter || ev.code == KeyCode::tab) {
      const auto snap_ptr = bridge_.snapshot();
      if (!snap_ptr) {
        return;
      }
      const std::string q = trim_copy(palette_state_.editor.text());
      const CommandPaletteCallbacks pcbs = make_palette_callbacks();
      std::vector<PaletteEntry> entries = build_palette_entries(*snap_ptr, q, pcbs, palette_state_.recent_ids);
      const int n = static_cast<int>(entries.size());
      if (n > 0) {
        palette_state_.selected_idx = std::clamp(palette_state_.selected_idx, 0, n - 1);
        if (ev.code == KeyCode::up || (ev.code == KeyCode::tab && ev.shift)) {
          palette_state_.selected_idx = (palette_state_.selected_idx - 1 + n) % n;
          palette_state_.scroll_to_selected = true;
          return;
        }
        if (ev.code == KeyCode::down || (ev.code == KeyCode::tab && !ev.shift)) {
          palette_state_.selected_idx = (palette_state_.selected_idx + 1) % n;
          palette_state_.scroll_to_selected = true;
          return;
        }
        if (ev.code == KeyCode::enter) {
          auto& chosen = entries[static_cast<std::size_t>(palette_state_.selected_idx)];
          std::string eid = chosen.id;
          std::function<void()> act = std::move(chosen.action);
          std::erase(palette_state_.recent_ids, eid);
          palette_state_.recent_ids.insert(palette_state_.recent_ids.begin(), std::move(eid));
          if (palette_state_.recent_ids.size() > 6U) {
            palette_state_.recent_ids.resize(6U);
          }
          close_command_palette();
          if (act) {
            act();
          }
          return;
        }
      }
      return;
    }
    if (ev.code == KeyCode::page_up) {
      palette_state_.scroll.scroll_by(-180.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      palette_state_.scroll.scroll_by(180.0F);
      return;
    }
  } else if (settings_open_) {
    if (ev.code == KeyCode::escape) {
      if (settings_state_.model_dropdown_open) {
        settings_state_.model_dropdown_open = false;
      } else if (!settings_state_.search_editor.empty()) {
        settings_state_.search_editor.clear();
      } else {
        close_settings();
      }
      return;
    }
    if (ev.code == KeyCode::page_up) {
      settings_state_.body_scroll.scroll_by(-240.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      settings_state_.body_scroll.scroll_by(240.0F);
      return;
    }
  } else {
    // Workspace navigation shortcuts
    if (ev.ctrl && !ev.alt) {
      const char c = ascii_lower(ev.ch);
      if (!ev.shift && ev.code == KeyCode::character) {
        switch (c) {
          case '1':
            set_view(NavView::chat);
            return;
          case '2':
            set_view(NavView::tasks);
            return;
          case '3':
            set_view(NavView::agents);
            return;
          case '4':
            set_view(NavView::files);
            return;
          case '5':
            set_view(NavView::memory);
            return;
          case '6':
            set_view(NavView::usage);
            return;
          case 'n':
            start_new_chat();
            return;
          case 'b':
            toggle_sidebar();
            return;
          case 'i':
            toggle_inspector();
            return;
          case 'f':
            if (view_ == NavView::chat) {
              chat_state_.search_open = true;
              active_focus_id_ = kChatSearchFocusId;
              return;
            }
            if (view_ == NavView::files) {
              active_focus_id_ = kFilesFilterFocusId;
              return;
            }
            if (view_ == NavView::memory) {
              active_focus_id_ = kMemorySearchFocusId;
              return;
            }
            if (sidebar_effectively_open()) {
              sidebar_state_.search_open = true;
              active_focus_id_ = kSidebarSearchFocusId;
              return;
            }
            break;
          default:
            break;
        }
      }
      if (ev.shift && ev.code == KeyCode::character && c == 'c') {
        if (text_selection_.has_selection() && !text_selection_.selected_text.empty()) {
          if (on_set_clipboard_) {
            on_set_clipboard_(text_selection_.selected_text);
          }
          show_toast("Copied selection");
        } else if (TextEditor* ed = active_editor_ptr(); ed != nullptr && ed->has_selection()) {
          if (on_set_clipboard_) {
            on_set_clipboard_(ed->selected_text());
          }
          show_toast("Copied selection");
        } else {
          copy_latest_assistant_message();
        }
        return;
      }
    }

    // Layered Escape dismissal
    if (ev.code == KeyCode::escape) {
      if (context_menu_open_) {
        context_menu_open_ = false;
        return;
      }
      if (sidebar_state_.account_menu_open) {
        sidebar_state_.account_menu_open = false;
        return;
      }
      if (!sidebar_state_.renaming_conv_id.empty()) {
        sidebar_state_.renaming_conv_id.clear();
        sidebar_state_.rename_editor.clear();
        active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
        return;
      }
      if (sidebar_state_.creating_channel) {
        sidebar_state_.creating_channel = false;
        sidebar_state_.new_channel_editor.clear();
        active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
        return;
      }
      if (sidebar_state_.search_open) {
        sidebar_state_.search_open = false;
        sidebar_state_.search_editor.clear();
        active_focus_id_ = (view_ == NavView::chat) ? kChatComposerFocusId : 0ULL;
        return;
      }
      if (active_drawer_ != OverlayDrawer::none) {
        active_drawer_ = OverlayDrawer::none;
        return;
      }
      if (view_ == NavView::chat) {
        if (chat_state_.model_menu_open) {
          chat_state_.model_menu_open = false;
          return;
        }
        if (chat_state_.quick_prompt_menu_open) {
          chat_state_.quick_prompt_menu_open = false;
          return;
        }
        if (chat_state_.search_open) {
          chat_state_.search_open = false;
          chat_state_.search_editor.clear();
          active_focus_id_ = kChatComposerFocusId;
          return;
        }
        if (!chat_state_.replying_to_sender.empty() || !chat_state_.replying_to_text.empty()) {
          chat_state_.replying_to_sender.clear();
          chat_state_.replying_to_text.clear();
          return;
        }
      } else if (view_ == NavView::agents && agents_state_.editing_agent.has_value()) {
        agents_state_.editing_agent.reset();
        return;
      } else if (view_ == NavView::tasks && tasks_state_.creating_task) {
        tasks_state_.creating_task = false;
        return;
      } else if (view_ == NavView::memory && memory_state_.creating_note) {
        memory_state_.creating_note = false;
        memory_state_.editing_note_id.clear();
        memory_state_.editing_original_scope.clear();
        return;
      } else if (view_ == NavView::routines && routines_state_.creating_routine) {
        routines_state_.creating_routine = false;
        return;
      }
      if (close_active_table_filter()) {
        last_frame_demand_ = FrameDemand::active;
        return;
      }
      if (const auto snap = bridge_.snapshot(); snap && snap->busy) {
        dispatch(StopActiveTurnIntent{});
      }
      return;
    }

    if (ev.code == KeyCode::page_up) {
      scroll_active_view_page(1.0F);
      return;
    }
    if (ev.code == KeyCode::page_down) {
      scroll_active_view_page(-1.0F);
      return;
    }
  }

  // Focused TextEditor editing or read-only Markdown selection copy / select-all
  TextEditor* ed = active_editor_ptr();
  if (ev.ctrl && !ev.alt && !ev.shift && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
    if (c == 'c' && (ed == nullptr || !ed->has_selection()) && text_selection_.has_selection()) {
      if (on_set_clipboard_) {
        on_set_clipboard_(text_selection_.selected_text);
      }
      show_toast("Copied selection");
      return;
    }
    if (c == 'a' && ed == nullptr && text_selection_.doc_key != 0ULL) {
      text_selection_.select_all_pending = true;
      return;
    }
  }
  if (ed == nullptr) {
    return;
  }

  if (ev.ctrl && !ev.alt && ev.code == KeyCode::character) {
    const char c = ascii_lower(ev.ch);
    if (c == 'a' && !ev.shift) {
      ed->select_all();
      return;
    }
    if (c == 'c' && !ev.shift) {
      if (ed->has_selection() && on_set_clipboard_) {
        on_set_clipboard_(ed->selected_text());
      }
      return;
    }
    if (c == 'x' && !ev.shift) {
      if (ed->has_selection()) {
        if (on_set_clipboard_) {
          on_set_clipboard_(ed->selected_text());
        }
        ed->delete_selection();
      }
      return;
    }
    if (c == 'v' && !ev.shift) {
      if (on_get_clipboard_) {
        const std::string clip = on_get_clipboard_();
        if (!clip.empty()) {
          ed->paste(clip);
        }
      }
      return;
    }
    if (c == 'z') {
      if (ev.shift) {
        ed->redo();
      } else {
        ed->undo();
      }
      return;
    }
    if (c == 'y' && !ev.shift) {
      ed->redo();
      return;
    }
  }

  switch (ev.code) {
    case KeyCode::left:
      if (ev.ctrl) {
        ed->move_word_left(ev.shift);
      } else {
        ed->move_left(ev.shift);
      }
      break;
    case KeyCode::right:
      if (ev.ctrl) {
        ed->move_word_right(ev.shift);
      } else {
        ed->move_right(ev.shift);
      }
      break;
    case KeyCode::up:
      ed->move_up(ev.shift);
      break;
    case KeyCode::down:
      ed->move_down(ev.shift);
      break;
    case KeyCode::home:
      if (ev.ctrl) {
        ed->move_doc_start(ev.shift);
      } else {
        ed->move_home(ev.shift);
      }
      break;
    case KeyCode::end:
      if (ev.ctrl) {
        ed->move_doc_end(ev.shift);
      } else {
        ed->move_end(ev.shift);
      }
      break;
    case KeyCode::backspace:
      if (ev.ctrl) {
        ed->delete_word_left();
      } else {
        ed->backspace();
      }
      break;
    case KeyCode::del:
      if (ev.ctrl) {
        ed->delete_word_right();
      } else {
        ed->delete_forward();
      }
      break;
    case KeyCode::tab:
      if (active_focus_id_ == kMemoryNewTitleFocusId) {
        set_focus(kMemoryNewBodyFocusId);
      } else if (active_focus_id_ == kMemoryNewBodyFocusId && ev.shift) {
        set_focus(kMemoryNewTitleFocusId);
      } else if (active_focus_id_ == kRoutineNewTitleFocusId) {
        set_focus(kRoutineNewTriggerFocusId);
      } else if (active_focus_id_ == kRoutineNewTriggerFocusId && ev.shift) {
        set_focus(kRoutineNewTitleFocusId);
      } else if (active_focus_id_ == kAgentsNameEditorId) {
        set_focus(kAgentsHandbookEditorId);
      } else if (active_focus_id_ == kAgentsHandbookEditorId && ev.shift) {
        set_focus(kAgentsNameEditorId);
      } else if (!ed->is_single_line()) {
        ed->insert_text("  ");
      }
      break;
    case KeyCode::enter:
      if (ed->has_composition()) {
        break;
      }
      if (active_focus_id_ == kChatComposerFocusId) {
        const std::string raw_draft = trim_copy(chat_state_.composer.text());
        if (!ev.shift && !ev.ctrl && raw_draft.starts_with('/') && !raw_draft.contains('\n')) {
          chat_state_.composer.clear();
          run_slash_command(raw_draft);
          break;
        }
        const bool should_send = (prefs_.send_key == SendKey::ctrl_enter) ? ev.ctrl : !ev.shift;
        if (!should_send) {
          ed->insert_newline();
        } else {
          if (auto intent = take_chat_composer_submission(chat_state_, false)) {
            dispatch(*intent);
          }
        }
      } else if (active_focus_id_ == kSidebarNewChannelFocusId) {
        submit_new_channel();
      } else if (active_focus_id_ == kSidebarRenameFocusId) {
        commit_sidebar_rename();
      } else if (active_focus_id_ == kTasksNewTitleFocusId) {
        const std::string title = trim_copy(tasks_state_.new_task_title.text());
        if (!title.empty()) {
          const auto snap = bridge_.snapshot();
          dispatch(AddCodingThreadIntent{
              .title = title,
              .assignee = snap ? snap->lead_companion : CompanionId::oran,
          });
          tasks_state_.new_task_title.clear();
          tasks_state_.creating_task = false;
        }
      } else if (active_focus_id_ == kRoutineNewTitleFocusId || active_focus_id_ == kRoutineNewTriggerFocusId) {
        const std::string title = trim_copy(routines_state_.routine_title.text());
        if (!title.empty()) {
          const std::string trig = trim_copy(routines_state_.routine_trigger.text());
          dispatch(AddRoutineIntent{
              .title = title,
              .trigger_desc = trig.empty() ? "Manual or scheduled check" : trig,
              .schedule_label = "Manual",
          });
          routines_state_.routine_title.clear();
          routines_state_.routine_trigger.clear();
          routines_state_.creating_routine = false;
        }
      } else if (active_focus_id_ == kReminderTitleFocusId) {
        const std::string title = trim_copy(routines_state_.reminder_title.text());
        if (!title.empty()) {
          constexpr std::array<std::int64_t, 3> kDelayMs{
              30LL * 60LL * 1000LL,
              2LL * 60LL * 60LL * 1000LL,
              24LL * 60LL * 60LL * 1000LL,
          };
          const int idx = std::clamp(routines_state_.reminder_delay_idx, 0, 2);
          const auto now_ms =
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                  .count();
          dispatch(AddReminderIntent{
              .title = title,
              .due_at_ms = now_ms + kDelayMs[static_cast<std::size_t>(idx)],
          });
          routines_state_.reminder_title.clear();
        }
      } else if ((active_focus_id_ == kMemoryNewTitleFocusId ||
                  (active_focus_id_ == kMemoryNewBodyFocusId && ev.ctrl)) &&
                 memory_state_.creating_note) {
        const std::string title = trim_copy(memory_state_.title_editor.text());
        const std::string body = trim_copy(memory_state_.body_editor.text());
        if (!title.empty() && !body.empty()) {
          const std::string scope = (memory_state_.new_scope_idx == 1) ? "shared" : "personal";
          if (!memory_state_.editing_note_id.empty()) {
            dispatch(UpdateMemoryNoteIntent{
                .id = memory_state_.editing_note_id,
                .title = title,
                .body = body,
                .scope = scope,
                .old_scope = memory_state_.editing_original_scope,
            });
          } else {
            dispatch(AddMemoryNoteIntent{
                .title = title,
                .body = body,
                .scope = scope,
                .toast_message = "Note saved",
            });
          }
          memory_state_.title_editor.clear();
          memory_state_.body_editor.clear();
          memory_state_.editing_note_id.clear();
          memory_state_.editing_original_scope.clear();
          memory_state_.creating_note = false;
        }
      } else if (!ed->is_single_line()) {
        ed->insert_newline();
      }
      break;
    case KeyCode::none:
    case KeyCode::page_up:
    case KeyCode::page_down:
    case KeyCode::escape:
    case KeyCode::f11:
    case KeyCode::character:
      break;
  }
}

}  // namespace orangutan::vkui
