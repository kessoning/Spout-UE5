// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
//
// Frame sync event and per-frame data buffer. Both are named kernel objects shared with other Spout
// applications, so these tests pin the names and the byte layout the Spout SDK uses, the bounded
// locking, and the cases where another process created the object first. The camera record that
// camera senders publish as frame data is a documented format, so its keys are pinned too.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS && PLATFORM_WINDOWS
#include "SpoutCameraRecord.h"
#include "SpoutFrameData.h"
#include "SpoutSenderExtras.h"
#include "SpoutSyncEvent.h"
#include "Containers/StringConv.h"
#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "HAL/Thread.h"
#include "Camera/CameraTypes.h"
#include "Misc/Guid.h"

#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <limits>

#define SPOUT_FRAMEDATA_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

namespace
{
	FString UniqueSenderName(const TCHAR* Prefix)
	{
		return FString::Printf(TEXT("%s_%s"), Prefix, *FGuid::NewGuid().ToString(EGuidFormats::Short));
	}

	FString PayloadText(const TArray<ANSICHAR>& Bytes)
	{
		return FString(Bytes.Num(), Bytes.GetData());
	}

	/** Holds a named mutex on another thread until released, so the test thread sees it as busy. */
	class FForeignMutexHolder
	{
	public:
		explicit FForeignMutexHolder(const ANSICHAR* MutexName)
		{
			Name.Append(MutexName, static_cast<int32>(std::strlen(MutexName)) + 1);
			Acquired = FPlatformProcess::GetSynchEventFromPool(true);
			Release = FPlatformProcess::GetSynchEventFromPool(true);
			Thread = FThread(TEXT("SpoutFrameDataMutexHolder"), [this]()
			{
				HANDLE Mutex = ::CreateMutexA(nullptr, /*bInitialOwner*/ 0, Name.GetData());
				if (Mutex && ::WaitForSingleObject(Mutex, 1000) == WAIT_OBJECT_0)
				{
					bHeld = true;
					Acquired->Trigger();
					Release->Wait();
					::ReleaseMutex(Mutex);
				}
				else
				{
					Acquired->Trigger();
				}
				if (Mutex)
				{
					::CloseHandle(Mutex);
				}
			});
			Acquired->Wait(2000);
		}
		~FForeignMutexHolder()
		{
			Release->Trigger();
			Thread.Join();
			FPlatformProcess::ReturnSynchEventToPool(Acquired);
			FPlatformProcess::ReturnSynchEventToPool(Release);
		}
		bool IsHeld() const { return bHeld; }

	private:
		TArray<ANSICHAR> Name;
		FEvent* Acquired = nullptr;
		FEvent* Release = nullptr;
		FThread Thread;
		std::atomic<bool> bHeld{ false };
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSyncEventNames, "SpoutPlugin.FrameSync.EventNameMatchesSdk", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutSyncEventNames::RunTest(const FString&)
{
	TArray<ANSICHAR> Name;
	TestTrue(TEXT("a normal name is accepted"), SpoutSyncEvent::MakeName("Unreal Camera", Name));
	TestEqual(TEXT("the SDK suffix is appended"), FString(ANSI_TO_TCHAR(Name.GetData())), FString(TEXT("Unreal Camera_Sync_Event")));
	TestFalse(TEXT("an empty name is refused"), SpoutSyncEvent::MakeName("", Name));
	TestFalse(TEXT("a null name is refused"), SpoutSyncEvent::MakeName(nullptr, Name));

	// The SDK formats "<name>_Sync_Event" into 256 bytes, so 244 name bytes is the longest that fits.
	TArray<ANSICHAR> Long;
	Long.Init('a', 244);
	Long.Add('\0');
	TestTrue(TEXT("the longest name that fits the SDK buffer is accepted"), SpoutSyncEvent::MakeName(Long.GetData(), Name));
	TestEqual(TEXT("with its terminator it fills the buffer exactly"), Name.Num(), 256);
	Long.Insert('a', 0);
	TestFalse(TEXT("one byte more is refused"), SpoutSyncEvent::MakeName(Long.GetData(), Name));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSyncEventSignalWait, "SpoutPlugin.FrameSync.SignalWakesOneWaitPerFrame", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutSyncEventSignalWait::RunTest(const FString&)
{
	const FString Sender = UniqueSenderName(TEXT("SpoutSyncTest"));
	const auto Utf8 = StringCast<ANSICHAR>(*Sender);

	FSpoutSyncEventWaiter Waiter;
	TestFalse(TEXT("a receiver does not create the event when no sender signals"), Waiter.TryOpen(Utf8.Get()));

	FSpoutSyncEventSignal Signal;
	TestTrue(TEXT("the sender creates the event"), Signal.Open(Utf8.Get()));
	TestTrue(TEXT("the receiver then opens it"), Waiter.TryOpen(Utf8.Get()));
	TestFalse(TEXT("the event starts clear"), Waiter.Wait(0));

	Signal.Signal();
	TestTrue(TEXT("a signal wakes the wait"), Waiter.Wait(0));
	TestFalse(TEXT("the event resets after waking one wait"), Waiter.Wait(0));

	Signal.Signal();
	Signal.Signal();
	TestTrue(TEXT("signals do not count up: the first wait wakes"), Waiter.Wait(0));
	TestFalse(TEXT("and the second does not"), Waiter.Wait(0));

	// An SDK application sees the same kernel object under the same name.
	TArray<ANSICHAR> Name;
	SpoutSyncEvent::MakeName(Utf8.Get(), Name);
	HANDLE Sdk = ::OpenEventA(EVENT_ALL_ACCESS, /*bInheritHandle*/ 1, Name.GetData());
	TestNotNull(TEXT("the event is visible to other applications by its SDK name"), Sdk);
	if (Sdk)
	{
		::SetEvent(Sdk);
		TestTrue(TEXT("a signal from another application wakes the plugin's wait"), Waiter.Wait(0));
		::CloseHandle(Sdk);
	}

	Signal.Close();
	Waiter.Close();
	TestFalse(TEXT("closing both ends destroys the event"), Waiter.TryOpen(Utf8.Get()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutFrameDataHeader, "SpoutPlugin.FrameData.CapacityHeaderParsing", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutFrameDataHeader::RunTest(const FString&)
{
	using SpoutFrameData::ParseCapacityHeader;
	char Header[16] = {};
	_itoa_s(4096, Header, 16, 10);
	TestEqual(TEXT("an SDK header is read back"), ParseCapacityHeader(Header, 1 << 20), 4096);
	TestEqual(TEXT("a value above the limit is refused"), ParseCapacityHeader(Header, 4095), -1);

	const char Empty[16] = {};
	TestEqual(TEXT("an empty header is refused"), ParseCapacityHeader(Empty, 1 << 20), -1);
	const char NotDigits[16] = "12ab";
	TestEqual(TEXT("non-digits are refused"), ParseCapacityHeader(NotDigits, 1 << 20), -1);
	char Unterminated[16];
	std::memset(Unterminated, '9', sizeof(Unterminated));
	TestEqual(TEXT("an unterminated header overflowing the limit is refused"), ParseCapacityHeader(Unterminated, 1 << 20), -1);
	char Ones[16];
	std::memset(Ones, '1', sizeof(Ones));
	TestEqual(TEXT("byte 15 is never part of the header"), ParseCapacityHeader(Ones, MAX_int32), -1);
	TestEqual(TEXT("a null header is refused"), ParseCapacityHeader(nullptr, 100), -1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutFrameDataRoundTrip, "SpoutPlugin.FrameData.WriteReadRoundTripUsesSdkLayout", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutFrameDataRoundTrip::RunTest(const FString&)
{
	const FString Sender = UniqueSenderName(TEXT("SpoutDataTest"));
	const auto Utf8 = StringCast<ANSICHAR>(*Sender);

	FSpoutFrameDataReader Reader;
	TestFalse(TEXT("a reader does not create a buffer for a sender without data"), Reader.TryOpen(Utf8.Get()));

	FSpoutFrameDataWriter Writer;
	TestTrue(TEXT("the writer creates the buffer"), Writer.Open(Utf8.Get(), 256, 100));
	TestEqual(TEXT("the requested capacity is kept"), Writer.GetCapacity(), 256);
	TestTrue(TEXT("the reader opens it"), Reader.TryOpen(Utf8.Get()));

	TArray<ANSICHAR> Read;
	TestTrue(TEXT("a new buffer reads as empty"), Reader.Read(Read, 100));
	TestEqual(TEXT("and holds no text"), Read.Num(), 0);

	const ANSICHAR Json[] = "{\"frame\":12,\"fov\":90.0}";
	const int32 JsonBytes = static_cast<int32>(std::strlen(Json));
	TestTrue(TEXT("a payload within capacity is written"), Writer.Write(Json, JsonBytes, 100) == SpoutFrameData::EWriteResult::Written);
	TestTrue(TEXT("and read back"), Reader.Read(Read, 100));
	TestEqual(TEXT("byte for byte"), PayloadText(Read), FString(ANSI_TO_TCHAR(Json)));

	const ANSICHAR Short[] = "ok";
	Writer.Write(Short, 2, 100);
	Reader.Read(Read, 100);
	TestEqual(TEXT("a shorter payload is not followed by the old one's tail"), PayloadText(Read), FString(TEXT("ok")));

	TArray<ANSICHAR> Big;
	Big.Init('x', 257);
	TestTrue(TEXT("a payload above capacity is refused, not truncated"), Writer.Write(Big.GetData(), Big.Num(), 100) == SpoutFrameData::EWriteResult::TooLarge);
	Reader.Read(Read, 100);
	TestEqual(TEXT("and the previous payload stays"), PayloadText(Read), FString(TEXT("ok")));
	TestTrue(TEXT("exactly the capacity fits"), Writer.Write(Big.GetData(), 256, 100) == SpoutFrameData::EWriteResult::Written);
	Reader.Read(Read, 100);
	TestEqual(TEXT("and is read back whole"), Read.Num(), 256);

	// The raw layout, as an SDK ReadMemoryBuffer call would see it.
	TArray<ANSICHAR> MapName;
	SpoutFrameData::MakeName(Utf8.Get(), "_map", MapName);
	HANDLE Raw = ::OpenFileMappingA(FILE_MAP_READ, /*bInheritHandle*/ 0, MapName.GetData());
	TestNotNull(TEXT("the buffer is visible under the SDK's map name"), Raw);
	if (Raw)
	{
		const char* View = static_cast<const char*>(::MapViewOfFile(Raw, FILE_MAP_READ, 0, 0, 0));
		if (TestNotNull(TEXT("the raw view maps"), View))
		{
			TestEqual(TEXT("bytes 0..15 hold the capacity as decimal text"), atoi(View), 256);
			TestEqual(TEXT("the payload starts at byte 16"), View[16], 'x');
			TestEqual(TEXT("and is null-terminated"), View[16 + 256], '\0');
			::UnmapViewOfFile(View);
		}
		::CloseHandle(Raw);
	}

	TestTrue(TEXT("an empty write clears the text"), Writer.Write(nullptr, 0, 100) == SpoutFrameData::EWriteResult::Written);
	Reader.Read(Read, 100);
	TestEqual(TEXT("cleared"), Read.Num(), 0);

	Writer.Close();
	TestTrue(TEXT("a closed writer refuses writes"), Writer.Write(Short, 2, 100) == SpoutFrameData::EWriteResult::NotOpen);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutFrameDataSdkInterop, "SpoutPlugin.FrameData.ReadsSdkWrittenBufferAndJoinsExistingMapping", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutFrameDataSdkInterop::RunTest(const FString&)
{
	const FString Sender = UniqueSenderName(TEXT("SpoutDataSdk"));
	const auto Utf8 = StringCast<ANSICHAR>(*Sender);
	TArray<ANSICHAR> MapName, MutexName;
	SpoutFrameData::MakeName(Utf8.Get(), "_map", MapName);
	SpoutFrameData::MakeName(Utf8.Get(), "_map_mutex", MutexName);

	// What spoutGL::CreateMemoryBuffer + WriteMemoryBuffer leave behind for a 100-byte buffer.
	const int32 SdkCapacity = 100;
	HANDLE SdkMutex = ::CreateMutexA(nullptr, /*bInitialOwner*/ 0, MutexName.GetData());
	HANDLE SdkMap = ::CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, SdkCapacity + 32, MapName.GetData());
	char* SdkView = SdkMap ? static_cast<char*>(::MapViewOfFile(SdkMap, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
	if (!TestNotNull(TEXT("the SDK-style buffer is created"), SdkView) || !TestNotNull(TEXT("with its mutex"), SdkMutex))
	{
		return false;
	}
	_itoa_s(SdkCapacity, SdkView, 16, 10);
	const char SdkText[] = "from another application";
	std::memcpy(SdkView + 16, SdkText, sizeof(SdkText));

	FSpoutFrameDataReader Reader;
	TArray<ANSICHAR> Read;
	TestTrue(TEXT("the reader opens an SDK buffer"), Reader.TryOpen(Utf8.Get()));
	TestTrue(TEXT("and reads it"), Reader.Read(Read, 100));
	TestEqual(TEXT("up to the terminator"), PayloadText(Read), FString(ANSI_TO_TCHAR(SdkText)));

	// A writer that finds the mapping already there keeps its readers' capacity.
	FSpoutFrameDataWriter Writer;
	TestTrue(TEXT("the writer joins the existing buffer"), Writer.Open(Utf8.Get(), 4096, 100));
	TestEqual(TEXT("limited to the capacity the existing header declares"), Writer.GetCapacity(), SdkCapacity);
	TestEqual(TEXT("the header is left as it was"), atoi(SdkView), SdkCapacity);
	TestTrue(TEXT("the writer's text replaces the SDK's"), Writer.Write("mine", 4, 100) == SpoutFrameData::EWriteResult::Written);
	TestEqual(TEXT("as an SDK reader sees it"), FString(ANSI_TO_TCHAR(SdkView + 16)), FString(TEXT("mine")));

	// A mapping without a header, as an SDK receiver leaves it when it asks before any sender
	// exists, gets one written for the space actually available.
	Writer.Close();
	std::memset(SdkView, 0, 16);
	TestTrue(TEXT("the writer joins a headerless buffer"), Writer.Open(Utf8.Get(), 64, 100));
	TestEqual(TEXT("keeping the requested capacity that fits"), Writer.GetCapacity(), 64);
	TestEqual(TEXT("and writes the header"), atoi(SdkView), 64);

	Writer.Close();
	Reader.Close();
	::UnmapViewOfFile(SdkView);
	::CloseHandle(SdkMap);
	::CloseHandle(SdkMutex);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutFrameDataBusy, "SpoutPlugin.FrameData.BusyMutexNeverBlocksPastTimeout", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutFrameDataBusy::RunTest(const FString&)
{
	const FString Sender = UniqueSenderName(TEXT("SpoutDataBusy"));
	const auto Utf8 = StringCast<ANSICHAR>(*Sender);
	TArray<ANSICHAR> MutexName;
	SpoutFrameData::MakeName(Utf8.Get(), "_map_mutex", MutexName);

	FSpoutFrameDataWriter Writer;
	FSpoutFrameDataReader Reader;
	TestTrue(TEXT("the buffer opens"), Writer.Open(Utf8.Get(), 128, 100) && Reader.TryOpen(Utf8.Get()));
	Writer.Write("before", 6, 100);

	{
		FForeignMutexHolder Holder(MutexName.GetData());
		if (!TestTrue(TEXT("another thread holds the buffer's mutex"), Holder.IsHeld()))
		{
			return false;
		}
		const double Start = FPlatformTime::Seconds();
		TestTrue(TEXT("a write reports the buffer busy"), Writer.Write("during", 6, 5) == SpoutFrameData::EWriteResult::Busy);
		TArray<ANSICHAR> Read;
		Read.Append("kept", 4);
		TestFalse(TEXT("a read reports failure"), Reader.Read(Read, 5));
		TestEqual(TEXT("and leaves the caller's last text alone"), PayloadText(Read), FString(TEXT("kept")));
		TestTrue(TEXT("neither waits much beyond its timeout"), FPlatformTime::Seconds() - Start < 0.5);
	}

	TArray<ANSICHAR> Read;
	TestTrue(TEXT("once released the buffer reads again"), Reader.Read(Read, 100));
	TestEqual(TEXT("with the last text that was written"), PayloadText(Read), FString(TEXT("before")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSenderExtrasSettings, "SpoutPlugin.FrameData.SenderSettingsPerName", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutSenderExtrasSettings::RunTest(const FString&)
{
	using namespace SpoutSenderExtras;
	TestEqual(TEXT("a buffer is at least one page"), ResolveCapacity(0), 4096);
	TestEqual(TEXT("and rounded up to whole pages"), ResolveCapacity(5000), 8192);
	TestEqual(TEXT("and at most 1 MB"), ResolveCapacity(64 * 1024 * 1024), SpoutFrameData::MaxCapacityBytes);

	const FName Name(*UniqueSenderName(TEXT("SpoutExtrasSettings")));
	TestTrue(TEXT("an empty name is refused"), SetFrameData(NAME_None, TEXT("x"), 4096) == ESetFrameDataResult::InvalidName);
	TestTrue(TEXT("a text longer than its buffer is refused"), SetFrameData(Name, FString::ChrN(5000, TEXT('a')), 4096) == ESetFrameDataResult::TooLarge);
	TestFalse(TEXT("and sets nothing"), Capture(Name).FrameData.IsValid());

	// Multi-byte characters count in UTF-8 bytes.
	TestTrue(TEXT("a text is set"), SetFrameData(Name, TEXT("café"), 4096) == ESetFrameDataResult::Set);
	FSpoutSendExtras Extras = Capture(Name);
	TestTrue(TEXT("a capture says it was captured"), Extras.bCaptured);
	if (TestTrue(TEXT("and carries the text"), Extras.FrameData.IsValid()))
	{
		TestEqual(TEXT("as UTF-8"), Extras.FrameData->Bytes.Num(), 5);
		TestEqual(TEXT("with the buffer size asked for"), Extras.FrameData->CapacityBytes, 4096);
	}
	TestFalse(TEXT("frame sync is off by default"), Extras.bSignalFrameSync);

	const FSpoutFramePayloadPtr First = Extras.FrameData;
	SetFrameData(Name, TEXT("next"), 4096);
	TestTrue(TEXT("a frame captured earlier keeps its own text"), First.IsValid() && First->Bytes.Num() == 5);

	SetFrameSync(Name, true);
	TestTrue(TEXT("frame sync is set per name"), Capture(Name).bSignalFrameSync);
	TestFalse(TEXT("and not for other names"), Capture(FName(*UniqueSenderName(TEXT("SpoutExtrasOther")))).bSignalFrameSync);

	const FSpoutSendExtras Kept = Capture(Name);
	Forget(Name);
	TestTrue(TEXT("closing the sender forgets its text"), Capture(Name).IsEmpty());
	Restore(Name, Kept);
	TestTrue(TEXT("publishing a name again restores both"), Capture(Name).FrameData == Kept.FrameData && Capture(Name).bSignalFrameSync);

	SetFrameSync(Name, false);
	TestTrue(TEXT("frame sync turns off"), !Capture(Name).bSignalFrameSync);
	Forget(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSenderExtrasPublish, "SpoutPlugin.FrameData.PublishWritesDataBeforeFrameAndSignalsAfter", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutSenderExtrasPublish::RunTest(const FString&)
{
	const FString Sender = UniqueSenderName(TEXT("SpoutExtrasPublish"));
	const FName Name(*Sender);
	const auto Utf8 = StringCast<ANSICHAR>(*Sender);

	auto MakeExtras = [](const ANSICHAR* Text, int32 Capacity, bool bSync)
	{
		TSharedRef<FSpoutFramePayload, ESPMode::ThreadSafe> Payload = MakeShared<FSpoutFramePayload, ESPMode::ThreadSafe>();
		Payload->Bytes.Append(Text, static_cast<int32>(std::strlen(Text)));
		Payload->CapacityBytes = Capacity;
		FSpoutSendExtras Extras;
		Extras.FrameData = Payload;
		Extras.bSignalFrameSync = bSync;
		Extras.bCaptured = true;
		return Extras;
	};

	FSpoutSenderPublishExtras Publish;
	FSpoutSyncEventWaiter Waiter;
	FSpoutFrameDataReader Reader;
	TArray<ANSICHAR> Read;

	TestFalse(TEXT("nothing exists before a frame is published"), Reader.TryOpen(Utf8.Get()) || Waiter.TryOpen(Utf8.Get()));

	const FSpoutSendExtras One = MakeExtras("one", 4096, true);
	Publish.BeforePublish(Name, Utf8.Get(), One);
	TestTrue(TEXT("the first publish creates the data buffer"), Reader.TryOpen(Utf8.Get()) && Reader.Read(Read, 100));
	TestEqual(TEXT("holding the frame's text"), PayloadText(Read), FString(TEXT("one")));
	Publish.AfterPublish(Name, Utf8.Get(), One);
	TestTrue(TEXT("and the frame sync event"), Waiter.TryOpen(Utf8.Get()));

	Publish.AfterPublish(Name, Utf8.Get(), One);
	TestTrue(TEXT("each publish signals the event"), Waiter.Wait(0));
	TestFalse(TEXT("once"), Waiter.Wait(0));

	// The same text is not written again: another writer's text stays until the sender's text changes.
	{
		FSpoutFrameDataWriter Other;
		TestTrue(TEXT("another writer joins the buffer"), Other.Open(Utf8.Get(), 4096, 100));
		Other.Write("other", 5, 100);
		Publish.BeforePublish(Name, Utf8.Get(), One);
		TestTrue(TEXT("the buffer reads"), Reader.Read(Read, 100));
		TestEqual(TEXT("an unchanged text is not written again"), PayloadText(Read), FString(TEXT("other")));
	}

	const FSpoutSendExtras Two = MakeExtras("two", 4096, false);
	Publish.BeforePublish(Name, Utf8.Get(), Two);
	Reader.Read(Read, 100);
	TestEqual(TEXT("a new text is written with the next frame"), PayloadText(Read), FString(TEXT("two")));
	Publish.AfterPublish(Name, Utf8.Get(), Two);
	TestFalse(TEXT("a frame without frame sync does not signal"), Waiter.Wait(0));

	// The buffer keeps the size it was created with: a longer text is skipped whole, never cut.
	AddExpectedMessage(TEXT("does not fit its buffer"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	TArray<ANSICHAR> Long;
	Long.Init('x', 5000);
	Long.Add('\0');
	Publish.BeforePublish(Name, Utf8.Get(), MakeExtras(Long.GetData(), 8192, false));
	Reader.Read(Read, 100);
	TestEqual(TEXT("a text larger than the buffer is not published"), PayloadText(Read), FString(TEXT("two")));

	Publish.Close();
	Reader.Close();
	Waiter.Close();
	TestFalse(TEXT("closing the sender's side releases the buffer"), Reader.TryOpen(Utf8.Get()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutCameraRecordFormat, "SpoutPlugin.FrameData.CameraRecordFormatAndRoundTrip", SPOUT_FRAMEDATA_FLAGS)
bool FSpoutCameraRecordFormat::RunTest(const FString&)
{
	FMinimalViewInfo View;
	View.Location = FVector(1234567.5, -20.25, 300.0);
	View.Rotation = FRotator(-10.5, 90.0, 0.25);
	View.FOV = 72.5f;
	View.ProjectionMode = ECameraProjectionMode::Perspective;
	View.OrthoWidth = 512.0f;
	const FSpoutCameraData Made = SpoutCameraRecord::Make(View, FIntPoint(1920, 1080), nullptr);
	TestEqual(TEXT("Make: frame is the engine frame"), Made.Frame, static_cast<int64>(GFrameCounter));
	TestEqual(TEXT("Make: no world gives time 0"), Made.Time, 0.0);
	TestTrue(TEXT("Make: the view's values"), Made.Location == View.Location && Made.Rotation == View.Rotation
		&& Made.FieldOfView == 72.5f && !Made.bOrthographic && Made.Width == 1920 && Made.Height == 1080);

	FSpoutCameraData Data = Made;
	Data.Frame = 9876543210LL;
	Data.Time = 12.5;
	Data.Timecode = TEXT("01:02:03:04");
	Data.TimecodeRate = FFrameRate(30000, 1001);
	const FString Json = SpoutCameraRecord::ToJson(Data);
	TestFalse(TEXT("one line"), Json.Contains(TEXT("\n")));
	for (const TCHAR* Key : { TEXT("\"type\":\"spout-camera\""), TEXT("\"version\":1"), TEXT("\"frame\":9876543210"), TEXT("\"time\":12.5"),
		TEXT("\"timecode\":\"01:02:03:04\""), TEXT("\"timecodeRate\":[30000,1001]"), TEXT("\"location\":[1234567.5,-20.25,300]"),
		TEXT("\"rotation\":[-10.5,90,0.25]"), TEXT("\"fov\":72.5"), TEXT("\"projection\":\"perspective\""), TEXT("\"orthoWidth\":512"),
		TEXT("\"width\":1920"), TEXT("\"height\":1080") })
	{
		TestTrue(FString::Printf(TEXT("the record has %s: %s"), Key, *Json), Json.Contains(Key));
	}

	FSpoutCameraData Read;
	TestTrue(TEXT("the record parses"), SpoutCameraRecord::FromJson(Json, Read));
	TestEqual(TEXT("frame"), Read.Frame, Data.Frame);
	TestEqual(TEXT("time"), Read.Time, Data.Time);
	TestEqual(TEXT("timecode"), Read.Timecode, Data.Timecode);
	TestTrue(TEXT("timecode rate"), Read.TimecodeRate == Data.TimecodeRate);
	TestTrue(TEXT("location"), Read.Location.Equals(Data.Location, 0.01));
	TestTrue(TEXT("rotation"), Read.Rotation.Equals(Data.Rotation, 0.0001));
	TestEqual(TEXT("fov"), Read.FieldOfView, Data.FieldOfView);
	TestTrue(TEXT("size"), Read.Width == 1920 && Read.Height == 1080);

	// No timecode: the keys are left out and read back empty.
	Data.Timecode.Reset();
	Data.bOrthographic = true;
	Data.Location.X = std::numeric_limits<double>::quiet_NaN();
	const FString NoTimecode = SpoutCameraRecord::ToJson(Data);
	TestFalse(TEXT("no timecode key without a timecode"), NoTimecode.Contains(TEXT("timecode")));
	TestTrue(TEXT("orthographic"), NoTimecode.Contains(TEXT("\"projection\":\"orthographic\"")));
	TestTrue(TEXT("a value that is not finite is written as 0"), NoTimecode.Contains(TEXT("\"location\":[0,-20.25,300]")));
	TestTrue(TEXT("and parses"), SpoutCameraRecord::FromJson(NoTimecode, Read) && Read.Timecode.IsEmpty() && Read.bOrthographic);

	// Readers tolerate keys they do not know and keep defaults for keys that are missing.
	TestTrue(TEXT("unknown keys are ignored"), SpoutCameraRecord::FromJson(TEXT("{\"type\":\"spout-camera\",\"version\":2,\"lens\":{\"focal\":35},\"fov\":40}"), Read)
		&& Read.FieldOfView == 40.0f && Read.Width == 0 && Read.Location.IsZero());

	// Anything else is refused and leaves the output alone.
	Read.Width = 77;
	TestFalse(TEXT("another type is refused"), SpoutCameraRecord::FromJson(TEXT("{\"type\":\"other\",\"width\":5}"), Read));
	TestFalse(TEXT("plain text is refused"), SpoutCameraRecord::FromJson(TEXT("hello"), Read));
	TestFalse(TEXT("empty text is refused"), SpoutCameraRecord::FromJson(FString(), Read));
	TestFalse(TEXT("a JSON array is refused"), SpoutCameraRecord::FromJson(TEXT("[1,2]"), Read));
	TestEqual(TEXT("a refused text leaves the output unchanged"), Read.Width, 77);
	TestTrue(TEXT("the record fits the default frame data buffer"), FTCHARToUTF8(*Json).Length() < SpoutFrameData::DefaultCapacityBytes);
	return true;
}

#endif // SPOUT_WITH_TESTS && PLATFORM_WINDOWS
