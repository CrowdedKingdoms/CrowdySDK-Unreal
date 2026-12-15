#include "Utils/CrowdyWirePlanTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "CrowdyNetLog.h"
#include "HAL/PlatformTime.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"
#include "Utils/CrowdyNameBudget.h"
#include "Utils/CrowdyPodCopyPlan.h"
#include "Utils/UActorUpdatePayloadRegistry.h"
#include "Utils/UEventPayloadRegistry.h"

namespace CrowdyWirePlanTests
{
	constexpr EAutomationTestFlags TestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	TArray<uint8> WriteBin(const UScriptStruct* Struct, const void* Value)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		Struct->SerializeBin(Writer, const_cast<void*>(Value));
		return Bytes;
	}

	TArray<uint8> WritePlan(const UScriptStruct* Struct, const void* Value)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		CrowdyWirePlan::Write(*CrowdyWirePlan::Find(Struct), Writer, Value);
		return Bytes;
	}

	// Reads Bytes into Value through the struct's plan; OutConsumed is how far the read got.
	ECrowdyWireRead ReadPlan(const UScriptStruct* Struct, const TConstArrayView<uint8> Bytes, void* Value,
		int32& OutConsumed)
	{
		FCrowdyWireReader Reader(Bytes);
		const ECrowdyWireRead Result = CrowdyWirePlan::Read(*CrowdyWirePlan::Find(Struct), Reader, Value);
		OutConsumed = Reader.Pos;
		return Result;
	}

	// Reads Bytes into the value of one property, through a plan for that property alone.
	ECrowdyWireRead ReadProperty(const FProperty* Prop, const ECrowdyWireForm Form, const TConstArrayView<uint8> Bytes,
		void* Value)
	{
		const FCrowdyWirePlanRef Plan = CrowdyWirePlan::FindForProperties(nullptr, 0, Form,
			[Prop](TArray<const FProperty*>& OutProperties)
			{
				OutProperties.Add(Prop);
			});
		FCrowdyWireReader Reader(Bytes);
		return CrowdyWirePlan::Read(*Plan, Plan->Roots[0].Key, Plan->Roots[0].Value, Reader, Value);
	}

	// The plan and SerializeBin agree on the bytes for this value, and each reads the other's bytes back to it.
	template <typename T>
	void ExpectParity(FAutomationTestBase& Test, const TCHAR* What, const T& Source)
	{
		const UScriptStruct* Struct = T::StaticStruct();
		const TArray<uint8> Engine = WriteBin(Struct, &Source);
		const TArray<uint8> Planned = WritePlan(Struct, &Source);
		Test.TestTrue(FString::Printf(TEXT("%s: the plan writes SerializeBin's %d bytes (wrote %d)"), What,
			Engine.Num(), Planned.Num()), Planned == Engine);
		if (Planned != Engine)
		{
			Test.AddInfo(FString::Printf(TEXT("%s: SerializeBin %s"), What, *BytesToHex(Engine.GetData(), Engine.Num())));
			Test.AddInfo(FString::Printf(TEXT("%s: plan        %s"), What, *BytesToHex(Planned.GetData(), Planned.Num())));
		}

		T FromEngine;
		int32 Consumed = 0;
		const ECrowdyWireRead Result = ReadPlan(Struct, Engine, &FromEngine, Consumed);
		Test.TestTrue(FString::Printf(TEXT("%s: the plan reads SerializeBin's bytes"), What),
			Result == ECrowdyWireRead::Ok);
		Test.TestEqual(FString::Printf(TEXT("%s: all of them"), What), Consumed, Engine.Num());
		Test.TestTrue(FString::Printf(TEXT("%s: back to the same value"), What),
			WriteBin(Struct, &FromEngine) == Engine);

		T FromPlan;
		FMemoryReader EngineReader(Planned, /*bIsPersistent=*/true);
		Struct->SerializeBin(EngineReader, &FromPlan);
		Test.TestFalse(FString::Printf(TEXT("%s: SerializeBin reads the plan's bytes"), What), EngineReader.IsError());
		Test.TestTrue(FString::Printf(TEXT("%s: back to the same value"), What),
			WriteBin(Struct, &FromPlan) == Engine);
	}

	TArray<uint8> FallbackBytes(FString Label, FString KindName, int32 Count, const TArray<int32>& Scores)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		Writer << Label;
		Writer << KindName;
		Writer << Count;
		for (int32 Score : Scores)
		{
			Writer << Score;
		}
		return Bytes;
	}

	TArray<uint8> SmallBytes(uint8 Flag, FString Name, int32 Removed, const TArray<int32>& Elements)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		Writer << Flag;
		Writer << Name;
		Writer << Removed;
		int32 Count = Elements.Num();
		Writer << Count;
		for (int32 Element : Elements)
		{
			Writer << Element;
		}
		return Bytes;
	}

	TArray<uint8> StringBytes(FString Text)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		Writer << Text;
		return Bytes;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWirePlanLeafParityTest,
	"CrowdySDK.Wire.PlanWritesSerializeBinBytesForEveryLeaf", CrowdyWirePlanTests::TestFlags)
bool FCrowdyWirePlanLeafParityTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWirePlanTests;

	FCrowdyWireTestLeaves Leaves;
	Leaves.I64 = -1234567890123LL;
	Leaves.D = 3.25;
	Leaves.I32 = -77;
	Leaves.F = 1.5f;
	Leaves.U16 = 65000;
	Leaves.I8 = -3;
	Leaves.bNative = true;
	Leaves.bBitA = 1;
	Leaves.bBitB = 0;
	Leaves.Kind = ECrowdyWireTestKind::Gamma;
	Leaves.Wide = ECrowdyWireTestWide::Second;
	Leaves.Legacy = CWTL_High;
	Leaves.Flags = ECrowdyWireTestFlags::Red | ECrowdyWireTestFlags::Blue;
	Leaves.Ansi = TEXT("plain text");
	Leaves.Wider = TEXT("café 世界");
	Leaves.Name = FName(TEXT("WirePlanLeafName"));
	Leaves.Fixed[0] = 7;
	Leaves.Fixed[1] = 8;
	Leaves.Fixed[2] = 9;
	ExpectParity(*this, TEXT("every leaf set"), Leaves);

	// Defaults put the flags enum at zero, the empty strings and None on the wire.
	ExpectParity(*this, TEXT("every leaf at its default"), FCrowdyWireTestLeaves());

	FCrowdyWireTestContainers Containers;
	Containers.Ints = { 1, 2, 3 };
	Containers.Vectors = { FVector(1.0, 2.0, 3.0), FVector(-4.0, 5.5, 0.25) };
	Containers.Strings = { TEXT("a"), TEXT("été") };
	Containers.IntSet = { 4, 5 };
	Containers.NameMap.Add(FName(TEXT("WirePlanKeyA")), 1);
	Containers.NameMap.Add(FName(TEXT("WirePlanKeyB")), 2);
	Containers.StringMap.Add(10, TEXT("ten"));
	ExpectParity(*this, TEXT("every container"), Containers);
	ExpectParity(*this, TEXT("every container empty"), FCrowdyWireTestContainers());

	// Engine structs travel as their fields and never through their own serializers, and still write the bytes
	// those serializers wrote. FTransform is not here: it has no serializer, and SerializeBin wrote it tagged.
	FCrowdyWireTestEngine Engine;
	Engine.Vector = FVector(1.0, -2.0, 3.5);
	Engine.Vector2D = FVector2D(-0.5, 8.0);
	Engine.Vector4 = FVector4(1.0, 2.0, 3.0, -4.0);
	Engine.Rotator = FRotator(5.0, 6.0, 7.0);
	Engine.Quat = FQuat(0.1, 0.2, 0.3, 0.9);
	Engine.IntPoint = FIntPoint(3, -4);
	Engine.IntVector = FIntVector(5, -6, 7);
	Engine.Guid = FGuid(1, 2, 3, 4);
	Engine.Color = FColor(10, 20, 30, 40);
	Engine.LinearColor = FLinearColor(0.1f, 0.2f, 0.3f, 0.4f);
	Engine.DateTime = FDateTime(2026, 12, 15, 10, 30, 0);
	Engine.Timespan = FTimespan::FromSeconds(90.0);
	Engine.Box = FBox(FVector(-1.0, -2.0, -3.0), FVector(1.0, 2.0, 3.0));
	Engine.Plane = FPlane(0.0, 0.0, 1.0, 5.0);
	Engine.Matrix = FMatrix(FPlane(1.0, 2.0, 3.0, 4.0), FPlane(5.0, 6.0, 7.0, 8.0), FPlane(9.0, 10.0, 11.0, 12.0),
		FPlane(13.0, 14.0, 15.0, 16.0));
	ExpectParity(*this, TEXT("engine structs"), Engine);
	ExpectParity(*this, TEXT("engine structs at their defaults"), FCrowdyWireTestEngine());

	// The array of vectors is one copy of its storage, which is what makes the plan cheap for it.
	const FCrowdyWirePlanRef Plan = CrowdyWirePlan::Find(FCrowdyWireTestContainers::StaticStruct());
	const bool bBulk = Plan->Ops.ContainsByPredicate([](const FCrowdyWireOp& Op)
	{
		return Op.Kind == ECrowdyWireOpKind::Array && Op.Size == sizeof(FVector);
	});
	TestTrue(TEXT("an array of vectors is carried as one copy per array"), bBulk);
	return true;
}

// A plain struct inside another travels as a byte length and its fields, and a text as its string. Both are
// read back whole, and a nested struct from a sender with fewer or more fields still reads.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWirePlanNestedStructTest,
	"CrowdySDK.Wire.PlanCarriesNestedStructsByLengthAndFields", CrowdyWirePlanTests::TestFlags)
bool FCrowdyWirePlanNestedStructTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWirePlanTests;

	const UScriptStruct* Struct = FCrowdyWireTestOuter::StaticStruct();
	TestTrue(TEXT("a plain struct travels as its fields"),
		CrowdyWirePlan::TravelsAsFields(FCrowdyWireTestInner::StaticStruct()));
	TestTrue(TEXT("so does an FTransform, which has no serializer of its own"),
		CrowdyWirePlan::TravelsAsFields(TBaseStructure<FTransform>::Get()));
	TestFalse(TEXT("an engine struct whose serializer fixed its bytes does not"),
		CrowdyWirePlan::TravelsAsFields(TBaseStructure<FVector>::Get()));

	FCrowdyWireTestOuter Source;
	Source.Before = 11;
	Source.Inner.A = 22;
	Source.Inner.B = TEXT("inner");
	Source.Text = FText::FromString(TEXT("said"));
	Source.After = 33;

	const TArray<uint8> Bytes = WritePlan(Struct, &Source);
	FCrowdyWireTestOuter Read;
	int32 Consumed = 0;
	TestTrue(TEXT("the nested struct reads"), ReadPlan(Struct, Bytes, &Read, Consumed) == ECrowdyWireRead::Ok);
	TestEqual(TEXT("all of it"), Consumed, Bytes.Num());
	TestEqual(TEXT("before"), Read.Before, 11);
	TestEqual(TEXT("inner number"), Read.Inner.A, 22);
	TestEqual(TEXT("inner string"), Read.Inner.B, FString(TEXT("inner")));
	TestEqual(TEXT("text"), Read.Text.ToString(), FString(TEXT("said")));
	TestEqual(TEXT("after"), Read.After, 33);

	// [Before][length][A][B][Text][After], with the inner string "inner" taking 4 + 6 bytes.
	uint32 Length = 0;
	FMemory::Memcpy(&Length, Bytes.GetData() + 4, sizeof(Length));
	TestEqual(TEXT("the length covers the inner fields"), static_cast<int32>(Length), 4 + 4 + 6);

	// An older sender: the inner struct carries only A.
	TArray<uint8> Older;
	{
		FMemoryWriter Writer(Older, /*bIsPersistent=*/true);
		int32 Before = 1;
		uint32 InnerLength = 4;
		int32 A = 2;
		FString Text = TEXT("t");
		int32 After = 3;
		Writer << Before << InnerLength << A << Text << After;
	}
	FCrowdyWireTestOuter FromOlder;
	TestTrue(TEXT("an inner struct with fewer fields reads"),
		ReadPlan(Struct, Older, &FromOlder, Consumed) == ECrowdyWireRead::Ok);
	TestEqual(TEXT("its field"), FromOlder.Inner.A, 2);
	TestTrue(TEXT("the missing one at its default"), FromOlder.Inner.B.IsEmpty());
	TestEqual(TEXT("and what follows still lines up"), FromOlder.After, 3);

	// A newer sender: the inner struct carries a field this build does not know.
	TArray<uint8> Newer;
	{
		FMemoryWriter Writer(Newer, /*bIsPersistent=*/true);
		int32 Before = 1;
		FString B = TEXT("b");
		uint32 InnerLength = 4 + 4 + 2 + 8;
		int32 A = 2;
		int64 Unknown = 99;
		FString Text = TEXT("t");
		int32 After = 3;
		Writer << Before << InnerLength << A << B << Unknown << Text << After;
	}
	FCrowdyWireTestOuter FromNewer;
	TestTrue(TEXT("an inner struct with more fields reads"),
		ReadPlan(Struct, Newer, &FromNewer, Consumed) == ECrowdyWireRead::Ok);
	TestEqual(TEXT("its known fields"), FromNewer.Inner.B, FString(TEXT("b")));
	TestEqual(TEXT("and skips the rest"), FromNewer.After, 3);
	return true;
}

// Received bytes no conforming sender writes: each is refused or bounded before anything is allocated.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWirePlanForgedInputTest,
	"CrowdySDK.Wire.PlanRefusesForgedInput", CrowdyWirePlanTests::TestFlags)
bool FCrowdyWirePlanForgedInputTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWirePlanTests;

	const UScriptStruct* Fallback = FCrowdyWireTestFallback::StaticStruct();
	int32 Consumed = 0;

	{
		FCrowdyWireTestFallback Read;
		TestTrue(TEXT("a well-formed payload reads"), ReadPlan(Fallback,
			FallbackBytes(TEXT("x"), TEXT("ECrowdyWireTestKind::Beta"), 2, { 7, 8 }), &Read, Consumed)
			== ECrowdyWireRead::Ok);
		TestTrue(TEXT("with its enum"), Read.Kind == ECrowdyWireTestKind::Beta);
		TestEqual(TEXT("and its array"), Read.Scores.Num(), 2);
	}
	{
		FCrowdyWireTestFallback Read;
		ReadPlan(Fallback, FallbackBytes(TEXT(""), TEXT("Gamma"), 0, {}), &Read, Consumed);
		TestTrue(TEXT("an enum's short name reads"), Read.Kind == ECrowdyWireTestKind::Gamma);
	}
	{
		FCrowdyWireTestFallback Read;
		Read.Kind = ECrowdyWireTestKind::Alpha;
		TestTrue(TEXT("an unknown enum name still reads"), ReadPlan(Fallback,
			FallbackBytes(TEXT(""), TEXT("ECrowdyWireTestKind::Omega"), 0, {}), &Read, Consumed) == ECrowdyWireRead::Ok);
		TestTrue(TEXT("as the enum's None"), Read.Kind == ECrowdyWireTestKind::None);
	}
	{
		FCrowdyWireTestFallback Read;
		TestTrue(TEXT("a negative count is refused"), ReadPlan(Fallback,
			FallbackBytes(TEXT(""), TEXT("None"), -1, {}), &Read, Consumed) == ECrowdyWireRead::Invalid);
	}
	{
		FCrowdyWireTestFallback Read;
		TestTrue(TEXT("a count past the cap is refused"), ReadPlan(Fallback,
			FallbackBytes(TEXT(""), TEXT("None"), CrowdyWirePlan::MaxCount + 1, {}), &Read, Consumed)
			== ECrowdyWireRead::Invalid);
		TestEqual(TEXT("before anything is allocated"), Read.Scores.Max(), 0);
	}
	{
		FCrowdyWireTestFallback Read;
		TestTrue(TEXT("a count past the bytes left reads as short"), ReadPlan(Fallback,
			FallbackBytes(TEXT(""), TEXT("None"), 1000, { 1, 2 }), &Read, Consumed) == ECrowdyWireRead::Short);
		TestEqual(TEXT("before anything is allocated"), Read.Scores.Max(), 0);
	}
	{
		TArray<uint8> Truncated = FallbackBytes(TEXT("x"), TEXT("None"), 2, { 7, 8 });
		Truncated.Pop();
		FCrowdyWireTestFallback Read;
		TestTrue(TEXT("a truncated payload reads as short"),
			ReadPlan(Fallback, Truncated, &Read, Consumed) == ECrowdyWireRead::Short);
	}
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		int32 SaveNum = MIN_int32;
		Writer << SaveNum;
		FString Out;
		FCrowdyWireReader Reader(Bytes);
		TestTrue(TEXT("a string length no writer produces is refused"),
			CrowdyWirePlan::ReadString(Reader, Out) == ECrowdyWireRead::Invalid);
	}
	{
		TArray<uint8> Bytes = StringBytes(TEXT("abc"));
		Bytes[0] = 0xFF;
		Bytes[1] = 0xFF;
		Bytes[2] = 0xFF;
		Bytes[3] = 0x7F;
		FString Out;
		FCrowdyWireReader Reader(Bytes);
		TestTrue(TEXT("a string longer than the bytes left reads as short"),
			CrowdyWirePlan::ReadString(Reader, Out) == ECrowdyWireRead::Short);
		TestEqual(TEXT("before anything is allocated"), Out.GetCharArray().Max(), 0);
	}

	const UScriptStruct* Small = FCrowdyWireTestSmall::StaticStruct();
	{
		FCrowdyWireTestSmall Read;
		TestTrue(TEXT("a bool that is neither 0 nor 1 is refused"),
			ReadPlan(Small, SmallBytes(2, TEXT(""), 0, {}), &Read, Consumed) == ECrowdyWireRead::Invalid);
	}
	{
		FCrowdyWireTestSmall Read;
		TestTrue(TEXT("a set with a removal count is refused"),
			ReadPlan(Small, SmallBytes(0, TEXT(""), 1, {}), &Read, Consumed) == ECrowdyWireRead::Invalid);
	}
	{
		FCrowdyWireTestSmall Read;
		TestTrue(TEXT("a set with repeated elements reads"),
			ReadPlan(Small, SmallBytes(1, TEXT(""), 0, { 5, 5, 6 }), &Read, Consumed) == ECrowdyWireRead::Ok);
		TestEqual(TEXT("each element once"), Read.Set.Num(), 2);
	}
	{
		FCrowdyWireTestSmall Read;
		TestTrue(TEXT("a name of 1024 characters is refused"), ReadPlan(Small,
			SmallBytes(0, FString::ChrN(CrowdyNameBudget::MaxNameChars + 1, TEXT('n')), 0, {}), &Read, Consumed)
			== ECrowdyWireRead::Invalid);
	}
	{
		const int64 Spent = CrowdyNameBudget::SpentForTest();
		CrowdyNameBudget::ResetForTest(CrowdyNameBudget::MaxNewNameChars);

		FCrowdyWireTestSmall Read;
		const FString Fresh = FString::Printf(TEXT("WirePlanFresh_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
		const ECrowdyWireRead Result = ReadPlan(Small, SmallBytes(1, Fresh, 0, {}), &Read, Consumed);
		CrowdyNameBudget::ResetForTest(Spent);

		TestTrue(TEXT("a new name once the budget is spent still reads"), Result == ECrowdyWireRead::Ok);
		TestTrue(TEXT("as None"), Read.Name.IsNone());
		TestTrue(TEXT("and the rest of the payload with it"), Read.bFlag);
	}

	const FProperty* NameMap = FCrowdyWireTestContainers::StaticStruct()->FindPropertyByName(TEXT("NameMap"));
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
		int32 Removed = 0;
		int32 Count = 2;
		FString Key = TEXT("WirePlanKeyA");
		int32 First = 1;
		int32 Second = 2;
		Writer << Removed << Count << Key << First << Key << Second;

		TMap<FName, int32> Map;
		TestTrue(TEXT("a map with a repeated key reads"),
			ReadProperty(NameMap, ECrowdyWireForm::Payload, Bytes, &Map) == ECrowdyWireRead::Ok);
		TestEqual(TEXT("each key once"), Map.Num(), 1);
	}

	const UScriptStruct* LeavesStruct = FCrowdyWireTestLeaves::StaticStruct();
	{
		ECrowdyWireTestWide Wide = ECrowdyWireTestWide::First;
		TestTrue(TEXT("an unknown name for an enum with no None reads"), ReadProperty(
			LeavesStruct->FindPropertyByName(TEXT("Wide")), ECrowdyWireForm::Payload, StringBytes(TEXT("Third")), &Wide)
			== ECrowdyWireRead::Ok);
		TestEqual(TEXT("as the enum's MAX"), static_cast<int64>(Wide), StaticEnum<ECrowdyWireTestWide>()->GetMaxEnumValue());
	}
	{
		ECrowdyWireTestKind Kind = ECrowdyWireTestKind::Alpha;
		const TArray<uint8> Unknown = { 9 };
		TestTrue(TEXT("an unknown value reads by value"), ReadProperty(
			LeavesStruct->FindPropertyByName(TEXT("Kind")), ECrowdyWireForm::State, Unknown, &Kind) == ECrowdyWireRead::Ok);
		TestTrue(TEXT("as the enum's None"), Kind == ECrowdyWireTestKind::None);
	}
	{
		const FProperty* FlagsProp = LeavesStruct->FindPropertyByName(TEXT("Flags"));
		ECrowdyWireTestFlags Flags = ECrowdyWireTestFlags::None;
		ReadProperty(FlagsProp, ECrowdyWireForm::Payload, StringBytes(TEXT("Red | Blue")), &Flags);
		TestTrue(TEXT("flags read by their names"), Flags == (ECrowdyWireTestFlags::Red | ECrowdyWireTestFlags::Blue));
		ReadProperty(FlagsProp, ECrowdyWireForm::Payload, StringBytes(TEXT("Red | Purple")), &Flags);
		TestTrue(TEXT("and an unknown flag reads as None"), Flags == ECrowdyWireTestFlags::None);
	}
	return true;
}

// What a plan cannot carry is refused when it is built, naming the field, and the registries refuse it with it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWirePlanRefusalTest,
	"CrowdySDK.Wire.PlanRefusesWhatItCannotCarry", CrowdyWirePlanTests::TestFlags)
bool FCrowdyWirePlanRefusalTest::RunTest(const FString& Parameters)
{
	FString Reason;
	TestFalse(TEXT("an object reference is refused"),
		CrowdyWirePlan::CanCarry(FCrowdyWireTestObjectHolder::StaticStruct(), Reason));
	TestTrue(FString::Printf(TEXT("naming it (%s)"), *Reason), Reason.Contains(TEXT("Target")));

	TestTrue(TEXT("every leaf kind is carried"), CrowdyWirePlan::CanCarry(FCrowdyWireTestLeaves::StaticStruct(), Reason));
	TestTrue(TEXT("every container kind is carried"),
		CrowdyWirePlan::CanCarry(FCrowdyWireTestContainers::StaticStruct(), Reason));
	TestTrue(TEXT("every soft reference kind is carried"),
		CrowdyWirePlan::CanCarry(FCrowdyWireTestSoft::StaticStruct(), Reason));
	TestTrue(TEXT("an instanced struct is carried in a payload"),
		CrowdyWirePlan::CanCarry(FCrowdyWireTestInstanced::StaticStruct(), Reason));

	const FProperty* Instance = FCrowdyWireTestInstanced::StaticStruct()->FindPropertyByName(TEXT("Instance"));
	TestFalse(TEXT("but not in CrowdyState"), CrowdyWirePlan::CanCarry(Instance, ECrowdyWireForm::State, Reason));
	TestTrue(FString::Printf(TEXT("saying why (%s)"), *Reason), Reason.Contains(TEXT("CrowdyState")));
	TestTrue(TEXT("and it is carried as an RPC parameter"), CrowdyWirePlan::CanCarry(Instance, ECrowdyWireForm::Rpc, Reason));

	const UScriptStruct* Tags = FCrowdyWireTestTags::StaticStruct();
	const bool bTagsCarried = CrowdyWirePlan::CanCarry(Tags, Reason);
	TestTrue(FString::Printf(TEXT("a gameplay tag and a tag container are carried in a payload (%s)"), *Reason),
		bTagsCarried);
	for (const TCHAR* Field : { TEXT("Tag"), TEXT("Tags") })
	{
		const FProperty* Prop = Tags->FindPropertyByName(Field);
		TestTrue(FString::Printf(TEXT("%s is carried as an RPC parameter"), Field),
			CrowdyWirePlan::CanCarry(Prop, ECrowdyWireForm::Rpc, Reason));
		TestTrue(FString::Printf(TEXT("%s is carried in CrowdyState"), Field),
			CrowdyWirePlan::CanCarry(Prop, ECrowdyWireForm::State, Reason));

		const FCrowdyWirePlanRef StatePlan = CrowdyWirePlan::FindForProperties(nullptr, 0, ECrowdyWireForm::State,
			[Prop](TArray<const FProperty*>& OutProperties)
			{
				OutProperties.Add(Prop);
			});
		TestTrue(FString::Printf(TEXT("%s reads through the plan in CrowdyState, which finds names rather than making them"), Field),
			StatePlan.IsValid() && StatePlan->Roots[0].Key != INDEX_NONE);
	}

	AddExpectedErrorPlain(TEXT("cannot travel as an event"), EAutomationExpectedErrorFlags::Contains, 1);
	AddExpectedErrorPlain(TEXT("cannot travel as actor state"), EAutomationExpectedErrorFlags::Contains, 1);

	FCrowdyTypeID TypeID = 0;
	UEventPayloadRegistry::Get()->RegisterStruct(FCrowdyWireTestObjectHolder::StaticStruct(), 61250);
	TestFalse(TEXT("the event registry does not register it"),
		UEventPayloadRegistry::Get()->GetID(FCrowdyWireTestObjectHolder::StaticStruct(), TypeID));

	UActorUpdatePayloadRegistry::Get()->RegisterStruct(FCrowdyWireTestObjectHolder::StaticStruct(), 61251);
	TestFalse(TEXT("nor does the actor state registry"),
		UActorUpdatePayloadRegistry::Get()->GetID(FCrowdyWireTestObjectHolder::StaticStruct(), TypeID));
	return true;
}

// The measurement for the fallback shape. It asserts nothing about time: a machine under load would make an
// assertion here fail for a reason that has nothing to do with the code.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWirePlanFallbackCostTest,
	"CrowdySDK.Wire.PlanFallbackCost", CrowdyWirePlanTests::TestFlags)
bool FCrowdyWirePlanFallbackCostTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWirePlanTests;

	const UScriptStruct* Struct = FCrowdyWireTestFallback::StaticStruct();

	FCrowdyWireTestFallback Source;
	Source.Label = TEXT("squad-leader");
	Source.Kind = ECrowdyWireTestKind::Beta;
	Source.Scores = { 1, 2, 3, 4, 5, 6, 7, 8 };

	constexpr int32 WarmUpIterations = 20000;
	constexpr int32 Iterations = 200000;

	TArray<uint8> Buffer;
	FCrowdyWireTestFallback Sink;

	const auto ReflectiveWrite = [&]()
	{
		Buffer.Reset();
		FMemoryWriter Writer(Buffer, /*bIsPersistent=*/true);
		Struct->SerializeBin(Writer, &Source);
	};

	const auto PlannedWrite = [&]()
	{
		Buffer.Reset();
		FMemoryWriter Writer(Buffer, /*bIsPersistent=*/true);
		CrowdyWirePlan::Write(*CrowdyWirePlan::Find(Struct), Writer, &Source);
	};

	const auto ReflectiveRead = [&]()
	{
		FMemoryReader Reader(Buffer, /*bIsPersistent=*/true);
		Struct->SerializeBin(Reader, &Sink);
	};

	const auto PlannedRead = [&]()
	{
		FCrowdyWireReader Reader(Buffer);
		CrowdyWirePlan::Read(*CrowdyWirePlan::Find(Struct), Reader, &Sink);
	};

	const auto TimeNanoseconds = [](auto&& Body, const int32 Count) -> double
	{
		const double Start = FPlatformTime::Seconds();
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Body();
		}
		return (FPlatformTime::Seconds() - Start) * 1000000000.0 / static_cast<double>(Count);
	};

	for (int32 Index = 0; Index < WarmUpIterations; ++Index)
	{
		ReflectiveWrite();
		PlannedWrite();
		ReflectiveRead();
		PlannedRead();
	}

	ReflectiveWrite();
	const int32 ReflectiveBytes = Buffer.Num();
	const double ReflectiveReadNs = TimeNanoseconds(ReflectiveRead, Iterations);
	const double PlannedReadNs = TimeNanoseconds(PlannedRead, Iterations);
	const double ReflectiveWriteNs = TimeNanoseconds(ReflectiveWrite, Iterations);
	const double PlannedWriteNs = TimeNanoseconds(PlannedWrite, Iterations);

	TestEqual(TEXT("both sides moved the same number of bytes"), Buffer.Num(), ReflectiveBytes);
	TestEqual(TEXT("and the read landed"), Sink.Scores.Num(), Source.Scores.Num());

	UE_LOG(LogCrowdyNet, Display,
		TEXT("[WirePlan] fallback %d bytes. write: SerializeBin %.1f ns, plan %.1f ns. read: SerializeBin %.1f ns, plan %.1f ns."),
		ReflectiveBytes, ReflectiveWriteNs, PlannedWriteNs, ReflectiveReadNs, PlannedReadNs);
	AddInfo(FString::Printf(TEXT("WirePlan fallback write SerializeBin=%.1fns plan=%.1fns read SerializeBin=%.1fns plan=%.1fns"),
		ReflectiveWriteNs, PlannedWriteNs, ReflectiveReadNs, PlannedReadNs));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
