#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "crowdy/core/result.hpp"
#include "crowdy/graphql/cancel.hpp"

/// Pluggable HTTP transport. The default implementation (curlTransport())
/// wraps libcurl; engine wrappers substitute their own HTTP stack (e.g. an
/// engine HTTP module) by implementing IHttpTransport.
///
/// Transports must be safe to call from multiple threads.
///
/// A transport must not follow an HTTP redirect (0.96.0): return the 3xx as the response
/// it is. A request carries the player's bearer token and, for a sign-in, a password in
/// its body, and a redirect would send them to wherever a Location header says. The
/// default transport follows none. An engine's HTTP stack that follows redirects by
/// default has a switch for it; turn it off for the transport you inject.
namespace crowdy::graphql {

/// The largest response body a client accepts by default (0.85.0): 128 MiB, well above
/// the largest page the Game API answers (1,000 chunks with 262,144 voxel states).
inline constexpr std::size_t kDefaultMaxResponseBytes = std::size_t{128} * 1024 * 1024;

/// How long a request waits for a connection by default, in milliseconds (0.96.0,
/// cks-minecraft-mod MC-42): 5 seconds. See HttpRequest::connectTimeoutMs.
inline constexpr long kDefaultConnectTimeoutMs = 5000;

struct HttpRequest {
  std::string url;
  std::string method = "POST";
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  long timeoutMs = 60000;
  /// The largest body to accept, counted after decompression. A transport that honors
  /// it stops reading past it and reports Errc::ResponseTooLarge; GraphQLClient refuses
  /// a larger body from any transport before parsing it.
  std::size_t maxResponseBytes = kDefaultMaxResponseBytes;
  /// Set when the caller can cancel this request (GraphQLClient's RequestOptions).
  /// A transport that honors it ends the request once `cancel->cancelled()` and
  /// reports Errc::Cancelled; one that ignores it lets the request run, and
  /// GraphQLClient still reports it cancelled. The timeout applies either way.
  std::optional<CancelToken> cancel;
  /// How long to wait for a connection, apart from `timeoutMs`, which is for the whole
  /// request (0.96.0, cks-minecraft-mod MC-42): the name looked up, the TCP connection
  /// made and, for https, the TLS handshake done. 0 or less sets none, and `timeoutMs`
  /// alone ends the request. It is never longer than `timeoutMs`: the default transport
  /// uses the shorter of the two.
  ///
  /// WHY IT IS APART. With one timeout, a call to an address where nothing answers took
  /// the whole of it before it counted as not reaching CK: 15 seconds for a game server's
  /// players' clients, 140 calls of 15 seconds each before 64 clients had moved. A
  /// connection is made quickly or not at all, and an answer may be slow for good reason,
  /// so the two are told apart. The time running out here is reported
  /// as Errc::Timeout like any other, which graphql::gotNoAnswer counts.
  ///
  /// A transport you inject should honor it where its HTTP stack has a connect timeout.
  /// It is the last member so that positional initialization written before it still
  /// means what it did.
  long connectTimeoutMs = kDefaultConnectTimeoutMs;
};

struct HttpResponse {
  int status = 0;
  std::string body;
};

/// Result of an HTTP round trip. status.ok() means the request completed and
/// `response` holds whatever the server returned (any HTTP status code); a
/// non-ok status is a transport-level failure (DNS, TLS, connection, timeout)
/// with detail in `errorMessage`.
struct HttpOutcome {
  Status status;
  HttpResponse response;
  std::string errorMessage;
};

class IHttpTransport {
 public:
  virtual ~IHttpTransport() = default;
#ifndef CROWDY_NO_EXCEPTIONS
  /// Throws CrowdyNetworkError / CrowdyTimeoutError on transport failure.
  /// Non-2xx statuses are returned, not thrown (the GraphQL client decides).
#else
  /// Compatibility method for existing injected transports. Implementations
  /// compiled without exceptions must return an empty response on failure and
  /// should override sendOutcome() to preserve a typed transport status.
#endif
  virtual HttpResponse send(const HttpRequest& request) = 0;

  /// Non-throwing transport entry point used internally by GraphQLClient.
  /// Existing exception-enabled transports only overriding send() remain
  /// source-compatible: the default adapter catches and translates failures.
  /// A transport compiled with exceptions disabled should override this method
  /// to report failures instead of relying on send().
  virtual HttpOutcome sendOutcome(const HttpRequest& request) noexcept;
};

/// Default libcurl transport. Maintains a per-instance cookie jar so sticky
/// load-balancer cookies persist across requests. Only available when built
/// with CROWDY_WITH_CURL (the default); returns null otherwise.
std::shared_ptr<IHttpTransport> makeCurlTransport();

/// Async, non-blocking, non-throwing HTTP transport. This is the interface a
/// game engine implements over its own async HTTP stack (Unreal FHttpModule,
/// Unity UnityWebRequest, Godot HTTPRequest) so API calls never block a frame
/// and never throw. sendAsync starts the request and invokes `cb` exactly once
/// when it finishes; the callback may run on any thread, so route it through a
/// Dispatcher to land on the game thread.
class IAsyncHttpTransport {
 public:
  virtual ~IAsyncHttpTransport() = default;
  virtual void sendAsync(const HttpRequest& request,
                         std::function<void(HttpOutcome)> cb) = 0;
};

/// Adapts a synchronous IHttpTransport to the async interface by running the
/// blocking send inline and invoking the callback before returning. Useful as
/// a fallback and for tests; a real engine transport avoids the block.
std::shared_ptr<IAsyncHttpTransport> makeInlineAsyncTransport(
    std::shared_ptr<IHttpTransport> sync);

/// Serial worker-thread adapter for native clients that need nonblocking
/// callback pumps but do not inject an engine HTTP stack. Requests execute
/// away from the game thread; GraphQLClient still delivers completions through
/// Dispatcher/poll().
std::shared_ptr<IAsyncHttpTransport> makeThreadedAsyncTransport(
    std::shared_ptr<IHttpTransport> sync);

}  // namespace crowdy::graphql
