#include "CrowdyAvatarStateTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CrowdyAvatarAppStateRead.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryWriter.h"
#include "Subsystem/CrowdyAvatars.h"
#include "UObject/CoreNative.h"
#include "UObject/Package.h"
#include "UObject/Script.h"
#include "UObject/Stack.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

// Avatar state bytes are written by other clients, so only plain values are saved or read, in both directions.
namespace CrowdyAvatarStateTest
{
	constexpr EAutomationTestFlags TestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	const TCHAR* const RefusedWarning = TEXT("Avatar state refused");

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

	TArray<uint8> DecodeState(const FString& State)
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

	/** Exactly Prop's in-memory size, so a raw copy of the bytes would be accepted. */
	FString RawBytesState(const FProperty* Prop)
	{
		TArray<uint8> Bytes;
		Bytes.Init(0x41, Prop->GetSize());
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
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRefusesContainersTest,
	"CrowdySDK.CrowdyServices.AvatarStateRefusesContainers", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRefusesContainersTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(RefusedWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 3);

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Points.Points.Add(FVector(1.0, 2.0, 3.0));
	TestTrue(TEXT("a struct holding an array serializes to nothing"), Serialize(Frame, TEXT("Points")).IsEmpty());

	// A count of 0x7FFFFFFF vectors, which a read would allocate for before the first element arrived.
	const TArray<uint8> ForgedCount = { 0xFF, 0xFF, 0xFF, 0x7F };
	const FString Forged = FBase64::Encode(ForgedCount);
	TestFalse(TEXT("Get Avatar App State As refuses it"), WriteInto(Frame, Forged, TEXT("Points")));
	TestFalse(TEXT("Deserialize Avatar State to Struct refuses it"), Deserialize(Frame, Forged, TEXT("Points")));
	TestEqual(TEXT("the output is left as it was"), Frame.Points.Points.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRefusesNamesTest,
	"CrowdySDK.CrowdyServices.AvatarStateRefusesNames", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRefusesNamesTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(RefusedWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 3);

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Named.Label = TEXT("Kept");
	TestTrue(TEXT("a struct holding a name serializes to nothing"), Serialize(Frame, TEXT("Named")).IsEmpty());

	// Past the name length limit: creating this name would assert.
	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	FString LongName = FString::ChrN(2000, TEXT('A'));
	Writer << LongName;
	const FString Forged = FBase64::Encode(Bytes);

	TestFalse(TEXT("Get Avatar App State As refuses it"), WriteInto(Frame, Forged, TEXT("Named")));
	TestFalse(TEXT("Deserialize Avatar State to Struct refuses it"), Deserialize(Frame, Forged, TEXT("Named")));
	TestEqual(TEXT("the output is left as it was"), Frame.Named.Label, FName(TEXT("Kept")));

	// An enum value travels as its name, so the read looks it up among existing names and never adds one.
	Frame.Ranked.Rank = ECrowdyAvatarStateTestRank::Gold;
	TestFalse(TEXT("an enum name past the length limit is refused"), WriteInto(Frame, Forged, TEXT("Ranked")));
	TestTrue(TEXT("the enum is left as it was"), Frame.Ranked.Rank == ECrowdyAvatarStateTestRank::Gold);

	TArray<uint8> UnknownBytes;
	FMemoryWriter UnknownWriter(UnknownBytes);
	FString Unknown = TEXT("CrowdyAvatarStateTestRankNeverDeclared");
	UnknownWriter << Unknown;
	TestTrue(TEXT("an enum name nothing declared still reads"), WriteInto(Frame, FBase64::Encode(UnknownBytes), TEXT("Ranked")));
	TestTrue(TEXT("and is not added to the name table"), FName(*Unknown, FNAME_Find).IsNone());
	TestEqual(TEXT("the enum reads as its MAX value"), static_cast<int64>(Frame.Ranked.Rank),
		StaticEnum<ECrowdyAvatarStateTestRank>()->GetMaxEnumValue());
	return true;
}

// A game patch can rename or remove an enumerator that older saves still name: only that field loses its value.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateUnknownEnumNameReadsRestTest,
	"CrowdySDK.CrowdyServices.AvatarStateUnknownEnumNameReadsRest", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateUnknownEnumNameReadsRestTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	FCrowdyAvatarStateTestFrame Saved;
	Saved.Plain.Home = FVector(4.0, 5.0, 6.0);
	Saved.Plain.Title = TEXT("Old save");
	Saved.Plain.Gold = 88;
	Saved.Plain.Speed = 1.25f;
	Saved.Plain.bAlive = true;
	Saved.Plain.Rank = ECrowdyAvatarStateTestRank::Silver;

	TArray<uint8> Bytes = DecodeState(Serialize(Saved, TEXT("Plain")));
	const int32 At = FindAnsi(Bytes, "Silver");
	if (!TestTrue(TEXT("the state carries the enum's name"), At != INDEX_NONE))
	{
		return false;
	}

	// Same length, so the string's length prefix still holds.
	FMemory::Memcpy(Bytes.GetData() + At, "Qx7Zv9", 6);
	TestTrue(TEXT("the forged name is unknown to this process"),
		FName(TEXT("ECrowdyAvatarStateTestRank::Qx7Zv9"), FNAME_Find).IsNone());
	const FString Forged = FBase64::Encode(Bytes);

	FCrowdyAvatarStateTestPlain Expected = Saved.Plain;
	Expected.Rank = static_cast<ECrowdyAvatarStateTestRank>(StaticEnum<ECrowdyAvatarStateTestRank>()->GetMaxEnumValue());

	FCrowdyAvatarStateTestFrame Read;
	TestTrue(TEXT("Deserialize Avatar State to Struct reads the struct"), Deserialize(Read, Forged, TEXT("Plain")));
	TestPlainEqual(*this, TEXT("Deserialize"), Read.Plain, Expected);

	FCrowdyAvatarStateTestFrame Written;
	TestTrue(TEXT("Get Avatar App State As reads the struct"), WriteInto(Written, Forged, TEXT("Plain")));
	TestPlainEqual(*this, TEXT("Get Avatar App State As"), Written.Plain, Expected);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRefusesFlagsEnumTest,
	"CrowdySDK.CrowdyServices.AvatarStateRefusesFlagsEnum", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRefusesFlagsEnumTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(TEXT("Perks is ECrowdyAvatarStateTestPerks (a flags enum)"), ELogVerbosity::Warning,
		EAutomationExpectedMessageFlags::Contains, 3);

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Perked.Perks = static_cast<ECrowdyAvatarStateTestPerks>(3);
	TestTrue(TEXT("a flags enum serializes to nothing"), Serialize(Frame, TEXT("Perked")).IsEmpty());

	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	FString OneFlag = TEXT("ECrowdyAvatarStateTestPerks::Swift");
	Writer << OneFlag;
	const FString Forged = FBase64::Encode(Bytes);

	Frame.Perked.Perks = ECrowdyAvatarStateTestPerks::Strong;
	TestFalse(TEXT("Get Avatar App State As refuses it"), WriteInto(Frame, Forged, TEXT("Perked")));
	TestFalse(TEXT("Deserialize Avatar State to Struct refuses it"), Deserialize(Frame, Forged, TEXT("Perked")));
	TestTrue(TEXT("the output is left as it was"), Frame.Perked.Perks == ECrowdyAvatarStateTestPerks::Strong);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRefusesRawTypesTest,
	"CrowdySDK.CrowdyServices.AvatarStateRefusesRawTypes", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRefusesRawTypesTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(RefusedWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 12);

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Label = TEXT("Kept");

	// Read raw, these bytes would land in the value as a name index, a text pointer and an object pointer.
	const TCHAR* const RawMembers[] = { TEXT("Label"), TEXT("Text"), TEXT("Object") };
	for (const TCHAR* Name : RawMembers)
	{
		const FString Forged = RawBytesState(Member(Name));
		TestTrue(*FString::Printf(TEXT("%s serializes to nothing"), Name), Serialize(Frame, Name).IsEmpty());
		TestFalse(*FString::Printf(TEXT("Get Avatar App State As refuses %s"), Name), WriteInto(Frame, Forged, Name));
		TestFalse(*FString::Printf(TEXT("Deserialize Avatar State to Struct refuses %s"), Name), Deserialize(Frame, Forged, Name));
	}
	TestEqual(TEXT("the name is left as it was"), Frame.Label, FName(TEXT("Kept")));
	TestTrue(TEXT("the text is left as it was"), Frame.Text.IsEmpty());
	TestNull(TEXT("the object is left as it was"), Frame.Object.Get());

	// A well-formed state for a struct whose name sits one level down.
	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	FString InnerName = TEXT("Forged");
	int32 Level = 3;
	Writer << InnerName;
	Writer << Level;
	const FString Nested = FBase64::Encode(Bytes);

	TestTrue(TEXT("a nested name serializes to nothing"), Serialize(Frame, TEXT("Nested")).IsEmpty());
	TestFalse(TEXT("Get Avatar App State As refuses a nested name"), WriteInto(Frame, Nested, TEXT("Nested")));
	TestFalse(TEXT("Deserialize Avatar State to Struct refuses a nested name"), Deserialize(Frame, Nested, TEXT("Nested")));
	TestEqual(TEXT("the nested struct is left as it was"), Frame.Nested.Level, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateRefusesStaticArrayTest,
	"CrowdySDK.CrowdyServices.AvatarStateRefusesStaticArray", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateRefusesStaticArrayTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	AddExpectedMessagePlain(RefusedWarning, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 5);

	FProperty* Pair = Member(TEXT("Pair"));
	if (!TestTrue(TEXT("the fixed-size array has two elements"), Pair && Pair->ArrayDim == 2))
	{
		return false;
	}

	FCrowdyAvatarStateTestFrame Frame;
	Frame.Pair[1] = 5;
	const FString Forged = RawBytesState(Pair);
	TestTrue(TEXT("a fixed-size array serializes to nothing"), Serialize(Frame, TEXT("Pair")).IsEmpty());
	TestFalse(TEXT("Get Avatar App State As refuses it"), WriteInto(Frame, Forged, TEXT("Pair")));
	TestFalse(TEXT("Deserialize Avatar State to Struct refuses it"), Deserialize(Frame, Forged, TEXT("Pair")));
	TestEqual(TEXT("the output is left as it was"), Frame.Pair[1], 5);

	TestTrue(TEXT("a struct holding one serializes to nothing"), Serialize(Frame, TEXT("PairHolder")).IsEmpty());
	TestFalse(TEXT("Get Avatar App State As refuses a struct holding one"), WriteInto(Frame, Forged, TEXT("PairHolder")));
	TestEqual(TEXT("the struct is left as it was"), Frame.PairHolder.Pair[0], 0);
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
	Frame.Label = TEXT("Forged");
	if (!RunSetNode(*this, Frame, TEXT("Label")))
	{
		return false;
	}

	TestFalse(TEXT("the node fails"), Frame.bSuccess);
	TestTrue(TEXT("saying what avatar state may hold"),
		Frame.OutError.Message.Contains(TEXT("numbers, booleans, enums, strings and structs of those")));
	TestFalse(TEXT("before the API client is looked up"), Frame.OutError.Message.Contains(TEXT("client is unavailable")));
	return true;
}

// A supported type with nothing to save still goes out as an empty state, which clears the saved one.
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
	TestFalse(TEXT("not for its type"), Frame.OutError.Message.Contains(TEXT("numbers, booleans, enums")));
	return true;
}

// Every member of a struct inside the state is read by layout, so a nested user struct round-trips like a flat one.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateNestedStructRoundTripsTest,
	"CrowdySDK.CrowdyServices.AvatarStateNestedStructRoundTrips", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateNestedStructRoundTripsTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	FCrowdyAvatarStateTestFrame Saved;
	Saved.Outer.Inner.InnerTally = 77;
	Saved.Outer.Inner.InnerNote = TEXT("north gate");
	Saved.Outer.Level = 4;

	const FString State = Serialize(Saved, TEXT("Outer"));
	if (!TestFalse(TEXT("a struct holding a struct serializes"), State.IsEmpty()))
	{
		return false;
	}
	TestEqual(TEXT("its bytes carry no member names"), FindAnsi(DecodeState(State), "InnerTally"),
		static_cast<int32>(INDEX_NONE));

	FCrowdyAvatarStateTestFrame Read;
	TestTrue(TEXT("Deserialize Avatar State to Struct reads it"), Deserialize(Read, State, TEXT("Outer")));
	TestEqual(TEXT("Deserialize keeps the inner integer"), Read.Outer.Inner.InnerTally, 77);
	TestEqual(TEXT("Deserialize keeps the inner string"), Read.Outer.Inner.InnerNote, Saved.Outer.Inner.InnerNote);
	TestEqual(TEXT("Deserialize keeps the outer integer"), Read.Outer.Level, 4);

	FCrowdyAvatarStateTestFrame Written;
	TestTrue(TEXT("Get Avatar App State As reads it"), WriteInto(Written, State, TEXT("Outer")));
	TestEqual(TEXT("Get Avatar App State As keeps the inner integer"), Written.Outer.Inner.InnerTally, 77);
	TestEqual(TEXT("Get Avatar App State As keeps the inner string"), Written.Outer.Inner.InnerNote, Saved.Outer.Inner.InnerNote);
	TestEqual(TEXT("Get Avatar App State As keeps the outer integer"), Written.Outer.Level, 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStateDateTimeRoundTripsTest,
	"CrowdySDK.CrowdyServices.AvatarStateDateTimeRoundTrips", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStateDateTimeRoundTripsTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	FCrowdyAvatarStateTestFrame Saved;
	Saved.Clock.When = FDateTime(2026, 12, 14, 9, 30, 15, 250);
	Saved.Clock.Span = FTimespan(2, 3, 4, 5);
	Saved.Stamp = FDateTime(2001, 2, 3, 4, 5, 6, 7);

	const FString ClockState = Serialize(Saved, TEXT("Clock"));
	const FString StampState = Serialize(Saved, TEXT("Stamp"));
	TestFalse(TEXT("a struct of a date and a time span serializes"), ClockState.IsEmpty());
	TestFalse(TEXT("a bare date serializes"), StampState.IsEmpty());

	FCrowdyAvatarStateTestFrame Read;
	TestTrue(TEXT("Deserialize Avatar State to Struct reads the struct"), Deserialize(Read, ClockState, TEXT("Clock")));
	TestTrue(TEXT("and the bare date"), Deserialize(Read, StampState, TEXT("Stamp")));
	TestTrue(TEXT("Deserialize keeps the date"), Read.Clock.When == Saved.Clock.When);
	TestTrue(TEXT("Deserialize keeps the time span"), Read.Clock.Span == Saved.Clock.Span);
	TestTrue(TEXT("Deserialize keeps the bare date"), Read.Stamp == Saved.Stamp);

	FCrowdyAvatarStateTestFrame Written;
	TestTrue(TEXT("Get Avatar App State As reads the struct"), WriteInto(Written, ClockState, TEXT("Clock")));
	TestTrue(TEXT("and the bare date"), WriteInto(Written, StampState, TEXT("Stamp")));
	TestTrue(TEXT("Get Avatar App State As keeps the date"), Written.Clock.When == Saved.Clock.When);
	TestTrue(TEXT("Get Avatar App State As keeps the time span"), Written.Clock.Span == Saved.Clock.Span);
	TestTrue(TEXT("Get Avatar App State As keeps the bare date"), Written.Stamp == Saved.Stamp);
	return true;
}

// Guards the allow-list against refusing what it must keep: every plain kind survives both directions unchanged.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarStatePlainStructRoundTripsTest,
	"CrowdySDK.CrowdyServices.AvatarStatePlainStructRoundTrips", CrowdyAvatarStateTest::TestFlags)
bool FCrowdyAvatarStatePlainStructRoundTripsTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyAvatarStateTest;
	FCrowdyAvatarStateTestFrame Saved;
	Saved.Plain.Home = FVector(1.5, -2.0, 300.25);
	Saved.Plain.Title = TEXT("Rook's keep");
	Saved.Plain.Gold = 1234;
	Saved.Plain.Speed = 2.5f;
	Saved.Plain.bAlive = true;
	Saved.Plain.Rank = ECrowdyAvatarStateTestRank::Silver;
	Saved.OutError.Code = ECrowdyAvatarErrorCode::ServerError;
	Saved.OutError.Message = TEXT("saved");
	Saved.AvatarId = 9000000000LL;

	const FString PlainState = Serialize(Saved, TEXT("Plain"));
	const FString ErrorState = Serialize(Saved, TEXT("OutError"));
	const FString IdState = Serialize(Saved, TEXT("AvatarId"));
	TestFalse(TEXT("a plain struct serializes"), PlainState.IsEmpty());
	TestFalse(TEXT("a struct of an enum and a string serializes"), ErrorState.IsEmpty());
	TestFalse(TEXT("a bare integer serializes"), IdState.IsEmpty());

	FCrowdyAvatarStateTestFrame Read;
	TestTrue(TEXT("Deserialize Avatar State to Struct reads the plain struct"), Deserialize(Read, PlainState, TEXT("Plain")));
	TestTrue(TEXT("and the enum and string"), Deserialize(Read, ErrorState, TEXT("OutError")));
	TestTrue(TEXT("and the integer"), Deserialize(Read, IdState, TEXT("AvatarId")));
	TestPlainEqual(*this, TEXT("Deserialize"), Read.Plain, Saved.Plain);
	TestTrue(TEXT("Deserialize keeps the error code"), Read.OutError.Code == Saved.OutError.Code);
	TestEqual(TEXT("Deserialize keeps the error message"), Read.OutError.Message, Saved.OutError.Message);
	TestEqual(TEXT("Deserialize keeps the integer"), Read.AvatarId, Saved.AvatarId);

	FCrowdyAvatarStateTestFrame Written;
	TestTrue(TEXT("Get Avatar App State As reads the plain struct"), WriteInto(Written, PlainState, TEXT("Plain")));
	TestTrue(TEXT("and the integer"), WriteInto(Written, IdState, TEXT("AvatarId")));
	TestPlainEqual(*this, TEXT("Get Avatar App State As"), Written.Plain, Saved.Plain);
	TestEqual(TEXT("Get Avatar App State As keeps the integer"), Written.AvatarId, Saved.AvatarId);
	return true;
}

#endif
