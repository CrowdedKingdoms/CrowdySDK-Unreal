#pragma once

#include "CoreMinimal.h"

class FProperty;
class UScriptStruct;

/** What one encode or decode may hold, each checked before anything is allocated for it. The defaults are the Server Object message limits. */
struct FCrowdyStructCodecLimits
{
	/** Bytes the decoded strings and containers may allocate together. */
	int64 MaxDecodedBytes = MAX_int64;
	int32 MaxPayloadBytes = 1024 * 1024;
	int32 MaxDepth = 16;
	/** Elements of one array, set or map. */
	int32 MaxElements = 4096;
	int32 MaxStringBytes = 65535;
	/** Elements of every array, set and map in one value together; a map entry counts once. */
	int32 MaxMessageElements = 65536;
};

/**
 * Values stored for later or for other players, by field name: a marker and a version, then the value as MessagePack.
 * A struct is a map keyed by member name, a Blueprint struct's member by its id so a rename keeps its value; fields the
 * data lacks take the struct's defaults, fields the struct lacks are skipped, and an enum travels by entry name.
 * Object references, text, delegates and fixed-size arrays are refused. Game thread only.
 */
namespace CrowdyStructCodec
{
	/** The format version Encode writes; Decode refuses any other. */
	inline constexpr uint8 Version = 1;

	/** Whether Bytes start with this format's marker; data without it was written in another format. */
	CROWDYREPLICATION_API bool HasMarker(TConstArrayView<uint8> Bytes);

	/** Encodes Value, a value of Property. */
	CROWDYREPLICATION_API bool Encode(const FProperty& Property, const void* Value, TArray<uint8>& OutBytes, FString& OutError,
		const FCrowdyStructCodecLimits& Limits = {});

	/** Encodes Value, an instance of Struct, member by member; an engine struct such as FDateTime travels in its own form only through the property overload. */
	CROWDYREPLICATION_API bool Encode(const UScriptStruct& Struct, const void* Value, TArray<uint8>& OutBytes, FString& OutError,
		const FCrowdyStructCodecLimits& Limits = {});

	/** Decodes Bytes into Value, a value of Property; on failure Value is untouched. */
	CROWDYREPLICATION_API bool Decode(const FProperty& Property, TConstArrayView<uint8> Bytes, void* Value, FString& OutError,
		const FCrowdyStructCodecLimits& Limits = {});

	/** Decodes Bytes into Value, an instance of Struct; on failure Value is untouched. */
	CROWDYREPLICATION_API bool Decode(const UScriptStruct& Struct, TConstArrayView<uint8> Bytes, void* Value, FString& OutError,
		const FCrowdyStructCodecLimits& Limits = {});
}
