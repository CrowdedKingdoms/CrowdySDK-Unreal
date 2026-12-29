#include "Replication/State/CrowdyStateTestTarget.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_METADATA

#include "Data/CrowdyRenderingBackendTestTypes.h"
#include "Misc/AutomationTest.h"
#include "Replication/Executor/ActorUpdateExecutor.h"
#include "Replication/Subsystems/CrowdyActorManager.h"
#include "Replication/Subsystems/CrowdyActorTracker.h"
#include "StructUtils/InstancedStruct.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "Utils/UCrowdyClassRegistry.h"

// An entity may name another class under the same id, as a player does when their pawn is replaced by one of another
// class. Whoever watches has to draw it as that class, and an update delayed on the way must not turn it back.
namespace
{
	constexpr EAutomationTestFlags CrowdyClassChangeTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	struct FCrowdyClassChangeFixture
	{
		TStrongObjectPtr<UCrowdyActorTracker> Tracker { NewObject<UCrowdyActorTracker>(GetTransientPackage()) };
		TStrongObjectPtr<UCrowdyActorManager> Manager { NewObject<UCrowdyActorManager>(GetTransientPackage()) };
		TStrongObjectPtr<UCrowdyRecordingBackend> Backend { NewObject<UCrowdyRecordingBackend>(GetTransientPackage()) };
		UClass* First = ACrowdyLeaderMovingTestActor::StaticClass();
		UClass* Second = ACrowdyStateOverlapActor::StaticClass();

		FCrowdyClassChangeFixture()
		{
			UCrowdyClassRegistry* Registry = UCrowdyClassRegistry::Get();
			Registry->RegisterClass(Registry->GetID(First), FSoftClassPath(First));
			Registry->RegisterClass(Registry->GetID(Second), FSoftClassPath(Second));

			Manager->SetBackend(Backend.Get());
			Manager->BindToTrackerForTest(Tracker.Get());
			Tracker->StartForTest();
		}

		void Receive(const FGuid& UUID, const UClass* Class, const int64 Timestamp, const double X = 0.0) const
		{
			FCrowdyActorState State;
			State.Location = FVector(X, 0.0, 0.0);

			FCrowdyActorUpdate Update;
			Update.UUID = UUID;
			Update.ClassID = Class ? UCrowdyClassRegistry::Get()->GetID(Class) : CROWDY_INVALID_CLASS_ID;
			Update.ServerTimestamp = Timestamp;
			Update.State = FInstancedStruct::Make(State);
			Tracker->EnqueueUpdateForTest(Update);
		}

		void Tick() const
		{
			Tracker->Tick(0.016f);
			Manager->ApplyPendingUpdatesForTest();
		}

		double LastX() const
		{
			const FCrowdyActorState* State = Backend->ExtractedStates.IsEmpty() ? nullptr : Backend->ExtractedStates.Last().GetPtr<FCrowdyActorState>();
			return State ? State->Location.X : -1.0;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyEntityChangesClassTest,
	"CrowdySDK.ActorManager.AnEntityThatNamesAnotherClassAppearsAsIt", CrowdyClassChangeTestFlags)
bool FCrowdyEntityChangesClassTest::RunTest(const FString& Parameters)
{
	const FCrowdyClassChangeFixture Fixture;
	const FGuid Player = FGuid::NewGuid();
	const FGuid Other = FGuid::NewGuid();

	Fixture.Receive(Player, Fixture.First, 1000, 1.0);
	Fixture.Receive(Other, Fixture.First, 1000, 1.0);
	Fixture.Tick();
	TestEqual(TEXT("both appear"), Fixture.Backend->ActivatedClasses.Num(), 2);

	// Just after it appeared, as when a chosen pawn replaces the default one.
	Fixture.Receive(Player, Fixture.First, 1010, 2.0);
	Fixture.Receive(Player, Fixture.Second, 1020, 3.0);
	Fixture.Receive(Other, Fixture.First, 1020, 2.0);
	Fixture.Tick();
	TestEqual(TEXT("the one that changed gives up its old body, and only it"), Fixture.Backend->DeactivatedSlots.Num(), 1);
	if (TestEqual(TEXT("and appears once more"), Fixture.Backend->ActivatedClasses.Num(), 3))
	{
		TestTrue(TEXT("as the class it names now"), Fixture.Backend->ActivatedClasses.Last() == Fixture.Second);
	}
	TestTrue(TEXT("and is still tracked"), Fixture.Tracker->IsTrackedForTest(Player));

	Fixture.Receive(Player, Fixture.Second, 1030, 4.0);
	Fixture.Tick();
	TestEqual(TEXT("its next update moves the new body"), Fixture.LastX(), 4.0);
	TestEqual(TEXT("which is not made again"), Fixture.Backend->ActivatedClasses.Num(), 3);

	Fixture.Receive(Player, Fixture.First, 2000);
	Fixture.Tick();
	TestEqual(TEXT("one that keeps naming another class does not get a new body each time"), Fixture.Backend->ActivatedClasses.Num(), 3);
	Fixture.Receive(Player, Fixture.First, 2020);
	Fixture.Tick();
	TestEqual(TEXT("only once a second"), Fixture.Backend->ActivatedClasses.Num(), 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyEntityClassChangeKeepsEveryUpdateTest,
	"CrowdySDK.ActorManager.AClassChangeAppearsWithTheFirstUpdateOfTheNewClass", CrowdyClassChangeTestFlags)
bool FCrowdyEntityClassChangeKeepsEveryUpdateTest::RunTest(const FString& Parameters)
{
	const FCrowdyClassChangeFixture Fixture;
	const FGuid Player = FGuid::NewGuid();
	Fixture.Receive(Player, Fixture.First, 1000);
	Fixture.Tick();

	TArray<int64> Followed;
	Fixture.Tracker->OnTrackedActorUpdates.AddLambda([&Followed](const TArray<FCrowdyActorUpdate>& Updates)
	{
		for (const FCrowdyActorUpdate& Update : Updates)
		{
			Followed.Add(Update.ServerTimestamp);
		}
	});
	Fixture.Receive(Player, Fixture.First, 2005);
	Fixture.Receive(Player, Fixture.Second, 2010, 3.0);
	Fixture.Receive(Player, Fixture.Second, 2020, 4.0);
	Fixture.Tick();
	TestEqual(TEXT("it appears once"), Fixture.Backend->ActivatedClasses.Num(), 2);
	TestTrue(TEXT("and only the later update of the new class follows"), Followed == TArray<int64>({ 2020 }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyEntityClassChangeNeedsALoadedClassTest,
	"CrowdySDK.ActorManager.AnEntityKeepsItsBodyWhenItsNewClassIsNotLoaded", CrowdyClassChangeTestFlags)
bool FCrowdyEntityClassChangeNeedsALoadedClassTest::RunTest(const FString& Parameters)
{
	const FCrowdyClassChangeFixture Fixture;
	const FGuid Player = FGuid::NewGuid();
	Fixture.Receive(Player, Fixture.First, 1000);
	Fixture.Tick();

	AddExpectedMessagePlain(TEXT("Preloaded Entity Classes"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	FCrowdyActorUpdate Unknown;
	Unknown.UUID = Player;
	Unknown.ClassID = 0x7E57C1A5500D;
	Unknown.ServerTimestamp = 3000;
	Unknown.State = FInstancedStruct::Make(FCrowdyActorState());
	Fixture.Tracker->EnqueueUpdateForTest(Unknown);
	Fixture.Tick();
	Unknown.ServerTimestamp = 3005;
	Fixture.Tracker->EnqueueUpdateForTest(Unknown);
	Fixture.Tick();
	TestEqual(TEXT("a class this client does not know takes nothing away"), Fixture.Backend->DeactivatedSlots.Num(), 0);

	Fixture.Receive(Player, Fixture.Second, 3010);
	Fixture.Tick();
	TestEqual(TEXT("one it knows replaces the body"), Fixture.Backend->ActivatedClasses.Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyEntityClassChangeIgnoresLateUpdatesTest,
	"CrowdySDK.ActorManager.ALateUpdateDoesNotTurnAnEntityBackIntoItsOldClass", CrowdyClassChangeTestFlags)
bool FCrowdyEntityClassChangeIgnoresLateUpdatesTest::RunTest(const FString& Parameters)
{
	const FCrowdyClassChangeFixture Fixture;
	const FGuid Player = FGuid::NewGuid();
	Fixture.Receive(Player, Fixture.Second, 5000);
	Fixture.Tick();

	Fixture.Receive(Player, Fixture.First, 3000);
	Fixture.Tick();
	TestEqual(TEXT("an update sent before it appeared changes nothing"), Fixture.Backend->ActivatedClasses.Num(), 1);

	Fixture.Receive(Player, Fixture.Second, 7020);
	Fixture.Receive(Player, Fixture.First, 7010);
	Fixture.Tick();
	TestEqual(TEXT("nor does one the same frame's newer update overrules"), Fixture.Backend->ActivatedClasses.Num(), 1);

	Fixture.Receive(Player, nullptr, 7030);
	Fixture.Tick();
	TestEqual(TEXT("nor does one that names no class"), Fixture.Backend->ActivatedClasses.Num(), 1);
	TestEqual(TEXT("and the body was never released"), Fixture.Backend->DeactivatedSlots.Num(), 0);
	return true;
}

#endif
