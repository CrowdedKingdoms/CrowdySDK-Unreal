#pragma once

#include <cstddef>
#include <cstdint>

/// Public Replication API wire protocol constants.
///
/// Source of truth for external integrators:
///   https://docs.crowdedkingdoms.com/replication-api/wire-formats
///   https://docs.crowdedkingdoms.com/replication-api/hmac
///
/// All multi-byte integers are little-endian. Actor UUIDs are 32 ASCII octets
/// (no null terminator). The 64-character app-scoped token is used as-is as
/// 64 key octets (never hex-decoded).
namespace crowdy::wire {

/// Client-facing UDP message types. Spatial types (128-255) have the high bit
/// set; non-spatial/control types are 0-127.
enum class MessageType : std::uint8_t {
  BadMessage = 0,
  /// Several complete messages packed into one datagram, either direction.
  /// The server bundles notifications; the client bundles its requests when
  /// Config::bundleSends is on. Framing: wire::BundleWriter / forEachMessage.
  MessageBundle = 2,
  /// Server -> client: [type][seq][errorCode] correlated by sequence number.
  GenericError = 3,
  /// Client -> server: publish to a channel (always HMAC-authenticated).
  ChannelMessageRequest = 17,
  /// Server -> client: a channel message delivered to a member.
  ChannelMessageNotification = 18,
  /// Client -> server (Buddy v0.35.0): publish to a channel so that only members
  /// with a live actor within maxDistance chunks (Euclidean) of an origin chunk
  /// receive it, as an ordinary ChannelMessageNotification. Always HMAC-signed.
  ChannelMessageRangedRequest = 32,
  /// Client -> server (Buddy v0.37.0): channel audio. Exactly ChannelMessageRequest's
  /// layout and signing with this type byte; the payload is opaque (at most 1,024 bytes).
  /// Needs the channel's send_voice and the session's use_voice_chat, else Unauthorized.
  ChannelAudioRequest = 35,
  /// Server -> client (Buddy v0.37.0): channel audio from another member, exactly
  /// ChannelMessageNotification's layout with this type byte. No echo to the sender.
  ChannelAudioNotification = 36,
  /// Server -> client: reconnect to a different server (load shedding).
  /// [type][32B HMAC over the type byte]. Always sent un-bundled.
  CommandReconnect = 22,
  /// Server -> client: this server released the session.
  /// [type][1B ReleaseReason][32B HMAC over the two leading bytes]. Always un-bundled.
  CommandSessionReleased = 28,
  /// Client -> server: keep-alive for the client's own actor. Reuses the long
  /// spatial layout; no fan-out.
  ClientActorHeartbeat = 26,
  /// Client -> server (Buddy v0.30.0): what this client can read. Long-spatial
  /// layout like the heartbeat; the app payload is a LE u32 of ClientCapability
  /// flags. Bound to the router serving our flow; re-sent periodically.
  ClientCapabilities = 29,
  /// Client -> server (Buddy v0.49.0): the speakers whose spatial voice and video this
  /// session receives. The capabilities' long-spatial layout; the app payload is
  /// [voiceMode][voiceCount][videoMode][videoCount] and the names (SpeakerMode,
  /// 32-byte actor ids). Bound to the router serving our flow; re-sent periodically.
  ClientMediaSpeakers = 47,
  /// Server -> client (Buddy v0.30.0), only after we advertised BundleSigned:
  /// the MessageBundle framing, members with containsAuth = 0, and ONE trailing
  /// 32-byte HMAC(token, everything-before || token). See wire::verifySignedBundle.
  MessageBundleSigned = 30,
  /// Server -> client (Buddy v0.45.0), only after we advertised BoundControl:
  /// CommandReconnect bound to this assignment's nonce.
  /// [type][8B nonce][32B HMAC over the first 9 bytes]. Always un-bundled.
  CommandReconnectBound = 44,
  /// Server -> client (Buddy v0.45.0), only after BoundControl: CommandSessionReleased
  /// bound the same way. [type][1B ReleaseReason][8B nonce][32B HMAC over the first 10].
  CommandSessionReleasedBound = 45,
  /// Server -> client (Buddy v0.46.0), each time it accepts CLIENT_CAPABILITIES with
  /// BoundControl and its nonce: the server will send this assignment's control frames
  /// only in the bound forms. [type][8B nonce][32B HMAC over the first 9 bytes].
  ControlBoundAck = 46,
  /// Client -> server, a fleet session only: start carrying a player. The capabilities'
  /// long-spatial layout (chunk (0,0,0), distance 0, no actor UUID, the fleet session's own
  /// gameTokenId in the tail, signed with the fleet token); the app payload is
  /// [8B player gameTokenId][8B epoch millis][32B proof] (wire::fleetCarryProof).
  FleetCarry = 49,
  /// Client -> server, a fleet session only: the player left the game. FleetCarry's layout;
  /// the app payload is [8B player gameTokenId].
  FleetRelease = 50,
  /// Server -> client, a fleet session only: the answer to a FleetCarry.
  /// [type][8B player gameTokenId][8B user id][1B status]; the user id is 0 unless the
  /// status is 0 (carried). Signed as every fleet frame is: see namespace fleet.
  FleetCarryResult = 51,
  /// Server -> client, a fleet session only: a carry ended.
  /// [type][8B player gameTokenId][1B reason].
  FleetReleased = 52,
  /// Server -> client, a fleet session only: one notification and the only carried players
  /// who may receive it. [type][1B count][count x 8B player gameTokenId][the notification a
  /// player's own session would be sent, in its unsigned form]; 1 to
  /// fleet::kMaxDeliveryRecipients players.
  FleetDelivery = 53,
  /// Server -> client, a fleet session only (realtime servers v0.52.0): something about a
  /// carried player changed. [type][8B player gameTokenId][1B what]; `what` is a set of
  /// FleetPlayerChange bits, never 0. Sent to a session whose capabilities carry
  /// ClientCapability::kFleetPlayerNotices, signed as FleetReleased is.
  FleetPlayerChanged = 61,

  ActorUpdateRequest = 128,
  ActorUpdateNotification = 130,
  VoxelUpdateRequest = 131,
  VoxelUpdateNotification = 133,
  ClientAudioPacket = 134,
  ClientAudioNotification = 135,
  ClientTextPacket = 136,
  ClientTextNotification = 137,
  /// Client sends and server replicates with the same type.
  ClientEventNotification = 138,
  /// Servers send only.
  ServerEventNotification = 139,
  GenericSpatial1 = 140,
  // 141 (SHORT_SPATIAL_MESSAGE) is reserved and not implemented server-side.
  /// Actor-to-actor message. Long spatial layout; chunk + uuid address the
  /// DESTINATION actor; distance/decay ignored.
  SingleActorMessage = 142,
  /// Client -> server: one webcam video FRAGMENT (Buddy v0.25.0). Audio's shape
  /// and gate (`use_video_chat`, bit 9); the payload starts with the 6-byte
  /// fragment header in media/video_frames.hpp and the server never reads it.
  ClientVideoPacket = 143,
  /// Server -> client: fan-out of a video fragment.
  ClientVideoNotification = 144,
  /// Server -> client only: an actor stopped being present. Emitted once over
  /// its last chunk ~5 s after its last update, never for a mere migration.
  /// Payload [1B reason]: 0 STALE, 1 reserved; treat others as STALE.
  ActorLeftNotification = 145,
  /// Server -> client only (Buddy v0.45.0): a chunk was replaced as a whole (a hub's
  /// or mod's world.set_chunk); read it again. Long spatial layout over the chunk;
  /// payload [8B i64 LE updatedAt ms], the stored chunk's new updatedAt.
  ChunkChangedNotification = 146,
};

/// Error codes carried by GenericError frames.
enum class ErrorCode : std::uint8_t {
  NoError = 0,
  UnknownError = 1,
  InvalidToken = 5,
  AppNotFound = 6,
  Unauthorized = 7,
  GameTokenWrongSize = 13,
  InvalidRequest = 15,
  /// The packet's appId is not one this token is scoped to.
  InvalidAppId = 18,
  UserNotAuthenticated = 20,
  /// App-scoped token passed expiresAt — refresh or re-mint, then re-assign.
  TokenExpired = 32,
  /// Buddy v0.37.0: the app's runtime gate is not active (no funds, a spend cap, a lapsed
  /// subscription), so the send was refused. Sent at most once per session about every 5 s;
  /// tell the player the world is paused rather than retrying.
  AppPaused = 33,
};

/// Replication density across Chebyshev distance rings 1-8.
enum class DecayRate : std::uint8_t {
  None = 0,
  Exponential = 1,
  Linear50 = 2,
  Linear25 = 3,
  Linear10 = 4,
  Linear5 = 5,
};

constexpr std::uint8_t kSpatialTypeBit = 0x80;

inline constexpr bool isSpatialType(std::uint8_t t) noexcept {
  return (t & kSpatialTypeBit) != 0;
}

namespace ClientCapability {
inline constexpr std::uint32_t kBundleSigned = 1u << 0;
/// Buddy v0.45.0: 8 nonce bytes follow the flags, and this assignment is sent only the
/// bound control frames (CommandReconnectBound, CommandSessionReleasedBound).
inline constexpr std::uint32_t kBoundControl = 1u << 1;
/// Buddy v0.48.0: send this session its own ClientAudioPacket2 and ClientVideoPacket2, which it
/// is otherwise not sent. A request rather than something this build reads, so it is not in
/// kAll; Config::ownMediaEcho adds it.
inline constexpr std::uint32_t kOwnMediaEcho = 1u << 2;
/// A fleet session only: send it the state its own carried players sent, when another of its
/// carried players is in range. A request like kOwnMediaEcho, so it is not in kAll;
/// FleetSession::setFleetOwnState adds it.
inline constexpr std::uint32_t kFleetOwnState = 1u << 3;
/// A fleet session only (realtime servers v0.52.0): every refusal sent to the session is the
/// 11-byte form, [3][sequence][errorCode][8B player gameTokenId], which names the carried
/// player the refused message was sent for (0 for a message of the session's own). A server
/// before v0.52.0 ignores the bit and sends three bytes, and a player's own session that
/// sets it is served as if it had not. A request, so it is not in kAll;
/// FleetConfig::namedRefusals adds it.
inline constexpr std::uint32_t kFleetNamedRefusal = 1u << 4;
/// A fleet session only (realtime servers v0.52.0): the session is sent FleetPlayerChanged
/// (61) when something about a player it carries changed. A server before v0.52.0 ignores
/// the bit and sends no notice. A request, so it is not in kAll;
/// FleetConfig::playerNotices adds it.
inline constexpr std::uint32_t kFleetPlayerNotices = 1u << 5;
/// Everything this SDK build can read.
inline constexpr std::uint32_t kAll = kBundleSigned | kBoundControl;
}  // namespace ClientCapability

/// The bits of FleetPlayerChanged's `what` byte (realtime servers v0.52.0): what about the
/// carried player changed. Several may be set. Bits 4 to 7 are reserved: a reader ignores
/// the bits it does not know. CrowdyJS `FleetPlayerChange`.
namespace FleetPlayerChange {
/// The player's teams and channels: memberships and roles.
inline constexpr std::uint8_t kGroups = 1u << 0;
/// The player's contacts and blocks.
inline constexpr std::uint8_t kContacts = 1u << 1;
/// The player's communication settings.
inline constexpr std::uint8_t kComm = 1u << 2;
/// The player's app state.
inline constexpr std::uint8_t kAppState = 1u << 3;
}  // namespace FleetPlayerChange

/// True for the long HMAC spatial layout: types 128-140, SingleActorMessage
/// (142), the video pair and actor-left (143-145), plus the non-spatial
/// ClientActorHeartbeat (26), ClientCapabilities (29), ClientMediaSpeakers (47), FleetCarry
/// (49) and FleetRelease (50), which reuse it.
inline constexpr bool isLongSpatialLayout(std::uint8_t t) noexcept {
  return (t >= 128 && t <= 140) || (t >= 142 && t <= 146) ||
         t == static_cast<std::uint8_t>(MessageType::ClientActorHeartbeat) ||
         t == static_cast<std::uint8_t>(MessageType::ClientCapabilities) ||
         t == static_cast<std::uint8_t>(MessageType::ClientMediaSpeakers) ||
         t == static_cast<std::uint8_t>(MessageType::FleetCarry) ||
         t == static_cast<std::uint8_t>(MessageType::FleetRelease);
}

/// Long-spatial requests only a client originates and no server sends back: a receiver
/// drops one rather than read it as a notification.
inline constexpr bool isClientOnlyControlType(std::uint8_t t) noexcept {
  return t == static_cast<std::uint8_t>(MessageType::ClientCapabilities) ||
         t == static_cast<std::uint8_t>(MessageType::ClientMediaSpeakers) ||
         t == static_cast<std::uint8_t>(MessageType::FleetCarry) ||
         t == static_cast<std::uint8_t>(MessageType::FleetRelease);
}

/// How a ClientMediaSpeakers changes one kind's list (Buddy v0.49.0).
enum class SpeakerMode : std::uint8_t {
  Keep = 0,      ///< leave this kind's list as it is
  Only = 1,      ///< receive only the names that follow (none when there are none)
  Everyone = 2,  ///< receive everyone in range again
};
/// The most names one list carries, and an app's number when it sets none.
inline constexpr std::size_t kMaxSpeakers = 32;

/// Server-only downlink opcodes a client never originates (Buddy drops them).
inline constexpr bool isServerOnlySpatialType(std::uint8_t t) noexcept {
  return t == 130 || t == 133 || t == 135 || t == 137 || t == 139 || t == 144 || t == 145 ||
         t == 146;
}

/// The reason byte of an ActorLeftNotification payload; anything unknown is STALE (0).
inline constexpr std::uint8_t actorLeftReason(const std::uint8_t* payload,
                                              std::size_t payloadLen) noexcept {
  return (payloadLen >= 1 && payload[0] == 1) ? 1 : 0;
}

// ---- Long form spatial layout offsets --------------------------------------
// [1B type][8B appId][8B chunkX][8B chunkY][8B chunkZ]
// [1B distance][1B decay][1B containsAuth][32B uuid]
// [payload ...]
// [optional 32B HMAC][8B gameTokenId (C->S) / epochMillis (S->C)][1B seq]

namespace offsets {
constexpr std::size_t kType = 0;
constexpr std::size_t kAppId = 1;
constexpr std::size_t kChunkX = 9;
constexpr std::size_t kChunkY = 17;
constexpr std::size_t kChunkZ = 25;
constexpr std::size_t kDistance = 33;
constexpr std::size_t kDecay = 34;
constexpr std::size_t kContainsAuth = 35;
constexpr std::size_t kUuid = 36;
constexpr std::size_t kPayload = 68;
}  // namespace offsets

constexpr std::size_t kUuidSize = 32;
constexpr std::size_t kHmacTagSize = 32;
constexpr std::size_t kTokenOctets = 64;
constexpr std::size_t kLongSpatialHeaderSize = offsets::kPayload;          // 68
constexpr std::size_t kTailNoHmac = 8 + 1;                                 // 9
constexpr std::size_t kTailWithHmac = kHmacTagSize + kTailNoHmac;          // 41
constexpr std::size_t kMinLongSpatialNoHmac = kLongSpatialHeaderSize + kTailNoHmac;    // 77
constexpr std::size_t kMinLongSpatialWithHmac = kLongSpatialHeaderSize + kTailWithHmac;  // 109

/// The servers cap datagrams at the IPv6-safe UDP payload size; keep every
/// message (header + payload + tail) at or under this.
constexpr std::size_t kMaxDatagramSize = 1232;
/// Maximum payload for a signed long-spatial message that fits one datagram.
constexpr std::size_t kMaxLongSpatialPayload =
    kMaxDatagramSize - kLongSpatialHeaderSize - kTailWithHmac;  // 1123

/// Replication distance is clamped to Chebyshev rings 0-8 server-side.
constexpr std::uint8_t kMaxDistance = 8;

// ---- GenericError frame -----------------------------------------------------
// [1B type=3][1B seq][1B errorCode]
constexpr std::size_t kGenericErrorSize = 3;
// A refusal that names its player (realtime servers v0.52.0, to a fleet session whose
// capabilities carry ClientCapability::kFleetNamedRefusal):
// [1B type=3][1B sequence][1B errorCode][8B player gameTokenId i64 LE]. The id is the game
// token id in the tail of the refused message, or 0 when that was the session's own.
constexpr std::size_t kNamedGenericErrorSize = kGenericErrorSize + 8;  // 11

// ---- CommandReconnect frame -------------------------------------------------
// [1B type=22][32B HMAC-SHA256 over the type byte, keyed on the game token]
constexpr std::size_t kCommandReconnectSize = 1 + kHmacTagSize;
constexpr std::size_t kCommandSessionReleasedSize = 2 + kHmacTagSize;
/// The nonce a client sends with ClientCapability::kBoundControl, new for every assignment.
constexpr std::size_t kControlNonceSize = 8;
// [1B type=44][8B nonce][32B HMAC over the first 9 bytes]
constexpr std::size_t kCommandReconnectBoundSize = 1 + kControlNonceSize + kHmacTagSize;
// [1B type=45][1B reason][8B nonce][32B HMAC over the first 10 bytes]
constexpr std::size_t kCommandSessionReleasedBoundSize = 2 + kControlNonceSize + kHmacTagSize;
// [1B type=46][8B nonce][32B HMAC over the first 9 bytes]
constexpr std::size_t kControlBoundAckSize = 1 + kControlNonceSize + kHmacTagSize;

/// The reason byte of CommandSessionReleased. Treat a value not listed as Stale.
enum class ReleaseReason : std::uint8_t {
  Deauthorized = 0,
  Stale = 1,
  TokenExpired = 2,
  Overload = 3,
  Rebalance = 4,
  /// No gameplay input for the app's idle timeout (Buddy v0.44.0). Final: the
  /// connection goes Inactive and does not reassign until connect() is called.
  Idle = 5,
};

// ---- Fleet session messages ---------------------------------------------------
// A fleet session is one realtime session of an organization's game server that carries
// many players. A message it sends for a carried player is the message that player's own
// session would send, with the tail's game token id the PLAYER's and the HMAC keyed with
// the FLEET token; its own messages carry its own game token id.
namespace fleet {
/// The ASCII label a FleetCarry proof starts with (14 bytes, no terminator on the wire).
inline constexpr char kCarryProofLabel[] = "ck-fleet-carry";
constexpr std::size_t kCarryProofLabelSize = sizeof(kCarryProofLabel) - 1;  // 14
/// label + fleet gameTokenId + player gameTokenId + epoch millis.
constexpr std::size_t kCarryProofMessageSize = kCarryProofLabelSize + 8 + 8 + 8;  // 38
// FleetCarry app payload: [8B player gameTokenId][8B epoch millis][32B proof]
constexpr std::size_t kCarryPlayerOffset = 0;
constexpr std::size_t kCarryEpochOffset = 8;
constexpr std::size_t kCarryProofOffset = 16;
constexpr std::size_t kCarryPayloadSize = 8 + 8 + kHmacTagSize;  // 48
// FleetRelease app payload: [8B player gameTokenId]
constexpr std::size_t kReleasePayloadSize = 8;
// FleetCarryResult: [1B type=51][8B player gameTokenId][8B user id][1B status]
constexpr std::size_t kCarryResultSize = 1 + 8 + 8 + 1;  // 18
// FleetReleased: [1B type=52][8B player gameTokenId][1B reason]
constexpr std::size_t kReleasedSize = 1 + 8 + 1;  // 10
// FleetPlayerChanged: [1B type=61][8B player gameTokenId][1B what]
constexpr std::size_t kPlayerChangedSize = 1 + 8 + 1;  // 10
// FleetDelivery: [1B type=53][1B count][count x 8B player gameTokenId][notification]
constexpr std::size_t kDeliveryHeaderSize = 2;
/// The most players one FleetDelivery lists; the server splits a longer list over frames.
constexpr std::size_t kMaxDeliveryRecipients = 32;

// How the server frames are signed (realtime servers v0.50.3; FleetPlayerChanged, v0.52.0,
// travels exactly as FleetReleased does). A session reads both forms whatever it advertised:
//
//  - a member of a MESSAGE_BUNDLE_SIGNED (30): the frame as above, with no HMAC of its own
//    (the bundle's one HMAC covers it). Only to a session that advertised BundleSigned.
//  - alone in its datagram, or a member of a MESSAGE_BUNDLE (2): the frame followed by 32
//    bytes, HMAC-SHA256(key = the fleet token's 64 octets, message = every byte of the
//    frame from the type byte on, followed by the fleet token's 64 octets). To a session
//    that did not advertise BundleSigned, and to any session for a FleetDelivery too large
//    to be a bundle member (above kMaxBundledDeliverySize).
constexpr std::size_t kCarryResultSignedSize = kCarryResultSize + kHmacTagSize;  // 50
constexpr std::size_t kReleasedSignedSize = kReleasedSize + kHmacTagSize;        // 42
constexpr std::size_t kPlayerChangedSignedSize = kPlayerChangedSize + kHmacTagSize;  // 42
/// The largest FleetDelivery that travels inside a MESSAGE_BUNDLE_SIGNED.
constexpr std::size_t kMaxBundledDeliverySize = 1197;
/// The largest datagram a fleet session is sent: a FleetDelivery for one player, alone, with
/// its own HMAC (2 + 8 + a 1,200-byte notification + 32). Nothing else the server sends a
/// client is above kMaxDatagramSize (1,232). Size receive buffers for this.
constexpr std::size_t kMaxReceiveDatagramSize = 1242;
/// The server refuses a FleetCarry whose time is further than this from its own (status 3).
constexpr std::int64_t kCarryClockToleranceMs = 30 * 1000;
}  // namespace fleet

// ---- Channel message layouts ------------------------------------------------
// Request (client -> server):
//   [1B type=17][8B channelId][32B uuid][2B payloadLen][payload]
//   [1B containsAuth=1][32B HMAC][8B gameTokenId][1B seq]
// Notification (server -> client):
//   [1B type=18][8B channelId][32B senderUuid][2B payloadLen][payload]
//   [8B epochMillis][1B seq]
// Channel audio (Buddy v0.37.0) is the same pair with type bytes 35 and 36.
namespace channel {
constexpr std::size_t kHeaderSize = 1 + 8 + kUuidSize + 2;  // 43 (through payloadLen)
constexpr std::size_t kChannelIdOffset = 1;
constexpr std::size_t kUuidOffset = 9;
constexpr std::size_t kPayloadLenOffset = 41;
constexpr std::size_t kPayloadOffset = kHeaderSize;
constexpr std::size_t kRequestTailSize = 1 + kHmacTagSize + 8 + 1;  // 42
constexpr std::size_t kNotificationTailSize = 8 + 1;                // 9
constexpr std::size_t kMinRequestSize = kHeaderSize + kRequestTailSize;            // 85
constexpr std::size_t kMinNotificationSize = kHeaderSize + kNotificationTailSize;  // 52
constexpr std::size_t kMaxPayload = 1024;
}  // namespace channel

// Ranged request (client -> server, Buddy v0.35.0): opcode 17's type, channelId and
// uuid, then the origin and the distance, then 17's payload and tail.
//   [1B type=32][8B channelId][32B uuid][8B appId][8B chunkX][8B chunkY][8B chunkZ]
//   [4B maxDistance u32][2B payloadLen][payload][1B containsAuth=1][32B HMAC]
//   [8B gameTokenId][1B seq]
namespace channel_ranged {
constexpr std::size_t kAppIdOffset = 41;
constexpr std::size_t kChunkXOffset = 49;
constexpr std::size_t kChunkYOffset = 57;
constexpr std::size_t kChunkZOffset = 65;
constexpr std::size_t kMaxDistanceOffset = 73;
constexpr std::size_t kPayloadLenOffset = 77;
constexpr std::size_t kHeaderSize = 79;  // through payloadLen
constexpr std::size_t kPayloadOffset = kHeaderSize;
constexpr std::size_t kMinRequestSize = kHeaderSize + channel::kRequestTailSize;  // 121
/// Largest maxDistance the server accepts (the GraphQL Int ceiling).
constexpr std::uint32_t kMaxDistance = 0x7FFFFFFFu;
}  // namespace channel_ranged

// ---- Event payload ----------------------------------------------------------
// Client/server event messages carry [2B eventType][state...] in the payload
// region of the long spatial layout.
constexpr std::size_t kEventTypeSize = 2;

// ---- Voxel payload ----------------------------------------------------------
// [2B voxelX][2B voxelY][2B voxelZ][2B voxelType][2B stateLen][state...]
namespace voxel {
constexpr std::size_t kFixedSize = 10;
constexpr std::size_t kXOffset = 0;
constexpr std::size_t kYOffset = 2;
constexpr std::size_t kZOffset = 4;
constexpr std::size_t kTypeOffset = 6;
constexpr std::size_t kStateLenOffset = 8;
constexpr std::size_t kStateOffset = 10;
/// Most bytes a voxel edit's state may carry; the server refuses longer with InvalidRequest.
constexpr std::size_t kMaxStateSize = 1024;
}  // namespace voxel

}  // namespace crowdy::wire
