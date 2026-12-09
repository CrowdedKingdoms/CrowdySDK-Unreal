#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "crowdy/domains/domain_base.hpp"
#include "crowdy/domains/fleet_sessions.hpp"
#include "crowdy/domains/game_apps.hpp"
#include "crowdy/domains/types.hpp"
#include "crowdy/generated/enums.hpp"
#include "crowdy/generated/operations.hpp"

/// Studio-admin surface — client.admin().*. Privileged organization/app
/// administration: drive from a trusted context (studio backend / tooling)
/// with an org-scoped or admin token; the server enforces the relevant org or
/// app permission on every call.
namespace crowdy::domains {

namespace detail {
/// Shared helpers for the admin wrappers.
class AdminDomain : public DomainBase {
 public:
  using DomainBase::DomainBase;

 protected:
  graphql::JVal one(std::string_view k, const graphql::JVal& v) const {
    graphql::JVal vars;
    vars[k] = v;
    return vars;
  }
  graphql::JVal two(std::string_view k1, const graphql::JVal& v1, std::string_view k2,
                    const graphql::JVal& v2) const {
    graphql::JVal vars;
    vars[k1] = v1;
    vars[k2] = v2;
    return vars;
  }
};
}  // namespace detail

/// client.admin().organizations() — orgs, members, RBAC roles, org tokens.
class OrganizationsAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;
  graphql::Json mine() const { return execUnwrap(gen::organizations::kMyOrganizationsDocument); }
  void mineAsync(graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kMyOrganizationsDocument, graphql::JVal(), {},
                    std::move(cb));
  }
  graphql::Json get(std::string_view id) const {
    return execUnwrap(gen::organizations::kOrganizationDocument, one("id", graphql::JVal(id)));
  }
  void getAsync(std::string_view id, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kOrganizationDocument, one("id", graphql::JVal(id)), {},
                    std::move(cb));
  }
  graphql::Json getBySlug(std::string_view slug) const {
    return execUnwrap(gen::organizations::kOrganizationBySlugDocument,
                      one("slug", graphql::JVal(slug)));
  }
  void getBySlugAsync(std::string_view slug, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kOrganizationBySlugDocument,
                    one("slug", graphql::JVal(slug)), {}, std::move(cb));
  }
  graphql::Json create(const graphql::JVal& input) const {
    return execUnwrap(gen::organizations::kCreateOrganizationDocument, one("input", input));
  }
  void createAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kCreateOrganizationDocument, one("input", input), {},
                    std::move(cb));
  }
  graphql::Json members(std::string_view orgId) const {
    return execUnwrap(gen::organizations::kOrgMembersDocument, one("orgId", graphql::JVal(orgId)));
  }
  void membersAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kOrgMembersDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  graphql::Json inviteMember(const graphql::JVal& input) const {
    return execUnwrap(gen::organizations::kInviteOrgMemberDocument, one("input", input));
  }
  void inviteMemberAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kInviteOrgMemberDocument, one("input", input), {},
                    std::move(cb));
  }
  graphql::Json removeMember(std::string_view orgId, std::string_view userId) const {
    return execUnwrap(gen::organizations::kRemoveOrgMemberDocument,
                      two("orgId", graphql::JVal(orgId), "userId", graphql::JVal(userId)));
  }
  void removeMemberAsync(std::string_view orgId, std::string_view userId,
                         graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kRemoveOrgMemberDocument,
                    two("orgId", graphql::JVal(orgId), "userId", graphql::JVal(userId)), {},
                    std::move(cb));
  }
  graphql::Json memberRoles(std::string_view orgMemberId) const {
    return execUnwrap(gen::organizations::kMemberRolesDocument,
                      one("orgMemberId", graphql::JVal(orgMemberId)));
  }
  void memberRolesAsync(std::string_view orgMemberId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kMemberRolesDocument,
                    one("orgMemberId", graphql::JVal(orgMemberId)), {}, std::move(cb));
  }
  graphql::Json updateMemberRoles(const graphql::JVal& vars) const {
    return execUnwrap(gen::organizations::kUpdateOrgMemberRolesDocument, vars);
  }
  void updateMemberRolesAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kUpdateOrgMemberRolesDocument, vars, {}, std::move(cb));
  }
  graphql::Json permissions() const {
    return execUnwrap(gen::organizations::kOrgPermissionsDocument);
  }
  void permissionsAsync(graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kOrgPermissionsDocument, graphql::JVal(), {},
                    std::move(cb));
  }
  graphql::Json roles(std::string_view orgId) const {
    return execUnwrap(gen::organizations::kOrgRolesDocument, one("orgId", graphql::JVal(orgId)));
  }
  void rolesAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kOrgRolesDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  graphql::Json createRole(const graphql::JVal& input) const {
    return execUnwrap(gen::organizations::kCreateOrgRoleDocument, one("input", input));
  }
  void createRoleAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kCreateOrgRoleDocument, one("input", input), {},
                    std::move(cb));
  }
  graphql::Json updateRole(std::string_view orgRoleId, const graphql::JVal& input) const {
    return execUnwrap(gen::organizations::kUpdateOrgRoleDocument,
                      two("orgRoleId", graphql::JVal(orgRoleId), "input", input));
  }
  void updateRoleAsync(std::string_view orgRoleId, const graphql::JVal& input,
                       graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kUpdateOrgRoleDocument,
                    two("orgRoleId", graphql::JVal(orgRoleId), "input", input), {}, std::move(cb));
  }
  graphql::Json deleteRole(std::string_view orgRoleId) const {
    return execUnwrap(gen::organizations::kDeleteOrgRoleDocument,
                      one("orgRoleId", graphql::JVal(orgRoleId)));
  }
  void deleteRoleAsync(std::string_view orgRoleId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kDeleteOrgRoleDocument,
                    one("orgRoleId", graphql::JVal(orgRoleId)), {}, std::move(cb));
  }
  graphql::Json tokens(std::string_view orgId) const {
    return execUnwrap(gen::organizations::kOrgTokensDocument, one("orgId", graphql::JVal(orgId)));
  }
  void tokensAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kOrgTokensDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  graphql::Json createToken(const graphql::JVal& input) const {
    return execUnwrap(gen::organizations::kCreateOrgTokenDocument, one("input", input));
  }
  void createTokenAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kCreateOrgTokenDocument, one("input", input), {},
                    std::move(cb));
  }
  graphql::Json updateToken(std::string_view orgTokenId, const graphql::JVal& input) const {
    return execUnwrap(gen::organizations::kUpdateOrgTokenDocument,
                      two("orgTokenId", graphql::JVal(orgTokenId), "input", input));
  }
  void updateTokenAsync(std::string_view orgTokenId, const graphql::JVal& input,
                        graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kUpdateOrgTokenDocument,
                    two("orgTokenId", graphql::JVal(orgTokenId), "input", input), {},
                    std::move(cb));
  }
  /// Revoke an org token. `endSessions` also ends every session the token signed org-managed
  /// players in with, so their devices stop now rather than at their sessions' end.
  graphql::Json revokeToken(std::string_view orgTokenId, bool endSessions = false) const {
    return execUnwrap(gen::organizations::kRevokeOrgTokenDocument,
                      revokeVars(orgTokenId, endSessions));
  }
  void revokeTokenAsync(std::string_view orgTokenId, graphql::GraphQLCallback cb) const {
    revokeTokenAsync(orgTokenId, false, std::move(cb));
  }
  void revokeTokenAsync(std::string_view orgTokenId, bool endSessions,
                        graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::organizations::kRevokeOrgTokenDocument,
                    revokeVars(orgTokenId, endSessions), {}, std::move(cb));
  }

 private:
  graphql::JVal revokeVars(std::string_view orgTokenId, bool endSessions) const {
    graphql::JVal vars = one("orgTokenId", graphql::JVal(orgTokenId));
    if (endSessions) vars["endSessions"] = true;
    return vars;
  }
};

/// client.admin().managedPlayers() — org-managed players: an organization's own
/// players, signed in by the organization instead of with a Crowded Kingdoms password. Its
/// server mints a player's app token with an org token (`mintManagedPlayerToken`, scope
/// `players:mint`), or its sign-in service signs an assertion the device trades
/// (portal().exchangeManagedPlayerAssertion()); the device stores the result with
/// portal().adoptAppToken(). This SDK has no wrapper for the org-token mint, on purpose: an
/// org token signs in any of the organization's players and stays on its server.
///
/// Age, country and region (ck-api v2.60.0, region v2.61.0): either way the organization says
/// how old the player is and where it lives: `ageYears`, `country` (ISO 3166-1 alpha-2) and,
/// where the country is checked by region (the regions platform().territoryPolicies() lists),
/// `region` (ISO 3166-2, such as UA-30) on the mint's input or as the assertion's claims.
/// Crowded Kingdoms stores an age bracket and the country on the player (the region is checked
/// at each sign-in, not stored) and refuses the sign-in with TERRITORY_NOT_SUPPORTED in a
/// country or region it does not serve, or without a region it needs, and
/// AGE_REQUIREMENT_NOT_MET under the app's, the country's or the platform's youngest age,
/// before the player is created. That refusal names no age, the same player is refused for 24
/// hours whatever is sent, and a player that exists and is said to be under 13 is deleted.
///
/// These are the organization's administration: an org admin's session with
/// `manage_players` (from the organization's server, an org token with `players:manage`
/// also works for the six player operations).
///
/// The Org-Managed Players Addendum (ck-api v2.53.0): before any of the organization's
/// players is created or signed in, an admin of the organization accepts it in Studio. Until
/// then sign-ins (both ways), refreshes and provision() answer ORG_LEGAL_ACCEPTANCE_REQUIRED
/// (graphql::orgLegalAcceptanceRequiredOf()); settings() reports where the organization
/// stands. This SDK has no wrapper for the acceptance, on purpose: it binds the organization,
/// so a person makes it, in Studio. A tier that does not serve org-managed players answers
/// FEATURE_DISABLED to every field.
class ManagedPlayersAPI : public detail::AdminDomain {
 public:
  using detail::AdminDomain::AdminDomain;

  /// The organization's players in the order they were created, a page at a time (`first`
  /// defaults to 50, at most 200; 0 sends none). `search` matches the start of an external id
  /// (exactly) or of a gamertag (any case). Pass `nextCursor` back as `after`.
  graphql::Json list(std::string_view orgId, std::string_view search = {}, int first = 0,
                     std::string_view after = {}) const {
    return execUnwrap(gen::managedPlayers::kManagedPlayersIsolatedDocument,
                      listVars(orgId, search, first, after));
  }
  void listAsync(std::string_view orgId, std::string_view search, int first,
                 std::string_view after, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kManagedPlayersIsolatedDocument,
                    listVars(orgId, search, first, after), {}, std::move(cb));
  }
  /// One player by the id the organization knows it by, or null.
  graphql::Json get(std::string_view orgId, std::string_view externalId) const {
    return execUnwrap(gen::managedPlayers::kManagedPlayerIsolatedDocument,
                      playerVars(orgId, externalId));
  }
  void getAsync(std::string_view orgId, std::string_view externalId,
                graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kManagedPlayerIsolatedDocument,
                    playerVars(orgId, externalId), {}, std::move(cb));
  }
  /// Create players ahead of their first sign-in (`{ orgId, players: [{ externalId,
  /// gamertag? }] }`, up to 500 a call; much faster than first sign-ins one at a time). A
  /// player that already exists is left as it is and counted in `existing`.
  graphql::Json provision(const graphql::JVal& input) const {
    return execUnwrap(gen::managedPlayers::kProvisionManagedPlayersIsolatedDocument,
                      one("input", input));
  }
  void provisionAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kProvisionManagedPlayersIsolatedDocument,
                    one("input", input), {}, std::move(cb));
  }
  /// Rename a player, or disable or enable it (`{ orgId, externalId, gamertag?,
  /// disambiguation?, disabled? }`). Disabling ends every session the player has and refuses
  /// its sign-ins until enabled again.
  graphql::Json update(const graphql::JVal& input) const {
    return execUnwrap(gen::managedPlayers::kUpdateManagedPlayerIsolatedDocument,
                      one("input", input));
  }
  void updateAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kUpdateManagedPlayerIsolatedDocument,
                    one("input", input), {}, std::move(cb));
  }
  /// End every session of a player now (sign it out everywhere); it can sign in again.
  graphql::Json endSessions(std::string_view orgId, std::string_view externalId) const {
    return execUnwrap(gen::managedPlayers::kEndManagedPlayerSessionsIsolatedDocument,
                      playerVars(orgId, externalId));
  }
  void endSessionsAsync(std::string_view orgId, std::string_view externalId,
                        graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kEndManagedPlayerSessionsIsolatedDocument,
                    playerVars(orgId, externalId), {}, std::move(cb));
  }
  /// Delete a player (CrowdyJS `delete`): its sessions end and its account is scrubbed; the
  /// external id is free again, so a later sign-in with it creates a new player. Since Game
  /// API v2.54.0 its player-side content is erased within minutes (usage and billing records
  /// and world edits stay), and a legal hold on the player or its organization refuses the
  /// delete with LEGAL_HOLD; the player stays as it was.
  graphql::Json remove(std::string_view orgId, std::string_view externalId) const {
    return execUnwrap(gen::managedPlayers::kDeleteManagedPlayerIsolatedDocument,
                      playerVars(orgId, externalId));
  }
  void removeAsync(std::string_view orgId, std::string_view externalId,
                   graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kDeleteManagedPlayerIsolatedDocument,
                    playerVars(orgId, externalId), {}, std::move(cb));
  }
  /// The most players one removeMany() call names.
  static constexpr std::size_t kRemoveManyMax = 100;
  /// Refusal text of removeMany for no external ids, or more than kRemoveManyMax.
  static constexpr const char* kRemoveManyRefusal =
      "removeMany takes 1 to 100 external ids";
  /// Delete up to 100 players in one call (CrowdyJS `deleteMany`; 0.95.0, Application API
  /// v2.90.0). Each is deleted as remove() deletes one, with the same authorization. The
  /// answer is `{ deleted, notFound, held, players: [{ externalId, outcome }] }`: a count of
  /// each outcome, and every external id sent, once, in the order it first appeared, with
  /// its outcome (gen::ManagedPlayerDeletion): `DELETED`, `NOT_FOUND` (the organization has
  /// no such player; nothing changed) or `LEGAL_HOLD` (a legal hold covers the player or the
  /// organization, or an open or escalated safety report about the player set one; the
  /// player is kept as it was). A held player does not fail the call: the others are still
  /// deleted, so read `held` and the outcomes. An id sent twice is deleted once.
  ///
  /// No ids, or more than kRemoveManyMax, is refused before any request, as
  /// registerSigningKey refuses a private key: blocking as a graphql::CrowdyError with code
  /// "INVALID_ARGUMENT" (an empty result in a CROWDY_NO_EXCEPTIONS build), async as an
  /// outcome with status Errc::InvalidArgument. The message names no id.
  graphql::Json removeMany(std::string_view orgId, const std::vector<std::string>& externalIds) const {
    if (externalIds.empty() || externalIds.size() > kRemoveManyMax) {
#ifndef CROWDY_NO_EXCEPTIONS
      throw graphql::CrowdyError("INVALID_ARGUMENT", removeManyRefusal(externalIds.size()));
#else
      return {};
#endif
    }
    return execUnwrap(gen::managedPlayers::kDeleteManagedPlayersIsolatedDocument,
                      removeManyVars(orgId, externalIds));
  }
  void removeManyAsync(std::string_view orgId, const std::vector<std::string>& externalIds,
                       graphql::GraphQLCallback cb) const {
    if (externalIds.empty() || externalIds.size() > kRemoveManyMax) {
      graphql::GraphQLOutcome out;
      out.status = Errc::InvalidArgument;
      out.kind = graphql::GraphQLErrorKind::Protocol;
      out.errorMessage = removeManyRefusal(externalIds.size());
      deliverAsync(std::move(out), std::move(cb));
      return;
    }
    execUnwrapAsync(gen::managedPlayers::kDeleteManagedPlayersIsolatedDocument,
                    removeManyVars(orgId, externalIds), {}, std::move(cb));
  }
  /// The OrgManagedPlayerSettings document, under the name 0.96.0 gave it: the generated one
  /// (operations/managedPlayers/ManagedPlayers.graphql), which selects `fleetSessionsOpen`
  /// since 0.96.1. 0.96.0 wrote the document out here while the published schema did not
  /// carry that field.
  static constexpr std::string_view kOrgManagedPlayerSettingsDocument =
      gen::managedPlayers::kOrgManagedPlayerSettingsIsolatedDocument;

  /// Whether an operator turned managed players on for the organization, and its limits; its
  /// fleet limits (0.95.0, Application API v2.89.0): `fleetSessionsEnabled` (whether its game
  /// servers may open fleet sessions), `maxFleetSessions` (sessions held at once, over all
  /// its apps) and `maxFleetPlayers` (players one session may carry); `fleetSessionsOpen`
  /// (0.96.0): how many fleet sessions are open now, which fleetSessions().list() names; and
  /// where it stands on the Org-Managed Players Addendum (`termsVersion`, `termsUrl`,
  /// `termsAccepted`, the latest acceptance, and `viewerMayAcceptTerms`: whether the signed-in
  /// user is an admin of the organization who may accept it, in Studio).
  ///
  /// It selects `fleetSessionsOpen` since 0.96.0, so it needs Application API v2.95.0, as
  /// CrowdyJS 18.42.0's does: an earlier API refuses the selection.
  graphql::Json settings(std::string_view orgId) const {
    return execUnwrap(kOrgManagedPlayerSettingsDocument, one("orgId", graphql::JVal(orgId)));
  }
  void settingsAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(kOrgManagedPlayerSettingsDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  /// The organization's assertion signing keys, revoked ones included.
  graphql::Json signingKeys(std::string_view orgId) const {
    return execUnwrap(gen::managedPlayers::kOrgSigningKeysIsolatedDocument,
                      one("orgId", graphql::JVal(orgId)));
  }
  void signingKeysAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kOrgSigningKeysIsolatedDocument,
                    one("orgId", graphql::JVal(orgId)), {}, std::move(cb));
  }
  /// Refusal text of registerSigningKey for a JWK with private members.
  static constexpr const char* kPrivateJwkRefusal =
      "registerSigningKey: the JWK carries a private member; register the PUBLIC key only";
  /// Register a PUBLIC key the organization's sign-in service signs assertions with (`{ orgId,
  /// kid, algorithm: EdDSA | ES256 | RS256, publicJwk, issuer, audience?, appIds?, label? }`).
  /// `publicJwk` may be the JWK object or its JSON text. A JWK with private members is refused
  /// before any request (the API refuses it too), so the private key never leaves the
  /// machine: blocking as a graphql::CrowdyError with code "INVALID_ARGUMENT" (an empty result
  /// in a CROWDY_NO_EXCEPTIONS build), async as an outcome with status Errc::InvalidArgument.
  graphql::Json registerSigningKey(const graphql::JVal& input) const {
    graphql::JVal sent = withJwkText(input);
    if (carriesPrivateJwkMember(sent)) {
#ifndef CROWDY_NO_EXCEPTIONS
      throw graphql::CrowdyError("INVALID_ARGUMENT", kPrivateJwkRefusal);
#else
      return {};
#endif
    }
    return execUnwrap(gen::managedPlayers::kRegisterOrgSigningKeyIsolatedDocument,
                      one("input", sent));
  }
  void registerSigningKeyAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    graphql::JVal sent = withJwkText(input);
    if (carriesPrivateJwkMember(sent)) {
      graphql::GraphQLOutcome out;
      out.status = Errc::InvalidArgument;
      out.kind = graphql::GraphQLErrorKind::Protocol;
      out.errorMessage = kPrivateJwkRefusal;
      deliverAsync(std::move(out), std::move(cb));
      return;
    }
    execUnwrapAsync(gen::managedPlayers::kRegisterOrgSigningKeyIsolatedDocument,
                    one("input", sent), {}, std::move(cb));
  }
  /// Revoke a signing key: assertions it signed are refused from now on.
  graphql::Json revokeSigningKey(std::string_view orgId, std::string_view keyId) const {
    return execUnwrap(gen::managedPlayers::kRevokeOrgSigningKeyIsolatedDocument,
                      two("orgId", graphql::JVal(orgId), "keyId", graphql::JVal(keyId)));
  }
  void revokeSigningKeyAsync(std::string_view orgId, std::string_view keyId,
                             graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kRevokeOrgSigningKeyIsolatedDocument,
                    two("orgId", graphql::JVal(orgId), "keyId", graphql::JVal(keyId)), {},
                    std::move(cb));
  }
  /// The app's `{ appId, managedPlayerModsEnabled }`: whether the organization pays for its
  /// managed players' mods in it (null for an app the caller cannot see). Off, their mods,
  /// Crowdy Studio writes and Studio agent use are refused with MANAGED_PLAYER_NOT_ALLOWED.
  graphql::Json appModsEnabled(std::string_view appId) const {
    return execUnwrap(gen::managedPlayers::kAppManagedPlayerModsIsolatedDocument,
                      one("appId", graphql::JVal(appId)));
  }
  void appModsEnabledAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kAppManagedPlayerModsIsolatedDocument,
                    one("appId", graphql::JVal(appId)), {}, std::move(cb));
  }
  /// Switch the organization paying for its managed players' mods in the app on or off
  /// (`manage_billing` on the app).
  graphql::Json setAppMods(std::string_view appId, bool enabled) const {
    return execUnwrap(gen::managedPlayers::kSetAppManagedPlayerModsIsolatedDocument,
                      two("appId", graphql::JVal(appId), "enabled", graphql::JVal(enabled)));
  }
  void setAppModsAsync(std::string_view appId, bool enabled, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::managedPlayers::kSetAppManagedPlayerModsIsolatedDocument,
                    two("appId", graphql::JVal(appId), "enabled", graphql::JVal(enabled)), {},
                    std::move(cb));
  }

  /// The JWK members only a private key has (RFC 7518); the API refuses a key with any.
  static bool carriesPrivateJwkMember(const graphql::JVal& input) {
    if (!input.isObject()) return false;
    auto it = input.obj().find("publicJwk");
    if (it == input.obj().end()) return false;
    const std::string* text = it->second.asStringPtr();
    if (!text) return false;
    graphql::Json jwk = graphql::Json::parse(*text);
    if (!jwk.isObject()) return false;
    bool found = false;
    jwk.forEachMember([&found](std::string_view key, const graphql::Json&) {
      for (std::string_view member : {"d", "p", "q", "dp", "dq", "qi", "oth", "k"}) {
        if (key == member) found = true;
      }
    });
    return found;
  }

 private:
  graphql::JVal listVars(std::string_view orgId, std::string_view search, int first,
                         std::string_view after) const {
    graphql::JVal vars = one("orgId", graphql::JVal(orgId));
    if (!search.empty()) vars["search"] = search;
    if (first > 0) vars["first"] = first;
    if (!after.empty()) vars["after"] = after;
    return vars;
  }
  graphql::JVal playerVars(std::string_view orgId, std::string_view externalId) const {
    return two("orgId", graphql::JVal(orgId), "externalId", graphql::JVal(externalId));
  }
  static graphql::JVal removeManyVars(std::string_view orgId,
                                      const std::vector<std::string>& externalIds) {
    graphql::JArray ids;
    ids.reserve(externalIds.size());
    for (const std::string& id : externalIds) ids.emplace_back(id);
    graphql::JVal vars;
    vars["input"]["orgId"] = orgId;
    vars["input"]["externalIds"] = graphql::JVal(std::move(ids));
    return vars;
  }
  /// How many ids were given, and none of them: an id can be a person's name.
  static std::string removeManyRefusal(std::size_t given) {
    return std::string(kRemoveManyRefusal) + ", and was given " + std::to_string(given);
  }
  /// `publicJwk` as the JSON text the schema takes, when it was given as an object.
  static graphql::JVal withJwkText(const graphql::JVal& input) {
    graphql::JVal sent = input;
    if (sent.isObject()) {
      auto it = sent.obj().find("publicJwk");
      if (it != sent.obj().end() && it->second.isObject()) it->second = it->second.dump();
    }
    return sent;
  }
};

/// client.admin().apps() — app registry + routing.
class AppsAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;

  /// Read the app's player-code admission mode. Requires
  /// view_compute_diagnostics.
  graphql::Json codeAdmissionMode(std::string_view appId) const {
    return execUnwrap(gen::apps::documentFor("AppCodeAdmissionMode"),
                      one("appId", graphql::JVal(appId)),
                      "AppCodeAdmissionMode");
  }
  void codeAdmissionModeAsync(std::string_view appId,
                              graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::documentFor("AppCodeAdmissionMode"),
                    one("appId", graphql::JVal(appId)),
                    "AppCodeAdmissionMode", std::move(cb));
  }

  /// List code/author/org allow-list entries newest-first. Revoked audit rows
  /// are omitted unless includeRevoked is true.
  graphql::Json codeAdmissions(std::string_view appId,
                               bool includeRevoked = false) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    vars["includeRevoked"] = includeRevoked;
    return execUnwrap(gen::apps::documentFor("AppCodeAdmissions"), vars,
                      "AppCodeAdmissions");
  }
  void codeAdmissionsAsync(std::string_view appId, bool includeRevoked,
                           graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    vars["includeRevoked"] = includeRevoked;
    execUnwrapAsync(gen::apps::documentFor("AppCodeAdmissions"), vars,
                    "AppCodeAdmissions", std::move(cb));
  }

  /// Set IMPLICIT_ALLOW or ALLOW_LIST. Switching to ALLOW_LIST drains
  /// unadmitted code at activation while deploy/compile remain available.
  graphql::Json setCodeAdmissionMode(std::string_view appId,
                                     std::string_view mode) const {
    return execUnwrap(
        gen::apps::documentFor("SetAppCodeAdmissionMode"),
        two("appId", graphql::JVal(appId), "mode", graphql::JVal(mode)),
        "SetAppCodeAdmissionMode");
  }
  void setCodeAdmissionModeAsync(std::string_view appId, std::string_view mode,
                                 graphql::GraphQLCallback cb) const {
    execUnwrapAsync(
        gen::apps::documentFor("SetAppCodeAdmissionMode"),
        two("appId", graphql::JVal(appId), "mode", graphql::JVal(mode)),
        "SetAppCodeAdmissionMode", std::move(cb));
  }

  /// Admit one code listing, author, or org. Admission controls execution only
  /// and never grants source visibility.
  graphql::Json admitCode(const graphql::JVal& input) const {
    return execUnwrap(gen::apps::documentFor("AdmitAppCode"), one("input", input),
                      "AdmitAppCode");
  }
  void admitCodeAsync(const graphql::JVal& input,
                      graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::documentFor("AdmitAppCode"), one("input", input),
                    "AdmitAppCode", std::move(cb));
  }

  /// Revoke an active admission; the server audit-logs and replica-syncs the
  /// change before draining or blocking affected artifacts.
  graphql::Json revokeCodeAdmission(std::string_view appId,
                                    std::string_view admissionId) const {
    return execUnwrap(
        gen::apps::documentFor("RevokeAppCodeAdmission"),
        two("appId", graphql::JVal(appId), "admissionId",
            graphql::JVal(admissionId)),
        "RevokeAppCodeAdmission");
  }
  void revokeCodeAdmissionAsync(std::string_view appId,
                                std::string_view admissionId,
                                graphql::GraphQLCallback cb) const {
    execUnwrapAsync(
        gen::apps::documentFor("RevokeAppCodeAdmission"),
        two("appId", graphql::JVal(appId), "admissionId",
            graphql::JVal(admissionId)),
        "RevokeAppCodeAdmission", std::move(cb));
  }

  graphql::Json mine() const { return execUnwrap(gen::apps::kMyAppsDocument); }
  void mineAsync(graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::kMyAppsDocument, graphql::JVal(), {}, std::move(cb));
  }
  /// One app. With the safety log and age fields, and `hasSafetyModerator` (ck-api v2.61.0):
  /// whether the organization has appointed a safety moderator, a member whose own role grants
  /// moderate_safety (an admin alone does not count). An app that admits players under 18
  /// needs one, or its minors are refused SAFETY_MODERATOR_REQUIRED
  /// (graphql::safetyModeratorRequiredOf). Null for a caller who is not a member of the app's
  /// organization.
  graphql::Json get(std::string_view appId) const {
    return execUnwrap(gen::apps::kAppDocument, one("appId", graphql::JVal(appId)));
  }
  void getAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::kAppDocument, one("appId", graphql::JVal(appId)), {},
                    std::move(cb));
  }
  graphql::Json getBySlug(std::string_view orgSlug, std::string_view appSlug) const {
    return execUnwrap(gen::apps::kAppBySlugDocument,
                      two("orgSlug", graphql::JVal(orgSlug), "appSlug", graphql::JVal(appSlug)));
  }
  void getBySlugAsync(std::string_view orgSlug, std::string_view appSlug,
                      graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::kAppBySlugDocument,
                    two("orgSlug", graphql::JVal(orgSlug), "appSlug", graphql::JVal(appSlug)), {},
                    std::move(cb));
  }
  /// The datacenters this deployment can place a new app in.
  ///
  /// `createApp`'s `datacenter` is required and PERMANENT -- an app is
  /// distributed on app_id, so its shard lands where the id says and moving it
  /// afterwards is a physical shard move. Read the accepted codes from here
  /// rather than hardcoding one.
  graphql::Json placeableDatacenters() const {
    return execUnwrap(gen::platform::kPlaceableDatacentersDocument, graphql::JVal{});
  }
  void placeableDatacentersAsync(graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::platform::kPlaceableDatacentersDocument, graphql::JVal{}, {},
                    std::move(cb));
  }
  graphql::Json forOrg(std::string_view orgSlug) const {
    return execUnwrap(gen::apps::kAppsForOrgDocument, one("orgSlug", graphql::JVal(orgSlug)));
  }
  void forOrgAsync(std::string_view orgSlug, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::kAppsForOrgDocument, one("orgSlug", graphql::JVal(orgSlug)), {},
                    std::move(cb));
  }
  graphql::Json marketplace() const {
    return execUnwrap(gen::apps::documentFor("MarketplaceApps"), graphql::JVal(), "MarketplaceApps");
  }
  void marketplaceAsync(graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::documentFor("MarketplaceApps"), graphql::JVal(), "MarketplaceApps",
                    std::move(cb));
  }
  /// Relay cursor pagination variant of marketplace().
  graphql::Json marketplaceConnection(const graphql::JVal& vars = graphql::JVal()) const {
    return execUnwrap(gen::apps::documentFor("AppsConnection"), vars, "AppsConnection");
  }
  void marketplaceConnectionAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::documentFor("AppsConnection"), vars, "AppsConnection", std::move(cb));
  }
  /// Routing tuple for an app: which game-api endpoint should serve it.
  /// Returns { appId, splitMode, deploymentTarget, gameApiUrl } fields from
  /// the app row; route gameplay to gameApiUrl when non-null.
  graphql::Json routeFor(std::string_view appId) const { return get(appId); }
  void routeForAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    getAsync(appId, std::move(cb));
  }
  graphql::Json create(const graphql::JVal& input) const {
    return execUnwrap(gen::apps::kCreateAppDocument, one("input", input));
  }
  void createAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::kCreateAppDocument, one("input", input), {}, std::move(cb));
  }
  /// Update an app's mutable fields (manage_apps). The updated app carries the safety log and
  /// age fields and `hasSafetyModerator`, as get() does.
  graphql::Json update(std::string_view appId, const graphql::JVal& input) const {
    return execUnwrap(gen::apps::kUpdateAppDocument,
                      two("appId", graphql::JVal(appId), "input", input));
  }
  void updateAsync(std::string_view appId, const graphql::JVal& input,
                   graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::kUpdateAppDocument,
                    two("appId", graphql::JVal(appId), "input", input), {}, std::move(cb));
  }
  graphql::Json archive(std::string_view appId) const {
    return execUnwrap(gen::apps::kArchiveAppDocument, one("appId", graphql::JVal(appId)));
  }
  void archiveAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::apps::kArchiveAppDocument, one("appId", graphql::JVal(appId)), {},
                    std::move(cb));
  }

  /// What the app's safety log (replay logging) records now, for the notice and the recording
  /// indicator a game shows its players; unset for an unknown app. Readable with the app's own
  /// app token, so a game reads it on its gameplay client when the player enters the app; an
  /// admin's change applies within about 15 seconds. ck-api v2.60.0.
  std::optional<AppRecording> recording(std::string_view appId) const {
    const graphql::Json app =
        execUnwrap(gen::apps::kAppRecordingDocument, one("appId", graphql::JVal(appId)));
    if (!app.isObject()) return std::nullopt;
    return AppRecording::fromJson(app["recording"]);
  }
  void recordingAsync(
      std::string_view appId,
      std::function<void(graphql::GraphQLOutcome, std::optional<AppRecording>)> cb) const {
    execUnwrapAsync(gen::apps::kAppRecordingDocument, one("appId", graphql::JVal(appId)), {},
                    [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                      std::optional<AppRecording> value;
                      if (out.ok() && out.data.isObject()) {
                        value = AppRecording::fromJson(out.data["recording"]);
                      }
                      cb(std::move(out), value);
                    });
  }

  /// Set the documents the app's players accept before playing (its rules, an addendum),
  /// replacing the list: documents not named stop being required, and a new version of one asks
  /// every player of the app again at their next mint or refresh. At most 10; ids may not reuse
  /// the platform's. An empty list requires none. Returns the list as stored. Requires
  /// manage_apps on the app.
  std::vector<LegalDocument> setRequiredDocuments(
      std::string_view appId, const std::vector<LegalDocument>& documents) const {
    return LegalDocument::listFromJson(
        execUnwrap(gen::apps::kSetAppRequiredDocumentsDocument, documentsVars(appId, documents)));
  }
  void setRequiredDocumentsAsync(
      std::string_view appId, const std::vector<LegalDocument>& documents,
      std::function<void(graphql::GraphQLOutcome, std::vector<LegalDocument>)> cb) const {
    execUnwrapAsync(gen::apps::kSetAppRequiredDocumentsDocument, documentsVars(appId, documents),
                    {}, [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                      std::vector<LegalDocument> value;
                      if (out.ok()) value = LegalDocument::listFromJson(out.data);
                      cb(std::move(out), std::move(value));
                    });
  }

 private:
  static graphql::JVal documentsVars(std::string_view appId,
                                     const std::vector<LegalDocument>& documents) {
    graphql::JArray list;
    list.reserve(documents.size());
    for (const auto& document : documents) {
      list.push_back(graphql::JVal::object({{"documentId", graphql::JVal(document.documentId)},
                                            {"version", graphql::JVal(document.version)},
                                            {"title", graphql::JVal(document.title)},
                                            {"url", graphql::JVal(document.url)}}));
    }
    graphql::JVal vars;
    vars["appId"] = appId;
    vars["documents"] = graphql::JVal(std::move(list));
    return vars;
  }
};

/// client.moderation() (also client.admin().moderation()) — an app's safety reports, for its
/// moderators: members of the
/// app's organization holding moderate_safety (the org's admins hold it). Identity session, sent
/// to the app's datacenter. Resolving a report deletes its preserved copy and releases the
/// legal hold its reported account got on deletion, if any; escalating it records the
/// CyberTipline submission and keeps the copy and the hold for a year.
class ModerationAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;

  /// The app's reports, newest first, with open CHILD_SAFETY reports ahead of the rest; only
  /// those with `status` if given. At most `first` (default 50, at most 200).
  graphql::Json reports(std::string_view appId,
                        std::optional<gen::SafetyReportStatus> status = std::nullopt,
                        std::optional<int> first = std::nullopt) const {
    return run(gen::moderation::kSafetyReportsOperationName, reportsVars(appId, status, first));
  }
  void reportsAsync(std::string_view appId, std::optional<gen::SafetyReportStatus> status,
                    std::optional<int> first, graphql::GraphQLCallback cb) const {
    runAsync(gen::moderation::kSafetyReportsOperationName, reportsVars(appId, status, first),
             std::move(cb));
  }

  /// Resolve an open report with what was decided and done (at most 1,000 characters).
  /// Resolving again changes nothing; an escalated report cannot be resolved (BAD_REQUEST).
  graphql::Json resolveReport(std::string_view appId, std::string_view reportId,
                              std::string_view outcome) const {
    return run(gen::moderation::kResolveSafetyReportOperationName,
               reportVars(appId, reportId, "outcome", outcome));
  }
  void resolveReportAsync(std::string_view appId, std::string_view reportId,
                          std::string_view outcome, graphql::GraphQLCallback cb) const {
    runAsync(gen::moderation::kResolveSafetyReportOperationName,
             reportVars(appId, reportId, "outcome", outcome), std::move(cb));
  }

  /// Record that an open report was submitted to NCMEC's CyberTipline under `ncmecReportId`.
  /// Again under the same id changes nothing; under another id is CONFLICT; a resolved report
  /// cannot be escalated (BAD_REQUEST).
  graphql::Json escalateReport(std::string_view appId, std::string_view reportId,
                               std::string_view ncmecReportId) const {
    return run(gen::moderation::kEscalateSafetyReportOperationName,
               reportVars(appId, reportId, "ncmecReportId", ncmecReportId));
  }
  void escalateReportAsync(std::string_view appId, std::string_view reportId,
                         std::string_view ncmecReportId, graphql::GraphQLCallback cb) const {
    runAsync(gen::moderation::kEscalateSafetyReportOperationName,
             reportVars(appId, reportId, "ncmecReportId", ncmecReportId), std::move(cb));
  }

 private:
  graphql::Json run(std::string_view op, const graphql::JVal& vars) const {
    return execUnwrap(gen::moderation::documentFor(op), vars, op);
  }
  void runAsync(std::string_view op, const graphql::JVal& vars,
                graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::moderation::documentFor(op), vars, op, std::move(cb));
  }
  static graphql::JVal reportsVars(std::string_view appId,
                                   std::optional<gen::SafetyReportStatus> status,
                                   std::optional<int> first) {
    graphql::JVal vars;
    vars["appId"] = appId;
    if (status) vars["status"] = gen::toString(*status);
    if (first) vars["first"] = *first;
    return vars;
  }
  static graphql::JVal reportVars(std::string_view appId, std::string_view reportId,
                                  std::string_view key, std::string_view value) {
    graphql::JVal vars;
    vars["appId"] = appId;
    vars["reportId"] = reportId;
    vars[key] = value;
    return vars;
  }
};

/// client.admin().appAccess() — access tiers + per-user grants.
class AppAccessAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;
  graphql::Json tiers(std::string_view appId) const {
    return execUnwrap(gen::appAccess::kAppAccessTiersDocument, one("appId", graphql::JVal(appId)));
  }
  void tiersAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kAppAccessTiersDocument, one("appId", graphql::JVal(appId)), {},
                    std::move(cb));
  }
  graphql::Json myAccess(std::string_view appId) const {
    return execUnwrap(gen::appAccess::kMyAppAccessDocument, one("appId", graphql::JVal(appId)));
  }
  void myAccessAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kMyAppAccessDocument, one("appId", graphql::JVal(appId)), {},
                    std::move(cb));
  }
  graphql::Json userAccessByApp(const graphql::JVal& vars) const {
    return execUnwrap(gen::appAccess::documentFor("AppUserAccessByApp"), vars, "AppUserAccessByApp");
  }
  void userAccessByAppAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::documentFor("AppUserAccessByApp"), vars, "AppUserAccessByApp",
                    std::move(cb));
  }
  /// Relay cursor pagination variant of userAccessByApp().
  graphql::Json userAccessConnection(const graphql::JVal& vars) const {
    return execUnwrap(gen::appAccess::documentFor("AppUserAccessConnection"), vars,
                      "AppUserAccessConnection");
  }
  void userAccessConnectionAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::documentFor("AppUserAccessConnection"), vars, "AppUserAccessConnection",
                    std::move(cb));
  }
  graphql::Json grantMemberCandidates(std::string_view appId) const {
    return execUnwrap(gen::appAccess::kAppGrantMemberCandidatesDocument,
                      one("appId", graphql::JVal(appId)));
  }
  void grantMemberCandidatesAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kAppGrantMemberCandidatesDocument,
                    one("appId", graphql::JVal(appId)), {}, std::move(cb));
  }
  graphql::Json runtimePermissions() const {
    return execUnwrap(gen::appAccess::kRuntimePermissionsDocument);
  }
  void runtimePermissionsAsync(graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kRuntimePermissionsDocument, graphql::JVal(), {},
                    std::move(cb));
  }
  graphql::Json createTier(const graphql::JVal& input) const {
    return execUnwrap(gen::appAccess::kCreateAccessTierDocument, one("input", input));
  }
  void createTierAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kCreateAccessTierDocument, one("input", input), {},
                    std::move(cb));
  }
  graphql::Json updateTier(std::string_view tierId, const graphql::JVal& input) const {
    return execUnwrap(gen::appAccess::kUpdateAccessTierDocument,
                      two("tierId", graphql::JVal(tierId), "input", input));
  }
  void updateTierAsync(std::string_view tierId, const graphql::JVal& input,
                       graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kUpdateAccessTierDocument,
                    two("tierId", graphql::JVal(tierId), "input", input), {}, std::move(cb));
  }
  graphql::Json archiveTier(std::string_view tierId) const {
    return execUnwrap(gen::appAccess::kArchiveAccessTierDocument,
                      one("tierId", graphql::JVal(tierId)));
  }
  void archiveTierAsync(std::string_view tierId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kArchiveAccessTierDocument,
                    one("tierId", graphql::JVal(tierId)), {}, std::move(cb));
  }
  graphql::Json grant(const graphql::JVal& input) const {
    return execUnwrap(gen::appAccess::kGrantAppAccessDocument, one("input", input));
  }
  void grantAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kGrantAppAccessDocument, one("input", input), {},
                    std::move(cb));
  }
  graphql::Json grantMine(std::string_view appId) const {
    return execUnwrap(gen::appAccess::kGrantMyAppAccessDocument,
                      one("appId", graphql::JVal(appId)));
  }
  void grantMineAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kGrantMyAppAccessDocument, one("appId", graphql::JVal(appId)),
                    {}, std::move(cb));
  }
  graphql::Json claimFree(std::string_view appId) const {
    return execUnwrap(gen::appAccess::kClaimFreeAppAccessDocument,
                      one("appId", graphql::JVal(appId)));
  }
  void claimFreeAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kClaimFreeAppAccessDocument, one("appId", graphql::JVal(appId)),
                    {}, std::move(cb));
  }
  graphql::Json revoke(std::string_view appId, std::string_view userId) const {
    return execUnwrap(gen::appAccess::kRevokeAppAccessDocument,
                      two("appId", graphql::JVal(appId), "userId", graphql::JVal(userId)));
  }
  void revokeAsync(std::string_view appId, std::string_view userId,
                   graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kRevokeAppAccessDocument,
                    two("appId", graphql::JVal(appId), "userId", graphql::JVal(userId)), {},
                    std::move(cb));
  }
  /// Suspend a player's access to an app until `until` (ISO-8601): a timed ban that
  /// lifts by itself. Until then their gameplay tokens are refused with
  /// ACCESS_SUSPENDED (graphql::accessRefusalOf() reads its `suspendedUntil`), and
  /// the tokens they hold for the app are deleted and their realtime sessions ended at
  /// once. `until` must be in the future and at most 365 days away; the player must
  /// have an access record. A replay with the same non-empty `idempotencyKey` and
  /// arguments returns the first result. Returns the access record, `suspendedUntil`
  /// set. Requires the `manage_access_tiers` app permission.
  graphql::Json suspend(std::string_view appId, std::string_view userId, std::string_view until,
                        std::string_view idempotencyKey = {}) const {
    return execUnwrap(gen::appAccess::kSuspendAppAccessDocument,
                      suspendVars(appId, userId, until, idempotencyKey));
  }
  void suspendAsync(std::string_view appId, std::string_view userId, std::string_view until,
                    std::string_view idempotencyKey, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kSuspendAppAccessDocument,
                    suspendVars(appId, userId, until, idempotencyKey), {}, std::move(cb));
  }
  /// Lift a player's suspension before it lapses (a no-op for a player who is not
  /// suspended). Returns the access record, `suspendedUntil` cleared. Requires
  /// `manage_access_tiers`.
  graphql::Json unsuspend(std::string_view appId, std::string_view userId) const {
    return execUnwrap(gen::appAccess::kUnsuspendAppAccessDocument,
                      two("appId", graphql::JVal(appId), "userId", graphql::JVal(userId)));
  }
  void unsuspendAsync(std::string_view appId, std::string_view userId,
                      graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kUnsuspendAppAccessDocument,
                    two("appId", graphql::JVal(appId), "userId", graphql::JVal(userId)), {},
                    std::move(cb));
  }
  /// Re-apply every player's tier keys that follow onto the app's world grid and
  /// rebuild the world grid's permissions. Tier changes made through this API already
  /// do it; call it after a change made another way. Requires `manage_access_tiers`.
  bool resyncTierGridPermissions(std::string_view appId) const {
    return execUnwrap(gen::appAccess::kResyncTierGridPermissionsDocument,
                      one("appId", graphql::JVal(appId)))
        .asBool();
  }
  void resyncTierGridPermissionsAsync(std::string_view appId,
                                      std::function<void(graphql::GraphQLOutcome, bool)> cb) const {
    execUnwrapAsync(gen::appAccess::kResyncTierGridPermissionsDocument,
                    one("appId", graphql::JVal(appId)), {},
                    [cb = std::move(cb)](graphql::GraphQLOutcome out) mutable {
                      bool value = false;
                      if (out.ok()) value = out.data.asBool();
                      cb(std::move(out), value);
                    });
  }

  // Tier features: feature keys an access tier grants. A ck-exec hub checks a player's with the
  // node API's players.features. The fields keep the game model's names
  // (gameModelDefineFeature, ...); they are served beside access tiers. All need manage_apps.

  /// Define (or re-describe) a feature key; idempotent on (appId, featureKey).
  graphql::Json defineFeature(const graphql::JVal& input) const {
    return execUnwrap(gen::appAccess::kDefineAppFeatureDocument, one("input", input));
  }
  void defineFeatureAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kDefineAppFeatureDocument, one("input", input), {},
                    std::move(cb));
  }
  /// The feature keys defined for an app.
  graphql::Json features(std::string_view appId) const {
    return execUnwrap(gen::appAccess::kAppFeaturesDocument, one("appId", graphql::JVal(appId)));
  }
  void featuresAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kAppFeaturesDocument, one("appId", graphql::JVal(appId)), {},
                    std::move(cb));
  }
  /// Grant a feature key to an access tier.
  graphql::Json grantTierFeature(const graphql::JVal& input) const {
    return execUnwrap(gen::appAccess::kGrantTierFeatureDocument, one("input", input));
  }
  void grantTierFeatureAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kGrantTierFeatureDocument, one("input", input), {},
                    std::move(cb));
  }
  /// Revoke a feature key from an access tier; true when a grant was removed.
  graphql::Json revokeTierFeature(const graphql::JVal& input) const {
    return execUnwrap(gen::appAccess::kRevokeTierFeatureDocument, one("input", input));
  }
  void revokeTierFeatureAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kRevokeTierFeatureDocument, one("input", input), {},
                    std::move(cb));
  }
  /// Tier-to-feature grants for an app, optionally for one tier.
  graphql::Json tierFeatures(std::string_view appId, std::string_view tierId = {}) const {
    return execUnwrap(gen::appAccess::kTierFeaturesDocument, tierFeatureVars(appId, tierId));
  }
  void tierFeaturesAsync(std::string_view appId, std::string_view tierId,
                         graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::appAccess::kTierFeaturesDocument, tierFeatureVars(appId, tierId), {},
                    std::move(cb));
  }

 private:
  static graphql::JVal suspendVars(std::string_view appId, std::string_view userId,
                                   std::string_view until, std::string_view idempotencyKey) {
    graphql::JVal vars;
    vars["appId"] = appId;
    vars["userId"] = userId;
    vars["until"] = until;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    return vars;
  }
  graphql::JVal tierFeatureVars(std::string_view appId, std::string_view tierId) const {
    graphql::JVal vars = one("appId", graphql::JVal(appId));
    if (!tierId.empty()) vars["tierId"] = tierId;
    return vars;
  }
};

/// client.admin().billing() — org wallet + per-app budgets.
class BillingAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;
  graphql::Json walletBalance(std::string_view orgId) const {
    return execUnwrap(gen::billing::kWalletBalanceDocument, one("orgId", graphql::JVal(orgId)));
  }
  void walletBalanceAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::billing::kWalletBalanceDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  graphql::Json walletTransactions(std::string_view orgId, int limit = 50, int offset = 0) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["limit"] = std::int64_t{limit};
    vars["offset"] = std::int64_t{offset};
    return execUnwrap(gen::billing::documentFor("WalletTransactions"), vars, "WalletTransactions");
  }
  void walletTransactionsAsync(std::string_view orgId, int limit, int offset,
                               graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["limit"] = std::int64_t{limit};
    vars["offset"] = std::int64_t{offset};
    execUnwrapAsync(gen::billing::documentFor("WalletTransactions"), vars, "WalletTransactions",
                    std::move(cb));
  }
  /// Relay cursor pagination variant of walletTransactions().
  graphql::Json walletTransactionsConnection(std::string_view orgId, int first = 50,
                                             std::string_view after = {}) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["first"] = std::int64_t{first};
    if (!after.empty()) vars["after"] = after;
    return execUnwrap(gen::billing::documentFor("WalletTransactionsConnection"), vars,
                      "WalletTransactionsConnection");
  }
  void walletTransactionsConnectionAsync(std::string_view orgId, int first, std::string_view after,
                                         graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["first"] = std::int64_t{first};
    if (!after.empty()) vars["after"] = after;
    execUnwrapAsync(gen::billing::documentFor("WalletTransactionsConnection"), vars, "WalletTransactionsConnection",
                    std::move(cb));
  }
  graphql::Json appBudget(std::string_view orgId, std::string_view appId) const {
    return execUnwrap(gen::billing::kAppBudgetDocument,
                      two("orgId", graphql::JVal(orgId), "appId", graphql::JVal(appId)));
  }
  void appBudgetAsync(std::string_view orgId, std::string_view appId,
                      graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::billing::kAppBudgetDocument,
                    two("orgId", graphql::JVal(orgId), "appId", graphql::JVal(appId)), {},
                    std::move(cb));
  }
  graphql::Json appBudgets(std::string_view orgId) const {
    return execUnwrap(gen::billing::kAppBudgetsDocument, one("orgId", graphql::JVal(orgId)));
  }
  void appBudgetsAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::billing::kAppBudgetsDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  /// monthlyLimitCents is a BigInt string of minor currency units.
  graphql::Json setAppBudget(std::string_view orgId, std::string_view appId,
                             std::string_view monthlyLimitCents) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["appId"] = appId;
    vars["monthlyLimitCents"] = monthlyLimitCents;
    return execUnwrap(gen::billing::kSetAppBudgetDocument, vars);
  }
  void setAppBudgetAsync(std::string_view orgId, std::string_view appId,
                         std::string_view monthlyLimitCents, graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["appId"] = appId;
    vars["monthlyLimitCents"] = monthlyLimitCents;
    execUnwrapAsync(gen::billing::kSetAppBudgetDocument, vars, {}, std::move(cb));
  }
  // NOTE (unified galaxy API, v13): the per-environment capacity billing-tier
  // catalogs (buddy/graphql/postgres) were retired with dedicated customer
  // environments.
};

/// client.admin().payments() — checkouts (wallet top-ups, plan purchases).
class PaymentsAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;
  /// Economy-sensitive: pass an idempotencyKey inside the input.
  graphql::Json createCheckout(const graphql::JVal& input) const {
    return execUnwrap(gen::payments::kCreateCheckoutDocument, one("input", input));
  }
  void createCheckoutAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::payments::kCreateCheckoutDocument, one("input", input), {},
                    std::move(cb));
  }
  graphql::Json capturePaypalCheckout(std::string_view orderId,
                                      std::string_view idempotencyKey = {}) const {
    graphql::JVal vars;
    vars["orderId"] = orderId;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    return execUnwrap(gen::payments::kCapturePaypalCheckoutDocument, vars);
  }
  void capturePaypalCheckoutAsync(std::string_view orderId, std::string_view idempotencyKey,
                                  graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orderId"] = orderId;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    execUnwrapAsync(gen::payments::kCapturePaypalCheckoutDocument, vars, {}, std::move(cb));
  }
  graphql::Json myCheckouts(int limit = 50, int offset = 0) const {
    graphql::JVal vars;
    vars["limit"] = std::int64_t{limit};
    vars["offset"] = std::int64_t{offset};
    return execUnwrap(gen::payments::documentFor("MyCheckouts"), vars, "MyCheckouts");
  }
  void myCheckoutsAsync(int limit, int offset, graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["limit"] = std::int64_t{limit};
    vars["offset"] = std::int64_t{offset};
    execUnwrapAsync(gen::payments::documentFor("MyCheckouts"), vars, "MyCheckouts", std::move(cb));
  }
  graphql::Json myCheckoutsConnection(int first = 50, std::string_view after = {}) const {
    graphql::JVal vars;
    vars["first"] = std::int64_t{first};
    if (!after.empty()) vars["after"] = after;
    return execUnwrap(gen::payments::documentFor("MyCheckoutsConnection"), vars, "MyCheckoutsConnection");
  }
  void myCheckoutsConnectionAsync(int first, std::string_view after,
                                  graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["first"] = std::int64_t{first};
    if (!after.empty()) vars["after"] = after;
    execUnwrapAsync(gen::payments::documentFor("MyCheckoutsConnection"), vars, "MyCheckoutsConnection",
                    std::move(cb));
  }
};

/// client.admin().quotas() — usage quotas at org/app scope.
class QuotasAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;
  graphql::Json forOrg(std::string_view orgId) const {
    return execUnwrap(gen::quotas::kQuotasForOrgDocument, one("orgId", graphql::JVal(orgId)));
  }
  void forOrgAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::quotas::kQuotasForOrgDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  graphql::Json forApp(std::string_view appId) const {
    return execUnwrap(gen::quotas::kQuotasForAppDocument, one("appId", graphql::JVal(appId)));
  }
  void forAppAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::quotas::kQuotasForAppDocument, one("appId", graphql::JVal(appId)), {},
                    std::move(cb));
  }
  graphql::Json effective(const graphql::JVal& vars) const {
    return execUnwrap(gen::quotas::kEffectiveQuotaDocument, vars);
  }
  void effectiveAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::quotas::kEffectiveQuotaDocument, vars, {}, std::move(cb));
  }
  /// Refusal text of set/setAsync for an input naming neither an app nor an org.
  static constexpr const char* kUnscopedSetRefusal =
      "quotas.set needs an appId or an orgId: the SDK sets app and org quotas only";
  /// Create or update a quota at an org or app scope (`appId` or `orgId`, optionally
  /// `tierId`); requires `manage_quotas` there. The SDK does not set platform-global
  /// rules: an input naming neither an app nor an org is refused before any request,
  /// blocking as a graphql::CrowdyError with code "INVALID_ARGUMENT" (an empty result
  /// in a CROWDY_NO_EXCEPTIONS build), async as an outcome with status
  /// Errc::InvalidArgument, kind Protocol and the refusal in `errorMessage`.
  graphql::Json set(const graphql::JVal& input) const {
    if (!scoped(input)) {
#ifndef CROWDY_NO_EXCEPTIONS
      throw graphql::CrowdyError("INVALID_ARGUMENT", kUnscopedSetRefusal);
#else
      return {};
#endif
    }
    return execUnwrap(gen::quotas::kSetQuotaDocument, one("input", input));
  }
  void setAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    if (!scoped(input)) {
      graphql::GraphQLOutcome out;
      out.status = Errc::InvalidArgument;
      out.kind = graphql::GraphQLErrorKind::Protocol;
      out.errorMessage = kUnscopedSetRefusal;
      deliverAsync(std::move(out), std::move(cb));
      return;
    }
    execUnwrapAsync(gen::quotas::kSetQuotaDocument, one("input", input), {}, std::move(cb));
  }
  graphql::Json remove(std::string_view quotaId) const {
    return execUnwrap(gen::quotas::kDeleteQuotaDocument, one("quotaId", graphql::JVal(quotaId)));
  }
  void removeAsync(std::string_view quotaId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::quotas::kDeleteQuotaDocument, one("quotaId", graphql::JVal(quotaId)), {},
                    std::move(cb));
  }

 private:
  static bool scoped(const graphql::JVal& input) {
    if (!input.isObject()) return false;
    for (const char* key : {"appId", "orgId"}) {
      auto it = input.obj().find(key);
      if (it == input.obj().end() || it->second.isNull()) continue;
      const std::string* s = it->second.asStringPtr();
      if (s == nullptr || !s->empty()) return true;
    }
    return false;
  }
};

// NOTE (unified galaxy API, v13): client.admin().environments() (dedicated
// customer environments) was removed — every app runs on the shared platform,
// and infrastructure provisioning moved to the separate infra-control-plane
// service.

/// client.admin().usage() — replication + GraphQL usage reporting.
class UsageAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;
  graphql::Json appSummary(const graphql::JVal& vars) const {
    return execUnwrap(gen::usage::kAppUsageSummaryDocument, vars);
  }
  void appSummaryAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::usage::kAppUsageSummaryDocument, vars, {}, std::move(cb));
  }
  /// The AppGraphqlOperations and OrgTokenOperations documents (0.98.0), under the names
  /// 0.98.0 gave them. The first has the argument `to` and each row's `calls`; the second
  /// was new. Generated from operations/usage/ since 0.98.1, the same bytes 0.98.0 wrote
  /// out here while the published schema did not carry Application API v2.97.0.
  static constexpr std::string_view kAppGraphqlOperationsDocument =
      gen::usage::kAppGraphqlOperationsDocument;
  static constexpr std::string_view kOrgTokenOperationsDocument =
      gen::usage::kOrgTokenOperationsDocument;

  /// The top GraphQL operations of an app, ranked by bytes (`appGraphqlOperations`). `vars`
  /// are the operation's own variables, sent as they are: `orgId`, `appId`, `since`, and
  /// optionally `limit` and, since 0.98.0, `to` (the end of the window; left out, now).
  ///
  /// SINCE 0.98.0 IT NEEDS APPLICATION API v2.97.0 (v2.85.0 before): each row also has
  /// `calls`, which an earlier Application API refuses with HTTP 400. Read `calls` for the
  /// number of calls: `totalOps` counts each call twice.
  graphql::Json appGraphqlOperations(const graphql::JVal& vars) const {
    return execUnwrap(kAppGraphqlOperationsDocument, vars);
  }
  void appGraphqlOperationsAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(kAppGraphqlOperationsDocument, vars, {}, std::move(cb));
  }

  /// What orgTokenOperations() takes beside the organization.
  struct OrgTokenOperationsOptions {
    /// Start of the window: an ISO 8601 time, or a duration back from now such as `15m` or
    /// `1h`. Required.
    std::string from;
    /// End of the window, exclusive (ISO 8601). Empty: now.
    std::string to;
    /// Only the calls made with this org token, one of the organization's, revoked or not.
    std::string orgTokenId;
    /// Only the calls that name this app, one of the organization's.
    std::string appId;
    /// True for a row for each operation in each minute. The window is then at most 24
    /// hours. Unset: one row for each operation.
    std::optional<bool> perMinute;
  };
  /// What your servers called with your org tokens (`orgTokenOperations`; 0.98.0,
  /// Application API v2.97.0): by operation, with the calls and the errors.
  /// `{ from, to, rows: [{ operationName, minute, calls, errors }], truncated }`. It takes
  /// a person's session with `view_usage` in the organization. An Application API before
  /// v2.97.0 has no such field and refuses it with HTTP 400.
  graphql::Json orgTokenOperations(std::string_view orgId, const OrgTokenOperationsOptions& options) const {
    return execUnwrap(kOrgTokenOperationsDocument, orgTokenOperationsVars(orgId, options));
  }
  void orgTokenOperationsAsync(std::string_view orgId, const OrgTokenOperationsOptions& options,
                               graphql::GraphQLCallback cb) const {
    execUnwrapAsync(kOrgTokenOperationsDocument, orgTokenOperationsVars(orgId, options), {}, std::move(cb));
  }
  // NOTE (unified galaxy API, v13): the per-environment usage rollups
  // (environmentSummary / environmentByApp / orgByEnvironment) were retired
  // with dedicated customer environments; usage is org/app-scoped.
  graphql::Json playerPulse(std::string_view orgId) const {
    return execUnwrap(gen::usage::kPlayerPulseDocument, one("orgId", graphql::JVal(orgId)));
  }
  void playerPulseAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::usage::kPlayerPulseDocument, one("orgId", graphql::JVal(orgId)), {},
                    std::move(cb));
  }
  /// Org-wide usage rollup for a window ("since" = ISO-8601 or relative like
  /// "7d"; defaults server-side to 7d).
  ///
  /// WHICH OF THESE BYTES YOU PAY FOR. The `*RecvBytes` fields are metered but
  /// are NOT counted toward Aggregate Data Volume, the monthly free-tier and
  /// overage measure -- that is egress only. The `*SendBytes` fields are the
  /// billable direction. All byte figures are wire bytes measured at the
  /// platform's network interface, including transport and network headers, and
  /// after any compression the service applies; they will not match a client's
  /// own counters (see replication::Connection::Stats).
  graphql::Json orgSummary(std::string_view orgId, std::string_view since = {}) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    if (!since.empty()) vars["since"] = since;
    return execUnwrap(
        "query OrgUsageSummary($orgId: BigInt!, $since: DateTime) {"
        " orgUsageSummary(orgId: $orgId, since: $since) {"
        " orgId replicationSendBytes replicationRecvBytes graphqlSendBytes graphqlRecvBytes"
        " totalOps } }",
        vars);
  }
  void orgSummaryAsync(std::string_view orgId, std::string_view since,
                       graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    if (!since.empty()) vars["since"] = since;
    execUnwrapAsync(
        "query OrgUsageSummary($orgId: BigInt!, $since: DateTime) {"
        " orgUsageSummary(orgId: $orgId, since: $since) {"
        " orgId replicationSendBytes replicationRecvBytes graphqlSendBytes graphqlRecvBytes"
        " totalOps } }",
        vars, {}, std::move(cb));
  }
  /// Projected month-end egress for one shared app vs its free allowance.
  graphql::Json appProjection(std::string_view orgId, std::string_view appId) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["appId"] = appId;
    return execUnwrap(
        "query AppUsageProjection($orgId: BigInt!, $appId: BigInt!) {"
        " appUsageProjection(orgId: $orgId, appId: $appId) {"
        " appId currentEgressBytes sufficientData daysElapsed projectedBytes"
        " freeAllowanceBytes projectedPctOfFree onTrackToExceed } }",
        vars);
  }
  void appProjectionAsync(std::string_view orgId, std::string_view appId,
                          graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["appId"] = appId;
    execUnwrapAsync(
        "query AppUsageProjection($orgId: BigInt!, $appId: BigInt!) {"
        " appUsageProjection(orgId: $orgId, appId: $appId) {"
        " appId currentEgressBytes sufficientData daysElapsed projectedBytes"
        " freeAllowanceBytes projectedPctOfFree onTrackToExceed } }",
        vars, {}, std::move(cb));
  }
  /// Org-level rollup of per-app usage projections.
  graphql::Json orgProjection(std::string_view orgId) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    return execUnwrap(
        "query OrgUsageProjection($orgId: BigInt!) {"
        " orgUsageProjection(orgId: $orgId) {"
        " sufficientData daysElapsed totalProjectedBytes totalFreeAllowanceBytes"
        " apps { appId appName currentEgressBytes projectedBytes onTrackToExceed } } }",
        vars);
  }
  void orgProjectionAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    execUnwrapAsync(
        "query OrgUsageProjection($orgId: BigInt!) {"
        " orgUsageProjection(orgId: $orgId) {"
        " sufficientData daysElapsed totalProjectedBytes totalFreeAllowanceBytes"
        " apps { appId appName currentEgressBytes projectedBytes onTrackToExceed } } }",
        vars, {}, std::move(cb));
  }

 private:
  static graphql::JVal orgTokenOperationsVars(std::string_view orgId, const OrgTokenOperationsOptions& options) {
    // What is not set is not sent: the Application API's own defaults then apply.
    graphql::JVal vars;
    vars["orgId"] = orgId;
    vars["from"] = options.from;
    if (!options.to.empty()) vars["to"] = options.to;
    if (!options.orgTokenId.empty()) vars["orgTokenId"] = options.orgTokenId;
    if (!options.appId.empty()) vars["appId"] = options.appId;
    if (options.perMinute) vars["perMinute"] = graphql::JVal(*options.perMinute);
    return vars;
  }
};

/// client.admin().sharedEnvironment() — publish-to-shared, runtime gating,
/// spend caps, auto-billing.
class SharedEnvironmentAPI : public detail::AdminDomain {
 public:
  using AdminDomain::AdminDomain;
  graphql::Json plans() const { return run("SharedEnvPlans", graphql::JVal()); }
  void plansAsync(graphql::GraphQLCallback cb) const {
    runAsync("SharedEnvPlans", graphql::JVal(), std::move(cb));
  }
  graphql::Json orgFreeAppQuota(std::string_view orgId) const {
    return run("OrgFreeAppQuota", one("orgId", graphql::JVal(orgId)));
  }
  void orgFreeAppQuotaAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    runAsync("OrgFreeAppQuota", one("orgId", graphql::JVal(orgId)), std::move(cb));
  }
  graphql::Json appSubscription(std::string_view appId) const {
    return run("AppSharedSubscription", one("appId", graphql::JVal(appId)));
  }
  void appSubscriptionAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    runAsync("AppSharedSubscription", one("appId", graphql::JVal(appId)), std::move(cb));
  }
  graphql::Json appRuntimeState(std::string_view appId) const {
    return run("AppRuntimeState", one("appId", graphql::JVal(appId)));
  }
  void appRuntimeStateAsync(std::string_view appId, graphql::GraphQLCallback cb) const {
    runAsync("AppRuntimeState", one("appId", graphql::JVal(appId)), std::move(cb));
  }
  graphql::Json orgAutoBilling(std::string_view orgId) const {
    return run("OrgAutoBilling", one("orgId", graphql::JVal(orgId)));
  }
  void orgAutoBillingAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    runAsync("OrgAutoBilling", one("orgId", graphql::JVal(orgId)), std::move(cb));
  }
  graphql::Json orgPaymentMethods(std::string_view orgId) const {
    return run("OrgPaymentMethods", one("orgId", graphql::JVal(orgId)));
  }
  void orgPaymentMethodsAsync(std::string_view orgId, graphql::GraphQLCallback cb) const {
    runAsync("OrgPaymentMethods", one("orgId", graphql::JVal(orgId)), std::move(cb));
  }
  graphql::Json publishApp(const graphql::JVal& input) const {
    return run("PublishAppToShared", one("input", input));
  }
  void publishAppAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    runAsync("PublishAppToShared", one("input", input), std::move(cb));
  }
  graphql::Json cancelSubscription(std::string_view appId,
                                   std::string_view idempotencyKey = {}) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    return run("CancelSharedSubscription", vars);
  }
  void cancelSubscriptionAsync(std::string_view appId, std::string_view idempotencyKey,
                               graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["appId"] = appId;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    runAsync("CancelSharedSubscription", vars, std::move(cb));
  }
  graphql::Json setSpendCaps(const graphql::JVal& input) const {
    return run("SetAppSpendCaps", one("input", input));
  }
  void setSpendCapsAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    runAsync("SetAppSpendCaps", one("input", input), std::move(cb));
  }
  graphql::Json setAutoBilling(const graphql::JVal& input) const {
    return run("SetAutoBilling", one("input", input));
  }
  void setAutoBillingAsync(const graphql::JVal& input, graphql::GraphQLCallback cb) const {
    runAsync("SetAutoBilling", one("input", input), std::move(cb));
  }
  graphql::Json setupPaymentMethod(std::string_view orgId,
                                   std::string_view idempotencyKey = {}) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    return run("SetupSharedPaymentMethod", vars);
  }
  void setupPaymentMethodAsync(std::string_view orgId, std::string_view idempotencyKey,
                               graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["orgId"] = orgId;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    runAsync("SetupSharedPaymentMethod", vars, std::move(cb));
  }
  graphql::Json removePaymentMethod(const graphql::JVal& vars) const {
    return run("RemoveSharedPaymentMethod", vars);
  }
  void removePaymentMethodAsync(const graphql::JVal& vars, graphql::GraphQLCallback cb) const {
    runAsync("RemoveSharedPaymentMethod", vars, std::move(cb));
  }
  /// ECONOMY-SENSITIVE: reserve realtime (UDP) capacity for a shared app
  /// (bytes/s, decimal: 1'000'000 = 1 MB/s; 0 clears the reservation). Pass an
  /// idempotencyKey.
  ///
  /// A reservation is a CAPACITY FLOOR, not a ceiling and not a rate-limit
  /// bypass. It obliges the platform to keep that much capacity provisioned for
  /// you by raising the fleet's autoscaling minimum; it does not cap what you may
  /// send, and traffic above the reserved rate is metered rather than refused.
  ///
  /// It buys capacity, NOT VOLUME: the monthly fee is charged in addition to
  /// metered usage and carries no data allowance. Reserving 5 MB/s does not make
  /// the first 5 MB/s free.
  ///
  /// Sold in two independent dimensions since 2026-09-01: realtime throughput
  /// (this mutation) and GraphQL operations/sec. Reserving one does not reserve
  /// the other. Read both back from App.reservedUdpBytesPerSec and
  /// App.reservedGraphqlOpsPerSec.
  graphql::Json setAppReservedThroughput(const graphql::JVal& input,
                                         std::string_view idempotencyKey = {}) const {
    graphql::JVal vars;
    vars["input"] = input;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    return execUnwrap(
        "mutation SetAppReservedThroughput($input: SetAppReservedThroughputInput!,"
        " $idempotencyKey: String) {"
        " setAppReservedThroughput(input: $input, idempotencyKey: $idempotencyKey) {"
        " app { appId } chargedCents } }",
        vars);
  }
  void setAppReservedThroughputAsync(const graphql::JVal& input, std::string_view idempotencyKey,
                                     graphql::GraphQLCallback cb) const {
    graphql::JVal vars;
    vars["input"] = input;
    if (!idempotencyKey.empty()) vars["idempotencyKey"] = idempotencyKey;
    execUnwrapAsync(
        "mutation SetAppReservedThroughput($input: SetAppReservedThroughputInput!,"
        " $idempotencyKey: String) {"
        " setAppReservedThroughput(input: $input, idempotencyKey: $idempotencyKey) {"
        " app { appId } chargedCents } }",
        vars, {}, std::move(cb));
  }

 private:
  graphql::Json run(std::string_view op, const graphql::JVal& vars) const {
    return execUnwrap(gen::sharedEnvironment::documentFor(op), vars, op);
  }
  void runAsync(std::string_view op, const graphql::JVal& vars,
                graphql::GraphQLCallback cb) const {
    execUnwrapAsync(gen::sharedEnvironment::documentFor(op), vars, op, std::move(cb));
  }
};

/// Aggregate accessor: client.admin().
class AdminAPI {
 public:
  /// `gameApps` points at the Game-API-plane grids domain (same instance as
  /// client.gameApps()), grouped here for discoverability like CrowdyJS's
  /// admin.grids.
  explicit AdminAPI(std::shared_ptr<graphql::GraphQLClient> management,
                    GameAppsAPI* gameApps = nullptr)
      : organizations_(management),
        managedPlayers_(management),
        fleetSessions_(management),
        apps_(management),
        appAccess_(management),
        billing_(management),
        payments_(management),
        quotas_(management),
        usage_(management),
        sharedEnvironment_(management),
        moderation_(management),
        grids_(gameApps) {}

  OrganizationsAPI& organizations() { return organizations_; }
  /// Org-managed players: the organization's own players and signing keys.
  ManagedPlayersAPI& managedPlayers() { return managedPlayers_; }
  /// Fleet sessions for the organization's own game servers: open, refresh and close, with
  /// the organization's org token as this client's bearer.
  FleetSessionsAPI& fleetSessions() { return fleetSessions_; }
  AppsAPI& apps() { return apps_; }
  AppAccessAPI& appAccess() { return appAccess_; }
  BillingAPI& billing() { return billing_; }
  PaymentsAPI& payments() { return payments_; }
  QuotasAPI& quotas() { return quotas_; }
  UsageAPI& usage() { return usage_; }
  SharedEnvironmentAPI& sharedEnvironment() { return sharedEnvironment_; }
  /// An app's safety reports, for its moderators (moderate_safety).
  ModerationAPI& moderation() { return moderation_; }
  /// App grids + grid runtime-permission administration (same instance as
  /// client.gameApps(); requires a per-game client / app token).
  GameAppsAPI& grids() { return *grids_; }

 private:
  OrganizationsAPI organizations_;
  ManagedPlayersAPI managedPlayers_;
  FleetSessionsAPI fleetSessions_;
  AppsAPI apps_;
  AppAccessAPI appAccess_;
  BillingAPI billing_;
  PaymentsAPI payments_;
  QuotasAPI quotas_;
  UsageAPI usage_;
  SharedEnvironmentAPI sharedEnvironment_;
  ModerationAPI moderation_;
  GameAppsAPI* grids_;
};

}  // namespace crowdy::domains
