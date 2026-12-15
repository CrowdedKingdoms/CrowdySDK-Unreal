#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "Templates/UniquePtr.h"

class FArchive;
class FProperty;
class UScriptStruct;
class UStruct;
struct FSoftObjectPath;

/**
 * One contiguous span of a struct's memory that a binary archive moves verbatim, in the order the
 * archive visits it. Adjacent spans merge, so a fully packed struct becomes a single copy.
 */
struct FCrowdyCopyRun
{
	int32 Offset = 0;
	int32 Size = 0;

	// A bool reaches an archive as 0 or 1 rather than as whatever byte it holds, so its span is
	// normalised on the way past instead of copied. It never merges with a neighbour.
	bool bNormalisedBool = false;
};

/**
 * A struct's reflective property walk reduced to a handful of memory copies.
 *
 * Built only for a struct whose bytes are proven identical either way, over several byte patterns and
 * in both directions, so a plan can never put a byte on the wire the property walk would not have.
 */
struct FCrowdyCopyPlan
{
	TArray<FCrowdyCopyRun> Runs;
	int32 TotalBytes = 0;

	bool IsValid() const { return Runs.Num() > 0 && TotalBytes > 0; }
};

namespace CrowdyPodCopyPlan
{
	/** Builds a plan, or returns an invalid one and says why. Callers on a message path want Find. */
	CROWDYNET_API FCrowdyCopyPlan Build(const UScriptStruct* Struct, FString& OutReason);

	/**
	 * The cached plan for a struct, or null when the struct has to keep the reflective walk. A struct is
	 * walked at most once: a refusal is remembered too, so a refused struct is never walked again.
	 */
	CROWDYNET_API const FCrowdyCopyPlan* Find(const UScriptStruct* Struct);

	/**
	 * Moves the plan's bytes between the struct and the archive, in whichever direction the archive runs.
	 *
	 * False means this archive is not the shape the plan was proven against, or too few bytes remain to
	 * fill the struct, and the caller has to fall back to the reflective walk. Both are decided before
	 * anything is read or written, so that false costs the caller only the check.
	 *
	 * False also means the archive failed while the plan was running, which is the one false that arrives
	 * with bytes already moved. Consult the archive rather than repeating the call: a true is only ever
	 * given for an archive that is still good.
	 */
	CROWDYNET_API bool Apply(const FCrowdyCopyPlan& Plan, FArchive& Ar, void* Container);

	/** Drops every cached copy and wire plan. A plan is a table of byte offsets, so it dies with the reflection it came from. */
	CROWDYNET_API void InvalidateAll();

#if WITH_DEV_AUTOMATION_TESTS
	/** Plans built since the last InvalidateAll. A plan built per message rather than per struct shows here. */
	CROWDYNET_API int32 GetBuildCount();

	/** Replaces a struct's cached plan, so a test can tell a plan that ran from one that was ignored. */
	CROWDYNET_API void InstallForTests(const UScriptStruct* Struct, FCrowdyCopyPlan Plan);
#endif
}

/** How a read of received bytes ended. */
enum class ECrowdyWireRead : uint8
{
	Ok,
	/** The bytes ended before a value did. Everything read before that value stands. */
	Short,
	/** The bytes hold something no conforming writer produces. */
	Invalid
};

/** Which conventions a wire plan writes and reads. */
enum class ECrowdyWireForm : uint8
{
	/** Event and actor-state payloads: enums by entry name, sets and maps with a removed-element count of 0. */
	Payload,
	/** CrowdyState values: enums by value, no instanced structs. */
	State,
	/** RPC parameters: enums by entry name, sets and maps without the removed-element count. */
	Rpc
};

enum class ECrowdyWireOpKind : uint8
{
	Copy,
	Bool,
	Enum,
	String,
	Name,
	Text,
	Array,
	Set,
	Map,
	/** A struct that is neither the engine's nor immutable: a u32 byte length, then its fields in order. */
	Struct,
	/** A soft object or class reference, or an FSoftObjectPath: its path as one string. Nothing is loaded. */
	SoftPath,
	/** An FInstancedStruct: a u16 registered event type id (0 for empty), then that type as a Struct step. */
	Instanced,
	/** An FGameplayTag: a u32 byte length, then its name as one string. Reads only as a tag this process has. */
	Tag,
	/** An FGameplayTagContainer: a u32 count, then each explicit tag's name. Parent tags are rebuilt, never sent. */
	TagContainer
};

/** One step of a wire plan. A container or struct step is followed by its element's steps, which end at Last. */
struct FCrowdyWireOp
{
	int32 Offset = 0;

	/** Copy: bytes moved. Enum: storage width. Containers: least bytes one element takes. Instanced: its nesting depth. */
	int32 Size = 0;

	int32 Last = 0;

	/** Copy: first field end in Edges. Enum: index in Enums. Containers and Instanced: index in Props. */
	int32 Ref = INDEX_NONE;

	ECrowdyWireOpKind Kind = ECrowdyWireOpKind::Copy;
	uint8 FieldMask = 0;
	uint8 ByteMask = 0;
	uint8 Flags = 0;
};

/** An enum's entries, resolved once so no message looks a name up in reflection. */
struct FCrowdyWireEnum
{
	TArray<int64> Values;

	/** Each entry's name as the engine writes it. */
	TArray<FString> Names;

	/** Each entry's name without its type prefix, as a flags value spells its bits. */
	TArray<FString> ShortNames;

	/** What an unknown name or value reads as: the entry named None if there is one, else the enum's maximum. */
	int64 MissValue = 0;

	bool bFlags = false;
};

/**
 * A struct's or a property list's wire form, flattened into ops that one writer and one reader walk.
 *
 * The reader trusts nothing it is given: every count is bounded by the bytes left and by MaxCount before
 * anything is allocated, every bool is 0 or 1, every enum resolves to an entry, every new name is budgeted.
 */
struct FCrowdyWirePlan
{
	TArray<FCrowdyWireOp> Ops;
	TArray<int32> Edges;
	TArray<FCrowdyWireEnum> Enums;
	TArray<const FProperty*> Props;

	/** For a property list, each property's ops as [first, end). INDEX_NONE for one the caller carries itself. */
	TArray<TPair<int32, int32>> Roots;

	/** Why the plan cannot carry its struct, naming the field. Empty when it can. */
	FString Refusal;

	/** The deepest nesting any op sits at, so an instanced struct holding this type can bound the total. */
	int32 Depth = 0;

	/** Touches a Blueprint-authored struct or enum, which recompiles in place. */
	bool bVolatile = false;

	bool IsValid() const { return Refusal.IsEmpty(); }
};

/** A plan handed out by the cache, or built for this call alone when its types can change in place. */
struct FCrowdyWirePlanRef
{
	const FCrowdyWirePlan* Plan = nullptr;
	TUniquePtr<FCrowdyWirePlan> Owned;

	bool IsValid() const { return Plan != nullptr && Plan->IsValid(); }
	const FCrowdyWirePlan* operator->() const { return Plan; }
	const FCrowdyWirePlan& operator*() const { return *Plan; }
};

/** A cursor over received bytes. */
struct FCrowdyWireReader
{
	const uint8* Data = nullptr;
	int32 Num = 0;
	int32 Pos = 0;

	/** Instanced structs entered so far, so nested instances share one depth bound. */
	int32 Depth = 0;

	FCrowdyWireReader() = default;
	FCrowdyWireReader(TConstArrayView<uint8> Bytes, const int32 InPos = 0)
		: Data(Bytes.GetData()), Num(Bytes.Num()), Pos(InPos)
	{
	}

	int32 Left() const { return Num - Pos; }
};

namespace CrowdyWirePlan
{
	/** The most elements any one received container may claim. */
	inline constexpr int32 MaxCount = 65536;

	/** The deepest nesting of structs and containers a plan carries. */
	inline constexpr int32 MaxDepth = 16;

	/** The Payload plan for a struct: its fields as SerializeBin walks them. Never null for a non-null struct. */
	CROWDYNET_API FCrowdyWirePlanRef Find(const UScriptStruct* Struct);

	/**
	 * A plan for a list of properties, each read and written at its own value address, gathered only when
	 * the cache misses. A null entry is a property the caller carries itself, and so is a net-serialized
	 * engine struct in the State form. Owner and Key identify the list: a property list changes only when
	 * its owner is rebuilt, which makes it a different object. A null Owner builds for this call alone.
	 */
	CROWDYNET_API FCrowdyWirePlanRef FindForProperties(const UStruct* Owner, int64 Key, ECrowdyWireForm Form,
		TFunctionRef<void(TArray<const FProperty*>&)> GatherProperties);

	/** True when a Payload plan can carry the struct; otherwise OutReason names the field that stops it. */
	CROWDYNET_API bool CanCarry(const UScriptStruct* Struct, FString& OutReason);

	/** True when one property can be carried in the given form; otherwise OutReason names what stops it. */
	CROWDYNET_API bool CanCarry(const FProperty* Property, ECrowdyWireForm Form, FString& OutReason);

	/**
	 * True for a struct whose bytes follow its fields as this build declares them, not a form an engine serializer
	 * fixed: one with no serializer of its own that is not immutable. A layout hash has to spell its fields.
	 */
	CROWDYNET_API bool TravelsAsFields(const UScriptStruct* Struct);

	/** True for a struct a CrowdyState slot hands to the engine's own NetSerialize rather than to a plan. */
	CROWDYNET_API bool StateUsesEngineNetSerialize(const UScriptStruct* Struct);

	/**
	 * Writes ops [First, End) of the plan for the value at Base. False, with the archive marked as failed, when a
	 * value cannot be written (an instanced struct of an unregistered type, or nested too deep): what was written
	 * is not a message and must not be sent.
	 */
	CROWDYNET_API bool Write(const FCrowdyWirePlan& Plan, int32 First, int32 End, FArchive& Ar, const void* Base);

	/** Reads ops [First, End) of the plan into the value at Base, which holds a constructed value. */
	CROWDYNET_API ECrowdyWireRead Read(const FCrowdyWirePlan& Plan, int32 First, int32 End, FCrowdyWireReader& Reader,
		void* Base);

	/** Reads ops [First, End) from Bytes at the archive's position, then moves the archive past what was read. */
	CROWDYNET_API ECrowdyWireRead ReadAt(const FCrowdyWirePlan& Plan, int32 First, int32 End, TConstArrayView<uint8> Bytes,
		FArchive& Ar, void* Base);

	inline bool Write(const FCrowdyWirePlan& Plan, FArchive& Ar, const void* Base)
	{
		return Write(Plan, 0, Plan.Ops.Num(), Ar, Base);
	}

	inline ECrowdyWireRead Read(const FCrowdyWirePlan& Plan, FCrowdyWireReader& Reader, void* Base)
	{
		return Read(Plan, 0, Plan.Ops.Num(), Reader, Base);
	}

	/** Reads one string as an FArchive writes it, bounded by the bytes left. */
	CROWDYNET_API ECrowdyWireRead ReadString(FCrowdyWireReader& Reader, FString& Out);

	/**
	 * Received text as a soft path, its two names admitted through the name budget first. False, and a null path,
	 * when a name is too long or the budget is spent, or the text is a quoted export path. Nothing is resolved or loaded.
	 */
	CROWDYNET_API bool MakeSoftPath(FStringView Text, FSoftObjectPath& Out);
}
