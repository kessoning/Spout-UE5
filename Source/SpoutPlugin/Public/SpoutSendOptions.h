// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Output options of a sender (alpha, format, colour, size, flip, frame-rate cap) and the alpha option of a receiver.
 * With every sender option at its default nothing is converted: the source is published as it is.
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutSendOptions.generated.h"

/** What a sender does with the alpha channel. */
UENUM(BlueprintType)
enum class ESpoutSendAlpha : uint8
{
	Unchanged UMETA(ToolTip = "Alpha is sent as the source holds it."),
	Opaque UMETA(ToolTip = "Alpha is sent as 1 (fully opaque). Use it when a receiver shows the picture as transparent or empty: a standard Unreal scene writes alpha 0 into a viewport."),
	Invert UMETA(ToolTip = "Alpha is sent as 1 - alpha. A Scene Capture 2D writes inverse opacity (0 where something was drawn); inverting turns it into opacity."),
	Premultiply UMETA(ToolTip = "Colour is multiplied by alpha, for receivers that expect premultiplied alpha. Alpha itself is unchanged."),
	Auto UMETA(DisplayName = "Auto (opaque for viewport and camera)",
		ToolTip = "Opaque for viewport and camera sources, whose alpha is not an opacity (a standard scene writes 0); unchanged for render targets.")
};

/** The pixel format a sender publishes. */
UENUM(BlueprintType)
enum class ESpoutSendFormat : uint8
{
	SameAsSource UMETA(DisplayName = "Same As Source", ToolTip = "The source's own format: 8-bit, 10-bit (a viewport by default) or 16-bit float."),
	Bgra8 UMETA(DisplayName = "8-bit (most compatible)",
		ToolTip = "8-bit BGRA, the format every Spout receiver accepts. Some receivers (the OBS Spout2 plugin, for example) are reported to accept 8-bit only."),
	Rgba16Float UMETA(DisplayName = "16-bit Float",
		ToolTip = "16-bit float RGBA: more precision and values above 1, for receivers that read float textures.")
};

/** The colour values a sender publishes. */
UENUM(BlueprintType)
enum class ESpoutSendColor : uint8
{
	Auto UMETA(DisplayName = "Auto (format convention)",
		ToolTip = "The usual convention for the format sent: 8-bit carries sRGB display values and 16-bit float linear values. With Publish As set to Same As Source the values are sent unchanged."),
	SRGB UMETA(DisplayName = "sRGB (match the viewport)",
		ToolTip = "sRGB display values, what the Unreal viewport shows: a receiver that expects display values (most do) shows the same picture. Linear sources (16-bit float and 10-bit render targets, 8-bit render targets with Force Linear Gamma) are encoded with the sRGB curve; viewports and sRGB 8-bit render targets already hold display values."),
	Linear UMETA(ToolTip = "Linear values, for receivers that work in linear light. Display sources (viewports, sRGB 8-bit render targets) are decoded with the sRGB curve.")
};

/** The size a sender publishes. */
UENUM(BlueprintType)
enum class ESpoutSendSize : uint8
{
	SameAsSource UMETA(DisplayName = "Same As Source", ToolTip = "The source's own size."),
	Percentage UMETA(ToolTip = "The source's size scaled by Size Percentage."),
	Fixed UMETA(DisplayName = "Fixed Size", ToolTip = "Exactly Fixed Size, whatever the source's size. The picture is stretched if the aspect ratios differ.")
};

/**
 * How a sender publishes its frames. The defaults send the source as it is, with no extra work. Any other value adds one
 * GPU pass per frame for this sender, which writes a copy of the frame with the options applied.
 */
USTRUCT(BlueprintType)
struct SPOUTPLUGIN_API FSpoutSendOptions
{
	GENERATED_BODY()

	/** What happens to alpha. Unchanged by default. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	ESpoutSendAlpha Alpha = ESpoutSendAlpha::Unchanged;

	/** The pixel format published. Same As Source by default. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", meta = (DisplayName = "Publish As"))
	ESpoutSendFormat PublishAs = ESpoutSendFormat::SameAsSource;

	/** The colour values published. Auto follows the convention of the format sent. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	ESpoutSendColor Color = ESpoutSendColor::Auto;

	/** The size published. Same As Source by default. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", meta = (DisplayName = "Output Size"))
	ESpoutSendSize Size = ESpoutSendSize::SameAsSource;

	/** Output Size Percentage: the published size as a percentage of the source's, 1 to 400. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout",
		meta = (EditCondition = "Size == ESpoutSendSize::Percentage", EditConditionHides, ClampMin = "1", ClampMax = "400", UIMin = "10", UIMax = "200", Units = "Percent"))
	float SizePercentage = 50.0f;

	/** Output Size Fixed Size: the published width and height in pixels. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout",
		meta = (EditCondition = "Size == ESpoutSendSize::Fixed", EditConditionHides))
	FIntPoint FixedSize = FIntPoint(1920, 1080);

	/** Publishes the picture upside down, for receivers that expect the first row at the bottom. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	bool bFlipVertically = false;

	/**
	 * The most frames per second published; 0 publishes every frame the game renders. A lower rate saves the copy (and,
	 * for a camera sender, the scene render) on the frames skipped. Receivers keep showing the last frame in between.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", meta = (ClampMin = "0", UIMin = "0", UIMax = "240", Units = "Hertz"))
	float MaxFrameRate = 0.0f;

	/**
	 * Signals the Spout frame sync event each time a frame is published, so receivers that wait for it (Spout's
	 * WaitFrameSync, or a Spout receiver here with Wait for Sender Sync) take each frame as soon as it is ready.
	 * Off by default: nothing is created for a sender that does not use it.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout", AdvancedDisplay, meta = (DisplayName = "Signal Frame Sync"))
	bool bSignalFrameSync = false;
};

/** What a receiver does with the alpha of the frames it receives. */
UENUM(BlueprintType)
enum class ESpoutReceiveAlpha : uint8
{
	Use UMETA(ToolTip = "Alpha is received as the sender publishes it."),
	Ignore UMETA(ToolTip = "Alpha is received as 1 (fully opaque), for senders whose alpha is not an opacity."),
	Invert UMETA(ToolTip = "Alpha is received as 1 - alpha, for a sender that publishes inverse opacity (a Scene Capture's, for example).")
};
