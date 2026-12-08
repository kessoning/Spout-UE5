// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"
#include "MediaOutput.h"
#include "SpoutSendOptions.h"

#include "SpoutMediaOutput.generated.h"

/**
 * A Spout sender as a Media Output. A Media Capture made from it (Create Media Capture, then Capture Active Scene
 * Viewport or Capture Texture Render Target 2D) publishes what it captures as a Spout sender, with the same output
 * options, limits and stream list as the Spout send nodes. Stopping the capture closes the sender.
 *
 * The capture publishes the texture the Media Framework hands it; formats Spout cannot share are converted, 8-bit ones
 * to BGRA8 and wider ones to RGBA16F. The output requests the source's own size, so the whole viewport or render
 * target is published: Media Capture refuses a custom crop that starts away from the top-left corner, and the other
 * crop modes select the whole source.
 */
UCLASS(BlueprintType, meta = (DisplayName = "Spout Media Output"))
class SPOUTMEDIA_API USpoutMediaOutput : public UMediaOutput
{
	GENERATED_BODY()

public:
	USpoutMediaOutput();

	/** The name receivers see. Empty uses the name of this asset. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", meta = (DisplayName = "Sender Name"))
	FName SenderName;

	/** What is published, as on the send node. Publish As Same As Source keeps the captured texture's format when Spout can share it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", meta = (DisplayName = "Output Options"))
	FSpoutSendOptions OutputOptions;

	/** The sender name the capture publishes: Sender Name, or this asset's name when that is empty. */
	UFUNCTION(BlueprintPure, Category = "Spout")
	FName GetEffectiveSenderName() const;

	//~ UMediaOutput interface
	virtual bool Validate(FString& OutFailureReason) const override;
	virtual FIntPoint GetRequestedSize() const override;
	virtual EPixelFormat GetRequestedPixelFormat() const override;
	virtual EMediaCaptureConversionOperation GetConversionOperation(EMediaCaptureSourceType InSourceType) const override;

protected:
	virtual UMediaCapture* CreateMediaCaptureImpl() override;
};
