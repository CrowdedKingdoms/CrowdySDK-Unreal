#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crowdy/core/base64.hpp"
#include "crowdy/graphql/json.hpp"

/// Typed results for the hot game-client paths. Long-tail / studio-admin
/// results are returned as graphql::Json documents; every field the server
/// sends is reachable.
///
/// GraphQL BigInt scalars (ids, chunk coordinates) cross the wire as decimal
/// strings — mirrored here as std::string to avoid silent precision bugs,
/// with int64 accessors where useful.
namespace crowdy::domains {

/// Nullable GraphQL string that preserves null versus an explicitly empty
/// string while retaining the common std::string conveniences used by older
/// callers (`empty()` and implicit read-only string access).
class NullableString {
 public:
  NullableString() = default;
  NullableString(std::nullopt_t) {}
  NullableString(std::string value) : value_(std::move(value)) {}
  NullableString(const char* value)
      : value_(value ? std::optional<std::string>(value) : std::nullopt) {}

  static NullableString fromJson(const graphql::Json& value) {
    if (!value.ok() || value.isNull()) return {};
    return NullableString(value.asString());
  }

  bool has_value() const { return value_.has_value(); }
  bool isNull() const { return !value_; }
  bool empty() const { return !value_ || value_->empty(); }
  const std::string* get() const {
    return value_ ? &*value_ : nullptr;
  }
  const std::string& valueOrEmpty() const {
    static const std::string empty;
    return value_ ? *value_ : empty;
  }
  std::string value_or(std::string fallback) const {
    return value_.value_or(std::move(fallback));
  }

  operator const std::string&() const { return valueOrEmpty(); }

  friend bool operator==(const NullableString& lhs,
                         std::string_view rhs) {
    return lhs.valueOrEmpty() == rhs;
  }
  friend bool operator==(std::string_view lhs,
                         const NullableString& rhs) {
    return rhs == lhs;
  }

 private:
  std::optional<std::string> value_;
};

/// Chunk address used by GraphQL world APIs (BigInt strings on the wire).
struct ChunkRef {
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t z = 0;

  graphql::JVal toInput() const {
    graphql::JVal v;
    v["x"] = std::to_string(x);
    v["y"] = std::to_string(y);
    v["z"] = std::to_string(z);
    return v;
  }
};

/// An app's runtime gate (ck-api AppRuntimeGateInfo): `status` is "ACTIVE" when the
/// app runs; anything else ("GRACE", "DENIED", "SUSPENDED", or a later value) means it
/// is paused, and `reason` says why (null when the server gives none).
struct AppRuntimeGate {
  std::string status;
  NullableString reason;

  static AppRuntimeGate fromJson(const graphql::Json& j) {
    AppRuntimeGate g;
    g.status = j["status"].asString();
    g.reason = NullableString::fromJson(j["reason"]);
    return g;
  }
};

/// Whether a runtime gate (AppTokenResponse::runtimeGate, gameClientBootstrap's
/// `runtimeGate`) says the app is paused: any status but ACTIVE. No gate reads as not
/// paused.
inline bool isAppPaused(const std::optional<AppRuntimeGate>& gate) {
  return gate.has_value() && gate->status != "ACTIVE";
}

namespace detail {

/// The longest pass a hub server reads (ExecConnection::vouch refuses a longer one).
inline constexpr std::size_t kPassMaxBytes = 2048;

/// A pass as an answer carried it, or absent. A pass is a string of 1 to kPassMaxBytes
/// bytes: null, a missing field, a value of another type, an empty string and a longer one
/// are all "no pass", so `has_value()` never says there is a pass that cannot be shown.
inline NullableString passOrAbsent(const graphql::Json& value) {
  if (!value.ok() || !value.isString()) return {};
  std::string pass = value.asString();
  if (pass.empty() || pass.size() > kPassMaxBytes) return {};
  return NullableString(std::move(pass));
}

}  // namespace detail

/// Result of portal.mintAppToken / exchangeCode / refresh.
struct AppTokenResponse {
  std::string token;        ///< 64-char app-scoped token (also the UDP HMAC key)
  std::string gameTokenId;  ///< decimal String scalar; never silently narrowed
  /// The user the token signs in (decimal string): the id users().me() returns as `userId`
  /// (0.95.0, Application API v2.90.0). A game server that signs a player in reads the
  /// player here and makes no `me` call. Every call that answers an app token selects it,
  /// so those calls need Application API v2.90.0: an earlier API refuses the selection.
  /// (Since 0.97.1 they also select `playerPass`, below, which needs v2.96.0.)
  std::string userId;
  std::string appId;
  std::string expiresAt;    ///< ISO-8601; empty when non-expiring
  NullableString applicationApiUrl;    ///< null when no route has been assigned
  NullableString applicationApiWsUrl;
  NullableString gameApiUrl;    ///< Deprecated: use applicationApiUrl (the Game API is now the Application API); removed on January 1, 2027.
  NullableString gameApiWsUrl;  ///< Deprecated: use applicationApiWsUrl (the Game API is now the Application API); removed on January 1, 2027.
  /// The SHARED origin (multivalue DNS over every datacenter's balancer), which
  /// is why it survives the loss of the single instance applicationApiUrl names. Feed
  /// it to ClientConfig::discoveryUrl so a dead endpoint can be re-discovered
  /// rather than retried. Null only when the server has no public URL.
  NullableString discoveryUrl;
  NullableString launchUrl;
  /// The app's runtime gate when the token was minted (ck-api v2.39.0+). A paused app
  /// still mints, so check isAppPaused(runtimeGate) before entering the world; the
  /// replication server refuses a paused app's sends with ErrorCode::AppPaused (33).
  std::optional<AppRuntimeGate> runtimeGate;
  /// Set only by `refreshAppToken(currentServer)`: the replication server the NEW
  /// token was just authorized on -- the one the client is already connected to.
  /// Empty ip4 / 0 port when the server did not (or could not) authorize there,
  /// in which case the client must re-assign with serverWithLeastClients.
  std::string authorizedServerIp4;
  int authorizedServerClientPort = 0;
  bool hasAuthorizedServer() const {
    return !authorizedServerIp4.empty() && authorizedServerClientPort > 0;
  }
  /// The player pass that came with the token (`playerPass`, Application API v2.96.0): see
  /// PlayerPass. An organization's game server shows it on its hub connection
  /// (ExecConnection::vouch). It expires when the token does, and each refresh answers a
  /// new one. Null when hubs are not set up on the tier.
  ///
  /// Every call of this SDK that answers an app token selects it since 0.97.1
  /// (mintAppToken, exchangeCode and completeEntry, refresh, exchangeManagedPlayerAssertion,
  /// signInWithMinecraft), so THOSE CALLS NEED APPLICATION API v2.96.0 FROM 0.97.1 ON: an
  /// earlier Application API refuses the selection. In 0.97.0 they did not select it and
  /// this was null. Keep it on your servers, and do not log it.
  NullableString playerPass;

  /// Checked migration helper for the native UDP int64 wire tail.
  std::optional<std::int64_t> gameTokenIdInt64() const {
    return graphql::parseBigInt(gameTokenId);
  }
  /// The user id as an int64 (what ExecConnection::callAs and FleetCarryResult::userId
  /// carry); nullopt when it is not a decimal int64.
  std::optional<std::int64_t> userIdInt64() const { return graphql::parseBigInt(userId); }
  /// The user id as ExecConnection::callAs and vouch take it (0.98.0): nullopt when it is
  /// not a decimal int64, or is negative.
  std::optional<std::uint64_t> userIdUint64() const {
    const auto id = graphql::parseBigInt(userId);
    if (!id || *id < 0) return std::nullopt;
    return static_cast<std::uint64_t>(*id);
  }

  static AppTokenResponse fromJson(const graphql::Json& j) {
    AppTokenResponse r;
    r.token = j["token"].asString();
    r.gameTokenId = j["gameTokenId"].asBigIntString();
    r.userId = j["userId"].asBigIntString();
    r.appId = j["appId"].asString();
    r.expiresAt = j["expiresAt"].asString();
    // Selected as applicationApi*; an Application API older than v2.85.0 answers gameApi* only.
    r.applicationApiUrl = NullableString::fromJson(
        j["applicationApiUrl"].isString() ? j["applicationApiUrl"] : j["gameApiUrl"]);
    r.applicationApiWsUrl = NullableString::fromJson(
        j["applicationApiWsUrl"].isString() ? j["applicationApiWsUrl"] : j["gameApiWsUrl"]);
    r.gameApiUrl = r.applicationApiUrl;
    r.gameApiWsUrl = r.applicationApiWsUrl;
    r.discoveryUrl = NullableString::fromJson(j["discoveryUrl"]);
    r.launchUrl = NullableString::fromJson(j["launchUrl"]);
    if (j["runtimeGate"].isObject()) r.runtimeGate = AppRuntimeGate::fromJson(j["runtimeGate"]);
    const auto& srv = j["authorizedServer"];
    if (srv.isObject()) {
      r.authorizedServerIp4 = srv["ip4"].asString();
      r.authorizedServerClientPort = static_cast<int>(srv["clientPort"].asInt64());
    }
    r.playerPass = detail::passOrAbsent(j["playerPass"]);
    return r;
  }
};

/// A player pass and when it expires, as PortalAPI::playerPass answers it (`playerPass`,
/// 0.97.0, Application API v2.96.0; cks-minecraft-mod MC-35).
///
/// A pass is a signed statement from Crowded Kingdoms that a player is signed in to an app.
/// An organization's game server shows it on its hub connection (ExecConnection::vouch),
/// and an app that requires a pass (ExecAPI::setCallAsPolicy) then accepts the hub calls
/// the server makes for that player. It signs nobody in and opens no connection. Keep it on
/// your servers, and do not log it.
struct PlayerPass {
  /// The pass, to hand to ExecConnection::vouch as it is.
  std::string pass;
  /// ISO-8601: when the pass expires, which is when the app token it was asked with does
  /// (30 minutes at most). After a refresh, ask again with the new token.
  std::string expiresAt;

  static PlayerPass fromJson(const graphql::Json& j) {
    PlayerPass r;
    r.pass = detail::passOrAbsent(j["pass"]).valueOrEmpty();
    if (j["expiresAt"].isString()) r.expiresAt = j["expiresAt"].asString();
    return r;
  }
};

/// Result of the passwordless sign-in mutations.
struct AuthResponse {
  std::string token;  ///< identity SESSION token, not a gameplay token
  std::string gameTokenId;
  std::string userId;
  NullableString email;
  NullableString gamertag;

  static AuthResponse fromJson(const graphql::Json& j) {
    AuthResponse r;
    r.token = j["token"].asString();
    r.gameTokenId = j["gameTokenId"].asString();
    r.userId = j["user"]["userId"].asBigIntString(
        j["user"]["userId"].asStringView());
    r.email = NullableString::fromJson(j["user"]["email"]);
    r.gamertag = NullableString::fromJson(j["user"]["gamertag"]);
    return r;
  }
};

/// A document players (or developers) accept: playerLegalDocuments, appRequiredDocuments,
/// developerLegalDocuments. `appId` is set for an app's own document and null for the
/// platform's. Show the title and link, then record the player's acceptance of exactly these
/// versions (AuthAPI::recordPlayerConsents, PortalAPI::signInWithMinecraft).
struct LegalDocument {
  std::string documentId;
  std::string version;
  std::string title;
  std::string url;
  NullableString appId;

  static LegalDocument fromJson(const graphql::Json& j) {
    LegalDocument d;
    d.documentId = j["documentId"].asString();
    d.version = j["version"].asString();
    d.title = j["title"].asString();
    d.url = j["url"].asString();
    if (j["appId"].ok() && !j["appId"].isNull()) d.appId = j["appId"].asBigIntString();
    return d;
  }

  static std::vector<LegalDocument> listFromJson(const graphql::Json& j) {
    std::vector<LegalDocument> out;
    j.forEach([&](graphql::Json d) { out.push_back(fromJson(d)); });
    return out;
  }
};

/// A country, or a region of one, that Crowded Kingdoms lists (territoryPolicies): `status`
/// "blocked" refuses its players with TERRITORY_NOT_SUPPORTED, and `minAge` raises the
/// youngest age admitted there. A country not listed is open at the platform's minimum. A
/// country with a region listed is checked by region (ck-api v2.61.0): a connection from it
/// whose region cannot be told is refused, and so is an organization's player there sent
/// without a region.
struct TerritoryPolicy {
  std::string countryCode;    ///< ISO 3166-1 alpha-2
  NullableString regionCode;  ///< ISO 3166-2 (such as UA-43); null on the country's own row
  std::string status;         ///< "open" or "blocked"
  int minAge = 13;

  bool blocked() const { return status == "blocked"; }

  static TerritoryPolicy fromJson(const graphql::Json& j) {
    TerritoryPolicy p;
    p.countryCode = j["countryCode"].asString();
    p.regionCode = NullableString::fromJson(j["regionCode"]);
    p.status = j["status"].asString();
    p.minAge = static_cast<int>(j["minAge"].asInt64(13));
    return p;
  }
};

/// A one-time server id for PortalAPI::signInWithMinecraft (minecraftChallenge): 40 hex
/// characters, good once, for one app, for two minutes.
struct MinecraftChallenge {
  std::string serverId;
  std::string expiresAt;  ///< ISO-8601

  static MinecraftChallenge fromJson(const graphql::Json& j) {
    MinecraftChallenge c;
    c.serverId = j["serverId"].asString();
    c.expiresAt = j["expiresAt"].asString();
    return c;
  }
};

/// What an app's safety log records now (App.recording, ck-api v2.60.0): `enabled` (the log is
/// on: text chat and direct messages are recorded), `voice` (voice and channel audio) and
/// `video` (webcam video). While `voice` or `video` is true, show players a notice before they
/// first speak or appear on camera, and an indicator while it stays true.
struct AppRecording {
  bool enabled = false;
  bool voice = false;
  bool video = false;

  static AppRecording fromJson(const graphql::Json& j) {
    AppRecording r;
    r.enabled = j["enabled"].asBool();
    r.voice = j["voice"].asBool();
    r.video = j["video"].asBool();
    return r;
  }
};

/// The account after AuthAPI::recordPlayerAge. `ageBracket` is one of "unknown", "under_13",
/// "13_15", "16_17" and "18_plus"; use it for the game's logic, never as text a player reads.
struct PlayerAge {
  std::string userId;
  NullableString ageBracket;
  /// The declared country (ISO 3166-1 alpha-2).
  NullableString country;

  static PlayerAge fromJson(const graphql::Json& j) {
    PlayerAge a;
    a.userId = j["userId"].asBigIntString();
    a.ageBracket = NullableString::fromJson(j["ageBracket"]);
    a.country = NullableString::fromJson(j["country"]);
    return a;
  }
};

/// Result of serverStatus.serverWithLeastClients — the Buddy-server
/// assignment for native UDP (calling it also installs the UDP session
/// server-side).
struct ServerAssignment {
  std::string serverId;
  std::string ip4;
  std::string ip6;
  int clientPort = 0;
  std::string status;
  std::int64_t clients = 0;

  static ServerAssignment fromJson(const graphql::Json& j) {
    ServerAssignment a;
    a.serverId = j["serverId"].asString(j["id"].asString());
    a.ip4 = j["ip4"].asString();
    a.ip6 = j["ip6"].asString();
    a.clientPort = static_cast<int>(j["clientPort"].asInt64());
    a.status = j["status"].asString();
    a.clients = j["clients"].asInt64();
    return a;
  }
};

/// A fleet session as the Application API answers it (`openFleetSession` and
/// `refreshFleetSession`, Application API v2.89.0): one realtime session an organization's
/// game server opens for itself, in which it carries the players who are on it. For an
/// organization's own servers; the token never goes to a player's device.
struct FleetSessionResponse {
  /// 64 characters: the key the realtime session and its carries are signed with. It is not
  /// a bearer for the Application API, which takes the organization's org token.
  std::string token;
  /// The token's id (decimal string): what the session's own realtime messages carry, and
  /// what refresh and close name the session by.
  std::string gameTokenId;
  std::string appId;
  /// ISO-8601: 24 hours after the session was opened or last refreshed. It ends then unless
  /// it is refreshed first.
  std::string expiresAt;
  /// How many players the session may carry at once (256 unless an operator set another for
  /// the organization, 1 to 1,024). A carry past it is refused.
  int maxPlayers = 0;
  /// The realtime server to connect the session to. The token is authorized there only.
  ServerAssignment server;

  /// The ids as the native UDP tail carries them; nullopt when one is not a decimal int64.
  std::optional<std::int64_t> gameTokenIdInt64() const { return graphql::parseBigInt(gameTokenId); }
  std::optional<std::int64_t> appIdInt64() const { return graphql::parseBigInt(appId); }

  static FleetSessionResponse fromJson(const graphql::Json& j) {
    FleetSessionResponse r;
    r.token = j["token"].asString();
    r.gameTokenId = j["gameTokenId"].asBigIntString();
    r.appId = j["appId"].asBigIntString();
    r.expiresAt = j["expiresAt"].asString();
    r.maxPlayers = static_cast<int>(j["maxPlayers"].asInt64());
    if (j["server"].isObject()) r.server = ServerAssignment::fromJson(j["server"]);
    return r;
  }
};

/// Where one ticket stands in the sign-in line (PortalAPI::signInQueue; 0.99.0, Application
/// API v2.99.0).
struct SignInQueuePlace {
  /// How many are ahead of this sign-in. 0 when its turn has come, and for an expired ticket.
  std::int64_t place = 0;
  /// The platform's estimate, now, of the wait until this sign-in's turn, in milliseconds.
  std::int64_t estimatedWaitMs = 0;
  /// The turn has come: try the sign-in now, with the ticket. A turn is kept for a short
  /// time, so try without delay.
  bool ready = false;
  /// The ticket is no longer good: it was used, its turn passed, the sign-in holds a newer
  /// ticket, or the string is no ticket. Sign in without it; a new one is handed out if
  /// there is still a wait.
  bool expired = false;
};

/// One player's entry in PlayerChanges (FleetSessionsAPI::playerChanges; 0.98.0,
/// Application API v2.97.0): when each thing a game server keeps about the player last
/// changed in the app. A time is empty until that thing first changes.
///
/// | Time | What changed | Read it again with |
/// |---|---|---|
/// | `groupsChangedAt` | The player's teams and channels: memberships, bans, roles, and the teams and channels themselves | `myTeams`, `myChannels` |
/// | `contactsChangedAt` | The player's contacts and blocks | `myContacts`, `myBlocks` |
/// | `commChangedAt` | The player's communication settings | `myCommSettings` |
/// | `appStateChangedAt` | The player's app state | `userAppState` |
///
/// FleetSessionsAPI::readPlayer sends those reads as one request. The times are the
/// database's clock: compare them with each other and with `since`, never with your own.
struct PlayerChange {
  /// The player's user id (decimal string): FleetCarryResult::userId.
  std::string userId;
  /// ISO-8601, or empty when the thing has not changed for the player in this app yet.
  std::string groupsChangedAt;
  std::string contactsChangedAt;
  std::string commChangedAt;
  std::string appStateChangedAt;

  static PlayerChange fromJson(const graphql::Json& j) {
    PlayerChange r;
    r.userId = j["userId"].asBigIntString();
    r.groupsChangedAt = j["groupsChangedAt"].asString();
    r.contactsChangedAt = j["contactsChangedAt"].asString();
    r.commChangedAt = j["commChangedAt"].asString();
    r.appStateChangedAt = j["appStateChangedAt"].asString();
    return r;
  }
};

/// What FleetSessionsAPI::playerChanges answers.
struct PlayerChanges {
  /// The time to pass as `since` in the next call (ISO-8601).
  std::string asOf;
  /// One entry for each player named that has a time to answer, in order of `userId`. A
  /// player who is missing is one to keep as you have them.
  std::vector<PlayerChange> players;

  static PlayerChanges fromJson(const graphql::Json& j) {
    PlayerChanges r;
    r.asOf = j["asOf"].asString();
    j["players"].forEach([&](graphql::Json entry) { r.players.push_back(PlayerChange::fromJson(entry)); });
    return r;
  }
};

/// What FleetSessionsAPI::readPlayer read for one player, in one request (0.98.0). A value
/// is set only for what was asked for: `teams` and `channels` (groups), `contacts` and
/// `blocks` (contacts), `commSettings` (comm), and `appState` (appState; a null Json when
/// the player has none in the app).
struct FleetPlayerRead {
  /// What was read: the selection the call was made with.
  bool groups = false;
  bool contacts = false;
  bool comm = false;
  bool appState = false;
  /// `myTeams` and `myChannels`: the player's teams and channels in the app, with roles and
  /// permissions. Arrays; empty Json when `groups` was not read.
  graphql::Json teams;
  graphql::Json channels;
  /// `myContacts` (accepted contacts) and `myBlocks`. Arrays; empty when not read.
  graphql::Json contactList;
  graphql::Json blocks;
  /// `myCommSettings`: the player's voice and video settings in the app.
  graphql::Json commSettings;
  /// `userAppState`: the player's state in the app, or a null Json when there is none.
  graphql::Json state;
};

/// One of an organization's open fleet sessions, as FleetSessionsAPI::list answers it
/// (`fleetSessions`, 0.96.0, Application API v2.95.0). It carries no token: a session's
/// token is given once, to the game server that opened it.
struct FleetSessionListing {
  /// The session's id (decimal string): what FleetSessionsAPI::close names it by.
  std::string gameTokenId;
  std::string appId;
  /// The id of the org token that opened the session (decimal string); never the token.
  /// Revoking that token ends every session it opened.
  std::string orgTokenId;
  /// How many players the session may carry at once.
  int maxPlayers = 0;
  /// ISO-8601: when the session was opened.
  std::string openedAt;
  /// ISO-8601: when it was opened or last refreshed. A game server refreshes its session
  /// before it expires, so one whose refreshedAt is older than your servers' refresh
  /// interval belongs to a server that has gone.
  std::string refreshedAt;
  /// ISO-8601: when the session ends unless it is refreshed first.
  std::string expiresAt;

  static FleetSessionListing fromJson(const graphql::Json& j) {
    FleetSessionListing r;
    r.gameTokenId = j["gameTokenId"].asBigIntString();
    r.appId = j["appId"].asBigIntString();
    r.orgTokenId = j["orgTokenId"].asBigIntString();
    r.maxPlayers = static_cast<int>(j["maxPlayers"].asInt64());
    r.openedAt = j["openedAt"].asString();
    r.refreshedAt = j["refreshedAt"].asString();
    r.expiresAt = j["expiresAt"].asString();
    return r;
  }
};

}  // namespace crowdy::domains
