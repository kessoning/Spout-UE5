// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Declares the Spout frame sync event.
 *
 * The Spout SDK names one auto-reset Win32 event per sender, "<sender name>_Sync_Event", and
 * leaves the direction to the applications: usually the sender sets it after each frame and a
 * receiver waits for it, but the SDK also documents the reverse, where a receiver sets it and the
 * sender waits. Neither side blocks if the other never created the event.
 *
 * The plugin only uses the first direction, and only when the user opts in on both ends: a sender
 * with "Signal Frame Sync" sets the event after a frame is fully published, and an asynchronous
 * receiver with "Wait for Sender Sync" wakes on it instead of polling. The names are built from
 * the same bytes the SDK uses and passed to the ANSI Win32 calls the SDK uses, so the event is the
 * same kernel object in every Spout application.
 *
 * An auto-reset event wakes exactly one waiter per signal. With several receivers waiting on one
 * sender, the others fall back to their short poll; that is why the receive worker never waits on
 * the event without a timeout.
 *
 * Neither class is internally synchronised: each instance is opened, used and closed by its owner
 * on one thread at a time. SetEvent itself may be called from any thread.
 */
#pragma once

#include "CoreMinimal.h"

namespace SpoutSyncEvent
{
	/**
	 * Builds the null-terminated event name "<Utf8SenderName>_Sync_Event".
	 * Returns false, leaving OutName empty, if the sender name is empty or the result would not fit
	 * the 256-byte buffer the SDK formats the name into.
	 */
	bool MakeName(const ANSICHAR* Utf8SenderName, TArray<ANSICHAR>& OutName);
}

/** Sender side: creates or joins the sender's sync event and sets it once per published frame. */
class FSpoutSyncEventSignal
{
public:
	FSpoutSyncEventSignal() = default;
	~FSpoutSyncEventSignal();
	FSpoutSyncEventSignal(const FSpoutSyncEventSignal&) = delete;
	FSpoutSyncEventSignal& operator=(const FSpoutSyncEventSignal&) = delete;

	/** Creates the event, or opens it if another process created it first. Closes any previous event. */
	bool Open(const ANSICHAR* Utf8SenderName);
	void Close();
	bool IsOpen() const { return Handle != nullptr; }

	/** Sets the event. Call only after the frame's texture writes are complete and every lock is released. */
	void Signal() const;

private:
	void* Handle = nullptr;
};

/** Receiver side: opens the event a sender created so it can be waited on with other handles. */
class FSpoutSyncEventWaiter
{
public:
	FSpoutSyncEventWaiter() = default;
	~FSpoutSyncEventWaiter();
	FSpoutSyncEventWaiter(const FSpoutSyncEventWaiter&) = delete;
	FSpoutSyncEventWaiter& operator=(const FSpoutSyncEventWaiter&) = delete;

	/**
	 * Opens the sender's event if it exists. Never creates it: a receiver that created the event
	 * would make an SDK sender believe a receiver is asking it to wait.
	 */
	bool TryOpen(const ANSICHAR* Utf8SenderName);
	void Close();
	bool IsOpen() const { return Handle != nullptr; }

	/** The waitable handle, or null when the event is not open. */
	void* GetHandle() const { return Handle; }

	/** Waits up to TimeoutMilliseconds for a signal. Returns true only when the event was signalled. */
	bool Wait(uint32 TimeoutMilliseconds) const;

private:
	void* Handle = nullptr;
};
