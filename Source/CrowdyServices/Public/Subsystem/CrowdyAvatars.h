#pragma once

#include "CoreMinimal.h"
#include "Engine/LatentActionManager.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Queries/Data/Avatar/Types/FCrowdyAvatar.h"
#include "Queries/Data/Avatar/Types/FCrowdyAppAvatarState.h"
#include "Queries/Data/Avatar/Types/FCrowdyAvatarError.h"
#include "CrowdyAvatars.generated.h"

class FJsonObject;

DECLARE_DYNAMIC_DELEGATE_OneParam(FOnAvatarSuccess, FCrowdyAvatar, Avatar);

DECLARE_DYNAMIC_DELEGATE_OneParam(FOnAvatarsSuccess, const TArray<FCrowdyAvatar>&, Avatars);

DECLARE_DYNAMIC_DELEGATE_OneParam(FOnAppStateSuccess, FCrowdyAppAvatarState, AppState);

DECLARE_DYNAMIC_DELEGATE_OneParam(FOnAppStatesSuccess, const TArray<FCrowdyAppAvatarState>&, AppStates);

DECLARE_DYNAMIC_DELEGATE(FOnAvatarVoidSuccess);

DECLARE_DYNAMIC_DELEGATE_TwoParams(FOnAvatarError, FCrowdyAvatarError, Error, FString, Message);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnMyAvatarsCacheChanged, const TArray<FCrowdyAvatar>&, Avatars);

UCLASS()
class CROWDYSERVICES_API UCrowdyAvatars : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	UPROPERTY(BlueprintAssignable, Category = "Crowdy SDK|Avatars")
	FOnMyAvatarsCacheChanged OnMyAvatarsCacheChanged;

	UFUNCTION(BlueprintCallable, BlueprintPure, Category = "Crowdy SDK|Avatars|Cache")
	bool HasCachedAvatars() const { return bCachePopulated; }

	UFUNCTION(BlueprintCallable, BlueprintPure, Category = "Crowdy SDK|Avatars|Cache")
	TArray<FCrowdyAvatar> GetCachedMyAvatars() const { return CachedMyAvatars; }

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Cache")
	bool GetMyAvatarById(int64 AvatarId, FCrowdyAvatar& OutAvatar) const;

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Queries|Avatar")
	void GetMyAvatars(FOnAvatarsSuccess OnSuccess, FOnAvatarError OnError);

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Queries|Avatar")
	void GetAvatar(int64 AvatarId, FOnAvatarSuccess OnSuccess, FOnAvatarError OnError);

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Queries|Avatar")
	void GetUserAvatars(int64 UserId, FOnAvatarsSuccess OnSuccess, FOnAvatarError OnError);

	/** AppId is resolved from project settings. An avatar with no state for this app yet succeeds with an empty RawState. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Queries|State")
	void GetAvatarAppState(int64 AvatarId, FOnAppStateSuccess OnSuccess, FOnAvatarError OnError);

	/** Batch-reads per-avatar app state for many avatars. AppId from project settings. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Queries|State")
	void GetAvatarAppStates(const TArray<int64>& AvatarIds, FOnAppStatesSuccess OnSuccess, FOnAvatarError OnError);

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Mutations|Avatar")
	void CreateAvatar(const FString& Name, FOnAvatarSuccess OnSuccess, FOnAvatarError OnError);

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Mutations|Avatar")
	void UpdateAvatar(int64 AvatarId, const FString& Name, FOnAvatarSuccess OnSuccess, FOnAvatarError OnError);

	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Mutations|Avatar")
	void DeleteAvatar(int64 AvatarId, FOnAvatarVoidSuccess OnSuccess, FOnAvatarError OnError);

	/** Updates only publicState; privateState is untouched on the server. State must be base64-encoded. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Mutations|State")
	void UpdatePublicAvatarState(int64 AvatarId, const FString& PublicState,
	                             FOnAvatarSuccess OnSuccess, FOnAvatarError OnError);

	/** Updates only privateState; publicState is untouched on the server. State must be base64-encoded. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Mutations|State")
	void UpdatePrivateAvatarState(int64 AvatarId, const FString& PrivateState,
	                              FOnAvatarSuccess OnSuccess, FOnAvatarError OnError);

	/** Updates both public and private state atomically. Prefer the separate methods when only one field changes. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Mutations|State")
	void UpdateAvatarState(int64 AvatarId, const FString& PublicState, const FString& PrivateState,
	                       FOnAvatarSuccess OnSuccess, FOnAvatarError OnError);

	/** Replaces this app's state for the avatar. AppId comes from project settings. */
	UFUNCTION(BlueprintCallable, Category = "Crowdy SDK|Avatars|Mutations|State")
	void UpdateAvatarAppState(int64 AvatarId, const FString& State,
	                          FOnAppStateSuccess OnSuccess, FOnAvatarError OnError);

	/** Serializes State to a base64 string for use as avatar state. Avatar state may hold only numbers, booleans, enums, strings and structs of those; a Date Time or Timespan counts as a number, and a flags enum is refused. Any other type returns an empty string. */
	UFUNCTION(BlueprintCallable, CustomThunk,
		meta=(CustomStructureParam="State"),
		Category="Crowdy SDK|Avatars|State", DisplayName="Serialize Struct to Avatar State")
	static FString SerializeToAvatarState(const int32& State);
	DECLARE_FUNCTION(execSerializeToAvatarState);

	/** Deserializes a base64 avatar state string into OutStruct. Avatar state may hold only numbers, booleans, enums, strings and structs of those; a Date Time or Timespan counts as a number, and a flags enum is refused. Returns false, leaving OutStruct unchanged, for any other type or a state that does not decode into exactly this type. An enum value this build does not declare reads as the enum's None value if it has one, otherwise its MAX value. */
	UFUNCTION(BlueprintCallable, CustomThunk,
		meta=(CustomStructureParam="OutStruct"),
		Category="Crowdy SDK|Avatars|State", DisplayName="Deserialize Avatar State to Struct")
	static bool DeserializeFromAvatarState(const FString& State, int32& OutStruct);
	DECLARE_FUNCTION(execDeserializeFromAvatarState);

	/** Fetches this app's per-avatar state and deserializes it into OutState. Avatar state may hold only numbers, booleans, enums, strings and structs of those; a Date Time or Timespan counts as a number, and a flags enum is refused. Any other type is a failure. Branch on bSuccess; with no state yet it is true and OutState is the type's default; a state that does not decode is a failure. An enum value this build does not declare reads as the enum's None value if it has one, otherwise its MAX value. */
	UFUNCTION(BlueprintCallable, CustomThunk,
		meta=(Latent, LatentInfo="LatentInfo", CustomStructureParam="OutState", WorldContext="WorldContextObject"),
		Category="Crowdy SDK|Avatars|State", DisplayName="Get Avatar App State As")
	void GetAvatarAppStateAs(UObject* WorldContextObject, FLatentActionInfo LatentInfo, int64 AvatarId, int32& OutState,
	                         bool& bSuccess, FCrowdyAvatarError& OutError);
	DECLARE_FUNCTION(execGetAvatarAppStateAs);

	/** Serializes State and sets it as this app's per-avatar state. Avatar state may hold only numbers, booleans, enums, strings and structs of those; a Date Time or Timespan counts as a number, and a flags enum is refused. Any other type is a failure and nothing is sent. Branch on bSuccess. */
	UFUNCTION(BlueprintCallable, CustomThunk,
		meta=(Latent, LatentInfo="LatentInfo", CustomStructureParam="State", WorldContext="WorldContextObject"),
		Category="Crowdy SDK|Avatars|State", DisplayName="Set Avatar App State As")
	void SetAvatarAppStateAs(UObject* WorldContextObject, FLatentActionInfo LatentInfo, int64 AvatarId,
	                         const int32& State, bool& bSuccess, FCrowdyAvatarError& OutError);
	DECLARE_FUNCTION(execSetAvatarAppStateAs);

#if WITH_DEV_AUTOMATION_TESTS
	int64 GetAppIdForTest() const { return GetAppId(); }
#endif

private:
	TArray<FCrowdyAvatar> CachedMyAvatars;
	bool bCachePopulated = false;

	/**
	 * Marks this subsystem's usable lifetime. Every completion handed to the shared API client holds it weakly, so
	 * a request still in flight at teardown lands on nothing rather than on a subsystem whose state has been
	 * cleared.
	 */
	TSharedPtr<uint8> LiveSessionToken;

	int64 GetAppId() const;

	/**
	 * The one state mutation behind the public-only, private-only and both-at-once entry points. Input carries
	 * whichever of the two state fields the caller is changing; a field it omits is left alone on the server.
	 */
	void DispatchAvatarStateUpdate(int64 AvatarId, const TSharedPtr<FJsonObject>& Input,
	                               FOnAvatarSuccess OnSuccess, FOnAvatarError OnError);

	/** The appId / avatarId pair every per-app state call is keyed by, plus the state itself for the write. */
	static TSharedPtr<FJsonObject> BuildAppStateVariables(int64 AppId, int64 AvatarId,
	                                                      const TOptional<FString>& State = TOptional<FString>());
};
