// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tasks/Pipe.h"
#include <atomic>
#include "CrowdyWorkerThreadsSubsystem.generated.h"


/**
 * Runs short pieces of work off the game thread, on the engine's own background workers, one at a time and in the
 * order they were handed over.
 */
UCLASS()
class CROWDYNET_API UCrowdyWorkerThreadsSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Start taking work. Nothing can be enqueued until this has run. */
	void InitializeWorkerThreadPool();

	/**
	 * Hand tasks over, to be run in order on a background worker.
	 *
	 * @return true when every task was queued. False means none of them were and none of them will run, because the
	 *         list is empty, work is not being taken yet, or it has already been stopped. A caller that reserved
	 *         something for a task to work on has to release it again in that case.
	 */
	bool EnqueueTasks(const TArray<TFunction<void()>>& Tasks);

	/** Stop taking work, skip what has not started, and wait for what has. */
	void StopAllProcesses();

private:

	UE::Tasks::FPipe Pipe { TEXT("CrowdyWorkerThreads") };

	std::atomic<bool> bTakesWork { false };
};
