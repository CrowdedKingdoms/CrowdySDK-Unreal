#pragma once

#include "CoreMinimal.h"
#include "CrowdyMassAnimLayers.generated.h"

class UAnimSequence;
class UBlendSpace;

/** What one axis of a blended layer follows. Every value is measured from how the entity moves on this client. */
UENUM(BlueprintType)
enum class ECrowdyMassBlendInput : uint8
{
	/** The axis stays at zero. Use it for the second axis of a one-axis blend space. */
	None,

	/** How fast the entity moves over the ground, in units per second. */
	Speed,

	/** Which way the entity moves compared with where it faces, in degrees. 0 is forward, 90 is right, -90 is left. */
	Direction,

	/** Speed along the way the entity faces, in units per second. Negative is backward. */
	ForwardSpeed,

	/** Speed to the entity's right, in units per second. Negative is left. */
	RightSpeed,

	/** How fast the entity turns, in degrees per second. Positive is to the right. */
	TurnRate
};

/**
 * A blend space played on its own layer while the entity walks, runs or stands, so its movement blends smoothly instead
 * of switching from one gait to the next.
 *
 * The Gaits rows still choose the gait an entity reports and what shows when this layer cannot play. A pose, or an
 * action on layer 0, fades this layer out while it shows.
 */
USTRUCT(BlueprintType)
struct CROWDYMASS_API FCrowdyMassBlendLayerEntry
{
	GENERATED_BODY()

	/** The blend space to play. The bank must list it and every clip it samples; Sync Actions Into Bank adds both. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim")
	TSoftObjectPtr<UBlendSpace> BlendSpace;

	/** The bank layer to play it on, from 1 to 3. Layer 0 holds the gaits, poses and whole-body actions. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim", meta=(ClampMin="1", ClampMax="3"))
	int32 Layer = 1;

	/** What drives the blend space's horizontal axis. A one-axis blend space by speed needs Speed here. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim")
	ECrowdyMassBlendInput HorizontalInput = ECrowdyMassBlendInput::Direction;

	/** What drives the blend space's vertical axis. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim")
	ECrowdyMassBlendInput VerticalInput = ECrowdyMassBlendInput::Speed;

	/** Playback rate, where 1 is the speed it was authored at. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim", meta=(ClampMin="0.0"))
	float PlayRate = 1.0f;
};

/** A clip that loops on its own layer all the time, such as arms holding something while the legs walk. */
USTRUCT(BlueprintType)
struct CROWDYMASS_API FCrowdyMassLoopLayerEntry
{
	GENERATED_BODY()

	/** The clip to loop, on an Override layer. An additive clip cannot be used. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim")
	TSoftObjectPtr<UAnimSequence> Sequence;

	/** The bank layer to loop it on, from 1 to 3. Layer 0 holds the gaits, poses and whole-body actions. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim", meta=(ClampMin="1", ClampMax="3"))
	int32 Layer = 1;

	/** Playback rate, where 1 is the speed the clip was authored at. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim", meta=(ClampMin="0.0"))
	float PlayRate = 1.0f;

	/** How strongly the layer shows, from 0 to 1. A pose ranked Above Actions fades it out. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Crowdy Mass|Anim", meta=(ClampMin="0.0", ClampMax="1.0"))
	float Weight = 1.0f;
};

/** What one bank layer is used for. A layer has one use, because two would overwrite each other every frame. */
enum class ECrowdyMassLayerUse : uint8
{
	Unused,
	BlendSpace,
	Loop,
	Actions
};

/** One bank layer resolved against one anim set. */
struct FCrowdyMassResolvedLayer
{
	// The looping clip's sequence index, or the blend space's index in the bank.
	int32 BankIndex = INDEX_NONE;

	// A clip this layer accepts. A layer the engine has never been given a clip for costs it a write per row per frame.
	int32 IdleBankIndex = INDEX_NONE;

	float PlayRate = 1.0f;
	float Weight = 1.0f;

	// How far each axis may move before the blend is worked out again: a hundredth of the axis.
	FVector2f BlendTolerance = FVector2f::ZeroVector;

	ECrowdyMassLayerUse Use = ECrowdyMassLayerUse::Unused;
	ECrowdyMassBlendInput HorizontalInput = ECrowdyMassBlendInput::None;
	ECrowdyMassBlendInput VerticalInput = ECrowdyMassBlendInput::None;
};

/** How an entity is moving, in the terms a blended layer's axes are authored in. */
struct FCrowdyMassLayerMotion
{
	// Forward and right speed.
	FVector2f LocalVelocity = FVector2f::ZeroVector;
	float Speed = 0.0f;
	float TurnRate = 0.0f;
};

/** The value one axis reads out of Motion. */
CROWDYMASS_API float ReadCrowdyMassBlendInput(ECrowdyMassBlendInput Input, const FCrowdyMassLayerMotion& Motion);

/** Whether a blend already showing Held is close enough to Wanted to be left alone. */
CROWDYMASS_API bool HoldsCrowdyMassBlend(const FVector2f& Held, const FVector2f& Wanted, const FVector2f& Tolerance);

/** Moves a layer's weight toward Target over BlendSeconds. Zero BlendSeconds jumps there. */
CROWDYMASS_API float AdvanceCrowdyMassLayerWeight(float Weight, float Target, float DeltaSeconds, float BlendSeconds);

/** An action's weight on its own layer: full, then fading over its last BlendSeconds so the arm is not snapped back. */
CROWDYMASS_API float GetCrowdyMassLayeredActionTarget(float ElapsedSeconds, float DurationSeconds, float BlendSeconds);
