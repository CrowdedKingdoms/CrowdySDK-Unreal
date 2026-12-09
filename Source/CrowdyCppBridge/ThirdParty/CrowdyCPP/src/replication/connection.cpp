#include "crowdy/replication/connection.hpp"

#include "crowdy/media/video_frames.hpp"
#include "dispatch.hpp"

#include <chrono>
#include <cstring>
#include <string>
#include <thread>

namespace crowdy::replication {

using wire::MessageType;

Connection::Connection(Config config, std::shared_ptr<ISessionProvider> provider,
                       const core::ICrypto& crypto, const core::IClock& clock,
                       const core::ILogger& logger)
    : config_(std::move(config)),
      provider_(std::move(provider)),
      crypto_(crypto),
      clock_(clock),
      logger_(logger),
      ring_(config_.ringCapacity),
      ownMediaEcho_(config_.ownMediaEcho) {
  setToken(config_.token);
}

Connection::~Connection() { disconnect(); }

void Connection::setHandlers(Handlers handlers) {
  std::lock_guard lock(handlersMutex_);
  handlers_ = std::move(handlers);
}

void Connection::setToken(const TokenInfo& token) {
  std::lock_guard lock(tokenMutex_);
  token_ = token;
  if (auto t = wire::Token64::fromString(token.token)) {
    token64_ = *t;
    // Built once per token rather than per datagram. Null when the provider
    // has no pre-keyed form; the codec then signs the way it always did.
    mac_ = crypto_.makeHmacSha256(token64_.bytes());
  }
}

Connection::Credentials Connection::credentials() const {
  std::lock_guard lock(tokenMutex_);
  return {token64_, mac_, token_.gameTokenId};
}

Connection::Snapshot Connection::snapshot() const {
  Snapshot out;
  out.config = config_;
  out.state = state();
  {
    std::lock_guard lock(tokenMutex_);
    out.config.token = token_;
  }
  {
    std::lock_guard lock(handlersMutex_);
    out.handlers = handlers_;
  }
  {
    std::lock_guard lock(assignmentMutex_);
    out.endpoint = assignment_;
  }
  return out;
}

wire::Token64 Connection::tokenSnapshot() const {
  std::lock_guard lock(tokenMutex_);
  return token64_;
}

Connection::Stats Connection::stats() const {
  std::lock_guard lock(statsMutex_);
  return stats_;
}

void Connection::setState(ConnState next) {
  const ConnState prev = state_.exchange(next, std::memory_order_acq_rel);
  if (prev == next) return;
  // A session starts with its assignment: the first connect and each reassignment.
  if (next == ConnState::Connecting) sessionEpoch_.fetch_add(1, std::memory_order_acq_rel);
  Event e;
  e.kind = Event::Kind::Status;
  e.statusValue = next;
  e.len = 0;
  if (ring_.tryPush(e)) {
    signalEvents();
  }
  // A full ring of data events drops the status event; state() still reports it.
}

void Connection::signalEvents() {
  if (!config_.onEventsReady) return;
  if (eventsSignalled_.exchange(true, std::memory_order_acq_rel)) return;
  config_.onEventsReady();
}

Status Connection::failAssignment(AssignmentFailure why) {
  const Status failed = why.error;
  std::lock_guard lock(assignmentMutex_);
  // A session provider's account of what a server said: bounded before it is kept or logged.
  assignmentFailure_ = bounded(std::move(why));
  return failed;
}

AssignmentFailure Connection::lastAssignmentFailure() const {
  std::lock_guard lock(assignmentMutex_);
  return assignmentFailure_;
}

Status Connection::doAssign() {
  AssignmentFailure why;
  auto assigned = provider_->assignServerOrSayWhy(why);
  if (!assigned.ok()) {
    why.error = assigned.error();
    return failAssignment(std::move(why));
  }
  const Assignment endpoint = assigned.value();

  const std::string& host = connectAddress(endpoint, config_.preferIpv6);
  if (host.empty() || endpoint.clientPort <= 0) {
    return failAssignment({Errc::Rejected, {}, 0, "the assignment names no server"});
  }

  Status st = socket_.open(host, endpoint.clientPort, config_.socketRecvBufferBytes,
                           config_.socketSendBufferBytes);
  if (!st.ok()) return failAssignment({st.code, {}, 0, "the socket to the assigned server did not open"});
  {
    std::lock_guard lock(assignmentMutex_);
    assignment_ = endpoint;
    assignmentFailure_ = AssignmentFailure{};
  }

  readyAtMs_ = clock_.monotonicMillis() + config_.sessionReadyWaitMs;
  lastVerifiedMs_.store(clock_.monotonicMillis(), std::memory_order_relaxed);
  lastRecvMs_.store(0, std::memory_order_relaxed);
  lastSendMs_.store(0, std::memory_order_relaxed);
  lastCapsMs_ = 0;  // a new server knows nothing about us
  presenceRestart();
  {
    // A new nonce per assignment, so a control frame bound to an earlier one is refused.
    std::uint64_t nonce = 0;
    if (!crypto_.randomBytes(reinterpret_cast<std::uint8_t*>(&nonce), sizeof(nonce))) nonce = 0;
    controlNonce_.store(nonce, std::memory_order_release);
  }
  {
    // The new session's first update of each actor is a change, as it is to the server.
    std::lock_guard lock(actorStateMutex_);
    actorStateHashes_.clear();
  }
  legacyReconnectHonoured_ = false;
  return Errc::Ok;
}

Status Connection::connect() {
  {
    std::lock_guard lock(tokenMutex_);
    if (token_.token.size() != wire::kTokenOctets) return Errc::InvalidArgument;
  }
  if (state() == ConnState::Connected || state() == ConnState::Connecting)
    return Errc::Ok;
  // After Inactive the net thread has left its loop; join it before starting another.
  if (!config_.manualPump && netThread_.joinable()) {
    running_.store(false, std::memory_order_release);
    netThread_.join();
  }
  // A reassignment asked for in the session that ended (a COMMAND_RECONNECT, the
  // watchdog, TOKEN_EXPIRED in the same pass as an idle release) must not reassign
  // the session this call is about to assign.
  reconnectRequested_.store(false, std::memory_order_release);
  idleReleased_.store(false, std::memory_order_release);

  setState(ConnState::Connecting);
  Status st = doAssign();
  if (!st.ok()) {
    setState(ConnState::Failed);
    return st;
  }

  if (!config_.manualPump) {
    running_.store(true, std::memory_order_release);
    netThread_ = std::thread([this] { netLoop(); });
  }
  return Errc::Ok;
}

void Connection::disconnect() {
  running_.store(false, std::memory_order_release);
  if (netThread_.joinable()) {
    // The network thread ends its receive pass at the batch in hand (receiveBatch), so this
    // wait does not depend on what is still arriving.
    if (logger_.enabled(core::LogLevel::Debug))
      logger_.log(core::LogLevel::Debug, "disconnect: stopping the network thread");
    netThread_.join();
  }
  // Whatever the last frame queued goes out before the socket does.
  (void)flushSends();
  socket_.close();
  if (state() != ConnState::Closed) setState(ConnState::Closed);
}

// ---------------------------------------------------------------------------
// Send path
//
// Every send*() encodes one complete signed message and hands it to
// transmit(). With Config::bundleSends off that is one datagram per message,
// as it always was. With it on, transmit() appends the message to the pending
// MESSAGE_BUNDLE and the datagram leaves when the window passes (net thread /
// pump()), when the next message would not fit, on flushSends(), before an
// AndWait starts waiting, and on disconnect. A bundle of one is sent
// unwrapped: same bytes as before, no 3-byte wrapper for nothing.
// ---------------------------------------------------------------------------

Status Connection::sendDatagram(const std::uint8_t* data, std::size_t len) {
  Status st = socket_.send(Bytes(data, len));
  if (st.ok()) {
    lastSendMs_.store(clock_.monotonicMillis(), std::memory_order_relaxed);
    std::lock_guard lock(statsMutex_);
    ++stats_.datagramsSent;
    stats_.bytesSent += len;
    return st;
  }
  // A deferred datagram never reached the wire, so it must not advance
  // lastSendMs_: the silence watchdog reassigns when sends are flowing and
  // nothing comes back, and backpressure is not traffic going out.
  {
    std::lock_guard lock(statsMutex_);
    if (st.code == Errc::WouldBlock) {
      ++stats_.sendsDeferred;
    } else {
      ++stats_.sendsFailed;
    }
  }
  // A fault the socket reported (not a full buffer, and not a socket that is closed between
  // two servers) is named, with the operating system's code, at the first and then at every
  // doubling of their count: enough to say which fault it is without a line per datagram.
  if (st.code == Errc::SocketError) {
    const std::uint64_t faults = socketFaults_.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((faults & (faults - 1)) == 0 && logger_.enabled(core::LogLevel::Warn)) {
      logger_.log(core::LogLevel::Warn,
                  "a datagram could not be sent: SocketError, system error " +
                      std::to_string(socket_.lastSendFault()) + " (" + std::to_string(faults) +
                      " so far)");
    }
  }
  return st;
}

void Connection::fleetSessionReleased(std::uint8_t reason) {
  if (fleet_->sessionReleased) fleet_->sessionReleased(reason);
  Event e;
  e.kind = Event::Kind::Fleet;
  e.data[0] = static_cast<std::uint8_t>(MessageType::CommandSessionReleasedBound);
  e.data[1] = reason;
  e.len = 2;
  e.verified = true;
  if (ring_.tryPush(e)) signalEvents();
}

void Connection::countNotOwn(bool wrongApp, const wire::LongSpatialView& view) {
  std::uint64_t count = 0;
  {
    std::lock_guard lock(statsMutex_);
    count = wrongApp ? ++stats_.wrongApp : ++stats_.unsignedNotifications;
  }
  if ((count & (count - 1)) != 0 || !logger_.enabled(core::LogLevel::Warn)) return;
  logger_.log(core::LogLevel::Warn,
              std::string(wrongApp ? "dropped a notification of another app: app "
                                   : "dropped a notification nothing signed: app ") +
                  std::to_string(view.appId) + ", message type " +
                  std::to_string(static_cast<int>(view.type)) + ", chunk (" +
                  std::to_string(view.chunk.x) + ", " + std::to_string(view.chunk.y) + ", " +
                  std::to_string(view.chunk.z) + "), " + std::to_string(count) +
                  " so far. The realtime server should never send a session this: "
                  "report it to Crowded Kingdoms");
}

void Connection::countMessageSent(std::uint8_t type) {
  std::lock_guard lock(statsMutex_);
  ++stats_.messagesSent;
  ++stats_.messagesSentByType[type];
}

Status Connection::transmit(const std::uint8_t* data, std::size_t len) {
  if (len == 0) return Errc::InvalidArgument;

  if (!config_.bundleSends) {
    Status st = sendDatagram(data, len);
    if (st.ok()) countMessageSent(data[0]);
    return st;
  }

  std::lock_guard lock(bundleMutex_);
  const std::int64_t now = clock_.monotonicMillis();

  // Too big to travel inside any bundle: send what is pending, then this one
  // alone. (The server does the same with an oversize notification.)
  if (len > wire::kMaxBundleMemberSize) {
    if (!bundle_.empty()) (void)flushBundleLocked();
    Status st = sendDatagram(data, len);
    if (st.ok()) countMessageSent(data[0]);
    return st;
  }

  // A window of 0 means "next pass, no waiting" for the net thread / pump();
  // it must not mean "every send flushes its predecessor" here, or nothing
  // sent within one frame would ever share a datagram.
  const bool expired = config_.bundleWindowMs > 0 && bundleExpiredLocked(now);
  if (!bundle_.empty() && (expired || !bundle_.fits(len))) {
    Status st = flushBundleLocked();
    // A deferred flush leaves the bundle pending. If this message still fits
    // behind it, take it; otherwise the caller sees the same WouldBlock an
    // unbundled send would have.
    if (!st.ok() && !bundle_.fits(len)) return st;
  }

  const bool opening = bundle_.empty();
  if (opening) bundleOpenedMs_ = now;
  if (!bundle_.append(Bytes(data, len))) return Errc::InvalidArgument;  // cannot happen
  countMessageSent(data[0]);

  // The net thread may be blocked in receive for longer than the window;
  // tell it a bundle just opened so it re-times its wait. Without wake
  // support the thread already bounds its wait (receiveWaitMs).
  if (opening && !config_.manualPump) (void)socket_.wake();
  return Errc::Ok;
}

bool Connection::bundleExpiredLocked(std::int64_t nowMono) const {
  return nowMono - bundleOpenedMs_ >= static_cast<std::int64_t>(config_.bundleWindowMs);
}

Status Connection::flushBundleLocked() {
  if (bundle_.empty()) return Errc::Ok;
  const Bytes datagram = bundle_.datagram();
  const bool wrapped = bundle_.count() > 1;
  Status st = sendDatagram(datagram.data(), datagram.size());
  if (st.ok()) {
    if (wrapped) {
      std::lock_guard lock(statsMutex_);
      ++stats_.bundlesSent;
    }
    bundle_.reset();
  } else if (st.code != Errc::WouldBlock) {
    // A genuine fault: the messages are lost (sendsFailed moved once for the
    // datagram; messagesDropped once per member, since messagesSent already
    // counted them when they joined). A new bundle starts clean rather than
    // re-failing the same bytes forever.
    {
      std::lock_guard lock(statsMutex_);
      stats_.messagesDropped += bundle_.count();
    }
    bundle_.reset();
  }
  // WouldBlock: keep the bundle for the next flush attempt.
  return st;
}

void Connection::flushExpiredBundle() {
  if (!config_.bundleSends) return;
  std::lock_guard lock(bundleMutex_);
  if (!bundle_.empty() && bundleExpiredLocked(clock_.monotonicMillis())) {
    (void)flushBundleLocked();
  }
}

Status Connection::flushSends() {
  if (!config_.bundleSends) return Errc::Ok;
  std::lock_guard lock(bundleMutex_);
  return flushBundleLocked();
}

int Connection::receiveWaitMs(int maxWaitMs) {
  if (!config_.bundleSends) return maxWaitMs;
  std::lock_guard lock(bundleMutex_);
  if (bundle_.empty()) {
    // Nothing pending. If the socket cannot be woken when a bundle opens,
    // never sleep longer than one window so the window still means something.
    if (!socket_.canWake()) {
      const int window = config_.bundleWindowMs > 0 ? config_.bundleWindowMs : 1;
      return window < maxWaitMs ? window : maxWaitMs;
    }
    return maxWaitMs;
  }
  const std::int64_t remaining =
      bundleOpenedMs_ + config_.bundleWindowMs - clock_.monotonicMillis();
  if (remaining <= 0) return 0;
  return remaining < maxWaitMs ? static_cast<int>(remaining) : maxWaitMs;
}

Result<std::uint8_t> Connection::sendLongSpatial(MessageType type, const SpatialSend& p,
                                                 Sender as) {
  if (!socket_.isOpen()) return Errc::NotConnected;
  // One lock for everything the token owns: the id, the key and the pre-keyed
  // MAC used to sign with it. Reading them separately took the same lock twice
  // and could straddle a token rotation.
  const Credentials creds = credentials();

  wire::LongSpatialParams params;
  params.type = type;
  params.appId = config_.appId;
  params.chunk = p.chunk;
  params.distance = p.distance != kTypeDefaultDistance ? p.distance
                    : type == MessageType::ClientAudioPacket || type == MessageType::ClientVideoPacket
                        ? std::uint8_t{1}
                        : std::uint8_t{8};
  params.decay = p.decay;
  params.uuid = p.uuid;
  params.payload = p.payload;
  params.gameTokenId = as != nullptr ? *as : creds.gameTokenId;
  const std::uint32_t number = nextSendNumber();
  params.sequence = static_cast<std::uint8_t>(number);

  std::uint8_t buf[wire::kMaxDatagramSize];
  auto n = wire::encodeLongSpatial(crypto_, params, creds.token, MutableBytes(buf, sizeof(buf)),
                                   creds.mac.get());
  if (!n.ok()) return n.error();
  Status st = transmit(buf, n.value());
  if (!st.ok()) return st.code;
  noteGameplaySend(type, p);
  const std::int64_t player = params.gameTokenId != creds.gameTokenId ? params.gameTokenId : 0;
  if (type == MessageType::ClientActorHeartbeat) {
    noteKeepaliveSent(number, player, p);
  } else if (type == MessageType::ActorUpdateRequest &&
             notPresentCount_.load(std::memory_order_relaxed) != 0) [[unlikely]] {
    noteActorUpdateSent(player, p);
  }
  if (fleet_ && fleet_->sent)
    fleet_->sent(params.sequence, player, type,
                 type == MessageType::ClientActorHeartbeat ? &p : nullptr);
  return params.sequence;
}

// ---------------------------------------------------------------------------
// Keepalives the server refuses (ActorNotPresent)
//
// From realtime servers v0.51.0 a keepalive is accepted only where the player's actor
// update would be. Where the player has no access every keepalive is answered
// [3][sequence][UNAUTHORIZED], every few seconds, for as long as it is sent, and it must go
// on being sent at the same rate: access granted later admits the next one. So the
// connection changes nothing on such a refusal. It makes one report for the actor and the
// place, keeps it readable, and ends it when a keepalive there is accepted, the actor moves
// or its keepalives stop. A player's session is sent the refusal unsigned, so the report is
// all that an unsigned refusal can cause here.
// ---------------------------------------------------------------------------

void Connection::noteKeepaliveSent(std::uint32_t number, std::int64_t player, const SpatialSend& p) {
  const std::int64_t now = clock_.monotonicMillis();
  std::lock_guard lock(presenceMutex_);
  KeepaliveSent& sent = keepalivesSent_[static_cast<std::uint8_t>(number)];
  sent.set = true;
  sent.number = number;
  sent.sentAtMs = now;
  sent.player = player;
  sent.uuid = p.uuid;
  sent.chunk = p.chunk;
  const auto it = notPresent_.find(PresenceKey{player, p.uuid});
  if (it == notPresent_.end()) return;
  if (!(it->second.report.chunk == p.chunk)) {
    endReportLocked(it, NotPresentEnd::Moved);
    return;
  }
  it->second.lastKeepaliveMs = now;
  if (it->second.unansweredSinceMs == 0) it->second.unansweredSinceMs = now;
}

void Connection::noteActorUpdateSent(std::int64_t player, const SpatialSend& p) {
  std::lock_guard lock(presenceMutex_);
  const auto it = notPresent_.find(PresenceKey{player, p.uuid});
  if (it != notPresent_.end() && !(it->second.report.chunk == p.chunk))
    endReportLocked(it, NotPresentEnd::Moved);
}

std::optional<Connection::KeepaliveSent> Connection::keepaliveAnswered(std::uint8_t sequence) const {
  const std::int64_t now = clock_.monotonicMillis();
  const std::uint32_t next = sendNumber_.load(std::memory_order_relaxed);
  std::lock_guard lock(presenceMutex_);
  const KeepaliveSent& sent = keepalivesSent_[sequence];
  // The keepalive is still the last message under its number (the next one is 256 on), and
  // it left within the time a refusal takes.
  if (!sent.set || next - sent.number > 256 || now - sent.sentAtMs > kKeepaliveAnswerWaitMs)
    return std::nullopt;
  return sent;
}

std::optional<ActorNotPresent> Connection::keepaliveRefused(const KeepaliveSent& sent,
                                                            std::uint8_t sequence, bool verified) {
  std::lock_guard lock(presenceMutex_);
  const PresenceKey key{sent.player, sent.uuid};
  if (auto it = notPresent_.find(key); it != notPresent_.end()) {
    if (it->second.report.chunk == sent.chunk) {
      // Refused there again: the report stands. A keepalive sent after this one is still
      // to be answered.
      NotPresentReport& standing = it->second;
      standing.unansweredSinceMs = standing.lastKeepaliveMs > sent.sentAtMs ? standing.lastKeepaliveMs : 0;
      return std::nullopt;
    }
    // A late answer about a place the actor has left: the report for where it is stands.
    return std::nullopt;
  }
  if (notPresent_.size() >= kMaxNotPresentReports) return std::nullopt;
  NotPresentReport made;
  made.report.uuid = sent.uuid;
  made.report.chunk = sent.chunk;
  made.report.sequence = sequence;
  made.report.verified = verified;
  made.report.playerGameTokenId = sent.player;
  made.lastKeepaliveMs = sent.sentAtMs;
  const ActorNotPresent report = made.report;
  notPresent_.emplace(key, std::move(made));
  notPresentCount_.store(notPresent_.size(), std::memory_order_relaxed);
  {
    std::lock_guard stats(statsMutex_);
    ++stats_.notPresentReports;
  }
  return report;
}

void Connection::endReportLocked(std::map<PresenceKey, NotPresentReport>::iterator it,
                                 NotPresentEnd why) {
  notPresentEnded_.emplace_back(it->second.report, why);
  notPresent_.erase(it);
  notPresentCount_.store(notPresent_.size(), std::memory_order_relaxed);
  notPresentEndedCount_.store(notPresentEnded_.size(), std::memory_order_relaxed);
}

void Connection::noteActorEchoed(const core::ActorUuid& uuid, const wire::ChunkCoord& chunk) {
  std::lock_guard lock(presenceMutex_);
  const auto it = notPresent_.find(PresenceKey{0, uuid});
  if (it != notPresent_.end() && it->second.report.chunk == chunk)
    endReportLocked(it, NotPresentEnd::Accepted);
}

void Connection::presencePass(const Handlers& handlers) {
  const std::int64_t now = clock_.monotonicMillis();
  std::vector<std::pair<ActorNotPresent, NotPresentEnd>> ended;
  {
    std::lock_guard lock(presenceMutex_);
    for (auto it = notPresent_.begin(); it != notPresent_.end();) {
      const NotPresentReport& standing = it->second;
      const auto here = it++;
      if (standing.unansweredSinceMs != 0 && now - standing.unansweredSinceMs >= kKeepaliveAnswerWaitMs) {
        endReportLocked(here, NotPresentEnd::Accepted);
      } else if (now - standing.lastKeepaliveMs >= kNotPresentIdleMs) {
        endReportLocked(here, NotPresentEnd::Stopped);
      }
    }
    ended.swap(notPresentEnded_);
    notPresentEndedCount_.store(0, std::memory_order_relaxed);
  }
  if (!handlers.notPresentEnded) return;
  for (const auto& [report, why] : ended) handlers.notPresentEnded(report, why);
}

void Connection::presenceRestart() {
  if (notPresentCount_.load(std::memory_order_relaxed) == 0) return;
  std::lock_guard lock(presenceMutex_);
  // Keepalives sent to the server the connection left get no answer, and that is not
  // acceptance: the first one on the new assignment is the one to wait on.
  for (auto& [key, standing] : notPresent_) standing.unansweredSinceMs = 0;
  for (KeepaliveSent& sent : keepalivesSent_) sent.set = false;
}

std::optional<ActorNotPresent> Connection::notPresentFor(std::int64_t player,
                                                         const core::ActorUuid& uuid) const {
  if (notPresentCount_.load(std::memory_order_relaxed) == 0) return std::nullopt;
  std::lock_guard lock(presenceMutex_);
  const auto it = notPresent_.find(PresenceKey{player, uuid});
  if (it == notPresent_.end()) return std::nullopt;
  return it->second.report;
}

void Connection::noteGameplaySend(MessageType type, const SpatialSend& p) {
  switch (type) {
    case MessageType::ActorUpdateRequest:
      if (!actorStateChanged(p)) return;
      break;
    case MessageType::VoxelUpdateRequest:
    case MessageType::ClientAudioPacket:
    case MessageType::ClientTextPacket:
    case MessageType::ClientEventNotification:
    case MessageType::GenericSpatial1:
    case MessageType::SingleActorMessage:
    case MessageType::ClientVideoPacket:
    case MessageType::ChannelMessageRequest:
    case MessageType::ChannelMessageRangedRequest:
    case MessageType::ChannelAudioRequest:
      break;
    default:
      return;  // heartbeats and capability notices are not input
  }
  lastGameplayMs_.store(clock_.monotonicMillis(), std::memory_order_release);
}

bool Connection::actorStateChanged(const SpatialSend& p) {
  std::uint64_t hash = 1469598103934665603ULL;  // FNV-1a over the payload
  for (std::uint8_t byte : p.payload) hash = (hash ^ byte) * 1099511628211ULL;
  std::lock_guard lock(actorStateMutex_);
  if (auto it = actorStateHashes_.find(p.uuid); it != actorStateHashes_.end()) {
    const bool changed = it->second != hash;
    it->second = hash;
    return changed;
  }
  if (actorStateHashes_.size() >= kMaxTrackedActors) return false;
  actorStateHashes_.emplace(p.uuid, hash);
  return true;
}

bool Connection::honourLegacyReconnect() {
  const std::int64_t first = config_.legacyReconnectWindowMs;
  if (first <= 0) return true;
  if (legacyReconnectHonoured_) return false;
  const std::int64_t now = clock_.monotonicMillis();
  const std::int64_t most = std::max(first, kLegacyReconnectWindowMaxMs);
  if (lastLegacyReconnectMs_ > 0) {
    const std::int64_t since = now - lastLegacyReconnectMs_;
    if (since < legacyReconnectWindowMs_) return false;
    legacyReconnectWindowMs_ = since >= most ? first : std::min(legacyReconnectWindowMs_ * 2, most);
  } else {
    legacyReconnectWindowMs_ = first;
  }
  lastLegacyReconnectMs_ = now;
  legacyReconnectHonoured_ = true;
  return true;
}

bool Connection::idleReleaseFollowsInput() const {
  if (config_.idleReleaseGuardMs <= 0) return false;
  const std::int64_t last = lastGameplayMs_.load(std::memory_order_acquire);
  return last > 0 && clock_.monotonicMillis() - last < config_.idleReleaseGuardMs;
}

Result<std::uint8_t> Connection::sendVoxelUpdate(const wire::ChunkCoord& chunk,
                                                 const core::ActorUuid& uuid, std::int16_t x,
                                                 std::int16_t y, std::int16_t z,
                                                 std::int16_t voxelType, Bytes voxelState,
                                                 std::uint8_t distance, wire::DecayRate decay) {
  return sendVoxelUpdateAs(nullptr, chunk, uuid, x, y, z, voxelType, voxelState, distance, decay);
}

Result<std::uint8_t> Connection::sendVoxelUpdateAs(Sender as, const wire::ChunkCoord& chunk,
                                                   const core::ActorUuid& uuid, std::int16_t x,
                                                   std::int16_t y, std::int16_t z,
                                                   std::int16_t voxelType, Bytes voxelState,
                                                   std::uint8_t distance, wire::DecayRate decay) {
  if (voxelState.size() > wire::voxel::kMaxStateSize) return Errc::InvalidArgument;
  std::uint8_t payload[wire::kMaxLongSpatialPayload];
  auto pn = wire::encodeVoxelPayload(x, y, z, voxelType, voxelState,
                                     MutableBytes(payload, sizeof(payload)));
  if (!pn.ok()) return pn.error();
  SpatialSend p;
  p.chunk = chunk;
  p.uuid = uuid;
  p.payload = Bytes(payload, pn.value());
  p.distance = distance;
  p.decay = decay;
  return sendLongSpatial(MessageType::VoxelUpdateRequest, p, as);
}

Result<std::uint8_t> Connection::sendClientEvent(const wire::ChunkCoord& chunk,
                                                 const core::ActorUuid& uuid,
                                                 std::uint16_t eventType, Bytes state,
                                                 std::uint8_t distance, wire::DecayRate decay) {
  return sendClientEventAs(nullptr, chunk, uuid, eventType, state, distance, decay);
}

Result<std::uint8_t> Connection::sendClientEventAs(Sender as, const wire::ChunkCoord& chunk,
                                                   const core::ActorUuid& uuid,
                                                   std::uint16_t eventType, Bytes state,
                                                   std::uint8_t distance, wire::DecayRate decay) {
  std::uint8_t payload[wire::kMaxLongSpatialPayload];
  auto pn = wire::encodeEventPayload(eventType, state, MutableBytes(payload, sizeof(payload)));
  if (!pn.ok()) return pn.error();
  SpatialSend p;
  p.chunk = chunk;
  p.uuid = uuid;
  p.payload = Bytes(payload, pn.value());
  p.distance = distance;
  p.decay = decay;
  return sendLongSpatial(MessageType::ClientEventNotification, p, as);
}

Result<std::size_t> Connection::sendVideoFrame(const wire::ChunkCoord& chunk,
                                               const core::ActorUuid& uuid, Bytes frame,
                                               std::uint16_t frameId, std::uint8_t codec,
                                               std::uint8_t distance, wire::DecayRate decay) {
  return sendVideoFrameAs(nullptr, chunk, uuid, frame, frameId, codec, distance, decay);
}

Result<std::size_t> Connection::sendVideoFrameAs(Sender as, const wire::ChunkCoord& chunk,
                                                 const core::ActorUuid& uuid, Bytes frame,
                                                 std::uint16_t frameId, std::uint8_t codec,
                                                 std::uint8_t distance, wire::DecayRate decay) {
  const auto fragments =
      media::fragmentFrame(frame, frameId, static_cast<media::VideoCodec>(codec));
  if (fragments.empty()) return Errc::InvalidArgument;  // empty, or > 16 fragments
  for (const auto& fragment : fragments) {
    SpatialSend p;
    p.chunk = chunk;
    p.uuid = uuid;
    p.payload = Bytes(fragment.data(), fragment.size());
    p.distance = distance;
    p.decay = decay;
    auto r = sendLongSpatial(MessageType::ClientVideoPacket, p, as);
    if (!r.ok()) return r.error();
  }
  return fragments.size();
}

Result<std::uint8_t> Connection::sendSingleActorMessage(const wire::ChunkCoord& targetChunk,
                                                        const core::ActorUuid& targetUuid,
                                                        Bytes payload) {
  return sendSingleActorMessageAs(nullptr, targetChunk, targetUuid, payload);
}

Result<std::uint8_t> Connection::sendSingleActorMessageAs(Sender as,
                                                          const wire::ChunkCoord& targetChunk,
                                                          const core::ActorUuid& targetUuid,
                                                          Bytes payload) {
  SpatialSend p;
  p.chunk = targetChunk;
  p.uuid = targetUuid;
  p.payload = payload;
  p.distance = 0;  // ignored by the server for single-actor messages
  p.decay = wire::DecayRate::None;
  return sendLongSpatial(MessageType::SingleActorMessage, p, as);
}

Result<std::uint8_t> Connection::sendChannelMessage(std::int64_t channelId,
                                                    const core::ActorUuid& uuid, Bytes payload) {
  return sendChannelRequest(MessageType::ChannelMessageRequest, channelId, uuid, payload);
}

Result<std::uint8_t> Connection::sendChannelAudio(std::int64_t channelId,
                                                  const core::ActorUuid& uuid, Bytes payload) {
  return sendChannelRequest(MessageType::ChannelAudioRequest, channelId, uuid, payload);
}

Result<std::uint8_t> Connection::sendChannelRequest(MessageType type, std::int64_t channelId,
                                                    const core::ActorUuid& uuid, Bytes payload,
                                                    Sender as) {
  if (!socket_.isOpen()) return Errc::NotConnected;
  const Credentials creds = credentials();

  wire::ChannelMessageParams params;
  params.channelId = channelId;
  params.uuid = uuid;
  params.payload = payload;
  params.gameTokenId = as != nullptr ? *as : creds.gameTokenId;
  params.sequence = static_cast<std::uint8_t>(nextSendNumber());

  std::uint8_t buf[wire::kMaxDatagramSize];
  auto n = wire::encodeChannelRequest(type, crypto_, params, creds.token,
                                      MutableBytes(buf, sizeof(buf)), creds.mac.get());
  if (!n.ok()) return n.error();
  Status st = transmit(buf, n.value());
  if (!st.ok()) return st.code;
  noteGameplaySend(type, SpatialSend{});
  if (fleet_ && fleet_->sent)
    fleet_->sent(params.sequence, params.gameTokenId != creds.gameTokenId ? params.gameTokenId : 0,
                 type, nullptr);
  return params.sequence;
}

Result<std::uint8_t> Connection::sendRangedChannelMessage(std::int64_t channelId,
                                                          const core::ActorUuid& uuid,
                                                          Bytes payload,
                                                          const wire::ChunkCoord& origin,
                                                          std::uint32_t maxDistance) {
  return sendRangedChannelMessageAs(nullptr, channelId, uuid, payload, origin, maxDistance);
}

Result<std::uint8_t> Connection::sendRangedChannelMessageAs(Sender as, std::int64_t channelId,
                                                            const core::ActorUuid& uuid,
                                                            Bytes payload,
                                                            const wire::ChunkCoord& origin,
                                                            std::uint32_t maxDistance) {
  if (!socket_.isOpen()) return Errc::NotConnected;
  if (maxDistance > wire::channel_ranged::kMaxDistance) return Errc::InvalidArgument;
  const Credentials creds = credentials();

  wire::RangedChannelMessageParams params;
  params.channelId = channelId;
  params.uuid = uuid;
  params.appId = config_.appId;
  params.origin = origin;
  params.maxDistance = maxDistance;
  params.payload = payload;
  params.gameTokenId = as != nullptr ? *as : creds.gameTokenId;
  params.sequence = static_cast<std::uint8_t>(nextSendNumber());

  std::uint8_t buf[wire::kMaxDatagramSize];
  auto n = wire::encodeRangedChannelMessage(crypto_, params, creds.token,
                                            MutableBytes(buf, sizeof(buf)), creds.mac.get());
  if (!n.ok()) return n.error();
  Status st = transmit(buf, n.value());
  if (!st.ok()) return st.code;
  noteGameplaySend(MessageType::ChannelMessageRangedRequest, SpatialSend{});
  if (fleet_ && fleet_->sent)
    fleet_->sent(params.sequence, params.gameTokenId != creds.gameTokenId ? params.gameTokenId : 0,
                 MessageType::ChannelMessageRangedRequest, nullptr);
  return params.sequence;
}

Result<std::uint8_t> Connection::sendCapabilities() {
  // [u32 flags][8B nonce]: the nonce follows the flags whenever kBoundControl is set.
  std::uint8_t payload[4 + wire::kControlNonceSize];
  const std::uint64_t nonce = controlNonce_.load(std::memory_order_acquire);
  std::uint32_t flags =
      nonce != 0 ? wire::ClientCapability::kAll
                 : (wire::ClientCapability::kAll & ~wire::ClientCapability::kBoundControl);
  if (ownMediaEcho_.load(std::memory_order_acquire)) flags |= wire::ClientCapability::kOwnMediaEcho;
  if (fleet_) flags |= fleet_->capabilities.load(std::memory_order_acquire);
  le::writeU32(payload, flags);
  std::memcpy(payload + 4, &nonce, wire::kControlNonceSize);
  SpatialSend p;
  p.chunk = wire::ChunkCoord{};
  p.distance = 0;
  p.decay = wire::DecayRate::None;
  p.payload = Bytes(payload, nonce != 0 ? sizeof(payload) : 4);
  return sendLongSpatial(MessageType::ClientCapabilities, p);
}

void Connection::setOwnMediaEcho(bool on) {
  if (ownMediaEcho_.exchange(on, std::memory_order_acq_rel) == on) return;
  if (config_.advertiseCapabilities && state() == ConnState::Connected) (void)sendCapabilities();
}

Result<std::uint8_t> Connection::sendSpeakerLists(const SpeakerList& voice, const SpeakerList& video,
                                                  Sender as) {
  // [voiceMode][voiceCount][videoMode][videoCount][names x 32B]
  std::vector<std::uint8_t> payload(4 + (voice.names.size() + video.names.size()) *
                                            sizeof(core::ActorUuid));
  payload[0] = static_cast<std::uint8_t>(voice.mode);
  payload[1] = static_cast<std::uint8_t>(voice.names.size());
  payload[2] = static_cast<std::uint8_t>(video.mode);
  payload[3] = static_cast<std::uint8_t>(video.names.size());
  std::size_t off = 4;
  for (const auto* list : {&voice.names, &video.names}) {
    for (const core::ActorUuid& name : *list) {
      std::memcpy(payload.data() + off, name.data(), name.size());
      off += name.size();
    }
  }
  SpatialSend p;
  p.chunk = wire::ChunkCoord{};
  p.distance = 0;
  p.decay = wire::DecayRate::None;
  p.payload = Bytes(payload.data(), payload.size());
  return sendLongSpatial(MessageType::ClientMediaSpeakers, p, as);
}

Status Connection::setSpeakers(SpeakerList voice, SpeakerList video) {
  if (voice.names.size() > wire::kMaxSpeakers || video.names.size() > wire::kMaxSpeakers)
    return Errc::InvalidArgument;
  {
    std::lock_guard lock(speakersMutex_);
    if (voice.mode != wire::SpeakerMode::Keep)
      voiceSpeakers_ = voice.mode == wire::SpeakerMode::Only
                           ? std::optional<std::vector<core::ActorUuid>>(voice.names)
                           : std::nullopt;
    if (video.mode != wire::SpeakerMode::Keep)
      videoSpeakers_ = video.mode == wire::SpeakerMode::Only
                           ? std::optional<std::vector<core::ActorUuid>>(video.names)
                           : std::nullopt;
  }
  if (state() != ConnState::Connected) return Errc::Ok;
  // One kind a message: 32 names of each would not fit one datagram.
  if (voice.mode != wire::SpeakerMode::Keep) {
    const auto sent = sendSpeakerLists(voice, SpeakerList::keep());
    if (!sent.ok()) return sent.error();
  }
  if (video.mode != wire::SpeakerMode::Keep) {
    const auto sent = sendSpeakerLists(SpeakerList::keep(), video);
    if (!sent.ok()) return sent.error();
  }
  return Errc::Ok;
}

void Connection::resendSpeakerLists() {
  std::optional<std::vector<core::ActorUuid>> voice;
  std::optional<std::vector<core::ActorUuid>> video;
  {
    std::lock_guard lock(speakersMutex_);
    voice = voiceSpeakers_;
    video = videoSpeakers_;
  }
  if (voice) (void)sendSpeakerLists(SpeakerList::only(std::move(*voice)), SpeakerList::keep());
  if (video) (void)sendSpeakerLists(SpeakerList::keep(), SpeakerList::only(std::move(*video)));
}

Result<std::uint8_t> Connection::sendHeartbeat(const wire::ChunkCoord& chunk,
                                               const core::ActorUuid& uuid) {
  return sendHeartbeatAs(nullptr, chunk, uuid);
}

Result<std::uint8_t> Connection::sendHeartbeatAs(Sender as, const wire::ChunkCoord& chunk,
                                                 const core::ActorUuid& uuid) {
  SpatialSend p;
  p.chunk = chunk;
  p.uuid = uuid;
  p.distance = 0;
  p.decay = wire::DecayRate::None;
  return sendLongSpatial(MessageType::ClientActorHeartbeat, p, as);
}

// ---------------------------------------------------------------------------
// Receive path
// ---------------------------------------------------------------------------

#if defined(_MSC_VER)
#define CROWDY_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define CROWDY_NOINLINE __attribute__((noinline))
#else
#define CROWDY_NOINLINE
#endif

namespace {

// Whether a GENERIC_ERROR_MESSAGE is one a connection reads: 3 bytes, or for a fleet session
// 3 or 11 (realtime servers v0.52.0). OUT OF LINE ON PURPOSE. A refusal is rare, and with
// this test written inline in handleDatagram every received message cost about 30 ns more
// (0.98.0: 7% on plain bundles, 9% on signed ones, benchmarks/README.md "bench_receive
// (0.98.1)"). The branch is never taken by an actor update; the cost was in the code the
// compiler made for the per-message path around it.
CROWDY_NOINLINE bool refusalWellFormed(bool fleet, Bytes message) {
  return fleet ? wire::parseFleetRefusal(message).ok() : wire::parseGenericError(message).ok();
}

}  // namespace

bool Connection::admitFleetFrame(Bytes& message, bool signedBundle, const Credentials& creds,
                                 std::int64_t now) {
  const std::uint8_t type = message[0];
  const wire::Token64& token = creds.token;
  // A fleet session's frames. Inside a signed bundle the bundle's HMAC, checked
  // above, vouches for them. Anywhere else (alone, or in a plain bundle) each is
  // followed by its own HMAC, which is checked and taken off here; what is queued is
  // the frame without it, so the largest datagram (1,242 bytes) queues as 1,210.
  Errc verdict = Errc::Ok;
  if (!signedBundle && type == static_cast<std::uint8_t>(MessageType::FleetPlayerChanged) &&
      message.size() <= wire::kHmacTagSize) {
    // A notice too short to hold an HMAC came without one: nothing shows the realtime
    // server sent it (the wire contract's fixture counts it with the HMAC failures).
    verdict = Errc::HmacMismatch;
  } else if (!signedBundle) {
    const auto frame = wire::verifyFleetFrame(crypto_, message, token, creds.mac.get());
    if (frame.ok()) {
      message = frame.value();
      lastVerifiedMs_.store(now, std::memory_order_relaxed);
    } else {
      verdict = frame.error();
    }
  }
  if (verdict != Errc::Ok) {
    // dropped below
  } else if (type == static_cast<std::uint8_t>(MessageType::FleetCarryResult)) {
    verdict = wire::parseFleetCarryResult(message).error();
  } else if (type == static_cast<std::uint8_t>(MessageType::FleetReleased)) {
    verdict = wire::parseFleetReleased(message).error();
  } else if (type == static_cast<std::uint8_t>(MessageType::FleetPlayerChanged)) {
    // 10 bytes exactly, with a `what` that is not 0 (realtime servers v0.52.0).
    verdict = wire::parseFleetPlayerChanged(message).error();
  } else {
    // The notification inside is what a player's own session would have been sent, in
    // its unsigned form: nothing here is taken on its own word.
    const auto delivery = wire::parseFleetDelivery(message);
    if (!delivery.ok()) {
      verdict = delivery.error();
    } else if (delivery->channel()) {
      verdict = wire::parseFleetDeliveredChannel(delivery->notification).error();
    } else {
      const auto inner = wire::parseFleetDeliveredSpatial(delivery->notification);
      if (!inner.ok()) {
        verdict = inner.error();
      } else if (inner->appId != config_.appId) {
        // Signed, and another app's: not this session's, whoever it lists.
        countNotOwn(/*wrongApp=*/true, inner.value());
        return false;
      }
    }
  }
  if (verdict != Errc::Ok) {
    std::lock_guard lock(statsMutex_);
    if (verdict == Errc::HmacMismatch) ++stats_.hmacFailures;
    else ++stats_.malformed;
    return false;
  }
  return true;
}

void Connection::handleDatagram(Bytes datagram) {
  {
    std::lock_guard lock(statsMutex_);
    ++stats_.datagramsReceived;
    stats_.bytesReceived += datagram.size();
  }
  // The one clock read of a datagram: the time it arrived, and the time of what verifies in it.
  const std::int64_t now = clock_.monotonicMillis();
  lastRecvMs_.store(now, std::memory_order_relaxed);

  // The bound forms (Buddy v0.45.0) carry this assignment's nonce inside their signature, so
  // a verified one cannot be a frame captured earlier: it is final, without the idle guard.
  if (!datagram.empty() &&
      (datagram[0] == static_cast<std::uint8_t>(MessageType::CommandReconnectBound) ||
       datagram[0] == static_cast<std::uint8_t>(MessageType::CommandSessionReleasedBound) ||
       datagram[0] == static_cast<std::uint8_t>(MessageType::ControlBoundAck))) {
    std::uint8_t nonce[wire::kControlNonceSize];
    const std::uint64_t n = controlNonce_.load(std::memory_order_acquire);
    std::memcpy(nonce, &n, sizeof(nonce));
    const wire::Token64 token = tokenSnapshot();
    const bool reconnect =
        datagram[0] == static_cast<std::uint8_t>(MessageType::CommandReconnectBound);
    const bool ack = datagram[0] == static_cast<std::uint8_t>(MessageType::ControlBoundAck);
    Errc verdict = Errc::Ok;
    std::uint8_t reason = 0;
    if (ack) {
      verdict = wire::verifyControlBoundAck(crypto_, datagram, token, nonce).code;
    } else if (reconnect) {
      verdict = wire::verifyCommandReconnectBound(crypto_, datagram, token, nonce).code;
    } else {
      const auto r = wire::verifySessionReleasedBound(crypto_, datagram, token, nonce);
      if (r.ok()) reason = r.value();
      else verdict = r.error();
    }
    if (n == 0) verdict = Errc::Rejected;  // we never asked for bound frames
    if (verdict == Errc::Ok) {
      lastVerifiedMs_.store(now, std::memory_order_relaxed);
      if (ack) {
        // Bound to the nonce it verified: after a reassignment it matches nothing.
        boundNonce_.store(n, std::memory_order_release);
        std::lock_guard lock(statsMutex_);
        ++stats_.boundControlAcks;
      } else if (reconnect) {
        reconnectRequested_.store(true, std::memory_order_release);
      } else if (reason == static_cast<std::uint8_t>(wire::ReleaseReason::Idle)) {
        idleReleased_.store(true, std::memory_order_release);
      } else if (fleet_) {
        // The server ended this fleet session (its token was deauthorized or expired, or
        // the server lets it go): a refresh is due now. A player's connection keeps to the
        // watchdog or the next reassignment for these reasons, as before.
        fleetSessionReleased(reason);
      }
    } else {
      std::lock_guard lock(statsMutex_);
      if (verdict == Errc::Rejected) ++stats_.staleBoundControl;
      else ++stats_.hmacFailures;
    }
    return;
  }

  // Once the server acknowledged the bound forms on this assignment, it sends no legacy 22
  // or 28 on it: one that arrives was captured earlier and sent again.
  if (!datagram.empty() &&
      (datagram[0] == static_cast<std::uint8_t>(MessageType::CommandReconnect) ||
       datagram[0] == static_cast<std::uint8_t>(MessageType::CommandSessionReleased))) {
    const std::uint64_t current = controlNonce_.load(std::memory_order_acquire);
    if (current != 0 && boundNonce_.load(std::memory_order_acquire) == current) {
      std::lock_guard lock(statsMutex_);
      ++stats_.legacyControlDropped;
      return;
    }
  }

  // COMMAND_RECONNECT is always its own datagram; verify before acting.
  if (!datagram.empty() &&
      datagram[0] == static_cast<std::uint8_t>(MessageType::CommandReconnect)) {
    const wire::Token64 token = tokenSnapshot();
    if (wire::verifyCommandReconnect(crypto_, datagram, token).ok()) {
      if (honourLegacyReconnect()) {
        reconnectRequested_.store(true, std::memory_order_release);
      } else {
        std::lock_guard lock(statsMutex_);
        ++stats_.legacyReconnectsSuppressed;
      }
    } else {
      std::lock_guard lock(statsMutex_);
      ++stats_.hmacFailures;
    }
    return;
  }

  // COMMAND_SESSION_RELEASED for idleness ends the session for good (2026-11-10): the
  // player stopped playing, and reassigning would hold the session the timeout ended.
  // Other reasons keep their old handling (the watchdog, or the next reassignment).
  if (!datagram.empty() &&
      datagram[0] == static_cast<std::uint8_t>(MessageType::CommandSessionReleased)) {
    const auto reason = wire::verifySessionReleased(crypto_, datagram, tokenSnapshot());
    if (!reason.ok()) {
      std::lock_guard lock(statsMutex_);
      ++stats_.hmacFailures;
    } else if (reason.value() == static_cast<std::uint8_t>(wire::ReleaseReason::Idle)) {
      if (idleReleaseFollowsInput()) {
        // Unless that input was lost or refused, only a captured release sent again
        // can follow it. A reassignment costs a reconnect; ending the session would
        // stop a player who is playing.
        {
          std::lock_guard lock(statsMutex_);
          ++stats_.idleReleasesAfterInput;
        }
        if (logger_.enabled(core::LogLevel::Warn)) {
          logger_.log(core::LogLevel::Warn,
                      "idle release right after this client's own input; reassigning instead");
        }
        reconnectRequested_.store(true, std::memory_order_release);
      } else {
        idleReleased_.store(true, std::memory_order_release);
      }
    } else if (fleet_) {
      // As the bound form above: any other reason ends a fleet session, and a refresh is
      // due now. (Once the server acknowledged the bound forms this legacy form is dropped
      // before it gets here: it signs fixed bytes, so one captured earlier would verify.)
      fleetSessionReleased(reason.value());
    }
    return;
  }

  // Read once for the whole datagram: a bundle can carry many notifications and
  // each one is verified with the same key.
  const Credentials creds = credentials();
  const wire::Token64& token = creds.token;

  // MESSAGE_BUNDLE_SIGNED (Buddy v0.30.0): one HMAC over the datagram, verified
  // here (always -- it is one per datagram); its members carry none of their own,
  // so verifyLongSpatial below sees containsAuth = 0 and passes them through.
  const bool signedBundle =
      !datagram.empty() && datagram[0] == static_cast<std::uint8_t>(MessageType::MessageBundleSigned);
  if (signedBundle) {
    {
      std::lock_guard lock(statsMutex_);
      ++stats_.signedBundlesReceived;
    }
    if (!wire::verifySignedBundle(crypto_, datagram, token, creds.mac.get()).ok()) {
      std::lock_guard lock(statsMutex_);
      ++stats_.hmacFailures;
      return;
    }
    lastVerifiedMs_.store(now, std::memory_order_relaxed);
  }
  bool queued = false;
  Status bundleStatus = wire::forEachMessage(datagram, [&](Bytes message) {
    if (message.empty()) return;
    const std::uint8_t type = message[0];

    Event e;
    if (type == static_cast<std::uint8_t>(MessageType::GenericError)) {
      // A fleet session is sent a refusal in 3 bytes or, from realtime servers v0.52.0 when
      // it asked, in 11 (the last 8 the game token id the refused message named). It reads
      // both lengths at any time and nothing else: the length says which form it is. A
      // player's connection is only ever sent three bytes and reads them as before.
      if (!refusalWellFormed(static_cast<bool>(fleet_), message)) {
        std::lock_guard lock(statsMutex_);
        ++stats_.malformed;
        return;
      }
      e.kind = Event::Kind::Error;
    } else if (type == static_cast<std::uint8_t>(MessageType::ChannelMessageNotification) ||
               type == static_cast<std::uint8_t>(MessageType::ChannelAudioNotification)) {
      if (!wire::parseChannelNotification(message).ok()) {
        std::lock_guard lock(statsMutex_);
        ++stats_.malformed;
        return;
      }
      e.kind = Event::Kind::Channel;
    } else if (wire::isClientOnlyControlType(type)) {
      // Client-originated. Sharing the long-spatial layout must not enqueue a
      // server echo as a spatial notification; a client never expects one back.
      return;
    } else if (fleet_ && (type == static_cast<std::uint8_t>(MessageType::FleetCarryResult) ||
                          type == static_cast<std::uint8_t>(MessageType::FleetReleased) ||
                          type == static_cast<std::uint8_t>(MessageType::FleetDelivery) ||
                          type == static_cast<std::uint8_t>(MessageType::FleetPlayerChanged))) {
      // A fleet session's own frames, read out of line: a player's connection is never
      // sent one, and its path through here stays as short as it was before them.
      if (!admitFleetFrame(message, signedBundle, creds, now)) return;
      e.kind = Event::Kind::Fleet;
    } else if (wire::isLongSpatialLayout(type)) {
      auto parsed = wire::parseLongSpatial(message);
      if (!parsed.ok()) {
        std::lock_guard lock(statsMutex_);
        ++stats_.malformed;
        return;
      }
      if (config_.verifyNotifications &&
          !wire::verifyLongSpatial(crypto_, message, token, creds.mac.get()).ok()) {
        std::lock_guard lock(statsMutex_);
        ++stats_.hmacFailures;
        return;
      }
      if (parsed->containsAuth && config_.verifyNotifications)
        lastVerifiedMs_.store(now, std::memory_order_relaxed);
      // Nothing signed it: no HMAC of its own, and not a member of a signed bundle whose HMAC
      // held. The realtime servers sign every long-spatial notification they send a session,
      // so this one did not come from them. A fleet session never takes it. A player's
      // connection takes it only when the application switched verification off
      // (Config::verifyNotifications), as it then takes one whose HMAC it did not check.
      if (!signedBundle && !parsed->containsAuth && (fleet_ || config_.verifyNotifications))
          [[unlikely]] {
        countNotOwn(/*wrongApp=*/false, parsed.value());
        return;
      }
      // Another app's, however it was signed: a connection is in one app (Config::appId), so
      // this is not its own. A player's connection that was given no app (0) has nothing to
      // compare, and a notification that names no app (0) names no other app.
      if (parsed->appId != config_.appId &&
          (fleet_ || (parsed->appId != 0 && config_.appId != 0))) [[unlikely]] {
        countNotOwn(/*wrongApp=*/true, parsed.value());
        return;
      }
      {
        std::lock_guard lock(statsMutex_);
        stats_.lastServerEpochMs = parsed->epochMillisOrTokenId;
      }
      e.kind = Event::Kind::Spatial;
    } else {
      // Unknown opcode: ignore (the protocol evolves by adding opcodes).
      return;
    }

    if (message.size() > sizeof(e.data)) {
      std::lock_guard lock(statsMutex_);
      ++stats_.malformed;
      return;
    }
    std::memcpy(e.data, message.data(), message.size());
    e.len = static_cast<std::uint16_t>(message.size());
    e.verified = signedBundle;
    {
      std::lock_guard lock(statsMutex_);
      ++stats_.messagesReceived;
      ++stats_.messagesReceivedByType[type];
    }
    if (ring_.tryPush(e)) {
      queued = true;
    } else {
      std::lock_guard lock(statsMutex_);
      ++stats_.ringDropped;
    }
  });
  if (!bundleStatus.ok()) {
    std::lock_guard lock(statsMutex_);
    ++stats_.malformed;
  }
  if (queued) signalEvents();
}

std::size_t Connection::receiveBatch(int timeoutMs) {
  // Batched receive: one syscall per burst on Linux (recvmmsg), a drain loop
  // elsewhere. 2048-byte slots comfortably hold any 1232-byte datagram, and the 1,242
  // bytes a fleet session can be sent (wire::fleet::kMaxReceiveDatagramSize).
  constexpr std::size_t kSlot = 2048;
  constexpr std::size_t kBatch = kReceiveBatchDatagrams;
  std::uint8_t slab[kSlot * kBatch];
  std::size_t lengths[kBatch];

  // A pass ends when the socket is drained (a short batch), and also after
  // kReceivePassDatagrams whatever is still queued: datagrams that arrive faster than they
  // are verified must not keep this thread from the bundle window, from housekeeping (the
  // token refresh, the capabilities) or, in manual-pump mode, from the application. What is
  // left is read by the next pass, which the network thread starts at once. The network
  // thread also ends its pass at the batch in hand once disconnect() asked it to stop, so
  // disconnect() waits for 16 datagrams at most (0.95.0; a pass used to end only on a short
  // batch, so neither returned while a full batch was always waiting).
  const bool stoppable = !config_.manualPump;
  std::size_t processed = 0;
  int wait = timeoutMs;
  while (processed < kReceivePassDatagrams) {
    auto n = socket_.recvBatch(slab, kSlot, kBatch, lengths, wait);
    if (!n.ok() || n.value() == 0) break;
    for (std::size_t i = 0; i < n.value(); ++i) {
      handleDatagram(Bytes(slab + i * kSlot, lengths[i]));
    }
    processed += n.value();
    if (n.value() < kBatch) break;  // drained
    if (stoppable && !running_.load(std::memory_order_acquire)) break;
    wait = 0;
  }
  return processed;
}

void Connection::housekeeping() {
  if (state() == ConnState::Inactive) return;
  if (idleReleased_.exchange(false, std::memory_order_acq_rel)) {
    // The session is over, so a reassignment asked for in it is moot.
    reconnectRequested_.store(false, std::memory_order_release);
    socket_.close();
    setState(ConnState::Inactive);
    return;
  }
  const std::int64_t nowMono = clock_.monotonicMillis();

  // Flip Connecting -> Connected once the session-ready wait elapses.
  if (state() == ConnState::Connecting && nowMono >= readyAtMs_) {
    setState(ConnState::Connected);
  }

  // Advertise what we can read (Buddy v0.30.0) once connected, then periodically.
  if (config_.advertiseCapabilities && state() == ConnState::Connected &&
      (lastCapsMs_ == 0 || nowMono - lastCapsMs_ >= config_.advertiseIntervalMs)) {
    lastCapsMs_ = nowMono;
    const auto sent = sendCapabilities();
    if (!sent.ok() && logger_.enabled(core::LogLevel::Warn)) {
      logger_.log(core::LogLevel::Warn,
                  std::string("CLIENT_CAPABILITIES send failed: ") + errcName(sent.error()));
    }
    // The speaker lists live with the session on the server, as the capabilities do.
    resendSpeakerLists();
    if (fleet_ && fleet_->advertised) fleet_->advertised();
  }

  // Proactive token refresh, and the check an unverified TOKEN_EXPIRED asks for: the same
  // call, whose answer is the Application API's and so can be trusted where the frame cannot.
  // The check is paced, so frames sent to the flow cost one call every kTokenCheckIntervalMs
  // at most, and an application that switched the refresh off (refreshLeadMs 0) manages its
  // token itself: it has the frame from Handlers::genericError.
  std::int64_t expiresAt = 0;
  {
    std::lock_guard lock(tokenMutex_);
    expiresAt = token_.expiresAtEpochMs;
  }
  const bool due = config_.refreshLeadMs > 0 && expiresAt > 0 &&
                   clock_.epochMillis() >= expiresAt - config_.refreshLeadMs;
  bool asked = false;
  if (tokenCheckRequested_.exchange(false, std::memory_order_acq_rel) && !due &&
      config_.refreshLeadMs > 0 && state() == ConnState::Connected &&
      (!tokenChecked_ || nowMono - lastTokenCheckMs_ >= kTokenCheckIntervalMs)) {
    asked = true;
    tokenChecked_ = true;
    lastTokenCheckMs_ = nowMono;
  }
  if (due || asked) {
    Assignment current;
    {
      std::lock_guard lock(assignmentMutex_);
      current = assignment_;
    }
    auto refreshed = provider_->refreshToken(&current);
    if (refreshed.ok()) {
      setToken(refreshed.value());
      if (refreshed.value().authorizedOnCurrentServer) {
        if (logger_.enabled(core::LogLevel::Info))
          logger_.log(core::LogLevel::Info,
                      "app token refreshed; authorized on the current server, keeping it");
      } else {
        // THE NEW TOKEN IS KNOWN TO NO BUDDY. A Buddy drops datagrams for a token it
        // was never told about -- no refusal, no notification -- so keeping this
        // socket would leave the client mute until the watchdog (opt-in) noticed.
        // Re-assign: serverWithLeastClients installs the token on the server it picks.
        // Before 2026-09-06 this was silently the state after EVERY refresh.
        logger_.log(core::LogLevel::Info,
                    "app token refreshed; not authorized on the current server, reassigning");
        reconnectRequested_.store(true, std::memory_order_release);
      }
    } else if (due) {
      // Push expiry forward a little so a failing refresh endpoint does not
      // busy-loop; the server will emit TOKEN_EXPIRED if it truly lapses.
      std::lock_guard lock(tokenMutex_);
      token_.expiresAtEpochMs += 30 * 1000;
      logger_.log(core::LogLevel::Warn, "app token refresh failed; will retry");
    } else {
      logger_.log(core::LogLevel::Warn,
                  "an unverified TOKEN_EXPIRED arrived and no fresh app token could be had; "
                  "nothing changes");
    }
  }

  // Silent-drop watchdog (opt-in). A fleet session has its own rule (FleetSession::
  // checkSilence, from the tick below): it counts only what verified, and it is on by default.
  const std::int64_t lastRecv = lastRecvMs_.load(std::memory_order_relaxed);
  if (!fleet_ && config_.watchdogSilenceMs > 0 && state() == ConnState::Connected && lastRecv > 0 &&
      lastSendMs_.load(std::memory_order_relaxed) > lastRecv &&
      nowMono - lastRecv > config_.watchdogSilenceMs) {
    logger_.log(core::LogLevel::Warn, "watchdog: sends flowing but nothing received; reassigning");
    reconnectRequested_.store(true, std::memory_order_release);
  }

  // Reassignment (COMMAND_RECONNECT, watchdog, TOKEN_EXPIRED recovery).
  if (reconnectRequested_.exchange(false, std::memory_order_acq_rel)) {
    setState(ConnState::Reconnecting);
    {
      std::lock_guard lock(statsMutex_);
      ++stats_.reconnects;
    }
    // Pending sends were signed for the server we are leaving; get them out
    // to it before the socket goes rather than to the next server.
    (void)flushSends();
    socket_.close();
    Status st = doAssign();
    if (st.ok()) {
      setState(ConnState::Connecting);
    } else {
      const AssignmentFailure why = lastAssignmentFailure();
      logger_.log(core::LogLevel::Error,
                  why.code.empty() ? std::string("reassignment failed")
                                   : "reassignment failed: " + why.code +
                                         (why.retryAfterMs > 0
                                              ? " (retry after " + std::to_string(why.retryAfterMs) + " ms)"
                                              : std::string()));
      setState(ConnState::Failed);
    }
  }

  if (fleet_ && fleet_->tick) fleet_->tick();
}

void Connection::netLoop() {
  while (running_.load(std::memory_order_acquire)) {
    // Block for inbound traffic, but no longer than a pending bundle's window
    // has left; a send that opens a bundle wakes this receive early so the
    // wait is re-timed from the moment the bundle opened.
    receiveBatch(receiveWaitMs(20));
    flushExpiredBundle();
    housekeeping();
    if (state() == ConnState::Failed || state() == ConnState::Inactive) break;
  }
}

std::size_t Connection::pump(int timeoutMs) {
  if (!config_.manualPump) return 0;
  const std::size_t n = receiveBatch(receiveWaitMs(timeoutMs));
  flushExpiredBundle();
  housekeeping();
  return n;
}

Connection::WaitOutcome Connection::waitForSequence(std::uint8_t sequence,
                                                    const core::ActorUuid& uuid, int timeoutMs) {
  return awaitSequence(sequence, uuid, timeoutMs, /*endOnNewSession=*/false);
}

Connection::WaitOutcome Connection::awaitSequence(std::uint8_t sequence,
                                                  const core::ActorUuid& uuid, int timeoutMs,
                                                  bool endOnNewSession) {
  // Nothing can be echoed that has not left; the wait starts with the wire
  // caught up to the sends made so far.
  (void)flushSends();
  pendingWait_ = PendingWait{};
  pendingWait_.active = true;
  pendingWait_.sequence = sequence;
  pendingWait_.uuid = uuid;

  const std::uint64_t epoch = sessionEpoch();
  const std::int64_t deadline = clock_.monotonicMillis() + timeoutMs;
  while (!pendingWait_.done && clock_.monotonicMillis() < deadline) {
    if (config_.manualPump) pump(5);
    if (poll() == 0 && !config_.manualPump) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // A reassignment's session, once connected, will not carry this echo: it
    // went to the session the connection left.
    if (endOnNewSession && !pendingWait_.done && sessionEpoch() != epoch &&
        state() == ConnState::Connected) {
      pendingWait_.outcome.sessionChanged = true;
      break;
    }
  }
  pendingWait_.active = false;
  return pendingWait_.outcome;
}

namespace {

/// How a session's first message fails on a realtime server that does not hold it.
bool isFirstSendFailure(const Connection::WaitOutcome& outcome, bool echoed) {
  if (outcome.error) return *outcome.error == wire::ErrorCode::Unauthorized;
  return echoed && !outcome.acknowledged;
}

}  // namespace

template <class Send>
Connection::WaitOutcome Connection::sendAndWait(Send&& send, const core::ActorUuid& uuid,
                                                int timeoutMs, bool echoed) {
  const std::uint64_t epoch = sessionEpoch_.load(std::memory_order_acquire);
  std::uint64_t sentEpoch = epoch;  // the session the answered attempt went to
  auto seq = send();
  if (!seq.ok()) return WaitOutcome{};
  WaitOutcome outcome = awaitSequence(seq.value(), uuid, timeoutMs, /*endOnNewSession=*/echoed);
  if (outcome.sessionChanged ||
      (epoch != confirmedEpoch_ && isFirstSendFailure(outcome, echoed))) {
    sentEpoch = sessionEpoch_.load(std::memory_order_acquire);
    auto retry = send();
    if (retry.ok()) outcome = awaitSequence(retry.value(), uuid, timeoutMs, false);
  }
  // A send the server does not echo succeeds by timing out, and that answers for
  // the session as well as an echo would.
  if (outcome.acknowledged || (!echoed && !outcome.error)) confirmedEpoch_ = sentEpoch;
  return outcome;
}

Connection::WaitOutcome Connection::sendActorUpdateAndWait(const SpatialSend& p, int timeoutMs) {
  return sendAndWait([&] { return sendActorUpdate(p); }, p.uuid, timeoutMs, /*echoed=*/true);
}

Connection::WaitOutcome Connection::sendVoxelUpdateAndWait(const wire::ChunkCoord& chunk,
                                                           const core::ActorUuid& uuid,
                                                           std::int16_t x, std::int16_t y,
                                                           std::int16_t z, std::int16_t voxelType,
                                                           Bytes voxelState,
                                                           std::uint8_t distance,
                                                           wire::DecayRate decay, int timeoutMs) {
  return sendAndWait(
      [&] { return sendVoxelUpdate(chunk, uuid, x, y, z, voxelType, voxelState, distance, decay); },
      uuid, timeoutMs, /*echoed=*/true);
}

Connection::WaitOutcome Connection::sendTextAndWait(const SpatialSend& p, int timeoutMs) {
  // Text has no self-echo: a clean timeout (acknowledged=false, no error)
  // means the send was accepted as far as the wire can tell.
  return sendAndWait([&] { return sendText(p); }, p.uuid, timeoutMs, /*echoed=*/false);
}

std::size_t Connection::poll(std::size_t maxEvents) {
  Handlers handlers;
  {
    std::lock_guard lock(handlersMutex_);
    handlers = handlers_;
  }

  // Cleared BEFORE draining: an event queued after this point signals again,
  // whether it lands before or after the drain reaches it.
  eventsSignalled_.store(false, std::memory_order_release);
  std::size_t dispatched = 0;
  bool drained = false;
  // Read once for the drain, and again only after an error frame, which is what makes a
  // report: a notification pays a test of this and no more.
  bool reportsStand = notPresentCount_.load(std::memory_order_relaxed) != 0;
  while (dispatched < maxEvents) {
    auto event = ring_.tryPop();
    if (!event) {
      drained = true;
      break;
    }
    ++dispatched;
    const Event& e = *event;
    Bytes message(e.data, e.len);

    switch (e.kind) {
      case Event::Kind::Status:
        if (handlers.status) handlers.status(e.statusValue);
        break;

      case Event::Kind::Fleet:
        if (fleet_ && fleet_->message) fleet_->message(message);
        break;

      case Event::Kind::Error: {
        auto err = wire::parseGenericError(message);
        if (err.ok()) {
          // The named form (realtime servers v0.52.0, a fleet session only). Its id is read
          // only when the frame verified: an unverified one is handled exactly as the three
          // bytes it starts with, since anyone who can reach the socket could have written
          // any id after them.
          bool named = false;
          std::int64_t namedPlayer = 0;
          if (fleet_ && message.size() == wire::kNamedGenericErrorSize) {
            fleet_->namedRefusalsReceived.fetch_add(1, std::memory_order_relaxed);
            if (e.verified) {
              named = true;
              namedPlayer = wire::parseFleetRefusal(message)->playerGameTokenId;
            }
          }
          // To a fleet session the frame answers one send for a carried player and is about
          // that player's token (the fleet token's own expiry is a signed
          // COMMAND_SESSION_RELEASED, reason 2): it changes nothing here, whatever its code,
          // and FleetSession tells the application whose send it was. A player's connection
          // takes a verified TOKEN_EXPIRED as its own token's and reassigns. One that nothing
          // verified is 3 bytes anyone on the flow could have sent: it moves the session
          // nowhere, and housekeeping asks the session provider instead.
          if (err->code == wire::ErrorCode::TokenExpired && !fleet_) {
            if (e.verified) {
              reconnectRequested_.store(true, std::memory_order_release);
            } else {
              {
                std::lock_guard lock(statsMutex_);
                ++stats_.unverifiedTokenExpired;
              }
              tokenCheckRequested_.store(true, std::memory_order_release);
            }
          }
          if (pendingWait_.active && !pendingWait_.done &&
              err->sequence == pendingWait_.sequence) {
            pendingWait_.outcome.error = err->code;
            pendingWait_.done = true;
          }
          // A keepalive's refusal: every one reaches genericError, marked, and UNAUTHORIZED
          // makes one report for the actor and the place. Nothing else here changes on it,
          // whatever sent it. A fleet session decides for itself which refusal names a
          // player (FleetSession::onGenericError), so it makes its own reports.
          //
          // A named refusal says whose message it answers, so the session judges it from
          // that player's own sends and not by the sequence number alone
          // (FleetSession::onNamedError, which also counts a refused heartbeat).
          const std::optional<KeepaliveSent> keepalive =
              named ? std::nullopt : keepaliveAnswered(err->sequence);
          const bool notPresent = keepalive && err->code == wire::ErrorCode::Unauthorized;
          if (notPresent) {
            std::lock_guard lock(statsMutex_);
            ++stats_.keepalivesRefused;
          }
          if (handlers.genericError) {
            GenericError refusal{err->sequence, err->code, e.verified, keepalive.has_value()};
            refusal.named = named;
            refusal.playerGameTokenId = namedPlayer;
            handlers.genericError(refusal);
          }
          if (notPresent && !fleet_) {
            const auto report = keepaliveRefused(*keepalive, err->sequence, e.verified);
            if (report && handlers.notPresent) handlers.notPresent(*report);
          }
          reportsStand = notPresentCount_.load(std::memory_order_relaxed) != 0;
        }
        break;
      }

      case Event::Kind::Channel: {
        auto ch = wire::parseChannelNotification(message);
        if (!ch.ok()) break;
        const ChannelNotification n{ch->channelId, ch->senderUuid, ch->payload, ch->epochMillis,
                                    ch->sequence};
        const bool audio =
            message[0] == static_cast<std::uint8_t>(MessageType::ChannelAudioNotification);
        if (audio && handlers.channelAudio) handlers.channelAudio(n);
        if (!audio && handlers.channelMessage) handlers.channelMessage(n);
        break;
      }

      case Event::Kind::Spatial: {
        auto v = wire::parseLongSpatial(message);
        if (!v.ok()) break;
        SpatialNotification n{v->type,   v->appId,
                              v->chunk,  v->uuid,
                              v->payload, v->epochMillisOrTokenId,
                              v->sequence};
        if (pendingWait_.active && !pendingWait_.done && v->sequence == pendingWait_.sequence &&
            std::memcmp(v->uuid, pendingWait_.uuid.data(), wire::kUuidSize) == 0) {
          pendingWait_.outcome.acknowledged = true;
          pendingWait_.outcome.serverEpochMs = v->epochMillisOrTokenId;
          pendingWait_.done = true;
        }
        // The actor's own update came back from a place where a report says it is not
        // present: it is. (Signed, where the keepalive's refusal was not.)
        if (reportsStand && v->type == MessageType::ActorUpdateNotification && !fleet_) [[unlikely]] {
          noteActorEchoed(n.uuidArray(), v->chunk);
        }
        detail::dispatchSpatial(handlers, n);
        break;
      }
    }
  }
  // The maxEvents bound stopped the drain with events still queued: nothing new
  // will arrive to signal them, so signal now.
  if (!drained) signalEvents();
  if (notPresentCount_.load(std::memory_order_relaxed) != 0 ||
      notPresentEndedCount_.load(std::memory_order_relaxed) != 0) [[unlikely]] {
    presencePass(handlers);
  }
  return dispatched;
}

// ---------------------------------------------------------------------------

ReplicationClient::ConnectResult ReplicationClient::connectWithStatus(
    const Config& config, Handlers handlers) {
  auto conn = std::make_shared<Connection>(config, provider_, crypto_);
  conn->setHandlers(std::move(handlers));
  {
    std::lock_guard lock(connectionMutex_);
    activeConnection_ = conn;
  }
  ConnectResult result{conn, conn->connect(), {}};
  if (!result.status.ok()) result.failure = conn->lastAssignmentFailure();
  return result;
}

std::shared_ptr<Connection> ReplicationClient::connect(
    const Config& config, Handlers handlers) {
  return connectWithStatus(config, std::move(handlers)).connection;
}

}  // namespace crowdy::replication
