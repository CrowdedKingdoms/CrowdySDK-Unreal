#pragma once

#include "CoreMinimal.h"
#include "Engine/LatentActionManager.h"
#include "Queries/Data/Avatar/Types/FCrowdyAvatarError.h"
#include "CrowdyAvatarStateTestTypes.generated.h"

UENUM()
enum class ECrowdyAvatarStateTestRank : uint8
{
	Bronze,
	Silver,
	Gold
};

UENUM(Flags)
enum class ECrowdyAvatarStateTestPerks : uint8
{
	Swift = 1,
	Strong = 2
};

USTRUCT()
struct FCrowdyAvatarStateTestPlain
{
	GENERATED_BODY()

	UPROPERTY()
	FVector Home = FVector::ZeroVector;

	UPROPERTY()
	FString Title;

	UPROPERTY()
	int32 Gold = 0;

	UPROPERTY()
	float Speed = 0.f;

	UPROPERTY()
	bool bAlive = false;

	UPROPERTY()
	ECrowdyAvatarStateTestRank Rank = ECrowdyAvatarStateTestRank::Bronze;
};

USTRUCT()
struct FCrowdyAvatarStateTestRanked
{
	GENERATED_BODY()

	UPROPERTY()
	ECrowdyAvatarStateTestRank Rank = ECrowdyAvatarStateTestRank::Bronze;
};

USTRUCT()
struct FCrowdyAvatarStateTestPerked
{
	GENERATED_BODY()

	UPROPERTY()
	ECrowdyAvatarStateTestPerks Perks = ECrowdyAvatarStateTestPerks::Swift;
};

USTRUCT()
struct FCrowdyAvatarStateTestInner
{
	GENERATED_BODY()

	UPROPERTY()
	int32 InnerTally = 0;

	UPROPERTY()
	FString InnerNote;
};

USTRUCT()
struct FCrowdyAvatarStateTestOuter
{
	GENERATED_BODY()

	UPROPERTY()
	FCrowdyAvatarStateTestInner Inner;

	UPROPERTY()
	int32 Level = 0;
};

USTRUCT()
struct FCrowdyAvatarStateTestClock
{
	GENERATED_BODY()

	UPROPERTY()
	FDateTime When;

	UPROPERTY()
	FTimespan Span;
};

USTRUCT()
struct FCrowdyAvatarStateTestEmpty
{
	GENERATED_BODY()
};

USTRUCT()
struct FCrowdyAvatarStateTestPoints
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<FVector> Points;
};

USTRUCT()
struct FCrowdyAvatarStateTestNamed
{
	GENERATED_BODY()

	UPROPERTY()
	FName Label;
};

USTRUCT()
struct FCrowdyAvatarStateTestNestedName
{
	GENERATED_BODY()

	UPROPERTY()
	FCrowdyAvatarStateTestNamed Inner;

	UPROPERTY()
	int32 Level = 0;
};

USTRUCT()
struct FCrowdyAvatarStateTestBag
{
	GENERATED_BODY()

	UPROPERTY()
	TMap<FString, int32> Counts;

	UPROPERTY()
	TSet<ECrowdyAvatarStateTestRank> Ranks;

	UPROPERTY()
	TArray<FCrowdyAvatarStateTestInner> Notes;
};

USTRUCT()
struct FCrowdyAvatarStateTestPair
{
	GENERATED_BODY()

	FCrowdyAvatarStateTestPair()
	{
		Pair[0] = 0;
		Pair[1] = 0;
	}

	UPROPERTY()
	int32 Pair[2];
};

/** Every value the avatar state tests hand a node, laid out so a thunk can read any of them as a parameter. */
USTRUCT()
struct FCrowdyAvatarStateTestFrame
{
	GENERATED_BODY()

	FCrowdyAvatarStateTestFrame()
	{
		Pair[0] = 0;
		Pair[1] = 0;
	}

	UPROPERTY()
	TObjectPtr<UObject> WorldContextObject;

	UPROPERTY()
	TObjectPtr<UObject> Object;

	UPROPERTY()
	FLatentActionInfo LatentInfo;

	UPROPERTY()
	FCrowdyAvatarError OutError;

	UPROPERTY()
	FCrowdyAvatarStateTestPlain Plain;

	UPROPERTY()
	FCrowdyAvatarStateTestRanked Ranked;

	UPROPERTY()
	FCrowdyAvatarStateTestPerked Perked;

	UPROPERTY()
	FCrowdyAvatarStateTestOuter Outer;

	UPROPERTY()
	FCrowdyAvatarStateTestClock Clock;

	UPROPERTY()
	FCrowdyAvatarStateTestEmpty Empty;

	UPROPERTY()
	FDateTime Stamp;

	UPROPERTY()
	FCrowdyAvatarStateTestPoints Points;

	UPROPERTY()
	FCrowdyAvatarStateTestNamed Named;

	UPROPERTY()
	FCrowdyAvatarStateTestNestedName Nested;

	UPROPERTY()
	FCrowdyAvatarStateTestBag Bag;

	UPROPERTY()
	FCrowdyAvatarStateTestPair PairHolder;

	UPROPERTY()
	FString State;

	UPROPERTY()
	FText Text;

	UPROPERTY()
	FName Label;

	UPROPERTY()
	int64 AvatarId = 0;

	UPROPERTY()
	int32 Pair[2];

	UPROPERTY()
	bool bSuccess = false;
};
