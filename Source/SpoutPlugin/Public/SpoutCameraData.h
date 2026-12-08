// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"
#include "Misc/FrameRate.h"

#include "SpoutCameraData.generated.h"

/**
 * The view a camera sender rendered for one frame, published with that frame when its Publish Camera Data option is on
 * (Get Spout Camera Data reads it on the receiving side). Unreal's conventions throughout: centimetres, left-handed with
 * Z up, rotation in degrees.
 */
USTRUCT(BlueprintType)
struct FSpoutCameraData
{
	GENERATED_BODY()

	/** The sending game's frame number when the view was rendered. Increases by one per engine frame. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	int64 Frame = 0;

	/** The sending world's time in seconds (game time: it stops while the game is paused and follows time dilation). */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	double Time = 0.0;

	/** The sending engine's timecode for the frame, as HH:MM:SS:FF. Empty when the sender has no timecode. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	FString Timecode;

	/** The frame rate Timecode counts in. Zero when Timecode is empty. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	FFrameRate TimecodeRate = FFrameRate(0, 1);

	/** Where the camera was, in world space. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	FVector Location = FVector::ZeroVector;

	/** Which way the camera faced, in world space. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	FRotator Rotation = FRotator::ZeroRotator;

	/** Horizontal field of view in degrees (perspective cameras). */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	float FieldOfView = 90.0f;

	/** True for an orthographic camera, which uses Ortho Width instead of Field Of View. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	bool bOrthographic = false;

	/** The width of an orthographic camera's view, in centimetres. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	float OrthoWidth = 0.0f;

	/**
	 * The size the view was rendered at, in pixels; Width / Height is its aspect ratio. The published frame has this
	 * size unless the sender's Size output option scales it.
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	int32 Width = 0;

	/** See Width. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout")
	int32 Height = 0;
};
