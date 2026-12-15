#pragma once

#include <limits>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "crowdy/graphql/errors.hpp"
#include "crowdy/graphql/json.hpp"

/// Internal to the GraphQL library; not an installed header.
namespace crowdy::graphql::detail {

/// Read one entry of a GraphQL `errors` array into a GraphQLErrorDetail.
///
/// ONE function because there are two callers — the HTTP client and the
/// subscription client — and they had drifted: the subscription path never read
/// `blame`, so the same refusal arriving over the websocket lost its
/// attribution. Two copies of a parser is two contracts, and the second one is
/// always the one nobody notices going stale.
///
/// `fallbackMessage` is the only thing the two callers legitimately differ on.
inline GraphQLErrorDetail readGraphQLError(Json entry, std::string_view fallbackMessage) {
  GraphQLErrorDetail detail;
  detail.message = entry["message"].asString(fallbackMessage);

  const Json extensions = entry["extensions"];
  detail.code = extensions["code"].asString();
  detail.remediation = extensions["remediation"].asString();
  detail.appId = extensions["appId"].asString();
  detail.appDatacenter = extensions["appDatacenter"].asString();
  detail.servedBy = extensions["servedBy"].asString();
  // An Application API older than v2.85.0 names only the gameApi* keys.
  detail.applicationApiUrl = extensions["applicationApiUrl"].isString()
                                 ? extensions["applicationApiUrl"].asString()
                                 : extensions["gameApiUrl"].asString();
  detail.applicationApiWsUrl = extensions["applicationApiWsUrl"].isString()
                                   ? extensions["applicationApiWsUrl"].asString()
                                   : extensions["gameApiWsUrl"].asString();
  detail.gameApiUrl = detail.applicationApiUrl;
  detail.gameApiWsUrl = detail.applicationApiWsUrl;
  detail.retryable = !extensions["retryable"].isBool() || extensions["retryable"].asBool();
  detail.blame = extensions["blame"].asString();
  // Guarded by isNumber() rather than taking asInt64's fallback: the fallback
  // would make an absent key indistinguishable from an explicit 0, which is the
  // one distinction this field exists to preserve.
  const Json retryAfterMs = extensions["retryAfterMs"];
  if (retryAfterMs.isNumber()) {
    // A number past int64 (an unsigned one, or a real such as 1e300) reads as the largest or
    // the smallest int64, never as whatever a conversion out of range would leave: this is
    // a server's hint, and what waits on it bounds it next (crowdy::retryWaitMs).
    const double asked = retryAfterMs.asDouble();
    detail.retryAfterMs = asked >= 9.0e18    ? std::numeric_limits<std::int64_t>::max()
                          : asked <= -9.0e18 ? std::numeric_limits<std::int64_t>::min()
                                             : retryAfterMs.asInt64();
  }
  const Json httpStatus = extensions["httpStatus"];
  if (httpStatus.isNumber()) detail.httpStatus = static_cast<int>(httpStatus.asInt64());
  detail.cause = extensions["cause"].asString();
  const Json ownedByCaller = extensions["ownedByCaller"];
  if (ownedByCaller.isBool()) detail.ownedByCaller = ownedByCaller.asBool();
  detail.suspendedUntil = extensions["suspendedUntil"].asString();
  detail.blockedUntil = extensions["blockedUntil"].asString();
  detail.reason = extensions["reason"].asString();
  // A place in the sign-in line (Application API v2.99.0). Each part is kept only when it is
  // what it should be: the ticket is sent back, and the line's name may be shown.
  const Json queue = extensions["queue"];
  if (queue.isObject()) {
    const Json ticket = queue["ticket"];
    if (ticket.isString() && isQueueTicket(ticket.asString())) detail.queueTicket = ticket.asString();
    const auto count = [](Json value) -> std::optional<std::int64_t> {
      if (!value.isNumber()) return std::nullopt;
      const double asked = value.asDouble();
      if (!(asked >= 0)) return 0;  // a negative, or not a number
      return asked >= 9.0e18 ? std::numeric_limits<std::int64_t>::max() : value.asInt64();
    };
    detail.queuePlace = count(queue["place"]);
    detail.queueEstimatedWaitMs = count(queue["estimatedWaitMs"]);
    const Json line = queue["line"];
    if (line.isString() && isSignInLineName(line.asString())) detail.queueLine = line.asString();
  }
  const Json newChallenge = extensions["newChallenge"];
  if (newChallenge.isBool()) detail.newChallenge = newChallenge.asBool();
  detail.requiredMicrousd = extensions["requiredMicrousd"].asString();
  detail.spendableMicrousd = extensions["spendableMicrousd"].asString();
  detail.country = extensions["country"].asString();
  detail.limit = extensions["limit"].asString();
  const Json limitValue = extensions["max"];
  if (limitValue.isNumber()) detail.limitValue = limitValue.asInt64();
  const Json missing = extensions["missingDocuments"];
  if (missing.isArray()) {
    missing.forEach([&detail](Json document) {
      MissingLegalDocument item;
      item.documentId = document["documentId"].asString();
      item.version = document["version"].asString();
      if (document["appId"].ok() && !document["appId"].isNull()) {
        item.appId = document["appId"].asBigIntString();
      }
      detail.missingDocuments.push_back(std::move(item));
    });
  }

  const Json path = entry["path"];
  if (path.isArray()) {
    path.forEach([&detail](Json segment) {
      if (!detail.path.empty()) detail.path += '.';
      detail.path += segment.isString() ? segment.asString()
                                        : std::to_string(segment.asInt64());
    });
  }
  return detail;
}

}  // namespace crowdy::graphql::detail
