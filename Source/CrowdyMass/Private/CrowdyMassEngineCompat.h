#pragma once

#include "Animation/TransformProviderData.h"
#include "MassRepresentationAnimationProcessor.h"
#include "MassRepresentationFragments.h"
#include "MassRepresentationSubsystem.h"
#include "MassSkinnedMeshRepresentationTypes.h"
#include "Misc/EngineVersionComparison.h"

class USkinnedAsset;

namespace CrowdyMassEngineCompat
{
	inline UMassRepresentationSubsystem* GetRepresentationSubsystem(const FMassRepresentationSubsystemSharedFragment& Fragment)
	{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		return Fragment.GetRepresentationSubsystem();
#else
		return Fragment.RepresentationSubsystem;
#endif
	}

	inline int32 GetMeshInstanceAnimationCount(const FMassInstancedSkinnedMeshComponentSharedData& SharedData)
	{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		return SharedData.GetMeshInstanceAutoPlayData().Num();
#else
		return SharedData.GetMeshInstanceAnimationData().Num();
#endif
	}

	// A chunk's optional blend space and manual layer fragments; engines before 5.9 have neither.
	struct FAnimationLayerViews
	{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		TConstArrayView<FMassRepresentationAnimationBlendSpaceLayersFragment> BlendSpaceLayers;
		TConstArrayView<FMassRepresentationAnimationManualLayersFragment> ManualLayers;
#endif
	};

	inline void AddAnimationLayerRequirements(FMassEntityQuery& Query)
	{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		Query.AddRequirement<FMassRepresentationAnimationBlendSpaceLayersFragment>(EMassFragmentAccess::ReadOnly, EMassFragmentPresence::Optional);
		Query.AddRequirement<FMassRepresentationAnimationManualLayersFragment>(EMassFragmentAccess::ReadOnly, EMassFragmentPresence::Optional);
#endif
	}

	inline FAnimationLayerViews GetAnimationLayerViews(const FMassExecutionContext& Context)
	{
		FAnimationLayerViews Views;
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		Views.BlendSpaceLayers = Context.GetFragmentView<FMassRepresentationAnimationBlendSpaceLayersFragment>();
		Views.ManualLayers = Context.GetFragmentView<FMassRepresentationAnimationManualLayersFragment>();
#endif
		return Views;
	}

	inline void UpdateMeshAnimation(const FMassEntityHandle Entity, FMassInstancedSkinnedMeshInfo& MeshInfo,
		const FMassRepresentationAnimationFragment& Animation, const FAnimationLayerViews& Layers, const int32 EntityIndex,
		const float LODSignificance, const float PrevLODSignificance)
	{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		UMassConsumeInstancedSkinnedMeshAnimationProcessor::UpdateMeshAnimation(
			Entity, MeshInfo, Animation,
			Layers.BlendSpaceLayers.IsEmpty() ? nullptr : &Layers.BlendSpaceLayers[EntityIndex],
			Layers.ManualLayers.IsEmpty() ? nullptr : &Layers.ManualLayers[EntityIndex],
			LODSignificance, PrevLODSignificance);
#else
		UMassConsumeInstancedSkinnedMeshAnimationProcessor::UpdateMeshAnimation(
			Entity, MeshInfo, Animation.AnimData, LODSignificance, PrevLODSignificance);
#endif
	}

	inline uint32 GetUniqueAnimationCount(const UTransformProviderData* Provider, const USkinnedAsset* SkinnedAsset)
	{
		if (!Provider)
		{
			return 0u;
		}

#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		return Provider->GetUniqueAnimationCount(SkinnedAsset);
#else
		return Provider->GetUniqueAnimationCount();
#endif
	}
}
