#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace orangutan::vkui::md {

/// Parsed opening or closing HTML tag from Markdown inline or block text.
struct HtmlTagMatch {
  std::string name;
  std::string_view attrs;
  std::size_t end{0};
  bool closing{false};
  bool self_closing{false};
  bool has_attrs{false};
  bool uppercase_single{false};
};

/// Byte range of a matching closing HTML tag (`</name>`).
struct HtmlCloseSpan {
  std::size_t start{0};
  std::size_t end{0};
};

/// Parsed `<details [open]>` opening tag together with any trailing content on the same line.
struct DetailsOpenMatch {
  bool default_open{false};
  std::string_view remainder{};
};

/// Match a closed `<!-- ... -->` comment beginning at `pos`, returning the byte offset just past `-->`.
[[nodiscard]] std::optional<std::size_t> match_html_comment(std::string_view text, std::size_t pos) noexcept;

/// Match a recognized HTML tag starting at `pos` (preserves C++ generics by allowlisting HTML tag names).
[[nodiscard]] std::optional<HtmlTagMatch> match_html_tag(std::string_view text, std::size_t pos);

/// Case-insensitively extract an attribute value from `attrs` (quoted or unquoted).
[[nodiscard]] std::optional<std::string_view> extract_html_attr(std::string_view attrs, std::string_view key) noexcept;

/// Decode common named/numeric HTML entities (`&amp;`, `&lt;`, `&gt;`, `&quot;`, `&#39;`, `&apos;`, `&nbsp;`,
/// `&middot;`).
[[nodiscard]] std::string decode_basic_html_entities(std::string_view sv);

/// Return true for common CI/status badge image URLs filtered out of GitHub-style READMEs.
[[nodiscard]] bool is_badge_image_url(std::string_view url);

/// Return true if `text[pos]` is immediately preceded by an identifier character (guards C++ generics like `T<A>`).
[[nodiscard]] bool is_preceded_by_ident(std::string_view text, std::size_t pos) noexcept;

/// Find the balanced closing tag matching `tag_name` starting from `from`.
[[nodiscard]] std::optional<HtmlCloseSpan>
find_matching_html_close(std::string_view text, std::size_t from, std::string_view tag_name);

/// Return true if `text` contains any `<img>` HTML tag.
[[nodiscard]] bool contains_html_img_tag(std::string_view text);

/// Return true if `line` consists solely of an `<hr>` / `<hr/>` tag.
[[nodiscard]] bool is_html_hr_line(std::string_view line);

/// Return true if `line` consists solely of HTML comments and structural wrapper tags (`<div>`, `<p>`, `<center>`,
/// ...).
[[nodiscard]] bool is_pure_html_wrapper_line(std::string_view line);

/// Return true if `line` starts with `<!--` that is not closed on the same line.
[[nodiscard]] bool is_unclosed_html_comment_start(std::string_view line) noexcept;

/// Skip a standalone single-line or multi-line HTML comment block at `lines[idx]`, advancing `idx`.
/// Returns false without advancing when a single-line comment has trailing non-blank text or when `<!--` is unclosed.
[[nodiscard]] bool try_skip_html_comment_block(std::span<const std::string_view> lines, std::size_t& idx) noexcept;

/// Skip a pure hero/badge `<img>` HTML banner block (`<p>`, `<div>`, `<center>`, `<figure>`, `<picture>`), advancing
/// `idx`.
[[nodiscard]] bool try_skip_html_banner_block(std::span<const std::string_view> lines, std::size_t& idx);

/// Match an opening `<details [open]>` line (up to 3 leading spaces).
[[nodiscard]] std::optional<DetailsOpenMatch> match_details_open(std::string_view line);

/// Return true if `line` consists solely of a closing `</details>` tag.
[[nodiscard]] bool is_details_close_line(std::string_view line);

}  // namespace orangutan::vkui::md
