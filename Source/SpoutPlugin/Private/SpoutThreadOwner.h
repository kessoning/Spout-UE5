// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
#pragma once

#include "CoreMinimal.h"
#include "SpoutLockRank.h"

// Ownership checks run in builds with checks (Debug and Development) and compile out of Test and Shipping builds.
#ifndef SPOUT_CHECK_THREAD_OWNERS
#define SPOUT_CHECK_THREAD_OWNERS DO_CHECK
#endif

/** The thread that owns a group of fields: only that thread reads or writes them, so they need no lock. */
enum class ESpoutThreadOwner : uint8
{
	/** The game thread. */
	GameThread,
	/**
	 * The rendering thread, and the threads it hands its work to. With threaded rendering this is any thread but the
	 * game thread; without it, the game thread renders and owns this state too.
	 */
	RenderingThread,
};

/**
 * Run-time checks for state that a single thread owns.
 *
 * A stream entry groups the fields that only the game thread or only the rendering thread touches, and hands them out
 * through an accessor that calls Check. In builds with checks, an access from another thread is logged as an error with
 * the call stack, once per group, so the automation test that reaches it fails. The entry's own construction and
 * release run when no other thread can hold it, and use the fields directly.
 *
 * The checks compare thread ids rather than calling IsInGameThread or IsInParallelRenderingThread: in builds with
 * checks those raise an engine ensure of their own when a thread's task tag disagrees with its id, and a worker thread
 * the plugin owns has no tag.
 */
namespace SpoutThreadOwner
{
	/** Whether the calling thread may touch state owned by Owner. */
	bool IsCurrent(ESpoutThreadOwner Owner);

	/** Reports state touched off its owning thread: logged once per group, or counted under an FScopedCapture. */
	void ReportViolation(const TCHAR* State, ESpoutThreadOwner Owner);

	const TCHAR* GetName(ESpoutThreadOwner Owner);

	inline void Check(const TCHAR* State, ESpoutThreadOwner Owner)
	{
#if SPOUT_CHECK_THREAD_OWNERS
		if (!IsCurrent(Owner))
		{
			ReportViolation(State, Owner);
		}
#endif
	}

	/**
	 * For automation tests on the game thread: flushes rendering commands, then lets this thread use state the rendering
	 * thread owns until the scope ends. The flush is what makes that safe: the rendering thread has finished every command
	 * queued before it, and runs nothing new until a command is queued again.
	 */
	class FScopedFlushedRenderingThread
	{
	public:
		FScopedFlushedRenderingThread();
		~FScopedFlushedRenderingThread();
		FScopedFlushedRenderingThread(const FScopedFlushedRenderingThread&) = delete;
		FScopedFlushedRenderingThread& operator=(const FScopedFlushedRenderingThread&) = delete;
	};

	/**
	 * For automation tests: while in scope, violations on the calling thread are counted here instead of logged, so a
	 * test can prove that a check fires without failing the run.
	 */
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
}
