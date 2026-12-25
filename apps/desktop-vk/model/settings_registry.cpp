#include "model/settings_registry.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

#include <oran/core/enum_names.hpp>

namespace orangutan::vkui {
namespace {

[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool icontains(std::string_view hay, std::string_view needle) noexcept {
  return needle.empty() || !std::ranges::search(hay, needle, {}, ascii_lower, ascii_lower).empty();
}

[[nodiscard]] bool istarts_with(std::string_view hay, std::string_view prefix) noexcept {
  return hay.size() >= prefix.size() &&
         std::ranges::equal(hay.substr(0U, prefix.size()), prefix, {}, ascii_lower, ascii_lower);
}

}  // namespace

std::optional<SettingsPage> parse_settings_page(std::string_view slug) noexcept {
  return core::parse_enum<SettingsPage>(slug);
}

const SettingsPageSpec& settings_page_spec(SettingsPage page) noexcept {
  const auto idx = static_cast<std::size_t>(page);
  return kSettingsPages[idx < kSettingsPages.size() ? idx : 0U];
}

std::vector<std::size_t> search_settings(std::string_view query) {
  while (!query.empty() && (query.front() == ' ' || query.front() == '\t')) {
    query.remove_prefix(1);
  }
  while (!query.empty() && (query.back() == ' ' || query.back() == '\t')) {
    query.remove_suffix(1);
  }

  std::vector<std::pair<int, std::size_t>> scored;
  scored.reserve(kSettingSpecs.size());

  for (std::size_t i = 0U; i < kSettingSpecs.size(); ++i) {
    const SettingSpec& spec = kSettingSpecs[i];
    if (query.empty()) {
      scored.emplace_back(0, i);
      continue;
    }
    const auto& page_spec = settings_page_spec(spec.page);
    int rank = 100;
    if (istarts_with(spec.title, query) || istarts_with(spec.id, query)) {
      rank = 0;
    } else if (icontains(spec.title, query)) {
      rank = 1;
    } else if (icontains(spec.keywords, query)) {
      rank = 2;
    } else if (icontains(page_spec.title, query) || icontains(page_spec.slug, query)) {
      rank = 3;
    } else if (icontains(spec.description, query)) {
      rank = 4;
    } else {
      continue;
    }
    scored.emplace_back(rank, i);
  }

  std::ranges::stable_sort(scored, {}, &std::pair<int, std::size_t>::first);
  std::vector<std::size_t> out;
  out.reserve(scored.size());
  for (const auto& [rank, idx] : scored) {
    static_cast<void>(rank);
    out.push_back(idx);
  }
  return out;
}

}  // namespace orangutan::vkui
