#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

/// Finding another endpoint when the one you hold has stopped answering.
///
/// Under direct connect `gameApiUrl` names ONE ck-api instance, which is what
/// keeps gameplay off the shared balancer. The cost is that a client is pinned:
/// when that instance goes away, retrying its hostname can never recover, and
/// the symptom is a session that connects and then carries nothing. Re-discovery
/// asks something that does NOT die with it — the shared origin — where to go.
///
/// Mirrors CrowdyJS src/rediscover.ts and src/bootstrap-rediscover.ts.
namespace crowdy::graphql {

/// The longest the default re-discovery question waits for the shared origin, in
/// milliseconds (0.96.0; CrowdyJS's REDISCOVER_PROBE_TIMEOUT_MS, CrowdyPy's the same), or
/// the client's own timeout when that is shorter. It runs on the thread of a request that
/// has just failed, which has already waited its own timeout; the question is one small
/// query, and the shared origin either answers it quickly or is in no state to say where
/// to go.
inline constexpr long kRediscoverProbeTimeoutMs = 10'000;

/// A re-discovery answer. Empty fields mean "no answer", not "clear the URL".
struct RediscoveredEndpoint {
  std::string httpUrl;
  std::string wsUrl;

  bool empty() const { return httpUrl.empty() && wsUrl.empty(); }
};

/// Given the app being played (may be empty), where should the client go?
///
/// MUST NOT throw and MUST NOT block indefinitely. Returning an empty result
/// leaves the client on its current endpoint with its normal retry, which is
/// strictly better than failing out of a reconnect path.
using RediscoverFn = std::function<RediscoveredEndpoint(const std::string&)>;

/// Serialises re-discovery so concurrent triggers share one attempt.
///
/// Coalescing is not an optimisation. Several things notice a dead endpoint at
/// once — the subscription socket, the UDP watchdog, a failed request — and
/// without this they would each ask, then each apply a possibly different
/// answer, moving the client repeatedly while it is already struggling.
class RediscoverCoordinator {
 public:
  /// Consecutive failures before re-discovery is worth trying. Matches
  /// CrowdyJS's rediscoverAfterFailures default: a single blip is what ordinary
  /// reconnect backoff is for, and moving on the first one would relocate
  /// clients across a datacenter on any transient loss.
  static constexpr int kDefaultAfterFailures = 3;

  void setCallback(RediscoverFn fn) {
    std::lock_guard lock(mutex_);
    callback_ = std::move(fn);
  }

  bool hasCallback() const {
    std::lock_guard lock(mutex_);
    return static_cast<bool>(callback_);
  }

  /// Run re-discovery unless another caller already is. Returns the answer, or
  /// an empty result when there is no callback, one is already running, or the
  /// callback declined or failed. `ran` (0.96.0), when given, says whether this
  /// call asked: false when there is no callback or another caller's attempt is
  /// in flight, which is how a caller tells "nobody could say" from "somebody
  /// else is asking".
  RediscoveredEndpoint attempt(const std::string& appId, bool* ran = nullptr) {
    if (ran) *ran = false;
    RediscoverFn callback;
    {
      std::lock_guard lock(mutex_);
      if (inFlight_) return {};
      if (!callback_) return {};
      callback = callback_;
      inFlight_ = true;
    }
    if (ran) *ran = true;
    RediscoveredEndpoint result;
#ifndef CROWDY_NO_EXCEPTIONS
    // A throwing callback must not escape into a reconnect path: the caller is
    // already handling a failure and has nowhere to put a second one.
    try {
      result = callback(appId);
    } catch (...) {
      result = {};
    }
#else
    result = callback(appId);
#endif
    {
      std::lock_guard lock(mutex_);
      inFlight_ = false;
    }
    return result;
  }

 private:
  mutable std::mutex mutex_;
  RediscoverFn callback_;
  bool inFlight_ = false;
};

/// The address a URL names, for telling two URLs of one server apart from two servers: the
/// host in lower case, with the port when it is not the scheme's own (80 for http and ws, 443
/// for https and wss). The scheme, userinfo, path and query are dropped, so an instance's
/// `https://` and `wss://` URLs give one key. A value without a scheme is read as
/// `host[:port][/path]`. Empty when there is no host.
inline std::string addressKey(std::string_view url) {
  std::string_view scheme;
  const std::size_t schemeEnd = url.find("://");
  if (schemeEnd != std::string_view::npos) {
    scheme = url.substr(0, schemeEnd);
    url.remove_prefix(schemeEnd + 3);
  }
  const std::size_t end = url.find_first_of("/?#");
  if (end != std::string_view::npos) url = url.substr(0, end);
  // Userinfo is not part of the address, and must not pass for the host.
  const std::size_t at = url.rfind('@');
  if (at != std::string_view::npos) url.remove_prefix(at + 1);

  std::string_view host = url;
  std::string_view port;
  if (!host.empty() && host.front() == '[') {
    // An IPv6 literal keeps its brackets; a port follows the closing one.
    const std::size_t close = host.find(']');
    if (close == std::string_view::npos) return {};
    if (close + 1 < host.size() && host[close + 1] == ':') port = host.substr(close + 2);
    host = host.substr(0, close + 1);
  } else {
    const std::size_t colon = host.find(':');
    if (colon != std::string_view::npos) {
      port = host.substr(colon + 1);
      host = host.substr(0, colon);
    }
  }
  if (host.empty()) return {};

  const auto lower = [](std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) {
      return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return out;
  };
  const std::string lowScheme = lower(scheme);
  const bool secure = lowScheme == "https" || lowScheme == "wss";
  const bool plain = lowScheme == "http" || lowScheme == "ws";
  std::string key = lower(host);
  if (!port.empty() && !(secure && port == "443") && !(plain && port == "80")) {
    key.push_back(':');
    key.append(port);
  }
  return key;
}

/// The addresses a client could not reach lately (0.96.0, cks-minecraft-mod MC-42), so that a
/// re-discovery answer naming one of them is not followed.
///
/// Measured after the incident of 2026-12-01, with both instance names of a datacenter
/// unreachable: re-discovery moved one client of 64, onto the other unreachable name, and
/// for the rest the shared origin's answer named an address the client had just failed to
/// reach or the one it was on. The shared origin names what it believes is serving; the
/// client is the one that knows what it could not reach from where it runs.
///
/// Bounded and short-lived on purpose: at most kMaxAddresses, each forgotten kForgetAfterMs
/// after it was last reported, because an address that did not answer a few minutes ago may
/// be a restarted instance now. Thread-safe. Times are milliseconds on any monotonic clock.
class UnreachableAddresses {
 public:
  static constexpr std::size_t kMaxAddresses = 8;
  static constexpr std::int64_t kForgetAfterMs = 5 * 60 * 1000;

  /// Remember the address `url` names, as of `nowMs`. Reported again, its time starts again.
  /// When the list is full the one reported longest ago makes room.
  void remember(std::string_view url, std::int64_t nowMs) {
    const std::string key = addressKey(url);
    if (key.empty()) return;
    std::lock_guard lock(mutex_);
    pruneLocked(nowMs);
    for (Entry& entry : entries_) {
      if (entry.key == key) {
        entry.atMs = nowMs;
        return;
      }
    }
    if (entries_.size() >= kMaxAddresses) {
      auto oldest = std::min_element(
          entries_.begin(), entries_.end(),
          [](const Entry& a, const Entry& b) { return a.atMs < b.atMs; });
      entries_.erase(oldest);
    }
    entries_.push_back(Entry{key, nowMs});
  }

  /// Whether the address `url` names was reported within kForgetAfterMs before `nowMs`.
  bool contains(std::string_view url, std::int64_t nowMs) const {
    const std::string key = addressKey(url);
    if (key.empty()) return false;
    std::lock_guard lock(mutex_);
    for (const Entry& entry : entries_) {
      if (entry.key == key) return nowMs - entry.atMs < kForgetAfterMs;
    }
    return false;
  }

  /// Forget the address `url` names: it answered.
  void forget(std::string_view url) {
    const std::string key = addressKey(url);
    std::lock_guard lock(mutex_);
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const Entry& entry) { return entry.key == key; }),
                   entries_.end());
  }

  /// How many addresses are remembered as of `nowMs`.
  std::size_t size(std::int64_t nowMs) const {
    std::lock_guard lock(mutex_);
    return static_cast<std::size_t>(
        std::count_if(entries_.begin(), entries_.end(),
                      [&](const Entry& entry) { return nowMs - entry.atMs < kForgetAfterMs; }));
  }

 private:
  struct Entry {
    std::string key;
    std::int64_t atMs = 0;
  };

  void pruneLocked(std::int64_t nowMs) {
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const Entry& entry) {
                                    return nowMs - entry.atMs >= kForgetAfterMs;
                                  }),
                   entries_.end());
  }

  mutable std::mutex mutex_;
  std::vector<Entry> entries_;
};

}  // namespace crowdy::graphql
