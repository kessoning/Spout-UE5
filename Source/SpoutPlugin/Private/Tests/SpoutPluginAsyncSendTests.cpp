// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5
//
// The asynchronous render-target sender (SpoutAsyncSend.h), tested with
// real transfers through the plugin's own sender and a synchronous receiver in this process, on the shared-slot path.
// What is observed is what actually ran: the entry's sender object, the stream's counters, the access mutex as another
// holder sees it, the retirement list, and every texel of the received image.
//
//   publishing   a send is published by the worker and a flush resolves it; the counters' identity
//   access       a frame waits for access and publishes, or is abandoned after its deadline; a newer frame ends it
//   close, stop  frames owed get one attempt, the worker is joined, nothing is left holding access
//   resize       a new identity with work outstanding; a budget refusal is retried, not latched
//   failures     a fill that does not finish, a failed drain signal (access held until the query proves the copy),
//                a long native copy, a refused installation, a stream that cannot start
//   streams      two senders with one blocked; a name sent alone keeps its sender when a second name joins it in one
//                batch (two Game Viewport Only senders); Unreal receiving its own asynchronous send
//   a tick       sends made while a world ticks are dispatched together after it; a flush, a close and a resize in it
//   outcome log  r.Spout.Dev.AsyncSend.OutcomeLog: one row per frame and per refused send, reconciled with the stream's
//                summary row and its counters; ordered, contiguous and timestamped; its wake event outlives every flush
//                request, and the log restarts after the module's shutdown
//
// Nothing here is a performance statement.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS && PLATFORM_WINDOWS
#include "Async/Async.h"
#include "SpoutAsyncSend.h"
#include "SpoutAsyncReceive.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutD3DContext.h"
#include "SpoutFrameSync.h"
#include "SpoutLimits.h"
#include "SpoutNativeDevice.h"
#include "SpoutSender.h"
#include "SpoutStreamRegistry.h"
#include "SpoutTestRenderState.h"
#include "SpoutSharedSlot.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RenderCommandFence.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#define SPOUT_ASYNC_SEND_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

namespace SpoutAsyncSendTests
{
	using SpoutSendRing::EOutcome;
	using SpoutSendRing::ENotAccepted;

	/** Sets a console variable for the scope, at console priority, and gives it back its value and priority afterwards. */
	struct FScopedVariable
	{
		IConsoleVariable* Variable = nullptr;
		FString Before;
		EConsoleVariableFlags Priority = ECVF_SetByCode;
		FScopedVariable(const TCHAR* Name, const TCHAR* Value)
		{
			Variable = IConsoleManager::Get().FindConsoleVariable(Name);
			if (Variable)
			{
				Before = Variable->GetString();
				Priority = static_cast<EConsoleVariableFlags>(Variable->GetFlags() & ECVF_SetByMask);
				Variable->Set(Value, ECVF_SetByConsole);
			}
		}
		~FScopedVariable()
		{
			if (Variable)
			{
				Variable->Set(*Before, ECVF_SetByConsole);
				Variable->SetFlags(static_cast<EConsoleVariableFlags>((Variable->GetFlags() & ~ECVF_SetByMask) | Priority));
			}
		}
	};

	/** Resets every failure injection when a test ends, whatever happened. */
	struct FHooksReset
	{
		~FHooksReset()
		{
			SpoutAsyncSendTestHooks::TimeoutFills = 0;
			SpoutAsyncSendTestHooks::DelayFillMs = 0;
			SpoutAsyncSendTestHooks::FailSignals = 0;
			SpoutAsyncSendTestHooks::DelayDrainMs = 0;
			SpoutAsyncSendTestHooks::FailInstalls = 0;
			SpoutAsyncSendTestHooks::FailCreations = 0;
			SpoutAsyncSendTestHooks::AccessDeadlineMs = 0;
			SpoutAsyncSendTestHooks::OnOutcomeLogWriterJoined = nullptr;
		}
	};

	bool RequireSharedSlot(FAutomationTestBase& Test)
	{
		FSpoutD3DContext::Get().InitializeIfNeeded();
		return Test.TestTrue(TEXT("this process latched the shared-slot path, on which the asynchronous sender runs"),
			SpoutInterop::IsSharedSlot());
	}

	FName UniqueName(const TCHAR* What)
	{
		return FName(*FString::Printf(TEXT("SpoutAsyncSend_%s_%s"), What, *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	}

	UTextureRenderTarget2D* MakeSource(int32 W, int32 H, EPixelFormat Format = PF_B8G8R8A8)
	{
		UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
		Target->InitCustomFormat(W, H, Format, true);
		Target->UpdateResourceImmediate(true);
		return Target;
	}

	/** A pattern that changes with Sequence, in BGRA8 or RGBA8 layout. */
	void Upload(UTextureRenderTarget2D* Target, int32 Sequence)
	{
		FTextureRenderTargetResource* Resource = Target->GameThread_GetRenderTargetResource();
		const int32 W = Target->SizeX, H = Target->SizeY;
		TArray<uint8> Bytes;
		Bytes.SetNumZeroed(W * H * 4);
		for (int32 Y = 0; Y < H; ++Y)
		for (int32 X = 0; X < W; ++X)
		{
			const int32 I = (Y * W + X) * 4;
			Bytes[I + 0] = uint8((X * 17 + Sequence) & 255);
			Bytes[I + 1] = uint8((Y * 29 + Sequence * 5) & 255);
			Bytes[I + 2] = uint8((X + Y + Sequence * 13) & 255);
			Bytes[I + 3] = uint8((X * 3 + Y * 7 + Sequence) & 255);
		}
		ENQUEUE_RENDER_COMMAND(SpoutAsyncSendUpload)([Resource, W, H, Bytes = MoveTemp(Bytes)](FRHICommandListImmediate& Cmd)
		{
			Cmd.UpdateTexture2D(Resource->GetRenderTargetTexture(), 0, FUpdateTextureRegion2D(0, 0, 0, 0, W, H), W * 4, Bytes.GetData());
		});
		FlushRenderingCommands();
	}

	void ReadPixels(FRHITexture* Texture, TArray<FLinearColor>& Out)
	{
		Out.Reset();
		if (!Texture) return;
		const int32 W = Texture->GetDesc().Extent.X, H = Texture->GetDesc().Extent.Y;
		TArray<FLinearColor>* Target = &Out;
		ENQUEUE_RENDER_COMMAND(SpoutAsyncSendRead)([Texture, W, H, Target](FRHICommandListImmediate& Cmd)
		{
			Cmd.Transition(FRHITransitionInfo(Texture, ERHIAccess::Unknown, ERHIAccess::CopySrc));
			FReadSurfaceDataFlags Flags(RCM_MinMax);
			Flags.SetLinearToGamma(false);
			Cmd.ReadSurfaceData(Texture, FIntRect(0, 0, W, H), *Target, Flags);
			Cmd.Transition(FRHITransitionInfo(Texture, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
		});
		FlushRenderingCommands();
	}

	FRHITexture* SourceTexture(UTextureRenderTarget2D* Target)
	{
		FTextureRenderTargetResource* Resource = Target ? Target->GameThread_GetRenderTargetResource() : nullptr;
		return Resource ? Resource->GetRenderTargetTexture() : nullptr;
	}

	/** A send whose render command has run, without a flush: owed frames keep their normal access bound. */
	bool SendNoFlush(const FName& Name, UTextureRenderTarget2D* Source)
	{
		const bool bAccepted = USpoutBPFunctionLibrary::SpoutSender(Name, ESpoutSendTextureFrom::TextureRenderTarget2D, Source);
		FRenderCommandFence Fence;
		Fence.BeginFence();
		Fence.Wait();
		return bAccepted;
	}

	/**
	 * A send followed by a flush, whose end resolves every frame the asynchronous sender owes. Upload flushes too: a
	 * test that wants frames to stay owed prepares every source's content before its first SendNoFlush.
	 */
	bool Send(const FName& Name, UTextureRenderTarget2D* Source)
	{
		const bool bAccepted = USpoutBPFunctionLibrary::SpoutSender(Name, ESpoutSendTextureFrom::TextureRenderTarget2D, Source);
		FlushRenderingCommands();
		return bAccepted;
	}

	TSharedPtr<FSpoutSenderEntry> SenderEntry(const FName& Name)
	{
		return FSpoutStreamRegistry::Get().FindSender(Name);
	}

	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Stream(const FName& Name)
	{
		const TSharedPtr<FSpoutSenderEntry> E = SenderEntry(Name);
		if (!E) return nullptr;
		FSpoutScopeLock Lock(&E->ResourceMutex);
		return E->AsyncSend;
	}

	FSpoutAsyncSendStats Stats(const FName& Name)
	{
		FSpoutAsyncSendStats S;
		SpoutGetAsyncSendStats(Name, S);
		return S;
	}

	int64 Outcome(const FSpoutAsyncSendStats& S, EOutcome O) { return S.Outcomes[static_cast<int32>(O)]; }
	int64 Refused(const FSpoutAsyncSendStats& S, ENotAccepted W) { return S.NotAccepted[static_cast<int32>(W)]; }
	/** The frames of one outcome array (FlushOutcomes, StopOutcomes), every outcome. */
	int64 Sum(const int64 (&In)[static_cast<int>(EOutcome::Count)])
	{
		int64 N = 0;
		for (int32 I = 1; I < static_cast<int32>(EOutcome::Count); ++I) N += In[I];
		return N;
	}

	template <typename FPredicate>
	double WaitUntil(FPredicate&& Predicate, double TimeoutSeconds)
	{
		const double End = FPlatformTime::Seconds() + TimeoutSeconds;
		for (;;)
		{
			if (Predicate()) return FPlatformTime::Seconds();
			if (FPlatformTime::Seconds() > End) return -1.0;
			FPlatformProcess::SleepNoStats(0.001f);
		}
	}

	bool WaitForReleases(int64 Before, int64 Count, double TimeoutSeconds)
	{
		return WaitUntil([&] { FSpoutGpuRetirement::Get().Poll(); return FSpoutGpuRetirement::Get().GetStats().Released >= Before + Count; }, TimeoutSeconds) > 0.0;
	}

	/** The counters' identity and the attempt account: checked after every step that matters. */
	void CheckIdentity(FAutomationTestBase& Test, const FName& Name, const TCHAR* When, int64 FailedAcquiresBefore = -1)
	{
		const FSpoutAsyncSendStats S = Stats(Name);
		Test.TestEqual(FString::Printf(TEXT("%s: accepted = published + superseded + abandoned + failed + in flight"), When),
			S.Accepted, S.Published() + S.Superseded() + S.AccessAbandoned() + S.Failed() + S.InFlight);
		Test.TestEqual(FString::Printf(TEXT("%s: no rule of the bookkeeping was broken"), When), S.RuleViolations, int64(0));
		const TSharedPtr<FSpoutSenderEntry> E = SenderEntry(Name);
		if (E && FailedAcquiresBefore >= 0)
		{
			Test.TestEqual(FString::Printf(TEXT("%s: every failed attempt is one failed acquisition (AccessMisses keeps its meaning)"), When),
				int64(E->FrameSync.GetFailedAcquireCount()) - FailedAcquiresBefore, S.FailedAttempts);
		}
	}

	/** Holds a name's Spout access mutex on the calling thread, as another process's receiver would. */
	struct FAccessHolder
	{
		TUniquePtr<ISpoutFrameSyncBackend> Backend;
		bool bHeld = false;
		explicit FAccessHolder(const FName& Name)
		{
			const FString Text = Name.ToString();
			const auto Utf8 = StringCast<ANSICHAR>(*Text);
			Backend = MakeSpoutSdkFrameSyncBackend();
			if (Backend && Backend->CreateAccessMutex(Utf8.Get()))
			{
				bHeld = Backend->CheckTextureAccess(nullptr, 1000);
			}
		}
		void Release()
		{
			if (Backend)
			{
				if (bHeld) Backend->AllowTextureAccess(nullptr);
				bHeld = false;
				Backend->CloseAccessMutex();
				RecycleSpoutSdkFrameSyncBackend(MoveTemp(Backend));
			}
		}
		~FAccessHolder() { Release(); }
	};

	/**
	 * Whether another holder could take the name's access now (taken with no wait and given back at once). The probe
	 * runs on a thread of its own: a Windows mutex is recursive for the thread that holds it, so a probe on the test's
	 * thread would always succeed while FAccessHolder holds it.
	 */
	bool AccessFree(const FName& Name)
	{
		const FString Text = Name.ToString();
		TFuture<bool> Probed = Async(EAsyncExecution::Thread, [Text]()
		{
			const auto Utf8 = StringCast<ANSICHAR>(*Text);
			TUniquePtr<ISpoutFrameSyncBackend> Probe = MakeSpoutSdkFrameSyncBackend();
			bool bGot = false;
			if (Probe && Probe->CreateAccessMutex(Utf8.Get()))
			{
				bGot = Probe->CheckTextureAccess(nullptr, 0);
				if (bGot) Probe->AllowTextureAccess(nullptr);
				Probe->CloseAccessMutex();
			}
			RecycleSpoutSdkFrameSyncBackend(MoveTemp(Probe));
			return bGot;
		});
		return Probed.Get();
	}

	/** A synchronous receiver of Name in this process. */
	struct FReceiver
	{
		UTexture2D* Texture = nullptr;
		bool Call(const FName& Name)
		{
			UMaterialInstanceDynamic* Material = nullptr;
			const bool b = USpoutBPFunctionLibrary::SpoutReceiver(Name, nullptr, NAME_None, Material, Texture, nullptr, ESpoutColorSpace::Linear, false);
			FlushRenderingCommands();
			return b;
		}
		/** Receives until the texture holds exactly the source's texels, or the timeout. */
		bool ReceiveExact(const FName& Name, UTextureRenderTarget2D* Source, double TimeoutSeconds = 5.0)
		{
			TArray<FLinearColor> Sent;
			ReadPixels(SourceTexture(Source), Sent);
			const double End = FPlatformTime::Seconds() + TimeoutSeconds;
			for (;;)
			{
				if (!Call(Name) || !Texture) return false;
				TArray<FLinearColor> Got;
				FTextureResource* Resource = Texture->GetResource();
				ReadPixels(Resource ? Resource->GetTextureRHI() : nullptr, Got);
				if (Got.Num() == Sent.Num() && Got.Num() > 0 && FMemory::Memcmp(Got.GetData(), Sent.GetData(), Got.Num() * sizeof(FLinearColor)) == 0) return true;
				if (FPlatformTime::Seconds() > End) return false;
				FPlatformProcess::Sleep(0.002f);
			}
		}
		void Close(const FName& Name)
		{
			UMaterialInstanceDynamic* Material = nullptr;
			USpoutBPFunctionLibrary::CloseReceiver(Name, Texture, Material);
			FlushRenderingCommands();
		}
	};

	/** A game world whose tick runs a body where the plugin's own senders tick (TG_PostUpdateWork). */
	struct FTickedWorld
	{
		struct FBody : FTickFunction
		{
			TFunction<void()> Run;
			virtual void ExecuteTick(float, ELevelTick, ENamedThreads::Type, const FGraphEventRef&) override { Run(); }
			virtual FString DiagnosticMessage() override { return TEXT("SpoutAsyncSendTests"); }
		};
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
		// A world is ticked only with a world context.
		FTickedWorld() { GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World); }
		void Tick(TFunction<void()> Run)
		{
			FBody Body;
			Body.Run = MoveTemp(Run);
			Body.TickGroup = TG_PostUpdateWork;
			Body.bCanEverTick = true;
			Body.RegisterTickFunction(World->PersistentLevel);
			World->Tick(LEVELTICK_All, 1.f / 60.f);
			Body.UnRegisterTickFunction();
		}
		~FTickedWorld()
		{
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
			FlushRenderingCommands();
		}
	};

	void CloseSender(const FName& Name)
	{
		USpoutBPFunctionLibrary::CloseSender(Name);
		FlushRenderingCommands();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendPublishes, "SpoutPlugin.AsyncSend.ASendIsPublishedByTheWorkerAndAFlushResolvesIt", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendPublishes::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	const FName Name = AS::UniqueName(TEXT("Publish"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	TestTrue(TEXT("the send is accepted"), AS::Send(Name, Source.Get()));
	TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
	if (!TestTrue(TEXT("the entry has an asynchronous sender"), E.IsValid() && AS::Stream(Name).IsValid()))
	{
		AS::CloseSender(Name);
		return false;
	}
	TestEqual(TEXT("one worker was started"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore + 1);
	TestFalse(TEXT("the synchronous slot send was not used"), SpoutTest::RenderState(*E).SlotSend.IsValid());
	FSpoutAsyncSendStats S = AS::Stats(Name);
	TestEqual(TEXT("one frame accepted"), S.Accepted, int64(1));
	TestEqual(TEXT("and, once the flush ended, published"), S.Published(), int64(1));
	TestEqual(TEXT("nothing in flight after the flush"), S.InFlight, int64(0));
	TestEqual(TEXT("the frame was announced once (FramesSubmitted)"), E->FrameSync.GetPublishedFrameCount(), 1);
	AS::CheckIdentity(*this, Name, TEXT("after one send"), 0);
	AS::FReceiver R;
	TestTrue(TEXT("the image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	// A sequence of frames, each published.
	for (int32 I = 2; I <= 6; ++I)
	{
		AS::Upload(Source.Get(), I);
		AS::Send(Name, Source.Get());
	}
	TestTrue(TEXT("the last image of a sequence arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	S = AS::Stats(Name);
	TestEqual(TEXT("six frames accepted"), S.Accepted, int64(6));
	TestTrue(TEXT("every frame published or ended by a newer one or by one failed attempt during a receive"), S.Published() >= 1 && S.Failed() == 0);
	AS::CheckIdentity(*this, Name, TEXT("after a sequence"), 0);
	const FSpoutGpuRetirement::FStats Before = FSpoutGpuRetirement::Get().GetStats();
	R.Close(Name);
	// The entry lives while anything holds it (this test's reference too); its stream stops when the last one goes.
	E.Reset();
	AS::CloseSender(Name);
	TestEqual(TEXT("closing joined the worker"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("its slot set was retired and released once its work was proven finished"), AS::WaitForReleases(Before.Released, 1, 5.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendWaitsForAccess, "SpoutPlugin.AsyncSend.AFrameWaitsForAccessThenPublishes", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendWaitsForAccess::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	// The plugin's access-unavailable wording, which log analysis counts as such (at least once).
	AddExpectedMessage(TEXT("sender '.*': shared-texture access was unavailable because a receiver still held it.*\\(asynchronous send\\)"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	const FName Name = AS::UniqueName(TEXT("Wait"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
	if (!TestTrue(TEXT("the first frame was published"), E.IsValid() && AS::Stats(Name).Published() == 1)) { AS::CloseSender(Name); return false; }
	const int64 FailedBefore = E->FrameSync.GetFailedAcquireCount();
	const int64 AttemptsBefore = AS::Stats(Name).FailedAttempts;
	{
		AS::FAccessHolder Holder(Name);
		TestTrue(TEXT("another holder took the access mutex"), Holder.bHeld);
		AS::Upload(Source.Get(), 2);
		const double SentAt = FPlatformTime::Seconds();
		AS::SendNoFlush(Name, Source.Get());
		const double Tried = AS::WaitUntil([&] { return AS::Stats(Name).FailedAttempts >= 2; }, 1.0);
		TestTrue(TEXT("the worker kept trying while access was held (bounded attempts)"), Tried > 0.0);
		FSpoutAsyncSendStats S = AS::Stats(Name);
		TestEqual(TEXT("the frame is still owed"), S.InFlight, int64(1));
		TestEqual(TEXT("and not published"), S.Published(), int64(1));
		TestEqual(TEXT("and not abandoned"), S.AccessAbandoned(), int64(0));
		static_cast<void>(SentAt);
		Holder.Release();
	}
	TestTrue(TEXT("once access was free the frame was published"), AS::WaitUntil([&] { return AS::Stats(Name).Published() == 2; }, 1.0) > 0.0);
	TestEqual(TEXT("not abandoned"), AS::Stats(Name).AccessAbandoned(), int64(0));
	AS::CheckIdentity(*this, Name, TEXT("after waiting for access"), FailedBefore - AttemptsBefore);
	AS::FReceiver R;
	TestTrue(TEXT("the waiting frame's image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendDeadline, "SpoutPlugin.AsyncSend.AFrameStillBlockedAfterItsDeadlineIsAbandoned", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendDeadline::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName Name = AS::UniqueName(TEXT("Deadline"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
	const int64 Baseline = E ? int64(E->FrameSync.GetFailedAcquireCount()) - AS::Stats(Name).FailedAttempts : -1;
	{
		AS::FAccessHolder Holder(Name);
		AS::Upload(Source.Get(), 2);
		const double SentAt = FPlatformTime::Seconds();
		AS::SendNoFlush(Name, Source.Get());
		const double Ended = AS::WaitUntil([&] { return AS::Stats(Name).InFlight == 0; }, 2.0);
		TestTrue(FString::Printf(TEXT("the frame ended about 100 ms after it was ready (%.0f ms after the send)"), (Ended - SentAt) * 1000.0),
			Ended > 0.0 && Ended - SentAt >= 0.09 && Ended - SentAt < 1.0);
		TestEqual(TEXT("abandoned for access"), AS::Stats(Name).AccessAbandoned(), int64(1));
		TestEqual(TEXT("not published"), AS::Stats(Name).Published(), int64(1));
		TestFalse(TEXT("the other holder still has the access mutex: nothing was taken from it"), AS::AccessFree(Name));
	}
	AS::Upload(Source.Get(), 3);
	AS::Send(Name, Source.Get());
	TestEqual(TEXT("the next frame publishes once access is free"), AS::Stats(Name).Published(), int64(2));
	TestTrue(TEXT("the blocked frame made failed attempts"), AS::Stats(Name).FailedAttempts > 0);
	AS::CheckIdentity(*this, Name, TEXT("after an abandoned frame"), Baseline);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendNewer, "SpoutPlugin.AsyncSend.ANewerFrameEndsTheWaitingOneAndOnlyTheNewestIsPublished", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendNewer::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName Name = AS::UniqueName(TEXT("Newer"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Next(AS::MakeSource(64, 32)); // the same identity, other content
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	AS::Upload(Source.Get(), 2);
	AS::Upload(Next.Get(), 3);
	const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
	const int64 Baseline = E ? int64(E->FrameSync.GetFailedAcquireCount()) - AS::Stats(Name).FailedAttempts : -1;
	{
		AS::FAccessHolder Holder(Name);
		AS::SendNoFlush(Name, Source.Get());
		AS::SendNoFlush(Name, Next.Get());
		TestTrue(TEXT("the older frame ends once the newer one is ready"), AS::WaitUntil([&] { return AS::Stats(Name).InFlight <= 1; }, 1.0) > 0.0);
		const FSpoutAsyncSendStats S = AS::Stats(Name);
		TestEqual(TEXT("it ended superseded (no attempt made) or abandoned (an attempt failed), never published"),
			S.Superseded() + S.AccessAbandoned(), int64(1));
		Holder.Release();
	}
	TestTrue(TEXT("the newest frame is published"), AS::WaitUntil([&] { return AS::Stats(Name).Published() == 2; }, 1.0) > 0.0);
	AS::FReceiver R;
	TestTrue(TEXT("and its image is the one that arrives"), R.ReceiveExact(Name, Next.Get()));
	AS::CheckIdentity(*this, Name, TEXT("after a newer frame"), Baseline);
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendCloseOwed, "SpoutPlugin.AsyncSend.ClosingWithAFrameOwedResolvesItAndJoinsTheWorker", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendCloseOwed::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	AS::FHooksReset Reset;
	SpoutAsyncSendTestHooks::AccessDeadlineMs = 10000;   // the close, not the 100 ms deadline, resolves the owed frame
	const FName Name = AS::UniqueName(TEXT("CloseOwed"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Kept = AS::Stream(Name);
	const FSpoutGpuRetirement::FStats Before = FSpoutGpuRetirement::Get().GetStats();
	{
		AS::FAccessHolder Holder(Name);
		AS::Upload(Source.Get(), 2);
		AS::SendNoFlush(Name, Source.Get());
		TestTrue(TEXT("the frame is owed"), Kept && Kept->GetStats().InFlight == 1);
		const double ClosedAt = FPlatformTime::Seconds();
		USpoutBPFunctionLibrary::CloseSender(Name);
		const double Took = FPlatformTime::Seconds() - ClosedAt;
		TestTrue(FString::Printf(TEXT("the close resolved it with one attempt and returned (%.1f ms)"), Took * 1000.0), Took < 0.5);
		TestEqual(TEXT("the worker was joined"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore + (Kept ? 1 : 0));
		if (Kept)
		{
			const FSpoutAsyncSendStats S = Kept->GetStats();
			TestEqual(TEXT("the owed frame was abandoned for access"), S.AccessAbandoned(), int64(1));
			TestEqual(TEXT("and counted apart as resolved at the stream's stop"), S.StopOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)], int64(1));
			TestEqual(TEXT("nothing is owed"), S.InFlight, int64(0));
		}
		TestFalse(TEXT("the other holder still has the access mutex"), AS::AccessFree(Name));
	}
	Kept.Reset();
	TestEqual(TEXT("the stream object is gone"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("nothing of the closed sender holds the access mutex"), AS::AccessFree(Name));
	TestTrue(TEXT("its slot set was retired and released"), AS::WaitForReleases(Before.Released, 1, 5.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendStopOwed, "SpoutPlugin.AsyncSend.ASessionStopWithAFrameOwedResolvesIt", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendStopOwed::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	const FName Name = AS::UniqueName(TEXT("StopOwed"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Kept = AS::Stream(Name);
	// A native copy that takes 300 ms: the stop waits for its proof, with the access held, then publishes it.
	SpoutAsyncSendTestHooks::DelayDrainMs = 300;
	AS::Upload(Source.Get(), 2);
	AS::SendNoFlush(Name, Source.Get());
	const double Held = AS::WaitUntil([&] { const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name); return E && E->FrameSync.IsAccessHeld(); }, 2.0);
	TestTrue(TEXT("the worker holds access for the long copy"), Held > 0.0);
	USpoutBPFunctionLibrary::CloseAllStreams();
	const double Stopped = FPlatformTime::Seconds();
	TestTrue(FString::Printf(TEXT("the session stop waited until the copy was proven (%.0f ms after access was taken)"), (Stopped - Held) * 1000.0),
		Held > 0.0 && Stopped - Held >= 0.25);
	if (Kept)
	{
		const FSpoutAsyncSendStats S = Kept->GetStats();
		TestEqual(TEXT("the owed frame was published before the stop ended"), S.Published(), int64(2));
		TestEqual(TEXT("nothing is owed"), S.InFlight, int64(0));
	}
	Kept.Reset();
	TestEqual(TEXT("no stream object is left"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("nothing holds the access mutex"), AS::AccessFree(Name));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendResize, "SpoutPlugin.AsyncSend.AResizeWithWorkOutstandingRetiresTheOldSlots", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendResize::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	const FName Name = AS::UniqueName(TEXT("Resize"));
	TStrongObjectPtr<UTextureRenderTarget2D> Small(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Large(AS::MakeSource(96, 48));
	AS::Upload(Small.Get(), 1);
	AS::Send(Name, Small.Get());
	const FSpoutGpuRetirement::FStats Before = FSpoutGpuRetirement::Get().GetStats();
	AS::Upload(Small.Get(), 2);
	AS::Upload(Large.Get(), 3);
	SpoutAsyncSendTestHooks::DelayDrainMs = 300;
	AS::SendNoFlush(Name, Small.Get());
	const double Held = AS::WaitUntil([&] { const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name); return E && E->FrameSync.IsAccessHeld(); }, 2.0);
	TestTrue(TEXT("a frame of the old size is draining"), Held > 0.0);
	AS::SendNoFlush(Name, Large.Get());
	FSpoutAsyncSendStats S = AS::Stats(Name);
	TestEqual(TEXT("a new slot set was made for the new size while the old one was in use"), S.SetsCreated, int64(2));
	TestEqual(TEXT("two frames owed"), S.InFlight, int64(2));
	FlushRenderingCommands();
	S = AS::Stats(Name);
	TestEqual(TEXT("the flush resolved both"), S.InFlight, int64(0));
	TestEqual(TEXT("both published, in order"), S.Published(), int64(3));
	TestTrue(TEXT("the old size's set was retired"), S.SetsRetired >= 1);
	TestTrue(TEXT("and released once its work was proven finished"), AS::WaitForReleases(Before.Released, 1, 5.0));
	AS::FReceiver R;
	TestTrue(TEXT("the new size's image arrives exactly"), R.ReceiveExact(Name, Large.Get()));
	AS::CheckIdentity(*this, Name, TEXT("after a resize"));
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendBudget, "SpoutPlugin.AsyncSend.ABudgetRefusalIsCountedAndRetriedNotLatched", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendBudget::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	// What earlier tests left for the garbage collector is released first, so the budget below is this test's own.
	int64 Base = 0;
	{
		int64 Previous = -1;
		for (int32 I = 0; I < 50; ++I)
		{
			CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
			FlushRenderingCommands();
			FSpoutGpuRetirement::Get().Poll();
			Base = SpoutLimits::RetainedBytes();
			if (Base == Previous) break;
			Previous = Base;
			FPlatformProcess::Sleep(0.02f);
		}
	}
	// 1024x1024 BGRA8 is 4 MiB a frame: the shared texture 8, a slot set 8. With 18 MiB above what is retained, the
	// first size fits (16); a second set while the first is in use does not (8 + 8 + 4 for 1024x512); once the first set
	// is released the second size fits (8 shared + 4 set + 4 new shared while the old one is replaced).
	const int64 MiB = 1024 * 1024;
	const int64 BudgetMiB = (Base + MiB - 1) / MiB + 18;
	AS::FScopedVariable Budget(TEXT("r.Spout.MaxRetainedMiB"), *FString::Printf(TEXT("%lld"), BudgetMiB));
	const FName Name = AS::UniqueName(TEXT("Budget"));
	TStrongObjectPtr<UTextureRenderTarget2D> Big(AS::MakeSource(1024, 1024));
	TStrongObjectPtr<UTextureRenderTarget2D> Half(AS::MakeSource(1024, 512));
	AS::Upload(Big.Get(), 1);
	AS::Send(Name, Big.Get());
	TestEqual(TEXT("the first size is published within the budget"), AS::Stats(Name).Published(), int64(1));
	AS::Upload(Big.Get(), 2);
	AS::Upload(Half.Get(), 3);
	{
		AS::FAccessHolder Holder(Name);
		AS::SendNoFlush(Name, Big.Get());
		AS::SendNoFlush(Name, Half.Get());
		const FSpoutAsyncSendStats S = AS::Stats(Name);
		TestEqual(TEXT("the old size's frame is still owed (its set in use)"), S.InFlight, int64(1));
		TestEqual(TEXT("the new size's set did not fit while the old one was in use: not accepted (budget)"), AS::Refused(S, SpoutSendRing::ENotAccepted::Budget), int64(1));
		TestTrue(TEXT("retained memory stayed within the budget"), SpoutLimits::RetainedBytes() <= BudgetMiB * MiB);
		Holder.Release();
	}
	FlushRenderingCommands();
	TestTrue(TEXT("the old set was released once its work was proven"), AS::WaitUntil([&] { FSpoutGpuRetirement::Get().Poll(); return AS::Stats(Name).SetsRetired >= 1 && FSpoutGpuRetirement::Get().GetStats().Pending == 0; }, 5.0) > 0.0);
	AS::Send(Name, Half.Get());
	const FSpoutAsyncSendStats S = AS::Stats(Name);
	TestEqual(TEXT("the same size, sent again, is accepted: the refusal was not latched"), S.Accepted, int64(3));
	TestTrue(TEXT("and published"), S.Published() >= 2);
	TestTrue(TEXT("retained memory stayed within the budget"), SpoutLimits::RetainedBytes() <= BudgetMiB * MiB);
	AS::CheckIdentity(*this, Name, TEXT("after a budget refusal"));
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendFillTimeout, "SpoutPlugin.AsyncSend.AFillThatDoesNotFinishFailsAndTheNextFramePublishes", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendFillTimeout::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	AddExpectedMessage(TEXT("did not finish within"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	const FName Name = AS::UniqueName(TEXT("Fill"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	SpoutAsyncSendTestHooks::TimeoutFills = 1;
	AS::Send(Name, Source.Get());
	FSpoutAsyncSendStats S = AS::Stats(Name);
	TestEqual(TEXT("the frame failed its fill"), AS::Outcome(S, AS::EOutcome::FailedFill), int64(1));
	TestEqual(TEXT("and was not published"), S.Published(), int64(0));
	AS::Upload(Source.Get(), 2);
	AS::Send(Name, Source.Get());
	TestEqual(TEXT("the next frame publishes"), AS::Stats(Name).Published(), int64(1));
	AS::FReceiver R;
	TestTrue(TEXT("its image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	AS::CheckIdentity(*this, Name, TEXT("after a failed fill"));
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendFailedSignal, "SpoutPlugin.AsyncSend.AFailedDrainSignalKeepsAccessUntilTheQueryProvesTheCopy", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendFailedSignal::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	AddExpectedMessage(TEXT("a fence signal on the native device failed"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	const FName Name = AS::UniqueName(TEXT("Signal"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Other(AS::MakeSource(80, 40));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	constexpr int32 DelayMs = 300;
	SpoutAsyncSendTestHooks::FailSignals = 1;
	SpoutAsyncSendTestHooks::DelayDrainMs = DelayMs;
	AS::Upload(Source.Get(), 2);
	AS::SendNoFlush(Name, Source.Get());
	const double Held = AS::WaitUntil([&] { const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name); return E && E->FrameSync.IsAccessHeld(); }, 2.0);
	TestTrue(TEXT("the worker took access for the copy"), Held > 0.0);
	if (Held > 0.0)
	{
		while (FPlatformTime::Seconds() < Held + 0.15) { FPlatformProcess::SleepNoStats(0.005f); }
		const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
		TestTrue(TEXT("with no fence value to prove the copy, access is still held"), E && E->FrameSync.IsAccessHeld());
		TestFalse(TEXT("and no other holder can take the access mutex"), AS::AccessFree(Name));
		const double Freed = AS::WaitUntil([&] { const TSharedPtr<FSpoutSenderEntry> X = AS::SenderEntry(Name); return X && !X->FrameSync.IsAccessHeld(); }, 5.0);
		TestTrue(FString::Printf(TEXT("access is given back once the query proved the copy (held %.0f ms; the proof took %d)"), (Freed - Held) * 1000.0, DelayMs),
			Freed > 0.0 && (Freed - Held) * 1000.0 >= DelayMs - 50.0);
	}
	FlushRenderingCommands();
	FSpoutAsyncSendStats S = AS::Stats(Name);
	TestEqual(TEXT("the frame failed its drain and was not announced"), AS::Outcome(S, AS::EOutcome::FailedDrain), int64(1));
	TestEqual(TEXT("one announcement in all"), S.Published(), int64(1));
	AS::Upload(Source.Get(), 3);
	AS::Send(Name, Source.Get());
	S = AS::Stats(Name);
	TestEqual(TEXT("the same size is not accepted any more (its set stopped)"), AS::Refused(S, SpoutSendRing::ENotAccepted::Unpublishable), int64(1));
	AS::Upload(Other.Get(), 4);
	AS::Send(Name, Other.Get());
	TestEqual(TEXT("a new size starts again and publishes"), AS::Stats(Name).Published(), int64(2));
	AS::CheckIdentity(*this, Name, TEXT("after a failed signal"));
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendLongCopy, "SpoutPlugin.AsyncSend.ALongNativeCopyKeepsAccessUntilItIsProven", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendLongCopy::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	const FName Name = AS::UniqueName(TEXT("LongCopy"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	constexpr int32 DelayMs = 400;
	SpoutAsyncSendTestHooks::DelayDrainMs = DelayMs;
	AS::Upload(Source.Get(), 2);
	AS::SendNoFlush(Name, Source.Get());
	const double Held = AS::WaitUntil([&] { const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name); return E && E->FrameSync.IsAccessHeld(); }, 2.0);
	TestTrue(TEXT("the worker holds access for the copy"), Held > 0.0);
	if (Held > 0.0)
	{
		while (FPlatformTime::Seconds() < Held + 0.2) { FPlatformProcess::SleepNoStats(0.005f); }
		TestFalse(TEXT("200 ms in, no other holder can take the access mutex"), AS::AccessFree(Name));
		TestEqual(TEXT("and the frame is not announced yet"), AS::Stats(Name).Published(), int64(1));
		const double Done = AS::WaitUntil([&] { return AS::Stats(Name).Published() == 2; }, 5.0);
		TestTrue(FString::Printf(TEXT("it is announced once proven (%.0f ms after access was taken; the copy took %d)"), (Done - Held) * 1000.0, DelayMs),
			Done > 0.0 && (Done - Held) * 1000.0 >= DelayMs - 50.0);
	}
	AS::FReceiver R;
	TestTrue(TEXT("its image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	AS::CheckIdentity(*this, Name, TEXT("after a long copy"));
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendInstallRefused, "SpoutPlugin.AsyncSend.ARefusedInstallationFailsTheFrameAndIsRetried", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendInstallRefused::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	const FName Name = AS::UniqueName(TEXT("Install"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	SpoutAsyncSendTestHooks::FailInstalls = 1;
	AS::Send(Name, Source.Get());
	TestEqual(TEXT("the frame failed its installation"), AS::Outcome(AS::Stats(Name), AS::EOutcome::FailedInstall), int64(1));
	// After the back-off (10 ms at first) the next frame is accepted and installs.
	FPlatformProcess::Sleep(0.05f);
	AS::Upload(Source.Get(), 2);
	AS::Send(Name, Source.Get());
	TestEqual(TEXT("the next frame installs and publishes"), AS::Stats(Name).Published(), int64(1));
	AS::FReceiver R;
	TestTrue(TEXT("its image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	AS::CheckIdentity(*this, Name, TEXT("after a refused installation"));
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendCannotStart, "SpoutPlugin.AsyncSend.AStreamThatCannotStartUsesTheSynchronousSend", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendCannotStart::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	AddExpectedMessage(TEXT("could not start"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	const FName Name = AS::UniqueName(TEXT("NoStart"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	SpoutAsyncSendTestHooks::FailCreations = 1;
	AS::Send(Name, Source.Get());
	const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
	TestTrue(TEXT("the entry uses the synchronous send"), E && SpoutTest::RenderState(*E).AsyncSendMode == 0 && SpoutTest::RenderState(*E).SlotSend.IsValid() && !AS::Stream(Name).IsValid());
	TestEqual(TEXT("no stream object is left"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	AS::Upload(Source.Get(), 2);
	AS::Send(Name, Source.Get());
	TestTrue(TEXT("and keeps it (no second attempt, no second warning)"), E && SpoutTest::RenderState(*E).AsyncSendMode == 0);
	AS::FReceiver R;
	TestTrue(TEXT("the image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTwoSenders, "SpoutPlugin.AsyncSend.TwoSendersWithOneBlockedPublishIndependently", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTwoSenders::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName A = AS::UniqueName(TEXT("Blocked"));
	const FName B = AS::UniqueName(TEXT("Free"));
	TStrongObjectPtr<UTextureRenderTarget2D> SourceA(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> SourceB(AS::MakeSource(48, 24));
	AS::Upload(SourceA.Get(), 1);
	AS::Upload(SourceB.Get(), 1);
	AS::Send(A, SourceA.Get());
	AS::Send(B, SourceB.Get());
	const TSharedPtr<FSpoutSenderEntry> EA = AS::SenderEntry(A);
	const int64 BaselineA = EA ? int64(EA->FrameSync.GetFailedAcquireCount()) - AS::Stats(A).FailedAttempts : -1;
	{
		AS::FAccessHolder Holder(A);
		AS::Upload(SourceA.Get(), 2);
		AS::Upload(SourceB.Get(), 2);
		AS::SendNoFlush(A, SourceA.Get());
		AS::SendNoFlush(B, SourceB.Get());
		const double BDone = AS::WaitUntil([&] { return AS::Stats(B).Published() == 2; }, 1.0);
		TestTrue(TEXT("the free sender publishes while the other is blocked"), BDone > 0.0);
		TestEqual(TEXT("the blocked one has not"), AS::Stats(A).Published(), int64(1));
		TestTrue(TEXT("the blocked one's frame is abandoned after its deadline"), AS::WaitUntil([&] { return AS::Stats(A).AccessAbandoned() == 1; }, 1.0) > 0.0);
	}
	AS::FReceiver R;
	TestTrue(TEXT("the free sender's image arrives exactly"), R.ReceiveExact(B, SourceB.Get()));
	TestTrue(TEXT("the blocked sender made failed attempts"), AS::Stats(A).FailedAttempts > 0);
	AS::CheckIdentity(*this, A, TEXT("blocked sender"), BaselineA);
	AS::CheckIdentity(*this, B, TEXT("free sender"));
	R.Close(B);
	AS::CloseSender(A);
	AS::CloseSender(B);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendJoinedBatch, "SpoutPlugin.AsyncSend.ANameSentAloneKeepsItsSenderWhenASecondNameJoins", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendJoinedBatch::RunTest(const FString&)
{
	// Two Game Viewport Only senders started at different times: the first publishes alone through its asynchronous
	// sender, then both names are published from one image in each batch. The first name keeps publishing; it is not
	// refused as a second source of its own name.
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName First = AS::UniqueName(TEXT("First"));
	const FName Second = AS::UniqueName(TEXT("Second"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	TestTrue(TEXT("the first name, sent alone, is accepted"), AS::Send(First, Source.Get()));
	const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(First);
	if (!TestTrue(TEXT("and publishes through its asynchronous sender"), E.IsValid() && AS::Stream(First).IsValid()))
	{
		AS::CloseSender(First);
		return false;
	}
	TestEqual(TEXT("its first frame is published"), AS::Stats(First).Published(), int64(1));

	const TArray<FName> Both = { First, Second };
	for (int32 Frame = 2; Frame <= 4; ++Frame)
	{
		AS::Upload(Source.Get(), Frame);
		TestTrue(FString::Printf(TEXT("batch %d is queued"), Frame), FSpoutSender::SendBatchForTesting(Both, Source.Get()));
		FlushRenderingCommands();
	}
	TestEqual(TEXT("no send to the first name was refused"), E->RefusedSynchronousSends.load(), int64(0));
	TestEqual(TEXT("the first name published every batch through its asynchronous sender"), AS::Stats(First).Published(), int64(4));
	AS::CheckIdentity(*this, First, TEXT("after the batches"));
	AS::FReceiver FirstReceiver;
	TestTrue(TEXT("the first name's image arrives exactly"), FirstReceiver.ReceiveExact(First, Source.Get()));
	FirstReceiver.Close(First);
	AS::FReceiver SecondReceiver;
	TestTrue(TEXT("the second name's image arrives exactly"), SecondReceiver.ReceiveExact(Second, Source.Get()));
	SecondReceiver.Close(Second);
	AS::CloseSender(First);
	AS::CloseSender(Second);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendLoopback, "SpoutPlugin.AsyncSend.UnrealReceivesItsOwnAsynchronousSend", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendLoopback::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName Name = AS::UniqueName(TEXT("Loopback"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	const TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
	const int64 FailedBefore = E ? E->FrameSync.GetFailedAcquireCount() : 0;
	const int64 AttemptsBefore = AS::Stats(Name).FailedAttempts;
	AS::FReceiver R;
	// The render thread's receive and the worker contend for one named mutex from two threads; each wait is bounded and
	// neither waits for the other's thread.
	for (int32 I = 2; I <= 40; ++I)
	{
		AS::Upload(Source.Get(), I);
		USpoutBPFunctionLibrary::SpoutSender(Name, ESpoutSendTextureFrom::TextureRenderTarget2D, Source.Get());
		R.Call(Name);
	}
	FlushRenderingCommands();
	TestTrue(TEXT("the last image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	const FSpoutAsyncSendStats S = AS::Stats(Name);
	TestEqual(TEXT("40 frames accepted"), S.Accepted, int64(40));
	TestEqual(TEXT("nothing owed"), S.InFlight, int64(0));
	TestTrue(TEXT("frames were published"), S.Published() > 1);
	if (E)
	{
		TestEqual(TEXT("every failed attempt of the worker is one failed acquisition"),
			int64(E->FrameSync.GetFailedAcquireCount()) - FailedBefore, S.FailedAttempts - AttemptsBefore);
	}
	AS::CheckIdentity(*this, Name, TEXT("after a loopback"));
	R.Close(Name);
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendOutcomeLog, "SpoutPlugin.AsyncSend.TheOutcomeLogReconcilesWithTheCounters", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendOutcomeLog::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FString File = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(),
		FString::Printf(TEXT("SpoutAsyncSendOutcomesTest-%s.csv"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))));
	ON_SCOPE_EXIT { IFileManager::Get().Delete(*File, false, true, true); };
	const FName Name = AS::UniqueName(TEXT("Outcomes"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Next(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Upload(Next.Get(), 2);
	FSpoutAsyncSendStats Final;
	uint64 Object = 0;
	{
		AS::FScopedVariable Log(TEXT("r.Spout.Dev.AsyncSend.OutcomeLog"), *File);
		const uint64 FrameBefore = GFrameCounter;
		AS::Send(Name, Source.Get());              // published
		{
			AS::FAccessHolder Holder(Name);
			AS::SendNoFlush(Name, Source.Get());   // abandoned at its deadline, or ended by the next one
			AS::WaitUntil([&] { return AS::Stats(Name).FailedAttempts > 0; }, 1.0);
			AS::SendNoFlush(Name, Next.Get());
			AS::SendNoFlush(Name, Next.Get());     // both slots in use: not accepted (no slot), or accepted if one ended
			AS::WaitUntil([&] { return AS::Stats(Name).InFlight <= 1; }, 1.0);
		}
		FlushRenderingCommands();
		AS::Send(Name, Source.Get());              // published
		TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Kept = AS::Stream(Name);
		{
			// A frame owed when the stream stops (the close, not the deadline, resolves it): abandoned with limit=stop.
			AS::FHooksReset Reset;
			SpoutAsyncSendTestHooks::AccessDeadlineMs = 10000;
			AS::FAccessHolder Holder(Name);
			AS::SendNoFlush(Name, Next.Get());
			TestTrue(TEXT("a frame is owed when the stream stops"), Kept && Kept->GetStats().InFlight == 1);
			USpoutBPFunctionLibrary::CloseSender(Name);    // the stream stops: the owed frame's row, then its summary row
		}
		FlushRenderingCommands();
		if (!TestTrue(TEXT("the stream was kept for its counters"), Kept.IsValid())) return false;
		Final = Kept->GetStats();
		Kept.Reset();
		TestTrue(TEXT("the frames include a published and an access-abandoned or superseded one"), Final.Published() >= 2 && Final.AccessAbandoned() + Final.Superseded() >= 1);
		TestEqual(TEXT("the frame owed at the stop was abandoned there"), Final.StopOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)], int64(1));
		TestTrue(TEXT("sends were made in this test's game frames"), GFrameCounter >= FrameBefore);
		FSpoutAsyncSendStream::FlushOutcomeLog();
	}
	TArray<FString> Lines;
	if (!TestTrue(TEXT("the outcome log was written"), FFileHelper::LoadFileToStringArray(Lines, *File) && Lines.Num() > 2)) return false;
	TestTrue(TEXT("it starts with its meta line"), Lines[0].StartsWith(TEXT("# SpoutAsyncSendOutcomes/2 pid=")) && Lines[0].Contains(TEXT("qpcFrequency=")));
	TestTrue(TEXT("then its column header"), Lines[1].StartsWith(TEXT("kind,stream,streamObject,set,frame,sendTick,sendQpc")));
	const FString Quoted = FString::Printf(TEXT("\"%s\""), *Name.ToString());
	TArray<TArray<FString>> Frames, Refused, Summary, Created;
	for (int32 I = 2; I < Lines.Num(); ++I)
	{
		TArray<FString> C;
		Lines[I].ParseIntoArray(C, TEXT(","), false);
		if (C.Num() < 18 || C[1] != Quoted) continue;
		if (C[0] == TEXT("F")) Frames.Add(C);
		else if (C[0] == TEXT("N")) Refused.Add(C);
		else if (C[0] == TEXT("S")) Summary.Add(C);
		else if (C[0] == TEXT("C")) Created.Add(C);
	}
	TestEqual(TEXT("one stream object started"), Created.Num(), 1);
	if (!TestEqual(TEXT("and one summary row"), Summary.Num(), 1)) return false;
	Object = FCString::Strtoui64(*Summary[0][2], nullptr, 10);
	TestEqual(TEXT("one row per accepted frame"), int64(Frames.Num()), Final.Accepted);
	TestEqual(TEXT("one row per refused send"), int64(Refused.Num()), Final.NotAccepted[0] + Final.NotAccepted[1] + Final.NotAccepted[2] + Final.NotAccepted[3]);
	TMap<FString, int64> ByOutcome;
	int64 LimitedByFlush = 0, LimitedByStop = 0;
	for (const TArray<FString>& C : Frames)
	{
		LimitedByFlush += C[17] == TEXT("limit=flush") ? 1 : 0;
		LimitedByStop += C[17] == TEXT("limit=stop") ? 1 : 0;
	}
	TestEqual(TEXT("rows resolved with one attempt at a flush equal the counter"), LimitedByFlush, AS::Sum(Final.FlushOutcomes));
	TestEqual(TEXT("rows resolved with one attempt at the stop equal the counter"), LimitedByStop, AS::Sum(Final.StopOutcomes));
	uint64 PreviousResolved = 0;
	bool bContiguous = true, bOrdered = true, bTimed = true, bOrigin = true;
	for (int32 I = 0; I < Frames.Num(); ++I)
	{
		const TArray<FString>& C = Frames[I];
		bContiguous &= FCString::Strtoui64(*C[4], nullptr, 10) == uint64(I + 1) && FCString::Strtoui64(*C[2], nullptr, 10) == Object;
		const uint64 SendQpc = FCString::Strtoui64(*C[6], nullptr, 10), Accept = FCString::Strtoui64(*C[8], nullptr, 10);
		const uint64 Acquired = FCString::Strtoui64(*C[11], nullptr, 10), Publish = FCString::Strtoui64(*C[12], nullptr, 10), Resolved = FCString::Strtoui64(*C[13], nullptr, 10);
		bOrigin &= FCString::Atoi64(*C[5]) > 0 && SendQpc > 0 && SendQpc <= Accept;
		bTimed &= Accept > 0 && Resolved >= Accept && (C[14] != TEXT("Published") || (Acquired >= Accept && Publish >= Acquired && Resolved >= Publish));
		bOrdered &= Resolved >= PreviousResolved;
		PreviousResolved = Resolved;
		ByOutcome.FindOrAdd(C[14]) += 1;
	}
	TestTrue(TEXT("frame rows are contiguous from 1, all of one stream object"), bContiguous);
	TestTrue(TEXT("each carries its originating game frame and QPC, before its acceptance"), bOrigin);
	TestTrue(TEXT("acceptance, access, announcement and resolution are in order"), bTimed);
	TestTrue(TEXT("frames are resolved in acceptance order"), bOrdered);
	TestEqual(TEXT("published rows equal the counter"), ByOutcome.FindRef(TEXT("Published")), Final.Published());
	TestEqual(TEXT("superseded rows equal the counter"), ByOutcome.FindRef(TEXT("Superseded")), Final.Superseded());
	TestEqual(TEXT("abandoned rows equal the counter"), ByOutcome.FindRef(TEXT("AccessAbandoned")), Final.AccessAbandoned());
	const FString Detail = Summary[0][17];
	TestTrue(TEXT("the summary row carries the same counters"), Detail.Contains(FString::Printf(TEXT("accepted=%lld;published=%lld;superseded=%lld;accessAbandoned=%lld;"),
		Final.Accepted, Final.Published(), Final.Superseded(), Final.AccessAbandoned())) && Detail.Contains(TEXT("inFlight=0;")) && Detail.Contains(TEXT("untracedFrames=0;")));
	TestTrue(TEXT("and the counts apart, at a flush and at the stop"), Detail.Contains(FString::Printf(TEXT("flushPublished=%lld;flushSuperseded=%lld;flushAccessAbandoned=%lld;flushFailed=%lld;"),
		Final.FlushOutcomes[1], Final.FlushOutcomes[2], Final.FlushOutcomes[3], FSpoutAsyncSendStats::FailedIn(Final.FlushOutcomes)))
		&& Detail.Contains(FString::Printf(TEXT("stopPublished=%lld;stopSuperseded=%lld;stopAccessAbandoned=%lld;stopFailed=%lld;"),
		Final.StopOutcomes[1], Final.StopOutcomes[2], Final.StopOutcomes[3], FSpoutAsyncSendStats::FailedIn(Final.StopOutcomes))));
	TestEqual(TEXT("a stop row exists"), LimitedByStop, int64(1));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendOutcomeLogPath, "SpoutPlugin.AsyncSend.TheOutcomeLogLosesNoRowWhenItsPathChanges", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendOutcomeLogPath::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FString Stem = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(),
		FString::Printf(TEXT("SpoutAsyncSendOutcomesPath-%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))));
	const FString FileA = Stem + TEXT("-a.csv"), FileB = Stem + TEXT("-b.csv");
	ON_SCOPE_EXIT { IFileManager::Get().Delete(*FileA, false, true, true); IFileManager::Get().Delete(*FileB, false, true, true); };
	const FName Name = AS::UniqueName(TEXT("OutcomePath"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	IConsoleVariable* Log = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Spout.Dev.AsyncSend.OutcomeLog"));
	if (!TestNotNull(TEXT("the outcome log variable exists"), Log)) return false;
	const FString Before = Log->GetString();
	ON_SCOPE_EXIT { Log->Set(*Before, ECVF_SetByConsole); };
	Log->Set(*FileA, ECVF_SetByConsole);
	for (int32 I = 0; I < 3; ++I) AS::Send(Name, Source.Get());
	Log->Set(*FileB, ECVF_SetByConsole);          // rows queued before the change go to A, later ones to B
	for (int32 I = 0; I < 2; ++I) AS::Send(Name, Source.Get());
	Log->Set(*FileA, ECVF_SetByConsole);          // back to A: appended, with no second header
	AS::Send(Name, Source.Get());
	const FSpoutAsyncSendStats Final = AS::Stats(Name);
	AS::CloseSender(Name);
	Log->Set(TEXT(""), ECVF_SetByConsole);         // off: what was queued is written first
	auto Count = [this, &Name](const FString& File, int32& OutFrames, int32& OutHeaders, int32& OutSummaries, int32& OutMeta)
	{
		TArray<FString> Lines;
		FFileHelper::LoadFileToStringArray(Lines, *File);
		const FString Quoted = FString::Printf(TEXT("\"%s\","), *Name.ToString());
		const FString Meta = FString::Printf(TEXT("# SpoutAsyncSendOutcomes/2 pid=%u "), FPlatformProcess::GetCurrentProcessId());
		OutFrames = OutHeaders = OutSummaries = OutMeta = 0;
		for (const FString& L : Lines)
		{
			OutHeaders += L.StartsWith(TEXT("kind,stream,"));
			OutFrames += L.StartsWith(TEXT("F,") + Quoted);
			OutSummaries += L.StartsWith(TEXT("S,") + Quoted);
			OutMeta += L.StartsWith(Meta);
		}
	};
	int32 FramesA, HeadersA, SummariesA, MetaA, FramesB, HeadersB, SummariesB, MetaB;
	Count(FileA, FramesA, HeadersA, SummariesA, MetaA);
	Count(FileB, FramesB, HeadersB, SummariesB, MetaB);
	TestEqual(TEXT("six frames accepted"), Final.Accepted, int64(6));
	TestEqual(TEXT("every frame has exactly one row across the two files"), int64(FramesA + FramesB), Final.Accepted);
	TestTrue(TEXT("rows went to the file that was set when they were queued"), FramesA >= 3 && FramesB >= 1);
	TestEqual(TEXT("each file has its header once"), HeadersA * 10 + HeadersB, 11);
	// A meta line each time this process starts writing to a file: A twice (it came back to A), B once.
	TestEqual(TEXT("a meta line marks each start of writing"), MetaA * 10 + MetaB, 21);
	TestEqual(TEXT("the summary row was written once, after the stream stopped"), SummariesA + SummariesB, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendOutcomeLogWake, "SpoutPlugin.AsyncSend.TheOutcomeLogGivesBackItsWakeEventOnlyAfterAFlushRequestUsingIt", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendOutcomeLogWake::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	namespace H = SpoutAsyncSendTestHooks;
	AS::FHooksReset Reset;
	const FString File = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(),
		FString::Printf(TEXT("SpoutAsyncSendOutcomesWake-%s.csv"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))));
	ON_SCOPE_EXIT { IFileManager::Get().Delete(*File, false, true, true); };
	ON_SCOPE_EXIT { H::ReopenOutcomeLog(); };   // declared first: runs after the variable is given back, as a module startup
	AS::FScopedVariable Log(TEXT("r.Spout.Dev.AsyncSend.OutcomeLog"), *File);
	if (!TestNotNull(TEXT("the outcome log variable exists"), Log.Variable)) return false;
	// A stream's Stop makes its own flush requests: none may run beside the test's.
	if (!TestEqual(TEXT("no asynchronous send stream is alive"), FSpoutAsyncSendStream::GetLiveStreams(), 0)) return false;
	const H::FOutcomeLogState On = H::GetOutcomeLogState();
	if (!TestTrue(TEXT("the log is on, with its writer and its wake event"), On.bOn && On.bWriter && On.bWake && !On.bClosed)) return false;

	// (a) A flush request (as a stream's Stop makes it, here on another thread) is using the event when the module's
	// shutdown starts.
	int32 Triggered = H::FlushRequestsTriggered.load(), Returned = H::OutcomeLogEventsReturned.load();
	TFuture<void> Request = Async(EAsyncExecution::Thread, [] { H::RequestOutcomeLogFlushHolding(300); });
	ON_SCOPE_EXIT { Request.Wait(); };
	if (!TestTrue(TEXT("(a) the request on another thread holds the log's lock"), AS::WaitUntil([] { return H::FlushRequestsHolding.load() > 0; }, 5.0) > 0.0)) return false;
	double Start = FPlatformTime::Seconds();
	H::CloseOutcomeLog();
	double ShutdownMs = (FPlatformTime::Seconds() - Start) * 1000.0;
	TestEqual(TEXT("(a) the shutdown returned only after the request had triggered the event"), H::FlushRequestsTriggered.load() - Triggered, 1);
	TestEqual(TEXT("(a) and then gave the event back, once"), H::OutcomeLogEventsReturned.load() - Returned, 1);
	TestTrue(FString::Printf(TEXT("(a) the shutdown waited for the request (%.0f ms of its 300 ms hold)"), ShutdownMs), ShutdownMs >= 100.0);
	Request.Wait();

	// (b) A flush request arrives after the shutdown joined the writer and before it clears and gives back the event:
	// the shutdown's own order, with no writer left to wait for.
	H::ReopenOutcomeLog();
	const H::FOutcomeLogState Again = H::GetOutcomeLogState();
	if (!TestTrue(TEXT("(b) the log is on again, with a writer and an event"), Again.bOn && Again.bWriter && Again.bWake && !Again.bClosed)) return false;
	Triggered = H::FlushRequestsTriggered.load();
	Returned = H::OutcomeLogEventsReturned.load();
	TFuture<void> Late;
	bool bLateHeld = false;
	ON_SCOPE_EXIT { H::OnOutcomeLogWriterJoined = nullptr; if (Late.IsValid()) Late.Wait(); };
	H::OnOutcomeLogWriterJoined = [&Late, &bLateHeld]
	{
		Late = Async(EAsyncExecution::Thread, [] { H::RequestOutcomeLogFlushHolding(300); });
		bLateHeld = SpoutAsyncSendTests::WaitUntil([] { return H::FlushRequestsHolding.load() > 0; }, 5.0) > 0.0;
	};
	Start = FPlatformTime::Seconds();
	H::CloseOutcomeLog();
	ShutdownMs = (FPlatformTime::Seconds() - Start) * 1000.0;
	H::OnOutcomeLogWriterJoined = nullptr;
	if (!TestTrue(TEXT("(b) the request held the log's lock once the writer was joined"), bLateHeld)) return false;
	TestEqual(TEXT("(b) the shutdown returned only after the request had triggered the event"), H::FlushRequestsTriggered.load() - Triggered, 1);
	TestEqual(TEXT("(b) and then gave the event back, once"), H::OutcomeLogEventsReturned.load() - Returned, 1);
	TestTrue(FString::Printf(TEXT("(b) the shutdown waited for the request (%.0f ms of its 300 ms hold)"), ShutdownMs), ShutdownMs >= 100.0);
	Late.Wait();

	const H::FOutcomeLogState Closed = H::GetOutcomeLogState();
	TestTrue(TEXT("after the shutdown the log is off and closed, with no writer and no event"), !Closed.bOn && !Closed.bWriter && !Closed.bWake && Closed.bClosed);
	H::RequestOutcomeLogFlush();
	TestEqual(TEXT("a request after the shutdown triggers nothing"), H::FlushRequestsTriggered.load() - Triggered, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendOutcomeLogRestart, "SpoutPlugin.AsyncSend.TheOutcomeLogRestartsAfterAShutdownUnderConcurrentFlushRequests", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendOutcomeLogRestart::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	namespace H = SpoutAsyncSendTestHooks;
	AS::FHooksReset Reset;
	const FString File = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(),
		FString::Printf(TEXT("SpoutAsyncSendOutcomesRestart-%s.csv"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))));
	ON_SCOPE_EXIT { IFileManager::Get().Delete(*File, false, true, true); };
	ON_SCOPE_EXIT { H::ReopenOutcomeLog(); };   // declared first: runs after the variable is given back, as a module startup
	AS::FScopedVariable Log(TEXT("r.Spout.Dev.AsyncSend.OutcomeLog"), *File);
	if (!TestNotNull(TEXT("the outcome log variable exists"), Log.Variable)) return false;
	const FString Tag = FGuid::NewGuid().ToString(EGuidFormats::Digits);

	// The module's shutdown writes what was queued and closes the log; a change of the variable then starts nothing;
	// the next startup writes again, after a new meta line and without a second header.
	H::PushOutcomeLogRow(FString::Printf(TEXT("X,before,%s"), *Tag));
	H::CloseOutcomeLog();
	Log.Variable->Set(*(File + TEXT(".closed.csv")), ECVF_SetByConsole);
	Log.Variable->Set(*File, ECVF_SetByConsole);
	const H::FOutcomeLogState Closed = H::GetOutcomeLogState();
	TestTrue(TEXT("while closed, a change of the variable starts no writer"), !Closed.bOn && !Closed.bWriter && !Closed.bWake && Closed.bClosed);
	H::PushOutcomeLogRow(FString::Printf(TEXT("X,closed,%s"), *Tag));
	H::ReopenOutcomeLog();
	const H::FOutcomeLogState Reopened = H::GetOutcomeLogState();
	TestTrue(TEXT("the startup starts the writer again"), Reopened.bOn && Reopened.bWriter && Reopened.bWake && !Reopened.bClosed);
	H::PushOutcomeLogRow(FString::Printf(TEXT("X,reopened,%s"), *Tag));
	FSpoutAsyncSendStream::FlushOutcomeLog();
	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *File);
	const FString Meta = FString::Printf(TEXT("# SpoutAsyncSendOutcomes/2 pid=%u "), FPlatformProcess::GetCurrentProcessId());
	int32 Metas = 0, Headers = 0, Before = 0, WhileClosed = 0, After = 0;
	for (const FString& L : Lines)
	{
		Metas += L.StartsWith(Meta);
		Headers += L.StartsWith(TEXT("kind,stream,"));
		Before += L == FString::Printf(TEXT("X,before,%s"), *Tag);
		WhileClosed += L == FString::Printf(TEXT("X,closed,%s"), *Tag);
		After += L == FString::Printf(TEXT("X,reopened,%s"), *Tag);
	}
	TestEqual(TEXT("the row queued before the shutdown was written by it"), Before, 1);
	TestEqual(TEXT("the row queued while closed was dropped"), WhileClosed, 0);
	TestEqual(TEXT("the row queued after the restart was written"), After, 1);
	TestEqual(TEXT("a meta line for each start of writing, the header once"), Metas * 10 + Headers, 21);
	TestFalse(TEXT("nothing was written to the path set while closed"), IFileManager::Get().FileExists(*(File + TEXT(".closed.csv"))));

	// Flush requests from another thread while the game thread turns the log off and on and shuts it down and starts it:
	// a smoke check of the restarts and of the events' count (the lifetime itself is the previous test's).
	const int32 Taken = H::OutcomeLogEventsTaken.load(), Returned = H::OutcomeLogEventsReturned.load();
	std::atomic<bool> bStop{false};
	std::atomic<int32> Requests{0};
	TFuture<void> Requester = Async(EAsyncExecution::Thread, [&bStop, &Requests]
	{
		while (!bStop.load())
		{
			H::RequestOutcomeLogFlush();
			Requests.fetch_add(1);
		}
	});
	ON_SCOPE_EXIT { bStop = true; Requester.Wait(); };
	if (!TestTrue(TEXT("the requesting thread runs"), AS::WaitUntil([&Requests] { return Requests.load() > 0; }, 5.0) > 0.0)) return false;
	int32 Shutdowns = 0;
	for (int32 I = 0; I < 40; ++I)
	{
		Log.Variable->Set(I % 2 ? *File : TEXT(""), ECVF_SetByConsole);
		if (I % 4 == 3)
		{
			H::CloseOutcomeLog();
			H::ReopenOutcomeLog();
			++Shutdowns;
		}
		FPlatformProcess::SleepNoStats(0.002f);
	}
	bStop = true;
	Requester.Wait();
	TestEqual(TEXT("each shutdown gave its event back, and each startup took one"),
		(H::OutcomeLogEventsTaken.load() - Taken) * 100 + (H::OutcomeLogEventsReturned.load() - Returned), Shutdowns * 100 + Shutdowns);
	const H::FOutcomeLogState End = H::GetOutcomeLogState();
	TestTrue(TEXT("the log ends on, with one writer and its event"), End.bOn && End.bWriter && End.bWake && !End.bClosed);
	return true;
}

// ---------------------------------------------------------------------------------------------
// Lifecycle under contention, same-name restart, one name one source, and the asynchronous sender with Async Receive
// in the same process.
// ---------------------------------------------------------------------------------------------

namespace SpoutAsyncSendTests
{
	/** The receiver entry of Name (role Receiver), whose FrameSync holds the sender's access during its own copies. */
	TSharedPtr<FSpoutReceiverEntry> ReceiverEntry(const FName& Name)
	{
		return FSpoutStreamRegistry::Get().FindReceiver(Name);
	}

	/** An Async Receive receiver of Name in this process. */
	struct FBetaReceiver
	{
		UTexture2D* Texture = nullptr;
		UMaterialInstanceDynamic* Material = nullptr;
		bool Call(const FName& Name)
		{
			const bool b = USpoutBPFunctionLibrary::SpoutReceiver(Name, nullptr, NAME_None, Material, Texture, nullptr, ESpoutColorSpace::Linear, true);
			FlushRenderingCommands();
			return b;
		}
		/** A receive whose render command has run, without a flush (whose end would wait for the sender's owed frames). */
		bool CallNoFlush(const FName& Name)
		{
			const bool b = USpoutBPFunctionLibrary::SpoutReceiver(Name, nullptr, NAME_None, Material, Texture, nullptr, ESpoutColorSpace::Linear, true);
			FRenderCommandFence Fence;
			Fence.BeginFence();
			Fence.Wait();
			return b;
		}
		bool ReceiveExact(const FName& Name, UTextureRenderTarget2D* Source, double TimeoutSeconds = 5.0)
		{
			TArray<FLinearColor> Sent;
			ReadPixels(SourceTexture(Source), Sent);
			const double End = FPlatformTime::Seconds() + TimeoutSeconds;
			for (;;)
			{
				if (!Call(Name) || !Texture) return false;
				TArray<FLinearColor> Got;
				FTextureResource* Resource = Texture->GetResource();
				ReadPixels(Resource ? Resource->GetTextureRHI() : nullptr, Got);
				if (Got.Num() == Sent.Num() && Got.Num() > 0 && FMemory::Memcmp(Got.GetData(), Sent.GetData(), Got.Num() * sizeof(FLinearColor)) == 0) return true;
				if (FPlatformTime::Seconds() > End) return false;
				FPlatformProcess::Sleep(0.002f);
			}
		}
		bool IsAsync(const FName& Name) const
		{
			const TSharedPtr<FSpoutReceiverEntry> E = ReceiverEntry(Name);
			return USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Receiver).EffectiveReceiveMode == ESpoutReceiveMode::Async && E && SpoutTest::RenderState(*E).Async;
		}
		FSpoutAsyncStats Stats(const FName& Name) const
		{
			const TSharedPtr<FSpoutReceiverEntry> E = ReceiverEntry(Name);
			return E && SpoutTest::RenderState(*E).Async ? SpoutTest::RenderState(*E).Async->GetStats() : FSpoutAsyncStats();
		}
		void Close(const FName& Name)
		{
			USpoutBPFunctionLibrary::CloseReceiver(Name, Texture, Material);
			FlushRenderingCommands();
		}
	};

	/**
	 * Samples, until Seconds passed, whether the sender's worker and the receiver's worker ever held the access mutex at
	 * the same time. A sample counts as an overlap only when one of them held it throughout (its acquisition count
	 * unchanged around reading the other), so a hand-over between two reads is not mistaken for one. Returns -1 on an
	 * overlap, otherwise the number of samples in which the sender's worker (bSender) or the receiver's held access: a
	 * test asserts that number is above 0, so that the samples saw the case they compare.
	 */
	int32 SampleHolds(const FName& Name, double Seconds, bool bSender)
	{
		const TSharedPtr<FSpoutSenderEntry> S = SenderEntry(Name);
		const TSharedPtr<FSpoutReceiverEntry> R = ReceiverEntry(Name);
		if (!S || !R) return 0;
		auto HeldAround = [](const FSpoutFrameSync& Long, const FSpoutFrameSync& Other)
		{
			const int32 Before = Long.GetAcquireCount();
			const bool bFirst = Long.IsAccessHeld();
			const bool bOther = Other.IsAccessHeld();
			const bool bSecond = Long.IsAccessHeld();
			return bFirst && bOther && bSecond && Long.GetAcquireCount() == Before;
		};
		int32 Held = 0;
		const double End = FPlatformTime::Seconds() + Seconds;
		while (FPlatformTime::Seconds() < End)
		{
			if (HeldAround(S->FrameSync, R->FrameSync) || HeldAround(R->FrameSync, S->FrameSync)) return -1;
			Held += (bSender ? S->FrameSync : R->FrameSync).IsAccessHeld() ? 1 : 0;
			FPlatformProcess::SleepNoStats(0.0005f);
		}
		return Held;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendStopContended, "SpoutPlugin.AsyncSend.ASessionStopUnderContentionResolvesTheOwedFrameAndCountsItApart", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendStopContended::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	AS::FHooksReset Reset;
	SpoutAsyncSendTestHooks::AccessDeadlineMs = 10000;   // the session stop, not the 100 ms deadline, resolves the owed frame
	const FName Name = AS::UniqueName(TEXT("StopContended"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Next(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Upload(Next.Get(), 2);
	AS::Send(Name, Source.Get());
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Kept = AS::Stream(Name);
	if (!TestTrue(TEXT("the first frame was published by the asynchronous sender"), Kept.IsValid() && Kept->GetStats().Published() == 1)) { AS::CloseSender(Name); return false; }
	AS::FReceiver R;
	TestTrue(TEXT("a receiver in this process has the first image"), R.ReceiveExact(Name, Source.Get()));
	const FSpoutAsyncSendStats First = Kept->GetStats();
	{
		AS::FAccessHolder Holder(Name);
		TestTrue(TEXT("another holder took the access mutex"), Holder.bHeld);
		AS::SendNoFlush(Name, Next.Get());
		const int64 OwedAtStop = Kept->GetStats().InFlight;
		TestEqual(TEXT("one frame is owed when the session stops"), OwedAtStop, int64(1));
		const double StoppedAt = FPlatformTime::Seconds();
		USpoutBPFunctionLibrary::CloseAllStreams();
		const double Took = FPlatformTime::Seconds() - StoppedAt;
		TestTrue(FString::Printf(TEXT("the session stop resolved it with one bounded attempt and returned (%.1f ms)"), Took * 1000.0), Took < 0.5);
		const FSpoutAsyncSendStats S = Kept->GetStats();
		TestEqual(TEXT("the owed frame was abandoned for access"), S.AccessAbandoned(), First.AccessAbandoned() + 1);
		TestEqual(TEXT("it was never announced: a receiver keeps the last published image"), S.Published(), First.Published());
		TestEqual(TEXT("nothing is owed"), S.InFlight, int64(0));
		TestEqual(TEXT("and it is counted apart, as resolved with one attempt at the stop's flush or the stream's stop"),
			S.FlushOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)] + S.StopOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)]
			- First.FlushOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)] - First.StopOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)], OwedAtStop);
		TestTrue(TEXT("the counts apart are subsets of the outcomes"), AS::Sum(S.FlushOutcomes) + AS::Sum(S.StopOutcomes) <= S.Published() + S.Superseded() + S.AccessAbandoned() + S.Failed());
		TestEqual(TEXT("no rule of the bookkeeping was broken"), S.RuleViolations, int64(0));
		TestFalse(TEXT("the other holder still has the access mutex: nothing was taken from it"), AS::AccessFree(Name));
	}
	Kept.Reset();
	TestEqual(TEXT("no stream object is left"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("nothing holds the access mutex"), AS::AccessFree(Name));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendRestartContended, "SpoutPlugin.AsyncSend.ASameNameRestartUnderContentionStartsANewStreamThatPublishes", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendRestartContended::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	// While the holder has the access mutex the new stream's frame waits (the asynchronous sender's warning), and while
	// the old entry is still held its name stays registered, so the reopened entry's registration is refused and retried.
	AddExpectedMessage(TEXT("sender '.*': shared-texture access was unavailable because a receiver still held it.*\\(asynchronous send\\)"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	AddExpectedMessage(TEXT("sender '.*': Spout refused the registration for"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 0);
	AS::FHooksReset Reset;
	SpoutAsyncSendTestHooks::AccessDeadlineMs = 10000;   // the close, not the 100 ms deadline, resolves the old stream's frame
	const FName Name = AS::UniqueName(TEXT("Restart"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Second(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Third(AS::MakeSource(96, 48));   // the restarted sender has another size
	TStrongObjectPtr<UTextureRenderTarget2D> Fourth(AS::MakeSource(96, 48));
	AS::Upload(Source.Get(), 1);
	AS::Upload(Second.Get(), 2);
	AS::Upload(Third.Get(), 3);
	AS::Upload(Fourth.Get(), 4);
	AS::Send(Name, Source.Get());
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Old = AS::Stream(Name);
	if (!TestTrue(TEXT("the first stream published"), Old.IsValid() && Old->GetStats().Published() == 1)) { AS::CloseSender(Name); return false; }
	AS::FReceiver R;
	TestTrue(TEXT("the receiver has the first image"), R.ReceiveExact(Name, Source.Get()));

	// 1. Close and reopen at once while another holder has the access mutex.
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> New;
	{
		AS::FAccessHolder Holder(Name);
		AS::SendNoFlush(Name, Second.Get());
		TestEqual(TEXT("the old stream owes a frame"), Old->GetStats().InFlight, int64(1));
		USpoutBPFunctionLibrary::CloseSender(Name);
		const FSpoutAsyncSendStats O = Old->GetStats();
		TestEqual(TEXT("the close resolved the old stream's frame: abandoned for access, at the stop"), O.StopOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)], int64(1));
		TestEqual(TEXT("the old stream owes nothing"), O.InFlight, int64(0));
		TestEqual(TEXT("its account holds"), O.Accepted, O.Published() + O.Superseded() + O.AccessAbandoned() + O.Failed());
		AS::SendNoFlush(Name, Third.Get());
		New = AS::Stream(Name);
		TestTrue(TEXT("the same name has a new stream object"), New.IsValid() && New != Old);
		if (New)
		{
			TestTrue(TEXT("its frame tries for access while the holder has it"), AS::WaitUntil([&] { return New->GetStats().FailedAttempts > 0 || New->GetStats().Failed() > 0; }, 1.0) > 0.0);
			TestEqual(TEXT("and is not published while the holder has it"), New->GetStats().Published(), int64(0));
		}
	}
	if (!New) { R.Close(Name); AS::CloseSender(Name); return false; }
	TestTrue(TEXT("once access is free the restarted sender publishes"), AS::WaitUntil([&] { AS::Send(Name, Third.Get()); return New->GetStats().Published() >= 1; }, 3.0) > 0.0);
	TestTrue(TEXT("the receiver opened before the restart gets the new image exactly, at the new size"), R.ReceiveExact(Name, Third.Get()));
	AS::CheckIdentity(*this, Name, TEXT("after a restart under contention"));
	Old.Reset();

	// 2. Close and reopen while something still holds the old entry (as a render command can): its stream keeps running
	//    until the entry goes, and the new entry's frames are accounted for, never hidden, until the name is free.
	TSharedPtr<FSpoutSenderEntry> OldEntry = AS::SenderEntry(Name);
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Middle = New;
	New.Reset();
	const double ClosedAt = FPlatformTime::Seconds();
	USpoutBPFunctionLibrary::CloseSender(Name);
	TestTrue(TEXT("the close returns at once while the old entry is still held (its stream stops when the entry goes)"), FPlatformTime::Seconds() - ClosedAt < 0.5);
	AS::Send(Name, Fourth.Get());
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Latest = AS::Stream(Name);
	TestTrue(TEXT("the reopened name has its own stream"), Latest.IsValid() && Latest != Middle);
	TestTrue(TEXT("the old entry's stream still runs while the entry is held"), Middle.IsValid() && !Middle->IsStopped());
	OldEntry.Reset();
	TestTrue(TEXT("the old entry's stream stopped when the entry went, owing nothing"), Middle.IsValid() && Middle->IsStopped() && Middle->GetStats().InFlight == 0);
	Middle.Reset();
	if (Latest)
	{
		TestTrue(TEXT("once the old entry is gone the reopened sender publishes"), AS::WaitUntil([&] { AS::Send(Name, Fourth.Get()); return Latest->GetStats().Published() >= 1; }, 3.0) > 0.0);
		const FSpoutAsyncSendStats L = Latest->GetStats();
		AddInfo(FString::Printf(TEXT("reopened while the old entry was held: accepted %lld, published %lld, failed %lld (install %lld), not accepted unpublishable %lld"),
			L.Accepted, L.Published(), L.Failed(), L.Outcomes[static_cast<int32>(AS::EOutcome::FailedInstall)], AS::Refused(L, AS::ENotAccepted::Unpublishable)));
	}
	TestTrue(TEXT("and the receiver gets its image exactly"), R.ReceiveExact(Name, Fourth.Get()));
	AS::CheckIdentity(*this, Name, TEXT("after a reopen while the old entry was held"));
	Latest.Reset();
	R.Close(Name);
	AS::CloseSender(Name);
	TestEqual(TEXT("no stream object is left"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("nothing holds the access mutex"), AS::AccessFree(Name));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendOneSource, "SpoutPlugin.AsyncSend.TheOneNameOneSourceRuleRefusesCountsAndWarnsOncePerInterval", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendOneSource::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	// The rule's function (SpoutAsyncSendRefusesSynchronousSend), which the render path calls for every synchronous send
	// to a name before anything else; a viewport send itself needs a game viewport, which this context does not have.
	// Exactly one warning for a burst of refusals within the 5 s interval.
	AddExpectedMessage(TEXT("sender '.*': a viewport send to a name whose render-target sender uses the asynchronous send was refused"),
		ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	// The two synchronous render-target senders below have their asynchronous sender refused by the test hook.
	AddExpectedMessage(TEXT("could not start"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 2);
	AS::FHooksReset Reset;
	const FName Name = AS::UniqueName(TEXT("OneSource"));
	const FName Other = AS::UniqueName(TEXT("Synchronous"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Send(Name, Source.Get());
	TSharedPtr<FSpoutSenderEntry> E = AS::SenderEntry(Name);
	if (!TestTrue(TEXT("the name's render-target sender uses the asynchronous sender"), E.IsValid() && AS::Stream(Name).IsValid())) { AS::CloseSender(Name); return false; }
	constexpr int32 Burst = 50;
	int32 Refused = 0;
	ENQUEUE_RENDER_COMMAND(SpoutAsyncSendRefuseBurst)([E, &Refused, Count = Burst](FRHICommandListImmediate&)
	{
		for (int32 I = 0; I < Count; ++I) Refused += SpoutAsyncSendRefusesSynchronousSend(*E) ? 1 : 0;
	});
	FlushRenderingCommands();
	TestEqual(TEXT("every synchronous send to the name is refused"), Refused, Burst);
	TestEqual(TEXT("and each one is counted"), E->RefusedSynchronousSends.load(), int64(Burst));
	TestEqual(TEXT("the asynchronous sender's frames are not touched"), AS::Stats(Name).Published(), int64(1));

	// A name whose sender is synchronous is never refused.
	SpoutAsyncSendTestHooks::FailCreations = 1;
	AS::Send(Other, Source.Get());
	const TSharedPtr<FSpoutSenderEntry> O = AS::SenderEntry(Other);
	bool bOtherRefused = true;
	if (O)
	{
		ENQUEUE_RENDER_COMMAND(SpoutAsyncSendRefuseOther)([O, &bOtherRefused](FRHICommandListImmediate&) { bOtherRefused = SpoutAsyncSendRefusesSynchronousSend(*O); });
		FlushRenderingCommands();
	}
	TestTrue(TEXT("a synchronous sender's name is not refused"), O.IsValid() && !bOtherRefused && O->RefusedSynchronousSends.load() == 0);
	AS::CloseSender(Other);

	// After the asynchronous sender closes, the name may be published by another source.
	E.Reset();
	AS::CloseSender(Name);
	{
		SpoutAsyncSendTestHooks::FailCreations = 1;
		AS::Upload(Source.Get(), 2);
		TestTrue(TEXT("the reopened name accepts a synchronous send"), AS::Send(Name, Source.Get()));
		const TSharedPtr<FSpoutSenderEntry> Again = AS::SenderEntry(Name);
		TestTrue(TEXT("through the synchronous slot send"), Again.IsValid() && SpoutTest::RenderState(*Again).SlotSend.IsValid() && !AS::Stream(Name).IsValid());
		AS::FReceiver R;
		TestTrue(TEXT("and its image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
		R.Close(Name);
	}
	AS::CloseSender(Name);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendBetaDrain, "SpoutPlugin.AsyncSend.AsyncReceiveBetaReceivesTheAsynchronousSendAndWaitsOutItsLongDrain", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendBetaDrain::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	FSpoutNativeDevice::Get().ReenableForTest();
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	const FName Name = AS::UniqueName(TEXT("BetaDrain"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Late(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Upload(Late.Get(), 99);
	AS::Send(Name, Source.Get());
	AS::FBetaReceiver B;
	TestTrue(TEXT("the first image arrives through Async Receive"), B.ReceiveExact(Name, Source.Get()) && B.IsAsync(Name));
	for (int32 I = 2; I <= 20; ++I)
	{
		AS::Upload(Source.Get(), I);
		AS::Send(Name, Source.Get());
		B.Call(Name);
	}
	TestTrue(TEXT("the last image of a sequence arrives exactly"), B.ReceiveExact(Name, Source.Get()));
	TSharedPtr<FSpoutSenderEntry> S = AS::SenderEntry(Name);
	TSharedPtr<FSpoutReceiverEntry> RxE = AS::ReceiverEntry(Name);
	const int64 PublishedBefore = AS::Stats(Name).Published();
	const int64 RxMissesBefore = RxE ? int64(RxE->FrameSync.GetFailedAcquireCount()) : 0;

	// The asynchronous sender's native copy takes 300 ms; it holds the sender's access until the copy is proven.
	SpoutAsyncSendTestHooks::DelayDrainMs = 300;
	AS::SendNoFlush(Name, Late.Get());
	const double Held = AS::WaitUntil([&] { return S && S->FrameSync.IsAccessHeld(); }, 2.0);
	TestTrue(TEXT("the sender's worker holds access for its long copy"), Held > 0.0);
	// Receive calls during the drain, without a flush (a flush's end would wait for the drain). The receiver's worker
	// attempts access only once a newer frame is announced, which happens after the long copy is proven, so it is
	// expected to wait without failed attempts (reported below).
	int32 SenderHeldSamples = 0;
	bool bOverlap = false;
	for (int32 I = 0; I < 5; ++I)
	{
		B.CallNoFlush(Name);
		const int32 Samples = AS::SampleHolds(Name, 0.02, true);
		bOverlap |= Samples < 0;
		SenderHeldSamples += Samples > 0 ? Samples : 0;
	}
	TestFalse(TEXT("the two workers never held the access mutex at the same time"), bOverlap);
	TestTrue(FString::Printf(TEXT("the samples saw the sender's worker holding access during the receive calls (%d samples)"), SenderHeldSamples), SenderHeldSamples > 0);
	TestTrue(TEXT("the long copy is published once proven"), AS::WaitUntil([&] { return AS::Stats(Name).Published() == PublishedBefore + 1; }, 3.0) > 0.0);
	TestTrue(TEXT("and Async Receive then delivers exactly that image"), B.ReceiveExact(Name, Late.Get()));
	if (RxE)
	{
		AddInfo(FString::Printf(TEXT("the receiver's failed acquisitions during the sender's long copy: %lld"), int64(RxE->FrameSync.GetFailedAcquireCount()) - RxMissesBefore));
	}
	TestEqual(TEXT("no rule violation in the receiver's slot bookkeeping"), B.Stats(Name).RuleViolations, int64(0));
	AS::CheckIdentity(*this, Name, TEXT("after Async Receive received the asynchronous send"));
	TestTrue(TEXT("still through Async Receive"), B.IsAsync(Name));
	S.Reset();   // the test holds no entry when the streams close
	RxE.Reset();
	B.Close(Name);
	AS::CloseSender(Name);
	TestEqual(TEXT("no stream object is left"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("nothing holds the access mutex"), AS::AccessFree(Name));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendBetaLateCopy, "SpoutPlugin.AsyncSend.ALateBetaCopyKeepsAccessWhileTheAsynchronousSenderWaitsAndBothCloseCleanly", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendBetaLateCopy::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	ON_SCOPE_EXIT { SpoutAsyncReceiveTestHooks::DelayCompletionMs = 0; };
	FSpoutNativeDevice::Get().ReenableForTest();
	// The asynchronous sender's access warning, while the receiver's worker holds the texture (at least once).
	AddExpectedMessage(TEXT("sender '.*': shared-texture access was unavailable because a receiver still held it.*\\(asynchronous send\\)"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	const FName Name = AS::UniqueName(TEXT("BetaLate"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Second(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Third(AS::MakeSource(64, 32));
	TStrongObjectPtr<UTextureRenderTarget2D> Fourth(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	AS::Upload(Second.Get(), 2);
	AS::Upload(Third.Get(), 3);
	AS::Upload(Fourth.Get(), 4);
	AS::Send(Name, Source.Get());
	AS::FBetaReceiver B;
	if (!TestTrue(TEXT("the first image arrives through Async Receive"), B.ReceiveExact(Name, Source.Get()) && B.IsAsync(Name))) { B.Close(Name); AS::CloseSender(Name); return false; }
	TSharedPtr<FSpoutSenderEntry> S = AS::SenderEntry(Name);
	TSharedPtr<FSpoutReceiverEntry> RxE = AS::ReceiverEntry(Name);
	const int64 Baseline = S ? int64(S->FrameSync.GetFailedAcquireCount()) - AS::Stats(Name).FailedAttempts : -1;

	// 1. The receiver's next copy is not finished before 400 ms; it keeps the sender's access until the copy is proven.
	SpoutAsyncReceiveTestHooks::DelayCompletionMs = 400;
	AS::Send(Name, Second.Get());
	B.Call(Name);
	const double RxHeld = AS::WaitUntil([&] { return RxE && RxE->FrameSync.IsAccessHeld(); }, 2.0);
	TestTrue(TEXT("the receiver's worker holds the sender's access for its late copy"), RxHeld > 0.0);
	const FSpoutAsyncSendStats Before = AS::Stats(Name);
	AS::SendNoFlush(Name, Third.Get());
	TestTrue(TEXT("the sender's frame waits, then is abandoned at its deadline while the receiver keeps access"),
		AS::WaitUntil([&] { return AS::Stats(Name).AccessAbandoned() == Before.AccessAbandoned() + 1; }, 1.0) > 0.0);
	TestTrue(TEXT("its attempts failed, each one a failed acquisition"), AS::Stats(Name).FailedAttempts > Before.FailedAttempts);
	const int32 RxHeldSamples = AS::SampleHolds(Name, 0.1, false);
	TestTrue(FString::Printf(TEXT("the two workers never held the access mutex at the same time, sampled while the receiver held it (%d samples)"), RxHeldSamples), RxHeldSamples > 0);
	TestTrue(TEXT("the receiver gives access back only once its copy is proven"), AS::WaitUntil([&] { return RxE && !RxE->FrameSync.IsAccessHeld(); }, 5.0) > 0.0);
	AS::Send(Name, Fourth.Get());
	TestTrue(TEXT("afterwards the sender publishes and the receiver delivers that image exactly"), B.ReceiveExact(Name, Fourth.Get()));

	// 2. Both close while work is outstanding. The receiver starts another late copy and holds access; the sender gets a
	//    frame owed and closes first (the close, not the deadline, resolves it: one attempt, abandoned at the stop); then
	//    the receiver closes with its copy in progress and waits for it.
	SpoutAsyncSendTestHooks::AccessDeadlineMs = 10000;
	SpoutAsyncReceiveTestHooks::DelayCompletionMs = 400;
	AS::Send(Name, Source.Get());
	B.Call(Name);
	TestTrue(TEXT("the receiver's worker holds access for another late copy"), AS::WaitUntil([&] { return RxE && RxE->FrameSync.IsAccessHeld(); }, 2.0) > 0.0);
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Kept = AS::Stream(Name);
	const FSpoutAsyncSendStats BeforeClose = Kept ? Kept->GetStats() : FSpoutAsyncSendStats();
	AS::SendNoFlush(Name, Second.Get());
	TestTrue(TEXT("the sender owes a frame while the receiver holds access"), Kept && Kept->GetStats().InFlight == 1);
	S.Reset();   // the test holds no entry when the streams close
	const double SenderCloseAt = FPlatformTime::Seconds();
	USpoutBPFunctionLibrary::CloseSender(Name);
	const double SenderClosed = FPlatformTime::Seconds() - SenderCloseAt;
	TestTrue(FString::Printf(TEXT("the sender's close resolved its owed frame with one attempt and returned (%.0f ms)"), SenderClosed * 1000.0), SenderClosed < 0.5);
	if (Kept)
	{
		const FSpoutAsyncSendStats End = Kept->GetStats();
		TestTrue(TEXT("the sender's stream stopped"), Kept->IsStopped());
		TestEqual(TEXT("the owed frame was abandoned at the stop"), End.StopOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)] - BeforeClose.StopOutcomes[static_cast<int32>(AS::EOutcome::AccessAbandoned)], int64(1));
		TestEqual(TEXT("the sender's stream owes nothing after the close"), End.InFlight, int64(0));
		TestEqual(TEXT("its account holds"), End.Accepted, End.Published() + End.Superseded() + End.AccessAbandoned() + End.Failed());
		TestEqual(TEXT("no rule of its bookkeeping was broken"), End.RuleViolations, int64(0));
	}
	TestTrue(TEXT("the receiver still holds access for its copy after the sender closed"), RxE && RxE->FrameSync.IsAccessHeld());
	RxE.Reset();
	const double CloseAt = FPlatformTime::Seconds();
	B.Close(Name);
	const double ReceiverClosed = FPlatformTime::Seconds() - CloseAt;
	TestTrue(FString::Printf(TEXT("closing the receiver waited for its copy to be proven, bounded (%.0f ms)"), ReceiverClosed * 1000.0), ReceiverClosed < 5.0);
	FlushRenderingCommands();
	Kept.Reset();
	static_cast<void>(Baseline);
	TestEqual(TEXT("no stream object is left"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("nothing holds the access mutex"), AS::AccessFree(Name));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendFlushTogether, "SpoutPlugin.AsyncSend.AFlushResolvesEverySendersFramesTogether", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendFlushTogether::RunTest(const FString&)
{
	// Three senders, each with a frame owed, the first held in its drain: one flush resolves them all, and each frame is
	// published. The flush starts every sender's attempt before it waits for any of them.
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	AS::FHooksReset Reset;
	constexpr int32 Count = 3;
	FName Names[Count];
	TStrongObjectPtr<UTextureRenderTarget2D> Sources[Count];
	for (int32 I = 0; I < Count; ++I)
	{
		Names[I] = AS::UniqueName(*FString::Printf(TEXT("Together%d"), I));
		Sources[I].Reset(AS::MakeSource(64, 32));
		AS::Upload(Sources[I].Get(), 1);
		TestTrue(TEXT("the first send is accepted"), AS::Send(Names[I], Sources[I].Get()));
	}
	// Upload flushes, so every source is updated first; the three sends then queue their frames without a flush.
	for (int32 I = 0; I < Count; ++I)
	{
		AS::Upload(Sources[I].Get(), 2);
	}
	SpoutAsyncSendTestHooks::DelayDrainMs = 200;
	for (int32 I = 0; I < Count; ++I)
	{
		AS::SendNoFlush(Names[I], Sources[I].Get());
	}
	FlushRenderingCommands();
	for (int32 I = 0; I < Count; ++I)
	{
		const FSpoutAsyncSendStats S = AS::Stats(Names[I]);
		TestEqual(*FString::Printf(TEXT("sender %d: nothing owed after one flush"), I), S.InFlight, int64(0));
		TestEqual(*FString::Printf(TEXT("sender %d: both frames published"), I), S.Published(), int64(2));
	}
	for (int32 I = 0; I < Count; ++I)
	{
		AS::CloseSender(Names[I]);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTickTogether, "SpoutPlugin.AsyncSend.TheSendsOfAWorldsTickAreDispatchedTogetherAfterIt", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTickTogether::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	constexpr int32 Count = 3;
	FName Names[Count];
	TStrongObjectPtr<UTextureRenderTarget2D> Sources[Count];
	for (int32 I = 0; I < Count; ++I)
	{
		Names[I] = AS::UniqueName(*FString::Printf(TEXT("Tick%d"), I));
		Sources[I].Reset(AS::MakeSource(64, 32));
		AS::Upload(Sources[I].Get(), 1 + I);
		AS::Send(Names[I], Sources[I].Get());
		AS::Upload(Sources[I].Get(), 10 + I);
	}
	const int32 Dispatches = SpoutAsyncSendTestHooks::FillDispatches;
	const int32 Fills = SpoutAsyncSendTestHooks::FillsDispatched;
	AS::FTickedWorld World;
	World.Tick([&]
	{
		for (int32 I = 0; I < Count; ++I)
		{
			TestTrue(TEXT("a send during the tick is accepted"), AS::SendNoFlush(Names[I], Sources[I].Get()));
			TestEqual(TEXT("and its frame is owed"), AS::Stats(Names[I]).InFlight, int64(1));
		}
		TestEqual(TEXT("nothing is dispatched while the world ticks"), SpoutAsyncSendTestHooks::FillDispatches.load(), Dispatches);
	});
	// No flush: the tick's end alone must send the frames on their way.
	for (int32 I = 0; I < Count; ++I)
	{
		TestTrue(TEXT("the frame is published without a flush"), AS::WaitUntil([&] { return AS::Stats(Names[I]).Published() == 2; }, 0.5) > 0.0);
	}
	TestEqual(TEXT("one dispatch"), SpoutAsyncSendTestHooks::FillDispatches.load(), Dispatches + 1);
	TestEqual(TEXT("carried every fill"), SpoutAsyncSendTestHooks::FillsDispatched.load(), Fills + Count);
	for (int32 I = 0; I < Count; ++I)
	{
		AS::CheckIdentity(*this, Names[I], TEXT("after the tick"));
		AS::FReceiver R;
		TestTrue(TEXT("each name carries its own image, exactly"), R.ReceiveExact(Names[I], Sources[I].Get()));
		R.Close(Names[I]);
		AS::CloseSender(Names[I]);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTickImmediate, "SpoutPlugin.AsyncSend.ASingleSenderOrASendOutsideATickIsDispatchedAtOnce", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTickImmediate::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	if (!TestEqual(TEXT("no other sender is alive"), FSpoutAsyncSendStream::GetLiveStreams(), 0)) return false;
	const FName First = AS::UniqueName(TEXT("Single")), Second = AS::UniqueName(TEXT("Outside"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	int32 Dispatches = SpoutAsyncSendTestHooks::FillDispatches;
	AS::FTickedWorld World;
	World.Tick([&]
	{
		AS::SendNoFlush(First, Source.Get());
		TestEqual(TEXT("a single sender's fill is dispatched during the tick"), SpoutAsyncSendTestHooks::FillDispatches.load(), Dispatches + 1);
	});
	AS::Send(Second, Source.Get());
	Dispatches = SpoutAsyncSendTestHooks::FillDispatches;
	AS::SendNoFlush(First, Source.Get());
	AS::SendNoFlush(Second, Source.Get());
	TestEqual(TEXT("sends outside a tick are dispatched one by one"), SpoutAsyncSendTestHooks::FillDispatches.load(), Dispatches + 2);
	AS::CloseSender(First);
	AS::CloseSender(Second);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTickFlush, "SpoutPlugin.AsyncSend.AFlushDuringAWorldsTickResolvesTheFramesSentInIt", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTickFlush::RunTest(const FString&)
{
	// The flush waits for every owed frame: a fill still collected would keep it waiting until the fill's timeout.
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName Names[2] = { AS::UniqueName(TEXT("TickFlushA")), AS::UniqueName(TEXT("TickFlushB")) };
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 1);
	for (const FName& Name : Names) AS::Send(Name, Source.Get());
	AS::FTickedWorld World;
	World.Tick([&]
	{
		for (int32 Round = 1; Round <= 2; ++Round)
		{
			for (const FName& Name : Names) AS::SendNoFlush(Name, Source.Get());
			const double Start = FPlatformTime::Seconds();
			FlushRenderingCommands();
			const double Took = FPlatformTime::Seconds() - Start;
			TestTrue(FString::Printf(TEXT("the flush did not wait for a fill's timeout (%.1f ms)"), Took * 1000.0), Took < 0.5);
			for (const FName& Name : Names)
			{
				const FSpoutAsyncSendStats S = AS::Stats(Name);
				TestEqual(TEXT("nothing is owed after it"), S.InFlight, int64(0));
				TestEqual(TEXT("and every frame was published"), S.Published(), int64(1 + Round));
			}
		}
	});
	for (const FName& Name : Names)
	{
		AS::CheckIdentity(*this, Name, TEXT("after the tick"));
		AS::CloseSender(Name);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTickClose, "SpoutPlugin.AsyncSend.ACloseOrAResizeDuringAWorldsTickLosesNoFill", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTickClose::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const int32 LiveBefore = FSpoutAsyncSendStream::GetLiveStreams();
	const FName Closed = AS::UniqueName(TEXT("TickClosed")), Resized = AS::UniqueName(TEXT("TickResized"));
	TStrongObjectPtr<UTextureRenderTarget2D> Small(AS::MakeSource(64, 32)), Large(AS::MakeSource(96, 48));
	AS::Upload(Small.Get(), 1);
	AS::Upload(Large.Get(), 2);
	AS::Send(Closed, Small.Get());
	AS::Send(Resized, Small.Get());
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Kept = AS::Stream(Closed);
	const FSpoutGpuRetirement::FStats Before = FSpoutGpuRetirement::Get().GetStats();
	AS::FTickedWorld World;
	World.Tick([&]
	{
		AS::SendNoFlush(Closed, Small.Get());
		AS::SendNoFlush(Resized, Small.Get());
		AS::SendNoFlush(Resized, Large.Get());
		const double Start = FPlatformTime::Seconds();
		USpoutBPFunctionLibrary::CloseSender(Closed);
		const double Took = FPlatformTime::Seconds() - Start;
		TestTrue(FString::Printf(TEXT("the close did not wait for a fill's timeout (%.1f ms)"), Took * 1000.0), Took < 0.5);
	});
	FlushRenderingCommands();
	if (TestTrue(TEXT("the closed sender had a stream"), Kept.IsValid()))
	{
		const FSpoutAsyncSendStats S = Kept->GetStats();
		TestTrue(TEXT("the close stopped it once its fill was dispatched"), Kept->IsStopped());
		TestEqual(TEXT("the frame sent before the close was accepted"), S.Accepted, int64(2));
		TestEqual(TEXT("nothing is owed"), S.InFlight, int64(0));
		TestEqual(TEXT("and no fill failed"), AS::Outcome(S, AS::EOutcome::FailedFill), int64(0));
	}
	Kept.Reset();
	const FSpoutAsyncSendStats S = AS::Stats(Resized);
	TestEqual(TEXT("the resized sender's frames were accepted"), S.Accepted, int64(3));
	TestEqual(TEXT("none failed"), S.Failed(), int64(0));
	AS::CheckIdentity(*this, Resized, TEXT("after the tick"));
	AS::FReceiver R;
	TestTrue(TEXT("the new size's image arrives exactly"), R.ReceiveExact(Resized, Large.Get()));
	R.Close(Resized);
	AS::CloseSender(Resized);
	TestEqual(TEXT("no stream object is left"), FSpoutAsyncSendStream::GetLiveStreams(), LiveBefore);
	TestTrue(TEXT("every slot set was retired and released"), AS::WaitForReleases(Before.Released, 3, 5.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTickReopen, "SpoutPlugin.AsyncSend.ANameClosedAndSentAgainWithinATickPublishes", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTickReopen::RunTest(const FString&)
{
	// The closed sender must give its name back before the new one registers it, or Spout refuses the new one.
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName Other = AS::UniqueName(TEXT("ReopenOther")), Name = AS::UniqueName(TEXT("Reopen"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 3);
	AS::Send(Other, Source.Get());
	AS::Send(Name, Source.Get());
	AS::FTickedWorld World;
	for (int32 Round = 0; Round < 10; ++Round)
	{
		World.Tick([&]
		{
			AS::SendNoFlush(Other, Source.Get());
			AS::SendNoFlush(Name, Source.Get());
			USpoutBPFunctionLibrary::CloseSender(Name);
			AS::SendNoFlush(Name, Source.Get());
		});
		TestTrue(TEXT("the reopened name's only frame is published"), AS::WaitUntil([&] { return AS::Stats(Name).Published() == 1; }, 0.5) > 0.0);
		TestEqual(TEXT("its registration was not refused"), AS::Stats(Name).Failed(), int64(0));
	}
	AS::FReceiver R;
	TestTrue(TEXT("and its image arrives exactly"), R.ReceiveExact(Name, Source.Get()));
	R.Close(Name);
	AS::CloseSender(Name);
	AS::CloseSender(Other);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTickLong, "SpoutPlugin.AsyncSend.ATickLongerThanTheFillsBoundLosesNoFrame", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTickLong::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName Names[2] = { AS::UniqueName(TEXT("LongA")), AS::UniqueName(TEXT("LongB")) };
	TStrongObjectPtr<UTextureRenderTarget2D> Source(AS::MakeSource(64, 32));
	AS::Upload(Source.Get(), 4);
	for (const FName& Name : Names) AS::Send(Name, Source.Get());
	AS::FTickedWorld World;
	World.Tick([&]
	{
		for (const FName& Name : Names) AS::SendNoFlush(Name, Source.Get());
		FPlatformProcess::Sleep(FSpoutAsyncSendStream::FilledTimeoutMs / 1000.0f + 0.25f);
	});
	for (const FName& Name : Names)
	{
		TestTrue(TEXT("the frame is published after the tick"), AS::WaitUntil([&] { return AS::Stats(Name).Published() == 2; }, 0.5) > 0.0);
		TestEqual(TEXT("and none failed"), AS::Stats(Name).Failed(), int64(0));
		AS::CloseSender(Name);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutAsyncSendTickRepeat, "SpoutPlugin.AsyncSend.ANameSentSeveralTimesInATickPublishesTheLastFrame", SPOUT_ASYNC_SEND_FLAGS)
bool FSpoutAsyncSendTickRepeat::RunTest(const FString&)
{
	namespace AS = SpoutAsyncSendTests;
	if (!AS::RequireSharedSlot(*this)) return false;
	const FName Other = AS::UniqueName(TEXT("RepeatOther")), Name = AS::UniqueName(TEXT("Repeat"));
	TStrongObjectPtr<UTextureRenderTarget2D> Sources[4];
	for (int32 I = 0; I < 4; ++I)
	{
		Sources[I].Reset(AS::MakeSource(64, 32));
		AS::Upload(Sources[I].Get(), 20 + I);
	}
	AS::Send(Other, Sources[0].Get());
	AS::Send(Name, Sources[0].Get());
	AS::FTickedWorld World;
	World.Tick([&]
	{
		for (int32 I = 1; I < 4; ++I)
		{
			AS::SendNoFlush(Name, Sources[I].Get());
			// Time for a frame that is on its way to be published, as between separate sends.
			FPlatformProcess::Sleep(0.05f);
		}
	});
	TestTrue(TEXT("every frame is published"), AS::WaitUntil([&] { return AS::Stats(Name).Published() == 4; }, 0.5) > 0.0);
	TestEqual(TEXT("no send found both slots taken"), AS::Refused(AS::Stats(Name), AS::ENotAccepted::NoSlot), int64(0));
	AS::FReceiver R;
	TestTrue(TEXT("the last image arrives exactly"), R.ReceiveExact(Name, Sources[3].Get()));
	R.Close(Name);
	AS::CloseSender(Name);
	AS::CloseSender(Other);
	return true;
}

#endif // SPOUT_WITH_TESTS && PLATFORM_WINDOWS
