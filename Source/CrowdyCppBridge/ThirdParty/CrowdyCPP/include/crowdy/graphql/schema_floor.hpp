#pragma once

#include <string>
#include <string_view>

#include "crowdy/graphql/graphql_client.hpp"
#include "crowdy/graphql/json.hpp"

/// Reading what an Application API answers a document that selects a field its schema does
/// not have yet (0.98.0; CrowdyJS `src/schema-floor.ts`).
///
/// A GraphQL server checks a whole document against its schema before it runs any of it, so
/// one newer field refuses the request: HTTP 400, with one error for each thing it does not
/// know, code `GRAPHQL_VALIDATION_FAILED`, and nothing done.
///
/// Almost every SDK call simply needs the Application API it was built against
/// (docs/compatibility.md). A call a game makes at run time must not stop working on a tier
/// whose API is one release behind for a field the game may not need, so such a call asks
/// with the field, and on exactly this refusal asks again without it
/// (VoxelsAPI::listByDistance and `completeThrough`).
namespace crowdy::graphql {

namespace detail {

/// Whether one entry of a refusal says exactly "this schema has no `field` on `type`".
inline bool isUnknownFieldEntry(std::string_view code, std::string_view message,
                                std::string_view sentence) {
  if (code != "GRAPHQL_VALIDATION_FAILED") return false;
  if (message.substr(0, sentence.size()) != sentence) return false;
  // graphql may add a suggestion after the sentence ("Did you mean ...?").
  return message.size() == sentence.size() || message[sentence.size()] == ' ';
}

}  // namespace detail

/// True when `outcome` is an Application API refusing a document for one reason alone: its
/// schema has no `field` on `type`. Every entry of the refusal must say exactly that (the
/// validation code, and graphql's own sentence for an unknown field), so a document refused
/// for anything else as well is not taken for this: asking again without the field would be
/// refused again. The refusal arrives as HTTP 400 with a JSON body; the same errors on a
/// 200 are read too. CrowdyJS `refusedOnlyForUnknownField`.
inline bool refusedOnlyForUnknownField(const GraphQLOutcome& outcome, std::string_view type,
                                       std::string_view field) {
  if (outcome.ok()) return false;
  std::string sentence = "Cannot query field \"";
  sentence.append(field).append("\" on type \"").append(type).append("\".");
  if (outcome.kind == GraphQLErrorKind::GraphQL) {
    if (outcome.errors.empty()) return false;
    for (const GraphQLErrorDetail& entry : outcome.errors) {
      if (!detail::isUnknownFieldEntry(entry.code, entry.message, sentence)) return false;
    }
    return true;
  }
  // A client that hands a 400 over as an HTTP failure: read the entries from its body.
  if (outcome.kind != GraphQLErrorKind::Http || outcome.httpStatus != 400) return false;
  const Json errors = Json::parse(outcome.body)["errors"];
  if (!errors.isArray() || errors.size() == 0) return false;
  bool only = true;
  errors.forEach([&](Json entry) {
    if (!detail::isUnknownFieldEntry(entry["extensions"]["code"].asStringView(),
                                     entry["message"].asStringView(), sentence))
      only = false;
  });
  return only;
}

}  // namespace crowdy::graphql
