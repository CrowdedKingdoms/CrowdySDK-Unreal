#include "Subsystem/CrowdyCarriedStructTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_METADATA

#include "Misc/AutomationTest.h"

#include "Core/FCrowdyTypeID.h"
#include "Engine/GameInstance.h"
#include "Misc/ScopeExit.h"
#include "Serialization/MemoryWriter.h"
#include "Subsystem/CrowdyAutoRegistry.h"
#include "UObject/Package.h"
#include "Utils/CrowdyPodCopyPlan.h"
#include "Utils/CrowdySDKDeveloperSettings.h"
#include "Utils/UEventPayloadRegistry.h"

namespace
{
	constexpr EAutomationTestFlags CrowdyCarriedStructTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	// UCrowdyAutoRegistry is a game instance subsystem, so it needs a game instance as its outer.
	UCrowdyAutoRegistry* MakeCarriedRegistry()
	{
		UGameInstance* GameInstance = NewObject<UGameInstance>(GetTransientPackage());
		return NewObject<UCrowdyAutoRegistry>(GameInstance);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyCarriedStructRegistersAtStartupTest,
	"CrowdySDK.Replication.CarriedStructTypeRegistersAtStartup", CrowdyCarriedStructTestFlags)
bool FCrowdyCarriedStructRegistersAtStartupTest::RunTest(const FString& Parameters)
{
	UEventPayloadRegistry* Registry = UEventPayloadRegistry::Get();
	Registry->Reset();
	ON_SCOPE_EXIT { Registry->Reset(); };

	UCrowdySDKDeveloperSettings* Settings = GetMutableDefault<UCrowdySDKDeveloperSettings>();
	const TArray<TSoftObjectPtr<UScriptStruct>> SavedTypes = Settings->CarriedStructTypes;
	ON_SCOPE_EXIT { Settings->CarriedStructTypes = SavedTypes; };

	UScriptStruct* Carried = FCrowdyCarriedTestPayload::StaticStruct();
	Settings->CarriedStructTypes = { TSoftObjectPtr<UScriptStruct>(Carried) };

	FCrowdyTypeID TypeID = 0;
	TestFalse(TEXT("the listed type is not registered before the startup pass"), Registry->GetID(Carried, TypeID));

	MakeCarriedRegistry()->RegisterCarriedStructTypes();

	if (!TestTrue(TEXT("the listed type is registered after the startup pass"), Registry->GetID(Carried, TypeID)))
	{
		return false;
	}
	TestTrue(TEXT("its id resolves back to it"), Registry->Resolve(TypeID) == Carried);

	FCrowdyCarriedTestPayload Payload;
	Payload.Count = 7;
	Payload.Label = TEXT("carried");

	FCrowdyCarriedTestHolder Value;
	Value.Instance = FInstancedStruct::Make(Payload);
	Value.After = 3;

	const FCrowdyWirePlanRef Plan = CrowdyWirePlan::Find(FCrowdyCarriedTestHolder::StaticStruct());
	if (!TestTrue(FString::Printf(TEXT("the holder has a plan: %s"), Plan.Plan ? *Plan->Refusal : TEXT("none")),
		Plan.IsValid()))
	{
		return false;
	}

	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
	if (!TestTrue(TEXT("an instance of the listed type writes"), CrowdyWirePlan::Write(*Plan, Writer, &Value)))
	{
		return false;
	}

	FCrowdyCarriedTestHolder Read;
	FCrowdyWireReader Reader(Bytes);
	TestTrue(TEXT("its bytes read"), CrowdyWirePlan::Read(*Plan, Reader, &Read) == ECrowdyWireRead::Ok);
	TestEqual(TEXT("all of them"), Reader.Pos, Bytes.Num());
	if (!TestTrue(TEXT("as the listed type"), Read.Instance.GetScriptStruct() == Carried))
	{
		return false;
	}

	TestEqual(TEXT("with its count"), Read.Instance.Get<FCrowdyCarriedTestPayload>().Count, 7);
	TestEqual(TEXT("and its label"), Read.Instance.Get<FCrowdyCarriedTestPayload>().Label, FString(TEXT("carried")));
	TestEqual(TEXT("and what follows lines up"), Read.After, 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyCarriedStructRefusedIsSkippedTest,
	"CrowdySDK.Replication.CarriedStructTypeRefusedIsSkipped", CrowdyCarriedStructTestFlags)
bool FCrowdyCarriedStructRefusedIsSkippedTest::RunTest(const FString& Parameters)
{
	UEventPayloadRegistry* Registry = UEventPayloadRegistry::Get();
	Registry->Reset();
	ON_SCOPE_EXIT { Registry->Reset(); };

	UCrowdySDKDeveloperSettings* Settings = GetMutableDefault<UCrowdySDKDeveloperSettings>();
	const TArray<TSoftObjectPtr<UScriptStruct>> SavedTypes = Settings->CarriedStructTypes;
	ON_SCOPE_EXIT { Settings->CarriedStructTypes = SavedTypes; };

	UScriptStruct* Refused = FCrowdyCarriedTestRefused::StaticStruct();
	UScriptStruct* Carried = FCrowdyCarriedTestPayload::StaticStruct();
	Settings->CarriedStructTypes = { TSoftObjectPtr<UScriptStruct>(Refused), TSoftObjectPtr<UScriptStruct>(Carried) };

	AddExpectedMessagePlain(TEXT("CrowdyCarriedTestRefused' was skipped because the wire cannot carry it"),
		ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

	MakeCarriedRegistry()->RegisterCarriedStructTypes();

	FCrowdyTypeID TypeID = 0;
	TestFalse(TEXT("the refused type is not registered"), Registry->GetID(Refused, TypeID));
	TestTrue(TEXT("the entry after it still is"), Registry->GetID(Carried, TypeID));
	return true;
}

#endif
