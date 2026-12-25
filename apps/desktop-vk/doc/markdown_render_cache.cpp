#include "doc/markdown_render.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>

#include "doc/doc_text_util.hpp"

namespace orangutan::vkui::md {

MarkdownCache::MarkdownCache(std::size_t capacity) : capacity_{std::max<std::size_t>(8U, capacity)} {}

const Document& MarkdownCache::get_or_parse(std::string_view markdown) {
  const Hash128 digest = fnv1a_128(markdown);
  const std::size_t len = markdown.size();

  if (const auto it = index_.find(digest.lo); it != index_.end()) {
    auto list_it = it->second;
    if (list_it->hash2 == digest.hi && list_it->byte_len == len) {
      lru_.splice(lru_.begin(), lru_, list_it);
      return list_it->doc;
    }
    list_it->hash2 = digest.hi;
    list_it->byte_len = len;
    list_it->doc = parse(markdown);
    lru_.splice(lru_.begin(), lru_, list_it);
    return list_it->doc;
  }

  if (lru_.size() >= capacity_) {
    const std::uint64_t evict_hash = lru_.back().hash;
    index_.erase(evict_hash);
    lru_.pop_back();
  }

  lru_.push_front(Entry{
      .hash = digest.lo,
      .hash2 = digest.hi,
      .byte_len = len,
      .doc = parse(markdown),
  });
  index_.emplace(digest.lo, lru_.begin());
  return lru_.front().doc;
}

void MarkdownCache::clear() noexcept {
  index_.clear();
  lru_.clear();
  layout_cache_.clear();
}

void DocInteractionState::bind(std::uint64_t doc_key) {
  if (active_doc_key != doc_key) {
    active_doc_key = doc_key;
    code_expanded.clear();
    scroll_x.clear();
    blocks.clear();
    active_filter_block.reset();
    filter_editor.reset();
    ++epoch;
  }
}

const BlockUiState* DocInteractionState::block_state(std::size_t idx) const noexcept {
  if (const auto it = blocks.find(idx); it != blocks.end()) {
    return &it->second;
  }
  return nullptr;
}

BlockUiState& DocInteractionState::mutate_block(std::size_t idx) {
  ++epoch;
  return blocks[idx];
}

bool DocInteractionState::update_block(std::size_t idx, const std::function<void(BlockUiState&)>& fn) {
  BlockUiState& st = blocks[idx];
  const BlockUiState before = st;
  if (fn) {
    fn(st);
  }
  if (st == before) {
    return false;
  }
  if (st.expanded) {
    code_expanded[idx] = true;
  } else {
    code_expanded.erase(idx);
  }
  ++epoch;
  return true;
}

DocInteractionState::BlockUiStateLookup DocInteractionState::block_ui_state_lookup() const {
  return [this](std::size_t idx) -> const BlockUiState* {
    return block_state(idx);
  };
}

std::uint64_t DocInteractionState::filter_focus_id() const noexcept {
  return active_doc_key != 0ULL ? widget_id("md.table.filter", active_doc_key) : kMdTableFilterFocusId;
}

TextEditor* DocInteractionState::active_filter_editor(std::uint64_t focus_id) noexcept {
  if (active_filter_block.has_value() && focus_id == filter_focus_id()) {
    return &filter_editor;
  }
  return nullptr;
}

LayoutOptions DocInteractionState::layout_options() const {
  LayoutOptions lopt{};
  if (!blocks.empty()) {
    lopt.block_ui_state = block_ui_state_lookup();
  }
  if (!code_expanded.empty()) {
    lopt.is_code_expanded = [this](std::size_t bi) {
      const auto it = code_expanded.find(bi);
      return it != code_expanded.end() && it->second;
    };
  }
  return lopt;
}

PaintOptions DocInteractionState::paint_options(std::uint64_t doc_key,
                                                std::function<void(std::string_view)> on_jump_footnote) {
  if (doc_key != 0ULL) {
    bind(doc_key);
  }
  PaintOptions opts{};
  opts.doc_key = doc_key;
  opts.on_toggle_code_collapse = [this](std::size_t bi) {
    static_cast<void>(update_block(bi, [](BlockUiState& st) { st.expanded = !st.expanded; }));
  };
  opts.on_mutate_block = [this](std::size_t bi, std::function<void(BlockUiState&)> fn) {
    static_cast<void>(update_block(bi, fn));
  };
  opts.get_block_state = [this](std::size_t bi) -> const BlockUiState* {
    return block_state(bi);
  };
  opts.get_table_scroll_x = [this](std::size_t bi) -> float {
    const auto it = scroll_x.find(bi);
    return it != scroll_x.end() ? it->second : 0.0F;
  };
  opts.set_table_scroll_x = [this](std::size_t bi, float sx) {
    scroll_x[bi] = sx;
  };
  opts.on_jump_footnote = std::move(on_jump_footnote);
  opts.filter_editor = &filter_editor;
  opts.active_filter_block = active_filter_block;
  opts.filter_focus_id = filter_focus_id();
  opts.on_active_filter_block_changed = [this](std::optional<std::size_t> bi) {
    active_filter_block = bi;
  };
  return opts;
}

}  // namespace orangutan::vkui::md
