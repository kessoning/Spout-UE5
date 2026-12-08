// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Implements the Spout receiver flow.
 *
 * Two paths are supported, controlled by CVar r.Spout.GPUReceiver:
 *   - GPU path (default, CVar=1): copies through native shared slots (SpoutSharedSlot.h).
 *     No CPU readback.
 *   - CPU path (CVar=0): copies into a D3D11 STAGING texture on the native device, maps it
 *     and uploads through the RHI.
 * By default a receiver session uses Async Receive instead (SpoutAsyncReceive.h): chosen per session through
 * Receive's bAsyncReceive (true by default), fixed by the session's first accepted call, never by a process-wide
 * setting. A session that asks for the synchronous receive (bAsyncReceive false) uses the paths above.
 */
#include "SpoutReceiver.h"
#include "SpoutLockRank.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "SpoutLimits.h"
#include "SpoutInstrument.h"
#include "SpoutAsyncReceive.h"
#include "SpoutDebugCapture.h"
#include "Materials/MaterialInterface.h"
#include "SpoutD3DContext.h"
#include "SpoutD3DUtils.h"
#include "SpoutFormatPolicy.h"
#include "SpoutFrameSync.h"
#include "SpoutLogThrottle.h"
#include "SpoutNativeDevice.h"
#include "SpoutReceiverExtras.h"
#include "SpoutReceiverOwnership.h"
#include "SpoutRHIState.h"
#include "SpoutStreamRegistry.h"
#include "SpoutGpu.h"
#include "SpoutSession.h"
#include "SpoutSubsystem.h"
#include "SpoutTextureUtils.h"
#include "SpoutModule.h"
#include "SpoutValidation.h"
#include "SpoutColorDecode.h"
#include "SpoutSendConvert.h"
#include "SpoutEngineCompat.h"

#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "HAL/IConsoleManager.h"
#include "PixelFormat.h"
#include "RHI.h"
#include "RenderingThread.h"
#include "Engine/Texture.h"
#include "TextureResource.h"
#include "RenderResource.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/TextureRenderTarget.h"
// UObject/Package.h is required for the full UPackage type so that
// GetTransientPackage() (UPackage*) implicitly converts to UObject* in
// non-Editor / non-unity builds where SharedPCH.UnrealEd doesn't apply.
#include "UObject/Package.h"
#include "Misc/ScopeExit.h"

using Microsoft::WRL::ComPtr;

namespace
{
#if SPOUT_WITH_TESTS
	TAtomic<bool> GFailNextCpuReadback{false};
#endif
	void CopyReceivedFrame(FRHICommandListImmediate& Cmd, FRHITexture* Source, FRHITexture* Destination, bool bAfterCpuUpload = false)
	{
		if (Source == Destination) return;
		// UE merges adjacent transitions of the same resource. An upload flushes prior
		// barriers, then leaves the source's CopyDest -> SRV restoration pending. Consume
		// that first; otherwise keep a fresh destination's RTV -> SRV restoration adjacent.
		if (bAfterCpuUpload)
		{
			SPOUT_D3D_DIAG_TRANSITION("receive.restore.uploaded-source.to-copysrc", Source, ERHIAccess::Unknown, ERHIAccess::CopySrc);
			Cmd.Transition(FRHITransitionInfo(Source, ERHIAccess::Unknown, ERHIAccess::CopySrc));
		}
		SPOUT_D3D_DIAG_TRANSITION("receive.restore.destination.to-copydest", Destination, ERHIAccess::Unknown, ERHIAccess::CopyDest);
		Cmd.Transition(FRHITransitionInfo(Destination, ERHIAccess::Unknown, ERHIAccess::CopyDest));
		if (!bAfterCpuUpload)
		{
			SPOUT_D3D_DIAG_TRANSITION("receive.restore.source.to-copysrc", Source, ERHIAccess::Unknown, ERHIAccess::CopySrc);
			Cmd.Transition(FRHITransitionInfo(Source, ERHIAccess::Unknown, ERHIAccess::CopySrc));
		}
		Cmd.CopyTexture(Source, Destination, FRHICopyTextureInfo());
		SPOUT_D3D_DIAG_TRANSITION("receive.restore.source.to-srv", Source, ERHIAccess::CopySrc, ERHIAccess::SRVMask);
		Cmd.Transition(FRHITransitionInfo(Source, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
		SPOUT_D3D_DIAG_TRANSITION("receive.restore.destination.to-srv", Destination, ERHIAccess::CopyDest, ERHIAccess::SRVMask);
		Cmd.Transition(FRHITransitionInfo(Destination, ERHIAccess::CopyDest, ERHIAccess::SRVMask));
	}

	/**
	 * A decoding session on the CPU readback: the 10-bit texture that path writes the frame into, created or recreated
	 * at the frame's size and format, then decoded from into the received texture. Render thread.
	 * Null when the size is out of limits or the retained-memory budget has no room (logged, throttled).
	 */
	FRHITexture* EnsureDecodeSource(FSpoutReceiverEntry& Receiver, uint32 Width, uint32 Height, EPixelFormat Format, FRHICommandListImmediate& RHICmdList)
	{
		check(IsInRenderingThread());
		if (Receiver.Render().DecodeSource)
		{
			const FRHITextureDesc& Desc = Receiver.Render().DecodeSource->GetDesc();
			if (Desc.Extent.X == static_cast<int32>(Width) && Desc.Extent.Y == static_cast<int32>(Height) && Desc.Format == Format)
			{
				return Receiver.Render().DecodeSource.GetReference();
			}
			Receiver.Render().DecodeSource.SafeRelease();
			Receiver.Render().DecodeSourceReservation.Reset();
		}
		int64 Bytes = 0;
		if (!SpoutLimits::FrameBytes(Width, Height, Format, Bytes)) return nullptr;
		TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> Reservation = FSpoutResourceReservation::TryReserve(Bytes);
		if (!Reservation)
		{
			if (Receiver.OpenLogThrottle.ShouldLog()) UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout receiver '%s': the retained-memory budget has no room for the %ux%u frame the sRGB decode reads from; nothing is received until it has."),
				*Receiver.Name.ToString(), Width, Height);
			return nullptr;
		}
		// Shaped like the received texture (SpoutReceivedTexture.cpp): render-targetable, so the RHI tracks its state for
		// the upload, and shader-readable for the decode pass.
		const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("SpoutDecodeSource"), Width, Height, Format)
			.SetFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::RenderTargetable).SetInitialState(ERHIAccess::RTV);
		FTextureRHIRef Texture = SpoutEngineCompat::CreateTexture(RHICmdList, Desc);
		if (!Texture) return nullptr;
		RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::RTV, ERHIAccess::SRVMask));
		Receiver.Render().DecodeSource = Texture;
		Receiver.Render().DecodeSourceReservation = Reservation;
		return Receiver.Render().DecodeSource.GetReference();
	}

	static TAutoConsoleVariable<int32> CVarSpoutGPUReceiver(
		TEXT("r.Spout.GPUReceiver"),
		1,
		TEXT("Spout receiver path: 1 = GPU copy through shared slots (default), 0 = CPU readback."),
		ECVF_Default);

	bool QuerySenderInfo(const ANSICHAR* Utf8Name, unsigned int& OutWidth, unsigned int& OutHeight, HANDLE& OutHandle, unsigned long& OutFormat)
	{
		// Initialize every output before the call so a failed lookup cannot leave the caller
		// reading whatever the SDK did or did not write.
		OutWidth = 0;
		OutHeight = 0;
		OutHandle = nullptr;
		OutFormat = 0;

		if (Utf8Name == nullptr || Utf8Name[0] == '\0')
		{
			return false;
		}

		FSpoutD3DContext& Context = FSpoutD3DContext::Get();
		spoutSenderNames* SenderNames = Context.GetSenderNames();
		if (!SenderNames)
		{
			return false;
		}

		// Spout sender list is shared process-wide; guard with the mutex.
		FSpoutScopeLock SpoutLock(&Context.GetSpoutMutex());
		// The SDK opens, maps and closes the sender's info section on every call: most of a receive's game-thread
		// cost. Kept per call on purpose, because that section's existence is how every Spout process learns that a
		// sender is still there; holding it open would keep a departed sender alive for all of them.
		TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SenderInfoRead);
		return SenderNames->GetSenderInfo(Utf8Name, OutWidth, OutHeight, OutHandle, OutFormat);
	}

	bool UpdateSharedReceiverTexture(FSpoutReceiverEntry& Receiver, unsigned int Width, unsigned int Height, HANDLE SharedHandle, DXGI_FORMAT Format)
	{
		check(IsInRenderingThread());
		FSpoutScopeLock ReceiverLock(&Receiver.ResourceMutex);
		if (!Receiver.CanRetry(Width, Height, Format, SharedHandle)) return false;
		bool bFrameSyncOpen = Receiver.FrameSync.IsOpen();
		if (!bFrameSyncOpen)
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(Spout_ReceiverFrameSyncOpen);
			bFrameSyncOpen = Receiver.FrameSync.Open(Receiver.GetUtf8Name());
		}
		if (!bFrameSyncOpen)
		{
			Receiver.NativeFailure(E_FAIL);
			return false;
		}
		if (Receiver.Width == Width && Receiver.Height == Height && Receiver.SharedHandle == SharedHandle
			&& Receiver.SharedFormat == Format && Receiver.SharedTexture)
		{
			return true;
		}

		int64 FrameBytes = 0;
		if (!SpoutLimits::FrameBytes(Width, Height, SpoutFormatPolicy::ResolveReceiverFormat(Format).PixelFormat, FrameBytes)) return false;
		// Nothing of the receiver's own is allocated here: the shared texture is the sender's. The CPU readback path's
		// memory is reserved where its staging texture is made (GetSharedAndStaging); the GPU paths reserve what they
		// make themselves.

		// Open the shared DX11 texture from the external sender's handle. OpenSharedResource is a
		// device-level (free-threaded) call; holding ResourceMutex across it is acceptable because
		// this only happens on connect/resize/handle-change, not per frame.
		ComPtr<ID3D11Texture2D> NewSharedTexture;
		HRESULT hr = E_FAIL;
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(Spout_OpenSharedResource);
			// Opened on the native device, where every copy out of it runs.
			ID3D11Device* Device = FSpoutNativeDevice::Get().GetDevice();
			if (!Device) return false;
			hr = Device->OpenSharedResource(
				SharedHandle,
				IID_PPV_ARGS(NewSharedTexture.GetAddressOf())
			);
		}

		if (FAILED(hr) || !NewSharedTexture)
		{
			Receiver.NativeFailure(FAILED(hr) ? hr : E_FAIL);
			// A peer may resize or exit between metadata lookup and opening the handle.
			if (Receiver.OpenLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': shared texture unavailable (hr=0x%08x); receive will retry."), *Receiver.Name.ToString(), hr);
			}
			return false;
		}

		D3D11_TEXTURE2D_DESC NativeDesc = {};
		NewSharedTexture->GetDesc(&NativeDesc);
		const auto NativeFormat = SpoutFormatPolicy::ResolveReceiverFormat(NativeDesc.Format);
		const auto AdvertisedFormat = SpoutFormatPolicy::ResolveReceiverFormat(Format);
		if (NativeDesc.Width != Width || NativeDesc.Height != Height || NativeDesc.MipLevels != 1
			|| NativeDesc.ArraySize != 1 || NativeDesc.SampleDesc.Count != 1 || NativeDesc.SampleDesc.Quality != 0
			|| !NativeFormat.IsUsable() || NativeFormat.PixelFormat != AdvertisedFormat.PixelFormat)
		{
			Receiver.NativeFailure(E_INVALIDARG);
			if (Receiver.FormatLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': opened texture does not match the advertised size/format or single-mip/sample layout; frame rejected."), *Receiver.Name.ToString());
			}
			return false;
		}
		Receiver.NativeSuccess();
		Receiver.SharedFormat = Format;

		Receiver.Width = Width;
		Receiver.Height = Height;
		Receiver.SharedHandle = SharedHandle;
		// A new sender identity is a new generation: the asynchronous receive of the old one ends
		// here, its worker stopped, before anything of the new one is installed.
		Receiver.Render().Async.Reset();
		// Likewise the shared-slot receive of the old identity: retired with its outstanding GPU work, not dropped.
		Receiver.Render().SlotReceive.Reset();
		// SharedTexture is owned by this receiver; the sender owns the underlying resource.
		Receiver.SharedTexture = MoveTemp(NewSharedTexture);
		// Invalidate caches tied to previous geometry/handle.
		Receiver.StagingTexture.Reset();
		Receiver.StagingReservation.Reset();
		Receiver.Render().ReceivedFrame.SafeRelease();
		Receiver.Render().DestinationDeliveries.Empty();
		Receiver.NativeReservation.Reset();
		Receiver.FrameSync.RequestCurrentFrame();

		return true;
	}

	// CPU path: return shared + staging (creating/resizing the staging texture on demand).
	bool GetSharedAndStaging(FSpoutReceiverEntry& Receiver, ComPtr<ID3D11Texture2D>& OutShared, ComPtr<ID3D11Texture2D>& OutStaging, uint32& OutWidth, uint32& OutHeight)
	{
		FSpoutScopeLock ReceiverLock(&Receiver.ResourceMutex);
		if (!Receiver.SharedTexture)
		{
			return false;
		}

		OutWidth = Receiver.Width;
		OutHeight = Receiver.Height;
		OutShared = Receiver.SharedTexture;

		// Staging texture is CPU-readable for readback into a UE UTexture2D.
		bool bNeedsResize = false;
		if (!Receiver.StagingTexture)
		{
			bNeedsResize = true;
		}
		else
		{
			D3D11_TEXTURE2D_DESC Desc;
			Receiver.StagingTexture->GetDesc(&Desc);
			if (Desc.Width != Receiver.Width || Desc.Height != Receiver.Height)
			{
				bNeedsResize = true;
			}
		}

		if (bNeedsResize)
		{
			D3D11_TEXTURE2D_DESC Desc;
			Receiver.SharedTexture->GetDesc(&Desc);

			Desc.Usage = D3D11_USAGE_STAGING;
			Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			Desc.BindFlags = 0;
			Desc.MiscFlags = 0;
			Desc.SampleDesc.Count = 1;
			Desc.SampleDesc.Quality = 0;

			// The CPU readback's own memory: the staging texture, the upload into Unreal's texture, and their overlap.
			int64 FrameBytes = 0;
			if (!SpoutLimits::FrameBytes(Desc.Width, Desc.Height, SpoutFormatPolicy::ResolveReceiverFormat(Desc.Format).PixelFormat, FrameBytes)) return false;
			Receiver.StagingTexture.Reset();
			Receiver.StagingReservation.Reset();
			TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> Reservation = FSpoutResourceReservation::TryReserve(FrameBytes * 3);
			if (!Reservation)
			{
				if (Receiver.OpenLogThrottle.ShouldLog()) UE_LOG(LogSpoutPlugin, Warning,
					TEXT("Spout receiver '%s': the retained-memory budget has no room for the CPU readback of the %ux%u frame; nothing is received until it has."),
					*Receiver.Name.ToString(), Desc.Width, Desc.Height);
				return false;
			}

			// Staging texture is owned by the receiver and recreated on size changes.
			ComPtr<ID3D11Texture2D> NewStaging;
			ID3D11Device* Device = FSpoutNativeDevice::Get().GetDevice();
			if (!Device) return false;
			HRESULT hr = Device->CreateTexture2D(&Desc, nullptr, NewStaging.GetAddressOf());
			if (FAILED(hr))
			{
				Receiver.NativeFailure(hr);
				if (Receiver.OpenLogThrottle.ShouldLog()) UE_LOG(LogSpoutPlugin, Warning, TEXT("Failed to create staging texture (hr=0x%08x)"), hr);
				return false;
			}

			Receiver.StagingTexture = MoveTemp(NewStaging);
			Receiver.StagingReservation = MoveTemp(Reservation);
		}

		OutStaging = Receiver.StagingTexture;
		return OutStaging != nullptr;
	}

	// Format classification for received frames comes from SpoutFormatPolicy, which is shared
	// with the sender path. A local switch that falls back to PF_B8G8R8A8 must be avoided here:
	// an external sender advertising a compressed, planar, depth or 32-bit float layout would
	// have its bytes copied into a BGRA8 destination and reinterpreted.

#if SPOUT_WITH_INSTRUMENT
	/** Measurement builds: starts one receive row. */
	void BeginReceiveRecord(SpoutInstrument::FRecord& Rec, FSpoutReceiverEntry& Receiver, TCHAR Kind)
	{
		if (Receiver.InstrumentId < 0) Receiver.InstrumentId = SpoutInstrument::RegisterStream(Receiver.Name, TEXT("R"));
		Rec.Kind = Kind;
		Rec.Stream = Receiver.InstrumentId;
		Rec.FrameRT = GFrameCounterRenderThread;
		Rec.Pending = Receiver.FrameSync.HasPendingFrame() ? 1 : 0;
		Rec.ReceivedBefore = Receiver.Render().ReceivedFrameNumber;
		Rec.TDetect = SpoutInstrument::Now();
	}

	/** Measurement builds: what the call left for the downstream deliveries, then the row is queued. */
	void FinishReceiveRecord(SpoutInstrument::FRecord& Rec, const FSpoutReceiverEntry& Receiver)
	{
		const FSpoutFrameSync::FNotificationStats Stats = Receiver.FrameSync.GetNotificationStats();
		Rec.ReceivedAfter = Receiver.Render().ReceivedFrameNumber;
		Rec.FrameRequests = Stats.CurrentFrameRequests;
		Rec.SyncOpens = Stats.Opens;
		SpoutInstrument::Push(Rec);
	}
#endif

	/**
	 * Async Receive, the default. bAsyncRequested is the session's own request, decided by the first
	 * accepted receive of this entry and carried by every render command of it; no process-wide setting is read.
	 * Returns false when this call is to use the synchronous path: the session did not ask for it, a precondition
	 * failed, or the stream's worker failed. For a session that did not ask nothing here is created.
	 *
	 * On this path the render thread takes no Spout access and waits for no GPU work. It takes the
	 * newest image the worker completed, when there is one, and queues its copy into the same
	 * Unreal texture the synchronous path fills. That copy is the delivery.
	 *
	 * What the call ends up using is recorded on the entry (bAsyncReceiveActive, and the reason when a session
	 * that asked for it runs synchronously), so the status never reports a requested mode as the effective one.
	 *
	 * bGPUPath is r.Spout.GPUReceiver as the call read it. At 0 that setting selects the CPU readback path for every
	 * receiver, so a session that asked for Async Receive steps aside meanwhile: no worker is kept, the stream uses
	 * the CPU path, and the note says why. At 1 again, the next call starts a worker.
	 */
	bool ReceiveOnRenderThread_Async(FSpoutReceiverEntry& Receiver, bool bAsyncRequested, bool bGPUPath, FRHITexture* Destination, EPixelFormat PixelFormat, bool bDecodeSrgb, FRHICommandListImmediate& RHICmdList)
	{
		check(IsInRenderingThread());
		if (bAsyncRequested && !bGPUPath)
		{
			if (!Receiver.Render().bAsyncDeferredToCpuPath)
			{
				Receiver.Render().bAsyncDeferredToCpuPath = true;
				if (Receiver.Render().Async && Receiver.Render().Async->HasFailed())
				{
					// The worker failed before the setting changed: say so before it is let go below.
					UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': Async Receive stopped (%s); the stream uses the synchronous path."),
						*Receiver.Name.ToString(), *Receiver.Render().Async->GetFailure());
				}
				// A refusal or a failure recorded before is looked at again once the setting is back at 1, so that the
				// note then gives the reason that holds at that time, not this one.
				Receiver.Render().AsyncRefusedFor = FSpoutAsyncStream::FIdentity();
				Receiver.SetAsyncReceiveNote(TEXT("Async Receive is not used while r.Spout.GPUReceiver is 0: the stream uses the CPU readback path."));
				UE_LOG(LogSpoutPlugin, Log, TEXT("Spout receiver '%s': r.Spout.GPUReceiver is 0, so this Async Receive session uses the CPU readback path until it is 1 again."),
					*Receiver.Name.ToString());
			}
			bAsyncRequested = false;
		}
		else if (bAsyncRequested && Receiver.Render().bAsyncDeferredToCpuPath)
		{
			// Back from the CPU path. The identity is tried again (below): a new worker clears the note, and a refusal
			// (an unsupported format, an unavailable device) logs and records its own reason.
			Receiver.Render().bAsyncDeferredToCpuPath = false;
		}
		if (!bAsyncRequested)
		{
			if (Receiver.Render().Async)
			{
				// Reached while r.Spout.GPUReceiver is 0 (above); otherwise not reachable while the mode is fixed per
				// entry, and kept so that an entry that is not asking can never keep a worker. Back to the synchronous
				// path, from the current image.
				Receiver.Render().Async.Reset();
				Receiver.FrameSync.RequestCurrentFrame();
			}
			Receiver.bAsyncReceiveActive.store(false);
			return false;
		}
		FSpoutAsyncStream::FIdentity Identity;
		{
			FSpoutScopeLock ReceiverLock(&Receiver.ResourceMutex);
			Identity.SharedHandle = Receiver.SharedHandle;
			Identity.Width = Receiver.Width;
			Identity.Height = Receiver.Height;
			Identity.Format = Receiver.SharedFormat;
		}
		if (Receiver.Render().Async && (Receiver.Render().Async->HasFailed() || Receiver.Render().Async->GetIdentity() != Identity || Receiver.Render().Async->DecodesSrgb() != bDecodeSrgb))
		{
			if (Receiver.Render().Async->HasFailed())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': Async Receive stopped (%s); the stream uses the synchronous path."),
					*Receiver.Name.ToString(), *Receiver.Render().Async->GetFailure());
				Receiver.SetAsyncReceiveNote(FString::Printf(TEXT("Async Receive stopped: %s"), *Receiver.Render().Async->GetFailure()));
				Receiver.Render().AsyncRefusedFor = Identity;
			}
			Receiver.Render().Async.Reset();
			Receiver.bAsyncReceiveActive.store(false);
			Receiver.FrameSync.RequestCurrentFrame();
		}
		if (!Receiver.Render().Async)
		{
			if (Receiver.Render().AsyncRefusedFor == Identity)
			{
				return false; // refused once for this identity: no retry on every frame, the reason is already recorded
			}
			// Measurement builds: the id the worker's rows carry. -1 otherwise, and then unused.
			int32 MeasurementStream = -1;
			SPOUT_INSTRUMENT(
				if (Receiver.InstrumentId < 0) Receiver.InstrumentId = SpoutInstrument::RegisterStream(Receiver.Name, TEXT("R"));
				MeasurementStream = Receiver.InstrumentId;
			)
			FString Why;
			Receiver.Render().Async = FSpoutAsyncStream::Create(Receiver.Name, MeasurementStream, Receiver.FrameSync, Identity, PixelFormat, bDecodeSrgb, Why);
			if (!Receiver.Render().Async)
			{
				Receiver.Render().AsyncRefusedFor = Identity;
				Receiver.bAsyncReceiveActive.store(false);
				Receiver.SetAsyncReceiveNote(FString::Printf(TEXT("Async Receive is not available for this sender: %s."), *Why));
				// Async Receive takes every format the receiver can open, so a format refusal is already reported by the
				// receive itself and is only noted here; any other refusal is a failure worth a warning.
				if (FSpoutAsyncStream::SupportsFormat(Identity.Format))
				{
					UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': Async Receive was requested but is not used (%s); the stream uses the synchronous receive."),
						*Receiver.Name.ToString(), *Why);
				}
				else
				{
					UE_LOG(LogSpoutPlugin, Log, TEXT("Spout receiver '%s': Async Receive is not used because %s; the stream uses the synchronous receive."),
						*Receiver.Name.ToString(), *Why);
				}
				return false;
			}
			Receiver.SetAsyncReceiveNote(FString());
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout receiver '%s': Async Receive started (worker generation %llu)."),
				*Receiver.Name.ToString(), Receiver.Render().Async->GetGeneration());
		}
		Receiver.bAsyncReceiveActive.store(true);
		if (Receiver.Render().Async->ConsumeOnRenderThread(RHICmdList, Destination, Receiver.Render().ReceivedFrameNumber))
		{
			++Receiver.Render().ReceivedFrameNumber;
			Receiver.AsyncDeliveredFrames.fetch_add(1); // the status's count only
		}
		return true;
	}

	/**
	 * The synchronous GPU receive on the shared-slot path (SpoutSharedSlot.h). Nothing of Unreal's is opened on
	 * another device: the peer's texture is only ever touched by the native D3D11 device.
	 *
	 * The contract the CPU readback below follows too: one read of the sender's notification before any lock or access;
	 * the copy under the peer's access; the frame completed only once the copy finished, while access is still held;
	 * the received-frame number moved only on a delivered completion.
	 * What differs is where the copy goes. The native device copies the peer's texture into a plugin-owned slot and
	 * the render thread waits, bounded, for that copy only. Then Unreal's queue is given the copy slot -> destination,
	 * ordered behind the slot's written fence, and signals the read fence after it. A slot is written again only
	 * once its read finished. A copy that timed out is never published; its frame stays pending.
	 *
	 * Only the primary destination is filled here: the caller passes no render target, and fills output render
	 * targets from the delivered frame with RHI copies.
	 */
	void ReceiveOnRenderThread_SharedSlot(
		TSharedPtr<FSpoutReceiverEntry> Receiver,
		TRefCountPtr<FRHITexture> DestTextureRHI,
		FRHICommandListImmediate& RHICmdList,
		bool bDecodeSrgb,
		EPixelFormat StreamPixelFormat)
	{
		if (!DestTextureRHI.IsValid())
		{
			return;
		}
		FSpoutGpuRetirement::Get().Poll();

		FSpoutSlotReceive::FIdentity Identity;
		{
			FSpoutScopeLock ReceiverLock(&Receiver->ResourceMutex);
			if (!Receiver->SharedTexture)
			{
				return;
			}
			Identity.SharedHandle = Receiver->SharedHandle;
			Identity.Width = Receiver->Width;
			Identity.Height = Receiver->Height;
			Identity.Format = Receiver->SharedFormat;
		}
		if (Receiver->Render().SlotReceive && (Receiver->Render().SlotReceive->GetIdentity() != Identity || Receiver->Render().SlotReceive->IsShaderReadable() != bDecodeSrgb))
		{
			// Retired with its outstanding work, never dropped.
			Receiver->Render().SlotReceive.Reset();
		}
		if (!Receiver->Render().SlotReceive)
		{
			if (Receiver->Render().SlotReceiveRefusedFor == Identity)
			{
				return;
			}
			FString Why;
			// The slots hold the frame as the sender published it; a decoding session reads them in a shader.
			Receiver->Render().SlotReceive = FSpoutSlotReceive::Create(Receiver->Name, Identity, StreamPixelFormat, bDecodeSrgb, Why);
			if (!Receiver->Render().SlotReceive)
			{
				Receiver->Render().SlotReceiveRefusedFor = Identity;
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': the shared-slot receive could not start for this sender identity (%s). Nothing is received until the sender's size, format or handle changes."),
					*Receiver->Name.ToString(), *Why);
				return;
			}
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout receiver '%s': receiving through the shared-slot path (%ux%u, generation %llu)."),
				*Receiver->Name.ToString(), Identity.Width, Identity.Height, Receiver->Render().SlotReceive->GetGeneration());
		}
		FSpoutSlotReceive& Slots = *Receiver->Render().SlotReceive;
		if (Slots.HasFailed())
		{
			// Stopped for this identity (logged once when it stopped). Its objects are retired when the identity changes.
			return;
		}

		SPOUT_INSTRUMENT(
			const bool bInstrument = SpoutInstrument::IsEnabled();
			SpoutInstrument::FRecord Rec;
			if (bInstrument)
			{
				BeginReceiveRecord(Rec, *Receiver, TEXT('R'));
				Rec.CompletionPath = 1;
				Rec.CompletionStage = 1;
				Rec.Generation = static_cast<int64>(Slots.GetGeneration());
				Slots.ObserveDestination(Rec.Stream);
			}
		)
		// The attempt's one read. Nothing new, and nothing still pending: the whole receive is skipped.
		const bool bTransfer = Receiver->FrameSync.ConsumeNewFrame();
		SPOUT_INSTRUMENT(
			if (bInstrument)
			{
				Rec.NewFrame = bTransfer ? 1 : 0;
				Rec.SenderFrame = Receiver->FrameSync.GetLastObservedSenderFrame();
			}
		)
		if (!bTransfer)
		{
			SPOUT_INSTRUMENT(if (bInstrument) { Rec.TRestore = SpoutInstrument::Now(); FinishReceiveRecord(Rec, *Receiver); })
			return;
		}
		SPOUT_INSTRUMENT(ON_SCOPE_EXIT { if (bInstrument) FinishReceiveRecord(Rec, *Receiver); };)

		// No slot whose last read finished: the frame stays pending and is taken on a later call.
		const int32 Slot = Slots.BeginWrite();
		if (Slot < 0)
		{
			SPOUT_INSTRUMENT(if (bInstrument) Rec.TRestore = SpoutInstrument::Now();)
			return;
		}

		const SpoutRHIState::FCopyBracket TextureBracket =
			SpoutRHIState::GetCopyBracket(SpoutRHIState::EResourceRole::ReceiverTexture);
		{
			// The peer's cross-process access, at most r.Spout.AccessWaitMs to take; a failed wait leaves the frame
			// pending. Once taken it is held until the copy is proven finished (or the native device is removed), even
			// when the copy is late and its frame discarded: the peer may not write while the read still runs.
			SPOUT_INSTRUMENT(if (bInstrument) Rec.TAccess0 = SpoutInstrument::Now();)
			FSpoutTextureAccessScope Access(Receiver->FrameSync, Slots.GetNativeSource());
			SPOUT_INSTRUMENT(if (bInstrument) { Rec.TAcquire = SpoutInstrument::Now(); Rec.Acquired = Access.IsAcquired() ? 1 : 0; })
			if (!Access.IsAcquired())
			{
				Slots.Abandon(Slot, SpoutAsync::EAbandon::AccessRefused);
				if (Receiver->AccessLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning,
						TEXT("Spout receiver '%s': shared-texture access was unavailable because a peer (the sender or another receiver) still held it after waiting up to %u ms (r.Spout.AccessWaitMs), ")
						TEXT("so this frame was not read yet. The frame stays pending and is read on a later frame."),
						*Receiver->Name.ToString(), SpoutLimits::AccessWaitMs());
				}
			}
			else
			{
				uint64 WrittenValue = 0;
				const ESpoutSlotCopy CopyResult = Slots.CopyAndWait(Slot, WrittenValue);
				SPOUT_INSTRUMENT(if (bInstrument) { Rec.TCopyRec = SpoutInstrument::Now(); Rec.TGpuDone = Rec.TCopyRec; Rec.Hr = static_cast<int32>(CopyResult); })
				if (CopyResult == ESpoutSlotCopy::Completed)
				{
					// The frame is complete in the slot and access is still held. Its copy into the destination is
					// queued now; only when that was queued does the frame stop being pending.
					if (Slots.PublishAndConsume(Slot, WrittenValue, RHICmdList, DestTextureRHI, TextureBracket.EntryBefore, TextureBracket.ExitAfter, bDecodeSrgb))
					{
						const bool bDelivered = Receiver->FrameSync.CompleteTransfer();
						SPOUT_INSTRUMENT(if (bInstrument) { Rec.Completed = 1; Rec.Delivered = bDelivered ? 1 : 0; Rec.ReadValue = static_cast<int64>(Slots.GetInstrumentReadValue()); Rec.WrittenValue = static_cast<int64>(WrittenValue); })
						if (bDelivered)
						{
							++Receiver->Render().ReceivedFrameNumber;
							++Receiver->SlotTransfers;
						}
					}
				}
				else
				{
					// Late, failed or removed: never published, and the frame stays pending. CopyAndWait has already
					// waited until the copy was proven finished (or the device removed), so access is given back after it.
					Slots.Abandon(Slot, CopyResult == ESpoutSlotCopy::Late ? SpoutAsync::EAbandon::CompletionTimeout
						: (CopyResult == ESpoutSlotCopy::NotStarted ? SpoutAsync::EAbandon::Cancelled : SpoutAsync::EAbandon::CopyFailed));
				}
			}
		}
		// Access has been given back. A keyed texture's release reaches the sender when the native context is flushed.
		if (Slots.IsKeyedSource())
		{
			Slots.FlushKeyedRelease();
		}
		SPOUT_INSTRUMENT(if (bInstrument) { Rec.TRelease = SpoutInstrument::Now(); Rec.TRestore = Rec.TRelease; })
	}

	// CPU fallback path. Copy into a STAGING texture, Map, issue
	// RHIUpdateTexture2D straight from the mapped pointer (no intermediate TArray copy),
	// defer Unmap until after the update returns.
	void ReceiveOnRenderThread_CPU(
		TSharedPtr<FSpoutReceiverEntry> Receiver,
		TRefCountPtr<FRHITexture> DestTextureRHI,
		FRHICommandListImmediate& RHICmdList,
		bool& bUploaded)
	{
		bUploaded = false;
		if (!DestTextureRHI.IsValid())
		{
			return;
		}

		ComPtr<ID3D11Texture2D> SharedTexture;
		ComPtr<ID3D11Texture2D> StagingTexture;
		uint32 LocalWidth = 0;
		uint32 LocalHeight = 0;

		// Same rule as the GPU path: no new frame means the staging copy, the map and the
		// texture update are all skipped. The same one read as the GPU path, taken before any
		// lock or access.
		SPOUT_INSTRUMENT(
			const bool bInstrument = SpoutInstrument::IsEnabled();
			SpoutInstrument::FRecord Rec;
			if (bInstrument) BeginReceiveRecord(Rec, *Receiver, TEXT('C'));
			ON_SCOPE_EXIT
			{
				if (bInstrument)
				{
					Rec.TRestore = SpoutInstrument::Now();
					FinishReceiveRecord(Rec, *Receiver);
				}
			};
		)
		const bool bTransfer = Receiver->FrameSync.ConsumeNewFrame();
		SPOUT_INSTRUMENT(
			if (bInstrument)
			{
				Rec.NewFrame = bTransfer ? 1 : 0;
				Rec.SenderFrame = Receiver->FrameSync.GetLastObservedSenderFrame();
			}
		)
		if (!bTransfer)
		{
			return;
		}

		if (!GetSharedAndStaging(*Receiver, SharedTexture, StagingTexture, LocalWidth, LocalHeight))
		{
			return;
		}

		// The native device the staging texture was created on; the asynchronous workers share its context.
		FSpoutMutex& ContextMutex = FSpoutNativeDevice::Get().GetContextMutex();
		ID3D11DeviceContext* ImmediateContext = FSpoutNativeDevice::Get().GetContext();
		if (!ImmediateContext || !SharedTexture || !StagingTexture)
		{
			return;
		}
		{
			FSpoutScopeLock Lock(&ContextMutex);
			if (!Receiver->CpuCompletion.Prepare(ImmediateContext)) return;
		}

		{
			// Hold access until the GPU has finished reading the shared texture into
			// staging. Mapping and UE upload happen afterwards using only local data. A keyed
			// release is submitted right after it is recorded, as on the GPU path.
			D3D11_TEXTURE2D_DESC SharedDesc = {};
			SharedTexture->GetDesc(&SharedDesc);
			const bool bKeyedShared = (SharedDesc.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) != 0;
			ON_SCOPE_EXIT { if (bKeyedShared) { FSpoutScopeLock Lock(&ContextMutex); ImmediateContext->Flush(); } };
			SPOUT_INSTRUMENT(if (bInstrument) Rec.TAccess0 = SpoutInstrument::Now();)
			FSpoutTextureAccessScope Access(Receiver->FrameSync, SharedTexture.Get());
			SPOUT_INSTRUMENT(if (bInstrument) { Rec.TAcquire = SpoutInstrument::Now(); Rec.Acquired = Access.IsAcquired() ? 1 : 0; })
			if (!Access.IsAcquired())
			{
				if (Receiver->AccessLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning,
						TEXT("Spout receiver '%s': shared-texture access was unavailable on the CPU path because a peer (the sender or another receiver) still held it after waiting up to %u ms (r.Spout.AccessWaitMs), so this frame was not read yet."),
						*Receiver->Name.ToString(), SpoutLimits::AccessWaitMs());
				}
				return;
			}

			// A Flush alone submits asynchronously and cannot hand ownership back safely.
			// Match the worker's lock order: peer access, then the native context. Never
			// hold that context while attempting to acquire access another user may hold.
			FSpoutScopeLock CopyLock(&ContextMutex);
			ImmediateContext->CopyResource(StagingTexture.Get(), SharedTexture.Get());
			SPOUT_INSTRUMENT(if (bInstrument) Rec.TCopyRec = SpoutInstrument::Now();)
			const HRESULT StagingResult = Receiver->CpuCompletion.Wait(ImmediateContext);
			SPOUT_INSTRUMENT(if (bInstrument) { Rec.TGpuDone = SpoutInstrument::Now(); Rec.Hr = static_cast<int32>(StagingResult); })
			if (FAILED(StagingResult))
			{
				return;
			}
		}
		SPOUT_INSTRUMENT(if (bInstrument) Rec.TRelease = SpoutInstrument::Now();)

		FSpoutScopeLock MapLock(&ContextMutex);
		D3D11_MAPPED_SUBRESOURCE Mapped = {};
		HRESULT MapResult;
#if SPOUT_WITH_TESTS
		if (GFailNextCpuReadback.Exchange(false)) MapResult = E_FAIL;
		else
#endif
		MapResult = ImmediateContext->Map(StagingTexture.Get(), 0, D3D11_MAP_READ, 0, &Mapped);
		if (SUCCEEDED(MapResult))
		{
			Receiver->LastNativeError.store(0);
			// FRHIComputeCommandList::UpdateTexture2D copies SourceData synchronously inside
			// the call, so Mapped.pData only needs to stay valid until both update calls return.
			const uint8* const SourceData = static_cast<const uint8*>(Mapped.pData);
			const FUpdateTextureRegion2D UpdateRegion(0, 0, 0, 0, LocalWidth, LocalHeight);

			// Use the command-list form: the global RHIUpdateTexture2D with an implied
			// immediate command list is deprecated in UE 5.8 and removed after it.
			RHICmdList.UpdateTexture2D(
				DestTextureRHI,
				0,
				UpdateRegion,
				Mapped.RowPitch,
				SourceData
			);

			ImmediateContext->Unmap(StagingTexture.Get(), 0);
			bUploaded = true;
			// The completion point of the CPU path: the staging copy finished under access, access
			// was released, and the map and the upload succeeded. A publication made after this
			// attempt's read is not consumed by this: the next read reports it.
			const bool bDelivered = Receiver->FrameSync.CompleteTransfer();
			SPOUT_INSTRUMENT(if (bInstrument) { Rec.Completed = 1; Rec.Delivered = bDelivered ? 1 : 0; })
			if (bDelivered)
			{
				++Receiver->Render().ReceivedFrameNumber;
			}
		}
		else
		{
			++Receiver->NativeFailures; Receiver->LastNativeError.store(static_cast<int64>(MapResult));
			if (Receiver->OpenLogThrottle.ShouldLog()) UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': CPU readback failed (hr=0x%08x); the frame remains pending for retry."), *Receiver->Name.ToString(), MapResult);
		}
	}
}

#if SPOUT_WITH_TESTS
void SpoutReceiverInternal::FailNextCpuReadbackForTests() { GFailNextCpuReadback.Store(true); }
#endif

UMaterialInstanceDynamic* SpoutReceiverInternal::ResolveConsumerMaterial(
	FSpoutReceiverOwnership& Ownership,
	FName ReceiverName,
	UMaterialInstanceDynamic* CallerMaterial,
	UMaterialInterface* InputMaterial,
	bool& bOutPluginCreated)
{
	// A caller that already holds a material keeps it. There is deliberately NO fall back to "some
	// material already tracked for this receiver name": with two consumers of one name it would hand
	// the second consumer the FIRST consumer's instance and silently ignore its InputMaterial.
	UMaterialInstanceDynamic* Material = CallerMaterial;

	// Asked of the tracker rather than inferred here, so a material created by an earlier call is
	// still recognised as plugin-created on every later call.
	bOutPluginCreated = Ownership.OwnsMaterial(ReceiverName, Material);

	if (!Material && InputMaterial)
	{
		// Use the transient package as outer so the MID has a valid owning UObject graph and is not
		// at risk of being collected between creation and first sampling.
		Material = UMaterialInstanceDynamic::Create(InputMaterial, GetTransientPackage());
		bOutPluginCreated = Material != nullptr;
	}

	return Material;
}

bool FSpoutReceiver::Receive(const FName SpoutName, UMaterialInterface* InputMaterial, FName TextureParameterName, UMaterialInstanceDynamic*& OutMat, UTexture2D*& OutTexture, UTextureRenderTarget2D* OptionalOutputRenderTarget, ESpoutColorSpace ColorSpace, bool bAsyncReceive,
	const UObject* ManagedConsumer, ESpoutReceiveResult* OutResult, ESpoutReceiveAlpha Alpha)
{
	check(IsInGameThread());
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_Receive);
	// Every refusal below reports its reason to a caller that asked for it (the placeable receiver actor's status), and
	// is kept as the name's last result for Get Spout Receiver Session Info. Accepted unless a refusal follows.
	const auto Refuse = [OutResult, SpoutName](ESpoutReceiveResult Result)
	{
		if (OutResult) *OutResult = Result;
		NoteLastResult(SpoutName, Result);
		return false;
	};
	if (OutResult) *OutResult = ESpoutReceiveResult::Accepted;
	NoteLastResult(SpoutName, ESpoutReceiveResult::Accepted);
	// Validate the requested name before touching the interop context. An invalid name can never
	// resolve to a sender, so there is nothing to initialize for it.
	TArray<ANSICHAR> Utf8Name;
	const SpoutValidation::EResult NameResult = SpoutValidation::ValidateName(SpoutName, &Utf8Name);
	if (NameResult != SpoutValidation::EResult::Ok)
	{
		static FSpoutLogThrottle NameLogThrottle(5.0);
		if (NameLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("SpoutReceiver: rejected sender name '%s' (%s)."),
				*SpoutName.ToString(),
				SpoutValidation::ToString(NameResult));
		}
		return Refuse(ESpoutReceiveResult::InvalidName);
	}
	// The world this receiver belongs to (the actor's when an actor asks), so the end of Play closes only its own
	// world's streams.
	USpoutSubsystem::NoteStreamUse(SpoutName, ESpoutType::Receiver, ManagedConsumer);

	FSpoutD3DContext& Context = FSpoutD3DContext::Get();
	if (!FSpoutSession::Get().IsRunning()) return Refuse(ESpoutReceiveResult::Unavailable);
	Context.InitializeIfNeeded();

	if (!Context.GetSenderNames() || !Context.GetInteropDevice())
	{
		return Refuse(ESpoutReceiveResult::Unavailable);
	}

	unsigned int W = 0;
	unsigned int H = 0;
	HANDLE SharedHandle = nullptr;
	unsigned long Format = 0;
	if (!FSpoutSession::Get().IsRunning())
	{
		return Refuse(ESpoutReceiveResult::Unavailable);
	}
	if (!QuerySenderInfo(Utf8Name.GetData(), W, H, SharedHandle, Format))
	{
		return Refuse(ESpoutReceiveResult::NoSender);
	}

	// Everything above came from another process through shared memory. Validate the whole set
	// before opening a shared resource or allocating a destination texture for it: dimensions are
	// widened to int64 first so a 4-billion uint32 stays large rather than wrapping to a plausible
	// negative, and an unsupported or unknown format is refused instead of being reinterpreted.
	const SpoutValidation::EResult MetadataResult = SpoutValidation::ValidateExternalSenderMetadata(
		static_cast<int64>(W),
		static_cast<int64>(H),
		SharedHandle,
		static_cast<uint32>(Format));
	if (MetadataResult != SpoutValidation::EResult::Ok)
	{
		static FSpoutLogThrottle MetadataLogThrottle;
		if (MetadataLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout receiver '%s': sender metadata rejected (%s). Reported %ux%u, format %s, handle %s. ")
				TEXT("Supported formats are RGBA8, BGRA8, RGB10A2 and RGBA16F (including their typeless variants)."),
				*SpoutName.ToString(),
				SpoutValidation::ToString(MetadataResult),
				W,
				H,
				*SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Format)),
				SharedHandle ? TEXT("present") : TEXT("null"));
		}
		return Refuse(ESpoutReceiveResult::BadMetadata);
	}

	const SpoutFormatPolicy::FReceiverFormat ReceiverFormat = SpoutFormatPolicy::ResolveReceiverFormat(static_cast<uint32>(Format));
	// The frame as the sender published it. The received texture may differ (PixelFormat below).
	const EPixelFormat StreamPixelFormat = ReceiverFormat.PixelFormat;
	int64 StreamFrameBytes = 0;
	if (!SpoutLimits::FrameBytes(W, H, StreamPixelFormat, StreamFrameBytes)) return Refuse(ESpoutReceiveResult::FrameTooLarge);

	// One explicit colour-space contract, resolved here and nowhere else. Auto follows the
	// documented per-format convention; an explicit request is honoured where it is representable
	// and REFUSED where it is not, rather than being silently dropped. The interpretation's pixel
	// format and sRGB flag are the destination texture's identity in EnsureTransientTexture, so a
	// different setting gives a different texture instead of reinterpreting the existing one. sRGB
	// on a 10-bit frame is decoded by a shader into a linear 16-bit float texture.
	SpoutFormatPolicy::FReceiveInterpretation Interpretation;
	const SpoutFormatPolicy::EColorSpaceResult ColorSpaceResult =
		SpoutFormatPolicy::ResolveReceiverInterpretation(ReceiverFormat, ColorSpace, Interpretation);
	if (ColorSpaceResult != SpoutFormatPolicy::EColorSpaceResult::Ok)
	{
		static FSpoutLogThrottle ColorLogThrottle;
		if (ColorLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout receiver '%s': colour space %s cannot be applied to %s (%s). ")
				TEXT("sRGB decoding exists for the 8-bit and 10-bit formats; 16-bit float frames are linear. ")
				TEXT("Set Color Space to Auto or Linear."),
				*SpoutName.ToString(),
				SpoutFormatPolicy::ToString(ColorSpace),
				*SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Format)),
				SpoutFormatPolicy::ToString(ColorSpaceResult));
		}
		return Refuse(ESpoutReceiveResult::ColorSpaceUnsupported);
	}
	// The received texture's format (and an output render target's), its sRGB flag, and whether it is decoded.
	const EPixelFormat PixelFormat = Interpretation.TexturePixelFormat;
	const bool bSRGB = Interpretation.bSRGB;
	const bool bDecodeSrgb = Interpretation.Decode == SpoutFormatPolicy::EReceiveDecode::SrgbToLinear;
	int64 FrameBytes = 0;
	if (!SpoutLimits::FrameBytes(W, H, PixelFormat, FrameBytes)) return Refuse(ESpoutReceiveResult::FrameTooLarge);

	// Discovery failures above retain no stream/native records. Once metadata is valid,
	// the explicit close/session lifecycle owns this connected name.
	// A texture on another graphics card cannot be opened here and would only ever show black: say so instead.
	const SpoutGpu::FSenderGpu SenderGpu = SpoutGpu::Locate(SpoutName, SharedHandle);
	if (SenderGpu.Where == ESpoutSenderGpu::Other)
	{
		// Once per sender texture: the refusal itself repeats on every attempt, the warning does not.
		if (SpoutGpu::TakeOtherGpuReport(SpoutName))
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout receiver '%s': the sender's texture is on another graphics card (%s), and Unreal renders on %s. Spout shares textures on one GPU only: ")
				TEXT("run the sending application on the same GPU (Windows Settings > System > Display > Graphics), or connect the displays to it."),
				*SpoutName.ToString(), *SenderGpu.AdapterName, *SpoutGpu::UnrealAdapterName());
		}
		return Refuse(ESpoutReceiveResult::OtherGpu);
	}

	const FSpoutStreamToken Token = FSpoutSession::Get().OpenStream(SpoutName, ESpoutType::Receiver);
	if (!Token.IsSet()) return Refuse(ESpoutReceiveResult::Busy);
	const auto QueuedWork = FSpoutSession::Get().TryQueue(Token);
	if (!QueuedWork)
	{
		if (FSpoutSession::Get().IsStreamQueueFull(Token))
		{
			// Each consumer of a stream queues one receive per frame, so this is the limit on consumers of one stream.
			static FSpoutLogThrottle QueueFullLogThrottle(10.0);
			if (QueueFullLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Log,
					TEXT("Spout receiver '%s': a receive call was refused because %d calls on this stream are already queued in this frame (r.Spout.MaxPendingPerStream). ")
					TEXT("Each consumer of a stream makes one call: raise the limit for more consumers (Project Settings > Plugins > Spout)."),
					*SpoutName.ToString(), SpoutLimits::MaxPendingPerStream());
			}
			return Refuse(ESpoutReceiveResult::StreamQueueFull);
		}
		return Refuse(ESpoutReceiveResult::Busy);
	}
	TSharedPtr<FSpoutReceiverEntry> Receiver;
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(Spout_ReceiveFindOrAddEntry);
		Receiver = FSpoutStreamRegistry::Get().FindOrAddReceiver(SpoutName);
	}
	if (!Receiver || !Receiver->HasValidName()) return Refuse(ESpoutReceiveResult::InvalidName);

	// One session per name has one receive mode. The first accepted call fixed it; a call asking for the other mode
	// is refused here, before any reservation, output, material or queued work is touched, so the session and every
	// other consumer stay exactly as they were. It is neither switched behind them nor reopened, and a conflicting
	// caller does not win by calling last or more often.
	if (Receiver->Game().bReceiveModeEstablished && Receiver->Game().bAsyncReceiveRequested != bAsyncReceive)
	{
		if (Receiver->Game().ReceiveModeLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout receiver '%s': refused a receive asking for %s, because the open receiver for this name uses %s. ")
				TEXT("Every consumer of one Spout name shares one receiver and one receive mode, fixed when it opened. ")
				TEXT("Use the same Async Receive setting for every consumer of the name, or Close Receiver and receive again to change it."),
				*SpoutName.ToString(),
				bAsyncReceive ? TEXT("Async Receive") : TEXT("the synchronous receive"),
				Receiver->Game().bAsyncReceiveRequested ? TEXT("Async Receive") : TEXT("the synchronous receive"));
		}
		return Refuse(ESpoutReceiveResult::ModeConflict);
	}

	// One session has one colour interpretation, the one its first accepted receive asked for, applied to the sender's
	// current format. A request that interprets that format differently is refused here, before anything is touched, so
	// the session never alternates between a decoded and an undecoded texture. Requests that resolve the same way (Auto
	// and Linear on a 10-bit sender) are compatible. When the established request cannot be applied to the sender's new
	// format, the session takes this request's.
	bool bEstablishColorSpace = !Receiver->Game().bColorSpaceEstablished;
	if (Receiver->Game().bColorSpaceEstablished && Receiver->Game().EstablishedColorSpace != ColorSpace)
	{
		SpoutFormatPolicy::FReceiveInterpretation Established;
		if (SpoutFormatPolicy::ResolveReceiverInterpretation(ReceiverFormat, Receiver->Game().EstablishedColorSpace, Established) == SpoutFormatPolicy::EColorSpaceResult::Ok)
		{
			if (Established != Interpretation)
			{
				if (Receiver->FormatLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning,
						TEXT("Spout receiver '%s': refused a receive asking for Color Space %s, because the open receiver for this name uses %s, which reads %s differently. ")
						TEXT("Every consumer of one Spout name shares one received texture. Use the same Color Space for every consumer of the name, or Close Receiver and receive again to change it."),
						*SpoutName.ToString(), SpoutFormatPolicy::ToString(ColorSpace), SpoutFormatPolicy::ToString(Receiver->Game().EstablishedColorSpace),
						*SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Format)));
				}
				return Refuse(ESpoutReceiveResult::ColorConflict);
			}
		}
		else
		{
			bEstablishColorSpace = true;
		}
	}

	// One session has one alpha option, the one its first accepted receive asked for: every consumer of the name shares
	// one received texture, whose alpha the option rewrites.
	if (Receiver->Game().bAlphaEstablished && Receiver->Game().EstablishedAlpha != Alpha)
	{
		if (Receiver->FormatLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout receiver '%s': refused a receive asking for Alpha %s, because the open receiver for this name uses %s. ")
				TEXT("Every consumer of one Spout name shares one received texture. Use the same Alpha for every consumer of the name, or Close Receiver and receive again to change it."),
				*SpoutName.ToString(), *UEnum::GetDisplayValueAsText(Alpha).ToString(), *UEnum::GetDisplayValueAsText(Receiver->Game().EstablishedAlpha).ToString());
		}
		return Refuse(ESpoutReceiveResult::AlphaConflict);
	}

	// The destination is whatever this plugin owns for this receiver name, not whatever the caller
	// happened to pass in. Ownership decides which object the receive path writes into and which
	// object the close path may release; a caller variable is an output rather than the authority.
	FSpoutReceiverOwnership& Ownership = FSpoutReceiverOwnership::Get();

	const FName ParamName = TextureParameterName.IsNone() ? FName("SpoutTexture") : TextureParameterName;
	if ((OutMat || InputMaterial) && !Ownership.HasMaterialBinding(SpoutName, OutMat, ParamName)
		&& Ownership.NumMaterialBindings(SpoutName) >= SpoutLimits::MaxConsumers()) return Refuse(ESpoutReceiveResult::ConsumerLimit);
	for (auto It = Receiver->Game().OutputReservations.CreateIterator(); It; ++It)
		if (!It.Key().IsValid()) It.RemoveCurrent();
	for (auto It = Receiver->Game().OutputTargetUsers.CreateIterator(); It; ++It)
		if (!It.Key().IsValid()) It.RemoveCurrent();
	TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> PreviousOutputReservation;
	if (OptionalOutputRenderTarget && OptionalOutputRenderTarget->GetFormat() == PixelFormat && !OptionalOutputRenderTarget->bAutoGenerateMips)
	{
		const TWeakObjectPtr<UObject> Key(OptionalOutputRenderTarget);
		auto* Existing = Receiver->Game().OutputReservations.Find(Key);
		if (!Existing && Receiver->Game().OutputReservations.Num() >= SpoutLimits::MaxConsumers()) return Refuse(ESpoutReceiveResult::ConsumerLimit);
		if (!Existing || (*Existing)->GetBytes() != FrameBytes * 2)
		{
			const auto Reservation = FSpoutResourceReservation::TryReserve(FrameBytes * 2);
			if (!Reservation) return Refuse(ESpoutReceiveResult::ConsumerLimit);
			if (Existing) PreviousOutputReservation = *Existing;
			Receiver->Game().OutputReservations.Add(Key, Reservation);
		}
	}
	UTexture2D* ReceivedTexture = Ownership.FindTexture(SpoutName);
	// One shared texture has one interpretation. Do not churn it when consumers disagree.
	if (ReceivedTexture && ReceivedTexture->GetPixelFormat() == PixelFormat && (ReceivedTexture->SRGB != 0) != bSRGB)
	{
		if (Receiver->FormatLogThrottle.ShouldLog())
			UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': conflicting color space for an open session; use the established color space or close the session first."), *SpoutName.ToString());
		return Refuse(ESpoutReceiveResult::ColorConflict);
	}
	bool bReplacedOutput = false;
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(Spout_ReceiveEnsureOutput);
		bReplacedOutput = SpoutTextureUtils::EnsureTransientTexture(ReceivedTexture, static_cast<int32>(W), static_cast<int32>(H), PixelFormat, bSRGB);
	}
	if (bReplacedOutput)
	{
		if (!ReceivedTexture)
		{
			// Creation failed. Report it rather than queueing a copy with no destination; the
			// documented contract for a true return is that the destination texture exists.
			if (Receiver->OpenLogThrottle.ShouldLog()) UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout receiver '%s': could not create a %ux%u %s texture for the incoming frame."),
				*SpoutName.ToString(), W, H, GetPixelFormatString(PixelFormat));
			return Refuse(ESpoutReceiveResult::TextureFailed);
		}

		// Adopting the replacement is also what drops the previous one: it loses this reference and
		// is collected once the caller's copy and any in-flight render command are gone. Nothing is
		// unrooted, released or garbage-marked by hand.
		Ownership.AdoptTexture(SpoutName, ReceivedTexture);
	}


	// The material is per CONSUMER, unlike the texture, which is per session. The rule lives in
	// ResolveConsumerMaterial.
	bool bPluginCreatedMaterial = false;
	UMaterialInstanceDynamic* Material = nullptr;
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(Spout_ReceiveResolveMaterial);
		Material = SpoutReceiverInternal::ResolveConsumerMaterial(
			Ownership, SpoutName, OutMat, InputMaterial, bPluginCreatedMaterial);
	}

	if (Material)
	{
		UTexture* PreviousTexture = Material->K2_GetTextureParameterValue(ParamName);
		Material->SetTextureParameterValue(ParamName, ReceivedTexture);
		// Registered even when the caller created it, so close can detach the parameter this plugin
		// set. Ownership of a caller's material is not claimed, and registering one never displaces
		// a plugin-created binding: the session holds a collection, not a single slot. De-duplicated
		// on (material, parameter), so calling this every tick does not grow it.
		Ownership.RegisterMaterialBinding(SpoutName, Material, ParamName, bPluginCreatedMaterial, PreviousTexture);
	}

	OutTexture = ReceivedTexture;
	OutMat = Material;

	// Capture only resource pointers on the game thread, never their render-owned RHI
	// fields. UE enqueues resource release/deletion after this command, including an
	// UpdateResource immediately after Receive; GC also waits for its release fence.
	FTextureResource* TextureResource = ReceivedTexture->GetResource();
	FTextureRenderTargetResource* OutputResource = nullptr;
	if (OptionalOutputRenderTarget)
	{
		// Refuse an incompatible authored target BEFORE resize can clear its contents.
		if (OptionalOutputRenderTarget->GetFormat() == PixelFormat && !OptionalOutputRenderTarget->bAutoGenerateMips)
		{
			if (OptionalOutputRenderTarget->SizeX != static_cast<int32>(W) || OptionalOutputRenderTarget->SizeY != static_cast<int32>(H))
			{
				OptionalOutputRenderTarget->ResizeTarget(static_cast<int32>(W), static_cast<int32>(H));
			}
			OutputResource = OptionalOutputRenderTarget->GameThread_GetRenderTargetResource();
		}
		else if (Receiver->OutputTargetLogThrottle.ShouldLog())
		{
			UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': incompatible output render target left untouched; its format must be the received texture's (%s%s) and Auto Generate Mips must be disabled."),
				*SpoutName.ToString(), GetPixelFormatString(PixelFormat), bDecodeSrgb ? TEXT(", the linear 16-bit float of a 10-bit frame decoded with Color Space sRGB") : TEXT(""));
		}
	}
	const bool bUseGPUPath = CVarSpoutGPUReceiver.GetValueOnAnyThread() != 0;
	const TWeakObjectPtr<UObject> OutputIdentity(OptionalOutputRenderTarget);
	// The call is accepted. The first accepted call of this entry fixes the session's receive mode; every command
	// of the entry then carries the same value, so the render thread never sees the mode change within a session.
	if (!Receiver->Game().bReceiveModeEstablished)
	{
		Receiver->Game().bReceiveModeEstablished = true;
		Receiver->Game().bAsyncReceiveRequested = bAsyncReceive;
		if (bAsyncReceive)
		{
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout receiver '%s': opened with Async Receive requested. It stays in this mode until Close Receiver."), *SpoutName.ToString());
		}
	}
	if (bEstablishColorSpace)
	{
		Receiver->Game().bColorSpaceEstablished = true;
		Receiver->Game().EstablishedColorSpace = ColorSpace;
		if (bDecodeSrgb)
		{
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout receiver '%s': Color Space sRGB on a 10-bit sender (%s): each frame is decoded into a linear 16-bit float texture."),
				*SpoutName.ToString(), *SpoutFormatPolicy::DescribeDxgiFormat(static_cast<uint32>(Format)));
		}
	}
	if (!Receiver->Game().bAlphaEstablished)
	{
		Receiver->Game().bAlphaEstablished = true;
		Receiver->Game().EstablishedAlpha = Alpha;
		if (Alpha != ESpoutReceiveAlpha::Use)
		{
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout receiver '%s': Alpha %s; each new frame's alpha is rewritten in the received texture."),
				*SpoutName.ToString(), *UEnum::GetDisplayValueAsText(Alpha).ToString());
		}
	}
	const ESpoutReceiveAlpha SessionAlpha = Receiver->Game().EstablishedAlpha;
	const bool bAsyncRequested = Receiver->Game().bAsyncReceiveRequested;
	// Accepted: record who uses the session (and the compatible output target), only now, so a refused call never
	// keeps a session from being released by the placeable actors.
	{
		const bool bOutputUsed = OutputResource != nullptr;
		if (ManagedConsumer)
		{
			const FObjectKey ConsumerKey(ManagedConsumer);
			Receiver->Game().ManagedConsumers.Add(ConsumerKey);
			if (bOutputUsed) Receiver->Game().OutputTargetUsers.FindOrAdd(OutputIdentity).Managed.Add(ConsumerKey);
		}
		else
		{
			Receiver->Game().bUnmanagedConsumer = true;
			if (bOutputUsed) Receiver->Game().OutputTargetUsers.FindOrAdd(OutputIdentity).bUnmanaged = true;
		}
	}
	FSpoutSession::Get().MarkQueued(Token);
	ENQUEUE_RENDER_COMMAND(SpoutRecvCmd)(
		[Token, Receiver, TextureResource, OutputResource, OutputIdentity, W, H, SharedHandle, Format, PixelFormat, StreamPixelFormat, bDecodeSrgb, bUseGPUPath, bAsyncRequested, QueuedWork, PreviousOutputReservation, SessionAlpha](FRHICommandListImmediate& RHICmdList)
		{
			if (!FSpoutSession::Get().IsCurrent(Token))
			{
				return;
			}
			// Measurement builds only: r.Spout.Instrument.Bypass bit 0 returns before any Spout
			// work, so the same load can be measured without it.
			SPOUT_INSTRUMENT(if (SpoutInstrument::BypassMask() & 1) return;)
			// Native source replacement and destination resolution share ONE render
			// command. Later game-thread receives cannot replace half of this pair.
			if (!UpdateSharedReceiverTexture(*Receiver, W, H, SharedHandle, static_cast<DXGI_FORMAT>(Format)))
			{
				return;
			}
			TRefCountPtr<FRHITexture> TextureRHI = TextureResource ? TextureResource->GetTextureRHI() : nullptr;
			TRefCountPtr<FRHITexture> TargetRHI = OutputResource ? OutputResource->GetRenderTargetTexture() : nullptr;
			auto IsCompatible = [W, H, PixelFormat](const TRefCountPtr<FRHITexture>& Texture)
			{
				if (!Texture) return false;
				const FRHITextureDesc& Desc = Texture->GetDesc();
				return Desc.Extent.X == static_cast<int32>(W) && Desc.Extent.Y == static_cast<int32>(H)
					&& Desc.Format == PixelFormat && Desc.NumMips == 1 && Desc.NumSamples == 1
					&& Desc.ArraySize == 1 && Desc.Dimension == ETextureDimension::Texture2D;
			};
			if (!IsCompatible(TextureRHI)) TextureRHI.SafeRelease();
			if (!IsCompatible(TargetRHI)) TargetRHI.SafeRelease();
			if (!TextureRHI) return;
			// Restore a recreated local resource even if the upstream sender is paused.
			if (Receiver->Render().ReceivedFrame && Receiver->Render().ReceivedFrame != TextureRHI)
			{
				if (IsCompatible(Receiver->Render().ReceivedFrame))
				{
					CopyReceivedFrame(RHICmdList, Receiver->Render().ReceivedFrame, TextureRHI);
					Receiver->Render().ReceivedFrame = TextureRHI;
				}
				else Receiver->Render().ReceivedFrame.SafeRelease();
			}
			const uint64 PreviousFrame = Receiver->Render().ReceivedFrameNumber;
			bool bCpuUploaded = false;
			// A decoding session (Color Space sRGB on a 10-bit sender): Async Receive and the shared-slot path decode from their
			// slot in place of its copy; the CPU readback writes the frame into DecodeSource, decoded from below.
			FRHITexture* DecodeFrom = nullptr;
			if (ReceiveOnRenderThread_Async(*Receiver, bAsyncRequested, bUseGPUPath, TextureRHI.GetReference(), StreamPixelFormat, bDecodeSrgb, RHICmdList))
			{
				// Async Receive, requested by this session: the worker made the transfer; nothing more here.
			}
			else if (bUseGPUPath)
			{
				ReceiveOnRenderThread_SharedSlot(Receiver, TextureRHI.GetReference(), RHICmdList, bDecodeSrgb, StreamPixelFormat);
			}
			else
			{
				if (bDecodeSrgb) DecodeFrom = EnsureDecodeSource(*Receiver, W, H, StreamPixelFormat, RHICmdList);
				if (!bDecodeSrgb || DecodeFrom)
				{
					ReceiveOnRenderThread_CPU(Receiver, DecodeFrom ? DecodeFrom : TextureRHI.GetReference(), RHICmdList, bCpuUploaded);
				}
			}
			if (DecodeFrom && PreviousFrame != Receiver->Render().ReceivedFrameNumber)
			{
				const SpoutRHIState::FCopyBracket TextureBracket = SpoutRHIState::GetCopyBracket(SpoutRHIState::EResourceRole::ReceiverTexture);
				if (!SpoutColorDecode::DecodeSrgbToLinear(RHICmdList, DecodeFrom, ERHIAccess::Unknown, TextureRHI, TextureBracket.EntryBefore, TextureBracket.ExitAfter)
					&& Receiver->OpenLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': the sRGB decode pass could not be recorded for this frame."), *Receiver->Name.ToString());
				}
			}
			if (SessionAlpha != ESpoutReceiveAlpha::Use && PreviousFrame != Receiver->Render().ReceivedFrameNumber)
			{
				// Once per new frame, after every path above wrote it and before the output target copies it. Recorded
				// behind the upload of the CPU readback, so it applies to the uploaded frame.
				const SpoutRHIState::FCopyBracket TextureBracket = SpoutRHIState::GetCopyBracket(SpoutRHIState::EResourceRole::ReceiverTexture);
				const SpoutSendConvert::EReceivedAlphaOp AlphaOp = SessionAlpha == ESpoutReceiveAlpha::Invert
					? SpoutSendConvert::EReceivedAlphaOp::Invert : SpoutSendConvert::EReceivedAlphaOp::Ignore;
				if (!SpoutSendConvert::ApplyReceivedAlpha(RHICmdList, TextureRHI, TextureBracket.EntryBefore, TextureBracket.ExitAfter, AlphaOp)
					&& Receiver->OpenLogThrottle.ShouldLog())
				{
					UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout receiver '%s': the alpha pass could not be recorded for this frame."), *Receiver->Name.ToString());
				}
			}
			if (PreviousFrame != Receiver->Render().ReceivedFrameNumber) Receiver->Render().ReceivedFrame = TextureRHI;
			for (auto It = Receiver->Render().DestinationDeliveries.CreateIterator(); It; ++It)
			{
				if (!It.Key().IsValid(false, true)) It.RemoveCurrent();
			}
			if (TargetRHI && Receiver->Render().ReceivedFrame)
			{
				auto& Delivery = Receiver->Render().DestinationDeliveries.FindOrAdd(OutputIdentity);
				if (Delivery.Frame != Receiver->Render().ReceivedFrameNumber || Delivery.Resource != TargetRHI)
				{
					// A decoded frame was written by the decode pass, not uploaded.
					CopyReceivedFrame(RHICmdList, Receiver->Render().ReceivedFrame, TargetRHI, bCpuUploaded && !DecodeFrom);
					Delivery.Resource = TargetRHI;
					Delivery.Frame = Receiver->Render().ReceivedFrameNumber;
				}
			}
		});

	return true;
}

namespace
{
	/** The outcome of the most recent receive call per name. Game thread. */
	TMap<FName, ESpoutReceiveResult>& LastResults()
	{
		static TMap<FName, ESpoutReceiveResult> Results;
		return Results;
	}
}

void FSpoutReceiver::NoteLastResult(const FName SpoutName, ESpoutReceiveResult Result)
{
	if (!SpoutName.IsNone())
	{
		LastResults().Add(SpoutName, Result);
	}
}

bool FSpoutReceiver::GetLastResult(const FName SpoutName, ESpoutReceiveResult& OutResult)
{
	check(IsInGameThread());
	if (const ESpoutReceiveResult* Found = LastResults().Find(SpoutName))
	{
		OutResult = *Found;
		return true;
	}
	return false;
}

FString FSpoutReceiver::DescribeResult(ESpoutReceiveResult Result)
{
	switch (Result)
	{
	case ESpoutReceiveResult::Accepted: return TEXT("Accepted.");
	case ESpoutReceiveResult::InvalidName: return TEXT("Refused: the name is empty or longer than Spout allows (256 bytes in UTF-8).");
	case ESpoutReceiveResult::Unavailable: return TEXT("Refused: Spout is unavailable (the plugin needs Direct3D 12 on Windows), or streams are being closed.");
	case ESpoutReceiveResult::NoSender: return TEXT("Waiting: no sender of that name is running.");
	case ESpoutReceiveResult::BadMetadata: return TEXT("Refused: the sender's size, texture handle or pixel format is not supported (RGBA8, BGRA8, RGB10A2, RGBA16F).");
	case ESpoutReceiveResult::FrameTooLarge: return TEXT("Refused: the sender's frame is larger than the plugin's limits (r.Spout.MaxFrameMiB, r.Spout.MaxTextureDimension).");
	case ESpoutReceiveResult::ColorSpaceUnsupported: return TEXT("Refused: this Color Space cannot be used with the sender's format (16-bit float streams are linear): choose Auto or Linear.");
	case ESpoutReceiveResult::Busy: return TEXT("Refused for now: the plugin's limits on open streams or queued commands are reached (r.Spout.MaxActiveStreams, r.Spout.MaxPendingCommands).");
	case ESpoutReceiveResult::ModeConflict: return TEXT("Refused: this receiver session uses the other Async Receive setting, fixed by its first accepted receive until Close Receiver.");
	case ESpoutReceiveResult::ColorConflict: return TEXT("Refused: this receiver session reads the sender's format with another Color Space, fixed until Close Receiver.");
	case ESpoutReceiveResult::ConsumerLimit: return TEXT("Refused: too many material bindings or output render targets on this receiver, or no memory budget left (r.Spout.MaxConsumersPerReceiver, r.Spout.MaxRetainedMiB).");
	case ESpoutReceiveResult::TextureFailed: return TEXT("Refused: the texture the stream is received into could not be created (see the Output Log).");
	case ESpoutReceiveResult::StreamQueueFull: return TEXT("Refused: this stream already has r.Spout.MaxPendingPerStream receive calls queued in this frame. Each consumer makes one call: raise the limit for more consumers of one stream.");
	case ESpoutReceiveResult::OtherGpu: return TEXT("Refused: the sender's texture is on another graphics card than Unreal's. Spout shares textures on one GPU only: run the sending application on the same GPU.");
	case ESpoutReceiveResult::AlphaConflict: return TEXT("Refused: this receiver session uses another Alpha option, fixed until Close Receiver.");
	default: return FString();
	}
}

void FSpoutReceiver::Close(const FName SpoutName)
{
	check(IsInGameThread());
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_CloseReceiver);
	// Cancel before releasing anything, so a receive queued earlier in this frame cannot copy into
	// the texture after the caller has been told the receiver is closed. Scoped to the Receiver
	// role: a Sender with the same FName keeps running.
	FSpoutSession::Get().CancelStream(SpoutName, ESpoutType::Receiver);
	USpoutSubsystem::NoteStreamClosed(SpoutName, ESpoutType::Receiver);
	SpoutReceiverExtras::Forget(SpoutName);

	// Registry is keyed by (Name, Type); scope removal to the Receiver entry only, leaving any
	// Sender entry with the same FName untouched. Dropping the entry releases the opened shared
	// DX11 texture, staging texture, and shared slots held by FSpoutReceiverEntry.
	if (FSpoutStreamRegistry::Get().FindReceiver(SpoutName))
	{
		FSpoutStreamRegistry::Get().Remove(SpoutName, ESpoutType::Receiver);
		UE_LOG(LogSpoutPlugin, Log, TEXT("Closed Spout Receiver: %s"), *SpoutName.ToString());
	}
}

FSpoutReceiverSessionState FSpoutReceiver::GetSessionState(const FName SpoutName, const UObject* Consumer)
{
	check(IsInGameThread());
	FSpoutReceiverSessionState Info;
	if (const TSharedPtr<FSpoutReceiverEntry> Entry = FSpoutStreamRegistry::Get().FindReceiver(SpoutName))
	{
		// Process-unique identity, assigned on first query; a reopened session is a new entry with a new identity.
		static uint64 NextSessionId = 0;
		if (Entry->Game().ConsumerSessionId == 0) Entry->Game().ConsumerSessionId = ++NextSessionId;
		Info.SessionId = Entry->Game().ConsumerSessionId;
		Info.bIsManagedConsumer = Consumer && Entry->Game().ManagedConsumers.Contains(FObjectKey(Consumer));
		Info.bExists = true;
		Info.bReceiveModeEstablished = Entry->Game().bReceiveModeEstablished;
		Info.bAsyncReceive = Entry->Game().bAsyncReceiveRequested;
		Info.bColorSpaceEstablished = Entry->Game().bColorSpaceEstablished;
		Info.ColorSpace = Entry->Game().EstablishedColorSpace;
		Info.bAlphaEstablished = Entry->Game().bAlphaEstablished;
		Info.Alpha = Entry->Game().EstablishedAlpha;
		Info.ManagedConsumers = Entry->Game().ManagedConsumers.Num();
		Info.bUnmanagedConsumer = Entry->Game().bUnmanagedConsumer;
	}
	return Info;
}

void FSpoutReceiver::ReleaseManagedOutputTarget(const FName SpoutName, const UObject* Consumer, UTextureRenderTarget2D* OutputTarget)
{
	check(IsInGameThread());
	if (!Consumer || !OutputTarget) return;
	const TSharedPtr<FSpoutReceiverEntry> Entry = FSpoutStreamRegistry::Get().FindReceiver(SpoutName);
	if (!Entry) return;
	const TWeakObjectPtr<UObject> Key(OutputTarget);
	FSpoutReceiverEntry::FGameState::FOutputTargetUse* Use = Entry->Game().OutputTargetUsers.Find(Key);
	if (!Use) return;
	Use->Managed.Remove(FObjectKey(Consumer));
	if (Use->Managed.Num() > 0 || Use->bUnmanaged)
	{
		// Another consumer still copies into this target; its reservation and delivery stay.
		return;
	}
	Entry->Game().OutputTargetUsers.Remove(Key);
	Entry->Game().OutputReservations.Remove(Key);
	// The delivery record is render-thread state; drop it in order after any queued receive for this entry.
	ENQUEUE_RENDER_COMMAND(SpoutReleaseOutputTarget)([Entry, Key](FRHICommandListImmediate&)
	{
		Entry->Render().DestinationDeliveries.Remove(Key);
	});
}

bool FSpoutReceiver::ReleaseManagedConsumer(const FName SpoutName, const UObject* Consumer, UMaterialInstanceDynamic* Material, FName TextureParameterName, UTextureRenderTarget2D* OutputTarget)
{
	check(IsInGameThread());
	// 1. This consumer's material binding only (restores the parameter if it still shows the received image).
	if (Material)
	{
		if (FSpoutReceiverOwnership* Ownership = FSpoutReceiverOwnership::Peek())
		{
			Ownership->ReleaseMaterialBinding(SpoutName, Material, TextureParameterName.IsNone() ? FName(TEXT("SpoutTexture")) : TextureParameterName);
		}
	}
	const TSharedPtr<FSpoutReceiverEntry> Entry = FSpoutStreamRegistry::Get().FindReceiver(SpoutName);
	if (!Entry)
	{
		// Already closed (Close Receiver, end of Play) or never opened: nothing else is ours.
		return false;
	}
	// 2. This consumer's use of its output target, keeping the reservation for any other user of the same target.
	ReleaseManagedOutputTarget(SpoutName, Consumer, OutputTarget);
	// 3. The lease. Idempotent: removing an absent key changes nothing.
	if (Consumer) Entry->Game().ManagedConsumers.Remove(FObjectKey(Consumer));
	// 4. Close only a session nobody else uses: no other actor, and no Blueprint/C++ caller ever had a receive accepted
	//    on it (such a caller owns the close, as documented for Close Receiver).
	if (Entry->Game().ManagedConsumers.Num() > 0 || Entry->Game().bUnmanagedConsumer)
	{
		return false;
	}
	Close(SpoutName);
	if (FSpoutReceiverOwnership* Ownership = FSpoutReceiverOwnership::Peek())
	{
		Ownership->Release(SpoutName);
	}
	return true;
}
