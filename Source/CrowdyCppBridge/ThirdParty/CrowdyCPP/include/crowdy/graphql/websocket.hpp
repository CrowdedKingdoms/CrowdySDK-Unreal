#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "crowdy/core/result.hpp"

/// Replaceable, engine-neutral WebSocket transport primitives. Implementations
/// own their I/O model; callbacks may move between arbitrary transport threads,
/// but one connection must preserve wire order and invoke them serially.
/// GraphQLSubscriptionClient protects protocol state and routes every user
/// callback through Dispatcher.
namespace crowdy::graphql {

inline constexpr std::size_t kDefaultWebSocketFrameLimit = 1024U * 1024U;

enum class WebSocketFrameKind {
  Text,
  Binary,
  Ping,
  Pong,
};

struct WebSocketFrame {
  WebSocketFrameKind kind = WebSocketFrameKind::Text;
  std::string payload;
};

enum class WebSocketErrorKind {
  Unavailable,
  Resolve,
  Tls,
  Connection,
  Timeout,
  Io,
  Protocol,
  FrameTooLarge,
  InvalidUtf8,
  Cancelled,
};

struct WebSocketError {
  WebSocketErrorKind kind = WebSocketErrorKind::Io;
  Status status = Errc::SocketError;
  std::string message;
  /// Whether opening a fresh connection without changing the request may work.
  bool retryable = true;
  /// The HTTP status of an upgrade the server answered with something other than 101, or 0.
  /// A ck-exec gateway answers a refused connect token 401 and a session cap 429.
  int httpStatus = 0;
  /// That answer's body, when the transport can read it: a ck-exec gateway puts its reason
  /// there. The libcurl transport cannot (libcurl ends a refused upgrade at its headers), so
  /// it reports the status alone.
  std::string httpBody;
};

struct WebSocketCloseInfo {
  std::uint16_t code = 1006;
  std::string reason;
  bool clean = false;
};

enum class WebSocketEventKind {
  Open,
  Frame,
  Close,
  Error,
};

struct WebSocketEvent {
  WebSocketEventKind kind = WebSocketEventKind::Error;
  WebSocketFrame frame;
  WebSocketCloseInfo close;
  WebSocketError error;
};

using WebSocketEventCallback = std::function<void(WebSocketEvent)>;

struct WebSocketConnectRequest {
  std::string url;
  std::string subprotocol = "graphql-transport-ws";
  long connectTimeoutMs = 10000;
  /// Hard limit for one reassembled inbound or outbound WebSocket message.
  std::size_t maxFrameBytes = kDefaultWebSocketFrameLimit;
};

class IWebSocketConnection {
 public:
  virtual ~IWebSocketConnection() = default;

  /// Start I/O and install the event callback. Called exactly once. The
  /// callback may run synchronously before start() returns and later from any
  /// transport thread.
  virtual void start(WebSocketEventCallback callback) = 0;

  /// Queue or send one frame. Thread-safe and non-blocking for engine
  /// transports. A later send failure is reported through the event callback.
  virtual Status send(WebSocketFrame frame) = 0;

  /// Begin an idempotent close handshake. Thread-safe and non-blocking.
  virtual void close(std::uint16_t code = 1000, std::string_view reason = {}) = 0;
};

class IWebSocketTransport {
 public:
  virtual ~IWebSocketTransport() = default;

  /// Create a dormant connection. No callbacks or I/O occur until start().
  /// Returning null reports that the connection could not be created.
  virtual std::shared_ptr<IWebSocketConnection> createConnection(
      const WebSocketConnectRequest& request) = 0;
};

/// Optional default transport backed by libcurl's WebSocket API. Returns null
/// when CrowdyCPP was built without a compatible libcurl; injected transports
/// remain fully supported in that build.
///
/// It also returns null when the build has the transport and THE LIBCURL THE PROGRAM RUNS
/// WITH DOES NOT: older than 8.13, or built without `ws` and `wss`. That happens when a
/// consumer links another libcurl than the one CrowdyCPP was built with. GraphQL
/// subscriptions AND HUB CONNECTIONS (ExecAPI::connect, connectAsServer, call, callAs,
/// vouch) then have no transport. The installed CMake package refuses such a libcurl at
/// configure time, and CrowdyClient logs an error when it starts without a transport that
/// its build has.
std::shared_ptr<IWebSocketTransport> makeCurlWebSocketTransport();
/// Whether makeCurlWebSocketTransport() answers a transport in this program, now: the
/// build has it and the libcurl in use supports it. Check it at startup.
bool curlWebSocketTransportAvailable() noexcept;
/// Whether this build of CrowdyCPP carries the libcurl WebSocket transport at all
/// (0.98.0). True with curlWebSocketTransportAvailable() false means the program is
/// running with another libcurl than the SDK was built with.
bool curlWebSocketTransportBuilt() noexcept;

}  // namespace crowdy::graphql
