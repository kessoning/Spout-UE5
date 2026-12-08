// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Declares the RHI resource-state contract for every Spout copy.
 *
 * A Spout copy has to put a UE-tracked resource into a copy state, copy it to or from a shared
 * slot, and put it back. Three separate declarations have to agree for that to be correct:
 *
 *   1. the access this plugin claims the resource was in before the copy;
 *   2. the access the copy itself needs;
 *   3. the access the resource is left in afterwards.
 *
 * All three live in one pure function rather than as literals at each call site. Spread across
 * call sites they drift, and the failure is quiet: declaring the viewport source as starting in
 * Present is wrong on every engine in the supported matrix, and restoring it to Present
 * invalidates the engine's own follow-up transition. As one function the contract is a single
 * thing that can be stated and checked.
 *
 * The rule behind the table:
 *
 *   - The access a resource was in BEFORE this plugin touched it is declared Unknown whenever this
 *     plugin does not own it. That is every source and every destination here. Unknown is the
 *     RHI's documented answer for exactly this case -- it resolves the barrier from the RHI's own
 *     whole-resource tracking rather than from a guess -- and it is used only where the guess would
 *     otherwise be wrong, never as a blanket.
 *   - The access AFTER the bracket is always declared from the copy state, because this plugin is
 *     what put the resource there and nothing else has touched it in between. No exit transition
 *     ever declares Unknown.
 */
#pragma once

#include "CoreMinimal.h"
// RHIAccess.h, not RHIDefinitions.h: ERHIAccess is declared there on every engine from 5.3 to 5.8,
// and including it directly keeps this header free of the rest of the RHI's definitions.
#include "RHIAccess.h"

namespace SpoutRHIState
{
	/** Which resource, in which direction, is being bracketed for a Spout copy. */
	enum class EResourceRole : uint8
	{
		/**
		 * The Slate viewport back buffer, read by the viewport sender.
		 *
		 * Its access at OnBackBufferReadyToPresent time is not contractual across the supported
		 * engines: UE 5.3 and 5.4 transition it to SRVGraphics immediately before the broadcast,
		 * while 5.5 onwards moved the broadcast into PresentWindow_RenderThread with no transition
		 * attached, leaving whatever RDG produced. Other delegate subscribers run in the same
		 * broadcast and may change it again.
		 */
		ViewportBackBuffer,

		/** A caller-supplied UTextureRenderTarget2D read by the sender. */
		SenderRenderTarget,

		/** The plugin-owned UTexture2D written by the receiver. */
		ReceiverTexture,

		/** A caller-supplied UTextureRenderTarget2D written by the receiver. */
		ReceiverRenderTarget,
		/**
		 * The source texture of a Spout Media Output capture, read inside a render-graph pass.
		 *
		 * The render graph has already put it in CopySrc for the pass and tracks it as such, so
		 * this is the one role whose previous access is known: the bracket neither enters nor
		 * leaves another state, and the copy issues no transition on it at all.
		 */
		MediaCaptureSource
	};

	/** The complete state bracket for one role. */
	struct FCopyBracket
	{
		/** Declared previous access when entering the copy state. Unknown for every role the plugin does not hold inside a render-graph pass. */
		ERHIAccess EntryBefore = ERHIAccess::Unknown;

		/** The access the copy needs. */
		ERHIAccess CopyAccess = ERHIAccess::Unknown;

		/** The access the resource is left in. Never Unknown. */
		ERHIAccess ExitAfter = ERHIAccess::Unknown;

		/** True when this role is read from (a sender source) rather than written to. */
		bool bIsCopySource = false;
	};

	/** The one definition of the bracket for each role. */
	FCopyBracket GetCopyBracket(EResourceRole Role);

	/** Role name, for diagnostic messages. */
	const TCHAR* ToString(EResourceRole Role);
}
