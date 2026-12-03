#pragma once

#include "CoreMinimal.h"
#include "CrowdyVoiceBusSend.generated.h"

class UAudioBus;

/** Where a channel's received voice is copied besides its usual output, after the same mutes and volumes. */
USTRUCT()
struct CROWDYVOICE_API FCrowdyVoiceBusSend
{
	GENERATED_BODY()

	UPROPERTY(Transient)
	TObjectPtr<UAudioBus> Bus;

	float SendLevel = 1.0f;

	/** The channel plays only into Bus, not through its usual output. */
	bool bOutputToBusOnly = false;
};
