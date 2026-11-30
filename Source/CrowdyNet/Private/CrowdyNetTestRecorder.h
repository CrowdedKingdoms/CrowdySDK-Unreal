#pragma once

#include "CoreMinimal.h"
#include "Network/CrowdyCpp/CrowdyCppReplicationSubsystem.h"
#include "Subsystem/CrowdyGameSession.h"
#include "UObject/Object.h"
#include "CrowdyNetTestRecorder.generated.h"

/** One OnPresenceChanged broadcast, as the delegate handed it over. */
struct FCrowdyRecordedPresence
{
	bool bPresent = false;
	FInt64Vector Chunk = {0, 0, 0};
	ECrowdyPresenceChange Reason = ECrowdyPresenceChange::NoAccess;
};

/** Records what the session's OnPresenceChanged and the replication subsystem's OnSendRefused hand the delegates bound to them. */
UCLASS(Transient)
class UCrowdyNetTestRecorder : public UObject
{
	GENERATED_BODY()

public:
	TArray<FCrowdyRecordedPresence> Presence;
	TArray<FCrowdySendRefusal> Refusals;

	UFUNCTION()
	void HandlePresenceChanged(bool bPresent, int64 ChunkX, int64 ChunkY, int64 ChunkZ, ECrowdyPresenceChange Reason)
	{
		Presence.Add({bPresent, FInt64Vector(ChunkX, ChunkY, ChunkZ), Reason});
	}

	UFUNCTION()
	void HandleSendRefused(const FCrowdySendRefusal& Refusal)
	{
		Refusals.Add(Refusal);
	}
};
