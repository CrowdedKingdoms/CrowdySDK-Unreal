#pragma once

#include "CoreMinimal.h"
#include "Subsystem/CrowdySDKSubsystem.h"
#include "UObject/Object.h"
#include "CrowdySDKAuthForwardingTestTypes.generated.h"

/** Records what the SDK subsystem's OnLogin hands the delegates bound to it. */
UCLASS(Transient)
class UCrowdySDKLoginRecorder : public UObject
{
	GENERATED_BODY()

public:
	TArray<bool> Successes;
	TArray<FString> Messages;

	UFUNCTION()
	void HandleLogin(bool bSuccess, FString Message)
	{
		Successes.Add(bSuccess);
		Messages.Add(Message);
	}
};

/** Records what the SDK subsystem's OnConnectFailed hands the delegates bound to it. */
UCLASS(Transient)
class UCrowdySDKConnectFailureRecorder : public UObject
{
	GENERATED_BODY()

public:
	TArray<FCrowdyConnectFailure> Failures;

	UFUNCTION()
	void HandleConnectFailed(const FCrowdyConnectFailure& Failure)
	{
		Failures.Add(Failure);
	}
};
