#pragma once

#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "crowdy/core/base64.hpp"
#include "crowdy/core/crypto.hpp"
#include "crowdy/domains/domain_base.hpp"
#include "crowdy/domains/types.hpp"
#include "crowdy/generated/operations.hpp"

/// Overworld portals & app-scoped tokens — client.portal(). Gameplay requires
/// a short-lived APP-SCOPED token per app; an identity session token is not
/// accepted for gameplay. See
/// https://docs.crowdedkingdoms.com/management-api/portals-and-app-tokens.
///
/// Every call here that answers an app token (mintAppToken, refresh, exchangeCode,
/// completeEntry, exchangeManagedPlayerAssertion, signInWithMinecraft) selects
/// AppTokenResponse::userId since 0.95.0 and AppTokenResponse::playerPass since 0.97.1, so
/// those calls need Application API v2.96.0 from 0.97.1 on (v2.90.0 through 0.97.0): an
/// earlier API refuses the selection.
namespace crowdy::domains {

/// The most tickets one PortalAPI::signInQueue() call reads.
inline constexpr std::size_t kSignInQueueMaxTickets = 1'000;

/// PKCE material for the cross-origin portal flow. Keep the verifier secret
/// on the game side; only the challenge travels to the Overworld.
struct PkcePair {
  std::string verifier;
  std::string challenge;  ///< base64url(SHA256(verifier))
  std::string method = "S256";
  Status status;

  bool ok() const { return status.ok(); }
};

/// A document the player accepted in the game: its id and the version shown
/// (LegalDocument::documentId / version).
struct AcceptedLegalDocument {
  std::string documentId;
  std::string version;
};

/// signInWithMinecraft()'s input (ck-api v2.60.0). Every field but parentalConfirmation is
/// required.
struct MinecraftSignInParams {
  /// The app minecraftChallenge() was asked for.
  std::string appId;
  /// The Minecraft account name the game is signed in with (1-16 letters, digits and
  /// underscores).
  std::string username;
  /// The challenge's serverId, after the game joined it through Mojang's session service.
  std::string serverId;
  /// From the game's own age screen: YYYY-MM-DD or YYYY-MM; the age is counted from the last
  /// day of the month. Since ck-api v2.61.0 the year and month of the account's first admitted
  /// sign-in decide its age from then on: a later sign-in's birthDate is not used.
  std::string birthDate;
  /// The country the player lives in, ISO 3166-1 alpha-2.
  std::string country;
  /// Under 18: the player confirms a parent or guardian agreed. Required true under 18;
  /// ignored at 18 or over.
  std::optional<bool> parentalConfirmation;
  /// Every document AuthAPI::playerLegalDocuments() and appRequiredDocuments(appId) name, at
  /// those versions, as the player accepted them in the game.
  std::vector<AcceptedLegalDocument> acceptedDocuments;
  /// The ticket a refused try of this sign-in was handed (graphql::signInQueueOf(); 0.99.0,
  /// Application API v2.99.0). Empty on the first try. It is sent only when it can be a
  /// ticket, so a sign-in without one sends what 0.98.1 sent. The last
  /// member, so a program that fills the struct by position builds as before.
  std::string queueTicket;
};

/// The refresh selection, with and without the current replication server.
/// `authorizedServer` is asked for only when a server is named, so a client that
/// talks to an older Game API (pre v1.83.7) keeps its refresh working.
inline constexpr const char* kRefreshWithoutServer =
    "mutation RefreshAppToken { refreshAppToken {"
    " token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason } } }";
inline constexpr const char* kRefreshWithServer =
    "mutation RefreshAppToken($currentServer: CurrentServerInput) {"
    " refreshAppToken(currentServer: $currentServer) {"
    " token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason }"
    " authorizedServer { ip4 clientPort } } }";

/// How long a refresh waits before it is sent again after one that got no answer, in
/// milliseconds: one entry for each resend, so two resends at most (0.96.0). CrowdyJS's
/// APP_TOKEN_REFRESH_RESEND_WAITS_MS and CrowdyPy's, value for value.
inline constexpr std::array<std::int64_t, 2> kAppTokenRefreshResendWaitsMs{500, 2000};

class PortalAPI : public DomainBase {
 public:
  PortalAPI(std::shared_ptr<graphql::GraphQLClient> gql,
            std::shared_ptr<graphql::AuthState> auth,
            const core::ICrypto& crypto)
      : DomainBase(std::move(gql)),
        auth_(std::move(auth)),
        crypto_(crypto) {}

  static constexpr std::string_view kAppTokenFields =
      "token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason }";

  /// What every org token starts with: an organization's server credential, never a device's.
  static constexpr std::string_view kOrgTokenPrefix = "cko_";
  static constexpr const char* kExchangeManagedPlayerAssertion =
      "mutation ExchangeManagedPlayerAssertion($input: ExchangeManagedPlayerAssertionInput!) {"
      " exchangeManagedPlayerAssertion(input: $input) {"
      " token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason } } }";

  /// Native/direct mint: exchange the identity session token for an
  /// app-scoped gameplay token. The token is NOT stored on this client —
  /// build a per-game client with it. Free/open apps auto-grant access; paid
  /// apps require an existing entitlement (FORBIDDEN otherwise).
  ///
  /// The player gate (ck-api v2.60.0) runs at every mint and refresh, in this order:
  /// TERRITORY_NOT_SUPPORTED (graphql::territoryNotSupportedOf), AGE_REQUIRED
  /// (graphql::ageRequiredOf; AuthAPI::recordPlayerAge), AGE_REQUIREMENT_NOT_MET
  /// (graphql::ageRequirementNotMetOf), then the documents (graphql::legalAcceptanceRequiredOf).
  /// A player under 18 is also refused SAFETY_LOG_REQUIRED (graphql::safetyLogRequiredOf) in an
  /// app without the safety log, then SAFETY_MODERATOR_REQUIRED
  /// (graphql::safetyModeratorRequiredOf, ck-api v2.61.0) in one whose organization has
  /// appointed no safety moderator. Last, since ck-api v2.65.0, a password account made since
  /// 2026-11-11 that has not confirmed its email is refused EMAIL_CONFIRMATION_REQUIRED
  /// (graphql::emailConfirmationRequiredOf; AuthAPI::resendConfirmationEmail sends the link
  /// again). None of them is fixed by retrying, and no refusal names an age.
  AppTokenResponse mintAppToken(std::string_view appId) const {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    return AppTokenResponse::fromJson(execUnwrap(
        "mutation MintAppToken($input: MintAppTokenInput!) { mintAppToken(input: $input) {"
        " token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason } } }",
        vars));
  }

  void mintAppTokenAsync(std::string_view appId,
                         std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb) const {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    execUnwrapAsync(
        "mutation MintAppToken($input: MintAppTokenInput!) { mintAppToken(input: $input) {"
        " token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason } } }",
        vars, {}, [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
          AppTokenResponse value{};
          if (out.ok()) value = AppTokenResponse::fromJson(out.data);
          cb(std::move(out), value);
        });
  }

  /// What is told once a refresh has installed its token (0.96.0): the whole answer.
  using RefreshedHandler = std::function<void(const AppTokenResponse&)>;

  /// Call `handler` with a refresh's answer right after its token is installed, before
  /// refresh() returns or refreshAsync()'s callback runs, so the caller's next request
  /// is already what the handler decided (0.96.0). Empty removes it.
  ///
  /// CrowdyClient sets one: an Application API instance answers a refresh with the
  /// address the client should use from then on (its own while it stays in service, a
  /// peer's when it is about to be removed; Application API v2.95.1), and the client
  /// moves its requests there (CrowdyClient::followRefreshAddress). Set your own only on
  /// a PortalAPI you built over a bare GraphQLClient. Not called for `install=false`:
  /// whoever installs the token later follows the address then.
  void setRefreshedHandler(RefreshedHandler handler) {
    std::lock_guard lock(refreshed_->mutex);
    refreshed_->handler = std::move(handler);
  }

  /// Same-app refresh: rotate the CURRENT app token (send it as the bearer on
  /// this client) for a fresh one and store it. Call before expiresAt to keep
  /// playing without re-portaling. `install=false` is for lifecycle
  /// coordinators such as CrowdyClient::refreshGameplayToken(), which must
  /// validate and install GraphQL + native-UDP token material together after
  /// quiescing the old connection.
  ///
  /// On a CrowdyClient's portal(), a refresh whose answer names another API address than
  /// the one in use moves the client's requests there before this returns (0.96.0).
  ///
  /// A REFRESH WHOSE ANSWER NEVER ARRIVES IS SENT AGAIN (0.96.0, cks-minecraft-mod MC-38).
  /// From Application API v2.95.0 the old token stays valid for one minute after a refresh,
  /// and a refresh sent again with it in that minute answers the same new token. So when a
  /// refresh gets no answer (graphql::gotNoAnswer: a network failure, a timeout, or a
  /// gateway's 502, 503 or 504 with no GraphQL errors), it is sent again with the token
  /// still held, to the endpoint the first send went to, twice at most, 0.5 and then 2
  /// seconds later (kAppTokenRefreshResendWaitsMs), and the last failure is what the
  /// caller gets. A refusal is an answer and is never sent again. Nothing is sent again
  /// when the token this client holds changed during the wait (a sign-out, another
  /// sign-in): the resend would refresh a token the call was never about. If every send
  /// fails the token held is unchanged, and calling refresh() again within the minute
  /// answers the same new token. An Application API before v2.95.0 ends the old token at
  /// once, so there a resend after a lost answer is refused. Every other mutation is still
  /// sent once.
  ///
  /// The blocking forms wait on the calling thread (setResendWait changes how). The async
  /// forms wait on the client's Dispatcher, so the resend leaves from a later poll(); a
  /// PortalAPI over a GraphQLClient with no Dispatcher has nowhere to wait and delivers
  /// the first failure.
  AppTokenResponse refresh(bool install = true) const {
    return refreshBlocking(kRefreshWithoutServer, graphql::JVal(), install);
  }

  /// The native form: name the replication server this client is connected to
  /// (the ip4 + clientPort serverWithLeastClients handed it) and the Game API
  /// authorizes the NEW token there, answering `authorizedServer` (ck-api v1.83.7).
  /// A Buddy drops datagrams for a token it was never told about, so this is what
  /// lets a client keep its session across a refresh; when `authorizedServer` comes
  /// back empty the caller must re-assign as before.
  AppTokenResponse refresh(std::string_view currentIp4, int currentClientPort,
                           bool install = true) const {
    graphql::JVal vars;
    vars["currentServer"]["ip4"] = currentIp4;
    vars["currentServer"]["clientPort"] = currentClientPort;
    return refreshBlocking(kRefreshWithServer, vars, install);
  }

  /// The PlayerPass document, under the name 0.97.0 gave it. It is generated from
  /// operations/portal/PlayerPass.graphql since 0.97.1 (0.97.0 wrote it out here while the
  /// published schema did not carry `playerPass`).
  static constexpr std::string_view kPlayerPassDocument = gen::portal::kPlayerPassDocument;

  /// A player pass for the app token this client holds (`playerPass`; 0.97.0, Application
  /// API v2.96.0, cks-minecraft-mod MC-35): for that token's player and app, expiring when
  /// the token does. An organization's game server shows it on its hub connection
  /// (ExecConnection::vouch), and an app that requires a pass then accepts the hub calls
  /// the server makes for the player.
  ///
  /// THE CLIENT'S BEARER MUST BE THE PLAYER'S APP TOKEN. A session token is refused
  /// `APP_TOKEN_REQUIRED` and an org token `ORG_TOKEN_NOT_ALLOWED`: the org token is what a
  /// pass is proof against, so it cannot ask for one. A player whose access to the app has
  /// ended is refused with the reason, as at sign-in. On a game server this is the
  /// per-player client it built from the player's app token.
  ///
  /// FOR A TOKEN IN HAND. Since 0.97.1 every call of this SDK that answers an app token
  /// answers its pass as well (AppTokenResponse::playerPass), so a server that keeps those
  /// answers does not need this. It is for a server that was given a player's token
  /// without the answer the token came in. A pass expires with its token: after a refresh,
  /// read the refresh's answer, or call this again with the new token. An Application API
  /// before v2.96.0 refuses the field. APP_TOKEN_REQUIRED is read with
  /// graphql::appTokenRequiredOf.
  PlayerPass playerPass() const {
    return PlayerPass::fromJson(execUnwrap(kPlayerPassDocument, graphql::JVal(), "PlayerPass"));
  }

  void playerPassAsync(std::function<void(graphql::GraphQLOutcome, PlayerPass)> cb) const {
    execUnwrapAsync(kPlayerPassDocument, graphql::JVal(), "PlayerPass",
                    [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                      PlayerPass pass = out.ok() ? PlayerPass::fromJson(out.data) : PlayerPass{};
                      cb(std::move(out), std::move(pass));
                    });
  }

  /// How the blocking refresh() waits between two sends: called with the milliseconds to
  /// wait. Unset, it sleeps the calling thread. For a caller with a scheduler of its own,
  /// and for tests (as GameSessionOptions::sleep).
  void setResendWait(std::function<void(std::int64_t milliseconds)> wait) {
    std::lock_guard lock(refreshed_->mutex);
    refreshed_->wait = std::move(wait);
  }

  void refreshAsync(
      std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb,
      bool install = true) const {
    refreshAsyncFrom(kRefreshWithoutServer, graphql::JVal(), std::move(cb), install);
  }

  /// Async twin of `refresh(ip4, port)`: name the replication server so the
  /// Game API can authorize the new token there. An empty `authorizedServer`
  /// on a successful outcome is not a failed `GraphQLOutcome` — the caller
  /// must re-assign, same as the blocking overload.
  void refreshAsync(std::string_view currentIp4, int currentClientPort,
                    std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb,
                    bool install = true) const {
    graphql::JVal vars;
    vars["currentServer"]["ip4"] = currentIp4;
    vars["currentServer"]["clientPort"] = currentClientPort;
    refreshAsyncFrom(kRefreshWithServer, std::move(vars), std::move(cb), install);
  }

  /// Overworld side: mint a one-time authorization code bound to the game's
  /// PKCE challenge + redirect URI. Returns { code, redirectUri, expiresAt }.
  graphql::Json createAuthorizationCode(std::string_view appId, std::string_view codeChallenge,
                                        std::string_view redirectUri,
                                        std::string_view codeChallengeMethod = "S256") const {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    vars["input"]["codeChallenge"] = codeChallenge;
    vars["input"]["codeChallengeMethod"] = codeChallengeMethod;
    vars["input"]["redirectUri"] = redirectUri;
    return execUnwrap(
        "mutation CreatePortalAuthorizationCode($input: CreatePortalAuthorizationCodeInput!) {"
        " createPortalAuthorizationCode(input: $input) { code redirectUri expiresAt } }",
        vars);
  }

  void createAuthorizationCodeAsync(std::string_view appId, std::string_view codeChallenge,
                                    std::string_view redirectUri,
                                    std::string_view codeChallengeMethod,
                                    graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    vars["input"]["codeChallenge"] = codeChallenge;
    vars["input"]["codeChallengeMethod"] = codeChallengeMethod;
    vars["input"]["redirectUri"] = redirectUri;
    execUnwrapAsync(
        "mutation CreatePortalAuthorizationCode($input: CreatePortalAuthorizationCodeInput!) {"
        " createPortalAuthorizationCode(input: $input) { code redirectUri expiresAt } }",
        vars, {}, std::move(cb));
  }

  /// Game side: exchange a one-time code (+ PKCE verifier) for an app token
  /// and store it on this client. Public — no session token required.
  AppTokenResponse exchangeCode(std::string_view code, std::string_view codeVerifier = {}) const {
    graphql::JVal vars;
    vars["input"]["code"] = code;
    if (!codeVerifier.empty()) vars["input"]["codeVerifier"] = codeVerifier;
    auto r = AppTokenResponse::fromJson(execUnwrap(
        "mutation ExchangePortalCode($input: ExchangePortalCodeInput!) {"
        " exchangePortalCode(input: $input) {"
        " token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason } } }",
        vars));
    if (!r.token.empty()) auth_->setToken(r.token);
    return r;
  }

  void exchangeCodeAsync(std::string_view code, std::string_view codeVerifier,
                         std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb) const {
    graphql::JVal vars;
    vars["input"]["code"] = code;
    if (!codeVerifier.empty()) vars["input"]["codeVerifier"] = codeVerifier;
    execUnwrapAsync(
        "mutation ExchangePortalCode($input: ExchangePortalCodeInput!) {"
        " exchangePortalCode(input: $input) {"
        " token gameTokenId userId appId expiresAt applicationApiUrl applicationApiWsUrl gameApiUrl: applicationApiUrl gameApiWsUrl: applicationApiWsUrl discoveryUrl launchUrl playerPass runtimeGate { status reason } } }",
        vars, {},
        [auth = auth_, cb = std::move(cb)](
            graphql::GraphQLOutcome out) mutable {
          AppTokenResponse r{};
          if (out.ok()) {
            r = AppTokenResponse::fromJson(out.data);
            if (!r.token.empty()) auth->setToken(r.token);
          }
          cb(std::move(out), r);
        });
  }

  /// Org-managed players: store an app token the player's organization minted for
  /// it, so this client plays with it and refresh() rotates it. The organization's server
  /// calls mintManagedPlayerToken with its org token and hands the response to the player's
  /// device, which passes it here. The token refreshes until the sign-in's lifetime (the
  /// organization's setting) ends; then the device asks its organization again. A refresh is
  /// also refused with ORG_LEGAL_ACCEPTANCE_REQUIRED (graphql::orgLegalAcceptanceRequiredOf())
  /// while the organization has not accepted the current Org-Managed Players Addendum.
  ///
  /// Refuses an empty token and an org token (`cko_...`) with Errc::InvalidArgument, storing
  /// nothing: an org token is the organization's server credential and signs in any of its
  /// players, so a device must never hold one.
  Status adoptAppToken(const AppTokenResponse& response) const {
    if (response.token.empty() || response.token.rfind(kOrgTokenPrefix, 0) == 0) {
      return Errc::InvalidArgument;
    }
    auth_->setToken(response.token);
    return {};
  }

  /// Org-managed players: trade an assertion the player's organization signed for
  /// the player's app token, and store it as adoptAppToken() does. Public: needs no session
  /// and no org token. Each assertion works once; a refusal is ASSERTION_REJECTED with the
  /// failed check in extensions.reason (graphql::assertionRejectedOf()). Resending the same
  /// assertion cannot succeed. A valid assertion is refused with ORG_LEGAL_ACCEPTANCE_REQUIRED
  /// while the organization has not accepted the current Org-Managed Players Addendum.
  AppTokenResponse exchangeManagedPlayerAssertion(std::string_view appId,
                                                  std::string_view assertion) const {
    return exchangeManagedPlayerAssertion(appId, assertion, {}, graphql::RequestOptions{});
  }

  /// exchangeManagedPlayerAssertion() with the ticket a refused try of this sign-in was
  /// handed (graphql::signInQueueOf(errors)->ticket; 0.99.0, Application API v2.99.0) and
  /// request options (a CancelToken). Leave the ticket empty on the first try. It is sent
  /// only when it can be a ticket (graphql::isQueueTicket()), so a sign-in without one sends
  /// what 0.98.1 sent.
  ///
  /// An Application API before v2.99.0 has no `queueTicket` field and refuses a request
  /// that carries it, in a text that repeats the request, the assertion included. That
  /// refusal is dropped, and the sign-in is sent once more without the ticket.
  AppTokenResponse exchangeManagedPlayerAssertion(std::string_view appId,
                                                  std::string_view assertion,
                                                  std::string_view queueTicket,
                                                  const graphql::RequestOptions& options = {}) const {
    return signedIn(signInOutcome(
        kExchangeManagedPlayerAssertion, {},
        [&](bool withTicket) { return exchangeVars(appId, assertion, withTicket ? queueTicket : std::string_view{}); },
        queueTicket, options));
  }

  void exchangeManagedPlayerAssertionAsync(
      std::string_view appId, std::string_view assertion,
      std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb) const {
    exchangeManagedPlayerAssertionAsync(appId, assertion, {}, std::move(cb));
  }

  /// The async twin of the form above: `queueTicket` and request options.
  void exchangeManagedPlayerAssertionAsync(
      std::string_view appId, std::string_view assertion, std::string_view queueTicket,
      std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb,
      const graphql::RequestOptions& options = {}) const {
    signInAsync(kExchangeManagedPlayerAssertion, {},
                [app = std::string(appId), signed_ = std::string(assertion),
                 ticket = std::string(queueTicket)](bool withTicket) {
                  return exchangeVars(app, signed_, withTicket ? std::string_view(ticket) : std::string_view{});
                },
                queueTicket, options, std::move(cb));
  }

  // ----- Minecraft sign-in (ck-api v2.60.0) ------------------------------------
  // For Crowded Kingdoms' own apps only (FORBIDDEN for any other app; FEATURE_DISABLED on a
  // tier without it). The game signs in as a player the app's organization manages, so there
  // is no Crowded Kingdoms account: the result is an app token, as mintManagedPlayerToken's,
  // which refresh() rotates. Start the session with it as with any app token
  // (crowdy::startGameSession).

  /// Step 1: a one-time server id for the app, good for two minutes. The game then joins it
  /// through Mojang's session service as the account it is signed in with (the request a
  /// client makes to join any online-mode server). Ask for it yourself: never join a server id
  /// something else hands you. Public; rate-limited per address.
  MinecraftChallenge minecraftChallenge(std::string_view appId) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    return MinecraftChallenge::fromJson(execUnwrap(
        gen::portal::documentFor(gen::portal::kMinecraftChallengeOperationName), vars,
        gen::portal::kMinecraftChallengeOperationName));
  }

  void minecraftChallengeAsync(
      std::string_view appId,
      std::function<void(graphql::GraphQLOutcome, MinecraftChallenge)> cb) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    execUnwrapAsync(gen::portal::documentFor(gen::portal::kMinecraftChallengeOperationName), vars,
                    gen::portal::kMinecraftChallengeOperationName,
                    [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                      MinecraftChallenge value{};
                      if (out.ok()) value = MinecraftChallenge::fromJson(out.data);
                      cb(std::move(out), value);
                    });
  }

  /// Step 2, after the Mojang join: sign the player in and store the app token on this client,
  /// as exchangeManagedPlayerAssertion() does. The accepted documents are recorded with method
  /// IN_GAME. Refusals: MINECRAFT_VERIFICATION_FAILED (graphql::minecraftVerificationFailedOf;
  /// start again from minecraftChallenge), MINECRAFT_VERIFICATION_UNAVAILABLE (retryable),
  /// TERRITORY_NOT_SUPPORTED (the declared country, or the network's country or region),
  /// AGE_REQUIREMENT_NOT_MET (it names no age, and since ck-api v2.61.0 the same Minecraft
  /// account is then refused for 24 hours whatever it sends), LEGAL_ACCEPTANCE_REQUIRED (with
  /// the missing documents) and ORG_LEGAL_ACCEPTANCE_REQUIRED. Public; rate-limited per address.
  AppTokenResponse signInWithMinecraft(const MinecraftSignInParams& input,
                                       const graphql::RequestOptions& options = {}) const {
    return signedIn(signInOutcome(
        gen::portal::documentFor(gen::portal::kSignInWithMinecraftOperationName),
        gen::portal::kSignInWithMinecraftOperationName,
        [&](bool withTicket) { return minecraftVars(input, withTicket); }, input.queueTicket, options));
  }

  void signInWithMinecraftAsync(
      const MinecraftSignInParams& input,
      std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb,
      const graphql::RequestOptions& options = {}) const {
    signInAsync(gen::portal::documentFor(gen::portal::kSignInWithMinecraftOperationName),
                gen::portal::kSignInWithMinecraftOperationName,
                [input](bool withTicket) { return minecraftVars(input, withTicket); },
                input.queueTicket, options, std::move(cb));
  }

  /// What one signInQueue() call answers for each ticket.
  using SignInQueueCallback =
      std::function<void(graphql::GraphQLOutcome, std::vector<SignInQueuePlace>)>;

  /// Where sign-ins stand in the sign-in line (`signInQueue`; 0.99.0, Application API
  /// v2.99.0): for each ticket a refused sign-in was handed (graphql::signInQueueOf()), how
  /// many are ahead, the wait estimated now, and whether to try. It tries no sign-in, so it
  /// costs the platform far less than one: a game server that holds many waiting players
  /// reads all their places with one call a second, shows each player theirs, and sends the
  /// sign-in only for those that are `ready`.
  ///
  /// The answer is in the order of `tickets`, one place for each. `ready`: try the sign-in
  /// now, with the ticket. `expired`: try it without the ticket. An entry that cannot be a
  /// ticket (empty, or longer than graphql::kQueueTicketMaxChars) is answered as an expired
  /// one without being sent, and the rest are sent in their order, so a player who holds no
  /// ticket is safe in the list. A string the platform does not know answers as an expired
  /// one too. While the line is switched off, every ticket answers `ready`.
  ///
  /// The answer is checked: a list of another length, or an entry that is not a place, is
  /// refused whole (blocking as a graphql::CrowdyProtocolError, async as an outcome of kind
  /// Protocol), because a caller pairs places with players by position. The text names a
  /// position and a length, never a ticket.
  ///
  /// It needs no credential. An address that reads far more than once a second is refused
  /// RATE_LIMITED with a `retryAfterMs`. Send only tickets the platform handed your own
  /// sign-ins.
  ///
  /// More than kSignInQueueMaxTickets tickets is refused before any request: blocking as a
  /// graphql::CrowdyError with code "INVALID_ARGUMENT" (an empty result in a
  /// CROWDY_NO_EXCEPTIONS build), async as an outcome with status Errc::InvalidArgument.
  /// The message names the count and no ticket.
  std::vector<SignInQueuePlace> signInQueue(const std::vector<std::string>& tickets,
                                            const graphql::RequestOptions& options = {}) const {
    if (tickets.size() > kSignInQueueMaxTickets) {
#ifndef CROWDY_NO_EXCEPTIONS
      throw graphql::CrowdyError("INVALID_ARGUMENT", tooManyTickets(tickets.size()));
#else
      return {};
#endif
    }
    SignInQueueAsk ask(tickets);
    if (ask.sent.empty()) return std::move(ask.places);
    graphql::GraphQLOutcome out = gql_->requestOutcome(
        gen::portal::documentFor(gen::portal::kSignInQueueOperationName), ask.vars(),
        gen::portal::kSignInQueueOperationName, options);
    if (out.ok()) ask.read(out);
    if (!out.ok()) {
#ifndef CROWDY_NO_EXCEPTIONS
      graphql::throwOutcome(out);
#else
      return {};
#endif
    }
    return std::move(ask.places);
  }

  void signInQueueAsync(const std::vector<std::string>& tickets, SignInQueueCallback cb,
                        const graphql::RequestOptions& options = {}) const {
    if (tickets.size() > kSignInQueueMaxTickets) {
      graphql::GraphQLOutcome refused;
      refused.status = Errc::InvalidArgument;
      refused.kind = graphql::GraphQLErrorKind::Protocol;
      refused.errorMessage = tooManyTickets(tickets.size());
      deliverAsync(std::move(refused),
                   [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable { cb(std::move(out), {}); });
      return;
    }
    auto ask = std::make_shared<SignInQueueAsk>(tickets);
    if (ask->sent.empty()) {
      graphql::GraphQLOutcome answered;
      answered.status = Status{};
      deliverAsync(std::move(answered), [ask, cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
        cb(std::move(out), std::move(ask->places));
      });
      return;
    }
    auto scope = asyncScope_;
    gql_->requestAsync(gen::portal::documentFor(gen::portal::kSignInQueueOperationName), ask->vars(),
                       gen::portal::kSignInQueueOperationName, options,
                       [scope, ask, cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                         scope->run([&] {
                           if (out.ok()) ask->read(out);
                           std::vector<SignInQueuePlace> places;
                           if (out.ok()) places = std::move(ask->places);
                           cb(std::move(out), std::move(places));
                         });
                       });
  }

  /// A begun portal entry: send the player to `url`; keep `verifier` (and
  /// `state` for correlation) to pass to completeEntry() on the callback.
  struct PortalEntry {
    std::string url;
    std::string state;
    std::string verifier;
    Status status;

    bool ok() const { return status.ok(); }
  };

  /// Game side: begin a cross-origin portal entry. Generates PKCE material
  /// and assembles the authorize URL on the identity origin
  /// (`authorizeUrl?app_id=...&code_challenge=...&code_challenge_method=S256&
  /// redirect_uri=...&state=...`). Native flows that own both sides can skip
  /// this and call createAuthorizationCode + exchangeCode directly.
  PortalEntry beginEntry(std::string_view appId, std::string_view authorizeUrl,
                         std::string_view redirectUri, std::string_view state = {}) const {
    PortalEntry entry;
    PkcePair pkce = generatePkce(crypto_);
    entry.status = pkce.status;
    if (!entry.status.ok()) return entry;
    entry.verifier = pkce.verifier;
    if (state.empty()) {
      std::uint8_t raw[16]{};
      if (!crypto_.randomBytes(raw, sizeof(raw))) {
        entry.status = Errc::CryptoUnavailable;
        entry.verifier.clear();
        return entry;
      }
      entry.state = core::base64UrlEncode(Bytes(raw, sizeof(raw)));
    } else {
      entry.state = std::string(state);
    }
    entry.url = std::string(authorizeUrl);
    entry.url += (entry.url.find('?') == std::string::npos) ? '?' : '&';
    entry.url += "app_id=" + urlEncode(appId);
    entry.url += "&code_challenge=" + urlEncode(pkce.challenge);
    entry.url += "&code_challenge_method=S256";
    entry.url += "&redirect_uri=" + urlEncode(redirectUri);
    entry.url += "&state=" + urlEncode(entry.state);
    return entry;
  }

  /// Game side: complete a portal entry from the callback's code + the
  /// verifier saved by beginEntry(). Stores the app token on this client.
  AppTokenResponse completeEntry(std::string_view code, std::string_view verifier) const {
    return exchangeCode(code, verifier);
  }

  void completeEntryAsync(std::string_view code, std::string_view verifier,
                          std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb) const {
    exchangeCodeAsync(code, verifier, std::move(cb));
  }

  /// Generate a PKCE verifier + S256 challenge for the portal flow.
  static PkcePair generatePkce(const core::ICrypto& crypto) {
    PkcePair p;
    p.status = crypto.availability();
    if (!p.status.ok()) return p;

    std::uint8_t raw[32]{};
    if (!crypto.randomBytes(raw, sizeof(raw))) {
      p.status = Errc::CryptoUnavailable;
      return p;
    }
    p.verifier = core::base64UrlEncode(Bytes(raw, sizeof(raw)));
    std::uint8_t digest[32]{};
    if (!crypto.sha256(asBytes(p.verifier), digest)) {
      p.status = Errc::CryptoUnavailable;
      p.verifier.clear();
      return p;
    }
    p.challenge = core::base64UrlEncode(Bytes(digest, sizeof(digest)));
    return p;
  }

  // ----- Consent + connected apps -------------------------------------------

  /// Whether portaling into an app needs a consent prompt (Overworld side).
  graphql::Json getConsent(std::string_view appId) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    return execUnwrap(
        "query PortalConsent($appId: BigInt!) { portalConsent(appId: $appId) {"
        " appId appName trusted alreadyGranted consentRequired } }",
        vars);
  }

  void getConsentAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    execUnwrapAsync(
        "query PortalConsent($appId: BigInt!) { portalConsent(appId: $appId) {"
        " appId appName trusted alreadyGranted consentRequired } }",
        vars, {}, std::move(cb));
  }

  /// Record the user's consent for an app (call from the consent screen).
  graphql::Json authorizeApp(
      std::string_view appId,
      std::optional<std::vector<std::string>> scopes = std::nullopt) const {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    setScopes(vars["input"], scopes);
    return execUnwrap(
        "mutation AuthorizeApp($input: AuthorizeAppInput!) { authorizeApp(input: $input) {"
        " grantId appId status scopes } }",
        vars);
  }

  void authorizeAppAsync(
      std::string_view appId,
      std::optional<std::vector<std::string>> scopes,
      graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    setScopes(vars["input"], scopes);
    execUnwrapAsync(
        "mutation AuthorizeApp($input: AuthorizeAppInput!) { authorizeApp(input: $input) {"
        " grantId appId status scopes } }",
        vars, {}, std::move(cb));
  }
  void authorizeAppAsync(std::string_view appId,
                         graphql::GraphQLCallback cb) const {
    authorizeAppAsync(appId, std::nullopt, std::move(cb));
  }

  /// Revoke a prior authorization; also revokes the user's live tokens for it.
  bool revokeAppAuthorization(std::string_view appId) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    return execUnwrap(
               "mutation RevokeAppAuthorization($appId: BigInt!) { revokeAppAuthorization(appId: $appId) }",
               vars)
        .asBool();
  }

  void revokeAppAuthorizationAsync(std::string_view appId,
                                   std::function<void(graphql::GraphQLOutcome, bool)> cb) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    execUnwrapAsync(
        "mutation RevokeAppAuthorization($appId: BigInt!) { revokeAppAuthorization(appId: $appId) }",
        vars, {}, [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
          bool value = false;
          if (out.ok()) value = out.data.asBool();
          cb(std::move(out), value);
        });
  }

  /// The user's active app authorizations ("connected apps").
  graphql::Json myAuthorizedApps() const {
    return execUnwrap(
        "query MyAuthorizedApps { myAuthorizedApps {"
        " grantId appId appName scopes status grantedAt revokedAt } }");
  }

  void myAuthorizedAppsAsync(graphql::GraphQLCallback cb) const {
    execUnwrapAsync(
        "query MyAuthorizedApps { myAuthorizedApps {"
        " grantId appId appName scopes status grantedAt revokedAt } }",
        graphql::JVal(), {}, std::move(cb));
  }

  /// Register/update an app's portal client settings (requires manage_apps).
  graphql::Json setAppClientSettings(const graphql::JVal& input) const {
    graphql::JVal vars;
    vars["input"] = input;
    return execUnwrap(
        "mutation SetAppClientSettings($input: SetAppClientSettingsInput!) {"
        " setAppClientSettings(input: $input) { appId appName trusted consentRequired } }",
        vars);
  }

  void setAppClientSettingsAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["input"] = input;
    execUnwrapAsync(
        "mutation SetAppClientSettings($input: SetAppClientSettingsInput!) {"
        " setAppClientSettings(input: $input) { appId appName trusted consentRequired } }",
        vars, {}, std::move(cb));
  }

 private:
  static graphql::JVal exchangeVars(std::string_view appId, std::string_view assertion,
                                    std::string_view queueTicket) {
    graphql::JVal vars;
    vars["input"]["appId"] = appId;
    vars["input"]["assertion"] = assertion;
    // Only with a ticket: an Application API before v2.99.0 refuses the field.
    if (!queueTicket.empty()) vars["input"]["queueTicket"] = queueTicket;
    return vars;
  }

  /// Whether an outcome is an Application API saying it has no `queueTicket` field (one
  /// before v2.99.0): HTTP 400, or BAD_USER_INPUT, naming the field as not defined. Only a
  /// sign-in that carried a ticket asks.
  static bool queueTicketFieldRefused(const graphql::GraphQLOutcome& out) {
    static constexpr std::string_view kPlain = "queueTicket\" is not defined by type";
    static constexpr std::string_view kInJson = "queueTicket\\\" is not defined by type";
    if (out.kind == graphql::GraphQLErrorKind::Http) {
      return out.httpStatus == 400 && (out.body.find(kInJson) != std::string::npos ||
                                       out.body.find(kPlain) != std::string::npos);
    }
    if (out.kind == graphql::GraphQLErrorKind::GraphQL) {
      for (const auto& error : out.errors) {
        if ((error.code == "BAD_USER_INPUT" || error.code == "GRAPHQL_VALIDATION_FAILED") &&
            error.message.find(kPlain) != std::string::npos) {
          return true;
        }
      }
    }
    return false;
  }

  /// One sign-in, sent with its ticket when it has one that can be a ticket. A refusal that
  /// says the API has no such field is dropped here, never thrown or kept, and the sign-in
  /// is sent once more without the ticket: it is then the request 0.98.1 sent.
  template <typename Vars>
  graphql::GraphQLOutcome signInOutcome(std::string_view document, std::string_view operationName,
                                        const Vars& vars, std::string_view queueTicket,
                                        const graphql::RequestOptions& options) const {
    const bool carries = graphql::isQueueTicket(queueTicket);
    graphql::GraphQLOutcome out = gql_->requestOutcome(document, vars(carries), operationName, options);
    if (carries && queueTicketFieldRefused(out)) {
      out = gql_->requestOutcome(document, vars(false), operationName, options);
    }
    return out;
  }

  /// A sign-in's outcome as its app token, stored as adoptAppToken() does.
  AppTokenResponse signedIn(const graphql::GraphQLOutcome& out) const {
    if (!out.ok()) {
#ifndef CROWDY_NO_EXCEPTIONS
      graphql::throwOutcome(out);
#else
      return {};
#endif
    }
    auto r = AppTokenResponse::fromJson(onlyField(out.data));
    if (!r.token.empty()) auth_->setToken(r.token);
    return r;
  }

  /// `data`'s single member: a sign-in selects one root field.
  static graphql::Json onlyField(const graphql::Json& data) {
    if (data.isObject() && data.size() == 1) {
      graphql::Json single;
      data.forEachMember([&](std::string_view, graphql::Json v) { single = v; });
      return single;
    }
    return data;
  }

  /// The async twin of signInOutcome() and signedIn(). Everything the second send needs is
  /// held by the completion, and the GraphQL client weakly, as a refresh holds it.
  void signInAsync(std::string_view document, std::string_view operationName,
                   std::function<graphql::JVal(bool)> vars, std::string_view queueTicket,
                   const graphql::RequestOptions& options,
                   std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb) const {
    const bool carries = graphql::isQueueTicket(queueTicket);
    auto scope = asyncScope_;
    auto finish = [scope, auth = auth_, cancel = options.cancel, cb = std::move(cb)](
                      graphql::GraphQLOutcome out) mutable {
      scope->run([&] {
        if (cancel && cancel->cancelled()) {
          graphql::GraphQLOutcome cancelled;
          cancelled.status = Errc::Cancelled;
          cancelled.kind = graphql::GraphQLErrorKind::Cancelled;
          cancelled.errorMessage = "request cancelled";
          cb(std::move(cancelled), AppTokenResponse{});
          return;
        }
        AppTokenResponse r{};
        if (out.ok()) {
          r = AppTokenResponse::fromJson(onlyField(out.data));
          if (!r.token.empty()) auth->setToken(r.token);
        }
        cb(std::move(out), r);
      });
    };
    if (!carries) {
      gql_->requestAsync(document, vars(false), operationName, options, std::move(finish));
      return;
    }
    // Made before the completion takes `vars`: the order of a call's arguments is not fixed.
    const graphql::JVal withTicket = vars(true);
    gql_->requestAsync(
        document, withTicket, operationName, options,
        [weak = std::weak_ptr<graphql::GraphQLClient>(gql_), document = std::string(document),
         operationName = std::string(operationName), vars = std::move(vars), options,
         finish = std::move(finish)](graphql::GraphQLOutcome out) mutable {
          if (options.cancel && options.cancel->cancelled()) {
            finish(std::move(out));
            return;
          }
          if (queueTicketFieldRefused(out)) {
            if (auto gql = weak.lock()) {
              gql->requestAsync(document, vars(false), operationName, options, std::move(finish));
              return;
            }
          }
          finish(std::move(out));
        });
  }

  static std::string tooManyTickets(std::size_t count) {
    return "signInQueue reads at most " + std::to_string(kSignInQueueMaxTickets) +
           " tickets a call, and was given " + std::to_string(count);
  }

  /// One signInQueue() call: the list as it was when the call was made, what of it is sent,
  /// and the answer checked against it.
  struct SignInQueueAsk {
    /// One place for each entry asked about: an entry that cannot be a ticket is answered
    /// here as an expired one, and the rest are filled from the API's answer.
    std::vector<SignInQueuePlace> places;
    /// The entries that can be tickets, in their order, and where each stood in the list.
    std::vector<std::string> sent;
    std::vector<std::size_t> sentAt;

    explicit SignInQueueAsk(const std::vector<std::string>& tickets) {
      SignInQueuePlace none;
      none.expired = true;
      places.assign(tickets.size(), none);
      for (std::size_t i = 0; i < tickets.size(); ++i) {
        if (graphql::isQueueTicket(tickets[i])) {
          sent.push_back(tickets[i]);
          sentAt.push_back(i);
        }
      }
    }

    graphql::JVal vars() const {
      graphql::JArray values;
      values.reserve(sent.size());
      for (const auto& ticket : sent) values.emplace_back(ticket);
      graphql::JVal out;
      out["tickets"] = graphql::JVal(std::move(values));
      return out;
    }

    /// Fill `places` from an answer, or turn `out` into a protocol failure when the answer
    /// is not one place for each ticket sent.
    void read(graphql::GraphQLOutcome& out) {
      const graphql::Json answered = out.data["signInQueue"];
      auto refuse = [&](std::string why) {
        out.status = Errc::Malformed;
        out.kind = graphql::GraphQLErrorKind::Protocol;
        out.errorMessage = std::move(why);
      };
      if (!answered.isArray() || answered.size() != sent.size()) {
        refuse("signInQueue was asked about " + std::to_string(sent.size()) + " tickets and was answered " +
               (answered.isArray() ? std::to_string(answered.size()) + " places" : std::string("no list")) +
               ": no place is used");
        return;
      }
      std::size_t position = 0;
      bool bad = false;
      answered.forEach([&](graphql::Json entry) {
        if (bad) return;
        const graphql::Json place = entry["place"];
        const graphql::Json wait = entry["estimatedWaitMs"];
        const graphql::Json ready = entry["ready"];
        const graphql::Json expired = entry["expired"];
        const auto count = [](const graphql::Json& value) {
          if (!value.isNumber()) return false;
          const double asked = value.asDouble();
          return asked >= 0 && asked <= 9.0e18;
        };
        if (!entry.isObject() || !count(place) || !count(wait) || !ready.isBool() || !expired.isBool()) {
          bad = true;
          refuse("signInQueue's answer " + std::to_string(position) + " of " + std::to_string(sent.size()) +
                 " (the ticket at index " + std::to_string(sentAt[position]) + ", " +
                 std::to_string(sent[position].size()) + " characters) is not a place: no place is used");
          return;
        }
        SignInQueuePlace at;
        at.place = place.asInt64();
        at.estimatedWaitMs = wait.asInt64();
        at.ready = ready.asBool();
        at.expired = expired.asBool();
        places[sentAt[position]] = at;
        ++position;
      });
    }
  };

  static graphql::JVal minecraftVars(const MinecraftSignInParams& input, bool withTicket = false) {
    graphql::JVal vars;
    graphql::JVal& body = vars["input"];
    body["appId"] = input.appId;
    body["username"] = input.username;
    body["serverId"] = input.serverId;
    body["birthDate"] = input.birthDate;
    body["country"] = input.country;
    if (input.parentalConfirmation) body["parentalConfirmation"] = *input.parentalConfirmation;
    graphql::JArray documents;
    documents.reserve(input.acceptedDocuments.size());
    for (const auto& document : input.acceptedDocuments) {
      documents.push_back(graphql::JVal::object(
          {{"documentId", graphql::JVal(document.documentId)},
           {"version", graphql::JVal(document.version)}}));
    }
    body["acceptedDocuments"] = graphql::JVal(std::move(documents));
    // Only with a ticket that can be one: an Application API before v2.99.0 refuses the field.
    if (withTicket && graphql::isQueueTicket(input.queueTicket)) body["queueTicket"] = input.queueTicket;
    return vars;
  }

  static void setScopes(
      graphql::JVal& input,
      const std::optional<std::vector<std::string>>& scopes) {
    if (!scopes) return;
    graphql::JArray values;
    values.reserve(scopes->size());
    for (const auto& scope : *scopes) values.emplace_back(scope);
    input["scopes"] = graphql::JVal(std::move(values));
  }

  static std::string urlEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
      if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
        out.push_back(static_cast<char>(c));
      } else {
        out.push_back('%');
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 0x0f]);
      }
    }
    return out;
  }

  /// The refreshed handler, held apart from this object: refreshAsync()'s completion can
  /// run after the PortalAPI is gone, and it reads the handler set at that time, which is
  /// how a CrowdyClient that was moved is still the one told.
  struct Refreshed {
    std::mutex mutex;
    RefreshedHandler handler;
    std::function<void(std::int64_t)> wait;

    void tell(const AppTokenResponse& answer) {
      RefreshedHandler current;
      {
        std::lock_guard lock(mutex);
        current = handler;
      }
      if (current) current(answer);
    }

    void waitFor(std::int64_t milliseconds) {
      std::function<void(std::int64_t)> current;
      {
        std::lock_guard lock(mutex);
        current = wait;
      }
      if (current) {
        current(milliseconds);
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
      }
    }
  };

  /// A refresh's `data` as the wrappers read it: the one selected root field.
  static graphql::Json refreshAnswer(const graphql::Json& data) {
    if (data.isObject() && data.size() == 1) {
      graphql::Json single;
      data.forEachMember([&](std::string_view, graphql::Json v) { single = v; });
      return single;
    }
    return data;
  }

  /// Whether a failed refresh is sent again: no answer came, and a resend is left.
  static bool resendsRefresh(const graphql::GraphQLOutcome& out, std::size_t resends) {
    return !out.ok() && resends < kAppTokenRefreshResendWaitsMs.size() && graphql::gotNoAnswer(out);
  }

  /// The blocking refresh: the first send, and a resend for each wait while no answer
  /// comes and the token held is the one the call began with. Every send goes to the
  /// endpoint the first went to.
  AppTokenResponse refreshBlocking(const char* document, const graphql::JVal& variables,
                                   bool install) const {
    const std::string held = auth_->token();
    graphql::RequestOptions options;
    options.endpoint = gql_->endpoint();
    graphql::GraphQLOutcome out;
    for (std::size_t resends = 0;; ++resends) {
      out = gql_->requestOutcome(document, variables, {}, options);
      if (!resendsRefresh(out, resends)) break;
      refreshed_->waitFor(kAppTokenRefreshResendWaitsMs[resends]);
      if (auth_->token() != held) break;
    }
    if (!out.ok()) {
#ifndef CROWDY_NO_EXCEPTIONS
      graphql::throwOutcome(out);
#else
      return {};
#endif
    }
    auto r = AppTokenResponse::fromJson(refreshAnswer(out.data));
    if (install && !r.token.empty()) {
      auth_->setToken(r.token);
      refreshed_->tell(r);
    }
    return r;
  }

  /// One async refresh across its sends. Everything a later send needs is held here and
  /// not in the PortalAPI, which may be gone by then (its AsyncScope then stops the rest).
  /// The GraphQL client is held weakly: a transport keeps the completion of a request that
  /// is in flight, the completion keeps this, and the client keeps the transport.
  ///
  /// WHEN THE CALLER IS TOLD, AND WHEN IT IS NOT (0.96.0, the security review's finding).
  ///
  /// While the PortalAPI is alive, and the Dispatcher the refresh waits on is drained, the
  /// caller's callback runs exactly once, whatever goes away under the refresh: a wait
  /// that finds no Dispatcher on the client any more (it was taken off), or no client,
  /// delivers the failure that began the wait (abandonRefresh). Until the security review
  /// of 0.96.0 those two ended with no callback.
  ///
  /// Once the PortalAPI is gone (its CrowdyClient was destroyed) the callback does NOT
  /// run, and that is on purpose. The callback is the caller's code, and what it captured
  /// is the caller's: most often the object that owned the client, or locals of the
  /// function that made it. Running it then, even with a failure, runs it over state the
  /// caller has freed, which is the one thing this SDK cannot check and must not do.
  /// AsyncScope is that promise for every async call here (DomainBase closes it in its
  /// destructor: "callbacks that have not started are suppressed"), and a refresh keeps
  /// it. Nothing of the SDK's own is touched either way: the attempt holds what it needs
  /// by shared ownership and the client weakly. A caller that must know frees its client
  /// after its callbacks have run, or treats the client's destruction as the answer.
  struct RefreshAttempt {
    std::weak_ptr<graphql::GraphQLClient> gql;
    std::shared_ptr<graphql::AuthState> auth;
    std::shared_ptr<Refreshed> refreshed;
    std::shared_ptr<graphql::AsyncScope> scope;
    const char* document = nullptr;
    graphql::JVal variables;
    graphql::RequestOptions options;
    std::string held;
    std::size_t resends = 0;
    bool install = true;
    std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb;
    graphql::GraphQLOutcome lost;
    std::chrono::steady_clock::time_point due;
  };

  void refreshAsyncFrom(const char* document, graphql::JVal variables,
                        std::function<void(graphql::GraphQLOutcome, AppTokenResponse)> cb,
                        bool install) const {
    auto attempt = std::make_shared<RefreshAttempt>();
    attempt->gql = gql_;
    attempt->auth = auth_;
    attempt->refreshed = refreshed_;
    attempt->scope = asyncScope_;
    attempt->document = document;
    attempt->variables = std::move(variables);
    attempt->options.endpoint = gql_->endpoint();
    attempt->held = auth_->token();
    attempt->install = install;
    attempt->cb = std::move(cb);
    sendRefresh(std::move(attempt));
  }

  /// Give the caller the failure that began a wait, when the refresh cannot go on: the
  /// outcome of the send that got no answer, or a closed client's when there was none.
  /// Called with the PortalAPI alive only: inside its AsyncScope, or from its own call.
  static void abandonRefresh(RefreshAttempt& attempt) {
    graphql::GraphQLOutcome out = std::move(attempt.lost);
    if (out.ok()) {
      out = graphql::GraphQLOutcome{};
      out.status = Errc::Closed;
      out.kind = graphql::GraphQLErrorKind::Network;
      out.errorMessage = "the client was closed before the token refresh was sent";
    }
    finishRefresh(attempt, std::move(out));
  }

  static void sendRefresh(std::shared_ptr<RefreshAttempt> attempt) {
    auto gql = attempt->gql.lock();
    if (!gql) {
      // Not reached while the PortalAPI holds its client; kept so that no path ends
      // without the callback while there is still a caller to tell.
      abandonRefresh(*attempt);
      return;
    }
    gql->requestAsync(
        attempt->document, attempt->variables, {}, attempt->options,
        [attempt](graphql::GraphQLOutcome out) mutable {
          attempt->scope->run([&] {
            const auto client = attempt->gql.lock();
            const auto dispatcher = client ? client->dispatcher() : nullptr;
            if (dispatcher && resendsRefresh(out, attempt->resends)) {
              attempt->due = std::chrono::steady_clock::now() +
                             std::chrono::milliseconds(kAppTokenRefreshResendWaitsMs[attempt->resends]);
              ++attempt->resends;
              attempt->lost = std::move(out);
              waitThenResend(std::move(attempt));
              return;
            }
            finishRefresh(*attempt, std::move(out));
          });
        });
  }

  /// The wait between two sends, on the Dispatcher: a task that posts itself again until
  /// the time has come, so it costs one look per drain() and no thread. drain() defers
  /// what is posted during it, so the task never spins inside one drain.
  static void waitThenResend(std::shared_ptr<RefreshAttempt> attempt) {
    const auto client = attempt->gql.lock();
    const auto dispatcher = client ? client->dispatcher() : nullptr;
    if (!dispatcher) {
      // The Dispatcher was taken off the client during the wait, so there is nowhere left
      // to wait. The caller is still here (this runs inside the AsyncScope): it is told.
      abandonRefresh(*attempt);
      return;
    }
    dispatcher->post([attempt = std::move(attempt)]() mutable {
      attempt->scope->run([&] {
        if (std::chrono::steady_clock::now() < attempt->due) {
          waitThenResend(std::move(attempt));
          return;
        }
        // The token changed while it waited: the resend would refresh a token this call
        // was never about. The caller gets the failure that started the wait.
        if (attempt->auth->token() != attempt->held) {
          finishRefresh(*attempt, std::move(attempt->lost));
          return;
        }
        sendRefresh(std::move(attempt));
      });
    });
  }

  static void finishRefresh(RefreshAttempt& attempt, graphql::GraphQLOutcome out) {
    AppTokenResponse r{};
    if (out.ok()) {
      out.data = refreshAnswer(out.data);
      r = AppTokenResponse::fromJson(out.data);
      if (attempt.install && !r.token.empty()) {
        attempt.auth->setToken(r.token);
        attempt.refreshed->tell(r);
      }
    }
    attempt.cb(std::move(out), r);
  }

  std::shared_ptr<graphql::AuthState> auth_;
  const core::ICrypto& crypto_;
  std::shared_ptr<Refreshed> refreshed_ = std::make_shared<Refreshed>();
};

}  // namespace crowdy::domains
