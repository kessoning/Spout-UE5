// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"
#include "BaseMediaSource.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutSendOptions.h"

#include "SpoutMediaSource.generated.h"

/**
 * A Spout sender as a Media Source. Open it in a Media Player and the sender's frames reach the player's Media
 * Texture, where materials, Composure, Media Plates and anything else that takes a Media Texture can use them.
 *
 * The player receives through the same receiver session as the Spout receive nodes and the Spout Receiver actor, so
 * one sender is opened once however many of them read it, and Color Space, Alpha and Async Receive belong to that
 * session: the first accepted receive fixes them until the receiver closes. A player whose settings conflict with the
 * open session shows nothing and logs why.
 */
UCLASS(BlueprintType, hidecategories = (Platforms, Object), meta = (DisplayName = "Spout Media Source"))
class SPOUTMEDIA_API USpoutMediaSource : public UBaseMediaSource
{
	GENERATED_BODY()

public:
	/** The Spout sender to receive. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", meta = (DisplayName = "Sender Name"))
	FName SenderName;

	/** How the sender's pixel values are read, as on the receive node. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto;

	/** What happens to the alpha of each received frame, as on the receive node. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use;

	/**
	 * Receive without waiting for the sender's frame on the game thread, as on the receive node. Turn off for the
	 * synchronous receive, which shows each frame in the engine frame it was received in.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", AdvancedDisplay)
	bool bAsyncReceive = true;

	/** The URL scheme the Spout Media Source's player opens: spout://<sender name>. */
	static const TCHAR* const UrlScheme;

	/** Media option keys the player reads (int64 for the enums, bool for Async Receive). */
	static const FName ColorSpaceOption;
	static const FName AlphaOption;
	static const FName AsyncReceiveOption;

	//~ UMediaSource interface
	virtual FString GetUrl() const override;
	virtual bool Validate() const override;

	//~ IMediaOptions interface
	virtual FName GetDesiredPlayerName() const override;
	using Super::GetMediaOption;
	virtual bool GetMediaOption(const FName& Key, bool DefaultValue) const override;
	virtual int64 GetMediaOption(const FName& Key, int64 DefaultValue) const override;
	virtual bool HasMediaOption(const FName& Key) const override;
};
