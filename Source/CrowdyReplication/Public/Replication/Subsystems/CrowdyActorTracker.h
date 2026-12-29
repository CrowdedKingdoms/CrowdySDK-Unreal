// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Core/FCrowdyTypeID.h"
#include "Core/UDP/Enums/ECrowdyMessageType.h"
#include "Core/UDP/Subscription/FCrowdySubscription.h"
#include "StructUtils/InstancedStruct.h"
#include "Subsystems/WorldSubsystem.h"
#include "Templates/SharedPointer.h"
#include "Data/FCrowdyGuidSet.h"
#include "Misc/ScopeRWLock.h"
#include "Serialization/CrowdyActorId.h"

#include <atomic>

#include "CrowdyActorTracker.generated.h"


class UCrowdyEntitySubsystem;
struct FActorUpdateNotificationMessage;
struct FCrowdyDelivery;

// Update Packet
USTRUCT(BlueprintType)
struct FCrowdyActorUpdate
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadWrite, Category="Crowdy SDK|Actor Update")
	FGuid UUID;

	UPROPERTY(BlueprintReadWrite, Category="Crowdy SDK|Actor Update")
	FInstancedStruct State;

	/**
	 * The message this update was decoded from, retained so the state is read where it was decoded instead of
	 * copied into every update. Empty on anything that reached a Blueprint, which carries State instead.
	 *
	 * Deliberately not a UPROPERTY, and it cannot become one: the game-thread delegate below is dynamic and
	 * marshals property by property, so this would be dropped in transit rather than diagnosed. Read through
	 * ResolveState, never directly, and see it for which of the two is set on which path.
	 */
	TSharedPtr<const FActorUpdateNotificationMessage, ESPMode::ThreadSafe> Message;

	/**
	 * The decoded state, from whichever of the two above is carrying it.
	 *
	 * Retaining the message keeps its decoded payload, which owns its storage. It does NOT keep the frame's
	 * octets, so nothing reached through here may read the message's views.
	 */
	CROWDYREPLICATION_API const FInstancedStruct& ResolveState() const;

	/** The extras entries the update carried after its state; empty on the Blueprint path, which has no message. */
	CROWDYREPLICATION_API TConstArrayView<uint8> ResolveExtras() const;

	UPROPERTY(BlueprintReadWrite, Category="Crowdy SDK|Actor Update")
	int64 ServerTimestamp = 0;

	// The entity class the sender named on the wire. Widened to int64 because the wire id is a uint32,
	// which UHT cannot expose, and this struct crosses a dynamic delegate whose marshalling copies
	// property by property: a plain C++ member here would be silently dropped in transit.
	UPROPERTY(BlueprintReadWrite, Category="Crowdy SDK|Actor Update")
	int64 ClassID = 0;

	// The payload type id the sender's state blob led with, kept even when no struct is registered for it here.
	// Widened from the wire's uint16 for the same reason as ClassID.
	UPROPERTY(BlueprintReadWrite, Category="Crowdy SDK|Actor Update")
	int32 PayloadTypeID = 0;
};



/**
 * Everything the server tells a client about an actor it has stopped considering present.
 *
 * There is no more than this on the wire: no actor that caused it and no free text. The chunk is the last
 * one the actor was seen in, which is where the notification was broadcast rather than where it went.
 */
USTRUCT(BlueprintType)
struct FCrowdyActorLeft
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	FGuid UUID;

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	ECrowdyActorLeftReason Reason = ECrowdyActorLeftReason::Stale;

	// The reason byte as it arrived. Reason folds every value the protocol reserves into Stale, so this is
	// the only way to tell a plain stale drop from a reason a later server named and this build cannot.
	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	int32 RawReason = 0;

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	int64 LastChunkX = 0;

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	int64 LastChunkY = 0;

	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	int64 LastChunkZ = 0;

	/** When the server said it, in milliseconds since the epoch. */
	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	int64 ServerTimestamp = 0;

	// Widened from the wire's uint8 because UHT cannot expose that width, and this struct crosses a
	// dynamic delegate whose marshalling would drop a plain C++ member.
	UPROPERTY(BlueprintReadOnly, Category="Crowdy SDK|Actor Tracker")
	int32 SequenceNumber = 0;
};

DECLARE_TS_MULTICAST_DELEGATE_OneParam(FOnTrackedActorUpdateBatch, const TArray<FCrowdyActorUpdate>&);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnActorUpdateGameThreadBatch, const TArray<FCrowdyActorUpdate>&, Updates);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnActorSpawnRequested, FGuid, UUID, FInstancedStruct, IntialState, int32, ActorCount);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnActorAppearedExtras, const FGuid& /*UUID*/, TConstArrayView<uint8> /*Extras*/);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnActorTimeoutRequested,FGuid, UUID, int32, ActorCount);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnActorLeftReported, const FCrowdyActorLeft&, ActorLeft, int32, ActorCount);



/**
 * 
 */
UCLASS(BlueprintType, meta=(DisplayName="Crowdy Actor Tracker"))
class CROWDYREPLICATION_API UCrowdyActorTracker : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCrowdyActorTracker, STATGROUP_Tickables); }

public:

	/**
	 * Updates for actors already on screen, handed on once a frame.
	 *
	 * Fires on the game thread: an actor already being tracked is routed straight from the receive path and
	 * never crosses a thread. C++ only.
	 */
	FOnTrackedActorUpdateBatch OnTrackedActorUpdates;

	//BP Path (Game Thread, opt-in)
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Actor Tracker|Events")
	FOnActorUpdateGameThreadBatch OnUpdatesGameThread;
	
	// Spawn Delegate
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Actor Tracker|Events")
	FOnActorSpawnRequested OnRemoteEntityAppeared;

	// The extras the appearing update carried, right after OnRemoteEntityAppeared. That update is never applied, so this is
	// the only time they are seen. The view is valid only during the call.
	FOnActorAppearedExtras OnRemoteEntityAppearedExtras;

	// Destroy/Despawn delegate
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Actor Tracker|Events")
	FOnActorTimeoutRequested OnRemoteEntityTimedOut;

	/**
	 * The server says a tracked actor is gone, which is a different claim from the timeout above.
	 *
	 * The timeout is this client noticing it has heard nothing; this is the server's own answer, and it
	 * carries the reason. Whichever of the two reaches an actor first is the only one that reports it, so
	 * an actor is never announced as gone twice.
	 */
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Actor Tracker|Events")
	FOnActorLeftReported OnRemoteEntityLeft;

	/**
	 * Every departure the server announces, including one for an actor this client was never holding.
	 *
	 * OnRemoteEntityLeft is suppressed in that case, so that one departure is never reported twice. Anything
	 * keeping its own per-sender state under the wire id still has to release it, and this is the only signal
	 * that reaches it: an actor whose updates never decoded, or that arrived past the tracked ceiling, would
	 * otherwise keep that state for the life of the world. The actor count is what it is after the departure.
	 */
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Actor Tracker|Events")
	FOnActorLeftReported OnRemoteEntityLeftAnnounced;

public:
	
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Actor Tracker")
	void ToggleOwnerTracking(const bool bEnable);

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Actor Tracker")
	void ToggleBroadcastUpdatesToGameThread(const bool bEnable);
	
	// The tracker's limits, from the map profile's Remote Entities; ignored once the tracker runs.
	void Configure(int32 InMaxTrackedActors, float InActorTimeoutThreshold);

	/**
	 * The entity class a tracked UUID declared on the wire, or CROWDY_INVALID_CLASS_ID if it is not
	 * tracked. C++ only: the id is a uint32 wire identity, which is neither resolvable by UHT nor a
	 * Blueprint property type.
	 */
	FCrowdyClassID GetClassIDForUUID(const FGuid& UUID) const;

	/** The remote entities this tracker holds now, so a listener that starts late can catch up. An entity can leave the list just before its timeout or left event reaches you, and one appearing in the same batch can be here and in On Remote Entity Appeared too, so handle both kinds of event as idempotent. */
	UFUNCTION(BlueprintCallable, BlueprintPure = false, Category = "Crowdy SDK|Actor Tracker")
	TArray<FGuid> GetTrackedRemoteEntities() const;

	// The payload type id a tracked UUID's first update carried, or CROWDY_INVALID_TYPE_ID if it is not tracked.
	FCrowdyTypeID GetPayloadTypeIDForUUID(const FGuid& UUID) const;

	// The 32 octets a tracked actor sends under: its owner's since it last changed hands, else those of its first update as they arrived. False if it is not tracked or none was kept.
	bool FindWireId(const FGuid& UUID, FCrowdyActorId& OutWireId) const;

	// Whether an update has arrived under the id the entity sends under now. The server delivers a targeted message to whoever sent that id, so until one has, a message to it may reach nobody.
	bool HasHeardCurrentWireId(const FGuid& UUID) const;

	// A re-key moved an entity this client still owns to its new id: a wire id kept for it since it changed hands
	// follows the new owner, with no change of owner announced.
	void RepointWireId(const FGuid& NetID, const FGuid& NewWriterID);

	// Whether Update is a Game Kit starter's actor rather than one of the SDK's own; the type id is read first, as it costs nothing.
	static bool IsKitActorUpdate(const FCrowdyActorUpdate& Update);

	/**
	 * Take one delivered departure, and announce it.
	 *
	 * The subscription calls this; it is public so which of the two departure delegates fires, and for which
	 * actor, can be driven without a socket. That is the only way to tell a tracker that suppresses a second
	 * report of one departure from one that announces nothing at all.
	 */
	void HandleActorLeftDelivery(const FCrowdyDelivery& Delivery);

#if WITH_DEV_AUTOMATION_TESTS
	/**
	 * Record an actor as being tracked, the way a completed spawn does.
	 *
	 * Whether this client is holding an actor decides which of the two departure delegates a leave reaches. This
	 * puts a tracker into that state directly so a case can drive the departure that follows.
	 */
	void MarkActorTrackedForTest(const FGuid& UUID);

	// What the game thread records for a batch of appearing entities before announcing them.
	void RecordAppearancesForTest(const TArray<FCrowdyActorUpdate>& Appeared) { RecordAppearances(Appeared); }
	bool ForgetTrackedActorForTest(const FGuid& UUID) { return ForgetTrackedActor(UUID); }
	void QueueAppearancesForTest(const TArray<FCrowdyActorUpdate>& Appeared);
	void FlushAppearancesForTest() { FlushAppearances(); }

	void StartForTest() { Start(); }
	void EnqueueUpdateForTest(FCrowdyActorUpdate Update);
	int32 NumPendingAppearancesForTest() const { return PendingAppearances.Num(); }

	// Notes Updates as heard SecondsAgo.
	void NoteHeardForTest(const TArray<FCrowdyActorUpdate>& Updates, double SecondsAgo);
	void GatherForTest(const TArray<FCrowdyActorUpdate>& Updates) { TrackedUpdates.Append(Updates); }
	const TArray<FCrowdyActorUpdate>& GetGatheredForTest() const { return TrackedUpdates; }
	void DropForgedKitUpdatesForTest() { DropForgedKitUpdates(); }
	void CheckTimeoutsForTest() { CheckTimeouts(); }
	void HandleActorUpdateDeliveryForTest(const FCrowdyDelivery& Delivery) { HandleActorUpdateDelivery(Delivery); }
	void HandleEntityOwnerChangedForTest(const FGuid& NetID, const FGuid& NewWriterID) { HandleEntityOwnerChanged(nullptr, NetID, NewWriterID, FGuid()); }
	void SetLocalUUIDForTest(const FString& UUID) { SetLocalUUID(UUID); }
	void HandleEntityUnregisteredForTest(const FGuid& NetID) { HandleEntityUnregistered(NetID); }
	void BackdateHeardForTest(const FGuid& UUID, const double SecondsAgo)
	{
		FWriteScopeLock W(LastUpdateLock);
		if (double* Heard = LastUpdateTimes.Find(UUID))
		{
			*Heard = FPlatformTime::Seconds() - SecondsAgo;
		}
	}
	double HeardAgeForTest(const FGuid& UUID)
	{
		FReadScopeLock R(LastUpdateLock);
		const double* Heard = LastUpdateTimes.Find(UUID);
		return Heard ? FPlatformTime::Seconds() - *Heard : -1.0;
	}
	void CheckKitTimeoutsForTest() { CheckKitTimeouts(); }
	void SetKitActorTimeoutForTest(float Seconds) { KitActorTimeout = Seconds; }
	bool IsHeardForTest(const FGuid& UUID) const { return LastUpdateTimes.Contains(UUID) || KitLastUpdateTimes.Contains(UUID); }
	bool IsHeardAsKitActorForTest(const FGuid& UUID) const { return KitLastUpdateTimes.Contains(UUID); }
	bool IsTrackedForTest(const FGuid& UUID) const { return TrackedUUIDs.IsValid() && TrackedUUIDs->Contains(UUID); }
#endif

private:

	// The tracker is the single, unfiltered consumer of actor updates; released on Deinitialize.
	FCrowdySubscription ActorUpdateSubscription;

	// Server-confirmed departures, on the same terms; released on Deinitialize.
	FCrowdySubscription ActorLeftSubscription;

	void HandleActorUpdateDelivery(const FCrowdyDelivery& Delivery);

	/**
	 * Drop everything this tracker knows about one actor, answering whether it was being tracked at all.
	 *
	 * Erasing the last-update time is what stops the timeout check reporting the same actor a second time.
	 * Nothing is remembered about the actor afterwards, so a later update for it spawns it again, which is
	 * what the protocol calls a rejoin.
	 */
	bool ForgetTrackedActor(const FGuid& UUID);

	// Forgets an actor heard but not announced yet, so nothing appears for it.
	void DropPendingAppearance(const FGuid& UUID);

	// What is already on screen, and what is on its way there. Whether an inbound update is an existing actor or a new
	// one is decided by asking these two, which is why a wrong answer from either spawns a duplicate.
	TUniquePtr<FCrowdyGuidSet> TrackedUUIDs;
	TUniquePtr<FCrowdyGuidSet> PendingSpawns;
	
	// Updates for actors already on screen, gathered where they are received and handed on once a frame. Reset rather than emptied, so the frame's capacity is paid for once.
	TArray<FCrowdyActorUpdate> TrackedUpdates;

	bool bStarted = false;
	std::atomic<bool> bReportedTrackingAtCapacity { false };
	std::atomic<bool> bReportedGatheredBacklogDiscarded { false };

	//Timeout
	TMap<FGuid, double> LastUpdateTimes;
	mutable FRWLock LastUpdateLock;
	FTimerHandle TimeoutTimerHandle;

	// Game Kit actors, timed out apart on their own short bound, under LastUpdateLock as well. Swept from Tick after the
	// frame's updates are noted, so a long frame or a pause is not read as every kit actor going silent.
	TMap<FGuid, double> KitLastUpdateTimes;
	float KitSweepElapsed = 0.0f;

	// Under LastUpdateLock: notes each update's actor as heard at Now, a kit actor in its own map, by what it appeared as.
	// Fills OutClassChanges, when given, with the actors an update names another class for.
	void NoteHeardLocked(TConstArrayView<FCrowdyActorUpdate> Updates, double Now, TSet<FGuid>* OutClassChanges = nullptr);
	void CheckKitTimeouts();

	// A kit update for an actor that appeared as one of the SDK's own is forged: it would mark that actor a kit actor and time it out.
	void DropForgedKitUpdates();

	// The entity class each tracked UUID declared on the wire, so the actor manager can resolve a class
	// from the message rather than inferring one from the state struct, where two classes sharing a
	// struct collapse into whichever registered last.
	//
	// Written when an entity appears and erased when it goes, never per update: an entity that claims another
	// class goes and appears again, and LastUpdateTimes above is already the one map this path writes on every
	// update. The payload type id rides along so a park that cannot resolve the
	// state struct can still say which id arrived.
	struct FAppearedIds
	{
		FCrowdyClassID ClassID = CROWDY_INVALID_CLASS_ID;
		FCrowdyTypeID PayloadTypeID = CROWDY_INVALID_TYPE_ID;
		bool bKitActor = false;
		// Of the update it appeared with.
		int64 ServerTimestamp = 0;
		// It appeared as this class by changing to it.
		bool bChangedClass = false;
		FCrowdyActorId WireId;
	};
	TMap<FGuid, FAppearedIds> AppearedIdsByUUID;
	mutable FRWLock AppearedIdsLock;

	static bool NamesAnotherClass(const FAppearedIds& Appeared, const FCrowdyActorUpdate& Update);

	// Bounds what a sender that keeps naming another class costs everyone who watches it. The first change is free: a player's
	// chosen pawn often replaces the default one just after they join.
	static constexpr int64 MinMsBetweenClassChanges = 1000;

	// Class ids already reported as not loaded here. Capped, since a sender picks them.
	static constexpr int32 MaxReportedClasses = 32;
	TSet<int64> ReportedUnloadedClasses;

	// Releases each candidate whose newest gathered update names another class this client can draw, then announces it again as that class.
	void ReappearUnderNewClass(const TSet<FGuid>& Candidates);

	// True when an update under WireId does not speak for NetID: the entity moved to another id, or an owner-tagged id
	// names an entity this client already hears under a different one. An ordinary id pays one byte read.
	bool IsRetiredWireId(const FGuid& NetID, const FCrowdyActorId& WireId) const;

	UFUNCTION()
	void HandleEntityOwnerChanged(AActor* TargetEntity, const FGuid& NetID, const FGuid& NewWriterID, const FGuid& PreviousWriterID);

	UFUNCTION()
	void HandleEntityUnregistered(const FGuid& NetID);

	TWeakObjectPtr<UCrowdyEntitySubsystem> EntitySubsystem;

	struct FMovedWireId
	{
		FCrowdyActorId WireId;
		bool bHeard = false;
	};

	// Entities that changed hands while this client watched. Never expired by time: a lagging old owner keeps sending.
	TMap<FGuid, FMovedWireId> CurrentWireIds;

	// Written on the game thread before the appearance broadcast, since a listener resolves the class during it.
	void RecordAppearances(const TArray<FCrowdyActorUpdate>& Appeared);

	// Appearances handed over by the receive path, announced on the next Tick. Game thread only.
	TArray<FCrowdyActorUpdate> PendingAppearances;
	void FlushAppearances();
	
	//Config
	int32 MaxTrackedActors = 1024;
	float ActorTimeoutThreshold = 12.0f;
	float KitActorTimeout = 1.0f;

	//State
	FGuid LocalUUID;

	// The ids this client sent under before LocalUUID, newest last, which its own updates may still carry.
	static constexpr int32 MaxRetiredLocalUUIDs = 4;
	TArray<FGuid, TInlineAllocator<MaxRetiredLocalUUIDs>> RetiredLocalUUIDs;
	bool bOwnerTrackingEnabled = true;
	bool bBroadcastUpdatesToGameThread = false;
	
	std::atomic<int32> NumOfTrackedActors { 0 };

private:
	
	void Start();

	void EnqueueUpdate(FCrowdyActorUpdate&& Update);

	/**
	 * Hand on everything gathered for actors already on screen, and record that they were heard from.
	 *
	 * Done here rather than per update so the timeout map is written once a frame instead of once a
	 * message. Runs even with nothing subscribed, because the timeout bookkeeping is not optional.
	 */
	void FlushTrackedUpdates();

	/** The ceiling on gathered updates, past which the backlog is discarded rather than grown. */
	static int32 GetMaxGatheredUpdates();

	/**
	 * Throw away gathered updates nothing has consumed, keeping the actors alive.
	 *
	 * Only reachable while the world tick is not running and the receive path is, which the core ticker
	 * makes possible. What is discarded is superseded view state, and every actor is still recorded as
	 * having been heard from so none of them times out over it.
	 */
	void DiscardGatheredBacklog();

	bool LoadDeveloperSettings();
	/**
	 * Say once that the tracked actor ceiling has been reached, so remote actors beyond it are being ignored.
	 *
	 * Worth its own report because the symptom does not look like a limit: the actors already present carry on
	 * updating normally and the new ones simply never appear.
	 */
	void ReportTrackingAtCapacity();

	void CheckTimeouts();
	// Silence is the seconds the actors went unheard, for the trace.
	void ProcessTimedOutActors(TArray<FGuid> TimedOut, float Silence);
	
	UFUNCTION()
	void SetLocalUUID(FString NewUUID);
	
};
