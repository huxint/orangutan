#include "model/prefs.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include <nlohmann/json.hpp>
#include <oran/core/enum_names.hpp>

namespace orangutan::vkui {
namespace {

[[nodiscard]] bool is_valid_effort(std::string_view v) noexcept {
  return v == "low" || v == "medium" || v == "high" || v == "xhigh";
}

[[nodiscard]] bool is_valid_view_slug(std::string_view v) noexcept {
  return v == "chat" || v == "tasks" || v == "routines" || v == "agents" || v == "usage" || v == "files" ||
         v == "memory";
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
    const double v = it->get<double>();
    if (std::isfinite(v) && v >= 0.85 && v <= 1.35) {
      out.ui_zoom = snap_ui_zoom(static_cast<float>(v));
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
  if (const auto it = parsed.find("sidebar_width"); it != parsed.end() && it->is_number()) {
    const double v = it->get<double>();
    if (std::isfinite(v) && (v == 0.0 || (v >= 190.0 && v <= 380.0))) {
      out.sidebar_width = static_cast<float>(v);
    }
  }
  if (const auto it = parsed.find("inspector_width"); it != parsed.end() && it->is_number()) {
    const double v = it->get<double>();
    if (std::isfinite(v) && (v == 0.0 || (v >= 248.0 && v <= 440.0))) {
      out.inspector_width = static_cast<float>(v);
    }
  }
  if (const auto it = parsed.find("tasks_split_ratio"); it != parsed.end() && it->is_number()) {
    const double v = it->get<double>();
    if (std::isfinite(v) && (v == 0.0 || (v >= 0.22 && v <= 0.54))) {
      out.tasks_split_ratio = static_cast<float>(v);
    }
  }
  if (const auto it = parsed.find("agents_left_width"); it != parsed.end() && it->is_number()) {
    const double v = it->get<double>();
    if (std::isfinite(v) && (v == 0.0 || (v >= 188.0 && v <= 340.0))) {
      out.agents_left_width = static_cast<float>(v);
    }
  }
  if (const auto it = parsed.find("files_tree_width"); it != parsed.end() && it->is_number()) {
    const double v = it->get<double>();
    if (std::isfinite(v) && (v == 0.0 || (v >= 190.0 && v <= 420.0))) {
      out.files_tree_width = static_cast<float>(v);
    }
  }
  if (const auto it = parsed.find("memory_left_width"); it != parsed.end() && it->is_number()) {
    const double v = it->get<double>();
    if (std::isfinite(v) && (v == 0.0 || (v >= 220.0 && v <= 420.0))) {
      out.memory_left_width = static_cast<float>(v);
    }
  }
  if (const auto it = parsed.find("window_width"); it != parsed.end() && it->is_number_unsigned()) {
    const auto v = it->get<std::uint64_t>();
    if (v == 0U || (v >= 720U && v <= 7680U)) {
      out.window_width = static_cast<std::uint32_t>(v);
    }
  }
  if (const auto it = parsed.find("window_height"); it != parsed.end() && it->is_number_unsigned()) {
    const auto v = it->get<std::uint64_t>();
    if (v == 0U || (v >= 520U && v <= 4320U)) {
      out.window_height = static_cast<std::uint32_t>(v);
    }
  }
  if (const auto it = parsed.find("window_maximized"); it != parsed.end() && it->is_boolean()) {
    out.window_maximized = it->get<bool>();
  }
  if (const auto it = parsed.find("last_view"); it != parsed.end() && it->is_string()) {
    const auto& s = it->get_ref<const std::string&>();
    if (s.empty() || is_valid_view_slug(s)) {
      out.last_view = s;
    }
  }
  if (const auto it = parsed.find("last_conversation_id"); it != parsed.end() && it->is_string()) {
    const auto& s = it->get_ref<const std::string&>();
    if (s.size() <= 128U) {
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
    if (s.size() <= 128U) {
      out.default_model = s;
    }
  }
  if (const auto it = parsed.find("reasoning_effort"); it != parsed.end() && it->is_string()) {
    const auto& s = it->get_ref<const std::string&>();
    if (s.empty() || is_valid_effort(s)) {
      out.reasoning_effort = s;
    }
  }
  if (const auto it = parsed.find("context_budget"); it != parsed.end() && it->is_number_unsigned()) {
    const auto v = it->get<std::uint64_t>();
    if (v == 0U || (v >= 16384U && v <= 2'000'000U)) {
      out.context_budget = v;
    }
  }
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
