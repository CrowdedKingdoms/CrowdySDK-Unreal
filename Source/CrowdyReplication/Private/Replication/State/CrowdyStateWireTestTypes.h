#pragma once

#include "CoreMinimal.h"
#include "Engine/NetSerialization.h"
#include "GameplayTagContainer.h"
#include "StructUtils/InstancedStruct.h"
#include "CrowdyStateWireTestTypes.generated.h"

/** Engine struct shapes whose CrowdyState carriage is decided by where they come from. */
USTRUCT()
struct FCrowdyStateWireTestTypes
{
	GENERATED_BODY()

	UPROPERTY()
	FGameplayTag Tag;

	UPROPERTY()
	FInstancedStruct Instance;

	UPROPERTY()
	FVector_NetQuantize Quantized;
};
