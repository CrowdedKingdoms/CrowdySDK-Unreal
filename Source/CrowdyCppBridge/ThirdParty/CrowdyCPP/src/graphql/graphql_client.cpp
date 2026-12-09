#include "crowdy/graphql/graphql_client.hpp"

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>

#include "error_extensions.hpp"

namespace crowdy::graphql {

namespace {

/// Turn a completed HTTP response into an outcome, without throwing. This is
/// the single source of truth for the GraphQL response contract; both the
/// blocking request() and the async path run through it, so their behavior
/// can never drift. The decision order matches the historical request().
GraphQLOutcome tooLarge(std::size_t maxBytes) {
  GraphQLOutcome out;
  out.status = Errc::ResponseTooLarge;
  out.kind = GraphQLErrorKind::Protocol;
  out.errorMessage = "GraphQL response larger than " + std::to_string(maxBytes) + " bytes";
  return out;
}

GraphQLOutcome interpret(int httpStatus, const std::string& body, std::size_t maxBytes) {
  // A transport that ignores HttpRequest::maxResponseBytes is held to it here.
  if (body.size() > maxBytes) {
    GraphQLOutcome out = tooLarge(maxBytes);
    out.httpStatus = httpStatus;
    return out;
  }
  GraphQLOutcome out;
  out.httpStatus = httpStatus;

  // A redirect the transport did not follow, as no transport may (kRedirectNotFollowed).
  // What it carried is not read: its body is not the Application API's answer, and a
  // refusal in it must not move the client.
  if (httpStatus >= 300 && httpStatus < 400) {
    out.status = Errc::Rejected;
    out.kind = GraphQLErrorKind::Http;
    out.body = std::string(kRedirectNotFollowed);
    out.errorMessage = out.body;
    return out;
  }

  // GraphQL servers return errors with 200 or 4xx; try to parse either way.
  Json parsed = Json::parse(body);
  if (!parsed.ok()) {
    if (httpStatus < 200 || httpStatus >= 300) {
      out.status = Errc::Rejected;
      out.kind = GraphQLErrorKind::Http;
      out.body = body;
    } else {
      out.status = Errc::Malformed;
      out.kind = GraphQLErrorKind::Protocol;
      out.errorMessage = "GraphQL response is not valid JSON";
    }
    return out;
  }

  Json errors = parsed["errors"];
  if (errors.isArray() && errors.size() > 0) {
    errors.forEach([&](Json e) {
      out.errors.push_back(detail::readGraphQLError(e, "GraphQL error"));
    });
    out.status = Errc::Rejected;
    out.kind = GraphQLErrorKind::GraphQL;
    return out;
  }

  if (httpStatus < 200 || httpStatus >= 300) {
    out.status = Errc::Rejected;
    out.kind = GraphQLErrorKind::Http;
    out.body = body;
    return out;
  }

  Json data = parsed["data"];
  if (!data.ok()) {
    out.status = Errc::Malformed;
    out.kind = GraphQLErrorKind::Protocol;
    out.errorMessage = "GraphQL response has no data";
    return out;
  }

  out.data = data;
  out.status = Errc::Ok;
  return out;
}

std::string authorizationOf(const HttpRequest& request) {
  for (const auto& header : request.headers) {
    if (header.first == "Authorization") return header.second;
  }
  return {};
}

/// Replace the request's Authorization with `value` (empty = carry none).
void setAuthorization(HttpRequest& request, const std::string& value) {
  request.headers.erase(
      std::remove_if(request.headers.begin(), request.headers.end(),
                     [](const auto& header) {
                       return header.first == "Authorization";
                     }),
      request.headers.end());
  if (!value.empty()) request.headers.emplace_back("Authorization", value);
}

GraphQLOutcome cancelledOutcome(std::string message) {
  GraphQLOutcome out;
  out.status = Errc::Cancelled;
  out.kind = GraphQLErrorKind::Cancelled;
  out.errorMessage = std::move(message);
  return out;
}

GraphQLOutcome outcomeFromHttp(HttpOutcome http, std::size_t maxBytes) {
  if (!http.status.ok()) {
    if (http.status.code == Errc::Cancelled) return cancelledOutcome(std::move(http.errorMessage));
    if (http.status.code == Errc::ResponseTooLarge) return tooLarge(maxBytes);
    GraphQLOutcome out;
    out.status = http.status;
    out.kind =
        http.status.code == Errc::Timeout ? GraphQLErrorKind::Timeout : GraphQLErrorKind::Network;
    out.errorMessage = std::move(http.errorMessage);
    return out;
  }
  return interpret(http.response.status, http.response.body, maxBytes);
}

bool cancelled(const std::optional<CancelToken>& cancel) {
  return cancel && cancel->cancelled();
}

/// A request cancelled while in flight reports cancelled whatever its transport
/// answered: a transport may ignore the token, and the caller has said it no
/// longer wants the answer.
GraphQLOutcome settle(GraphQLOutcome out, const std::optional<CancelToken>& cancel,
                      const std::string& url) {
  if (cancelled(cancel) && out.kind != GraphQLErrorKind::Cancelled) {
    return cancelledOutcome("GraphQL request cancelled: " + url);
  }
  return out;
}

GraphQLOutcome settle(GraphQLOutcome out, const HttpRequest& request) {
  return settle(std::move(out), request.cancel, request.url);
}

HttpOutcome httpFailure(Errc code, std::string message) {
  HttpOutcome out;
  out.status = code;
  out.errorMessage = std::move(message);
  return out;
}

/// A REST answer, held to the caller's token and to the response limit the way a
/// GraphQL answer is (settle(), interpret()).
HttpOutcome settleHttp(HttpOutcome http, const std::optional<CancelToken>& cancel,
                       const std::string& url, std::size_t maxBytes) {
  if (cancelled(cancel) && http.status.code != Errc::Cancelled) {
    return httpFailure(Errc::Cancelled, "HTTP request cancelled: " + url);
  }
  if (http.status.ok() && http.response.body.size() > maxBytes) {
    HttpOutcome out = httpFailure(
        Errc::ResponseTooLarge, "HTTP response larger than " + std::to_string(maxBytes) + " bytes");
    out.response.status = http.response.status;
    return out;
  }
  return http;
}

}  // namespace

#ifndef CROWDY_NO_EXCEPTIONS
[[noreturn]] void throwOutcome(const GraphQLOutcome& out) {
  switch (out.kind) {
    case GraphQLErrorKind::Http: throw CrowdyHttpError(out.httpStatus, out.body);
    case GraphQLErrorKind::GraphQL:
      // Typed, so a caller can tell "this app is down" from any other rejection
      // and show the server's own message instead of retrying blindly.
      if (isAppUnavailable(out.errors)) {
        throw CrowdyAppUnavailableError(out.errors);
      }
      throw CrowdyGraphQLError(out.errors);
    case GraphQLErrorKind::Protocol: throw CrowdyProtocolError(out.errorMessage);
    case GraphQLErrorKind::Network: throw CrowdyNetworkError(out.errorMessage);
    case GraphQLErrorKind::Timeout: throw CrowdyTimeoutError(out.errorMessage);
    case GraphQLErrorKind::Cancelled: throw CrowdyCancelledError(out.errorMessage);
    case GraphQLErrorKind::None: break;
  }
  throw CrowdyProtocolError("unknown GraphQL failure");
}
#endif

bool GraphQLClient::applyDatacenterRedirect(const GraphQLOutcome& outcome,
                                            std::string_view requestUrl) {
  if (outcome.kind != GraphQLErrorKind::GraphQL) return false;
  // Checked FIRST: APP_UNAVAILABLE carries no endpoint on purpose, and must not
  // be read as a redirect whose target happens to be missing.
  if (isAppUnavailable(outcome.errors)) return false;
  const auto move = moveFromErrors(outcome.errors);
  if (!move) return false;

  std::function<bool(const DatacenterMove&)> handler;
  {
    std::lock_guard lock(endpointMutex_);
    handler = wrongDatacenterHandler_;
  }

  bool moved = false;
  if (handler) {
#ifndef CROWDY_NO_EXCEPTIONS
    // A handler that throws must not turn a server error into a client crash;
    // the caller still needs the original rejection. Returned directly rather
    // than falling through: a handler can move this endpoint and THEN throw
    // (the WebSocket or session move failed), and the endpoint comparison
    // below would read that torn state as "already moved, retry quietly" -
    // hiding exactly the split the throw was reporting.
    try {
      moved = handler(*move);
    } catch (...) {
      return false;
    }
#else
    moved = handler(*move);
#endif
  }
  if (moved) return true;

  // "No move happened" is not the same thing as "nowhere to go". Requests to
  // one endpoint can be in flight together, and every one of them is answered
  // with the same redirect; the first to complete moves the client, and the
  // handler then reports "no move" to the rest only because the target is
  // already current. Those requests retry too - the client sits somewhere
  // other than where they were sent, so the retry reaches the new datacenter
  // instead of restating the URL that was just refused. When the endpoint is
  // unchanged the refusal stands, because retrying the same URL is how a
  // redirect loop starts.
  return endpoint() != requestUrl;
}

GraphQLClient::Reach GraphQLClient::reachOf(const GraphQLOutcome& outcome) {
  // The caller's own token: it says nothing of the endpoint, either way.
  if (outcome.kind == GraphQLErrorKind::Cancelled) return Reach::Unknown;
  // The one rule (gotNoAnswer): nothing came back, or what came back was a gateway's and
  // not the API's. Data, a GraphQL refusal with any status, any other HTTP status and a
  // body over the limit are the API's answer.
  return gotNoAnswer(outcome) ? Reach::Unreachable : Reach::Answered;
}

GraphQLClient::Reach GraphQLClient::reachOf(const HttpOutcome& outcome) {
  if (outcome.status.ok() || outcome.status.code == Errc::ResponseTooLarge) return Reach::Answered;
  if (outcome.status.code == Errc::Cancelled) return Reach::Unknown;
  return Reach::Unreachable;
}

void GraphQLClient::noteReach(std::string_view sentTo, Reach reach, std::string_view detail) {
  if (reach == Reach::Unknown) return;
  UnreachableHandler handler;
  UnreachableEndpoint report;
  {
    std::lock_guard lock(endpointMutex_);
    // A request in flight across a move reports on the endpoint the client left.
    if (sentTo != endpoint_) return;
    if (reach == Reach::Answered) {
      unreachableCount_ = 0;
      return;
    }
    // While the handler decides where to go, more failures against the same endpoint are
    // the same news. Counting them would call it again the moment it returned.
    if (unreachableAfter_ <= 0 || !unreachableHandler_ || unreachableHandlerRunning_) return;
    if (++unreachableCount_ < unreachableAfter_) return;
    report.endpoint = endpoint_;
    report.failures = unreachableCount_;
    report.lastError = serverText(detail);
    unreachableCount_ = 0;
    unreachableHandlerRunning_ = true;
    handler = unreachableHandler_;
  }
#ifndef CROWDY_NO_EXCEPTIONS
  // The caller is already holding a failed request; it has nowhere to put a second failure.
  try {
    handler(report);
  } catch (...) {
  }
#else
  handler(report);
#endif
  std::lock_guard lock(endpointMutex_);
  unreachableHandlerRunning_ = false;
}

GraphQLOutcome interpretResponse(int httpStatus, const std::string& body,
                                 std::size_t maxBodyBytes) {
  return interpret(httpStatus, body, maxBodyBytes);
}

std::string requestBody(std::string_view document, const JVal& variables,
                        std::string_view operationName) {
  JVal body;
  body["query"] = JVal(document);
  if (!variables.isNull()) body["variables"] = variables;
  if (!operationName.empty()) body["operationName"] = JVal(operationName);
  return body.dump();
}

HttpRequest GraphQLClient::buildHttpRequest(std::string_view document, const JVal& variables,
                                            std::string_view operationName,
                                            const RequestOptions& options) const {
  HttpRequest req;
  req.url = options.endpoint.empty() ? endpoint() : options.endpoint;
  req.body = requestBody(document, variables, operationName);
  req.timeoutMs = config_.timeoutMs;
  req.connectTimeoutMs = config_.connectTimeoutMs;
  req.maxResponseBytes = config_.maxResponseBytes;
  req.cancel = options.cancel;
  req.headers.emplace_back("Content-Type", "application/json");
  req.headers.emplace_back("Accept", "application/json");
  // One request may carry another token than the client's own (RequestOptions::bearer):
  // the client's is neither read nor changed for it.
  const std::string token = options.bearer.empty() ? auth_->token() : options.bearer;
  if (!token.empty()) req.headers.emplace_back("Authorization", "Bearer " + token);
  return req;
}

HttpOutcome GraphQLClient::sendInline(const HttpRequest& request) {
  if (!transport_) {
    HttpOutcome out;
    out.status = Errc::NotConnected;
    out.errorMessage =
        "No default HTTP transport is available; inject IHttpTransport";
    return out;
  }
  return transport_->sendOutcome(request);
}

GraphQLOutcome GraphQLClient::requestOutcome(std::string_view document, const JVal& variables,
                                             std::string_view operationName) {
  return requestOutcome(document, variables, operationName, RequestOptions{});
}

GraphQLOutcome GraphQLClient::requestOutcome(std::string_view document, const JVal& variables,
                                             std::string_view operationName,
                                             const RequestOptions& options) {
  if (cancelled(options.cancel)) return cancelledOutcome("GraphQL request cancelled before it was sent");
  HttpRequest req = buildHttpRequest(document, variables, operationName, options);
  GraphQLOutcome out = settle(outcomeFromHttp(sendInline(req), config_.maxResponseBytes), req);
  noteReach(req.url, reachOf(out), out.errorMessage);
  // Exactly one retry, and only after the endpoint actually moved - whether
  // this redirect moved it or a concurrent request's already had. Retrying a
  // second WRONG_DATACENTER is how two datacenters that disagree about an app
  // turn one query into an infinite ping-pong.
  if (!out.ok() && applyDatacenterRedirect(out, req.url)) {
    // The retry re-issues the SAME operation, so it keeps the attempt's own
    // Authorization; the shared AuthState may hold a different caller's bearer
    // by now.
    const std::string sentAuthorization = authorizationOf(req);
    // To where the client moved, also for a request that named its own endpoint.
    RequestOptions moved = options;
    moved.endpoint.clear();
    req = buildHttpRequest(document, variables, operationName, moved);
    setAuthorization(req, sentAuthorization);
    out = settle(outcomeFromHttp(sendInline(req), config_.maxResponseBytes), req);
    noteReach(req.url, reachOf(out), out.errorMessage);
  }
  return out;
}

Json GraphQLClient::request(std::string_view document, const JVal& variables,
                            std::string_view operationName) {
  return request(document, variables, operationName, RequestOptions{});
}

#ifndef CROWDY_NO_EXCEPTIONS
Json GraphQLClient::request(std::string_view document, const JVal& variables,
                            std::string_view operationName, const RequestOptions& options) {
  if (!transport_) {
    throw CrowdyNetworkError(
        "No default HTTP transport is available; inject IHttpTransport");
  }
  GraphQLOutcome out = requestOutcome(document, variables, operationName, options);
  if (!out.ok()) throwOutcome(out);
  return out.data;
}
#else
Json GraphQLClient::request(std::string_view document, const JVal& variables,
                            std::string_view operationName, const RequestOptions& options) {
  GraphQLOutcome outcome = requestOutcome(document, variables, operationName, options);
  return outcome.ok() ? outcome.data : Json{};
}
#endif

void GraphQLClient::requestAsync(std::string_view document, const JVal& variables,
                                 std::string_view operationName, GraphQLCallback cb) {
  requestAsyncAttempt(std::string(document), variables, std::string(operationName),
                      RequestOptions{}, std::move(cb), false);
}

void GraphQLClient::requestAsync(std::string_view document, const JVal& variables,
                                 std::string_view operationName, const RequestOptions& options,
                                 GraphQLCallback cb) {
  requestAsyncAttempt(std::string(document), variables, std::string(operationName), options,
                      std::move(cb), false);
}

void GraphQLClient::requestAsyncAttempt(std::string document,
                                        const JVal& variables,
                                        std::string operationName,
                                        RequestOptions options,
                                        GraphQLCallback cb, bool isRetry,
                                        std::optional<std::string> retryAuthorization) {
  HttpRequest req = buildHttpRequest(document, variables, operationName, options);
  if (retryAuthorization) {
    setAuthorization(req, *retryAuthorization);
  }

  // Wrap the caller's callback so a redirect is applied and the request
  // re-issued ONCE, before the caller ever sees the failure. `isRetry` is what
  // makes it once: without it, two datacenters disagreeing about an app would
  // bounce a request between them forever, asynchronously and invisibly.
  // `sentUrl` and `sentAuthorization` are captured from the request, not read
  // back at delivery time, because the retry needs the URL and the credential
  // this attempt actually used even after a concurrent redirect moved the
  // client or a concurrent caller switched the shared AuthState.
  //
  // Both attempts report whether they reached the endpoint (noteReach), here rather than
  // where the transport completes: this runs inside the AsyncScope, so the client is still
  // there, and before the caller's callback, so a handler that moves the client has moved it
  // by the time the caller makes its next request.
  cb = [this, document, variables, operationName, options, isRetry, sentUrl = req.url,
        sentAuthorization = authorizationOf(req),
        cb = std::move(cb)](GraphQLOutcome out) mutable {
    noteReach(sentUrl, reachOf(out), out.errorMessage);
    if (!isRetry && !out.ok() && applyDatacenterRedirect(out, sentUrl)) {
      // To where the client moved, also for a request that named its own endpoint.
      options.endpoint.clear();
      requestAsyncAttempt(document, variables, operationName, options, std::move(cb),
                          true, std::move(sentAuthorization));
      return;
    }
    cb(std::move(out));
  };

  auto dispatcher = dispatcher_;
  auto scope = asyncScope_;
  auto completed = std::make_shared<std::atomic_bool>(false);
  auto deliver = [dispatcher, scope, completed, cb = std::move(cb)](
                     GraphQLOutcome out) mutable {
    if (completed->exchange(true, std::memory_order_acq_rel)) return;
    auto invoke = [scope, cb, out = std::move(out)]() mutable {
      scope->run([&] { cb(std::move(out)); });
    };
    if (dispatcher) {
      dispatcher->post(std::move(invoke));
    } else {
      invoke();
    }
  };

  if (cancelled(req.cancel)) {
    deliver(cancelledOutcome("GraphQL request cancelled before it was sent"));
    return;
  }

  if (asyncTransport_) {
    auto complete = [deliver, cancel = req.cancel, url = req.url,
                     maxBytes = req.maxResponseBytes](HttpOutcome http) mutable {
      deliver(settle(outcomeFromHttp(std::move(http), maxBytes), cancel, url));
    };
#ifndef CROWDY_NO_EXCEPTIONS
    try {
      asyncTransport_->sendAsync(req, std::move(complete));
    } catch (const CrowdyTimeoutError& error) {
      deliver(GraphQLOutcome{Errc::Timeout, GraphQLErrorKind::Timeout, {},
                             {}, 0, error.what(), {}});
    } catch (const CrowdyCancelledError& error) {
      deliver(cancelledOutcome(error.what()));
    } catch (const std::exception& error) {
      deliver(GraphQLOutcome{Errc::SocketError,
                             GraphQLErrorKind::Network, {}, {}, 0,
                             error.what(), {}});
    } catch (...) {
      deliver(GraphQLOutcome{
          Errc::SocketError, GraphQLErrorKind::Network, {}, {}, 0,
          "Async HTTP transport failed with an unknown exception", {}});
    }
#else
    asyncTransport_->sendAsync(req, std::move(complete));
#endif
  } else {
    deliver(settle(outcomeFromHttp(sendInline(req), config_.maxResponseBytes), req));
  }
}

namespace {

/// The scheme, host and port of `url`, without userinfo: GraphQLClient::origin() for one URL.
std::string originOfUrl(const std::string& url) {
  const std::size_t scheme = url.find("://");
  const std::size_t authority = scheme == std::string::npos ? 0 : scheme + 3;
  const std::size_t path = url.find_first_of("/?#", authority);
  std::string_view host = std::string_view(url).substr(
      authority, path == std::string::npos ? std::string::npos : path - authority);
  // Userinfo is not part of an origin, and a parser would take what follows it as the host.
  const std::size_t at = host.rfind('@');
  if (at != std::string_view::npos) host.remove_prefix(at + 1);
  return url.substr(0, authority) + std::string(host);
}

}  // namespace

std::string GraphQLClient::origin() const { return originOfUrl(endpoint()); }

HttpRequest GraphQLClient::buildGetRequest(std::string_view pathAndQuery,
                                           const RequestOptions& options,
                                           const std::string& endpoint) const {
  HttpRequest req;
  req.method = "GET";
  req.url = originOfUrl(endpoint);
  if (pathAndQuery.empty() || pathAndQuery.front() != '/') req.url += '/';
  req.url += pathAndQuery;
  req.timeoutMs = config_.timeoutMs;
  req.connectTimeoutMs = config_.connectTimeoutMs;
  req.maxResponseBytes = config_.maxResponseBytes;
  req.cancel = options.cancel;
  req.headers.emplace_back("Accept", "application/json");
  const std::string token = auth_->token();
  if (!token.empty()) req.headers.emplace_back("Authorization", "Bearer " + token);
  return req;
}

HttpOutcome GraphQLClient::getOutcome(std::string_view pathAndQuery, const RequestOptions& options) {
  // The REST routes are on the endpoint's origin, so an unanswered one counts against it.
  const std::string sentTo = endpoint();
  const HttpRequest req = buildGetRequest(pathAndQuery, options, sentTo);
  if (cancelled(req.cancel)) {
    return httpFailure(Errc::Cancelled, "HTTP request cancelled before it was sent");
  }
  HttpOutcome out = settleHttp(sendInline(req), req.cancel, req.url, req.maxResponseBytes);
  noteReach(sentTo, reachOf(out), out.errorMessage);
  return out;
}

void GraphQLClient::getAsync(std::string_view pathAndQuery, const RequestOptions& options,
                             HttpCallback cb) {
  const std::string sentTo = endpoint();
  const HttpRequest req = buildGetRequest(pathAndQuery, options, sentTo);
  // Inside the AsyncScope and before the caller's callback, as requestAsync does it.
  cb = [this, sentTo, cb = std::move(cb)](HttpOutcome out) mutable {
    noteReach(sentTo, reachOf(out), out.errorMessage);
    cb(std::move(out));
  };
  auto dispatcher = dispatcher_;
  auto scope = asyncScope_;
  auto completed = std::make_shared<std::atomic_bool>(false);
  auto deliver = [dispatcher, scope, completed, cb = std::move(cb)](HttpOutcome out) mutable {
    if (completed->exchange(true, std::memory_order_acq_rel)) return;
    auto invoke = [scope, cb, out = std::move(out)]() mutable {
      scope->run([&] { cb(std::move(out)); });
    };
    if (dispatcher) {
      dispatcher->post(std::move(invoke));
    } else {
      invoke();
    }
  };

  if (cancelled(req.cancel)) {
    deliver(httpFailure(Errc::Cancelled, "HTTP request cancelled before it was sent"));
    return;
  }
  if (!asyncTransport_) {
    deliver(settleHttp(sendInline(req), req.cancel, req.url, req.maxResponseBytes));
    return;
  }
  auto complete = [deliver, cancel = req.cancel, url = req.url,
                   maxBytes = req.maxResponseBytes](HttpOutcome http) mutable {
    deliver(settleHttp(std::move(http), cancel, url, maxBytes));
  };
#ifndef CROWDY_NO_EXCEPTIONS
  try {
    asyncTransport_->sendAsync(req, std::move(complete));
  } catch (const CrowdyTimeoutError& error) {
    deliver(httpFailure(Errc::Timeout, error.what()));
  } catch (const CrowdyCancelledError& error) {
    deliver(httpFailure(Errc::Cancelled, error.what()));
  } catch (const std::exception& error) {
    deliver(httpFailure(Errc::SocketError, error.what()));
  } catch (...) {
    deliver(httpFailure(Errc::SocketError, "Async HTTP transport failed with an unknown exception"));
  }
#else
  asyncTransport_->sendAsync(req, std::move(complete));
#endif
}

}  // namespace crowdy::graphql
