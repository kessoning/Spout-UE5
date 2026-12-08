// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * A sender's output options (FSpoutSendOptions) turned into what its frames need: nothing, or one conversion pass
 * (SpoutSendConvert.h) into a texture of the output's size and format, which is then published like a render target.
 * Also the frame-rate cap. No RHI work here: the render thread asks Resolve and records the pass itself.
 */
#pragma once

#include "CoreMinimal.h"
#include "PixelFormat.h"
#include "SpoutSendConvert.h"
#include "SpoutSendOptions.h"

namespace SpoutSendConversion
{
	/** Where a send's frames come from, for the options that depend on it. */
	enum class ESource : uint8
	{
		/** A render target: a camera sender's own, or the caller's. */
		RenderTarget,
		/** A viewport's or a window's back buffer, which holds display values. */
		Viewport,
		/** A view's scene colour before tone mapping: linear values whose alpha is not an image alpha. */
		SceneColor
	};

	/** What one send does with its source. */
	struct FPlan
	{
		/** False: the source is published as it is, with no pass. */
		bool bConvert = false;
		EPixelFormat OutputFormat = PF_Unknown;
		FIntPoint OutputSize = FIntPoint::ZeroValue;
		SpoutSendConvert::FParams Params;
	};

	/**
	 * Whether options with these values may change a frame from this source, without looking at the frame. False for
	 * the defaults, so a send with default options costs nothing more than a send without options.
	 */
	bool MayConvert(const FSpoutSendOptions& Options, ESource Source);

	/** The published size for a source of this size (at least 1 x 1). */
	FIntPoint ResolveOutputSize(const FSpoutSendOptions& Options, FIntPoint SourceSize);

	/**
	 * The plan for a source of this format, sRGB flag and size. Whether a source holds display or linear values follows
	 * the plugin's convention: viewports and 8-bit render targets with their sRGB flag hold display values; 8-bit
	 * render targets without it (Force Linear Gamma), 10-bit and 16-bit float render targets and scene colour hold
	 * linear values. Alpha Auto makes viewports and scene colour opaque and leaves render targets alone. An
	 * 8-bit sRGB source is read through its sRGB view, so the pass sees it linear and re-encodes when the output keeps
	 * display values.
	 */
	FPlan Resolve(const FSpoutSendOptions& Options, ESource Source, EPixelFormat SourceFormat, bool bSourceSrgb, FIntPoint SourceSize);

	/** A short description of a plan for the log, for example "1280x720 BGRA8, sRGB, alpha opaque, flipped". */
	FString Describe(const FPlan& Plan);
}

/**
 * The frame-rate cap of one sender (FSpoutSendOptions::MaxFrameRate). Frames are spaced by 1 / rate on average; a
 * frame may come up to 40% of an interval early, so a game whose frame times jitter around the interval does not skip
 * frames. A sender that falls behind by more than one interval starts again from now rather than sending a burst to
 * catch up. Each pacer is used by one thread: the game thread for Blueprint and actor senders, the render thread for
 * Media Captures.
 */
class FSpoutFramePacer
{
public:
	/** Whether a frame is due at Now (seconds). Always true with no cap (rate 0 or less). Changes nothing. */
	bool IsDue(double Now, float MaxFrameRate) const;

	/** Whether to send at Now. When true, the frame is counted and the next one scheduled. */
	bool TakeFrame(double Now, float MaxFrameRate);

private:
	double NextDue = -1.0;
	float Rate = 0.0f;
};
