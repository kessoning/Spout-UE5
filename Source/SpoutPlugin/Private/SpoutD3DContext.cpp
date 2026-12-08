// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Implements creation and teardown of the Spout helpers and the one-time latch of the interop path, providing a shared
 * context for sender and receiver paths.
 */
#include "SpoutD3DContext.h"
#include "SpoutLockRank.h"
#include "SpoutAsyncReceive.h"
#include "SpoutDebugCapture.h"
#include "SpoutFrameSync.h"
#include "SpoutModule.h"
#include "SpoutNativeDevice.h"
#include "SpoutSharedSlot.h"

#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RHI.h"

FSpoutD3DContext& FSpoutD3DContext::Get()
{
	static FSpoutD3DContext Instance;
	return Instance;
}

void FSpoutD3DContext::InitializeIfNeeded()
{
#if PLATFORM_WINDOWS
	FSpoutScopeLock Lock(&InitMutex);
	// Initialization is idempotent and guarded by InitMutex; a failed attempt is retried at most once a second.
	if (bInitialized || bUnsupportedRHI || bSpoutDllMissing || bInteropUnavailable || FPlatformTime::Seconds() < NextInitializeAttempt)
	{
		return;
	}
	NextInitializeAttempt = FPlatformTime::Seconds() + 1.0;
	Initialize();
#endif
}

void FSpoutD3DContext::Initialize()
{
#if PLATFORM_WINDOWS
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_InteropInitialize);
	if (!GDynamicRHI) return;
	if (GDynamicRHI->GetInterfaceType() != ERHIInterfaceType::D3D12)
	{
		bUnsupportedRHI = true;
		UE_LOG(LogSpoutPlugin, Warning, TEXT("SpoutPlugin requires DX12 RHI; interop disabled for this session."));
		return;
	}

	ID3D12Device* D3D12Dev = static_cast<ID3D12Device*>(GDynamicRHI->RHIGetNativeDevice());
	ID3D12CommandQueue* D3D12Queue = static_cast<ID3D12CommandQueue*>(GDynamicRHI->RHIGetNativeGraphicsQueue());

	if (!D3D12Dev || !D3D12Queue)
	{
		return;
	}

	if (!SpoutSenderNames)
	{
		// Guard the first touch of any Spout symbol: constructing spoutSenderNames/spoutDirectX
		// triggers the delay-load bind of Spout.dll, which crashes with 0xC06D007E if the DLL
		// never loaded. Bailing here leaves the Spout helpers null, so IsSpoutAvailable() stays
		// false and FSpoutSender::Send returns cleanly instead of crashing the editor.
		if (!FSpoutModule::IsSpoutDllLoaded())
		{
			bSpoutDllMissing = true;
			UE_LOG(LogSpoutPlugin, Error, TEXT("Spout.dll failed to load at startup; Spout is disabled. See earlier log."));
			return;
		}

		// Spout helpers manage shared textures and the global sender registry.
		D3D12CommandQueue = D3D12Queue;
		SpoutSenderNames = MakeUnique<FSpoutSafeSenderNames>();
		SpoutDirectX = MakeUnique<spoutDirectX>();

		// Before any stream exists: the debug capture first, so that the native device's creation is inside its
		// window, then the one-time choice of the interop path.
		SpoutDebugCapture::Start();
		SpoutInterop::LatchOnce();
	}

	// The latch is final for the process: without a native device on Unreal's adapter there is nothing to move pixels
	// with, and a later attempt would find the same, so Spout stays unavailable and says so once.
	if (!SpoutInterop::IsSharedSlot())
	{
		bInteropUnavailable = true;
		UE_LOG(LogSpoutPlugin, Error, TEXT("Spout is unavailable in this process: %s. Spout needs a native D3D11 device on the adapter Unreal renders with."),
			*SpoutInterop::GetLatchReason());
		return;
	}
	bInitialized = true;
	UE_LOG(LogSpoutPlugin, Log, TEXT("Spout interop initialized: %s path."), SpoutInterop::ToString(SpoutInterop::GetMode()));
	// The module starts the spare frame-count objects at load; this covers commandlets and a context initialized again
	// after a shutdown, which stops them.
	StartSpoutSdkFrameSyncBackendPrewarm();
#endif
}

void FSpoutD3DContext::Shutdown()
{
#if PLATFORM_WINDOWS
	// Serialize with InitializeIfNeeded/IsInitialized/IsSpoutAvailable. InitMutex is documented to
	// guard Shutdown(); taking it here makes that contract real and prevents an init racing teardown.
	FSpoutScopeLock Lock(&InitMutex);

	// The shared-slot path's retired objects, before the native device goes: each is released only once its GPU
	// work is proven finished; what cannot be proven within the bound is kept, never released (SpoutSharedSlot.h).
	FSpoutGpuRetirement::Get().DrainForShutdown(2000);
	UE_LOG(LogSpoutPlugin, Log, TEXT("Spout interop at shutdown: path=%s"), SpoutInterop::ToString(SpoutInterop::GetMode()));
	SpoutDebugCapture::ReportNative(TEXT("shutdown"));
	SpoutDebugCapture::Stop();

	// The asynchronous receive's device. Its streams were destroyed with their registry entries.
	FSpoutNativeDevice::Get().Shutdown();

	// Pooled frame-count backends are SDK objects; destroy them while Spout.dll is still loaded.
	DrainSpoutSdkFrameSyncBackendPool();

	// Release in reverse creation order; shared resources should already be idle.
	SpoutSenderNames.Reset();
	SpoutDirectX.Reset();
	D3D12CommandQueue.Reset();
	bUnsupportedRHI = false;
	bSpoutDllMissing = false;
	bInteropUnavailable = false;
	bInitialized = false;
	NextInitializeAttempt = 0;
#endif
}

bool FSpoutD3DContext::IsInitialized() const
{
	// InitMutex also guards Shutdown(), so a concurrent teardown cannot race with this read.
	FSpoutScopeLock Lock(&InitMutex);
	return bInitialized;
}

bool FSpoutD3DContext::IsSpoutAvailable() const
{
	FSpoutScopeLock Lock(&InitMutex);
	return bInitialized && FSpoutNativeDevice::Get().GetDevice() != nullptr && SpoutSenderNames && SpoutDirectX;
}

ID3D11Device* FSpoutD3DContext::GetInteropDevice() const
{
	FSpoutScopeLock Lock(&InitMutex);
	if (!bInitialized)
	{
		return nullptr;
	}
	return FSpoutNativeDevice::Get().GetDevice();
}

ID3D12CommandQueue* FSpoutD3DContext::GetD3D12CommandQueue() const
{
	return D3D12CommandQueue.Get();
}

FSpoutSafeSenderNames* FSpoutD3DContext::GetSenderNames() const
{
	return SpoutSenderNames.Get();
}

spoutDirectX* FSpoutD3DContext::GetSpoutDirectX() const
{
	return SpoutDirectX.Get();
}

FSpoutMutex& FSpoutD3DContext::GetSpoutMutex()
{
	return SpoutMutex;
}
