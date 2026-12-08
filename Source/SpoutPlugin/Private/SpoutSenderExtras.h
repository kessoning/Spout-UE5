// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * What a sender publishes beside its texture: per-frame data (the SDK's "<sender>_map" buffer, SpoutFrameData.h) and
 * the frame sync signal (the SDK's "<sender>_Sync_Event", SpoutSyncEvent.h).
 *
 * Two halves, on two sides of the frame's journey:
 *
 *   - SpoutSenderExtras: what the game asked for, per sender name. Set on the game thread (Set Spout Frame Data, the
 *     sender's Signal Frame Sync option, a camera's published data) and read by any thread. A render-target send
 *     captures it when the frame is queued, so the data a frame carries is the data set before that frame's send.
 *     Viewport sends read it when the frame is published.
 *
 *   - FSpoutSenderPublishExtras: the named objects themselves, owned by the shared sender entry. The publishing thread
 *     (the render thread for the synchronous send, the asynchronous sender's worker otherwise) writes the data inside
 *     the texture access, immediately before the frame is announced, and signals the sync event once access has been
 *     given back, so a receiver woken by the event can take the texture at once.
 *
 * Nothing is created for a name that uses neither: no mapping, no mutex, no event, and the publish path only checks
 * one atomic counter.
 */

#pragma once

#include "CoreMinimal.h"
#include "SpoutLockRank.h"
#include "HAL/CriticalSection.h"
#include "SpoutFrameData.h"
#include "SpoutSyncEvent.h"

/** One frame-data payload: UTF-8 bytes without a terminator, and the buffer size the sender asked for. */
struct FSpoutFramePayload
{
	TArray<ANSICHAR> Bytes;
	int32 CapacityBytes = SpoutFrameData::DefaultCapacityBytes;
};

using FSpoutFramePayloadPtr = TSharedPtr<const FSpoutFramePayload, ESPMode::ThreadSafe>;

/** What one published frame carries besides its texture. */
struct FSpoutSendExtras
{
	/** The data to write with the frame; null when the name has none. */
	FSpoutFramePayloadPtr FrameData;
	bool bSignalFrameSync = false;
	/** True when the send captured these when it was queued; false means "read them when the frame is published". */
	bool bCaptured = false;

	bool IsEmpty() const { return !FrameData.IsValid() && !bSignalFrameSync; }
};

namespace SpoutSenderExtras
{
	enum class ESetFrameDataResult : uint8
	{
		Set,
		InvalidName,
		/** The text, encoded as UTF-8, does not fit the buffer size. Nothing changed. */
		TooLarge
	};

	/**
	 * Game thread. Sets the text published with this name's next frames, until it is set again or the sender closes.
	 * Empty text publishes an empty buffer (it does not stop the buffer). CapacityBytes is clamped to
	 * [MinCapacityBytes, MaxCapacityBytes] and takes effect when the buffer is created, which is at the first frame
	 * published after the first call: a later, different size is used once the sender has been closed and opened again.
	 */
	ESetFrameDataResult SetFrameData(FName SenderName, const FString& Text, int32 CapacityBytes);

	/** Game thread. Turns the frame sync signal on or off for this name's next frames. */
	void SetFrameSync(FName SenderName, bool bEnabled);

	/** Game thread. Puts back what Capture returned for this name, when a name is published again without closing. */
	void Restore(FName SenderName, const FSpoutSendExtras& Extras);

	/** Game thread. Forgets everything set for this name; part of closing the sender. */
	void Forget(FName SenderName);

	/** Game thread. Forgets every name; part of the session's stop. */
	void Reset();

	/** Any thread. The name's current extras (empty when it has none), marked captured. */
	FSpoutSendExtras Capture(FName SenderName);

	/** Any thread. True when no name has extras, which lets every publish skip the lookup. */
	bool IsUnused();

	/** Size actually used for a requested buffer size, rounded up to whole 4 KB pages. */
	int32 ResolveCapacity(int32 RequestedBytes);
}

/**
 * The named objects one sender publishes besides its texture. Owned by the shared sender entry; used by whichever
 * thread publishes that entry's frames. Its own lock is a leaf: nothing else is taken while it is held.
 */
class FSpoutSenderPublishExtras
{
public:
	/**
	 * Inside the texture access, immediately before the frame is announced. Writes the frame's data when it differs
	 * from what was last written. A buffer that is busy (a reader holds it past the short wait) keeps the previous
	 * data and is written with a later frame. Extras that were not captured are read here.
	 */
	void BeforePublish(FName SenderName, const ANSICHAR* Utf8SenderName, const FSpoutSendExtras& Extras);

	/** After the frame has been announced and the texture access given back: signals the frame sync event. */
	void AfterPublish(FName SenderName, const ANSICHAR* Utf8SenderName, const FSpoutSendExtras& Extras);

	/** Closes the buffer and the event; the entry's resources are being released. */
	void Close();

private:
	FSpoutSendExtras Resolve(FName SenderName, const FSpoutSendExtras& Extras) const;

	FSpoutMutex Mutex{ESpoutLockRank::PublishExtras};
	FSpoutFrameDataWriter Writer;
	FSpoutSyncEventSignal Signal;
	/** The payload last written, compared by identity: a new Set Spout Frame Data call is a new payload. */
	FSpoutFramePayloadPtr LastWritten;
	bool bWriterFailed = false;
	bool bTooLargeLogged = false;
	bool bSignalFailed = false;
};
