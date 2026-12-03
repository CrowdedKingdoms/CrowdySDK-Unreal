#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crowdy/core/clock.hpp"
#include "crowdy/domains/domain_base.hpp"
#include "crowdy/domains/types.hpp"
#include "crowdy/generated/operations.hpp"
#include "crowdy/replication/fleet_session.hpp"

/// client.admin().fleetSessions(): the Application API's part of a fleet session
/// (Application API v2.89.0; list() and an admin's close() need v2.95.0), for an
/// organization's own game servers.
///
/// A fleet session is one realtime session a game server opens for itself, in which it
/// carries the players who are on it (crowdy/replication/fleet_session.hpp). These calls
/// open it, keep it, end it and list the open ones. A game server calls them with the
/// organization's ORG TOKEN (`cko_...`, scope `fleet:session`) as the client's bearer, from
/// the server and never from a browser or a player's device: build a client for the server
/// and give it the org token with CrowdyClient::setToken. Leave that client's
/// ClientConfig::tokenStore unset, so the org token is kept only where the server keeps its
/// secrets. The fleet token an answer carries signs the realtime session; it is not a
/// bearer for this API. open() and refresh() take an org token and nothing else.
///
/// **The org token that opened a session is the one that keeps it, and the one a game
/// server ends it with.** Another org token of the same organization gets NOT_FOUND from
/// refresh() and `false` from close(). Revoking an org token ends every session it opened
/// and closes the hub connections it opened. A session that is neither refreshed nor closed
/// ends at its `expiresAt`, 24 hours after it was opened or last refreshed.
///
/// **An admin of the organization lists its sessions and ends any of them** (0.96.0,
/// Application API v2.95.0). list() and close() also take the session of an organization
/// admin who holds `manage_players`: with that as the client's bearer, close() ends any
/// session of the organization in the app, whichever org token opened it. A game server
/// that is killed leaves its session open, and it counts toward the organization's sessions
/// until it expires. list() shows it, and an admin's close() ends it.
/// admin().managedPlayers().settings() reports how many sessions are open
/// (`fleetSessionsOpen`) beside how many the organization may hold (`maxFleetSessions`).
///
/// Refusals (GraphQL `extensions.code`, readers in crowdy/graphql/errors.hpp): the throwing
/// calls raise graphql::CrowdyGraphQLError with them and the async calls deliver them in the
/// outcome's `errors`.
///
/// | Code | Means | Reader |
/// |---|---|---|
/// | `ORG_TOKEN_REQUIRED` | the bearer is not an org token | `orgTokenRequiredOf` |
/// | `ORG_TOKEN_NOT_ALLOWED` | the request came from a browser (it carried an `Origin` header) | `errorWithCode` |
/// | `FLEET_SESSION_LIMIT` | open: the organization holds as many sessions as it may (settings() reports `maxFleetSessions` and `fleetSessionsOpen`) | `fleetSessionLimitOf` |
/// | `NOT_FOUND` | refresh: the session expired, was closed, or was opened with another org token | `fleetSessionNotFoundOf` |
/// | `PLATFORM_BUSY` | the platform is shedding load; wait `retryAfterMs` and call again | `platformBusyOf` |
/// | `ORG_LEGAL_ACCEPTANCE_REQUIRED` | an admin has not accepted the current Org-Managed Players Addendum | `orgLegalAcceptanceRequiredOf` |
/// | `FORBIDDEN` | fleet sessions are not switched on for the organization, or the org token lacks the `fleet:session` scope; list and close with an admin's session: the user does not hold `manage_players` in the organization | `errorWithCode` |
/// | `SCOPE_MISSING` | the app is not in the org token's app list; list: the org token belongs to another organization | `errorWithCode` |
/// | `FEATURE_DISABLED` | the tier does not serve org-managed players | `errorWithCode` |
///
/// The four documents are generated from operations/fleetSessions/FleetSessions.graphql
/// (crowdy/generated/operations.hpp, namespace gen::fleetSessions): three since 0.94.1,
/// and kFleetSessionsDocument since 0.96.1 (0.96.0 wrote it out here while the published
/// schema did not carry `fleetSessions`). The constants below are those, under the names
/// 0.94.0 and 0.96.0 gave them.
namespace crowdy::domains {

class FleetSessionsAPI : public DomainBase {
 public:
  using DomainBase::DomainBase;

  using Callback = std::function<void(graphql::GraphQLOutcome, FleetSessionResponse)>;
  using CloseCallback = std::function<void(graphql::GraphQLOutcome, bool closed)>;
  using ListCallback =
      std::function<void(graphql::GraphQLOutcome, std::vector<FleetSessionListing>)>;

  static constexpr std::string_view kOpenFleetSessionDocument =
      gen::fleetSessions::kOpenFleetSessionIsolatedDocument;
  static constexpr std::string_view kRefreshFleetSessionDocument =
      gen::fleetSessions::kRefreshFleetSessionIsolatedDocument;
  static constexpr std::string_view kCloseFleetSessionDocument =
      gen::fleetSessions::kCloseFleetSessionIsolatedDocument;
  static constexpr std::string_view kFleetSessionsDocument =
      gen::fleetSessions::kFleetSessionsIsolatedDocument;

  /// Open a fleet session in one of the organization's apps (`openFleetSession`), when the
  /// game server starts. The answer is the session's token and gameTokenId, when it expires
  /// (24 hours), how many players it may carry at once and the realtime server to connect
  /// to: fleetConfigOf() turns it into the wire class's configuration. Open one session for
  /// each game server.
  FleetSessionResponse open(std::string_view appId) const {
    return FleetSessionResponse::fromJson(execUnwrap(kOpenFleetSessionDocument, openVars(appId)));
  }
  void openAsync(std::string_view appId, Callback cb) const {
    execUnwrapAsync(kOpenFleetSessionDocument, openVars(appId), {}, parsed(std::move(cb)));
  }

  /// Keep a fleet session (`refreshFleetSession`): the same token and gameTokenId, its expiry
  /// moved to 24 hours from now. This form names no server, so the answer's `server` is a
  /// new one to connect to: use it after a realtime server told the session to move
  /// (replication::FleetSession::moveOrdered()). With the org token that opened the session.
  FleetSessionResponse refresh(std::string_view appId, std::string_view gameTokenId) const {
    return FleetSessionResponse::fromJson(
        execUnwrap(kRefreshFleetSessionDocument, sessionVars(appId, gameTokenId)));
  }
  void refreshAsync(std::string_view appId, std::string_view gameTokenId, Callback cb) const {
    execUnwrapAsync(kRefreshFleetSessionDocument, sessionVars(appId, gameTokenId), {},
                    parsed(std::move(cb)));
  }

  /// The same, naming the realtime server the session is connected to by the one address it
  /// connected to (0.95.0): `currentServer.ip4` or `currentServer.ip6`, and the `clientPort`.
  /// replication::fleetCurrentServer(server) makes one from a session answer's server. The
  /// session stays there while that server still serves the app; otherwise the answer's
  /// `server` is another one to connect to. Naming an `ip6` needs Application API v2.90.0.
  /// A `currentServer` with both addresses or neither is refused before any request
  /// (Errc::InvalidArgument; blocking, a graphql::CrowdyError with code "INVALID_ARGUMENT",
  /// or an empty answer in a CROWDY_NO_EXCEPTIONS build), as the API would refuse it.
  FleetSessionResponse refresh(std::string_view appId, std::string_view gameTokenId,
                               const replication::FleetCurrentServer& currentServer) const {
    if (!namesOneAddress(currentServer)) {
#ifndef CROWDY_NO_EXCEPTIONS
      throw graphql::CrowdyError("INVALID_ARGUMENT", kCurrentServerRefusal);
#else
      return {};
#endif
    }
    return FleetSessionResponse::fromJson(execUnwrap(
        kRefreshFleetSessionDocument, sessionVars(appId, gameTokenId, currentServer)));
  }
  void refreshAsync(std::string_view appId, std::string_view gameTokenId,
                    const replication::FleetCurrentServer& currentServer, Callback cb) const {
    if (!namesOneAddress(currentServer)) {
      graphql::GraphQLOutcome out;
      out.status = Errc::InvalidArgument;
      out.kind = graphql::GraphQLErrorKind::Protocol;
      out.errorMessage = kCurrentServerRefusal;
      deliverAsync(std::move(out), parsed(std::move(cb)));
      return;
    }
    execUnwrapAsync(kRefreshFleetSessionDocument,
                    sessionVars(appId, gameTokenId, currentServer), {}, parsed(std::move(cb)));
  }
  /// Refusal text of a refresh whose `currentServer` does not name exactly one address.
  static constexpr const char* kCurrentServerRefusal =
      "refresh: currentServer names an ip4 or an ip6, exactly one of them, and a clientPort";

  /// The same, by the server's `ip4` (the form 0.94.0 had; an `ip6` needs the form above).
  FleetSessionResponse refresh(std::string_view appId, std::string_view gameTokenId,
                               std::string_view currentIp4, int currentClientPort) const {
    return FleetSessionResponse::fromJson(execUnwrap(
        kRefreshFleetSessionDocument,
        sessionVars(appId, gameTokenId, currentIp4, currentClientPort)));
  }
  void refreshAsync(std::string_view appId, std::string_view gameTokenId,
                    std::string_view currentIp4, int currentClientPort, Callback cb) const {
    execUnwrapAsync(kRefreshFleetSessionDocument,
                    sessionVars(appId, gameTokenId, currentIp4, currentClientPort), {},
                    parsed(std::move(cb)));
  }

  /// Refresh the session a replication::FleetSession holds: its app, its gameTokenId and the
  /// server it is on, named by the address the session connected to (its `ip4`, or its
  /// `ip6` when it connected over IPv6; 0.95.0), which is left out when the session was
  /// told to move. It sends replication::FleetSession::refreshInput(). Pass the answer to
  /// applyFleetRefresh().
  FleetSessionResponse refresh(const replication::FleetSession& session) const {
    return FleetSessionResponse::fromJson(
        execUnwrap(kRefreshFleetSessionDocument, sessionVars(session)));
  }
  void refreshAsync(const replication::FleetSession& session, Callback cb) const {
    execUnwrapAsync(kRefreshFleetSessionDocument, sessionVars(session), {},
                    parsed(std::move(cb)));
  }

  /// End a fleet session now (`closeFleetSession`): the realtime servers release the players
  /// it carries, and it no longer counts toward the organization's sessions. True when a
  /// session was ended; false when there was none by that id. Two callers:
  ///
  /// - A game server, when it stops, with the org token that opened the session. It ends its
  ///   own session; for a session another org token opened the answer is false.
  /// - An admin of the organization (Application API v2.95.0), with a session that holds
  ///   `manage_players` as the client's bearer. It ends any session of the organization in
  ///   that app, whichever org token opened it: find the session a killed server left open
  ///   with list().
  bool close(std::string_view appId, std::string_view gameTokenId) const {
    return execUnwrap(kCloseFleetSessionDocument, sessionVars(appId, gameTokenId)).asBool();
  }
  void closeAsync(std::string_view appId, std::string_view gameTokenId, CloseCallback cb) const {
    execUnwrapAsync(kCloseFleetSessionDocument, sessionVars(appId, gameTokenId), {},
                    [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                      const bool closed = out.ok() && out.data.asBool();
                      cb(std::move(out), closed);
                    });
  }
  /// End the session a replication::FleetSession holds. Close the wire session too
  /// (replication::FleetSession::close()).
  bool close(const replication::FleetSession& session) const {
    return close(std::to_string(session.appId()), std::to_string(session.token().gameTokenId));
  }
  void closeAsync(const replication::FleetSession& session, CloseCallback cb) const {
    closeAsync(std::to_string(session.appId()), std::to_string(session.token().gameTokenId),
               std::move(cb));
  }

  /// The organization's open fleet sessions (`fleetSessions`; 0.96.0, Application API
  /// v2.95.0), oldest first within an app: each with its gameTokenId, its app, the id of the
  /// org token that opened it, maxPlayers, and when it was opened, last refreshed and when
  /// it expires. No answer carries a session's token. `appId` empty lists every app of the
  /// organization.
  ///
  /// Use it to find the sessions that stopped servers left open: a session whose
  /// refreshedAt is older than your servers' refresh interval belongs to a server that has
  /// gone, and close() ends it. The list does not say whether a server is connected to a
  /// session right now.
  ///
  /// Two callers: an org token with scope `fleet:session`, for its own organization (its app
  /// list, if it has one, limits what it sees), or an admin of the organization with a
  /// session that holds `manage_players`. Refused `SCOPE_MISSING` (the org token belongs to
  /// another organization, or the app is not in its app list) or `FORBIDDEN`.
  std::vector<FleetSessionListing> list(std::string_view orgId, std::string_view appId = {}) const {
    return listingsOf(execUnwrap(kFleetSessionsDocument, listVars(orgId, appId)));
  }
  void listAsync(std::string_view orgId, std::string_view appId, ListCallback cb) const {
    execUnwrapAsync(kFleetSessionsDocument, listVars(orgId, appId), {},
                    [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                      std::vector<FleetSessionListing> sessions;
                      if (out.ok()) sessions = listingsOf(out.data);
                      cb(std::move(out), std::move(sessions));
                    });
  }

 private:
  static graphql::JVal openVars(std::string_view appId) {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    return vars;
  }
  static graphql::JVal listVars(std::string_view orgId, std::string_view appId) {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    if (!appId.empty()) vars["appId"] = appId;
    return vars;
  }
  static std::vector<FleetSessionListing> listingsOf(const graphql::Json& answer) {
    std::vector<FleetSessionListing> sessions;
    if (!answer.isArray()) return sessions;
    answer.forEach([&](graphql::Json entry) { sessions.push_back(FleetSessionListing::fromJson(entry)); });
    return sessions;
  }
  static graphql::JVal sessionVars(std::string_view appId, std::string_view gameTokenId) {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    vars["input"]["gameTokenId"] = gameTokenId;
    return vars;
  }
  static graphql::JVal sessionVars(std::string_view appId, std::string_view gameTokenId,
                                   std::string_view currentIp4, int currentClientPort) {
    graphql::JVal vars = sessionVars(appId, gameTokenId);
    vars["input"]["currentServer"]["ip4"] = currentIp4;
    vars["input"]["currentServer"]["clientPort"] = currentClientPort;
    return vars;
  }
  static graphql::JVal sessionVars(std::string_view appId, std::string_view gameTokenId,
                                   const replication::FleetCurrentServer& current) {
    graphql::JVal vars = sessionVars(appId, gameTokenId);
    // Exactly one address: the API refuses both, and neither.
    if (!current.ip6.empty()) vars["input"]["currentServer"]["ip6"] = current.ip6;
    else vars["input"]["currentServer"]["ip4"] = current.ip4;
    vars["input"]["currentServer"]["clientPort"] = current.clientPort;
    return vars;
  }
  static bool namesOneAddress(const replication::FleetCurrentServer& current) {
    return current.ip4.empty() != current.ip6.empty() && current.clientPort > 0;
  }
  static graphql::JVal sessionVars(const replication::FleetSession& session) {
    const replication::FleetRefreshInput input = session.refreshInput();
    const std::string appId = std::to_string(input.appId);
    const std::string gameTokenId = std::to_string(input.gameTokenId);
    // A session told to move asks for a new server by naming none.
    if (!input.currentServer) return sessionVars(appId, gameTokenId);
    return sessionVars(appId, gameTokenId, *input.currentServer);
  }
  static graphql::GraphQLCallback parsed(Callback cb) {
    return [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
      FleetSessionResponse answer;
      if (out.ok()) answer = FleetSessionResponse::fromJson(out.data);
      cb(std::move(out), answer);
    };
  }
};

/// The fleet token of an answer as the wire class takes it: the token, its gameTokenId and
/// its expiry in epoch millis. An empty token when the answer is not a usable one (a token
/// that is not 64 characters, or a gameTokenId that is not a decimal int64), as a failed
/// call's default answer is.
inline replication::TokenInfo fleetTokenOf(const FleetSessionResponse& answer) {
  replication::TokenInfo info;
  const auto id = answer.gameTokenIdInt64();
  if (answer.token.size() != wire::kTokenOctets || !id) return info;
  info.token = answer.token;
  info.gameTokenId = *id;
  info.expiresAtEpochMs =
      answer.expiresAt.empty()
          ? 0
          : core::parseIso8601Millis(answer.expiresAt.data(), answer.expiresAt.size());
  return info;
}

/// The realtime server of an answer as the wire class takes it.
inline replication::Assignment fleetServerOf(const FleetSessionResponse& answer) {
  return replication::Assignment{answer.server.ip4, answer.server.ip6, answer.server.clientPort};
}

/// The configuration of a replication::FleetSession for a session `openFleetSession`
/// answered: `base` (your transport options, handlers of a move, carry timings) with the
/// app, the fleet token, the realtime server and `maxPlayers` taken from the answer, and
/// `carryBurst` raised to the answer's `maxPlayers`.
///
///   auto opened = client.admin().fleetSessions().open(appId);
///   replication::FleetSession fleet(fleetConfigOf(opened).value(), crypto);
///   fleet.open();
///
/// Errc::InvalidArgument for an answer without a usable token, app or server.
inline Result<replication::FleetConfig> fleetConfigOf(const FleetSessionResponse& opened,
                                                      replication::FleetConfig base = {}) {
  const replication::TokenInfo token = fleetTokenOf(opened);
  const auto appId = opened.appIdInt64();
  const replication::Assignment server = fleetServerOf(opened);
  if (token.token.empty() || !appId || (server.ip4.empty() && server.ip6.empty()) ||
      server.clientPort <= 0)
    return Errc::InvalidArgument;
  base.appId = *appId;
  base.token = token;
  base.server = server;
  // How many rows the session's table holds (replication::FleetSession::tableLimit()).
  base.maxPlayers = opened.maxPlayers;
  // The server lets a session send its `maxPlayers` + 32 carries at once, so one that moves
  // to another realtime server can carry all its players again without waiting on the rate.
  if (opened.maxPlayers > base.carryBurst) base.carryBurst = opened.maxPlayers;
  return base;
}

/// Give a live session the answer of `refreshFleetSession`: the new expiry, and the realtime
/// server. When the server is the one the session is on, its carries stand: the session
/// sends its CLIENT_CAPABILITIES again and no FLEET_CARRY. When it is another one, the
/// session reconnects there, sends its CLIENT_CAPABILITIES and carries every player again
/// (each is carried again only when its result arrives).
///
///   if (fleet.refreshDue())
///     applyFleetRefresh(fleet, client.admin().fleetSessions().refresh(fleet));
///
/// Errc::InvalidArgument, with nothing changed, for an answer that is not usable or is
/// another session's (a different app or gameTokenId): a refresh keeps the token and its id.
inline Status applyFleetRefresh(replication::FleetSession& session,
                                const FleetSessionResponse& refreshed) {
  const replication::TokenInfo token = fleetTokenOf(refreshed);
  if (token.token.empty() || refreshed.appIdInt64() != session.appId() ||
      token.gameTokenId != session.token().gameTokenId)
    return Errc::InvalidArgument;
  // An operator may have changed how many players the session may carry.
  if (refreshed.maxPlayers > 0) session.setMaxPlayers(refreshed.maxPlayers);
  return session.applyRefresh(token, fleetServerOf(refreshed));
}

}  // namespace crowdy::domains
