// src/oran-tool/version_token.hpp — internal helper for opaque file version
// tokens (`v1:<sha256(canonical_path)>:<size>:<mtime_ns>`).
//
// Private to `oran-tool` translation units. Agents treat the token as opaque;
// built-in file tools share this helper so the wire format has one owner.

#pragma once

#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include <oran/core/result.hpp>
#include <oran/io/fingerprint.hpp>
#include <oran/permission/approval.hpp>
#include <oran/permission/audit.hpp>

namespace orangutan::tool::detail {

/// Build the opaque version token using `permission::ApprovalAuthority::input_hash`
/// and `permission::to_hex`.
[[nodiscard]] inline std::string version_token(std::string_view canonical_path, const io::FileFingerprint& fp) {
  const auto path_hash = permission::ApprovalAuthority::input_hash(canonical_path);
  return std::format("v1:{}:{}:{}", permission::to_hex(path_hash), fp.size_bytes, fp.mtime_ns);
}

/// Commit-time freshness verifier for atomic truncate writes. The io commit
/// path invokes this with the current target's fingerprint in the same
/// critical section as the rename, so a change between the pre-write token
/// check and the commit aborts the replacement instead of clobbering the
/// updated file.
[[nodiscard]] inline std::move_only_function<core::Result<void>(const io::FileFingerprint&)>
expected_version_verifier(std::string canonical_path, std::string expected) {
  return [path = std::move(canonical_path),
          expected = std::move(expected)](const io::FileFingerprint& fp) -> core::Result<void> {
    const auto current_token = version_token(path, fp);
    if (current_token == expected) {
      return {};
    }
    return std::unexpected(core::Error{core::ErrorKind::conflict, "file changed during write"}
                               .with("path", path)
                               .with("reason", "stale_fingerprint")
                               .with("expected", expected)
                               .with("fingerprint", current_token));
  };
}

}  // namespace orangutan::tool::detail
