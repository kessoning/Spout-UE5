// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
#pragma once
#include "CoreMinimal.h"
#include "PixelFormat.h"

// The development settings (r.Spout.Dev.*, today the asynchronous sender's outcome log) exist outside Shipping builds
// only. A Shipping build behaves as with their defaults.
#define SPOUT_WITH_DEV_SETTINGS (!UE_BUILD_SHIPPING)

namespace SpoutLimits
{
	/** Defaults of the limit console variables, shared with the Project Settings page (USpoutSettings). */
	constexpr int32 DefaultMaxActiveStreams = 32;
	constexpr int32 DefaultMaxPendingCommands = 128;
	constexpr int32 DefaultMaxPendingPerStream = 4;
	constexpr int32 DefaultMaxConsumersPerReceiver = 32;
	constexpr int32 DefaultMaxTextureDimension = 8192;
	constexpr int32 DefaultMaxFrameMiB = 128;
	constexpr int32 DefaultMaxRetainedMiB = 1024;

	int32 MaxActiveStreams();
	int32 MaxPendingCommands();
	int32 MaxPendingPerStream();
	int32 MaxConsumers();
	bool FrameBytes(int64 Width, int64 Height, EPixelFormat Format, int64& OutBytes);
	int64 RetainedBytes();
	int64 PeakRetainedBytes();
	int64 RejectedAllocations();

	/** r.Spout.AccessWaitMs default and upper clamp. The maximum stays well under one 60 Hz frame. */
	constexpr int32 DefaultAccessWaitMs = 2;
	constexpr int32 MaxAccessWaitMs = 10;

	/**
	 * Longest wait, in milliseconds, for ONE attempt to take a shared texture's access lock while a
	 * peer holds it: r.Spout.AccessWaitMs clamped to 0..MaxAccessWaitMs. Zero only tries. Not a
	 * per-frame budget: every stream's transfer is its own attempt. Callable on any thread; the
	 * render thread reads its own copy of the setting.
	 */
	uint32 AccessWaitMs();

	// There is no process-wide switch for the asynchronous receive. Async Receive is chosen per receiver session
	// (FSpoutReceiver::Receive, bAsyncReceive) and decided once per session; see FSpoutReceiverEntry.

	/**
	 * r.Spout.AsyncReceive.GpuPriority, clamped to -7..7. A diagnostic of Async Receive, 0 by default:
	 * the GPU scheduling priority asked for the worker's device relative to the process's other
	 * devices (IDXGIDevice::SetGPUThreadPriority). With 0 the call is not made. Read once, when the
	 * worker's device is created.
	 */
	int32 AsyncReceiveGpuPriority();
}

// Lifetime follows the actual retained texture/entry, including old outputs held by callers.
// Estimates reserve overlap/native staging, not exact driver committed memory.
class FSpoutResourceReservation
{
public:
	static TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> TryReserve(int64 Bytes);
	~FSpoutResourceReservation();
	int64 GetBytes() const { return Bytes; }
private:
	explicit FSpoutResourceReservation(int64 InBytes) : Bytes(InBytes) {}
	int64 Bytes;
};
