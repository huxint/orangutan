// src/oran-io/fingerprint.cpp — size + mtime fingerprint implementation.

#include <oran/io/fingerprint.hpp>

#include <cerrno>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <system_error>

#include <sys/stat.h>

#include <oran/core/error.hpp>
#include <oran/io/directory_authority.hpp>

namespace orangutan::io {
namespace {

using ::orangutan::core::Error;
using ::orangutan::core::Result;

[[nodiscard]] std::uint64_t stat_mtime_nanoseconds(const struct stat& status) noexcept {
#if defined(__APPLE__)
  const auto seconds = status.st_mtimespec.tv_sec;
  const auto nanoseconds = status.st_mtimespec.tv_nsec;
#else
  const auto seconds = status.st_mtim.tv_sec;
  const auto nanoseconds = status.st_mtim.tv_nsec;
#endif
  if (seconds < 0) {
    return 0;
  }
  constexpr auto kNanosecondsPerSecond = std::uint64_t{1'000'000'000};
  return static_cast<std::uint64_t>(seconds) * kNanosecondsPerSecond + static_cast<std::uint64_t>(nanoseconds);
}

}  // namespace

Result<FileFingerprint> compute_file_fingerprint(std::string_view path) {
  if (path.empty()) {
    return std::unexpected(Error::invalid_argument("fingerprint path must not be empty"));
  }
  if (path.contains('\0')) {
    return std::unexpected(Error::invalid_argument("fingerprint path must not contain NUL"));
  }

  const std::string path_string{path};
  struct stat status{};
  errno = 0;
  if (::stat(path_string.c_str(), &status) != 0) {
    const int err = errno;
    if (err == ENOENT || err == ENOTDIR) {
      return std::unexpected(Error::not_found("file does not exist").with("path", path_string));
    }
    return std::unexpected(Error::io("failed to inspect file for fingerprint")
                               .with("path", path_string)
                               .with("errno", std::to_string(err))
                               .with("detail", std::generic_category().message(err)));
  }
  if (!S_ISREG(status.st_mode)) {
    return std::unexpected(Error::io("fingerprint target is not a regular file").with("path", path_string));
  }

  return fingerprint_from_stat(status);
}

Result<FileFingerprint> compute_file_fingerprint(const ReadOnlyFile& file) {
  if (file.native_handle() < 0) {
    return std::unexpected(Error::invalid_argument("fingerprint file handle must be valid"));
  }

  struct stat status{};
  errno = 0;
  if (::fstat(file.native_handle(), &status) != 0) {
    return std::unexpected(Error::io("failed to inspect file descriptor for fingerprint")
                               .with("path", std::string{file.display_path()})
                               .with("errno", std::to_string(errno))
                               .with("detail", std::generic_category().message(errno)));
  }
  if (!S_ISREG(status.st_mode)) {
    return std::unexpected(
        Error::io("fingerprint target is not a regular file").with("path", std::string{file.display_path()}));
  }

  return fingerprint_from_stat(status);
}

FileFingerprint fingerprint_from_stat(const struct stat& status) noexcept {
  return FileFingerprint{
      .size_bytes = static_cast<std::uintmax_t>(status.st_size),
      .mtime_ns = stat_mtime_nanoseconds(status),
      .sha256 = std::nullopt,
  };
}

}  // namespace orangutan::io
