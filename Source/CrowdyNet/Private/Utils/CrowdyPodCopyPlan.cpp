#include "Utils/CrowdyPodCopyPlan.h"

#include "CrowdyNetLog.h"
#include "Engine/UserDefinedEnum.h"
#include "GameplayTagContainer.h"
#include "GameplayTagsManager.h"
#include "Misc/ScopeRWLock.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "StructUtils/InstancedStruct.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/Class.h"
#include "UObject/EnumProperty.h"
#include "UObject/ObjectKey.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/TextProperty.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"
#include "Utils/CrowdyNameBudget.h"
#include "Utils/UEventPayloadRegistry.h"

#include <atomic>

namespace
{
	// A struct instance is filled in place and handed to the struct's own serializer, so the scratch has
	// to satisfy the alignment any member could ask for.
	using FCrowdyPlanScratch = TArray<uint8, TAlignedHeapAllocator<16>>;

	// Flags that make an archive skip a value, or serialize it on one side and not the other. A plan that
	// copied one would move bytes the property walk never touched.
	constexpr uint64 CrowdyPlanSkipFlags =
		CPF_Transient | CPF_DuplicateTransient | CPF_NonPIEDuplicateTransient | CPF_NonTransactional
		| CPF_Deprecated | CPF_DevelopmentAssets | CPF_SkipSerialization | CPF_EditorOnly;

	constexpr int32 CrowdyPlanProbeAttempts = 3;

	uint8 ProbeByte(const int32 Attempt, const int32 Index)
	{
		// The third term keeps the pattern from repeating every 256 bytes, so a swap of two far-apart
		// bytes cannot pass a comparison that a short struct would have caught.
		return static_cast<uint8>(0x11 * (Attempt + 1) + Index * 7 + (Index >> 8) * 3);
	}

	struct FCrowdyLeaf
	{
		int32 Offset = 0;
		int32 Size = 0;
	};

	bool CollectNumericLeaves(const UStruct* Struct, int32 BaseOffset, int32 Depth, TArray<FCrowdyLeaf>& OutLeaves,
		FString& OutReason);

	bool CollectPropertyLeaves(const UStruct* Owner, const FProperty* Prop, const int32 Offset, const int32 Depth,
		TArray<FCrowdyLeaf>& OutLeaves, FString& OutReason)
	{
		if (Prop->IsA<FNumericProperty>())
		{
			OutLeaves.Add({ Offset, Prop->GetElementSize() });
			return true;
		}

		const FStructProperty* StructProp = CastField<FStructProperty>(Prop);
		if (!StructProp || !StructProp->Struct)
		{
			OutReason = FString::Printf(
				TEXT("'%s' holds '%s', a %s, which a struct's own serializer cannot be proven to copy"),
				*Owner->GetName(), *Prop->GetName(), *Prop->GetClass()->GetName());
			return false;
		}

		return CollectNumericLeaves(StructProp->Struct, Offset, Depth + 1, OutLeaves, OutReason);
	}

	// Every leaf, in PropertyLink order, must be a number: the probe writes a pattern into each one before
	// calling the struct's serializer, and a pattern in a pointer or a length would be followed.
	bool CollectNumericLeaves(const UStruct* Struct, const int32 BaseOffset, const int32 Depth,
		TArray<FCrowdyLeaf>& OutLeaves, FString& OutReason)
	{
		if (Depth > CrowdyWirePlan::MaxDepth)
		{
			OutReason = FString::Printf(TEXT("'%s' nests deeper than %d"), *Struct->GetName(), CrowdyWirePlan::MaxDepth);
			return false;
		}

		for (const FProperty* Prop = Struct->PropertyLink; Prop != nullptr; Prop = Prop->PropertyLinkNext)
		{
			for (int32 Index = 0; Index < Prop->ArrayDim; ++Index)
			{
				const int32 Offset = BaseOffset + Prop->GetOffset_ForInternal() + Index * Prop->GetElementSize();
				if (!CollectPropertyLeaves(Struct, Prop, Offset, Depth, OutLeaves, OutReason))
				{
					return false;
				}
			}
		}

		return true;
	}

	bool LeavesTileWholeStruct(const TArray<FCrowdyLeaf>& Leaves, const int32 StructureSize)
	{
		int32 Next = 0;

		for (const FCrowdyLeaf& Leaf : Leaves)
		{
			if (Leaf.Offset != Next)
			{
				return false;
			}

			Next += Leaf.Size;
		}

		return Next == StructureSize;
	}

	void FillLeaves(uint8* Instance, const TArray<FCrowdyLeaf>& Leaves, const int32 Attempt, TArray<uint8>& OutExpected)
	{
		OutExpected.Reset();
		int32 Index = 0;

		for (const FCrowdyLeaf& Leaf : Leaves)
		{
			for (int32 Byte = 0; Byte < Leaf.Size; ++Byte)
			{
				Instance[Leaf.Offset + Byte] = ProbeByte(Attempt, Index++);
			}

			OutExpected.Append(Instance + Leaf.Offset, Leaf.Size);
		}
	}

	void CopyLeaves(uint8* Instance, const TArray<FCrowdyLeaf>& Leaves, const uint8* Wire)
	{
		for (const FCrowdyLeaf& Leaf : Leaves)
		{
			FMemory::Memcpy(Instance + Leaf.Offset, Wire, Leaf.Size);
			Wire += Leaf.Size;
		}
	}

	// Reads Written through the struct's serializer and through a leaf copy, each into a freshly constructed
	// instance, and reports whether the two land the same memory.
	bool ReadBackMatchesCopy(UScriptStruct* Struct, const TArray<uint8>& Written, const TArray<FCrowdyLeaf>& Leaves,
		bool& bOutMatches, FString& OutReason)
	{
		const int32 Size = Struct->GetStructureSize();

		FCrowdyPlanScratch FromSerializer;
		FromSerializer.SetNumZeroed(Size);
		Struct->InitializeStruct(FromSerializer.GetData());

		FCrowdyPlanScratch FromCopy;
		FromCopy.SetNumZeroed(Size);
		Struct->InitializeStruct(FromCopy.GetData());

		bool bRead = false;
		{
			FMemoryReader Reader(Written, /*bIsPersistent=*/true);
			Struct->SerializeItem(Reader, FromSerializer.GetData(), nullptr);
			bRead = !Reader.IsError() && Reader.Tell() == Written.Num();
		}

		CopyLeaves(FromCopy.GetData(), Leaves, Written.GetData());
		bOutMatches = FMemory::Memcmp(FromSerializer.GetData(), FromCopy.GetData(), Size) == 0;

		Struct->DestroyStruct(FromSerializer.GetData());
		Struct->DestroyStruct(FromCopy.GetData());

		if (!bRead)
		{
			OutReason = FString::Printf(TEXT("'%s' reads back a different number of bytes than it wrote"), *Struct->GetName());
		}

		return bRead;
	}

	// Fills a constructed instance's numeric leaves with a pattern and requires the struct's own serializer
	// to write exactly those leaves, in order, and to read them back as a plain copy would. Only bytes made
	// here ever reach that serializer; a struct that passes is then carried as its leaves, never through it.
	bool ProbeNativeSerializer(UScriptStruct* Struct, TArray<FCrowdyLeaf>& OutLeaves, FString& OutReason)
	{
		OutLeaves.Reset();

		if (!CollectNumericLeaves(Struct, 0, 0, OutLeaves, OutReason))
		{
			return false;
		}

		const int32 Size = Struct->GetStructureSize();
		if (Size <= 0 || OutLeaves.Num() == 0)
		{
			OutReason = FString::Printf(TEXT("'%s' has no numeric fields to prove its serializer against"), *Struct->GetName());
			return false;
		}

		FCrowdyPlanScratch Source;
		Source.SetNumZeroed(Size);

		TArray<uint8> Expected;
		TArray<uint8> Written;

		for (int32 Attempt = 0; Attempt < CrowdyPlanProbeAttempts; ++Attempt)
		{
			FMemory::Memzero(Source.GetData(), Size);
			Struct->InitializeStruct(Source.GetData());
			FillLeaves(Source.GetData(), OutLeaves, Attempt, Expected);

			Written.Reset();
			{
				FMemoryWriter Writer(Written, /*bIsPersistent=*/true);
				Struct->SerializeItem(Writer, Source.GetData(), nullptr);
			}

			Struct->DestroyStruct(Source.GetData());

			if (Written != Expected)
			{
				OutReason = FString::Printf(
					TEXT("'%s' serializes to %d bytes that are not its %d bytes of fields in order, so its serializer is not a straight copy"),
					*Struct->GetName(), Written.Num(), Expected.Num());
				return false;
			}

			bool bMatches = false;
			if (!ReadBackMatchesCopy(Struct, Written, OutLeaves, bMatches, OutReason))
			{
				return false;
			}

			if (!bMatches)
			{
				OutReason = FString::Printf(TEXT("'%s' reads its own bytes back as different memory than a copy"),
					*Struct->GetName());
				return false;
			}
		}

		return true;
	}

	bool BuildRuns(const UStruct* Struct, int32 BaseOffset, TArray<FCrowdyCopyRun>& OutRuns, FString& OutReason);

	bool AcceptProperty(const FProperty* Prop, const int32 BaseOffset, TArray<FCrowdyCopyRun>& OutRuns,
		FString& OutReason)
	{
		if (Prop->ArrayDim != 1)
		{
			OutReason = FString::Printf(TEXT("'%s' is a fixed-size array"), *Prop->GetName());
			return false;
		}

		if ((Prop->PropertyFlags & CrowdyPlanSkipFlags) != 0)
		{
			OutReason = FString::Printf(TEXT("'%s' carries a flag that makes an archive skip it"), *Prop->GetName());
			return false;
		}

		const int32 Offset = BaseOffset + Prop->GetOffset_ForInternal();
		const int32 Size = Prop->GetElementSize();

		// An enum reaches a persistent archive as its entry name, so its width follows the name rather
		// than its storage. An enum class and a TEnumAsByte are different property classes and reach here
		// down different branches, so refusing one says nothing about the other and each needs its own.
		if (Prop->IsA<FEnumProperty>())
		{
			OutReason = FString::Printf(TEXT("'%s' is an enum, which serializes by name"), *Prop->GetName());
			return false;
		}

		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Prop))
		{
			if (ByteProp->Enum != nullptr)
			{
				OutReason = FString::Printf(TEXT("'%s' is an enum, which serializes by name"), *Prop->GetName());
				return false;
			}

			OutRuns.Add({ Offset, Size, false });
			return true;
		}

		if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Prop))
		{
			// A bitfield shares its byte with its neighbours, so no span of memory belongs to it alone.
			if (!BoolProp->IsNativeBool())
			{
				OutReason = FString::Printf(TEXT("'%s' is a bitfield"), *Prop->GetName());
				return false;
			}

			if (Size != 1)
			{
				OutReason = FString::Printf(TEXT("'%s' is a bool that does not occupy one byte"), *Prop->GetName());
				return false;
			}

			OutRuns.Add({ Offset, 1, true });
			return true;
		}

		if (Prop->IsA<FInt8Property>() || Prop->IsA<FInt16Property>() || Prop->IsA<FIntProperty>()
			|| Prop->IsA<FInt64Property>() || Prop->IsA<FUInt16Property>() || Prop->IsA<FUInt32Property>()
			|| Prop->IsA<FUInt64Property>() || Prop->IsA<FFloatProperty>() || Prop->IsA<FDoubleProperty>())
		{
			OutRuns.Add({ Offset, Size, false });
			return true;
		}

		const FStructProperty* StructProp = CastField<FStructProperty>(Prop);
		if (!StructProp || !StructProp->Struct)
		{
			OutReason = FString::Printf(TEXT("'%s' is a %s, whose width is not its own size"),
				*Prop->GetName(), *Prop->GetClass()->GetName());
			return false;
		}

		UScriptStruct* Inner = StructProp->Struct;

		// A nested struct with no serializer of its own reaches a persistent archive as tagged
		// properties, names and widths and all, rather than as its packed leaves. Only a struct that
		// serializes itself can be shown to be a copy.
		if (!Inner->UseNativeSerialization())
		{
			OutReason = FString::Printf(
				TEXT("'%s' is a nested struct with no serializer of its own, so the archive writes its property names rather than its bytes"),
				*Prop->GetName());
			return false;
		}

		TArray<FCrowdyLeaf> Leaves;
		if (!ProbeNativeSerializer(Inner, Leaves, OutReason))
		{
			return false;
		}

		if (!LeavesTileWholeStruct(Leaves, Inner->GetStructureSize()))
		{
			OutReason = FString::Printf(
				TEXT("'%s' holds memory none of its properties account for, so it is not one span"), *Prop->GetName());
			return false;
		}

		OutRuns.Add({ Offset, Size, false });
		return true;
	}

	bool BuildRuns(const UStruct* Struct, const int32 BaseOffset, TArray<FCrowdyCopyRun>& OutRuns, FString& OutReason)
	{
		// PropertyLink in this exact order is what UStruct::SerializeBin walks, so the plan's field order
		// is the archive's rather than the declaration order a header happens to read in.
		const int32 FirstRun = OutRuns.Num();

		for (const FProperty* Prop = Struct->PropertyLink; Prop != nullptr; Prop = Prop->PropertyLinkNext)
		{
			if (!AcceptProperty(Prop, BaseOffset, OutRuns, OutReason))
			{
				return false;
			}
		}

		if (OutRuns.Num() == FirstRun)
		{
			OutReason = FString::Printf(TEXT("'%s' has no properties to copy"), *Struct->GetName());
			return false;
		}

		return true;
	}

	// The claim the whole plan rests on, turned into a per-struct fact rather than an argument: the plan
	// and the property walk are run against each other over several byte patterns, in both directions,
	// and a struct that differs by one octet never gets a plan.
	bool MatchesReflectiveWalk(const UScriptStruct* Struct, const FCrowdyCopyPlan& Plan, FString& OutReason)
	{
		const int32 Size = Struct->GetStructureSize();

		if (Size <= 0)
		{
			OutReason = FString::Printf(TEXT("'%s' occupies no memory"), *Struct->GetName());
			return false;
		}

		FCrowdyPlanScratch Pattern;
		Pattern.SetNumUninitialized(Size);

		FCrowdyPlanScratch Source;
		Source.SetNumUninitialized(Size);

		FCrowdyPlanScratch WalkedIn;
		WalkedIn.SetNumUninitialized(Size);

		FCrowdyPlanScratch PlannedIn;
		PlannedIn.SetNumUninitialized(Size);

		TArray<uint8> Walked;
		TArray<uint8> Planned;

		for (int32 Attempt = 0; Attempt < CrowdyPlanProbeAttempts; ++Attempt)
		{
			for (int32 Index = 0; Index < Size; ++Index)
			{
				Pattern[Index] = ProbeByte(Attempt, Index);
			}

			// The property walk normalises a bool byte in the struct it is writing FROM, so each side
			// gets its own copy of the pattern rather than sharing one.
			FMemory::Memcpy(Source.GetData(), Pattern.GetData(), Size);
			Walked.Reset();
			{
				FMemoryWriter Writer(Walked, /*bIsPersistent=*/true);
				Struct->SerializeBin(Writer, Source.GetData());
			}

			FMemory::Memcpy(Source.GetData(), Pattern.GetData(), Size);
			Planned.Reset();
			{
				FMemoryWriter Writer(Planned, /*bIsPersistent=*/true);
				if (!CrowdyPodCopyPlan::Apply(Plan, Writer, Source.GetData()))
				{
					OutReason = FString::Printf(
						TEXT("'%s' has a plan that refused a plain binary archive"), *Struct->GetName());
					return false;
				}
			}

			if (Walked != Planned)
			{
				OutReason = FString::Printf(
					TEXT("'%s' does not write the same bytes through its plan as through its properties (%d against %d)"),
					*Struct->GetName(), Planned.Num(), Walked.Num());
				return false;
			}

			FMemory::Memzero(WalkedIn.GetData(), Size);
			int64 WalkedTell = 0;
			{
				FMemoryReader Reader(Walked, /*bIsPersistent=*/true);
				Struct->SerializeBin(Reader, WalkedIn.GetData());
				WalkedTell = Reader.Tell();

				if (Reader.IsError())
				{
					OutReason = FString::Printf(
						TEXT("'%s' cannot read back the bytes it just wrote"), *Struct->GetName());
					return false;
				}
			}

			FMemory::Memzero(PlannedIn.GetData(), Size);
			int64 PlannedTell = 0;
			{
				FMemoryReader Reader(Walked, /*bIsPersistent=*/true);
				if (!CrowdyPodCopyPlan::Apply(Plan, Reader, PlannedIn.GetData()))
				{
					OutReason = FString::Printf(
						TEXT("'%s' has a plan that refused to read a plain binary archive"), *Struct->GetName());
					return false;
				}

				PlannedTell = Reader.Tell();
			}

			// The reader's position is what the caller reports an unread tail from, so a plan that landed
			// the right bytes at the wrong position would still be wrong.
			if (PlannedTell != WalkedTell)
			{
				OutReason = FString::Printf(
					TEXT("'%s' leaves the reader at %d through its plan and at %d through its properties"),
					*Struct->GetName(), static_cast<int32>(PlannedTell), static_cast<int32>(WalkedTell));
				return false;
			}

			if (FMemory::Memcmp(WalkedIn.GetData(), PlannedIn.GetData(), Size) != 0)
			{
				OutReason = FString::Printf(
					TEXT("'%s' does not read back to the same memory through its plan as through its properties"),
					*Struct->GetName());
				return false;
			}
		}

		return true;
	}

	FRWLock PlanCacheLock;
	TMap<TObjectKey<UScriptStruct>, TUniquePtr<FCrowdyCopyPlan>> PlanCache;

	// A plan dropped by an invalidation is kept rather than freed: a decode on another thread may still
	// be holding the pointer Find handed it.
	TArray<TUniquePtr<FCrowdyCopyPlan>> RetiredPlans;

	std::atomic<int32> PlanBuildCount{ 0 };
	bool bPlanReloadHookInstalled = false;

	struct FCrowdyWireListKey
	{
		TObjectKey<UStruct> Owner;
		int64 Key = 0;
		ECrowdyWireForm Form = ECrowdyWireForm::Payload;

		bool operator==(const FCrowdyWireListKey& Other) const
		{
			return Owner == Other.Owner && Key == Other.Key && Form == Other.Form;
		}

		friend uint32 GetTypeHash(const FCrowdyWireListKey& Value)
		{
			return HashCombine(HashCombine(GetTypeHash(Value.Owner), GetTypeHash(Value.Key)), static_cast<uint32>(Value.Form));
		}
	};

	TMap<TObjectKey<UScriptStruct>, TUniquePtr<FCrowdyWirePlan>> WireStructPlans;
	TMap<FCrowdyWireListKey, TUniquePtr<FCrowdyWirePlan>> WireListPlans;
	TArray<TUniquePtr<FCrowdyWirePlan>> RetiredWirePlans;

	// Called with the cache's write lock held.
	void InstallReloadHook()
	{
#if WITH_EDITOR
		// A decode can build the first plan on a receive thread, and a multicast delegate is not safe to add
		// to from one, so the hook waits for a build that happens where it can be installed.
		if (bPlanReloadHookInstalled || !IsInGameThread())
		{
			return;
		}

		bPlanReloadHookInstalled = true;

		// Live Coding rebuilds native reflection, so every offset in every cached plan goes stale at once.
		FCoreUObjectDelegates::ReloadCompleteDelegate.AddLambda(
			[](EReloadCompleteReason)
			{
				CrowdyPodCopyPlan::InvalidateAll();
			});
#endif
	}

	namespace CrowdyWireFlags
	{
		constexpr uint8 EnumByValue = 1 << 0;
		constexpr uint8 EnumSigned = 1 << 1;
		constexpr uint8 EnumAsByte = 1 << 2;
		constexpr uint8 Bulk = 1 << 3;
		constexpr uint8 NoRemoveCount = 1 << 4;
		// The value is an FSoftObjectPtr (a soft property) rather than an FSoftObjectPath struct.
		constexpr uint8 SoftPtr = 1 << 5;
	}

	// Far above any struct a message carries, and low enough that a self-referencing type is refused
	// before its expansion costs anything.
	constexpr int32 CrowdyWireMaxOps = 4096;

	const FString& NoneName()
	{
		static const FString None(TEXT("None"));
		return None;
	}

	struct FCrowdyWireBuilder
	{
		FCrowdyWirePlan& Plan;
		ECrowdyWireForm Form;
		TArray<const UEnum*> EnumSources;
	};

	// The op most recently appended to the list being built, so an adjacent copy can join it.
	struct FCrowdyWireList
	{
		int32 Previous = INDEX_NONE;
	};

	FString DescribeField(const FProperty* Prop)
	{
		const UStruct* Owner = Prop->GetOwnerStruct();
		return Owner ? FString::Printf(TEXT("%s.%s"), *Owner->GetName(), *Prop->GetName()) : Prop->GetName();
	}

	bool Refuse(FCrowdyWireBuilder& Builder, FString Reason)
	{
		Builder.Plan.Refusal = MoveTemp(Reason);
		return false;
	}

	int32 AddOp(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const ECrowdyWireOpKind Kind, const int32 Offset,
		const int32 Size)
	{
		FCrowdyWireOp& Op = Builder.Plan.Ops.AddDefaulted_GetRef();
		const int32 Index = Builder.Plan.Ops.Num() - 1;
		Op.Kind = Kind;
		Op.Offset = Offset;
		Op.Size = Size;
		Op.Last = Index + 1;
		List.Previous = Index;
		return Index;
	}

	// Adjacent numbers become one copy. Each field's end is kept, so a payload that stops part way through
	// the run still fills the fields that arrived whole.
	void AddCopy(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const int32 Offset, const int32 Size)
	{
		TArray<FCrowdyWireOp>& Ops = Builder.Plan.Ops;

		if (List.Previous != INDEX_NONE && List.Previous == Ops.Num() - 1)
		{
			FCrowdyWireOp& Previous = Ops[List.Previous];
			if (Previous.Kind == ECrowdyWireOpKind::Copy && Previous.Offset + Previous.Size == Offset)
			{
				Previous.Size += Size;
				Builder.Plan.Edges.Add(Previous.Size);
				return;
			}
		}

		const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Copy, Offset, Size);
		Ops[Index].Ref = Builder.Plan.Edges.Num();
		Builder.Plan.Edges.Add(Size);
	}

	int32 OpMinWireBytes(const FCrowdyWireOp& Op)
	{
		switch (Op.Kind)
		{
		case ECrowdyWireOpKind::Copy:
			return Op.Size;
		case ECrowdyWireOpKind::Bool:
			return 1;
		case ECrowdyWireOpKind::Instanced:
			return 2;
		case ECrowdyWireOpKind::Enum:
			return (Op.Flags & CrowdyWireFlags::EnumByValue) ? Op.Size : 4;
		case ECrowdyWireOpKind::Set:
		case ECrowdyWireOpKind::Map:
			return (Op.Flags & CrowdyWireFlags::NoRemoveCount) ? 4 : 8;
		default:
			return 4;
		}
	}

	int32 ListMinWireBytes(const FCrowdyWirePlan& Plan, const int32 First, const int32 End)
	{
		int32 Bytes = 0;

		for (int32 Index = First; Index < End; Index = Plan.Ops[Index].Last)
		{
			Bytes += OpMinWireBytes(Plan.Ops[Index]);
		}

		return Bytes;
	}

	int32 FindOrAddEnum(FCrowdyWireBuilder& Builder, const UEnum* Enum)
	{
		const int32 Existing = Builder.EnumSources.IndexOfByKey(Enum);
		if (Existing != INDEX_NONE)
		{
			return Existing;
		}

		Builder.Plan.bVolatile |= Enum->IsA<UUserDefinedEnum>();

		FCrowdyWireEnum& Table = Builder.Plan.Enums.AddDefaulted_GetRef();
		Table.bFlags = Enum->HasAnyEnumFlags(EEnumFlags::Flags);
		Table.MissValue = Enum->GetMaxEnumValue();

		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			Table.Values.Add(Enum->GetValueByIndex(Index));
			Table.Names.Add(Enum->GetNameByIndex(Index).ToString());
			Table.ShortNames.Add(Enum->GetNameStringByIndex(Index));
		}

		// An unknown entry reads as None when the enum has one, so a renamed or newer value lands on the
		// enum's own "nothing" rather than on whatever its largest value means.
		const int32 NoneIndex = Table.ShortNames.IndexOfByKey(NoneName());
		if (NoneIndex != INDEX_NONE)
		{
			Table.MissValue = Table.Values[NoneIndex];
		}

		Builder.EnumSources.Add(Enum);
		return Builder.Plan.Enums.Num() - 1;
	}

	bool IsSignedInteger(const FProperty* Prop)
	{
		return Prop->IsA<FInt8Property>() || Prop->IsA<FInt16Property>() || Prop->IsA<FIntProperty>()
			|| Prop->IsA<FInt64Property>();
	}

	void AddEnum(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const UEnum* Enum, const int32 Offset,
		const int32 Size, const uint8 Flags)
	{
		const int32 EnumIndex = FindOrAddEnum(Builder, Enum);
		const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Enum, Offset, Size);
		FCrowdyWireOp& Op = Builder.Plan.Ops[Index];
		Op.Ref = EnumIndex;

		// CrowdyState peers agree on one layout hash from one build's reflection, so a value cannot drift
		// from its name there, and a value is a byte where a name is a string.
		Op.Flags = Flags | (Builder.Form == ECrowdyWireForm::State ? CrowdyWireFlags::EnumByValue : 0);
	}

	bool AddProperty(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FProperty* Prop, int32 Offset, int32 Depth);

	// The same skip rule UStruct::SerializeBin applies for a persistent memory archive, deprecated fields
	// included on both sides so a write and its read always agree. Editor-only fields are skipped too, since a
	// packaged peer's reflection has none.
	bool IsSkippedMember(const FProperty* Prop)
	{
		return Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_EditorOnly)
			|| (Prop->HasAnyPropertyFlags(CPF_SkipSerialization) && !Prop->HasAnyPropertyFlags(CPF_Edit));
	}

	bool AddMembers(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const UStruct* Struct, const int32 BaseOffset,
		const int32 Depth)
	{
		for (const FProperty* Prop = Struct->PropertyLink; Prop != nullptr; Prop = Prop->PropertyLinkNext)
		{
			if (IsSkippedMember(Prop))
			{
				continue;
			}

			if (!AddProperty(Builder, List, Prop, BaseOffset + Prop->GetOffset_ForInternal(), Depth))
			{
				return false;
			}
		}

		return true;
	}

	// Closes a container op over the element ops just appended after it.
	bool FinishContainer(FCrowdyWireBuilder& Builder, const int32 Index, const FProperty* Prop, const int32 ElementSize)
	{
		TArray<FCrowdyWireOp>& Ops = Builder.Plan.Ops;
		Ops[Index].Last = Ops.Num();
		Ops[Index].Size = ListMinWireBytes(Builder.Plan, Index + 1, Ops.Num());

		if (Ops[Index].Size <= 0)
		{
			return Refuse(Builder, FString::Printf(TEXT("'%s' holds elements that take no bytes on the wire"),
				*DescribeField(Prop)));
		}

		const bool bOneCopy = Ops.Num() == Index + 2 && Ops[Index + 1].Kind == ECrowdyWireOpKind::Copy
			&& Ops[Index + 1].Offset == 0 && Ops[Index + 1].Size == ElementSize;
		if (bOneCopy && Ops[Index].Kind == ECrowdyWireOpKind::Array)
		{
			Ops[Index].Flags |= CrowdyWireFlags::Bulk;
		}

		return true;
	}

	bool AddContainer(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FProperty* Prop, const int32 Offset,
		const int32 Depth)
	{
		const uint8 RemoveFlag = Builder.Form == ECrowdyWireForm::Rpc ? CrowdyWireFlags::NoRemoveCount : 0;
		FCrowdyWireList Elements;

		if (const FArrayProperty* ArrayProp = CastField<FArrayProperty>(Prop))
		{
			const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Array, Offset, 0);
			Builder.Plan.Ops[Index].Ref = Builder.Plan.Props.Add(ArrayProp);
			return AddProperty(Builder, Elements, ArrayProp->Inner, 0, Depth + 1)
				&& FinishContainer(Builder, Index, Prop, ArrayProp->Inner->GetElementSize());
		}

		if (const FSetProperty* SetProp = CastField<FSetProperty>(Prop))
		{
			const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Set, Offset, 0);
			Builder.Plan.Ops[Index].Ref = Builder.Plan.Props.Add(SetProp);
			Builder.Plan.Ops[Index].Flags = RemoveFlag;
			return AddProperty(Builder, Elements, SetProp->ElementProp, 0, Depth + 1)
				&& FinishContainer(Builder, Index, Prop, SetProp->ElementProp->GetElementSize());
		}

		const FMapProperty* MapProp = CastFieldChecked<FMapProperty>(Prop);
		const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Map, Offset, 0);
		Builder.Plan.Ops[Index].Ref = Builder.Plan.Props.Add(MapProp);
		Builder.Plan.Ops[Index].Flags = RemoveFlag;

		// A pair is laid out key first, value at the value property's own offset, so both are walked over
		// one pair address.
		return AddProperty(Builder, Elements, MapProp->KeyProp, 0, Depth + 1)
			&& AddProperty(Builder, Elements, MapProp->ValueProp, MapProp->ValueProp->GetOffset_ForInternal(), Depth + 1)
			&& FinishContainer(Builder, Index, Prop, 0);
	}

	// Packages whose structs are the engine's own: their layout changes only with the engine version.
	bool IsEngineStruct(const UScriptStruct* Struct)
	{
		static const FName CoreUObject(TEXT("/Script/CoreUObject"));
		static const FName Engine(TEXT("/Script/Engine"));
		const FName Package = Struct->GetPackage()->GetFName();
		return Package == CoreUObject || Package == Engine;
	}

	// Base struct first, then each struct's own fields in declaration order: the order an engine struct's memory
	// and its own serializer follow. Reflection's PropertyLink lists a derived struct's fields before its base's.
	bool AddEngineFields(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const UStruct* Struct, const int32 Offset,
		const int32 Depth, int32& OutFields)
	{
		const UStruct* Super = Struct->GetSuperStruct();
		if (Super && !AddEngineFields(Builder, List, Super, Offset, Depth, OutFields))
		{
			return false;
		}

		for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			if (IsSkippedMember(*It))
			{
				continue;
			}

			if (!AddProperty(Builder, List, *It, Offset + It->GetOffset_ForInternal(), Depth))
			{
				return false;
			}

			++OutFields;
		}

		return true;
	}

	// An engine struct travels as its reflected fields inline, whatever serializer it has, so no engine serializer
	// ever reads received bytes.
	bool AddEngineStruct(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FStructProperty* StructProp,
		const int32 Offset, const int32 Depth)
	{
		int32 Fields = 0;
		if (!AddEngineFields(Builder, List, StructProp->Struct, Offset, Depth, Fields))
		{
			return false;
		}

		return Fields > 0 || Refuse(Builder, FString::Printf(TEXT("'%s' is a %s, which has no fields the wire can carry"),
			*DescribeField(StructProp), *StructProp->Struct->GetName()));
	}

	// A struct from outside the engine with a serializer of its own may hold state reflection cannot see, so it
	// travels as its leaves only once its serializer is shown to write exactly those.
	bool AddProvenLeaves(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FStructProperty* StructProp,
		const int32 Offset)
	{
		TArray<FCrowdyLeaf> Leaves;
		FString Why;
		if (!ProbeNativeSerializer(StructProp->Struct, Leaves, Why))
		{
			return Refuse(Builder, FString::Printf(TEXT("'%s' is a %s, whose own serializer cannot be carried: %s"),
				*DescribeField(StructProp), *StructProp->Struct->GetName(), *Why));
		}

		for (const FCrowdyLeaf& Leaf : Leaves)
		{
			AddCopy(Builder, List, Offset + Leaf.Offset, Leaf.Size);
		}

		return true;
	}

	bool AddInstanced(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FStructProperty* StructProp,
		const int32 Offset, const int32 Depth)
	{
		if (Builder.Form == ECrowdyWireForm::State)
		{
			return Refuse(Builder, FString::Printf(
				TEXT("'%s' is an FInstancedStruct, which CrowdyState does not carry: a layout cannot name the type it holds"),
				*DescribeField(StructProp)));
		}

		const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Instanced, Offset, Depth);
		Builder.Plan.Ops[Index].Ref = Builder.Plan.Props.Add(StructProp);
		return true;
	}

	struct FCrowdyTagStructs
	{
		const UScriptStruct* Tag = nullptr;
		const UScriptStruct* Container = nullptr;
	};

	const FCrowdyTagStructs& TagStructs()
	{
		static const FCrowdyTagStructs Structs{ FGameplayTag::StaticStruct(), FGameplayTagContainer::StaticStruct() };
		return Structs;
	}

	// A struct with a NetSerialize of its own. Tags and instanced structs read names or types from the bytes there,
	// so they always go through a plan instead.
	bool HasOwnNetSerialize(const UScriptStruct* Struct)
	{
		const FCrowdyTagStructs& Tags = TagStructs();
		return Struct && (Struct->StructFlags & STRUCT_NetSerializeNative) != 0 && Struct != FInstancedStruct::StaticStruct()
			&& Struct != Tags.Tag && Struct != Tags.Container;
	}

	bool AddStruct(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FStructProperty* StructProp,
		const int32 Offset, const int32 Depth)
	{
		UScriptStruct* Struct = StructProp->Struct;
		Builder.Plan.bVolatile |= Struct->IsA<UUserDefinedStruct>();

		if (Struct == FInstancedStruct::StaticStruct())
		{
			return AddInstanced(Builder, List, StructProp, Offset, Depth);
		}

		// Tags travel by name so a receiver resolves them against its own registered tags and redirects.
		const FCrowdyTagStructs& Tags = TagStructs();
		if (Struct == Tags.Tag || Struct == Tags.Container)
		{
			AddOp(Builder, List, Struct == Tags.Tag ? ECrowdyWireOpKind::Tag : ECrowdyWireOpKind::TagContainer, Offset, 0);
			return true;
		}

		if (Struct->IsChildOf(FSoftObjectPath::StaticStruct()))
		{
			AddOp(Builder, List, ECrowdyWireOpKind::SoftPath, Offset, 0);
			return true;
		}

		if (Struct->UseNativeSerialization())
		{
			return IsEngineStruct(Struct) ? AddEngineStruct(Builder, List, StructProp, Offset, Depth + 1)
				: AddProvenLeaves(Builder, List, StructProp, Offset);
		}

		// An immutable struct is written field by field in place even by a tagged archive, so it stays inline.
		if (Struct->StructFlags & STRUCT_Immutable)
		{
			return AddMembers(Builder, List, Struct, Offset, Depth + 1);
		}

		if (IsEngineStruct(Struct))
		{
			return AddEngineStruct(Builder, List, StructProp, Offset, Depth + 1);
		}

		const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Struct, Offset, 4);
		FCrowdyWireList Members;
		if (!AddMembers(Builder, Members, Struct, 0, Depth + 1))
		{
			return false;
		}

		Builder.Plan.Ops[Index].Last = Builder.Plan.Ops.Num();
		return true;
	}

	bool AddValue(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FProperty* Prop, const int32 Offset,
		const int32 Depth)
	{
		if (Depth > CrowdyWirePlan::MaxDepth)
		{
			return Refuse(Builder, FString::Printf(TEXT("'%s' nests deeper than %d"), *DescribeField(Prop),
				CrowdyWirePlan::MaxDepth));
		}

		if (Builder.Plan.Ops.Num() >= CrowdyWireMaxOps)
		{
			return Refuse(Builder, FString::Printf(TEXT("'%s' expands past %d fields"), *DescribeField(Prop),
				CrowdyWireMaxOps));
		}

		Builder.Plan.Depth = FMath::Max(Builder.Plan.Depth, Depth);

		if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Prop))
		{
			const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::Bool, Offset + BoolProp->GetByteOffset(), 1);
			Builder.Plan.Ops[Index].FieldMask = BoolProp->GetFieldMask();
			Builder.Plan.Ops[Index].ByteMask = BoolProp->GetByteMask();
			return true;
		}

		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Prop))
		{
			const FNumericProperty* Underlying = EnumProp->GetUnderlyingProperty();
			AddEnum(Builder, List, EnumProp->GetEnum(), Offset, Underlying->GetElementSize(),
				IsSignedInteger(Underlying) ? CrowdyWireFlags::EnumSigned : 0);
			return true;
		}

		const FByteProperty* ByteProp = CastField<FByteProperty>(Prop);
		if (ByteProp && ByteProp->Enum)
		{
			AddEnum(Builder, List, ByteProp->Enum, Offset, 1, CrowdyWireFlags::EnumAsByte);
			return true;
		}

		if (Prop->IsA<FNumericProperty>())
		{
			AddCopy(Builder, List, Offset, Prop->GetElementSize());
			return true;
		}

		if (Prop->IsA<FStrProperty>() || Prop->IsA<FNameProperty>() || Prop->IsA<FTextProperty>())
		{
			const ECrowdyWireOpKind Kind = Prop->IsA<FStrProperty>() ? ECrowdyWireOpKind::String
				: Prop->IsA<FNameProperty>() ? ECrowdyWireOpKind::Name : ECrowdyWireOpKind::Text;
			AddOp(Builder, List, Kind, Offset, 0);
			return true;
		}

		if (Prop->IsA<FArrayProperty>() || Prop->IsA<FSetProperty>() || Prop->IsA<FMapProperty>())
		{
			return AddContainer(Builder, List, Prop, Offset, Depth);
		}

		if (const FStructProperty* StructProp = CastField<FStructProperty>(Prop))
		{
			return StructProp->Struct ? AddStruct(Builder, List, StructProp, Offset, Depth)
				: Refuse(Builder, FString::Printf(TEXT("'%s' names no struct"), *DescribeField(Prop)));
		}

		if (Prop->IsA<FSoftObjectProperty>())
		{
			const int32 Index = AddOp(Builder, List, ECrowdyWireOpKind::SoftPath, Offset, 0);
			Builder.Plan.Ops[Index].Flags = CrowdyWireFlags::SoftPtr;
			return true;
		}

		// Object, class, weak, lazy, interface, delegate and field-path references have no value a receiver
		// can take from bytes, and some would make it resolve or load a path a sender chose.
		return Refuse(Builder, FString::Printf(TEXT("'%s' is a %s, which cannot be carried on the wire"),
			*DescribeField(Prop), *Prop->GetCPPType()));
	}

	bool AddProperty(FCrowdyWireBuilder& Builder, FCrowdyWireList& List, const FProperty* Prop, const int32 Offset,
		const int32 Depth)
	{
		for (int32 Index = 0; Index < Prop->ArrayDim; ++Index)
		{
			if (!AddValue(Builder, List, Prop, Offset + Index * Prop->GetElementSize(), Depth))
			{
				return false;
			}
		}

		return true;
	}

	TUniquePtr<FCrowdyWirePlan> BuildStructPlan(const UScriptStruct* Struct)
	{
		TUniquePtr<FCrowdyWirePlan> Plan = MakeUnique<FCrowdyWirePlan>();
		Plan->bVolatile = Struct->IsA<UUserDefinedStruct>();

		FCrowdyWireBuilder Builder{ *Plan, ECrowdyWireForm::Payload };
		FCrowdyWireList List;
		AddMembers(Builder, List, Struct, 0, 0);
		return Plan;
	}

	bool AddRoot(FCrowdyWireBuilder& Builder, const FProperty* Prop)
	{
		FCrowdyWirePlan& Plan = Builder.Plan;

		if (!Prop)
		{
			Plan.Roots.Add({ INDEX_NONE, INDEX_NONE });
			return true;
		}

		// CrowdyState hands an engine struct with its own NetSerialize to that, the engine's hardened
		// replication path. Any other module's NetSerialize was never written to face a forged packet.
		const FStructProperty* StructProp = CastField<FStructProperty>(Prop);
		if (Builder.Form == ECrowdyWireForm::State && StructProp && HasOwnNetSerialize(StructProp->Struct))
		{
			Plan.Roots.Add({ INDEX_NONE, INDEX_NONE });
			return IsEngineStruct(StructProp->Struct) || Refuse(Builder, FString::Printf(
				TEXT("'%s' is a %s, whose NetSerialize is not the engine's own"), *DescribeField(Prop),
				*StructProp->Struct->GetName()));
		}

		const int32 First = Plan.Ops.Num();
		FCrowdyWireList List;
		if (!AddProperty(Builder, List, Prop, 0, 0))
		{
			return false;
		}

		Plan.Roots.Add({ First, Plan.Ops.Num() });
		return true;
	}

	TUniquePtr<FCrowdyWirePlan> BuildListPlan(const TConstArrayView<const FProperty*> Properties,
		const ECrowdyWireForm Form)
	{
		TUniquePtr<FCrowdyWirePlan> Plan = MakeUnique<FCrowdyWirePlan>();
		FCrowdyWireBuilder Builder{ *Plan, Form };

		for (const FProperty* Prop : Properties)
		{
			if (!AddRoot(Builder, Prop))
			{
				break;
			}
		}

		return Plan;
	}

	template <typename KeyType>
	FCrowdyWirePlanRef KeepPlan(TMap<KeyType, TUniquePtr<FCrowdyWirePlan>>& Cache, const KeyType& Key,
		TUniquePtr<FCrowdyWirePlan> Built)
	{
		FCrowdyWirePlanRef Ref;

#if WITH_EDITOR
		// A Blueprint struct or enum is recompiled into the same object, so a cached table of its offsets
		// and names would outlive the layout it describes. Editor builds rebuild such a plan per call.
		if (Built->bVolatile)
		{
			Ref.Owned = MoveTemp(Built);
			Ref.Plan = Ref.Owned.Get();
			return Ref;
		}
#endif

		FRWScopeLock WriteLock(PlanCacheLock, SLT_Write);
		InstallReloadHook();

		if (const TUniquePtr<FCrowdyWirePlan>* Existing = Cache.Find(Key))
		{
			Ref.Plan = Existing->Get();
			return Ref;
		}

		Ref.Plan = Cache.Add(Key, MoveTemp(Built)).Get();
		return Ref;
	}

	struct FCrowdyWireChars
	{
		const uint8* Data = nullptr;
		int32 Count = 0;
		bool bWide = false;
	};

	TCHAR CharAt(const FCrowdyWireChars& Chars, const int32 Index)
	{
		if (!Chars.bWide)
		{
			return static_cast<TCHAR>(Chars.Data[Index]);
		}

		uint16 Unit = 0;
		FMemory::Memcpy(&Unit, Chars.Data + Index * 2, 2);
		return static_cast<TCHAR>(Unit);
	}

	// The characters before the first terminator.
	int32 TextLength(const FCrowdyWireChars& Chars)
	{
		for (int32 Index = 0; Index < Chars.Count; ++Index)
		{
			if (CharAt(Chars, Index) == 0)
			{
				return Index;
			}
		}

		return Chars.Count;
	}

	// One string as FArchive writes an FString: a signed length counting the terminator, positive for
	// one byte per character and negative for UTF-16.
	ECrowdyWireRead ReadChars(FCrowdyWireReader& Reader, FCrowdyWireChars& Out)
	{
		static_assert(sizeof(TCHAR) == 2, "wide strings are copied unit for unit");

		if (Reader.Left() < 4)
		{
			return ECrowdyWireRead::Short;
		}

		int32 SaveNum = 0;
		FMemory::Memcpy(&SaveNum, Reader.Data + Reader.Pos, 4);

		if (SaveNum == MIN_int32)
		{
			return ECrowdyWireRead::Invalid;
		}

		const bool bWide = SaveNum < 0;
		const int64 Num = bWide ? -static_cast<int64>(SaveNum) : SaveNum;
		const int64 Bytes = Num * (bWide ? 2 : 1);

		if (Bytes > Reader.Left() - 4)
		{
			return ECrowdyWireRead::Short;
		}

		Out.Data = Reader.Data + Reader.Pos + 4;
		Out.Count = Num > 0 ? static_cast<int32>(Num - 1) : 0;
		Out.bWide = bWide;
		Reader.Pos += 4 + static_cast<int32>(Bytes);
		return ECrowdyWireRead::Ok;
	}

	bool MatchesChars(const FCrowdyWireChars& Chars, const int32 From, const int32 Len, const FString& Name)
	{
		if (Name.Len() != Len)
		{
			return false;
		}

		for (int32 Index = 0; Index < Len; ++Index)
		{
			if (FChar::ToLower(CharAt(Chars, From + Index)) != FChar::ToLower(Name[Index]))
			{
				return false;
			}
		}

		return true;
	}

	int32 FindEntry(const TArray<FString>& Names, const FCrowdyWireChars& Chars, const int32 From, const int32 Len)
	{
		for (int32 Index = 0; Index < Names.Num(); ++Index)
		{
			if (MatchesChars(Chars, From, Len, Names[Index]))
			{
				return Index;
			}
		}

		return INDEX_NONE;
	}

	// A flags value spelled as its bits' short names joined by '|', as the engine writes one.
	int64 ParseFlags(const FCrowdyWireEnum& Enum, const FCrowdyWireChars& Chars, const int32 Len)
	{
		if (Len == 0 || MatchesChars(Chars, 0, Len, NoneName()))
		{
			return 0;
		}

		int64 Value = 0;

		for (int32 Start = 0; Start <= Len;)
		{
			int32 End = Start;
			while (End < Len && CharAt(Chars, End) != TEXT('|'))
			{
				++End;
			}

			int32 First = Start;
			int32 Last = End;
			while (First < Last && FChar::IsWhitespace(CharAt(Chars, First)))
			{
				++First;
			}
			while (Last > First && FChar::IsWhitespace(CharAt(Chars, Last - 1)))
			{
				--Last;
			}

			const int32 Entry = FindEntry(Enum.ShortNames, Chars, First, Last - First);
			if (Entry == INDEX_NONE)
			{
				return Enum.MissValue;
			}

			Value |= Enum.Values[Entry];
			Start = End + 1;
		}

		return Value;
	}

	int64 LoadEnumValue(const uint8* Value, const int32 Size, const bool bSigned)
	{
		int64 Raw = 0;
		FMemory::Memcpy(&Raw, Value, Size);

		// Sign-extends a narrower signed value; Size is 1, 2, 4 or 8.
		const int32 Shift = 64 - Size * 8;
		return (bSigned && Shift > 0) ? (Raw << Shift) >> Shift : Raw;
	}

	void StoreEnumValue(uint8* Value, const int32 Size, const int64 EnumValue)
	{
		// Little-endian: the low bytes of the value are the value at the narrower width.
		FMemory::Memcpy(Value, &EnumValue, Size);
	}

	FString FlagsText(const FCrowdyWireEnum& Enum, int64 Value)
	{
		FString Text;

		while (Value != 0)
		{
			const int64 Bit = 1ll << FMath::CountTrailingZeros64(static_cast<uint64>(Value));
			Value &= ~Bit;

			const int32 Entry = Enum.Values.IndexOfByKey(Bit);
			Text.Appendf(TEXT("%s%s"), Text.IsEmpty() ? TEXT("") : TEXT(" | "),
				Entry == INDEX_NONE ? TEXT("") : *Enum.ShortNames[Entry]);
		}

		return Text;
	}

	struct FCrowdyWireTemp
	{
		alignas(16) uint8 Inline[256];
		void* Heap = nullptr;
		uint8* Memory = nullptr;

		FCrowdyWireTemp(const int32 Size, const int32 Alignment)
		{
			if (Size <= static_cast<int32>(sizeof(Inline)) && Alignment <= 16)
			{
				Memory = Inline;
				return;
			}

			Heap = FMemory::Malloc(Size, Alignment);
			Memory = static_cast<uint8*>(Heap);
		}

		~FCrowdyWireTemp()
		{
			FMemory::Free(Heap);
		}
	};

	bool WriteOps(const FCrowdyWirePlan& Plan, int32 First, int32 End, FArchive& Ar, int32 Depth, const uint8* Base);
	ECrowdyWireRead ReadOps(const FCrowdyWirePlan& Plan, int32 First, int32 End, FCrowdyWireReader& Reader, uint8* Base);

	void WriteEnum(const FCrowdyWirePlan& Plan, const FCrowdyWireOp& Op, FArchive& Ar, const uint8* Value)
	{
		if (Op.Flags & CrowdyWireFlags::EnumByValue)
		{
			Ar.Serialize(const_cast<uint8*>(Value), Op.Size);
			return;
		}

		const FCrowdyWireEnum& Enum = Plan.Enums[Op.Ref];
		const int64 Raw = LoadEnumValue(Value, Op.Size, (Op.Flags & CrowdyWireFlags::EnumSigned) != 0);

		if (Enum.bFlags && !(Op.Flags & CrowdyWireFlags::EnumAsByte))
		{
			FString Text = Raw != 0 ? FlagsText(Enum, Raw) : FString();
			Ar << (Text.IsEmpty() ? const_cast<FString&>(NoneName()) : Text);
			return;
		}

		const int32 Entry = Enum.Values.IndexOfByKey(Raw);
		Ar << const_cast<FString&>(Entry == INDEX_NONE ? NoneName() : Enum.Names[Entry]);
	}

	bool WriteContainer(const FCrowdyWirePlan& Plan, const int32 Index, FArchive& Ar, const int32 Depth,
		const uint8* Value)
	{
		const FCrowdyWireOp& Op = Plan.Ops[Index];
		bool bWritten = true;

		if (Op.Kind == ECrowdyWireOpKind::Array)
		{
			FScriptArrayHelper Helper(static_cast<const FArrayProperty*>(Plan.Props[Op.Ref]), Value);
			int32 Num = Helper.Num();
			Ar << Num;

			if (Op.Flags & CrowdyWireFlags::Bulk)
			{
				Ar.Serialize(Num > 0 ? Helper.GetRawPtr(0) : nullptr, static_cast<int64>(Num) * Op.Size);
				return true;
			}

			for (int32 Element = 0; Element < Num && bWritten; ++Element)
			{
				bWritten = WriteOps(Plan, Index + 1, Op.Last, Ar, Depth, Helper.GetRawPtr(Element));
			}
			return bWritten;
		}

		if (!(Op.Flags & CrowdyWireFlags::NoRemoveCount))
		{
			int32 Removed = 0;
			Ar << Removed;
		}

		if (Op.Kind == ECrowdyWireOpKind::Set)
		{
			FScriptSetHelper Helper(static_cast<const FSetProperty*>(Plan.Props[Op.Ref]), Value);
			int32 Num = Helper.Num();
			Ar << Num;

			for (FScriptSetHelper::FIterator It(Helper); It && bWritten; ++It)
			{
				bWritten = WriteOps(Plan, Index + 1, Op.Last, Ar, Depth, Helper.GetElementPtr(It));
			}
			return bWritten;
		}

		FScriptMapHelper Helper(static_cast<const FMapProperty*>(Plan.Props[Op.Ref]), Value);
		int32 Num = Helper.Num();
		Ar << Num;

		for (FScriptMapHelper::FIterator It(Helper); It && bWritten; ++It)
		{
			bWritten = WriteOps(Plan, Index + 1, Op.Last, Ar, Depth, Helper.GetPairPtr(It));
		}
		return bWritten;
	}

	// Fills in the u32 byte length written as a placeholder at LengthAt with the bytes written since.
	void PatchLength(FArchive& Ar, const int64 LengthAt)
	{
		const int64 BodyEnd = Ar.Tell();
		uint32 Length = static_cast<uint32>(BodyEnd - LengthAt - 4);
		Ar.Seek(LengthAt);
		Ar << Length;
		Ar.Seek(BodyEnd);
	}

	// A u32 byte length, then the ops, so a reader can skip fields appended after the ones it knows.
	bool WriteBody(const FCrowdyWirePlan& Plan, const int32 First, const int32 End, FArchive& Ar, const int32 Depth,
		const uint8* Value)
	{
		const int64 LengthAt = Ar.Tell();
		uint32 Length = 0;
		Ar << Length;

		if (!WriteOps(Plan, First, End, Ar, Depth, Value))
		{
			return false;
		}

		PatchLength(Ar, LengthAt);
		return true;
	}

	void WriteTagName(FArchive& Ar, const FGameplayTag& Tag)
	{
		FString Text = Tag.GetTagName().ToString();
		Ar << Text;
	}

	// Framed like a nested struct of one name, so these bytes are the ones a struct holding only that name writes.
	void WriteTag(FArchive& Ar, const FGameplayTag& Tag)
	{
		const int64 LengthAt = Ar.Tell();
		uint32 Length = 0;
		Ar << Length;
		WriteTagName(Ar, Tag);
		PatchLength(Ar, LengthAt);
	}

	// Only the explicit tags: a receiver rebuilds the parents from its own tag tree.
	void WriteTagContainer(FArchive& Ar, const FGameplayTagContainer& Container)
	{
		const TArray<FGameplayTag>& Tags = Container.GetGameplayTagArray();
		uint32 Count = static_cast<uint32>(Tags.Num());
		Ar << Count;

		for (const FGameplayTag& Tag : Tags)
		{
			WriteTagName(Ar, Tag);
		}
	}

	const FSoftObjectPath& SoftPathAt(const FCrowdyWireOp& Op, const uint8* Value)
	{
		return (Op.Flags & CrowdyWireFlags::SoftPtr) ? reinterpret_cast<const FSoftObjectPtr*>(Value)->GetUniqueID()
			: *reinterpret_cast<const FSoftObjectPath*>(Value);
	}

	// The type travels as its event type id, never as a path, so a receiver only ever builds a type it registered.
	bool WriteInstanced(const FCrowdyWirePlan& Plan, const FCrowdyWireOp& Op, FArchive& Ar, const int32 Depth,
		const uint8* Value)
	{
		const FInstancedStruct& Instance = *reinterpret_cast<const FInstancedStruct*>(Value);
		const UScriptStruct* Struct = Instance.GetScriptStruct();
		FCrowdyTypeID TypeID = CROWDY_INVALID_TYPE_ID;

		if (!Struct || !Instance.GetMemory())
		{
			Ar << TypeID;
			return true;
		}

		const FCrowdyWirePlanRef Inner = CrowdyWirePlan::Find(Struct);
		const int32 Entered = Depth + Op.Size + 1;
		const TCHAR* Problem = !UEventPayloadRegistry::Get()->GetID(Struct, TypeID) ? TEXT("is not a registered event type")
			: !Inner.IsValid() ? TEXT("the wire cannot carry")
			: Entered + Inner->Depth > CrowdyWirePlan::MaxDepth ? TEXT("nests instanced structs too deep") : nullptr;

		if (Problem)
		{
			UE_LOG(LogCrowdyNet, Error, TEXT("[WirePlan] '%s' holds a %s, which %s, so nothing was written."),
				*DescribeField(Plan.Props[Op.Ref]), *Struct->GetName(), Problem);
			return false;
		}

		Ar << TypeID;
		return WriteBody(*Inner, 0, Inner->Ops.Num(), Ar, Entered, Instance.GetMemory());
	}

	bool WriteOp(const FCrowdyWirePlan& Plan, const int32 Index, FArchive& Ar, const int32 Depth, const uint8* Base)
	{
		const FCrowdyWireOp& Op = Plan.Ops[Index];
		const uint8* Value = Base + Op.Offset;

		switch (Op.Kind)
		{
		case ECrowdyWireOpKind::Copy:
			Ar.Serialize(const_cast<uint8*>(Value), Op.Size);
			return true;
		case ECrowdyWireOpKind::Bool:
		{
			uint8 Bit = (*Value & Op.FieldMask) != 0 ? 1 : 0;
			Ar << Bit;
			return true;
		}
		case ECrowdyWireOpKind::Enum:
			WriteEnum(Plan, Op, Ar, Value);
			return true;
		case ECrowdyWireOpKind::String:
			Ar << *const_cast<FString*>(reinterpret_cast<const FString*>(Value));
			return true;
		case ECrowdyWireOpKind::Name:
		{
			FString Text = reinterpret_cast<const FName*>(Value)->ToString();
			Ar << Text;
			return true;
		}
		case ECrowdyWireOpKind::Text:
		{
			FString Text = reinterpret_cast<const FText*>(Value)->ToString();
			Ar << Text;
			return true;
		}
		case ECrowdyWireOpKind::SoftPath:
		{
			FString Text = SoftPathAt(Op, Value).ToString();
			Ar << Text;
			return true;
		}
		case ECrowdyWireOpKind::Struct:
			return WriteBody(Plan, Index + 1, Op.Last, Ar, Depth, Value);
		case ECrowdyWireOpKind::Instanced:
			return WriteInstanced(Plan, Op, Ar, Depth, Value);
		case ECrowdyWireOpKind::Tag:
			WriteTag(Ar, *reinterpret_cast<const FGameplayTag*>(Value));
			return true;
		case ECrowdyWireOpKind::TagContainer:
			WriteTagContainer(Ar, *reinterpret_cast<const FGameplayTagContainer*>(Value));
			return true;
		default:
			return WriteContainer(Plan, Index, Ar, Depth, Value);
		}
	}

	bool WriteOps(const FCrowdyWirePlan& Plan, const int32 First, const int32 End, FArchive& Ar, const int32 Depth,
		const uint8* Base)
	{
		for (int32 Index = First; Index < End; Index = Plan.Ops[Index].Last)
		{
			if (!WriteOp(Plan, Index, Ar, Depth, Base))
			{
				return false;
			}
		}

		return true;
	}

	ECrowdyWireRead ReadCopy(const FCrowdyWirePlan& Plan, const FCrowdyWireOp& Op, FCrowdyWireReader& Reader,
		uint8* Value)
	{
		if (Reader.Left() >= Op.Size)
		{
			FMemory::Memcpy(Value, Reader.Data + Reader.Pos, Op.Size);
			Reader.Pos += Op.Size;
			return ECrowdyWireRead::Ok;
		}

		// The fields that arrived whole are kept, as the property walk keeps them; the rest keep their defaults.
		int32 Fits = 0;
		for (int32 Edge = Op.Ref; Plan.Edges[Edge] <= Reader.Left(); ++Edge)
		{
			Fits = Plan.Edges[Edge];
		}

		FMemory::Memcpy(Value, Reader.Data + Reader.Pos, Fits);
		Reader.Pos += Fits;
		return ECrowdyWireRead::Short;
	}

	ECrowdyWireRead ReadBool(const FCrowdyWireOp& Op, FCrowdyWireReader& Reader, uint8* Value)
	{
		if (Reader.Left() < 1)
		{
			return ECrowdyWireRead::Short;
		}

		const uint8 Bit = Reader.Data[Reader.Pos];
		if (Bit > 1)
		{
			return ECrowdyWireRead::Invalid;
		}

		*Value = (*Value & ~Op.FieldMask) | (Bit ? Op.ByteMask : 0);
		Reader.Pos += 1;
		return ECrowdyWireRead::Ok;
	}

	ECrowdyWireRead ReadEnum(const FCrowdyWirePlan& Plan, const FCrowdyWireOp& Op, FCrowdyWireReader& Reader,
		uint8* Value)
	{
		const FCrowdyWireEnum& Enum = Plan.Enums[Op.Ref];

		if (Op.Flags & CrowdyWireFlags::EnumByValue)
		{
			if (Reader.Left() < Op.Size)
			{
				return ECrowdyWireRead::Short;
			}

			int64 Raw = LoadEnumValue(Reader.Data + Reader.Pos, Op.Size, (Op.Flags & CrowdyWireFlags::EnumSigned) != 0);
			Reader.Pos += Op.Size;
			Raw = (Enum.bFlags || Enum.Values.Contains(Raw)) ? Raw : Enum.MissValue;
			StoreEnumValue(Value, Op.Size, Raw);
			return ECrowdyWireRead::Ok;
		}

		FCrowdyWireChars Chars;
		const ECrowdyWireRead Result = ReadChars(Reader, Chars);
		if (Result != ECrowdyWireRead::Ok)
		{
			return Result;
		}

		const int32 Len = TextLength(Chars);
		if (Enum.bFlags && !(Op.Flags & CrowdyWireFlags::EnumAsByte))
		{
			StoreEnumValue(Value, Op.Size, ParseFlags(Enum, Chars, Len));
			return ECrowdyWireRead::Ok;
		}

		int32 Entry = FindEntry(Enum.Names, Chars, 0, Len);
		Entry = Entry != INDEX_NONE ? Entry : FindEntry(Enum.ShortNames, Chars, 0, Len);
		StoreEnumValue(Value, Op.Size, Entry != INDEX_NONE ? Enum.Values[Entry] : Enum.MissValue);
		return ECrowdyWireRead::Ok;
	}

	// One string no longer than the name table allows, copied into Buffer.
	ECrowdyWireRead ReadNameText(FCrowdyWireReader& Reader, TCHAR (&Buffer)[NAME_SIZE], int32& OutLen)
	{
		FCrowdyWireChars Chars;
		const ECrowdyWireRead Result = ReadChars(Reader, Chars);
		if (Result != ECrowdyWireRead::Ok)
		{
			return Result;
		}

		OutLen = TextLength(Chars);
		if (OutLen > CrowdyNameBudget::MaxNameChars)
		{
			return ECrowdyWireRead::Invalid;
		}

		for (int32 Index = 0; Index < OutLen; ++Index)
		{
			Buffer[Index] = CharAt(Chars, Index);
		}

		return ECrowdyWireRead::Ok;
	}

	ECrowdyWireRead ReadName(FCrowdyWireReader& Reader, FName& OutName)
	{
		TCHAR Buffer[NAME_SIZE];
		int32 Len = 0;
		const ECrowdyWireRead Result = ReadNameText(Reader, Buffer, Len);
		if (Result != ECrowdyWireRead::Ok)
		{
			return Result;
		}

		// A name the budget refuses reads as None; the rest of the payload still decodes.
		CrowdyNameBudget::TryMake(FStringView(Buffer, Len), OutName);
		return ECrowdyWireRead::Ok;
	}

	// Only a tag this process already has, after its redirects: an unknown name reads as no tag and adds nothing.
	ECrowdyWireRead ReadTagName(FCrowdyWireReader& Reader, FGameplayTag& OutTag)
	{
		TCHAR Buffer[NAME_SIZE];
		int32 Len = 0;
		const ECrowdyWireRead Result = ReadNameText(Reader, Buffer, Len);
		if (Result != ECrowdyWireRead::Ok)
		{
			return Result;
		}

		// Every registered tag and redirect is already a name, so a name the table lacks is never made.
		const FName Name(FStringView(Buffer, Len), FNAME_Find);
		OutTag = Name.IsNone() ? FGameplayTag()
			: UGameplayTagsManager::Get().RequestGameplayTag(Name, /*ErrorIfNotFound=*/false);
		return ECrowdyWireRead::Ok;
	}

	ECrowdyWireRead ReadText(FCrowdyWireReader& Reader, FText& OutText)
	{
		FString Text;
		const ECrowdyWireRead Result = CrowdyWirePlan::ReadString(Reader, Text);
		if (Result == ECrowdyWireRead::Ok)
		{
			OutText = FText::FromString(MoveTemp(Text));
		}

		return Result;
	}

	// A count no conforming writer could have produced is invalid; one the remaining bytes cannot hold is short.
	ECrowdyWireRead ReadCount(FCrowdyWireReader& Reader, const int32 MinElementBytes, int32& OutCount)
	{
		if (Reader.Left() < 4)
		{
			return ECrowdyWireRead::Short;
		}

		FMemory::Memcpy(&OutCount, Reader.Data + Reader.Pos, 4);
		Reader.Pos += 4;

		if (OutCount < 0 || OutCount > CrowdyWirePlan::MaxCount)
		{
			return ECrowdyWireRead::Invalid;
		}

		return static_cast<int64>(OutCount) * MinElementBytes > Reader.Left() ? ECrowdyWireRead::Short
			: ECrowdyWireRead::Ok;
	}

	ECrowdyWireRead ReadArray(const FCrowdyWirePlan& Plan, const int32 Index, FCrowdyWireReader& Reader, uint8* Value)
	{
		const FCrowdyWireOp& Op = Plan.Ops[Index];
		int32 Count = 0;
		const ECrowdyWireRead CountRead = ReadCount(Reader, Op.Size, Count);
		if (CountRead != ECrowdyWireRead::Ok)
		{
			return CountRead;
		}

		FScriptArrayHelper Helper(static_cast<const FArrayProperty*>(Plan.Props[Op.Ref]), Value);

		if (Op.Flags & CrowdyWireFlags::Bulk)
		{
			Helper.EmptyAndAddUninitializedValues(Count);
			const int32 Bytes = Count * Op.Size;
			FMemory::Memcpy(Count > 0 ? Helper.GetRawPtr(0) : nullptr, Reader.Data + Reader.Pos, Bytes);
			Reader.Pos += Bytes;
			return ECrowdyWireRead::Ok;
		}

		Helper.EmptyAndAddValues(Count);

		for (int32 Element = 0; Element < Count; ++Element)
		{
			const ECrowdyWireRead Result = ReadOps(Plan, Index + 1, Op.Last, Reader, Helper.GetRawPtr(Element));
			if (Result != ECrowdyWireRead::Ok)
			{
				return Result;
			}
		}

		return ECrowdyWireRead::Ok;
	}

	ECrowdyWireRead ReadRemovedCount(const FCrowdyWireOp& Op, FCrowdyWireReader& Reader)
	{
		if (Op.Flags & CrowdyWireFlags::NoRemoveCount)
		{
			return ECrowdyWireRead::Ok;
		}

		if (Reader.Left() < 4)
		{
			return ECrowdyWireRead::Short;
		}

		int32 Removed = 0;
		FMemory::Memcpy(&Removed, Reader.Data + Reader.Pos, 4);
		Reader.Pos += 4;

		// A full value never removes anything, and a writer of one always says so.
		return Removed == 0 ? ECrowdyWireRead::Ok : ECrowdyWireRead::Invalid;
	}

	// Each element is read into a scratch value and added through the helper, which hashes it and drops a
	// duplicate, so a forged repeat cannot leave two equal keys in one container.
	ECrowdyWireRead ReadSet(const FCrowdyWirePlan& Plan, const int32 Index, FCrowdyWireReader& Reader, uint8* Value)
	{
		const FCrowdyWireOp& Op = Plan.Ops[Index];
		const FSetProperty* SetProp = static_cast<const FSetProperty*>(Plan.Props[Op.Ref]);
		const FProperty* ElementProp = SetProp->ElementProp;

		int32 Count = 0;
		ECrowdyWireRead Result = ReadRemovedCount(Op, Reader);
		Result = Result == ECrowdyWireRead::Ok ? ReadCount(Reader, Op.Size, Count) : Result;
		if (Result != ECrowdyWireRead::Ok)
		{
			return Result;
		}

		FScriptSetHelper Helper(SetProp, Value);
		Helper.EmptyElements(Count);
		FCrowdyWireTemp Element(ElementProp->GetSize(), ElementProp->GetMinAlignment());

		for (int32 Read = 0; Read < Count && Result == ECrowdyWireRead::Ok; ++Read)
		{
			ElementProp->InitializeValue(Element.Memory);
			Result = ReadOps(Plan, Index + 1, Op.Last, Reader, Element.Memory);
			if (Result == ECrowdyWireRead::Ok)
			{
				Helper.AddElement(Element.Memory);
			}
			ElementProp->DestroyValue(Element.Memory);
		}

		return Result;
	}

	ECrowdyWireRead ReadMap(const FCrowdyWirePlan& Plan, const int32 Index, FCrowdyWireReader& Reader, uint8* Value)
	{
		const FCrowdyWireOp& Op = Plan.Ops[Index];
		const FMapProperty* MapProp = static_cast<const FMapProperty*>(Plan.Props[Op.Ref]);
		const FProperty* KeyProp = MapProp->KeyProp;
		const FProperty* ValueProp = MapProp->ValueProp;
		const int32 ValueOffset = ValueProp->GetOffset_ForInternal();

		int32 Count = 0;
		ECrowdyWireRead Result = ReadRemovedCount(Op, Reader);
		Result = Result == ECrowdyWireRead::Ok ? ReadCount(Reader, Op.Size, Count) : Result;
		if (Result != ECrowdyWireRead::Ok)
		{
			return Result;
		}

		FScriptMapHelper Helper(MapProp, Value);
		Helper.EmptyValues(Count);
		FCrowdyWireTemp Pair(ValueOffset + ValueProp->GetSize(),
			FMath::Max(KeyProp->GetMinAlignment(), ValueProp->GetMinAlignment()));

		for (int32 Read = 0; Read < Count && Result == ECrowdyWireRead::Ok; ++Read)
		{
			KeyProp->InitializeValue(Pair.Memory);
			ValueProp->InitializeValue(Pair.Memory + ValueOffset);
			Result = ReadOps(Plan, Index + 1, Op.Last, Reader, Pair.Memory);
			if (Result == ECrowdyWireRead::Ok)
			{
				Helper.AddPair(Pair.Memory, Pair.Memory + ValueOffset);
			}
			KeyProp->DestroyValue(Pair.Memory);
			ValueProp->DestroyValue(Pair.Memory + ValueOffset);
		}

		return Result;
	}

	// Takes a u32 byte length and the bytes it covers as a reader of their own, and moves Reader past them.
	ECrowdyWireRead OpenBody(FCrowdyWireReader& Reader, FCrowdyWireReader& OutBody)
	{
		if (Reader.Left() < 4)
		{
			return ECrowdyWireRead::Short;
		}

		uint32 Length = 0;
		FMemory::Memcpy(&Length, Reader.Data + Reader.Pos, 4);

		if (Length > static_cast<uint32>(Reader.Left() - 4))
		{
			return ECrowdyWireRead::Short;
		}

		OutBody.Data = Reader.Data + Reader.Pos + 4;
		OutBody.Num = static_cast<int32>(Length);
		OutBody.Pos = 0;
		OutBody.Depth = Reader.Depth;
		Reader.Pos += 4 + static_cast<int32>(Length);
		return ECrowdyWireRead::Ok;
	}

	// The fields a newer writer appended past this build's last one are skipped, and a struct an older
	// writer ended early keeps its later fields at their defaults.
	ECrowdyWireRead ReadLengthPrefixed(const FCrowdyWirePlan& Plan, const int32 Index, FCrowdyWireReader& Reader,
		uint8* Value)
	{
		FCrowdyWireReader Fields;
		const ECrowdyWireRead Framed = OpenBody(Reader, Fields);
		if (Framed != ECrowdyWireRead::Ok)
		{
			return Framed;
		}

		return ReadOps(Plan, Index + 1, Plan.Ops[Index].Last, Fields, Value) == ECrowdyWireRead::Invalid
			? ECrowdyWireRead::Invalid : ECrowdyWireRead::Ok;
	}

	ECrowdyWireRead ReadSoftPath(const FCrowdyWireOp& Op, FCrowdyWireReader& Reader, uint8* Value)
	{
		FString Text;
		const ECrowdyWireRead Result = CrowdyWirePlan::ReadString(Reader, Text);
		if (Result != ECrowdyWireRead::Ok)
		{
			return Result;
		}

		FSoftObjectPath Path;
		CrowdyWirePlan::MakeSoftPath(Text, Path);

		if (Op.Flags & CrowdyWireFlags::SoftPtr)
		{
			*reinterpret_cast<FSoftObjectPtr*>(Value) = FSoftObjectPtr(Path);
			return ECrowdyWireRead::Ok;
		}

		*reinterpret_cast<FSoftObjectPath*>(Value) = MoveTemp(Path);
		return ECrowdyWireRead::Ok;
	}

	// The type comes only from this process's event registry, and the instance changes only once its whole
	// body has read, so a refused or forged instance leaves the field as it was.
	ECrowdyWireRead ReadInstanced(const FCrowdyWireOp& Op, FCrowdyWireReader& Reader, uint8* Value)
	{
		if (Reader.Left() < 2)
		{
			return ECrowdyWireRead::Short;
		}

		FCrowdyTypeID TypeID = CROWDY_INVALID_TYPE_ID;
		FMemory::Memcpy(&TypeID, Reader.Data + Reader.Pos, 2);
		Reader.Pos += 2;

		FInstancedStruct& Instance = *reinterpret_cast<FInstancedStruct*>(Value);
		if (TypeID == CROWDY_INVALID_TYPE_ID)
		{
			Instance.Reset();
			return ECrowdyWireRead::Ok;
		}

		const UScriptStruct* Struct = UEventPayloadRegistry::Get()->Resolve(TypeID);
		const FCrowdyWirePlanRef Inner = CrowdyWirePlan::Find(Struct);
		const int32 Entered = Reader.Depth + Op.Size + 1;
		if (!Inner.IsValid() || Entered + Inner->Depth > CrowdyWirePlan::MaxDepth)
		{
			return ECrowdyWireRead::Invalid;
		}

		FCrowdyWireReader Body;
		const ECrowdyWireRead Framed = OpenBody(Reader, Body);
		if (Framed != ECrowdyWireRead::Ok)
		{
			return Framed;
		}

		Body.Depth = Entered;
		FInstancedStruct Decoded;
		Decoded.InitializeAs(Struct);
		if (ReadOps(*Inner, 0, Inner->Ops.Num(), Body, Decoded.GetMutableMemory()) == ECrowdyWireRead::Invalid)
		{
			return ECrowdyWireRead::Invalid;
		}

		Instance = MoveTemp(Decoded);
		return ECrowdyWireRead::Ok;
	}

	// As a nested struct does, a body too short for its name leaves the tag as it was.
	ECrowdyWireRead ReadTag(FCrowdyWireReader& Reader, uint8* Value)
	{
		FCrowdyWireReader Body;
		const ECrowdyWireRead Framed = OpenBody(Reader, Body);
		if (Framed != ECrowdyWireRead::Ok)
		{
			return Framed;
		}

		FGameplayTag Tag;
		const ECrowdyWireRead Result = ReadTagName(Body, Tag);
		if (Result == ECrowdyWireRead::Ok)
		{
			*reinterpret_cast<FGameplayTag*>(Value) = Tag;
		}

		return Result == ECrowdyWireRead::Invalid ? ECrowdyWireRead::Invalid : ECrowdyWireRead::Ok;
	}

	// Built aside and assigned whole, so a refused container leaves the field as it was. AddTag fills the parent
	// tags from this process's tag tree; an unknown tag is dropped.
	ECrowdyWireRead ReadTagContainer(FCrowdyWireReader& Reader, uint8* Value)
	{
		if (Reader.Left() < 4)
		{
			return ECrowdyWireRead::Short;
		}

		uint32 Count = 0;
		FMemory::Memcpy(&Count, Reader.Data + Reader.Pos, 4);
		Reader.Pos += 4;

		// Each name takes at least its 4-byte length.
		if (Count > static_cast<uint32>(CrowdyWirePlan::MaxCount) || static_cast<int64>(Count) * 4 > Reader.Left())
		{
			return ECrowdyWireRead::Invalid;
		}

		FGameplayTagContainer Decoded;
		for (uint32 Index = 0; Index < Count; ++Index)
		{
			FGameplayTag Tag;
			const ECrowdyWireRead Result = ReadTagName(Reader, Tag);
			if (Result != ECrowdyWireRead::Ok)
			{
				return Result;
			}

			if (Tag.IsValid())
			{
				Decoded.AddTag(Tag);
			}
		}

		*reinterpret_cast<FGameplayTagContainer*>(Value) = MoveTemp(Decoded);
		return ECrowdyWireRead::Ok;
	}

	ECrowdyWireRead ReadOp(const FCrowdyWirePlan& Plan, const int32 Index, FCrowdyWireReader& Reader, uint8* Base)
	{
		const FCrowdyWireOp& Op = Plan.Ops[Index];
		uint8* Value = Base + Op.Offset;

		switch (Op.Kind)
		{
		case ECrowdyWireOpKind::Copy:
			return ReadCopy(Plan, Op, Reader, Value);
		case ECrowdyWireOpKind::Bool:
			return ReadBool(Op, Reader, Value);
		case ECrowdyWireOpKind::Enum:
			return ReadEnum(Plan, Op, Reader, Value);
		case ECrowdyWireOpKind::String:
			return CrowdyWirePlan::ReadString(Reader, *reinterpret_cast<FString*>(Value));
		case ECrowdyWireOpKind::Name:
			return ReadName(Reader, *reinterpret_cast<FName*>(Value));
		case ECrowdyWireOpKind::Text:
			return ReadText(Reader, *reinterpret_cast<FText*>(Value));
		case ECrowdyWireOpKind::Array:
			return ReadArray(Plan, Index, Reader, Value);
		case ECrowdyWireOpKind::Set:
			return ReadSet(Plan, Index, Reader, Value);
		case ECrowdyWireOpKind::Map:
			return ReadMap(Plan, Index, Reader, Value);
		case ECrowdyWireOpKind::Struct:
			return ReadLengthPrefixed(Plan, Index, Reader, Value);
		case ECrowdyWireOpKind::SoftPath:
			return ReadSoftPath(Op, Reader, Value);
		case ECrowdyWireOpKind::Instanced:
			return ReadInstanced(Op, Reader, Value);
		case ECrowdyWireOpKind::Tag:
			return ReadTag(Reader, Value);
		case ECrowdyWireOpKind::TagContainer:
			return ReadTagContainer(Reader, Value);
		}

		return ECrowdyWireRead::Invalid;
	}

	ECrowdyWireRead ReadOps(const FCrowdyWirePlan& Plan, const int32 First, const int32 End, FCrowdyWireReader& Reader,
		uint8* Base)
	{
		for (int32 Index = First; Index < End; Index = Plan.Ops[Index].Last)
		{
			const ECrowdyWireRead Result = ReadOp(Plan, Index, Reader, Base);
			if (Result != ECrowdyWireRead::Ok)
			{
				return Result;
			}
		}

		return ECrowdyWireRead::Ok;
	}
}

FCrowdyCopyPlan CrowdyPodCopyPlan::Build(const UScriptStruct* Struct, FString& OutReason)
{
	OutReason.Reset();

	if (!Struct)
	{
		OutReason = TEXT("no struct");
		return FCrowdyCopyPlan();
	}

	// A Blueprint-authored struct is recompiled into the same object: its properties are destroyed and
	// its offsets re-linked in place, and nothing a cache can key on changes. So a plan built for the old
	// layout would still be found and would move bytes at offsets that have moved. It keeps the
	// reflective walk permanently, which reads the property chain afresh on every call.
	if (Struct->IsA<UUserDefinedStruct>())
	{
		OutReason = FString::Printf(
			TEXT("'%s' is a Blueprint-authored struct, whose layout is rebuilt in place with nothing to notice it by"),
			*Struct->GetName());
		return FCrowdyCopyPlan();
	}

	TArray<FCrowdyCopyRun> Runs;
	if (!BuildRuns(Struct, 0, Runs, OutReason))
	{
		return FCrowdyCopyPlan();
	}

	FCrowdyCopyPlan Plan;

	for (const FCrowdyCopyRun& Run : Runs)
	{
		if (Plan.Runs.Num() > 0)
		{
			FCrowdyCopyRun& Last = Plan.Runs.Last();

			// The walk follows the archive's order, so a run starting before the previous one ended means
			// two fields claim the same bytes.
			if (Run.Offset < Last.Offset + Last.Size)
			{
				OutReason = FString::Printf(TEXT("'%s' has two fields that overlap in memory"), *Struct->GetName());
				return FCrowdyCopyPlan();
			}

			// Merge what is already adjacent, so a fully packed struct costs one copy rather than one per
			// field. A normalised bool is not a copy, so it stays a span of its own.
			if (!Last.bNormalisedBool && !Run.bNormalisedBool && Last.Offset + Last.Size == Run.Offset)
			{
				Last.Size += Run.Size;
				Plan.TotalBytes += Run.Size;
				continue;
			}
		}

		Plan.Runs.Add(Run);
		Plan.TotalBytes += Run.Size;
	}

	if (!MatchesReflectiveWalk(Struct, Plan, OutReason))
	{
		return FCrowdyCopyPlan();
	}

	return Plan;
}

bool CrowdyPodCopyPlan::Apply(const FCrowdyCopyPlan& Plan, FArchive& Ar, void* Container)
{
	if (!Plan.IsValid() || Container == nullptr)
	{
		return false;
	}

	// The plan reproduces one archive shape, the plain binary property walk. Anything that makes that
	// walk take a different branch, or reorder the bytes it moves, has to keep the walk.
	if (Ar.IsObjectReferenceCollector() || Ar.ArUseCustomPropertyList || Ar.IsSaveGame() || Ar.IsByteSwapping())
	{
		return false;
	}

	// A payload that ends inside the struct keeps the property walk: the walk stops at the first field
	// that does not fit and leaves that field and every later one at its default, which is a decision
	// made at field boundaries and not at the boundaries of a merged span.
	if (Ar.IsLoading() && Ar.TotalSize() - Ar.Tell() < Plan.TotalBytes)
	{
		return false;
	}

	uint8* const Bytes = static_cast<uint8*>(Container);
	const bool bLoading = Ar.IsLoading();

	for (const FCrowdyCopyRun& Run : Plan.Runs)
	{
		if (!Run.bNormalisedBool)
		{
			Ar.Serialize(Bytes + Run.Offset, Run.Size);
			continue;
		}

		uint8 Value = bLoading ? 0 : (Bytes[Run.Offset] != 0 ? 1 : 0);
		Ar.Serialize(&Value, 1);

		if (bLoading)
		{
			Bytes[Run.Offset] = Value != 0 ? 1 : 0;
		}
	}

	// The archive's own verdict, so a true never means more than the archive is willing to say.
	return !Ar.IsError();
}

const FCrowdyCopyPlan* CrowdyPodCopyPlan::Find(const UScriptStruct* Struct)
{
	if (!Struct)
	{
		return nullptr;
	}

	// Keyed by an object key rather than by the address: a reinstanced struct is a different object at a
	// address the old one may have been freed from, and a stale entry has to miss rather than match.
	const TObjectKey<UScriptStruct> Key(Struct);

	{
		FRWScopeLock ReadLock(PlanCacheLock, SLT_ReadOnly);
		if (const TUniquePtr<FCrowdyCopyPlan>* Existing = PlanCache.Find(Key))
		{
			return (*Existing)->IsValid() ? Existing->Get() : nullptr;
		}
	}

	// Built outside the lock: a walk that probes nested structs is far too long to hold a lock every
	// decode has to take.
	FString Reason;
	FCrowdyCopyPlan Built = Build(Struct, Reason);

	FRWScopeLock WriteLock(PlanCacheLock, SLT_Write);

	if (const TUniquePtr<FCrowdyCopyPlan>* Existing = PlanCache.Find(Key))
	{
		return (*Existing)->IsValid() ? Existing->Get() : nullptr;
	}

	InstallReloadHook();

	UE_CLOG(!Built.IsValid(), LogCrowdyNet, Log,
		TEXT("[PodCopyPlan] '%s' keeps the reflective walk: %s"), *Struct->GetName(), *Reason);

	PlanBuildCount.fetch_add(1, std::memory_order_relaxed);

	const TUniquePtr<FCrowdyCopyPlan>& Added = PlanCache.Add(Key, MakeUnique<FCrowdyCopyPlan>(MoveTemp(Built)));
	return Added->IsValid() ? Added.Get() : nullptr;
}

void CrowdyPodCopyPlan::InvalidateAll()
{
	FRWScopeLock WriteLock(PlanCacheLock, SLT_Write);

	for (TPair<TObjectKey<UScriptStruct>, TUniquePtr<FCrowdyCopyPlan>>& Entry : PlanCache)
	{
		RetiredPlans.Add(MoveTemp(Entry.Value));
	}

	for (TPair<TObjectKey<UScriptStruct>, TUniquePtr<FCrowdyWirePlan>>& Entry : WireStructPlans)
	{
		RetiredWirePlans.Add(MoveTemp(Entry.Value));
	}

	for (TPair<FCrowdyWireListKey, TUniquePtr<FCrowdyWirePlan>>& Entry : WireListPlans)
	{
		RetiredWirePlans.Add(MoveTemp(Entry.Value));
	}

	PlanCache.Reset();
	WireStructPlans.Reset();
	WireListPlans.Reset();
	PlanBuildCount.store(0, std::memory_order_relaxed);
}

#if WITH_DEV_AUTOMATION_TESTS
int32 CrowdyPodCopyPlan::GetBuildCount()
{
	return PlanBuildCount.load(std::memory_order_relaxed);
}

void CrowdyPodCopyPlan::InstallForTests(const UScriptStruct* Struct, FCrowdyCopyPlan Plan)
{
	if (!Struct)
	{
		return;
	}

	const TObjectKey<UScriptStruct> Key(Struct);

	FRWScopeLock WriteLock(PlanCacheLock, SLT_Write);

	if (TUniquePtr<FCrowdyCopyPlan>* Existing = PlanCache.Find(Key))
	{
		RetiredPlans.Add(MoveTemp(*Existing));
	}

	PlanCache.Add(Key, MakeUnique<FCrowdyCopyPlan>(MoveTemp(Plan)));
}
#endif

FCrowdyWirePlanRef CrowdyWirePlan::Find(const UScriptStruct* Struct)
{
	FCrowdyWirePlanRef Ref;

	if (!Struct)
	{
		return Ref;
	}

	const TObjectKey<UScriptStruct> Key(Struct);

	{
		FRWScopeLock ReadLock(PlanCacheLock, SLT_ReadOnly);
		if (const TUniquePtr<FCrowdyWirePlan>* Existing = WireStructPlans.Find(Key))
		{
			Ref.Plan = Existing->Get();
			return Ref;
		}
	}

	TUniquePtr<FCrowdyWirePlan> Built = BuildStructPlan(Struct);
	UE_CLOG(!Built->IsValid(), LogCrowdyNet, Log, TEXT("[WirePlan] '%s' cannot be carried: %s"), *Struct->GetName(),
		*Built->Refusal);

	return KeepPlan(WireStructPlans, Key, MoveTemp(Built));
}

FCrowdyWirePlanRef CrowdyWirePlan::FindForProperties(const UStruct* Owner, const int64 Key, const ECrowdyWireForm Form,
	const TFunctionRef<void(TArray<const FProperty*>&)> GatherProperties)
{
	const FCrowdyWireListKey ListKey{ TObjectKey<UStruct>(Owner), Key, Form };

	if (Owner)
	{
		FRWScopeLock ReadLock(PlanCacheLock, SLT_ReadOnly);
		if (const TUniquePtr<FCrowdyWirePlan>* Existing = WireListPlans.Find(ListKey))
		{
			FCrowdyWirePlanRef Ref;
			Ref.Plan = Existing->Get();
			return Ref;
		}
	}

	TArray<const FProperty*> Properties;
	GatherProperties(Properties);
	TUniquePtr<FCrowdyWirePlan> Built = BuildListPlan(Properties, Form);

	if (!Owner)
	{
		FCrowdyWirePlanRef Ref;
		Ref.Owned = MoveTemp(Built);
		Ref.Plan = Ref.Owned.Get();
		return Ref;
	}

	UE_CLOG(!Built->IsValid(), LogCrowdyNet, Log, TEXT("[WirePlan] '%s' cannot be carried: %s"), *Owner->GetName(),
		*Built->Refusal);

	return KeepPlan(WireListPlans, ListKey, MoveTemp(Built));
}

bool CrowdyWirePlan::CanCarry(const UScriptStruct* Struct, FString& OutReason)
{
	const FCrowdyWirePlanRef Ref = Find(Struct);
	OutReason = Ref.Plan ? Ref->Refusal : FString(TEXT("no struct"));
	return Ref.IsValid();
}

bool CrowdyWirePlan::CanCarry(const FProperty* Property, const ECrowdyWireForm Form, FString& OutReason)
{
	if (!Property)
	{
		OutReason = TEXT("no property");
		return false;
	}

	const TUniquePtr<FCrowdyWirePlan> Plan = BuildListPlan(MakeArrayView(&Property, 1), Form);
	OutReason = Plan->Refusal;
	return Plan->IsValid();
}

ECrowdyWireRead CrowdyWirePlan::ReadAt(const FCrowdyWirePlan& Plan, const int32 First, const int32 End,
	const TConstArrayView<uint8> Bytes, FArchive& Ar, void* Base)
{
	FCrowdyWireReader Reader(Bytes, static_cast<int32>(Ar.Tell()));
	const ECrowdyWireRead Result = Read(Plan, First, End, Reader, Base);
	Ar.Seek(Reader.Pos);
	return Result;
}

bool CrowdyWirePlan::TravelsAsFields(const UScriptStruct* Struct)
{
	return Struct && !Struct->UseNativeSerialization() && !(Struct->StructFlags & STRUCT_Immutable);
}

bool CrowdyWirePlan::StateUsesEngineNetSerialize(const UScriptStruct* Struct)
{
	return HasOwnNetSerialize(Struct) && IsEngineStruct(Struct);
}

bool CrowdyWirePlan::Write(const FCrowdyWirePlan& Plan, const int32 First, const int32 End, FArchive& Ar,
	const void* Base)
{
	if (WriteOps(Plan, First, End, Ar, 0, static_cast<const uint8*>(Base)))
	{
		return true;
	}

	Ar.SetError();
	return false;
}

ECrowdyWireRead CrowdyWirePlan::Read(const FCrowdyWirePlan& Plan, const int32 First, const int32 End,
	FCrowdyWireReader& Reader, void* Base)
{
	return ReadOps(Plan, First, End, Reader, static_cast<uint8*>(Base));
}

ECrowdyWireRead CrowdyWirePlan::ReadString(FCrowdyWireReader& Reader, FString& Out)
{
	FCrowdyWireChars Chars;
	const ECrowdyWireRead Result = ReadChars(Reader, Chars);
	if (Result != ECrowdyWireRead::Ok)
	{
		return Result;
	}

	const int32 Len = TextLength(Chars);
	if (Len == 0)
	{
		Out.Reset();
		return ECrowdyWireRead::Ok;
	}

	auto& Data = Out.GetCharArray();
	Data.SetNumUninitialized(Len + 1, EAllowShrinking::No);

	for (int32 Index = 0; Index < Len; ++Index)
	{
		Data[Index] = CharAt(Chars, Index);
	}

	Data[Len] = TEXT('\0');
	return ECrowdyWireRead::Ok;
}

bool CrowdyWirePlan::MakeSoftPath(const FStringView Text, FSoftObjectPath& Out)
{
	Out.Reset();

	if (Text.IsEmpty() || Text.Equals(TEXT("None"), ESearchCase::CaseSensitive))
	{
		return true;
	}

	// The engine reads a quoted path as a class-qualified export path and parses what is inside; a writer
	// here never produces one. A path not rooted at '/' the engine reads as null anyway.
	int32 Quote = INDEX_NONE;
	if (Text[0] != TEXT('/') || Text.FindChar(TEXT('\''), Quote))
	{
		return false;
	}

	// The two names the engine makes: the package up to the first '.' or ':', and the asset up to the next.
	const auto PrefixBeforeDelimiter = [](const FStringView View)
	{
		int32 Index = 0;
		while (Index < View.Len() && View[Index] != TEXT('.') && View[Index] != TEXT(':'))
		{
			++Index;
		}
		return View.Left(Index);
	};

	const FStringView Package = PrefixBeforeDelimiter(Text);
	const FStringView Asset = PrefixBeforeDelimiter(Text.RightChop(Package.Len() + 1));
	if (!CrowdyNameBudget::Admit(Package) || !CrowdyNameBudget::Admit(Asset))
	{
		return false;
	}

	Out = FSoftObjectPath(Text);
	return true;
}
