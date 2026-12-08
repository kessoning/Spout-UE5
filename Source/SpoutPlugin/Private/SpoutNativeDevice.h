// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * The plugin's one native D3D11 device, made on the adapter Unreal renders with. Every native copy of the plugin runs
 * on it: the synchronous receive's slot copies (SpoutSharedSlot.h), Async Receive's worker (SpoutAsyncReceive.h) and
 * the asynchronous render-target send (SpoutAsyncSend.h). Its immediate context is guarded by one lock, held for a copy
 * and its flush and never across a wait; SpoutFrameSync.h gives the lock order.
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutLockRank.h"
#include "HAL/CriticalSection.h"
#include <atomic>

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include <d3d11_4.h>
#include <wrl/client.h>
#include "Windows/HideWindowsPlatformTypes.h"
#ifdef GetNextSibling
#undef GetNextSibling
#endif

/** The plugin's native D3D11 device, on Unreal's adapter. It has no part in Unreal's queue. */
class FSpoutNativeDevice
{
public:
	static FSpoutNativeDevice& Get();

	/**
	 * Creates the device on first use, on the adapter of Unreal's D3D12 device (the LUIDs are
	 * compared). False when the device cannot be made in this process, or Async Receive was turned off for it
	 * (Disable); OutWhy says why.
	 * A refusal is remembered: there is no retry loop.
	 */
	bool EnsureCreated(FString& OutWhy);

	/** Releases the device. Streams must be gone first; the ordered teardown calls it. */
	void Shutdown();

	/**
	 * With Unreal's debug layer on (-d3ddebug) this device is a debug device too. This writes
	 * the messages its debug layer has stored to the log, one warning each, and forgets them. Called
	 * when a stream is destroyed and at shutdown, which also logs the total for the process.
	 */
	void ReportDebugLayer();

	/**
	 * Turns Async Receive off for the process (device removed, a failed fence call): EnsureCreated refuses from then on.
	 * The synchronous receive and the senders keep the device they already use.
	 */
	void Disable(const TCHAR* Why, HRESULT Result);
	bool IsDisabled() const { return bDisabled.load(); }
#if SPOUT_WITH_TESTS
	/** Tests only: undoes Disable after an injected failure, while the device itself still exists and is not removed. */
	void ReenableForTest();
#endif

	ID3D11Device5* GetDevice() const { return Device.Get(); }
	ID3D11DeviceContext4* GetContext() const { return Context.Get(); }
	/** Guards the immediate context, which is not thread-safe. Held for a copy and its flush, never across a wait. */
	FSpoutMutex& GetContextMutex() { return ContextMutex; }

private:
	FSpoutNativeDevice() = default;
	void ReportDebugLayerLocked();

	FSpoutMutex InitMutex{ESpoutLockRank::NativeDeviceInit};
	FSpoutMutex ContextMutex{ESpoutLockRank::NativeContext};
	Microsoft::WRL::ComPtr<ID3D11Device5> Device;
	Microsoft::WRL::ComPtr<ID3D11DeviceContext4> Context;
	Microsoft::WRL::ComPtr<ID3D11InfoQueue> InfoQueue;
	int64 DebugLayerMessages = 0;
	std::atomic<bool> bDisabled{false};
	FString DisabledWhy;
};

#endif // PLATFORM_WINDOWS
