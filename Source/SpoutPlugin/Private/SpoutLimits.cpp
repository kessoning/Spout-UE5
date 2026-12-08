// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
#include "SpoutLimits.h"
#include "SpoutLockRank.h"
#include "HAL/IConsoleManager.h"
#include "SpoutModule.h"
#include "SpoutValidation.h"

namespace
{
	TAutoConsoleVariable<int32> GSpoutLimitActive(TEXT("r.Spout.MaxActiveStreams"),SpoutLimits::DefaultMaxActiveStreams,TEXT("Maximum active sender/receiver roles combined. Close unused names before opening more."),ECVF_Default);
	TAutoConsoleVariable<int32> GSpoutLimitPending(TEXT("r.Spout.MaxPendingCommands"),SpoutLimits::DefaultMaxPendingCommands,TEXT("Maximum queued non-viewport Spout commands, including cancelled work awaiting drain."),ECVF_Default);
	TAutoConsoleVariable<int32> GSpoutLimitPerStream(TEXT("r.Spout.MaxPendingPerStream"),SpoutLimits::DefaultMaxPendingPerStream,TEXT("Maximum queued commands per stream; excess requests return false."),ECVF_Default);
	TAutoConsoleVariable<int32> GSpoutLimitConsumers(TEXT("r.Spout.MaxConsumersPerReceiver"),SpoutLimits::DefaultMaxConsumersPerReceiver,TEXT("Maximum material bindings and optional output targets per receiver (each independently bounded)."),ECVF_Default);
	TAutoConsoleVariable<int32> GSpoutLimitDimension(TEXT("r.Spout.MaxTextureDimension"),SpoutLimits::DefaultMaxTextureDimension,TEXT("Operational dimension limit, clamped to 1..16384."),ECVF_Default);
	TAutoConsoleVariable<int32> GSpoutLimitFrameMB(TEXT("r.Spout.MaxFrameMiB"),SpoutLimits::DefaultMaxFrameMiB,TEXT("Maximum uncompressed pixel bytes per frame in MiB."),ECVF_Default);
	TAutoConsoleVariable<int32> GSpoutLimitRetainedMB(TEXT("r.Spout.MaxRetainedMiB"),SpoutLimits::DefaultMaxRetainedMiB,TEXT("Aggregate conservative reservation budget for plugin-retained images. Caller/driver allocations are additional."),ECVF_Default);
	// Read on the render thread, so it must be render-thread safe (a shadow copy updated in order
	// with rendering commands) rather than read from the game thread's value.
	TAutoConsoleVariable<int32> GSpoutAccessWaitMs(TEXT("r.Spout.AccessWaitMs"),SpoutLimits::DefaultAccessWaitMs,
		TEXT("Longest wait in milliseconds for one attempt to take a shared texture's cross-process access lock while a peer holds it, clamped to 0..10. ")
		TEXT("0 never waits: a busy texture skips that transfer at once. The wait ends as soon as the peer releases the lock. ")
		TEXT("It applies to each attempt (one per stream transfer), not per frame, runs on the render thread, and Windows scheduling can make it last longer than requested."),
		ECVF_RenderThreadSafe);
	TAutoConsoleVariable<int32> GSpoutAsyncReceiveGpuPriority(TEXT("r.Spout.AsyncReceive.GpuPriority"), 0,
		TEXT("Internal diagnostic of Async Receive, for receivers that use it. 0 (default): the GPU scheduling priority of the worker's device is left alone. ")
		TEXT("Otherwise, clamped to -7..7, the priority asked for that device relative to the process's other devices. Read once, when the worker's device is created."),
		ECVF_RenderThreadSafe);
	FSpoutMutex GSpoutLimitBudgetMutex{ESpoutLockRank::LimitBudget};
	int64 GSpoutLimitReserved = 0, GSpoutLimitPeak = 0, GSpoutLimitRejected = 0;
}

int32 SpoutLimits::MaxActiveStreams() { return FMath::Clamp(GSpoutLimitActive.GetValueOnAnyThread(),1,1024); }
int32 SpoutLimits::MaxPendingCommands() { return FMath::Clamp(GSpoutLimitPending.GetValueOnAnyThread(),1,4096); }
int32 SpoutLimits::MaxPendingPerStream() { return FMath::Clamp(GSpoutLimitPerStream.GetValueOnAnyThread(),1,64); }
int32 SpoutLimits::MaxConsumers() { return FMath::Clamp(GSpoutLimitConsumers.GetValueOnAnyThread(),1,1024); }
bool SpoutLimits::FrameBytes(int64 Width, int64 Height, EPixelFormat Format, int64& OutBytes)
{
	OutBytes = 0;
	if (SpoutValidation::ValidateDimensions(Width,Height) != SpoutValidation::EResult::Ok
		|| SpoutValidation::ValidatePixelFormat(Format) != SpoutValidation::EResult::Ok) return false;
	const int32 Limit = FMath::Clamp(GSpoutLimitDimension.GetValueOnAnyThread(),1,SpoutValidation::MaxTextureDimension);
	const int64 Bytes = Width * Height * GPixelFormats[Format].BlockBytes;
	if (Width > Limit || Height > Limit || Bytes > int64(FMath::Clamp(GSpoutLimitFrameMB.GetValueOnAnyThread(),1,2048))*1024*1024) return false;
	OutBytes = Bytes;
	return true;
}
uint32 SpoutLimits::AccessWaitMs() { return static_cast<uint32>(FMath::Clamp(GSpoutAccessWaitMs.GetValueOnAnyThread(),0,MaxAccessWaitMs)); }
int32 SpoutLimits::AsyncReceiveGpuPriority() { return FMath::Clamp(GSpoutAsyncReceiveGpuPriority.GetValueOnAnyThread(),-7,7); }
int64 SpoutLimits::RetainedBytes() { FSpoutScopeLock Lock(&GSpoutLimitBudgetMutex); return GSpoutLimitReserved; }
int64 SpoutLimits::PeakRetainedBytes() { FSpoutScopeLock Lock(&GSpoutLimitBudgetMutex); return GSpoutLimitPeak; }
int64 SpoutLimits::RejectedAllocations() { FSpoutScopeLock Lock(&GSpoutLimitBudgetMutex); return GSpoutLimitRejected; }
TSharedPtr<FSpoutResourceReservation,ESPMode::ThreadSafe> FSpoutResourceReservation::TryReserve(int64 Bytes)
{
	FSpoutScopeLock Lock(&GSpoutLimitBudgetMutex);
	const int64 Limit = int64(FMath::Clamp(GSpoutLimitRetainedMB.GetValueOnAnyThread(),1,65536))*1024*1024;
	if (Bytes <= 0 || Bytes > Limit || GSpoutLimitReserved > Limit-Bytes) { ++GSpoutLimitRejected; return nullptr; }
	GSpoutLimitReserved += Bytes; GSpoutLimitPeak = FMath::Max(GSpoutLimitPeak,GSpoutLimitReserved);
	return MakeShareable(new FSpoutResourceReservation(Bytes));
}
FSpoutResourceReservation::~FSpoutResourceReservation()
{
	FSpoutScopeLock Lock(&GSpoutLimitBudgetMutex);
	GSpoutLimitReserved -= Bytes;
	check(GSpoutLimitReserved >= 0);
}
