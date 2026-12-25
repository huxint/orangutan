#include "model/agent_bridge_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <asio/co_spawn.hpp>
#include <asio/detached.hpp>
#include <asio/use_awaitable.hpp>

#include <oran/core/enum_names.hpp>
#include <oran/core/error.hpp>

namespace orangutan::vkui {
namespace bridge_detail {

constexpr std::array<std::string_view, 10> kSkippedDirs{
    ".git",
    "build",
    "node_modules",
    ".xmake",
    ".cache",
    ".orangutan",
    ".venv",
    "__pycache__",
    "target",
    "dist",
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

  struct ScannedDirItem {
    std::filesystem::directory_entry entry;
    std::string name;
    bool is_dir{false};
  };

  std::error_code ec;
  std::vector<ScannedDirItem> entries;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) {
      break;
    }
    std::string name = entry.path().filename().string();
    if (name.empty() || std::ranges::contains(kSkippedDirs, std::string_view{name})) {
      continue;
    }
    if (name.starts_with('.') && name != ".clang-format" && name != ".clang-tidy") {
      continue;
    }
    std::error_code item_ec;
    const bool is_dir = entry.is_directory(item_ec);
    if (item_ec) {
      continue;
    }
    entries.push_back(ScannedDirItem{
        .entry = entry,
        .name = std::move(name),
        .is_dir = is_dir,
    });
  }

  std::ranges::sort(entries, [](const ScannedDirItem& a, const ScannedDirItem& b) {
    if (a.is_dir != b.is_dir) {
      return a.is_dir;
    }
    return a.name < b.name;
  });

  // At workspace root, reserve capacity for root-level files (e.g. README.md) so deep subdirectories never starve them.
  std::size_t sub_limit = entry_limit;
  if (depth == 0U) {
    const auto root_files = static_cast<std::size_t>(
        std::ranges::count_if(entries, [](const ScannedDirItem& item) { return !item.is_dir; }));
    sub_limit = (entry_limit > root_files) ? (entry_limit - root_files) : 0U;
  }

  for (const auto& item : entries) {
    const std::size_t limit_for_entry = (depth == 0U && item.is_dir) ? sub_limit : entry_limit;
    if (out.size() >= limit_for_entry) {
      if (depth == 0U && item.is_dir) {
        continue;
      }
      break;
    }
    std::error_code item_ec;
    const auto rel = std::filesystem::relative(item.entry.path(), root, item_ec);
    if (item_ec) {
      continue;
    }
    const auto parent = rel.has_parent_path() ? rel.parent_path().generic_string() : std::string{};
    const std::uint64_t sz = (!item.is_dir && item.entry.is_regular_file(item_ec))
                                 ? static_cast<std::uint64_t>(item.entry.file_size(item_ec))
                                 : 0U;
    out.push_back(WorkspaceFileEntry{
        .rel_path = rel.generic_string(),
        .name = item.name,
        .parent_dir = parent,
        .is_dir = item.is_dir,
        .size_bytes = sz,
        .extension = item.is_dir ? std::string{} : item.entry.path().extension().string(),
        .depth = depth,
    });
    if (item.is_dir && depth < kMaxWorkspaceDepth) {
      scan_dir_recursive(root, item.entry.path(), static_cast<std::uint8_t>(depth + 1U), sub_limit, out);
    }
  }
}

std::vector<WorkspaceFileEntry> scan_workspace_entries(const std::filesystem::path& root) {
  std::vector<WorkspaceFileEntry> out;
  out.reserve(256U);
  scan_dir_recursive(root, root, 0U, kMaxWorkspaceEntries, out);
  return out;
}

std::vector<StorageFileInfo> collect_storage_files(const std::filesystem::path& state_dir) {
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
  if (!impl_->started.load(std::memory_order_acquire) || impl_->stopping.load(std::memory_order_acquire) ||
      !impl_->runtime || !impl_->strand.has_value()) {
    auto scanned = bridge_detail::scan_workspace_entries(root);
    auto files = state_dir.empty() ? std::vector<StorageFileInfo>{} : bridge_detail::collect_storage_files(state_dir);
    Impl::StateWrite lock{*impl_};
    impl_->state.workspace_files = SharedVec<WorkspaceFileEntry>::from(std::move(scanned));
    if (!files.empty()) {
      impl_->state.settings.storage_files = SharedVec<StorageFileInfo>::from(std::move(files));
    }
    return;
  }
  asio::co_spawn(
      *impl_->strand,
      [this, root = std::move(root), state_dir = std::move(state_dir)]() -> async::Awaitable<void> {
        using ScanResult = std::pair<std::vector<WorkspaceFileEntry>, std::vector<StorageFileInfo>>;
        auto [scanned, files] = co_await asio::co_spawn(
            impl_->runtime->cpu_executor(),
            [root, state_dir]() -> async::Awaitable<ScanResult> {
              auto ws = bridge_detail::scan_workspace_entries(root);
              auto sf =
                  state_dir.empty() ? std::vector<StorageFileInfo>{} : bridge_detail::collect_storage_files(state_dir);
              co_return ScanResult{std::move(ws), std::move(sf)};
            },
            asio::use_awaitable);
        Impl::StateWrite lock{*impl_};
        impl_->state.workspace_files = SharedVec<WorkspaceFileEntry>::from(std::move(scanned));
        if (!files.empty()) {
          impl_->state.settings.storage_files = SharedVec<StorageFileInfo>::from(std::move(files));
        }
      },
      asio::detached);
}

core::Result<std::string> AgentBridge::read_workspace_file(std::string_view rel_path) const {
  if (rel_path.empty()) {
    return std::unexpected(core::Error::invalid_argument("Workspace file path must not be empty"));
  }
  std::filesystem::path req_path{rel_path};
  if (req_path.is_absolute()) {
    return std::unexpected(core::Error::permission_denied("Access denied: path must be workspace-relative"));
  }
  for (const auto& part : req_path) {
    if (part == "..") {
      return std::unexpected(core::Error::permission_denied("Access denied: path traversal is not permitted"));
    }
  }

  std::filesystem::path root;
  {
    std::lock_guard lock{impl_->mu};
    root = impl_->state.workspace_path;
  }
  if (root.empty()) {
    return std::unexpected(core::Error::invalid_argument("Workspace root is not configured"));
  }

  std::error_code ec;
  const auto canonical_root = std::filesystem::weakly_canonical(root, ec);
  if (ec) {
    return std::unexpected(core::Error::io("Unable to resolve workspace root"));
  }
  const auto candidate = std::filesystem::weakly_canonical(canonical_root / req_path, ec);
  if (ec || !bridge_detail::is_path_within_root(canonical_root, candidate)) {
    return std::unexpected(core::Error::permission_denied("Access denied: target escapes workspace boundary"));
  }
  if (!std::filesystem::is_regular_file(candidate, ec) || ec) {
    return std::unexpected(core::Error::not_found("Not a readable regular file"));
  }

  const auto file_size = std::filesystem::file_size(candidate, ec);
  if (ec) {
    return std::unexpected(core::Error::io("Failed to inspect file size"));
  }

  std::ifstream in{candidate, std::ios::binary};
  if (!in.is_open()) {
    return std::unexpected(core::Error::io("Failed to open file"));
  }

  const auto to_read = static_cast<std::size_t>(std::min<std::uintmax_t>(file_size, bridge_detail::kMaxPreviewBytes));
  std::string buf(to_read, '\0');
  if (to_read > 0U) {
    in.read(buf.data(), static_cast<std::streamsize>(to_read));
    buf.resize(static_cast<std::size_t>(in.gcount()));
  }

  const std::size_t probe_len = std::min<std::size_t>(buf.size(), 1024U);
  if (std::string_view{buf.data(), probe_len}.contains('\0')) {
    return std::unexpected(core::Error::invalid_argument(
        std::format("Binary file · {:.1f} KB — text preview unavailable", static_cast<double>(file_size) / 1024.0)));
  }

  if (file_size > bridge_detail::kMaxPreviewBytes) {
    buf.append(
        std::format("\n\n... [truncated at 32 KB · total {:.1f} KB] ...", static_cast<double>(file_size) / 1024.0));
  }
  return buf;
}

}  // namespace orangutan::vkui
