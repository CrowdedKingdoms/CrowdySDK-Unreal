#include "CrowdyAuthTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CrowdyCppClient.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "Subsystem/CrowdyAuthentication.h"
#include "Subsystem/CrowdyGameSession.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	constexpr EAutomationTestFlags BlockedTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	const TCHAR* const BlockedAnswer = TEXT(
		"{\"errors\":[{\"message\":\"This account is blocked.\","
		"\"extensions\":{\"code\":\"ACCOUNT_BLOCKED\",\"blockedUntil\":\"2026-12-01T00:00:00Z\"}}],\"data\":null}");

	const TCHAR* const SuspendedAnswer = TEXT(
		"{\"errors\":[{\"message\":\"Your access to this app is suspended.\","
		"\"extensions\":{\"code\":\"ACCESS_SUSPENDED\",\"suspendedUntil\":\"2026-11-01T00:00:00Z\"}}],\"data\":null}");

	const TCHAR* const RevokedAnswer = TEXT(
		"{\"errors\":[{\"message\":\"Your access to this app was revoked.\",\"extensions\":{\"code\":\"ACCESS_REVOKED\"}}],\"data\":null}");

	const TCHAR* const NotGrantedAnswer = TEXT(
		"{\"errors\":[{\"message\":\"You have no access to this app.\",\"extensions\":{\"code\":\"ACCESS_NOT_GRANTED\"}}],\"data\":null}");

	const TCHAR* const OtherRefusalAnswer = TEXT(
		"{\"errors\":[{\"message\":\"Not allowed.\",\"extensions\":{\"code\":\"FORBIDDEN\"}}],\"data\":null}");

	// Far-out expiry so the rotation timer a successful mint arms cannot fire during a test.
	const TCHAR* const BlockedMintAnswer = TEXT(
		"{\"data\":{\"mintAppToken\":{\"token\":\"app-xyz\",\"gameTokenId\":\"5150\",\"appId\":\"31337\","
		"\"expiresAt\":\"2099-01-01T00:00:00Z\",\"gameApiUrl\":\"https://game.test\","
		"\"gameApiWsUrl\":\"wss://game.test\",\"launchUrl\":\"https://launch.test\"}}}");

	/** An authentication subsystem with a stored session token, whose first answers are scripted to be blocked. */
	struct FBlockedRig
	{
		TStrongObjectPtr<UGameInstance> Instance;
		TStrongObjectPtr<UCrowdyAuthentication> Auth;
		TStrongObjectPtr<UCrowdyGameSession> Session;
		TStrongObjectPtr<UCrowdyAuthTestListener> Listener;
		TSharedPtr<FCrowdyCppClient> Client;

		explicit FBlockedRig(int32 BlockedAnswers, const TCHAR* Answer = BlockedAnswer)
			: Instance(NewObject<UGameInstance>(GetTransientPackage(), NAME_None, RF_Transient))
			, Auth(NewObject<UCrowdyAuthentication>(Instance.Get()))
			, Session(NewObject<UCrowdyGameSession>(Instance.Get()))
			, Listener(NewObject<UCrowdyAuthTestListener>(GetTransientPackage(), NAME_None, RF_Transient))
			, Client(FCrowdyCppClient::MakeForTest(BlockedMintAnswer, 200))
		{
			if (!Client.IsValid())
			{
				return;
			}

			TArray<TPair<int32, FString>> Script;
			for (int32 Index = 0; Index < BlockedAnswers; ++Index)
			{
				Script.Emplace(403, FString(Answer));
			}
			Client->SetTestResponseScript(MoveTemp(Script));
			Client->SetManagementToken(TEXT("session-abc"));
			Client->SetGameToken(TEXT("app-old"));

			Session->SetAppID(31337);
			Session->SetUserID(7781);
			Session->SetSessionToken(TEXT("session-abc"));
			Session->SetGameToken(TEXT("app-old"));
			Auth->InitializeForTest(Client, Session.Get());

			Session->OnAccessEnded.AddDynamic(Listener.Get(), &UCrowdyAuthTestListener::HandleAccessEnded);
			Auth->OnLogin.AddDynamic(Listener.Get(), &UCrowdyAuthTestListener::HandleLogin);
			Auth->OnLoginFailed.AddDynamic(Listener.Get(), &UCrowdyAuthTestListener::HandleLoginFailed);
		}

		~FBlockedRig()
		{
			Auth->Deinitialize();
		}

		void Drain()
		{
			for (int32 Pass = 0; Client && Pass < 8 && Client->NumPendingRequests() > 0; ++Pass)
			{
				Client->Poll();
			}
		}

		void Mint()
		{
			FOnAuthSuccess OnSuccess;
			OnSuccess.BindDynamic(Listener.Get(), &UCrowdyAuthTestListener::HandleFlowSuccess);
			FOnAuthError OnError;
			OnError.BindDynamic(Listener.Get(), &UCrowdyAuthTestListener::HandleFlowError);
			Auth->MintForTest(OnSuccess, OnError);
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccountBlockedSessionBroadcastsOnceTest,
	"CrowdySDK.Auth.AccountBlocked.SessionBroadcastsOnce", BlockedTestFlags)

bool FCrowdyAccountBlockedSessionBroadcastsOnceTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage(), NAME_None, RF_Transient));
	const TStrongObjectPtr<UCrowdyGameSession> Session(NewObject<UCrowdyGameSession>(Instance.Get()));
	const TStrongObjectPtr<UCrowdyAuthTestListener> Listener(
		NewObject<UCrowdyAuthTestListener>(GetTransientPackage(), NAME_None, RF_Transient));
	Session->OnAccessEnded.AddDynamic(Listener.Get(), &UCrowdyAuthTestListener::HandleAccessEnded);

	TestFalse(TEXT("a new session has not lost access"), Session->HasAccessEnded());

	Session->SetAccessEnded(TEXT("suspended"), TEXT("2026-12-01T00:00:00Z"));
	Session->SetAccessEnded(TEXT("something else"), FString());
	TestTrue(TEXT("the access has ended"), Session->HasAccessEnded());
	TestEqual(TEXT("it is announced once"), Listener->AccessEndedReasons.Num(), 1);
	TestEqual(TEXT("with the first reason"), Session->GetAccessEndedReason(), TEXT("suspended"));
	TestEqual(TEXT("and the first end time"), Session->GetAccessBlockedUntil(), TEXT("2026-12-01T00:00:00Z"));
	TestEqual(TEXT("the listener heard the end time too"),
		Listener->AccessEndedBlockedUntils.Num() == 1 ? Listener->AccessEndedBlockedUntils[0] : FString(),
		TEXT("2026-12-01T00:00:00Z"));

	Session->ClearAccessEnded();
	TestFalse(TEXT("clearing forgets it"), Session->HasAccessEnded());
	TestTrue(TEXT("and the reason"), Session->GetAccessEndedReason().IsEmpty());
	TestTrue(TEXT("and the end time"), Session->GetAccessBlockedUntil().IsEmpty());

	Session->SetAccessEnded(TEXT("revoked"), FString());
	TestEqual(TEXT("after a clear it is announced again"), Listener->AccessEndedReasons.Num(), 2);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccountBlockedLateEndIsAnnouncedTest,
	"CrowdySDK.Auth.AccountBlocked.LateEndIsAnnounced", BlockedTestFlags)

bool FCrowdyAccountBlockedLateEndIsAnnouncedTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage(), NAME_None, RF_Transient));
	const TStrongObjectPtr<UCrowdyGameSession> Session(NewObject<UCrowdyGameSession>(Instance.Get()));
	const TStrongObjectPtr<UCrowdyAuthTestListener> Listener(
		NewObject<UCrowdyAuthTestListener>(GetTransientPackage(), NAME_None, RF_Transient));
	Session->OnAccessEnded.AddDynamic(Listener.Get(), &UCrowdyAuthTestListener::HandleAccessEnded);

	Session->SetAccessEnded(TEXT("access ended: blocked"), FString());
	Session->SetAccessEnded(TEXT("This account is blocked."), TEXT("2026-12-01T00:00:00Z"));
	TestEqual(TEXT("the end time is announced once more"), Listener->AccessEndedReasons.Num(), 2);
	TestEqual(TEXT("and kept"), Session->GetAccessBlockedUntil(), TEXT("2026-12-01T00:00:00Z"));
	TestEqual(TEXT("with the block's reason"), Session->GetAccessEndedReason(), TEXT("This account is blocked."));
	TestEqual(TEXT("the listener heard the end time"),
		Listener->AccessEndedBlockedUntils.Num() == 2 ? Listener->AccessEndedBlockedUntils[1] : FString(),
		TEXT("2026-12-01T00:00:00Z"));

	Session->SetAccessEnded(TEXT("again"), TEXT("2027-01-01T00:00:00Z"));
	TestEqual(TEXT("a later end time is not announced"), Listener->AccessEndedReasons.Num(), 2);
	TestEqual(TEXT("nor kept"), Session->GetAccessBlockedUntil(), TEXT("2026-12-01T00:00:00Z"));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccountBlockedBridgeCarriesTheBlockTest,
	"CrowdySDK.Auth.AccountBlocked.BridgeCarriesTheBlock", BlockedTestFlags)

bool FCrowdyAccountBlockedBridgeCarriesTheBlockTest::RunTest(const FString& Parameters)
{
	const TSharedPtr<FCrowdyCppClient> Client = FCrowdyCppClient::MakeForTest(BlockedAnswer, 403);
	if (!TestTrue(TEXT("the scripted client was built"), Client.IsValid()))
	{
		return false;
	}

	FCrowdyCppAuthResult SignIn;
	Client->SignInWithPassword(TEXT("a@example.test"), TEXT("p"), [&SignIn](FCrowdyCppAuthResult Result) { SignIn = MoveTemp(Result); });
	Client->Poll();
	TestFalse(TEXT("the blocked sign-in fails"), SignIn.bOk);
	TestEqual(TEXT("with the server's code"), SignIn.ErrorCode, FString(CrowdyCppAccountBlockedCode));
	TestEqual(TEXT("its message"), SignIn.ErrorMessage, TEXT("This account is blocked."));
	TestEqual(TEXT("and the end of the block"), SignIn.BlockedUntil, TEXT("2026-12-01T00:00:00Z"));

	FCrowdyCppAppTokenResult Minted;
	Client->MintAppToken(31337, [&Minted](FCrowdyCppAppTokenResult Result) { Minted = MoveTemp(Result); });
	Client->Poll();
	TestFalse(TEXT("the blocked mint fails"), Minted.bOk);
	TestEqual(TEXT("with the server's code"), Minted.ErrorCode, FString(CrowdyCppAccountBlockedCode));
	TestEqual(TEXT("and the end of the block"), Minted.BlockedUntil, TEXT("2026-12-01T00:00:00Z"));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccountBlockedMintReachesTheSessionTest,
	"CrowdySDK.Auth.AccountBlocked.MintReachesTheSession", BlockedTestFlags)

bool FCrowdyAccountBlockedMintReachesTheSessionTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(1);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	Rig.Mint();
	Rig.Drain();

	TestTrue(TEXT("the session lost access"), Rig.Session->HasAccessEnded());
	TestEqual(TEXT("announced once"), Rig.Listener->AccessEndedReasons.Num(), 1);
	TestEqual(TEXT("with the server's message"), Rig.Session->GetAccessEndedReason(), TEXT("This account is blocked."));
	TestEqual(TEXT("and the end of the block"), Rig.Session->GetAccessBlockedUntil(), TEXT("2026-12-01T00:00:00Z"));
	TestEqual(TEXT("the sign-in failed with the same reason"),
		Rig.Listener->FlowErrors.Num() == 1 ? Rig.Listener->FlowErrors[0] : FString(), TEXT("This account is blocked."));
	TestEqual(TEXT("and announced it"), Rig.Listener->LoginFailures.Num(), 1);
	TestEqual(TEXT("it did not succeed"), Rig.Listener->FlowSuccesses, 0);
	TestEqual(TEXT("and nothing is retried"), Rig.Client->NumPendingRequests(), 0);
	TestFalse(TEXT("no rotation is armed"), Rig.Auth->IsRotationTimerArmedForTest());

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccountBlockedRefreshDoesNotRetryTest,
	"CrowdySDK.Auth.AccountBlocked.RefreshDoesNotRetry", BlockedTestFlags)

bool FCrowdyAccountBlockedRefreshDoesNotRetryTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(1);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	Rig.Auth->RefreshAppToken();
	Rig.Drain();

	TestTrue(TEXT("the session lost access"), Rig.Session->HasAccessEnded());
	TestEqual(TEXT("with the end of the block"), Rig.Session->GetAccessBlockedUntil(), TEXT("2026-12-01T00:00:00Z"));
	FString Body;
	Rig.Client->GetLastTestRequestBody(Body);
	TestFalse(TEXT("no re-mint followed the refusal"), Body.Contains(TEXT("mintAppToken")));
	TestEqual(TEXT("nothing is pending"), Rig.Client->NumPendingRequests(), 0);
	TestFalse(TEXT("no rotation retry is armed"), Rig.Auth->IsRotationTimerArmedForTest());
	TestEqual(TEXT("no retry was spent"), Rig.Auth->GetRotationRetriesUsedForTest(), 0);
	TestEqual(TEXT("the background refresh reported no failure"), Rig.Listener->LoginFailures.Num(), 0);

	Rig.Auth->RefreshAppToken();
	Rig.Auth->RecoverExpiredAppToken();
	TestEqual(TEXT("later rotation triggers send nothing"), Rig.Client->NumPendingRequests(), 0);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccountBlockedSignInClearsItTest,
	"CrowdySDK.Auth.AccountBlocked.SignInClearsIt", BlockedTestFlags)

bool FCrowdyAccountBlockedSignInClearsItTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(1);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	Rig.Mint();
	Rig.Drain();
	if (!TestTrue(TEXT("the session lost access"), Rig.Session->HasAccessEnded()))
	{
		return false;
	}

	Rig.Mint();
	Rig.Drain();

	TestEqual(TEXT("the second sign-in succeeded"), Rig.Listener->FlowSuccesses, 1);
	TestFalse(TEXT("so the session has access again"), Rig.Session->HasAccessEnded());
	TestTrue(TEXT("with no reason left"), Rig.Session->GetAccessEndedReason().IsEmpty());
	TestTrue(TEXT("and no end time"), Rig.Session->GetAccessBlockedUntil().IsEmpty());

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccessRefusalBridgeCarriesItTest,
	"CrowdySDK.Auth.AccessRefused.BridgeCarriesTheRefusal", BlockedTestFlags)

bool FCrowdyAccessRefusalBridgeCarriesItTest::RunTest(const FString& Parameters)
{
	const TPair<const TCHAR*, const TCHAR*> Cases[] = {
		{ SuspendedAnswer, CrowdyCppAccessSuspendedCode }, { RevokedAnswer, CrowdyCppAccessRevokedCode },
		{ NotGrantedAnswer, CrowdyCppAccessNotGrantedCode } };
	for (const TPair<const TCHAR*, const TCHAR*>& Case : Cases)
	{
		const TSharedPtr<FCrowdyCppClient> Client = FCrowdyCppClient::MakeForTest(Case.Key, 403);
		if (!TestTrue(TEXT("the scripted client was built"), Client.IsValid()))
		{
			return false;
		}
		FCrowdyCppAppTokenResult Minted;
		Client->MintAppToken(31337, [&Minted](FCrowdyCppAppTokenResult Result) { Minted = MoveTemp(Result); });
		Client->Poll();
		TestFalse(FString::Printf(TEXT("%s: the mint fails"), Case.Value), Minted.bOk);
		TestEqual(FString::Printf(TEXT("%s: with the server's code"), Case.Value), Minted.ErrorCode, FString(Case.Value));
		TestTrue(FString::Printf(TEXT("%s: and its message"), Case.Value), Minted.ErrorMessage.StartsWith(TEXT("You")));
		TestEqual(FString::Printf(TEXT("%s: the end of a suspension, else nothing"), Case.Value), Minted.BlockedUntil,
			Case.Key == SuspendedAnswer ? FString(TEXT("2026-11-01T00:00:00Z")) : FString());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccessRefusalRefreshEndsAccessTest,
	"CrowdySDK.Auth.AccessRefused.RefreshEndsAccess", BlockedTestFlags)

bool FCrowdyAccessRefusalRefreshEndsAccessTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(1, SuspendedAnswer);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	Rig.Auth->RefreshAppToken();
	Rig.Drain();

	TestTrue(TEXT("a suspension found by the refresh ends the session's access"), Rig.Session->HasAccessEnded());
	TestEqual(TEXT("announced once"), Rig.Listener->AccessEndedReasons.Num(), 1);
	TestEqual(TEXT("with the server's message"), Rig.Session->GetAccessEndedReason(), TEXT("Your access to this app is suspended."));
	TestEqual(TEXT("and when it lifts"), Rig.Session->GetAccessBlockedUntil(), TEXT("2026-11-01T00:00:00Z"));
	TestFalse(TEXT("no rotation retry is armed"), Rig.Auth->IsRotationTimerArmedForTest());
	TestEqual(TEXT("no retry was spent"), Rig.Auth->GetRotationRetriesUsedForTest(), 0);

	Rig.Auth->RefreshAppToken();
	Rig.Auth->RecoverExpiredAppToken();
	TestEqual(TEXT("later rotation triggers send nothing"), Rig.Client->NumPendingRequests(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccessRefusalSignInEndsAccessTest,
	"CrowdySDK.Auth.AccessRefused.SignInEndsAccess", BlockedTestFlags)

bool FCrowdyAccessRefusalSignInEndsAccessTest::RunTest(const FString& Parameters)
{
	for (const TCHAR* Answer : { RevokedAnswer, NotGrantedAnswer })
	{
		FBlockedRig Rig(1, Answer);
		if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
		{
			return false;
		}
		Rig.Mint();
		Rig.Drain();
		TestTrue(TEXT("a refused mint ends the session's access"), Rig.Session->HasAccessEnded());
		TestTrue(TEXT("with no end time"), Rig.Session->GetAccessBlockedUntil().IsEmpty());
		TestEqual(TEXT("the sign-in fails"), Rig.Listener->LoginFailures.Num(), 1);
		TestEqual(TEXT("and nothing is retried"), Rig.Client->NumPendingRequests(), 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAccessRefusalOtherRefusalRetriesTest,
	"CrowdySDK.Auth.AccessRefused.OtherRefusalStillRetries", BlockedTestFlags)

bool FCrowdyAccessRefusalOtherRefusalRetriesTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(1, OtherRefusalAnswer);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	Rig.Auth->RefreshAppToken();
	Rig.Drain();

	TestFalse(TEXT("an ordinary refusal does not end the access"), Rig.Session->HasAccessEnded());
	TestTrue(TEXT("and the rotation retries"), Rig.Auth->IsRotationTimerArmedForTest());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRuntimeGateAnswerWithNoGateClearsPauseTest,
	"CrowdySDK.Auth.RuntimeGate.AnswerWithNoGateClearsPause", BlockedTestFlags)

bool FCrowdyRuntimeGateAnswerWithNoGateClearsPauseTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(0);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	const auto MintAnswerWith = [](const TCHAR* Gate)
	{
		return FString::Printf(
			TEXT("{\"data\":{\"mintAppToken\":{\"token\":\"app-xyz\",\"gameTokenId\":\"5150\",\"appId\":\"31337\","
				"\"expiresAt\":\"2099-01-01T00:00:00Z\",\"gameApiUrl\":\"https://game.test\","
				"\"gameApiWsUrl\":\"wss://game.test\",\"launchUrl\":\"https://launch.test\"%s}}}"), Gate);
	};

	TArray<TPair<int32, FString>> Script;
	Script.Emplace(200, MintAnswerWith(TEXT(",\"runtimeGate\":{\"status\":\"DENIED\",\"reason\":\"x\"}")));
	Script.Emplace(200, MintAnswerWith(TEXT("")));
	Rig.Client->SetTestResponseScript(MoveTemp(Script));

	Rig.Mint();
	Rig.Drain();
	if (!TestTrue(TEXT("a denied gate pauses the app"), Rig.Session->IsAppPaused()))
	{
		return false;
	}

	Rig.Mint();
	Rig.Drain();
	TestFalse(TEXT("a later answer with no gate lifts the pause"), Rig.Session->IsAppPaused());
	TestTrue(TEXT("and its reason"), Rig.Session->GetAppPausedReason().IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRuntimeGateNoGateAnswerKeepsAPauseRaisedElsewhereTest,
	"CrowdySDK.Auth.RuntimeGate.NoGateAnswerKeepsAPauseRaisedElsewhere", BlockedTestFlags)

bool FCrowdyRuntimeGateNoGateAnswerKeepsAPauseRaisedElsewhereTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(0);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	// The reason the realtime connection sets when the server reports the app paused.
	Rig.Session->SetAppPaused(true, TEXT("the app is paused"));

	Rig.Mint();
	Rig.Drain();
	TestTrue(TEXT("a mint with no gate leaves a pause the realtime server raised"), Rig.Session->IsAppPaused());
	TestEqual(TEXT("with its reason"), Rig.Session->GetAppPausedReason(), TEXT("the app is paused"));
	return true;
}

// TOKEN_EXPIRED arrives unsigned, so it is answered with a refresh that names the current server (which keeps the
// player there while the token is good) at most once every 30 s; only the refresh failing re-mints.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyTokenExpiredRefreshesFirstTest,
	"CrowdySDK.Auth.TokenExpiredRefreshesFirstAndIsPaced", BlockedTestFlags)

bool FCrowdyTokenExpiredRefreshesFirstTest::RunTest(const FString& Parameters)
{
	FBlockedRig Rig(0);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}

	Rig.Auth->RecoverExpiredAppToken();
	FString Body;
	Rig.Client->GetLastTestRequestBody(Body);
	TestTrue(TEXT("a TOKEN_EXPIRED is answered with a refresh"), Body.Contains(TEXT("refreshAppToken")));
	TestFalse(TEXT("not a re-mint"), Body.Contains(TEXT("mintAppToken")));
	Rig.Drain();

	Rig.Auth->RecoverExpiredAppToken();
	TestEqual(TEXT("a second one inside 30 s sends nothing"), Rig.Client->NumPendingRequests(), 0);

	Rig.Auth->ResetExpiryPacingForTest();
	Rig.Auth->RecoverExpiredAppToken();
	TestEqual(TEXT("one after the window is answered again"), Rig.Client->NumPendingRequests(), 1);
	Rig.Drain();

	Rig.Auth->ClearSavedSession();
	Rig.Session->SetSessionToken(TEXT("session-abc"));
	Rig.Session->SetGameToken(TEXT("app-old"));
	Rig.Auth->RecoverExpiredAppToken();
	TestEqual(TEXT("a sign-out forgets the window, so the next player's first one is answered"),
		Rig.Client->NumPendingRequests(), 1);
	Rig.Drain();
	return true;
}

// A refresh refused for its bearer says nothing about the currentServer argument, so repeated expiries never stop
// later refreshes from naming the server; the Game API's own refusal of the token re-mints at once, unpaced.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyTokenExpiredKeepsNamingTheServerTest,
	"CrowdySDK.Auth.TokenExpiredKeepsNamingTheServer", BlockedTestFlags)

bool FCrowdyTokenExpiredKeepsNamingTheServerTest::RunTest(const FString& Parameters)
{
	const TCHAR* const LapsedAnswer = TEXT(
		"{\"errors\":[{\"message\":\"Token expired.\",\"extensions\":{\"code\":\"UNAUTHENTICATED\"}}],\"data\":null}");
	FBlockedRig Rig(0);
	if (!TestTrue(TEXT("the scripted client was built"), Rig.Client.IsValid()))
	{
		return false;
	}
	Rig.Session->SetReplicationServer(TEXT("10.0.0.5"), 7000);
	AddExpectedMessage(TEXT("refreshAppToken failed"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0, false);
	for (int32 Expiry = 0; Expiry < 3; ++Expiry)
	{
		Rig.Client->SetTestResponseScript({TPair<int32, FString>(401, FString(LapsedAnswer))});
		Rig.Auth->ResetExpiryPacingForTest();
		Rig.Auth->RecoverExpiredAppToken();
		FString Body;
		Rig.Client->GetLastTestRequestBody(Body);
		TestTrue(TEXT("each expiry's refresh names the current server"), Body.Contains(TEXT("10.0.0.5")));
		Rig.Drain();
	}
	TestFalse(TEXT("bearer refusals never stop naming the server"), Rig.Auth->IsServerNamingDisabledForTest());

	// An API that refuses the argument itself does stop it, after two refusals in a row.
	const TCHAR* const ArgumentRefused = TEXT(
		"{\"errors\":[{\"message\":\"Unknown argument currentServer.\",\"extensions\":{\"code\":\"GRAPHQL_VALIDATION_FAILED\"}}],\"data\":null}");
	for (int32 Refusal = 0; Refusal < 2; ++Refusal)
	{
		TestFalse(TEXT("fewer than two argument refusals keep naming the server"), Rig.Auth->IsServerNamingDisabledForTest());
		Rig.Client->SetTestResponseScript({TPair<int32, FString>(400, FString(ArgumentRefused))});
		Rig.Auth->RefreshAppToken();
		Rig.Drain();
	}
	TestTrue(TEXT("two argument refusals stop naming the server"), Rig.Auth->IsServerNamingDisabledForTest());
	Rig.Client->SetTestResponseScript({TPair<int32, FString>(400, FString(ArgumentRefused))});
	Rig.Auth->RefreshAppToken();
	TestEqual(TEXT("the next refresh is sent"), Rig.Client->NumPendingRequests(), 1);
	FString Unnamed;
	Rig.Client->GetLastTestRequestBody(Unnamed);
	TestTrue(TEXT("as a refresh"), Unnamed.Contains(TEXT("refreshAppToken")));
	TestFalse(TEXT("and it leaves the server out"), Unnamed.Contains(TEXT("10.0.0.5")));
	Rig.Drain();

	Rig.Auth->RecoverExpiredAppToken();
	TestEqual(TEXT("inside the window a realtime TOKEN_EXPIRED sends nothing"), Rig.Client->NumPendingRequests(), 0);
	Rig.Auth->RecoverRejectedAppToken();
	TestEqual(TEXT("but the Game API's own refusal is answered at once"), Rig.Client->NumPendingRequests(), 1);
	FString Body;
	Rig.Client->GetLastTestRequestBody(Body);
	TestTrue(TEXT("with a re-mint"), Body.Contains(TEXT("mintAppToken")));
	Rig.Drain();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
