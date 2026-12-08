// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

// The run-time thread ownership check (SpoutThreadOwner.h). Every test counts violations through
// SpoutThreadOwner::FScopedCapture on the thread that commits them, so a deliberate violation here is
// counted rather than reported, and the thread ownership check in the automation runner stays quiet.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS
#include "SpoutThreadOwner.h"

#if SPOUT_CHECK_THREAD_OWNERS

#include "Async/Async.h"
#include "RenderingThread.h"
#include "SpoutStreamRegistry.h"

#define SPOUT_THREADOWNER_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutThreadOwnerGameThread, "SpoutPlugin.ThreadOwner.GameThreadStateIsOnlyForTheGameThread", SPOUT_THREADOWNER_FLAGS)
bool FSpoutThreadOwnerGameThread::RunTest(const FString&)
{
	{
		SpoutThreadOwner::FScopedCapture Capture;
		SpoutThreadOwner::Check(TEXT("test state"), ESpoutThreadOwner::GameThread);
		TestEqual(TEXT("the game thread may use its own state"), Capture.Num(), 0);
	}

	// The capture is per thread, so the worker counts its own violations.
	const int32 OnWorker = Async(EAsyncExecution::Thread, []()
	{
		SpoutThreadOwner::FScopedCapture Capture;
		SpoutThreadOwner::Check(TEXT("test state"), ESpoutThreadOwner::GameThread);
		return Capture.Num();
	}).Get();
	TestEqual(TEXT("another thread using the game thread's state is one violation"), OnWorker, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutThreadOwnerRenderingThread, "SpoutPlugin.ThreadOwner.RenderingStateIsOnlyForTheRenderingThread", SPOUT_THREADOWNER_FLAGS)
bool FSpoutThreadOwnerRenderingThread::RunTest(const FString&)
{
	int32 OnRenderingThread = -1;
	ENQUEUE_RENDER_COMMAND(SpoutThreadOwnerRenderingCheck)([&OnRenderingThread](FRHICommandListImmediate&)
	{
		SpoutThreadOwner::FScopedCapture Capture;
		SpoutThreadOwner::Check(TEXT("test state"), ESpoutThreadOwner::RenderingThread);
		OnRenderingThread = Capture.Num();
	});
	FlushRenderingCommands();
	TestEqual(TEXT("the rendering thread may use its own state"), OnRenderingThread, 0);

	{
		SpoutThreadOwner::FScopedCapture Capture;
		SpoutThreadOwner::Check(TEXT("test state"), ESpoutThreadOwner::RenderingThread);
		// Without threaded rendering the game thread renders, and owns that state too.
		TestEqual(TEXT("the game thread using the rendering thread's state is a violation only when rendering is threaded"),
			Capture.Num(), GIsThreadedRendering ? 1 : 0);
	}

	{
		SpoutThreadOwner::FScopedCapture Capture;
		{
			const SpoutThreadOwner::FScopedFlushedRenderingThread Flushed;
			SpoutThreadOwner::Check(TEXT("test state"), ESpoutThreadOwner::RenderingThread);
		}
		TestEqual(TEXT("after a flush, a test on the game thread may read the rendering thread's state"), Capture.Num(), 0);
		SpoutThreadOwner::Check(TEXT("test state"), ESpoutThreadOwner::RenderingThread);
		TestEqual(TEXT("and only while the flushed scope lasts"), Capture.Num(), GIsThreadedRendering ? 1 : 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutThreadOwnerReceiverEntry, "SpoutPlugin.ThreadOwner.AReceiverEntryChecksBothOfItsOwners", SPOUT_THREADOWNER_FLAGS)
bool FSpoutThreadOwnerReceiverEntry::RunTest(const FString&)
{
	const FName Name(TEXT("SpoutThreadOwnerTestReceiver"));
	const TSharedPtr<FSpoutReceiverEntry> Entry = FSpoutStreamRegistry::Get().FindOrAddReceiver(Name);
	if (!TestTrue(TEXT("a receiver entry exists"), Entry.IsValid()))
	{
		return false;
	}

	{
		SpoutThreadOwner::FScopedCapture Capture;
		Entry->Game().bAsyncReceiveRequested = false;
		TestEqual(TEXT("the game thread may use the entry's game state"), Capture.Num(), 0);
		(void)Entry->Render().ReceivedFrameNumber;
		TestEqual(TEXT("but not its render state while rendering is threaded"), Capture.Num(), GIsThreadedRendering ? 1 : 0);
	}

	int32 RenderViolations = -1;
	int32 GameViolations = -1;
	ENQUEUE_RENDER_COMMAND(SpoutThreadOwnerReceiverEntry)([Entry, &RenderViolations, &GameViolations](FRHICommandListImmediate&)
	{
		SpoutThreadOwner::FScopedCapture Capture;
		(void)Entry->Render().ReceivedFrameNumber;
		RenderViolations = Capture.Num();
		(void)Entry->Game().bAsyncReceiveRequested;
		GameViolations = Capture.Num() - RenderViolations;
	});
	FlushRenderingCommands();
	TestEqual(TEXT("the rendering thread may use the entry's render state"), RenderViolations, 0);
	TestEqual(TEXT("but not its game state while rendering is threaded"), GameViolations, GIsThreadedRendering ? 1 : 0);

	FSpoutStreamRegistry::Get().Remove(Name, ESpoutType::Receiver);
	return true;
}

#endif
#endif
