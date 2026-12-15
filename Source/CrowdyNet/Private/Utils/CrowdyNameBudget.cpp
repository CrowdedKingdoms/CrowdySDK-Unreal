#include "Utils/CrowdyNameBudget.h"

#include "CrowdyNetLog.h"

#include <atomic>

namespace
{
	std::atomic<int64> GNewNameChars{0};
	std::atomic<bool> GWarnedNameBudget{false};
}

bool CrowdyNameBudget::Admit(FStringView Text)
{
	if (Text.IsEmpty())
	{
		return true;
	}
	if (Text.Len() > MaxNameChars)
	{
		return false;
	}

	const FName Found(Text, FNAME_Find);
	// "None" in any case is NAME_None, which stores nothing.
	bool bHeld = !Found.IsNone() || Text.Equals(TEXT("None"), ESearchCase::IgnoreCase);
#if WITH_CASE_PRESERVING_NAME
	// A case variant finds the held name, but making it stores the variant's spelling as well.
	bHeld = bHeld && Text.Equals(Found.ToString(), ESearchCase::CaseSensitive);
#endif
	if (bHeld)
	{
		return true;
	}
	if (GNewNameChars.fetch_add(Text.Len()) + Text.Len() <= MaxNewNameChars)
	{
		return true;
	}
	GNewNameChars.fetch_sub(Text.Len());

	UE_CLOG(!GWarnedNameBudget.exchange(true), LogCrowdyNet, Warning,
		TEXT("Received data held more new names than this client accepts, so from now on new names read as None."));
	return false;
}

bool CrowdyNameBudget::TryMake(FStringView Text, FName& OutName)
{
	if (!Admit(Text))
	{
		OutName = NAME_None;
		return false;
	}
	OutName = FName(Text);
	return true;
}

#if WITH_DEV_AUTOMATION_TESTS
void CrowdyNameBudget::ResetForTest(int64 SpentChars)
{
	GNewNameChars.store(SpentChars);
	GWarnedNameBudget.store(false);
}

int64 CrowdyNameBudget::SpentForTest()
{
	return GNewNameChars.load();
}
#endif
