#include "Assets/CrowdyMassAnimLayers.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceTransformProviderData.h"
#include "Animation/BlendSpace.h"
#include "Animation/MirrorDataTable.h"
#include "Assets/CrowdyMassAnimSet.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UnrealType.h"

namespace
{
	bool GAdditiveLayers = false;
	FAutoConsoleVariableRef CVarAdditiveLayers(TEXT("crowdy.mass.anim.additivelayers"), GAdditiveLayers,
		TEXT("Play additive layers of an animation bank. Off, because Unreal 5.9.0 multiplies a bone's scale by an additive clip's scale difference, which is zero, and the body shrinks away."));

	bool CrowdyMassLayerIsAdditive(const FAnimSequenceTransformProviderLayer& Layer)
	{
		return Layer.BlendMode == EAnimSequenceTransformProviderLayerBlendMode::Additive;
	}

	bool CrowdyMassLayerAccepts(const FAnimSequenceTransformProviderLayer& Layer, const UAnimationAsset& Animation)
	{
		const bool bAdditiveLayer = CrowdyMassLayerIsAdditive(Layer);
		return Animation.IsValidAdditive() == bAdditiveLayer && (GAdditiveLayers || !bAdditiveLayer);
	}

	int32 CrowdyMassFindBankClip(const UAnimSequenceTransformProviderData& Bank, const UAnimationAsset* Clip, const bool bMirrored)
	{
		return !Clip ? INDEX_NONE : Bank.GetSequences().IndexOfByPredicate([Clip, bMirrored](const FAnimSequenceTransformProviderSequence& Entry)
		{
			return Entry.Sequence == Clip && Entry.bMirrored == bMirrored;
		});
	}

	int32 CrowdyMassFindBankBlendSpace(const UAnimSequenceTransformProviderData& Bank, const UBlendSpace* BlendSpace)
	{
		return !BlendSpace ? INDEX_NONE : Bank.GetBlendSpaces().IndexOfByPredicate([BlendSpace](const FAnimSequenceTransformProviderBlendSpace& Entry)
		{
			return Entry.BlendSpace == BlendSpace;
		});
	}

	// Why the engine would refuse a bank that lists BlendSpace, or null. It refuses the whole bank, not only the one layer.
	const TCHAR* CrowdyMassBlendSpaceFault(const UBlendSpace& BlendSpace, const UAnimSequenceTransformProviderData* Bank)
	{
		// The bank's own accessor is private.
		const FObjectProperty* MirrorProperty = FindFProperty<FObjectProperty>(UAnimSequenceTransformProviderData::StaticClass(), TEXT("MirrorDataTable"));
		const UObject* BankMirrorTable = MirrorProperty && Bank ? MirrorProperty->GetObjectPropertyValue_InContainer(Bank) : nullptr;

		const TArray<FBlendSample>& Samples = BlendSpace.GetBlendSamples();
		if (Samples.IsEmpty() || Samples.ContainsByPredicate([](const FBlendSample& Sample) { return !Sample.Animation; }))
		{
			return TEXT("has no samples, or a sample with no animation. Fix the blend space");
		}
		const bool bMirrors = Samples.ContainsByPredicate([](const FBlendSample& Sample) { return Sample.bMirror; });
		return bMirrors && (!BankMirrorTable || static_cast<const UObject*>(BlendSpace.GetMirrorDataTable()) != BankMirrorTable)
			? TEXT("mirrors a sample with a Mirror Data Table the animation bank does not use. Set the bank's Mirror Data Table to the blend space's")
			: nullptr;
	}

	bool CrowdyMassBankHasEverySample(const UAnimSequenceTransformProviderData& Bank, const UBlendSpace& BlendSpace)
	{
		const TArray<FBlendSample>& Samples = BlendSpace.GetBlendSamples();
		return !Samples.IsEmpty() && !Samples.ContainsByPredicate([&Bank](const FBlendSample& Sample)
		{
			return CrowdyMassFindBankClip(Bank, Sample.Animation, Sample.bMirror) == INDEX_NONE;
		});
	}
}

float ReadCrowdyMassBlendInput(const ECrowdyMassBlendInput Input, const FCrowdyMassLayerMotion& Motion)
{
	switch (Input)
	{
	case ECrowdyMassBlendInput::Speed:
		return Motion.Speed;
	case ECrowdyMassBlendInput::Direction:
		return FMath::RadiansToDegrees(FMath::Atan2(Motion.LocalVelocity.Y, Motion.LocalVelocity.X));
	case ECrowdyMassBlendInput::ForwardSpeed:
		return Motion.LocalVelocity.X;
	case ECrowdyMassBlendInput::RightSpeed:
		return Motion.LocalVelocity.Y;
	case ECrowdyMassBlendInput::TurnRate:
		return Motion.TurnRate;
	default:
		return 0.0f;
	}
}

bool HoldsCrowdyMassBlend(const FVector2f& Held, const FVector2f& Wanted, const FVector2f& Tolerance)
{
	return FMath::Abs(Held.X - Wanted.X) <= Tolerance.X && FMath::Abs(Held.Y - Wanted.Y) <= Tolerance.Y;
}

float AdvanceCrowdyMassLayerWeight(const float Weight, const float Target, const float DeltaSeconds, const float BlendSeconds)
{
	return BlendSeconds > UE_KINDA_SMALL_NUMBER
		? FMath::FInterpConstantTo(Weight, Target, DeltaSeconds, 1.0f / BlendSeconds)
		: Target;
}

float GetCrowdyMassLayeredActionTarget(const float ElapsedSeconds, const float DurationSeconds, const float BlendSeconds)
{
	return ElapsedSeconds < DurationSeconds - BlendSeconds ? 1.0f : 0.0f;
}

bool UCrowdyMassAnimSet::UsesLayers() const
{
	return !BlendLayers.IsEmpty() || !LoopLayers.IsEmpty()
		|| Actions.ContainsByPredicate([](const FCrowdyMassActionEntry& Action) { return Action.Layer > 0; });
}

uint32 FCrowdyMassResolvedAnimSet::HashBankLayers(const UAnimSequenceTransformProviderData& Bank)
{
	uint32 Hash = HashCombine(static_cast<uint32>(Bank.GetLayers().Num()), static_cast<uint32>(GAdditiveLayers));
	for (const FAnimSequenceTransformProviderLayer& Layer : Bank.GetLayers())
	{
		Hash = HashCombine(Hash, static_cast<uint32>(Layer.BlendMode));
	}
	for (const FAnimSequenceTransformProviderBlendSpace& Entry : Bank.GetBlendSpaces())
	{
		Hash = HashCombine(Hash, GetTypeHash(FObjectKey(Entry.BlendSpace)));
	}
	return Hash;
}

void FCrowdyMassResolvedAnimSet::BuildLayers(const UCrowdyMassAnimSet& AnimSet, const UAnimSequenceTransformProviderData& Bank)
{
	const TArray<FAnimSequenceTransformProviderLayer>& Layers = Bank.GetLayers();
	const TArray<FAnimSequenceTransformProviderSequence>& Sequences = Bank.GetSequences();
	BankLayersHash = HashBankLayers(Bank);

	ResolvedLayers.Reset();
	ResolvedLayers.SetNum(Layers.Num());
	for (int32 LayerIndex = 1; LayerIndex < ResolvedLayers.Num(); ++LayerIndex)
	{
		ResolvedLayers[LayerIndex].IdleBankIndex = Sequences.IndexOfByPredicate([&Layer = Layers[LayerIndex]](const FAnimSequenceTransformProviderSequence& Entry)
		{
			return Entry.Sequence && CrowdyMassLayerAccepts(Layer, *Entry.Sequence);
		});
	}

	auto FindFreeLayer = [this](const int32 LayerIndex) -> FCrowdyMassResolvedLayer*
	{
		const bool bFree = LayerIndex > 0 && ResolvedLayers.IsValidIndex(LayerIndex) && ResolvedLayers[LayerIndex].Use == ECrowdyMassLayerUse::Unused;
		return bFree ? &ResolvedLayers[LayerIndex] : nullptr;
	};

	for (const FCrowdyMassBlendLayerEntry& Entry : AnimSet.BlendLayers)
	{
		FCrowdyMassResolvedLayer* Layer = FindFreeLayer(Entry.Layer);
		const UBlendSpace* BlendSpace = Entry.BlendSpace.Get();
		const int32 BankIndex = CrowdyMassFindBankBlendSpace(Bank, BlendSpace);
		if (!Layer || BankIndex == INDEX_NONE || !CrowdyMassLayerAccepts(Layers[Entry.Layer], *BlendSpace) || !CrowdyMassBankHasEverySample(Bank, *BlendSpace))
		{
			continue;
		}
		Layer->Use = ECrowdyMassLayerUse::BlendSpace;
		Layer->BankIndex = BankIndex;
		Layer->PlayRate = Entry.PlayRate;
		Layer->HorizontalInput = Entry.HorizontalInput;
		Layer->VerticalInput = Entry.VerticalInput;
		Layer->BlendTolerance.X = 0.01f * BlendSpace->GetBlendParameter(0).GetRange();
		Layer->BlendTolerance.Y = 0.01f * BlendSpace->GetBlendParameter(1).GetRange();
	}

	for (const FCrowdyMassLoopLayerEntry& Entry : AnimSet.LoopLayers)
	{
		FCrowdyMassResolvedLayer* Layer = FindFreeLayer(Entry.Layer);
		const UAnimSequence* Clip = Entry.Sequence.Get();
		const int32 BankIndex = CrowdyMassFindBankClip(Bank, Clip, false);
		if (!Layer || BankIndex == INDEX_NONE || !CrowdyMassLayerAccepts(Layers[Entry.Layer], *Clip))
		{
			continue;
		}
		Layer->Use = ECrowdyMassLayerUse::Loop;
		Layer->BankIndex = BankIndex;
		Layer->PlayRate = Entry.PlayRate;
		Layer->Weight = FMath::Clamp(Entry.Weight, 0.0f, 1.0f);
	}

	const int32 ActionCount = FMath::Min(ResolvedActions.Num(), AnimSet.Actions.Num());
	for (int32 ActionIndex = 0; ActionIndex < ActionCount; ++ActionIndex)
	{
		FCrowdyMassResolvedAction& Action = ResolvedActions[ActionIndex];
		const int32 LayerIndex = AnimSet.Actions[ActionIndex].Layer;
		Action.Layer = 0;
		if (LayerIndex <= 0 || Action.PrimaryBankIndex == INDEX_NONE)
		{
			continue;
		}

		const UAnimSequence& Clip = *Sequences[Action.PrimaryBankIndex].Sequence;
		const bool bUsable = ResolvedLayers.IsValidIndex(LayerIndex) && CrowdyMassLayerAccepts(Layers[LayerIndex], Clip)
			&& (ResolvedLayers[LayerIndex].Use == ECrowdyMassLayerUse::Unused || ResolvedLayers[LayerIndex].Use == ECrowdyMassLayerUse::Actions);
		if (bUsable)
		{
			ResolvedLayers[LayerIndex].Use = ECrowdyMassLayerUse::Actions;
			Action.Layer = LayerIndex;
			// A clip shorter than its own fades would never reach full strength.
			Action.BlendSeconds = FMath::Min(AnimSet.Actions[ActionIndex].LayerBlendSeconds, 0.25f * Action.DurationSeconds);
			continue;
		}

		// Better seen on the whole body than not at all, unless layer 0 cannot play the clip either.
		if (!CrowdyMassLayerAccepts(Layers[0], Clip))
		{
			Action = FCrowdyMassResolvedAction();
		}
	}
}

void UCrowdyMassAnimSet::ForEachLayerProblem(const UAnimSequenceTransformProviderData& BankData, TFunctionRef<void(const FString&)> Report) const
{
	const TArray<FAnimSequenceTransformProviderLayer>& Layers = BankData.GetLayers();
	TMap<int32, FString> LayerUsers;

	auto CheckLayer = [this, &Layers, &LayerUsers, &Report](const FString& Label, const int32 LayerIndex, const UAnimationAsset* Animation, const FString& Use)
	{
		if (LayerIndex == 0)
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s plays on layer 0, which holds the gaits, poses and whole-body actions, so it is not played. Use layer 1 to 3."), *GetName(), *Label));
			return;
		}
		if (!Layers.IsValidIndex(LayerIndex))
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s plays on layer %d, but the animation bank's highest layer is %d. Add the layer to the bank's Layers."),
				*GetName(), *Label, LayerIndex, Layers.Num() - 1));
			return;
		}
		const bool bAdditiveLayer = CrowdyMassLayerIsAdditive(Layers[LayerIndex]);
		if (bAdditiveLayer && !GAdditiveLayers)
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s plays on layer %d, which is additive. Unreal 5.9 shrinks the body away on an additive layer, so the layer is not used. Use an Override layer with a bone mask and an animation that is not additive."),
				*GetName(), *Label, LayerIndex));
		}
		else if (Animation && !CrowdyMassLayerAccepts(Layers[LayerIndex], *Animation))
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s plays '%s' on layer %d, which is %s. Use %s, or change the layer's Blend Mode in the bank."),
				*GetName(), *Label, *Animation->GetName(), LayerIndex, bAdditiveLayer ? TEXT("an additive layer") : TEXT("an override layer"),
				bAdditiveLayer ? TEXT("an additive animation") : TEXT("an animation that is not additive")));
		}

		// At full strength a layer replaces what is under it on the bones it covers.
		auto Covers = [&Layers, LayerIndex](const int32 Upper)
		{
			return Upper > LayerIndex && Layers.IsValidIndex(Upper) && Layers[Upper].BlendMode == EAnimSequenceTransformProviderLayerBlendMode::Override
				&& (Layers[Upper].BoneMaskProfileName.IsNone() || Layers[Upper].BoneMaskProfileName == Layers[LayerIndex].BoneMaskProfileName);
		};
		const FCrowdyMassBlendLayerEntry* Blend = BlendLayers.FindByPredicate([&Covers](const FCrowdyMassBlendLayerEntry& Entry) { return Covers(Entry.Layer); });
		const FCrowdyMassLoopLayerEntry* Loop = LoopLayers.FindByPredicate([&Covers](const FCrowdyMassLoopLayerEntry& Entry) { return Entry.Weight >= 1.0f && Covers(Entry.Layer); });
		if (Blend || Loop)
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s plays on layer %d, under the %s on layer %d, which covers it. Put it on a higher layer."),
				*GetName(), *Label, LayerIndex, Blend ? TEXT("blend space") : TEXT("looping clip"), Blend ? Blend->Layer : Loop->Layer));
		}

		const FString& FirstUse = LayerUsers.FindOrAdd(LayerIndex, Use);
		if (FirstUse != Use)
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s and %s both use layer %d, so only one of them can show. Give each its own layer."),
				*GetName(), *FirstUse, *Use, LayerIndex));
		}
	};

	for (int32 Row = 0; Row < BlendLayers.Num(); ++Row)
	{
		const FString Label = FString::Printf(TEXT("Blend Layers row %d"), Row);
		const UBlendSpace* BlendSpace = BlendLayers[Row].BlendSpace.Get();
		CheckLayer(Label, BlendLayers[Row].Layer, BlendSpace, Label);
		if (CrowdyMassFindBankBlendSpace(BankData, BlendSpace) == INDEX_NONE)
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s has no Blend Space the animation bank lists ('%s'). Use Sync Actions Into Bank to add it."),
				*GetName(), *Label, *BlendLayers[Row].BlendSpace.ToString()));
			continue;
		}
		if (const TCHAR* Fault = CrowdyMassBlendSpaceFault(*BlendSpace, &BankData))
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s plays '%s', which %s. Until then nothing that uses this animation bank animates."),
				*GetName(), *Label, *BlendSpace->GetName(), Fault));
			continue;
		}
		if (!CrowdyMassBankHasEverySample(BankData, *BlendSpace))
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s plays '%s', which samples clips the animation bank does not hold. Until it holds them, nothing that uses the bank animates. Use Sync Actions Into Bank to add them."),
				*GetName(), *Label, *BlendSpace->GetName()));
		}
	}

	for (int32 Row = 0; Row < LoopLayers.Num(); ++Row)
	{
		const FString Label = FString::Printf(TEXT("Loop Layers row %d"), Row);
		const UAnimSequence* Clip = LoopLayers[Row].Sequence.Get();
		CheckLayer(Label, LoopLayers[Row].Layer, Clip, Label);
		if (CrowdyMassFindBankClip(BankData, Clip, false) == INDEX_NONE)
		{
			Report(FString::Printf(TEXT("CrowdyMassAnimSet %s: %s has no Sequence the animation bank holds ('%s'). Use Sync Actions Into Bank to add it."),
				*GetName(), *Label, *LoopLayers[Row].Sequence.ToString()));
		}
	}

	for (const FCrowdyMassActionEntry& Action : Actions)
	{
		if (Action.Layer > 0)
		{
			const TArray<FAnimSequenceTransformProviderSequence>& Sequences = BankData.GetSequences();
			const UAnimSequence* Clip = Sequences.IsValidIndex(Action.PrimaryIndex) ? Sequences[Action.PrimaryIndex].Sequence.Get() : Action.Sequence.Get();
			CheckLayer(FString::Printf(TEXT("action %s"), *Action.ActionName.ToString()), Action.Layer, Clip, TEXT("the actions"));
		}
	}
}

#if WITH_EDITOR
void UCrowdyMassAnimSet::ComputeLayerBankSync(const TArray<FAnimSequenceTransformProviderBlendSpace>& CurrentBlendSpaces,
	const UAnimSequenceTransformProviderData* BankData, FCrowdyMassActionBankSync& OutSync) const
{
	OutSync.BlendSpaces = CurrentBlendSpaces;
	OutSync.AppendedBlendSpaces = 0;
	OutSync.RefusedBlendSpaces.Reset();

	auto AppendMissingClip = [&OutSync](UAnimSequence* Clip, const bool bMirrored)
	{
		const bool bPresent = !Clip || OutSync.Bank.ContainsByPredicate([Clip, bMirrored](const FAnimSequenceTransformProviderSequence& Entry)
		{
			return Entry.Sequence == Clip && Entry.bMirrored == bMirrored;
		});
		if (bPresent)
		{
			return;
		}
		FAnimSequenceTransformProviderSequence& Appended = OutSync.Bank.AddDefaulted_GetRef();
		Appended.Sequence = Clip;
		Appended.bMirrored = bMirrored;
		++OutSync.AppendedSlots;
	};

	for (const FCrowdyMassLoopLayerEntry& Entry : LoopLayers)
	{
		AppendMissingClip(Entry.Sequence.LoadSynchronous(), false);
	}

	for (const FCrowdyMassBlendLayerEntry& Entry : BlendLayers)
	{
		UBlendSpace* BlendSpace = Entry.BlendSpace.LoadSynchronous();
		if (!BlendSpace)
		{
			continue;
		}
		if (const TCHAR* Fault = CrowdyMassBlendSpaceFault(*BlendSpace, BankData))
		{
			OutSync.RefusedBlendSpaces.Add(FString::Printf(TEXT("'%s' %s"), *BlendSpace->GetName(), Fault));
			continue;
		}
		for (const FBlendSample& Sample : BlendSpace->GetBlendSamples())
		{
			AppendMissingClip(Cast<UAnimSequence>(Sample.Animation), Sample.bMirror);
		}
		if (!OutSync.BlendSpaces.ContainsByPredicate([BlendSpace](const FAnimSequenceTransformProviderBlendSpace& Listed) { return Listed.BlendSpace == BlendSpace; }))
		{
			OutSync.BlendSpaces.AddDefaulted_GetRef().BlendSpace = BlendSpace;
			++OutSync.AppendedBlendSpaces;
		}
	}
}
#endif
