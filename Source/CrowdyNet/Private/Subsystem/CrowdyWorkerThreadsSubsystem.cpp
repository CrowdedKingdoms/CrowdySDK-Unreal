// Fill out your copyright notice in the Description page of Project Settings.


#include "Subsystem/CrowdyWorkerThreadsSubsystem.h"
#include "CrowdyNetLog.h"

void UCrowdyWorkerThreadsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void UCrowdyWorkerThreadsSubsystem::Deinitialize()
{
	StopAllProcesses();

	Super::Deinitialize();
}

void UCrowdyWorkerThreadsSubsystem::InitializeWorkerThreadPool()
{
	bTakesWork = true;

	UE_CLOG(CrowdyNetTrace::Net(), LogCrowdyNet, Log, TEXT("Worker Thread Subsystem Initialized."));
}

bool UCrowdyWorkerThreadsSubsystem::EnqueueTasks(const TArray<TFunction<void()>>& Tasks)
{
	if (!bTakesWork || Tasks.IsEmpty())
		return false;

	for (const TFunction<void()>& Task : Tasks)
	{
		Pipe.Launch(UE_SOURCE_LOCATION, [this, Task]
		{
			if (bTakesWork)
				Task();
		}, UE::Tasks::ETaskPriority::BackgroundNormal);
	}

	return true;
}

void UCrowdyWorkerThreadsSubsystem::StopAllProcesses()
{
	bTakesWork = false;
	Pipe.WaitUntilEmpty();
}
