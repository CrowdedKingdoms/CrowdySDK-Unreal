// Fill out your copyright notice in the Description page of Project Settings.


#include "Replication/Subsystems/CrowdyActorTracker.h"
#include "CrowdyReplicationLog.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Messages/Actor/FActorLeftNotification.h"
#include "Messages/Actor/FActorUpdateNotificationMessage.h"
#include "Messages/Actor/FActorUpdateRequestMessage.h"
#include "Messages/Actor/FCrowdyKitActorState.h"
#include "Subsystem/CrowdyGameSession.h"
#include "Core/CrowdySDKBridgeSubsystem.h"
#include "Internal/FCrowdyServiceRegistry.h"
#include "Replication/Subsystems/CrowdyEntitySubsystem.h"
#include "TimerManager.h"
#include "Utils/CrowdySDKDeveloperSettings.h"
#include "Utils/SerializationFunctionLibrary.h"
#include "Utils/UCrowdyClassRegistry.h"
#include "UObject/WeakObjectPtrTemplates.h"

namespace
{
	// How often the staleness sweep runs, independent of how old an entity has to be for it to act. Keeping
	// this well below the threshold is what makes the wait for a silent entity close to the threshold rather
	// than up to twice it, and it is cheap: one pass over the last-update times.
	constexpr float CrowdyActorTimeoutSweepSeconds = 2.0f;

	// Several frames of a full receive budget, so an ordinary hitch keeps everything and only a stall
	// that the world tick is not answering at all reaches it.
	TAutoConsoleVariable<int32> CVarCrowdyTrackerMaxGatheredUpdates(
		TEXT("crowdy.replication.tracker.maxgatheredupdates"),
		8192,
		TEXT("How many actor updates for already-tracked actors may be gathered before the backlog is "
			"discarded (default 8192). Reached only when the world tick is not consuming them."),
		ECVF_Default);
}

const FInstancedStruct& FCrowdyActorUpdate::ResolveState() const
{
	// The retained message where the internal chain put it, the copied property where a Blueprint delegate
	// left one. Never both, and an update that has neither reads as an unset struct rather than a null.
	return Message.IsValid() ? Message->State : State;
}

TConstArrayView<uint8> FCrowdyActorUpdate::ResolveExtras() const
{
	return Message.IsValid() ? TConstArrayView<uint8>(Message->Extras) : TConstArrayView<uint8>();
}

void UCrowdyActorTracker::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	
	const UWorld* World = GetWorld();

	if (!IsValid(World))
		return;

	// During UGameEngine::Init the initial Game world is created before a
	// UGameInstance owns it, so GetGameInstance() can be null here. Bail out
	// rather than dereferencing it.
	UGameInstance* GameInstance = World->GetGameInstance();
	if (!GameInstance)
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Verbose, TEXT("[Crowdy Actor Tracker]: No GameInstance yet; skipping init."));
		return;
	}

	UCrowdyGameSession* GameSession = GameInstance->GetSubsystem<UCrowdyGameSession>();
	UCrowdySDKBridgeSubsystem* CrowdyBridge = GameInstance->GetSubsystem<UCrowdySDKBridgeSubsystem>();

	check(IsValid(GameSession));
	check(IsValid(CrowdyBridge));
	
	GameSession->OnOwnerUUIDUpdated.AddDynamic(this, &UCrowdyActorTracker::SetLocalUUID);
	
	if (!LoadDeveloperSettings())
	{
		UE_LOG(LogCrowdyReplication, Warning, TEXT("[Crowdy Actor Tracker]: Disabled or error in config of Developer Settings."));
		return;
	}
		
	Start();

	EntitySubsystem = Collection.InitializeDependency<UCrowdyEntitySubsystem>();
	if (EntitySubsystem.IsValid())
	{
		EntitySubsystem->OnEntityOwnershipChanged.AddDynamic(this, &UCrowdyActorTracker::HandleEntityOwnerChanged);
		EntitySubsystem->OnEntityUnregistered.AddDynamic(this, &UCrowdyActorTracker::HandleEntityUnregistered);
	}

	if (CrowdyBridge->ServiceRegistry)
	{
		ActorUpdateSubscription = CrowdyBridge->ServiceRegistry->SubscribeToAllPayloads(
			ECrowdyPayloadCategory::ActorUpdate,
			{ ECrowdySubscriptionRole::Observe, /*bRequiresExclusiveHandling*/ false, TEXT("CrowdyActorTracker") },
			[this](const FCrowdyDelivery& Delivery) { HandleActorUpdateDelivery(Delivery); });

		// By opcode rather than by payload: an actor left notification carries a reason byte and no payload
		// type tag, so there is no key to route it by.
		ActorLeftSubscription = CrowdyBridge->ServiceRegistry->SubscribeToOpcode(
			ECrowdyMessageType::ACTOR_LEFT_NOTIFICATION,
			{ ECrowdySubscriptionRole::Observe, /*bRequiresExclusiveHandling*/ false, TEXT("CrowdyActorTracker") },
			[this](const FCrowdyDelivery& Delivery) { HandleActorLeftDelivery(Delivery); });
	}

	// The sweep runs on its own period rather than on the threshold. Driving it from the threshold made the
	// age bound double as the poll interval, so an entity went unnoticed for anywhere between one and two
	// thresholds; sweeping more often than the bound keeps the wait close to the bound itself.
	World->GetTimerManager().SetTimer(TimeoutTimerHandle,
		this,
		&UCrowdyActorTracker::CheckTimeouts,
		CrowdyActorTimeoutSweepSeconds,
		true);

	UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log, TEXT("[Crowdy Actor Tracker]: Initialized."));
}

void UCrowdyActorTracker::Deinitialize()
{
	// Releasing the handle stops any further delivery to this subscriber, including later in the same fan-out, so
	// this needs no lookup back through the bridge. See FCrowdyDelivery for the threading rules.
	ActorUpdateSubscription.Release();
	ActorLeftSubscription.Release();

	if (UCrowdyEntitySubsystem* Entities = EntitySubsystem.Get())
	{
		Entities->OnEntityOwnershipChanged.RemoveDynamic(this, &UCrowdyActorTracker::HandleEntityOwnerChanged);
		Entities->OnEntityUnregistered.RemoveDynamic(this, &UCrowdyActorTracker::HandleEntityUnregistered);
	}

	if (const UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(TimeoutTimerHandle);
	}

	// Dropped rather than flushed: what these would be handed to goes away with the world.
	TrackedUpdates.Empty();
	PendingAppearances.Empty();

	Super::Deinitialize();
}

bool UCrowdyActorTracker::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer))
	{
		return false;
	}

	const UWorld* World = Outer ? Outer->GetWorld() : nullptr;
	if (!World)
	{
		return false;
	}

	// PIE or Game only
	if (World->WorldType != EWorldType::PIE &&
		World->WorldType != EWorldType::Game)
	{
		return false;
	}
	
	return true;
}

void UCrowdyActorTracker::HandleActorUpdateDelivery(const FCrowdyDelivery& Delivery)
{
	// The busiest subscriber handler in the SDK: it runs once per received actor update and holds
	// close to half of what delivering one costs.
	TRACE_CPUPROFILER_EVENT_SCOPE(Crowdy_TrackerHandleActorUpdate);

	// AllPayloads(ActorUpdate) only ever carries ACTOR_UPDATE_NOTIFICATION (130), so the opcode is
	// implied by the subscription; nothing else routes here.
	const auto& AUN = Delivery.GetAs<FActorUpdateNotificationMessage>();

	// A viewer has no avatar, so an avatar still shown under its id (a player who became a viewer) times out as usual.
	if (AUN.bViewerBeat || IsRetiredWireId(AUN.GUID, AUN.UUID))
	{
		return;
	}

	if (FMovedWireId* Moved = CurrentWireIds.IsEmpty() ? nullptr : CurrentWireIds.Find(AUN.GUID))
	{
		Moved->bHeard = true;
	}

	FCrowdyActorUpdate Update;
	Update.UUID = AUN.GUID;

	{
		// Retained rather than copied. FCrowdyDelivery allows keeping the message past the call and its
		// decoded State is owned, so this is a refcount increment where it used to be an allocation and a
		// deep copy. What the retain does NOT keep alive is the frame's octets, so nothing downstream may
		// read the message's views; ResolveState is the only door and it reaches only the owned State.
		TRACE_CPUPROFILER_EVENT_SCOPE(Crowdy_TrackerRetainState);
		Update.Message = StaticCastSharedRef<const FActorUpdateNotificationMessage>(Delivery.Message);
	}

	Update.ServerTimestamp = AUN.Timestamp;
	Update.ClassID = static_cast<int64>(AUN.PayloadClassID);
	Update.PayloadTypeID = static_cast<int32>(AUN.PayloadTypeID);
	EnqueueUpdate(MoveTemp(Update));
}

bool UCrowdyActorTracker::ForgetTrackedActor(const FGuid& UUID)
{
	// Heard but not yet announced counts as not tracked: no listener was ever told of it.
	const bool bWasTracked = TrackedUUIDs.IsValid() && TrackedUUIDs->Remove(UUID);
	DropPendingAppearance(UUID);

	{
		FWriteScopeLock W(LastUpdateLock);
		LastUpdateTimes.Remove(UUID);
		KitLastUpdateTimes.Remove(UUID);
	}

	{
		FWriteScopeLock W(AppearedIdsLock);
		AppearedIdsByUUID.Remove(UUID);
	}

	if (bWasTracked)
	{
		--NumOfTrackedActors;
	}

	return bWasTracked;
}

void UCrowdyActorTracker::DropPendingAppearance(const FGuid& UUID)
{
	if (PendingSpawns.IsValid() && PendingSpawns->Remove(UUID))
	{
		PendingAppearances.RemoveAll([&UUID](const FCrowdyActorUpdate& Update) { return Update.UUID == UUID; });
	}
}

#if WITH_DEV_AUTOMATION_TESTS
void UCrowdyActorTracker::MarkActorTrackedForTest(const FGuid& UUID)
{
	// A tracker that has not been through Initialize has no sets, and Configure is the one thing that builds them
	// outside it. Passing the current values back keeps the defaults the caller may already have chosen.
	if (!TrackedUUIDs.IsValid() || !PendingSpawns.IsValid())
	{
		Configure(MaxTrackedActors, ActorTimeoutThreshold);
	}

	{
		FWriteScopeLock W(LastUpdateLock);
		LastUpdateTimes.Add(UUID, FPlatformTime::Seconds());
	}

	TrackedUUIDs->Add(UUID);
	++NumOfTrackedActors;
}

void UCrowdyActorTracker::EnqueueUpdateForTest(FCrowdyActorUpdate Update)
{
	EnqueueUpdate(MoveTemp(Update));
}

void UCrowdyActorTracker::QueueAppearancesForTest(const TArray<FCrowdyActorUpdate>& Appeared)
{
	if (!PendingSpawns.IsValid())
	{
		Configure(MaxTrackedActors, ActorTimeoutThreshold);
	}

	for (const FCrowdyActorUpdate& Update : Appeared)
	{
		PendingSpawns->Add(Update.UUID);
	}
	PendingAppearances.Append(Appeared);
}

void UCrowdyActorTracker::NoteHeardForTest(const TArray<FCrowdyActorUpdate>& Updates, const double SecondsAgo)
{
	FWriteScopeLock W(LastUpdateLock);
	NoteHeardLocked(Updates, FPlatformTime::Seconds() - SecondsAgo);
}
#endif

void UCrowdyActorTracker::HandleActorLeftDelivery(const FCrowdyDelivery& Delivery)
{
	// Only the actor left opcode routes here, and only this decoder produces a message under it.
	const FActorLeftNotification& Left = Delivery.GetAs<FActorLeftNotification>();

	// The server retiring an id the entity does not send under says nothing about the entity.
	FCrowdyActorId Held;
	if (FindWireId(Left.GUID, Held) && Held != Left.UUID)
	{
		return;
	}

	const bool bWasTracked = ForgetTrackedActor(Left.GUID);

	FCrowdyActorLeft Report;
	Report.UUID = Left.GUID;
	Report.Reason = Left.Reason;
	Report.RawReason = static_cast<int32>(Left.RawReason);
	Report.LastChunkX = Left.ChunkX;
	Report.LastChunkY = Left.ChunkY;
	Report.LastChunkZ = Left.ChunkZ;
	Report.ServerTimestamp = Left.Timestamp;
	Report.SequenceNumber = static_cast<int32>(Left.SequenceNumber);

	// Arrival and outcome on one line, because they are only useful together: an announcement that arrives
	// and is then suppressed reads exactly like one that never arrived, and the timeout check below retires
	// an actor the same way this does, so nothing downstream can say which of the two did it.
	UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Verbose,
		TEXT("[Crowdy Actor Tracker]: The server reported %s gone (reason %d, raw %d, sequence %d); %s."),
		*Left.GUID.ToString(), static_cast<int32>(Left.Reason), Report.RawReason, Report.SequenceNumber,
		bWasTracked
			? TEXT("releasing it")
			: TEXT("not reporting it, since this client was not tracking it"));

	// Broadcast straight from here: every subscriber handler runs on the game thread, which is what lets a
	// dynamic delegate be fired without a hop. See FCrowdyDelivery for the contract.
	OnRemoteEntityLeftAnnounced.Broadcast(Report, NumOfTrackedActors.load());

	// An actor this tracker is not holding has already been reported gone by the timeout check, or never
	// appeared at all. Reporting it now would be the second report of one departure.
	if (!bWasTracked)
	{
		return;
	}

	OnRemoteEntityLeft.Broadcast(Report, NumOfTrackedActors.load() + 1);
}

void UCrowdyActorTracker::Configure(const int32 InMaxTrackedActors, const float InActorTimeoutThreshold)
{
	// The sets hold what is on screen, so a running tracker cannot be given empty ones.
	if (bStarted)
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[Crowdy Actor Tracker]: Configure was ignored because the tracker is already running. Set these values on the map profile's Remote Entities instead."));
		return;
	}

	// Clamped here because this is the only way these are set, and the ranges declared on the config struct are a
	// details panel hint that ini text bypasses.
	MaxTrackedActors      = FMath::Max(1, InMaxTrackedActors);
	ActorTimeoutThreshold = FMath::Max(0.0f, InActorTimeoutThreshold);

	// Rebuild sets with new capacity
	TrackedUUIDs  = MakeUnique<FCrowdyGuidSet>(MaxTrackedActors);
	PendingSpawns = MakeUnique<FCrowdyGuidSet>(MaxTrackedActors);
}

void UCrowdyActorTracker::ToggleOwnerTracking(const bool bEnable)
{
	bOwnerTrackingEnabled = bEnable;
}

void UCrowdyActorTracker::ToggleBroadcastUpdatesToGameThread(const bool bEnable)
{
	bBroadcastUpdatesToGameThread = bEnable;
}

void UCrowdyActorTracker::Start()
{
	TrackedUUIDs = MakeUnique<FCrowdyGuidSet>(MaxTrackedActors);
	PendingSpawns = MakeUnique<FCrowdyGuidSet>(MaxTrackedActors);
	LastUpdateTimes.Reserve(MaxTrackedActors);
	bStarted = true;
}

void UCrowdyActorTracker::EnqueueUpdate(FCrowdyActorUpdate&& Update)
{
	// Every id this client sent under counts, so an update sent before a sign-in replaced its id is still its own.
	if (!bOwnerTrackingEnabled && (Update.UUID == LocalUUID || RetiredLocalUUIDs.Contains(Update.UUID)))
		return;

	// Nothing was set up, so there is nowhere to put this. Reachable when the map profile turned the tracker off.
	if (!bStarted)
		return;

	if (TrackedUUIDs->Contains(Update.UUID))
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(Crowdy_TrackerGatherTracked);

		// Receiving is driven by the core ticker and gathering is drained by the world tick, so a paused or
		// stalled world keeps taking updates in while nothing takes them out. Bounded here because a remote
		// sender decides the rate: without it a long pause grows this until the client runs out of memory.
		if (TrackedUpdates.Num() >= GetMaxGatheredUpdates())
		{
			DiscardGatheredBacklog();
		}

		TrackedUpdates.Add(MoveTemp(Update));
		return;
	}

	const bool bWaitsToAppear = PendingSpawns->Contains(Update.UUID);
	if (!bWaitsToAppear && TrackedUUIDs->Num() + PendingSpawns->Num() >= MaxTrackedActors)
	{
		ReportTrackingAtCapacity();
		return;
	}

	{
		FWriteScopeLock W(LastUpdateLock);
		NoteHeardLocked(MakeConstArrayView(&Update, 1), FPlatformTime::Seconds());
	}

	// The update that announced it is the one it appears with.
	if (bWaitsToAppear)
		return;

	// Announced from Tick: this can run in the middle of Mass processing, where spawning a row is a fatal check.
	PendingSpawns->Add(Update.UUID);
	PendingAppearances.Add(MoveTemp(Update));
}

void UCrowdyActorTracker::FlushAppearances()
{
	if (PendingAppearances.IsEmpty())
		return;

	const TArray<FCrowdyActorUpdate> Batch = MoveTemp(PendingAppearances);
	PendingAppearances.Reset();

	// Done here rather than per update: an entity that claims another class appears again, so this is the only moment it needs writing.
	RecordAppearances(Batch);

	for (const FCrowdyActorUpdate& Update : Batch)
	{
		const int32 Count = ++NumOfTrackedActors;

		// Through ResolveState, because the spawn path carries the retained message like every other path now. The
		// delegate takes the struct by value and copies it, which is once per entity appearing rather than once per update.
		OnRemoteEntityAppeared.Broadcast(Update.UUID, Update.ResolveState(), Count + 1);

		const TConstArrayView<uint8> Extras = Update.ResolveExtras();
		if (!Extras.IsEmpty())
			OnRemoteEntityAppearedExtras.Broadcast(Update.UUID, Extras);
	}

	for (const FCrowdyActorUpdate& Update : Batch)
	{
		PendingSpawns->Remove(Update.UUID);
		TrackedUUIDs->Add(Update.UUID);
	}
}

void UCrowdyActorTracker::Tick(float DeltaTime)
{
	FlushAppearances();
	FlushTrackedUpdates();

	KitSweepElapsed += DeltaTime;
	if (KitSweepElapsed < FMath::Clamp(KitActorTimeout / 4.0f, 0.05f, 0.5f))
		return;

	KitSweepElapsed = 0.0f;
	CheckKitTimeouts();
}

int32 UCrowdyActorTracker::GetMaxGatheredUpdates()
{
	return FMath::Max(1, CVarCrowdyTrackerMaxGatheredUpdates.GetValueOnGameThread());
}

void UCrowdyActorTracker::DiscardGatheredBacklog()
{
	// The newest positions are the ones worth keeping, so the backlog goes rather than the update that
	// found the ceiling. These are superseded views of where an actor is, on a transport that already
	// drops, and the next update for each actor corrects it.
	const int32 Discarded = TrackedUpdates.Num();

	// Recorded anyway, or an actor whose updates are being discarded looks silent and is timed out and
	// despawned, which is a far worse answer than a stale position.
	{
		FWriteScopeLock W(LastUpdateLock);
		NoteHeardLocked(TrackedUpdates, FPlatformTime::Seconds());
	}

	TrackedUpdates.Reset();

	if (bReportedGatheredBacklogDiscarded.exchange(true, std::memory_order_acq_rel))
		return;

	UE_LOG(LogCrowdyReplication, Warning,
		TEXT("[Crowdy Actor Tracker]: Discarded %d gathered actor updates on reaching the %d limit, because they "
			"are arriving faster than the world tick is consuming them. Reported once."),
		Discarded, GetMaxGatheredUpdates());
}

void UCrowdyActorTracker::FlushTrackedUpdates()
{
	if (TrackedUpdates.IsEmpty())
		return;

	TRACE_CPUPROFILER_EVENT_SCOPE(Crowdy_TrackerFlushTracked);

	DropForgedKitUpdates();

	TSet<FGuid> ClassChanges;
	{
		FWriteScopeLock W(LastUpdateLock);
		NoteHeardLocked(TrackedUpdates, FPlatformTime::Seconds(), &ClassChanges);
	}

	if (!ClassChanges.IsEmpty())
		ReappearUnderNewClass(ClassChanges);

	OnTrackedActorUpdates.Broadcast(TrackedUpdates);

	if (bBroadcastUpdatesToGameThread)
	{
		// The retained message cannot cross the dynamic delegate below, which marshals property by
		// property, so the state is materialised into the reflected property. Built as a separate batch
		// rather than in place: what was just broadcast above is only safe to alter if every subscriber
		// took a copy, and that is a subscriber's choice rather than something stated here.
		TArray<FCrowdyActorUpdate> ReflectedBatch = TrackedUpdates;

		for (FCrowdyActorUpdate& Update : ReflectedBatch)
		{
			Update.State = Update.ResolveState();
			Update.Message.Reset();
		}

		OnUpdatesGameThread.Broadcast(ReflectedBatch);
	}

	TrackedUpdates.Reset();
}

bool UCrowdyActorTracker::NamesAnotherClass(const FAppearedIds& Appeared, const FCrowdyActorUpdate& Update)
{
	// By the server's clock, so a datagram delayed on the way does not turn the entity back either.
	const FCrowdyClassID Named = static_cast<FCrowdyClassID>(Update.ClassID);
	return Named != CROWDY_INVALID_CLASS_ID && Named != Appeared.ClassID && !Appeared.bKitActor
		&& Update.ServerTimestamp - Appeared.ServerTimestamp >= (Appeared.bChangedClass ? MinMsBetweenClassChanges : 0);
}

void UCrowdyActorTracker::ReappearUnderNewClass(const TSet<FGuid>& Candidates)
{
	// An entity's newest update this frame decides, so one that changed and changed back stays as it is.
	TMap<FGuid, int32> NewestByUUID;
	for (int32 Index = 0; Index < TrackedUpdates.Num(); ++Index)
	{
		const FGuid& UUID = TrackedUpdates[Index].UUID;
		if (!Candidates.Contains(UUID))
			continue;

		int32& Newest = NewestByUUID.FindOrAdd(UUID, Index);
		if (TrackedUpdates[Index].ServerTimestamp >= TrackedUpdates[Newest].ServerTimestamp)
			Newest = Index;
	}

	struct FChange
	{
		int64 ClassID = 0;
		int32 First = INDEX_NONE;
	};
	TMap<FGuid, FChange> Changes;
	{
		FReadScopeLock R(AppearedIdsLock);
		for (const TPair<FGuid, int32>& Newest : NewestByUUID)
		{
			const FCrowdyActorUpdate& Update = TrackedUpdates[Newest.Value];
			if (!NamesAnotherClass(AppearedIdsByUUID.FindChecked(Newest.Key), Update))
				continue;

			const FSoftClassPath ClassPath = UCrowdyClassRegistry::Get()->Resolve(static_cast<FCrowdyClassID>(Update.ClassID));
			if (ClassPath.IsValid() && ClassPath.ResolveClass())
			{
				Changes.Add(Newest.Key, { Update.ClassID });
				continue;
			}

			// One this client has not loaded cannot be drawn, so the entity keeps the body it has.
			if (ReportedUnloadedClasses.Num() >= MaxReportedClasses || ReportedUnloadedClasses.Contains(Update.ClassID))
				continue;
			ReportedUnloadedClasses.Add(Update.ClassID);
			UE_LOG(LogCrowdyReplication, Warning,
				TEXT("[Crowdy Actor Tracker]: entity %s changed to class id %lld, which this client had not loaded when it started, so it is still drawn as its old class. Add the class to Project Settings > Plugins > Crowdy SDK > Replication > Preloaded Entity Classes. Reported once per class."),
				*Newest.Key.ToString(), Update.ClassID);
		}
	}
	if (Changes.IsEmpty())
		return;

	for (int32 Index = 0; Index < TrackedUpdates.Num(); ++Index)
	{
		FChange* Change = Changes.Find(TrackedUpdates[Index].UUID);
		if (Change && TrackedUpdates[Index].ClassID == Change->ClassID
			&& (Change->First == INDEX_NONE || TrackedUpdates[Index].ServerTimestamp < TrackedUpdates[Change->First].ServerTimestamp))
			Change->First = Index;
	}

	// It appears with the first update of the new class, which carries every continuous value; later ones follow as usual, and the old class's go.
	TArray<FCrowdyActorUpdate> Reappearing;
	TArray<FCrowdyActorUpdate> Kept;
	Kept.Reserve(TrackedUpdates.Num());
	for (int32 Index = 0; Index < TrackedUpdates.Num(); ++Index)
	{
		FCrowdyActorUpdate& Update = TrackedUpdates[Index];
		const FChange* Change = Changes.Find(Update.UUID);
		if (!Change || (Update.ClassID == Change->ClassID && Index != Change->First))
			Kept.Add(MoveTemp(Update));
		else if (Index == Change->First)
			Reappearing.Add(MoveTemp(Update));
	}
	TrackedUpdates = MoveTemp(Kept);

	for (FCrowdyActorUpdate& Update : Reappearing)
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
			TEXT("[Crowdy Actor Tracker]: %s now names class id %lld; releasing it so it appears as that."), *Update.UUID.ToString(), Update.ClassID);

		ForgetTrackedActor(Update.UUID);
		OnRemoteEntityTimedOut.Broadcast(Update.UUID, NumOfTrackedActors.load() + 1);
		EnqueueUpdate(MoveTemp(Update));
	}

	FlushAppearances();

	FWriteScopeLock W(AppearedIdsLock);
	for (const TPair<FGuid, FChange>& Change : Changes)
	{
		if (FAppearedIds* Ids = AppearedIdsByUUID.Find(Change.Key))
			Ids->bChangedClass = true;
	}
}

void UCrowdyActorTracker::ReportTrackingAtCapacity()
{
	if (bReportedTrackingAtCapacity.exchange(true, std::memory_order_acq_rel))
		return;

	UE_LOG(LogCrowdyReplication, Warning,
		TEXT("[Crowdy Actor Tracker]: Tracking %d remote actors, which is the configured Max Tracked Actors. Any beyond that will not appear until one times out. Reported once."),
		MaxTrackedActors);
}

bool UCrowdyActorTracker::LoadDeveloperSettings()
{
	// ResolveProfileForWorld reports a map that resolves nothing, once for the whole world, naming which of
	// its causes it is. Repeating it here would say less than that line does and say it again for every
	// subsystem that asks.
	const UCrowdyMapProfile* Profile = UCrowdySDKDeveloperSettings::ResolveProfileForWorld(GetWorld());
	if (!Profile)
		return false;

	const FCrowdyActorManagementConfigStruct& Config = Profile->ActorManagement;
	if (!Config.bUseCrowdyActorTracker)
		return false;

	Configure(
		Config.MaxTrackedActors,
		Config.ActorTimeoutThreshold
	);

	KitActorTimeout = FMath::Max(0.25f, Config.KitActorTimeout);
	ToggleOwnerTracking(Config.bEnableOwnerTracking);
	ToggleBroadcastUpdatesToGameThread(Config.bDispatchUpdatesOnGameThread);

	// Stated once per world rather than left to be read out of a data asset. The value that governs is
	// whatever the map profile serialized, which is not necessarily the default this build ships, and a
	// crowd that stops growing at a number nobody chose is otherwise read as a rendering limit.
	UE_LOG(LogCrowdyReplication, Log,
		TEXT("[Crowdy Actor Tracker]: tracking at most %d remote actors, timing one out after %.1f s, from map "
			"profile '%s'."),
		MaxTrackedActors, ActorTimeoutThreshold, *GetNameSafe(Profile));

	return true;
}

bool UCrowdyActorTracker::IsKitActorUpdate(const FCrowdyActorUpdate& Update)
{
	return static_cast<FCrowdyTypeID>(Update.PayloadTypeID) == CROWDY_INVALID_TYPE_ID
		&& Update.ResolveState().GetScriptStruct() == FCrowdyKitActorState::StaticStruct();
}

void UCrowdyActorTracker::NoteHeardLocked(const TConstArrayView<FCrowdyActorUpdate> Updates, const double Now, TSet<FGuid>* OutClassChanges)
{
	// By what the actor appeared as, so an update forged in the other shape cannot put it under the other bound.
	FReadScopeLock R(AppearedIdsLock);
	for (const FCrowdyActorUpdate& Update : Updates)
	{
		const FAppearedIds* Ids = AppearedIdsByUUID.Find(Update.UUID);
		const bool bKitActor = Ids ? Ids->bKitActor : IsKitActorUpdate(Update);
		(bKitActor ? KitLastUpdateTimes : LastUpdateTimes).Add(Update.UUID, Now);

		if (OutClassChanges && Ids && NamesAnotherClass(*Ids, Update))
			OutClassChanges->Add(Update.UUID);
	}
}

void UCrowdyActorTracker::DropForgedKitUpdates()
{
	FReadScopeLock R(AppearedIdsLock);
	TrackedUpdates.RemoveAll([this](const FCrowdyActorUpdate& Update)
	{
		if (!IsKitActorUpdate(Update))
			return false;
		const FAppearedIds* Ids = AppearedIdsByUUID.Find(Update.UUID);
		return Ids && !Ids->bKitActor;
	});
}

void UCrowdyActorTracker::CheckKitTimeouts()
{
	const double Now = FPlatformTime::Seconds();
	TArray<FGuid> TimedOut;
	{
		FWriteScopeLock W(LastUpdateLock);
		for (auto It = KitLastUpdateTimes.CreateIterator(); It; ++It)
		{
			if (Now - It->Value > KitActorTimeout)
			{
				TimedOut.Add(It->Key);
				It.RemoveCurrent();
			}
		}
	}
	if (!TimedOut.IsEmpty())
	{
		ProcessTimedOutActors(MoveTemp(TimedOut), KitActorTimeout);
	}
}

void UCrowdyActorTracker::CheckTimeouts()
{
	const double Now = FPlatformTime::Seconds();
	TArray<FGuid> TimedOut;

	{
		FReadScopeLock R(LastUpdateLock);
		for (const auto& Pair : LastUpdateTimes)
			if (Now - Pair.Value > ActorTimeoutThreshold)
				TimedOut.Add(Pair.Key);
	}

	if (TimedOut.IsEmpty())
		return;

	{
		FWriteScopeLock W(LastUpdateLock);
		for (const FGuid& UUID : TimedOut)
			LastUpdateTimes.Remove(UUID);
	}

	ProcessTimedOutActors(MoveTemp(TimedOut), ActorTimeoutThreshold);
}

void UCrowdyActorTracker::RecordAppearances(const TArray<FCrowdyActorUpdate>& Appeared)
{
	{
		FWriteScopeLock W(AppearedIdsLock);
		for (const FCrowdyActorUpdate& Update : Appeared)
		{
			FAppearedIds& Ids = AppearedIdsByUUID.Add(Update.UUID);
			Ids.ClassID = static_cast<FCrowdyClassID>(Update.ClassID);
			Ids.PayloadTypeID = static_cast<FCrowdyTypeID>(Update.PayloadTypeID);
			Ids.bKitActor = IsKitActorUpdate(Update);
			Ids.ServerTimestamp = Update.ServerTimestamp;
			Ids.WireId = Update.Message.IsValid() ? Update.Message->UUID : FCrowdyActorId();
		}
	}

	// An update forged in the other shape before the appearance was recorded must not time the actor out later.
	FWriteScopeLock W(LastUpdateLock);
	for (const FCrowdyActorUpdate& Update : Appeared)
	{
		(IsKitActorUpdate(Update) ? LastUpdateTimes : KitLastUpdateTimes).Remove(Update.UUID);
	}
}

bool UCrowdyActorTracker::IsRetiredWireId(const FGuid& NetID, const FCrowdyActorId& WireId) const
{
	if (const FMovedWireId* Current = CurrentWireIds.IsEmpty() ? nullptr : CurrentWireIds.Find(NetID))
	{
		return Current->WireId != WireId;
	}

	if (WireId.Octets[0] != FCrowdyActorId::OwnerTaggedMarker)
	{
		return false;
	}

	// A client that truly missed a move hears the new owner once the old id's departure lets go of it.
	FReadScopeLock R(AppearedIdsLock);
	const FAppearedIds* Held = AppearedIdsByUUID.Find(NetID);
	return Held && Held->WireId.IsSet() && Held->WireId != WireId;
}

void UCrowdyActorTracker::HandleEntityOwnerChanged(AActor* /*TargetEntity*/, const FGuid& NetID, const FGuid& NewWriterID, const FGuid& /*PreviousWriterID*/)
{
	CurrentWireIds.Add(NetID, { FCrowdyActorId::ForOwner(NetID, NewWriterID) });
}

void UCrowdyActorTracker::RepointWireId(const FGuid& NetID, const FGuid& NewWriterID)
{
	if (FMovedWireId* Moved = CurrentWireIds.Find(NetID))
	{
		*Moved = { FCrowdyActorId::ForOwner(NetID, NewWriterID) };
	}
}

void UCrowdyActorTracker::HandleEntityUnregistered(const FGuid& NetID)
{
	CurrentWireIds.Remove(NetID);
}

bool UCrowdyActorTracker::FindWireId(const FGuid& UUID, FCrowdyActorId& OutWireId) const
{
	if (const FMovedWireId* Moved = CurrentWireIds.Find(UUID))
	{
		OutWireId = Moved->WireId;
		return true;
	}

	FReadScopeLock R(AppearedIdsLock);
	const FAppearedIds* Found = AppearedIdsByUUID.Find(UUID);
	if (!Found || !Found->WireId.IsSet())
	{
		return false;
	}

	OutWireId = Found->WireId;
	return true;
}

bool UCrowdyActorTracker::HasHeardCurrentWireId(const FGuid& UUID) const
{
	if (const FMovedWireId* Moved = CurrentWireIds.Find(UUID))
	{
		if (!Moved->bHeard)
		{
			return false;
		}
	}

	FReadScopeLock R(LastUpdateLock);
	return LastUpdateTimes.Contains(UUID);
}

FCrowdyClassID UCrowdyActorTracker::GetClassIDForUUID(const FGuid& UUID) const
{
	FReadScopeLock R(AppearedIdsLock);
	const FAppearedIds* Found = AppearedIdsByUUID.Find(UUID);
	return Found ? Found->ClassID : CROWDY_INVALID_CLASS_ID;
}

TArray<FGuid> UCrowdyActorTracker::GetTrackedRemoteEntities() const
{
	TArray<FGuid> Result;
	FReadScopeLock R(AppearedIdsLock);
	AppearedIdsByUUID.GetKeys(Result);
	return Result;
}

FCrowdyTypeID UCrowdyActorTracker::GetPayloadTypeIDForUUID(const FGuid& UUID) const
{
	FReadScopeLock R(AppearedIdsLock);
	const FAppearedIds* Found = AppearedIdsByUUID.Find(UUID);
	return Found ? Found->PayloadTypeID : CROWDY_INVALID_TYPE_ID;
}

void UCrowdyActorTracker::ProcessTimedOutActors(TArray<FGuid> TimedOut, const float Silence)
{
	{
		FWriteScopeLock W(AppearedIdsLock);
		for (const FGuid& UUID : TimedOut)
		{
			AppearedIdsByUUID.Remove(UUID);
		}
	}

	for (const FGuid& UUID : TimedOut)
	{
		DropPendingAppearance(UUID);
		if (TrackedUUIDs->Remove(UUID))
		{
			--NumOfTrackedActors;
		}
	}

	// The other half of the pair above. The announcement is one unreliable datagram sent once, so losing it
	// leaves this as the only thing that retires the actor, and the delay is the only outward difference.
	// Read once rather than per actor: a departure sweep can carry the whole crowd.
	if (CrowdyReplicationTrace::Entity())
	{
		for (const FGuid& UUID : TimedOut)
		{
			UE_LOG(LogCrowdyReplication, Verbose,
				TEXT("[Crowdy Actor Tracker]: %s went %.1f s without an update; releasing it. No departure was "
					"announced for it."),
				*UUID.ToString(), Silence);
		}
	}

	const int32 Count = NumOfTrackedActors.load();

	// Held weakly for the same reason as the other hops onto the game thread: this is posted from wherever the
	// timeout check ran and is delivered later, so the tracker it belongs to may be gone by then.
	FFunctionGraphTask::CreateAndDispatchWhenReady(
		[WeakThis = TWeakObjectPtr<UCrowdyActorTracker>(this), TimedOut = MoveTemp(TimedOut), Count]()
		{
			check(IsInGameThread());

			UCrowdyActorTracker* Tracker = WeakThis.Get();
			if (!Tracker)
				return;

			for (const FGuid& UUID : TimedOut)
				Tracker->OnRemoteEntityTimedOut.Broadcast(UUID, Count + 1);
		},
		TStatId{},
		nullptr,
		ENamedThreads::GameThread
	);
}

void UCrowdyActorTracker::SetLocalUUID(FString NewUUID)
{
	const FGuid PreviousUUID = LocalUUID;
	LocalUUID = USerializationFunctionLibrary::ToGuid(NewUUID);
	if (PreviousUUID.IsValid() && PreviousUUID != LocalUUID)
	{
		if (RetiredLocalUUIDs.Num() >= MaxRetiredLocalUUIDs)
		{
			RetiredLocalUUIDs.RemoveAt(0);
		}
		RetiredLocalUUIDs.Add(PreviousUUID);
	}
	
	if (!LocalUUID.IsValid())
		UE_LOG(LogCrowdyReplication, Error, TEXT("[Crowdy Actor Tracker]: Invalid local UUID: %s"), *NewUUID);
	
}

