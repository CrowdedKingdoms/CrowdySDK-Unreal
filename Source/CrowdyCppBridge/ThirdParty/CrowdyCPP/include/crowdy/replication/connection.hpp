#pragma once

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "crowdy/core/clock.hpp"
#include "crowdy/core/crypto.hpp"
#include "crowdy/core/logger.hpp"
#include "crowdy/core/spsc.hpp"
#include "crowdy/replication/session_provider.hpp"
#include "crowdy/replication/types.hpp"
#include "crowdy/replication/udp_socket.hpp"

/// Native UDP replication client — the high-performance replacement for
/// CrowdyJS's GraphQL UDP proxy path. Implements the public Replication API
/// (https://docs.crowdedkingdoms.com/replication-api/intro):
///
///  - connect(): server assignment (installs the session server-side via the
///    Game API), socket setup, session-ready wait
///  - signed spatial sends + channel publish + heartbeats (zero steady-state
///    allocation; payloads are written straight into a pooled send buffer),
///    packed into MESSAGE_BUNDLE datagrams over a short window by default
///    (Config::bundleSends / bundleWindowMs; flushSends() to force)
///  - receive path: bundle unpack, HMAC verification, typed dispatch through
///    a lock-free ring to the poll() thread
///  - lifecycle: proactive token refresh, verified COMMAND_RECONNECT
///    reassignment, TOKEN_EXPIRED recovery, optional silent-drop watchdog
///
/// Threading: by default the client owns one network thread and you call
/// poll() from your game thread. With Config::manualPump the SDK spawns no
/// threads: call pump() from your network thread (or tick) and poll() from
/// the game thread. Callbacks always fire on the poll() caller.
namespace crowdy::replication {

class FleetSession;

class Connection {
 public:
  Connection(Config config, std::shared_ptr<ISessionProvider> provider,
             const core::ICrypto& crypto,
             const core::IClock& clock = core::systemClock(),
             const core::ILogger& logger = core::defaultLogger());
  ~Connection();

  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;

  /// Assign a server and open the socket. Blocking (one HTTP round trip).
  /// After it returns the state is Connecting until the session-ready wait
  /// elapses, then Connected (status callback fires from poll()).
  Status connect();
  /// Why the last server assignment failed (0.95.0): the first connect(), a later one, or a
  /// reassignment that left the state Failed. `error` is Errc::Ok when the last assignment
  /// succeeded or none was made. The Application API's refusal keeps its code and its
  /// `retryAfterMs` here, so a caller can tell PLATFORM_BUSY (wait that long and connect()
  /// again) from a refusal. Safe from any thread.
  AssignmentFailure lastAssignmentFailure() const;

  /// The not-present report that stands for `uuid`, if one does (ActorNotPresent, 0.95.0):
  /// the actor's keepalive was refused UNAUTHORIZED where `chunk` says, and nothing has
  /// ended the report since. poll() makes and ends reports, so this changes only there and
  /// in a send that names another chunk for the actor. Safe from any thread.
  std::optional<ActorNotPresent> notPresent(const core::ActorUuid& uuid) const {
    return notPresentFor(0, uuid);
  }

  /// Stop threads, close the socket, state -> Closed. The network thread stops reading at
  /// the batch in hand (kReceiveBatchDatagrams, 16 datagrams), so this returns within 100
  /// milliseconds whatever is still arriving, unless the session provider is in the middle
  /// of a call the network thread made (0.95.0; before, it did not return while datagrams
  /// arrived faster than they were verified).
  void disconnect();

  ConnState state() const { return state_.load(std::memory_order_acquire); }

  /// Replace the handler set (call before connect() or between polls).
  void setHandlers(Handlers handlers);

  /// Rotate token material after an external refresh (the client also
  /// refreshes proactively through the session provider).
  void setToken(const TokenInfo& token);

  /// Ask for a fresh server assignment on the next poll, as COMMAND_RECONNECT
  /// and the silence watchdog do.
  ///
  /// Needed because assignment is fetched through the API client, so moving that
  /// client to another datacenter without re-assigning would leave the UDP
  /// session on a Buddy in the datacenter the app is NOT served from — gameplay
  /// writes crossing a WAN, which reads as "the system is slow" rather than as a
  /// routing error.
  void requestReassignment() {
    reconnectRequested_.store(true, std::memory_order_release);
  }

  /// Stable lifecycle snapshot used by CrowdyClient's gameplay-token
  /// rotation. Handlers are copied so reconnecting the same native endpoint
  /// cannot lose or duplicate subscriptions.
  struct Snapshot {
    Config config;
    Handlers handlers;
    ConnState state = ConnState::Idle;
    Assignment endpoint;
  };
  Snapshot snapshot() const;

  // ----- Sends (thread-safe; never throw; return the sequence number) -------

  Result<std::uint8_t> sendActorUpdate(const SpatialSend& p) {
    return sendLongSpatial(wire::MessageType::ActorUpdateRequest, p);
  }
  /// Positions and type are app-defined int16s; InvalidArgument for a state over
  /// wire::voxel::kMaxStateSize (1,024 bytes). The server delivers an accepted edit back to
  /// its sender as an ordinary voxelUpdate.
  Result<std::uint8_t> sendVoxelUpdate(const wire::ChunkCoord& chunk, const core::ActorUuid& uuid,
                                       std::int16_t x, std::int16_t y, std::int16_t z,
                                       std::int16_t voxelType, Bytes voxelState,
                                       std::uint8_t distance = 8,
                                       wire::DecayRate decay = wire::DecayRate::None);
  Result<std::uint8_t> sendAudio(const SpatialSend& p) {
    return sendLongSpatial(wire::MessageType::ClientAudioPacket, p);
  }
  /// One webcam video FRAGMENT (payload = header + slice from media::fragmentFrame).
  /// Gated by `use_video_chat` at app and grid level; a refusal arrives as a
  /// GenericError(Unauthorized) correlated by sequence. Prefer sendVideoFrame.
  Result<std::uint8_t> sendVideo(const SpatialSend& p) {
    return sendLongSpatial(wire::MessageType::ClientVideoPacket, p);
  }
  /// Fragment one encoded frame (JPEG/WebP bytes) and send every fragment as a
  /// ClientVideoPacket; returns the number sent. Fails with InvalidArgument when
  /// the frame needs more than media::kMaxVideoFragments (nothing is sent), with
  /// the first send error otherwise. `frameId` is the caller's per-frame counter.
  Result<std::size_t> sendVideoFrame(const wire::ChunkCoord& chunk, const core::ActorUuid& uuid,
                                     Bytes frame, std::uint16_t frameId, std::uint8_t codec = 0,
                                     std::uint8_t distance = 1,
                                     wire::DecayRate decay = wire::DecayRate::None);
  /// Proximity text (opcode 136). Needs the session's use_text_chat for the app (Game API
  /// v2.55.0: every tier that grants access has it unless the app took it away); without it
  /// the server answers ErrorCode::Unauthorized.
  Result<std::uint8_t> sendText(const SpatialSend& p) {
    return sendLongSpatial(wire::MessageType::ClientTextPacket, p);
  }
  Result<std::uint8_t> sendClientEvent(const wire::ChunkCoord& chunk, const core::ActorUuid& uuid,
                                       std::uint16_t eventType, Bytes state,
                                       std::uint8_t distance = 8,
                                       wire::DecayRate decay = wire::DecayRate::None);
  Result<std::uint8_t> sendGenericSpatial(const SpatialSend& p) {
    return sendLongSpatial(wire::MessageType::GenericSpatial1, p);
  }
  /// Direct actor-to-actor message: chunk + uuid address the TARGET actor.
  /// Fire-and-forget (no echo); embed sender identity in the payload if the
  /// recipient needs it. Needs the session's use_direct_messages for the app (Game API
  /// v2.55.0); without it the server answers ErrorCode::Unauthorized.
  Result<std::uint8_t> sendSingleActorMessage(const wire::ChunkCoord& targetChunk,
                                              const core::ActorUuid& targetUuid, Bytes payload);
  /// Publish to a channel (requires membership + send_messages, and from Game API v2.55.0
  /// the session's use_text_chat for the channel's app; Unauthorized otherwise).
  Result<std::uint8_t> sendChannelMessage(std::int64_t channelId, const core::ActorUuid& uuid,
                                          Bytes payload);
  /// Channel audio (opcode 35, Buddy v0.37.0): opcode 17's layout and signing with its own
  /// type byte, delivered to every active member wherever they are (party or guild voice)
  /// as Handlers::channelAudio. `payload` is opaque, at most 1,024 bytes (typically one
  /// media::VoicePacketizer packet). Needs the channel's send_voice and the session's
  /// use_voice_chat; a refusal arrives as GenericError Unauthorized for the returned
  /// sequence. The sender receives no echo.
  Result<std::uint8_t> sendChannelAudio(std::int64_t channelId, const core::ActorUuid& uuid,
                                        Bytes payload);
  /// Publish to a channel so that only members with a live actor in this
  /// connection's app within maxDistance chunks of `origin` receive it (Euclidean
  /// between chunk coordinates, boundary included; 0..2147483647; Buddy v0.35.0).
  /// Members receive an ordinary channel notification. Same send right and use_text_chat as
  /// sendChannelMessage; a refusal arrives as a GenericError for the returned
  /// sequence. InvalidArgument for a distance over wire::channel_ranged::kMaxDistance.
  Result<std::uint8_t> sendRangedChannelMessage(std::int64_t channelId, const core::ActorUuid& uuid,
                                                Bytes payload, const wire::ChunkCoord& origin,
                                                std::uint32_t maxDistance);
  /// Idle keep-alive for your own actor (no fan-out). Send every ~2 s while
  /// idle so presence never lapses.
  Result<std::uint8_t> sendHeartbeat(const wire::ChunkCoord& chunk, const core::ActorUuid& uuid);
  /// CLIENT_CAPABILITIES with wire::ClientCapability::kAll (Buddy v0.30.0). Sent
  /// automatically when Config::advertiseCapabilities is on; public for tests.
  Result<std::uint8_t> sendCapabilities();
  /// Start or stop asking for this session's own spatial voice and video
  /// (wire::ClientCapability::kOwnMediaEcho), for example around a microphone
  /// check. Advertised at once when connected and it changed; the starting
  /// value is Config::ownMediaEcho. Any thread.
  void setOwnMediaEcho(bool on);
  bool ownMediaEcho() const noexcept { return ownMediaEcho_.load(std::memory_order_acquire); }
  /// The speakers whose spatial voice and video this session receives (Buddy v0.49.0;
  /// ClientMediaSpeakers). Per kind: SpeakerList::only(names) receives only those (none when
  /// empty), SpeakerList::everyone() everyone in range again, SpeakerList::keep() leaves the
  /// kind as it is. A changed kind is sent at once when connected, and every list again with
  /// each capabilities advertisement, since the server forgets them with the session.
  /// InvalidArgument over wire::kMaxSpeakers names; the app's own numbers are
  /// gameClientBootstrap.maxVoiceSpeakers / maxVideoSpeakers, and the server refuses a longer
  /// list INVALID_REQUEST. Any thread.
  Status setSpeakers(SpeakerList voice, SpeakerList video);

  /// Put the pending outbound bundle on the wire now instead of at the end of
  /// Config::bundleWindowMs. Call it at the end of a frame when you want that
  /// frame's sends out immediately. No-op when nothing is pending or when
  /// Config::bundleSends is false. Returns the socket result of the flush:
  /// Errc::WouldBlock keeps the bundle pending for the next attempt.
  Status flushSends();

  // ----- AndWait correlation (the CrowdyJS *AndWait analog) -------------------

  /// Outcome of a waitForSequence.
  struct WaitOutcome {
    /// True when the send's self-echo notification arrived.
    bool acknowledged = false;
    /// Set when the server answered with a GENERIC_ERROR_MESSAGE instead.
    std::optional<wire::ErrorCode> error;
    /// Server epoch millis from the echo (when acknowledged).
    std::int64_t serverEpochMs = 0;
    /// Set when an echoed send's wait ended because a new session was established
    /// (a reassignment) before the echo came: the echo went to the session the
    /// connection left. `*AndWait` resends then; waitForSequence never sets it.
    bool sessionChanged = false;
  };

  /// Wait (pumping/polling internally; handlers still fire normally) until a
  /// long-spatial notification with our `uuid` + `sequence` arrives (echo),
  /// a GENERIC_ERROR_MESSAGE with that sequence arrives, or the timeout
  /// elapses. Actor/voxel sends echo to the sender; audio/text/event sends
  /// only error-correlate — for those, treat a timeout as accepted.
  WaitOutcome waitForSequence(std::uint8_t sequence, const core::ActorUuid& uuid, int timeoutMs);

  /// Send an actor update and wait for its echo or error.
  ///
  /// Every `*AndWait` times its wait from when the send has left, and retries
  /// the first awaited send of a session (the first connect, and each
  /// reassignment: COMMAND_RECONNECT, a drain move, the watchdog) once, with a
  /// fresh sequence, when it is refused `Unauthorized` or, for the actor and
  /// voxel updates the server echoes, when its echo times out. That is how a
  /// realtime server older than v0.42.0 answers a session's first message;
  /// v0.42.0 holds it until the session's permissions load instead. Text has
  /// no echo and succeeds by timing out, so its timeout is never retried.
  ///
  /// An actor or voxel update still waiting when the connection is reassigned is
  /// resent, with a fresh sequence, as soon as the new session is connected,
  /// rather than at its timeout: its echo went to the session it left. That is
  /// the send's one retry.
  WaitOutcome sendActorUpdateAndWait(const SpatialSend& p, int timeoutMs = 5000);
  /// Send a voxel update and wait for its echo or error.
  WaitOutcome sendVoxelUpdateAndWait(const wire::ChunkCoord& chunk, const core::ActorUuid& uuid,
                                     std::int16_t x, std::int16_t y, std::int16_t z,
                                     std::int16_t voxelType, Bytes voxelState,
                                     std::uint8_t distance = 8,
                                     wire::DecayRate decay = wire::DecayRate::None,
                                     int timeoutMs = 5000);
  /// Send a text packet and wait for a correlated error (no echo exists; a
  /// clean timeout means accepted).
  WaitOutcome sendTextAndWait(const SpatialSend& p, int timeoutMs = 1500);

  /// How many sessions this connection has started: the first connect and every
  /// reassignment count one. An awaited send compares it with the epoch of its
  /// last answered send to know it is the first of a session.
  std::uint64_t sessionEpoch() const { return sessionEpoch_.load(std::memory_order_acquire); }

  // ----- Receive-side --------------------------------------------------------

  /// Drain pending notifications and dispatch them to the handlers on the
  /// calling thread. Returns the number of events dispatched.
  std::size_t poll(std::size_t maxEvents = SIZE_MAX);

  /// Manual-pump mode only: perform network work (receive datagrams, run
  /// lifecycle housekeeping) without blocking longer than timeoutMs.
  /// Returns the number of datagrams processed, kReceivePassDatagrams (1,024) at most: what
  /// is still queued then is read by the next call (0.95.0).
  std::size_t pump(int timeoutMs = 0);

  // ----- Introspection --------------------------------------------------------
  /// Cumulative traffic/health counters since connect(). All counters only
  /// grow (no built-in rate windows, keeping the hot paths allocation-free):
  /// callers wanting rates should snapshot stats() periodically and diff.
  /// Byte counters measure real wire bytes (full datagrams, framing + HMAC
  /// included); per-type counters are indexed by the raw wire::MessageType
  /// opcode (e.g. messagesSentByType[static_cast<std::uint8_t>(
  /// wire::MessageType::ActorUpdateRequest)]).
  ///
  /// THESE ARE A LOCAL DIAGNOSTIC, NOT YOUR BILL. Do not reconcile them against
  /// an invoice; they will not agree, and they are not meant to:
  ///
  ///   - Billing counts EGRESS ONLY. `bytesSent` here is traffic leaving the
  ///     CLIENT, which is ingress to the platform and is not counted toward
  ///     Aggregate Data Volume at all. The billed figure corresponds more nearly
  ///     to `bytesReceived`.
  ///   - The platform measures at ITS network interface, so its count includes
  ///     the IP and UDP headers of each datagram. This counts the datagram
  ///     payload, which excludes them.
  ///   - A datagram lost in flight is counted here and not there, or vice versa,
  ///     depending on which side of the loss you are standing on.
  ///
  /// Use these for rate limiting, backpressure tuning and diagnosing a chatty
  /// client. For what you are actually charged, read the usage API
  /// (admin::appUsageSummary) or the account's billing pages.
  struct Stats {
    /// Datagrams handed to the kernel. With Config::bundleSends one datagram
    /// may carry several messages, so this is at most messagesSent.
    std::uint64_t datagramsSent = 0;
    std::uint64_t datagramsReceived = 0;
    /// Messages accepted for sending: with bundling on, counted when the
    /// message joins the pending bundle; otherwise when its datagram was sent.
    std::uint64_t messagesSent = 0;
    std::uint64_t messagesReceived = 0;
    std::uint64_t bytesSent = 0;
    std::uint64_t bytesReceived = 0;
    /// Sent datagrams that were MESSAGE_BUNDLE wrappers (two or more members).
    /// A lone member goes out unwrapped and is not counted here.
    std::uint64_t bundlesSent = 0;
    /// Sends the kernel could not accept because its buffer was full. The
    /// datagram was not transmitted and the socket is healthy: this counter
    /// rising means the client is outrunning the send buffer, not that sends
    /// are failing. Callers that requeue should expect it to move under load.
    std::uint64_t sendsDeferred = 0;
    /// Sends that failed for a genuine socket fault. Unlike sendsDeferred,
    /// this one rising is a problem.
    std::uint64_t sendsFailed = 0;
    /// Messages that had joined a pending bundle (so messagesSent already
    /// counted them) when the bundle's flush failed for a genuine fault. With
    /// bundling off this stays 0: an unbundled send reports its fault to the
    /// caller instead. sendsFailed moves once per datagram; this moves once per
    /// message lost with it.
    std::uint64_t messagesDropped = 0;
    std::uint64_t hmacFailures = 0;
    /// MESSAGE_BUNDLE_SIGNED datagrams received (Buddy v0.30.0; each verified once).
    std::uint64_t signedBundlesReceived = 0;
    std::uint64_t malformed = 0;
    std::uint64_t ringDropped = 0;
    std::uint64_t reconnects = 0;
    /// Verified idle releases that arrived within Config::idleReleaseGuardMs of this
    /// client's own gameplay input; each reassigned instead of going Inactive.
    std::uint64_t idleReleasesAfterInput = 0;
    /// Bound control frames (44, 45, 46) carrying another assignment's nonce, dropped: a
    /// frame captured earlier and sent again.
    std::uint64_t staleBoundControl = 0;
    /// Verified CONTROL_BOUND_ACKs (46, 0.84.0): the server confirmed it sends this
    /// assignment's control frames only in the bound forms.
    std::uint64_t boundControlAcks = 0;
    /// Legacy COMMAND_RECONNECTs (22) and COMMAND_SESSION_RELEASEDs (28) dropped
    /// because the server acknowledged the bound forms on this assignment (0.84.0).
    /// Such a frame can only be one captured earlier and sent again.
    std::uint64_t legacyControlDropped = 0;
    /// Verified legacy COMMAND_RECONNECTs (22) dropped because one was honoured too
    /// recently (0.83.0): a 22 signs fixed bytes, so a captured one verifies for the
    /// game token's life, and each honoured one moves the player to another server.
    std::uint64_t legacyReconnectsSuppressed = 0;
    /// Long-spatial notifications dropped because they named another app than this
    /// connection's (Config::appId), alone, in a bundle or, for a fleet session, inside a
    /// FLEET_DELIVERY. A connection is in one app, so state or a communication of another
    /// app is never its own, however it was signed, and it reaches no handler. THIS SHOULD
    /// NEVER HAPPEN: anything but 0 is worth reporting to Crowded Kingdoms (the log names the
    /// app, the message type and the chunk at the first one and at every doubling of the
    /// count). A player's Connection has made this check since 0.95.0; it skips it when
    /// Config::appId is 0 and for a notification that names no app (0).
    std::uint64_t wrongApp = 0;
    /// Long-spatial notifications dropped because nothing signed them (no HMAC of their
    /// own, and not inside a signed bundle whose HMAC held). The realtime servers sign every
    /// long-spatial notification they send a session, so anything but 0 is worth reporting
    /// too. A player's Connection has made this check since 0.95.0, unless
    /// Config::verifyNotifications is off; a fleet session always makes it.
    std::uint64_t unsignedNotifications = 0;
    /// Keepalives (CLIENT_ACTOR_HEARTBEAT) answered UNAUTHORIZED, every one of them: the
    /// actor was not present where the keepalive named (ActorNotPresent, 0.95.0). It keeps
    /// rising while a report stands, as the keepalives keep going out.
    std::uint64_t keepalivesRefused = 0;
    /// Not-present reports made (Handlers::notPresent): one per actor and place, however
    /// many keepalives were refused there.
    std::uint64_t notPresentReports = 0;
    /// TOKEN_EXPIRED error frames that nothing verified (GenericError::verified false), on
    /// a player's Connection (0.95.0). None of them reassigned: the first, and then at most
    /// one every 30 seconds, asked the session provider for a fresh token instead.
    std::uint64_t unverifiedTokenExpired = 0;
    std::int64_t lastServerEpochMs = 0;
    /// Messages sent, by wire opcode (actor/voxel/audio/text/event/channel/
    /// heartbeat requests).
    std::array<std::uint64_t, 256> messagesSentByType{};
    /// Messages received, by wire opcode (notifications, errors, channel
    /// deliveries) after unbundling.
    std::array<std::uint64_t, 256> messagesReceivedByType{};
  };
  Stats stats() const;

  /// Current assigned endpoint. Prefer assignmentSnapshot() when reading
  /// concurrently with reconnect housekeeping.
  const Assignment& assignment() const { return assignment_; }
  Assignment assignmentSnapshot() const {
    std::lock_guard lock(assignmentMutex_);
    return assignment_;
  }

 private:
  // One parsed inbound message, copied off the receive buffer for the ring.
  // Assignment copies only the used bytes, not the whole buffer.
  struct Event {
    /// Fleet: a FLEET_CARRY_RESULT, FLEET_RELEASED, FLEET_DELIVERY or FLEET_PLAYER_CHANGED,
    /// queued only for the connection inside a FleetSession.
    enum class Kind : std::uint8_t { Spatial, Channel, Error, Status, Fleet } kind = Kind::Spatial;
    ConnState statusValue = ConnState::Idle;
    /// The message was a member of a MESSAGE_BUNDLE_SIGNED whose HMAC verified.
    bool verified = false;
    std::uint16_t len = 0;
    // Raw wire bytes of a single (unbundled) message.
    std::uint8_t data[wire::kMaxDatagramSize];

    Event() = default;
    Event(const Event& other) { *this = other; }
    Event& operator=(const Event& other) {
      kind = other.kind;
      statusValue = other.statusValue;
      verified = other.verified;
      len = other.len;
      if (len > 0) std::memcpy(data, other.data, len);
      return *this;
    }
    Event(Event&& other) noexcept { *this = other; }
    Event& operator=(Event&& other) noexcept { return *this = static_cast<const Event&>(other); }
  };

  // Everything the current token owns, read under one lock. Signing needs all
  // three together, and taking them separately could straddle a rotation.
  struct Credentials {
    wire::Token64 token;
    std::shared_ptr<const core::IMac> mac;
    std::int64_t gameTokenId = 0;
  };
  Credentials credentials() const;

  // ----- What a FleetSession adds (crowdy/replication/fleet_session.hpp) -----
  //
  // A fleet session is this connection opened with a fleet token, sending for the players
  // it carries. Every other connection leaves `fleet_` null and each `Sender` null, and
  // behaves exactly as it did before these existed.
  friend class FleetSession;
  /// Whose gameTokenId a send's tail carries. Null is the session's own; a FleetSession
  /// passes the carried player the message is for. The HMAC is keyed with this
  /// connection's token either way.
  using Sender = const std::int64_t*;
  struct FleetHooks {
    /// poll(): one FLEET_CARRY_RESULT, FLEET_RELEASED or FLEET_DELIVERY that the receive
    /// path verified (its own HMAC, or its signed bundle's) and parsed, without its HMAC.
    std::function<void(Bytes message)> message;
    /// The net thread or pump(), at the end of every housekeeping pass.
    std::function<void()> tick;
    /// The net thread or pump(), after each capabilities advertisement.
    std::function<void()> advertised;
    /// The net thread or pump(): a COMMAND_SESSION_RELEASED (28, or 45 bound to this
    /// assignment) that verified, with any reason but the idle one. The same frame then
    /// reaches `message` from poll() as the two bytes [45][reason].
    std::function<void(std::uint8_t reason)> sessionReleased;
    /// Any sending thread: a message of `type` left with this sequence number, for the
    /// carried player `player` (the game token id its tail names), or 0 for one of the
    /// session's own. `heartbeat` is the send when the message was a heartbeat
    /// (CLIENT_ACTOR_HEARTBEAT) and null otherwise; it is valid only during the call.
    std::function<void(std::uint8_t sequence, std::int64_t player, wire::MessageType type,
                       const SpatialSend* heartbeat)>
        sent;
    /// Flags added to every CLIENT_CAPABILITIES (ClientCapability::kFleetOwnState,
    /// kFleetNamedRefusal, kFleetPlayerNotices).
    std::atomic<std::uint32_t> capabilities{0};
    /// poll(): refusals that arrived in the 11-byte form, verified or not.
    std::atomic<std::uint64_t> namedRefusalsReceived{0};
  };
  std::unique_ptr<FleetHooks> fleet_;

  Result<std::uint8_t> sendLongSpatial(wire::MessageType type, const SpatialSend& p,
                                       Sender as = nullptr);
  Result<std::uint8_t> sendChannelRequest(wire::MessageType type, std::int64_t channelId,
                                          const core::ActorUuid& uuid, Bytes payload,
                                          Sender as = nullptr);
  // The public sends of the same names call these with a null Sender.
  Result<std::uint8_t> sendVoxelUpdateAs(Sender as, const wire::ChunkCoord& chunk,
                                         const core::ActorUuid& uuid, std::int16_t x,
                                         std::int16_t y, std::int16_t z, std::int16_t voxelType,
                                         Bytes voxelState, std::uint8_t distance,
                                         wire::DecayRate decay);
  Result<std::size_t> sendVideoFrameAs(Sender as, const wire::ChunkCoord& chunk,
                                       const core::ActorUuid& uuid, Bytes frame,
                                       std::uint16_t frameId, std::uint8_t codec,
                                       std::uint8_t distance, wire::DecayRate decay);
  Result<std::uint8_t> sendClientEventAs(Sender as, const wire::ChunkCoord& chunk,
                                         const core::ActorUuid& uuid, std::uint16_t eventType,
                                         Bytes state, std::uint8_t distance,
                                         wire::DecayRate decay);
  Result<std::uint8_t> sendSingleActorMessageAs(Sender as, const wire::ChunkCoord& targetChunk,
                                                const core::ActorUuid& targetUuid, Bytes payload);
  Result<std::uint8_t> sendRangedChannelMessageAs(Sender as, std::int64_t channelId,
                                                  const core::ActorUuid& uuid, Bytes payload,
                                                  const wire::ChunkCoord& origin,
                                                  std::uint32_t maxDistance);
  Result<std::uint8_t> sendHeartbeatAs(Sender as, const wire::ChunkCoord& chunk,
                                       const core::ActorUuid& uuid);
  /// Hand one encoded message to the send path: straight to the socket when
  /// Config::bundleSends is off, otherwise into the pending bundle (flushing
  /// first when it is full or its window has passed).
  Status transmit(const std::uint8_t* data, std::size_t len);
  /// One datagram to the kernel plus datagram/byte/defer/fail counters.
  Status sendDatagram(const std::uint8_t* data, std::size_t len);
  void countMessageSent(std::uint8_t type);
  // Bundle helpers; the *Locked ones expect bundleMutex_ held.
  Status flushBundleLocked();
  bool bundleExpiredLocked(std::int64_t nowMono) const;
  void flushExpiredBundle();
  /// How long the net thread may block in receive before a pending bundle's
  /// window would run out, capped at maxWaitMs.
  int receiveWaitMs(int maxWaitMs);
  void netLoop();
  std::size_t receiveBatch(int timeoutMs);
  void handleDatagram(Bytes datagram);
  /// Config::onEventsReady, at most once until the next poll() clears the flag.
  void signalEvents();
  void housekeeping();
  void setState(ConnState next);
  Status doAssign();
  // Claimed before the datagram is encoded, so a send that is deferred or
  // fails still consumes a sequence number. That is harmless and deliberate:
  // sequences are correlation, not idempotency, they wrap at 256, and rolling
  // the counter back would hand the same number to a concurrent sender.
  /// The number of the next message: its low byte is the wire's sequence number, and the
  /// whole of it says whether a later message has taken that byte since (256 further on).
  std::uint32_t nextSendNumber() { return sendNumber_.fetch_add(1, std::memory_order_relaxed); }

  // ----- Keepalives the server refuses (ActorNotPresent) -----
  //
  // A keepalive's refusal names only a sequence number, so each keepalive is remembered
  // under its number until another message takes it. Only keepalive sends, the refusals of
  // keepalives and the reports that stand cost anything here: every other send and every
  // notification pay one relaxed load at most (notPresentCount_).
  struct KeepaliveSent {
    bool set = false;
    std::uint32_t number = 0;    ///< nextSendNumber() of the keepalive
    std::int64_t sentAtMs = 0;
    std::int64_t player = 0;     ///< the carried player it was sent for; 0 the session's own
    core::ActorUuid uuid{};
    wire::ChunkCoord chunk;
  };
  struct NotPresentReport {
    ActorNotPresent report;
    std::int64_t lastKeepaliveMs = 0;   ///< when a keepalive for the actor there last left
    /// When the oldest keepalive there that no refusal has answered left; 0 when there is
    /// none. kKeepaliveAnswerWaitMs later the keepalive was accepted.
    std::int64_t unansweredSinceMs = 0;
  };
  using PresenceKey = std::pair<std::int64_t, core::ActorUuid>;  ///< (player, actor)
  /// Any sending thread: a keepalive left.
  void noteKeepaliveSent(std::uint32_t number, std::int64_t player, const SpatialSend& p);
  /// Any sending thread, while a report stands: an actor update left.
  void noteActorUpdateSent(std::int64_t player, const SpatialSend& p);
  /// poll(): the keepalive that an error frame with this sequence number answers, if the
  /// last message under the number was one and it left within kKeepaliveAnswerWaitMs.
  std::optional<KeepaliveSent> keepaliveAnswered(std::uint8_t sequence) const;
  /// poll(): that keepalive was refused UNAUTHORIZED. Returns the report when this refusal
  /// made it (the first for the actor at that place), for the handler.
  std::optional<ActorNotPresent> keepaliveRefused(const KeepaliveSent& sent, std::uint8_t sequence,
                                                  bool verified);
  /// poll(): the server sent the actor's own update back from `chunk`.
  void noteActorEchoed(const core::ActorUuid& uuid, const wire::ChunkCoord& chunk);
  /// poll(): end the reports whose keepalive was accepted or whose keepalives stopped, and
  /// hand over every report that ended since the last pass.
  void presencePass(const Handlers& handlers);
  /// A new assignment: what was sent to the server the connection left gets no answer.
  void presenceRestart();
  std::optional<ActorNotPresent> notPresentFor(std::int64_t player, const core::ActorUuid& uuid) const;
  void endReportLocked(std::map<PresenceKey, NotPresentReport>::iterator it, NotPresentEnd why);
  static constexpr std::size_t kMaxNotPresentReports = 4096;
  mutable std::mutex presenceMutex_;
  std::array<KeepaliveSent, 256> keepalivesSent_{};                            // presenceMutex_
  std::map<PresenceKey, NotPresentReport> notPresent_;                         // presenceMutex_
  std::vector<std::pair<ActorNotPresent, NotPresentEnd>> notPresentEnded_;     // presenceMutex_
  /// Reports that stand, and reports that ended and wait for poll() to say so.
  std::atomic<std::size_t> notPresentCount_{0};
  std::atomic<std::size_t> notPresentEndedCount_{0};
  wire::Token64 tokenSnapshot() const;

  Config config_;
  std::shared_ptr<ISessionProvider> provider_;
  const core::ICrypto& crypto_;
  const core::IClock& clock_;
  const core::ILogger& logger_;

  UdpSocket socket_;
  mutable std::mutex assignmentMutex_;
  Assignment assignment_;
  AssignmentFailure assignmentFailure_;  ///< under assignmentMutex_
  Status failAssignment(AssignmentFailure why);

  mutable std::mutex tokenMutex_;
  TokenInfo token_;
  wire::Token64 token64_{};
  /// Pre-keyed MAC for token64_, rebuilt on rotation. Null when the injected
  /// crypto provider offers no pre-keyed form, which is not an error.
  std::shared_ptr<const core::IMac> mac_;

  Handlers handlers_;
  mutable std::mutex handlersMutex_;

  core::SpscRing<Event> ring_;
  std::atomic<ConnState> state_{ConnState::Idle};
  std::atomic<std::uint32_t> sendNumber_{0};
  std::atomic<bool> running_{false};
  std::thread netThread_;

  std::int64_t readyAtMs_ = 0;
  /// Written where datagrams are received and read by the watchdog in housekeeping. Both
  /// run on the network thread (or the pump() caller); atomic so a host that pumps from
  /// more than one thread still reads a whole value.
  std::atomic<std::int64_t> lastRecvMs_{0};
  /// Sends the socket refused with a fault (Errc::SocketError), for the log's pacing.
  std::atomic<std::uint64_t> socketFaults_{0};
  /// Monotonic ms of the last frame the server signed and this connection verified (a
  /// signed bundle, a bound or legacy control frame, a frame with its own HMAC), or of the
  /// assignment when none has arrived on it yet. A fleet session's silence is measured from
  /// it (FleetSession::checkSilence); a player's watchdog keeps to lastRecvMs_.
  std::atomic<std::int64_t> lastVerifiedMs_{0};
  /// A notification that was not this connection's own was dropped (Stats::wrongApp,
  /// unsignedNotifications): count it, and name it in the log at the first and at every
  /// doubling of the count. Network thread. Out of line, so the receive path stays short.
  void countNotOwn(bool wrongApp, const wire::LongSpatialView& view);
  /// One of a fleet session's three frames (51, 52, 53): verify it, take its own HMAC off
  /// `message` when it carries one, and say whether to queue it. Network thread, and out of
  /// line: a player's connection never gets here.
  bool admitFleetFrame(Bytes& message, bool signedBundle, const Credentials& creds,
                       std::int64_t now);
  /// A fleet session's realtime server released it for a reason that is not idleness: tell
  /// the session now (network thread) and queue the frame for its handler (poll()).
  void fleetSessionReleased(std::uint8_t reason);
  std::int64_t lastCapsMs_ = 0;  ///< monotonic ms of the last CLIENT_CAPABILITIES; 0 = none yet
  /// Written by whichever thread sends and read by the watchdog on the network thread.
  std::atomic<std::int64_t> lastSendMs_{0};
  /// Set by the receive path on a verified idle release; housekeeping goes Inactive.
  std::atomic<bool> idleReleased_{false};
  std::atomic<bool> reconnectRequested_{false};
  /// Set by poll() on an unverified TOKEN_EXPIRED; housekeeping asks the session provider
  /// for a fresh token, at most once every kTokenCheckIntervalMs (lastTokenCheckMs_, the
  /// network thread's), and what the provider answers decides what happens.
  std::atomic<bool> tokenCheckRequested_{false};
  std::int64_t lastTokenCheckMs_ = 0;
  bool tokenChecked_ = false;
  /// This assignment's BOUND_CONTROL nonce, drawn in doAssign() and sent with
  /// CLIENT_CAPABILITIES; 0 when no random bytes were available (the bit is not sent).
  std::atomic<std::uint64_t> controlNonce_{0};
  /// The nonce the last verified CONTROL_BOUND_ACK carried (0: none). While it is
  /// controlNonce_, legacy 22 and 28 are dropped unverified; a new assignment's nonce
  /// no longer matches it, whatever order the two threads ran in.
  std::atomic<std::uint64_t> boundNonce_{0};
  /// Whether CLIENT_CAPABILITIES carries kOwnMediaEcho; Config::ownMediaEcho, then setOwnMediaEcho.
  std::atomic<bool> ownMediaEcho_{false};
  /// The speaker lists setSpeakers last set (nullopt: everyone in range), re-sent with the
  /// capabilities.
  mutable std::mutex speakersMutex_;
  std::optional<std::vector<core::ActorUuid>> voiceSpeakers_;
  std::optional<std::vector<core::ActorUuid>> videoSpeakers_;
  Result<std::uint8_t> sendSpeakerLists(const SpeakerList& voice, const SpeakerList& video,
                                        Sender as = nullptr);
  void resendSpeakerLists();

  /// Monotonic ms of the last send that counts as gameplay input (0: none yet).
  std::atomic<std::int64_t> lastGameplayMs_{0};
  /// The last actor-update payload hash per actor this assignment, so a keyframe that
  /// repeats an unchanged state is not input. An actor's first update is a change. Past
  /// kMaxTrackedActors actors, an untracked actor's keyframe counts as unchanged, so a host
  /// keeping a large world's keyframes going still looks idle when it is.
  struct ActorUuidHasher {
    std::size_t operator()(const core::ActorUuid& u) const noexcept {
      std::uint64_t h = 1469598103934665603ULL;
      for (char c : u) h = (h ^ static_cast<std::uint8_t>(c)) * 1099511628211ULL;
      return static_cast<std::size_t>(h);
    }
  };
  static constexpr std::size_t kMaxTrackedActors = 4096;
  std::unordered_map<core::ActorUuid, std::uint64_t, ActorUuidHasher> actorStateHashes_;
  std::mutex actorStateMutex_;

  /// Config::legacyReconnectWindowMs: a legacy COMMAND_RECONNECT (22) is honoured once per
  /// assignment, and each honoured one must follow the last by the current window. Touched
  /// only on the receive path and in doAssign().
  static constexpr std::int64_t kLegacyReconnectWindowMaxMs = 600'000;
  std::int64_t lastLegacyReconnectMs_ = 0;
  std::int64_t legacyReconnectWindowMs_ = 0;
  bool legacyReconnectHonoured_ = false;
  bool honourLegacyReconnect();
  void noteGameplaySend(wire::MessageType type, const SpatialSend& p);
  bool actorStateChanged(const SpatialSend& p);
  bool idleReleaseFollowsInput() const;
  /// Set when onEventsReady fired; poll() clears it before draining, so an
  /// event queued during or after a drain signals again.
  std::atomic<bool> eventsSignalled_{false};

  /// Send once, wait, and retry once: a session's first awaited send, or an echoed
  /// send that waited across a reassignment (see sendActorUpdateAndWait). `send`
  /// allocates a fresh sequence per call.
  template <class Send>
  WaitOutcome sendAndWait(Send&& send, const core::ActorUuid& uuid, int timeoutMs, bool echoed);

  /// waitForSequence, ending early with `sessionChanged` when `endOnNewSession` and
  /// a new session is connected while it waits.
  WaitOutcome awaitSequence(std::uint8_t sequence, const core::ActorUuid& uuid, int timeoutMs,
                            bool endOnNewSession);

  std::atomic<std::uint64_t> sessionEpoch_{0};
  /// The session epoch of the last awaited send that was answered (poll-thread only).
  std::uint64_t confirmedEpoch_ = ~std::uint64_t{0};

  // One in-flight AndWait at a time (poll-thread only).
  struct PendingWait {
    bool active = false;
    std::uint8_t sequence = 0;
    core::ActorUuid uuid{};
    WaitOutcome outcome;
    bool done = false;
  };
  PendingWait pendingWait_;

  mutable std::mutex statsMutex_;
  Stats stats_;

  // Pending outbound MESSAGE_BUNDLE (Config::bundleSends). Sends from any
  // thread append under bundleMutex_; the net thread (or pump()) flushes when
  // the window passes. bundleBuf_ must be declared before bundle_.
  mutable std::mutex bundleMutex_;
  std::uint8_t bundleBuf_[wire::kMaxDatagramSize];
  wire::BundleWriter bundle_{MutableBytes(bundleBuf_, sizeof(bundleBuf_))};
  std::int64_t bundleOpenedMs_ = 0;
};

/// Owns Connections and bridges them to a CrowdyClient (or a custom session
/// provider). One Connection per app.
class ReplicationClient {
 public:
  struct ConnectResult {
    std::shared_ptr<Connection> connection;
    Status status;
    /// Why the assignment failed, when `status` is its failure (0.95.0): the Application
    /// API's refusal code and `retryAfterMs` (Connection::lastAssignmentFailure()).
    AssignmentFailure failure;

    bool ok() const { return status.ok() && connection != nullptr; }
  };

  ReplicationClient(std::shared_ptr<ISessionProvider> provider,
                    const core::ICrypto& crypto)
      : provider_(std::move(provider)), crypto_(crypto) {}

  /// Create and connect a Connection while preserving the initial assignment
  /// or socket failure. The initial token is required for UDP signing.
  ConnectResult connectWithStatus(const Config& config,
                                  Handlers handlers = {});

  /// Compatibility convenience. Prefer connectWithStatus() when startup
  /// failures must be reported directly; this still leaves the Connection in
  /// Failed state when the initial connect did not succeed.
  std::shared_ptr<Connection> connect(const Config& config, Handlers handlers = {});

  /// Most recently created connection, when still alive. CrowdyClient uses
  /// this to rotate an active gameplay token without owning user connection
  /// handles or introducing the browser UDP-proxy lifecycle.
  std::shared_ptr<Connection> activeConnection() const {
    std::lock_guard lock(connectionMutex_);
    return activeConnection_.lock();
  }

 private:
  std::shared_ptr<ISessionProvider> provider_;
  const core::ICrypto& crypto_;
  mutable std::mutex connectionMutex_;
  std::weak_ptr<Connection> activeConnection_;
};

}  // namespace crowdy::replication
