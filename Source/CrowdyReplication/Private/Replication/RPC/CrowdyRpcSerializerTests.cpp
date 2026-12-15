#include "Replication/RPC/CrowdyRpcTestTarget.h"

#include "GameFramework/Actor.h"

void UCrowdyRpcTestTarget::Primitives_Implementation(bool bInFlag, int32 InI32, int64 InI64, float InF, double InD,
	const FString& InStr, FName InName)
{
	++CallCount;
	GotFlag = bInFlag;
	GotI32 = InI32;
	GotI64 = InI64;
	GotF = InF;
	GotD = InD;
	GotStr = InStr;
	GotName = InName;
}

void UCrowdyRpcTestTarget::Structs_Implementation(FVector InVector, FRotator InRotator, FTransform InTransform)
{
	++CallCount;
	GotVector = InVector;
	GotRotator = InRotator;
	GotTransform = InTransform;
}

void UCrowdyRpcTestTarget::NoArgs_Implementation()
{
	++CallCount;
}

void UCrowdyRpcTestTarget::Reordered_Implementation(int32 InI32, bool bInFlag)
{
	++CallCount;
	GotI32 = InI32;
	GotFlag = bInFlag;
}

void UCrowdyRpcTestTarget::MacroEvent_Implementation(int32 InAmmo, FVector InDir)
{
	++CallCount;
	GotI32 = InAmmo;
	GotVector = InDir;
}

bool UCrowdyRpcTestTarget::ReturnsValue_Implementation(int32 InValue)
{
	return InValue != 0;
}

void UCrowdyRpcTestTarget::OutParam_Implementation(int32 InValue, int32& OutResult)
{
	OutResult = InValue;
}

void UCrowdyRpcTestTarget::ObjectParam_Implementation(UObject* InObject)
{
	++CallCount;
	GotObject = InObject;
}

void UCrowdyRpcTestTarget::Containers_Implementation(const TArray<int32>& InInts, const TArray<FVector>& InVecs,
	const TMap<FName, int32>& InMap)
{
	++CallCount;
	GotInts = InInts;
	GotVecs = InVecs;
	GotMap = InMap;
}

void UCrowdyRpcTestTarget::ObjectArray_Implementation(const TArray<UObject*>& InObjects)
{
}

void UCrowdyRpcTestTarget::SingleIntArray_Implementation(const TArray<int32>& In)
{
	++CallCount;
	GotInts = In;
}

void UCrowdyRpcTestTarget::ClassRef_Implementation(UClass* InClass)
{
	++CallCount;
	GotClass = InClass;
}

void UCrowdyRpcTestTarget::ActorRef_Implementation(AActor* InActor)
{
	++CallCount;
	GotObject = InActor;
}

void UCrowdyRpcTestTarget::ClassArray_Implementation(const TArray<UClass*>& InClasses)
{
	++CallCount;
	GotClasses = InClasses;
}

void UCrowdyRpcTestTarget::ActorArray_Implementation(const TArray<AActor*>& InActors)
{
	++CallCount;
	GotActors = InActors;
}

void UCrowdyRpcTestTarget::ObjectMap_Implementation(const TMap<FName, AActor*>& InMap)
{
}

void UCrowdyRpcTestTarget::IntSet_Implementation(const TSet<int32>& In)
{
	++CallCount;
	GotSet = In;
}

void UCrowdyRpcTestTarget::NameIntMap_Implementation(const TMap<FName, int32>& In)
{
	++CallCount;
	GotMap = In;
}

void UCrowdyRpcTestTarget::NameVecMap_Implementation(const TMap<FName, FVector>& In)
{
	++CallCount;
	GotVecMap = In;
}

void UCrowdyRpcTestTarget::StructWithContainer_Implementation(const FCrowdyRpcNestedContainer& In)
{
	++CallCount;
	GotInts = In.Values;
}

void UCrowdyRpcTestTarget::Instanced_Implementation(int32 InBefore, const FInstancedStruct& In)
{
	++CallCount;
}

void UCrowdyRpcTestTarget::ObjectHolder_Implementation(const FCrowdyRpcObjectHolder& In)
{
	++CallCount;
}

void UCrowdyRpcTestTarget::EditorOnlyHolder_Implementation(const FCrowdyRpcEditorOnlyHolder& In)
{
	++CallCount;
}

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Replication/RPC/CrowdyRPC.h"
#include "Serialization/MemoryWriter.h" // hand-crafting an untrusted blob
#include "UObject/Stack.h" // FOutParmRec

namespace
{
	constexpr EAutomationTestFlags CrowdyRpcTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;
}

// The marshal side (typed args into FCrowdyRpcCall) and the apply side (call into a frame, then
// ProcessEvent) are exercised back-to-back so the round-trip covers exactly what the wire carries
// between them. SendChecked itself now routes over the transport, so it can no longer stand in for
// the receive side the way it did before transport existed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcPrimitiveRoundTripTest,
	"CrowdySDK.RPC.PrimitiveRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcPrimitiveRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	TestNotNull(TEXT("Target created"), Target);

	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("Primitives_Implementation"));
	TestNotNull(TEXT("Primitives resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	const FString Sent(TEXT("hello crowdy world"));
	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::Primitives_Implementation,
		true, 42, static_cast<int64>(9000000001), 1.25f, 3.5, Sent, FName(TEXT("MyTag")));
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked exactly once"), Target->CallCount, 1);
	TestEqual(TEXT("bool"), Target->GotFlag, true);
	TestEqual(TEXT("int32"), Target->GotI32, 42);
	TestEqual(TEXT("int64"), Target->GotI64, static_cast<int64>(9000000001));
	TestEqual(TEXT("float"), Target->GotF, 1.25f);
	TestEqual(TEXT("double"), Target->GotD, 3.5);
	TestEqual(TEXT("FString"), Target->GotStr, Sent);
	TestTrue(TEXT("FName"), Target->GotName == FName(TEXT("MyTag")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcStructRoundTripTest,
	"CrowdySDK.RPC.StructRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcStructRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	TestNotNull(TEXT("Target created"), Target);

	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("Structs_Implementation"));
	TestNotNull(TEXT("Structs resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	const FVector Vec(1.0, -2.5, 3.25);
	const FRotator Rot(10.0, 20.0, 30.0);
	const FTransform Xform(Rot.Quaternion(), Vec, FVector(2.0, 3.0, 4.0));

	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::Structs_Implementation, Vec, Rot, Xform);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked exactly once"), Target->CallCount, 1);
	TestTrue(TEXT("FVector"), Target->GotVector.Equals(Vec));
	TestTrue(TEXT("FRotator"), Target->GotRotator.Equals(Rot));
	TestTrue(TEXT("FTransform"), Target->GotTransform.Equals(Xform));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcContainerRoundTripTest,
	"CrowdySDK.RPC.ContainerRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcContainerRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	TestNotNull(TEXT("Target created"), Target);

	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("Containers_Implementation"));
	TestNotNull(TEXT("Containers resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	// A container parameter is never plain-old-data, so the non-POD frame path must engage.
	TestFalse(TEXT("container signature is not POD"), Info.bParamsPOD);

	const TArray<int32> Ints = { 1, 2, 3, -4, 5 };
	const TArray<FVector> Vecs = { FVector(1.0, 2.0, 3.0), FVector(-4.0, -5.0, -6.0) };
	TMap<FName, int32> Map;
	Map.Add(FName(TEXT("Red")), 10);
	Map.Add(FName(TEXT("Blue")), 20);

	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::Containers_Implementation, Ints, Vecs, Map);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked exactly once"), Target->CallCount, 1);
	TestTrue(TEXT("int array round-trips"), Target->GotInts == Ints);

	bool bVecsEqual = Target->GotVecs.Num() == Vecs.Num();
	for (int32 i = 0; bVecsEqual && i < Vecs.Num(); ++i)
	{
		bVecsEqual = Target->GotVecs[i].Equals(Vecs[i]);
	}
	TestTrue(TEXT("vector array round-trips"), bVecsEqual);

	TestEqual(TEXT("map size"), Target->GotMap.Num(), 2);
	TestEqual(TEXT("map Red"), Target->GotMap.FindRef(FName(TEXT("Red"))), 10);
	TestEqual(TEXT("map Blue"), Target->GotMap.FindRef(FName(TEXT("Blue"))), 20);

	// Empty containers must round-trip as empty (not stale, not null).
	const TArray<int32> EmptyInts;
	const TArray<FVector> EmptyVecs;
	const TMap<FName, int32> EmptyMap;
	const FCrowdyRpcCall EmptyCall = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::Containers_Implementation, EmptyInts, EmptyVecs, EmptyMap);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, EmptyCall);

	TestEqual(TEXT("invoked again"), Target->CallCount, 2);
	TestEqual(TEXT("int array now empty"), Target->GotInts.Num(), 0);
	TestEqual(TEXT("vector array now empty"), Target->GotVecs.Num(), 0);
	TestEqual(TEXT("map now empty"), Target->GotMap.Num(), 0);

	return true;
}

// Regression for the Blueprint send path: the VM keeps a const-ref container parameter in the
// out-parm records (the caller's storage), not inline in the event's locals block. Serializing
// from the locals alone would emit an empty array; SerializeParams must read the out-parm record.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcOutParmFrameReadTest,
	"CrowdySDK.RPC.OutParmFrameRead", CrowdyRpcTestFlags)
bool FCrowdyRpcOutParmFrameReadTest::RunTest(const FString& Parameters)
{
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("SingleIntArray_Implementation"));
	TestNotNull(TEXT("SingleIntArray resolved"), Fn);
	if (!Fn)
	{
		return false;
	}

	FArrayProperty* ArrayParam = nullptr;
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm) && !FCrowdyRPC::IsTrueOutputParam(*It))
		{
			ArrayParam = CastField<FArrayProperty>(*It);
			break;
		}
	}
	TestNotNull(TEXT("array param found"), ArrayParam);
	if (!ArrayParam)
	{
		return false;
	}
	// The fix only matters because the VM routes this param through the out-parm records.
	TestTrue(TEXT("param is by-ref/out (const-ref container)"), ArrayParam->HasAnyPropertyFlags(CPF_OutParm));

	// A zeroed, initialized locals frame, as the VM leaves an out/by-ref param: empty here,
	// with the real value reachable only through the out-parm record.
	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Locals = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Locals, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(Locals);
		}
	}

	const TArray<int32> Source = { 7, 8, 9 };
	FOutParmRec Rec;
	Rec.Property = ArrayParam;
	Rec.PropAddr = reinterpret_cast<uint8*>(const_cast<TArray<int32>*>(&Source));
	Rec.NextOutParm = nullptr;

	// Reading the locals alone serializes an empty array (version + count 0 = 5 bytes); resolving
	// the out-parm record must serialize the three elements instead.
	TArray<uint8> Blob;
	FCrowdyRPC::SerializeParams(Fn, Locals, Blob, &Rec);
	TestTrue(TEXT("out-parm array serialized non-empty"), Blob.Num() > 5);

	// And it round-trips back to the same values.
	uint8* DestFrame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(DestFrame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(DestFrame);
		}
	}
	const bool bOk = FCrowdyRPC::DeserializeParams(Fn, Blob, DestFrame);
	TestTrue(TEXT("deserialized"), bOk);
	const TArray<int32>* Got = ArrayParam->ContainerPtrToValuePtr<TArray<int32>>(DestFrame);
	TestEqual(TEXT("element count"), Got->Num(), 3);
	if (Got->Num() == 3)
	{
		TestEqual(TEXT("e0"), (*Got)[0], 7);
		TestEqual(TEXT("e1"), (*Got)[1], 8);
		TestEqual(TEXT("e2"), (*Got)[2], 9);
	}

	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->DestroyValue_InContainer(Locals);
			It->DestroyValue_InContainer(DestFrame);
		}
	}

	return true;
}

// Tier 2: a class reference round-trips by path with no world or subsystem in play.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcClassRefRoundTripTest,
	"CrowdySDK.RPC.ClassRefRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcClassRefRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("ClassRef_Implementation"));
	TestNotNull(TEXT("ClassRef resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	UClass* Sent = UCrowdyRpcTestTarget::StaticClass();
	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::ClassRef_Implementation, Sent);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked once"), Target->CallCount, 1);
	TestTrue(TEXT("class resolved by path"), Target->GotClass == Sent);
	return true;
}

// Tier 2: a null object reference round-trips as null (and clears any prior value).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcNullObjectRoundTripTest,
	"CrowdySDK.RPC.NullObjectRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcNullObjectRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("ObjectParam_Implementation"));
	TestNotNull(TEXT("ObjectParam resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	// Poison the result so a pass proves the null was carried, not left over.
	Target->GotObject = Target;

	UObject* Sent = nullptr;
	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::ObjectParam_Implementation, Sent);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestNull(TEXT("null object round-trips as null"), Target->GotObject);
	return true;
}

// Tier 2: an asset reference round-trips by path. Loads a stock engine asset; if it is not
// available in this environment the test no-ops rather than failing.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcAssetRefRoundTripTest,
	"CrowdySDK.RPC.AssetRefRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcAssetRefRoundTripTest::RunTest(const FString& Parameters)
{
	UObject* Asset = LoadObject<UObject>(nullptr, TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial"));
	if (!Asset)
	{
		AddInfo(TEXT("DefaultMaterial not available; skipping asset round-trip."));
		return true;
	}

	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("ObjectParam_Implementation"));
	TestNotNull(TEXT("ObjectParam resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::ObjectParam_Implementation, Asset);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestTrue(TEXT("asset resolved by path"), Target->GotObject == Asset);
	return true;
}

// Tier 2: the canonical type folds in the referenced class, so object parameters of different
// classes (and a class reference) never collapse to the same FunctionID.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcObjectCanonicalDistinctTest,
	"CrowdySDK.RPC.ObjectCanonicalDistinct", CrowdyRpcTestFlags)
bool FCrowdyRpcObjectCanonicalDistinctTest::RunTest(const FString& Parameters)
{
	UClass* Class = UCrowdyRpcTestTarget::StaticClass();

	const auto FirstInputParam = [](UFunction* Fn) -> FProperty*
	{
		if (Fn)
		{
			for (TFieldIterator<FProperty> It(Fn); It; ++It)
			{
				if (It->HasAnyPropertyFlags(CPF_Parm) && !FCrowdyRPC::IsTrueOutputParam(*It))
				{
					return *It;
				}
			}
		}
		return nullptr;
	};

	FProperty* ObjectParam = FirstInputParam(Class->FindFunctionByName(TEXT("ObjectParam_Implementation")));
	FProperty* ActorParam = FirstInputParam(Class->FindFunctionByName(TEXT("ActorRef_Implementation")));
	FProperty* ClassParam = FirstInputParam(Class->FindFunctionByName(TEXT("ClassRef_Implementation")));
	TestNotNull(TEXT("object param"), ObjectParam);
	TestNotNull(TEXT("actor param"), ActorParam);
	TestNotNull(TEXT("class param"), ClassParam);
	if (ObjectParam && ActorParam && ClassParam)
	{
		const FString ObjectType = FCrowdyRPC::CanonicalParamType(ObjectParam);
		const FString ActorType = FCrowdyRPC::CanonicalParamType(ActorParam);
		const FString ClassType = FCrowdyRPC::CanonicalParamType(ClassParam);
		TestNotEqual(TEXT("UObject and AActor differ"), ObjectType, ActorType);
		TestNotEqual(TEXT("object and class references differ"), ObjectType, ClassType);
	}
	return true;
}

// Tier 3: an array of class references round-trips with no world or subsystem - each element
// resolves by path. A null element survives as null at its index (length preserved), and an empty
// array round-trips empty. This covers the object-array codec mechanics (count + per-element); the
// entity-array case needs a live subsystem and is signed off in the manual PIE matrix.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcClassArrayRoundTripTest,
	"CrowdySDK.RPC.ClassArrayRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcClassArrayRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("ClassArray_Implementation"));
	TestNotNull(TEXT("ClassArray resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	// An object-array parameter is never plain-old-data, so the non-POD frame path must engage.
	TestFalse(TEXT("object-array signature is not POD"), Info.bParamsPOD);

	// A null element in the middle must decode to null in place so index-based callers stay correct.
	TArray<UClass*> Sent = { UCrowdyRpcTestTarget::StaticClass(), nullptr, UObject::StaticClass() };
	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::ClassArray_Implementation, Sent);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked once"), Target->CallCount, 1);
	TestEqual(TEXT("length preserved"), Target->GotClasses.Num(), 3);
	if (Target->GotClasses.Num() == 3)
	{
		TestTrue(TEXT("element 0 resolved"), Target->GotClasses[0] == UCrowdyRpcTestTarget::StaticClass());
		TestNull(TEXT("element 1 is null in place"), Target->GotClasses[1]);
		TestTrue(TEXT("element 2 resolved"), Target->GotClasses[2] == UObject::StaticClass());
	}

	// An empty array round-trips as empty, not stale.
	const TArray<UClass*> Empty;
	const FCrowdyRpcCall EmptyCall = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::ClassArray_Implementation, Empty);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, EmptyCall);

	TestEqual(TEXT("invoked again"), Target->CallCount, 2);
	TestEqual(TEXT("empty array round-trips empty"), Target->GotClasses.Num(), 0);
	return true;
}

// Tier 3: the canonical type folds the container kind together with the element's referenced class,
// so arrays of different object element types - and an array versus a scalar of the same class -
// never collapse to the same FunctionID.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcObjectArrayCanonicalTest,
	"CrowdySDK.RPC.ObjectArrayCanonical", CrowdyRpcTestFlags)
bool FCrowdyRpcObjectArrayCanonicalTest::RunTest(const FString& Parameters)
{
	UClass* Class = UCrowdyRpcTestTarget::StaticClass();

	const auto FirstInputParam = [](UFunction* Fn) -> FProperty*
	{
		if (Fn)
		{
			for (TFieldIterator<FProperty> It(Fn); It; ++It)
			{
				if (It->HasAnyPropertyFlags(CPF_Parm) && !FCrowdyRPC::IsTrueOutputParam(*It))
				{
					return *It;
				}
			}
		}
		return nullptr;
	};

	FProperty* ActorArray = FirstInputParam(Class->FindFunctionByName(TEXT("ActorArray_Implementation")));
	FProperty* ClassArray = FirstInputParam(Class->FindFunctionByName(TEXT("ClassArray_Implementation")));
	FProperty* ActorScalar = FirstInputParam(Class->FindFunctionByName(TEXT("ActorRef_Implementation")));
	TestNotNull(TEXT("actor array param"), ActorArray);
	TestNotNull(TEXT("class array param"), ClassArray);
	TestNotNull(TEXT("actor scalar param"), ActorScalar);
	if (ActorArray && ClassArray && ActorScalar)
	{
		const FString ActorArrayType = FCrowdyRPC::CanonicalParamType(ActorArray);
		const FString ClassArrayType = FCrowdyRPC::CanonicalParamType(ClassArray);
		const FString ActorScalarType = FCrowdyRPC::CanonicalParamType(ActorScalar);
		TestNotEqual(TEXT("arrays of different element types differ"), ActorArrayType, ClassArrayType);
		TestNotEqual(TEXT("array and scalar of the same class differ"), ActorArrayType, ActorScalarType);
	}
	return true;
}

// Tier 3: a forged element count is untrusted input and must drop the whole call rather than drive a
// huge allocation. Mirrors VersionMismatchDropped, but at the array level - the count alone trips the
// bound, before any element bytes are read.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcObjectArrayBogusCountDroppedTest,
	"CrowdySDK.RPC.ObjectArrayBogusCountDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcObjectArrayBogusCountDroppedTest::RunTest(const FString& Parameters)
{
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("ClassArray_Implementation"));
	TestNotNull(TEXT("ClassArray resolved"), Fn);
	if (!Fn)
	{
		return false;
	}

	// The version byte the deserializer expects, then an out-of-range element count for the single
	// array parameter. No element bytes follow; the count alone must trip the guard.
	TArray<uint8> Blob;
	{
		FMemoryWriter Writer(Blob, /*bIsPersistent=*/true);
		uint8 Version = CrowdyRpcParamBlobVersion;
		Writer << Version;
		int32 BogusCount = MAX_int32;
		Writer << BogusCount;
	}

	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(Frame);
		}
	}

	// The drop emits a warning (expected here); warnings do not fail automation tests.
	const bool bAccepted = FCrowdyRPC::DeserializeParams(Fn, Blob, Frame);
	TestFalse(TEXT("forged element count dropped"), bAccepted);

	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->DestroyValue_InContainer(Frame);
		}
	}
	return true;
}

// A count under the cap but past the bytes left is refused by its count, before any element is made for it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcObjectArrayCountPastBytesDroppedTest,
	"CrowdySDK.RPC.ObjectArrayCountPastBytesDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcObjectArrayCountPastBytesDroppedTest::RunTest(const FString& Parameters)
{
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("ClassArray_Implementation"));
	TestNotNull(TEXT("ClassArray resolved"), Fn);
	if (!Fn)
	{
		return false;
	}

	TArray<uint8> Blob;
	{
		FMemoryWriter Writer(Blob, /*bIsPersistent=*/true);
		uint8 Version = CrowdyRpcParamBlobVersion;
		Writer << Version;
		int32 Count = 1000;
		Writer << Count;
	}

	AddExpectedMessagePlain(TEXT("element count 1000 is out of range"), ELogVerbosity::Warning,
		EAutomationExpectedMessageFlags::Contains, 1);
	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(Frame);
		}
	}

	TestFalse(TEXT("a count past the bytes left is dropped"), FCrowdyRPC::DeserializeParams(Fn, Blob, Frame));

	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->DestroyValue_InContainer(Frame);
		}
	}
	return true;
}

// A TSet parameter round-trips through the new bounded snapshot codec (which replaced the engine's
// delta format): members survive, a duplicate collapses, and an empty set round-trips empty. The map
// arm of this coverage is FCrowdyRpcContainerRoundTripTest, which now also exercises the map snapshot.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcSetRoundTripTest,
	"CrowdySDK.RPC.SetRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcSetRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	TestNotNull(TEXT("Target created"), Target);

	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("IntSet_Implementation"));
	TestNotNull(TEXT("IntSet resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);
	TestFalse(TEXT("set signature is not POD"), Info.bParamsPOD);

	const TSet<int32> Sent = { 5, 10, -15, 20 };
	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::IntSet_Implementation, Sent);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked once"), Target->CallCount, 1);
	TestEqual(TEXT("set size round-trips"), Target->GotSet.Num(), Sent.Num());
	bool bAllPresent = true;
	for (int32 Value : Sent)
	{
		bAllPresent = bAllPresent && Target->GotSet.Contains(Value);
	}
	TestTrue(TEXT("set members round-trip"), bAllPresent);

	// An empty set round-trips as empty, not stale.
	const TSet<int32> Empty;
	const FCrowdyRpcCall EmptyCall = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::IntSet_Implementation, Empty);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, EmptyCall);

	TestEqual(TEXT("invoked again"), Target->CallCount, 2);
	TestEqual(TEXT("set now empty"), Target->GotSet.Num(), 0);
	return true;
}

// A map whose VALUE is a struct exercises the map snapshot's value path directly: each pair serializes
// an FName key then an FVector value as consecutive structured-stream elements. The int-valued map is
// covered by ContainerRoundTrip; this pins the struct-value byte-symmetry through the snapshot codec.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcMapStructValueRoundTripTest,
	"CrowdySDK.RPC.MapStructValueRoundTrip", CrowdyRpcTestFlags)
bool FCrowdyRpcMapStructValueRoundTripTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	TestNotNull(TEXT("Target created"), Target);

	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("NameVecMap_Implementation"));
	TestNotNull(TEXT("NameVecMap resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	TMap<FName, FVector> Sent;
	Sent.Add(FName(TEXT("A")), FVector(1.0, 2.0, 3.0));
	Sent.Add(FName(TEXT("B")), FVector(-4.0, -5.0, -6.0));

	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::NameVecMap_Implementation, Sent);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked once"), Target->CallCount, 1);
	TestEqual(TEXT("map size round-trips"), Target->GotVecMap.Num(), Sent.Num());
	bool bAllMatch = Target->GotVecMap.Num() == Sent.Num();
	for (const TPair<FName, FVector>& Pair : Sent)
	{
		const FVector* Got = Target->GotVecMap.Find(Pair.Key);
		bAllMatch = bAllMatch && Got && Got->Equals(Pair.Value);
	}
	TestTrue(TEXT("map key+struct-value pairs round-trip"), bAllMatch);
	return true;
}

// A forged element count for a non-object array (TArray<int32>) must drop the whole call rather than
// drive a huge allocation. The decode bounds the count before allocating, so the count alone trips the
// guard with no element bytes present. Mirrors ObjectArrayBogusCountDropped.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcArrayBogusCountDroppedTest,
	"CrowdySDK.RPC.ArrayBogusCountDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcArrayBogusCountDroppedTest::RunTest(const FString& Parameters)
{
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("SingleIntArray_Implementation"));
	TestNotNull(TEXT("SingleIntArray resolved"), Fn);
	if (!Fn)
	{
		return false;
	}

	TArray<uint8> Blob;
	{
		FMemoryWriter Writer(Blob, /*bIsPersistent=*/true);
		uint8 Version = CrowdyRpcParamBlobVersion;
		Writer << Version;
		int32 BogusCount = MAX_int32;
		Writer << BogusCount;
	}

	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(Frame);
		}
	}

	// The drop emits a warning (expected here); warnings do not fail automation tests.
	TestFalse(TEXT("forged array count dropped"), FCrowdyRPC::DeserializeParams(Fn, Blob, Frame));

	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->DestroyValue_InContainer(Frame);
		}
	}
	return true;
}

// A forged element count for a TSet must drop the call. The snapshot decode bounds its leading count before
// allocating, so the count alone trips the guard.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcSetBogusCountDroppedTest,
	"CrowdySDK.RPC.SetBogusCountDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcSetBogusCountDroppedTest::RunTest(const FString& Parameters)
{
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("IntSet_Implementation"));
	TestNotNull(TEXT("IntSet resolved"), Fn);
	if (!Fn)
	{
		return false;
	}

	TArray<uint8> Blob;
	{
		FMemoryWriter Writer(Blob, /*bIsPersistent=*/true);
		uint8 Version = CrowdyRpcParamBlobVersion;
		Writer << Version;
		int32 BogusCount = MAX_int32;
		Writer << BogusCount;
	}

	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(Frame);
		}
	}

	TestFalse(TEXT("forged set count dropped"), FCrowdyRPC::DeserializeParams(Fn, Blob, Frame));

	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->DestroyValue_InContainer(Frame);
		}
	}
	return true;
}

// A forged pair count for a TMap must drop the call. The snapshot decode bounds its leading count before
// allocating, so the count alone trips the guard.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcMapBogusCountDroppedTest,
	"CrowdySDK.RPC.MapBogusCountDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcMapBogusCountDroppedTest::RunTest(const FString& Parameters)
{
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("NameIntMap_Implementation"));
	TestNotNull(TEXT("NameIntMap resolved"), Fn);
	if (!Fn)
	{
		return false;
	}

	TArray<uint8> Blob;
	{
		FMemoryWriter Writer(Blob, /*bIsPersistent=*/true);
		uint8 Version = CrowdyRpcParamBlobVersion;
		Writer << Version;
		int32 BogusCount = MAX_int32;
		Writer << BogusCount;
	}

	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(Frame);
		}
	}

	TestFalse(TEXT("forged map count dropped"), FCrowdyRPC::DeserializeParams(Fn, Blob, Frame));

	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->DestroyValue_InContainer(Frame);
		}
	}
	return true;
}

// A struct parameter that holds a container is carried, its element count bounded like a direct container's, and
// a forged count inside the struct drops the call.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcStructBuriedContainerCarriedTest,
	"CrowdySDK.RPC.StructBuriedContainerCarried", CrowdyRpcTestFlags)
bool FCrowdyRpcStructBuriedContainerCarriedTest::RunTest(const FString& Parameters)
{
	UClass* Class = UCrowdyRpcTestTarget::StaticClass();

	UFunction* Buried = Class->FindFunctionByName(TEXT("StructWithContainer_Implementation"));
	if (!TestNotNull(TEXT("StructWithContainer resolved"), Buried))
	{
		return false;
	}

	TestEqual(TEXT("a struct holding a container is a valid signature"),
		FCrowdyRPC::DescribeSignatureProblem(Buried), FString());

	UFunction* Holder = Class->FindFunctionByName(TEXT("ObjectHolder_Implementation"));
	TestTrue(TEXT("a struct holding an object reference is refused by name"), Holder
		&& FCrowdyRPC::DescribeSignatureProblem(Holder).Contains(TEXT("parameter 'In' cannot travel")));

	// A packaged build has no editor-only members, so the id an editor computes leaves them out.
	UFunction* EditorOnly = Class->FindFunctionByName(TEXT("EditorOnlyHolder_Implementation"));
	const FProperty* EditorOnlyParam = EditorOnly ? EditorOnly->FindPropertyByName(TEXT("In")) : nullptr;
	if (TestNotNull(TEXT("the editor-only holder parameter"), EditorOnlyParam))
	{
		const FString Spelling = FCrowdyRPC::CanonicalParamType(EditorOnlyParam);
		TestTrue(FString::Printf(TEXT("a struct's spelling keeps its members (%s)"), *Spelling), Spelling.Contains(TEXT("Count")));
		TestFalse(TEXT("and leaves out an editor-only one"), Spelling.Contains(TEXT("EditorNote")));
	}

	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Buried);
	FCrowdyRpcNestedContainer Sent;
	Sent.Values = { 4, -5, 6 };
	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Buried, Info,
		&UCrowdyRpcTestTarget::StructWithContainer_Implementation, Sent);
	FCrowdyRPC::ApplyCall(Target, Buried, Info, Call);
	TestEqual(TEXT("invoked exactly once"), Target->CallCount, 1);
	TestTrue(TEXT("the container inside the struct round-trips"), Target->GotInts == Sent.Values);

	// The struct travels as a byte length and its fields; a forged element count inside it is refused.
	TArray<uint8> Blob;
	{
		FMemoryWriter Writer(Blob, /*bIsPersistent=*/true);
		uint8 Version = CrowdyRpcParamBlobVersion;
		uint32 Length = 4;
		int32 BogusCount = MAX_int32;
		Writer << Version << Length << BogusCount;
	}

	const int32 FrameSize = FMath::Max<int32>(Buried->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Buried); It; ++It)
	{
		It->InitializeValue_InContainer(Frame);
	}

	TestFalse(TEXT("a forged count inside the struct drops the call"), FCrowdyRPC::DeserializeParams(Buried, Blob, Frame));

	for (TFieldIterator<FProperty> It(Buried); It; ++It)
	{
		It->DestroyValue_InContainer(Frame);
	}

	// A struct without a container (FVector/FRotator/FTransform) stays valid.
	if (UFunction* Structs = Class->FindFunctionByName(TEXT("Structs_Implementation")))
	{
		TestEqual(TEXT("plain structs stay valid"),
			FCrowdyRPC::DescribeSignatureProblem(Structs), FString());
	}

	// Direct containers of leaf types stay valid.
	if (UFunction* Containers = Class->FindFunctionByName(TEXT("Containers_Implementation")))
	{
		TestEqual(TEXT("direct containers stay valid"),
			FCrowdyRPC::DescribeSignatureProblem(Containers), FString());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcNoArgsTest,
	"CrowdySDK.RPC.NoArgs", CrowdyRpcTestFlags)
bool FCrowdyRpcNoArgsTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	TestNotNull(TEXT("Target created"), Target);

	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("NoArgs_Implementation"));
	TestNotNull(TEXT("NoArgs resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	const FCrowdyRpcCall Call = FCrowdyRPC::MarshalCall(Fn, Info,
		&UCrowdyRpcTestTarget::NoArgs_Implementation);
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Call);

	TestEqual(TEXT("invoked exactly once"), Target->CallCount, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcFunctionIdStabilityTest,
	"CrowdySDK.RPC.FunctionIdStability", CrowdyRpcTestFlags)
bool FCrowdyRpcFunctionIdStabilityTest::RunTest(const FString& Parameters)
{
	UClass* Class = UCrowdyRpcTestTarget::StaticClass();
	UFunction* Primitives = Class->FindFunctionByName(TEXT("Primitives_Implementation"));
	UFunction* Structs = Class->FindFunctionByName(TEXT("Structs_Implementation"));
	UFunction* NoArgs = Class->FindFunctionByName(TEXT("NoArgs_Implementation"));
	UFunction* Reordered = Class->FindFunctionByName(TEXT("Reordered_Implementation"));

	TestNotNull(TEXT("Primitives resolved"), Primitives);
	TestNotNull(TEXT("Structs resolved"), Structs);
	TestNotNull(TEXT("NoArgs resolved"), NoArgs);
	TestNotNull(TEXT("Reordered resolved"), Reordered);

	if (!Primitives || !Structs || !NoArgs || !Reordered)
	{
		return false;
	}

	// Deterministic: hashing the same stable signature yields the same id, which is
	// what guarantees stability across separate runs and machines.
	const int64 PrimitivesId = FCrowdyRPC::ComputeFunctionID(Primitives);
	TestEqual(TEXT("id is deterministic"), FCrowdyRPC::ComputeFunctionID(Primitives), PrimitivesId);

	// Distinct signatures must produce distinct ids.
	TestNotEqual(TEXT("differs from struct sig"), PrimitivesId, FCrowdyRPC::ComputeFunctionID(Structs));
	TestNotEqual(TEXT("differs from empty sig"), PrimitivesId, FCrowdyRPC::ComputeFunctionID(NoArgs));
	TestNotEqual(TEXT("differs from reordered sig"), PrimitivesId, FCrowdyRPC::ComputeFunctionID(Reordered));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcVersionMismatchDroppedTest,
	"CrowdySDK.RPC.VersionMismatchDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcVersionMismatchDroppedTest::RunTest(const FString& Parameters)
{
	UFunction* NoArgs = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("NoArgs_Implementation"));
	TestNotNull(TEXT("NoArgs resolved"), NoArgs);
	if (!NoArgs)
	{
		return false;
	}

	// A no-arg call serializes to just the version byte.
	uint8 SourceFrame = 0;
	TArray<uint8> Blob;
	FCrowdyRPC::SerializeParams(NoArgs, &SourceFrame, Blob);
	TestEqual(TEXT("blob is version byte only"), Blob.Num(), 1);
	// Version 2 was written by the engine's serializer; a peer on it must refuse this build's parameters.
	TestTrue(TEXT("the version is past the engine-serializer format"), Blob.Num() == 1 && Blob[0] == 3);

	uint8 DestFrame = 0;
	TestTrue(TEXT("matching version accepted"), FCrowdyRPC::DeserializeParams(NoArgs, Blob, &DestFrame));

	// A mismatched version is untrusted input and must be dropped, never dispatched.
	// The drop emits a warning (expected here); warnings do not fail automation tests.
	Blob[0] = 0xFF;
	TestFalse(TEXT("mismatched version dropped"), FCrowdyRPC::DeserializeParams(NoArgs, Blob, &DestFrame));
	return true;
}

// A channel call with bytes after it was not written by any sender, so it is dropped rather than half understood,
// whether or not the reader asks for the addressee.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcChannelTrailingBytesDroppedTest,
	"CrowdySDK.RPC.ChannelCallWithTrailingBytesDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcChannelTrailingBytesDroppedTest::RunTest(const FString& Parameters)
{
	FCrowdyRpcCall Call;
	Call.ClassID = 7;
	Call.FunctionID = 9;
	Call.ParamBlob = { CrowdyRpcParamBlobVersion, 1, 2, 3 };

	TArray<uint8> Payload;
	FCrowdyRPC::EncodeChannelRpc(Call, 0, Payload);
	FCrowdyRpcCall Decoded;
	uint8 Flags = 0;
	TestTrue(TEXT("a whole call decodes"), FCrowdyRPC::DecodeChannelRpc(Payload, Decoded, Flags));
	TestTrue(TEXT("with its parameters"), Decoded.ParamBlob == Call.ParamBlob);

	Payload.Add(0);
	TestFalse(TEXT("a byte after the call is dropped"), FCrowdyRPC::DecodeChannelRpc(Payload, Decoded, Flags));

	FCrowdyRPC::EncodeChannelRpc(Call, 0, Payload, FGuid(1, 2, 3, 4));
	TestTrue(TEXT("an addressed call decodes for a reader that does not ask"),
		FCrowdyRPC::DecodeChannelRpc(Payload, Decoded, Flags));
	Payload.Add(0);
	TestFalse(TEXT("and a byte after its addressee is dropped"), FCrowdyRPC::DecodeChannelRpc(Payload, Decoded, Flags));
	return true;
}

// A struct that travels as its fields spells them in its canonical type, so changing a member changes the id of
// every function that carries it, and a text is marked as travelling as its string.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcCanonicalTypeSpellsFieldsTest,
	"CrowdySDK.RPC.CanonicalTypeSpellsStructFields", CrowdyRpcTestFlags)
bool FCrowdyRpcCanonicalTypeSpellsFieldsTest::RunTest(const FString& Parameters)
{
	const auto FirstParamType = [](const UClass* Class, const TCHAR* FunctionName) -> FString
	{
		const UFunction* Fn = Class->FindFunctionByName(FunctionName);
		if (!Fn)
		{
			return FString();
		}
		TFieldIterator<FProperty> It(Fn);
		return It ? FCrowdyRPC::CanonicalParamType(*It) : FString();
	};
	const auto ParamType = [&FirstParamType](const TCHAR* FunctionName)
	{
		return FirstParamType(UCrowdyRpcTextTestTarget::StaticClass(), FunctionName);
	};

	const FString Branch = ParamType(TEXT("WithNestedStruct"));
	TestTrue(FString::Printf(TEXT("a plain struct spells its member (%s)"), *Branch), Branch.Contains(TEXT("Leaf:")));
	TestTrue(TEXT("and its member's member"), Branch.Contains(TEXT("Line:StrProperty")));

	TestEqual(TEXT("a text is marked as its string"), ParamType(TEXT("WithText")), FString(TEXT("TextProperty(Str)")));
	TestEqual(TEXT("a string is unchanged"), ParamType(TEXT("WithString")), FString(TEXT("StrProperty")));

	TestEqual(TEXT("an engine struct is spelled by its path alone"),
		FirstParamType(UCrowdyRpcTestTarget::StaticClass(), TEXT("Structs_Implementation")),
		TBaseStructure<FVector>::Get()->GetPathName());
	return true;
}

// A call cut where a parameter ends reads to the end of the bytes, so only the next parameter's own read can drop it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcTruncatedCallDroppedTest,
	"CrowdySDK.RPC.TruncatedCallDropped", CrowdyRpcTestFlags)
bool FCrowdyRpcTruncatedCallDroppedTest::RunTest(const FString& Parameters)
{
	UCrowdyRpcTestTarget* Target = NewObject<UCrowdyRpcTestTarget>();
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("Primitives_Implementation"));
	TestNotNull(TEXT("Primitives resolved"), Fn);
	if (!Fn)
	{
		return false;
	}
	const FCrowdyFnInfo Info = FCrowdyRPC::BuildFnInfo(Fn);

	const FCrowdyRpcCall Whole = FCrowdyRPC::MarshalCall(Fn, Info, &UCrowdyRpcTestTarget::Primitives_Implementation,
		true, 42, static_cast<int64>(9000000001), 1.25f, 3.5, FString(TEXT("hello")), FName(TEXT("MyTag")));
	FCrowdyRPC::ApplyCall(Target, Fn, Info, Whole);
	TestEqual(TEXT("the whole call is applied"), Target->CallCount, 1);

	int32 Applied = 0;
	for (int32 Cut = 1; Cut < Whole.ParamBlob.Num(); ++Cut)
	{
		FCrowdyRpcCall Part = Whole;
		Part.ParamBlob.SetNum(Cut);
		FCrowdyRPC::ApplyCall(Target, Fn, Info, Part);
		Applied += Target->CallCount - 1;
		Target->CallCount = 1;
	}
	TestEqual(TEXT("a call cut at any byte is dropped"), Applied, 0);
	return true;
}

// A parameter that cannot be written after another one was leaves no bytes, so no half-written call is sent.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyRpcUnwritableParamSendsNothingTest,
	"CrowdySDK.RPC.UnwritableParamSendsNothing", CrowdyRpcTestFlags)
bool FCrowdyRpcUnwritableParamSendsNothingTest::RunTest(const FString& Parameters)
{
	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("Instanced_Implementation"));
	if (!TestNotNull(TEXT("Instanced resolved"), Fn))
	{
		return false;
	}

	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->InitializeValue_InContainer(Frame);
		}
	}
	FIntProperty* Before = CastField<FIntProperty>(Fn->FindPropertyByName(TEXT("InBefore")));
	FStructProperty* Instance = CastField<FStructProperty>(Fn->FindPropertyByName(TEXT("In")));
	if (!TestNotNull(TEXT("the int parameter"), Before) || !TestNotNull(TEXT("the instanced parameter"), Instance))
	{
		return false;
	}
	Before->SetPropertyValue_InContainer(Frame, 7);
	*Instance->ContainerPtrToValuePtr<FInstancedStruct>(Frame) = FInstancedStruct::Make(FCrowdyRpcNestedContainer());

	AddExpectedErrorPlain(TEXT("is not a registered event type"), EAutomationExpectedErrorFlags::Contains, 1);
	AddExpectedErrorPlain(TEXT("could not be written"), EAutomationExpectedErrorFlags::Contains, 1);
	TArray<uint8> Blob;
	FCrowdyRPC::SerializeParams(Fn, Frame, Blob);
	TestEqual(TEXT("the call carries no bytes"), Blob.Num(), 0);

	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm))
		{
			It->DestroyValue_InContainer(Frame);
		}
	}
	return true;
}

// Compile-time safety cannot be asserted at runtime: enabling this block must fail to compile.
// Flip to 1 locally to confirm the static_asserts fire.
#if 0
void CrowdyRpcCompileFailDemo(UCrowdyRpcTestTarget* Target)
{
	// Wrong argument count.
	FCrowdyRPC::SendChecked(Target, TEXT("NoArgs_Implementation"),
		&UCrowdyRpcTestTarget::NoArgs_Implementation, 5);

	// Wrong argument type (FString is not convertible to int32).
	FCrowdyRPC::SendChecked(Target, TEXT("Reordered_Implementation"),
		&UCrowdyRpcTestTarget::Reordered_Implementation, FString(TEXT("x")), true);
}
#endif

#endif // WITH_DEV_AUTOMATION_TESTS
