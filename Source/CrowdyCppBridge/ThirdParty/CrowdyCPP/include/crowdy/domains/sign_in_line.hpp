#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>

#include "crowdy/core/clock.hpp"
#include "crowdy/core/result.hpp"
#include "crowdy/domains/types.hpp"
#include "crowdy/graphql/cancel.hpp"
#include "crowdy/graphql/errors.hpp"
#include "crowdy/graphql/graphql_client.hpp"

/// Waiting in the sign-in line (0.99.0, Application API v2.99.0).
///
/// When more players sign in than the platform can take, a managed player's sign-in is
/// refused PLATFORM_BUSY with its place in a line, its estimated wait, and a ticket
/// (graphql::signInQueueOf()). The sign-in is let in when its turn comes. SignInLine is the
/// loop every caller would write: try, show the place, wait as long as the platform asked,
/// try again with the ticket.
///
/// The line is switched on or off for a whole environment. While it is off no place arrives,
/// and the helper waits on a busy answer as the platform asks, which is what a caller did
/// before the line.
namespace crowdy::domains {

/// The wait after a busy answer that named none, in milliseconds. The helper adds up to a
/// tenth to it, so callers refused at the same moment do not come back in step.
inline constexpr std::int64_t kSignInLineDefaultWaitMs = 1'000;

/// The shortest the helper waits between two tries, in milliseconds, whatever an answer
/// asked: the platform's own shortest wait for a sign-in in the line.
inline constexpr std::int64_t kSignInLineMinWaitMs = 200;

/// How long the helper waits in all when `maxWaitMs` is not set: ten minutes.
inline constexpr std::int64_t kSignInLineDefaultMaxWaitMs = 600'000;

/// What one try of the sign-in is given.
struct SignInLineTry {
  /// The ticket to send with this try as `queueTicket`; empty on the first try and whenever
  /// the platform has handed none.
  std::string queueTicket;
  /// For signInWithMinecraft: whether this try needs a new server id from
  /// PortalAPI::minecraftChallenge(). True on the first try and whenever the last refusal
  /// said so; false when the platform said the server id already sent is still good. Other
  /// sign-ins ignore it.
  bool newChallenge = true;
  /// 1 for the first try, 2 for the second, and so on.
  int attempt = 1;
  /// Hand these to the sign-in (PortalAPI::exchangeManagedPlayerAssertion(app, assertion,
  /// ticket, options)): they carry a CancelToken that ends this try when the wait is
  /// cancelled (and, in the polled SignInLine, when `maxWaitMs` has passed during tick()),
  /// so a request in flight does not outlast a cancel.
  graphql::RequestOptions options;
};

/// What `onPlace` is told each time the platform says the sign-in must wait.
struct SignInLinePlace {
  /// How many sign-ins are ahead; absent when the platform is busy and named no place.
  std::optional<std::int64_t> place;
  /// The wait until the sign-in's turn, in milliseconds, estimated now; absent with no place.
  std::optional<std::int64_t> estimatedWaitMs;
  /// Which line holds the sign-in (graphql::kSignInLineTier and its siblings); empty when
  /// the platform does not say.
  std::string line;
  /// How long the helper now waits before the next try, in milliseconds.
  std::int64_t retryAfterMs = 0;
  /// The try that was refused: 1 for the first.
  int attempt = 1;
};

/// Options of SignInLine and waitInSignInLine().
struct SignInLineOptions {
  /// Called each time the platform says the sign-in must wait, before the wait: show the
  /// player their place. Not called once the wait has been cancelled.
  std::function<void(const SignInLinePlace&)> onPlace;
  /// Cancels the wait from any thread: the helper answers Errc::Cancelled, also in the
  /// middle of a wait or a try.
  std::optional<graphql::CancelToken> cancel;
  /// The longest to wait in all, in milliseconds. When the next wait would pass it, the last
  /// busy refusal is the answer, so the caller still reads the place from it. In the polled
  /// SignInLine, a try still in flight when it passes is ended on the next tick() through
  /// SignInLineTry::options; the blocking waitInSignInLine() checks maxWaitMs between tries
  /// and relies on GraphQLClientConfig::timeoutMs to bound each individual HTTP request.
  std::int64_t maxWaitMs = kSignInLineDefaultMaxWaitMs;
  /// The clock the waits are measured on; the system's when null. An engine gives its own.
  const core::IClock* clock = nullptr;
};

/// What the helper takes from the runtime besides the clock, so that tests run without real
/// time. Not for a game's code.
struct SignInLineSeams {
  /// A number in [0, 1), for the spread on the default wait.
  std::function<double()> random;
  /// The blocking form's wait: called with the milliseconds to wait.
  std::function<void(std::int64_t)> sleep;
};

namespace detail {

inline double signInLineRandom() {
  thread_local std::mt19937 engine{std::random_device{}()};
  return std::uniform_real_distribution<double>(0.0, 1.0)(engine);
}

/// What a refused try means for the wait: nothing (the sign-in's own answer), or how long
/// to wait and what to tell the caller. One rule for the polled and the blocking form.
struct SignInLineWait {
  std::int64_t waitMs = 0;
  std::optional<graphql::SignInQueueRefusal> waiting;
};

inline std::optional<SignInLineWait> signInLineWaitOf(
    const std::vector<graphql::GraphQLErrorDetail>& errors, const std::function<double()>& random) {
  auto waiting = graphql::signInQueueOf(errors);
  std::optional<std::int64_t> hint;
  if (waiting) {
    hint = waiting->retryAfterMs;
  } else if (auto busy = graphql::platformBusyOf(errors)) {
    hint = busy->retryAfterMs;
  } else {
    return std::nullopt;  // anything but "busy" is the sign-in's own answer
  }
  // What the platform asked, 30 seconds at most; a little over a second when it named no
  // wait; and never under the floor, so no answer can make the loop spin.
  const std::int64_t asked = hint ? crowdy::retryWaitMs(*hint) : 0;
  const double spread = random ? random() : signInLineRandom();
  const std::int64_t waitMs =
      asked > 0 ? asked
                : static_cast<std::int64_t>(std::llround(
                      static_cast<double>(kSignInLineDefaultWaitMs) *
                      (1.0 + std::clamp(spread, 0.0, 1.0) / 10.0)));
  return SignInLineWait{std::max(kSignInLineMinWaitMs, waitMs), std::move(waiting)};
}

inline graphql::GraphQLOutcome signInLineCancelled() {
  graphql::GraphQLOutcome out;
  out.status = Errc::Cancelled;
  out.kind = graphql::GraphQLErrorKind::Cancelled;
  out.errorMessage = "the wait in the sign-in line was cancelled";
  return out;
}

}  // namespace detail

/// Signs a player in, waiting in the sign-in line for as long as the platform asks, without
/// a thread and without sleeping: the form an engine uses, and the only one in a
/// CROWDY_NO_EXCEPTIONS build.
///
/// `signIn` makes ONE try of your sign-in with an *Async call and is called again after
/// each wait: PortalAPI::exchangeManagedPlayerAssertionAsync, signInWithMinecraftAsync, or
/// an organization's server's own mintManagedPlayerToken request. Pass the try's
/// `queueTicket` and `options` on to it. Call start() once and tick() every frame, after
/// CrowdyClient::poll(). The helper:
///
///  - tells `done` the token as soon as a try succeeds;
///  - on a refusal that carries a place (graphql::signInQueueOf()), tells `onPlace`, waits
///    the time the platform asked, and tries again with the ticket of that refusal;
///  - on a PLATFORM_BUSY with no place (a full line, or the line switched off), tells
///    `onPlace` with no place, waits the same way (about one second when no wait was
///    named), and tries again;
///  - tells `done` any other failure as it is, at once: a refusal for the sign-in's own
///    reason (ASSERTION_REJECTED, the player gate's, RATE_LIMITED) is not waited on.
///
/// How long it waits on one answer: what the platform asked, never less than
/// kSignInLineMinWaitMs (200 ms) and never more than 30 seconds. The platform's longest
/// hints are about 33 seconds, so a try can come back up to 3 seconds before the platform
/// asked; that try is told to wait again and keeps its place.
///
/// It keeps one ticket, the newest, and gives it to no other sign-in: make one SignInLine
/// for each player. Use it from one thread, the one that calls poll(). `done` is called
/// once. Destroying the object drops a try in flight without calling `done`.
class SignInLine {
 public:
  using Done = std::function<void(graphql::GraphQLOutcome, AppTokenResponse)>;
  using Try = std::function<void(const SignInLineTry&, Done)>;

  SignInLine(Try signIn, Done done, SignInLineOptions options = {}, SignInLineSeams seams = {})
      : state_(std::make_shared<State>()) {
    state_->signIn = std::move(signIn);
    state_->done = std::move(done);
    state_->options = std::move(options);
    state_->seams = std::move(seams);
  }
  ~SignInLine() {
    state_->finished = true;
    state_->attemptCancel.cancel();
  }
  SignInLine(const SignInLine&) = delete;
  SignInLine& operator=(const SignInLine&) = delete;

  /// Make the first try. A second call does nothing.
  void start() {
    if (state_->started) return;
    state_->started = true;
    state_->startedMs = state_->now();
    State::beginTry(state_);
  }

  /// Start the next try when its time has come, and end the wait when it was cancelled or
  /// `maxWaitMs` has passed during a try. Call it every frame, after CrowdyClient::poll().
  void tick() {
    State& s = *state_;
    if (!s.started || s.finished) return;
    if (s.options.cancel && s.options.cancel->cancelled()) {
      State::finish(state_, detail::signInLineCancelled(), {});
      return;
    }
    if (s.tryInFlight) {
      // The time ran out while a try is away: end that request. Its answer decides the rest.
      if (!s.timeUp && s.now() - s.startedMs > s.options.maxWaitMs) {
        s.timeUp = true;
        s.attemptCancel.cancel();
      }
      return;
    }
    if (s.nextTryAtMs && s.now() >= *s.nextTryAtMs) State::beginTry(state_);
  }

  /// End the wait now: `done` is told Errc::Cancelled, and a try in flight is ended.
  void cancel() {
    if (!state_->started || state_->finished) return;
    State::finish(state_, detail::signInLineCancelled(), {});
  }

  /// Whether `done` has been told.
  bool finished() const { return state_->finished; }
  /// The last place the platform told, if it told one.
  std::optional<SignInLinePlace> lastPlace() const { return state_->lastPlace; }

 private:
  struct State {
    Try signIn;
    Done done;
    SignInLineOptions options;
    SignInLineSeams seams;
    bool started = false;
    bool finished = false;
    bool tryInFlight = false;
    bool timeUp = false;
    int attempt = 0;
    std::int64_t startedMs = 0;
    std::optional<std::int64_t> nextTryAtMs;
    std::string queueTicket;
    bool newChallenge = true;
    graphql::CancelToken attemptCancel;
    std::optional<graphql::GraphQLOutcome> lastBusy;
    std::optional<SignInLinePlace> lastPlace;

    std::int64_t now() const {
      return (options.clock ? *options.clock : core::systemClock()).monotonicMillis();
    }

    static void finish(const std::shared_ptr<State>& self, graphql::GraphQLOutcome out,
                       AppTokenResponse token) {
      if (self->finished) return;
      self->finished = true;
      self->nextTryAtMs.reset();
      self->attemptCancel.cancel();
      Done done = std::move(self->done);
      if (done) done(std::move(out), std::move(token));
    }

    static void beginTry(const std::shared_ptr<State>& self) {
      State& s = *self;
      if (s.options.cancel && s.options.cancel->cancelled()) {
        finish(self, detail::signInLineCancelled(), {});
        return;
      }
      s.nextTryAtMs.reset();
      s.attempt += 1;
      s.tryInFlight = true;
      s.attemptCancel = s.options.cancel ? graphql::CancelToken::linked(*s.options.cancel)
                                         : graphql::CancelToken();
      SignInLineTry attempt;
      attempt.queueTicket = s.queueTicket;
      attempt.newChallenge = s.newChallenge;
      attempt.attempt = s.attempt;
      attempt.options.cancel = s.attemptCancel;
      std::weak_ptr<State> weak = self;
      s.signIn(attempt, [weak](graphql::GraphQLOutcome out, AppTokenResponse token) {
        if (auto alive = weak.lock()) answered(alive, std::move(out), std::move(token));
      });
    }

    static void answered(const std::shared_ptr<State>& self, graphql::GraphQLOutcome out,
                         AppTokenResponse token) {
      State& s = *self;
      s.tryInFlight = false;
      if (s.finished) return;  // cancelled meanwhile: the answer is dropped
      if (s.options.cancel && s.options.cancel->cancelled()) {
        finish(self, detail::signInLineCancelled(), {});
        return;
      }
      if (out.ok()) {
        finish(self, std::move(out), std::move(token));
        return;
      }
      std::optional<detail::SignInLineWait> wait;
      if (out.kind == graphql::GraphQLErrorKind::GraphQL) {
        wait = detail::signInLineWaitOf(out.errors, s.seams.random);
      }
      if (!wait) {
        // The time ran out while this try was away: the caller is given the place it had.
        if (s.timeUp && s.lastBusy) {
          finish(self, std::move(*s.lastBusy), {});
          return;
        }
        finish(self, std::move(out), {});
        return;
      }
      if (s.now() - s.startedMs + wait->waitMs > s.options.maxWaitMs) {
        finish(self, std::move(out), {});
        return;
      }
      SignInLinePlace place;
      place.retryAfterMs = wait->waitMs;
      place.attempt = s.attempt;
      if (wait->waiting) {
        s.queueTicket = wait->waiting->ticket;
        // A Minecraft sign-in is told whether its server id is still good; anything else,
        // and a refusal that does not say, asks for a new one, which is always right.
        s.newChallenge = wait->waiting->newChallenge.value_or(true);
        place.place = wait->waiting->place;
        place.estimatedWaitMs = wait->waiting->estimatedWaitMs;
        place.line = wait->waiting->line;
      } else {
        s.newChallenge = true;
      }
      s.lastBusy = std::move(out);
      s.lastPlace = place;
      s.nextTryAtMs = s.now() + wait->waitMs;
      if (s.options.onPlace) s.options.onPlace(place);
    }
  };

  std::shared_ptr<State> state_;
};

#ifndef CROWDY_NO_EXCEPTIONS
/// Signs a player in, waiting in the sign-in line: the blocking form, for a tool or a
/// server's own thread. It follows the rules of SignInLine and sleeps between tries.
///
/// `signIn` makes ONE blocking try (PortalAPI::exchangeManagedPlayerAssertion,
/// signInWithMinecraft, or your server's own mint) and throws as the SDK's blocking calls
/// do. Only a graphql::CrowdyGraphQLError that says "busy" is waited on; everything else is
/// thrown as it is. When `maxWaitMs` would be passed the last busy refusal is thrown again.
/// When the wait is cancelled a graphql::CrowdyCancelledError is thrown; a wait is ended
/// within 100 ms of the cancel.
///
/// @example
///   auto token = domains::waitInSignInLine([&](const domains::SignInLineTry& attempt) {
///     return client.portal().exchangeManagedPlayerAssertion(appId, assertion, attempt.queueTicket,
///                                                           attempt.options);
///   }, options);
inline AppTokenResponse waitInSignInLine(
    const std::function<AppTokenResponse(const SignInLineTry&)>& signIn,
    const SignInLineOptions& options = {}, const SignInLineSeams& seams = {}) {
  const core::IClock& clock = options.clock ? *options.clock : core::systemClock();
  const auto cancelled = [&] { return options.cancel && options.cancel->cancelled(); };
  const auto stop = [] {
    throw graphql::CrowdyCancelledError("the wait in the sign-in line was cancelled");
  };
  const std::int64_t started = clock.monotonicMillis();
  SignInLineTry attempt;
  if (options.cancel) attempt.options.cancel = *options.cancel;
  for (attempt.attempt = 1;; attempt.attempt += 1) {
    if (cancelled()) stop();
    std::optional<detail::SignInLineWait> wait;
    std::exception_ptr refusal;
    try {
      return signIn(attempt);
    } catch (const graphql::CrowdyGraphQLError& error) {
      wait = detail::signInLineWaitOf(error.errors(), seams.random);
      if (!wait) throw;
      refusal = std::current_exception();
    }
    if (cancelled()) stop();
    if (clock.monotonicMillis() - started + wait->waitMs > options.maxWaitMs) {
      std::rethrow_exception(refusal);
    }
    SignInLinePlace place;
    place.retryAfterMs = wait->waitMs;
    place.attempt = attempt.attempt;
    if (wait->waiting) {
      attempt.queueTicket = wait->waiting->ticket;
      attempt.newChallenge = wait->waiting->newChallenge.value_or(true);
      place.place = wait->waiting->place;
      place.estimatedWaitMs = wait->waiting->estimatedWaitMs;
      place.line = wait->waiting->line;
    } else {
      attempt.newChallenge = true;
    }
    if (options.onPlace) options.onPlace(place);
    if (cancelled()) stop();
    if (seams.sleep) {
      seams.sleep(wait->waitMs);
    } else {
      // In slices, so that a cancel ends the wait.
      for (std::int64_t left = wait->waitMs; left > 0; left -= 100) {
        if (cancelled()) stop();
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min<std::int64_t>(left, 100)));
      }
    }
  }
}
#endif

}  // namespace crowdy::domains
