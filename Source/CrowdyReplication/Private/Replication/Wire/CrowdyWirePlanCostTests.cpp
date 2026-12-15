#include "Replication/RPC/CrowdyRpcTestTarget.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "CrowdyReplicationLog.h"
#include "HAL/PlatformTime.h"
#include "Replication/CrowdyBoundedMemoryReader.h"
#include "Replication/RPC/CrowdyRPC.h"
#include "Replication/RPC/FCrowdyRpcCall.h"
#include "Replication/State/FCrowdyStateDelta.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/StructuredArchive.h"
#include "Serialization/StructuredArchiveAdapters.h"
#include "UObject/UnrealType.h"
#include "Utils/CrowdyPodCopyPlan.h"

namespace CrowdyWirePlanCostTests
{
	constexpr EAutomationTestFlags TestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	constexpr int32 WarmUpIterations = 20000;
	constexpr int32 Iterations = 200000;

	template <typename BodyType>
	double TimeNanoseconds(BodyType&& Body, const int32 Count)
	{
		const double Start = FPlatformTime::Seconds();
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Body();
		}
		return (FPlatformTime::Seconds() - Start) * 1000000000.0 / static_cast<double>(Count);
	}

	// SerializeBin against the struct's wire plan, both ways, for one envelope value. Returns false when the two
	// did not write the same bytes, which would make the timing meaningless.
	bool MeasureEnvelope(FAutomationTestBase& Test, const TCHAR* What, const UScriptStruct* Struct, const void* Source,
		void* Sink)
	{
		TArray<uint8> Buffer;
		TArray<uint8> PlannedBytes;

		const auto ReflectiveWrite = [&]()
		{
			Buffer.Reset();
			FMemoryWriter Writer(Buffer, /*bIsPersistent=*/true);
			Struct->SerializeBin(Writer, const_cast<void*>(Source));
		};
		const auto PlannedWrite = [&]()
		{
			PlannedBytes.Reset();
			FMemoryWriter Writer(PlannedBytes, /*bIsPersistent=*/true);
			CrowdyWirePlan::Write(*CrowdyWirePlan::Find(Struct), Writer, Source);
		};
		const auto ReflectiveRead = [&]()
		{
			FMemoryReader Reader(Buffer, /*bIsPersistent=*/true);
			Struct->SerializeBin(Reader, Sink);
		};
		const auto PlannedRead = [&]()
		{
			FCrowdyWireReader Reader(Buffer);
			CrowdyWirePlan::Read(*CrowdyWirePlan::Find(Struct), Reader, Sink);
		};

		for (int32 Index = 0; Index < WarmUpIterations; ++Index)
		{
			ReflectiveWrite();
			PlannedWrite();
			ReflectiveRead();
			PlannedRead();
		}

		if (!Test.TestTrue(FString::Printf(TEXT("%s: the plan writes SerializeBin's bytes"), What), Buffer == PlannedBytes))
		{
			return false;
		}

		const double ReflectiveReadNs = TimeNanoseconds(ReflectiveRead, Iterations);
		const double PlannedReadNs = TimeNanoseconds(PlannedRead, Iterations);
		const double ReflectiveWriteNs = TimeNanoseconds(ReflectiveWrite, Iterations);
		const double PlannedWriteNs = TimeNanoseconds(PlannedWrite, Iterations);

		UE_LOG(LogCrowdyReplication, Display,
			TEXT("[WirePlan] %s %d bytes. write: SerializeBin %.1f ns, plan %.1f ns. read: SerializeBin %.1f ns, plan %.1f ns."),
			What, Buffer.Num(), ReflectiveWriteNs, PlannedWriteNs, ReflectiveReadNs, PlannedReadNs);
		Test.AddInfo(FString::Printf(TEXT("WirePlan %s write SerializeBin=%.1fns plan=%.1fns read SerializeBin=%.1fns plan=%.1fns"),
			What, ReflectiveWriteNs, PlannedWriteNs, ReflectiveReadNs, PlannedReadNs));
		return true;
	}
}

// The measurement for the two realtime envelopes. It asserts nothing about time: a machine under load would make
// an assertion here fail for a reason that has nothing to do with the code.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWirePlanEnvelopeCostTest,
	"CrowdySDK.Wire.PlanEnvelopeCost", CrowdyWirePlanCostTests::TestFlags)
bool FCrowdyWirePlanEnvelopeCostTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWirePlanCostTests;

	FCrowdyRpcCall Call;
	Call.ClassID = 0x1122334455667788LL;
	Call.EntityID = FGuid(1, 2, 3, 4);
	Call.SenderID = FGuid(5, 6, 7, 8);
	Call.FunctionID = -42;
	Call.ParamBlob.SetNumZeroed(24);
	FCrowdyRpcCall CallSink;
	MeasureEnvelope(*this, TEXT("FCrowdyRpcCall"), FCrowdyRpcCall::StaticStruct(), &Call, &CallSink);
	TestEqual(TEXT("the call read back"), CallSink.FunctionID, Call.FunctionID);

	FCrowdyStateDelta Delta;
	Delta.ClassID = 77;
	Delta.EntityID = FGuid(9, 10, 11, 12);
	Delta.SenderID = FGuid(13, 14, 15, 16);
	Delta.LayoutHash = 0x0102030405060708LL;
	Delta.Flags = 1;
	Delta.Blob.SetNumZeroed(40);
	FCrowdyStateDelta DeltaSink;
	MeasureEnvelope(*this, TEXT("FCrowdyStateDelta"), FCrowdyStateDelta::StaticStruct(), &Delta, &DeltaSink);
	TestEqual(TEXT("the delta read back"), DeltaSink.Blob.Num(), Delta.Blob.Num());
	return true;
}

// Parameter decode for a call carrying every leaf a typical event sends, against the per-parameter SerializeItem
// walk the decoder used before it went through the plan.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyWirePlanParamDecodeCostTest,
	"CrowdySDK.Wire.PlanParamDecodeCost", CrowdyWirePlanCostTests::TestFlags)
bool FCrowdyWirePlanParamDecodeCostTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyWirePlanCostTests;

	UFunction* Fn = UCrowdyRpcTestTarget::StaticClass()->FindFunctionByName(TEXT("Primitives_Implementation"));
	if (!TestNotNull(TEXT("Primitives resolved"), Fn))
	{
		return false;
	}

	const int32 FrameSize = FMath::Max<int32>(Fn->ParmsSize, 1);
	uint8* Frame = static_cast<uint8*>(FMemory_Alloca(FrameSize));
	FMemory::Memzero(Frame, FrameSize);
	for (TFieldIterator<FProperty> It(Fn); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		It->InitializeValue_InContainer(Frame);
	}

	for (TFieldIterator<FProperty> It(Fn); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		if (FStrProperty* StrProp = CastField<FStrProperty>(*It))
		{
			StrProp->SetPropertyValue_InContainer(Frame, TEXT("a short chat line"));
		}
		if (FNameProperty* NameProp = CastField<FNameProperty>(*It))
		{
			NameProp->SetPropertyValue_InContainer(Frame, FName(TEXT("WirePlanCostName")));
		}
	}

	TArray<uint8> Blob;
	FCrowdyRPC::SerializeParams(Fn, Frame, Blob);

	const auto Planned = [&]()
	{
		FCrowdyRPC::DeserializeParams(Fn, Blob, Frame);
	};

	const auto Reflective = [&]()
	{
		FCrowdyBoundedMemoryReader Reader(Blob, /*bIsPersistent=*/true);
		uint8 Version = 0;
		Reader << Version;
		for (TFieldIterator<FProperty> It(Fn); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			FStructuredArchiveFromArchive Adapter(Reader);
			It->SerializeItem(Adapter.GetSlot(), It->ContainerPtrToValuePtr<void>(Frame), nullptr);
		}
	};

	for (int32 Index = 0; Index < WarmUpIterations; ++Index)
	{
		Planned();
		Reflective();
	}

	TestTrue(TEXT("the blob decodes"), FCrowdyRPC::DeserializeParams(Fn, Blob, Frame));

	const double ReflectiveNs = TimeNanoseconds(Reflective, Iterations);
	const double PlannedNs = TimeNanoseconds(Planned, Iterations);

	UE_LOG(LogCrowdyReplication, Display,
		TEXT("[WirePlan] DeserializeParams %d bytes: per-parameter SerializeItem %.1f ns, plan %.1f ns."),
		Blob.Num(), ReflectiveNs, PlannedNs);
	AddInfo(FString::Printf(TEXT("WirePlan DeserializeParams SerializeItem=%.1fns plan=%.1fns"), ReflectiveNs, PlannedNs));

	for (TFieldIterator<FProperty> It(Fn); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		It->DestroyValue_InContainer(Frame);
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
