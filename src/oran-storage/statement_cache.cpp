// src/oran-storage/statement_cache.cpp — per-connection prepared-statement cache.

#include <oran/storage/statement_cache.hpp>

#include <algorithm>
#include <cstddef>
#include <expected>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <oran/core/error.hpp>
#include <oran/storage/sqlite.hpp>

namespace orangutan::storage {

namespace {

struct StringHash {
  using is_transparent = void;

  [[nodiscard]] std::size_t operator()(std::string_view text) const noexcept {
    return std::hash<std::string_view>{}(text);
  }

  [[nodiscard]] std::size_t operator()(const std::string& text) const noexcept {
    return std::hash<std::string_view>{}(text);
  }
};

[[nodiscard]] core::Error cache_not_open_error() {
  return core::Error{core::ErrorKind::conflict, "statement cache is not open"};
}

[[nodiscard]] core::Error already_leased_error(std::string_view sql) {
  return core::Error{core::ErrorKind::conflict, "statement is already leased"}.with("sql", std::string{sql});
}

[[nodiscard]] core::Error empty_sql_error() {
  return core::Error::invalid_argument("sql must not be empty");
}

}  // namespace

struct CachedStatement::Lease {
  std::weak_ptr<StatementCache::State> cache;
  std::string sql;
  Statement stmt;
  bool leased{false};
  bool orphaned{false};
};

struct StatementCache::State : std::enable_shared_from_this<State> {
  using EntryPtr = std::shared_ptr<CachedStatement::Lease>;
  using EntryList = std::list<EntryPtr>;

  std::size_t capacity{0};
  EntryList lru;
  std::unordered_map<std::string, EntryList::iterator, StringHash, std::equal_to<>> by_sql;
  std::size_t hits{0};
  std::size_t misses{0};
  std::size_t evictions{0};
};

StatementCache::StatementCache() noexcept = default;

StatementCache::~StatementCache() = default;

StatementCache::StatementCache(StatementCache&&) noexcept = default;

StatementCache& StatementCache::operator=(StatementCache&&) noexcept = default;

core::Result<StatementCache> StatementCache::open(StatementCacheOptions options) {
  if (options.capacity == 0) {
    return std::unexpected(core::Error::invalid_argument("statement cache capacity must be greater than zero"));
  }
  auto state = std::make_shared<State>();
  state->capacity = options.capacity;

  StatementCache cache;
  cache.state_ = std::move(state);
  return cache;
}

bool StatementCache::valid() const noexcept {
  return state_ != nullptr;
}

std::size_t StatementCache::capacity() const noexcept {
  return state_ ? state_->capacity : 0;
}

std::size_t StatementCache::size() const noexcept {
  return state_ ? state_->lru.size() : 0;
}

std::size_t StatementCache::hits() const noexcept {
  return state_ ? state_->hits : 0;
}

std::size_t StatementCache::misses() const noexcept {
  return state_ ? state_->misses : 0;
}

std::size_t StatementCache::evictions() const noexcept {
  return state_ ? state_->evictions : 0;
}

core::Result<CachedStatement> StatementCache::acquire(Connection& connection, std::string_view sql) {
  if (!state_) {
    return std::unexpected(cache_not_open_error());
  }
  if (sql.empty()) {
    return std::unexpected(empty_sql_error());
  }

  auto& state = *state_;

  if (auto it = state.by_sql.find(sql); it != state.by_sql.end()) {
    auto entry = *it->second;
    if (entry->leased) {
      return std::unexpected(already_leased_error(sql));
    }

    state.lru.splice(state.lru.begin(), state.lru, it->second);
    it->second = state.lru.begin();

    // Released entries are already reset and cleared in `CachedStatement::release()`.
    entry->leased = true;
    state.hits += 1;
    return CachedStatement{std::move(entry)};
  }

  auto prepared = connection.prepare(sql);
  if (!prepared) {
    state.misses += 1;
    return std::unexpected(std::move(prepared).error());
  }
  state.misses += 1;

  auto entry = std::make_shared<CachedStatement::Lease>();
  entry->cache = state.weak_from_this();
  entry->sql.assign(sql);
  entry->stmt = std::move(*prepared);
  entry->leased = true;

  if (state.lru.size() < state.capacity) {
    state.lru.push_front(entry);
    state.by_sql.emplace(entry->sql, state.lru.begin());
    return CachedStatement{std::move(entry)};
  }

  auto victim =
      std::ranges::find_last_if(state.lru, [](const State::EntryPtr& e) noexcept { return !e->leased; });
  if (victim.empty()) {
    entry->orphaned = true;
    return CachedStatement{std::move(entry)};
  }
  auto victim_it = victim.begin();

  state.by_sql.erase((*victim_it)->sql);
  state.lru.erase(victim_it);
  state.evictions += 1;

  state.lru.push_front(entry);
  state.by_sql.emplace(entry->sql, state.lru.begin());
  return CachedStatement{std::move(entry)};
}

void StatementCache::clear() noexcept {
  if (!state_) {
    return;
  }
  auto& state = *state_;
  state.by_sql.clear();
  for (auto it = state.lru.begin(); it != state.lru.end();) {
    if ((*it)->leased) {
      (*it)->orphaned = true;
    }
    it = state.lru.erase(it);
  }
  state.hits = 0;
  state.misses = 0;
  state.evictions = 0;
}

CachedStatement::CachedStatement(std::shared_ptr<Lease> lease) noexcept : lease_{std::move(lease)} {}

CachedStatement::~CachedStatement() {
  release();
}

CachedStatement::CachedStatement(CachedStatement&& other) noexcept : lease_{std::move(other.lease_)} {}

CachedStatement& CachedStatement::operator=(CachedStatement&& other) noexcept {
  if (this != &other) {
    release();
    lease_ = std::move(other.lease_);
  }
  return *this;
}

bool CachedStatement::valid() const noexcept {
  return lease_ != nullptr;
}

Statement& CachedStatement::statement() noexcept {
  return lease_->stmt;
}

const Statement& CachedStatement::statement() const noexcept {
  return lease_->stmt;
}

void CachedStatement::release() noexcept {
  if (!lease_) {
    return;
  }
  auto entry = std::move(lease_);
  auto cache = entry->cache.lock();

  if (entry->orphaned || !cache) {
    entry->leased = false;
    return;
  }

  // `sqlite3_reset()` replays the prior `sqlite3_step()` error code (e.g.
  // SQLITE_CONSTRAINT / SQLITE_BUSY) even though the reset itself succeeded; a
  // second reset on an already-reset healthy statement returns SQLITE_OK.
  auto reset = entry->stmt.reset();
  if (!reset && entry->stmt.valid()) {
    reset = entry->stmt.reset();
  }
  auto cleared = entry->stmt.clear_bindings();
  if (!reset || !cleared) {
    if (auto it = cache->by_sql.find(entry->sql); it != cache->by_sql.end() && *it->second == entry) {
      cache->lru.erase(it->second);
      cache->by_sql.erase(it);
    }
    entry->leased = false;
    return;
  }

  entry->leased = false;
}

}  // namespace orangutan::storage
