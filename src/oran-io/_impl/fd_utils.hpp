#pragma once

#include <cerrno>
#include <utility>

#include <unistd.h>

namespace orangutan::io::detail {

/// Move-only RAII wrapper for a POSIX file descriptor.
class UniqueFd {
public:
  explicit UniqueFd(int fd = -1) noexcept : fd_{fd} {}

  UniqueFd(const UniqueFd&) = delete;
  UniqueFd& operator=(const UniqueFd&) = delete;

  UniqueFd(UniqueFd&& other) noexcept : fd_{other.release()} {}

  UniqueFd& operator=(UniqueFd&& other) noexcept {
    if (this != &other) {
      reset(other.release());
    }
    return *this;
  }

  ~UniqueFd() {
    reset();
  }

  [[nodiscard]] int get() const noexcept {
    return fd_;
  }

  [[nodiscard]] bool valid() const noexcept {
    return fd_ >= 0;
  }

  [[nodiscard]] int release() noexcept {
    return std::exchange(fd_, -1);
  }

  void reset(int next = -1) noexcept {
    if (fd_ >= 0) {
      static_cast<void>(::close(fd_));
    }
    fd_ = next;
  }

private:
  int fd_{-1};
};

/// Flush a file descriptor to storage, retrying `EINTR`. Returns 0 on success
/// or the failing `errno` value.
[[nodiscard]] inline int sync_fd(int fd) noexcept {
  while (true) {
    errno = 0;
    if (::fsync(fd) == 0) {
      return 0;
    }
    if (errno != EINTR) {
      return errno;
    }
  }
}

}  // namespace orangutan::io::detail
