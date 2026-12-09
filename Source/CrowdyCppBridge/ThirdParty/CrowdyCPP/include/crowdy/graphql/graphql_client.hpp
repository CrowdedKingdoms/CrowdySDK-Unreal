#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "crowdy/core/result.hpp"
#include "crowdy/graphql/async_scope.hpp"
#include "crowdy/graphql/auth_state.hpp"
#include "crowdy/graphql/cancel.hpp"
#include "crowdy/graphql/datacenter_redirect.hpp"
#include "crowdy/graphql/dispatcher.hpp"
#include "crowdy/graphql/errors.hpp"
#include "crowdy/graphql/http.hpp"
#include "crowdy/graphql/json.hpp"

/// GraphQL-over-HTTP client. One per CrowdyClient, sharing that client's
/// AuthState so HTTP auth never drifts.
namespace crowdy::graphql {

struct GraphQLClientConfig {
  std::string endpoint;  ///< full URL of the /graphql endpoint
  long timeoutMs = 60000;
  /// The largest response body accepted, decompressed (0.85.0); a larger one fails with
  /// Errc::ResponseTooLarge (GraphQLErrorKind::Protocol) before it is parsed.
  std::size_t maxResponseBytes = kDefaultMaxResponseBytes;
  /// How long each request waits for a connection, apart from timeoutMs (0.96.0; 5 seconds
  /// by default, 0 for none of its own): HttpRequest::connectTimeoutMs.
  long connectTimeoutMs = kDefaultConnectTimeoutMs;
};

/// Which failure a GraphQLOutcome represents (None when it succeeded). The
/// blocking request() maps each of these onto the matching CrowdyError; the
/// async path leaves them as data so callers branch on the code. Cancelled
/// (0.62.0) is the caller's own CancelToken, never a server or network fault.
enum class GraphQLErrorKind { None, Http, GraphQL, Protocol, Network, Timeout, Cancelled };

/// Per-request options: CrowdyJS's `{ signal }`.
struct RequestOptions {
  /// Cancel the request from any thread (see CancelToken). The client's timeout
  /// still applies; a token never replaces it.
  std::optional<CancelToken> cancel;
  /// Send this request to this GraphQL endpoint, whatever the client's own endpoint is by
  /// then (0.96.0); empty, the client's. For a request that is sent again and must go where
  /// its first send went: PortalAPI::refresh sends a lost refresh again this way, with the
  /// token it still holds. A WRONG_DATACENTER refusal is still followed once, to the
  /// endpoint the client moved to. Its outcome counts toward the unreachable count only
  /// while this is still the client's endpoint.
  ///
  /// The `= {}` keeps `RequestOptions{token}`, which callers wrote while this struct had
  /// one member, free of -Wmissing-field-initializers.
  std::string endpoint = {};
  /// Send this request with this Bearer token in place of the client's own, which is left
  /// as it is (0.98.0; CrowdyJS `GraphQLRequestOptions.bearer`). Empty: the client's own.
  /// For a server that holds its players' app tokens and reads for one of them
  /// (FleetSessionsAPI::readPlayer): one request, no second client. Nothing is stored, the
  /// client's AuthState is not touched, and a WRONG_DATACENTER refusal that is followed
  /// sends the request again with this same token. Keep it out of logs, as any token.
  std::string bearer = {};
};

/// Non-throwing result of an operation, the async twin of request(). ok() means
/// the server returned data with no GraphQL errors; otherwise `kind` and the
/// matching fields describe the failure.
struct GraphQLOutcome {
  Status status;                            ///< Ok, or an Errc describing the failure
  GraphQLErrorKind kind = GraphQLErrorKind::None;
  Json data;                                ///< the `data` value when ok()
  std::vector<GraphQLErrorDetail> errors;   ///< server GraphQL errors (kind == GraphQL)
  int httpStatus = 0;                       ///< HTTP status code of the response
  std::string errorMessage;                 ///< protocol/network/timeout detail
  std::string body;                         ///< raw response body (kind == Http)

  bool ok() const { return status.ok() && kind == GraphQLErrorKind::None; }
};

using GraphQLCallback = std::function<void(GraphQLOutcome)>;

/// What a request's failure says when the endpoint answered with an HTTP redirect (0.98.0;
/// CrowdyJS `REDIRECT_NOT_FOLLOWED`). THE SDK FOLLOWS NO REDIRECT ON ANY TRANSPORT: the
/// Application API answers a request itself and names another address only in a refusal
/// the client reads (WRONG_DATACENTER, followed inside the estate), so a redirect comes
/// from something between the client and the API, and following it would send the
/// request's body and its Bearer token to wherever it names. A 3xx is therefore a failure
/// of kind GraphQLErrorKind::Http with the 3xx as `httpStatus` and this text as `body` and
/// `errorMessage`. It never names where the redirect pointed, and what the answer carried
/// is not read: a 3xx with a GraphQL body is not a refusal to act on.
///
/// The default transports follow none (http_curl.cpp, websocket_curl.cpp). A TRANSPORT YOU
/// SUPPLY (IHttpTransport, IAsyncHttpTransport, IWebSocketTransport) MUST NOT FOLLOW ONE
/// EITHER: hand the 3xx back as the response it is. The client cannot see a redirect that
/// a transport followed by itself: it sees only the last answer.
inline constexpr std::string_view kRedirectNotFollowed =
    "the endpoint answered with a redirect, which the SDK does not follow: a request and its "
    "Bearer token go only to the address the client was given or one the Application API "
    "named. Check the URL the client was given (its scheme, host and path).";

/// Whether a failed request got no answer from the Application API at all (0.96.0): it
/// failed on the network, it timed out, what came back was not GraphQL (a body that does
/// not parse or carries neither data nor errors, unless it was over the response limit), or
/// a gateway in front of the API answered 502, 503 or 504 with no GraphQL errors in the
/// body. A refusal is an answer, PLATFORM_BUSY included and whatever HTTP status it came
/// with, and so is any other HTTP status and the caller's own cancellation.
///
/// CrowdyJS's gotNoAnswer and CrowdyPy's got_no_answer; change the three together. It is
/// the rule for three things: the requests in a row an endpoint did not answer
/// (GraphQLClient::setUnreachableHandler), a realtime-server assignment that is worth one
/// re-discovery, and the one mutation the SDK sends again (PortalAPI::refresh). Narrower
/// than detail::isDroppedRead, which also reads a busy refusal and any 5xx again.
inline bool gotNoAnswer(const GraphQLOutcome& outcome) {
  switch (outcome.kind) {
    case GraphQLErrorKind::Network:
    case GraphQLErrorKind::Timeout:
      return true;
    case GraphQLErrorKind::Protocol:
      return outcome.status.code != Errc::ResponseTooLarge;
    case GraphQLErrorKind::Http:
      return outcome.httpStatus == 502 || outcome.httpStatus == 503 || outcome.httpStatus == 504;
    case GraphQLErrorKind::None:
    case GraphQLErrorKind::GraphQL:
    case GraphQLErrorKind::Cancelled:
      break;
  }
  return false;
}

#ifndef CROWDY_NO_EXCEPTIONS
/// Throw what GraphQLClient::request() throws for this failed outcome (0.96.0): for code
/// that makes its attempts with requestOutcome() and reports the last one as request()
/// would (PortalAPI::refresh, which sends a lost refresh again). Call it only when
/// !outcome.ok().
[[noreturn]] void throwOutcome(const GraphQLOutcome& outcome);
#endif

/// What the request path tells its unreachable handler (0.96.0): the endpoint a run of
/// requests did not reach.
struct UnreachableEndpoint {
  /// The GraphQL endpoint those requests were sent to, which was still the client's when the
  /// last of them failed.
  std::string endpoint;
  /// How many requests in a row got no answer from it.
  int failures = 0;
  /// The transport's account of the last one ("Could not resolve hostname"), one line.
  std::string lastError;
};

using UnreachableHandler = std::function<void(const UnreachableEndpoint&)>;

/// What a failed outcome says of why (0.95.0): the first GraphQL error's code and message,
/// the first `retryAfterMs` any of its errors names, or the transport's account when the
/// API gave no answer of its own. `error` is the outcome's Errc (Rejected for a refusal).
/// An outcome that is ok() gives a failure that has not failed(). What the API sent is
/// bounded (crowdy::bounded): the wait to kMaxRetryAfterWaitMs, the code and the message in
/// length and to one line.
inline ApiFailure apiFailureOf(const GraphQLOutcome& out) {
  ApiFailure why;
  if (out.ok()) return why;
  why.error = out.status.ok() ? Errc::Rejected : out.status.code;
  if (!out.errors.empty()) {
    why.code = out.errors.front().code;
    why.message = out.errors.front().message;
    for (const GraphQLErrorDetail& error : out.errors) {
      if (error.retryAfterMs && *error.retryAfterMs > 0) {
        why.retryAfterMs = *error.retryAfterMs;
        break;
      }
    }
  } else if (!out.errorMessage.empty()) {
    why.message = out.errorMessage;
  } else if (out.httpStatus != 0) {
    why.message = "HTTP " + std::to_string(out.httpStatus);
  }
  return bounded(std::move(why));
}

/// The answer to a REST call on the API origin (`getAsync`): the HTTP status and body
/// whatever the status, or a transport failure (`Errc::Timeout`, `Cancelled`,
/// `ResponseTooLarge`, `SocketError`) with `errorMessage`.
using HttpCallback = std::function<void(HttpOutcome)>;

/// A response another transport received, as GraphQLClient reads its own: the `data`
/// value, the GraphQL errors with their extensions, or an HTTP or malformed answer. A
/// body over `maxBodyBytes` is refused unparsed (Errc::ResponseTooLarge, 0.85.0).
GraphQLOutcome interpretResponse(int httpStatus, const std::string& body,
                                 std::size_t maxBodyBytes = kDefaultMaxResponseBytes);

/// The JSON POST body GraphQLClient sends: `query`, then `variables` and `operationName`
/// when given.
std::string requestBody(std::string_view document, const JVal& variables,
                        std::string_view operationName = {});

class GraphQLClient {
 public:
  GraphQLClient(GraphQLClientConfig config, std::shared_ptr<IHttpTransport> transport,
                std::shared_ptr<AuthState> auth)
      : config_(std::move(config)),
        endpoint_(config_.endpoint),
        transport_(std::move(transport)),
        auth_(std::move(auth)) {}
  ~GraphQLClient() { close(); }

  GraphQLClient(const GraphQLClient&) = delete;
  GraphQLClient& operator=(const GraphQLClient&) = delete;

  /// Execute an operation and return the `data` value. Blocking.
#ifndef CROWDY_NO_EXCEPTIONS
  /// Throws CrowdyHttpError / CrowdyGraphQLError / CrowdyNetworkError /
  /// CrowdyTimeoutError / CrowdyProtocolError. Prefer requestAsync in engines.
#else
  /// Exception-disabled compatibility path: returns an invalid Json on any
  /// HTTP/GraphQL/protocol/transport failure. Prefer requestAsync when the
  /// typed failure details are required.
#endif
  Json request(std::string_view document, const JVal& variables = JVal(),
               std::string_view operationName = {});
  /// request() with options. A cancelled request throws CrowdyCancelledError
  /// (returns an invalid Json without exceptions).
  Json request(std::string_view document, const JVal& variables,
               std::string_view operationName, const RequestOptions& options);

  /// Execute an operation and return the whole outcome. Blocking, and it never
  /// throws, in either build: the same failure details request() throws (or, without
  /// exceptions, discards), for a caller that branches on them inline.
  GraphQLOutcome requestOutcome(std::string_view document, const JVal& variables = JVal(),
                                std::string_view operationName = {});
  GraphQLOutcome requestOutcome(std::string_view document, const JVal& variables,
                                std::string_view operationName,
                                const RequestOptions& options);

  /// Execute an operation without blocking or throwing. `cb` is invoked once
  /// with the outcome. When an async transport is set the request runs on it;
  /// otherwise it falls back to the synchronous transport inline. When a
  /// Dispatcher is set the callback is delivered from Dispatcher::drain(),
  /// otherwise inline on whatever thread the transport completed on.
  void requestAsync(std::string_view document, const JVal& variables,
                    std::string_view operationName, GraphQLCallback cb);
  /// requestAsync() with options. A cancelled request is delivered as
  /// GraphQLErrorKind::Cancelled once its transport completes (at once when the
  /// token was cancelled before the call, which then sends nothing).
  void requestAsync(std::string_view document, const JVal& variables,
                    std::string_view operationName, const RequestOptions& options,
                    GraphQLCallback cb);

  /// GET `{origin()}{pathAndQuery}` (`/v1/model/models?appId=1`; a path the SDK builds,
  /// starting with `/`), one of the REST routes beside the GraphQL endpoint, over this
  /// client's transports: the bearer the shared AuthState holds when it is sent,
  /// `Accept: application/json`, the client's timeout and response limit, the caller's
  /// CancelToken. Blocking and never throws; a body over the limit is
  /// `Errc::ResponseTooLarge` from any transport.
  HttpOutcome getOutcome(std::string_view pathAndQuery,
                         const RequestOptions& options = {});
  /// getOutcome() without blocking: `cb` runs once, from Dispatcher::drain() when a
  /// Dispatcher is set, and never after close().
  void getAsync(std::string_view pathAndQuery, const RequestOptions& options,
                HttpCallback cb);

  /// Handle a WRONG_DATACENTER redirect. The handler MOVES the client (this
  /// endpoint, and typically the WebSocket and UDP session with it) and returns
  /// whether it did. Declining is safe: the caller then sees the server's
  /// original error. A retry is earned by a `true`, or by the client already
  /// sitting somewhere other than where the failed request was sent - the case
  /// where a concurrent request's redirect moved the client first, which the
  /// handler reports as "no move" only because the target is already current.
  ///
  /// Set by CrowdyClient. Set it yourself only when driving a bare
  /// GraphQLClient, and move every transport together if you do — an HTTP
  /// client that follows a redirect while its subscriptions stay behind is
  /// querying one datacenter and playing in another.
  void setWrongDatacenterHandler(
      std::function<bool(const DatacenterMove&)> handler) {
    std::lock_guard lock(endpointMutex_);
    wrongDatacenterHandler_ = std::move(handler);
  }

  /// Tell `handler` when `afterFailures` requests in a row did not reach the endpoint
  /// (0.96.0, cks-minecraft-mod MC-42). Zero, or an empty handler, switches it off.
  ///
  /// Under direct connect the endpoint names one API instance. On 2026-12-01 an instance was
  /// removed while app tokens still named it: its name stopped resolving, and a client that
  /// only made requests failed every one of them for as long as it lived, because nothing on
  /// the request path ever asked where else to go. This is the request path's own signal.
  ///
  /// What counts: a request that got no answer from the Application API (gotNoAnswer(): a
  /// network failure, a timeout, a body that is not GraphQL, or a gateway's 502, 503 or 504
  /// with no GraphQL errors; for getOutcome/getAsync a transport failure other than a
  /// cancellation or an oversized body). Any answer starts the count again, a refusal
  /// with a 5xx status included: the API is there. A cancelled request says nothing either
  /// way. The outcome
  /// of a request sent to an endpoint the client has since left is ignored, and setEndpoint()
  /// starts the count again.
  ///
  /// The handler is called once when the count reaches `afterFailures`, outside every lock
  /// of this client, on the thread that delivered the failing outcome: the caller's for a
  /// blocking request, and for an async one wherever its callback is delivered
  /// (Dispatcher::drain() when a dispatcher is set), before that callback. While it runs no
  /// failure is counted, so requests failing together report once; afterwards the count
  /// starts again. It may call setEndpoint(). A handler that throws is contained.
  ///
  /// Set by CrowdyClient, whose handler re-discovers. A probe made from the handler must use
  /// another GraphQLClient, as CrowdyClient's does: this one's endpoint is the thing that
  /// does not answer.
  void setUnreachableHandler(int afterFailures, UnreachableHandler handler) {
    std::lock_guard lock(endpointMutex_);
    // The count is kept: CrowdyClient sets its handler again after a move of the client,
    // and what the endpoint did not answer before the move still counts.
    unreachableAfter_ = afterFailures;
    unreachableHandler_ = std::move(handler);
  }

  /// Inject the engine's async HTTP transport (FHttpModule, etc.).
  void setAsyncTransport(std::shared_ptr<IAsyncHttpTransport> transport) {
    asyncTransport_ = std::move(transport);
  }
  /// Route async callbacks through this dispatcher so they fire on drain().
  void setDispatcher(std::shared_ptr<Dispatcher> dispatcher) {
    dispatcher_ = std::move(dispatcher);
  }

  /// Terminally suppress callbacks from in-flight requests. The underlying
  /// transport may still finish its platform request, but its retained
  /// completion cannot invoke code owned by this client.
  void close() { asyncScope_->close(); }

  /// By value, not by reference: the endpoint MOVES now (datacenter redirect,
  /// re-discovery), and a reference into it would dangle the moment it did.
  std::string endpoint() const {
    std::lock_guard lock(endpointMutex_);
    return endpoint_;
  }

  /// The scheme, host and port of endpoint(), where the REST routes are:
  /// `https://ck.dev.crowdedkingdoms.com` for `https://ck.dev.crowdedkingdoms.com/graphql`.
  /// Userinfo is dropped. It moves with the endpoint.
  std::string origin() const;

  /// Point this client at a different origin. Requests already in flight keep
  /// the URL they were built with; everything after this call uses the new one.
  ///
  /// Returns false when `endpoint` is empty or already current, so a caller can
  /// tell "moved" from "no move happened" — the datacenter-redirect retry needs
  /// that distinction, because retrying against the same URL is how a redirect
  /// loop starts.
  bool setEndpoint(std::string endpoint) {
    if (endpoint.empty()) return false;
    std::lock_guard lock(endpointMutex_);
    if (endpoint == endpoint_) return false;
    endpoint_ = std::move(endpoint);
    // What the endpoint it left did not answer says nothing about this one.
    unreachableCount_ = 0;
    return true;
  }

  AuthState& auth() { return *auth_; }
  std::shared_ptr<AuthState> sharedAuthState() const { return auth_; }
  std::shared_ptr<Dispatcher> dispatcher() const { return dispatcher_; }

 private:
  HttpRequest buildHttpRequest(std::string_view document, const JVal& variables,
                               std::string_view operationName,
                               const RequestOptions& options = {}) const;
  HttpOutcome sendInline(const HttpRequest& request);
  /// `endpoint` is the GraphQL endpoint read once by the caller, whose origin the route is on.
  HttpRequest buildGetRequest(std::string_view pathAndQuery,
                              const RequestOptions& options,
                              const std::string& endpoint) const;
  /// Whether a request sent to `sentTo` (the endpoint it was built for) reached it.
  enum class Reach { Answered, Unreachable, Unknown };
  static Reach reachOf(const GraphQLOutcome& outcome);
  static Reach reachOf(const HttpOutcome& outcome);
  /// Count it, and call the unreachable handler when the count is reached. Never under
  /// endpointMutex_ while the handler runs.
  void noteReach(std::string_view sentTo, Reach reach, std::string_view detail);
  /// Offer a failed outcome to the wrong-datacenter handler. True when the
  /// request is worth re-issuing: either this outcome's redirect moved the
  /// endpoint, or another request's redirect had already moved it away from
  /// `requestUrl` (the URL this request was actually sent to) while this one
  /// was in flight. Retrying against an unchanged URL stays refused - that is
  /// how a redirect loop starts.
  bool applyDatacenterRedirect(const GraphQLOutcome& outcome,
                               std::string_view requestUrl);
  /// `retryAuthorization` is set on the datacenter-redirect retry only: the
  /// retry re-issues the SAME operation, so it carries the Authorization the
  /// original attempt carried (empty = the attempt sent none) rather than
  /// whatever the shared AuthState holds by delivery time - engines that
  /// multiplex token planes over one client switch that state per call.
  void requestAsyncAttempt(std::string document, const JVal& variables,
                           std::string operationName, RequestOptions options,
                           GraphQLCallback cb, bool isRetry,
                           std::optional<std::string> retryAuthorization =
                               std::nullopt);

  GraphQLClientConfig config_;
  mutable std::mutex endpointMutex_;
  std::string endpoint_;
  std::function<bool(const DatacenterMove&)> wrongDatacenterHandler_;
  /// The unreachable count and its handler, under endpointMutex_ with the endpoint they are
  /// about.
  UnreachableHandler unreachableHandler_;
  int unreachableAfter_ = 0;
  int unreachableCount_ = 0;
  bool unreachableHandlerRunning_ = false;
  std::shared_ptr<IHttpTransport> transport_;
  std::shared_ptr<AuthState> auth_;
  std::shared_ptr<IAsyncHttpTransport> asyncTransport_;
  std::shared_ptr<Dispatcher> dispatcher_;
  std::shared_ptr<AsyncScope> asyncScope_ = std::make_shared<AsyncScope>();
};

}  // namespace crowdy::graphql
