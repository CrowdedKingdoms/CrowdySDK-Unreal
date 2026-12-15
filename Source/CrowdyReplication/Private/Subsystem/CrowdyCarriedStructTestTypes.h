#pragma once

#include "CoreMinimal.h"
#include "StructUtils/InstancedStruct.h"
#include "CrowdyCarriedStructTestTypes.generated.h"

/** A type that only ever travels inside an instanced struct, so only the Carried Struct Types setting registers it. */
USTRUCT()
struct FCrowdyCarriedTestPayload
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Count = 0;

	UPROPERTY()
	FString Label;
};

/** Holds an instance between a field and a trailing number, so a body read too far or too short shows in After. */
USTRUCT()
struct FCrowdyCarriedTestHolder
{
	GENERATED_BODY()

	UPROPERTY()
	FInstancedStruct Instance;

	UPROPERTY()
	int32 After = 0;
};

/** A type the wire refuses, because it holds an object reference. */
USTRUCT()
struct FCrowdyCarriedTestRefused
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UObject> Target = nullptr;
};
