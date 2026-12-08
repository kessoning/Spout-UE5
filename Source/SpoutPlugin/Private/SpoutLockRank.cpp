// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
#include "SpoutLockRank.h"
#include "SpoutModule.h"
#include <atomic>

const TCHAR* SpoutLockRank::GetName(ESpoutLockRank Rank)
{
	switch (Rank)
	{
	case ESpoutLockRank::Session: return TEXT("Session");
	case ESpoutLockRank::PendingSenders: return TEXT("PendingSenders");
	case ESpoutLockRank::ViewportWindow: return TEXT("ViewportWindow");
	case ESpoutLockRank::ViewportSlot: return TEXT("ViewportSlot");
	case ESpoutLockRank::Registry: return TEXT("Registry");
	case ESpoutLockRank::Resource: return TEXT("Resource");
	case ESpoutLockRank::SpoutNames: return TEXT("SpoutNames");
	case ESpoutLockRank::FrameSync: return TEXT("FrameSync");
	case ESpoutLockRank::SpoutAccess: return TEXT("SpoutAccess");
	case ESpoutLockRank::NativeDeviceInit: return TEXT("NativeDeviceInit");
	case ESpoutLockRank::GpuRetirement: return TEXT("GpuRetirement");
	case ESpoutLockRank::NativeContext: return TEXT("NativeContext");
	case ESpoutLockRank::ReceiverOwnershipInstance: return TEXT("ReceiverOwnershipInstance");
	case ESpoutLockRank::ReceiverOwnership: return TEXT("ReceiverOwnership");
	case ESpoutLockRank::AsyncSendState: return TEXT("AsyncSendState");
	case ESpoutLockRank::AsyncSendFailure: return TEXT("AsyncSendFailure");
	case ESpoutLockRank::OutcomeLogFile: return TEXT("OutcomeLogFile");
	case ESpoutLockRank::OutcomeLog: return TEXT("OutcomeLog");
	case ESpoutLockRank::AsyncSendStreams: return TEXT("AsyncSendStreams");
	case ESpoutLockRank::AsyncReceiveState: return TEXT("AsyncReceiveState");
	case ESpoutLockRank::PublishExtras: return TEXT("PublishExtras");
	case ESpoutLockRank::SenderExtras: return TEXT("SenderExtras");
	case ESpoutLockRank::ReceiverExtras: return TEXT("ReceiverExtras");
	case ESpoutLockRank::ReceiveModeNote: return TEXT("ReceiveModeNote");
	case ESpoutLockRank::FrameSyncBackendPool: return TEXT("FrameSyncBackendPool");
	case ESpoutLockRank::LimitBudget: return TEXT("LimitBudget");
	case ESpoutLockRank::SlotLatch: return TEXT("SlotLatch");
	case ESpoutLockRank::SlotCapture: return TEXT("SlotCapture");
	case ESpoutLockRank::D3DContextInit: return TEXT("D3DContextInit");
	case ESpoutLockRank::InstrumentStart: return TEXT("InstrumentStart");
	case ESpoutLockRank::Instrument: return TEXT("Instrument");
	case ESpoutLockRank::InstrumentRegister: return TEXT("InstrumentRegister");
	case ESpoutLockRank::DebugCaptureSite: return TEXT("DebugCaptureSite");
	case ESpoutLockRank::DebugCapture: return TEXT("DebugCapture");
	case ESpoutLockRank::DebugCaptureId: return TEXT("DebugCaptureId");
	case ESpoutLockRank::ThreadOwnerReport: return TEXT("ThreadOwnerReport");
	case ESpoutLockRank::Count: break;
	}
	return TEXT("Unknown");
}

#if SPOUT_CHECK_LOCK_RANKS

namespace
{
	static_assert(uint32(ESpoutLockRank::Count) <= 64, "The reported-pair table holds one 64-bit row per rank");

	struct FHeldLock
	{
		const void* Lock;
		ESpoutLockRank Rank;
		int32 Depth;
	};

	// Plain data, so the thread-local storage is zero-initialised and needs no constructor or destructor per thread.
	struct FHeldLocks
	{
		static constexpr int32 Capacity = 16;
		FHeldLock Entries[Capacity];
		int32 Num;
		// Locks taken while the table was full. They are not checked, and their releases are not looked up.
		int32 Untracked;
	};

	thread_local FHeldLocks GHeldLocks;
	thread_local int32* GCaptureCount = nullptr;

	std::atomic<uint64> GReportedPairs[uint32(ESpoutLockRank::Count)];
	std::atomic<int64> GViolations{0};

	void ReportViolation(ESpoutLockRank Held, ESpoutLockRank Taken)
	{
		GViolations.fetch_add(1, std::memory_order_relaxed);
		const uint64 Bit = uint64(1) << uint32(Taken);
		if (GReportedPairs[uint32(Held)].fetch_or(Bit, std::memory_order_relaxed) & Bit)
		{
			return;
		}

		// The marker text is what the automation runner looks for in the log. The stack is logged for every new pair
		// rather than raised as an ensure, which reports only the first site and would bring up the crash reporter in
		// a user's Development build.
		UE_LOG(LogSpoutPlugin, Error, TEXT("Spout lock order violation: %s taken while holding %s"),
			SpoutLockRank::GetName(Taken), SpoutLockRank::GetName(Held));
		FDebug::DumpStackTraceToLog(TEXT("Call stack of the lock order report above:"), ELogVerbosity::Log);
	}
}

void SpoutLockRank::NoteAcquire(const void* Lock, ESpoutLockRank Rank)
{
	FHeldLocks& Held = GHeldLocks;

	// Taking a lock this thread already holds is recursion, which is ordered by the first acquisition.
	for (int32 Index = Held.Num - 1; Index >= 0; --Index)
	{
		if (Held.Entries[Index].Lock == Lock)
		{
			++Held.Entries[Index].Depth;
			return;
		}
	}

	// Report against the highest-ranked lock held, which is the one the new lock must follow.
	int32 Worst = INDEX_NONE;
	for (int32 Index = 0; Index < Held.Num; ++Index)
	{
		if (Held.Entries[Index].Rank >= Rank && (Worst == INDEX_NONE || Held.Entries[Index].Rank > Held.Entries[Worst].Rank))
		{
			Worst = Index;
		}
	}
	if (Worst != INDEX_NONE)
	{
		if (GCaptureCount)
		{
			++*GCaptureCount;
		}
		else
		{
			ReportViolation(Held.Entries[Worst].Rank, Rank);
		}
	}

	if (Held.Num < FHeldLocks::Capacity)
	{
		Held.Entries[Held.Num++] = FHeldLock{Lock, Rank, 1};
	}
	else
	{
		++Held.Untracked;
	}
}

void SpoutLockRank::NoteRelease(const void* Lock)
{
	FHeldLocks& Held = GHeldLocks;
	for (int32 Index = Held.Num - 1; Index >= 0; --Index)
	{
		if (Held.Entries[Index].Lock == Lock)
		{
			if (--Held.Entries[Index].Depth == 0)
			{
				// Locks are usually released in reverse order, but scopes may end in any order.
				for (int32 Move = Index; Move < Held.Num - 1; ++Move)
				{
					Held.Entries[Move] = Held.Entries[Move + 1];
				}
				--Held.Num;
			}
			return;
		}
	}
	if (Held.Untracked > 0)
	{
		--Held.Untracked;
	}
}

int64 SpoutLockRank::NumViolations()
{
	return GViolations.load(std::memory_order_relaxed);
}

#if SPOUT_WITH_TESTS
SpoutLockRank::FScopedCapture::FScopedCapture()
	: Previous(GCaptureCount)
{
	GCaptureCount = &Count;
}

SpoutLockRank::FScopedCapture::~FScopedCapture()
{
	GCaptureCount = Previous;
}
#endif

#endif // SPOUT_CHECK_LOCK_RANKS
