#include "model/prefs.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <ranges>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include <oran/core/enum_names.hpp>

#include "model/types.hpp"

namespace orangutan::vkui {
namespace {

// Matches `NavView` enumerators without creating an upward `model/` -> `view/` include dependency.
constexpr std::array<std::string_view, 7> kValidViewSlugs{
    "chat",
    "tasks",
    "routines",
    "agents",
    "usage",
    "files",
    "memory",
};

void read_optional_float_pref(const nlohmann::json& parsed, std::string_view key, PrefRange<float> range, float& out) {
  const auto it = parsed.find(key);
  if (it == parsed.end() || !it->is_number()) {
    return;
  }
  const double raw = it->get<double>();
  if (!std::isfinite(raw)) {
    return;
  }
  if (raw == 0.0) {
    out = 0.0F;
    return;
  }
  const float value = static_cast<float>(raw);
  if (std::isfinite(value) && range.contains(value)) {
    out = value;
  }
}

template <std::unsigned_integral T>
void read_optional_uint_pref(const nlohmann::json& parsed, std::string_view key, PrefRange<T> range, T& out) {
  const auto it = parsed.find(key);
  if (it == parsed.end() || !it->is_number_unsigned()) {
    return;
  }
  const auto raw = it->get<std::uint64_t>();
  if (raw == 0U || (raw >= range.min && raw <= range.max)) {
    out = static_cast<T>(raw);
  }
}

}  // namespace

float snap_ui_zoom(float zoom) noexcept {
  if (!std::isfinite(zoom) || zoom <= 0.0F) {
    return 1.00F;
  }
  float best = kZoomStops[1];
  float best_dist = std::abs(zoom - best);
  for (const float stop : kZoomStops) {
    const float d = std::abs(zoom - stop);
    if (d < best_dist) {
      best = stop;
      best_dist = d;
    }
  }
  return best;
}

float step_ui_zoom(float current, int delta) noexcept {
  const float snapped = snap_ui_zoom(current);
  std::size_t idx = 1U;
  for (std::size_t i = 0U; i < kZoomStops.size(); ++i) {
    if (std::abs(kZoomStops[i] - snapped) < 0.01F) {
      idx = i;
      break;
    }
  }
  const int next = std::clamp(static_cast<int>(idx) + delta, 0, static_cast<int>(kZoomStops.size()) - 1);
  return kZoomStops[static_cast<std::size_t>(next)];
}

DesktopPreferences parse_preferences(std::string_view json) {
  DesktopPreferences out{};
  if (json.empty()) {
    return out;
  }
  const nlohmann::json parsed = nlohmann::json::parse(json, nullptr, /*allow_exceptions=*/false);
  if (parsed.is_discarded() || !parsed.is_object()) {
    return out;
  }

  if (const auto it = parsed.find("theme"); it != parsed.end() && it->is_string()) {
    if (const auto e = core::parse_enum<ThemeMode>(it->get_ref<const std::string&>()); e.has_value()) {
      out.theme = *e;
    }
  }
  if (const auto it = parsed.find("ui_zoom"); it != parsed.end() && it->is_number()) {
    const double raw = it->get<double>();
    if (std::isfinite(raw)) {
      const float value = static_cast<float>(raw);
      if (std::isfinite(value) && PrefBounds::kUiZoom.contains(value)) {
        out.ui_zoom = snap_ui_zoom(value);
      }
    }
  }
  if (const auto it = parsed.find("reduce_motion"); it != parsed.end() && it->is_boolean()) {
    out.reduce_motion = it->get<bool>();
  }
  if (const auto it = parsed.find("animate_companions"); it != parsed.end() && it->is_boolean()) {
    out.animate_companions = it->get<bool>();
  }
  if (const auto it = parsed.find("sidebar_visible"); it != parsed.end() && it->is_boolean()) {
    out.sidebar_visible = it->get<bool>();
  }
  if (const auto it = parsed.find("inspector_visible"); it != parsed.end() && it->is_boolean()) {
    out.inspector_visible = it->get<bool>();
  }
  read_optional_float_pref(parsed, "sidebar_width", PrefBounds::kSidebarWidth, out.sidebar_width);
  read_optional_float_pref(parsed, "inspector_width", PrefBounds::kInspectorWidth, out.inspector_width);
  read_optional_float_pref(parsed, "tasks_split_ratio", PrefBounds::kTasksSplitRatio, out.tasks_split_ratio);
  read_optional_float_pref(parsed, "agents_left_width", PrefBounds::kAgentsLeftWidth, out.agents_left_width);
  read_optional_float_pref(parsed, "files_tree_width", PrefBounds::kFilesTreeWidth, out.files_tree_width);
  read_optional_float_pref(parsed, "memory_left_width", PrefBounds::kMemoryLeftWidth, out.memory_left_width);
  read_optional_uint_pref(parsed, "window_width", PrefBounds::kWindowWidth, out.window_width);
  read_optional_uint_pref(parsed, "window_height", PrefBounds::kWindowHeight, out.window_height);
  if (const auto it = parsed.find("window_maximized"); it != parsed.end() && it->is_boolean()) {
    out.window_maximized = it->get<bool>();
  }
  if (const auto it = parsed.find("last_view"); it != parsed.end() && it->is_string()) {
    const auto& s = it->get_ref<const std::string&>();
    if (s.empty() || std::ranges::contains(kValidViewSlugs, std::string_view{s})) {
      out.last_view = s;
    }
  }
  if (const auto it = parsed.find("last_conversation_id"); it != parsed.end() && it->is_string()) {
    const auto& s = it->get_ref<const std::string&>();
    if (s.size() <= PrefBounds::kMaxStringPrefLen) {
      out.last_conversation_id = s;
    }
  }
  if (const auto it = parsed.find("send_key"); it != parsed.end() && it->is_string()) {
    if (const auto e = core::parse_enum<SendKey>(it->get_ref<const std::string&>()); e.has_value()) {
      out.send_key = *e;
    }
  }
  if (const auto it = parsed.find("stream_reveal"); it != parsed.end() && it->is_string()) {
    if (const auto e = core::parse_enum<StreamRevealStyle>(it->get_ref<const std::string&>()); e.has_value()) {
      out.stream_reveal = *e;
    }
  }
  if (const auto it = parsed.find("code_line_numbers"); it != parsed.end() && it->is_boolean()) {
    out.code_line_numbers = it->get<bool>();
  }
  if (const auto it = parsed.find("collapse_long_code"); it != parsed.end() && it->is_boolean()) {
    out.collapse_long_code = it->get<bool>();
  }
  if (const auto it = parsed.find("message_details"); it != parsed.end() && it->is_string()) {
    if (const auto e = core::parse_enum<MessageDetails>(it->get_ref<const std::string&>()); e.has_value()) {
      out.message_details = *e;
    }
  }
  if (const auto it = parsed.find("default_model"); it != parsed.end() && it->is_string()) {
    const auto& s = it->get_ref<const std::string&>();
    if (s.size() <= PrefBounds::kMaxStringPrefLen) {
      out.default_model = s;
    }
  }
  if (const auto it = parsed.find("reasoning_effort"); it != parsed.end() && it->is_string()) {
    const auto& s = it->get_ref<const std::string&>();
    if (s.empty() || core::parse_enum<ReasoningEffort>(s).has_value()) {
      out.reasoning_effort = s;
    }
  }
  read_optional_uint_pref(parsed, "context_budget", PrefBounds::kContextBudget, out.context_budget);
  return out;
}

std::string serialize_preferences(const DesktopPreferences& prefs) {
  nlohmann::json j = nlohmann::json::object();
  j["theme"] = std::string{core::enum_name(prefs.theme)};
  j["ui_zoom"] = snap_ui_zoom(prefs.ui_zoom);
  j["reduce_motion"] = prefs.reduce_motion;
  j["animate_companions"] = prefs.animate_companions;
  j["sidebar_visible"] = prefs.sidebar_visible;
  j["inspector_visible"] = prefs.inspector_visible;
  j["sidebar_width"] = prefs.sidebar_width;
  j["inspector_width"] = prefs.inspector_width;
  j["tasks_split_ratio"] = prefs.tasks_split_ratio;
  j["agents_left_width"] = prefs.agents_left_width;
  j["files_tree_width"] = prefs.files_tree_width;
  j["memory_left_width"] = prefs.memory_left_width;
  j["window_width"] = prefs.window_width;
  j["window_height"] = prefs.window_height;
  j["window_maximized"] = prefs.window_maximized;
  j["last_view"] = prefs.last_view;
  j["last_conversation_id"] = prefs.last_conversation_id;
  j["send_key"] = std::string{core::enum_name(prefs.send_key)};
  j["stream_reveal"] = std::string{core::enum_name(prefs.stream_reveal)};
  j["code_line_numbers"] = prefs.code_line_numbers;
  j["collapse_long_code"] = prefs.collapse_long_code;
  j["message_details"] = std::string{core::enum_name(prefs.message_details)};
  j["default_model"] = prefs.default_model;
  j["reasoning_effort"] = prefs.reasoning_effort;
  j["context_budget"] = prefs.context_budget;
  return j.dump(2) + "\n";
}

}  // namespace orangutan::vkui
