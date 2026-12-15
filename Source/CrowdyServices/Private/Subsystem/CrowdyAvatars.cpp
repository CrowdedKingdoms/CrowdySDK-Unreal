#include "Subsystem/CrowdyAvatars.h"
#include "CrowdyAvatarAppStateRead.h"
#include "CrowdyServiceApiSupport.h"
#include "CrowdyCppClient.h"
#include "LatentActions.h"
#include "Engine/Engine.h"
#include "Engine/LatentActionManager.h"
#include "Codec/CrowdyStructCodec.h"
#include "Codec/CrowdyStructCodecInternal.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryReader.h"
#include "UObject/UnrealType.h"

using namespace CrowdyServiceApi;

namespace
{
	// The generated operation set these calls are looked up in, which is also what decides the endpoint each one
	// reaches and the bearer it carries.
	constexpr ECrowdyCppApiDomain AvatarsDomain = ECrowdyCppApiDomain::Avatars;

	constexpr const TCHAR* AvatarsLogName = TEXT("CrowdyAvatars");

	constexpr const TCHAR* PlainStateRule =
		TEXT("Avatar state may hold values, containers and structs, but no object references, text, delegates, fixed-size arrays or flags enums.");
}

bool CrowdyAvatarAppState::ReadAnswer(const FCrowdyCppJsonResult& Result, int64 AppId, int64 AvatarId,
	FCrowdyAppAvatarState& Out, FCrowdyAvatarError& OutError)
{
	const TSharedPtr<FJsonObject>* Payload = ReadPayload(Result, OutError);
	if (!Payload)
	{
		return false;
	}

	// The Application API answers null when the avatar has no row for this app yet, which is not a failure.
	if ((*Payload)->HasTypedField<EJson::Null>(TEXT("avatarAppState")))
	{
		Out = FCrowdyAppAvatarState();
		Out.AppId = AppId;
		Out.AvatarId = AvatarId;
		return true;
	}

	return ReadObject(Result, TEXT("avatarAppState"), Out, OutError);
}

void UCrowdyAvatars::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	LiveSessionToken = MakeShared<uint8>(0);
}

void UCrowdyAvatars::Deinitialize()
{
	// Released first: a completion can still arrive from the client's own pump after this point, and it must not
	// broadcast a cache change or run a Blueprint delegate while the game instance is shutting down.
	LiveSessionToken.Reset();

	Super::Deinitialize();
}

int64 UCrowdyAvatars::GetAppId() const
{
	return CrowdyServiceApi::ResolveAppId(GetGameInstance());
}

bool UCrowdyAvatars::GetMyAvatarById(int64 AvatarId, FCrowdyAvatar& OutAvatar) const
{
	for (const FCrowdyAvatar& A : CachedMyAvatars)
	{
		if (A.AvatarId == AvatarId)
		{
			OutAvatar = A;
			return true;
		}
	}
	return false;
}

void UCrowdyAvatars::GetMyAvatars(FOnAvatarsSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	TWeakObjectPtr<UCrowdyAvatars> WeakThis(this);
	Client->RunOp(AvatarsDomain, TEXT("MyAvatars"), MakeShared<FJsonObject>(),
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [WeakThis, OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			TArray<FCrowdyAvatar> Avatars;
			FCrowdyAvatarError Error;
			if (!ReadArray(Result, TEXT("myAvatars"), Avatars, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}

			if (UCrowdyAvatars* Self = WeakThis.Get())
			{
				Self->CachedMyAvatars = Avatars;
				Self->bCachePopulated = true;
				Self->OnMyAvatarsCacheChanged.Broadcast(Self->CachedMyAvatars);
			}

			OnSuccess.ExecuteIfBound(Avatars);
		}));
}

void UCrowdyAvatars::GetAvatar(int64 AvatarId, FOnAvatarSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	TSharedPtr<FJsonObject> Variables = MakeShared<FJsonObject>();
	Variables->SetStringField(TEXT("id"), BigInt(AvatarId));

	Client->RunOp(AvatarsDomain, TEXT("AvatarById"), Variables,
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			FCrowdyAvatar Avatar;
			FCrowdyAvatarError Error;
			if (!ReadObject(Result, TEXT("avatar"), Avatar, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(Avatar);
		}));
}

void UCrowdyAvatars::GetUserAvatars(int64 UserId, FOnAvatarsSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	TSharedPtr<FJsonObject> Variables = MakeShared<FJsonObject>();
	Variables->SetStringField(TEXT("userId"), BigInt(UserId));

	Client->RunOp(AvatarsDomain, TEXT("UserAvatars"), Variables,
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			TArray<FCrowdyAvatar> Avatars;
			FCrowdyAvatarError Error;
			if (!ReadArray(Result, TEXT("userAvatars"), Avatars, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(Avatars);
		}));
}

void UCrowdyAvatars::GetAvatarAppState(int64 AvatarId, FOnAppStateSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	const int64 AppId = GetAppId();
	Client->RunOp(AvatarsDomain, TEXT("AvatarAppState"), BuildAppStateVariables(AppId, AvatarId),
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError, AppId, AvatarId](FCrowdyCppJsonResult Result)
		{
			FCrowdyAppAvatarState AppState;
			FCrowdyAvatarError Error;
			if (!CrowdyAvatarAppState::ReadAnswer(Result, AppId, AvatarId, AppState, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(AppState);
		}));
}

void UCrowdyAvatars::GetAvatarAppStates(const TArray<int64>& AvatarIds, FOnAppStatesSuccess OnSuccess,
                                        FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	TSharedPtr<FJsonObject> Variables = MakeShared<FJsonObject>();
	Variables->SetStringField(TEXT("appId"), BigInt(GetAppId()));

	TArray<TSharedPtr<FJsonValue>> Ids;
	for (int64 Id : AvatarIds)
	{
		Ids.Add(MakeShared<FJsonValueString>(BigInt(Id)));
	}
	Variables->SetArrayField(TEXT("avatarIds"), Ids);

	Client->RunOp(AvatarsDomain, TEXT("AvatarAppStates"), Variables,
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			TArray<FCrowdyAppAvatarState> AppStates;
			FCrowdyAvatarError Error;
			if (!ReadArray(Result, TEXT("avatarAppStates"), AppStates, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(AppStates);
		}));
}

void UCrowdyAvatars::CreateAvatar(const FString& Name, FOnAvatarSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("name"), Name);

	Client->RunOp(AvatarsDomain, TEXT("CreateAvatar"), WrapInput(Input),
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			FCrowdyAvatar Avatar;
			FCrowdyAvatarError Error;
			if (!ReadObject(Result, TEXT("createAvatar"), Avatar, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(Avatar);
		}));
}

void UCrowdyAvatars::UpdateAvatar(int64 AvatarId, const FString& Name,
                                  FOnAvatarSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("name"), Name);

	TSharedPtr<FJsonObject> Variables = WrapInput(Input);
	Variables->SetStringField(TEXT("id"), BigInt(AvatarId));

	Client->RunOp(AvatarsDomain, TEXT("UpdateAvatar"), Variables,
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			FCrowdyAvatar Avatar;
			FCrowdyAvatarError Error;
			if (!ReadObject(Result, TEXT("updateAvatar"), Avatar, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(Avatar);
		}));
}

void UCrowdyAvatars::DeleteAvatar(int64 AvatarId, FOnAvatarVoidSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	TSharedPtr<FJsonObject> Variables = MakeShared<FJsonObject>();
	Variables->SetStringField(TEXT("id"), BigInt(AvatarId));

	Client->RunOp(AvatarsDomain, TEXT("DeleteAvatar"), Variables,
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			// The mutation answers with the row it removed, and the caller is told nothing about it. Reading it
			// anyway is what distinguishes a deletion from a null answer, which is the only way this operation
			// reports "there was nothing there" without a GraphQL error.
			FCrowdyAvatar Removed;
			FCrowdyAvatarError Error;
			if (!ReadObject(Result, TEXT("deleteAvatar"), Removed, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound();
		}));
}

void UCrowdyAvatars::UpdatePublicAvatarState(int64 AvatarId, const FString& PublicState,
                                             FOnAvatarSuccess OnSuccess, FOnAvatarError OnError)
{
	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("publicState"), PublicState);
	DispatchAvatarStateUpdate(AvatarId, Input, OnSuccess, OnError);
}

void UCrowdyAvatars::UpdatePrivateAvatarState(int64 AvatarId, const FString& PrivateState,
                                              FOnAvatarSuccess OnSuccess, FOnAvatarError OnError)
{
	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("privateState"), PrivateState);
	DispatchAvatarStateUpdate(AvatarId, Input, OnSuccess, OnError);
}

void UCrowdyAvatars::UpdateAvatarState(int64 AvatarId, const FString& PublicState,
                                       const FString& PrivateState,
                                       FOnAvatarSuccess OnSuccess, FOnAvatarError OnError)
{
	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("publicState"), PublicState);
	Input->SetStringField(TEXT("privateState"), PrivateState);
	DispatchAvatarStateUpdate(AvatarId, Input, OnSuccess, OnError);
}

void UCrowdyAvatars::DispatchAvatarStateUpdate(int64 AvatarId, const TSharedPtr<FJsonObject>& Input,
                                               FOnAvatarSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	// Which of the two state fields the input carries is the whole difference between the public-only, private-only
	// and both-at-once entry points: a field the input omits is left as it is on the server.
	TSharedPtr<FJsonObject> Variables = WrapInput(Input);
	Variables->SetStringField(TEXT("id"), BigInt(AvatarId));

	Client->RunOp(AvatarsDomain, TEXT("UpdateAvatarState"), Variables,
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			FCrowdyAvatar Avatar;
			FCrowdyAvatarError Error;
			if (!ReadObject(Result, TEXT("updateAvatarState"), Avatar, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(Avatar);
		}));
}

void UCrowdyAvatars::UpdateAvatarAppState(int64 AvatarId, const FString& State,
                                          FOnAppStateSuccess OnSuccess, FOnAvatarError OnError)
{
	FCrowdyCppClient* Client = ResolveApiClient(GetGameInstance(), AvatarsLogName);
	if (!Client)
	{
		const FCrowdyAvatarError Error = ClientUnavailableError<FCrowdyAvatarError>();
		OnError.ExecuteIfBound(Error, Error.Message);
		return;
	}

	Client->RunOp(AvatarsDomain, TEXT("UpdateAvatarAppState"),
		WrapInput(BuildAppStateVariables(GetAppId(), AvatarId, State)),
		GuardLifetime<FCrowdyCppJsonResult>(LiveSessionToken, [OnSuccess, OnError](FCrowdyCppJsonResult Result)
		{
			FCrowdyAppAvatarState AppState;
			FCrowdyAvatarError Error;
			if (!ReadObject(Result, TEXT("updateAvatarAppState"), AppState, Error))
			{
				OnError.ExecuteIfBound(Error, Error.Message);
				return;
			}
			OnSuccess.ExecuteIfBound(AppState);
		}));
}

TSharedPtr<FJsonObject> UCrowdyAvatars::BuildAppStateVariables(int64 AppId, int64 AvatarId,
                                                               const TOptional<FString>& State)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("appId"), BigInt(AppId));
	Object->SetStringField(TEXT("avatarId"), BigInt(AvatarId));
	if (State.IsSet())
	{
		Object->SetStringField(TEXT("state"), State.GetValue());
	}
	return Object;
}


namespace AvatarStateSerialization
{
	// One avatar's state, which any client of the app may have written.
	const FCrowdyStructCodecLimits Limits = []
	{
		FCrowdyStructCodecLimits Out;
		Out.MaxPayloadBytes = 64 * 1024;
		Out.MaxDecodedBytes = 1024 * 1024;
		Out.MaxMessageElements = 16384;
		return Out;
	}();

	// Nesting deeper than any real save struct is refused rather than walked.
	constexpr int32 MaxStructDepth = 16;

	// Enum values are the only names read: an unknown one reads as None, so only that enum falls back; an oversized one fails.
	class FStateReader final : public FMemoryReader
	{
	public:
		using FMemoryReader::FMemoryReader;
		using FMemoryReader::operator<<;

		virtual FArchive& operator<<(FName& Name) override
		{
			FString Text;
			*this << Text;
			if (Text.Len() >= NAME_SIZE)
			{
				Name = FName();
				SetError();
				return *this;
			}
			Name = FName(*Text, FNAME_Find);
			return *this;
		}
	};

	// A flags enum travels as "A | B", a name no reading process has, so its value would silently read back as zero.
	static bool IsFlagsEnum(const FProperty* Prop)
	{
		const UEnum* Enum = nullptr;
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Prop))
		{
			Enum = EnumProp->GetEnum();
		}
		else if (const FByteProperty* ByteProp = CastField<FByteProperty>(Prop))
		{
			Enum = ByteProp->Enum;
		}
		return Enum && Enum->HasAnyEnumFlags(EEnumFlags::Flags);
	}

	// A date and a time span are one tick count each, read and written by their own serializer.
	static bool IsTickCount(const UScriptStruct* Struct)
	{
		static const UScriptStruct* const TimespanStruct =
			FindObject<UScriptStruct>(nullptr, TEXT("/Script/CoreUObject.Timespan"), EFindObjectFlags::ExactClass);
		return Struct == TBaseStructure<FDateTime>::Get() || Struct == TimespanStruct;
	}

	// True when Prop holds one number, boolean, enum, string, or struct of those, the types the earlier binary format held.
	static bool IsPlainType(const FProperty* Prop, int32 Depth)
	{
		if (Prop->ArrayDim != 1 || Depth > MaxStructDepth || IsFlagsEnum(Prop))
		{
			return false;
		}

		if (Prop->IsA<FNumericProperty>() || Prop->IsA<FBoolProperty>() || Prop->IsA<FEnumProperty>()
			|| Prop->IsA<FStrProperty>())
		{
			return true;
		}

		const FStructProperty* StructProp = CastField<FStructProperty>(Prop);
		if (!StructProp || !StructProp->Struct)
		{
			return false;
		}

		if (IsTickCount(StructProp->Struct))
		{
			return true;
		}

		// A native serializer reads more than the reflected members; only a plain-old-data one is bounded by them.
		const EStructFlags Flags = StructProp->Struct->StructFlags;
		if ((Flags & STRUCT_SerializeNative) && !(Flags & STRUCT_IsPlainOldData))
		{
			return false;
		}

		for (TFieldIterator<FProperty> It(StructProp->Struct); It; ++It)
		{
			if (!IsPlainType(*It, Depth + 1))
			{
				return false;
			}
		}
		return true;
	}

	static bool FromBytes(const TArray<uint8>& Bytes, FProperty* Prop, void* Data)
	{
		FStateReader Reader(Bytes, true);
		// A struct inside the state is read member by member too, so these bytes never reach the tagged-property parser.
		Reader.SetWantBinaryPropertySerialization(true);
		// These bytes are wire input: a string's declared length may not exceed the blob that carries it.
		Reader.ArMaxSerializeSize = Bytes.Num();
		if (const FStructProperty* SP = CastField<FStructProperty>(Prop))
			SP->Struct->SerializeBin(Reader, Data);
		else if (CastField<FStrProperty>(Prop))
			Reader << *reinterpret_cast<FString*>(Data);
		else
			Reader.Serialize(Data, Prop->GetSize());
		// A blob that runs short, or is longer than this type, was written for another type or layout.
		return !Reader.IsError() && Reader.AtEnd();
	}

	// State saved by earlier versions, member by member with no names: read only for the plain types it could hold.
	static bool ReadEarlierFormat(const TArray<uint8>& Bytes, FProperty* Prop, void* Data)
	{
		if (!IsPlainType(Prop, 0))
		{
			return false;
		}
		// Read into a scratch value, so a state that does not read leaves the destination as it was.
		void* Scratch = FMemory::Malloc(Prop->GetSize(), Prop->GetMinAlignment());
		Prop->InitializeValue(Scratch);
		const bool bRead = FromBytes(Bytes, Prop, Scratch);
		if (bRead)
		{
			Prop->CopyCompleteValue(Data, Scratch);
		}
		Prop->DestroyValue(Scratch);
		FMemory::Free(Scratch);
		return bRead;
	}

	static bool Encode(const FProperty* Prop, const void* Data, FString& OutState)
	{
		TArray<uint8> Bytes;
		FString Error = TEXT("nothing is connected");
		if (!Prop || !Data || !CrowdyStructCodec::Encode(*Prop, Data, Bytes, Error, Limits))
		{
			UE_LOG(LogCrowdyServices, Warning, TEXT("[%s] Avatar state refused: %s. %s"), AvatarsLogName, *Error, PlainStateRule);
			return false;
		}
		OutState = FBase64::Encode(Bytes);
		return true;
	}

	static bool Decode(const FString& State, FProperty* Prop, void* Data)
	{
		TArray<uint8> Bytes;
		if (!Prop || !Data || State.Len() > static_cast<int32>(FBase64::GetEncodedDataSize(Limits.MaxPayloadBytes))
			|| !FBase64::Decode(State, Bytes) || Bytes.IsEmpty())
		{
			return false;
		}
		if (!CrowdyStructCodec::HasMarker(Bytes))
		{
			return ReadEarlierFormat(Bytes, Prop, Data);
		}
		FString Error;
		if (CrowdyStructCodec::Decode(*Prop, Bytes, Data, Error, Limits))
		{
			return true;
		}
		UE_LOG(LogCrowdyServices, Warning, TEXT("[%s] Avatar state not read: %s"), AvatarsLogName, *Error);
		return false;
	}

	// Whether Prop's type can be stored, warning with the reason when it cannot.
	static bool IsStorable(const FProperty* Prop)
	{
		FCrowdyExecLayout Layout;
		int32 Root = INDEX_NONE;
		FString Error;
		if (CrowdyStructCodec::ResolveType(Layout, Prop, Root, Error, true))
		{
			return true;
		}
		UE_LOG(LogCrowdyServices, Warning, TEXT("[%s] Avatar state refused: %s: %s. %s"), AvatarsLogName, *Prop->GetAuthoredName(), *Error, PlainStateRule);
		return false;
	}
}


DEFINE_FUNCTION(UCrowdyAvatars::execSerializeToAvatarState)
{
	Stack.StepCompiledIn<FProperty>(nullptr);
	void* Data = Stack.MostRecentPropertyAddress;
	FProperty* Prop = CastField<FProperty>(Stack.MostRecentProperty);

	P_FINISH;
	P_NATIVE_BEGIN;
		FString State;
		AvatarStateSerialization::Encode(Prop, Data, State);
		*static_cast<FString*>(RESULT_PARAM) = MoveTemp(State);
	P_NATIVE_END;
}

DEFINE_FUNCTION(UCrowdyAvatars::execDeserializeFromAvatarState)
{
	P_GET_PROPERTY_REF(FStrProperty, State);
	Stack.StepCompiledIn<FProperty>(nullptr);
	void* Data = Stack.MostRecentPropertyAddress;
	FProperty* Prop = CastField<FProperty>(Stack.MostRecentProperty);

	P_FINISH;
	P_NATIVE_BEGIN;
		*static_cast<bool*>(RESULT_PARAM) = AvatarStateSerialization::Decode(State, Prop, Data);
	P_NATIVE_END;
}

bool CrowdyAvatarAppState::WriteState(const FString& RawState, FProperty* Prop, void* Data)
{
	if (!Prop || !Data)
	{
		return false;
	}
	if (!RawState.IsEmpty())
	{
		return AvatarStateSerialization::Decode(RawState, Prop, Data);
	}
	if (!AvatarStateSerialization::IsStorable(Prop))
	{
		return false;
	}

	// No state yet: the output takes its type's defaults (a Blueprint struct's own too), so an earlier run leaves nothing behind.
	Prop->DestroyValue(Data);
	Prop->InitializeValue(Data);
	return true;
}

namespace
{
	struct FAppStateLatentResult
	{
		bool bCompleted = false;
		bool bSuccess = false;
		FString RawState;
		FCrowdyAvatarError Error;
	};

	class FGetAppStateLatentAction final : public FPendingLatentAction
	{
	public:
		FName ExecutionFunction;
		int32 OutputLink;
		FWeakObjectPtr CallbackTarget;
		TSharedRef<FAppStateLatentResult> Result;
		void* OutStateData;
		FProperty* OutStateProp;
		bool* OutbSuccess;
		FCrowdyAvatarError* OutError;

		FGetAppStateLatentAction(const FLatentActionInfo& Info,
		                         TSharedRef<FAppStateLatentResult> InResult,
		                         void* InStateData, FProperty* InStateProp,
		                         bool* InbSuccess, FCrowdyAvatarError* InError)
			: ExecutionFunction(Info.ExecutionFunction), OutputLink(Info.Linkage)
			  , CallbackTarget(Info.CallbackTarget), Result(InResult)
			  , OutStateData(InStateData), OutStateProp(InStateProp)
			  , OutbSuccess(InbSuccess), OutError(InError)
		{
		}

		virtual void UpdateOperation(FLatentResponse& Response) override
		{
			if (!Result->bCompleted) return;
			bool bSuccess = Result->bSuccess;
			FCrowdyAvatarError Error = Result->Error;
			if (bSuccess && OutStateProp && OutStateData
				&& !CrowdyAvatarAppState::WriteState(Result->RawState, OutStateProp, OutStateData))
			{
				bSuccess = false;
				Error.Code = ECrowdyAvatarErrorCode::ServerError;
				Error.Message = FString::Printf(
					TEXT("The avatar's saved state could not be read into the connected struct. %s"), PlainStateRule);
			}
			if (OutbSuccess) *OutbSuccess = bSuccess;
			if (!bSuccess && OutError) *OutError = Error;
			Response.FinishAndTriggerIf(true, ExecutionFunction, OutputLink, CallbackTarget);
		}
	};

	class FSetAppStateLatentAction final : public FPendingLatentAction
	{
	public:
		FName ExecutionFunction;
		int32 OutputLink;
		FWeakObjectPtr CallbackTarget;
		TSharedRef<FAppStateLatentResult> Result;
		bool* OutbSuccess;
		FCrowdyAvatarError* OutError;

		FSetAppStateLatentAction(const FLatentActionInfo& Info,
		                         TSharedRef<FAppStateLatentResult> InResult,
		                         bool* InbSuccess, FCrowdyAvatarError* InError)
			: ExecutionFunction(Info.ExecutionFunction), OutputLink(Info.Linkage)
			  , CallbackTarget(Info.CallbackTarget), Result(InResult)
			  , OutbSuccess(InbSuccess), OutError(InError)
		{
		}

		virtual void UpdateOperation(FLatentResponse& Response) override
		{
			if (!Result->bCompleted) return;
			if (OutbSuccess) *OutbSuccess = Result->bSuccess;
			if (!Result->bSuccess && OutError) *OutError = Result->Error;
			Response.FinishAndTriggerIf(true, ExecutionFunction, OutputLink, CallbackTarget);
		}
	};

	/** Report a failure into a latent result the action is already waiting on, so the node still finishes. */
	void FailLatentResult(const TSharedRef<FAppStateLatentResult>& Result, const FCrowdyAvatarError& Error)
	{
		Result->bSuccess = false;
		Result->Error = Error;
		Result->bCompleted = true;
	}

	/**
	 * The world a latent node registers its action in. The node's own world context is preferred over the
	 * subsystem's, which is null outside a running game.
	 */
	UWorld* ResolveLatentWorld(UObject* WorldContextObject, const UCrowdyAvatars* Subsystem)
	{
		if (UWorld* FromContext = GEngine
			? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull)
			: nullptr)
		{
			return FromContext;
		}
		return Subsystem ? Subsystem->GetWorld() : nullptr;
	}
}

DEFINE_FUNCTION(UCrowdyAvatars::execGetAvatarAppStateAs)
{
	P_GET_OBJECT(UObject, Z_Param_WorldContextObject);
	P_GET_STRUCT(FLatentActionInfo, Z_Param_LatentInfo);
	P_GET_PROPERTY(FInt64Property, Z_Param_AvatarId);
	Stack.StepCompiledIn<FProperty>(nullptr);
	void* StateData = Stack.MostRecentPropertyAddress;
	FProperty* StateProp = CastField<FProperty>(Stack.MostRecentProperty);
	Stack.StepCompiledIn<FBoolProperty>(nullptr);
	bool* bSuccessAddr = reinterpret_cast<bool*>(Stack.MostRecentPropertyAddress);
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	FCrowdyAvatarError* ErrorAddr = reinterpret_cast<FCrowdyAvatarError*>(Stack.MostRecentPropertyAddress);
	P_FINISH;
	P_NATIVE_BEGIN;
		UWorld* World = ResolveLatentWorld(Z_Param_WorldContextObject, P_THIS);
		if (!World)
		{
			UE_LOG(LogCrowdyServices, Warning,
				TEXT("[%s] Get Avatar App State As has no world to run in; the node cannot continue."), AvatarsLogName);
			return;
		}

		FLatentActionManager& LatentActions = World->GetLatentActionManager();
		if (LatentActions.FindExistingAction<FGetAppStateLatentAction>(
			Z_Param_LatentInfo.CallbackTarget, Z_Param_LatentInfo.UUID))
		{
			// Already in flight for this node. A second registration would append rather than replace, and both
			// actions write the same output addresses, so the node would continue twice off one invocation.
			return;
		}

		// The action is registered before anything can fail, so every path from here reaches the node's output pin
		// rather than leaving it waiting on a request that was never issued.
		TSharedRef<FAppStateLatentResult> Result = MakeShared<FAppStateLatentResult>();
		LatentActions.AddNewAction(
			Z_Param_LatentInfo.CallbackTarget, Z_Param_LatentInfo.UUID,
			new FGetAppStateLatentAction(Z_Param_LatentInfo, Result, StateData, StateProp, bSuccessAddr, ErrorAddr));

		FCrowdyCppClient* Client = ResolveApiClient(P_THIS->GetGameInstance(), AvatarsLogName);
		if (!Client)
		{
			FailLatentResult(Result, ClientUnavailableError<FCrowdyAvatarError>());
			return;
		}

		const int64 AppId = P_THIS->GetAppId();
		const int64 AvatarId = Z_Param_AvatarId;
		Client->RunOp(AvatarsDomain, TEXT("AvatarAppState"),
			UCrowdyAvatars::BuildAppStateVariables(AppId, AvatarId),
			[Result, AppId, AvatarId](FCrowdyCppJsonResult Response)
			{
				FCrowdyAppAvatarState AppState;
				FCrowdyAvatarError Error;
				if (!CrowdyAvatarAppState::ReadAnswer(Response, AppId, AvatarId, AppState, Error))
				{
					FailLatentResult(Result, Error);
					return;
				}
				Result->RawState = AppState.RawState;
				Result->bSuccess = true;
				Result->bCompleted = true;
			});
	P_NATIVE_END;
}

DEFINE_FUNCTION(UCrowdyAvatars::execSetAvatarAppStateAs)
{
	P_GET_OBJECT(UObject, Z_Param_WorldContextObject);
	P_GET_STRUCT(FLatentActionInfo, Z_Param_LatentInfo);
	P_GET_PROPERTY(FInt64Property, Z_Param_AvatarId);
		Stack.StepCompiledIn<FProperty>(nullptr);
		void* StateData = Stack.MostRecentPropertyAddress;
		FProperty* StateProp = CastField<FProperty>(Stack.MostRecentProperty);
		Stack.StepCompiledIn<FBoolProperty>(nullptr);
		bool* bSuccessAddr = reinterpret_cast<bool*>(Stack.MostRecentPropertyAddress);
		Stack.StepCompiledIn<FStructProperty>(nullptr);
		FCrowdyAvatarError* ErrorAddr = reinterpret_cast<FCrowdyAvatarError*>(Stack.MostRecentPropertyAddress);
	P_FINISH;

	P_NATIVE_BEGIN;
		UWorld* World = ResolveLatentWorld(Z_Param_WorldContextObject, P_THIS);
		if (!World)
		{
			UE_LOG(LogCrowdyServices, Warning,
				TEXT("[%s] Set Avatar App State As has no world to run in; the node cannot continue."), AvatarsLogName);
			return;
		}

		FLatentActionManager& LatentActions = World->GetLatentActionManager();
		if (LatentActions.FindExistingAction<FSetAppStateLatentAction>(
			Z_Param_LatentInfo.CallbackTarget, Z_Param_LatentInfo.UUID))
		{
			return; // Already in flight for this node; see the matching guard on the read.
		}

		FString SerializedState;
		const bool bEncoded = AvatarStateSerialization::Encode(StateProp, StateData, SerializedState);

		TSharedRef<FAppStateLatentResult> Result = MakeShared<FAppStateLatentResult>();
		LatentActions.AddNewAction(
			Z_Param_LatentInfo.CallbackTarget, Z_Param_LatentInfo.UUID,
			new FSetAppStateLatentAction(Z_Param_LatentInfo, Result, bSuccessAddr, ErrorAddr));

		// A state that cannot be stored is never sent: its empty string would clear the saved state on the server.
		if (!bEncoded)
		{
			FCrowdyAvatarError Refused;
			Refused.Code = ECrowdyAvatarErrorCode::Unknown;
			Refused.Message = FString::Printf(TEXT("The connected state was not sent. %s"), PlainStateRule);
			FailLatentResult(Result, Refused);
			return;
		}

		FCrowdyCppClient* Client = ResolveApiClient(P_THIS->GetGameInstance(), AvatarsLogName);
		if (!Client)
		{
			FailLatentResult(Result, ClientUnavailableError<FCrowdyAvatarError>());
			return;
		}

		Client->RunOp(AvatarsDomain, TEXT("UpdateAvatarAppState"),
			WrapInput(UCrowdyAvatars::BuildAppStateVariables(P_THIS->GetAppId(), Z_Param_AvatarId, SerializedState)),
			[Result](FCrowdyCppJsonResult Response)
			{
				FCrowdyAppAvatarState AppState;
				FCrowdyAvatarError Error;
				if (!ReadObject(Response, TEXT("updateAvatarAppState"), AppState, Error))
				{
					FailLatentResult(Result, Error);
					return;
				}
				Result->bSuccess = true;
				Result->bCompleted = true;
			});
	P_NATIVE_END;
}
