// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Spout Camera Sender: add it to a camera (a Cine Camera Actor, or any actor or Blueprint with a camera component) and
 * that camera's view is sent over Spout, with no Blueprint. It is a Scene Capture 2D that follows the camera each frame
 * (location, rotation, field of view, filmback and post-process settings) and renders into its own render target, so
 * the scene is rendered once more for it. Its Scene Capture settings (Show Only and Hidden actors, show flags) apply.
 */
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneCaptureComponent2D.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutCameraSenderComponent.generated.h"

class UTextureRenderTarget2D;
class FSpoutSenderDriver;
struct FSpoutCameraData;

UCLASS(ClassGroup = Spout, meta = (BlueprintSpawnableComponent, DisplayName = "Spout Camera Sender"))
class SPOUTPLUGIN_API USpoutCameraSenderComponent : public USceneCaptureComponent2D
{
	GENERATED_BODY()

public:
	USpoutCameraSenderComponent(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	/** Send while the game is playing. Turning it off stops this sender and removes its stream at once. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Enabled"))
	bool bEnabled = true;

	/**
	 * The name other Spout applications see. One name, one source: if another sender already publishes it, this one does
	 * not send and says so in Status.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Spout Name"))
	FName SpoutName = TEXT("UE Spout Camera");

	/**
	 * The camera to send. Empty: the camera of the actor this component belongs to (a Camera actor's own camera, or the
	 * first camera component found on it).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Camera"))
	TObjectPtr<AActor> Camera = nullptr;

	/** The width and height rendered, in pixels (the height follows the camera with Match Camera Aspect Ratio). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Resolution", ClampMin = "16", ClampMax = "16384"))
	FIntPoint Resolution = FIntPoint(1920, 1080);

	/** The height is the width divided by the camera's aspect ratio (a Cine Camera's filmback), so nothing is cropped or stretched. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Match Camera Aspect Ratio"))
	bool bMatchCameraAspectRatio = true;

	/**
	 * Publish, with every frame (as its frame data),
	 * the view each frame was rendered with: location, rotation, field of view, projection, frame number, time and
	 * timecode. A receiver reads it with Get Spout Camera Data, and other Spout applications can read the JSON text from
	 * the sender's frame data. It replaces any text set with Set Spout Frame Data for this name.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Publish Camera Data"))
	bool bPublishCameraData = false;

	/** Keeps the name published but renders and sends nothing: receivers keep showing the last frame. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Paused"))
	bool bPaused = false;

	/**
	 * Also send while the level is edited, for look development. Needs Project Settings > Plugins > Spout > Startup
	 * Policy set to Editor and Play, and a Realtime level viewport. While Play runs, Play's copy takes the name over.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout", meta = (DisplayName = "Send In Editor"))
	bool bSendInEditor = false;

	/**
	 * How frames are published. By default (Publish As Same As Source) a camera publishes what the viewport would show,
	 * as 8-bit display values, opaque; 16-bit Float publishes linear values for receivers that work in linear light.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spout|Output", meta = (DisplayName = "Output Options", ShowOnlyInnerProperties))
	FSpoutSendOptions SendOptions;

	/** What this sender is doing. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Spout|Status")
	FString Status;

	/** True while frames are actually being published (the frame count advances), not merely requested. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Spout|Status")
	bool bPublishing = false;

	/** Turns sending on or off immediately. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetEnabled(bool bNewEnabled);

	/** Changes the name; the old stream is closed first. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetSpoutName(FName NewName);

	/** Pauses or resumes sending; the name stays published while paused. */
	UFUNCTION(BlueprintCallable, Category = "Spout")
	void SetPaused(bool bNewPaused);

	/** The render target the camera is rendered into (16-bit float, linear), or null before the first frame. */
	UFUNCTION(BlueprintPure, Category = "Spout")
	UTextureRenderTarget2D* GetCameraRenderTarget() const { return CameraTarget; }

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
	/** In the level editor, a new or pasted component gets a name no other sender of the level uses. */
	virtual void OnComponentCreated() override;
	virtual void PostEditImport() override;

#if WITH_EDITOR
	/** See ASpoutSenderActor::ShowPausedInEditor. */
	bool ShowPausedInEditor(bool bEditorInBackground = false);
#endif

private:
	friend class FSpoutSenderDriver;

	void UpdateSending();
	UTextureRenderTarget2D* RenderCamera(FString& OutProblem, FSpoutCameraData* OutCameraData);

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> CameraTarget;

	/** The sending logic, shared with the Spout Sender actor (SpoutSenderDriver.h). */
	TSharedPtr<FSpoutSenderDriver> SenderDriver;
};
