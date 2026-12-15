#include "CrowdyAvatarStateTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Codec/CrowdyStructCodec.h"
#include "Codec/CrowdyStructCodecInternal.h"
#include "CrowdyAvatarAppStateRead.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryWriter.h"
#include "StructUtils/InstancedStruct.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Subsystem/CrowdyAvatars.h"
#include "UObject/CoreNative.h"
#include "UObject/Package.h"
#include "UObject/Script.h"
#include "UObject/Stack.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"
#include "Utils/CrowdyNameBudget.h"
#if WITH_EDITOR
#include "EdGraphSchema_K2.h"
#include "Kismet2/StructureEditorUtils.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"
#endif

// Avatar state bytes are written by other clients: each member travels by name and every read is bounded.
namespace CrowdyAvatarStateTest
{
	constexpr EAutomationTestFlags TestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	const TCHAR* const RefusedWarning = TEXT("Avatar state refused");
	const TCHAR* const NotReadWarning = TEXT("Avatar state not read");

	FProperty* Member(const TCHAR* Name)
	{
		return FCrowdyAvatarStateTestFrame::StaticStruct()->FindPropertyByName(Name);
	}

	/** Runs an avatar Custom Thunk as a compiled Blueprint calls it, each parameter read from Frame in the order given. */
	bool RunThunk(FNativeFuncPtr Thunk, const TCHAR* FunctionName, UObject* Context, FCrowdyAvatarStateTestFrame& Frame,
		std::initializer_list<const TCHAR*> Params, void* Result)
	{
		UFunction* Function = UCrowdyAvatars::StaticClass()->FindFunctionByName(FunctionName);
		if (!Function)
		{
			return false;
		}

		TArray<uint8> Script;
		for (const TCHAR* Param : Params)
		{
			Script.Add(EX_LocalVariable);
			const ScriptPointerType Pointer = reinterpret_cast<ScriptPointerType>(Member(Param));
			Script.Append(reinterpret_cast<const uint8*>(&Pointer), sizeof(Pointer));
		}
		Script.Add(EX_EndFunctionParms);

		FFrame Stack(Context, Function, &Frame);
		Stack.Code = Script.GetData();
		Thunk(Context, Stack, Result);
		return true;
	}

	/** Serialize Struct to Avatar State, with Name's member connected. */
	FString Serialize(FCrowdyAvatarStateTestFrame& Frame, const TCHAR* Name)
	{
		FString State;
		RunThunk(&UCrowdyAvatars::execSerializeToAvatarState, TEXT("SerializeToAvatarState"),
			GetMutableDefault<UCrowdyAvatars>(), Frame, {Name}, &State);
		return State;
	}

	/** Deserialize Avatar State to Struct, into Name's member. */
	bool Deserialize(FCrowdyAvatarStateTestFrame& Frame, const FString& State, const TCHAR* Name)
	{
		Frame.State = State;
		bool bRead = false;
		RunThunk(&UCrowdyAvatars::execDeserializeFromAvatarState, TEXT("DeserializeFromAvatarState"),
			GetMutableDefault<UCrowdyAvatars>(), Frame, {TEXT("State"), Name}, &bRead);
		return bRead;
	}

	/** What Get Avatar App State As does with a state it fetched, into Name's member. */
	bool WriteInto(FCrowdyAvatarStateTestFrame& Frame, const FString& State, const TCHAR* Name)
	{
		FProperty* Prop = Member(Name);
		return CrowdyAvatarAppState::WriteState(State, Prop, Prop->ContainerPtrToValuePtr<void>(&Frame));
	}

	/** Runs Set Avatar App State As with Name's member connected, on a game instance that has no API client host. */
	bool RunSetNode(FAutomationTestBase& Test, FCrowdyAvatarStateTestFrame& Frame, const TCHAR* Name)
	{
		const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage(), NAME_None, RF_Transient));
		const TStrongObjectPtr<UCrowdyAvatars> Avatars(NewObject<UCrowdyAvatars>(Instance.Get()));
		UWorld* World = UWorld::CreateWorld(EWorldType::Editor, /*bInformEngineOfWorld=*/false);
		if (!Test.TestNotNull(TEXT("a world for the latent action"), World))
		{
			return false;
		}

		Frame.WorldContextObject = World;
		Frame.LatentInfo = FLatentActionInfo(INDEX_NONE, 1, TEXT("Resume"), Avatars.Get());
		Frame.AvatarId = 42;
		Frame.bSuccess = true;

		const bool bRan = RunThunk(&UCrowdyAvatars::execSetAvatarAppStateAs, TEXT("SetAvatarAppStateAs"), Avatars.Get(), Frame,
			{ TEXT("WorldContextObject"), TEXT("LatentInfo"), TEXT("AvatarId"), Name, TEXT("bSuccess"), TEXT("OutError") },
			nullptr);
		World->GetLatentActionManager().ProcessLatentActions(Avatars.Get(), 0.f);

		Test.TestTrue(TEXT("the node ran"), bRan);
		Test.TestEqual(TEXT("and the node has finished"), World->GetLatentActionManager().GetNumActionsForObject(Avatars.Get()), 0);
		World->DestroyWorld(/*bInformEngineOfWorld=*/false);
		Frame.WorldContextObject = nullptr;
		return bRan;
	}

	TArray<uint8> StateBytes(const FString& State)
	{
		TArray<uint8> Bytes;
		FBase64::Decode(State, Bytes);
		return Bytes;
	}

	/** Where Needle's characters first appear in Bytes, or INDEX_NONE. */
	int32 FindAnsi(const TArray<uint8>& Bytes, const ANSICHAR* Needle)
	{
		const int32 Length = FCStringAnsi::Strlen(Needle);
		for (int32 At = 0; At + Length <= Bytes.Num(); ++At)
		{
			if (FMemory::Memcmp(Bytes.GetData() + At, Needle, Length) == 0)
			{
				return At;
			}
		}
		return INDEX_NONE;
	}

	void Key(FCrowdyExecWriter& Writer, const ANSICHAR* Text)
	{
		Writer.String(TConstArrayView<uint8>(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text)));
	}

	/** The stored format's header, a version byte, then whatever Write adds; a stranger's forged state as much as a real one. */
	TArray<uint8> StoredBytes(TFunctionRef<void(FCrowdyExecWriter&)> Write, uint8 Version = CrowdyStructCodec::Version)
	{
		TArray<uint8> Bytes = { 0xC1, 'C', 'K', Version };
		FCrowdyExecWriter Writer(Bytes);
		Write(Writer);
		return Bytes;
	}

	FString StoredState(TFunctionRef<void(FCrowdyExecWriter&)> Write, uint8 Version = CrowdyStructCodec::Version)
	{
		return FBase64::Encode(StoredBytes(Write, Version));
	}

	/** Name's member as the earlier binary format saved it: member by member, with no names. */
	FString EarlierState(FCrowdyAvatarStateTestFrame& Frame, const TCHAR* Name)
	{
		const FProperty* Prop = Member(Name);
		void* Data = Prop->ContainerPtrToValuePtr<void>(&Frame);
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes, true);
		Writer.SetWantBinaryPropertySerialization(true);
		if (const FStructProperty* StructProp = CastField<FStructProperty>(Prop))
		{
			StructProp->Struct->SerializeBin(Writer, Data);
		}
		else if (CastField<FStrProperty>(Prop))
		{
			Writer << *static_cast<FString*>(Data);
		}
		else
		{
			Writer.Serialize(Data, Prop->GetSize());
		}
		return FBase64::Encode(Bytes);
	}

	void TestPlainEqual(FAutomationTestBase& Test, const TCHAR* Path, const FCrowdyAvatarStateTestPlain& Actual,
		const FCrowdyAvatarStateTestPlain& Expected)
	{
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the vector"), Path), Actual.Home, Expected.Home);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the string"), Path), Actual.Title, Expected.Title);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the integer"), Path), Actual.Gold, Expected.Gold);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the float"), Path), Actual.Speed, Expected.Speed);
		Test.TestTrue(*FString::Printf(TEXT("%s keeps the boolean"), Path), Actual.bAlive == Expected.bAlive);
		Test.TestTrue(*FString::Printf(TEXT("%s keeps the enum"), Path), Actual.Rank == Expected.Rank);
	}

	FCrowdyAvatarStateTestFrame SavedFrame()
	{
		FCrowdyAvatarStateTestFrame Saved;
		Saved.Plain.Home = FVector(1.5, -2.0, 300.25);
		Saved.Plain.Title = TEXT("Rook's keep");
		Saved.Plain.Gold = 1234;
		Saved.Plain.Speed = 2.5f;
		Saved.Plain.bAlive = true;
		Saved.Plain.Rank = ECrowdyAvatarStateTestRank::Silver;
		Saved.Outer.Inner.InnerTally = 77;
		Saved.Outer.Inner.InnerNote = TEXT("north gate");
		Saved.Outer.Level = 4;
		Saved.Clock.When = FDateTime(2026, 12, 14, 9, 30, 15, 250);
		Saved.Clock.Span = FTimespan(2, 3, 4, 5);
		Saved.Stamp = FDateTime(2001, 2, 3, 4, 5, 6, 7);
		Saved.OutError.Code = ECrowdyAvatarErrorCode::ServerError;
		Saved.OutError.Message = TEXT("saved");
		Saved.AvatarId = 9000000000LL;
		return Saved;
	}

	/** Every member SavedFrame sets, read back through Read into a fresh frame. */
	void TestReadsSavedFrame(FAutomationTestBase& Test, const TCHAR* Path, TFunctionRef<FString(FCrowdyAvatarStateTestFrame&, const TCHAR*)> Save,
		TFunctionRef<bool(FCrowdyAvatarStateTestFrame&, const FString&, const TCHAR*)> Read)
	{
		FCrowdyAvatarStateTestFrame Saved = SavedFrame();
		FCrowdyAvatarStateTestFrame Out;
		for (const TCHAR* Name : {TEXT("Plain"), TEXT("Outer"), TEXT("Clock"), TEXT("Stamp"), TEXT("OutError"), TEXT("AvatarId")})
		{
			Test.TestTrue(*FString::Printf(TEXT("%s reads %s"), Path, Name), Read(Out, Save(Saved, Name), Name));
		}
		TestPlainEqual(Test, Path, Out.Plain, Saved.Plain);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the inner integer"), Path), Out.Outer.Inner.InnerTally, 77);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the inner string"), Path), Out.Outer.Inner.InnerNote, Saved.Outer.Inner.InnerNote);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the outer integer"), Path), Out.Outer.Level, 4);
		Test.TestTrue(*FString::Printf(TEXT("%s keeps the date"), Path), Out.Clock.When == Saved.Clock.When);
		Test.TestTrue(*FString::Printf(TEXT("%s keeps the time span"), Path), Out.Clock.Span == Saved.Clock.Span);
		Test.TestTrue(*FString::Printf(TEXT("%s keeps the bare date"), Path), Out.Stamp == Saved.Stamp);
		Test.TestTrue(*FString::Printf(TEXT("%s keeps the error code"), Path), Out.OutError.Code == Saved.OutError.Code);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the error message"), Path), Out.OutError.Message, Saved.OutError.Message);
		Test.TestEqual(*FString::Printf(TEXT("%s keeps the bare integer"), Path), Out.AvatarId, Saved.AvatarId);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRoundTripsTest,
	"CrowdySDK.CrowdyServices.AvatarStateRoundTrips", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRoundTripsTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	TestReadsSavedFrame(*this, TEXT("Deserialize"), Serialize, Deserialize);
	TestReadsSavedFrame(*this, TEXT("Get Avatar App State As"), Serialize, WriteInto);

	FCrowdyAvatarStateTestFrame Saved = SavedFrame();
	const TArray<uint8> Bytes = StateBytes(Serialize(Saved, TEXT("Outer")));
	TestTrue(TEXT("a state starts with the stored format's marker"), CrowdyStructCodec::HasMarker(Bytes));
	TestTrue(TEXT("and carries its members by name"), FindAnsi(Bytes, "InnerTally") != INDEX_NONE);
	return true;
}

// Containers, names and nested struct arrays were refused by the earlier format; by name they are bounded like the rest.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateCarriesContainersAndNamesTest,
	"CrowdySDK.CrowdyServices.AvatarStateCarriesContainersAndNames", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateCarriesContainersAndNamesTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	FCrowdyAvatarStateTestFrame Saved;
	Saved.Points.Points = {FVector(1.0, 2.0, 3.0), FVector(-4.0, 0.5, 6.0)};
	Saved.Named.Label = TEXT("Kept");
	Saved.Label = TEXT("Rook");
	Saved.Bag.Counts = {{TEXT("arrows"), 12}, {TEXT("bolts"), 3}};
	Saved.Bag.Ranks = {ECrowdyAvatarStateTestRank::Gold, ECrowdyAvatarStateTestRank::Bronze};
	FCrowdyAvatarStateTestInner& Note = Saved.Bag.Notes.AddDefaulted_GetRef();
	Note.InnerTally = 5;
	Note.InnerNote = TEXT("west wall");

	FCrowdyAvatarStateTestFrame Read;
	for (const TCHAR* Name : {TEXT("Points"), TEXT("Named"), TEXT("Label"), TEXT("Bag")})
	{
		TestTrue(*FString::Printf(TEXT("%s round-trips"), Name), Deserialize(Read, Serialize(Saved, Name), Name));
	}
	TestTrue(TEXT("the array keeps its vectors"), Read.Points.Points == Saved.Points.Points);
	TestEqual(TEXT("the nested name is kept"), Read.Named.Label, Saved.Named.Label);
	TestEqual(TEXT("the bare name is kept"), Read.Label, Saved.Label);
	TestTrue(TEXT("the map is kept"), Read.Bag.Counts.OrderIndependentCompareEqual(Saved.Bag.Counts));
	TestTrue(TEXT("the set is kept"), Read.Bag.Ranks.Num() == 2 && Read.Bag.Ranks.Includes(Saved.Bag.Ranks));
	TestTrue(TEXT("the array of structs is kept"), Read.Bag.Notes.Num() == 1 && Read.Bag.Notes[0].InnerTally == 5
		&& Read.Bag.Notes[0].InnerNote == Saved.Bag.Notes[0].InnerNote);
	return true;
}

// A game patch may reorder, rename, add or remove members: each member is matched by name, and only what changed loses its value.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateMatchesMembersByNameTest,
	"CrowdySDK.CrowdyServices.AvatarStateMatchesMembersByName", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateMatchesMembersByNameTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	const FString State = StoredState([](FCrowdyExecWriter& Writer)
	{
		Writer.MapHeader(5);
		Key(Writer, "Rank");
		Key(Writer, "Gold");
		Key(Writer, "Gold");
		Writer.Int(7);
		Key(Writer, "RenamedAway");
		Writer.ArrayHeader(2);
		Writer.Int(1);
		Writer.MapHeader(1);
		Key(Writer, "x");
		Writer.Int(3);
		Key(Writer, "Title");
		Key(Writer, "Moved");
		Key(Writer, "Speed");
		Writer.Float(1.5f);
	});

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Plain.Home = FVector(1.0, 2.0, 3.0);
	Frame.Plain.bAlive = true;
	TestTrue(TEXT("members in another order, with one the struct lacks, read"), Deserialize(Frame, State, TEXT("Plain")));
	TestTrue(TEXT("the enum reads by its entry name"), Frame.Plain.Rank == ECrowdyAvatarStateTestRank::Gold);
	TestEqual(TEXT("the integer reads"), Frame.Plain.Gold, 7);
	TestEqual(TEXT("the string reads"), Frame.Plain.Title, FString(TEXT("Moved")));
	TestEqual(TEXT("the float reads"), Frame.Plain.Speed, 1.5f);
	TestEqual(TEXT("a member the state lacks takes its default"), Frame.Plain.Home, FVector::ZeroVector);
	TestFalse(TEXT("and so does the boolean"), Frame.Plain.bAlive);

	CrowdyStructCodec::ResetUnknownEnumReportsForTest();
	AddExpectedMessagePlain(TEXT("is not a value of"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	const FString Unknown = StoredState([](FCrowdyExecWriter& Writer)
	{
		Writer.MapHeader(2);
		Key(Writer, "Rank");
		Key(Writer, "Qx7PlatinumRank");
		Key(Writer, "Gold");
		Writer.Int(9);
	});
	Frame.Plain.Rank = ECrowdyAvatarStateTestRank::Silver;
	TestTrue(TEXT("an enum name this build does not declare still reads"), Deserialize(Frame, Unknown, TEXT("Plain")));
	TestTrue(TEXT("and takes the enum's default"), Frame.Plain.Rank == ECrowdyAvatarStateTestRank::Bronze);
	TestEqual(TEXT("while the rest reads"), Frame.Plain.Gold, 9);
	TestTrue(TEXT("without adding the name to the name table"), FName(TEXT("Qx7PlatinumRank"), FNAME_Find).IsNone());
	return true;
}

#if WITH_EDITOR
// A Blueprint struct member is stored by its id, which a rename in the struct editor keeps.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateBlueprintMemberSurvivesRenameTest,
	"CrowdySDK.CrowdyServices.AvatarStateBlueprintMemberSurvivesRename", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateBlueprintMemberSurvivesRenameTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	TStrongObjectPtr<UUserDefinedStruct> Progress(FStructureEditorUtils::CreateUserDefinedStruct(GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UUserDefinedStruct::StaticClass(), TEXT("S_CrowdyAvatarRename")), RF_Transient));
	if (!TestNotNull(TEXT("the Blueprint struct is created"), Progress.Get()))
	{
		return false;
	}
	const FEdGraphPinType IntType(UEdGraphSchema_K2::PC_Int, NAME_None, nullptr, EPinContainerType::None, false, FEdGraphTerminalType());
	const FGuid GoldId = FStructureEditorUtils::GetVarDesc(Progress.Get())[0].VarGuid;
	FStructureEditorUtils::ChangeVariableType(Progress.Get(), GoldId, IntType);

	FInstancedStruct Saved;
	Saved.InitializeAs(Progress.Get());
	const FIntProperty* Gold = CastField<FIntProperty>(FStructureEditorUtils::GetPropertyByGuid(Progress.Get(), GoldId));
	if (!TestNotNull(TEXT("the struct holds an integer"), Gold))
	{
		return false;
	}
	Gold->SetPropertyValue_InContainer(Saved.GetMutableMemory(), 41);

	TArray<uint8> Bytes;
	FString Error;
	if (!TestTrue(TEXT("the Blueprint struct encodes"), CrowdyStructCodec::Encode(*Progress, Saved.GetMemory(), Bytes, Error)))
	{
		return false;
	}
	TestTrue(TEXT("its member is stored by id"), FindAnsi(Bytes, TCHAR_TO_ANSI(*GoldId.ToString(EGuidFormats::Digits))) != INDEX_NONE);
	// Released before the struct changes layout under it.
	Saved.Reset();

	FStructureEditorUtils::RenameVariable(Progress.Get(), GoldId, TEXT("Treasure"));
	FStructureEditorUtils::AddVariable(Progress.Get(), IntType);
	const FIntProperty* Renamed = CastField<FIntProperty>(FStructureEditorUtils::GetPropertyByGuid(Progress.Get(), GoldId));
	FInstancedStruct Read;
	Read.InitializeAs(Progress.Get());
	TestTrue(FString::Printf(TEXT("the state reads after a rename and an added member (%s)"), *Error),
		CrowdyStructCodec::Decode(*Progress, Bytes, Read.GetMutableMemory(), Error));
	TestTrue(TEXT("the renamed member keeps its value"), Renamed && Renamed->GetPropertyValue_InContainer(Read.GetMemory()) == 41);
	return true;
}
#endif

// State saved by earlier versions has no marker and is read once through the guarded binary reader it was written for.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateReadsEarlierFormatTest,
	"CrowdySDK.CrowdyServices.AvatarStateReadsEarlierFormat", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateReadsEarlierFormatTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	TestReadsSavedFrame(*this, TEXT("Deserialize"), EarlierState, Deserialize);
	TestReadsSavedFrame(*this, TEXT("Get Avatar App State As"), EarlierState, WriteInto);

	// The earlier format wrote an enum by its full name; one this build does not declare reads as the enum's MAX.
	FCrowdyAvatarStateTestFrame Saved = SavedFrame();
	TArray<uint8> Bytes = StateBytes(EarlierState(Saved, TEXT("Plain")));
	const int32 At = FindAnsi(Bytes, "Silver");
	if (!TestTrue(TEXT("the state carries the enum's name"), At != INDEX_NONE))
	{
		return false;
	}
	FMemory::Memcpy(Bytes.GetData() + At, "Qx7Zv9", 6);
	FCrowdyAvatarStateTestFrame Read;
	TestTrue(TEXT("an earlier state with an unknown enum name reads"), Deserialize(Read, FBase64::Encode(Bytes), TEXT("Plain")));
	TestEqual(TEXT("the enum reads as its MAX value"), static_cast<int64>(Read.Plain.Rank),
		StaticEnum<ECrowdyAvatarStateTestRank>()->GetMaxEnumValue());
	TestEqual(TEXT("and the rest reads"), Read.Plain.Gold, Saved.Plain.Gold);

	// Types the earlier format never held are not read from it: a forged count of 0x7FFFFFFF vectors allocates nothing.
	const FString ForgedCount = FBase64::Encode(TArray<uint8>({0xFF, 0xFF, 0xFF, 0x7F}));
	Read.Points.Points.Add(FVector::OneVector);
	TestFalse(TEXT("an array in the earlier format is refused"), Deserialize(Read, ForgedCount, TEXT("Points")));
	TestFalse(TEXT("by Get Avatar App State As too"), WriteInto(Read, ForgedCount, TEXT("Points")));
	TestEqual(TEXT("the output is left as it was"), Read.Points.Points.Num(), 1);

	// A well-formed array in that binary layout is still refused, since no earlier version wrote one.
	FCrowdyAvatarStateTestPoints One;
	One.Points.Add(FVector(1.0, 2.0, 3.0));
	TArray<uint8> ArrayBytes;
	FMemoryWriter Writer(ArrayBytes);
	Writer.SetWantBinaryPropertySerialization(true);
	FCrowdyAvatarStateTestPoints::StaticStruct()->SerializeBin(Writer, &One);
	TestFalse(TEXT("a well-formed array in the earlier format is refused"),
		Deserialize(Read, FBase64::Encode(ArrayBytes), TEXT("Points")));
	TestTrue(TEXT("and the output keeps its value"), Read.Points.Points.Num() == 1 && Read.Points.Points[0] == FVector::OneVector);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRefusesForgedStateTest,
	"CrowdySDK.CrowdyServices.AvatarStateRefusesForgedState", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRefusesForgedStateTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(NotReadWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 6);

	FCrowdyAvatarStateTestFrame Frame = SavedFrame();
	const FCrowdyAvatarStateTestPlain Kept = Frame.Plain;
	const FString WrongType = StoredState([](FCrowdyExecWriter& Writer)
	{
		Writer.MapHeader(1);
		Key(Writer, "Gold");
		Key(Writer, "lots");
	});
	TestFalse(TEXT("a member of the wrong type is refused"), Deserialize(Frame, WrongType, TEXT("Plain")));
	TestFalse(TEXT("by Get Avatar App State As too"), WriteInto(Frame, WrongType, TEXT("Plain")));
	TestPlainEqual(*this, TEXT("a refused state"), Frame.Plain, Kept);

	const FString Deep = StoredState([](FCrowdyExecWriter& Writer)
	{
		Writer.MapHeader(1);
		Key(Writer, "Unknown");
		for (int32 Level = 0; Level < 20; ++Level)
		{
			Writer.ArrayHeader(1);
		}
		Writer.ArrayHeader(0);
	});
	TestFalse(TEXT("nesting past the limit is refused, even in a member the struct lacks"), Deserialize(Frame, Deep, TEXT("Plain")));

	TArray<uint8> Trailing = StoredBytes([](FCrowdyExecWriter& Writer) { Writer.MapHeader(0); });
	Trailing.Add(0);
	TestFalse(TEXT("bytes after the value are refused"), Deserialize(Frame, FBase64::Encode(Trailing), TEXT("Plain")));

	const FString OtherVersion = StoredState([](FCrowdyExecWriter& Writer) { Writer.MapHeader(0); }, static_cast<uint8>(CrowdyStructCodec::Version + 1));
	TestFalse(TEXT("another version of the format is refused"), Deserialize(Frame, OtherVersion, TEXT("Plain")));

	// 65535 vectors claimed with no bytes behind them: refused before anything is allocated for them.
	const FString ForgedCount = StoredState([](FCrowdyExecWriter& Writer)
	{
		Writer.MapHeader(1);
		Key(Writer, "Points");
		Writer.ArrayHeader(MAX_uint16);
	});
	Frame.Points.Points.Add(FVector::OneVector);
	TestFalse(TEXT("a forged element count is refused"), Deserialize(Frame, ForgedCount, TEXT("Points")));
	TestEqual(TEXT("the output is left as it was"), Frame.Points.Points.Num(), 1);

	TestFalse(TEXT("a state longer than any stored one is refused before it is decoded"),
		Deserialize(Frame, FString::ChrN(100000, TEXT('A')), TEXT("Plain")));
	TestPlainEqual(*this, TEXT("every refused state"), Frame.Plain, Kept);
	return true;
}

// The limits a caller passes bound what a decode may allocate and which names it may add.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateDecodeIsBoundedTest,
	"CrowdySDK.CrowdyServices.AvatarStateDecodeIsBounded", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateDecodeIsBoundedTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	FCrowdyAvatarStateTestPoints Points;
	Points.Points.Init(FVector::OneVector, 10);
	TArray<uint8> Bytes;
	FString Error;
	if (!TestTrue(TEXT("ten vectors encode"), CrowdyStructCodec::Encode(*FCrowdyAvatarStateTestPoints::StaticStruct(), &Points, Bytes, Error)))
	{
		return false;
	}

	FCrowdyStructCodecLimits Tight;
	Tight.MaxDecodedBytes = 100;
	FCrowdyAvatarStateTestPoints Read;
	TestFalse(TEXT("they are refused when they would allocate more than the limit"),
		CrowdyStructCodec::Decode(*FCrowdyAvatarStateTestPoints::StaticStruct(), Bytes, &Read, Error, Tight));
	TestTrue(FString::Printf(TEXT("saying so (%s)"), *Error), Error.Contains(TEXT("bytes once decoded")));
	TestEqual(TEXT("and the output is untouched"), Read.Points.Num(), 0);

	Tight = FCrowdyStructCodecLimits();
	Tight.MaxElements = 5;
	TestFalse(TEXT("an array longer than the element limit is refused"),
		CrowdyStructCodec::Decode(*FCrowdyAvatarStateTestPoints::StaticStruct(), Bytes, &Read, Error, Tight));
	Tight = FCrowdyStructCodecLimits();
	Tight.MaxPayloadBytes = Bytes.Num() - 1;
	TestFalse(TEXT("a state over the payload limit is refused"),
		CrowdyStructCodec::Decode(*FCrowdyAvatarStateTestPoints::StaticStruct(), Bytes, &Read, Error, Tight));
	TestFalse(TEXT("and is not written either"),
		CrowdyStructCodec::Encode(*FCrowdyAvatarStateTestPoints::StaticStruct(), &Points, Bytes, Error, Tight));

	// A fresh name each run, read with the process's name budget spent.
	const FString Fresh = TEXT("N") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	FCrowdyAvatarStateTestFrame Frame;
	const FString State = StoredState([&Fresh](FCrowdyExecWriter& Writer)
	{
		Writer.MapHeader(1);
		Key(Writer, "Label");
		Key(Writer, TCHAR_TO_ANSI(*Fresh));
	});
	const int64 SpentBefore = CrowdyNameBudget::SpentForTest();
	CrowdyNameBudget::ResetForTest(CrowdyNameBudget::MaxNewNameChars);
	AddExpectedMessagePlain(TEXT("more new names than this client accepts"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	Frame.Named.Label = TEXT("Kept");
	TestTrue(TEXT("a state with a new name past the budget still reads"), Deserialize(Frame, State, TEXT("Named")));
	TestTrue(TEXT("the name reads as None"), Frame.Named.Label.IsNone());
	TestTrue(TEXT("and the name table did not gain it"), FName(*Fresh, FNAME_Find).IsNone());
	CrowdyNameBudget::ResetForTest(SpentBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRefusesTypesTest,
	"CrowdySDK.CrowdyServices.AvatarStateRefusesTypes", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRefusesTypesTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	const TCHAR* const Refused[] = { TEXT("Perked"), TEXT("Text"), TEXT("Object"), TEXT("Pair"), TEXT("PairHolder") };
	constexpr int32 Count = UE_ARRAY_COUNT(Refused);
	// Serialize and the no-state read refuse each type; both reads of a stored state report it.
	AddExpectedMessagePlain(RefusedWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, Count * 2);
	AddExpectedMessagePlain(NotReadWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, Count * 2);

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Perked.Perks = ECrowdyAvatarStateTestPerks::Strong;
	Frame.Text = FText::FromString(TEXT("Kept"));
	Frame.Pair[1] = 5;
	Frame.PairHolder.Pair[0] = 6;
	const FString Empty = StoredState([](FCrowdyExecWriter& Writer) { Writer.MapHeader(0); });
	for (const TCHAR* Name : Refused)
	{
		TestTrue(*FString::Printf(TEXT("%s serializes to nothing"), Name), Serialize(Frame, Name).IsEmpty());
		TestFalse(*FString::Printf(TEXT("Deserialize Avatar State to Struct refuses %s"), Name), Deserialize(Frame, Empty, Name));
		TestFalse(*FString::Printf(TEXT("Get Avatar App State As refuses %s"), Name), WriteInto(Frame, Empty, Name));
		TestFalse(*FString::Printf(TEXT("and refuses no state for %s"), Name), WriteInto(Frame, FString(), Name));
	}
	TestTrue(TEXT("the flags enum is left as it was"), Frame.Perked.Perks == ECrowdyAvatarStateTestPerks::Strong);
	TestEqual(TEXT("the text is left as it was"), Frame.Text.ToString(), FString(TEXT("Kept")));
	TestEqual(TEXT("the fixed-size array is left as it was"), Frame.Pair[1], 5);
	TestEqual(TEXT("the struct holding one is left as it was"), Frame.PairHolder.Pair[0], 6);
	return true;
}

// With no API client host this rig cannot count sends: it proves the node fails before looking the client up, the only way to one.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateSetRefusalSendsNothingTest,
	"CrowdySDK.CrowdyServices.AvatarStateSetRefusalSendsNothing", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateSetRefusalSendsNothingTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(RefusedWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Text = FText::FromString(TEXT("Forged"));
	if (!RunSetNode(*this, Frame, TEXT("Text")))
	{
		return false;
	}

	TestFalse(TEXT("the node fails"), Frame.bSuccess);
	TestTrue(TEXT("saying what avatar state may not hold"), Frame.OutError.Message.Contains(TEXT("no object references, text")));
	TestFalse(TEXT("before the API client is looked up"), Frame.OutError.Message.Contains(TEXT("client is unavailable")));
	return true;
}

// A struct with no members still goes out, so setting it replaces the saved state.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateSetSendsEmptyStateTest,
	"CrowdySDK.CrowdyServices.AvatarStateSetSendsEmptyState", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateSetSendsEmptyStateTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(TEXT("No API client host"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

	FCrowdyAvatarStateTestFrame Frame;
	if (!RunSetNode(*this, Frame, TEXT("Empty")))
	{
		return false;
	}

	TestFalse(TEXT("the node fails with no API client"), Frame.bSuccess);
	TestTrue(TEXT("only for want of the client"), Frame.OutError.Message.Contains(TEXT("client is unavailable")));
	TestFalse(TEXT("not for its type"), Frame.OutError.Message.Contains(TEXT("no object references")));
	return true;
}

#endif
