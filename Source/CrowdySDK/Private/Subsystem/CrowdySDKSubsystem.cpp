// Fill out your copyright notice in the Description page of Project Settings.


#include "Subsystem/CrowdySDKSubsystem.h"
#include "CrowdySDKLog.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Utils/HelperFunctions.h"
#include "Core/Audio/VoiceChat/VoiceChatSubsystem.h"
#include "Core/UDP/Interfaces/ICrowdyMessage.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Internal/FCrowdyServiceRegistry.h"
#include "Messages/FPingTestMessage.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Messages/Actor/CrowdyUpdateExtras.h"
#include "Messages/Actor/FActorHeartbeatRequestMessage.h"
#include "Messages/Actor/FActorUpdateRequestMessage.h"
#include "Messages/GameObjects/FGameEventRequest.h"
#include "Messages/GameObjects/FSingleActorMessage.h"
#include "Serialization/FCrowdyMessageParser.h"
#include "Subsystem/CrowdyGameSession.h"
#include "Subsystem/CrowdyWorkerThreadsSubsystem.h"
#include "Network/UDP/CrowdyConnectionMonitor.h"
#include "Network/UDP/CrowdyUDPSubsystem.h"
#include "Network/UDP/FCrowdyUDPEndpoint.h"
#include "CrowdyCppClient.h"
#include "CrowdyCppReplication.h"
#include "Network/CrowdyCpp/CrowdyCppClientSubsystem.h"
#include "Network/CrowdyCpp/CrowdyCppReplicationSubsystem.h"
#include "Subsystem/CrowdyAutoRegistry.h"
#include "Subsystem/CrowdyPersistenceSubsystem.h"
#include "Data/CrowdyMapProfile.h"
#include "Replication/Subsystems/CrowdyActorManager.h"
#include "Utils/CrowdySDKDeveloperSettings.h"
#include "Utils/UActorUpdatePayloadRegistry.h"
#include "Utils/UEventPayloadRegistry.h"
#include "StructUtils/InstancedStruct.h"
#include "Subsystem/CrowdyActorOwners.h"
#include "Subsystem/CrowdyAvatars.h"
#include "Subsystem/CrowdyTeams.h"
#include "Subsystem/CrowdyChannels.h"
#include "Subsystem/CrowdyStudioAgent.h"
#include "Subsystem/CrowdyProximityChat.h"
#include "Subsystem/CrowdySafety.h"
#include "Core/CrowdySDKBridgeSubsystem.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "Replication/Subsystems/CrowdyStateReplicator.h"
#include "Sound/AudioBus.h"

#include <atomic>

static TAutoConsoleVariable<float> CVarCrowdyIdleQuietSeconds(
	TEXT("crowdy.net.idlequietseconds"), 30.f,
	TEXT("Seconds without keyboard, mouse, touch or gamepad input before the client stops its ping and keyframe heartbeat, so the server can release an idle session; 0 keeps them going."));

void UCrowdySDKSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Collection.InitializeDependency<UCrowdyAutoRegistry>();
	
	Super::Initialize(Collection);
	
	// Dependencies first
	GameSession            = Collection.InitializeDependency<UCrowdyGameSession>();
	WorkerThreadsSubsystem = Collection.InitializeDependency<UCrowdyWorkerThreadsSubsystem>();
	UdpSubsystem           = Collection.InitializeDependency<UCrowdyUDPSubsystem>();
	PersistenceSubsystem   = Collection.InitializeDependency<UCrowdyPersistenceSubsystem>();
	Collection.InitializeDependency<UCrowdyAvatars>();
	Collection.InitializeDependency<UCrowdyTeams>();
	Collection.InitializeDependency<UCrowdyChannels>();
	UCrowdyAuthentication* CrowdyAuth = Collection.InitializeDependency<UCrowdyAuthentication>();
	UCrowdyCppReplicationSubsystem* ReplicationRouting =
		Collection.InitializeDependency<UCrowdyCppReplicationSubsystem>();

	
	// Pure allocations (no world required)
	ServiceRegistry = new FCrowdyServiceRegistry();
	Parser          = new FCrowdyMessageParser(ServiceRegistry, UdpSubsystem, GameSession, [this]{ HandleTokenExpired(); });

	if (UCrowdySDKBridgeSubsystem* BridgeSub = GetGameInstance()->GetSubsystem<UCrowdySDKBridgeSubsystem>())
	{
		BridgeSub->ServiceRegistry = ServiceRegistry;
		// Started before this subsystem it found no registry; started after, it finds one and this does nothing.
		if (UCrowdyProximityChat* ProximityChat = GetGameInstance()->GetSubsystem<UCrowdyProximityChat>())
		{
			ProximityChat->EnsureSubscription();
		}
		BridgeSub->DispatchActorUpdateFn = [this](int64 X, int64 Y, int64 Z, ECrowdyDecayRate D, ECrowdyReplicationDistance R, const FString& ID, const FInstancedStruct& State, FCrowdyClassID ClassID, bool bAsync, TConstArrayView<uint8> Extras)
		{
			DispatchActorUpdate(X, Y, Z, D, R, ID, State, ClassID, bAsync, Extras);
		};
		BridgeSub->DispatchActorHeartbeatFn = [this](int64 X, int64 Y, int64 Z, const FString& ID)
		{
			DispatchActorHeartbeat(X, Y, Z, ID);
		};
		BridgeSub->DispatchGameEventFn = [this](int64 X, int64 Y, int64 Z, ECrowdyDecayRate D, ECrowdyReplicationDistance R, const FGuid& ID, FInstancedStruct Payload, ECrowdyTarget Target, const FGuid& TargetID, bool bAsync)
		{
			DispatchGameEvent_Internal(X, Y, Z, D, R, ID, MoveTemp(Payload), Target, TargetID, bAsync);
		};
		BridgeSub->DispatchGameEventViewFn = [this](int64 X, int64 Y, int64 Z, ECrowdyDecayRate D, ECrowdyReplicationDistance R, const FGuid& ID, const UScriptStruct* PayloadStruct, const void* PayloadMemory, ECrowdyTarget Target, const FGuid& TargetID)
		{
			DispatchGameEventView_Internal(X, Y, Z, D, R, ID, PayloadStruct, PayloadMemory, Target, TargetID);
		};
		BridgeSub->DispatchSingleActorMessageFn = [this](int64 X, int64 Y, int64 Z, const FCrowdyActorId& TargetActorID, FInstancedStruct Payload, bool bAsync)
		{
			DispatchSingleActorMessage_Internal(X, Y, Z, TargetActorID, MoveTemp(Payload), bAsync);
		};
		BridgeSub->PublishReliableRpcFn = [this](const FString& ChannelName, const TArray<uint8>& Payload)
		{
			if (UCrowdyChannels* Channels = GetGameInstance()->GetSubsystem<UCrowdyChannels>())
				Channels->PublishReliableRpc(ChannelName, Payload);
		};
		BridgeSub->SendMessageFn = [this](const ICrowdyMessage& Msg)
		{
			SendMessage(Msg);
		};
		BridgeSub->BroadcastHUDReadyFn = [this]()
		{
			OnCrowdyHUDReady.Broadcast();
		};
		BridgeSub->ReloadConfigFn = [this]()
		{
			// Live re-apply of the developer settings so an editor Config Sync reaches a running session.
			// Endpoints need no work here: the shared API client re-reads them from these settings on every
			// call and rebuilds itself when they differ. The AppID feeds subsequent ops. The live connection
			// and the current login keep the session they were established with, protocol choice included.
			const UCrowdySDKDeveloperSettings* Settings = GetDefault<UCrowdySDKDeveloperSettings>();
			if (Settings && IsValid(GameSession))
			{
				GameSession->SetAppID(Settings->AppID);
			}
			UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log, TEXT("Reloaded developer settings into the live session."));
		};
	}

	const UWorld* World = GetWorld();
	if (!World || World->GetGameInstance() != GetGameInstance())
	{
		UE_LOG(LogCrowdySDK, Fatal, TEXT("UWorld is invalid while initializing."));
		return;
	}
		

	// Voice chat is per map: follow each new world of this game instance, starting with the current one.
	PostWorldInitHandle = FWorldDelegates::OnPostWorldInitialization.AddUObject(
		this, &UCrowdySDKSubsystem::HandlePostWorldInitialization);
	if (UVoiceChatSubsystem* VoiceChat = World->GetSubsystem<UVoiceChatSubsystem>())
	{
		BindVoiceChat(VoiceChat);
	}

	// Create anything that may depend on world/online/sockets
	PersistenceSubsystem->InitialSetup(GetGameInstance()->GetSubsystem<UCrowdySDKBridgeSubsystem>(), GameSession);
	
	auto LogNull = [](const TCHAR* Name)
	{
		UE_LOG(LogCrowdySDK, Error, TEXT("%s is null or invalid"), Name);
	};

	bool bFailed = false;
	bFailed |= !ServiceRegistry && (LogNull(TEXT("ServiceRegistry")), true);
	bFailed |= !Parser && (LogNull(TEXT("Parser")), true);
	bFailed |= !IsValid(WorkerThreadsSubsystem) && (LogNull(TEXT("WorkerThreadsSubsystem")), true);
	bFailed |= !IsValid(UdpSubsystem) && (LogNull(TEXT("UdpSubsystem")), true);
	bFailed |= !IsValid(GameSession) && (LogNull(TEXT("GameSession")), true);

	if (bFailed) return;

	WorkerThreadsSubsystem->InitializeWorkerThreadPool();

	// Inbound messages are decoded by this parser and handed to this registry. Nothing arrives until a connection
	// is installed.
	if (IsValid(ReplicationRouting))
	{
		ReplicationRouting->SetReceiveTarget(Parser, ServiceRegistry, UdpSubsystem);
		ReplicationRouting->OnConnectFailed.AddUObject(this, &UCrowdySDKSubsystem::HandleConnectFailed);
	}

	// Subscribed up front rather than when the connection comes up, so the first ping response is measured too.
	EnsurePingResponseSubscription();
	bIsRegistered = true;

	UdpSubsystem->OnUDPConnectionSuccessful.AddDynamic(this, &UCrowdySDKSubsystem::OnUDPConnectionSuccessful);
	UdpSubsystem->OnUDPTimeout.AddDynamic(this, &UCrowdySDKSubsystem::OnUDPTimeout);
	UdpSubsystem->OnUDPInactive.AddDynamic(this, &UCrowdySDKSubsystem::OnUDPInactive);

	if (!TryLoadConfiguration())
		UE_LOG(LogCrowdySDK, Error, TEXT("Failed to load configuration from Developer Settings."));

	UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log, TEXT("CrowdySDK Subsystem Initialized (PostWorldInit)"));

	// Avatars, teams and channels issue their own calls on the shared API client and need nothing injected.
	// Inbound channel notifications (type 18) flow through the service registry directly to UCrowdyChannels.
	CrowdyAuth->InjectDependencies(GameSession);
	BindAuthentication(CrowdyAuth);

	IdleWatchHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UCrowdySDKSubsystem::UpdateLocalPlayerIdle), 1.0f);
}

bool UCrowdySDKSubsystem::UpdateLocalPlayerIdle(float DeltaTime)
{
	const float QuietSeconds = CVarCrowdyIdleQuietSeconds.GetValueOnGameThread();
	const bool bWasIdle = bLocalPlayerIdle;
	bLocalPlayerIdle = QuietSeconds > 0.f && FSlateApplication::IsInitialized()
		&& FPlatformTime::Seconds() - FMath::Max(FSlateApplication::Get().GetLastUserInteractionTime(), LastConnectedSeconds) >= QuietSeconds;
	if (bLocalPlayerIdle && !bWasIdle && UdpSubsystem)
	{
		UdpSubsystem->UpdatePingTime(0);
	}

	UWorld* World = GetWorld();
	UCrowdyStateReplicator* Replicator = World ? World->GetSubsystem<UCrowdyStateReplicator>() : nullptr;
	if (Replicator)
	{
		Replicator->SetLocalPlayerIdle(bLocalPlayerIdle);
	}
	return true;
}

void UCrowdySDKSubsystem::BindAuthentication(UCrowdyAuthentication* Auth)
{
	Auth->OnLogin.AddDynamic(this, &UCrowdySDKSubsystem::HandleAuthLogin);
	Auth->OnLoginFailed.AddDynamic(this, &UCrowdySDKSubsystem::HandleAuthLoginFailed);
	Auth->OnRegister.AddDynamic(this, &UCrowdySDKSubsystem::HandleAuthRegister);
	Auth->OnRegisterFailed.AddDynamic(this, &UCrowdySDKSubsystem::HandleAuthRegisterFailed);
	Auth->OnSessionRestored.AddDynamic(this, &UCrowdySDKSubsystem::HandleAuthSessionRestored);
	Auth->OnSessionRestoreFailed.AddDynamic(this, &UCrowdySDKSubsystem::HandleAuthSessionRestoreFailed);
	Auth->OnAppTokenRefreshed.AddDynamic(this, &UCrowdySDKSubsystem::HandleAppTokenRefreshed);
	Auth->OnServerSessionEnded.AddWeakLambda(this, [this]() { Logout(); });
}

void UCrowdySDKSubsystem::Deinitialize()
{
	FTSTicker::GetCoreTicker().RemoveTicker(IdleWatchHandle);
	FTSTicker::GetCoreTicker().RemoveTicker(ReconnectHandle);
	ReconnectHandle.Reset();

	FWorldDelegates::OnPostWorldInitialization.Remove(PostWorldInitHandle);
	BindVoiceChat(nullptr);

	if (UCrowdySDKBridgeSubsystem* B = GetGameInstance()->GetSubsystem<UCrowdySDKBridgeSubsystem>())
	{
		B->ServiceRegistry       = nullptr;
		B->DispatchActorUpdateFn  = nullptr;
		B->DispatchActorHeartbeatFn = nullptr;
		B->DispatchGameEventFn    = nullptr;
		B->DispatchGameEventViewFn = nullptr;
		B->PublishReliableRpcFn   = nullptr;
		B->SendMessageFn          = nullptr;
		B->BroadcastHUDReadyFn    = nullptr;
		B->ReloadConfigFn         = nullptr;
	}

	// Detached before the parser and the registry go, because the routed receive path holds both of them.
	if (const UGameInstance* Instance = GetGameInstance())
	{
		if (UCrowdyCppReplicationSubsystem* ReplicationRouting =
			Instance->GetSubsystem<UCrowdyCppReplicationSubsystem>())
		{
			ReplicationRouting->SetReceiveTarget(nullptr, nullptr, nullptr);
			ReplicationRouting->OnConnectFailed.RemoveAll(this);
		}
	}

	ServiceRegistry = nullptr;
	Parser = nullptr;
	UEventPayloadRegistry::Get()->Reset();
	UEventPayloadRegistry::Get()->Shutdown();
	UActorUpdatePayloadRegistry::Get()->Reset();
	UActorUpdatePayloadRegistry::Get()->Shutdown();
	Super::Deinitialize();
}

void UCrowdySDKSubsystem::Login(const FString Email, const FString Password) const
{
	if (UCrowdyAuthentication* Auth = GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
		Auth->Login(Email, Password, FOnAuthSuccess(), FOnAuthError());
}

void UCrowdySDKSubsystem::Register(const FString Email, const FString Password) const
{
	if (UCrowdyAuthentication* Auth = GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
		Auth->Register(Email, Password, FOnAuthSuccess(), FOnAuthError());
}

void UCrowdySDKSubsystem::CompleteLoginLink(const FString Token) const
{
	if (UCrowdyAuthentication* Auth = GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
		Auth->CompleteLoginLink(Token, FOnAuthSuccess(), FOnAuthError());
}

void UCrowdySDKSubsystem::BeginMagicLinkSignIn(const FString Email) const
{
	if (UCrowdyAuthentication* Auth = GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
		Auth->BeginMagicLinkSignIn(Email, FOnAuthSuccess(), FOnAuthError());
}

void UCrowdySDKSubsystem::BeginSocialSignIn(const FString Provider) const
{
	if (UCrowdyAuthentication* Auth = GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
		Auth->BeginSocialSignIn(Provider, FOnAuthSuccess(), FOnAuthError());
}

void UCrowdySDKSubsystem::RefreshAppToken() const
{
	if (UCrowdyAuthentication* Auth = GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
		Auth->RefreshAppToken();
}

void UCrowdySDKSubsystem::CancelSignIn() const
{
	if (UCrowdyAuthentication* Auth = GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
		Auth->CancelSignIn();
}

#if WITH_DEV_AUTOMATION_TESTS
void UCrowdySDKSubsystem::SetStudioAgentForTest(UCrowdyStudioAgent* Agent)
{
	StudioAgentForTest = Agent;
}
#endif

void UCrowdySDKSubsystem::Logout() const
{
	// The server session ends only once this player's actor records are deleted, since its end revokes the app token
	// the deletes are sent under. Its token is captured here because it is cleared below.
	UCrowdyAuthentication* Auth = ResolveAuthentication();
	TFunction<void()> EndServerSession = [WeakAuth = TWeakObjectPtr<UCrowdyAuthentication>(Auth), SessionToken = GameSession->GetSessionToken()]()
	{
		if (UCrowdyAuthentication* Authentication = WeakAuth.Get())
		{
			Authentication->EndServerSession(SessionToken);
		}
	};
	if (UCrowdyActorOwners* ActorOwners = ResolveActorOwners())
	{
		ActorOwners->HandleSignedOut(MoveTemp(EndServerSession));
	}
	else
	{
		EndServerSession();
	}

	// Forget the durable credential: cancel the refresh timer and delete the persisted SESSION token so the next launch
	// does not restore the user.
	if (Auth)
	{
		Auth->ClearSavedSession();
	}

	GameSession->EndSignIn();
	GameSession->ClearCurrentSessionData();
	GameSession->SetAppPaused(false, FString());

	// Cleared here at once: the Leader subsystem hears of the sign-out only from the broadcast at the end.
	GameSession->SetHostID(FGuid());

	// Scrub the bearers the shared API client still holds. It reinstalls them from here on every resolve, so a call
	// issued after this point would otherwise still go out as the account that just signed out.
	if (UCrowdyCppClientSubsystem* ClientHost = GetGameInstance()->GetSubsystem<UCrowdyCppClientSubsystem>())
	{
		ClientHost->SetManagementToken(FString());
		ClientHost->SetGameToken(FString());
	}

	// Close the routed connection for the same reason. It signs with the token it was given when it opened rather
	// than reading the session, so clearing the session above does not reach it and it would go on sending validly
	// signed traffic as the account that just left.
	StopReconnecting();
	if (UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>())
	{
		Replication->CloseConnection();
		Replication->ForgetSpeakers();
	}

	// The cached teams belong to the account that just left.
	if (UCrowdyTeams* Teams = GetGameInstance()->GetSubsystem<UCrowdyTeams>())
	{
		Teams->ClearMyTeamsCache();
	}

	UCrowdyStudioAgent* StudioAgent = GetGameInstance() ? GetGameInstance()->GetSubsystem<UCrowdyStudioAgent>() : nullptr;
#if WITH_DEV_AUTOMATION_TESTS
	StudioAgent = StudioAgent ? StudioAgent : StudioAgentForTest.Get();
#endif
	if (StudioAgent)
	{
		StudioAgent->HandleSignedOut();
	}

	OnLogout.Broadcast(true);
}

void UCrowdySDKSubsystem::SetGameSessionInfo(const FGameSessionInfo GameSessionInfo)
{
	// The same player installed again, as a menu does each time it opens, is the sign-in already running.
	const bool bSameSignIn = GameSession->IsSignedIn() && GameSession->GetUserID() == GameSessionInfo.UserID
		&& GameSession->GetGameToken().Equals(GameSessionInfo.GameToken, ESearchCase::CaseSensitive);
	const bool bSignsIn = !GameSessionInfo.GameToken.IsEmpty() && !bSameSignIn;

	// A live sign-in's records are deleted under its own token, so before the tokens below replace it.
	UCrowdyAuthentication* Auth = bSignsIn ? ResolveAuthentication() : nullptr;
	if (Auth)
	{
		Auth->EndPreviousSignIn();
	}

	GameSession->SetUserID(GameSessionInfo.UserID);
	LeaveChannelVoiceOfAnotherUser();

	// Management plane: the identity SESSION token.
	GameSession->SetSessionToken(GameSessionInfo.SessionToken);
	GameSession->SetSessionGameTokenID(GameSessionInfo.SessionGameTokenID);

	// Gameplay plane: the app-scoped token (Game API / UDP). Kept distinct from the
	// session token so a management credential never authorizes gameplay.
	GameSession->SetGameToken(GameSessionInfo.GameToken);
	GameSession->SetGameTokenID(GameSessionInfo.GameTokenID);

	// Hand both bearers to the shared API client, which reinstalls them from here on every resolve.
	if (UCrowdyCppClientSubsystem* ClientHost = GetGameInstance()->GetSubsystem<UCrowdyCppClientSubsystem>())
	{
		ClientHost->SetManagementToken(GameSessionInfo.SessionToken);
		ClientHost->SetGameToken(GameSessionInfo.GameToken);
	}

	if (!bSignsIn)
	{
		return;
	}

	// An actor record names a user, so with none the connection opens with the player's id unrecorded.
	UE_CLOG(GameSessionInfo.UserID <= 0 && !bWarnedUnrecordedSignIn, LogCrowdySDK, Warning,
		TEXT("Set Game Session Info carries no user id, so this player's actor id is not recorded and other players cannot resolve it to them."));
	bWarnedUnrecordedSignIn |= GameSessionInfo.UserID <= 0;

	// What a sign-in through Crowdy Authentication completes with: a fresh actor id, recorded before the connection opens.
	GameSession->BeginSignIn();
	ConnectOnceRecorded();
}

#if WITH_DEV_AUTOMATION_TESTS
void UCrowdySDKSubsystem::SetSignInCollaboratorsForTest(UCrowdyAuthentication* Auth, UCrowdyActorOwners* ActorOwners, UCrowdyUDPSubsystem* Udp)
{
	AuthForTest = Auth;
	ActorOwnersForTest = ActorOwners;
	UdpSubsystem = Udp;
}
#endif

UCrowdyAuthentication* UCrowdySDKSubsystem::ResolveAuthentication() const
{
#if WITH_DEV_AUTOMATION_TESTS
	if (UCrowdyAuthentication* Override = AuthForTest.Get())
	{
		return Override;
	}
#endif
	const UGameInstance* GameInstance = GetGameInstance();
	return GameInstance ? GameInstance->GetSubsystem<UCrowdyAuthentication>() : nullptr;
}

UCrowdyActorOwners* UCrowdySDKSubsystem::ResolveActorOwners() const
{
#if WITH_DEV_AUTOMATION_TESTS
	if (UCrowdyActorOwners* Override = ActorOwnersForTest.Get())
	{
		return Override;
	}
#endif
	const UGameInstance* GameInstance = GetGameInstance();
	return GameInstance ? GameInstance->GetSubsystem<UCrowdyActorOwners>() : nullptr;
}

bool UCrowdySDKSubsystem::CanOpenConnection() const
{
	const UCrowdyActorOwners* ActorOwners = ResolveActorOwners();
	return GameSession->IsSignedIn() && (!ActorOwners || ActorOwners->HasSettledSignIn());
}

void UCrowdySDKSubsystem::StopReconnecting() const
{
	const UGameInstance* GameInstance = GetGameInstance();
	if (UCrowdyConnectionMonitor* Monitor = GameInstance ? GameInstance->GetSubsystem<UCrowdyConnectionMonitor>() : nullptr)
	{
		Monitor->StopReconnecting();
	}
}

void UCrowdySDKSubsystem::RequestUDPAccess() const
{
	// The realtime servers refuse sends under an id another player's record holds, so a sign-in opens the connection
	// itself once its record has answered, and nothing opens one with no player signed in.
	if (IsValid(GameSession) && !CanOpenConnection())
	{
		UE_CLOG(!GameSession->IsSignedIn(), LogCrowdySDK, Warning, TEXT("Request UDP Access ignored: no player is signed in."));
		UE_CLOG(GameSession->IsSignedIn() && CrowdySDKTrace::Sdk(), LogCrowdySDK, Log,
			TEXT("Request UDP Access deferred: the sign-in opens the connection once its actor record answers."));
		return;
	}
	OpenUDPAccess();
}

void UCrowdySDKSubsystem::OpenUDPAccess() const
{
	UdpSubsystem->SetConnectionState(EUDPConnectionState::Connecting);

	// The connection is Connecting from here on, so every exit below has to answer through FailUDPAccess. A path
	// that simply returns leaves the state stuck at Connecting, which reads as a live connection while nothing is
	// listening, and the reconnect monitor keeps retrying into it.
	if (!IsValid(GameSession))
	{
		FailUDPAccess(TEXT("there is no game session"));
		return;
	}

	// The connection assigns its own server from inside itself, on its own thread, so this hands the work over
	// rather than querying an endpoint here.
	const_cast<UCrowdySDKSubsystem*>(this)->OpenRoutedConnection();
}

void UCrowdySDKSubsystem::OpenRoutedConnection()
{
	UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>()
		: nullptr;
	if (!Replication)
	{
		FailUDPAccess(TEXT("there is no replication routing subsystem on this game instance"));
		return;
	}

	const UCrowdySDKDeveloperSettings* Settings = GetDefault<UCrowdySDKDeveloperSettings>();
	if (!Settings)
	{
		FailUDPAccess(TEXT("the developer settings could not be read"));
		return;
	}

	FCrowdyCppConnectionRequest Request;
	Request.AppId = GameSession->GetAppID();
	Request.Token = GameSession->GetGameToken();
	Request.GameTokenId = GameSession->GetGameTokenID();
	Request.TokenExpiresAtIso8601 = GameSession->GetAppTokenExpiresAt();
	Request.GameApiUrl = Settings->GetGameApiHttpUrl();
	Request.DiscoveryUrl = Settings->GetDiscoveryUrl();
	Request.SilenceTimeoutSeconds = Settings->UDPTimeoutSeconds > 0.f ? Settings->UDPTimeoutSeconds : 15.f;

	// Only when IPv6 was chosen deliberately. The connection commits to one address family and does not fall back
	// to the other, so treating Auto as a preference would turn a reachability problem into a connection that never
	// comes up.
	Request.bPreferIpv6 = Settings->UDPProtocol == ECrowdyUDPProtocol::IPv6;

	TWeakObjectPtr<UCrowdySDKSubsystem> WeakThis(this);
	Request.RequestTokenRefresh = [WeakThis]()
	{
		if (const UCrowdySDKSubsystem* Self = WeakThis.Get())
		{
			if (UCrowdyAuthentication* Auth = Self->GetGameInstance()->GetSubsystem<UCrowdyAuthentication>())
			{
				Auth->RefreshAppToken();
			}
		}
	};

	// Routed through the ordinary endpoint answer rather than a second notification path, so a player is told the
	// app is full by exactly the code that tells them everything else about the connection request.
	Request.ReportAppFull = [WeakThis]()
	{
		if (UCrowdySDKSubsystem* Self = WeakThis.Get())
		{
			FCrowdyUDPEndpoint Full;
			Full.bGateKeep = true;
			Self->HandleUDPAddressNotify(Full);
		}
	};

	Request.ReportTokenRejected = [WeakThis]()
	{
		UCrowdySDKSubsystem* Self = WeakThis.Get();
		const UGameInstance* Instance = Self ? Self->GetGameInstance() : nullptr;
		if (UCrowdyAuthentication* Auth = Instance ? Instance->GetSubsystem<UCrowdyAuthentication>() : nullptr)
		{
			Auth->RecoverRejectedAppToken();
		}
	};

	// The state is already Connecting, set by the request this came from. What follows is asynchronous, so the
	// outcome arrives as a connection state change rather than from here.
	if (!Replication->OpenConnection(Request))
	{
		FailUDPAccess(TEXT("the replication connection could not be opened with the current app token"));
	}
}

void UCrowdySDKSubsystem::RequestVersionInfo() const
{
	UCrowdyCppClientSubsystem* ClientHost = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UCrowdyCppClientSubsystem>()
		: nullptr;
	if (!ClientHost)
	{
		FailVersionInfo(TEXT("there is no API client host on this game instance"));
		return;
	}

	// The version query is public and has to answer before sign-in, which is exactly when a client discovers it is
	// too old to sign in at all. Installing whatever the live session currently holds covers both cases: before
	// sign-in that is empty, which sends no Authorization header, and afterwards it is never a stale bearer from an
	// account that has already left.
	ClientHost->SetGameToken(IsValid(GameSession) ? GameSession->GetGameToken() : FString());

	FCrowdyCppClient* Client = ClientHost->GetClient(GetDefault<UCrowdySDKDeveloperSettings>()->MakeClientConfig());
	if (!Client)
	{
		FailVersionInfo(TEXT("the API client could not be constructed"));
		return;
	}

	TWeakObjectPtr<const UCrowdySDKSubsystem> WeakThis(this);

	// The version query answers about a different deployment under each bearer, so the game plane is named rather
	// than left to be guessed.
	Client->RunOp(ECrowdyCppApiDomain::ServerStatus, TEXT("VersionInfo"), MakeShared<FJsonObject>(),
		[WeakThis](FCrowdyCppJsonResult Result)
		{
			const UCrowdySDKSubsystem* Self = WeakThis.Get();
			if (!IsValid(Self))
			{
				return;
			}

			const TSharedPtr<FJsonObject>* VersionInfo = nullptr;
			if (!Result.bTransportOk || !Result.Data.IsValid()
				|| !Result.Data->TryGetObjectField(TEXT("versionInfo"), VersionInfo)
				|| !VersionInfo->IsValid())
			{
				Self->FailVersionInfo(Result.bTransportOk
					? FString(TEXT("the answer carried no version information"))
					: Result.ErrorMessage);
				return;
			}

			// A version component the server omits stays zero, which is what an absent version has always meant here.
			auto ReadVersion = [&VersionInfo](const TCHAR* FieldName, FGameVersion& OutVersion)
			{
				const TSharedPtr<FJsonObject>* VersionObject = nullptr;
				if (!(*VersionInfo)->TryGetObjectField(FieldName, VersionObject) || !VersionObject->IsValid())
				{
					return;
				}
				(*VersionObject)->TryGetNumberField(TEXT("major"), OutVersion.MajorVersion);
				(*VersionObject)->TryGetNumberField(TEXT("minor"), OutVersion.MinorVersion);
				(*VersionObject)->TryGetNumberField(TEXT("patch"), OutVersion.PatchVersion);
				(*VersionObject)->TryGetNumberField(TEXT("build"), OutVersion.BuildNumber);
			};

			FGameVersion ServerVersion;
			FGameVersion MinimumClientVersion;
			ReadVersion(TEXT("serverVersion"), ServerVersion);
			ReadVersion(TEXT("minimumClientVersion"), MinimumClientVersion);

			UE::Tasks::Launch(UE_SOURCE_LOCATION, [WeakThis, ServerVersion, MinimumClientVersion]()
			{
				if (const UCrowdySDKSubsystem* Target = WeakThis.Get())
				{
					Target->OnVersionInfo.Broadcast(ServerVersion, MinimumClientVersion);
				}
			}, LowLevelTasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
		}, ECrowdyCppTokenPlane::Game);
}

void UCrowdySDKSubsystem::SetDiscoveryUrl(const FString InUrl) const
{
	// Writing the setting is the mechanism: the shared API client re-reads both URLs every time it is resolved and
	// rebuilds itself when they differ, so the next call picks this up with nothing else to do. The value is not
	// written back to config, so it lasts for this session only.
	UCrowdySDKDeveloperSettings* Settings = GetMutableDefault<UCrowdySDKDeveloperSettings>();
	if (!Settings)
	{
		return;
	}

	Settings->DiscoveryUrl = InUrl;

	// Only the Custom backend reads this field; Dev and Production resolve to their own built-in hosts. Saying so
	// is the point: otherwise the call looks like it worked and the origin silently stays where it was.
	if (Settings->Environment != ECrowdyEnvironment::Custom)
	{
		UE_LOG(LogCrowdySDK, Warning,
			TEXT("SetDiscoveryUrl: the shared origin is built in for this mode, so the value was stored but will not be used. Switch the backend to Custom for it to take effect."));
	}
}

void UCrowdySDKSubsystem::SetGameApiUrl(const FString InHttpUrl) const
{
	// Writing the setting is the mechanism: the shared API client re-reads both endpoints every time it is
	// resolved and rebuilds itself when they differ, so the next call picks this up with nothing else to do.
	// The value is not written back to config, so it lasts for this session only.
	if (UCrowdySDKDeveloperSettings* Settings = GetMutableDefault<UCrowdySDKDeveloperSettings>())
	{
		Settings->GameApiHttpUrl = InHttpUrl;
	}
}

EUDPConnectionState UCrowdySDKSubsystem::GetUDPConnectionState() const
{
	if (!IsValid(UdpSubsystem))
		return EUDPConnectionState::Disconnected;
	return UdpSubsystem->GetConnectionState();
}

void UCrowdySDKSubsystem::StopNetworkOperations() const
{
	UdpSubsystem->StopUDPOperations();
}

void UCrowdySDKSubsystem::ToggleNetworkMessageProcessing() const
{
	UdpSubsystem->ToggleUDPMessageProcessing();
}

void UCrowdySDKSubsystem::StartVoiceChat()
{
	VoiceSettings.bMicWanted = true;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->StartVoiceChat();
	}
}

void UCrowdySDKSubsystem::StopVoiceChat()
{
	VoiceSettings.bMicWanted = false;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->StopVoiceChat();
	}
}

void UCrowdySDKSubsystem::PlayVoiceChat()
{
	VoiceSettings.bPlaying = true;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->PlayVoiceChat();
	}
}

void UCrowdySDKSubsystem::MuteVoiceChat()
{
	VoiceSettings.bPlaying = false;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->MuteVoiceChat();
	}
}

void UCrowdySDKSubsystem::SetVoiceChatStreamTimeoutThreshold(const float InSeconds)
{
	// Clamped once here, so each map receives a value in range and the warning is not repeated per map.
	const float Seconds = FCrowdyVoiceSettings::ClampStreamTimeout(InSeconds);
	UE_CLOG(Seconds != InSeconds && InSeconds != LastWarnedVoiceTimeoutSeconds, LogCrowdySDK, Warning,
		TEXT("Voice chat stream timeout %.2f s is outside %.1f to %.0f s; using %.2f s."),
		InSeconds, FCrowdyVoiceSettings::MinStreamTimeoutSeconds, FCrowdyVoiceSettings::MaxStreamTimeoutSeconds, Seconds);
	if (Seconds != InSeconds)
	{
		LastWarnedVoiceTimeoutSeconds = InSeconds;
	}

	VoiceSettings.StreamTimeoutSeconds = Seconds;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->SetStreamTimeoutThreshold(Seconds);
	}
}

void UCrowdySDKSubsystem::ToggleOwnerEcho(const bool bEnable)
{
	VoiceSettings.bOwnerEcho = bEnable;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->SetOwnerEcho(bEnable);
	}

	// Reached directly too, so the echo is asked for in a map that has no voice chat.
	if (UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>())
	{
		Replication->SetOwnMediaEcho(bEnable);
	}
}

bool UCrowdySDKSubsystem::SetVoiceSpeakers(const TArray<FString>& SpeakerUuids)
{
	UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>();
	if (!Replication)
	{
		return false;
	}

	FString Error;
	const bool bSet = Replication->SetVoiceSpeakers(SpeakerUuids, Error);
	UE_CLOG(!bSet, LogCrowdySDK, Warning, TEXT("Set Voice Speakers refused the list: %s."), *Error);
	return bSet;
}

void UCrowdySDKSubsystem::HearAllVoiceSpeakers()
{
	if (UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>())
	{
		Replication->HearAllVoiceSpeakers();
	}
}

bool UCrowdySDKSubsystem::SetVideoSpeakers(const TArray<FString>& SpeakerUuids)
{
	UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>();
	if (!Replication)
	{
		return false;
	}

	FString Error;
	const bool bSet = Replication->SetVideoSpeakers(SpeakerUuids, Error);
	UE_CLOG(!bSet, LogCrowdySDK, Warning, TEXT("Set Video Speakers refused the list: %s."), *Error);
	return bSet;
}

void UCrowdySDKSubsystem::SeeAllVideoSpeakers()
{
	if (UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>())
	{
		Replication->SeeAllVideoSpeakers();
	}
}

void UCrowdySDKSubsystem::SetVoiceChatDistance(const int32 Chunks)
{
	const int32 Clamped = FCrowdyVoiceSettings::ClampDistance(Chunks);
	UE_CLOG(Clamped != Chunks, LogCrowdySDK, Warning, TEXT("Voice chat distance %d is outside 0 to %d chunks; using %d."),
		Chunks, FCrowdyVoiceSettings::MaxDistanceChunks, Clamped);

	VoiceSettings.DistanceChunks = Clamped;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->SetDistance(Clamped);
	}
}

void UCrowdySDKSubsystem::ResetVoiceChatDistance()
{
	VoiceSettings.DistanceChunks.Reset();
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->SetDistance(MapVoiceDistance(VoiceChat->GetWorld()));
	}
}

int32 UCrowdySDKSubsystem::GetVoiceChatDistance() const
{
	const UWorld* World = GetWorld();
	const UVoiceChatSubsystem* VoiceChat = World ? World->GetSubsystem<UVoiceChatSubsystem>() : nullptr;
	if (VoiceChat && VoiceChat == BoundVoiceChat.Get())
	{
		return VoiceChat->GetDistance();
	}
	return VoiceSettings.DistanceChunks.Get(MapVoiceDistance(World));
}

void UCrowdySDKSubsystem::SetVoiceSpeakerMuted(const int64 UserId, const bool bMuted)
{
	if (UserId == 0)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Set Voice Speaker Muted needs a user id; 0 is no user. Get Voice Speaker User Id answers 0 until the speaker's user is known."));
		return;
	}
	if (bMuted)
	{
		VoiceSettings.MutedUsers.Add(UserId);
	}
	else
	{
		VoiceSettings.MutedUsers.Remove(UserId);
	}
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetUserMuted(UserId, bMuted);
	}
}

bool UCrowdySDKSubsystem::IsVoiceSpeakerMuted(const int64 UserId) const
{
	return VoiceSettings.MutedUsers.Contains(UserId);
}

void UCrowdySDKSubsystem::SetVoiceSpeakerSpatialMuted(const int64 UserId, const bool bMuted)
{
	if (UserId == 0)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Set Voice Speaker Spatial Muted needs a user id; 0 is no user. Get Voice Speaker User Id answers 0 until the speaker's user is known."));
		return;
	}
	if (bMuted)
	{
		VoiceSettings.SpatialMutedUsers.Add(UserId);
	}
	else
	{
		VoiceSettings.SpatialMutedUsers.Remove(UserId);
	}
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetUserSpatialMuted(UserId, bMuted);
	}
}

bool UCrowdySDKSubsystem::IsVoiceSpeakerSpatialMuted(const int64 UserId) const
{
	return VoiceSettings.SpatialMutedUsers.Contains(UserId);
}

void UCrowdySDKSubsystem::SetVoiceSpeakerVolume(const int64 UserId, const float Volume)
{
	if (UserId == 0)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Set Voice Speaker Volume needs a user id; 0 is no user."));
		return;
	}
	const float Clamped = FMath::IsFinite(Volume) ? FMath::Clamp(Volume, 0.0f, UVoiceChatSubsystem::MaxUserVolume) : 1.0f;
	UE_CLOG(Clamped != Volume, LogCrowdySDK, Warning, TEXT("Voice speaker volume %f is outside 0 to %.0f; using %.2f."),
		Volume, UVoiceChatSubsystem::MaxUserVolume, Clamped);
	if (Clamped == 1.0f)
	{
		VoiceSettings.UserVolumes.Remove(UserId);
	}
	else
	{
		VoiceSettings.UserVolumes.Add(UserId, Clamped);
	}
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetUserVolume(UserId, Clamped);
	}
}

float UCrowdySDKSubsystem::GetVoiceSpeakerVolume(const int64 UserId) const
{
	const float* Volume = VoiceSettings.UserVolumes.Find(UserId);
	return Volume ? *Volume : 1.0f;
}

int64 UCrowdySDKSubsystem::GetVoiceSpeakerUserId(const FString& SpeakerUuid) const
{
	const UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get();
	return VoiceChat ? VoiceChat->GetSpeakerUserId(SpeakerUuid) : 0;
}

void UCrowdySDKSubsystem::StartChannelVoice(const int64 ChannelId, const ECrowdyChannelVoiceMode Mode)
{
	if (ChannelId == 0)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Start Channel Voice needs a channel id; 0 is no channel."));
		return;
	}
	LeaveChannelVoiceOfAnotherUser();
	VoiceSettings.ChannelsUserId = GameSession ? GameSession->GetUserID() : 0;
	VoiceSettings.VoiceChannels.Add(ChannelId, Mode);
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetChannelVoice(ChannelId, true, Mode);
	}
}

void UCrowdySDKSubsystem::StopChannelVoice(const int64 ChannelId)
{
	VoiceSettings.VoiceChannels.Remove(ChannelId);
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetChannelVoice(ChannelId, false);
	}
}

bool UCrowdySDKSubsystem::IsChannelVoiceOn(const int64 ChannelId) const
{
	return VoiceSettings.VoiceChannels.Contains(ChannelId);
}

void UCrowdySDKSubsystem::LeaveChannelVoiceOfAnotherUser()
{
	const int64 UserId = GameSession ? GameSession->GetUserID() : 0;
	if (VoiceSettings.VoiceChannels.IsEmpty() || UserId == VoiceSettings.ChannelsUserId)
	{
		return;
	}
	// Joined before anyone signed in: the account that signs in is the one that asked.
	if (VoiceSettings.ChannelsUserId == 0)
	{
		VoiceSettings.ChannelsUserId = UserId;
		return;
	}

	TArray<int64> Joined;
	VoiceSettings.VoiceChannels.GenerateKeyArray(Joined);
	VoiceSettings.VoiceChannels.Reset();
	UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get();
	if (!VoiceChat)
	{
		return;
	}
	for (const int64 ChannelId : Joined)
	{
		VoiceChat->SetChannelVoice(ChannelId, false);
	}
}

void UCrowdySDKSubsystem::SetChannelVoiceMode(const int64 ChannelId, const ECrowdyChannelVoiceMode Mode)
{
	ECrowdyChannelVoiceMode* Joined = VoiceSettings.VoiceChannels.Find(ChannelId);
	if (!Joined)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Set Channel Voice Mode: channel %lld's voice is not joined; Start Channel Voice joins it in a mode."), ChannelId);
		return;
	}
	*Joined = Mode;
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetChannelVoice(ChannelId, true, Mode);
	}
}

ECrowdyChannelVoiceMode UCrowdySDKSubsystem::GetChannelVoiceMode(const int64 ChannelId) const
{
	const ECrowdyChannelVoiceMode* Joined = VoiceSettings.VoiceChannels.Find(ChannelId);
	return Joined ? *Joined : ECrowdyChannelVoiceMode::Listen;
}

void UCrowdySDKSubsystem::SetSpatialVoiceEnabled(const bool bEnabled)
{
	VoiceSettings.bSpatialVoice = bEnabled;
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetSpatialVoiceEnabled(bEnabled);
	}
}

bool UCrowdySDKSubsystem::IsSpatialVoiceEnabled() const
{
	return VoiceSettings.bSpatialVoice;
}

void UCrowdySDKSubsystem::SetVoiceChannelMuted(const int64 ChannelId, const bool bMuted)
{
	if (ChannelId == 0)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Set Voice Channel Muted needs a channel id; 0 is no channel."));
		return;
	}
	if (bMuted)
	{
		VoiceSettings.MutedChannels.Add(ChannelId);
	}
	else
	{
		VoiceSettings.MutedChannels.Remove(ChannelId);
	}
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetChannelMuted(ChannelId, bMuted);
	}
}

bool UCrowdySDKSubsystem::IsVoiceChannelMuted(const int64 ChannelId) const
{
	return VoiceSettings.MutedChannels.Contains(ChannelId);
}

void UCrowdySDKSubsystem::SetVoiceChannelVolume(const int64 ChannelId, const float Volume)
{
	if (ChannelId == 0)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Set Voice Channel Volume needs a channel id; 0 is no channel."));
		return;
	}
	const float Clamped = FMath::IsFinite(Volume) ? FMath::Clamp(Volume, 0.0f, UVoiceChatSubsystem::MaxUserVolume) : 1.0f;
	UE_CLOG(Clamped != Volume, LogCrowdySDK, Warning, TEXT("Voice channel volume %f is outside 0 to %.0f; using %.2f."),
		Volume, UVoiceChatSubsystem::MaxUserVolume, Clamped);
	if (Clamped == 1.0f)
	{
		VoiceSettings.ChannelVolumes.Remove(ChannelId);
	}
	else
	{
		VoiceSettings.ChannelVolumes.Add(ChannelId, Clamped);
	}
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetChannelVolume(ChannelId, Clamped);
	}
}

float UCrowdySDKSubsystem::GetVoiceChannelVolume(const int64 ChannelId) const
{
	const float* Volume = VoiceSettings.ChannelVolumes.Find(ChannelId);
	return Volume ? *Volume : 1.0f;
}

void UCrowdySDKSubsystem::SetVoiceChannelBusSend(const int64 ChannelId, UAudioBus* Bus, const float SendLevel, const bool bOutputToBusOnly)
{
	if (ChannelId == 0)
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Set Voice Channel Bus Send needs a channel id; 0 is no channel."));
		return;
	}
	if (!Bus)
	{
		ClearVoiceChannelBusSend(ChannelId);
		return;
	}
	const float Clamped = FMath::IsFinite(SendLevel) ? FMath::Clamp(SendLevel, 0.0f, 1.0f) : 1.0f;
	UE_CLOG(Clamped != SendLevel, LogCrowdySDK, Warning, TEXT("Voice channel bus send level %f is outside 0 to 1; using %.2f."),
		SendLevel, Clamped);
	FCrowdyVoiceBusSend& Send = VoiceSettings.ChannelBusSends.Add(ChannelId);
	Send.Bus = Bus;
	Send.SendLevel = Clamped;
	Send.bOutputToBusOnly = bOutputToBusOnly;
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetChannelBusSend(ChannelId, Bus, Clamped, bOutputToBusOnly);
	}
}

void UCrowdySDKSubsystem::ClearVoiceChannelBusSend(const int64 ChannelId)
{
	VoiceSettings.ChannelBusSends.Remove(ChannelId);
	if (UVoiceChatSubsystem* VoiceChat = BoundVoiceChat.Get())
	{
		VoiceChat->SetChannelBusSend(ChannelId, nullptr);
	}
}

UAudioBus* UCrowdySDKSubsystem::GetVoiceChannelBusSend(const int64 ChannelId, float& SendLevel, bool& bOutputToBusOnly) const
{
	const FCrowdyVoiceBusSend* Send = VoiceSettings.ChannelBusSends.Find(ChannelId);
	SendLevel = Send ? Send->SendLevel : 0.0f;
	bOutputToBusOnly = Send && Send->bOutputToBusOnly;
	return Send ? Send->Bus.Get() : nullptr;
}

void UCrowdySDKSubsystem::AddReferencedObjects(UObject* InThis, FReferenceCollector& Collector)
{
	Super::AddReferencedObjects(InThis, Collector);
	// The voice settings are not reflected, so the buses they hold are reported here.
	for (TPair<int64, FCrowdyVoiceBusSend>& Send : CastChecked<UCrowdySDKSubsystem>(InThis)->VoiceSettings.ChannelBusSends)
	{
		Collector.AddReferencedObject(Send.Value.Bus, InThis);
	}
}

int32 UCrowdySDKSubsystem::MapVoiceDistance(const UWorld* World)
{
	const UCrowdyMapProfile* Profile = World ? UCrowdySDKDeveloperSettings::ResolveProfileForWorld(World) : nullptr;
	return Profile ? static_cast<int32>(Profile->VoiceDistance) : FCrowdyVoiceSettings::DefaultDistanceChunks;
}

TArray<FCrowdyVoiceInputDevice> UCrowdySDKSubsystem::GetVoiceInputDevices() const
{
	return UVoiceChatSubsystem::GetInputDevices();
}

void UCrowdySDKSubsystem::SetVoiceInputDevice(const FString& DeviceId)
{
	VoiceSettings.InputDeviceId = DeviceId;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->SetInputDevice(DeviceId);
	}
}

FString UCrowdySDKSubsystem::GetVoiceInputDevice() const
{
	return VoiceSettings.InputDeviceId;
}

void UCrowdySDKSubsystem::SetVoicePlaybackVolume(const float Volume)
{
	const float Clamped = FCrowdyVoiceSettings::ClampPlaybackVolume(Volume);
	UE_CLOG(Clamped != Volume, LogCrowdySDK, Warning, TEXT("Voice playback volume %f is outside 0 to 1; using %.2f."), Volume, Clamped);
	VoiceSettings.PlaybackVolume = Clamped;
	if (UVoiceChatSubsystem* VoiceChat = ResolveVoiceChat())
	{
		VoiceChat->SetPlaybackVolume(Clamped);
	}
}

float UCrowdySDKSubsystem::GetVoicePlaybackVolume() const
{
	return VoiceSettings.PlaybackVolume;
}

ECrowdyVoiceMicState UCrowdySDKSubsystem::GetVoiceMicState() const
{
	const UWorld* World = GetWorld();
	const UVoiceChatSubsystem* VoiceChat = World ? World->GetSubsystem<UVoiceChatSubsystem>() : nullptr;
	return VoiceChat ? VoiceChat->GetMicState() : ECrowdyVoiceMicState::Off;
}

void UCrowdySDKSubsystem::RequestTeleportPermission(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
                                                    const int32 VoxelX, const int32 VoxelY, const int32 VoxelZ) const
{
	if (!IsValid(GameSession))
	{
		FailTeleportPermission(TEXT("there is no game session"));
		return;
	}

	const int64 AppID = GameSession->GetAppID();
	const FString UUID = GameSession->GetUUID();

	// The server identifies the actor by the 32-character id it carries on the UDP wire, not by a hyphenated
	// RFC-4122 string, and it cannot answer for an app it has no id for. Both are refused here rather than sent.
	if (AppID <= 0 || UUID.Len() != 32)
	{
		FailTeleportPermission(TEXT("the session has no app id or no 32-character actor id"));
		return;
	}

	UCrowdyCppClientSubsystem* ClientHost = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UCrowdyCppClientSubsystem>()
		: nullptr;
	if (!ClientHost)
	{
		FailTeleportPermission(TEXT("there is no API client host on this game instance"));
		return;
	}

	// The bearer is refreshed from the live session on every request rather than trusting whatever the shared client
	// still holds, so a request issued after a sign-out fails instead of answering as the account that just left.
	ClientHost->SetGameToken(GameSession->GetGameToken());

	FCrowdyCppClient* Client = ClientHost->GetClient(GetDefault<UCrowdySDKDeveloperSettings>()->MakeClientConfig());
	if (!Client)
	{
		FailTeleportPermission(TEXT("the API client could not be constructed"));
		return;
	}

	// The app id and the chunk address are 64-bit, so they ride as decimal strings; the voxel address is a plain
	// 16-bit integer triple and rides as numbers.
	const TSharedPtr<FJsonObject> ChunkAddress = MakeShared<FJsonObject>();
	ChunkAddress->SetStringField(TEXT("x"), FString::Printf(TEXT("%lld"), ChunkX));
	ChunkAddress->SetStringField(TEXT("y"), FString::Printf(TEXT("%lld"), ChunkY));
	ChunkAddress->SetStringField(TEXT("z"), FString::Printf(TEXT("%lld"), ChunkZ));

	const TSharedPtr<FJsonObject> VoxelAddress = MakeShared<FJsonObject>();
	VoxelAddress->SetNumberField(TEXT("x"), static_cast<double>(VoxelX));
	VoxelAddress->SetNumberField(TEXT("y"), static_cast<double>(VoxelY));
	VoxelAddress->SetNumberField(TEXT("z"), static_cast<double>(VoxelZ));

	const TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("appId"), FString::Printf(TEXT("%lld"), AppID));
	Input->SetObjectField(TEXT("chunkAddress"), ChunkAddress);
	Input->SetObjectField(TEXT("voxelAddress"), VoxelAddress);
	Input->SetStringField(TEXT("uuid"), UUID);

	const TSharedPtr<FJsonObject> Variables = MakeShared<FJsonObject>();
	Variables->SetObjectField(TEXT("input"), Input);

	TWeakObjectPtr<const UCrowdySDKSubsystem> WeakThis(this);
	Client->RunOp(ECrowdyCppApiDomain::Teleport, TEXT("TeleportRequest"), Variables,
		[WeakThis](FCrowdyCppJsonResult Result)
		{
			const UCrowdySDKSubsystem* Self = WeakThis.Get();
			if (!IsValid(Self))
			{
				return;
			}

			const TSharedPtr<FJsonObject>* TeleportObject = nullptr;
			if (!Result.bTransportOk || !Result.Data.IsValid()
				|| !Result.Data->TryGetObjectField(TEXT("teleportRequest"), TeleportObject)
				|| !TeleportObject->IsValid())
			{
				Self->FailTeleportPermission(Result.bTransportOk
					? FString(TEXT("the answer carried no teleport decision"))
					: Result.ErrorMessage);
				return;
			}

			// An answer without the flag is not a permit: the caller only ever moves the actor on an explicit yes.
			bool bAllowed = false;
			(*TeleportObject)->TryGetBoolField(TEXT("success"), bAllowed);

			UE::Tasks::Launch(UE_SOURCE_LOCATION, [WeakThis, bAllowed]()
			{
				if (const UCrowdySDKSubsystem* Target = WeakThis.Get())
				{
					Target->OnTeleportPermission.Broadcast(bAllowed);
				}
			}, LowLevelTasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
		});
}

void UCrowdySDKSubsystem::DispatchActorUpdate(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
                                              const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance,
                                              const FString& InstigatorID, const FInstancedStruct& ActorStatePayload,
                                              const FCrowdyClassID ClassID, const bool bAsync,
                                              const TConstArrayView<uint8> Extras)
{
	// The lambda below exists only to own what a deferred send would otherwise read after its caller has
	// moved on, so the inline caller must not go through it: constructing it copies the id string and deep
	// copies the payload whichever branch then runs.
	if (!bAsync)
	{
		BuildAndSendActorUpdate(ChunkX, ChunkY, ChunkZ, DecayRate, ReplicationDistance,
			InstigatorID, ActorStatePayload, ClassID, Extras);
		return;
	}

	UE::Tasks::Launch(
		UE_SOURCE_LOCATION,
		[this, ChunkX, ChunkY, ChunkZ, DecayRate, ReplicationDistance, InstigatorID, ClassID,
			State = ActorStatePayload, OwnedExtras = TArray<uint8>(Extras)]()
		{
			BuildAndSendActorUpdate(ChunkX, ChunkY, ChunkZ, DecayRate, ReplicationDistance,
				InstigatorID, State, ClassID, OwnedExtras);
		},
		LowLevelTasks::ETaskPriority::BackgroundNormal
		);
}

void UCrowdySDKSubsystem::BuildAndSendActorUpdate(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
                                                  const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance,
                                                  const FString& InstigatorID, const FInstancedStruct& ActorStatePayload,
                                                  const FCrowdyClassID ClassID, const TConstArrayView<uint8> Extras)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(Crowdy_DispatchActorUpdate);

	FActorUpdateRequestMessage ActorUpdateRequest;
	ActorUpdateRequest.AppID = GameSession->GetAppID();
	ActorUpdateRequest.ChunkX = ChunkX;
	ActorUpdateRequest.ChunkY = ChunkY;
	ActorUpdateRequest.ChunkZ = ChunkZ;
	ActorUpdateRequest.DecayRate = DecayRate;
	ActorUpdateRequest.ReplicationDistance = ReplicationDistance;
	ActorUpdateRequest.UUID = FCrowdyActorId::FromStringOrUnset(InstigatorID);

	// The registry lookup that used to stand here only validated into an id nothing read, and
	// SerializeActorState performs the same lookup itself. Each one builds the struct's path into an
	// FString and hashes it into an FName, so the pair cost two heap allocations per outbound update
	// to answer one question. The serializer's own failure reports it.
	if (!USerializationFunctionLibrary::SerializeActorState(ActorStatePayload, ClassID, ActorUpdateRequest.StateBytes))
	{
		UE_LOG(LogCrowdySDK, Error, TEXT("Failed to serialize actor state payload. Struct=%s Path=%s"),
			ActorStatePayload.GetScriptStruct()
				? *ActorStatePayload.GetScriptStruct()->GetName() : TEXT("null"),
			ActorStatePayload.GetScriptStruct()
				? *ActorStatePayload.GetScriptStruct()->GetPathName() : TEXT("null"));
		return;
	}

	ActorUpdateRequest.StateSize = ActorUpdateRequest.StateBytes.Num();

	// Extras that would push the update past one datagram are left off, so the movement still goes.
	if (CrowdyUpdateExtras::FitsBesideState(ActorUpdateRequest.StateSize, Extras.Num()))
	{
		ActorUpdateRequest.ExtrasBytes.Append(Extras.GetData(), Extras.Num());
	}
	else if (!Extras.IsEmpty())
	{
		static std::atomic<int64> NumDropped{0};
		const int64 Dropped = NumDropped.fetch_add(1, std::memory_order_relaxed) + 1;
		UE_CLOG(Dropped == 1 || Dropped % 1000 == 0, LogCrowdySDK, Warning,
			TEXT("An actor update's %d octets of extras do not fit beside its %d state octets; sent without them (%lld so far)."),
			Extras.Num(), ActorUpdateRequest.StateSize, Dropped);
	}

	SendMessage(ActorUpdateRequest);
}

void UCrowdySDKSubsystem::DispatchActorHeartbeat(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
                                                 const FString& InstigatorID)
{
	if (!GameSession)
	{
		return;
	}

	FActorHeartbeatRequestMessage Heartbeat;
	Heartbeat.AppID = GameSession->GetAppID();
	Heartbeat.ChunkX = ChunkX;
	Heartbeat.ChunkY = ChunkY;
	Heartbeat.ChunkZ = ChunkZ;
	Heartbeat.UUID = FCrowdyActorId::FromStringOrUnset(InstigatorID);

	SendMessage(Heartbeat);
}

void UCrowdySDKSubsystem::DispatchGameEvent_Internal(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
                                                     const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance,
                                                     const FGuid& InstigatorID, FInstancedStruct EventPayload,
                                                     const ECrowdyTarget Target, const FGuid& TargetID, const bool bAsync)
{
	auto BuildAndSend = [this,
	ChunkX, ChunkY, ChunkZ,
	DecayRate, ReplicationDistance,
	InstigatorID, Target, TargetID,
	Payload = MoveTemp(EventPayload)]() mutable
	{
		// The lambda's job is ownership, and deferral when it was asked for. The send itself is the view
		// overload, so there is one description of the frame rather than two that can drift apart. Payload
		// belongs to this lambda, so the view it hands over is valid for the whole call either way.
		DispatchGameEventView_Internal(ChunkX, ChunkY, ChunkZ, DecayRate, ReplicationDistance, InstigatorID,
			Payload.GetScriptStruct(), Payload.GetMemory(), Target, TargetID);
	};

	if (bAsync)
	{
		UE::Tasks::Launch(UE_SOURCE_LOCATION, MoveTemp(BuildAndSend), LowLevelTasks::ETaskPriority::BackgroundNormal);
	}
	else
	{
		BuildAndSend();
	}
}

void UCrowdySDKSubsystem::DispatchGameEventView_Internal(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
	const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance,
	const FGuid& InstigatorID, const UScriptStruct* PayloadStruct, const void* PayloadMemory,
	const ECrowdyTarget Target, const FGuid& TargetID)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(Crowdy_DispatchGameEvent);

	FCrowdyTypeID EventID;
	if (!UEventPayloadRegistry::Get()->GetID(PayloadStruct, EventID))
	{
		UE_LOG(LogCrowdySDK, Error,
			TEXT("Event payload '%s' has no wire id, so the event was not sent. An event struct is registered when a handler subscribes to it (a reception layer's Supported Events, or SubscribeToEventPayload). If two structs share an id, give one an explicit TypeID via IDOverrides in CrowdySDKDeveloperSettings (Project Settings, Plugins, Crowdy SDK)."),
			*GetNameSafe(PayloadStruct));
		return;
	}

	FGameEventRequest EventRequest;

	EventRequest.AppID = GameSession->GetAppID();
	EventRequest.ChunkX = ChunkX;
	EventRequest.ChunkY = ChunkY;
	EventRequest.ChunkZ = ChunkZ;
	EventRequest.DecayRate = DecayRate;
	EventRequest.ReplicationDistance = ReplicationDistance;
	EventRequest.UUID = FCrowdyActorId::FromGuid(InstigatorID);
	EventRequest.Target = Target;
	EventRequest.TargetID = TargetID;
	EventRequest.EventType = static_cast<uint16>(EventID);

	// The request serializes the payload straight into the frame from this view, so the encoded bytes are
	// written once rather than into a buffer that is then copied in. A payload that cannot be encoded makes
	// the frame empty, which the send path refuses.
	EventRequest.PayloadStruct = PayloadStruct;
	EventRequest.PayloadMemory = PayloadMemory;
	EventRequest.PayloadTypeID = EventID;

	SendMessage(EventRequest);
}

void UCrowdySDKSubsystem::DispatchSingleActorMessage_Internal(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
                                                              const FCrowdyActorId& TargetActorID, FInstancedStruct EventPayload, const bool bAsync)
{
	auto BuildAndSend = [this,
	ChunkX, ChunkY, ChunkZ,
	TargetActorID,
	Payload = MoveTemp(EventPayload)]() mutable
	{
		FSingleActorRequest Request;

		Request.AppID = GameSession->GetAppID();
		Request.ChunkX = ChunkX;
		Request.ChunkY = ChunkY;
		Request.ChunkZ = ChunkZ;

		// The server ignores distance/decay for a single-actor message and routes purely by the
		// destination UUID, so the chunk only locates the target and these stay at their zero values.
		Request.DecayRate = ECrowdyDecayRate::No_Decay;
		Request.ReplicationDistance = ECrowdyReplicationDistance::None;

		// UUID is the destination actor; the server delivers only to the client that owns it.
		Request.UUID = TargetActorID;

		FCrowdyTypeID EventID;
		if (!UEventPayloadRegistry::Get()->GetID(Payload.GetScriptStruct(), EventID))
		{
			UE_LOG(LogCrowdySDK, Error,
				TEXT("Single-actor payload '%s' has no wire id, so the message was not sent. An event struct is registered when a handler subscribes to it (a reception layer's Supported Events, or SubscribeToEventPayload). If two structs share an id, give one an explicit TypeID via IDOverrides in CrowdySDKDeveloperSettings (Project Settings, Plugins, Crowdy SDK)."),
				*GetNameSafe(Payload.GetScriptStruct()));
			return;
		}

		Request.EventType = static_cast<uint16>(EventID);

		// Same view hand-off as the spatial path above, and valid for the same reason: Payload is this
		// lambda's own, so it outlives the send whether the body runs inline or on a task.
		Request.PayloadStruct = Payload.GetScriptStruct();
		Request.PayloadMemory = Payload.GetMemory();
		Request.PayloadTypeID = EventID;

		SendMessage(Request);
	};

	if (bAsync)
	{
		UE::Tasks::Launch(UE_SOURCE_LOCATION, MoveTemp(BuildAndSend), LowLevelTasks::ETaskPriority::BackgroundNormal);
	}
	else
	{
		BuildAndSend();
	}
}



DEFINE_FUNCTION(UCrowdySDKSubsystem::execK2_DispatchGameEvent)
{
	P_GET_PROPERTY(FInt64Property, Z_Param_ChunkX);
	P_GET_PROPERTY(FInt64Property, Z_Param_ChunkY);
	P_GET_PROPERTY(FInt64Property, Z_Param_ChunkZ);
	P_GET_ENUM(ECrowdyDecayRate, Z_Param_DecayRate);
	P_GET_ENUM(ECrowdyReplicationDistance, Z_Param_ReplicationDistance);
	P_GET_STRUCT_REF(FGuid, Z_Param_Out_InstigatorID);

	// Wildcard struct step manually so Blueprint can wire any struct type
	Stack.MostRecentPropertyAddress = nullptr;
	Stack.MostRecentProperty        = nullptr;
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	const void*      StructPtr  = Stack.MostRecentPropertyAddress;
	FStructProperty* StructProp = CastField<FStructProperty>(Stack.MostRecentProperty);

	P_GET_ENUM(ECrowdyTarget, Z_Param_Target);
	P_GET_STRUCT_REF(FGuid, Z_Param_Out_TargetID);
	P_GET_UBOOL(Z_Param_bAsync);
	P_FINISH;

	P_NATIVE_BEGIN;
	if (ensureMsgf(StructProp && StructPtr, TEXT("K2_DispatchGameEvent: EventPayload is not a valid struct.")))
	{
		FInstancedStruct EventPayload;
		EventPayload.InitializeAs(StructProp->Struct, static_cast<const uint8*>(StructPtr));
		P_THIS->DispatchGameEvent_Internal(
			Z_Param_ChunkX, Z_Param_ChunkY, Z_Param_ChunkZ,
			static_cast<ECrowdyDecayRate>(Z_Param_DecayRate),
			static_cast<ECrowdyReplicationDistance>(Z_Param_ReplicationDistance),
			Z_Param_Out_InstigatorID,
			MoveTemp(EventPayload),
			static_cast<ECrowdyTarget>(Z_Param_Target),
			Z_Param_Out_TargetID,
			(bool)Z_Param_bAsync);
	}
	P_NATIVE_END;
}

void UCrowdySDKSubsystem::HandleAuthLogin(FCrowdyAuthResult Result)
{
	// Never log the token itself (it is a bearer credential). Auth has already minted
	// the app token by the time this fires, so RequestUDPAccess authorizes with it.
	UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log, TEXT("Sign-in successful. UserID=%lld"), Result.UserID);

	LeaveChannelVoiceOfAnotherUser();
	ConnectOnceRecorded();

	OnLogin.Broadcast(true, FString());
}

void UCrowdySDKSubsystem::ConnectOnceRecorded() const
{
	StopReconnecting();
	UCrowdyActorOwners* ActorOwners = ResolveActorOwners();
	if (!ActorOwners)
	{
		RequestUDPAccess();
		return;
	}

	// The realtime servers refuse sends under an id another player's record holds, so the record comes first.
	ActorOwners->HandleSignedIn([WeakThis = TWeakObjectPtr<const UCrowdySDKSubsystem>(this)]()
	{
		if (const UCrowdySDKSubsystem* Self = WeakThis.Get())
		{
			Self->OpenUDPAccess();
		}
	});
}

void UCrowdySDKSubsystem::HandleAuthLoginFailed(FString Message)
{
	OnLogin.Broadcast(false, Message);
}

void UCrowdySDKSubsystem::HandleAuthRegister(FCrowdyAuthResult Result)
{
	// Registration signs the player in and mints an app token, so it proceeds to
	// UDP access exactly like a login.
	LeaveChannelVoiceOfAnotherUser();
	ConnectOnceRecorded();

	OnRegister.Broadcast(true, FString());
}

void UCrowdySDKSubsystem::HandleAuthRegisterFailed(FString Message)
{
	OnRegister.Broadcast(false, Message);
}

void UCrowdySDKSubsystem::HandleAuthSessionRestored(FCrowdyAuthResult Result)
{
	UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log, TEXT("Session restored. UserID=%lld"), Result.UserID);

	LeaveChannelVoiceOfAnotherUser();
	ConnectOnceRecorded();

	// A restored session is a signed-in player; surface it on the same delegate.
	OnLogin.Broadcast(true, FString());
}

void UCrowdySDKSubsystem::HandleAuthSessionRestoreFailed(FString Message)
{
	OnLogin.Broadcast(false, Message);
}

void UCrowdySDKSubsystem::HandleAppTokenRefreshed()
{
	// A rotation still landing after its sign-in ended must not reconnect as that player.
	if (!IsValid(GameSession) || !GameSession->IsSignedIn())
	{
		return;
	}

	// The app token rotated (proactive timer or expiry recovery). Re-assign the UDP
	// session so the server installs the new token/gameTokenId.
	UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log, TEXT("App token refreshed - re-assigning UDP session."));

	// The connection signs with material it holds, so it is handed the new token rather than rebuilt: a rebuild
	// would throw away the queued sends and the session it is already established under. A rotation that lands
	// before there is a connection still has to open one, which is what the failed install means here.
	UCrowdyCppReplicationSubsystem* Replication = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UCrowdyCppReplicationSubsystem>()
		: nullptr;

	if (Replication && Replication->InstallToken(GameSession->GetGameToken(), GameSession->GetGameTokenID(),
			GameSession->GetAppTokenExpiresAt()))
	{
		return;
	}

	// A sign-in still waiting for its actor record opens the connection itself, under whichever token is current then.
	RequestUDPAccess();
}

void UCrowdySDKSubsystem::HandleTokenExpired()
{
	if (const UGameInstance* GameInstance = GetGameInstance())
	{
		if (UCrowdyAuthentication* Auth = GameInstance->GetSubsystem<UCrowdyAuthentication>())
			Auth->RecoverExpiredAppToken();
	}
}

void UCrowdySDKSubsystem::HandleUDPAddressNotify(const FCrowdyUDPEndpoint& Endpoint)
{
	// A full app is the one answer this reports. It is an answer rather than a failure, so the player is told the
	// server was reached and has no room, instead of watching a connection retry into it forever. Everything else
	// about a connection attempt arrives as a connection state change.
	if (!Endpoint.bGateKeep)
	{
		return;
	}

	UdpSubsystem->SetConnectionState(EUDPConnectionState::GateKeep);

	// Announced on this stack, like every other outcome of a connection attempt. The answer arrives on the game
	// thread already, and deferring one of these while the others are immediate would let the game hear them in an
	// order the connection never reported them in.
	OnUDPAddressNotify.Broadcast(true, true);
}

void UCrowdySDKSubsystem::FailUDPAccess(const FString& Reason) const
{
	UE_LOG(LogCrowdySDK, Warning, TEXT("UDP access request failed: %s"), *Reason);

	// Out of Connecting before anything is told about the failure: a listener that retries straight away would
	// otherwise have its own Connecting overwritten by this failure landing afterwards, and the connection would
	// read as live while nothing was listening.
	if (IsValid(UdpSubsystem))
	{
		UdpSubsystem->SetConnectionState(EUDPConnectionState::Disconnected);
	}

	FCrowdyConnectFailure Failure;
	Failure.Message = Reason;
	const_cast<UCrowdySDKSubsystem*>(this)->NoteConnectFailed(Failure);

	// Announced on this stack, like every other outcome of a connection attempt. Every path that reaches here runs
	// on the game thread, and deferring one of these while the others are immediate would let the game hear them in
	// an order the connection never reported them in.
	OnUDPAddressNotify.Broadcast(false, false);
}

void UCrowdySDKSubsystem::HandleConnectFailed(const FCrowdyCppAssignmentFailure& Why)
{
	FCrowdyConnectFailure Failure;
	Failure.Code = Why.Code;
	Failure.Message = Why.Message.IsEmpty() ? FString(TEXT("the realtime connection did not come up")) : Why.Message;
	Failure.RetryAfterMs = Why.RetryAfterMs > 0 ? static_cast<int32>(FMath::Min<int64>(Why.RetryAfterMs, MAX_int32)) : -1;
	Failure.bPlatformBusy = Why.bPlatformBusy;
	NoteConnectFailed(Failure);
}

void UCrowdySDKSubsystem::NoteConnectFailed(const FCrowdyConnectFailure& Failure)
{
	LastConnectFailure = Failure;
	OnConnectFailed.Broadcast(Failure);
}

void UCrowdySDKSubsystem::FailVersionInfo(const FString& Reason) const
{
	UE_LOG(LogCrowdySDK, Warning, TEXT("Version query failed: %s"), *Reason);

	TWeakObjectPtr<const UCrowdySDKSubsystem> WeakThis(this);
	UE::Tasks::Launch(UE_SOURCE_LOCATION, [WeakThis]()
	{
		if (const UCrowdySDKSubsystem* Self = WeakThis.Get())
		{
			Self->OnVersionInfo.Broadcast(FGameVersion(), FGameVersion());
		}
	}, LowLevelTasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
}

void UCrowdySDKSubsystem::FailTeleportPermission(const FString& Reason) const
{
	UE_LOG(LogCrowdySDK, Warning, TEXT("Teleport permission check failed: %s"), *Reason);

	TWeakObjectPtr<const UCrowdySDKSubsystem> WeakThis(this);
	UE::Tasks::Launch(UE_SOURCE_LOCATION, [WeakThis]()
	{
		if (const UCrowdySDKSubsystem* Self = WeakThis.Get())
		{
			Self->OnTeleportPermission.Broadcast(false);
		}
	}, LowLevelTasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
}

UVoiceChatSubsystem* UCrowdySDKSubsystem::ResolveVoiceChat()
{
	const UWorld* World = GetWorld();
	UVoiceChatSubsystem* VoiceChat = World ? World->GetSubsystem<UVoiceChatSubsystem>() : nullptr;
	if (!VoiceChat)
	{
		UE_CLOG(!bWarnedNoVoiceChat, LogCrowdySDK, Warning,
			TEXT("Voice chat has no game map to run in yet; the request is kept and applied when one loads."));
		bWarnedNoVoiceChat = true;
		return nullptr;
	}

	if (VoiceChat != BoundVoiceChat.Get())
	{
		BindVoiceChat(VoiceChat);
	}
	return VoiceChat;
}

void UCrowdySDKSubsystem::BindVoiceChat(UVoiceChatSubsystem* VoiceChat)
{
	if (UVoiceChatSubsystem* Previous = BoundVoiceChat.Get())
	{
		Previous->OnMicStateChanged.Remove(VoiceMicStateHandle);
		Previous->OnSpeakerTalking.Remove(VoiceTalkingHandle);
		Previous->OnChannelSpeakerTalking.Remove(VoiceChannelTalkingHandle);
	}
	BoundVoiceChat = VoiceChat;
	VoiceMicStateHandle.Reset();
	VoiceTalkingHandle.Reset();
	VoiceChannelTalkingHandle.Reset();
	if (!VoiceChat)
	{
		return;
	}

	bWarnedNoVoiceChat = false;
	VoiceMicStateHandle = VoiceChat->OnMicStateChanged.AddUObject(this, &UCrowdySDKSubsystem::HandleVoiceMicStateChanged);
	VoiceTalkingHandle = VoiceChat->OnSpeakerTalking.AddUObject(this, &UCrowdySDKSubsystem::HandleVoiceSpeakerTalking);
	VoiceChannelTalkingHandle = VoiceChat->OnChannelSpeakerTalking.AddUObject(this, &UCrowdySDKSubsystem::HandleVoiceChannelSpeakerTalking);

	// Voice chat sits below replication and services, so it asks through these for where a speaker is and who they are.
	const TWeakObjectPtr<UWorld> WeakWorld = VoiceChat->GetWorld();
	VoiceChat->LocateSpeaker = [WeakWorld](const FGuid& SpeakerId, FVector& OutLocation)
	{
		const UWorld* World = WeakWorld.Get();
		const UCrowdyActorManager* Actors = World ? World->GetSubsystem<UCrowdyActorManager>() : nullptr;
		return Actors && Actors->TryGetRemoteLocation(SpeakerId, OutLocation);
	};
	const TWeakObjectPtr<UGameInstance> WeakGameInstance = GetGameInstance();
	VoiceChat->ResolveSpeakerUser = [WeakGameInstance](const FGuid& SpeakerId, TFunction<void(int64)> OnResolved)
	{
		const UGameInstance* GameInstance = WeakGameInstance.Get();
		UCrowdyActorOwners* Owners = GameInstance ? GameInstance->GetSubsystem<UCrowdyActorOwners>() : nullptr;
		if (!Owners)
		{
			OnResolved(0);
			return;
		}
		Owners->ResolveActorOwner(SpeakerId, [OnResolved](const FCrowdyActorOwner& Owner)
		{
			OnResolved(Owner.Result == ECrowdyActorOwnerResult::Confirmed ? Owner.UserId : 0);
		});
	};
	LeaveChannelVoiceOfAnotherUser();
	const int32 MapDistance = MapVoiceDistance(VoiceChat->GetWorld());
	VoiceChat->SetMapDistance(MapDistance);
	VoiceSettings.ApplyTo(*VoiceChat, MapDistance);
	HandleVoiceMicStateChanged(VoiceChat->GetMicState());
}

void UCrowdySDKSubsystem::HandlePostWorldInitialization(UWorld* World, const FWorldInitializationValues)
{
	if (!World || World->GetGameInstance() != GetGameInstance())
	{
		return;
	}

	if (UVoiceChatSubsystem* VoiceChat = World->GetSubsystem<UVoiceChatSubsystem>())
	{
		BindVoiceChat(VoiceChat);
	}
}

void UCrowdySDKSubsystem::HandleVoiceMicStateChanged(const ECrowdyVoiceMicState State)
{
	if (State == RelayedVoiceMicState)
	{
		return;
	}
	RelayedVoiceMicState = State;
	OnVoiceMicStateChanged.Broadcast(State);
	if (UCrowdySafety* Safety = GetGameInstance()->GetSubsystem<UCrowdySafety>())
	{
		Safety->SetVoiceCapturing(State == ECrowdyVoiceMicState::Capturing);
	}
}

void UCrowdySDKSubsystem::HandleVoiceSpeakerTalking(const FString& SpeakerUuid, const bool bTalking)
{
	OnVoiceSpeakerTalking.Broadcast(SpeakerUuid, bTalking);
}

void UCrowdySDKSubsystem::HandleVoiceChannelSpeakerTalking(const int64 ChannelId, const FString& SpeakerUuid, const bool bTalking)
{
	OnVoiceChannelSpeakerTalking.Broadcast(ChannelId, SpeakerUuid, bTalking);
}

bool UCrowdySDKSubsystem::TryLoadConfiguration()
{
	const UCrowdySDKDeveloperSettings* Settings = GetDefault<UCrowdySDKDeveloperSettings>();

	if (!IsValid(Settings))
	{
		UE_LOG(LogCrowdySDK, Error, TEXT("Developer Settings are invalid — check Project Settings -> Plugins -> Crowdy SDK."));
		return false;
	}

	// Apply AppID from settings to the game session (was never being applied before)
	GameSession->SetAppID(Settings->AppID);

	// The UDP protocol choice and the timeout are read fresh when a connection is opened, so a settings change in
	// the editor takes effect on the next connect without restarting.

	return true;
}

void UCrowdySDKSubsystem::OnUDPTimeout()
{
	UE_LOG(LogCrowdySDK, Warning, TEXT("The UDP connection failed — reconnecting."));

	// Transition state before broadcasting so UI can react instantly.
	UdpSubsystem->SetConnectionState(EUDPConnectionState::Reconnecting);

	OnUDPTimedOut.Broadcast();

	// Open the connection again. Success arrives as a connection state change, which restarts the session timers
	// and re-announces the connection. A refusal that named a wait, such as a busy platform, is answered after it.
	// A wait armed by an earlier failure would open a second attempt on top of this one.
	FTSTicker::GetCoreTicker().RemoveTicker(ReconnectHandle);
	ReconnectHandle.Reset();
	const float WaitSeconds = ReconnectDelaySeconds(LastConnectFailure);
	if (WaitSeconds <= 0.f)
	{
		RequestUDPAccess();
		return;
	}
	UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log, TEXT("Reconnecting in %.1f s, the wait the server named."), WaitSeconds);
	ReconnectHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &UCrowdySDKSubsystem::ReconnectWhenDue), WaitSeconds);
}

bool UCrowdySDKSubsystem::ReconnectWhenDue(float DeltaTime)
{
	ReconnectHandle.Reset();
	// A connection opened meanwhile, by a sign-in or a token, is left alone.
	if (UdpSubsystem && UdpSubsystem->GetConnectionState() == EUDPConnectionState::Reconnecting)
	{
		RequestUDPAccess();
	}
	return false;
}

float UCrowdySDKSubsystem::ReconnectDelaySeconds(const FCrowdyConnectFailure& Failure)
{
	// Held to 30 s, as the realtime library holds every server-named wait.
	constexpr int32 MaxWaitMs = 30000;
	return Failure.RetryAfterMs > 0 ? FMath::Min(Failure.RetryAfterMs, MaxWaitMs) / 1000.f : 0.f;
}

void UCrowdySDKSubsystem::OnUDPInactive()
{
	UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log, TEXT("The server released this idle session; not reconnecting."));

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(PingMessageTimerHandle);
	}

	OnUDPSessionInactive.Broadcast();
}

void UCrowdySDKSubsystem::OnUDPConnectionSuccessful()
{
	LastConnectedSeconds = FPlatformTime::Seconds();
	LastConnectFailure = FCrowdyConnectFailure();
	FTSTicker::GetCoreTicker().RemoveTicker(ReconnectHandle);
	ReconnectHandle.Reset();
	OnUDPConnectionSuccess.Broadcast();

	if (UCrowdySafety* Safety = GetGameInstance()->GetSubsystem<UCrowdySafety>())
	{
		Safety->RefreshRecordingState();
	}

	// The connection is up and the player is authenticated, so join the reliable-RPC channels now; any
	// reliable sends queued before this flush once the joins complete. Idempotent across reconnects.
	if (UCrowdyChannels* Channels = GetGameInstance()->GetSubsystem<UCrowdyChannels>())
		Channels->BootstrapReliableRpcChannels();

	// The first point at which the connection is known to be usable, so this is where the timers a live session
	// needs are started and where anything waiting to hear that the connection came up is told.
	StartConnectedSessionWork();

	// Announced on this stack, like every other outcome of a connection attempt. This runs on the game thread inside
	// the drain that read the connection's state, and a failure reported later in that same drain announces itself
	// immediately, so deferring this one would tell the game the connection came up after telling it that it died.
	OnUDPAddressNotify.Broadcast(true, false);
}

void UCrowdySDKSubsystem::StartConnectedSessionWork()
{
	// SetTimer is game-thread-only. The connection coming up is reported on the game thread, so the
	// registration normally happens right here; the dispatch stays as the answer for any other caller.
	// The timer is guarded against a second start, so a reconnect does not stack it.
	auto RegisterPingTimer = [](UCrowdySDKSubsystem* Self)
	{
		if (!IsValid(Self) || Self->PingMessageTimerHandle.IsValid())
			return;

		if (UWorld* World = Self->GetWorld())
		{
			World->GetTimerManager().SetTimer(
				Self->PingMessageTimerHandle,
				Self,
				&UCrowdySDKSubsystem::SendPingTestMessage,
				5.0f, /*bLoop=*/true, /*FirstDelay=*/5.0f);
		}
	};

	if (IsInGameThread())
	{
		RegisterPingTimer(this);
	}
	else
	{
		TWeakObjectPtr<UCrowdySDKSubsystem> WeakThis(this);
		AsyncTask(ENamedThreads::GameThread, [WeakThis, RegisterPingTimer]()
		{
			RegisterPingTimer(WeakThis.Get());
		});
	}
}

void UCrowdySDKSubsystem::SendPingTestMessage()
{
	// Each ping carries a new timestamp, which the server counts as input and which would keep an idle player connected.
	if (bLocalPlayerIdle)
	{
		return;
	}

	// The ping is a spatial self-echo: the server only relays it back to us when it is addressed to the chunk the
	// server currently has us in, which is the chunk the local pawn's actor updates name.
	const FInt64Vector ChunkCoordinate = GameSession->GetLocalPlayerChunk(GetWorld());

	UE_CLOG(CrowdySDKTrace::Sdk(), LogCrowdySDK, Log,
		TEXT("SendPingTestMessage: chunk=(%lld, %lld, %lld)"),
		ChunkCoordinate.X, ChunkCoordinate.Y, ChunkCoordinate.Z);

	FPingTestMessage PingTestMessage;
	PingTestMessage.UUID = FCrowdyActorId::FromStringOrUnset(GameSession->GetUUID());
	PingTestMessage.AppID = GameSession->GetAppID();
	PingTestMessage.ChunkX = ChunkCoordinate.X;
	PingTestMessage.ChunkY = ChunkCoordinate.Y;
	PingTestMessage.ChunkZ = ChunkCoordinate.Z;
	PingTestMessage.DecayRate = ECrowdyDecayRate::Exponential_Decay;
	PingTestMessage.ReplicationDistance = ECrowdyReplicationDistance::One_Chunk;
	SendMessage(PingTestMessage);
}

void UCrowdySDKSubsystem::EnsurePingResponseSubscription()
{
	if (PingResponseSubscription.IsValid() || !ServiceRegistry)
	{
		return;
	}

	PingResponseSubscription = ServiceRegistry->SubscribeToOpcode<FPingTestMessage>(
		ECrowdyMessageType::GENERIC_SPATIAL_1,
		{ ECrowdySubscriptionRole::Observe, false, TEXT("CrowdySDKSubsystem") },
		[this](const FPingTestMessage& PingTestMessage, const FCrowdyDelivery&)
		{
			// An id nobody set must not match anybody. Text of the wrong length and no text at all both read
			// as the same unset id, so a ping that carries no id would otherwise be measured as our own echo
			// for as long as the local session has no id of its own.
			const FCrowdyActorId LocalSessionId = FCrowdyActorId::FromStringOrUnset(GameSession->GetUUID());
			if (!LocalSessionId.IsSet() || PingTestMessage.UUID != LocalSessionId)
			{
				return;
			}

			const int64 PingTimeMs = PingTestMessage.ReceiveTime - PingTestMessage.SendTime;
			UdpSubsystem->UpdatePingTime(PingTimeMs);
		});
}

void UCrowdySDKSubsystem::WarnNoRegistry(const FName SubscriberName)
{
	UE_LOG(LogCrowdySDK, Error,
		TEXT("'%s' tried to subscribe before the message router existed, so it will receive nothing. ")
		TEXT("Subscribe once this subsystem has initialised."),
		*SubscriberName.ToString());
}

FCrowdySubscription UCrowdySDKSubsystem::Subscribe(const TConstArrayView<FCrowdySubscriptionKey> Keys,
	const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const
{
	if (!ServiceRegistry)
	{
		WarnNoRegistry(Options.SubscriberName);
		return FCrowdySubscription();
	}

	return ServiceRegistry->Subscribe(Keys, Options, MoveTemp(Handler));
}

FCrowdySubscription UCrowdySDKSubsystem::SubscribeToEventPayload(const UScriptStruct* PayloadStruct,
	const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const
{
	if (!ServiceRegistry)
	{
		WarnNoRegistry(Options.SubscriberName);
		return FCrowdySubscription();
	}

	return ServiceRegistry->SubscribeToEventPayload(PayloadStruct, Options, MoveTemp(Handler));
}

FCrowdySubscription UCrowdySDKSubsystem::SubscribeToEventPayload(const FCrowdyTypeID TypeID,
	const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const
{
	if (!ServiceRegistry)
	{
		WarnNoRegistry(Options.SubscriberName);
		return FCrowdySubscription();
	}

	return ServiceRegistry->SubscribeToEventPayload(TypeID, Options, MoveTemp(Handler));
}

FCrowdySubscription UCrowdySDKSubsystem::SubscribeToActorUpdatePayload(const UScriptStruct* PayloadStruct,
	const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const
{
	if (!ServiceRegistry)
	{
		WarnNoRegistry(Options.SubscriberName);
		return FCrowdySubscription();
	}

	return ServiceRegistry->SubscribeToActorUpdatePayload(PayloadStruct, Options, MoveTemp(Handler));
}

FCrowdySubscription UCrowdySDKSubsystem::SubscribeToActorUpdatePayload(const FCrowdyTypeID TypeID,
	const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const
{
	if (!ServiceRegistry)
	{
		WarnNoRegistry(Options.SubscriberName);
		return FCrowdySubscription();
	}

	return ServiceRegistry->SubscribeToActorUpdatePayload(TypeID, Options, MoveTemp(Handler));
}

FCrowdySubscription UCrowdySDKSubsystem::SubscribeToAllPayloads(const ECrowdyPayloadCategory Category,
	const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const
{
	if (!ServiceRegistry)
	{
		WarnNoRegistry(Options.SubscriberName);
		return FCrowdySubscription();
	}

	return ServiceRegistry->SubscribeToAllPayloads(Category, Options, MoveTemp(Handler));
}

FCrowdySubscription UCrowdySDKSubsystem::SubscribeToOpcode(const ECrowdyMessageType MessageType,
	const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const
{
	if (!ServiceRegistry)
	{
		WarnNoRegistry(Options.SubscriberName);
		return FCrowdySubscription();
	}

	return ServiceRegistry->SubscribeToOpcode(MessageType, Options, MoveTemp(Handler));
}

void UCrowdySDKSubsystem::SendMessage(const ICrowdyMessage& Message) const
{
	if (!Message.UUID.IsSet())
	{
		// An actor id of all zeroes addresses no actor, so this message can reach nobody. It is reported
		// rather than refused because a send before the local session has an id is expected during connect,
		// and it is reported on a timer because this funnel carries every outbound message, several times a
		// second on a replication path.
		constexpr double UnsetActorIdReportIntervalSeconds = 5.0;

		static std::atomic<int64> UnsetActorIdSends{0};
		static std::atomic<double> NextUnsetActorIdReportSeconds{0.0};

		const int64 TotalSoFar = UnsetActorIdSends.fetch_add(1, std::memory_order_relaxed) + 1;
		const double Now = FPlatformTime::Seconds();

		double Deadline = NextUnsetActorIdReportSeconds.load(std::memory_order_relaxed);
		if (Now >= Deadline
			&& NextUnsetActorIdReportSeconds.compare_exchange_strong(Deadline, Now + UnsetActorIdReportIntervalSeconds,
				std::memory_order_relaxed))
		{
			UE_LOG(LogCrowdySDK, Warning,
				TEXT("Sending '%s' with an unset actor id - it addresses no actor. %lld such sends so far; ")
				TEXT("further reports are suppressed for %.0f seconds."),
				*Message.GetTypeName().ToString(), TotalSoFar, UnsetActorIdReportIntervalSeconds);
		}
	}

	// The single funnel for every outbound message. There is one connection and nothing else to hand a message to,
	// so an outcome other than Sent means it was dropped, with a reason logged at the point it was dropped.
	if (const UGameInstance* Instance = GetGameInstance())
	{
		if (UCrowdyCppReplicationSubsystem* Replication = Instance->GetSubsystem<UCrowdyCppReplicationSubsystem>())
		{
			Replication->TrySendMessage(Message);
			return;
		}
	}

	// Said once rather than once per message: this funnel runs several times a second, so a per-message report would
	// bury the first one that mattered.
	static std::atomic<bool> bReportedMissingReplication{false};
	if (!bReportedMissingReplication.exchange(true))
	{
		UE_LOG(LogCrowdySDK, Warning, TEXT("Dropped a '%s': there is no replication subsystem to send it through."),
			*Message.GetTypeName().ToString());
	}
}
