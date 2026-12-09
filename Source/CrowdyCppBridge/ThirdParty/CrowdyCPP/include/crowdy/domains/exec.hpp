#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "crowdy/core/result.hpp"
#include "crowdy/domains/domain_base.hpp"
#include "crowdy/domains/types.hpp"
#include "crowdy/graphql/dispatcher.hpp"
#include "crowdy/generated/enums.hpp"
#include "crowdy/generated/operations.hpp"
#include "crowdy/graphql/json.hpp"
#include "crowdy/graphql/websocket.hpp"

/// client.exec() — ck-exec: a player's connection to the
/// execution host that runs an app's hubs (stateful, one instance per key) and
/// spokes (stateless, replicated), and a developer's deploys.
///
///   auto exec = client.exec().connect(appId, {.nodeType = "arena", .key = "m1"});
///   exec->call("arena", "m1", "state", {}, [](crowdy::domains::ExecReply r) {
///     if (r.ok()) render(r.value());
///   });
///   client.poll();  // callbacks run here, as for every async surface
///
/// `connect` asks the Game API for a host (`execConnect`, with the app-scoped
/// token of `appId` as the session token) and opens a WebSocket to its gateway.
/// Frames are ck-exec's client protocol; payloads are MessagePack
/// (graphql::Json::toMsgpack / fromMsgpack). The connection recovers by itself:
/// a closed socket or a `Moved` reply asks for a host again, renews every
/// subscription, and retries the call once. A close because the player's access
/// ended (kExecCloseAccessEnded) is final instead. Mirrors CrowdyJS `client.exec`.
/// See https://docs.dev.crowdedkingdoms.com/exec/intro.
namespace crowdy::domains {

/// Call statuses as the gateway sends them, by wire value.
enum class ExecStatus : std::uint8_t {
  Ok = 0,
  AppError = 1,
  Busy = 2,
  Moved = 3,
  NotFound = 4,
  DeadlineExceeded = 5,
  Denied = 6,
  RateLimited = 7,
  Unavailable = 8,
  Internal = 9,
  Trapped = 10,
  BadRequest = 11,
  /// The app is paused by billing. Not retryable.
  AppPaused = 12,
  /// The whole app is switched off.
  AppDisabled = 13,
  /// This node type is switched off.
  TypeDisabled = 14,
  Unknown = 255,
};

std::string_view execStatusName(ExecStatus status) noexcept;
ExecStatus execStatusFromWire(std::uint8_t value) noexcept;
/// Busy, Moved, Unavailable and RateLimited: trying again later can succeed.
bool execStatusRetryable(ExecStatus status) noexcept;

/// ck-exec's client protocol, one WebSocket binary message per frame.
namespace exec_wire {

struct ClientFrame {
  /// CallAs (0x05, ck-exec 0.25.0): a call an organization's server makes for one of its
  /// players. `rid:u32 player:u64 type:str8 key:str16 method:str8 payload:rest`; a gateway
  /// takes it only on a server connection.
  ///
  /// Vouch (0x06, ck-exec 0.27.0): a server shows a player's pass. `rid:u32 player:u64
  /// pass:str16`, nothing after the pass; a gateway takes it only on a server connection.
  /// The pass travels in `payload` and the names stay empty. A host before ck-exec 0.27.0
  /// does not know the frame and ends the session that sends it.
  enum class Kind { Call, Subscribe, Unsubscribe, Ping, CallAs, Vouch };
  Kind kind = Kind::Call;
  std::uint32_t rid = 0;  // the ping nonce for Ping
  std::string nodeType;
  std::string key;
  std::string method;  // the topic for Subscribe / Unsubscribe
  std::string payload;  // the pass for Vouch
  /// CallAs and Vouch: the player the server acts for (the player's user id).
  std::uint64_t player = 0;
};

struct ServerFrame {
  enum class Kind { Reply, Push, Pong };
  Kind kind = Kind::Reply;
  std::uint32_t rid = 0;  // the pong nonce for Pong
  std::uint8_t status = 0;
  std::string nodeType;
  std::string key;
  std::string topic;
  std::string payload;
};

/// InvalidArgument when a name does not fit its length prefix, or a Vouch's pass is longer
/// than kExecPlayerPassMaxBytes.
Result<std::string> encode(const ClientFrame& frame);
/// Malformed for a truncated frame or an unknown type.
Result<ServerFrame> decode(std::string_view bytes);

}  // namespace exec_wire

/// The code a gateway refuses a call-as with when the app requires the player's pass and
/// the server has shown none that is still good on this connection (ck-exec 0.27.0): the
/// reply is `Denied` and its message starts with this code and a colon. The sentence after
/// the colon may change; match the code (ExecReply::passRequired()).
inline constexpr std::string_view kExecPassRequiredCode = "PASS_REQUIRED";
/// The code a gateway refuses a vouch with when it does not take the pass (expired, for
/// another player, app or organization, or not a pass): `Denied`, the message starting
/// with this code and a colon (ExecReply::passInvalid()).
inline constexpr std::string_view kExecPassInvalidCode = "PASS_INVALID";
/// How a call to a hub whose own start failed is answered (ck-exec 0.28.0): `Unavailable`,
/// with a message that starts with this code, a colon and a space
/// (ExecReply::startFailed()). CrowdyJS `EXEC_START_FAILED`.
inline constexpr std::string_view kExecStartFailedCode = "START_FAILED";
/// The longest pass a gateway decodes, in bytes. A host ends the session of a vouch whose
/// pass is longer, so ExecConnection::vouch refuses one without sending it.
inline constexpr std::size_t kExecPlayerPassMaxBytes = 2048;
static_assert(kExecPlayerPassMaxBytes == detail::kPassMaxBytes, "one bound for a pass, where it is read and where it is shown");

/// Where a player connects, and the connect token for it (about a minute).
struct ExecEndpoint {
  std::string gatewayUrl;
  std::string token;
  std::string host;
};

/// A call's answer. The SDK never retries a `Busy` reply: a gateway refuses a player's
/// calls over its limit (120 per 10 s per player and app on a host) as `Busy` with a
/// message starting "rate limited", and calling again before `retryAfterMs()` is refused
/// again.
struct ExecReply {
  ExecStatus status = ExecStatus::Unavailable;
  /// MessagePack for Ok; the refusal's message (UTF-8) otherwise.
  std::string payload;

  bool ok() const { return status == ExecStatus::Ok; }
  bool retryable() const { return execStatusRetryable(status); }
  /// The caller's call limit refused it (`Busy` "rate limited ...", or `RateLimited`).
  bool rateLimited() const;
  /// The connection could not be made because the Application API was shedding load
  /// (0.95.0): its connect call was refused PLATFORM_BUSY, and the message names the code.
  /// Wait `retryAfterMs()`, then call again (the next call connects again).
  bool platformBusy() const;
  /// A call-as was refused because the app requires the player's pass (`setCallAsPolicy`)
  /// and this connection holds none for the player that is still good (0.97.0, ck-exec
  /// 0.27.0): `Denied`, the message starting `PASS_REQUIRED:`. No handler ran. Take the
  /// player's pass (AppTokenResponse::playerPass on the answer the player's token came in,
  /// or PortalAPI::playerPass for a token in hand), show it with ExecConnection::vouch,
  /// then call again. Passes belong to a connection and expire with
  /// the app token they came with, so this is also what a call-as answers after a
  /// reconnect or once the pass has run out.
  bool passRequired() const;
  /// A vouch was refused because the gateway does not take the pass (0.97.0, ck-exec
  /// 0.27.0): `Denied`, the message starting `PASS_INVALID:`. The pass has expired, is for
  /// another player, app or organization, or is not a pass. ExecConnection::vouch answers
  /// the same way, without sending anything, for a pass that is empty or longer than
  /// kExecPlayerPassMaxBytes. Showing the same pass again does not help: get a new one.
  bool passInvalid() const;
  /// The call reached a hub whose own start failed (0.98.0, ck-exec 0.28.0): `Unavailable`,
  /// with a message that starts `START_FAILED: `. The hub did not run the call. CALLING
  /// AGAIN AT ONCE DOES NOT HELP: the platform holds the hub back and tries its start again
  /// later (ExecAPI::instances with `heldBack` says since when, and when next). If your
  /// code calls again on every `Unavailable`, or on every retryable() reply, exclude this
  /// one. retryable() stays true for it, as for every `Unavailable`. True for nothing else:
  /// another status, or `Unavailable` with any other message.
  bool startFailed() const;
  /// How long to wait before calling again, when a rate-limit refusal or a PLATFORM_BUSY
  /// refusal of the connect call says (`retry in N ms`). A gateway's or the API's word, so
  /// it is never more than kMaxRetryAfterWaitMs (30 s), whatever the message says (0.95.0).
  std::optional<long> retryAfterMs() const;
  /// The payload decoded from MessagePack (a null Json when it is not).
  graphql::Json value() const { return graphql::Json::fromMsgpack(payload); }
  std::string message() const { return ok() ? std::string() : payload; }
};

/// A published message on a topic this connection subscribes to.
struct ExecPush {
  std::string nodeType;
  std::string key;
  std::string topic;
  std::string payload;

  graphql::Json value() const { return graphql::Json::fromMsgpack(payload); }
};

/// Why a hub connection's connect call (`execConnect`, `execConnectAsDeveloper`,
/// `execConnectAsServer`) failed (ExecConnection::lastConnectFailure(), 0.95.0): the
/// Application API's refusal code and its `retryAfterMs`. See ApiFailure.
using ExecConnectFailure = ApiFailure;

using ExecReplyCallback = std::function<void(ExecReply)>;
using ExecPushHandler = std::function<void(const ExecPush&)>;
/// Finds a host: calls `found` once, from any thread.
using ExecDial = std::function<void(std::function<void(Result<ExecEndpoint>)> found)>;

struct ExecConnectOptions {
  /// Put the player on the host running this node type (with `key`).
  std::string nodeType;
  /// The instance key within `nodeType`; empty for the root hub or a spoke.
  std::string key;
  /// How long a call waits for its reply.
  long callTimeoutMs = 10000;
  long openTimeoutMs = 10000;
  /// Connect again when the socket closes unexpectedly. Each wait is half its backoff plus up to
  /// as much again at random, doubling from `initialReconnectDelayMs` to `maxReconnectDelayMs`.
  bool reconnect = true;
  long initialReconnectDelayMs = 250;
  long maxReconnectDelayMs = 5000;
};

/// Filters for `ExecAPI::logs`. Empty strings and negative numbers mean "not set".
struct ExecLogsQuery {
  std::string nodeType;
  std::string key;
  /// The least severe level included: 0 errors only ... 3 everything (the default).
  int maxLevel = -1;
  /// Only lines older than this line id, to page back.
  std::string before;
  /// At most this many lines (default 100, at most 500).
  int limit = -1;
  /// Only lines of this flow (a line's `flow`, 32 hex digits): one call through every hub
  /// and host. `ExecAPI::logs` only; mod logs take no flow.
  std::string flow;
};

/// What ExecAPI::callAsPolicy and setCallAsPolicy answer, read with a check (0.98.0). The
/// two calls answer the JSON as it came, and `answer["requiresPass"].asBool()` is false for
/// an answer that does not carry the field at all, which reads as "the pass is not
/// required". of() does not guess: it answers a policy only when the answer states one.
struct ExecCallAsPolicy {
  std::string appId;
  bool requiresPass = false;

  /// The policy `answer` states, or nullopt when it states none: it is not an object, or
  /// its `requiresPass` is missing or is not a boolean. A failed call in a
  /// CROWDY_NO_EXCEPTIONS build answers an empty Json, which is nullopt here.
  static std::optional<ExecCallAsPolicy> of(const graphql::Json& answer);
};

/// Which instances ExecAPI::instances lists (0.98.0, Application API v2.97.0). Left as it
/// is: every instance of the app.
struct ExecInstancesFilter {
  /// `true`: only the instances the platform is holding back. `false`: only those it is
  /// not. Unset: both.
  std::optional<bool> heldBack;
  /// Only instances of this node type: a type of the manifest, or a mod as `mod:<name>`.
  /// Empty: every type.
  std::string nodeType;
  /// Only the instance with this key. Unset: every key. An empty string is a key of its
  /// own (the root hub's, and a spoke's).
  std::optional<std::string> key;
};

/// The close code a host ends a session with when the player's access ended: a suspension,
/// a revoke, a sign-out or an account block (ck-exec 0.16). Final: the connection does not
/// reconnect, and ExecConnection::onAccessEnded listeners hear the reason. CrowdyJS
/// `EXEC_CLOSE_ACCESS_ENDED`.
inline constexpr std::uint16_t kExecCloseAccessEnded = 4403;

/// One player's connection to a ck-exec host. Thread-safe. Every callback runs
/// through the dispatcher (CrowdyClient::poll()); without one, on the
/// transport's thread.
class ExecConnection {
 public:
  ExecConnection(std::shared_ptr<graphql::IWebSocketTransport> transport,
                 std::shared_ptr<graphql::Dispatcher> dispatcher, ExecDial dial,
                 ExecConnectOptions options = {});
  ~ExecConnection();

  ExecConnection(const ExecConnection&) = delete;
  ExecConnection& operator=(const ExecConnection&) = delete;

  /// A connection to a known gateway with a connect token you already have
  /// (tools and tests). It does not reconnect, and it dials the URL it is given:
  /// `execGatewayRefusal` judges only what the Game API names.
  static std::shared_ptr<ExecConnection> open(
      std::shared_ptr<graphql::IWebSocketTransport> transport,
      std::shared_ptr<graphql::Dispatcher> dispatcher, ExecEndpoint endpoint,
      ExecConnectOptions options = {});

  /// A server connection (ck-exec 0.25.0): one hub connection an organization's game server
  /// opens for itself, from the gateway, connect token and host the Application API's
  /// `execConnectAsServer` answered. Its plain calls are the server's own
  /// (`Caller::Org { player: None }` in a hub), and `callAs` makes a call for one of the
  /// organization's players. Like `open` it dials the URL it is given and never reconnects:
  /// `ExecConnectOptions::reconnect` is ignored here, because the one connect token it holds
  /// lasts about a minute and opens one socket. When the socket closes, calls in flight
  /// fail `Unavailable`. A call made after that dials the same URL once more with the same
  /// connect token, as on `open`, and a gateway refuses a token that is spent. A server that
  /// should reconnect uses `connectAsServer` (or `ExecAPI::connectAsServer`), which asks for
  /// a fresh connect token each time.
  ///
  /// FOR AN ORGANIZATION'S OWN SERVERS. The connect token comes from the org token, which
  /// never reaches a player's device.
  static std::shared_ptr<ExecConnection> openAsServer(
      std::shared_ptr<graphql::IWebSocketTransport> transport,
      std::shared_ptr<graphql::Dispatcher> dispatcher, ExecEndpoint endpoint,
      ExecConnectOptions options = {});
  /// A server connection that reconnects: `dial` answers a fresh `execConnectAsServer`
  /// result each time it is asked. Returns at once; calls made meanwhile wait for the
  /// connection. Pin it with `pinGateway` as for any connection you build over an ExecDial.
  static std::shared_ptr<ExecConnection> connectAsServer(
      std::shared_ptr<graphql::IWebSocketTransport> transport,
      std::shared_ptr<graphql::Dispatcher> dispatcher, ExecDial dial,
      ExecConnectOptions options = {});
  /// True for a connection made by `openAsServer` or `connectAsServer`.
  bool isServer() const;

  /// Start connecting. `done` fires once: Ok when open, the failure otherwise
  /// (Rejected when the gateway refused the connect token, `lastFailure()` says why).
  /// Calls made before then wait for the connection.
  void connect(std::function<void(Status)> done = {});

  /// Call a node's endpoint with raw bytes. `done` fires once. `timeoutMs` above 0 replaces
  /// ExecConnectOptions::callTimeoutMs for this call.
  void callRaw(std::string nodeType, std::string key, std::string method,
               std::string payload, ExecReplyCallback done, long timeoutMs = 0);
  /// Call with `args` as MessagePack; decode the reply with ExecReply::value().
  void call(std::string nodeType, std::string key, std::string method,
            const graphql::JVal& args, ExecReplyCallback done, long timeoutMs = 0);
  /// Call a node's endpoint for one of the organization's players, on a server connection
  /// (client frame 0x05). The hub sees `Caller::Org { player: Some(player) }`: the platform
  /// checks the connection is the app's organization's, and the player is the
  /// organization's word. `player` is the player's user id; player 0 is the server's own
  /// call, as `callRaw` makes it. Replies, timeouts and the one retry after a lost connection
  /// or a `Moved` are those of `callRaw`. On any other connection nothing is sent and `done`
  /// fires `Denied`.
  void callAsRaw(std::uint64_t player, std::string nodeType, std::string key, std::string method,
                 std::string payload, ExecReplyCallback done, long timeoutMs = 0);
  /// `callAsRaw` with `args` as MessagePack.
  void callAs(std::uint64_t player, std::string nodeType, std::string key, std::string method,
              const graphql::JVal& args, ExecReplyCallback done, long timeoutMs = 0);
  /// Show a player's pass on a server connection (client frame 0x06; 0.97.0, ck-exec
  /// 0.27.0, cks-minecraft-mod MC-35). A pass is the Application API's signed statement
  /// that this player is signed in to this app (AppTokenResponse::playerPass on every
  /// answer that carries an app token, or PortalAPI::playerPass for a token in hand;
  /// Application API v2.96.0). An app that requires a pass (ExecAPI::setCallAsPolicy) refuses a `callAs`
  /// for a player whose pass this connection has not been shown: holding the org token is
  /// then not enough to act in the app's hubs as a player with an account of their own.
  /// `player` is the player's user id, as for `callAs`, and `pass` is sent as it was
  /// received.
  ///
  /// `done` fires once with the gateway's answer: `ok()`, or a refusal to read.
  /// `passInvalid()` says the gateway does not take the pass. `rateLimited()` says to wait
  /// `retryAfterMs()`: a vouch counts as several calls toward the connection's call limit.
  /// On any other connection than a server's nothing is sent and `done` fires `Denied`.
  /// A pass that is empty or longer than kExecPlayerPassMaxBytes is not sent either, and
  /// answers as `passInvalid()`.
  ///
  /// IT IS EXPLICIT: THE SDK NEVER VOUCHES BY ITSELF. A host before ck-exec 0.27.0 does not
  /// know the frame and ends the session that sends it, so nothing in this SDK sends one
  /// unless the game server calls this. Call it only where the hubs run ck-exec 0.27.0.
  /// When a host does end the session, `done` fires `Unavailable`; a connection made by
  /// `connectAsServer` then connects again.
  ///
  /// A PASS BELONGS TO THE CONNECTION IT WAS SHOWN ON, AND LASTS AS LONG AS ITS TOKEN.
  /// - After a reconnect the new connection has been shown nothing: vouch again for every
  ///   player the server acts for (`onReconnect` says when).
  /// - After each refresh of the player's app token the earlier pass runs out with the
  ///   earlier token: vouch again with the pass the refresh answered. A later vouch for the same
  ///   player replaces the earlier one.
  /// - A vouch caught by a lost connection is NOT sent again, unlike a call: `done` fires
  ///   `Unavailable`. The connection that follows needs every pass anyway, and a second
  ///   send to a host that does not know the frame would end the next session as well.
  ///
  /// - A connection holds a bounded number of passes. When it is full the pass that expires
  ///   soonest gives its place, and a call for that player answers `passRequired()` until
  ///   the server vouches again. So treat `passRequired()` as "vouch, then call again",
  ///   whenever it comes.
  ///
  /// What a pass does not do yet: a player who signs out, or whose access ends, stays
  /// vouched for on this connection until the pass expires, 30 minutes at most.
  void vouch(std::uint64_t player, std::string pass, ExecReplyCallback done, long timeoutMs = 0);
  /// Receive what a node publishes on `topic`. Returns a handle for
  /// unsubscribe(); `done` fires with the gateway's answer to the first one.
  std::uint64_t subscribe(std::string nodeType, std::string key, std::string topic,
                          ExecPushHandler onPush, ExecReplyCallback done = {});
  /// Stop one handler (and the subscription, when it was the last one).
  void unsubscribe(std::uint64_t handle);
  void ping(ExecReplyCallback done);

  /// Called with the new host after every reconnect. The id removes it (`removeListener`).
  std::uint64_t onReconnect(std::function<void(std::string host)> listener);
  /// Called once, with the host's reason, when the host closes the connection because the
  /// player's access ended (close code kExecCloseAccessEnded: suspended, revoked, signed out
  /// or blocked). The connection is closed for good then and does not reconnect: calls in
  /// flight fail `Denied` with the reason, later ones `Unavailable`. Tell the player, and
  /// connect again only once they hold access again, with a fresh connect token
  /// (`ExecAPI::connect` mints one; the host refuses one minted before the cut for 90 s).
  /// The id removes it (`removeListener`).
  /// The reason is the gateway's close reason with this connection's connect token taken
  /// out of it (0.98.0), as lastFailure() has it; empty when the gateway gave none.
  std::uint64_t onAccessEnded(std::function<void(std::string reason)> listener);
  /// Stops the listener `onReconnect` or `onAccessEnded` returned. An unknown id does nothing.
  void removeListener(std::uint64_t id);

  std::string host() const;
  bool connected() const;
  /// This connection in one line, for a log (0.98.0; CrowdyJS `ExecConnection.toJSON`):
  /// the host it is on, whether it is a server's, whether it is open or closed, and how
  /// many topics it subscribes to. NEVER THE CONNECT TOKEN, the gateway URL (which ends in
  /// it) or a player's pass. Print this, and not ExecEndpoint, whose `token` is the
  /// credential.
  std::string describe() const;
  /// Why the last attempt to connect failed, or the open connection was lost: nullopt until
  /// then, and again once a connection opens. Since ck-exec 0.10.0 a gateway refuses a bad
  /// connect token with HTTP 401 and its reason before any WebSocket exists, which is `Denied`
  /// with that reason (the transport's `WebSocketError::httpStatus` / `httpBody`), and a player
  /// past their session cap with 429, which is `Unavailable`. A gateway before 0.10.0 closed
  /// with 4401, also `Denied`. Calls waiting on the attempt fail with the same reply. A host
  /// ending the session because the player's access ended (kExecCloseAccessEnded, ck-exec
  /// 0.16) is `Denied` with its reason, and the connection stays closed.
  std::optional<ExecReply> lastFailure() const;
  /// Close; nothing reconnects and pending calls fail as Unavailable.
  void close();

  /// Why the last connect call found no host (0.95.0): the Application API's refusal code,
  /// its `retryAfterMs` and its message. `error` is Errc::Ok when the last dial found one,
  /// or none was made. `platformBusy()` means "wait `retryAfterMs` and call again"; any
  /// other code is a refusal. Calls that waited on the dial fail `Unavailable` as before,
  /// with a message that starts "no host for this app" and now goes on to name the code and
  /// the wait (ExecReply::platformBusy(), retryAfterMs()). A connection made by ExecAPI
  /// knows this by itself; one built over an ExecDial of your own learns it from
  /// explainDialFailures().
  ExecConnectFailure lastConnectFailure() const;
  /// For a connection built over your own ExecDial: `why` is asked, right after the dial
  /// answered an error, for what the Application API said (graphql::apiFailureOf reads it
  /// from an outcome). ExecAPI sets this on the connections it makes.
  void explainDialFailures(std::function<ExecConnectFailure()> why);

  /// Dial only gateways `execGatewayRefusal` passes for the Game API `gameApiUrl()` names (read
  /// at each dial). ExecAPI::connect pins the connections it makes; pin one you build yourself
  /// over an ExecDial the same way. A refused gateway is never dialed: the attempt fails
  /// `Unavailable` with the reason.
  void pinGateway(std::function<std::string()> gameApiUrl);

 private:
  friend class ExecAPI;

  class Impl;
  std::shared_ptr<Impl> impl_;
};

/// One node type of a deploy: its compiled module and its manifest settings.
struct ExecNodeType {
  std::string name;
  /// "hub" or "spoke".
  std::string kind;
  /// The compiled module (`wasm32-unknown-unknown`, built with ckx-sdk). Leave it empty
  /// and set `crate` to name a module of the deploy's `buildId` instead.
  std::string wasm;
  /// A crate of the deploy's `buildId`, when `wasm` is empty.
  std::string crate;
  /// The type that owns this one; empty for the root.
  std::string parent;
  bool client = false;
  /// Types it may call and subscribe to; "*" for any.
  std::vector<std::string> calls;
  /// Any other manifest fields (`persist_every_ms`, `replicas`, `seed_b64`, ...).
  graphql::JVal extra;
};

/// One crate for `ExecAPI::build`: its files as (path, content), e.g. `Cargo.toml` and
/// `src/lib.rs`.
struct ExecCrate {
  std::string name;
  std::vector<std::pair<std::string, std::string>> files;
};

/// The Crowdy Studio project and saved revision a mod build is made from (`execModBuild` /
/// `execModClientBuild` `studio`, Game API v2.73.0): a project of yours in the app, at a revision
/// it has reached (`revision` is the project's, a decimal string). The build reports it back
/// (`studioProjectId`, `studioRevision`), and so do the mod version and the CLIENT half deployed
/// from it.
struct ExecStudioSource {
  std::string projectId;
  std::string revision;
};

/// The CLIENT ABI a served CLIENT half must be built for (crowdy-client-sdk `ABI_VERSION`);
/// `ExecAPI::modClientArtifactBytes` refuses any other. CrowdyJS `EXEC_CLIENT_ABI_VERSION`.
inline constexpr int kExecClientAbiVersion = 0;

/// A CLIENT half's capability summary, which the build derives from the module and its author
/// cannot declare. Visitors consent to its hash.
struct ExecClientCapabilitySummary {
  int version = 0;
  /// "client".
  std::string target;
  /// The module's WASM imports as `module.name`.
  std::vector<std::string> imports;
  /// The client host calls it can reach.
  std::vector<std::string> hostFunctions;
  /// The host catalog groups of those calls.
  std::vector<std::string> capabilityGroups;
  /// HUD and overlay hooks among them.
  std::vector<std::string> presentationHooks;
  /// The functions the module exports.
  std::vector<std::string> exportedFunctions;
};

/// A served CLIENT half, decoded and checked by `ExecAPI::modClientArtifactBytes`.
struct ExecModClientArtifactBytes {
  std::string modId;
  /// The mod's name: its name on the grid event bus.
  std::string name;
  std::string gridId;
  int clientVersion = 0;
  /// The module; its SHA-256 is `digest`.
  std::vector<std::uint8_t> bytes;
  /// SHA-256 of `bytes`, lowercase hex.
  std::string digest;
  int sizeBytes = 0;
  /// Fuel for each dispatch (init, tick, invoke, event), a GraphQL BigInt as decimal text: load
  /// it into the module's `ck_fuel` global before every call.
  std::string fuelPerDispatch;
  /// How often to tick it, in milliseconds (16-1000).
  int tickIntervalMs = 0;
  std::string capabilitySummaryJson;
  /// What the player consented to: let the module call only its `hostFunctions`.
  ExecClientCapabilitySummary capabilitySummary;
  std::string capabilityHash;
  int abiVersion = 0;
};

using ExecModClientArtifactBytesCallback =
    std::function<void(graphql::GraphQLOutcome, ExecModClientArtifactBytes)>;

class ExecAPI : public DomainBase {
 public:
  ExecAPI(std::shared_ptr<graphql::GraphQLClient> gql,
          std::shared_ptr<graphql::IWebSocketTransport> transport);

  /// A host for the signed-in player and its connect token (`execConnect`),
  /// blocking. The session token must be the app-scoped token of `appId`. `connect` dials
  /// its gateway only when `execGatewayRefusal` passes it.
  Result<ExecEndpoint> endpoint(std::string appId, std::string nodeType = {}, std::string key = {}) const;
  void endpointAsync(std::string appId, std::string nodeType, std::string key,
                     std::function<void(Result<ExecEndpoint>)> done) const;

  /// Connect the signed-in player to ck-exec for `appId`. Returns at once; the
  /// connection opens in the background and calls made meanwhile wait for it. A gateway
  /// `execGatewayRefusal` refuses is never dialed: the attempt fails `Unavailable` with the
  /// reason (`lastFailure()`), and a reconnect asks the Game API again.
  std::shared_ptr<ExecConnection> connect(std::string appId, ExecConnectOptions options = {}) const;
  /// The same, calling back once the connection is open (or with the failure).
  void connectAsync(std::string appId, ExecConnectOptions options,
                    std::function<void(Result<std::shared_ptr<ExecConnection>>)> done) const;
  /// connectAsync that also says why it failed (0.95.0): the Application API's refusal code
  /// and `retryAfterMs`, where the form above answers an Errc alone. `why` has not failed()
  /// when the connection opened.
  void connectAsync(
      std::string appId, ExecConnectOptions options,
      std::function<void(Result<std::shared_ptr<ExecConnection>>, ExecConnectFailure why)> done) const;

  /// Deploy a new version of the app's nodes and make it active (`execDeploy`),
  /// blocking: the manifest with each module's SHA-256, and each distinct module
  /// once. Returns `{ version }`. Requires the org `manage_compute` permission.
  /// With `buildId`, a type may leave `wasm` empty and name a `crate` of that build.
  graphql::Json deploy(std::string appId, std::string root, const std::vector<ExecNodeType>& types,
                       std::string buildId = {}) const;
  void deployAsync(std::string appId, std::string root, const std::vector<ExecNodeType>& types,
                   graphql::GraphQLCallback done) const;
  void deployAsync(std::string appId, std::string root, const std::vector<ExecNodeType>& types,
                   std::string buildId, graphql::GraphQLCallback done) const;

  // ---- builds ----

  /// The starter packs (`execStarters`), which replace the compute templates:
  /// `{ manifestJson, starters: [{ crate, nodeType, description, files: [{ path, content }] }] }`.
  /// `manifestJson`'s types name their crate, for `deploy` with the build's id. Requires
  /// `manage_compute`.
  graphql::Json starters(std::string appId) const;
  void startersAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// Build crates into modules on the platform (`execBuild`), so you need no Rust
  /// toolchain. Returns the build at once, queued: `{ buildId, status, kind, log, sdkVersion,
  /// createdAt, startedAt, finishedAt, artifacts: [{ crate, digest, sizeBytes,
  /// capabilitySummaryJson, capabilityHash, tickIntervalMs }] }`. `kind` is `exec` here and
  /// `client` for a CLIENT half (`modClientBuild`), whose artifact alone carries the three
  /// capability fields. `sdkVersion` is the `ckx-sdk` (CLIENT half: `crowdy-client-sdk`) version
  /// the platform compiled against, whatever version the crate names; null until the build
  /// starts (ck-api v2.40.2 or later). Requires `manage_compute`.
  graphql::Json build(std::string appId, const std::vector<ExecCrate>& crates) const;
  void buildAsync(std::string appId, const std::vector<ExecCrate>& crates, graphql::GraphQLCallback done) const;
  /// A build's status, log and modules (`execBuildStatus`), or null. Requires
  /// `view_compute_diagnostics`.
  graphql::Json buildStatus(std::string appId, std::string buildId) const;
  void buildStatusAsync(std::string appId, std::string buildId, graphql::GraphQLCallback done) const;
  /// Polls `buildStatus` every `intervalMs`, blocking, until the build succeeds or fails, and
  /// returns it; a failed build's `log` says why. After `timeoutMs` it returns the last
  /// status, still `queued` or `building`; null when the app has no such build. From an
  /// event loop, poll `buildStatusAsync` on your own timer instead.
  graphql::Json waitForBuild(std::string appId, std::string buildId, int intervalMs = 2000,
                             int timeoutMs = 600000) const;

  // ---- mods: players' code on grids they own ----
  //
  // A mod is the node type `mod:<name>` (`execModType`) keyed by its grid's id; players call it
  // through an `ExecConnection` like any node. Deploying, installing, publishing and deleting
  // need to own the grid and `write_server_code` on the access tier and the grid; switching on
  // or off needs `run_server_code` there, and on also the app's code admission.

  /// The mod starter (`execModStarter`): `{ crate, nodeType, description, files }`.
  graphql::Json modStarter(std::string appId) const;
  void modStarterAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// Build a mod from one crate (`execModBuild`); one build at a time per player. Needs
  /// `write_server_code` in the app. `studio` names the Studio project and saved revision the
  /// crate is: another player's project is `NOT_FOUND`, a revision past the project's
  /// `BAD_REQUEST`.
  graphql::Json modBuild(std::string appId, const ExecCrate& crate,
                         const std::optional<ExecStudioSource>& studio = std::nullopt) const;
  void modBuildAsync(std::string appId, const ExecCrate& crate, graphql::GraphQLCallback done) const;
  void modBuildAsync(std::string appId, const ExecCrate& crate, const ExecStudioSource& studio,
                     graphql::GraphQLCallback done) const;
  /// A mod build of yours (`execModBuildStatus`): a mod's (`kind` `exec`) or a CLIENT half's
  /// (`kind` `client`).
  graphql::Json modBuildStatus(std::string appId, std::string buildId) const;
  void modBuildStatusAsync(std::string appId, std::string buildId, graphql::GraphQLCallback done) const;
  /// Polls `modBuildStatus`, server or CLIENT, blocking, like `waitForBuild`. A dropped
  /// status read (no answer, an HTTP 5xx or 429 that is not the API's answer, or
  /// `PLATFORM_BUSY`) is read again until `timeoutMs`, then thrown; a refusal is thrown at
  /// once. Built without exceptions, any failed read returns the invalid Json at once.
  graphql::Json waitForModBuild(std::string appId, std::string buildId, int intervalMs = 2000,
                                int timeoutMs = 600000) const;
  /// Deploy a mod build of yours to a grid you own (`execModDeploy`): a new mod starts off.
  graphql::Json modDeploy(std::string appId, std::string gridId, std::string name, std::string buildId) const;
  void modDeployAsync(std::string appId, std::string gridId, std::string name, std::string buildId,
                      graphql::GraphQLCallback done) const;
  /// Switch a mod on your grid on or off (`execModSetEnabled`).
  graphql::Json modSetEnabled(std::string appId, std::string gridId, std::string name, bool enabled) const;
  void modSetEnabledAsync(std::string appId, std::string gridId, std::string name, bool enabled,
                          graphql::GraphQLCallback done) const;
  /// Stop and remove a mod on your grid, with its state (`execModDelete`).
  graphql::Json modDelete(std::string appId, std::string gridId, std::string name) const;
  void modDeleteAsync(std::string appId, std::string gridId, std::string name, graphql::GraphQLCallback done) const;
  /// A grid's mods (`execMods`).
  graphql::Json mods(std::string appId, std::string gridId) const;
  void modsAsync(std::string appId, std::string gridId, graphql::GraphQLCallback done) const;
  /// Your mods in the app (`execMyMods`).
  graphql::Json myMods(std::string appId) const;
  void myModsAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// A mod of yours' log lines (`execModLogs`); `query.nodeType` and `query.key` are ignored.
  graphql::Json modLogs(std::string appId, std::string gridId, std::string name, const ExecLogsQuery& query = {}) const;
  void modLogsAsync(std::string appId, std::string gridId, std::string name, const ExecLogsQuery& query,
                    graphql::GraphQLCallback done) const;
  /// Publish a mod of yours for other grid owners to install (`execModPublish`; no payments).
  graphql::Json modPublish(std::string appId, std::string gridId, std::string name, std::string title,
                           std::string description = {}) const;
  void modPublishAsync(std::string appId, std::string gridId, std::string name, std::string title,
                       std::string description, graphql::GraphQLCallback done) const;
  /// The app's listed mods (`execModListings`), each with the CLIENT half it had when published:
  /// `clientDigest`, `clientCapabilitySummaryJson`, `clientCapabilityHash` and
  /// `clientTickIntervalMs`, null without one.
  graphql::Json modListings(std::string appId) const;
  void modListingsAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// Delist a listing you published (`execModUnpublish`).
  graphql::Json modUnpublish(std::string appId, std::string listingId) const;
  void modUnpublishAsync(std::string appId, std::string listingId, graphql::GraphQLCallback done) const;
  /// Install a listing onto a grid you own as your own mod, switched off (`execModInstall`), with
  /// the listing's CLIENT half if it has one; visitors, you too, consent to that CLIENT half afresh.
  graphql::Json modInstall(std::string appId, std::string gridId, std::string name, std::string listingId) const;
  void modInstallAsync(std::string appId, std::string gridId, std::string name, std::string listingId,
                       graphql::GraphQLCallback done) const;
  /// The app's mods by grid or owner, or all (`execAppMods`). Needs `view_compute_diagnostics`.
  graphql::Json appMods(std::string appId, std::string gridId = {}, std::string ownerId = {}) const;
  void appModsAsync(std::string appId, std::string gridId, std::string ownerId, graphql::GraphQLCallback done) const;
  /// The switches of the mods kill ladder that are off (`execModSwitches`). Needs
  /// `view_compute_diagnostics`.
  graphql::Json modSwitches(std::string appId) const;
  void modSwitchesAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// The kill ladder (`execModSetSwitch`): one mod, a player's, a grid's, a listing's installs,
  /// or all (no target). Needs `manage_compute`.
  graphql::Json modSetSwitch(std::string appId, gen::ExecModScope scope, bool off, std::string target = {},
                             std::string reason = {}) const;
  void modSetSwitchAsync(std::string appId, gen::ExecModScope scope, bool off, std::string target, std::string reason,
                         graphql::GraphQLCallback done) const;

  // ---- CLIENT halves: a mod's browser half ----
  //
  // A mod may carry a CLIENT half: WASM built from a `crowdy-client-sdk` crate, which its grid
  // serves to visitors who consent to its capability hash or trust its author. The SDK runs no
  // WASM. A native engine lists a grid's CLIENT halves, asks the player, fetches each consented one
  // with `modClientArtifactBytes` and runs it in its own sandbox, letting it call only its
  // summary's `hostFunctions`. Building, attaching and detaching need `write_client_code`.

  /// Build the CLIENT half of a mod from one crowdy-client-sdk crate (`execModClientBuild`):
  /// compiled for wasm32-unknown-unknown in the build sandbox, fuel-metered, checked against the
  /// CLIENT ABI and at most 512 KiB, its capability summary derived from the module. Its
  /// `Cargo.toml` may have only `[package]`, `[lib]` as a cdylib, `[dependencies]` on
  /// `crowdy-client-sdk`, `serde` and `serde_json`, and `[package.metadata.crowdy]
  /// tick_interval_ms`. Returns the build queued (`kind` `client`); wait with `waitForModBuild`,
  /// then attach it with `modClientDeploy`. One build, server or CLIENT, at a time per player.
  /// `studio` names the Studio project and saved revision the crate is, as for `modBuild`; the
  /// CLIENT half attached from the build reports it.
  graphql::Json modClientBuild(std::string appId, const ExecCrate& crate,
                               const std::optional<ExecStudioSource>& studio = std::nullopt) const;
  void modClientBuildAsync(std::string appId, const ExecCrate& crate, graphql::GraphQLCallback done) const;
  void modClientBuildAsync(std::string appId, const ExecCrate& crate, const ExecStudioSource& studio,
                           graphql::GraphQLCallback done) const;
  /// The CLIENT half starter (`execModClientStarter`, Game API v2.73.0): `{ crate, nodeType,
  /// description, files }`, the `client-half` crowdy-client-sdk crate that
  /// `studio::crowdyStudioClientStarterFiles` holds, to build once its package is renamed to the
  /// CLIENT module. Requires access to the app. An API host whose build toolchain predates it
  /// answers `INTERNAL_SERVER_ERROR` with `httpStatus` 503.
  graphql::Json modClientStarter(std::string appId) const;
  void modClientStarterAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// Attach a succeeded CLIENT build of yours to your mod `name` on a grid you own, replacing the
  /// CLIENT half it had (`execModClientDeploy`): `{ modId, gridId, name, ownerId, clientVersion,
  /// digest, sizeBytes, capabilitySummaryJson, capabilityHash, tickIntervalMs, updatedAt }`, its
  /// `clientVersion` one higher. The mod must run as you and the app's code admission must admit
  /// the new version. A visitor's consent carries over only while the capability hash is unchanged.
  graphql::Json modClientDeploy(std::string appId, std::string gridId, std::string name, std::string buildId) const;
  void modClientDeployAsync(std::string appId, std::string gridId, std::string name, std::string buildId,
                            graphql::GraphQLCallback done) const;
  /// Detach the CLIENT half of a mod on your grid, with every visitor's consent to it
  /// (`execModClientDelete`); the mod keeps running.
  graphql::Json modClientDelete(std::string appId, std::string gridId, std::string name) const;
  void modClientDeleteAsync(std::string appId, std::string gridId, std::string name,
                            graphql::GraphQLCallback done) const;
  /// The CLIENT halves a grid serves (`execGridClientMods`): of its mods that are switched on, not
  /// stopped by the kill ladder, running as the grid's owner and admitted. Each is `{ modId, name,
  /// gridId, authorId, listingId, clientVersion, digest, capabilitySummaryJson, capabilityHash,
  /// tickIntervalMs, callerConsented, authorCapabilitySummaryJson, authorCapabilityHash,
  /// callerTrustsAuthor, updatedAt }`; the author's summary is the union of their CLIENT halves on
  /// the grid. Ask once per author (`trustAuthor`) or per CLIENT half (`consentClientMod`), fetch
  /// with `modClientArtifactBytes`, cache by `digest`, and poll this to stop the CLIENT halves no
  /// longer listed or whose digest changed. Requires access to the app.
  graphql::Json gridClientMods(std::string appId, std::string gridId) const;
  void gridClientModsAsync(std::string appId, std::string gridId, graphql::GraphQLCallback done) const;
  /// Consent to run one mod's CLIENT half at `capabilityHash`, the one `gridClientMods` showed you
  /// (`execConsentClientMod`). A CLIENT half whose capabilities change carries a new hash and the
  /// consent stops holding; a hash that is not the current one is refused as `CONFLICT`.
  graphql::Json consentClientMod(std::string appId, std::string modId, std::string capabilityHash) const;
  void consentClientModAsync(std::string appId, std::string modId, std::string capabilityHash,
                             graphql::GraphQLCallback done) const;
  /// Trust one author's CLIENT halves on a grid you stand in at the hash of their union,
  /// `authorCapabilityHash` (`execTrustAuthor`): it covers their CLIENT halves there while the union
  /// is no wider, and consents to each current one at its own hash. A hash that is not the current
  /// one is `CONFLICT`; not standing in the grid, or an author with nothing served there, is
  /// `NOT_FOUND`.
  graphql::Json trustAuthor(std::string appId, std::string gridId, std::string authorId,
                            std::string capabilityHash) const;
  void trustAuthorAsync(std::string appId, std::string gridId, std::string authorId, std::string capabilityHash,
                        graphql::GraphQLCallback done) const;
  /// Take back your consent to one mod's CLIENT half, whatever hash you consented to
  /// (`execRevokeClientModConsent`); `true` when you had consented. While you trust its author on
  /// its grid it is still served to you: `revokeAuthorTrust` takes that back.
  graphql::Json revokeClientModConsent(std::string appId, std::string modId) const;
  void revokeClientModConsentAsync(std::string appId, std::string modId, graphql::GraphQLCallback done) const;
  /// Stop trusting an author on a grid and take back your consent to each of their CLIENT halves
  /// there (`execRevokeAuthorTrust`), so none is served to you until you consent or trust again;
  /// `true` when anything was taken back. Works from anywhere, not only inside the grid.
  graphql::Json revokeAuthorTrust(std::string appId, std::string gridId, std::string authorId) const;
  void revokeAuthorTrustAsync(std::string appId, std::string gridId, std::string authorId,
                              graphql::GraphQLCallback done) const;
  /// A served CLIENT half's module, base64, with what a runtime needs to run it
  /// (`execModClientArtifact`): `{ modId, name, gridId, clientVersion, digest, wasmBase64,
  /// sizeBytes, capabilitySummaryJson, capabilityHash, tickIntervalMs, fuelPerDispatch, abiVersion }`.
  /// Served only to a player holding `run_client_code` in the app, standing in the mod's grid now,
  /// who consented to it at its current hash or trusts its author at a union no wider; every
  /// refusal is `NOT_FOUND`. At most 12 fetches a minute per player and mod on each API instance
  /// (`RATE_LIMITED`): a digest never changes its bytes, so cache the module by `digest`.
  graphql::Json modClientArtifact(std::string appId, std::string modId) const;
  void modClientArtifactAsync(std::string appId, std::string modId, graphql::GraphQLCallback done) const;
  /// `modClientArtifact` decoded and checked for a native runtime: the bytes with their SHA-256
  /// recomputed, and the capability summary parsed. Bytes that differ from `digest`, a CLIENT ABI
  /// other than `kExecClientAbiVersion`, or a capability summary that does not parse are refused
  /// and never returned: blocking, as a graphql::CrowdyProtocolError (an empty result in a
  /// CROWDY_NO_EXCEPTIONS build); async, as an outcome of kind `Protocol` with the reason in
  /// `errorMessage`. GraphQL refusals (`NOT_FOUND`, `RATE_LIMITED`) arrive as for any call.
  ExecModClientArtifactBytes modClientArtifactBytes(std::string appId, std::string modId) const;
  void modClientArtifactBytesAsync(std::string appId, std::string modId,
                                   ExecModClientArtifactBytesCallback done) const;

  // ---- operations ----

  /// A host and a developer connect token for `appId` (`execConnectAsDeveloper`),
  /// blocking. The session's calls arrive as `Caller::Developer` with your user id and
  /// may reach any node type, not only `client` ones. Requires the org
  /// `manage_compute` permission and your own session token, not an app token.
  Result<ExecEndpoint> developerEndpoint(std::string appId, std::string nodeType = {}, std::string key = {}) const;
  void developerEndpointAsync(std::string appId, std::string nodeType, std::string key,
                              std::function<void(Result<ExecEndpoint>)> done) const;
  /// Connect as one of the app's developers (studio tools, manual runs, admin
  /// endpoints). The same connection as `connect`, reconnecting with a fresh
  /// developer token.
  std::shared_ptr<ExecConnection> connectAsDeveloper(std::string appId, ExecConnectOptions options = {}) const;
  void connectAsDeveloperAsync(std::string appId, ExecConnectOptions options,
                               std::function<void(Result<std::shared_ptr<ExecConnection>>)> done) const;
  /// The same, also saying why it failed (0.95.0); see connectAsync.
  void connectAsDeveloperAsync(
      std::string appId, ExecConnectOptions options,
      std::function<void(Result<std::shared_ptr<ExecConnection>>, ExecConnectFailure why)> done) const;

  // ---- an organization's game server ----
  //
  // `execConnectAsServer` (Application API v2.89.0, ck-exec 0.25.0) takes the organization's
  // ORG TOKEN (`cko_...`, scope `fleet:session`) as this client's bearer, from the server and
  // never from a browser or a player's device. The checks of `openFleetSession` apply (fleet
  // sessions switched on for the organization, the app its own, the addendum accepted), and
  // the refusals are those `admin().fleetSessions()` lists: ORG_TOKEN_REQUIRED, FORBIDDEN,
  // ORG_LEGAL_ACCEPTANCE_REQUIRED, PLATFORM_BUSY with `retryAfterMs`. Revoking the org token
  // closes the hub connections it opened.

  /// The document `serverEndpoint` and `connectAsServer` send: generated from
  /// operations/exec/Exec.graphql since 0.94.1, under the names 0.94.0 gave it here.
  static constexpr std::string_view kExecConnectAsServerDocument =
      gen::exec::kExecConnectAsServerIsolatedDocument;
  static constexpr std::string_view kExecConnectAsServerOperationName =
      gen::exec::kExecConnectAsServerOperationName;

  /// A host and a server connect token for `appId` (`execConnectAsServer`), blocking: what
  /// `ExecConnection::openAsServer` takes. The token lasts a minute and opens one socket;
  /// ask again to connect again. `nodeType` and `key` put the connection on the host running
  /// that instance, placing it if needed.
  Result<ExecEndpoint> serverEndpoint(std::string appId, std::string nodeType = {}, std::string key = {}) const;
  void serverEndpointAsync(std::string appId, std::string nodeType, std::string key,
                           std::function<void(Result<ExecEndpoint>)> done) const;
  /// The same, with the whole outcome: a refusal's code and `retryAfterMs` are in
  /// `outcome.errors`, and `endpoint` is filled when `outcome.ok()`.
  void serverEndpointAsync(std::string appId, std::string nodeType, std::string key,
                           std::function<void(graphql::GraphQLOutcome outcome, ExecEndpoint endpoint)> done) const;
  /// Connect the organization's game server to the app's hubs as itself: one connection for
  /// each game server. Its plain calls are the server's own and `callAs` makes a call for
  /// one of the organization's players. The same connection as `connect`: pinned to the
  /// Application API's estate, and reconnecting with a fresh server connect token.
  std::shared_ptr<ExecConnection> connectAsServer(std::string appId, ExecConnectOptions options = {}) const;
  void connectAsServerAsync(std::string appId, ExecConnectOptions options,
                            std::function<void(Result<std::shared_ptr<ExecConnection>>)> done) const;
  /// The same, also saying why it failed (0.95.0): PLATFORM_BUSY with its `retryAfterMs`
  /// (wait, then connect again), or the refusal's code; see connectAsync.
  void connectAsServerAsync(
      std::string appId, ExecConnectOptions options,
      std::function<void(Result<std::shared_ptr<ExecConnection>>, ExecConnectFailure why)> done) const;

  /// Guest log lines (`execLogs`), newest first, kept for 24 hours: an array of
  /// `{ id, nodeType, key, level, host, at, text, flow }`. `flow` is the call the line was
  /// written in (32 lowercase hex digits, shared by everything it caused), null outside a
  /// call; filter by it with `query.flow`. Requires `view_compute_diagnostics`.
  graphql::Json logs(std::string appId, const ExecLogsQuery& query = {}) const;
  void logsAsync(std::string appId, const ExecLogsQuery& query, graphql::GraphQLCallback done) const;
  /// What the manager has placed (`execInstances`): `{ instanceId, nodeType, key, kind,
  /// phase, host, epoch, sinceMs, heldBack, orphaned }`. `orphaned` is true when the
  /// instance's node type is not in the app's active version (a deploy or a rollback dropped
  /// the type and stopped it; it keeps its saved state), null from a manager older than
  /// ck-exec 0.19; selecting it needs ck-api v2.58.0. Requires `view_compute_diagnostics`.
  ///
  /// SINCE 0.98.0 IT NEEDS APPLICATION API v2.97.0 (v2.85.0 before): it selects the fields
  /// below, which an earlier Application API refuses with HTTP 400. Each instance also
  /// says `heldBackSince`, `startFailures`, `nextStartAt` (when the platform next tries a
  /// held-back instance's start), `erasuresWaiting`, `lastStartFuel`, `lastStartFuelLimit`,
  /// `lastSnapshotFuel`, `lastSnapshotBytes` and `fuelPerCall`: null from hub servers before
  /// ck-exec 0.28.0. `filter` narrows the list (ExecInstancesFilter).
  graphql::Json instances(std::string appId) const;
  graphql::Json instances(std::string appId, const ExecInstancesFilter& filter) const;
  void instancesAsync(std::string appId, graphql::GraphQLCallback done) const;
  void instancesAsync(std::string appId, const ExecInstancesFilter& filter,
                      graphql::GraphQLCallback done) const;
  /// The ExecInstances and ExecAppStatus documents, under the names 0.98.0 gave them: with
  /// what Application API v2.97.0 added (the filter and nine fields of an instance;
  /// `heldBack` of a status). Generated from operations/exec/Exec.graphql since 0.98.1.
  /// ExecAppStatus is the bytes 0.98.0 wrote out here; ExecInstances differs from them in
  /// white space only (the generator puts each argument on its own line).
  static constexpr std::string_view kExecInstancesDocument =
      gen::exec::kExecInstancesIsolatedDocument;
  static constexpr std::string_view kExecAppStatusDocument =
      gen::exec::kExecAppStatusIsolatedDocument;
  /// The app's versions, newest first (`execVersions`): `{ version, createdBy, createdAt,
  /// types, active, manifestJson }`. `manifestJson` is the deployed manifest (a type's spawn
  /// seed shown as `seed_bytes`; parse it with graphql::Json::parse), null when the version's
  /// row is gone. Requires `view_compute_diagnostics`.
  graphql::Json versions(std::string appId) const;
  void versionsAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// Calls to each endpoint over the last `sinceMinutes` (default 60, at most 10080), by
  /// outcome, most called first (`execEndpointStats`): `{ nodeType, method, calls, appErrors,
  /// busy, denied, deadlineExceeded, otherErrors, timedCalls, latencyMsAvg, latencyMsMax,
  /// firstMinute, lastMinute }`. An empty `nodeType` and a negative `sinceMinutes` mean
  /// "not set". Requires `view_compute_diagnostics`.
  graphql::Json endpointStats(std::string appId, std::string nodeType = {}, int sinceMinutes = -1) const;
  void endpointStatsAsync(std::string appId, std::string nodeType, int sinceMinutes,
                          graphql::GraphQLCallback done) const;
  /// `{ activeVersion, disabled, disabledTypes, budgetPaused, budgetPauseReason,
  /// maxInstances, maxReservedMb, instanceLimit, instances, reservedMb, orgMaxInstances,
  /// orgMaxReservedMb, orgInstances, orgReservedMb }` (`execAppStatus`; the org fields are the
  /// ceiling an unfunded organization's apps share, null without one, ck-api v2.80.0). Requires
  /// `view_compute_diagnostics`.
  ///
  /// SINCE 0.98.0 IT NEEDS APPLICATION API v2.97.0 (v2.85.0 before): it also selects
  /// `heldBack { count, erasuresWaiting, instances { instanceId, nodeType, key, reason,
  /// since, startFailures, nextStartAt } }`, how many instances the platform holds back
  /// and the first ten of them, which an earlier Application API refuses with HTTP 400.
  /// activateVersion() and setEnabled() answer a status without `heldBack` and need what
  /// they needed.
  graphql::Json status(std::string appId) const;
  void statusAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// The organization's compute ceiling (`orgComputeCeiling`; 0.95.0, Application API
  /// v2.88.0): what each of its apps may run of compute modules in one datacenter once the
  /// organization is funded. `{ orgId, maxInstances, maxReservedMb, operatorSet, funded,
  /// defaultMaxInstances, defaultMaxReservedMb, reason, updatedAt }`: `maxInstances` placed
  /// at once and `maxReservedMb` of memory they reserve (each instance reserves its type's
  /// memory limit times its copies). `operatorSet` is true when a Crowded Kingdoms operator
  /// set them for this organization, with `reason` and `updatedAt`; otherwise they are the
  /// platform's defaults. While `funded` is false the organization's apps keep the free tier
  /// limits whatever this says: status() reports what an app has now. Read-only: an operator
  /// changes it. Requires `view_compute_diagnostics` on the organization.
  graphql::Json orgComputeCeiling(std::string orgId) const;
  void orgComputeCeilingAsync(std::string orgId, graphql::GraphQLCallback done) const;
  /// Make an earlier version active again, a rollback (`execActivateVersion`). As after
  /// a deploy, instances of the types it keeps pick it up when they next start, and those
  /// of a type it lacks are persisted and stopped at once; a type it lacks leaves the
  /// switched-off list. Requires `manage_compute`.
  graphql::Json activateVersion(std::string appId, int version) const;
  void activateVersionAsync(std::string appId, int version, graphql::GraphQLCallback done) const;
  /// The kill switch, for the whole app or one node type (`execSetEnabled`). Off:
  /// nothing of it is placed, what runs is persisted and stopped, calls are refused
  /// with `Denied`. A type's switch lasts while the active version deploys the type: a
  /// deploy or a rollback that drops the type drops its switch. Requires `manage_compute`.
  graphql::Json setEnabled(std::string appId, bool enabled, std::string nodeType = {}) const;
  void setEnabledAsync(std::string appId, bool enabled, std::string nodeType, graphql::GraphQLCallback done) const;

  /// The ExecCallAsPolicy and SetExecCallAsPolicy documents, under the names 0.97.0 gave
  /// them. They are generated from operations/exec/Exec.graphql since 0.97.1 (0.97.0 wrote
  /// them out here while the published schema did not carry Application API v2.96.0).
  static constexpr std::string_view kExecCallAsPolicyDocument =
      gen::exec::kExecCallAsPolicyIsolatedDocument;
  static constexpr std::string_view kSetExecCallAsPolicyDocument =
      gen::exec::kSetExecCallAsPolicyIsolatedDocument;
  /// Whether a hub call the app's game server makes for a player needs that player's pass
  /// (`execCallAsPolicy`; 0.97.0, Application API v2.96.0): `{ appId, requiresPass }`.
  /// `requiresPass` is false for an app that has not chosen and for one with no hubs
  /// deployed. Requires `manage_apps` on the app, with a person's session: an org token and
  /// an app token are refused.
  graphql::Json callAsPolicy(std::string appId) const;
  void callAsPolicyAsync(std::string appId, graphql::GraphQLCallback done) const;
  /// Choose whether a hub call the app's game server makes for a player needs that
  /// player's pass (`setExecCallAsPolicy`; 0.97.0, Application API v2.96.0 and ck-exec
  /// 0.27.0). By default the hubs take the server's word for the player it names. With
  /// `requiresPass` true a `callAs` is refused (ExecReply::passRequired()) unless the
  /// server has shown that player's pass on its connection (ExecConnection::vouch). For an
  /// app people play with their own Crowded Kingdoms accounts, so that holding the org
  /// token is not enough to act for them in its hubs.
  ///
  /// TURN IT ON LAST, after the app's servers vouch: from then on a call for a player
  /// without a pass is refused. The change needs no deploy. Requires `manage_apps` on the
  /// app, with a person's session (an org token and an app token are refused). `NOT_FOUND`
  /// for an app with no hubs deployed. `FEATURE_DISABLED` when `requiresPass` is true where
  /// the hub servers do not check passes yet: nothing changed. False is always accepted.
  /// On another error, read callAsPolicy() and call again. Answers `{ appId, requiresPass }`.
  graphql::Json setCallAsPolicy(std::string appId, bool requiresPass) const;
  void setCallAsPolicyAsync(std::string appId, bool requiresPass, graphql::GraphQLCallback done) const;
  /// callAsPolicy(), read with a check (0.98.0): whether the app requires the player's
  /// pass, or nullopt when the answer did not say. A missing field is never "off". Read
  /// setCallAsPolicy()'s answer the same way with ExecCallAsPolicy::of. A refusal throws as
  /// callAsPolicy() does (nullopt in a CROWDY_NO_EXCEPTIONS build); the async form hands
  /// over the outcome, and nullopt with any outcome that is not a stated policy.
  std::optional<bool> requiresPass(std::string appId) const;
  void requiresPassAsync(std::string appId,
                         std::function<void(graphql::GraphQLOutcome, std::optional<bool>)> done) const;
  /// Move one node type's running instances to the app's active version
  /// (`execRestartType`): each is persisted and stopped, and starts again on the
  /// active version at its next call. A deploy changes what NEW instances run, and stops
  /// those of a type it drops itself; this moves the running ones of a type it keeps
  /// without switching the type off. `{ nodeType, stopped }`,
  /// the instances it stopped. Requires `manage_compute`.
  graphql::Json restartType(std::string appId, std::string nodeType) const;
  void restartTypeAsync(std::string appId, std::string nodeType, graphql::GraphQLCallback done) const;

 private:
  /// Who a dialer asks for a connect token as.
  enum class DialAs { Player, Developer, Server };
  /// What a dialer keeps of the Application API's last refusal, for the connection to read.
  struct DialRefusal;
  ExecDial dialer(std::string appId, std::string nodeType, std::string key, DialAs as,
                  std::shared_ptr<DialRefusal> refusal) const;
  /// A dialer, and the connection over it, pinned and told how to explain a failed dial.
  std::shared_ptr<ExecConnection> dialed(std::string appId, ExecConnectOptions options, DialAs as) const;
  /// A connection over `dial` that dials only gateways the Game API this client talks to may name.
  std::shared_ptr<ExecConnection> pinned(ExecDial dial, ExecConnectOptions options) const;
  static graphql::JVal deployVariables(std::string appId, std::string root, const std::vector<ExecNodeType>& types,
                                       const std::string& buildId);

  std::shared_ptr<graphql::IWebSocketTransport> transport_;
};

/// The SHA-256 of `bytes` as lowercase hex, as a deploy names modules.
std::string execSha256Hex(std::string_view bytes);

/// The node type players call a mod by: `mod:<name>`, keyed by its grid's id.
std::string execModType(std::string_view name);

/// Why `ExecAPI::connect` will not send a connect token to `gatewayUrl`, or nullopt when it
/// will. The Game API names the gateway, and the token rides in its query string, so a gateway
/// must be `ws:` or `wss:` (`wss:` whenever the Game API is `https:`), carry no credentials, and
/// be on the estate of the Game API or of this release's default origin (`kDefaultHttpOrigin`),
/// as `graphql::isSameEstate` bounds a move; two IP literals must be equal. A Game API on
/// loopback (ck-exec's local cluster) may also name a loopback gateway. Mirrors CrowdyJS
/// `execGatewayRefusal`; `tools/parity/fixtures/exec-gateway-cases.json` holds both to the same
/// answers. Apply it before dialing an `endpoint()` yourself.
///
/// A gateway whose host or port has a percent sign or a byte outside ASCII is refused, on
/// any estate (0.96.1, `graphql::whyHostNotPlain`, the check `graphql::whyNotFollow` makes):
/// the host is compared as it is written and never decoded, and a WebSocket stack may decode
/// or convert such a host before it dials. CrowdyJS needs no such case: its URL parser
/// normalizes the host it compares.
std::optional<std::string> execGatewayRefusal(std::string_view gameApiUrl, std::string_view gatewayUrl);

/// Parse a CLIENT half's capability summary: `capabilitySummaryJson`, `authorCapabilitySummaryJson`
/// or a listing's `clientCapabilitySummaryJson`. nullopt unless it is a JSON object whose
/// `hostFunctions` is an array of strings, since nothing else can bound the module's host calls.
std::optional<ExecClientCapabilitySummary> parseExecClientCapabilitySummary(std::string_view json);

}  // namespace crowdy::domains
