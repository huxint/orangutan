// include/oran/provider/protocol_request.hpp - provider protocol request serialization.
//
// Turns a provider-domain Request and selected ModelTarget into a vendor
// protocol path and UTF-8 JSON body. Authentication headers, retries,
// streaming I/O, and response decoding live in the transport layer.

#pragma once

#include <string>

#include <oran/core/result.hpp>
#include <oran/provider/system.hpp>
#include <oran/provider/types.hpp>

namespace orangutan::provider {

/// Serialized vendor HTTP request path and JSON body.
///
/// `body_json` is a UTF-8 JSON object. Public headers intentionally expose
/// bytes, not a JSON parser type, to keep heavy dependencies in `.cpp` files.
struct ProtocolRequest {
  std::string method{"POST"};
  std::string path;
  std::string body_json;

  friend bool operator==(const ProtocolRequest&, const ProtocolRequest&) = default;
};

/// Serialize a request for the selected protocol target.
///
/// Currently supports `anthropic_messages` and `openai_responses`. Unsupported
/// protocols return `ErrorKind::config`; malformed opaque JSON fields such as
/// tool schemas, tool inputs, or structured tool results return
/// `ErrorKind::parsing` with non-secret context.
[[nodiscard]] core::Result<ProtocolRequest> make_protocol_request(const Request& request, const ModelTarget& target);

}  // namespace orangutan::provider
