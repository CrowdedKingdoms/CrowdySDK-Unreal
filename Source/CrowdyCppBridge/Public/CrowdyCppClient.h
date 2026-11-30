#pragma once

#include "CoreMinimal.h"
#include "CrowdyNativeExec.h"
#include "CrowdyNativeKit.h"
#include "Dom/JsonObject.h"
#include "Misc/Optional.h"
#include "Templates/Function.h"

// How many times a request the platform refused as busy is sent again before its refusal is reported.
inline constexpr int32 CrowdyCppMaxBusyRetries = 3;

// Refuses a gameplay-token mint or refresh until the player records consent; no retry succeeds before that.
inline constexpr const TCHAR* CrowdyCppLegalAcceptanceRequiredCode = TEXT("LEGAL_ACCEPTANCE_REQUIRED");

// A platform operator blocked the account: every sign-in and request is refused, and retrying does not help.
inline constexpr const TCHAR* CrowdyCppAccountBlockedCode = TEXT("ACCOUNT_BLOCKED");

// The app refused this player's own access: revoked, suspended until a time, or never granted (or the grant expired).
inline constexpr const TCHAR* CrowdyCppAccessRevokedCode = TEXT("ACCESS_REVOKED");
inline constexpr const TCHAR* CrowdyCppAccessSuspendedCode = TEXT("ACCESS_SUSPENDED");
inline constexpr const TCHAR* CrowdyCppAccessNotGrantedCode = TEXT("ACCESS_NOT_GRANTED");

// Refuses a gameplay-token mint or refresh until the player's date of birth and country are recorded.
inline constexpr const TCHAR* CrowdyCppAgeRequiredCode = TEXT("AGE_REQUIRED");

// Refuses a gameplay-token mint or refresh for a password account that has not confirmed its email yet.
inline constexpr const TCHAR* CrowdyCppEmailConfirmationRequiredCode = TEXT("EMAIL_CONFIRMATION_REQUIRED");

// Answers a recorded age when the account already has one.
inline constexpr const TCHAR* CrowdyCppConflictCode = TEXT("CONFLICT");

// The player may not play here, whatever is sent next: their age, their country, or an app not yet set up for players under 18.
inline constexpr const TCHAR* CrowdyCppAgeRequirementNotMetCode = TEXT("AGE_REQUIREMENT_NOT_MET");
inline constexpr const TCHAR* CrowdyCppTerritoryNotSupportedCode = TEXT("TERRITORY_NOT_SUPPORTED");
inline constexpr const TCHAR* CrowdyCppSafetyModeratorRequiredCode = TEXT("SAFETY_MODERATOR_REQUIRED");
inline constexpr const TCHAR* CrowdyCppSafetyLogRequiredCode = TEXT("SAFETY_LOG_REQUIRED");

// Whether Code refuses the player's access as a whole (a blocked account or one of the app's access refusals), which no retry fixes.
inline bool CrowdyCppIsAccessRefusalCode(const FString& Code)
{
	return Code.Equals(CrowdyCppAccountBlockedCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppAccessRevokedCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppAccessSuspendedCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppAccessNotGrantedCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppAgeRequirementNotMetCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppTerritoryNotSupportedCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppSafetyModeratorRequiredCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppSafetyLogRequiredCode, ESearchCase::CaseSensitive);
}

// What to tell the player for a refusal. Names no age and no reason for an age refusal, as the platform requires.
inline FString CrowdyCppPlayerRefusalText(const FString& Code, const FString& ServerMessage)
{
	if (Code.Equals(CrowdyCppAgeRequirementNotMetCode, ESearchCase::CaseSensitive))
	{
		return TEXT("You can't play this game.");
	}
	if (Code.Equals(CrowdyCppTerritoryNotSupportedCode, ESearchCase::CaseSensitive))
	{
		return TEXT("This game is not available where you are.");
	}
	if (Code.Equals(CrowdyCppSafetyModeratorRequiredCode, ESearchCase::CaseSensitive)
		|| Code.Equals(CrowdyCppSafetyLogRequiredCode, ESearchCase::CaseSensitive))
	{
		return TEXT("This game can't admit you yet.");
	}
	return ServerMessage;
}

// A random id this install keeps, sent only with sign-up and a recorded age so an age refusal locks a device, not a network.
CROWDYCPPBRIDGE_API FString CrowdyCppDeviceId();
CROWDYCPPBRIDGE_API bool CrowdyCppRequestNeedsDeviceId(FUtf8StringView Body);

// Whether busy refusals are retried at all: the crowdy.net.retry.busy console variable. Game thread only.
CROWDYCPPBRIDGE_API bool CrowdyCppIsBusyRetryEnabled();

// Wait before retry RetryIndex: a named wait plus 0-20% (at least 100 ms), unset past 5 s; else 0.1-0.2 s doubled.
CROWDYCPPBRIDGE_API TOptional<double> CrowdyCppBusyRetryDelaySeconds(int32 RetryIndex, TOptional<int64> RetryAfterMs);

/**
 * The parsed outcome of any RunOp, an operation routed generically through CrowdyCPP. Data is the GraphQL
 * response's `data` object, re-serialized from the CrowdyCPP outcome, nesting-guarded, then re-parsed with the UE
 * JSON reader. bTransportOk is the transport-success flag: a network/GraphQL failure reports bTransportOk == false
 * with Data null and the reason in ErrorMessage; the per-op logic outcome (e.g. a delete returning false) lives
 * inside Data.
 */
struct FCrowdyCppJsonResult
{
	bool bTransportOk = false;
	TSharedPtr<FJsonObject> Data;   // the GraphQL `data` object when bTransportOk
	FString ErrorMessage;

	// The server's stable extensions.code for the first GraphQL error, empty when the failure carried none (a
	// network error, a timeout, a non-2xx with no error body). Branch on this rather than on ErrorMessage, which is
	// written for a human and the server is free to reword. APP_UNAVAILABLE is the one every caller should know:
	// the app's datacenter cannot serve it right now and there is nowhere else to go, so a retry elsewhere is not
	// the answer and ErrorMessage is worth showing verbatim.
	FString ErrorCode;

	// The same error's blame verbatim, its retryable (only alongside a blame) and retryAfterMs, after any retries.
	FString Blame;
	bool bRetryable = false;
	TOptional<int64> RetryAfterMs;

	// The same error's extensions.reason, on the few codes that carry one.
	FString ErrorReason;

	// On ACTOR_EXISTS: true when the taken uuid is already the caller's actor, false when another player holds it.
	TOptional<bool> OwnedByCaller;

	// On a limit refusal such as APP_LIMIT_REACHED: the cap that refused (extensions.max), unset when the server did not say.
	TOptional<int64> LimitValue;

	// The `data` object as MessagePack, filled by RunOpMsgpack instead of Data.
	TArray<uint8> Msgpack;
};

/**
 * The parsed outcome of a sign-in. Every sign-in path (password, register, dev bypass, magic link, social) returns
 * the same payload, so they share one result. The token is the identity SESSION token: it mints app-scoped
 * gameplay tokens and is never itself accepted by the gameplay roots or the UDP surface.
 * Email and Gamertag are empty when the server returns them as null.
 */
struct FCrowdyCppAuthResult
{
	bool bOk = false;
	FString ErrorMessage;
	FString ErrorCode;      // the server's extensions.code, as on FCrowdyCppJsonResult
	FString BlockedUntil;   // ISO-8601 end of a timed block (ACCOUNT_BLOCKED) or suspension (ACCESS_SUSPENDED); empty otherwise
	FString SessionToken;
	int64 SessionGameTokenID = 0;
	int64 UserID = 0;
	FString Email;
	FString Gamertag;
};

/**
 * The parsed outcome of an app-token mint or refresh. The token is the app-scoped gameplay credential: the Game API
 * bearer, the UDP HMAC key, and (as the game token id) the UDP spatial message tail. The two ids arrive as BigInt
 * JSON strings and are widened here; the URLs are the per-app endpoints to adopt, and are empty when the server
 * returns them as null.
 */
struct FCrowdyCppAppTokenResult
{
	bool bOk = false;
	FString ErrorMessage;
	FString ErrorCode;      // the server's extensions.code, as on FCrowdyCppJsonResult
	FString BlockedUntil;   // as on FCrowdyCppAuthResult
	FString AppToken;
	int64 AppGameTokenID = 0;
	FString AppID;
	// The user the token signs in; 0 when the answer carried none.
	int64 UserID = 0;
	FString ExpiresAt;
	FString GameApiUrl;
	FString GameApiWsUrl;

	// The shared origin: one name that every datacenter answers, so it survives the loss of the single instance
	// GameApiUrl names. Feed it back as FCrowdyCppClientConfig::DiscoveryUrl and a client whose endpoint dies can
	// ask where to go next instead of retrying an address that has stopped answering. Empty when the server has no
	// public URL.
	FString DiscoveryUrl;

	FString LaunchUrl;

	// The app's runtime gate when the token was issued: ACTIVE when the app runs, anything else means it is paused and
	// the reason says why. Both are empty when the answer carried no gate.
	FString RuntimeGateStatus;
	FString RuntimeGateReason;

	// The replication server the Game API installed this token on, when the request named one. Empty on a mint, on
	// a rotation that named no server, and on one the API answered without an authorizedServer: in all three the
	// holder of this token has to re-assign before it can send. Never assume the server it was asked about.
	FString AuthorizedServerIp4;
	int32 AuthorizedServerClientPort = 0;

	bool HasAuthorizedServer() const { return !AuthorizedServerIp4.IsEmpty() && AuthorizedServerClientPort > 0; }
};

/**
 * The outcome of an operation whose payload has no typed counterpart here, handed back as the already-unwrapped
 * value of the operation's single selected field rather than the whole GraphQL data object. It is an FJsonValue
 * rather than an FJsonObject because some of these operations select a list.
 */
struct FCrowdyCppJsonValueResult
{
	bool bOk = false;
	TSharedPtr<FJsonValue> Value;
	FString ErrorMessage;
	FString ErrorCode;      // the server's extensions.code, as on FCrowdyCppJsonResult
};

/** The outcome of an operation that answers with a single boolean. bOk is the transport flag; bValue is the answer. */
struct FCrowdyCppBoolResult
{
	bool bOk = false;
	bool bValue = false;
	FString ErrorMessage;
	FString ErrorCode;      // the server's extensions.code, as on FCrowdyCppJsonResult
};

/** A Mod Script's module as its grid serves it, its bytes already checked against the digest, ABI 0 and its summary. */
struct FCrowdyCppModClientArtifact
{
	bool bOk = false;
	FString ErrorMessage;
	FString ErrorCode;      // the server's extensions.code, as on FCrowdyCppJsonResult
	FString ErrorReason;    // the same error's extensions.reason, as on FCrowdyCppJsonResult

	// The platform answered, but the module failed the digest, ABI or summary check.
	bool bCheckRefused = false;

	FString ModId;
	FString Name;
	int64 GridId = 0;
	int32 ClientVersion = 0;
	TArray<uint8> Bytes;
	FString Digest;         // SHA-256 of Bytes, lowercase hex
	int64 FuelPerDispatch = 0;
	int32 TickIntervalMs = 0;
	FString CapabilityHash;
	TArray<FString> HostFunctions;
};

/** What each of an organization's apps may run in one datacenter once the organization is funded, and whether an operator set it. */
struct FCrowdyCppComputeCeiling
{
	bool bOk = false;
	FString ErrorMessage;
	FString ErrorCode;      // the server's extensions.code, as on FCrowdyCppJsonResult

	FString OrgID;
	int64 MaxInstances = 0;
	int64 MaxReservedMb = 0;
	// True when an operator set the two limits for this organization; otherwise they are the platform defaults.
	bool bOperatorSet = false;
	bool bFunded = false;
	int64 DefaultMaxInstances = 0;
	int64 DefaultMaxReservedMb = 0;
	// Why and when the operator set the limits; empty unless bOperatorSet.
	FString Reason;
	FString UpdatedAt;
};

enum class ECrowdyCppManagedPlayerOutcome : uint8
{
	Deleted,
	NotFound,
	LegalHold,
	Unknown
};

struct FCrowdyCppManagedPlayerRemoval
{
	FString ExternalId;
	ECrowdyCppManagedPlayerOutcome Outcome = ECrowdyCppManagedPlayerOutcome::Unknown;
};

/** The outcome of removing managed players in one call. bOk is the transport flag; a held player does not fail the call. */
struct FCrowdyCppManagedPlayersRemoved
{
	bool bOk = false;
	FString ErrorMessage;
	FString ErrorCode;      // the server's extensions.code, as on FCrowdyCppJsonResult

	int32 Deleted = 0;
	int32 NotFound = 0;
	int32 Held = 0;
	// Every external id sent, once, in the order it first appeared.
	TArray<FCrowdyCppManagedPlayerRemoval> Players;
};

/** The outcome of an operation that answers with a list of strings. */
struct FCrowdyCppStringListResult
{
	bool bOk = false;
	TArray<FString> Values;
	FString ErrorMessage;
};

struct FCrowdyCppLegalDocument
{
	FString Title;
	FString Url;
};

struct FCrowdyCppLegalDocumentsResult
{
	bool bOk = false;
	TArray<FCrowdyCppLegalDocument> Documents;
	FString ErrorMessage;
};

/** One model the Studio agent may use in an app. ContextWindow is 0 when the platform does not state one. */
struct FCrowdyCppStudioModel
{
	FString Id;
	FString Name;
	int32 ContextWindow = 0;
	TArray<FString> InputModalities;
	/** The rate card, in millionths of a US dollar per million tokens; 0 when not given. */
	int64 InputMicroUsdPerMillion = 0;
	int64 OutputMicroUsdPerMillion = 0;
	int64 ReasoningMicroUsdPerMillion = 0;
	int64 CachedInputMicroUsdPerMillion = 0;
};

/** The outcome of FetchStudioModels. HttpStatus is 0 when no answer arrived; the error fields come from the error body. */
struct FCrowdyCppStudioModelsResult
{
	bool bOk = false;
	int32 HttpStatus = 0;
	FString ErrorMessage;
	FString ErrorCode;
	bool bRetryable = false;
	TArray<FCrowdyCppStudioModel> Models;
};

/**
 * Which bearer a call carries. There is one API origin and two tokens: Game is the app-scoped gameplay credential
 * (or a manage_apps token for authoring ops), Management is the user's identity session token. A call never
 * inherits whichever bearer the previous caller happened to leave installed; the plane is resolved per call.
 *
 * One origin serves both planes, so the plane chooses only the token. The two are not interchangeable: the same call
 * under each answers about a different subject.
 */
enum class ECrowdyCppTokenPlane : uint8
{
	Game,
	Management
};

/**
 * How to reach the API. Two URLs, but unlike the pair this replaced they are not two planes: ApiUrl is where this
 * client talks, and DiscoveryUrl is the fallback it consults when that stops working.
 *
 * Passed as a struct rather than as two strings on purpose. The old factory took (GameApiUrl, ManagementApiUrl) in
 * that order, and a two-string call carrying the old meaning would still compile while quietly pointing the client
 * at the wrong origin, which only a live server could reveal.
 */
struct FCrowdyCppClientConfig
{
	/**
	 * The API base URL this client issues against. For a per-game client that is the app's OWN datacenter endpoint
	 * (mintAppToken's gameApiUrl, or appDiscovery's), because an app lives in one datacenter and that is where its
	 * shards are. A request answered anywhere else is refused rather than served across a WAN.
	 *
	 * Before the app is known, the shared origin is the right value: it answers everywhere.
	 */
	FString ApiUrl;

	/**
	 * The shared origin, which is a multivalue DNS record over every datacenter's balancer. Deliberately not ApiUrl:
	 * ApiUrl names one instance, and that instance is exactly the thing that can die. Leave it empty and a client
	 * that loses its endpoint can only retry an address that has stopped answering.
	 *
	 * Setting it does not by itself make the client mobile. Re-discovery reads a cached answer that
	 * SetRediscoveredEndpoint supplies, because CrowdyCPP's own bootstrap re-discovery runs on its blocking
	 * transport, which this bridge does not install.
	 */
	FString DiscoveryUrl;

	// What makes two clients the same client. An owner that caches one compares configs to decide whether to reuse
	// it, and a client that has since MOVED still matches the config it was built from: the move is the client
	// recovering on its own, and rebuilding it would undo that and cancel everything in flight to do so.
	bool operator==(const FCrowdyCppClientConfig& Other) const
	{
		return ApiUrl == Other.ApiUrl && DiscoveryUrl == Other.DiscoveryUrl;
	}

	bool operator!=(const FCrowdyCppClientConfig& Other) const { return !(*this == Other); }
};

/** One app's placement, as answered by appDiscovery. */
struct FCrowdyCppAppEndpoint
{
	FString AppID;
	FString DatacenterCode;   // e.g. "or" / "va"; empty when the app has no placement
	FString GameApiUrl;
	FString GameApiWsUrl;

	// True when this entry names somewhere to go. An app with no placement is a legitimate answer meaning "stay on
	// the shared origin", not a broken app, so it is told apart from a failed query rather than folded into one.
	bool IsPlaced() const { return !GameApiUrl.IsEmpty(); }
};

/** The outcome of an appDiscovery query. bOk is the transport-success flag; an app with no placement is still bOk. */
struct FCrowdyCppAppDiscoveryResult
{
	bool bOk = false;
	TArray<FCrowdyCppAppEndpoint> Endpoints;
	FString ErrorMessage;
};

/**
 * One frame of the realtime CONTROL stream: the lifecycle of the API instance this client is connected to, as
 * opposed to anything about gameplay.
 *
 * SERVER_DRAINING is why this exists. It is the only advance warning that an instance is being taken out of
 * service, and a client speaking UDP natively never subscribed to the stream that carries it, so it used to learn
 * its instance was going away by watching it stop answering.
 */
struct FCrowdyCppRealtimeControlEvent
{
	FString Status;    // "failed", or "draining" for the one advisory case
	FString Code;      // branch on this, never on Message: the server is free to reword the text
	FString Message;
	bool bRetryable = true;

	// This instance is going out of service but the stream still works. Move now rather than waiting for it to stop.
	bool IsDraining() const { return Code == TEXT("SERVER_DRAINING"); }

	// The subscription ends right after this, so the cause has to be fixed and the subscription reopened. Draining
	// is the exception: it arrives mid-stream on a healthy subscription and does not end it.
	bool IsTerminal() const { return !IsDraining() && Status == TEXT("failed"); }
};

// Completed calls, failures and issue-to-completion latency for one operation name, subscriptions excluded.
struct FCrowdyCppOpStats
{
	FString Operation;
	int32 Calls = 0;
	int32 Failures = 0;
	// Re-sends that went out after a platform refusal, and requests that succeeded after at least one of those.
	int32 Retries = 0;
	int32 RecoveredByRetry = 0;
	double MaxMs = 0.0;
	// The most recent latencies, oldest first, at most FCrowdyCppClient::OpLatencySamples of them.
	TArray<double> RecentLatenciesMs;
	// Final attempt sent to handed to the engine HTTP module, for requests handed off and not canceled.
	TArray<double> RecentSdkMs;
	// Handed off to completion delivered, including any wait inside the HTTP module and until the next Poll.
	TArray<double> RecentHttpMs;
	// Failures by reason: the server's error code, "http <status>", "graphql", "rejected", "canceled" or "transport".
	// At most eight reasons per operation; the rest are counted under "other".
	TArray<TPair<FString, int32>> FailureReasons;
};

// Bytes the HTTP transport sent and received, how many responses it got, and how many requests it holds open now
// and at most since the last reset.
struct FCrowdyCppTransportStats
{
	int64 RequestBytes = 0;
	int64 ResponseBytes = 0;
	int32 Responses = 0;
	int32 InFlight = 0;
	int32 PeakInFlight = 0;
};

/**
 * An opaque reference to one issued request, returned by every issuing call. Its only use is to cancel that request
 * before it completes; it carries no result and it does not keep anything alive. A handle whose request has already
 * completed refers to nothing, and cancelling it is a no-op rather than an error.
 */
struct FCrowdyCppRequestHandle
{
	uint64 Id = 0;

	bool IsValid() const { return Id != 0; }
};

/**
 * An opaque reference to one live subscription, returned by Subscribe. Unlike a request handle it refers to
 * something that stays open: it is valid until the caller unsubscribes, the server ends the subscription, or the
 * client is closed.
 */
struct FCrowdyCppSubscriptionHandle
{
	uint64 Id = 0;

	bool IsValid() const { return Id != 0; }
};

/**
 * What one subscription delivers. Every callback runs on the thread that drives Poll(), which is the game thread,
 * and none of them runs after Unsubscribe returns for that subscription.
 *
 * A subscription is a stream rather than a request, so unlike a completion these may run any number of times, or
 * not at all. What is guaranteed is that a subscription which ends for any reason other than the caller's own
 * Unsubscribe says so exactly once, through either OnComplete or a terminal OnError.
 */
struct FCrowdyCppSubscriptionCallbacks
{
	// One server push, carrying the GraphQL response's `data` object.
	TFunction<void(TSharedPtr<FJsonObject> Data)> OnNext;

	// The subscription failed. bTerminal is true when it is over and no further callback will arrive; it is false
	// for a failure the client will recover from by reconnecting and replaying the subscription itself.
	TFunction<void(const FString& Message, bool bTerminal)> OnError;

	// The server ended the subscription normally. Nothing arrives after this.
	TFunction<void()> OnComplete;
};

/**
 * Which generated operation set an operation name is looked up in. Each value maps to one namespace of the API's
 * generated operations, which is the authority on the operation's single-operation GraphQL document, so no query
 * text is maintained by hand here.
 *
 * It is not the authority on which token to send. The platform merged its two GraphQL origins into one and the
 * generated set stopped naming an endpoint at all, while the two tokens still mean different things. The bearer
 * therefore comes from the domain, or from a plane the caller names explicitly.
 */
enum class ECrowdyCppApiDomain : uint8
{
	Auth,
	Users,
	Apps,
	AppAccess,
	GameApps,
	Organizations,
	CrowdyStudio,
	Teams,
	Channels,
	Avatars,
	State,
	Host,
	Chunks,
	Voxels,
	Actors,
	ServerStatus,
	Teleport,
	Platform,
	Realtime,
	// A player's own safety controls in one app.
	Safety,
	// Server code for an app (build, deploy, versions, logs), as its developer: the session bearer by default. A player's connect and
	// own mod operations carry the app token.
	Exec,
	// Grid claims and listings. Player and studio operations share it, so each operation names its plane.
	Marketplace,
	// A grid's own channels and tokens. Each operation names its plane.
	Grids,
	// The Studio agent's consent, metered usage and live-modding gate, under the app token.
	CrowdyStudioAgent
};

/**
 * Unreal-typed facade over a vendored crowdy::CrowdyClient driving the async,
 * non-throwing API path. It hides the CrowdyCPP client
 * behind a pimpl so this header exposes only Unreal types: callers need neither
 * the CrowdyCPP include path nor exception support, matching the bridge boundary
 * the funnel established.
 *
 * Lifetime: async requests capture into the underlying client, so this facade
 * must outlive every in-flight request; a subsystem that owns one across ticks
 * and calls Poll() each tick satisfies that. Callbacks are delivered from Poll(),
 * so an OnDone should capture only state that outlives the next Poll() (prefer a
 * TWeakObjectPtr / TWeakPtr over a raw pointer).
 *
 * Threading: issue from the game thread only. The bearer for a call is installed on
 * the underlying client immediately before the request is built, and those two steps
 * are individually thread-safe but not atomic together, so two threads issuing at once
 * could interleave and send one plane's token under the other plane's request. Poll()
 * delivers on its calling thread, which is the same thread for the same reason.
 *
 * Every completion is delivered exactly once, and never simply dropped. A request
 * still pending when it is cancelled, when the client is closed, or when the client
 * is destroyed completes right then with a failed result carrying
 * CanceledErrorMessage(). That guarantee is what a latent Blueprint node rests on:
 * a completion that never arrives is indistinguishable from a hang, and leaves an
 * in-flight flag set for the rest of the session.
 */
class CROWDYCPPBRIDGE_API FCrowdyCppClient
{
public:
	// Real client over Unreal's FHttpModule. Returns null if construction failed.
	static TSharedPtr<FCrowdyCppClient> Make(const FCrowdyCppClientConfig& Config);

#if WITH_DEV_AUTOMATION_TESTS
	// Test client: every request resolves to a fixed canned HTTP response with no
	// network I/O, exercising the real response-interpretation path. It starts
	// with a placeholder game bearer installed so a test that does not care about
	// tokens is not warned about the missing one.
	// The config is optional and matters only to a test that asserts which URL a request was built against.
	static TSharedPtr<FCrowdyCppClient> MakeForTest(const FString& CannedResponseBody, int32 HttpStatus,
		const FCrowdyCppClientConfig& Config = FCrowdyCppClientConfig());

	// What the last request would have carried, for a client from MakeForTest. Reports the resolved endpoint URL
	// and the Authorization header, which together are the only observable proof that an operation was issued
	// against the right origin under the right bearer. False when no request has been issued or this is a real client.
	bool GetLastTestRequest(FString& OutUrl, FString& OutAuthorizationHeader) const;

	// The body of the last request a client from MakeForTest sent. False when none has been sent or on a real client.
	bool GetLastTestRequestBody(FString& OutBody) const;

	// Make a client from MakeForTest record each request's hand-off to the transport, as the real transport does, so
	// its sdk and http samples fill. Off by default. No-op on a real client.
	void SetTestStampsHandOff(bool bStamp);

	// Script per-request (status, body) answers for a client from MakeForTest, consumed in order; requests past the
	// end of the script get the canned response the client was built with. Lets one test drive a sequence such as a
	// datacenter redirect followed by the retried call's answer. No-op on a real client.
	void SetTestResponseScript(TArray<TPair<int32, FString>> Responses);

	// Install a hook that runs while a test client's request is in flight, before its response is delivered. A test
	// uses it to act as a concurrent caller - for example moving this client's endpoint mid-request, the way a
	// parallel request's datacenter redirect would. No-op on a real client.
	void SetTestOnRequest(TFunction<void(const FString& Url)> Hook);
#endif

	// The API origin this client is currently issuing against, with the GraphQL path resolved onto it. It moves:
	// a WRONG_DATACENTER redirect and MoveToDatacenter both change it, so read it rather than assuming it is still
	// whatever the config named.
	FString GetApiEndpoint() const;

	~FCrowdyCppClient();

	// Install the bearer used for Game API calls (an app-scoped token, or a manage_apps token for authoring ops).
	void SetGameToken(const FString& Token);

	// Install the bearer used for identity API calls (a user session token).
	void SetManagementToken(const FString& Token);

	// Terminal dispose: closes the underlying transports, delivers every request still pending as canceled, and
	// clears both bearers. Every call issued afterwards fails immediately rather than reaching the network, and the
	// client cannot be reopened, so this belongs in an owner's teardown and nowhere else. Safe to call more than
	// once, and called by the destructor, so releasing the client is a complete teardown on its own.
	void Close();

	// Drain finished async API callbacks on the calling thread. Call once per
	// tick from the game thread so callbacks land where engine objects are safe.
	void Poll();

	// Complete one pending request now with a canceled result, and discard whatever the server eventually answers.
	// The underlying HTTP request is not recalled: what is cancelled is the delivery, so this is the right tool for
	// a caller that has stopped caring (a closed window, an abandoned flow) rather than a way to spare the server
	// work. Returns false for a request that has already completed, which is a no-op rather than an error.
	bool Cancel(FCrowdyCppRequestHandle Handle);

	// Cancel every request still pending, returning how many completions were delivered.
	int32 CancelAll();

	// How many requests have been issued and not yet completed.
	int32 NumPendingRequests() const;

	// The ErrorMessage every canceled completion carries, so a caller can tell a cancellation apart from a
	// transport failure without inspecting anything else.
	static const FString& CanceledErrorMessage();

	// Diagnostics since the last ResetStats: every completed request by operation name, and the transport's totals.
	// Game thread only. A test client's canned transport counts requests in flight but no bytes.
	static constexpr int32 OpLatencySamples = 256;
	void GetStats(TArray<FCrowdyCppOpStats>& OutOps, FCrowdyCppTransportStats& OutTransport) const;
	void ResetStats();

	// How many refused requests may wait out a retry backoff at once; past it a refusal goes straight to its caller.
	static constexpr int32 MaxParkedRetries = 256;

#if WITH_DEV_AUTOMATION_TESTS
	// Requests waiting out a retry backoff now, and when the soonest falls due in FPlatformTime seconds (0 for none).
	int32 NumTestWaitingRetries() const;
	double GetTestNextRetryDueSeconds() const;
#endif

	// Issue any generated operation by name. Domain selects the operation set the name is looked up in; the lookup
	// yields that operation's own single-operation GraphQL document, so the request carries no surface the server
	// is not being asked for. A name the domain does not define fails without a round trip. Variables is the full
	// GraphQL variables object. On success the raw `data` object is handed back for the caller to parse. OnDone runs
	// exactly once: from Poll() for a request that is sent, inline for one refused before it is.
	//
	// Queries refused by the platform are resent before OnDone.
	//
	// One origin serves every operation, so all that is left to choose is the bearer, and the two are not
	// interchangeable: the same call under the app-scoped bearer and under the session bearer answers about
	// different things, and picking wrong is a mistake only a live server can reveal. Plane names the one to use;
	// without it the operation's own exception applies, then the domain's plane. A domain whose operations do not
	// share one plane has no such fallback, so a call into one of those fails immediately rather than guessing.
	FCrowdyCppRequestHandle RunOp(ECrowdyCppApiDomain Domain, const FString& OperationName,
		const TSharedPtr<FJsonObject>& Variables, TFunction<void(FCrowdyCppJsonResult)> OnDone,
		TOptional<ECrowdyCppTokenPlane> Plane = TOptional<ECrowdyCppTokenPlane>());

	// RunOp for an answer too large to build a JSON tree from: Data stays null and Msgpack holds the `data` object,
	// encoded in one pass over CrowdyCPP's parse. The caller bounds what it reads from it.
	FCrowdyCppRequestHandle RunOpMsgpack(ECrowdyCppApiDomain Domain, const FString& OperationName,
		const TSharedPtr<FJsonObject>& Variables, TFunction<void(FCrowdyCppJsonResult)> OnDone,
		TOptional<ECrowdyCppTokenPlane> Plane = TOptional<ECrowdyCppTokenPlane>());

	// RunOp under Bearer for this one request, a retry of it included. The installed tokens and the subscription
	// socket stay as they are, so a call made for an account that has since signed out reconnects nothing.
	FCrowdyCppRequestHandle RunOpWithBearer(ECrowdyCppApiDomain Domain, const FString& OperationName,
		const TSharedPtr<FJsonObject>& Variables, const FString& Bearer, TFunction<void(FCrowdyCppJsonResult)> OnDone);

	// Sign-in and account identity. The five sign-in paths carry no bearer (they are how a caller obtains one) and
	// the three identity calls carry the session token. Each returns the identity SESSION token, from which an
	// app-scoped gameplay token must then be minted. Same OnDone contract as the calls above: exactly once, from
	// Poll().
	//
	// Sign in against the datacenter the app is served from, not wherever DNS happened to land: resolve the app
	// with ResolveAppEndpoints and move there first, or the session is written in one datacenter and every
	// subsequent call crosses a WAN to reach it.
	FCrowdyCppRequestHandle SignInWithPassword(const FString& Email, const FString& Password,
		TFunction<void(FCrowdyCppAuthResult)> OnDone);

	// Creates the account and signs in. Gamertag is omitted from the request when empty.
	FCrowdyCppRequestHandle RegisterWithPassword(const FString& Email, const FString& Password,
		const FString& Gamertag, TFunction<void(FCrowdyCppAuthResult)> OnDone);

	// Magic-link step 1. RedirectUri is omitted when empty, which asks the server for its default. The value is the
	// { sent } object; the one-time token itself arrives only in the email.
	FCrowdyCppRequestHandle RequestLoginLink(const FString& Email, const FString& RedirectUri,
		TFunction<void(FCrowdyCppJsonValueResult)> OnDone);

	// Magic-link step 2, completing the sign-in with the one-time token from the link.
	FCrowdyCppRequestHandle CompleteLoginLink(const FString& Token, TFunction<void(FCrowdyCppAuthResult)> OnDone);

	// Social step 1. The value is the { authorizeUrl, state } object: open the URL, and bind the callback listener to
	// the state, which is the CSRF material the provider round-trips.
	FCrowdyCppRequestHandle SocialLoginStart(const FString& Provider, const FString& RedirectUri,
		TFunction<void(FCrowdyCppJsonValueResult)> OnDone);

	// Social step 2, completing the sign-in with the code and state captured from the provider callback.
	FCrowdyCppRequestHandle SocialLoginComplete(const FString& Provider, const FString& Code, const FString& State,
		TFunction<void(FCrowdyCppAuthResult)> OnDone);

	// The federated sign-in providers the server currently has enabled. Public: no bearer.
	FCrowdyCppRequestHandle ListLoginProviders(TFunction<void(FCrowdyCppStringListResult)> OnDone);

	// The signed-in user's linked sign-in identities, as a JSON array. Carries the session token.
	//
	// The operation does not select the identity's userId, so a caller that surfaces one has to supply it from the
	// signed-in session rather than read it here. Both this call and LinkIdentity are scoped to the current user, so
	// that substitution is exact rather than a guess.
	FCrowdyCppRequestHandle ListMyIdentities(TFunction<void(FCrowdyCppJsonValueResult)> OnDone);

	// Attach an additional federated identity to the signed-in account, from a social callback's code and state. This
	// does not start a new session. The value is the linked identity object. Carries the session token.
	FCrowdyCppRequestHandle LinkIdentity(const FString& Provider, const FString& Code, const FString& State,
		TFunction<void(FCrowdyCppJsonValueResult)> OnDone);

	// Detach a federated identity. The server refuses to remove the account's last remaining sign-in method, which
	// arrives as a failure rather than as a false answer. Carries the session token.
	FCrowdyCppRequestHandle UnlinkIdentity(const FString& IdentityId, TFunction<void(FCrowdyCppBoolResult)> OnDone);

	// Store the signed-in player's acceptance of the legal documents and their age-of-majority attestation. Call it
	// only from the player's own explicit accept; the server refuses unless both are true. Carries the session token.
	FCrowdyCppRequestHandle RecordPlayerConsents(bool bAcceptLegal, bool bAttestAgeOfMajority,
		TFunction<void(FCrowdyCppBoolResult)> OnDone, const FString& AppId = FString());

	// The documents a player must accept: the platform's with an empty AppId, else that app's own. Public, so no bearer.
	FCrowdyCppRequestHandle ListLegalDocuments(const FString& AppId, TFunction<void(FCrowdyCppLegalDocumentsResult)> OnDone);

	// The documents a developer accepts before creating an organization or administering one. Listing them needs no
	// bearer; the other two carry the session token, and an account with no age is refused AGE_REQUIRED.
	FCrowdyCppRequestHandle ListDeveloperDocuments(TFunction<void(FCrowdyCppLegalDocumentsResult)> OnDone);
	FCrowdyCppRequestHandle HasDeveloperAcceptance(TFunction<void(FCrowdyCppBoolResult)> OnDone);
	FCrowdyCppRequestHandle RecordDeveloperConsents(TFunction<void(FCrowdyCppBoolResult)> OnDone);

	// Record the signed-in player's birth date (YYYY-MM) and country. Carries the session token.
	FCrowdyCppRequestHandle RecordPlayerAge(const FString& BirthDate, const FString& Country, bool bParentalConfirmation,
		TFunction<void(FCrowdyCppBoolResult)> OnDone);

	// Email a password-reset link, or resend the address confirmation. Public, so no bearer; the server answers the
	// same whether or not the address has an account.
	FCrowdyCppRequestHandle RequestPasswordReset(const FString& Email, TFunction<void(FCrowdyCppBoolResult)> OnDone);
	FCrowdyCppRequestHandle ResendConfirmationEmail(const FString& Email, TFunction<void(FCrowdyCppBoolResult)> OnDone);

	// Change the signed-in account's password, or add one to an account that has none. Carry the session token.
	FCrowdyCppRequestHandle ChangePassword(const FString& CurrentPassword, const FString& NewPassword,
		TFunction<void(FCrowdyCppBoolResult)> OnDone);
	FCrowdyCppRequestHandle SetInitialPassword(const FString& NewPassword, TFunction<void(FCrowdyCppBoolResult)> OnDone);

	// End the session the session token belongs to and every app token minted from it, or every session of the
	// account. Carry the session token, which is read when the call is issued.
	FCrowdyCppRequestHandle Logout(TFunction<void(FCrowdyCppBoolResult)> OnDone);
	FCrowdyCppRequestHandle LogoutAllDevices(TFunction<void(FCrowdyCppBoolResult)> OnDone);

	// Delete the signed-in player's own account: personal data is anonymized and every session ends. Carries the app
	// token.
	FCrowdyCppRequestHandle DeleteMyAccount(TFunction<void(FCrowdyCppBoolResult)> OnDone);

	// Rename the signed-in user. The value is the user object with the new gamertag and disambiguation. Carries the
	// session token, the only one the platform takes for it.
	FCrowdyCppRequestHandle UpdateGamertag(const FString& Gamertag, const FString& Disambiguation,
		TFunction<void(FCrowdyCppJsonValueResult)> OnDone);

	// Exchange the identity session token for an app-scoped gameplay token, under the session bearer. The returned
	// token is NOT installed on this client: an owner decides which plane it belongs to. The result also carries
	// the app's own datacenter endpoint and the shared DiscoveryUrl, which together are what let a client relocate.
	FCrowdyCppRequestHandle MintAppToken(int64 AppId, TFunction<void(FCrowdyCppAppTokenResult)> OnDone);

	// The organization's compute ceiling (orgComputeCeiling) under the session bearer. Needs view_compute_diagnostics
	// on the organization; a role without it is answered FORBIDDEN.
	FCrowdyCppRequestHandle FetchComputeCeiling(int64 OrgId, TFunction<void(FCrowdyCppComputeCeiling)> OnDone);

	// Delete up to MaxRemoveManagedPlayers managed players of an organization in one call, by external id, under the
	// session bearer. No ids, or more, is refused through OnDone before any request.
	static constexpr int32 MaxRemoveManagedPlayers = 100;
	FCrowdyCppRequestHandle RemoveManagedPlayers(int64 OrgId, const TArray<FString>& ExternalIds,
		TFunction<void(FCrowdyCppManagedPlayersRemoved)> OnDone);

	// Fetch a Mod Script's module (execModClientArtifact) under the game bearer. Every platform refusal is NOT_FOUND;
	// too many fetches are RATE_LIMITED.
	FCrowdyCppRequestHandle FetchModClientArtifact(int64 AppId, const FString& ModId, TFunction<void(FCrowdyCppModClientArtifact)> OnDone);

	// The models the Studio agent may use in AppId (GET /v1/model/models on the API origin) under the game bearer,
	// which must be AppId's app token, read by CrowdyCPP. Same OnDone contract as RunOp. The answer is read as
	// untrusted: an oversized or malformed body fails, and at most MaxStudioModels models are kept.
	static constexpr int32 MaxStudioModels = 256;
	FCrowdyCppRequestHandle FetchStudioModels(int64 AppId, TFunction<void(FCrowdyCppStudioModelsResult)> OnDone);

	// Rotate the current app-scoped token for a fresh one before it expires. It carries the GAME bearer rather than
	// the session one, because the token being rotated is what authorizes its own rotation. The replacement is not
	// installed here either, for the same reason as the mint.
	FCrowdyCppRequestHandle RefreshAppToken(TFunction<void(FCrowdyCppAppTokenResult)> OnDone);

	// The same rotation, naming the replication server this client is already connected to so the Game API can
	// authorize the replacement token there and the connection can keep its socket. Read AuthorizedServerIp4 on the
	// result to tell an authorized keep from an answer that still requires a re-assign; the two are not the same and
	// only the first lets a caller stay put. Requires ck-api v1.83.7, which is why the no-server form above stays.
	FCrowdyCppRequestHandle RefreshAppToken(const FString& CurrentServerIp4, int32 CurrentServerClientPort,
		TFunction<void(FCrowdyCppAppTokenResult)> OnDone);

	/**
	 * appDiscovery: where the named apps are served. Carries no bearer, because a client knows its app id (a
	 * build-time constant) long before it holds any credential, and that is the whole point of the call.
	 *
	 * Issue it against the SHARED origin. That name is a multivalue record over every datacenter's balancer, so a
	 * cold client's first request lands wherever DNS pointed it, and roughly half the time that is not the
	 * datacenter hosting the app; authenticating there writes the session in the wrong place. Resolving first and
	 * moving before signing in is what avoids that.
	 *
	 * One call resolves many apps, so a launcher offering several games pays one round trip rather than N. Same
	 * OnDone contract as every other call here (exactly once, from Poll()).
	 */
	FCrowdyCppRequestHandle ResolveAppEndpoints(const TArray<FString>& AppIDs,
		TFunction<void(FCrowdyCppAppDiscoveryResult)> OnDone);

	/**
	 * Point every transport at another datacenter: the GraphQL endpoint, the subscription socket, and the UDP
	 * assignment together. Returns whether the move happened.
	 *
	 * False means nothing changed, which is not necessarily a failure: the endpoint may already be current, empty,
	 * or outside this client's estate. That last one is a deliberate bound rather than a bug. A move target arrives
	 * from a server, and one compromised instance must not be able to walk a whole fleet onto an origin it chose,
	 * so a target whose host does not share the current one's site is refused.
	 *
	 * Moving them together is the point. An HTTP client that follows a redirect while its socket stays behind is
	 * querying one datacenter and playing in another, which does not fail; it just makes every write cross a WAN.
	 */
	bool MoveToDatacenter(const FString& ApiUrl, const FString& WsUrl = FString());

	/**
	 * Supply the answer re-discovery should give when the client next needs one, normally the result of a
	 * ResolveAppEndpoints against the shared origin.
	 *
	 * It is a cached answer rather than a live lookup because CrowdyCPP asks for one synchronously, from whichever
	 * thread noticed the endpoint was dead, and must not be blocked there. This bridge installs no blocking
	 * transport, so CrowdyCPP's own bootstrap re-discovery would find nothing to call and quietly answer "no idea";
	 * keeping a warm answer here is what makes the client actually mobile.
	 *
	 * Refreshing it costs one query and the answer changes only when an operator moves the app, so resolving at
	 * connect time and after each move is enough. Passing empty strings clears it.
	 */
	void SetRediscoveredEndpoint(const FString& ApiUrl, const FString& WsUrl);

	/**
	 * Watch the realtime control stream: SERVER_DRAINING and the terminal codes. Requires an app-scoped bearer, or
	 * the server answers APP_ID_REQUIRED, because game tokens are app-agnostic and one socket is shared across apps.
	 *
	 * Draining is handled here before OnEvent sees it: the client re-discovers and moves immediately, while the
	 * instance still works. OnEvent still receives every event so an owner can log or surface them. Keep the
	 * returned handle alive; unsubscribing ends the watch.
	 */
	FCrowdyCppSubscriptionHandle WatchRealtimeControl(
		TFunction<void(FCrowdyCppRealtimeControlEvent)> OnEvent);

	/**
	 * Open a GraphQL subscription against the Game API over a WebSocket, carrying the game bearer. Variables may be
	 * null for a document that takes none, and OperationName may be empty for a single-operation document.
	 *
	 * One socket is shared by every subscription: the first one opens it, the last one to end closes it, and a
	 * connection that drops is re-established with the open subscriptions replayed. Callbacks are delivered from
	 * Poll(), like every other completion here, so they land on the game thread.
	 *
	 * Returns an invalid handle when the client is unusable, in which case OnError has already run.
	 */
	FCrowdyCppSubscriptionHandle Subscribe(const FString& Document, const TSharedPtr<FJsonObject>& Variables,
		const FString& OperationName, FCrowdyCppSubscriptionCallbacks Callbacks);

	// Open a subscription on a generated operation, named rather than spelled out. The operation set is the
	// authority on the document, exactly as it is for RunOp, so no subscription query text is written by hand and
	// none can drift from the schema. A name the domain does not define fails immediately through OnError.
	FCrowdyCppSubscriptionHandle SubscribeOperation(ECrowdyCppApiDomain Domain, const FString& OperationName,
		const TSharedPtr<FJsonObject>& Variables, FCrowdyCppSubscriptionCallbacks Callbacks);

	// End one subscription. The server is told when the socket is up, and no further callback runs for it. Returns
	// false for a handle that refers to nothing, which is a no-op rather than an error.
	bool Unsubscribe(FCrowdyCppSubscriptionHandle Handle);

	// End every live subscription, returning how many were ended. Callbacks are suppressed, as for Unsubscribe.
	int32 UnsubscribeAll();

	// How many subscriptions are open. A subscription the server has ended is no longer counted.
	int32 NumActiveSubscriptions() const;

	/**
	 * Open a ck-exec connection to AppId's hubs. It dials on the first call or Connect().
	 *
	 * ResolveAppToken runs on the game thread before every dial, reconnects included, and must return the player's
	 * app-scoped token for AppId; the dial installs that token and issues execConnect in one step, so no other plane's
	 * bearer can ride it. Returns null when the client is closed or this build has no WebSocket support. Closing the
	 * client closes every connection it made.
	 */
	TSharedPtr<FCrowdyNativeExecConnection> CreateExecConnection(int64 AppId, const FCrowdyNativeExecOptions& Options,
		TFunction<FString()> ResolveAppToken);

	/**
	 * The platform's Game Kit over Connection, one this client made, so the kit's calls share its socket and the gateway's
	 * limit. Returns null when the client or the connection is closed. The kit never closes the connection; make a new
	 * kit when the connection is replaced. Closing the client closes every kit it made.
	 */
	TSharedPtr<FCrowdyNativeKit> CreateGameKit(int64 AppId, const FCrowdyNativeExecConnection& Connection, int64 PlayerId);

#if WITH_DEV_AUTOMATION_TESTS
	// Test-only WebSocket driving, for a client from MakeForTest: it has no socket, and these play the server by
	// hand instead. That is what makes the graphql-transport-ws handshake testable headlessly, since it is a
	// conversation rather than a single round trip. Each is a no-op on a real client.
	TArray<FString> TakeTestWebSocketSentFrames();
	void TestWebSocketOpen();
	void TestWebSocketReceiveText(const FString& Text);
	void TestWebSocketCloseFromServer(int32 Code, bool bClean);
	bool WasTestWebSocketClosedByClient() const;

	// How many connections have been opened. More than one means the subscription client reconnected, which is the
	// observable a test needs to prove that traffic on the other API plane leaves the socket alone.
	int32 NumTestWebSocketConnections() const;

	// The same, for the ck-exec gateway a client from MakeForTest stands in for.
	void TestExecOpen();
	void TestExecReceiveBinary(const TArray<uint8>& Bytes);
	void TestExecCloseFromServer(int32 Code, bool bClean, const FString& Reason = FString());
	TArray<TArray<uint8>> TakeTestExecSentFrames();
	int32 NumTestExecConnections() const;
	bool GetTestExecConnectRequest(FString& OutUrl, FString& OutSubprotocol) const;
#endif

private:
	FCrowdyCppClient();
	FCrowdyCppClient(const FCrowdyCppClient&) = delete;
	FCrowdyCppClient& operator=(const FCrowdyCppClient&) = delete;

	FCrowdyCppRequestHandle RunOpAs(ECrowdyCppApiDomain Domain, const FString& OperationName,
		const TSharedPtr<FJsonObject>& Variables, TFunction<void(FCrowdyCppJsonResult)> OnDone,
		TOptional<ECrowdyCppTokenPlane> Plane, bool bMsgpack, TOptional<FString> Bearer = TOptional<FString>());

	struct FImpl;
	TUniquePtr<FImpl> Impl;
};
