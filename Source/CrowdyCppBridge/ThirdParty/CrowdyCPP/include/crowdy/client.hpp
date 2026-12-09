#pragma once

#include "crowdy/version.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "crowdy/core/result.hpp"
#include "crowdy/default_origin.hpp"
#include "crowdy/domains/auth.hpp"
#include "crowdy/domains/discovery.hpp"
#include "crowdy/domains/realtime_control.hpp"
#include "crowdy/domains/game_apps.hpp"
#include "crowdy/domains/crowdy_studio_agent.hpp"
#include "crowdy/domains/player_wallet.hpp"
#include "crowdy/domains/marketplace.hpp"
#include "crowdy/domains/groups.hpp"
#include "crowdy/domains/grids.hpp"
#include "crowdy/domains/portal.hpp"
#include "crowdy/domains/safety.hpp"
#include "crowdy/domains/server_status.hpp"
#include "crowdy/domains/users.hpp"
#include "crowdy/domains/world_data.hpp"
#include "crowdy/graphql/estate.hpp"
#include "crowdy/graphql/graphql_client.hpp"
#include "crowdy/graphql/rediscover.hpp"
#include "crowdy/replication/types.hpp"
#include "crowdy/graphql/subscription_client.hpp"
#include "crowdy/domains/exec.hpp"

#ifndef CROWDY_NO_EXCEPTIONS
#include "crowdy/domains/crowdy_studio.hpp"
#include "crowdy/domains/crowdy_studio_github.hpp"
#endif

namespace crowdy {

namespace domains {
class AdminAPI;
class FleetSessionsAPI;
class ModerationAPI;
}  // namespace domains
namespace studio {
#ifndef CROWDY_NO_EXCEPTIONS
struct CrowdyStudioIntegrationOptions;
class CrowdyStudioIntegration;
class CrowdyStudioModRunner;
#endif
}  // namespace studio
namespace graphql {
class Dispatcher;
}
namespace replication {
class ReplicationClient;
}

/// Client configuration. Follows the CrowdyJS two-TOKEN model, which survives
/// the collapse to one origin: build one identity client (the shared origin +
/// session token) and one client per game (the app's own gameApiUrl from
/// mintAppToken + the app-scoped token). What changed in 0.20.0 is that both are
/// the same KIND of endpoint — there is no second API to point at.
struct ClientConfig {
  /// API base URL. One origin serves identity and gameplay alike; for a
  /// per-game client this is the app's own datacenter endpoint
  /// (mintAppToken's gameApiUrl), because that is where its shards live.
  ///
  /// LEAVE EVERY ORIGIN EMPTY AND THE CLIENT USES crowdy::kDefaultHttpOrigin —
  /// the public CK API origin for the tier this build was released for, from
  /// the generated `crowdy/default_origin.hpp`. The rule is ALL-OR-NOTHING: set
  /// any one of httpUrl / wsUrl / wsEndpoint and nothing is invented around it,
  /// because a client whose HTTP is on your host and whose WEBSOCKET is on the
  /// tier default is one session split across two origins, looking connected.
  std::string httpUrl;
  /// The SHARED origin (multivalue DNS over every datacenter's balancer). Set
  /// this and a client that loses its endpoint can ask where to go next; leave
  /// it empty and the only option is to retry an address that has stopped
  /// answering. Comes back on mintAppToken/gameClientBootstrap as discoveryUrl,
  /// and is deliberately NOT httpUrl: under direct connect httpUrl names one
  /// instance, which is exactly the thing that can die.
  std::string discoveryUrl;
  /// Custom re-discovery. When null and discoveryUrl is set, the client builds
  /// one that queries gameClientBootstrap against discoveryUrl using the token
  /// it already holds. Supply your own to re-mint instead (the equivalent of
  /// CrowdyJS's createMintRediscover), which needs an identity session.
  ///
  /// Must not throw: returning an empty result leaves the client where it is,
  /// on its normal retry.
  ///
  /// Its answer is held to the rule every move is held to
  /// (graphql::whyNotFollow, 0.96.0): the estate the client is on, an IP
  /// address only to itself, and never from https or wss to http or ws. It
  /// was held to the estate before 0.96.0. An answer the rule refuses leaves
  /// the client where it is.
  graphql::RediscoverFn rediscover;
  /// Consecutive failures before re-discovery runs. A single blip is what
  /// reconnect backoff is for; moving on the first one would relocate clients
  /// on any transient loss. It counts two things apart: failed reconnects of the
  /// subscription socket, and (0.96.0) requests in a row that did not reach the
  /// API endpoint (GraphQLClient::setUnreachableHandler says what counts). Zero
  /// or below switches both off.
  int rediscoverAfterFailures =
      graphql::RediscoverCoordinator::kDefaultAfterFailures;
  /// Whether the client uses the address a token refresh answers (default true; 0.96.0,
  /// CrowdyJS's `followRefreshAddress`). From Application API v2.95.1 a refresh is answered
  /// with the address of the instance that answered it while that instance stays in
  /// service, so the address changes only when the instance is leaving or the client
  /// called through the shared origin. Set false to stay on the endpoint you configured:
  /// the refresh then installs its token and moves nothing. A call of your own to
  /// CrowdyClient::followRefreshAddress still follows.
  bool followRefreshAddress = true;
  /// The app this client plays, as a decimal string (AppTokenResponse::appId); empty when it
  /// plays none (an identity client). 0.96.0, cks-minecraft-mod MC-42.
  ///
  /// Re-discovery asks the shared origin where THIS app is served, so it needs the app. A
  /// client with a realtime connection reads it from the connection. A client that only
  /// makes requests has no connection, and until 0.96.0 it had no app either: it could not
  /// re-discover at all. Set this on such a client (a game server's per-player client built
  /// from an app token). gameClientConfig() and startGameSession() set it from the token.
  /// activeAppId() answers the live connection's app while there is one, and this otherwise.
  std::string appId;
  /// GraphQL path appended to httpUrl, or an explicitly complete custom
  /// endpoint URL. Base URLs already ending in /graphql are not duplicated.
  std::string graphqlEndpoint = "/graphql";
  long timeoutMs = 60000;
  /// How long a request waits for a connection, in milliseconds, apart from timeoutMs,
  /// which is for the whole request (0.96.0, cks-minecraft-mod MC-42; 5 seconds by default).
  /// An address where nothing answers is told from a request that is slow: the call fails
  /// as a timeout after this long, counts as a request that got no answer, and the request
  /// path's re-discovery starts that much sooner. Never longer than timeoutMs (the shorter
  /// of the two is used). 0 sets none, as before 0.96.0. It is for requests only: the
  /// subscription socket has SubscriptionOptions::connectTimeoutMs and a realtime
  /// connection GameSessionOptions::connectTimeoutMs. A transport you inject is handed it
  /// in HttpRequest::connectTimeoutMs.
  long connectTimeoutMs = graphql::kDefaultConnectTimeoutMs;
  /// The largest GraphQL response accepted, counted decompressed (0.85.0, 128 MiB by
  /// default); a larger one fails as a protocol error (Errc::ResponseTooLarge).
  std::size_t maxResponseBytes = graphql::kDefaultMaxResponseBytes;
  /// Token persistence; in-memory when null.
  std::shared_ptr<graphql::ITokenStore> tokenStore;
  /// HTTP transport; the default libcurl transport when null. Engine
  /// wrappers inject their own here.
  std::shared_ptr<graphql::IHttpTransport> transport;
  /// Crypto provider used by portal PKCE and native replication. The provider
  /// must outlive the client. Defaults to OpenSSL when that provider is built;
  /// otherwise to an explicit unavailable provider whose operations return
  /// Errc::CryptoUnavailable.
  const core::ICrypto* crypto = nullptr;
  /// Optional async HTTP transport for the non-blocking API path. When set,
  /// *Async calls run on it and their callbacks are delivered from poll();
  /// engines inject their own here (FHttpModule, UnityWebRequest, HTTPRequest).
  std::shared_ptr<graphql::IAsyncHttpTransport> asyncTransport;
  /// Routed API WebSocket base URL. CrowdyCPP does not emulate the browser UDP
  /// proxy for gameplay traffic; this normalized endpoint carries subscriptions
  /// and the realtime control stream.
  std::string wsUrl;
  /// Optional explicitly complete WebSocket endpoint (or a path relative to
  /// wsUrl). When empty, wsUrl is normalized to exactly one /graphql.
  std::string wsEndpoint;
  /// WebSocket transport for GraphQL subscriptions. Uses the optional libcurl
  /// implementation when available; engine wrappers inject their own async
  /// socket implementation here.
  std::shared_ptr<graphql::IWebSocketTransport> webSocketTransport;
  /// Acknowledgement, frame, and capped reconnect limits for subscriptions.
  graphql::GraphQLSubscriptionOptions webSocket;
};

/// Ordered stage reached by refreshGameplayToken(). Complete is the only
/// successful terminal stage; every other value identifies where rotation
/// stopped.
enum class GameplayTokenRefreshStage : std::uint8_t {
  Quiesce = 0,
  Refresh,
  Install,
  Reconnect,
  Complete,
};

inline const char* gameplayTokenRefreshStageName(
    GameplayTokenRefreshStage stage) {
  switch (stage) {
    case GameplayTokenRefreshStage::Quiesce: return "Quiesce";
    case GameplayTokenRefreshStage::Refresh: return "Refresh";
    case GameplayTokenRefreshStage::Install: return "Install";
    case GameplayTokenRefreshStage::Reconnect: return "Reconnect";
    case GameplayTokenRefreshStage::Complete: return "Complete";
  }
  return "?";
}

/// Typed result of safe gameplay-token rotation. On a refresh-stage failure
/// the old bearer remains installed. On a reconnect-stage failure
/// tokenInstalled stays true and the fresh bearer is retained so callers can
/// retry Connection::connect() without rotating again.
struct GameplayTokenRefreshResult {
  GameplayTokenRefreshStage stage = GameplayTokenRefreshStage::Quiesce;
  Status status = Errc::Rejected;
  domains::AppTokenResponse token;
  std::string errorCode;
  std::string errorMessage;

  bool hadActiveReplication = false;
  bool tokenInstalled = false;
  bool reconnectAttempted = false;
  bool reconnected = false;
  replication::ConnState previousReplicationState =
      replication::ConnState::Idle;
  replication::Assignment previousReplicationEndpoint;
  replication::Assignment replicationEndpoint;

  bool ok() const {
    return stage == GameplayTokenRefreshStage::Complete && status.ok();
  }
};

using GameplayTokenRefreshCallback =
    std::function<void(GameplayTokenRefreshResult)>;

/// What a re-discovery did (0.96.0): CrowdyClient::rediscoverEndpoint(appId, unreachable).
struct RediscoverResult {
  /// The client moved: its requests, its subscription socket and its next realtime-server
  /// assignment go to `endpoint`.
  bool moved = false;
  /// The GraphQL endpoint in use when the call returned, moved or not.
  std::string endpoint;
  /// `endpoint` is on the shared origin (ClientConfig::discoveryUrl), not on an instance's own
  /// address. True after a fall back to it, and for a client that was there all along.
  bool onSharedOrigin = false;
  /// The call asked and there was nowhere else to go: re-discovery is not configured, the
  /// shared origin gave no answer (or the client knows no app to ask about), or the answer
  /// named only addresses the client could not reach and the shared origin was no way out
  /// (not configured, outside the estate, unreachable itself, or where the client already
  /// is). False with `moved` false means another caller's re-discovery was in flight: read
  /// graphqlClient().endpoint() once it is done.
  bool nowhereElse = false;
};

/// The Crowded Kingdoms client. Domain accessors mirror CrowdyJS sub-clients;
/// replication() is the native-UDP replacement for CrowdyJS's client.udp /
/// client.realtime.
class CrowdyClient {
 public:
  explicit CrowdyClient(ClientConfig config);
  ~CrowdyClient();

  CrowdyClient(const CrowdyClient&) = delete;
  CrowdyClient& operator=(const CrowdyClient&) = delete;
  CrowdyClient(CrowdyClient&&) noexcept;
  CrowdyClient& operator=(CrowdyClient&&) noexcept;

  // ----- Auth state -----------------------------------------------------------
  /// Seed a token directly (identity session token on an identity client, or
  /// an app-scoped token on a per-game client).
  void setToken(const std::string& token) { auth_->setToken(token); }
  std::string getToken() const { return auth_->token(); }
  /// Restore a persisted token from the configured token store.
  bool restoreSession() { return auth_->restore(); }
  graphql::AuthState& authState() { return *auth_; }

  // ----- Game-client surface --------------------------------------------------
  /// Where apps are placed. Ask BEFORE authenticating: the shared origin is a
  /// multivalue record over every datacenter, so a cold client's first request
  /// lands wherever DNS pointed it, and logging in there writes the session in
  /// the wrong datacenter.
  domains::DiscoveryAPI& discovery() { return *discovery_; }
  /// Instance lifecycle events (SERVER_DRAINING and the terminal codes).
  /// watchRealtimeControl() is the usual way in; this is the raw surface.
  domains::RealtimeControlAPI& realtimeControl() { return *realtimeControl_; }
  domains::AuthAPI& auth() { return *authApi_; }
  domains::UsersAPI& users() { return *users_; }
  domains::PortalAPI& portal() { return *portal_; }
  domains::ServerStatusAPI& serverStatus() { return *serverStatus_; }
  domains::ChunksAPI& chunks() { return *chunks_; }
  domains::VoxelsAPI& voxels() { return *voxels_; }
  domains::ActorsAPI& actors() { return *actors_; }
  domains::AvatarsAPI& avatars() { return *avatars_; }
  domains::StateAPI& state() { return *state_; }
  domains::HostAPI& host() { return *host_; }
  domains::TeleportAPI& teleport() { return *teleport_; }
  /// The input log: recorded client inputs of an app with replay logging on.
  domains::InputLogAPI& inputLog() { return *inputLog_; }
  domains::TeamsAPI& teams() { return *teams_; }
  domains::ChannelsAPI& channels() { return *channels_; }
  /// Grid tokens and grid channels (DN-10).
  domains::GridsAPI& grids() { return *grids_; }
  /// ck-exec: an app's server code as hubs and spokes, and
  /// players' mods on grids they own.
  domains::ExecAPI& exec() { return *exec_; }
  domains::PlayerWalletAPI& playerWallet() { return *playerWallet_; }
  /// Grid claims and the app's player-code administration.
  domains::MarketplaceAPI& marketplace() { return *marketplace_; }
  domains::GameAppsAPI& gameApps() { return *gameApps_; }
  /// Player safety in an app: who hears and sees the player, contacts, blocks, a parent's
  /// consent, reports and the app's recording state (ck-api v2.60.0). App token.
  domains::SafetyAPI& safety() { return *safety_; }
  /// An app's safety reports, for its moderators (moderate_safety; identity session). The same
  /// instance as admin().moderation().
  domains::ModerationAPI& moderation();
#ifndef CROWDY_NO_EXCEPTIONS
  /// Caller-owned, app-scoped Crowdy Studio projects and reusable files.
  /// Source remains owner-private; grid affinity never grants runtime authority.
  domains::CrowdyStudioAPI& crowdyStudio() { return *crowdyStudio_; }
  /// GitHub-backed project transport on the same session. Status / layout /
  /// tree / file / put / delete / refresh work with an app token; connect /
  /// repos / bind / unbind need the identity session.
  domains::CrowdyStudioGitHubAPI& crowdyStudioGitHub() {
    return *crowdyStudioGitHub_;
  }
#endif
  domains::PlatformAPI& platform() { return *platform_; }
  /// Agentic Crowdy Studio policy, sanitized usage, provider-data consent,
  /// the live-modding check and the model list: what a Studio dock asks. The
  /// agent itself runs in the dock (CrowdyJS `dsh` in a browser, or a game's)
  /// against the metered `/v1/model` endpoint; this SDK does not drive it.
  domains::CrowdyStudioAgentAPI& crowdyStudioAgent() {
    return *crowdyStudioAgent_;
  }
  /// This tier's Crowdy Studio, from the endpoint in use (`ck.<root>` and
  /// `ck-<label>.<root>` are served by `studio.<root>`; see
  /// crowdy/studio_origin.hpp); empty when the endpoint follows no such
  /// convention.
  std::string studioOrigin() const;
#ifndef CROWDY_NO_EXCEPTIONS
  /**
   * Builds an independent, lifetime-safe native Studio assembly from cloned
   * typed domain adapters sharing this client's transport/auth dispatcher.
   * The returned integration may outlive CrowdyClient unless config.crypto was
   * externally borrowed; in that case options.crypto must retain it.
   */
  std::unique_ptr<studio::CrowdyStudioIntegration>
  createCrowdyStudioIntegration(
      studio::CrowdyStudioIntegrationOptions options);
  /// A Crowdy Studio draft test / live deploy runner that does not block
  /// (crowdy/studio/mod_runner.hpp), on cloned domain adapters sharing this
  /// client's session; its callbacks are delivered from poll().
  std::unique_ptr<studio::CrowdyStudioModRunner> createCrowdyStudioModRunner();
  /// The same runner over an API client of its own, whose requests carry
  /// `appToken` whatever this client's session holds when a run's later steps
  /// go out: for an engine that installs a management or an app token on this
  /// client before each call. It starts at this client's endpoint, shares its
  /// transports and dispatcher (callbacks still come from poll()), follows a
  /// WRONG_DATACENTER move within this client's estate on its own (this
  /// client's requests follow theirs), and holds the token in memory only.
  /// Call setAppToken on the runner when the app token rotates.
  std::unique_ptr<studio::CrowdyStudioModRunner> createCrowdyStudioModRunner(std::string appToken);
#endif

  // ----- Gameplay-token lifecycle ----------------------------------------------
  /// Safely rotate the app-scoped bearer used by GraphQL and native UDP.
  /// Captures the active native connection, handlers, mode, and endpoint;
  /// quiesces it under the old token; refreshes through portal(); installs the
  /// new token while the socket is closed; then reconnects the same Connection
  /// so handlers remain registered exactly once. No browser UDP-proxy
  /// operations are issued.
  GameplayTokenRefreshResult refreshGameplayToken();

  /// Non-throwing async twin. The portal request uses the configured async
  /// transport and the callback is delivered from poll(). Quiesce happens
  /// before the request starts; reconnect uses the preserved native
  /// Connection.
  void refreshGameplayTokenAsync(GameplayTokenRefreshCallback cb);

  // ----- Async API completion --------------------------------------------------
  /// Drain finished async API callbacks on the calling thread. Call once per
  /// tick from the game thread so *Async callbacks fire where engine objects
  /// are safe to touch. No-op unless an async transport routes through it.
  void poll();

  // ----- Native replication ----------------------------------------------------
  /// The native UDP replication client (lazily constructed). Connect with an
  /// app-scoped token held by this client.
  replication::ReplicationClient& replication();

  // ----- Privileged surfaces ---------------------------------------------------
  /// Studio-admin surface (orgs, apps, billing, usage, ...). Drive
  /// with an org/admin token from a trusted context.
  domains::AdminAPI& admin() { return *admin_; }
  /// Fleet sessions for the organization's own game servers: open, refresh and close, with
  /// the organization's org token as this client's bearer (setToken), on a server the
  /// organization runs. The same instance as admin().fleetSessions()
  /// (crowdy/domains/fleet_sessions.hpp). Refresh and close work only with the org token
  /// that opened the session.
  domains::FleetSessionsAPI& fleetSessions();

  // ----- Low-level escape hatches ------------------------------------------------
  /// Raw GraphQL against the API endpoint.
  graphql::GraphQLClient& graphqlClient() { return *gql_; }
  /// Normalized routed WebSocket endpoint. Empty when neither wsUrl nor
  /// wsEndpoint was configured.
  const std::string& websocketEndpoint() const { return websocketEndpoint_; }
  /// Generic graphql-transport-ws subscriptions against the API.
  graphql::GraphQLSubscriptionClient& subscriptions() {
    return *subscriptions_;
  }

  /// Move every transport to another datacenter: GraphQL endpoint, WebSocket
  /// subscriptions, and a fresh UDP assignment. Wired to WRONG_DATACENTER
  /// automatically; call it directly only when you have your own reason to move.
  ///
  /// Refuses a target the rule for a server-named address refuses
  /// (graphql::whyNotFollow, 0.96.0: outside this client's estate, another host
  /// when either is an IP literal, http or ws when the endpoint in use is https
  /// or wss, userinfo), for `httpUrl` and for `wsUrl` when it is given, and logs
  /// that once for each address. Returns whether the move happened. `wsUrl` may
  /// be empty, in which case it is derived from httpUrl. False means nothing
  /// changed — the endpoint was already current, empty, or refused.
  bool moveToDatacenter(const std::string& httpUrl,
                        const std::string& wsUrl = {});

  /// Ask where to go and move there. Returns whether the client actually moved.
  ///
  /// Never throws and never leaves the client worse off: with no answer, an
  /// unchanged answer, or a failing lookup, the client stays where it is on its
  /// normal retry. Concurrent calls share one attempt, because several things
  /// notice a dead endpoint at once and each applying its own answer would move
  /// a struggling client repeatedly.
  bool rediscoverEndpoint(const std::string& appId);

  /// Ask where to go, having failed to reach `unreachable`, and say what happened (0.96.0,
  /// cks-minecraft-mod MC-42). Call it when you have your own evidence that the address in
  /// use does not answer; the request path calls it by itself after
  /// ClientConfig::rediscoverAfterFailures requests in a row got no answer.
  ///
  /// `unreachable` are URLs or hosts (`https://ck-va-2.example.com/graphql`,
  /// `ck-va-2.example.com`) the caller could not reach. They are remembered with the ones
  /// the request path could not reach: at most 8 addresses, each for 5 minutes
  /// (graphql::UnreachableAddresses). The address in use counts as one of them for this call.
  ///
  /// The shared origin's answer is followed unless it names a remembered address or the one
  /// in use. Then the client falls back to the shared origin itself
  /// (ClientConfig::discoveryUrl) as its endpoint: that is the address that answered the
  /// question, where an instance's own name may be gone. Gameplay then goes through the
  /// shared balancer until something moves the client again (a WRONG_DATACENTER answer, a
  /// SERVER_DRAINING event, another re-discovery). The same-estate rule (estate.hpp) holds
  /// for the fallback as for any move.
  ///
  /// rediscoverEndpoint(appId) keeps its contract: an answer naming the address in use is no
  /// move. It shares the remembered addresses, so it follows no answer naming one of them.
  /// Never throws; concurrent calls share one attempt.
  RediscoverResult rediscoverEndpoint(const std::string& appId,
                                      const std::vector<std::string>& unreachable);

  /// Use the address a token refresh answered (0.96.0, Application API v2.95.1). Called
  /// by the client itself after every refresh that installs its token: portal().refresh()
  /// and refreshAsync(), refreshGameplayToken() and its async twin, and the realtime
  /// connection's own refresh, unless ClientConfig::followRefreshAddress is false. Call
  /// it yourself only for an answer you obtained by a path of your own (the switch does
  /// not stop a call you make). Returns whether the client's requests moved.
  ///
  /// An Application API instance answers a refresh with its own address while it stays
  /// in service, and with another instance's when it is about to be removed. So the
  /// answer differs from the address in use in two cases: the instance is leaving, or
  /// the client called through the shared origin. When `token.applicationApiUrl` (or the
  /// deprecated gameApiUrl, when the new name is empty) names another address than the
  /// one in use:
  ///
  /// - Requests go to it from the next one on (graphqlClient().endpoint()).
  /// - A subscription socket that is live stays where it is. The instance it is on tells
  ///   it when it is draining, and watchRealtimeControl() moves it then. Whatever opens
  ///   next (a first subscribe, a reconnect after the socket fails) dials
  ///   `token.applicationApiWsUrl`, or the address derived from applicationApiUrl.
  /// - The realtime connection is not reassigned, and a hub connection is not touched:
  ///   neither is on the API instance's address.
  /// - The HTTP transport's kept connections to the address left are not closed. They
  ///   age out in the transport, which another client may share.
  ///
  /// Nothing changes when the answer names no address or the one in use, when it names
  /// an address this client could not reach in the last minutes, or when the rule for a
  /// server-named address refuses the API address or the WebSocket one
  /// (graphql::whyNotFollow: another estate, another host when either is an IP literal,
  /// http or ws when the endpoint in use is https or wss). The last two are logged once
  /// for each address.
  bool followRefreshAddress(const domains::AppTokenResponse& token);

  /// Watch the realtime control stream and act on it: SERVER_DRAINING
  /// re-discovers immediately and keeps the connection, terminal codes are
  /// surfaced. `onEvent` still sees every event, so a host can log or display
  /// them; pass nothing if the automatic handling is all you want.
  ///
  /// Requires an app-scoped token. Keep the returned handle alive — destroying
  /// it cancels the subscription.
  graphql::SubscriptionHandle watchRealtimeControl(
      std::function<void(domains::RealtimeConnectionEvent)> onEvent = {});

  /// True when re-discovery is available (a callback was supplied, or
  /// discoveryUrl was set so the client could build one).
  bool canRediscover() const { return rediscover_->hasCallback(); }

  /// The app this client plays: the live replication connection's app id, derived rather
  /// than stored so it cannot disagree with what is actually being played; with no
  /// connection, ClientConfig::appId (0.96.0), which is how a client that only makes
  /// requests re-discovers. Empty when neither names one.
  std::string activeAppId() const;

  const ClientConfig& config() const { return config_; }

  /// Terminal dispose: cancels queued/in-flight async callback delivery,
  /// closes subscriptions, and disconnects replication. Platform HTTP
  /// requests may still finish, but their retained completions are fenced.
  void close();

 private:
  void ensureNonblockingAsyncTransport();
  /// (Re)bind every callback that captures `this`. Called from construction and
  /// after any move; see the definition for why a move needs it.
  void installSelfHandlers();
  /// Default re-discovery: gameClientBootstrap against discoveryUrl, using the
  /// token this client already holds.
  graphql::RediscoveredEndpoint bootstrapRediscover(const std::string& appId);
  /// What moveToDatacenter() and followRefreshAddress() share. `everything` is a move of
  /// the whole client (a live subscription socket reconnects, the realtime connection is
  /// reassigned); without it only the request endpoint and the socket's next address move.
  /// Every move asks the one rule here (graphql::whyNotFollow), for both addresses.
  bool moveEndpoints(const std::string& httpUrl, const std::string& wsUrl, bool everything);
  /// Both rediscoverEndpoint() forms. `currentCounts` is the two-argument form's rule that
  /// the address in use is one the caller could not reach.
  RediscoverResult rediscoverFrom(const std::string& appId,
                                  const std::vector<std::string>& unreachable,
                                  bool currentCounts);

  ClientConfig config_;
  const core::ICrypto* crypto_ = nullptr;
  std::shared_ptr<graphql::IHttpTransport> transport_;
  std::shared_ptr<graphql::AuthState> auth_;
  std::shared_ptr<graphql::Dispatcher> dispatcher_;
  std::shared_ptr<graphql::GraphQLClient> gql_;
  /// By pointer because it owns a mutex and CrowdyClient is movable.
  std::shared_ptr<graphql::RediscoverCoordinator> rediscover_ =
      std::make_shared<graphql::RediscoverCoordinator>();
  /// Where a callback that outlives a move of this client finds it: installSelfHandlers()
  /// keeps it pointing at the owner, and the destructor clears it.
  std::shared_ptr<std::atomic<CrowdyClient*>> self_ =
      std::make_shared<std::atomic<CrowdyClient*>>(nullptr);
  /// The addresses the request path and callers could not reach lately. By pointer for the
  /// same reason.
  std::shared_ptr<graphql::UnreachableAddresses> unreachable_ =
      std::make_shared<graphql::UnreachableAddresses>();
  /// One move at a time: moveToDatacenter() writes config_ and websocketEndpoint_, and since
  /// 0.96.0 a failing request's thread can move the client as the subscription timer and the
  /// replication thread already could. Recursive, because a transport may answer a socket's
  /// close from inside the move.
  std::shared_ptr<std::recursive_mutex> moveMutex_ = std::make_shared<std::recursive_mutex>();
  /// The "knows no app id" warning has been logged; under moveMutex_.
  bool warnedNoAppId_ = false;
  /// The last server-named address this client refused to move to, and why, so the refusal
  /// is logged once for it; under moveMutex_.
  std::string refusedAddress_;
  std::shared_ptr<graphql::IAsyncHttpTransport>
      fallbackAsyncTransport_;
  std::string websocketEndpoint_;
  std::shared_ptr<graphql::IWebSocketTransport> webSocketTransport_;
  std::shared_ptr<graphql::GraphQLSubscriptionClient> subscriptions_;

  std::unique_ptr<domains::DiscoveryAPI> discovery_;
  std::unique_ptr<domains::RealtimeControlAPI> realtimeControl_;
  std::unique_ptr<domains::AuthAPI> authApi_;
  std::unique_ptr<domains::UsersAPI> users_;
  std::unique_ptr<domains::PortalAPI> portal_;
  std::unique_ptr<domains::ServerStatusAPI> serverStatus_;
  std::unique_ptr<domains::ChunksAPI> chunks_;
  std::unique_ptr<domains::VoxelsAPI> voxels_;
  std::unique_ptr<domains::ActorsAPI> actors_;
  std::unique_ptr<domains::AvatarsAPI> avatars_;
  std::unique_ptr<domains::StateAPI> state_;
  std::unique_ptr<domains::HostAPI> host_;
  std::unique_ptr<domains::TeleportAPI> teleport_;
  std::unique_ptr<domains::InputLogAPI> inputLog_;
  std::unique_ptr<domains::TeamsAPI> teams_;
  std::unique_ptr<domains::ChannelsAPI> channels_;
  std::unique_ptr<domains::GridsAPI> grids_;
  std::unique_ptr<domains::ExecAPI> exec_;
  std::unique_ptr<domains::PlayerWalletAPI> playerWallet_;
  std::unique_ptr<domains::MarketplaceAPI> marketplace_;
  std::unique_ptr<domains::GameAppsAPI> gameApps_;
  std::unique_ptr<domains::SafetyAPI> safety_;
#ifndef CROWDY_NO_EXCEPTIONS
  std::unique_ptr<domains::CrowdyStudioAPI> crowdyStudio_;
  std::unique_ptr<domains::CrowdyStudioGitHubAPI> crowdyStudioGitHub_;
#endif
  std::unique_ptr<domains::PlatformAPI> platform_;
  std::unique_ptr<domains::CrowdyStudioAgentAPI> crowdyStudioAgent_;
  std::unique_ptr<domains::AdminAPI> admin_;
  std::unique_ptr<replication::ReplicationClient> replication_;
};

}  // namespace crowdy
