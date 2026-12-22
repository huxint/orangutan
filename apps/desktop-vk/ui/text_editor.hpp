#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace orangutan::vkui {

/// Step backward by one UTF-8 code point from byte_offset, clamped to [0, text.size()].
[[nodiscard]] std::size_t utf8_prev_codepoint(std::string_view text, std::size_t byte_offset) noexcept;

/// Step forward by one UTF-8 code point from byte_offset, clamped to [0, text.size()].
[[nodiscard]] std::size_t utf8_next_codepoint(std::string_view text, std::size_t byte_offset) noexcept;

/// Clamp an arbitrary byte offset to a valid UTF-8 code point boundary in [0, text.size()].
[[nodiscard]] std::size_t utf8_clamp_boundary(std::string_view text, std::size_t byte_offset) noexcept;

/// Half-open byte range [start, end) within a UTF-8 buffer.
struct ByteRange {
  std::size_t start{0};
  std::size_t end{0};

  [[nodiscard]] constexpr std::size_t size() const noexcept {
    return end - start;
  }

  [[nodiscard]] constexpr bool empty() const noexcept {
    return start == end;
  }

  [[nodiscard]] constexpr bool operator==(const ByteRange&) const noexcept = default;
};

/// Line and code-point column coordinates for a byte offset in a text buffer.
struct LineCol {
  std::size_t line{0};
  std::size_t col{0};
  std::size_t line_start{0};
  std::size_t line_end{0};

  [[nodiscard]] constexpr bool operator==(const LineCol&) const noexcept = default;
};

/// Pure value/state UTF-8 multi-line (or single-line) text editor state machine.
class TextEditor {
public:
  static constexpr std::size_t MAX_UNDO_DEPTH = 128;

  explicit TextEditor(bool single_line = false) noexcept;

  // Configuration and state inspection.
  void set_single_line(bool single_line);
  [[nodiscard]] bool is_single_line() const noexcept {
    return single_line_;
  }

  [[nodiscard]] std::string_view text() const noexcept {
    return text_;
  }
  [[nodiscard]] bool empty() const noexcept {
    return text_.empty();
  }
  [[nodiscard]] std::size_t size() const noexcept {
    return text_.size();
  }
  [[nodiscard]] std::uint64_t text_gen() const noexcept {
    return text_gen_;
  }

  /// Pure STL cached wrapped-line entry shared between layout measurement and painting.
  struct CachedWrappedLine {
    std::string text;
    std::size_t byte_start{0};
    std::size_t byte_end{0};
    float width{0.0F};
  };

  /// Returns cached wrapped lines when `(text_gen, include_composition, max_width, font_size, dpr)` match.
  [[nodiscard]] const std::vector<CachedWrappedLine>* cached_wrap(bool include_composition,
                                                                  float max_width,
                                                                  float font_size,
                                                                  float dpr) const noexcept;

  /// Populates the wrapped-line cache for the current `text_gen()` and returns the stored lines.
  const std::vector<CachedWrappedLine>& store_wrap_cache(bool include_composition,
                                                         float max_width,
                                                         float font_size,
                                                         float dpr,
                                                         std::vector<CachedWrappedLine> lines) const;

  void set_text(std::string_view utf8, bool reset_history = true);
  void clear();
  void reset() noexcept;

  // Caret and selection inspection.
  [[nodiscard]] std::size_t cursor() const noexcept {
    return cursor_;
  }
  [[nodiscard]] std::size_t anchor() const noexcept {
    return anchor_;
  }
  [[nodiscard]] bool has_selection() const noexcept {
    return anchor_ != cursor_;
  }
  [[nodiscard]] std::size_t selection_start() const noexcept {
    return anchor_ < cursor_ ? anchor_ : cursor_;
  }
  [[nodiscard]] std::size_t selection_end() const noexcept {
    return anchor_ > cursor_ ? anchor_ : cursor_;
  }
  [[nodiscard]] ByteRange selection_range() const noexcept {
    return ByteRange{.start = selection_start(), .end = selection_end()};
  }
  [[nodiscard]] std::string_view selected_text() const noexcept;

  [[nodiscard]] LineCol cursor_line_col() const noexcept;
  [[nodiscard]] LineCol byte_to_line_col(std::size_t byte_offset) const noexcept;
  [[nodiscard]] std::size_t line_count() const noexcept;

  // Text mutations.
  void insert_text(std::string_view utf8);
  void paste(std::string_view utf8);
  bool insert_newline();
  bool backspace();
  bool delete_forward();
  bool delete_word_left();
  bool delete_word_right();
  bool delete_selection();

  // Caret navigation and selection manipulation.
  void move_left(bool extend_selection = false) noexcept;
  void move_right(bool extend_selection = false) noexcept;
  void move_word_left(bool extend_selection = false) noexcept;
  void move_word_right(bool extend_selection = false) noexcept;
  void move_home(bool extend_selection = false) noexcept;
  void move_end(bool extend_selection = false) noexcept;
  void move_up(bool extend_selection = false) noexcept;
  void move_down(bool extend_selection = false) noexcept;
  void move_doc_start(bool extend_selection = false) noexcept;
  void move_doc_end(bool extend_selection = false) noexcept;

  void select_all() noexcept;
  void clear_selection() noexcept;
  void set_cursor(std::size_t byte_offset, bool extend_selection = false) noexcept;
  void set_selection(std::size_t anchor_byte, std::size_t cursor_byte) noexcept;
  void click_at(std::size_t byte_offset, bool shift_held = false) noexcept;
  void drag_to(std::size_t byte_offset) noexcept;

  // Bounded undo / redo history.
  bool undo();
  bool redo();
  void commit_undo_boundary() noexcept;
  [[nodiscard]] bool can_undo() const noexcept {
    return !undo_stack_.empty();
  }
  [[nodiscard]] bool can_redo() const noexcept {
    return !redo_stack_.empty();
  }
  [[nodiscard]] std::size_t undo_depth() const noexcept {
    return undo_stack_.size();
  }
  [[nodiscard]] std::size_t redo_depth() const noexcept {
    return redo_stack_.size();
  }

  // IME pre-edit composition support.
  void set_composition(std::string_view preedit);
  void clear_composition() noexcept;
  [[nodiscard]] bool has_composition() const noexcept {
    return !composition_.empty();
  }
  [[nodiscard]] std::string_view composition() const noexcept {
    return composition_;
  }
  [[nodiscard]] std::string display_text() const;
  [[nodiscard]] ByteRange composition_range() const noexcept;
  [[nodiscard]] std::size_t display_cursor() const noexcept;

private:
  struct Snapshot {
    std::string text;
    std::size_t cursor{0};
    std::size_t anchor{0};
  };

  enum class EditGroup : std::uint8_t {
    none = 0,
    insert_char,
  };

  struct WrapCache {
    std::uint64_t text_gen{0U};
    bool include_composition{false};
    float max_width{-1.0F};
    float font_size{0.0F};
    float dpr{0.0F};
    std::vector<CachedWrappedLine> lines;
  };

  [[nodiscard]] std::string normalize_input(std::string_view utf8) const;
  void push_undo_snapshot();
  void clear_composition_internal() noexcept;
  void erase_range_internal(std::size_t start, std::size_t end);
  void finish_navigation(std::size_t next_cursor, bool extend_selection, bool preserve_preferred_col) noexcept;

  std::string text_;
  std::size_t cursor_{0};
  std::size_t anchor_{0};
  std::optional<std::size_t> preferred_col_;
  bool single_line_{false};

  std::string composition_;
  std::uint64_t text_gen_{1U};
  EditGroup last_edit_group_{EditGroup::none};
  std::deque<Snapshot> undo_stack_;
  std::deque<Snapshot> redo_stack_;
  mutable WrapCache wrap_cache_;
};

}  // namespace orangutan::vkui
