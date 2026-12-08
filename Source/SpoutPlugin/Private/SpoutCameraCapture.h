// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * A camera's view rendered for a sender (Send From Camera on the Spout Sender actor, and the Spout Camera Sender
 * component): a Scene Capture 2D placed and set up like the camera, rendering on demand into the sender's own render
 * target. Game thread.
 *
 * The capture renders Final Color (with tone curve) in linear 16-bit float: the picture the viewport shows, before its
 * display encoding. The sender then publishes it as 8-bit display values by default (Publish As Same As Source), or as
 * 16-bit float linear values when asked (SpoutCameraCapture::ResolveOptions).
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutSendOptions.h"
#include "UObject/ObjectPtr.h"

class AActor;
class UCameraComponent;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
struct FSpoutCameraData;

namespace SpoutCameraCapture
{
	/** The size limits of a camera sender's frame, per side. */
	constexpr int32 MinSize = 16;
	constexpr int32 MaxSize = 16384;

	/** The camera of an actor: a Camera actor's own camera component, otherwise the first camera component on it. */
	UCameraComponent* FindCamera(const AActor* Actor);

	/** Settings a capture needs to render like the viewport, on demand only. Applied once, when the sender sets it up. */
	void Configure(USceneCaptureComponent2D& Capture);

	/** The size a camera sender renders: Resolution, with its height taken from the camera's aspect ratio when asked. */
	FIntPoint ResolveSize(FIntPoint Resolution, bool bMatchCameraAspectRatio, float CameraAspectRatio);

	/**
	 * Renders Camera's current view (location, rotation, field of view or orthographic width, aspect ratio, post-process
	 * settings: a Cine Camera's filmback, lens and focus included) with Capture into Target, which is created, or
	 * recreated at a new size, with Outer as its outer. Returns Target with the frame's render commands queued, or null
	 * with OutProblem set to a Status line. OutCameraData, when not null, receives the rendered view and size.
	 */
	UTextureRenderTarget2D* Render(USceneCaptureComponent2D& Capture, TObjectPtr<UTextureRenderTarget2D>& Target, UObject* Outer,
		UCameraComponent* Camera, FIntPoint Resolution, bool bMatchCameraAspectRatio, FString& OutProblem,
		FSpoutCameraData* OutCameraData = nullptr);

	/**
	 * A camera sender's options as Send applies them to its render target: Alpha Auto is opaque (a capture's alpha is not
	 * an opacity), and Publish As Same As Source means the viewport's look, 8-bit display values.
	 */
	FSpoutSendOptions ResolveOptions(const FSpoutSendOptions& Options);
}
