#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/AudioComponent.h"
#include "Core/CrowdySDKBridgeSubsystem.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceDeveloperSettings.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceMic.h"
#include "Misc/ScopeExit.h"
#include "Sound/AudioBus.h"
#include "Sound/SoundAttenuation.h"
#include "Core/Audio/VoiceChat/CrowdyVoicePlayback.h"
#include "Core/Audio/VoiceChat/CrowdyVoiceSettings.h"
#include "Core/Audio/VoiceChat/VoiceChatSubsystem.h"
#include "CrowdyCppVoice.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformTime.h"
#include "Messages/Communication/FClientAudioNotification.h"
#include "Subsystem/CrowdyGameSession.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#include <limits>

namespace
{
	constexpr EAutomationTestFlags CrowdyVoiceTestFlags =
		EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter;

	struct FCrowdyVoiceTestDeviceCounts
	{
		int32 Opens = 0;
		int32 Closes = 0;
		/** The device each open asked for, empty for the default. */
		TArray<FString> OpenedIds;
		/** The named microphones that are plugged in; the default always is. */
		TSet<FString> Present;
	};

	/** Opens at 48 kHz without hardware; the test feeds the sink itself. */
	class FCrowdyVoiceTestMicDevice final : public ICrowdyVoiceMicDevice
	{
	public:
		explicit FCrowdyVoiceTestMicDevice(FCrowdyVoiceTestDeviceCounts& InCounts)
			: Counts(InCounts)
		{
		}

		virtual ECrowdyVoiceMicOpen Open(const FCrowdyVoiceCaptureSinkRef& Sink, const FString& DeviceId) override
		{
			++Counts.Opens;
			Counts.OpenedIds.Add(DeviceId);
			if (!DeviceId.IsEmpty() && !Counts.Present.Contains(DeviceId))
			{
				return ECrowdyVoiceMicOpen::NoDevice;
			}
			return Sink->Configure(FCrowdyVoiceCaptureSink::OutputSampleRate)
				? ECrowdyVoiceMicOpen::Opened
				: ECrowdyVoiceMicOpen::Failed;
		}

		virtual void Close() override
		{
			++Counts.Closes;
		}

	private:
		FCrowdyVoiceTestDeviceCounts& Counts;
	};

	struct FCrowdyVoiceTestFrame
	{
		TArray<int16> Samples;
		bool bLast = false;
	};

	/** Records what the mic sends, and a one-letter trace: F a frame, L a last frame, S a skipped frame. */
	class FCrowdyVoiceTestFrameSink final : public ICrowdyVoiceFrameSink
	{
	public:
		virtual void SendFrame(const TConstArrayView<int16> Frame, const bool bLast) override
		{
			Frames.Add({ TArray<int16>(Frame.GetData(), Frame.Num()), bLast });
			Trace += bLast ? TEXT("L") : TEXT("F");
		}

		virtual void SkipFrames(const int32 Count) override
		{
			Skipped += Count;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				Trace += TEXT("S");
			}
		}

		TArray<FCrowdyVoiceTestFrame> Frames;
		FString Trace;
		int32 Skipped = 0;
	};

	/** The Index-th sample of a run of distinct values loud enough to pass the silence gate. */
	int16 CrowdyVoiceTestRampValue(const int32 Index)
	{
		return static_cast<int16>(Index % 2000 - 1000);
	}

	void CrowdyVoiceTestWriteRamp(const FCrowdyVoiceMic& Mic, const int32 First, const int32 Num)
	{
		TArray<float> Samples;
		Samples.SetNumUninitialized(Num);
		for (int32 Index = 0; Index < Num; ++Index)
		{
			Samples[Index] = CrowdyVoiceTestRampValue(First + Index) / 32767.0f;
		}
		Mic.GetSink()->Write(Samples.GetData(), Num, 1, FCrowdyVoiceCaptureSink::OutputSampleRate);
	}

	void CrowdyVoiceTestWriteSilence(const FCrowdyVoiceMic& Mic, const int32 Num)
	{
		TArray<float> Samples;
		Samples.SetNumZeroed(Num);
		Mic.GetSink()->Write(Samples.GetData(), Num, 1, FCrowdyVoiceCaptureSink::OutputSampleRate);
	}

	/** Records what playback asked of the engine, in order. */
	class FCrowdyVoiceTestOutput final : public ICrowdyVoiceSpeakerOutput
	{
	public:
		virtual void OpenSpeaker(const FString& SpeakerKey, const int32 SampleRate) override
		{
			Calls.Add(FString::Printf(TEXT("open %s %d"), *SpeakerKey, SampleRate));
		}

		virtual void PlaySpeaker(const FString& SpeakerKey, const TConstArrayView<int16> Pcm) override
		{
			Calls.Add(FString::Printf(TEXT("play %s %d"), *SpeakerKey, Pcm.Num()));
		}

		virtual void CloseSpeaker(const FString& SpeakerKey) override
		{
			Calls.Add(FString::Printf(TEXT("close %s"), *SpeakerKey));
		}

		virtual void SpeakerTalking(const FString& SpeakerKey, const bool bTalking) override
		{
			Calls.Add(FString::Printf(TEXT("talk %s %d"), *SpeakerKey, bTalking ? 1 : 0));
		}

		TArray<FString> Calls;
	};

	FCrowdyCppVoicePlayout CrowdyVoiceTestPlayout(const TCHAR* SpeakerKey, const bool bSpurtStart, const bool bSpurtEnd,
		const bool bConcealed, const int32 SampleRate = 48000)
	{
		FCrowdyCppVoicePlayout Playout;
		Playout.SpeakerKey = SpeakerKey;
		Playout.SampleRate = SampleRate;
		Playout.Pcm.Init(5, SampleRate / 50);
		Playout.bSpurtStart = bSpurtStart;
		Playout.bSpurtEnd = bSpurtEnd;
		Playout.bConcealed = bConcealed;
		return Playout;
	}

	TArray<uint8> CrowdyVoiceTestPacket(FAutomationTestBase& Test)
	{
		FCrowdyCppVoiceEncoder Encoder;
		TArray<int16> Silence;
		Silence.SetNumZeroed(FCrowdyCppVoiceEncoder::FrameSamples);
		TArray<uint8> Packet;
		Test.TestTrue(TEXT("a frame encodes"), Encoder.IsValid() && Encoder.Encode(Silence, false, Packet));
		return Packet;
	}

	/** Stands in for a map's voice chat when settings are applied to it. */
	struct FCrowdyVoiceTestVoiceChat
	{
		void SetStreamTimeoutThreshold(const float Seconds) { Calls.Add(FString::Printf(TEXT("timeout %.1f"), Seconds)); }
		void SetDistance(const int32 Chunks) { Calls.Add(FString::Printf(TEXT("distance %d"), Chunks)); }
		void SetOwnerEcho(const bool bEnable) { Calls.Add(FString::Printf(TEXT("echo %d"), bEnable ? 1 : 0)); }
		void PlayVoiceChat() { Calls.Add(TEXT("play")); }
		void MuteVoiceChat() { Calls.Add(TEXT("mute")); }
		void StartVoiceChat() { Calls.Add(TEXT("start")); }
		void SetUserMuted(const int64 UserId, const bool bMuted) { Calls.Add(FString::Printf(TEXT("mute user %lld %d"), UserId, bMuted ? 1 : 0)); }
		void SetUserSpatialMuted(const int64 UserId, const bool bMuted) { Calls.Add(FString::Printf(TEXT("spatial mute user %lld %d"), UserId, bMuted ? 1 : 0)); }
		void SetUserVolume(const int64 UserId, const float Volume) { Calls.Add(FString::Printf(TEXT("volume user %lld %.2f"), UserId, Volume)); }
		void SetChannelVoice(const int64 ChannelId, const bool bOn, const ECrowdyChannelVoiceMode Mode)
		{
			Calls.Add(FString::Printf(TEXT("channel voice %lld %d %s"), ChannelId, bOn ? 1 : 0, Mode == ECrowdyChannelVoiceMode::Talk ? TEXT("talk") : TEXT("listen")));
		}
		void SetChannelMuted(const int64 ChannelId, const bool bMuted) { Calls.Add(FString::Printf(TEXT("mute channel %lld %d"), ChannelId, bMuted ? 1 : 0)); }
		void SetChannelVolume(const int64 ChannelId, const float Volume) { Calls.Add(FString::Printf(TEXT("volume channel %lld %.2f"), ChannelId, Volume)); }
		void SetChannelBusSend(const int64 ChannelId, UAudioBus* Bus, const float SendLevel, const bool bOutputToBusOnly)
		{
			Calls.Add(FString::Printf(TEXT("bus send %lld %s %.2f %d"), ChannelId, Bus ? *Bus->GetName() : TEXT("none"), SendLevel, bOutputToBusOnly ? 1 : 0));
		}
		void SetSpatialVoiceEnabled(const bool bEnabled) { Calls.Add(FString::Printf(TEXT("spatial %d"), bEnabled ? 1 : 0)); }
		void SetPlaybackVolume(const float Volume) { Calls.Add(FString::Printf(TEXT("playback volume %.2f"), Volume)); }
		void SetInputDevice(const FString& DeviceId) { Calls.Add(FString::Printf(TEXT("input device %s"), *DeviceId)); }

		TArray<FString> Calls;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicStartTwiceTest,
	"CrowdySDK.CrowdyVoice.MicStartTwiceIsNoOp", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicStartTwiceTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	Mic.Start(0);
	TestEqual(TEXT("the first start opens the device"), Counts.Opens, 1);
	TestEqual(TEXT("an open device is starting until audio arrives"), Mic.GetState(), ECrowdyVoiceMicState::Starting);

	Mic.Start(10);
	TestEqual(TEXT("a second start while starting opens nothing"), Counts.Opens, 1);
	TestEqual(TEXT("and closes nothing"), Counts.Closes, 0);

	CrowdyVoiceTestWriteRamp(Mic, 0, 100);
	Mic.Pump(20);
	TestEqual(TEXT("the first audio means capturing"), Mic.GetState(), ECrowdyVoiceMicState::Capturing);

	Mic.Start(30);
	TestEqual(TEXT("a start while capturing opens nothing"), Counts.Opens, 1);
	TestEqual(TEXT("and leaves it capturing"), Mic.GetState(), ECrowdyVoiceMicState::Capturing);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicStopWhenOffTest,
	"CrowdySDK.CrowdyVoice.MicStopWhenOffIsNoOp", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicStopWhenOffTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	Mic.Stop();

	TestTrue(TEXT("stop while off sends and skips nothing"), Out.Trace.IsEmpty());
	TestEqual(TEXT("stop while off touches no device"), Counts.Closes, 0);
	TestEqual(TEXT("stop while off stays off"), Mic.GetState(), ECrowdyVoiceMicState::Off);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicStopSendsLastTest,
	"CrowdySDK.CrowdyVoice.MicStopSendsLastFrame", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicStopSendsLastTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	Mic.Start(0);
	CrowdyVoiceTestWriteRamp(Mic, 0, 1000);
	Mic.Pump(20);
	if (!TestEqual(TEXT("one whole frame is sent while talking"), Out.Frames.Num(), 1))
	{
		return false;
	}
	TestFalse(TEXT("a frame sent while talking is not the last"), Out.Frames[0].bLast);

	Mic.Stop();
	if (!TestEqual(TEXT("stop sends what is left as one more frame"), Out.Frames.Num(), 2))
	{
		return false;
	}
	TestTrue(TEXT("the frame stop sends is flagged last"), Out.Frames[1].bLast);
	TestEqual(TEXT("it is a whole frame"), Out.Frames[1].Samples.Num(), FCrowdyVoiceMic::FrameSamples);
	TestEqual(TEXT("it starts with the samples left over"), Out.Frames[1].Samples[0], CrowdyVoiceTestRampValue(960));
	TestEqual(TEXT("and is padded with silence"), Out.Frames[1].Samples[40], static_cast<int16>(0));
	TestEqual(TEXT("stop closes the device"), Counts.Closes, 1);
	TestEqual(TEXT("stop leaves the mic off"), Mic.GetState(), ECrowdyVoiceMicState::Off);

	// A spurt that ended on a whole frame still gets its end, as a frame of silence.
	Out.Frames.Reset();
	Mic.Start(100);
	CrowdyVoiceTestWriteRamp(Mic, 0, FCrowdyVoiceMic::FrameSamples);
	Mic.Pump(120);
	Mic.Stop();
	if (!TestEqual(TEXT("a whole frame and then the end"), Out.Frames.Num(), 2))
	{
		return false;
	}
	TestFalse(TEXT("the captured frame was sent as talking"), Out.Frames[0].bLast);
	TestTrue(TEXT("the end follows as its own frame"), Out.Frames[1].bLast);
	TestEqual(TEXT("which is silence"), Out.Frames[1].Samples[0], static_cast<int16>(0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicFramingTest,
	"CrowdySDK.CrowdyVoice.MicFramesAreExact", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicFramingTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	Mic.Start(0);
	CrowdyVoiceTestWriteRamp(Mic, 0, 2500);
	Mic.Pump(20);
	TestEqual(TEXT("2500 samples make two whole frames"), Out.Frames.Num(), 2);

	CrowdyVoiceTestWriteRamp(Mic, 2500, 380);
	Mic.Pump(40);
	if (!TestEqual(TEXT("the 580 kept back and 380 more make the third"), Out.Frames.Num(), 3))
	{
		return false;
	}

	for (int32 FrameIndex = 0; FrameIndex < Out.Frames.Num(); ++FrameIndex)
	{
		const TArray<int16>& Samples = Out.Frames[FrameIndex].Samples;
		TestEqual(TEXT("every frame is 960 samples"), Samples.Num(), FCrowdyVoiceMic::FrameSamples);
		TestEqual(TEXT("a frame starts where the last one ended"), Samples[0],
			CrowdyVoiceTestRampValue(FrameIndex * FCrowdyVoiceMic::FrameSamples));
		TestEqual(TEXT("and ends in order"), Samples.Last(),
			CrowdyVoiceTestRampValue((FrameIndex + 1) * FCrowdyVoiceMic::FrameSamples - 1));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicSilenceGateTest,
	"CrowdySDK.CrowdyVoice.MicSilenceGate", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicSilenceGateTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	int64 NowMs = 0;
	Mic.Start(NowMs);
	auto PumpOne = [&Mic, &NowMs](const bool bVoiced)
	{
		if (bVoiced)
		{
			CrowdyVoiceTestWriteRamp(Mic, 0, FCrowdyVoiceMic::FrameSamples);
		}
		else
		{
			CrowdyVoiceTestWriteSilence(Mic, FCrowdyVoiceMic::FrameSamples);
		}
		NowMs += 20;
		Mic.Pump(NowMs);
	};

	FString Expected;
	for (int32 Index = 0; Index < 3; ++Index)
	{
		PumpOne(false);
		Expected += TEXT("S");
	}
	for (int32 Index = 0; Index < 5; ++Index)
	{
		PumpOne(true);
		Expected += TEXT("F");
	}
	for (int32 Index = 0; Index < 20; ++Index)
	{
		PumpOne(false);
	}
	Expected += FString::ChrN(FCrowdyVoiceMic::SilenceHangFrames - 1, TEXT('F'));
	Expected += TEXT("L");
	Expected += FString::ChrN(20 - FCrowdyVoiceMic::SilenceHangFrames, TEXT('S'));
	PumpOne(true);
	Expected += TEXT("F");

	// Silence before speech is skipped, a spurt ends 15 silent frames in, and the voice coming back starts another.
	TestTrue(TEXT("the gate sends speech and its tail, and skips the rest"), Out.Trace.Equals(Expected, ESearchCase::CaseSensitive));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicBacklogTest,
	"CrowdySDK.CrowdyVoice.MicBacklogIsSkipped", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicBacklogTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	constexpr int32 QueuedFrames = 15;
	Mic.Start(0);
	CrowdyVoiceTestWriteRamp(Mic, 0, QueuedFrames * FCrowdyVoiceMic::FrameSamples);
	Mic.Pump(20);

	const int32 Discarded = QueuedFrames - FCrowdyVoiceMic::BacklogKeepFrames;
	TestEqual(TEXT("the oldest frames of a backlog are skipped"), Out.Skipped, Discarded);
	if (!TestEqual(TEXT("and only the newest are sent"), Out.Frames.Num(), FCrowdyVoiceMic::BacklogKeepFrames))
	{
		return false;
	}
	TestEqual(TEXT("the first frame sent is the first one kept"), Out.Frames[0].Samples[0],
		CrowdyVoiceTestRampValue(Discarded * FCrowdyVoiceMic::FrameSamples));
	TestTrue(TEXT("the skip comes before the frames sent"), Out.Trace.StartsWith(TEXT("S"), ESearchCase::CaseSensitive));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceQueuePolicyTest,
	"CrowdySDK.CrowdyVoice.PlaybackQueueIsBounded", CrowdyVoiceTestFlags)
bool FCrowdyVoiceQueuePolicyTest::RunTest(const FString& Parameters)
{
	constexpr int32 Rate = 48000;
	constexpr int32 FrameBytes = Rate / 50 * 2;

	TestTrue(TEXT("an empty queue takes a frame"), FCrowdyVoiceQueuePolicy::ShouldQueue(0, FrameBytes, Rate));
	TestTrue(TEXT("a frame that fills it to 120 ms is taken"), FCrowdyVoiceQueuePolicy::ShouldQueue(5 * FrameBytes, FrameBytes, Rate));
	TestFalse(TEXT("a frame past 120 ms is dropped"), FCrowdyVoiceQueuePolicy::ShouldQueue(5 * FrameBytes + 1, FrameBytes, Rate));
	TestFalse(TEXT("one frame is not enough to start"), FCrowdyVoiceQueuePolicy::ShouldStart(FrameBytes, Rate));
	TestTrue(TEXT("two frames start playback"), FCrowdyVoiceQueuePolicy::ShouldStart(2 * FrameBytes, Rate));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceStatsQueueTest,
	"CrowdySDK.CrowdyVoice.StatsCountPlayedAndDropped", CrowdyVoiceTestFlags)
bool FCrowdyVoiceStatsQueueTest::RunTest(const FString& Parameters)
{
	constexpr int32 Rate = 48000;
	constexpr int32 FrameBytes = Rate / 50 * 2;
	FCrowdyVoiceStats Stats;

	TestTrue(TEXT("a frame with room is queued"), FCrowdyVoiceQueuePolicy::Admit(0, FrameBytes, Rate, Stats));
	TestEqual(TEXT("and counted as played"), Stats.FramesPlayed, static_cast<int64>(1));
	TestEqual(TEXT("not as dropped"), Stats.FramesDroppedQueueFull, static_cast<int64>(0));

	TestFalse(TEXT("a frame past the bound is not queued"), FCrowdyVoiceQueuePolicy::Admit(6 * FrameBytes, FrameBytes, Rate, Stats));
	TestEqual(TEXT("and counted as dropped"), Stats.FramesDroppedQueueFull, static_cast<int64>(1));
	TestEqual(TEXT("not as played"), Stats.FramesPlayed, static_cast<int64>(1));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceFirstPlayoutTest,
	"CrowdySDK.CrowdyVoice.FirstPlayoutOpensAndPlays", CrowdyVoiceTestFlags)
bool FCrowdyVoiceFirstPlayoutTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Playback(Output);
	Playback.SetPlaying(true);

	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), true, false, false), 0);
	const TArray<FString> FirstFrame = { TEXT("talk A 1"), TEXT("open A 48000"), TEXT("play A 960") };
	TestEqual(TEXT("the first frame opens the stream and that same frame plays"), Output.Calls, FirstFrame);

	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), false, false, false), 20);
	TestEqual(TEXT("the next frame plays on the same stream"), Output.Calls.Last(), FString(TEXT("play A 960")));
	TestEqual(TEXT("without opening another"), Output.Calls.Num(), 4);

	Playback.SetPlaying(false);
	TestEqual(TEXT("mute closes the stream"), Output.Calls.Last(), FString(TEXT("close A")));
	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), false, false, false), 40);
	TestEqual(TEXT("a muted frame is not played"), Output.Calls.Num(), 5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceRateChangeTest,
	"CrowdySDK.CrowdyVoice.RateChangeReopensStream", CrowdyVoiceTestFlags)
bool FCrowdyVoiceRateChangeTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Playback(Output);
	Playback.SetPlaying(true);

	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), true, false, false, 48000), 0);
	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), false, false, false, 16000), 20);

	const TArray<FString> Expected = { TEXT("talk A 1"), TEXT("open A 48000"), TEXT("play A 960"),
		TEXT("close A"), TEXT("open A 16000"), TEXT("play A 320") };
	TestEqual(TEXT("a frame at another rate reopens the stream at that rate"), Output.Calls, Expected);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceTalkingTest,
	"CrowdySDK.CrowdyVoice.TalkingFollowsSpurts", CrowdyVoiceTestFlags)
bool FCrowdyVoiceTalkingTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Playback(Output);

	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), true, false, false), 0);
	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), false, false, false), 0);
	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), false, true, false), 0);
	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), false, false, true), 0);
	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), true, false, false), 0);

	const TArray<FString> Expected = { TEXT("talk A 1"), TEXT("talk A 0"), TEXT("talk A 1") };
	TestEqual(TEXT("talking starts and ends with the spurt, and concealment starts nothing"), Output.Calls, Expected);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceTalkingHoldTest,
	"CrowdySDK.CrowdyVoice.TalkingEndsWhenQuiet", CrowdyVoiceTestFlags)
bool FCrowdyVoiceTalkingHoldTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Playback(Output);

	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), true, false, false), 0);
	Playback.ApplyPlayout(CrowdyVoiceTestPlayout(TEXT("A"), false, false, true), 100);
	Playback.ExpireSpeakers(150, 2000);
	TestEqual(TEXT("still talking within the hold"), Output.Calls.Num(), 1);

	Playback.ExpireSpeakers(FCrowdyVoicePlayback::TalkingHoldMs + 50, 2000);
	TestEqual(TEXT("a lost spurt end still stops talking once the hold passes"), Output.Calls.Last(), FString(TEXT("talk A 0")));
	TestEqual(TEXT("and the speaker is kept until the timeout"), Playback.NumSpeakers(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceTimeoutTest,
	"CrowdySDK.CrowdyVoice.TimeoutForgetsSpeaker", CrowdyVoiceTestFlags)
bool FCrowdyVoiceTimeoutTest::RunTest(const FString& Parameters)
{
	const TArray<uint8> Packet = CrowdyVoiceTestPacket(*this);
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Playback(Output);
	Playback.SetPlaying(true);
	Playback.Push(TEXT("A"), Packet, 0);
	Playback.Update(150, 2000);
	TestEqual(TEXT("the speaker is heard"), Playback.NumSpeakers(), 1);
	TestEqual(TEXT("and buffered by the receiver"), Playback.GetReceiver().NumSpeakers(), 1);
	TestTrue(TEXT("its first frame opened a stream"), Output.Calls.Contains(FString(TEXT("open A 48000"))));
	TestTrue(TEXT("and started talking"), Output.Calls.Contains(FString(TEXT("talk A 1"))));

	Playback.Update(1000, 2000);
	TestEqual(TEXT("a speaker silent for less than the timeout is kept"), Playback.NumSpeakers(), 1);
	TestFalse(TEXT("and its stream stays open"), Output.Calls.Contains(FString(TEXT("close A"))));

	Playback.Update(2500, 2000);
	TestEqual(TEXT("a speaker silent past the timeout is forgotten"), Playback.NumSpeakers(), 0);
	TestEqual(TEXT("the receiver forgets it too"), Playback.GetReceiver().NumSpeakers(), 0);
	TestEqual(TEXT("its stream closes"), Output.Calls.Last(), FString(TEXT("close A")));

	const int32 LastTalk = Output.Calls.FindLastByPredicate([](const FString& Call) { return Call.StartsWith(TEXT("talk A")); });
	TestTrue(TEXT("it ends not talking"), LastTalk != INDEX_NONE && Output.Calls[LastTalk] == TEXT("talk A 0"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceRepeatedPacketTest,
	"CrowdySDK.CrowdyVoice.RepeatedPacketKeepsNoSpeakerAlive", CrowdyVoiceTestFlags)
bool FCrowdyVoiceRepeatedPacketTest::RunTest(const FString& Parameters)
{
	const TArray<uint8> Packet = CrowdyVoiceTestPacket(*this);
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Playback(Output);

	Playback.Push(TEXT("A"), Packet, 0);
	Playback.Push(TEXT("A"), Packet, 100);
	Playback.Update(2050, 2000);
	TestEqual(TEXT("a repeated packet does not count as hearing the speaker"), Playback.NumSpeakers(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceSettingsTest,
	"CrowdySDK.CrowdyVoice.SettingsCarryTheMicAcrossMaps", CrowdyVoiceTestFlags)
bool FCrowdyVoiceSettingsTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceSettings Settings;
	TestEqual(TEXT("a map whose profile does not say reaches one chunk"), FCrowdyVoiceSettings::DefaultDistanceChunks, 1);

	FCrowdyVoiceTestVoiceChat UnsetMap;
	Settings.ApplyTo(UnsetMap, 4);
	TestTrue(TEXT("with no distance set, a map uses its own"), UnsetMap.Calls.Contains(TEXT("distance 4")));

	Settings.StreamTimeoutSeconds = 3.0f;
	Settings.DistanceChunks = 6;
	Settings.bOwnerEcho = true;
	Settings.bPlaying = true;
	Settings.bMicWanted = true;

	FCrowdyVoiceTestVoiceChat NextMap;
	Settings.ApplyTo(NextMap, 4);
	const TArray<FString> Wanted = { TEXT("timeout 3.0"), TEXT("distance 6"), TEXT("spatial 1"), TEXT("echo 1"), TEXT("play"), TEXT("start") };
	TestEqual(TEXT("a mic that was on is started on the next map, at the distance the game set over the map's"), NextMap.Calls, Wanted);

	Settings.bMicWanted = false;
	Settings.bPlaying = false;
	Settings.DistanceChunks.Reset();
	FCrowdyVoiceTestVoiceChat AfterStop;
	Settings.ApplyTo(AfterStop, 2);
	const TArray<FString> Stopped = { TEXT("timeout 3.0"), TEXT("distance 2"), TEXT("spatial 1"), TEXT("echo 1"), TEXT("mute") };
	TestEqual(TEXT("a stopped mic stays closed, and a reset distance follows the map again"), AfterStop.Calls, Stopped);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceTimeoutClampTest,
	"CrowdySDK.CrowdyVoice.StreamTimeoutIsClamped", CrowdyVoiceTestFlags)
bool FCrowdyVoiceTimeoutClampTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("an in-range timeout is kept"), FCrowdyVoiceSettings::ClampStreamTimeout(2.0f), 2.0f);
	TestEqual(TEXT("too short is raised to the minimum"), FCrowdyVoiceSettings::ClampStreamTimeout(0.1f),
		FCrowdyVoiceSettings::MinStreamTimeoutSeconds);
	TestEqual(TEXT("too long is lowered to the maximum"), FCrowdyVoiceSettings::ClampStreamTimeout(1.0e6f),
		FCrowdyVoiceSettings::MaxStreamTimeoutSeconds);
	TestEqual(TEXT("not a number reads as the minimum"), FCrowdyVoiceSettings::ClampStreamTimeout(std::numeric_limits<float>::quiet_NaN()),
		FCrowdyVoiceSettings::MinStreamTimeoutSeconds);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceDistanceClampTest,
	"CrowdySDK.CrowdyVoice.DistanceIsClamped", CrowdyVoiceTestFlags)
bool FCrowdyVoiceDistanceClampTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("an in-range distance is kept"), FCrowdyVoiceSettings::ClampDistance(1), 1);
	TestEqual(TEXT("the sender's own chunk is a distance"), FCrowdyVoiceSettings::ClampDistance(0), 0);
	TestEqual(TEXT("a negative distance is raised to 0"), FCrowdyVoiceSettings::ClampDistance(-3), 0);
	TestEqual(TEXT("past the server's reach is lowered to it"), FCrowdyVoiceSettings::ClampDistance(9), FCrowdyVoiceSettings::MaxDistanceChunks);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceFeedFramesTest,
	"CrowdySDK.CrowdyVoice.FeedCutsFramesAcrossPushes", CrowdyVoiceTestFlags)
bool FCrowdyVoiceFeedFramesTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceFeed Feed(Out);

	TArray<int16> Samples;
	Samples.SetNumUninitialized(FCrowdyVoiceMic::FrameSamples * 2 + 100);
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		Samples[Index] = CrowdyVoiceTestRampValue(Index);
	}

	const TConstArrayView<int16> All(Samples);
	Feed.Push(All.Left(500));
	TestEqual(TEXT("less than a frame sends nothing"), Out.Trace, FString());

	Feed.Push(All.Mid(500, FCrowdyVoiceMic::FrameSamples * 2 - 400));
	TestEqual(TEXT("each completed frame is sent, the remainder kept"), Out.Trace, FString(TEXT("FF")));
	if (TestEqual(TEXT("two frames went out"), Out.Frames.Num(), 2))
	{
		TestEqual(TEXT("the second frame starts where the first ended"), Out.Frames[1].Samples[0],
			CrowdyVoiceTestRampValue(FCrowdyVoiceMic::FrameSamples));
	}
	TestTrue(TEXT("a voiced feed is mid-spurt"), Feed.IsInSpurt());

	Feed.End();
	TestEqual(TEXT("ending sends the remainder, padded, as the last frame"), Out.Trace, FString(TEXT("FFL")));
	if (TestEqual(TEXT("three frames went out"), Out.Frames.Num(), 3))
	{
		TestEqual(TEXT("the remainder's first sample is kept"), Out.Frames[2].Samples[0], CrowdyVoiceTestRampValue(FCrowdyVoiceMic::FrameSamples * 2));
		TestEqual(TEXT("and past it the frame is silence"), Out.Frames[2].Samples[200], static_cast<int16>(0));
	}
	TestFalse(TEXT("the spurt is over"), Feed.IsInSpurt());

	Feed.End();
	TestEqual(TEXT("ending outside a spurt sends nothing"), Out.Trace, FString(TEXT("FFL")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceFeedGateTest,
	"CrowdySDK.CrowdyVoice.FeedPassesTheSilenceGate", CrowdyVoiceTestFlags)
bool FCrowdyVoiceFeedGateTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceFeed Feed(Out);

	TArray<int16> Silence;
	Silence.SetNumZeroed(FCrowdyVoiceMic::FrameSamples * 2);
	Feed.Push(Silence);
	TestEqual(TEXT("silence is skipped, not sent"), Out.Trace, FString(TEXT("SS")));
	TestFalse(TEXT("and starts no spurt"), Feed.IsInSpurt());

	Feed.End();
	TestEqual(TEXT("ending a silent feed sends nothing"), Out.Trace, FString(TEXT("SS")));
	return true;
}

// With every place taken, a new speaker is heard only when clearly nearer than the farthest one heard, who gives way.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceNearestSpeakersTest,
	"CrowdySDK.CrowdyVoice.NearestSpeakersAreHeard", CrowdyVoiceTestFlags)
bool FCrowdyVoiceNearestSpeakersTest::RunTest(const FString& Parameters)
{
	const TArray<uint8> Packet = CrowdyVoiceTestPacket(*this);
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Playback(Output, FCrowdyVoicePlayback::ReceiveDelayMs, 2);

	Playback.Push(TEXT("A"), Packet, 0, 100.0f * 100.0f);
	Playback.Push(TEXT("B"), Packet, 0, 300.0f * 300.0f);
	TestTrue(TEXT("CONTROL: under the cap every speaker is heard"), Playback.IsHeard(TEXT("A")) && Playback.IsHeard(TEXT("B")));

	Playback.Push(TEXT("B"), Packet, 0, 300.0f * 300.0f);
	Playback.Push(TEXT("C"), Packet, 0, 280.0f * 280.0f);
	TestFalse(TEXT("a speaker barely nearer than the farthest heard waits"), Playback.IsHeard(TEXT("C")));
	TestEqual(TEXT("and its packet is counted as over the cap"), Playback.GetPacketsOverCap(), static_cast<int64>(1));

	Playback.Push(TEXT("D"), Packet, 0, 200.0f * 200.0f);
	TestTrue(TEXT("a clearly nearer speaker is heard"), Playback.IsHeard(TEXT("D")));
	TestFalse(TEXT("in place of the farthest"), Playback.IsHeard(TEXT("B")));
	TestTrue(TEXT("and the nearest stays"), Playback.IsHeard(TEXT("A")));
	TestEqual(TEXT("still two at once"), Playback.NumSpeakers(), 2);
	TestEqual(TEXT("one gave way"), Playback.GetSpeakersDisplaced(), static_cast<int64>(1));

	FCrowdyVoiceTestOutput Other;
	TestEqual(TEXT("at least one speaker is heard"), FCrowdyVoicePlayback(Other, 120, 0).GetMaxSpeakers(), 1);
	TestEqual(TEXT("and no more than the ceiling"), FCrowdyVoicePlayback(Other, 120, 1000).GetMaxSpeakers(), 64);

	// A packet that does not play must not cost a heard speaker their place.
	FCrowdyVoiceTestOutput Bad;
	FCrowdyVoicePlayback Full(Bad, FCrowdyVoicePlayback::ReceiveDelayMs, 1);
	Full.Push(TEXT("A"), Packet, 0, 300.0f * 300.0f);
	const TArray<uint8> Garbage = { 0xFF, 0xFF, 0xFF };
	Full.Push(TEXT("B"), Garbage, 0, 10.0f * 10.0f);
	TestTrue(TEXT("an unreadable packet from a nearer speaker leaves the heard one heard"), Full.IsHeard(TEXT("A")));
	TestFalse(TEXT("and is not heard itself"), Full.IsHeard(TEXT("B")));
	TestEqual(TEXT("so nobody gave way"), Full.GetSpeakersDisplaced(), static_cast<int64>(0));

	// A speaker the listener does not draw is pushed as farthest: it never takes a drawn speaker's place, and gives its own to one.
	const float NotDrawn = TNumericLimits<float>::Max();
	FCrowdyVoiceTestOutput Unseen;
	FCrowdyVoicePlayback Ranked(Unseen, FCrowdyVoicePlayback::ReceiveDelayMs, 1);
	Ranked.Push(TEXT("Seen"), Packet, 0, 500.0f * 500.0f);
	Ranked.Push(TEXT("Unseen"), Packet, 0, NotDrawn);
	TestTrue(TEXT("an undrawn speaker does not take a drawn one's place"), Ranked.IsHeard(TEXT("Seen")) && !Ranked.IsHeard(TEXT("Unseen")));
	FCrowdyVoicePlayback Taken(Unseen, FCrowdyVoicePlayback::ReceiveDelayMs, 1);
	Taken.Push(TEXT("Unseen"), Packet, 0, NotDrawn);
	Taken.Push(TEXT("Seen"), Packet, 0, 500.0f * 500.0f);
	TestTrue(TEXT("and a drawn speaker takes an undrawn one's"), Taken.IsHeard(TEXT("Seen")) && !Taken.IsHeard(TEXT("Unseen")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceGateSettingsTest,
	"CrowdySDK.CrowdyVoice.SilenceGateFollowsItsSettings", CrowdyVoiceTestFlags)
bool FCrowdyVoiceGateSettingsTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceSpurtGate Gate;
	TestEqual(TEXT("CONTROL: unconfigured, the gate is about -50 dBFS"), Gate.GetSilenceRms(), FCrowdyVoiceSpurtGate::DefaultSilenceRms);

	Gate.Configure(-50.0f, 300);
	TestEqual(TEXT("-50 dB is the default level"), Gate.GetSilenceRms(), 104);
	TestEqual(TEXT("and 300 ms holds 15 frames"), Gate.GetHangFrames(), 15);

	Gate.Configure(-40.0f, 100);
	TestEqual(TEXT("-40 dB is about 3.2 times the level"), Gate.GetSilenceRms(), 328);
	TestEqual(TEXT("100 ms holds 5 frames"), Gate.GetHangFrames(), 5);

	Gate.Configure(std::numeric_limits<float>::quiet_NaN(), 0);
	TestEqual(TEXT("a level that is not a number reads as -50 dB"), Gate.GetSilenceRms(), 104);
	TestEqual(TEXT("and a hold under 20 ms still holds one frame"), Gate.GetHangFrames(), 1);

	Gate.Configure(0.0f, 600000);
	TestEqual(TEXT("an edited ini cannot set the gate above -10 dB"), Gate.GetSilenceRms(), 10362);
	TestEqual(TEXT("or a hold beyond 2 s"), Gate.GetHangFrames(), 100);
	return true;
}

// A muted user's voice never plays. With anyone muted, an unknown speaker waits until the lookup answers or the hold
// passes, since a muted user's next sign-in arrives under a new actor id.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMutedUsersTest,
	"CrowdySDK.CrowdyVoice.MutedUsersAreNotHeard", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMutedUsersTest::RunTest(const FString& Parameters)
{
	const TSet<int64> NoneMuted;
	const TSet<int64> Muted = { 7 };
	const int64 Hold = UVoiceChatSubsystem::UserLookupHoldMs;

	TestTrue(TEXT("CONTROL: with no one muted, an unknown speaker plays at once"), UVoiceChatSubsystem::AdmitsSpeaker(0, NoneMuted, false, 0));
	TestFalse(TEXT("a muted user never plays"), UVoiceChatSubsystem::AdmitsSpeaker(7, Muted, true, Hold * 10));
	TestTrue(TEXT("another user does"), UVoiceChatSubsystem::AdmitsSpeaker(8, Muted, true, 0));
	TestFalse(TEXT("with someone muted, an unknown speaker waits for the lookup"), UVoiceChatSubsystem::AdmitsSpeaker(0, Muted, false, Hold - 1));
	TestTrue(TEXT("plays once the lookup answers without a user"), UVoiceChatSubsystem::AdmitsSpeaker(0, Muted, true, 0));
	TestTrue(TEXT("or once the hold passes"), UVoiceChatSubsystem::AdmitsSpeaker(0, Muted, false, Hold));

	// Ids that keep themselves fresh must not lock out newcomers: a full table gives the oldest unheard entry's place away.
	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	for (int32 Index = 0; Index < 256; ++Index)
	{
		VoiceChat->TrackSpeakerForTest(FString::Printf(TEXT("%032X"), Index + 1), 1000 + Index);
	}
	const FString Newcomer = FString::Printf(TEXT("%032X"), 9999);
	TestTrue(TEXT("a newcomer is tracked though the table is full"), VoiceChat->TrackSpeakerForTest(Newcomer, 5000));
	TestTrue(TEXT("and kept"), VoiceChat->IsSpeakerTrackedForTest(Newcomer));
	TestFalse(TEXT("in place of the oldest"), VoiceChat->IsSpeakerTrackedForTest(FString::Printf(TEXT("%032X"), 1)));
	TestTrue(TEXT("and only the oldest"), VoiceChat->IsSpeakerTrackedForTest(FString::Printf(TEXT("%032X"), 2)));

	FCrowdyVoiceSettings Settings;
	Settings.MutedUsers.Add(7);
	Settings.SpatialMutedUsers.Add(9);
	Settings.UserVolumes.Add(8, 0.5f);
	FCrowdyVoiceTestVoiceChat NextMap;
	Settings.ApplyTo(NextMap, 1);
	TestTrue(TEXT("a mute carries to the next map"), NextMap.Calls.Contains(TEXT("mute user 7 1")));
	TestTrue(TEXT("and so does a spatial mute"), NextMap.Calls.Contains(TEXT("spatial mute user 9 1")));
	TestTrue(TEXT("and so does a volume"), NextMap.Calls.Contains(TEXT("volume user 8 0.50")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceDirectionalChannelPlacementTest,
	"CrowdySDK.CrowdyVoice.DirectionalChannelPlacement", CrowdyVoiceTestFlags)
bool FCrowdyVoiceDirectionalChannelPlacementTest::RunTest(const FString& Parameters)
{
	const FString Uuid = FString::Printf(TEXT("%032X"), 43);
	const FString Key = UVoiceChatSubsystem::ChannelStreamKey(812, Uuid);
	FGuid SpeakerId;
	FGuid::Parse(Uuid, SpeakerId);
	const FVector Drawn(4800.0, 0.0, 90.0);

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	VoiceChat->TrackSpeakerForTest(Key, 1000, 812);
	FVector Location = FVector::ZeroVector;
	TestFalse(TEXT("with no way to locate speakers a channel voice is not placed, so it plays centred"),
		VoiceChat->LocateChannelSpeakerForTest(Key, Location));

	VoiceChat->LocateSpeaker = [SpeakerId, Drawn](const FGuid& Id, FVector& OutLocation)
	{
		OutLocation = Drawn;
		return Id == SpeakerId;
	};
	TestTrue(TEXT("a speaker drawn in the world is placed"), VoiceChat->LocateChannelSpeakerForTest(Key, Location));
	TestEqual(TEXT("where they stand"), Location, Drawn);

	VoiceChat->LocateSpeaker = [](const FGuid&, FVector& OutLocation)
	{
		OutLocation = FVector(1.0, 2.0, 3.0);
		return false;
	};
	TestFalse(TEXT("a speaker the world cannot place is not placed, so it never plays from a stale or origin position"),
		VoiceChat->LocateChannelSpeakerForTest(Key, Location));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceChannelAttenuationTest,
	"CrowdySDK.CrowdyVoice.ChannelAttenuationSetting", CrowdyVoiceTestFlags)
bool FCrowdyVoiceChannelAttenuationTest::RunTest(const FString& Parameters)
{
	UCrowdyVoiceDeveloperSettings* Settings = GetMutableDefault<UCrowdyVoiceDeveloperSettings>();
	const ECrowdyVoicePlaybackMode PreviousMode = Settings->PlaybackMode;
	const bool bPreviousDirectional = Settings->bDirectionalChannelVoice;
	const TSoftObjectPtr<USoundAttenuation> PreviousAsset = Settings->ChannelAttenuation;
	ON_SCOPE_EXIT
	{
		Settings->PlaybackMode = PreviousMode;
		Settings->bDirectionalChannelVoice = bPreviousDirectional;
		Settings->ChannelAttenuation = PreviousAsset;
	};
	Settings->PlaybackMode = ECrowdyVoicePlaybackMode::Spatial;
	Settings->bDirectionalChannelVoice = true;
	Settings->ChannelAttenuation.Reset();

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	const FSoundAttenuationSettings& Default = VoiceChat->ReadChannelAttenuationForTest();
	TestTrue(TEXT("with no Channel Attenuation a drawn speaker is panned"), Default.bSpatialize);
	TestFalse(TEXT("and never quieter with distance"), Default.bAttenuate);
	TestFalse(TEXT("with no reverb send"), Default.bEnableReverbSend);

	USoundAttenuation* Asset = NewObject<USoundAttenuation>(GetTransientPackage());
	Asset->Attenuation.bAttenuate = true;
	Asset->Attenuation.bSpatialize = true;
	Asset->Attenuation.FalloffDistance = 1234.0f;
	Settings->ChannelAttenuation = Asset;
	const FSoundAttenuationSettings& Chosen = VoiceChat->ReadChannelAttenuationForTest();
	TestTrue(TEXT("a Channel Attenuation the project picked is what a drawn speaker plays with"), Chosen.bAttenuate && FMath::IsNearlyEqual(Chosen.FalloffDistance, 1234.0f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceDirectionalChannelSwitchTest,
	"CrowdySDK.CrowdyVoice.DirectionalChannelSwitch", CrowdyVoiceTestFlags)
bool FCrowdyVoiceDirectionalChannelSwitchTest::RunTest(const FString& Parameters)
{
	const FString Uuid = FString::Printf(TEXT("%032X"), 44);
	const FString Key = UVoiceChatSubsystem::ChannelStreamKey(812, Uuid);
	FGuid SpeakerId;
	FGuid::Parse(Uuid, SpeakerId);
	bool bDrawn = false;

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	VoiceChat->TrackSpeakerForTest(Key, 1000, 812);
	VoiceChat->LocateSpeaker = [SpeakerId, &bDrawn](const FGuid& Id, FVector& OutLocation)
	{
		OutLocation = FVector(4800.0, 0.0, 90.0);
		return bDrawn && Id == SpeakerId;
	};
	FCrowdyVoiceSpeakerStream Stream;
	Stream.Component = NewObject<UAudioComponent>(GetTransientPackage());

	TestFalse(TEXT("a stream that opens before its speaker is drawn plays centred"), VoiceChat->PlaceChannelStreamForTest(Key, Stream, 0, true));
	bDrawn = true;
	TestTrue(TEXT("and pans once they are drawn"), VoiceChat->PlaceChannelStreamForTest(Key, Stream, 5000, false));
	TestEqual(TEXT("from where they stand"), Stream.Component->GetComponentLocation(), FVector(4800.0, 0.0, 90.0));
	bDrawn = false;
	TestTrue(TEXT("leaving range within a second of the last switch keeps it panned for now"), VoiceChat->PlaceChannelStreamForTest(Key, Stream, 5500, false));
	TestFalse(TEXT("and it goes back to centred once a second has passed"), VoiceChat->PlaceChannelStreamForTest(Key, Stream, 6100, false));
	bDrawn = true;
	TestTrue(TEXT("and pans again when they return"), VoiceChat->PlaceChannelStreamForTest(Key, Stream, 7200, false));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceChannelVoiceTest,
	"CrowdySDK.CrowdyVoice.ChannelVoice", CrowdyVoiceTestFlags)
bool FCrowdyVoiceChannelVoiceTest::RunTest(const FString& Parameters)
{
	const FString Uuid = FString::Printf(TEXT("%032X"), 42);
	const FString Key = UVoiceChatSubsystem::ChannelStreamKey(812, Uuid);
	TestEqual(TEXT("a channel stream is keyed as CrowdyJS keys it"), Key, FString(TEXT("812:")) + Uuid);

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	TestTrue(TEXT("a channel stream is tracked"), VoiceChat->TrackSpeakerForTest(Key, 1000, 812));
	FGuid Expected;
	FGuid::Parse(Uuid, Expected);
	TestEqual(TEXT("and looks its user up by the speaker's actor id, not the whole key"), VoiceChat->TrackedSpeakerIdForTest(Key), Expected);
	TestTrue(TEXT("a spatial stream of the same speaker is its own"), VoiceChat->TrackSpeakerForTest(Uuid, 1000));
	TestTrue(TEXT("and both are kept"), VoiceChat->IsSpeakerTrackedForTest(Key) && VoiceChat->IsSpeakerTrackedForTest(Uuid));

	TestTrue(TEXT("spatial voice is on by default"), VoiceChat->IsSpatialVoiceEnabled());
	VoiceChat->SetChannelVoice(812, true);
	VoiceChat->SetChannelVoice(0, true);
	TestTrue(TEXT("channel voice turns on"), VoiceChat->IsChannelVoiceOn(812));
	TestFalse(TEXT("but never for no channel"), VoiceChat->IsChannelVoiceOn(0));
	TestEqual(TEXT("talking by default"), VoiceChat->GetChannelVoiceMode(812), ECrowdyChannelVoiceMode::Talk);
	VoiceChat->SetChannelVoice(812, true, ECrowdyChannelVoiceMode::Listen);
	TestTrue(TEXT("a listener has joined the channel's voice"), VoiceChat->IsChannelVoiceOn(812));
	TestEqual(TEXT("and only listens"), VoiceChat->GetChannelVoiceMode(812), ECrowdyChannelVoiceMode::Listen);
	VoiceChat->SetChannelVoice(812, false);
	TestFalse(TEXT("and off"), VoiceChat->IsChannelVoiceOn(812));
	TestEqual(TEXT("a channel not joined reads as listening"), VoiceChat->GetChannelVoiceMode(812), ECrowdyChannelVoiceMode::Listen);

	VoiceChat->SetChannelMuted(9, true);
	TestTrue(TEXT("a channel mutes"), VoiceChat->IsChannelMuted(9));
	VoiceChat->SetChannelMuted(9, false);
	TestFalse(TEXT("and unmutes"), VoiceChat->IsChannelMuted(9));
	VoiceChat->SetChannelVolume(9, 9.0f);
	TestEqual(TEXT("a channel volume is held to 4"), VoiceChat->GetChannelVolume(9), UVoiceChatSubsystem::MaxUserVolume);
	VoiceChat->SetChannelVolume(9, 1.0f);
	TestEqual(TEXT("and 1 forgets it"), VoiceChat->GetChannelVolume(9), 1.0f);

	FCrowdyVoiceSettings Settings;
	Settings.VoiceChannels.Add(812, ECrowdyChannelVoiceMode::Talk);
	Settings.VoiceChannels.Add(813, ECrowdyChannelVoiceMode::Listen);
	Settings.MutedChannels.Add(9);
	Settings.ChannelVolumes.Add(10, 0.5f);
	Settings.bSpatialVoice = false;
	FCrowdyVoiceTestVoiceChat NextMap;
	Settings.ApplyTo(NextMap, 1);
	TestTrue(TEXT("channel voice carries to the next map"), NextMap.Calls.Contains(TEXT("channel voice 812 1 talk")));
	TestTrue(TEXT("with its mode"), NextMap.Calls.Contains(TEXT("channel voice 813 1 listen")));
	TestTrue(TEXT("and a channel mute"), NextMap.Calls.Contains(TEXT("mute channel 9 1")));
	TestTrue(TEXT("and a channel volume"), NextMap.Calls.Contains(TEXT("volume channel 10 0.50")));
	TestTrue(TEXT("and spatial voice being off"), NextMap.Calls.Contains(TEXT("spatial 0")));

	// Ids with no user, made up by a channel member, cannot hold places against known players or nearby speakers.
	const TArray<uint8> Packet = CrowdyVoiceTestPacket(*this);
	FCrowdyVoiceTestOutput Output;
	FCrowdyVoicePlayback Places(Output, FCrowdyVoicePlayback::ReceiveDelayMs, 1);
	Places.Push(TEXT("812:made-up"), Packet, 0, UVoiceChatSubsystem::ChannelStreamRank(0));
	Places.Push(TEXT("Nearby"), Packet, 0, 500.0f * 500.0f);
	TestTrue(TEXT("a nearby speaker takes the place of a channel id with no user"), Places.IsHeard(TEXT("Nearby")) && !Places.IsHeard(TEXT("812:made-up")));
	Places.Push(TEXT("812:known"), Packet, 0, UVoiceChatSubsystem::ChannelStreamRank(77));
	TestTrue(TEXT("and a known player on the channel takes the nearby speaker's"), Places.IsHeard(TEXT("812:known")) && !Places.IsHeard(TEXT("Nearby")));

	// A speaker already known on one stream is known on the next, so a muted user's channel voice is held from its first packet.
	UVoiceChatSubsystem* Known = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	int32 Lookups = 0;
	Known->ResolveSpeakerUser = [&Lookups](const FString&, TFunction<void(int64)> OnResolved) { ++Lookups; OnResolved(77); };
	Known->SetUserMuted(77, true);
	TestFalse(TEXT("CONTROL: the muted user's spatial voice is held"), Known->AdmitSpeakerForTest(Uuid, 1000));
	TestEqual(TEXT("once their user is known"), Known->TrackedUserIdForTest(Uuid), static_cast<int64>(77));
	TestFalse(TEXT("their channel voice is held on its first packet"), Known->AdmitSpeakerForTest(Key, 1000, 812));
	TestEqual(TEXT("knowing the user without asking again"), Lookups, 1);
	Known->ResolveSpeakerUser = nullptr;

	// Both streams can start before either lookup answers; the first answer is the user on both.
	UVoiceChatSubsystem* Pending = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	TArray<TFunction<void(int64)>> Answers;
	Pending->ResolveSpeakerUser = [&Answers](const FString&, TFunction<void(int64)> OnResolved) { Answers.Add(MoveTemp(OnResolved)); };
	Pending->AdmitSpeakerForTest(Uuid, 1000);
	Pending->AdmitSpeakerForTest(Key, 1000, 812);
	if (TestEqual(TEXT("both streams asked"), Answers.Num(), 2))
	{
		Answers[0](77);
		TestEqual(TEXT("the spatial answer reaches the channel stream"), Pending->TrackedUserIdForTest(Key), static_cast<int64>(77));
		Answers[1](0);
		TestEqual(TEXT("and the channel stream's own late failed lookup does not undo it"), Pending->TrackedUserIdForTest(Key), static_cast<int64>(77));
	}
	Pending->ResolveSpeakerUser = nullptr;
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicChosenDeviceTest,
	"CrowdySDK.CrowdyVoice.MicOpensTheChosenDevice", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicChosenDeviceTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	Counts.Present = { TEXT("headset"), TEXT("webcam") };
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	Mic.SetDevice(TEXT("headset"), 0);
	TestEqual(TEXT("choosing a microphone while off opens nothing"), Counts.Opens, 0);
	Mic.Start(0);
	TestEqual(TEXT("the next start opens the chosen microphone"), Counts.OpenedIds, TArray<FString>{ TEXT("headset") });

	CrowdyVoiceTestWriteRamp(Mic, 0, FCrowdyVoiceMic::FrameSamples);
	Mic.Pump(20);
	Mic.SetDevice(TEXT("webcam"), 40);
	TestEqual(TEXT("choosing another while capturing reopens on it at once"),
		Counts.OpenedIds, (TArray<FString>{ TEXT("headset"), TEXT("webcam") }));
	TestEqual(TEXT("after closing the first"), Counts.Closes, 1);
	TestEqual(TEXT("and the spurt that was open ends"), Out.Trace.Right(1), FString(TEXT("L")));

	Mic.SetDevice(TEXT("webcam"), 60);
	TestEqual(TEXT("choosing the same microphone again reopens nothing"), Counts.Opens, 2);

	Mic.SetDevice(FString(), 80);
	TestEqual(TEXT("an empty choice goes back to the OS default"), Counts.OpenedIds.Last(), FString());
	TestEqual(TEXT("which opens"), Mic.GetState(), ECrowdyVoiceMicState::Starting);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceCaptureIndexTest,
	"CrowdySDK.CrowdyVoice.ChosenDeviceIsFoundByIdNeverStoodInFor", CrowdyVoiceTestFlags)
bool FCrowdyVoiceCaptureIndexTest::RunTest(const FString& Parameters)
{
	using EIndexing = ECrowdyVoiceCaptureIndexing;
	const auto ProbeFrom = [](const TArray<FString>& Ids)
	{
		return [&Ids](const int32 Index, FString& OutId)
		{
			if (!Ids.IsValidIndex(Index) || Ids[Index].IsEmpty())
			{
				return false;
			}
			OutId = Ids[Index];
			return true;
		};
	};

	// WASAPI: the endpoint at position 1 cannot be read, so the list leaves it out and the chosen device moves up one.
	const TArray<FString> Endpoints = { TEXT("desk"), TEXT(""), TEXT("headset") };
	const TArray<FString> WasapiList = { TEXT("desk"), TEXT("headset") };
	TestEqual(TEXT("WASAPI opens at the endpoint position, past one its list leaves out"),
		ResolveCrowdyVoiceCaptureIndex(EIndexing::AllEndpoints, TEXT("headset"), WasapiList, ProbeFrom(Endpoints)), 2);

	// RtAudio: GetCaptureDeviceInfo counts output devices too, while Open counts the list.
	const TArray<FString> AllDevices = { TEXT("speakers"), TEXT("mic-a"), TEXT("mic-b") };
	const TArray<FString> InputList = { TEXT("mic-a"), TEXT("mic-b") };
	TestEqual(TEXT("RtAudio opens at the list position, not the probed one"),
		ResolveCrowdyVoiceCaptureIndex(EIndexing::ListPosition, TEXT("mic-a"), InputList, ProbeFrom(AllDevices)), 0);

	TestEqual(TEXT("an unknown backend refuses a position the two counts disagree on"),
		ResolveCrowdyVoiceCaptureIndex(EIndexing::Agreeing, TEXT("mic-a"), InputList, ProbeFrom(AllDevices)), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("and takes one they agree on"),
		ResolveCrowdyVoiceCaptureIndex(EIndexing::Agreeing, TEXT("mic-a"), InputList, ProbeFrom(InputList)), 0);

	for (const EIndexing Indexing : { EIndexing::AllEndpoints, EIndexing::ListPosition, EIndexing::Agreeing })
	{
		TestEqual(TEXT("a missing device is at no position, so nothing opens in its place"),
			ResolveCrowdyVoiceCaptureIndex(Indexing, TEXT("webcam"), InputList, ProbeFrom(InputList)), static_cast<int32>(INDEX_NONE));
		TestEqual(TEXT("ids are matched exactly, case included"),
			ResolveCrowdyVoiceCaptureIndex(Indexing, TEXT("MIC-A"), InputList, ProbeFrom(InputList)), static_cast<int32>(INDEX_NONE));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceMicMissingChosenDeviceTest,
	"CrowdySDK.CrowdyVoice.MissingChosenMicReadsNoDevice", CrowdyVoiceTestFlags)
bool FCrowdyVoiceMicMissingChosenDeviceTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTestDeviceCounts Counts;
	FCrowdyVoiceTestFrameSink Out;
	FCrowdyVoiceMic Mic(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Out);

	AddExpectedErrorPlain(TEXT("could not find the chosen microphone"), EAutomationExpectedErrorFlags::Contains, 1);
	Mic.SetDevice(TEXT("headset"), 0);
	Mic.Start(0);
	TestEqual(TEXT("a chosen microphone that is not plugged in reads No Device"), Mic.GetState(), ECrowdyVoiceMicState::NoDevice);
	TestEqual(TEXT("and only it was tried, never the default in its place"), Counts.OpenedIds, TArray<FString>{ TEXT("headset") });

	Mic.RetryIfNoDevice(FCrowdyVoiceMic::NoDeviceRetryMs - 1);
	TestEqual(TEXT("it is not retried before the retry interval"), Counts.Opens, 1);

	TestFalse(TEXT("choosing it again at once does not reopen, so re-applying a choice every frame costs nothing"),
		Mic.SetDevice(TEXT("headset"), FCrowdyVoiceMic::SameDeviceRetryMs - 1));
	const int64 RepickMs = FCrowdyVoiceMic::SameDeviceRetryMs;
	TestTrue(TEXT("choosing the same missing microphone again later tries it again"), Mic.SetDevice(TEXT("headset"), RepickMs));
	TestEqual(TEXT("with one more open"), Counts.Opens, 2);
	TestEqual(TEXT("and still reads No Device while it is missing"), Mic.GetState(), ECrowdyVoiceMicState::NoDevice);

	Counts.Present.Add(TEXT("headset"));
	Mic.RetryIfNoDevice(RepickMs + FCrowdyVoiceMic::NoDeviceRetryMs);
	TestEqual(TEXT("once plugged in, the retry opens it"), Mic.GetState(), ECrowdyVoiceMicState::Starting);
	TestEqual(TEXT("still by its own id"), Counts.OpenedIds.Last(), FString(TEXT("headset")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceDeviceAndVolumeSettingsTest,
	"CrowdySDK.CrowdyVoice.SettingsCarryInputDeviceAndPlaybackVolume", CrowdyVoiceTestFlags)
bool FCrowdyVoiceDeviceAndVolumeSettingsTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceSettings Settings;
	FCrowdyVoiceTestVoiceChat Untouched;
	Settings.ApplyTo(Untouched, 1);
	TestFalse(TEXT("an unset playback volume is not applied"), Untouched.Calls.ContainsByPredicate([](const FString& Call) { return Call.StartsWith(TEXT("playback volume")); }));
	TestFalse(TEXT("nor an unset input device"), Untouched.Calls.ContainsByPredicate([](const FString& Call) { return Call.StartsWith(TEXT("input device")); }));

	Settings.PlaybackVolume = 0.25f;
	Settings.InputDeviceId = TEXT("headset");
	Settings.bMicWanted = true;
	FCrowdyVoiceTestVoiceChat NextMap;
	Settings.ApplyTo(NextMap, 1);
	TestTrue(TEXT("the next map plays at the volume the game set"), NextMap.Calls.Contains(TEXT("playback volume 0.25")));
	const int32 Device = NextMap.Calls.IndexOfByKey(TEXT("input device headset"));
	const int32 Start = NextMap.Calls.IndexOfByKey(TEXT("start"));
	TestTrue(TEXT("and captures from the chosen microphone"), Device != INDEX_NONE);
	TestTrue(TEXT("chosen before the microphone starts, so it opens there"), Device != INDEX_NONE && Start != INDEX_NONE && Device < Start);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoicePlaybackVolumeTest,
	"CrowdySDK.CrowdyVoice.PlaybackVolumeMultipliesEveryStream", CrowdyVoiceTestFlags)
bool FCrowdyVoicePlaybackVolumeTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("below 0 reads 0"), FCrowdyVoiceSettings::ClampPlaybackVolume(-1.0f), 0.0f);
	TestEqual(TEXT("above 1 reads 1"), FCrowdyVoiceSettings::ClampPlaybackVolume(3.0f), 1.0f);
	TestEqual(TEXT("not a number reads 1"), FCrowdyVoiceSettings::ClampPlaybackVolume(std::numeric_limits<float>::quiet_NaN()), 1.0f);

	const FString Uuid = TEXT("0123456789ABCDEF0123456789ABCDEF");
	const FString ChannelKey = UVoiceChatSubsystem::ChannelStreamKey(812, Uuid);
	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	VoiceChat->TrackSpeakerForTest(Uuid, 1000);
	VoiceChat->TrackSpeakerForTest(ChannelKey, 1000, 812);
	VoiceChat->SetChannelVolume(812, 0.5f);
	TestEqual(TEXT("CONTROL: a spatial stream plays as received"), VoiceChat->SpeakerVolumeForTest(Uuid), 1.0f);

	VoiceChat->SetPlaybackVolume(0.5f);
	TestEqual(TEXT("the playback volume scales a spatial stream"), VoiceChat->SpeakerVolumeForTest(Uuid), 0.5f);
	TestEqual(TEXT("and multiplies a channel stream's own volume"), VoiceChat->SpeakerVolumeForTest(ChannelKey), 0.25f);

	VoiceChat->SetPlaybackVolume(2.0f);
	TestEqual(TEXT("a volume above 1 plays as received"), VoiceChat->GetPlaybackVolume(), 1.0f);
	return true;
}

namespace
{
	/** Encodes one talker's frames, each received at its own frame's moment, so the receiver never finds one late. */
	struct FCrowdyVoiceTestTalker
	{
		TArray<uint8> PacketAt(FAutomationTestBase& Test, const int32 Frame)
		{
			if (Frame > NextFrame)
			{
				Encoder.Skip(Frame - NextFrame);
			}
			NextFrame = Frame + 1;
			TArray<int16> Silence;
			Silence.SetNumZeroed(FCrowdyCppVoiceEncoder::FrameSamples);
			TArray<uint8> Packet;
			Test.TestTrue(TEXT("a frame encodes"), Encoder.IsValid() && Encoder.Encode(Silence, false, Packet));
			return Packet;
		}

		FCrowdyCppVoiceEncoder Encoder;
		int32 NextFrame = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceChannelBusSendTest,
	"CrowdySDK.CrowdyVoice.ChannelBusSendFollowsItsChannel", CrowdyVoiceTestFlags)
bool FCrowdyVoiceChannelBusSendTest::RunTest(const FString& Parameters)
{
	const FString Uuid = FString::Printf(TEXT("%032X"), 42);
	const FString Pa = UVoiceChatSubsystem::ChannelStreamKey(812, Uuid);
	const FString Other = UVoiceChatSubsystem::ChannelStreamKey(813, Uuid);
	UAudioBus* Bus = NewObject<UAudioBus>(GetTransientPackage());
	FCrowdyVoiceTestTalker Talker;
	// Past the longest playout delay the settings allow.
	constexpr int64 DueMs = 500;

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	VoiceChat->ResolveSpeakerUser = [](const FString&, TFunction<void(int64)> OnResolved) { OnResolved(77); };
	VoiceChat->StartPlaybackForTest();
	ON_SCOPE_EXIT
	{
		VoiceChat->EndPlaybackForTest();
		VoiceChat->ResolveSpeakerUser = nullptr;
	};
	VoiceChat->SetChannelVoice(812, true, ECrowdyChannelVoiceMode::Listen);
	VoiceChat->SetChannelVoice(813, true, ECrowdyChannelVoiceMode::Listen);
	VoiceChat->SetChannelBusSend(812, Bus, 0.5f, true);

	// Frames 50 apart, so each arrives after the last was played and none is late.
	const auto Receive = [&](const int32 Frame, const bool bSpatialToo = false)
	{
		const TArray<uint8> Packet = Talker.PacketAt(*this, Frame);
		const int64 SentMs = Frame * 20;
		VoiceChat->ReceiveChannelAudioForTest(812, Uuid, Packet, SentMs);
		VoiceChat->ReceiveChannelAudioForTest(813, Uuid, Packet, SentMs);
		if (bSpatialToo)
		{
			VoiceChat->PushSpatialAudioForTest(Uuid, Packet, SentMs);
		}
		return SentMs;
	};
	const auto Level = [&](const FString& Key) { return VoiceChat->BusLevelForTest(Key, Bus); };

	VoiceChat->UpdatePlaybackForTest(Receive(0, true) + DueMs);
	TestEqual(TEXT("a channel with a send feeds its bus at the send level"), Level(Pa), 0.5f);
	TestTrue(TEXT("CONTROL: another channel's stream is open"), VoiceChat->PlaysOutputForTest(Other));
	TestEqual(TEXT("and does not feed the bus"), Level(Other), 0.0f);
	TestTrue(TEXT("CONTROL: the same talker's spatial voice is open"), VoiceChat->PlaysOutputForTest(Uuid));
	TestEqual(TEXT("and does not feed it either"), Level(Uuid), 0.0f);
	TestFalse(TEXT("output to bus only keeps the channel off its usual output"), VoiceChat->PlaysOutputForTest(Pa));

	VoiceChat->SetChannelVolume(812, 0.5f);
	// The mixer applies the stream's volume before the bus send, so these read the volume the stream is given.
	TestEqual(TEXT("the channel volume scales the stream feeding the bus"), Level(Pa), 0.25f);
	VoiceChat->SetUserVolume(77, 2.0f);
	TestEqual(TEXT("and so does the talker's own volume"), Level(Pa), 0.5f);
	VoiceChat->SetPlaybackVolume(0.5f);
	TestEqual(TEXT("and the playback volume"), Level(Pa), 0.25f);
	VoiceChat->SetChannelVolume(812, 0.0f);
	TestEqual(TEXT("a channel at volume 0 sends silence"), Level(Pa), 0.0f);
	VoiceChat->SetChannelVolume(812, 1.0f);
	VoiceChat->SetUserVolume(77, 1.0f);
	VoiceChat->SetPlaybackVolume(1.0f);

	VoiceChat->MuteVoiceChat();
	TestEqual(TEXT("stopping playback silences the bus"), Level(Pa), 0.0f);
	VoiceChat->PlayVoiceChat();
	VoiceChat->UpdatePlaybackForTest(Receive(50) + DueMs);
	TestEqual(TEXT("and playing again feeds it again"), Level(Pa), 0.5f);

	Receive(100);
	VoiceChat->SetChannelMuted(812, true);
	TestEqual(TEXT("muting the channel silences the bus"), Level(Pa), 0.0f);
	VoiceChat->SetChannelMuted(812, false);
	VoiceChat->UpdatePlaybackForTest(100 * 20 + DueMs);
	TestEqual(TEXT("and audio queued before the mute never reaches it"), Level(Pa), 0.0f);

	VoiceChat->UpdatePlaybackForTest(Receive(150) + DueMs);
	TestEqual(TEXT("CONTROL: an unmuted channel feeds the bus again"), Level(Pa), 0.5f);
	Receive(200);
	VoiceChat->SetUserMuted(77, true);
	TestEqual(TEXT("blocking the talker silences the bus"), Level(Pa), 0.0f);
	VoiceChat->UpdatePlaybackForTest(Receive(250) + DueMs);
	TestEqual(TEXT("with their queued and later audio"), Level(Pa), 0.0f);
	VoiceChat->SetUserMuted(77, false);

	VoiceChat->UpdatePlaybackForTest(Receive(300) + DueMs);
	VoiceChat->SetChannelVoice(812, false);
	TestEqual(TEXT("leaving the channel's voice silences the bus"), Level(Pa), 0.0f);
	VoiceChat->SetChannelVoice(812, true, ECrowdyChannelVoiceMode::Listen);

	VoiceChat->UpdatePlaybackForTest(Receive(350) + DueMs);
	TestEqual(TEXT("CONTROL: the rejoined channel feeds the bus"), Level(Pa), 0.5f);
	VoiceChat->SetChannelBusSend(812, nullptr);
	TestEqual(TEXT("clearing the send stops the bus at once"), Level(Pa), 0.0f);
	VoiceChat->UpdatePlaybackForTest(Receive(400) + DueMs);
	TestEqual(TEXT("and it stays stopped"), Level(Pa), 0.0f);
	TestTrue(TEXT("while the channel plays through its usual output again"), VoiceChat->PlaysOutputForTest(Pa));

	VoiceChat->SetChannelBusSend(812, Bus, 1.0f, false);
	VoiceChat->UpdatePlaybackForTest(Receive(450) + DueMs);
	TestEqual(TEXT("a send set while the channel plays feeds the bus from its next frame"), Level(Pa), 1.0f);
	TestTrue(TEXT("alongside its usual output"), VoiceChat->PlaysOutputForTest(Pa));
	VoiceChat->SetChannelBusSend(812, Bus, 1.0f, false);
	TestEqual(TEXT("setting the same send again keeps the channel playing"), Level(Pa), 1.0f);
	VoiceChat->SetChannelBusSend(813, nullptr);
	TestTrue(TEXT("and clearing a channel with no send leaves its voice playing"), VoiceChat->PlaysOutputForTest(Other));

	VoiceChat->SetChannelBusSend(9, Bus, 9.0f);
	const FCrowdyVoiceBusSend* Loud = VoiceChat->FindChannelBusSend(9);
	TestTrue(TEXT("a send level is held to 1, as the mixer holds it"), Loud && Loud->SendLevel == 1.0f);
	VoiceChat->SetChannelBusSend(0, Bus);
	TestNull(TEXT("and no channel takes no send"), VoiceChat->FindChannelBusSend(0));

	// With no world a stream has no component, so the routing a bus-only stream's component gets is checked on its own.
	UAudioComponent* Speaker = NewObject<UAudioComponent>(GetTransientPackage());
	TestNull(TEXT("CONTROL: a plain component leaves reverb to its sound class"), Speaker->GetAttenuationSettingsToApply());
	UVoiceChatSubsystem::RouteBusOnlyForTest(*Speaker);
	const FSoundAttenuationSettings* Routed = Speaker->bAllowSpatialization ? Speaker->GetAttenuationSettingsToApply() : nullptr;
	TestTrue(TEXT("a bus-only stream sends nothing to reverb"), Routed && !Routed->bEnableReverbSend);
	TestTrue(TEXT("and plays unplaced at full volume"), Routed && !Routed->bSpatialize && !Routed->bAttenuate);

	FCrowdyVoiceSettings Settings;
	FCrowdyVoiceBusSend& Kept = Settings.ChannelBusSends.Add(812);
	Kept.Bus = Bus;
	Kept.SendLevel = 0.5f;
	Kept.bOutputToBusOnly = true;
	FCrowdyVoiceTestVoiceChat NextMap;
	Settings.ApplyTo(NextMap, 1);
	TestTrue(TEXT("a bus send carries to the next map"), NextMap.Calls.Contains(FString::Printf(TEXT("bus send 812 %s 0.50 1"), *Bus->GetName())));
	return true;
}

// A spatial mute drops a user's spatial voice before it is decoded, while the same user's channel voice plays on.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceSpatialMuteTest,
	"CrowdySDK.CrowdyVoice.SpatialMuteKeepsChannelVoice", CrowdyVoiceTestFlags)
bool FCrowdyVoiceSpatialMuteTest::RunTest(const FString& Parameters)
{
	const FString Uuid = FString::Printf(TEXT("%032X"), 46);
	const FString Channel = UVoiceChatSubsystem::ChannelStreamKey(812, Uuid);
	FCrowdyVoiceTestTalker Talker;
	// Past the longest playout delay the settings allow.
	constexpr int64 DueMs = 500;

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	VoiceChat->ResolveSpeakerUser = [](const FString&, TFunction<void(int64)> OnResolved) { OnResolved(77); };
	VoiceChat->SetMapDistance(1);
	VoiceChat->StartPlaybackForTest();
	VoiceChat->SetListenerChunkForTest(FInt64Vector(10, 20, 0));
	ON_SCOPE_EXIT
	{
		VoiceChat->EndPlaybackForTest();
		VoiceChat->ResolveSpeakerUser = nullptr;
	};
	VoiceChat->SetChannelVoice(812, true, ECrowdyChannelVoiceMode::Listen);

	FClientAudioNotification Notification;
	Notification.UUID = FCrowdyActorId::FromStringOrUnset(Uuid);
	Notification.ChunkX = 10;
	Notification.ChunkY = 20;
	const FString Spatial = Notification.UUID.ToString();
	// The talker is in the listener's chunk and on the channel at once; frames 50 apart, so none is late.
	const auto Receive = [&](const int32 Frame)
	{
		const int64 SentMs = Frame * 20;
		Notification.Payload = Talker.PacketAt(*this, Frame);
		VoiceChat->ReceiveChannelAudioForTest(812, Uuid, Notification.Payload, SentMs);
		VoiceChat->HandleAudioForTest(Notification, SentMs);
		return SentMs;
	};

	VoiceChat->UpdatePlaybackForTest(Receive(0) + DueMs);
	TestTrue(TEXT("CONTROL: the talker's spatial voice plays"), VoiceChat->PlaysOutputForTest(Spatial));
	TestTrue(TEXT("CONTROL: and so does their channel voice"), VoiceChat->PlaysOutputForTest(Channel));

	VoiceChat->SetUserSpatialMuted(77, true);
	TestTrue(TEXT("muting leaves their open channel stream playing"), VoiceChat->PlaysOutputForTest(Channel));
	TestTrue(TEXT("the user reads as spatially muted"), VoiceChat->IsUserSpatialMuted(77));
	TestFalse(TEXT("and not as muted everywhere"), VoiceChat->IsUserMuted(77));
	const int64 MutedBefore = VoiceChat->GetStats().PacketsMuted;
	VoiceChat->UpdatePlaybackForTest(Receive(50) + DueMs);
	TestFalse(TEXT("a spatial mute stops their spatial voice"), VoiceChat->PlaysOutputForTest(Spatial));
	TestEqual(TEXT("dropping it before decode"), VoiceChat->GetStats().PacketsMuted, MutedBefore + 1);
	TestTrue(TEXT("while their channel voice plays on"), VoiceChat->PlaysOutputForTest(Channel));

	VoiceChat->SetUserSpatialMuted(77, false);
	VoiceChat->UpdatePlaybackForTest(Receive(100) + DueMs);
	TestTrue(TEXT("unmuting brings their spatial voice back"), VoiceChat->PlaysOutputForTest(Spatial));

	VoiceChat->SetUserMuted(77, true);
	VoiceChat->UpdatePlaybackForTest(Receive(150) + DueMs);
	TestFalse(TEXT("a full mute still stops their spatial voice"), VoiceChat->PlaysOutputForTest(Spatial));
	TestFalse(TEXT("and their channel voice"), VoiceChat->PlaysOutputForTest(Channel));
	return true;
}

// With anyone spatially muted, an unknown nearby speaker waits for their user; a channel speaker never does.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceSpatialMuteUnknownSpeakerTest,
	"CrowdySDK.CrowdyVoice.SpatialMuteHoldsAnUnknownSpeaker", CrowdyVoiceTestFlags)
bool FCrowdyVoiceSpatialMuteUnknownSpeakerTest::RunTest(const FString& Parameters)
{
	const FString Uuid = FString::Printf(TEXT("%032X"), 47);
	FCrowdyVoiceTestTalker Talker;
	// Past the longest playout delay the settings allow.
	constexpr int64 DueMs = 500;

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	TMap<FString, TFunction<void(int64)>> Pending;
	VoiceChat->ResolveSpeakerUser = [&Pending](const FString& SpeakerUuid, TFunction<void(int64)> OnResolved) { Pending.Add(SpeakerUuid, MoveTemp(OnResolved)); };
	VoiceChat->SetMapDistance(1);
	VoiceChat->StartPlaybackForTest();
	VoiceChat->SetListenerChunkForTest(FInt64Vector(10, 20, 0));
	ON_SCOPE_EXIT
	{
		VoiceChat->EndPlaybackForTest();
		VoiceChat->ResolveSpeakerUser = nullptr;
	};
	VoiceChat->SetUserSpatialMuted(88, true);

	const FString Waiting = FString::Printf(TEXT("%032X"), 48);
	TestFalse(TEXT("with someone spatially muted, an unknown nearby speaker waits for the lookup"), VoiceChat->AdmitSpeakerForTest(Waiting, 0));
	TestTrue(TEXT("an unknown channel speaker plays at once"),
		VoiceChat->AdmitSpeakerForTest(UVoiceChatSubsystem::ChannelStreamKey(812, FString::Printf(TEXT("%032X"), 49)), 0, 812));

	FClientAudioNotification Notification;
	Notification.UUID = FCrowdyActorId::FromStringOrUnset(Uuid);
	Notification.ChunkX = 10;
	Notification.ChunkY = 20;
	const FString Spatial = Notification.UUID.ToString();
	const auto Receive = [&](const int32 Frame)
	{
		const int64 SentMs = Frame * 20;
		Notification.Payload = Talker.PacketAt(*this, Frame);
		VoiceChat->HandleAudioForTest(Notification, SentMs);
		return SentMs;
	};
	Receive(0);
	// A lookup slower than the hold lets the speaker play until it answers.
	const int32 PastHold = static_cast<int32>(UVoiceChatSubsystem::UserLookupHoldMs / 20) + 1;
	VoiceChat->UpdatePlaybackForTest(Receive(PastHold) + DueMs);
	TestTrue(TEXT("CONTROL: an unknown speaker plays once the hold passes"), VoiceChat->PlaysOutputForTest(Spatial));

	TFunction<void(int64)>* Answer = Pending.Find(Spatial);
	TestNotNull(TEXT("CONTROL: their user was asked for"), Answer);
	if (Answer)
	{
		(*Answer)(88);
	}
	TestFalse(TEXT("a late answer naming a spatially muted user stops their spatial voice"), VoiceChat->PlaysOutputForTest(Spatial));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceRaisedAttenuationTest,
	"CrowdySDK.CrowdyVoice.RaisedVoiceSwitchesAttenuation", CrowdyVoiceTestFlags)
bool FCrowdyVoiceRaisedAttenuationTest::RunTest(const FString& Parameters)
{
	UCrowdyVoiceDeveloperSettings* Settings = GetMutableDefault<UCrowdyVoiceDeveloperSettings>();
	const ECrowdyVoicePlaybackMode PreviousMode = Settings->PlaybackMode;
	const TSoftObjectPtr<USoundAttenuation> PreviousUsual = Settings->Attenuation;
	const TSoftObjectPtr<USoundAttenuation> PreviousRaised = Settings->RaisedVoiceAttenuation;
	ON_SCOPE_EXIT
	{
		Settings->PlaybackMode = PreviousMode;
		Settings->Attenuation = PreviousUsual;
		Settings->RaisedVoiceAttenuation = PreviousRaised;
	};
	USoundAttenuation* Usual = NewObject<USoundAttenuation>(GetTransientPackage());
	Usual->Attenuation.bAttenuate = true;
	Usual->Attenuation.FalloffDistance = 2000.0f;
	USoundAttenuation* Raised = NewObject<USoundAttenuation>(GetTransientPackage());
	Raised->Attenuation.bAttenuate = true;
	Raised->Attenuation.FalloffDistance = 4500.0f;
	Settings->PlaybackMode = ECrowdyVoicePlaybackMode::Spatial;
	Settings->Attenuation = Usual;
	Settings->RaisedVoiceAttenuation = Raised;

	const FString Uuid = FString::Printf(TEXT("%032X"), 45);
	FCrowdyVoiceTestTalker Talker;
	// Past the longest playout delay the settings allow.
	constexpr int64 DueMs = 500;

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	VoiceChat->ReadSettingsForTest();
	VoiceChat->SetMapDistance(1);
	VoiceChat->StartPlaybackForTest();
	VoiceChat->SetListenerChunkForTest(FInt64Vector(10, 20, 0));
	ON_SCOPE_EXIT
	{
		VoiceChat->EndPlaybackForTest();
	};
	// Sent from the chunk Offset away from the listener's at NowMs, as the server delivers it; a voice frame is 20 ms.
	FClientAudioNotification Notification;
	Notification.UUID = FCrowdyActorId::FromStringOrUnset(Uuid);
	const FString Key = Notification.UUID.ToString();
	int32 Frame = 0;
	int64 NowMs = static_cast<int64>(FPlatformTime::Seconds() * 1000.0);
	const auto Receive = [&](const FInt64Vector& Offset)
	{
		Notification.ChunkX = 10 + Offset.X;
		Notification.ChunkY = 20 + Offset.Y;
		Notification.ChunkZ = Offset.Z;
		Notification.Payload = Talker.PacketAt(*this, Frame);
		Frame += 50;
		NowMs += 20;
		VoiceChat->HandleAudioForTest(Notification, NowMs);
	};
	constexpr int64 HoldMs = UVoiceChatSubsystem::RaisedHoldMs;

	Receive(FInt64Vector(2, 0, 0));
	VoiceChat->UpdatePlaybackForTest(NowMs + DueMs);
	TestTrue(TEXT("CONTROL: the speaker's stream is open"), VoiceChat->PlaysOutputForTest(Key));
	TestTrue(TEXT("a speaker heard from past the map's distance opens raised"), VoiceChat->IsStreamRaisedForTest(Key));

	// With no world a stream has no component, so the test gives it one to watch.
	UAudioComponent* Component = NewObject<UAudioComponent>(GetTransientPackage());
	VoiceChat->SetStreamComponentForTest(Key, Component);
	const auto Falloff = [Component] { return Component->bOverrideAttenuation ? Component->AttenuationOverrides.FalloffDistance : -1.0f; };

	Receive(FInt64Vector(1, -1, 0));
	TestTrue(TEXT("heard from within the map's distance just after a raised packet the speaker stays raised"), VoiceChat->IsStreamRaisedForTest(Key));
	NowMs += HoldMs - 60;
	Receive(FInt64Vector(1, -1, 0));
	TestTrue(TEXT("and still does a frame before the hold ends"), VoiceChat->IsStreamRaisedForTest(Key));
	Receive(FInt64Vector(1, -1, 0));
	TestFalse(TEXT("once the hold ends the speaker is not raised"), VoiceChat->IsStreamRaisedForTest(Key));
	TestEqual(TEXT("and plays with the usual attenuation"), Falloff(), 2000.0f);
	Receive(FInt64Vector(0, 0, -3));
	TestEqual(TEXT("heard from farther on any axis switches the playing stream to the Raised Voice Attenuation at once"), Falloff(), 4500.0f);
	NowMs += HoldMs;
	Receive(FInt64Vector::ZeroValue);
	TestEqual(TEXT("a speaker in the listener's own chunk is not raised"), Falloff(), 2000.0f);

	// A speaker walking along the chunk border the map's distance ends at.
	bool bStayedRaised = true;
	for (int32 Packet = 0; Packet < 20; ++Packet)
	{
		Receive(Packet % 2 == 0 ? FInt64Vector(-2, 1, 0) : FInt64Vector(-1, 1, 0));
		bStayedRaised &= Falloff() == 4500.0f;
	}
	TestTrue(TEXT("a speaker heard from both sides of the border stays raised"), bStayedRaised);

	Receive(FInt64Vector(-2, 1, 0));
	VoiceChat->SetMapDistance(2);
	TestEqual(TEXT("a map whose own distance reaches as far is not raised"), Falloff(), 2000.0f);
	VoiceChat->SetMapDistance(1);
	TestEqual(TEXT("CONTROL: and is raised again on a nearer map"), Falloff(), 4500.0f);

	VoiceChat->SetMapDistance(8);
	Receive(FInt64Vector(100, 0, 0));
	TestEqual(TEXT("a chunk past the farthest the server relays reads as that farthest, so not past a map's distance of 8"), Falloff(), 2000.0f);
	Receive(FInt64Vector(TNumericLimits<int64>::Min(), 0, 0));
	TestEqual(TEXT("and so does the farthest chunk there is"), Falloff(), 2000.0f);
	VoiceChat->SetMapDistance(1);
	TestEqual(TEXT("CONTROL: which is raised on a nearer map"), Falloff(), 4500.0f);

	TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>(GetTransientPackage()));
	TStrongObjectPtr<UCrowdyGameSession> PawnlessSession(NewObject<UCrowdyGameSession>(Instance.Get()));
	VoiceChat->ReadListenerChunkForTest(PawnlessSession.Get());
	Receive(FInt64Vector(5, 0, 0));
	TestEqual(TEXT("a listener with no pawn has no chunk to measure from, so no speaker reads as raised"), Falloff(), 2000.0f);
	VoiceChat->SetListenerChunkForTest(FInt64Vector(10, 20, 0));
	Receive(FInt64Vector(5, 0, 0));
	TestEqual(TEXT("CONTROL: the same packet is raised for a listener standing in a chunk"), Falloff(), 4500.0f);

	Settings->RaisedVoiceAttenuation.Reset();
	VoiceChat->ReadSettingsForTest();
	UAudioComponent* Unset = NewObject<UAudioComponent>(GetTransientPackage());
	VoiceChat->SetStreamComponentForTest(Key, Unset);
	Receive(FInt64Vector(1, 0, 0));
	Receive(FInt64Vector(5, 0, 0));
	TestFalse(TEXT("with no Raised Voice Attenuation a raised voice changes nothing"), Unset->bOverrideAttenuation);
	return true;
}

namespace
{
	/** A voice chat sending on one channel through a stand-in session, with a test microphone and the local voice tap recorded. */
	struct FCrowdyVoiceTapFixture
	{
		static constexpr int64 ChannelId = 119;

		TStrongObjectPtr<UGameInstance> Instance;
		TStrongObjectPtr<UCrowdyGameSession> Session;
		TStrongObjectPtr<UCrowdySDKBridgeSubsystem> Bridge;
		TStrongObjectPtr<UVoiceChatSubsystem> VoiceChat;
		FCrowdyVoiceTestDeviceCounts Counts;
		TArray<FCrowdyVoiceTestFrame> Tapped;
		int32 Sent = 0;
		int32 NextRamp = 0;

		bool Open()
		{
			Instance.Reset(NewObject<UGameInstance>(GetTransientPackage()));
			Session.Reset(NewObject<UCrowdyGameSession>(Instance.Get()));
			Bridge.Reset(NewObject<UCrowdySDKBridgeSubsystem>(Instance.Get()));
			VoiceChat.Reset(NewObject<UVoiceChatSubsystem>(GetTransientPackage()));
			if (!Session.IsValid() || !Bridge.IsValid() || !VoiceChat.IsValid())
			{
				return false;
			}
			Bridge->SendMessageFn = [this](const ICrowdyMessage&) { ++Sent; };
			VoiceChat->StartSendingForTest(MakeUnique<FCrowdyVoiceTestMicDevice>(Counts), Session.Get(), Bridge.Get(), FString::Printf(TEXT("%032X"), 42));
			VoiceChat->SetSpatialVoiceEnabled(false);
			VoiceChat->SetChannelVoice(ChannelId, true, ECrowdyChannelVoiceMode::Talk);
			VoiceChat->OnLocalVoiceFrame.AddLambda([this](const TConstArrayView<int16> Frame, const bool bLast)
			{
				Tapped.Add({ TArray<int16>(Frame.GetData(), Frame.Num()), bLast });
			});
			return true;
		}

		~FCrowdyVoiceTapFixture()
		{
			if (VoiceChat.IsValid())
			{
				VoiceChat->EndPlaybackForTest();
			}
		}

		static int64 NowMs() { return static_cast<int64>(FPlatformTime::Seconds() * 1000.0); }

		/** Captures and pumps NumFrames frames of voice; false while the microphone is closed. */
		bool Talk(const int32 NumFrames)
		{
			TArray<float> Samples;
			Samples.SetNumUninitialized(NumFrames * FCrowdyVoiceMic::FrameSamples);
			for (float& Sample : Samples)
			{
				Sample = CrowdyVoiceTestRampValue(NextRamp++) / 32767.0f;
			}
			const bool bWritten = VoiceChat->WriteMicForTest(Samples);
			VoiceChat->PumpMicForTest(NowMs());
			return bWritten;
		}

		void Silence(const int32 NumFrames)
		{
			TArray<float> Samples;
			Samples.SetNumZeroed(NumFrames * FCrowdyVoiceMic::FrameSamples);
			VoiceChat->WriteMicForTest(Samples);
			VoiceChat->PumpMicForTest(NowMs());
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceLocalTapGatesTest,
	"CrowdySDK.CrowdyVoice.LocalVoiceTapGates", CrowdyVoiceTestFlags)
bool FCrowdyVoiceLocalTapGatesTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTapFixture Fixture;
	if (!TestTrue(TEXT("a voice chat with a stand-in session is built"), Fixture.Open()))
	{
		return false;
	}

	TestFalse(TEXT("with push-to-talk up the microphone takes nothing"), Fixture.Talk(2));
	TestEqual(TEXT("and nothing is tapped"), Fixture.Tapped.Num(), 0);

	Fixture.VoiceChat->StartVoiceChat();
	Fixture.Silence(3);
	TestEqual(TEXT("silence before any voice is not tapped"), Fixture.Tapped.Num(), 0);
	TestEqual(TEXT("nor sent"), Fixture.Sent, 0);

	Fixture.NextRamp = 0;
	TestTrue(TEXT("with push-to-talk down the microphone captures"), Fixture.Talk(2));
	if (!TestEqual(TEXT("each frame sent is tapped"), Fixture.Tapped.Num(), 2))
	{
		return false;
	}
	TestEqual(TEXT("one tapped frame for each packet sent"), Fixture.Sent, 2);
	TestEqual(TEXT("a tapped frame is a whole frame"), Fixture.Tapped[0].Samples.Num(), FCrowdyVoiceMic::FrameSamples);
	TestEqual(TEXT("holding the voice as captured"), Fixture.Tapped[1].Samples[5], CrowdyVoiceTestRampValue(FCrowdyVoiceMic::FrameSamples + 5));
	TestFalse(TEXT("and mid-spurt"), Fixture.Tapped[1].bLast);

	// The silence gate holds a spurt open through a short pause, then ends it.
	int32 SilentFrames = 0;
	while (SilentFrames < 100 && !Fixture.Tapped.Last().bLast)
	{
		Fixture.Silence(1);
		++SilentFrames;
	}
	TestTrue(TEXT("the silence gate ends the spurt, and the tap sees it end"), Fixture.Tapped.Last().bLast);
	TestEqual(TEXT("every frame the gate let through was tapped"), Fixture.Tapped.Num(), Fixture.Sent);
	const int32 AtSpurtEnd = Fixture.Tapped.Num();
	Fixture.Silence(5);
	TestEqual(TEXT("silence after the spurt ends is not tapped"), Fixture.Tapped.Num(), AtSpurtEnd);

	Fixture.Talk(1);
	Fixture.VoiceChat->StopVoiceChat();
	if (!TestEqual(TEXT("releasing push-to-talk mid-spurt taps the frame and the end"), Fixture.Tapped.Num(), AtSpurtEnd + 2))
	{
		return false;
	}
	TestTrue(TEXT("the spurt ends on the tap"), Fixture.Tapped.Last().bLast);
	TestFalse(TEXT("once released the microphone takes nothing"), Fixture.Talk(1));
	TestEqual(TEXT("and nothing more is tapped"), Fixture.Tapped.Num(), AtSpurtEnd + 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceLocalTapUnsentTest,
	"CrowdySDK.CrowdyVoice.LocalVoiceTapOnlySentFrames", CrowdyVoiceTestFlags)
bool FCrowdyVoiceLocalTapUnsentTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTapFixture Fixture;
	if (!TestTrue(TEXT("a voice chat with a stand-in session is built"), Fixture.Open()))
	{
		return false;
	}
	Fixture.VoiceChat->StartVoiceChat();

	Fixture.VoiceChat->SetChannelVoice(FCrowdyVoiceTapFixture::ChannelId, true, ECrowdyChannelVoiceMode::Listen);
	Fixture.Talk(2);
	TestEqual(TEXT("with spatial voice off and only listening on a channel, nothing is sent"), Fixture.Sent, 0);
	TestEqual(TEXT("and nothing is tapped"), Fixture.Tapped.Num(), 0);

	Fixture.VoiceChat->SetChannelVoice(FCrowdyVoiceTapFixture::ChannelId, true, ECrowdyChannelVoiceMode::Talk);
	TFunction<void(const ICrowdyMessage&)> Send = MoveTemp(Fixture.Bridge->SendMessageFn);
	Fixture.Bridge->SendMessageFn = nullptr;
	Fixture.Talk(2);
	TestEqual(TEXT("with no connection nothing is tapped"), Fixture.Tapped.Num(), 0);

	Fixture.Bridge->SendMessageFn = MoveTemp(Send);
	Fixture.Talk(1);
	TestEqual(TEXT("once connected the frames sent are tapped"), Fixture.Tapped.Num(), 1);
	TestEqual(TEXT("as they are sent"), Fixture.Sent, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceLocalTapFeedTest,
	"CrowdySDK.CrowdyVoice.LocalVoiceTapFeed", CrowdyVoiceTestFlags)
bool FCrowdyVoiceLocalTapFeedTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTapFixture Fixture;
	if (!TestTrue(TEXT("a voice chat with a stand-in session is built"), Fixture.Open()))
	{
		return false;
	}

	TArray<int16> Pcm;
	Pcm.SetNumUninitialized(FCrowdyVoiceMic::FrameSamples + 100);
	for (int32 Index = 0; Index < Pcm.Num(); ++Index)
	{
		Pcm[Index] = CrowdyVoiceTestRampValue(Index);
	}
	TestTrue(TEXT("voice is fed while the microphone is closed"), Fixture.VoiceChat->FeedVoicePcm(Pcm));
	if (!TestEqual(TEXT("a fed whole frame is tapped"), Fixture.Tapped.Num(), 1))
	{
		return false;
	}
	TestEqual(TEXT("as fed"), Fixture.Tapped[0].Samples[7], CrowdyVoiceTestRampValue(7));

	Fixture.VoiceChat->EndVoiceFeed();
	if (!TestEqual(TEXT("ending the feed taps the end"), Fixture.Tapped.Num(), 2))
	{
		return false;
	}
	TestTrue(TEXT("flagged last"), Fixture.Tapped[1].bLast);
	TestEqual(TEXT("starting with the partial frame fed"), Fixture.Tapped[1].Samples[0], CrowdyVoiceTestRampValue(FCrowdyVoiceMic::FrameSamples));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceLocalTapReentryTest,
	"CrowdySDK.CrowdyVoice.LocalVoiceTapListenerStopsVoice", CrowdyVoiceTestFlags)
bool FCrowdyVoiceLocalTapReentryTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTapFixture Fixture;
	if (!TestTrue(TEXT("a voice chat with a stand-in session is built"), Fixture.Open()))
	{
		return false;
	}

	// A listener that releases push-to-talk on the first frame runs after the pump, so the frames it ends follow in order.
	UVoiceChatSubsystem* VoiceChat = Fixture.VoiceChat.Get();
	VoiceChat->OnLocalVoiceFrame.AddLambda([VoiceChat](TConstArrayView<int16>, bool)
	{
		VoiceChat->StopVoiceChat();
	});
	VoiceChat->StartVoiceChat();
	Fixture.Talk(3);
	if (!TestEqual(TEXT("the frames pumped and the end the listener caused are all tapped"), Fixture.Tapped.Num(), 4))
	{
		return false;
	}
	TestFalse(TEXT("the pumped frames come first"), Fixture.Tapped[2].bLast);
	TestTrue(TEXT("then the end"), Fixture.Tapped[3].bLast);
	TestEqual(TEXT("in capture order"), Fixture.Tapped[2].Samples[0], CrowdyVoiceTestRampValue(2 * FCrowdyVoiceMic::FrameSamples));
	TestEqual(TEXT("and the microphone is closed"), VoiceChat->GetMicState(), ECrowdyVoiceMicState::Off);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceLocalTapDeviceChangeTest,
	"CrowdySDK.CrowdyVoice.LocalVoiceTapDeviceChange", CrowdyVoiceTestFlags)
bool FCrowdyVoiceLocalTapDeviceChangeTest::RunTest(const FString& Parameters)
{
	FCrowdyVoiceTapFixture Fixture;
	if (!TestTrue(TEXT("a voice chat with a stand-in session is built"), Fixture.Open()))
	{
		return false;
	}

	Fixture.VoiceChat->StartVoiceChat();
	Fixture.Talk(1);
	TestEqual(TEXT("a frame is tapped while talking"), Fixture.Tapped.Num(), 1);

	// Half a frame captured, then the microphone moves: what was captured goes out and the spurt ends.
	TArray<float> Half;
	Half.SetNumUninitialized(FCrowdyVoiceMic::FrameSamples / 2);
	for (int32 Index = 0; Index < Half.Num(); ++Index)
	{
		Half[Index] = CrowdyVoiceTestRampValue(FCrowdyVoiceMic::FrameSamples + Index) / 32767.0f;
	}
	Fixture.VoiceChat->WriteMicForTest(Half);
	Fixture.Counts.Present.Add(TEXT("usb"));
	Fixture.VoiceChat->SetInputDevice(TEXT("usb"));
	if (!TestEqual(TEXT("choosing another microphone taps the end before it returns"), Fixture.Tapped.Num(), 2))
	{
		return false;
	}
	TestTrue(TEXT("flagged last"), Fixture.Tapped[1].bLast);
	TestEqual(TEXT("holding what was captured"), Fixture.Tapped[1].Samples[0], CrowdyVoiceTestRampValue(FCrowdyVoiceMic::FrameSamples));
	TestEqual(TEXT("padded with silence"), Fixture.Tapped[1].Samples[FCrowdyVoiceMic::FrameSamples - 1], static_cast<int16>(0));
	return true;
}

// The server tells ids apart by their octets and the maps ignore case, so a lowercase twin must not talk as the player it copies.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrowdyVoiceSpeakerKeyTest, "CrowdySDK.CrowdyVoice.ALowercaseIdIsAnotherSpeaker", CrowdyVoiceTestFlags)
bool FCrowdyVoiceSpeakerKeyTest::RunTest(const FString& Parameters)
{
	const FString Upper = TEXT("0123456789ABCDEF0123456789ABCDEF");
	const FString Lower = Upper.ToLower();
	const FString NotHex = TEXT("player-web-000000000000000000000");
	TestEqual(TEXT("a player's key is its actor id"), UVoiceChatSubsystem::SpeakerKeyOf(Upper), Upper);
	const FString LowerKey = UVoiceChatSubsystem::SpeakerKeyOf(Lower);
	TestNotEqual(TEXT("its lowercase twin has another"), LowerKey, Upper);
	TestNotEqual(TEXT("which a sender cannot take by using it as an id"), UVoiceChatSubsystem::SpeakerKeyOf(LowerKey), LowerKey);
	TestEqual(TEXT("an id that is not hex keeps its text"), UVoiceChatSubsystem::SpeakerKeyOf(NotHex), NotHex);

	UVoiceChatSubsystem* VoiceChat = NewObject<UVoiceChatSubsystem>(GetTransientPackage());
	TArray<FString> AskedAbout;
	VoiceChat->ResolveSpeakerUser = [&AskedAbout](const FString& SpeakerUuid, TFunction<void(int64)>) { AskedAbout.Add(SpeakerUuid); };
	VoiceChat->StartPlaybackForTest();
	ON_SCOPE_EXIT
	{
		VoiceChat->EndPlaybackForTest();
		VoiceChat->ResolveSpeakerUser = nullptr;
	};
	VoiceChat->SetChannelVoice(812, true, ECrowdyChannelVoiceMode::Listen);
	FCrowdyVoiceTestTalker Talker;
	VoiceChat->ReceiveChannelAudioForTest(812, Lower, Talker.PacketAt(*this, 0), 0);
	VoiceChat->UpdatePlaybackForTest(500);
	TestTrue(TEXT("whose user is looked up by the id it sends with"), AskedAbout.Num() == 1 && AskedAbout[0].Equals(Lower, ESearchCase::CaseSensitive));
	const TArray<FString> Talkers = VoiceChat->WaitingTalkersForTest();
	if (TestEqual(TEXT("a talker is announced once"), Talkers.Num(), 1))
	{
		TestTrue(TEXT("under the id it sends with, which the server knows, not under the key"), Talkers[0].Equals(Lower, ESearchCase::CaseSensitive));
	}
	return true;
}

#endif
