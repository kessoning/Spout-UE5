// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"
#include "RHI.h"

class FRHICommandList;

/**
 * The passes behind a sender's output options and a receiver's alpha option. See Shaders/Private/SpoutSendConvert.usf.
 */
namespace SpoutSendConvert
{
	/** What happens to the colour values. */
	enum class EColorOp : uint32
	{
		None = 0,
		/** Linear values become sRGB display values. */
		LinearToSrgb = 1,
		/** sRGB display values become linear values. */
		SrgbToLinear = 2
	};

	/** What happens to alpha, after the colour. */
	enum class EAlphaOp : uint32
	{
		None = 0,
		/** Alpha becomes 1. */
		Opaque = 1,
		/** Alpha becomes 1 - alpha. */
		Invert = 2,
		/** Colour is multiplied by alpha. */
		Premultiply = 3
	};

	struct FParams
	{
		EColorOp ColorOp = EColorOp::None;
		EAlphaOp AlphaOp = EAlphaOp::None;
		bool bFlipVertically = false;
	};

	/**
	 * Records, on RHICmdList, one pass that fills all of Destination from all of Source with Params applied. When the
	 * sizes match, each pixel is one source texel, exactly; otherwise the source is filtered to Destination's size. Source
	 * must be shader-readable, Destination render-targetable. The caller states each resource's access before the pass;
	 * after it Source is in SRVMask and Destination in DestinationAfter. Render thread only. False, with nothing
	 * recorded, when the shader or a resource is unavailable.
	 */
	SPOUTPLUGINSHADERS_API bool Convert(FRHICommandList& RHICmdList,
		FRHITexture* Source, ERHIAccess SourceBefore,
		FRHITexture* Destination, ERHIAccess DestinationBefore, ERHIAccess DestinationAfter,
		const FParams& Params);

	/** What a receiver does with the alpha of each new frame, in place. */
	enum class EReceivedAlphaOp : uint32
	{
		/** Alpha becomes 1. */
		Ignore = 1,
		/** Alpha becomes 1 - alpha. */
		Invert = 2
	};

	/**
	 * Records, on RHICmdList, one pass that changes the alpha of every texel of Texture in place (its colour is not
	 * written), with fixed-function blending, so the texture is never read by a shader. Texture must be
	 * render-targetable. It is in Before when the pass starts and in After when it ends. Render thread only. False, with
	 * nothing recorded, when the shader or the texture is unavailable.
	 */
	SPOUTPLUGINSHADERS_API bool ApplyReceivedAlpha(FRHICommandList& RHICmdList, FRHITexture* Texture,
		ERHIAccess Before, ERHIAccess After, EReceivedAlphaOp Op);
}
