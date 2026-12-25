// include/oran/io/fingerprint.hpp — cheap, byte-stable file identity.
//
// `FileFingerprint` pairs file size and nanosecond-resolution mtime with a
// reserved optional SHA-256 field for opt-in content hashing. Range reads,
// change detection, and version-token checks consume it.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <oran/core/result.hpp>

struct stat;

namespace orangutan::io {

class ReadOnlyFile;

/// Stable, byte-cheap file identity. `size_bytes` and `mtime_ns` are
/// populated unconditionally; `sha256` is reserved for opt-in content hashing
/// and is currently always `std::nullopt`.
struct FileFingerprint {
  std::uintmax_t size_bytes{0};
  std::uint64_t mtime_ns{0};
  std::optional<std::string> sha256{};

  friend bool operator==(const FileFingerprint&, const FileFingerprint&) = default;
};

/// Build a `FileFingerprint` from an already-taken `fstat(2)` result without
/// re-resolving a pathname. The anchored-mutation commit path uses this to run
/// a freshness verifier in the same critical section as the rename.
[[nodiscard]] FileFingerprint fingerprint_from_stat(const struct stat& status) noexcept;

/// Read a file's metadata fingerprint. Returns:
///
///   * `Error::invalid_argument` — `path` is empty.
///   * `Error::not_found` — `path` does not exist.
///   * `Error::io` — `path` is not a regular file, or `stat` failed.
[[nodiscard]] core::Result<FileFingerprint> compute_file_fingerprint(std::string_view path);

/// Read metadata from an already-authorized file descriptor without
/// re-resolving its pathname.
[[nodiscard]] core::Result<FileFingerprint> compute_file_fingerprint(const ReadOnlyFile& file);

}  // namespace orangutan::io
