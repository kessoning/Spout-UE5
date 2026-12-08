// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * The narrow entry points the SpoutMedia module (Spout Media Source and Spout Media Output) uses to reach the core
 * send and receive paths. Internal: visible only to modules of this plugin, and not a stable API.
 *
 * Sending: PrepareSend runs on the game thread when a Media Capture frame is requested. It goes through the same
 * checks as a Blueprint send and returns a ticket, or null when nothing can be published. SendOnRenderThread then
 * publishes the captured texture from inside the capture's render pass, after the frame-rate limit and queue limits.
 * Those two are applied there rather than in PrepareSend because a capture may request frames it never captures: the
 * Media Framework asks for a ticket every frame and drops the ones a capture did not use 20 frames later.
 *
 * Receiving: Receive is the Blueprint receive with no material, owned by one Media Player. CopyFrame_RenderThread
 * copies the received texture into one of two textures in turn, so the Media Framework sees a different texture each
 * frame and uses it directly instead of copying it again.
 */
#pragma once

#include "CoreMinimal.h"
#include "PixelFormat.h"
#include "RHIResources.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutSendOptions.h"

class FRHICommandListImmediate;
class FSpoutResourceReservation;
class UTexture2D;

namespace SpoutMediaBridge
{
	/** What a Media Output captures, which decides how its pixels are interpreted by the output options. */
	enum class ESendSource : uint8
	{
		/** A render target (Media Capture of a render target). */
		RenderTarget,
		/** A viewport or the active game window, whose image holds display values. */
		Viewport,
		/** A view's scene colour before tone mapping (capture phases before it): linear values, no image alpha. */
		SceneColor
	};

	/** One frame accepted by PrepareSend and not yet published. Opaque; released on any thread. */
	struct FSendTicket;

	/**
	 * Game thread. Returns a ticket when the frame can be published, or null when it cannot: the name is invalid
	 * (logged, throttled) or Spout is unavailable.
	 * WorldContext, which may be null, attributes the stream to a world in the editor's stream list.
	 */
	SPOUTPLUGIN_API TSharedPtr<FSendTicket, ESPMode::ThreadSafe> PrepareSend(FName Name, const FSpoutSendOptions& Options, ESendSource Source, const UObject* WorldContext);

	/**
	 * Render thread, on the immediate command list. Publishes Source, a single-mip 2D texture in RGBA8, BGRA8, RGB10A2
	 * or RGBA16F, applying the ticket's output options. Source is in CopySrc when called and when this returns. A ticket
	 * is used once; a ticket whose stream was closed since PrepareSend is ignored, and so is a frame the frame-rate
	 * limit skips or the queue limits refuse.
	 */
	SPOUTPLUGIN_API void SendOnRenderThread(FRHICommandListImmediate& RHICmdList, FSendTicket& Ticket, FRHITexture* Source);

	/** Game thread. Closes the sender of this name, as Close Sender does. */
	SPOUTPLUGIN_API void CloseSender(FName Name);

	/**
	 * Game thread. Receives the named sender for Consumer, as the receive node does with no material, and returns the
	 * receiver's texture, which exists once the sender is known. Consumer holds the receiver open until ReleaseReceiver.
	 * The session's Async Receive, color space and alpha settings are fixed by its first accepted receive.
	 */
	SPOUTPLUGIN_API bool Receive(FName Name, ESpoutColorSpace ColorSpace, ESpoutReceiveAlpha Alpha, bool bAsyncReceive, const UObject* Consumer,
		UTexture2D*& OutTexture, ESpoutReceiveResult& OutResult);

	/** Game thread. Releases Consumer's hold on the receiver; the receiver closes when nothing else uses it. */
	SPOUTPLUGIN_API void ReleaseReceiver(FName Name, const UObject* Consumer);

	/** A short description of a receive result, for logs and the details panel. */
	SPOUTPLUGIN_API FString DescribeResult(ESpoutReceiveResult Result);

	/** Whether Name is a usable Spout sender name, by the rule the send and receive nodes apply. Any thread. */
	SPOUTPLUGIN_API bool IsValidSenderName(FName Name, FString* OutReason = nullptr);

	/** Two textures that received frames are copied into in turn. Render thread only. */
	struct FFramePool
	{
		FTextureRHIRef Textures[2];
		TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> Reservations[2];
		int32 Next = 0;
	};

	/** A frame copied by CopyFrame_RenderThread. */
	struct FCopiedFrame
	{
		FTextureRHIRef Texture;
		FIntPoint Size = FIntPoint::ZeroValue;
		EPixelFormat Format = PF_Unknown;
		bool bSRGB = false;
	};

	/**
	 * Render thread. Copies Source, a receiver's texture, into the pool's next texture, which is (re)created to match it
	 * and counted against r.Spout.MaxRetainedMiB. Returns the copy, left in SRVMask, or an empty frame when Source is
	 * missing or unsupported or the memory budget has no room (logged, throttled).
	 */
	SPOUTPLUGIN_API FCopiedFrame CopyFrame_RenderThread(FRHICommandListImmediate& RHICmdList, FRHITexture* Source, FFramePool& Pool);
}
