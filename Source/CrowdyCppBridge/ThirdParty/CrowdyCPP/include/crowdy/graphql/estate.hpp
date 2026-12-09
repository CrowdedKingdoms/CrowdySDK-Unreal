#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

/// Bound on where a client may be MOVED to.
///
/// A move target arrives from the server — a WRONG_DATACENTER redirect, a
/// re-discovery answer, or a directed reconnect — over an authenticated TLS
/// connection, so this is not about whether the server is who it claims. It
/// bounds what a server may ASK for: one compromised instance must not be able
/// to walk an entire fleet's clients onto an origin outside the estate, which
/// would be far worse than the unbalanced fleet a redirect exists to fix.
///
/// Mirrors CrowdyJS's isSameEstate and whyNotFollow (src/estate.ts), including the
/// deliberate limit: the comparison is the last two dot-separated labels, not a
/// public-suffix lookup, so it is a bound rather than a proof of ownership.
///
/// THE ONE RULE FOR A SERVER-NAMED ADDRESS IS whyNotFollow() (0.96.0). A client is told
/// where to go by several voices: a WRONG_DATACENTER refusal, a re-discovery's answer (the
/// shared origin's, or one the caller's own callback passes on), and the address a token
/// refresh answers. Each moves the client's
/// requests, its subscription socket, or both, with the player's bearer token on them.
/// Every such path asks whyNotFollow() before it moves, so the paths cannot drift:
///
/// 1. The estate rule (isSameEstate): the address is on the site the client is on.
/// 2. The IP rule: when either host is an IP literal, the two are the same host.
/// 3. The scheme rule: a client on https or wss is not moved to http or ws, where its
///    token would travel in the clear.
/// 4. The host rule: the address's host is written in plain ASCII with no percent sign.
///    This file compares host strings and decodes nothing, and an HTTP stack may decode
///    `%2e` to a dot or turn a name outside ASCII into another one before it connects.
///    So such a host is refused and never decoded: what was compared is what is dialed.
///
/// A move names an address for requests and, sometimes, one for the socket. whyNotMove()
/// asks whyNotFollow() about both, and every path that moves a client calls it, so that
/// no path carries a copy of the rule of its own.
///
/// The addresses a caller configures (ClientConfig's own URLs) and GraphQLClient::setEndpoint
/// are the caller's word and are not asked about here. The answer of a caller's
/// re-discovery callback (ClientConfig::rediscover) IS asked about: CrowdyClient bounded it
/// to the estate before this rule existed, and it is most often a server's answer passed
/// on.
namespace crowdy::graphql {

namespace detail {

/// The scheme of an absolute URL in lower case, or empty.
inline std::string urlScheme(std::string_view url) {
  const std::size_t end = url.find("://");
  if (end == std::string_view::npos || end == 0) return {};
  std::string scheme(url.substr(0, end));
  std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  });
  return scheme;
}

/// The authority of an absolute URL (userinfo, host and port), or empty.
inline std::string_view urlAuthority(std::string_view url) {
  const std::size_t scheme = url.find("://");
  if (scheme == std::string_view::npos) return {};
  std::string_view rest = url.substr(scheme + 3);
  return rest.substr(0, rest.find_first_of("/?#"));
}

/// Whether a host, as estateHostname() gives it, is an IP address and not a name: a
/// bracketed IPv6 literal, or a host whose last label is a number. The second is wider
/// than four dotted decimals on purpose: resolvers also read `127.1`, `2130706433` and
/// `0x7f.0.0.1` as IPv4 addresses, and each of those has a numeric last label.
inline bool isIpLiteral(std::string_view host) {
  if (host.empty()) return false;
  if (host.front() == '[') return true;
  if (host.back() == '.') host.remove_suffix(1);
  const std::size_t dot = host.rfind('.');
  std::string_view last = dot == std::string_view::npos ? host : host.substr(dot + 1);
  if (last.empty()) return false;
  if (last.size() > 2 && last[0] == '0' && (last[1] == 'x' || last[1] == 'X')) {
    last.remove_prefix(2);
    return std::all_of(last.begin(), last.end(), [](char c) {
      return std::isxdigit(static_cast<unsigned char>(c)) != 0;
    });
  }
  return std::all_of(last.begin(), last.end(), [](char c) {
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
  });
}

/// Whether a host has an empty label: a leading dot, a trailing dot, or two dots in a row.
/// `ck.example.com.` names the same machine as `ck.example.com`, and its "last two labels"
/// are `com.`, which every other name with a trailing dot shares.
inline bool hasEmptyLabel(std::string_view host) {
  return host.empty() || host.front() == '.' || host.back() == '.' ||
         host.find("..") != std::string_view::npos;
}

}  // namespace detail

/// Lowercased hostname of an absolute URL, or nullopt when it will not parse.
inline std::optional<std::string> estateHostname(std::string_view url) {
  const std::size_t scheme = url.find("://");
  if (scheme == std::string_view::npos) return std::nullopt;
  std::string_view rest = url.substr(scheme + 3);

  // The authority ends at the first '/', '?' or '#'.
  std::size_t end = rest.size();
  for (std::size_t i = 0; i < rest.size(); ++i) {
    const char c = rest[i];
    if (c == '/' || c == '?' || c == '#') {
      end = i;
      break;
    }
  }
  std::string_view host = rest.substr(0, end);

  // Strip userinfo before the host, so a URL like wss://evil.com@ck.example.com
  // cannot present its userinfo as the host (or hide the real one). The LAST '@' of
  // the authority, as an HTTP client reads it: in https://a@b@host the host is `host`.
  const std::size_t at = host.rfind('@');
  if (at != std::string_view::npos) host = host.substr(at + 1);

  // An IPv6 literal keeps its brackets; otherwise a colon starts the port.
  if (!host.empty() && host.front() == '[') {
    const std::size_t close = host.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    host = host.substr(0, close + 1);
  } else {
    const std::size_t colon = host.find(':');
    if (colon != std::string_view::npos) host = host.substr(0, colon);
  }
  if (host.empty()) return std::nullopt;

  std::string lowered(host);
  std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](char c) {
    return static_cast<char>(
        std::tolower(static_cast<unsigned char>(c)));
  });
  return lowered;
}

/// True when `candidate` may be moved to from `current`.
///
/// Accepts an identical host, or two hosts sharing their last two labels
/// (`ck-api-or-4.prod.crowdedkingdoms.com` and `ck.prod.crowdedkingdoms.com`
/// both reduce to `crowdedkingdoms.com`). Refuses anything that will not parse,
/// rather than guessing.
/// A single-label host such as `localhost` matches only itself, which is what
/// keeps `localhost` from pairing with `otherhost` in local development.
///
/// AN IP LITERAL HAS NO SITE (0.96.0). "The last two labels" of `203.0.113.1` and of
/// `192.168.113.1` are both `113.1`, which put two unrelated machines on one estate.
/// When either host is an IP literal, the two must be the same host. The same holds for
/// a host with an empty label (a trailing dot): it matches only itself.
inline bool isSameEstate(std::string_view current, std::string_view candidate) {
  const auto a = estateHostname(current);
  const auto b = estateHostname(candidate);
  if (!a || !b) return false;
  if (*a == *b) return true;
  if (detail::isIpLiteral(*a) || detail::isIpLiteral(*b)) return false;
  if (detail::hasEmptyLabel(*a) || detail::hasEmptyLabel(*b)) return false;

  const auto site = [](const std::string& host) -> std::string {
    const std::size_t last = host.rfind('.');
    if (last == std::string::npos) return host;
    const std::size_t prior = host.rfind('.', last - 1);
    return prior == std::string::npos ? host : host.substr(prior + 1);
  };
  const std::string siteA = site(*a);
  // The `.` requirement is what refuses a lookalike: matching on a single label
  // would let ANY two-label pair agree, and matching without it would make a
  // bare host share an estate with every other bare host.
  return siteA == site(*b) && siteA.find('.') != std::string::npos;
}

/// Why the host of an address a server names cannot be trusted as it is written, as a
/// phrase, or nullopt when it can (0.96.1; the check itself is 0.96.0's, in whyNotFollow).
/// The host or port has a percent sign or a byte outside ASCII. The rules here compare host
/// strings and decode nothing, and an HTTP or WebSocket stack may decode `%2e` to a dot or
/// convert a name outside ASCII before it connects, so what was compared would not be what
/// is dialed. Such a host is refused and never decoded. One function, asked by both rules
/// that decide where a credential may go on a server's word: whyNotFollow (the player's
/// bearer) and domains::execGatewayRefusal (a hub connect token).
inline std::optional<std::string> whyHostNotPlain(std::string_view url) {
  for (const char c : detail::urlAuthority(url)) {
    if (c == '%' || static_cast<unsigned char>(c) >= 0x80) {
      return "its host has a percent sign or a character outside ASCII";
    }
  }
  return std::nullopt;
}

/// Why a client on `current` may not follow a server-named `candidate`, as a phrase for a
/// log line, or nullopt when it may (0.96.0). The one rule for every path that follows an
/// address a server names; see the top of this file.
///
/// - Either value is not an absolute URL: refused.
/// - `candidate` is not http, https, ws or wss: refused.
/// - `candidate` carries userinfo, a backslash, a space or a control character: refused.
///   No address the platform names has one, and HTTP stacks disagree about which host
///   such a URL means; this SDK's transports are whatever an engine injects.
/// - `candidate` has a percent sign or a byte outside ASCII in its host or port: refused,
///   to itself as well. `ck%2eevil.com` has one label here and two once libcurl has decoded
///   it, a percent-encoded label inside the estate is another name than the one compared,
///   a name outside ASCII is dialed as whatever the HTTP stack converts it to, and an IPv6
///   zone id (`[fe80::1%25eth0]`) names an interface of this machine. Nothing is decoded
///   to find out: no address the platform names has any of them.
/// - `candidate` is outside the estate of `current` (isSameEstate, which wants the same
///   host when either is an IP literal): refused.
/// - `current` is https or wss and `candidate` is http or ws: refused. A client on http
///   (local development) may follow an http address, and any client may follow an https
///   or wss one.
///
/// The phrase names no URL: the caller's log line names the addresses.
inline std::optional<std::string> whyNotFollow(std::string_view current,
                                               std::string_view candidate) {
  const auto secure = [](const std::string& scheme) { return scheme == "https" || scheme == "wss"; };
  const auto plain = [](const std::string& scheme) { return scheme == "http" || scheme == "ws"; };
  const std::string from = detail::urlScheme(current);
  const std::string to = detail::urlScheme(candidate);
  if (from.empty() || !estateHostname(current)) return "the endpoint in use is not an absolute URL";
  if (to.empty() || !estateHostname(candidate)) return "it is not an absolute URL";
  if (!secure(to) && !plain(to)) return "it is not an http or WebSocket address";
  if (detail::urlAuthority(candidate).find('@') != std::string_view::npos) {
    return "it carries credentials";
  }
  for (const char c : candidate) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7f || c == '\\') return "it has a character no address has";
  }
  if (auto why = whyHostNotPlain(candidate)) return why;
  if (!isSameEstate(current, candidate)) {
    return detail::isIpLiteral(*estateHostname(current)) ||
                   detail::isIpLiteral(*estateHostname(candidate))
               ? "it is another host, and an IP address is followed only to itself"
               : "it is outside this client's estate";
  }
  if (secure(from) && !secure(to)) return "it is not https or wss, and the endpoint in use is";
  return std::nullopt;
}

/// Whether a client on `current` may follow a server-named `candidate`: whyNotFollow()
/// found nothing.
inline bool mayFollow(std::string_view current, std::string_view candidate) {
  return !whyNotFollow(current, candidate).has_value();
}

/// Which address of a move was refused, and why (whyNotFollow's phrase).
struct RefusedMove {
  bool webSocket = false;  ///< the socket's address; false, the requests'
  std::string why;
};

/// Why a client on `current` may not make a server-named move, or nullopt when it may
/// (0.96.0). A move names an address for requests (`httpUrl`) and, when `wsUrl` is not
/// empty, one for the socket; the bearer goes to both, so both are asked about, and the
/// whole move is refused when either fails. Every path that moves a client on a server's
/// word calls this one function: CrowdyClient's moves, and the Studio mod runner's own
/// WRONG_DATACENTER handler, which moves a GraphQL client of its own.
inline std::optional<RefusedMove> whyNotMove(std::string_view current, std::string_view httpUrl,
                                             std::string_view wsUrl) {
  if (auto why = whyNotFollow(current, httpUrl)) return RefusedMove{false, std::move(*why)};
  if (!wsUrl.empty()) {
    if (auto why = whyNotFollow(current, wsUrl)) return RefusedMove{true, std::move(*why)};
  }
  return std::nullopt;
}

}  // namespace crowdy::graphql
