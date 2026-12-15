#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Shared/Types/Structures/Voxels/FVoxelState.h"

namespace
{
	constexpr EAutomationTestFlags CrowdyVoxelStateTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	constexpr uint32 GameObjectsFieldID = 6;
	constexpr uint32 IsVLOFieldID = 5;

	void AppendBytes(TArray<uint8>& Out, const void* Data, const int32 Size)
	{
		Out.Append(static_cast<const uint8*>(Data), Size);
	}

	template <typename T>
	void AppendValue(TArray<uint8>& Out, const T& Value)
	{
		AppendBytes(Out, &Value, sizeof(T));
	}

	void AppendChunk(TArray<uint8>& Out, const uint32 FieldID, const TArray<uint8>& Payload)
	{
		AppendValue(Out, FieldID);
		AppendValue(Out, static_cast<uint32>(Payload.Num()));
		Out.Append(Payload);
	}

	// [Version:1] followed by the chunks the caller appends.
	TArray<uint8> VersionedBlob()
	{
		return TArray<uint8>({5});
	}

	// A game objects chunk holding Count objects of ObjSize bytes each, the first starting with the given bytes.
	TArray<uint8> GameObjectsPayload(const int32 Count, const TArray<uint8>& FirstObject)
	{
		TArray<uint8> Payload;
		AppendValue(Payload, Count);
		AppendValue(Payload, static_cast<int32>(FirstObject.Num()));
		Payload.Append(FirstObject);
		return Payload;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoxelStateRoundTripTest,
	"CrowdySDK.SharedTypes.VoxelStateRoundTripKeepsEveryField", CrowdyVoxelStateTestFlags)
bool FCrowdyVoxelStateRoundTripTest::RunTest(const FString& Parameters)
{
	FVoxelState Source;
	Source.FaceOneDirection = 3;
	Source.Rotation = 2;
	Source.AtlasOverride = 77;
	Source.bIsVLO = true;
	Source.VoxelEditShape = 4;
	Source.VoxelEditShapeSize = FVector3f(1.f, 2.f, 3.f);
	FPlacedObjectState Object;
	Object.ObjectID = TEXT("Crate");
	Object.Location = FVector(1, 2, 3);
	Source.GameObjects.Add(Object);

	FVoxelState Read;
	Read.DeserializeFromBytes(Source.SerializeToBytes());

	TestTrue(TEXT("a valid state reads back unchanged"), Read == Source);
	TestEqual(TEXT("including the edit shape size"), Read.VoxelEditShapeSize, Source.VoxelEditShapeSize);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoxelStateForgedStringLengthTest,
	"CrowdySDK.SharedTypes.VoxelStateForgedObjectIdLengthAllocatesNothing", CrowdyVoxelStateTestFlags)
bool FCrowdyVoxelStateForgedStringLengthTest::RunTest(const FString& Parameters)
{
	// The engine's string reader logs its own refusal of the forged length, once per read below.
	AddExpectedErrorPlain(TEXT("String is too large"), EAutomationExpectedErrorFlags::Contains, 2);

	// An object whose ObjectID claims two billion characters while the object holds eight bytes.
	TArray<uint8> Object;
	AppendValue(Object, static_cast<int32>(0x7FFFFF00));
	AppendValue(Object, static_cast<int32>(0));

	TArray<uint8> Blob = VersionedBlob();
	AppendChunk(Blob, GameObjectsFieldID, GameObjectsPayload(1, Object));

	FVoxelState Read;
	Read.DeserializeFromBytes(Blob);

	if (TestEqual(TEXT("the object is still read"), Read.GameObjects.Num(), 1))
	{
		TestTrue(TEXT("with no string"), Read.GameObjects[0].ObjectID.IsEmpty());
	}

	FPlacedObjectState Direct;
	int32 Offset = 0;
	Direct.Deserialize(Object, Offset);
	TestTrue(TEXT("and the object reader alone refuses the length"), Direct.ObjectID.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoxelStateForgedCountTest,
	"CrowdySDK.SharedTypes.VoxelStateForgedObjectCountIsBoundedByTheBytes", CrowdyVoxelStateTestFlags)
bool FCrowdyVoxelStateForgedCountTest::RunTest(const FString& Parameters)
{
	TArray<uint8> Payload;
	AppendValue(Payload, static_cast<int32>(0x7FFFFFFF));

	TArray<uint8> Blob = VersionedBlob();
	AppendChunk(Blob, GameObjectsFieldID, Payload);

	FVoxelState Read;
	Read.DeserializeFromBytes(Blob);
	TestEqual(TEXT("a count with no objects behind it reads none"), Read.GameObjects.Num(), 0);
	TestEqual(TEXT("and reserves nothing for it"), Read.GameObjects.GetSlack(), 0);

	TArray<uint8> Negative;
	AppendValue(Negative, static_cast<int32>(-1));
	TArray<uint8> NegativeBlob = VersionedBlob();
	AppendChunk(NegativeBlob, GameObjectsFieldID, Negative);

	FVoxelState Other;
	Other.DeserializeFromBytes(NegativeBlob);
	TestEqual(TEXT("a negative count reads none"), Other.GameObjects.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoxelStateForgedBoolTest,
	"CrowdySDK.SharedTypes.VoxelStateForgedBoolIsNormalised", CrowdyVoxelStateTestFlags)
bool FCrowdyVoxelStateForgedBoolTest::RunTest(const FString& Parameters)
{
	TArray<uint8> Blob = VersionedBlob();
	AppendChunk(Blob, IsVLOFieldID, TArray<uint8>({0x02}));

	FVoxelState Read;
	Read.DeserializeFromBytes(Blob);

	// A bool holding anything but 0 or 1 is undefined behaviour to read, so what it holds is checked as a byte.
	uint8 Stored = 0;
	FMemory::Memcpy(&Stored, &Read.bIsVLO, sizeof(uint8));
	TestEqual(TEXT("a nonzero IsVLO byte is stored as 1"), static_cast<int32>(Stored), 1);
	TestTrue(TEXT("and reads as true"), Read.IsVLO());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
