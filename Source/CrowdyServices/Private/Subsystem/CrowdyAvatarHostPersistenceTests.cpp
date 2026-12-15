#if WITH_DEV_AUTOMATION_TESTS

#include "CrowdyAvatarAppStateRead.h"
#include "CrowdyCppClient.h"
#include "CrowdyServiceApiSupport.h"
#include "CrowdyServiceApiTestSupport.h"
#include "Dom/JsonObject.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryWriter.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"
#if WITH_EDITOR
#include "EdGraphSchema_K2.h"
#include "Kismet2/StructureEditorUtils.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"
#endif
#include "Queries/Data/Avatar/Types/FCrowdyAppAvatarState.h"
#include "Queries/Data/Avatar/Types/FCrowdyAvatar.h"
#include "Queries/Data/Avatar/Types/FCrowdyAvatarError.h"
#include "UObject/Package.h"

// Avatars no longer carry their own GraphQL text: they name an operation and let
// FCrowdyCppClient::RunOp resolve it against the vendored CrowdyCPP generated tables. This file pins what that swap
// made load-bearing: that every operation name still resolves, and that the answers are read the way the generated
// documents actually shape them.
namespace
{
	constexpr EAutomationTestFlags ServiceTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	using CrowdyServiceApiTest::MakeCanceledResult;
	using CrowdyServiceApiTest::MakeResult;
	using CrowdyServiceApiTest::OperationResolves;

	struct FRoutedOperation
	{
		ECrowdyCppApiDomain Domain;
		const TCHAR* OperationName;
	};

	// Every operation UCrowdyAvatars issues.
	const FRoutedOperation kRoutedOperations[] =
	{
		{ ECrowdyCppApiDomain::Avatars, TEXT("MyAvatars") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("AvatarById") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("UserAvatars") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("AvatarAppState") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("AvatarAppStates") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("CreateAvatar") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("UpdateAvatar") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("DeleteAvatar") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("UpdateAvatarState") },
		{ ECrowdyCppApiDomain::Avatars, TEXT("UpdateAvatarAppState") },
	};
}

// A vendored bump that renames or drops one of these must fail here rather than the first time a player presses the
// button. A canned 200 stands in for the server, so this is pure name resolution with no network.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarHostPersistenceOperationsResolveTest,
	"CrowdySDK.CrowdyServices.AvatarHostPersistenceOperationsResolve", ServiceTestFlags)
bool FCrowdyAvatarHostPersistenceOperationsResolveTest::RunTest(const FString& Parameters)
{
	for (const FRoutedOperation& Op : kRoutedOperations)
	{
		const TSharedPtr<FCrowdyCppClient> Client = FCrowdyCppClient::MakeForTest(TEXT("{\"data\":{}}"), 200);
		if (!TestTrue(FString::Printf(TEXT("test client constructs for %s"), Op.OperationName), Client.IsValid()))
		{
			continue;
		}

		FString Error;
		TestTrue(FString::Printf(TEXT("%s resolves to a document"), Op.OperationName),
			OperationResolves(Client, Op.Domain, Op.OperationName, Error));
	}
	return true;
}

// The proof the resolves-check above can fail, in each domain it covers.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarHostPersistenceUnknownOperationFailsTest,
	"CrowdySDK.CrowdyServices.AvatarHostPersistenceUnknownOperationFails", ServiceTestFlags)
bool FCrowdyAvatarHostPersistenceUnknownOperationFailsTest::RunTest(const FString& Parameters)
{
	const FRoutedOperation Bogus[] =
	{
		{ ECrowdyCppApiDomain::Avatars, TEXT("ThisAvatarOperationDoesNotExist") },
	};

	for (const FRoutedOperation& Op : Bogus)
	{
		const TSharedPtr<FCrowdyCppClient> Client = FCrowdyCppClient::MakeForTest(TEXT("{\"data\":{}}"), 200);
		if (!TestTrue(TEXT("test client constructs"), Client.IsValid()))
		{
			continue;
		}

		FString Error;
		TestFalse(FString::Printf(TEXT("%s does not resolve"), Op.OperationName),
			OperationResolves(Client, Op.Domain, Op.OperationName, Error));
		TestTrue(TEXT("the failure names the operation"), Error.Contains(Op.OperationName));
	}
	return true;
}

// The avatar answers are read straight out of the `data` object rather than through a response struct. A list keeps
// only the rows that parse, which is a deliberate change from the old parser: it added an unparsed row as a zeroed
// avatar, so a malformed row used to reach Blueprint as avatar id 0.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarResponseReadersTest,
	"CrowdySDK.CrowdyServices.AvatarResponseReaders", ServiceTestFlags)
bool FCrowdyAvatarResponseReadersTest::RunTest(const FString& Parameters)
{
	FCrowdyAvatarError Error;

	const FCrowdyCppJsonResult One = MakeResult(TEXT(
		R"({ "avatar": { "avatarId": "42", "userId": "7", "name": "Rook", "publicState": "AA==", "privateState": "BB==", "createdAt": "t" } })"));

	FCrowdyAvatar Avatar;
	if (TestTrue(TEXT("an avatar object reads"), CrowdyServiceApi::ReadObject(One, TEXT("avatar"), Avatar, Error)))
	{
		TestEqual(TEXT("the BigInt id is parsed from its string"), Avatar.AvatarId, static_cast<int64>(42));
		TestEqual(TEXT("the owning user is parsed"), Avatar.UserId, static_cast<int64>(7));
		TestEqual(TEXT("the name survives"), Avatar.Name, FString(TEXT("Rook")));
		TestEqual(TEXT("private state survives"), Avatar.PrivateState, FString(TEXT("BB==")));
	}

	// The field this operation answers with is not the field another operation answers with, so asking for the
	// wrong one must fail rather than quietly read an empty avatar.
	FCrowdyAvatar Wrong;
	TestFalse(TEXT("a different field is not this operation's answer"),
		CrowdyServiceApi::ReadObject(One, TEXT("createAvatar"), Wrong, Error));
	TestEqual(TEXT("an unreadable answer is a server error"), Error.Code, ECrowdyAvatarErrorCode::ServerError);

	const FCrowdyCppJsonResult List = MakeResult(TEXT(
		R"({ "myAvatars": [ { "avatarId": "1", "name": "A" }, { "name": "no id" }, { "avatarId": "3", "name": "C" } ] })"));

	TArray<FCrowdyAvatar> Avatars;
	if (TestTrue(TEXT("a list reads"), CrowdyServiceApi::ReadArray(List, TEXT("myAvatars"), Avatars, Error)))
	{
		TestEqual(TEXT("the row without an id is dropped rather than zeroed"), Avatars.Num(), 2);
		if (Avatars.Num() == 2)
		{
			TestEqual(TEXT("the good rows survive in order"), Avatars[0].AvatarId, static_cast<int64>(1));
			TestEqual(TEXT("the good rows survive in order"), Avatars[1].AvatarId, static_cast<int64>(3));
		}
	}

	TArray<FCrowdyAvatar> None;
	TestTrue(TEXT("an empty list is a successful read of nothing"),
		CrowdyServiceApi::ReadArray(MakeResult(TEXT(R"({ "myAvatars": [] })")), TEXT("myAvatars"), None, Error));

	const FCrowdyCppJsonResult AppState = MakeResult(TEXT(
		R"({ "avatarAppState": { "appId": "9", "avatarId": "42", "state": "QUJD", "createdAt": "c", "updatedAt": "u" } })"));

	FCrowdyAppAvatarState State;
	if (TestTrue(TEXT("an app state reads"), CrowdyServiceApi::ReadObject(AppState, TEXT("avatarAppState"), State, Error)))
	{
		TestEqual(TEXT("the app is parsed"), State.AppId, static_cast<int64>(9));
		TestEqual(TEXT("the raw state is handed back untouched"), State.RawState, FString(TEXT("QUJD")));
	}

	// A cancellation is not a server verdict, so it must not be classified by keyword-matching its wording.
	FCrowdyAvatar Unreached;
	TestFalse(TEXT("a cancelled call does not read"),
		CrowdyServiceApi::ReadObject(MakeCanceledResult(), TEXT("avatar"), Unreached, Error));
	TestEqual(TEXT("a cancellation is a network failure"), Error.Code, ECrowdyAvatarErrorCode::NetworkError);

	return true;
}

// The Application API answers avatarAppState null for an avatar with no row in this app, which Get Avatar App State and
// Get Avatar App State As must report as success with no state, while a refusal or an unreadable answer stays an error.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarAppStateNullIsNoStateTest,
	"CrowdySDK.CrowdyServices.AvatarAppStateNullIsNoState", ServiceTestFlags)
bool FCrowdyAvatarAppStateNullIsNoStateTest::RunTest(const FString& Parameters)
{
	constexpr int64 AppId = 9;
	constexpr int64 AvatarId = 42;

	FCrowdyAppAvatarState NoRow;
	FCrowdyAvatarError Error;
	if (TestTrue(TEXT("a null answer is a success"), CrowdyAvatarAppState::ReadAnswer(
		MakeResult(TEXT(R"({ "avatarAppState": null })")), AppId, AvatarId, NoRow, Error)))
	{
		TestTrue(TEXT("with no state"), NoRow.RawState.IsEmpty());
		TestEqual(TEXT("for the app asked about"), NoRow.AppId, AppId);
		TestEqual(TEXT("and the avatar asked about"), NoRow.AvatarId, AvatarId);
	}

	FCrowdyAppAvatarState Row;
	if (TestTrue(TEXT("a real row reads"), CrowdyAvatarAppState::ReadAnswer(MakeResult(TEXT(
		R"({ "avatarAppState": { "appId": "9", "avatarId": "42", "state": "QUJD", "createdAt": "c", "updatedAt": "u" } })")),
		AppId, AvatarId, Row, Error)))
	{
		TestEqual(TEXT("the row's state is handed back"), Row.RawState, FString(TEXT("QUJD")));
		TestEqual(TEXT("the row's update time survives"), Row.UpdatedAt, FString(TEXT("u")));
	}

	FCrowdyCppJsonResult Refused;
	Refused.ErrorMessage = TEXT("Forbidden: not your avatar");
	Refused.ErrorCode = TEXT("FORBIDDEN");
	FCrowdyAppAvatarState Unread;
	TestFalse(TEXT("a refusal is still an error"),
		CrowdyAvatarAppState::ReadAnswer(Refused, AppId, AvatarId, Unread, Error));
	TestFalse(TEXT("a refusal says why"), Error.Message.IsEmpty());

	TestFalse(TEXT("an answer without the field is unreadable"), CrowdyAvatarAppState::ReadAnswer(
		MakeResult(TEXT(R"({ "avatar": null })")), AppId, AvatarId, Unread, Error));
	TestEqual(TEXT("an unreadable answer is a server error"), Error.Code, ECrowdyAvatarErrorCode::ServerError);

	Error = FCrowdyAvatarError();
	TestFalse(TEXT("a row that does not parse is unreadable"), CrowdyAvatarAppState::ReadAnswer(
		MakeResult(TEXT(R"({ "avatarAppState": { "state": "QUJD" } })")), AppId, AvatarId, Unread, Error));
	TestEqual(TEXT("a row that does not parse is a server error"), Error.Code, ECrowdyAvatarErrorCode::ServerError);

	// Get Avatar App State As writes through WriteState; a string output stands in for the connected struct.
	FProperty* OutProp = FCrowdyAppAvatarState::StaticStruct()->FindPropertyByName(TEXT("RawState"));
	if (!TestNotNull(TEXT("a string output to write into"), OutProp))
	{
		return false;
	}

	FCrowdyAppAvatarState Output;
	Output.RawState = TEXT("left from an earlier run");
	void* OutData = OutProp->ContainerPtrToValuePtr<void>(&Output);
	TestTrue(TEXT("no state is a success"), CrowdyAvatarAppState::WriteState(FString(), OutProp, OutData));
	TestTrue(TEXT("no state resets the output to its default"), Output.RawState.IsEmpty());

	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	FString Saved = TEXT("saved");
	Writer << Saved;
	TestTrue(TEXT("a saved state decodes"), CrowdyAvatarAppState::WriteState(FBase64::Encode(Bytes), OutProp, OutData));
	TestEqual(TEXT("into the output"), Output.RawState, Saved);

	TestFalse(TEXT("a state that does not decode is a failure"),
		CrowdyAvatarAppState::WriteState(TEXT("%%% not base64"), OutProp, OutData));

	// A string of five characters that carries only one, and a saved string with a byte too many.
	const TArray<uint8> Short = { 5, 0, 0, 0, 'A' };
	TestFalse(TEXT("a blob that runs short is a failure"),
		CrowdyAvatarAppState::WriteState(FBase64::Encode(Short), OutProp, OutData));
	TArray<uint8> Long;
	FMemoryWriter LongWriter(Long);
	FString Other = TEXT("other");
	LongWriter << Other;
	Long.Add(0);
	TestFalse(TEXT("a blob longer than its type is a failure"),
		CrowdyAvatarAppState::WriteState(FBase64::Encode(Long), OutProp, OutData));
	TestEqual(TEXT("a failed read leaves the output as it was"), Output.RawState, Saved);

	// A length past the blob's own size: the archive refuses it with an error, though the read ends at the blob's end.
	AddExpectedErrorPlain(TEXT("String is too large"), EAutomationExpectedErrorFlags::Contains, 1);
	const TArray<uint8> Oversized = { 16, 0, 0, 0 };
	TestFalse(TEXT("a length the blob cannot hold is a failure"),
		CrowdyAvatarAppState::WriteState(FBase64::Encode(Oversized), OutProp, OutData));

	return true;
}

#if WITH_EDITOR
// A Blueprint struct keeps its defaults outside C++, so "no state" must apply them rather than zero the output.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarAppStateNoStateGivesBlueprintDefaultsTest,
	"CrowdySDK.CrowdyServices.AvatarAppStateNoStateGivesBlueprintDefaults", ServiceTestFlags)
bool FCrowdyAvatarAppStateNoStateGivesBlueprintDefaultsTest::RunTest(const FString& Parameters)
{
	TStrongObjectPtr<UUserDefinedStruct> Progress(FStructureEditorUtils::CreateUserDefinedStruct(GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UUserDefinedStruct::StaticClass(), TEXT("S_CrowdyAvatarTest")), RF_Transient));
	if (!TestNotNull(TEXT("the Blueprint struct is created"), Progress.Get()))
	{
		return false;
	}
	const FGuid Field = FStructureEditorUtils::GetVarDesc(Progress.Get())[0].VarGuid;
	FStructureEditorUtils::ChangeVariableType(Progress.Get(), Field,
		FEdGraphPinType(UEdGraphSchema_K2::PC_Int, NAME_None, nullptr, EPinContainerType::None, false, FEdGraphTerminalType()));
	FStructureEditorUtils::ChangeVariableDefaultValue(Progress.Get(), Field, TEXT("250"));

	// A latent node's output is a struct-typed slot; a host struct holding one stands in for the Blueprint frame.
	TStrongObjectPtr<UScriptStruct> Host(NewObject<UScriptStruct>(GetTransientPackage()));
	FStructProperty* Slot = new FStructProperty(Host.Get(), TEXT("Out"));
	Slot->Struct = Progress.Get();
	Host->AddCppProperty(Slot);
	Host->Bind();
	Host->StaticLink(true);

	const FIntProperty* Gold = CastField<FIntProperty>(Progress->ChildProperties);
	if (!TestNotNull(TEXT("the struct holds an integer"), Gold))
	{
		return false;
	}

	void* Frame = FMemory::Malloc(Host->GetStructureSize(), Host->GetMinAlignment());
	Host->InitializeStruct(Frame);
	void* Out = Slot->ContainerPtrToValuePtr<void>(Frame);
	TestEqual(TEXT("the slot starts at the struct's default"), Gold->GetPropertyValue_InContainer(Out), 250);

	Gold->SetPropertyValue_InContainer(Out, 7);
	TestTrue(TEXT("no state is a success"), CrowdyAvatarAppState::WriteState(FString(), Slot, Out));
	TestEqual(TEXT("no state gives the Blueprint struct's own default"), Gold->GetPropertyValue_InContainer(Out), 250);

	Host->DestroyStruct(Frame);
	FMemory::Free(Frame);
	return true;
}
#endif

// The generated documents take a single input wrapper where the hand-written queries passed flat scalars, and every
// id is a BigInt the API wants as a string. Getting either wrong is rejected by the server rather than by the
// compiler, so the composition both mistakes would break is pinned here.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyAvatarVariableShapeTest,
	"CrowdySDK.CrowdyServices.AvatarVariableShape", ServiceTestFlags)
bool FCrowdyAvatarVariableShapeTest::RunTest(const FString& Parameters)
{
	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("appId"), CrowdyServiceApi::BigInt(18750));
	Input->SetStringField(TEXT("avatarId"), CrowdyServiceApi::BigInt(42));
	Input->SetStringField(TEXT("state"), TEXT("QUJD"));

	const TSharedPtr<FJsonObject> Variables = CrowdyServiceApi::WrapInput(Input);

	const TSharedPtr<FJsonObject>* Wrapped = nullptr;
	if (!TestTrue(TEXT("the variables carry a single input object"),
		Variables->TryGetObjectField(TEXT("input"), Wrapped)))
	{
		return false;
	}

	FString AppId;
	TestTrue(TEXT("appId is inside the input"), (*Wrapped)->TryGetStringField(TEXT("appId"), AppId));
	TestEqual(TEXT("and is a BigInt string, never a number"), AppId, FString(TEXT("18750")));

	TestFalse(TEXT("nothing is left at the top level beside the input"),
		Variables->HasField(TEXT("appId")));

	// UpdateAvatar and UpdateAvatarState take the row id beside the input rather than inside it.
	TSharedPtr<FJsonObject> StateInput = MakeShared<FJsonObject>();
	StateInput->SetStringField(TEXT("publicState"), TEXT("AA=="));

	const TSharedPtr<FJsonObject> StateVariables = CrowdyServiceApi::WrapInput(StateInput);
	StateVariables->SetStringField(TEXT("id"), CrowdyServiceApi::BigInt(42));

	FString Id;
	TestTrue(TEXT("the row id sits beside the input"), StateVariables->TryGetStringField(TEXT("id"), Id));
	TestEqual(TEXT("and is a BigInt string"), Id, FString(TEXT("42")));

	const TSharedPtr<FJsonObject>* StateWrapped = nullptr;
	StateVariables->TryGetObjectField(TEXT("input"), StateWrapped);

	// A public-only update must not name privateState at all: naming it with an empty value would clear it.
	TestTrue(TEXT("a public-only update carries publicState"), (*StateWrapped)->HasField(TEXT("publicState")));
	TestFalse(TEXT("and leaves privateState unnamed"), (*StateWrapped)->HasField(TEXT("privateState")));

	return true;
}

#endif
