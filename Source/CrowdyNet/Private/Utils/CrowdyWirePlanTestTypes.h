#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "StructUtils/InstancedStruct.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "CrowdyWirePlanTestTypes.generated.h"

UENUM()
enum class ECrowdyWireTestKind : uint8
{
	None,
	Alpha,
	Beta,
	Gamma
};

UENUM()
enum class ECrowdyWireTestWide : int32
{
	First = 1,
	Second = 5
};

UENUM()
enum ECrowdyWireTestLegacy
{
	CWTL_Low,
	CWTL_Mid,
	CWTL_High
};

UENUM(Flags)
enum class ECrowdyWireTestFlags : uint8
{
	None = 0,
	Red = 1,
	Green = 2,
	Blue = 4
};
ENUM_CLASS_FLAGS(ECrowdyWireTestFlags);

/** Every leaf kind the wire plan carries, one or two of each. */
USTRUCT()
struct FCrowdyWireTestLeaves
{
	GENERATED_BODY()

	UPROPERTY()
	int64 I64 = 0;

	UPROPERTY()
	double D = 0.0;

	UPROPERTY()
	int32 I32 = 0;

	UPROPERTY()
	float F = 0.f;

	UPROPERTY()
	uint16 U16 = 0;

	UPROPERTY()
	int8 I8 = 0;

	UPROPERTY()
	bool bNative = false;

	UPROPERTY()
	uint8 bBitA : 1;

	UPROPERTY()
	uint8 bBitB : 1;

	UPROPERTY()
	ECrowdyWireTestKind Kind = ECrowdyWireTestKind::None;

	UPROPERTY()
	ECrowdyWireTestWide Wide = ECrowdyWireTestWide::First;

	UPROPERTY()
	TEnumAsByte<ECrowdyWireTestLegacy> Legacy = CWTL_Low;

	UPROPERTY()
	ECrowdyWireTestFlags Flags = ECrowdyWireTestFlags::None;

	UPROPERTY()
	FString Ansi;

	UPROPERTY()
	FString Wider;

	UPROPERTY()
	FName Name;

	UPROPERTY()
	int32 Fixed[3] = { 0, 0, 0 };

	FCrowdyWireTestLeaves()
		: bBitA(0)
		, bBitB(0)
	{
	}
};

/** Every container kind, with elements the plan copies in bulk and elements it walks. */
USTRUCT()
struct FCrowdyWireTestContainers
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<int32> Ints;

	UPROPERTY()
	TArray<FVector> Vectors;

	UPROPERTY()
	TArray<FString> Strings;

	UPROPERTY()
	TSet<int32> IntSet;

	UPROPERTY()
	TMap<FName, int32> NameMap;

	UPROPERTY()
	TMap<int32, FString> StringMap;
};

/** The engine structs a developer is likely to send whose fields in order are the bytes their serializers wrote. */
USTRUCT()
struct FCrowdyWireTestEngine
{
	GENERATED_BODY()

	UPROPERTY()
	FVector Vector = FVector::ZeroVector;

	UPROPERTY()
	FVector2D Vector2D = FVector2D::ZeroVector;

	UPROPERTY()
	FVector4 Vector4 = FVector4(0.0, 0.0, 0.0, 0.0);

	UPROPERTY()
	FRotator Rotator = FRotator::ZeroRotator;

	UPROPERTY()
	FQuat Quat = FQuat::Identity;

	UPROPERTY()
	FIntPoint IntPoint = FIntPoint::ZeroValue;

	UPROPERTY()
	FIntVector IntVector = FIntVector::ZeroValue;

	UPROPERTY()
	FGuid Guid;

	UPROPERTY()
	FColor Color = FColor::Black;

	UPROPERTY()
	FLinearColor LinearColor = FLinearColor::Black;

	UPROPERTY()
	FDateTime DateTime;

	UPROPERTY()
	FTimespan Timespan;

	UPROPERTY()
	FBox Box = FBox(ForceInit);

	UPROPERTY()
	FPlane Plane = FPlane(0.0, 0.0, 0.0, 0.0);

	UPROPERTY()
	FMatrix Matrix = FMatrix::Identity;
};

/** FTransform has no serializer of its own, so it is carried as its fields where SerializeBin wrote tagged properties. */
USTRUCT()
struct FCrowdyWireTestTransform
{
	GENERATED_BODY()

	UPROPERTY()
	FTransform Transform = FTransform::Identity;
};

/** Each kind of soft reference, carried as its path. */
USTRUCT()
struct FCrowdyWireTestSoft
{
	GENERATED_BODY()

	UPROPERTY()
	FSoftObjectPath Path;

	UPROPERTY()
	TSoftObjectPtr<UObject> Object;

	UPROPERTY()
	TSoftClassPtr<UObject> Class;
};

/** A member only editor builds have, between two that every build has. */
USTRUCT()
struct FCrowdyWireTestEditorOnly
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Before = 1;

#if WITH_EDITORONLY_DATA
	UPROPERTY()
	int32 EditorNote = 2;
#endif

	UPROPERTY()
	int32 After = 3;
};

/** An instanced struct between two numbers, so a body that reads too far or too little shows in the second. */
USTRUCT()
struct FCrowdyWireTestInstanced
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Before = 0;

	UPROPERTY()
	FInstancedStruct Instance;

	UPROPERTY()
	int32 After = 0;
};

/** An instanced struct that can hold itself, for the depth bound. */
USTRUCT()
struct FCrowdyWireTestChain
{
	GENERATED_BODY()

	UPROPERTY()
	FInstancedStruct Next;
};

/** A type no test registers as an event, so an instance of it cannot be written. */
USTRUCT()
struct FCrowdyWireTestUnregistered
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Value = 0;
};

USTRUCT()
struct FCrowdyWireTestInner
{
	GENERATED_BODY()

	UPROPERTY()
	int32 A = 0;

	UPROPERTY()
	FString B;
};

/** A plain struct nested in another and a text: the two shapes that travel differently from SerializeBin. */
USTRUCT()
struct FCrowdyWireTestOuter
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Before = 0;

	UPROPERTY()
	FCrowdyWireTestInner Inner;

	UPROPERTY()
	FText Text;

	UPROPERTY()
	int32 After = 0;
};

/** The fallback shape a game sends when its state is not packed leaves. */
USTRUCT()
struct FCrowdyWireTestFallback
{
	GENERATED_BODY()

	UPROPERTY()
	FString Label;

	UPROPERTY()
	ECrowdyWireTestKind Kind = ECrowdyWireTestKind::None;

	UPROPERTY()
	TArray<int32> Scores;
};

/** A small shape whose bytes the forged-input tests write by hand. */
USTRUCT()
struct FCrowdyWireTestSmall
{
	GENERATED_BODY()

	UPROPERTY()
	bool bFlag = false;

	UPROPERTY()
	FName Name;

	UPROPERTY()
	TSet<int32> Set;
};

/** A tag and a tag container between two numbers, so a read that takes too much or too little shows in the second. */
USTRUCT()
struct FCrowdyWireTestTags
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Before = 0;

	UPROPERTY()
	FGameplayTag Tag;

	UPROPERTY()
	FGameplayTagContainer Tags;

	UPROPERTY()
	int32 After = 0;
};

/** A struct with an object reference, which no plan carries. */
USTRUCT()
struct FCrowdyWireTestObjectHolder
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Count = 0;

	UPROPERTY()
	TObjectPtr<UObject> Target = nullptr;
};
