// Fill out your copyright notice in the Description page of Project Settings.

#if WITH_DEV_AUTOMATION_TESTS

#include "Data/CrowdyRenderingBackendTestTypes.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "Replication/Executor/ActorUpdateExecutor.h"
#include "Replication/Subsystems/CrowdyActorManager.h"
#include "Replication/Subsystems/CrowdyActorTracker.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

// A remote sender decides how fast actor updates arrive and for how many entities, so everything they wait in has a
// ceiling, and takes updates again as soon as there is room.
namespace
{
	constexpr EAutomationTestFlags CrowdyActorUpdateQueueBoundTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	FCrowdyActorUpdate MakeUpdate(const FGuid& UUID)
	{
		FCrowdyActorUpdate Update;
		Update.UUID = UUID;
		Update.ServerTimestamp = 1000;
		return Update;
	}
}

// An entity waiting to appear counts toward the ceiling, and one refused is not remembered, so it appears later.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyTrackerRefusesPastItsCeilingTest,
	"CrowdySDK.Replication.TrackerRefusesEntitiesPastMaxTrackedActors",
	CrowdyActorUpdateQueueBoundTestFlags)

bool FCrowdyTrackerRefusesPastItsCeilingTest::RunTest(const FString&)
{
	AddExpectedMessagePlain(TEXT("which is the configured Max Tracked Actors"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

	const TStrongObjectPtr<UCrowdyActorTracker> Tracker(NewObject<UCrowdyActorTracker>(GetTransientPackage()));
	Tracker->Configure(4, 3.0f);
	Tracker->StartForTest();

	TArray<FGuid> Ids;
	for (int32 Index = 0; Index < 6; ++Index)
	{
		Ids.Add(FGuid::NewGuid());
		Tracker->EnqueueUpdateForTest(MakeUpdate(Ids.Last()));
	}

	TestEqual(TEXT("no more than the ceiling wait to appear"), Tracker->NumPendingAppearancesForTest(), 4);
	TestFalse(TEXT("and one refused is not remembered as heard"), Tracker->IsHeardForTest(Ids[5]));

	Tracker->EnqueueUpdateForTest(MakeUpdate(Ids[0]));
	TestEqual(TEXT("a second update from one that waits adds nothing"), Tracker->NumPendingAppearancesForTest(), 4);

	Tracker->FlushAppearancesForTest();
	TestTrue(TEXT("those that waited are tracked once they appeared"), Tracker->IsTrackedForTest(Ids[0]) && Tracker->IsTrackedForTest(Ids[3]));

	Tracker->EnqueueUpdateForTest(MakeUpdate(Ids[5]));
	TestEqual(TEXT("a full tracker still refuses"), Tracker->NumPendingAppearancesForTest(), 0);

	Tracker->ForgetTrackedActorForTest(Ids[0]);
	Tracker->EnqueueUpdateForTest(MakeUpdate(Ids[5]));
	TestEqual(TEXT("and takes a new one as soon as one is gone"), Tracker->NumPendingAppearancesForTest(), 1);
	return true;
}

// An entity that goes before the tick that would announce it never appears, so nothing is left standing with no updates.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyTrackerGoneBeforeItAppearsTest,
	"CrowdySDK.Replication.TrackerAnnouncesNothingForAnEntityGoneBeforeItsTick",
	CrowdyActorUpdateQueueBoundTestFlags)

bool FCrowdyTrackerGoneBeforeItAppearsTest::RunTest(const FString&)
{
	const TStrongObjectPtr<UCrowdyActorTracker> Tracker(NewObject<UCrowdyActorTracker>(GetTransientPackage()));
	const TStrongObjectPtr<UCrowdyActorManager> Manager(NewObject<UCrowdyActorManager>(GetTransientPackage()));
	const TStrongObjectPtr<UCrowdyRecordingBackend> Backend(NewObject<UCrowdyRecordingBackend>(GetTransientPackage()));
	Manager->SetBackend(Backend.Get());
	Manager->BindToTrackerForTest(Tracker.Get());
	Manager->RegisterStateClass(FCrowdyActorState::StaticStruct(), AActor::StaticClass());
	Tracker->StartForTest();

	FCrowdyActorUpdate Gone = MakeUpdate(FGuid::NewGuid());
	Gone.State = FInstancedStruct::Make(FCrowdyActorState());
	Tracker->EnqueueUpdateForTest(Gone);
	TestFalse(TEXT("it was never announced, so it is not reported gone"), Tracker->ForgetTrackedActorForTest(Gone.UUID));

	FCrowdyActorUpdate Quiet = Gone;
	Quiet.UUID = FGuid::NewGuid();
	Tracker->EnqueueUpdateForTest(Quiet);
	Tracker->BackdateHeardForTest(Quiet.UUID, 3600.0);
	Tracker->CheckTimeoutsForTest();

	Tracker->FlushAppearancesForTest();
	TestEqual(TEXT("neither the one that left nor the one that timed out appears"), Backend->ActivatedSlots.Num(), 0);

	FCrowdyActorUpdate Here = Gone;
	Here.UUID = FGuid::NewGuid();
	Tracker->EnqueueUpdateForTest(Here);
	Tracker->FlushAppearancesForTest();
	TestEqual(TEXT("CONTROL: one that stayed does"), Backend->ActivatedSlots.Num(), 1);
	return true;
}

// With owner tracking off, an update under an id this client sent under before a sign-in replaced it is its own and
// is not taken in, the same as one under its current id; a peer's is.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyTrackerDropsItsOwnRetiredIdTest,
	"CrowdySDK.Replication.TrackerSkipsItsOwnUpdatesUnderARetiredId",
	CrowdyActorUpdateQueueBoundTestFlags)

bool FCrowdyTrackerDropsItsOwnRetiredIdTest::RunTest(const FString&)
{
	const TStrongObjectPtr<UCrowdyActorTracker> Tracker(NewObject<UCrowdyActorTracker>(GetTransientPackage()));
	Tracker->StartForTest();
	Tracker->ToggleOwnerTracking(false);
	const FGuid Old = FGuid::NewGuid();
	const FGuid New = FGuid::NewGuid();
	Tracker->SetLocalUUIDForTest(Old.ToString(EGuidFormats::Digits));
	Tracker->SetLocalUUIDForTest(New.ToString(EGuidFormats::Digits));

	Tracker->EnqueueUpdateForTest(MakeUpdate(Old));
	Tracker->EnqueueUpdateForTest(MakeUpdate(New));
	TestEqual(TEXT("its own updates, under either id, are not taken in"), Tracker->NumPendingAppearancesForTest(), 0);
	Tracker->EnqueueUpdateForTest(MakeUpdate(FGuid::NewGuid()));
	TestEqual(TEXT("a peer's is"), Tracker->NumPendingAppearancesForTest(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyTrackerConfigureAfterSetupKeepsItsSetsTest,
	"CrowdySDK.Replication.TrackerConfigureAfterSetupKeepsItsSets",
	CrowdyActorUpdateQueueBoundTestFlags)

bool FCrowdyTrackerConfigureAfterSetupKeepsItsSetsTest::RunTest(const FString&)
{
	AddExpectedMessagePlain(TEXT("Configure was ignored"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

	const TStrongObjectPtr<UCrowdyActorTracker> Tracker(NewObject<UCrowdyActorTracker>(GetTransientPackage()));
	Tracker->StartForTest();

	const FGuid UUID = FGuid::NewGuid();
	Tracker->MarkActorTrackedForTest(UUID);
	TestTrue(TEXT("the actor is tracked before the call"), Tracker->IsTrackedForTest(UUID));

	Tracker->Configure(8, 3.0f);
	TestTrue(TEXT("a running tracker keeps the sets it was tracking in"), Tracker->IsTrackedForTest(UUID));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyActorManagerOffThreadQueueDropsPastItsCeilingTest,
	"CrowdySDK.Replication.ActorManagerOffThreadQueueDropsPastItsCeiling",
	CrowdyActorUpdateQueueBoundTestFlags)

bool FCrowdyActorManagerOffThreadQueueDropsPastItsCeilingTest::RunTest(const FString&)
{
	AddExpectedMessagePlain(TEXT("already waiting for the next tick"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

	const TStrongObjectPtr<UCrowdyActorManager> Manager(NewObject<UCrowdyActorManager>(GetTransientPackage()));
	const TStrongObjectPtr<UCrowdyRecordingBackend> Backend(NewObject<UCrowdyRecordingBackend>(GetTransientPackage()));
	Manager->SetBackend(Backend.Get());

	const FGuid UUID = FGuid::NewGuid();
	Manager->AllocateSlotForTest(UUID);

	const int32 Ceiling = UCrowdyActorManager::GetMaxOffThreadUpdatesForTest();
	for (int32 Index = 0; Index < Ceiling + 3; ++Index)
	{
		Manager->EnqueueOffThreadForTest(MakeUpdate(UUID));
	}

	TestEqual(TEXT("everything past the ceiling is counted as dropped"), Manager->NumOffThreadUpdatesDroppedForTest(), 3);

	Manager->ApplyPendingUpdatesForTest();
	TestEqual(TEXT("the ceiling's worth reaches the backend"), Backend->ExtractedSlots.Num(), Ceiling);

	// The drain gave the ceiling back, so the next update is queued rather than dropped.
	Manager->EnqueueOffThreadForTest(MakeUpdate(UUID));
	Manager->ApplyPendingUpdatesForTest();
	TestEqual(TEXT("a drained queue takes updates again"), Backend->ExtractedSlots.Num(), Ceiling + 1);
	TestEqual(TEXT("without counting another drop"), Manager->NumOffThreadUpdatesDroppedForTest(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyActorManagerOffThreadQueueClearsWithoutABackendTest,
	"CrowdySDK.Replication.ActorManagerOffThreadQueueClearsWithoutABackend",
	CrowdyActorUpdateQueueBoundTestFlags)

bool FCrowdyActorManagerOffThreadQueueClearsWithoutABackendTest::RunTest(const FString&)
{
	// Updates queued while no backend exists are stale by the time one arrives, so they go rather than wait.
	const TStrongObjectPtr<UCrowdyActorManager> Manager(NewObject<UCrowdyActorManager>(GetTransientPackage()));
	const FGuid UUID = FGuid::NewGuid();
	Manager->AllocateSlotForTest(UUID);

	Manager->EnqueueOffThreadForTest(MakeUpdate(UUID));
	Manager->EnqueueOffThreadForTest(MakeUpdate(UUID));
	Manager->ApplyPendingUpdatesForTest();

	const TStrongObjectPtr<UCrowdyRecordingBackend> Backend(NewObject<UCrowdyRecordingBackend>(GetTransientPackage()));
	Manager->SetBackend(Backend.Get());
	Manager->ApplyPendingUpdatesForTest();
	TestEqual(TEXT("a backend that arrives later is handed none of them"), Backend->ExtractedSlots.Num(), 0);

	// And the ceiling they held is given back.
	for (int32 Index = 0; Index < UCrowdyActorManager::GetMaxOffThreadUpdatesForTest(); ++Index)
	{
		Manager->EnqueueOffThreadForTest(MakeUpdate(UUID));
	}
	TestEqual(TEXT("the whole ceiling is available again"), Manager->NumOffThreadUpdatesDroppedForTest(), 0);
	return true;
}

#endif
