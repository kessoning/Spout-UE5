// Copyright (c) 2023 RockmanZuyi
// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Implements the Spout sender flow: UE D3D12 textures reach shared DX11 textures through a shared slot
 * copied on a native D3D11 device, coordinating with the sender registry and D3D context.
 */
#include "SpoutSender.h"
#include "SpoutLockRank.h"
#include "SpoutNativeDevice.h"
#include "SpoutSenderExtras.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "SpoutAsyncSend.h"
#include "SpoutD3DContext.h"
#include "SpoutD3DUtils.h"
#include "SpoutFormatPolicy.h"
#include "SpoutFrameSync.h"
#include "SpoutLogThrottle.h"
#include "SpoutRHIState.h"
#include "SpoutStreamRegistry.h"
#include "SpoutModule.h"
#include "SpoutSendConversion.h"
#include "SpoutSendConvert.h"
#include "SpoutSession.h"
#include "SpoutSubsystem.h"
#include "SpoutValidation.h"
#include "SpoutLimits.h"
#include "SpoutInstrument.h"
#include "SpoutMediaBridge.h"
#include "Misc/ScopeExit.h"

#include <atomic>

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "RHI.h"
#include "RHICommandList.h"
#include "RHIResources.h"
#include "RenderResource.h"
#include "RenderingThread.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Widgets/SWindow.h"
#include "Widgets/SViewport.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/Texture.h"
#include "TextureResource.h"
#include "Engine/TextureRenderTarget.h"

// UE 5.8 changed FSlateRenderer::OnBackBufferReadyToPresent()'s second delegate parameter from
// const FTextureRHIRef& to ISlateViewportProvider& (the back buffer is fetched from the provider).
// Guard on engine version so UE 5.3-5.7 keep the original signature. EngineVersionComparison.h
// also pulls in ENGINE_*_VERSION (via Version.h), so no separate Version.h include is needed.
#include "Misc/EngineVersionComparison.h"
#define SPOUT_BACKBUFFER_USES_VIEWPORT_PROVIDER (!UE_VERSION_OLDER_THAN(5, 8, 0))

// UE 5.3 declares FOnBackBufferReadyToPresent with the plain DECLARE_MULTICAST_DELEGATE_TwoParams,
// whose invocation list has NO synchronisation (FDefaultDelegateUserPolicy ->
// FNotThreadSafe[NotChecked]DelegateMode: the delegate's access scopes are empty). UE 5.4 switched
// it to DECLARE_TS_MULTICAST_DELEGATE_TwoParams, whose FThreadSafeDelegateMode takes a real
// critical section around Add, Remove and Broadcast alike. Since the delegate is broadcast on the
// rendering thread, mutating the list from the game thread is a data race on 5.3 and only on 5.3,
// so 5.3 alone performs the mutation on the rendering thread.
#define SPOUT_BACKBUFFER_DELEGATE_IS_THREAD_SAFE (!UE_VERSION_OLDER_THAN(5, 4, 0))

#if SPOUT_BACKBUFFER_USES_VIEWPORT_PROVIDER
#include "Slate/SlateViewportProvider.h"
#endif

using Microsoft::WRL::ComPtr;

bool SpoutAsyncSendRefusesSynchronousSend(FSpoutSenderEntry& Entry)
{
	if (Entry.Render().AsyncSendMode != 1)
	{
		return false;
	}
	++Entry.RefusedSynchronousSends;
	if (Entry.RefusedSendLogThrottle.ShouldLog())
	{
		UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout sender '%s': a viewport send to a name whose render-target sender uses the asynchronous send was refused; ")
			TEXT("one name is published by one source."), *Entry.Name.ToString());
	}
	return true;
}

namespace
{
	/**
	 * Rate limiter for the unsupported-source-format diagnostic.
	 *
	 * Scoped to the send path rather than to one sender entry: the format comes from the shared
	 * source resource, so every name publishing that source hits the same condition in the same
	 * frame and one line per interval describes all of them.
	 */
	FSpoutLogThrottle GSenderFormatLogThrottle(5.0);

	struct FSpoutSendSource
	{
		// Game-thread resource pointer; its RHI texture is resolved by the queued render command.
		FTextureRenderTargetResource* Resource = nullptr;
		// Used to restore access state after copy.
		bool bIsViewport = false;
	};

	bool BuildSendSource(ESpoutSendTextureFrom SendTextureFrom, UTextureRenderTarget2D* TextureRenderTarget2D, FSpoutSendSource& OutSource)
	{
		if (SendTextureFrom == ESpoutSendTextureFrom::TextureRenderTarget2D)
		{
			if (!TextureRenderTarget2D)
			{
				return false;
			}

			// Reject an unusable render target on the game thread, before a render command is
			// queued. The render thread validates the resolved RHI resource again as the
			// authoritative check, but failing here keeps an obviously invalid request from
			// costing a queued command and a GPU flush every frame.
			const SpoutValidation::EResult ExtentResult = SpoutValidation::ValidateDimensions(
				TextureRenderTarget2D->SizeX,
				TextureRenderTarget2D->SizeY);
			if (ExtentResult != SpoutValidation::EResult::Ok)
			{
				static FSpoutLogThrottle ExtentLogThrottle(5.0);
				if (ExtentLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning,
						TEXT("SpoutSender: render target '%s' has invalid dimensions %dx%d (%s)."),
						*TextureRenderTarget2D->GetName(),
						TextureRenderTarget2D->SizeX,
						TextureRenderTarget2D->SizeY,
						SpoutValidation::ToString(ExtentResult));
				}
				return false;
			}

			const EPixelFormat RenderTargetFormat = TextureRenderTarget2D->GetFormat();
			int64 FrameBytes = 0;
			if (!SpoutLimits::FrameBytes(TextureRenderTarget2D->SizeX, TextureRenderTarget2D->SizeY, RenderTargetFormat, FrameBytes)) return false;
			if (SpoutValidation::ValidatePixelFormat(RenderTargetFormat) != SpoutValidation::EResult::Ok)
			{
				static FSpoutLogThrottle FormatLogThrottle(5.0);
				if (FormatLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning,
						TEXT("SpoutSender: render target '%s' has pixel format %s, which this plugin cannot share. ")
						TEXT("Supported formats are B8G8R8A8, R8G8B8A8, A2B10G10R10 and FloatRGBA."),
						*TextureRenderTarget2D->GetName(),
						GetPixelFormatString(RenderTargetFormat));
				}
				return false;
			}

			FTextureRenderTargetResource* RTResource = TextureRenderTarget2D->GameThread_GetRenderTargetResource();
			if (!RTResource)
			{
				return false;
			}

			// Only take the game-thread resource pointer here. UE queues resource deletion
			// on the render thread after this request, or fences it during GC. The queued
			// command below precedes either release and resolves the RHI after InitRHI.
			OutSource.Resource = RTResource;

			OutSource.bIsViewport = false;
			return true;
		}

		return false;
	}

	bool EnsureSharedSenderTexture(FSpoutSenderEntry& Sender, uint32 Width, uint32 Height, DXGI_FORMAT Format, FSpoutD3DContext& Context);

	/** Game thread: the frame-rate cap of each name that has one (FSpoutSendOptions::MaxFrameRate). */
	TMap<FName, FSpoutFramePacer>& FramePacers()
	{
		static TMap<FName, FSpoutFramePacer> Pacers;
		return Pacers;
	}

	/**
	 * Game thread: whether each Game Viewport (Whole Window) name was last sent with options that convert. Its plain
	 * frames are the back buffer itself, sent on the viewport path, and its converted frames a plugin texture, sent on
	 * the render-target path; one name stays on one path, so a change between the two closes the name first.
	 */
	TMap<FName, bool>& WholeWindowConversion()
	{
		static TMap<FName, bool> Conversion;
		return Conversion;
	}

	FSpoutLogThrottle GConvertLogThrottle(5.0);

	/** Game thread: the names whose last send had output options that convert. */
	TSet<FName>& ConvertingNames()
	{
		static TSet<FName> Names;
		return Names;
	}

	/**
	 * Game thread, at each send: a name whose options stop converting gives back its conversion texture and the budget it
	 * reserved, behind the frames already queued, instead of keeping them until it closes.
	 */
	void NoteConversion(FName SpoutName, bool bConverts)
	{
		if (bConverts)
		{
			ConvertingNames().Add(SpoutName);
			return;
		}
		if (ConvertingNames().Remove(SpoutName) > 0)
		{
			ENQUEUE_RENDER_COMMAND(SpoutReleaseSendConvert)([SpoutName](FRHICommandListImmediate&)
			{
				if (const TSharedPtr<FSpoutSenderEntry> Entry = FSpoutStreamRegistry::Get().FindSender(SpoutName))
				{
					Entry->Render().SendConvertTexture.SafeRelease();
					Entry->Render().SendConvertReservation.Reset();
					Entry->Render().SendConvertLogged.Reset();
				}
			});
		}
	}

	/**
	 * Render thread: a send's output options applied to Source for one name (SpoutSendConversion.h). Returns what to
	 * publish: Source itself when the options change nothing for this source, the name's conversion texture once the pass
	 * is recorded, or null when nothing can be published this frame (the reason is logged, throttled). Source is in
	 * SourceBefore when called and in SRVMask afterwards if the pass ran.
	 */
	FTextureRHIRef ConvertForSend(const FSpoutStreamToken& Token, const FTextureRHIRef& Source, ERHIAccess SourceBefore,
		const FSpoutSendOptions& Options, SpoutSendConversion::ESource SourceKind, FRHICommandListImmediate& RHICmdList)
	{
		check(IsInRenderingThread());
		if (!Source.IsValid())
		{
			return nullptr;
		}
		const FRHITextureDesc& SourceDesc = Source->GetDesc();
		const SpoutSendConversion::FPlan Plan = SpoutSendConversion::Resolve(Options, SourceKind, SourceDesc.Format,
			EnumHasAnyFlags(SourceDesc.Flags, ETextureCreateFlags::SRGB), SourceDesc.Extent);
		if (!Plan.bConvert)
		{
			return Source;
		}
		TSharedPtr<FSpoutSenderEntry> Entry;
		if (!FSpoutSession::Get().ExecuteIfCurrent(Token, [&]() { Entry = FSpoutStreamRegistry::Get().FindOrAddSender(Token.Name); }) || !Entry)
		{
			return nullptr;
		}
		const SpoutValidation::EResult SizeResult = SpoutValidation::ValidateDimensions(Plan.OutputSize.X, Plan.OutputSize.Y);
		if (SizeResult != SpoutValidation::EResult::Ok)
		{
			if (GConvertLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout sender '%s': the output size %dx%d is not allowed (%s); nothing was published. Check Output Size in its options."),
					*Token.Name.ToString(), Plan.OutputSize.X, Plan.OutputSize.Y, SpoutValidation::ToString(SizeResult));
			}
			return nullptr;
		}
		FTextureRHIRef& Output = Entry->Render().SendConvertTexture;
		if (!Output.IsValid() || Output->GetDesc().Extent != Plan.OutputSize || Output->GetDesc().Format != Plan.OutputFormat)
		{
			// Released with its last use already recorded: the RHI keeps a texture alive until the GPU is done with it.
			Output.SafeRelease();
			Entry->Render().SendConvertReservation.Reset();
			int64 Bytes = 0;
			if (!SpoutLimits::FrameBytes(Plan.OutputSize.X, Plan.OutputSize.Y, Plan.OutputFormat, Bytes))
			{
				return nullptr;
			}
			TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> Reservation = FSpoutResourceReservation::TryReserve(Bytes);
			if (!Reservation)
			{
				if (GConvertLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout sender '%s': the retained-memory budget (r.Spout.MaxRetainedMiB) has no room for the %dx%d frame its output options need; nothing is published until it has."),
						*Token.Name.ToString(), Plan.OutputSize.X, Plan.OutputSize.Y);
				}
				return nullptr;
			}
			// Render-targetable for the pass, which also makes the RHI track its state for the send's copy bracket.
			const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("SpoutSendConvert"), Plan.OutputSize.X, Plan.OutputSize.Y, Plan.OutputFormat)
				.SetFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::RenderTargetable)
				.SetInitialState(ERHIAccess::SRVMask);
#if UE_VERSION_OLDER_THAN(5, 4, 0)
			Output = RHICreateTexture(Desc); // UE 5.3 has no command-list CreateTexture
#else
			Output = RHICmdList.CreateTexture(Desc);
#endif
			if (!Output.IsValid())
			{
				return nullptr;
			}
			Entry->Render().SendConvertReservation = Reservation;
		}
		const FString Description = SpoutSendConversion::Describe(Plan);
		if (Entry->Render().SendConvertLogged != Description)
		{
			Entry->Render().SendConvertLogged = Description;
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout sender '%s': publishing %s (output options)."), *Token.Name.ToString(), *Description);
		}
		if (!SpoutSendConvert::Convert(RHICmdList, Source, SourceBefore, Output, ERHIAccess::Unknown, ERHIAccess::SRVMask, Plan.Params))
		{
			if (GConvertLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout sender '%s': the output options' pass could not be recorded; this frame was not published."), *Token.Name.ToString());
			}
			return nullptr;
		}
		return Output;
	}

	/** One name of a viewport send whose options convert, with the options it was queued with. */
	struct FSpoutConvertedSend
	{
		FSpoutStreamToken Token;
		FSpoutSendOptions Options;
	};

	/** One resolved publication target: the entry that owns the protocol state, and its texture. */
	struct FSpoutSendDestination
	{
		TSharedPtr<FSpoutSenderEntry> Entry;
		// TRefCountPtr, not ComPtr: ComPtr overloads operator& to return a ComPtrRef, which breaks
		// UE container internals that take the address of an element (a hard compile error on UE 5.3).
		TRefCountPtr<ID3D11Texture2D> SharedTexture;
		/** What the frame carries for this name besides its texture; not captured means read when it is published. */
		FSpoutSendExtras Extras;
	};

	/**
	 * Copies SourceRHI into the shared texture of every named sender.
	 *
	 * All destinations share ONE state transition, ONE RHI submission and ONE fill of the source's
	 * slot, so N senders publishing the same source still cost a single source round trip.
	 * The per-destination part cannot be shared: each name has its own cross-process access mutex,
	 * and the copy into a shared texture has to be submitted before that name's frame is announced.
	 *
	 * Takes tokens rather than names. Between the Blueprint call that queued this command and this
	 * function running, the sender may have been closed or the whole session torn down; a name
	 * carries none of that, a token carries all of it. Tokens are filtered here, before the source
	 * is transitioned, so a fully cancelled batch also costs no GPU work.
	 */
#if SPOUT_WITH_INSTRUMENT
	/**
	 * Measurement builds: one send destination's row. Declared before the destination's access
	 * scope, so it is destroyed after it: the release time is stamped once access has been given
	 * back, on every path out of the loop body.
	 */
	struct FSendRecordScope
	{
		bool bEnabled;
		SpoutInstrument::FRecord Rec;
		TArray<SpoutInstrument::FRecord, TInlineAllocator<4>>& Records;
		FSendRecordScope(bool bInEnabled, TArray<SpoutInstrument::FRecord, TInlineAllocator<4>>& InRecords) : bEnabled(bInEnabled), Records(InRecords) {}
		~FSendRecordScope()
		{
			if (bEnabled)
			{
				Rec.TRelease = SpoutInstrument::Now();
				Records.Add(Rec);
			}
		}
	};
#endif

	/**
	 * The synchronous send on the shared-slot path (SpoutSharedSlot.h): every viewport send, and a render-target send
	 * whose asynchronous sender could not start. Nothing of Unreal's is opened on another device.
	 *
	 * Unreal's queue copies the source into the source's slot and signals the filled fence; the existing submission
	 * call puts that on the GPU; the render thread waits, bounded and holding no access, until it is done. Then, one
	 * name at a time and under that name's access, the native device copies the slot into the name's shared texture
	 * and the render thread waits until that copy has finished (or a device was removed) before the frame is
	 * announced and access released: completion precedes announcement and mutex release. A
	 * timed-out fill publishes nothing this frame; its copy still runs and the next fill is ordered behind it on the
	 * same queue.
	 *
	 * SlotHolder and RefusedFor belong to the source: the viewport sender's own, or the first destination's entry for
	 * a render target (a render-target send always has exactly one name).
	 */
	void SendThroughSharedSlot(
		TConstArrayView<FSpoutSendDestination> Destinations,
		const FTextureRHIRef& SourceRHI,
		bool bIsViewport,
		FRHICommandListImmediate& RHICmdList,
		const SpoutRHIState::FCopyBracket& Bracket,
		DXGI_FORMAT SharedFormat,
		TUniquePtr<FSpoutSlotSend>* SlotHolder,
		FSpoutSlotSend::FIdentity* RefusedFor)
	{
		FSpoutGpuRetirement::Get().Poll();
		FSpoutSenderEntry& First = *Destinations[0].Entry;
		if (!SlotHolder || !RefusedFor)
		{
			SlotHolder = &First.Render().SlotSend;
			RefusedFor = &First.Render().SlotSendRefusedFor;
		}
		FSpoutSlotSend::FIdentity Identity;
		Identity.Width = static_cast<uint32>(SourceRHI->GetDesc().Extent.X);
		Identity.Height = static_cast<uint32>(SourceRHI->GetDesc().Extent.Y);
		Identity.Format = SharedFormat;
		Identity.PixelFormat = SourceRHI->GetFormat();
		if (*SlotHolder && (*SlotHolder)->GetIdentity() != Identity)
		{
			// Retired with its outstanding work, never dropped.
			SlotHolder->Reset();
		}
		if (!*SlotHolder)
		{
			if (*RefusedFor == Identity)
			{
				return;
			}
			const FString What = bIsViewport ? FString(TEXT("viewport sender")) : FString::Printf(TEXT("sender '%s'"), *First.Name.ToString());
			FString Why;
			*SlotHolder = FSpoutSlotSend::Create(What, Identity, Why);
			if (!*SlotHolder)
			{
				*RefusedFor = Identity;
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout %s: the shared-slot send could not start for %ux%u %s (%s). Nothing is published until the source's size or format changes."),
					*What, Identity.Width, Identity.Height, *SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(SharedFormat)), *Why);
				return;
			}
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout %s: publishing through the shared-slot path (%ux%u %s)."),
				*What, Identity.Width, Identity.Height, *SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(SharedFormat)));
		}
		FSpoutSlotSend& Slot = **SlotHolder;
		if (Slot.HasFailed() || !Slot.CanWrite())
		{
			// Stopped for this size and format (logged once when it stopped), or a native copy out of the slot is
			// not proven finished: nothing is queued into the slot.
			return;
		}

		SPOUT_INSTRUMENT(
			const bool bInstrument = SpoutInstrument::IsEnabled();
			uint64 TDrain0 = 0, TDrain1 = 0;
			TArray<SpoutInstrument::FRecord, TInlineAllocator<4>> Records;
			if (bInstrument) SpoutInstrument::Calibrate(FSpoutD3DContext::Get().GetD3D12CommandQueue());
		)
		SpoutSlotRules::EWait Filled = SpoutSlotRules::EWait::TimedOut;
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SendSlotFill);
			const uint64 FillValue = Slot.QueueFill(RHICmdList, SourceRHI, Bracket.EntryBefore, Bracket.CopyAccess, Bracket.ExitAfter);
			SPOUT_INSTRUMENT(if (bInstrument) TDrain0 = SpoutInstrument::Now();)
			SubmitSpoutInteropTransitions(RHICmdList);
			Filled = Slot.WaitFilled(FillValue);
			SPOUT_INSTRUMENT(if (bInstrument) TDrain1 = SpoutInstrument::Now();)
		}
		if (Filled != SpoutSlotRules::EWait::Reached)
		{
			if (Filled == SpoutSlotRules::EWait::TimedOut && First.AccessLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout: the copy into the send slot did not finish within %u ms; this frame was not published. The next frame is."),
					FSpoutSlotSend::FilledTimeoutMs);
			}
			return;
		}

		for (const FSpoutSendDestination& Destination : Destinations)
		{
			SPOUT_INSTRUMENT(
				FSendRecordScope RecScope(bInstrument, Records);
				SpoutInstrument::FRecord& Rec = RecScope.Rec;
				if (bInstrument)
				{
					if (Destination.Entry->InstrumentId < 0) Destination.Entry->InstrumentId = SpoutInstrument::RegisterStream(Destination.Entry->Name, bIsViewport ? TEXT("SV") : TEXT("S"));
					Rec.Kind = TEXT('S');
					Rec.Stream = Destination.Entry->InstrumentId;
					Rec.FrameRT = GFrameCounterRenderThread;
					Rec.TDrain0 = TDrain0; Rec.TDrain1 = TDrain1;
					Rec.TAccess0 = SpoutInstrument::Now();
				}
			)
			ESpoutSlotCopy Result = ESpoutSlotCopy::NotStarted;
			{
				FSpoutTextureAccessScope Access(Destination.Entry->FrameSync, Destination.SharedTexture.GetReference());
				SPOUT_INSTRUMENT(if (bInstrument) { Rec.TAcquire = SpoutInstrument::Now(); Rec.Acquired = Access.IsAcquired() ? 1 : 0; })
				if (!Access.IsAcquired())
				{
					if (Destination.Entry->AccessLogThrottle.ShouldLog())
					{
						UE_LOG(LogSpoutPlugin, Warning,
							TEXT("Spout sender '%s': shared-texture access was unavailable because a receiver still held it after waiting up to %u ms (r.Spout.AccessWaitMs), ")
							TEXT("so this frame was skipped and not published. The next frame is published once the texture is free."),
							*Destination.Entry->Name.ToString(), SpoutLimits::AccessWaitMs());
					}
					continue;
				}
				Result = Slot.DrainInto(Destination.SharedTexture.GetReference());
				SPOUT_INSTRUMENT(if (bInstrument) { Rec.TCopyRec = SpoutInstrument::Now(); Rec.TGpuDone = Rec.TCopyRec; Rec.Hr = static_cast<int32>(Result); })
				if (Result == ESpoutSlotCopy::Completed)
				{
					TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SendPublishFrame);
					// The data goes in before the frame is announced, so a receiver that sees the new frame finds it.
					Destination.Entry->PublishExtras.BeforePublish(Destination.Entry->Name, Destination.Entry->GetUtf8Name(), Destination.Extras);
					Destination.Entry->FrameSync.PublishFrame();
					++Destination.Entry->SlotTransfers;
					SPOUT_INSTRUMENT(if (bInstrument) { Rec.TPublish = SpoutInstrument::Now(); Rec.SenderFrame = Destination.Entry->FrameSync.GetLastObservedSenderFrame(); })
				}
				else if (Result == ESpoutSlotCopy::SignalFailed && Slot.GetOutstanding().GetProof() != SpoutSlotRules::EProof::Proven)
				{
					// The texture may still be written: it is retired, never released, when it is replaced.
					FSpoutScopeLock SenderLock(&Destination.Entry->ResourceMutex);
					Destination.Entry->bSharedTextureWriteUnproven = true;
				}
			}
			// Access has been given back. A keyed texture's release reaches peers when the native context is flushed.
			D3D11_TEXTURE2D_DESC SharedDesc = {};
			Destination.SharedTexture->GetDesc(&SharedDesc);
			if ((SharedDesc.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) != 0)
			{
				Slot.FlushKeyedRelease();
			}
			if (Result == ESpoutSlotCopy::Completed)
			{
				// Signalled only once the texture can be taken, so a receiver woken by it does not wait for access.
				Destination.Entry->PublishExtras.AfterPublish(Destination.Entry->Name, Destination.Entry->GetUtf8Name(), Destination.Extras);
			}
			if (Result != ESpoutSlotCopy::Completed)
			{
				// The slot stopped (failed signal or removal): nothing more can be drained from it this frame.
				break;
			}
		}
		SPOUT_INSTRUMENT(
			if (bInstrument)
			{
				const uint64 TRestore = SpoutInstrument::Now();
				for (SpoutInstrument::FRecord& R : Records) { R.TRestore = TRestore; SpoutInstrument::Push(R); }
			}
		)
	}

	/**
	 * The asynchronous sender's installation (FSpoutAsyncSendStream::FInstaller), on its worker thread. An identity the
	 * entry already publishes needs nothing (the synchronous send's EnsureSharedSenderTexture would only compare); a new
	 * one is installed under ExecuteIfCurrent, exactly as the render thread installs it for the synchronous send, so a
	 * close or a session stop prevents it.
	 */
	bool InstallForAsyncSend(FSpoutSenderEntry& Sender, const FSpoutStreamToken& Token, const FSpoutAsyncSendStream::FIdentity& Identity, TRefCountPtr<ID3D11Texture2D>& OutTexture)
	{
		OutTexture = nullptr;
		{
			FSpoutScopeLock SenderLock(&Sender.ResourceMutex);
			if (Sender.Registration.IsActive() && Sender.SharedTexture && Sender.Width == Identity.Width && Sender.Height == Identity.Height
				&& Sender.SharedFormat == Identity.Format)
			{
				OutTexture = TRefCountPtr<ID3D11Texture2D>(Sender.SharedTexture.Get());
				return true;
			}
		}
		bool bInstalled = false;
		FSpoutSession::Get().ExecuteIfCurrent(Token, [&]()
		{
			if (!EnsureSharedSenderTexture(Sender, Identity.Width, Identity.Height, Identity.Format, FSpoutD3DContext::Get()))
			{
				return;
			}
			FSpoutScopeLock SenderLock(&Sender.ResourceMutex);
			if (Sender.Registration.IsActive() && Sender.SharedTexture)
			{
				OutTexture = TRefCountPtr<ID3D11Texture2D>(Sender.SharedTexture.Get());
				bInstalled = true;
			}
		});
		return bInstalled;
	}

	/**
	 * The asynchronous send (SpoutAsyncSend.h): a render-target send goes to the entry's asynchronous sender. Returns
	 * false when the entry uses the synchronous send (its asynchronous sender could not start), true otherwise: the
	 * send was handed over (accepted or counted as not accepted) or its token is no longer current (nothing queued, as
	 * the synchronous path does).
	 */
	bool SendThroughAsyncStream(const FSpoutStreamToken& Token, const FTextureRHIRef& SourceRHI, FRHICommandListImmediate& RHICmdList, DXGI_FORMAT SharedFormat,
		const SpoutRHIState::FCopyBracket& Bracket, const FSpoutSendOrigin& Origin)
	{
		TSharedPtr<FSpoutSenderEntry> Sender;
		if (!FSpoutSession::Get().ExecuteIfCurrent(Token, [&]() { Sender = FSpoutStreamRegistry::Get().FindOrAddSender(Token.Name); }) || !Sender)
		{
			return true;
		}
		if (Sender->Render().AsyncSendMode < 0)
		{
			Sender->Render().AsyncSendMode = 1;
		}
		if (Sender->Render().AsyncSendMode == 0)
		{
			return false;
		}
		// The render thread is the only writer of AsyncSend while the entry lives (the destructor runs when no command
		// holds the entry), so it reads it without the entry's lock, which the worker holds while it installs.
		TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Stream = Sender->AsyncSend;
		if (!Stream)
		{
			// A sender of this name closed earlier in the tick may still be held by its collected fill, with the name
			// registered. Dispatching the fill stops it, so the new sender finds the name free.
			FSpoutAsyncSendStream::DispatchCollectedFills(RHICmdList);
			FString Why;
			Stream = FSpoutAsyncSendStream::Create(*Sender, &InstallForAsyncSend, Why);
			if (!Stream)
			{
				Sender->Render().AsyncSendMode = 0;
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout sender '%s': the asynchronous send could not start (%s); this sender uses the synchronous send until it is closed."),
					*Sender->Name.ToString(), *Why);
				return false;
			}
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout sender '%s': publishing through the asynchronous send."), *Sender->Name.ToString());
			FSpoutScopeLock SenderLock(&Sender->ResourceMutex);
			Sender->AsyncSend = Stream;
		}
		FSpoutAsyncSendStream::FIdentity Identity;
		Identity.Width = static_cast<uint32>(SourceRHI->GetDesc().Extent.X);
		Identity.Height = static_cast<uint32>(SourceRHI->GetDesc().Extent.Y);
		Identity.Format = SharedFormat;
		Identity.PixelFormat = SourceRHI->GetFormat();
		Stream->Send(Sender, Token, RHICmdList, SourceRHI, Bracket, Identity, Origin);
		// If a close removed the entry meanwhile, this is its last reference: its destructor stops the stream here,
		// which resolves the frame just accepted (its fill is already dispatched) before the worker exits. A collected
		// fill holds the entry until it is dispatched.
		return true;
	}

	/** Render thread. Whether the token's name already publishes through its asynchronous sender. */
	bool UsesAsyncSend(const FSpoutStreamToken& Token)
	{
		bool bAsync = false;
		FSpoutSession::Get().ExecuteIfCurrent(Token, [&]()
		{
			const TSharedPtr<FSpoutSenderEntry> Sender = FSpoutStreamRegistry::Get().FindSender(Token.Name);
			bAsync = Sender && Sender->Render().AsyncSendMode == 1;
		});
		return bAsync;
	}

	void SendTextureOnRenderThread(
		TConstArrayView<FSpoutStreamToken> Tokens,
		const FTextureRHIRef& SourceRHI,
		bool bIsViewport,
		FRHICommandListImmediate& RHICmdList,
		TUniquePtr<FSpoutSlotSend>* SourceSlot,
		FSpoutSlotSend::FIdentity* SourceSlotRefusedFor,
		const FSpoutSendOrigin& Origin = FSpoutSendOrigin(),
		SpoutRHIState::EResourceRole SourceRole = SpoutRHIState::EResourceRole::SenderRenderTarget)
	{
		if (Tokens.Num() == 0 || !SourceRHI.IsValid())
		{
			return;
		}

		// Measurement builds only: r.Spout.Instrument.Bypass bit 1 returns before any Spout work,
		// so the same load can be measured with no Spout work.
		SPOUT_INSTRUMENT(if (SpoutInstrument::BypassMask() & 2) return;)

		// Cancellation check first, before anything with a cost. Everything below this point is
		// skipped entirely for work that was closed or torn down after it was queued: no registry
		// entry is created, no name is registered, no resource is transitioned and no copy is made.
		FSpoutSession& Session = FSpoutSession::Get();
		TArray<FSpoutStreamToken, TInlineAllocator<4>> LiveTokens;
		for (const FSpoutStreamToken& Token : Tokens)
		{
			if (Session.IsCurrent(Token))
			{
				LiveTokens.Add(Token);
			}
		}

		if (LiveTokens.Num() == 0)
		{
			return;
		}

		FSpoutD3DContext& Context = FSpoutD3DContext::Get();
		if (!Context.IsSpoutAvailable())
		{
			return;
		}

		// UE D3D12 textures expose their native resource for interop.
		ID3D12Resource* NativeRes = static_cast<ID3D12Resource*>(SourceRHI->GetNativeResource());
		if (!NativeRes)
		{
			return;
		}

		// Resolve the source description and its format BEFORE any state transition. Reading the
		// D3D12 descriptor needs no particular resource state, and deciding here means an
		// unsupported source returns without having transitioned the resource or paid for an RHI
		// flush — so there is no state to unwind on the reject path.
		D3D12_RESOURCE_DESC Desc = NativeRes->GetDesc();
		if (Desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || Desc.MipLevels != 1
			|| Desc.DepthOrArraySize != 1 || Desc.SampleDesc.Count != 1 || Desc.SampleDesc.Quality != 0)
		{
			if (GSenderFormatLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout sender requires a single-mip, single-sample 2D texture; disable Auto Generate Mips on the source."));
			}
			return;
		}

		const SpoutFormatPolicy::FSenderFormat SourceFormat = SpoutFormatPolicy::ResolveSenderFormat(
			Desc.Format, EnumHasAnyFlags(SourceRHI->GetDesc().Flags, ETextureCreateFlags::SRGB));
		if (!SourceFormat.IsUsable())
		{
			// Refuse rather than substitute. Turning an unknown format into a BGRA8 shared texture
			// advertises a layout the source does not have, and passing an unsupported one
			// straight to CreateSharedDX11Texture is no better; both produce silently dropped or
			// garbled frames. Naming the format here makes the cause visible instead.
			if (GSenderFormatLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning,
					TEXT("Spout sender: source texture format %s is %s and cannot be shared. ")
					TEXT("Nothing was published for %d name(s) (first: '%s'). ")
					TEXT("Supported source formats are RGBA8, BGRA8, RGB10A2 and RGBA16F (including their typeless variants)."),
					*SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Desc.Format)),
					SpoutFormatPolicy::ToString(SourceFormat.Support),
					LiveTokens.Num(),
					*LiveTokens[0].Name.ToString());
			}
			return;
		}

		const DXGI_FORMAT Format = SourceFormat.SharedFormat;

		// Validate the source extent before creating a shared texture from it.
		const SpoutValidation::EResult ExtentResult = SpoutValidation::ValidateDimensions(
			static_cast<int64>(Desc.Width),
			static_cast<int64>(Desc.Height));
		if (ExtentResult != SpoutValidation::EResult::Ok)
		{
			if (GSenderFormatLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning,
					TEXT("Spout sender: source texture extent %llux%llu is invalid (%s); nothing was published for '%s'."),
					static_cast<uint64>(Desc.Width),
					static_cast<uint64>(Desc.Height),
					SpoutValidation::ToString(ExtentResult),
					*LiveTokens[0].Name.ToString());
			}
			return;
		}

		// The asynchronous send: a render-target send of one name goes to the entry's asynchronous sender, which installs
		// the texture and registration on its own worker. The viewport sends synchronously below.
		// The whole state bracket comes from SpoutRHIState, so the access the source is transitioned
		// into for the copy and the access it is left in afterwards cannot disagree.
		//
		// EntryBefore is Unknown for both ordinary source roles because neither resource's previous
		// access is this plugin's to know: the viewport back buffer's access at broadcast time is not
		// contractual across the supported engines, and a caller-supplied render target may last have
		// been an RTV, a UAV or a copy destination. A media capture source is the exception, because
		// the render graph has already put it in the copy state. See SpoutRHIState.h.
		const SpoutRHIState::FCopyBracket Bracket = SpoutRHIState::GetCopyBracket(
			bIsViewport ? SpoutRHIState::EResourceRole::ViewportBackBuffer : SourceRole);

		if (!bIsViewport)
		{
			if (LiveTokens.Num() == 1)
			{
				if (SendThroughAsyncStream(LiveTokens[0], SourceRHI, RHICmdList, Format, Bracket, Origin))
				{
					return;
				}
			}
			else
			{
				// Several Game Viewport Only names publish the same image. A name that already publishes through its
				// asynchronous sender (it was sent alone before) stays with it, so it is never refused for the
				// synchronous send below; the other names share that synchronous send.
				LiveTokens.RemoveAll([&](const FSpoutStreamToken& Token)
				{
					return UsesAsyncSend(Token) && SendThroughAsyncStream(Token, SourceRHI, RHICmdList, Format, Bracket, Origin);
				});
				if (LiveTokens.Num() == 0)
				{
					return;
				}
			}
		}

		// Resolve every destination BEFORE anything with a GPU cost. Shared-texture creation and
		// Spout registration are device-level (free-threaded), and doing them first means a batch
		// with nothing publishable (a sender whose registration is failing, say) costs no state
		// transition and no RHI flush at all.
		TArray<FSpoutSendDestination, TInlineAllocator<4>> Destinations;

		for (const FSpoutStreamToken& Token : LiveTokens)
		{
			// Cancellation must wait for installation, or prevent it entirely. A separate
			// IsCurrent check leaves a close-between-check-and-insert race.
			Session.ExecuteIfCurrent(Token, [&]()
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SendResolveDestination);
				TSharedPtr<FSpoutSenderEntry> Sender = FSpoutStreamRegistry::Get().FindOrAddSender(Token.Name);
				if (!Sender)
				{
					return;
				}

				// The asynchronous send: an entry whose asynchronous sender exists belongs to its worker
				// (shared texture, registration, access, announcement). A synchronous send to the same name (the viewport
				// sender) is refused rather than run beside the worker. Render thread only, like AsyncSendMode.
				if (SpoutAsyncSendRefusesSynchronousSend(*Sender))
				{
					return;
				}

				// Gate on the registration state, not on the texture existing. A live shared texture
				// says nothing about whether Spout accepted the name, and publishing into a texture
				// whose name is unregistered (or whose advertised handle is stale) sends the frames
				// nowhere a receiver can find them.
				if (!EnsureSharedSenderTexture(*Sender, static_cast<uint32>(Desc.Width), static_cast<uint32>(Desc.Height), Format, Context))
				{
					return;
				}

				ComPtr<ID3D11Texture2D> SharedTexture;
				{
					FSpoutScopeLock SenderLock(&Sender->ResourceMutex);
					// Re-check under the lock: the registration and the texture must agree at the
					// moment the destination is captured.
					if (Sender->Registration.IsActive())
					{
						SharedTexture = Sender->SharedTexture;
					}
				}

				if (SharedTexture)
				{
					FSpoutSendDestination Destination;
					Destination.Entry = Sender;
					Destination.SharedTexture = TRefCountPtr<ID3D11Texture2D>(SharedTexture.Get());
					// The origin's extras were captured for a render target's single name; a batch of names reads
					// each name's own when the frame is published.
					if (LiveTokens.Num() == 1)
					{
						Destination.Extras = Origin.Extras;
					}
					Destinations.Add(MoveTemp(Destination));
				}
			});
		}

		if (Destinations.Num() == 0)
		{
			// Nothing to publish. Nothing has been transitioned or flushed, so there is nothing to
			// unwind either.
			return;
		}

		SendThroughSharedSlot(Destinations, SourceRHI, bIsViewport, RHICmdList, Bracket, Format, SourceSlot, SourceSlotRefusedFor);
	}

	/**
	 * A viewport widget's rectangle inside its window's back buffer, in pixels, resolved on the game thread
	 * (Game Viewport Only). Slate's tick-space geometry is in desktop pixels, DPI scale included, and so is the
	 * window's geometry in screen; their difference is the viewport's offset in the window's back buffer. For the
	 * game viewport in Play In Editor this is the PIE viewport inside the level editor; in a standalone or packaged
	 * game it is the whole client area. Returns false for an empty rectangle.
	 */
	bool ComputeViewportRectInWindow(const SWindow& Window, const SWidget& ViewportWidget, FIntRect& OutRect)
	{
		const FGeometry WidgetGeometry = ViewportWidget.GetTickSpaceGeometry();
		const FGeometry WindowGeometry = Window.GetWindowGeometryInScreen();
		const FVector2D WidgetPosition(WidgetGeometry.GetAbsolutePosition());
		const FVector2D WindowPosition(WindowGeometry.GetAbsolutePosition());
		const FVector2D WidgetSize(WidgetGeometry.GetAbsoluteSize());
		const FIntPoint Min(FMath::RoundToInt(WidgetPosition.X - WindowPosition.X), FMath::RoundToInt(WidgetPosition.Y - WindowPosition.Y));
		const FIntPoint Size(FMath::RoundToInt(WidgetSize.X), FMath::RoundToInt(WidgetSize.Y));
		if (Size.X <= 0 || Size.Y <= 0)
		{
			return false;
		}
		OutRect = FIntRect(Min, Min + Size);
		return true;
	}

	/** The game viewport's rectangle (Game Viewport Only). False when there is no game viewport widget (no game running). */
	bool ResolveGameViewportRect(FIntRect& OutRect)
	{
		UGameViewportClient* GameViewportClient = GEngine ? GEngine->GameViewport : nullptr;
		if (!GameViewportClient || !GameViewportClient->Viewport)
		{
			return false;
		}
		const TSharedPtr<SWindow> Window = GameViewportClient->GetWindow();
		const TSharedPtr<SViewport> ViewportWidget = GameViewportClient->GetGameViewportWidget();
		return Window.IsValid() && ViewportWidget.IsValid() && ComputeViewportRectInWindow(*Window, *ViewportWidget, OutRect);
	}

	/**
	 * The level editor's active viewport, for a Spout Sender actor sending in the editor: its window (compared with the
	 * window each back buffer belongs to) and its rectangle in that window's back buffer, worked out as for the game
	 * viewport. False outside the editor, or when there is no level viewport.
	 */
	bool ResolveLevelEditorViewport(const SWindow*& OutWindow, FIntRect& OutRect)
	{
		bool bRealtime = false;
		const TSharedPtr<SWidget> ViewportWidget = FSpoutModule::GetLevelViewport(bRealtime);
		if (!ViewportWidget.IsValid() || !FSlateApplication::IsInitialized())
		{
			return false;
		}
		const TSharedPtr<SWindow> Window = FSlateApplication::Get().FindWidgetWindow(ViewportWidget.ToSharedRef());
		if (!Window.IsValid() || !ComputeViewportRectInWindow(*Window, *ViewportWidget, OutRect))
		{
			return false;
		}
		OutWindow = Window.Get();
		return true;
	}

	class FSpoutViewportSender
	{
	public:
		// ESpoutSendTextureFrom::GameViewport: the whole back buffer of the game viewport's window.
		static FSpoutViewportSender& Get()
		{
			static FSpoutViewportSender Instance(false, ESpoutViewportTarget::Game);
			return Instance;
		}

		// ESpoutSendTextureFrom::GameViewportOnly: the game viewport's rectangle of that back buffer, copied on the
		// GPU into a plugin-owned texture which is then published like a render target. A separate instance, so the
		// two modes keep separate queues, slots and subscriptions.
		static FSpoutViewportSender& GetGameViewportOnly()
		{
			static FSpoutViewportSender Instance(true, ESpoutViewportTarget::Game);
			return Instance;
		}

		// The same two modes for a Spout Sender actor sending in the editor: the level editor's window, or its active
		// viewport's rectangle. Instances of their own, so editor and Play streams never share a queue or a crop.
		static FSpoutViewportSender& GetLevelEditorWindow()
		{
			static FSpoutViewportSender Instance(false, ESpoutViewportTarget::LevelEditor);
			return Instance;
		}

		static FSpoutViewportSender& GetLevelEditorViewport()
		{
			static FSpoutViewportSender Instance(true, ESpoutViewportTarget::LevelEditor);
			return Instance;
		}

		static FSpoutViewportSender& For(ESpoutViewportTarget InTarget, bool bInCropToViewport)
		{
			if (InTarget == ESpoutViewportTarget::LevelEditor)
			{
				return bInCropToViewport ? GetLevelEditorViewport() : GetLevelEditorWindow();
			}
			return bInCropToViewport ? GetGameViewportOnly() : Get();
		}

		static void ForEach(TFunctionRef<void(FSpoutViewportSender&)> Callback)
		{
			Callback(Get());
			Callback(GetGameViewportOnly());
			Callback(GetLevelEditorWindow());
			Callback(GetLevelEditorViewport());
		}

		FSpoutViewportSender(bool bInCropToViewport, ESpoutViewportTarget InTarget)
			: bCropToViewport(bInCropToViewport)
			, Target(InTarget)
		{
		}

		/** Options: the name's output options, or null for none; kept per name until the next send of that name. */
		bool QueueSend(const FSpoutStreamToken& Token, const FSpoutSendOptions* Options)
		{
			if (!Token.IsSet() || Token.Name.IsNone())
			{
				return false;
			}

			// The viewport's rectangle is resolved before anything is subscribed or queued. Game Viewport Only with no
			// game viewport widget is refused outright, so nothing outside Play can be captured from the game; the level
			// editor's producers are refused without a level viewport.
			FIntRect ViewportRect;
			const SWindow* WindowPtr = nullptr;
			if (Target == ESpoutViewportTarget::LevelEditor)
			{
				if (!ResolveLevelEditorViewport(WindowPtr, ViewportRect))
				{
					return false;
				}
			}
			else if (bCropToViewport && !ResolveGameViewportRect(ViewportRect))
			{
				return false;
			}

			if (!RegisterIfNeeded())
			{
				return false;
			}

			// Resolve the viewport's window here, on the game thread. GEngine->GameViewport and its
			// window are game-thread state; the back-buffer delegate runs on the render thread and
			// must not read them.
			if (Target == ESpoutViewportTarget::Game && GEngine && GEngine->GameViewport)
			{
				if (const TSharedPtr<SWindow> Window = GEngine->GameViewport->GetWindow())
				{
					WindowPtr = Window.Get();
				}
			}

			{
				FSpoutScopeLock Lock(&WindowMutex);
				// Stored as a raw pointer used only for identity comparison against the window the
				// delegate passes in. It is never dereferenced, so a destroyed window cannot be touched
				// through it.
				TargetWindow = WindowPtr;
				CropRect = ViewportRect;
				if (Options && SpoutSendConversion::MayConvert(*Options, SpoutSendConversion::ESource::Viewport))
				{
					ConvertOptions.Add(Token.Name, *Options);
				}
				else
				{
					ConvertOptions.Remove(Token.Name);
				}
			}

			PendingSenders.Add(Token);
			OpenNames.Add(Token.Name);
			return true;
		}

		/**
		 * Close Sender, game thread: drops one name from the pending set and from the names this source sends. Returns
		 * whether the name was pending.
		 *
		 * Without it an individually closed viewport sender would stay queued, and the next present would publish a name
		 * the caller had already closed. When it was this source's last name, the source's own GPU textures are released
		 * behind the commands already queued (ReleaseIdleResources), instead of being kept until Close All Streams.
		 */
		bool ForgetSender(const FName& SpoutName)
		{
			check(IsInGameThread());
			const bool bWasPending = PendingSenders.Remove(SpoutName);
			{
				FSpoutScopeLock Lock(&WindowMutex);
				ConvertOptions.Remove(SpoutName);
			}
			if (OpenNames.Remove(SpoutName) > 0 && OpenNames.Num() == 0)
			{
				// The producers are process-wide statics: the pointer outlives the command.
				FSpoutViewportSender* Producer = this;
				ENQUEUE_RENDER_COMMAND(SpoutReleaseViewportTextures)([Producer](FRHICommandListImmediate&)
				{
					Producer->ReleaseIdleResources();
				});
			}
			return bWasPending;
		}

		/**
		 * Render thread, once this source has no sender left: releases what ReleaseNativeResources releases (the shared
		 * slot and Game Viewport Only's copy texture). The slot is retired with its outstanding GPU
		 * work, never dropped. Behind every send already queued, and under the same locks as a send: the next send makes
		 * them again.
		 */
		void ReleaseIdleResources()
		{
			check(IsInRenderingThread());
			FSpoutScopeLock SlotLock(&ViewportSlotMutex);
			ViewportSlot.Reset();
			ViewportSlotRefusedFor = FSpoutSlotSend::FIdentity();
			CropTexture.SafeRelease();
			CropLoggedSize = FIntPoint::ZeroValue;
			CropPendingSize = FIntPoint::ZeroValue;
		}

		/**
		 * Unsubscribes the back-buffer delegate and waits until no invocation of it is still running.
		 *
		 * The wait is the part that matters. Removing a multicast delegate does not interrupt a
		 * broadcast that is already in progress, so without it this function can return while the
		 * render thread is midway through the lambda and about to enqueue another command -- late
		 * work that outlives the teardown meant to precede it. Once this returns, the only
		 * commands that can exist are ones already in the queue, and the flush that follows drains
		 * them.
		 */
		void DetachProducer()
		{
			// The session has already entered Stopping by the time the ordered teardown calls this
			// (EnterStoppingState precedes DetachProducers), so a callback entered after this point
			// early-outs before touching sender state. Removal below is what stops new ones.
			if (bDelegateRegistered && FSlateApplication::IsInitialized())
			{
				if (FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer())
				{
					const FDelegateHandle HandleToRemove = BackBufferHandle;
					auto UnsubscribeFromBackBuffer = [Renderer, HandleToRemove]()
					{
						UE_LOG(LogSpoutPlugin, Log,
							TEXT("Spout: removing the viewport back-buffer delegate on the %s thread."),
							IsInRenderingThread() ? TEXT("rendering") : TEXT("game"));

						Renderer->OnBackBufferReadyToPresent().Remove(HandleToRemove);
					};

#if SPOUT_BACKBUFFER_DELEGATE_IS_THREAD_SAFE
					UnsubscribeFromBackBuffer();
#else
					// UE 5.3: remove on the broadcasting thread, and do not continue until it has
					// happened - the in-flight wait and the resource teardown below both assume no
					// further callback can start.
					RunDelegateMutationAndWait(UnsubscribeFromBackBuffer);
#endif
				}
			}

			// Cleared after the removal has completed, so the handle stays valid for as long as the
			// mutation that consumes it can still be running.
			bDelegateRegistered = false;
			BackBufferHandle.Reset();

			// Never wait from inside the callback itself; that would be waiting on this thread.
			if (IsInRenderingThread())
			{
				return;
			}

			// Bounded, because hanging the editor is a worse failure than a logged warning. The
			// delegate body is a handful of instructions plus one ENQUEUE_RENDER_COMMAND, so the
			// normal case exits on the first check.
			const double DeadlineSeconds = FPlatformTime::Seconds() + 2.0;
			while (InFlightBroadcasts.load(std::memory_order_acquire) > 0)
			{
				if (FPlatformTime::Seconds() > DeadlineSeconds)
				{
					UE_LOG(LogSpoutPlugin, Warning,
						TEXT("Spout: timed out waiting for the viewport back-buffer callback to finish. ")
						TEXT("Teardown is continuing; queued work is already cancelled, so any late callback is a no-op."));
					break;
				}

				FPlatformProcess::SleepNoStats(0.0f);
			}
		}

		/** Drops names that were queued but never presented. */
		void ClearPending()
		{
			PendingSenders.Reset();
			OpenNames.Reset();

			FSpoutScopeLock Lock(&WindowMutex);
			TargetWindow = nullptr;
			ConvertOptions.Reset();
		}

		/** Releases the viewport source's shared slot and copy texture. Must run after the render-command flush. */
		void ReleaseNativeResources()
		{
			{
				// Retired with its outstanding GPU work, never dropped (SpoutSharedSlot.h).
				FSpoutScopeLock SlotLock(&ViewportSlotMutex);
				ViewportSlot.Reset();
				ViewportSlotRefusedFor = FSpoutSlotSend::FIdentity();
				// Game Viewport Only's copy texture. Runs after the render-command flush, so no command still uses it.
				CropTexture.SafeRelease();
				CropLoggedSize = FIntPoint::ZeroValue;
				CropPendingSize = FIntPoint::ZeroValue;
			}
			FSpoutGpuRetirement::Get().Poll();
		}

		/**
		 * Game Viewport Only, render thread, under ViewportSlotMutex: copies RequestedRect of the back buffer into
		 * CropTexture on the GPU (one CopyTexture) and returns it, or null when the rectangle is empty or invalid.
		 * The rectangle is clipped to the back buffer. CropTexture is recreated whenever the size or the format
		 * changes (viewport or window resize, a new PIE session), so a resize is followed on the next present. The
		 * back buffer is bracketed exactly as the whole-window mode brackets it (SpoutRHIState: Unknown -> CopySrc ->
		 * SRVGraphics), so the engine sees the same state either way.
		 */
		FTextureRHIRef CropBackBufferOnRenderThread(FRHICommandListImmediate& RHICmdList, const FTextureRHIRef& BackBuffer, const FIntRect& RequestedRect)
		{
			const FIntPoint Extent = BackBuffer->GetSizeXY();
			FIntRect Rect = RequestedRect;
			Rect.Clip(FIntRect(FIntPoint::ZeroValue, Extent));
			if (Rect.Width() <= 0 || Rect.Height() <= 0
				|| SpoutValidation::ValidateDimensions(Rect.Width(), Rect.Height()) != SpoutValidation::EResult::Ok)
			{
				return nullptr;
			}
			const EPixelFormat Format = BackBuffer->GetFormat();
			if (!CropTexture.IsValid() || CropTexture->GetSizeXY() != Rect.Size() || CropTexture->GetFormat() != Format)
			{
				// Render-targetable like the render-target sources the send path transitions: a shader-resource-only
				// texture is not state-tracked on UE 5.3's D3D12 RHI, and the send's copy transitions then assert.
				const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(
					Target == ESpoutViewportTarget::LevelEditor ? TEXT("SpoutLevelEditorViewport") : TEXT("SpoutGameViewportOnly"), Rect.Width(), Rect.Height(), Format)
					.SetFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::RenderTargetable)
					.SetInitialState(ERHIAccess::SRVMask);
#if UE_VERSION_OLDER_THAN(5, 4, 0)
				CropTexture = RHICreateTexture(Desc); // UE 5.3 has no command-list CreateTexture
#else
				CropTexture = RHICmdList.CreateTexture(Desc);
#endif
				if (!CropTexture.IsValid())
				{
					return nullptr;
				}
			}
			if (CropLoggedSize != Rect.Size())
			{
				// The first size at once, and each new size once it has held for a moment: dragging a window edge gives
				// one line, not one per frame.
				const double Now = FPlatformTime::Seconds();
				if (CropPendingSize != Rect.Size())
				{
					CropPendingSize = Rect.Size();
					CropPendingSince = Now;
				}
				if (CropLoggedSize == FIntPoint::ZeroValue || Now - CropPendingSince >= CropLogSettleSeconds)
				{
					CropLoggedSize = Rect.Size();
					const TCHAR* Source = Target == ESpoutViewportTarget::LevelEditor
						? (bCropToViewport ? TEXT("the level editor's viewport") : TEXT("the level editor's window"))
						: (bCropToViewport ? TEXT("Game Viewport Only") : TEXT("Game Viewport (Whole Window), for its output options,"));
					UE_LOG(LogSpoutPlugin, Log, TEXT("Spout: %s sends %dx%d at (%d, %d) of a %dx%d back buffer (%s)."),
						Source,
						Rect.Width(), Rect.Height(), Rect.Min.X, Rect.Min.Y, Extent.X, Extent.Y, GetPixelFormatString(Format));
				}
			}
			const SpoutRHIState::FCopyBracket Bracket = SpoutRHIState::GetCopyBracket(SpoutRHIState::EResourceRole::ViewportBackBuffer);
			TransitionSpoutInteropTexture(RHICmdList, BackBuffer, Bracket.EntryBefore, Bracket.CopyAccess);
			TransitionSpoutInteropTexture(RHICmdList, CropTexture, ERHIAccess::Unknown, ERHIAccess::CopyDest);
			FRHICopyTextureInfo CopyInfo;
			CopyInfo.Size = FIntVector(Rect.Width(), Rect.Height(), 1);
			CopyInfo.SourcePosition = FIntVector(Rect.Min.X, Rect.Min.Y, 0);
			RHICmdList.CopyTexture(BackBuffer, CropTexture, CopyInfo);
			TransitionSpoutInteropTexture(RHICmdList, CropTexture, ERHIAccess::CopyDest, ERHIAccess::SRVMask);
			TransitionSpoutInteropTexture(RHICmdList, BackBuffer, Bracket.CopyAccess, Bracket.ExitAfter);
			return CropTexture;
		}

	private:
		/** Counts invocations of the back-buffer delegate that have entered but not yet returned. */
		struct FBroadcastScope
		{
			explicit FBroadcastScope(std::atomic<int32>& InCounter)
				: Counter(InCounter)
			{
				Counter.fetch_add(1, std::memory_order_acq_rel);
			}

			~FBroadcastScope()
			{
				Counter.fetch_sub(1, std::memory_order_acq_rel);
			}

			std::atomic<int32>& Counter;
		};

#if !SPOUT_BACKBUFFER_DELEGATE_IS_THREAD_SAFE
		/**
		 * Runs one back-buffer delegate mutation on the rendering thread and returns only once it
		 * has actually run (UE 5.3 only; see SPOUT_BACKBUFFER_DELEGATE_IS_THREAD_SAFE).
		 *
		 * The wait is what makes this correct rather than merely asynchronous: callers read the
		 * resulting handle, and DetachProducer must know the subscription is gone before it
		 * continues into the in-flight wait and resource teardown. FRenderCommandFence is used
		 * rather than FlushRenderingCommands because it waits for exactly this command instead of
		 * draining every pending RHI resource operation, and because the ordered teardown already
		 * owns its own flush step - adding a second global flush inside detach would blur that
		 * ordering.
		 *
		 * Renderer lifetime: the caller resolves FSlateRenderer* on the game thread and this
		 * function blocks that same thread until the command completes. FSlateApplication owns the
		 * renderer and is only torn down from the game thread, which cannot proceed while it is
		 * parked here, so the captured pointer cannot be destroyed mid-command.
		 *
		 * Already on the rendering thread: mutate directly. Waiting for the rendering thread from
		 * the rendering thread would deadlock, and a direct mutation there is safe for the same
		 * reason the whole mechanism exists - it is the thread that broadcasts, so nothing can be
		 * iterating the list concurrently.
		 */
		template <typename FunctorType>
		static void RunDelegateMutationAndWait(const FunctorType& Functor)
		{
			if (IsInRenderingThread())
			{
				Functor();
				return;
			}

			ENQUEUE_RENDER_COMMAND(SpoutViewportDelegateMutation)(
				[Functor](FRHICommandListImmediate&)
				{
					Functor();
				});

			// Bounded by the rendering thread reaching this command; with threaded rendering
			// disabled the command above already ran inline and the fence is satisfied at once.
			FRenderCommandFence Fence;
			Fence.BeginFence();
			Fence.Wait();
		}
#endif

		bool RegisterIfNeeded()
		{
			if (bDelegateRegistered)
			{
				return true;
			}

			const bool bGame = Target == ESpoutViewportTarget::Game;
			if (bGame && (!GEngine || !GEngine->GameViewport))
			{
				return false;
			}

			if (!FSlateApplication::IsInitialized())
			{
				return false;
			}

			FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer();
			if (!Renderer)
			{
				return false;
			}

			if (bGame && !GEngine->GameViewport->GetWindow().IsValid())
			{
				return false;
			}

			// The subscription itself is identical on every engine; only the THREAD that mutates the
			// invocation list differs (see SPOUT_BACKBUFFER_DELEGATE_IS_THREAD_SAFE). Writing it once
			// as a functor keeps the two paths from drifting apart.
			FDelegateHandle NewHandle;
			auto SubscribeToBackBuffer = [this, Renderer, &NewHandle]()
			{
				UE_LOG(LogSpoutPlugin, Log,
					TEXT("Spout: subscribing to the viewport back-buffer delegate on the %s thread."),
					IsInRenderingThread() ? TEXT("rendering") : TEXT("game"));

				NewHandle =
			Renderer->OnBackBufferReadyToPresent().AddLambda(
#if SPOUT_BACKBUFFER_USES_VIEWPORT_PROVIDER
				[this](SWindow& SlateWindow, ISlateViewportProvider& ViewportProvider)
#else
				[this](SWindow& SlateWindow, const FTextureRHIRef& IncomingBackBuffer)
#endif
				{
					// Marks this callback as running for the whole of its body, so DetachProducer can
					// tell "removed the delegate" from "the delegate has actually finished".
					FBroadcastScope BroadcastScope(InFlightBroadcasts);

					// Cheapest possible early-out during teardown, and it also means the work below
					// cannot start once the session has entered Stopping.
					if (!FSpoutSession::Get().IsRunning())
					{
						return;
					}

#if SPOUT_BACKBUFFER_USES_VIEWPORT_PROVIDER
					// UE 5.8+: obtain the back buffer from the viewport provider. This lambda runs on
					// the render thread (delegate contract), where GetBackBufferResource() is valid; the
					// returned raw FRHITexture* is held by an FTextureRHIRef (TRefCountPtr AddRefs),
					// keeping it alive for the ENQUEUE_RENDER_COMMAND copy below.
					const FTextureRHIRef BackBuffer = ViewportProvider.GetBackBufferResource();
#else
					const FTextureRHIRef& BackBuffer = IncomingBackBuffer;
#endif
					if (!BackBuffer.IsValid())
					{
						return;
					}

					FIntRect RectToSend;
					{
						// The delegate fires for every window; only consume the queue for the one the
						// viewport last reported. Pure pointer identity, resolved on the game thread in
						// QueueSend.
						FSpoutScopeLock Lock(&WindowMutex);
						if (TargetWindow != &SlateWindow)
						{
							return;
						}
						RectToSend = CropRect;
					}

					TArray<FSpoutStreamToken> TokensToSend;
					PendingSenders.Drain(TokensToSend);

					if (TokensToSend.Num() == 0)
					{
						return;
					}

					// Names whose output options convert get a frame of their own (the pass, then a send of one name);
					// the others share the plain send of the viewport's image, as before.
					TArray<FSpoutConvertedSend> ConvertedSends;
					{
						FSpoutScopeLock Lock(&WindowMutex);
						if (ConvertOptions.Num() > 0)
						{
							TokensToSend.RemoveAll([this, &ConvertedSends](const FSpoutStreamToken& Token)
							{
								const FSpoutSendOptions* Options = ConvertOptions.Find(Token.Name);
								if (Options)
								{
									ConvertedSends.Add({ Token, *Options });
								}
								return Options != nullptr;
							});
						}
					}

					const FTextureRHIRef BackBufferCopy = BackBuffer;

					ENQUEUE_RENDER_COMMAND(SpoutViewportSend)(
						[this, TokensToSend = MoveTemp(TokensToSend), ConvertedSends = MoveTemp(ConvertedSends), BackBufferCopy, RectToSend](FRHICommandListImmediate& RHICmdList)
						{
							// Each converted name: its pass from the viewport's copy, then a send of that name alone (like a
							// render target's, on the name's own slot or asynchronous sender).
							auto SendConverted = [&ConvertedSends, &RHICmdList](const FTextureRHIRef& ViewportImage)
							{
								for (const FSpoutConvertedSend& Converted : ConvertedSends)
								{
									const FTextureRHIRef Output = ConvertForSend(Converted.Token, ViewportImage, ERHIAccess::SRVMask, Converted.Options,
										SpoutSendConversion::ESource::Viewport, RHICmdList);
									if (Output.IsValid())
									{
										SendTextureOnRenderThread(MakeArrayView(&Converted.Token, 1), Output, false, RHICmdList, nullptr, nullptr);
									}
								}
							};
							// Every queued sender publishes the same back buffer, so they share one
							// transition, one submission and one slot fill. Tokens that went stale
							// between the present and this command running are dropped inside.
							SPOUT_INSTRUMENT(
								const bool bInstrumentViewport = SpoutInstrument::IsEnabled();
								const uint64 TViewport0 = bInstrumentViewport ? SpoutInstrument::Now() : 0;
							)
							// The plain send holds the viewport's slot lock throughout, and checks each name with the session
							// inside it (the slot ranks first, SpoutLockRank.h). The converted names use their own slots, so
							// they run after that lock is released. The copy they read stays alive through this reference,
							// and the render thread keeps the GPU work in order.
							FTextureRHIRef ConvertSource;
							if (bCropToViewport)
							{
								// Game Viewport Only (or the level editor's viewport): copy the viewport's rectangle out
								// of the back buffer on the GPU, then publish that copy like a render target (it is
								// plugin-owned and holds no back buffer, so a window resize is never blocked by it).
								FSpoutScopeLock SlotLock(&ViewportSlotMutex);
								const FTextureRHIRef Cropped = CropBackBufferOnRenderThread(RHICmdList, BackBufferCopy, RectToSend);
								if (Cropped.IsValid())
								{
									if (TokensToSend.Num() > 0)
									{
										SendTextureOnRenderThread(
											TokensToSend,
											Cropped,
											false,
											RHICmdList,
											&ViewportSlot,
											&ViewportSlotRefusedFor
										);
									}
									ConvertSource = Cropped;
								}
							}
							else
							{
								// The viewport's slot is used here and released by ReleaseNativeResources.
								FSpoutScopeLock SlotLock(&ViewportSlotMutex);
								if (TokensToSend.Num() > 0)
								{
									SendTextureOnRenderThread(
										TokensToSend,
										BackBufferCopy,
										true,
										RHICmdList,
										&ViewportSlot,
										&ViewportSlotRefusedFor
									);
								}
								if (ConvertedSends.Num() > 0)
								{
									// A back buffer is not shader-readable: the pass reads a copy of the whole window.
									ConvertSource = CropBackBufferOnRenderThread(RHICmdList, BackBufferCopy,
										FIntRect(FIntPoint::ZeroValue, BackBufferCopy->GetSizeXY()));
								}
							}
							if (ConvertSource.IsValid())
							{
								SendConverted(ConvertSource);
							}
							SPOUT_INSTRUMENT(const uint64 TViewport1 = bInstrumentViewport ? SpoutInstrument::Now() : 0;)

							SPOUT_INSTRUMENT(
								if (bInstrumentViewport)
								{
									SpoutInstrument::FRecord ViewportRecord;
									ViewportRecord.Kind = TEXT('V');
									ViewportRecord.Stream = -2;
									ViewportRecord.FrameRT = GFrameCounterRenderThread;
									ViewportRecord.TDetect = TViewport0;
									ViewportRecord.TRestore = TViewport1;
									SpoutInstrument::Push(ViewportRecord);
								}
							)
						}
					);
				}
			);
			}; // SubscribeToBackBuffer

#if SPOUT_BACKBUFFER_DELEGATE_IS_THREAD_SAFE
			// UE 5.4+: the delegate synchronises its own invocation list, so the game thread may
			// mutate it directly while the rendering thread broadcasts.
			SubscribeToBackBuffer();
#else
			// UE 5.3: mutate the list on the thread that broadcasts it. NewHandle is captured by
			// reference into the render command and read below only after the mutation has
			// completed, which the helper guarantees before it returns.
			RunDelegateMutationAndWait(SubscribeToBackBuffer);
#endif
			BackBufferHandle = NewHandle;
			bDelegateRegistered = BackBufferHandle.IsValid();

			if (!bDelegateRegistered)
			{
				// Nothing was subscribed, so report the attach as failed rather than leaving the
				// producer believing it is attached. The caller retries on the next send.
				return false;
			}

			return bDelegateRegistered;
		}

		// Names queued for the next present, each with the token it was queued under. Individually
		// removable, which is what lets CloseSender cancel a single viewport name.
		FSpoutPendingSenders PendingSenders;
		// Game thread: the names this source sent that are not closed yet. The last one to close releases the source's
		// own GPU textures (ForgetSender).
		TSet<FName> OpenNames;

		FSpoutMutex WindowMutex{ESpoutLockRank::ViewportWindow};
		// The output options of each name whose options convert (SpoutSendConversion.h), from its latest send. Written on
		// the game thread, read by the back-buffer callback. Guarded by WindowMutex.
		TMap<FName, FSpoutSendOptions> ConvertOptions;
		// Identity of the game viewport's window, resolved on the game thread. Compared against the
		// delegate's window and never dereferenced. Guarded by WindowMutex.
		const SWindow* TargetWindow = nullptr;

		// Non-zero while the back-buffer callback is executing. Read by DetachProducer.
		std::atomic<int32> InFlightBroadcasts{0};

		FDelegateHandle BackBufferHandle;
		// Whether the Slate back-buffer delegate is subscribed. Distinct from
		// FSpoutSenderRegistration, which tracks whether Spout accepted a sender NAME; this is only
		// about this object's hook into the renderer.
		bool bDelegateRegistered = false;
		// The shared-slot path's slot for the viewport source, and the source identity it was last refused for.
		// Used by the send command and released by ReleaseNativeResources, both under ViewportSlotMutex. Holds no
		// back buffer: the back buffer is only the source of an RHI copy into it.
		FSpoutMutex ViewportSlotMutex{ESpoutLockRank::ViewportSlot};
		TUniquePtr<FSpoutSlotSend> ViewportSlot;
		FSpoutSlotSend::FIdentity ViewportSlotRefusedFor;

		// Game Viewport Only (ESpoutSendTextureFrom::GameViewportOnly): send the viewport's rectangle, not the whole window.
		// Fixed per instance.
		const bool bCropToViewport;
		// The game's viewport or the level editor's. Fixed per instance.
		const ESpoutViewportTarget Target;
		// The viewport's rectangle in the window's back buffer, resolved with TargetWindow. Guarded by WindowMutex.
		FIntRect CropRect;
		// The GPU copy of that rectangle, the size last logged, and a new size waiting to hold before it is logged.
		// Render thread, under ViewportSlotMutex.
		FTextureRHIRef CropTexture;
		FIntPoint CropLoggedSize = FIntPoint::ZeroValue;
		FIntPoint CropPendingSize = FIntPoint::ZeroValue;
		double CropPendingSince = 0.0;
		static constexpr double CropLogSettleSeconds = 0.5;
	};

	/**
	 * Brings the shared texture and the Spout registration for one sender into agreement with the
	 * requested geometry, and reports whether the sender is publishable afterwards.
	 *
	 * This never returns early on the strength of an existing texture. Registration is re-published
	 * (which is a comparison and nothing more once Active) on every call, so an attempt that failed
	 * on an earlier frame is retried on this one.
	 */
	bool EnsureSharedSenderTexture(FSpoutSenderEntry& Sender, uint32 Width, uint32 Height, DXGI_FORMAT Format, FSpoutD3DContext& Context)
	{
		// Sender state can be accessed on the render thread and by BP calls.
		FSpoutScopeLock SenderLock(&Sender.ResourceMutex);
		if (!Sender.CanRetry(Width, Height, Format)) return false;
		TRACE_CPUPROFILER_EVENT_SCOPE(Spout_EnsureSharedSenderTexture);

		if (!Sender.HasValidName())
		{
			// The constructor already reported why; nothing here can recover it.
			return false;
		}

		FSpoutSdkSenderNameBackend Backend;
		const ANSICHAR* Utf8Name = Sender.GetUtf8Name();
		bool bFrameSyncOpen = Sender.FrameSync.IsOpen();
		if (!bFrameSyncOpen)
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SenderFrameSyncOpen);
			bFrameSyncOpen = Sender.FrameSync.Open(Utf8Name);
		}
		if (!bFrameSyncOpen)
		{
			Sender.NativeFailure(E_FAIL);
			if (Sender.AccessLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout sender '%s': access mutex unavailable; publication deferred."), *Sender.Name.ToString());
			}
			return false;
		}
		const int32 FailuresBefore = Sender.Registration.GetConsecutiveFailureCount();

		const bool bTextureMatchesRequest =
			Sender.SharedTexture
			&& Sender.Width == Width
			&& Sender.Height == Height
			&& Sender.SharedFormat == Format;

		if (!bTextureMatchesRequest)
		{
			int64 FrameBytes = 0;
			if (!SpoutLimits::FrameBytes(Width, Height, SpoutFormatPolicy::ResolveReceiverFormat(Format).PixelFormat, FrameBytes)) return false;
			const auto Reservation = FSpoutResourceReservation::TryReserve(FrameBytes * 2);
			if (!Reservation) return false;
			// Geometry or format changed (or there is no texture yet). The old shared texture cannot
			// receive this frame, so it goes, and with it the handle Spout is advertising.
			//
			// Invalidate() releases the name before the new texture exists. That is deliberate: for
			// the duration of the recreate the previously advertised handle refers to a texture this
			// sender has already dropped, and a receiver that opens it gets a dead resource. Briefly
			// leaving the sender list is the honest state, and it makes the recreate deterministic —
			// the Publish below always takes the clean CreateSender path.
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SenderInvalidateName);
				Sender.Registration.Invalidate(Backend);
			}

			if (Sender.bSharedTextureWriteUnproven)
			{
				// A native copy into it was never proven finished: only the native device's removal may release it.
				SpoutRetireUnprovenTexture(MoveTemp(Sender.SharedTexture), FString::Printf(TEXT("the shared texture of sender '%s'"), *Sender.Name.ToString()));
				Sender.bSharedTextureWriteUnproven = false;
			}
			Sender.SharedTexture.Reset();
			Sender.SharedHandle = nullptr;
			Sender.Width = Width;
			Sender.Height = Height;
			Sender.SharedFormat = Format;

			spoutDirectX* SpoutDX = Context.GetSpoutDirectX();
			// The texture peers open is created on the native device, where the copies into it run.
			ID3D11Device* D3D11Device = FSpoutNativeDevice::Get().GetDevice();
			if (!SpoutDX || !D3D11Device)
			{
				if (Sender.RegistrationLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Error,
						TEXT("Spout sender '%s': the D3D11/Spout interop context is unavailable; cannot create a shared texture. State=%s."),
						*Sender.Name.ToString(),
						LexToString(Sender.Registration.GetState()));
				}
				return false;
			}

			// Create into locals so a failure cannot leave a half-assigned texture/handle pair on
			// the entry. Spout creates a DX11 shared texture and returns its shared handle.
			ComPtr<ID3D11Texture2D> NewSharedTexture;
			HANDLE NewSharedHandle = nullptr;
			bool bCreated = false;
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(Spout_CreateSharedDX11Texture);
				// The SDK is given the device only, and its source is not in this repository: whether it touches the
				// device's immediate context is not known. The native context is also used by the asynchronous workers,
				// so the call is made under that context's lock (entry lock first, then the context lock: the documented
				// order, SpoutSharedSlot.h).
				FSpoutScopeLock NativeContextLock(&FSpoutNativeDevice::Get().GetContextMutex());
				bCreated = SpoutDX->CreateSharedDX11Texture(
					D3D11Device,
					Width,
					Height,
					Format,
					NewSharedTexture.GetAddressOf(),
					NewSharedHandle
				);
			}

			if (!bCreated || !NewSharedTexture || !NewSharedHandle)
			{
			Sender.NativeFailure(E_FAIL);
				// Registration is already Invalidated above, so the entry stays retryable and
				// nothing stale is advertised.
				if (Sender.RegistrationLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Error,
						TEXT("Spout sender '%s': failed to create a %ux%u shared texture (%s). ")
						TEXT("The sender is not publishing; it will retry on later frames. Consecutive failures: %d."),
						*Sender.Name.ToString(),
						Width,
						Height,
						*SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Format)),
						Sender.Registration.GetConsecutiveFailureCount());
				}
				return false;
			}

			Sender.SharedTexture = MoveTemp(NewSharedTexture);
			Sender.SharedHandle = NewSharedHandle;
			Sender.NativeReservation = Reservation;
		}

		// Register the name, or republish it after a resize/handle change, or confirm the existing
		// advertisement still matches. Every SDK return value is checked inside Publish.
		bool bActive = false;
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SenderPublishName);
			bActive = Sender.Registration.Publish(
				Backend,
				Utf8Name,
				Width,
				Height,
				Sender.SharedHandle,
				static_cast<uint32>(Format));
		}

		if (!bActive)
		{
			Sender.NativeFailure(E_FAIL);
			if (Sender.RegistrationLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Error,
					TEXT("Spout sender '%s': Spout refused the registration for %ux%u %s. ")
					TEXT("State=%s, consecutive failures=%d. This request publishes no frames and will retry later. ")
					TEXT("Check for a name already in use, a busy registry, or the sender limit being reached."),
					*Sender.Name.ToString(),
					Width,
					Height,
					*SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Format)),
					LexToString(Sender.Registration.GetState()),
					Sender.Registration.GetConsecutiveFailureCount());
			}
			return false;
		}

		if (FailuresBefore > 0)
		{
			// Recovery is worth one line: it closes out the failure messages above.
			Sender.RegistrationLogThrottle.Reset();
			UE_LOG(LogSpoutPlugin, Log,
				TEXT("Spout sender '%s': registration recovered after %d failed attempt(s); now publishing %ux%u %s."),
				*Sender.Name.ToString(),
				FailuresBefore,
				Width,
				Height,
				*SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Format)));
		}

		Sender.NativeSuccess();
		return true;
	}
}

bool FSpoutSender::IsFrameDue(FName SpoutName, float MaxFrameRate)
{
	check(IsInGameThread());
	const FSpoutFramePacer* Pacer = MaxFrameRate > 0.0f ? FramePacers().Find(SpoutName) : nullptr;
	return !Pacer || Pacer->IsDue(FPlatformTime::Seconds(), MaxFrameRate);
}

bool FSpoutSender::Send(FName SpoutName, ESpoutSendTextureFrom SendTextureFrom, UTextureRenderTarget2D* TextureRenderTarget2D,
	ESpoutViewportTarget ViewportTarget, const UObject* WorldContext, const FSpoutSendOptions* Options)
{
	check(IsInGameThread());
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_Send);
	// Validate the name before touching the interop context or queueing anything. NAME_None, an
	// empty name, and a name whose UTF-8 encoding overflows Spout's 256-byte field are all rejected
	// here rather than reaching the SDK.
	const SpoutValidation::EResult NameResult = SpoutValidation::ValidateName(SpoutName);
	if (NameResult != SpoutValidation::EResult::Ok)
	{
		static FSpoutLogThrottle NameLogThrottle(5.0);
		if (NameLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("SpoutSender: rejected sender name '%s' (%s). Names must be non-empty and at most %d bytes when UTF-8 encoded."),
				*SpoutName.ToString(),
				SpoutValidation::ToString(NameResult),
				SpoutValidation::MaxSenderNameUtf8Bytes);
		}
		return false;
	}
	if (SendTextureFrom == ESpoutSendTextureFrom::Camera)
	{
		// The actor and the camera component send their camera's render target, as Texture Render Target 2D.
		static FSpoutLogThrottle CameraLogThrottle(5.0);
		if (CameraLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("SpoutSender: '%s' asks for Send From Camera, which only the Spout Sender actor and the Spout Camera Sender component send (a Blueprint call names no camera). Nothing was sent."),
				*SpoutName.ToString());
		}
		return false;
	}
	if (SendTextureFrom == ESpoutSendTextureFrom::GameViewport)
	{
		// One name, one path: a change between plain and converted frames publishes the name again (WholeWindowConversion).
		const bool bConverts = Options && SpoutSendConversion::MayConvert(*Options, SpoutSendConversion::ESource::Viewport);
		const bool* bConverted = WholeWindowConversion().Find(SpoutName);
		if (bConverted && *bConverted != bConverts)
		{
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout sender '%s': its output options now %s the window's image, so the name is published again."),
				*SpoutName.ToString(), bConverts ? TEXT("change") : TEXT("no longer change"));
			// Publishing the name again is not closing it: the frame data set for it carries over.
			const FSpoutSendExtras Kept = SpoutSenderExtras::Capture(SpoutName);
			Close(SpoutName);
			SpoutSenderExtras::Restore(SpoutName, Kept);
		}
		WholeWindowConversion().Add(SpoutName, bConverts);
	}
	// The world this sender belongs to, so the end of Play closes only its own world's streams.
	USpoutSubsystem::NoteStreamUse(SpoutName, ESpoutType::Sender, WorldContext);

	FSpoutD3DContext& Context = FSpoutD3DContext::Get();
	if (!FSpoutSession::Get().IsRunning()) return false;
	Context.InitializeIfNeeded();

	if (!Context.IsSpoutAvailable())
	{
		return false;
	}
	SpoutSenderExtras::SetFrameSync(SpoutName, Options && Options->bSignalFrameSync);

	// The frame-rate cap: a frame it skips is accepted with nothing queued, and receivers keep the last one. Checked
	// once the source is known to be valid (so a refused source is refused on every frame) and counted once the frame
	// is queued.
	const double Now = FPlatformTime::Seconds();
	const float MaxFrameRate = Options ? Options->MaxFrameRate : 0.0f;
	FSpoutFramePacer* Pacer = nullptr;
	if (MaxFrameRate > 0.0f)
	{
		Pacer = &FramePacers().FindOrAdd(SpoutName);
	}
	else if (FramePacers().Num() > 0)
	{
		FramePacers().Remove(SpoutName);
	}

	const bool bViewportSource = SendTextureFrom == ESpoutSendTextureFrom::GameViewport || SendTextureFrom == ESpoutSendTextureFrom::GameViewportOnly;
	NoteConversion(SpoutName, Options && SpoutSendConversion::MayConvert(*Options,
		bViewportSource ? SpoutSendConversion::ESource::Viewport : SpoutSendConversion::ESource::RenderTarget));

	if (bViewportSource)
	{
		if (ViewportTarget == ESpoutViewportTarget::Game && (!GEngine || !GEngine->GameViewport || !GEngine->GameViewport->Viewport))
		{
			return false;
		}
		if (Pacer && !Pacer->IsDue(Now, MaxFrameRate))
		{
			return true;
		}

		// Queue the request; capture happens when the backbuffer is ready to present. Game Viewport Only uses its
		// own producer, which copies only the viewport's rectangle (see FSpoutViewportSender).
		FSpoutViewportSender& Producer = FSpoutViewportSender::For(ViewportTarget, SendTextureFrom == ESpoutSendTextureFrom::GameViewportOnly);
		const FSpoutStreamToken Token = FSpoutSession::Get().OpenStream(SpoutName, ESpoutType::Sender);
		const bool bQueued = Token.IsSet() && Producer.QueueSend(Token, Options);
		if (bQueued && Pacer)
		{
			Pacer->TakeFrame(Now, MaxFrameRate);
		}
		return bQueued;
	}

	FSpoutSendSource SendSource;
	if (!BuildSendSource(SendTextureFrom, TextureRenderTarget2D, SendSource))
	{
		return false;
	}
	if (Pacer && !Pacer->IsDue(Now, MaxFrameRate))
	{
		return true;
	}

	const FSpoutStreamToken Token = FSpoutSession::Get().OpenStream(SpoutName, ESpoutType::Sender);
	const auto QueuedWork = FSpoutSession::Get().TryQueue(Token);
	if (!QueuedWork) return false;
	if (Pacer)
	{
		Pacer->TakeFrame(Now, MaxFrameRate);
	}
	// The copy must run on the render thread to safely touch RHI resources. The token travels with
	// it so the Send/Close-in-one-frame case stays correct: the command checks the token before it
	// creates a registry entry or registers the name.
	FSpoutSession::Get().MarkQueued(Token);
	// Where this send came from, for the asynchronous sender's development outcome log: this game frame and now.
	FSpoutSendOrigin Origin;
	Origin.Tick = static_cast<int64>(GFrameCounter);
	Origin.Qpc = FPlatformTime::Cycles64();
	// The frame carries the data set before this call, whenever it is published.
	Origin.Extras = SpoutSenderExtras::Capture(SpoutName);
	Origin.bCollectFill = FSpoutAsyncSendStream::CollectFillsOfThisTick();
	// Output options that may convert travel with the command; the render thread decides from the source what they do.
	TOptional<FSpoutSendOptions> ConvertOptions;
	if (Options && SpoutSendConversion::MayConvert(*Options, SpoutSendConversion::ESource::RenderTarget))
	{
		ConvertOptions = *Options;
	}
	ENQUEUE_RENDER_COMMAND(SpoutSenderCmd)(
		[Token, SendSource, QueuedWork, Origin, ConvertOptions](FRHICommandListImmediate& RHICmdList)
		{
			if (!FSpoutSession::Get().IsCurrent(Token) || !SendSource.Resource)
			{
				return;
			}
			FTextureRHIRef SourceRHI = SendSource.Resource->GetRenderTargetTexture();
			if (ConvertOptions.IsSet())
			{
				SourceRHI = ConvertForSend(Token, SourceRHI,
					SpoutRHIState::GetCopyBracket(SpoutRHIState::EResourceRole::SenderRenderTarget).EntryBefore,
					ConvertOptions.GetValue(), SpoutSendConversion::ESource::RenderTarget, RHICmdList);
				if (!SourceRHI.IsValid())
				{
					return;
				}
			}

			// Single destination: a render-target sender publishes exactly one name.
			SendTextureOnRenderThread(
				MakeArrayView(&Token, 1),
				SourceRHI,
				SendSource.bIsViewport,
				RHICmdList,
				nullptr,
				nullptr,
				Origin
			);
		});

	return true;
}

#if SPOUT_WITH_TESTS
bool FSpoutSender::SendBatchForTesting(TConstArrayView<FName> SpoutNames, UTextureRenderTarget2D* Source)
{
	check(IsInGameThread());
	FSpoutD3DContext& Context = FSpoutD3DContext::Get();
	if (!FSpoutSession::Get().IsRunning()) return false;
	Context.InitializeIfNeeded();
	FSpoutSendSource SendSource;
	if (!Context.IsSpoutAvailable() || !BuildSendSource(ESpoutSendTextureFrom::TextureRenderTarget2D, Source, SendSource))
	{
		return false;
	}
	TArray<FSpoutStreamToken> Tokens;
	for (const FName& SpoutName : SpoutNames)
	{
		const FSpoutStreamToken Token = FSpoutSession::Get().OpenStream(SpoutName, ESpoutType::Sender);
		if (!Token.IsSet()) return false;
		Tokens.Add(Token);
	}
	ENQUEUE_RENDER_COMMAND(SpoutSenderBatchForTesting)(
		[Tokens = MoveTemp(Tokens), SendSource](FRHICommandListImmediate& RHICmdList)
		{
			if (SendSource.Resource)
			{
				SendTextureOnRenderThread(Tokens, SendSource.Resource->GetRenderTargetTexture(), false, RHICmdList, nullptr, nullptr);
			}
		});
	return true;
}
#endif

void FSpoutSender::Close(FName SpoutName)
{
	check(IsInGameThread());
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_CloseSender);
	// Cancel first. Everything after this is cleanup of work that already exists; the cancel is what
	// stops work that is queued but has not run from re-creating any of it. Scoped to the Sender
	// role, so a Receiver with the same FName is untouched.
	FSpoutSession::Get().CancelStream(SpoutName, ESpoutType::Sender);
	USpoutSubsystem::NoteStreamClosed(SpoutName, ESpoutType::Sender);
	// A name sent again starts with no frame-rate history and on either path.
	FramePacers().Remove(SpoutName);
	WholeWindowConversion().Remove(SpoutName);
	ConvertingNames().Remove(SpoutName);
	SpoutSenderExtras::Forget(SpoutName);

	// Drop the name from the viewport queue, so a closed viewport sender is not published again at
	// the next present.
	bool bWasPending = false;
	FSpoutViewportSender::ForEach([&bWasPending, SpoutName](FSpoutViewportSender& Producer) { bWasPending |= Producer.ForgetSender(SpoutName); });

	// Registry is keyed by (Name, Type); Close must scope to the Sender entry only,
	// leaving any Receiver entry with the same FName untouched.
	const bool bHadEntry = FSpoutStreamRegistry::Get().FindSender(SpoutName).IsValid();
	if (bHadEntry)
	{
		FSpoutStreamRegistry::Get().Remove(SpoutName, ESpoutType::Sender);
	}

	if (bHadEntry || bWasPending)
	{
		UE_LOG(LogSpoutPlugin, Log, TEXT("Closed Spout Sender: %s"), *SpoutName.ToString());
	}
}

void FSpoutSender::DetachProducers()
{
	FSpoutViewportSender::ForEach([](FSpoutViewportSender& Producer) { Producer.DetachProducer(); });
}

void FSpoutSender::ClearPendingWork()
{
	FSpoutViewportSender::ForEach([](FSpoutViewportSender& Producer) { Producer.ClearPending(); });
	FramePacers().Reset();
	WholeWindowConversion().Reset();
	ConvertingNames().Reset();
	SpoutSenderExtras::Reset();
}

void FSpoutSender::ReleaseNativeResources()
{
	FSpoutViewportSender::ForEach([](FSpoutViewportSender& Producer) { Producer.ReleaseNativeResources(); });
}

// ---------------------------------------------------------------------------------------------------------------------
// Spout Media Output (SpoutMediaBridge.h). The same checks, pacing and queue limits as Send, split at the render thread:
// the Media Capture calls PrepareSend when it requests a frame and SendOnRenderThread from inside its render pass.

namespace
{
	/** The formats a sender shares as they are (the format table in SpoutFormatPolicy.cpp). */
	bool IsShareableSendFormat(EPixelFormat Format)
	{
		return Format == PF_B8G8R8A8 || Format == PF_R8G8B8A8 || Format == PF_A2B10G10R10 || Format == PF_FloatRGBA;
	}

	/**
	 * A Media Capture hands its custom pass the captured texture in whatever format it has, and a Media Output has no
	 * Publish As step a user would know to set, so other formats are converted: 8-bit channels to BGRA8, wider ones to
	 * RGBA16F, which holds them without clipping.
	 */
	ESpoutSendFormat ShareableFormatFor(EPixelFormat Format)
	{
		const FPixelFormatInfo& Info = GPixelFormats[Format];
		return Info.NumComponents > 0 && Info.BlockBytes == Info.NumComponents ? ESpoutSendFormat::Bgra8 : ESpoutSendFormat::Rgba16Float;
	}
}

namespace
{
	/** Render thread: the frame-rate cap of each Media Capture sender that has one (see SpoutMediaBridge.h). */
	TMap<FName, FSpoutFramePacer>& MediaFramePacers()
	{
		static TMap<FName, FSpoutFramePacer> Pacers;
		return Pacers;
	}
}

struct SpoutMediaBridge::FSendTicket
{
	FSpoutStreamToken Token;
	float MaxFrameRate = 0.0f;
	FSpoutSendOrigin Origin;
	TOptional<FSpoutSendOptions> ConvertOptions;
	SpoutSendConversion::ESource SourceKind = SpoutSendConversion::ESource::RenderTarget;
};

TSharedPtr<SpoutMediaBridge::FSendTicket, ESPMode::ThreadSafe> SpoutMediaBridge::PrepareSend(FName Name, const FSpoutSendOptions& Options,
	ESendSource Source, const UObject* WorldContext)
{
	check(IsInGameThread());
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_MediaPrepareSend);
	const SpoutValidation::EResult NameResult = SpoutValidation::ValidateName(Name);
	if (NameResult != SpoutValidation::EResult::Ok)
	{
		static FSpoutLogThrottle NameLogThrottle(5.0);
		if (NameLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout Media Output: rejected sender name '%s' (%s). Names must be non-empty and at most %d bytes when UTF-8 encoded."),
				*Name.ToString(), SpoutValidation::ToString(NameResult), SpoutValidation::MaxSenderNameUtf8Bytes);
		}
		return nullptr;
	}
	USpoutSubsystem::NoteStreamUse(Name, ESpoutType::Sender, WorldContext);

	FSpoutD3DContext& Context = FSpoutD3DContext::Get();
	if (!FSpoutSession::Get().IsRunning()) return nullptr;
	Context.InitializeIfNeeded();
	if (!Context.IsSpoutAvailable())
	{
		return nullptr;
	}
	SpoutSenderExtras::SetFrameSync(Name, Options.bSignalFrameSync);

	SpoutSendConversion::ESource SourceKind = SpoutSendConversion::ESource::RenderTarget;
	if (Source == ESendSource::Viewport)
	{
		SourceKind = SpoutSendConversion::ESource::Viewport;
	}
	else if (Source == ESendSource::SceneColor)
	{
		SourceKind = SpoutSendConversion::ESource::SceneColor;
	}
	const bool bMayConvert = SpoutSendConversion::MayConvert(Options, SourceKind);
	NoteConversion(Name, bMayConvert);

	TSharedPtr<FSendTicket, ESPMode::ThreadSafe> Ticket = MakeShared<FSendTicket, ESPMode::ThreadSafe>();
	Ticket->Token = FSpoutSession::Get().OpenStream(Name, ESpoutType::Sender);
	Ticket->MaxFrameRate = Options.MaxFrameRate;
	Ticket->Origin.Tick = static_cast<int64>(GFrameCounter);
	Ticket->Origin.Qpc = FPlatformTime::Cycles64();
	Ticket->Origin.Extras = SpoutSenderExtras::Capture(Name);
	if (bMayConvert)
	{
		Ticket->ConvertOptions = Options;
	}
	Ticket->SourceKind = SourceKind;
	return Ticket;
}

void SpoutMediaBridge::SendOnRenderThread(FRHICommandListImmediate& RHICmdList, FSendTicket& Ticket, FRHITexture* Source)
{
	check(IsInRenderingThread());
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_MediaSend);
	if (!Source || !FSpoutSession::Get().IsCurrent(Ticket.Token))
	{
		return;
	}

	// The frame-rate limit and the queue limits, as a Blueprint send applies them on the game thread.
	const double Now = FPlatformTime::Seconds();
	FSpoutFramePacer* Pacer = nullptr;
	if (Ticket.MaxFrameRate > 0.0f)
	{
		Pacer = &MediaFramePacers().FindOrAdd(Ticket.Token.Name);
		if (!Pacer->IsDue(Now, Ticket.MaxFrameRate))
		{
			return;
		}
	}
	else if (MediaFramePacers().Num() > 0)
	{
		MediaFramePacers().Remove(Ticket.Token.Name);
	}
	const TSharedPtr<FSpoutSession::FQueuedWork, ESPMode::ThreadSafe> QueuedWork = FSpoutSession::Get().TryQueue(Ticket.Token);
	if (!QueuedWork)
	{
		return;
	}
	if (Pacer)
	{
		Pacer->TakeFrame(Now, Ticket.MaxFrameRate);
	}
	FSpoutSession::Get().MarkQueued(Ticket.Token);
	const FTextureRHIRef SourceRHI(Source);
	TOptional<FSpoutSendOptions> ConvertOptions = Ticket.ConvertOptions;
	const EPixelFormat SourceFormat = Source->GetDesc().Format;
	if (!IsShareableSendFormat(SourceFormat))
	{
		// The conversion texture this needs is released when the sender closes, as the capture stops.
		FSpoutSendOptions Options = ConvertOptions.Get(FSpoutSendOptions());
		if (Options.PublishAs == ESpoutSendFormat::SameAsSource)
		{
			Options.PublishAs = ShareableFormatFor(SourceFormat);
		}
		ConvertOptions = Options;
	}
	if (ConvertOptions.IsSet())
	{
		const FTextureRHIRef Output = ConvertForSend(Ticket.Token, SourceRHI, ERHIAccess::CopySrc, ConvertOptions.GetValue(),
			Ticket.SourceKind, RHICmdList);
		if (Output != SourceRHI)
		{
			// A pass that ran left the source in SRVMask, and one that failed part-way left it uncertain; the capture's
			// render graph expects to find it where its pass put it.
			RHICmdList.Transition(FRHITransitionInfo(Source, Output.IsValid() ? ERHIAccess::SRVMask : ERHIAccess::Unknown, ERHIAccess::CopySrc));
			if (Output.IsValid())
			{
				SendTextureOnRenderThread(MakeArrayView(&Ticket.Token, 1), Output, false, RHICmdList, nullptr, nullptr, Ticket.Origin);
			}
			return;
		}
	}
	SendTextureOnRenderThread(MakeArrayView(&Ticket.Token, 1), SourceRHI, false, RHICmdList, nullptr, nullptr, Ticket.Origin,
		SpoutRHIState::EResourceRole::MediaCaptureSource);
}

void SpoutMediaBridge::CloseSender(FName Name)
{
	check(IsInGameThread());
	FSpoutSender::Close(Name);
	ENQUEUE_RENDER_COMMAND(SpoutMediaForgetPacer)([Name](FRHICommandListImmediate&)
	{
		MediaFramePacers().Remove(Name);
	});
}
