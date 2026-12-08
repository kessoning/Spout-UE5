// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

// The receive attempt as FSpoutFrameSync performs it, on the SDK count model (SpoutSdkCountModel.h).
//
// The notification state itself (SpoutNotificationState.h) is tested transition by transition,
// without Unreal, in Tests/Native/SpoutNotificationTests.cpp. These tests cover what that cannot:
// the frame sync's locking and access scope around it and the two completion orders (GPU: while
// access is held; CPU: after it was released).
//
// A helper performs one receive attempt in the receive path's own order of calls:
//   the read -> access -> copy -> completion.
// Publications are placed by the model: before the attempt or between the read and the access.
//
// Expectations are written out by hand per scenario; the frame count is only ever a notification
// here, and no expectation depends on two counts being equal.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS && PLATFORM_WINDOWS
#include "SpoutFrameSync.h"
#include "SpoutSdkCountModel.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"

#define SPOUT_NOTIFICATION_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

namespace
{
	void* const NotifyFakeTexture = reinterpret_cast<void*>(static_cast<UPTRINT>(0xB200));

	enum class EOrder { Gpu, Cpu };
	const EOrder BothOrders[] = { EOrder::Gpu, EOrder::Cpu };
	const TCHAR* OrderName(EOrder Order) { return Order == EOrder::Gpu ? TEXT("GPU order") : TEXT("CPU order"); }

	struct FAttempt
	{
		bool bTransfer = false;      // the read found a frame owed
		bool bAcquired = false;
		bool bCompleted = false;     // the copy reached its completion point
		bool bDelivered = false;     // what CompleteTransfer returned
	};

	/**
	 * One receive attempt in the order the receive paths use. bCopySucceeds false models a failed
	 * copy, completion wait, map or upload: the completion point is not reached.
	 */
	FAttempt RunAttempt(FSpoutFrameSync& Sync, EOrder Order, bool bCopySucceeds = true)
	{
		FAttempt Out;
		Out.bTransfer = Sync.ConsumeNewFrame();
		if (!Out.bTransfer) return Out;
		bool bCopied = false;
		{
			FSpoutTextureAccessScope Access(Sync, NotifyFakeTexture);
			Out.bAcquired = Access.IsAcquired();
			if (!Out.bAcquired) return Out;
			bCopied = bCopySucceeds;
			if (bCopied && Order == EOrder::Gpu)
			{
				// GPU path: the completion point is inside the access scope.
				Out.bCompleted = true;
				Out.bDelivered = Sync.CompleteTransfer();
			}
		}
		if (bCopied && Order == EOrder::Cpu)
		{
			// CPU path: access was released; the map and the upload succeeded.
			Out.bCompleted = true;
			Out.bDelivered = Sync.CompleteTransfer();
		}
		return Out;
	}

	TUniquePtr<FSpoutFrameSync> MakeNotifySync(FSpoutSdkCountModelBackend*& OutFake, const ANSICHAR* Name, int64 Publications = 100)
	{
		TUniquePtr<FSpoutSdkCountModelBackend> Owned = MakeUnique<FSpoutSdkCountModelBackend>();
		OutFake = Owned.Get();
		OutFake->SetPublications(Publications);
		TUniquePtr<FSpoutFrameSync> Sync = MakeUnique<FSpoutFrameSync>(MoveTemp(Owned));
		Sync->Open(Name);
		return Sync;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutNotificationLatch, "SpoutPlugin.Notification.TheAttemptIsThePendingLatch", SPOUT_NOTIFICATION_FLAGS)
bool FSpoutNotificationLatch::RunTest(const FString&)
{
	for (const EOrder Order : BothOrders)
	{
		FSpoutSdkCountModelBackend* Fake = nullptr;
		TUniquePtr<FSpoutFrameSync> Sync = MakeNotifySync(Fake, "SpoutNotifyLatch");
		const TCHAR* Name = OrderName(Order);

		// One publication, one read, one copy. Exactly one SDK query per attempt.
		int32 Queries = Fake->NewFrameQueries;
		FAttempt A = RunAttempt(*Sync, Order);
		TestTrue(FString::Printf(TEXT("%s: the first read is new and its copy is a delivery"), Name), A.bTransfer && A.bCompleted && A.bDelivered);
		TestEqual(FString::Printf(TEXT("%s: one SDK query for the attempt"), Name), Fake->NewFrameQueries - Queries, 1);

		// Nothing published: the read finds nothing and nothing is transferred.
		Queries = Fake->NewFrameQueries;
		A = RunAttempt(*Sync, Order);
		TestFalse(FString::Printf(TEXT("%s: nothing new, no transfer"), Name), A.bTransfer);
		TestEqual(FString::Printf(TEXT("%s: still one SDK query"), Name), Fake->NewFrameQueries - Queries, 1);
		TestEqual(FString::Printf(TEXT("%s: no access was attempted"), Name), Fake->AccessAttempts, 1);

		// Published, then published again before access: both are in the texture; the SDK reports the
		// second one new again at the next read, and it is copied again.
		Fake->Publish();
		Fake->PublishAtNextAccess = 1;
		A = RunAttempt(*Sync, Order);
		TestTrue(FString::Printf(TEXT("%s: delivered"), Name), A.bDelivered);
		A = RunAttempt(*Sync, Order);
		TestTrue(FString::Printf(TEXT("%s: the publication made before the access is reported new at the next read and copied again"), Name), A.bTransfer && A.bDelivered);
		A = RunAttempt(*Sync, Order);
		TestFalse(FString::Printf(TEXT("%s: then nothing"), Name), A.bTransfer);

		// A refused access keeps the frame pending; a failed copy too.
		Fake->Publish();
		Fake->FailAccessAttempts = 1;
		A = RunAttempt(*Sync, Order);
		TestTrue(FString::Printf(TEXT("%s: refused access: nothing completed"), Name), A.bTransfer && !A.bAcquired && !A.bCompleted);
		TestTrue(FString::Printf(TEXT("%s: the frame stays pending"), Name), Sync->HasPendingFrame());
		A = RunAttempt(*Sync, Order, false);
		TestTrue(FString::Printf(TEXT("%s: failed copy: acquired, not completed"), Name), A.bAcquired && !A.bCompleted);
		TestTrue(FString::Printf(TEXT("%s: still pending"), Name), Sync->HasPendingFrame());
		A = RunAttempt(*Sync, Order);
		TestTrue(FString::Printf(TEXT("%s: the retry delivers without a new notification"), Name), A.bDelivered && !Sync->HasPendingFrame());

		const FSpoutFrameSync::FNotificationStats Stats = Sync->GetNotificationStats();
		TestEqual(FString::Printf(TEXT("%s: four copies"), Name), Stats.Copies, int64(4));
		int64 Frames = 0, Misses = 0;
		Sync->GetStatus(Frames, Misses);
		TestEqual(FString::Printf(TEXT("%s: the status counts the four copies"), Name), Frames, int64(4));
		TestEqual(FString::Printf(TEXT("%s: and the one refused access"), Name), Misses, int64(1));
		TestEqual(FString::Printf(TEXT("%s: every access taken was given back"), Name), Sync->GetAcquireCount(), Sync->GetReleaseCount());
	}

	// MarkFrameConsumed is the same completion, for the callers that do not need its answer.
	{
		FSpoutSdkCountModelBackend* Fake = nullptr;
		TUniquePtr<FSpoutFrameSync> Sync = MakeNotifySync(Fake, "SpoutNotifyLatchMark");
		TestTrue(TEXT("a frame is pending"), Sync->ConsumeNewFrame());
		Sync->MarkFrameConsumed();
		TestFalse(TEXT("MarkFrameConsumed clears it"), Sync->HasPendingFrame());
		Sync->MarkFrameConsumed();
		int64 Frames = 0, Misses = 0;
		Sync->GetStatus(Frames, Misses);
		TestEqual(TEXT("a completion with nothing pending is not counted"), Frames, int64(1));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutNotificationNoCount, "SpoutPlugin.Notification.WithoutACountEveryAttemptCopies", SPOUT_NOTIFICATION_FLAGS)
bool FSpoutNotificationNoCount::RunTest(const FString&)
{
	struct FCase { const TCHAR* What; bool bCounting; bool bSemaphore; int64 Publications; };
	const FCase Cases[] = {
		{ TEXT("counting switched off"), false, true, 100 },
		{ TEXT("no semaphore"), true, false, 0 },
		{ TEXT("a sender that publishes no count"), true, true, 0 } };
	for (const FCase& Case : Cases)
	{
		for (const EOrder Order : BothOrders)
		{
			FSpoutSdkCountModelBackend* Fake = nullptr;
			TUniquePtr<FSpoutFrameSync> Sync = MakeNotifySync(Fake, "SpoutNotifyNoCount", Case.Publications);
			Fake->bCountingEnabled = Case.bCounting;
			if (!Case.bSemaphore) Fake->Semaphore.Reset();
			for (int32 K = 0; K < 5; ++K)
			{
				const FAttempt A = RunAttempt(*Sync, Order);
				TestTrue(FString::Printf(TEXT("%s, %s: attempt %d copies and delivers"), Case.What, OrderName(Order), K), A.bTransfer && A.bDelivered);
			}
			TestEqual(FString::Printf(TEXT("%s, %s: five copies"), Case.What, OrderName(Order)), Sync->GetNotificationStats().Copies, int64(5));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutNotificationBundledSdk, "SpoutPlugin.Notification.BundledSdkAgreesWithTheModel", SPOUT_NOTIFICATION_FLAGS)
bool FSpoutNotificationBundledSdk::RunTest(const FString&)
{
	// The same short script on the real SDK backend and on the model. What the plugin relies on: a
	// publication is new once, and the count is the number of publications.
	TUniquePtr<ISpoutFrameSyncBackend> SenderBackend = MakeSpoutSdkFrameSyncBackend();
	TUniquePtr<ISpoutFrameSyncBackend> ReceiverBackend = MakeSpoutSdkFrameSyncBackend();
	if (!SenderBackend || !ReceiverBackend)
	{
		AddWarning(TEXT("Spout.dll is not loaded in this process: the bundled SDK was not compared with the model."));
		return true;
	}
	const FString UniqueName = FString::Printf(TEXT("SpoutNotifySdk_%u_%llu"), FPlatformProcess::GetCurrentProcessId(), FPlatformTime::Cycles64());
	const FTCHARToUTF8 Utf8(*UniqueName);
	FSpoutFrameSync Sender(MoveTemp(SenderBackend));
	FSpoutFrameSync Receiver(MoveTemp(ReceiverBackend));
	if (!TestTrue(TEXT("the sender opens"), Sender.Open(Utf8.Get())) || !TestTrue(TEXT("the receiver opens"), Receiver.Open(Utf8.Get()))) return false;

	FSpoutSdkCountModelBackend* Model = nullptr;
	TUniquePtr<FSpoutFrameSync> ModelSync = MakeNotifySync(Model, "SpoutNotifyModel", 0);

	// Before any publication: every read is new, and there is no count.
	const bool bRealFirst = Receiver.ConsumeNewFrame();
	TestEqual(TEXT("before any publication a read is new, as in the model"), bRealFirst, ModelSync->ConsumeNewFrame());
	TestEqual(TEXT("with a count of zero, as in the model"), Receiver.GetLastObservedSenderFrame(), ModelSync->GetLastObservedSenderFrame());
	Receiver.CompleteTransfer();
	ModelSync->CompleteTransfer();

	// With frame counting switched off on this machine (SpoutSettings) the SDK publishes no count and
	// answers "new" to every read. There is then nothing to compare, and the test says so.
	Sender.PublishFrame(); Model->Publish();
	const bool bRealOne = Receiver.ConsumeNewFrame();
	const bool bModelOne = ModelSync->ConsumeNewFrame();
	if (Receiver.GetLastObservedSenderFrame() <= 0)
	{
		AddWarning(TEXT("frame counting is disabled on this machine (SpoutSettings): the bundled SDK was not compared with the model."));
		return true;
	}
	TestTrue(TEXT("one publication is new, as in the model"), bRealOne && bModelOne);
	TestEqual(TEXT("with the count at 1"), Receiver.GetLastObservedSenderFrame(), int64(1));
	TestEqual(TEXT("as in the model"), ModelSync->GetLastObservedSenderFrame(), int64(1));
	Receiver.CompleteTransfer(); ModelSync->CompleteTransfer();

	auto Step = [this, &Sender, &Receiver, Model, &ModelSync](int32 Publications, const TCHAR* What)
	{
		for (int32 K = 0; K < Publications; ++K) { Sender.PublishFrame(); Model->Publish(); }
		const bool bReal = Receiver.ConsumeNewFrame();
		const bool bModel = ModelSync->ConsumeNewFrame();
		TestEqual(FString::Printf(TEXT("%s: the read answers as the model does"), What), bReal, bModel);
		TestEqual(FString::Printf(TEXT("%s: with the same count"), What), Receiver.GetLastObservedSenderFrame(), ModelSync->GetLastObservedSenderFrame());
		return bReal;
	};
	TestFalse(TEXT("and only once"), Step(0, TEXT("no publication")));
	TestTrue(TEXT("three publications are one notification"), Step(3, TEXT("three publications")));
	TestEqual(TEXT("with the count at 4"), Receiver.GetLastObservedSenderFrame(), int64(4));

	// The copy under the real named access mutex completes as a delivery. The two scopes are taken one
	// after the other, as the plugin never holds two streams' access at once.
	{
		FSpoutTextureAccessScope Real(Receiver, nullptr);
		if (TestTrue(TEXT("access acquired on the real name"), Real.IsAcquired()))
		{
			TestTrue(TEXT("the copy is a delivery"), Receiver.CompleteTransfer());
		}
	}
	{
		FSpoutTextureAccessScope Fake(*ModelSync, NotifyFakeTexture);
		if (TestTrue(TEXT("and on the model"), Fake.IsAcquired()))
		{
			TestTrue(TEXT("as in the model"), ModelSync->CompleteTransfer());
		}
	}
	TestFalse(TEXT("the read after it finds nothing new"), Step(0, TEXT("after the copy")));
	TestTrue(TEXT("a publication after the copy is new at the next read"), Step(1, TEXT("one more publication")));
	TestEqual(TEXT("every access taken was given back"), Receiver.GetAcquireCount(), Receiver.GetReleaseCount());
	return true;
}
#endif
