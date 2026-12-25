// src/oran-provider/_impl/protocol_json.hpp - shared internal JSON helpers for provider protocols.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include <oran/core/enum_names.hpp>
#include <oran/core/result.hpp>
#include <oran/provider/system.hpp>
#include <oran/provider/types.hpp>

namespace orangutan::provider::detail {

using Json = ::nlohmann::ordered_json;

[[nodiscard]] inline std::string protocol_name(ProtocolKind protocol) {
  return std::string{core::enum_name(protocol)};
}

[[nodiscard]] inline std::string protocol_name(const ModelTarget& target) {
  return protocol_name(target.protocol);
}

[[nodiscard]] inline const Json* member(const Json& object, std::string_view key) noexcept {
  if (!object.is_object()) {
    return nullptr;
  }
  const auto it = object.find(key);
  return it == object.end() ? nullptr : &*it;
}

[[nodiscard]] inline const Json* object_member(const Json& object, std::string_view key) noexcept {
  const auto* value = member(object, key);
  return value != nullptr && value->is_object() ? value : nullptr;
}

[[nodiscard]] inline std::string_view string_or_empty(const Json& object, std::string_view key) noexcept {
  const auto* value = member(object, key);
  return value != nullptr && value->is_string() ? value->get<std::string_view>() : std::string_view{};
}

[[nodiscard]] inline std::uint64_t u64_or_zero(const Json& object, std::string_view key) noexcept {
  const auto* value = member(object, key);
  if (value == nullptr) {
    return 0;
  }
  if (value->is_number_unsigned()) {
    return value->get<std::uint64_t>();
  }
  if (value->is_number_integer()) {
    const auto signed_value = value->get<std::int64_t>();
    return signed_value >= 0 ? static_cast<std::uint64_t>(signed_value) : 0;
  }
  return 0;
}

[[nodiscard]] core::Result<Response> decode_openai_response_json(const Json& body, const ModelTarget& target);

}  // namespace orangutan::provider::detail
