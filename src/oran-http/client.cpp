#include <oran/http/client.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <asio/associated_cancellation_slot.hpp>
#include <asio/associated_executor.hpp>
#include <asio/async_result.hpp>
#include <asio/cancellation_type.hpp>
#include <asio/executor_work_guard.hpp>
#include <asio/post.hpp>
#include <asio/strand.hpp>
#include <asio/this_coro.hpp>
#include <asio/use_awaitable.hpp>

#include <curl/curl.h>

#include <oran/core/error.hpp>

#include "_impl/sse_parser.hpp"

namespace orangutan::http {
namespace {

using orangutan::core::Error;

[[nodiscard]] core::Error curl_error(CURLcode code, std::string_view action) {
  const auto message = std::string{curl_easy_strerror(code)};
  switch (code) {
    case CURLE_OPERATION_TIMEDOUT:
      return core::Error{core::ErrorKind::timeout, "http request timed out"}.with("curl_error", message);
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_CONNECT:
    case CURLE_RECV_ERROR:
    case CURLE_SEND_ERROR:
    case CURLE_GOT_NOTHING:
      return core::Error::network("http transport failed")
          .with("curl_error", message)
          .with("action", std::string{action});
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
      return core::Error::network("http TLS verification failed")
          .with("curl_error", message)
          .with("action", std::string{action});
    default:
      return core::Error::upstream("http client failed")
          .with("curl_error", message)
          .with("action", std::string{action});
  }
}

[[nodiscard]] core::Error curl_multi_error(CURLMcode code, std::string_view action) {
  return core::Error::network("http multi transport failed")
      .with("curl_multi_error", curl_multi_strerror(code))
      .with("action", std::string{action});
}

class CurlGlobal {
public:
  CurlGlobal() : ok_{curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK} {}

  ~CurlGlobal() {
    if (ok_) {
      curl_global_cleanup();
    }
  }

  CurlGlobal(const CurlGlobal&) = delete;
  CurlGlobal& operator=(const CurlGlobal&) = delete;

  [[nodiscard]] bool ok() const noexcept {
    return ok_;
  }

private:
  bool ok_{false};
};

[[nodiscard]] CurlGlobal& curl_global() {
  static CurlGlobal global;
  return global;
}

using CurlEasy = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
using CurlMulti = std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)>;
using CurlShareHandle = std::unique_ptr<CURLSH, decltype(&curl_share_cleanup)>;

/// Thread-safe libcurl share handle for reusing TCP connections, DNS entries,
/// and TLS sessions across requests issued by one `Client`.
class CurlShare {
public:
  CurlShare() {
    if (!curl_global().ok()) {
      return;
    }
    auto handle = CurlShareHandle{curl_share_init(), curl_share_cleanup};
    if (handle == nullptr) {
      return;
    }
    if (curl_share_setopt(handle.get(), CURLSHOPT_USERDATA, this) != CURLSHE_OK ||
        curl_share_setopt(handle.get(), CURLSHOPT_LOCKFUNC, &CurlShare::lock) != CURLSHE_OK ||
        curl_share_setopt(handle.get(), CURLSHOPT_UNLOCKFUNC, &CurlShare::unlock) != CURLSHE_OK ||
        curl_share_setopt(handle.get(), CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT) != CURLSHE_OK ||
        curl_share_setopt(handle.get(), CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS) != CURLSHE_OK ||
        curl_share_setopt(handle.get(), CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION) != CURLSHE_OK) {
      return;
    }
    share_ = std::move(handle);
  }

  CurlShare(const CurlShare&) = delete;
  CurlShare& operator=(const CurlShare&) = delete;

  [[nodiscard]] CURLSH* get() const noexcept {
    return share_.get();
  }

private:
  static void lock(CURL* /*handle*/, curl_lock_data data, curl_lock_access /*access*/, void* userptr) {
    auto* self = static_cast<CurlShare*>(userptr);
    const auto idx = static_cast<std::size_t>(data);
    if (idx < self->mutexes_.size()) {
      self->mutexes_[idx].lock();
    }
  }

  static void unlock(CURL* /*handle*/, curl_lock_data data, void* userptr) {
    auto* self = static_cast<CurlShare*>(userptr);
    const auto idx = static_cast<std::size_t>(data);
    if (idx < self->mutexes_.size()) {
      self->mutexes_[idx].unlock();
    }
  }

  // Declared before `share_` so `curl_share_cleanup` runs while mutexes live.
  std::array<std::mutex, CURL_LOCK_DATA_LAST> mutexes_{};
  CurlShareHandle share_{nullptr, curl_share_cleanup};
};

class CurlHeaders {
public:
  CurlHeaders() = default;

  ~CurlHeaders() {
    if (headers_ != nullptr) {
      curl_slist_free_all(headers_);
    }
  }

  CurlHeaders(const CurlHeaders&) = delete;
  CurlHeaders& operator=(const CurlHeaders&) = delete;

  [[nodiscard]] core::Result<void> append(std::string_view name, std::string_view value) {
    constexpr auto has_ctl = [](std::string_view text) noexcept {
      return std::ranges::any_of(text, [](char c) noexcept { return c == '\r' || c == '\n' || c == '\0'; });
    };
    if (name.empty() || has_ctl(name) || name.contains(':')) {
      return std::unexpected(core::Error::invalid_argument("http header name is invalid"));
    }
    if (has_ctl(value)) {
      return std::unexpected(core::Error::invalid_argument("http header value contains control characters"));
    }
    const auto line = std::string{name} + ": " + std::string{value};
    auto* next = curl_slist_append(headers_, line.c_str());
    if (next == nullptr) {
      return std::unexpected(core::Error::internal("failed to allocate curl header list"));
    }
    headers_ = next;
    return {};
  }

  [[nodiscard]] curl_slist* get() const noexcept {
    return headers_;
  }

private:
  curl_slist* headers_{nullptr};
};

/// Unregisters the easy handle from the multi handle on scope exit.
class CurlEasyRegistration {
public:
  CurlEasyRegistration(CURLM* multi, CURL* easy) : multi_{multi}, easy_{easy} {}

  ~CurlEasyRegistration() {
    if (multi_ != nullptr && easy_ != nullptr) {
      curl_multi_remove_handle(multi_, easy_);
    }
  }

  CurlEasyRegistration(const CurlEasyRegistration&) = delete;
  CurlEasyRegistration& operator=(const CurlEasyRegistration&) = delete;

private:
  CURLM* multi_{nullptr};
  CURL* easy_{nullptr};
};

constexpr long kPollTimeoutMs = 1000;
constexpr std::size_t kMaxResponseHeaders = 256;
constexpr std::size_t kMaxResponseHeaderBytes = 256 * 1024;

/// Bridges Asio's cancellation slot to libcurl's `curl_multi_wakeup` so
/// in-flight cancellation wakes `curl_multi_poll` immediately without polling.
class CancellationFlag {
public:
  explicit CancellationFlag(bool requested = false) noexcept : requested_{requested} {}

  void request() noexcept {
    const std::scoped_lock lock{mutex_};
    requested_.store(true, std::memory_order_release);
    if (multi_ != nullptr) {
      curl_multi_wakeup(multi_);
    }
  }

  [[nodiscard]] bool requested() const noexcept {
    return requested_.load(std::memory_order_acquire);
  }

  void attach(CURLM* multi) noexcept {
    const std::scoped_lock lock{mutex_};
    multi_ = multi;
    if (requested_.load(std::memory_order_relaxed) && multi_ != nullptr) {
      curl_multi_wakeup(multi_);
    }
  }

  void detach() noexcept {
    const std::scoped_lock lock{mutex_};
    multi_ = nullptr;
  }

private:
  std::atomic_bool requested_;
  mutable std::mutex mutex_;
  CURLM* multi_{nullptr};
};

class MultiWakeupGuard {
public:
  MultiWakeupGuard(CancellationFlag& flag, CURLM* multi) noexcept : flag_{&flag} {
    flag_->attach(multi);
  }

  ~MultiWakeupGuard() {
    flag_->detach();
  }

  MultiWakeupGuard(const MultiWakeupGuard&) = delete;
  MultiWakeupGuard& operator=(const MultiWakeupGuard&) = delete;

private:
  CancellationFlag* flag_;
};

struct CancellationBridge {
  std::shared_ptr<CancellationFlag> flag;
  asio::cancellation_slot slot;
};

template <typename Handler>
[[nodiscard]] CancellationBridge make_cancellation_bridge(Handler& handler, bool initially_cancelled) {
  auto bridge = CancellationBridge{
      .flag = std::make_shared<CancellationFlag>(initially_cancelled),
      .slot = asio::get_associated_cancellation_slot(handler),
  };
  if (bridge.slot.is_connected()) {
    bridge.slot.assign([flag = bridge.flag](asio::cancellation_type_t type) {
      if (type != asio::cancellation_type::none) {
        flag->request();
      }
    });
  }
  return bridge;
}

[[nodiscard]] bool is_http_url(std::string_view url) noexcept {
  return url.starts_with("http://") || url.starts_with("https://");
}

[[nodiscard]] bool is_known_method(std::string_view method) noexcept {
  return method == "GET" || method == "POST" || method == "PUT" || method == "PATCH" || method == "DELETE" ||
         method == "HEAD";
}

[[nodiscard]] std::string_view trim_header_value(std::string_view value) noexcept {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1);
  }
  while (!value.empty() &&
         (value.back() == '\r' || value.back() == '\n' || value.back() == ' ' || value.back() == '\t')) {
    value.remove_suffix(1);
  }
  return value;
}

struct BodyState {
  std::string body;
  std::uint64_t max_bytes;
  bool exceeded{false};
};

std::size_t write_body(char* data, std::size_t size, std::size_t count, void* userdata) {
  auto* state = static_cast<BodyState*>(userdata);
  const auto bytes = size * count;
  if (state->body.size() + bytes > state->max_bytes) {
    // Returning fewer bytes than received aborts the transfer with
    // CURLE_WRITE_ERROR, which the caller surfaces as an IO error.
    state->exceeded = true;
    return 0;
  }
  state->body.append(data, bytes);
  return bytes;
}

struct HeaderState {
  std::vector<Header>* headers{nullptr};
  std::size_t total_bytes{0};
  bool exceeded{false};
};

std::size_t write_header(char* data, std::size_t size, std::size_t count, void* userdata) {
  auto* state = static_cast<HeaderState*>(userdata);
  const auto bytes = size * count;
  if (state->total_bytes + bytes > kMaxResponseHeaderBytes) {
    state->exceeded = true;
    return 0;
  }
  state->total_bytes += bytes;

  auto line = std::string_view{data, bytes};
  if (line.ends_with("\r\n")) {
    line.remove_suffix(2);
  } else if (line.ends_with('\n')) {
    line.remove_suffix(1);
  }

  const auto colon = line.find(':');
  if (colon == std::string_view::npos) {
    return bytes;
  }
  auto name = line.substr(0, colon);
  auto value = trim_header_value(line.substr(colon + 1));
  if (!name.empty()) {
    if (state->headers->size() >= kMaxResponseHeaders) {
      state->exceeded = true;
      return 0;
    }
    state->headers->push_back(Header{.name = std::string{name}, .value = std::string{value}});
  }
  return bytes;
}

[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool ascii_iequals(std::string_view lhs, std::string_view rhs) noexcept {
  return std::ranges::equal(lhs, rhs, [](char a, char b) noexcept { return ascii_lower(a) == ascii_lower(b); });
}

[[nodiscard]] bool ascii_icontains(std::string_view haystack, std::string_view needle) noexcept {
  return !std::ranges::search(haystack, needle, [](char a, char b) noexcept {
            return ascii_lower(a) == ascii_lower(b);
          }).empty();
}

[[nodiscard]] std::string redact_url_for_diagnostic(std::string_view url) {
  const auto cut = url.find_first_of("?#");
  if (cut != std::string_view::npos) {
    url = url.substr(0, cut);
  }
  const auto scheme_end = url.find("://");
  if (scheme_end == std::string_view::npos) {
    return std::string{url};
  }
  const auto authority_start = scheme_end + 3;
  const auto path_start = url.find('/', authority_start);
  const auto authority_end = path_start == std::string_view::npos ? url.size() : path_start;
  const auto authority = url.substr(authority_start, authority_end - authority_start);
  const auto at = authority.rfind('@');
  if (at == std::string_view::npos) {
    return std::string{url};
  }
  auto redacted = std::string{url.substr(0, authority_start)};
  redacted.append("<redacted>@");
  redacted.append(url.substr(authority_start + at + 1));
  return redacted;
}

[[nodiscard]] bool response_is_event_stream(CURL* easy, const std::vector<Header>& headers) {
  long status = 0;
  if (curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status) != CURLE_OK) {
    return false;
  }
  if (status < 200 || status >= 300) {
    return false;
  }
  return std::ranges::any_of(headers, [](const Header& header) {
    return ascii_iequals(header.name, "content-type") && ascii_icontains(header.value, "text/event-stream");
  });
}

// Userdata for the streaming write callback. Lives on the blocking transport
// thread for the duration of one request; the parser runs there, but each
// decoded event is posted to the caller's executor before the sink sees it.
struct StreamState {
  detail::SseParser parser;
  std::shared_ptr<const SseEventCallback> on_event;
  asio::any_io_executor completion_executor;
  CURL* easy{nullptr};
  const std::vector<Header>* headers{nullptr};
  std::string* error_body{nullptr};
  std::optional<bool> is_stream{};
  std::uint64_t fed_bytes{0};
  std::uint64_t max_bytes;
  bool exceeded{false};
};

std::size_t write_stream(char* data, std::size_t size, std::size_t count, void* userdata) {
  auto* state = static_cast<StreamState*>(userdata);
  const auto bytes = size * count;
  // One total wire-byte budget bounds both the SSE stream and the error
  // body: a slow trickle of valid chunks cannot accumulate unbounded
  // memory even though the request timeout only bounds wall-clock time.
  if (state->fed_bytes + bytes > state->max_bytes || state->parser.exceeded()) {
    state->exceeded = true;
    return 0;  // Short count -> curl aborts with CURLE_WRITE_ERROR.
  }
  state->fed_bytes += bytes;
  if (!state->is_stream.has_value()) {
    state->is_stream = response_is_event_stream(state->easy, *state->headers);
  }
  if (*state->is_stream) {
    state->parser.feed(std::string_view{data, bytes}, [state](SseEvent event) {
      if (!state->on_event || !*state->on_event) {
        return;
      }
      asio::post(state->completion_executor, [callback = state->on_event, payload = std::move(event)]() mutable {
        (*callback)(payload);
      });
    });
  } else if (state->error_body != nullptr) {
    state->error_body->append(data, bytes);
  }
  return bytes;
}

[[nodiscard]] core::Result<void> validate_request(const BodyRequest& request) {
  if (request.url.empty()) {
    return std::unexpected(Error::invalid_argument("http request url must be non-empty"));
  }
  if (!is_http_url(request.url)) {
    return std::unexpected(Error::invalid_argument("http request url must use http or https")
                               .with("url", redact_url_for_diagnostic(request.url)));
  }
  if (!is_known_method(request.method)) {
    return std::unexpected(
        Error::invalid_argument("http request method is not supported").with("method", request.method));
  }
  if (request.timeout.count() <= 0) {
    return std::unexpected(Error::invalid_argument("http request timeout must be positive"));
  }
  if (request.timeout.count() > std::numeric_limits<long>::max()) {
    return std::unexpected(Error::invalid_argument("http request timeout is too large"));
  }
  if (request.max_bytes == 0) {
    return std::unexpected(Error::invalid_argument("http request max_bytes must be positive"));
  }
  return {};
}

[[nodiscard]] core::Result<void> configure_easy(CURL* easy,
                                                CURLSH* share,
                                                const BodyRequest& request,
                                                CurlHeaders& headers,
                                                HeaderState* header_state,
                                                curl_write_callback body_callback,
                                                void* body_data) {
  for (const auto& header : request.headers) {
    auto appended = headers.append(header.name, header.value);
    if (!appended) {
      return std::unexpected(std::move(appended).error());
    }
  }

  if (share != nullptr && curl_easy_setopt(easy, CURLOPT_SHARE, share) != CURLE_OK) {
    return std::unexpected(Error::internal("failed to attach curl share handle"));
  }

  if (curl_easy_setopt(easy, CURLOPT_URL, request.url.c_str()) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, body_callback) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_WRITEDATA, body_data) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, write_header) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_HEADERDATA, header_state) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers.get()) != CURLE_OK ||
      curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, static_cast<long>(request.timeout.count())) != CURLE_OK) {
    return std::unexpected(Error::internal("failed to configure curl easy handle"));
  }

  if (request.method == "HEAD") {
    if (curl_easy_setopt(easy, CURLOPT_NOBODY, 1L) != CURLE_OK) {
      return std::unexpected(Error::internal("failed to configure curl HEAD request"));
    }
  } else if (request.method == "GET") {
    if (curl_easy_setopt(easy, CURLOPT_HTTPGET, 1L) != CURLE_OK) {
      return std::unexpected(Error::internal("failed to configure curl GET request"));
    }
  } else {
    if (curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, request.method.c_str()) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, request.body.data()) != CURLE_OK ||
        curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size())) != CURLE_OK) {
      return std::unexpected(Error::internal("failed to configure curl body request"));
    }
  }

  return {};
}

[[nodiscard]] core::Result<void> run_multi(CURLM* multi, CURL* easy, CancellationFlag& cancellation) {
  auto wakeup_guard = MultiWakeupGuard{cancellation, multi};
  auto add = curl_multi_add_handle(multi, easy);
  if (add != CURLM_OK) {
    return std::unexpected(curl_multi_error(add, "add_handle"));
  }
  auto registration = CurlEasyRegistration{multi, easy};

  int running = 0;
  auto code = curl_multi_perform(multi, &running);
  if (code != CURLM_OK) {
    return std::unexpected(curl_multi_error(code, "perform"));
  }

  while (running != 0) {
    if (cancellation.requested()) {
      return std::unexpected(Error::cancelled());
    }
    int active_fds = 0;
    code = curl_multi_poll(multi, nullptr, 0, kPollTimeoutMs, &active_fds);
    static_cast<void>(active_fds);
    if (code != CURLM_OK) {
      return std::unexpected(curl_multi_error(code, "poll"));
    }
    if (cancellation.requested()) {
      return std::unexpected(Error::cancelled());
    }
    code = curl_multi_perform(multi, &running);
    if (code != CURLM_OK) {
      return std::unexpected(curl_multi_error(code, "perform"));
    }
  }

  CURLMsg* message = nullptr;
  int queued = 0;
  while ((message = curl_multi_info_read(multi, &queued)) != nullptr) {
    if (message->msg == CURLMSG_DONE && message->easy_handle == easy) {
      if (message->data.result != CURLE_OK) {
        return std::unexpected(curl_error(message->data.result, "perform"));
      }
      return {};
    }
  }

  return std::unexpected(Error::network("http request finished without curl completion message"));
}

[[nodiscard]] core::Result<std::uint16_t> response_code(CURL* easy) {
  long status = 0;
  const auto code = curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
  if (code != CURLE_OK) {
    return std::unexpected(curl_error(code, "response_code"));
  }
  if (status < 0 || status > static_cast<long>(std::numeric_limits<std::uint16_t>::max())) {
    return std::unexpected(Error::upstream("http response status is out of range"));
  }
  return static_cast<std::uint16_t>(status);
}

}  // namespace

struct Client::Impl {
  explicit Impl(asio::any_io_executor executor) : blocking_executor{std::move(executor)} {}

  asio::any_io_executor blocking_executor;
  CurlShare share;

  [[nodiscard]] core::Result<BodyResponse> send_blocking(const BodyRequest& request,
                                                         CancellationFlag& cancellation) const {
    if (!curl_global().ok()) {
      return std::unexpected(Error::internal("curl global initialization failed"));
    }
    if (auto valid = validate_request(request); !valid) {
      return std::unexpected(std::move(valid).error());
    }
    if (cancellation.requested()) {
      return std::unexpected(Error::cancelled());
    }

    auto easy = CurlEasy{curl_easy_init(), curl_easy_cleanup};
    if (easy.get() == nullptr) {
      return std::unexpected(Error::internal("failed to allocate curl easy handle"));
    }
    auto multi = CurlMulti{curl_multi_init(), curl_multi_cleanup};
    if (multi.get() == nullptr) {
      return std::unexpected(Error::internal("failed to allocate curl multi handle"));
    }

    auto response = BodyResponse{};
    auto headers = CurlHeaders{};
    auto header_state = HeaderState{.headers = &response.headers};
    auto body_state = BodyState{.body = {}, .max_bytes = request.max_bytes};
    if (auto configured =
            configure_easy(easy.get(), share.get(), request, headers, &header_state, write_body, &body_state);
        !configured) {
      return std::unexpected(std::move(configured).error());
    }
    if (auto performed = run_multi(multi.get(), easy.get(), cancellation); !performed) {
      if (header_state.exceeded) {
        return std::unexpected(Error::network("http response headers exceeded limit"));
      }
      if (body_state.exceeded) {
        return std::unexpected(Error::network("http response body exceeded max_bytes")
                                   .with("max_bytes", std::to_string(request.max_bytes)));
      }
      return std::unexpected(std::move(performed).error());
    }

    auto status = response_code(easy.get());
    if (!status) {
      return std::unexpected(std::move(status).error());
    }
    response.status_code = *status;
    response.body = std::move(body_state.body);
    return response;
  }

  [[nodiscard]] core::Result<BodyResponse> send_streaming_blocking(const BodyRequest& request,
                                                                   SseEventCallback on_event,
                                                                   asio::any_io_executor completion_executor,
                                                                   CancellationFlag& cancellation) const {
    if (!curl_global().ok()) {
      return std::unexpected(Error::internal("curl global initialization failed"));
    }
    if (auto valid = validate_request(request); !valid) {
      return std::unexpected(std::move(valid).error());
    }
    if (cancellation.requested()) {
      return std::unexpected(Error::cancelled());
    }

    auto easy = CurlEasy{curl_easy_init(), curl_easy_cleanup};
    if (easy.get() == nullptr) {
      return std::unexpected(Error::internal("failed to allocate curl easy handle"));
    }
    auto multi = CurlMulti{curl_multi_init(), curl_multi_cleanup};
    if (multi.get() == nullptr) {
      return std::unexpected(Error::internal("failed to allocate curl multi handle"));
    }

    auto response = BodyResponse{};
    auto headers = CurlHeaders{};
    auto header_state = HeaderState{.headers = &response.headers};
    auto state = StreamState{
        .parser = detail::SseParser{},
        .on_event = std::make_shared<const SseEventCallback>(std::move(on_event)),
        .completion_executor = std::move(completion_executor),
        .easy = easy.get(),
        .headers = &response.headers,
        .error_body = &response.body,
        .is_stream = std::nullopt,
        .fed_bytes = 0,
        .max_bytes = request.max_bytes,
        .exceeded = false,
    };
    if (auto configured =
            configure_easy(easy.get(), share.get(), request, headers, &header_state, write_stream, &state);
        !configured) {
      return std::unexpected(std::move(configured).error());
    }
    if (auto performed = run_multi(multi.get(), easy.get(), cancellation); !performed) {
      if (header_state.exceeded) {
        return std::unexpected(Error::network("http response headers exceeded limit"));
      }
      if (state.exceeded) {
        return std::unexpected(
            Error::network("http response exceeded max_bytes").with("max_bytes", std::to_string(request.max_bytes)));
      }
      return std::unexpected(std::move(performed).error());
    }

    auto status = response_code(easy.get());
    if (!status) {
      return std::unexpected(std::move(status).error());
    }
    response.status_code = *status;
    return response;
  }
};

template <typename ImplPtr, typename CompletionToken>
auto async_send_on(asio::any_io_executor completion_executor,
                   asio::any_io_executor blocking_executor,
                   ImplPtr impl,
                   BodyRequest request,
                   bool initially_cancelled,
                   CompletionToken&& token) {
  return asio::async_initiate<CompletionToken, void(core::Result<BodyResponse>)>(
      [completion_executor = std::move(completion_executor),
       blocking_executor = std::move(blocking_executor),
       impl = std::move(impl),
       request = std::move(request),
       initially_cancelled](auto handler) mutable {
        auto cancellation = make_cancellation_bridge(handler, initially_cancelled);
        auto work = asio::make_work_guard(completion_executor);
        asio::post(blocking_executor,
                   [impl = std::move(impl),
                    request = std::move(request),
                    cancellation = std::move(cancellation),
                    handler = std::move(handler),
                    work = std::move(work)]() mutable {
                     auto result = impl->send_blocking(request, *cancellation.flag);
                     auto completion_executor = work.get_executor();
                     asio::post(completion_executor,
                                [handler = std::move(handler),
                                 result = std::move(result),
                                 cancellation = std::move(cancellation),
                                 work = std::move(work)]() mutable {
                                  if (cancellation.slot.is_connected()) {
                                    cancellation.slot.clear();
                                  }
                                  handler(std::move(result));
                                });
                   });
      },
      token);
}

template <typename ImplPtr, typename CompletionToken>
auto async_send_streaming_on(asio::any_io_executor completion_executor,
                             asio::any_io_executor blocking_executor,
                             ImplPtr impl,
                             BodyRequest request,
                             SseEventCallback on_event,
                             bool initially_cancelled,
                             CompletionToken&& token) {
  return asio::async_initiate<CompletionToken, void(core::Result<BodyResponse>)>(
      [completion_executor = std::move(completion_executor),
       blocking_executor = std::move(blocking_executor),
       impl = std::move(impl),
       request = std::move(request),
       on_event = std::move(on_event),
       initially_cancelled](auto handler) mutable {
        auto cancellation = make_cancellation_bridge(handler, initially_cancelled);
        auto event_executor = asio::any_io_executor{asio::make_strand(completion_executor)};
        auto work = asio::make_work_guard(event_executor);
        asio::post(
            blocking_executor,
            [impl = std::move(impl),
             request = std::move(request),
             on_event = std::move(on_event),
             completion_executor = std::move(event_executor),
             cancellation = std::move(cancellation),
             handler = std::move(handler),
             work = std::move(work)]() mutable {
              auto result =
                  impl->send_streaming_blocking(request, std::move(on_event), completion_executor, *cancellation.flag);
              auto resume_executor = work.get_executor();
              asio::post(resume_executor,
                         [handler = std::move(handler),
                          result = std::move(result),
                          cancellation = std::move(cancellation),
                          work = std::move(work)]() mutable {
                           if (cancellation.slot.is_connected()) {
                             cancellation.slot.clear();
                           }
                           handler(std::move(result));
                         });
            });
      },
      token);
}

Client::Client(asio::any_io_executor blocking_executor) : impl_{std::make_shared<Impl>(std::move(blocking_executor))} {}

Client::~Client() = default;

Client::Client(Client&&) noexcept = default;

Client& Client::operator=(Client&&) noexcept = default;

async::Awaitable<core::Result<BodyResponse>> Client::send(BodyRequest request) const {
  co_await asio::this_coro::throw_if_cancelled(false);
  auto completion_executor = co_await asio::this_coro::executor;
  const auto cancellation = co_await asio::this_coro::cancellation_state;
  const bool initially_cancelled = cancellation.cancelled() != asio::cancellation_type::none;
  if (initially_cancelled) {
    co_return std::unexpected(Error::cancelled());
  }

  auto impl = impl_;
  auto blocking_executor = impl->blocking_executor;
  co_return co_await async_send_on(std::move(completion_executor),
                                   std::move(blocking_executor),
                                   std::move(impl),
                                   std::move(request),
                                   initially_cancelled,
                                   asio::use_awaitable);
}

async::Awaitable<core::Result<BodyResponse>> Client::send_streaming(BodyRequest request,
                                                                    SseEventCallback on_event) const {
  co_await asio::this_coro::throw_if_cancelled(false);
  auto completion_executor = co_await asio::this_coro::executor;
  const auto cancellation = co_await asio::this_coro::cancellation_state;
  const bool initially_cancelled = cancellation.cancelled() != asio::cancellation_type::none;
  if (initially_cancelled) {
    co_return std::unexpected(Error::cancelled());
  }

  auto impl = impl_;
  auto blocking_executor = impl->blocking_executor;
  co_return co_await async_send_streaming_on(std::move(completion_executor),
                                             std::move(blocking_executor),
                                             std::move(impl),
                                             std::move(request),
                                             std::move(on_event),
                                             initially_cancelled,
                                             asio::use_awaitable);
}

}  // namespace orangutan::http
