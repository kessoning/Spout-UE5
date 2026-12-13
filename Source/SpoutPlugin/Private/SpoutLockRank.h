// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "Misc/ScopeRWLock.h"

// Rank checks run in builds with checks (Debug and Development) and compile out of Test and Shipping builds.
#ifndef SPOUT_CHECK_LOCK_RANKS
#define SPOUT_CHECK_LOCK_RANKS DO_CHECK
#endif

/**
 * The plugin's lock order: one table, checked at run time.
 *
 * Every lock the plugin owns is an FSpoutMutex or FSpoutRWLock created with a rank from this enum. A thread may take
 * a lock only while every lock it already holds has a lower rank. Taking the same lock again is allowed, because
 * FCriticalSection is recursive; two different locks of the same rank (two streams' resource locks, say) may not be
 * held together. In builds with checks each thread records the locks it holds, and a lock taken out of order is
 * logged as an error with the call stack, once per pair of ranks, so the automation test that reaches it fails.
 *
 * The Spout access mutex is a named, cross-process mutex owned by the Spout SDK. FSpoutTextureAccessScope records it
 * under SpoutAccess for as long as it holds access, so the native context lock taken for a copy is checked against it.
 * Acquiring it is the one wait the table does not order: FSpoutFrameSync holds its own lock (FrameSync, ranked above
 * SpoutAccess) across that wait. This cannot deadlock, because the wait is bounded by the access timeout and the
 * frame sync refuses a second acquire while it already holds access.
 *
 * Leaf locks take nothing else while held. They still have distinct ranks, so that the few that nest (the
 * asynchronous send's state lock and its outcome log) are ordered as well.
 *
 * Outside this table: the Spout Media module's sample lock, which guards one pointer and calls nothing while held.
 */
enum class ESpoutLockRank : uint8
{
	/**
	 * The viewport sender's shared-slot send (SpoutSender.cpp). Held across the whole send of the viewport's image, which
	 * checks each name with the session and takes the registry and resource locks, so it ranks before the session. It is
	 * only ever taken with no other lock held.
	 */
	ViewportSlot,
	/** FSpoutSession::Mutex. Sender installation runs under it and takes the registry and resource locks. */
	Session,
	/** FSpoutPendingSenders::Mutex: the names whose sender installation is queued. */
	PendingSenders,
	/** The viewport sender's window state (SpoutSender.cpp). */
	ViewportWindow,
	/** FSpoutStreamRegistry::Mutex: the map of streams. Entries are destroyed after it is released. */
	Registry,
	/** FSpoutStreamEntry::ResourceMutex: one stream's shared texture, handle, registration and slots. */
	Resource,
	/** FSpoutD3DContext::SpoutMutex: the Spout SDK's process-wide sender-name list. */
	SpoutNames,
	/** The Spout named access mutex (cross-process), held by FSpoutTextureAccessScope. */
	SpoutAccess,
	/**
	 * FSpoutD3DContext::InitMutex: the Spout SDK objects and the interop state. Queried under the stream locks, and
	 * held while initialization and shutdown create and destroy the native device, the debug capture and the pools.
	 */
	D3DContextInit,
	/** The shared-slot paths' latched interop state. Latching creates the native device, once, during initialization. */
	SlotLatch,
	/** FSpoutNativeDevice::InitMutex: creation and teardown of the native D3D11 device. */
	NativeDeviceInit,
	/** FSpoutGpuRetirement::Mutex: retired GPU objects waiting for their last use to finish. */
	GpuRetirement,
	/** FSpoutNativeDevice::ContextMutex: the native D3D11 immediate context, for a copy, its signal and its flush. */
	NativeContext,
	/**
	 * FSpoutFrameSync::Mutex: one stream's frame count and access state. Taken inside an access scope and under the
	 * native context lock, and takes only the frame-sync backend pool. Held across the bounded access wait.
	 */
	FrameSync,

	// Leaves.

	/** FSpoutReceiverOwnership::InstanceMutex: the ownership table's singleton. */
	ReceiverOwnershipInstance,
	/** FSpoutReceiverOwnership::Mutex: textures and material bindings the plugin created for receivers. */
	ReceiverOwnership,
	/** FSpoutAsyncSendStream::StateMutex: one asynchronous send's ring and bookkeeping. */
	AsyncSendState,
	/** FSpoutAsyncSendStream::FailureMutex: the reason an asynchronous send stopped. */
	AsyncSendFailure,
	/** The asynchronous send outcome log's file (development builds). */
	OutcomeLogFile,
	/** The asynchronous send outcome log's queue (development builds). */
	OutcomeLog,
	/** The process's list of asynchronous send streams. */
	AsyncSendStreams,
	/** FSpoutAsyncStream::StateMutex: one asynchronous receive's slots and bookkeeping. */
	AsyncReceiveState,
	/** FSpoutSenderPublishExtras::Mutex: per-frame data waiting to be published with a sender's frame. */
	PublishExtras,
	/** The table of per-frame data set for senders (SpoutSenderExtras.cpp). */
	SenderExtras,
	/** The table of per-frame data read from senders (SpoutReceiverExtras.cpp). */
	ReceiverExtras,
	/** FSpoutReceiverEntry's note on why Async Receive is not in use. */
	ReceiveModeNote,
	/** The pool of recycled Spout SDK frame-sync objects. */
	FrameSyncBackendPool,
	/** The VRAM budget for shared resources (SpoutLimits.cpp). */
	LimitBudget,
	/** The shared-slot paths' diagnostic capture of the last copy. */
	SlotCapture,
	/** The timing instrumentation's registered streams. Registration queues a line, so it is taken first. */
	InstrumentRegister,
	/** The timing instrumentation's start request. */
	InstrumentStart,
	/** The timing instrumentation's records. */
	Instrument,
	/** The D3D diagnostics' per-site state. */
	DebugCaptureSite,
	/** The D3D diagnostics' capture state. */
	DebugCapture,
	/** The D3D diagnostics' resource names. */
	DebugCaptureId,
	/** The thread-ownership checks' record of the violations already reported. */
	ThreadOwnerReport,

	Count
};

namespace SpoutLockRank
{
	const TCHAR* GetName(ESpoutLockRank Rank);

#if SPOUT_CHECK_LOCK_RANKS
	/** Records that the calling thread is about to take Lock, and reports it if a lock it holds has a rank as high. */
	void NoteAcquire(const void* Lock, ESpoutLockRank Rank);
	/** Records that the calling thread released Lock. */
	void NoteRelease(const void* Lock);
	/** Out-of-order acquisitions in this process so far. */
	int64 NumViolations();

#if SPOUT_WITH_TESTS
	/** Tests only: while one exists, out-of-order acquisitions on this thread are counted here and not reported. */
	class FScopedCapture
	{
	public:
		FScopedCapture();
		~FScopedCapture();
		FScopedCapture(const FScopedCapture&) = delete;
		FScopedCapture& operator=(const FScopedCapture&) = delete;

		int32 Num() const { return Count; }

	private:
		int32 Count = 0;
		int32* Previous = nullptr;
	};
#endif
#endif
}

/** A recursive critical section with a rank in the plugin's lock order. */
class FSpoutMutex
{
public:
	explicit FSpoutMutex(ESpoutLockRank InRank)
		: Rank(InRank)
	{
	}

	FSpoutMutex(const FSpoutMutex&) = delete;
	FSpoutMutex& operator=(const FSpoutMutex&) = delete;

	void Lock()
	{
#if SPOUT_CHECK_LOCK_RANKS
		// Checked before the wait, so an inversion is reported even when it then deadlocks.
		SpoutLockRank::NoteAcquire(this, Rank);
#endif
		Section.Lock();
	}

	void Unlock()
	{
		Section.Unlock();
#if SPOUT_CHECK_LOCK_RANKS
		SpoutLockRank::NoteRelease(this);
#endif
	}

	ESpoutLockRank GetRank() const { return Rank; }

private:
	FCriticalSection Section;
	const ESpoutLockRank Rank;
};

/** Holds an FSpoutMutex for the scope. */
class FSpoutScopeLock
{
public:
	explicit FSpoutScopeLock(FSpoutMutex* InMutex)
		: Mutex(InMutex)
	{
		check(Mutex);
		Mutex->Lock();
	}

	~FSpoutScopeLock()
	{
		Mutex->Unlock();
	}

	FSpoutScopeLock(const FSpoutScopeLock&) = delete;
	FSpoutScopeLock& operator=(const FSpoutScopeLock&) = delete;

private:
	FSpoutMutex* Mutex;
};

/** A reader-writer lock (not recursive) with a rank in the plugin's lock order. */
class FSpoutRWLock
{
public:
	explicit FSpoutRWLock(ESpoutLockRank InRank)
		: Rank(InRank)
	{
	}

	FSpoutRWLock(const FSpoutRWLock&) = delete;
	FSpoutRWLock& operator=(const FSpoutRWLock&) = delete;

	void ReadLock()
	{
#if SPOUT_CHECK_LOCK_RANKS
		SpoutLockRank::NoteAcquire(this, Rank);
#endif
		Lock.ReadLock();
	}

	void ReadUnlock()
	{
		Lock.ReadUnlock();
#if SPOUT_CHECK_LOCK_RANKS
		SpoutLockRank::NoteRelease(this);
#endif
	}

	void WriteLock()
	{
#if SPOUT_CHECK_LOCK_RANKS
		SpoutLockRank::NoteAcquire(this, Rank);
#endif
		Lock.WriteLock();
	}

	void WriteUnlock()
	{
		Lock.WriteUnlock();
#if SPOUT_CHECK_LOCK_RANKS
		SpoutLockRank::NoteRelease(this);
#endif
	}

private:
	FRWLock Lock;
	const ESpoutLockRank Rank;
};

/** Holds an FSpoutRWLock for reading or writing for the scope. */
class FSpoutRWScopeLock
{
public:
	FSpoutRWScopeLock(FSpoutRWLock& InLock, FRWScopeLockType InType)
		: Lock(InLock)
		, Type(InType)
	{
		if (Type == SLT_ReadOnly)
		{
			Lock.ReadLock();
		}
		else
		{
			Lock.WriteLock();
		}
	}

	~FSpoutRWScopeLock()
	{
		if (Type == SLT_ReadOnly)
		{
			Lock.ReadUnlock();
		}
		else
		{
			Lock.WriteUnlock();
		}
	}

	FSpoutRWScopeLock(const FSpoutRWScopeLock&) = delete;
	FSpoutRWScopeLock& operator=(const FSpoutRWScopeLock&) = delete;

private:
	FSpoutRWLock& Lock;
	FRWScopeLockType Type;
};
