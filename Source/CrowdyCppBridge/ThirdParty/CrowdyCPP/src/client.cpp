#include "crowdy/graphql/estate.hpp"
#include "crowdy/client.hpp"

#include <cctype>
#include <chrono>
#include <optional>

#ifndef CROWDY_NO_EXCEPTIONS
#include "crowdy/studio/integration.hpp"
#include "crowdy/studio/mod_runner.hpp"
#endif
#include "crowdy/studio_origin.hpp"
#include "crowdy/domains/admin.hpp"
#include "crowdy/graphql/dispatcher.hpp"
#include "crowdy/replication/connection.hpp"

namespace crowdy {

namespace {

std::string trimUrl(std::string_view value) {
  std::size_t first = 0;
  while (first < value.size() &&
         std::isspace(static_cast<unsigned char>(value[first]))) {
    ++first;
  }
  std::size_t last = value.size();
  while (last > first &&
         std::isspace(static_cast<unsigned char>(value[last - 1]))) {
    --last;
  }
  return std::string(value.substr(first, last - first));
}

bool isAbsoluteUrl(std::string_view value) {
  const std::size_t separator = value.find("://");
  return separator != std::string_view::npos && separator > 0;
}

void stripTrailingSlashes(std::string& path) {
  while (!path.empty() && path.back() == '/' &&
         !(path.size() >= 3 &&
           path.compare(path.size() - 3, 3, "://") == 0)) {
    path.pop_back();
  }
}

std::string normalizeGraphqlBase(std::string_view rawBase) {
  std::string base = trimUrl(rawBase);
  if (base.empty()) return {};

  const std::size_t suffixAt = base.find_first_of("?#");
  std::string path = base.substr(0, suffixAt);
  const std::string suffix =
      suffixAt == std::string::npos ? std::string() : base.substr(suffixAt);
  stripTrailingSlashes(path);

  constexpr std::string_view graphqlPath = "/graphql";
  while (path.size() >= graphqlPath.size() &&
         path.compare(path.size() - graphqlPath.size(), graphqlPath.size(),
                      graphqlPath) == 0) {
    path.resize(path.size() - graphqlPath.size());
    stripTrailingSlashes(path);
  }
  path += graphqlPath;
  return path + suffix;
}

std::string appendEndpointPath(std::string_view rawBase,
                               std::string_view rawPath) {
  std::string base = trimUrl(rawBase);
  std::string path = trimUrl(rawPath);
  if (base.empty()) return path;

  const std::size_t suffixAt = base.find_first_of("?#");
  const std::string suffix =
      suffixAt == std::string::npos ? std::string() : base.substr(suffixAt);
  if (suffixAt != std::string::npos) base.resize(suffixAt);
  stripTrailingSlashes(base);
  std::size_t first = 0;
  while (first < path.size() && path[first] == '/') ++first;
  return base + "/" + path.substr(first) + suffix;
}

std::string resolveGraphqlEndpoint(std::string_view base,
                                   std::string_view configured) {
  const std::string endpoint = trimUrl(configured);
  if (endpoint.empty()) return normalizeGraphqlBase(base);
  if (isAbsoluteUrl(endpoint)) return endpoint;
  if (endpoint == "graphql" || endpoint == "/graphql") {
    return normalizeGraphqlBase(base);
  }
  return appendEndpointPath(base, endpoint);
}

/// http -> ws, https -> wss, leaving anything else alone. Used when a move
/// target names an HTTP origin but no WebSocket one.
std::string httpToWebsocketUrl(std::string_view httpUrl) {
  std::string url = trimUrl(httpUrl);
  if (url.rfind("https://", 0) == 0) return "wss://" + url.substr(8);
  if (url.rfind("http://", 0) == 0) return "ws://" + url.substr(7);
  return url;
}

/// Milliseconds on the monotonic clock, for the addresses a client remembers it could not
/// reach (graphql::UnreachableAddresses).
std::int64_t steadyNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

/// An address as a log line names it: the host and the port (graphql::addressKey), never
/// the whole URL. A server-named URL can carry userinfo, a path or a query, and the line
/// is logged.
std::string named(std::string_view url) {
  const std::string key = graphql::addressKey(url);
  return key.empty() ? std::string("an address that does not parse") : serverText(key, 255);
}


/// Bridges the replication client to this CrowdyClient's GraphQL client:
/// serverWithLeastClients for assignment, refreshAppToken (current app token as
/// bearer) for rotation.
class ClientSessionProvider final : public replication::ISessionProvider {
 public:
  /// `rediscover` is asked for a better endpoint when an assignment gets no
  /// answer. It returns whether the client moved; a true earns one retry.
  /// `endpoint` reads the GraphQL endpoint in use, so the provider can tell that the
  /// client moved while its request was out (0.96.0).
  ClientSessionProvider(domains::ServerStatusAPI& serverStatus, domains::PortalAPI& portal,
                        const core::ILogger& logger,
                        std::function<bool()> rediscover = {},
                        std::function<std::string()> endpoint = {})
      : serverStatus_(serverStatus),
        portal_(portal),
        logger_(logger),
        rediscover_(std::move(rediscover)),
        endpoint_(std::move(endpoint)) {}

  Result<replication::Assignment> assignServer() override {
    replication::AssignmentFailure why;
    return assignServerOrSayWhy(why);
  }

  Result<replication::Assignment> assignServerOrSayWhy(replication::AssignmentFailure& why) override {
    bool answered = false;
    const std::string sentTo = endpoint_ ? endpoint_() : std::string();
    Result<replication::Assignment> assigned = assignOnce(why, answered);
    if (assigned.ok() || !rediscover_) return assigned;

    // AN ANSWERED REFUSAL IS RETURNED AS IT IS (0.96.0, cks-minecraft-mod MC-31).
    //
    // Until 0.96.0 every failed assignment re-discovered and, when that moved
    // the client, asked again at once. Measured with a pass-through that
    // answered with the Application API's busy body (PLATFORM_BUSY,
    // retryAfterMs 1300): gameClientBootstrap left 1 ms later and
    // serverWithLeastClients again 174 to 199 ms after the busy answer, 1.1 s
    // before the API had said to come back. A wave of joins told
    // to wait came straight back, through the shared origin and onto whichever
    // instance it named.
    //
    // The API that answered is there. Its refusal (a code, a retryAfterMs, an
    // answer that names no server, an HTTP status) goes to the caller, who
    // waits `retryAfterMs` (connectRetryWaitMs, Connection::lastAssignmentFailure).
    // A WRONG_DATACENTER answer never reaches this line as a refusal: the
    // GraphQL client follows it and asks once more before it returns.
    if (answered) return assigned;

    // No answer at all (the name does not resolve, nothing accepts, the request
    // timed out, a gateway in front of the API answered 502, 503 or 504 with no
    // GraphQL errors) often means the instance the client is pinned to has gone
    // away. Retrying the same endpoint could never recover from that, which is
    // exactly the shape of the bug re-discovery exists to fix.
    //
    // The request path counts unanswered requests too (GraphQLClient's unreachable
    // handler). When this assignment was the one that reached the count, the client
    // re-discovered and moved before the outcome came back here: the retry goes where it
    // moved, and the shared origin is not asked a second time.
    if (endpoint_ && endpoint_() != sentTo) {
      logger_.log(core::LogLevel::Info,
                  "assignServer got no answer and the client has moved; retrying assignment");
    } else {
      logger_.log(core::LogLevel::Warn,
                  "assignServer got no answer; attempting endpoint re-discovery");
      if (!rediscover_()) return assigned;
      logger_.log(core::LogLevel::Info,
                  "re-discovered an endpoint; retrying assignment");
    }
    why = replication::AssignmentFailure{};
    return assignOnce(why, answered);
  }

  Result<replication::TokenInfo> refreshToken() override { return refreshToken(nullptr); }

  Result<replication::TokenInfo> refreshToken(const replication::Assignment* current) override {
#ifndef CROWDY_NO_EXCEPTIONS
    try {
#endif
      // KEEP THE BUDDY. Naming the server the client is on lets the Game API install
      // the NEW token there (ck-api v1.83.7); without it every 30-minute refresh was
      // a re-placement, because a Buddy drops datagrams for a token it was never told
      // about. `authorizedOnCurrentServer` false means "re-assign", which is what the
      // connection did unconditionally before.
      domains::AppTokenResponse t =
          (current && !current->ip4.empty() && current->clientPort > 0)
              ? portal_.refresh(current->ip4, current->clientPort)
              : portal_.refresh();
      if (t.token.empty()) return Errc::Rejected;
      const auto gameTokenId = t.gameTokenIdInt64();
      if (!gameTokenId) return Errc::InvalidArgument;
      replication::TokenInfo info;
      info.token = t.token;
      info.gameTokenId = *gameTokenId;
      info.expiresAtEpochMs =
          core::parseIso8601Millis(t.expiresAt.data(), t.expiresAt.size());
      info.authorizedOnCurrentServer =
          current && t.hasAuthorizedServer() &&
          t.authorizedServerIp4 == current->ip4 &&
          t.authorizedServerClientPort == current->clientPort;
      return info;
#ifndef CROWDY_NO_EXCEPTIONS
    } catch (const std::exception& e) {
      // The exception's text can be the API's message: bounded and one line, as above.
      logger_.log(core::LogLevel::Error, "refreshToken failed: " + serverText(e.what()));
      return Errc::Rejected;
    }
#endif
  }

 private:
  /// One serverWithLeastClients call. A failure is Errc::Rejected, as it always was, and
  /// `why` keeps what the Application API said: its refusal code, its `retryAfterMs` and its
  /// message (or the transport's, when there was no answer). `answered` is false only when
  /// the Application API gave no answer (graphql::gotNoAnswer: a network failure, a timeout,
  /// a body that is not GraphQL, or a gateway's 502, 503 or 504 with no GraphQL errors):
  /// anything else is the API's own word, whatever it said and whatever status it came with.
  Result<replication::Assignment> assignOnce(replication::AssignmentFailure& why, bool& answered) {
    domains::ServerAssignment a;
    const graphql::GraphQLOutcome out = serverStatus_.serverWithLeastClientsOutcome(a);
    answered = !graphql::gotNoAnswer(out);
    if (!out.ok()) {
      // apiFailureOf bounds what the API sent (crowdy::bounded): the code and the message are
      // a server's text, at most 64 and 500 characters and one line, so the log line is too.
      why = graphql::apiFailureOf(out);
      why.error = Errc::Rejected;  // what a failed assignment has always answered
      logger_.log(core::LogLevel::Error,
                  "assignServer failed: " + (why.code.empty() ? why.message : why.code + ": " + why.message));
      return Errc::Rejected;
    }
    if (a.clientPort <= 0 || (a.ip4.empty() && a.ip6.empty())) {
      why.error = Errc::Rejected;
      why.message = "the answer names no server";
      return Errc::Rejected;
    }
    return replication::Assignment{a.ip4, a.ip6, a.clientPort};
  }

  domains::ServerStatusAPI& serverStatus_;
  domains::PortalAPI& portal_;
  const core::ILogger& logger_;
  std::function<bool()> rediscover_;
  std::function<std::string()> endpoint_;
};

struct GameplayRefreshPreparation {
  GameplayTokenRefreshResult result;
  std::shared_ptr<replication::Connection> connection;
  replication::Connection::Snapshot snapshot;
  std::string oldToken;
  bool reconnect = false;
  bool ready = true;
};

bool wasActiveReplicationState(replication::ConnState state) {
  return state == replication::ConnState::Connecting ||
         state == replication::ConnState::Connected ||
         state == replication::ConnState::Reconnecting;
}

GameplayRefreshPreparation prepareGameplayRefresh(
    std::shared_ptr<replication::Connection> connection) {
  GameplayRefreshPreparation preparation;
  preparation.connection = std::move(connection);
  if (!preparation.connection) return preparation;

  preparation.result.hadActiveReplication = true;
  preparation.snapshot = preparation.connection->snapshot();
  preparation.result.previousReplicationState = preparation.snapshot.state;
  preparation.result.previousReplicationEndpoint =
      preparation.snapshot.endpoint;
  preparation.reconnect =
      wasActiveReplicationState(preparation.snapshot.state);

  // Native UDP has no browser proxy to disconnect. Quiescing stops the owned
  // net thread (if any), joins it, closes the socket, and leaves the handler
  // registry on the Connection object intact.
  preparation.connection->disconnect();
  // A proactive refresh may have been completing on the owned net thread
  // while snapshot() ran. Joining above establishes its final token before
  // this rotation proceeds; retain that quiesced token for rollback.
  preparation.snapshot.config.token =
      preparation.connection->snapshot().config.token;
  if (preparation.connection->state() != replication::ConnState::Closed) {
    preparation.ready = false;
    preparation.result.stage = GameplayTokenRefreshStage::Quiesce;
    preparation.result.status = Errc::Closed;
    preparation.result.errorCode = errcName(Errc::Closed);
    preparation.result.errorMessage =
        "native replication connection did not quiesce";
  }
  return preparation;
}

#ifndef CROWDY_NO_EXCEPTIONS
void setRefreshException(GameplayTokenRefreshResult& result,
                         GameplayTokenRefreshStage stage,
                         const std::exception& error) {
  result.stage = stage;
  result.status = Errc::Rejected;
  result.errorMessage = error.what();
  if (const auto* crowdyError =
          dynamic_cast<const graphql::CrowdyError*>(&error)) {
    result.errorCode = crowdyError->code();
  } else {
    result.errorCode = errcName(Errc::Rejected);
  }
}
#endif

void setRefreshOutcome(GameplayTokenRefreshResult& result,
                       const graphql::GraphQLOutcome& outcome) {
  result.stage = GameplayTokenRefreshStage::Refresh;
  result.status = outcome.status.ok() ? Status{Errc::Rejected} : outcome.status;
  if (!outcome.errors.empty()) {
    result.errorCode = outcome.errors.front().code.empty()
                           ? "GRAPHQL_ERROR"
                           : outcome.errors.front().code;
    result.errorMessage = outcome.errors.front().message;
    return;
  }
  switch (outcome.kind) {
    case graphql::GraphQLErrorKind::Http:
      result.errorCode = "HTTP_ERROR";
      result.errorMessage =
          "GraphQL endpoint returned HTTP " +
          std::to_string(outcome.httpStatus);
      break;
    case graphql::GraphQLErrorKind::Protocol:
      result.errorCode = "PROTOCOL_ERROR";
      result.errorMessage = outcome.errorMessage;
      break;
    case graphql::GraphQLErrorKind::Network:
      result.errorCode = "NETWORK_ERROR";
      result.errorMessage = outcome.errorMessage;
      break;
    case graphql::GraphQLErrorKind::Timeout:
      result.errorCode = "TIMEOUT";
      result.errorMessage = outcome.errorMessage;
      break;
    case graphql::GraphQLErrorKind::Cancelled:
      result.errorCode = "CANCELLED";
      result.errorMessage = outcome.errorMessage;
      break;
    case graphql::GraphQLErrorKind::GraphQL:
      result.errorCode = "GRAPHQL_ERROR";
      result.errorMessage = "GraphQL refresh failed";
      break;
    case graphql::GraphQLErrorKind::None:
      result.errorCode = errcName(result.status.code);
      result.errorMessage = "gameplay token refresh failed";
      break;
  }
}

Result<replication::TokenInfo> replicationToken(
    const domains::AppTokenResponse& token) {
  const auto gameTokenId = token.gameTokenIdInt64();
  if (!gameTokenId) return Errc::InvalidArgument;
  replication::TokenInfo info;
  info.token = token.token;
  info.gameTokenId = *gameTokenId;
  info.expiresAtEpochMs =
      core::parseIso8601Millis(token.expiresAt.data(), token.expiresAt.size());
  return info;
}

/// `followAddress` is told the answer once its token is installed and before the
/// connection reconnects, so the reconnect's assignment already goes to the address the
/// refresh answered (CrowdyClient::followRefreshAddress). portal().refresh(false) does not
/// tell its own handler: the token was not installed then.
GameplayTokenRefreshResult installGameplayRefresh(
    GameplayRefreshPreparation preparation,
    const std::shared_ptr<graphql::AuthState>& auth,
    domains::AppTokenResponse token,
    const std::function<void(const domains::AppTokenResponse&)>& followAddress) {
  auto result = std::move(preparation.result);
  result.token = std::move(token);
  if (result.token.token.size() != wire::kTokenOctets) {
    result.stage = GameplayTokenRefreshStage::Install;
    result.status = Errc::InvalidArgument;
    result.errorCode = errcName(Errc::InvalidArgument);
    result.errorMessage =
        "refreshAppToken returned invalid native token material";
    return result;
  }

  auto fresh = replicationToken(result.token);
  if (!fresh.ok()) {
    result.stage = GameplayTokenRefreshStage::Install;
    result.status = fresh.error();
    result.errorCode = "GAME_TOKEN_ID_OUT_OF_RANGE";
    result.errorMessage =
        "refreshAppToken returned a gameTokenId outside the native int64 wire range";
    return result;
  }
#ifndef CROWDY_NO_EXCEPTIONS
  try {
#endif
    // The socket is closed, so installing the native HMAC key first and then
    // publishing the shared GraphQL bearer is one quiesced cutover: no send
    // can observe mixed credentials.
    if (preparation.connection) {
      preparation.connection->setHandlers(preparation.snapshot.handlers);
      preparation.connection->setToken(fresh.value());
    }
    auth->setToken(result.token.token);
#ifndef CROWDY_NO_EXCEPTIONS
  } catch (const std::exception& error) {
    if (preparation.connection) {
      preparation.connection->setToken(preparation.snapshot.config.token);
    }
    try {
      auth->setToken(preparation.oldToken);
    } catch (const std::exception&) {
    }
    setRefreshException(result, GameplayTokenRefreshStage::Install, error);
    return result;
  }
#endif
  result.tokenInstalled = true;
  if (followAddress) followAddress(result.token);

  if (preparation.connection && preparation.reconnect) {
    result.reconnectAttempted = true;
    Status connected = preparation.connection->connect();
    if (!connected.ok()) {
      result.stage = GameplayTokenRefreshStage::Reconnect;
      result.status = connected;
      result.errorCode = errcName(connected.code);
      result.errorMessage =
          "fresh gameplay token installed; native replication reconnect failed";
      result.replicationEndpoint =
          preparation.connection->assignmentSnapshot();
      return result;
    }
    result.reconnected = true;
    result.replicationEndpoint = preparation.connection->assignmentSnapshot();
  } else {
    result.replicationEndpoint = result.previousReplicationEndpoint;
  }

  result.stage = GameplayTokenRefreshStage::Complete;
  result.status = Errc::Ok;
  return result;
}

}  // namespace

CrowdyClient::CrowdyClient(ClientConfig config) : config_(std::move(config)) {
  crypto_ = config_.crypto;
  if (!crypto_) {
#ifdef CROWDY_HAS_OPENSSL
    crypto_ = &core::opensslCrypto();
#else
    crypto_ = &core::unavailableCrypto();
#endif
  }
  transport_ = config_.transport ? config_.transport : graphql::makeCurlTransport();
  auth_ = std::make_shared<graphql::AuthState>(config_.tokenStore);
  dispatcher_ = std::make_shared<graphql::Dispatcher>();

  // THE DEFAULT ORIGIN, AND IT IS ALL-OR-NOTHING.
  //
  // A config that names no origin at all gets the tier's public one, from the
  // generated crowdy/default_origin.hpp. A config that names ANY of them gets
  // exactly what it named: filling in the rest would put HTTP on the caller's
  // host and the websocket on the tier default, which is one session across two
  // origins and looks connected the whole time.
  //
  // discoveryUrl is filled too, and deliberately: the default IS the shared
  // multivalue name over every datacenter's balancer, which is precisely what
  // discoveryUrl wants. Leaving it empty would give an unconfigured client no
  // way back from an instance that stops answering.
  if (config_.httpUrl.empty() && config_.wsUrl.empty() &&
      config_.wsEndpoint.empty()) {
    config_.httpUrl = kDefaultHttpOrigin;
    config_.wsUrl = kDefaultWsOrigin;
    if (config_.discoveryUrl.empty()) config_.discoveryUrl = kDefaultHttpOrigin;
  }

  const std::string endpoint =
      resolveGraphqlEndpoint(config_.httpUrl, config_.graphqlEndpoint);

  gql_ = std::make_shared<graphql::GraphQLClient>(
      graphql::GraphQLClientConfig{endpoint, config_.timeoutMs, config_.maxResponseBytes,
                                   config_.connectTimeoutMs},
      transport_, auth_);
  websocketEndpoint_ = resolveGraphqlEndpoint(config_.wsUrl, config_.wsEndpoint);
  const std::string subscriptionEndpoint =
      websocketEndpoint_.empty() ? endpoint : websocketEndpoint_;

  // One completion pump, so poll() drains every async HTTP and WebSocket
  // callback, and wire in engine transports.
  gql_->setDispatcher(dispatcher_);
  if (config_.asyncTransport) {
    gql_->setAsyncTransport(config_.asyncTransport);
  }
  webSocketTransport_ = config_.webSocketTransport
                            ? config_.webSocketTransport
                            : graphql::makeCurlWebSocketTransport();
  if (!webSocketTransport_ && graphql::curlWebSocketTransportBuilt()) {
    // The build has the transport and the libcurl this program runs with does not: a
    // consumer linked another libcurl. Said once and loudly, because every hub connection
    // and subscription would otherwise fail later with nothing to say why.
    core::defaultLogger().log(
        core::LogLevel::Error,
        "CrowdyCPP was built with libcurl's WebSocket transport, and the libcurl this program "
        "runs with has no WebSocket support (it needs 8.13 or newer, with ws and wss): hub "
        "connections and GraphQL subscriptions have no transport. Link the libcurl CrowdyCPP "
        "was built with, or set ClientConfig::webSocketTransport.");
  }
  subscriptions_ = std::make_shared<graphql::GraphQLSubscriptionClient>(
      graphql::GraphQLSubscriptionClientConfig{
          subscriptionEndpoint, config_.webSocket,
          graphql::GraphQLWebSocketEndpointKind::Complete},
      webSocketTransport_, auth_, dispatcher_);

  // One origin, so the split below is by the TOKEN a surface needs, not by the
  // endpoint it is sent to.
  discovery_ = std::make_unique<domains::DiscoveryAPI>(gql_);
  realtimeControl_ =
      std::make_unique<domains::RealtimeControlAPI>(subscriptions_);
  authApi_ = std::make_unique<domains::AuthAPI>(gql_, auth_);
  users_ = std::make_unique<domains::UsersAPI>(gql_);
  portal_ = std::make_unique<domains::PortalAPI>(gql_, auth_, *crypto_);
  platform_ = std::make_unique<domains::PlatformAPI>(gql_);

  serverStatus_ = std::make_unique<domains::ServerStatusAPI>(gql_);
  chunks_ = std::make_unique<domains::ChunksAPI>(gql_);
  voxels_ = std::make_unique<domains::VoxelsAPI>(gql_);
  actors_ = std::make_unique<domains::ActorsAPI>(gql_);
  avatars_ = std::make_unique<domains::AvatarsAPI>(gql_);
  state_ = std::make_unique<domains::StateAPI>(gql_);
  host_ = std::make_unique<domains::HostAPI>(gql_);
  teleport_ = std::make_unique<domains::TeleportAPI>(gql_);
  inputLog_ = std::make_unique<domains::InputLogAPI>(gql_);
  teams_ = std::make_unique<domains::TeamsAPI>(gql_);
  channels_ = std::make_unique<domains::ChannelsAPI>(gql_);
  grids_ = std::make_unique<domains::GridsAPI>(gql_);
  exec_ = std::make_unique<domains::ExecAPI>(gql_, webSocketTransport_);
  playerWallet_ = std::make_unique<domains::PlayerWalletAPI>(gql_);
  marketplace_ = std::make_unique<domains::MarketplaceAPI>(gql_);
  gameApps_ = std::make_unique<domains::GameAppsAPI>(gql_);
  safety_ = std::make_unique<domains::SafetyAPI>(gql_);
#ifndef CROWDY_NO_EXCEPTIONS
  crowdyStudio_ = std::make_unique<domains::CrowdyStudioAPI>(gql_);
  crowdyStudioGitHub_ = std::make_unique<domains::CrowdyStudioGitHubAPI>(gql_);
#endif
  crowdyStudioAgent_ =
      std::make_unique<domains::CrowdyStudioAgentAPI>(gql_, dispatcher_);

  admin_ = std::make_unique<domains::AdminAPI>(gql_, gameApps_.get());

  // Every transport moves together or the client ends up querying one
  // datacenter while playing in another — which does not fail, it just makes
  // every gameplay write cross the country.
  if (config_.rediscover) {
    rediscover_->setCallback(config_.rediscover);
  } else if (!config_.discoveryUrl.empty()) {
    // The common case is a game that was handed an app token and nothing else,
    // by the Overworld portal. It cannot re-mint (that needs the identity
    // session), so without this it could not recover at all.
    rediscover_->setCallback(
        [this](const std::string& appId) { return bootstrapRediscover(appId); });
  }
  installSelfHandlers();
}

/// (Re)bind the callbacks that capture `this`.
///
/// The GraphQL client, the subscription client and the coordinator all outlive a
/// MOVE of their owner — they are held by shared_ptr, so the pointers transfer
/// while the lambdas inside them keep pointing at the object that was moved
/// FROM. Calling one then would touch a moved-from CrowdyClient. Rebinding on
/// every move is the only thing that keeps them honest.
void CrowdyClient::installSelfHandlers() {
  if (self_) self_->store(this, std::memory_order_release);
  // A refresh's answer names the address to use from then on (Application API v2.95.1).
  // Through self_: refreshAsync()'s completion keeps the handler past this client.
  if (portal_ && self_) {
    portal_->setRefreshedHandler([self = self_](const domains::AppTokenResponse& token) {
      CrowdyClient* client = self->load(std::memory_order_acquire);
      // ClientConfig::followRefreshAddress false: the token is installed and nothing moves.
      if (client && client->config_.followRefreshAddress) {
        (void)client->followRefreshAddress(token);
      }
    });
  }
  if (gql_) {
    gql_->setWrongDatacenterHandler(
        [this](const graphql::DatacenterMove& move) {
          return moveToDatacenter(move.applicationApiUrl, move.applicationApiWsUrl);
        });
  }
  if (rediscover_ && !config_.rediscover && !config_.discoveryUrl.empty()) {
    rediscover_->setCallback(
        [this](const std::string& appId) { return bootstrapRediscover(appId); });
  }
  if (rediscover_ && rediscover_->hasCallback() && subscriptions_) {
    subscriptions_->setRepeatedFailureHandler(
        config_.rediscoverAfterFailures,
        [this] { (void)rediscoverEndpoint(activeAppId()); });
  }
  // THE REQUEST PATH'S OWN SIGNAL (0.96.0, cks-minecraft-mod MC-42).
  //
  // Until 0.96.0 only the subscription socket's repeated failures, a draining
  // event and a failed realtime assignment re-discovered. A game server's
  // per-player client has none of them: it only makes requests. On 2026-12-01
  // an API instance was removed while app tokens named it, and every such
  // client failed every request ("Could not resolve hostname") until its token
  // could no longer be refreshed and the player was signed in again.
  //
  // The endpoint that stopped answering is named to the re-discovery, so an
  // answer that sends the client back to it is not followed.
  if (gql_) {
    if (rediscover_ && rediscover_->hasCallback()) {
      gql_->setUnreachableHandler(
          config_.rediscoverAfterFailures,
          [this](const graphql::UnreachableEndpoint& gone) {
            const std::string appId = activeAppId();
            // With an app to ask about, or a callback of the caller's own that may need
            // none. Otherwise bootstrapRediscover says, once, why nothing happens.
            if (!appId.empty() || config_.rediscover) {
              core::defaultLogger().log(
                  core::LogLevel::Warn,
                  std::to_string(gone.failures) + " requests in a row did not reach " +
                      named(gone.endpoint) + " (" + gone.lastError +
                      "); re-discovering an endpoint");
            }
            (void)rediscoverEndpoint(appId, {gone.endpoint});
          });
    } else {
      gql_->setUnreachableHandler(0, {});
    }
  }
}

graphql::RediscoveredEndpoint CrowdyClient::bootstrapRediscover(
    const std::string& appId) {
  graphql::RediscoveredEndpoint result;
  if (config_.discoveryUrl.empty()) return result;
  if (appId.empty()) {
    // The shared origin is asked where an app is served. A client with no realtime
    // connection and no ClientConfig::appId cannot say which, and until 0.96.0 it stayed
    // on its endpoint without a word. Said once: an identity client plays no app, and its
    // failing requests would otherwise say this every third time.
    bool first = false;
    {
      std::lock_guard<std::recursive_mutex> lock(*moveMutex_);
      first = !warnedNoAppId_;
      warnedNoAppId_ = true;
    }
    if (first) {
      core::defaultLogger().log(
          core::LogLevel::Warn,
          "cannot re-discover: this client knows no app id; set ClientConfig::appId "
          "(gameClientConfig() does) or connect replication first");
    }
    return result;
  }

  // A SEPARATE client on the shared origin, not this one. Re-discovery runs
  // precisely when this client's endpoint has stopped answering, so asking it
  // would be asking the broken thing where to go.
  ClientConfig probe;
  probe.httpUrl = config_.discoveryUrl;
  probe.graphqlEndpoint = config_.graphqlEndpoint;
  probe.timeoutMs = config_.timeoutMs > 0 && config_.timeoutMs < graphql::kRediscoverProbeTimeoutMs
                        ? config_.timeoutMs
                        : graphql::kRediscoverProbeTimeoutMs;
  probe.maxResponseBytes = config_.maxResponseBytes;
  probe.transport = transport_;
  probe.crypto = crypto_;
  auto probeGql = std::make_shared<graphql::GraphQLClient>(
      graphql::GraphQLClientConfig{
          resolveGraphqlEndpoint(probe.httpUrl, probe.graphqlEndpoint),
          probe.timeoutMs, probe.maxResponseBytes, config_.connectTimeoutMs},
      transport_, auth_);

  graphql::JVal vars;
  vars["appId"] = appId;
  bool ok = false;
  graphql::Json data;
  probeGql->requestAsync(
      gen::serverStatus::kGameClientRediscoverIsolatedDocument, vars,
      gen::serverStatus::kGameClientRediscoverOperationName,
      [&](graphql::GraphQLOutcome out) {
        ok = out.ok();
        if (ok) data = out.data;
      });
  if (!ok) return result;

  const graphql::Json bootstrap =
      data.isObject() && data["gameClientBootstrap"].isObject()
          ? data["gameClientBootstrap"]
          : data;
  result.httpUrl = bootstrap["applicationApiUrl"].asString();
  result.wsUrl = bootstrap["applicationApiWsUrl"].asString();
  return result;
}

graphql::SubscriptionHandle CrowdyClient::watchRealtimeControl(
    std::function<void(domains::RealtimeConnectionEvent)> onEvent) {
  return realtimeControl_->watch(
      [this, onEvent = std::move(onEvent)](
          domains::RealtimeConnectionEvent event) {
        if (event.draining()) {
          // Advisory, mid-stream, on a HEALTHY subscription: the instance still
          // works, so move now rather than waiting for it to stop. Not counted
          // toward rediscoverAfterFailures, because nothing has failed — the
          // whole value of this signal is that it arrives first.
          core::defaultLogger().log(
              core::LogLevel::Warn,
              "server is draining; re-discovering an endpoint before it stops");
          (void)rediscoverEndpoint(activeAppId());
        }
        if (onEvent) onEvent(std::move(event));
      });
}

std::string CrowdyClient::activeAppId() const {
  // Derived from the live connection rather than stored, so it cannot disagree
  // with the app the client is actually playing.
  if (replication_) {
    if (auto connection = replication_->activeConnection()) {
      const std::int64_t appId = connection->snapshot().config.appId;
      if (appId != 0) return std::to_string(appId);
    }
  }
  // A client that only makes requests has no connection to derive it from
  // (0.96.0): what its configuration says, or nothing.
  return config_.appId;
}

bool CrowdyClient::rediscoverEndpoint(const std::string& appId) {
  return rediscoverFrom(appId, {}, false).moved;
}

RediscoverResult CrowdyClient::rediscoverEndpoint(
    const std::string& appId, const std::vector<std::string>& unreachable) {
  return rediscoverFrom(appId, unreachable, true);
}

RediscoverResult CrowdyClient::rediscoverFrom(
    const std::string& appId, const std::vector<std::string>& unreachable,
    bool currentCounts) {
  const std::int64_t now = steadyNowMs();
  for (const std::string& url : unreachable) unreachable_->remember(url, now);

  RediscoverResult result;
  const auto finish = [&](bool moved, bool nowhereElse) {
    result.moved = moved;
    result.nowhereElse = nowhereElse;
    result.endpoint = gql_->endpoint();
    const std::string shared = graphql::addressKey(config_.discoveryUrl);
    result.onSharedOrigin = !shared.empty() && shared == graphql::addressKey(result.endpoint);
    return result;
  };

  bool asked = false;
  const graphql::RediscoveredEndpoint next = rediscover_->attempt(appId, &asked);
  // Not asked: there is nobody to ask (nowhere else), or another caller is asking now.
  if (!asked) return finish(false, !rediscover_->hasCallback());
  // No answer, or one that names no API origin. A WebSocket-only answer never moved a
  // client: HTTP staying behind would split one session over two instances.
  if (next.httpUrl.empty()) return finish(false, true);

  // The default probe was answered BY the shared origin, so whatever was remembered of it,
  // it answers now. A callback of the caller's own (a re-mint) proves nothing about it.
  if (!config_.rediscover) unreachable_->forget(config_.discoveryUrl);

  const std::string current = gql_->endpoint();
  const bool namesCurrent = graphql::addressKey(next.httpUrl) == graphql::addressKey(current);
  const bool namesUnreachable = unreachable_->contains(next.httpUrl, now);
  if (!namesUnreachable &&
      !(namesCurrent && (currentCounts || unreachable_->contains(current, now)))) {
    // Same-URL is not a move, and reporting one would let a caller believe it had
    // recovered while sitting on the endpoint that just failed.
    //
    // The answer is held to the one rule (moveEndpoints), whoever gave it: the shared
    // origin, or the caller's own callback (ClientConfig::rediscover). A callback's
    // answer is most often a server's word passed on (a re-mint's applicationApiUrl),
    // and it was bounded to the estate before 0.96.0. A bound is not loosened to match
    // a sibling: CrowdyPy bounds it too, and CrowdyJS does not yet.
    const bool moved = moveToDatacenter(next.httpUrl, next.wsUrl);
    return finish(moved, !moved);
  }

  // THE ANSWER NAMES AN ADDRESS THIS CLIENT COULD NOT REACH (0.96.0).
  //
  // The shared origin names what it believes is serving. Measured with both
  // instance names of a datacenter unreachable, re-discovery moved one client of
  // 64, onto the other unreachable name; for the rest the answer was an address
  // the client had just failed to reach, or the one it was on. Following such
  // an answer is a move from one dead name to another, or no move at all.
  //
  // The shared origin itself is the address that by construction still answers
  // (it has just answered this question), so it becomes the endpoint. The
  // estate rule applies to it as to any move (moveToDatacenter).
  const std::string& shared = config_.discoveryUrl;
  const std::string sharedKey = graphql::addressKey(shared);
  if (sharedKey.empty() || sharedKey == graphql::addressKey(current) ||
      unreachable_->contains(shared, now)) {
    core::defaultLogger().log(
        core::LogLevel::Warn,
        "re-discovery named " + named(next.httpUrl) +
            ", which this client could not reach, and there is nowhere else to go; staying on " +
            named(current));
    return finish(false, true);
  }
  const bool moved = moveToDatacenter(shared, {});
  core::defaultLogger().log(
      core::LogLevel::Warn,
      "re-discovery named " + named(next.httpUrl) + ", which this client could not reach; " +
          (moved ? "using the shared origin " + named(shared)
                 : "the shared origin " + named(shared) + " could not be moved to"));
  return finish(moved, !moved);
}

bool CrowdyClient::moveToDatacenter(const std::string& httpUrl,
                                    const std::string& wsUrl) {
  return moveEndpoints(httpUrl, wsUrl, /*everything=*/true);
}

bool CrowdyClient::moveEndpoints(const std::string& httpUrl, const std::string& wsUrl,
                                 bool everything) {
  if (httpUrl.empty()) return false;
  // One move at a time; see moveMutex_.
  std::lock_guard<std::recursive_mutex> moving(*moveMutex_);
  // THE ONE RULE FOR AN ADDRESS A CLIENT IS MOVED TO (graphql::whyNotFollow, estate.hpp),
  // asked here so that every voice passes it and none can be added without it: a
  // WRONG_DATACENTER answer, a re-discovery's answer (the shared origin's, or the caller's
  // own callback's) and its fall back to the shared origin, and a token refresh's
  // address. For the requests' address and, when the answer names one, the socket's: the
  // bearer goes to both. The move is authenticated, so this bounds what may be ASKED for:
  // the same estate, an IP literal only to itself, and never from https or wss to http or
  // ws.
  {
    const std::string current = gql_->endpoint();
    if (const auto refused = graphql::whyNotMove(current, httpUrl, wsUrl)) {
      // Said once for each address refused, not at every answer that names it.
      const std::string& address = refused->webSocket ? wsUrl : httpUrl;
      const std::string key = named(address) + " " + refused->why;
      if (refusedAddress_ != key) {
        refusedAddress_ = key;
        core::defaultLogger().log(
            core::LogLevel::Warn,
            std::string("this client was told to use the ") +
                (refused->webSocket ? "WebSocket address " : "address ") + named(address) +
                " and did not follow it: " + refused->why + "; staying on " + named(current));
      }
      return false;
    }
  }

  const std::string endpoint =
      resolveGraphqlEndpoint(httpUrl, config_.graphqlEndpoint);
  const std::string nextWs = wsUrl.empty() ? httpToWebsocketUrl(httpUrl) : wsUrl;
  const std::string resolvedWs =
      nextWs.empty() ? std::string() : resolveGraphqlEndpoint(nextWs, config_.wsEndpoint);

  const bool httpMoved = gql_->setEndpoint(endpoint);
  if (httpMoved) config_.httpUrl = httpUrl;

  bool socketMoved = false;
  if (subscriptions_ && !resolvedWs.empty()) {
    if (!everything) {
      // A refresh answer's address (followRefreshAddress): requests go there now. A live
      // subscription socket is NOT torn down for it. The instance it is on tells the
      // socket when it is draining, which re-discovers and moves it then; until then it
      // works. Whatever opens next (a first subscribe, a reconnect after a failure)
      // dials the new address.
      if (httpMoved && subscriptions_->setNextEndpoint(resolvedWs)) {
        websocketEndpoint_ = resolvedWs;
        config_.wsUrl = nextWs;
      }
    } else if (httpMoved || graphql::addressKey(subscriptions_->endpoint()) ==
                                graphql::addressKey(resolvedWs)) {
      // The second case is a socket a refresh left behind: requests are already at this
      // address, the socket's next dial too, and the socket itself is still live on the
      // address the client left. A move asked for now (a draining event's re-discovery,
      // a redirect) brings it along. Without it this call would say "already there" and
      // the socket would stay on a draining instance until that stopped.
      if (subscriptions_->setEndpoint(resolvedWs)) {
        websocketEndpoint_ = resolvedWs;
        config_.wsUrl = nextWs;
        socketMoved = true;
      }
    }
  }
  if (!httpMoved && !socketMoved) return false;

  // Assignment is fetched through the GraphQL client, so it now answers from
  // the new datacenter. Without this the UDP session stays on a Buddy in the
  // datacenter that just refused the request. Not for a refresh answer's address:
  // that is another instance of the same datacenter, and the refresh itself has put
  // the new token on the realtime server the connection is on.
  if (everything && httpMoved && replication_) {
    if (auto connection = replication_->activeConnection()) {
      connection->requestReassignment();
    }
  }
  return true;
}

bool CrowdyClient::followRefreshAddress(const domains::AppTokenResponse& token) {
  // The new name first; an Application API older than v2.85.0 answers gameApi* only.
  const std::string http = !token.applicationApiUrl.empty()
                               ? token.applicationApiUrl.valueOrEmpty()
                               : token.gameApiUrl.valueOrEmpty();
  const std::string ws = !token.applicationApiWsUrl.empty()
                             ? token.applicationApiWsUrl.valueOrEmpty()
                             : token.gameApiWsUrl.valueOrEmpty();
  const std::string target = graphql::addressKey(http);
  // No address in the answer, or the address in use: nothing changes. From Application
  // API v2.95.1 that is every refresh but two kinds: the instance is about to be removed,
  // or the client called through the shared origin.
  if (target.empty()) return false;
  const std::string current = gql_->endpoint();
  if (target == graphql::addressKey(current)) return false;


  // THE ANSWER IS TRUSTED OVER WHAT THE CLIENT REMEMBERS, WITH ONE EXCEPTION.
  //
  // The instance that answered is in service and names where to be next, which is
  // better knowledge than a re-discovery's (rediscoverFrom avoids remembered addresses
  // and falls back to the shared origin; nothing of that applies here). The exception
  // is an address this client itself could not reach in the last minutes
  // (UnreachableAddresses): the client is on an address that has just answered a
  // refresh, and leaving it for one it could not reach would trade a working endpoint
  // for a failing one. It stays, and the next refresh is asked again.
  if (unreachable_->contains(http, steadyNowMs())) {
    // Said once for each address refused, not at every refresh that names it.
    bool first = false;
    {
      std::lock_guard<std::recursive_mutex> lock(*moveMutex_);
      const std::string key = target + " unreachable";
      first = refusedAddress_ != key;
      refusedAddress_ = key;
    }
    if (first) {
      core::defaultLogger().log(
          core::LogLevel::Warn,
          "a token refresh answered the address " + named(http) +
              ", which this client could not reach in the last minutes; staying on " +
              named(current));
    }
    return false;
  }
  // The one rule for a server-named address is asked in moveEndpoints, as for every voice.
  if (!moveEndpoints(http, ws, /*everything=*/false)) return false;
  {
    std::lock_guard<std::recursive_mutex> lock(*moveMutex_);
    refusedAddress_.clear();
  }
  core::defaultLogger().log(
      core::LogLevel::Info,
      "a token refresh answered the address " + named(http) + "; requests moved there from " +
          named(current));
  return true;
}

CrowdyClient::~CrowdyClient() {
  close();
  // A connection the caller still holds finds no client to re-discover through. Only when
  // the slot is still this client's: a moved-from client's was handed on.
  if (self_ && self_->load(std::memory_order_acquire) == this) {
    self_->store(nullptr, std::memory_order_release);
  }
}

CrowdyClient::CrowdyClient(CrowdyClient&& other) noexcept {
  *this = std::move(other);
}
CrowdyClient& CrowdyClient::operator=(CrowdyClient&& other) noexcept {
  if (this == &other) return *this;
  close();
  // What this client held before is gone: a connection of it that a caller kept must not
  // re-discover through the client that takes its place.
  if (self_) self_->store(nullptr, std::memory_order_release);

  config_ = std::move(other.config_);
  crypto_ = other.crypto_;
  transport_ = std::move(other.transport_);
  auth_ = std::move(other.auth_);
  dispatcher_ = std::move(other.dispatcher_);
  gql_ = std::move(other.gql_);
  rediscover_ = std::move(other.rediscover_);
  unreachable_ = std::move(other.unreachable_);
  moveMutex_ = std::move(other.moveMutex_);
  warnedNoAppId_ = other.warnedNoAppId_;
  refusedAddress_ = std::move(other.refusedAddress_);
  self_ = std::move(other.self_);
  fallbackAsyncTransport_ =
      std::move(other.fallbackAsyncTransport_);
  websocketEndpoint_ = std::move(other.websocketEndpoint_);
  webSocketTransport_ = std::move(other.webSocketTransport_);
  subscriptions_ = std::move(other.subscriptions_);
  discovery_ = std::move(other.discovery_);
  realtimeControl_ = std::move(other.realtimeControl_);
  authApi_ = std::move(other.authApi_);
  users_ = std::move(other.users_);
  portal_ = std::move(other.portal_);
  serverStatus_ = std::move(other.serverStatus_);
  chunks_ = std::move(other.chunks_);
  voxels_ = std::move(other.voxels_);
  actors_ = std::move(other.actors_);
  avatars_ = std::move(other.avatars_);
  state_ = std::move(other.state_);
  host_ = std::move(other.host_);
  teleport_ = std::move(other.teleport_);
  inputLog_ = std::move(other.inputLog_);
  teams_ = std::move(other.teams_);
  channels_ = std::move(other.channels_);
  grids_ = std::move(other.grids_);
  exec_ = std::move(other.exec_);
  playerWallet_ = std::move(other.playerWallet_);
  marketplace_ = std::move(other.marketplace_);
  gameApps_ = std::move(other.gameApps_);
#ifndef CROWDY_NO_EXCEPTIONS
  crowdyStudio_ = std::move(other.crowdyStudio_);
  crowdyStudioGitHub_ = std::move(other.crowdyStudioGitHub_);
#endif
  platform_ = std::move(other.platform_);
  crowdyStudioAgent_ = std::move(other.crowdyStudioAgent_);
  admin_ = std::move(other.admin_);
  replication_ = std::move(other.replication_);
  installSelfHandlers();
  return *this;
}

domains::ModerationAPI& CrowdyClient::moderation() { return admin_->moderation(); }

domains::FleetSessionsAPI& CrowdyClient::fleetSessions() { return admin_->fleetSessions(); }

replication::ReplicationClient& CrowdyClient::replication() {
  if (!replication_) {
    // Through self_, never `this`: the provider lives in the replication client and its
    // connections, which a move of this CrowdyClient carries along and which a caller's
    // shared_ptr<Connection> can keep past the client. Until 0.96.0 the callback captured
    // `this`, so a reassignment after a move called into the moved-from client.
    auto provider = std::make_shared<ClientSessionProvider>(
        *serverStatus_, *portal_, core::defaultLogger(),
        [self = self_] {
          CrowdyClient* client = self->load(std::memory_order_acquire);
          return client != nullptr && client->rediscoverEndpoint(client->activeAppId());
        },
        [gql = gql_] { return gql->endpoint(); });
    replication_ = std::make_unique<replication::ReplicationClient>(
        std::move(provider), *crypto_);
  }
  return *replication_;
}

void CrowdyClient::ensureNonblockingAsyncTransport() {
  if (config_.asyncTransport || fallbackAsyncTransport_) return;
  fallbackAsyncTransport_ =
      graphql::makeThreadedAsyncTransport(transport_);
  gql_->setAsyncTransport(fallbackAsyncTransport_);
}

#ifndef CROWDY_NO_EXCEPTIONS
std::unique_ptr<studio::CrowdyStudioIntegration>
CrowdyClient::createCrowdyStudioIntegration(
    studio::CrowdyStudioIntegrationOptions options) {
  if (!options.crypto) {
    if (config_.crypto) {
      throw std::invalid_argument(
          "createCrowdyStudioIntegration requires options.crypto to own "
          "an externally injected crypto provider");
    }
    options.crypto = std::shared_ptr<const core::ICrypto>(
        crypto_, [](const core::ICrypto*) {});
  }

  auto projectApi =
      std::make_shared<domains::CrowdyStudioAPI>(gql_);
  auto exec =
      std::make_shared<domains::ExecAPI>(gql_, webSocketTransport_);
  auto runtime =
      std::make_shared<studio::CrowdyStudioModRuntime>(
          exec, options.clientRuntime,
          [dispatcher = dispatcher_] {
            if (dispatcher) dispatcher->drain();
          });
  if (options.observePlayerWallet && !options.walletProvider) {
    auto playerWallet =
        std::make_shared<domains::PlayerWalletAPI>(gql_);
    options.walletProvider =
        std::make_shared<studio::CrowdyStudioPlayerWalletProvider>(
            std::move(playerWallet));
  }

  const auto fallbackPoll = std::move(options.platformPoll);
  options.platformPoll =
      [dispatcher = dispatcher_, fallbackPoll]() mutable {
        std::size_t delivered = dispatcher ? dispatcher->drain() : 0;
        if (fallbackPoll) delivered += fallbackPoll();
        return delivered;
      };

  return studio::CrowdyStudioIntegration::create(
      std::move(options), std::move(projectApi), std::move(runtime));
}

std::unique_ptr<studio::CrowdyStudioModRunner>
CrowdyClient::createCrowdyStudioModRunner() {
  return std::make_unique<studio::CrowdyStudioModRunner>(
      std::make_shared<domains::ExecAPI>(gql_, webSocketTransport_),
      std::make_shared<domains::CrowdyStudioAPI>(gql_),
      std::make_shared<domains::CrowdyStudioAgentAPI>(gql_, dispatcher_),
      dispatcher_);
}

std::unique_ptr<studio::CrowdyStudioModRunner>
CrowdyClient::createCrowdyStudioModRunner(std::string appToken) {
  if (appToken.empty()) {
    throw std::invalid_argument("createCrowdyStudioModRunner(appToken) needs an app token");
  }
  auto auth = std::make_shared<graphql::AuthState>();
  auth->setToken(appToken);
  auto gql = std::make_shared<graphql::GraphQLClient>(
      graphql::GraphQLClientConfig{gql_->endpoint(), config_.timeoutMs, config_.maxResponseBytes,
                                   config_.connectTimeoutMs},
      transport_, auth);
  gql->setDispatcher(dispatcher_);
  if (config_.asyncTransport) {
    gql->setAsyncTransport(config_.asyncTransport);
  } else if (fallbackAsyncTransport_) {
    gql->setAsyncTransport(fallbackAsyncTransport_);
  }
  // Weak, since the client owns its handler; and never `this`, which a move of
  // this CrowdyClient would leave dangling.
  //
  // The runner's GraphQL client is its own, so CrowdyClient::moveEndpoints cannot move it.
  // It asks the same function that asks (graphql::whyNotMove), about the address for
  // requests and about the socket's when the answer names one, and refuses the whole move
  // when either fails: the answer is one server's word, and half of it is not followed
  // while the other half is refused.
  gql->setWrongDatacenterHandler(
      [weak = std::weak_ptr<graphql::GraphQLClient>(gql), path = config_.graphqlEndpoint,
       said = std::make_shared<std::pair<std::mutex, std::string>>()](
          const graphql::DatacenterMove& move) {
        auto client = weak.lock();
        if (!client || move.applicationApiUrl.empty()) return false;
        const std::string current = client->endpoint();
        if (const auto refused =
                graphql::whyNotMove(current, move.applicationApiUrl, move.applicationApiWsUrl)) {
          const std::string& address =
              refused->webSocket ? move.applicationApiWsUrl : move.applicationApiUrl;
          const std::string key = named(address) + " " + refused->why;
          std::lock_guard lock(said->first);
          if (said->second != key) {
            said->second = key;
            core::defaultLogger().log(
                core::LogLevel::Warn,
                std::string("a Studio mod runner was told to use the ") +
                    (refused->webSocket ? "WebSocket address " : "address ") + named(address) +
                    " and did not follow it: " + refused->why + "; staying on " + named(current));
          }
          return false;
        }
        return client->setEndpoint(resolveGraphqlEndpoint(move.applicationApiUrl, path));
      });
  return std::make_unique<studio::CrowdyStudioModRunner>(
      std::make_shared<domains::ExecAPI>(gql, webSocketTransport_),
      std::make_shared<domains::CrowdyStudioAPI>(gql),
      std::make_shared<domains::CrowdyStudioAgentAPI>(gql, dispatcher_), dispatcher_,
      std::move(auth));
}
#endif

std::string CrowdyClient::studioOrigin() const {
  return studioOriginFor(gql_->origin()).value_or(std::string());
}

GameplayTokenRefreshResult CrowdyClient::refreshGameplayToken() {
  auto preparation = prepareGameplayRefresh(
      replication_ ? replication_->activeConnection() : nullptr);
  preparation.oldToken = auth_->token();
  if (!preparation.ready) return preparation.result;

  domains::AppTokenResponse token;
#ifndef CROWDY_NO_EXCEPTIONS
  try {
#endif
    // Defer storage until the native token has been validated and the old
    // connection is quiescent.
    token = portal_->refresh(false);
#ifndef CROWDY_NO_EXCEPTIONS
  } catch (const std::exception& error) {
    setRefreshException(preparation.result,
                        GameplayTokenRefreshStage::Refresh, error);
    return preparation.result;
  }
#else
  if (token.token.empty()) {
    preparation.result.stage = GameplayTokenRefreshStage::Refresh;
    preparation.result.status = Errc::Rejected;
    preparation.result.errorCode = errcName(Errc::Rejected);
    preparation.result.errorMessage = "gameplay token refresh failed";
    return preparation.result;
  }
#endif
  return installGameplayRefresh(
      std::move(preparation), auth_, std::move(token),
      [this](const domains::AppTokenResponse& answer) {
        if (config_.followRefreshAddress) (void)followRefreshAddress(answer);
      });
}

void CrowdyClient::refreshGameplayTokenAsync(
    GameplayTokenRefreshCallback cb) {
  auto preparation = prepareGameplayRefresh(
      replication_ ? replication_->activeConnection() : nullptr);
  preparation.oldToken = auth_->token();
  if (!preparation.ready) {
    dispatcher_->post(
        [cb = std::move(cb), result = std::move(preparation.result)]() mutable {
          cb(std::move(result));
        });
    return;
  }

  auto sharedPreparation =
      std::make_shared<GameplayRefreshPreparation>(std::move(preparation));
  auto sharedCallback =
      std::make_shared<GameplayTokenRefreshCallback>(std::move(cb));
#ifndef CROWDY_NO_EXCEPTIONS
  try {
#endif
    // Through self_, as the callback holds nothing of this client that a move would
    // leave behind.
    auto onRefresh = [auth = auth_, self = self_, sharedPreparation,
                      sharedCallback](graphql::GraphQLOutcome outcome,
                                      domains::AppTokenResponse token) mutable {
      if (!outcome.ok()) {
        setRefreshOutcome(sharedPreparation->result, outcome);
        (*sharedCallback)(std::move(sharedPreparation->result));
        return;
      }
      (*sharedCallback)(installGameplayRefresh(
          std::move(*sharedPreparation), auth, std::move(token),
          [self](const domains::AppTokenResponse& answer) {
            CrowdyClient* client = self->load(std::memory_order_acquire);
            if (client && client->config_.followRefreshAddress) {
              (void)client->followRefreshAddress(answer);
            }
          }));
    };
    const auto& current = sharedPreparation->snapshot.endpoint;
    if (!current.ip4.empty() && current.clientPort > 0) {
      portal_->refreshAsync(current.ip4, current.clientPort, std::move(onRefresh),
                            false);
    } else {
      portal_->refreshAsync(std::move(onRefresh), false);
    }
#ifndef CROWDY_NO_EXCEPTIONS
  } catch (const std::exception& error) {
    setRefreshException(sharedPreparation->result,
                        GameplayTokenRefreshStage::Refresh, error);
    dispatcher_->post(
        [sharedCallback,
         result = std::move(sharedPreparation->result)]() mutable {
          (*sharedCallback)(std::move(result));
        });
  }
#endif
}

void CrowdyClient::poll() {
  if (dispatcher_) dispatcher_->drain();
}

void CrowdyClient::close() {
  if (dispatcher_) dispatcher_->close();
  if (gql_) gql_->close();
  replication_.reset();
  if (subscriptions_) subscriptions_->close();
}

}  // namespace crowdy
