#include "ui/text_editor.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

namespace orangutan::vkui {

namespace {

[[nodiscard]] constexpr bool is_utf8_continuation(unsigned char byte) noexcept {
  return (byte & 0xC0U) == 0x80U;
}

struct DecodedCodepoint {
  char32_t cp{0};
  std::size_t len{1};
};

[[nodiscard]] DecodedCodepoint decode_utf8_at(std::string_view text, std::size_t pos) noexcept {
  if (pos >= text.size()) {
    return DecodedCodepoint{.cp = 0, .len = 0};
  }
  const unsigned char b0 = static_cast<unsigned char>(text[pos]);
  if (b0 < 0x80U) {
    return DecodedCodepoint{.cp = static_cast<char32_t>(b0), .len = 1};
  }
  if ((b0 & 0xE0U) == 0xC0U && pos + 1 < text.size()) {
    const unsigned char b1 = static_cast<unsigned char>(text[pos + 1]);
    if (is_utf8_continuation(b1)) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x1FU) << 6U) | static_cast<char32_t>(b1 & 0x3FU);
      return DecodedCodepoint{.cp = cp, .len = 2};
    }
  }
  if ((b0 & 0xF0U) == 0xE0U && pos + 2 < text.size()) {
    const unsigned char b1 = static_cast<unsigned char>(text[pos + 1]);
    const unsigned char b2 = static_cast<unsigned char>(text[pos + 2]);
    if (is_utf8_continuation(b1) && is_utf8_continuation(b2)) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x0FU) << 12U) | (static_cast<char32_t>(b1 & 0x3FU) << 6U) |
                          static_cast<char32_t>(b2 & 0x3FU);
      return DecodedCodepoint{.cp = cp, .len = 3};
    }
  }
  if ((b0 & 0xF8U) == 0xF0U && pos + 3 < text.size()) {
    const unsigned char b1 = static_cast<unsigned char>(text[pos + 1]);
    const unsigned char b2 = static_cast<unsigned char>(text[pos + 2]);
    const unsigned char b3 = static_cast<unsigned char>(text[pos + 3]);
    if (is_utf8_continuation(b1) && is_utf8_continuation(b2) && is_utf8_continuation(b3)) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x07U) << 18U) | (static_cast<char32_t>(b1 & 0x3FU) << 12U) |
                          (static_cast<char32_t>(b2 & 0x3FU) << 6U) | static_cast<char32_t>(b3 & 0x3FU);
      return DecodedCodepoint{.cp = cp, .len = 4};
    }
  }
  return DecodedCodepoint{.cp = 0xFFFDU, .len = 1};
}

enum class CharClass : std::uint8_t {
  newline = 0,
  space,
  word,
  cjk,
  punctuation,
};

[[nodiscard]] constexpr bool is_cjk_codepoint(char32_t cp) noexcept {
  return (cp >= 0x3040U && cp <= 0x30FFU) ||  // Hiragana + Katakana
         (cp >= 0x3400U && cp <= 0x4DBFU) ||  // CJK Extension A
         (cp >= 0x4E00U && cp <= 0x9FFFU) ||  // CJK Unified Ideographs
         (cp >= 0xAC00U && cp <= 0xD7AFU) ||  // Hangul Syllables
         (cp >= 0xF900U && cp <= 0xFAFFU) ||  // CJK Compatibility Ideographs
         (cp >= 0x20000U && cp <= 0x2FA1FU);  // CJK Extensions B-F
}

[[nodiscard]] constexpr CharClass classify_codepoint(char32_t cp) noexcept {
  if (cp == U'\n') {
    return CharClass::newline;
  }
  if (cp == U' ' || cp == U'\t' || cp == U'\v' || cp == U'\f' || cp == 0x00A0U || cp == 0x3000U) {
    return CharClass::space;
  }
  if ((cp >= U'a' && cp <= U'z') || (cp >= U'A' && cp <= U'Z') || (cp >= U'0' && cp <= U'9') || cp == U'_') {
    return CharClass::word;
  }
  if (is_cjk_codepoint(cp)) {
    return CharClass::cjk;
  }
  // Extended Latin / Cyrillic / Greek / Arabic / Hebrew letters.
  if ((cp >= 0x00C0U && cp <= 0x024FU) || (cp >= 0x0370U && cp <= 0x052FU) || (cp >= 0x0590U && cp <= 0x06FFU)) {
    return CharClass::word;
  }
  return CharClass::punctuation;
}

[[nodiscard]] std::size_t line_start_of(std::string_view text, std::size_t pos) noexcept {
  pos = std::min(pos, text.size());
  while (pos > 0 && text[pos - 1] != '\n') {
    --pos;
  }
  return pos;
}

[[nodiscard]] std::size_t line_end_of(std::string_view text, std::size_t pos) noexcept {
  pos = std::min(pos, text.size());
  while (pos < text.size() && text[pos] != '\n') {
    ++pos;
  }
  return pos;
}

[[nodiscard]] std::size_t count_codepoints_between(std::string_view text, std::size_t start, std::size_t end) noexcept {
  std::size_t count = 0;
  std::size_t pos = std::min(start, text.size());
  const std::size_t limit = std::min(end, text.size());
  while (pos < limit) {
    pos = utf8_next_codepoint(text, pos);
    ++count;
  }
  return count;
}

[[nodiscard]] std::size_t advance_codepoints_on_line(std::string_view text,
                                                     std::size_t line_start,
                                                     std::size_t line_end,
                                                     std::size_t target_col) noexcept {
  std::size_t pos = line_start;
  std::size_t col = 0;
  while (pos < line_end && col < target_col) {
    pos = utf8_next_codepoint(text, pos);
    ++col;
  }
  return std::min(pos, line_end);
}

[[nodiscard]] std::size_t find_word_left(std::string_view text, std::size_t pos) noexcept {
  pos = utf8_clamp_boundary(text, pos);
  if (pos == 0) {
    return 0;
  }

  // If immediately after a newline, cross that single newline.
  if (text[pos - 1] == '\n') {
    return pos - 1;
  }

  // Skip horizontal whitespace to the left.
  while (pos > 0) {
    const std::size_t prev = utf8_prev_codepoint(text, pos);
    const CharClass cls = classify_codepoint(decode_utf8_at(text, prev).cp);
    if (cls != CharClass::space) {
      break;
    }
    pos = prev;
  }
  if (pos == 0 || text[pos - 1] == '\n') {
    return pos;
  }

  // Skip a contiguous run of the same non-space character class.
  const std::size_t first_prev = utf8_prev_codepoint(text, pos);
  const CharClass run_class = classify_codepoint(decode_utf8_at(text, first_prev).cp);
  pos = first_prev;
  while (pos > 0) {
    const std::size_t prev = utf8_prev_codepoint(text, pos);
    if (classify_codepoint(decode_utf8_at(text, prev).cp) != run_class) {
      break;
    }
    pos = prev;
  }
  return pos;
}

[[nodiscard]] std::size_t find_word_right(std::string_view text, std::size_t pos) noexcept {
  pos = utf8_clamp_boundary(text, pos);
  if (pos >= text.size()) {
    return text.size();
  }

  if (text[pos] == '\n') {
    return pos + 1;
  }

  // Skip horizontal whitespace to the right first.
  while (pos < text.size()) {
    const DecodedCodepoint dec = decode_utf8_at(text, pos);
    if (classify_codepoint(dec.cp) != CharClass::space) {
      break;
    }
    pos += dec.len;
  }
  if (pos >= text.size() || text[pos] == '\n') {
    return pos;
  }

  // Skip a contiguous run of the same non-space character class.
  const DecodedCodepoint first = decode_utf8_at(text, pos);
  const CharClass run_class = classify_codepoint(first.cp);
  pos += first.len;
  while (pos < text.size()) {
    const DecodedCodepoint dec = decode_utf8_at(text, pos);
    if (classify_codepoint(dec.cp) != run_class) {
      break;
    }
    pos += dec.len;
  }
  return pos;
}

[[nodiscard]] bool is_single_coalescible_char(std::string_view utf8) noexcept {
  if (utf8.empty()) {
    return false;
  }
  const DecodedCodepoint dec = decode_utf8_at(utf8, 0);
  if (dec.len != utf8.size()) {
    return false;
  }
  const CharClass cls = classify_codepoint(dec.cp);
  return cls != CharClass::space && cls != CharClass::newline;
}

}  // namespace

std::size_t utf8_prev_codepoint(std::string_view text, std::size_t byte_offset) noexcept {
  std::size_t pos = std::min(byte_offset, text.size());
  if (pos == 0) {
    return 0;
  }
  --pos;
  std::size_t steps = 0;
  while (pos > 0 && is_utf8_continuation(static_cast<unsigned char>(text[pos])) && steps < 3) {
    --pos;
    ++steps;
  }
  return pos;
}

std::size_t utf8_next_codepoint(std::string_view text, std::size_t byte_offset) noexcept {
  std::size_t pos = std::min(byte_offset, text.size());
  if (pos >= text.size()) {
    return text.size();
  }
  const DecodedCodepoint dec = decode_utf8_at(text, pos);
  return std::min(pos + dec.len, text.size());
}

std::size_t utf8_clamp_boundary(std::string_view text, std::size_t byte_offset) noexcept {
  std::size_t pos = std::min(byte_offset, text.size());
  if (pos == 0 || pos == text.size()) {
    return pos;
  }
  std::size_t steps = 0;
  while (pos > 0 && is_utf8_continuation(static_cast<unsigned char>(text[pos])) && steps < 3) {
    --pos;
    ++steps;
  }
  return pos;
}

TextEditor::TextEditor(bool single_line) noexcept : single_line_(single_line) {}

void TextEditor::set_single_line(bool single_line) {
  single_line_ = single_line;
  if (single_line_) {
    const std::string normalized = normalize_input(text_);
    if (normalized != text_) {
      text_ = normalized;
      cursor_ = utf8_clamp_boundary(text_, std::min(cursor_, text_.size()));
      anchor_ = utf8_clamp_boundary(text_, std::min(anchor_, text_.size()));
      preferred_col_.reset();
      ++text_gen_;
    }
    if (!composition_.empty()) {
      const std::string norm_comp = normalize_input(composition_);
      if (norm_comp != composition_) {
        composition_ = norm_comp;
        ++text_gen_;
      }
    }
  }
}

const std::vector<TextEditor::CachedWrappedLine>* TextEditor::cached_wrap(bool include_composition,
                                                                          float max_width,
                                                                          float font_size,
                                                                          float dpr) const noexcept {
  if (wrap_cache_.text_gen != text_gen_ || wrap_cache_.include_composition != include_composition ||
      wrap_cache_.lines.empty() || std::abs(wrap_cache_.max_width - max_width) >= 0.01F ||
      std::abs(wrap_cache_.font_size - font_size) >= 0.01F || std::abs(wrap_cache_.dpr - dpr) >= 0.005F) {
    return nullptr;
  }
  return &wrap_cache_.lines;
}

const std::vector<TextEditor::CachedWrappedLine>& TextEditor::store_wrap_cache(
    bool include_composition,
    float max_width,
    float font_size,
    float dpr,
    std::vector<CachedWrappedLine> lines) const {
  wrap_cache_.text_gen = text_gen_;
  wrap_cache_.include_composition = include_composition;
  wrap_cache_.max_width = max_width;
  wrap_cache_.font_size = font_size;
  wrap_cache_.dpr = dpr;
  wrap_cache_.lines = std::move(lines);
  return wrap_cache_.lines;
}

void TextEditor::set_text(std::string_view utf8, bool reset_history) {
  const std::string normalized = normalize_input(utf8);
  clear_composition_internal();
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  if (reset_history) {
    undo_stack_.clear();
    redo_stack_.clear();
  } else if (normalized != text_) {
    push_undo_snapshot();
  }
  if (normalized != text_) {
    text_ = normalized;
    ++text_gen_;
  }
  cursor_ = text_.size();
  anchor_ = cursor_;
}

void TextEditor::clear() {
  clear_composition_internal();
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  if (text_.empty()) {
    cursor_ = 0;
    anchor_ = 0;
    return;
  }
  push_undo_snapshot();
  text_.clear();
  ++text_gen_;
  cursor_ = 0;
  anchor_ = 0;
}

void TextEditor::reset() noexcept {
  if (!text_.empty() || !composition_.empty()) {
    ++text_gen_;
  }
  text_.clear();
  cursor_ = 0;
  anchor_ = 0;
  preferred_col_.reset();
  composition_.clear();
  last_edit_group_ = EditGroup::none;
  undo_stack_.clear();
  redo_stack_.clear();
}

std::string_view TextEditor::selected_text() const noexcept {
  if (!has_selection()) {
    return {};
  }
  const std::size_t start = selection_start();
  const std::size_t end = selection_end();
  return std::string_view(text_).substr(start, end - start);
}

LineCol TextEditor::cursor_line_col() const noexcept {
  return byte_to_line_col(cursor_);
}

LineCol TextEditor::byte_to_line_col(std::size_t byte_offset) const noexcept {
  const std::size_t pos = utf8_clamp_boundary(text_, byte_offset);
  const std::size_t ls = line_start_of(text_, pos);
  const std::size_t le = line_end_of(text_, pos);
  const std::size_t line = static_cast<std::size_t>(std::ranges::count(std::string_view(text_).substr(0, ls), '\n'));
  const std::size_t col = count_codepoints_between(text_, ls, pos);
  return LineCol{.line = line, .col = col, .line_start = ls, .line_end = le};
}

std::size_t TextEditor::line_count() const noexcept {
  return 1U + static_cast<std::size_t>(std::ranges::count(text_, '\n'));
}

void TextEditor::insert_text(std::string_view utf8) {
  clear_composition_internal();
  const std::string normalized = normalize_input(utf8);
  if (normalized.empty()) {
    return;
  }

  const bool had_selection = has_selection();
  const bool coalesce = !had_selection && is_single_coalescible_char(normalized);

  if (!coalesce || last_edit_group_ != EditGroup::insert_char) {
    push_undo_snapshot();
  } else {
    redo_stack_.clear();
  }

  if (had_selection) {
    erase_range_internal(selection_start(), selection_end());
  }

  text_.insert(cursor_, normalized);
  ++text_gen_;
  cursor_ += normalized.size();
  anchor_ = cursor_;
  preferred_col_.reset();
  last_edit_group_ = coalesce ? EditGroup::insert_char : EditGroup::none;
}

void TextEditor::paste(std::string_view utf8) {
  clear_composition_internal();
  const std::string normalized = normalize_input(utf8);
  if (normalized.empty()) {
    return;
  }
  push_undo_snapshot();
  if (has_selection()) {
    erase_range_internal(selection_start(), selection_end());
  }
  text_.insert(cursor_, normalized);
  ++text_gen_;
  cursor_ += normalized.size();
  anchor_ = cursor_;
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
}

bool TextEditor::insert_newline() {
  clear_composition_internal();
  if (single_line_) {
    return false;
  }
  push_undo_snapshot();
  if (has_selection()) {
    erase_range_internal(selection_start(), selection_end());
  }
  text_.insert(cursor_, 1, '\n');
  ++text_gen_;
  ++cursor_;
  anchor_ = cursor_;
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

bool TextEditor::delete_selection() {
  clear_composition_internal();
  if (!has_selection()) {
    return false;
  }
  push_undo_snapshot();
  erase_range_internal(selection_start(), selection_end());
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

bool TextEditor::backspace() {
  clear_composition_internal();
  if (has_selection()) {
    return delete_selection();
  }
  if (cursor_ == 0) {
    return false;
  }
  const std::size_t prev = utf8_prev_codepoint(text_, cursor_);
  push_undo_snapshot();
  erase_range_internal(prev, cursor_);
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

bool TextEditor::delete_forward() {
  clear_composition_internal();
  if (has_selection()) {
    return delete_selection();
  }
  if (cursor_ >= text_.size()) {
    return false;
  }
  const std::size_t next = utf8_next_codepoint(text_, cursor_);
  push_undo_snapshot();
  erase_range_internal(cursor_, next);
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

bool TextEditor::delete_word_left() {
  clear_composition_internal();
  if (has_selection()) {
    return delete_selection();
  }
  if (cursor_ == 0) {
    return false;
  }
  const std::size_t target = find_word_left(text_, cursor_);
  if (target == cursor_) {
    return false;
  }
  push_undo_snapshot();
  erase_range_internal(target, cursor_);
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

bool TextEditor::delete_word_right() {
  clear_composition_internal();
  if (has_selection()) {
    return delete_selection();
  }
  if (cursor_ >= text_.size()) {
    return false;
  }
  const std::size_t target = find_word_right(text_, cursor_);
  if (target == cursor_) {
    return false;
  }
  push_undo_snapshot();
  erase_range_internal(cursor_, target);
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

void TextEditor::move_left(bool extend_selection) noexcept {
  clear_composition_internal();
  if (!extend_selection && has_selection()) {
    finish_navigation(selection_start(), false, false);
    return;
  }
  finish_navigation(utf8_prev_codepoint(text_, cursor_), extend_selection, false);
}

void TextEditor::move_right(bool extend_selection) noexcept {
  clear_composition_internal();
  if (!extend_selection && has_selection()) {
    finish_navigation(selection_end(), false, false);
    return;
  }
  finish_navigation(utf8_next_codepoint(text_, cursor_), extend_selection, false);
}

void TextEditor::move_word_left(bool extend_selection) noexcept {
  clear_composition_internal();
  finish_navigation(find_word_left(text_, cursor_), extend_selection, false);
}

void TextEditor::move_word_right(bool extend_selection) noexcept {
  clear_composition_internal();
  finish_navigation(find_word_right(text_, cursor_), extend_selection, false);
}

void TextEditor::move_home(bool extend_selection) noexcept {
  clear_composition_internal();
  finish_navigation(line_start_of(text_, cursor_), extend_selection, false);
}

void TextEditor::move_end(bool extend_selection) noexcept {
  clear_composition_internal();
  finish_navigation(line_end_of(text_, cursor_), extend_selection, false);
}

void TextEditor::move_up(bool extend_selection) noexcept {
  clear_composition_internal();
  const std::size_t base = (!extend_selection && has_selection()) ? selection_start() : cursor_;

  // Use cached soft-wrapped visual lines when valid and multi-line so Up moves one visual row at a time.
  if (!single_line_ && wrap_cache_.text_gen == text_gen_ && !wrap_cache_.include_composition &&
      wrap_cache_.lines.size() > 1U) {
    const auto& lines = wrap_cache_.lines;
    std::size_t cur_idx = 0U;
    for (std::size_t i = 0U; i < lines.size(); ++i) {
      if (base >= lines[i].byte_start && base <= lines[i].byte_end) {
        cur_idx = i;
      }
    }
    const std::size_t col = preferred_col_.value_or(count_codepoints_between(text_, lines[cur_idx].byte_start, base));
    preferred_col_ = col;
    if (cur_idx == 0U) {
      finish_navigation(base, extend_selection, true);
      return;
    }
    const auto& prev = lines[cur_idx - 1U];
    const std::size_t next = advance_codepoints_on_line(text_, prev.byte_start, prev.byte_end, col);
    finish_navigation(next, extend_selection, true);
    return;
  }

  const std::size_t cur_ls = line_start_of(text_, base);
  const std::size_t col = preferred_col_.value_or(count_codepoints_between(text_, cur_ls, base));
  preferred_col_ = col;

  if (cur_ls == 0) {
    finish_navigation(base, extend_selection, true);
    return;
  }
  const std::size_t prev_le = cur_ls - 1;
  const std::size_t prev_ls = line_start_of(text_, prev_le);
  const std::size_t next = advance_codepoints_on_line(text_, prev_ls, prev_le, col);
  finish_navigation(next, extend_selection, true);
}

void TextEditor::move_down(bool extend_selection) noexcept {
  clear_composition_internal();
  const std::size_t base = (!extend_selection && has_selection()) ? selection_end() : cursor_;

  // Use cached soft-wrapped visual lines when valid and multi-line so Down moves one visual row at a time.
  if (!single_line_ && wrap_cache_.text_gen == text_gen_ && !wrap_cache_.include_composition &&
      wrap_cache_.lines.size() > 1U) {
    const auto& lines = wrap_cache_.lines;
    std::size_t cur_idx = 0U;
    for (std::size_t i = 0U; i < lines.size(); ++i) {
      if (base >= lines[i].byte_start && base <= lines[i].byte_end) {
        cur_idx = i;
      }
    }
    const std::size_t col = preferred_col_.value_or(count_codepoints_between(text_, lines[cur_idx].byte_start, base));
    preferred_col_ = col;
    if (cur_idx + 1U >= lines.size()) {
      finish_navigation(base, extend_selection, true);
      return;
    }
    const auto& nxt = lines[cur_idx + 1U];
    const std::size_t next = advance_codepoints_on_line(text_, nxt.byte_start, nxt.byte_end, col);
    finish_navigation(next, extend_selection, true);
    return;
  }

  const std::size_t cur_ls = line_start_of(text_, base);
  const std::size_t cur_le = line_end_of(text_, base);
  const std::size_t col = preferred_col_.value_or(count_codepoints_between(text_, cur_ls, base));
  preferred_col_ = col;

  if (cur_le >= text_.size()) {
    finish_navigation(base, extend_selection, true);
    return;
  }
  const std::size_t next_ls = cur_le + 1;
  const std::size_t next_le = line_end_of(text_, next_ls);
  const std::size_t next = advance_codepoints_on_line(text_, next_ls, next_le, col);
  finish_navigation(next, extend_selection, true);
}

void TextEditor::move_doc_start(bool extend_selection) noexcept {
  clear_composition_internal();
  finish_navigation(0, extend_selection, false);
}

void TextEditor::move_doc_end(bool extend_selection) noexcept {
  clear_composition_internal();
  finish_navigation(text_.size(), extend_selection, false);
}

void TextEditor::select_all() noexcept {
  clear_composition_internal();
  anchor_ = 0;
  cursor_ = text_.size();
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
}

void TextEditor::clear_selection() noexcept {
  anchor_ = cursor_;
  last_edit_group_ = EditGroup::none;
}

void TextEditor::set_cursor(std::size_t byte_offset, bool extend_selection) noexcept {
  clear_composition_internal();
  finish_navigation(utf8_clamp_boundary(text_, byte_offset), extend_selection, false);
}

void TextEditor::set_selection(std::size_t anchor_byte, std::size_t cursor_byte) noexcept {
  clear_composition_internal();
  anchor_ = utf8_clamp_boundary(text_, anchor_byte);
  cursor_ = utf8_clamp_boundary(text_, cursor_byte);
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
}

void TextEditor::click_at(std::size_t byte_offset, bool shift_held) noexcept {
  set_cursor(byte_offset, shift_held);
}

void TextEditor::drag_to(std::size_t byte_offset) noexcept {
  set_cursor(byte_offset, true);
}

bool TextEditor::undo() {
  clear_composition_internal();
  if (undo_stack_.empty()) {
    return false;
  }
  if (redo_stack_.size() >= MAX_UNDO_DEPTH) {
    redo_stack_.pop_front();
  }
  redo_stack_.push_back(Snapshot{.text = text_, .cursor = cursor_, .anchor = anchor_});

  Snapshot snap = std::move(undo_stack_.back());
  undo_stack_.pop_back();
  text_ = std::move(snap.text);
  ++text_gen_;
  cursor_ = utf8_clamp_boundary(text_, snap.cursor);
  anchor_ = utf8_clamp_boundary(text_, snap.anchor);
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

bool TextEditor::redo() {
  clear_composition_internal();
  if (redo_stack_.empty()) {
    return false;
  }
  if (undo_stack_.size() >= MAX_UNDO_DEPTH) {
    undo_stack_.pop_front();
  }
  undo_stack_.push_back(Snapshot{.text = text_, .cursor = cursor_, .anchor = anchor_});

  Snapshot snap = std::move(redo_stack_.back());
  redo_stack_.pop_back();
  text_ = std::move(snap.text);
  ++text_gen_;
  cursor_ = utf8_clamp_boundary(text_, snap.cursor);
  anchor_ = utf8_clamp_boundary(text_, snap.anchor);
  preferred_col_.reset();
  last_edit_group_ = EditGroup::none;
  return true;
}

void TextEditor::commit_undo_boundary() noexcept {
  last_edit_group_ = EditGroup::none;
}

void TextEditor::set_composition(std::string_view preedit) {
  std::string next = normalize_input(preedit);
  if (next != composition_) {
    composition_ = std::move(next);
    ++text_gen_;
  }
}

void TextEditor::clear_composition() noexcept {
  clear_composition_internal();
}

std::string TextEditor::display_text() const {
  if (composition_.empty()) {
    return text_;
  }
  const std::size_t start = selection_start();
  const std::size_t end = selection_end();
  std::string out;
  out.reserve(text_.size() - (end - start) + composition_.size());
  out.append(text_, 0, start);
  out.append(composition_);
  out.append(text_, end, std::string::npos);
  return out;
}

ByteRange TextEditor::composition_range() const noexcept {
  if (composition_.empty()) {
    return ByteRange{.start = cursor_, .end = cursor_};
  }
  const std::size_t start = selection_start();
  return ByteRange{.start = start, .end = start + composition_.size()};
}

std::size_t TextEditor::display_cursor() const noexcept {
  if (composition_.empty()) {
    return cursor_;
  }
  return selection_start() + composition_.size();
}

std::string TextEditor::normalize_input(std::string_view utf8) const {
  std::string out;
  out.reserve(utf8.size());
  for (std::size_t i = 0; i < utf8.size(); ++i) {
    const char ch = utf8[i];
    if (ch == '\r') {
      if (i + 1 < utf8.size() && utf8[i + 1] == '\n') {
        ++i;
      }
      if (!single_line_) {
        out.push_back('\n');
      }
    } else if (ch == '\n') {
      if (!single_line_) {
        out.push_back('\n');
      }
    } else {
      out.push_back(ch);
    }
  }
  return out;
}

void TextEditor::push_undo_snapshot() {
  if (undo_stack_.size() >= MAX_UNDO_DEPTH) {
    undo_stack_.pop_front();
  }
  undo_stack_.push_back(Snapshot{.text = text_, .cursor = cursor_, .anchor = anchor_});
  redo_stack_.clear();
}

void TextEditor::clear_composition_internal() noexcept {
  if (!composition_.empty()) {
    composition_.clear();
    ++text_gen_;
  }
}

void TextEditor::erase_range_internal(std::size_t start, std::size_t end) {
  if (start >= end || start >= text_.size()) {
    return;
  }
  end = std::min(end, text_.size());
  text_.erase(start, end - start);
  ++text_gen_;
  cursor_ = start;
  anchor_ = start;
}

void TextEditor::finish_navigation(std::size_t next_cursor,
                                   bool extend_selection,
                                   bool preserve_preferred_col) noexcept {
  cursor_ = next_cursor;
  if (!extend_selection) {
    anchor_ = cursor_;
  }
  if (!preserve_preferred_col) {
    preferred_col_.reset();
  }
  last_edit_group_ = EditGroup::none;
}

}  // namespace orangutan::vkui
