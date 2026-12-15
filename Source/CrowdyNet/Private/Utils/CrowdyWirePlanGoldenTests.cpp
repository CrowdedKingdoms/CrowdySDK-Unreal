#include "Utils/CrowdyWirePlanTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "GameplayTagRedirectors.h"
#include "GameplayTagsManager.h"
#include "GameplayTagsSettings.h"
#include "NativeGameplayTags.h"
#include "Serialization/MemoryWriter.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"
#include "Utils/CrowdyNameBudget.h"
#include "Utils/CrowdyPodCopyPlan.h"
#include "Utils/SerializationFunctionLibrary.h"
#include "Utils/UEventPayloadRegistry.h"

// Every array below is a value's wire form written out by hand from the op layout, not captured from a run. A
// change that moves any byte of one is a wire format change: it needs a format version, never a new array.
namespace CrowdyWireGoldenTests
{
	constexpr EAutomationTestFlags TestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	// Event type ids no other fixture registers.
	constexpr FCrowdyTypeID InnerTypeID = 61262;
	constexpr FCrowdyTypeID UnknownTypeID = 61263;
	constexpr FCrowdyTypeID ChainTypeID = 61264;

	UE_DEFINE_GAMEPLAY_TAG_STATIC(TagWire, "CrowdySDK.Test.Wire");
	UE_DEFINE_GAMEPLAY_TAG_STATIC(TagChild, "CrowdySDK.Test.Wire.Child");
	UE_DEFINE_GAMEPLAY_TAG_STATIC(TagOther, "CrowdySDK.Test.Wire.Other");

	bool SameBytes(const TConstArrayView<uint8> A, const TConstArrayView<uint8> B)
	{
		return A.Num() == B.Num() && (A.Num() == 0 || FMemory::Memcmp(A.GetData(), B.GetData(), A.Num()) == 0);
	}

	FString Hex(const TConstArrayView<uint8> Bytes)
	{
		return BytesToHex(Bytes.GetData(), Bytes.Num());
	}

	FCrowdyWirePlanRef FieldPlan(const FProperty* Prop, const ECrowdyWireForm Form)
	{
		return CrowdyWirePlan::FindForProperties(nullptr, 0, Form,
			[Prop](TArray<const FProperty*>& OutProperties)
			{
				OutProperties.Add(Prop);
			});
	}

	TArray<uint8> WriteField(const FCrowdyWirePlan& Plan, const FProperty* Prop, const void* Container)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		CrowdyWirePlan::Write(Plan, Plan.Roots[0].Key, Plan.Roots[0].Value, Writer,
			Prop->ContainerPtrToValuePtr<void>(Container));
		return Bytes;
	}

	// One field writes exactly its frozen bytes, and those bytes read into a fresh value that writes them again.
	void ExpectField(FAutomationTestBase& Test, const UScriptStruct* Struct, const void* Value, const TCHAR* Field,
		const ECrowdyWireForm Form, const TConstArrayView<uint8> Golden)
	{
		const FProperty* Prop = Struct->FindPropertyByName(Field);
		if (!Test.TestNotNull(FString::Printf(TEXT("%s.%s exists"), *Struct->GetName(), Field), Prop))
		{
			return;
		}

		const FCrowdyWirePlanRef Plan = FieldPlan(Prop, Form);
		if (!Test.TestTrue(FString::Printf(TEXT("%s has a plan: %s"), Field, Plan.Plan ? *Plan->Refusal : TEXT("none")),
			Plan.IsValid()))
		{
			return;
		}

		const TArray<uint8> Written = WriteField(*Plan, Prop, Value);
		Test.TestTrue(FString::Printf(TEXT("%s writes its frozen bytes, actual=%s"), Field, *Hex(Written)),
			SameBytes(Written, Golden));

		FStructOnScope Fresh(Struct);
		FCrowdyWireReader Reader(Golden);
		const ECrowdyWireRead Result = CrowdyWirePlan::Read(*Plan, Plan->Roots[0].Key, Plan->Roots[0].Value, Reader,
			Prop->ContainerPtrToValuePtr<void>(Fresh.GetStructMemory()));
		Test.TestTrue(FString::Printf(TEXT("%s reads its frozen bytes"), Field), Result == ECrowdyWireRead::Ok);
		Test.TestEqual(FString::Printf(TEXT("%s reads all of them"), Field), Reader.Pos, Golden.Num());
		Test.TestTrue(FString::Printf(TEXT("%s reads back to the same value"), Field),
			SameBytes(WriteField(*Plan, Prop, Fresh.GetStructMemory()), Golden));
	}

	TArray<uint8> WriteStruct(const UScriptStruct* Struct, const void* Value)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		CrowdyWirePlan::Write(*CrowdyWirePlan::Find(Struct), Writer, Value);
		return Bytes;
	}

	// A whole struct writes exactly its frozen bytes, and those bytes read into a fresh value that writes them again.
	void ExpectStruct(FAutomationTestBase& Test, const TCHAR* What, const UScriptStruct* Struct, const void* Value,
		const TConstArrayView<uint8> Golden)
	{
		const TArray<uint8> Written = WriteStruct(Struct, Value);
		Test.TestTrue(FString::Printf(TEXT("%s writes its frozen bytes, actual=%s"), What, *Hex(Written)),
			SameBytes(Written, Golden));

		FStructOnScope Fresh(Struct);
		FCrowdyWireReader Reader(Golden);
		Test.TestTrue(FString::Printf(TEXT("%s reads its frozen bytes"), What),
			CrowdyWirePlan::Read(*CrowdyWirePlan::Find(Struct), Reader, Fresh.GetStructMemory()) == ECrowdyWireRead::Ok);
		Test.TestEqual(FString::Printf(TEXT("%s reads all of them"), What), Reader.Pos, Golden.Num());
		Test.TestTrue(FString::Printf(TEXT("%s reads back to the same value"), What),
			SameBytes(WriteStruct(Struct, Fresh.GetStructMemory()), Golden));
	}

	ECrowdyWireRead ReadStruct(const UScriptStruct* Struct, const TConstArrayView<uint8> Bytes, void* Value)
	{
		FCrowdyWireReader Reader(Bytes);
		return CrowdyWirePlan::Read(*CrowdyWirePlan::Find(Struct), Reader, Value);
	}

	void RegisterInstancedTypes(FAutomationTestBase& Test)
	{
		UEventPayloadRegistry* Registry = UEventPayloadRegistry::Get();
		Registry->RegisterStruct(FCrowdyWireTestInner::StaticStruct(), InnerTypeID);
		Registry->RegisterStruct(FCrowdyWireTestChain::StaticStruct(), ChainTypeID);
		Test.TestTrue(TEXT("the inner type holds its id"), Registry->Resolve(InnerTypeID) == FCrowdyWireTestInner::StaticStruct());
		Test.TestTrue(TEXT("the chain type holds its id"), Registry->Resolve(ChainTypeID) == FCrowdyWireTestChain::StaticStruct());
	}

	// A chain of Count instances, each holding the next, as the bytes of the outermost FCrowdyWireTestChain.
	TArray<uint8> ChainBytes(const int32 Count)
	{
		TArray<uint8> Bytes = { 0x00, 0x00 };

		for (int32 Level = 0; Level < Count; ++Level)
		{
			TArray<uint8> Outer;
			FMemoryWriter Writer(Outer, /*bIsPersistent=*/true);
			FCrowdyTypeID TypeID = ChainTypeID;
			uint32 Length = Bytes.Num();
			Writer << TypeID << Length;
			Writer.Serialize(Bytes.GetData(), Bytes.Num());
			Bytes = MoveTemp(Outer);
		}

		return Bytes;
	}

	FCrowdyWireTestChain MakeChain(const int32 Count)
	{
		FCrowdyWireTestChain Chain;

		for (int32 Level = 0; Level < Count; ++Level)
		{
			FCrowdyWireTestChain Outer;
			Outer.Next = FInstancedStruct::Make(Chain);
			Chain = MoveTemp(Outer);
		}

		return Chain;
	}

	TArray<uint8> NameBytes(FString Name)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		Writer << Name;
		return Bytes;
	}

	// A tag field's bytes: a u32 body length, then the name.
	TArray<uint8> TagBytes(const FString& Name)
	{
		TArray<uint8> Body = NameBytes(Name);
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		uint32 Length = Body.Num();
		Writer << Length;
		Writer.Serialize(Body.GetData(), Body.Num());
		return Bytes;
	}

	// A container field's bytes with any claimed count, then the names given.
	TArray<uint8> ContainerBytes(uint32 Count, const TArray<FString>& Names)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		Writer << Count;
		for (FString Name : Names)
		{
			Writer << Name;
		}
		return Bytes;
	}

	ECrowdyWireRead ReadField(const UScriptStruct* Struct, const TCHAR* Field, const TConstArrayView<uint8> Bytes,
		void* Container, int32& OutConsumed)
	{
		const FProperty* Prop = Struct->FindPropertyByName(Field);
		const FCrowdyWirePlanRef Plan = FieldPlan(Prop, ECrowdyWireForm::Payload);
		FCrowdyWireReader Reader(Bytes);
		const ECrowdyWireRead Result = CrowdyWirePlan::Read(*Plan, Plan->Roots[0].Key, Plan->Roots[0].Value, Reader,
			Prop->ContainerPtrToValuePtr<void>(Container));
		OutConsumed = Reader.Pos;
		return Result;
	}
}

// Numbers, bools, enums by name and by value, flags, strings in both encodings, a name and a fixed array.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenLeavesTest,
	"CrowdySDK.Wire.GoldenLeaves", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenLeavesTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	const UScriptStruct* Struct = FCrowdyWireTestLeaves::StaticStruct();
	FCrowdyWireTestLeaves Value;
	Value.I64 = 0x0102030405060708;
	Value.D = 1.0;
	Value.I32 = -2;
	Value.F = -2.0f;
	Value.U16 = 0x1234;
	Value.I8 = -1;
	Value.bNative = true;
	Value.bBitA = 1;
	Value.bBitB = 0;
	Value.Kind = ECrowdyWireTestKind::Gamma;
	Value.Wide = ECrowdyWireTestWide::Second;
	Value.Legacy = CWTL_High;
	Value.Flags = ECrowdyWireTestFlags::Red | ECrowdyWireTestFlags::Blue;
	Value.Ansi = TEXT("hi");
	Value.Wider = TEXT("a世");
	Value.Name = FName(TEXT("GoldenName"));
	Value.Fixed[0] = 7;
	Value.Fixed[1] = 8;
	Value.Fixed[2] = 9;

	static const uint8 I64[] = { 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01 };
	static const uint8 D[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f };
	static const uint8 I32[] = { 0xfe, 0xff, 0xff, 0xff };
	static const uint8 F[] = { 0x00, 0x00, 0x00, 0xc0 };
	static const uint8 U16[] = { 0x34, 0x12 };
	static const uint8 I8[] = { 0xff };
	static const uint8 True[] = { 0x01 };
	static const uint8 False[] = { 0x00 };
	static const uint8 KindByName[] = { 0x1b, 0x00, 0x00, 0x00,
		'E', 'C', 'r', 'o', 'w', 'd', 'y', 'W', 'i', 'r', 'e', 'T', 'e', 's', 't', 'K', 'i', 'n', 'd', ':', ':',
		'G', 'a', 'm', 'm', 'a', 0x00 };
	static const uint8 WideByName[] = { 0x1c, 0x00, 0x00, 0x00,
		'E', 'C', 'r', 'o', 'w', 'd', 'y', 'W', 'i', 'r', 'e', 'T', 'e', 's', 't', 'W', 'i', 'd', 'e', ':', ':',
		'S', 'e', 'c', 'o', 'n', 'd', 0x00 };
	static const uint8 LegacyByName[] = { 0x0a, 0x00, 0x00, 0x00, 'C', 'W', 'T', 'L', '_', 'H', 'i', 'g', 'h', 0x00 };
	static const uint8 FlagsByName[] = { 0x0b, 0x00, 0x00, 0x00, 'R', 'e', 'd', ' ', '|', ' ', 'B', 'l', 'u', 'e', 0x00 };
	static const uint8 KindByValue[] = { 0x03 };
	static const uint8 WideByValue[] = { 0x05, 0x00, 0x00, 0x00 };
	static const uint8 LegacyByValue[] = { 0x02 };
	static const uint8 FlagsByValue[] = { 0x05 };
	static const uint8 Ansi[] = { 0x03, 0x00, 0x00, 0x00, 'h', 'i', 0x00 };
	static const uint8 Utf16[] = { 0xfd, 0xff, 0xff, 0xff, 0x61, 0x00, 0x16, 0x4e, 0x00, 0x00 };
	static const uint8 Name[] = { 0x0b, 0x00, 0x00, 0x00, 'G', 'o', 'l', 'd', 'e', 'n', 'N', 'a', 'm', 'e', 0x00 };
	static const uint8 Fixed[] = { 0x07, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00 };

	constexpr ECrowdyWireForm Payload = ECrowdyWireForm::Payload;
	ExpectField(*this, Struct, &Value, TEXT("I64"), Payload, I64);
	ExpectField(*this, Struct, &Value, TEXT("D"), Payload, D);
	ExpectField(*this, Struct, &Value, TEXT("I32"), Payload, I32);
	ExpectField(*this, Struct, &Value, TEXT("F"), Payload, F);
	ExpectField(*this, Struct, &Value, TEXT("U16"), Payload, U16);
	ExpectField(*this, Struct, &Value, TEXT("I8"), Payload, I8);
	ExpectField(*this, Struct, &Value, TEXT("bNative"), Payload, True);
	ExpectField(*this, Struct, &Value, TEXT("bBitA"), Payload, True);
	ExpectField(*this, Struct, &Value, TEXT("bBitB"), Payload, False);
	ExpectField(*this, Struct, &Value, TEXT("Kind"), Payload, KindByName);
	ExpectField(*this, Struct, &Value, TEXT("Wide"), Payload, WideByName);
	ExpectField(*this, Struct, &Value, TEXT("Legacy"), Payload, LegacyByName);
	ExpectField(*this, Struct, &Value, TEXT("Flags"), Payload, FlagsByName);
	ExpectField(*this, Struct, &Value, TEXT("Kind"), ECrowdyWireForm::State, KindByValue);
	ExpectField(*this, Struct, &Value, TEXT("Wide"), ECrowdyWireForm::State, WideByValue);
	ExpectField(*this, Struct, &Value, TEXT("Legacy"), ECrowdyWireForm::State, LegacyByValue);
	ExpectField(*this, Struct, &Value, TEXT("Flags"), ECrowdyWireForm::State, FlagsByValue);
	ExpectField(*this, Struct, &Value, TEXT("Ansi"), Payload, Ansi);
	ExpectField(*this, Struct, &Value, TEXT("Wider"), Payload, Utf16);
	ExpectField(*this, Struct, &Value, TEXT("Name"), Payload, Name);
	ExpectField(*this, Struct, &Value, TEXT("Fixed"), Payload, Fixed);
	return true;
}

// Each container shape, and the set and map forms with and without the removed-element count.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenContainersTest,
	"CrowdySDK.Wire.GoldenContainers", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenContainersTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	const UScriptStruct* Struct = FCrowdyWireTestContainers::StaticStruct();
	FCrowdyWireTestContainers Value;
	Value.Ints = { 1, 2 };
	Value.Vectors = { FVector(1.0, 2.0, 3.0) };
	Value.Strings = { TEXT("a") };
	Value.IntSet = { 7 };
	Value.StringMap.Add(5, TEXT("x"));

	// Bulk: the count, then the elements' storage in one copy.
	static const uint8 Ints[] = { 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00 };
	static const uint8 Vectors[] = { 0x01, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x40 };
	// Per element: the count, then each element's own ops.
	static const uint8 Strings[] = { 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 'a', 0x00 };
	static const uint8 SetWithRemoved[] = { 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00 };
	static const uint8 SetWithoutRemoved[] = { 0x01, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00 };
	static const uint8 MapWithRemoved[] = { 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
		0x05, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 'x', 0x00 };
	static const uint8 MapWithoutRemoved[] = { 0x01, 0x00, 0x00, 0x00,
		0x05, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 'x', 0x00 };

	ExpectField(*this, Struct, &Value, TEXT("Ints"), ECrowdyWireForm::Payload, Ints);
	ExpectField(*this, Struct, &Value, TEXT("Vectors"), ECrowdyWireForm::Payload, Vectors);
	ExpectField(*this, Struct, &Value, TEXT("Strings"), ECrowdyWireForm::Payload, Strings);
	ExpectField(*this, Struct, &Value, TEXT("IntSet"), ECrowdyWireForm::Payload, SetWithRemoved);
	ExpectField(*this, Struct, &Value, TEXT("IntSet"), ECrowdyWireForm::Rpc, SetWithoutRemoved);
	ExpectField(*this, Struct, &Value, TEXT("StringMap"), ECrowdyWireForm::Payload, MapWithRemoved);
	ExpectField(*this, Struct, &Value, TEXT("StringMap"), ECrowdyWireForm::Rpc, MapWithoutRemoved);
	return true;
}

// A nested plain struct as a u32 byte length and its fields, and a text as its string.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenNestedStructTest,
	"CrowdySDK.Wire.GoldenNestedStructAndText", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenNestedStructTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	FCrowdyWireTestOuter Value;
	Value.Before = 1;
	Value.Inner.A = 2;
	Value.Inner.B = TEXT("b");
	Value.Text = FText::FromString(TEXT("t"));
	Value.After = 3;

	static const uint8 Golden[] = {
		0x01, 0x00, 0x00, 0x00,
		0x0a, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 'b', 0x00,
		0x02, 0x00, 0x00, 0x00, 't', 0x00,
		0x03, 0x00, 0x00, 0x00 };

	ExpectStruct(*this, TEXT("an outer struct"), FCrowdyWireTestOuter::StaticStruct(), &Value, Golden);
	return true;
}

// Every engine struct a developer is likely to send, as its reflected fields in memory order.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenEngineStructsTest,
	"CrowdySDK.Wire.GoldenEngineStructs", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenEngineStructsTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	const UScriptStruct* Struct = FCrowdyWireTestEngine::StaticStruct();
	FCrowdyWireTestEngine Value;
	Value.Vector = FVector(1.0, 2.0, 3.0);
	Value.Vector2D = FVector2D(4.0, 5.0);
	Value.Vector4 = FVector4(1.0, 2.0, 3.0, 4.0);
	Value.Rotator = FRotator(1.0, 2.0, 3.0);
	Value.Quat = FQuat(1.0, 2.0, 3.0, 4.0);
	Value.IntPoint = FIntPoint(1, -1);
	Value.IntVector = FIntVector(1, 2, 3);
	Value.Guid = FGuid(1, 2, 3, 4);
	Value.Color = FColor(0x11, 0x22, 0x33, 0x44);
	Value.LinearColor = FLinearColor(1.0f, 0.5f, 0.25f, 2.0f);
	Value.DateTime = FDateTime(0x0102030405060708);
	Value.Timespan = FTimespan(0x0A0B0C0D);
	Value.Box = FBox(FVector(1.0, 2.0, 3.0), FVector(4.0, 5.0, 6.0));
	Value.Plane = FPlane(1.0, 2.0, 3.0, 4.0);
	Value.Matrix = FMatrix(FPlane(1.0, 0.0, 0.0, 0.0), FPlane(0.0, 2.0, 0.0, 0.0), FPlane(0.0, 0.0, 3.0, 0.0),
		FPlane(4.0, 5.0, 6.0, 1.0));

	// Doubles 1 to 6 end 3ff0, 4000, 4008, 4010, 4014, 4018; every other octet of them is zero.
	static const uint8 Vector[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x40 };
	static const uint8 Vector2D[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x40 };
	static const uint8 FourDoubles[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x40 };
	static const uint8 IntPoint[] = { 0x01, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff };
	static const uint8 IntVector[] = { 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00 };
	static const uint8 Guid[] = {
		0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00 };
	// B, G, R, A: the order of FColor's memory and of the 32-bit word its serializer wrote.
	static const uint8 Color[] = { 0x33, 0x22, 0x11, 0x44 };
	static const uint8 LinearColor[] = {
		0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0x3e, 0x00, 0x00, 0x00, 0x40 };
	static const uint8 DateTime[] = { 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01 };
	static const uint8 Timespan[] = { 0x0d, 0x0c, 0x0b, 0x0a, 0x00, 0x00, 0x00, 0x00 };
	static const uint8 Box[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x40,
		0x01 };
	// Row by row; a plane's base vector first and its W last, as its memory and its serializer have it.
	static const uint8 Matrix[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f };

	constexpr ECrowdyWireForm Payload = ECrowdyWireForm::Payload;
	ExpectField(*this, Struct, &Value, TEXT("Vector"), Payload, Vector);
	ExpectField(*this, Struct, &Value, TEXT("Vector2D"), Payload, Vector2D);
	ExpectField(*this, Struct, &Value, TEXT("Vector4"), Payload, FourDoubles);
	ExpectField(*this, Struct, &Value, TEXT("Rotator"), Payload, Vector);
	ExpectField(*this, Struct, &Value, TEXT("Quat"), Payload, FourDoubles);
	ExpectField(*this, Struct, &Value, TEXT("IntPoint"), Payload, IntPoint);
	ExpectField(*this, Struct, &Value, TEXT("IntVector"), Payload, IntVector);
	ExpectField(*this, Struct, &Value, TEXT("Guid"), Payload, Guid);
	ExpectField(*this, Struct, &Value, TEXT("Color"), Payload, Color);
	ExpectField(*this, Struct, &Value, TEXT("LinearColor"), Payload, LinearColor);
	ExpectField(*this, Struct, &Value, TEXT("DateTime"), Payload, DateTime);
	ExpectField(*this, Struct, &Value, TEXT("Timespan"), Payload, Timespan);
	ExpectField(*this, Struct, &Value, TEXT("Box"), Payload, Box);
	ExpectField(*this, Struct, &Value, TEXT("Plane"), Payload, FourDoubles);
	ExpectField(*this, Struct, &Value, TEXT("Matrix"), Payload, Matrix);

	// Rotation, translation, scale: doubles 1 to 10, each ending in the octets given in the comment above.
	FCrowdyWireTestTransform Transform;
	Transform.Transform = FTransform(FQuat(1.0, 2.0, 3.0, 4.0), FVector(5.0, 6.0, 7.0), FVector(8.0, 9.0, 10.0));
	static const uint8 TransformBytes[] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x3f,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1c, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x40,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x24, 0x40 };
	ExpectField(*this, FCrowdyWireTestTransform::StaticStruct(), &Transform, TEXT("Transform"), Payload, TransformBytes);

	// The padding a vectorized transform keeps after its translation and scale is never put on the wire.
	const FProperty* TransformProp = FCrowdyWireTestTransform::StaticStruct()->FindPropertyByName(TEXT("Transform"));
	const FCrowdyWirePlanRef TransformPlan = FieldPlan(TransformProp, Payload);
	int32 CopiedBytes = 0;
	for (const FCrowdyWireOp& Op : TransformPlan->Ops)
	{
		CopiedBytes += Op.Kind == ECrowdyWireOpKind::Copy ? Op.Size : 0;
	}
	TestEqual(TEXT("a transform copies its ten doubles and no padding"), CopiedBytes, 80);
	return true;
}

// A soft path as one string: an FSoftObjectPath, a soft object pointer and an empty soft class pointer.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenSoftPathTest,
	"CrowdySDK.Wire.GoldenSoftPath", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenSoftPathTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	const UScriptStruct* Struct = FCrowdyWireTestSoft::StaticStruct();
	FCrowdyWireTestSoft Value;
	Value.Path = FSoftObjectPath(TEXT("/Game/Maps/Foo.Foo:Sub"));
	Value.Object = TSoftObjectPtr<UObject>(FSoftObjectPath(TEXT("/Game/Maps/Bar.Bar")));

	static const uint8 Path[] = { 0x17, 0x00, 0x00, 0x00,
		'/', 'G', 'a', 'm', 'e', '/', 'M', 'a', 'p', 's', '/', 'F', 'o', 'o', '.', 'F', 'o', 'o', ':', 'S', 'u', 'b',
		0x00 };
	static const uint8 Object[] = { 0x13, 0x00, 0x00, 0x00,
		'/', 'G', 'a', 'm', 'e', '/', 'M', 'a', 'p', 's', '/', 'B', 'a', 'r', '.', 'B', 'a', 'r', 0x00 };
	static const uint8 Empty[] = { 0x00, 0x00, 0x00, 0x00 };

	ExpectField(*this, Struct, &Value, TEXT("Path"), ECrowdyWireForm::Payload, Path);
	ExpectField(*this, Struct, &Value, TEXT("Object"), ECrowdyWireForm::Payload, Object);
	ExpectField(*this, Struct, &Value, TEXT("Class"), ECrowdyWireForm::Payload, Empty);
	return true;
}

// An instanced struct as its registered type id and its body, and an empty one as a zero id alone.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenInstancedStructTest,
	"CrowdySDK.Wire.GoldenInstancedStruct", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenInstancedStructTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	RegisterInstancedTypes(*this);

	FCrowdyWireTestInner Inner;
	Inner.A = 2;
	Inner.B = TEXT("b");

	FCrowdyWireTestInstanced Value;
	Value.Before = 1;
	Value.Instance = FInstancedStruct::Make(Inner);
	Value.After = 3;

	// Type id 61262, then the inner struct as a length-prefixed body.
	static const uint8 Held[] = {
		0x01, 0x00, 0x00, 0x00,
		0x4e, 0xef,
		0x0a, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 'b', 0x00,
		0x03, 0x00, 0x00, 0x00 };
	ExpectStruct(*this, TEXT("an instanced struct"), FCrowdyWireTestInstanced::StaticStruct(), &Value, Held);

	FCrowdyWireTestInstanced Read;
	TestTrue(TEXT("its bytes read"), ReadStruct(FCrowdyWireTestInstanced::StaticStruct(), Held, &Read) == ECrowdyWireRead::Ok);
	TestTrue(TEXT("as the registered type"), Read.Instance.GetScriptStruct() == FCrowdyWireTestInner::StaticStruct());
	TestEqual(TEXT("with its fields"), Read.Instance.Get<FCrowdyWireTestInner>().B, FString(TEXT("b")));
	TestEqual(TEXT("and what follows lines up"), Read.After, 3);

	FCrowdyWireTestInstanced EmptyValue;
	EmptyValue.Before = 1;
	EmptyValue.After = 3;
	static const uint8 Empty[] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00 };
	ExpectStruct(*this, TEXT("an empty instanced struct"), FCrowdyWireTestInstanced::StaticStruct(), &EmptyValue, Empty);
	return true;
}

// A packaged build has no editor-only members, so an editor writes and reads the bytes a packaged peer does.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenEditorOnlyTest,
	"CrowdySDK.Wire.GoldenEditorOnlyMemberSkipped", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenEditorOnlyTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	const FCrowdyWireTestEditorOnly Value;
	static const uint8 Golden[] = { 0x01, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00 };
	ExpectStruct(*this, TEXT("a struct with an editor-only member"), FCrowdyWireTestEditorOnly::StaticStruct(), &Value, Golden);
	return true;
}

// Instanced-struct bytes no conforming sender writes, and instances no sender may write.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireInstancedForgedInputTest,
	"CrowdySDK.Wire.PlanRefusesForgedInstancedStruct", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireInstancedForgedInputTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	RegisterInstancedTypes(*this);
	const UScriptStruct* Struct = FCrowdyWireTestInstanced::StaticStruct();

	{
		TestNull(TEXT("the unknown id is registered to nothing"), UEventPayloadRegistry::Get()->Resolve(UnknownTypeID));
		static const uint8 Unknown[] = { 0x01, 0x00, 0x00, 0x00, 0x4f, 0xef, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
			0x03, 0x00, 0x00, 0x00 };
		FCrowdyWireTestInstanced Read;
		TestTrue(TEXT("an unknown type id is refused"), ReadStruct(Struct, Unknown, &Read) == ECrowdyWireRead::Invalid);
		TestFalse(TEXT("and the field is left empty"), Read.Instance.IsValid());
	}
	{
		static const uint8 PastEnd[] = { 0x01, 0x00, 0x00, 0x00, 0x4e, 0xef, 0xff, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00 };
		FCrowdyWireTestInstanced Read;
		TestTrue(TEXT("a body longer than the bytes left reads as short"),
			ReadStruct(Struct, PastEnd, &Read) == ECrowdyWireRead::Short);
		TestFalse(TEXT("and builds no instance"), Read.Instance.IsValid());
	}
	{
		static const uint8 BadBody[] = { 0x01, 0x00, 0x00, 0x00, 0x4e, 0xef, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
			0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0x00, 0x00 };
		FCrowdyWireTestInstanced Read;
		TestTrue(TEXT("a whole body holding a value no writer produces is refused"),
			ReadStruct(Struct, BadBody, &Read) == ECrowdyWireRead::Invalid);
		TestFalse(TEXT("and builds no instance from it"), Read.Instance.IsValid());
	}

	const UScriptStruct* Chain = FCrowdyWireTestChain::StaticStruct();
	{
		FCrowdyWireTestChain Read;
		TestTrue(TEXT("instances nested to the depth bound read"),
			ReadStruct(Chain, ChainBytes(CrowdyWirePlan::MaxDepth), &Read) == ECrowdyWireRead::Ok);
		TestTrue(TEXT("instances nested past it are refused"),
			ReadStruct(Chain, ChainBytes(CrowdyWirePlan::MaxDepth + 1), &Read) == ECrowdyWireRead::Invalid);
	}
	{
		const FCrowdyWireTestChain AtBound = MakeChain(CrowdyWirePlan::MaxDepth);
		TestTrue(TEXT("a chain at the depth bound writes the bytes a reader takes"),
			SameBytes(WriteStruct(Chain, &AtBound), ChainBytes(CrowdyWirePlan::MaxDepth)));

		AddExpectedErrorPlain(TEXT("nests instanced structs too deep"), EAutomationExpectedErrorFlags::Contains, 1);
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		const FCrowdyWireTestChain Deep = MakeChain(CrowdyWirePlan::MaxDepth + 1);
		TestFalse(TEXT("a chain past it is not written"), CrowdyWirePlan::Write(*CrowdyWirePlan::Find(Chain), Writer, &Deep));
		TestTrue(TEXT("and the archive says so"), Writer.IsError());
	}
	{
		AddExpectedErrorPlain(TEXT("is not a registered event type"), EAutomationExpectedErrorFlags::Contains, 2);
		FCrowdyWireTestInstanced Value;
		Value.Instance = FInstancedStruct::Make(FCrowdyWireTestUnregistered());
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		TestFalse(TEXT("an instance of an unregistered type is not written"),
			CrowdyWirePlan::Write(*CrowdyWirePlan::Find(Struct), Writer, &Value));
		TestTrue(TEXT("and the archive says so"), Writer.IsError());

		UEventPayloadRegistry::Get()->RegisterStruct(FCrowdyWireTestInstanced::StaticStruct(), ChainTypeID + 1);
		TArray<uint8> Event;
		TestFalse(TEXT("an event holding it is not sent"),
			USerializationFunctionLibrary::SerializeEventState(FInstancedStruct::Make(Value), Event));
	}
	return true;
}

// Received soft paths that would add a name past the table's limit or the budget, or that the engine would parse
// as something other than a path, read as an empty path; the payload around them still reads.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireSoftPathForgedInputTest,
	"CrowdySDK.Wire.PlanBoundsForgedSoftPaths", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireSoftPathForgedInputTest::RunTest(const FString& Parameters)
{
	FSoftObjectPath Path;
	TestTrue(TEXT("a path reads"), CrowdyWirePlan::MakeSoftPath(TEXT("/Game/Maps/Foo.Foo:Sub"), Path));
	TestEqual(TEXT("as itself"), Path.ToString(), FString(TEXT("/Game/Maps/Foo.Foo:Sub")));

	const FString LongPackage = TEXT("/Game/") + FString::ChrN(CrowdyNameBudget::MaxNameChars + 1, TEXT('p'));
	TestFalse(TEXT("a package name too long for the name table is refused"),
		CrowdyWirePlan::MakeSoftPath(LongPackage + TEXT(".A"), Path));
	TestTrue(TEXT("as an empty path"), Path.IsNull());

	const FString LongAsset = TEXT("/Game/A.") + FString::ChrN(CrowdyNameBudget::MaxNameChars + 1, TEXT('a'));
	TestFalse(TEXT("an asset name too long for the name table is refused"), CrowdyWirePlan::MakeSoftPath(LongAsset, Path));
	TestTrue(TEXT("as an empty path"), Path.IsNull());

	TestFalse(TEXT("a quoted export path is refused"),
		CrowdyWirePlan::MakeSoftPath(TEXT("Class'/Game/Maps/Foo.Foo'"), Path));
	TestTrue(TEXT("as an empty path"), Path.IsNull());
	TestFalse(TEXT("so is one rooted at '/' with a quote in it"),
		CrowdyWirePlan::MakeSoftPath(TEXT("/Script/Engine.Class'/Game/Maps/Foo.Foo'"), Path));
	TestTrue(TEXT("as an empty path"), Path.IsNull());

	const int64 Spent = CrowdyNameBudget::SpentForTest();
	CrowdyNameBudget::ResetForTest(CrowdyNameBudget::MaxNewNameChars);
	const FString Fresh = FString::Printf(TEXT("/Game/Fresh_%s.Asset"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
	const bool bMade = CrowdyWirePlan::MakeSoftPath(Fresh, Path);
	CrowdyNameBudget::ResetForTest(Spent);
	TestFalse(TEXT("a new name once the budget is spent is refused"), bMade);
	TestTrue(TEXT("as an empty path"), Path.IsNull());
	return true;
}

// A tag as a u32 body length and its name, a container as a u32 count and its explicit tags' names, in both forms.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGoldenGameplayTagsTest,
	"CrowdySDK.Wire.GoldenGameplayTags", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGoldenGameplayTagsTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	const UScriptStruct* Struct = FCrowdyWireTestTags::StaticStruct();
	FCrowdyWireTestTags Value;
	Value.Before = 1;
	Value.Tag = TagChild.GetTag();
	Value.Tags.AddTag(TagChild.GetTag());
	Value.Tags.AddTag(TagOther.GetTag());
	Value.After = 3;

	static const uint8 Tag[] = { 0x1e, 0x00, 0x00, 0x00, 0x1a, 0x00, 0x00, 0x00,
		'C', 'r', 'o', 'w', 'd', 'y', 'S', 'D', 'K', '.', 'T', 'e', 's', 't', '.', 'W', 'i', 'r', 'e', '.',
		'C', 'h', 'i', 'l', 'd', 0x00 };
	// The parent tag both imply is in the container's parent list, and never on the wire.
	static const uint8 Container[] = { 0x02, 0x00, 0x00, 0x00,
		0x1a, 0x00, 0x00, 0x00,
		'C', 'r', 'o', 'w', 'd', 'y', 'S', 'D', 'K', '.', 'T', 'e', 's', 't', '.', 'W', 'i', 'r', 'e', '.',
		'C', 'h', 'i', 'l', 'd', 0x00,
		0x1a, 0x00, 0x00, 0x00,
		'C', 'r', 'o', 'w', 'd', 'y', 'S', 'D', 'K', '.', 'T', 'e', 's', 't', '.', 'W', 'i', 'r', 'e', '.',
		'O', 't', 'h', 'e', 'r', 0x00 };
	static const uint8 NoTag[] = { 0x09, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 'N', 'o', 'n', 'e', 0x00 };
	static const uint8 NoTags[] = { 0x00, 0x00, 0x00, 0x00 };
	static const uint8 One[] = { 0x01, 0x00, 0x00, 0x00 };
	static const uint8 Three[] = { 0x03, 0x00, 0x00, 0x00 };

	ExpectField(*this, Struct, &Value, TEXT("Tag"), ECrowdyWireForm::Payload, Tag);
	ExpectField(*this, Struct, &Value, TEXT("Tag"), ECrowdyWireForm::Rpc, Tag);
	ExpectField(*this, Struct, &Value, TEXT("Tags"), ECrowdyWireForm::Payload, Container);
	ExpectField(*this, Struct, &Value, TEXT("Tags"), ECrowdyWireForm::Rpc, Container);

	FCrowdyWireTestTags Empty;
	ExpectField(*this, Struct, &Empty, TEXT("Tag"), ECrowdyWireForm::Payload, NoTag);
	ExpectField(*this, Struct, &Empty, TEXT("Tags"), ECrowdyWireForm::Payload, NoTags);

	TArray<uint8> Whole;
	Whole.Append(One, UE_ARRAY_COUNT(One));
	Whole.Append(Tag, UE_ARRAY_COUNT(Tag));
	Whole.Append(Container, UE_ARRAY_COUNT(Container));
	Whole.Append(Three, UE_ARRAY_COUNT(Three));
	ExpectStruct(*this, TEXT("a struct holding both"), Struct, &Value, Whole);

	FCrowdyWireTestTags Read;
	TestTrue(TEXT("its bytes read"), ReadStruct(Struct, Whole, &Read) == ECrowdyWireRead::Ok);
	TestTrue(TEXT("the tag as the registered tag"), Read.Tag == TagChild.GetTag());
	TestEqual(TEXT("the container's explicit tags"), Read.Tags.GetGameplayTagArray().Num(), 2);
	TestTrue(TEXT("with the parent they imply rebuilt here"), Read.Tags.HasTag(TagWire.GetTag()));
	TestEqual(TEXT("and what follows lines up"), Read.After, 3);
	return true;
}

// Received tag names resolve only to tags this process has, through its redirects; nothing else is made or read.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWireGameplayTagForgedInputTest,
	"CrowdySDK.Wire.PlanResolvesForgedGameplayTags", CrowdyWireGoldenTests::TestFlags)
bool FCrowdyWireGameplayTagForgedInputTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWireGoldenTests;

	const UScriptStruct* Struct = FCrowdyWireTestTags::StaticStruct();
	const FString Child = TagChild.GetTag().GetTagName().ToString();
	const FString Other = TagOther.GetTag().GetTagName().ToString();
	const FString Unknown = FString::Printf(TEXT("CrowdySDK.Test.Wire.Unknown_%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits));
	int32 Consumed = 0;

	{
		const int64 Spent = CrowdyNameBudget::SpentForTest();
		FCrowdyWireTestTags Read;
		Read.Tag = TagChild.GetTag();
		TestTrue(TEXT("an unknown tag name reads"),
			ReadField(Struct, TEXT("Tag"), TagBytes(Unknown), &Read, Consumed) == ECrowdyWireRead::Ok);
		TestFalse(TEXT("as no tag"), Read.Tag.IsValid());
		TestTrue(TEXT("without making its name"), FName(*Unknown, FNAME_Find).IsNone());
		TestEqual(TEXT("or spending the name budget"), CrowdyNameBudget::SpentForTest(), Spent);
	}
	{
		const FName NotATag(TEXT("CrowdySDK.Test.Wire.NotATag"));
		FCrowdyWireTestTags Read;
		Read.Tag = TagChild.GetTag();
		TestTrue(TEXT("a held name that is no tag reads"),
			ReadField(Struct, TEXT("Tag"), TagBytes(NotATag.ToString()), &Read, Consumed) == ECrowdyWireRead::Ok);
		TestFalse(TEXT("as no tag"), Read.Tag.IsValid());
	}
	{
		FCrowdyWireTestTags Read;
		Read.Tag = TagChild.GetTag();
		ReadField(Struct, TEXT("Tag"), TagBytes(TEXT("")), &Read, Consumed);
		TestFalse(TEXT("an empty name reads as no tag"), Read.Tag.IsValid());
	}
	{
		const int64 Spent = CrowdyNameBudget::SpentForTest();
		CrowdyNameBudget::ResetForTest(CrowdyNameBudget::MaxNewNameChars);
		FCrowdyWireTestTags Read;
		const ECrowdyWireRead Result = ReadField(Struct, TEXT("Tag"), TagBytes(Child), &Read, Consumed);
		CrowdyNameBudget::ResetForTest(Spent);
		TestTrue(TEXT("a registered tag reads once the name budget is spent"),
			Result == ECrowdyWireRead::Ok && Read.Tag == TagChild.GetTag());
	}
	{
		FCrowdyWireTestTags Read;
		TestTrue(TEXT("a tag name too long for the name table is refused"), ReadField(Struct, TEXT("Tag"),
			TagBytes(FString::ChrN(CrowdyNameBudget::MaxNameChars + 1, TEXT('t'))), &Read, Consumed)
			== ECrowdyWireRead::Invalid);
	}
	{
		FCrowdyWireTestTags Read;
		TestTrue(TEXT("a container with an unknown tag reads"),
			ReadField(Struct, TEXT("Tags"), ContainerBytes(2, { Child, Unknown }), &Read, Consumed) == ECrowdyWireRead::Ok);
		TestEqual(TEXT("without it"), Read.Tags.Num(), 1);
		TestTrue(TEXT("keeping the known one"), Read.Tags.HasTagExact(TagChild.GetTag()));
	}
	{
		FCrowdyWireTestTags Read;
		Read.Tags.AddTag(TagWire.GetTag());
		TestTrue(TEXT("a container count past the bytes left is refused"),
			ReadField(Struct, TEXT("Tags"), ContainerBytes(1000, { Child }), &Read, Consumed) == ECrowdyWireRead::Invalid);
		TestTrue(TEXT("a container count past the cap is refused"), ReadField(Struct, TEXT("Tags"),
			ContainerBytes(CrowdyWirePlan::MaxCount + 1, {}), &Read, Consumed) == ECrowdyWireRead::Invalid);
		TestTrue(TEXT("and the field is left as it was"), Read.Tags.Num() == 1 && Read.Tags.HasTagExact(TagWire.GetTag()));
	}
	{
		TArray<uint8> Truncated = ContainerBytes(2, { Child, Other });
		Truncated.Pop();
		FCrowdyWireTestTags Read;
		Read.Tags.AddTag(TagWire.GetTag());
		TestTrue(TEXT("a container cut short reads as short"),
			ReadField(Struct, TEXT("Tags"), Truncated, &Read, Consumed) == ECrowdyWireRead::Short);
		TestTrue(TEXT("and leaves the field as it was"), Read.Tags.Num() == 1 && Read.Tags.HasTagExact(TagWire.GetTag()));
	}
	{
		// A second list after the explicit tags is what a reader of the parent list would take.
		TArray<uint8> Bytes = ContainerBytes(1, { Child });
		const int32 Explicit = Bytes.Num();
		Bytes.Append(ContainerBytes(1, { Other }));
		FCrowdyWireTestTags Read;
		TestTrue(TEXT("a container reads"), ReadField(Struct, TEXT("Tags"), Bytes, &Read, Consumed) == ECrowdyWireRead::Ok);
		TestEqual(TEXT("only its explicit tags"), Consumed, Explicit);
		TestFalse(TEXT("nothing after them"), Read.Tags.HasTag(TagOther.GetTag()));
		TestTrue(TEXT("its parents from this process's tag tree"), Read.Tags.HasTag(TagWire.GetTag()));
		TestFalse(TEXT("and not as explicit tags"), Read.Tags.HasTagExact(TagWire.GetTag()));
	}

#if WITH_EDITOR
	{
		const FName Renamed(TEXT("CrowdySDK.Test.Wire.Renamed"));
		FGameplayTagRedirect Redirect;
		Redirect.OldTagName = Renamed;
		Redirect.NewTagName = TagChild.GetTag().GetTagName();

		UGameplayTagsSettings* Settings = GetMutableDefault<UGameplayTagsSettings>();
		Settings->GameplayTagRedirects.Add(Redirect);
		UGameplayTagsManager::OnEditorRefreshGameplayTagTree.Broadcast();

		FCrowdyWireTestTags Read;
		const ECrowdyWireRead Result = ReadField(Struct, TEXT("Tag"), TagBytes(Renamed.ToString()), &Read, Consumed);

		Settings->GameplayTagRedirects.RemoveAll([Renamed](const FGameplayTagRedirect& Entry)
		{
			return Entry.OldTagName == Renamed;
		});
		UGameplayTagsManager::OnEditorRefreshGameplayTagTree.Broadcast();

		TestTrue(TEXT("a redirected tag name reads"), Result == ECrowdyWireRead::Ok);
		TestTrue(TEXT("as the tag it was renamed to"), Read.Tag == TagChild.GetTag());
	}
#else
	AddInfo(TEXT("The redirect case runs only in editor builds, where the redirect table can be refreshed."));
#endif
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
