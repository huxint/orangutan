#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace orangutan::vkui {
namespace bridge_detail {

constexpr std::array<std::string_view, 10> kSkippedDirs{
    ".git", "build", "node_modules", ".xmake", ".cache",
    ".orangutan", ".venv", "__pycache__", "target", "dist",
};

[[nodiscard]] bool is_path_within_root(const std::filesystem::path& root, const std::filesystem::path& candidate) {
  auto rit = root.begin();
  auto cit = candidate.begin();
  for (; rit != root.end(); ++rit, ++cit) {
    if (cit == candidate.end() || *rit != *cit) {
      return false;
    }
  }
  return cit != candidate.end();
}

/// Check only whether an environment variable is non-empty; never read/store/log its secret value (C5).
[[nodiscard]] bool env_var_is_set(const std::string& env_name) noexcept {
  if (env_name.empty()) {
    return false;
  }
  const char* val = std::getenv(env_name.c_str());
  return val != nullptr && val[0] != '\0';
}

void scan_dir_recursive(const std::filesystem::path& root,
                        const std::filesystem::path& dir,
                        std::uint8_t depth,
                        std::size_t entry_limit,
                        std::vector<WorkspaceFileEntry>& out) {
  if (depth > kMaxWorkspaceDepth || out.size() >= entry_limit) {
    return;
  }
  std::error_code ec;
  std::vector<std::filesystem::directory_entry> entries;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) {
      break;
    }
    const auto name = entry.path().filename().string();
    if (name.empty() || std::ranges::contains(kSkippedDirs, std::string_view{name})) {
      continue;
    }
    if (name.starts_with('.') && name != ".clang-format" && name != ".clang-tidy") {
      continue;
    }
    entries.push_back(entry);
  }

  std::ranges::sort(entries, [](const auto& a, const auto& b) {
    std::error_code eca;
    std::error_code ecb;
    const bool da = a.is_directory(eca);
    const bool db = b.is_directory(ecb);
    if (da != db) {
      return da;
    }
    return a.path().filename().string() < b.path().filename().string();
  });

  // At workspace root, reserve capacity for root-level files (e.g. README.md) so deep subdirectories never starve them.
  std::size_t sub_limit = entry_limit;
  if (depth == 0U) {
    std::size_t root_files = 0U;
    for (const auto& entry : entries) {
      std::error_code file_ec;
      if (!entry.is_directory(file_ec) && !file_ec) {
        ++root_files;
      }
    }
    sub_limit = (entry_limit > root_files) ? (entry_limit - root_files) : 0U;
  }

  for (const auto& entry : entries) {
    std::error_code item_ec;
    const bool is_dir = entry.is_directory(item_ec);
    if (item_ec) {
      continue;
    }
    const std::size_t limit_for_entry = (depth == 0U && is_dir) ? sub_limit : entry_limit;
    if (out.size() >= limit_for_entry) {
      if (depth == 0U && is_dir) {
        continue;
      }
      break;
    }
    const auto rel = std::filesystem::relative(entry.path(), root, item_ec);
    if (item_ec) {
      continue;
    }
    const auto parent = rel.has_parent_path() ? rel.parent_path().generic_string() : std::string{};
    const std::uint64_t sz =
        (!is_dir && entry.is_regular_file(item_ec)) ? static_cast<std::uint64_t>(entry.file_size(item_ec)) : 0U;
    out.push_back(WorkspaceFileEntry{
        .rel_path = rel.generic_string(),
        .name = entry.path().filename().string(),
        .parent_dir = parent,
        .is_dir = is_dir,
        .size_bytes = sz,
        .extension = is_dir ? std::string{} : entry.path().extension().string(),
        .depth = depth,
    });
    if (is_dir && depth < kMaxWorkspaceDepth) {
      scan_dir_recursive(root, entry.path(), static_cast<std::uint8_t>(depth + 1U), sub_limit, out);
    }
  }
}

[[nodiscard]] std::vector<WorkspaceFileEntry> scan_workspace_entries(const std::filesystem::path& root) {
  std::vector<WorkspaceFileEntry> out;
  out.reserve(256U);
  scan_dir_recursive(root, root, 0U, kMaxWorkspaceEntries, out);
  return out;
}

[[nodiscard]] std::vector<StorageFileInfo> collect_storage_files(const std::filesystem::path& state_dir) {
  struct FileSpec {
    std::string_view label;
    std::string_view filename;
  };
  constexpr std::array<FileSpec, 5> kSpecs{{
      {"Audit Log", "audit.db"},
      {"Sessions", "sessions.db"},
      {"Long-Term Memory", "memory.db"},
      {"Personal & Routines", "personal.db"},
      {"Desktop Preferences", "desktop-preferences.json"},
  }};

  std::vector<StorageFileInfo> out;
  out.reserve(kSpecs.size());
  for (const auto& spec : kSpecs) {
    const std::filesystem::path p = state_dir / spec.filename;
    std::error_code ec;
    const bool exists = std::filesystem::is_regular_file(p, ec) && !ec;
    std::uint64_t bytes = 0U;
    if (exists) {
      bytes = static_cast<std::uint64_t>(std::filesystem::file_size(p, ec));
      if (ec) {
        bytes = 0U;
      }
    }
    out.push_back(StorageFileInfo{
        .label = std::string{spec.label},
        .filename = std::string{spec.filename},
        .path = p.string(),
        .size_bytes = bytes,
        .exists = exists,
    });
  }
  return out;
}

void populate_config_settings(const config::Config& cfg,
                              const provider::Route& active_route,
                              DesktopSettingsView& dst) {
  dst.route_chain.clear();
  if (!active_route.primary.profile.empty()) {
    dst.route_chain.push_back(active_route.primary.profile);
  }
  for (const auto& fb : active_route.fallbacks) {
    if (!fb.profile.empty()) {
      dst.route_chain.push_back(fb.profile);
    }
  }
  if (dst.route_chain.empty() && !cfg.routes().empty()) {
    const auto& r0 = cfg.routes().front();
    if (!r0.primary_profile.empty()) {
      dst.route_chain.push_back(r0.primary_profile);
    }
    for (const auto& fb : r0.fallback_profiles) {
      dst.route_chain.push_back(fb);
    }
  }

  dst.profiles.clear();
  for (const auto& p : cfg.profiles()) {
    dst.profiles.push_back(ProviderProfileInfo{
        .name = p.name,
        .provider = p.provider,
        .protocol = p.protocol.value_or(p.provider),
        .model = p.model,
        .base_url = p.base_url,
        .api_key_env = p.api_key_env,
        .api_key_set = env_var_is_set(p.api_key_env),
        .prompt_cache_enabled = !p.cache.has_value() || p.cache->enabled,
    });
  }

  dst.permission_rules.clear();
  for (const auto& rule : cfg.permissions().rules) {
    dst.permission_rules.push_back(PermissionRuleInfo{
        .verdict = std::string{core::enum_name(rule.verdict)},
        .tool_pattern = rule.tool_pattern,
        .capability = rule.capability.has_value() ? std::string{core::enum_name(*rule.capability)} : std::string{"*"},
        .input_pattern = rule.input_pattern.value_or("*"),
    });
  }
  dst.extra_read_roots = cfg.permissions().workspace.extra_read_roots;
  dst.extra_write_roots = cfg.permissions().workspace.extra_write_roots;
  dst.memory_recall_enabled = cfg.memory().longterm.recall.enabled;
  dst.memory_recall_limit = cfg.memory().longterm.recall.limit;
}

}  // namespace bridge_detail

void AgentBridge::refresh_workspace_files() {
  std::filesystem::path root;
  std::filesystem::path state_dir;
  {
    std::lock_guard lock{impl_->mu};
    root = impl_->state.workspace_path;
    state_dir = impl_->state.state_dir;
  }
  if (root.empty()) {
    return;
  }
  if (!impl_->started || !impl_->runtime) {
    auto scanned = bridge_detail::scan_workspace_entries(root);
    auto files = state_dir.empty() ? std::vector<StorageFileInfo>{} : bridge_detail::collect_storage_files(state_dir);
    Impl::StateWrite lock{*impl_};
    impl_->state.workspace_files = std::move(scanned);
    if (!files.empty()) {
      impl_->state.settings.storage_files = std::move(files);
    }
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this, root = std::move(root), state_dir = std::move(state_dir)]() -> async::Awaitable<void> {
        auto scanned = co_await asio::co_spawn(
            impl_->runtime->cpu_executor(),
            [root]() -> async::Awaitable<std::vector<WorkspaceFileEntry>> { co_return bridge_detail::scan_workspace_entries(root); },
            asio::use_awaitable);
        auto files = state_dir.empty() ? std::vector<StorageFileInfo>{} : bridge_detail::collect_storage_files(state_dir);
        Impl::StateWrite lock{*impl_};
        impl_->state.workspace_files = std::move(scanned);
        if (!files.empty()) {
          impl_->state.settings.storage_files = std::move(files);
        }
      },
      asio::detached);
}

std::string AgentBridge::read_workspace_file(std::string_view rel_path) const {
  if (rel_path.empty()) {
    return {};
  }
  std::filesystem::path req_path{rel_path};
  if (req_path.is_absolute()) {
    return "[Access denied: path must be workspace-relative]";
  }
  for (const auto& part : req_path) {
    if (part == "..") {
      return "[Access denied: path traversal is not permitted]";
    }
  }

  std::filesystem::path root;
  {
    std::lock_guard lock{impl_->mu};
    root = impl_->state.workspace_path;
  }
  if (root.empty()) {
    return {};
  }

  std::error_code ec;
  const auto canonical_root = std::filesystem::weakly_canonical(root, ec);
  if (ec) {
    return "[Unable to resolve workspace root]";
  }
  const auto candidate = std::filesystem::weakly_canonical(canonical_root / req_path, ec);
  if (ec || !bridge_detail::is_path_within_root(canonical_root, candidate)) {
    return "[Access denied: target escapes workspace boundary]";
  }
  if (!std::filesystem::is_regular_file(candidate, ec) || ec) {
    return "[Not a readable regular file]";
  }

  const auto file_size = std::filesystem::file_size(candidate, ec);
  if (ec) {
    return "[Failed to inspect file size]";
  }

  std::ifstream in{candidate, std::ios::binary};
  if (!in.is_open()) {
    return "[Failed to open file]";
  }

  const std::size_t to_read = static_cast<std::size_t>(std::min<std::uintmax_t>(file_size, bridge_detail::kMaxPreviewBytes));
  std::string buf(to_read, '\0');
  if (to_read > 0U) {
    in.read(buf.data(), static_cast<std::streamsize>(to_read));
    buf.resize(static_cast<std::size_t>(in.gcount()));
  }

  const std::size_t probe_len = std::min<std::size_t>(buf.size(), 1024U);
  if (std::string_view{buf.data(), probe_len}.contains('\0')) {
    return std::format("[Binary file · {:.1f} KB — text preview unavailable]", static_cast<double>(file_size) / 1024.0);
  }

  if (file_size > bridge_detail::kMaxPreviewBytes) {
    buf.append(
        std::format("\n\n... [truncated at 32 KB · total {:.1f} KB] ...", static_cast<double>(file_size) / 1024.0));
  }
  return buf;
}


}  // namespace orangutan::vkui
