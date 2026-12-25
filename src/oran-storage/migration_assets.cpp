// src/oran-storage/migration_assets.cpp — built-in (compile-time embedded) migrations.
//
// Embeds canonical SQL schemas at compile time via C++26 `#embed`, so binaries
// run from any CWD without filesystem lookup. Explicit `migrations_directory`
// overrides still take precedence when supplied by the caller.

#include <oran/storage/migrations.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <string>

namespace orangutan::storage {

namespace {

constexpr unsigned char kAuditInitialBytes[] = {
#embed "migrations/audit/0001-audit-initial.sql"
};

constexpr unsigned char kSessionsInitialBytes[] = {
#embed "migrations/sessions/0001-sessions-initial.sql"
};

template <std::size_t N>
[[nodiscard]] std::string to_sql_string(const unsigned char (&bytes)[N]) {
  return std::string{reinterpret_cast<const char*>(bytes), N};
}

}  // namespace

std::span<const Migration> built_in_audit_migrations() {
  static const std::array<Migration, 1> kMigrations{
      Migration{
          .version = 1,
          .name = "audit-initial",
          .sql = to_sql_string(kAuditInitialBytes),
      },
  };
  return kMigrations;
}

std::span<const Migration> built_in_session_migrations() {
  static const std::array<Migration, 1> kMigrations{
      Migration{
          .version = 1,
          .name = "sessions-initial",
          .sql = to_sql_string(kSessionsInitialBytes),
      },
  };
  return kMigrations;
}

std::span<const Migration> built_in_trace_migrations() {
  return built_in_audit_migrations();
}

}  // namespace orangutan::storage
