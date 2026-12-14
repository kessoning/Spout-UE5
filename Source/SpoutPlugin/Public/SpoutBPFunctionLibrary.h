// Copyright (c) 2023 RockmanZuyi
// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Blueprint-facing API and data types for Spout send/receive, implemented in SpoutBPFunctionLibrary.cpp
 * and backed by the private sender/receiver and D3D interop systems.
 */
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInterface.h"
#include "SpoutCameraData.h"
#include "SpoutSendOptions.h"
#include "SpoutBPFunctionLibrary.generated.h"

UENUM(BlueprintType)
enum class ESpoutType : uint8
{
	// Publishes a shared DX texture to other Spout clients.
	Sender,
	// Consumes a shared DX texture from another Spout client.
	Receiver
};

/*
 * Where a Spout sender's frames come from. Notes for maintainers (the user-facing text is each value's ToolTip):
 * - GameViewport (0): the active game viewport's back buffer (render thread only), sent as it is: display (sRGB-encoded)
 *   values, 10-bit by default; a receiving Unreal should use Color Space sRGB. It is the whole window that shows the game
 *   viewport: in a packaged game that is the game, in Play In Editor (embedded in the level editor) the whole editor window.
 * - TextureRenderTarget2D (1): a user-provided UTextureRenderTarget2D.
 * - GameViewportOnly (2): appended, so the numeric values above are unchanged. The game viewport's own
 *   rectangle is copied on the GPU out of its window's back buffer, so in Play In Editor no editor toolbar or panel is
 *   included; everything drawn inside the game viewport is (the scene, the HUD/Canvas, UMG widgets added to the viewport).
 *   Display values, like GameViewport.
 * - Camera (3): appended. A source of the Spout Sender actor (and the Spout Camera Sender component, which always uses
 *   it): a camera's view rendered by a Scene Capture into the sender's own render target. The Spout Sender node refuses
 *   it, because a Blueprint call names no camera.
 */
UENUM(BlueprintType)
enum class ESpoutSendTextureFrom : uint8
{
	GameViewport UMETA(DisplayName = "Game Viewport (Whole Window)",
		ToolTip = "Sends the whole back buffer of the window that shows the game viewport. In a packaged or standalone game that is the game. In Play In Editor it is the whole editor window, toolbars and panels included; use Game Viewport Only to send just the game."),
	TextureRenderTarget2D UMETA(DisplayName = "Texture Render Target 2D",
		ToolTip = "Sends the Texture Render Target 2D you connect (for example from a Scene Capture 2D)."),
	GameViewportOnly UMETA(DisplayName = "Game Viewport Only",
		ToolTip = "Sends only the rendered game viewport, without the editor's toolbars and panels when playing in the editor. Includes everything drawn inside the game viewport (scene, HUD, UMG widgets on the viewport). Only while the game is running: there is no game viewport outside Play."),
	Camera UMETA(DisplayName = "Camera",
		ToolTip = "Spout Sender actor only: renders the view of the camera chosen in its Camera section and sends it. The Spout Sender node refuses it, because a Blueprint call names no camera; in a Blueprint, add a Spout Camera Sender component instead.")
};

/**
 * How a received frame's colour data should be interpreted.
 *
 * Spout carries a DXGI format and nothing else, so the format field is the only colour-space
 * channel the protocol has. DXGI distinguishes _UNORM_SRGB from _UNORM, but the wider Spout
 * ecosystem, this plugin's sender included, publishes plain 8-bit _UNORM for gamma-encoded
 * display output, so an 8-bit _UNORM format does not mean the bytes are linear. Nor does a 10-bit
 * format: an Unreal viewport stream publishes the 10-bit back buffer, which holds display
 * (sRGB-encoded) values. The format alone is not always enough; this enum is the override for the
 * cases where it is not.
 */
UENUM(BlueprintType)
enum class ESpoutColorSpace : uint8
{
	/**
	 * Use the documented convention for the advertised format: 8-bit formats decode as sRGB,
	 * 10-bit and 16-bit float formats are read as linear. Right for 8-bit video and for 10-bit and
	 * float render targets. A 10-bit stream of display values, such as an Unreal viewport stream,
	 * needs sRGB: the format cannot say what it holds.
	 */
	Auto        UMETA(DisplayName = "Auto (format convention)"),

	/**
	 * Decode sRGB-encoded values. 8-bit frames are decoded by the texture sampler. 10-bit frames,
	 * such as an Unreal viewport stream, are decoded each frame into a linear 16-bit float texture
	 * (the exact sRGB curve, alpha unchanged) on the synchronous receive. 16-bit float frames are
	 * rejected. Not an HDR decode.
	 */
	SRGB        UMETA(DisplayName = "sRGB"),

	/**
	 * Force linear sampling with no decode. Use when the sender publishes linear or data values in
	 * an 8-bit format, such as a render target created with Force Linear Gamma.
	 */
	Linear      UMETA(DisplayName = "Linear")
};

/**
 * How a receiver session moves frames. One session exists per sender name, so the mode belongs to the
 * session, not to one caller: the first accepted receive for a name decides it, and it stays fixed until
 * that receiver is closed. Async Receive is the default; the synchronous receive is chosen per receiver by
 * turning the receive node's Async Receive input off.
 */
UENUM(BlueprintType)
enum class ESpoutReceiveMode : uint8
{
	/** The render thread takes the sender's texture and waits for the copy. Selected per receiver. */
	Synchronous UMETA(DisplayName = "Synchronous"),

	/**
	 * Async Receive, the default: a worker thread takes the sender's texture and waits for the copy, and the
	 * render thread only queues a copy of the newest completed image. Named AsyncBeta before 2.0; a core redirect
	 * (Config/DefaultSpoutPlugin.ini) maps values saved under that name.
	 */
	Async       UMETA(DisplayName = "Async Receive")
};

/** The outcome of a receive call: accepted, or why it was refused (Get Spout Receiver Session Info). */
UENUM(BlueprintType)
enum class ESpoutReceiveResult : uint8
{
	/** The receive was accepted. */
	Accepted,
	/** The name is empty, or longer than Spout allows. */
	InvalidName UMETA(DisplayName = "Invalid Name"),
	/** Spout is unavailable (the plugin needs Direct3D 12 on Windows), or streams are being closed. */
	Unavailable,
	/** No sender of that name is running. */
	NoSender UMETA(DisplayName = "No Sender"),
	/** The sender's size, texture handle or pixel format is not supported (RGBA8, BGRA8, RGB10A2, RGBA16F). */
	BadMetadata UMETA(DisplayName = "Unsupported Sender"),
	/** The sender's frame is larger than the plugin's limits (r.Spout.MaxFrameMiB, r.Spout.MaxTextureDimension). */
	FrameTooLarge UMETA(DisplayName = "Frame Too Large"),
	/** The Color Space asked for cannot be used with the sender's format (16-bit float streams are linear). */
	ColorSpaceUnsupported UMETA(DisplayName = "Color Space Unsupported"),
	/** The plugin's limits on open streams or queued commands are reached (r.Spout.MaxActiveStreams, r.Spout.MaxPendingCommands). */
	Busy,
	/** The receiver session uses the other Async Receive setting, fixed by its first accepted receive until Close Receiver. */
	ModeConflict UMETA(DisplayName = "Async Receive Conflict"),
	/** The receiver session reads this sender's format with another Color Space. */
	ColorConflict UMETA(DisplayName = "Color Space Conflict"),
	/** Too many material bindings or output render targets on this receiver, or no memory budget left (r.Spout.MaxConsumersPerReceiver, r.Spout.MaxRetainedMiB). */
	ConsumerLimit UMETA(DisplayName = "Consumer Limit"),
	/** The texture the stream is received into could not be created. */
	TextureFailed UMETA(DisplayName = "Texture Failed"),
	/**
	 * This stream already has as many receive calls queued in this frame as r.Spout.MaxPendingPerStream allows (4 by
	 * default). Each consumer of a stream makes one call, so a fifth consumer of one stream is refused unless the limit
	 * is raised.
	 */
	StreamQueueFull UMETA(DisplayName = "Stream Queue Full"),
	/** The sender's texture is on another graphics card than the one Unreal renders on: Spout shares textures on one GPU only. */
	OtherGpu UMETA(DisplayName = "Sender On Another GPU"),
	/** The receiver session uses another Alpha option, fixed by its first accepted receive until Close Receiver. */
	AlphaConflict UMETA(DisplayName = "Alpha Conflict")
};

/** Where a sender's texture is, compared with the graphics card Unreal renders on. */
UENUM(BlueprintType)
enum class ESpoutSenderGpu : uint8
{
	/** Not known: the texture could not be opened on any graphics card (the sender may be closing). */
	Unknown,
	/** On the graphics card Unreal renders on, so it can be received. */
	SameAsUnreal UMETA(DisplayName = "Same As Unreal"),
	/** On another graphics card: Spout cannot share it with Unreal. */
	Other
};

/**
 * Lightweight struct for Blueprint interaction.
 * Heavy D3D resources are managed internally by the CPP file.
 */
USTRUCT(BlueprintType)
struct FSenderStruct
{
	GENERATED_BODY()

	// Spout sender name used for registry lookup and external discovery.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout Struct")
	FName Name;

	// Best-effort status flag; true means the sender was found/created at query time.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout Struct")
	bool bIsAlive = false;

	// Whether this struct represents a Sender or Receiver flow.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout Struct")
	ESpoutType SpoutType = ESpoutType::Sender;

	// Cached texture dimensions reported by Spout.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout Struct")
	int32 Width = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout Struct")
	int32 Height = 0;

	// Transient texture owned by this plugin; updated by receiver on the render thread.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout Struct")
	UTexture2D* TextureColor = nullptr;

	// Optional dynamic material instance that references TextureColor.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout Struct")
	UMaterialInstanceDynamic* MaterialInstanceColor = nullptr;

	// Optional base material for auto-creating MaterialInstanceColor.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	UMaterialInterface* UserBaseMaterial = nullptr;

	// Parameter name used to bind TextureColor in the material.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	FName UserTextureParameter = "SpoutTexture";

	// Convenience slot for a caller-held output render target. The plugin never reads this field;
	// the receiver's own OptionalOutputRenderTarget parameter is what drives the copy.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Spout")
	UTextureRenderTarget2D* OutputRenderTarget = nullptr;

	FSenderStruct() {}
};

/** Snapshot counters never turn an accepted request into a synchronous pixel-delivery guarantee. */
USTRUCT(BlueprintType)
struct FSpoutStreamStatus
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category="Spout") bool bActive = false;
	UPROPERTY(BlueprintReadOnly, Category="Spout") bool bHasFrame = false;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int32 PendingCommands = 0;
	/** Enqueued non-viewport commands; excludes requests refused after queue reservation. */
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 AcceptedRequests = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 QueueRejections = 0;
	/** Published sender frames, or receiver copies whose CPU upload may still be queued. */
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 FramesSubmitted = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 AccessMisses = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 NativeFailures = 0;
	/** Zero after recovery; signed Windows HRESULT on a native failure. */
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 LastNativeError = 0;
	/**
	 * Receiver role: the mode this name's open session was opened with (Async Receive or synchronous).
	 * Synchronous for a name with no receiver session.
	 * Fixed until Close Receiver; a receive asking for the other mode is refused meanwhile.
	 */
	UPROPERTY(BlueprintReadOnly, Category="Spout") ESpoutReceiveMode RequestedReceiveMode = ESpoutReceiveMode::Synchronous;
	/**
	 * Receiver role: the path the most recent receive on the render thread actually used. Synchronous until the
	 * first one, whenever Async Receive was requested but refused or stopped, and while r.Spout.GPUReceiver is 0
	 * (see ReceiveModeNote).
	 */
	UPROPERTY(BlueprintReadOnly, Category="Spout") ESpoutReceiveMode EffectiveReceiveMode = ESpoutReceiveMode::Synchronous;
	/** Receiver role: why a session opened with Async Receive is running synchronously. Empty otherwise. */
	UPROPERTY(BlueprintReadOnly, Category="Spout") FString ReceiveModeNote;
};

USTRUCT(BlueprintType)
struct FSpoutRuntimeStatus
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category="Spout") bool bInteropAvailable = false;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int32 ActiveStreams = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int32 PendingCommands = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int32 PeakPendingCommands = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 RejectedRequests = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 EstimatedRetainedBytes = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 PeakEstimatedRetainedBytes = 0;
	UPROPERTY(BlueprintReadOnly, Category="Spout") int64 RejectedAllocations = 0;
};

/** One Spout sender running on this machine (List Spout Senders). */
USTRUCT(BlueprintType)
struct FSpoutSenderInfo
{
	GENERATED_BODY()

	/** The sender's name. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") FName Name;
	/** Width of its texture, in pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") int32 Width = 0;
	/** Height of its texture, in pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") int32 Height = 0;
	/** Pixel format: BGRA8, RGBA8, RGB10A2, RGBA16F, RGBA32F, or the DirectX name of another format. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") FString Format;
	/** Bits per color channel: 8, 10, 16 or 32; 0 when the format is not one of those. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") int32 BitsPerChannel = 0;
	/** The application that publishes it (its executable's file name), as Spout records it. Empty when not recorded. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") FString SourceApplication;
	/** True when this game publishes it. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") bool bFromThisGame = false;
	/** Whether its texture is on the graphics card Unreal renders on. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") ESpoutSenderGpu Gpu = ESpoutSenderGpu::Unknown;
	/** The name of the other graphics card when Gpu is Other. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") FString OtherGpuName;
};

/** A receiver session, and the outcome of the last receive call for its name (Get Spout Receiver Session Info). */
USTRUCT(BlueprintType)
struct FSpoutReceiverSessionInfo
{
	GENERATED_BODY()

	/** A receiver session for this name is open in this game. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") bool bSessionOpen = false;
	/** The session's receive mode, fixed by its first accepted receive. Synchronous while no session is open. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") ESpoutReceiveMode ReceiveMode = ESpoutReceiveMode::Synchronous;
	/** The session's Color Space, fixed by its first accepted receive. Auto until then. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto;
	/** The session's Alpha option, fixed by its first accepted receive. Use until then. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use;
	/** Spout Receiver actors using the session. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") int32 ReceiverActors = 0;
	/** A Blueprint or C++ receive was accepted on the session (such a caller closes it with Close Receiver). */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") bool bUsedByBlueprintOrCode = false;
	/** True when a receive call was made for this name since the plugin started. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") bool bHasLastResult = false;
	/** The outcome of the most recent receive call for this name, from any caller. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") ESpoutReceiveResult LastResult = ESpoutReceiveResult::Accepted;
	/** That outcome in words, naming the setting to change when there is one. */
	UPROPERTY(BlueprintReadOnly, Category = "Spout") FString LastResultText;
};

/** All public entry points require the game thread, including C++ callers. */
UCLASS(ClassGroup = Spout)
class SPOUTPLUGIN_API USpoutBPFunctionLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Snapshot of one active name/role; closed or undiscovered names return bActive=false. */
	UFUNCTION(BlueprintPure, Category="Spout")
	static FSpoutStreamStatus GetSpoutStreamStatus(FName SpoutName, ESpoutType Type);
	/** Process-wide queue/resource admission counters, without initializing the graphics bridge. */
	UFUNCTION(BlueprintPure, Category="Spout")
	static FSpoutRuntimeStatus GetSpoutRuntimeStatus();
	// --- Lifecycle ---

	/**
	 * Closes every active sender and receiver, leaving the D3D/Spout context alive.
	 * Used to tear down streams that belong to a session (PIE) without paying to rebuild the
	 * process-wide interop device. GlobalShutdown() calls this before releasing the context.
	 */
	static void CloseAllStreams();

	// --- Senders ---

	/**
	 * Sends a texture to Spout asynchronously via the render thread.
	 * Call on the game thread. GPU copies, completion waits and the bounded wait for a peer that
	 * holds the shared texture (r.Spout.AccessWaitMs per attempt) run on the render thread;
	 * queueing or closing a stream can wait for an in-progress native installation.
	 * Sources must have one mip, one array slice and one sample; disable Auto Generate Mips.
	 *
	 * Returns whether the request was ACCEPTED, not whether it succeeded. The copy, the creation of
	 * the shared texture, and the registration of the name with Spout all happen afterwards on the
	 * render thread; failures there are reported in the log (LogSpoutPlugin), because there is no
	 * longer a Blueprint call to return them to.
	 *
	 * True therefore means: the name is valid, the interop context is available, the source exists,
	 * and the work was queued. False means the request was rejected outright and nothing was queued
	 * — an empty or overlong name, an unavailable context, a missing game viewport, a render
	 * target with invalid dimensions or an unsupported pixel format, or a session shutdown already
	 * in progress.
	 *
	 * Calling Close Sender with the same name cancels queued work that has not run yet, so a send
	 * and a close in the same frame cannot publish the sender afterwards.
	 *
	 * Send Texture From defaults to Game Viewport Only. Migration: when an existing node is
	 * reconstructed (for example when its Blueprint is loaded in the editor), UE compares the pin's
	 * saved value with its autogenerated default and does not record whether the value was chosen
	 * by hand (UEdGraphPin::TransferPersistentDataFromOldPin, UEdGraphSchema_K2::
	 * DoesDefaultValueMatchAutogenerated). An unconnected pin holding Game Viewport, the old default,
	 * therefore takes Game Viewport Only, even if Game Viewport was selected explicitly. Texture Render
	 * Target 2D selections and connected inputs remain intact. To retain whole-window capture, select
	 * Game Viewport (Whole Window) after upgrading and save the Blueprint.
	 */
	UFUNCTION(BlueprintCallable, Category="Spout",
		meta = (ToolTip = "Queues a Spout send on the render thread. Returns true when the request was accepted and queued - not that a frame was published. Watch the log for registration or format failures."))
	static bool SpoutSender(FName SpoutName,
							ESpoutSendTextureFrom SendTextureFrom = ESpoutSendTextureFrom::GameViewportOnly,
							UTextureRenderTarget2D* TextureRenderTarget2D = nullptr);

	/**
	 * Spout Sender with output options: alpha, published format, colour values, size, vertical flip and a frame-rate
	 * cap (FSpoutSendOptions). Everything else is as Spout Sender. With every option at its default it is exactly Spout
	 * Sender; any other value adds one GPU pass per published frame for this name.
	 *
	 * A frame the cap skips returns true (accepted) with nothing queued: receivers keep the last frame. Changing the
	 * options of a running name takes effect on the next published frame; a Game Viewport (Whole Window) name whose
	 * options start or stop converting is closed and published again, so a receiver sees it restart once.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout", meta = (DisplayName = "Spout Sender With Options", AutoCreateRefTerm = "Options",
		ToolTip = "Spout Sender with output options: alpha, published format, colour, size, flip and a frame-rate cap. Returns true when the request was accepted (a frame the cap skips counts as accepted). With the default options it is exactly Spout Sender."))
	static bool SpoutSenderWithOptions(FName SpoutName,
		ESpoutSendTextureFrom SendTextureFrom,
		UTextureRenderTarget2D* TextureRenderTarget2D,
		const FSpoutSendOptions& Options);

	UFUNCTION(BlueprintCallable, Category = "Spout")
	static void CloseSender(FName SpoutName);

	/**
	 * Sets the text a sender publishes with its frames, for receivers to read beside the picture (any Spout receiver
	 * that reads sender data: a Spout receiver here with Get Spout Frame Data, or an application using the Spout SDK's
	 * ReadMemoryBuffer). Each frame published after this call carries the text, until it is set again; an empty text
	 * publishes an empty text. Set it before the Spout Sender call of the frame it belongs to.
	 *
	 * BufferSize is the most bytes the text can take (UTF-8, rounded up to whole 4 KB pages, at most 1 MB); the buffer
	 * is created with the size of the first text published and keeps it until the sender is closed. Returns false, and
	 * changes nothing, when the name is empty or the text is longer than BufferSize.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout", meta = (DisplayName = "Set Spout Frame Data", AdvancedDisplay = "BufferSize",
		ToolTip = "Sets the text this sender publishes with its frames, for receivers to read beside the picture. Set it before the Spout Sender call of the frame it belongs to. False when the text is longer than Buffer Size."))
	static bool SetSpoutFrameData(FName SpoutName, const FString& Text, int32 BufferSize = 4096);

	/**
	 * Reads the text a sender publishes with its frames (Set Spout Frame Data here, or the Spout SDK's WriteMemoryBuffer
	 * in another application). It is the sender's latest text, which can belong to a frame newer than the picture last
	 * received. Returns false, with an empty Text, when the sender publishes none or is not running. Reading does not
	 * need a receiver for the name.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout", meta = (DisplayName = "Get Spout Frame Data",
		ToolTip = "Reads the text a Spout sender publishes with its frames. False, with an empty text, when the sender publishes none."))
	static bool GetSpoutFrameData(FName SpoutName, FString& Text);

	/**
	 * Reads the camera view a camera sender publishes with its frames (its Publish Camera Data option). Like Get Spout
	 * Frame Data it returns the sender's latest record. Returns false, leaving CameraData unchanged, when the sender
	 * publishes no camera data or is not running.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout", meta = (DisplayName = "Get Spout Camera Data",
		ToolTip = "Reads the camera view (location, rotation, field of view, frame, timecode) a Spout camera sender publishes with its frames. False when the sender publishes none."))
	static bool GetSpoutCameraData(FName SpoutName, FSpoutCameraData& CameraData);

	/**
	 * Parses camera data from frame data text, for text read with Get Spout Frame Data or received by other means.
	 * Returns false, leaving CameraData unchanged, when the text is not a camera data record.
	 */
	UFUNCTION(BlueprintPure, Category = "Spout", meta = (DisplayName = "Parse Spout Camera Data",
		ToolTip = "Reads camera data from frame data text. False when the text is not camera data."))
	static bool ParseSpoutCameraData(const FString& Text, FSpoutCameraData& CameraData);

	// --- Receivers ---

	/**
	 * Receives a named Spout sender into a plugin-created texture, optionally binding it to a
	 * dynamic material instance and copying into a caller-supplied render target.
	 *
	 * Returns whether the request was ACCEPTED, not whether the copy completed. True means the
	 * sender was found, its advertised size/format/handle passed validation, the destination texture
	 * exists, and the copy was queued for the render thread. False means the request was rejected on
	 * the game thread and nothing was queued.
	 * Call on the game thread. Opening the native handle and validating its actual
	 * descriptor happen later on the render thread; an incompatible or vanished
	 * source is skipped and logged even when this call returned true. The copy waits at most
	 * r.Spout.AccessWaitMs per attempt for a sender that is still writing, also on the render thread.
	 *
	 * OutMat and OutTexture are outputs, not ownership. The received texture belongs to the plugin,
	 * which keeps it alive for as long as the receiver is open and releases it on Close Receiver or
	 * on session shutdown; Out Texture is the plugin's texture, handed to you to use. Keep the
	 * values this node returns and pass them to Close Receiver. C++ callers can reuse OutMat;
	 * Blueprint callers should use Spout Receiver With Material with a stored MID input. Outputs
	 * are only ever assigned on success and are deliberately left untouched on failure, so a
	 * temporary sender dropout does not orphan anything.
	 *
	 * There is one receiver session per sender name. Every graph receiving the same name shares that
	 * one received texture — but each gets its OWN material instance, created from its OWN Input
	 * Material. A graph is never handed another graph's material because the sender names matched.
	 * Close Receiver on that name closes the shared session for every graph using it, and restores
	 * material parameters that still reference this session's texture. Later user edits are preserved.
	 *
	 * OptionalOutputRenderTarget must match the received texture's pixel format (the incoming one,
	 * except RGBA16f for a 10-bit sender received with sRGB), be single-sampled,
	 * and have Auto Generate Mips disabled.
	 * A mismatched target is left completely untouched and the mismatch is logged; the call still
	 * succeeds and OutTexture still updates. Size mismatches are resolved by resizing the target.
	 *
	 * Upstream frames are consumed once. Each optional target catches up independently, including
	 * late attachment and resource recreation while the sender is paused. Unchanged targets skip copies.
	 * Consumers sharing a name must agree on resolved color space; conflicting calls fail until close
	 * or a source pixel-format change creates a new interpretation.
	 *
	 * ColorSpace decides how the received bytes are interpreted:
	 *   - Auto (default): 8-bit frames decode as sRGB, 10-bit and 16-bit float frames are read as
	 *     linear. Right for 8-bit video and for 10-bit and float render targets.
	 *   - Linear: no decoding. Use when the sender publishes linear or data values in an 8-bit
	 *     format — a render target created with Force Linear Gamma, for example.
	 *   - sRGB: decode sRGB-encoded values. 8-bit frames are decoded by the sampler. 10-bit frames,
	 *     such as an Unreal viewport stream, are decoded each frame into a linear 16-bit float
	 *     texture (exact sRGB curve, alpha unchanged) on the synchronous receive. Asking for it on a
	 *     16-bit float frame fails the call and logs, rather than being silently ignored.
	 *
	 * bAsyncReceive (Async Receive, default true) chooses the asynchronous receive: a worker thread takes the
	 * sender's texture and waits for the copy, and the render thread only queues a copy of the newest completed
	 * image. Turn it off for the synchronous receive, where the render thread waits for the copy itself. The
	 * differences, and their limits, are in Docs/LIMITATIONS.md. The mode is per receiver session, that is
	 * per sender name: the first accepted receive for a name decides the mode, every later call for that name must
	 * ask for the same mode or is refused (false, outputs untouched, a throttled warning), and the mode stays until
	 * Close Receiver. Spout Receiver and Spout Receiver With Material share this rule. A session that asked for Async
	 * Receive and could not use it (an unsupported format, an unavailable device, a worker failure) runs
	 * synchronously, and so does one while r.Spout.GPUReceiver is 0 (the CPU readback path); GetSpoutStreamStatus
	 * reports the requested and the effective mode and why.
	 *
	 * Alpha (Use by default) says what happens to the alpha of each received frame: Use keeps it, Ignore makes it 1
	 * (opaque), Invert makes it 1 - alpha. It belongs to the receiver session like Color Space: the first accepted receive
	 * for a name decides it, and a call asking for another one is refused (Alpha Conflict) until Close Receiver. Ignore
	 * and Invert add one small GPU pass per received frame.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout", meta = (AdvancedDisplay = "5",
		ToolTip = "Queues a receive; true means accepted, not completed. For repeated Blueprint material use, prefer Spout Receiver With Material and a stored MID. Keep the outputs for Close Receiver. Async Receive (on by default) is per sender name, fixed when the receiver opens; turn it off for the synchronous receive. A call asking for the other mode is refused until Close Receiver. For an Unreal viewport stream (10-bit display values), set Color Space to sRGB."))
	static bool SpoutReceiver(const FName SpoutName,
							  UMaterialInterface* InputMaterial,
							  FName TextureParameterName,
							  UMaterialInstanceDynamic*& OutMat,
							  UTexture2D*& OutTexture,
							  UTextureRenderTarget2D* OptionalOutputRenderTarget = nullptr,
							  ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto,
							  UPARAM(DisplayName = "Async Receive") bool bAsyncReceive = true,
							  ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use);

	/**
	 * Receives into an explicitly reusable MID. Create the MID once with Unreal's Create Dynamic
	 * Material Instance node, keep it in a variable and supply it here each tick. Null is allowed
	 * for texture-only use. This node allocates no material. The texture is shared per sender name;
	 * the first accepted color interpretation remains in effect until close or a source format change.
	 * Optional targets catch up from the completed image even when the sender is paused.
	 * bAsyncReceive (Async Receive, default true; off for the synchronous receive) follows the same per-name rule as
	 * Spout Receiver: the first accepted receive for a name decides the mode until Close Receiver, and a call asking
	 * for the other mode is refused meanwhile. Alpha follows the same rule (see Spout Receiver).
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout", meta = (DisplayName = "Spout Receiver With Material", AdvancedDisplay = "bAsyncReceive,Alpha"))
	static bool SpoutReceiverWithMaterial(FName SpoutName, UMaterialInstanceDynamic* ConsumerMaterial,
		FName TextureParameterName, UTexture2D*& OutTexture, UTextureRenderTarget2D* OptionalOutputRenderTarget = nullptr,
		ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto,
		UPARAM(DisplayName = "Async Receive") bool bAsyncReceive = true,
		ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use);

	/** Releases only this material parameter binding. Other consumers and the shared session remain
	 * open. Restores the saved texture (or engine default) only if the parameter still points to
	 * this binding's image; subsequent user or other-session edits are preserved. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	static bool ReleaseReceiverMaterialBinding(FName SpoutName, UMaterialInstanceDynamic* ConsumerMaterial, FName TextureParameterName);

	/**
	 * Tears down a receiver started with SpoutReceiver.
	 *
	 * Cancels any receive still queued for that name, drops the registry entry (releasing the opened
	 * shared texture and the textures it copies through), clears the Spout texture parameter from EVERY material this
	 * plugin bound it into — not only the most recent one — and releases the plugin's ownership of
	 * the received texture so the engine collects it normally.
	 *
	 * There is one receiver session per sender name, so this closes it for every graph receiving
	 * that name. Those graphs get a fresh texture on their next Spout Receiver call.
	 *
	 * The name decides what is released, not the pointers. Pass the same Out Texture / Out Mat you
	 * got back from SpoutReceiver and both are cleared. Pass something else and it is left exactly as
	 * it was, with a warning: this node will not destroy a texture it did not create, so a wrong
	 * pointer cannot take out another receiver's texture.
	 *
	 * Call when a receiver is no longer needed to avoid per-name resource growth.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout",
		meta = (ToolTip = "Closes the shared Spout receiver session for that name, for every graph using it, and detaches the Spout texture from every material the plugin bound it into. A texture or material this plugin did not create is never destroyed and is left untouched."))
	static void CloseReceiver(FName SpoutName, UPARAM(ref) UTexture2D*& ReceivedTexture, UPARAM(ref) UMaterialInstanceDynamic*& ReceivedMaterial);

	// --- Info / Utils ---

	/**
	 * Lists every Spout sender currently advertised on this machine.
	 *
	 * Senders is emptied first on every path, so a failed enumeration returns an empty array rather
	 * than the previous result. Entries that vanish mid-enumeration, or whose advertised metadata
	 * fails validation, are skipped rather than reported with placeholder values. Returns false only
	 * when the sender list itself could not be read.
	 */
	UE_DEPRECATED(5.3, "Spout 2.0 deprecated SpoutInfo. Use ListSpoutSenders, which also reports format, source application and graphics card.")
	UFUNCTION(BlueprintCallable, Category = "Spout",
		meta = (DeprecatedFunction, DeprecationMessage = "Use List Spout Senders, which also reports format, source application and graphics card.",
			ToolTip = "Lists the Spout senders on this machine. The output array is always cleared first, so it is empty on failure."))
	static bool SpoutInfo(TArray<FSenderStruct>& Senders);

	/**
	 * Looks up one sender by name.
	 *
	 * OutSenderStruct is reset to its defaults before anything can fail, so a missing sender yields
	 * an empty struct rather than the previous query's values.
	 */
	UE_DEPRECATED(5.3, "Spout 2.0 deprecated GetSenderInfo. Use ListSpoutSenders and look for the name.")
	UFUNCTION(BlueprintCallable, Category = "Spout",
		meta = (DeprecatedFunction, DeprecationMessage = "Use List Spout Senders and look for the name: it also reports format, source application and graphics card.",
			ToolTip = "Looks up a single Spout sender. The output struct is reset before the query, so it holds no stale data on failure."))
	static bool GetSenderInfo(FName SpoutName, FSenderStruct& OutSenderStruct);

	/**
	 * Sets the maximum number of Spout senders and returns the limit that is actually in effect.
	 *
	 * Returns 0 when nothing was changed: either the requested value was outside the accepted range
	 * (1-1024) or Spout is unavailable. It does not echo the requested value back.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout",
		meta = (ToolTip = "Sets the Spout sender limit and returns the limit actually in effect. Returns 0 if the value was rejected or Spout is unavailable."))
	static int32 SetMaxSenders(int32 Max);

	/**
	 * Creates a render target suitable for sending over Spout.
	 *
	 * Returns null for invalid dimensions or for a pixel format this plugin cannot share
	 * (supported: B8G8R8A8, R8G8B8A8, A2B10G10R10, FloatRGBA). The returned object is NOT rooted;
	 * keep a reference to it, exactly as with Create Render Target 2D.
	 *
	 * bForceLinearGamma decides what the render target's 8-bit bytes contain, and it is the one
	 * place a gamma shift can be introduced. The sender copies the bytes unchanged and publishes
	 * the plain _UNORM format either way, so receivers cannot tell the two apart from the format:
	 *   - true (default): the render target stores linear values. A receiver on Auto assumes
	 *     8-bit _UNORM is sRGB-encoded, so set that receiver's Color Space to Linear to see the
	 *     values you sent.
	 *   - false: the render target stores sRGB-encoded bytes, the Spout convention for 8-bit
	 *     video, so a receiver on Auto (or any application following the convention) is correct.
	 * bForceLinearGamma concerns 8-bit targets only: 10-bit and float render targets store linear
	 * values and are sent unchanged. (A 10-bit viewport stream is different: it holds display values;
	 * see ESpoutColorSpace.)
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout",
		meta = (ToolTip = "Creates a Spout-compatible render target. Returns null for invalid sizes or unsupported pixel formats. Keep a reference: the result is not rooted. 8-bit targets are published as _UNORM either way. With Force Linear Gamma on, the bytes are linear: set Color Space = Linear on the receiver. With it off, the bytes are sRGB-encoded, which receivers on Auto expect."))
	static UTextureRenderTarget2D* CreateTextureRenderTarget2D(int32 Width = 1024, int32 Height = 768, EPixelFormat Format = EPixelFormat::PF_B8G8R8A8, bool bForceLinearGamma = true);

	/** Reads the current Spout sender limit. Max is set to 0 when it cannot be read. */
	UE_DEPRECATED(5.3, "Spout 2.0 deprecated GetMaxSenders(int32&). Use GetMaxSpoutSenders.")
	UFUNCTION(BlueprintCallable, Category = "Spout",
		meta = (DeprecatedFunction, DeprecationMessage = "Use Get Max Spout Senders, the pure node with the same value.",
			ToolTip = "Reads the current Spout sender limit. Max is set to 0 when Spout is unavailable."))
	static void GetMaxSenders(int32& Max);

	/** The current Spout sender limit, as a pure node; 0 when Spout is unavailable. Same value as Get Max Senders. */
	UFUNCTION(BlueprintPure, Category = "Spout", meta = (DisplayName = "Get Max Spout Senders"))
	static int32 GetMaxSpoutSenders();

	/**
	 * Lists the Spout senders running on this machine with what is known about each: size, pixel format and bit depth,
	 * the application that publishes it, whether this game publishes it, and whether its texture is on the graphics card
	 * Unreal renders on (a sender on another one cannot be received). Senders is emptied first; false when the list could
	 * not be read. Spout records no frame rate for a sender: what a receiver here gets is in Get Spout Stream Status.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout",
		meta = (ToolTip = "Lists the Spout senders on this machine with size, format, source application and whether each is on Unreal's graphics card. The array is emptied first."))
	static bool ListSpoutSenders(TArray<FSpoutSenderInfo>& Senders);

	/**
	 * The receiver session of a name and why its last receive call was accepted or refused, from any caller (Spout
	 * Receiver, Spout Receiver With Material, a Spout Receiver actor). Use it to show why a receiver stays black.
	 */
	UFUNCTION(BlueprintPure, Category = "Spout")
	static FSpoutReceiverSessionInfo GetSpoutReceiverSessionInfo(FName SpoutName);

	/**
	 * Makes the asynchronous receive of this name wait for the sender's frame sync signal instead of checking for a new
	 * frame every quarter millisecond, so each frame is taken as soon as the sender has published it, with less CPU
	 * spent while waiting. Needs a sender that signals frame sync (Signal Frame Sync in the send options here, or
	 * SetFrameSync in a Spout SDK application); with one that does not, the receive keeps checking every 2 ms.
	 * Applies to asynchronous receives only, and lasts until the receiver is closed.
	 */
	UFUNCTION(BlueprintCallable, Category = "Spout", meta = (DisplayName = "Set Spout Receiver Wait For Sender Sync",
		ToolTip = "Makes the asynchronous receive of this name wait for the sender's frame sync signal. Needs a sender that signals frame sync. Lasts until the receiver is closed."))
	static void SetSpoutReceiverWaitForSenderSync(FName SpoutName, bool bWait);

private:
	friend class FSpoutModule;

	// Creates the native Direct3D 11 device and the Spout helpers on first use.
	static void EnsureSpoutInitialized();

	// Called by module shutdown: drains render commands and releases the Direct3D and Spout resources.
	static void GlobalShutdown();

};
