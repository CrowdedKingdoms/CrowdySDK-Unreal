#include "Assets/CrowdyMassAnimSet.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceTransformProviderData.h"
#include "Animation/BlendSpace.h"
#include "Fragments/CrowdyMassAnimFragments.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace CrowdyMassAnimLayersTests
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	// The engine declares these arrays without a setter.
	template<typename EntryType>
	TArray<EntryType>& ArrayOf(UObject& Object, const TCHAR* PropertyName)
	{
		FArrayProperty* Property = FindFProperty<FArrayProperty>(Object.GetClass(), PropertyName);
		check(Property);
		return *Property->ContainerPtrToValuePtr<TArray<EntryType>>(&Object);
	}

	// Two clips, a blend space over both, an additive clip, and a bank with one base, two override and one additive layer.
	struct FFixture
	{
		static void AllowAdditive(const bool bAllow)
		{
			IConsoleManager::Get().FindConsoleVariable(TEXT("crowdy.mass.anim.additivelayers"))->Set(bAllow);
		}

		~FFixture() { AllowAdditive(false); }

		UAnimSequence* Idle = NewObject<UAnimSequence>(GetTransientPackage(), NAME_None, RF_Transient);
		UAnimSequence* Walk = NewObject<UAnimSequence>(GetTransientPackage(), NAME_None, RF_Transient);
		UAnimSequence* Wave = NewObject<UAnimSequence>(GetTransientPackage(), NAME_None, RF_Transient);
		UAnimSequence* Breathe = NewObject<UAnimSequence>(GetTransientPackage(), NAME_None, RF_Transient);
		UBlendSpace* Move = NewObject<UBlendSpace>(GetTransientPackage(), NAME_None, RF_Transient);
		UAnimSequenceTransformProviderData* Bank = NewObject<UAnimSequenceTransformProviderData>(GetTransientPackage(), NAME_None, RF_Transient);
		UCrowdyMassAnimSet* AnimSet = NewObject<UCrowdyMassAnimSet>(GetTransientPackage(), NAME_None, RF_Transient);

		static constexpr int32 MoveLayer = 1;
		static constexpr int32 ArmLayer = 2;
		static constexpr int32 AdditiveLayer = 3;

		FFixture()
		{
			AllowAdditive(true);
			Breathe->AdditiveAnimType = AAT_LocalSpaceBase;
			Breathe->RefPoseType = ABPT_RefPose;

			TArray<FBlendSample>& Samples = ArrayOf<FBlendSample>(*Move, TEXT("SampleData"));
			Samples.AddDefaulted_GetRef().Animation = Idle;
			Samples.AddDefaulted_GetRef().Animation = Walk;

			for (UAnimSequence* Clip : {Idle, Walk, Wave, Wave, Breathe})
			{
				ArrayOf<FAnimSequenceTransformProviderSequence>(*Bank, TEXT("Sequences")).AddDefaulted_GetRef().Sequence = Clip;
			}
			ArrayOf<FAnimSequenceTransformProviderBlendSpace>(*Bank, TEXT("BlendSpaces")).AddDefaulted_GetRef().BlendSpace = Move;

			TArray<FAnimSequenceTransformProviderLayer>& Layers = ArrayOf<FAnimSequenceTransformProviderLayer>(*Bank, TEXT("Layers"));
			Layers.SetNum(4);
			Layers[AdditiveLayer].BlendMode = EAnimSequenceTransformProviderLayerBlendMode::Additive;

			FCrowdyMassGaitEntry& Gait = AnimSet->Gaits.AddDefaulted_GetRef();
			Gait.GaitName = TEXT("Idle");
			Gait.Sequence = Idle;

			FCrowdyMassActionEntry& Action = AnimSet->Actions.AddDefaulted_GetRef();
			Action.ActionName = TEXT("Wave");
			Action.PrimaryIndex = 2;
			Action.AlternateIndex = 3;
			Action.Layer = ArmLayer;

			FCrowdyMassBlendLayerEntry& Blend = AnimSet->BlendLayers.AddDefaulted_GetRef();
			Blend.BlendSpace = Move;
			Blend.Layer = MoveLayer;

			FCrowdyMassLoopLayerEntry& Loop = AnimSet->LoopLayers.AddDefaulted_GetRef();
			Loop.Sequence = Breathe;
			Loop.Layer = AdditiveLayer;
			Loop.Weight = 0.5f;
		}

		FCrowdyMassResolvedAnimSet Resolve() const
		{
			TArray<UAnimSequence*> Clips;
			for (const FAnimSequenceTransformProviderSequence& Entry : Bank->GetSequences())
			{
				Clips.Add(Entry.Sequence);
			}
			FCrowdyMassResolvedAnimSet Resolved;
			Resolved.Build(AnimSet, Clips);
			Resolved.BuildLayers(*AnimSet, *Bank);
			return Resolved;
		}

		TArray<FString> Problems() const
		{
			TArray<FString> Found;
			AnimSet->ForEachLayerProblem(*Bank, [&Found](const FString& Problem) { Found.Add(Problem); });
			return Found;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyMassLayerInputsTest, "CrowdySDK.Mass.LayerBlendInputs", CrowdyMassAnimLayersTests::Flags)
bool FCrowdyMassLayerInputsTest::RunTest(const FString& Parameters)
{
	FCrowdyMassLayerMotion Motion;
	Motion.LocalVelocity = FVector2f(0.0f, 200.0f);
	Motion.Speed = 210.0f;
	Motion.TurnRate = -45.0f;

	TestEqual(TEXT("speed is the speed the gaits use"), ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::Speed, Motion), 210.0f);
	TestEqual(TEXT("moving to the right reads 90 degrees"), ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::Direction, Motion), 90.0f, 0.01f);
	TestEqual(TEXT("and no forward speed"), ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::ForwardSpeed, Motion), 0.0f);
	TestEqual(TEXT("and all of it as right speed"), ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::RightSpeed, Motion), 200.0f);
	TestEqual(TEXT("the turn rate keeps its sign"), ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::TurnRate, Motion), -45.0f);
	TestEqual(TEXT("an unused axis stays at zero"), ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::None, Motion), 0.0f);

	const FVector2f Tolerance(3.6f, 6.0f);
	TestTrue(TEXT("a blend is left alone while it is close"), HoldsCrowdyMassBlend(FVector2f(10.0f, 300.0f), FVector2f(13.0f, 295.0f), Tolerance));
	TestFalse(TEXT("but not once the first axis moved"), HoldsCrowdyMassBlend(FVector2f(10.0f, 300.0f), FVector2f(14.0f, 300.0f), Tolerance));
	TestFalse(TEXT("or the second"), HoldsCrowdyMassBlend(FVector2f(10.0f, 300.0f), FVector2f(10.0f, 293.0f), Tolerance));

	Motion.LocalVelocity = FVector2f(200.0f, 0.0f);
	const float Full = ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::Direction, Motion);
	Motion.LocalVelocity *= 0.1f;
	TestEqual(TEXT("slowing down does not turn the direction"), ReadCrowdyMassBlendInput(ECrowdyMassBlendInput::Direction, Motion), Full);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyMassLayerWeightsTest, "CrowdySDK.Mass.LayerWeights", CrowdyMassAnimLayersTests::Flags)
bool FCrowdyMassLayerWeightsTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("half the blend time is half the weight"), AdvanceCrowdyMassLayerWeight(0.0f, 1.0f, 0.1f, 0.2f), 0.5f);
	TestEqual(TEXT("it never passes its target"), AdvanceCrowdyMassLayerWeight(0.9f, 1.0f, 0.1f, 0.2f), 1.0f);
	TestEqual(TEXT("fading out runs at the same rate"), AdvanceCrowdyMassLayerWeight(1.0f, 0.0f, 0.1f, 0.2f), 0.5f);
	TestEqual(TEXT("no blend time jumps to the target"), AdvanceCrowdyMassLayerWeight(0.0f, 1.0f, 0.01f, 0.0f), 1.0f);

	TestEqual(TEXT("an action that has just started shows"), GetCrowdyMassLayeredActionTarget(0.0f, 1.0f, 0.2f), 1.0f);
	TestEqual(TEXT("it shows until its fade begins"), GetCrowdyMassLayeredActionTarget(0.79f, 1.0f, 0.2f), 1.0f);
	TestEqual(TEXT("and fades over its last moments"), GetCrowdyMassLayeredActionTarget(0.81f, 1.0f, 0.2f), 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyMassLayerResolveTest, "CrowdySDK.Mass.LayersResolveAgainstTheBank", CrowdyMassAnimLayersTests::Flags)
bool FCrowdyMassLayerResolveTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyMassAnimLayersTests;
	FFixture Fixture;
	FCrowdyMassResolvedAnimSet Resolved = Fixture.Resolve();
	if (!TestEqual(TEXT("one entry per bank layer"), Resolved.ResolvedLayers.Num(), 4))
	{
		return false;
	}

	TestTrue(TEXT("layer 0 is left to the gaits, poses and whole-body actions"), Resolved.ResolvedLayers[0].Use == ECrowdyMassLayerUse::Unused);
	TestTrue(TEXT("the blend space takes its layer"), Resolved.ResolvedLayers[FFixture::MoveLayer].Use == ECrowdyMassLayerUse::BlendSpace);
	TestEqual(TEXT("by its place in the bank's blend spaces"), Resolved.ResolvedLayers[FFixture::MoveLayer].BankIndex, 0);
	TestTrue(TEXT("the action takes its layer"), Resolved.ResolvedLayers[FFixture::ArmLayer].Use == ECrowdyMassLayerUse::Actions);
	TestEqual(TEXT("and the row knows it"), Resolved.ResolvedActions[0].Layer, FFixture::ArmLayer);
	Resolved.ResolvedActions[0].DurationSeconds = 0.2f;
	Resolved.BuildLayers(*Fixture.AnimSet, *Fixture.Bank);
	TestEqual(TEXT("a short clip fades faster, so it still reaches full strength"), Resolved.ResolvedActions[0].BlendSeconds, 0.05f);
	TestTrue(TEXT("the loop takes its layer"), Resolved.ResolvedLayers[FFixture::AdditiveLayer].Use == ECrowdyMassLayerUse::Loop);
	TestEqual(TEXT("by its clip's slot"), Resolved.ResolvedLayers[FFixture::AdditiveLayer].BankIndex, 4);
	TestEqual(TEXT("at its authored weight"), Resolved.ResolvedLayers[FFixture::AdditiveLayer].Weight, 0.5f);
	TestEqual(TEXT("an additive layer rests on an additive clip"), Resolved.ResolvedLayers[FFixture::AdditiveLayer].IdleBankIndex, 4);
	TestEqual(TEXT("and an override layer on an ordinary one"), Resolved.ResolvedLayers[FFixture::ArmLayer].IdleBankIndex, 0);
	TestEqual(TEXT("a good set has nothing to report"), Fixture.Problems().Num(), 0);

	const uint32 HashBefore = Resolved.BankLayersHash;
	ArrayOf<FAnimSequenceTransformProviderLayer>(*Fixture.Bank, TEXT("Layers"))[FFixture::ArmLayer].BlendMode = EAnimSequenceTransformProviderLayerBlendMode::Additive;
	TestNotEqual(TEXT("changing a layer's blend mode makes the table stale"), FCrowdyMassResolvedAnimSet::HashBankLayers(*Fixture.Bank), HashBefore);

	Resolved = Fixture.Resolve();
	TestEqual(TEXT("an action its layer cannot play falls back to the whole body"), Resolved.ResolvedActions[0].Layer, 0);
	TestEqual(TEXT("and still resolves there"), Resolved.ResolvedActions[0].PrimaryBankIndex, 2);
	TestEqual(TEXT("and is reported"), Fixture.Problems().Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyMassAdditiveLayerRefusedTest, "CrowdySDK.Mass.AdditiveLayersAreRefusedByDefault", CrowdyMassAnimLayersTests::Flags)
bool FCrowdyMassAdditiveLayerRefusedTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyMassAnimLayersTests;
	FFixture Fixture;
	const uint32 AllowedHash = FCrowdyMassResolvedAnimSet::HashBankLayers(*Fixture.Bank);
	FFixture::AllowAdditive(false);

	FCrowdyMassActionEntry& Flinch = Fixture.AnimSet->Actions.AddDefaulted_GetRef();
	Flinch.ActionName = TEXT("Flinch");
	Flinch.PrimaryIndex = 4;
	Flinch.Layer = FFixture::AdditiveLayer;
	const FCrowdyMassResolvedAnimSet Resolved = Fixture.Resolve();

	TestTrue(TEXT("a loop on an additive layer is not played"), Resolved.ResolvedLayers[FFixture::AdditiveLayer].Use == ECrowdyMassLayerUse::Unused);
	TestEqual(TEXT("nor an additive action, on its layer or the whole body"), Resolved.ResolvedActions[1].PrimaryBankIndex, static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("the other layers are not affected"), Resolved.ResolvedActions[0].Layer, FFixture::ArmLayer);
	TestTrue(TEXT("the reason is reported"), Fixture.Problems().ContainsByPredicate([](const FString& Problem) { return Problem.Contains(TEXT("which is additive")); }));
	TestNotEqual(TEXT("allowing additive layers makes the table stale"), Resolved.BankLayersHash, AllowedHash);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyMassLayerProblemsTest, "CrowdySDK.Mass.LayerProblemsAreReportedAndNotPlayed", CrowdyMassAnimLayersTests::Flags)
bool FCrowdyMassLayerProblemsTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyMassAnimLayersTests;
	{
		FFixture Fixture;
		ArrayOf<FBlendSample>(*Fixture.Move, TEXT("SampleData")).AddDefaulted_GetRef().Animation = NewObject<UAnimSequence>(GetTransientPackage(), NAME_None, RF_Transient);
		TestTrue(TEXT("a blend space sampling a clip the bank lacks is not played"),
			Fixture.Resolve().ResolvedLayers[FFixture::MoveLayer].Use == ECrowdyMassLayerUse::Unused);
		TestEqual(TEXT("and is reported"), Fixture.Problems().Num(), 1);
	}
	{
		FFixture Fixture;
		Fixture.AnimSet->LoopLayers[0].Layer = 9;
		TestEqual(TEXT("a layer the bank lacks is reported"), Fixture.Problems().Num(), 1);
		TestTrue(TEXT("and nothing takes its place"), Fixture.Resolve().ResolvedLayers[FFixture::AdditiveLayer].Use == ECrowdyMassLayerUse::Unused);
	}
	{
		FFixture Fixture;
		Fixture.AnimSet->Actions[0].Layer = FFixture::MoveLayer;
		TestEqual(TEXT("two uses of one layer are reported"), Fixture.Problems().Num(), 1);
		const FCrowdyMassResolvedAnimSet Resolved = Fixture.Resolve();
		TestTrue(TEXT("the blend space keeps the layer"), Resolved.ResolvedLayers[FFixture::MoveLayer].Use == ECrowdyMassLayerUse::BlendSpace);
		TestEqual(TEXT("and the action plays on the whole body"), Resolved.ResolvedActions[0].Layer, 0);
	}
	{
		FFixture Fixture;
		Fixture.AnimSet->BlendLayers[0].Layer = FFixture::ArmLayer;
		Fixture.AnimSet->Actions[0].Layer = FFixture::MoveLayer;
		TestEqual(TEXT("an action under an unmasked blend space is reported"), Fixture.Problems().Num(), 1);
	}
	{
		FFixture Fixture;
		ArrayOf<FAnimSequenceTransformProviderLayer>(*Fixture.Bank, TEXT("Layers"))[FFixture::AdditiveLayer].BlendMode = EAnimSequenceTransformProviderLayerBlendMode::Override;
		Fixture.AnimSet->LoopLayers[0].Sequence = Fixture.Idle;
		TestEqual(TEXT("an action under a half-strength loop still shows"), Fixture.Problems().FilterByPredicate([](const FString& Problem) { return Problem.Contains(TEXT("looping clip")); }).Num(), 0);
		Fixture.AnimSet->LoopLayers[0].Weight = 1.0f;
		TestTrue(TEXT("and one under a full-strength loop is reported"), Fixture.Problems().ContainsByPredicate([](const FString& Problem) { return Problem.Contains(TEXT("action Wave")) && Problem.Contains(TEXT("looping clip")); }));
	}
	{
		FFixture Fixture;
		Fixture.AnimSet->LoopLayers[0].Layer = 0;
		TestEqual(TEXT("a loop on layer 0 is reported"), Fixture.Problems().Num(), 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyMassLayerComposeTest, "CrowdySDK.Mass.LayeredActionKeepsTheBodyMoving", CrowdyMassAnimLayersTests::Flags)
bool FCrowdyMassLayerComposeTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyMassAnimLayersTests;
	FFixture Fixture;
	FCrowdyMassPoseEntry& Pose = Fixture.AnimSet->Poses.AddDefaulted_GetRef();
	Pose.PoseName = TEXT("Dead");
	Pose.Sequence = Fixture.Walk;
	Pose.Rank = ECrowdyMassPoseRank::AboveActions;
	const FCrowdyMassResolvedAnimSet Resolved = Fixture.Resolve();

	FCrowdyMassAnimStateFragment AnimState;
	AnimState.Gait = 1;
	FCrowdyMassActionFragment ActionState;
	ActionState.ActionId = 1;
	ActionState.Serial = 1;

	const FCrowdyMassComposedAnimation Moving = ComposeCrowdyMassAnimation(AnimState, ActionState, 0, Resolved, 0.2f);
	TestEqual(TEXT("the body keeps its gait"), Moving.BankIndex, 0);
	TestTrue(TEXT("so blended layers keep showing"), Moving.bIsLocomotion);
	TestFalse(TEXT("the pushed animation is not the action"), Moving.bIsAction);
	TestSamePtr(TEXT("and the action is handed over for its own layer"), Moving.LayeredAction, &Resolved.ResolvedActions[0]);

	const FCrowdyMassComposedAnimation Dead = ComposeCrowdyMassAnimation(AnimState, ActionState, 1, Resolved, 0.2f);
	TestEqual(TEXT("a pose above actions takes the body"), Dead.BankIndex, 1);
	TestNull(TEXT("and hides the layered action"), Dead.LayeredAction);
	TestFalse(TEXT("and the blended layers"), Dead.bIsLocomotion);
	TestTrue(TEXT("and the loops"), Dead.bIsAboveActionsPose);
	return true;
}

#if WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyMassLayerSyncTest, "CrowdySDK.Mass.BankSyncAddsWhatLayersPlay", CrowdyMassAnimLayersTests::Flags)
bool FCrowdyMassLayerSyncTest::RunTest(const FString& Parameters)
{
	using namespace CrowdyMassAnimLayersTests;
	FFixture Fixture;
	Fixture.AnimSet->Actions.Reset();

	FCrowdyMassActionBankSync Sync;
	Fixture.AnimSet->ComputeActionBankSync({}, Sync);
	Fixture.AnimSet->ComputeLayerBankSync({}, nullptr, Sync);
	TestEqual(TEXT("the loop and both samples are added once each"), Sync.Bank.Num(), 3);
	TestEqual(TEXT("and the blend space"), Sync.BlendSpaces.Num(), 1);
	TestTrue(TEXT("so there is work to do"), Sync.HasWork());

	FCrowdyMassActionBankSync Again;
	Fixture.AnimSet->ComputeActionBankSync(Sync.Bank, Again);
	Fixture.AnimSet->ComputeLayerBankSync(Sync.BlendSpaces, nullptr, Again);
	TestFalse(TEXT("a second run adds nothing"), Again.HasWork());

	FCrowdyMassActionEntry& Action = Fixture.AnimSet->Actions.AddDefaulted_GetRef();
	Action.ActionName = TEXT("Wave");
	Action.Sequence = Fixture.Wave;
	Action.PrimaryIndex = Action.AlternateIndex = 5;
	TArray<FAnimSequenceTransformProviderSequence> MirroredBank;
	MirroredBank.SetNum(1);
	MirroredBank[0].Sequence = Fixture.Wave;
	MirroredBank[0].bMirrored = true;
	FCrowdyMassActionBankSync Beside;
	Fixture.AnimSet->ComputeActionBankSync(MirroredBank, Beside);
	TestEqual(TEXT("an action does not borrow a blend space's mirrored slot"), Beside.Pairs[0].Key, 1);

	ArrayOf<FBlendSample>(*Fixture.Move, TEXT("SampleData"))[1].bMirror = true;
	FCrowdyMassActionBankSync Mirrored;
	Fixture.AnimSet->ComputeActionBankSync({}, Mirrored);
	Fixture.AnimSet->ComputeLayerBankSync({}, nullptr, Mirrored);
	TestEqual(TEXT("a blend space the bank cannot mirror is not added"), Mirrored.BlendSpaces.Num(), 0);
	TestEqual(TEXT("and is named"), Mirrored.RefusedBlendSpaces.Num(), 1);
	TestTrue(TEXT("a bank that lists it anyway is reported"), Fixture.Problems().ContainsByPredicate([](const FString& Problem) { return Problem.Contains(TEXT("Mirror Data Table")); }));
	return true;
}
#endif

#endif
