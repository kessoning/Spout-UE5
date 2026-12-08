// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * One receive stream's view of its sender's frame notifications.
 *
 * Built on the SDK's public calls only: GetNewFrame (is there something new since the caller's last call),
 * GetSenderFrame and IsFrameCountEnabled. This class holds the state and takes the answers of those calls
 * as arguments; FSpoutFrameSync makes the calls. Engine-free, like SpoutSdkSafety.h, so every transition
 * can be driven directly without the engine.
 *
 * The frame count is a notification hint and nothing more. It never identifies an image. Another
 * receiver's GetNewFrame lowers the semaphore for an instant, so a count read at any moment can be one
 * below the true one. No decision here rests on a count.
 *
 * State:
 *   owed            a transfer is owed and has not completed successfully
 *
 * Transitions (the methods below, one per event):
 *   an attempt begins (one read)          a new notification sets owed
 *   access refused                        nothing changes: owed survives to the next attempt
 *   the copy or its completion fails      nothing changes: owed survives
 *   the copy completes                    owed is cleared, here and only here
 *   a forced current frame                owed is set
 *   close, or open                        owed is forgotten
 *
 * GetNewFrame is destructive (it lowers the frame semaphore), so its answer is latched here rather than
 * asked again: a frame known to be new stays owed until a copy of it lands.
 *
 * Not thread-safe: the owner calls it under its own lock.
 */
#pragma once

#include <cstdint>

class FSpoutNotificationState
{
public:
	/** No count: frame counting is off or unavailable, or the sender has not published a count. */
	static constexpr std::int64_t NoCount = -1;

	/** Close, or Open of a name: owed is forgotten. */
	void Reset()
	{
		bOwed = false;
	}

	/** A new native source generation: the current image is owed whatever the SDK says. */
	void RequestCurrentFrame()
	{
		bOwed = true;
		++CurrentFrameRequests;
	}

	/** An attempt begins: its one read. bSdkNew is GetNewFrame's answer. Returns whether a transfer is owed. */
	bool BeginAttempt(bool bSdkNew)
	{
		if (bSdkNew)
		{
			bOwed = true;
			++Notifications;
		}
		return bOwed;
	}

	/**
	 * The copy completed successfully. The only place where owed is cleared. Returns whether the copy
	 * was owed, which is always true for a copy the receive path made: it copies only when owed.
	 */
	bool CompleteTransfer()
	{
		const bool bCounted = bOwed;
		bOwed = false;
		++Copies;
		return bCounted;
	}

	bool IsOwed() const { return bOwed; }

	/** Lifetime counters; never reset. Diagnostics, measurement logs and tests. */
	std::int64_t GetNotifications() const { return Notifications; }
	std::int64_t GetCopies() const { return Copies; }
	std::int64_t GetCurrentFrameRequests() const { return CurrentFrameRequests; }

private:
	bool bOwed = false;

	std::int64_t Notifications = 0;
	std::int64_t Copies = 0;
	std::int64_t CurrentFrameRequests = 0;
};
