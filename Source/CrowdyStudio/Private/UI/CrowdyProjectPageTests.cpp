// Fill out your copyright notice in the Description page of Project Settings.

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "CrowdyCppClient.h"
#include "Dom/JsonObject.h"
#include "Gql/CrowdyStudioQueries.h"
#include "Model/CrowdyStudioControllerTestAccess.h"
#include "Model/FCrowdyStudioController.h"
#include "UI/CrowdyAppListFilter.h"

namespace
{
	constexpr EAutomationTestFlags CrowdyProjectPageTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	TSharedPtr<FStudioApp> MakeApp(int64 AppId, int64 OrgId, const TCHAR* Name, const TCHAR* Slug, const TCHAR* Status)
	{
		TSharedPtr<FStudioApp> App = MakeShared<FStudioApp>();
		App->AppId = AppId;
		App->OrgId = OrgId;
		App->Name = Name;
		App->Slug = Slug;
		App->Status = Status;
		return App;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyProjectPageOrgFilterNarrowsAppsTest,
	"CrowdySDK.CrowdyStudio.ProjectPage.OrgFilterNarrowsApps", CrowdyProjectPageTestFlags)

bool FCrowdyProjectPageOrgFilterNarrowsAppsTest::RunTest(const FString& /*Parameters*/)
{
	// The bug this pins: the org selector changed a stored id and nothing else, so the list kept showing every
	// app the account could see. The rail now shows only the apps of the chosen org, and every org when none is
	// chosen.
	TArray<TSharedPtr<FStudioApp>> Apps;
	Apps.Add(MakeApp(1, 10, TEXT("Crowded Kingdoms"), TEXT("crowded-kingdoms"), TEXT("LIVE")));
	Apps.Add(MakeApp(2, 10, TEXT("Sandbox"), TEXT("sandbox"), TEXT("DRAFT")));
	Apps.Add(MakeApp(3, 20, TEXT("Other Studio Game"), TEXT("osg"), TEXT("LIVE")));
	Apps.Add(MakeApp(4, 20, TEXT("Retired"), TEXT("retired"), TEXT("ARCHIVED")));

	TArray<TSharedPtr<FStudioApp>> Visible;
	FCrowdyAppListFilter Filter;

	CrowdyFilterApps(Apps, Filter, Visible);
	TestEqual(TEXT("No org chosen shows every app"), Visible.Num(), 4);

	Filter.OrgId = 10;
	CrowdyFilterApps(Apps, Filter, Visible);
	TestEqual(TEXT("Org 10 shows its two apps"), Visible.Num(), 2);
	TestTrue(TEXT("Org 10's apps are the ones shown"), Visible.Num() == 2 && Visible[0]->AppId == 1 && Visible[1]->AppId == 2);

	Filter.OrgId = 20;
	Filter.Status = TEXT("LIVE");
	CrowdyFilterApps(Apps, Filter, Visible);
	TestEqual(TEXT("Status narrows within the org"), Visible.Num(), 1);
	TestTrue(TEXT("The live app of org 20 is the one shown"), Visible.Num() == 1 && Visible[0]->AppId == 3);

	Filter = FCrowdyAppListFilter();
	Filter.Search = TEXT("sand");
	CrowdyFilterApps(Apps, Filter, Visible);
	TestEqual(TEXT("Search matches the name case-insensitively"), Visible.Num(), 1);

	Filter.Search = TEXT("4");
	CrowdyFilterApps(Apps, Filter, Visible);
	TestEqual(TEXT("Search matches the id"), Visible.Num(), 1);
	TestTrue(TEXT("The id match is app 4"), Visible.Num() == 1 && Visible[0]->AppId == 4);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyProjectPageCreateAppSendsDatacenterTest,
	"CrowdySDK.CrowdyStudio.ProjectPage.CreateAppSendsDatacenter", CrowdyProjectPageTestFlags)

bool FCrowdyProjectPageCreateAppSendsDatacenterTest::RunTest(const FString& /*Parameters*/)
{
	// createApp refuses an input without a datacenter, which is the failure the old form hit. The variables
	// builder is the one place the input is shaped, so this is where a dropped field would show.
	const TSharedPtr<FJsonObject> Variables = CrowdyStudioGql::BuildCreateAppVariables(90820086220032LL, TEXT("Test"), TEXT("test"), TEXT("or"), TEXT(""));

	const TSharedPtr<FJsonObject>* Input = nullptr;
	if (!TestTrue(TEXT("The variables carry an input object"), Variables->TryGetObjectField(TEXT("input"), Input)))
	{
		return false;
	}

	FString Datacenter;
	TestTrue(TEXT("The input names a datacenter"), (*Input)->TryGetStringField(TEXT("datacenter"), Datacenter));
	TestEqual(TEXT("The datacenter is the chosen code"), Datacenter, FString(TEXT("or")));

	// appId and orgId are BigInt on the wire: a JSON number would lose precision above 2^53.
	FString OrgId;
	TestTrue(TEXT("orgId is emitted as a string"), (*Input)->TryGetStringField(TEXT("orgId"), OrgId));
	TestEqual(TEXT("orgId keeps every digit"), OrgId, FString(TEXT("90820086220032")));

	TestFalse(TEXT("An empty description is omitted rather than sent blank"), (*Input)->HasField(TEXT("description")));
	TestFalse(TEXT("Status is left to the server default"), (*Input)->HasField(TEXT("status")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyProjectPageSlugFromNameTest,
	"CrowdySDK.CrowdyStudio.ProjectPage.SlugFromName", CrowdyProjectPageTestFlags)

bool FCrowdyProjectPageSlugFromNameTest::RunTest(const FString& /*Parameters*/)
{
	TestEqual(TEXT("Lowercases and hyphenates"), CrowdyStudioGql::SlugFromName(TEXT("My Game")), FString(TEXT("my-game")));
	TestEqual(TEXT("Collapses runs of separators"), CrowdyStudioGql::SlugFromName(TEXT("Crowded  Kingdoms: Titan!")), FString(TEXT("crowded-kingdoms-titan")));
	TestEqual(TEXT("Never starts or ends with a hyphen"), CrowdyStudioGql::SlugFromName(TEXT("  -Test- ")), FString(TEXT("test")));
	TestEqual(TEXT("A valid slug is its own slug"), CrowdyStudioGql::SlugFromName(TEXT("ck-2")), FString(TEXT("ck-2")));
	TestEqual(TEXT("Nothing usable gives an empty slug"), CrowdyStudioGql::SlugFromName(TEXT("!!!")), FString());

	// The 128 cut must not leave a trailing hyphen, or the derived slug fails its own validation.
	FString Long;
	for (int32 I = 0; I < 65; ++I) { Long += TEXT("a "); }
	const FString Cut = CrowdyStudioGql::SlugFromName(Long);
	TestEqual(TEXT("The cut slug is 127 long (128 ended on a hyphen)"), Cut.Len(), 127);
	TestFalse(TEXT("The cut slug does not end in a hyphen"), Cut.EndsWith(TEXT("-")));
	TestEqual(TEXT("The cut slug is its own slug"), CrowdyStudioGql::SlugFromName(Cut), Cut);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyProjectPageParsesPlaceableDatacentersTest,
	"CrowdySDK.CrowdyStudio.ProjectPage.ParsesPlaceableDatacenters", CrowdyProjectPageTestFlags)

bool FCrowdyProjectPageParsesPlaceableDatacentersTest::RunTest(const FString& /*Parameters*/)
{
	const TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	const TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("placementEnforced"), true);
	TArray<TSharedPtr<FJsonValue>> Datacenters;
	auto AddDc = [&Datacenters](const TCHAR* Code, bool bPlaceable, const TCHAR* Serving)
	{
		const TSharedPtr<FJsonObject> Dc = MakeShared<FJsonObject>();
		Dc->SetStringField(TEXT("code"), Code);
		Dc->SetStringField(TEXT("gameApiUrl"), FString::Printf(TEXT("https://ck-%s.test.example.com"), Code));
		Dc->SetStringField(TEXT("gameApiWsUrl"), FString::Printf(TEXT("wss://ck-%s.test.example.com"), Code));
		Dc->SetBoolField(TEXT("placeable"), bPlaceable);
		Dc->SetNumberField(TEXT("appShardCount"), 4);
		Dc->SetStringField(TEXT("serving"), Serving);
		Datacenters.Add(MakeShared<FJsonValueObject>(Dc));
	};
	AddDc(TEXT("or"), true, TEXT("SERVING"));
	AddDc(TEXT("va"), false, TEXT("NOT_SERVING"));
	Root->SetArrayField(TEXT("datacenters"), Datacenters);
	Data->SetObjectField(TEXT("placeableDatacenters"), Root);

	TArray<FStudioDatacenter> Parsed;
	bool bEnforced = false;
	CrowdyStudioGql::ParsePlaceableDatacenters(CrowdyStudioGql::WrapDataEnvelope(Data), Parsed, bEnforced);

	TestTrue(TEXT("Placement enforcement is read"), bEnforced);
	if (!TestEqual(TEXT("Both datacenters are read"), Parsed.Num(), 2))
	{
		return false;
	}
	TestEqual(TEXT("The code is read"), Parsed[0].Code, FString(TEXT("or")));
	TestTrue(TEXT("Placeable is read"), Parsed[0].bPlaceable);
	// Three-valued on the wire (UNKNOWN is not an outage), so it is kept as sent rather than folded into a bool.
	TestEqual(TEXT("Serving is kept as sent"), Parsed[0].Serving, FString(TEXT("SERVING")));
	TestFalse(TEXT("A non-placeable datacenter stays non-placeable"), Parsed[1].bPlaceable);
	TestEqual(TEXT("NOT_SERVING is kept as sent"), Parsed[1].Serving, FString(TEXT("NOT_SERVING")));
	TestEqual(TEXT("The shard count is read"), Parsed[0].AppShardCount, 4);
	TestEqual(TEXT("The endpoint is read"), Parsed[0].GameApiUrl, FString(TEXT("https://ck-or.test.example.com")));
	TestEqual(TEXT("The WS endpoint is read"), Parsed[0].GameApiWsUrl, FString(TEXT("wss://ck-or.test.example.com")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyProjectPageParsesAppDiscoveryTest,
	"CrowdySDK.CrowdyStudio.ProjectPage.ParsesAppDiscovery", CrowdyProjectPageTestFlags)

bool FCrowdyProjectPageParsesAppDiscoveryTest::RunTest(const FString& /*Parameters*/)
{
	// appDiscovery answers a list keyed by appId; the entry for the asked app supplies the datacenter code and
	// the WS endpoint, and never the HTTP endpoint (that stays the app record's own routing).
	auto Entry = [](const TCHAR* AppId, const TCHAR* Code, const TCHAR* Ws)
	{
		const TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("appId"), AppId);
		Node->SetStringField(TEXT("datacenterCode"), Code);
		Node->SetStringField(TEXT("gameApiUrl"), TEXT("https://elsewhere.example.com"));
		Node->SetStringField(TEXT("gameApiWsUrl"), Ws);
		return MakeShared<FJsonValueObject>(Node);
	};
	TArray<TSharedPtr<FJsonValue>> Entries;
	Entries.Add(Entry(TEXT("11"), TEXT("va"), TEXT("wss://ck-va.test.example.com")));
	Entries.Add(Entry(TEXT("90820086220032"), TEXT("or"), TEXT("wss://ck-or.test.example.com")));
	const TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("appDiscovery"), Entries);

	FStudioApp App;
	App.AppId = 90820086220032LL;
	App.GameApiUrl = TEXT("https://ck-or.test.example.com");
	App.DatacenterCode = TEXT("stale");

	TestTrue(TEXT("The asked app's entry is found"), CrowdyStudioGql::ParseAppDiscovery(CrowdyStudioGql::WrapDataEnvelope(Data), App.AppId, App));
	TestEqual(TEXT("The datacenter code is the asked app's, not the first entry's"), App.DatacenterCode, FString(TEXT("or")));
	TestEqual(TEXT("The WS endpoint is read"), App.GameApiWsUrl, FString(TEXT("wss://ck-or.test.example.com")));
	TestEqual(TEXT("The HTTP endpoint is left to the app record"), App.GameApiUrl, FString(TEXT("https://ck-or.test.example.com")));

	FStudioApp Other;
	Other.AppId = 7;
	Other.DatacenterCode = TEXT("stale");
	TestFalse(TEXT("An app the reply does not name is reported missing"), CrowdyStudioGql::ParseAppDiscovery(CrowdyStudioGql::WrapDataEnvelope(Data), Other.AppId, Other));
	TestEqual(TEXT("A missing entry leaves the record untouched"), Other.DatacenterCode, FString(TEXT("stale")));

	// A null code (an un-placed app) clears the previous one rather than keeping it.
	const TSharedPtr<FJsonObject> Unplaced = MakeShared<FJsonObject>();
	Unplaced->SetStringField(TEXT("appId"), TEXT("7"));
	Unplaced->SetField(TEXT("datacenterCode"), MakeShared<FJsonValueNull>());
	TArray<TSharedPtr<FJsonValue>> UnplacedEntries;
	UnplacedEntries.Add(MakeShared<FJsonValueObject>(Unplaced));
	const TSharedPtr<FJsonObject> UnplacedData = MakeShared<FJsonObject>();
	UnplacedData->SetArrayField(TEXT("appDiscovery"), UnplacedEntries);
	TestTrue(TEXT("The un-placed app's entry is found"), CrowdyStudioGql::ParseAppDiscovery(CrowdyStudioGql::WrapDataEnvelope(UnplacedData), Other.AppId, Other));
	TestTrue(TEXT("A null code clears the stale one"), Other.DatacenterCode.IsEmpty());

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyStudioGqlUnlimitedCapTest,
	"CrowdySDK.CrowdyStudio.Gql.AnUnlimitedGroupCapClearsTheOldCap", CrowdyProjectPageTestFlags)

bool FCrowdyStudioGqlUnlimitedCapTest::RunTest(const FString& /*Parameters*/)
{
	const TSharedPtr<FJsonObject> Policy = MakeShared<FJsonObject>();
	Policy->SetStringField(TEXT("creationPolicy"), TEXT("admin"));
	Policy->SetStringField(TEXT("defaultMembershipPolicy"), TEXT("invite"));
	Policy->SetField(TEXT("maxMembers"), MakeShared<FJsonValueNull>());
	Policy->SetField(TEXT("maxGroupsPerUser"), MakeShared<FJsonValueNull>());
	const TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetObjectField(TEXT("setTeamPolicy"), Policy);

	FStudioGroupPolicy Cached;
	Cached.MaxMembers = 50;
	Cached.MaxGroupsPerUser = 3;
	TestTrue(TEXT("The policy is read"), CrowdyStudioGql::ParseGroupPolicy(CrowdyStudioGql::WrapDataEnvelope(Data), TEXT("setTeamPolicy"), Cached));
	TestEqual(TEXT("A null max members is unlimited, not the cap it had"), Cached.MaxMembers, 0);
	TestEqual(TEXT("So is a null max per user"), Cached.MaxGroupsPerUser, 0);
	TestEqual(TEXT("The policies are read"), Cached.DefaultMembershipPolicy, FString(TEXT("invite")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyStudioGqlApplicationApiKeysTest,
	"CrowdySDK.CrowdyStudio.Gql.ApplicationApiKeysWinOverGameApiKeys", CrowdyProjectPageTestFlags)

bool FCrowdyStudioGqlApplicationApiKeysTest::RunTest(const FString& /*Parameters*/)
{
	auto Datacenter = [](const TCHAR* Code, const TCHAR* NewUrl, const TCHAR* OldUrl)
	{
		const TSharedPtr<FJsonObject> Dc = MakeShared<FJsonObject>();
		Dc->SetStringField(TEXT("code"), Code);
		if (NewUrl)
		{
			Dc->SetStringField(TEXT("applicationApiUrl"), NewUrl);
			Dc->SetStringField(TEXT("applicationApiWsUrl"), FString(NewUrl).Replace(TEXT("https"), TEXT("wss")));
		}
		if (OldUrl)
		{
			Dc->SetStringField(TEXT("gameApiUrl"), OldUrl);
			Dc->SetStringField(TEXT("gameApiWsUrl"), FString(OldUrl).Replace(TEXT("https"), TEXT("wss")));
		}
		return MakeShared<FJsonValueObject>(Dc);
	};

	TArray<TSharedPtr<FJsonValue>> Datacenters;
	Datacenters.Add(Datacenter(TEXT("new"), TEXT("https://new.example.com"), nullptr));
	Datacenters.Add(Datacenter(TEXT("old"), nullptr, TEXT("https://old.example.com")));
	Datacenters.Add(Datacenter(TEXT("both"), TEXT("https://new.example.com"), TEXT("https://old.example.com")));
	const TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetArrayField(TEXT("datacenters"), Datacenters);
	const TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetObjectField(TEXT("placeableDatacenters"), Root);

	TArray<FStudioDatacenter> Parsed;
	bool bEnforced = false;
	CrowdyStudioGql::ParsePlaceableDatacenters(CrowdyStudioGql::WrapDataEnvelope(Data), Parsed, bEnforced);
	if (!TestEqual(TEXT("All three datacenters are read"), Parsed.Num(), 3))
	{
		return false;
	}
	TestEqual(TEXT("Only the new keys are read"), Parsed[0].GameApiUrl, FString(TEXT("https://new.example.com")));
	TestEqual(TEXT("Only the new WS key is read"), Parsed[0].GameApiWsUrl, FString(TEXT("wss://new.example.com")));
	TestEqual(TEXT("Only the old keys still read"), Parsed[1].GameApiUrl, FString(TEXT("https://old.example.com")));
	TestEqual(TEXT("Only the old WS key still reads"), Parsed[1].GameApiWsUrl, FString(TEXT("wss://old.example.com")));
	TestEqual(TEXT("With both, the new key wins"), Parsed[2].GameApiUrl, FString(TEXT("https://new.example.com")));
	TestEqual(TEXT("With both, the new WS key wins"), Parsed[2].GameApiWsUrl, FString(TEXT("wss://new.example.com")));

	const TSharedPtr<FJsonObject> Empty = MakeShared<FJsonObject>();
	Empty->SetStringField(TEXT("applicationApiUrl"), TEXT(""));
	Empty->SetStringField(TEXT("gameApiUrl"), TEXT("https://old.example.com"));
	FString Url;
	CrowdyStudioGql::ReadApplicationApiField(Empty, TEXT("applicationApiUrl"), TEXT("gameApiUrl"), Url);
	TestEqual(TEXT("An empty new key falls back to the old one"), Url, FString(TEXT("https://old.example.com")));
	return true;
}

namespace
{
	TSharedRef<FCrowdyStudioController> MakeProjectPageController(const TSharedPtr<FCrowdyCppClient>& Client)
	{
		const TSharedRef<FCrowdyStudioController> Controller = MakeShared<FCrowdyStudioController>();
		FCrowdyStudioControllerTestAccess::InstallApiClient(*Controller, Client.ToSharedRef(), TEXT("studio-session-bearer"), TEXT("studio-app-bearer"));
		return Controller;
	}

	void DrainProjectPageClient(const TSharedPtr<FCrowdyCppClient>& Client)
	{
		for (int32 Pass = 0; Pass < 6; ++Pass)
		{
			Client->Poll();
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyProjectPageComputeCeilingReadsTheOrganizationTest,
	"CrowdySDK.CrowdyStudio.ProjectPage.ComputeCeilingReadsTheOrganization", CrowdyProjectPageTestFlags)

bool FCrowdyProjectPageComputeCeilingReadsTheOrganizationTest::RunTest(const FString& /*Parameters*/)
{
	const TSharedPtr<FCrowdyCppClient> Client = FCrowdyCppClient::MakeForTest(
		TEXT("{\"data\":{\"orgComputeCeiling\":{\"orgId\":\"77\",\"maxInstances\":12,\"maxReservedMb\":4096,\"operatorSet\":true,\"funded\":true,"
			"\"defaultMaxInstances\":4,\"defaultMaxReservedMb\":1024,\"reason\":\"launch event\",\"updatedAt\":\"2026-11-20T10:00:00Z\"}}}"), 200);
	if (!TestTrue(TEXT("test client constructed"), Client.IsValid()))
	{
		return false;
	}
	const TSharedRef<FCrowdyStudioController> Controller = MakeProjectPageController(Client);
	int32 Changes = 0;
	Controller->OnComputeCeilingChanged.AddLambda([&Changes]() { ++Changes; });

	Controller->FetchComputeCeiling(77);
	TestTrue(TEXT("the card shows loading while the read is out"), Controller->IsFetchingComputeCeiling());
	DrainProjectPageClient(Client);

	TestFalse(TEXT("the read finished"), Controller->IsFetchingComputeCeiling());
	TestEqual(TEXT("the card repainted for the start and the answer"), Changes, 2);
	TestEqual(TEXT("the read is for the organization asked about"), Controller->GetComputeCeilingOrgId(), static_cast<int64>(77));
	TestTrue(TEXT("the ceiling is shown"), Controller->GetComputeCeiling().bOk);
	TestTrue(TEXT("with no note"), Controller->GetComputeCeilingNote().IsEmpty());
	TestEqual(TEXT("instances"), Controller->GetComputeCeiling().MaxInstances, static_cast<int64>(12));
	TestEqual(TEXT("reserved memory"), Controller->GetComputeCeiling().MaxReservedMb, static_cast<int64>(4096));
	TestTrue(TEXT("funded"), Controller->GetComputeCeiling().bFunded);
	TestEqual(TEXT("an operator's reason"), Controller->GetComputeCeiling().Reason, FString(TEXT("launch event")));

	FString Body;
	Client->GetLastTestRequestBody(Body);
	TestTrue(TEXT("the read asked for the ceiling"), Body.Contains(TEXT("orgComputeCeiling")));
	TestTrue(TEXT("of organization 77"), Body.Contains(TEXT("\"77\"")));

	Controller->ApplyComputeCeiling(88, FCrowdyCppComputeCeiling());
	TestTrue(TEXT("an answer for another organization is dropped"), Controller->GetComputeCeiling().bOk);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyProjectPageComputeCeilingRefusalReadsPlainlyTest,
	"CrowdySDK.CrowdyStudio.ProjectPage.ComputeCeilingRefusalReadsPlainly", CrowdyProjectPageTestFlags)

bool FCrowdyProjectPageComputeCeilingRefusalReadsPlainlyTest::RunTest(const FString& /*Parameters*/)
{
	const TSharedPtr<FCrowdyCppClient> Client = FCrowdyCppClient::MakeForTest(
		TEXT("{\"errors\":[{\"message\":\"missing permission view_compute_diagnostics\",\"extensions\":{\"code\":\"FORBIDDEN\"}}],\"data\":null}"), 200);
	if (!TestTrue(TEXT("test client constructed"), Client.IsValid()))
	{
		return false;
	}
	const TSharedRef<FCrowdyStudioController> Controller = MakeProjectPageController(Client);
	FString Status;
	Controller->OnStatusMessage.AddLambda([&Status](const FString& Message, bool) { Status = Message; });

	Controller->FetchComputeCeiling(77);
	DrainProjectPageClient(Client);

	TestFalse(TEXT("no ceiling is shown"), Controller->GetComputeCeiling().bOk);
	TestEqual(TEXT("the card says plainly why"), Controller->GetComputeCeilingNote(), FString(TEXT("Your role cannot see compute limits")));
	TestTrue(TEXT("the refusal raises no status error"), Status.IsEmpty());

	FCrowdyCppComputeCeiling Other;
	Other.ErrorMessage = TEXT("Server returned HTTP 500");
	TestEqual(TEXT("another failure keeps the server's words"), FCrowdyStudioController::DescribeComputeCeilingFailure(Other), FString(TEXT("Server returned HTTP 500")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
