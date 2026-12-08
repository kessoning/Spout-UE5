// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Placeable Spout Sender: drag it into a level from the Place Actors panel (Spout category) and it sends while the game
 * is playing, with no Blueprint. It calls the same Spout Sender / Close Sender functions a Blueprint would.
 */
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutSenderActor.generated.h"

class UTextureRenderTarget2D;
class UBillboardComponent;
class USceneCaptureComponent2D;
class FSpoutSenderDriver;
struct FSpoutCameraData;

UCLASS(ClassGroup = Spout, meta = (DisplayName = "Spout Sender"),
	HideCategories = (Rendering, Physics, Collision, Input, HLOD, LOD, Cooking, Replication, Networking, Actor))
class SPOUTPLUGIN_API ASpoutSenderActor : public AActor
{
	GENERATED_BODY()

public:
	ASpoutSenderActor();

	/** Send while the game is playing. Turning it off stops this sender and removes its stream at once. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Enabled"))
	bool bEnabled = true;

	/**
	 * The name other Spout applications see. Each new Spout Sender gets a unique name when placed, duplicated or
	 * pasted in the editor. If another sender (another actor, a Blueprint, or another application) already publishes
	 * this name, this actor does not send and says so in Status: one name, one source.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Spout Name"))
	FName SpoutName = TEXT("UE Spout Sender");

	/**
	 * What to send. Game Viewport Only (the default) sends the rendered game without the editor's toolbars and panels.
	 * Game Viewport (Whole Window) sends the whole window. Texture Render Target 2D sends the render target set below;
	 * without one, nothing is sent (there is no fallback to another source). Camera renders the view of the camera set
	 * in the Camera section and sends it: the scene is rendered once more for it.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Send From"))
	ESpoutSendTextureFrom SendFrom = ESpoutSendTextureFrom::GameViewportOnly;

	/**
	 * Keeps the name published but sends no new frames: receivers keep showing the last one. Unlike Enabled, the stream
	 * is not closed, so receivers do not lose it.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Paused"))
	bool bPaused = false;

	/**
	 * How frames are published: alpha, pixel format, colour values, size, vertical flip and a frame-rate cap. The defaults
	 * send the source as it is; any other value adds one GPU pass per published frame. A newly placed Spout Sender starts
	 * with Alpha Auto (opaque for viewport and camera sources).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Output", meta = (DisplayName = "Output Options", ShowOnlyInnerProperties))
	FSpoutSendOptions SendOptions;

	/**
	 * Send From Camera: the camera whose view is sent, usually a Cine Camera Actor (its filmback, lens, focus and
	 * post-process settings are used). Any actor with a camera component works.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Camera",
		meta = (EditCondition = "SendFrom == ESpoutSendTextureFrom::Camera", EditConditionHides))
	TObjectPtr<AActor> Camera = nullptr;

	/** Send From Camera: the width and height rendered, in pixels (the height follows the camera with Match Camera Aspect Ratio). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Camera",
		meta = (EditCondition = "SendFrom == ESpoutSendTextureFrom::Camera", EditConditionHides, ClampMin = "16", ClampMax = "16384"))
	FIntPoint CameraResolution = FIntPoint(1920, 1080);

	/** Send From Camera: the height is the width divided by the camera's aspect ratio (a Cine Camera's filmback), so nothing is cropped or stretched. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Camera",
		meta = (EditCondition = "SendFrom == ESpoutSendTextureFrom::Camera", EditConditionHides))
	bool bMatchCameraAspectRatio = true;

	/** Send From Camera: when not empty, only these actors are rendered. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Camera",
		meta = (EditCondition = "SendFrom == ESpoutSendTextureFrom::Camera", EditConditionHides))
	TArray<TObjectPtr<AActor>> CameraShowOnlyActors;

	/** Send From Camera: these actors are not rendered. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Camera",
		meta = (EditCondition = "SendFrom == ESpoutSendTextureFrom::Camera", EditConditionHides))
	TArray<TObjectPtr<AActor>> CameraHiddenActors;

	/**
	 * Send From Camera: publish, with every frame (as its frame data),
	 * the view each frame was rendered with: location, rotation, field of view, projection, frame number, time and
	 * timecode. A receiver reads it with Get Spout Camera Data, and other Spout applications can read the JSON text from
	 * the sender's frame data. It replaces any text set with Set Spout Frame Data for this name.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Camera",
		meta = (EditCondition = "SendFrom == ESpoutSendTextureFrom::Camera", EditConditionHides))
	bool bPublishCameraData = false;

	/**
	 * Required when Send From is Texture Render Target 2D: the render target to send, for example the Texture Target of
	 * a Scene Capture 2D. One mip, Auto Generate Mips off; formats RGBA8/BGRA8, RGB10A2 or RGBA16f. Without a render
	 * target this sender does not send.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Texture Render Target",
		EditCondition = "SendFrom == ESpoutSendTextureFrom::TextureRenderTarget2D", EditConditionHides))
	TObjectPtr<UTextureRenderTarget2D> TextureRenderTarget = nullptr;

	/**
	 * Also send while the level is edited, not only while the game plays. Needs Project Settings > Plugins > Spout >
	 * Startup Policy set to Editor and Play. In the editor, Game Viewport Only sends the level editor's active viewport
	 * and Game Viewport (Whole Window) the level editor's window; a Texture Render Target is sent as during Play. While
	 * Play runs, the Play copy of this actor takes the name over, and this one resumes when Play ends. Sending in the
	 * editor needs a Realtime level viewport: without one Unreal does not update the level, and the stream pauses.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Send In Editor"))
	bool bSendInEditor = false;

	/** What this sender is doing: during Play, and in the editor when Send In Editor is on. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Spout|Status")
	FString Status;

	/** True while frames are actually being published (the frame count advances), not merely requested. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Spout|Status")
	bool bPublishing = false;

	/** Turns sending on or off immediately (prefer this to toggling the actor's tick). */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetEnabled(bool bNewEnabled);

	/** Changes the name; the old stream is closed first. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetSpoutName(FName NewName);

	/** Changes the source; the stream is restarted from the new source under the same name. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetSource(ESpoutSendTextureFrom NewSendFrom, UTextureRenderTarget2D* NewTextureRenderTarget);

	/** Pauses or resumes sending; the name stays published while paused. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetPaused(bool bNewPaused);

	/** Changes the output options; they apply from the next published frame. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetSendOptions(const FSpoutSendOptions& NewSendOptions);

	/** Changes the camera sent with Send From Camera. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetCamera(AActor* NewCamera);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool ShouldTickIfViewportsOnly() const override;
	virtual void Destroyed() override;
	/**
	 * A newly placed or spawned Spout Sender whose Alpha is still Unchanged (the class default) starts with Alpha Auto.
	 * Saved ones keep what they were saved with; an Alpha a Blueprint subclass or a spawn template sets is kept.
	 */
	virtual void PostActorCreated() override;

#if WITH_EDITOR
	virtual void CheckForErrors() override;
	virtual void PostEditImport() override;
	virtual void PostDuplicate(bool bDuplicateForPIE) override;

	/**
	 * While no level viewport is Realtime, Unreal does not tick the level in the editor, so this actor neither sends nor
	 * updates its Status. The editor calls this then; when the actor works in the level editor, its Status says it is
	 * paused (until its next tick) and true is returned. bEditorInBackground: the viewports are not Realtime because
	 * Unreal is in the background with Use Less CPU when in Background on, and the Status names that setting.
	 */
	bool ShowPausedInEditor(bool bEditorInBackground = false);
#endif

private:
	friend class FSpoutSenderDriver;

	void UpdateSending();
	void StopSending(const TCHAR* Reason);
	/** Send From Camera: renders the camera's frame into CameraTarget (SpoutCameraCapture.h). */
	UTextureRenderTarget2D* RenderCamera(FString& OutProblem, FSpoutCameraData* OutCameraData);
	/** Releases the camera's capture and render target once the source is no longer Camera. */
	void ReleaseCamera();
#if WITH_EDITOR
	void MakeNameUniqueInEditor(bool bNewlyPlaced);
#endif

	UPROPERTY()
	TObjectPtr<USceneComponent> SceneRoot;

#if WITH_EDITORONLY_DATA
	UPROPERTY()
	TObjectPtr<UBillboardComponent> Sprite;
#endif

	/** Send From Camera: the capture that renders the camera's view, and its render target. Created when first used. */
	UPROPERTY(Transient)
	TObjectPtr<USceneCaptureComponent2D> CameraCapture;
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> CameraTarget;

	/**
	 * The sending logic, shared with the Spout Camera Sender component (SpoutSenderDriver.h). A shared pointer because the
	 * driver's type is private to the plugin: it is deleted where it was made, not where this class's destructor is.
	 */
	TSharedPtr<FSpoutSenderDriver> SenderDriver;
};
