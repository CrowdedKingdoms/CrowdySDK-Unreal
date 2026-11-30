#if WITH_DEV_AUTOMATION_TESTS

#include "CrowdyNetTestRecorder.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "Subsystem/CrowdyGameSession.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

// The paused state follows what the last SetAppPaused said: the flag and the reason move together, and saying the same thing again changes nothing.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyGameSessionAppPausedStateTest,
	"CrowdySDK.CrowdyNet.GameSessionAppPausedState",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FCrowdyGameSessionAppPausedStateTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage()));
	if (!TestTrue(TEXT("a game instance was created to own the session"), Instance.IsValid()))
	{
		return false;
	}
	const TStrongObjectPtr<UCrowdyGameSession> Session(NewObject<UCrowdyGameSession>(Instance.Get()));
	if (!TestTrue(TEXT("a session was created"), Session.IsValid()))
	{
		return false;
	}

	TestFalse(TEXT("a new session is not paused"), Session->IsAppPaused());
	TestTrue(TEXT("and has no reason"), Session->GetAppPausedReason().IsEmpty());

	Session->SetAppPaused(true, TEXT("out of funds"));
	TestTrue(TEXT("pausing sets the flag"), Session->IsAppPaused());
	TestEqualSensitive(TEXT("and the reason"), Session->GetAppPausedReason(), FString(TEXT("out of funds")));

	Session->SetAppPaused(true, TEXT("switched off by its owner"));
	TestTrue(TEXT("a new reason keeps it paused"), Session->IsAppPaused());
	TestEqualSensitive(TEXT("and replaces the reason"), Session->GetAppPausedReason(), FString(TEXT("switched off by its owner")));

	Session->SetAppPaused(true, TEXT("Switched off by its owner"));
	TestEqualSensitive(TEXT("a reason differing only in case is a change"), Session->GetAppPausedReason(), FString(TEXT("Switched off by its owner")));

	Session->SetAppPaused(false, FString());
	TestFalse(TEXT("resuming clears the flag"), Session->IsAppPaused());
	TestTrue(TEXT("and the reason"), Session->GetAppPausedReason().IsEmpty());
	return true;
}

// A not-present report is told once when it starts and once when it ends, and a sign-out or an ended access ends it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyGameSessionPresenceStateTest,
	"CrowdySDK.CrowdyNet.GameSessionPresenceState",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FCrowdyGameSessionPresenceStateTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage()));
	const TStrongObjectPtr<UCrowdyGameSession> Session(NewObject<UCrowdyGameSession>(Instance.Get()));
	const TStrongObjectPtr<UCrowdyNetTestRecorder> Recorder(NewObject<UCrowdyNetTestRecorder>());
	Session->OnPresenceChanged.AddDynamic(Recorder.Get(), &UCrowdyNetTestRecorder::HandlePresenceChanged);

	int64 X = -1;
	int64 Y = -1;
	int64 Z = -1;
	TestTrue(TEXT("a new session is present"), Session->IsPresentHere());
	TestFalse(TEXT("and names no chunk"), Session->GetNotPresentChunk(X, Y, Z));

	Session->SetPresence(true, FInt64Vector(1, 2, 3), ECrowdyPresenceChange::Accepted);
	TestEqual(TEXT("an end with no report standing is not told"), Recorder->Presence.Num(), 0);

	Session->SetPresence(false, FInt64Vector(1, 2, 3), ECrowdyPresenceChange::NoAccess);
	TestFalse(TEXT("a report makes the player not present"), Session->IsPresentHere());
	TestTrue(TEXT("and names its chunk"), Session->GetNotPresentChunk(X, Y, Z) && X == 1 && Y == 2 && Z == 3);
	Session->SetPresence(false, FInt64Vector(1, 2, 3), ECrowdyPresenceChange::NoAccess);
	if (TestEqual(TEXT("a report is told once, however often it is made"), Recorder->Presence.Num(), 1))
	{
		const FCrowdyRecordedPresence& Told = Recorder->Presence[0];
		TestTrue(TEXT("as not present, in its chunk, for no access"),
			!Told.bPresent && Told.Chunk == FInt64Vector(1, 2, 3) && Told.Reason == ECrowdyPresenceChange::NoAccess);
	}

	Session->SetPresence(true, FInt64Vector(9, 9, 9), ECrowdyPresenceChange::Accepted);
	TestFalse(TEXT("an end naming another chunk leaves the report standing"), Session->IsPresentHere());

	Session->SetPresence(true, FInt64Vector(1, 2, 3), ECrowdyPresenceChange::Accepted);
	TestTrue(TEXT("its end makes the player present"), Session->IsPresentHere());
	if (TestEqual(TEXT("and is told once"), Recorder->Presence.Num(), 2))
	{
		const FCrowdyRecordedPresence& Told = Recorder->Presence[1];
		TestTrue(TEXT("as present, in the chunk that refused, for the reason given"),
			Told.bPresent && Told.Chunk == FInt64Vector(1, 2, 3) && Told.Reason == ECrowdyPresenceChange::Accepted);
	}
	TestFalse(TEXT("a present player names no chunk"), Session->GetNotPresentChunk(X, Y, Z));

	Session->SetPresence(false, FInt64Vector(4, 5, 6), ECrowdyPresenceChange::NoAccess);
	Session->EndSignIn();
	TestTrue(TEXT("a sign-out ends the report"), Session->IsPresentHere());
	if (TestEqual(TEXT("and tells it"), Recorder->Presence.Num(), 4))
	{
		const FCrowdyRecordedPresence& Told = Recorder->Presence[3];
		TestTrue(TEXT("as stopped, in its chunk"),
			Told.bPresent && Told.Chunk == FInt64Vector(4, 5, 6) && Told.Reason == ECrowdyPresenceChange::Stopped);
	}

	Session->SetPresence(false, FInt64Vector(7, 8, 9), ECrowdyPresenceChange::NoAccess);
	Session->SetAccessEnded(TEXT("revoked"), FString());
	TestTrue(TEXT("an ended access ends the report"), Session->IsPresentHere());
	TestEqual(TEXT("and tells it"), Recorder->Presence.Num(), 6);

	Session->EndSignIn();
	TestEqual(TEXT("with nothing standing, a sign-out tells nothing"), Recorder->Presence.Num(), 6);

	// The teardown path: the report ends without a broadcast, so a closing connection after it tells nothing either.
	Session->SetPresence(false, FInt64Vector(1, 1, 1), ECrowdyPresenceChange::NoAccess);
	Session->ForgetNotPresent();
	TestTrue(TEXT("forgetting ends the report"), Session->IsPresentHere());
	Session->ClearNotPresent();
	TestEqual(TEXT("and neither it nor a later clear is told"), Recorder->Presence.Num(), 7);

	Session->OnPresenceChanged.RemoveAll(Recorder.Get());
	return true;
}

#endif
