// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
#pragma once

#include "CoreMinimal.h"
#include "SpoutStreamRegistry.h"
#include "SpoutThreadOwner.h"

namespace SpoutTest
{
	/**
	 * A stream entry's render state, read from a test on the game thread. Rendering commands are flushed first, so the
	 * rendering thread is not using the state while the test reads it. Read the returned reference at once: a command
	 * queued after this call may change the state again.
	 */
	template <typename EntryType>
	typename EntryType::FRenderState& RenderState(EntryType& Entry)
	{
		const SpoutThreadOwner::FScopedFlushedRenderingThread Flushed;
		return Entry.Render();
	}
}
