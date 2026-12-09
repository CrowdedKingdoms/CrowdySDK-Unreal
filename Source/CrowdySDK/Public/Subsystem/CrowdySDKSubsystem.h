// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceInputDevice.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceMicState.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceSettings.h"
#include "Core/UDP/Enums/ECrowdyTarget.h"
#include "CrowdyCppClient.h"
#include "Internal/FCrowdyServiceRegistry.h"
#include "Shared/Types/Structures/Versioning/FGameVersion.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Network/UDP/CrowdyUDPSubsystem.h"  
#include "StructUtils/InstancedStruct.h"// EUDPConnectionState
#include "Subsystem/CrowdyAuthentication.h"
#include "CrowdySDKSubsystem.generated.h"


class UCrowdyPersistenceSubsystem;

// Structs
struct FCrowdyUDPEndpoint;
struct FGameSessionInfo;
struct FWorldInitializationValues;

struct FCrowdyCppAssignmentFailure;

// Interfaces
class ICrowdyMessage;

// Core Classes
class FCrowdyServiceRegistry;
class FCrowdyMessageParser;

class UAudioBus;

// Unreal Subsystems
class UCrowdyWorkerThreadsSubsystem;
class UCrowdyActorOwners;
class UCrowdyGameSession;
class UCrowdyStudioAgent;
class UVoiceChatSubsystem;
class UWorld;

// The second parameter is a human-readable message, empty on success and carrying the failure reason
// otherwise. It must never carry a token: these are BlueprintAssignable, so anything put here can be
// printed to the screen by a consuming project.
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnLogin, bool, bSuccess, FString, Message);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnRegister, bool, bSuccess, FString, Message);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnLogout, bool, bSuccess);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnUDPAddressNotify, bool, bSuccess, bool, GateKeep);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnVersionInfo, FGameVersion, ServerVersion, FGameVersion, ClientVersion);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnUDPConnectionSuccess);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnUDPTimedOut);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnUDPSessionInactive);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnTeleportPermission, bool, bAllowed);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnCrowdyHUDReady);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnVoiceMicStateChanged, ECrowdyVoiceMicState, State);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnVoiceSpeakerTalking, FString, SpeakerUuid, bool, bTalking);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnVoiceChannelSpeakerTalking, int64, ChannelId, FString, SpeakerUuid, bool, bTalking);

/** Why the last realtime connection attempt failed. The code and message are the server's words: show them, do not branch on the message. */
USTRUCT(BlueprintType)
struct CROWDYSDK_API FCrowdyConnectFailure
{
	GENERATED_BODY()

	/** The platform's refusal code, such as PLATFORM_BUSY; empty when the failure carried none. */
	UPROPERTY(BlueprintReadOnly, Category = "Crowdy SDK|Connection")
	FString Code;

	/** Why, in words, on one line. Empty when no connection attempt has failed since the last success. */
	UPROPERTY(BlueprintReadOnly, Category = "Crowdy SDK|Connection")
	FString Message;

	/** How long the platform asked you to wait before connecting again, in milliseconds (at most 30,000); -1 when it named no wait. */
	UPROPERTY(BlueprintReadOnly, Category = "Crowdy SDK|Connection")
	int32 RetryAfterMs = -1;

	/** True when the platform was shedding load: wait Retry After Ms, then connect again. */
	UPROPERTY(BlueprintReadOnly, Category = "Crowdy SDK|Connection")
	bool bPlatformBusy = false;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnConnectFailed, const FCrowdyConnectFailure&, Failure);

/**
 *
 */
UCLASS(BlueprintType, meta = (DisplayName = "Crowdy SDK Subsystem"))
class CROWDYSDK_API UCrowdySDKSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()
	
public:
	
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	static void AddReferencedObjects(UObject* InThis, FReferenceCollector& Collector);

	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Authentication")
	FOnLogin OnLogin;
	
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Authentication")
	FOnRegister OnRegister;
	
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Authentication")
	FOnLogout OnLogout;
	
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Authentication", meta=(DisplayName="On UDP Address Notify"))
	FOnUDPAddressNotify OnUDPAddressNotify;
	
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Authentication")
	FOnVersionInfo OnVersionInfo;
	
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Connection", meta=(DisplayName="On UDP Connection Success"))
	FOnUDPConnectionSuccess OnUDPConnectionSuccess;
	
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Connection", meta=(DisplayName="On UDP Timed Out"))
	FOnUDPTimedOut OnUDPTimedOut;

	/** The server released this player's session after the app's idle timeout; nothing reconnects until Request UDP Access. */
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Connection", meta=(DisplayName="On UDP Session Inactive"))
	FOnUDPSessionInactive OnUDPSessionInactive;

	/** Fires once for each realtime connection attempt that fails, with why, ahead of the On UDP Timed Out or failed On UDP Address Notify that reports it. For a full app it fires after On UDP Address Notify (true, true) instead, and no On UDP Timed Out follows. When Platform Busy is true, wait Retry After Ms and connect again. */
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Connection")
	FOnConnectFailed OnConnectFailed;

	/** Why the last realtime connection attempt failed; empty (Retry After Ms -1) when the last one succeeded or none has failed. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Connection")
	FCrowdyConnectFailure GetLastConnectFailure() const { return LastConnectFailure; }
	
	UPROPERTY(BlueprintAssignable, Category= "Crowdy SDK|Permissions")
	FOnTeleportPermission OnTeleportPermission;
	
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|HUD", meta=(DisplayName="Crowdy HUD Ready"))
	FOnCrowdyHUDReady OnCrowdyHUDReady;
	
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void Login(const FString Email, const FString Password) const;
	
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void Register(const FString Email, const FString Password) const;

	/** Magic-link step 2 complete sign-in with the one-time token. Result on OnLogin.
	 *  Pair with UCrowdyAuthentication::RequestLoginLink (step 1). */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void CompleteLoginLink(const FString Token) const;

	/** One-call magic-link sign-in: opens a loopback listener, requests the email link, and
	 *  completes automatically when the user clicks it. Result on OnLogin. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void BeginMagicLinkSignIn(const FString Email) const;

	/** One-call social (OAuth) sign-in via a loopback listener + system browser. Provider comes
	 *  from UCrowdyAuthentication::GetAvailableLoginProviders (e.g. "google"). Result on OnLogin. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void BeginSocialSignIn(const FString Provider) const;

	/** Manually rotate the app-scoped token (also happens automatically before expiry). */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void RefreshAppToken() const;

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void Logout() const;

	/** Stops a sign-in that has not finished and keeps the saved session; does nothing once signed in. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Authentication")
	void CancelSignIn() const;

	/** Installs the session's ids and tokens. One that carries an app token completes a sign-in, which opens the connection once the player's actor record answers; the same user and token again change nothing. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Configuration")
	void SetGameSessionInfo(const FGameSessionInfo GameSessionInfo);

	/** Opens the realtime connection. Ignored while no player is signed in; while a sign-in waits for its actor record, that sign-in opens it instead. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Connection", meta=(DisplayName="Request UDP Access"))
	void RequestUDPAccess() const;

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Connection")
	void RequestVersionInfo() const;
	
	/** Stores the shared origin for this session: the name every datacenter answers, used to resolve where an app
	 *  lives and to sign in. Only the Custom backend reads it; Dev and Production resolve to their own built-in
	 *  hosts, and the call warns when it cannot take effect. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Configuration")
	void SetDiscoveryUrl(const FString InUrl) const;

	/** Stores the Game API HTTP endpoint for this session. This names one datacenter's instance, so it is normally
	 *  resolved from the shared origin rather than set by hand. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Configuration")
	void SetGameApiUrl(const FString InHttpUrl) const;
	
	/**
	 * Returns the current UDP connection state. Poll this to drive connection
	 * indicators in your UI no delegates or event subscriptions required.
	 */
	UFUNCTION(BlueprintCallable, BlueprintPure, Category = "Crowdy SDK|Connection",
		meta=(DisplayName="Get UDP Connection State"))
	EUDPConnectionState GetUDPConnectionState() const;

	/**
	 * Reports the session as disconnected, which is what connection UI reads. It does not close the connection or
	 * stop traffic: the connection is owned by the transport and recovers on its own, and interrupting a recovery
	 * already under way is not something a caller should be able to do by asking the UI to show a disconnect.
	 */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Connection")
	void StopNetworkOperations() const;
	
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Connection")
	void ToggleNetworkMessageProcessing() const;
	
	/** Opens your microphone and sends your voice to nearby players while you speak. Stays on across map changes until Stop Voice Chat. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void StartVoiceChat();

	/** Closes your microphone. Other players see you stop talking. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void StopVoiceChat();

	/** Plays other players' voices. Off until called, and kept across map changes. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void PlayVoiceChat();

	/** Stops playing other players' voices. On Voice Speaker Talking keeps firing. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void MuteVoiceChat();

	/** Seconds a player may be silent before their voice stream is released (at least 0.5, default 2). */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void SetVoiceChatStreamTimeoutThreshold(const float InSeconds);

	/** Plays your own voice back to you as other players hear it, to test your microphone. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void ToggleOwnerEcho(bool bEnable);

	/** Hears spatial voice only from these players' actor ids (nobody when empty) until Hear All Voice Speakers or sign-out. False, with nothing changed, for over 32 ids or a malformed one; the server also refuses a list longer than the app's Max Voice Speakers. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice", meta = (AutoCreateRefTerm = "SpeakerUuids"))
	bool SetVoiceSpeakers(const TArray<FString>& SpeakerUuids);

	/** Hears spatial voice from every player in range again. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void HearAllVoiceSpeakers();

	/** Receives webcam video only from these players' actor ids (nobody when empty) until See All Video Speakers or sign-out. False, with nothing changed, for over 32 ids or a malformed one; the server also refuses a list longer than the app's Max Video Speakers. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Video", meta = (AutoCreateRefTerm = "SpeakerUuids"))
	bool SetVideoSpeakers(const TArray<FString>& SpeakerUuids);

	/** Receives webcam video from every player in range again. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Video")
	void SeeAllVideoSpeakers();

	/** How far your voice reaches, in chunks around the chunk your pawn stands in: 0 is that chunk only, 8 the farthest the server relays. Replaces each map's own Voice Distance (1 unless its profile says otherwise) until Reset Voice Chat Distance, across map changes. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void SetVoiceChatDistance(int32 Chunks);

	/** Goes back to the current map's own Voice Distance, from its map profile. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void ResetVoiceChatDistance();

	/** How far your voice reaches, in chunks. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	int32 GetVoiceChatDistance() const;

	/** What your microphone is doing for voice chat in the current map. Capturing means it is live, not that you are speaking: silence is not sent. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	ECrowdyVoiceMicState GetVoiceMicState() const;

	/** The microphones this machine has now, for a settings menu; asks the OS each call, so call it once and keep the result. On Windows each Id stays the same across sessions, so it can be saved and passed to Set Voice Input Device; elsewhere an Id can change when devices are added or removed. Empty where this platform cannot capture audio. */
	UFUNCTION(BlueprintCallable, BlueprintPure = false, Category = "Crowdy SDK|Voice")
	TArray<FCrowdyVoiceInputDevice> GetVoiceInputDevices() const;

	/** Captures your voice from the microphone with this Id from Get Voice Input Devices; empty follows the OS default. An open microphone moves to it at once, and the choice is kept across map changes. A chosen microphone that is missing reads No Device until it is connected again: voice chat never opens a different one in its place. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void SetVoiceInputDevice(const FString& DeviceId);

	/** The Id Set Voice Input Device chose; empty while following the OS default. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	FString GetVoiceInputDevice() const;

	/** How loud every other player's voice plays, spatial and channel alike: 1 as received, 0 silent. Multiplies each speaker's and channel's own volume, so their levels relative to each other are kept. Applies at once, to voices already playing too, and is kept across map changes. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void SetVoicePlaybackVolume(float Volume);

	/** The volume Set Voice Playback Volume set; 1 when none was set. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	float GetVoicePlaybackVolume() const;

	/** Fires when your microphone state changes, including Off and back to Starting as a map change reopens it. */
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Voice")
	FOnVoiceMicStateChanged OnVoiceMicStateChanged;

	/** Fires when a player starts or stops talking: their voice rose above the silence gate, or stayed below it for about 0.3 s. Speaker Uuid is that player's actor id. */
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Voice")
	FOnVoiceSpeakerTalking OnVoiceSpeakerTalking;

	/** Stops playing a user's voice on every map, through their next sign-in too; their voice takes no speaker place. Pass a user id from Get Voice Speaker User Id. Holds for any player whose actor id the platform records against their user, which every SDK player's is. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void SetVoiceSpeakerMuted(int64 UserId, bool bMuted);

	/** Whether Set Voice Speaker Muted muted this user. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	bool IsVoiceSpeakerMuted(int64 UserId) const;

	/** Stops playing a user's spatial voice (from players near you) on every map, as Set Voice Speaker Muted does; their channel voice still plays. Use it so a player you hear on a channel is not heard twice when they stand nearby. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void SetVoiceSpeakerSpatialMuted(int64 UserId, bool bMuted);

	/** Whether Set Voice Speaker Spatial Muted muted this user's spatial voice. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	bool IsVoiceSpeakerSpatialMuted(int64 UserId) const;

	/** How loud a user's voice plays on every map: 1 is as received, 0 silent, up to 4. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice")
	void SetVoiceSpeakerVolume(int64 UserId, float Volume);

	/** The volume Set Voice Speaker Volume gave this user; 1 when none was set. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	float GetVoiceSpeakerVolume(int64 UserId) const;

	/** The user a speaker belongs to, from the Speaker Uuid On Voice Speaker Talking gives; 0 until it is known, usually a moment after they first speak, and 0 for a speaker not heard on this map in the last minute. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice")
	int64 GetVoiceSpeakerUserId(const FString& SpeakerUuid) const;

	/** Joins a channel's voice: you hear its members wherever they are, and in Talk mode they hear you while Start Voice Chat has the microphone open, if your role there has Send Voice (Create Channel's Members Can Speak gives it). An audience joins in Listen mode, which sends nothing. A channel whose voice you have not joined is never played, though you are a member. Stays on across map changes; another account signing in leaves it. Stop it when the player leaves the channel. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void StartChannelVoice(int64 ChannelId, ECrowdyChannelVoiceMode Mode = ECrowdyChannelVoiceMode::Talk);

	/** Switches a joined channel's voice between Listen and Talk, as when a listener is given the floor. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void SetChannelVoiceMode(int64 ChannelId, ECrowdyChannelVoiceMode Mode);

	/** Listen for a channel whose voice you have not joined; Is Channel Voice On says whether you have. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice|Channels")
	ECrowdyChannelVoiceMode GetChannelVoiceMode(int64 ChannelId) const;

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void StopChannelVoice(int64 ChannelId);

	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice|Channels")
	bool IsChannelVoiceOn(int64 ChannelId) const;

	/** Whether your voice also reaches the players near you; on by default. Off, it goes only to the channels you joined in Talk mode. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void SetSpatialVoiceEnabled(bool bEnabled);

	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice|Channels")
	bool IsSpatialVoiceEnabled() const;

	/** Stops playing a channel's voice; it takes no speaker place. Across map changes. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void SetVoiceChannelMuted(int64 ChannelId, bool bMuted);

	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice|Channels")
	bool IsVoiceChannelMuted(int64 ChannelId) const;

	/** 1 plays a channel's voice as received, 0 silences it, up to 4; multiplies each speaker's own volume. Across map changes. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void SetVoiceChannelVolume(int64 ChannelId, float Volume);

	/** The volume Set Voice Channel Volume gave this channel; 1 when none was set. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice|Channels")
	float GetVoiceChannelVolume(int64 ChannelId) const;

	/** Copies a channel's voice to an Audio Bus at Send Level, 0 to 1, for world speakers: Audio Components playing a Source Bus that reads it. The copy follows the channel's mutes, blocks and volumes, and stops with its voice. With Output To Bus Only the channel plays only there. A change restarts voice already playing after a short gap; kept across map changes. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void SetVoiceChannelBusSend(int64 ChannelId, UAudioBus* Bus, float SendLevel = 1.0f, bool bOutputToBusOnly = false);

	/** Stops copying a channel's voice to its bus; it plays through its usual output again. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Voice|Channels")
	void ClearVoiceChannelBusSend(int64 ChannelId);

	/** The bus Set Voice Channel Bus Send gave this channel, with its send level and whether it plays only there; none when it has no send. */
	UFUNCTION(BlueprintPure, Category = "Crowdy SDK|Voice|Channels")
	UAudioBus* GetVoiceChannelBusSend(int64 ChannelId, float& SendLevel, bool& bOutputToBusOnly) const;

	/** A speaker started or stopped talking on a channel whose voice you joined. Channel voice plays flat, and someone near you on a shared channel is heard on both. */
	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Voice|Channels")
	FOnVoiceChannelSpeakerTalking OnVoiceChannelSpeakerTalking;

	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Permissions")
	void RequestTeleportPermission(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ, const int32 VoxelX,
	                               const int32 VoxelY, const int32 VoxelZ) const;
	
	/**
	 * Puts one actor update on the wire. C++ only, where it used to be BlueprintCallable.
	 *
	 * ClassID is the entity class the update speaks for, and it rides every update because the transport
	 * is lossy and relevance gated: a receiver can begin listening at any instant, so a class announced
	 * once is lost to everyone who was not listening for it. It is a wire identity from
	 * UCrowdyClassRegistry rather than anything a graph can meaningfully produce, and its type is an
	 * alias for uint32, which is neither resolvable by UHT nor a Blueprint property type. Blueprints
	 * replicate an actor by putting a UCrowdyEntityComponent on it, which is the supported surface and
	 * is unaffected. Nothing in this project or its plugins called this node.
	 *
	 * Extras are entries built with CrowdyUpdateExtras::AppendEntry, sent after the state; receivers before 2.25
	 * ignore them. They are left off when they would not fit in one datagram beside the state.
	 */
	void DispatchActorUpdate(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
	                         const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance,
	                         const FString& InstigatorID, const FInstancedStruct& ActorStatePayload,
	                         FCrowdyClassID ClassID, bool bAsync = false, TConstArrayView<uint8> Extras = {});

	/**
	 * Say an actor is still present without restating its state. Costs the spatial header alone, so an actor that
	 * has not changed can stay present for a fraction of what repeating its full state would cost.
	 */
	UFUNCTION(BlueprintCallable, Category="Crowdy SDK|Replication|Actor Updates")
	void DispatchActorHeartbeat(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
	                            const FString& InstigatorID);

	/**
	 * Dispatch a game event. The EventPayload pin accepts any struct type directly.
	 * Target/TargetID address the event; Everyone broadcasts (legacy behavior).
	 */
	UFUNCTION(BlueprintCallable, CustomThunk, Category="Crowdy SDK|Replication|Events",
		meta=(DisplayName="Dispatch Game Event", CustomStructureParam="EventPayload", AutoCreateRefTerm="TargetID"))
	void K2_DispatchGameEvent(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
	                          const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance,
	                          const FGuid& InstigatorID, const int32& EventPayload,
	                          const ECrowdyTarget Target, const FGuid& TargetID, bool bAsync = false);
	DECLARE_FUNCTION(execK2_DispatchGameEvent);

	/**
	 * Dispatch a game event from C++. Pass any USTRUCT directly, no FInstancedStruct wrapper needed.
	 */
	template<typename T>
	void DispatchGameEvent(
		int64 ChunkX, int64 ChunkY, int64 ChunkZ,
		ECrowdyDecayRate DecayRate,
		ECrowdyReplicationDistance ReplicationDistance,
		const FGuid& InstigatorID,
		const T& EventPayload,
		ECrowdyTarget Target = ECrowdyTarget::Everyone,
		const FGuid& TargetID = FGuid(),
		bool bAsync = false)
	{
		DispatchGameEvent_Internal(ChunkX, ChunkY, ChunkZ, DecayRate, ReplicationDistance, InstigatorID,
			FInstancedStruct::Make<T>(EventPayload), Target, TargetID, bAsync);
	}

	/** Shared implementation called by the template overload and the custom thunk. */
	void DispatchGameEvent_Internal(int64 ChunkX, int64 ChunkY, int64 ChunkZ,
	                                ECrowdyDecayRate DecayRate, ECrowdyReplicationDistance ReplicationDistance,
	                                const FGuid& InstigatorID, FInstancedStruct EventPayload,
	                                ECrowdyTarget Target, const FGuid& TargetID, bool bAsync);

	/**
	 * The whole of putting one game event on the wire, from a BORROWED view of the payload. Every other
	 * entry point ends here, including the FInstancedStruct one above, which owns the value and optionally
	 * defers before calling this; so there is a single send and a single description of the frame.
	 *
	 * The view is read during the call only, which is why this takes no bAsync: deferring it would outlive
	 * the value it points at. A caller that needs to defer owns the payload and uses the overload above.
	 */
	void DispatchGameEventView_Internal(int64 ChunkX, int64 ChunkY, int64 ChunkZ,
	                                    ECrowdyDecayRate DecayRate, ECrowdyReplicationDistance ReplicationDistance,
	                                    const FGuid& InstigatorID, const UScriptStruct* PayloadStruct,
	                                    const void* PayloadMemory, ECrowdyTarget Target, const FGuid& TargetID);

	/** Actor-to-actor send (SINGLE_ACTOR_MESSAGE): same payload as a game event, but the server
	 *  delivers it only to the client that owns TargetActorID. UUID = TargetActorID, chunk = the
	 *  target's chunk; distance/decay are unused. */
	void DispatchSingleActorMessage_Internal(int64 ChunkX, int64 ChunkY, int64 ChunkZ,
	                                          const FCrowdyActorId& TargetActorID, FInstancedStruct EventPayload, bool bAsync);

	/**
	 * Subscribing to inbound messages from outside this plugin.
	 *
	 * These forward to the message router. Each returns a handle whose lifetime is the subscription's:
	 * keep it as a member of the object whose state the callback touches, and let it be destroyed with
	 * that object. Releasing it, or destroying it, stops delivery immediately.
	 *
	 * A returned handle is invalid when the router does not exist yet, which is the case before this
	 * subsystem has initialised. Subscribing that early is a mistake rather than something to retry.
	 */
	FCrowdyServiceRegistry* GetServiceRegistry() const { return ServiceRegistry; }

	FCrowdySubscription Subscribe(TConstArrayView<FCrowdySubscriptionKey> Keys,
		const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const;

	FCrowdySubscription SubscribeToEventPayload(const UScriptStruct* PayloadStruct,
		const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const;

	FCrowdySubscription SubscribeToEventPayload(FCrowdyTypeID TypeID,
		const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const;

	FCrowdySubscription SubscribeToActorUpdatePayload(const UScriptStruct* PayloadStruct,
		const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const;

	FCrowdySubscription SubscribeToActorUpdatePayload(FCrowdyTypeID TypeID,
		const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const;

	FCrowdySubscription SubscribeToAllPayloads(ECrowdyPayloadCategory Category,
		const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const;

	FCrowdySubscription SubscribeToOpcode(ECrowdyMessageType MessageType,
		const FCrowdySubscriptionOptions& Options, FCrowdyDeliveryHandler Handler) const;

	template <typename TMessage>
	FCrowdySubscription SubscribeToOpcode(ECrowdyMessageType MessageType,
		const FCrowdySubscriptionOptions& Options,
		TFunction<void(const TMessage&, const FCrowdyDelivery&)> Handler) const
	{
		if (!ServiceRegistry)
		{
			WarnNoRegistry(Options.SubscriberName);
			return FCrowdySubscription();
		}

		return ServiceRegistry->SubscribeToOpcode<TMessage>(MessageType, Options, MoveTemp(Handler));
	}
	
	void SendMessage(const ICrowdyMessage& Message) const;

#if WITH_DEV_AUTOMATION_TESTS
	/** Binds the sign-in forwarding on an authentication subsystem built outside a subsystem collection. */
	void BindAuthenticationForTest(UCrowdyAuthentication* Auth) { BindAuthentication(Auth); }

	void SetGameSessionForTest(UCrowdyGameSession* InGameSession) { GameSession = InGameSession; }

	/** Stands in for the game instance's subsystems on an SDK subsystem built outside a collection. */
	void SetSignInCollaboratorsForTest(UCrowdyAuthentication* Auth, UCrowdyActorOwners* ActorOwners, UCrowdyUDPSubsystem* Udp);

	/** The Studio agent Logout hands the sign-out to, for one built outside a subsystem collection. */
	void SetStudioAgentForTest(UCrowdyStudioAgent* Agent);

	/** What the replication subsystem's OnConnectFailed, which Initialize binds, hands this subsystem. */
	void HandleConnectFailedForTest(const FCrowdyCppAssignmentFailure& Why) { HandleConnectFailed(Why); }

	/** What the UDP subsystem's connection-up signal, which Initialize binds, does here. */
	void HandleConnectedForTest() { OnUDPConnectionSuccessful(); }

	/** How long a reconnect after this failure waits, in seconds; 0 reconnects at once. */
	static float GetReconnectDelaySecondsForTest(const FCrowdyConnectFailure& Failure) { return ReconnectDelaySeconds(Failure); }
#endif

private:
#if WITH_DEV_AUTOMATION_TESTS
	TWeakObjectPtr<UCrowdyStudioAgent> StudioAgentForTest;
#endif

	void BindAuthentication(UCrowdyAuthentication* Auth);

	UCrowdyAuthentication* ResolveAuthentication() const;
	UCrowdyActorOwners* ResolveActorOwners() const;

	/** Whether the realtime connection may open now: signed in, with the sign-in's actor record answered. */
	bool CanOpenConnection() const;

	/** Request UDP Access past its sign-in gate, for a sign-in whose actor record has just answered. */
	void OpenUDPAccess() const;

	/** Stops the connection monitor's reconnect attempts, which would close and reopen a new sign-in's connection. */
	void StopReconnecting() const;

	bool bWarnedUnrecordedSignIn = false;

#if WITH_DEV_AUTOMATION_TESTS
	TWeakObjectPtr<UCrowdyAuthentication> AuthForTest;
	TWeakObjectPtr<UCrowdyActorOwners> ActorOwnersForTest;
#endif

	/** Kept out of line so the templated overload above does not pull the log category into every consumer. */
	static void WarnNoRegistry(FName SubscriberName);

	/**
	 * Builds one actor update and sends it. Split out of DispatchActorUpdate so the synchronous caller reaches
	 * it through references rather than through the deferring lambda's copies, which is what makes the id and
	 * the payload a contract: both are read in place, so both must outlive the call and stay unmutated in it.
	 */
	void BuildAndSendActorUpdate(const int64 ChunkX, const int64 ChunkY, const int64 ChunkZ,
	                             const ECrowdyDecayRate DecayRate, const ECrowdyReplicationDistance ReplicationDistance,
	                             const FString& InstigatorID, const FInstancedStruct& ActorStatePayload,
	                             FCrowdyClassID ClassID, TConstArrayView<uint8> Extras);

	UPROPERTY()
	UCrowdyWorkerThreadsSubsystem* WorkerThreadsSubsystem;

	UPROPERTY()
	UCrowdyGameSession* GameSession;
	
	UPROPERTY()
	UCrowdyUDPSubsystem* UdpSubsystem;
	
	UPROPERTY()
	UCrowdyPersistenceSubsystem* PersistenceSubsystem;

	// UDP Messaging
	FCrowdyServiceRegistry* ServiceRegistry;
	FCrowdyMessageParser* Parser;

	/** The ping test response (GENERIC_SPATIAL_1). Released automatically on teardown. */
	FCrowdySubscription PingResponseSubscription;

	FTimerHandle PingMessageTimerHandle;

	// No player input for crowdy.net.idlequietseconds: the ping and the keyframe heartbeat stop so the server can release the session.
	bool bLocalPlayerIdle = false;
	// A fresh connection counts as activity, so a player who has not touched an input yet is not idle from the first tick.
	double LastConnectedSeconds = 0.0;
	FTSTicker::FDelegateHandle IdleWatchHandle;
	FTSTicker::FDelegateHandle ReconnectHandle;
	bool UpdateLocalPlayerIdle(float DeltaTime);
	bool bIsRegistered = false;

	UFUNCTION()
	void HandleAuthLogin(FCrowdyAuthResult Result);

	UFUNCTION()
	void HandleAuthRegister(FCrowdyAuthResult Result);

	/** Opens the realtime connection once this sign-in's actor record has answered. */
	void ConnectOnceRecorded() const;

	/** The channels whose voice a player joined are theirs, so another account signed in on this game instance starts with none. */
	void LeaveChannelVoiceOfAnotherUser();

	/** Called by UCrowdyAuthentication::OnLoginFailed to forward failure on OnLogin. */
	UFUNCTION()
	void HandleAuthLoginFailed(FString Message);

	/** Called by UCrowdyAuthentication::OnRegisterFailed to forward failure on OnRegister. */
	UFUNCTION()
	void HandleAuthRegisterFailed(FString Message);

	/** Called by UCrowdyAuthentication::OnSessionRestored requests UDP access with
	 *  the re-minted app token and forwards success on OnLogin. */
	UFUNCTION()
	void HandleAuthSessionRestored(FCrowdyAuthResult Result);

	/** Called by UCrowdyAuthentication::OnSessionRestoreFailed to forward failure on OnLogin. */
	UFUNCTION()
	void HandleAuthSessionRestoreFailed(FString Message);

	/** Called by UCrowdyAuthentication::OnAppTokenRefreshed after a token rotation
	 *  re-requests UDP access so the new app token re-assigns the Buddy session. */
	UFUNCTION()
	void HandleAppTokenRefreshed();

	/** Routed (game thread) from the UDP message parser on TOKEN_EXPIRED (error 32);
	 *  asks Authentication to re-mint and re-assign. */
	void HandleTokenExpired();
	
	/** Reports a gate-kept endpoint (the app is full) on OnUDPAddressNotify. Any other endpoint is ignored here.
	 *  Game thread only: it broadcasts on the caller's stack. */
	void HandleUDPAddressNotify(const FCrowdyUDPEndpoint& Endpoint);

	/**
	 * Build and open the routed replication connection, which assigns its own server rather than being handed an
	 * endpoint. Answers through FailUDPAccess when it cannot be opened at all; the outcome of an attempt that does
	 * start arrives later as a connection state change.
	 */
	void OpenRoutedConnection();

	/** The timers a live connection needs, whichever transport carries it. Safe to call again on a reconnect,
	 *  and safe from any thread: each timer registration runs inline on the game thread and is dispatched to
	 *  it otherwise. */
	void StartConnectedSessionWork();

	/** Answers a UDP access request that cannot succeed. Moves the connection out of Connecting so it cannot
	 *  stick there, then reports the failure on OnUDPAddressNotify. Game thread only: it broadcasts on the
	 *  caller's stack, so the game hears the outcomes of a connection attempt in the order they happened. */
	void FailUDPAccess(const FString& Reason) const;

	/** Records why a connection attempt failed and fires OnConnectFailed with it. */
	void HandleConnectFailed(const FCrowdyCppAssignmentFailure& Why);
	void NoteConnectFailed(const FCrowdyConnectFailure& Failure);

	FCrowdyConnectFailure LastConnectFailure;

	/** Answers a version query that cannot succeed, with empty versions, so a caller waiting on OnVersionInfo
	 *  is never left without an answer. */
	void FailVersionInfo(const FString& Reason) const;

	/** Answers a teleport check that cannot succeed by denying it, so a caller waiting on OnTeleportPermission
	 *  is never left without an answer. */
	void FailTeleportPermission(const FString& Reason) const;

	/** The current map's voice chat, bound to this subsystem; warns once and answers null when there is none. */
	UVoiceChatSubsystem* ResolveVoiceChat();
	static int32 MapVoiceDistance(const UWorld* World);

	/** Moves the voice events and settings onto the given map's voice chat. */
	void BindVoiceChat(UVoiceChatSubsystem* VoiceChat);

	void HandlePostWorldInitialization(UWorld* World, FWorldInitializationValues Values);
	void HandleVoiceMicStateChanged(ECrowdyVoiceMicState State);
	void HandleVoiceSpeakerTalking(const FString& SpeakerUuid, bool bTalking);
	void HandleVoiceChannelSpeakerTalking(int64 ChannelId, const FString& SpeakerUuid, bool bTalking);

	// Voice chat lives in each map; its settings live here so they carry over to the next one.
	TWeakObjectPtr<UVoiceChatSubsystem> BoundVoiceChat;
	FDelegateHandle VoiceMicStateHandle;
	FDelegateHandle VoiceTalkingHandle;
	FDelegateHandle VoiceChannelTalkingHandle;
	FDelegateHandle PostWorldInitHandle;
	FCrowdyVoiceSettings VoiceSettings;

	// An in-range value, so the first out-of-range request always warns.
	float LastWarnedVoiceTimeoutSeconds = FCrowdyVoiceSettings::MinStreamTimeoutSeconds;
	ECrowdyVoiceMicState RelayedVoiceMicState = ECrowdyVoiceMicState::Off;
	bool bWarnedNoVoiceChat = false;

	bool TryLoadConfiguration();

	UFUNCTION()
	void OnUDPTimeout();
	bool ReconnectWhenDue(float DeltaTime);
	static float ReconnectDelaySeconds(const FCrowdyConnectFailure& Failure);

	UFUNCTION()
	void OnUDPInactive();

	UFUNCTION()
	void OnUDPConnectionSuccessful();

	UFUNCTION()
	void SendPingTestMessage();

	/** Subscribes PingResponseSubscription if it is not already live. Safe to call more than once. */
	void EnsurePingResponseSubscription();
};
