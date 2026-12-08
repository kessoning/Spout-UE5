// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Declares the singleton context used for Spout interop: the Spout helper objects, the latched interop path and its
 * native D3D11 device (SpoutSharedSlot.h), and the shared mutex for Spout's sender registry. Spout never wraps
 * Unreal's D3D12 resources for D3D11.
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutLockRank.h"
#include "HAL/CriticalSection.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include <d3d11.h>
#include <d3d12.h>
#include <wrl/client.h>
#include "SpoutDX/SpoutDirectX.h"
#include "SpoutDX/SpoutSenderNames.h"
#include "SpoutSdkSafety.h"
#include "Windows/HideWindowsPlatformTypes.h"
#ifdef GetNextSibling
#undef GetNextSibling
#endif
#endif

class FSpoutD3DContext
{
public:
	// Singleton lifetime is process-wide; created on first access and never destroyed explicitly.
	static FSpoutD3DContext& Get();

	// Lazily creates the Spout helpers and latches the interop path.
	void InitializeIfNeeded();
	void Shutdown();

	bool IsInitialized() const;
	bool IsSpoutAvailable() const;

	/**
	 * The D3D11 device Spout's shared textures are opened and created with: the native device of the shared-slot path,
	 * on Unreal's adapter. Null before initialization and when Spout is unavailable in this process.
	 */
	ID3D11Device* GetInteropDevice() const;

	// Unreal's graphics queue, for timestamp calibration of the instrumented transfers.
	ID3D12CommandQueue* GetD3D12CommandQueue() const;

	FSpoutSafeSenderNames* GetSenderNames() const;
	spoutDirectX* GetSpoutDirectX() const;

	FSpoutMutex& GetSpoutMutex();

private:
	FSpoutD3DContext() = default;
	// Creates the Spout helpers and latches the interop path; only called under InitMutex.
	void Initialize();

	// Serializes initialization/shutdown across threads.
	// Mutable so const accessors (IsInitialized/IsSpoutAvailable) can lock during reads.
	mutable FSpoutMutex InitMutex{ESpoutLockRank::D3DContextInit};
	// Protects Spout global registry access.
	FSpoutMutex SpoutMutex{ESpoutLockRank::SpoutNames};
	bool bUnsupportedRHI = false;
	// Spout.dll did not load: no initialization is attempted again.
	bool bSpoutDllMissing = false;
	// The latched interop path has no native device on Unreal's adapter: no initialization is attempted again.
	bool bInteropUnavailable = false;
	// The helpers exist and the shared-slot path is latched with its native device.
	bool bInitialized = false;
	double NextInitializeAttempt = 0;

#if PLATFORM_WINDOWS
	Microsoft::WRL::ComPtr<ID3D12CommandQueue> D3D12CommandQueue;
	// Owned Spout helpers; lifetime matches D3D device lifetime.
	TUniquePtr<FSpoutSafeSenderNames> SpoutSenderNames;
	TUniquePtr<spoutDirectX> SpoutDirectX;
#endif
};
