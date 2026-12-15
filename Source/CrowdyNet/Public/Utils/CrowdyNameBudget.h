#pragma once

#include "CoreMinimal.h"

/**
 * The one guard between received text and the name table, which never shrinks: a name already held costs nothing, a
 * new one is counted against a process-wide budget of characters, and one too long for the table is refused.
 */
namespace CrowdyNameBudget
{
	/** The longest name decoding will make. The name table's own limit is fatal past NAME_SIZE - 1. */
	inline constexpr int32 MaxNameChars = NAME_SIZE - 1;

	/** Characters of new names all decoding together may add before new names read as None. */
	inline constexpr int64 MaxNewNameChars = 1024 * 1024;

	/** Counts a name the table does not hold yet against the budget; false, and nothing counted, once it is spent. */
	CROWDYNET_API bool Admit(FStringView Text);

	/** The name for this text, or false and None when it is too long or a new name would overspend the budget. */
	CROWDYNET_API bool TryMake(FStringView Text, FName& OutName);

#if WITH_DEV_AUTOMATION_TESTS
	CROWDYNET_API void ResetForTest(int64 SpentChars = 0);
	CROWDYNET_API int64 SpentForTest();
#endif
}
