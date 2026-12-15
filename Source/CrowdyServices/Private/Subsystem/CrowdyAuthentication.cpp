#include "Subsystem/CrowdyAuthentication.h"
#include "CrowdyServicesLog.h"
#include "CrowdyCppClient.h"
#include "Subsystem/CrowdyAuthPayloads.h"
#include "Subsystem/CrowdyAuthSessionSwitch.h"
#include "Subsystem/Data/CrowdyAuthSaveGame.h"
#include "Auth/FCrowdyLoopbackAuthServer.h"
#include "Security/FCrowdySecretFile.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/EngineTypes.h"
#include "Network/CrowdyCpp/CrowdyCppClientSubsystem.h"
#include "Network/CrowdyCpp/CrowdyCppReplicationSubsystem.h"
#include "Subsystem/CrowdyActorOwners.h"
#include "Subsystem/CrowdyGameSession.h"
#include "Subsystem/CrowdyTeams.h"
#include "CrowdyServiceApiSupport.h"
#include "Utils/CrowdySDKDeveloperSettings.h"

using namespace CrowdyAuthPayloads;

// Legacy plaintext SaveGame slot base name, from before sessions were DPAPI-encrypted. Kept only so
// a returning user is migrated to the encrypted vault once (read it, then scrub it); nothing writes
// to this slot anymore.
static const FString LegacyAuthSlotBase = TEXT("CrowdyAuth");
static const int32   AuthUserIndex      = 0;

// How long the loopback listener waits for the user to click the magic link before giving up.
static constexpr double MagicLinkTimeoutSeconds = 180.0;

// OAuth consent (pick an account, review scopes) can take longer than clicking an email link.
static constexpr double SocialSignInTimeoutSeconds = 300.0;

// How soon a rotation that could not be made (or that failed) is attempted again, and how many such attempts are
// spent before the token is left to expire and recovered reactively instead.
static constexpr double RotationRetrySeconds = 30.0;
static constexpr int32  MaxRotationRetries   = 5;

// Consecutive server-reported refusals of a rotation that named the current replication server, past which the
// server stops being named. Two rather than one, because the two reasons a refusal happens look identical in the
// answer and only repetition tells them apart: a lapsed app token is refused once and is then cured by the
// re-mint that follows, so the next rotation names the server again and succeeds, while a Game API that does not
// know the argument refuses every attempt for as long as the client runs.
static constexpr int32  MaxServerNamedRefusals = 2;

// Any gate status but ACTIVE pauses the app, GRACE included. An answer with no gate lifts only a pause an earlier
// answer set (OwnPauseReason), never one raised elsewhere.
static void ApplyRuntimeGate(UCrowdyGameSession* Session, const FCrowdyCppAppTokenResult& Result, FString& OwnPauseReason)
{
	if (!Session)
	{
		return;
	}
	if (Result.RuntimeGateStatus.IsEmpty())
	{
		if (Session->GetAppPausedReason().Equals(OwnPauseReason, ESearchCase::CaseSensitive))
		{
			Session->SetAppPaused(false, FString());
		}
		OwnPauseReason.Reset();
		return;
	}
	if (Result.RuntimeGateStatus.Equals(TEXT("ACTIVE"), ESearchCase::CaseSensitive))
	{
		Session->SetAppPaused(false, FString());
		OwnPauseReason.Reset();
		return;
	}
	OwnPauseReason = Result.RuntimeGateReason.IsEmpty() ? Result.RuntimeGateStatus.ToLower() : Result.RuntimeGateReason;
	Session->SetAppPaused(true, OwnPauseReason);
}

static const TCHAR* const HeldFlowSupersededMessage =
	TEXT("A newer sign-in replaced the one waiting for the player's answer.");

static const TCHAR* const AgeLockSection = TEXT("CrowdySDK.Device");

static const TCHAR* const SignedOutMessage = TEXT("Signed out before sign-in finished.");
static const TCHAR* const SignInCancelledMessage = TEXT("Sign-in cancelled.");

void UCrowdyAuthentication::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	// Marks this subsystem's usable lifetime. Every completion handed to the shared API client holds it weakly, so a
	// request still in flight at teardown lands on nothing instead of on a subsystem whose state has been cleared.
	LiveSessionToken = MakeShared<uint8>(0);
}

void UCrowdyAuthentication::Deinitialize()
{
	// Released before anything else is torn down. The client belongs to a different game-instance subsystem with its
	// own ticker, and the order the two are deinitialized in is not guaranteed, so a completion can still arrive
	// after this point: it must not re-arm the refresh timer this call is about to cancel, and it must not broadcast
	// a sign-in result during shutdown.
	LiveSessionToken.Reset();

	CancelProactiveRefresh();

	// Dropped without an answer: nothing may broadcast during shutdown.
	HeldConsentFlow.Reset();

	// Tear down the loopback listener (unbinds its route, cancels timers) on the game thread.
	LoopbackServer.Reset();

	Super::Deinitialize();
}

void UCrowdyAuthentication::InjectDependencies(UCrowdyGameSession* InGameSession)
{
	GameSession = InGameSession;
}

UCrowdyCppClientSubsystem* UCrowdyAuthentication::GetCppClientHost()
{
	// Resolved from the game instance rather than from a world, because sign-in can run before any world exists.
	UGameInstance* GameInstance = GetGameInstance();
	return GameInstance ? GameInstance->GetSubsystem<UCrowdyCppClientSubsystem>() : nullptr;
}

void UCrowdyAuthentication::PublishTokensToCppClient()
{
	if (UCrowdyCppClientSubsystem* Host = GetCppClientHost())
	{
		Host->SetManagementToken(GameSession ? GameSession->GetSessionToken() : FString());
		Host->SetGameToken(GameSession ? GameSession->GetGameToken() : FString());
	}
}

#if WITH_DEV_AUTOMATION_TESTS
void UCrowdyAuthentication::InitializeForTest(const TSharedPtr<FCrowdyCppClient>& Client,
	UCrowdyGameSession* InGameSession)
{
	LiveSessionToken = MakeShared<uint8>(0);
	ClientForTest = Client;
	GameSession = InGameSession;
}
#endif

FCrowdyCppClient* UCrowdyAuthentication::ResolveAuthClient()
{
#if WITH_DEV_AUTOMATION_TESTS
	if (const TSharedPtr<FCrowdyCppClient> Override = ClientForTest.Pin())
	{
		return Override.Get();
	}
#endif

	UCrowdyCppClientSubsystem* Host = GetCppClientHost();
	if (!Host)
	{
		UE_LOG(LogCrowdyServices, Warning,
			TEXT("[CrowdyAuth] No API client host on this game instance; the call cannot proceed."));
		return nullptr;
	}

	PublishTokensToCppClient();

	// The configuration comes from the developer settings rather than from the per-app URL a mint returns, which is
	// what every other caller asks for. Asking for a different one would rebuild the shared client and cancel
	// whatever else was in flight on it, so agreeing on one source keeps the client built exactly once. A datacenter
	// the client moves to on its own is not a different configuration, so a redirect does not rebuild it either.
	FCrowdyCppClient* Client = Host->GetClient(CrowdyServiceApi::ResolveClientConfig());
	if (!Client)
	{
		UE_LOG(LogCrowdyServices, Warning,
			TEXT("[CrowdyAuth] Could not construct the API client; the call cannot proceed."));
		return nullptr;
	}

	return Client;
}

void UCrowdyAuthentication::WithAppEndpointResolved(TFunction<void(FCrowdyCppClient&)> Continue, EAuthFlow Flow,
	FOnAuthError OnError, TFunction<void()> OnUnavailable)
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		if (OnUnavailable)
		{
			OnUnavailable();
		}
		FailFlow(TEXT("Authentication client unavailable."), Flow, OnError);
		return;
	}

	const UCrowdySDKDeveloperSettings* Settings = GetDefault<UCrowdySDKDeveloperSettings>();
	const int64 AppID = Settings ? Settings->AppID : 0;
	if (bAppEndpointResolved || AppID <= 0)
	{
		Continue(*Client);
		return;
	}

	// Discovery has to be asked of the SHARED origin specifically, not of whatever endpoint is configured. The
	// configured game URL is the previous answer to this very question: it was written by an earlier app sync, so it
	// can be stale, and it can name a different environment than the backend now selected. Asking it where the app
	// lives is asking the thing whose correctness is in doubt.
	//
	// Usually the same URL, in which case the host hands back the client it already had and nothing is rebuilt. When
	// they differ this rebuilds once here and once more after the answer is adopted, which is affordable because it
	// happens at the start of a sign-in, before anything else is in flight.
	const FString DiscoveryUrl = Settings ? Settings->GetDiscoveryUrl() : FString();
	if (!DiscoveryUrl.IsEmpty())
	{
		if (UCrowdyCppClientSubsystem* Host = GetCppClientHost())
		{
			FCrowdyCppClientConfig DiscoveryConfig;
			DiscoveryConfig.ApiUrl = DiscoveryUrl;
			DiscoveryConfig.DiscoveryUrl = DiscoveryUrl;
			if (FCrowdyCppClient* OnSharedOrigin = Host->GetClient(DiscoveryConfig))
			{
				Client = OnSharedOrigin;
			}
		}
	}

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	Client->ResolveAppEndpoints({LexToString(AppID)}, GuardSession<FCrowdyCppAppDiscoveryResult>(
		[WeakThis, Continue, Flow, OnError, OnUnavailable](FCrowdyCppAppDiscoveryResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self)
			{
				return;
			}

			// Marked resolved even on failure. Retrying discovery before every sign-in attempt would turn one bad
			// lookup into a permanent extra round trip on a path a redirect already recovers.
			Self->bAppEndpointResolved = true;

			if (Result.bOk && Result.Endpoints.Num() > 0 && Result.Endpoints[0].IsPlaced())
			{
				const FCrowdyCppAppEndpoint& Endpoint = Result.Endpoints[0];
				if (UCrowdySDKDeveloperSettings* Mutable = GetMutableDefault<UCrowdySDKDeveloperSettings>())
				{
					// Written to the settings rather than held here, because that is what every caller reads to
					// build its client. Not persisted to config: this is where the app lives right now, and
					// baking it into a shipped ini would outlive the next time an operator moves it.
					Mutable->GameApiHttpUrl = EnsureGameApiGraphqlPath(Endpoint.GameApiUrl);
					if (!Endpoint.GameApiWsUrl.IsEmpty())
					{
						Mutable->GameApiWsUrl = Endpoint.GameApiWsUrl;
					}
				}

				UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
					TEXT("[CrowdyAuth] App %s is served from datacenter '%s' at %s; signing in there."),
					*Endpoint.AppID, *Endpoint.DatacenterCode, *Endpoint.GameApiUrl);
			}
			else if (!Result.bOk)
			{
				// Not a failure of the sign-in. The server redirects a misplaced request, so the worst case is the
				// slow path rather than a broken one, and saying so is worth more than refusing.
				UE_LOG(LogCrowdyServices, Warning,
					TEXT("[CrowdyAuth] Could not resolve where this app is served (%s); signing in against the shared origin and relying on a redirect."),
					*Result.ErrorMessage);
			}

			// Re-resolved rather than reused: adopting the endpoint above changes what the client should be, and
			// the host rebuilds it on the next ask. The old pointer would still be aimed at the shared origin.
			if (FCrowdyCppClient* Moved = Self->ResolveAuthClient())
			{
				// Give re-discovery a warm answer while the placement is known. It is read synchronously from
				// whichever thread first notices the endpoint has died, so it cannot be looked up on demand.
				if (const UCrowdySDKDeveloperSettings* Current = GetDefault<UCrowdySDKDeveloperSettings>())
				{
					Moved->SetRediscoveredEndpoint(Current->GetGameApiHttpUrl(), Current->GetGameApiWsUrl());
				}
				Continue(*Moved);
			}
			else
			{
				if (OnUnavailable)
				{
					OnUnavailable();
				}
				Self->FailFlow(TEXT("Authentication client unavailable."), Flow, OnError);
			}
		}));
}

// Each method issues its call on the API client and, on success, hands the SESSION
// token to the one shared mint pipeline (BeginMintPipeline).

void UCrowdyAuthentication::Login(const FString& Email, const FString& Password,
                                  FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	++PendingSignIns;
	FailHeldConsentFlow(HeldFlowSupersededMessage);

	// This subsystem and the client host share the game instance's lifetime, so a completion cannot arrive after
	// the subsystem is gone; the weak check covers only teardown ordering within that shutdown.
	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	WithAppEndpointResolved([WeakThis, Generation, Email, Password, OnSuccess, OnError](FCrowdyCppClient& Client)
	{
		UCrowdyAuthentication* Issuer = WeakThis.Get();
		if (!Issuer) return;
		Client.SignInWithPassword(Email, Password, Issuer->GuardSession<FCrowdyCppAuthResult>(
			[WeakThis, Generation, OnSuccess, OnError](FCrowdyCppAuthResult Result)
			{
				UCrowdyAuthentication* Self = WeakThis.Get();
				if (!Self) return;
				if (Self->AbandonStaleSignIn(Generation, OnError)) return;
				if (Result.bOk)
				{
					Self->BeginMintPipeline(Result.SessionToken, Result.SessionGameTokenID, Result.UserID,
						EAuthFlow::Login, OnSuccess, OnError);
				}
				else
				{
					Self->NoteAccessRefused(Result.ErrorCode, Result.ErrorMessage, Result.BlockedUntil);
					Self->FailFlow(Result.ErrorMessage, EAuthFlow::Login, OnError);
				}
			}));
	}, EAuthFlow::Login, OnError);
}

void UCrowdyAuthentication::Register(const FString& Email, const FString& Password,
                                     FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	++PendingSignIns;
	FailHeldConsentFlow(HeldFlowSupersededMessage);

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	WithAppEndpointResolved([WeakThis, Generation, Email, Password, OnSuccess, OnError](FCrowdyCppClient& Client)
	{
		UCrowdyAuthentication* Issuer = WeakThis.Get();
		if (!Issuer) return;
		// No gamertag is sent; the server assigns a default.
		Client.RegisterWithPassword(Email, Password, FString(), Issuer->GuardSession<FCrowdyCppAuthResult>(
			[WeakThis, Generation, OnSuccess, OnError](FCrowdyCppAuthResult Result)
			{
				UCrowdyAuthentication* Self = WeakThis.Get();
				if (!Self) return;
				if (Self->AbandonStaleSignIn(Generation, OnError)) return;
				if (Result.bOk)
				{
					Self->BeginMintPipeline(Result.SessionToken, Result.SessionGameTokenID, Result.UserID,
						EAuthFlow::Register, OnSuccess, OnError);
				}
				else
				{
					Self->NoteAccessRefused(Result.ErrorCode, Result.ErrorMessage, Result.BlockedUntil);
					Self->FailFlow(Result.ErrorMessage, EAuthFlow::Register, OnError);
				}
			}));
	}, EAuthFlow::Register, OnError);
}

void UCrowdyAuthentication::RequestLoginLink(const FString& Email, const FString& RedirectUri,
                                             FOnLoginLinkSent OnLinkSent, FOnAuthError OnError)
{
	// Resolved first like the sign-ins, because the one-time token this issues is stored where it was issued: send
	// the link from one datacenter and redeem it against another and the redemption finds nothing.
	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	WithAppEndpointResolved([WeakThis, Email, RedirectUri, OnLinkSent, OnError](FCrowdyCppClient& Client)
	{
		UCrowdyAuthentication* Issuer = WeakThis.Get();
		if (!Issuer) return;
		Client.RequestLoginLink(Email, RedirectUri, Issuer->GuardSession<FCrowdyCppJsonValueResult>(
			[OnLinkSent, OnError](FCrowdyCppJsonValueResult Result)
			{
				bool bSent = false;
				if (Result.bOk && ReadLoginLinkPayload(Result.Value, bSent))
				{
					OnLinkSent.ExecuteIfBound(bSent);
				}
				else
				{
					OnError.ExecuteIfBound(Result.bOk ? TEXT("Malformed requestLoginLink response") : Result.ErrorMessage);
				}
			}));
	}, EAuthFlow::LinkRequest, OnError);
}

void UCrowdyAuthentication::CompleteLoginLink(const FString& Token, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	++PendingSignIns;
	FinishLoginLink(Token, OnSuccess, OnError);
}

void UCrowdyAuthentication::FinishLoginLink(const FString& Token, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	FailHeldConsentFlow(HeldFlowSupersededMessage);

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	WithAppEndpointResolved([WeakThis, Generation, Token, OnSuccess, OnError](FCrowdyCppClient& Client)
	{
		UCrowdyAuthentication* Issuer = WeakThis.Get();
		if (!Issuer) return;
		Client.CompleteLoginLink(Token, Issuer->GuardSession<FCrowdyCppAuthResult>(
			[WeakThis, Generation, OnSuccess, OnError](FCrowdyCppAuthResult Result)
			{
				UCrowdyAuthentication* Self = WeakThis.Get();
				if (!Self) return;
				if (Self->AbandonStaleSignIn(Generation, OnError)) return;
				if (Result.bOk)
				{
					Self->BeginMintPipeline(Result.SessionToken, Result.SessionGameTokenID, Result.UserID,
						EAuthFlow::MagicLink, OnSuccess, OnError);
				}
				else
				{
					Self->NoteAccessRefused(Result.ErrorCode, Result.ErrorMessage, Result.BlockedUntil);
					Self->FailFlow(Result.ErrorMessage, EAuthFlow::MagicLink, OnError);
				}
			}));
	}, EAuthFlow::MagicLink, OnError);
}

void UCrowdyAuthentication::BeginMagicLinkSignIn(const FString& Email, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	++PendingSignIns;
	if (Email.IsEmpty())
	{
		FailFlow(TEXT("Email is required"), EAuthFlow::MagicLink, OnError);
		return;
	}

	// Reject a re-entrant call while a magic-link flow is already armed. Otherwise re-Start()ing the
	// listener would strand the first flow's pending completion and could mis-route its OnSuccess/OnError
	// to the second attempt's listener.
	if (IsInteractiveSignInBusy())
	{
		FailFlow(TEXT("A sign-in is already in progress"), EAuthFlow::MagicLink, OnError);
		return;
	}

	FailHeldConsentFlow(HeldFlowSupersededMessage);

	if (!LoopbackServer.IsValid())
	{
		LoopbackServer = MakePimpl<FCrowdyLoopbackAuthServer>();
	}

	// On the loopback callback (game thread, from the HttpServer ticker) feed the captured token
	// into the shared completion path. FinishLoginLink runs the MagicLink flow -> mint -> OnLogin.
	FOnLoopbackToken OnTokenCaptured;
	OnTokenCaptured.BindLambda([this, OnSuccess, OnError](const FString& Token)
	{
		FinishLoginLink(Token, OnSuccess, OnError);
	});

	FOnLoopbackError OnListenerError;
	OnListenerError.BindLambda([this, OnError](const FString& Message)
	{
		FailFlow(Message, EAuthFlow::MagicLink, OnError);
	});

	// The server does not round-trip a state on this flow, so the listener binds a random path in its place.
	const FString RedirectUri = LoopbackServer->Start(FString(), MagicLinkTimeoutSeconds,
		OnTokenCaptured, OnListenerError);
	if (RedirectUri.IsEmpty())
	{
		// Start already reported the failure via OnListenerError.
		return;
	}

	// Inline the requestLoginLink dispatch rather than calling the public RequestLoginLink, whose
	// dynamic delegate cannot take a lambda and so cannot tear the listener down on a failure.
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		// The listener was armed a moment ago and nothing will ever call back into it, so drop it here.
		LoopbackServer->Stop();
		FailFlow(TEXT("Authentication client unavailable."), EAuthFlow::MagicLink, OnError);
		return;
	}

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	Client->RequestLoginLink(Email, RedirectUri, GuardSession<FCrowdyCppJsonValueResult>(
		[WeakThis, Generation, OnError](FCrowdyCppJsonValueResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self) return;
			// A cancel already answered this flow, and a sign-out stopped its listener.
			if (Generation != Self->SignInGeneration) return;

			bool bSent = false;
			if (!Result.bOk || !ReadLoginLinkPayload(Result.Value, bSent))
			{
				if (Self->LoopbackServer.IsValid()) { Self->LoopbackServer->Stop(); }
				Self->FailFlow(
					Result.bOk ? TEXT("Malformed requestLoginLink response") : Result.ErrorMessage,
					EAuthFlow::MagicLink, OnError);
				return;
			}

			// The email is on its way. The armed listener captures the link's redirect and OnSuccess
			// fires later from CompleteLoginLink's mint; nothing to do here but wait.
			UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
				TEXT("[CrowdyAuth] Magic-link email requested; awaiting loopback callback."));
		}));
}

void UCrowdyAuthentication::GetAvailableLoginProviders(FOnLoginProvidersReceived OnResult, FOnAuthError OnError)
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}

	Client->ListLoginProviders(GuardSession<FCrowdyCppStringListResult>(
		[OnResult, OnError](FCrowdyCppStringListResult Result)
		{
			if (Result.bOk)
			{
				OnResult.ExecuteIfBound(Result.Values);
			}
			else
			{
				OnError.ExecuteIfBound(Result.ErrorMessage);
			}
		}));
}

void UCrowdyAuthentication::BeginSocialSignIn(const FString& Provider, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	++PendingSignIns;
	if (Provider.IsEmpty())
	{
		FailFlow(TEXT("A provider is required"), EAuthFlow::Social, OnError);
		return;
	}
	if (IsInteractiveSignInBusy())
	{
		FailFlow(TEXT("A sign-in is already in progress"), EAuthFlow::Social, OnError);
		return;
	}

	FailHeldConsentFlow(HeldFlowSupersededMessage);

	if (!LoopbackServer.IsValid())
	{
		LoopbackServer = MakePimpl<FCrowdyLoopbackAuthServer>();
	}

	// socialLoginStart needs the redirectUri now, but the CSRF state to arm the listener with only
	// arrives in its response, so reserve the sticky loopback URI first and arm the route later.
	const FString RedirectUri = LoopbackServer->ReserveRedirectUri();
	if (RedirectUri.IsEmpty())
	{
		FailFlow(TEXT("Could not open a local sign-in port."), EAuthFlow::Social, OnError);
		return;
	}

	// Cover the reserve -> arm window; once armed, LoopbackServer->IsActive() takes over the guard.
	bLoopbackFlowPending = true;

	// Resolved before starting, for the same reason as the magic link: the CSRF state the provider round-trips is
	// held where socialLoginStart ran, so completing against a different datacenter would find no such state.
	//
	// The reserved port is live from here on, so every path out of the resolve has to clear the pending flag or the
	// next sign-in is refused as "already in progress" for the rest of the session.
	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	WithAppEndpointResolved([WeakThis, Generation, Provider, RedirectUri, OnSuccess, OnError](FCrowdyCppClient& Client)
	{
		UCrowdyAuthentication* Issuer = WeakThis.Get();
		if (!Issuer)
		{
			return;
		}
		Client.SocialLoginStart(Provider, RedirectUri, Issuer->GuardSession<FCrowdyCppJsonValueResult>(
			[WeakThis, Generation, Provider, OnSuccess, OnError](FCrowdyCppJsonValueResult Result)
			{
				UCrowdyAuthentication* Self = WeakThis.Get();
				if (!Self) return;
				if (Self->AbandonStaleSignIn(Generation, OnError)) return;

				FString AuthorizeUrl;
				FString State;
				if (!Result.bOk || !ReadSocialStartPayload(Result.Value, AuthorizeUrl, State))
				{
					Self->bLoopbackFlowPending = false;
					Self->FailFlow(
						Result.bOk ? TEXT("Malformed socialLoginStart response") : Result.ErrorMessage,
						EAuthFlow::Social, OnError);
					return;
				}
				Self->OnSocialLoginStarted(Provider, AuthorizeUrl, State, OnSuccess, OnError);
			}));
	}, EAuthFlow::Social, OnError,
	[WeakThis]()
	{
		if (UCrowdyAuthentication* Self = WeakThis.Get())
		{
			Self->bLoopbackFlowPending = false;
		}
	});
}

void UCrowdyAuthentication::OnSocialLoginStarted(const FString& Provider, const FString& AuthorizeUrl,
                                                 const FString& State, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	// Two things must hold before a listener is armed at all. The state is the CSRF material the provider round-trips
	// and the listener treats an empty expected state as "accept any callback", so arming without one would let any
	// other process on the machine post an authorization code of its choosing. And the authorize URL is handed to the
	// platform's URL opener, which on some platforms is the shell, so it has to actually be a web address.
	if (State.IsEmpty() || !IsBrowserNavigableUrl(AuthorizeUrl))
	{
		bLoopbackFlowPending = false;
		FailFlow(TEXT("The sign-in provider returned an unusable authorization request."), EAuthFlow::Social, OnError);
		return;
	}

	// Arm the listener bound to the server-issued state (CSRF). On the captured code, complete
	// the social sign-in; on listener error/timeout, fail the flow.
	FOnLoopbackToken OnCodeCaptured;
	OnCodeCaptured.BindLambda([this, Provider, State, OnSuccess, OnError](const FString& Code)
	{
		CompleteSocialLogin(Provider, Code, State, OnSuccess, OnError);
	});

	FOnLoopbackError OnListenerError;
	OnListenerError.BindLambda([this, OnError](const FString& Message)
	{
		FailFlow(Message, EAuthFlow::Social, OnError);
	});

	// Cleared before Start, because Start reports a failure synchronously and a handler that reacts by retrying the
	// sign-in would otherwise be refused for a flow that has already ended.
	bLoopbackFlowPending = false;

	if (!LoopbackServer.IsValid())
	{
		// Nothing to arm and nothing to report it, so say so here rather than ending the flow in silence.
		FailFlow(TEXT("The local sign-in listener is unavailable."), EAuthFlow::Social, OnError);
		return;
	}

	const FString ArmedUri = LoopbackServer->Start(State, SocialSignInTimeoutSeconds, OnCodeCaptured, OnListenerError);
	if (ArmedUri.IsEmpty())
	{
		return; // Start already reported the failure via OnListenerError.
	}

	// Open the provider's consent page; its redirect lands on the armed listener.
	FPlatformProcess::LaunchURL(*AuthorizeUrl, nullptr, nullptr);

	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
		TEXT("[CrowdyAuth] Social sign-in: opened provider consent; awaiting loopback callback."));
}

void UCrowdyAuthentication::CompleteSocialLogin(const FString& Provider, const FString& Code, const FString& State,
                                                FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	WithAppEndpointResolved([WeakThis, Generation, Provider, Code, State, OnSuccess, OnError](FCrowdyCppClient& Client)
	{
		UCrowdyAuthentication* Issuer = WeakThis.Get();
		if (!Issuer) return;
		Client.SocialLoginComplete(Provider, Code, State, Issuer->GuardSession<FCrowdyCppAuthResult>(
			[WeakThis, Generation, OnSuccess, OnError](FCrowdyCppAuthResult Result)
			{
				UCrowdyAuthentication* Self = WeakThis.Get();
				if (!Self) return;
				if (Self->AbandonStaleSignIn(Generation, OnError)) return;
				if (Result.bOk)
				{
					Self->BeginMintPipeline(Result.SessionToken, Result.SessionGameTokenID, Result.UserID,
						EAuthFlow::Social, OnSuccess, OnError);
				}
				else
				{
					Self->NoteAccessRefused(Result.ErrorCode, Result.ErrorMessage, Result.BlockedUntil);
					Self->FailFlow(Result.ErrorMessage, EAuthFlow::Social, OnError);
				}
			}));
	}, EAuthFlow::Social, OnError);
}

void UCrowdyAuthentication::GetMyIdentities(FOnIdentitiesReceived OnResult, FOnAuthError OnError)
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}

	const int64 SignedInUserId = GameSession ? GameSession->GetUserID() : 0;
	Client->ListMyIdentities(GuardSession<FCrowdyCppJsonValueResult>(
		[OnResult, OnError, SignedInUserId](FCrowdyCppJsonValueResult Result)
		{
			const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
			if (!Result.bOk || !Result.Value.IsValid() || !Result.Value->TryGetArray(Array) || !Array)
			{
				OnError.ExecuteIfBound(Result.bOk ? TEXT("Malformed myIdentities response") : Result.ErrorMessage);
				return;
			}

			TArray<FCrowdyUserIdentity> Identities;
			Identities.Reserve(Array->Num());
			for (const TSharedPtr<FJsonValue>& Entry : *Array)
			{
				// An entry that is not a usable identity is skipped rather than surfaced blank: a null element is
				// ordinary GraphQL null-propagation, and a row with no id cannot be unlinked later anyway.
				FCrowdyUserIdentity Identity;
				if (ReadIdentity(Entry, SignedInUserId, Identity))
				{
					Identities.Add(MoveTemp(Identity));
				}
			}
			OnResult.ExecuteIfBound(Identities);
		}));
}

void UCrowdyAuthentication::BeginLinkIdentity(const FString& Provider, FOnIdentityLinked OnResult, FOnAuthError OnError)
{
	if (Provider.IsEmpty())
	{
		OnError.ExecuteIfBound(TEXT("A provider is required"));
		return;
	}
	// Linking attaches to an existing account, so a session must already be established.
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		OnError.ExecuteIfBound(TEXT("Sign in before linking an identity"));
		return;
	}
	if (IsInteractiveSignInBusy())
	{
		OnError.ExecuteIfBound(TEXT("A sign-in is already in progress"));
		return;
	}

	if (!LoopbackServer.IsValid())
	{
		LoopbackServer = MakePimpl<FCrowdyLoopbackAuthServer>();
	}

	const FString RedirectUri = LoopbackServer->ReserveRedirectUri();
	if (RedirectUri.IsEmpty())
	{
		OnError.ExecuteIfBound(TEXT("Could not open a local sign-in port."));
		return;
	}

	bLoopbackFlowPending = true;

	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		bLoopbackFlowPending = false;
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	Client->SocialLoginStart(Provider, RedirectUri, GuardSession<FCrowdyCppJsonValueResult>(
		[WeakThis, Generation, Provider, OnResult, OnError](FCrowdyCppJsonValueResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self) return;
			if (Self->AbandonStaleSignIn(Generation, OnError)) return;

			FString AuthorizeUrl;
			FString State;
			if (!Result.bOk || !ReadSocialStartPayload(Result.Value, AuthorizeUrl, State))
			{
				Self->bLoopbackFlowPending = false;
				OnError.ExecuteIfBound(
					Result.bOk ? TEXT("Malformed socialLoginStart response") : Result.ErrorMessage);
				return;
			}
			Self->OnLinkIdentityStarted(Provider, AuthorizeUrl, State, OnResult, OnError);
		}));
}

void UCrowdyAuthentication::OnLinkIdentityStarted(const FString& Provider, const FString& AuthorizeUrl,
                                                  const FString& State, FOnIdentityLinked OnResult,
                                                  FOnAuthError OnError)
{
	// The same two preconditions as a social sign-in: without the server's CSRF state the listener would accept any
	// callback, and the authorize URL reaches the platform's URL opener.
	if (State.IsEmpty() || !IsBrowserNavigableUrl(AuthorizeUrl))
	{
		bLoopbackFlowPending = false;
		OnError.ExecuteIfBound(TEXT("The sign-in provider returned an unusable authorization request."));
		return;
	}

	FOnLoopbackToken OnCodeCaptured;
	OnCodeCaptured.BindLambda([this, Provider, State, OnResult, OnError](const FString& Code)
	{
		CompleteLinkIdentity(Provider, Code, State, OnResult, OnError);
	});

	FOnLoopbackError OnListenerError;
	OnListenerError.BindLambda([OnError](const FString& Message)
	{
		OnError.ExecuteIfBound(Message);
	});

	bLoopbackFlowPending = false;

	if (!LoopbackServer.IsValid())
	{
		OnError.ExecuteIfBound(TEXT("The local sign-in listener is unavailable."));
		return;
	}

	const FString ArmedUri = LoopbackServer->Start(State, SocialSignInTimeoutSeconds, OnCodeCaptured, OnListenerError);
	if (ArmedUri.IsEmpty())
	{
		return;
	}

	FPlatformProcess::LaunchURL(*AuthorizeUrl, nullptr, nullptr);

	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
		TEXT("[CrowdyAuth] Link identity: opened provider consent; awaiting loopback callback."));
}

void UCrowdyAuthentication::CompleteLinkIdentity(const FString& Provider, const FString& Code, const FString& State,
                                                 FOnIdentityLinked OnResult, FOnAuthError OnError)
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}

	const int64 SignedInUserId = GameSession ? GameSession->GetUserID() : 0;
	Client->LinkIdentity(Provider, Code, State, GuardSession<FCrowdyCppJsonValueResult>(
		[OnResult, OnError, SignedInUserId](FCrowdyCppJsonValueResult Result)
		{
			// An identity with no id reads as a linked account the caller can never unlink, so it is an error
			// rather than a blank success.
			FCrowdyUserIdentity Identity;
			if (!Result.bOk || !ReadIdentity(Result.Value, SignedInUserId, Identity))
			{
				OnError.ExecuteIfBound(Result.bOk ? TEXT("Malformed linkIdentity response") : Result.ErrorMessage);
				return;
			}
			OnResult.ExecuteIfBound(Identity);
		}));
}

void UCrowdyAuthentication::UnlinkIdentity(const FString& IdentityId, FOnIdentityUnlinked OnResult, FOnAuthError OnError)
{
	if (IdentityId.IsEmpty())
	{
		OnError.ExecuteIfBound(TEXT("An identityId is required"));
		return;
	}

	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}

	Client->UnlinkIdentity(IdentityId, GuardSession<FCrowdyCppBoolResult>(
		[OnResult, OnError](FCrowdyCppBoolResult Result)
		{
			if (Result.bOk)
			{
				OnResult.ExecuteIfBound(Result.bValue);
			}
			else
			{
				OnError.ExecuteIfBound(Result.ErrorMessage);
			}
		}));
}

static void FinishAccountCall(const FCrowdyCppBoolResult& Result, const FOnAccountDone& OnDone, const FOnAccountError& OnError)
{
	if (!Result.bOk)
	{
		const FCrowdyAccountError Error = Result.ErrorMessage == FCrowdyCppClient::CanceledErrorMessage()
			? FCrowdyAccountError::Make(ECrowdyAccountErrorCode::NetworkError, TEXT("The request was interrupted before it completed."))
			: FCrowdyAccountError::FromFailure(Result.ErrorMessage, Result.ErrorCode);
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}
	OnDone.ExecuteIfBound();
}

static void FailAccountCall(const FOnAccountError& OnError, ECrowdyAccountErrorCode Code, const TCHAR* Message)
{
	OnError.ExecuteIfBound(FCrowdyAccountError::Make(Code, Message), Message);
}

// An access row, or OutRow null when the field is null: the player has never held access.
static bool ReadAccessRow(const FCrowdyCppJsonResult& Result, const TCHAR* Field, const TSharedPtr<FJsonObject>*& OutRow,
	FCrowdyAccountError& OutError)
{
	OutRow = nullptr;
	const TSharedPtr<FJsonObject>* Payload = CrowdyServiceApi::ReadPayload(Result, OutError);
	if (!Payload)
	{
		return false;
	}
	if ((*Payload)->TryGetObjectField(Field, OutRow))
	{
		return true;
	}
	if ((*Payload)->HasTypedField<EJson::Null>(Field))
	{
		return true;
	}
	OutError = CrowdyServiceApi::UnreadableResponseError<FCrowdyAccountError>();
	return false;
}

void UCrowdyAuthentication::RequestPasswordReset(const FString& Email, FOnAccountDone OnDone, FOnAccountError OnError)
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NetworkError, TEXT("Authentication client unavailable."));
		return;
	}
	Client->RequestPasswordReset(Email, GuardSession<FCrowdyCppBoolResult>([OnDone, OnError](FCrowdyCppBoolResult Result)
	{
		FinishAccountCall(Result, OnDone, OnError);
	}));
}

void UCrowdyAuthentication::ResendConfirmationEmail(const FString& Email, FOnAccountDone OnDone, FOnAccountError OnError)
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NetworkError, TEXT("Authentication client unavailable."));
		return;
	}
	Client->ResendConfirmationEmail(Email, GuardSession<FCrowdyCppBoolResult>([OnDone, OnError](FCrowdyCppBoolResult Result)
	{
		FinishAccountCall(Result, OnDone, OnError);
	}));
}

void UCrowdyAuthentication::ChangePassword(const FString& CurrentPassword, const FString& NewPassword,
	FOnAccountDone OnDone, FOnAccountError OnError)
{
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NotSignedIn, TEXT("Sign in before changing the password."));
		return;
	}
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NetworkError, TEXT("Authentication client unavailable."));
		return;
	}
	Client->ChangePassword(CurrentPassword, NewPassword, GuardSession<FCrowdyCppBoolResult>(
		[OnDone, OnError](FCrowdyCppBoolResult Result)
		{
			FinishAccountCall(Result, OnDone, OnError);
		}));
}

void UCrowdyAuthentication::AddPassword(const FString& NewPassword, FOnAccountDone OnDone, FOnAccountError OnError)
{
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NotSignedIn, TEXT("Sign in before adding a password."));
		return;
	}
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NetworkError, TEXT("Authentication client unavailable."));
		return;
	}
	Client->SetInitialPassword(NewPassword, GuardSession<FCrowdyCppBoolResult>([OnDone, OnError](FCrowdyCppBoolResult Result)
	{
		FinishAccountCall(Result, OnDone, OnError);
	}));
}

void UCrowdyAuthentication::DeleteAccount(FOnAccountDone OnDone, FOnAccountError OnError)
{
	if (!IsSignedIn())
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NotSignedIn, TEXT("Sign in before deleting the account."));
		return;
	}
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NetworkError, TEXT("Authentication client unavailable."));
		return;
	}
	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	Client->DeleteMyAccount(GuardSession<FCrowdyCppBoolResult>([WeakThis, OnDone, OnError](FCrowdyCppBoolResult Result)
	{
		UCrowdyAuthentication* Self = WeakThis.Get();
		if (Self && Result.bOk)
		{
			Self->ForgetEndedSession();
		}
		FinishAccountCall(Result, OnDone, OnError);
	}));
}

void UCrowdyAuthentication::SignOutEverywhere(FOnAccountDone OnDone, FOnAccountError OnError)
{
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NotSignedIn, TEXT("Sign in before signing out everywhere."));
		return;
	}
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NetworkError, TEXT("Authentication client unavailable."));
		return;
	}
	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	Client->LogoutAllDevices(GuardSession<FCrowdyCppBoolResult>([WeakThis, OnDone, OnError](FCrowdyCppBoolResult Result)
	{
		UCrowdyAuthentication* Self = WeakThis.Get();
		if (Self && Result.bOk)
		{
			Self->ForgetEndedSession();
		}
		FinishAccountCall(Result, OnDone, OnError);
	}));
}

void UCrowdyAuthentication::ForgetEndedSession()
{
	// The server already ended it, so the sign-out that follows has nothing left to send.
	ClearSavedSession();
	if (GameSession)
	{
		GameSession->SetSessionToken(FString());
	}
	OnServerSessionEnded.Broadcast();
}

void UCrowdyAuthentication::EndServerSession()
{
	EndServerSession(GameSession ? GameSession->GetSessionToken() : FString());
}

void UCrowdyAuthentication::EndServerSession(const FString& SessionToken)
{
	if (SessionToken.IsEmpty())
	{
		return;
	}
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		return;
	}

	// Installed after the resolve, which installs the session's own bearer: by now that may be none, or a later sign-in's.
	Client->SetManagementToken(SessionToken);

	// Sign-out never waits on this: the caller forgets the token whatever the server answers.
	Client->Logout([](FCrowdyCppBoolResult Result)
	{
		UE_CLOG(!Result.bOk, LogCrowdyServices, Warning,
			TEXT("[CrowdyAuth] The server did not end the session (%s); it stays valid until it expires."), *Result.ErrorMessage);
	});

	// The request carries the bearer it was sent with, so the session's own goes back at once.
	Client->SetManagementToken(GameSession ? GameSession->GetSessionToken() : FString());
}

void UCrowdyAuthentication::GetMyAccess(FOnAppAccessRead OnResult, FOnAccountError OnError)
{
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NotSignedIn, TEXT("Sign in before reading access."));
		return;
	}
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		FailAccountCall(OnError, ECrowdyAccountErrorCode::NetworkError, TEXT("Authentication client unavailable."));
		return;
	}
	const TSharedPtr<FJsonObject> Variables = MakeShared<FJsonObject>();
	Variables->SetStringField(TEXT("appId"), LexToString(GameSession->GetAppID()));
	Client->RunOp(ECrowdyCppApiDomain::AppAccess, TEXT("MyAppAccess"), Variables, GuardSession<FCrowdyCppJsonResult>(
		[OnResult, OnError](FCrowdyCppJsonResult Result)
		{
			FCrowdyAccountError Error;
			const TSharedPtr<FJsonObject>* Row = nullptr;
			if (!ReadAccessRow(Result, TEXT("myAppAccess"), Row, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnResult.ExecuteIfBound(FCrowdyAppAccess::FromJson(Row ? *Row : nullptr, FDateTime::UtcNow()));
		}));
}

void UCrowdyAuthentication::ClaimFreeAccess(FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		OnError.ExecuteIfBound(TEXT("Sign in before claiming access."));
		return;
	}
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}
	const TSharedPtr<FJsonObject> Variables = MakeShared<FJsonObject>();
	Variables->SetStringField(TEXT("appId"), LexToString(GameSession->GetAppID()));
	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	Client->RunOp(ECrowdyCppApiDomain::AppAccess, TEXT("ClaimFreeAppAccess"), Variables, GuardSession<FCrowdyCppJsonResult>(
		[WeakThis, Generation, OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self)
			{
				return;
			}
			if (Self->AbandonStaleSignIn(Generation, OnError))
			{
				return;
			}
			FCrowdyAccountError Error;
			const TSharedPtr<FJsonObject>* Row = nullptr;
			if (!ReadAccessRow(Result, TEXT("claimFreeAppAccess"), Row, Error))
			{
				OnError.ExecuteIfBound(Error.Message);
				return;
			}
			if (!Row)
			{
				OnError.ExecuteIfBound(TEXT("The server's answer could not be read."));
				return;
			}
			const FCrowdyAppAccess Access = FCrowdyAppAccess::FromJson(*Row, FDateTime::UtcNow());
			if (Access.State != ECrowdyAccessState::Active)
			{
				OnError.ExecuteIfBound(TEXT("The app still refuses this player's access."));
				return;
			}

			// Already in the game: a second mint would only replace a working token.
			if (Self->IsSignedIn() && !Self->bAccessRefused)
			{
				FCrowdyAuthResult SignedIn;
				SignedIn.GameToken = Self->GameSession->GetSessionToken();
				SignedIn.UserID = Self->GameSession->GetUserID();
				OnSuccess.ExecuteIfBound(SignedIn);
				return;
			}
			++Self->PendingSignIns;
			Self->DispatchMint(EAuthFlow::Login, OnSuccess, OnError);
		}));
}

void UCrowdyAuthentication::RecordPlayerConsents(bool bAcceptLegal, bool bAttestAgeOfMajority,
	FOnLegalConsentsRecorded OnRecorded, FOnAuthError OnError)
{
	if (!bAcceptLegal)
	{
		OnError.ExecuteIfBound(TEXT("The terms have to be accepted."));
		return;
	}
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		OnError.ExecuteIfBound(TEXT("Sign in before recording consent."));
		return;
	}

	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	const FString AppId = bShownAppDocuments && GameSession ? LexToString(GameSession->GetAppID()) : FString();
	Client->RecordPlayerConsents(bAcceptLegal, bAttestAgeOfMajority, GuardSession<FCrowdyCppBoolResult>(
		[WeakThis, OnRecorded, OnError, Generation](FCrowdyCppBoolResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self || Self->AbandonStaleSignIn(Generation, OnError))
			{
				return;
			}
			if (!Result.bOk || !Result.bValue)
			{
				OnError.ExecuteIfBound(Result.bOk ? TEXT("The server did not record the consent.") : Result.ErrorMessage);
				return;
			}

			Self->ResumeHeldFlow([&OnRecorded]() { OnRecorded.ExecuteIfBound(); });
		}), AppId);
}

void UCrowdyAuthentication::ResumeHeldFlow(TFunctionRef<void()> OnAnswered)
{
	if (!HeldConsentFlow.IsSet())
	{
		OnAnswered();
		return;
	}

	// Re-minted under the held flow, so the sign-in the player started is the one that completes.
	const int32 Generation = SignInGeneration;
	const FHeldConsentFlow Held = ReleaseHeldConsentFlow();
	OnAnswered();
	if (!AbandonStaleSignIn(Generation, Held.OnError))
	{
		DispatchMint(Held.Flow, Held.OnSuccess, Held.OnError);
	}
}

void UCrowdyAuthentication::RequestLegalDocuments(FOnLegalDocuments OnDone)
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	const int64 AppId = GameSession ? GameSession->GetAppID() : 0;
	if (!Client)
	{
		OnDone.ExecuteIfBound(GetLegalDocuments());
		return;
	}

	const auto ToDocuments = [](const FCrowdyCppLegalDocumentsResult& Result)
	{
		TArray<FCrowdyLegalDocument> Documents;
		for (const FCrowdyCppLegalDocument& Listed : Result.Documents)
		{
			FCrowdyLegalDocument& Document = Documents.AddDefaulted_GetRef();
			Document.Title = FText::FromString(Listed.Title);
			Document.Url = Listed.Url;
		}
		return Documents;
	};

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	bShownAppDocuments = false;
	Client->ListLegalDocuments(FString(), [WeakThis, OnDone, AppId, ToDocuments](FCrowdyCppLegalDocumentsResult Platform)
	{
		UCrowdyAuthentication* Self = WeakThis.Get();
		FCrowdyCppClient* Next = Self ? Self->ResolveAuthClient() : nullptr;
		TArray<FCrowdyLegalDocument> Documents = Platform.bOk ? ToDocuments(Platform) : GetLegalDocuments();
		if (!Next || AppId == 0)
		{
			OnDone.ExecuteIfBound(Documents);
			return;
		}

		Next->ListLegalDocuments(LexToString(AppId), [WeakThis, OnDone, Documents, ToDocuments](FCrowdyCppLegalDocumentsResult App) mutable
		{
			if (UCrowdyAuthentication* Self = WeakThis.Get())
			{
				Self->bShownAppDocuments = App.bOk && App.Documents.Num() > 0;
			}
			Documents.Append(ToDocuments(App));
			OnDone.ExecuteIfBound(Documents);
		});
	});
}

void UCrowdyAuthentication::RecordPlayerAge(int32 BirthYear, int32 BirthMonth, const FString& CountryCode,
	bool bParentalConfirmation, FOnPlayerAgeRecorded OnRecorded, FOnAuthError OnError)
{
	if (BirthMonth < 1 || BirthMonth > 12 || BirthYear < 1900 || BirthYear > FDateTime::UtcNow().GetYear() || CountryCode.Len() != 2)
	{
		OnError.ExecuteIfBound(TEXT("Enter your date of birth and country."));
		return;
	}
	if (IsAgeEntryLocked())
	{
		const FString Text = CrowdyCppPlayerRefusalText(CrowdyCppAgeRequirementNotMetCode, FString());
		OnError.ExecuteIfBound(Text);
		FailHeldConsentFlow(*Text);
		return;
	}
	if (!GameSession || GameSession->GetSessionToken().IsEmpty())
	{
		OnError.ExecuteIfBound(TEXT("Sign in before recording your age."));
		return;
	}

	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		OnError.ExecuteIfBound(TEXT("Authentication client unavailable."));
		return;
	}

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	const int32 Generation = SignInGeneration;
	Client->RecordPlayerAge(FString::Printf(TEXT("%04d-%02d"), BirthYear, BirthMonth), CountryCode.ToUpper(), bParentalConfirmation,
		GuardSession<FCrowdyCppBoolResult>([WeakThis, OnRecorded, OnError, Generation](FCrowdyCppBoolResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self)
			{
				return;
			}

			// The install answered, so the lock stands even when the player has since moved on.
			if (Result.ErrorCode.Equals(CrowdyCppAgeRequirementNotMetCode, ESearchCase::CaseSensitive))
			{
				Self->LockAgeEntry();
			}
			if (Self->AbandonStaleSignIn(Generation, OnError))
			{
				return;
			}

			// An account that already has an age answers CONFLICT, which is what the hold was waiting for.
			if (Result.bOk || Result.ErrorCode.Equals(CrowdyCppConflictCode, ESearchCase::CaseSensitive))
			{
				Self->ResumeHeldFlow([&OnRecorded]() { OnRecorded.ExecuteIfBound(); });
				return;
			}

			// The server's wording of a refused date is not known to be free of an age, so it is never shown.
			if (!CrowdyCppIsAccessRefusalCode(Result.ErrorCode))
			{
				OnError.ExecuteIfBound(Result.ErrorCode.IsEmpty() ? Result.ErrorMessage : FString(TEXT("Those details could not be saved.")));
				return;
			}

			// The error goes first, so a screen can show it before the hold ends and closes it.
			const FString Text = CrowdyCppPlayerRefusalText(Result.ErrorCode, Result.ErrorMessage);
			Self->NoteAccessRefused(Result.ErrorCode, Text, FString());
			OnError.ExecuteIfBound(Text);
			Self->FailHeldConsentFlow(*Text);
			Self->ForgetEndedSession();
		}));
}

void UCrowdyAuthentication::DeclineAgeEntry()
{
	if (IsAgeEntryPending())
	{
		FailHeldConsentFlow(IsAgeEntryLocked() ? TEXT("You can't play this game.") : TEXT("Sign-in needs your date of birth and country."));
	}
}

FString UCrowdyAuthentication::GetAgeLockKey() const
{
	return FString(TEXT("AgeEntryLockedUntil")) + GetInstanceSuffix();
}

void UCrowdyAuthentication::LockAgeEntry()
{
	LockAgeEntryFor(GetInstanceSuffix());
}

void UCrowdyAuthentication::LockAgeEntryFor(const FString& Suffix)
{
	if (GConfig)
	{
		GConfig->SetString(AgeLockSection, *(FString(TEXT("AgeEntryLockedUntil")) + Suffix), *(FDateTime::UtcNow() + FTimespan::FromHours(24)).ToIso8601(), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

void UCrowdyAuthentication::ClearAgeEntryLock()
{
	if (GConfig)
	{
		GConfig->RemoveKey(AgeLockSection, *GetAgeLockKey(), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

bool UCrowdyAuthentication::IsAgeEntryPending() const
{
	return HeldConsentFlow.IsSet() && HeldConsentFlow->bForAge;
}

bool UCrowdyAuthentication::IsAgeEntryLocked() const
{
	return IsAgeEntryLockedFor(GetInstanceSuffix());
}

bool UCrowdyAuthentication::IsAgeEntryLockedFor(const FString& Suffix)
{
	FString Stamp;
	FDateTime Until;
	return GConfig && GConfig->GetString(AgeLockSection, *(FString(TEXT("AgeEntryLockedUntil")) + Suffix), Stamp, GGameUserSettingsIni)
		&& FDateTime::ParseIso8601(*Stamp, Until) && FDateTime::UtcNow() < Until;
}

void UCrowdyAuthentication::DeclineLegalAcceptance()
{
	// A held refresh only logs here, and its app token is left to expire.
	FailHeldConsentFlow(TEXT("Sign-in needs the terms to be accepted."));
}

bool UCrowdyAuthentication::IsLegalAcceptancePending() const
{
	return HeldConsentFlow.IsSet() && !HeldConsentFlow->bForAge;
}

TArray<FCrowdyLegalDocument> UCrowdyAuthentication::GetLegalDocuments()
{
	const auto Document = [](const FText& Title, const TCHAR* Url)
	{
		FCrowdyLegalDocument Result;
		Result.Title = Title;
		Result.Url = Url;
		return Result;
	};

	return {
		Document(NSLOCTEXT("CrowdyAuthentication", "PlayerTerms", "Player Terms"),
			TEXT("https://crowdedkingdoms.com/player-terms.html")),
		Document(NSLOCTEXT("CrowdyAuthentication", "PlayerPrivacy", "Player Privacy Policy"),
			TEXT("https://crowdedkingdoms.com/player-privacy.html")),
	};
}

void UCrowdyAuthentication::HoldFlow(bool bForAge, EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	const bool bAlreadyHeld = HeldConsentFlow.IsSet();

	// The held flow's re-mint covers a rotation as well, so a refused refresh adds nothing to it.
	if (bAlreadyHeld && Flow == EAuthFlow::Refresh)
	{
		return;
	}

	// A newer refused sign-in takes over the hold: the player is still being asked, so nothing is announced.
	TOptional<FHeldConsentFlow> Superseded = MoveTemp(HeldConsentFlow);
	HeldConsentFlow = FHeldConsentFlow{Flow, OnSuccess, OnError, bForAge};

	UE_LOG(LogCrowdyServices, Warning, TEXT("[CrowdyAuth] The server needs %s before it issues a gameplay token."),
		bForAge ? TEXT("the player's date of birth and country") : TEXT("the player to accept the legal documents"));
	if (bAlreadyHeld)
	{
		FailFlow(HeldFlowSupersededMessage, Superseded->Flow, Superseded->OnError);
		if (Superseded->bForAge == bForAge)
		{
			return;
		}
	}
	if (bForAge)
	{
		if (bAlreadyHeld)
		{
			OnLegalAcceptanceEnded.Broadcast();
		}
		OnAgeRequired.Broadcast();
		return;
	}
	if (bAlreadyHeld)
	{
		OnAgeEntryEnded.Broadcast();
	}
	OnLegalAcceptanceRequired.Broadcast();
}

void UCrowdyAuthentication::FailHeldConsentFlow(const TCHAR* Message)
{
	if (!HeldConsentFlow.IsSet())
	{
		return;
	}

	const FHeldConsentFlow Held = ReleaseHeldConsentFlow();
	FailFlow(Message, Held.Flow, Held.OnError);
}

UCrowdyAuthentication::FHeldConsentFlow UCrowdyAuthentication::ReleaseHeldConsentFlow()
{
	FHeldConsentFlow Held = MoveTemp(HeldConsentFlow.GetValue());
	HeldConsentFlow.Reset();
	if (Held.bForAge)
	{
		OnAgeEntryEnded.Broadcast();
		return Held;
	}
	OnLegalAcceptanceEnded.Broadcast();
	return Held;
}

bool UCrowdyAuthentication::IsInteractiveSignInBusy() const
{
	return bLoopbackFlowPending || (LoopbackServer.IsValid() && LoopbackServer->IsActive());
}

void UCrowdyAuthentication::BeginMintPipeline(const FString& SessionToken, int64 SessionGameTokenID, int64 UserID,
                                              EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	// The mint needs this sign-in's session token installed, so over a live sign-in the live player's identity is kept
	// to put back if the mint fails, and this one is saved only once it lands.
	if (GameSession && IsSignedIn() && !LiveSignIn.IsSet())
	{
		LiveSignIn = FHeldSignIn{GameSession->GetUserID(), GameSession->GetSessionToken(), GameSession->GetSessionGameTokenID()};
	}

	// Store the SESSION token on the management plane only. It is never handed to
	// the Game API / UDP path: that is what an app-scoped token (minted below) is for.
	if (GameSession)
	{
		GameSession->SetUserID(UserID);
		GameSession->SetSessionGameTokenID(SessionGameTokenID);
		GameSession->SetSessionToken(SessionToken);
	}
	PublishTokensToCppClient();

	// Persist the SESSION token only (durable, mint-capable). The app token is
	// short-lived and stays in memory.
	if (LiveSignIn.IsSet())
	{
		PendingSave = FHeldSignIn{UserID, SessionToken, SessionGameTokenID};
		DispatchMint(Flow, OnSuccess, OnError);
		return;
	}
	SaveSession(SessionToken, SessionGameTokenID, UserID);
	if (Flow != EAuthFlow::Restore)
	{
		bPendingSignInSavedSession = true;
	}

	DispatchMint(Flow, OnSuccess, OnError);
}

void UCrowdyAuthentication::AdoptPendingSignIn()
{
	if (PendingSave.IsSet())
	{
		SaveSession(PendingSave->SessionToken, PendingSave->SessionGameTokenID, PendingSave->UserID);
	}
	PendingSave.Reset();
	LiveSignIn.Reset();
}

void UCrowdyAuthentication::RestoreLiveSignIn()
{
	PendingSave.Reset();
	if (!LiveSignIn.IsSet() || !GameSession)
	{
		LiveSignIn.Reset();
		return;
	}
	GameSession->SetUserID(LiveSignIn->UserID);
	GameSession->SetSessionGameTokenID(LiveSignIn->SessionGameTokenID);
	GameSession->SetSessionToken(LiveSignIn->SessionToken);
	LiveSignIn.Reset();
	PublishTokensToCppClient();
}

void UCrowdyAuthentication::EndPreviousSignIn()
{
	if (!GameSession || !GameSession->IsSignedIn())
	{
		return;
	}

	// The connection signs as the previous sign-in and sends under its actor id, which this sign-in replaces.
	UGameInstance* GameInstance = GetGameInstance();
	if (UCrowdyCppReplicationSubsystem* Replication = GameInstance ? GameInstance->GetSubsystem<UCrowdyCppReplicationSubsystem>() : nullptr)
	{
		Replication->CloseConnection();
		Replication->ForgetSpeakers();
	}

	// While the previous app token is still installed, since deleting its actor record needs it.
	if (UCrowdyActorOwners* ActorOwners = GameInstance ? GameInstance->GetSubsystem<UCrowdyActorOwners>() : nullptr)
	{
		ActorOwners->HandleSignedOut(nullptr);
	}
	GameSession->EndSignIn();
}

void UCrowdyAuthentication::DispatchMint(EAuthFlow Flow, FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	if (!GameSession)
	{
		if (Flow == EAuthFlow::Refresh)
		{
			// Background rotation has no caller to answer, so it re-arms itself rather than ending the chain here.
			ScheduleRotationRetry(TEXT("no game session available"));
		}
		FailFlow(TEXT("SDK not initialised"), Flow, OnError);
		return;
	}

	const int64 AppID = GameSession->GetAppID();
	if (AppID <= 0)
	{
		FailFlow(TEXT("Invalid AppID for app-token mint"), Flow, OnError);
		return;
	}

	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		if (Flow == EAuthFlow::Refresh)
		{
			// Background rotation has no caller to answer, so it re-arms itself instead of ending here.
			ScheduleRotationRetry(TEXT("no authentication client available"));
		}
		FailFlow(TEXT("Authentication client unavailable."), Flow, OnError);
		return;
	}

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	++CppRotationsInFlight;
	const int32 Generation = SignInGeneration;
	Client->MintAppToken(AppID, GuardSession<FCrowdyCppAppTokenResult>(
		[WeakThis, Generation, Flow, OnSuccess, OnError](FCrowdyCppAppTokenResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self) return;
			--Self->CppRotationsInFlight;
			if (Self->AbandonStaleSignIn(Generation, OnError)) return;
			if (Result.bOk)
			{
				ApplyRuntimeGate(Self->GameSession, Result, Self->GatePauseReason);
				Self->ApplyAppTokenAndFinish(MakeAppTokenFields(Result), Flow, OnSuccess);
				return;
			}

			// Not a failure: the flow waits for the player's consent, and no retry could succeed before it.
			if (Result.ErrorCode.Equals(CrowdyCppLegalAcceptanceRequiredCode, ESearchCase::CaseSensitive))
			{
				Self->HoldForLegalAcceptance(Flow, OnSuccess, OnError);
				return;
			}
			if (Result.ErrorCode.Equals(CrowdyCppAgeRequiredCode, ESearchCase::CaseSensitive))
			{
				Self->HoldForAge(Flow, OnSuccess, OnError);
				return;
			}
			if (Self->NoteEmailConfirmationRequired(Result.ErrorCode))
			{
				Self->FailFlow(TEXT("Confirm your email address to play: open the link we sent you, then sign in again."), Flow, OnError);
				return;
			}

			const FString RefusalText = CrowdyCppPlayerRefusalText(Result.ErrorCode, Result.ErrorMessage);
			if (Self->NoteAccessRefused(Result.ErrorCode, RefusalText, Result.BlockedUntil))
			{
				Self->FailFlow(RefusalText, Flow, OnError);
				return;
			}

			const bool bWasCanceled = Result.ErrorMessage == FCrowdyCppClient::CanceledErrorMessage();
			if (Flow == EAuthFlow::Refresh)
			{
				Self->ScheduleRotationRetry(bWasCanceled
					? TEXT("the app-token mint was canceled")
					: TEXT("the app-token mint failed"));
			}

			// A cancellation means the request was abandoned (the client was rebuilt under it), which is internal
			// bookkeeping rather than something the user did wrong, so it is reported as an interruption instead
			// of surfacing the transport's own wording on an error pin.
			Self->FailFlow(bWasCanceled
				? FString(TEXT("Sign-in was interrupted. Please try again."))
				: Result.ErrorMessage, Flow, OnError);
		}));
}

void UCrowdyAuthentication::DispatchRefresh()
{
	FCrowdyCppClient* Client = ResolveAuthClient();
	if (!Client)
	{
		// Rotation is a background task with no caller to answer, and re-minting would need the same client, so the
		// current token is left in place and the attempt is re-armed for a short while from now.
		UE_LOG(LogCrowdyServices, Warning,
			TEXT("[CrowdyAuth] App-token refresh skipped: no authentication client available."));
		ScheduleRotationRetry(TEXT("no authentication client available"));
		return;
	}

	// Naming the replication server the client is on lets the Game API install the replacement token there, so the
	// connection keeps its socket instead of re-assigning. Left empty when there is no assignment yet, and after a
	// server has refused the argument once; the call falls back to the plain rotation in both cases.
	FString CurrentServerIp4;
	int32 CurrentServerClientPort = 0;
	if (GameSession && !bRefreshRejectedCurrentServer)
	{
		CurrentServerIp4 = GameSession->GetReplicationServerIp4();
		CurrentServerClientPort = GameSession->GetReplicationServerClientPort();
	}
	const bool bNamedCurrentServer = !CurrentServerIp4.IsEmpty() && CurrentServerClientPort > 0;

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	++CppRotationsInFlight;
	const int32 Generation = SignInGeneration;
	Client->RefreshAppToken(CurrentServerIp4, CurrentServerClientPort, GuardSession<FCrowdyCppAppTokenResult>(
		[WeakThis, Generation, bNamedCurrentServer](FCrowdyCppAppTokenResult Result)
		{
			UCrowdyAuthentication* Self = WeakThis.Get();
			if (!Self) return;
			// Cleared before the re-mint below, so the debounce does not refuse the recovery it is asking for.
			--Self->CppRotationsInFlight;
			if (Self->AbandonStaleSignIn(Generation, FOnAuthError())) return;
			if (Result.bOk)
			{
				// A rotation that got through clears the refusal run, so only CONSECUTIVE refusals count.
				Self->ServerNamedRefusals = 0;
				ApplyRuntimeGate(Self->GameSession, Result, Self->GatePauseReason);
				Self->ApplyAppTokenAndFinish(MakeAppTokenFields(Result), EAuthFlow::Refresh, FOnAuthSuccess());
				return;
			}

			if (Result.ErrorMessage == FCrowdyCppClient::CanceledErrorMessage())
			{
				// The request was abandoned rather than refused, so the app token has not been shown to be stale
				// and re-minting would spend a round trip to learn nothing. Rotation is re-armed instead.
				UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
					TEXT("[CrowdyAuth] App-token refresh was canceled; leaving the current token in place."));
				Self->ScheduleRotationRetry(TEXT("the app-token refresh was canceled"));
				return;
			}

			// Terminal for rotation: a retry or re-mint is refused alike, and it says nothing about currentServer.
			if (Result.ErrorCode.Equals(CrowdyCppLegalAcceptanceRequiredCode, ESearchCase::CaseSensitive))
			{
				Self->HoldForLegalAcceptance(EAuthFlow::Refresh, FOnAuthSuccess(), FOnAuthError());
				return;
			}
			if (Result.ErrorCode.Equals(CrowdyCppAgeRequiredCode, ESearchCase::CaseSensitive))
			{
				Self->HoldForAge(EAuthFlow::Refresh, FOnAuthSuccess(), FOnAuthError());
				return;
			}
			if (Self->NoteEmailConfirmationRequired(Result.ErrorCode))
			{
				return;
			}

			// Terminal as well: a re-mint is refused the same way.
			if (Self->NoteAccessRefused(Result.ErrorCode, CrowdyCppPlayerRefusalText(Result.ErrorCode, Result.ErrorMessage), Result.BlockedUntil))
			{
				return;
			}

			// A Game API older than ck-api v1.83.7 does not accept currentServer and refuses the whole mutation, so
			// every later rotation would pay the same failed round trip and re-mint. Stop naming the server once
			// that looks like what is happening.
			//
			// Counted only for a refusal of the document or an argument: a transport failure, or a lapsed or refused
			// bearer, says nothing about the argument, and giving the feature up over one would be a permanent answer
			// to a temporary problem.
			const bool bArgumentRefused = Result.ErrorCode.Equals(TEXT("GRAPHQL_VALIDATION_FAILED"), ESearchCase::CaseSensitive)
				|| Result.ErrorCode.Equals(TEXT("BAD_USER_INPUT"), ESearchCase::CaseSensitive);
			if (bNamedCurrentServer && bArgumentRefused && !Self->bRefreshRejectedCurrentServer)
			{
				++Self->ServerNamedRefusals;
				if (Self->ServerNamedRefusals >= MaxServerNamedRefusals)
				{
					Self->bRefreshRejectedCurrentServer = true;
					UE_LOG(LogCrowdyServices, Warning,
						TEXT("[CrowdyAuth] refreshAppToken was refused %d times in a row (%s) while naming the current "
							"replication server; later rotations will not name it, and the connection will re-assign "
							"after each one."),
						Self->ServerNamedRefusals, *Result.ErrorCode);
				}
			}

			// Refresh needs a still-valid app token as bearer; if it lapsed, re-mint
			// from the (longer-lived) session token instead.
			UE_LOG(LogCrowdyServices, Warning,
				TEXT("[CrowdyAuth] refreshAppToken failed (%s); re-minting from session."), *Result.ErrorMessage);
			Self->DispatchMint(EAuthFlow::Refresh, FOnAuthSuccess(), FOnAuthError());
		}));
}

bool UCrowdyAuthentication::AbandonStaleSignIn(int32 Generation, const FOnAuthError& OnError)
{
	if (Generation == SignInGeneration)
	{
		return false;
	}

	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
		TEXT("[CrowdyAuth] Dropped a sign-in answer that arrived after sign-out or a cancel."));
	OnError.ExecuteIfBound(StaleSignInMessage);
	return true;
}

void UCrowdyAuthentication::EndPendingSignIn(EAuthFlow Flow)
{
	if (Flow == EAuthFlow::Refresh || Flow == EAuthFlow::LinkRequest)
	{
		return;
	}
	// A failure reported after a cancel or sign-out zeroed the count must not take it below zero.
	PendingSignIns = FMath::Max(0, PendingSignIns - 1);
	bPendingSignInSavedSession = false;
}

bool UCrowdyAuthentication::IsSignInPending() const
{
	return PendingSignIns > 0 && !IsSignedIn();
}

void UCrowdyAuthentication::CancelSignIn()
{
	if (!IsSignInPending())
	{
		return;
	}

	// Zeroed before any caller is answered, so a handler that starts a new sign-in is counted.
	++SignInGeneration;
	StaleSignInMessage = SignInCancelledMessage;
	PendingSignIns = 0;

	// A new sign-in saved its session before minting, over the previous one, and nobody chose to keep it. A restore's
	// session stays installed, so a later Logout can still end it on the server.
	if (bPendingSignInSavedSession)
	{
		bPendingSignInSavedSession = false;
		EndServerSession();
		DeleteSavedSessionFiles();
		if (GameSession)
		{
			GameSession->SetSessionToken(FString());
		}
		PublishTokensToCppClient();
	}

	// A browser wait and a held flow answer now; a call in flight answers when it lands, through AbandonStaleSignIn.
	TGuardValue<bool> Cancelling(bCancellingSignIn, true);
	bLoopbackFlowPending = false;
	if (LoopbackServer.IsValid())
	{
		LoopbackServer->Cancel(SignInCancelledMessage);
	}
	FailHeldConsentFlow(SignInCancelledMessage);
}

void UCrowdyAuthentication::ApplyAppTokenAndFinish(const FCrowdyAppTokenFields& Token, EAuthFlow Flow, FOnAuthSuccess OnSuccess)
{
	EndPendingSignIn(Flow);
	if (Flow != EAuthFlow::Refresh)
	{
		EndPreviousSignIn();
		AdoptPendingSignIn();
	}

	const int64 SignedInUserId = GameSession ? GameSession->GetUserID() : 0;
	if (Token.UserID != 0 && SignedInUserId != 0 && Token.UserID != SignedInUserId)
	{
		UE_LOG(LogCrowdyServices, Warning, TEXT("[CrowdyAuth] The app token answered for user %lld, not the signed-in user %lld; keeping the signed-in user."),
			Token.UserID, SignedInUserId);
	}

	// The mint returns gameApiUrl as a bare host; the Game API GraphQL lives at /graphql, so
	// normalize once and adopt that as the per-app Game endpoint (else every Game-API POST 404s).
	const FString GameApiGraphqlUrl = EnsureGameApiGraphqlPath(Token.GameApiUrl);

	// The app-scoped token is the gameplay credential: Game API bearer, UDP HMAC key,
	// and (as gameTokenId) the UDP spatial message tail.
	if (GameSession)
	{
		GameSession->SetGameToken(Token.AppToken);
		GameSession->SetGameTokenID(Token.AppGameTokenID);
		GameSession->SetAppTokenExpiresAt(Token.ExpiresAt);
		GameSession->SetGameApiUrl(GameApiGraphqlUrl);
		GameSession->SetGameApiWsUrl(Token.GameApiWsUrl);
		GameSession->SetLaunchUrl(Token.LaunchUrl);

		// After SetGameToken, which clears the pair: a replacement token is authorized nowhere until the answer
		// that carried it names a server, and only a rotation that named one ever does.
		if (!Token.AuthorizedServerIp4.IsEmpty() && Token.AuthorizedServerClientPort > 0)
		{
			GameSession->SetAppTokenAuthorizedServer(Token.AuthorizedServerIp4, Token.AuthorizedServerClientPort);
		}
	}
	// The rotated token has to reach the shared client too, or the next call there would still carry the old one.
	// This is also the write-back the refresh path depends on, since that call deliberately does not install its
	// own result.
	PublishTokensToCppClient();

	if (Flow != EAuthFlow::Refresh)
	{
		bAccessRefused = false;
		bEmailConfirmationRequired = false;
		if (GameSession)
		{
			GameSession->ClearAccessEnded();

			// Before anything below opens the realtime connection, so every listener re-keys while it is closed.
			GameSession->BeginSignIn();
		}
	}

	// A rotation landed, so the next one starts with a full retry budget.
	RotationRetriesUsed = 0;
	ScheduleProactiveRefresh(Token.ExpiresAt);

	// A token was just applied, so a held rotation has nothing left to wait for.
	if (HeldConsentFlow.IsSet() && HeldConsentFlow->Flow == EAuthFlow::Refresh)
	{
		ReleaseHeldConsentFlow();
	}

	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
		TEXT("[CrowdyAuth] App token applied. AppGameTokenID=%lld ExpiresAt=%s"),
		Token.AppGameTokenID, *Token.ExpiresAt);

	FCrowdyAuthResult Result;
	Result.GameToken = GameSession ? GameSession->GetSessionToken() : FString();
	Result.UserID    = GameSession ? GameSession->GetUserID() : 0;

	// A sign-in may be a different account, so the cached teams are dropped and asked for under the new token.
	UCrowdyTeams* Teams = Flow != EAuthFlow::Refresh ? ResolveTeams() : nullptr;
	if (Teams)
	{
		Teams->ClearMyTeamsCache();
		Teams->RefreshMyTeams();
	}

	OnSuccess.ExecuteIfBound(Result);

	switch (Flow)
	{
	case EAuthFlow::Login:
	case EAuthFlow::MagicLink:
	case EAuthFlow::LinkRequest:
	case EAuthFlow::Social:
		OnLogin.Broadcast(Result);
		break;
	case EAuthFlow::Register:
		OnRegister.Broadcast(Result);
		break;
	case EAuthFlow::Restore:
		OnSessionRestored.Broadcast(Result);
		break;
	case EAuthFlow::Refresh:
		OnAppTokenRefreshed.Broadcast();
		break;
	}
}

UCrowdyTeams* UCrowdyAuthentication::ResolveTeams() const
{
	if (UCrowdyTeams* Override = TeamsOverride.Get())
	{
		return Override;
	}
	const UGameInstance* GameInstance = GetGameInstance();
	return GameInstance ? GameInstance->GetSubsystem<UCrowdyTeams>() : nullptr;
}

#if WITH_DEV_AUTOMATION_TESTS
void UCrowdyAuthentication::ApplyAppTokenForTest(const FCrowdyAppTokenFields& Token, bool bRefresh, UCrowdyTeams* Teams)
{
	TeamsOverride = Teams;
	ApplyAppTokenAndFinish(Token, bRefresh ? EAuthFlow::Refresh : EAuthFlow::Login, FOnAuthSuccess());
	TeamsOverride.Reset();
}

FString UCrowdyAuthentication::GetSavedSessionTokenForTest() const
{
	const UCrowdyAuthSaveGame* Save = LoadVaultSave();
	return Save ? Save->SessionToken : FString();
}
#endif

void UCrowdyAuthentication::FailFlow(const FString& Message, EAuthFlow Flow, FOnAuthError OnError)
{
	UE_LOG(LogCrowdyServices, Warning, TEXT("[CrowdyAuth] sign-in/mint failed: %s"), *Message);

	EndPendingSignIn(Flow);
	if (Flow != EAuthFlow::Refresh)
	{
		RestoreLiveSignIn();
	}
	OnError.ExecuteIfBound(Message);
	if (bCancellingSignIn)
	{
		return;
	}

	switch (Flow)
	{
	case EAuthFlow::Login:
	case EAuthFlow::MagicLink:
	case EAuthFlow::LinkRequest:
	case EAuthFlow::Social:
		OnLoginFailed.Broadcast(Message);
		break;
	case EAuthFlow::Register:
		OnRegisterFailed.Broadcast(Message);
		break;
	case EAuthFlow::Restore:
		OnSessionRestoreFailed.Broadcast(Message);
		break;
	case EAuthFlow::Refresh:
		// Background token recovery; nothing user-facing to surface.
		break;
	}
}

bool UCrowdyAuthentication::NoteAccessRefused(const FString& ErrorCode, const FString& Message, const FString& Until)
{
	if (!CrowdyCppIsAccessRefusalCode(ErrorCode))
	{
		return false;
	}

	// The minimum a mint enforces can be higher than the one a recorded age passed.
	if (ErrorCode.Equals(CrowdyCppAgeRequirementNotMetCode, ESearchCase::CaseSensitive))
	{
		LockAgeEntry();
	}

	bAccessRefused = true;
	CancelProactiveRefresh();
	UE_LOG(LogCrowdyServices, Warning, TEXT("[CrowdyAuth] Access refused (%s)%s%s; sign-in and token rotation stop."),
		*ErrorCode, Until.IsEmpty() ? TEXT("") : TEXT(" until "), *Until);
	if (GameSession)
	{
		GameSession->SetAccessEnded(Message, Until);
	}
	return true;
}

bool UCrowdyAuthentication::NoteEmailConfirmationRequired(const FString& ErrorCode)
{
	if (!ErrorCode.Equals(CrowdyCppEmailConfirmationRequiredCode, ESearchCase::CaseSensitive))
	{
		return false;
	}
	bEmailConfirmationRequired = true;
	CancelProactiveRefresh();
	UE_LOG(LogCrowdyServices, Warning, TEXT("[CrowdyAuth] The player's email is not confirmed yet; sign-in and token rotation stop."));
	OnEmailConfirmationRequired.Broadcast();
	return true;
}

void UCrowdyAuthentication::RefreshAppToken()
{
	if (!GameSession || bAccessRefused || bEmailConfirmationRequired)
		return;

	if (GameSession->GetGameToken().IsEmpty() && GameSession->GetSessionToken().IsEmpty())
		return;

	if (IsTokenRotationInFlight() || HeldConsentFlow.IsSet())
		return;

	DispatchRefresh();
}

void UCrowdyAuthentication::RecoverExpiredAppToken()
{
	if (!GameSession)
	{
		UE_LOG(LogCrowdyServices, Warning,
			TEXT("[CrowdyAuth] TOKEN_EXPIRED but the SDK is not initialised; the token cannot be re-minted."));
		return;
	}

	if (GameSession->GetSessionToken().IsEmpty())
	{
		UE_LOG(LogCrowdyServices, Warning, TEXT("[CrowdyAuth] TOKEN_EXPIRED but no session token to re-mint from."));
		return;
	}

	if (bAccessRefused || bEmailConfirmationRequired)
	{
		return;
	}

	// The server can emit TOKEN_EXPIRED on every in-flight packet; only one re-mint
	// should be outstanding at a time. A flow held for consent would be refused again.
	if (IsTokenRotationInFlight() || HeldConsentFlow.IsSet())
		return;

	// The realtime server sends TOKEN_EXPIRED unsigned, so anyone on the player's flow can forge one: it is a hint,
	// answered at most once a window.
	const double Now = FPlatformTime::Seconds();
	if (LastExpiryRecoverySeconds > 0.0 && Now - LastExpiryRecoverySeconds < ExpiryRecoveryIntervalSeconds)
	{
		return;
	}
	LastExpiryRecoverySeconds = Now;

	// A refresh naming the current server keeps the player there while the token is still good; only a token that
	// has lapsed fails it, and the re-mint that follows is what moves the connection.
	if (!GameSession->GetGameToken().IsEmpty())
	{
		UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log, TEXT("[CrowdyAuth] TOKEN_EXPIRED: refreshing the app token first."));
		DispatchRefresh();
		return;
	}
	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log, TEXT("[CrowdyAuth] Recovering expired app token (re-mint)."));
	DispatchMint(EAuthFlow::Refresh, FOnAuthSuccess(), FOnAuthError());
}

void UCrowdyAuthentication::RecoverRejectedAppToken()
{
	// The Game API's own answer, which a third party cannot forge, so it is neither paced nor refreshed first.
	if (!GameSession || GameSession->GetSessionToken().IsEmpty() || bAccessRefused || bEmailConfirmationRequired)
	{
		return;
	}
	if (IsTokenRotationInFlight() || HeldConsentFlow.IsSet())
	{
		return;
	}
	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log, TEXT("[CrowdyAuth] The Game API refused the app token; re-minting."));
	DispatchMint(EAuthFlow::Refresh, FOnAuthSuccess(), FOnAuthError());
}

bool UCrowdyAuthentication::IsTokenRotationInFlight() const
{
	// Callers do a check-then-dispatch; that is race-free only because every rotation trigger runs on
	// the game thread (the FTSTicker fires there, and so does the inbound message that reports an
	// expired token). Keep it that way.
	return CppRotationsInFlight > 0;
}

void UCrowdyAuthentication::ScheduleProactiveRefresh(const FString& ExpiresAtIso8601)
{
	CancelProactiveRefresh();

	if (ExpiresAtIso8601.IsEmpty())
		return;

	FDateTime ExpiresAt;
	if (!FDateTime::ParseIso8601(*ExpiresAtIso8601, ExpiresAt))
	{
		UE_LOG(LogCrowdyServices, Warning,
			TEXT("[CrowdyAuth] Could not parse app-token expiry '%s'; proactive refresh disabled."), *ExpiresAtIso8601);
		return;
	}

	// Rotate a minute before expiry; clamp so a near- or past-due expiry still retries
	// soon rather than scheduling in the past.
	constexpr double SafetyMarginSeconds = 60.0;
	const FTimespan Remaining = ExpiresAt - FDateTime::UtcNow();
	double DelaySeconds = Remaining.GetTotalSeconds() - SafetyMarginSeconds;
	DelaySeconds = FMath::Clamp(DelaySeconds, 5.0, 24.0 * 60.0 * 60.0);

	ArmRotationTimer(DelaySeconds);

	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
		TEXT("[CrowdyAuth] App-token refresh scheduled in %.0fs."), DelaySeconds);
}

void UCrowdyAuthentication::ArmRotationTimer(double DelaySeconds)
{
	CancelProactiveRefresh();

	TWeakObjectPtr<UCrowdyAuthentication> WeakThis(this);
	RefreshTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateLambda([WeakThis](float) -> bool
		{
			if (UCrowdyAuthentication* Self = WeakThis.Get())
			{
				Self->RefreshTickerHandle.Reset();
				Self->RefreshAppToken();
			}
			return false; // one-shot
		}), static_cast<float>(DelaySeconds));
}

void UCrowdyAuthentication::ScheduleRotationRetry(const TCHAR* Reason)
{
	// Deinitialize releases this before it cancels the timer, so a completion arriving during teardown cannot arm a
	// new one here.
	if (!LiveSessionToken.IsValid())
	{
		return;
	}

	if (RotationRetriesUsed >= MaxRotationRetries)
	{
		// Retrying past this would keep a permanent failure invisible. The token is left to lapse; the server then
		// reports it expired and the reactive re-mint takes over.
		UE_LOG(LogCrowdyServices, Warning,
			TEXT("[CrowdyAuth] App-token rotation still failing after %d attempts (%s); leaving the token to expire."),
			RotationRetriesUsed, Reason);
		return;
	}

	++RotationRetriesUsed;
	ArmRotationTimer(RotationRetrySeconds);

	UE_LOG(LogCrowdyServices, Warning,
		TEXT("[CrowdyAuth] App-token rotation retry %d of %d in %.0fs (%s)."),
		RotationRetriesUsed, MaxRotationRetries, RotationRetrySeconds, Reason);
}

void UCrowdyAuthentication::CancelProactiveRefresh()
{
	if (RefreshTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(RefreshTickerHandle);
		RefreshTickerHandle.Reset();
	}
}

// The SESSION token is the long-lived, mint-capable credential, so it is encrypted at rest with
// DPAPI (per-user) rather than written to a plaintext SaveGame slot. The save object is serialized
// to a byte blob and that blob is encrypted; the schema (UCrowdyAuthSaveGame) is unchanged so the
// fields stay extensible.

FString UCrowdyAuthentication::GetInstanceSuffix() const
{
#if WITH_DEV_AUTOMATION_TESTS
	if (!InstanceSuffixForTest.IsEmpty())
	{
		return InstanceSuffixForTest;
	}
#endif

	// Under editor PIE each client runs in its own GameInstance but shares ProjectSavedDir with the
	// others, so an unsuffixed vault would be read/written by every window and all would restore the
	// same account. PIEInstance is the per-client discriminator. Every other process uses -crowdysession,
	// or no suffix when the switch is absent.
	if (GIsEditor)
	{
		if (const UGameInstance* GI = GetGameInstance())
		{
			if (const FWorldContext* Ctx = GI->GetWorldContext())
			{
				if (Ctx->WorldType == EWorldType::PIE)
				{
					return FString::Printf(TEXT(".pie%d"), Ctx->PIEInstance);
				}
			}
		}
	}

	// Resolved once: the command line is fixed for the process and a refused name must warn once, not per save.
	static const FString SwitchSuffix = []()
	{
		bool bRefused = false;
		const FString Suffix = CrowdySessionSuffixFromCommandLine(FCommandLine::Get(), &bRefused);
		if (bRefused)
		{
			UE_LOG(LogCrowdyServices, Warning,
				TEXT("[CrowdyAuth] Ignoring -crowdysession: the name must be 1 to 32 characters of A-Z a-z 0-9 - _. Using a separate session, not the default one."));
		}
		return Suffix;
	}();
	return SwitchSuffix;
}

// DPAPI-encrypted session vault. Holds only the long-lived, mint-capable SESSION token;
// the short-lived app token is never written to disk.
FString UCrowdyAuthentication::GetAuthVaultPath() const
{
	return FPaths::ProjectSavedDir() / FString::Printf(TEXT("CrowdySDK/session%s.bin"), *GetInstanceSuffix());
}

FString UCrowdyAuthentication::GetLegacyAuthSlotName() const
{
	return LegacyAuthSlotBase + GetInstanceSuffix();
}

namespace
{
	FString CurrentAuthBackend()
	{
		const UCrowdySDKDeveloperSettings* Settings = GetDefault<UCrowdySDKDeveloperSettings>();
		FString Backend = Settings ? Settings->GetDiscoveryUrl().TrimStartAndEnd().ToLower() : FString();
		while (Backend.RemoveFromEnd(TEXT("/")))
		{
		}
		// An empty stamp means a save from an older SDK, so an unset address gets a stamp of its own.
		return Backend.IsEmpty() ? TEXT("unset") : Backend;
	}

	// A save from an older SDK carries no backend and is accepted.
	bool IsSaveForCurrentBackend(const UCrowdyAuthSaveGame* Save)
	{
		return Save->Backend.IsEmpty() || Save->Backend == CurrentAuthBackend();
	}
}

UCrowdyAuthSaveGame* UCrowdyAuthentication::LoadVaultSave() const
{
	// Preferred: the DPAPI-encrypted vault.
	TArray<uint8> Blob;
	if (FCrowdySecretFile::LoadBytes(GetAuthVaultPath(), Blob))
	{
		if (UCrowdyAuthSaveGame* Save = Cast<UCrowdyAuthSaveGame>(UGameplayStatics::LoadGameFromMemory(Blob)))
		{
			return IsSaveForCurrentBackend(Save) ? Save : nullptr;
		}
	}

	// Fallback: a legacy plaintext slot, so a returning user is not forced to sign in again. The
	// next SaveSession (the mint pipeline persists immediately) re-writes it encrypted and scrubs
	// the plaintext copy.
	const FString LegacySlot = GetLegacyAuthSlotName();
	if (UGameplayStatics::DoesSaveGameExist(LegacySlot, AuthUserIndex))
	{
		if (UCrowdyAuthSaveGame* Save = Cast<UCrowdyAuthSaveGame>(
			UGameplayStatics::LoadGameFromSlot(LegacySlot, AuthUserIndex)))
		{
			return IsSaveForCurrentBackend(Save) ? Save : nullptr;
		}
	}

	return nullptr;
}

bool UCrowdyAuthentication::HasSavedSession() const
{
	const UCrowdyAuthSaveGame* Save = LoadVaultSave();
	return Save && !Save->SessionToken.IsEmpty();
}

bool UCrowdyAuthentication::IsSignedIn() const
{
	if (!GameSession)
	{
		return false;
	}

	// The app-scoped token is written only when the mint pipeline completes and is never persisted, so it is what
	// separates a live authenticated instance from a stored credential or a sign-in that failed after its identity
	// token was already stored.
	return GameSession->GetUserID() != 0 && !GameSession->GetGameToken().IsEmpty();
}

bool UCrowdyAuthentication::RestoreSession(FOnAuthSuccess OnSuccess, FOnAuthError OnError)
{
	const UCrowdyAuthSaveGame* Save = LoadVaultSave();

	if (!Save || Save->SessionToken.IsEmpty())
	{
		const FString Msg = TEXT("No saved session found");
		OnError.ExecuteIfBound(Msg);
		OnSessionRestoreFailed.Broadcast(Msg);
		return false;
	}

	UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
		TEXT("[CrowdyAuth] Restoring session. UserID=%lld"), Save->UserID);

	++PendingSignIns;
	FailHeldConsentFlow(HeldFlowSupersededMessage);

	// Restore re-mints a fresh app token from the persisted session token, then the
	// SDK requests UDP access, the same path as a fresh sign-in.
	BeginMintPipeline(Save->SessionToken, Save->SessionGameTokenID, Save->UserID, EAuthFlow::Restore, OnSuccess, OnError);
	return true;
}

void UCrowdyAuthentication::ClearSavedSession()
{
	// Zeroed before any caller is answered, so a handler that starts a new sign-in is counted.
	++SignInGeneration;
	LastExpiryRecoverySeconds = 0.0;
	StaleSignInMessage = SignedOutMessage;
	PendingSignIns = 0;
	bPendingSignInSavedSession = false;
	LiveSignIn.Reset();
	PendingSave.Reset();
	CancelProactiveRefresh();

	// A browser sign-in armed for the account that signed out must not complete into the next one.
	bLoopbackFlowPending = false;
	if (LoopbackServer.IsValid())
	{
		LoopbackServer->Stop();
	}

	DeleteSavedSessionFiles();

	// Last, so a handler that signs in again finds the credential already gone.
	FailHeldConsentFlow(TEXT("Signed out before the player answered."));
}

void UCrowdyAuthentication::DeleteSavedSessionFiles()
{
	FCrowdySecretFile::Delete(GetAuthVaultPath());

	// Also remove any legacy plaintext slot so the credential is fully forgotten.
	const FString LegacySlot = GetLegacyAuthSlotName();
	if (UGameplayStatics::DoesSaveGameExist(LegacySlot, AuthUserIndex))
	{
		UGameplayStatics::DeleteGameInSlot(LegacySlot, AuthUserIndex);
	}
}

void UCrowdyAuthentication::SaveSession(const FString& SessionToken, int64 SessionGameTokenID, int64 UserID) const
{
	UCrowdyAuthSaveGame* Save = Cast<UCrowdyAuthSaveGame>(
		UGameplayStatics::CreateSaveGameObject(UCrowdyAuthSaveGame::StaticClass()));
	if (!Save) return;

	Save->SessionToken       = SessionToken;
	Save->SessionGameTokenID = SessionGameTokenID;
	Save->UserID             = UserID;
	Save->Backend            = CurrentAuthBackend();

	// Serialize to a blob, then DPAPI-encrypt it at rest. The SESSION token must never sit on disk
	// in the clear: it mints app tokens and is long-lived.
	TArray<uint8> Blob;
	const bool bSaved = UGameplayStatics::SaveGameToMemory(Save, Blob)
		&& FCrowdySecretFile::SaveBytes(GetAuthVaultPath(), Blob);

	if (bSaved)
	{
		UE_CLOG(CrowdyServicesTrace::Services(), LogCrowdyServices, Log,
			TEXT("[CrowdyAuth] Saved encrypted session vault. UserID=%lld"), UserID);

		// Scrub any legacy plaintext slot only once the encrypted copy is safely written, so a
		// write failure never destroys the user's only persisted session.
		const FString LegacySlot = GetLegacyAuthSlotName();
		if (UGameplayStatics::DoesSaveGameExist(LegacySlot, AuthUserIndex))
		{
			UGameplayStatics::DeleteGameInSlot(LegacySlot, AuthUserIndex);
		}
	}
	else
	{
		UE_LOG(LogCrowdyServices, Warning, TEXT("[CrowdyAuth] Failed to write encrypted session vault."));
	}
}
