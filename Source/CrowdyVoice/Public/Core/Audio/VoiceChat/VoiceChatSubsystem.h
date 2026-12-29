#pragma once

#include "CoreMinimal.h"
#include "Core/Audio/VoiceChat/CrowdyChannelVoiceMode.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceBusSend.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceDeveloperSettings.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceInputDevice.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceMicState.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceSettings.h"
#include "Sound/SoundAttenuation.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceStats.h"
#include "Core/UDP/Subscription/FCrowdySubscription.h"
#include "Serialization/CrowdyActorId.h"
#include "Subsystems/WorldSubsystem.h"
#include "Templates/PimplPtr.h"
#include "VoiceChatSubsystem.generated.h"

class ICrowdyVoiceMicDevice;
class UAudioBus;
class UAudioComponent;
class UCrowdyGameSession;
class UCrowdySDKBridgeSubsystem;
class USoundWaveProcedural;
struct FActorLeftNotification;
struct FChannelAudioNotification;
struct FClientAudioNotification;
struct FCrowdyVoiceRuntime;

DECLARE_MULTICAST_DELEGATE_OneParam(FOnCrowdyVoiceMicStateChanged, ECrowdyVoiceMicState /*State*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnCrowdyVoiceSpeakerTalking, const FString& /*SpeakerUuid*/, bool /*bTalking*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnCrowdyChannelVoiceTalking, int64 /*ChannelId*/, const FString& /*SpeakerUuid*/, bool /*bTalking*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnCrowdyLocalVoiceFrame, TConstArrayView<int16> /*Frame*/, bool /*bLast*/);

/** One remote speaker's playback: a procedural wave fed with decoded voice, played by an audio component that is 2D or follows the speaker. */
USTRUCT()
struct FCrowdyVoiceSpeakerStream
{
	GENERATED_BODY()

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> Component;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> Wave;

	int32 SampleRate = 0;

	/** Directional channel voice only: whether the speaker was last placed in the world, so it plays panned rather than centred. */
	bool bPlaced = false;

	/** Directional channel voice only: switching between panned and centred restarts the sound, so it happens at most once a second. */
	int64 NextSwitchMs = 0;

	/** Heard only through its channel's bus send, so never placed and never restarted to switch panning. */
	bool bBusOnly = false;

	/** Spatial voice with a Raised Voice Attenuation only: whether it plays with that attenuation, as the speaker's voice reaches past the map's voice distance. */
	bool bRaised = false;
};

/**
 * Voice chat for one game world: captures the local microphone, sends it in the voice packet format the
 * CrowdyJS and CrowdyCPP SDKs share, and plays every other player's voice.
 *
 * Everything but the microphone callback runs on the game thread in Tick, and everything it creates ends
 * with the world. Blueprints reach it through the Crowdy SDK subsystem, which keeps its settings and
 * bindings across map changes.
 */
UCLASS()
class CROWDYVOICE_API UVoiceChatSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return true; }

	/** Opens the microphone and sends your voice; does nothing while it is already starting or capturing. */
	void StartVoiceChat();

	/** Closes the microphone, first sending what was captured so listeners see you stop talking. */
	void StopVoiceChat();

	/** Plays other players' voices. */
	void PlayVoiceChat();

	/** Stops playing other players' voices; talking events keep arriving. */
	void MuteVoiceChat();

	/** How long a player may be silent before their stream is released. */
	void SetStreamTimeoutThreshold(float InSeconds);

	/** Plays your own voice back to you, as the server returns it. */
	void SetOwnerEcho(bool bEnable);

	/** How far your voice reaches, in chunks around the chunk your pawn stands in: 0 is that chunk only, 8 the farthest the server relays. */
	void SetDistance(int32 Chunks);
	int32 GetDistance() const { return DistanceChunks; }

	/** This map's own voice distance, in chunks: a speaker whose voice reaches farther plays with the Raised Voice Attenuation. Set by the Crowdy SDK subsystem. */
	void SetMapDistance(int32 Chunks);
	int32 GetMapDistance() const { return MapDistanceChunks; }

	/**
	 * Sends Samples, 48 kHz mono, as your voice, through the same silence gate, encoder and send path as the microphone.
	 * Push in real time, about 960 samples every 20 ms: a larger push is sent at once. Refused, answering false, while
	 * the microphone is starting or capturing, and in a world with no voice chat.
	 */
	bool FeedVoicePcm(TConstArrayView<int16> Samples);

	/** Ends the talk spurt Feed Voice Pcm started, so listeners see you stop talking. */
	void EndVoiceFeed();

	ECrowdyVoiceMicState GetMicState() const;
	bool IsCapturing() const { return GetMicState() == ECrowdyVoiceMicState::Capturing; }

	/** The microphones this machine has now; empty where audio capture is not available. Game thread only; asks the OS each call. */
	static TArray<FCrowdyVoiceInputDevice> GetInputDevices();

	/** Captures from the microphone with this Id, or the OS default when empty; one that is open moves at once. A chosen microphone that is missing reads No Device until it is back, never replaced by another. */
	void SetInputDevice(const FString& DeviceId);
	FString GetInputDevice() const;

	/** Multiplies every voice this world plays, spatial and channel, with each user's and channel's own volume: 1 as received, 0 silent. */
	void SetPlaybackVolume(float Volume);
	float GetPlaybackVolume() const { return PlaybackVolume; }
	bool IsPlaying() const;

	/** What this world's voice chat has sent, received and played; the concealed, malformed and speaker counts refresh each tick. */
	const FCrowdyVoiceStats& GetStats() const { return Stats; }

	/** Game thread. Also fires from Deinitialize when the world ends with the microphone open. */
	FOnCrowdyVoiceMicStateChanged OnMicStateChanged;

	/** Game thread. A speaker is the sender's actor id as text, where letter case matters: compare To Guid of it, or Get Speaker User Id. Fires for spatial voice only. */
	FOnCrowdyVoiceSpeakerTalking OnSpeakerTalking;

	/** Game thread. A speaker talking on a channel whose voice you joined; the same player can talk spatially at the same time. */
	FOnCrowdyChannelVoiceTalking OnChannelSpeakerTalking;

	/** Game thread, after the call or tick that sent it. Each frame of your voice that went out, from the microphone or Feed Voice Pcm: 48 kHz mono, 960 samples; bLast ends the talk spurt. Never feed a frame back from it. */
	FOnCrowdyLocalVoiceFrame OnLocalVoiceFrame;

	/** Joins ChannelId's voice in Mode while bOn, or changes the mode of one already joined. A channel whose voice you have not joined is never played. */
	void SetChannelVoice(int64 ChannelId, bool bOn, ECrowdyChannelVoiceMode Mode = ECrowdyChannelVoiceMode::Talk);
	bool IsChannelVoiceOn(int64 ChannelId) const { return VoiceChannels.Contains(ChannelId); }

	/** Listen for a channel whose voice you have not joined. */
	ECrowdyChannelVoiceMode GetChannelVoiceMode(int64 ChannelId) const;

	/** Whether your voice also goes to the players near you; on by default. Channel voice is unaffected. */
	void SetSpatialVoiceEnabled(bool bEnabled) { bSpatialVoice = bEnabled; }
	bool IsSpatialVoiceEnabled() const { return bSpatialVoice; }

	/** A muted channel's voice is not decoded or played and takes no speaker place. */
	void SetChannelMuted(int64 ChannelId, bool bMuted);
	bool IsChannelMuted(int64 ChannelId) const { return MutedChannels.Contains(ChannelId); }

	/** 1 is as received, 0 silent, up to 4; multiplies the speaker's own volume. */
	void SetChannelVolume(int64 ChannelId, float Volume);
	float GetChannelVolume(int64 ChannelId) const;

	/** Copies ChannelId's received voice to Bus at SendLevel, 0 to 1, after its mutes and volumes; with bOutputToBusOnly it plays only there. A null Bus clears it. A change reopens playing streams on their next frame. */
	void SetChannelBusSend(int64 ChannelId, UAudioBus* Bus, float SendLevel = 1.0f, bool bOutputToBusOnly = false);
	const FCrowdyVoiceBusSend* FindChannelBusSend(int64 ChannelId) const { return ChannelBusSends.Find(ChannelId); }

	/** The text a speaker's stream is kept under: its actor id, or its entity id's digits when the id is hex not in uppercase. The talking events carry the actor id itself. */
	static FString SpeakerKeyOf(const FString& SpeakerUuid);

	/** The key a channel speaker's stream plays under, the form CrowdyJS uses: "<ChannelId>:<SpeakerUuid>". */
	static FString ChannelStreamKey(int64 ChannelId, const FString& SpeakerUuid);

	/** Where a speaker's character is drawn on this client, for spatial playback and for hearing the nearest speakers; false when it is not drawn. Set by the Crowdy SDK subsystem. */
	TFunction<bool(const FGuid& SpeakerId, FVector& OutLocation)> LocateSpeaker;

	/** Looks up the user a speaker's actor id belongs to and answers once, with 0 when it is not known. Set by the Crowdy SDK subsystem. */
	TFunction<void(const FString& SpeakerUuid, TFunction<void(int64 UserId)> OnResolved)> ResolveSpeakerUser;

	/** A muted user's voice is not played or decoded and takes no speaker place. While any user is muted, a new speaker waits up to UserLookupHoldMs for their user to be known. */
	void SetUserMuted(int64 UserId, bool bMuted);
	bool IsUserMuted(int64 UserId) const { return MutedUsers.Contains(UserId); }

	/** As SetUserMuted, for the user's spatial voice only; their channel voice still plays. */
	void SetUserSpatialMuted(int64 UserId, bool bMuted);
	bool IsUserSpatialMuted(int64 UserId) const { return SpatialMutedUsers.Contains(UserId); }

	/** 1 is as received, 0 silent, up to 4. */
	void SetUserVolume(int64 UserId, float Volume);
	float GetUserVolume(int64 UserId) const;

	/** The user a speaker's actor id belongs to, heard spatially or on a channel; 0 until it is known. */
	int64 GetSpeakerUserId(const FString& SpeakerUuid) const;

	static constexpr int64 UserLookupHoldMs = 1500;
	static constexpr float MaxUserVolume = 4.0f;
	/** How long a speaker stays raised after their last packet sent past the map's distance, so a voice heard across a chunk border does not keep switching. */
	static constexpr int64 RaisedHoldMs = 1000;

	/** Whether a speaker's packets play: never a muted user's, and with anyone muted, not an unknown speaker's until the lookup answers or UserLookupHoldMs passes from when they were first heard. */
	static bool AdmitsSpeaker(int64 UserId, const TSet<int64>& Muted, bool bAnswered, int64 SinceFirstSeenMs);

	/** How a channel stream ranks for a speaker place, as a squared distance: a known player's ahead of every spatial speaker, one with no user behind every one, so made-up ids only fill free places. */
	static float ChannelStreamRank(int64 UserId);

private:
	friend struct FCrowdyVoiceRuntime;

	/** What is known about one remote stream, heard or not: a speaker's spatial voice, or their voice on one channel. */
	struct FSpeakerInfo
	{
		FGuid Id;
		/** The speaker's own id as the server knows it, which the key need not be. */
		FString Uuid;
		FVector FallbackLocation = FVector::ZeroVector;
		int64 UserId = 0;
		/** 0 for spatial voice. */
		int64 ChannelId = 0;
		int64 FirstSeenMs = 0;
		int64 LastSeenMs = 0;
		int64 RetryAtMs = 0;
		/** Spatial voice only: the speaker stays raised until then. */
		int64 RaisedUntilMs = 0;
		/** Spatial voice only: at least how far, in chunks, the speaker's last packet was sent. */
		uint8 Distance = 0;
		bool bAsking = false;
		bool bAnswered = false;
		/** Spatial voice only: whether the speaker plays with the Raised Voice Attenuation. */
		bool bRaised = false;
	};

	// A peer can send under any number of fresh actor ids, so lookups and tracked speakers are both bounded.
	static constexpr double LookupsPerSecond = 10.0;
	static constexpr double LookupBurst = 20.0;
	static constexpr int64 LookupRetryMs = 10000;
	static constexpr int32 MaxSpeakerInfos = 256;

	bool TakeLookup(int64 NowMs);
	FSpeakerInfo* TrackSpeaker(const FString& SpeakerKey, const FString& SpeakerUuid, int64 NowMs, int64 ChannelId = 0);
	bool IsSpeakerHeard(const FString& SpeakerKey) const;
	int64 KnownUserOf(const FGuid& SpeakerId) const;
	bool TalksOnAnyChannel() const;
	bool EvictOldestUnheardInfo();

#if WITH_DEV_AUTOMATION_TESTS
public:
	/** Tracks SpeakerKey as a packet from it would, for a test with no world; false when the table could not take it. */
	bool TrackSpeakerForTest(const FString& SpeakerKey, const int64 NowMs, const int64 ChannelId = 0) { return TrackForTest(SpeakerKey, NowMs, ChannelId) != nullptr; }
	FSpeakerInfo* TrackForTest(const FString& SpeakerKey, int64 NowMs, int64 ChannelId);
	/** Whose ids the talking events waiting to be broadcast would carry. */
	TArray<FString> WaitingTalkersForTest() const;
	bool IsSpeakerTrackedForTest(const FString& SpeakerKey) const { return SpeakerInfos.Contains(SpeakerKey); }
	/** The actor id a tracked stream looks its user up by; invalid when it has none. */
	FGuid TrackedSpeakerIdForTest(const FString& SpeakerKey) const { const FSpeakerInfo* Info = SpeakerInfos.Find(SpeakerKey); return Info ? Info->Id : FGuid(); }
	/** Tracks and admits SpeakerKey as a packet from it would, asking Resolve Speaker User; whether it would play. */
	bool AdmitSpeakerForTest(const FString& SpeakerKey, const int64 NowMs, const int64 ChannelId = 0) { FSpeakerInfo* Info = TrackForTest(SpeakerKey, NowMs, ChannelId); return Info && AdmitSpeaker(SpeakerKey, *Info, NowMs); }
	int64 TrackedUserIdForTest(const FString& SpeakerKey) const { const FSpeakerInfo* Info = SpeakerInfos.Find(SpeakerKey); return Info ? Info->UserId : 0; }
	/** The volume a tracked stream would play at; 0 when it is not tracked. */
	float SpeakerVolumeForTest(const FString& SpeakerKey) const { const FSpeakerInfo* Info = SpeakerInfos.Find(SpeakerKey); return Info ? SpeakerVolume(*Info) : 0.0f; }
	/** Where a tracked channel stream would be placed; false when it would play centred. */
	bool LocateChannelSpeakerForTest(const FString& SpeakerKey, FVector& OutLocation) const { const FSpeakerInfo* Info = SpeakerInfos.Find(SpeakerKey); return Info && LocateChannelSpeaker(*Info, OutLocation); }
	/** Places a tracked channel stream as a frame at NowMs would, with the directional settings; whether its component now plays panned. */
	bool PlaceChannelStreamForTest(const FString& SpeakerKey, FCrowdyVoiceSpeakerStream& Stream, int64 NowMs, bool bForce);
	/** Reads the Crowdy Voice settings as a map's voice chat does, and returns the attenuation a drawn channel speaker plays with. */
	const FSoundAttenuationSettings& ReadChannelAttenuationForTest() { ReadSettings(); return ChannelAttenuation; }
	/** Gives a test with no world the voice machinery a map's voice chat has, playing; End releases it. */
	void StartPlaybackForTest();
	void EndPlaybackForTest();
	void ReceiveChannelAudioForTest(const int64 ChannelId, const FString& SpeakerUuid, const TConstArrayView<uint8> Payload, const int64 NowMs) { ReceiveChannelAudio(ChannelId, SpeakerUuid, Payload, NowMs); }
	/** Hears a spatial packet from a tracked speaker, past the checks a received one goes through. */
	void PushSpatialAudioForTest(const FString& SpeakerUuid, TConstArrayView<uint8> Payload, int64 NowMs);
	/** Receives a spatial voice notification as one off the network is received. */
	void HandleAudioForTest(const FClientAudioNotification& Notification, int64 NowMs) { ReceiveSpatialAudio(Notification, NowMs); }
	/** Reads where InSession's player stands, as a tick does. */
	void ReadListenerChunkForTest(UCrowdyGameSession* InSession);
	/** Stands this client's player in Chunk, as a tick finds it. */
	void SetListenerChunkForTest(const FInt64Vector& Chunk) { ListenerChunk = Chunk; bHasListenerChunk = true; }
	/** Reads the Crowdy Voice settings as a map's voice chat does when it starts. */
	void ReadSettingsForTest() { ReadSettings(); }
	/** Whether an open stream plays with the Raised Voice Attenuation. */
	bool IsStreamRaisedForTest(const FString& SpeakerKey) const { const FCrowdyVoiceSpeakerStream* Stream = SpeakerStreams.Find(SpeakerKey); return Stream && Stream->bRaised; }
	/** Gives an open stream Component, as a world with an audio device would have made it. */
	void SetStreamComponentForTest(const FString& SpeakerKey, UAudioComponent* Component) { if (FCrowdyVoiceSpeakerStream* Stream = SpeakerStreams.Find(SpeakerKey)) { Stream->Component = Component; } }
	/** Plays what is due at NowMs, as a tick does. */
	void UpdatePlaybackForTest(int64 NowMs);
	/** What an open stream feeds Bus: its send level times its volume, which the engine applies before a post-effect bus send; 0 when none. */
	float BusLevelForTest(const FString& SpeakerKey, const UAudioBus* Bus) const;
	/** Whether a stream is open and plays through its usual output. */
	bool PlaysOutputForTest(const FString& SpeakerKey) const;
	static void RouteBusOnlyForTest(UAudioComponent& Component) { RouteBusOnly(Component); }
	/** Gives a test with no world the voice machinery with MicDevice as its microphone, sending through InBridge as SenderUuid; End Playback For Test releases it. */
	void StartSendingForTest(TUniquePtr<ICrowdyVoiceMicDevice> MicDevice, UCrowdyGameSession* InSession, UCrowdySDKBridgeSubsystem* InBridge, const FString& SenderUuid);
	/** Writes Samples into the open microphone as its device would; false while it is closed. */
	bool WriteMicForTest(TConstArrayView<float> Samples);
	/** Sends what the microphone captured and broadcasts, as a tick does. */
	void PumpMicForTest(int64 NowMs);
private:
#endif

	bool AdmitSpeaker(const FString& SpeakerKey, FSpeakerInfo& Info, int64 NowMs);
	void HandleSpeakerUser(const FString& SpeakerKey, int64 UserId);
	bool LocateSpeakerNow(const FSpeakerInfo& Info, FVector& OutLocation) const;
	bool LocateChannelSpeaker(const FSpeakerInfo& Info, FVector& OutLocation) const;
	void PlaceChannelStream(FCrowdyVoiceSpeakerStream& Stream, const FSpeakerInfo& Info, int64 NowMs, bool bForce);
	uint8 SentDistance(const FClientAudioNotification& Notification) const;
	void HearSpeakerDistance(const FString& SpeakerKey, FSpeakerInfo& Info, uint8 RawDistance, int64 NowMs);
	bool IsRaised(const FSpeakerInfo& Info) const { return RaisedAttenuationAsset && Info.ChannelId == 0 && Info.bRaised; }
	void ReadListenerChunk();
	void RaiseStream(FCrowdyVoiceSpeakerStream& Stream, const FString& SpeakerKey, bool bRaised);
	float SpeakerVolume(const FSpeakerInfo& Info) const;
	void ApplySpeakerVolume(const FString& SpeakerKey);
	void UpdateListenerAndStreams(int64 NowMs);
	void ReadSettings();

	void ConnectToSession();
	void HandleAudio(const FClientAudioNotification& Notification);
	void ReceiveSpatialAudio(const FClientAudioNotification& Notification, int64 NowMs);
	void HandleChannelAudio(const FChannelAudioNotification& Notification);
	void ReceiveChannelAudio(int64 ChannelId, const FString& SpeakerUuid, TConstArrayView<uint8> Payload, int64 NowMs);
	void HandleActorLeft(const FActorLeftNotification& Notification);
	void SendFrame(TConstArrayView<int16> Frame, bool bLast);
	void BroadcastChanges();

	UFUNCTION()
	void HandleOwnerUUIDUpdated(FString NewUUID);

	void OpenSpeakerStream(const FString& SpeakerKey, int32 SampleRate);
	static void RouteBusOnly(UAudioComponent& Component);
	void QueueSpeakerAudio(const FString& SpeakerKey, TConstArrayView<int16> Pcm);
	void CloseSpeakerStream(const FString& SpeakerKey);

	UPROPERTY(Transient)
	TMap<FString, FCrowdyVoiceSpeakerStream> SpeakerStreams;

	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> AttenuationAsset;

	/** Held so the objects its settings name stay loaded while ChannelAttenuation copies them. */
	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> ChannelAttenuationAsset;

	/** Held so the objects its settings name stay loaded while RaisedAttenuation copies them; null when no Raised Voice Attenuation is set. */
	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> RaisedAttenuationAsset;

	UPROPERTY(Transient)
	TMap<int64, FCrowdyVoiceBusSend> ChannelBusSends;

	TMap<FString, FSpeakerInfo> SpeakerInfos;
	TSet<int64> MutedUsers;
	TSet<int64> SpatialMutedUsers;
	TMap<int64, float> UserVolumes;
	TMap<int64, ECrowdyChannelVoiceMode> VoiceChannels;
	TSet<int64> MutedChannels;
	TMap<int64, float> ChannelVolumes;
	float PlaybackVolume = 1.0f;
	FSoundAttenuationSettings SpatialAttenuation;
	FSoundAttenuationSettings RaisedAttenuation;
	FSoundAttenuationSettings ChannelAttenuation;
	FSoundAttenuationSettings ChannelFlatAttenuation;
	FVector ListenerLocation = FVector::ZeroVector;
	float OcclusionCheckSeconds = 0.1f;
	double LookupTokens = LookupBurst;
	int64 LookupTokensAtMs = 0;
	int64 PacketsUntracked = 0;
	int64 NextInfoPruneMs = 0;
	ECrowdyVoicePlaybackMode PlaybackMode = ECrowdyVoicePlaybackMode::Flat;
	bool bDirectionalChannelVoice = false;
	bool bHasListener = false;
	bool bHasListenerChunk = false;

	TWeakObjectPtr<UCrowdySDKBridgeSubsystem> Bridge;
	TWeakObjectPtr<UCrowdyGameSession> Session;

	FCrowdySubscription AudioSubscription;
	FCrowdySubscription ChannelAudioSubscription;
	FCrowdySubscription ActorLeftSubscription;

	// Null in a world that has no game instance, which never captures or plays anything.
	TPimplPtr<FCrowdyVoiceRuntime> Runtime;

	FCrowdyActorId LocalSenderId;
	FCrowdyVoiceStats Stats;
	FInt64Vector LastPawnChunk = FInt64Vector::ZeroValue;
	FInt64Vector ListenerChunk = FInt64Vector::ZeroValue;
	int64 StreamTimeoutMs = 2000;
	int64 RestartAtMs = 0;
	int64 ArrivalRetryUntilMs = 0;
	int32 DistanceChunks = FCrowdyVoiceSettings::DefaultDistanceChunks;
	int32 MapDistanceChunks = FCrowdyVoiceSettings::DefaultDistanceChunks;
	ECrowdyVoiceMicState BroadcastMicState = ECrowdyVoiceMicState::Off;
	bool bOwnerEcho = false;
	bool bSpatialVoice = true;
	bool bHasPawnChunk = false;
	bool bWarnedEncode = false;
	bool bWarnedNoSend = false;
};
