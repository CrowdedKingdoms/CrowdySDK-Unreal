#include "Replication/Subsystems/CrowdyEntitySubsystem.h"
#include "CrowdyReplicationLog.h"

#include "TimerManager.h"
#include "Core/CrowdyCategory/FCrowdyTypeIDGenerator.h"
#include "Core/FCrowdyTypeID.h"
#include "Core/CrowdySDKBridgeSubsystem.h"
#include "Data/CrowdyRenderingBackend.h"
#include "Engine/AssetManager.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Internal/FCrowdyServiceRegistry.h"
#include "Network/UDP/CrowdyUDPSubsystem.h"
#include "Replication/Components/CrowdyEntityComponent.h"
#include "Replication/Subsystems/CrowdyActorManager.h"
#include "Replication/Subsystems/CrowdyActorTracker.h"
#include "Replication/Subsystems/CrowdyEventRouter.h"
#include "Replication/Subsystems/CrowdyStateReplicator.h"
#include "Subsystem/CrowdyAutoRegistry.h"
#include "Subsystem/CrowdyGameSession.h"
#include "Utils/CrowdyPodCopyPlan.h"
#include "Utils/CrowdySDKDeveloperSettings.h"
#include "Utils/HelperFunctions.h"
#include "Utils/SerializationFunctionLibrary.h"
#include "Utils/UCrowdyClassRegistry.h"

namespace
{
	// A send dropped for want of a bridge repeats on every call for as long as networking is off, so the
	// warning is limited to one line per interval across all send paths. Game-thread only.
	constexpr double CrowdyDispatchDropWarnIntervalSeconds = 5.0;

	bool ShouldLogDispatchDrop()
	{
		static double LastLoggedSeconds = -CrowdyDispatchDropWarnIntervalSeconds;

		const double Now = FPlatformTime::Seconds();
		if (Now - LastLoggedSeconds < CrowdyDispatchDropWarnIntervalSeconds)
		{
			return false;
		}

		LastLoggedSeconds = Now;
		return true;
	}

	void WarnNetworkingUnavailable(const TCHAR* What)
	{
		if (!ShouldLogDispatchDrop())
		{
			return;
		}

		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: networking is disabled for this map (Map Profile > Handle Events and Spawns) or the SDK is not connected; %s dropped."),
			What);
	}

	void WarnNullActor(const TCHAR* What, const TCHAR* Which)
	{
		if (!ShouldLogDispatchDrop())
		{
			return;
		}

		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: %s dropped: the %s actor is null or invalid."), What, Which);
	}
}

void UCrowdyEntitySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	const UWorld* World = GetWorld();
	checkf(IsValid(World), TEXT("World is invalid"));

	// During UGameEngine::Init the initial Game world is created before a
	// UGameInstance owns it, so GetGameInstance() can be null here.
	UGameInstance* GameInstance = World->GetGameInstance();
	if (!GameInstance)
		return;

	// Level transitions bring in new handler/executor classes; re-scan so
	// their payload structs are registered before any of them sends.
	if (UCrowdyAutoRegistry* AutoRegistry = GameInstance->GetSubsystem<UCrowdyAutoRegistry>())
		AutoRegistry->RegisterLoadedPayloadTypes();

	GameSession = GameInstance->GetSubsystem<UCrowdyGameSession>();
	checkf(IsValid(GameSession), TEXT("GameSession is invalid"));

	// The session may already have a UUID
	// so seed from it and then track future updates.
	LocalPlayerID = GameSession->GetID();
	BindGameSession();

	if (UCrowdyUDPSubsystem* Udp = GameInstance->GetSubsystem<UCrowdyUDPSubsystem>())
	{
		UdpSubsystem = Udp;
		Udp->OnUDPConnectionSuccessful.AddDynamic(this, &UCrowdyEntitySubsystem::HandleRealtimeUp);
	}

	const UCrowdyMapProfile* Profile = UCrowdySDKDeveloperSettings::ResolveProfileForWorld(World);
	if (!Profile || !Profile->bEnableNetworking)
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log, TEXT("[CrowdyEntitySubsystem]: Networking disabled for this map — entity events inactive."));
		return;
	}
	SpawnDistance = Profile->MovementDistance;

	Bridge = GameInstance->GetSubsystem<UCrowdySDKBridgeSubsystem>();
	if (!IsValid(Bridge))
	{
		UE_LOG(LogCrowdyReplication, Error, TEXT("[CrowdyEntitySubsystem]: Invalid Bridge subsystem — entity events disabled."));
		return;
	}

	if (Bridge->ServiceRegistry)
	{
		SubscribeToSpawnDestroy(*Bridge->ServiceRegistry);
	}
}

void UCrowdyEntitySubsystem::BindGameSession()
{
	GameSession->OnOwnerUUIDUpdated.AddDynamic(this, &UCrowdyEntitySubsystem::OnOwnerUUIDUpdated);
	GameSession->OnHostIDUpdated.AddUObject(this, &UCrowdyEntitySubsystem::OnLeaderUpdated);
}

void UCrowdyEntitySubsystem::SubscribeToSpawnDestroy(FCrowdyServiceRegistry& Registry)
{
	const FCrowdySubscriptionKey Keys[] =
	{
		FCrowdySubscriptionKey::EventPayload(FCrowdyEntitySpawnEvent::StaticStruct()),
		FCrowdySubscriptionKey::EventPayload(FCrowdyEntityDestroyEvent::StaticStruct()),
	};
	// Handle claims both keys so the event router's fallback never sees them; exclusive because
	// two systems both spawning an actor for one spawn event would give two actors.
	SpawnDestroySubscription = Registry.Subscribe(Keys,
		{ ECrowdySubscriptionRole::Handle, /*bRequiresExclusiveHandling*/ true, TEXT("CrowdyEntitySubsystem") },
		[this](const FCrowdyDelivery& Delivery) { HandleSpawnDestroyDelivery(Delivery); });
}

void UCrowdyEntitySubsystem::Deinitialize()
{
	if (IsValid(GameSession))
	{
		GameSession->OnOwnerUUIDUpdated.RemoveDynamic(this, &UCrowdyEntitySubsystem::OnOwnerUUIDUpdated);
		GameSession->OnHostIDUpdated.RemoveAll(this);
	}
	GameSession = nullptr;

	if (UCrowdyUDPSubsystem* Udp = UdpSubsystem.Get())
	{
		Udp->OnUDPConnectionSuccessful.RemoveDynamic(this, &UCrowdyEntitySubsystem::HandleRealtimeUp);
	}
	UdpSubsystem.Reset();
	RekeyedAwaitingConnection.Empty();
	CancelRekeyRepeat();

	for (auto& Pair : PendingRemoteSpawns)
	{
		if (Pair.Value.LoadHandle.IsValid())
			Pair.Value.LoadHandle->CancelHandle();
	}
	PendingRemoteSpawns.Empty();

	Records.Empty();
	ParticipantToID.Empty();

	// Releasing the handle stops any further delivery, so this needs no explicit registry lookup.
	SpawnDestroySubscription.Release();
	Bridge = nullptr;

	Super::Deinitialize();
}

bool UCrowdyEntitySubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer))
		return false;

	const UWorld* World = Outer ? Outer->GetWorld() : nullptr;
	if (!World) return false;

	return World->WorldType == EWorldType::PIE
		|| World->WorldType == EWorldType::Game;
}

//Network reception

void UCrowdyEntitySubsystem::HandleSpawnDestroyDelivery(const FCrowdyDelivery& Delivery)
{
	if (!Delivery.Payload)
	{
		return;
	}

	// Delivery is on the game thread, so the spawn or destroy is applied here rather than being held
	// for a later frame: an entity exists as soon as the message that created it has been read.
	const UScriptStruct* StructType = Delivery.Payload->GetScriptStruct();

	if (StructType == FCrowdyEntitySpawnEvent::StaticStruct())
		HandleRemoteSpawn(Delivery.Payload->Get<FCrowdyEntitySpawnEvent>());
	else if (StructType == FCrowdyEntityDestroyEvent::StaticStruct())
		HandleRemoteDestroy(Delivery.Payload->Get<FCrowdyEntityDestroyEvent>());
}

//Registry
void UCrowdyEntitySubsystem::RegisterEntity(const FCrowdyEntityRecord& Record)
{
	TryRegisterEntity(Record);
}

ECrowdyEntityRegistration UCrowdyEntitySubsystem::TryRegisterEntity(const FCrowdyEntityRecord& Record)
{
	check(IsInGameThread());

	if (!Record.NetID.IsValid())
	{
		UE_LOG(LogCrowdyReplication, Warning, TEXT("[CrowdyEntitySubsystem]: Rejected registration with invalid NetID (Participant=%s)."),
			*GetNameSafe(Record.GetParticipant()));
		return ECrowdyEntityRegistration::RefusedInvalidNetID;
	}

	// Re-registering an existing NetID replaces the record; drop the old participant mapping first.
	if (const FCrowdyEntityRecord* Existing = Records.Find(Record.NetID))
	{
		UObject* OldParticipant = Existing->GetParticipant();

		// Collision guard: a caller that already tore its own record down first (a respawn's EndPlay, or the
		// actor pool releasing a slot before reassigning it) finds no Existing entry at all, and one that is
		// simply re-announcing the object it already owns has OldParticipant == the incoming participant; both
		// shapes fall through untouched below. What must not fall through is a SECOND, still-alive, DIFFERENT
		// participant claiming an id already held by a live one: NetID has only 32 real bits of entropy (see
		// GetDeterministicID), so two unrelated registrations can land on the same id, and once this id addresses
		// damage a silent takeover means an attack lands on the wrong player. Refuse it and name both.
		if (IsValid(OldParticipant) && OldParticipant != Record.GetParticipant())
		{
			UE_LOG(LogCrowdyReplication, Error,
				TEXT("[CrowdyEntitySubsystem]: NetID collision on %s: '%s' (owner %s) is already registered and '%s' (owner %s) derives the same id - not overwriting."),
				*Record.NetID.ToString(), *GetNameSafe(OldParticipant), *Existing->WriterID.ToString(),
				*GetNameSafe(Record.GetParticipant()), *Record.WriterID.ToString());
			return ECrowdyEntityRegistration::RefusedIdHeldByLiveParticipant;
		}

		if (OldParticipant)
		{
			ParticipantToID.Remove(OldParticipant);
		}
		else
		{
			// The old participant was collected before its record was replaced, and a TObjectKey cannot be
			// rebuilt from a dead weak pointer, so its mapping is dropped by value instead (the same reason
			// UnregisterEntity does). Nothing is misrouted by leaving it: a TObjectKey carries the object's
			// serial number, so a new object reusing the address never matches the dead key. What it costs is
			// memory, one entry per replaced-while-dead participant, held for the life of the world.
			for (auto It = ParticipantToID.CreateIterator(); It; ++It)
			{
				if (It.Value() == Record.NetID)
				{
					It.RemoveCurrent();
				}
			}
		}
	}

	Records.Add(Record.NetID, Record);

	if (UObject* Participant = Record.GetParticipant())
		ParticipantToID.Add(Participant, Record.NetID);

	OnEntityRegistered.Broadcast(Record.NetID);

	UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
		TEXT("[CrowdyEntitySubsystem]: Entity registered: entity %s, role %s, actor %s, location %s."),
		*Record.NetID.ToString(), *StaticEnum<ECrowdyRole>()->GetNameStringByValue(static_cast<int64>(Record.Role)),
		*GetNameSafe(IsValid(Record.GetActor()) ? Record.GetActor()->GetClass() : nullptr),
		IsValid(Record.GetActor()) ? *Record.GetActor()->GetActorLocation().ToString() : TEXT("none"));

	return ECrowdyEntityRegistration::Registered;
}

void UCrowdyEntitySubsystem::UnregisterEntity(const FGuid& NetID)
{
	check(IsInGameThread());

	const FCrowdyEntityRecord* Record = Records.Find(NetID);
	if (!Record) return;

	if (UObject* Participant = Record->GetParticipant())
	{
		ParticipantToID.Remove(Participant);
	}
	else
	{
		// The participant is already gone and its TObjectKey cannot be rebuilt from a stale weak pointer, so drop any mapping to this NetID by value.
		for (auto It = ParticipantToID.CreateIterator(); It; ++It)
		{
			if (It.Value() == NetID)
			{
				It.RemoveCurrent();
			}
		}
	}

	Records.Remove(NetID);

	OnEntityUnregistered.Broadcast(NetID);
}

AActor* UCrowdyEntitySubsystem::FindEntity(const FGuid& NetID) const
{
	const FCrowdyEntityRecord* Record = Records.Find(NetID);
	return Record ? Record->GetActor() : nullptr;
}

UObject* UCrowdyEntitySubsystem::FindParticipant(const FGuid& NetID) const
{
	const FCrowdyEntityRecord* Record = Records.Find(NetID);
	return Record ? Record->GetParticipant() : nullptr;
}

FGuid UCrowdyEntitySubsystem::FindEntityID(const UObject* Participant) const
{
	if (!Participant) return FGuid{};

	// TObjectKey<UObject> constructs from a const UObject*, so no const_cast is needed to look up the key.
	const FGuid* NetID = ParticipantToID.Find(Participant);
	return NetID ? *NetID : FGuid{};
}

FGuid UCrowdyEntitySubsystem::FindEntityID(const AActor* Actor) const
{
	return FindEntityID(static_cast<const UObject*>(Actor));
}

const FCrowdyEntityRecord* UCrowdyEntitySubsystem::FindRecord(const FGuid& NetID) const
{
	return Records.Find(NetID);
}


bool UCrowdyEntitySubsystem::IsLocallyOwned(const FGuid& NetID) const
{
	const FCrowdyEntityRecord* Record = Records.Find(NetID);
	return Record && IsRecordLocallyOwned(*Record);
}

FGuid UCrowdyEntitySubsystem::GetLocalPlayerID() const
{
	return LocalPlayerID;
}

FGuid UCrowdyEntitySubsystem::GetAppWriterID() const
{
	return IsValid(GameSession) ? GameSession->GetAppWriterID() : FGuid{};
}

FGuid UCrowdyEntitySubsystem::GetWriterID(const FCrowdyEntityRecord& Record) const
{
	return Record.IsReplicatedSubsystem() ? GetAppWriterID() : FGuid();
}

bool UCrowdyEntitySubsystem::IsRecordLocallyOwned(const FCrowdyEntityRecord& Record) const
{
	return FCrowdyEntityRecord::IsWrittenBy(Record.Role, Record.WriterID, LocalPlayerID, GetWriterID(Record));
}

int64 UCrowdyEntitySubsystem::GetLocalUserID() const
{
	return IsValid(GameSession) ? GameSession->GetUserID() : 0;
}

int64 UCrowdyEntitySubsystem::GetOwnerUserID(const FCrowdyEntityRecord& Record) const
{
	if (Record.bLeaderOwned || Record.Role == ECrowdyRole::WorldOwned)
		return 0;

	// With WorldOwned gone, no replicated subsystem's writer can decide it.
	return FCrowdyEntityRecord::IsWrittenBy(Record.Role, Record.WriterID, LocalPlayerID, FGuid()) ? GetLocalUserID() : Record.OwnerUserID;
}

void UCrowdyEntitySubsystem::MakeLeaderOwned(FCrowdyEntityRecord& Record) const
{
	Record.bLeaderOwned = true;
	Record.WriterID = GetAppWriterID();
	Record.Role = DeriveRole(Record, Record.WriterID);
}

ECrowdyRole UCrowdyEntitySubsystem::DeriveRole(const FCrowdyEntityRecord& Record, const FGuid& NewWriterID) const
{
	// A valid player id means a client owns it. With none, a Leader entity waits for the next Leader and anything
	// else belongs to the world.
	if (NewWriterID.IsValid())
		return NewWriterID == LocalPlayerID ? ECrowdyRole::Owner : ECrowdyRole::RemoteProxy;
	return Record.bLeaderOwned ? ECrowdyRole::RemoteProxy : ECrowdyRole::WorldOwned;
}

bool UCrowdyEntitySubsystem::IsLocalLeader() const
{
	return LocalPlayerID.IsValid() && GetAppWriterID() == LocalPlayerID;
}

void UCrowdyEntitySubsystem::SetLocalPlayerID(const FGuid& InLocalPlayerID)
{
	LocalPlayerID = InLocalPlayerID;
	ReassignLeaderOwnedEntities();
}

bool UCrowdyEntitySubsystem::IsLocalSender(const FGuid& SenderID) const
{
	return SenderID.IsValid() && (SenderID == LocalPlayerID || RetiredLocalPlayerIDs.Contains(SenderID));
}

void UCrowdyEntitySubsystem::OnOwnerUUIDUpdated(FString NewUUID)
{
	const FGuid PreviousID = LocalPlayerID;
	LocalPlayerID = USerializationFunctionLibrary::ToGuid(NewUUID);
	if (PreviousID.IsValid() && LocalPlayerID.IsValid() && PreviousID != LocalPlayerID)
	{
		RekeyLocalPlayer(PreviousID);
	}

	// A LocalClient participant enrolled before the local player id arrived was minted with an empty owner
	// salt; re-derive its owner-salted identity now. Actor entities carry their own identity (set at spawn,
	// GetActor() non-null) and are never re-stamped here, guaranteeing zero behavior change for actors.
	// Collect-then-mutate so the re-registration below does not modify Records mid-iteration.
	TArray<FGuid> StaleParticipantIDs;
	for (const TPair<FGuid, FCrowdyEntityRecord>& Pair : Records)
	{
		const FCrowdyEntityRecord& Record = Pair.Value;
		if (Record.Role == ECrowdyRole::Owner && !Record.WriterID.IsValid()
			&& Record.GetActor() == nullptr && Record.GetParticipant() != nullptr)
		{
			StaleParticipantIDs.Add(Pair.Key);
		}
	}

	for (const FGuid& OldNetID : StaleParticipantIDs)
		RestampParticipantIdentity(OldNetID);

	// A placed Leader entity usually registers before this client knows its own id, so it cannot have seen that it leads.
	ReassignLeaderOwnedEntities();
}

void UCrowdyEntitySubsystem::OnLeaderUpdated(const FGuid& /*NewLeaderID*/, const FGuid& /*PreviousLeaderID*/)
{
	ReassignLeaderOwnedEntities();
}

void UCrowdyEntitySubsystem::ReassignLeaderOwnedEntities()
{
	// Collect-then-mutate: an ownership handler is free to register or destroy an entity.
	TArray<FGuid> LeaderOwned;
	for (const TPair<FGuid, FCrowdyEntityRecord>& Pair : Records)
	{
		if (Pair.Value.bLeaderOwned)
			LeaderOwned.Add(Pair.Key);
	}

	// Read each time: a handler above may sign out, which clears the Leader.
	for (const FGuid& NetID : LeaderOwned)
		ReassignOwnership(NetID, GetAppWriterID(), FGuid(), 0);
}

void UCrowdyEntitySubsystem::RekeyLocalPlayer(const FGuid& PreviousID)
{
	if (RetiredLocalPlayerIDs.Num() >= MaxRetiredLocalPlayerIDs)
	{
		RetiredLocalPlayerIDs.RemoveAt(0);
	}
	RetiredLocalPlayerIDs.Add(PreviousID);

	// Collect-then-mutate: re-registration and the ownership handlers both change Records. A Leader entity follows
	// the Leader, not this player, so ReassignLeaderOwnedEntities moves those.
	TArray<FGuid> Owned;
	for (const TPair<FGuid, FCrowdyEntityRecord>& Pair : Records)
	{
		if (Pair.Value.WriterID == PreviousID && !Pair.Value.bLeaderOwned)
		{
			Owned.Add(Pair.Key);
		}
	}

	TArray<FCrowdyRekeyedID, TInlineAllocator<4>> Participants;
	UCrowdyActorTracker* Tracker = ResolveActorTracker();
	for (const FGuid& NetID : Owned)
	{
		const FCrowdyEntityRecord* Record = Records.Find(NetID);
		if (!Record)
		{
			continue;
		}
		if (NetID == PreviousID)
		{
			RekeyPlayerAvatar(PreviousID);
			continue;
		}
		if (!Record->GetActor() && Record->GetParticipant())
		{
			const FGuid NewNetID = RestampParticipantIdentity(NetID);
			Participants.Add({NetID, NewNetID});
			TrackRekeyedAnew(NewNetID);
			continue;
		}
		RepointRekeyed(NetID, PreviousID, Tracker);
	}

	if (UCrowdyEventRouter* Router = GetWorld() ? GetWorld()->GetSubsystem<UCrowdyEventRouter>() : nullptr)
	{
		Router->ForgetSender(PreviousID);
	}
	OnLocalPlayerRekeyed.Broadcast(PreviousID, LocalPlayerID, TConstArrayView<FCrowdyRekeyedID>(Participants));

	// A re-key normally happens while the connection is closed; one made while it is up announces at once.
	const UCrowdyUDPSubsystem* Udp = UdpSubsystem.Get();
	if (Udp && Udp->GetConnectionState() == EUDPConnectionState::Connected)
	{
		AnnounceRekeyedEntities();
	}
}

void UCrowdyEntitySubsystem::RekeyPlayerAvatar(const FGuid& PreviousID)
{
	FCrowdyEntityRecord Record = Records.FindChecked(PreviousID);
	AActor* Actor = Record.GetActor();
	UCrowdyEntityComponent* Component = IsValid(Actor) ? Actor->FindComponentByClass<UCrowdyEntityComponent>() : nullptr;

	// Stopped under the old id before the registry lets go of it, so nothing goes out under it again.
	TArray<uint8> Extras;
	const bool bWasSending = Component && Component->StopForRekey(LocalPlayerID, Extras);
	UnregisterEntity(PreviousID);
	if (!Component)
	{
		return;
	}

	Record.NetID = LocalPlayerID;
	Record.WriterID = LocalPlayerID;
	Record.Role = ECrowdyRole::Owner;
	if (TryRegisterEntity(Record) != ECrowdyEntityRegistration::Registered)
	{
		return;
	}
	Component->ResumeAfterRekey(bWasSending, MoveTemp(Extras));
	TrackRekeyedAnew(LocalPlayerID);
}

void UCrowdyEntitySubsystem::TrackRekeyedAnew(const FGuid& NetID)
{
	// Registered anew, so tracked anew: the values it already holds are not changes to notify.
	if (UCrowdyStateReplicator* Replicator = GetWorld() ? GetWorld()->GetSubsystem<UCrowdyStateReplicator>() : nullptr)
	{
		Replicator->SeedFromLive(NetID);
	}
	AwaitConnection(NetID, FGuid());
}

void UCrowdyEntitySubsystem::RepointRekeyed(const FGuid& NetID, const FGuid& PreviousID, UCrowdyActorTracker* Tracker)
{
	FCrowdyEntityRecord* Record = Records.Find(NetID);
	if (!Record)
	{
		return;
	}
	Record->WriterID = LocalPlayerID;
	AActor* Actor = Record->GetActor();
	if (UCrowdyEntityComponent* Component = IsValid(Actor) ? Actor->FindComponentByClass<UCrowdyEntityComponent>() : nullptr)
	{
		Component->RepointForRekey(LocalPlayerID);
	}
	if (Tracker)
	{
		Tracker->RepointWireId(NetID, LocalPlayerID);
	}
	AwaitConnection(NetID, PreviousID);
}

UCrowdyActorTracker* UCrowdyEntitySubsystem::ResolveActorTracker() const
{
#if WITH_DEV_AUTOMATION_TESTS
	if (UCrowdyActorTracker* Override = ActorTrackerForTest.Get())
	{
		return Override;
	}
#endif
	const UWorld* World = GetWorld();
	return World ? World->GetSubsystem<UCrowdyActorTracker>() : nullptr;
}

void UCrowdyEntitySubsystem::AwaitConnection(const FGuid& NetID, const FGuid& PreviousWriterID)
{
	// A second re-key before the connection opens keeps the owner peers still hold.
	const bool bWaiting = RekeyedAwaitingConnection.ContainsByPredicate([&NetID](const FRekeyedEntity& Entry) { return Entry.NetID == NetID; });
	if (NetID.IsValid() && !bWaiting)
	{
		RekeyedAwaitingConnection.Add({NetID, PreviousWriterID});
	}
}

void UCrowdyEntitySubsystem::HandleRealtimeUp()
{
	AnnounceRekeyedEntities();
}

void UCrowdyEntitySubsystem::AnnounceRekeyedEntities()
{
	if (RekeyedAwaitingConnection.IsEmpty())
	{
		return;
	}

	const TArray<FRekeyedEntity> Rekeyed = MoveTemp(RekeyedAwaitingConnection);
	RekeyedAwaitingConnection.Reset();
	AnnounceRekeyed(Rekeyed);

	// A peer that missed this, or heard the grant after the old id's departure, gets it again once that id is stale.
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	MergeRekeyRepeat(Rekeyed);
	World->GetTimerManager().SetTimer(RekeyRepeatTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		const TArray<FRekeyedEntity> Repeat = MoveTemp(RekeyedToRepeat);
		RekeyedToRepeat.Reset();
		AnnounceRekeyed(Repeat);
	}), RekeyRepeatSeconds, false);
}

void UCrowdyEntitySubsystem::MergeRekeyRepeat(TConstArrayView<FRekeyedEntity> Rekeyed)
{
	for (const FRekeyedEntity& Entry : Rekeyed)
	{
		FRekeyedEntity* Held = RekeyedToRepeat.FindByPredicate([&Entry](const FRekeyedEntity& Waiting) { return Waiting.NetID == Entry.NetID; });
		if (!Held)
		{
			RekeyedToRepeat.Add(Entry);
			continue;
		}

		// A peer that missed every grant still holds the oldest owner, while that is an id this client answers to.
		Held->PreviousWriterID = RetiredLocalPlayerIDs.Contains(Held->PreviousWriterID) ? Held->PreviousWriterID : Entry.PreviousWriterID;
	}
}

void UCrowdyEntitySubsystem::AnnounceRekeyed(TConstArrayView<FRekeyedEntity> Rekeyed)
{
	UCrowdyStateReplicator* Replicator = GetWorld() ? GetWorld()->GetSubsystem<UCrowdyStateReplicator>() : nullptr;
	for (const FRekeyedEntity& Entry : Rekeyed)
	{
		const FCrowdyEntityRecord* Record = Records.Find(Entry.NetID);
		if (!Record || !IsRecordLocallyOwned(*Record))
		{
			continue;
		}

		// Peers compare-and-swap on the owner they hold, so the grant names that one; the new owner's wire id follows.
		AActor* Actor = Record->GetActor();
		UCrowdyEntityComponent* Component = IsValid(Actor) ? Actor->FindComponentByClass<UCrowdyEntityComponent>() : nullptr;
		if (Component && Entry.PreviousWriterID.IsValid())
		{
			SendRekeyGrant(*Component, Entry.PreviousWriterID);
		}
		if (Replicator)
		{
			Replicator->ForceFullState(Entry.NetID);
		}

		// Only an entity a spawn event made has spawn data; a peer that still holds it under its old owner ignores this.
		if (Component && Component->bSpawnDataDelivered)
		{
			AnnounceSpawn(Actor, Component->SpawnData);
		}
	}
}

void UCrowdyEntitySubsystem::SendRekeyGrant(UCrowdyEntityComponent& Component, const FGuid& PreviousWriterID)
{
	// The user can have changed with the sign-in that re-keyed, so peers learn the current one.
	const int64 NewOwnerUserID = GetLocalUserID();
#if WITH_DEV_AUTOMATION_TESTS
	if (bCaptureAnnouncedSpawnsForTest)
	{
		RekeyGrantsForTest.Add({PreviousWriterID, Component.GetWriterID()});
		RekeyGrantUsersForTest.Add(NewOwnerUserID);
		return;
	}
#endif
	Component.GrantOwnership(Component.GetWriterID(), PreviousWriterID, NewOwnerUserID);
}

void UCrowdyEntitySubsystem::CancelRekeyRepeat()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RekeyRepeatTimer);
	}
	RekeyedToRepeat.Reset();
}

#if WITH_DEV_AUTOMATION_TESTS
bool UCrowdyEntitySubsystem::RunRekeyRepeatForTest()
{
	const UWorld* World = GetWorld();
	if (!World || !World->GetTimerManager().IsTimerActive(RekeyRepeatTimer))
	{
		return false;
	}
	const TArray<FRekeyedEntity> Repeat = MoveTemp(RekeyedToRepeat);
	CancelRekeyRepeat();
	AnnounceRekeyed(Repeat);
	return true;
}
#endif

FGuid UCrowdyEntitySubsystem::RegisterParticipant(UObject* Participant, const ECrowdyOwnership Ownership)
{
	check(IsInGameThread());

	if (!IsValid(Participant))
	{
		UE_LOG(LogCrowdyReplication, Warning, TEXT("[CrowdyEntitySubsystem]: RegisterParticipant called with an invalid participant."));
		return FGuid{};
	}

	ECrowdyRole Role;
	FGuid WriterID;
	UCrowdyEntityComponent::DeriveAuthority(Ownership, GetLocalPlayerID(), Role, WriterID);

	// Host: world singleton keyed by class path - every client computes the same id, no salt.
	// LocalClient: owner-salted so two clients' same-class participants get distinct ids.
	const FString PathName = Participant->GetClass()->GetPathName();
	const FString Seed = (Ownership == ECrowdyOwnership::Host)
		? PathName
		: PathName + TEXT(":") + WriterID.ToString();

	FCrowdyEntityRecord Record;
	Record.NetID       = UHelperFunctions::GetDeterministicID(FCrowdyTypeIDGenerator::GenerateFromString(Seed));
	Record.WriterID     = WriterID;
	Record.Role        = Role;
	Record.ClassID     = UCrowdyClassRegistry::Get()->GetID(Participant->GetClass());
	Record.Participant = Participant;

	// A refused registration means the id resolves to somebody else's live participant, so handing it back would
	// have the caller bind its state under an id that does not answer for it. It gets no id instead.
	if (TryRegisterEntity(Record) != ECrowdyEntityRegistration::Registered)
	{
		return FGuid{};
	}

	return Record.NetID;
}

FGuid UCrowdyEntitySubsystem::RegisterParticipant(UObject* Participant)
{
	return RegisterParticipant(Participant, ECrowdyOwnership::Host);
}

void UCrowdyEntitySubsystem::UnregisterParticipant(UObject* Participant)
{
	check(IsInGameThread());

	if (!Participant) return;

	const FGuid NetID = FindEntityID(Participant);
	if (NetID.IsValid())
		UnregisterEntity(NetID);
}

FGuid UCrowdyEntitySubsystem::RestampParticipantIdentity(const FGuid& OldNetID)
{
	const FCrowdyEntityRecord* Existing = Records.Find(OldNetID);
	if (!Existing) return FGuid();

	FCrowdyEntityRecord Record = *Existing;
	UObject* Participant = Record.GetParticipant();
	if (!IsValid(Participant))
	{
		UnregisterEntity(OldNetID);
		return FGuid();
	}

	Record.WriterID = LocalPlayerID;
	const FString Seed = Participant->GetClass()->GetPathName() + TEXT(":") + Record.WriterID.ToString();
	const FGuid NewNetID = UHelperFunctions::GetDeterministicID(FCrowdyTypeIDGenerator::GenerateFromString(Seed));

	if (NewNetID == OldNetID)
	{
		// Owner resolved to the same salt (already correct) - update the record in place.
		Records.Add(OldNetID, Record);
		return OldNetID;
	}

	UnregisterEntity(OldNetID);
	Record.NetID = NewNetID;
	return TryRegisterEntity(Record) == ECrowdyEntityRegistration::Registered ? NewNetID : FGuid();
}

//Networked entity lifecycle

AActor* UCrowdyEntitySubsystem::SpawnEntity(const TSubclassOf<AActor> EntityClass, const FTransform& SpawnTransform, const FInstancedStruct& InitialState)
{
	if (!EntityClass)
	{
		UE_LOG(LogCrowdyReplication, Error, TEXT("[CrowdyEntitySubsystem]: SpawnEntity called with a null class."));
		return nullptr;
	}

	const UCrowdyEntityComponent* Defaults = AActor::GetActorClassDefaultComponent<UCrowdyEntityComponent>(EntityClass);
	if (Defaults && Defaults->OwnedBy == ECrowdyOwnedBy::Leader && !IsLocalLeader())
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: SpawnEntity of %s refused: it is Owned By Leader, so only the client that leads may spawn it."),
			*EntityClass->GetName());
		return nullptr;
	}

	const uint32 ClassID = UCrowdyClassRegistry::Get()->GetID(EntityClass);

	AActor* Actor = GetWorld()->SpawnActorDeferred<AActor>(EntityClass, SpawnTransform, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!IsValid(Actor)) return nullptr;

	const FGuid EntityID = FGuid::NewGuid();

	// Inject identity before BeginPlay; the component registers the record itself. Its user is read live from the session.
	UCrowdyEntityComponent* Component = Actor->FindComponentByClass<UCrowdyEntityComponent>();
	if (Component)
		Component->InitIdentity(EntityID, LocalPlayerID, 0, ECrowdyRole::Owner, ClassID);

	Actor->FinishSpawning(SpawnTransform);

	if (!Component)
		Component = AddStaticEntityComponent(Actor, EntityID, LocalPlayerID, 0, ECrowdyRole::Owner, ClassID);

	if (Component)
	{
		Component->EnablePresence();
		Component->DeliverSpawnData(InitialState, true);
	}

	AnnounceSpawn(Actor, InitialState);

	UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
		TEXT("[CrowdyEntitySubsystem]: Spawn dispatched: entity %s, class %s, location %s."),
		*EntityID.ToString(), *EntityClass->GetName(), *SpawnTransform.GetLocation().ToString());

	return Actor;
}

void UCrowdyEntitySubsystem::AnnounceSpawn(AActor* Actor, const FInstancedStruct& InitialState)
{
	// A spawn handler may already have destroyed the entity again.
	const FGuid EntityID = FindEntityID(Actor);
	const FCrowdyEntityRecord* Record = EntityID.IsValid() ? Records.Find(EntityID) : nullptr;
	if (!IsValid(Actor) || !Record)
		return;

	FCrowdyEntitySpawnEvent SpawnEvent;
	SpawnEvent.EntityID       = EntityID;
	SpawnEvent.WriterID        = Record->WriterID;
	SpawnEvent.OwnerUserID    = GetOwnerUserID(*Record);
	SpawnEvent.ClassID       = UCrowdyClassRegistry::Get()->GetID(Actor->GetClass());
	SpawnEvent.ClassPath      = Actor->GetClass()->GetPathName();
	SpawnEvent.SpawnTransform = Actor->GetActorTransform();
	SpawnEvent.InitialState   = InitialState;

#if WITH_DEV_AUTOMATION_TESTS
	if (bCaptureAnnouncedSpawnsForTest)
		AnnouncedSpawnsForTest.Add(SpawnEvent);
#endif

	FInstancedStruct Payload;
	Payload.InitializeAs<FCrowdyEntitySpawnEvent>(SpawnEvent);
	DispatchGameEvent(Actor, MoveTemp(Payload), ECrowdyTarget::Everyone, nullptr, ECrowdyDecayRate::No_Decay, SpawnDistance);
}

void UCrowdyEntitySubsystem::DestroyEntity(AActor* TargetEntity)
{
	const FGuid EntityID = FindEntityID(TargetEntity);
	if (!EntityID.IsValid())
	{
		UE_LOG(LogCrowdyReplication, Error, TEXT("[CrowdyEntitySubsystem]: DestroyEntity — '%s' is not a registered entity."),
			*GetNameSafe(TargetEntity));
		return;
	}

	const FCrowdyEntityRecord* Record = Records.Find(EntityID);
	if (Record && Record->bLeaderOwned && !IsRecordLocallyOwned(*Record))
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: DestroyEntity of '%s' refused: it is Owned By Leader, so only the client that leads may destroy it."),
			*GetNameSafe(TargetEntity));
		return;
	}

	FCrowdyEntityDestroyEvent DestroyEvent;
	DestroyEvent.EntityID = EntityID;

	FInstancedStruct Payload;
	Payload.InitializeAs<FCrowdyEntityDestroyEvent>(DestroyEvent);
	DispatchGameEvent(TargetEntity, MoveTemp(Payload));

	float Delay = 0.f;
	if (UCrowdyEntityComponent* Component = TargetEntity->FindComponentByClass<UCrowdyEntityComponent>())
	{
		// Sending stops with the destroy rather than with the actor, so updates sent during Destroy Delay cannot
		// draw the entity again on clients that already removed it.
		Component->StopReplication();
		Component->OnCrowdyDestroyed.Broadcast(true);
		Delay = Component->DestroyDelay;
	}

	// Its owner may be another client whose repeated spawn is already on its way here.
	RememberDestroyed(EntityID);
	UnregisterEntity(EntityID);
	DestroyAfterDelay(TargetEntity, Delay);
}

void UCrowdyEntitySubsystem::RegisterStaticEntity(AActor* Entity, const bool bUseDeterministicID, const int64 Seed)
{
	if (!IsValid(Entity)) return;

	if (FindEntityID(Entity).IsValid())
	{
		UE_LOG(LogCrowdyReplication, Warning, TEXT("[CrowdyEntitySubsystem]: RegisterStaticEntity — '%s' is already registered (it likely has a UCrowdyEntityComponent)."),
			*GetNameSafe(Entity));
		return;
	}

	const uint32 ClassID = UCrowdyClassRegistry::Get()->GetID(Entity->GetClass());
	const FGuid EntityID = bUseDeterministicID ? UHelperFunctions::GetDeterministicID(Seed) : FGuid::NewGuid();

	UCrowdyEntityComponent* Component = Entity->FindComponentByClass<UCrowdyEntityComponent>();
	if (Component)
	{
		// Component exists but never resolved an ID (it would be registered otherwise)
		Component->InitIdentity(EntityID, LocalPlayerID, 0, ECrowdyRole::Owner, ClassID);

		FCrowdyEntityRecord Record;
		Record.NetID   = EntityID;
		Record.WriterID = LocalPlayerID;
		Record.Role    = ECrowdyRole::Owner;
		Record.ClassID = ClassID;
		Record.Participant = Entity;
		RegisterEntity(Record);
	}
	else
	{
		// RegisterComponent runs the component's BeginPlay, which registers the record
		Component = AddStaticEntityComponent(Entity, EntityID, LocalPlayerID, 0, ECrowdyRole::Owner, ClassID);
	}

	if (Component)
		Component->OnCrowdySpawned.Broadcast(FInstancedStruct(), true);
}

void UCrowdyEntitySubsystem::DispatchGameEvent(const AActor* Context, FInstancedStruct&& Payload,
	const ECrowdyTarget Target, const AActor* TargetEntity,
	const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance)
{
	if (!IsValid(Context))
	{
		WarnNullActor(TEXT("DispatchGameEvent"), TEXT("context"));
		return;
	}
	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("DispatchGameEvent"));
		return;
	}

	// The actor IS the position: an actor-sent event goes out from where that actor stands.
	DispatchGameEventAt(Context->GetActorLocation(), MoveTemp(Payload), Target, TargetEntity,
		DecayRate, ReplicationDistance);
}

bool UCrowdyEntitySubsystem::ResolveGameEventRouting(const ECrowdyTarget Target, const AActor* TargetEntity,
	const FVector& Location, FGuid& OutTargetID, int64& OutChunkX, int64& OutChunkY, int64& OutChunkZ)
{
	if (Target == ECrowdyTarget::Entity || Target == ECrowdyTarget::Owner)
	{
		const FGuid NetID = FindEntityID(TargetEntity);
		const FCrowdyEntityRecord* Record = FindRecord(NetID);
		if (!Record)
		{
			UE_LOG(LogCrowdyReplication, Warning, TEXT("[CrowdyEntitySubsystem]: DispatchGameEvent — target '%s' is not a registered entity, event dropped."),
				*GetNameSafe(TargetEntity));
			return false;
		}

		// Owner routing matches against player IDs, so address the entity's owning client
		OutTargetID = Target == ECrowdyTarget::Owner ? Record->WriterID : NetID;
	}

	UHelperFunctions::GetChunkCoordinateAtLocation(this, Location, OutChunkX, OutChunkY, OutChunkZ);
	return true;
}

void UCrowdyEntitySubsystem::DispatchGameEventAt(const FVector& Location, FInstancedStruct&& Payload,
	const ECrowdyTarget Target, const AActor* TargetEntity,
	const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance)
{
	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("DispatchGameEventAt"));
		return;
	}

	FGuid TargetID;
	int64 ChunkX, ChunkY, ChunkZ;
	if (!ResolveGameEventRouting(Target, TargetEntity, Location, TargetID, ChunkX, ChunkY, ChunkZ))
	{
		return;
	}

	if (Bridge->DispatchGameEventFn)
		Bridge->DispatchGameEventFn(ChunkX, ChunkY, ChunkZ,
			DecayRate, ReplicationDistance,
			LocalPlayerID, MoveTemp(Payload), Target, TargetID, false);
}

void UCrowdyEntitySubsystem::DispatchGameEventView(const AActor* Context, const UScriptStruct* PayloadStruct,
	const void* PayloadMemory, const ECrowdyTarget Target, const AActor* TargetEntity,
	const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance)
{
	if (!IsValid(Context))
	{
		WarnNullActor(TEXT("DispatchGameEventView"), TEXT("context"));
		return;
	}
	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("DispatchGameEventView"));
		return;
	}

	// The actor IS the position, exactly as the owning overload reads it.
	DispatchGameEventViewAt(Context->GetActorLocation(), PayloadStruct, PayloadMemory, Target, TargetEntity,
		DecayRate, ReplicationDistance);
}

void UCrowdyEntitySubsystem::DispatchGameEventViewAt(const FVector& Location, const UScriptStruct* PayloadStruct,
	const void* PayloadMemory, const ECrowdyTarget Target, const AActor* TargetEntity,
	const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance)
{
	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("DispatchGameEventViewAt"));
		return;
	}

	FGuid TargetID;
	int64 ChunkX, ChunkY, ChunkZ;
	if (!ResolveGameEventRouting(Target, TargetEntity, Location, TargetID, ChunkX, ChunkY, ChunkZ))
	{
		return;
	}

	if (Bridge->DispatchGameEventViewFn)
		Bridge->DispatchGameEventViewFn(ChunkX, ChunkY, ChunkZ,
			DecayRate, ReplicationDistance,
			LocalPlayerID, PayloadStruct, PayloadMemory, Target, TargetID);
}

void UCrowdyEntitySubsystem::DispatchGameEventToClientAt(const FVector& Location, const UScriptStruct* PayloadStruct,
	const void* PayloadMemory, const FGuid& ClientID)
{
	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("DispatchGameEventToClientAt"));
		return;
	}

	// A NaN or an absurd magnitude has no chunk: the cast that derives one is undefined for it.
	if (Location.ContainsNaN() || Location.GetAbsMax() > CrowdyMaxAddressableWorldCoordinate || !IsValid(GetWorld()))
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: DispatchGameEventToClientAt - no chunk can be derived from location %s; dropping."),
			*Location.ToString());
		return;
	}

	int64 ChunkX = 0, ChunkY = 0, ChunkZ = 0;
	UHelperFunctions::GetChunkCoordinateAtLocation(this, Location, ChunkX, ChunkY, ChunkZ);

	if (Bridge->DispatchGameEventViewFn)
		Bridge->DispatchGameEventViewFn(ChunkX, ChunkY, ChunkZ, ECrowdyDecayRate::No_Decay, ECrowdyReplicationDistance::One_Chunk,
			LocalPlayerID, PayloadStruct, PayloadMemory, ECrowdyTarget::Owner, ClientID);
}

void UCrowdyEntitySubsystem::DispatchSingleActorMessage(const AActor* TargetActor, FInstancedStruct Payload)
{
	if (!IsValid(TargetActor))
	{
		WarnNullActor(TEXT("DispatchSingleActorMessage"), TEXT("target"));
		return;
	}
	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("DispatchSingleActorMessage"));
		return;
	}

	// The destination actor must be a registered entity - that NetID is the UUID the server routes by.
	const FGuid TargetID = FindEntityID(TargetActor);
	if (!TargetID.IsValid())
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: DispatchSingleActorMessage — '%s' is not a registered entity; dropping."),
			*GetNameSafe(TargetActor));
		return;
	}

	// The actor IS the destination: the chunk comes from where it stands.
	DispatchSingleActorMessageTo(TargetID, TargetActor->GetActorLocation(), MoveTemp(Payload));
}

void UCrowdyEntitySubsystem::DispatchSingleActorMessageTo(const FGuid& TargetNetID, const FVector& Location,
	FInstancedStruct Payload)
{
	// The registry this reads and the transport it hands to are both game-thread only.
	check(IsInGameThread());

	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("DispatchSingleActorMessageTo"));
		return;
	}

	// The NetID is the UUID the server routes by; without one there is no destination.
	if (!TargetNetID.IsValid())
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: DispatchSingleActorMessageTo - target NetID is invalid; dropping."));
		return;
	}

	// A chunk coordinate is floor(coord / chunk size) cast to int64, which is undefined for a value that
	// does not fit. A NaN, an infinity or an absurd magnitude would address the message to a region no
	// receiver is in, or to whatever the undefined cast produced, so reject it here where every caller
	// passes through rather than trusting each one to have checked.
	if (Location.ContainsNaN() || Location.GetAbsMax() > CrowdyMaxAddressableWorldCoordinate)
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: DispatchSingleActorMessageTo - location %s is not a position a chunk can be derived from; dropping."),
			*Location.ToString());
		return;
	}

	// GetChunkCoordinateAtLocation yields zeros when it cannot resolve a world, so its precondition is
	// checked here instead of addressing a message to chunk zero.
	if (!IsValid(GetWorld()))
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: DispatchSingleActorMessageTo - no world to derive a chunk from; dropping."));
		return;
	}

	int64 ChunkX = 0, ChunkY = 0, ChunkZ = 0;
	UHelperFunctions::GetChunkCoordinateAtLocation(this, Location, ChunkX, ChunkY, ChunkZ);

	if (Bridge->DispatchSingleActorMessageFn)
	{
		const FCrowdyActorId TargetWireID = ResolveTargetWireId(TargetNetID, GetWorld()->GetSubsystem<UCrowdyActorTracker>());
		Bridge->DispatchSingleActorMessageFn(ChunkX, ChunkY, ChunkZ, TargetWireID, MoveTemp(Payload), false);
	}
}

FCrowdyActorId UCrowdyEntitySubsystem::ResolveTargetWireId(const FGuid& NetID, const UCrowdyActorTracker* Tracker) const
{
	// A player's avatar always sends under its NetID, a Leader entity under its owner's id, and anything else under the
	// id last heard, which follows the entity when it changes hands.
	const FCrowdyEntityRecord* Record = Records.Find(NetID);
	if (Record && Record->bLeaderOwned)
		return FCrowdyActorId::ForOwner(NetID, Record->WriterID);

	FCrowdyActorId WireId = FCrowdyActorId::FromGuid(NetID);
	const bool bAvatar = Record && Record->bAvatar;
	if (Tracker && !bAvatar)
		Tracker->FindWireId(NetID, WireId);
	return WireId;
}

FGuid UCrowdyEntitySubsystem::ResolveEventAddressee(const FGuid& NetID, const FGuid& WriterID) const
{
	const UWorld* World = GetWorld();
	return ResolveEventAddressee(NetID, WriterID, World ? World->GetSubsystem<UCrowdyActorTracker>() : nullptr);
}

FGuid UCrowdyEntitySubsystem::ResolveEventAddressee(const FGuid& NetID, const FGuid& WriterID, const UCrowdyActorTracker* Tracker) const
{
	FCrowdyActorId Heard;
	const bool bHeardAnotherOwner = Tracker && Tracker->FindWireId(NetID, Heard)
		&& Heard.Octets[0] == FCrowdyActorId::OwnerTaggedMarker && Heard != FCrowdyActorId::ForOwner(NetID, WriterID);
	return bHeardAnotherOwner ? FGuid() : WriterID;
}

bool UCrowdyEntitySubsystem::IsWireIdUnheard(const FGuid& NetID) const
{
	const UWorld* World = GetWorld();
	return IsWireIdUnheard(NetID, World ? World->GetSubsystem<UCrowdyActorTracker>() : nullptr);
}

bool UCrowdyEntitySubsystem::IsWireIdUnheard(const FGuid& NetID, const UCrowdyActorTracker* Tracker) const
{
	// An avatar's id never moves, and a client holds it only because it was heard.
	const FCrowdyEntityRecord* Record = Records.Find(NetID);
	return Tracker && Record && !Record->bAvatar && !Tracker->HasHeardCurrentWireId(NetID);
}

bool UCrowdyEntitySubsystem::IsHeardUnderOwnerTag(const FGuid& NetID) const
{
	const UCrowdyActorTracker* Tracker = ResolveActorTracker();
	FCrowdyActorId Heard;
	return Tracker && Tracker->FindWireId(NetID, Heard) && Heard.Octets[0] == FCrowdyActorId::OwnerTaggedMarker;
}

void UCrowdyEntitySubsystem::PublishReliableRpc(const FString& ChannelName, const TArray<uint8>& ChannelPayload)
{
	if (!Bridge)
	{
		WarnNetworkingUnavailable(TEXT("PublishReliableRpc"));
		return;
	}

	if (Bridge->PublishReliableRpcFn)
	{
		Bridge->PublishReliableRpcFn(ChannelName, ChannelPayload);
	}
	else
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: PublishReliableRpc — channel transport not wired; a reliable RPC was dropped."));
	}
}

TArray<AActor*> UCrowdyEntitySubsystem::GetEntitiesByOwner(const FGuid& WriterID) const
{
	TArray<AActor*> Result;
	for (const auto& Pair : Records)
	{
		if (Pair.Value.WriterID == WriterID)
		{
			if (AActor* Actor = Pair.Value.GetActor())
				Result.Add(Actor);
		}
	}
	return Result;
}

TArray<AActor*> UCrowdyEntitySubsystem::GetEntitiesByOwnerUser(const int64 OwnerUserID) const
{
	TArray<AActor*> Result;
	if (OwnerUserID == 0)
		return Result;

	const int64 LocalUserID = GetLocalUserID();
	for (const TPair<FGuid, FCrowdyEntityRecord>& Pair : Records)
	{
		const FCrowdyEntityRecord& Record = Pair.Value;
		if (Record.bLeaderOwned || Record.Role == ECrowdyRole::WorldOwned)
			continue;

		const bool bWrittenHere = FCrowdyEntityRecord::IsWrittenBy(Record.Role, Record.WriterID, LocalPlayerID, FGuid());
		if ((bWrittenHere ? LocalUserID : Record.OwnerUserID) != OwnerUserID)
			continue;

		if (AActor* Actor = Record.GetActor())
			Result.Add(Actor);
	}
	return Result;
}

void UCrowdyEntitySubsystem::ReassignOwnership(const FGuid& NetID, const FGuid& NewWriterID,
	const FGuid& ExpectedPreviousWriterID, const int64 NewOwnerUserID)
{
	check(IsInGameThread());

	FCrowdyEntityRecord* Record = Records.Find(NetID);
	if (!Record)
	{
		// Not present locally (e.g. a proxy that has not spawned yet). The router defers a grant for a not-yet-
		// present entity, so this is a benign miss rather than a lost transfer.
		return;
	}

	const FGuid PreviousWriterID = Record->WriterID;

	// Compare-and-swap: a stale or duplicate grant whose expected previous owner no longer matches is dropped.
	// Skipped when the caller passes an invalid expectation (a World entity has no per-client owner id), and
	// for a proxy whose owner this client never learned (it missed the spawn event), so it has nothing to compare.
	const bool bOwnerUnknown = Record->Role == ECrowdyRole::RemoteProxy && !PreviousWriterID.IsValid();
	if (ExpectedPreviousWriterID.IsValid() && !bOwnerUnknown && PreviousWriterID != ExpectedPreviousWriterID)
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
			TEXT("[CrowdyEntitySubsystem]: ReassignOwnership %s dropped — expected previous owner %s but current is %s."),
			*NetID.ToString(), *ExpectedPreviousWriterID.ToString(), *PreviousWriterID.ToString());
		return;
	}

	const ECrowdyRole NewRole = DeriveRole(*Record, NewWriterID);

	// Idempotent: re-applying the same owner (a duplicate grant) is a no-op. A Leader entity can keep its owner and
	// change role, when this client learns its own id after the Leader's.
	if (PreviousWriterID == NewWriterID && (!Record->bLeaderOwned || Record->Role == NewRole))
	{
		// The writer did not move, so there is nothing to announce; a user the grant names fills only an unknown one.
		if (NewOwnerUserID != 0 && Record->OwnerUserID == 0)
			Record->OwnerUserID = NewOwnerUserID;
		return;
	}

	Record->WriterID = NewWriterID;
	Record->OwnerUserID = NewOwnerUserID;
	Record->Role    = NewRole;

	// Capture the actor before broadcasting so a re-entrant handler cannot leave us reading a freed record.
	AActor* Actor = Record->GetActor();

	// Keep the entity component's cached identity in sync and let it move any Dynamic-mode continuous channel.
	if (IsValid(Actor))
	{
		if (UCrowdyEntityComponent* Component = Actor->FindComponentByClass<UCrowdyEntityComponent>())
			Component->ApplyOwnershipReassignment(NewWriterID, NewRole);
	}

	// A handler is free to destroy the actor, so the pointer is re-checked rather than carried across a call.
	if (!IsValid(Actor))
		Actor = nullptr;

	UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
		TEXT("[CrowdyEntitySubsystem]: ReassignOwnership %s: %s -> %s (role %d)."),
		*NetID.ToString(), *PreviousWriterID.ToString(), *NewWriterID.ToString(), static_cast<int32>(NewRole));

	OnEntityOwnershipChanged.Broadcast(Actor, NetID, NewWriterID, PreviousWriterID);

	// The entity's own listeners are told last, after the systems that track it have re-pointed themselves at the
	// new owner. Game code told "you own this now" typically writes and marks replicated state straight away, and
	// that only reaches the wire once the state replicator already tracks the entity under its new owner. The
	// actor is re-resolved because a handler above may have destroyed it.
	if (IsValid(Actor))
	{
		if (UCrowdyEntityComponent* Component = Actor->FindComponentByClass<UCrowdyEntityComponent>())
		{
#if WITH_DEV_AUTOMATION_TESTS
			Component->TrackersRepointedStep = ++UCrowdyEntityComponent::OwnershipStepCounter;
#endif
			Component->BroadcastOwnershipAssigned();
		}
	}
}

void UCrowdyEntitySubsystem::NotifyOwnershipRequested(AActor* TargetEntity, const FGuid& RequesterID, const int64 RequesterUserID)
{
	// A player avatar's NetID equals its player id, so FindEntity resolves the requester's avatar when it exists on
	// this client; otherwise the actor is null and game code falls back to the always-valid RequesterID.
	AActor* RequesterActor = FindEntity(RequesterID);
	OnOwnershipRequested.Broadcast(TargetEntity, RequesterActor, RequesterID, RequesterUserID);
}

// Remote handlers

void UCrowdyEntitySubsystem::HandleRemoteSpawn(const FCrowdyEntitySpawnEvent& Event)
{
	if (!Event.EntityID.IsValid())
	{
		UE_LOG(LogCrowdyReplication, Warning,
			TEXT("[CrowdyEntitySubsystem]: Remote spawn carries no entity id; dropping."));
		return;
	}

	if (WasDestroyedWithin(Event.EntityID, DestroyedSpawnRefusedSeconds))
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
			TEXT("[CrowdyEntitySubsystem]: Spawn for entity %s ignored: it was destroyed moments ago."), *Event.EntityID.ToString());
		return;
	}

	// This entity may already be registered: a rendering backend enrols one as soon as its position updates
	// arrive, which is often before the spawn event that names its class. A spawn event is written by an ordinary
	// peer and reaches every client, so what it may do to a record that already exists is limited to filling in
	// what this client does not know yet. It never re-points an answer already settled here, and it never sets the
	// role, which is decided only by whatever registered the entity on this machine.
	if (FCrowdyEntityRecord* Existing = Records.Find(Event.EntityID))
	{
		// A player's avatar never announces a spawn, so one naming it is forged and changes nothing.
		if (Existing->bAvatar)
		{
			UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
				TEXT("[CrowdyEntitySubsystem]: Spawn for entity %s ignored: it is a player's avatar, which sends no spawn event."), *Event.EntityID.ToString());
			return;
		}

		// The class is a fact about the entity rather than a claim about who may act on it, so an unset one is
		// filled in - this backfill is what the branch exists for. A class already recorded is kept: whatever
		// registered the entity here knows what it actually put in the world.
		if (Existing->ClassID == CROWDY_INVALID_CLASS_ID)
		{
			Existing->ClassID = Event.ClassID;
		}

		// An owner is filled in only when the record has none, and never with the local player's id. "This client
		// owns it" is an answer only this client's own spawn produces; accepted from the network it would make a
		// peer's entity read as locally owned here, and that reading is what decides whether this client creates
		// and pins the server-side container row bound to the entity's id - a row the real owner then cannot bind,
		// because the id is already taken by the wrong user. An owner already recorded is likewise never
		// re-pointed: ownership moves through ReassignOwnership, which compares against the expected previous
		// owner and re-derives the role along with it. A record whose role already says this client owns the entity
		// is excluded even when its owner id is still empty - that is a participant enrolled before the local
		// player id arrived, waiting for its own id, not a slot for a peer to name an owner in.
		const bool bOwnerIsFillable = !Existing->WriterID.IsValid() && Existing->Role != ECrowdyRole::Owner && !Existing->bLeaderOwned;
		if (bOwnerIsFillable && Event.WriterID.IsValid() && Event.WriterID != LocalPlayerID)
		{
			Existing->WriterID = Event.WriterID;
		}

		// The owner user is learned once, from the writer the record names; a known one is never overwritten by a spawn.
		const bool bUserIsFillable = Existing->OwnerUserID == 0 && !Existing->bLeaderOwned;
		if (bUserIsFillable && Event.WriterID.IsValid() && Event.WriterID != LocalPlayerID && Event.WriterID == Existing->WriterID)
		{
			Existing->OwnerUserID = Event.OwnerUserID;
		}

		// Whether an actor still has to be spawned is a separate question from what the record says. An actor
		// already standing for this id is the pooled proxy this branch was written for, and spawning again would
		// give the entity two bodies. That proxy arrived before this event, so it is handed the spawn data here.
		if (AActor* ExistingActor = Existing->GetActor(); IsValid(ExistingActor))
		{
			UCrowdyEntityComponent* Component = Existing->Role == ECrowdyRole::RemoteProxy
				? ExistingActor->FindComponentByClass<UCrowdyEntityComponent>() : nullptr;
			if (Component)
			{
				// A proxy drawn before this event was given the record's owner while it was still unknown.
				if (!Component->GetWriterID().IsValid() && Existing->WriterID.IsValid())
					Component->AssignPooledIdentity(Event.EntityID, Existing->WriterID, Existing->OwnerUserID, ECrowdyRole::RemoteProxy, Existing->ClassID);
				Component->EnablePresence();
				Component->DeliverSpawnData(Event.InitialState, false);
			}
			return;
		}

		// Anything this client owns or hosts keeps both its record and its representation whatever a peer claims
		// about the id. Only a record that says "another client simulates this" can be displaced by that client.
		if (Existing->Role != ECrowdyRole::RemoteProxy)
		{
			return;
		}

		// Nothing live is behind the record: it is a slot a backend is about to activate an actor into, so the
		// backfill above is the whole of the work here and no second actor is spawned for it.
		if (!IsValid(Existing->GetParticipant()))
		{
			return;
		}

		// What is left is a non-actor stand-in for a remote entity, a crowd avatar enrolled from position updates
		// before this event landed. The entity does have a body and this event names it, so the spawn goes ahead;
		// the stand-in gives up the id in ReleaseRemoteStandIn, once the actor is about to exist.
	}

	// Duplicate spawn event arrived while the class is still loading - the first one is already pending.
	if (PendingRemoteSpawns.Contains(Event.EntityID))
		return;

	FSoftClassPath ClassPath = UCrowdyClassRegistry::Get()->Resolve(Event.ClassID);
	// The sender's path makes names, so it goes through the name budget before the engine parses it.
	FSoftObjectPath SentPath;
	if (!ClassPath.IsValid() && CrowdyWirePlan::MakeSoftPath(Event.ClassPath, SentPath) && !SentPath.IsNull())
		ClassPath = FSoftClassPath(SentPath.ToString());

	if (!ClassPath.IsValid())
	{
		UE_LOG(LogCrowdyReplication, Error, TEXT("[CrowdyEntitySubsystem]: Unknown ClassID %u and no usable class path on remote spawn %s."),
			Event.ClassID, *Event.EntityID.ToString());
		return;
	}

	if (UClass* LoadedClass = ClassPath.ResolveClass())
	{
		FinishRemoteSpawn(Event, LoadedClass);
		return;
	}

	// Class is not in memory; stream it in and hold the spawn until it lands.
	// A destroy event arriving during the load cancels the spawn.
	FPendingRemoteSpawn& Pending = PendingRemoteSpawns.Add(Event.EntityID);
	Pending.SpawnEvent = Event;
	Pending.LoadHandle = UAssetManager::GetStreamableManager().RequestAsyncLoad(
		ClassPath,
		FStreamableDelegate::CreateUObject(this, &UCrowdyEntitySubsystem::OnRemoteSpawnClassLoaded,
			Event.EntityID, ClassPath));
}

void UCrowdyEntitySubsystem::OnRemoteSpawnClassLoaded(const FGuid EntityID, const FSoftClassPath ClassPath)
{
	FPendingRemoteSpawn Pending;
	if (!PendingRemoteSpawns.RemoveAndCopyValue(EntityID, Pending))
		return; // destroyed (or torn down) while the class was loading

	UClass* LoadedClass = ClassPath.ResolveClass();
	if (!LoadedClass)
	{
		UE_LOG(LogCrowdyReplication, Error, TEXT("[CrowdyEntitySubsystem]: Failed to load class '%s' for remote spawn %s."),
			*ClassPath.ToString(), *EntityID.ToString());
		return;
	}

	FinishRemoteSpawn(Pending.SpawnEvent, LoadedClass);
}

void UCrowdyEntitySubsystem::ReleaseRemoteStandIn(const FGuid& NetID)
{
	const FCrowdyEntityRecord* Existing = Records.Find(NetID);
	if (!Existing)
	{
		return;
	}

	UObject* Participant = Existing->GetParticipant();
	if (!IsValid(Participant) || Participant->IsA<AActor>() || Existing->Role != ECrowdyRole::RemoteProxy)
	{
		return;
	}

	// Said out loud because it is a swap of what answers for an entity, not a detail: whatever was tracking the
	// stand-in (a targeting lookup, say) is dropped here and rebuilt against the actor.
	UE_LOG(LogCrowdyReplication, Warning,
		TEXT("[CrowdyEntitySubsystem]: Entity %s was standing in as '%s' when its spawn event arrived; releasing the id to the spawned actor."),
		*NetID.ToString(), *GetNameSafe(Participant));

	UnregisterEntity(NetID);
}

void UCrowdyEntitySubsystem::SetActorManager(UCrowdyActorManager* Manager)
{
	ActorManager = Manager;
}

bool UCrowdyEntitySubsystem::HandSpawnToCrowdRows(const FCrowdyEntitySpawnEvent& Event, UClass* EntityClass)
{
	UCrowdyRenderingBackend* Backend = ActorManager.IsValid() ? ActorManager->GetActiveBackend() : nullptr;
	if (!IsValid(Backend) || !Backend->DrawsEntitiesAsCrowdRows())
		return false;

	// An entity that sends no movement sends no updates, so no row is ever drawn for it: its actor is its only body.
	const UCrowdyEntityComponent* Template = Cast<UCrowdyEntityComponent>(
		AActor::GetActorClassDefaultComponent(EntityClass, UCrowdyEntityComponent::StaticClass()));
	if (!Template || !Template->ReplicatesMovementFor(EntityClass))
		return false;

	bool bAlreadyReported = true;
	if (Template->OwnedBy == ECrowdyOwnedBy::Leader)
		ReportedLeaderRowClasses.Add(TObjectKey<UClass>(EntityClass), &bAlreadyReported);

	UE_CLOG(!bAlreadyReported, LogCrowdyReplication, Warning,
		TEXT("[CrowdyEntitySubsystem]: '%s' is Owned By Leader and this map draws it as a crowd row, which a new Leader cannot take over: use an actor pool map, or Owned By Player."),
		*EntityClass->GetName());

	Backend->TakeSpawnData(Event.EntityID, Event.InitialState);
	ActorManager->ActivateParked(Event.EntityID, EntityClass);

	UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
		TEXT("[CrowdyEntitySubsystem]: Spawn received: entity %s, class %s, drawn as a crowd row here, so no actor is spawned."),
		*Event.EntityID.ToString(), *EntityClass->GetName());
	return true;
}

bool UCrowdyEntitySubsystem::RefusesLeaderBody(UClass* EntityClass) const
{
	const UCrowdyEntityComponent* Defaults = AActor::GetActorClassDefaultComponent<UCrowdyEntityComponent>(EntityClass);
	return Defaults && Defaults->OwnedBy == ECrowdyOwnedBy::Leader && IsLocalLeader();
}

void UCrowdyEntitySubsystem::FinishRemoteSpawn(const FCrowdyEntitySpawnEvent& Event, UClass* EntityClass)
{
	if (RefusesLeaderBody(EntityClass))
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
			TEXT("[CrowdyEntitySubsystem]: Spawn event for %s ignored: this client leads and did not spawn it."),
			*Event.EntityID.ToString());
		return;
	}

	if (HandSpawnToCrowdRows(Event, EntityClass))
		return;

	// A non-actor stand-in may still hold this id (see HandleRemoteSpawn). It lets go here, immediately before the
	// actor exists, rather than when the event arrived: the entity is never left answering to nothing while a
	// class streams in, and the actor's own registration is not refused as a collision with the stand-in.
	ReleaseRemoteStandIn(Event.EntityID);

	// Same class as the owning client identity is injected before BeginPlay,
	// so the component registers as RemoteProxy instead of minting an ID.
	AActor* Actor = GetWorld()->SpawnActorDeferred<AActor>(EntityClass, Event.SpawnTransform, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!IsValid(Actor)) return;

	UCrowdyEntityComponent* Component = Actor->FindComponentByClass<UCrowdyEntityComponent>();
	if (Component)
		Component->InitIdentity(Event.EntityID, Event.WriterID, Event.OwnerUserID, ECrowdyRole::RemoteProxy, Event.ClassID);

	Actor->FinishSpawning(Event.SpawnTransform);

	if (!Component)
		Component = AddStaticEntityComponent(Actor, Event.EntityID, Event.WriterID, Event.OwnerUserID, ECrowdyRole::RemoteProxy, Event.ClassID);

	if (Component)
	{
		Component->EnablePresence();
		Component->DeliverSpawnData(Event.InitialState, false);
	}

	UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
		TEXT("[CrowdyEntitySubsystem]: Spawn received: entity %s, class %s, location %s."),
		*Event.EntityID.ToString(), *EntityClass->GetName(), *Event.SpawnTransform.GetLocation().ToString());
}

bool UCrowdyEntitySubsystem::WasRecentlyDestroyed(const FGuid& NetID) const
{
	return WasDestroyedWithin(NetID, RecentlyDestroyedSeconds);
}

bool UCrowdyEntitySubsystem::WasDestroyedWithin(const FGuid& NetID, const double Seconds) const
{
	const double* DestroyedAt = RecentlyDestroyed.Find(NetID);
	return DestroyedAt && FPlatformTime::Seconds() < *DestroyedAt + Seconds;
}

void UCrowdyEntitySubsystem::RememberDestroyed(const FGuid& NetID)
{
	// A sweep at most once per short window keeps the map small without scanning it on every event.
	const double Now = FPlatformTime::Seconds();
	if (Now >= NextRecentlyDestroyedPrune)
	{
		for (auto It = RecentlyDestroyed.CreateIterator(); It; ++It)
		{
			if (It.Value() + DestroyedSpawnRefusedSeconds <= Now)
				It.RemoveCurrent();
		}
		NextRecentlyDestroyedPrune = Now + RecentlyDestroyedSeconds;
	}
	RecentlyDestroyed.Add(NetID, Now);
}

void UCrowdyEntitySubsystem::HandleRemoteDestroy(const FCrowdyEntityDestroyEvent& Event)
{
	// A Leader-written singleton such as a replicated subsystem has a public id (its class path) and cannot be
	// destroyed; a crowd row's stand-in is not an actor either, but it is a remote copy and is released as usual.
	const FCrowdyEntityRecord* Existing = Records.Find(Event.EntityID);
	if (Existing && Existing->Role == ECrowdyRole::WorldOwned && Existing->GetParticipant() && !Existing->GetActor())
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
			TEXT("[CrowdyEntitySubsystem]: Destroy event for %s ignored: it names a replicated subsystem, which is not an actor."),
			*Event.EntityID.ToString());
		return;
	}

	// The Leader's own destroy has already removed the record, so this one came from a client that does not write it.
	if (Existing && Existing->bLeaderOwned && Existing->Role == ECrowdyRole::Owner)
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
			TEXT("[CrowdyEntitySubsystem]: Destroy event for %s ignored: this client leads and did not destroy it."),
			*Event.EntityID.ToString());
		return;
	}

	// Remembered even for an id this client never knew: a repeat of its spawn still in flight must not build it here.
	RememberDestroyed(Event.EntityID);

	// A crowd row has no record here, so its backend is told directly.
	if (ActorManager.IsValid())
		ActorManager->HandleRemoteDestroyEvent(Event.EntityID);

	// Destroyed before its class finished loading: the actor never existed
	// here, so cancel the load and drop the pending spawn.
	if (FPendingRemoteSpawn* Pending = PendingRemoteSpawns.Find(Event.EntityID))
	{
		if (Pending->LoadHandle.IsValid())
			Pending->LoadHandle->CancelHandle();
		PendingRemoteSpawns.Remove(Event.EntityID);
		return;
	}

	const FCrowdyEntityRecord* Record = Records.Find(Event.EntityID);
	if (!Record)
	{
		UE_CLOG(CrowdyReplicationTrace::Entity(), LogCrowdyReplication, Log,
			TEXT("[CrowdyEntitySubsystem]: Entity %s already destroyed on remote destroy."),
			*Event.EntityID.ToString());
		return;
	}

	AActor* Actor = Record->GetActor();

	float Delay = 0.f;
	if (IsValid(Actor))
	{
		if (UCrowdyEntityComponent* Component = Actor->FindComponentByClass<UCrowdyEntityComponent>())
		{
			Component->OnCrowdyDestroyed.Broadcast(false);
			Delay = Component->DestroyDelay;
		}
	}

	UnregisterEntity(Event.EntityID);
	DestroyAfterDelay(Actor, Delay);
}

//Internal

UCrowdyEntityComponent* UCrowdyEntitySubsystem::AddStaticEntityComponent(AActor* Actor, const FGuid& EntityID,
	const FGuid& EntityWriterID, const int64 EntityOwnerUserID, const ECrowdyRole Role, const uint32 ClassID) const
{
	UCrowdyEntityComponent* Component = NewObject<UCrowdyEntityComponent>(Actor, TEXT("CrowdyEntityComponent"));
	if (!IsValid(Component)) return nullptr;

	Component->ReplicateMovement = ECrowdyReplicateMovement::Off;
	Component->InitIdentity(EntityID, EntityWriterID, EntityOwnerUserID, Role, ClassID);
	Component->RegisterComponent();

	return Component;
}

void UCrowdyEntitySubsystem::DestroyAfterDelay(AActor* Actor, const float Delay) const
{
	if (!IsValid(Actor)) return;

	if (Delay > 0.f)
	{
		FTimerHandle Handle;
		GetWorld()->GetTimerManager().SetTimer(Handle, [WeakActor = TWeakObjectPtr<AActor>(Actor)]()
		{
			if (AActor* Target = WeakActor.Get()) Target->Destroy();
		}, Delay, false);
	}
	else
	{
		Actor->Destroy();
	}
}
