#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Engine/GameInstance.h"
#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "Subsystem/CrowdyWorkerThreadsSubsystem.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#include <atomic>

namespace
{
	constexpr EAutomationTestFlags CrowdyWorkerThreadsTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	// The pool is a game instance subsystem, so it may only be constructed inside one. Building it against the
	// transient package instead is not merely untidy: the engine refuses it and the object comes back unusable.
	TStrongObjectPtr<UCrowdyWorkerThreadsSubsystem> MakePool(const TStrongObjectPtr<UGameInstance>& Owner)
	{
		return TStrongObjectPtr<UCrowdyWorkerThreadsSubsystem>(
			NewObject<UCrowdyWorkerThreadsSubsystem>(Owner.Get()));
	}
}

// Work handed over before the pool takes any is not queued and never runs, and the caller is told so. Callers reserve
// something for a task to work on before handing it over, so a refusal they cannot see leaves that reservation held for
// a task that does not exist. The same goes once it is stopped, which is reachable in a running game because teardown
// order between subsystems is not fixed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyEnqueueTasksRefusesWithoutWorkersTest,
	"CrowdySDK.Net.EnqueueTasksRefusesWithoutWorkers", CrowdyWorkerThreadsTestFlags)
bool FCrowdyEnqueueTasksRefusesWithoutWorkersTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Owner(NewObject<UGameInstance>(GetTransientPackage()));
	const TStrongObjectPtr<UCrowdyWorkerThreadsSubsystem> Pool = MakePool(Owner);

	if (!TestTrue(TEXT("a pool was created"), Pool.IsValid()))
	{
		return false;
	}

	bool bTaskRan = false;
	TArray<TFunction<void()>> Tasks;
	Tasks.Add([&bTaskRan]() { bTaskRan = true; });

	TestFalse(TEXT("a pool with no workers refuses the work"), Pool->EnqueueTasks(Tasks));
	TestFalse(TEXT("and nothing ran"), bTaskRan);

	// Nothing to queue is also nothing accepted, so a caller that reserved something releases it again rather
	// than holding it for a task it never actually handed over.
	const TArray<TFunction<void()>> Nothing;
	TestFalse(TEXT("an empty list is not accepted either"), Pool->EnqueueTasks(Nothing));

	return true;
}

// The control for the case above: a running pool accepts the work and runs it. The wait gives up after a bound, so a
// failure of that one assertion alone is a machine too busy to have run a task in ten seconds before it is anything else.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyEnqueueTasksAcceptsWhenPoolIsRunningTest,
	"CrowdySDK.Net.EnqueueTasksAcceptsWhenPoolIsRunning", CrowdyWorkerThreadsTestFlags)
bool FCrowdyEnqueueTasksAcceptsWhenPoolIsRunningTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Owner(NewObject<UGameInstance>(GetTransientPackage()));
	const TStrongObjectPtr<UCrowdyWorkerThreadsSubsystem> Pool = MakePool(Owner);

	if (!TestTrue(TEXT("a pool was created"), Pool.IsValid()))
	{
		return false;
	}

	Pool->InitializeWorkerThreadPool();

	// Both have to outlive anything the pool might still run, so the event is returned only after the pool has
	// stopped below. Manual reset, so a task that gets there first is not missed.
	std::atomic<bool> bTaskRan { false };
	FEvent* TaskRan = FPlatformProcess::GetSynchEventFromPool(true);

	TArray<TFunction<void()>> Tasks;
	Tasks.Add([&bTaskRan, TaskRan]()
	{
		bTaskRan.store(true, std::memory_order_release);
		TaskRan->Trigger();
	});

	TestTrue(TEXT("a running pool accepts the work"), Pool->EnqueueTasks(Tasks));

	TaskRan->Wait(10000);
	TestTrue(TEXT("and the work ran"), bTaskRan.load(std::memory_order_acquire));

	// Stopping the pool waits for what is running, so nothing is left holding the captures above.
	Pool->StopAllProcesses();

	TestFalse(TEXT("a stopped pool refuses further work"), Pool->EnqueueTasks(Tasks));

	FPlatformProcess::ReturnSynchEventToPool(TaskRan);

	return true;
}

// Tasks run one at a time in the order they were handed over, and stopping skips the ones that have not started.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyEnqueuedTasksRunInOrderTest,
	"CrowdySDK.Net.EnqueuedTasksRunInOrderAndStopSkipsTheRest", CrowdyWorkerThreadsTestFlags)
bool FCrowdyEnqueuedTasksRunInOrderTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UGameInstance> Owner(NewObject<UGameInstance>(GetTransientPackage()));
	const TStrongObjectPtr<UCrowdyWorkerThreadsSubsystem> Pool = MakePool(Owner);
	Pool->InitializeWorkerThreadPool();

	// Written by one task at a time, and read only once the last of them has said so.
	TArray<int32> Order;
	FEvent* LastRan = FPlatformProcess::GetSynchEventFromPool(true);
	TArray<TFunction<void()>> Tasks;
	for (int32 Index = 0; Index < 200; ++Index)
	{
		Tasks.Add([&Order, Index]() { Order.Add(Index); });
	}
	Tasks.Add([LastRan]() { LastRan->Trigger(); });
	TestTrue(TEXT("the work is taken"), Pool->EnqueueTasks(Tasks));

	if (TestTrue(TEXT("and all of it runs"), LastRan->Wait(10000)))
	{
		bool bInOrder = Order.Num() == 200;
		for (int32 Index = 0; bInOrder && Index < Order.Num(); ++Index)
		{
			bInOrder = Order[Index] == Index;
		}
		TestTrue(TEXT("in the order it was handed over"), bInOrder);
	}

	FEvent* Started = FPlatformProcess::GetSynchEventFromPool(true);
	FEvent* Release = FPlatformProcess::GetSynchEventFromPool(true);
	std::atomic<bool> bSecondRan { false };
	Pool->EnqueueTasks({
		[Started, Release]() { Started->Trigger(); Release->Wait(200); },
		[&bSecondRan]() { bSecondRan = true; } });
	TestTrue(TEXT("a task starts"), Started->Wait(10000));
	Pool->StopAllProcesses();
	TestFalse(TEXT("and the one behind it is skipped by the stop"), bSecondRan.load());

	FPlatformProcess::ReturnSynchEventToPool(LastRan);
	FPlatformProcess::ReturnSynchEventToPool(Started);
	FPlatformProcess::ReturnSynchEventToPool(Release);
	return true;
}

#endif
