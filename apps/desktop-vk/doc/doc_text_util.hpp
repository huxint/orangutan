#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace orangutan::vkui {

/// Locale-independent ASCII character classification and case folding helpers.
[[nodiscard]] constexpr bool is_ascii_space(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

[[nodiscard]] constexpr bool is_ascii_hspace(char c) noexcept {
  return c == ' ' || c == '\t';
}

[[nodiscard]] constexpr bool is_ascii_digit(char c) noexcept {
  return c >= '0' && c <= '9';
}

[[nodiscard]] constexpr bool is_ascii_xdigit(char c) noexcept {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

[[nodiscard]] constexpr bool is_ascii_upper(char c) noexcept {
  return c >= 'A' && c <= 'Z';
}

[[nodiscard]] constexpr bool is_ascii_lower(char c) noexcept {
  return c >= 'a' && c <= 'z';
}

[[nodiscard]] constexpr bool is_ascii_alpha(char c) noexcept {
  return is_ascii_upper(c) || is_ascii_lower(c);
}

[[nodiscard]] constexpr bool is_ascii_alnum(char c) noexcept {
  return is_ascii_alpha(c) || is_ascii_digit(c);
}

[[nodiscard]] constexpr char to_lower_ascii_char(char c) noexcept {
  return is_ascii_upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] constexpr char to_upper_ascii_char(char c) noexcept {
  return is_ascii_lower(c) ? static_cast<char>(c - 'a' + 'A') : c;
}

[[nodiscard]] inline std::string to_lower_ascii(std::string_view s) {
  std::string out;
  out.resize(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    out[i] = to_lower_ascii_char(s[i]);
  }
  return out;
}

[[nodiscard]] constexpr std::string_view trim_left_sv(std::string_view s) noexcept {
  std::size_t i = 0;
  while (i < s.size() && is_ascii_space(s[i])) {
    ++i;
  }
  return s.substr(i);
}

[[nodiscard]] constexpr std::string_view trim_right_sv(std::string_view s) noexcept {
  std::size_t n = s.size();
  while (n > 0 && is_ascii_space(s[n - 1U])) {
    --n;
  }
  return s.substr(0, n);
}

[[nodiscard]] constexpr std::string_view trim_sv(std::string_view s) noexcept {
  return trim_right_sv(trim_left_sv(s));
}

/// Zero-allocation locale-independent case-insensitive ASCII equality.
[[nodiscard]] constexpr bool iequals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (to_lower_ascii_char(a[i]) != to_lower_ascii_char(b[i])) {
      return false;
    }
  }
  return true;
}

/// Zero-allocation locale-independent case-insensitive ASCII prefix test.
[[nodiscard]] constexpr bool istarts_with_ascii(std::string_view s, std::string_view prefix) noexcept {
  if (s.size() < prefix.size()) {
    return false;
  }
  return iequals(s.substr(0, prefix.size()), prefix);
}

/// Dual-lane 128-bit incremental FNV-1a digest for low-collision cache and document keys.
struct Hash128 {
  std::uint64_t lo{14695981039346656037ULL};
  std::uint64_t hi{0x6C62272E07BB0142ULL};

  constexpr bool operator==(const Hash128&) const noexcept = default;
};

[[nodiscard]] constexpr std::uint64_t fnv1a_64_update(std::uint64_t h, std::string_view data) noexcept {
  for (const char ch : data) {
    h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
    h *= 1099511628211ULL;
  }
  return h;
}

[[nodiscard]] constexpr std::uint64_t fnv1a_64(std::string_view data) noexcept {
  return fnv1a_64_update(14695981039346656037ULL, data);
}

/// Update both lanes of a 128-bit digest in a single forward pass over `data`.
[[nodiscard]] constexpr Hash128 fnv1a_128_update(Hash128 h, std::string_view data) noexcept {
  for (const char ch : data) {
    const auto b = static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
    h.lo ^= b;
    h.lo *= 1099511628211ULL;
    h.hi ^= b ^ 0x5AU;
    h.hi *= 0x9E3779B185EBCA87ULL;
  }
  return h;
}

[[nodiscard]] constexpr Hash128 fnv1a_128(std::string_view data) noexcept {
  return fnv1a_128_update(Hash128{}, data);
}

}  // namespace orangutan::vkui
