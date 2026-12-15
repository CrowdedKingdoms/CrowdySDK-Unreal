#include "CrowdyExecCodec.h"

#include "Algo/Count.h"
#include "CrowdyExecInternal.h"
#include "CrowdyExecLog.h"
#include "CrowdyServerObjectDefinition.h"
#include "Misc/ScopeExit.h"
#include "StructUtils/InstancedStruct.h"
#include "StructUtils/PropertyBag.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"
#include <atomic>

using CrowdyStructCodec::CountElements;
using CrowdyStructCodec::ERead;
using CrowdyStructCodec::ExpectedText;
using CrowdyStructCodec::FCodecContext;
using CrowdyStructCodec::FromUtf8;
using CrowdyStructCodec::KeyIs;
using CrowdyStructCodec::Quoted;
using CrowdyStructCodec::ReadEntryWithToken;
using CrowdyStructCodec::ReadFieldWithToken;
using CrowdyStructCodec::ReadStructBody;
using CrowdyStructCodec::ResolveType;
using CrowdyStructCodec::ToUtf8;
using CrowdyStructCodec::WriteStruct;

namespace
{
	std::atomic<uint32> GStructGeneration{1};

	/** Contract is the value the message carried, or null when it carried none; Reads is the format this client expects. */
	FString ContractError(const FCrowdyExecToken* Contract, int32 Reads = CrowdyExec::ContractVersion)
	{
		const FString Format = !Contract ? FString(TEXT("none"))
			: Contract->Type == ECrowdyExecToken::UInt ? FString::Printf(TEXT("%llu"), Contract->UInt) : FString(TEXT("unknown"));
		return FString::Printf(TEXT("the server code was built for another SDK version (message format %s, this client reads %d); regenerate it and deploy it again"),
			*Format, Reads);
	}

	/** A Game Kit hub may answer with one bare value, such as a harvest's count, which fills a reply of one field, or with nil (an empty Rust Option), which leaves the reply at its defaults. */
	bool ReadBareValue(FCodecContext& Ctx, int32 StructIndex, void* Address, FCrowdyExecReader& Reader, const FCrowdyExecToken& Token)
	{
		if (Ctx.bGameKit && Token.Type == ECrowdyExecToken::Nil)
		{
			return true;
		}
		const FCrowdyExecStruct& Struct = Ctx.Layout.Structs[StructIndex];
		if (!Ctx.bGameKit || Struct.Fields.Num() != 1)
		{
			return Ctx.FailExpected(TEXT("a map"), Token);
		}
		const FCrowdyExecField& Field = Struct.Fields[0];
		TGuardValue<const FCrowdyExecStruct*> StructGuard(Ctx.Struct, &Struct);
		TGuardValue<const FCrowdyExecField*> FieldGuard(Ctx.Field, &Field);
		return ReadFieldWithToken(Ctx, Field, Address, Reader, Token, 2) != ERead::Failed;
	}

	/** A struct's name for messages: a List by its own name, never the engine's name for its struct. */
	FString NameIn(const UCrowdyServerObjectDefinition& Definition, const UScriptStruct* Struct)
	{
		const FString List = Definition.FindListName(Struct);
		if (!List.IsEmpty())
		{
			return List;
		}
		return Cast<UPropertyBag>(Struct) ? FString(TEXT("A List changed since it was used")) : CrowdyExec::DisplayName(Struct);
	}

	/** By GUID first, which survives a Blueprint struct rename; by name when the struct has no record of that GUID. */
	const FProperty* FindBakedProperty(const UScriptStruct* Struct, const FCrowdyExecBakedField& Field)
	{
		const FName ByGuid = Field.PropertyGuid.IsValid() ? Struct->FindPropertyNameFromGuid(Field.PropertyGuid) : NAME_None;
		const FProperty* Found = ByGuid.IsNone() ? nullptr : FindFProperty<FProperty>(Struct, ByGuid);
		return Found ? Found : FindFProperty<FProperty>(Struct, Field.Property);
	}

	int32 CountPresenceFlags(const FCrowdyExecBakedStruct& Baked)
	{
		return Algo::CountIf(Baked.Fields, [](const FCrowdyExecBakedField& Field) { return !Field.PresenceProperty.IsNone(); });
	}

	/** Each baked value still has its enumerator, and that enumerator still has the baked value. */
	bool EnumMatchesTable(const FCrowdyExecBakedEnum& Baked)
	{
		for (int32 Index = 0; Index < Baked.Values.Num(); ++Index)
		{
			const int32 Live = Baked.Enum->GetIndexByName(Baked.EnumeratorNames[Index]);
			if (Live == INDEX_NONE || Baked.Enum->GetValueByIndex(Live) != Baked.Values[Index])
			{
				return false;
			}
		}
		return true;
	}

	enum class EEnvelopeKey : uint8
	{
		Contract,
		Epoch,
		Seq,
		Fields,
		MemberCount,
		Leader,
		Open,
		Members,
		IsMember,
		IsLeader,
		Other
	};

	/** In EEnvelopeKey order. */
	const ANSICHAR* const EnvelopeKeyNames[] = {"contract", "epoch", "seq", "fields", "member_count", "leader", "open", "members", "is_member", "is_leader"};

	EEnvelopeKey EnvelopeKeyOf(const FCrowdyExecToken& Key)
	{
		for (int32 Index = 0; Index < static_cast<int32>(EEnvelopeKey::Other); ++Index)
		{
			if (KeyIs(Key, EnvelopeKeyNames[Index]))
			{
				return static_cast<EEnvelopeKey>(Index);
			}
		}
		return EEnvelopeKey::Other;
	}

	bool ReadHeaderValue(FCrowdyExecReader& Reader, uint64& OutValue, FString& OutError)
	{
		FCrowdyExecToken Value;
		if (!Reader.Next(Value, OutError))
		{
			return false;
		}
		if (Value.Type != ECrowdyExecToken::UInt)
		{
			OutError = ExpectedText(TEXT("an unsigned integer"), Value);
			return false;
		}
		OutValue = Value.UInt;
		return true;
	}

	bool ReadEnvelopeUserId(const FCrowdyExecToken& Value, int64& OutId, FString& OutError)
	{
		if (Value.Type != ECrowdyExecToken::UInt)
		{
			OutError = ExpectedText(TEXT("a user id"), Value);
			return false;
		}
		if (Value.UInt > static_cast<uint64>(MAX_int64))
		{
			OutError = TEXT("a user id over the int64 range");
			return false;
		}
		OutId = static_cast<int64>(Value.UInt);
		return true;
	}

	bool ReadEnvelopeFlag(const FCrowdyExecToken& Value, bool& OutFlag, bool& bOutHas, FString& OutError)
	{
		if (Value.Type != ECrowdyExecToken::Bool)
		{
			OutError = ExpectedText(TEXT("a boolean"), Value);
			return false;
		}
		OutFlag = Value.bBool;
		bOutHas = true;
		return true;
	}

	bool ReadEnvelopeMemberList(FCrowdyExecReader& Reader, const FCrowdyExecToken& Value, TArray<int64>& OutMembers, FString& OutError)
	{
		if (Value.Type != ECrowdyExecToken::Array)
		{
			OutError = ExpectedText(TEXT("an array of user ids"), Value);
			return false;
		}
		// The reader refused a count over MaxElements or over the bytes left, so this reserve is bounded.
		OutMembers.Reset(Value.Count);
		for (int32 Index = 0; Index < Value.Count; ++Index)
		{
			FCrowdyExecToken Item;
			if (!Reader.Next(Item, OutError) || !ReadEnvelopeUserId(Item, OutMembers.AddDefaulted_GetRef(), OutError))
			{
				return false;
			}
		}
		return true;
	}

	bool ReadEnvelopeMemberValue(FCrowdyExecReader& Reader, EEnvelopeKey Which, FCrowdyExecMembersView& Out, FString& OutError)
	{
		FCrowdyExecToken Value;
		if (!Reader.Next(Value, OutError))
		{
			return false;
		}
		switch (Which)
		{
		case EEnvelopeKey::MemberCount:
			if (Value.Type != ECrowdyExecToken::UInt || Value.UInt > static_cast<uint64>(MAX_int32))
			{
				OutError = Value.Type == ECrowdyExecToken::UInt ? FString(TEXT("a member count over the int32 range")) : ExpectedText(TEXT("a member count"), Value);
				return false;
			}
			Out.MemberCount = static_cast<int32>(Value.UInt);
			Out.bHasMemberCount = true;
			return true;
		case EEnvelopeKey::Leader:
			Out.bHasLeader = true;
			return Value.Type == ECrowdyExecToken::Nil || ReadEnvelopeUserId(Value, Out.Leader, OutError);
		case EEnvelopeKey::Open:
			return ReadEnvelopeFlag(Value, Out.bOpen, Out.bHasOpen, OutError);
		case EEnvelopeKey::IsMember:
			return ReadEnvelopeFlag(Value, Out.bIsMember, Out.bHasIsMember, OutError);
		case EEnvelopeKey::IsLeader:
			return ReadEnvelopeFlag(Value, Out.bIsLeader, Out.bHasIsLeader, OutError);
		default:
			Out.bHasMembers = true;
			return ReadEnvelopeMemberList(Reader, Value, Out.Members, OutError);
		}
	}

	/** Reads one of the members keys into Out; a wrong type or an id outside int64 refuses the message. */
	bool ReadEnvelopeMemberKey(FCrowdyExecReader& Reader, EEnvelopeKey Which, FCrowdyExecMembersView& Out, FString& OutError)
	{
		if (ReadEnvelopeMemberValue(Reader, Which, Out, OutError))
		{
			return true;
		}
		OutError = FString::Printf(TEXT("%s: %s"), *FString(EnvelopeKeyNames[static_cast<int32>(Which)]), *OutError);
		return false;
	}

	/** Reads a read reply or state push envelope: epoch, seq and the members keys here, contract and fields through the callbacks, other keys skipped. */
	template <typename FReadContract, typename FReadFields>
	bool ReadEnvelope(FCrowdyExecReader& Reader, FCrowdyExecStateHeader& OutHeader, FCrowdyExecMembersView& OutMembers, FString& OutError,
		FReadContract&& ReadContract, FReadFields&& ReadFields)
	{
		FCrowdyExecToken Envelope;
		if (!Reader.Next(Envelope, OutError))
		{
			return false;
		}
		if (Envelope.Type != ECrowdyExecToken::Map)
		{
			OutError = ExpectedText(TEXT("a map"), Envelope);
			return false;
		}
		bool bSeen[static_cast<int32>(EEnvelopeKey::Other) + 1] = {};
		for (int32 Index = 0; Index < Envelope.Count; ++Index)
		{
			FCrowdyExecToken Key;
			if (!Reader.Next(Key, OutError))
			{
				return false;
			}
			if (Key.Type != ECrowdyExecToken::String)
			{
				OutError = ExpectedText(TEXT("a field name"), Key);
				return false;
			}
			const EEnvelopeKey Which = EnvelopeKeyOf(Key);
			if (Which != EEnvelopeKey::Other && bSeen[static_cast<int32>(Which)])
			{
				OutError = FString::Printf(TEXT("the envelope key %s appears twice"), *FString(EnvelopeKeyNames[static_cast<int32>(Which)]));
				return false;
			}
			bSeen[static_cast<int32>(Which)] = true;
			bool bRead = false;
			switch (Which)
			{
			case EEnvelopeKey::Contract: bRead = ReadContract(); break;
			case EEnvelopeKey::Epoch: bRead = ReadHeaderValue(Reader, OutHeader.Epoch, OutError); break;
			case EEnvelopeKey::Seq: bRead = ReadHeaderValue(Reader, OutHeader.Seq, OutError); break;
			case EEnvelopeKey::Fields: bRead = ReadFields(); break;
			case EEnvelopeKey::Other: bRead = Reader.Skip(CrowdyExec::MaxDepth, OutError); break;
			default: bRead = ReadEnvelopeMemberKey(Reader, Which, OutMembers, OutError); break;
			}
			if (!bRead)
			{
				return false;
			}
		}
		if (!Reader.AtEnd())
		{
			OutError = TEXT("unexpected bytes after the message");
			return false;
		}
		if (!bSeen[static_cast<int32>(EEnvelopeKey::Epoch)] || !bSeen[static_cast<int32>(EEnvelopeKey::Seq)])
		{
			OutError = TEXT("the message carries no epoch or seq");
			return false;
		}
		return true;
	}

	enum class ERecordsKey : uint8
	{
		Contract,
		Epoch,
		Seq,
		RSeq,
		Records,
		Removed,
		Restricted,
		More,
		Other
	};

	/** In ERecordsKey order. */
	const ANSICHAR* const RecordsKeyNames[] = {"contract", "epoch", "seq", "rseq", "records", "removed", "restricted", "more"};

	ERecordsKey RecordsKeyOf(const FCrowdyExecToken& Key)
	{
		for (int32 Index = 0; Index < static_cast<int32>(ERecordsKey::Other); ++Index)
		{
			if (KeyIs(Key, RecordsKeyNames[Index]))
			{
				return static_cast<ERecordsKey>(Index);
			}
		}
		return ERecordsKey::Other;
	}

	constexpr uint32 RecordsKeyBit(ERecordsKey Key)
	{
		return 1u << static_cast<uint32>(Key);
	}

	/** The envelope keys each records message always carries. */
	uint32 RequiredRecordsKeys(ECrowdyExecRecordsMessage Message)
	{
		const uint32 Paged = RecordsKeyBit(ERecordsKey::RSeq) | RecordsKeyBit(ERecordsKey::Records) | RecordsKeyBit(ERecordsKey::More);
		switch (Message)
		{
		case ECrowdyExecRecordsMessage::Read:
			return Paged | RecordsKeyBit(ERecordsKey::Contract) | RecordsKeyBit(ERecordsKey::Epoch) | RecordsKeyBit(ERecordsKey::Seq);
		case ECrowdyExecRecordsMessage::Push:
			return RecordsKeyBit(ERecordsKey::Epoch) | RecordsKeyBit(ERecordsKey::Seq) | RecordsKeyBit(ERecordsKey::RSeq) | RecordsKeyBit(ERecordsKey::Records)
				| RecordsKeyBit(ERecordsKey::Removed) | RecordsKeyBit(ERecordsKey::Restricted);
		default:
			return Paged;
		}
	}

	/** A record id or a team as the server keeps them: at most MaxRecordIdBytes with no control character. */
	bool ReadRecordText(FCodecContext& Ctx, const FCrowdyExecToken& Token, int32 MinBytes, const TCHAR* What, FString& OutText)
	{
		if (Token.Type != ECrowdyExecToken::String)
		{
			return Ctx.FailExpected(What, Token);
		}
		if (Token.Count < MinBytes || Token.Count > CrowdyExec::MaxRecordIdBytes)
		{
			return Ctx.Fail(FString::Printf(TEXT("%s of %d bytes, not %d to %d"), What, Token.Count, MinBytes, CrowdyExec::MaxRecordIdBytes));
		}
		OutText = FromUtf8(Token.Data, Token.Count);
		const int32 Control = OutText.FindLastCharByPredicate([](TCHAR Char) { return Char < 0x20 || (Char >= 0x7f && Char <= 0x9f); });
		return Control == INDEX_NONE || Ctx.Fail(FString::Printf(TEXT("%s holds a control character"), What));
	}

	struct FRecordsDecode
	{
		ECrowdyExecRecordsMessage Message;
		const FInstancedStruct& Defaults;
		TFunctionRef<const void*(const FString&)> FindStored;
	};

	/** A record's fields: a read's over the defaults, a push's or changes' over the stored record, or the defaults for a new one. */
	bool ReadRecordFields(FCodecContext& Ctx, FCrowdyExecReader& Reader, const FRecordsDecode& Decode, FCrowdyExecRecordUpdate& Out)
	{
		FCrowdyExecToken Fields;
		if (!Reader.Next(Fields, Ctx.Reason))
		{
			return false;
		}
		if (Fields.Type != ECrowdyExecToken::Map)
		{
			return Ctx.FailExpected(TEXT("a map of fields"), Fields);
		}
		const void* Stored = Decode.Message == ECrowdyExecRecordsMessage::Read ? nullptr : Decode.FindStored(Out.Id);
		Out.Values.InitializeAs(Decode.Defaults.GetScriptStruct(), static_cast<const uint8*>(Stored ? Stored : Decode.Defaults.GetMemory()));
		Out.Fields.Init(false, Ctx.Layout.Structs[Ctx.Layout.StateStruct].Fields.Num());
		return ReadStructBody(Ctx, Ctx.Layout.StateStruct, Out.Values.GetMutableMemory(), Reader, Fields.Count, 1, nullptr, true, &Out.Fields);
	}

	/** One key of a record: its fields, owner or team, each at most once; other keys are skipped. */
	bool ReadRecordKey(FCodecContext& Ctx, FCrowdyExecReader& Reader, const FRecordsDecode& Decode, bool& bOutFields, FCrowdyExecRecordUpdate& Out)
	{
		FCrowdyExecToken Key;
		if (!Reader.Next(Key, Ctx.Reason))
		{
			return false;
		}
		if (Key.Type != ECrowdyExecToken::String)
		{
			return Ctx.FailExpected(TEXT("a record key"), Key);
		}
		const bool bFields = KeyIs(Key, "fields");
		const bool bOwner = KeyIs(Key, "owner");
		const bool bTeam = KeyIs(Key, "team");
		if ((bFields && bOutFields) || (bOwner && Out.bHasOwner) || (bTeam && Out.bHasTeam))
		{
			return Ctx.Fail(FString::Printf(TEXT("the record key %s appears twice"), *FromUtf8(Key.Data, Key.Count)));
		}
		bOutFields |= bFields;
		Out.bHasOwner |= bOwner;
		Out.bHasTeam |= bTeam;
		FCrowdyExecToken Value;
		if (bFields)
		{
			return ReadRecordFields(Ctx, Reader, Decode, Out);
		}
		if (bOwner)
		{
			return Reader.Next(Value, Ctx.Reason) && ReadEnvelopeUserId(Value, Out.Owner, Ctx.Reason);
		}
		if (bTeam)
		{
			return Reader.Next(Value, Ctx.Reason) && ReadRecordText(Ctx, Value, 0, TEXT("a team"), Out.Team);
		}
		return Reader.Skip(CrowdyExec::MaxDepth - 2, Ctx.Reason);
	}

	/** One entry of a records map: the id, then a map with its fields, and its owner and team where the message carries them. */
	bool ReadRecordEntry(FCodecContext& Ctx, FCrowdyExecReader& Reader, const FRecordsDecode& Decode, FCrowdyExecRecordUpdate& Out)
	{
		FCrowdyExecToken Id;
		FCrowdyExecToken Body;
		if (!Reader.Next(Id, Ctx.Reason) || !ReadRecordText(Ctx, Id, 1, TEXT("a record id"), Out.Id) || !Reader.Next(Body, Ctx.Reason))
		{
			return false;
		}
		if (Body.Type != ECrowdyExecToken::Map)
		{
			return Ctx.FailExpected(TEXT("a record"), Body);
		}
		bool bFields = false;
		for (int32 Index = 0; Index < Body.Count; ++Index)
		{
			if (!ReadRecordKey(Ctx, Reader, Decode, bFields, Out))
			{
				return false;
			}
		}
		if (!bFields)
		{
			return Ctx.Fail(TEXT("the record carries no fields"));
		}
		const bool bRead = Decode.Message == ECrowdyExecRecordsMessage::Read;
		return !bRead || (Out.bHasOwner && Out.bHasTeam) || Ctx.Fail(TEXT("the record carries no owner or team"));
	}

	bool ReadRecordsMap(FCodecContext& Ctx, FCrowdyExecReader& Reader, const FRecordsDecode& Decode, TArray<FCrowdyExecRecordUpdate>& Out)
	{
		FCrowdyExecToken Records;
		if (!Reader.Next(Records, Ctx.Reason))
		{
			return false;
		}
		if (Records.Type != ECrowdyExecToken::Map)
		{
			return Ctx.FailExpected(TEXT("a map of records"), Records);
		}
		if (!CountElements(Ctx, Records.Count))
		{
			return false;
		}
		// The reader refused a count over MaxElements or over the bytes left, so this reserve is bounded.
		Out.Reset(Records.Count);
		for (int32 Index = 0; Index < Records.Count; ++Index)
		{
			FCrowdyExecRecordUpdate& Update = Out.AddDefaulted_GetRef();
			if (!ReadRecordEntry(Ctx, Reader, Decode, Update))
			{
				Ctx.Path = TEXT(" record ") + Quoted(Update.Id) + Ctx.Path;
				return false;
			}
		}
		return true;
	}

	bool ReadRemovedIds(FCodecContext& Ctx, FCrowdyExecReader& Reader, TArray<FString>& Out)
	{
		FCrowdyExecToken Removed;
		if (!Reader.Next(Removed, Ctx.Reason))
		{
			return false;
		}
		if (Removed.Type != ECrowdyExecToken::Array)
		{
			return Ctx.FailExpected(TEXT("an array of record ids"), Removed);
		}
		if (!CountElements(Ctx, Removed.Count))
		{
			return false;
		}
		Out.Reset(Removed.Count);
		for (int32 Index = 0; Index < Removed.Count; ++Index)
		{
			FCrowdyExecToken Id;
			if (!Reader.Next(Id, Ctx.Reason) || !ReadRecordText(Ctx, Id, 1, TEXT("a record id"), Out.AddDefaulted_GetRef()))
			{
				return false;
			}
		}
		return true;
	}

	bool ReadRecordsKey(FCodecContext& Ctx, FCrowdyExecReader& Reader, ERecordsKey Which, const FRecordsDecode& Decode, FCrowdyExecRecordsMessage& Out)
	{
		FCrowdyExecToken Value;
		bool bHas = false;
		switch (Which)
		{
		case ERecordsKey::Contract:
			return Reader.Next(Value, Ctx.Reason) && ((Value.Type == ECrowdyExecToken::UInt && Value.UInt == static_cast<uint64>(CrowdyExec::RecordsContractVersion))
				|| Ctx.Fail(ContractError(&Value, CrowdyExec::RecordsContractVersion)));
		case ERecordsKey::Epoch: return ReadHeaderValue(Reader, Out.Epoch, Ctx.Reason);
		case ERecordsKey::Seq: return ReadHeaderValue(Reader, Out.Seq, Ctx.Reason);
		case ERecordsKey::RSeq: return ReadHeaderValue(Reader, Out.RSeq, Ctx.Reason);
		case ERecordsKey::Records: return ReadRecordsMap(Ctx, Reader, Decode, Out.Records);
		case ERecordsKey::Removed: return ReadRemovedIds(Ctx, Reader, Out.Removed);
		case ERecordsKey::Restricted: return Reader.Next(Value, Ctx.Reason) && ReadEnvelopeFlag(Value, Out.bRestricted, bHas, Ctx.Reason);
		case ERecordsKey::More: return Reader.Next(Value, Ctx.Reason) && ReadEnvelopeFlag(Value, Out.bMore, bHas, Ctx.Reason);
		default: return Reader.Skip(CrowdyExec::MaxDepth, Ctx.Reason);
		}
	}

	/** A records message: every key its kind always carries, each at most once; other keys are skipped. */
	bool ReadRecordsEnvelope(FCodecContext& Ctx, FCrowdyExecReader& Reader, const FRecordsDecode& Decode, FCrowdyExecRecordsMessage& Out)
	{
		FCrowdyExecToken Envelope;
		if (!Reader.Next(Envelope, Ctx.Reason))
		{
			return false;
		}
		if (Envelope.Type != ECrowdyExecToken::Map)
		{
			return Ctx.FailExpected(TEXT("a map"), Envelope);
		}
		uint32 Seen = 0;
		for (int32 Index = 0; Index < Envelope.Count; ++Index)
		{
			FCrowdyExecToken Key;
			if (!Reader.Next(Key, Ctx.Reason))
			{
				return false;
			}
			if (Key.Type != ECrowdyExecToken::String)
			{
				return Ctx.FailExpected(TEXT("a field name"), Key);
			}
			const ERecordsKey Which = RecordsKeyOf(Key);
			if (Which != ERecordsKey::Other && (Seen & RecordsKeyBit(Which)) != 0)
			{
				return Ctx.Fail(FString::Printf(TEXT("the envelope key %s appears twice"), *FString(RecordsKeyNames[static_cast<int32>(Which)])));
			}
			Seen |= RecordsKeyBit(Which);
			if (!ReadRecordsKey(Ctx, Reader, Which, Decode, Out))
			{
				return false;
			}
		}
		if (!Reader.AtEnd())
		{
			return Ctx.Fail(TEXT("unexpected bytes after the message"));
		}
		const uint32 Missing = RequiredRecordsKeys(Decode.Message) & ~Seen;
		if (Missing == 0)
		{
			return true;
		}
		// A message of another format says so, rather than naming a key it lacks.
		if ((Missing & RecordsKeyBit(ERecordsKey::Contract)) != 0)
		{
			return Ctx.Fail(ContractError(nullptr, CrowdyExec::RecordsContractVersion));
		}
		return Ctx.Fail(FString::Printf(TEXT("the message carries no %s"), *FString(RecordsKeyNames[FMath::CountTrailingZeros(Missing)])));
	}
}

uint32 CrowdyExec::GetStructGeneration()
{
	return GStructGeneration.load();
}

void CrowdyExec::NotifyStructsChanged()
{
	GStructGeneration.fetch_add(1);
}

FInstancedPropertyBag CrowdyExec::ToList(const FInstancedStruct& Values)
{
	FInstancedPropertyBag List;
	const UPropertyBag* Bag = Cast<UPropertyBag>(Values.GetScriptStruct());
	if (!Bag)
	{
		return List;
	}
	List.InitializeFromBagStruct(Bag);
	Bag->CopyScriptStruct(List.GetMutableValue().GetMemory(), Values.GetMemory());
	return List;
}

bool CrowdyExec::BuildLayout(const UCrowdyServerObjectDefinition& Definition, FCrowdyExecLayout& Out, FString& OutError)
{
	if (Definition.BakedStructs.IsEmpty() && Definition.IsFunctionLibrary())
	{
		return true;
	}
	if (Definition.BakedStructs.IsEmpty())
	{
		OutError = FString::Printf(TEXT("%s has no field tables; fix the problems it reports and save it"), *Definition.GetName());
		return false;
	}
	for (const FCrowdyExecBakedEnum& Baked : Definition.BakedEnums)
	{
		if (!Baked.Enum || Baked.Values.Num() != Baked.ServerNames.Num() || Baked.Values.Num() != Baked.EnumeratorNames.Num())
		{
			OutError = FString::Printf(TEXT("%s has a damaged enum table; save it again"), *Definition.GetName());
			return false;
		}
		if (!EnumMatchesTable(Baked))
		{
			OutError = FString::Printf(TEXT("%s has changed since %s was saved; save the definition again"), *Baked.Enum->GetName(), *Definition.GetName());
			return false;
		}
		FCrowdyExecEnum& Enum = Out.Enums.AddDefaulted_GetRef();
		Enum.Enum = Baked.Enum;
		Enum.Values = Baked.Values;
		Enum.Names = Baked.ServerNames;
		for (const FString& Name : Baked.ServerNames)
		{
			Enum.Keys.Add(ToUtf8(Name));
		}
	}
	for (const FCrowdyExecBakedStruct& Baked : Definition.BakedStructs)
	{
		const UScriptStruct* Found = Baked.List.IsEmpty() ? Baked.Struct.Get() : Definition.FindListStruct(Baked.List);
		if (!Found)
		{
			OutError = FString::Printf(TEXT("%s names a struct that no longer exists; save it again"), *Definition.GetName());
			return false;
		}
		FCrowdyExecStruct& Struct = Out.Structs.AddDefaulted_GetRef();
		Struct.Struct = Found;
		Struct.DisplayName = Baked.List.IsEmpty() ? DisplayName(Found) : Baked.List;
	}
	for (int32 StructIndex = 0; StructIndex < Definition.BakedStructs.Num(); ++StructIndex)
	{
		const FCrowdyExecBakedStruct& Baked = Definition.BakedStructs[StructIndex];
		const UScriptStruct* Resolved = Out.Structs[StructIndex].Struct;
		const FString& StructName = Out.Structs[StructIndex].DisplayName;
		int32 Travelling = 0;
		for (TFieldIterator<FProperty> It(Resolved); It; ++It)
		{
			Travelling += IsTravellingProperty(*It) ? 1 : 0;
		}
		if (Travelling != Baked.Fields.Num() + CountPresenceFlags(Baked))
		{
			OutError = FString::Printf(TEXT("%s has changed since %s was saved; save the definition again"), *StructName, *Definition.GetName());
			return false;
		}
		for (const FCrowdyExecBakedField& BakedField : Baked.Fields)
		{
			const FProperty* Property = FindBakedProperty(Resolved, BakedField);
			if (!Property)
			{
				OutError = FString::Printf(TEXT("%s has no field %s any more; save %s again"), *StructName, *BakedField.ServerName, *Definition.GetName());
				return false;
			}
			FCrowdyExecField Field;
			Field.Name = BakedField.ServerName;
			Field.Key = ToUtf8(BakedField.ServerName);
			Field.bWatched = BakedField.bWatched;
			Field.bRestricted = BakedField.Audience != ECrowdyServerFieldAudience::Everyone;
			if (!BakedField.PresenceProperty.IsNone())
			{
				Field.Presence = FindFProperty<FBoolProperty>(Resolved, BakedField.PresenceProperty);
				if (!Field.Presence)
				{
					OutError = FString::Printf(TEXT("%s has no field %s any more; save %s again"), *StructName, *BakedField.PresenceProperty.ToString(), *Definition.GetName());
					return false;
				}
				Out.Structs[StructIndex].bHasPresence = true;
			}
			FString TypeError;
			if (!ResolveType(Out, Property, Field.Type, TypeError))
			{
				OutError = StructName + TEXT(".") + BakedField.ServerName + TEXT(": ") + TypeError;
				return false;
			}
			Out.Structs[StructIndex].Fields.Add(MoveTemp(Field));
		}
	}
	Out.StateStruct = Out.FindStruct(Definition.GetStateStruct());
	Out.RecordStruct = Out.FindStruct(Definition.GetRecordStruct());
	return true;
}

bool CrowdyExec::Encode(const UCrowdyServerObjectDefinition& Definition, const UScriptStruct* Struct, const void* Value,
	TArray<uint8>& OutBytes, FString& OutError, TConstArrayView<FString> OnlyFields)
{
	OutBytes.Reset();
	FCrowdyExecWriter Writer(OutBytes);
	if (!Struct)
	{
		Writer.MapHeader(0);
		return true;
	}
	const FCrowdyExecLayout* Layout = Definition.ResolveLayout(OutError);
	if (!Layout)
	{
		return false;
	}
	const int32 StructIndex = Layout->FindStruct(Struct);
	if (StructIndex == INDEX_NONE)
	{
		OutError = FString::Printf(TEXT("%s is not one of %s's structs"), *NameIn(Definition, Struct), *Definition.GetName());
		return false;
	}
	FCodecContext Ctx(*Layout);
	if (!WriteStruct(Ctx, StructIndex, Value, Writer, 1, OnlyFields))
	{
		OutError = Ctx.Error(Layout->Structs[StructIndex].DisplayName);
		OutBytes.Reset();
		return false;
	}
	if (OutBytes.Num() > MaxPayloadBytes)
	{
		OutError = FString::Printf(TEXT("%s: the message is %d bytes, over the limit of %d"), *Layout->Structs[StructIndex].DisplayName, OutBytes.Num(), MaxPayloadBytes);
		OutBytes.Reset();
		return false;
	}
	return true;
}

bool CrowdyExec::Decode(const UCrowdyServerObjectDefinition& Definition, const UScriptStruct& Struct, TConstArrayView<uint8> Bytes,
	void* Value, FString& OutError, const void* Defaults)
{
	return DecodeWritten(Definition, Struct, Bytes, Value, nullptr, OutError, Defaults);
}

bool CrowdyExec::DecodeWritten(const UCrowdyServerObjectDefinition& Definition, const UScriptStruct& Struct, TConstArrayView<uint8> Bytes,
	void* Value, TBitArray<>* OutWritten, FString& OutError, const void* Defaults)
{
	if (Bytes.Num() > MaxPayloadBytes)
	{
		OutError = FString::Printf(TEXT("%s: the message is %d bytes, over the limit of %d"), *NameIn(Definition, &Struct), Bytes.Num(), MaxPayloadBytes);
		return false;
	}
	const FCrowdyExecLayout* Layout = Definition.ResolveLayout(OutError);
	if (!Layout)
	{
		return false;
	}
	const int32 StructIndex = Layout->FindStruct(&Struct);
	if (StructIndex == INDEX_NONE)
	{
		OutError = FString::Printf(TEXT("%s is not one of %s's structs"), *NameIn(Definition, &Struct), *Definition.GetName());
		return false;
	}
	FInstancedStruct Decoded;
	if (Defaults)
	{
		Decoded.InitializeAs(&Struct, static_cast<const uint8*>(Defaults));
	}
	else
	{
		Definition.InitializeValues(&Struct, Decoded);
	}
	FCodecContext Ctx(*Layout);
	Ctx.bGameKit = Definition.IsGameKitStarter();
	if (OutWritten)
	{
		OutWritten->Init(false, Layout->Structs[StructIndex].Fields.Num());
	}
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecToken Token;
	const bool bRead = Reader.Next(Token, Ctx.Reason)
		&& (Token.Type == ECrowdyExecToken::Map ? ReadStructBody(Ctx, StructIndex, Decoded.GetMutableMemory(), Reader, Token.Count, 1, nullptr, false, OutWritten)
			: ReadBareValue(Ctx, StructIndex, Decoded.GetMutableMemory(), Reader, Token))
		&& (Reader.AtEnd() || Ctx.Fail(TEXT("unexpected bytes after the message")));
	if (!bRead)
	{
		OutError = Ctx.Error(Layout->Structs[StructIndex].DisplayName);
		return false;
	}
	Struct.CopyScriptStruct(Value, Decoded.GetMemory());
	return true;
}

bool CrowdyExec::ReadStateHeader(TConstArrayView<uint8> Bytes, FCrowdyExecStateHeader& OutHeader, FString& OutError)
{
	if (Bytes.Num() > MaxPayloadBytes)
	{
		OutError = FString::Printf(TEXT("the message is %d bytes, over the limit of %d"), Bytes.Num(), MaxPayloadBytes);
		return false;
	}
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecStateHeader Header;
	FCrowdyExecMembersView Members;
	auto SkipValue = [&Reader, &OutError]() { return Reader.Skip(MaxDepth, OutError); };
	if (!ReadEnvelope(Reader, Header, Members, OutError, SkipValue, SkipValue))
	{
		return false;
	}
	OutHeader = Header;
	return true;
}

namespace
{
	bool ReadKitKind(FCrowdyExecReader& Reader, ECrowdyExecKitKind& OutKind, FString& OutError)
	{
		FCrowdyExecToken Value;
		if (!Reader.Next(Value, OutError))
		{
			return false;
		}
		// In ECrowdyExecKitKind order.
		const ANSICHAR* const KindNames[] = {"snapshot", "delta", "changed", "event"};
		for (int32 Index = 0; Value.Type == ECrowdyExecToken::String && Index < UE_ARRAY_COUNT(KindNames); ++Index)
		{
			if (KeyIs(Value, KindNames[Index]))
			{
				OutKind = static_cast<ECrowdyExecKitKind>(Index);
				return true;
			}
		}
		OutError = Value.Type == ECrowdyExecToken::String ? FString(TEXT("a message kind this client does not read")) : ExpectedText(TEXT("a message kind"), Value);
		return false;
	}
}

bool CrowdyExec::ReadKitHeader(TConstArrayView<uint8> Bytes, FCrowdyExecKitHeader& OutHeader, FString& OutError)
{
	if (Bytes.Num() > MaxPayloadBytes)
	{
		OutError = FString::Printf(TEXT("the message is %d bytes, over the limit of %d"), Bytes.Num(), MaxPayloadBytes);
		return false;
	}
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecToken Message;
	if (!Reader.Next(Message, OutError))
	{
		return false;
	}
	if (Message.Type != ECrowdyExecToken::Map)
	{
		OutError = ExpectedText(TEXT("a map"), Message);
		return false;
	}
	FCrowdyExecKitHeader Header;
	uint64 Version = 0;
	// v, epoch, seq and kind, each read once.
	bool bSeen[4] = {};
	for (int32 Index = 0; Index < Message.Count; ++Index)
	{
		FCrowdyExecToken Key;
		if (!Reader.Next(Key, OutError))
		{
			return false;
		}
		if (Key.Type != ECrowdyExecToken::String)
		{
			OutError = ExpectedText(TEXT("a field name"), Key);
			return false;
		}
		const int32 Which = KeyIs(Key, "v") ? 0 : KeyIs(Key, "epoch") ? 1 : KeyIs(Key, "seq") ? 2 : KeyIs(Key, "kind") ? 3 : INDEX_NONE;
		if (Which != INDEX_NONE && bSeen[Which])
		{
			OutError = TEXT("a reserved key appears twice");
			return false;
		}
		const bool bRead = Which == 0 ? ReadHeaderValue(Reader, Version, OutError)
			: Which == 1 ? ReadHeaderValue(Reader, Header.Epoch, OutError)
			: Which == 2 ? ReadHeaderValue(Reader, Header.Seq, OutError)
			: Which == 3 ? ReadKitKind(Reader, Header.Kind, OutError)
			: Reader.Skip(MaxDepth, OutError);
		if (!bRead)
		{
			return false;
		}
		if (Which != INDEX_NONE)
		{
			bSeen[Which] = true;
		}
	}
	if (!Reader.AtEnd())
	{
		OutError = TEXT("unexpected bytes after the message");
		return false;
	}
	if (!bSeen[0] || !bSeen[1] || !bSeen[2] || !bSeen[3])
	{
		OutError = TEXT("the message is not a Game Kit message: it lacks v, epoch, seq or kind");
		return false;
	}
	if (Version != static_cast<uint64>(KitProtocolVersion))
	{
		OutError = FString::Printf(TEXT("a Game Kit message of version %llu, which this client does not read"), Version);
		return false;
	}
	OutHeader = Header;
	return true;
}

bool CrowdyExec::DecodeKitSnapshot(const UCrowdyServerObjectDefinition& Definition, TConstArrayView<uint8> Bytes, void* State,
	FCrowdyExecStateHeader& OutHeader, FString& OutError, TBitArray<>* OutCarried)
{
	const UScriptStruct* StateStruct = Definition.GetStateStruct();
	if (!StateStruct)
	{
		OutError = FString::Printf(TEXT("%s has no State struct"), *Definition.GetName());
		return false;
	}
	FCrowdyExecKitHeader Header;
	if (!ReadKitHeader(Bytes, Header, OutError))
	{
		return false;
	}
	if (Header.Kind != ECrowdyExecKitKind::Snapshot)
	{
		OutError = TEXT("the message is not a snapshot");
		return false;
	}
	// The reserved keys are no field of the State, so the decode skips them as it skips any key the State lacks.
	if (!DecodeWritten(Definition, *StateStruct, Bytes, State, OutCarried, OutError))
	{
		return false;
	}
	OutHeader.Epoch = Header.Epoch;
	OutHeader.Seq = Header.Seq;
	return true;
}

bool CrowdyExec::ReadKitChanged(TConstArrayView<uint8> Bytes, TArray<int64>& OutWho, FString& OutWhat, FString& OutError)
{
	FCrowdyExecKitHeader Header;
	if (!ReadKitHeader(Bytes, Header, OutError))
	{
		return false;
	}
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecToken Message;
	if (!Reader.Next(Message, OutError))
	{
		return false;
	}
	TArray<int64> Who;
	FString What;
	bool bWho = false;
	bool bWhat = false;
	for (int32 Index = 0; Index < Message.Count; ++Index)
	{
		FCrowdyExecToken Key;
		FCrowdyExecToken Value;
		if (!Reader.Next(Key, OutError))
		{
			return false;
		}
		if (Key.Type != ECrowdyExecToken::String)
		{
			OutError = ExpectedText(TEXT("a field name"), Key);
			return false;
		}
		if (!KeyIs(Key, "who") && !KeyIs(Key, "what"))
		{
			if (!Reader.Skip(MaxDepth, OutError))
			{
				return false;
			}
			continue;
		}
		if (!Reader.Next(Value, OutError))
		{
			return false;
		}
		const bool bWhoKey = KeyIs(Key, "who");
		if (bWhoKey ? bWho : bWhat)
		{
			OutError = TEXT("who or what appears twice");
			return false;
		}
		if (bWhoKey)
		{
			if (!ReadEnvelopeMemberList(Reader, Value, Who, OutError))
			{
				return false;
			}
			bWho = true;
			continue;
		}
		if (Value.Type != ECrowdyExecToken::String)
		{
			OutError = ExpectedText(TEXT("a name"), Value);
			return false;
		}
		What = FromUtf8(Value.Data, Value.Count);
		bWhat = true;
	}
	if (!Reader.AtEnd())
	{
		OutError = TEXT("unexpected bytes after the message");
		return false;
	}
	if (!bWho || !bWhat)
	{
		OutError = TEXT("a changed message carries who and what");
		return false;
	}
	OutWho = MoveTemp(Who);
	OutWhat = MoveTemp(What);
	return true;
}

bool CrowdyExec::DecodeKitVariable(const UCrowdyServerObjectDefinition& Definition, const FProperty& Variable, TConstArrayView<uint8> Bytes, void* State, FString& OutError)
{
	if (Bytes.Num() > MaxPayloadBytes)
	{
		OutError = FString::Printf(TEXT("the answer is %d bytes, over the limit of %d"), Bytes.Num(), MaxPayloadBytes);
		return false;
	}
	const FCrowdyExecLayout* Layout = Definition.ResolveLayout(OutError);
	if (!Layout || Layout->StateStruct == INDEX_NONE)
	{
		OutError = Layout ? FString::Printf(TEXT("%s has no State struct"), *Definition.GetName()) : OutError;
		return false;
	}
	const FCrowdyExecStruct& StateLayout = Layout->Structs[Layout->StateStruct];
	const FCrowdyExecField* Field = StateLayout.Fields.FindByPredicate([Layout, &Variable](const FCrowdyExecField& Each) { return Layout->Types[Each.Type].Property == &Variable; });
	if (!Field)
	{
		OutError = FString::Printf(TEXT("%s is not a variable of %s"), *Variable.GetAuthoredName(), *StateLayout.DisplayName);
		return false;
	}
	FCodecContext Ctx(*Layout);
	Ctx.bGameKit = true;
	TGuardValue<const FCrowdyExecStruct*> StructGuard(Ctx.Struct, &StateLayout);
	TGuardValue<const FCrowdyExecField*> FieldGuard(Ctx.Field, Field);
	// Read into a fresh value of the variable's own, so a failed answer leaves the State as it was.
	void* Fresh = FMemory::Malloc(Variable.GetSize(), Variable.GetMinAlignment());
	Variable.InitializeValue(Fresh);
	ON_SCOPE_EXIT
	{
		Variable.DestroyValue(Fresh);
		FMemory::Free(Fresh);
	};
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecToken Answer;
	ERead Result = ERead::Failed;
	const bool bRead = Reader.Next(Answer, Ctx.Reason) && (Result = ReadEntryWithToken(Ctx, Field->Type, Fresh, Reader, Answer, 2)) != ERead::Failed
		&& (Reader.AtEnd() || Ctx.Fail(TEXT("unexpected bytes after the answer")));
	if (!bRead)
	{
		OutError = Ctx.Error(StateLayout.DisplayName + TEXT(".") + Field->Name);
		return false;
	}
	Variable.CopySingleValue(Variable.ContainerPtrToValuePtr<void>(State), Fresh);
	if (Field->Presence)
	{
		Field->Presence->SetPropertyValue_InContainer(State, Result == ERead::Written && Answer.Type != ECrowdyExecToken::Nil);
	}
	return true;
}

namespace
{
	struct FKitMemberRead
	{
		FCrowdyExecKitMember Member;
		bool bId = false;
		bool bProps = false;
		bool bRemoved = false;
	};

	const FCrowdyExecField* FindKitRecordField(const FCodecContext& Ctx, const TCHAR* ServerName)
	{
		return Ctx.Layout.Structs[Ctx.Layout.RecordStruct].Fields.FindByPredicate([ServerName](const FCrowdyExecField& Each)
		{
			return FCString::Strcmp(*Each.Name, ServerName) == 0;
		});
	}

	bool ReadKitRecordField(FCodecContext& Ctx, const FCrowdyExecField& Field, FCrowdyExecReader& Reader, const FCrowdyExecToken& Value, int32 Depth,
		FCrowdyExecKitMember& Out)
	{
		TGuardValue<const FCrowdyExecStruct*> StructGuard(Ctx.Struct, &Ctx.Layout.Structs[Ctx.Layout.RecordStruct]);
		TGuardValue<const FCrowdyExecField*> FieldGuard(Ctx.Field, &Field);
		return ReadFieldWithToken(Ctx, Field, Out.Values.GetMutableMemory(), Reader, Value, Depth + 1) != ERead::Failed;
	}

	/** A member's id is a whole number, kept as its decimal text; it also fills the Record struct's id field when it has one. */
	bool ReadKitMemberId(FCodecContext& Ctx, FCrowdyExecReader& Reader, int32 Depth, FCrowdyExecKitMember& Out)
	{
		FCrowdyExecToken Value;
		if (!Reader.Next(Value, Ctx.Reason))
		{
			return false;
		}
		if (Value.Type != ECrowdyExecToken::UInt && Value.Type != ECrowdyExecToken::Int)
		{
			return Ctx.FailExpected(TEXT("a member id"), Value);
		}
		Out.Id = Value.Type == ECrowdyExecToken::UInt ? FString::Printf(TEXT("%llu"), Value.UInt) : FString::Printf(TEXT("%lld"), Value.Int);
		const FCrowdyExecField* Field = FindKitRecordField(Ctx, TEXT("id"));
		return !Field || ReadKitRecordField(Ctx, *Field, Reader, Value, Depth, Out);
	}

	/** A member's type_name, such as Mob, fills the Record struct's type_name field when it has one, as a collection of several shapes does. */
	bool ReadKitMemberTypeName(FCodecContext& Ctx, FCrowdyExecReader& Reader, int32 Depth, FCrowdyExecKitMember& Out)
	{
		const FCrowdyExecField* Field = FindKitRecordField(Ctx, TEXT("type_name"));
		if (!Field)
		{
			return Reader.Skip(CrowdyExec::MaxDepth - Depth, Ctx.Reason);
		}
		FCrowdyExecToken Value;
		return Reader.Next(Value, Ctx.Reason) && ReadKitRecordField(Ctx, *Field, Reader, Value, Depth, Out);
	}

	/** Reads Key's value into Read when Key is id, type_name, props or removed, id, props and removed at most once; skips any other key's value. Depth is the member map's. */
	bool ReadKitMemberKey(FCodecContext& Ctx, FCrowdyExecReader& Reader, const FCrowdyExecToken& Key, int32 Depth, FKitMemberRead& Read)
	{
		const bool bId = KeyIs(Key, "id");
		const bool bProps = KeyIs(Key, "props");
		const bool bRemoved = KeyIs(Key, "removed");
		if ((bId && Read.bId) || (bProps && Read.bProps) || (bRemoved && Read.bRemoved))
		{
			return Ctx.Fail(FString::Printf(TEXT("the member key %s appears twice"), *FromUtf8(Key.Data, Key.Count)));
		}
		Read.bId |= bId;
		Read.bProps |= bProps;
		Read.bRemoved |= bRemoved;
		FCrowdyExecToken Value;
		bool bHas = false;
		if (bId)
		{
			return ReadKitMemberId(Ctx, Reader, Depth, Read.Member);
		}
		if (KeyIs(Key, "type_name"))
		{
			return ReadKitMemberTypeName(Ctx, Reader, Depth, Read.Member);
		}
		if (bRemoved)
		{
			return Reader.Next(Value, Ctx.Reason) && ReadEnvelopeFlag(Value, Read.Member.bRemoved, bHas, Ctx.Reason);
		}
		// A removed member's props are nil.
		if (bProps)
		{
			return Reader.Next(Value, Ctx.Reason) && (Value.Type == ECrowdyExecToken::Nil
				|| ((Value.Type == ECrowdyExecToken::Map || Ctx.FailExpected(TEXT("a map of props"), Value))
					&& ReadStructBody(Ctx, Ctx.Layout.RecordStruct, Read.Member.Values.GetMutableMemory(), Reader, Value.Count, Depth + 1)));
		}
		return Reader.Skip(CrowdyExec::MaxDepth - Depth, Ctx.Reason);
	}

	bool FinishKitMember(FCodecContext& Ctx, const FKitMemberRead& Read)
	{
		if (!Read.bId)
		{
			return Ctx.Fail(TEXT("a member carries no id"));
		}
		return Read.Member.bRemoved || Read.bProps || Ctx.Fail(FString::Printf(TEXT("member %s carries no props"), *Read.Member.Id));
	}

	/** A snapshot's containers: every member it holds, each a map of id, type_name, props and removed. */
	bool ReadKitContainers(FCodecContext& Ctx, FCrowdyExecReader& Reader, const FInstancedStruct& Defaults, TArray<FCrowdyExecKitMember>& Out)
	{
		FCrowdyExecToken List;
		if (!Reader.Next(List, Ctx.Reason))
		{
			return false;
		}
		if (List.Type != ECrowdyExecToken::Array)
		{
			return Ctx.FailExpected(TEXT("an array of members"), List);
		}
		if (!CountElements(Ctx, List.Count))
		{
			return false;
		}
		// The reader refused a count over MaxElements or over the bytes left, so this reserve is bounded.
		Out.Reset(List.Count);
		for (int32 Index = 0; Index < List.Count; ++Index)
		{
			FCrowdyExecToken Entry;
			if (!Reader.Next(Entry, Ctx.Reason))
			{
				return false;
			}
			if (Entry.Type != ECrowdyExecToken::Map)
			{
				return Ctx.FailExpected(TEXT("a member"), Entry);
			}
			FKitMemberRead Read;
			Read.Member.Values = Defaults;
			for (int32 KeyIndex = 0; KeyIndex < Entry.Count; ++KeyIndex)
			{
				FCrowdyExecToken Key;
				const bool bKey = Reader.Next(Key, Ctx.Reason) && (Key.Type == ECrowdyExecToken::String || Ctx.FailExpected(TEXT("a member key"), Key));
				if (!bKey || !ReadKitMemberKey(Ctx, Reader, Key, 3, Read))
				{
					return false;
				}
			}
			if (!FinishKitMember(Ctx, Read))
			{
				return false;
			}
			if (!Read.Member.bRemoved)
			{
				Out.Add(MoveTemp(Read.Member));
			}
		}
		return true;
	}
}

bool CrowdyExec::DecodeKitCollection(const UCrowdyServerObjectDefinition& Definition, TConstArrayView<uint8> Bytes, FCrowdyExecKitHeader& OutHeader,
	TArray<FCrowdyExecKitMember>& OutMembers, FString& OutError)
{
	FCrowdyExecKitHeader Header;
	if (!ReadKitHeader(Bytes, Header, OutError))
	{
		return false;
	}
	if (Header.Kind != ECrowdyExecKitKind::Snapshot && Header.Kind != ECrowdyExecKitKind::Delta)
	{
		OutError = TEXT("the message is not a snapshot or a delta");
		return false;
	}
	const FCrowdyExecLayout* Layout = Definition.ResolveLayout(OutError);
	if (!Layout)
	{
		return false;
	}
	const UScriptStruct* RecordStruct = Definition.HasKitCollection() ? Definition.GetRecordStruct() : nullptr;
	if (!RecordStruct || Layout->RecordStruct == INDEX_NONE || Layout->Structs[Layout->RecordStruct].Struct != RecordStruct)
	{
		OutError = FString::Printf(TEXT("%s has no Record struct for its collection; save it again"), *Definition.GetName());
		return false;
	}
	FInstancedStruct Defaults;
	Definition.InitializeValues(RecordStruct, Defaults);
	FCodecContext Ctx(*Layout);
	Ctx.bGameKit = true;
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecToken Message;
	const bool bSnapshot = Header.Kind == ECrowdyExecKitKind::Snapshot;
	// A delta is one member whose keys sit beside the reserved ones, which it skips.
	FKitMemberRead Delta;
	Delta.Member.Values = Defaults;
	TArray<FCrowdyExecKitMember> Members;
	bool bContainers = false;
	bool bRead = Reader.Next(Message, Ctx.Reason) && (Message.Type == ECrowdyExecToken::Map || Ctx.FailExpected(TEXT("a map"), Message));
	for (int32 Index = 0; bRead && Index < Message.Count; ++Index)
	{
		FCrowdyExecToken Key;
		bRead = Reader.Next(Key, Ctx.Reason) && (Key.Type == ECrowdyExecToken::String || Ctx.FailExpected(TEXT("a field name"), Key));
		const bool bContainersKey = bRead && bSnapshot && KeyIs(Key, "containers");
		if (bContainersKey)
		{
			bRead = (!bContainers || Ctx.Fail(TEXT("containers appears twice"))) && ReadKitContainers(Ctx, Reader, Defaults, Members);
			bContainers = true;
		}
		else if (bRead)
		{
			bRead = bSnapshot ? Reader.Skip(MaxDepth - 1, Ctx.Reason) : ReadKitMemberKey(Ctx, Reader, Key, 1, Delta);
		}
	}
	bRead = bRead && (Reader.AtEnd() || Ctx.Fail(TEXT("unexpected bytes after the message")))
		&& (bSnapshot ? bContainers || Ctx.Fail(TEXT("the snapshot carries no containers")) : FinishKitMember(Ctx, Delta));
	if (!bRead)
	{
		OutError = Ctx.Error(Layout->Structs[Layout->RecordStruct].DisplayName);
		return false;
	}
	if (!bSnapshot)
	{
		Members.Add(MoveTemp(Delta.Member));
	}
	OutHeader = Header;
	OutMembers = MoveTemp(Members);
	return true;
}

bool CrowdyExec::DecodeState(const UCrowdyServerObjectDefinition& Definition, ECrowdyExecStateMessage Message,
	TConstArrayView<uint8> Bytes, void* State, FCrowdyExecStateHeader& OutHeader, TArray<FString>& OutFields, FString& OutError,
	FCrowdyExecMembersView* OutMembers)
{
	const FCrowdyExecLayout* Layout = Definition.ResolveLayout(OutError);
	if (!Layout)
	{
		return false;
	}
	const UScriptStruct* StateStruct = Definition.GetStateStruct();
	if (!StateStruct || Layout->StateStruct == INDEX_NONE)
	{
		OutError = FString::Printf(TEXT("%s has no State struct"), *Definition.GetName());
		return false;
	}
	const FString& StateName = Layout->Structs[Layout->StateStruct].DisplayName;
	if (Layout->Structs[Layout->StateStruct].Struct != StateStruct)
	{
		OutError = FString::Printf(TEXT("%s: the State struct changed after its field tables were built; save it again"), *Definition.GetName());
		return false;
	}
	if (Bytes.Num() > MaxPayloadBytes)
	{
		OutError = FString::Printf(TEXT("%s: the message is %d bytes, over the limit of %d"), *StateName, Bytes.Num(), MaxPayloadBytes);
		return false;
	}
	// A read replaces the whole view, starting from the definition's values so a List keeps the ones players never see.
	FInstancedStruct Decoded;
	if (Message == ECrowdyExecStateMessage::Push)
	{
		Decoded.InitializeAs(StateStruct, static_cast<const uint8*>(State));
	}
	else
	{
		Definition.InitializeValues(StateStruct, Decoded);
	}

	FCodecContext Ctx(*Layout);
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecStateHeader Header;
	FCrowdyExecMembersView Members;
	TArray<FString> Seen;
	bool bContract = false;
	// Refused on sight: a message of another format could otherwise fail on a later key for a less useful reason.
	auto ReadContract = [&Reader, &Ctx, &bContract]()
	{
		FCrowdyExecToken Value;
		bContract = true;
		return Reader.Next(Value, Ctx.Reason)
			&& ((Value.Type == ECrowdyExecToken::UInt && Value.UInt == static_cast<uint64>(ContractVersion)) || Ctx.Fail(ContractError(&Value)));
	};
	auto ReadFields = [&Reader, &Ctx, &Decoded, &Seen, Layout]()
	{
		FCrowdyExecToken Value;
		return Reader.Next(Value, Ctx.Reason)
			&& (Value.Type == ECrowdyExecToken::Map || Ctx.FailExpected(TEXT("a map"), Value))
			&& ReadStructBody(Ctx, Layout->StateStruct, Decoded.GetMutableMemory(), Reader, Value.Count, 1, &Seen, true);
	};
	const bool bRead = ReadEnvelope(Reader, Header, Members, Ctx.Reason, ReadContract, ReadFields)
		&& (Message == ECrowdyExecStateMessage::Push || bContract || Ctx.Fail(ContractError(nullptr)));
	if (!bRead)
	{
		OutError = Ctx.Error(StateName);
		return false;
	}
	StateStruct->CopyScriptStruct(State, Decoded.GetMemory());
	OutHeader = Header;
	OutFields = MoveTemp(Seen);
	if (OutMembers)
	{
		*OutMembers = MoveTemp(Members);
	}
	return true;
}

bool CrowdyExec::DecodeRecords(const UCrowdyServerObjectDefinition& Definition, ECrowdyExecRecordsMessage Message, TConstArrayView<uint8> Bytes,
	TFunctionRef<const void*(const FString&)> FindStored, FCrowdyExecRecordsMessage& Out, FString& OutError)
{
	const FCrowdyExecLayout* Layout = Definition.ResolveLayout(OutError);
	if (!Layout)
	{
		return false;
	}
	const UScriptStruct* StateStruct = Definition.GetStateStruct();
	if (!StateStruct || Layout->StateStruct == INDEX_NONE || Layout->Structs[Layout->StateStruct].Struct != StateStruct)
	{
		OutError = FString::Printf(TEXT("%s: the State struct changed after its field tables were built; save it again"), *Definition.GetName());
		return false;
	}
	const FString& StateName = Layout->Structs[Layout->StateStruct].DisplayName;
	if (Bytes.Num() > MaxPayloadBytes)
	{
		OutError = FString::Printf(TEXT("%s: the message is %d bytes, over the limit of %d"), *StateName, Bytes.Num(), MaxPayloadBytes);
		return false;
	}
	// A new record starts from the definition's values, so a List keeps the ones players never see.
	FInstancedStruct Defaults;
	Definition.InitializeValues(StateStruct, Defaults);
	FCodecContext Ctx(*Layout);
	FCrowdyExecReader Reader(Bytes);
	FCrowdyExecRecordsMessage Decoded;
	const FRecordsDecode Decode{Message, Defaults, FindStored};
	if (!ReadRecordsEnvelope(Ctx, Reader, Decode, Decoded))
	{
		OutError = Ctx.Error(StateName);
		return false;
	}
	Out = MoveTemp(Decoded);
	return true;
}

#if WITH_DEV_AUTOMATION_TESTS
const FProperty* CrowdyExec::FindResolvedPropertyForTest(const UCrowdyServerObjectDefinition& Definition, const UScriptStruct& Struct,
	const FString& ServerName)
{
	FString Error;
	const FCrowdyExecLayout* Layout = Definition.ResolveLayout(Error);
	const int32 StructIndex = Layout ? Layout->FindStruct(&Struct) : INDEX_NONE;
	if (StructIndex == INDEX_NONE)
	{
		return nullptr;
	}
	for (const FCrowdyExecField& Field : Layout->Structs[StructIndex].Fields)
	{
		if (Field.Name.Equals(ServerName, ESearchCase::CaseSensitive))
		{
			return Layout->Types[Field.Type].Property;
		}
	}
	return nullptr;
}
#endif
