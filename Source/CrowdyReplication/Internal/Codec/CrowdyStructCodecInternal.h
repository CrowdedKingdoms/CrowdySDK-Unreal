#pragma once

#include "CoreMinimal.h"
#include "Codec/CrowdyStructCodec.h"

class FBoolProperty;
class FProperty;
class UEnum;
class UScriptStruct;
class UStruct;

enum class ECrowdyExecKind : uint8
{
	Bool,
	Int8,
	Int16,
	Int32,
	Int64,
	UInt8,
	UInt16,
	UInt32,
	UInt64,
	Float,
	Double,
	String,
	Name,
	Enum,
	Struct,
	Array,
	Set,
	Map,
	Optional,
	Vector,
	Vector2D,
	IntPoint,
	IntVector,
	Rotator,
	Quat,
	LinearColor,
	Color,
	DateTime,
	Timespan,
	Guid,
	GameplayTag,
	SoftPath
};

struct FCrowdyExecType
{
	/** Null for a layout's root struct, which no property holds. */
	const FProperty* Property = nullptr;
	ECrowdyExecKind Kind = ECrowdyExecKind::Bool;
	/** The nested struct's or the enum's index in the layout. */
	int32 Target = INDEX_NONE;
	/** The element, key, or optional value type. */
	int32 Inner = INDEX_NONE;
	/** A map's value type. */
	int32 Value = INDEX_NONE;
};

struct FCrowdyExecField
{
	FString Name;
	TArray<uint8> Key;
	int32 Type = INDEX_NONE;
	bool bWatched = false;
	/** Sent only to the record's owner or team, for a type that holds a record per entity. */
	bool bRestricted = false;
	/** The struct's bool that says whether this field arrived with a value, when it pairs one; null otherwise. */
	const FBoolProperty* Presence = nullptr;
};

struct FCrowdyExecStruct
{
	const UScriptStruct* Struct = nullptr;
	FString DisplayName;
	TArray<FCrowdyExecField> Fields;
	/** Whether any field has a Presence flag. */
	bool bHasPresence = false;
};

struct FCrowdyExecEnum
{
	const UEnum* Enum = nullptr;
	TArray<int64> Values;
	TArray<FString> Names;
	TArray<TArray<uint8>> Keys;
};

struct FCrowdyExecLayout
{
	TArray<FCrowdyExecStruct> Structs;
	TArray<FCrowdyExecEnum> Enums;
	TArray<FCrowdyExecType> Types;
	int32 StateStruct = INDEX_NONE;
	/** The struct a record holds: a Game Kit starter's Record struct, else the State. */
	int32 RecordStruct = INDEX_NONE;

	CROWDYREPLICATION_API int32 FindStruct(const UScriptStruct* Struct) const;
};

/** Writes MessagePack in its smallest forms. Never writes bin, ext, or the 32-bit string and container forms. */
class CROWDYREPLICATION_API FCrowdyExecWriter
{
public:
	explicit FCrowdyExecWriter(TArray<uint8>& InOut) : Out(InOut) {}

	void Nil();
	void Bool(bool bValue);
	void Int(int64 Value);
	void UInt(uint64 Value);
	void Float(float Value);
	void Double(double Value);
	/** Callers keep Bytes at or under the limit's MaxStringBytes. */
	void String(TConstArrayView<uint8> Bytes);
	void ArrayHeader(int32 Count);
	void MapHeader(int32 Count);

private:
	void BigEndian(uint64 Value, int32 Bytes);

	TArray<uint8>& Out;
};

enum class ECrowdyExecToken : uint8
{
	Nil,
	Bool,
	/** A negative integer; non-negative ones are UInt whatever form they were written in. */
	Int,
	UInt,
	Float,
	String,
	Binary,
	Array,
	Map
};

struct FCrowdyExecToken
{
	ECrowdyExecToken Type = ECrowdyExecToken::Nil;
	bool bBool = false;
	int64 Int = 0;
	uint64 UInt = 0;
	double Float = 0.0;
	/** String or Binary bytes, inside the reader's buffer. */
	const uint8* Data = nullptr;
	/** Byte count for String and Binary, element count for Array and Map. */
	int32 Count = 0;
};

/** Reads untrusted MessagePack one value header at a time, refusing ext and anything past the size limits. */
class CROWDYREPLICATION_API FCrowdyExecReader
{
public:
	explicit FCrowdyExecReader(TConstArrayView<uint8> InBytes, const FCrowdyStructCodecLimits& Limits = {})
		: Bytes(InBytes)
		, MaxDepth(Limits.MaxDepth)
		, MaxElements(Limits.MaxElements)
		, MaxStringBytes(Limits.MaxStringBytes)
	{
	}

	bool Next(FCrowdyExecToken& Out, FString& OutError);
	/** Skips one whole value, following at most Depth levels of nesting. */
	bool Skip(int32 Depth, FString& OutError);
	bool AtEnd() const { return Offset == Bytes.Num(); }
	int32 Tell() const { return Offset; }

private:
	bool Take(int32 Count, const uint8*& OutData);
	bool ReadBigEndian(int32 Count, uint64& OutValue);

	TConstArrayView<uint8> Bytes;
	int32 Offset = 0;
	int32 MaxDepth;
	int32 MaxElements;
	int32 MaxStringBytes;
};

/** The walker under CrowdyStructCodec, shared with the Server Object codec, which builds its layouts from a definition's tables. */
namespace CrowdyStructCodec
{
	/** Sorts a property into the kind it travels as, or says why it cannot travel. */
	CROWDYREPLICATION_API bool ClassifyProperty(const FProperty* Property, ECrowdyExecKind& OutKind, FString& OutRefusal);

	/** Set elements and map keys must be one of these, so their order on the wire can be fixed. */
	CROWDYREPLICATION_API bool IsKeyKind(ECrowdyExecKind Kind);

	/** Properties that exist in every build and so can travel; editor-only, deprecated and transient ones never do. */
	CROWDYREPLICATION_API bool IsTravellingProperty(const FProperty* Property);

	/** The enum a property of kind Enum reads through. */
	CROWDYREPLICATION_API const UEnum* GetPropertyEnum(const FProperty* Property);

	/** A struct's name as its author wrote it, for messages. */
	CROWDYREPLICATION_API FString DisplayName(const UStruct* Struct);

	/** Received text made safe for one line: at most MaxChars characters, control and direction-override characters replaced, a cut marked. */
	CROWDYREPLICATION_API FString SafeText(const FString& Text, int32 MaxChars);

	/**
	 * Adds Property's type to Layout. A struct or enum it reaches must already be in Layout, unless bAddMissing, which
	 * adds it with its fields keyed by member name, a Blueprint struct's by member id, and its entries by name.
	 */
	CROWDYREPLICATION_API bool ResolveType(FCrowdyExecLayout& Layout, const FProperty* Property, int32& OutIndex, FString& OutError,
		bool bAddMissing = false);

	/** Struct's layout with no definition: Structs[0] is Struct and Types[0] its root type. */
	CROWDYREPLICATION_API bool BuildLayoutFromStruct(const UScriptStruct& Struct, FCrowdyExecLayout& Out, FString& OutError);

	/** An enum name this client does not know leaves the value unwritten; the caller keeps the default or drops the entry. */
	enum class ERead : uint8
	{
		Written,
		UnknownEnum,
		Failed
	};

	inline TArray<uint8> ToUtf8(const FString& Text)
	{
		FTCHARToUTF8 Utf8(*Text, Text.Len());
		return TArray<uint8>(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
	}

	inline FString FromUtf8(const uint8* Data, int32 Count)
	{
		FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Data), Count);
		return FString::ConstructFromPtrSize(Text.Get(), Text.Length());
	}

	inline bool BytesEqual(const FCrowdyExecToken& Token, TConstArrayView<uint8> Bytes)
	{
		return Token.Count == Bytes.Num() && FMemory::Memcmp(Token.Data, Bytes.GetData(), Bytes.Num()) == 0;
	}

	inline bool KeyIs(const FCrowdyExecToken& Token, const ANSICHAR* Literal)
	{
		const int32 Length = FCStringAnsi::Strlen(Literal);
		return Token.Count == Length && FMemory::Memcmp(Token.Data, Literal, Length) == 0;
	}

	inline const TCHAR* Describe(const FCrowdyExecToken& Token)
	{
		switch (Token.Type)
		{
		case ECrowdyExecToken::Nil: return TEXT("nil");
		case ECrowdyExecToken::Bool: return TEXT("a boolean");
		case ECrowdyExecToken::Int: return TEXT("an integer");
		case ECrowdyExecToken::UInt: return TEXT("an integer");
		case ECrowdyExecToken::Float: return TEXT("a float");
		case ECrowdyExecToken::String: return TEXT("a string");
		case ECrowdyExecToken::Binary: return TEXT("binary");
		case ECrowdyExecToken::Array: return TEXT("an array");
		default: return TEXT("a map");
		}
	}

	inline FString ExpectedText(const TCHAR* Expected, const FCrowdyExecToken& Token)
	{
		return FString::Printf(TEXT("expected %s, got %s"), Expected, Describe(Token));
	}

	/** Received text shown in a message. */
	inline FString Quoted(const FString& Text)
	{
		return SafeText(Text, 64);
	}

	/** One encode or decode: the layout it walks, its limits, what it has spent so far, and where it failed. */
	struct FCodecContext
	{
		explicit FCodecContext(const FCrowdyExecLayout& InLayout, const FCrowdyStructCodecLimits& InLimits = {}) : Layout(InLayout), Limits(InLimits) {}

		bool Fail(const FString& InReason)
		{
			Reason = InReason;
			return false;
		}

		bool FailExpected(const TCHAR* Expected, const FCrowdyExecToken& Token)
		{
			return Fail(ExpectedText(Expected, Token));
		}

		FString Error(const FString& Root) const
		{
			return Root + Path + TEXT(": ") + Reason;
		}

		const FCrowdyExecLayout& Layout;
		FCrowdyStructCodecLimits Limits;
		FString Path;
		FString Reason;
		const FCrowdyExecStruct* Struct = nullptr;
		const FCrowdyExecField* Field = nullptr;
		int64 DecodedBytes = 0;
		int32 Elements = 0;
		/** Set when a new name was read as None because the budget is spent; a map or set drops the entry it keys. */
		bool bSkippedName = false;
		/** A Game Kit starter's hub: its nil (an empty Rust Option, which Blueprint has no type for) keeps the field's default, and its bare value fills a one-field reply. */
		bool bGameKit = false;
	};

	/** Counts Count more container elements of ElementBytes each against the context's limits. */
	CROWDYREPLICATION_API bool CountElements(FCodecContext& Ctx, int32 Count, int64 ElementBytes = 0);

	CROWDYREPLICATION_API ERead ReadEntryWithToken(FCodecContext& Ctx, int32 TypeIndex, void* Address, FCrowdyExecReader& Reader, const FCrowdyExecToken& Token,
		int32 Depth);

	/** Reads a struct field's value; a field with a presence flag sets it to whether the value arrived or was nil. */
	CROWDYREPLICATION_API ERead ReadFieldWithToken(FCodecContext& Ctx, const FCrowdyExecField& Field, void* Container, FCrowdyExecReader& Reader,
		const FCrowdyExecToken& Token, int32 Depth);

	/**
	 * Reads Count keys of a struct's map into Address. OutSeen names the fields written, OutWritten marks them by index;
	 * bWatchedOnly skips unwatched fields and keeps absent ones as they are.
	 */
	CROWDYREPLICATION_API bool ReadStructBody(FCodecContext& Ctx, int32 StructIndex, void* Address, FCrowdyExecReader& Reader, int32 Count, int32 Depth,
		TArray<FString>* OutSeen = nullptr, bool bWatchedOnly = false, TBitArray<>* OutWritten = nullptr);

	/** Writes a struct as a map of its fields; OnlyFields, when not empty, limits it to the fields with those names. */
	CROWDYREPLICATION_API bool WriteStruct(FCodecContext& Ctx, int32 StructIndex, const void* Address, FCrowdyExecWriter& Writer, int32 Depth,
		TConstArrayView<FString> OnlyFields = {});

#if WITH_DEV_AUTOMATION_TESTS
	/** Forgets which unknown enum names were reported, so a test sees every report again. */
	CROWDYREPLICATION_API void ResetUnknownEnumReportsForTest();
#endif
}
