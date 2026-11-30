// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"

/**
 * Tells the two reasons apart for which Unreal stops updating the level in the editor, so that a paused Spout actor
 * names the one that applies:
 * - no level viewport is Realtime (the user's choice; Ctrl+R in the viewport resumes it);
 * - Unreal is in the background and Editor Preferences > General > Performance > Use Less CPU when in Background is
 *   on: the editor then takes every viewport out of Realtime until it has the focus again, and Ctrl+R does not help.
 *
 * In the second case the viewports report "not Realtime" exactly as in the first, so the cause is decided from what
 * was seen the last time Unreal was in the foreground.
 */
class FSpoutEditorPauseCause
{
public:
	/**
	 * Call at every check.
	 * @param bInBackground  Unreal has no focus and Use Less CPU when in Background is on
	 * @param bLevelTicks    a viewport showing the level is Realtime, so the level's actors tick
	 * @return true when the level does not tick now and the background setting is the reason
	 */
	bool Observe(bool bInBackground, bool bLevelTicks)
	{
		if (!bInBackground)
		{
			bLevelTickedInForeground = bLevelTicks;
		}
		return bInBackground && !bLevelTicks && bLevelTickedInForeground;
	}

private:
	// A level viewport is Realtime unless the user turned it off, so this is also the answer before the first check
	// in the foreground (an editor started in the background).
	bool bLevelTickedInForeground = true;
};
