#pragma once

#include "CoreMinimal.h"
#include "MassEntityTraitBase.h"
#include "CrowdyMassRemoteEntityTrait.generated.h"

UCLASS(EditInlineNew, CollapseCategories, meta=(DisplayName="Crowdy Remote Entity"))
class CROWDYMASS_API UCrowdyMassRemoteEntityTrait : public UMassEntityTraitBase
{
	GENERATED_BODY()

public:
	/** Also measure whether the camera can see each entity, so the visible distances of its level of detail settings apply. Off, every entity uses the base distances. */
	UPROPERTY(EditAnywhere, Category="Crowdy Mass", meta=(DisplayName="Use Visible Distances", ToolTip="Measures whether the camera can see each entity as well as how far away it is, so the Visible LOD Distances of the visualization trait apply to the ones it sees. Off, every entity uses the Base LOD Distances. Turned on by itself for a class with a near tier actor."))
	bool bUseVisibleDistances = false;

	virtual void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;
};
