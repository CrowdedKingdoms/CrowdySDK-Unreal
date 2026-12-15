#pragma once

#include "CoreMinimal.h"
#include "Codec/CrowdyStructCodecInternal.h"
#include "StructUtils/InstancedStruct.h"
#include "Templates/Function.h"

class FProperty;
class UCrowdyServerObjectDefinition;
class UScriptStruct;
class UStruct;

/** Which watched-values message is being read: a full read of every watched value, or a change pushed by the server. */
enum class ECrowdyExecStateMessage : uint8
{
	Read,
	Push
};

struct FCrowdyExecStateHeader
{
	uint64 Epoch = 0;
	uint64 Seq = 0;
};

/** What a Game Kit hub's message on a topic is. */
enum class ECrowdyExecKitKind : uint8
{
	Snapshot,
	Delta,
	Changed,
	Event
};

/** A Game Kit message's reserved keys; the hub's own data sits beside them in the same map. */
struct FCrowdyExecKitHeader
{
	uint64 Epoch = 0;
	uint64 Seq = 0;
	ECrowdyExecKitKind Kind = ECrowdyExecKitKind::Snapshot;
};

/** One member a Game Kit collection message carried: its props in the Record struct, or that it was removed. */
struct FCrowdyExecKitMember
{
	/** The member's id as decimal text, which is its record id. */
	FString Id;
	FInstancedStruct Values;
	bool bRemoved = false;
};

/** The members keys of a read reply or state push. A key the message did not carry keeps its default and its bHas flag stays false. */
struct FCrowdyExecMembersView
{
	TArray<int64> Members;
	int64 Leader = 0;
	int32 MemberCount = 0;
	bool bOpen = true;
	bool bIsMember = false;
	bool bIsLeader = false;
	bool bHasMembers = false;
	bool bHasLeader = false;
	bool bHasMemberCount = false;
	bool bHasOpen = false;
	bool bHasIsMember = false;
	bool bHasIsLeader = false;
};

/** Which message of a type that holds a record per entity is being read. */
enum class ECrowdyExecRecordsMessage : uint8
{
	/** A page of read: every record, replacing what each held. */
	Read,
	/** A state push: changed values over the stored records, and the removed ids. */
	Push,
	/** A page of changes: the restricted values the player may see, over the stored records. */
	Changes
};

/** One record a records message carried. */
struct FCrowdyExecRecordUpdate
{
	FString Id;
	/** The record in the State struct: a read's from the defaults, a push's or changes' from the stored record. */
	FInstancedStruct Values;
	/** Which of the State's fields the message carried, by their index in the field table. */
	TBitArray<> Fields;
	FString Team;
	int64 Owner = 0;
	bool bHasOwner = false;
	bool bHasTeam = false;
};

struct FCrowdyExecRecordsMessage
{
	TArray<FCrowdyExecRecordUpdate> Records;
	TArray<FString> Removed;
	uint64 Epoch = 0;
	uint64 Seq = 0;
	uint64 RSeq = 0;
	bool bRestricted = false;
	bool bMore = false;
};

namespace CrowdyExec
{
	/** The version of the message shapes this client reads; server code built for another is refused. */
	constexpr int32 ContractVersion = 1;

	/** The version of the message shapes of a type that holds a record per entity. */
	constexpr int32 RecordsContractVersion = 2;

	/** The longest record id or team the server keeps, in bytes. */
	constexpr int32 MaxRecordIdBytes = 64;

	constexpr int32 MaxDepth = FCrowdyStructCodecLimits().MaxDepth;
	constexpr int32 MaxElements = FCrowdyStructCodecLimits().MaxElements;
	/** Elements of every array, set and map in one decoded message together; a map entry counts once. */
	constexpr int32 MaxMessageElements = FCrowdyStructCodecLimits().MaxMessageElements;

	using CrowdyStructCodec::ClassifyProperty;
	using CrowdyStructCodec::DisplayName;
	using CrowdyStructCodec::GetPropertyEnum;
	using CrowdyStructCodec::IsKeyKind;
	using CrowdyStructCodec::IsTravellingProperty;
	using CrowdyStructCodec::SafeText;

	/** The longest a timer's Seconds or a function's Cooldown may be: 30 days. */
	constexpr int32 MaxWaitSeconds = 2592000;

	/** The most a schedule timer's UTC Offset may shift it, in minutes either way. */
	constexpr int32 MaxUtcOffsetMinutes = 840;

	constexpr int32 MinPushIntervalMs = 50;
	constexpr int32 MaxPushIntervalMs = 5000;
	constexpr int32 MaxAreaSizeChunks = 64;
	constexpr int32 MaxInterestRadiusAreas = 3;

	/** Method names the generated server code uses itself, so no function or timer may take them. */
	inline const TCHAR* const ReservedMethodNames[] = {TEXT("read"), TEXT("on_timer"), TEXT("on_topic"), TEXT("on_presence"), TEXT("on_session"),
		TEXT("on_player_joined"), TEXT("on_player_left")};

	/** The timer the generated server code sends a Record per Entity type's changes with; no timer of any type may take it. */
	inline const TCHAR* const FlushTimerName = TEXT("crowdy_flush");

	/** The timer the generated server code ends the visits of restored player connections with; no timer of any type may take it. */
	inline const TCHAR* const SessionsTimerName = TEXT("crowdy_sessions");

	/** The built-in member functions' methods, taken while Members From is This Object. */
	inline const TCHAR* const BuiltInMemberMethodNames[] = {TEXT("join"), TEXT("leave"), TEXT("add_member"), TEXT("remove_member"), TEXT("make_leader"),
		TEXT("set_open_for_joining")};

	inline bool IsReservedMethodName(const FString& Method, bool bKeepsMembers)
	{
		auto Named = [&Method](const TCHAR* Reserved) { return Method.Equals(Reserved, ESearchCase::CaseSensitive); };
		return MakeArrayView(ReservedMethodNames).ContainsByPredicate(Named) || (bKeepsMembers && MakeArrayView(BuiltInMemberMethodNames).ContainsByPredicate(Named));
	}

	/** A Value Range bound as the editor saves it: an optional '-', digits and at most one '.', with a digit; no '+' and no exponent. */
	inline bool ParseRangeNumber(const FString& Text, double& OutValue)
	{
		int32 Digits = 0;
		int32 Dots = 0;
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const TCHAR Char = Text[Index];
			const bool bSign = Char == '-' && Index == 0;
			Digits += Char >= '0' && Char <= '9' ? 1 : 0;
			Dots += Char == '.' ? 1 : 0;
			if (!bSign && Char != '.' && (Char < '0' || Char > '9'))
			{
				return false;
			}
		}
		OutValue = Digits > 0 && Dots <= 1 ? FCString::Atod(*Text) : 0.0;
		return Digits > 0 && Dots <= 1 && FMath::IsFinite(OutValue);
	}

	/** A whole-number Value Range bound: an optional '-' and digits, within int64, read exactly. */
	inline bool ParseRangeWhole(const FString& Text, int64& OutValue)
	{
		const bool bNegative = Text.StartsWith(TEXT("-"), ESearchCase::CaseSensitive);
		const int32 Start = bNegative ? 1 : 0;
		const uint64 Limit = bNegative ? static_cast<uint64>(MAX_int64) + 1 : static_cast<uint64>(MAX_int64);
		uint64 Magnitude = 0;
		for (int32 Index = Start; Index < Text.Len(); ++Index)
		{
			const TCHAR Char = Text[Index];
			if (Char < '0' || Char > '9')
			{
				return false;
			}
			const uint64 Digit = static_cast<uint64>(Char - '0');
			if (Magnitude > (Limit - Digit) / 10)
			{
				return false;
			}
			Magnitude = Magnitude * 10 + Digit;
		}
		OutValue = static_cast<int64>(bNegative ? 0 - Magnitude : Magnitude);
		return Text.Len() > Start;
	}

	/** The characters a default server name keeps from an authored name: ASCII letters, digits and underscores. */
	FString KeepNameCharacters(const FString& Authored);

	/** tip_jar becomes TipJar. */
	CROWDYEXEC_API FString PascalCase(const FString& SnakeName);

	/** Whether A and B match once KeepNameCharacters is applied to both, ignoring case, without building either. */
	CROWDYEXEC_API bool SameKeptName(FStringView A, FStringView B);

	/** Struct's travelling field called Name, compared by SameKeptName; null when there is none. */
	CROWDYEXEC_API const FProperty* FindTravellingField(const UStruct* Struct, FName Name);

	/** Why Definition has no function called Function, naming the ones it has. */
	FString UnknownFunctionReason(const UCrowdyServerObjectDefinition& Definition, FName Function);

	uint32 GetStructGeneration();

	/**
	 * Applies a watched-values message to State, an instance of the definition's State struct. A read replaces every
	 * watched value; a push changes only the values it carries. OutFields names the values the message carried, and
	 * OutMembers, when given, receives its members keys. On failure State is untouched.
	 */
	bool DecodeState(const UCrowdyServerObjectDefinition& Definition, ECrowdyExecStateMessage Message,
		TConstArrayView<uint8> Bytes, void* State, FCrowdyExecStateHeader& OutHeader, TArray<FString>& OutFields, FString& OutError,
		FCrowdyExecMembersView* OutMembers = nullptr);

	/**
	 * Reads a records message of a type that holds a record per entity. FindStored gives a stored record's values, or
	 * null for an id not held, for a push or changes to decode over. On failure Out is untouched.
	 */
	bool DecodeRecords(const UCrowdyServerObjectDefinition& Definition, ECrowdyExecRecordsMessage Message, TConstArrayView<uint8> Bytes,
		TFunctionRef<const void*(const FString&)> FindStored, FCrowdyExecRecordsMessage& Out, FString& OutError);

	/** Resolves a definition's baked tables against the loaded structs. */
	bool BuildLayout(const UCrowdyServerObjectDefinition& Definition, FCrowdyExecLayout& Out, FString& OutError);

	/** Reads only the epoch and seq of a read reply or state push, skipping the fields, so they can be checked before a decode. */
	bool ReadStateHeader(TConstArrayView<uint8> Bytes, FCrowdyExecStateHeader& OutHeader, FString& OutError);

	/** The version of the Game Kit's message shapes this client reads. */
	constexpr int32 KitProtocolVersion = 1;

	/** Reads a Game Kit message's v, epoch, seq and kind, skipping the hub's data; a message of another version is refused. */
	bool ReadKitHeader(TConstArrayView<uint8> Bytes, FCrowdyExecKitHeader& OutHeader, FString& OutError);

	/** Decode, also marking in OutWritten, when not null, each of Struct's fields by index that Bytes gave a value. */
	bool DecodeWritten(const UCrowdyServerObjectDefinition& Definition, const UScriptStruct& Struct, TConstArrayView<uint8> Bytes,
		void* Value, TBitArray<>* OutWritten, FString& OutError, const void* Defaults = nullptr);

	/** Decodes a Game Kit snapshot into State, a whole State: what it leaves out takes the definition's values. On failure State is untouched. OutCarried marks the State fields it carried. */
	bool DecodeKitSnapshot(const UCrowdyServerObjectDefinition& Definition, TConstArrayView<uint8> Bytes, void* State,
		FCrowdyExecStateHeader& OutHeader, FString& OutError, TBitArray<>* OutCarried = nullptr);

	/**
	 * Reads a Game Kit collection message: a snapshot's members, leaving out those marked removed, or a delta's one member.
	 * Each member's props fill the Record struct from its defaults, since a member carries all of them, and its id fills the struct's
	 * id field when it has one. On failure Out is untouched.
	 */
	bool DecodeKitCollection(const UCrowdyServerObjectDefinition& Definition, TConstArrayView<uint8> Bytes, FCrowdyExecKitHeader& OutHeader,
		TArray<FCrowdyExecKitMember>& OutMembers, FString& OutError);

	/** Reads a Game Kit changed message's who, the user ids it names, and what, the name of the value that changed for them. */
	bool ReadKitChanged(TConstArrayView<uint8> Bytes, TArray<int64>& OutWho, FString& OutWhat, FString& OutError);

	/** Decodes a Game Kit answer into one variable of State, Variable, a property of the definition's State struct, starting from its default; on failure State is untouched. */
	bool DecodeKitVariable(const UCrowdyServerObjectDefinition& Definition, const FProperty& Variable, TConstArrayView<uint8> Bytes, void* State, FString& OutError);

	/** Whether Text is the platform's reason for ending a player's access: "access ended: <why>", or "access ended" alone. */
	inline bool IsAccessEndedText(const FString& Text)
	{
		return Text.StartsWith(TEXT("access ended"), ESearchCase::CaseSensitive);
	}

	/** Whether Reason is one AccessEndedReason made. */
	inline bool IsAccessEndedReason(const FString& Reason)
	{
		return Reason.StartsWith(TEXT("Your access ended: "), ESearchCase::CaseSensitive);
	}

	/** The reason an object or call fails with once the player's access ended, from the platform's text or an account block's message. */
	inline FString AccessEndedReason(const FString& ServerText)
	{
		FString Why = ServerText;
		if (IsAccessEndedText(ServerText))
		{
			Why = ServerText.RightChop(FCString::Strlen(TEXT("access ended"))).TrimStart();
			Why.RemoveFromStart(TEXT(":"), ESearchCase::CaseSensitive);
			Why.TrimStartInline();
		}
		return FString::Printf(TEXT("Your access ended: %s"), Why.IsEmpty() ? TEXT("no reason was given") : *SafeText(Why, 256));
	}

#if WITH_DEV_AUTOMATION_TESTS
	using CrowdyStructCodec::ResetUnknownEnumReportsForTest;
#endif
}
