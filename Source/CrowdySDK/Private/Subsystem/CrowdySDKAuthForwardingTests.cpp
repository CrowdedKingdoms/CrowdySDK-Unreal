#include "CrowdySDKAuthForwardingTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CrowdyCppReplication.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "Subsystem/CrowdyAuthentication.h"
#include "Subsystem/CrowdySDKSubsystem.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

// The subsystem and the authentication subsystem here are bare objects (never initialised), so the test drives the
// delegate itself rather than a real restore, which would read the saved session on disk.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdySDKSessionRestoreFailureReachesOnLoginTest,
	"CrowdySDK.SDK.SessionRestoreFailureReachesOnLogin",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FCrowdySDKSessionRestoreFailureReachesOnLoginTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage()));
	UCrowdySDKSubsystem* Sdk = NewObject<UCrowdySDKSubsystem>(Instance.Get());
	UCrowdyAuthentication* Auth = NewObject<UCrowdyAuthentication>(Instance.Get());
	const TStrongObjectPtr<UCrowdySDKLoginRecorder> Recorder(
		NewObject<UCrowdySDKLoginRecorder>(GetTransientPackage(), NAME_None, RF_Transient));

	Sdk->OnLogin.AddDynamic(Recorder.Get(), &UCrowdySDKLoginRecorder::HandleLogin);
	Sdk->BindAuthenticationForTest(Auth);

	Auth->OnSessionRestoreFailed.Broadcast(TEXT("No saved session found"));
	Auth->OnSessionRestoreFailed.Broadcast(TEXT("The session expired"));

	if (!TestEqual(TEXT("each failure reaches OnLogin"), Recorder->Messages.Num(), 2))
	{
		return false;
	}

	TestFalse(TEXT("as a failed login"), Recorder->Successes[0] || Recorder->Successes[1]);
	TestEqual(TEXT("with the missing session's message"), Recorder->Messages[0], TEXT("No saved session found"));
	TestEqual(TEXT("and the expired one's"), Recorder->Messages[1], TEXT("The session expired"));
	return true;
}

// A failed connect is told once with the platform's code and wait, kept for Get Last Connect Failure, and forgotten
// once a connection comes up. The replication subsystem's own failure reaches this through the seam Initialize binds.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdySDKConnectFailureIsToldAndKeptTest,
	"CrowdySDK.SDK.ConnectFailureIsToldAndKept",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FCrowdySDKConnectFailureIsToldAndKeptTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage()));
	UCrowdySDKSubsystem* Sdk = NewObject<UCrowdySDKSubsystem>(Instance.Get());
	const TStrongObjectPtr<UCrowdySDKConnectFailureRecorder> Recorder(
		NewObject<UCrowdySDKConnectFailureRecorder>(GetTransientPackage(), NAME_None, RF_Transient));
	Sdk->OnConnectFailed.AddDynamic(Recorder.Get(), &UCrowdySDKConnectFailureRecorder::HandleConnectFailed);

	TestEqual(TEXT("before any attempt nothing has failed"), Sdk->GetLastConnectFailure().RetryAfterMs, -1);
	TestTrue(TEXT("and there is no message"), Sdk->GetLastConnectFailure().Message.IsEmpty());

	FCrowdyCppAssignmentFailure Busy;
	Busy.bFailed = true;
	Busy.Code = TEXT("PLATFORM_BUSY");
	Busy.Message = TEXT("The platform is busy.");
	Busy.RetryAfterMs = 2500;
	Busy.bPlatformBusy = true;
	Sdk->HandleConnectFailedForTest(Busy);

	if (!TestEqual(TEXT("a failed connect is told once"), Recorder->Failures.Num(), 1))
	{
		return false;
	}
	const FCrowdyConnectFailure& Told = Recorder->Failures[0];
	TestEqualSensitive(TEXT("with the platform's code"), Told.Code, FString(TEXT("PLATFORM_BUSY")));
	TestEqualSensitive(TEXT("and its message"), Told.Message, FString(TEXT("The platform is busy.")));
	TestEqual(TEXT("and the wait it named"), Told.RetryAfterMs, 2500);
	TestTrue(TEXT("as a busy platform"), Told.bPlatformBusy);

	const FCrowdyConnectFailure Kept = Sdk->GetLastConnectFailure();
	TestTrue(TEXT("and is kept for Get Last Connect Failure"),
		Kept.Code == Told.Code && Kept.RetryAfterMs == 2500 && Kept.bPlatformBusy);

	FCrowdyCppAssignmentFailure Refused;
	Refused.bFailed = true;
	Refused.Code = TEXT("UNAUTHENTICATED");
	Sdk->HandleConnectFailedForTest(Refused);
	TestEqual(TEXT("each failed connect is told"), Recorder->Failures.Num(), 2);
	TestEqual(TEXT("a refusal that named no wait reads -1"), Sdk->GetLastConnectFailure().RetryAfterMs, -1);
	TestFalse(TEXT("and is not a busy platform"), Sdk->GetLastConnectFailure().bPlatformBusy);
	TestFalse(TEXT("and still says something"), Sdk->GetLastConnectFailure().Message.IsEmpty());

	Sdk->HandleConnectedForTest();
	const FCrowdyConnectFailure Cleared = Sdk->GetLastConnectFailure();
	TestTrue(TEXT("a connection that comes up clears it"),
		Cleared.Code.IsEmpty() && Cleared.Message.IsEmpty() && Cleared.RetryAfterMs == -1 && !Cleared.bPlatformBusy);
	TestEqual(TEXT("and tells On Connect Failed nothing"), Recorder->Failures.Num(), 2);

	Sdk->OnConnectFailed.RemoveAll(Recorder.Get());
	return true;
}

// A reconnect after a refusal that named a wait waits it, held to 30 s; with no wait named it goes at once.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdySDKReconnectWaitsTheNamedTimeTest,
	"CrowdySDK.SDK.ReconnectWaitsTheNamedTime",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FCrowdySDKReconnectWaitsTheNamedTimeTest::RunTest(const FString& Parameters)
{
	FCrowdyConnectFailure Busy;
	Busy.bPlatformBusy = true;
	Busy.RetryAfterMs = 2500;
	TestEqual(TEXT("A busy platform's 2.5 s is waited"), UCrowdySDKSubsystem::GetReconnectDelaySecondsForTest(Busy), 2.5f);

	FCrowdyConnectFailure Long = Busy;
	Long.RetryAfterMs = 120000;
	TestEqual(TEXT("A longer wait is held to 30 s"), UCrowdySDKSubsystem::GetReconnectDelaySecondsForTest(Long), 30.f);

	FCrowdyConnectFailure Unnamed;
	TestEqual(TEXT("No wait named reconnects at once"), UCrowdySDKSubsystem::GetReconnectDelaySecondsForTest(Unnamed), 0.f);
	TestEqual(TEXT("Nor does a failure the SDK raised itself"),
		UCrowdySDKSubsystem::GetReconnectDelaySecondsForTest(FCrowdyConnectFailure()), 0.f);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
