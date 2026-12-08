// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * What a receiver takes from a sender besides its texture: the sender's per-frame data (the SDK's "<sender>_map"
 * buffer, SpoutFrameData.h) and the sender's frame sync signal (the SDK's "<sender>_Sync_Event", SpoutSyncEvent.h).
 *
 * Both are opt-in per name and cost nothing for a receiver that does not ask for them. The data is read on the game
 * thread when it is asked for, so it is the sender's latest data, which can be a frame newer than the texture the
 * receiver last copied. The sync signal is used by the asynchronous receive's worker, which then waits for the sender's
 * signal instead of polling; the synchronous receive copies once per game frame and has nothing to wait for.
 */

#pragma once

#include "CoreMinimal.h"

namespace SpoutReceiverExtras
{
	/**
	 * Game thread. Reads the frame data the sender publishes with its frames. False when the sender publishes none
	 * (or is not running); OutText is then emptied. A buffer briefly held by the sender keeps the last text read.
	 */
	bool GetFrameData(FName SenderName, FString& OutText);

	/**
	 * Game thread. Whether the asynchronous receive of this name waits for the sender's frame sync signal. Applies
	 * from the next poll of its worker; cleared when the receiver closes.
	 */
	void SetWaitForSenderSync(FName SenderName, bool bWait);

	/** Any thread. A counter that changes whenever any name's Wait for Sender Sync changes: a cheap "re-read" check. */
	uint32 GetSyncSettingsVersion();

	/** Any thread. Whether this name's asynchronous receive waits for the sender's frame sync signal. */
	bool WantsSenderSync(FName SenderName);

	/** Game thread. Closes the name's data buffer and forgets its settings; part of closing the receiver. */
	void Forget(FName SenderName);

	/** Game thread. Forgets every name; part of the session's stop. */
	void Reset();
}
